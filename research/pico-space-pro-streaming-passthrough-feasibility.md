# PICO Space Pro（消费版）串流态「现实仪表透视混合」可行性与实现方案调研

- 调研日期：2026-12-27
- 目标设备：PICO Space Pro 消费版（国行，PICO OS 6）
- 目标场景：PICO Connect 串流 PCVR / OpenXR 游戏（如模拟飞行）时，把真实世界的仪表区域「抠」进游戏画面，并用手柄调整形状、大小、位置，类似 OpenKneeboard 把 Windows 窗口注入 OpenXR 画面，但来源是头显透视（VST）里的现实画面。
- 用户确认的目标形态（2026-12-27 补充）：**OpenKneeboard 式双端架构**——头显端 App 负责采集头显相机，PC 端 App 以 OpenXR API 层形式把内容注入游戏渲染（「PC 端打入 OpenXR 渲染」）；目标运行时为 PICO Connect 的 `PicoStreamingXR` 与 Virtual Desktop 的 `VDXR`（OpenXR 层本身与运行时无关）。详见 §3.7。
- **当前范围（2026-12-27 二次确认）**：只做 **PICO XR 运行时（PicoStreamingXR）+ PC 端 OpenXR 层 + D3D11**；**不做 VDXR**、不做头显端相机 App/相机帧采集；目标游戏 = **iRacing**（模拟赛车，非模拟飞行）；对标产品 = AeriPane Plus（它走 R1，见 §3.8）。iRacing 专项见 §3.9。
- 证据标注：【官方】= PICO 官方文档/产品页；【三方】= 第三方已发布产品/实测/代码；【社区】= 社区逆向/论坛，未经官方确认；【待验证】= 本文推断，需真机 spike 验证。

---

## 0. 结论摘要

### 0.1 一句话结论

**目标在消费版 PICO Space Pro 上可以做成，但不是「把摄像头原始帧传给 PC 再合成」的路线。**

PICO 官方在串流态（PICO Connect）**没有**向第三方开放头显相机原始帧、也没有 PICO Connect 插件 SDK；头显端的 Camera Pack（`PXR_CamTextureManager` / `PXR_CameraImage`）只能给**跑在头显上的端侧应用**使用——Camera Pack 文档要求 PICO XR 模式（沉浸式 Full Space，独占空间）；Kotlin SpatialML 的相机读回能否在 Shared Space 与 PICO Connect 串流并发，官方没有任何说明（按 Full Space 独占模型预期不可行，见 §3.4）。消费版也不支持企业版 Business Streaming。

但用户真正要的效果——**在串流的 OpenXR 游戏画面里挖出「洞」，洞里显示头显 VST 彩色透视中的真实仪表**——可以通过 PICO Connect 的 OpenXR 管线实现：

> **推荐路线 R1：PC 侧 OpenXR 隐式 API 层 + OpenXR 环境混合模式（`XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND`）镂空。**
>
> 1. 一个 PC 上的 OpenXR API 层（与 OpenKneeboard / OpenXR Toolkit 同类机制）拦截游戏的投影层；
> 2. 在游戏帧里把镂空区域的 Alpha 写成 0（可做羽化/半透明），并强制以 Alpha Blend 模式提交；
> 3. PICO Connect 内置的 OpenXR 运行时（`PicoStreamingXR`）+ 头显合成器把 VST 彩色透视填进 Alpha 为 0 的像素；
> 4. 手柄交互、抠图编辑器、Profile 全部在这个 PC 层里实现（层可以创建自己的 OpenXR Action Set、渲染自己的叠加层）。
>
> 第三方 X-Plane 12 插件 **XP-Passthrough** 已经证明 PICO Connect 支持「标准 OpenXR Alpha Blending」来做座舱透视窗口（口径为 Pico 4 Ultra / 4 Pro）；**Space Pro + PICO Connect 20.6.7 + 用 API 层强制 alpha blend 是否同样成立，需要在拿到设备后第一时间做 Spike 验证**（见 §6）。

**对用户确认的双端架构的结论（§3.7）**：PC 端「OpenXR 层注入」这一半完全成立且与运行时无关（PicoStreamingXR、VDXR、SteamVR 都适用）；**被卡住的是头显端**：在 stock PICO Connect / Virtual Desktop 串流时，系统处于 Full Space 独占，第三方 App 的窗口被移到后台，Camera Pack 需要活跃 XR 会话（被串流 App 占用），串流 App 自身也不把相机帧交给 PC。也就是说：**「头显端相机 App + PC 端 OpenXR 层」不能直接架在 stock PICO Connect / VD 之上**；要么头显 App 自己就是串流客户端（ALVR 类，自研/分支），要么放弃「拿到相机像素」而由 PC 端层驱动运行时自带的 VST（R1/R2）或注入 PC 外接相机/窗口纹理（R4）。先用 §3.7 的 T1–T4 在真机上把这条路证伪/证实（0.5–1 天）。

**对标产品验证（§3.8）**：用户提供的 **AeriPane Plus**（在售，Space Pro + PICO OS 6 + PICO Connect/PICO XR 运行时 + D3D11 + DCS）几乎可以确定走的就是 **R1（PC-only OpenXR 层 + D3D11 Alpha 镂空 + PICO XR 运行时 Alpha Blending）**——它没有头显端采集 App、不取相机帧，公开要求只有「PICO XR 运行时 + D3D11 + 关闭 Quad Views」；它具备透视强度、边缘羽化、白色描边、自定义曲线、多窗、布局记忆与游戏内工具栏。也就是说：**H1/H2/H4/H5 已被在售产品验证，我们要做的是复现 + 扩展（D3D12/Vulkan/VD/更多形状）**。

### 0.2 能做 / 不能做（直接回答）

| 诉求 | 消费版 Space Pro 串流态 | 说明 |
|---|---|---|
| 把真实世界里指定区域「透视」进串流的 OpenXR 游戏画面 | ✅ 可以（R1） | 通过 VST + Alpha 镂空；显示的是头显透视相机实时画面，立体、随头部视差正确 |
| 手柄控制镂空形状/大小/位置/羽化 | ✅ 可以（R1 层内实现） | 自建 Action Set + gizmo + 编辑模式，PC 端运行，不依赖游戏支持 |
| 拿到头显相机原始帧/纹理到 PC（录制、CV、再合成） | ❌ 官方不支持 | 串流态无此 API；Camera Pack 仅端侧应用可用；仅「看见现实」，拿不到像素 |
| 不装第三方串流软件，就用 PICO Connect | ✅ R1 目标就是 PICO Connect 内置 OpenXR 运行时 | 需用 PicoStreamingXR，不要走 SteamVR 运行时 |
| **OpenKneeboard 式双端架构：头显端相机 App + PC 端 OpenXR 层，直接架在 PICO Connect / VD 上** | ❌ 被头显系统阻塞（预期） | 串流时 Full Space 独占、相机归活跃 XR 应用/运行时；头显 App 无法并发取 VST 帧。须改成「头显 App = 自研串流客户端」（R5a），或 PC-only + 运行时 VST/外部相机（R5b/R5c）。见 §3.7 |
| **复刻 AeriPane Plus（PCVR 游戏内局部透视）** | ✅ 已有一个在售产品在同环境跑通（R1） | AeriPane Plus = PC 端 OpenXR 层 + D3D11 Alpha 镂空 + PICO XR 运行时 Alpha Blending；无头显端 App、不取相机帧；要求 PICO XR 运行时 + D3D11 + 关闭 Quad Views。见 §3.8 |
| 通过 PICO Connect 的「原生 Passthrough Layer」（`XR_FB_passthrough`）做 | ❓ 待验证（R1b） | PICO Connect 协议里有 `fb_passthrough.proto`，但未官宣对 PC 应用/层开放 |
| 改用 Virtual Desktop 的 chroma-key 透视 + 同一个层 | ⚠️ 备选（R2） | PICO 上已有第三方（PassthroughForge 等）跑通；但这是 VD 不是 PICO Connect，Space Pro 适配需确认 |
| 用外部 USB 相机/采集卡拍真实仪表，再注入游戏 | ✅ 保底（R4） | 不依赖头显相机；视角固定、延迟稳定；可与 R1 混用 |
| 头显端 App 用 Camera Pack 取帧 + 同时开 PICO Connect 串流 | ❌ 基本不可行（R3） | Full Space 独占 + 官方无并发相机共享；见 §3.4 |

---

## 1. 设备与平台事实（截至 2026-12-27）

### 1.1 PICO Space Pro 消费版

| 项目 | 事实 | 来源 |
|---|---|---|
| 发布 / 价格 | 2026-12-02 国内发布；256GB 起售 15,999 元（首销 13,499 元）；另有企业版 Space Pro Enterprise | 【官方】产品页 / 新闻 |
| 形态 | 分体式：头显 264 g + 主机（计算盒）390 g，电池 7000 mAh / 54.32 Wh 在主机 | 【官方】规格页 |
| 显示 | 2× 1.35" Micro-OLED，单眼 3840×3552，3875 PPI，中心清晰度 >45 PPD，90 Hz，FOV 105°×85°，电动瞳距 58–72 mm | 【官方】规格页 |
| 芯片 | 骁龙至尊空间计算处理器（骁龙 Reality Elite 级）+ PICO 自研协处理芯片（Luna），16 GB LPDDR5X | 【官方】/ 媒体【三方】 |
| 摄像头 | 6 个单色鱼眼追踪相机 + **眼动对焦 RGB 透视摄像头** + dToF + 4 个红外眼动相机；媒体口径为 2 颗 6K VST 相机、1 ms 对焦、端到端 VST <10 ms | 【官方】规格页 / 媒体 |
| 系统 | PICO OS 6（只跑在 Space Pro 与 PICO 模拟器上）；Shared Space（多应用共存）与 Full Space（单应用独占） | 【官方】 |
| 开发路线 | PICO Unity SDK `com.bytedance.pico.xr` 6.3.x（PICO XR / Unity OpenXR / PICO Spatial 三模式）、PICO Spatial SDK（Kotlin）、OpenXR Native、WebXR/WebSpatial | 【官方】/ 社区整理 |
| PCVR 串流 | PICO Connect 20.6.7（Windows/macOS）：Wi-Fi 无线（最高 600 Mbps）、USB 有线（最高 1000 Mbps）、DP-PCVR 直连（Beta，需报名，保留 VST）；单眼最高 5K+ 渲染档（Legend+ 5184×5184 口径）；动态注视点串流 | 【官方】/ 社区评测 |
| 眼动对焦透视 | 按注视点动态调整 VST 对焦距离，1 ms 级对焦；看近处真实仪表时依然清晰 | 【官方】 |

> 对模拟飞行最重要的两条：**45+ PPD 清晰度**（读仪表）和 **眼动对焦彩色透视**（近处真实仪表不糊）。

### 1.2 头显端相机能力：Camera Pack 与 PXR_CameraImage（重要，但只在端侧）

PICO Unity SDK 6.3.2 的公开源码与文档（消费版可用）：

| 能力 | 说明 |
|---|---|
| 组件/类 | `PXR_CamTextureManager`（Camera Pack）、`PXR_CameraImage`（底层，`XR_PICO_camera_image` + `XR_EXT_future`）、`OpenxrCameraAPI` |
| 相机 | 左/右眼 RGB 透视相机（`XR_CAMERA_ID_RGB_LEFT_PICO` / `..._RIGHT_PICO`），带相机属性（facing/position/type） |
| 帧 | RGBA8888 原始缓冲，每帧 `captureTime`；`GetPixels32` / `TryCopyLatestFramePixels` / `Texture2D` |
| 帧率 | 30 / 60 fps（能力协商） |
| 分辨率 | 运行时 `GetCameraImageResolutionCapability()` 查询后协商；`PXR_CamTextureManager` 自动选最接近的可用档位 |
| 标定 | 内参 `GetCameraIntrinsics`（焦距、主点、FOV）；外参 `GetCameraExtrinsics`（相对头显位姿）；`GetCameraPoseInWorld` / `GetFramePose`（按帧时间戳取 HMD 位姿）、`WorldToViewportPoint` / `ViewportPointToRayInWorld` |
| 权限 | `android.permission.CAMERA`（Community 文档另提到 `com.picovr.permission.SPATIAL_DATA`） |
| 运行条件 | 仅真机（Unity Editor / PICO Emulator 不可用）；Camera Pack 示例要求 **PICO XR 开发模式**、Unity 6 + URP + Vulkan + IL2CPP + ARM64、PICO OS 6、PICO 4 Ultra 系列或 Project Swan（=Space Pro）系列 |
| 环境深度 | 仅 Swan（Space Pro）支持，`com.bytedance.pico.environmentdepthextension`（预览） |

