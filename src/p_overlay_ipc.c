/*
 * Blacksmith/patrons/patron_overlay/src/p_overlay_ipc.c
 * Layer-3 kqueue Unix-socket IPC server with SCM_RIGHTS double-buffered shared
 * memory attachment, atomic JSON session discovery, non-blocking input push,
 * and instant SIGKILL/EOF overlay reclamation. ZERO polling, ZERO globals.
 */
#include "p_overlay_ipc.h"
#include "p_overlay_proto.h"
#include "bs_forge_runtime_contract.h"
#include "bs_bellows_ipc.h"
#include "bs_bellows_lock.h"
#include "bs_bellows_mem_ops.h"
#include "bs_bellows_os.h"

#include <stdio.h>
#include <string.h>

#define P_OVL_IPC_MAX_CLIENTS 8u

typedef struct ipc_attach {
    uint32_t      overlay_id;
    bs_ipc_shm_t *shm;
    uint32_t      width;
    uint32_t      height;
    uint32_t      pitch;
} ipc_attach_t;

typedef struct ipc_client {
    p_ovl_ipc_t   *owner;
    bs_ipc_conn_t *conn;
    uint32_t       in_use;
    bs_lock_t      send_lock;
    ipc_attach_t   att[P_OVL_MAX_SURFACES];
} ipc_client_t;

struct p_ovl_ipc {
    bs_mem_t            *mem;
    p_ovl_surface_mgr_t *surfs;
    bs_ipc_listener_t   *listener;
    bs_ipc_poller_t     *poller;
    bs_os_thread_t      *thread;
    int                  stop;
    bs_lock_t            lock;
    uint64_t             reclaimed;
    char                 dir_path[192];
    char                 sock_path[256];
    char                 json_path[256];
    char                 title[128];
    ipc_client_t         clients[P_OVL_IPC_MAX_CLIENTS];
};

static void ipc_send_nonblock_event(ipc_client_t *c, const p_ovl_msg_event_t *ev) {
    if (!c || !ev) return;
    struct {
        p_ovl_wire_hdr_t  hdr;
        p_ovl_msg_event_t body;
    } pkt;
    pkt.hdr.magic       = P_OVL_WIRE_MAGIC;
    pkt.hdr.version     = P_OVL_WIRE_VERSION;
    pkt.hdr.type        = P_OVL_MSG_EVENT;
    pkt.hdr.payload_len = (uint32_t)sizeof(pkt.body);
    pkt.body            = *ev;

    bs_lock_lock(&c->send_lock);
    if (c->in_use && c->conn) {
        (void)bs_ipc_send_nonblock(c->conn, &pkt, sizeof(pkt));
    }
    bs_lock_unlock(&c->send_lock);
}

static void ipc_on_overlay_input(void *user_ctx, uint32_t overlay_id, const p_overlay_input_t *inp) {
    ipc_client_t *c = (ipc_client_t *)user_ctx;
    if (!c || !inp) return;
    p_ovl_msg_event_t ev;
    (void)bs_mem_zero(NULL, &ev, sizeof(ev));
    ev.overlay_id = overlay_id;
    ev.x          = inp->pic_x;
    ev.y          = inp->pic_y;
    if (inp->kind == P_OVL_INP_GAMEPAD) {
        ev.type  = 5u; /* P_OVL_CLI_EV_GAMEPAD */
        ev.code  = inp->gamepad.player_index;
        ev.value = inp->gamepad.state.buttons;
    } else {
        uint32_t et = inp->input.event_type;
        switch (et) {
            case BS_INPUT_EVENT_MOUSEMOVE:
                ev.type = 1u;
                ev.code = inp->input.code;
                break;
            case BS_INPUT_EVENT_MOUSEDOWN:
            case BS_INPUT_EVENT_MOUSEUP:
                ev.type  = 2u;
                ev.code  = inp->input.code & 0xFFu;
                ev.value = (et == BS_INPUT_EVENT_MOUSEDOWN) ? 1u : 0u;
                break;
            case BS_INPUT_EVENT_MOUSEWHEEL:
                ev.type = 3u;
                ev.dx   = (float)inp->input.x;
                ev.dy   = (float)inp->input.y;
                break;
            case BS_INPUT_EVENT_KEYDOWN:
            case BS_INPUT_EVENT_KEYUP:
                ev.type  = 4u;
                ev.code  = inp->input.code;
                ev.value = (et == BS_INPUT_EVENT_KEYDOWN) ? 1u : 0u;
                break;
            default:
                return;
        }
    }
    ipc_send_nonblock_event(c, &ev);
}

