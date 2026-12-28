// PSP Desk Portal - psp_testapp
//
// Minimal D3D11 OpenXR test application used to develop/debug the PSP layer without
// touching iRacing (anti-cheat safety). It renders a screen-space test pattern whose
// ALPHA channel is controlled by command-line options, so we can check:
//   - what blends modes the runtime enumerates (OPAQUE / ADDITIVE / ALPHA_BLEND)
//   - whether alpha holes written into the projection swapchain show the real world
//     (environmentBlendMode = ALPHA_BLEND + alpha=0 region)
//   - what a layer sees in xrCreateSwapchain / xrEndFrame (see layer.log)
//
// Usage: run `psp_testapp.exe --help`.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <wrl/client.h>

#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "psp_log.h"

using Microsoft::WRL::ComPtr;

namespace {

// ---------------------------------------------------------------------------------------------
// options / small helpers
// ---------------------------------------------------------------------------------------------

struct Options {
    bool listOnly = false;
    int mode = 0;  // 0 = hole, 1 = checker, 2 = gradient
    float holeX = 0.25f, holeY = 0.25f, holeW = 0.5f, holeH = 0.5f;
    float alphaIn = 0.0f, alphaOut = 1.0f, feather = 0.01f;
    std::string blend = "alpha";  // opaque | alpha | additive
    int arrayMode = 2;            // 2 = one swapchain, arraySize 2 (SPS) | 1 = one swapchain per eye
    double seconds = 20.0;        // 0 = run until ESC / session exit
    std::string format = "auto";  // auto | rgba8_srgb | bgra8_srgb | rgba8 | bgra8
    int scalePct = 100;
    // Layer flags for the projection layer. Per OpenXR spec, a layer's texture alpha is ignored
    // (alpha treated as 1.0) unless XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT is set.
    //   alpha       = BLEND_TEXTURE_SOURCE_ALPHA_BIT | UNPREMULTIPLIED_ALPHA_BIT  (shader outputs straight alpha)
    //   alpha-premul= BLEND_TEXTURE_SOURCE_ALPHA_BIT                               (color assumed premultiplied)
    //   none        = 0x0 (old behavior: alpha ignored -> hole shows the inside color)
    std::string layerFlags = "alpha";
    // Test-only: leave a hostile rasterizer state bound (cull front, scissor 1x1) before
    // xrReleaseSwapchainImage, to prove the layer binds its own complete pipeline state.
    bool dirtyState = false;
};

XrInstance g_logInstance = XR_NULL_HANDLE;

const char* xr_text(XrResult r, char* buf, size_t n) {
    char b[XR_MAX_RESULT_STRING_SIZE] = {};
    if (XR_SUCCEEDED(xrResultToString(g_logInstance, r, b)) && b[0]) {
        _snprintf_s(buf, n, _TRUNCATE, "%s (%d)", b, (int)r);
    } else {
        _snprintf_s(buf, n, _TRUNCATE, "XrResult %d", (int)r);
    }
    return buf;
}

void info(const char* fmt, ...) {
    char body[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(body, sizeof(body), _TRUNCATE, fmt, ap);
    va_end(ap);
    printf("%s\n", body);
    fflush(stdout);
    psp::log_printf("[testapp] %s", body);
}

void errorf(const char* fmt, ...) {
    char body[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(body, sizeof(body), _TRUNCATE, fmt, ap);
    va_end(ap);
    fprintf(stderr, "ERROR: %s\n", body);
    fflush(stderr);
    psp::log_printf("[testapp] ERROR: %s", body);
}

#define XR_TRY(expr)                                                                        \
    do {                                                                                    \
        XrResult _r = (expr);                                                               \
        if (XR_FAILED(_r)) {                                                                \
            char _b[XR_MAX_RESULT_STRING_SIZE + 32];                                        \
            errorf("%s failed at line %d: %s", #expr, __LINE__, xr_text(_r, _b, sizeof(_b))); \
            return false;                                                                   \
        }                                                                                   \
    } while (0)

bool parse_float4(const char* s, float out[4]) {
    return sscanf_s(s, "%f,%f,%f,%f", &out[0], &out[1], &out[2], &out[3]) == 4;
}

void print_usage() {
    printf(
        "psp_testapp - D3D11 OpenXR alpha test pattern (PSP Desk Portal)\n"
        "\n"
        "Options:\n"
        "  --list                 Print runtime/system/blend-mode/format info, then exit (no session)\n"
        "  --mode hole|checker|gradient   Test pattern mode (default: hole)\n"
        "  --hole x,y,w,h         Hole rectangle in UV (top-left origin; default 0.25,0.25,0.5,0.5)\n"
        "  --alpha-in A           Alpha inside the hole / mode A (default 0.0)\n"
        "  --alpha-out A          Alpha outside the hole / mode B (default 1.0)\n"
        "  --feather F            Edge feather half-width in UV units (default 0.01)\n"
        "  --blend opaque|alpha|additive  environmentBlendMode sent in xrEndFrame (default: alpha)\n"
        "  --layer-flags alpha|alpha-premul|none  projection layer flags (default: alpha =\n"
        "                         BLEND_TEXTURE_SOURCE_ALPHA | UNPREMULTIPLIED_ALPHA; required for texture alpha)\n"
        "  --array 2|1            2 = one stereo swapchain arraySize=2 (SPS, default); 1 = swapchain per eye\n"
        "  --format auto|rgba8_srgb|bgra8_srgb|rgba8|bgra8   (default: auto)\n"
        "  --scale PCT            Swapchain size = runtime recommended * PCT/100 (default 100)\n"
        "  --seconds N            Auto-exit after N seconds; 0 = until ESC/session end (default 20)\n"
        "  --dirty-state          Test only: leave cull-front/scissor-1x1 state bound before release\n"
        "  --help                 Show this help\n");
}

bool parse_options(int argc, char** argv, Options& o) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                errorf("missing value for %s", name);
                return nullptr;
            }
            return argv[++i];
        };
        if (a == "--help" || a == "-h") {
            print_usage();
            exit(0);
        } else if (a == "--list") {
            o.listOnly = true;
        } else if (a == "--mode") {
            const char* v = next("--mode");
            if (!v) return false;
            if (!strcmp(v, "hole")) o.mode = 0;
            else if (!strcmp(v, "checker")) o.mode = 1;
            else if (!strcmp(v, "gradient")) o.mode = 2;
            else { errorf("unknown --mode %s", v); return false; }
        } else if (a == "--hole") {
            const char* v = next("--hole");
            float f[4];
            if (!v || !parse_float4(v, f)) { errorf("bad --hole"); return false; }
            o.holeX = f[0]; o.holeY = f[1]; o.holeW = f[2]; o.holeH = f[3];
        } else if (a == "--alpha-in") {
            const char* v = next("--alpha-in"); if (!v) return false; o.alphaIn = (float)atof(v);
        } else if (a == "--alpha-out") {
            const char* v = next("--alpha-out"); if (!v) return false; o.alphaOut = (float)atof(v);
        } else if (a == "--feather") {
            const char* v = next("--feather"); if (!v) return false; o.feather = (float)atof(v);
        } else if (a == "--blend") {
            const char* v = next("--blend"); if (!v) return false; o.blend = v;
        } else if (a == "--array") {
            const char* v = next("--array"); if (!v) return false; o.arrayMode = atoi(v);
            if (o.arrayMode != 1 && o.arrayMode != 2) { errorf("--array must be 1 or 2"); return false; }
        } else if (a == "--layer-flags") {
            const char* v = next("--layer-flags"); if (!v) return false; o.layerFlags = v;
            if (o.layerFlags != "alpha" && o.layerFlags != "alpha-premul" && o.layerFlags != "none") {
                errorf("--layer-flags must be alpha | alpha-premul | none"); return false;
            }
        } else if (a == "--format") {
            const char* v = next("--format"); if (!v) return false; o.format = v;
        } else if (a == "--scale") {
            const char* v = next("--scale"); if (!v) return false; o.scalePct = atoi(v);
            if (o.scalePct < 10 || o.scalePct > 150) { errorf("--scale out of range 10..150"); return false; }
        } else if (a == "--dirty-state") {
            o.dirtyState = true;
        } else if (a == "--seconds") {
            const char* v = next("--seconds"); if (!v) return false; o.seconds = atof(v);
        } else {
            errorf("unknown argument: %s (try --help)", a.c_str());
            return false;
        }
    }
    return true;
}

