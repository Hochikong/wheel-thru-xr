# Wheel Thru XR

**English** | [简体中文](README.zh-CN.md)

A PC-side **OpenXR implicit layer** that cuts world-anchored *passthrough windows* into VR games —
built and tested with **iRacing** (D3D11, native OpenXR), with an in-world controller toolbar,
profile slots, per-car auto-switching and a launcher.

Two streaming runtimes are supported (picked automatically from the OpenXR runtime name):

- **PICO Connect / PicoStreamingXR** (PICO Space Pro): true per-pixel alpha — the layer forces
  `ALPHA_BLEND` and writes `alpha = 0` into the D3D11 swapchain; the runtime shows VST passthrough
  through that region.
- **Virtual Desktop / VDXR** (Quest 2/3/3S/Pro; also Pico via VD): VDXR has no alpha path (OPAQUE
  only), so the same matte is painted in Virtual Desktop's *VR Passthrough* chroma-key colour
  (default RGB `0,0,180`) and the VD headset client swaps that colour for the camera image.

A "passthrough window" is a world-anchored or head-locked plane (rounded rectangle, ellipse or
free-form polygon). Windows, sizes, feather, strength and profiles are edited in VR with the
controllers through an in-world toolbar.

> Scope notes: no VST pixel access / no digital zoom of the passthrough image (VST is composited
> on the headset at true world scale); PC only — nothing is installed on the headset. Not
> affiliated with PICO, Virtual Desktop or iRacing.

## Screenshots

![A real desk monitor seen through a passthrough window; in-world toolbar with polygon drawing armed](docs/images/show1.png)

*A real monitor seen through an alpha passthrough window (green outline = active matte); the in-world
toolbar in edit mode (`Ctrl+Alt+T`), polygon drawing armed (cyan ray cursor visible).*

![The real racing wheel and button box seen through a passthrough window in iRacing](docs/images/show2.png)

*iRacing cockpit: the real steering wheel, button box and display on the desk are visible through a
rounded-rectangle passthrough window aligned with the virtual cockpit.*

## Features

- **Backend auto-selection** from `xrGetInstanceProperties().runtimeName`: PICO XR Runtime → `alpha`
  backend; VirtualDesktopXR → `chroma` backend (override with `PSP_BACKEND=alpha|chroma`).
- Alpha backend: force `XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND` + `XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT | UNPREMULTIPLIED`
  on the target app's projection layer; write alpha into the colour swapchain **before
  `xrReleaseSwapchainImage`** (the runtime bridges the image around release time).
- Chroma backend (Virtual Desktop): keep the app's `OPAQUE` blend mode (VDXR rejects anything else),
  leave layer flags alone, and blend the mask area towards the chroma-key colour (`PSP_KEY=R,G,B`,
  default `0,0,180`) in the same swapchain pass. Trace mode becomes a full-key backdrop in this mode.
- Up to 8 mattes per profile: rounded rect / ellipse / polygon (drag-draw rectangle, point-by-point
  polygon with live wire + cursor preview), per-eye ray-cast projection (PICO's asymmetric
  mirror-image frusta are handled), stereo-correct.
- Controller editing (own action set attached to the game session): trigger = grab & drag,
  thumbstick = scale / push-pull, left menu = hide / show. PICO controllers bind through
  `pico4_controller` (the layer only appends `XR_BD_controller_interaction` if the runtime
  advertises it); Quest Touch controllers through `/interaction_profiles/oculus/touch_controller`
  (VDXR). Tracking-loss protection (jump rejection, bounded position).
- In-world toolbar (hotkey `Ctrl+Alt+T`): add/delete, hide/show, prev/next, scale, shape, strength,
  feather, radius, rotate (yaw/pitch/roll), trace mode (whole-view semi-transparent backdrop),
  follow-head (HUD), polygon draw, bind-to-car, reset to saved, save, Profile slots, undo/redo,
  title-bar drag, cyan ray cursor, toast feedback.
- 9 profile slots (`%LOCALAPPDATA%\PSPDeskPortal\profiles\slotN.txt`), auto-save on exit,
  **per-car auto-switch** through iRacing shared memory (read-only watcher `psp_car_watch.ps1` →
  `current_car.txt` + `car_map.txt`, toolbar button `绑定本车`).
