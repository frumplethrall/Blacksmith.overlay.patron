/*
 * Blacksmith/patrons/patron_overlay/src/p_overlay_client.c
 * Standalone Pure-C23 Out-of-Process Companion Overlay Client Library
 * (libp_overlay_client.dylib).
 *
 * Links ONLY against /usr/lib/libSystem.B.dylib + bs_mem_host.
 * ZERO Forge, Core, Window, Metal, ObjC, AppKit, Foundation, IOSurface, or
 * deprecated APIs. ZERO getenv(), ZERO polling, ZERO mutable globals.
 */
#include "p_overlay_client.h"
#include "p_overlay_proto.h"
#include "bs_bellows_ipc.h"
#include "bs_bellows_lock.h"
#include "bs_bellows_mem_ops.h"
#include "bs_bellows_os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CLI_EV_RING_CAP 128u

typedef struct cli_surface {
    uint32_t      overlay_id;
    bs_ipc_shm_t *shm;
    uint32_t      width;
    uint32_t      height;
    uint32_t      pitch;
    uint32_t      back_idx;
} cli_surface_t;

struct p_ovl_cli {
    bs_ipc_conn_t     *conn;
    bs_ipc_poller_t   *poller;
    int                closed;
    bs_lock_t          lock;
    cli_surface_t      surfs[P_OVL_CLI_MAX_OVERLAYS];
    p_ovl_cli_event_t  ev_ring[CLI_EV_RING_CAP];
    uint32_t           ev_head;
    uint32_t           ev_tail;
    uint32_t           ev_count;
};

static int parse_json_str(const char *json, const char *key, char *out, size_t cap) {
    char pat[64];
    int n = snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    if (n <= 0 || (size_t)n >= sizeof(pat)) return 0;
    const char *p = strstr(json, pat);
    if (!p) return 0;
    p += n;
    size_t i = 0u;
    while (p[i] && p[i] != '"' && i + 1u < cap) {
        out[i] = p[i];
        i++;
    }
    out[i] = '\0';
    return (i > 0u) ? 1 : 0;
}

static uint32_t parse_json_u32(const char *json, const char *key) {
    char pat[64];
    int n = snprintf(pat, sizeof(pat), "\"%s\":", key);
    if (n <= 0 || (size_t)n >= sizeof(pat)) return 0u;
    const char *p = strstr(json, pat);
    if (!p) return 0u;
    return (uint32_t)strtoul(p + n, NULL, 10);
}

static int parse_session_file(const char *path, p_ovl_cli_session_t *out) {
    char buf[768];
    size_t n = bs_os_read_prefix(path, buf, sizeof(buf) - 1u);
    if (n == 0u) return 0;
    buf[n] = '\0';

    p_ovl_cli_session_t s;
    (void)bs_mem_zero(NULL, &s, sizeof(s));
    s.pid    = parse_json_u32(buf, "pid");
    s.width  = parse_json_u32(buf, "width");
    s.height = parse_json_u32(buf, "height");
    if (s.pid == 0u || !parse_json_str(buf, "sock_path", s.sock_path, sizeof(s.sock_path))) return 0;
    (void)parse_json_str(buf, "title", s.title, sizeof(s.title));
    if (!bs_os_pid_alive(s.pid)) return 0;
    if (bs_os_stat(s.sock_path, NULL) != 0) return 0;
    (void)bs_mem_copy(NULL, out, sizeof(*out), &s, sizeof(s));
    return 1;
}

typedef struct cli_list_ctx {
    p_ovl_cli_session_t *out;
    uint32_t             cap;
    uint32_t             count;
} cli_list_ctx_t;

static int cli_list_session_cb(const char *entry_name, const char *full_path, void *user_ctx) {
    cli_list_ctx_t *lc = (cli_list_ctx_t *)user_ctx;
    if (lc->count >= lc->cap) return 1;
    size_t len = strlen(entry_name);
    if (len < 12u || strncmp(entry_name, "bs-ovl-", 7u) != 0) return 0;
    if (parse_session_file(full_path, &lc->out[lc->count])) {
        lc->count++;
    }
    return (lc->count >= lc->cap) ? 1 : 0;
}

