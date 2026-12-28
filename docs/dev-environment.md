# PSP Desk Portal 开发环境搭建指南

> 范围（2026-12-27 确认）：**PC 端 OpenXR 隐式 API 层（C++ / D3D11）**，跑在 **PICO XR 运行时（PicoStreamingXR，PICO Connect 20.6.7）** + **iRacing（OpenXR 显示模式，D3D11）** + **PICO Space Pro（PICO OS 6）** 上。
> 不做：头显端 App、Android/PICO Unity SDK、相机帧采集、Virtual Desktop / VDXR、D3D12、Vulkan。

---

## 0. 一句话总览

开发全部在一个 **Windows 11 x64 PC** 上完成（就用你现在跑 iRacing + PICO Connect 的那台机器，最好不过）：

```
[Windows 11 x64 开发机]
   Visual Studio 2022 (MSVC v143, C++20) + Windows SDK (D3D11) + CMake + Git
   OpenXR-SDK（头文件 + loader）+ 自写/开源参考层
        │
        ├─ psp_testapp.exe   ← 自己的最小 D3D11 OpenXR 测试程序（调试层的主战场）
        ├─ pspportal_layer.dll + .json（OpenXR 隐式层，注册到 HKLM）
        └─ psp_launcher.exe  ← 预检 + 启动 iRacing + 管理 ini / 层开关
        │
   PICO Connect 20.6.7（PicoStreamingXR 运行时）── Wi-Fi/USB ──► PICO Space Pro（PICO Connect 头显端，原样）
   iRacing（iRacing UI 里选 OpenXR 显示模式）
```

**头显端不需要任何开发**：不装 APK，不用 adb，不用 PICO 开发者模式（开了也无妨），不需要 PICO SDK / Unity / Spatial SDK。头显上保持你现在的 PICO Connect 设置即可。

---

---

## 0.5 本机现状体检（2026-12-27，已核对 Windows 盘）

### 已有（不用再装）

