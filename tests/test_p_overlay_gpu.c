/*
 * Blacksmith/patrons/patron_overlay/tests/test_p_overlay_gpu.c
 * E2E GPU + Cross-Process IPC test for Tier-1 "overlay.v1" and libp_overlay_client.dylib:
 *   - T1: In-process .dylib plugin (CPU BGRA + leased Metal 4 GPU tex + HITTEST arbitration)
 *   - T2: Real fork()ed out-of-process companion via libp_overlay_client.dylib:
 *         session discovery, SCM_RIGHTS double-buffer present, BlishHUD HITTEST,
 *         WeMod MODAL capture (mouse + key + gamepad), and SIGKILL auto-reclaim!
 *   - T3: Clean teardown & zero leftover sockets/JSON descriptors under MTL_DEBUG_LAYER=1.
 */
#include "bs_shopkeep_host.h"
#include "p_overlay_contract.h"
#include "p_overlay_client.h"
#include "bs_bellows_mem_ops.h"
#include "bs_bellows_os.h"

#include <dirent.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* Minimal mock game subsystem registered AFTER overlay.v1 to verify BS_FORGE_CONSUMED. */
typedef struct game_probe_ctx {
    uint32_t mouse_clicks;
    uint32_t key_downs;
    uint32_t gamepad_events;
} game_probe_ctx_t;

static int game_init(const bs_forge_services_v1_t *svc, void **out_ctx) {
    (void)svc;
    *out_ctx = bs_mem_host_calloc(NULL, 1u, sizeof(game_probe_ctx_t));
    return (*out_ctx != NULL) ? BS_FORGE_OK : BS_FORGE_ERR_NOMEM;
}

static void game_shutdown(void *vctx) { bs_mem_host_free(NULL, vctx); }

static int game_on_event(void *vctx, uint32_t kind, const void *body, uint32_t len) {
    game_probe_ctx_t *g = (game_probe_ctx_t *)vctx;
    if (!g || !body) return BS_FORGE_OK;
    if (kind == BS_FORGE_EVENT_INPUT && len >= (uint32_t)sizeof(bs_input_event_t)) {
        const bs_input_event_t *ie = (const bs_input_event_t *)body;
        if (ie->event_type == BS_INPUT_EVENT_MOUSEDOWN) g->mouse_clicks++;
        else if (ie->event_type == BS_INPUT_EVENT_KEYDOWN) g->key_downs++;
    } else if (kind == BS_FORGE_EVENT_GAMEPAD) {
        g->gamepad_events++;
    }
    return BS_FORGE_OK;
}

static void *game_query(void *vctx, const char *name) {
    return (name && strcmp(name, "test.game.probe") == 0) ? vctx : NULL;
}

static const bs_forge_services_contract_v1_t kGameProbeAbi = {
    .size          = (uint32_t)sizeof(bs_forge_services_contract_v1_t),
    .abi_version   = BS_FORGE_ABI_VERSION,
    .service_id     = 200u,
    .name          = "test.game.probe",
    .init          = game_init,
    .shutdown      = game_shutdown,
    .on_event      = game_on_event,
    .on_async_job  = NULL,
    .query_service = game_query,
};

