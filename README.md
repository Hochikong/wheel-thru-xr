# Wheel Thru XR

**English** | [简体中文](README.zh-CN.md)

A PC-side **OpenXR implicit layer** that cuts world-anchored *passthrough windows* (per-pixel alpha
cut-outs) into VR games streamed to a **PICO Space Pro** via **PICO Connect / PicoStreamingXR** —
built and tested with **iRacing** (D3D11, native OpenXR), with an in-world controller toolbar,
profile slots, per-car auto-switching and a launcher.

A "passthrough window" is a world-anchored or head-locked plane (rounded rectangle, ellipse or
free-form polygon) where the layer forces the game's projection layer to `ALPHA_BLEND` and writes
`alpha = 0` into the D3D11 swapchain image; the PICO runtime then shows the real world (VST
passthrough) through that region. Windows, sizes, feather, strength and profiles are edited in
VR with the PICO controllers through an in-world toolbar.

> Scope notes: no VST pixel access / no digital zoom of the passthrough image (VST is composited
> on the headset at true world scale); this is a pure alpha mask. PC only — nothing is installed
> on the headset. Not affiliated with PICO or iRacing.

## Screenshots

![A real desk monitor seen through a passthrough window; in-world toolbar with polygon drawing armed](docs/images/show1.png)

*A real monitor seen through an alpha passthrough window (green outline = active matte); the in-world
toolbar in edit mode (`Ctrl+Alt+T`), polygon drawing armed (cyan ray cursor visible).*

![The real racing wheel and button box seen through a passthrough window in iRacing](docs/images/show2.png)

*iRacing cockpit: the real steering wheel, button box and display on the desk are visible through a
rounded-rectangle passthrough window aligned with the virtual cockpit.*

## Features

- Force `XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND` + `XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT | UNPREMULTIPLIED`
  on the target app's projection layer; write alpha into the colour swapchain **before
  `xrReleaseSwapchainImage`** (the runtime bridges the image around release time).
- Up to 8 mattes per profile: rounded rect / ellipse / polygon (drag-draw rectangle, point-by-point
  polygon with live wire + cursor preview), per-eye ray-cast projection (PICO's asymmetric
  mirror-image frusta are handled), stereo-correct.
- Controller editing (own action set attached to the game session; PICO `pico4s/pico4_controller`
  profile via `XR_BD_controller_interaction`): trigger = grab & drag, thumbstick = scale / push-pull,
  left menu = hide / show. Tracking-loss protection (jump rejection, bounded position).
- In-world toolbar (hotkey `Ctrl+Alt+T`): add/delete, hide/show, prev/next, scale, shape, strength,
  feather, radius, rotate (yaw/pitch/roll), trace mode (whole-view semi-transparent backdrop),
  follow-head (HUD), polygon draw, bind-to-car, reset to saved, save, Profile slots, undo/redo,
  title-bar drag, cyan ray cursor, toast feedback.
- 9 profile slots (`%LOCALAPPDATA%\PSPDeskPortal\profiles\slotN.txt`), auto-save on exit,
  **per-car auto-switch** through iRacing shared memory (read-only watcher `psp_car_watch.ps1` →
  `current_car.txt` + `car_map.txt`, toolbar button `绑定本车`).
- Launcher / pre-flight (`scripts\psp_launcher.cmd`): checks layer build & registration, active
  OpenXR runtime (PicoStreamingXR), iRacing OpenXR ini, iRacing install, PICO services, car
  watcher, log; one-click fixes; launches iRacing with the car watcher.

