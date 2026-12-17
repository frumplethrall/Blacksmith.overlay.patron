/*
 * Blacksmith SDK Example 2: In-Process Clickable Overlay Widget Plugin (.dylib)
 * Pure C23 — zero AppKit, Metal, or ObjC headers.
 */
#include "bs_abi_patron_services.h"

#include <stdlib.h>
#include <string.h>

typedef struct widget_ctx {
    const p_overlay_service_v1_t *ovl;
    uint32_t                       overlay_id;
    uint32_t                       toggled;
} widget_ctx_t;

static void paint_widget(widget_ctx_t *w) {
    p_overlay_frame_map_t map;
    if (w->ovl->lock_cpu_frame(w->ovl->ctx, w->overlay_id, &map) != P_OVL_OK) return;
    uint32_t color = w->toggled ? 0xFF33DD66u : 0xFFDD6633u; /* BGRA8 */
    for (uint32_t y = 0u; y < map.height; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)map.pixels + (size_t)y * (size_t)map.pitch);
        for (uint32_t x = 0u; x < map.width; x++) row[x] = color;
    }
    (void)w->ovl->present_cpu_frame(w->ovl->ctx, w->overlay_id);
}

static void on_widget_input(void *user_ctx, uint32_t overlay_id, const p_overlay_input_t *ev) {
    widget_ctx_t *w = (widget_ctx_t *)user_ctx;
    if (!w || overlay_id != w->overlay_id || !ev || ev->kind != P_OVL_INP_HOST) return;
    if (ev->input.event_type == BS_INPUT_EVENT_MOUSEDOWN) {
        w->toggled ^= 1u;
        paint_widget(w);
    }
}

static int widget_init(const p_overlay_service_v1_t *ovl, void **out_ctx) {
    widget_ctx_t *w = (widget_ctx_t *)calloc(1u, sizeof(*w));
    if (!w) return P_OVL_ERR_NOMEM;
    w->ovl = ovl;

    p_overlay_create_desc_t d;
    memset(&d, 0, sizeof(d));
    d.size         = (uint32_t)sizeof(d);
    d.surface_kind = P_OVL_SURFACE_CPU_BGRA;
    d.anchor       = BS_OVERLAY_ANCHOR_CUSTOM_RECT;
    d.z_order      = 80;
    d.width        = 128u;
    d.height       = 48u;
    d.input_mode   = P_OVL_INPUT_HITTEST;
    d.opacity      = 0.92f;
    d.name         = "sdk_clickable_widget";
    if (ovl->create_overlay(ovl->ctx, &d, on_widget_input, w, &w->overlay_id) != P_OVL_OK) {
        free(w);
        return P_OVL_ERR_STATE;
    }
    p_ovl_rect_t rect = { 24.0f, 24.0f, 128.0f, 48.0f };
    (void)ovl->set_custom_rect(ovl->ctx, w->overlay_id, rect.x, rect.y, rect.w, rect.h);
    (void)ovl->set_hit_rects(ovl->ctx, w->overlay_id, &rect, 1u);
    paint_widget(w);
    *out_ctx = w;
    return P_OVL_OK;
}

static void widget_shutdown(void *vctx) {
    widget_ctx_t *w = (widget_ctx_t *)vctx;
    if (!w) return;
    if (w->ovl && w->overlay_id) w->ovl->destroy_overlay(w->ovl->ctx, w->overlay_id);
    free(w);
}

static const p_overlay_plugin_v1_t kWidgetPlugin = {
    .size        = (uint32_t)sizeof(p_overlay_plugin_v1_t),
    .abi_version = P_OVERLAY_PLUGIN_ABI_V1,
    .name        = "sdk.example.widget",
    .init        = widget_init,
    .shutdown    = widget_shutdown,
};

__attribute__((visibility("default")))
const p_overlay_plugin_v1_t *p_overlay_plugin_get_abi_v1(void) {
    return &kWidgetPlugin;
}