static void ipc_send_reply(ipc_client_t *c, int32_t status, uint32_t overlay_id) {
    p_ovl_msg_reply_t rep = { status, overlay_id };
    bs_lock_lock(&c->send_lock);
    if (c->in_use && c->conn) {
        (void)p_ovl_wire_send(c->conn, P_OVL_MSG_REPLY, &rep, (uint32_t)sizeof(rep), NULL);
    }
    bs_lock_unlock(&c->send_lock);
}

static void ipc_detach_slot(p_ovl_ipc_t *ipc, ipc_attach_t *a) {
    if (!a || a->overlay_id == 0u) return;
    if (a->shm) bs_ipc_shm_destroy(a->shm);
    p_ovl_surf_destroy(ipc->surfs, a->overlay_id);
    (void)bs_mem_zero(ipc->mem, a, sizeof(*a));
}

static void ipc_drop_client(p_ovl_ipc_t *ipc, ipc_client_t *c) {
    if (!ipc || !c || !c->in_use) return;
    bs_ipc_conn_t *conn = NULL;
    bs_lock_lock(&c->send_lock);
    conn = c->conn;
    c->conn = NULL;
    c->in_use = 0u;
    bs_lock_unlock(&c->send_lock);
    bs_ipc_conn_close(conn);

    uint32_t owned = 0u;
    for (uint32_t i = 0u; i < P_OVL_MAX_SURFACES; i++) {
        if (c->att[i].overlay_id != 0u) {
            ipc_detach_slot(ipc, &c->att[i]);
            owned++;
        }
    }
    if (owned > 0u) __atomic_fetch_add(&ipc->reclaimed, 1ull, __ATOMIC_RELAXED);
}

static ipc_attach_t *ipc_find_att(ipc_client_t *c, uint32_t overlay_id) {
    for (uint32_t i = 0u; i < P_OVL_MAX_SURFACES; i++) {
        if (c->att[i].overlay_id == overlay_id && overlay_id != 0u) return &c->att[i];
    }
    return NULL;
}

