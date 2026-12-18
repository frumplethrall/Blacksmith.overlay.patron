/*
 * Blacksmith/patrons/patron_overlay/src/p_overlay_core.c
 * Tier-1 Forge Subsystem "overlay.v1" (ID 90): single owner of all in-process
 * overlay plugins, out-of-process IPC companion apps, and Wine/Ingress overlays.
 *
 * ZERO Metal/ObjC/AppKit/Vulkan/Win32 headers; ZERO globals; strict teardown order
 * (plugin shutdown -> IPC stop -> surface teardown -> dlclose strictly last).
 */
#include "p_overlay_contract.h"
#include "p_overlay_surfaces.h"
#include "p_overlay_input.h"
#include "p_overlay_ipc.h"
#include "bs_forge_runtime_contract.h"
#include "bs_bellows_lock.h"
#include "bs_bellows_mem_ops.h"
#include "bs_nibbler.h"
#include "bs_bellows_os.h"
#include "bs_forge_temper_contract.h"
#include "bs_forge_window_contract.h"

#include <string.h>

typedef struct ovl_plugin_slot {
    const p_overlay_plugin_v1_t *abi;
    void                         *plugin_ctx;
    bs_os_dl_t                   *dl_handle;
} ovl_plugin_slot_t;

typedef struct p_overlay_ctx {
    bs_mem_t                *mem;
    bs_nibbler_t            *nibbler;
    p_ovl_surface_mgr_t    *surfs;
    p_ovl_input_arb_t      *input_arb;
    p_ovl_ipc_t            *ipc;
    bs_lock_t                plugin_lock;
    uint32_t                 plugin_count;
    ovl_plugin_slot_t        plugins[P_OVL_MAX_PLUGINS];
    p_overlay_service_v1_t  service;
} p_overlay_ctx_t;

static int ovl_check_rc(const p_overlay_ctx_t *c, bs_nibbler_level_t lvl,
                        const char *rsn, uint32_t id, uint32_t gen, int rc, const char *fn) {
    if (rc != P_OVL_OK && c) {
        bs_nibbler_fault(c->nibbler, "subsys.overlay", lvl, rsn, fn, id, gen,
                         BS_NIB_FMT_I32, "rc", (uint32_t)rc);
    }
    return rc;
}

static int ovl_create(void *vctx, const p_overlay_create_desc_t *desc,
                      p_overlay_input_cb_t on_input, void *input_ctx, uint32_t *out_id) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    int rc = c ? p_ovl_surf_create(c->surfs, desc, on_input, input_ctx, out_id) : P_OVL_ERR_INVALID;
    return ovl_check_rc(c, BS_NIB_LEVEL_ERROR, "overlay_create_fail",
                        desc ? desc->surface_kind : 0u, desc ? desc->width : 0u, rc, __func__);
}

static void ovl_destroy(void *vctx, uint32_t id) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    if (c) p_ovl_surf_destroy(c->surfs, id);
}

static int ovl_lock_cpu(void *vctx, uint32_t id, p_overlay_frame_map_t *out_map) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    int rc = c ? p_ovl_surf_lock_cpu(c->surfs, id, out_map) : P_OVL_ERR_INVALID;
    return ovl_check_rc(c, BS_NIB_LEVEL_ERROR, "overlay_present_fail", id, 0u, rc, __func__);
}

static int ovl_present_cpu(void *vctx, uint32_t id) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    int rc = c ? p_ovl_surf_present_cpu(c->surfs, id) : P_OVL_ERR_INVALID;
    return ovl_check_rc(c, BS_NIB_LEVEL_ERROR, "overlay_present_fail", id, 0u, rc, __func__);
}

static int ovl_upload_bgra(void *vctx, uint32_t id, const void *px,
                           uint32_t w, uint32_t h, uint32_t pitch, uint32_t bottom_up) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    int rc = c ? p_ovl_surf_upload_bgra(c->surfs, id, px, w, h, pitch, 0u, 0u, 0u, 0u, bottom_up)
               : P_OVL_ERR_INVALID;
    return ovl_check_rc(c, BS_NIB_LEVEL_ERROR, "overlay_present_fail", id, w, rc, __func__);
}