**边界（关键）**：

1. **VST 层本身对应用不可见**：官方原文「VST layer 的数据由 Runtime 生成，应用无法获取到 VST 层数据」；要拿像素只能走 Camera Pack / `PXR_CameraImage` / SpatialML 这类显式授权的相机路径。
2. Camera Pack 文档明确写的是 **PICO XR 模式**；官方功能对照表里，VST、SecureMR、Environment Depth 在 PICO Spatial 模式是「-」，AR Foundation 的 Camera 在 PICO Spatial 模式下只在 Full Space 可用。
3. 企业版专用接口 `PXR_Enterprise.AcquireVSTCameraFrameAntiDistortion`（仓库 `picoxr/GetCameraFrame`，≤2328×1748，需包名+SN 授权）**不是**消费版路径，不要混用。
4. Kotlin Spatial SDK 的 SpatialML 也能在端侧图里用 `rectifiedVSTAccess` 取校正后的 VST 图像（左/右眼、时间戳、内参），Readback 模式需要相机权限；但仍是**端侧应用**能力，且 Secure/Readback 模式与 Shared/Full Space 是两回事（官方文档明确区分）。

### 1.3 串流栈：PICO Connect 与 PicoStreamingXR

| 事实 | 说明 | 来源 |
|---|---|---|
| PICO Connect 20.6.7（Space Pro 专用） | 桌面串流、PCVR 游戏串流（SteamVR 或内置 OpenXR 运行时）、多虚拟屏、键鼠反控、DP-PCVR（Beta） | 【官方】官网 / 官方使用指南 |
| 内置 OpenXR 运行时 | 安装目录 `...\PICO Connect\openvr_driver\resources\ps_xrt\picostreaming-openxr.json`；社区用 `ps_xrt\add_runtime.bat`（管理员）把 `PicoStreamingXR` 设为默认 OpenXR 运行时，可绕过 SteamVR 直接串流 OpenXR 游戏（DCS 等） | 【社区】Venture 日志、DCS 论坛、Reddit |
| 消费版 vs 企业版 | Business Streaming 2.x（含 OpenXR 串流）要求 **Space Pro 企业版**；消费版不支持 | 【官方】XGRIDS 指南引 PICO 说明 |
| 相机/插件 SDK | 无公开的 PICO Connect 插件或相机帧通道 | 【官方】未检索到 |
| 串流中 VST | 官方口径：DP-PCVR 直连「保留 VST 彩色透视」；串流态下系统级 VST 可切换（PICO OS 既有体验，双按菜单键）；未见「把 VST 帧给 PC 应用」的说明 | 【官方】/【社区】 |
| 第三方已验证的 PICO Connect 混合现实路径 | **XP-Passthrough**（X-Plane 12 插件）：Native Mode (Pico Connect) 通过「标准 OpenXR Alpha Blending」实现座舱 3D 透视窗口；Chroma-Key Mode 走 Virtual Desktop；列出的 PICO 设备为 Pico 4 Ultra / 4 Pro | 【三方】X-Plane.Org |
| 社区逆向的协议线索 | PICO Connect PC 端 `libps_pico_connect_external_sdk` / `ps_server` 内含 26 个 `ps_rpc` proto，其中：`streaming/passthrough/fb_passthrough.proto`（18 消息 / 4 枚举，含 `kTriangleMeshCreateInfoFB`、`kGeometryInstanceCreateInfoFB`、`CompositionLayerPassthroughFB`、passthrough style/PICO 风格）；视频帧扩展 `6=AlphaBlend`（`environment_blend_mode`、`composition_layer_flags`、`use_alpha_blend_fb_extension`）、`7=PassthroughLayers`（层 ID 列表）；`StreamingServiceType` 有 `MR / MRExternal` | 【社区】OpenPICOConnect KB（逆向，未经官方确认） |

**解读**：PICO Connect 的串流协议本身具备「PC → 头显」传 passthrough 层与 alpha blend 元数据的能力（也解释了串流中 VST、键盘自动透出等能力如何实现）。但**是否对第三方 PC OpenXR 应用/API 层开放**（即 PC 端 `PicoStreamingXR` 是否暴露 `XR_FB_passthrough`、`XR_FB_triangle_mesh`、`XR_FB_composition_layer_alpha_blend` 等），官方没有文档，必须真机探测。

---

## 2. 需求拆解：把「调摄像头 + 透视抠图」翻译成可实现的功能

| 用户表述 | 技术含义 | 串流态可行性 | 实现手段 |
|---|---|---|---|
| 「把现实里的仪表采集进来」 | 看到真实世界（VST） | ✅ | 头显合成器 VST 层；PC 应用/层不需要也不接触像素 |
| 「把指定内容透视进游戏画面」 | 在游戏画面上挖一个区域显示现实 | ✅ R1 | 游戏帧 Alpha=0 镂空 + ALPHA_BLEND；或原生 passthrough layer（R1b） |
| 「抠图」 | 形状掩码（圆角矩形/椭圆/多边形/盒体）+ 边缘羽化 + 不透明度 | ✅（羽化依赖每像素 Alpha，待验证） | 层内 SDF 遮罩着色器；Alpha 渐变 |
| 「手柄控制、调整大小」 | 在 VR 内选中/移动/缩放/旋转/画形状 | ✅ | 层内自建 Action Set + gizmo + 编辑模式 UI |
| 「类似 OpenKneeboard 采集窗口」 | 把外部纹理注入 OpenXR 画面 | ✅（另一条功能线） | 层内 quad 层 + D3D11/12 纹理（DWM/WGC 抓窗口，或外部相机） |
| 「采集/处理/录制现实画面」 | 拿到相机像素做 CV、贴图或二次合成 | ❌ 官方串流态 | 端侧 Camera Pack App，或 PC 外接相机，或自研串流客户端 |

**必须提前对齐的语义差别**：「透视镂空」得到的是一个**看穿到真实世界的洞**——真实、立体、随头动视差正确、由系统 VST 直接合成，延迟低；但它**不是**一张可编程的相机纹理（不能做美颜、提亮、AI 识别、录屏、局部缩放）。如果产品以后要「对采集到的现实画面做处理再放回去」，那属于相机像素需求，官方串流路线给不了（见 §3.4/§3.5）。

---

## 3. 技术路线对比

### 3.1 R1（推荐）：PC 侧 OpenXR 隐式 API 层 + Alpha Blend 镂空

```
[OpenXR 游戏 (DCS/MSFS/X-Plane...)]
        │  xrBeginFrame / xrEndFrame（投影层，原本 OPAQUE）
        ▼
[PSP Desk Portal OpenXR 隐式 API 层 (x64 DLL)]
        │  · 包装/后处理游戏投影 swapchain：在抠图区域写 alpha=0（可羽化）
        │  · 渲染自己的叠加内容（编辑 gizmo、描图模式、工具栏）
        │  · 改写 XrFrameEndInfo：environmentBlendMode = ALPHA_BLEND，
        │    投影层 flags = BLEND_TEXTURE_SOURCE_ALPHA（+ 预乘/非预乘按需）
        │  · 自己的 Action Set 读手柄，处理编辑交互
        ▼
[PicoStreamingXR（PICO Connect 内置 OpenXR 运行时）]
        │  编码（H.264/HEVC/AV1）→ Wi-Fi / USB / DP
        ▼
[PICO Space Pro：PICO Connect 头显端 + 系统合成器]
        │  VST 彩色透视层在底；流来的游戏帧按 alpha 与 VST 混合
        ▼
[显示：镂空处=现实仪表（VST），其余=游戏画面]
```

**为什么可行（证据链）**：

1. **头显侧机制官方有明文**：【官方】《Video Seethrough》文档写得很清楚：VST 层位于合成图像最底层、由 Runtime 生成；要让下层内容透过应用层显示，需要在应用层对应位置「挖洞」——「set appropriate transparency for the Alpha channel of the app layer at the corresponding position」。这就是 Alpha 镂空。
2. **OpenXR 标准能力**：`XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND` 是 OpenXR 1.0 核心环境混合模式；`xrEnumerateEnvironmentBlendModes` 可查询运行时是否支持；投影层支持 `XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT` / `XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT`。
3. **PICO Connect 已被第三方验证支持应用级 Alpha Blending**：XP-Passthrough 的说明写「Native Mode (Pico Connect): Supported via standard OpenXR Alpha Blending」（Pico 4 Ultra / 4 Pro 口径）。行业同类先例（2026-11）：Steam Frame（SteamOS 0.5.8）用 OpenXR alpha blend 给串流 PCVR 做透视（Valve 举的例子正是 X-Plane 12）；SteamVR 2.19.4 beta 又给 Steam Link for Quest 加了 chroma-key 版 Room View。
4. **API 层注入在同类产品上成熟**：OpenKneeboard（`xrEndFrame` 追加 quad 层）、OpenXR Toolkit、PassthroughForge（OpenXR API 层 + D3D11/D3D12 互操作，给 DCS / MSFS 2020 / 2024 / X-Plane 12 做透视遮罩，走 Virtual Desktop chroma-key）、OpenXR-Layer-OBSMirror 等。PassthroughForge 的 changelog 证明了在「层里读手柄、层里渲染遮罩、层里挂 D3D11/D3D12」全部可落地（他们用的是 key 色路线）。
5. **PICO 协议层有 AlphaBlend 帧扩展**（【社区】逆向）：`VideoFrameExtensionType=6 AlphaBlend` 携带 `environment_blend_mode`、`composition_layer_flags`、`use_alpha_blend_fb_extension`，说明流式帧确实按混合模式/合成层标志处理。

**需要真机验证的关键假设（按风险排序）**：

| # | 假设 | 不成立的后果 | 验证 |
|---|---|---|---|
| H1 | PicoStreamingXR 接受 API 层把 `environmentBlendMode` 从 OPAQUE 改写为 ALPHA_BLEND | R1 需退回「游戏自身支持 alpha blend」（如 X-Plane 12 原生 MR）或 R2/R1b | Spike S1/S3 |
| H2 | PICO Connect 按**每像素 Alpha** 流式合成（不是只支持整层固定不透明度） | 只能硬边/整屏混合；羽化不可用 | S3 + S5 |
| H3 | Alpha 通道经过编码/解码后边缘可用（无严重块状/色边） | 需要加黑边/描边遮丑，或提高码率/换编码 | S5 |
| H4 | 隐式 API 层能被 PicoStreamingXR 的 OpenXR loader 正常加载，且与 OpenXR Toolkit 等共存 | 需要换注入方式/放弃某些层 | S3 |
| H5 | 在 5K/眼 × 90 Hz 下，alpha 后处理 pass 开销可接受 | 需要降低串流分辨率或只在遮罩包围盒内处理 | S5 |

**优点**：无需第三方串流软件；无 key 色边（对比 chroma-key）；VST 是 6K 彩色透视 + 眼动对焦，质量高；延迟是本地合成级别（相对游戏帧）。  
**缺点**：依赖非官宣的运行时行为；只适用于 OpenXR 游戏；需要处理多种图形 API（至少 D3D11/D3D12）；对游戏帧有 GPU 后处理开销。

### 3.2 R1b（高收益探针）：原生 Passthrough Layer（`XR_FB_passthrough` + `XR_FB_triangle_mesh`）

若 PC 端 `PicoStreamingXR` 暴露 `XR_FB_passthrough`、`XR_FB_triangle_mesh`（或 PICO 自有 passthrough 扩展），则路线升级为：