| 项目 | 实测 |
|---|---|
| Visual Studio 2022 Community | 17.14.12（`C:\Program Files\Microsoft Visual Studio\2022\Community`）；MSVC v143 **14.44.35207** + 14.38；MSBuild；**VC.CMake.Project**（内置 CMake **3.31.6**、Ninja **1.12.1**）；LLVM/Clang；基础原生调试器（`vsdebugeng.dll`）；VC Redist |
| Windows SDK | **10.0.22621.0**（`d3d11.h`、`dxgi.lib`、`d3d11.lib`、`d3dcompiler.lib`、`fxc.exe`、`dxc.exe`、`signtool.exe` 齐全） |
| 系统 | Windows 11 x64，build 10.0.26300.9711 |
| Git / Python | Git 2.56.1（`C:\Program Files\Git`）；Python 3.10（`C:\Program Files\Python310`）+ `py` 启动器 |
| PICO 串流栈 | **PICO Streaming Service 2.5.6.7**（`C:\Program Files\PICO Streaming Service`）；**PICO XR Runtime 1.1.46** 位于 `...\openxr_runtime_pc\PicoStreamingXRRuntime`（含 `add_streaming_runtime.bat` / `change_runtime_to_steamvr.bat`）；`HKLM\SOFTWARE\Khronos\OpenXR\1\ActiveRuntime` **已指向它** |
| 已有 OpenXR 隐式层（需共存） | OpenKneeboard（启用）、**Edge Overlays**（启用）、SpaceRoachVR OpenXR Capture Layer（启用）、Virtual Desktop `openxr-oculus-compatibility`（启用，无 VD 时无实际作用）；OpenXR-Toolkit（禁用）；无残留 `iracing_probe_shim` 注册 |
| iRacing | `H:\SteamLibrary\steamapps\common\iRacing\iRacingSim64DX11.exe`；`C:\Users\ckhoi\Documents\iRacing\rendererDX11OpenXR.ini`：`OpenXREnabled=1`、`AllowEyeTracking=1`、`FoveatedOuterPctRes=50`、`ResolutionScalePct=100`、**`DepthLayerExtensionEnabled=1`**（当前值，正常游玩中） |
| 之前的自研层参考 | `F:\Worktemp\pico_xr_probe_shim\`：OpenXR 头文件（`include\openxr`）、一个已编译的隐式层（manifest + `xrNegotiateLoaderApiLayerInterface` 样板）、`cl.exe` 构建脚本、`test_probe.exe`；可当 Hello Layer 的脚手架参考 |
| GPU / CPU | RTX 5090 D v2 / Ryzen 7 9700X（2026-12-23 报告记录）——性能充足 |

### 环境准备进度（2026-12-27 更新：OpenXR SDK + hello_xr 已完成）

| # | 项目 | 状态 / 说明 |
|---|---|---|
| 1 | **Khronos OpenXR-SDK-Source（release-1.1.65）** | ✅ 已就位于 **`third_party\OpenXR-SDK-Source`**（含子模块）；构建目录 `build\openxr-sdk`；`hello_xr.exe` 已生成：**`build\openxr-sdk\src\tests\hello_xr\Release\hello_xr.exe`**（静态链接 loader，无外部 DLL 依赖）。重建：`scripts\build_hello_xr.bat`（自动找 VS 自带 CMake，x64 Release，仅构建 `hello_xr` 目标） |
| 2 | **Windows「图形工具」可选功能**（D3D11 调试层，`d3d11sdklayers.dll` 当前仍缺） | ⏳ 需要管理员：双击 **`scripts\install_graphics_tools.cmd`**（自动 UAC 提权，装 `Tools.Graphics.DirectX~~~~0.0.1.0`）；纯可选，不装也能开发 |
| 3 | **OpenXR Explorer** | ⏳ 可选：Microsoft Store 搜 “OpenXR Explorer”（hello_xr 已能打印同样的运行时信息，没它也能干活） |
| 4 | **OpenXR-Tracing v1.7.0**（ETW 抓 OpenXR 调用） | ✅ 已下载到 **`third_party\OpenXR-Tracing-v1.7.0`**（未注册）。用时（管理员）：`install.ps1 -Mode First`；用完 `install.ps1 -Mode Disable`。注意它是 2023 年的旧层（OpenXR 1.0.34），与 PicoStreamingXR 1.1.46/iRacing 联用前先小测 |
| 5 | RenderDoc / PIX on Windows | 可选，未装；只用于 `psp_testapp`，**绝不挂 iRacing** |
| 6 | vcpkg | 可不装：依赖用 CMake FetchContent / git submodule |
| 7 | VS「C++ 诊断工具 / 性能分析」组件 | 可选；基础原生调试已可用 |
| 8 | CMake / Ninja 不在全局 PATH | 注意项：用 “x64 Native Tools Command Prompt for VS 2022”，或把 VS 目录里的 CMake/Ninja 加进 PATH（`scripts\build_hello_xr.bat` 已直接引用 VS 自带 CMake） |
| 9 | 代码签名证书（Authenticode） | 发布前必需；开发期不阻塞 |
| 10 | **项目骨架：Hello Layer + psp_testapp** | ✅ 已完成并通过实测（2026-12-27）：`scripts\build_portal.bat` → `build\portal\portal\layer\pspportal_layer.dll`（+ json）与 `build\portal\portal\testapp\psp_testapp.exe`；详见 **`docs\hello-layer.md`**。Hello Layer 已通过显式环境变量加载、挂钩并记录了 testapp 的整个 session（ALPHA_BLEND 被接受、4320×4320×2 swapchain、932 帧 / ~75 fps）；隐式层注册脚本 `scripts\layer_register.cmd` / `layer_unregister.cmd` 已就绪（尚未注册到注册表） |

### 仓库内环境资产（都在 F: 盘项目仓库，未写 C: 盘）

```
F:\Worktemp\psp_desk_portal\
├─ third_party\
│  ├─ OpenXR-SDK-Source\              # Khronos SDK release-1.1.65（30 MB）
│  └─ OpenXR-Tracing-v1.7.0\           # ETW tracing 层（未注册）
├─ build\
│  ├─ openxr-sdk\                      # SDK 构建目录（hello_xr Release 产物在 src\tests\hello_xr\Release\）
│  └─ hello_xr_smoke.out / .err / hello_xr_run2.out   # 冒烟测试日志
├─ scripts\
│  ├─ build_hello_xr.bat                # 配置 + 构建 hello_xr（x64 Release）
│  ├─ run_hello_xr.bat                  # 在控制台窗口里运行 hello_xr -g D3D11（保持“按任意键退出”可用）
│  ├─ install_graphics_tools.cmd/.ps1   # 管理员安装“图形工具”（可选）
│  └─ ...
├─ docs\dev-environment.md
└─ research\...
```

### hello_xr 冒烟测试结果（2026-12-27 16:29，本机）

用 `hello_xr.exe -g D3D11` 实际跑了一次（无头显连接状态），输出/日志确认：

- `Instance RuntimeName=PICO XR Runtime RuntimeVersion=1.1.46`——**SDK 测试程序 → PicoStreamingXR 链路通**；
- `Available Layers: (4)`（= 本机 4 个启用的第三方隐式层）；
- `Environment Blend Mode`：**OPAQUE（选中）/ ADDITIVE / ALPHA_BLEND 三种都列出**——PicoStreamingXR 明确声明支持 `XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND`（H1 的前置条件成立，具体到 iRacing 的行为待 S-iR1 实测）；
- `Depth submission supported (XR_KHR_composition_layer_depth)`；
- `System Properties: Name=pico VendorId=122`，`MaxWidth=16384 MaxHeight=16384 MaxLayers=16`；
- 创建双眼 color+depth swapchain：**4320×4320/眼**，format 29（`XR_TYPE_SWAPCHAIN_CREATE_INFO` 日志：format 29，arraySize 1，image length 3）；
- 运行时日志：`xrCreateInstance:1.0.65,HelloXR`，请求 `XR_KHR_D3D11_enable` + `XR_KHR_composition_layer_depth`；`xrCreateSession` D3D11 成功。
- **两个“提前退出”的原因（不是崩溃）**：
  1. hello_xr 启动时开线程 `Press any key to shutdown...`（`getchar()`）。用隐藏/无控制台方式启动时 stdin 立即 EOF → 主循环很快退出。→ 请用 **`scripts\run_hello_xr.bat`**（在真实控制台窗口里运行）或手动在 cmd 窗口里执行；
  2. 测试时 PICO Connect **没连头显**，`PSOpenXR.log` 里 `DoStreamingConnect ... streaming service_connect failed` / `connect 127.0.0.1:54000 refused` → 看不到头显画面是预期的。**先连好 PICO Connect + Space Pro，再运行 `scripts\run_hello_xr.bat`**，应能看到经典 hello_xr 场景（漂浮的彩色几何体 + 手柄射线）。

### 两条与本机现状有关的提醒

- **`DepthLayerExtensionEnabled` 现在是 `1`**（且你游玩正常）——不要照搬“必须改 0”的说法。先保持 `1`；只有出现透视窗被遮挡/水波纹/性能问题时再测 `0`（到时改 ini 并备份）。
- PICO 运行时路径是新版布局 `C:\Program Files\PICO Streaming Service\openxr_runtime_pc\PicoStreamingXRRuntime`（切换脚本 `add_streaming_runtime.bat` 在运行时目录里；旧文档里的 `PICO Connect\openvr_driver\resources\ps_xrt` 路径不适用于本机）。
- 本机已启用 4 个第三方隐式层（OpenKneeboard、Edge Overlays、SpaceRoachVR Capture、VD oculus-compat）——说明 PicoStreamingXR 下第三方 OpenXR 层工作正常（你的体感验证）；我们的层要与它们共存：**只动自己的层，不读/不改别人的 swapchain**，并做「多层共存」回归测试。

## 1. 硬件与系统

| 项目 | 要求 | 备注 |
|---|---|---|
| 开发机 | Windows 11 x64（Win10 22H2+ 也可） | 与游戏 PC 同一台最省事（PICO Connect、iRacing、头显配对都现成） |
| GPU | NVIDIA RTX（建议 4070 及以上；Space Pro 5K/眼 + 90 Hz + 编码） | 你现有能正常 iRacing + PicoStreamingXR 的机器即可 |
| 头显 | PICO Space Pro + PICO Connect 20.6.7（已正常游玩 iRacing + foveated/眼追） | 头显端不做改动 |
| 磁盘 | 预留 30 GB+（VS + SDK + 缓存 + 构建产物） | SSD |
| 权限 | 本地管理员（安装 VS、写 `HKLM` 注册 OpenXR 层、改 iRacing ini） | 日常调试可不用管理员，注册/反注册层时才需要 |

---

## 2. 软件清单

### 2.1 必装

| 软件 | 版本 / 选项 | 用途 |
|---|---|---|
| **Visual Studio 2022**（Community 即可） | 工作负载：**使用 C++ 的桌面开发**（MSVC v143 x64/x86 生成工具、Windows 11 SDK、C++ CMake 工具、可选 vcpkg） | 编译 x64 DLL / EXE；IDE 调试（层调试主要靠它） |
| **Windows SDK** | 随 VS 安装（如 10.0.26100+） | D3D11 / DXGI / D3DCompiler 头文件与库（`d3d11.lib`、`dxgi.lib`、`d3dcompiler.lib`） |
| **CMake + Ninja**（或 VS 自带 CMake 集成） | CMake ≥ 3.24，Ninja 可选 | 构建；建议 `CMakePresets.json` 统一 x64 + MSVC |
| **Git for Windows** | 最新 | 源码管理；拉取 OpenXR-SDK / 参考项目 |
| **Python 3** | 3.10+ | 构建脚本 / OpenXR-SDK 构建辅助 / 小工具 |
| **Windows“图形工具”（Graphics Tools，可选功能）** | 设置 → 系统 → 可选功能 → 图形工具（或 `DISM /Online /Add-Capability /CapabilityName:Tools.Graphics.DirectX~~~~0.0.1.0`） | D3D11 调试层（`D3D11_CREATE_DEVICE_DEBUG`）；排查 swapchain/资源问题 |
| **Khronos OpenXR-SDK / OpenXR-SDK-Source** | 最新 1.1.x（`github.com/KhronosGroup/OpenXR-SDK-Source`） | `openxr.h` / `openxr_platform.h` / `openxr_loader.lib`；参考层 `src/api_layers/api_dump`；测试程序基底 `src/tests/hello_xr`（含 D3D11） |
| **OpenXR Explorer**（Microsoft） | Microsoft Store / GitHub | 看当前 ActiveRuntime 是不是 `PicoStreamingXR`、运行时暴露的扩展、`xrEnumerateEnvironmentBlendModes` 结果 |

### 2.2 强烈建议

| 工具 | 用途 |
|---|---|
| **OpenXR-Tracing**（`github.com/fredemmott/OpenXR-Tracing`） | 抓 iRacing 的 OpenXR 调用轨迹：它提交了哪些层、swapchain 格式/尺寸/数组层数、启用了哪些扩展、`xrEndFrame` 参数——写层前先看清楚游戏在干什么。若与 PicoStreamingXR 不兼容，就在自己的测试程序里用相同调用序列复现 |
| **PIX on Windows** 和/或 **RenderDoc** | 只用于 **自己的 `psp_testapp`** 抓 D3D11 帧/资源；**不要**把图形调试器挂到 iRacing 进程（反作弊风险） |
| **OpenKneeboard 源码**（`github.com/OpenKneeboard/OpenKneeboard`） | 最成熟的 C++ OpenXR 层参考：层注册、`xrEndFrame` 追加层、D3D11/D3D12 互操作、层内 Action Set、自绘叠加 UI |
| **OpenXR-Layer-OBSMirror**（`github.com/elliotttate/OpenXR-Layer-OBSMirror`） | 更小的层样例（D3D11/D3D12 拷贝换 target），适合入门读 |
| **Dear ImGui**（docking 分支，D3D11 后端）或自绘 SDF 文本 | 游戏内工具栏/提示（MVP 可用 ImGui D3D11 后端画进自己的叠加层） |
| **DirectXMath**（`microsoft/DirectXMath`）+ OpenXR SDK 的 `xr_linear.h` | 矩阵/四元数 |
| **vcpkg（manifest 模式）或 CMake FetchContent** | 第三方库管理：`nlohmann-json`、`spdlog`、`Catch2`（或 GoogleTest）、`CLI11` |
| **Noto Sans SC / 思源黑体**（OFL 授权） | 中文 UI 字体（不要直接打包微软雅黑） |
| **VS 扩展 / 工具**：clang-format、EditorConfig | 代码风格 |

### 2.3 现阶段不需要（别浪费时间）

- ❌ PICO Unity SDK / PICO Spatial SDK / Android Studio / JDK / adb / 头显端开发
- ❌ Virtual Desktop / VDXR / SteamVR 运行时（只针对 PicoStreamingXR）
- ❌ PICO 企业服务 / Business Streaming / Camera Pack / SpatialML / 相机权限
- ❌ D3D12 / Vulkan SDK（iRacing 目前是 D3D11；等 iRacing DX12 新引擎落地再补）
- ❌ 内核驱动 / 反作弊绕过 / 游戏内存读写（**绝对不碰**，iRacing 反作弊会拦非 OpenXR 路径）
- ❌ 代码签名证书（开发期可后置；**对外分发前必须买受信任的 Authenticode 证书并带时间戳签名**，很多反作弊要求签名 DLL）

---

## 3. 安装步骤（约半天）

### Step 1 确认 PICO Connect / iRacing 现状（你已满足）

1. PICO Connect 20.6.7 已装；`C:\Program Files\PICO Connect\openvr_driver\resources\ps_xrt\` 下存在 `picostreaming-openxr.json`、`add_runtime.bat`。
2. 当前默认 OpenXR 运行时 = **PicoStreamingXR**（OpenXR Explorer 确认；或看注册表 `HKLM\SOFTWARE\Khronos\OpenXR\1\ActiveRuntime`）。
3. iRacing UI 显示模式 = **OpenXR**；`Documents\iRacing\rendererDX11OpenXR.ini` 存在。
4. 头显、手柄、foveated/眼追均正常（已知）。

### Step 2 安装 Visual Studio 2022（本机已完成，跳过）

- 本机已有 VS 2022 Community 17.14.12 + MSVC v143 + Windows SDK 10.0.22621 + CMake/Ninja + Git + Python；不需要重装，也不需要补装 “NativeDesktop” 工作负载。
- 只需补 “图形工具” 可选功能（D3D11 调试层）。
- 验证：在 “x64 Native Tools Command Prompt for VS 2022” 里执行 `cmake --version`、`ninja --version`、`cl`。

### Step 3 获取 OpenXR SDK，构建 hello_xr（D3D11）（已完成，可跳过）

- SDK 已在 **`third_party\OpenXR-SDK-Source`**（release-1.1.65），hello_xr 已构建到 `build\openxr-sdk\src\tests\hello_xr\Release\hello_xr.exe`。
- 需要重建/升级时：

```powershell
# 仓库根目录下
scripts\build_hello_xr.bat
# 或者手动（VS 自带 CMake，x64 Release，只编 hello_xr 目标）：
& "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" `
  -S third_party\OpenXR-SDK-Source -B build\openxr-sdk -G "Visual Studio 17 2022" -A x64 `
  -DBUILD_API_LAYERS=OFF -DBUILD_CONFORMANCE_TESTS=OFF