const char* blend_name(XrEnvironmentBlendMode m) {
    switch (m) {
        case XR_ENVIRONMENT_BLEND_MODE_OPAQUE: return "OPAQUE";
        case XR_ENVIRONMENT_BLEND_MODE_ADDITIVE: return "ADDITIVE";
        case XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND: return "ALPHA_BLEND";
        default: return "?";
    }
}

const char* state_name(XrSessionState s) {
    switch (s) {
        case XR_SESSION_STATE_UNKNOWN: return "UNKNOWN";
        case XR_SESSION_STATE_IDLE: return "IDLE";
        case XR_SESSION_STATE_READY: return "READY";
        case XR_SESSION_STATE_SYNCHRONIZED: return "SYNCHRONIZED";
        case XR_SESSION_STATE_VISIBLE: return "VISIBLE";
        case XR_SESSION_STATE_FOCUSED: return "FOCUSED";
        case XR_SESSION_STATE_STOPPING: return "STOPPING";
        case XR_SESSION_STATE_LOSS_PENDING: return "LOSS_PENDING";
        case XR_SESSION_STATE_EXITING: return "EXITING";
        default: return "?";
    }
}

bool blend_from_string(const std::string& s, XrEnvironmentBlendMode* out) {
    if (s == "opaque") { *out = XR_ENVIRONMENT_BLEND_MODE_OPAQUE; return true; }
    if (s == "alpha") { *out = XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND; return true; }
    if (s == "additive") { *out = XR_ENVIRONMENT_BLEND_MODE_ADDITIVE; return true; }
    return false;
}

// ---------------------------------------------------------------------------------------------
// HLSL full-screen test pattern
// ---------------------------------------------------------------------------------------------

const char* kShaderSource = R"HLSL(
cbuffer Params : register(b0)
{
    float4 g_hole;   // xy = top-left, zw = size (UV; origin top-left, y down)
    float4 g_p0;     // x = alphaIn, y = alphaOut, z = feather, w = mode
    float4 g_p1;     // x = time, y = aspect (w/h), z = eye, w = unused
};

struct PSIn
{
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};

PSIn VSMain(uint vid : SV_VertexID)
{
    PSIn o;
    float2 uv = float2((vid << 1) & 2, vid & 2);
    o.uv = uv;
    o.pos = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
    return o;
}