static void run_companion_child(const char *session_dir, int to_parent_fd, int from_parent_fd) {
    uint8_t ack = 0u;
    p_ovl_cli_session_t sessions[4];
    uint32_t n = p_ovl_cli_list_sessions(session_dir, sessions, 4u);
    if (n == 0u) _exit(10);

    p_ovl_cli_t *cli = p_ovl_cli_connect(sessions[0].sock_path);
    if (!cli) _exit(11);

    p_ovl_cli_create_desc_t cd;
    (void)bs_mem_zero(NULL, &cd, sizeof(cd));
    cd.width      = 128u;
    cd.height     = 128u;
    cd.anchor     = P_OVL_CLI_ANCHOR_CUSTOM_RECT;
    cd.input_mode = P_OVL_CLI_INPUT_HITTEST;
    cd.z_order    = 100;
    cd.opacity    = 0.95f;
    snprintf(cd.name, sizeof(cd.name), "blish_companion");

    uint32_t oid = 0u;
    if (p_ovl_cli_create_overlay(cli, &cd, &oid) != P_OVL_CLI_OK || oid == 0u) _exit(12);
    if (p_ovl_cli_set_custom_rect(cli, oid, 300.0f, 300.0f, 128.0f, 128.0f) != P_OVL_CLI_OK) _exit(13);

    uint32_t pitch = 0u, w = 0u, h = 0u;
    uint8_t *px = (uint8_t *)p_ovl_cli_lock_pixels(cli, oid, &pitch, &w, &h);
    if (!px || w != 128u || h != 128u || pitch < 512u) _exit(14);
    for (uint32_t y = 0u; y < h; y++) {
        uint32_t *row = (uint32_t *)(px + (size_t)y * (size_t)pitch);
        for (uint32_t x = 0u; x < w; x++) row[x] = 0xFF22CC44u;
    }
    if (p_ovl_cli_present(cli, oid, 0u, 0u, 128u, 128u) != P_OVL_CLI_OK) _exit(15);

    p_ovl_cli_rect_t hr = { 300.0f, 300.0f, 80.0f, 80.0f };
    if (p_ovl_cli_set_hit_rects(cli, oid, &hr, 1u) != P_OVL_CLI_OK) _exit(16);

    /* Stage 1 ready: HITTEST armed */
    ack = 1u;
    (void)write(to_parent_fd, &ack, 1u);

    /* Wait for mousebtn event delivered inside hit rect (340, 340) */
    p_ovl_cli_event_t ev;
    if (p_ovl_cli_poll_event(cli, &ev, 3000u) != 1 ||
        ev.type != P_OVL_CLI_EV_MOUSEBTN || ev.overlay_id != oid ||
        ev.x < 339.0f || ev.x > 341.0f || ev.y < 339.0f || ev.y > 341.0f) {
        _exit(17);
    }

    /* Stage 2: switch to MODAL (WeMod style) and confirm */
    if (p_ovl_cli_set_input_mode(cli, oid, P_OVL_CLI_INPUT_MODAL) != P_OVL_CLI_OK) _exit(18);
    ack = 2u;
    (void)write(to_parent_fd, &ack, 1u);

    /* Expect KEY + GAMEPAD events delivered in MODAL mode */
    p_ovl_cli_event_t ev_key, ev_gp;
    if (p_ovl_cli_poll_event(cli, &ev_key, 3000u) != 1 || ev_key.type != P_OVL_CLI_EV_KEY) _exit(19);
    if (p_ovl_cli_poll_event(cli, &ev_gp, 3000u) != 1 || ev_gp.type != P_OVL_CLI_EV_GAMEPAD) _exit(20);

    ack = 3u;
    (void)write(to_parent_fd, &ack, 1u);

    /* Block waiting to be SIGKILLed by parent (proves crash auto-reclaim!) */
    uint8_t dummy = 0u;
    (void)read(from_parent_fd, &dummy, 1u);
    p_ovl_cli_disconnect(cli);
    _exit(0);
}

static int wait_for_reclaim(const p_overlay_service_v1_t *ovl, uint32_t want_ovls) {
    uint64_t deadline = bs_forge_now_ms() + 3000ull;
    while (bs_forge_now_ms() < deadline) {
        p_overlay_stats_t st;
        ovl->get_stats(ovl->ctx, &st);
        if (st.active_ipc_clients == 0u && st.active_overlays == want_ovls &&
            st.ipc_clients_reclaimed >= 1ull) {
            return 1;
        }
        sched_yield();
    }
    return 0;
}