& "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" `
  --build build\openxr-sdk --config Release --target hello_xr -- /m
```

- 运行：**先连接 PICO Connect + Space Pro**，然后运行 `scripts\run_hello_xr.bat`（或手动在 cmd 窗口里执行 `build\openxr-sdk\src\tests\hello_xr\Release\hello_xr.exe -g D3D11`，按任意键退出）。**不要在无控制台/隐藏窗口里启动**——hello_xr 的“按任意键退出”线程会因 stdin EOF 立刻退出。
- 预期：头显里看到 hello_xr 的彩色几何体场景，控制台打印 `RuntimeName=PICO XR Runtime 1.1.46`、三种环境混合模式（含 `ALPHA_BLEND`）、`XR_KHR_composition_layer_depth` 等（实测输出见 §0.5）。
- 顺便读 `third_party\OpenXR-SDK-Source\src\api_layers\api_dump`（层的最小骨架）和 `src\tests\hello_xr`（D3D11 渲染/提交）。

### Step 4 建自己的仓库骨架（建议）

```
psp_desk_portal/
├─ CMakeLists.txt
├─ CMakePresets.json              # windows-x64-debug / release
├─ vcpkg.json                     # nlohmann-json, spdlog, Catch2, cli11
├─ src/
│  ├─ layer/                      # → pspportal_layer.dll（OpenXR 隐式层，核心）
│  │  ├─ exports.cpp              # xrNegotiateLoaderApiLayerInterface / xrCreateApiLayerInstance / xrGetInstanceProcAddr
│  │  ├─ layer.cpp                # 钩子表、调用链、日志
│  │  ├─ d3d11_alpha.cpp          # swapchain 检查 + Alpha pass（SPS 两 slice）
│  │  ├─ mask.cpp / mask.hlsl     # SDF 圆角矩形/圆/多边形 + 羽化 + 描边
│  │  ├─ overlay_ui.cpp           # 游戏内工具栏/描图模式/gizmo
│  │  ├─ input.cpp                # 自建 Action Set
│  │  └─ profile.cpp              # JSON Profile
│  ├─ testapp/                    # → psp_testapp.exe（D3D11 OpenXR 最小测试程序）
│  ├─ launcher/                   # → psp_launcher.exe（预检、启动 iRacing、ini 修正）
│  └─ common/
├─ shaders/                       # HLSL
├─ manifest/pspportal_layer.json  # API layer manifest
├─ scripts/                       # register_layer.ps1 / unregister_layer.ps1
├─ tests/                         # Catch2 单测（SDF/多边形/Profile）
└─ docs/
```

