/*
 * Blacksmith SDK Example 3: Minimal Demo Host Harness for Companion IPC
 */
#include "bs_shopkeep_host.h"
#include "bs_abi_patron_services.h"

#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

int main(int argc, char **argv) {
    const char *companion_bin = (argc > 1) ? argv[1] : "./companion_app";
    char tmp_root[192], dir[256];
    size_t n = confstr(_CS_DARWIN_USER_TEMP_DIR, tmp_root, sizeof(tmp_root));
    if (n > 1u && n < sizeof(tmp_root)) {
        size_t l = strlen(tmp_root);
        while (l > 1u && tmp_root[l - 1u] == '/') tmp_root[--l] = '\0';
        snprintf(dir, sizeof(dir), "%s/bs-sdk-ex3-%u", tmp_root, (unsigned)getpid());
    } else {
        snprintf(dir, sizeof(dir), "/tmp/bs-sdk-ex3-%u", (unsigned)getpid());
    }
    (void)mkdir(dir, 0700);
    setenv("BS_OVERLAY_DIR", dir, 1);

    bs_host_create_info_t hci;
    memset(&hci, 0, sizeof(hci));
    hci.size         = (uint32_t)sizeof(hci);
    hci.abi_version  = BS_HOST_ABI_VERSION;
    hci.width        = 640u;
    hci.height       = 480u;
    hci.window_mode  = BS_HOST_WINDOW_HEADLESS;
    hci.window_title = "SDK Companion Demo";

    const char *ovl_patron = getenv("BLACKSMITH_OVERLAY_PATRON");
    if (!ovl_patron || !ovl_patron[0]) ovl_patron = "../../../build/patrons/overlay.patron";
    bs_host_t *host = bs_host_create(&hci);
    if (!host || bs_host_load_plugin(host, ovl_patron, NULL) != BS_FORGE_OK) {
        fprintf(stderr, "FAIL: demo host boot\n");
        bs_host_destroy(host);
        return 1;
    }
    const p_overlay_service_v1_t *ovl =
        (const p_overlay_service_v1_t *)bs_host_lookup_service(host, P_OVERLAY_SERVICE_NAME);

    pid_t pid = fork();
    if (pid == 0) {
        execl(companion_bin, companion_bin, dir, (char *)NULL);
        _exit(127);
    }

    uint64_t deadline = bs_forge_now_ms() + 3000ull;
    while (bs_forge_now_ms() < deadline) {
        p_overlay_stats_t st;
        ovl->get_stats(ovl->ctx, &st);
        if (st.active_overlays >= 1u && st.frames_presented >= 1ull) break;
        sched_yield();
    }

    bs_input_event_t click = { BS_INPUT_EVENT_MOUSEDOWN, 0u, 120, 100 };
    int rc = bs_host_inject_input(host, &click);

    int status = 0;
    (void)waitpid(pid, &status, 0);
    bs_host_destroy(host);
    (void)rmdir(dir);

    if (rc != BS_FORGE_CONSUMED || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr, "FAIL overlay_companion_ipc: rc=%d child_status=%d\n", rc, status);
        return 1;
    }
    return 0;
}