- 层（或小工具）创建 passthrough 对象 + layer，提交**三角网格几何**（即用户画的抠图形状，可世界锁定/手柄拖动缩放）；
- 运行时把 VST 直接合成到网格内（通常还可带边缘色/羽化/亮度对比度样式）；
- 不需要改游戏帧 Alpha，不挑游戏是否支持 alpha blend，也不需要全屏后处理，性能与画质最优。

**依据与不确定性**：
- 【官方】PICO 设备端运行时支持 `XR_FB_passthrough`（Supported extensions 页面：Pico 4 系列、4 Ultra 系列 ✅；Space Pro 大概率同样）。
- 【社区】PICO Connect 协议里有 `fb_passthrough.proto`，含 `kTriangleMeshCreateInfoFB`、`kGeometryInstanceCreateInfoFB`、`kPassthroughLayerCreateInfoFB`、`CompositionLayerPassthroughFB`、`PassthroughLayerSetStyleFB`、`PassthroughStylePICO`（对比度/饱和度/亮度/色温/LUT）——这套对象模型和 Meta 的 `XR_FB_passthrough` 一一对应，说明传输链路已存在（也很可能用于串流中的键盘透出等内部功能）。
- 但【待验证】PC 运行时是否向第三方应用暴露这些扩展、层是否可以调用、是否只在企业/内部白名单。X-Plane 插件作者选择了 alpha blend 而不是它，可能说明当时不可用或未发现。
- **验证成本很低**：枚举实例扩展 + 试调 `xrCreatePassthroughFB` 等即可（Spike S2）。若可用，R1 的 alpha 后处理可以整体省掉，直接用 R1b。

### 3.3 R2（备选 / 快速验证 UX）：Virtual Desktop Chroma-Key + OpenXR 层

- 机制：层在抠图区域渲染一个 key 色（如 RGB 0,0,180）的遮罩/quad 层；Virtual Desktop 头显端把该颜色替换为彩色透视（VR Passthrough → Environment/Configure：颜色、Similarity、Smoothness、Opacity）；游戏本体不改。
- 已有成熟先例（【三方】）：
  - **PassthroughForge**：OpenXR API 层（D3D11 + D3D12-on-12 互操作），支持 DCS / MSFS 2020/2024 / X-Plane 12；Quest 3 与 **Pico via Virtual Desktop chroma-key**；有完整的 VR 内画布编辑器（Trace VR、多边形/贝塞尔、Mirror、控制器/手柄快捷键、Mask Locker 控制器锚定、Profile、窗口/相机/Web 遮罩）。
  - **Venture** wiki 把「Virtual Desktop (color key) — Quest, Pico」列为已知可用方案；**VirtualRealCockpit** 也提供 Canvas/Box + VD chroma-key。
  - Virtual Desktop 自 1.29 起在 PICO 上支持彩色透视 + 可配置 chroma-key（MIT 混合新闻 / B 站资料）。
- 局限：
  - 是 **Virtual Desktop**，不是 PICO Connect；需确认 VD 对 Space Pro 的适配（截至调研日未见明确支持声明，【待验证】）。
  - 边缘受视频压缩影响（H.264 8-bit 易出彩边；建议 HEVC 10-bit、高码率、低 Smoothness、可加 2–3 px 黑边）。
  - VD 的层数量上限（PassthroughForge 提到 16 层）。
- 价值：**UX 层（编辑器、手柄交互、Profile、锚定）与运行时后端解耦**，可以先在 VD 上把交互跑通，再把 R1 的 PicoAlphaBackend 接上；或者作为正式支持的第二后端。

### 3.4 R3（不推荐）：头显端 Camera Pack App 同时开 PICO Connect 串流

设想：头显上跑一个 Unity/PICO XR 的 Camera Pack 应用取 VST 帧 → 通过 Wi-Fi/USB 发到 PC → PC 层合成。

为什么基本不可行：
1. 【官方】PICO OS 6 的 Full Space 是**独占空间**（「take exclusive control of the entire space」）；需要更多空间感知能力的应用进入 Full Space。Camera Pack 示例要求 PICO XR 模式（即独占的全屏沉浸应用）；PCVR 串流本身就要占用整个头显显示与追踪。
2. 【官方】功能对照表：PICO Spatial（Shared Space）模式下 VST、环境感知、SecureMR、Environment Depth 均为「-」；AR Foundation 的 Camera 只在 Full Space 支持。SpatialML 的相机读回需要相机权限，但 SensePack/Tracking 等带 `@RequiredFullSpace` 约束；没有文档说明可在串流进行时后台取帧。
3. 【社区】PICO Connect 协议逆向里没有「头显相机帧 → PC」的现成流；PICO Connect 是闭源应用，没有插件位。
4. 即使能「后台开相机」，Android/XR 的多应用相机并发、功耗、延迟（还要编码 + 传输）都不划算。

**结论**：作为技术好奇心可以在拿到设备后用 30 分钟验证一次（装最小 Camera Pack APK，启动串流看是否被挂起/相机是否可开），但不要把它当主路线。

### 3.5 R4（保底 / 互补）：外部相机或采集卡 + 层内纹理合成

- PC 接一个 USB 摄像头 / HDMI 采集卡对着真实仪表盘（或接平板/副屏），OpenXR 层按 R1 的同一套遮罩/几何，用游戏帧合成（或 quad 层）把相机纹理贴进画面——即「OpenKneeboard 式」纹理合成，只是源换成了相机。
- 优点：完全官方能力、任何运行时/头显可用、不依赖 PICO 运行时行为；视角固定、对焦固定、延迟可预期（30–60 fps 足够）；能拿到像素做录制/CV/增强；对真实仪表这种固定物体，固定视角往往比随头动的 VST 更稳定。
- 缺点：没有头显相机的立体视差（对仪表盘影响很小）；需要多一个相机；不是「用头显摄像头」。
- 可与 R1 共存：VST 镂空看真实座舱 + 外部相机用于录制/识别/远距离放大。

### 3.6 路线对比表

| 维度 | R1 Alpha 镂空（PICO Connect） | R1b 原生 passthrough layer | R2 VD chroma-key | R3 端侧取帧并发 | R4 外部相机 |
|---|---|---|---|---|---|
| 串流软件 | PICO Connect | PICO Connect | Virtual Desktop | PICO Connect + 端侧 App | 任意 |
| 是否需要游戏支持 MR | 否（层强制；待验证 H1） | 否 | 否 | 否 | 否 |
| 现实画面质量 | 高（6K VST、眼动对焦、本地合成） | 最高（原生网格/风格） | 中高（受压缩/色度影响，可调） | 高（自采帧） | 取决于相机 |
| 边缘/羽化 | 依赖每像素 alpha（H2） | 好（原生） | 硬边为主（key 色），可加黑边 | 可编程 | 可编程 |
| 延迟 | 低（VST 本地合成） | 低 | 低 | 高（采集+编码+传输+合成） | 相机延迟 |
| PC 侧工作量 | 中（层 + alpha pass + 编辑器） | 低（若可用） | 低（层画 key 色即可） | 很高（自研串流/并发） | 低–中 |
| 依赖风险 | 高（非官宣行为） | 高（未暴露则作废） | 中（VD 对 Space Pro 适配） | 极高 | 低 |
| 是否用头显摄像头 | ✅ | ✅ | ✅ | ✅ | ❌ |

### 3.7 R5（用户确认的目标形态）：OpenKneeboard 式双端架构 —— 头显端采集 App + PC 端 OpenXR 层

**用户口径的架构**

```
[头显端 App：Camera Pack / SpatialML 取 VST 帧] ──Wi-Fi / USB──► [PC 端：帧接收 + 纹理上传]
                                                                        │
[OpenXR 游戏（PicoStreamingXR / VDXR / SteamVR …）] ──► [PC 端 OpenXR 层：像 OpenKneeboard 一样把相机纹理/遮罩注入 xrEndFrame]
                                                                        ▼
                                                  串流（PICO Connect / Virtual Desktop / 自研客户端）
```

#### 3.7.1 PC 端这一半：成立，且与运行时无关

- OpenKneeboard 的注入机制是 **OpenXR 隐式 API 层**：在 `xrEndFrame` 里追加自己的合成层（quad 层/纹理），并用自建 Action Set 读手柄；它不依赖具体运行时，PicoStreamingXR、VDXR、SteamVR、Oculus 都适用（前提是运行时遵守 OpenXR 规范、OpenXR Loader 加载隐式层）。
- 因此「PC 端打入 OpenXR 渲染」这一半在 PICO Connect（PicoXR 运行时）和 Virtual Desktop（VDXR）上都能做，**与 R1/R2 共用同一套层、遮罩几何、手柄编辑器和 Profile**；区别只在「内容来源」：
  - OpenKneeboard：Windows 窗口/PDF 的纹理；
  - R5a：头显端 App 送来的相机帧纹理；
  - R5b：运行时 VST（alpha 镂空 / chroma-key），拿不到纹理；
  - R5c：PC 外接相机/窗口纹理。

#### 3.7.2 头显端这一半：在 stock PICO Connect / Virtual Desktop 下被系统阻塞（核心结论）

| # | 事实 | 来源 |
|---|---|---|
| 1 | PICO OS 6 的 **Full Space 为单应用独占**：应用打开 `Stage` 后「a space is exclusively occupied by a single application … windows of other applications are moved to the background」；打开 Stage 后空间自动进入 Full Space，关闭后才回 Shared Space。PCVR 串流（PICO Connect / VD）就是全屏的、自渲染的 XR 应用（要独占显示与追踪）。 | 【官方】Understand spatial containers & space state；About spatial apps |
| 2 | 社区实测：另一个应用持有 Full Space 时，`am start` 启动新的全屏应用会被系统拒绝（`current full space don't allow start fullscreen`）。 | 【社区】PICO 官方示例的第三方笔记 |
| 3 | **Camera Pack 需要活跃 XR 会话 + 相机权限**（PICO XR 模式；`XR_PICO_camera_image` 是运行时给当前 XR 应用的相机扩展）。串流进行时唯一活跃的 XR 应用是 PICO Connect / VD：它们不把相机帧交给第三方（闭源、无插件 SDK、无相机帧通道）。 | 【官方】Camera Pack / PXR_CameraImage 文档；【社区】PICO Connect 协议逆向 |
| 4 | Kotlin Spatial SDK 的 **SpatialML RelaxMR** 确实能在 Shared Space 的 `WindowContainer` 窗口应用里读回 VST 帧（官方 SuperResolution 示例就是 Planar WindowContainer + RelaxMR readback）——这是端侧最接近「后台取帧」的路径。但 WindowContainer 生命周期文档把「启动相机预览」放在 `ON_RESUME`、把停止相机类任务放在 `ON_STOP`；Full Space 应用启动时其他窗口被移到后台，预期触发 `ON_PAUSE/ON_STOP`、相机停止。 | 【官方】SuperResolution 示例；WindowContainer 生命周期 |
| 5 | PICO 4 Pro（PICO OS 5）有后台 App 在 Virtual Desktop 前置时运行的先例：**PicoFaceTracking** 通过系统眼/面追踪服务在后台转发数据，并用 `pico.vr.position = near` 把设置面板停在 VD 旁边。但那是 OS 5 + 系统追踪服务（不是 VST 相机帧），且它自己写明若 PICO Connect 正在用追踪会等待；OS 6 无对应文档。 | 【社区】PicoFaceTracking |
| 6 | PICO Connect 的社区逆向协议里有 `AlphaBlend` / `PassthroughLayers` / `fb_passthrough.proto`，但**没有「头显相机帧 → PC」的消息**。 | 【社区】OpenPICOConnect KB |

**结论**：**「头显端采集 App 与 stock PICO Connect / Virtual Desktop 同时运行并取 VST 帧」没有任何官方支持路径**，按 OS 6 的 Full Space 独占模型预期不可行。在投入双端开发前，必须先用 §3.7.4 的 T1–T4 在真机上验证（0.5–1 天）；不要默认它可行。

#### 3.7.3 如果 T1–T4 证实阻塞：保留「双端 + PC 注入」语义的三条落地路径

