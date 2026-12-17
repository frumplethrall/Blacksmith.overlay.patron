/*
 * Blacksmith SDK Example 2: Host Runner for In-Process Overlay Widget
 */
#include "bs_shopkeep_host.h"
#include "bs_abi_patron_services.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    const char *plugin = (argc > 1) ? argv[1] : "./liboverlay_widget.dylib";
    setenv("BS_OVERLAY_DISABLE_IPC", "1", 1);

    bs_host_create_info_t hci;
    memset(&hci, 0, sizeof(hci));
    hci.size         = (uint32_t)sizeof(hci);
    hci.abi_version  = BS_HOST_ABI_VERSION;
    hci.width        = 640u;
    hci.height       = 480u;
    hci.window_mode  = BS_HOST_WINDOW_HEADLESS;
    hci.window_title = "Overlay Widget Example";

    const char *ovl_patron = getenv("BLACKSMITH_OVERLAY_PATRON");
    if (!ovl_patron || !ovl_patron[0]) ovl_patron = "../../../build/patrons/overlay.patron";
    bs_host_t *host = bs_host_create(&hci);
    if (!host || bs_host_load_plugin(host, ovl_patron, NULL) != BS_FORGE_OK) {
        fprintf(stderr, "FAIL: host/overlay boot\n");
        bs_host_destroy(host);
        return 1;
    }
    const p_overlay_service_v1_t *ovl =
        (const p_overlay_service_v1_t *)bs_host_lookup_service(host, P_OVERLAY_SERVICE_NAME);
    if (!ovl || ovl->load_plugin(ovl->ctx, plugin) != P_OVL_OK) {
        fprintf(stderr, "FAIL: load_plugin(%s)\n", plugin);
        bs_host_destroy(host);
        return 1;
    }

    bs_input_event_t hit  = { BS_INPUT_EVENT_MOUSEDOWN, 0u, 40, 40 };
    bs_input_event_t miss = { BS_INPUT_EVENT_MOUSEDOWN, 0u, 400, 400 };
    int rc_hit  = bs_host_inject_input(host, &hit);
    int rc_miss = bs_host_inject_input(host, &miss);

    p_overlay_stats_t st;
    ovl->get_stats(ovl->ctx, &st);
    bs_host_destroy(host);

    if (rc_hit != BS_FORGE_CONSUMED || rc_miss != BS_FORGE_OK || st.frames_presented < 2ull) {
        fprintf(stderr, "FAIL overlay_inproc_widget: hit=%d miss=%d frames=%llu\n",
                rc_hit, rc_miss, (unsigned long long)st.frames_presented);
        return 1;
    }
    printf("[PASS] sdk/examples/overlay_inproc_widget: HITTEST consumed=%llu frames=%llu\n",
           (unsigned long long)st.events_consumed, (unsigned long long)st.frames_presented);
    return 0;
}
