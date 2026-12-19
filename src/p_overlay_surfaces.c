/*
 * Blacksmith/patrons/patron_overlay/src/p_overlay_surfaces.c
 * Layer-1 overlay surface lifecycle: Bellows IOSurfaces + Option A Metal 4
 * textures via "forge.resource.v1" + Tell-Don't-Ask host.window.v1 compositing. ZERO globals.
 */
#include "p_overlay_surfaces.h"
#include "bs_bellows_lock.h"
#include "bs_bellows_mem_ops.h"
#include "bs_forge_temper_contract.h"

#include <stdio.h>
#include <string.h>

typedef struct p_ovl_slot {
    uint32_t              in_use;
    uint32_t              id;
    uint32_t              surface_kind;
    uint32_t              anchor;
    int32_t               z_order;
    uint32_t              width;
    uint32_t              height;
    uint32_t              pixel_format;
    uint32_t              visible;
    uint32_t              input_mode;
    float                 opacity;
    uint32_t              has_custom_rect;
    p_ovl_rect_t         custom_rect;
    uint32_t              hit_count;
    p_ovl_rect_t         hit_rects[P_OVL_MAX_HIT_RECTS];
    p_overlay_input_cb_t on_input;
    void                 *input_ctx;
    bs_overlay_id_t       win_ovl_id;
    bs_mem_iosurface_t   *iosurf[2];
    bs_tex_id             tex_id[2];
    uint32_t              back_idx;
    uint32_t              cpu_locked;
    bs_mem_iosurface_t   *imported_surf;
    char                  name[64];
} p_ovl_slot_t;

struct p_ovl_surface_mgr {
    bs_mem_t                             *mem;
    const bs_forge_resource_service_v1_t *res_svc;
    const bs_forge_window_service_v1_t   *win_svc;
    const bs_forge_temper_service_v1_t   *temper_svc;
    bs_lock_t                             lock;
    uint32_t                              next_id;
    uint64_t                              frames_presented;
    p_ovl_slot_t                         slots_arr[P_OVL_MAX_SURFACES];
};

static int mgr_has_window(const p_ovl_surface_mgr_t *mgr) {
    return (mgr && mgr->win_svc && mgr->win_svc->has_window &&
            mgr->win_svc->has_window(mgr->win_svc->ctx)) ? 1 : 0;
}

static p_ovl_slot_t *find_slot_locked(p_ovl_surface_mgr_t *mgr, uint32_t id) {
    if (!mgr || id == 0u) return NULL;
    for (uint32_t i = 0u; i < P_OVL_MAX_SURFACES; i++) {
        if (mgr->slots_arr[i].in_use && mgr->slots_arr[i].id == id) {
            return &mgr->slots_arr[i];
        }
    }
    return NULL;
}

static void release_slot_resources(p_ovl_surface_mgr_t *mgr, p_ovl_slot_t *s) {
    if (!mgr || !s) return;
    if (s->win_ovl_id != 0u && mgr_has_window(mgr) && mgr->win_svc->overlay_destroy) {
        mgr->win_svc->overlay_destroy(mgr->win_svc->ctx, s->win_ovl_id);
        s->win_ovl_id = 0u;
    }
    for (uint32_t b = 0u; b < 2u; b++) {
        if (BS_TEX_ID_IS_VALID(s->tex_id[b])) {
            if (mgr->res_svc && mgr->res_svc->res && mgr->res_svc->vt &&
                mgr->res_svc->vt->destroy_tex) {
                mgr->res_svc->vt->destroy_tex(mgr->res_svc->res, s->tex_id[b], 0ull);
            }
            s->tex_id[b] = (bs_tex_id){ 0ull };
        }
        if (s->iosurf[b]) {
            if (s->cpu_locked && b == s->back_idx) {
                bs_mem_iosurface_unlock(s->iosurf[b], 0u);
                s->cpu_locked = 0u;
            }
            bs_mem_iosurface_destroy(s->iosurf[b]);
            s->iosurf[b] = NULL;
        }
    }
    if (s->imported_surf) {
        bs_mem_iosurface_destroy(s->imported_surf);
        s->imported_surf = NULL;
    }
}