| 路径 | 头显端 App | PC 端 | 串流运行时 | 相机像素到 PC？ | 代价 / 风险 |
|---|---|---|---|---|---|
| **R5a 自研 / 分支串流客户端** | **头显 App 本身就是串流客户端**（ALVR/ALXR 分支或自研）：同一 XR 会话里用 `PXR_CameraImage` 取 VST 帧 + 硬编发送 | OpenXR 层注入纹理/遮罩（OpenKneeboard 式）+ 串流服务端 | SteamVR 的 OpenXR（ALVR 驱动）或自建运行时——**不再是 PICO Connect / VDXR** | ✅ | 最大：要接管整条串流链路（编解码、延迟、追踪、手柄、音频、reprojection）；放弃 PICO Connect 的 Wi-Fi 7 / 眼动注视点串流 / DP-PCVR / 稳定性；ALVR 当前只列 Pico Neo3/4/4 Ultra，Space Pro/OS 6 适配需验证 |
| **R5b stock 串流 + 运行时 VST 镂空** | 不需要 | 同一个 OpenXR 层：Pico 后端 = Alpha 镂空（R1）；VD 后端 = chroma-key（R2） | PicoStreamingXR / VDXR | ❌（看到现实，拿不到像素） | 最小；依赖 H1–H3 验证；VD chroma-key 已有第三方先例 |
| **R5c stock 串流 + PC 外接相机 / 窗口纹理** | 不需要 | 同一个 OpenXR 层：注入外部相机/窗口纹理 quad（就是 OpenKneeboard 形态） | 任意 OpenXR 运行时 | ✅（来自 PC 相机/窗口，不是头显相机） | 小；多一个相机；视角固定（对仪表盘反而稳定）；可录屏/CV |

**R5a 的组件清单（如选此路）**

- 头显端：基于 ALVR client（Android OpenXR）或自研 Unity/OpenXR 客户端；集成 `PXR_CameraImage` / Camera Pack 取 VST 帧（30/60 fps、分辨率协商、RGBA8888）；把相机帧（H.264/HEVC 硬编，1080p60 或 2K30 对仪表足够）连同时间戳、内参、帧位姿打包进自定义数据通道；处理相机权限、与 VST 的互斥、功耗/散热。
- PC 端：ALVR server + SteamVR（或自研驱动/运行时）；本报告 §4.2 的 OpenXR 隐式层（增加「纹理源」与 quad 层渲染）；D3D11/D3D12 纹理上传；相机帧时间戳与 HMD 位姿同步/插值（避免仪表画面滞后于头动）。
- 工程量粗估：ALVR 分支 + 相机采集/传输 + 层内纹理注入，**2–3 个月起**（不含延迟与稳定性打磨）；自研完整串流客户端 6 个月+。
- 注意：R5a 之后，「OpenXR 层适用于所有 OpenXR 运行时」仍成立，但串流传输不再由 PICO Connect/VD 提供；PC 端运行时将是 SteamVR 或你自己的运行时。

#### 3.7.4 决定性真机验证（先做，0.5–1 天）

| 测试 | 做法 | 通过标准 / 判定 |
|---|---|---|
| **T1** Full Space 占用 | PICO Connect PCVR 串流进行中，`adb shell am start` 启动一个测试 Activity / 官方 SpatialML 示例 App | 被拒（`current full space don't allow start fullscreen`）或应用立即 `ON_STOP` → stock 串流下无法跑端侧 App |
| **T2** RelaxMR 后台取帧（最关键） | 装官方 SuperResolution 示例（Planar WindowContainer + RelaxMR）或最小 RelaxMR App，确认能读回 VST 帧；再启动 PICO Connect PCVR 串流（或一个 Full Space 测试应用） | 若进入后台后 `readbackContentSuspend()` 停止返回/相机被释放/进程被杀 → **双端架构在 stock 串流上不可行**；反之则可继续 R5 |
| **T3** Android 相机枚举 | `adb shell dumpsys media.camera`；用 Camera2 写最小前台服务采集 App | VST 相机若作为 Android camera 暴露且可从后台采集（可能性极低）→ 另辟蹊径 |
| **T4** PC 运行时相机扩展 | 在 PicoStreamingXR / VDXR 上枚举实例扩展，查 `XR_PICO_camera_image` 或任何 camera 扩展 | 若暴露 → 不需要头显 App，PC 层直接取帧（额外收益） |
| **T5** 进程可存活性（辅助） | 用 foreground service + 通知（参考 PicoFaceTracking 思路）在 OS 6 上试后台存活 | 只证明进程可活，不证明相机可开；配合 T2 判断 |

> 建议顺序：T2（用官方示例最快）→ T1 → T3/T4 → T5。若 T2 失败（预期），立即按 R5b/R5c 推进 PC 端层，并在产品定位上二选一：放弃头显相机像素（用运行时 VST），或立项 R5a 自研串流客户端。

### 3.8 对标产品拆解：AeriPane / AeriPane Plus（2026-12-27 补充，用户提供）

用户提供的对标产品：https://aeripane.com/ （开发者 DanFang，PICO Store / Microsoft Store 上架）。它有两个产品，**用户要的是 AeriPane Plus（PCVR 游戏内局部透视）**。

#### 3.8.1 两个产品是什么（来自官网 / 商店描述 / 隐私政策）

| 产品 | 形态 | 功能 | 关键要求 |
|---|---|---|---|
| **AeriPane**（PICO Shared Space 版） | **头显端 App（PICO 商店）+ Windows 配套（Microsoft Store，免费）** | 把用户选中的 Windows 应用窗口带进 PICO OS 6 Shared Space（摆放/缩放/裁剪/操作；WebRTC 视频 + 独立 RTSP 音频；局域网配对）；另提供「身边的现实」透视窗口（茶杯、桌角等） | 仅 PICO OS 6 Shared Space；**不支持 SteamVR / PICO OpenXR 游戏内 Overlay**；「Local passthrough is provided by the headset, not by capturing a PC camera」；多窗口、自定义透视形状是头显端 App 的 IAP（与 Plus 分开） |
| **AeriPane Plus**（用户要的功能） | **Windows App 内的付费模块**（网站售激活码，单机一授权；在 Windows 应用内激活） | **PCVR 游戏内局部透视**：多透视窗、圆形/自定义曲线轮廓（锚点/曲线/撤销/确认）、透视强度（不透明度）、边缘羽化、白色描边、移动/旋转/调距离/等比缩放/重定位/重置、游戏内工具栏（可隐藏）、布局记忆 | **PC 串流模式 + PICO XR 运行时 + Direct3D 11**；已验证环境 = Windows 上的 DCS World（Steam 版）+ PICO OS 6 头显；**必须在 DCS VR 设置里关闭四视图（Quad Views）**；首次在 AeriPane Plus 里选择 DCS 程序，之后从 AeriPane Plus 启动 |

#### 3.8.2 Plus 的实现方案推断：R1（PC-only OpenXR 层 + D3D11 Alpha 镂空 + PICO XR 运行时 Alpha Blending）

**高置信度结论：AeriPane Plus 就是本报告 §3.1 的 R1，不是「头显端相机 App + 传帧」的双端方案，也不是 VD chroma-key。**

| # | 证据 | 推论 |
|---|---|---|
| 1 | Plus 的购买、激活、选程序、启动全在 **Windows App** 内完成；页面/商店描述只要求 PC 端 + PICO XR 运行时 + D3D11，没有要求头显端 App 同时运行；头显端 App 的两项 IAP（多窗口、自定义透视形状）明确属于 Shared Space 版 | Plus 在 PCVR 串流时**没有头显端 App 参与** |
| 2 | Microsoft Store 描述：「**Local passthrough is provided by the headset, not by capturing a PC camera.**」；Plus 页面/要求中没有任何 Camera Pack、端侧相机、传帧相关内容；结合 §3.7 的 Full Space 独占结论 | Plus **不采集头显相机帧、不采集 PC 相机**；现实画面来自头显系统 VST |
| 3 | 硬性要求 **D3D11**、**必须关闭 DCS Quad Views**、**仅 PICO XR 运行时** | 若用原生 passthrough layer（`XR_FB_passthrough` + 三角网格）或纯 OpenKneeboard 式 quad 层，不需要限定 D3D11，也不受 Quad Views 影响。限定 D3D11 + 关 Quad Views，最符合「**层在 D3D11 投影 eye buffer 上写 Alpha**」：Quad Views 会引入焦点视图/额外投影层，破坏对主投影层的 alpha 处理（也不在 PICO 串流 alpha 通路内） |
| 4 | 功能项：透视强度（不透明度）、边缘羽化、白色描边、圆形/自定义曲线、多窗口、布局记忆 | 一一对应 Alpha 掩码：强度 = Alpha 0–1；羽化 = Alpha 渐变（**证明 H2：PICO Connect 按每像素 Alpha 合成**）；白边 = 掩码边缘的白色描边；曲线/多边形 = 3D 平面上的 SDF 掩码逐眼投影。`XR_FB_passthrough` 的风格项做不出羽化渐变 |
| 5 | 「首次在 AeriPane Plus 选择 DCS 程序，之后从 AeriPane Plus 启动」 | 启动器 + 注入。最合理形态 = **OpenXR 隐式 API 层**（OpenKneeboard / OpenXR Toolkit 同款部署），由启动器拉起 DCS 并保证层被加载 |
| 6 | 游戏内工具栏 / 锚点 / 提示文字 / 青色轮廓（截图可见） | 层自己渲染叠加内容并自带手柄 Action Set；Profile 按游戏/机型记忆；与 OpenKneeboard 的「层 + 自绘 UI + 自读手柄」一致 |
| 7 | 仅支持 PICO XR 运行时（`PicoStreamingXR`），不支持 VD | Alpha 镂空依赖 PICO Connect 的 alpha blend 串流通路；VD 需要另一套 chroma-key 后端，他们没有做 |

**推断不了的实现细节（闭源）**：标准 OpenXR 隐式层还是等价的 D3D11/运行时挂钩；Alpha 是原地写还是自建 swapchain 拷贝；强制混合用的具体标志（`XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT` / `XR_FB_composition_layer_alpha_blend` 等）。这些是工程细节，不影响路线判断。

#### 3.8.3 截图里可借鉴的 UX（来自 aeripane.com 的 Plus 实拍图）

- **游戏内浮动工具栏**（DCS 座舱上方）：矩形 / 圆形 / 手绘曲线 / 确认 / 撤销 / 透视强度 / 羽化± / 缩放 / 适应 / 添加 / 隐藏 / 重置 / 关闭；下方带状态提示文字（如「锚点已选中，可拖动控制柄｜A：应用路径｜B：撤销｜长按 B 两秒：重新画线」）与 tooltip（「缩小窗口，保持宽高比例」）。
- **锚点编辑**：多边形在 3D 空间里贴合真实面板，青色轮廓 + 可拖控制点；曲率/贝塞尔；A 应用、B 撤销、长按 B 重画。
- **效果**：圆角多边形罩住真实中央 UFC 面板与手（内部 = VST 现实），其余 = DCS 座舱；白色描边 / 羽化 / 透视强度可调；工具栏可隐藏；布局记忆。
- **两个产品的关系**：AeriPane（Shared Space）= 端侧空间窗口 + 端侧「现实透视窗口」（由头显提供、非 PC 相机采集，推测为 SpatialML RelaxMR 读回在自家 Spatial 窗口内渲染）；AeriPane Plus = PC 端串流内透视。两者共用同一个 Windows App。

#### 3.8.4 对项目的含义（更新）

