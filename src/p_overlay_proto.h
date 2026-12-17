/*
 * Blacksmith/patrons/patron_overlay/src/p_overlay_proto.h
 * Internal Layer-0 binary IPC wire protocol shared between p_overlay_ipc.c
 * and p_overlay_client.c (zero Forge/Core/Window/Metal headers).
 */
#ifndef P_OVERLAY_PROTO_H
#define P_OVERLAY_PROTO_H

#include <stdint.h>

#define P_OVL_WIRE_MAGIC         0x4F564C31u /* 'OVL1' */
#define P_OVL_WIRE_VERSION       1u
#define P_OVL_WIRE_MAX_PAYLOAD   2048u
#define P_OVL_WIRE_MAX_HIT_RECTS 32u

enum p_ovl_wire_msg_type {
    P_OVL_MSG_CREATE        = 1u,
    P_OVL_MSG_DESTROY       = 2u,
    P_OVL_MSG_PRESENT       = 3u,
    P_OVL_MSG_SET_STATE     = 4u,
    P_OVL_MSG_SET_HIT_RECTS = 5u,
    P_OVL_MSG_REQ_COUNT     = 6u,
    P_OVL_MSG_REPLY         = 0x80u,
    P_OVL_MSG_EVENT         = 0x90u,
};

enum p_ovl_state_op {
    P_OVL_STATE_VISIBLE     = 1u,
    P_OVL_STATE_OPACITY     = 2u,
    P_OVL_STATE_CUSTOM_RECT = 3u,
    P_OVL_STATE_INPUT_MODE  = 4u,
};

typedef struct p_ovl_wire_hdr {
    uint32_t magic;
    uint32_t version;
    uint32_t type;
    uint32_t payload_len;
} p_ovl_wire_hdr_t;

typedef struct p_ovl_wire_rect {
    float x;
    float y;
    float w;
    float h;
} p_ovl_wire_rect_t;

typedef struct p_ovl_msg_create {
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t anchor;
    uint32_t input_mode;
    int32_t  z_order;
    float    opacity;
    uint32_t shm_bytes;
    char     name[64];
} p_ovl_msg_create_t;

typedef struct p_ovl_msg_destroy {
    uint32_t overlay_id;
    uint32_t reserved;
} p_ovl_msg_destroy_t;

typedef struct p_ovl_msg_present {
    uint32_t overlay_id;
    uint32_t buf_idx;
    uint32_t dirty_x;
    uint32_t dirty_y;
    uint32_t dirty_w;
    uint32_t dirty_h;
} p_ovl_msg_present_t;

typedef struct p_ovl_msg_set_state {
    uint32_t overlay_id;
    uint32_t op;      /* enum p_ovl_state_op */
    uint32_t u32_val;
    uint32_t reserved;
    float    fval[4];
} p_ovl_msg_set_state_t;

typedef struct p_ovl_msg_hit_rects {
    uint32_t           overlay_id;
    uint32_t           count;
    p_ovl_wire_rect_t rects[P_OVL_WIRE_MAX_HIT_RECTS];
} p_ovl_msg_hit_rects_t;

typedef struct p_ovl_msg_reply {
    int32_t  status;
    uint32_t overlay_id;
} p_ovl_msg_reply_t;

typedef struct p_ovl_msg_event {
    uint32_t type;
    uint32_t overlay_id;
    uint32_t code;
    uint32_t value;
    uint32_t modifiers;
    uint32_t view_w;
    uint32_t view_h;
    uint32_t reserved;
    float    x;
    float    y;
    float    dx;
    float    dy;
} p_ovl_msg_event_t;

/* Shared Layer-0 framing and SCM_RIGHTS socket helpers (p_overlay_wire.c). */
struct bs_ipc_conn;
struct bs_ipc_fd;

int  p_ovl_wire_send(struct bs_ipc_conn *conn, uint32_t type, const void *payload,
                     uint32_t len, const struct bs_ipc_fd *attach_fd);
int  p_ovl_wire_recv(struct bs_ipc_conn *conn, p_ovl_wire_hdr_t *out_hdr, void *payload_buf,
                     uint32_t buf_cap, struct bs_ipc_fd **out_fd);
int  p_ovl_wire_default_dir(char *out_buf, uint32_t cap);

#endif /* P_OVERLAY_PROTO_H */
