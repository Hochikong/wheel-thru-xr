// PSP Desk Portal - OpenXR implicit API layer.
//
// What it does for whitelisted applications (default: iRacingSim64DX11):
//   1. forces xrEndFrame.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND;
//   2. sets XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT (0x2) and
//      XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT (0x4) on every projection layer
//      (without 0x2 the runtime ignores texture alpha - OpenXR spec 10.6.2);
//   3. overwrites the ALPHA channel of the D3D11 colour swapchain image(s) with a
//      world-anchored "matte" (rounded rectangle / ellipse, SDF + feather, metres):
//        - the matte is defined in an anchor frame captured at session start
//          (mid-eye pose) and stays fixed in tracked space (world-locked);
//        - it is ray-cast per eye in the pixel shader using each eye's real pose + fov
//          (PicoStreamingXR gives asymmetric mirror-image frusta, so a plain same-UV
//          hole would not fuse);
//        - the alpha write happens BEFORE xrReleaseSwapchainImage (the runtime samples
//          the image around release time) and again in xrEndFrame as a fallback;
//   4. dev/desktop hotkeys (Ctrl+Alt+ ...) move / size / recenter the matte and save a
//      profile (matte.txt). Controller editing UI is the next milestone.
//   All other applications (and all other calls) are pure pass-through.
//
// Backends (picked from xrGetInstanceProperties().runtimeName after xrCreateInstance; PSP_BACKEND overrides):
//   alpha  - PICO XR Runtime (PicoStreamingXR): steps 1-3 above - force ALPHA_BLEND + layer alpha flags,
//            write per-pixel alpha into the D3D11 colour swapchain.
//   chroma - Virtual Desktop (VDXR): VDXR supports OPAQUE only (xrEndFrame returns
//            XR_ERROR_ENVIRONMENT_BLEND_MODE_UNSUPPORTED for ALPHA_BLEND) and has no alpha pass-through.
//            The same matte is painted as Virtual Desktop's "VR Passthrough" chroma-key colour
//            (default RGB 0,0,180, set in VD > Streaming > VR Passthrough > Environment > Configure) into
//            the colour swapchain instead; the VD headset client swaps that colour for the camera image.
//            Quest Touch controllers are bound through /interaction_profiles/oculus/touch_controller.
//
// Environment variables (read at instance creation):
//   PSP_BACKEND=auto|alpha|chroma  passthrough backend (default auto: VDXR -> chroma, else alpha)
//   PSP_KEY=R,G,B              chroma backend key colour, sRGB 0..255 (default 0,0,180 = VD deep blue)
//   PSP_DISABLE_LAYER=1        pass-through everything (same name as manifest disable_environment)
//   PSP_APPS=a,b               whitelist of applicationName values (default: iRacingSim64DX11)
//   PSP_FORCE_BLEND=0          do not touch environmentBlendMode / layer flags
//   PSP_ALPHA_PASS=0           do not touch swapchain alpha (blend forcing only)
//   PSP_HOLE=x,y,w,h           default matte rect in UV of the anchor view (default: 0.375,0.375,0.25,0.25)
//   PSP_HOLE_DIST=1.0          default matte distance in metres in front of the anchor
//   PSP_MATTE_FILE=path        override the profile file (tests)
//   PSP_TOOLBAR=1              start with the edit-mode toolbar visible
// Log: %PSP_LOG_DIR%\layer.log (or %LOCALAPPDATA%\PSPDeskPortal\logs\layer.log).
//
// Hotkeys while the target app is running (global, Ctrl+Alt combos):
//   Left/Right/Up/Down   move matte 2 cm (anchor right/up)
//   PgUp / PgDn          move matte 5 cm forward / back
//   = / -  (or numpad + / -)  scale matte +/- 5 %
//   [ / ]                corner radius -/+ 1 cm
//   , / .                strength (opacity inside) +0.05 / -0.05
//   \                    toggle shape rounded-rect <-> ellipse
//   H                    hide / show matte
//   R                    recenter anchor to current gaze, matte back to 1 m in front
//   S                    save profile (also saved on session destroy)
//   L                    load profile
//   N                    add a new matte (copied default at 1 m in front; becomes active)  [max 8]
//   Delete               delete the active matte (the last one cannot be deleted)
//   ;                    select the next matte as active (hotkeys / menu button act on the active matte)
//   Backspace            reset: discard all edits since the last save (reload current profile slot)
//   F                    toggle "follow head" on the active matte (HUD-style: pose becomes relative to the
//                        current head frame and the matte follows the head; world-locked otherwise)
//   T                    show / hide the in-world toolbar (edit mode): point + trigger to click its buttons
//                        (add rect/ellipse, drag-draw rect, delete, hide/show, prev/next, scale, shape,
//                         strength/feather/radius, reset-to-saved, recenter, save, profile slot prev/next, close)
//
// Profiles: 9 slots in %LOCALAPPDATA%\PSPDeskPortal\profiles\slotN.txt (current slot in current.txt).
//
// Multiple mattes (up to 8) are supported; each has its own pose, size, radius, feather, strength,
// shape and enabled flag. Controller: point + trigger grabs whichever matte the ray hits (closest
// hit wins, it becomes active); menu button toggles the active matte.
//
// Controller editing (PICO controllers via our own action set, attached to the iRacing session):
//   right/left trigger   grab the matte (ray must hit it) and drag it in its plane
//   thumbstick (grabbing hand):  up/down = scale, left/right = push/pull along the matte normal
//   menu button          hide / show the matte
//   (a thin outline is always drawn around the matte; a cyan dot shows the ray hit point while hovering)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <openxr/openxr_loader_negotiation.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <initializer_list>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "psp_log.h"

using Microsoft::WRL::ComPtr;

namespace {

constexpr const char* kLayerName = "XR_APILAYER_PSPDESKPORTAL_layer";
constexpr XrCompositionLayerFlags kAlphaLayerFlags =
    XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT | XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;

// ---- configuration -----------------------------------------------------------------------

struct Config {
    bool disabled = false;
    bool forceBlend = true;
    bool alphaPass = true;
    std::vector<std::string> apps{"iRacingSim64DX11"};
    float hole[4] = {0.375f, 0.375f, 0.25f, 0.25f};
    float feather = 0.01f;
    float holeDist = 1.0f;  // metres in front of the anchor for the default matte
    bool toolbarOnStart = false;  // PSP_TOOLBAR=1: start with the edit-mode toolbar visible
    std::string backend = "auto";        // PSP_BACKEND: auto | alpha | chroma
    float keyRGB[3] = {0.0f, 0.0f, 180.0f};  // PSP_KEY=R,G,B (0..255 sRGB): Virtual Desktop chroma-key colour
};

Config g_cfg;
bool g_appIsTarget = false;
std::string g_appName;

// Passthrough backend selected for this instance:
//   Alpha  - PICO (PicoStreamingXR): force ALPHA_BLEND + layer alpha flags, write alpha = 0.
//   Chroma - Virtual Desktop (VDXR): no alpha path at all (VDXR only supports OPAQUE and rejects
//            any other environmentBlendMode), so paint the mask area in the Virtual Desktop
//            "VR Passthrough" chroma-key colour instead; the VD headset client swaps that colour
//            for the camera image.
enum class Backend { Alpha, Chroma };
Backend g_backend = Backend::Alpha;
std::string g_runtimeName;
std::string g_runtimeVersion;
bool g_runtimeIsVDXR = false;

const char* backend_name(Backend b) { return b == Backend::Chroma ? "chroma" : "alpha"; }

std::string env_string(const wchar_t* name) {
    wchar_t buf[1024];
    const DWORD n = GetEnvironmentVariableW(name, buf, 1024);
    if (n == 0 || n >= 1024) return {};
    char out[2048];
    WideCharToMultiByte(CP_UTF8, 0, buf, (int)n, out, sizeof(out) - 1, nullptr, nullptr);
    out[(n < 2047) ? n : 2047] = '\0';
    return std::string(out);
}

bool env_flag(const wchar_t* name, bool def) {
    const std::string v = env_string(name);
    if (v.empty()) return def;
    return !(v == "0" || v == "false" || v == "off");
}

void load_config() {
    g_cfg.disabled = env_flag(L"PSP_DISABLE_LAYER", false);
    g_cfg.toolbarOnStart = env_flag(L"PSP_TOOLBAR", false);
    g_cfg.forceBlend = env_flag(L"PSP_FORCE_BLEND", true);
    g_cfg.alphaPass = env_flag(L"PSP_ALPHA_PASS", true);

    const std::string apps = env_string(L"PSP_APPS");
    if (!apps.empty()) {
        g_cfg.apps.clear();
        size_t start = 0;
        while (start <= apps.size()) {
            const size_t comma = apps.find(',', start);
            std::string item = apps.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
            if (!item.empty()) g_cfg.apps.push_back(item);
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
    }

    const std::string hole = env_string(L"PSP_HOLE");
    if (!hole.empty()) {
        float f[4];
        if (sscanf_s(hole.c_str(), "%f,%f,%f,%f", &f[0], &f[1], &f[2], &f[3]) == 4) {
            for (int i = 0; i < 4; ++i) g_cfg.hole[i] = f[i];
        }
    }
    const std::string feather = env_string(L"PSP_FEATHER");
    if (!feather.empty()) g_cfg.feather = (float)atof(feather.c_str());
    const std::string dist = env_string(L"PSP_HOLE_DIST");
    if (!dist.empty()) {
        const float d = (float)atof(dist.c_str());
        if (d >= 0.1f && d <= 20.0f) g_cfg.holeDist = d;
    }
    const std::string backend = env_string(L"PSP_BACKEND");
    if (!backend.empty()) {
        std::string b = backend;
        for (auto& ch : b) ch = (char)tolower((unsigned char)ch);
        if (b == "alpha" || b == "chroma" || b == "auto") g_cfg.backend = b;
    }
    const std::string key = env_string(L"PSP_KEY");
    if (!key.empty()) {
        float k[3];
        if (sscanf_s(key.c_str(), "%f,%f,%f", &k[0], &k[1], &k[2]) == 3) {
            for (int i = 0; i < 3; ++i) g_cfg.keyRGB[i] = std::clamp(k[i], 0.0f, 255.0f);
        }
    }
}

bool app_matches(const char* appName) {
    if (!appName) return false;
    for (const auto& a : g_cfg.apps) {
        if (a == appName) return true;
    }
    return false;
}

// ---- small math helpers -------------------------------------------------------------------

struct Quat {
    float x = 0, y = 0, z = 0, w = 1;
};

Quat q_norm(Quat q) {
    const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (n < 1e-9f) return Quat{};
    q.x /= n; q.y /= n; q.z /= n; q.w /= n;
    return q;
}

Quat q_mul(const Quat& a, const Quat& b) {  // a * b
    return Quat{a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Quat q_conj(const Quat& q) { return Quat{-q.x, -q.y, -q.z, q.w}; }

// Rotate vector v by unit quaternion q: v' = v + 2*qw*(qv x v) + 2*(qv x (qv x v)).
void q_rotate(const Quat& q, const float v[3], float out[3]) {
    const float t[3] = {q.y * v[2] - q.z * v[1] + q.w * v[0], q.z * v[0] - q.x * v[2] + q.w * v[1],
                        q.x * v[1] - q.y * v[0] + q.w * v[2]};
    out[0] = v[0] + 2.0f * (q.y * t[2] - q.z * t[1]);
    out[1] = v[1] + 2.0f * (q.z * t[0] - q.x * t[2]);
    out[2] = v[2] + 2.0f * (q.x * t[1] - q.y * t[0]);
}

Quat quat_from_xr(const XrQuaternionf& q) { return q_norm(Quat{q.x, q.y, q.z, q.w}); }

// Rows of the rotation matrix for q (v' = R * v).
void quat_rows(const Quat& q, float r0[3], float r1[3], float r2[3]) {
    const float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    const float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    const float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    r0[0] = 1 - 2 * (yy + zz); r0[1] = 2 * (xy - wz);     r0[2] = 2 * (xz + wy);
    r1[0] = 2 * (xy + wz);     r1[1] = 1 - 2 * (xx + zz); r1[2] = 2 * (yz - wx);
    r2[0] = 2 * (xz - wy);     r2[1] = 2 * (yz + wx);     r2[2] = 1 - 2 * (xx + yy);
}

// ---- matte model + anchor -----------------------------------------------------------------

constexpr int kMaxPolyPts = 24;                            // polygon matte: max points
constexpr int kPolyVecPerMatte = kMaxPolyPts / 2;          // 2 points per float4 in the constant buffer

struct Matte {
    bool enabled = true;
    float pos[3] = {0.0f, 0.0f, -1.0f};  // anchor-frame position: x right, y up, -z forward (metres)
    Quat quat;                            // anchor-frame orientation offset (identity = facing the anchor view)
    float width = 0.55f, height = 0.47f;  // metres
    float radius = 0.04f;                 // corner radius metres
    float feather = 0.015f;               // edge feather metres
    float strength = 0.0f;                // alpha inside the matte: 0 = full passthrough, 1 = opaque
    int shape = 0;                        // 0 = rounded rectangle, 1 = ellipse
    bool followHead = false;              // true: pose is relative to the current head (mid-eye) frame -> HUD-style
    int polyCount = 0;                    // shape == 2: number of polygon points (>= 3 to be visible)
    float poly[kMaxPolyPts][2] = {};      // polygon points normalised to [-1,1] relative to the half extents
    bool trace = false;                   // 描图模式 backdrop: whole-view semi-transparent matte created by the toolbar
};

constexpr int kMaxMattes = 8;  // must match the shader constant-buffer arrays
Matte g_mattes[kMaxMattes];
int g_matteCount = 0;
int g_activeMatte = 0;  // target of keyboard hotkeys + gamepad menu toggle

// Anchor frame: captured once per session from the mid-eye pose; matte poses are expressed
// relative to it. World-locked because the anchor itself is fixed in the reference space.
bool g_anchorValid = false;
float g_anchorPos[3] = {0, 0, 0};
Quat g_anchorQuat;
// Current head (mid-eye) pose expressed in the anchor frame; refreshed every frame. Mattes with
// followHead use this frame instead of the anchor frame.
float g_headPosA[3] = {0, 0, 0};
Quat g_headQuatA;
bool g_matteStateReady = false;  // true once g_mattes[] is either loaded from the profile or initialised
bool g_matteDirty = false;

constexpr int kProfileSlots = 9;
int g_profileSlot = 1;  // 1..kProfileSlots
extern float g_toolbarPos[3];  // defined in the toolbar section (saved/loaded with the profile)

void ensure_parent_dir(const std::wstring& file);

std::wstring psp_data_dir() {
    wchar_t buf[1024];
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, 1024);
    return (n > 0 && n < 1024) ? std::wstring(buf, n) + L"\\PSPDeskPortal" : std::wstring(L"PSPDeskPortal");
}

std::wstring env_mat_path() {
    const std::string env = env_string(L"PSP_MATTE_FILE");
    if (env.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, env.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, env.c_str(), -1, &w[0], n);
    return w;
}

std::wstring profile_slot_path(int slot) {
    const std::wstring env = env_mat_path();  // tests: PSP_MATTE_FILE overrides every slot to one file
    if (!env.empty()) return env;
    return psp_data_dir() + L"\\profiles\\slot" + std::to_wstring(slot) + L".txt";
}

std::wstring profile_index_path() { return psp_data_dir() + L"\\profiles\\current.txt"; }

// Current profile file: slot g_profileSlot unless PSP_MATTE_FILE overrides it (tests).
std::wstring matte_profile_path() { return profile_slot_path(g_profileSlot); }

void load_profile_index() {
    if (!env_mat_path().empty()) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, profile_index_path().c_str(), L"rb") != 0 || !f) return;
    char buf[64] = {};
    const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    const int slot = atoi(buf);
    if (slot >= 1 && slot <= kProfileSlots) g_profileSlot = slot;
}

void save_profile_index() {
    if (!env_mat_path().empty()) return;
    const std::wstring path = profile_index_path();
    ensure_parent_dir(path);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) return;
    fprintf(f, "%d\n", g_profileSlot);
    fclose(f);
}

// ---- per-car profile mapping (car information comes from scripts/psp_car_watch.ps1) --------
//   %LOCALAPPDATA%\PSPDeskPortal\current_car.txt  (written by the watcher: car= / carName= / track=)
//   %LOCALAPPDATA%\PSPDeskPortal\profiles\car_map.txt  (key=slot, key = CarPath or CarScreenName)

bool load_matte_profile();

bool read_kv_file(const std::wstring& path, std::vector<std::pair<std::string, std::string>>* out) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    char buf[16384];
    const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    if (n >= 3 && (unsigned char)buf[0] == 0xEF && (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF) {
        memmove(buf, buf + 3, n - 2);
    }
    char* ctx = nullptr;
    for (char* line = strtok_s(buf, "\r\n", &ctx); line; line = strtok_s(nullptr, "\r\n", &ctx)) {
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        std::string k = line, v = eq + 1;
        while (!k.empty() && (k.front() == ' ' || k.front() == '\t')) k.erase(k.begin());
        while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
        while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
        while (!v.empty() && (v.back() == ' ' || v.back() == '\t' || v.back() == '\r')) v.pop_back();
        if (!k.empty()) out->push_back({k, v});
    }
    return true;
}

std::wstring current_car_path() { return psp_data_dir() + L"\\current_car.txt"; }
std::wstring car_map_path() { return psp_data_dir() + L"\\profiles\\car_map.txt"; }

bool read_current_car(std::string* car, std::string* carName) {
    car->clear();
    carName->clear();
    std::vector<std::pair<std::string, std::string>> kv;
    if (!read_kv_file(current_car_path(), &kv)) return false;
    for (auto& p : kv) {
        if (p.first == "car") *car = p.second;
        else if (p.first == "carName") *carName = p.second;
    }
    return !car->empty() || !carName->empty();
}

bool find_car_profile_slot(int* outSlot) {
    std::string car, carName;
    if (!read_current_car(&car, &carName)) return false;
    std::vector<std::pair<std::string, std::string>> kv;
    if (!read_kv_file(car_map_path(), &kv)) return false;
    for (auto& p : kv) {
        const int slot = atoi(p.second.c_str());
        if (slot < 1 || slot > kProfileSlots) continue;
        if ((!car.empty() && _stricmp(p.first.c_str(), car.c_str()) == 0) ||
            (!carName.empty() && _stricmp(p.first.c_str(), carName.c_str()) == 0)) {
            *outSlot = slot;
            return true;
        }
    }
    return false;
}

bool write_car_map(const std::string& key, int slot) {
    if (key.empty()) return false;
    std::vector<std::pair<std::string, std::string>> kv;
    read_kv_file(car_map_path(), &kv);
    const std::wstring path = car_map_path();
    ensure_parent_dir(path);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) return false;
    bool replaced = false;
    for (auto& p : kv) {
        if (_stricmp(p.first.c_str(), key.c_str()) == 0) {
            fprintf(f, "%s=%d\n", p.first.c_str(), slot);
            replaced = true;
        } else {
            fprintf(f, "%s=%s\n", p.first.c_str(), p.second.c_str());
        }
    }
    if (!replaced) fprintf(f, "%s=%d\n", key.c_str(), slot);
    fclose(f);
    return true;
}

// The car must NOT be taken from current_car.txt at instance creation: that file still holds the
// PREVIOUS session's car until iRacing's shared memory has the new session info (20-60 s after
// the sim process starts). Instead remember the wall-clock time of instance creation and only
// trust current_car.txt once the watcher has refreshed it AFTER that time.
uint64_t g_instanceEpoch = 0;   // unix seconds at xrCreateInstance
bool g_carDecided = false;      // true once a fresh car record has been seen for this instance
uint32_t g_carPollTick = 0;     // xrEndFrame counter used to throttle the file polling

void ensure_parent_dir(const std::wstring& file) {
    const size_t pos = file.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return;
    std::wstring dir = file.substr(0, pos);
    for (size_t i = 0; i < dir.size(); ++i) {
        if ((dir[i] == L'\\' || dir[i] == L'/') && i > 2) {
            CreateDirectoryW(dir.substr(0, i).c_str(), nullptr);
        }
    }
    CreateDirectoryW(dir.c_str(), nullptr);
    // Also create the PSPDeskPortal dir itself when it is the leaf.
    CreateDirectoryW(dir.c_str(), nullptr);
}

void clamp_matte(Matte& m) {
    m.width = std::clamp(m.width, 0.02f, 20.0f);
    m.height = std::clamp(m.height, 0.02f, 20.0f);
    m.radius = std::max(0.0f, m.radius);
    m.feather = std::clamp(m.feather, 0.0f, 0.5f);
    m.strength = std::clamp(m.strength, 0.0f, 1.0f);
    if (m.shape < 0 || m.shape > 2) m.shape = 0;
    m.polyCount = std::clamp(m.polyCount, 0, kMaxPolyPts);
    for (int i = 0; i < m.polyCount; ++i) {
        m.poly[i][0] = std::clamp(m.poly[i][0], -8.0f, 8.0f);
        m.poly[i][1] = std::clamp(m.poly[i][1], -8.0f, 8.0f);
    }
    if (m.pos[2] > -0.05f) m.pos[2] = -0.5f;
}

bool parse_matte_key(Matte& m, const char* key, const char* val, bool* any) {
    if (!strcmp(key, "enabled")) { m.enabled = atoi(val) != 0; *any = true; }
    else if (!strcmp(key, "pos")) { float a, b, c; if (sscanf_s(val, "%f,%f,%f", &a, &b, &c) == 3) { m.pos[0] = a; m.pos[1] = b; m.pos[2] = c; *any = true; } }
    else if (!strcmp(key, "quat")) { float a, b, c, d; if (sscanf_s(val, "%f,%f,%f,%f", &a, &b, &c, &d) == 4) { m.quat = q_norm(Quat{a, b, c, d}); *any = true; } }
    else if (!strcmp(key, "width")) { m.width = (float)atof(val); *any = true; }
    else if (!strcmp(key, "height")) { m.height = (float)atof(val); *any = true; }
    else if (!strcmp(key, "radius")) { m.radius = (float)atof(val); *any = true; }
    else if (!strcmp(key, "feather")) { m.feather = (float)atof(val); *any = true; }
    else if (!strcmp(key, "strength")) { m.strength = (float)atof(val); *any = true; }
    else if (!strcmp(key, "shape")) { m.shape = atoi(val); *any = true; }
    else if (!strcmp(key, "followHead")) { m.followHead = atoi(val) != 0; *any = true; }
    else if (!strcmp(key, "trace")) { m.trace = atoi(val) != 0; *any = true; }
    else if (!strcmp(key, "polyCount")) { m.polyCount = std::clamp(atoi(val), 0, kMaxPolyPts); *any = true; }
    else if (!strcmp(key, "poly")) {
        m.polyCount = 0;
        const char* pcur = val;
        while (m.polyCount < kMaxPolyPts) {
            char* endp = nullptr;
            const float a = (float)strtod(pcur, &endp);
            if (endp == pcur || *endp != ',') break;
            pcur = endp + 1;
            const float b = (float)strtod(pcur, &endp);
            if (endp == pcur) break;
            m.poly[m.polyCount][0] = a;
            m.poly[m.polyCount][1] = b;
            m.polyCount++;
            pcur = endp;
            if (*pcur == ',') ++pcur;
            else break;
        }
        *any = true;
    }
    else return false;
    return true;
}

// Profile format (v2):
//   version=2
//   count=N
//   active=K
//   matte0.enabled=.. / matte0.pos=x,y,z / matte0.quat=x,y,z,w / matte0.width=.. / matte0.height=..
//   matte0.radius=.. / matte0.feather=.. / matte0.strength=.. / matte0.shape=0|1
//   (matte1.* ...)
//   toolbar.pos=x,y,z  (optional; anchor-frame toolbar position)
// Old v1 files (plain keys without the "matteN." prefix) are still accepted and map to matte 0.
bool load_matte_file(const std::wstring& path) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    char buf[16384];
    const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';

    Matte tmp[kMaxMattes];
    int count = 0, active = 0;
    bool any = false;
    char* ctx = nullptr;
    for (char* line = strtok_s(buf, "\r\n", &ctx); line; line = strtok_s(nullptr, "\r\n", &ctx)) {
        char key[96] = {};
        char val[640] = {};
        if (sscanf_s(line, " %95[^=]=%639[^\n]", key, (unsigned)sizeof(key), val, (unsigned)sizeof(val)) != 2) continue;
        if (!strcmp(key, "version")) continue;
        if (!strcmp(key, "count")) { count = atoi(val); continue; }
        if (!strcmp(key, "active")) { active = atoi(val); continue; }
        if (!strcmp(key, "toolbar.pos")) {
            float a, b, c;
            if (sscanf_s(val, "%f,%f,%f", &a, &b, &c) == 3) {
                g_toolbarPos[0] = std::clamp(a, -1.6f, 1.6f);
                g_toolbarPos[1] = std::clamp(b, -1.0f, 1.0f);
                g_toolbarPos[2] = std::clamp(c, -3.0f, -0.5f);
            }
            continue;
        }
        if (strncmp(key, "matte", 5) == 0) {
            const char* dot = strchr(key + 5, '.');
            if (!dot) continue;
            const int idx = atoi(key + 5);
            if (idx < 0 || idx >= kMaxMattes) continue;
            bool a = false;
            if (parse_matte_key(tmp[idx], dot + 1, val, &a)) {
                any = true;
                if (a && idx + 1 > count) count = idx + 1;
            }
            continue;
        }
        // v1 fallback
        bool a = false;
        if (parse_matte_key(tmp[0], key, val, &a)) {
            any = true;
            if (a && count < 1) count = 1;
        }
    }
    if (!any || count <= 0) return false;
    count = std::clamp(count, 1, kMaxMattes);
    for (int i = 0; i < count; ++i) clamp_matte(tmp[i]);
    active = std::clamp(active, 0, count - 1);
    for (int i = 0; i < count; ++i) g_mattes[i] = tmp[i];
    g_matteCount = count;
    g_activeMatte = active;
    g_matteStateReady = true;
    g_matteDirty = false;
    psp::log_printf("[layer] matte profile loaded: %ls (count=%d active=%d)", path.c_str(), g_matteCount, g_activeMatte);
    for (int i = 0; i < g_matteCount; ++i) {
        const Matte& m = g_mattes[i];
        psp::log_printf("[layer]   matte[%d]: enabled=%d pos=(%.3f,%.3f,%.3f) size=%.3fx%.3f radius=%.3f feather=%.3f strength=%.2f shape=%d", i,
                        (int)m.enabled, m.pos[0], m.pos[1], m.pos[2], m.width, m.height, m.radius, m.feather, m.strength, m.shape);
    }
    return true;
}