float4 PSMain(PSIn i) : SV_Target
{
    float2 uv = i.uv;
    int mode = (int)(g_p0.w + 0.5);
    float aspect = max(g_p1.y, 0.001);
    float3 col = float3(0.0, 0.0, 0.0);
    float alpha = 1.0;

    // dark blue checker background (opaque unless changed by a mode)
    float2 gc = floor(uv * float2(20.0, 20.0 / aspect));
    float chk = fmod(gc.x + gc.y, 2.0);
    float3 bg = lerp(float3(0.03, 0.10, 0.30), float3(0.06, 0.22, 0.50), chk);

    if (mode == 0)
    {
        float2 hc = g_hole.xy + g_hole.zw * 0.5;
        float2 d = abs(uv - hc) - g_hole.zw * 0.5;  // negative inside
        float sd = max(d.x, d.y);
        float f = max(g_p0.z, 1e-5);
        float t = smoothstep(-f, f, sd);            // 0 inside, 1 outside
        alpha = lerp(g_p0.x, g_p0.y, t);
        float3 insideCol = float3(0.85, 0.10, 0.75); // magenta: visible only if not transparent
        col = lerp(insideCol, bg, t);
        float border = 1.0 - smoothstep(0.0, 0.0012, abs(sd));
        col = lerp(col, float3(1.0, 1.0, 1.0), border);
    }
    else if (mode == 1)
    {
        float2 g2 = floor(uv * float2(32.0, 32.0 / aspect));
        float k = fmod(g2.x + g2.y, 2.0);
        alpha = lerp(g_p0.x, g_p0.y, k);
        col = lerp(float3(0.90, 0.25, 0.10), float3(0.10, 0.85, 0.25), k);
    }
    else
    {
        alpha = saturate(uv.x);
        col = lerp(float3(0.20, 0.40, 1.00), float3(1.00, 0.30, 0.20), uv.x);
    }

    return float4(col, alpha);
}
)HLSL";

struct alignas(16) ShaderParams {
    float hole[4];
    float p0[4];
    float p1[4];
};

// ---------------------------------------------------------------------------------------------
// App
// ---------------------------------------------------------------------------------------------

struct EyeSwapchain {
    XrSwapchain sc = XR_NULL_HANDLE;
    int64_t format = 0;
    uint32_t width = 0, height = 0;
    uint32_t arraySize = 1;
    std::vector<ComPtr<ID3D11RenderTargetView>> rtvs;  // stereo array: [img*2+eye]; else [img]
};

struct App {
    Options opt;

    XrInstance instance = XR_NULL_HANDLE;
    XrSystemId systemId = XR_NULL_SYSTEM_ID;
    XrSystemProperties sysProps{XR_TYPE_SYSTEM_PROPERTIES};
    std::vector<XrViewConfigurationView> configViews;
    std::vector<XrEnvironmentBlendMode> blendModes;
    std::vector<int64_t> formats;
    XrEnvironmentBlendMode blendMode = XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND;
    int64_t chosenFormat = 0;

    ComPtr<IDXGIFactory1> dxgiFactory;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;

    XrSession session = XR_NULL_HANDLE;
    XrSpace localSpace = XR_NULL_HANDLE;
    bool sessionRunning = false;

    EyeSwapchain sharedSc;  // arrayMode == 2
    EyeSwapchain leftSc;    // arrayMode == 1
    EyeSwapchain rightSc;   // arrayMode == 1

    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11Buffer> cbuffer;
    ComPtr<ID3D11RasterizerState> dirtyRas;

    // ---- init steps ----

    bool create_instance() {
        const char* exts[] = {XR_KHR_D3D11_ENABLE_EXTENSION_NAME};
        XrApplicationInfo ai{};
        _snprintf_s(ai.applicationName, sizeof(ai.applicationName), _TRUNCATE, "psp_testapp");
        ai.applicationVersion = 1;
        _snprintf_s(ai.engineName, sizeof(ai.engineName), _TRUNCATE, "PSP Desk Portal");
        ai.engineVersion = 1;
        ai.apiVersion = XR_API_VERSION_1_0;

        XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
        ci.applicationInfo = ai;
        ci.enabledExtensionCount = 1;
        ci.enabledExtensionNames = exts;
        XR_TRY(xrCreateInstance(&ci, &instance));
        g_logInstance = instance;

        XrInstanceProperties ip{XR_TYPE_INSTANCE_PROPERTIES};
        XR_TRY(xrGetInstanceProperties(instance, &ip));
        info("Runtime: %s %u.%u.%u", ip.runtimeName, XR_VERSION_MAJOR(ip.runtimeVersion), XR_VERSION_MINOR(ip.runtimeVersion),
             XR_VERSION_PATCH(ip.runtimeVersion));
        return true;
    }

    bool get_system() {
        XrSystemGetInfo gi{XR_TYPE_SYSTEM_GET_INFO};
        gi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
        XR_TRY(xrGetSystem(instance, &gi, &systemId));
        sysProps = {XR_TYPE_SYSTEM_PROPERTIES};
        XR_TRY(xrGetSystemProperties(instance, systemId, &sysProps));
        info("System: name='%s' vendorId=%u maxSwapchain=%ux%u maxLayers=%u tracking=(orient %d, pos %d)", sysProps.systemName,
             sysProps.vendorId, sysProps.graphicsProperties.maxSwapchainImageWidth, sysProps.graphicsProperties.maxSwapchainImageHeight,
             sysProps.graphicsProperties.maxLayerCount, (int)sysProps.trackingProperties.orientationTracking,
             (int)sysProps.trackingProperties.positionTracking);
        return true;
    }

