/*
 * Blacksmith/patrons/patron_overlay/src/p_overlay_wire.c
 * Layer-0 shared AF_UNIX framing + SCM_RIGHTS file-descriptor transport
 * backed 100% by Bellows bs_bellows_ipc.h & bs_bellows_os.h.
 *
 * Compiled into both patron_overlay (server) and libp_overlay_client.dylib (client).
 * Pure C23 + Bellows only; ZERO direct OS calls, ZERO getenv(), ZERO polling, ZERO globals.
 */
#include "p_overlay_proto.h"
#include "bs_bellows_ipc.h"
#include "bs_bellows_os.h"

#include <stdio.h>
#include <string.h>

int p_ovl_wire_send(bs_ipc_conn_t *conn, uint32_t type, const void *payload,
                    uint32_t len, const bs_ipc_fd_t *attach_fd) {
    if (!conn || len > P_OVL_WIRE_MAX_PAYLOAD || (len > 0u && !payload)) return -1;
    p_ovl_wire_hdr_t hdr;
    hdr.magic       = P_OVL_WIRE_MAGIC;
    hdr.version     = P_OVL_WIRE_VERSION;
    hdr.type        = type;
    hdr.payload_len = len;

    if (bs_ipc_send_all(conn, &hdr, sizeof(hdr), attach_fd) != 0) return -1;
    if (len > 0u && bs_ipc_send_all(conn, payload, len, NULL) != 0) return -1;
    return 0;
}

int p_ovl_wire_recv(bs_ipc_conn_t *conn, p_ovl_wire_hdr_t *out_hdr, void *payload_buf,
                    uint32_t buf_cap, bs_ipc_fd_t **out_fd) {
    if (out_fd) *out_fd = NULL;
    if (!conn || !out_hdr) return -1;

    bs_ipc_fd_t *rx_fd = NULL;
    if (bs_ipc_recv_all(conn, out_hdr, sizeof(*out_hdr), &rx_fd) != 0) {
        bs_ipc_fd_close(rx_fd);
        return -1;
    }
    if (out_hdr->magic != P_OVL_WIRE_MAGIC || out_hdr->version != P_OVL_WIRE_VERSION ||
        out_hdr->payload_len > P_OVL_WIRE_MAX_PAYLOAD || out_hdr->payload_len > buf_cap) {
        bs_ipc_fd_close(rx_fd);
        return -1;
    }
    if (out_hdr->payload_len > 0u) {
        if (!payload_buf || bs_ipc_recv_all(conn, payload_buf, out_hdr->payload_len, NULL) != 0) {
            bs_ipc_fd_close(rx_fd);
            return -1;
        }
    }
    if (out_fd) *out_fd = rx_fd;
    else bs_ipc_fd_close(rx_fd);
    return 0;
}

int p_ovl_wire_default_dir(char *out_buf, uint32_t cap) {
    if (!out_buf || cap < 32u) return -1;
    char tmp[192];
    if (bs_os_user_temp_dir(tmp, sizeof(tmp)) == 0) {
        int w = snprintf(out_buf, cap, "%s/blacksmith-overlays", tmp);
        return (w > 0 && (uint32_t)w < cap) ? 0 : -1;
    }
    int w = snprintf(out_buf, cap, "/tmp/blacksmith-overlays-%u", (unsigned)bs_os_uid());
    return (w > 0 && (uint32_t)w < cap) ? 0 : -1;
}