uint32_t p_ovl_cli_list_sessions(const char *session_dir,
                                  p_ovl_cli_session_t *out_sessions, uint32_t cap) {
    if (!out_sessions || cap == 0u) return 0u;
    char dir_buf[256];
    const char *dir_path = session_dir;
    if (!dir_path || !dir_path[0]) {
        if (p_ovl_wire_default_dir(dir_buf, (uint32_t)sizeof(dir_buf)) != 0) return 0u;
        dir_path = dir_buf;
    }
    cli_list_ctx_t lc = { out_sessions, cap, 0u };
    (void)bs_os_dir_scan(dir_path, ".json", cli_list_session_cb, &lc);
    return lc.count;
}

static void cli_push_event_locked(p_ovl_cli_t *cli, const p_ovl_msg_event_t *m) {
    if (cli->ev_count >= CLI_EV_RING_CAP) {
        cli->ev_head = (cli->ev_head + 1u) % CLI_EV_RING_CAP;
        cli->ev_count--;
    }
    p_ovl_cli_event_t *e = &cli->ev_ring[cli->ev_tail];
    e->type       = m->type;
    e->overlay_id = m->overlay_id;
    e->code       = m->code;
    e->value      = m->value;
    e->modifiers  = m->modifiers;
    e->view_w     = m->view_w;
    e->view_h     = m->view_h;
    e->reserved   = 0u;
    e->x          = m->x;
    e->y          = m->y;
    e->dx         = m->dx;
    e->dy         = m->dy;
    cli->ev_tail = (cli->ev_tail + 1u) % CLI_EV_RING_CAP;
    cli->ev_count++;
}

static int cli_wait_reply_locked(p_ovl_cli_t *cli, p_ovl_msg_reply_t *out_rep) {
    uint8_t buf[P_OVL_WIRE_MAX_PAYLOAD];
    for (;;) {
        p_ovl_wire_hdr_t hdr;
        bs_ipc_fd_t *rx_fd = NULL;
        if (p_ovl_wire_recv(cli->conn, &hdr, buf, sizeof(buf), &rx_fd) != 0) {
            bs_ipc_fd_close(rx_fd);
            cli->closed = 1;
            return P_OVL_CLI_ERR_IO;
        }
        bs_ipc_fd_close(rx_fd);
        if (hdr.type == P_OVL_MSG_EVENT && hdr.payload_len == sizeof(p_ovl_msg_event_t)) {
            cli_push_event_locked(cli, (const p_ovl_msg_event_t *)buf);
            continue;
        }
        if (hdr.type == P_OVL_MSG_REPLY && hdr.payload_len == sizeof(p_ovl_msg_reply_t)) {
            (void)bs_mem_copy(NULL, out_rep, sizeof(*out_rep), buf, sizeof(*out_rep));
            return P_OVL_CLI_OK;
        }
        return P_OVL_CLI_ERR_PROTO;
    }
}

static cli_surface_t *cli_find_surf_locked(p_ovl_cli_t *cli, uint32_t overlay_id) {
    if (!cli || overlay_id == 0u) return NULL;
    for (uint32_t i = 0u; i < P_OVL_CLI_MAX_OVERLAYS; i++) {
        if (cli->surfs[i].overlay_id == overlay_id) return &cli->surfs[i];
    }
    return NULL;
}

p_ovl_cli_t *p_ovl_cli_connect(const char *sock_path) {
    if (!sock_path || !sock_path[0]) return NULL;
    bs_ipc_conn_t *conn = bs_ipc_connect(sock_path);
    if (!conn) return NULL;
    bs_ipc_poller_t *poller = bs_ipc_poller_create();
    if (!poller || bs_ipc_poller_add_conn(poller, conn, NULL) != 0) {
        bs_ipc_poller_destroy(poller);
        bs_ipc_conn_close(conn);
        return NULL;
    }
    p_ovl_cli_t *cli = (p_ovl_cli_t *)bs_mem_host_calloc(NULL, 1u, sizeof(*cli));
    if (!cli) {
        bs_ipc_poller_destroy(poller);
        bs_ipc_conn_close(conn);
        return NULL;
    }
    cli->conn   = conn;
    cli->poller = poller;
    cli->lock   = (bs_lock_t)BS_LOCK_INIT;
    return cli;
}

