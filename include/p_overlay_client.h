/*
 * Blacksmith/patrons/patron_overlay/include/p_overlay_client.h
 * Standalone Pure-C23 Out-of-Process Companion Overlay Client SDK.
 *
 * Links solely against libp_overlay_client.dylib (which depends only on
 * /usr/lib/libSystem.B.dylib). Designed for external companion processes such
 * as BlishHUD, WeMod, Swift apps, Electron/Node, Rust, or C++20 tools.
 *
 * Transport: Per-user Unix domain socket + capability-scoped SCM_RIGHTS shared
 * memory double-buffers with kqueue event waiting (zero polling, zero deprecated
 * global IOSurface IDs, instant kernel cleanup on companion crash/SIGKILL).
 *
 * ZERO Forge, Core, Window, Metal, Objective-C, AppKit, Vulkan, or Win32 headers.
 * ZERO static inline functions; ZERO mutable globals.
 */
#ifndef P_OVERLAY_CLIENT_H
#define P_OVERLAY_CLIENT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define P_OVL_CLI_ABI_VERSION   1u
#define P_OVL_CLI_MAX_HIT_RECTS 32u
#define P_OVL_CLI_MAX_OVERLAYS  8u

enum p_ovl_cli_status {
    P_OVL_CLI_OK          =  0,
    P_OVL_CLI_ERR_INVALID = -70,
    P_OVL_CLI_ERR_IO      = -71,
    P_OVL_CLI_ERR_FULL    = -72,
    P_OVL_CLI_ERR_NOENT   = -73,
    P_OVL_CLI_ERR_NOMEM   = -74,
    P_OVL_CLI_ERR_PROTO   = -75,
};

enum p_ovl_cli_input_mode {
    P_OVL_CLI_INPUT_PASSTHROUGH = 0u,
    P_OVL_CLI_INPUT_HITTEST     = 1u,
    P_OVL_CLI_INPUT_MODAL       = 2u,
};

enum p_ovl_cli_anchor {
    P_OVL_CLI_ANCHOR_FULL_PICTURE = 0u,
    P_OVL_CLI_ANCHOR_TOP_LEFT     = 1u,
    P_OVL_CLI_ANCHOR_TOP_RIGHT    = 2u,
    P_OVL_CLI_ANCHOR_BOTTOM_LEFT  = 3u,
    P_OVL_CLI_ANCHOR_BOTTOM_RIGHT = 4u,
    P_OVL_CLI_ANCHOR_TOP_CENTER   = 5u,
    P_OVL_CLI_ANCHOR_CENTER_RIGHT = 6u,
    P_OVL_CLI_ANCHOR_CENTER_LEFT  = 7u,
    P_OVL_CLI_ANCHOR_CUSTOM_RECT  = 8u,
};

enum p_ovl_cli_event_type {
    P_OVL_CLI_EV_NONE      = 0u,
    P_OVL_CLI_EV_MOUSEMOVE = 1u,
    P_OVL_CLI_EV_MOUSEBTN  = 2u,
    P_OVL_CLI_EV_SCROLL    = 3u,
    P_OVL_CLI_EV_KEY       = 4u,
    P_OVL_CLI_EV_GAMEPAD   = 5u,
    P_OVL_CLI_EV_VIEWPORT  = 6u,
    P_OVL_CLI_EV_CLOSED    = 7u,
};

typedef struct p_ovl_cli p_ovl_cli_t;

typedef struct p_ovl_cli_session {
    uint32_t pid;
    uint32_t width;
    uint32_t height;
    uint32_t reserved;
    char     sock_path[256];
    char     title[128];
} p_ovl_cli_session_t;

typedef struct p_ovl_cli_rect {
    float x;
    float y;
    float w;
    float h;
} p_ovl_cli_rect_t;

typedef struct p_ovl_cli_create_desc {
    uint32_t width;
    uint32_t height;
    uint32_t anchor;     /* enum p_ovl_cli_anchor */
    uint32_t input_mode; /* enum p_ovl_cli_input_mode */
    int32_t  z_order;
    float    opacity;    /* 0.0 -> default 1.0 */
    char     name[64];
} p_ovl_cli_create_desc_t;

typedef struct p_ovl_cli_event {
    uint32_t type;       /* enum p_ovl_cli_event_type */
    uint32_t overlay_id;
    uint32_t code;       /* Key code, mouse button, or gamepad player index */
    uint32_t value;      /* 1=down/pressed, 0=up/released, or gamepad buttons */
    uint32_t modifiers;
    uint32_t view_w;
    uint32_t view_h;
    uint32_t reserved;
    float    x;          /* Picture-relative pointer X (or viewport pic_x) */
    float    y;          /* Picture-relative pointer Y (or viewport pic_y) */
    float    dx;         /* Scroll/mouse delta X (or viewport pic_w) */
    float    dy;         /* Scroll/mouse delta Y (or viewport pic_h) */
} p_ovl_cli_event_t;

/* Discover active Blacksmith sessions (session_dir == NULL -> Darwin per-user dir). */
uint32_t      p_ovl_cli_list_sessions(const char *session_dir,
                                       p_ovl_cli_session_t *out_sessions,
                                       uint32_t cap);

p_ovl_cli_t *p_ovl_cli_connect(const char *sock_path);
void          p_ovl_cli_disconnect(p_ovl_cli_t *cli);

int   p_ovl_cli_create_overlay(p_ovl_cli_t *cli, const p_ovl_cli_create_desc_t *desc,
                                uint32_t *out_overlay_id);
int   p_ovl_cli_destroy_overlay(p_ovl_cli_t *cli, uint32_t overlay_id);

/* Lock current back-buffer BGRA8 pixel pointer; call present() after drawing. */
void *p_ovl_cli_lock_pixels(p_ovl_cli_t *cli, uint32_t overlay_id,
                             uint32_t *out_pitch, uint32_t *out_w, uint32_t *out_h);
int   p_ovl_cli_present(p_ovl_cli_t *cli, uint32_t overlay_id,
                         uint32_t dirty_x, uint32_t dirty_y,
                         uint32_t dirty_w, uint32_t dirty_h);

int   p_ovl_cli_set_visible(p_ovl_cli_t *cli, uint32_t overlay_id, uint32_t visible);
int   p_ovl_cli_set_opacity(p_ovl_cli_t *cli, uint32_t overlay_id, float opacity);
int   p_ovl_cli_set_custom_rect(p_ovl_cli_t *cli, uint32_t overlay_id,
                                 float x, float y, float w, float h);
int   p_ovl_cli_set_input_mode(p_ovl_cli_t *cli, uint32_t overlay_id, uint32_t input_mode);
int   p_ovl_cli_set_hit_rects(p_ovl_cli_t *cli, uint32_t overlay_id,
                               const p_ovl_cli_rect_t *rects, uint32_t count);

/* Event-driven kqueue input/viewport wait (timeout_ms == 0 -> non-blocking poll).
 * Returns 1 if an event was written to out_ev, 0 on timeout/empty, <0 on disconnect/error. */
int   p_ovl_cli_poll_event(p_ovl_cli_t *cli, p_ovl_cli_event_t *out_ev, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* P_OVERLAY_CLIENT_H */