static bs_overlay_id_t ovl_create_win_slot(const p_ovl_surface_mgr_t *mgr,
                                           const p_ovl_slot_t *s) {
    if (!mgr || !s || !mgr_has_window(mgr) || !mgr->win_svc->overlay_create) return 0u;
    bs_overlay_desc_t wd;
    (void)bs_mem_zero(mgr->mem, &wd, sizeof(wd));
    wd.kind    = (s->surface_kind == P_OVL_SURFACE_METAL_LAYER)
                     ? BS_OVERLAY_KIND_METAL_LAYER : BS_OVERLAY_KIND_IOSURFACE;
    wd.anchor  = s->anchor;
    wd.z_order = s->z_order;
    wd.width   = s->width;
    wd.height  = s->height;
    wd.name    = s->name[0] ? s->name : NULL;
    bs_overlay_id_t wid = mgr->win_svc->overlay_create(mgr->win_svc->ctx, &wd);
    if (wid == 0u) return 0u;
    if (!s->visible && mgr->win_svc->overlay_set_visible) {
        mgr->win_svc->overlay_set_visible(mgr->win_svc->ctx, wid, 0u);
    }
    if (s->opacity < 0.999f && mgr->win_svc->overlay_set_opacity) {
        mgr->win_svc->overlay_set_opacity(mgr->win_svc->ctx, wid, s->opacity);
    }
    if (s->has_custom_rect && mgr->win_svc->overlay_set_custom_rect) {
        mgr->win_svc->overlay_set_custom_rect(mgr->win_svc->ctx, wid,
                                              s->custom_rect.x, s->custom_rect.y,
                                              s->custom_rect.w, s->custom_rect.h);
    }
    if (s->input_mode == P_OVL_INPUT_MODAL && mgr->win_svc->overlay_set_interactive) {
        mgr->win_svc->overlay_set_interactive(mgr->win_svc->ctx, wid, 1u);
    }
    return wid;
}

static bs_overlay_id_t ovl_ensure_win_slot(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id) {
    if (!mgr || overlay_id == 0u || !mgr_has_window(mgr) || !mgr->win_svc->overlay_create) {
        return 0u;
    }
    p_ovl_slot_t snap;
    int need = 0;
    bs_overlay_id_t wid = 0u;
    bs_lock_lock(&mgr->lock);
    p_ovl_slot_t *s = find_slot_locked(mgr, overlay_id);
    if (s) {
        wid = s->win_ovl_id;
        if (wid == 0u) {
            (void)bs_mem_copy(mgr->mem, &snap, sizeof(snap), s, sizeof(snap));
            need = 1;
        }
    }
    bs_lock_unlock(&mgr->lock);
    if (!need) return wid;

    bs_overlay_id_t created = ovl_create_win_slot(mgr, &snap);
    if (created == 0u) return 0u;

    int keep = 0;
    bs_lock_lock(&mgr->lock);
    s = find_slot_locked(mgr, overlay_id);
    if (s && s->win_ovl_id == 0u) {
        s->win_ovl_id = created;
        wid = created;
        keep = 1;
    } else if (s) {
        wid = s->win_ovl_id;
    }
    bs_lock_unlock(&mgr->lock);
    if (!keep && mgr->win_svc->overlay_destroy) {
        mgr->win_svc->overlay_destroy(mgr->win_svc->ctx, created);
    }
    return wid;
}

static int init_slot_backing(p_ovl_surface_mgr_t *mgr, p_ovl_slot_t *s) {
    if (s->surface_kind != P_OVL_SURFACE_CPU_BGRA && s->surface_kind != P_OVL_SURFACE_GPU_TEX) {
        return P_OVL_OK;
    }
    const bs_temper_profile_t *tp = mgr->temper_svc ? mgr->temper_svc->profile : NULL;
    for (uint32_t b = 0u; b < 2u; b++) {
        s->iosurf[b] = bs_mem_iosurface_create_for_temper(
            mgr->mem, tp, s->width, s->height, s->pixel_format);
        if (!s->iosurf[b]) return P_OVL_ERR_NOMEM;
        if (s->surface_kind == P_OVL_SURFACE_GPU_TEX) {
            if (!mgr->res_svc || !mgr->res_svc->res || !mgr->res_svc->vt ||
                !mgr->res_svc->vt->create_tex_from_iosurface) {
                return P_OVL_ERR_STATE;
            }
            bs_core_texture_desc_t td;
            (void)bs_mem_zero(mgr->mem, &td, sizeof(td));
            td.width        = s->width;
            td.height       = s->height;
            td.pixel_format = s->pixel_format;
            td.mip_levels   = 1u;
            td.sample_count = 1u;
            td.usage_flags  = 1u | 2u | 4u; /* shader read | shader write | render target */
            void *ioref = bs_mem_iosurface_ref(s->iosurf[b]);
            s->tex_id[b] = mgr->res_svc->vt->create_tex_from_iosurface(mgr->res_svc->res, &td, ioref);
            if (!BS_TEX_ID_IS_VALID(s->tex_id[b])) return P_OVL_ERR_NOMEM;
        }
    }
    return P_OVL_OK;
}