bool load_matte_profile() {
    if (load_matte_file(matte_profile_path())) return true;
    // Legacy single-file fallback (pre-profiles PSPDeskPortal\matte.txt) for slot 1.
    if (g_profileSlot == 1 && env_mat_path().empty()) {
        const std::wstring legacy = psp_data_dir() + L"\\matte.txt";
        if (load_matte_file(legacy)) {
            psp::log_printf("[layer] legacy profile %ls loaded into slot 1 (will be saved to the slot file on next save)",
                            legacy.c_str());
            return true;
        }
    }
    return false;
}

void save_matte_profile() {
    if (g_matteCount <= 0) return;
    const std::wstring path = matte_profile_path();
    ensure_parent_dir(path);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) {
        psp::log_printf("[layer] matte profile save FAILED: %ls", path.c_str());
        return;
    }
    fprintf(f, "version=2\ncount=%d\nactive=%d\n", g_matteCount, g_activeMatte);
    fprintf(f, "toolbar.pos=%.4f,%.4f,%.4f\n", g_toolbarPos[0], g_toolbarPos[1], g_toolbarPos[2]);
    for (int i = 0; i < g_matteCount; ++i) {
        const Matte& m = g_mattes[i];
        fprintf(f, "matte%d.enabled=%d\n", i, (int)m.enabled);
        fprintf(f, "matte%d.pos=%.5f,%.5f,%.5f\n", i, m.pos[0], m.pos[1], m.pos[2]);
        fprintf(f, "matte%d.quat=%.6f,%.6f,%.6f,%.6f\n", i, m.quat.x, m.quat.y, m.quat.z, m.quat.w);
        fprintf(f, "matte%d.width=%.5f\nmatte%d.height=%.5f\n", i, m.width, i, m.height);
        fprintf(f, "matte%d.radius=%.5f\nmatte%d.feather=%.5f\nmatte%d.strength=%.4f\nmatte%d.shape=%d\nmatte%d.followHead=%d\nmatte%d.trace=%d\n",
                i, m.radius, i, m.feather, i, m.strength, i, m.shape, i, (int)m.followHead, i, (int)m.trace);
        if (m.polyCount > 0) {
            fprintf(f, "matte%d.polyCount=%d\nmatte%d.poly=", i, m.polyCount, i);
            for (int k = 0; k < m.polyCount; ++k) fprintf(f, "%s%.4f,%.4f", k ? "," : "", m.poly[k][0], m.poly[k][1]);
            fprintf(f, "\n");
        }
    }
    fclose(f);
    g_matteDirty = false;
    psp::log_printf("[layer] matte profile saved: %ls (count=%d active=%d)", path.c_str(), g_matteCount, g_activeMatte);
}

Matte default_matte_from_views(const XrCompositionLayerProjectionView* views) {
    // Average tangents of both eyes (symmetric anchor frustum; PicoStreamingXR per-eye fovs are
    // asymmetric mirror images).
    const float tl = 0.5f * (tanf(views[0].fov.angleLeft) + tanf(views[1].fov.angleLeft));
    const float tr = 0.5f * (tanf(views[0].fov.angleRight) + tanf(views[1].fov.angleRight));
    const float tu = 0.5f * (tanf(views[0].fov.angleUp) + tanf(views[1].fov.angleUp));
    const float td = 0.5f * (tanf(views[0].fov.angleDown) + tanf(views[1].fov.angleDown));
    const float spanX = std::max(1e-3f, tr - tl), spanY = std::max(1e-3f, tu - td);
    const float D = g_cfg.holeDist;
    const float cu = g_cfg.hole[0] + g_cfg.hole[2] * 0.5f;
    const float cv = g_cfg.hole[1] + g_cfg.hole[3] * 0.5f;
    Matte m;
    m.pos[0] = (tl + cu * spanX) * D;
    m.pos[1] = (tu - cv * spanY) * D;
    m.pos[2] = -D;
    m.width = g_cfg.hole[2] * spanX * D;
    m.height = g_cfg.hole[3] * spanY * D;
    m.radius = 0.04f;
    m.feather = 0.015f;
    m.strength = 0.0f;
    m.shape = 0;
    return m;
}

void init_default_matte_from_views(const XrCompositionLayerProjectionView* views) {
    g_matteCount = 1;
    g_activeMatte = 0;
    g_mattes[0] = default_matte_from_views(views);
    g_matteStateReady = true;
    g_matteDirty = true;
    const Matte& m = g_mattes[0];
    psp::log_printf("[layer] matte initialised from defaults: pos=(%.3f,%.3f,%.3f) size=%.3fx%.3f m", m.pos[0], m.pos[1], m.pos[2], m.width,
                    m.height);
}

void capture_anchor(const XrCompositionLayerProjectionView* views) {
    g_anchorPos[0] = 0.5f * (views[0].pose.position.x + views[1].pose.position.x);
    g_anchorPos[1] = 0.5f * (views[0].pose.position.y + views[1].pose.position.y);
    g_anchorPos[2] = 0.5f * (views[0].pose.position.z + views[1].pose.position.z);
    g_anchorQuat = quat_from_xr(views[0].pose.orientation);
    g_anchorValid = true;
    if (!g_matteStateReady) init_default_matte_from_views(views);
}

// Matte pose in anchor-frame coordinates: world-locked mattes use their own pose directly,
// head-locked mattes (followHead) are interpreted relative to the current head frame.
void matte_anchor_pose(const Matte& m, float outCenter[3], Quat* outQuat) {
    if (!m.followHead) {
        outCenter[0] = m.pos[0]; outCenter[1] = m.pos[1]; outCenter[2] = m.pos[2];
        *outQuat = m.quat;
        return;
    }
    float rot[3];
    q_rotate(g_headQuatA, m.pos, rot);
    outCenter[0] = g_headPosA[0] + rot[0];
    outCenter[1] = g_headPosA[1] + rot[1];
    outCenter[2] = g_headPosA[2] + rot[2];
    *outQuat = q_mul(g_headQuatA, m.quat);
}

void matte_world_pose(const Matte& m, float outPos[3], Quat* outQuat) {
    float ca[3];
    Quat qa;
    matte_anchor_pose(m, ca, &qa);
    const Quat qmw = q_mul(g_anchorQuat, qa);
    float rot[3];
    q_rotate(g_anchorQuat, ca, rot);
    outPos[0] = g_anchorPos[0] + rot[0];
    outPos[1] = g_anchorPos[1] + rot[1];
    outPos[2] = g_anchorPos[2] + rot[2];
    *outQuat = qmw;
}

// Refresh the head frame (anchor-frame coordinates) from the current projection views.
void update_head_frame_locked(const XrCompositionLayerProjectionView* views) {
    if (!g_anchorValid || !views) return;
    const float mp[3] = {0.5f * (views[0].pose.position.x + views[1].pose.position.x),
                         0.5f * (views[0].pose.position.y + views[1].pose.position.y),
                         0.5f * (views[0].pose.position.z + views[1].pose.position.z)};
    const Quat qm = quat_from_xr(views[0].pose.orientation);
    const float rel[3] = {mp[0] - g_anchorPos[0], mp[1] - g_anchorPos[1], mp[2] - g_anchorPos[2]};
    q_rotate(q_conj(g_anchorQuat), rel, g_headPosA);
    g_headQuatA = q_mul(q_conj(g_anchorQuat), qm);
}

// ---- next-chain entry points -------------------------------------------------------------

PFN_xrGetInstanceProcAddr g_nextGipa = nullptr;
PFN_xrCreateApiLayerInstance g_nextCreateInstance = nullptr;
XrInstance g_lastInstance = XR_NULL_HANDLE;  // needed for action setup (xrCreateActionSet, xrStringToPath, ...)

PFN_xrGetSystem g_nextGetSystem = nullptr;
PFN_xrGetSystemProperties g_nextGetSystemProperties = nullptr;
PFN_xrEnumerateEnvironmentBlendModes g_nextEnumerateEnvironmentBlendModes = nullptr;
PFN_xrEnumerateSwapchainFormats g_nextEnumerateSwapchainFormats = nullptr;
PFN_xrCreateSession g_nextCreateSession = nullptr;
PFN_xrDestroySession g_nextDestroySession = nullptr;
PFN_xrBeginSession g_nextBeginSession = nullptr;
PFN_xrEndSession g_nextEndSession = nullptr;
PFN_xrCreateSwapchain g_nextCreateSwapchain = nullptr;
PFN_xrDestroySwapchain g_nextDestroySwapchain = nullptr;
PFN_xrEnumerateSwapchainImages g_nextEnumerateSwapchainImages = nullptr;
PFN_xrAcquireSwapchainImage g_nextAcquireSwapchainImage = nullptr;
PFN_xrReleaseSwapchainImage g_nextReleaseSwapchainImage = nullptr;
PFN_xrEndFrame g_nextEndFrame = nullptr;

std::atomic<uint64_t> g_endFrameCount{0};
std::atomic<uint32_t> g_lastBlendMode{0xFFFFFFFFu};
std::atomic<uint32_t> g_lastLayerCount{0xFFFFFFFFu};
std::atomic<uint32_t> g_swapchainCount{0};

// ---- controller editing (own action set attached to the target session) ------------------

PFN_xrCreateActionSet g_pfnCreateActionSet = nullptr;
PFN_xrDestroyActionSet g_pfnDestroyActionSet = nullptr;
PFN_xrCreateAction g_pfnCreateAction = nullptr;
PFN_xrStringToPath g_pfnStringToPath = nullptr;
PFN_xrPathToString g_pfnPathToString = nullptr;
PFN_xrSuggestInteractionProfileBindings g_pfnSuggestBindings = nullptr;
PFN_xrAttachSessionActionSets g_pfnAttachActionSets = nullptr;
PFN_xrSyncActions g_pfnSyncActions = nullptr;
PFN_xrGetActionStateBoolean g_pfnGetBool = nullptr;
PFN_xrGetActionStateVector2f g_pfnGetVec2 = nullptr;
PFN_xrGetActionStatePose g_pfnGetPose = nullptr;
PFN_xrCreateActionSpace g_pfnCreateActionSpace = nullptr;
PFN_xrLocateSpace g_pfnLocateSpace = nullptr;
PFN_xrGetCurrentInteractionProfile g_pfnGetProfile = nullptr;

struct EditInput {
    bool ready = false;
    XrActionSet set = XR_NULL_HANDLE;
    XrAction aim = XR_NULL_HANDLE;
    XrAction select = XR_NULL_HANDLE;
    XrAction squeeze = XR_NULL_HANDLE;
    XrAction stick = XR_NULL_HANDLE;
    XrAction menu = XR_NULL_HANDLE;
    XrPath hand[2] = {XR_NULL_PATH, XR_NULL_PATH};
    XrSpace aimSpace[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
};
EditInput g_edit;
bool g_syncFailing = false;
bool g_profileLogged = false;
XrPath g_lastProfile[2] = {XR_NULL_PATH, XR_NULL_PATH};
bool g_lastPoseActive[2] = {false, false};
int g_lastSelect[2] = {-1, -1};
int g_lastSqueeze[2] = {-1, -1};
int g_lastMenu[2] = {-1, -1};
uint64_t g_lastDiagFrame = 0;

// per-frame edit state (matte-local coordinates, metres)
int g_grabHand = -1;        // -1 none, 0 left, 1 right
int g_grabMatte = -1;       // matte index being dragged
int g_dragReject = 0;       // consecutive rejected (implausibly large) drag frames

// ---- in-world toolbar (edit mode) ---------------------------------------------------------

constexpr int kTbW = 1000;                    // toolbar texture pixels
constexpr int kTbH = 530;                     // header 60 + 6 rows (70 px, 6 px gap) + margins
constexpr float kTbHalfW = 0.260f;            // metres (0.52 m x 0.276 m panel, ~25 x 13.7 deg at 1.15 m)
constexpr float kTbHalfH = kTbHalfW * (float)kTbH / (float)kTbW;
constexpr float kTbPxToM = (2.0f * kTbHalfW) / (float)kTbW;  // metres per toolbar texture pixel

enum TbButton {
    TB_NEW_RECT = 0, TB_NEW_ELLIPSE, TB_DRAW_RECT, TB_DRAW_POLY, TB_DELETE,
    TB_TOGGLE_EN, TB_PREV, TB_NEXT, TB_SHRINK, TB_GROW,
    TB_SHAPE, TB_STRENGTH_DOWN, TB_STRENGTH_UP, TB_FEATHER_DOWN, TB_FEATHER_UP,
    TB_RADIUS_UP, TB_ROT_LEFT, TB_ROT_RIGHT, TB_ROT_UP, TB_ROT_DOWN,
    TB_ROLL_CCW, TB_ROLL_CW, TB_TRACE, TB_FOLLOW, TB_RECENTER,
    TB_RESET_SAVED, TB_SAVE, TB_PROFILE_PREV, TB_PROFILE_NEXT, TB_BIND_CAR,
    TB_UNDO, TB_REDO,
    TB_CLOSE,
    TB_COUNT
};
struct TbButtonDef {
    int id;
    int x0, y0, x1, y1;  // texture pixel rect (y down)
    const wchar_t* label;
};
const TbButtonDef kTbButtons[TB_COUNT] = {
    // row 0 (y 68..138)
    {TB_NEW_RECT, 8, 68, 200, 138, L"新增矩形"},       {TB_NEW_ELLIPSE, 206, 68, 398, 138, L"新增椭圆"},
    {TB_DRAW_RECT, 404, 68, 596, 138, L"拖画矩形"},     {TB_DRAW_POLY, 602, 68, 794, 138, L"画多边形"},
    {TB_DELETE, 800, 68, 992, 138, L"删除当前"},
    // row 1 (y 144..214)
    {TB_TOGGLE_EN, 8, 144, 200, 214, L"隐藏/显示"},     {TB_PREV, 206, 144, 398, 214, L"上一个"},
    {TB_NEXT, 404, 144, 596, 214, L"下一个"},           {TB_SHRINK, 602, 144, 794, 214, L"缩小"},
    {TB_GROW, 800, 144, 992, 214, L"放大"},
    // row 2 (y 220..290)
    {TB_SHAPE, 8, 220, 200, 290, L"切换形状"},          {TB_STRENGTH_DOWN, 206, 220, 398, 290, L"强度 −"},
    {TB_STRENGTH_UP, 404, 220, 596, 290, L"强度 ＋"},   {TB_FEATHER_DOWN, 602, 220, 794, 290, L"羽化 −"},
    {TB_FEATHER_UP, 800, 220, 992, 290, L"羽化 ＋"},
    // row 3 (y 296..366)
    {TB_RADIUS_UP, 8, 296, 200, 366, L"圆角 ＋"},       {TB_ROT_LEFT, 206, 296, 398, 366, L"左转"},
    {TB_ROT_RIGHT, 404, 296, 596, 366, L"右转"},        {TB_ROT_UP, 602, 296, 794, 366, L"上仰"},
    {TB_ROT_DOWN, 800, 296, 992, 366, L"下俯"},
    // row 4 (y 372..442)
    {TB_ROLL_CCW, 8, 372, 200, 442, L"滚转↺"},          {TB_ROLL_CW, 206, 372, 398, 442, L"滚转↻"},
    {TB_TRACE, 404, 372, 596, 442, L"描图"},            {TB_FOLLOW, 602, 372, 794, 442, L"跟随头显"},
    {TB_RECENTER, 800, 372, 992, 442, L"回到前方"},
    // row 5 (y 448..518)
    {TB_RESET_SAVED, 8, 448, 200, 518, L"重置已保存"},  {TB_SAVE, 206, 448, 398, 518, L"保存"},
    {TB_PROFILE_PREV, 404, 448, 596, 518, L"Profile ◀"}, {TB_PROFILE_NEXT, 602, 448, 794, 518, L"Profile ▶"},
    {TB_BIND_CAR, 800, 448, 992, 518, L"绑定本车"},
    // header (y 8..54)
    {TB_UNDO, 700, 8, 795, 54, L"撤销"},                {TB_REDO, 800, 8, 895, 54, L"重做"},
    {TB_CLOSE, 900, 8, 992, 54, L"关闭"},
};

bool g_toolbarVisible = false;   // edit mode: toolbar shown and clickable
bool g_drawMode = false;         // armed: drag out a new rectangle on the anchor-front plane
int g_tbHover = -1;              // button under the pointing ray (any hand)
int g_tbLastState = -1;          // (debug)
uint64_t g_tbHash = 0;           // state hash of the currently uploaded toolbar texture
float g_toolbarPos[3] = {0.0f, -0.42f, -1.15f};  // anchor-frame centre (below the default matte; drag the title bar to move)
wchar_t g_tbToast[160] = L"";   // transient status message shown in the title bar (e.g. "bound car ...")
uint64_t g_tbToastUntil = 0;    // GetTickCount64 deadline

// draw-rect state
int g_drawHand = -1;             // hand holding the drag (-1 none)
int g_drawMatte = -1;            // matte being rubber-banded
float g_drawStart[2] = {0, 0};   // anchor-frame x,y of the first corner on the drawing plane

// polygon draw preview cursor (anchor-plane coords, metres) shown on the drawing plane
float g_polyCursor[2] = {0, 0};
bool g_polyCursorValid = false;
int g_lastSelHand = -1;  // hand that most recently pressed select (cursor fallback before the first polygon point)

// polygon draw state (armed from the toolbar): trigger clicks add points on the drawing plane
bool g_polyMode = false;
int g_polyMatte = -1;            // matte being edited (-1 = no point placed yet)
int g_polyHand = -1;             // hand that is placing points
int g_polyCount = 0;             // points placed so far (anchor-frame x,y stored in g_polyPts)
float g_polyPts[kMaxPolyPts][2] = {{0, 0}};

int g_tbHoverHand = -1;
float g_tbCursorLocal[2] = {0.0f, 0.0f};  // toolbar-local ray hit point (metres) for the visible pointer dot
int g_tbCursorState = 0;                  // 0 none, 1 hovering the panel
int g_tbDragHand = -1;                    // hand dragging the toolbar by its title bar (-1 none)
float g_tbDragLocal[2] = {0.0f, 0.0f};    // grabbed toolbar-local point (metres)
int g_hoverMatte = -1;      // matte index under the hovering ray (for the cursor / UI highlight)
float g_grabLocal[2] = {0, 0};
bool g_prevSelect[2] = {false, false};
bool g_prevMenu = false;
float g_hoverLocal[2] = {0, 0};
int g_cursorState = 0;      // 0 none, 1 hover, 2 grab

// ---- D3D11 alpha-mask resources (lazy) ---------------------------------------------------

std::mutex g_mutex;  // guards swapchain map + matte/anchor edits + D3D pipeline

struct alignas(16) MaskParams {
    float fov[4];               // eye tangents: left, right, up, down
    float cursor[4];            // x,y matte-local cursor (m), z state (0 none / 1 hover / 2 grab), w hovered matte index (-1 none)
    float info[4];              // x matte count, y pass id (0 alpha mask, 1 RGB UI overlay)
    float pad[4];
    float row0[kMaxMattes][4];      // rotation rows: eye-local direction -> matte-local direction (per matte)
    float row1[kMaxMattes][4];
    float row2[kMaxMattes][4];
    float eyeOrigin[kMaxMattes][4]; // eye position in matte-local coordinates (per matte)
    float shape[kMaxMattes][4];     // halfW, halfH, radius, feather (m)
    float misc[kMaxMattes][4];      // x strength, y shape mode (0 rect / 1 ellipse), z enabled, w unused
    float tbRow0[4];                // toolbar (in-world edit panel) transform: rotation rows eye -> toolbar-local
    float tbRow1[4];
    float tbRow2[4];
    float tbEyeOrigin[4];           // eye position in toolbar-local coordinates
    float tbInfo[4];                // x halfW, y halfH (m), z visible, w unused
    float tbCursor[4];              // x,y toolbar-local cursor (m), z state (0 none / 1 hovering panel), w unused
    float poly[kMaxMattes * kPolyVecPerMatte][4];  // polygon mattes: 2 normalised points per float4
    float drawRow0[4];              // polygon draw preview: drawing-plane transform (anchor plane z = -holeDist)
    float drawRow1[4];
    float drawRow2[4];
    float drawEyeOrigin[4];         // eye position in drawing-plane coordinates
    float drawInfo[4];              // x visible, y placed point count, z cursor valid
    float drawPts[kMaxPolyPts][4];  // placed points, anchor-plane coords (metres)
    float drawCursor[4];            // cursor on the plane, anchor-plane coords (metres)
    float key[4];                   // chroma backend: xyz key colour (encoded for the target), w unused (pass ids carry the mode)
};

struct MaskRect {
    int32_t x = 0, y = 0, w = 0, h = 0;  // view rect inside the swapchain image
    uint32_t slice = 0;
    float centerUV[2] = {0.5f, 0.5f};     // matte centre projected into this view's UV (for readback)
    MaskParams mp{};                       // per-eye mask parameters from the last xrEndFrame
};

struct SwapchainState {
    uint32_t width = 0, height = 0, arraySize = 0;
    int64_t format = 0;
    XrSwapchainUsageFlags usage = 0;
    bool usable = false;  // colour + alpha-capable format
    std::vector<ID3D11Texture2D*> textures;            // owned by runtime; valid until swapchain destroy
    std::vector<ComPtr<ID3D11RenderTargetView>> rtvs;  // [image * arraySize + slice], lazy
    uint32_t frameImageIndex = 0;
    bool frameImageValid = false;
    // View rects (+ per-eye mask params) seen in the most recent xrEndFrame for this swapchain.
    // Applied at the *next* xrReleaseSwapchainImage: the runtime snapshots/bridges the app image
    // around release time, so writing alpha in xrEndFrame (after release) is too late.
    std::vector<MaskRect> lastRects;
};

std::unordered_map<uint64_t, SwapchainState> g_swapchains;

ComPtr<ID3D11Device> g_device;
ComPtr<ID3D11DeviceContext> g_ctx;
ComPtr<ID3D11VertexShader> g_vs;
ComPtr<ID3D11PixelShader> g_ps;
ComPtr<ID3D11Buffer> g_cb;
ComPtr<ID3D11BlendState> g_blendAlphaOnly;
ComPtr<ID3D11BlendState> g_blendUi;
ComPtr<ID3D11BlendState> g_blendChroma;  // chroma backend: src*alpha + dst*(1-alpha) on RGB, dst alpha kept
ComPtr<ID3D11RasterizerState> g_rasterizer;
ComPtr<ID3D11DepthStencilState> g_depthDisabled;
bool g_pipelineTried = false;
bool g_pipelineOk = false;

// Debug-only 1x1 readback (first frames of a session): proves whether our alpha write actually
// landed in the app swapchain texture. Costs a GPU sync on those first frames only.
ComPtr<ID3D11Texture2D> g_staging;
int64_t g_stagingFormat = -1;
std::atomic<int> g_releaseReadbacks{0};

// toolbar UI texture (rendered with GDI, sampled by the UI pass)
ComPtr<ID3D11Texture2D> g_tbTex;
ComPtr<ID3D11ShaderResourceView> g_tbSrv;
ComPtr<ID3D11SamplerState> g_tbSamp;

const char* kMaskShaderSource = R"HLSL(
#define PSP_MAX_MATTES 8
cbuffer Params : register(b0)
{
    float4 g_fov;                 // x tl, y tr, z tu, w td (eye tangents)
    float4 g_cursor;              // x,y matte-local cursor (m), z state (0 none / 1 hover / 2 grab), w hovered matte index
    float4 g_info;                // x matte count, y pass id (0 alpha mask, 1 RGB UI overlay)
    float4 g_pad;
    float4 g_row0[PSP_MAX_MATTES];      // rotation rows: eye-local direction -> matte-local direction
    float4 g_row1[PSP_MAX_MATTES];
    float4 g_row2[PSP_MAX_MATTES];
    float4 g_eyeOrigin[PSP_MAX_MATTES]; // eye position in matte-local coordinates
    float4 g_shape[PSP_MAX_MATTES];     // x halfW, y halfH, z radius, w feather (metres)
    float4 g_misc[PSP_MAX_MATTES];      // x strength, y shape mode (0 rect / 1 ellipse), z enabled
    float4 g_tbRow0;                    // toolbar transform: rotation rows eye -> toolbar-local
    float4 g_tbRow1;
    float4 g_tbRow2;
    float4 g_tbEyeOrigin;               // eye position in toolbar-local coordinates
    float4 g_tbInfo;                    // x halfW, y halfH (m), z visible
    float4 g_tbCursor;                  // x,y toolbar-local cursor (m), z state (0 none / 1 hovering panel)
    float4 g_poly[PSP_MAX_MATTES * 12]; // polygon mattes: 2 normalised points per float4 (12 float4 per matte)
    float4 g_drawRow0;                  // polygon draw preview: drawing-plane transform
    float4 g_drawRow1;
    float4 g_drawRow2;
    float4 g_drawEyeOrigin;
    float4 g_drawInfo;                  // x visible, y placed point count, z cursor valid
    float4 g_drawPts[24];               // placed points, anchor-plane coords (metres)
    float4 g_drawCursor;                // cursor on the plane (metres)
    float4 g_key;                       // chroma backend: xyz key colour (encoded for the target render target)
};
Texture2D g_uiTex : register(t0);
SamplerState g_uiSamp : register(s0);
struct PSIn { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
PSIn VSMain(uint vid : SV_VertexID)
{
    PSIn o;
    float2 uv = float2((vid << 1) & 2, vid & 2);
    o.uv = uv;
    o.pos = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
    return o;
}
float sdRoundBox(float2 p, float2 b, float r)
{
    float2 q = abs(p) - b + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}
float2 PolyPt(int base, int i)
{
    float4 a = g_poly[base + (i >> 1)];
    return (i & 1) ? a.zw : a.xy;
}
float sdPoly(float2 p, int base, int n)
{
    float d = dot(p - PolyPt(base, 0), p - PolyPt(base, 0));
    float s = 1.0;
    int j = n - 1;
    for (int i = 0; i < n; ++i)
    {
        float2 vi = PolyPt(base, i);
        float2 vj = PolyPt(base, j);
        float2 e = vj - vi;
        float2 w = p - vi;
        float2 b = w - e * clamp(dot(w, e) / max(dot(e, e), 1e-12), 0.0, 1.0);
        d = min(d, dot(b, b));
        bool c1 = p.y >= vi.y;
        bool c2 = p.y < vj.y;
        bool c3 = e.x * w.y > e.y * w.x;
        if ((c1 && c2 && c3) || (!c1 && !c2 && !c3)) s = -s;
        j = i;
    }
    return s * sqrt(d);
}
float4 PSMain(PSIn i) : SV_Target
{
    int passId = (int)(g_info.y + 0.5);
    int count = min((int)(g_info.x + 0.5), PSP_MAX_MATTES);
    int curIdx = (int)floor(g_cursor.w + 0.5);
    int activeIdx = (int)floor(g_info.z + 0.5);
    float2 uv = i.uv;
    float tx = g_fov.x + uv.x * (g_fov.y - g_fov.x);
    float ty = g_fov.z - uv.y * (g_fov.z - g_fov.w);
    float3 d_eye = normalize(float3(tx, ty, -1.0));

    float alpha = 1.0;
    float3 uiCol = float3(0.95, 0.95, 0.95);
    float uiCover = 0.0;

    for (int k = 0; k < count; ++k)
    {
        if (g_misc[k].z < 0.5) continue;   // matte disabled
        float3 d_m = float3(dot(g_row0[k].xyz, d_eye), dot(g_row1[k].xyz, d_eye), dot(g_row2[k].xyz, d_eye));
        if (d_m.z >= -1e-5) continue;
        float t = -g_eyeOrigin[k].z / d_m.z;
        if (t <= 0.0) continue;
        float2 p = g_eyeOrigin[k].xy + t * d_m.xy;
        float2 hx = max(g_shape[k].xy, float2(1e-4, 1e-4));
        float sd;
        if (g_misc[k].y < 0.5)
        {
            float r = clamp(g_shape[k].z, 0.0, min(hx.x, hx.y));
            sd = sdRoundBox(p, hx, r);
        }
        else if (g_misc[k].y < 1.5)
        {
            float2 q = p / hx;
            float kk = length(q);
            sd = (kk - 1.0) * min(hx.x, hx.y) / max(kk, 1e-4);
        }
        else
        {
            int np = min((int)(g_misc[k].w + 0.5), 24);
            sd = (np >= 3) ? sdPoly(p / hx, k * 12, np) * min(hx.x, hx.y) : 1.0;
        }
        if (passId == 0 || passId == 2)
        {
            float f = max(g_shape[k].w, 1e-5);
            float inside = 1.0 - smoothstep(-f, f, sd);       // 1 inside the matte
            alpha = min(alpha, lerp(1.0, g_misc[k].x, inside));  // union of holes: lowest alpha wins
        }
        else
        {
            float cover = 1.0 - smoothstep(0.0015, 0.0035, abs(sd + 0.004));   // ~6 mm outline, 4 mm inside the edge
            float3 col = float3(0.95, 0.95, 0.95);                              // idle: white
            if (k == activeIdx) col = float3(0.25, 0.95, 0.45);                 // active (hotkey target): green
            if (k == curIdx) col = (g_cursor.z > 1.5) ? float3(1.0, 0.82, 0.2) : float3(0.2, 0.85, 1.0);  // grabbed: amber, hover: cyan
            if (k == curIdx && g_cursor.z > 0.5)
            {
                float dc = length(p - g_cursor.xy);
                float cur = 1.0 - smoothstep(0.006, 0.010, dc);
                col = lerp(col, float3(0.15, 0.9, 1.0), cur);
                cover = max(cover, cur);
            }
            if (cover > uiCover) { uiCover = cover; uiCol = col; }
        }
    }
    if (passId == 0) return float4(0.0, 0.0, 0.0, alpha);
    if (passId == 2) return float4(g_key.rgb, 1.0 - alpha);   // chroma backend: colour = key, alpha = key amount
    if (passId == 1 && g_tbInfo.z > 0.5)
    {
        float3 d_t = float3(dot(g_tbRow0.xyz, d_eye), dot(g_tbRow1.xyz, d_eye), dot(g_tbRow2.xyz, d_eye));
        if (d_t.z < -1e-5)
        {
            float tt = -g_tbEyeOrigin.z / d_t.z;
            if (tt > 0.0)
            {
                float2 p = g_tbEyeOrigin.xy + tt * d_t.xy;
                float2 hs = max(g_tbInfo.xy, float2(1e-4, 1e-4));
                if (abs(p.x) <= hs.x && abs(p.y) <= hs.y)
                {
                    float2 uv = float2((p.x + hs.x) / (2.0 * hs.x), (hs.y - p.y) / (2.0 * hs.y));
                    float4 c = g_uiTex.Sample(g_uiSamp, uv);
                    uiCol = c.rgb;
                    uiCover = 1.0;
                    if (g_tbCursor.z > 0.5)
                    {
                        float dc = length(p - g_tbCursor.xy);            // cyan pointer dot on the panel (~16 mm dia)
                        float cur = 1.0 - smoothstep(0.008, 0.013, dc);
                        uiCol = lerp(uiCol, float3(0.15, 0.9, 1.0), cur);
                    }
                }
            }
        }
    }
    if (passId == 1 && g_drawInfo.x > 0.5)
    {
        float3 d_dr = float3(dot(g_drawRow0.xyz, d_eye), dot(g_drawRow1.xyz, d_eye), dot(g_drawRow2.xyz, d_eye));
        if (d_dr.z < -1e-5)
        {
            float td = -g_drawEyeOrigin.z / d_dr.z;
            if (td > 0.0)
            {
                float2 p = g_drawEyeOrigin.xy + td * d_dr.xy;      // anchor-plane metres (same space as g_drawPts)
                int n = min((int)(g_drawInfo.y + 0.5), 24);
                bool curValid = g_drawInfo.z > 0.5;
                float2 cur = g_drawCursor.xy;
                // wire: segments between the placed points plus a rubber band to the cursor
                float wire = 0.0;
                for (int i = 1; i < n; ++i)
                {
                    float2 pa = p - g_drawPts[i - 1].xy;
                    float2 ba = g_drawPts[i].xy - g_drawPts[i - 1].xy;
                    float hh = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-12), 0.0, 1.0);
                    wire = max(wire, 1.0 - smoothstep(0.0025, 0.0045, length(pa - ba * hh)));
                }
                if (curValid && n >= 1)
                {
                    float2 pa = p - g_drawPts[n - 1].xy;
                    float2 ba = cur - g_drawPts[n - 1].xy;
                    float hh = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-12), 0.0, 1.0);
                    wire = max(wire, 1.0 - smoothstep(0.0025, 0.0045, length(pa - ba * hh)));
                }
                if (wire > 0.0) { uiCol = lerp(uiCol, float3(1.0, 1.0, 1.0), wire); uiCover = max(uiCover, wire); }
                // placed point markers (first point green, turns cyan when the cursor is near it = closing hint)
                for (int j = 0; j < n; ++j)
                {
                    float dm = length(p - g_drawPts[j].xy);
                    float3 mc = (j == 0) ? float3(0.3, 1.0, 0.4) : float3(1.0, 0.82, 0.2);
                    if (j == 0 && n >= 3 && curValid && length(cur - g_drawPts[0].xy) < 0.06) mc = float3(0.15, 0.9, 1.0);
                    float cov = 1.0 - smoothstep(0.008, 0.013, dm);
                    if (cov > 0.0) { uiCol = lerp(uiCol, mc, cov); uiCover = max(uiCover, cov); }
                }
                if (curValid)
                {
                    float cov = 1.0 - smoothstep(0.009, 0.014, length(p - cur));
                    if (cov > 0.0) { uiCol = lerp(uiCol, float3(0.15, 0.9, 1.0), cov); uiCover = max(uiCover, cov); }
                }
            }
        }
    }
    if (uiCover <= 0.0) return float4(0.0, 0.0, 0.0, 0.0);
    return float4(uiCol, uiCover);
}
)HLSL";

