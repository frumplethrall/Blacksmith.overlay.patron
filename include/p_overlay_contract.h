/*
 * Blacksmith/patrons/patron_overlay/include/p_overlay_contract.h
 * Sealed Pure-C23 Public ABI for Tier-1 Forge Subsystem "overlay.v1" (ID 90).
 *
 * Single source of truth for all overlays composited above Blacksmith windows:
 *   - In-process overlay plugins (static or dynamically loaded .dylib)
 *   - Out-of-process companion apps (BlishHUD, WeMod, Swift, Electron) via IPC
 *   - Wine/Ingress overlay opcodes and Win32 WS_EX_LAYERED topmost HWNDs
 *
 * Supports CPU BGRA double-buffered IOSurface, Option A Metal 4 GPU textures
 * via "forge.resource.v1", external IOSurface/Mach-port handoff, and transparent
 * CAMetalLayer surfaces with PASSTHROUGH / HITTEST / MODAL input arbitration.
 *
 * ZERO Metal, Objective-C, AppKit, Vulkan, Win32, or Wine headers.
 * ZERO static inline functions; ZERO mutable globals.
 */
#ifndef P_OVERLAY_CONTRACT_H
#define P_OVERLAY_CONTRACT_H

#include "bs_abi_patron_services.h"
#include "bs_forge_services_contract.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Tier-1 Forge subsystem entry point. */
const bs_forge_services_contract_v1_t *p_overlay_get_contract_v1(void);

/* ABI + size-checked lookup helper for "overlay.v1" via svc->lookup_service(). */
const p_overlay_service_v1_t *p_overlay_lookup_v1(const bs_forge_services_v1_t *svc);

#ifdef __cplusplus
}
#endif

#endif /* P_OVERLAY_CONTRACT_H */