p_ovl_surface_mgr_t *p_ovl_surf_create_mgr(bs_mem_t *mem,
                                             const bs_forge_resource_service_v1_t *res_svc,
                                             const bs_forge_window_service_v1_t *win_svc,
                                             const bs_forge_temper_service_v1_t *temper_svc) {
    p_ovl_surface_mgr_t *mgr = (p_ovl_surface_mgr_t *)bs_mem_host_calloc(mem, 1u, sizeof(*mgr));
    if (!mgr) return NULL;
    mgr->mem        = mem;
    mgr->res_svc    = res_svc;
    mgr->win_svc    = win_svc;
    mgr->temper_svc = temper_svc;
    mgr->lock       = (bs_lock_t)BS_LOCK_INIT;
    mgr->next_id = 1u;
    return mgr;
}

void p_ovl_surf_destroy_mgr(p_ovl_surface_mgr_t *mgr) {
    if (!mgr) return;
    p_ovl_slot_t copy[P_OVL_MAX_SURFACES];
    bs_lock_lock(&mgr->lock);
    (void)bs_mem_copy(mgr->mem, copy, sizeof(copy), mgr->slots_arr, sizeof(copy));
    (void)bs_mem_zero(mgr->mem, mgr->slots_arr, sizeof(mgr->slots_arr));
    bs_lock_unlock(&mgr->lock);
    for (uint32_t i = 0u; i < P_OVL_MAX_SURFACES; i++) {
        if (copy[i].in_use) release_slot_resources(mgr, &copy[i]);
    }
    bs_mem_t *mem = mgr->mem;
    bs_mem_host_free(mem, mgr);
}

int p_ovl_surf_create(p_ovl_surface_mgr_t *mgr, const p_overlay_create_desc_t *desc,
                       p_overlay_input_cb_t on_input, void *input_ctx,
                       uint32_t *out_overlay_id) {
    if (!mgr || !desc || !out_overlay_id || desc->surface_kind > P_OVL_SURFACE_METAL_LAYER ||
        desc->anchor >= BS_OVERLAY_ANCHOR_COUNT || desc->input_mode > P_OVL_INPUT_MODAL) {
        return P_OVL_ERR_INVALID;
    }
    *out_overlay_id = 0u;

    p_ovl_slot_t tmp;
    (void)bs_mem_zero(mgr->mem, &tmp, sizeof(tmp));
    tmp.in_use       = 1u;
    tmp.surface_kind = desc->surface_kind;
    tmp.anchor       = desc->anchor;
    tmp.z_order      = desc->z_order;
    tmp.width        = desc->width ? desc->width : 256u;
    tmp.height       = desc->height ? desc->height : 256u;
    if (mgr->temper_svc && mgr->temper_svc->vt && mgr->temper_svc->vt->validate_tex_dims &&
        !mgr->temper_svc->vt->validate_tex_dims(mgr->temper_svc->temper,
                                                BS_TEMPER_TEX_DIM_2D,
                                                tmp.width, tmp.height, 1u)) {
        return P_OVL_ERR_INVALID;
    }
    tmp.pixel_format = desc->pixel_format ? desc->pixel_format : BS_CORE_FMT_BGRA8_UNORM;
    tmp.visible      = 1u;
    tmp.input_mode   = desc->input_mode;
    tmp.opacity      = (desc->opacity > 0.0f && desc->opacity <= 1.0f) ? desc->opacity : 1.0f;
    tmp.on_input     = on_input;
    tmp.input_ctx    = input_ctx;
    if (desc->name && desc->name[0]) {
        snprintf(tmp.name, sizeof(tmp.name), "%s", desc->name);
    }

    int rc = init_slot_backing(mgr, &tmp);
    if (rc != P_OVL_OK) {
        release_slot_resources(mgr, &tmp);
        return rc;
    }
    if (mgr_has_window(mgr) && mgr->win_svc->overlay_create) {
        tmp.win_ovl_id = ovl_create_win_slot(mgr, &tmp);
        if (tmp.win_ovl_id == 0u) {
            release_slot_resources(mgr, &tmp);
            return P_OVL_ERR_FULL;
        }
    }

    bs_lock_lock(&mgr->lock);
    p_ovl_slot_t *dst = NULL;
    for (uint32_t i = 0u; i < P_OVL_MAX_SURFACES; i++) {
        if (!mgr->slots_arr[i].in_use) { dst = &mgr->slots_arr[i]; break; }
    }
    if (!dst) {
        bs_lock_unlock(&mgr->lock);
        release_slot_resources(mgr, &tmp);
        return P_OVL_ERR_FULL;
    }
    tmp.id = mgr->next_id++;
    if (mgr->next_id == 0u) mgr->next_id = 1u;
    (void)bs_mem_copy(mgr->mem, dst, sizeof(*dst), &tmp, sizeof(tmp));
    *out_overlay_id = tmp.id;
    bs_lock_unlock(&mgr->lock);
    return P_OVL_OK;
}