bool is_alpha_capable_color_format(int64_t f) {
    switch (f) {
        case 2:   // R32G32B32A32_FLOAT
        case 10:  // R16G16B16A16_FLOAT
        case 11:  // R16G16B16A16_UNORM
        case 28:  // R8G8B8A8_UNORM
        case 29:  // R8G8B8A8_UNORM_SRGB
        case 87:  // B8G8R8A8_UNORM
        case 88:  // B8G8R8X8_UNORM (no alpha channel; usable for the chroma backend)
        case 91:  // B8G8R8A8_UNORM_SRGB
        case 93:  // B8G8R8X8_UNORM_SRGB
            return true;
        default:
            return false;
    }
}

bool is_srgb_format(int64_t f) { return f == 29 || f == 91 || f == 93; }
bool format_is_bgra(int64_t f) { return f == 87 || f == 88 || f == 91 || f == 93; }

float srgb_to_linear(float c) {
    if (c <= 0.0f) return 0.0f;
    if (c >= 1.0f) return 1.0f;
    return (c <= 0.04045f) ? (c / 12.92f) : powf((c + 0.055f) / 1.055f, 2.4f);
}

bool ensure_pipeline_locked() {
    if (g_pipelineTried) return g_pipelineOk;
    g_pipelineTried = true;
    g_pipelineOk = false;
    if (!g_device || !g_ctx) {
        psp::log_printf("[layer] alpha: no D3D11 device captured; alpha pass disabled");
        return false;
    }

    ComPtr<ID3DBlob> blob, err;
    HRESULT hr = D3DCompile(kMaskShaderSource, strlen(kMaskShaderSource), "psp_mask.hlsl", nullptr, nullptr, "VSMain", "vs_5_0",
                            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err);
    if (FAILED(hr)) {
        psp::log_printf("[layer] alpha: VS compile failed: %s", err ? (const char*)err->GetBufferPointer() : "?");
        return false;
    }
    hr = g_device->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &g_vs);
    if (FAILED(hr)) { psp::log_printf("[layer] alpha: CreateVertexShader failed 0x%08lx", (unsigned long)hr); return false; }

    blob.Reset(); err.Reset();
    hr = D3DCompile(kMaskShaderSource, strlen(kMaskShaderSource), "psp_mask.hlsl", nullptr, nullptr, "PSMain", "ps_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err);
    if (FAILED(hr)) {
        psp::log_printf("[layer] alpha: PS compile failed: %s", err ? (const char*)err->GetBufferPointer() : "?");
        return false;
    }
    hr = g_device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &g_ps);
    if (FAILED(hr)) { psp::log_printf("[layer] alpha: CreatePixelShader failed 0x%08lx", (unsigned long)hr); return false; }

    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(MaskParams);
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    hr = g_device->CreateBuffer(&bd, nullptr, &g_cb);
    if (FAILED(hr)) { psp::log_printf("[layer] alpha: CreateBuffer failed 0x%08lx", (unsigned long)hr); return false; }

    D3D11_BLEND_DESC blend{};
    blend.RenderTarget[0].BlendEnable = FALSE;
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALPHA;  // alpha only, RGB untouched
    hr = g_device->CreateBlendState(&blend, &g_blendAlphaOnly);
    if (FAILED(hr)) { psp::log_printf("[layer] alpha: CreateBlendState failed 0x%08lx", (unsigned long)hr); return false; }

    // UI overlay pass: alpha-blend RGB only, keep destination alpha untouched.
    D3D11_BLEND_DESC bui{};
    bui.RenderTarget[0].BlendEnable = TRUE;
    bui.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bui.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bui.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bui.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
    bui.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    bui.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bui.RenderTarget[0].RenderTargetWriteMask =
        D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
    hr = g_device->CreateBlendState(&bui, &g_blendUi);
    if (FAILED(hr)) { psp::log_printf("[layer] alpha: CreateBlendState(ui) failed 0x%08lx", (unsigned long)hr); return false; }

    // Chroma mask pass (Virtual Desktop backend): dst.rgb = key*keyAmt + dst.rgb*(1-keyAmt); alpha untouched.
    D3D11_BLEND_DESC bch{};
    bch.RenderTarget[0].BlendEnable = TRUE;
    bch.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bch.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bch.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bch.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
    bch.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    bch.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bch.RenderTarget[0].RenderTargetWriteMask =
        D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
    hr = g_device->CreateBlendState(&bch, &g_blendChroma);
    if (FAILED(hr)) { psp::log_printf("[layer] alpha: CreateBlendState(chroma) failed 0x%08lx", (unsigned long)hr); return false; }

    // The host app leaves its own pipeline state bound (rasterizer with scissor/cull/wireframe,
    // depth-stencil, GS/HS/DS shaders, stream output...). Bind complete known states so the
    // fullscreen mask triangle never depends on what the app left behind.
    D3D11_RASTERIZER_DESC rs{};
    rs.FillMode = D3D11_FILL_SOLID;
    rs.CullMode = D3D11_CULL_NONE;
    rs.FrontCounterClockwise = FALSE;
    rs.DepthClipEnable = FALSE;
    rs.ScissorEnable = FALSE;
    rs.MultisampleEnable = FALSE;
    rs.AntialiasedLineEnable = FALSE;
    hr = g_device->CreateRasterizerState(&rs, &g_rasterizer);
    if (FAILED(hr)) { psp::log_printf("[layer] alpha: CreateRasterizerState failed 0x%08lx", (unsigned long)hr); return false; }

    D3D11_DEPTH_STENCIL_DESC ds{};
    ds.DepthEnable = FALSE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    ds.DepthFunc = D3D11_COMPARISON_ALWAYS;
    ds.StencilEnable = FALSE;
    hr = g_device->CreateDepthStencilState(&ds, &g_depthDisabled);
    if (FAILED(hr)) { psp::log_printf("[layer] alpha: CreateDepthStencilState failed 0x%08lx", (unsigned long)hr); return false; }

    g_pipelineOk = true;
    psp::log_printf("[layer] alpha: D3D11 matte pipeline ready");
    return true;
}

ID3D11RenderTargetView* get_rtv_locked(SwapchainState& st, uint32_t imageIndex, uint32_t slice) {
    if (!st.usable || imageIndex >= st.textures.size() || slice >= st.arraySize) return nullptr;
    const size_t slot = (size_t)imageIndex * st.arraySize + slice;
    if (slot >= st.rtvs.size()) st.rtvs.resize((size_t)st.textures.size() * st.arraySize);
    if (st.rtvs[slot]) return st.rtvs[slot].Get();

    D3D11_RENDER_TARGET_VIEW_DESC d{};
    d.Format = static_cast<DXGI_FORMAT>(st.format);
    if (st.arraySize > 1) {
        d.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
        d.Texture2DArray.MipSlice = 0;
        d.Texture2DArray.FirstArraySlice = slice;
        d.Texture2DArray.ArraySize = 1;
    } else {
        d.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        d.Texture2D.MipSlice = 0;
    }
    ComPtr<ID3D11RenderTargetView> rtv;
    const HRESULT hr = g_device->CreateRenderTargetView(st.textures[imageIndex], &d, &rtv);
    if (FAILED(hr)) {
        psp::log_printf("[layer] alpha: CreateRenderTargetView failed 0x%08lx (img %u slice %u fmt %lld)", (unsigned long)hr, imageIndex,
                        slice, (long long)st.format);
        return nullptr;
    }
    st.rtvs[slot] = rtv;
    return st.rtvs[slot].Get();
}

void draw_pass_locked(ID3D11RenderTargetView* rtv, const MaskRect& rc, int passId, ID3D11BlendState* blend) {
    MaskParams mp = rc.mp;
    mp.info[1] = (float)passId;
    g_ctx->UpdateSubresource(g_cb.Get(), 0, nullptr, &mp, 0, 0);

    D3D11_VIEWPORT vp{};
    vp.TopLeftX = (float)rc.x;
    vp.TopLeftY = (float)rc.y;
    vp.Width = (float)rc.w;
    vp.Height = (float)rc.h;
    vp.MaxDepth = 1.0f;
    g_ctx->RSSetViewports(1, &vp);
    g_ctx->RSSetState(g_rasterizer.Get());
    g_ctx->IASetInputLayout(nullptr);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(g_vs.Get(), nullptr, 0);
    g_ctx->PSSetShader(g_ps.Get(), nullptr, 0);
    g_ctx->GSSetShader(nullptr, nullptr, 0);
    g_ctx->HSSetShader(nullptr, nullptr, 0);
    g_ctx->DSSetShader(nullptr, nullptr, 0);
    g_ctx->SOSetTargets(0, nullptr, nullptr);
    ID3D11Buffer* cbs[1] = {g_cb.Get()};
    g_ctx->PSSetConstantBuffers(0, 1, cbs);
    ID3D11ShaderResourceView* srvs[1] = {g_tbSrv.Get()};
    g_ctx->PSSetShaderResources(0, 1, srvs);
    ID3D11SamplerState* samps[1] = {g_tbSamp.Get()};
    g_ctx->PSSetSamplers(0, 1, samps);
    g_ctx->OMSetBlendState(blend, nullptr, 0xFFFFFFFFu);
    g_ctx->OMSetDepthStencilState(g_depthDisabled.Get(), 0);
    ID3D11RenderTargetView* rtvs[1] = {rtv};
    g_ctx->OMSetRenderTargets(1, rtvs, nullptr);
    g_ctx->Draw(3, 0);
}

// Mask pass (alpha-only for the PICO backend, key-colour blend for the Virtual Desktop chroma
// backend) + visible UI pass (outline + cursor + toolbar).
void draw_matte_locked(ID3D11RenderTargetView* rtv, const MaskRect& rc) {
    if (g_backend == Backend::Chroma) {
        draw_pass_locked(rtv, rc, 2, g_blendChroma.Get());
    } else {
        draw_pass_locked(rtv, rc, 0, g_blendAlphaOnly.Get());
    }
    draw_pass_locked(rtv, rc, 1, g_blendUi.Get());
    ID3D11ShaderResourceView* none[1] = {nullptr};
    g_ctx->PSSetShaderResources(0, 1, none);
}

// ---- per-eye matte projection -------------------------------------------------------------

bool build_mask_params_locked(const XrCompositionLayerProjectionView& pv, MaskRect& rc) {
    if (!g_anchorValid || !g_matteStateReady || g_matteCount <= 0) return false;
    MaskParams& mp = rc.mp;
    std::memset(&mp, 0, sizeof(mp));
    mp.fov[0] = tanf(pv.fov.angleLeft);
    mp.fov[1] = tanf(pv.fov.angleRight);
    mp.fov[2] = tanf(pv.fov.angleUp);
    mp.fov[3] = tanf(pv.fov.angleDown);

    const Quat qeye = quat_from_xr(pv.pose.orientation);
    const Quat qeyeInv = q_conj(qeye);
    const int count = std::min(g_matteCount, kMaxMattes);
    for (int k = 0; k < count; ++k) {
        const Matte& m = g_mattes[k];
        float pm[3];
        Quat qmw;
        matte_world_pose(m, pm, &qmw);
        const Quat qA = q_mul(q_conj(qmw), qeye);  // eye-local direction -> matte-local direction
        quat_rows(qA, mp.row0[k], mp.row1[k], mp.row2[k]);
        mp.row0[k][3] = mp.row1[k][3] = mp.row2[k][3] = 0.0f;

        const float rel[3] = {pv.pose.position.x - pm[0], pv.pose.position.y - pm[1], pv.pose.position.z - pm[2]};
        float o[3];
        q_rotate(q_conj(qmw), rel, o);
        mp.eyeOrigin[k][0] = o[0]; mp.eyeOrigin[k][1] = o[1]; mp.eyeOrigin[k][2] = o[2]; mp.eyeOrigin[k][3] = 0.0f;

        mp.shape[k][0] = m.width * 0.5f;
        mp.shape[k][1] = m.height * 0.5f;
        mp.shape[k][2] = m.radius;
        mp.shape[k][3] = m.feather;
        mp.misc[k][0] = m.strength;
        mp.misc[k][1] = (float)m.shape;
        mp.misc[k][2] = m.enabled ? 1.0f : 0.0f;
        mp.misc[k][3] = (float)m.polyCount;
        for (int j = 0; j < kPolyVecPerMatte; ++j) {
            const int i0 = 2 * j, i1 = 2 * j + 1;
            float* dst = mp.poly[k * kPolyVecPerMatte + j];
            dst[0] = (i0 < m.polyCount) ? m.poly[i0][0] : 0.0f;
            dst[1] = (i0 < m.polyCount) ? m.poly[i0][1] : 0.0f;
            dst[2] = (i1 < m.polyCount) ? m.poly[i1][0] : 0.0f;
            dst[3] = (i1 < m.polyCount) ? m.poly[i1][1] : 0.0f;
        }
    }

    // polygon draw preview: drawing plane = anchor-frame plane z = -holeDist; points/cursor are in
    // anchor-frame (x,y) metres, which equals the plane-local (x,y) (plane is axis-aligned in anchor frame).
    {
        const Quat qdp = q_mul(q_conj(g_anchorQuat), qeye);  // eye-local direction -> anchor-frame direction
        quat_rows(qdp, mp.drawRow0, mp.drawRow1, mp.drawRow2);
        mp.drawRow0[3] = mp.drawRow1[3] = mp.drawRow2[3] = 0.0f;
        const float lp[3] = {0.0f, 0.0f, -g_cfg.holeDist};
        float off[3];
        q_rotate(g_anchorQuat, lp, off);
        const float pw[3] = {g_anchorPos[0] + off[0], g_anchorPos[1] + off[1], g_anchorPos[2] + off[2]};  // plane origin (world)
        const float relp[3] = {pv.pose.position.x - pw[0], pv.pose.position.y - pw[1], pv.pose.position.z - pw[2]};
        float od[3];
        q_rotate(q_conj(g_anchorQuat), relp, od);
        mp.drawEyeOrigin[0] = od[0]; mp.drawEyeOrigin[1] = od[1]; mp.drawEyeOrigin[2] = od[2]; mp.drawEyeOrigin[3] = 0.0f;
        mp.drawInfo[0] = g_polyMode ? 1.0f : 0.0f;
        mp.drawInfo[1] = (float)g_polyCount;
        mp.drawInfo[2] = (g_polyMode && g_polyCursorValid) ? 1.0f : 0.0f;
        mp.drawInfo[3] = 0.0f;
        for (int i = 0; i < g_polyCount && i < kMaxPolyPts; ++i) {
            mp.drawPts[i][0] = g_polyPts[i][0];
            mp.drawPts[i][1] = g_polyPts[i][1];
            mp.drawPts[i][2] = 0.0f;
            mp.drawPts[i][3] = 0.0f;
        }
        mp.drawCursor[0] = g_polyCursor[0];
        mp.drawCursor[1] = g_polyCursor[1];
        mp.drawCursor[2] = 0.0f;
        mp.drawCursor[3] = 0.0f;
    }

    // Chroma backend key colour, encoded for the swapchain format: linear for sRGB targets (the
    // hardware converts back to sRGB on write, so keyAmount = 1 lands on the exact configured
    // colour), raw sRGB for UNORM targets.
    {
        int64_t fmt = 0;
        auto sit = g_swapchains.find((uint64_t)(uintptr_t)pv.subImage.swapchain);
        const bool haveFmt = (sit != g_swapchains.end());
        if (haveFmt) fmt = sit->second.format;
        float k[3] = {g_cfg.keyRGB[0] / 255.0f, g_cfg.keyRGB[1] / 255.0f, g_cfg.keyRGB[2] / 255.0f};
        if (g_backend == Backend::Chroma && (!haveFmt || is_srgb_format(fmt))) {
            k[0] = srgb_to_linear(k[0]);
            k[1] = srgb_to_linear(k[1]);
            k[2] = srgb_to_linear(k[2]);
        }
        mp.key[0] = k[0]; mp.key[1] = k[1]; mp.key[2] = k[2]; mp.key[3] = 0.0f;
    }

    mp.cursor[0] = g_hoverLocal[0];
    mp.cursor[1] = g_hoverLocal[1];
    mp.cursor[2] = (float)g_cursorState;
    mp.cursor[3] = (float)(g_hoverMatte >= 0 ? g_hoverMatte : -1);
    mp.info[0] = (float)count;
    mp.info[1] = 0.0f;
    mp.info[2] = (float)std::clamp(g_activeMatte, 0, count - 1);
    mp.info[3] = 0.0f;

    // Toolbar (in-world edit panel): a plane anchored in the anchor frame at g_toolbarPos,
    // same orientation as the anchor (identity quat), size 2*kTbHalfW x 2*kTbHalfH.
    {
        const Quat qtw = g_anchorQuat;  // world orientation of the toolbar
        const Quat qA = q_mul(q_conj(qtw), qeye);
        quat_rows(qA, mp.tbRow0, mp.tbRow1, mp.tbRow2);
        mp.tbRow0[3] = mp.tbRow1[3] = mp.tbRow2[3] = 0.0f;
        float tw[3];
        q_rotate(g_anchorQuat, g_toolbarPos, tw);
        tw[0] += g_anchorPos[0];
        tw[1] += g_anchorPos[1];
        tw[2] += g_anchorPos[2];
        const float rel[3] = {pv.pose.position.x - tw[0], pv.pose.position.y - tw[1], pv.pose.position.z - tw[2]};
        float o[3];
        q_rotate(q_conj(qtw), rel, o);
        mp.tbEyeOrigin[0] = o[0]; mp.tbEyeOrigin[1] = o[1]; mp.tbEyeOrigin[2] = o[2]; mp.tbEyeOrigin[3] = 0.0f;
        mp.tbInfo[0] = kTbHalfW;
        mp.tbInfo[1] = kTbHalfH;
        mp.tbInfo[2] = g_toolbarVisible ? 1.0f : 0.0f;
        mp.tbInfo[3] = 0.0f;
        mp.tbCursor[0] = g_tbCursorLocal[0];
        mp.tbCursor[1] = g_tbCursorLocal[1];
        mp.tbCursor[2] = (g_toolbarVisible && g_tbCursorState > 0) ? 1.0f : 0.0f;
        mp.tbCursor[3] = 0.0f;
    }

    // Active matte centre projected into this view's UV (for the readback diagnostics).
    rc.centerUV[0] = rc.centerUV[1] = 0.5f;
    const int ka = std::clamp(g_activeMatte, 0, count - 1);
    float pm[3];
    Quat qmw;
    matte_world_pose(g_mattes[ka], pm, &qmw);
    const float relc[3] = {pm[0] - pv.pose.position.x, pm[1] - pv.pose.position.y, pm[2] - pv.pose.position.z};
    float lc[3];
    q_rotate(qeyeInv, relc, lc);
    if (lc[2] < -1e-3f) {
        const float z = -lc[2];
        const float tx = lc[0] / z, ty = lc[1] / z;
        const float spanX = mp.fov[1] - mp.fov[0], spanY = mp.fov[2] - mp.fov[3];
        if (spanX > 1e-4f && spanY > 1e-4f) {
            rc.centerUV[0] = (tx - mp.fov[0]) / spanX;
            rc.centerUV[1] = (mp.fov[2] - ty) / spanY;
        }
    }
    return true;
}