CMake 目标建议：`pspportal_layer`（DLL）、`psp_testapp`（EXE）、`psp_launcher`（EXE）、`psp_tests`（CTest）。

### Step 5 写一个“Hello Layer”，确认 Loader 能加载

**Manifest 示例**（`manifest/pspportal_layer.json`；`library_path` 用相对 manifest 的路径或绝对路径）：

```json
{
  "file_format_version": "1.0.0",
  "api_layer": {
    "name": "XR_APILAYER_PSPDESKPORTAL_layer",
    "library_path": ".\\pspportal_layer.dll",
    "api_version": "1.0",
    "implementation_version": "0.1.0",
    "description": "PSP Desk Portal - alpha cutout overlay layer (PICO XR runtime / D3D11)",
    "functions": {
      "xrNegotiateLoaderApiLayerInterface": "PSPPortal_xrNegotiateLoaderApiLayerInterface"
    },
    "instance_extensions": [],
    "device_extensions": [],
    "disable_environment": "PSP_DISABLE_LAYER"
  }
}
```

**先不写注册表，用环境变量显式加载（只影响自己的测试程序）**：

```powershell
$env:XR_API_LAYER_PATH   = "C:\dev\psp_desk_portal\out\layer"   # 放 manifest + dll 的目录
$env:XR_ENABLE_API_LAYERS = "XR_APILAYER_PSPDESKPORTAL_layer"
$env:XR_LOADER_DEBUG      = "all"                                # loader 日志到 stderr，看层是否被加载、顺序
.\psp_testapp.exe
```