- Launcher / pre-flight (`scripts\psp_launcher.cmd`): checks layer build & registration, active
  OpenXR runtime (PicoStreamingXR or VDXR), iRacing OpenXR ini, iRacing install, PICO services, car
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

Environment variables (layer): `PSP_BACKEND=auto|alpha|chroma`, `PSP_KEY=R,G,B`, `PSP_APPS`,
`PSP_DISABLE_LAYER`, `PSP_FORCE_BLEND`, `PSP_ALPHA_PASS`, `PSP_HOLE`, `PSP_FEATHER`,
`PSP_HOLE_DIST`, `PSP_MATTE_FILE`, `PSP_TOOLBAR=1`.
Layer log: `%LOCALAPPDATA%\PSPDeskPortal\logs\layer.log` (contains `runtime: name=... -> backend=...`).

## Virtual Desktop (Quest) support

Use Virtual Desktop instead of PICO Connect when streaming to a Quest (or Pico via VD):

1. Virtual Desktop Streamer (PC): Options → OpenXR runtime → **VDXR**. Launch iRacing in **OpenXR**
   mode from Virtual Desktop (Games tab). The layer auto-selects the `chroma` backend (the log shows
   `runtime: name='VirtualDesktopXR' ... -> backend=chroma`).
2. Virtual Desktop (in the headset): **Streaming → VR Passthrough → Environment** checked →
   *Configure…* → colour **R 0, G 0, B 180** (or `PSP_KEY` with another colour), **Similarity**
   about 12–25 %, **Smoothness** about 12 %, **Passthrough Opacity** 100 %. VR Passthrough only
   works with **VR Frame Rate ≤ 90** fps.
3. Virtual Desktop **Advanced Options**: enable **Track controllers** and
   **Forward tracking data to PC** (needed for the layer's controller editing through VDXR; restart
   the stream after changing them).
4. For clean edges prefer **HEVC 10-bit** or **AV1** and a high bitrate (chroma key fringes come
   from compression). Pick a key colour that does not occur in the scene — deep blue `0,0,180` is
   the VD default; magenta `255,0,255` is an alternative (set the same value in VD and via
   `PSP_KEY=255,0,255`).
5. Controls (Quest Touch): **trigger** = grab the matte under the ray and drag it, **thumbstick**
   (while grabbing) = scale up/down, push/pull along the normal, **left menu** = hide / show the
   active matte. Hotkeys and the toolbar work as on PICO.

Notes for the chroma backend:

- It is a chroma key, not alpha: there is no partial transparency — keep **strength = 0** (default)
  for the window to pass through. *Trace* mode switches to a full-key backdrop in this mode.
- Edges are subject to video compression (fringing); tune Similarity / Smoothness / bitrate.
- Quest 3 / 3S / Pro have colour passthrough; Quest 2 passthrough is black & white.

## Download

Pre-built release packages (layer DLL + manifest + runtime scripts) are attached to the
[Releases](../../releases) page. Unzip anywhere and run `scripts\psp_launcher.cmd` (it finds the
`layer\` folder next to `scripts\` and can register the layer / fix the iRacing ini for you).

## Status / limitations

- Implemented and tested: PicoStreamingXR (PICO Connect, alpha backend) on PICO Space Pro +
  iRacing; VDXR (Virtual Desktop, chroma backend) runtime detection / swapchain painting verified
  with `psp_testapp`, full in-headset validation on Quest 3 / 3S still pending.
- Only D3D11 + OpenXR + iRacing was tested (no D3D12 / Vulkan).
- VST passthrough cannot be scaled/minified; only cut-outs are possible (see research doc).
- The chroma backend is keyed on colour, not alpha: no partial transparency, edge fringing, and a
  key colour must be chosen that is absent from the scene.
- Per-car auto-switch relies on reading iRacing's official shared memory (irsdk, read-only) from
  an external PowerShell watcher; no injection into the game process.
- No warranty. Use at your own risk.

## License

Apache License 2.0 — see [LICENSE](LICENSE).