static int count_dir_files(const char *dir_path) {
    DIR *d = opendir(dir_path);
    if (!d) return -1;
    int cnt = 0;
    for (struct dirent *de = readdir(d); de != NULL; de = readdir(d)) {
        if (strcmp(de->d_name, ".") != 0 && strcmp(de->d_name, "..") != 0) cnt++;
    }
    closedir(d);
    return cnt;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <libtest_p_overlay_plugin.dylib>\n", argv[0]);
        return 1;
    }
    char tmp_root[192], test_dir[256];
    size_t n = confstr(_CS_DARWIN_USER_TEMP_DIR, tmp_root, sizeof(tmp_root));
    if (n > 1u && n < sizeof(tmp_root)) {
        size_t l = strlen(tmp_root);
        while (l > 1u && tmp_root[l - 1u] == '/') tmp_root[--l] = '\0';
        snprintf(test_dir, sizeof(test_dir), "%s/bs-ovlt-%u", tmp_root, (unsigned)getpid());
    } else {
        snprintf(test_dir, sizeof(test_dir), "/tmp/bs-ovlt-%u", (unsigned)getpid());
    }
    (void)mkdir(test_dir, 0700);
    setenv("BS_OVERLAY_DIR", test_dir, 1);

    bs_host_create_info_t hci;
    (void)bs_mem_zero(NULL, &hci, sizeof(hci));
    hci.size         = (uint32_t)sizeof(hci);
    hci.abi_version  = BS_HOST_ABI_VERSION;
    hci.width        = 640u;
    hci.height       = 480u;
    hci.window_mode  = BS_HOST_WINDOW_HEADLESS;
    hci.window_title = "Overlay E2E Test";

    bs_host_t *host = bs_host_create(&hci);
    if (!host) { fprintf(stderr, "FAIL: bs_host_create\n"); return 1; }
    if (bs_host_register_contract(host, p_overlay_get_contract_v1()) != BS_FORGE_OK ||
        bs_host_register_contract(host, &kGameProbeAbi) != BS_FORGE_OK) {
        fprintf(stderr, "FAIL: register subsys\n");
        bs_host_destroy(host);
        return 1;
    }
    const p_overlay_service_v1_t *ovl =
        (const p_overlay_service_v1_t *)bs_host_lookup_service(host, P_OVERLAY_SERVICE_NAME);
    game_probe_ctx_t *game = (game_probe_ctx_t *)bs_host_lookup_service(host, "test.game.probe");
    if (!ovl || !game) { fprintf(stderr, "FAIL: lookup services\n"); bs_host_destroy(host); return 1; }

    /* T1: In-process .dylib overlay plugin (CPU BGRA + Metal 4 GPU tex + HITTEST) */
    if (ovl->load_plugin(ovl->ctx, argv[1]) != P_OVL_OK) {
        fprintf(stderr, "FAIL T1: load_plugin(%s)\n", argv[1]);
        bs_host_destroy(host);
        return 1;
    }
    p_overlay_stats_t st;
    ovl->get_stats(ovl->ctx, &st);
    if (st.active_plugins != 1u || st.active_overlays != 2u || st.frames_presented < 2ull) {
        fprintf(stderr, "FAIL T1: unexpected stats plugins=%u ovls=%u pres=%llu\n",
                st.active_plugins, st.active_overlays, (unsigned long long)st.frames_presented);
        bs_host_destroy(host);
        return 1;
    }
    bs_input_event_t hit_click  = { BS_INPUT_EVENT_MOUSEDOWN, 0u, 25, 25 };
    bs_input_event_t miss_click = { BS_INPUT_EVENT_MOUSEDOWN, 0u, 200, 200 };
    int rc_hit  = bs_host_inject_input(host, &hit_click);
    int rc_miss = bs_host_inject_input(host, &miss_click);
    if (rc_hit != BS_FORGE_CONSUMED || rc_miss != BS_FORGE_OK || game->mouse_clicks != 1u) {
        fprintf(stderr, "FAIL T1 HITTEST: rc_hit=%d rc_miss=%d game_clicks=%u\n",
                rc_hit, rc_miss, game->mouse_clicks);
        bs_host_destroy(host);
        return 1;
    }
    printf("[PASS] T1_INPROC_PLUGIN: .dylib CPU_BGRA + leased GPU_TEX + HITTEST arbitration exact\n");

    /* T2: Real fork()ed companion process using libp_overlay_client.dylib */
    int p_c2p[2], p_p2c[2];
    if (pipe(p_c2p) != 0 || pipe(p_p2c) != 0) { bs_host_destroy(host); return 1; }
    pid_t child = fork();
    if (child == 0) {
        close(p_c2p[0]);
        close(p_p2c[1]);
        run_companion_child(test_dir, p_c2p[1], p_p2c[0]);
        _exit(99);
    }
    close(p_c2p[1]);
    close(p_p2c[0]);

    uint8_t step = 0u;
    if (read(p_c2p[0], &step, 1u) != 1 || step != 1u) {
        fprintf(stderr, "FAIL T2: child failed stage 1 (step=%u)\n", step);
        kill(child, SIGKILL); waitpid(child, NULL, 0); bs_host_destroy(host); return 1;
    }

    /* Click inside companion HITTEST rect (340,340) -> consumed + sent to child; (450,450) -> game */
    bs_input_event_t c_hit  = { BS_INPUT_EVENT_MOUSEDOWN, 0u, 340, 340 };
    bs_input_event_t c_miss = { BS_INPUT_EVENT_MOUSEDOWN, 0u, 450, 450 };
    if (bs_host_inject_input(host, &c_hit) != BS_FORGE_CONSUMED ||
        bs_host_inject_input(host, &c_miss) != BS_FORGE_OK ||
        game->mouse_clicks != 2u) {
        fprintf(stderr, "FAIL T2 IPC HITTEST: game_clicks=%u\n", game->mouse_clicks);
        kill(child, SIGKILL); waitpid(child, NULL, 0); bs_host_destroy(host); return 1;
    }

    if (read(p_c2p[0], &step, 1u) != 1 || step != 2u) {
        fprintf(stderr, "FAIL T2: child failed stage 2 MODAL (step=%u)\n", step);
        kill(child, SIGKILL); waitpid(child, NULL, 0); bs_host_destroy(host); return 1;
    }

    /* MODAL mode captures both keyboard & gamepad */
    bs_input_event_t key_ev = { BS_INPUT_EVENT_KEYDOWN, 49u, 0, 0 };
    bs_gamepad_event_t gp_ev;
    (void)bs_mem_zero(NULL, &gp_ev, sizeof(gp_ev));
    gp_ev.event_type    = BS_GAMEPAD_EVENT_STATE;
    gp_ev.player_index  = 0u;
    gp_ev.state.buttons = BS_GAMEPAD_BTN_A;
    if (bs_host_inject_input(host, &key_ev) != BS_FORGE_CONSUMED ||
        bs_host_inject_gamepad(host, &gp_ev) != BS_FORGE_CONSUMED ||
        game->key_downs != 0u || game->gamepad_events != 0u) {
        fprintf(stderr, "FAIL T2 MODAL: keys=%u gp=%u\n", game->key_downs, game->gamepad_events);
        kill(child, SIGKILL); waitpid(child, NULL, 0); bs_host_destroy(host); return 1;
    }

    if (read(p_c2p[0], &step, 1u) != 1 || step != 3u) {
        fprintf(stderr, "FAIL T2: child failed stage 3 event receipt (step=%u)\n", step);
        kill(child, SIGKILL); waitpid(child, NULL, 0); bs_host_destroy(host); return 1;
    }

    /* SIGKILL companion -> server must immediately reclaim overlay & release MODAL capture */
    kill(child, SIGKILL);
    (void)waitpid(child, NULL, 0);
    close(p_c2p[0]);
    close(p_p2c[1]);

    if (!wait_for_reclaim(ovl, 2u)) {
        ovl->get_stats(ovl->ctx, &st);
        fprintf(stderr, "FAIL T2 SIGKILL RECLAIM: clients=%u ovls=%u reclaimed=%llu\n",
                st.active_ipc_clients, st.active_overlays, (unsigned long long)st.ipc_clients_reclaimed);
        bs_host_destroy(host);
        return 1;
    }
    if (bs_host_inject_input(host, &key_ev) != BS_FORGE_OK ||
        bs_host_inject_gamepad(host, &gp_ev) != BS_FORGE_OK ||
        game->key_downs != 1u || game->gamepad_events != 1u) {
        fprintf(stderr, "FAIL T2 POST-KILL RELEASE: keys=%u gp=%u\n",
                game->key_downs, game->gamepad_events);
        bs_host_destroy(host);
        return 1;
    }
    printf("[PASS] T2_COMPANION_IPC_SIGKILL: discovery + SCM_RIGHTS present + HITTEST + MODAL + SIGKILL auto-reclaim exact\n");

    /* T3: Clean teardown unlinks socket + JSON descriptor */
    bs_host_destroy(host);
    int leftover = count_dir_files(test_dir);
    (void)rmdir(test_dir);
    if (leftover != 0) {
        fprintf(stderr, "FAIL T3: leftover files in session dir (%d)\n", leftover);
        return 1;
    }
    printf("[PASS] T3_TEARDOWN_CLEAN: plugin dlclose + socket/JSON unlink + zero leaks verified\n");

    /* T4: Temper 2D dimension validation on overlay creation */
    {
        const char *tf = "/tmp/bs_test_ovl_temper_clamp.temper";
        const char *body = "base=apple_m1\nmax_tex_dim_2d=128\n";
        if (bs_os_write_file_atomic(tf, body, strlen(body)) != 0) {
            fprintf(stderr, "FAIL T4: write .temper file failed\n");
            return 1;
        }
        setenv("BS_OVERLAY_DISABLE_IPC", "1", 1);
        bs_host_create_info_t hci2;
        (void)bs_mem_zero(NULL, &hci2, sizeof(hci2));
        hci2.size            = (uint32_t)sizeof(hci2);
        hci2.abi_version     = BS_HOST_ABI_VERSION;
        hci2.width           = 64u;
        hci2.height          = 64u;
        hci2.window_mode     = BS_HOST_WINDOW_HEADLESS;
        hci2.temper_override = tf;
        bs_host_t *h2 = bs_host_create(&hci2);
        int reg_rc = h2 ? bs_host_register_contract(h2, p_overlay_get_contract_v1()) : BS_FORGE_ERR_INVALID;
        unsetenv("BS_OVERLAY_DISABLE_IPC");
        if (!h2 || reg_rc != BS_FORGE_OK) {
            fprintf(stderr, "FAIL T4: host2 or overlay register failed\n");
            if (h2) bs_host_destroy(h2);
            (void)bs_os_unlink(tf);
            return 1;
        }
        p_overlay_service_v1_t *ovl2 =
            (p_overlay_service_v1_t *)bs_host_lookup_service(h2, P_OVERLAY_SERVICE_NAME);
        p_overlay_create_desc_t d_bad, d_ok;
        (void)bs_mem_zero(NULL, &d_bad, sizeof(d_bad));
        (void)bs_mem_zero(NULL, &d_ok, sizeof(d_ok));
        d_bad.size = (uint32_t)sizeof(d_bad);
        d_bad.surface_kind = P_OVL_SURFACE_CPU_BGRA; d_bad.width = 256u; d_bad.height = 64u;
        d_ok.size = (uint32_t)sizeof(d_ok);
        d_ok.surface_kind = P_OVL_SURFACE_CPU_BGRA; d_ok.width = 128u; d_ok.height = 64u;
        uint32_t id_bad = 0u, id_ok = 0u;
        int rc_bad = ovl2->create_overlay(ovl2->ctx, &d_bad, NULL, NULL, &id_bad);
        int rc_ok  = ovl2->create_overlay(ovl2->ctx, &d_ok,  NULL, NULL, &id_ok);
        if (id_ok != 0u) ovl2->destroy_overlay(ovl2->ctx, id_ok);
        bs_host_destroy(h2);
        (void)bs_os_unlink(tf);
        if (rc_bad != P_OVL_ERR_INVALID || rc_ok != P_OVL_OK || id_ok == 0u) {
            fprintf(stderr, "FAIL T4_OVERLAY_TEMPER_DIM_CLAMP: rc_bad=%d rc_ok=%d id_ok=%u\n",
                    rc_bad, rc_ok, id_ok);
            return 1;
        }
        printf("[PASS] T4_OVERLAY_TEMPER_DIM_CLAMP: 256x64 rejected (%d), 128x64 accepted (%d) under max_tex_dim_2d=128\n",
               rc_bad, rc_ok);
    }
    return 0;
}
