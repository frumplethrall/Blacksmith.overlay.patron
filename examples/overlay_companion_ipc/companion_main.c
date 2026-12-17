/*
 * Blacksmith SDK Example 3: Standalone Out-of-Process Companion App
 *
 * Links ONLY against libp_overlay_client.dylib (/usr/lib/libSystem.B.dylib).
 * Zero Blacksmith host, Forge, Core, Metal, AppKit, or ObjC dependencies.
 * Discovers an active Blacksmith session, attaches a HITTEST overlay over
 * SCM_RIGHTS shared memory, draws a badge, waits for one click via kqueue,
 * and disconnects cleanly.
 */
#include "p_overlay_client.h"

#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    const char *session_dir = (argc > 1 && argv[1][0]) ? argv[1] : NULL;

    p_ovl_cli_session_t sessions[8];
    uint32_t count = p_ovl_cli_list_sessions(session_dir, sessions, 8u);
    if (count == 0u) {
        fprintf(stderr, "No active Blacksmith overlay sessions found.\n");
        return 1;
    }

    p_ovl_cli_t *cli = p_ovl_cli_connect(sessions[0].sock_path);
    if (!cli) {
        fprintf(stderr, "Failed to connect to %s\n", sessions[0].sock_path);
        return 1;
    }

    p_ovl_cli_create_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    desc.width      = 160u;
    desc.height     = 64u;
    desc.anchor     = P_OVL_CLI_ANCHOR_CUSTOM_RECT;
    desc.input_mode = P_OVL_CLI_INPUT_HITTEST;
    desc.z_order    = 120;
    desc.opacity    = 0.95f;
    snprintf(desc.name, sizeof(desc.name), "companion_hud");

    uint32_t oid = 0u;
    if (p_ovl_cli_create_overlay(cli, &desc, &oid) != P_OVL_CLI_OK || oid == 0u) {
        fprintf(stderr, "p_ovl_cli_create_overlay failed\n");
        p_ovl_cli_disconnect(cli);
        return 1;
    }
    (void)p_ovl_cli_set_custom_rect(cli, oid, 80.0f, 80.0f, 160.0f, 64.0f);
    p_ovl_cli_rect_t hit = { 80.0f, 80.0f, 160.0f, 64.0f };
    (void)p_ovl_cli_set_hit_rects(cli, oid, &hit, 1u);

    uint32_t pitch = 0u, w = 0u, h = 0u;
    uint8_t *px = (uint8_t *)p_ovl_cli_lock_pixels(cli, oid, &pitch, &w, &h);
    if (px) {
        for (uint32_t y = 0u; y < h; y++) {
            uint32_t *row = (uint32_t *)(px + (size_t)y * (size_t)pitch);
            for (uint32_t x = 0u; x < w; x++) row[x] = 0xFF44AAFFu;
        }
        (void)p_ovl_cli_present(cli, oid, 0u, 0u, w, h);
    }

    /* Wait up to 3 s via kqueue for a click inside {80,80,160,64}. */
    p_ovl_cli_event_t ev;
    int got = p_ovl_cli_poll_event(cli, &ev, 3000u);
    (void)p_ovl_cli_destroy_overlay(cli, oid);
    p_ovl_cli_disconnect(cli);

    if (got != 1 || ev.type != P_OVL_CLI_EV_MOUSEBTN) {
        fprintf(stderr, "Expected click event (got=%d type=%u)\n", got, got == 1 ? ev.type : 0u);
        return 1;
    }
    printf("[PASS] sdk/examples/overlay_companion_ipc: companion received click at (%.0f, %.0f)\n",
           ev.x, ev.y);
    return 0;
}