1. **H1（层强制 ALPHA_BLEND 被 PicoStreamingXR 接受）、H2（每像素 Alpha、羽化、不透明度）、H4（隐式层加载）、H5（性能）已被一个在售产品在 Space Pro + PICO Connect（PICO XR 运行时）+ D3D11 + DCS 上验证**。我们不必再赌这些假设；仍需做 S1/S3 拿到自己的数值与日志，但风险从「未知」降为「复现」。
2. **用户要的 Plus 功能不需要头显端 App**；「两个环境的 app」是 AeriPane（Shared Space 版）的形态，不是 Plus。Plus = 单 PC 端：启动器 + OpenXR 层 + 游戏内编辑器 + Profile。
3. **AeriPane Plus 的边界 = 我们的差异化空间**：它只支持 DCS + D3D11 + PICO XR 运行时 + 关闭 Quad Views。我们可以做：
   - D3D12（MSFS 2024）、Vulkan（X-Plane 12，OpenXR 下）；
   - Quad Views 兼容或启动前自动检测提示；
   - 虚拟桌面 VDXR 的 chroma-key 后端（同层双后端）；
   - 更丰富的形状（贝塞尔/镜像、盒体、多点）、多 Profile、HOTAS/键盘绑定、外部相机/窗口纹理后端（OpenKneeboard 式）；
   - 如确需「头显相机像素进 PC」，才走 §3.7 的 R5a（ALVR 类自研串流客户端），那是另一个量级的项目。
4. **工作量修正**：路线已被证明，剩下是工程实现（D3D11 层 + Alpha 掩码着色器 + 手柄编辑器/工具栏 + Profile + 启动器）。单人 Phase 1 MVP（D3D11、矩形/圆/多边形、移动/缩放、透明度/羽化、工具栏）约 3–4 周；做到 Plus 同级（多窗、曲线、描边、布局记忆、启动器、授权/安装器）约 2–3 个月；再加 D3D12/Vulkan/VD 后端另计。

### 3.9 目标收窄：iRacing + PICO XR 运行时（PicoStreamingXR）+ D3D11（2026-12-27 二次确认）

**范围决定**：只做 R1（PC 端 OpenXR 隐式层 + D3D11 Alpha 镂空 + PICO XR 运行时 Alpha Blending）；暂不做 R1b/R2（VD chroma-key）/R4/R5；不开发头显端 App，不采集头显相机帧。对标 AeriPane Plus（DCS + D3D11）的路线，把目标游戏换成 iRacing。

#### 3.9.1 iRacing 的事实（与实现相关）

| 事实 | 说明 | 来源 |
|---|---|---|
| 显示模式 | iRacing UI 右上角可选 **Monitor / Oculus / OpenVR / OpenXR / CloudXR**；官方推荐 OpenXR（「newest and most universally supported display mode」） | 【官方】iRacing Support《What You Need to Play iRacing in VR》《Sim Graphics Device Selection》 |
| 图形接口 | 当前引擎为 **D3D11**（OpenXR 模式配置文件 `Documents\iRacing\rendererDX11OpenXR.ini`）；DX12「Spark」新引擎在开发中（2026 年仍未上线），上线后需补 D3D12 | 【官方/三方】iRacing 支持文档、2026 开发更新/媒体 |
| OpenXR 配置（`rendererDX11OpenXR.ini`） | `[OpenXR]` 段的 `DepthLayerExtensionEnabled`（iRacing 是极少数提交 depth layer 的游戏）；2026 S3 新增 `ResolutionScalePct`（相对运行时推荐分辨率的缩放） | 【三方】OpenKneeboard Known Issues；simracingcockpit.gg |
| Depth layer 的坑 | iRacing 提交 depth 会暴露运行时 bug（overlay 被座舱遮挡、IPD、性能、水波纹等）；OpenKneeboard 建议把 **`DepthLayerExtensionEnabled` 设为 `0`**（该设置只影响 OpenXR 模式） | 【三方】OpenKneeboard Known Issues / Compat；Racelab 文档 |
| 原生注视点渲染 | iRacing 已原生支持 FFR/DFR（官方通知：不要再装 OpenXR Toolkit；OpenXR Toolkit 已停止维护并已知引起性能/显示问题） | 【官方】iRacing Support《Notice Regarding OpenXR Toolkit》 |
| 反作弊与注入 | OpenKneeboard 兼容表：iRacing **Native OpenXR ✅**（可工作）；「Support for other APIs is blocked by the anti-cheat software」——非 OpenXR 的注入/挂钩方式会被反作弊拦；OpenKneeboard 声明截至 2026-02 未收到任何游戏封号报告，但理论风险存在 | 【三方】OpenKneeboard Compatibility / Anti-Cheat |
| 键位 | iRacing 默认 `;` 为「Reset HMD」（重置 VR 视角中心）；玩家用方向盘/踏板，不依赖 VR 手柄驾驶 | 【官方】iRacing Support |
| PICO 串流 | PICO Connect 20.6.7（Space Pro）内置 `PicoStreamingXR`（OpenXR 串流）；2024 年 Pico 4 时代社区曾反馈 iRacing + PICO Connect 需要用 SteamVR 运行时，Space Pro/PICO Connect 20.x 的 PicoStreamingXR 对 iRacing 的兼容性需真机确认（S-iR0） | 【社区】Reddit；【待验证】 |

#### 3.9.2 对 iRacing 实现要点（在我们的 R1 层里）

1. **只走 OpenXR 隐式层，绝不 hook DXGI/D3D11 或读游戏内存**：iRacing 反作弊拦的是非 OpenXR 路径；OpenKneeboard 用原生 OpenXR + API 层是已验证可行的路线。我们的层只改写自己的 `xrEndFrame` 合成内容 + 读取自己 Action Set，不注入输入、不碰游戏内存。上线前用 Test Drive/离线测试做反作弊观察，并在说明里如实披露。
2. **启动器预检（Launch Preflight）**：
   - 当前默认 OpenXR 运行时是否为 `PicoStreamingXR`（查注册表 `HKLM\SOFTWARE\Khronos\OpenXR\1\ActiveRuntime` → `ps_xrt\picostreaming-openxr.json`）；
   - iRacing 显示模式是否为 OpenXR（引导在 iRacing UI 右上角选 OpenXR；不是 OpenXR 模式时层不会生效）；
   - `DepthLayerExtensionEnabled` 是否为 `0`（提供「一键改为 0」并备份原 ini；同时保留 1 的兼容性测试项）；
   - Quad Views 不适用于 iRacing（iRacing 无 Quad Views）；
   - 层是否被加载（层的日志/自检）。
3. **iRacing 的 D3D11 投影 swapchain 处理**：
   - iRacing 使用单通道立体（SPS，纹理数组两 slice），层要把 alpha pass 应用到 **两个 slice**（以及每眼视图各自的掩码投影）；
   - 先读取实际 swapchain 格式/尺寸/usage；若为 `B8G8R8A8_UNORM_SRGB` / `R8G8B8A8_UNORM_SRGB` 可原地写 alpha；若格式无 alpha 或不可改，再起自建目标拷贝（参照 §4.2）；
   - iRacing 阴影/反锯齿/延迟渲染的 alpha 写入均被层的掩码覆盖，需验证预乘与 sRGB；
   - iRacing 原生 FFR/DFR 不影响我们的 alpha pass（只改 alpha），但要在开启 DFR 下测边缘与性能。
4. **模拟赛车 UX 的落点**（与飞行的差异）：
   - 常见透视对象：真实方向盘 + 手（会随力反馈转动）、按钮盒/中控、序列档/H 档、手刹、键盘、水杯/手机；
   - 「描图模式」（整帧降到半透明，透过 VST 看到真实座舱）+ 控制器射线画轮廓，是配准真实外设的关键；也可在桌面端用数值精调；
   - 真实方向盘会转动 → 掩码区域要留足运动范围，或后续做「跟随真实方向盘/手」的进阶模式（需要相机帧或追踪，暂不做；先用固定窗）；
   - 与 iRacing 对齐：玩家在座舱里按 iRacing 的 `Reset HMD`（`;`）重置虚拟视角后，用我们的「Recenter All」（建议与 `;` 绑定同一键/按钮）把透视窗重新对到真实外设；告诉玩家不要重画 Guardian；
   - iRacing 玩家主要用方向盘/键鼠：手柄只在「进 VR 编辑」时拿起来用（射线、扳机、摇杆缩放），平时可以放手；再提供键盘快捷键（Ctrl+Alt+…）与桌面伴侣（精确数值/Profile 切换），并把「显示/隐藏全部」「Recenter」「编辑模式」做成可绑定键（便于绑定到按钮盒/方向盘按键）。
   - 布局记忆：按车型/座舱（同一套外设位置可复用多个车型），Profile 自动加载。
5. **性能与画质**：
   - iRacing 对 CPU/GPU 敏感，透视窗 Alpha pass 只在掩码包围盒内做（多数帧仅占屏幕一小块），开销可忽略；
   - PICO Connect：先 USB 3.x（1000 Mbps 档）+ H.264 高码率；Wi-Fi 6E/7 600 Mbps 次之；DP-PCVR（Beta）保留 VST，后续验证 alpha 镂空是否一致；
   - 串流分辨率档（Legend+ 5184×5184/眼）与 iRacing 自身 `ResolutionScalePct`、原生 DFR 一起调；以 90 fps 稳定优先；
   - 边缘：先羽化 + 可选 2–3 px 黑/白描边，观察 H.264 压缩边缘；不合适就提码率。

#### 3.9.3 iRacing 专项验证（替换/前置于 §6 的通用 Spike）

| 编号 | 目的 | 方法 | 通过标准 | 估时 |
|---|---|---|---|---|
| **S-iR0** | iRacing + PICO Connect + PicoStreamingXR 基础链路 | 设 `PicoStreamingXR` 为默认 OpenXR 运行时；iRacing UI 选 OpenXR 显示模式；USB 连接 Space Pro；跑 Test Drive；记录运行时/扩展/配置 | iRacing 在 PicoStreamingXR 下正常串流（90 fps） | 0.5–1 天 |
| **S-iR1** | 最小隐式层 + 强制 ALPHA_BLEND | 隐式层只 hook `xrEndFrame`：强制 `ALPHA_BLEND` + 整帧 alpha 0.5 或固定矩形 alpha=0；分别测 `DepthLayerExtensionEnabled=0/1`；观察反作弊/崩溃/画面 | 出现稳定可用的透明区域；iRacing 不报错/不封禁；确定 depth 设置 | 2–4 天 |
| **S-iR2** | iRacing D3D11 swapchain alpha pass | 读取 swapchain 格式/尺寸/slice；在掩码包围盒内写 alpha（先硬矩形，再圆角+SDF 羽化）；验证双眼/预乘/sRGB | 边缘正确、无重影、无性能问题 | 3–5 天 |
| **S-iR3** | 手柄编辑器 + 工具栏 + 锚定 | 层内 Action Set + 游戏内浮动工具栏（矩形/圆/曲线/确认/撤销/羽化/强度/缩放/隐藏）；描图模式；3D 空间锁定；Recenter 与 iRacing `Reset HMD` 配合 | 在 iRacing 座舱内完成「描图→应用→微调→保存」全流程 | 1–2 周 |
| **S-iR4** | 性能/画质矩阵 | 分辨率档 × H.264 码率 × USB/Wi-Fi × 羽化/描边 × DFR 开关；GPU 占用与帧时间 | 给出默认档与最低 GPU 门槛 | 2–3 天 |
| **S-iR5** | 启动器/预检 | 检查 ActiveRuntime、显示模式、DepthLayerExtensionEnabled、层加载；一键改 ini（备份）；从启动器启动 iRacing | 非 OpenXR 模式/错误运行时有明确提示与修复 | 2–3 天 |

#### 3.9.4 iRacing MVP 范围与工期（修订）

| 阶段 | 内容 | 估时 |
|---|---|---|
| Phase 0 | S-iR0 + S-iR1（证伪/证实；重点看 iRacing 反作弊与 PicoStreamingXR） | 0.5–1 周 |
| Phase 1 MVP | D3D11 层（SPS 两 slice）+ 矩形/圆/圆角/多边形（锚点，暂不做曲线）+ 描图模式 + 手柄移动/缩放 + 透视强度/羽化 + 布局记忆 + 游戏内精简工具栏；iRacing 实测 | 3–4 周 |
| Phase 2 对标 Plus | 多窗、曲线/贝塞尔、白色描边、距离/旋转/重定位、完整工具栏与提示、启动器/预检、ini 修正、Profile 自动加载、键盘/按钮盒快捷键 | 3–5 周 |
| Phase 3 进阶 | 跟随真实方向盘/手（需相机帧→R5a，或固定窗先够用）、外部相机/窗口纹理后端（OpenKneeboard 式）、DP-PCVR alpha 验证、iRacing DX12 适配、更多串流/运行时后端 | 按需 |