void p_ovl_surf_destroy(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id) {
    if (!mgr || overlay_id == 0u) return;
    p_ovl_slot_t victim;
    int found = 0;
    bs_lock_lock(&mgr->lock);
    p_ovl_slot_t *s = find_slot_locked(mgr, overlay_id);
    if (s) {
        (void)bs_mem_copy(mgr->mem, &victim, sizeof(victim), s, sizeof(victim));
        (void)bs_mem_zero(mgr->mem, s, sizeof(*s));
        found = 1;
    }
    bs_lock_unlock(&mgr->lock);
    if (found) release_slot_resources(mgr, &victim);
}

int p_ovl_surf_lock_cpu(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id,
                         p_overlay_frame_map_t *out_map) {
    if (!mgr || !out_map) return P_OVL_ERR_INVALID;
    bs_lock_lock(&mgr->lock);
    p_ovl_slot_t *s = find_slot_locked(mgr, overlay_id);
    if (!s || s->surface_kind != P_OVL_SURFACE_CPU_BGRA || s->cpu_locked || !s->iosurf[s->back_idx]) {
        bs_lock_unlock(&mgr->lock);
        return P_OVL_ERR_STATE;
    }
    uint32_t pitch = 0u;
    void *px = bs_mem_iosurface_lock(s->iosurf[s->back_idx], 0u, &pitch);
    if (!px) {
        bs_lock_unlock(&mgr->lock);
        return P_OVL_ERR_IO;
    }
    s->cpu_locked      = 1u;
    out_map->pixels     = px;
    out_map->width      = s->width;
    out_map->height     = s->height;
    out_map->pitch      = pitch;
    out_map->buffer_idx = s->back_idx;
    bs_lock_unlock(&mgr->lock);
    return P_OVL_OK;
}

int p_ovl_surf_present_cpu(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id) {
    if (!mgr) return P_OVL_ERR_INVALID;
    bs_overlay_id_t wid = 0u;
    void *ioref = NULL;
    uint32_t w = 0u, h = 0u;
    bs_lock_lock(&mgr->lock);
    p_ovl_slot_t *s = find_slot_locked(mgr, overlay_id);
    if (!s || s->surface_kind != P_OVL_SURFACE_CPU_BGRA || !s->cpu_locked || !s->iosurf[s->back_idx]) {
        bs_lock_unlock(&mgr->lock);
        return P_OVL_ERR_STATE;
    }
    bs_mem_iosurface_unlock(s->iosurf[s->back_idx], 0u);
    s->cpu_locked = 0u;
    ioref = bs_mem_iosurface_ref(s->iosurf[s->back_idx]);
    wid   = s->win_ovl_id;
    w     = s->width;
    h     = s->height;
    s->back_idx ^= 1u;
    mgr->frames_presented++;
    bs_lock_unlock(&mgr->lock);

    if (wid == 0u) wid = ovl_ensure_win_slot(mgr, overlay_id);
    if (wid != 0u && ioref && mgr_has_window(mgr) && mgr->win_svc->overlay_present_iosurface) {
        (void)mgr->win_svc->overlay_present_iosurface(mgr->win_svc->ctx, wid, ioref, w, h);
    }
    return P_OVL_OK;
}