void p_ovl_cli_disconnect(p_ovl_cli_t *cli) {
    if (!cli) return;
    for (uint32_t i = 0u; i < P_OVL_CLI_MAX_OVERLAYS; i++) {
        if (cli->surfs[i].shm) bs_ipc_shm_destroy(cli->surfs[i].shm);
    }
    bs_ipc_poller_destroy(cli->poller);
    bs_ipc_conn_close(cli->conn);
    bs_mem_host_free(NULL, cli);
}

int p_ovl_cli_create_overlay(p_ovl_cli_t *cli, const p_ovl_cli_create_desc_t *desc,
                              uint32_t *out_overlay_id) {
    if (!cli || !desc || !out_overlay_id || desc->width == 0u || desc->height == 0u ||
        desc->width > 8192u || desc->height > 8192u) {
        return P_OVL_CLI_ERR_INVALID;
    }
    *out_overlay_id = 0u;
    uint32_t pitch = ((desc->width * 4u) + 63u) & ~63u;
    uint64_t total = (uint64_t)pitch * (uint64_t)desc->height * 2ull;
    if (total == 0ull || total > (256ull * 1024ull * 1024ull)) return P_OVL_CLI_ERR_INVALID;

    char dir[192];
    if (p_ovl_wire_default_dir(dir, (uint32_t)sizeof(dir)) != 0) return P_OVL_CLI_ERR_IO;
    bs_ipc_shm_t *shm = bs_ipc_shm_create(dir, (size_t)total);
    if (!shm) return P_OVL_CLI_ERR_IO;

    p_ovl_msg_create_t req;
    (void)bs_mem_zero(NULL, &req, sizeof(req));
    req.width      = desc->width;
    req.height     = desc->height;
    req.pitch      = pitch;
    req.anchor     = desc->anchor;
    req.input_mode = desc->input_mode;
    req.z_order    = desc->z_order;
    req.opacity    = desc->opacity;
    req.shm_bytes  = (uint32_t)total;
    (void)bs_mem_copy(NULL, req.name, sizeof(req.name) - 1u, desc->name, sizeof(req.name) - 1u);

    bs_lock_lock(&cli->lock);
    cli_surface_t *slot = NULL;
    for (uint32_t i = 0u; i < P_OVL_CLI_MAX_OVERLAYS; i++) {
        if (cli->surfs[i].overlay_id == 0u) { slot = &cli->surfs[i]; break; }
    }
    int rc = P_OVL_CLI_ERR_FULL;
    p_ovl_msg_reply_t rep = { P_OVL_CLI_ERR_IO, 0u };
    if (slot) {
        if (p_ovl_wire_send(cli->conn, P_OVL_MSG_CREATE, &req, (uint32_t)sizeof(req), bs_ipc_shm_fd(shm)) == 0) {
            rc = cli_wait_reply_locked(cli, &rep);
            if (rc == P_OVL_CLI_OK && rep.status == 0 && rep.overlay_id != 0u) {
                slot->overlay_id = rep.overlay_id;
                slot->shm        = shm;
                slot->width      = desc->width;
                slot->height     = desc->height;
                slot->pitch      = pitch;
                slot->back_idx   = 0u;
                *out_overlay_id  = rep.overlay_id;
            } else if (rc == P_OVL_CLI_OK) {
                rc = rep.status;
            }
        } else {
            rc = P_OVL_CLI_ERR_IO;
        }
    }
    bs_lock_unlock(&cli->lock);
    if (rc == P_OVL_CLI_OK) bs_ipc_shm_release_fd(shm);
    else bs_ipc_shm_destroy(shm);
    return rc;
}

int p_ovl_cli_destroy_overlay(p_ovl_cli_t *cli, uint32_t overlay_id) {
    if (!cli || overlay_id == 0u) return P_OVL_CLI_ERR_INVALID;
    p_ovl_msg_destroy_t req = { overlay_id, 0u };
    p_ovl_msg_reply_t rep   = { 0, 0u };
    bs_lock_lock(&cli->lock);
    cli_surface_t *s = cli_find_surf_locked(cli, overlay_id);
    if (!s) { bs_lock_unlock(&cli->lock); return P_OVL_CLI_ERR_NOENT; }
    int rc = (p_ovl_wire_send(cli->conn, P_OVL_MSG_DESTROY, &req, (uint32_t)sizeof(req), NULL) == 0)
                 ? cli_wait_reply_locked(cli, &rep) : P_OVL_CLI_ERR_IO;
    if (s->shm) bs_ipc_shm_destroy(s->shm);
    (void)bs_mem_zero(NULL, s, sizeof(*s));
    bs_lock_unlock(&cli->lock);
    return (rc == P_OVL_CLI_OK) ? rep.status : rc;
}

