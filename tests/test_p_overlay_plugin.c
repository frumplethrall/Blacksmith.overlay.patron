/*
 * Blacksmith/patrons/patron_overlay/tests/test_p_overlay_plugin.c
 * Real dynamically loaded in-process overlay plugin (.dylib) implementing
 * p_overlay_plugin_v1_t: CPU BGRA + leased Metal 4 GPU texture + HITTEST rects.
 */
#include "p_overlay_contract.h"
#include "bs_bellows_mem_ops.h"

#include <stddef.h>
#include <stdint.h>

typedef struct demo_ovl_ctx {
    const p_overlay_service_v1_t *ovl;
    uint32_t                       cpu_id;
    uint32_t                       gpu_id;
    uint32_t                       hit_clicks;
} demo_ovl_ctx_t;

static void demo_on_input(void *user_ctx, uint32_t overlay_id, const p_overlay_input_t *ev) {
    demo_ovl_ctx_t *c = (demo_ovl_ctx_t *)user_ctx;
    if (!c || !ev || overlay_id != c->cpu_id) return;
    if (ev->kind == P_OVL_INP_HOST && ev->input.event_type == BS_INPUT_EVENT_MOUSEDOWN) {
        c->hit_clicks++;
    }
}

static int demo_init(const p_overlay_service_v1_t *ovl, void **out_ctx) {
    if (!ovl || !out_ctx) return P_OVL_ERR_INVALID;
    demo_ovl_ctx_t *c = (demo_ovl_ctx_t *)bs_mem_host_calloc(NULL, 1u, sizeof(*c));
    if (!c) return P_OVL_ERR_NOMEM;
    c->ovl = ovl;

    /* 1. CPU BGRA HITTEST overlay (z=50, hit rect {10,10,40,40}) */
    p_overlay_create_desc_t cd;
    (void)bs_mem_zero(NULL, &cd, sizeof(cd));
    cd.size         = (uint32_t)sizeof(cd);
    cd.surface_kind = P_OVL_SURFACE_CPU_BGRA;
    cd.anchor       = BS_OVERLAY_ANCHOR_CUSTOM_RECT;
    cd.z_order      = 50;
    cd.width        = 64u;
    cd.height       = 64u;
    cd.input_mode   = P_OVL_INPUT_HITTEST;
    cd.opacity      = 0.9f;
    cd.name         = "inproc_cpu_widget";
    if (ovl->create_overlay(ovl->ctx, &cd, demo_on_input, c, &c->cpu_id) != P_OVL_OK) {
        bs_mem_host_free(NULL, c);
        return P_OVL_ERR_STATE;
    }
    p_ovl_rect_t hr = { 10.0f, 10.0f, 40.0f, 40.0f };
    (void)ovl->set_custom_rect(ovl->ctx, c->cpu_id, 10.0f, 10.0f, 64.0f, 64.0f);
    (void)ovl->set_hit_rects(ovl->ctx, c->cpu_id, &hr, 1u);

    p_overlay_frame_map_t map;
    if (ovl->lock_cpu_frame(ovl->ctx, c->cpu_id, &map) != P_OVL_OK || !map.pixels) {
        ovl->destroy_overlay(ovl->ctx, c->cpu_id);
        bs_mem_host_free(NULL, c);
        return P_OVL_ERR_IO;
    }
    for (uint32_t y = 0u; y < map.height; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)map.pixels + (size_t)y * (size_t)map.pitch);
        for (uint32_t x = 0u; x < map.width; x++) row[x] = 0xFF00AAFFu;
    }
    (void)ovl->present_cpu_frame(ovl->ctx, c->cpu_id);

    /* 2. GPU Texture PASSTHROUGH overlay (z=40, Option A via "forge.resource.v1") */
    p_overlay_create_desc_t gd;
    (void)bs_mem_zero(NULL, &gd, sizeof(gd));
    gd.size         = (uint32_t)sizeof(gd);
    gd.surface_kind = P_OVL_SURFACE_GPU_TEX;
    gd.anchor       = BS_OVERLAY_ANCHOR_TOP_RIGHT;
    gd.z_order      = 40;
    gd.width        = 64u;
    gd.height       = 64u;
    gd.input_mode   = P_OVL_INPUT_PASSTHROUGH;
    gd.opacity      = 1.0f;
    gd.name         = "inproc_gpu_widget";
    if (ovl->create_overlay(ovl->ctx, &gd, NULL, NULL, &c->gpu_id) != P_OVL_OK) {
        ovl->destroy_overlay(ovl->ctx, c->cpu_id);
        bs_mem_host_free(NULL, c);
        return P_OVL_ERR_STATE;
    }
    p_overlay_gpu_tex_t gt;
    if (ovl->get_gpu_texture(ovl->ctx, c->gpu_id, &gt) != P_OVL_OK ||
        !BS_TEX_ID_IS_VALID(gt.tex_id)) {
        ovl->destroy_overlay(ovl->ctx, c->gpu_id);
        ovl->destroy_overlay(ovl->ctx, c->cpu_id);
        bs_mem_host_free(NULL, c);
        return P_OVL_ERR_STATE;
    }
    (void)ovl->present_gpu_frame(ovl->ctx, c->gpu_id);

    *out_ctx = c;
    return P_OVL_OK;
}

static void demo_shutdown(void *vctx) {
    demo_ovl_ctx_t *c = (demo_ovl_ctx_t *)vctx;
    if (!c) return;
    if (c->ovl) {
        if (c->gpu_id) c->ovl->destroy_overlay(c->ovl->ctx, c->gpu_id);
        if (c->cpu_id) c->ovl->destroy_overlay(c->ovl->ctx, c->cpu_id);
    }
    bs_mem_host_free(NULL, c);
}

static const p_overlay_plugin_v1_t kDemoOverlayPlugin = {
    .size             = (uint32_t)sizeof(p_overlay_plugin_v1_t),
    .abi_version      = P_OVERLAY_PLUGIN_ABI_V1,
    .name             = "test.overlay.inproc",
    .init             = demo_init,
    .shutdown         = demo_shutdown,
    .on_window_resize = NULL,
    .on_hotkey        = NULL,
};

__attribute__((visibility("default")))
const p_overlay_plugin_v1_t *p_overlay_plugin_get_abi_v1(void) {
    return &kDemoOverlayPlugin;
}