int p_ovl_surf_upload_bgra(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id,
                            const void *src_pixels, uint32_t width, uint32_t height,
                            uint32_t src_pitch, uint32_t dirty_x, uint32_t dirty_y,
                            uint32_t dirty_w, uint32_t dirty_h, uint32_t bottom_up) {
    if (!mgr || !src_pixels || width == 0u || height == 0u || src_pitch < width * 4u) {
        return P_OVL_ERR_INVALID;
    }
    p_overlay_frame_map_t map;
    int rc = p_ovl_surf_lock_cpu(mgr, overlay_id, &map);
    if (rc != P_OVL_OK) return rc;

    uint32_t cw = (width < map.width) ? width : map.width;
    uint32_t ch = (height < map.height) ? height : map.height;
    uint32_t x0 = (dirty_w > 0u && dirty_x < cw) ? dirty_x : 0u;
    uint32_t y0 = (dirty_h > 0u && dirty_y < ch) ? dirty_y : 0u;
    uint32_t x1 = (dirty_w > 0u && x0 + dirty_w < cw) ? (x0 + dirty_w) : cw;
    uint32_t y1 = (dirty_h > 0u && y0 + dirty_h < ch) ? (y0 + dirty_h) : ch;
    uint32_t row_bytes = (x1 > x0) ? ((x1 - x0) * 4u) : 0u;
    const uint8_t *src = (const uint8_t *)src_pixels;
    uint8_t *dst       = (uint8_t *)map.pixels;

    if (row_bytes > 0u) {
        for (uint32_t y = y0; y < y1; y++) {
            uint32_t sy = bottom_up ? (height - 1u - y) : y;
            (void)bs_mem_copy(mgr->mem,
                              dst + (size_t)y * (size_t)map.pitch + (size_t)x0 * 4u,
                              row_bytes,
                              src + (size_t)sy * (size_t)src_pitch + (size_t)x0 * 4u,
                              row_bytes);
        }
    }
    return p_ovl_surf_present_cpu(mgr, overlay_id);
}

int p_ovl_surf_get_gpu_tex(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id,
                            p_overlay_gpu_tex_t *out_tex) {
    if (!mgr || !out_tex) return P_OVL_ERR_INVALID;
    bs_lock_lock(&mgr->lock);
    p_ovl_slot_t *s = find_slot_locked(mgr, overlay_id);
    if (!s || s->surface_kind != P_OVL_SURFACE_GPU_TEX || !BS_TEX_ID_IS_VALID(s->tex_id[s->back_idx])) {
        bs_lock_unlock(&mgr->lock);
        return P_OVL_ERR_STATE;
    }
    out_tex->tex_id       = s->tex_id[s->back_idx];
    out_tex->width        = s->width;
    out_tex->height       = s->height;
    out_tex->pixel_format = s->pixel_format;
    bs_lock_unlock(&mgr->lock);
    return P_OVL_OK;
}

int p_ovl_surf_present_gpu(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id) {
    if (!mgr) return P_OVL_ERR_INVALID;
    bs_overlay_id_t wid = 0u;
    void *ioref = NULL;
    uint32_t w = 0u, h = 0u;
    bs_lock_lock(&mgr->lock);
    p_ovl_slot_t *s = find_slot_locked(mgr, overlay_id);
    if (!s || s->surface_kind != P_OVL_SURFACE_GPU_TEX || !s->iosurf[s->back_idx]) {
        bs_lock_unlock(&mgr->lock);
        return P_OVL_ERR_STATE;
    }
    ioref = bs_mem_iosurface_ref(s->iosurf[s->back_idx]);
    wid   = s->win_ovl_id;
    w     = s->width;
    h     = s->height;
    s->back_idx ^= 1u;
    mgr->frames_presented++;
    bs_lock_unlock(&mgr->lock);

    if (wid == 0u) wid = ovl_ensure_win_slot(mgr, overlay_id);
    if (wid != 0u && ioref && mgr_has_window(mgr) && mgr->win_svc->overlay_present_iosurface) {
        (void)mgr->win_svc->overlay_present_iosurface(mgr->win_svc->ctx, wid, ioref, w, h);
    }
    return P_OVL_OK;
}