static void ipc_handle_create(p_ovl_ipc_t *ipc, ipc_client_t *c, const void *buf, uint32_t len, bs_ipc_fd_t *fd) {
    if (len != sizeof(p_ovl_msg_create_t) || !fd) {
        bs_ipc_fd_close(fd);
        ipc_send_reply(c, P_OVL_ERR_INVALID, 0u);
        return;
    }
    const p_ovl_msg_create_t *m = (const p_ovl_msg_create_t *)buf;
    uint64_t frame_bytes = (uint64_t)m->pitch * (uint64_t)m->height;
    uint64_t min_shm = frame_bytes * 2ull;
    if (m->width == 0u || m->height == 0u || m->width > 8192u || m->height > 8192u ||
        m->pitch < m->width * 4u || min_shm == 0ull || (uint64_t)m->shm_bytes < min_shm ||
        m->shm_bytes > (256u * 1024u * 1024u)) {
        bs_ipc_fd_close(fd);
        ipc_send_reply(c, P_OVL_ERR_INVALID, 0u);
        return;
    }
    ipc_attach_t *slot = NULL;
    for (uint32_t i = 0u; i < P_OVL_MAX_SURFACES; i++) {
        if (c->att[i].overlay_id == 0u) { slot = &c->att[i]; break; }
    }
    if (!slot) {
        bs_ipc_fd_close(fd);
        ipc_send_reply(c, P_OVL_ERR_FULL, 0u);
        return;
    }
    bs_ipc_shm_t *shm = bs_ipc_shm_map_fd(fd, (size_t)m->shm_bytes, 0);
    if (!shm) {
        ipc_send_reply(c, P_OVL_ERR_IO, 0u);
        return;
    }
    p_overlay_create_desc_t desc;
    (void)bs_mem_zero(ipc->mem, &desc, sizeof(desc));
    desc.size         = (uint32_t)sizeof(desc);
    desc.surface_kind = P_OVL_SURFACE_CPU_BGRA;
    desc.anchor       = m->anchor;
    desc.z_order      = m->z_order;
    desc.width        = m->width;
    desc.height       = m->height;
    desc.pixel_format = BS_CORE_FMT_BGRA8_UNORM;
    desc.input_mode   = m->input_mode;
    desc.opacity      = m->opacity;
    desc.name         = m->name[0] ? m->name : "ipc_overlay";

    uint32_t oid = 0u;
    int rc = p_ovl_surf_create(ipc->surfs, &desc, ipc_on_overlay_input, c, &oid);
    if (rc != P_OVL_OK) {
        bs_ipc_shm_destroy(shm);
        ipc_send_reply(c, rc, 0u);
        return;
    }
    slot->overlay_id = oid;
    slot->shm        = shm;
    slot->width      = m->width;
    slot->height     = m->height;
    slot->pitch      = m->pitch;
    ipc_send_reply(c, P_OVL_OK, oid);
}

static void ipc_handle_destroy(p_ovl_ipc_t *ipc, ipc_client_t *c, const void *buf, uint32_t len, bs_ipc_fd_t *fd) {
    bs_ipc_fd_close(fd);
    if (len != sizeof(p_ovl_msg_destroy_t)) { ipc_send_reply(c, P_OVL_ERR_INVALID, 0u); return; }
    const p_ovl_msg_destroy_t *m = (const p_ovl_msg_destroy_t *)buf;
    ipc_attach_t *a = ipc_find_att(c, m->overlay_id);
    if (!a) { ipc_send_reply(c, P_OVL_ERR_NOENT, 0u); return; }
    ipc_detach_slot(ipc, a);
    ipc_send_reply(c, P_OVL_OK, m->overlay_id);
}

static void ipc_handle_present(p_ovl_ipc_t *ipc, ipc_client_t *c, const void *buf, uint32_t len, bs_ipc_fd_t *fd) {
    bs_ipc_fd_close(fd);
    if (len != sizeof(p_ovl_msg_present_t)) return;
    const p_ovl_msg_present_t *m = (const p_ovl_msg_present_t *)buf;
    ipc_attach_t *a = ipc_find_att(c, m->overlay_id);
    const void *base = (a && a->shm) ? bs_ipc_shm_data(a->shm) : NULL;
    if (!base) return;
    size_t frame_bytes = (size_t)a->pitch * (size_t)a->height;
    const uint8_t *src = ((const uint8_t *)base) + ((m->buf_idx & 1u) ? frame_bytes : 0u);
    (void)p_ovl_surf_upload_bgra(ipc->surfs, a->overlay_id, src, a->width, a->height, a->pitch,
                                  m->dirty_x, m->dirty_y, m->dirty_w, m->dirty_h, 0u);
}