> 结论：**iRacing 让目标更聚焦、风险更低**——只需 D3D11 + PicoStreamingXR + PC 端 OpenXR 层；iRacing 原生 OpenXR 且反作弊容忍 OpenXR API 层（OpenKneeboard 已验证）是最有利的两条。最需要先验证的是 **S-iR0（PicoStreamingXR 是否顺利带 iRacing）** 与 **S-iR1（层 + 反作弊 + depth layer 设置）**。

---

## 4. 推荐方案详细设计（R1，预留 R1b/R2/R4 后端）

> 项目代号沿用目录名：**PSP Desk Portal**（PICO Space Pro 的现实窗口 / 透视门户）。

### 4.1 总体架构

```
[OpenXR 游戏 (DCS / MSFS / X-Plane ...)]
      │  xrEndFrame：投影层（原本 OPAQUE）
      ▼
[PSP Desk Portal —— OpenXR 隐式 API 层 (x64 DLL)]        ◄──共享内存/管道──► [桌面伴侣：Profile/精调/预览]
      │  · 投影 swapchain 后处理：抠图区域写 alpha = 0（可羽化）
      │  · 改写 xrEndFrame：environmentBlendMode = ALPHA_BLEND + layer flags
      │  · 自绘叠加：编辑 gizmo / 描图模式 / 浮动工具条
      │  · 自建 Action Set 读手柄；锚定与 Profile；并发控制
      ▼
[PicoStreamingXR —— PICO Connect 内置 OpenXR 运行时 (ps_xrt)]
      │  编码（H.264 / HEVC / AV1）→ Wi-Fi / USB / DP-PCVR (Beta)
      ▼
[PICO Space Pro —— PICO Connect 头显端 + 系统合成器]
      │  VST 彩色透视层（底）+ 解码后的游戏帧（按 alpha 混合）
      ▼
[显示：镂空处 = 真实仪表（VST），其余 = 游戏画面]
```

**后端抽象**（同一套编辑器/遮罩/几何，可切换输出方式）：

| 后端 | 行为 | 状态 |
|---|---|---|
| `PicoAlphaBackend`（R1） | 改游戏帧 alpha + 强制 ALPHA_BLEND | 主线，先验证 |
| `PicoNativePassthroughBackend`（R1b） | 用 `XR_FB_passthrough` + 三角网格 | 探针通过则替换主线 |
| `VdChromaKeyBackend`（R2） | 遮罩区域画 key 色（quad 层或帧内绘制） | 快速原型/第二后端 |
| `CameraTextureBackend`（R4） | 遮罩区域画外部相机/窗口纹理 | 保底/互补 |

### 4.2 OpenXR 隐式 API 层（核心模块）

**语言/形态**：C++20，x64 DLL；注册为 OpenXR 隐式 API 层（`HKLM\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit`，DWORD 0 = 启用；同时提供安装器与开关）。参考 OpenKneeboard 的层注册与 `xrGetInstanceProcAddr` 链式分发。

**拦截点（首批）**：

| 函数 | 用途 |
|---|---|
| `xrGetInstanceProcAddr` | 分发自己的钩子；枚举实例扩展 |
| `xrCreateInstance` / `xrDestroyInstance` | 记录 app 信息（应用名/版本，用于 profile 自动加载）；创建自己的 action set（session 后） |
| `xrGetSystem` / `xrEnumerateEnvironmentBlendModes` | 确认 ALPHA_BLEND 是否在运行时支持列表里 |
| `xrCreateSession` / `xrDestroySession` | 初始化渲染器、输入、IPC |
| `xrCreateSwapchain` / `xrEnumerateSwapchainImages` | 识别投影 swapchain（format、尺寸、usage），必要时创建自己的 alpha-capable 目标 |
| `xrAcquireSwapchainImage` / `xrWaitSwapchainImage` / `xrReleaseSwapchainImage` | 记录帧图像与可用时机 |
| `xrLocateViews` / `xrLocateSpace` | 每眼视图矩阵、手柄/头部位姿、Portal 锚定 |
| `xrSuggestInteractionProfileBindings` / `xrAttachSessionActionSets` / `xrSyncActions` / `xrGetActionState*` | 自建 Action Set（参考 PassthroughForge 的自建议绑定做法：为常见 profile 补 grip/aim pose 绑定） |
| `xrEndFrame` | 核心：alpha pass 触发点 + 改写 `environmentBlendMode` / layer flags + 追加自己的合成层 + 渲染 gizmo |
| `xrApplyHapticFeedback` | 抓取/吸附/缩放步进时的触觉反馈 |

**投影 swapchain 的 Alpha 处理（关键路径）**：

1. **优先原地写 Alpha**：多数 OpenXR 游戏的投影 swapchain 是 `R8G8B8A8_UNORM(_SRGB)` / `B8G8R8A8_UNORM(_SRGB)`。层在 `xrReleaseSwapchainImage` 前（或 `xrEndFrame` 里对已 release 的纹理）对**遮罩包围盒**做一次 GPU pass：遮罩外写 alpha=1，遮罩内按 SDF 写 alpha=0~1（羽化）；同时按需预乘 RGB（`rgb *= a`）以避免混合发白/发黑。只处理包围盒可大幅降低开销。
2. **格式不支持 Alpha 时**（`RGB10A2`、`R16G16B16A16_FLOAT`、无 alpha 的格式）：层在 `xrCreateSwapchain` 时创建自己的 RGBA8/RGBA16F 内部目标，游戏每帧渲染完后 blit+mask 到该目标，再把该目标作为投影层提交（参考 xrperf 类层、OBS Mirror 的换 target 做法）。注意 HDR/线性空间与色彩空间（sRGB）的匹配。
3. **强制混合**：改写 `XrFrameEndInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND`；在投影层 `flags` 上置 `XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT`（若运行时按预乘处理则不需要 `UNPREMULTIPLIED`；若需要直通 alpha，则置 `UNPREMULTIPLIED_ALPHA_BIT`，看 H2 结果）。若 `PicoStreamingXR` 暴露 `XR_FB_composition_layer_alpha_blend`，可挂 `XrCompositionLayerAlphaBlendFB`（`srcColor=ONE, dstColor=ONE_MINUS_SRC_ALPHA` 等）作为更明确的表达——协议里 `use_alpha_blend_fb_extension` 字段存在，值得试。
4. **多子层/合成层**：游戏若自带 quad/cylinder/equirect 层（菜单、视频），投影层 alpha 镂空对其无效——需要额外处理（通常模拟飞行没有这个问题；记录并在 UI 中提示）。
5. **不破坏游戏**：不改游戏的状态、不读它的 swapchain 内容（除自己的 alpha pass）；所有调用透传。避免与 OpenXR Toolkit 等层冲突：不假设只有一个 space/swapchain，层顺序放在靠近运行时一侧（参考 OpenKneeboard 的排序建议）。

**遮罩/几何渲染**：

- 形状：圆角矩形、椭圆、任意简单多边形（含曲线/贝塞尔细分）、3D 盒体（6 面，内部可见，适合脚舵/杯架/侧杆）。
- 每眼独立计算：Portal 是世界空间中的面片/网格，按 `xrLocateViews` 的每眼 view-projection 投影成屏幕空间遮罩；双眼自动得到正确视差（贴在真实座舱上时，左右眼看到的「洞」与真实仪表对齐）。
- 着色器：SDF 求距离 → 抗锯齿（1–2 px）+ 羽化宽度（米 / 像素）→ alpha；不透明度参数（0–1）；可选「描边/黑边」（防止压缩彩边，也做视觉边界）。
- 编辑态叠加：手柄射线、控制点、边框虚线、半透明「描图纸」模式（整帧 alpha 降到 0.1–0.3，或仅遮罩外降到 0.2，见 §5.1）、浮动工具条（quad 层或直接画进帧）。

**输入（手柄）**：

- 独立 Action Set（例如 `pspportal`）：左右手 `aim/pose`、`grip/click`、`trigger/value/click`、`thumbstick/x,y`、`menu/click`、`a/b/x/y`（按 profile 建议绑定）。
- 典型手势：握持键抓取 Portal；摇杆推拉缩放；扳机放置控制点/确认；菜单键切换编辑模式；双手握持同时缩放/旋转。
- 与游戏输入并存：层只读取，不消耗游戏输入（同 OpenKneeboard/PassthroughForge 的做法）；若某游戏 action 冲突，可在伴侣程序里改键或只用组合键。
- 触觉：`xrApplyHapticFeedback` 做轻微 click 确认/边界吸附提示。

**坐标与锚定**：

- 锚定空间：优先 `LOCAL`/`STAGE`（房间/守护者空间，跨会话稳定）；可选 `LOCAL_FLOOR`。不要依赖 `VIEW`（头动会漂）。
- 两种模式：**世界锁定**（贴在真实座舱/桌面，推荐默认）与 **控制器跟随**（把 Portal 绑到左手柄/追踪器，适合脚舵、杯架等移动物或没有固定参照时）。
- Recenter：提供「把全部 Portal 刚体变换到当前视线前方」的操作（不改变相对布局），并记录参考帧到 Profile；提示用户不要重画 Guardian/房间边界，否则原点变化需要 Recenter。
- 与游戏内 recenter 的关系：游戏 recenter 只动虚拟座舱；Portal 留在真实空间——这正好可以「用游戏内座位/相机调整把虚拟座舱对到现实抠图上」（模拟飞行玩家的实际工作流）。

**Profile 与持久化**：

```jsonc
{
  "schema": 1,
  "profiles": [
    {
      "name": "F/A-18C",
      "app": "DCS.exe",
      "anchor": "stage",            // local | stage | stage_floor
      "frame": { "pos": [..], "rot": [..] }, // 保存的参考帧（recenter 结果）
      "portals": [
        { "id": "mfd-left", "type": "polygon", "points": [[u,v],...],
          "pose": {"pos": [...], "rot": [...]}, "size": [0.30, 0.22],
          "feather": 0.006, "opacity": 1.0, "border": 0.0, "follow": null },
        { "id": "throttle", "type": "rounded_rect", "radius": 0.02,
          "pose": {...}, "size": [0.12, 0.18], "feather": 0.004, "opacity": 0.9 }
      ]
    }
  ]
}
```

### 4.3 桌面伴侣程序（可选但强烈建议）

- 技术栈：C++/Rust + Dear ImGui / Qt / Tauri 均可；轻量常驻托盘。
- 职责：Profile 管理（新建/另存/自动加载）、数值精调（位置/旋转/尺寸/羽化/不透明度）、键位与 HOTAS 绑定、运行状态与日志、`Recenter All`、编辑模式开关、截图/诊断（保存层内合成预览）。
- 与层通信：共享内存（每帧状态）+ 命名管道 / 本地 TCP（命令/事件），协议带版本号（PassthroughForge 用共享内存的踩坑经验可借鉴）。

### 4.4 PICO Connect 侧配置与建议

1. **用 PicoStreamingXR，不要用 SteamVR 运行时**：运行 `C:\Program Files\PICO Connect\openvr_driver\resources\ps_xrt\add_runtime.bat`（管理员）或 OpenXR Explorer 将运行时设为 `PicoStreamingXR`（【社区】）。SteamVR 模式是否支持 alpha blend 未验证；先不要依赖。
2. 连接方式：先 USB 3.x（最高 1000 Mbps、稳定）验证；再测 Wi-Fi 6E/7（600 Mbps，5/6 GHz、160 MHz）与 DP-PCVR（Beta）。DP-PCVR 保留 VST 且无编解码，是后续最佳画质目标（需报名公测）。
3. 编码/码率：优先 H.264 高码率档（社区口径无线 600 / 有线 1000 Mbps；HEVC/AV1 上限约 150 Mbps）；关注「清晰度」档位与 SteamVR 叠加分辨率，避免超过 GPU 能力。
4. GPU：5K×5K×2×90 Hz 的渲染 + 层 alpha pass + 编码，建议 RTX 4080/5080 级别起；N 卡编码器兼容性最好。
5. 系统设置：关闭/退出其他注入层的工具做对照；保留 OpenXR Toolkit 时注意层顺序。