**给 iRacing 用时再注册为隐式层**（iRacing 不会主动 enable 显式层；隐式层默认自动加载）：

```powershell
# 管理员 PowerShell；DWORD=0 表示加载，1 表示禁用
$json = "C:\Program Files\PSP Desk Portal\pspportal_layer.json"
New-Item -Path "HKLM:\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit" -Force | Out-Null
New-ItemProperty -Path "HKLM:\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit" -Name $json -PropertyType DWord -Value 0 -Force
# 临时禁用：把值改成 1，或设环境变量 PSP_DISABLE_LAYER=1（manifest 的 disable_environment）
```

> 事实依据：OpenXR Loader 文档——Windows 隐式层位于 `HKLM\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit`，值名 = manifest 完整路径，DWORD `0` = 加载、`1` = 禁用；隐式层 manifest 必须带 `disable_environment`。OpenXR 规范层顺序：游戏 → 隐式层（先）→ 环境变量显式层 → 应用显式层 → 运行时。32 位进程在 `WOW6432Node`，iRacing / PICO Connect 都是 x64，只关心 64 位键即可。

**Hello Layer 的最小内容**：导出 `PSPPortal_xrNegotiateLoaderApiLayerInterface`、`xrCreateApiLayerInstance`、`xrGetInstanceProcAddr`，在 `xrGetInstanceProcAddr` 里只记录 `xrCreateInstance` / `xrGetSystem` / `xrEnumerateEnvironmentBlendModes` / `xrEndFrame` 的调用并透传；写日志到文件（例如 `%LOCALAPPDATA%\PSPDeskPortal\layer.log`，带滚动）。`XR_LOADER_DEBUG=all` 能看到 loader 是否枚举到并加载了它。