int p_ovl_surf_present_ext(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id,
                            void *iosurface_ref, uint32_t w, uint32_t h) {
    if (!mgr || !iosurface_ref || w == 0u || h == 0u) return P_OVL_ERR_INVALID;
    bs_overlay_id_t wid = 0u;
    bs_lock_lock(&mgr->lock);
    p_ovl_slot_t *s = find_slot_locked(mgr, overlay_id);
    if (!s || s->surface_kind != P_OVL_SURFACE_IOSURFACE_EXT) {
        bs_lock_unlock(&mgr->lock);
        return P_OVL_ERR_STATE;
    }
    wid = s->win_ovl_id;
    s->width = w; s->height = h;
    mgr->frames_presented++;
    bs_lock_unlock(&mgr->lock);

    if (wid == 0u) wid = ovl_ensure_win_slot(mgr, overlay_id);
    if (wid != 0u && mgr_has_window(mgr) && mgr->win_svc->overlay_present_iosurface) {
        if (mgr->win_svc->overlay_present_iosurface(mgr->win_svc->ctx, wid, iosurface_ref, w, h) != BS_WINDOW_OK) {
            return P_OVL_ERR_IO;
        }
    }
    return P_OVL_OK;
}

int p_ovl_surf_present_mach_port(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id,
                                  uint32_t mach_port, uint32_t w, uint32_t h) {
    if (!mgr || mach_port == 0u) return P_OVL_ERR_INVALID;
    bs_mem_iosurface_t *imp = bs_mem_iosurface_from_mach_port(mgr->mem, mach_port);
    if (!imp) return P_OVL_ERR_IO;
    uint32_t iw = 0u, ih = 0u;
    bs_mem_iosurface_get_info(imp, &iw, &ih, NULL);
    if (w == 0u) w = iw;
    if (h == 0u) h = ih;

    bs_mem_iosurface_t *old = NULL;
    bs_overlay_id_t wid = 0u;
    bs_lock_lock(&mgr->lock);
    p_ovl_slot_t *s = find_slot_locked(mgr, overlay_id);
    if (!s || s->surface_kind != P_OVL_SURFACE_IOSURFACE_EXT) {
        bs_lock_unlock(&mgr->lock);
        bs_mem_iosurface_destroy(imp);
        return P_OVL_ERR_STATE;
    }
    old = s->imported_surf;
    s->imported_surf = imp;
    s->width = w; s->height = h;
    wid = s->win_ovl_id;
    mgr->frames_presented++;
    bs_lock_unlock(&mgr->lock);

    if (wid == 0u) wid = ovl_ensure_win_slot(mgr, overlay_id);
    if (wid != 0u && mgr_has_window(mgr) && mgr->win_svc->overlay_present_iosurface) {
        (void)mgr->win_svc->overlay_present_iosurface(mgr->win_svc->ctx, wid,
                                                      bs_mem_iosurface_ref(imp), w, h);
    }
    if (old) bs_mem_iosurface_destroy(old);
    return P_OVL_OK;
}

void *p_ovl_surf_get_metal_layer(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id) {
    if (!mgr || !mgr_has_window(mgr) || !mgr->win_svc->overlay_get_metal_layer) return NULL;
    bs_overlay_id_t wid = 0u;
    int is_metal = 0;
    bs_lock_lock(&mgr->lock);
    p_ovl_slot_t *s = find_slot_locked(mgr, overlay_id);
    if (s && s->surface_kind == P_OVL_SURFACE_METAL_LAYER) {
        wid = s->win_ovl_id;
        is_metal = 1;
    }
    bs_lock_unlock(&mgr->lock);
    if (is_metal && wid == 0u) wid = ovl_ensure_win_slot(mgr, overlay_id);
    return wid ? mgr->win_svc->overlay_get_metal_layer(mgr->win_svc->ctx, wid) : NULL;
}

int p_ovl_surf_set_visible(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id, uint32_t visible) {
    if (!mgr) return P_OVL_ERR_INVALID;
    bs_overlay_id_t wid = 0u;
    uint32_t v = visible ? 1u : 0u;
    bs_lock_lock(&mgr->lock);
    p_ovl_slot_t *s = find_slot_locked(mgr, overlay_id);
    if (!s) { bs_lock_unlock(&mgr->lock); return P_OVL_ERR_NOENT; }
    s->visible = v;
    wid = s->win_ovl_id;
    bs_lock_unlock(&mgr->lock);
    if (wid == 0u) wid = ovl_ensure_win_slot(mgr, overlay_id);
    if (wid && mgr_has_window(mgr) && mgr->win_svc->overlay_set_visible) {
        mgr->win_svc->overlay_set_visible(mgr->win_svc->ctx, wid, v);
    }
    return P_OVL_OK;
}