### 4.5 性能预算（估算，待 S5 实测）

- 渲染分辨率按 5184×5184/眼、RGBA8 计：每帧 2×5184²×4 B ≈ 215 MB；90 Hz 约 19 GB/s 读 + 19 GB/s 写（若原地 alpha-only 写可只写 alpha 通道，实际带宽更低）。现代独显带宽 700–1800 GB/s，GPU pass 预计 1–2 ms 量级；只在 Portal 包围盒内处理可再降一个量级。真正的成本大头仍是游戏渲染与视频编码。
- 端到端延迟：VST 合成发生在头显本地（官方称 <10 ms），不随串流往返；游戏画面延迟由串流链路决定。镂空区在头动时可能因透视重投影与游戏帧同步出现轻微「跟随」差异，需要 S5 评估舒适度。

---

## 5. 抠图与手柄交互设计（MVP → 进阶）

### 5.1 创建流程（借鉴 PassthroughForge 的 Trace VR + VirtualRealCockpit 的 Canvas/Box）

1. **进入编辑模式**：双击控制器菜单键 / 伴侣程序按钮 / 可绑定快捷键。游戏不暂停。
2. **描图模式（Trace VR）**：整帧（或遮罩外）Alpha 降到 0.15–0.3，透过 VST 直接看到真实仪表；面前弹出一块世界锁定的网格画布 + 浮动工具条（矩形 / 椭圆 / 多边形 / 撤销 / 清除 / 确认 / 取消）。
3. **画形状**：手柄射线在画布上拖矩形/椭圆，或逐点放多边形顶点（扳机加点，首点/菜单键闭合；支持「镜像」画对称轮廓）。画出的形状先以描边+半透明预览。
4. **确认**：退出描图模式，整帧恢复不透明，只有形状内是透明洞 → 立即看到真实仪表。
5. **微调**：握持键抓住 Portal 移动（6DoF）；摇杆缩放（按住 Shift/扳机切换为旋转或羽化）；双手抓取可整体缩放/旋转；数值可在桌面端精调。可一键「Face Me / 对准视野中心」。
6. **锚定与保存**：默认世界锁定；可切换「跟随手柄/追踪器」；保存为 Profile（按机型/游戏自动加载）。
7. **飞行中**：Portal 常驻；可设置「注视时才显示」「仅按住某键显示」「不透明度」等（进阶）。

### 5.2 手柄映射（建议默认，全部可改）

| 操作 | 手柄输入 | 说明 |
|---|---|---|
| 进入/退出编辑模式 | 长按左 Menu（或双击） | 也可绑定键盘（Ctrl+Alt+E）或 HOTAS |
| 选取 Portal | 射线 + 扳机 | 命中高亮；再次扳机进入变换 |
| 移动 Portal | 握住 Grip 拖动 | 世界锁定下为平移；靠近平面时贴面 |
| 缩放 | 摇杆上下（或双手握持拉开/合拢） | 步进 + 连续两种；触觉刻度 |
| 旋转 | 扳机 + 摇杆左右 / Grip + 摇杆 | 绕法线/俯仰/偏航 |
| 羽化 / 不透明度 | 按住 Menu + 摇杆左右 / 上下（编辑态） | 有数值提示 |
| 新增形状 | 工具条选工具后扳机拖拽/逐点 | 多边形：扳机加点、B 闭合 |
| 撤销 / 删除 | B 键 / 工具条 | 长按 B 清空当前 Portal |
| 显示/隐藏全部 | 双击右 Menu / HOTAS 按钮 | 常见诉求：一键对比 |
| Recenter All | 组合键（默认 Ctrl+Del）+ HOTAS 同绑 | 同 PassthroughForge 经验：与游戏 VR 视角重置绑同一个 HOTAS 键 |
| 保存 Profile | 工具条 / 桌面端 | 自动保存 + 手动另存 |

### 5.3 交互细节与工程注意事项

- **画布位置**：Trace 画布放在用户当前视线前方 0.6–1.0 m，跟随一次后世界锁定；用户可在画布上描真实座舱。「Face Me」把画布正对头部。
- **不要依赖头显 proximity sensor 的休眠逻辑**（摘戴头显可能触发重定位/平台空间变化——PassthroughForge 记录了 Quest 的踩坑，PICO 同样要测）；Recenter 语义要稳。
- **多 Profile 自动匹配**：按 OpenXR 应用名/exe 自动加载上次用的 Profile；不同机型（F-18 / 737 / C172）切换。
- **描图模式下的性能**：整帧低 Alpha 时游戏画面仍全速渲染，不额外做冻结/降载，保持实现简单。
- **安全**：编辑模式下控制器射线只作用于层，不向游戏注入额外按键；避免误触游戏内武器/菜单键。

### 5.4 竞品对照与差异化

| 产品 | 运行时 | 方式 | 备注 |
|---|---|---|---|
| XP-Passthrough（X-Plane 12 插件） | PICO Connect（alpha blend）、Virtual Desktop（chroma-key） | 应用内插件 + 3D 多边形窗口 | 证明 PICO Connect alpha blend 可行；只限 X-Plane；PICO 设备口径 Pico 4 Ultra/4 Pro |
| PassthroughForge | Virtual Desktop（chroma-key） | OpenXR API 层 + 完整编辑器 | DCS/MSFS/X-Plane 12，Quest 3 + Pico via VD；功能最全的参考 |
| VirtualRealCockpit | VD chroma-key / Meta Link / Auto | 应用内 Canvas/Box | 模拟赛车向，盒子模式适合换挡杆/杯架 |
| OpenKneeboard | 任意 OpenXR 运行时 | OpenXR API 层，追加 quad 层显示窗口/PDF | 纹理注入的范式，不是现实透视 |
| **PSP Desk Portal（本方案）** | **PICO Connect（PicoStreamingXR）原生 alpha blend（R1）** | **OpenXR API 层 + 手柄原生编辑 + Profile** | 不依赖 VD；无 key 色边；面向 Space Pro 眼动对焦 VST；可兼容 R2/R4 后端 |

---

## 6. 验证计划（拿到设备后按顺序做，先证伪再投入）

| Spike | 目的 | 方法 | 通过标准 | 估时 |
|---|---|---|---|---|
| **S0** 环境 | 跑通 PICO Connect 的 OpenXR 运行时与工具链 | 装 PICO Connect 20.6.7；`add_runtime.bat` 设 PicoStreamingXR；OpenXR Explorer 看当前运行时与扩展；跑一个已知 OpenXR 游戏（DCS） | 游戏经 PicoStreamingXR 串流成功；记录扩展/混合模式清单 | 0.5 天 |
| **S1** 运行时能力探测 | 确认 H1/H2/H3 的运行时基础 | 写最小 OpenXR C++ 程序（D3D11）：`xrEnumerateEnvironmentBlendModes`；打印实例扩展（找 `XR_FB_passthrough`、`XR_FB_triangle_mesh`、`XR_FB_composition_layer_alpha_blend`、PICO 扩展）；请求 ALPHA_BLEND，画「alpha 棋盘/透明洞」；同时可跑 X-Plane 12 + XP-Passthrough 作对照 | 枚举到 ALPHA_BLEND；透明洞处能看到 VST；记录扩展是否存在 | 1–2 天 |
| **S2** 运行时 passthrough 探针（可选高收益） | 判断 R1b 是否可行 | 在 S1 程序里尝试 `xrCreatePassthroughFB`/`xrCreateGeometryInstanceFB`（`XR_FB_triangle_mesh`）或等价 PICO 扩展；抓 PICO Connect 日志 | 能创建并看到 VST 出现在网格内 → 直接切 R1b | 1 天 |
| **S3** 最小隐式层 | 验证 H1/H2/H4 | 写隐式层：只 hook `xrEndFrame`，强制 ALPHA_BLEND + 投影层 alpha/source 标志；在 DCS（D3D11，OPAQUE 游戏）上先做「整屏 alpha 乘 0.5」或固定矩形 alpha=0；观察 VST 是否透出 | DCS 画面出现稳定的透明矩形（能看见现实）；游戏不崩 | 2–3 天 |
| **S4** 层内输入与编辑 | 验证手柄控制链路 | 层内建 Action Set 读手柄；显示一个跟随手柄的 Portal 框；Grip 拖动、摇杆缩放；写入/读取 JSON | 可移动/缩放并持久化；不干扰游戏输入 | 3–5 天 |
| **S5** 画质/性能矩阵 | 决定默认设置与边界情况 | 分辨率（3K/4K/5K per eye）× 编码（H.264/HEVC/AV1、码率）× 连接（USB/Wi-Fi/DP Beta）× 羽化/不透明度；测 GPU 耗时、边缘伪影、延迟体感；测 MSFS 2024（D3D12）、X-Plane 12（Vulkan） | 给出可用画质档位与陪跑 GPU 门槛；明确是否需要黑边/描边 | 2–3 天 |
| **S6** D3D12 / Vulkan 支持 | 覆盖 MSFS 2024 / X-Plane 12 | 层内实现 D3D12（D3D12-on-12 或原生）与 Vulkan 的 alpha pass/纹理互操作 | 两类游戏同样出现透明洞 | 5–10 天 |
| **T1–T5** 双端架构专项验证（=原 S7，必做） | 判定用户的「头显端采集 App + stock 串流」能否成立 | 见 §3.7.4：RelaxMR 示例 App / Full Space 占用 / Android 相机枚举 / PC 运行时扩展探测 / 后台存活 | T2 是否能在 Full Space 串流下持续拿到 VST 帧（预期：不能） | 0.5–1 天 |

**Kill criteria（决策点）**：
- 若 S3 中 PicoStreamingXR 完全不接受层强制的 ALPHA_BLEND/每像素 alpha → R1 对「不改造游戏」不可行；转向 R1b（若 S2 通过）、R2（VD chroma-key）或 R4（外部相机）；或对支持 alpha blend 的游戏（X-Plane 12 原生/插件）做增强。
- 若 S2 原生 passthrough 可用 → 直接升级为 R1b 主线，S3 的 alpha 后处理可省。
- 若 S5 边缘质量不可接受 → 增加 2–3 px 黑边/描边（PassthroughForge 经验）或降低羽化；DP-PCVR Beta 作为高码率出路。

---

## 7. 风险登记

| 风险 | 概率 | 影响 | 缓解 |
|---|---|---|---|
| H1：运行时忽略层改写的混合模式 | 中 | R1 失效 | S3 先验；R1b/R2/R4 备用；对游戏级 alpha（X-Plane）保留支持 |
| H2：只支持整层不透明度，不支持每像素 alpha | 中低 | 无羽化/只能硬边 | 硬边 + 黑边；或 R1b；或 VD |
| 每像素 alpha 经编码后边缘破损 | 中 | 观感下降 | 码率/编码选择；黑边；S5 量化 |
| API 层与 PicoStreamingXR/其他层不兼容 | 中 | 不稳定/崩溃 | 最小钩子面；层顺序指引；不读别人 swapchain；回归测试 3 个模拟 |
| 5K/眼 90 Hz 下后处理开销 | 中 | 帧率下降 | 包围盒内处理；原地 alpha-only 写；让用户选分辨率档 |
| 跨图形 API 工作量大（D3D11/12/Vulkan） | 高 | 工期拉长 | 先 D3D11（DCS）→ D3D12（MSFS）→ Vulkan（X-Plane 可选） |
| PICO Connect 更新改变行为 | 中 | 回归 | 版本探测 + 启动自检（枚举/试混合）；保留 VD/相机后端 |
| 反作弊/厂商政策 | 低中 | 部分游戏拒载 | OpenXR 隐式层是行业惯例（OpenXR Toolkit/OpenKneeboard/PassthroughForge 均如此）；避开有明显反作弊的竞技游戏；文档明示 |
| 非官方行为无 PICO 背书 | 高 | 无法作为卖点保证 | 向 PICO 官方确认（§9）；必要时申请 PICO 开发者支持/合作 |
| 用户对「镂空 vs 相机帧」预期不一致 | 中 | 需求偏差 | 立项前对齐 §2 语义差别；把「相机像素」需求导向 R4/端侧 |