static int ovl_get_gpu_tex(void *vctx, uint32_t id, p_overlay_gpu_tex_t *out_tex) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    int rc = c ? p_ovl_surf_get_gpu_tex(c->surfs, id, out_tex) : P_OVL_ERR_INVALID;
    return ovl_check_rc(c, BS_NIB_LEVEL_ERROR, "overlay_present_fail", id, 0u, rc, __func__);
}

static int ovl_present_gpu(void *vctx, uint32_t id) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    int rc = c ? p_ovl_surf_present_gpu(c->surfs, id) : P_OVL_ERR_INVALID;
    return ovl_check_rc(c, BS_NIB_LEVEL_ERROR, "overlay_present_fail", id, 0u, rc, __func__);
}

static int ovl_present_ext(void *vctx, uint32_t id, void *ioref, uint32_t w, uint32_t h) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    int rc = c ? p_ovl_surf_present_ext(c->surfs, id, ioref, w, h) : P_OVL_ERR_INVALID;
    return ovl_check_rc(c, BS_NIB_LEVEL_ERROR, "overlay_present_fail", id, w, rc, __func__);
}

static int ovl_present_mach(void *vctx, uint32_t id, uint32_t port, uint32_t w, uint32_t h) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    int rc = c ? p_ovl_surf_present_mach_port(c->surfs, id, port, w, h) : P_OVL_ERR_INVALID;
    return ovl_check_rc(c, BS_NIB_LEVEL_ERROR, "overlay_present_fail", id, port, rc, __func__);
}

static void *ovl_get_metal_layer(void *vctx, uint32_t id) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    return c ? p_ovl_surf_get_metal_layer(c->surfs, id) : NULL;
}

static int ovl_set_visible(void *vctx, uint32_t id, uint32_t vis) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    return c ? p_ovl_surf_set_visible(c->surfs, id, vis) : P_OVL_ERR_INVALID;
}

static int ovl_set_opacity(void *vctx, uint32_t id, float op) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    return c ? p_ovl_surf_set_opacity(c->surfs, id, op) : P_OVL_ERR_INVALID;
}

static int ovl_set_anchor(void *vctx, uint32_t id, uint32_t anchor) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    return c ? p_ovl_surf_set_anchor(c->surfs, id, anchor) : P_OVL_ERR_INVALID;
}

static int ovl_set_custom_rect(void *vctx, uint32_t id, float x, float y, float w, float h) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    return c ? p_ovl_surf_set_custom_rect(c->surfs, id, x, y, w, h) : P_OVL_ERR_INVALID;
}

static int ovl_set_input_mode(void *vctx, uint32_t id, uint32_t mode) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    return c ? p_ovl_surf_set_input_mode(c->surfs, id, mode) : P_OVL_ERR_INVALID;
}

static int ovl_set_hit_rects(void *vctx, uint32_t id, const p_ovl_rect_t *rects, uint32_t cnt) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    return c ? p_ovl_surf_set_hit_rects(c->surfs, id, rects, cnt) : P_OVL_ERR_INVALID;
}

static void ovl_get_viewport(const void *vctx, p_overlay_viewport_t *out_vp) {
    const p_overlay_ctx_t *c = (const p_overlay_ctx_t *)vctx;
    if (c) p_ovl_surf_get_viewport(c->surfs, out_vp);
}

static int ovl_attach_plugin(p_overlay_ctx_t *c, const p_overlay_plugin_v1_t *abi, bs_os_dl_t *dl) {
    if (!c || !abi || abi->size < (uint32_t)sizeof(*abi) ||
        abi->abi_version != P_OVERLAY_PLUGIN_ABI_V1 || !abi->init || !abi->shutdown) {
        return ovl_check_rc(c, BS_NIB_LEVEL_WARN, "overlay_plugin_fail", 0u, 0u, P_OVL_ERR_INVALID, __func__);
    }
    bs_lock_lock(&c->plugin_lock);
    if (c->plugin_count >= P_OVL_MAX_PLUGINS) {
        bs_lock_unlock(&c->plugin_lock);
        return ovl_check_rc(c, BS_NIB_LEVEL_WARN, "overlay_plugin_fail", c->plugin_count, 0u, P_OVL_ERR_FULL, __func__);
    }
    bs_lock_unlock(&c->plugin_lock);

    void *pctx = NULL;
    int rc = abi->init(&c->service, &pctx);
    if (rc != P_OVL_OK) return ovl_check_rc(c, BS_NIB_LEVEL_WARN, "overlay_plugin_fail", 1u, 0u, rc, __func__);

    bs_lock_lock(&c->plugin_lock);
    if (c->plugin_count >= P_OVL_MAX_PLUGINS) {
        bs_lock_unlock(&c->plugin_lock);
        abi->shutdown(pctx);
        return ovl_check_rc(c, BS_NIB_LEVEL_WARN, "overlay_plugin_fail", c->plugin_count, 0u, P_OVL_ERR_FULL, __func__);
    }
    c->plugins[c->plugin_count++] = (ovl_plugin_slot_t){ abi, pctx, dl };
    bs_lock_unlock(&c->plugin_lock);
    return P_OVL_OK;
}