void *p_ovl_cli_lock_pixels(p_ovl_cli_t *cli, uint32_t overlay_id,
                             uint32_t *out_pitch, uint32_t *out_w, uint32_t *out_h) {
    if (!cli || overlay_id == 0u) return NULL;
    void *ptr = NULL;
    bs_lock_lock(&cli->lock);
    cli_surface_t *s = cli_find_surf_locked(cli, overlay_id);
    void *base = (s && s->shm) ? bs_ipc_shm_data(s->shm) : NULL;
    if (base) {
        size_t fb = (size_t)s->pitch * (size_t)s->height;
        ptr = ((uint8_t *)base) + ((s->back_idx & 1u) ? fb : 0u);
        if (out_pitch) *out_pitch = s->pitch;
        if (out_w)     *out_w     = s->width;
        if (out_h)     *out_h     = s->height;
    }
    bs_lock_unlock(&cli->lock);
    return ptr;
}

int p_ovl_cli_present(p_ovl_cli_t *cli, uint32_t overlay_id,
                       uint32_t dirty_x, uint32_t dirty_y, uint32_t dirty_w, uint32_t dirty_h) {
    if (!cli || overlay_id == 0u) return P_OVL_CLI_ERR_INVALID;
    bs_lock_lock(&cli->lock);
    cli_surface_t *s = cli_find_surf_locked(cli, overlay_id);
    if (!s) { bs_lock_unlock(&cli->lock); return P_OVL_CLI_ERR_NOENT; }
    p_ovl_msg_present_t req = { overlay_id, s->back_idx & 1u, dirty_x, dirty_y, dirty_w, dirty_h };
    s->back_idx ^= 1u;
    int rc = (p_ovl_wire_send(cli->conn, P_OVL_MSG_PRESENT, &req, (uint32_t)sizeof(req), NULL) == 0)
                 ? P_OVL_CLI_OK : P_OVL_CLI_ERR_IO;
    bs_lock_unlock(&cli->lock);
    return rc;
}

static int cli_send_state(p_ovl_cli_t *cli, uint32_t overlay_id, uint32_t op,
                          uint32_t u32_val, float f0, float f1, float f2, float f3) {
    if (!cli || overlay_id == 0u) return P_OVL_CLI_ERR_INVALID;
    p_ovl_msg_set_state_t req = { overlay_id, op, u32_val, 0u, { f0, f1, f2, f3 } };
    p_ovl_msg_reply_t rep     = { 0, 0u };
    bs_lock_lock(&cli->lock);
    int rc = (p_ovl_wire_send(cli->conn, P_OVL_MSG_SET_STATE, &req, (uint32_t)sizeof(req), NULL) == 0)
                 ? cli_wait_reply_locked(cli, &rep) : P_OVL_CLI_ERR_IO;
    bs_lock_unlock(&cli->lock);
    return (rc == P_OVL_CLI_OK) ? rep.status : rc;
}

int p_ovl_cli_set_visible(p_ovl_cli_t *cli, uint32_t overlay_id, uint32_t visible) {
    return cli_send_state(cli, overlay_id, P_OVL_STATE_VISIBLE, visible ? 1u : 0u, 0.f, 0.f, 0.f, 0.f);
}

int p_ovl_cli_set_opacity(p_ovl_cli_t *cli, uint32_t overlay_id, float opacity) {
    return cli_send_state(cli, overlay_id, P_OVL_STATE_OPACITY, 0u, opacity, 0.f, 0.f, 0.f);
}

int p_ovl_cli_set_custom_rect(p_ovl_cli_t *cli, uint32_t overlay_id,
                               float x, float y, float w, float h) {
    return cli_send_state(cli, overlay_id, P_OVL_STATE_CUSTOM_RECT, 0u, x, y, w, h);
}