static void ipc_handle_set_state(p_ovl_ipc_t *ipc, ipc_client_t *c, const void *buf, uint32_t len, bs_ipc_fd_t *fd) {
    bs_ipc_fd_close(fd);
    if (len != sizeof(p_ovl_msg_set_state_t)) { ipc_send_reply(c, P_OVL_ERR_INVALID, 0u); return; }
    const p_ovl_msg_set_state_t *m = (const p_ovl_msg_set_state_t *)buf;
    if (!ipc_find_att(c, m->overlay_id)) { ipc_send_reply(c, P_OVL_ERR_NOENT, 0u); return; }
    int rc = P_OVL_ERR_INVALID;
    switch (m->op) {
        case P_OVL_STATE_VISIBLE:
            rc = p_ovl_surf_set_visible(ipc->surfs, m->overlay_id, m->u32_val);
            break;
        case P_OVL_STATE_OPACITY:
            rc = p_ovl_surf_set_opacity(ipc->surfs, m->overlay_id, m->fval[0]);
            break;
        case P_OVL_STATE_CUSTOM_RECT:
            rc = p_ovl_surf_set_custom_rect(ipc->surfs, m->overlay_id,
                                             m->fval[0], m->fval[1], m->fval[2], m->fval[3]);
            break;
        case P_OVL_STATE_INPUT_MODE:
            rc = p_ovl_surf_set_input_mode(ipc->surfs, m->overlay_id, m->u32_val);
            break;
        default:
            break;
    }
    ipc_send_reply(c, rc, m->overlay_id);
}

static void ipc_handle_hit_rects(p_ovl_ipc_t *ipc, ipc_client_t *c, const void *buf, uint32_t len, bs_ipc_fd_t *fd) {
    bs_ipc_fd_close(fd);
    if (len != sizeof(p_ovl_msg_hit_rects_t)) { ipc_send_reply(c, P_OVL_ERR_INVALID, 0u); return; }
    const p_ovl_msg_hit_rects_t *m = (const p_ovl_msg_hit_rects_t *)buf;
    if (!ipc_find_att(c, m->overlay_id) || m->count > P_OVL_MAX_HIT_RECTS) {
        ipc_send_reply(c, P_OVL_ERR_INVALID, 0u);
        return;
    }
    p_ovl_rect_t rects[P_OVL_MAX_HIT_RECTS];
    for (uint32_t i = 0u; i < m->count; i++) {
        rects[i] = (p_ovl_rect_t){ m->rects[i].x, m->rects[i].y, m->rects[i].w, m->rects[i].h };
    }
    int rc = p_ovl_surf_set_hit_rects(ipc->surfs, m->overlay_id, rects, m->count);
    ipc_send_reply(c, rc, m->overlay_id);
}

typedef void (*ipc_handler_fn_t)(p_ovl_ipc_t *ipc, ipc_client_t *c, const void *buf, uint32_t len, bs_ipc_fd_t *fd);

static const ipc_handler_fn_t kIpcHandlers[P_OVL_MSG_REQ_COUNT] = {
    [P_OVL_MSG_CREATE]        = ipc_handle_create,
    [P_OVL_MSG_DESTROY]       = ipc_handle_destroy,
    [P_OVL_MSG_PRESENT]       = ipc_handle_present,
    [P_OVL_MSG_SET_STATE]     = ipc_handle_set_state,
    [P_OVL_MSG_SET_HIT_RECTS] = ipc_handle_hit_rects,
};

static void ipc_accept_client(p_ovl_ipc_t *ipc) {
    bs_ipc_conn_t *conn = bs_ipc_accept(ipc->listener);
    if (!conn) return;

    ipc_client_t *slot = NULL;
    for (uint32_t i = 0u; i < P_OVL_IPC_MAX_CLIENTS; i++) {
        if (!ipc->clients[i].in_use) { slot = &ipc->clients[i]; break; }
    }
    if (!slot) { bs_ipc_conn_close(conn); return; }

    (void)bs_mem_zero(ipc->mem, slot, sizeof(*slot));
    slot->owner     = ipc;
    slot->send_lock = (bs_lock_t)BS_LOCK_INIT;
    slot->conn      = conn;
    slot->in_use    = 1u;

    if (bs_ipc_poller_add_conn(ipc->poller, conn, slot) != 0) {
        ipc_drop_client(ipc, slot);
    }
}