static int ovl_register_plugin(void *vctx, const p_overlay_plugin_v1_t *plugin) {
    return ovl_attach_plugin((p_overlay_ctx_t *)vctx, plugin, NULL);
}

static int ovl_load_plugin(void *vctx, const char *dylib_path) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    if (!c || !dylib_path || !dylib_path[0]) {
        return ovl_check_rc(c, BS_NIB_LEVEL_WARN, "overlay_plugin_fail", 2u, 0u, P_OVL_ERR_INVALID, __func__);
    }
    bs_os_dl_t *dl = bs_os_dl_open(dylib_path);
    if (!dl) return ovl_check_rc(c, BS_NIB_LEVEL_WARN, "overlay_plugin_fail", 3u, 0u, P_OVL_ERR_IO, __func__);
    void *sym = bs_os_dl_sym(dl, P_OVERLAY_PLUGIN_EXPORT_SYMBOL);
    if (!sym) {
        bs_os_dl_close(dl);
        return ovl_check_rc(c, BS_NIB_LEVEL_WARN, "overlay_plugin_fail", 4u, 0u, P_OVL_ERR_NOENT, __func__);
    }
    p_overlay_plugin_entry_fn_t entry = NULL;
    (void)bs_mem_copy(c->mem, &entry, sizeof(entry), &sym, sizeof(entry));
    const p_overlay_plugin_v1_t *abi = entry ? entry() : NULL;
    int rc = ovl_attach_plugin(c, abi, dl);
    if (rc != P_OVL_OK) bs_os_dl_close(dl);
    return rc;
}

static int ovl_get_socket_path(const void *vctx, char *out_buf, uint32_t cap) {
    const p_overlay_ctx_t *c = (const p_overlay_ctx_t *)vctx;
    return (c && c->ipc) ? p_ovl_ipc_get_socket_path(c->ipc, out_buf, cap) : P_OVL_ERR_NOENT;
}

static void ovl_get_stats(const void *vctx, p_overlay_stats_t *out_stats) {
    if (!out_stats) return;
    (void)bs_mem_zero(NULL, out_stats, sizeof(*out_stats));
    const p_overlay_ctx_t *c = (const p_overlay_ctx_t *)vctx;
    if (!c) return;
    p_ovl_surf_get_stats(c->surfs, &out_stats->active_overlays, &out_stats->frames_presented);
    out_stats->events_consumed = p_ovl_input_get_consumed(c->input_arb);
    p_ovl_ipc_get_stats(c->ipc, &out_stats->active_ipc_clients, &out_stats->ipc_clients_reclaimed);
    p_overlay_ctx_t *mc = (p_overlay_ctx_t *)c;
    bs_lock_lock(&mc->plugin_lock);
    out_stats->active_plugins = mc->plugin_count;
    bs_lock_unlock(&mc->plugin_lock);
}

