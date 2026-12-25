# Blacksmith Overlay Compositor Patron (`frumplethrall/Blacksmith.overlay.patron`)

The **Overlay Compositor Patron (`overlay.patron`)** powers interactive in-game overlays, widgets, Win32 layered topmost windows, and crash-isolated companion apps (such as BlishHUD, WeMod, DPS meters, or [Spotify Mini-Player](https://github.com/frumplethrall/Blacksmith.spotify.patron)) directly inside Blacksmith's game window — staying visible even in **macOS native Full Screen Spaces**.

- **Patron Version:** `0.1.1.0` (Minimum Blacksmith SDK: `0.4.2.0`, `sdk_abi = 1`)
- **Provides:** `feature.overlay` (`"overlay.v1"`)
- **Requires:** None (Blacksmith Forge Runtime only)
- **Event Priority:** `BS_FORGE_PRIO_OVERLAY` (`100` — receives input first and consumes hits cleanly)
- **Category:** Overlay & HUD *(Recommended)*

---

## How `overlay.patron` Works

```mermaid
flowchart LR
    INP["In-Process Overlay Plugin\n(e.g. spotify.patron / ImGui)\np_overlay_plugin_v1_t"]
    CMP["Out-of-Process Companion App\n(BlishHUD / WeMod / Swift / Electron)\nlibp_overlay_client.dylib"]
    WINE["Wine WS_EX_LAYERED Topmost HWND\n(Shopkeep Ingress)"]
    OVL["overlay.patron (MH_BUNDLE)\n14 Z-Ordered Surfaces · Hit-Test & Modal Arbiter · kqueue IPC"]
    WIN["Blacksmith Window Shell\n(host.window.v1 -> CoreAnimation Layers)"]

    INP --> OVL
    CMP -. "AF_UNIX + SCM_RIGHTS SHM" .-> OVL
    WINE --> OVL
    OVL --> WIN
```

### Three Live Input Modes
- **`P_OVL_INPUT_PASSTHROUGH`:** Click-through HUDs (DPS meters, timers, song banners) — all input goes straight to the game.
- **`P_OVL_INPUT_HITTEST`:** Clickable widgets (BlishHUD style) — clicks inside registered hit rects are consumed by the overlay (`BS_FORGE_CONSUMED`), while clicks outside pass to the game.
- **`P_OVL_INPUT_MODAL`:** Full interactive menus (Steam Overlay / WeMod style) — automatically releases FPS relative-mouse lock (`GCMouse`) and restores it when closed.

### Companion App SDK (`libp_overlay_client.dylib`)
This repository also builds **`libp_overlay_client.dylib`** (`include/p_overlay_client.h`), linking strictly `/usr/lib/libSystem.B.dylib` (zero Apple UI/Metal frameworks), plus two runnable examples (`examples/overlay_inproc_widget` and `examples/overlay_companion_ipc`). See `OVERLAY_PLUGIN_GUIDE.md` in [Blacksmith.sdk](https://github.com/frumplethrall/Blacksmith.sdk) for the full developer walkthrough.

---

## Installing (Players)

- **Recommended (1-Click):** Open [Blacksmith](https://github.com/frumplethrall/Blacksmith) → **03 PATRONS** → install **Blacksmith Overlay Compositor Patron**.
- **Manual:** Download `overlay.patron.zip` from [Releases](https://github.com/frumplethrall/Blacksmith.overlay.patron/releases), unzip `overlay.patron`, and drop it into `~/Library/Application Support/Blacksmith/Patrons/`.

---

## Building, Auditing & Testing (Developers)

Built strictly against an installed **[Blacksmith SDK](https://github.com/frumplethrall/Blacksmith.sdk)** (`BLACKSMITH_SDK`, default `~/Library/Application Support/Blacksmith/SDK`):

```sh
make          # build signed build/overlay.patron + libp_overlay_client.dylib
make audit    # verify MH_BUNDLE, 1 export, 0 frameworks, 0 globals, deep codesign
make test     # run overlay compositor, hit-test/modal arbitration, and kqueue IPC tests
make release  # stage verified Release Build/Patrons/overlay.patron
make install  # install into ~/Library/Application Support/Blacksmith/Patrons/
```

---

## Valid Source & Releases

Ships a verified `blacksmith-source.json` (`kind = "patron"`) stamped with live SHA-256 checksums on every GitHub Release for one-click updates in Blacksmith.