static void ipc_server_thread(void *arg) {
    p_ovl_ipc_t *ipc = (p_ovl_ipc_t *)arg;
    uint8_t payload[P_OVL_WIRE_MAX_PAYLOAD];
    bs_ipc_event_t events[16];

    while (!__atomic_load_n(&ipc->stop, __ATOMIC_ACQUIRE)) {
        int n = bs_ipc_poller_wait(ipc->poller, events, 16u, -1);
        if (n < 0) break;
        for (int i = 0; i < n; i++) {
            if (events[i].kind == BS_IPC_EV_WAKE) return;
            if (events[i].kind == BS_IPC_EV_ACCEPT) {
                ipc_accept_client(ipc);
                continue;
            }
            ipc_client_t *c = (ipc_client_t *)events[i].udata;
            if (!c || !c->in_use) continue;
            if (events[i].kind == BS_IPC_EV_EOF) {
                ipc_drop_client(ipc, c);
                continue;
            }
            p_ovl_wire_hdr_t hdr;
            bs_ipc_fd_t *rx_fd = NULL;
            if (p_ovl_wire_recv(c->conn, &hdr, payload, sizeof(payload), &rx_fd) != 0) {
                ipc_drop_client(ipc, c);
                continue;
            }
            if (hdr.type < P_OVL_MSG_REQ_COUNT && kIpcHandlers[hdr.type]) {
                kIpcHandlers[hdr.type](ipc, c, payload, hdr.payload_len, rx_fd);
            } else {
                bs_ipc_fd_close(rx_fd);
            }
        }
    }
}

static int ipc_write_session_json(const p_ovl_ipc_t *ipc) {
    p_overlay_viewport_t vp;
    p_ovl_surf_get_viewport(ipc->surfs, &vp);

    char body[640];
    int n = snprintf(body, sizeof(body),
                     "{\"pid\":%u,\"sock_path\":\"%s\",\"title\":\"%s\",\"width\":%u,\"height\":%u}\n",
                     (unsigned)bs_os_pid(), ipc->sock_path, ipc->title, vp.view_w, vp.view_h);
    if (n <= 0 || (size_t)n >= sizeof(body)) return -1;
    if (bs_os_write_file_atomic(ipc->json_path, body, (size_t)n) != 0) return -1;
    (void)bs_os_chmod(ipc->json_path, 0600u);
    return 0;
}

static int ipc_bind_socket(p_ovl_ipc_t *ipc) {
    const char *env_dir = bs_forge_env_path("BS_OVERLAY_DIR");
    if (env_dir && env_dir[0]) {
        int nd = snprintf(ipc->dir_path, sizeof(ipc->dir_path), "%s", env_dir);
        if (nd <= 0 || (size_t)nd >= sizeof(ipc->dir_path)) return -1;
    } else if (p_ovl_wire_default_dir(ipc->dir_path, (uint32_t)sizeof(ipc->dir_path)) != 0) {
        return -1;
    }
    if (bs_os_mkdir_p(ipc->dir_path) != 0) return -1;
    (void)bs_os_chmod(ipc->dir_path, 0700u);

    uint64_t tag = (bs_forge_now_ns() ^ (uint64_t)(uintptr_t)ipc) & 0xFFFFull;
    int s1 = snprintf(ipc->sock_path, sizeof(ipc->sock_path), "%s/bs-ovl-%u-%04llx.sock",
                      ipc->dir_path, (unsigned)bs_os_pid(), (unsigned long long)tag);
    int s2 = snprintf(ipc->json_path, sizeof(ipc->json_path), "%s/bs-ovl-%u-%04llx.json",
                      ipc->dir_path, (unsigned)bs_os_pid(), (unsigned long long)tag);
    if (s1 <= 0 || (size_t)s1 >= sizeof(ipc->sock_path) || s2 <= 0 || (size_t)s2 >= sizeof(ipc->json_path)) {
        return -1;
    }
    ipc->listener = bs_ipc_listen(ipc->sock_path, 8u, 0600u);
    if (!ipc->listener) return -1;
    return ipc_write_session_json(ipc);
}