static void ovl_init_service_table(p_overlay_ctx_t *c) {
    c->service.size                       = (uint32_t)sizeof(c->service);
    c->service.abi_version                = P_OVERLAY_ABI_V1;
    c->service.ctx                        = c;
    c->service.create_overlay             = ovl_create;
    c->service.destroy_overlay            = ovl_destroy;
    c->service.lock_cpu_frame             = ovl_lock_cpu;
    c->service.present_cpu_frame          = ovl_present_cpu;
    c->service.upload_bgra_frame          = ovl_upload_bgra;
    c->service.get_gpu_texture            = ovl_get_gpu_tex;
    c->service.present_gpu_frame          = ovl_present_gpu;
    c->service.present_external_iosurface = ovl_present_ext;
    c->service.present_mach_port          = ovl_present_mach;
    c->service.get_metal_layer            = ovl_get_metal_layer;
    c->service.set_visible                = ovl_set_visible;
    c->service.set_opacity                = ovl_set_opacity;
    c->service.set_anchor                 = ovl_set_anchor;
    c->service.set_custom_rect            = ovl_set_custom_rect;
    c->service.set_input_mode             = ovl_set_input_mode;
    c->service.set_hit_rects              = ovl_set_hit_rects;
    c->service.get_viewport               = ovl_get_viewport;
    c->service.register_plugin            = ovl_register_plugin;
    c->service.load_plugin                = ovl_load_plugin;
    c->service.get_socket_path            = ovl_get_socket_path;
    c->service.get_stats                  = ovl_get_stats;
}

static void ovl_subsys_shutdown(void *vctx) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    if (!c) return;
    ovl_plugin_slot_t snaps[P_OVL_MAX_PLUGINS];
    uint32_t n = 0u;
    bs_lock_lock(&c->plugin_lock);
    n = c->plugin_count;
    if (n > 0u) {
        (void)bs_mem_copy(c->mem, snaps, sizeof(snaps), c->plugins, (size_t)n * sizeof(snaps[0]));
    }
    c->plugin_count = 0u;
    bs_lock_unlock(&c->plugin_lock);

    for (uint32_t i = n; i > 0u; i--) {
        if (snaps[i - 1u].abi && snaps[i - 1u].abi->shutdown) {
            snaps[i - 1u].abi->shutdown(snaps[i - 1u].plugin_ctx);
        }
    }
    if (c->ipc)       { p_ovl_ipc_destroy(c->ipc);          c->ipc       = NULL; }
    if (c->input_arb) { p_ovl_input_destroy(c->input_arb);  c->input_arb = NULL; }
    if (c->surfs)     { p_ovl_surf_destroy_mgr(c->surfs);   c->surfs     = NULL; }
    for (uint32_t i = n; i > 0u; i--) {
        if (snaps[i - 1u].dl_handle) bs_os_dl_close(snaps[i - 1u].dl_handle);
    }
    bs_mem_t *mem = c->mem;
    bs_mem_host_free(mem, c);
}

static int ovl_subsys_init(const bs_forge_services_v1_t *svc, void **out_ctx) {
    if (!svc || !out_ctx) return BS_FORGE_ERR_INVALID;
    bs_mem_t *mem = NULL;
    const bs_forge_resource_service_v1_t *res_svc    = bs_forge_lookup_resource_v1(svc);
    const bs_forge_window_service_v1_t   *win_svc    = bs_forge_lookup_window_v1(svc);
    const bs_forge_temper_service_v1_t   *temper_svc = bs_forge_lookup_temper_v1(svc);

    p_overlay_ctx_t *c = (p_overlay_ctx_t *)bs_mem_host_calloc(mem, 1u, sizeof(*c));
    if (!c) return BS_FORGE_ERR_NOMEM;
    c->mem         = mem;
    c->nibbler     = bs_forge_lookup_nibbler_v1(svc);
    c->plugin_lock = (bs_lock_t)BS_LOCK_INIT;
    c->surfs       = p_ovl_surf_create_mgr(mem, res_svc, win_svc, temper_svc);
    c->input_arb   = c->surfs ? p_ovl_input_create(mem, c->surfs) : NULL;
    if (!c->surfs || !c->input_arb) {
        ovl_subsys_shutdown(c);
        return BS_FORGE_ERR_NOMEM;
    }
    if (!bs_forge_env_bool("BS_OVERLAY_DISABLE_IPC", 0)) {
        c->ipc = p_ovl_ipc_create(mem, c->surfs, "Blacksmith");
        if (!c->ipc) (void)ovl_check_rc(c, BS_NIB_LEVEL_WARN, "overlay_ipc_fail", 0u, 0u, P_OVL_ERR_IO, __func__);
    }
    ovl_init_service_table(c);
    if (svc->size >= (uint32_t)sizeof(bs_forge_services_v1_t) && svc->register_capability) {
        bs_cap_desc_v1_t cap = {
            (uint32_t)sizeof(bs_cap_desc_v1_t), BS_CAP_DOMAIN_FEATURE,
            "feature.overlay", "overlay.builtin.1.0", BS_CAP_VERSION(1u, 0u, 0u),
            BS_CAP_PRIO_BUILTIN, P_OVERLAY_ABI_V1, 0u, &c->service
        };
        (void)svc->register_capability(svc->host_ctx, svc->self_service_id, &cap);
    }
    *out_ctx = c;
    return BS_FORGE_OK;
}