    bool enumerate_view_configs() {
        uint32_t count = 0;
        XR_TRY(xrEnumerateViewConfigurations(instance, systemId, 0, &count, nullptr));
        std::vector<XrViewConfigurationType> types(count);
        XR_TRY(xrEnumerateViewConfigurations(instance, systemId, count, &count, types.data()));
        bool hasStereo = false;
        for (auto t : types) {
            info("View configuration: %d%s", (int)t, t == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO ? " (PRIMARY_STEREO)" : "");
            if (t == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO) hasStereo = true;
        }
        if (!hasStereo) { errorf("PRIMARY_STEREO not supported"); return false; }

        uint32_t vcount = 0;
        XR_TRY(xrEnumerateViewConfigurationViews(instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &vcount, nullptr));
        configViews.assign(vcount, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
        XR_TRY(xrEnumerateViewConfigurationViews(instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, vcount, &vcount, configViews.data()));
        for (uint32_t i = 0; i < vcount; ++i) {
            info("View[%u]: recommended %ux%u, max %ux%u, sampleCount %u", i, configViews[i].recommendedImageRectWidth,
                 configViews[i].recommendedImageRectHeight, configViews[i].maxImageRectWidth, configViews[i].maxImageRectHeight,
                 configViews[i].recommendedSwapchainSampleCount);
        }
        if (vcount != 2) { errorf("expected 2 stereo views, got %u", vcount); return false; }
        return true;
    }

    bool enumerate_blend_modes() {
        uint32_t n = 0;
        XR_TRY(xrEnumerateEnvironmentBlendModes(instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &n, nullptr));
        blendModes.assign(n, XR_ENVIRONMENT_BLEND_MODE_MAX_ENUM);
        XR_TRY(xrEnumerateEnvironmentBlendModes(instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, n, &n, blendModes.data()));
        std::string s;
        for (auto m : blendModes) { if (!s.empty()) s += ", "; s += blend_name(m); }
        info("Blend modes: %s", s.c_str());

        if (!blend_from_string(opt.blend, &blendMode)) { errorf("unknown --blend %s", opt.blend.c_str()); return false; }
        if (std::find(blendModes.begin(), blendModes.end(), blendMode) == blendModes.end()) {
            errorf("requested blend mode %s is NOT in the runtime list", blend_name(blendMode));
            return false;
        }
        return true;
    }

    bool enumerate_formats_and_choose() {
        uint32_t fc = 0;
        XR_TRY(xrEnumerateSwapchainFormats(session, 0, &fc, nullptr));
        formats.resize(fc);
        XR_TRY(xrEnumerateSwapchainFormats(session, fc, &fc, formats.data()));
        char buf[64];
        info("Swapchain formats (%u):", fc);
        for (auto f : formats) info("  %lld (%s)", (long long)f, dxgi_format_name(f, buf, sizeof(buf)));

        // choose format
        int64_t want = 0;
        if (opt.format == "auto") {
            const int64_t prefs[] = {29, 91, 28, 87};  // RGBA8_SRGB, BGRA8_SRGB, RGBA8, BGRA8
            for (auto p : prefs) {
                if (std::find(formats.begin(), formats.end(), p) != formats.end()) { want = p; break; }
            }
        } else if (opt.format == "rgba8_srgb") want = 29;
        else if (opt.format == "bgra8_srgb") want = 91;
        else if (opt.format == "rgba8") want = 28;
        else if (opt.format == "bgra8") want = 87;
        else { errorf("unknown --format %s", opt.format.c_str()); return false; }

        if (want == 0 || std::find(formats.begin(), formats.end(), want) == formats.end()) {
            errorf("no suitable alpha-capable swapchain format found (wanted %lld)", (long long)want);
            return false;
        }
        chosenFormat = want;
        info("Chosen swapchain format: %lld (%s); environmentBlendMode = %s", (long long)chosenFormat,
             dxgi_format_name(chosenFormat, buf, sizeof(buf)), blend_name(blendMode));
        return true;
    }

    static const char* dxgi_format_name(int64_t f, char* buf, size_t n) {
        const char* name = "?";
        switch (f) {
            case 28: name = "R8G8B8A8_UNORM"; break;
            case 29: name = "R8G8B8A8_UNORM_SRGB"; break;
            case 87: name = "B8G8R8A8_UNORM"; break;
            case 91: name = "B8G8R8A8_UNORM_SRGB"; break;
            case 10: name = "R16G16B16A16_FLOAT"; break;
            case 11: name = "R16G16B16A16_UNORM"; break;
            case 2: name = "R32G32B32A32_FLOAT"; break;
            default: break;
        }
        _snprintf_s(buf, n, _TRUNCATE, "%s", name);
        return buf;
    }

    bool create_device() {
        PFN_xrGetD3D11GraphicsRequirementsKHR pfnGetReqs = nullptr;
        XR_TRY(xrGetInstanceProcAddr(instance, "xrGetD3D11GraphicsRequirementsKHR", (PFN_xrVoidFunction*)&pfnGetReqs));
        if (!pfnGetReqs) { errorf("xrGetD3D11GraphicsRequirementsKHR not available"); return false; }
        XrGraphicsRequirementsD3D11KHR reqs{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
        XR_TRY(pfnGetReqs(instance, systemId, &reqs));

        HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&dxgiFactory));
        if (FAILED(hr)) { errorf("CreateDXGIFactory1 failed hr=0x%08lx", (unsigned long)hr); return false; }
        ComPtr<IDXGIAdapter1> chosen;
        for (UINT i = 0;; ++i) {
            ComPtr<IDXGIAdapter1> a;
            if (dxgiFactory->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_ADAPTER_DESC1 desc{};
            a->GetDesc1(&desc);
            if (desc.AdapterLuid.LowPart == reqs.adapterLuid.LowPart && desc.AdapterLuid.HighPart == reqs.adapterLuid.HighPart) {
                chosen = a;
                info("D3D11 adapter: '%ls' (LUID %08lx:%08lx), minFeatureLevel=0x%x", desc.Description,
                     (unsigned long)desc.AdapterLuid.HighPart, (unsigned long)desc.AdapterLuid.LowPart, (unsigned)reqs.minFeatureLevel);
                break;
            }
        }
        if (!chosen) { errorf("no DXGI adapter matches runtime adapter LUID"); return false; }

        const D3D_FEATURE_LEVEL allLevels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                              D3D_FEATURE_LEVEL_10_0};
        std::vector<D3D_FEATURE_LEVEL> levels;
        for (auto fl : allLevels) {
            if (fl >= reqs.minFeatureLevel) levels.push_back(fl);
        }
        if (levels.empty()) levels.push_back(reqs.minFeatureLevel);

        bool wantDebug = false;
        {
            wchar_t v[8];
            if (GetEnvironmentVariableW(L"PSP_D3D11_DEBUG", v, 8) > 0) wantDebug = true;
        }
        D3D_FEATURE_LEVEL got = D3D_FEATURE_LEVEL_11_0;
        hr = D3D11CreateDevice(chosen.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, wantDebug ? D3D11_CREATE_DEVICE_DEBUG : 0,
                               levels.data(), (UINT)levels.size(), D3D11_SDK_VERSION, &device, &got, &context);
        if (FAILED(hr) && wantDebug) {
            info("D3D11 debug device creation failed (hr=0x%08lx); retrying without debug (is 'Graphics Tools' installed?)", (unsigned long)hr);
            hr = D3D11CreateDevice(chosen.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, levels.data(), (UINT)levels.size(),
                                   D3D11_SDK_VERSION, &device, &got, &context);
        }
        if (FAILED(hr)) { errorf("D3D11CreateDevice failed hr=0x%08lx", (unsigned long)hr); return false; }
        info("D3D11 device created (feature level 0x%x)", (unsigned)got);
        return true;
    }