int p_ovl_surf_set_opacity(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id, float opacity) {
    if (!mgr) return P_OVL_ERR_INVALID;
    float op = (opacity < 0.0f) ? 0.0f : ((opacity > 1.0f) ? 1.0f : opacity);
    bs_overlay_id_t wid = 0u;
    bs_lock_lock(&mgr->lock);
    p_ovl_slot_t *s = find_slot_locked(mgr, overlay_id);
    if (!s) { bs_lock_unlock(&mgr->lock); return P_OVL_ERR_NOENT; }
    s->opacity = op;
    wid = s->win_ovl_id;
    bs_lock_unlock(&mgr->lock);
    if (wid && mgr_has_window(mgr) && mgr->win_svc->overlay_set_opacity) {
        mgr->win_svc->overlay_set_opacity(mgr->win_svc->ctx, wid, op);
    }
    return P_OVL_OK;
}

int p_ovl_surf_set_anchor(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id, uint32_t anchor) {
    if (!mgr || anchor >= BS_OVERLAY_ANCHOR_COUNT) return P_OVL_ERR_INVALID;
    bs_overlay_id_t wid = 0u;
    bs_lock_lock(&mgr->lock);
    p_ovl_slot_t *s = find_slot_locked(mgr, overlay_id);
    if (!s) { bs_lock_unlock(&mgr->lock); return P_OVL_ERR_NOENT; }
    s->anchor = anchor;
    wid = s->win_ovl_id;
    bs_lock_unlock(&mgr->lock);
    if (wid && mgr_has_window(mgr) && mgr->win_svc->overlay_set_anchor) {
        mgr->win_svc->overlay_set_anchor(mgr->win_svc->ctx, wid, anchor);
    }
    return P_OVL_OK;
}

int p_ovl_surf_set_custom_rect(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id,
                                float x, float y, float w, float h) {
    if (!mgr || w <= 0.0f || h <= 0.0f) return P_OVL_ERR_INVALID;
    bs_overlay_id_t wid = 0u;
    bs_lock_lock(&mgr->lock);
    p_ovl_slot_t *s = find_slot_locked(mgr, overlay_id);
    if (!s) { bs_lock_unlock(&mgr->lock); return P_OVL_ERR_NOENT; }
    s->anchor          = BS_OVERLAY_ANCHOR_CUSTOM_RECT;
    s->has_custom_rect = 1u;
    s->custom_rect     = (p_ovl_rect_t){ x, y, w, h };
    wid = s->win_ovl_id;
    bs_lock_unlock(&mgr->lock);
    if (wid && mgr_has_window(mgr) && mgr->win_svc->overlay_set_custom_rect) {
        mgr->win_svc->overlay_set_custom_rect(mgr->win_svc->ctx, wid, x, y, w, h);
    }
    return P_OVL_OK;
}

int p_ovl_surf_set_input_mode(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id, uint32_t mode) {
    if (!mgr || mode > P_OVL_INPUT_MODAL) return P_OVL_ERR_INVALID;
    bs_overlay_id_t wid = 0u;
    bs_lock_lock(&mgr->lock);
    p_ovl_slot_t *s = find_slot_locked(mgr, overlay_id);
    if (!s) { bs_lock_unlock(&mgr->lock); return P_OVL_ERR_NOENT; }
    s->input_mode = mode;
    wid = s->win_ovl_id;
    bs_lock_unlock(&mgr->lock);
    if (wid && mgr_has_window(mgr) && mgr->win_svc->overlay_set_interactive) {
        mgr->win_svc->overlay_set_interactive(mgr->win_svc->ctx, wid,
                                              (mode == P_OVL_INPUT_MODAL) ? 1u : 0u);
    }
    return P_OVL_OK;
}

