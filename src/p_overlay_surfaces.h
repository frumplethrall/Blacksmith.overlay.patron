/*
 * Blacksmith/patrons/patron_overlay/src/p_overlay_surfaces.h
 * Layer-1 opaque overlay surface manager: Bellows IOSurfaces, Option A Metal 4
 * GPU textures via "forge.resource.v1", external IOSurface/Mach-port handoff,
 * and host.window.v1 wiring.
 */
#ifndef P_OVERLAY_SURFACES_H
#define P_OVERLAY_SURFACES_H

#include "p_overlay_contract.h"
#include "bs_bellows_iosurface.h"
#include "bs_bellows_mem_ops.h"
#include "bs_forge_resource_contract.h"
#include "bs_forge_window_contract.h"

#include <stdint.h>

typedef struct bs_forge_temper_service_v1 bs_forge_temper_service_v1_t;
typedef struct p_ovl_surface_mgr p_ovl_surface_mgr_t;

/* Compact read-only snapshot used by Layer-2 input arbitration outside locks. */
typedef struct p_ovl_input_target {
    uint32_t              overlay_id;
    int32_t               z_order;
    uint32_t              input_mode;
    uint32_t              has_custom_rect;
    p_ovl_rect_t         custom_rect;
    uint32_t              hit_count;
    p_ovl_rect_t         hit_rects[P_OVL_MAX_HIT_RECTS];
    p_overlay_input_cb_t on_input;
    void                 *input_ctx;
} p_ovl_input_target_t;

p_ovl_surface_mgr_t *p_ovl_surf_create_mgr(bs_mem_t *mem,
                                             const bs_forge_resource_service_v1_t *res_svc,
                                             const bs_forge_window_service_v1_t *win_svc,
                                             const bs_forge_temper_service_v1_t *temper_svc);
void                  p_ovl_surf_destroy_mgr(p_ovl_surface_mgr_t *mgr);

int   p_ovl_surf_create(p_ovl_surface_mgr_t *mgr, const p_overlay_create_desc_t *desc,
                         p_overlay_input_cb_t on_input, void *input_ctx,
                         uint32_t *out_overlay_id);
void  p_ovl_surf_destroy(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id);

int   p_ovl_surf_lock_cpu(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id,
                           p_overlay_frame_map_t *out_map);
int   p_ovl_surf_present_cpu(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id);
int   p_ovl_surf_upload_bgra(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id,
                              const void *src_pixels, uint32_t width, uint32_t height,
                              uint32_t src_pitch, uint32_t dirty_x, uint32_t dirty_y,
                              uint32_t dirty_w, uint32_t dirty_h, uint32_t bottom_up);

int   p_ovl_surf_get_gpu_tex(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id,
                              p_overlay_gpu_tex_t *out_tex);
int   p_ovl_surf_present_gpu(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id);

int   p_ovl_surf_present_ext(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id,
                              void *iosurface_ref, uint32_t w, uint32_t h);
int   p_ovl_surf_present_mach_port(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id,
                                    uint32_t mach_port, uint32_t w, uint32_t h);
void *p_ovl_surf_get_metal_layer(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id);

int   p_ovl_surf_set_visible(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id, uint32_t visible);
int   p_ovl_surf_set_opacity(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id, float opacity);
int   p_ovl_surf_set_anchor(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id, uint32_t anchor);
int   p_ovl_surf_set_custom_rect(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id,
                                  float x, float y, float w, float h);
int   p_ovl_surf_set_input_mode(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id, uint32_t mode);
int   p_ovl_surf_set_hit_rects(p_ovl_surface_mgr_t *mgr, uint32_t overlay_id,
                                const p_ovl_rect_t *rects, uint32_t count);

void     p_ovl_surf_get_viewport(const p_ovl_surface_mgr_t *mgr, p_overlay_viewport_t *out_vp);
void     p_ovl_surf_get_stats(const p_ovl_surface_mgr_t *mgr,
                               uint32_t *out_active, uint64_t *out_presented);
uint32_t p_ovl_surf_snapshot_targets(p_ovl_surface_mgr_t *mgr,
                                      p_ovl_input_target_t *out_targets, uint32_t cap);

#endif /* P_OVERLAY_SURFACES_H */