### Step 6 自己的测试程序 `psp_testapp`（层开发的主战场）

不要一上来就拿 iRacing 调层（反作弊、不能挂调试器、每次启动慢）。写一个最小 D3D11 OpenXR 程序（可以改 `hello_xr` 或照 `api_dump`/OBSMirror 的 sample 写）：

- 请求 **OPAQUE** 环境混合模式（模拟 iRacing 这类不认识 MR 的游戏）；
- 打印 `xrEnumerateEnvironmentBlendModes` 的结果（确认 PicoStreamingXR 是否支持 `ALPHA_BLEND`）；
- 打印 `xrEnumerateSwapchainFormats`、实际 swapchain 的格式/尺寸/数组层数；
- 每帧渲染带 **alpha 测试图案** 的双眼画面（棋盘/渐变/透明矩形），提交投影层；
- 命令行开关：`--alpha 0.5`、`--hole x,y,w,h`、`--format RGBA8|BGRA8`、`--array`（SPS 纹理数组）等；
- 在这个程序里挂 VS 调试器、开 D3D11 调试层、抓 PIX/RenderDoc——全部安全，不碰 iRacing。

验收：`psp_testapp` 在 PicoStreamingXR 上跑起来；打开 Hello Layer 后层日志能看到 `xrEndFrame` 每帧被调用。