bool read_pixel_locked(SwapchainState& st, uint32_t img, int32_t x, int32_t y, unsigned char out[4]) {
    if (!g_device || !g_ctx || img >= st.textures.size()) return false;
    if (x < 0 || y < 0 || (uint32_t)x >= st.width || (uint32_t)y >= st.height) return false;
    if (!g_staging || g_stagingFormat != st.format) {
        g_staging.Reset();
        D3D11_TEXTURE2D_DESC d{};
        d.Width = 1; d.Height = 1; d.MipLevels = 1; d.ArraySize = 1;
        d.Format = static_cast<DXGI_FORMAT>(st.format);
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        const HRESULT hr = g_device->CreateTexture2D(&d, nullptr, &g_staging);
        if (FAILED(hr)) {
            psp::log_printf("[layer] readback: CreateTexture2D(staging) failed 0x%08lx fmt=%lld", (unsigned long)hr, (long long)st.format);
            return false;
        }
        g_stagingFormat = st.format;
    }
    D3D11_BOX box{};
    box.left = (UINT)x; box.top = (UINT)y; box.front = 0;
    box.right = (UINT)(x + 1); box.bottom = (UINT)(y + 1); box.back = 1;
    g_ctx->CopySubresourceRegion(g_staging.Get(), 0, 0, 0, 0, st.textures[img], 0, &box);
    D3D11_MAPPED_SUBRESOURCE map{};
    const HRESULT hr = g_ctx->Map(g_staging.Get(), 0, D3D11_MAP_READ, 0, &map);
    if (FAILED(hr)) {
        psp::log_printf("[layer] readback: Map failed 0x%08lx", (unsigned long)hr);
        return false;
    }
    const unsigned char* px = static_cast<const unsigned char*>(map.pData);
    if (format_is_bgra(st.format)) {
        out[0] = px[2]; out[1] = px[1]; out[2] = px[0]; out[3] = px[3];
    } else {
        out[0] = px[0]; out[1] = px[1]; out[2] = px[2]; out[3] = px[3];
    }
    g_ctx->Unmap(g_staging.Get(), 0);
    return true;
}

void log_readback_locked(const char* tag, SwapchainState& st, const MaskRect& rc) {
    if (rc.w <= 0 || rc.h <= 0) return;
    const int32_t cx = rc.x + (int32_t)(rc.centerUV[0] * (float)rc.w);
    const int32_t cy = rc.y + (int32_t)(rc.centerUV[1] * (float)rc.h);
    const int32_t ox = rc.x + (int32_t)(0.05f * (float)rc.w);
    const int32_t oy = rc.y + (int32_t)(0.05f * (float)rc.h);
    unsigned char cC[4] = {0, 0, 0, 0}, cO[4] = {0, 0, 0, 0};
    const bool ok1 = read_pixel_locked(st, st.frameImageIndex, cx, cy, cC);
    const bool ok2 = read_pixel_locked(st, st.frameImageIndex, ox, oy, cO);
    psp::log_printf("[layer] readback %s img=%u matteCenter(%d,%d) RGBA=(%d,%d,%d,%d)%s outside(%d,%d) RGBA=(%d,%d,%d,%d)%s", tag,
                    st.frameImageIndex, cx, cy, (int)cC[0], (int)cC[1], (int)cC[2], (int)cC[3], ok1 ? "" : "(fail)", ox, oy,
                    (int)cO[0], (int)cO[1], (int)cO[2], (int)cO[3], ok2 ? "" : "(fail)");
}

int apply_alpha_for_view_locked(const XrCompositionLayerProjectionView& pv, const MaskRect& rc) {
    if (!ensure_pipeline_locked()) return 0;
    const uint64_t key = (uint64_t)(uintptr_t)pv.subImage.swapchain;
    auto it = g_swapchains.find(key);
    if (it == g_swapchains.end() || !it->second.frameImageValid) return 0;
    SwapchainState& st = it->second;
    ID3D11RenderTargetView* rtv = get_rtv_locked(st, st.frameImageIndex, pv.subImage.imageArrayIndex);
    if (!rtv) return 0;
    draw_matte_locked(rtv, rc);
    return 1;
}

// Applies the matte at xrReleaseSwapchainImage time, using the view rects + mask params
// remembered from the previous xrEndFrame for this swapchain. Returns number of rects painted.
int apply_alpha_at_release_locked(SwapchainState& st) {
    if (!st.usable || !st.frameImageValid || st.lastRects.empty()) return 0;
    if (!ensure_pipeline_locked()) return 0;
    int applied = 0;
    for (const MaskRect& rc : st.lastRects) {
        ID3D11RenderTargetView* rtv = get_rtv_locked(st, st.frameImageIndex, rc.slice);
        if (!rtv) continue;
        // Skip the draw entirely when no matte is enabled (nothing to write, keep app alpha).
        bool anyEnabled = false;
        const int n = std::min((int)(rc.mp.info[0] + 0.5f), kMaxMattes);
        for (int k = 0; k < n; ++k) anyEnabled |= rc.mp.misc[k][2] > 0.5f;
        if (anyEnabled) draw_matte_locked(rtv, rc);
        applied++;
    }
    if (applied > 0) {
        g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
        g_ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
        if (g_releaseReadbacks.fetch_add(1) < 4 && !st.lastRects.empty()) {
            log_readback_locked("release-after", st, st.lastRects[0]);
        }
    }
    return applied;
}

// ---- in-world toolbar: texture, hit-testing, button actions ------------------------------

void hotkey_log_matte(const char* what);  // defined in the hotkeys section below