static int ovl_subsys_on_event(void *vctx, uint32_t kind, const void *body, uint32_t len) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    if (!c || !body) return BS_FORGE_OK;
    if (kind == BS_FORGE_EVENT_INPUT && len >= (uint32_t)sizeof(bs_input_event_t)) {
        return p_ovl_input_dispatch_host(c->input_arb, (const bs_input_event_t *)body);
    }
    if (kind == BS_FORGE_EVENT_GAMEPAD && len >= (uint32_t)sizeof(bs_gamepad_event_t)) {
        return p_ovl_input_dispatch_gamepad(c->input_arb, (const bs_gamepad_event_t *)body);
    }
    if (kind == BS_FORGE_EVENT_WINDOW && len >= (uint32_t)sizeof(bs_window_event_t)) {
        const bs_window_event_t *we = (const bs_window_event_t *)body;
        if (we->event_type == BS_WINDOW_EVENT_RESIZE) {
            p_overlay_viewport_t vp;
            p_ovl_surf_get_viewport(c->surfs, &vp);
            if (c->ipc) p_ovl_ipc_broadcast_viewport(c->ipc, &vp);
            ovl_plugin_slot_t snaps[P_OVL_MAX_PLUGINS];
            uint32_t n = 0u;
            bs_lock_lock(&c->plugin_lock);
            n = c->plugin_count;
            if (n > 0u) {
                (void)bs_mem_copy(c->mem, snaps, sizeof(snaps), c->plugins,
                                  (size_t)n * sizeof(snaps[0]));
            }
            bs_lock_unlock(&c->plugin_lock);
            for (uint32_t i = 0u; i < n; i++) {
                if (snaps[i].abi && snaps[i].abi->on_window_resize) {
                    snaps[i].abi->on_window_resize(snaps[i].plugin_ctx, &vp);
                }
            }
        }
    }
    return BS_FORGE_OK;
}

static void *ovl_subsys_query_service(void *vctx, const char *service_name) {
    p_overlay_ctx_t *c = (p_overlay_ctx_t *)vctx;
    if (!c || !service_name) return NULL;
    return (strcmp(service_name, P_OVERLAY_SERVICE_NAME) == 0) ? &c->service : NULL;
}

static const bs_forge_services_contract_v1_t kOverlaySubsysAbi = {
    .size          = (uint32_t)sizeof(bs_forge_services_contract_v1_t),
    .abi_version   = BS_FORGE_ABI_VERSION,
    .service_id     = P_OVERLAY_PATRON_ID,
    .name          = P_OVERLAY_SERVICE_NAME,
    .init          = ovl_subsys_init,
    .shutdown      = ovl_subsys_shutdown,
    .on_event      = ovl_subsys_on_event,
    .on_async_job   = NULL,
    .query_service  = ovl_subsys_query_service,
    .event_priority = BS_FORGE_PRIO_OVERLAY,
    .display_name   = "Blacksmith Overlay Compositor Patron",
};

const bs_forge_services_contract_v1_t *p_overlay_get_contract_v1(void) {
    return &kOverlaySubsysAbi;
}

const p_overlay_service_v1_t *p_overlay_lookup_v1(const bs_forge_services_v1_t *svc) {
    if (!svc || !svc->lookup_service) return NULL;
    const p_overlay_service_v1_t *ovl =
        (const p_overlay_service_v1_t *)svc->lookup_service(svc->host_ctx, P_OVERLAY_SERVICE_NAME);
    if (!ovl || ovl->abi_version != P_OVERLAY_ABI_V1 ||
        ovl->size < (uint32_t)sizeof(p_overlay_service_v1_t)) {
        return NULL;
    }
    return ovl;
}
