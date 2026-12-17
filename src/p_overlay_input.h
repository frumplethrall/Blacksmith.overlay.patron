/*
 * Blacksmith/patrons/patron_overlay/src/p_overlay_input.h
 * Layer-2 z-ordered PASSTHROUGH / HITTEST / MODAL overlay input arbitration.
 */
#ifndef P_OVERLAY_INPUT_H
#define P_OVERLAY_INPUT_H

#include "p_overlay_surfaces.h"

#include <stdint.h>

typedef struct p_ovl_input_arb p_ovl_input_arb_t;

p_ovl_input_arb_t *p_ovl_input_create(bs_mem_t *mem, p_ovl_surface_mgr_t *surfs);
void                p_ovl_input_destroy(p_ovl_input_arb_t *arb);

/* Returns BS_FORGE_CONSUMED if claimed by an overlay, else BS_FORGE_OK. */
int      p_ovl_input_dispatch_host(p_ovl_input_arb_t *arb, const bs_input_event_t *ev);
int      p_ovl_input_dispatch_gamepad(p_ovl_input_arb_t *arb, const bs_gamepad_event_t *ev);
uint64_t p_ovl_input_get_consumed(const p_ovl_input_arb_t *arb);

#endif /* P_OVERLAY_INPUT_H */