---

## 8. 里程碑与工时估算（1 名熟练 C++/GPU 开发，含验证）

| 阶段 | 内容 | 估时 |
|---|---|---|
| Phase 0 验证 | S0–S3（含 S2 原生 passthrough 探针） | 1–1.5 周 |
| Phase 1 MVP | D3D11；圆角矩形/椭圆；描图模式 + 创建；Grip 移动/摇杆缩放；JSON Profile；DCS 实测 | 3–4 周 |
| Phase 2 产品化 | 多边形（贝塞尔/镜像）；羽化/不透明度/黑边；多 Portal；D3D12（MSFS 2024）；桌面伴侣；键位/HOTAS；Profile 自动加载；Recenter | 4–6 周 |
| Phase 3 进阶 | Vulkan（X-Plane 12）；盒体；R1b 原生 passthrough（若可用）；VD 后端；相机/窗口纹理后端；安装器/自动更新/诊断 | 4–8 周 |
| Phase 4 R5a（仅当坚持头显相机像素进 PC 时） | ALVR 类串流客户端分支：头显端 Camera Pack 取帧 + 相机帧传输 + PC 层纹理注入 + 延迟/位姿同步；或自研串流客户端 | 2–3 个月起（自研 6 个月+） |

> 单人总计约 3–5 个月做到「模拟飞行可用」；若 Phase 0 的 H1 不成立，需要按替代路线重排（R2 最快，约 1–2 周能出原型；R4 约 2–3 周）。

---

## 9. 建议向 PICO 官方确认的问题

1. PICO Connect（消费版 20.6.7，Space Pro）的 `PicoStreamingXR` 是否正式支持 OpenXR `ALPHA_BLEND` 环境混合模式与每像素 Alpha 合成？是否支持第三方 OpenXR API 层（隐式层）？
2. PC 端串流运行时是否计划/已暴露 `XR_FB_passthrough`、`XR_FB_triangle_mesh`（或 PICO 自有 passthrough layer 扩展）给 PC 应用？
3. 串流期间是否存在任何官方途径让第三方获取头显 VST 相机帧（或计划中的 Camera Pack for streaming / PICO Connect SDK）？
4. 消费者版 Space Pro 是否能使用 Business Streaming 的 OpenXR 串流与相关能力？（文档写企业版专属）
5. DP-PCVR（Beta）下 Alpha Blend 镂空是否与无线/USB 串流行为一致？

---

## 10. 参考资料

**PICO 官方**
- PICO Space Pro 规格：https://www.picoxr.com/cn/products/pico-space-pro/specs ；产品页：https://www.picoxr.com/cn/products/pico-space-pro
- PICO Connect 官网：https://www.picoxr.com/cn/software/pico-connect ；官方《PICO 互联使用指南》（转载）：https://news.nweon.com/144653
- PICO 设备与平台：https://developer.picoxr.com/document/discover/xr-devices/ ；PICO OS 6 概览：https://developer.picoxr.com/document/discover/pico-os-6-overview/ ；FAQ：https://developer.picoxr.com/document/discover/faqs-for-project-swan-and-pico-os-6/
- 功能对照（各开发模式/Shared/Full Space）：https://developer.picoxr.com/llmstxt/document/unity/en/unity-getting-started_functionalities-supported-by-each-development-mode.md
- Spatial App 与 Full Space 独占：https://developer.picoxr.com/llmstxt/document/unity/en/unity-pico-spatial_about-spatial-apps.md
- Video Seethrough（VST 层应用不可访问、应用层 Alpha 挖洞）：https://developer.picoxr.com/document/unity/seethrough
- Seethrough camera management（Camera Pack / PXRCamTextureManager）：https://developer.picoxr.com/llmstxt/document/unity/en/unity-pico-xr_sense-pack-(mixed-reality)_seethrough-camera-management.md
- Camera image data (user device)（PXR_CameraImage / XR_PICO_camera_image）：https://developer.picoxr.com/llmstxt/document/unity/en/unity-pico-xr_sense-pack-(mixed-reality)_camera-image-data-(user-device).md
- PICO Camera Pack Sample：https://developer.picoxr.com/llmstxt/document/unity/en/unity-pico-xr_samples_pico-camera-pack-sample.md ；代码：https://github.com/Pico-Developer/PICO-Unity-SDK-Samples-CameraPack
- PICO Unity SDK 源码（CameraPack / PXR_CameraImage）：https://github.com/Pico-Developer/PICO-Unity-SDK （`XR/CameraPack/Scripts/…`、`XR/Runtime/Scripts/Features/PXR_CameraImage.cs`）
- 企业版取帧示例（仅企业）：https://github.com/picoxr/GetCameraFrame
- SpatialML 隐私/数据边界：https://developer.picoxr.com/document/pico-unity-spatialml/concepts-privacy-and-data-boundaries ；SpatialML 读 VST（Spatial SDK）：https://developer.picoxr.com/llmstxt/document/spatial/en/spatial-ml_workflows_access-vst-camera-images.md ；Secure/Readback：https://developer.picoxr.com/llmstxt/document/spatial/en/spatial-ml_core-concepts_secure-mode-and-readback-mode.md
- 企业串流/消费版限制（XGRIDS 指南）：https://docs.xgrids.com/zh-cn/07-plugin-sdk/02-unity/latest/11-picosp-pdc-dev-guide.html

**第三方产品 / 实测（OpenXR 层与透视镂空）**
- XP-Passthrough（X-Plane 12；PICO Connect 原生 alpha blending；Pico 4 Ultra/4 Pro）：https://forums.x-plane.org/files/file/99973-xp-passthrough/
- PassthroughForge（OpenXR 层 + VD chroma-key；DCS/MSFS/X-Plane）：https://www.passthroughforge.com/getting-started.html ；changelog：https://www.passthroughforge.com/changelog.html
- Venture Wiki：Mixed Reality（各平台 passthrough 路线、VD color key on Pico）：https://github.com/Villagers654/Venture/wiki/Mixed-Reality
- VirtualRealCockpit 手册（Canvas/Box、VD/Meta Link）：https://virtualrealcockpit.com/manual/07
- VR.org：Steam Link/Steam Frame chroma-key 与 OpenXR alpha blend 背景：https://vr.org/articles/steamvr-2-19-4-beta-steam-link-quest-chroma-key-room-view-2026
- OpenKneeboard 开发者 FAQ（OpenXR API 层 + xrEndFrame 追加层）：https://openkneeboard.com/faq/third-party-developers/

**对标产品 AeriPane / AeriPane Plus（用于 §3.8）**
- AeriPane 官网（Plus 功能、运行要求、UX 截图）：https://aeripane.com/ ；Plus 购买/功能对照：https://aeripane.com/buy
- AeriPane Plus 隐私政策 / 条款：https://privacy.aeripane.com/plus/privacy/ ；https://privacy.aeripane.com/plus/terms/ ；AeriPane 隐私政策：https://privacy.aeripane.com/
- Microsoft Store（AeriPane Windows 配套，含 Plus；描述原文「Local passthrough is provided by the headset, not by capturing a PC camera」）：https://apps.microsoft.com/detail/9P8VFXJGGJS3

**iRacing（用于 §3.9）**
- iRacing Support：What You Need to Play iRacing in VR：https://support.iracing.com/support/solutions/articles/31000173566-what-you-need-to-play-iracing-in-vr
- iRacing Support：Sim Graphics Device Selection：https://support.iracing.com/support/solutions/articles/31000164651-sim-graphics-device-selection
- iRacing Support：Notice Regarding OpenXR Toolkit：https://support.iracing.com/support/solutions/articles/31000177470-notice-regarding-openxr-toolkit
- OpenKneeboard：Game Compatibility（iRacing Native OpenXR ✅ + DepthLayerExtensionEnabled 说明）：https://openkneeboard.com/compatibility/games/ ；Known Issues（iRacing depth layer）：https://openkneeboard.com/troubleshooting/known-issues/
- simracingcockpit.gg：iRacing VR Settings（2026，含 ResolutionScalePct）：https://simracingcockpit.gg/iracing-vr-settings/
- iRacing 图形引擎（当前 DX11，DX12 Spark 引擎开发中）：https://simracingcockpit.gg/iracing-cpu-gpu-technical-deep-dive/ ；https://www.iracing.com/iracing-development-update-august-2026/

**平台并发 / 应用模型（用于 §3.7）**
- PICO 空间容器与空间状态（Full Space 独占、其他窗口移入后台）：https://developer.picoxr.com/llmstxt/document/spatial/en/spatial-sdk_spatial-container_understand-spatial-containers-&-space-state.md
- WindowContainer 生命周期（ON_PAUSE/ON_STOP 与相机预览）：https://developer.picoxr.com/llmstxt/document/spatial/en/spatial-sdk_spatial-container_manage-windowcontainers_manage-the-lifecycle-and-state-of-a-windowcontainer.md
- SpatialML SuperResolution 示例（Planar WindowContainer + RelaxMR 读回 VST）：https://developer.picoxr.com/llmstxt/document/spatial/en/spatial-sdk_spatialml_sample-super-resolution-camera.md
- PICO Spatial Engine 统一渲染 / 多应用模型：https://developer.picoxr.com/blog/multi-app-rendering/
- PicoFaceTracking（OS 5 后台追踪 App + 面板与 VD 共存先例）：https://github.com/codeyumx/PicoFaceTracking
- PICO 官方示例第三方笔记（`current full space don't allow start fullscreen`）：https://github.com/sushidoescode/pico-spatial-mcp/blob/main/docs/PICO_OFFICIAL_SAMPLES.md
- ALVR（开源串流，Pico Neo3/4/4 Ultra；R5a 可参考的基座）：https://github.com/alvr-org/ALVR

**社区逆向 / 论坛（未经官方确认）**
- OpenPICOConnect（PICO Connect 协议逆向；`fb_passthrough.proto`、`AlphaBlend`/`PassthroughLayers` 帧扩展）：https://github.com/mFallW1nd/OpenPICOConnect — `docs/kb/01…05`、`proto/ps_rpc/streaming/passthrough/fb_passthrough.proto`
- PICO Connect 内置 OpenXR 运行时（PicoStreamingXR / ps_xrt / add_runtime.bat）：https://forum.dcs.world/topic/372463-pico-headsets-pico-connect-built-in-experimental-openxr-runtime ；Venture 报告日志：https://dpaste.com/AEH5DVSGT
- pico-space-pro-kit 开发路线笔记（三模式、SpatialML、Full Space 约束）：https://github.com/Boulea7/pico-space-pro-kit/blob/main/docs/SPATIAL_DEV_ROUTES.md
- Companion-Scan PICO 目标笔记（Camera Pack 版本/权限/设备）：https://github.com/companionintelligence/Companion-Scan/blob/main/docs/targets/pico.md
- 媒体规格/串流口径：https://news.nweon.com/144478 、https://www.smzdm.com/p/anv526mp 、https://news.qq.com/rain/a/20261203A0B52400

---

## 附：术语

- **VST / 视频透视（Video See-Through）**：头显相机拍摄现实、经处理与重投影后的画面，位于合成最底层；PICO 上应用无法读取其像素。
- **Alpha 镂空 / Alpha hole**：应用层在指定像素输出 Alpha<1，让底层 VST 透出来；PICO 官方文档称为「在 app layer 对应位置创建 hole」。
- **环境混合模式（Environment Blend Mode）**：OpenXR 的 `OPAQUE / ADDITIVE / ALPHA_BLEND`，应用在 `XrFrameEndInfo` 里提交，运行时据此决定是否与真实世界混合。
- **合成层（Composition Layer）**：OpenXR 应用向运行时提交的投影层 / quad 层等；API 层可在 `xrEndFrame` 里追加或改写。
- **OpenXR 隐式 API 层**：由 OpenXR Loader 自动加载的拦截 DLL（OpenKneeboard、OpenXR Toolkit 即此类）。
- **PicoStreamingXR**：PICO Connect / Business Streaming 内置的 PC 端 OpenXR 运行时（`ps_xrt` 目录，`picostreaming-openxr.json`）。