    bool create_session() {
        XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};
        binding.device = device.Get();
        XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
        sci.next = &binding;
        sci.createFlags = 0;
        sci.systemId = systemId;
        XR_TRY(xrCreateSession(instance, &sci, &session));

        XrReferenceSpaceCreateInfo rsi{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        rsi.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
        rsi.poseInReferenceSpace.orientation.w = 1.0f;
        XR_TRY(xrCreateReferenceSpace(session, &rsi, &localSpace));
        info("Session created; reference space LOCAL created");
        return true;
    }

    bool create_swapchain(EyeSwapchain& out, uint32_t width, uint32_t height, uint32_t arraySize) {
        XrSwapchainCreateInfo sci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        sci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
        sci.format = chosenFormat;
        sci.sampleCount = 1;
        sci.width = width;
        sci.height = height;
        sci.faceCount = 1;
        sci.arraySize = arraySize;
        sci.mipCount = 1;
        XR_TRY(xrCreateSwapchain(session, &sci, &out.sc));
        out.format = chosenFormat;
        out.width = width;
        out.height = height;
        out.arraySize = arraySize;

        uint32_t ic = 0;
        XR_TRY(xrEnumerateSwapchainImages(out.sc, 0, &ic, nullptr));
        std::vector<XrSwapchainImageD3D11KHR> images(ic, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
        XR_TRY(xrEnumerateSwapchainImages(out.sc, ic, &ic, reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data())));

        out.rtvs.clear();
        out.rtvs.resize((size_t)ic * arraySize);
        for (uint32_t i = 0; i < ic; ++i) {
            for (uint32_t eye = 0; eye < arraySize; ++eye) {
                D3D11_RENDER_TARGET_VIEW_DESC d{};
                d.Format = static_cast<DXGI_FORMAT>(chosenFormat);
                if (arraySize == 2) {
                    d.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
                    d.Texture2DArray.MipSlice = 0;
                    d.Texture2DArray.FirstArraySlice = eye;
                    d.Texture2DArray.ArraySize = 1;
                } else {
                    d.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
                    d.Texture2D.MipSlice = 0;
                }
                ComPtr<ID3D11RenderTargetView> rtv;
                HRESULT hr = device->CreateRenderTargetView(images[i].texture, &d, &rtv);
                if (FAILED(hr)) { errorf("CreateRenderTargetView failed hr=0x%08lx (image %u eye %u)", (unsigned long)hr, i, eye); return false; }
                out.rtvs[(size_t)i * arraySize + eye] = rtv;
            }
        }
        info("Swapchain created: %ux%u arraySize=%u format=%lld images=%u", width, height, arraySize, (long long)chosenFormat, ic);
        return true;
    }