int p_ovl_surf_set_hit_rects(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id,
                              const p_ovl_rect_t *rects, uint32_t count) {
    if (!mgr || count > P_OVL_MAX_HIT_RECTS || (count > 0u && !rects)) return P_OVL_ERR_INVALID;
    bs_lock_lock(&mgr->lock);
    p_ovl_slot_t *s = find_slot_locked(mgr, overlay_id);
    if (!s) { bs_lock_unlock(&mgr->lock); return P_OVL_ERR_NOENT; }
    s->hit_count = count;
    if (count > 0u) {
        (void)bs_mem_copy(mgr->mem, s->hit_rects, sizeof(s->hit_rects), rects,
                          (size_t)count * sizeof(p_ovl_rect_t));
    }
    bs_lock_unlock(&mgr->lock);
    return P_OVL_OK;
}

void p_ovl_surf_get_viewport(const p_ovl_surface_mgr_t *mgr, p_overlay_viewport_t *out_vp) {
    if (!out_vp) return;
    (void)bs_mem_zero(NULL, out_vp, sizeof(*out_vp));
    if (mgr_has_window(mgr) && mgr->win_svc->get_picture_rect) {
        bs_window_rect_t pr;
        (void)bs_mem_zero(NULL, &pr, sizeof(pr));
        mgr->win_svc->get_picture_rect(mgr->win_svc->ctx, &pr);
        out_vp->pic_x  = pr.x;
        out_vp->pic_y  = pr.y;
        out_vp->pic_w  = pr.w;
        out_vp->pic_h  = pr.h;
        out_vp->scale  = (pr.backing_scale >= 1.0f) ? pr.backing_scale : 1.0f;
        out_vp->view_w = pr.view_w;
        out_vp->view_h = pr.view_h;
    } else {
        out_vp->scale = 1.0f;
    }
}

void p_ovl_surf_get_stats(const p_ovl_surface_mgr_t *mgr,
                           uint32_t *out_active, uint64_t *out_presented) {
    uint32_t act = 0u;
    uint64_t pres = 0ull;
    if (mgr) {
        p_ovl_surface_mgr_t *m = (p_ovl_surface_mgr_t *)mgr;
        bs_lock_lock(&m->lock);
        for (uint32_t i = 0u; i < P_OVL_MAX_SURFACES; i++) {
            if (m->slots_arr[i].in_use) act++;
        }
        pres = m->frames_presented;
        bs_lock_unlock(&m->lock);
    }
    if (out_active)    *out_active    = act;
    if (out_presented) *out_presented = pres;
}

uint32_t p_ovl_surf_snapshot_targets(p_ovl_surface_mgr_t *mgr,
                                      p_ovl_input_target_t *out_targets, uint32_t cap) {
    if (!mgr || !out_targets || cap == 0u) return 0u;
    uint32_t n = 0u;
    bs_lock_lock(&mgr->lock);
    for (uint32_t i = 0u; i < P_OVL_MAX_SURFACES && n < cap; i++) {
        const p_ovl_slot_t *s = &mgr->slots_arr[i];
        if (!s->in_use || !s->visible || s->input_mode == P_OVL_INPUT_PASSTHROUGH) continue;
        p_ovl_input_target_t *t = &out_targets[n++];
        t->overlay_id      = s->id;
        t->z_order         = s->z_order;
        t->input_mode      = s->input_mode;
        t->has_custom_rect = s->has_custom_rect;
        t->custom_rect     = s->custom_rect;
        t->hit_count       = s->hit_count;
        if (s->hit_count > 0u) {
            (void)bs_mem_copy(mgr->mem, t->hit_rects, sizeof(t->hit_rects), s->hit_rects,
                              (size_t)s->hit_count * sizeof(p_ovl_rect_t));
        }
        t->on_input        = s->on_input;
        t->input_ctx       = s->input_ctx;
    }
    bs_lock_unlock(&mgr->lock);

    /* Insertion sort descending by z_order (at most 14 elements). */
    for (uint32_t i = 1u; i < n; i++) {
        p_ovl_input_target_t key;
        (void)bs_mem_copy(mgr->mem, &key, sizeof(key), &out_targets[i], sizeof(key));
        uint32_t j = i;
        while (j > 0u && out_targets[j - 1u].z_order < key.z_order) {
            (void)bs_mem_copy(mgr->mem, &out_targets[j], sizeof(out_targets[j]),
                              &out_targets[j - 1u], sizeof(out_targets[j]));
            j--;
        }
        (void)bs_mem_copy(mgr->mem, &out_targets[j], sizeof(out_targets[j]), &key, sizeof(key));
    }
    return n;
}