p_ovl_ipc_t *p_ovl_ipc_create(bs_mem_t *mem, p_ovl_surface_mgr_t *surfs,
                              const char *session_title) {
    if (!surfs) return NULL;
    p_ovl_ipc_t *ipc = (p_ovl_ipc_t *)bs_mem_host_calloc(mem, 1u, sizeof(*ipc));
    if (!ipc) return NULL;
    ipc->mem   = mem;
    ipc->surfs = surfs;
    ipc->lock  = (bs_lock_t)BS_LOCK_INIT;
    snprintf(ipc->title, sizeof(ipc->title), "%s",
             (session_title && session_title[0]) ? session_title : "Blacksmith");

    if (ipc_bind_socket(ipc) != 0) goto fail;
    ipc->poller = bs_ipc_poller_create();
    if (!ipc->poller) goto fail;
    if (bs_ipc_poller_add_listener(ipc->poller, ipc->listener, NULL) != 0) goto fail;
    ipc->thread = bs_os_thread_spawn(ipc_server_thread, ipc);
    if (!ipc->thread) goto fail;
    return ipc;

fail:
    p_ovl_ipc_destroy(ipc);
    return NULL;
}

void p_ovl_ipc_destroy(p_ovl_ipc_t *ipc) {
    if (!ipc) return;
    __atomic_store_n(&ipc->stop, 1, __ATOMIC_RELEASE);
    bs_ipc_poller_wake(ipc->poller);
    if (ipc->thread) {
        bs_os_thread_join(ipc->thread);
        ipc->thread = NULL;
    }
    for (uint32_t i = 0u; i < P_OVL_IPC_MAX_CLIENTS; i++) {
        if (ipc->clients[i].in_use) ipc_drop_client(ipc, &ipc->clients[i]);
    }
    bs_ipc_poller_destroy(ipc->poller);
    ipc->poller = NULL;
    bs_ipc_listener_close(ipc->listener);
    ipc->listener = NULL;
    if (ipc->json_path[0]) (void)bs_os_unlink(ipc->json_path);
    if (ipc->sock_path[0]) (void)bs_os_unlink(ipc->sock_path);
    bs_mem_t *mem = ipc->mem;
    bs_mem_host_free(mem, ipc);
}

int p_ovl_ipc_get_socket_path(const p_ovl_ipc_t *ipc, char *out_buf, uint32_t cap) {
    if (!ipc || !out_buf || cap == 0u || !ipc->sock_path[0]) return P_OVL_ERR_NOENT;
    int n = snprintf(out_buf, cap, "%s", ipc->sock_path);
    return (n > 0 && (uint32_t)n < cap) ? P_OVL_OK : P_OVL_ERR_INVALID;
}

void p_ovl_ipc_broadcast_viewport(p_ovl_ipc_t *ipc, const p_overlay_viewport_t *vp) {
    if (!ipc || !vp) return;
    p_ovl_msg_event_t ev;
    (void)bs_mem_zero(ipc->mem, &ev, sizeof(ev));
    ev.type   = 6u; /* P_OVL_CLI_EV_VIEWPORT */
    ev.x      = vp->pic_x;
    ev.y      = vp->pic_y;
    ev.dx     = vp->pic_w;
    ev.dy     = vp->pic_h;
    ev.view_w = vp->view_w;
    ev.view_h = vp->view_h;
    for (uint32_t i = 0u; i < P_OVL_IPC_MAX_CLIENTS; i++) {
        if (ipc->clients[i].in_use) ipc_send_nonblock_event(&ipc->clients[i], &ev);
    }
}

void p_ovl_ipc_get_stats(const p_ovl_ipc_t *ipc,
                          uint32_t *out_clients, uint64_t *out_reclaimed) {
    uint32_t active = 0u;
    if (ipc) {
        for (uint32_t i = 0u; i < P_OVL_IPC_MAX_CLIENTS; i++) {
            if (ipc->clients[i].in_use) active++;
        }
    }
    if (out_clients)   *out_clients   = active;
    if (out_reclaimed) *out_reclaimed = ipc ? __atomic_load_n(&ipc->reclaimed, __ATOMIC_RELAXED) : 0ull;
}