Keyboard hotkeys (all `Ctrl+Alt+…`): arrows move 2 cm, PgUp/PgDn depth 5 cm, `=`/`-` scale ±5 %,
`[`/`]` radius, `,`/`.` strength ±0.05, `\` shape toggle, `F` follow-head, `H` hide/show,
`R` recenter & re-anchor, `N` add matte, `Delete` delete active, `;` next matte, `T` toolbar,
`Backspace` reset to saved, `S`/`L` save / reload profile.

## Repository layout

```
src/layer/pspportal_layer.cpp   the OpenXR implicit layer (pspportal_layer.dll)
src/common/psp_log.*            small logging helper (layer.log)
src/testapp/main.cpp            psp_testapp: D3D11 OpenXR test app (alpha pattern / layer target test)
manifest/pspportal_layer.json   layer manifest (built copy goes to build/portal/portal/layer/)
scripts/                        build, register, launcher, car watcher, run helpers (.bat / .ps1)
docs/dev-environment.md         dev environment notes (toolchain, OpenXR SDK, loader basics)
docs/hello-layer.md             engineering log: milestones + root causes (6.1 … 6.16)
research/...-feasibility.md     feasibility research (PICO streaming passthrough, iRacing)
CMakeLists.txt, CMakePresets.json
```

Not in git: `build/` (CMake outputs), `third_party/` (OpenXR-SDK-Source clone + OpenXR-Tracing,
fetched by scripts), `logs/` (runtime/test logs).

## Build (Windows 10/11 x64)

Requirements: Visual Studio 2022 (MSVC v143, CMake, Windows SDK 10.0.22621), Git, PowerShell.

1. Fetch the OpenXR SDK sources into `third_party/OpenXR-SDK-Source` (branch `release-1.1.65`
   with submodules) — see `docs/dev-environment.md`.
2. `scripts\build_hello_xr.bat` — builds the OpenXR loader into `build/openxr-sdk`
   (only `BUILD_API_LAYERS=OFF`; headers + `openxr_loader.lib` are what the layer needs).
3. `scripts\build_portal.bat` — builds `pspportal_layer.dll` + `psp_testapp.exe` into
   `build/portal/portal/{layer,testapp}`.
4. `scripts\layer_register.cmd` — registers the layer per-user (`HKCU\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit`,
   no admin). `scripts\layer_unregister.cmd` undoes that; `PSP_DISABLE_LAYER=1` disables it per process.

## Run

- Pre-flight & launch: `scripts\psp_launcher.cmd` (GUI). CLI: `psp_launcher.ps1 -Check | -Fix | -Launch`.
- Start PICO Connect, connect the Space Pro, launch iRacing (OpenXR mode), enter a session;
  press `Ctrl+Alt+T` for the toolbar. In the car, wait a few seconds for the car watcher, pick a
  Profile slot, arrange the windows, press `绑定本车` and `保存`.
- Test app without iRacing: `scripts\run_testapp.bat --mode hole|checker|gradient --blend opaque|alpha`.
  `scripts\run_testapp_layer_target.bat` poses psp_testapp as the target app (`PSP_APPS=psp_testapp`)
  so the layer's blend forcing + alpha pass can be checked without iRacing.

Environment variables (layer): `PSP_APPS`, `PSP_DISABLE_LAYER`, `PSP_FORCE_BLEND`, `PSP_ALPHA_PASS`,
`PSP_HOLE`, `PSP_FEATHER`, `PSP_HOLE_DIST`, `PSP_MATTE_FILE`, `PSP_TOOLBAR=1`.
Layer log: `%LOCALAPPDATA%\PSPDeskPortal\logs\layer.log`.

## Download

Pre-built release packages (layer DLL + manifest + runtime scripts) are attached to the
[Releases](../../releases) page. Unzip anywhere and run `scripts\psp_launcher.cmd` (it finds the
`layer\` folder next to `scripts\` and can register the layer / fix the iRacing ini for you).

## Status / limitations

- Only PicoStreamingXR (PICO Connect) + D3D11 + OpenXR was implemented and tested (iRacing).
- VST passthrough cannot be scaled/minified; only alpha cut-outs are possible (see research doc).
- Per-car auto-switch relies on reading iRacing's official shared memory (irsdk, read-only) from
  an external PowerShell watcher; no injection into the game process.
- No warranty. Use at your own risk.

## License

Apache License 2.0 — see [LICENSE](LICENSE).
