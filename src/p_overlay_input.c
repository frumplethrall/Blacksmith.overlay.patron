/*
 * Blacksmith/patrons/patron_overlay/src/p_overlay_input.c
 * Layer-2 z-ordered input arbiter (PASSTHROUGH / HITTEST / MODAL).
 * Fires callbacks strictly outside locks; returns BS_FORGE_CONSUMED on claim.
 */
#include "p_overlay_input.h"
#include "bs_bellows_lock.h"
#include "bs_bellows_mem_ops.h"

#include <stddef.h>

struct p_ovl_input_arb {
    bs_mem_t             *mem;
    p_ovl_surface_mgr_t *surfs;
    bs_lock_t             lock;
    float                 last_px;
    float                 last_py;
    uint64_t              events_consumed;
};

static int pt_in_rect(float px, float py, const p_ovl_rect_t *r) {
    return (px >= r->x && py >= r->y && px < (r->x + r->w) && py < (r->y + r->h)) ? 1 : 0;
}

static int target_hit_test(const p_ovl_input_target_t *t, float px, float py) {
    if (t->hit_count > 0u) {
        for (uint32_t i = 0u; i < t->hit_count; i++) {
            if (pt_in_rect(px, py, &t->hit_rects[i])) return 1;
        }
        return 0;
    }
    return t->has_custom_rect ? pt_in_rect(px, py, &t->custom_rect) : 0;
}

static int is_pointer_event(uint32_t event_type) {
    return (event_type == BS_INPUT_EVENT_MOUSEMOVE  ||
            event_type == BS_INPUT_EVENT_MOUSEDOWN  ||
            event_type == BS_INPUT_EVENT_MOUSEUP    ||
            event_type == BS_INPUT_EVENT_MOUSEWHEEL) ? 1 : 0;
}

static int has_abs_pointer_coords(uint32_t event_type) {
    return (event_type == BS_INPUT_EVENT_MOUSEMOVE ||
            event_type == BS_INPUT_EVENT_MOUSEDOWN ||
            event_type == BS_INPUT_EVENT_MOUSEUP) ? 1 : 0;
}

p_ovl_input_arb_t *p_ovl_input_create(bs_mem_t *mem, p_ovl_surface_mgr_t *surfs) {
    if (!surfs) return NULL;
    p_ovl_input_arb_t *arb = (p_ovl_input_arb_t *)bs_mem_host_calloc(mem, 1u, sizeof(*arb));
    if (!arb) return NULL;
    arb->mem   = mem;
    arb->surfs = surfs;
    arb->lock  = (bs_lock_t)BS_LOCK_INIT;
    return arb;
}

void p_ovl_input_destroy(p_ovl_input_arb_t *arb) {
    if (!arb) return;
    bs_mem_t *mem = arb->mem;
    bs_mem_host_free(mem, arb);
}

int p_ovl_input_dispatch_host(p_ovl_input_arb_t *arb, const bs_input_event_t *ev) {
    if (!arb || !ev) return BS_FORGE_OK;

    p_overlay_viewport_t vp;
    p_ovl_surf_get_viewport(arb->surfs, &vp);
    float px = 0.0f, py = 0.0f;
    if (has_abs_pointer_coords(ev->event_type)) {
        px = (float)ev->x - vp.pic_x;
        py = (float)ev->y - vp.pic_y;
        bs_lock_lock(&arb->lock);
        arb->last_px = px;
        arb->last_py = py;
        bs_lock_unlock(&arb->lock);
    } else {
        bs_lock_lock(&arb->lock);
        px = arb->last_px;
        py = arb->last_py;
        bs_lock_unlock(&arb->lock);
    }

    p_ovl_input_target_t targets[P_OVL_MAX_SURFACES];
    uint32_t n = p_ovl_surf_snapshot_targets(arb->surfs, targets, P_OVL_MAX_SURFACES);
    int ptr_ev = is_pointer_event(ev->event_type);

    for (uint32_t i = 0u; i < n; i++) {
        const p_ovl_input_target_t *t = &targets[i];
        int claim = 0;
        if (t->input_mode == P_OVL_INPUT_MODAL) {
            claim = 1;
        } else if (t->input_mode == P_OVL_INPUT_HITTEST && ptr_ev) {
            claim = target_hit_test(t, px, py);
        }
        if (!claim) continue;

        __atomic_fetch_add(&arb->events_consumed, 1ull, __ATOMIC_RELAXED);
        if (t->on_input) {
            p_overlay_input_t inp;
            (void)bs_mem_zero(arb->mem, &inp, sizeof(inp));
            inp.kind  = P_OVL_INP_HOST;
            inp.pic_x = px;
            inp.pic_y = py;
            inp.input = *ev;
            t->on_input(t->input_ctx, t->overlay_id, &inp);
        }
        return BS_FORGE_CONSUMED;
    }
    return BS_FORGE_OK;
}

int p_ovl_input_dispatch_gamepad(p_ovl_input_arb_t *arb, const bs_gamepad_event_t *ev) {
    if (!arb || !ev) return BS_FORGE_OK;
    p_ovl_input_target_t targets[P_OVL_MAX_SURFACES];
    uint32_t n = p_ovl_surf_snapshot_targets(arb->surfs, targets, P_OVL_MAX_SURFACES);
    for (uint32_t i = 0u; i < n; i++) {
        const p_ovl_input_target_t *t = &targets[i];
        if (t->input_mode != P_OVL_INPUT_MODAL) continue;
        __atomic_fetch_add(&arb->events_consumed, 1ull, __ATOMIC_RELAXED);
        if (t->on_input) {
            p_overlay_input_t inp;
            (void)bs_mem_zero(arb->mem, &inp, sizeof(inp));
            inp.kind    = P_OVL_INP_GAMEPAD;
            inp.gamepad = *ev;
            t->on_input(t->input_ctx, t->overlay_id, &inp);
        }
        return BS_FORGE_CONSUMED;
    }
    return BS_FORGE_OK;
}

uint64_t p_ovl_input_get_consumed(const p_ovl_input_arb_t *arb) {
    return arb ? __atomic_load_n(&arb->events_consumed, __ATOMIC_RELAXED) : 0ull;
}
