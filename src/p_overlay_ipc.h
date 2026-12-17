/*
 * Blacksmith/patrons/patron_overlay/src/p_overlay_ipc.h
 * Layer-3 event-driven kqueue Unix-socket + SCM_RIGHTS shared-memory IPC server.
 */
#ifndef P_OVERLAY_IPC_H
#define P_OVERLAY_IPC_H

#include "p_overlay_surfaces.h"

#include <stdint.h>

typedef struct p_ovl_ipc p_ovl_ipc_t;

p_ovl_ipc_t *p_ovl_ipc_create(bs_mem_t *mem, p_ovl_surface_mgr_t *surfs,
                                const char *session_title);
void          p_ovl_ipc_destroy(p_ovl_ipc_t *ipc);

int           p_ovl_ipc_get_socket_path(const p_ovl_ipc_t *ipc, char *out_buf, uint32_t cap);
void          p_ovl_ipc_broadcast_viewport(p_ovl_ipc_t *ipc, const p_overlay_viewport_t *vp);
void          p_ovl_ipc_get_stats(const p_ovl_ipc_t *ipc,
                                   uint32_t *out_clients, uint64_t *out_reclaimed);

#endif /* P_OVERLAY_IPC_H */