int p_ovl_cli_set_input_mode(p_ovl_cli_t *cli, uint32_t overlay_id, uint32_t input_mode) {
    return cli_send_state(cli, overlay_id, P_OVL_STATE_INPUT_MODE, input_mode, 0.f, 0.f, 0.f, 0.f);
}

int p_ovl_cli_set_hit_rects(p_ovl_cli_t *cli, uint32_t overlay_id,
                             const p_ovl_cli_rect_t *rects, uint32_t count) {
    if (!cli || overlay_id == 0u || count > P_OVL_CLI_MAX_HIT_RECTS || (count > 0u && !rects)) {
        return P_OVL_CLI_ERR_INVALID;
    }
    p_ovl_msg_hit_rects_t req;
    (void)bs_mem_zero(NULL, &req, sizeof(req));
    req.overlay_id = overlay_id;
    req.count      = count;
    for (uint32_t i = 0u; i < count; i++) {
        req.rects[i] = (p_ovl_wire_rect_t){ rects[i].x, rects[i].y, rects[i].w, rects[i].h };
    }
    p_ovl_msg_reply_t rep = { 0, 0u };
    bs_lock_lock(&cli->lock);
    int rc = (p_ovl_wire_send(cli->conn, P_OVL_MSG_SET_HIT_RECTS, &req, (uint32_t)sizeof(req), NULL) == 0)
                 ? cli_wait_reply_locked(cli, &rep) : P_OVL_CLI_ERR_IO;
    bs_lock_unlock(&cli->lock);
    return (rc == P_OVL_CLI_OK) ? rep.status : rc;
}

int p_ovl_cli_poll_event(p_ovl_cli_t *cli, p_ovl_cli_event_t *out_ev, uint32_t timeout_ms) {
    if (!cli || !out_ev) return P_OVL_CLI_ERR_INVALID;
    bs_lock_lock(&cli->lock);
    if (cli->ev_count > 0u) {
        (void)bs_mem_copy(NULL, out_ev, sizeof(*out_ev),
                          &cli->ev_ring[cli->ev_head], sizeof(*out_ev));
        cli->ev_head = (cli->ev_head + 1u) % CLI_EV_RING_CAP;
        cli->ev_count--;
        bs_lock_unlock(&cli->lock);
        return 1;
    }
    if (cli->closed) { bs_lock_unlock(&cli->lock); return P_OVL_CLI_ERR_IO; }
    bs_ipc_poller_t *poller = cli->poller;
    bs_lock_unlock(&cli->lock);

    bs_ipc_event_t ev;
    int32_t tmo = (timeout_ms > (uint32_t)INT32_MAX) ? INT32_MAX : (int32_t)timeout_ms;
    int n = bs_ipc_poller_wait(poller, &ev, 1u, tmo);
    if (n <= 0) return (n == 0) ? 0 : P_OVL_CLI_ERR_IO;

    uint8_t buf[P_OVL_WIRE_MAX_PAYLOAD];
    p_ovl_wire_hdr_t hdr;
    bs_ipc_fd_t *rx_fd = NULL;
    bs_lock_lock(&cli->lock);
    if (ev.kind == BS_IPC_EV_EOF) {
        cli->closed = 1;
        bs_lock_unlock(&cli->lock);
        return P_OVL_CLI_ERR_IO;
    }
    if (p_ovl_wire_recv(cli->conn, &hdr, buf, sizeof(buf), &rx_fd) != 0) {
        bs_ipc_fd_close(rx_fd);
        cli->closed = 1;
        bs_lock_unlock(&cli->lock);
        return P_OVL_CLI_ERR_IO;
    }
    bs_ipc_fd_close(rx_fd);
    if (hdr.type == P_OVL_MSG_EVENT && hdr.payload_len == sizeof(p_ovl_msg_event_t)) {
        cli_push_event_locked(cli, (const p_ovl_msg_event_t *)buf);
        (void)bs_mem_copy(NULL, out_ev, sizeof(*out_ev),
                          &cli->ev_ring[cli->ev_head], sizeof(*out_ev));
        cli->ev_head = (cli->ev_head + 1u) % CLI_EV_RING_CAP;
        cli->ev_count--;
        bs_lock_unlock(&cli->lock);
        return 1;
    }
    bs_lock_unlock(&cli->lock);
    return 0;
}