std::wstring w_from_utf8(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring w((size_t)n - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    return w;
}

void tb_toast(const std::wstring& msg) {
    wcsncpy_s(g_tbToast, msg.c_str(), _TRUNCATE);
    g_tbToastUntil = GetTickCount64() + 3500;
    g_tbHash = 0;  // force a toolbar texture refresh
}

bool ensure_toolbar_resources_locked() {
    if (g_tbTex && g_tbSrv && g_tbSamp) return true;
    if (!g_device || !g_ctx) return false;
    D3D11_TEXTURE2D_DESC d{};
    d.Width = kTbW;
    d.Height = kTbH;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_TYPELESS;  // typeless so the SRV can be created as _SRGB
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    HRESULT hr = g_device->CreateTexture2D(&d, nullptr, &g_tbTex);
    if (FAILED(hr)) {
        psp::log_printf("[layer] toolbar: CreateTexture2D failed 0x%08lx", (unsigned long)hr);
        return false;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;  // sample as sRGB -> linear in the shader
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    hr = g_device->CreateShaderResourceView(g_tbTex.Get(), &sd, &g_tbSrv);
    if (FAILED(hr)) {
        psp::log_printf("[layer] toolbar: CreateShaderResourceView failed 0x%08lx", (unsigned long)hr);
        return false;
    }
    D3D11_SAMPLER_DESC sdesc{};
    sdesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sdesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sdesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sdesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sdesc.MaxLOD = D3D11_FLOAT32_MAX;
    hr = g_device->CreateSamplerState(&sdesc, &g_tbSamp);
    if (FAILED(hr)) {
        psp::log_printf("[layer] toolbar: CreateSamplerState failed 0x%08lx", (unsigned long)hr);
        return false;
    }
    return true;
}

uint64_t toolbar_state_hash() {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](uint64_t v) {
        h ^= v;
        h *= 1099511628211ull;
    };
    mix((uint64_t)(g_tbHover + 2));
    mix((GetTickCount64() < g_tbToastUntil) ? 1 : 0);
    mix(g_toolbarVisible ? 1 : 0);
    mix(g_drawMode ? 1 : 0);
    mix((uint64_t)g_profileSlot);
    mix((uint64_t)g_activeMatte);
    mix((uint64_t)g_matteCount);
    mix(g_drawHand >= 0 ? 1 : 0);
    for (int i = 0; i < g_matteCount && i < kMaxMattes; ++i) {
        const Matte& m = g_mattes[i];
        mix(m.enabled ? 1 : 0);
        mix((uint64_t)(int)(m.strength * 1000.0f + 0.5f));
        mix((uint64_t)(int)(m.feather * 10000.0f + 0.5f));
        mix((uint64_t)(int)(m.radius * 1000.0f + 0.5f));
        mix((uint64_t)m.shape);
    }
    return h;
}

void render_toolbar_texture_locked() {
    if (!ensure_toolbar_resources_locked()) return;
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = kTbW;
    bmi.bmiHeader.biHeight = -kTbH;  // top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) {
        psp::log_printf("[layer] toolbar: CreateDIBSection failed");
        DeleteDC(dc);
        ReleaseDC(nullptr, screen);
        return;
    }
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    SetBkMode(dc, TRANSPARENT);

    RECT full{0, 0, kTbW, kTbH};
    HBRUSH bg = CreateSolidBrush(RGB(26, 30, 40));
    FillRect(dc, &full, bg);
    RECT hdr{0, 0, kTbW, 60};
    HBRUSH hb = CreateSolidBrush(RGB(44, 52, 70));
    FillRect(dc, &hdr, hb);

    HFONT fBtn = CreateFontW(-30, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    HFONT fHdr = CreateFontW(-24, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");

    for (const TbButtonDef& b : kTbButtons) {
        RECT r{b.x0, b.y0, b.x1, b.y1};
        const bool hover = (b.id == g_tbHover);
        const bool armed = (b.id == TB_DRAW_RECT && g_drawMode);
        HBRUSH fb = CreateSolidBrush(hover ? RGB(52, 130, 84) : (armed ? RGB(150, 110, 40) : RGB(54, 62, 80)));
        FillRect(dc, &r, fb);
        DeleteObject(fb);
        HPEN pen = CreatePen(PS_SOLID, 2, hover ? RGB(140, 235, 170) : RGB(108, 118, 140));
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBr = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, r.left, r.top, r.right, r.bottom);
        SelectObject(dc, oldBr);
        SelectObject(dc, oldPen);
        DeleteObject(pen);
        SelectObject(dc, fBtn);
        SetTextColor(dc, RGB(240, 243, 248));
        DrawTextW(dc, b.label, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    SelectObject(dc, fHdr);
    SetTextColor(dc, RGB(235, 240, 248));
    {
        wchar_t line[256];
        const Matte* am = (g_matteCount > 0) ? &g_mattes[std::clamp(g_activeMatte, 0, g_matteCount - 1)] : nullptr;
        if (g_tbToast[0] && GetTickCount64() < g_tbToastUntil) {
            swprintf_s(line, L"%s", g_tbToast);
        } else if (g_drawMode) {
            swprintf_s(line, L"拖画矩形：按住扳机定第一角，拖到对角松开");
        } else if (g_polyMode) {
            swprintf_s(line, L"画多边形：扳机逐点%s；点回起点或按 Menu 结束", g_polyCount > 0 ? L"加点" : L"加第一个点");
        } else if (am) {
            swprintf_s(line, L"窗口 %d/%d  强度 %.2f  羽化 %.3f  %.2f×%.2fm  Profile %d%s", g_activeMatte + 1, g_matteCount, am->strength,
                       am->feather, am->width, am->height, g_profileSlot,
                       am->followHead ? L"  跟随头显" : (am->trace ? L"  描图" : L""));
        } else {
            swprintf_s(line, L"PSP 透视编辑  Profile %d", g_profileSlot);
        }
        RECT tr{10, 4, 690, 56};
        DrawTextW(dc, line, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    // opaque alpha everywhere
    unsigned char* px = (unsigned char*)bits;
    for (int i = 0; i < kTbW * kTbH; ++i) px[i * 4 + 3] = 255;
    g_ctx->UpdateSubresource(g_tbTex.Get(), 0, nullptr, bits, kTbW * 4, 0);

    DeleteObject(fBtn);
    DeleteObject(fHdr);
    DeleteObject(bg);
    DeleteObject(hb);
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    g_tbHash = toolbar_state_hash();
    psp::log_printf("[layer] toolbar texture rendered (hover=%d active=%d/%d slot=%d draw=%d)", g_tbHover, g_activeMatte, g_matteCount,
                    g_profileSlot, (int)g_drawMode);
}

void refresh_toolbar_texture_locked() {
    if (!g_toolbarVisible) return;
    if (g_tbTex && g_tbHash == toolbar_state_hash()) return;
    render_toolbar_texture_locked();
}

// Ray (anchor-frame origin + direction) against the toolbar plane; returns local (x right, y up)
// in metres relative to the toolbar centre when inside the panel.
bool toolbar_hit_local(const float ro[3], const float rd[3], float* ox, float* oy) {
    if (rd[2] >= -1e-5f) return false;
    const float t = (g_toolbarPos[2] - ro[2]) / rd[2];
    if (t <= 0.0f) return false;
    const float x = ro[0] + rd[0] * t - g_toolbarPos[0];
    const float y = ro[1] + rd[1] * t - g_toolbarPos[1];
    if (fabsf(x) > kTbHalfW || fabsf(y) > kTbHalfH) return false;
    *ox = x;
    *oy = y;
    return true;
}

int toolbar_button_at_local(float x, float y) {
    for (const TbButtonDef& b : kTbButtons) {
        const float bx0 = (b.x0 - kTbW * 0.5f) * kTbPxToM, bx1 = (b.x1 - kTbW * 0.5f) * kTbPxToM;
        const float by0 = (kTbH * 0.5f - b.y1) * kTbPxToM, by1 = (kTbH * 0.5f - b.y0) * kTbPxToM;
        if (x >= bx0 && x <= bx1 && y >= by0 && y <= by1) return b.id;
    }
    return -1;
}

// ---- undo / redo + small edit helpers ------------------------------------------------------

struct EditSnapshot {
    Matte mattes[kMaxMattes];
    int count = 0;
    int active = 0;
    int slot = 1;
};
std::vector<EditSnapshot> g_undoStack, g_redoStack;
constexpr size_t kMaxUndo = 32;

void copy_current_snapshot_locked(EditSnapshot* s) {
    for (int i = 0; i < g_matteCount && i < kMaxMattes; ++i) s->mattes[i] = g_mattes[i];
    s->count = g_matteCount;
    s->active = g_activeMatte;
    s->slot = g_profileSlot;
}

void push_undo_locked() {
    EditSnapshot s;
    copy_current_snapshot_locked(&s);
    if (g_undoStack.size() >= kMaxUndo) g_undoStack.erase(g_undoStack.begin());
    g_undoStack.push_back(s);
    g_redoStack.clear();
}

void cancel_drawing_modes_locked() {
    g_drawMode = false;
    g_drawHand = -1;
    g_drawMatte = -1;
    g_polyMode = false;
    g_polyMatte = -1;
    g_polyHand = -1;
    g_polyCount = 0;
    g_grabHand = -1;
    g_grabMatte = -1;
    g_dragReject = 0;
}

void restore_snapshot_locked(const EditSnapshot& s) {
    for (int i = 0; i < s.count && i < kMaxMattes; ++i) g_mattes[i] = s.mattes[i];
    g_matteCount = std::clamp(s.count, 1, kMaxMattes);
    g_activeMatte = std::clamp(s.active, 0, g_matteCount - 1);
    g_profileSlot = std::clamp(s.slot, 1, kProfileSlots);
    g_matteStateReady = true;
    g_matteDirty = true;
    cancel_drawing_modes_locked();
    g_tbHash = 0;
    g_endFrameCount.store(0);
}

bool undo_locked() {
    if (g_undoStack.empty()) {
        psp::log_printf("[layer] undo: nothing to undo");
        return false;
    }
    EditSnapshot cur;
    copy_current_snapshot_locked(&cur);
    if (g_redoStack.size() >= kMaxUndo) g_redoStack.erase(g_redoStack.begin());
    g_redoStack.push_back(cur);
    const EditSnapshot prev = g_undoStack.back();
    g_undoStack.pop_back();
    restore_snapshot_locked(prev);
    psp::log_printf("[layer] undo (undo left=%zu redo=%zu)", g_undoStack.size(), g_redoStack.size());
    return true;
}

bool redo_locked() {
    if (g_redoStack.empty()) {
        psp::log_printf("[layer] redo: nothing to redo");
        return false;
    }
    EditSnapshot cur;
    copy_current_snapshot_locked(&cur);
    if (g_undoStack.size() >= kMaxUndo) g_undoStack.erase(g_undoStack.begin());
    g_undoStack.push_back(cur);
    const EditSnapshot next = g_redoStack.back();
    g_redoStack.pop_back();
    restore_snapshot_locked(next);
    psp::log_printf("[layer] redo (undo=%zu redo left=%zu)", g_undoStack.size(), g_redoStack.size());
    return true;
}

void rotate_matte_local(Matte& m, int axis, float degrees) {
    const float half = degrees * 0.5f * 3.14159265358979f / 180.0f;
    const float sn = sinf(half), cs = cosf(half);
    Quat d{0, 0, 0, cs};
    if (axis == 0) d.x = sn;
    else if (axis == 1) d.y = sn;
    else d.z = sn;
    m.quat = q_norm(q_mul(m.quat, d));  // rotate about the matte's own axes
}

// Recompute a polygon matte's centre / size / normalised points from the anchor-frame points placed so far.
void update_poly_matte_locked(int idx) {
    if (idx < 0 || idx >= g_matteCount || g_polyCount <= 0) return;
    Matte& m = g_mattes[idx];
    const float planeZ = -g_cfg.holeDist;
    if (g_polyCount == 1) {
        m.shape = 0;  // single-point preview: small rectangle
        m.pos[0] = g_polyPts[0][0]; m.pos[1] = g_polyPts[0][1]; m.pos[2] = planeZ;
        m.width = 0.06f; m.height = 0.06f; m.radius = 0.01f;
        m.polyCount = 0;
        return;
    }
    float minx = g_polyPts[0][0], maxx = minx, miny = g_polyPts[0][1], maxy = miny;
    for (int i = 1; i < g_polyCount; ++i) {
        minx = std::min(minx, g_polyPts[i][0]); maxx = std::max(maxx, g_polyPts[i][0]);
        miny = std::min(miny, g_polyPts[i][1]); maxy = std::max(maxy, g_polyPts[i][1]);
    }
    const float cx = 0.5f * (minx + maxx), cy = 0.5f * (miny + maxy);
    const float w = std::max(0.03f, maxx - minx), h = std::max(0.03f, maxy - miny);
    m.pos[0] = cx; m.pos[1] = cy; m.pos[2] = planeZ;
    m.width = w; m.height = h;
    if (g_polyCount >= 3) {
        m.shape = 2;
        m.polyCount = g_polyCount;
        for (int i = 0; i < g_polyCount; ++i) {
            m.poly[i][0] = (g_polyPts[i][0] - cx) / (0.5f * w);
            m.poly[i][1] = (g_polyPts[i][1] - cy) / (0.5f * h);
        }
    } else {
        m.shape = 0;  // two points: plain rectangle preview
        m.polyCount = 0;
    }
}

void finish_poly_locked() {
    if (g_polyMatte >= 0 && g_polyMatte < g_matteCount) {
        Matte& pm = g_mattes[g_polyMatte];
        update_poly_matte_locked(g_polyMatte);
        if (g_polyCount >= 3) {
            clamp_matte(pm);
            g_matteDirty = true;
            psp::log_printf("[layer] edit: poly done matte=%d points=%d pos=(%.3f,%.3f,%.3f) size=%.3fx%.3f", g_polyMatte, g_polyCount, pm.pos[0],
                            pm.pos[1], pm.pos[2], pm.width, pm.height);
        } else {
            for (int i = g_polyMatte; i < g_matteCount - 1; ++i) g_mattes[i] = g_mattes[i + 1];
            g_matteCount--;
            g_activeMatte = std::clamp(g_polyMatte, 0, std::max(0, g_matteCount - 1));
            psp::log_printf("[layer] edit: poly cancelled (only %d points)", g_polyCount);
        }
    }
    g_polyMatte = -1;
    g_polyHand = -1;
    g_polyCount = 0;
    g_polyMode = false;
    g_polyCursorValid = false;
}

void switch_profile_locked(int delta, const XrCompositionLayerProjectionView* views) {
    save_matte_profile();  // keep the slot we are leaving
    g_profileSlot = ((g_profileSlot - 1 + delta) % kProfileSlots + kProfileSlots) % kProfileSlots + 1;
    save_profile_index();
    if (load_matte_profile()) {
        psp::log_printf("[layer] profile switched to slot %d", g_profileSlot);
    } else if (views) {
        init_default_matte_from_views(views);
        psp::log_printf("[layer] profile slot %d is empty -> defaults", g_profileSlot);
    }
    g_endFrameCount.store(0);
    g_tbHash = 0;
}

void delete_active_matte_locked() {
    if (g_matteCount <= 1) {
        psp::log_printf("[layer] matte delete: keeping the last matte");
        return;
    }
    const int a = std::clamp(g_activeMatte, 0, g_matteCount - 1);
    for (int i = a; i < g_matteCount - 1; ++i) g_mattes[i] = g_mattes[i + 1];
    g_matteCount--;
    g_activeMatte = std::clamp(a, 0, g_matteCount - 1);
    g_matteDirty = true;
    hotkey_log_matte("deleted");
}

void reset_to_saved_locked(const XrCompositionLayerProjectionView* views) {
    if (load_matte_profile()) {
        psp::log_printf("[layer] matte reset to saved profile (slot %d)", g_profileSlot);
    } else if (views) {
        init_default_matte_from_views(views);
        psp::log_printf("[layer] matte reset to defaults (no saved profile for slot %d)", g_profileSlot);
    }
    g_endFrameCount.store(0);
    g_tbHash = 0;
}

// Polled every 30 frames until decided: only accepts a current_car.txt that the watcher updated
// AFTER this instance was created (updated >= g_instanceEpoch), so a previous session's car (or a
// stale file) never overrides the slot the user picked. Applies car_map.txt when it maps the car.
void poll_car_profile_locked() {
    std::vector<std::pair<std::string, std::string>> kv;
    if (!read_kv_file(current_car_path(), &kv)) return;
    std::string car, carName;
    uint64_t updated = 0;
    for (auto& p : kv) {
        if (p.first == "car") car = p.second;
        else if (p.first == "carName") carName = p.second;
        else if (p.first == "updated") updated = _strtoui64(p.second.c_str(), nullptr, 10);
    }
    if (updated < g_instanceEpoch || (car.empty() && carName.empty())) return;  // still the previous session's car -> wait
    g_carDecided = true;
    psp::log_printf("[layer] car profile: fresh car info '%s' (%s) (updated=%llu, instanceEpoch=%llu)", car.c_str(), carName.c_str(),
                    (unsigned long long)updated, (unsigned long long)g_instanceEpoch);
    int slot = 0;
    if (find_car_profile_slot(&slot)) {
        if (slot != g_profileSlot) {
            psp::log_printf("[layer] car profile: slot %d -> %d (car_map.txt)", g_profileSlot, slot);
            g_profileSlot = slot;
            if (!load_matte_profile()) psp::log_printf("[layer] car profile: slot %d has no profile file yet (keeping current mattes)", slot);
            g_endFrameCount.store(0);
            g_tbHash = 0;
        } else {
            psp::log_printf("[layer] car profile: slot %d is already current (car_map.txt)", slot);
        }
    } else {
        psp::log_printf("[layer] car profile: no mapping for '%s' (keeping slot %d)", car.c_str(), g_profileSlot);
    }
}

void toolbar_execute_locked(int btn, const XrCompositionLayerProjectionView* views) {
    if (g_matteCount <= 0 && views) init_default_matte_from_views(views);
    if (g_matteCount <= 0) return;
    g_activeMatte = std::clamp(g_activeMatte, 0, g_matteCount - 1);

    // Every editing action (except close / save / undo / redo / arming draw modes) is undoable.
    const bool undoable = !(btn == TB_CLOSE || btn == TB_SAVE || btn == TB_UNDO || btn == TB_REDO || btn == TB_DRAW_RECT || btn == TB_DRAW_POLY ||
                            btn == TB_BIND_CAR);
    if (undoable) push_undo_locked();

    Matte& m = g_mattes[g_activeMatte];
    switch (btn) {
        case TB_NEW_RECT:
        case TB_NEW_ELLIPSE: {
            if (g_matteCount >= kMaxMattes) {
                psp::log_printf("[layer] toolbar: matte limit %d reached", kMaxMattes);
                break;
            }
            Matte nm = m;
            nm.enabled = true;
            nm.shape = (btn == TB_NEW_ELLIPSE) ? 1 : 0;
            nm.polyCount = 0;
            nm.trace = false;
            nm.followHead = false;
            nm.pos[0] += 0.06f;  // small offset so the new window is visibly not the old one
            nm.pos[1] -= 0.06f;
            g_mattes[g_matteCount] = nm;
            g_activeMatte = g_matteCount;
            g_matteCount++;
            g_matteDirty = true;
            hotkey_log_matte(btn == TB_NEW_ELLIPSE ? "added (ellipse)" : "added (rect)");
            break;
        }
        case TB_DRAW_RECT:
            if (g_polyMode) finish_poly_locked();
            g_drawMode = !g_drawMode;
            g_drawHand = -1;
            g_drawMatte = -1;
            psp::log_printf("[layer] toolbar: draw-rect %s", g_drawMode ? "armed (hold trigger and drag)" : "cancelled");
            break;
        case TB_DRAW_POLY:
            if (g_polyMode) {
                finish_poly_locked();
                psp::log_printf("[layer] toolbar: poly mode off");
            } else {
                g_drawMode = false;
                g_drawHand = -1;
                g_drawMatte = -1;
                g_polyMode = true;
                g_polyMatte = -1;
                g_polyHand = -1;
                g_polyCount = 0;
                psp::log_printf("[layer] toolbar: poly mode armed (trigger = add point, click the first point or press menu to finish)");
            }
            break;
        case TB_DELETE:
            delete_active_matte_locked();
            break;
        case TB_TOGGLE_EN:
            m.enabled = !m.enabled;
            g_matteDirty = true;
            hotkey_log_matte(m.enabled ? "shown (toolbar)" : "hidden (toolbar)");
            break;
        case TB_PREV:
            g_activeMatte = (g_activeMatte + g_matteCount - 1) % g_matteCount;
            hotkey_log_matte("selected (toolbar prev)");
            break;
        case TB_NEXT:
            g_activeMatte = (g_activeMatte + 1) % g_matteCount;
            hotkey_log_matte("selected (toolbar next)");
            break;
        case TB_SHRINK:
            m.width *= 0.95f; m.height *= 0.95f;
            clamp_matte(m); g_matteDirty = true; hotkey_log_matte("shrink (toolbar)");
            break;
        case TB_GROW:
            m.width *= 1.05f; m.height *= 1.05f;
            clamp_matte(m); g_matteDirty = true; hotkey_log_matte("grow (toolbar)");
            break;
        case TB_SHAPE:
            if (m.shape >= 2) m.shape = 0;      // polygon -> rounded rect
            else m.shape = m.shape ? 0 : 1;     // rect <-> ellipse
            g_matteDirty = true; hotkey_log_matte("shape toggled (toolbar)");
            break;
        case TB_STRENGTH_DOWN:
            m.strength = std::clamp(m.strength - 0.05f, 0.0f, 1.0f);
            g_matteDirty = true; hotkey_log_matte("strength- (toolbar)");
            break;
        case TB_STRENGTH_UP:
            m.strength = std::clamp(m.strength + 0.05f, 0.0f, 1.0f);
            g_matteDirty = true; hotkey_log_matte("strength+ (toolbar)");
            break;
        case TB_FEATHER_DOWN:
            m.feather = std::clamp(m.feather - 0.005f, 0.0f, 0.5f);
            g_matteDirty = true; hotkey_log_matte("feather- (toolbar)");
            break;
        case TB_FEATHER_UP:
            m.feather = std::clamp(m.feather + 0.005f, 0.0f, 0.5f);
            g_matteDirty = true; hotkey_log_matte("feather+ (toolbar)");
            break;
        case TB_RADIUS_UP:
            m.radius += 0.01f;
            clamp_matte(m); g_matteDirty = true; hotkey_log_matte("radius+ (toolbar)");
            break;
        case TB_ROT_LEFT:
            rotate_matte_local(m, 1, -5.0f); g_matteDirty = true; hotkey_log_matte("rot left (toolbar)");
            break;
        case TB_ROT_RIGHT:
            rotate_matte_local(m, 1, +5.0f); g_matteDirty = true; hotkey_log_matte("rot right (toolbar)");
            break;
        case TB_ROT_UP:
            rotate_matte_local(m, 0, -5.0f); g_matteDirty = true; hotkey_log_matte("rot up (toolbar)");
            break;
        case TB_ROT_DOWN:
            rotate_matte_local(m, 0, +5.0f); g_matteDirty = true; hotkey_log_matte("rot down (toolbar)");
            break;
        case TB_ROLL_CCW:
            rotate_matte_local(m, 2, +5.0f); g_matteDirty = true; hotkey_log_matte("roll ccw (toolbar)");
            break;
        case TB_ROLL_CW:
            rotate_matte_local(m, 2, -5.0f); g_matteDirty = true; hotkey_log_matte("roll cw (toolbar)");
            break;
        case TB_TRACE: {
            int ti = -1;
            for (int i = 0; i < g_matteCount; ++i) {
                if (g_mattes[i].trace) { ti = i; break; }
            }
            if (ti >= 0) {
                for (int i = ti; i < g_matteCount - 1; ++i) g_mattes[i] = g_mattes[i + 1];
                g_matteCount--;
                g_activeMatte = std::clamp(g_activeMatte, 0, std::max(0, g_matteCount - 1));
                g_matteDirty = true;
                psp::log_printf("[layer] toolbar: trace mode OFF (backdrop matte removed)");
            } else if (g_matteCount < kMaxMattes) {
                Matte tm;
                tm.trace = true;
                tm.enabled = true;
                tm.shape = 0;
                tm.pos[0] = 0.0f; tm.pos[1] = 0.0f; tm.pos[2] = -2.0f;
                tm.width = 12.0f; tm.height = 8.0f;
                tm.radius = 0.0f; tm.feather = 0.0f;
                // Alpha backend: semi-transparent backdrop (0.5). Chroma backend: VD chroma-key has no
                // partial transparency, so use a full key colour instead (strength 0).
                tm.strength = (g_backend == Backend::Chroma) ? 0.0f : 0.5f;
                g_mattes[g_matteCount] = tm;
                g_activeMatte = g_matteCount;
                g_matteCount++;
                g_matteDirty = true;
                psp::log_printf("[layer] toolbar: trace mode ON (whole-view backdrop, strength 0.50; adjust with strength buttons)");
                hotkey_log_matte("trace backdrop added");
            } else {
                psp::log_printf("[layer] toolbar: trace mode refused, matte limit %d", kMaxMattes);
            }
            break;
        }
        case TB_FOLLOW:
            m.followHead = !m.followHead;
            g_matteDirty = true;
            hotkey_log_matte(m.followHead ? "follow-head ON (toolbar)" : "follow-head OFF (toolbar)");
            break;
        case TB_RESET_SAVED:
            reset_to_saved_locked(views);
            break;
        case TB_RECENTER:
            m.pos[0] = 0.0f; m.pos[1] = 0.0f; m.pos[2] = -g_cfg.holeDist;
            m.quat = Quat{};
            m.enabled = true;
            g_matteDirty = true; hotkey_log_matte("recentered (toolbar)");
            break;
        case TB_SAVE:
            save_matte_profile();
            break;
        case TB_PROFILE_PREV:
            switch_profile_locked(-1, views);
            break;
        case TB_PROFILE_NEXT:
            switch_profile_locked(+1, views);
            break;
        case TB_BIND_CAR: {
            std::string car, carName;
            if (read_current_car(&car, &carName)) {
                const std::string key = car.empty() ? carName : car;
                if (write_car_map(key, g_profileSlot)) {
                    psp::log_printf("[layer] toolbar: bound car '%s' (%s) -> profile slot %d", car.c_str(), carName.c_str(), g_profileSlot);
                    wchar_t msg[200];
                    swprintf_s(msg, L"已绑定: %s → Profile %d（下次进入这辆车自动切换）", w_from_utf8(key).c_str(), g_profileSlot);
                    tb_toast(msg);
                } else {
                    psp::log_printf("[layer] toolbar: bind car FAILED to write car_map.txt");
                    tb_toast(L"绑定失败：无法写入 profiles\car_map.txt");
                }
            } else {
                psp::log_printf("[layer] toolbar: bind car failed (no current_car.txt - is psp_car_watch.ps1 running?)");
                tb_toast(L"绑定失败：没有车辆信息（先用 psp_launcher 启动车辆监视器并进入赛道）");
            }
            break;
        }
        case TB_UNDO:
            undo_locked();
            break;
        case TB_REDO:
            redo_locked();
            break;
        case TB_CLOSE:
            if (g_polyMode) finish_poly_locked();
            g_toolbarVisible = false;
            g_drawMode = false;
            g_drawHand = -1;
            g_drawMatte = -1;
            psp::log_printf("[layer] toolbar closed (edit mode off)");
            break;
        default:
            break;
    }
    g_tbHash = 0;  // force a texture refresh next frame
}

// ---- hotkeys ------------------------------------------------------------------------------

struct KeyEdge {
    bool prev = false;
    bool pressed(bool down) {
        const bool e = down && !prev;
        prev = down;
        return e;
    }
};

void reset_edge(KeyEdge& k) { k.prev = true; }  // treat as already down so no edge fires while combo is held

void hotkey_log_matte(const char* what) {
    if (g_matteCount <= 0) {
        psp::log_printf("[layer] matte %s: (no mattes)", what);
        return;
    }
    const int a = std::clamp(g_activeMatte, 0, g_matteCount - 1);
    const Matte& m = g_mattes[a];
    psp::log_printf("[layer] matte[%d/%d] %s: enabled=%d pos=(%.3f,%.3f,%.3f) size=%.3fx%.3f radius=%.3f feather=%.3f strength=%.2f shape=%d",
                    a, g_matteCount, what, (int)m.enabled, m.pos[0], m.pos[1], m.pos[2], m.width, m.height, m.radius, m.feather, m.strength,
                    m.shape);
}

// Global Ctrl+Alt hotkeys (see file header). Called once per xrEndFrame for the target app with
// g_mutex held; matte edits take effect from the next frame's endFrame (and the following release).
// All editing hotkeys act on g_mattes[g_activeMatte]; Ctrl+Alt+N adds a matte, Ctrl+Alt+Delete
// deletes the active one, Ctrl+Alt+; selects the next matte as active.
void poll_hotkeys_locked(const XrCompositionLayerProjectionView* views) {
    const bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    const bool combo = ctrl && alt;

    static KeyEdge kLeft, kRight, kUp, kDown, kPgUp, kPgDn, kAdd, kSub, kOemPlus, kOemMinus, kLBracket, kRBracket, kComma, kDot,
        kBackslash, kH, kR, kS, kL, kN, kDel, kCycle, kReset, kT, kF;
    auto held = [&](int vk) { return combo && ((GetAsyncKeyState(vk) & 0x8000) != 0); };

    if (!combo) {
        // Reset edges to "not pressed" so the next combo press produces a clean edge.
        for (KeyEdge* k : {&kLeft, &kRight, &kUp, &kDown, &kPgUp, &kPgDn, &kAdd, &kSub, &kOemPlus, &kOemMinus, &kLBracket,
                           &kRBracket, &kComma, &kDot, &kBackslash, &kH, &kR, &kS, &kL, &kN, &kDel, &kCycle, &kReset, &kT, &kF}) {
            k->prev = false;
        }
        return;
    }

    // edit mode: show / hide the in-world toolbar
    if (kT.pressed(held('T'))) {
        g_toolbarVisible = !g_toolbarVisible;
        if (!g_toolbarVisible) {
            if (g_polyMode) finish_poly_locked();
            g_drawMode = false;
            g_drawHand = -1;
            g_drawMatte = -1;
        }
        g_tbHash = 0;
        psp::log_printf("[layer] toolbar %s (edit mode) via hotkey", g_toolbarVisible ? "shown" : "hidden");
    }

    // structural keys: add / delete / cycle active matte
    if (kN.pressed(held('N')) && views) {
        if (g_matteCount < kMaxMattes) {
            push_undo_locked();
            g_mattes[g_matteCount] = default_matte_from_views(views);
            g_activeMatte = g_matteCount;
            g_matteCount++;
            g_matteDirty = true;
            hotkey_log_matte("added");
        } else {
            psp::log_printf("[layer] matte add: limit %d reached", kMaxMattes);
        }
    }
    if (kDel.pressed(held(VK_DELETE))) {
        if (g_matteCount > 1) {
            push_undo_locked();
            delete_active_matte_locked();
        } else {
            psp::log_printf("[layer] matte delete: keeping the last matte");
        }
    }
    if (kCycle.pressed(held(VK_OEM_1))) {  // ';'
        g_activeMatte = (g_activeMatte + 1) % g_matteCount;
        hotkey_log_matte("selected");
    }
    if (g_matteCount <= 0) return;
    g_activeMatte = std::clamp(g_activeMatte, 0, g_matteCount - 1);
    Matte& m = g_mattes[g_activeMatte];

    bool changed = false;
    bool undoPushed = false;
    auto touch = [&]() {
        if (!undoPushed) {
            push_undo_locked();
            undoPushed = true;
        }
    };
    if (kLeft.pressed(held(VK_LEFT)))   { touch(); m.pos[0] -= 0.02f; changed = true; }
    if (kRight.pressed(held(VK_RIGHT))) { touch(); m.pos[0] += 0.02f; changed = true; }
    if (kUp.pressed(held(VK_UP)))       { touch(); m.pos[1] += 0.02f; changed = true; }
    if (kDown.pressed(held(VK_DOWN)))   { touch(); m.pos[1] -= 0.02f; changed = true; }
    if (kPgUp.pressed(held(VK_PRIOR)))  { touch(); m.pos[2] = std::min(-0.1f, m.pos[2] - 0.05f); changed = true; }
    if (kPgDn.pressed(held(VK_NEXT)))   { touch(); m.pos[2] += 0.05f; changed = true; }
    const bool scaleUp = kAdd.pressed(held(VK_ADD)) | kOemPlus.pressed(held(VK_OEM_PLUS));           // numpad + or main '='
    const bool scaleDown = kSub.pressed(held(VK_SUBTRACT)) | kOemMinus.pressed(held(VK_OEM_MINUS));  // numpad - or main '-'
    if (scaleUp)   { touch(); m.width *= 1.05f; m.height *= 1.05f; changed = true; }
    if (scaleDown) { touch(); m.width *= 0.95f; m.height *= 0.95f; changed = true; }
    if (kLBracket.pressed(held(VK_OEM_4))) { touch(); m.radius = std::max(0.0f, m.radius - 0.01f); changed = true; }
    if (kRBracket.pressed(held(VK_OEM_6))) { touch(); m.radius += 0.01f; changed = true; }
    if (kComma.pressed(held(VK_OEM_COMMA))) { touch(); m.strength = std::clamp(m.strength + 0.05f, 0.0f, 1.0f); changed = true; }
    if (kDot.pressed(held(VK_OEM_PERIOD)))  { touch(); m.strength = std::clamp(m.strength - 0.05f, 0.0f, 1.0f); changed = true; }
    if (kBackslash.pressed(held(VK_OEM_5))) { touch(); m.shape = m.shape ? 0 : 1; changed = true; }
    if (kF.pressed(held('F'))) {
        touch();
        m.followHead = !m.followHead;
        changed = true;
        hotkey_log_matte(m.followHead ? "follow-head ON" : "follow-head OFF");
    }

    if (kH.pressed(held('H'))) {
        touch();
        m.enabled = !m.enabled;
        changed = true;
        hotkey_log_matte(m.enabled ? "shown" : "hidden");
    }
    if (kR.pressed(held('R')) && views) {
        touch();
        capture_anchor(views);
        m.pos[0] = 0.0f; m.pos[1] = 0.0f; m.pos[2] = -g_cfg.holeDist;
        m.quat = Quat{};
        m.enabled = true;
        changed = true;
        hotkey_log_matte("recentered");
    }
    if (kS.pressed(held('S'))) save_matte_profile();
    if (kL.pressed(held('L'))) {
        push_undo_locked();
        if (!load_matte_profile()) psp::log_printf("[layer] matte profile not found on reload");
        g_endFrameCount.store(0);  // refresh debug readbacks
        return;
    }
    if (kReset.pressed(held(VK_BACK))) {
        // One-key "discard all edits since last save": reload the current profile slot from disk;
        // if there is no saved profile yet, fall back to the single default matte.
        push_undo_locked();
        reset_to_saved_locked(views);
        return;
    }

    if (changed) {
        clamp_matte(m);
        g_matteDirty = true;
        hotkey_log_matte("changed");
    }
}

// ---- small helpers for logging -----------------------------------------------------------

const char* blend_mode_name(XrEnvironmentBlendMode m) {
    switch (m) {
        case XR_ENVIRONMENT_BLEND_MODE_OPAQUE: return "OPAQUE";
        case XR_ENVIRONMENT_BLEND_MODE_ADDITIVE: return "ADDITIVE";
        case XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND: return "ALPHA_BLEND";
        default: return "UNKNOWN";
    }
}

const char* layer_type_name(XrStructureType t) {
    switch (t) {
        case XR_TYPE_COMPOSITION_LAYER_PROJECTION: return "Projection";
        case XR_TYPE_COMPOSITION_LAYER_QUAD: return "Quad";
        case XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR: return "CylinderKHR";
        case XR_TYPE_COMPOSITION_LAYER_EQUIRECT2_KHR: return "Equirect2KHR";
        case XR_TYPE_COMPOSITION_LAYER_CUBE_KHR: return "CubeKHR";
        default: return "Other";
    }
}

const char* dxgi_format_hint(int64_t f) {
    switch (f) {
        case 28: return "R8G8B8A8_UNORM";
        case 29: return "R8G8B8A8_UNORM_SRGB";
        case 87: return "B8G8R8A8_UNORM";
        case 91: return "B8G8R8A8_UNORM_SRGB";
        case 10: return "R16G16B16A16_FLOAT";
        case 11: return "R16G16B16A16_UNORM";
        case 55: return "D32_FLOAT? (depth)";
        default: return "?";
    }
}

void log_end_frame_layers(const XrFrameEndInfo* info) {
    if (!info || !info->layers) return;
    for (uint32_t i = 0; i < info->layerCount; ++i) {
        const XrCompositionLayerBaseHeader* base = info->layers[i];
        if (!base) {
            psp::log_printf("[layer]   layer[%u] = null", i);
            continue;
        }
        if (base->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            const auto* proj = reinterpret_cast<const XrCompositionLayerProjection*>(base);
            psp::log_printf("[layer]   layer[%u] type=Projection flags=0x%llx space=%p views=%u", i,
                            (unsigned long long)proj->layerFlags, (void*)proj->space, proj->viewCount);
            for (uint32_t v = 0; v < proj->viewCount && v < 2; ++v) {
                const XrCompositionLayerProjectionView& pv = proj->views[v];
                psp::log_printf("[layer]     view[%u] swapchain=%p rect=(%d,%d %ux%u) arrayIndex=%u pose=(%.3f,%.3f,%.3f)", v,
                                (void*)pv.subImage.swapchain, pv.subImage.imageRect.offset.x, pv.subImage.imageRect.offset.y,
                                pv.subImage.imageRect.extent.width, pv.subImage.imageRect.extent.height, pv.subImage.imageArrayIndex,
                                pv.pose.position.x, pv.pose.position.y, pv.pose.position.z);
            }
        } else {
            psp::log_printf("[layer]   layer[%u] type=%s (0x%x) flags=0x%llx", i, layer_type_name(base->type), (unsigned)base->type,
                            (unsigned long long)base->layerFlags);
        }
    }
}

// ---- controller editing: action setup + per-frame update ---------------------------------

template <typename T>
bool get_next_fn(XrInstance instance, const char* name, T* out) {
    PFN_xrVoidFunction p = nullptr;
    const XrResult r = g_nextGipa ? g_nextGipa(instance, name, &p) : XR_ERROR_FUNCTION_UNSUPPORTED;
    *out = reinterpret_cast<T>(p);
    return r == XR_SUCCESS && p != nullptr;
}

void reset_edit_state() {
    g_grabHand = -1;
    g_grabMatte = -1;
    g_dragReject = 0;
    g_drawHand = -1;
    g_drawMatte = -1;
    g_polyMatte = -1;
    g_polyHand = -1;
    g_polyCount = 0;
    g_lastSelHand = -1;
    g_tbHover = -1;
    g_tbHoverHand = -1;
    g_tbCursorState = 0;
    g_tbCursorLocal[0] = g_tbCursorLocal[1] = 0.0f;
    g_tbDragHand = -1;
    g_tbDragLocal[0] = g_tbDragLocal[1] = 0.0f;
    g_hoverMatte = -1;
    g_cursorState = 0;
    g_grabLocal[0] = g_grabLocal[1] = 0.0f;
    g_hoverLocal[0] = g_hoverLocal[1] = 0.0f;
    g_prevSelect[0] = g_prevSelect[1] = false;
    g_prevMenu = false;
    g_syncFailing = false;
    g_profileLogged = false;
    g_lastProfile[0] = g_lastProfile[1] = XR_NULL_PATH;
    g_lastPoseActive[0] = g_lastPoseActive[1] = false;
    g_lastSelect[0] = g_lastSelect[1] = -1;
    g_lastSqueeze[0] = g_lastSqueeze[1] = -1;
    g_lastMenu[0] = g_lastMenu[1] = -1;
    g_lastDiagFrame = 0;
}

void teardown_edit_actions() {
    if (g_edit.set != XR_NULL_HANDLE && g_pfnDestroyActionSet) g_pfnDestroyActionSet(g_edit.set);
    g_edit = EditInput{};
    reset_edit_state();
}

void setup_edit_actions(XrInstance instance, XrSession session) {
    teardown_edit_actions();
    if (!g_nextGipa || !instance || !session) return;

    bool ok = true;
    ok &= get_next_fn(instance, "xrCreateActionSet", &g_pfnCreateActionSet);
    ok &= get_next_fn(instance, "xrDestroyActionSet", &g_pfnDestroyActionSet);
    ok &= get_next_fn(instance, "xrCreateAction", &g_pfnCreateAction);
    ok &= get_next_fn(instance, "xrStringToPath", &g_pfnStringToPath);
    ok &= get_next_fn(instance, "xrPathToString", &g_pfnPathToString);
    ok &= get_next_fn(instance, "xrSuggestInteractionProfileBindings", &g_pfnSuggestBindings);
    ok &= get_next_fn(instance, "xrAttachSessionActionSets", &g_pfnAttachActionSets);
    ok &= get_next_fn(instance, "xrSyncActions", &g_pfnSyncActions);
    ok &= get_next_fn(instance, "xrGetActionStateBoolean", &g_pfnGetBool);
    ok &= get_next_fn(instance, "xrGetActionStateVector2f", &g_pfnGetVec2);
    ok &= get_next_fn(instance, "xrGetActionStatePose", &g_pfnGetPose);
    ok &= get_next_fn(instance, "xrCreateActionSpace", &g_pfnCreateActionSpace);
    ok &= get_next_fn(instance, "xrLocateSpace", &g_pfnLocateSpace);
    ok &= get_next_fn(instance, "xrGetCurrentInteractionProfile", &g_pfnGetProfile);
    if (!ok) {
        psp::log_printf("[layer] edit: action API not resolvable through next chain");
        return;
    }

    XrActionSetCreateInfo asci{XR_TYPE_ACTION_SET_CREATE_INFO};
    snprintf(asci.actionSetName, sizeof(asci.actionSetName), "psp_edit");
    snprintf(asci.localizedActionSetName, sizeof(asci.localizedActionSetName), "PSP Matte Edit");
    asci.priority = 0;
    XrResult r = g_pfnCreateActionSet(instance, &asci, &g_edit.set);
    if (XR_FAILED(r)) {
        psp::log_printf("[layer] edit: xrCreateActionSet failed %d", (int)r);
        g_edit = EditInput{};
        return;
    }
    g_pfnStringToPath(instance, "/user/hand/left", &g_edit.hand[0]);
    g_pfnStringToPath(instance, "/user/hand/right", &g_edit.hand[1]);

    auto make_action = [&](const char* name, const char* loc, XrActionType type, XrAction* out) -> bool {
        XrActionCreateInfo aci{XR_TYPE_ACTION_CREATE_INFO};
        snprintf(aci.actionName, sizeof(aci.actionName), "%s", name);
        snprintf(aci.localizedActionName, sizeof(aci.localizedActionName), "%s", loc);
        aci.actionType = type;
        aci.countSubactionPaths = 2;
        aci.subactionPaths = g_edit.hand;
        const XrResult rr = g_pfnCreateAction(g_edit.set, &aci, out);
        return XR_SUCCEEDED(rr);
    };
    if (!make_action("aim", "Aim", XR_ACTION_TYPE_POSE_INPUT, &g_edit.aim) ||
        !make_action("select", "Select", XR_ACTION_TYPE_BOOLEAN_INPUT, &g_edit.select) ||
        !make_action("squeeze", "Squeeze", XR_ACTION_TYPE_BOOLEAN_INPUT, &g_edit.squeeze) ||
        !make_action("stick", "Stick", XR_ACTION_TYPE_VECTOR2F_INPUT, &g_edit.stick) ||
        !make_action("menu", "Menu", XR_ACTION_TYPE_BOOLEAN_INPUT, &g_edit.menu)) {
        psp::log_printf("[layer] edit: xrCreateAction failed");
        teardown_edit_actions();
        return;
    }

    auto path = [&](const char* p) -> XrPath {
        XrPath r = XR_NULL_PATH;
        g_pfnStringToPath(instance, p, &r);
        return r;
    };
    struct Bind { XrAction action; const char* path; };
    char firstRejectedProfile[128] = {};
    int firstRejectedResult = 0;
    auto suggest = [&](const char* profile, std::initializer_list<Bind> binds) {
        std::vector<XrActionSuggestedBinding> v;
        v.reserve(binds.size());
        for (const auto& b : binds) v.push_back({b.action, path(b.path)});
        XrInteractionProfileSuggestedBinding ip{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        XrPath profPath = XR_NULL_PATH;
        const XrResult pr = g_pfnStringToPath(instance, profile, &profPath);
        ip.interactionProfile = profPath;
        ip.countSuggestedBindings = (uint32_t)v.size();
        ip.suggestedBindings = v.data();
        const XrResult rr = g_pfnSuggestBindings(instance, &ip);
        if (XR_SUCCEEDED(rr) || std::strcmp(profile, "/interaction_profiles/khr/simple_controller") == 0) {
            psp::log_printf("[layer] edit: suggest bindings %s -> path(result=%d path=%llu) suggest=%d (%zu bindings)", profile, (int)pr,
                            (unsigned long long)profPath, (int)rr, v.size());
        } else if (firstRejectedProfile[0] == '\0') {
            std::strncpy(firstRejectedProfile, profile, sizeof(firstRejectedProfile) - 1);
            firstRejectedResult = (int)rr;
        }
    };
    const char* bdProfiles[] = {"/interaction_profiles/bytedance/pico4_controller",
                                "/interaction_profiles/bytedance/pico4s_controller",
                                "/interaction_profiles/bytedance/pico_g3_controller",
                                "/interaction_profiles/bytedance/pico_general_controller_bd",
                                "/interaction_profiles/bytedance/pico_neo3_controller"};
    for (const char* prof : bdProfiles) {
        suggest(prof, {{g_edit.aim, "/user/hand/left/input/aim/pose"},
                       {g_edit.aim, "/user/hand/right/input/aim/pose"},
                       {g_edit.select, "/user/hand/left/input/trigger/click"},
                       {g_edit.select, "/user/hand/right/input/trigger/click"},
                       {g_edit.squeeze, "/user/hand/left/input/squeeze/click"},
                       {g_edit.squeeze, "/user/hand/right/input/squeeze/click"},
                       {g_edit.stick, "/user/hand/left/input/thumbstick"},
                       {g_edit.stick, "/user/hand/right/input/thumbstick"},
                       {g_edit.menu, "/user/hand/left/input/menu/click"},
                       {g_edit.menu, "/user/hand/right/input/menu/click"}});
    }
    // Virtual Desktop / VDXR with Meta Quest Touch controllers: VDXR always maps Touch (Quest 1-3,
    // 3S, Pro) to /interaction_profiles/oculus/touch_controller (VDXR action.cpp rebindControllerActions).
    {
        const char* touchProfiles[] = {"/interaction_profiles/oculus/touch_controller",
                                       "/interaction_profiles/meta/touch_plus_controller",
                                       "/interaction_profiles/meta/touch_controller_quest_2",
                                       "/interaction_profiles/meta/touch_pro_controller"};
        for (const char* prof : touchProfiles) {
            suggest(prof, {{g_edit.aim, "/user/hand/left/input/aim/pose"},
                           {g_edit.aim, "/user/hand/right/input/aim/pose"},
                           {g_edit.select, "/user/hand/left/input/trigger/value"},
                           {g_edit.select, "/user/hand/right/input/trigger/value"},
                           {g_edit.squeeze, "/user/hand/left/input/squeeze/click"},
                           {g_edit.squeeze, "/user/hand/right/input/squeeze/click"},
                           {g_edit.stick, "/user/hand/left/input/thumbstick"},
                           {g_edit.stick, "/user/hand/right/input/thumbstick"},
                           {g_edit.menu, "/user/hand/left/input/menu/click"}});
        }
    }
    if (firstRejectedProfile[0] != '\0') {
        psp::log_printf("[layer] edit: some interaction profiles rejected by runtime (e.g. %s -> %d)", firstRejectedProfile,
                        firstRejectedResult);
    }
    suggest("/interaction_profiles/khr/simple_controller",
            {{g_edit.aim, "/user/hand/left/input/aim/pose"},
             {g_edit.aim, "/user/hand/right/input/aim/pose"},
             {g_edit.select, "/user/hand/left/input/select/click"},
             {g_edit.select, "/user/hand/right/input/select/click"}});

    for (int h = 0; h < 2; ++h) {
        XrActionSpaceCreateInfo sci{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        sci.action = g_edit.aim;
        sci.subactionPath = g_edit.hand[h];
        sci.poseInActionSpace.orientation.w = 1.0f;
        const XrResult rr = g_pfnCreateActionSpace(session, &sci, &g_edit.aimSpace[h]);
        if (XR_FAILED(rr)) psp::log_printf("[layer] edit: xrCreateActionSpace(%d) failed %d", h, (int)rr);
    }

    XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attach.countActionSets = 1;
    attach.actionSets = &g_edit.set;
    r = g_pfnAttachActionSets(session, &attach);
    g_edit.ready = XR_SUCCEEDED(r);
    psp::log_printf("[layer] edit: xrAttachSessionActionSets -> result=%d ready=%d", (int)r, (int)g_edit.ready);
    if (!g_edit.ready) teardown_edit_actions();
}

// Runs once per xrEndFrame (target app, g_mutex held): syncs our action set, locates both
// controller aim rays relative to the projection space, ray-casts every enabled matte and
// applies grab / scale / depth / hide edits. Also sets g_cursorState / g_hoverLocal /
// g_hoverMatte for the visible UI pass (outline + cursor on the hovered matte).
void update_controller_edit_locked(XrInstance instance, XrSession session, const XrCompositionLayerProjection* proj, XrTime displayTime,
                                   uint64_t frameNo) {
    if (!g_edit.ready || !proj || !proj->views || proj->viewCount != 2 || !g_anchorValid || g_matteCount <= 0) {
        g_cursorState = 0;
        g_hoverMatte = -1;
        return;
    }
    XrActiveActionSet aas{g_edit.set, XR_NULL_PATH};
    XrActionsSyncInfo si{XR_TYPE_ACTIONS_SYNC_INFO};
    si.countActiveActionSets = 1;
    si.activeActionSets = &aas;
    const XrResult sr = g_pfnSyncActions(session, &si);
    if (XR_FAILED(sr)) {
        if (!g_syncFailing && frameNo > 60) {
            psp::log_printf("[layer] edit: xrSyncActions failed %d (ignored until it recovers)", (int)sr);
            g_syncFailing = true;
        }
        g_cursorState = 0;
        return;
    }
    if (g_syncFailing) psp::log_printf("[layer] edit: xrSyncActions recovered");

    if (g_pfnGetProfile && g_pfnPathToString) {
        for (int h = 0; h < 2; ++h) {
            XrInteractionProfileState ips{XR_TYPE_INTERACTION_PROFILE_STATE};
            if (XR_SUCCEEDED(g_pfnGetProfile(session, g_edit.hand[h], &ips)) && ips.interactionProfile != g_lastProfile[h]) {
                g_lastProfile[h] = ips.interactionProfile;
                char pbuf[XR_MAX_PATH_LENGTH] = {};
                uint32_t plen = 0;
                if (ips.interactionProfile != XR_NULL_PATH &&
                    XR_SUCCEEDED(g_pfnPathToString(instance, ips.interactionProfile, sizeof(pbuf), &plen, pbuf))) {
                    psp::log_printf("[layer] edit: current interaction profile hand[%d] = %s (frame %llu)", h, pbuf, (unsigned long long)frameNo);
                } else {
                    psp::log_printf("[layer] edit: current interaction profile hand[%d] = (none) (frame %llu)", h, (unsigned long long)frameNo);
                }
            }
        }
    }

    struct HandRay {
        bool valid = false, sel = false, menu = false;
        float ro[3] = {0, 0, 0}, rd[3] = {0, 0, 0}, stick[2] = {0, 0};
    };
    HandRay hand[2];
    const Quat qaInv = q_conj(g_anchorQuat);
    for (int h = 0; h < 2; ++h) {
        HandRay& hr = hand[h];
        XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
        gi.action = g_edit.aim;
        gi.subactionPath = g_edit.hand[h];
        XrActionStatePose ps{XR_TYPE_ACTION_STATE_POSE};
        if (XR_SUCCEEDED(g_pfnGetPose(session, &gi, &ps)) && ps.isActive && g_edit.aimSpace[h] != XR_NULL_HANDLE) {
            XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
            const XrSpaceLocationFlags need = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
            if (XR_SUCCEEDED(g_pfnLocateSpace(g_edit.aimSpace[h], proj->space, displayTime, &loc)) && (loc.locationFlags & need) == need) {
                hr.valid = true;
                const float rel[3] = {loc.pose.position.x - g_anchorPos[0], loc.pose.position.y - g_anchorPos[1],
                                      loc.pose.position.z - g_anchorPos[2]};
                q_rotate(qaInv, rel, hr.ro);
                const Quat qh = quat_from_xr(loc.pose.orientation);
                const float fwd0[3] = {0, 0, -1};
                float fw[3];
                q_rotate(qh, fwd0, fw);
                q_rotate(qaInv, fw, hr.rd);
            }
        }
        if (hr.valid != g_lastPoseActive[h]) {
            psp::log_printf("[layer] edit: hand[%d] aim valid=%d (frame %llu)", h, (int)hr.valid, (unsigned long long)frameNo);
            g_lastPoseActive[h] = hr.valid;
        }
        gi.action = g_edit.select;
        XrActionStateBoolean bs{XR_TYPE_ACTION_STATE_BOOLEAN};
        int selNow = -1;
        if (XR_SUCCEEDED(g_pfnGetBool(session, &gi, &bs))) {
            hr.sel = bs.isActive && bs.currentState;
            selNow = hr.sel ? 1 : 0;
            if (bs.changedSinceLastSync || selNow != g_lastSelect[h]) {
                psp::log_printf("[layer] edit: hand[%d] select isActive=%d current=%d changed=%d (frame %llu)", h, (int)bs.isActive,
                                (int)bs.currentState, (int)bs.changedSinceLastSync, (unsigned long long)frameNo);
            }
        }
        if (selNow != g_lastSelect[h]) g_lastSelect[h] = selNow;
        gi.action = g_edit.squeeze;
        XrActionStateBoolean bq{XR_TYPE_ACTION_STATE_BOOLEAN};
        int sqNow = -1;
        if (XR_SUCCEEDED(g_pfnGetBool(session, &gi, &bq))) {
            sqNow = (bq.isActive && bq.currentState) ? 1 : 0;
            if (bq.changedSinceLastSync || sqNow != g_lastSqueeze[h]) {
                psp::log_printf("[layer] edit: hand[%d] squeeze isActive=%d current=%d changed=%d (frame %llu)", h, (int)bq.isActive,
                                (int)bq.currentState, (int)bq.changedSinceLastSync, (unsigned long long)frameNo);
            }
        }
        if (sqNow != g_lastSqueeze[h]) g_lastSqueeze[h] = sqNow;
        gi.action = g_edit.menu;
        XrActionStateBoolean bm{XR_TYPE_ACTION_STATE_BOOLEAN};
        if (XR_SUCCEEDED(g_pfnGetBool(session, &gi, &bm))) {
            hr.menu = bm.isActive && bm.currentState;
            const int mnNow = hr.menu ? 1 : 0;
            if (bm.changedSinceLastSync || mnNow != g_lastMenu[h]) {
                psp::log_printf("[layer] edit: hand[%d] menu isActive=%d current=%d changed=%d (frame %llu)", h, (int)bm.isActive,
                                (int)bm.currentState, (int)bm.changedSinceLastSync, (unsigned long long)frameNo);
            }
            if (mnNow != g_lastMenu[h]) g_lastMenu[h] = mnNow;
        }
        gi.action = g_edit.stick;
        XrActionStateVector2f sv{XR_TYPE_ACTION_STATE_VECTOR2F};
        if (XR_SUCCEEDED(g_pfnGetVec2(session, &gi, &sv))) {
            hr.stick[0] = sv.currentState.x;
            hr.stick[1] = sv.currentState.y;
        }
    }

    // remember which hand last pressed select (polygon cursor fallback before the first point)
    for (int h = 0; h < 2; ++h) {
        if (hand[h].sel && !g_prevSelect[h]) g_lastSelHand = h;
    }

    // ---- toolbar hit test (edit mode) ----
    // A ray that hits the toolbar panel interacts with its buttons only (no matte grab behind it).
    int tbHoverHand = -1, tbHoverBtn = -1;
    bool handOnToolbar[2] = {false, false};
    float tbLocal[2][2] = {{0, 0}, {0, 0}};
    int tbClicked[2] = {0, 0};
    if (g_toolbarVisible) {
        for (int h = 0; h < 2; ++h) {
            if (!hand[h].valid) continue;
            float lx = 0, ly = 0;
            if (toolbar_hit_local(hand[h].ro, hand[h].rd, &lx, &ly)) {
                handOnToolbar[h] = true;
                tbLocal[h][0] = lx;
                tbLocal[h][1] = ly;
                const int b = toolbar_button_at_local(lx, ly);
                if (b >= 0 && (tbHoverHand < 0 || hand[h].sel)) {
                    tbHoverHand = h;
                    tbHoverBtn = b;
                }
            }
        }
        g_tbHover = tbHoverBtn;
        // cyan pointer dot on the panel: prefer the hand that is pressing select, else any hand on the panel
        int tbCursorHand = -1;
        for (int pass = 0; pass < 2 && tbCursorHand < 0; ++pass) {
            for (int h = 0; h < 2; ++h) {
                if (handOnToolbar[h] && (pass == 1 || hand[h].sel)) {
                    tbCursorHand = h;
                    break;
                }
            }
        }
        if (tbCursorHand >= 0) {
            g_tbCursorState = 1;
            g_tbCursorLocal[0] = tbLocal[tbCursorHand][0];
            g_tbCursorLocal[1] = tbLocal[tbCursorHand][1];
        } else {
            g_tbCursorState = 0;
        }
        // title-bar drag: grab the header strip (not on a header button) with the trigger to move the toolbar
        const float headerBottomM = kTbHalfH - 60.0f * kTbPxToM;
        if (g_tbDragHand >= 0) {
            const int dh = g_tbDragHand;
            if (!hand[dh].sel || !handOnToolbar[dh] || !hand[dh].valid) {
                psp::log_printf("[layer] toolbar: drag end pos=(%.3f,%.3f,%.3f)", g_toolbarPos[0], g_toolbarPos[1], g_toolbarPos[2]);
                g_tbDragHand = -1;
            } else if (hand[dh].rd[2] < -1e-5f) {
                const float t = (g_toolbarPos[2] - hand[dh].ro[2]) / hand[dh].rd[2];
                if (t > 0.0f) {
                    const float Hx = hand[dh].ro[0] + hand[dh].rd[0] * t, Hy = hand[dh].ro[1] + hand[dh].rd[1] * t;
                    const float nx = std::clamp(Hx - g_tbDragLocal[0], -1.6f, 1.6f);
                    const float ny = std::clamp(Hy - g_tbDragLocal[1], -1.0f, 1.0f);
                    if (fabsf(nx - g_toolbarPos[0]) + fabsf(ny - g_toolbarPos[1]) > 1e-5f) {
                        g_toolbarPos[0] = nx;
                        g_toolbarPos[1] = ny;
                    }
                }
            }
            tbClicked[dh] = 1;  // suppress button clicks while dragging
        } else if (tbHoverBtn < 0) {
            for (int h = 0; h < 2; ++h) {
                if (handOnToolbar[h] && hand[h].sel && !g_prevSelect[h] && tbLocal[h][1] > headerBottomM) {
                    g_tbDragHand = h;
                    g_tbDragLocal[0] = tbLocal[h][0];
                    g_tbDragLocal[1] = tbLocal[h][1];
                    tbClicked[h] = 1;  // this press is a drag, not a click
                    psp::log_printf("[layer] toolbar: drag start hand=%d at local (%.3f,%.3f) from pos (%.3f,%.3f,%.3f)", h, g_tbDragLocal[0],
                                    g_tbDragLocal[1], g_toolbarPos[0], g_toolbarPos[1], g_toolbarPos[2]);
                    break;
                }
            }
        }
        if (tbHoverHand >= 0 && tbHoverBtn >= 0 && hand[tbHoverHand].sel && !g_prevSelect[tbHoverHand] && g_tbDragHand < 0) {
            tbClicked[tbHoverHand] = 1;
            psp::log_printf("[layer] toolbar: click button=%d by hand=%d (frame %llu)", tbHoverBtn, tbHoverHand, (unsigned long long)frameNo);
            toolbar_execute_locked(tbHoverBtn, proj->views);
            if (g_matteCount <= 0) {
                g_cursorState = 0;
                g_hoverMatte = -1;
                return;
            }
        }
    } else {
        g_tbHover = -1;
        g_tbCursorState = 0;
        g_tbDragHand = -1;
    }

    // menu button: finish the polygon while drawing, otherwise hide / show the active matte
    const bool menuNow = hand[0].menu || hand[1].menu;
    if (menuNow && !g_prevMenu) {
        if (g_polyMode) {
            finish_poly_locked();
            psp::log_printf("[layer] edit: poly finished via menu button");
        } else {
            Matte& am = g_mattes[std::clamp(g_activeMatte, 0, g_matteCount - 1)];
            am.enabled = !am.enabled;
            g_matteDirty = true;
            hotkey_log_matte(am.enabled ? "shown (controller menu)" : "hidden (controller menu)");
        }
    }
    g_prevMenu = menuNow;

    // Ray-cast both hands against every enabled matte; keep the closest hit within bounds + margin.
    const float margin = 0.06f;
    struct Hit {
        bool ok = false;
        int matte = -1;
        float t = 0.0f, hl[2] = {0, 0};
    } hits[2];
    const float ex[3] = {1, 0, 0}, ey[3] = {0, 1, 0}, ez[3] = {0, 0, 1};
    for (int h = 0; h < 2; ++h) {
        if (!hand[h].valid || handOnToolbar[h] || g_drawMode) continue;
        for (int k = 0; k < g_matteCount; ++k) {
            const Matte& m = g_mattes[k];
            if (!m.enabled) continue;
            float cA[3];
            Quat qA;
            matte_anchor_pose(m, cA, &qA);
            float right[3], up[3], nrm[3];
            q_rotate(qA, ex, right);
            q_rotate(qA, ey, up);
            q_rotate(qA, ez, nrm);
            const float denom = hand[h].rd[0] * nrm[0] + hand[h].rd[1] * nrm[1] + hand[h].rd[2] * nrm[2];
            if (denom >= -1e-5f) continue;
            const float dv[3] = {cA[0] - hand[h].ro[0], cA[1] - hand[h].ro[1], cA[2] - hand[h].ro[2]};
            const float t = (dv[0] * nrm[0] + dv[1] * nrm[1] + dv[2] * nrm[2]) / denom;
            if (t <= 0.0f) continue;
            const float H[3] = {hand[h].ro[0] + hand[h].rd[0] * t, hand[h].ro[1] + hand[h].rd[1] * t, hand[h].ro[2] + hand[h].rd[2] * t};
            const float d3[3] = {H[0] - cA[0], H[1] - cA[1], H[2] - cA[2]};
            const float hl[2] = {d3[0] * right[0] + d3[1] * right[1] + d3[2] * right[2],
                                 d3[0] * up[0] + d3[1] * up[1] + d3[2] * up[2]};
            if (fabsf(hl[0]) > m.width * 0.5f + margin || fabsf(hl[1]) > m.height * 0.5f + margin) continue;
            if (!hits[h].ok || t < hits[h].t) {
                hits[h].ok = true;
                hits[h].matte = k;
                hits[h].t = t;
                hits[h].hl[0] = hl[0];
                hits[h].hl[1] = hl[1];
            }
        }
    }

    // ---- drag-to-draw rectangle mode (armed from the toolbar; one-shot) ----
    // The rectangle is drawn on the fronto-parallel anchor plane at z = -holeDist (1 m by default):
    // press the trigger at one corner, drag, release at the opposite corner.
    bool drawHandled = false;
    if (g_drawMode) {
        const float planeZ = -g_cfg.holeDist;
        for (int h = 0; h < 2 && !drawHandled; ++h) {
            if (handOnToolbar[h] || !hand[h].valid) continue;
            float px = 0, py = 0;
            bool planeHit = false;
            if (hand[h].rd[2] < -1e-5f) {
                const float t = (planeZ - hand[h].ro[2]) / hand[h].rd[2];
                if (t > 0.0f) {
                    px = hand[h].ro[0] + hand[h].rd[0] * t;
                    py = hand[h].ro[1] + hand[h].rd[1] * t;
                    planeHit = true;
                }
            }
            if (g_drawHand < 0) {
                if (planeHit && hand[h].sel && !g_prevSelect[h]) {
                    if (g_matteCount < kMaxMattes) {
                        push_undo_locked();
                        const int src = std::clamp(g_activeMatte, 0, g_matteCount - 1);
                        Matte m;
                        m.enabled = true;
                        m.pos[0] = px; m.pos[1] = py; m.pos[2] = planeZ;
                        m.width = 0.03f; m.height = 0.03f;
                        m.radius = 0.02f; m.feather = 0.015f;
                        m.strength = g_mattes[src].strength;
                        m.shape = 0;
                        g_mattes[g_matteCount] = m;
                        g_activeMatte = g_matteCount;
                        g_matteCount++;
                        g_drawMatte = g_activeMatte;
                        g_drawHand = h;
                        g_drawStart[0] = px; g_drawStart[1] = py;
                        g_matteDirty = true;
                        psp::log_printf("[layer] edit: draw start hand=%d matte=%d at (%.3f,%.3f,%.3f)", h, g_drawMatte, px, py, planeZ);
                    } else {
                        psp::log_printf("[layer] edit: draw refused, matte limit %d", kMaxMattes);
                        g_drawMode = false;
                    }
                    drawHandled = true;
                }
            } else if (g_drawHand == h) {
                drawHandled = true;
                Matte& dm = g_mattes[g_drawMatte];
                if (planeHit && hand[h].sel) {
                    const float ax = g_drawStart[0], ay = g_drawStart[1];
                    dm.pos[0] = 0.5f * (ax + px); dm.pos[1] = 0.5f * (ay + py); dm.pos[2] = planeZ;
                    dm.width = std::max(0.03f, fabsf(px - ax));
                    dm.height = std::max(0.03f, fabsf(py - ay));
                }
                if (!hand[h].sel) {
                    if (dm.width < 0.05f || dm.height < 0.05f) {
                        for (int i = g_drawMatte; i < g_matteCount - 1; ++i) g_mattes[i] = g_mattes[i + 1];
                        g_matteCount--;
                        g_activeMatte = std::clamp(g_drawMatte, 0, std::max(0, g_matteCount - 1));
                        psp::log_printf("[layer] edit: draw cancelled (too small) hand=%d", h);
                    } else {
                        clamp_matte(dm);
                        g_matteDirty = true;
                        hotkey_log_matte("drawn");
                        psp::log_printf("[layer] edit: draw done hand=%d matte=%d pos=(%.3f,%.3f,%.3f) size=%.3fx%.3f", h, g_drawMatte, dm.pos[0],
                                        dm.pos[1], dm.pos[2], dm.width, dm.height);
                    }
                    g_drawHand = -1;
                    g_drawMatte = -1;
                    g_drawMode = false;  // one-shot: re-arm from the toolbar
                }
            }
        }
    }

    // ---- polygon draw mode (armed from the toolbar; one-shot) ----
    // Trigger clicks place points on the drawing plane (z = -holeDist); the polygon is closed by
    // clicking near the first point (>= 3 points) or pressing the menu button. A visible cursor,
    // the placed points and the wire between them are drawn on the plane (shader pass 1).
    bool polyHandled = g_polyMode;
    if (g_polyMode) {
        const float planeZ = -g_cfg.holeDist;
        float planeX[2] = {0, 0}, planeY[2] = {0, 0};
        bool planeHit[2] = {false, false};
        for (int h = 0; h < 2; ++h) {
            if (!hand[h].valid || handOnToolbar[h] || hand[h].rd[2] >= -1e-5f) continue;
            const float t = (planeZ - hand[h].ro[2]) / hand[h].rd[2];
            if (t > 0.0f) {
                planeX[h] = hand[h].ro[0] + hand[h].rd[0] * t;
                planeY[h] = hand[h].ro[1] + hand[h].rd[1] * t;
                planeHit[h] = true;
            }
        }
        // Cursor on the drawing plane. Once the first point is placed the drawing hand is locked
        // (g_polyHand): releasing the trigger must NOT make the cursor/wire jump to the other
        // controller's ray-plane hit point. Before the first point prefer the hand pressing select,
        // then the hand that last pressed select, then the first hand that hits the plane.
        g_polyCursorValid = false;
        if (g_polyMatte >= 0 && g_polyHand >= 0) {
            if (planeHit[g_polyHand]) {
                g_polyCursor[0] = planeX[g_polyHand];
                g_polyCursor[1] = planeY[g_polyHand];
                g_polyCursorValid = true;
            }
        } else {
            int ch = -1;
            for (int h = 0; h < 2; ++h) {
                if (planeHit[h] && hand[h].sel) { ch = h; break; }
            }
            if (ch < 0 && g_lastSelHand >= 0 && planeHit[g_lastSelHand]) ch = g_lastSelHand;
            if (ch < 0) {
                for (int h = 0; h < 2; ++h) {
                    if (planeHit[h]) { ch = h; break; }
                }
            }
            if (ch >= 0) {
                g_polyCursor[0] = planeX[ch];
                g_polyCursor[1] = planeY[ch];
                g_polyCursorValid = true;
            }
        }
        bool polyClickHandled = false;
        for (int h = 0; h < 2 && !polyClickHandled && g_polyCount < kMaxPolyPts; ++h) {
            if (g_polyMatte >= 0 && h != g_polyHand) continue;  // points come from the locked drawing hand only
            if (!planeHit[h] || !hand[h].sel || g_prevSelect[h]) continue;
            const float px = planeX[h], py = planeY[h];
            polyClickHandled = true;
            if (g_polyMatte < 0) {
                if (g_matteCount < kMaxMattes) {
                    push_undo_locked();
                    const int src = std::clamp(g_activeMatte, 0, g_matteCount - 1);
                    Matte m;
                    m.enabled = true;
                    m.shape = 0;
                    m.pos[0] = px; m.pos[1] = py; m.pos[2] = planeZ;
                    m.width = 0.06f; m.height = 0.06f; m.radius = 0.01f;
                    m.feather = 0.015f;
                    m.strength = g_mattes[src].strength;
                    g_mattes[g_matteCount] = m;
                    g_activeMatte = g_matteCount;
                    g_matteCount++;
                    g_polyMatte = g_activeMatte;
                    g_polyHand = h;
                    g_polyCount = 1;
                    g_polyPts[0][0] = px; g_polyPts[0][1] = py;
                    g_matteDirty = true;
                    psp::log_printf("[layer] edit: poly first point matte=%d at (%.3f,%.3f,%.3f)", g_polyMatte, px, py, planeZ);
                } else {
                    psp::log_printf("[layer] edit: poly refused, matte limit %d", kMaxMattes);
                    g_polyMode = false;
                }
            } else {
                const float dx0 = px - g_polyPts[0][0], dy0 = py - g_polyPts[0][1];
                const float dFirst = std::sqrt(dx0 * dx0 + dy0 * dy0);
                const float lx = px - g_polyPts[g_polyCount - 1][0], ly = py - g_polyPts[g_polyCount - 1][1];
                const float dLast = std::sqrt(lx * lx + ly * ly);
                if (g_polyCount >= 3 && dFirst < 0.06f) {
                    finish_poly_locked();  // close on the first point
                } else if (dLast > 0.012f) {
                    g_polyPts[g_polyCount][0] = px; g_polyPts[g_polyCount][1] = py;
                    g_polyCount++;
                    update_poly_matte_locked(g_polyMatte);
                    g_matteDirty = true;
                    psp::log_printf("[layer] edit: poly point %d at (%.3f,%.3f)", g_polyCount, px, py);
                    if (g_polyCount >= kMaxPolyPts) finish_poly_locked();  // reached the point limit -> close
                }
            }
        }
    } else {
        g_polyCursorValid = false;
    }

    // hover hand (prefer a hand that is pressing select)
    int hoverHand = -1;
    if (g_drawMode || g_polyMode) hoverHand = -1;
    for (int pass = 0; pass < 2 && hoverHand < 0 && !g_drawMode && !g_polyMode; ++pass) {
        for (int h = 0; h < 2; ++h) {
            if (hits[h].ok && (pass == 1 || hand[h].sel)) {
                hoverHand = h;
                break;
            }
        }
    }

    bool changed = false;
    // end grab when the selecting hand releases / loses tracking
    if (g_grabHand >= 0 && (!hand[g_grabHand].sel || !hand[g_grabHand].valid)) {
        if (g_grabMatte >= 0 && g_grabMatte < g_matteCount) {
            const Matte& gm = g_mattes[g_grabMatte];
            psp::log_printf("[layer] edit: grab end hand=%d matte=%d pos=(%.3f,%.3f,%.3f) size=%.3fx%.3f", g_grabHand, g_grabMatte, gm.pos[0],
                            gm.pos[1], gm.pos[2], gm.width, gm.height);
        }
        g_grabHand = -1;
        g_grabMatte = -1;
    }
    // start grab on select rising edge while the ray hits a matte
    for (int h = 0; h < 2; ++h) {
        if (!drawHandled && !polyHandled && !g_drawMode && !g_polyMode && !handOnToolbar[h] && hand[h].sel && !g_prevSelect[h] &&
            g_grabHand < 0 && hits[h].ok) {
            push_undo_locked();
            g_grabHand = h;
            g_grabMatte = hits[h].matte;
            g_grabLocal[0] = hits[h].hl[0];
            g_grabLocal[1] = hits[h].hl[1];
            g_activeMatte = g_grabMatte;
            const Matte& gm = g_mattes[g_grabMatte];
            psp::log_printf("[layer] edit: grab start hand=%d matte=%d local=(%.3f,%.3f) pos=(%.3f,%.3f,%.3f) size=%.3fx%.3f", h, g_grabMatte,
                            g_grabLocal[0], g_grabLocal[1], gm.pos[0], gm.pos[1], gm.pos[2], gm.width, gm.height);
        }
        g_prevSelect[h] = hand[h].sel;
    }
    // drag / scale / depth on the grabbed matte
    bool grabAborted = false;
    if (!drawHandled && !g_polyMode && g_grabHand >= 0 && g_grabMatte >= 0 && g_grabMatte < g_matteCount) {
        Matte& m = g_mattes[g_grabMatte];
        float cA[3];
        Quat qA;
        matte_anchor_pose(m, cA, &qA);
        float right[3], up[3], nrm[3];
        q_rotate(qA, ex, right);
        q_rotate(qA, ey, up);
        q_rotate(qA, ez, nrm);
        const Quat qhConj = q_conj(g_headQuatA);
        if (hits[g_grabHand].ok) {
            const Hit& hit = hits[g_grabHand];
            const float H[3] = {cA[0] + right[0] * hit.hl[0] + up[0] * hit.hl[1], cA[1] + right[1] * hit.hl[0] + up[1] * hit.hl[1],
                                cA[2] + right[2] * hit.hl[0] + up[2] * hit.hl[1]};
            float np[3];
            for (int k = 0; k < 3; ++k) np[k] = H[k] - right[k] * g_grabLocal[0] - up[k] * g_grabLocal[1];
            // convert the proposed anchor-frame centre into the matte's own frame and clamp there
            float rel[3] = {0, 0, 0};
            if (m.followHead) {
                const float d0[3] = {np[0] - g_headPosA[0], np[1] - g_headPosA[1], np[2] - g_headPosA[2]};
                q_rotate(qhConj, d0, rel);
                rel[0] = std::clamp(rel[0], -3.0f, 3.0f);
                rel[1] = std::clamp(rel[1], -2.0f, 2.0f);
                rel[2] = std::clamp(rel[2], -4.0f, -0.15f);
                float rw[3];
                q_rotate(g_headQuatA, rel, rw);
                np[0] = g_headPosA[0] + rw[0];
                np[1] = g_headPosA[1] + rw[1];
                np[2] = g_headPosA[2] + rw[2];
            } else {
                rel[0] = std::clamp(np[0], -4.0f, 4.0f);  // sanity bounds: a matte can never leave this box
                rel[1] = std::clamp(np[1], -3.0f, 3.0f);
                rel[2] = std::clamp(np[2], -5.0f, -0.15f);
                np[0] = rel[0];
                np[1] = rel[1];
                np[2] = rel[2];
            }
            const float dx = np[0] - cA[0], dy = np[1] - cA[1], dz = np[2] - cA[2];
            const float jump = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (jump > 0.25f) {
                // Controller tracking glitch (pose jump): never let the matte teleport across the room.
                if (g_dragReject == 0) {
                    psp::log_printf("[layer] edit: drag jump rejected (%.2f m in one frame) hand=%d matte=%d", jump, g_grabHand, g_grabMatte);
                }
                if (++g_dragReject > 20) {
                    psp::log_printf("[layer] edit: grab aborted (tracking unstable for %d frames) hand=%d matte=%d", g_dragReject, g_grabHand,
                                    g_grabMatte);
                    g_grabHand = -1;
                    g_grabMatte = -1;
                    g_dragReject = 0;
                    grabAborted = true;
                }
            } else {
                g_dragReject = 0;
                if (jump > 1e-4f) {
                    m.pos[0] = rel[0]; m.pos[1] = rel[1]; m.pos[2] = rel[2];
                    changed = true;
                }
            }
        }
        const HandRay& hr = (g_grabHand >= 0) ? hand[g_grabHand] : hand[0];
        if (!grabAborted && g_grabHand >= 0 && hr.valid) {
            const float sy = std::clamp(hr.stick[1], -1.0f, 1.0f), sx = std::clamp(hr.stick[0], -1.0f, 1.0f);
            if (fabsf(sy) > 0.15f) {
                const float f = 1.0f + 0.008f * sy;
                m.width = std::clamp(m.width * f, 0.02f, 10.0f);
                m.height = std::clamp(m.height * f, 0.02f, 10.0f);
                changed = true;
            }
            if (fabsf(sx) > 0.15f) {
                float step[3];
                if (m.followHead) {
                    q_rotate(qhConj, nrm, step);  // push along the normal, expressed in the head frame
                } else {
                    step[0] = nrm[0]; step[1] = nrm[1]; step[2] = nrm[2];
                }
                for (int k = 0; k < 3; ++k) m.pos[k] += step[k] * (0.004f * sx);
                m.pos[2] = std::min(m.pos[2], -0.15f);
                changed = true;
            }
        }
    }
    if (changed) {
        g_matteDirty = true;
        if (frameNo % 45 == 0) hotkey_log_matte("controller edit");
    }

    // visible cursor state (matte-local, on the hovered / grabbed matte)
    if (g_grabHand >= 0) {
        g_cursorState = 2;
        g_hoverMatte = g_grabMatte;
        g_hoverLocal[0] = g_grabLocal[0];
        g_hoverLocal[1] = g_grabLocal[1];
    } else if (hoverHand >= 0) {
        g_cursorState = 1;
        g_hoverMatte = hits[hoverHand].matte;
        g_hoverLocal[0] = hits[hoverHand].hl[0];
        g_hoverLocal[1] = hits[hoverHand].hl[1];
    } else {
        g_cursorState = 0;
        g_hoverMatte = -1;
    }

    if (frameNo - g_lastDiagFrame >= 300) {
        g_lastDiagFrame = frameNo;
        const int a = std::clamp(g_activeMatte, 0, g_matteCount - 1);
        const Matte& am = g_mattes[a];
        psp::log_printf("[layer] edit diag: hand0 valid=%d hit=%d sel=%d stick=(%.2f,%.2f) | hand1 valid=%d hit=%d sel=%d stick=(%.2f,%.2f) | "
                        "cursor=%d grabHand=%d grabMatte=%d hoverMatte=%d | active=%d/%d pos=(%.3f,%.3f,%.3f) size=%.3fx%.3f en=%d | tb=%d hover=%d draw=%d poly=%d ctrl=%d alt=%d",
                        (int)hand[0].valid, (int)hits[0].ok, (int)hand[0].sel, hand[0].stick[0], hand[0].stick[1], (int)hand[1].valid,
                        (int)hits[1].ok, (int)hand[1].sel, hand[1].stick[0], hand[1].stick[1], g_cursorState, g_grabHand, g_grabMatte,
                        g_hoverMatte, a, g_matteCount, am.pos[0], am.pos[1], am.pos[2], am.width, am.height, (int)am.enabled,
                        (int)g_toolbarVisible, g_tbHover, (int)g_drawMode, (int)g_polyMode,
                        (int)((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0), (int)((GetAsyncKeyState(VK_MENU) & 0x8000) != 0));
    }

    refresh_toolbar_texture_locked();
}

// ---- hooks -------------------------------------------------------------------------------

XrResult XRAPI_CALL Hook_GetSystem(XrInstance instance, const XrSystemGetInfo* getInfo, XrSystemId* systemId) {
    if (!g_nextGetSystem) return XR_ERROR_FUNCTION_UNSUPPORTED;
    const XrResult r = g_nextGetSystem(instance, getInfo, systemId);
    psp::log_printf("[layer] xrGetSystem formFactor=%d -> result=%d systemId=%llu", getInfo ? (int)getInfo->formFactor : -1, (int)r,
                    (unsigned long long)(systemId ? *systemId : 0));
    return r;
}

XrResult XRAPI_CALL Hook_GetSystemProperties(XrInstance instance, XrSystemId systemId, XrSystemProperties* properties) {
    if (!g_nextGetSystemProperties) return XR_ERROR_FUNCTION_UNSUPPORTED;
    const XrResult r = g_nextGetSystemProperties(instance, systemId, properties);
    if (r == XR_SUCCESS && properties) {
        psp::log_printf("[layer] xrGetSystemProperties name='%s' vendorId=%u maxSwapchain=%ux%u maxLayers=%u orientation=%d position=%d",
                        properties->systemName, properties->vendorId, properties->graphicsProperties.maxSwapchainImageWidth,
                        properties->graphicsProperties.maxSwapchainImageHeight, properties->graphicsProperties.maxLayerCount,
                        (int)properties->trackingProperties.orientationTracking, (int)properties->trackingProperties.positionTracking);
    }
    return r;
}

XrResult XRAPI_CALL Hook_EnumerateEnvironmentBlendModes(XrInstance instance, XrSystemId systemId, XrViewConfigurationType viewConfigurationType,
                                                       uint32_t capacityInput, uint32_t* countOutput, XrEnvironmentBlendMode* blendModes) {
    if (!g_nextEnumerateEnvironmentBlendModes) return XR_ERROR_FUNCTION_UNSUPPORTED;
    const XrResult r =
        g_nextEnumerateEnvironmentBlendModes(instance, systemId, viewConfigurationType, capacityInput, countOutput, blendModes);
    if (r == XR_SUCCESS && countOutput && blendModes && capacityInput > 0) {
        char buf[256];
        size_t used = 0;
        buf[0] = '\0';
        const uint32_t n = (*countOutput < capacityInput) ? *countOutput : capacityInput;
        for (uint32_t i = 0; i < n && used + 32 < sizeof(buf); ++i) {
            used += (size_t)_snprintf_s(buf + used, sizeof(buf) - used, _TRUNCATE, "%s%s", i ? "," : "", blend_mode_name(blendModes[i]));
        }
        psp::log_printf("[layer] xrEnumerateEnvironmentBlendModes viewConfig=%d -> [%s] (%u)", (int)viewConfigurationType, buf, *countOutput);
    }
    return r;
}

XrResult XRAPI_CALL Hook_EnumerateSwapchainFormats(XrSession session, uint32_t capacityInput, uint32_t* countOutput, int64_t* formats) {
    if (!g_nextEnumerateSwapchainFormats) return XR_ERROR_FUNCTION_UNSUPPORTED;
    const XrResult r = g_nextEnumerateSwapchainFormats(session, capacityInput, countOutput, formats);
    if (r == XR_SUCCESS && countOutput && formats && capacityInput > 0) {
        char buf[512];
        size_t used = 0;
        buf[0] = '\0';
        const uint32_t n = (*countOutput < capacityInput) ? *countOutput : capacityInput;
        for (uint32_t i = 0; i < n && used + 40 < sizeof(buf); ++i) {
            used += (size_t)_snprintf_s(buf + used, sizeof(buf) - used, _TRUNCATE, "%s%lld(%s)", i ? "," : "", (long long)formats[i],
                                        dxgi_format_hint(formats[i]));
        }
        psp::log_printf("[layer] xrEnumerateSwapchainFormats -> [%s] (%u)", buf, *countOutput);
    }
    return r;
}

XrResult XRAPI_CALL Hook_CreateSession(XrInstance instance, const XrSessionCreateInfo* createInfo, XrSession* session) {
    if (!g_nextCreateSession) return XR_ERROR_FUNCTION_UNSUPPORTED;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_swapchains.clear();
        g_device.Reset();
        g_ctx.Reset();
        g_vs.Reset(); g_ps.Reset(); g_cb.Reset(); g_blendAlphaOnly.Reset(); g_blendUi.Reset(); g_blendChroma.Reset();
        g_rasterizer.Reset(); g_depthDisabled.Reset();
        g_staging.Reset(); g_stagingFormat = -1;
        g_tbTex.Reset(); g_tbSrv.Reset(); g_tbSamp.Reset(); g_tbHash = 0;
        g_releaseReadbacks.store(0);
        g_pipelineTried = false;
        g_pipelineOk = false;
        g_anchorValid = false;
    }

    const char* binding = "(none)";
    ID3D11Device* d3dDevice = nullptr;
    if (createInfo) {
        const XrBaseInStructure* s = reinterpret_cast<const XrBaseInStructure*>(createInfo->next);
        while (s) {
            if (s->type == XR_TYPE_GRAPHICS_BINDING_D3D11_KHR) {
                binding = "D3D11";
                d3dDevice = reinterpret_cast<const XrGraphicsBindingD3D11KHR*>(s)->device;
                break;
            }
            s = s->next;
        }
    }
    if (d3dDevice) {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_device = d3dDevice;
        g_device->GetImmediateContext(&g_ctx);
        if (g_cfg.alphaPass && !g_cfg.disabled) {
            ensure_pipeline_locked();
        }
    }

    const XrResult r = g_nextCreateSession(instance, createInfo, session);
    psp::log_printf("[layer] xrCreateSession flags=0x%llx binding=%s device=%p -> result=%d session=%p",
                    createInfo ? (unsigned long long)createInfo->createFlags : 0ull, binding, d3dDevice, (int)r,
                    session ? (void*)*session : nullptr);
    if (r == XR_SUCCESS) {
        g_endFrameCount.store(0);
        g_lastBlendMode.store(0xFFFFFFFFu);
        g_lastLayerCount.store(0xFFFFFFFFu);
        g_swapchainCount.store(0);
        if (g_appIsTarget && g_cfg.alphaPass && !g_cfg.disabled && session && *session != XR_NULL_HANDLE) {
            setup_edit_actions(instance, *session);
        }
    }
    return r;
}

XrResult XRAPI_CALL Hook_DestroySession(XrSession session) {
    if (!g_nextDestroySession) return XR_ERROR_FUNCTION_UNSUPPORTED;
    teardown_edit_actions();  // destroy action set while the session/instance are still alive
    const XrResult r = g_nextDestroySession(session);
    psp::log_printf("[layer] xrDestroySession session=%p -> result=%d (frames=%llu)", (void*)session, (int)r,
                    (unsigned long long)g_endFrameCount.load());
    {
        // Release every D3D11 reference here: the loader unloads the layer DLL when the last
        // instance is destroyed, and releasing D3D objects from static destructors under the
        // loader lock deadlocks the process at exit.
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_matteDirty && g_appIsTarget) save_matte_profile();
        g_swapchains.clear();
        g_vs.Reset(); g_ps.Reset(); g_cb.Reset(); g_blendAlphaOnly.Reset(); g_blendUi.Reset(); g_blendChroma.Reset();
        g_rasterizer.Reset(); g_depthDisabled.Reset();
        g_staging.Reset(); g_stagingFormat = -1;
        g_tbTex.Reset(); g_tbSrv.Reset(); g_tbSamp.Reset(); g_tbHash = 0;
        g_ctx.Reset(); g_device.Reset();
        g_pipelineTried = false;
        g_pipelineOk = false;
        g_anchorValid = false;
    }
    return r;
}

XrResult XRAPI_CALL Hook_BeginSession(XrSession session, const XrSessionBeginInfo* beginInfo) {
    if (!g_nextBeginSession) return XR_ERROR_FUNCTION_UNSUPPORTED;
    const XrResult r = g_nextBeginSession(session, beginInfo);
    psp::log_printf("[layer] xrBeginSession viewConfig=%d -> result=%d", beginInfo ? (int)beginInfo->primaryViewConfigurationType : -1, (int)r);
    return r;
}

XrResult XRAPI_CALL Hook_EndSession(XrSession session) {
    if (!g_nextEndSession) return XR_ERROR_FUNCTION_UNSUPPORTED;
    const XrResult r = g_nextEndSession(session);
    psp::log_printf("[layer] xrEndSession -> result=%d", (int)r);
    return r;
}

XrResult XRAPI_CALL Hook_CreateSwapchain(XrSession session, const XrSwapchainCreateInfo* createInfo, XrSwapchain* swapchain) {
    if (!g_nextCreateSwapchain) return XR_ERROR_FUNCTION_UNSUPPORTED;
    const XrResult r = g_nextCreateSwapchain(session, createInfo, swapchain);
    if (createInfo) {
        const uint32_t idx = g_swapchainCount.fetch_add(1) + 1;
        psp::log_printf("[layer] xrCreateSwapchain #%u size=%ux%u format=%lld(%s) arraySize=%u sampleCount=%u mipCount=%u faceCount=%u "
                        "usage=0x%llx -> result=%d swapchain=%p",
                        idx, createInfo->width, createInfo->height, (long long)createInfo->format, dxgi_format_hint(createInfo->format),
                        createInfo->arraySize, createInfo->sampleCount, createInfo->mipCount, createInfo->faceCount,
                        (unsigned long long)createInfo->usageFlags, (int)r, swapchain ? (void*)*swapchain : nullptr);
        if (r == XR_SUCCESS && swapchain) {
            std::lock_guard<std::mutex> lock(g_mutex);
            SwapchainState st;
            st.width = createInfo->width;
            st.height = createInfo->height;
            st.arraySize = createInfo->arraySize ? createInfo->arraySize : 1;
            st.format = createInfo->format;
            st.usage = createInfo->usageFlags;
            st.usable = is_alpha_capable_color_format(createInfo->format) &&
                        (createInfo->usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) != 0 && createInfo->sampleCount == 1;
            g_swapchains[(uint64_t)(uintptr_t)*swapchain] = std::move(st);
        }
    }
    return r;
}

XrResult XRAPI_CALL Hook_DestroySwapchain(XrSwapchain swapchain) {
    if (!g_nextDestroySwapchain) return XR_ERROR_FUNCTION_UNSUPPORTED;
    const XrResult r = g_nextDestroySwapchain(swapchain);
    psp::log_printf("[layer] xrDestroySwapchain %p -> result=%d", (void*)swapchain, (int)r);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_swapchains.erase((uint64_t)(uintptr_t)swapchain);
    }
    return r;
}

XrResult XRAPI_CALL Hook_EnumerateSwapchainImages(XrSwapchain swapchain, uint32_t imageCapacityInput, uint32_t* imageCountOutput,
                                                  XrSwapchainImageBaseHeader* images) {
    if (!g_nextEnumerateSwapchainImages) return XR_ERROR_FUNCTION_UNSUPPORTED;
    const XrResult r = g_nextEnumerateSwapchainImages(swapchain, imageCapacityInput, imageCountOutput, images);
    if (r == XR_SUCCESS && images && imageCapacityInput > 0 && images->type == XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR) {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto it = g_swapchains.find((uint64_t)(uintptr_t)swapchain);
        if (it != g_swapchains.end() && imageCountOutput) {
            SwapchainState& st = it->second;
            const uint32_t n = (*imageCountOutput < imageCapacityInput) ? *imageCountOutput : imageCapacityInput;
            auto* d3dImages = reinterpret_cast<XrSwapchainImageD3D11KHR*>(images);
            st.textures.clear();
            st.textures.reserve(n);
            for (uint32_t i = 0; i < n; ++i) st.textures.push_back(d3dImages[i].texture);
            st.rtvs.clear();
            psp::log_printf("[layer] xrEnumerateSwapchainImages %p -> %u image(s), first texture=%p usable=%d", (void*)swapchain, n,
                            (void*)(st.textures.empty() ? nullptr : st.textures[0]), (int)st.usable);
        }
    }
    return r;
}

XrResult XRAPI_CALL Hook_AcquireSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageAcquireInfo* acquireInfo, uint32_t* index) {
    if (!g_nextAcquireSwapchainImage) return XR_ERROR_FUNCTION_UNSUPPORTED;
    const XrResult r = g_nextAcquireSwapchainImage(swapchain, acquireInfo, index);
    if (r == XR_SUCCESS && index) {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto it = g_swapchains.find((uint64_t)(uintptr_t)swapchain);
        if (it != g_swapchains.end()) {
            it->second.frameImageIndex = *index;
            it->second.frameImageValid = true;
        }
    }
    return r;
}

std::atomic<int> g_releaseAlphaLogs{0};

XrResult XRAPI_CALL Hook_ReleaseSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageReleaseInfo* releaseInfo) {
    if (!g_nextReleaseSwapchainImage) return XR_ERROR_FUNCTION_UNSUPPORTED;
    if (!g_cfg.disabled && g_appIsTarget && g_cfg.alphaPass) {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto it = g_swapchains.find((uint64_t)(uintptr_t)swapchain);
        if (it != g_swapchains.end()) {
            SwapchainState& st = it->second;
            const int applied = apply_alpha_at_release_locked(st);
            if (applied > 0 && g_releaseAlphaLogs.fetch_add(1) < 3) {
                psp::log_printf("[layer] mask@release backend=%s swapchain=%p image=%u rects=%zu applied=%d", backend_name(g_backend),
                                (void*)swapchain, st.frameImageIndex, st.lastRects.size(), applied);
            }
        }
    }
    return g_nextReleaseSwapchainImage(swapchain, releaseInfo);
}

XrResult XRAPI_CALL Hook_EndFrame(XrSession session, const XrFrameEndInfo* frameEndInfo) {
    if (!g_nextEndFrame) return XR_ERROR_FUNCTION_UNSUPPORTED;

    const bool modify = frameEndInfo && !g_cfg.disabled && g_appIsTarget && (g_cfg.forceBlend || g_cfg.alphaPass);
    if (!modify) {
        const XrResult r = g_nextEndFrame(session, frameEndInfo);
        const uint64_t frame = g_endFrameCount.fetch_add(1) + 1;
        const uint32_t blend = frameEndInfo ? (uint32_t)frameEndInfo->environmentBlendMode : 0xFFFFFFFFu;
        const uint32_t layerCount = frameEndInfo ? frameEndInfo->layerCount : 0;
        const bool changed = (blend != g_lastBlendMode.load()) || (layerCount != g_lastLayerCount.load());
        g_lastBlendMode.store(blend);
        g_lastLayerCount.store(layerCount);
        if (frame <= 3 || changed || frame % 600 == 0) {
            psp::log_printf("[layer] xrEndFrame #%llu displayTime=%lld blend=%s layerCount=%u%s -> result=%d (passthrough)",
                            (unsigned long long)frame, (long long)(frameEndInfo ? frameEndInfo->displayTime : 0),
                            frameEndInfo ? blend_mode_name(frameEndInfo->environmentBlendMode) : "?", layerCount, changed ? " (changed)" : "",
                            (int)r);
            if (frame <= 3) log_end_frame_layers(frameEndInfo);
        }
        return r;
    }

    const XrEnvironmentBlendMode origBlend = frameEndInfo->environmentBlendMode;

    std::vector<XrCompositionLayerProjection> projCopies;
    projCopies.reserve(frameEndInfo->layerCount);
    std::vector<XrCompositionLayerBaseHeader*> layers;
    layers.reserve(frameEndInfo->layerCount);
    int alphaViews = 0;
    std::unordered_map<uint64_t, std::vector<MaskRect>> rectsBySwapchain;

    {
        std::lock_guard<std::mutex> lock(g_mutex);
        const uint64_t frameNo = g_endFrameCount.load();

        // Hotkeys (global Ctrl+Alt combos) — only when we have projection views to (re)anchor to.
        const XrCompositionLayerProjection* firstProj = nullptr;
        for (uint32_t i = 0; i < frameEndInfo->layerCount && frameEndInfo->layers && !firstProj; ++i) {
            const XrCompositionLayerBaseHeader* b = frameEndInfo->layers[i];
            if (b && b->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) firstProj = reinterpret_cast<const XrCompositionLayerProjection*>(b);
        }
        if (firstProj && firstProj->views && firstProj->viewCount == 2) {
            if (!g_anchorValid) {
                capture_anchor(firstProj->views);
                psp::log_printf("[layer] anchor captured: pos=(%.3f,%.3f,%.3f) quat=(%.4f,%.4f,%.4f,%.4f)", g_anchorPos[0],
                                g_anchorPos[1], g_anchorPos[2], g_anchorQuat.x, g_anchorQuat.y, g_anchorQuat.z, g_anchorQuat.w);
            }
            update_head_frame_locked(firstProj->views);
            if (!g_carDecided && (++g_carPollTick % 30) == 1) poll_car_profile_locked();
            poll_hotkeys_locked(firstProj->views);
            update_controller_edit_locked(g_lastInstance, session, firstProj, frameEndInfo->displayTime, frameNo);
        }
        refresh_toolbar_texture_locked();  // (re)render the toolbar UI texture when its state changed

        for (uint32_t i = 0; i < frameEndInfo->layerCount && frameEndInfo->layers; ++i) {
            const XrCompositionLayerBaseHeader* base = frameEndInfo->layers[i];
            if (!base) continue;
            if (base->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
                const auto* proj = reinterpret_cast<const XrCompositionLayerProjection*>(base);
                projCopies.push_back(*proj);  // shallow copy: views pointer stays the app's
                XrCompositionLayerProjection& copy = projCopies.back();
                // Alpha flags only for the PICO backend: VDXR has no alpha path (OPAQUE only).
                if (g_cfg.forceBlend && g_backend == Backend::Alpha) copy.layerFlags |= kAlphaLayerFlags;
                if (copy.views && copy.viewCount == 2) {
                    if (!g_anchorValid) capture_anchor(copy.views);  // fallback: first projection layer (already done above)
                    const bool doReadback = (frameNo < 2);
                    for (uint32_t v = 0; v < copy.viewCount; ++v) {
                        const XrCompositionLayerProjectionView& pv = copy.views[v];
                        MaskRect rc;
                        rc.x = pv.subImage.imageRect.offset.x;
                        rc.y = pv.subImage.imageRect.offset.y;
                        rc.w = pv.subImage.imageRect.extent.width;
                        rc.h = pv.subImage.imageRect.extent.height;
                        rc.slice = pv.subImage.imageArrayIndex;
                        const bool haveMp = build_mask_params_locked(pv, rc);
                        if (!haveMp) std::memset(&rc.mp, 0, sizeof(rc.mp));

                        const uint64_t swKey = (uint64_t)(uintptr_t)pv.subImage.swapchain;
                        rectsBySwapchain[swKey].push_back(rc);

                        auto sit = g_swapchains.find(swKey);
                        if (doReadback && v == 0 && sit != g_swapchains.end() && sit->second.frameImageValid &&
                            !sit->second.lastRects.empty()) {
                            log_readback_locked("endFrame-before", sit->second, sit->second.lastRects[0]);
                        }
                        // Alpha backend: the write is an overwrite (idempotent) -> do it in xrEndFrame
                        // as well as at release. Chroma backend: the key-colour blend is not
                        // idempotent for strength > 0, so only paint here on frames where the
                        // release pass has not painted this swapchain yet (first frame / no rects).
                        bool applyNow = g_cfg.alphaPass && haveMp;
                        if (applyNow && g_backend == Backend::Chroma && sit != g_swapchains.end() &&
                            !sit->second.lastRects.empty()) {
                            applyNow = false;
                        }
                        if (applyNow) alphaViews += apply_alpha_for_view_locked(pv, rc);
                        if (doReadback && v == 0 && sit != g_swapchains.end() && sit->second.frameImageValid) {
                            log_readback_locked("endFrame-after", sit->second, rc);
                        }
                        if (doReadback && v < 2) {
                            psp::log_printf("[layer]   mask view[%u]: centerUV=(%.4f,%.4f) mattes=%d active=%d cursor=(%.3f,%.3f,state=%d,matte=%d)", v,
                                            rc.centerUV[0], rc.centerUV[1], (int)rc.mp.info[0], g_activeMatte, rc.mp.cursor[0], rc.mp.cursor[1],
                                            (int)rc.mp.cursor[2], (int)rc.mp.cursor[3]);
                            for (int k = 0; k < (int)rc.mp.info[0] && k < 4; ++k) {
                                psp::log_printf("[layer]     matte[%d]: eyeOrigin=(%.3f,%.3f,%.3f) half=(%.3f,%.3f) r=%.3f f=%.3f strength=%.2f shape=%d en=%d", k,
                                                rc.mp.eyeOrigin[k][0], rc.mp.eyeOrigin[k][1], rc.mp.eyeOrigin[k][2], rc.mp.shape[k][0],
                                                rc.mp.shape[k][1], rc.mp.shape[k][2], rc.mp.shape[k][3], rc.mp.misc[k][0], (int)rc.mp.misc[k][1],
                                                (int)rc.mp.misc[k][2]);
                            }
                        }
                    }
                }
                layers.push_back(reinterpret_cast<XrCompositionLayerBaseHeader*>(&copy));
            } else {
                layers.push_back(const_cast<XrCompositionLayerBaseHeader*>(base));
            }
        }
        // Remember this frame's view rects + mask params; the next xrReleaseSwapchainImage paints
        // the matte with them *before* the runtime snapshots the image.
        for (auto& kv : rectsBySwapchain) {
            auto it = g_swapchains.find(kv.first);
            if (it != g_swapchains.end()) it->second.lastRects = kv.second;
        }
        if (alphaViews > 0) {
            g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
            g_ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
        }
    }

    XrFrameEndInfo fei = *frameEndInfo;
    // Only the PICO backend forces ALPHA_BLEND. VDXR supports OPAQUE only and returns
    // XR_ERROR_ENVIRONMENT_BLEND_MODE_UNSUPPORTED for anything else, so the chroma backend leaves
    // the app's blend mode untouched.
    if (g_cfg.forceBlend && g_backend == Backend::Alpha) fei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND;
    fei.layerCount = (uint32_t)layers.size();
    fei.layers = layers.empty() ? nullptr : layers.data();

    const XrResult r = g_nextEndFrame(session, &fei);
    const uint64_t frame = g_endFrameCount.fetch_add(1) + 1;
    if (frame <= 3 || frame % 600 == 0) {
        char mode[80];
        if (g_backend == Backend::Chroma) {
            _snprintf_s(mode, sizeof(mode), _TRUNCATE, "chroma key=(%d,%d,%d)", (int)(g_cfg.keyRGB[0] + 0.5f), (int)(g_cfg.keyRGB[1] + 0.5f),
                        (int)(g_cfg.keyRGB[2] + 0.5f));
        } else {
            _snprintf_s(mode, sizeof(mode), _TRUNCATE, "flags|=0x%llx", (unsigned long long)kAlphaLayerFlags);
        }
        psp::log_printf("[layer] xrEndFrame #%llu displayTime=%lld %s->%s layerCount=%u maskViews=%d %s -> result=%d",
                        (unsigned long long)frame, (long long)frameEndInfo->displayTime, blend_mode_name(origBlend),
                        blend_mode_name(fei.environmentBlendMode), fei.layerCount, alphaViews, mode, (int)r);
        if (frame <= 3) log_end_frame_layers(&fei);
    }
    return r;
}

// ---- loader interface --------------------------------------------------------------------

XrResult XRAPI_CALL PSPPortal_xrGetInstanceProcAddr(XrInstance instance, const char* name, PFN_xrVoidFunction* function);

struct HookSlot {
    PFN_xrVoidFunction* slot;
    PFN_xrVoidFunction hook;
};

bool find_hook(const char* name, HookSlot* out) {
#define PSP_HOOK(fn_name, slot_name, hook_name)                        \
    if (std::strcmp(name, fn_name) == 0) {                             \
        out->slot = reinterpret_cast<PFN_xrVoidFunction*>(&slot_name); \
        out->hook = reinterpret_cast<PFN_xrVoidFunction>(&hook_name);  \
        return true;                                                   \
    }
    PSP_HOOK("xrGetSystem", g_nextGetSystem, Hook_GetSystem)
    PSP_HOOK("xrGetSystemProperties", g_nextGetSystemProperties, Hook_GetSystemProperties)
    PSP_HOOK("xrEnumerateEnvironmentBlendModes", g_nextEnumerateEnvironmentBlendModes, Hook_EnumerateEnvironmentBlendModes)
    PSP_HOOK("xrEnumerateSwapchainFormats", g_nextEnumerateSwapchainFormats, Hook_EnumerateSwapchainFormats)
    PSP_HOOK("xrCreateSession", g_nextCreateSession, Hook_CreateSession)
    PSP_HOOK("xrDestroySession", g_nextDestroySession, Hook_DestroySession)
    PSP_HOOK("xrBeginSession", g_nextBeginSession, Hook_BeginSession)
    PSP_HOOK("xrEndSession", g_nextEndSession, Hook_EndSession)
    PSP_HOOK("xrCreateSwapchain", g_nextCreateSwapchain, Hook_CreateSwapchain)
    PSP_HOOK("xrDestroySwapchain", g_nextDestroySwapchain, Hook_DestroySwapchain)
    PSP_HOOK("xrEnumerateSwapchainImages", g_nextEnumerateSwapchainImages, Hook_EnumerateSwapchainImages)
    PSP_HOOK("xrAcquireSwapchainImage", g_nextAcquireSwapchainImage, Hook_AcquireSwapchainImage)
    PSP_HOOK("xrReleaseSwapchainImage", g_nextReleaseSwapchainImage, Hook_ReleaseSwapchainImage)
    PSP_HOOK("xrEndFrame", g_nextEndFrame, Hook_EndFrame)
#undef PSP_HOOK
    return false;
}

XrResult XRAPI_CALL PSPPortal_xrGetInstanceProcAddr(XrInstance instance, const char* name, PFN_xrVoidFunction* function) {
    if (!name || !function) return XR_ERROR_VALIDATION_FAILURE;
    *function = nullptr;
    if (!g_nextGipa) return XR_ERROR_FUNCTION_UNSUPPORTED;

    PFN_xrVoidFunction next = nullptr;
    const XrResult r = g_nextGipa(instance, name, &next);

    HookSlot hs{};
    if (find_hook(name, &hs)) {
        if (r != XR_SUCCESS) return r;
        if (!next) {
            *function = nullptr;
            return r;
        }
        *hs.slot = next;
        *function = hs.hook;
        return XR_SUCCESS;
    }
    if (r == XR_SUCCESS) *function = next;
    return r;
}

// True if the next runtime in the chain advertises the given instance extension (queried through
// the next global xrEnumerateInstanceExtensionProperties before the instance is created).
bool next_supports_instance_extension(const char* name) {
    if (!g_nextGipa) return false;
    PFN_xrEnumerateInstanceExtensionProperties fn = nullptr;
    if (XR_FAILED(g_nextGipa(XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties",
                             reinterpret_cast<PFN_xrVoidFunction*>(&fn))) || !fn) {
        return false;
    }
    uint32_t count = 0;
    if (XR_FAILED(fn(nullptr, 0, &count, nullptr)) || count == 0 || count > 1024) return false;
    std::vector<XrExtensionProperties> props(count);
    for (uint32_t i = 0; i < count; ++i) props[i] = XrExtensionProperties{XR_TYPE_EXTENSION_PROPERTIES};
    if (XR_FAILED(fn(nullptr, count, &count, props.data()))) return false;
    for (uint32_t i = 0; i < count; ++i) {
        if (std::strcmp(props[i].extensionName, name) == 0) return true;
    }
    return false;
}

std::string lower_copy(std::string s) {
    for (auto& ch : s) ch = (char)tolower((unsigned char)ch);
    return s;
}

// After xrCreateInstance: query the runtime name (xrGetInstanceProperties) and pick the passthrough
// backend.  PICO XR Runtime (PicoStreamingXR) -> alpha (ALPHA_BLEND + alpha channel);
// VirtualDesktopXR -> chroma (VD "VR Passthrough" chroma-key colour). PSP_BACKEND overrides.
void resolve_runtime_backend(XrInstance inst) {
    g_runtimeName.clear();
    g_runtimeVersion.clear();
    g_runtimeIsVDXR = false;
    if (inst != XR_NULL_HANDLE && g_nextGipa) {
        PFN_xrGetInstanceProperties gp = nullptr;
        if (XR_SUCCEEDED(g_nextGipa(inst, "xrGetInstanceProperties", reinterpret_cast<PFN_xrVoidFunction*>(&gp))) && gp) {
            XrInstanceProperties p{XR_TYPE_INSTANCE_PROPERTIES};
            if (XR_SUCCEEDED(gp(inst, &p))) {
                g_runtimeName = p.runtimeName;
                char ver[64];
                _snprintf_s(ver, sizeof(ver), _TRUNCATE, "%u.%u.%u", XR_VERSION_MAJOR(p.runtimeVersion),
                            XR_VERSION_MINOR(p.runtimeVersion), XR_VERSION_PATCH(p.runtimeVersion));
                g_runtimeVersion = ver;
            }
        }
    }
    const std::string low = lower_copy(g_runtimeName);
    g_runtimeIsVDXR = (low.find("virtualdesktop") != std::string::npos) || (low.find("vdxr") != std::string::npos);
    Backend b = Backend::Alpha;
    if (g_cfg.backend == "chroma") b = Backend::Chroma;
    else if (g_cfg.backend == "alpha") b = Backend::Alpha;
    else b = g_runtimeIsVDXR ? Backend::Chroma : Backend::Alpha;
    g_backend = b;
    psp::log_printf("[layer] runtime: name='%s' version='%s' vdxr=%d -> backend=%s (cfg=%s, key=(%d,%d,%d))", g_runtimeName.c_str(),
                    g_runtimeVersion.c_str(), (int)g_runtimeIsVDXR, backend_name(g_backend), g_cfg.backend.c_str(),
                    (int)(g_cfg.keyRGB[0] + 0.5f), (int)(g_cfg.keyRGB[1] + 0.5f), (int)(g_cfg.keyRGB[2] + 0.5f));
}

void reset_hooks_for_new_instance() {
    g_nextGetSystem = nullptr;
    g_nextGetSystemProperties = nullptr;
    g_nextEnumerateEnvironmentBlendModes = nullptr;
    g_nextEnumerateSwapchainFormats = nullptr;
    g_nextCreateSession = nullptr;
    g_nextDestroySession = nullptr;
    g_nextBeginSession = nullptr;
    g_nextEndSession = nullptr;
    g_nextCreateSwapchain = nullptr;
    g_nextDestroySwapchain = nullptr;
    g_nextEnumerateSwapchainImages = nullptr;
    g_nextAcquireSwapchainImage = nullptr;
    g_nextReleaseSwapchainImage = nullptr;
    g_nextEndFrame = nullptr;
}

XrResult XRAPI_CALL PSPPortal_xrCreateApiLayerInstance(const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo* apiLayerInfo,
                                                      XrInstance* instance) {
    if (!apiLayerInfo || !apiLayerInfo->nextInfo || !instance) return XR_ERROR_INITIALIZATION_FAILED;
    if (!info) return XR_ERROR_VALIDATION_FAILURE;

    g_nextGipa = apiLayerInfo->nextInfo->nextGetInstanceProcAddr;
    g_nextCreateInstance = apiLayerInfo->nextInfo->nextCreateApiLayerInstance;
    if (!g_nextGipa || !g_nextCreateInstance) return XR_ERROR_INITIALIZATION_FAILED;

    reset_hooks_for_new_instance();
    g_backend = Backend::Alpha;
    g_runtimeName.clear();
    g_runtimeVersion.clear();
    g_runtimeIsVDXR = false;
    g_endFrameCount.store(0);
    g_lastBlendMode.store(0xFFFFFFFFu);
    g_lastLayerCount.store(0xFFFFFFFFu);
    g_swapchainCount.store(0);
    g_releaseAlphaLogs.store(0);

    load_config();
    const XrApplicationInfo& ai = info->applicationInfo;
    g_appName = ai.applicationName ? ai.applicationName : "";
    g_appIsTarget = !g_cfg.disabled && app_matches(ai.applicationName);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_swapchains.clear();
        g_anchorValid = false;
        g_matteStateReady = false;
        g_matteDirty = false;
        g_matteCount = 0;
        g_activeMatte = 0;
        g_toolbarVisible = g_cfg.toolbarOnStart;
        g_drawMode = false;
        g_drawHand = -1;
        g_drawMatte = -1;
        g_polyMode = false;
        g_polyMatte = -1;
        g_polyHand = -1;
        g_polyCount = 0;
        g_undoStack.clear();
        g_redoStack.clear();
        g_tbHover = -1;
        g_tbDragHand = -1;
        g_polyCursorValid = false;
        g_tbHash = 0;
    }
    if (g_appIsTarget && g_cfg.alphaPass) {
        load_profile_index();
        g_instanceEpoch = (uint64_t)time(nullptr);
        g_carDecided = false;
        g_carPollTick = 0;
        if (!load_matte_profile()) {
            psp::log_printf("[layer] matte profile not found; will initialise default matte at first frame (path: %ls)",
                            matte_profile_path().c_str());
        }
    }

    psp::log_printf("[layer] ---- xrCreateInstance: app='%s' appVersion=%u engine='%s' engineVersion=%u api=%u.%u.%u "
                    "extensions=%u layers=%u | target=%d disabled=%d forceBlend=%d alphaPass=%d backendCfg=%s key=(%d,%d,%d) "
                    "hole=(%.3f,%.3f,%.3f,%.3f) holeDist=%.2f ----",
                    ai.applicationName, ai.applicationVersion, ai.engineName, ai.engineVersion, XR_VERSION_MAJOR(ai.apiVersion),
                    XR_VERSION_MINOR(ai.apiVersion), XR_VERSION_PATCH(ai.apiVersion), info->enabledExtensionCount,
                    info->enabledApiLayerCount, (int)g_appIsTarget, (int)g_cfg.disabled, (int)g_cfg.forceBlend, (int)g_cfg.alphaPass,
                    g_cfg.backend.c_str(), (int)(g_cfg.keyRGB[0] + 0.5f), (int)(g_cfg.keyRGB[1] + 0.5f), (int)(g_cfg.keyRGB[2] + 0.5f),
                    g_cfg.hole[0], g_cfg.hole[1], g_cfg.hole[2], g_cfg.hole[3], g_cfg.holeDist);
    for (uint32_t i = 0; i < info->enabledExtensionCount && info->enabledExtensionNames; ++i) {
        psp::log_printf("[layer]   requested extension: %s", info->enabledExtensionNames[i]);
    }
    for (uint32_t i = 0; i < info->enabledApiLayerCount && info->enabledApiLayerNames; ++i) {
        psp::log_printf("[layer]   requested API layer: %s", info->enabledApiLayerNames[i]);
    }

    // The app (iRacing) does not enable XR_BD_controller_interaction, and PicoStreamingXR rejects
    // xrSuggestInteractionProfileBindings for /interaction_profiles/bytedance/pico4_controller
    // (XR_ERROR_PATH_UNSUPPORTED) unless that extension is enabled. Add it to the instance's
    // enabled extension list for target apps so our action set can bind the real PICO controller
    // profile (trigger / thumbstick / menu / squeeze).
    // Only PICO runtimes advertise XR_BD_controller_interaction (VDXR does not; enabling an
    // unadvertised extension makes xrCreateInstance fail with XR_ERROR_EXTENSION_NOT_PRESENT).
    XrInstanceCreateInfo infoWithExt = *info;
    std::vector<const char*> extNames;
    if (g_appIsTarget) {
        bool hasBD = false;
        for (uint32_t i = 0; i < info->enabledExtensionCount && info->enabledExtensionNames; ++i) {
            if (info->enabledExtensionNames[i] && std::strcmp(info->enabledExtensionNames[i], "XR_BD_controller_interaction") == 0) hasBD = true;
        }
        if (!hasBD) {
            if (next_supports_instance_extension("XR_BD_controller_interaction")) {
                extNames.reserve(info->enabledExtensionCount + 1);
                for (uint32_t i = 0; i < info->enabledExtensionCount && info->enabledExtensionNames; ++i) extNames.push_back(info->enabledExtensionNames[i]);
                extNames.push_back("XR_BD_controller_interaction");
                infoWithExt.enabledExtensionCount = (uint32_t)extNames.size();
                infoWithExt.enabledExtensionNames = extNames.data();
                psp::log_printf("[layer] appended XR_BD_controller_interaction to the app's enabled extensions (%u -> %u)", info->enabledExtensionCount,
                                infoWithExt.enabledExtensionCount);
            } else {
                psp::log_printf("[layer] runtime does not advertise XR_BD_controller_interaction; extension not appended (non-PICO runtime: chroma backend)");
            }
        }
    }

    XrApiLayerCreateInfo nextInfo = *apiLayerInfo;
    nextInfo.nextInfo = apiLayerInfo->nextInfo->next;
    XrInstance outInstance = *instance;
    const XrResult r = g_nextCreateInstance(&infoWithExt, &nextInfo, &outInstance);
    *instance = outInstance;
    g_lastInstance = XR_SUCCEEDED(r) ? outInstance : XR_NULL_HANDLE;
    psp::log_printf("[layer] xrCreateInstance -> result=%d instance=%p", (int)r, (void*)outInstance);
    if (XR_SUCCEEDED(r)) resolve_runtime_backend(outInstance);
    return r;
}

}  // namespace

extern "C" {

__declspec(dllexport) XRAPI_ATTR XrResult XRAPI_CALL PSPPortal_xrNegotiateLoaderApiLayerInterface(
    const XrNegotiateLoaderInfo* loaderInfo, const char* apiLayerName, XrNegotiateApiLayerRequest* apiLayerRequest) {
    psp::log_init(L"layer.log");
    psp::log_printf("[layer] negotiate (%s, layerName=%s) build=%s %s", kLayerName, apiLayerName ? apiLayerName : "(null)", __DATE__,
                    __TIME__);

    const XrVersion min_1_0 = XR_MAKE_VERSION(1, 0, 0);

    if (!loaderInfo || loaderInfo->structType != XR_LOADER_INTERFACE_STRUCT_LOADER_INFO ||
        loaderInfo->structVersion != XR_LOADER_INFO_STRUCT_VERSION || loaderInfo->structSize != sizeof(XrNegotiateLoaderInfo)) {
        psp::log_printf("[layer] negotiate: bad loaderInfo");
        return XR_ERROR_INITIALIZATION_FAILED;
    }
    if (loaderInfo->minInterfaceVersion > XR_CURRENT_LOADER_API_LAYER_VERSION ||
        loaderInfo->maxInterfaceVersion < XR_CURRENT_LOADER_API_LAYER_VERSION) {
        psp::log_printf("[layer] negotiate: loader interface version not supported");
        return XR_ERROR_INITIALIZATION_FAILED;
    }
    if (loaderInfo->maxApiVersion < min_1_0) {
        psp::log_printf("[layer] negotiate: loader maxApiVersion < 1.0");
        return XR_ERROR_INITIALIZATION_FAILED;
    }
    if (!apiLayerRequest || apiLayerRequest->structType != XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST ||
        apiLayerRequest->structVersion != XR_API_LAYER_INFO_STRUCT_VERSION ||
        apiLayerRequest->structSize != sizeof(XrNegotiateApiLayerRequest)) {
        psp::log_printf("[layer] negotiate: bad apiLayerRequest");
        return XR_ERROR_INITIALIZATION_FAILED;
    }

    apiLayerRequest->layerInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
    apiLayerRequest->layerApiVersion = loaderInfo->maxApiVersion;  // never claim more than the loader knows
    apiLayerRequest->getInstanceProcAddr = PSPPortal_xrGetInstanceProcAddr;
    apiLayerRequest->createApiLayerInstance = PSPPortal_xrCreateApiLayerInstance;
    return XR_SUCCESS;
}

}  // extern "C"