    bool create_swapchains() {
        const uint32_t recW = configViews[0].recommendedImageRectWidth;
        const uint32_t recH = configViews[0].recommendedImageRectHeight;
        uint32_t w = (uint32_t)((uint64_t)recW * (uint64_t)opt.scalePct / 100);
        uint32_t h = (uint32_t)((uint64_t)recH * (uint64_t)opt.scalePct / 100);
        w = std::max<uint32_t>(16, std::min<uint32_t>(w, configViews[0].maxImageRectWidth));
        h = std::max<uint32_t>(16, std::min<uint32_t>(h, configViews[0].maxImageRectHeight));
        info("Swapchain size: %ux%u/eye (recommended %ux%u, scale %d%%)", w, h, recW, recH, opt.scalePct);

        if (opt.arrayMode == 2) {
            return create_swapchain(sharedSc, w, h, 2);
        }
        return create_swapchain(leftSc, w, h, 1) && create_swapchain(rightSc, w, h, 1);
    }

    bool create_pipeline() {
        ComPtr<ID3DBlob> blob, err;
        HRESULT hr = D3DCompile(kShaderSource, strlen(kShaderSource), "psp_testapp.hlsl", nullptr, nullptr, "VSMain", "vs_5_0",
                                D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err);
        if (FAILED(hr)) {
            errorf("VS compile failed: %s", err ? (const char*)err->GetBufferPointer() : "?");
            return false;
        }
        hr = device->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &vs);
        if (FAILED(hr)) { errorf("CreateVertexShader failed hr=0x%08lx", (unsigned long)hr); return false; }