---

## 4. iRacing 联调工作流（反作弊注意事项）

- **不要** 用调试器 attach iRacing、不要用 RenderDoc/PIX 抓 iRacing、不要 hook DXGI/D3D11、不要读写游戏内存、不要注入输入。层只做标准 OpenXR 调用（改 `xrEndFrame`、读自己的 Action Set）。
- 层出问题靠 **自己的日志文件** 排查；需要复现 iRacing 的调用时用 OpenXR-Tracing（也是 OpenXR 层，属同一类）或先拿 `psp_testapp` 复现。
- 开发期 DLL 未签名：先在 iRacing Test Drive 里确认能加载/不触发反作弊；**对外分发前必须签名**（受信任 Authenticode 证书 + 时间戳）——很多反作弊只信任已签名 DLL；同时给 DLL/EXE 加 `VERSIONINFO`。
- 层要做成「不匹配就透明」：非白名单游戏、非 D3D11、非 PicoStreamingXR 时直接透传（不做任何修改），避免加载到别的 OpenXR 游戏里出事。
- iRacing 侧配置（`Documents\iRacing\rendererDX11OpenXR.ini`，`[OpenXR]` 段）：
  - `DepthLayerExtensionEnabled`：本机当前为 `1` 且游玩正常——先保持 `1`；只有出现透视窗被遮挡/水波纹/性能问题等 OpenKneeboard 记录的 runtime bug 时，再改成 `0` 复测（改前备份 ini）；
  - iRacing UI → 显示模式 = **OpenXR**；
  - 玩家按 iRacing 的 `Reset HMD`（`;`）后，用我们的 Recenter 把透视窗对回真实外设（建议同键绑定）。
- 用户机器上 PICO Connect 必须用 PicoStreamingXR（`ps_xrt\add_runtime.bat`），不能用 SteamVR 运行时——启动器做预检。

---

## 5. 参考资料

