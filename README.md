# Blacksmith Overlay Compositor Patron (`frumplethrall/Blacksmith.overlay.patron`)

[![Latest Release](https://img.shields.io/github/v/release/frumplethrall/Blacksmith.overlay.patron?display_name=tag&label=Release)](https://github.com/frumplethrall/Blacksmith.overlay.patron/releases/latest)

**Blacksmith Overlay Compositor Patron (`overlay.patron`)** composites interactive in-game overlays, HUD widgets, Win32 layered topmost windows, and crash-isolated out-of-process companion apps (such as BlishHUD, WeMod, DPS meters, or [Spotify Mini-Player](https://github.com/frumplethrall/Blacksmith.spotify.patron)) directly inside [Blacksmith Forge](https://github.com/frumplethrall/Blacksmith.forge)'s game window—remaining visible even in native macOS Full Screen Spaces.

Built strictly against the [Blacksmith SDK](https://github.com/frumplethrall/Blacksmith.sdk), `overlay.patron` runs at overlay priority in Forge's event pipeline so interactive overlays consume pointer and keyboard input cleanly before events reach the underlying game.

- **Capabilities Provided:** `feature.overlay`
- **Dependencies:** Standalone (requires no other Patron)
- **License:** [MIT License](LICENSE)

---

## How It Works

```mermaid
flowchart LR
    InProc["In-Process Overlay Plugin\n(e.g. spotify.patron · Custom HUDs)"]
    Comp["Out-of-Process Companion App\n(BlishHUD · WeMod · Swift · Electron)\nlibp_overlay_client.dylib"]
    Wine["Win32 Layered Topmost Window\n(Shopkeep Ingress)"]
    Ovl["overlay.patron (MH_BUNDLE)\nZ-Ordered Surfaces · Input Arbiter · Local IPC"]
    Win["Blacksmith Window Shell\n(CoreAnimation Overlay Layers)"]

    InProc --> Ovl
    Comp -. "Shared-Memory Local IPC" .-> Ovl
    Wine --> Ovl
    Ovl --> Win
```

### Input Arbitration Modes
- **Passthrough:** Click-through HUDs (meters, timers, status banners) where all pointer and keyboard input passes directly to the game.
- **Hit-Test:** Selective widget interaction where pointer events inside registered widget bounds are consumed by the overlay while events outside continue to the game.
- **Modal:** Full interactive menus that automatically release relative-mouse capture while open and restore it on dismiss.

### Companion Client Library (`libp_overlay_client.dylib`)
This repository also builds **`libp_overlay_client.dylib`** and runnable in-process and out-of-process examples (`examples/`), with zero dependency on Apple UI or Metal frameworks. See `OVERLAY_PLUGIN_GUIDE.md` in [Blacksmith.sdk](https://github.com/frumplethrall/Blacksmith.sdk) for the integration guide.

---

## Installation & Build

- **Blacksmith App:** Install and update `overlay.patron` from the **Patrons** tab in [Blacksmith.app](https://github.com/frumplethrall/Blacksmith). Blacksmith verifies the release archive against [`blacksmith-source.json`](blacksmith-source.json) before installing into `~/Library/Application Support/Blacksmith/Patrons/`.
- **Building from Source:** Requires Apple Silicon macOS and an installed [Blacksmith SDK](https://github.com/frumplethrall/Blacksmith.sdk) (`BLACKSMITH_SDK`, default `~/Library/Application Support/Blacksmith/SDK`):
  ```sh
  make          # Build signed overlay.patron and libp_overlay_client.dylib
  make audit    # Verify bundle structure, single export, isolation, and codesign
  make test     # Run overlay compositor, input arbitration, and IPC test suites
  make install  # Install into ~/Library/Application Support/Blacksmith/Patrons/
  ```

---

## Licensing

- **Blacksmith Overlay Compositor Patron (`frumplethrall/Blacksmith.overlay.patron`):** [MIT License](LICENSE).