        blob.Reset(); err.Reset();
        hr = D3DCompile(kShaderSource, strlen(kShaderSource), "psp_testapp.hlsl", nullptr, nullptr, "PSMain", "ps_5_0",
                        D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err);
        if (FAILED(hr)) {
            errorf("PS compile failed: %s", err ? (const char*)err->GetBufferPointer() : "?");
            return false;
        }
        hr = device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &ps);
        if (FAILED(hr)) { errorf("CreatePixelShader failed hr=0x%08lx", (unsigned long)hr); return false; }

        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = sizeof(ShaderParams);
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        hr = device->CreateBuffer(&bd, nullptr, &cbuffer);
        if (FAILED(hr)) { errorf("CreateBuffer(cbuffer) failed hr=0x%08lx", (unsigned long)hr); return false; }

        if (opt.dirtyState) {
            D3D11_RASTERIZER_DESC rd{};
            rd.FillMode = D3D11_FILL_SOLID;
            rd.CullMode = D3D11_CULL_FRONT;
            rd.FrontCounterClockwise = TRUE;
            rd.DepthClipEnable = FALSE;
            rd.ScissorEnable = TRUE;
            hr = device->CreateRasterizerState(&rd, &dirtyRas);
            if (FAILED(hr)) { errorf("CreateRasterizerState(dirty) failed hr=0x%08lx", (unsigned long)hr); return false; }
        }
        return true;
    }

    // ---- rendering ----

    void render_eye(ID3D11RenderTargetView* rtv, uint32_t w, uint32_t h, int eye, double timeSec) {
        ShaderParams p{};
        p.hole[0] = opt.holeX; p.hole[1] = opt.holeY; p.hole[2] = opt.holeW; p.hole[3] = opt.holeH;
        p.p0[0] = opt.alphaIn; p.p0[1] = opt.alphaOut; p.p0[2] = opt.feather; p.p0[3] = (float)opt.mode;
        p.p1[0] = (float)timeSec; p.p1[1] = (float)w / (float)std::max<uint32_t>(1, h); p.p1[2] = (float)eye; p.p1[3] = 0.0f;
        context->UpdateSubresource(cbuffer.Get(), 0, nullptr, &p, 0, 0);

        D3D11_VIEWPORT vp{};
        vp.Width = (float)w;
        vp.Height = (float)h;
        vp.MaxDepth = 1.0f;
        context->RSSetState(nullptr);              // back to default rasterizer for the app's own draw
        context->OMSetDepthStencilState(nullptr, 0);
        context->RSSetViewports(1, &vp);
        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs.Get(), nullptr, 0);
        context->PSSetShader(ps.Get(), nullptr, 0);
        ID3D11Buffer* cbs[1] = {cbuffer.Get()};
        context->PSSetConstantBuffers(0, 1, cbs);
        ID3D11RenderTargetView* rtvs[1] = {rtv};
        context->OMSetRenderTargets(1, rtvs, nullptr);
        context->Draw(3, 0);
    }

    bool locate_views(XrTime displayTime, XrView outViews[2]) {
        outViews[0] = {XR_TYPE_VIEW};
        outViews[1] = {XR_TYPE_VIEW};
        XrViewState vstate{XR_TYPE_VIEW_STATE};
        XrViewLocateInfo vli{XR_TYPE_VIEW_LOCATE_INFO};
        vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        vli.displayTime = displayTime;
        vli.space = localSpace;
        uint32_t viewCount = 0;
        XR_TRY(xrLocateViews(session, &vli, &vstate, 2, &viewCount, outViews));
        if (viewCount != 2) return false;
        if ((vstate.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT) == 0 || (vstate.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) == 0) return false;
        return true;
    }

    bool acquire_and_wait(XrSwapchain sc, uint32_t* index) {
        XR_TRY(xrAcquireSwapchainImage(sc, nullptr, index));
        XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wi.timeout = XR_INFINITE_DURATION;
        XR_TRY(xrWaitSwapchainImage(sc, &wi));
        return true;
    }

    double now_sec(const std::chrono::steady_clock::time_point& t0) const {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    }

    // Returns false on fatal error; sets exitRequested to stop the loop cleanly.
    bool run() {
        const auto t0 = std::chrono::steady_clock::now();
        uint64_t frame = 0, rendered = 0;
        bool exitRequested = false;
        auto lastReport = t0;
        uint64_t lastReportFrame = 0;
        bool loggedFirstEndFrame = false;

        while (!exitRequested) {
            // ---- events ----
            for (;;) {
                XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
                const XrResult er = xrPollEvent(instance, &ev);
                if (er == XR_EVENT_UNAVAILABLE) break;
                if (XR_FAILED(er)) {
                    char b[XR_MAX_RESULT_STRING_SIZE + 32];
                    errorf("xrPollEvent failed: %s", xr_text(er, b, sizeof(b)));
                    exitRequested = true;
                    break;
                }
                if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                    const auto* sc = reinterpret_cast<const XrEventDataSessionStateChanged*>(&ev);
                    info("Session state -> %s", state_name(sc->state));
                    if (sc->state == XR_SESSION_STATE_READY) {
                        XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
                        bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                        XR_TRY(xrBeginSession(session, &bi));
                        sessionRunning = true;
                        info("xrBeginSession ok");
                    } else if (sc->state == XR_SESSION_STATE_STOPPING) {
                        sessionRunning = false;
                        XR_TRY(xrEndSession(session));
                        info("xrEndSession ok");
                    } else if (sc->state == XR_SESSION_STATE_EXITING || sc->state == XR_SESSION_STATE_LOSS_PENDING) {
                        exitRequested = true;
                    }
                } else if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
                    info("instance loss pending");
                    exitRequested = true;
                }
            }
            if (exitRequested) break;

            const double elapsed = now_sec(t0);
            if (opt.seconds > 0.0 && elapsed >= opt.seconds) {
                info("auto-exit after %.1f s", elapsed);
                break;
            }
            // ESC in the console window stops the app (optional convenience).
            if (GetConsoleWindow() != nullptr && GetForegroundWindow() == GetConsoleWindow() &&
                (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0) {
                info("ESC pressed in console; exiting");
                break;
            }

            // ---- frame ----
            XrFrameWaitInfo fwi{XR_TYPE_FRAME_WAIT_INFO};
            XrFrameState fs{XR_TYPE_FRAME_STATE};
            XR_TRY(xrWaitFrame(session, &fwi, &fs));
            XrFrameBeginInfo fbi{XR_TYPE_FRAME_BEGIN_INFO};
            XR_TRY(xrBeginFrame(session, &fbi));

            XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
            if (opt.layerFlags == "alpha") {
                layer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT | XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
            } else if (opt.layerFlags == "alpha-premul") {
                layer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
            } else {
                layer.layerFlags = 0;
            }
            std::vector<XrCompositionLayerProjectionView> projViews;
            bool haveLayer = false;

            if (fs.shouldRender == XR_TRUE && sessionRunning) {
                XrView views[2];
                if (locate_views(fs.predictedDisplayTime, views)) {
                    if (opt.arrayMode == 2) {
                        uint32_t img = 0;
                        if (!acquire_and_wait(sharedSc.sc, &img)) { exitRequested = true; break; }
                        render_eye(sharedSc.rtvs[(size_t)img * 2 + 0].Get(), sharedSc.width, sharedSc.height, 0, elapsed);
                        render_eye(sharedSc.rtvs[(size_t)img * 2 + 1].Get(), sharedSc.width, sharedSc.height, 1, elapsed);
                        if (dirtyRas) {
                            D3D11_RECT sr{0, 0, 1, 1};
                            context->RSSetState(dirtyRas.Get());
                            context->RSSetScissorRects(1, &sr);
                        }
                        XR_TRY(xrReleaseSwapchainImage(sharedSc.sc, nullptr));

                        projViews.assign(2, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW});
                        for (uint32_t eye = 0; eye < 2; ++eye) {
                            projViews[eye].pose = views[eye].pose;
                            projViews[eye].fov = views[eye].fov;
                            projViews[eye].subImage.swapchain = sharedSc.sc;
                            projViews[eye].subImage.imageRect.offset = {0, 0};
                            projViews[eye].subImage.imageRect.extent = {(int32_t)sharedSc.width, (int32_t)sharedSc.height};
                            projViews[eye].subImage.imageArrayIndex = eye;
                        }
                        layer.space = localSpace;
                        layer.viewCount = 2;
                        layer.views = projViews.data();
                        haveLayer = true;
                        rendered++;
                    } else {
                        uint32_t imgL = 0, imgR = 0;
                        if (!acquire_and_wait(leftSc.sc, &imgL)) { exitRequested = true; break; }
                        if (!acquire_and_wait(rightSc.sc, &imgR)) { exitRequested = true; break; }
                        render_eye(leftSc.rtvs[imgL].Get(), leftSc.width, leftSc.height, 0, elapsed);
                        render_eye(rightSc.rtvs[imgR].Get(), rightSc.width, rightSc.height, 1, elapsed);
                        if (dirtyRas) {
                            D3D11_RECT sr{0, 0, 1, 1};
                            context->RSSetState(dirtyRas.Get());
                            context->RSSetScissorRects(1, &sr);
                        }
                        XR_TRY(xrReleaseSwapchainImage(leftSc.sc, nullptr));
                        XR_TRY(xrReleaseSwapchainImage(rightSc.sc, nullptr));

                        projViews.assign(2, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW});
                        projViews[0].subImage.swapchain = leftSc.sc;
                        projViews[0].subImage.imageRect.offset = {0, 0};
                        projViews[0].subImage.imageRect.extent = {(int32_t)leftSc.width, (int32_t)leftSc.height};
                        projViews[0].subImage.imageArrayIndex = 0;
                        projViews[1].subImage.swapchain = rightSc.sc;
                        projViews[1].subImage.imageRect.offset = {0, 0};
                        projViews[1].subImage.imageRect.extent = {(int32_t)rightSc.width, (int32_t)rightSc.height};
                        projViews[1].subImage.imageArrayIndex = 0;
                        for (uint32_t eye = 0; eye < 2; ++eye) {
                            projViews[eye].pose = views[eye].pose;
                            projViews[eye].fov = views[eye].fov;
                        }
                        layer.space = localSpace;
                        layer.viewCount = 2;
                        layer.views = projViews.data();
                        haveLayer = true;
                        rendered++;
                    }
                }
            }

            XrCompositionLayerBaseHeader* layerPtrs[1] = {reinterpret_cast<XrCompositionLayerBaseHeader*>(&layer)};
            XrFrameEndInfo fei{XR_TYPE_FRAME_END_INFO};
            fei.displayTime = fs.predictedDisplayTime;
            fei.environmentBlendMode = blendMode;
            fei.layerCount = haveLayer ? 1 : 0;
            fei.layers = haveLayer ? layerPtrs : nullptr;
            const XrResult endRes = xrEndFrame(session, &fei);
            if (!loggedFirstEndFrame) {
                char b[XR_MAX_RESULT_STRING_SIZE + 32];
                info("first xrEndFrame: blend=%s layers=%u shouldRender=%d -> %s", blend_name(blendMode), fei.layerCount,
                     (int)fs.shouldRender, xr_text(endRes, b, sizeof(b)));
                loggedFirstEndFrame = true;
            }
            if (XR_FAILED(endRes)) {
                char b[XR_MAX_RESULT_STRING_SIZE + 32];
                errorf("xrEndFrame failed at frame %llu: %s", (unsigned long long)frame, xr_text(endRes, b, sizeof(b)));
                return false;
            }
            frame++;

            const auto now = std::chrono::steady_clock::now();
            if (std::chrono::duration<double>(now - lastReport).count() >= 3.0) {
                const double dt = std::chrono::duration<double>(now - lastReport).count();
                info("frames=%llu rendered=%llu fps=%.1f blend=%s mode=%d", (unsigned long long)frame,
                     (unsigned long long)rendered, (double)(frame - lastReportFrame) / dt, blend_name(blendMode), opt.mode);
                lastReport = now;
                lastReportFrame = frame;
            }
        }
        return true;
    }

    void shutdown() {
        // Destroy session children (swapchains, spaces) before the session itself.
        for (EyeSwapchain* sc : {&sharedSc, &leftSc, &rightSc}) {
            sc->rtvs.clear();
            if (sc->sc != XR_NULL_HANDLE) { xrDestroySwapchain(sc->sc); sc->sc = XR_NULL_HANDLE; }
        }
        if (localSpace != XR_NULL_HANDLE) { xrDestroySpace(localSpace); localSpace = XR_NULL_HANDLE; }
        if (session != XR_NULL_HANDLE) {
            if (sessionRunning) {
                xrEndSession(session);
                sessionRunning = false;
            }
            xrDestroySession(session);
            session = XR_NULL_HANDLE;
        }
        vs.Reset(); ps.Reset(); cbuffer.Reset();
        context.Reset(); device.Reset(); dxgiFactory.Reset();
        if (instance != XR_NULL_HANDLE) {
            xrDestroyInstance(instance);
            g_logInstance = XR_NULL_HANDLE;
            instance = XR_NULL_HANDLE;
        }
    }

    bool setup() {
        if (!create_instance()) return false;
        if (!get_system()) return false;
        if (!enumerate_view_configs()) return false;
        if (!enumerate_blend_modes()) return false;
        if (opt.listOnly) return true;
        // The session is needed before xrEnumerateSwapchainFormats.
        if (!create_device()) return false;
        if (!create_session()) return false;
        if (!enumerate_formats_and_choose()) return false;
        if (!create_swapchains()) return false;
        if (!create_pipeline()) return false;
        return true;
    }
};

}  // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    psp::log_init(L"testapp.log");
    Options opt;
    if (!parse_options(argc, argv, opt)) return 2;

    App app;
    app.opt = opt;
    printf("[testapp] log file: %ls\n", psp::log_file_path().c_str());
    info("psp_testapp starting: mode=%d blend=%s layerFlags=%s array=%d format=%s seconds=%.1f%s", opt.mode, opt.blend.c_str(),
         opt.layerFlags.c_str(), opt.arrayMode, opt.format.c_str(), opt.seconds, opt.listOnly ? " (list only)" : "");

    if (!app.setup()) {
        app.shutdown();
        return 1;
    }
    if (opt.listOnly) {
        info("--list done");
        app.shutdown();
        return 0;
    }
    const bool ok = app.run();
    app.shutdown();
    info("psp_testapp exit (%s)", ok ? "ok" : "error");
    return ok ? 0 : 1;
}