- OpenXR Loader 设计与运行（隐式/显式层、注册表、环境变量、manifest 格式）：https://registry.khronos.org/OpenXR/specs/1.1/loader.html
- Fred Emmott：Best Practices for OpenXR API Layers on Windows（HKLM、签名、VERSIONINFO、多运行时测试、CTS）：https://fredemmott.com/blog/2024/11/25/best-practices-for-openxr-api-layers.html
- OpenXR-SDK-Source（loader/headers/hello_xr/api_dump）：https://github.com/KhronosGroup/OpenXR-SDK-Source
- OpenKneeboard（生产级 OpenXR 层参考）：https://github.com/OpenKneeboard/OpenKneeboard
- OpenXR-Layer-OBSMirror：https://github.com/elliotttate/OpenXR-Layer-OBSMirror
- OpenXR-Tracing：https://github.com/fredemmott/OpenXR-Tracing
- OpenXR Explorer（Microsoft）：Microsoft Store 搜 “OpenXR Explorer”
- iRacing：`rendererDX11OpenXR.ini`、OpenXR 显示模式、OpenXR Toolkit 通知；OpenKneeboard 的 iRacing 已知问题（`DepthLayerExtensionEnabled=0`）——详见 `research/pico-space-pro-streaming-passthrough-feasibility.md` §3.9

---

## 6. 环境验收清单（做完这些就可以开工）

- [ ] VS 2022 “使用 C++ 的桌面开发” 装好；x64 Release/Debug 能编译 DLL 与 EXE
- [ ] “图形工具”装好（`scripts\install_graphics_tools.cmd`，可选）；`D3D11_CREATE_DEVICE_DEBUG` 可用
- [x] OpenXR-SDK 已在 `third_party\OpenXR-SDK-Source`，`hello_xr.exe` 已构建（`build\openxr-sdk\src\tests\hello_xr\Release\`）
- [x] `scripts\run_hello_xr.bat` 在连好 PICO Connect + Space Pro 后头显里成功显示 hello_xr 场景（用户 2026-12-27 确认）
- [x] 已确认 ActiveRuntime = PicoStreamingXR（`picostreaming-openxr.json`），且 hello_xr 实测 `ALPHA_BLEND` 在环境混合模式列表里（OPAQUE/ADDITIVE/ALPHA_BLEND）
- [ ] `psp_testapp.exe` 能在 PicoStreamingXR 上跑，并打印 swapchain 格式/尺寸/数组层数
- [x] Hello Layer：`scripts\run_testapp.bat --list` / 完整 session 已确认层被加载、`layer.log` 记录到 `xrCreateInstance` → `xrCreateSwapchain` → `xrEndFrame`
- [ ] 隐式层注册/反注册脚本实测（`scripts\layer_register.cmd` → `HKLM\...\ApiLayers\Implicit`，DWORD 0/1，`PSP_DISABLE_LAYER` 可临时禁用）——脚本已就绪，待注册验证
- [ ] iRacing OpenXR + 本层联调（S-iR0/S-iR1）：见 `docs\hello-layer.md` §6
- [ ] OpenXR-Tracing（`third_party\OpenXR-Tracing-v1.7.0`）若兼容 PicoStreamingXR：抓到一份 iRacing 的 OpenXR 调用轨迹（层列表、swapchain 格式、扩展、`xrEndFrame`）
- [ ] iRacing `rendererDX11OpenXR.ini` 位置确认，知道怎么备份/改 `DepthLayerExtensionEnabled`
- [ ] iRacing Test Drive 里装 Hello Layer（只记录不修改）能正常跑、日志有输出、无反作弊异常
- [ ] 代码签名方案确定（证书采购/自测签名流程；不阻塞开发，阻塞发布）

---

## 7. 预估时间

- 装 VS + SDK + 图形工具：0.5–1 小时
- 拉 OpenXR-SDK、编 hello_xr、在头显上跑通：0.5–1 小时
- 仓库骨架 + Hello Layer 被 loader 加载并打印 `xrEndFrame`：0.5–1 天
- `psp_testapp`（D3D11 OpenXR + alpha 测试图案）：0.5–1 天

合计约 **1–2 天** 完成环境与「Hello Layer」闭环，然后进入 S-iR0 / S-iR1（见调研报告 §3.9）。
