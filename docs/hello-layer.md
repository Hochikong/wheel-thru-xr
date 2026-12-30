# 里程碑 0/1：Hello Layer + psp_testapp + iRacing 强制 Alpha（S-iR1/S-iR2）

> 状态（2026-12-27）：**H2 已证实（PicoStreamingXR 逐像素 Alpha）**；里程碑 0（层骨架 + psp_testapp）完成；
> 里程碑 1 已完成并待 iRacing 实测：层现在对白名单应用（默认 `iRacingSim64DX11`）强制
> `environmentBlendMode=ALPHA_BLEND` + 投影层 `layerFlags|=0x6` + 在 D3D11 投影 swapchain 上写 alpha 测试洞；
> 其它应用纯透传。详见 §5.4 / §6。

---

## 1. 仓库结构（新增部分）

```
F:\Worktemp\psp_desk_portal\
├─ CMakeLists.txt / CMakePresets.json
├─ manifest\pspportal_layer.json          # 层清单（名称 XR_APILAYER_PSPDESKPORTAL_layer）
├─ src\
│  ├─ common\psp_log.h / psp_log.cpp        # 共用日志（带时间戳/pid/tid；PSP_LOG_DIR 可重定向）
│  ├─ layer\pspportal_layer.cpp             # OpenXR 隐式/显式 API 层（里程碑 0：纯透传 + 日志）
│  └─ testapp\main.cpp                      # psp_testapp：D3D11 OpenXR + Alpha 测试图案
├─ scripts\
│  ├─ build_portal.bat                      # 编译 layer + testapp（x64 Release）
│  ├─ run_testapp.bat                       # 用显式层环境变量运行 testapp（默认 --blend alpha --mode hole --seconds 20）
│  ├─ layer_register.cmd / layer_unregister.cmd / layer_status.cmd   # HKLM 隐式层注册（自动 UAC）
│  ├─ layer_control.ps1                     # register/unregister/enable/disable/status 实现
│  ├─ build_hello_xr.bat / run_hello_xr.bat # 之前的环境准备
│  └─ install_graphics_tools.cmd/.ps1       # 可选：安装「图形工具」（D3D11 调试层）
├─ build\portal\portal\layer\               # pspportal_layer.dll + pspportal_layer.json
├─ build\portal\portal\testapp\             # psp_testapp.exe
└─ logs\                                    # 开发期日志（layer.log / testapp.log）
```

## 2. 构建

```powershell
scripts\build_portal.bat
# 等价于（VS 自带 CMake）：
#   cmake -S . -B build\portal -G "Visual Studio 17 2022" -A x64
#   cmake --build build\portal --config Release --target pspportal_layer psp_testapp
```

- 依赖之前 `scripts\build_hello_xr.bat` 生成好的 `build\openxr-sdk`（头文件 + `openxr_loader.lib`）。
- 统一 `/MD` 运行库，链接 SDK 的 Release 静态 loader；所有产物都在仓库内（不写 C 盘）。
- 当前构建：0 error / 0 warning（MSVC `/W4`）。

## 3. OpenXR 层 `pspportal_layer.dll`

- **层名**：`XR_APILAYER_PSPDESKPORTAL_layer`；清单 `manifest\pspportal_layer.json`（`implementation_version` 必须是纯数字字符串，如 `"1"` —— 写成 `"0.1.0"` 会被 loader 拒绝）。
- **入口函数**：导出 `PSPPortal_xrNegotiateLoaderApiLayerInterface`；`xrCreateApiLayerInstance` / `xrGetInstanceProcAddr` 走 loader 协商。
- **已挂钩（只记录 + 原样透传）**：
  `xrGetSystem`、`xrGetSystemProperties`、`xrEnumerateEnvironmentBlendModes`、`xrEnumerateSwapchainFormats`、
  `xrCreateSession`、`xrDestroySession`、`xrBeginSession`、`xrEndSession`、`xrCreateSwapchain`、`xrDestroySwapchain`、`xrEndFrame`。
  - `xrEndFrame`：前 3 帧完整记录（blend mode、layer 数、每个 projection view 的 swapchain/rect/arrayIndex/pose），之后仅在 blend/layer 数变化或每 600 帧记一行。
- **日志**：`PSP_LOG_DIR` 环境变量指定目录（`run_testapp.bat` 设为仓库 `logs\`）；未设置时默认 `%LOCALAPPDATA%\PSPDeskPortal\logs\layer.log`。文件名 `layer.log`。
- **加载方式 A（开发/测试程序，显式，无需注册表）**：`scripts\run_testapp.bat` 已设置
  `XR_API_LAYER_PATH=<build\portal\portal\layer>` + `XR_ENABLE_API_LAYERS=XR_APILAYER_PSPDESKPORTAL_layer` + `PSP_LOG_DIR=<repo>\logs`。
- **加载方式 B（iRacing 用，隐式）**：`scripts\layer_register.cmd`（UAC）把清单完整路径写入
  `HKLM\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit`，DWORD `0`=启用 / `1`=禁用；`layer_unregister.cmd` 删除；
  `layer_status.cmd` 只读查看。紧急禁用：设环境变量 `PSP_DISABLE_LAYER=1`（manifest 的 `disable_environment`）。
  > 注册前留意本机已有隐式层：OpenKneeboard、Edge Overlays、SpaceRoachVR Capture、VD oculus-compat（已启用），OpenXR-Toolkit（已禁用）。
- **注意**：当前层只是 Hi 日志观察器，不做任何修改；正式让 iRacing 用之前，先做 S-iR1（强制 blend mode）时再加白名单（只对 `iRacingSim64DX11` / `psp_testapp` 生效），避免影响其它 OpenXR 游戏。

## 4. `psp_testapp.exe`（改层的主战场）

- D3D11 + OpenXR（`XR_KHR_D3D11_enable`），单 swapchain `arraySize=2`（SPS，纹理数组两 slice）或 `--array 1` 每眼一个 swapchain。
- 渲染一个全屏三角的 **Alpha 测试图案**（HLSL 运行时编译，`d3dcompiler.lib`）：
  - `--mode hole`（默认）：蓝色棋盘背景 + 中央矩形洞（默认 0.25,0.25,0.5,0.5）——洞内 alpha=`--alpha-in`（默认 0）、洞外 alpha=`--alpha-out`（默认 1）、`--feather` 控制羽化，白色细边框；
  - `--mode checker`：32×32 棋盘交替 alpha（`--alpha-in`/`--alpha-out`）；
  - `--mode gradient`：alpha 从左到右 0→1 渐变（直接验证「每像素 Alpha」H2）。
- 其它参数：`--blend opaque|alpha|additive`（默认 **alpha**，即 `XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND`）、
  **`--layer-flags alpha|alpha-premul|none`**（默认 `alpha` = `XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT \| XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT`；**必须设置，否则层纹理 alpha 会被忽略，见 §5.3**）、
  `--format auto|rgba8_srgb|bgra8_srgb|rgba8|bgra8`（默认 auto 优先 `R8G8B8A8_UNORM_SRGB`=29）、
  `--scale PCT`、`--seconds N`（默认 20，0=直到 ESC/会话结束）、`--list`（只打印运行时/混合模式/格式信息，不建 session）。
- 日志同时写 stdout、`logs\testapp.log`；环境变量 `PSP_D3D11_DEBUG=1` 尝试启用 D3D11 调试层（需“图形工具”）。

```powershell
scripts\run_testapp.bat                              # hole 模式, blend alpha, 20 秒（自动带显式层）
scripts\run_testapp.bat --list                       # 只打印信息
scripts\run_testapp.bat --mode checker --seconds 20
scripts\run_testapp.bat --mode gradient --seconds 20
scripts\run_testapp.bat --mode hole --hole 0.3,0.3,0.4,0.4 --feather 0.02 --alpha-in 0 --alpha-out 1 --seconds 20
scripts\run_testapp.bat --blend opaque --mode hole --seconds 10   # 对照：opaque 下洞应显示为洋红色
```

## 5. 实测记录（2026-12-27 16:41，本机，PICO Connect 已连 Space Pro）

### 5.1 `--list`

```
Runtime: PICO XR Runtime 1.1.46
System: name='pico' vendorId=122 maxSwapchain=16384x16384 maxLayers=16 tracking=(orient 1, pos 1)
View configuration: 2 (PRIMARY_STEREO)
View[0]/[1]: recommended 4320x4320, max 16384x16384, sampleCount 1
Blend modes: OPAQUE, ADDITIVE, ALPHA_BLEND
```

### 5.2 12 秒 session 运行（`--mode hole --blend alpha --seconds 12`）

- 会话状态：`IDLE → READY → SYNCHRONIZED → VISIBLE → FOCUSED`；`xrBeginSession ok`。
- 交换链：`4320x4320/眼`、`arraySize=2`、format `29 (R8G8B8A8_UNORM_SRGB)`、3 张 image；运行时可选格式 12 种（29, 91, 28, 87, …）。
- 渲染：932 帧；3 秒窗口帧率 85.9 → 64.7 → 70.2 fps（12 秒内平均 ~75 fps；90 Hz 目标下还有余量排查）。
- `first xrEndFrame: blend=ALPHA_BLEND layers=1 shouldRender=1 -> XR_SUCCESS`。
- PICO 服务日志（`ps_service.log`）同期：`codec_type=1, 1856x2688/眼, 307200 bps, fps 90, gop 500` 的 OpenXR 编码参数、`kStreamingContentSteamVRApp` 串流会话，退出后恢复桌面串流——说明确实走了 OpenXR 串流管线。
- `logs\layer.log` 关键行（示例）：

```
[layer] negotiate (XR_APILAYER_PSPDESKPORTAL_layer, ...)
[layer] ---- xrCreateInstance: app='psp_testapp' ... extensions=1 ... ----
[layer]   requested extension: XR_KHR_D3D11_enable
[layer] xrEnumerateEnvironmentBlendModes viewConfig=2 -> [OPAQUE,ADDITIVE,ALPHA_BLEND] (3)
[layer] xrCreateSession flags=0x0 binding=D3D11 device=... -> result=0 session=...
[layer] xrCreateSwapchain #1 size=4320x4320 format=29(R8G8R8A8_UNORM_SRGB) arraySize=2 ... usage=0x1 -> result=0
[layer] xrBeginSession viewConfig=2 -> result=0
[layer] xrEndFrame #1 displayTime=... blend=ALPHA_BLEND layerCount=1 (changed) -> result=0
[layer]   layer[0] type=Projection flags=0x0 views=2
[layer]     view[0] swapchain=... rect=(0,0 4320x4320) arrayIndex=0 pose=(...)
[layer]     view[1] swapchain=... rect=(0,0 4320x4320) arrayIndex=1 pose=(...)
```

- **待用户目视确认（H2）**：运行 `--mode hole --blend alpha` 时头显里中央洞内是否透出真实世界（VST）、洞外是蓝色棋盘；`--mode checker` 是否出现现实/图案相间的棋盘；`--mode gradient` 是否平滑渐变。若三者都成立，则 **PicoStreamingXR 的 ALPHA_BLEND 是逐像素 Alpha**（H2 成立），R1 路线核心假设闭环。

### 5.3 第一次测试「只看到洞、没看到真实世界」的原因（2026-12-27 16:47 修正）

**现象**：第一次 12 秒运行（`--mode hole --blend alpha`，testapp 当时 `layerFlags = 0`）头显里只看到洞（洞内的图案色），没有透出 VST。

**根因**：OpenXR 规范 10.6.2 Composition Layer Blending：
> "If a submitted swapchain's texture format does not include an alpha channel or if the `XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT` is unset, then the layer alpha is initialized to one."

即 **只把 `environmentBlendMode` 设为 `ALPHA_BLEND` 不够**；层上还必须设 `XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT (0x2)` 才会启用纹理 alpha 通道。着色器输出的是非预乘 alpha，所以同时设 `XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT (0x4)`（否则运行时假定 RGB 已预乘，羽化边缘颜色会不对）。

**运行时日志证据**（`%LOCALAPPDATA%\PICO Connect\logs\openxr\PSOpenXR.log`，`frame.cpp MergeAndSubmit`）：

| testapp layerFlags | 运行时看到的层 | 结果 |
|---|---|---|
| `0x0`（第一次） | `flags=0x0, projection_flags=0x0, blend_texture_source_alpha=0, unpremultiplied_alpha=0` | 纹理 alpha 被忽略 → 洞内显示图案色，无透视 |
| `0x6`（修正后，`--layer-flags alpha`） | `flags=0x6, projection_flags=0x6, blend_texture_source_alpha=1, unpremultiplied_alpha=1` | alpha 生效（待用户目视复验） |

其它运行时日志证据（第一次运行）：`HandleStartOpenXRStreaming ... alpha_extension: true, depth_extension: true`；`StartSteamVRStreaming: (4320,4320), alpha_extension=1, config {"codec":"avc", "alpha_extension":true, ...}`；`output_environment=ALPHA_BLEND(3)`；说明运行时和 PICO Connect 串流侧本身已启用 alpha 扩展，缺的只是层标志。

**修正后 8 秒验证**（16:47:14–16:47:22）：testapp 输出 `first xrEndFrame: blend=ALPHA_BLEND layers=1 -> XR_SUCCESS`，帧率 89.1 → 90.0 fps；运行时 `MergeAndSubmit` 显示 `flags=0x6 ... blend_texture_source_alpha=1, unpremultiplied_alpha=1`。

**对层（iRacing）的含义**：iRacing 以 OPAQUE + `layerFlags = 0` 提交（运行时日志 `output_projection_flags=0x0`）。层在 `xrEndFrame` 里需要同时做三件事：
1. `frameEndInfo->environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND`；
2. 每个投影层 `layerFlags |= BLEND_TEXTURE_SOURCE_ALPHA_BIT | UNPREMULTIPLIED_ALPHA_BIT`（0x6）；
3. 在投影 swapchain 的 alpha 通道写入掩码（洞内 0、洞外 1、边缘羽化）。

**复验步骤（需用户戴头显）**：
```powershell
scripts\run_testapp.bat                          # hole 模式（默认 --layer-flags alpha --blend alpha），20 秒
scripts\run_testapp.bat --mode checker --seconds 20
scripts\run_testapp.bat --mode gradient --seconds 20
```
- hole 预期：中央洞内透出真实世界（VST），洞外蓝色棋盘 + 白边；
- checker 预期：橙色/绿色棋盘与真实世界交替；
- gradient 预期：从左到右由透明平滑过渡到实色；
- 三者成立 → **H2 成立（PicoStreamingXR 在 ALPHA_BLEND 下是逐像素 alpha）**，R1 核心假设闭环。

### 5.4 H2 确认（用户目视，2026-12-27 16:48–16:51，三次 20 秒运行）

| 模式 | 用户看到的现象 | 解读 |
|---|---|---|
| `hole` | 先是背景棋盘 + 中间**黑洞**，过一会洞内变成 **VST（真实世界）** | 洞内 alpha=0 从一开始就被执行；最初环境是黑色（VST 未启用），随后头显打开 VST → 透明处透出现实 |
| `checker` | 先黑/绿格子，过一会**非绿格子**彩透（VST） | alpha=0 的格子透黑 → 透 VST；alpha=1 的绿格始终不透明 |
| `gradient` | 左蓝紫→右粉渐变，随后**半透明**看到 VST | alpha 0→1 连续生效（不是二值开关） |

**结论：H2 成立** —— `ALPHA_BLEND` + `XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT|UNPREMULTIPLIED_ALPHA_BIT` 在 PicoStreamingXR 上是**逐像素 alpha**。
「先黑几秒再变 VST」是头显侧启动 VST 的延迟（不是层/程序问题）；对 iRacing 同样如此（启动后的头几秒，穿透区域是黑的，之后才透出现实）。

**Alpha 是怎么传到串流里的**（PICO Connect 服务日志，2026-12-27 16:50:58）：
- `StartSteamVRStreaming: (4320,4320), alpha_extension=1, config {"codec":"avc","alpha_extension":true,"bitrateMbps":600,...,"vstChromaKey":{"enabled":false}}`
- `AddSteamVRVideoSource: src(4320,4320), effective(1800,1800), dst(1856,2688), alpha 1, eye_index 0/1`
- `video_process_windows.cpp InitAlphaChannelViewport: alpha channel viewport: 0,1800,1800,600`；`depth channel viewport: 0,2432,256,256`
- → 每眼编码帧 1856×2688 的布局：**1800×1800 彩色 + 1800×600 的 alpha bar（降采样后的掩码）+ 256×256 depth**。即 PICO 用帧内 alpha bar 传输逐像素 alpha（H.264 本身不带 alpha）。羽化/形状的纵向精度受 alpha bar（600 行）限制，后续需评估边缘质量。

## 6. 里程碑 1：层里强制 Alpha（已实现，待 iRacing 实测）

`pspportal_layer.dll` 现在对白名单应用（`PSP_APPS`，默认 `iRacingSim64DX11`）做三件事（其它应用、其它调用纯透传）：

1. `xrEndFrame`：把 `environmentBlendMode` 强制改为 `ALPHA_BLEND`（记录原值，如 `OPAQUE->ALPHA_BLEND`）；
2. 投影层浅拷贝后 `layerFlags |= 0x6`（`BLEND_TEXTURE_SOURCE_ALPHA_BIT | UNPREMULTIPLIED_ALPHA_BIT`）；
3. 在提交的 D3D11 投影 swapchain image 上**只写 alpha 通道**（`RenderTargetWriteMask = ALPHA`，RGB 不动）：
   新挂钩 `xrEnumerateSwapchainImages`（缓存 D3D11 texture）、`xrAcquireSwapchainImage`（记录当前 image index）、
   在 `xrEndFrame` 里用 SDF 矩形 + 羽化把 alpha 写成「洞内 0、洞外 1」（默认洞 `0.375,0.375,0.25,0.25`，羽化 `0.01`）。
   设备/上下文取自 `xrCreateSession` 的 `XrGraphicsBindingD3D11KHR`（`GetImmediateContext`）；格式支持 28/29/87/91/10/11/2。

**环境变量（开发旋钮，实例创建时读取）**：`PSP_APPS=a,b` 白名单；`PSP_FORCE_BLEND=0` 只关混合模式/标志改写；
`PSP_ALPHA_PASS=0` 只关 alpha 写入；`PSP_HOLE=x,y,w,h`、`PSP_FEATHER=0.01` 洞与羽化；`PSP_DISABLE_LAYER=1` 全关。

**已用 psp_testapp 冒充目标验证**（`PSP_APPS=psp_testapp`，testapp 以 `--blend opaque --layer-flags none` 提交，模拟 iRacing）：
- layer.log：`xrEndFrame #1 ... OPAQUE->ALPHA_BLEND layerCount=1 alphaViews=2 flags|=0x6 -> result=0`；`view[0] ... arrayIndex=0`、`view[1] ... arrayIndex=1`；
- 449 帧 / 5 秒，`fps=89.5`，进程正常退出（修掉了一个 bug：层在 `xrDestroySession` 时必须释放 D3D11 引用，否则 loader 卸载层 DLL 时在 loader lock 下死锁）。
- 隐式层已注册到 **HKCU**（`HKCU\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit`，值= 清单完整路径，DWORD 0；无需管理员）；
  `scripts\layer_register.cmd` / `layer_unregister.cmd` 操作 HKCU；`-Machine` 才用 HKLM（UAC）。iRacing 运行时日志在
  `C:\Users\ckhoi\AppData\Local\PSPDeskPortal\logs\layer.log`（未设 PSP_LOG_DIR 时）。

**iRacing 实测步骤（S-iR1/S-iR2）**：连好 PICO Connect → 启动 iRacing（OpenXR 显示模式）→ 进 Test Drive/练习 →
戴头显观察：iRacing 正常画面，几秒后视野中央出现「透明矩形 → VST」。查看 `layer.log` 确认
`xrCreateSwapchain` 的尺寸/format/arraySize、`xrEnumerateSwapchainImages ... usable=1`、`xrEndFrame ... alphaViews=2`。
若 `alphaViews=0` 或 `usable=0`：把 layer.log 贴出来，按 iRacing 的 swapchain 布局调整。回退：`scripts\layer_unregister.cmd` 或设 `PSP_DISABLE_LAYER=1`。

### 6.1 iRacing 实测进展（2026-12-27 17:04–17:16）

| 时间 | 结果 | 原因 / 修复 |
|---|---|---|
| 17:04 会话 (pid 16436) | 出图但无洞 | 回读显示洞中心 A=255：层把 alpha 写在 `xrEndFrame`，PICO 在 `xrReleaseSwapchainImage` 时已采样/桥接图像 → 改为在 **`xrReleaseSwapchainImage` 之前**写（用上一帧 endFrame 记下的各 view rect/slice） |
| 17:10 会话 (pid 6508) | 出图仍无洞 | `readback release-after holeCenter A=255`：层绘制没生效。原因：层沿用宿主（iRacing）留下的 D3D11 状态（scissor/剔除/wireframe/深度模板/GS 等）把全屏三角形裁掉了 → 层现在绑定完整状态（无剔除、无 scissor 的 RasterizerState；禁用 DepthStencil；GS/HS/DS=null；SO 解绑）。testapp 加 `--dirty-state`（cull-front + 1×1 scissor）回归验证：回读仍 A=0 |
| 17:13 会话 (pid 22240) | **透视成功**，但"左右眼两个矩形" | iRacing 的 SBS 布局 + 层写入 alpha 生效：`readback holeCenter A=0, outside A=255`。双眼不重合原因见下 |
| 17:15 修复 | 待用户复验 | 按 3D 投影计算每眼洞位置（见下） |

**为什么"两个矩形"**：PicoStreamingXR（Space Pro）给左右眼的投影视锥是**镜像不对称**的——实测左眼 `fov=(L -0.9163, R 0.7417)` → `tan=(-1.303, +0.916)`，右眼镜像 `tan=(-0.916, +1.303)`；两眼 pose 姿态相同（平行）。即每眼图像的几何中心相对"正前方"偏了约 ±11°。同一个 UV（中心 u=0.5）的洞，在左眼落在正前偏左 11°、右眼偏右 11°，两眼视觉方向差 ~22° → 必然看成两个。

**修复**：洞不再用"同 UV"，而是按 3D 锚定投影：把 `PSP_HOLE`（默认 0.375,0.375,0.25,0.25）当作**双眼中点正前方 `PSP_HOLE_DIST`（默认 1.0 m）处的一个正对平面**，锚点视锥取两眼 fov 的**平均**（对称化），把四个角点用每只眼自己的 pose + fov 投影到该眼图像的 UV 上。这样正前方的点会投到左眼 u≈0.602、右眼 u≈0.398（各自图像里朝内偏），物理方向一致（1 m 处约 1.9° 交叉视差）→ 双眼融合成一个矩形。testapp 冒充目标验证日志：`stereo hole rects (3D-projected): eye0=(0.4771,0.3750 0.2500x0.2500) eye1=(0.2729,0.3750 0.2500x0.2500)`；回读 `holeCenter(2600,2160) A=0`。
这套"按眼投影"也是后续 3D 锚定 matte（把窗贴在真实方向盘/按钮盒上）的基础。

### 6.2 里程碑 2a：世界锚定 Matte + 热键 + Profile（2026-12-27 17:18 本地验证，待 iRacing 目视复验）

- **Matte 模型**（`Matte`）：世界锚定的圆角矩形/椭圆平面，参数：`pos`（相对锚点，单位米，x 右 / y 上 / −z 前）、`width/height/radius/feather`（米）、`strength`（窗内 alpha：0=全透、1=不透）、`shape`（0 圆角矩形 / 1 椭圆）、`enabled`。
- **锚点**：会话第一帧从双眼中点 pose 捕获（位置+朝向），此后固定在跟踪空间（world-locked，不再跟随头部）；`R` 热键可重新以当前视线为锚点。
- **每眼投影**：像素着色器做真正的 3D 光线-平面求交：由该眼 `fov tangent` 得到每像素视线 → 用 `R(matte^-1·eye)` 旋转到 matte 平面坐标 → 与平面 z=0 求交 → 平面内 (x,y) 米 → `sdRoundBox`/椭圆 SDF + `smoothstep` 羽化 → `alpha = lerp(1, strength, inside)`。因此自动处理 PICO 的不对称 fov，得到正确的双眼视差；旋转 matte 也天然支持。constant buffer：fov、旋转矩阵三行、眼原点（matte 局部）、shape、misc。
- **热键**（全局 Ctrl+Alt 组合，`GetAsyncKeyState`，每帧在 `xrEndFrame` 里轮询；写 `layer.log`）：

| 组合 | 作用 |
|---|---|
| Ctrl+Alt+←/→/↑/↓ | 移动 matte 2 cm（锚点右/上） |
| Ctrl+Alt+PgUp / PgDn | 前移 / 后移 5 cm |
| Ctrl+Alt+= / −（主键盘；小键盘 + / − 也支持） | 等比缩放 ±5% |
| Ctrl+Alt+[ / ] | 圆角半径 −/+ 1 cm |
| Ctrl+Alt+, / . | strength +/− 0.05 |
| Ctrl+Alt+\ | 圆角矩形 ↔ 椭圆 |
| Ctrl+Alt+H | 隐藏 / 显示 matte |
| Ctrl+Alt+R | 以当前双眼中点视线重设锚点，matte 回到正前 1 m |
| Ctrl+Alt+S / L | 保存 / 重载 Profile |

- **Profile**：`%LOCALAPPDATA%\PSPDeskPortal\matte.txt`（可用 `PSP_MATTE_FILE` 覆盖）；键值文本格式（enabled/pos/quat/width/height/radius/feather/strength/shape）；启动时加载（相对新会话的锚点），会话结束/按 S 自动保存。`PSP_HOLE_DIST` 控制默认距离（默认 1.0 m）。
- **本地验证**（testapp 冒充目标，`PSP_APPS=psp_testapp`）：`matte view[0]: centerUV=(0.6008,0.4976) eyeOrigin=(-0.033,-0.001,1.000) half=(0.277,0.234) r=0.040 f=0.015 strength=0.00 shape=0`；`view[1]: centerUV=(0.3966,0.4976) eyeOrigin=(0.033,...)`；回读 `matteCenter A=0, outside A=255`；退出时 profile 写出（width=0.55486 height=0.46802 等）。

### 6.3 里程碑 2b：手柄编辑（Action Set）+ 可见 UI（轮廓/光标）（2026-12-27 17:27 本地验证，待 iRacing 实测）

- 层为**目标应用会话**创建自己的 Action Set `psp_edit`（attach 到 iRacing 的 session）：`aim`(pose)、`select`(bool)、`squeeze`(bool)、`stick`(vector2)、`menu`(bool)，左右手 subactionPath。
- 绑定建议：对 `bytedance/pico4_controller`、`pico4s_controller`、`pico_g3_controller`、`pico_general_controller_bd`、`pico_neo3_controller` 五个 profile 建议（aim/select=trigger/click/squeeze/thumbstick/menu）；**在当前 PicoStreamingXR 1.1.46 上这 5 个 profile 的 `xrSuggestInteractionProfileBindings` 都返回 -22 (XR_ERROR_PATH_UNSUPPORTED)**，只有 `khr/simple_controller`（aim/pose + select/click）成功。因此实际生效靠 simple_controller 回退（select=trigger）。测试会话里 `xrGetCurrentInteractionProfile` 报 `(none)`（当时手柄未连/未激活）——**待真机手柄开着进 iRacing 验证**。若运行时不把 PICO 手柄映射到 simple_controller，需要回头找 PICO 运行时允许的 bytedance 绑定方式。
- 每帧 `xrSyncActions` + `xrLocateSpace(aimSpace, projectionSpace, displayTime)`：把手柄 aim 射线转到**锚点坐标系**，与 matte 平面求交 → matte 局部坐标 (x,y) 米。
- 交互：`select` 按下且射线命中 matte（含 6 cm 容差）→ 开始拖拽，保持抓住的局部点跟随射线（在 matte 平面内平移）；`select` 松开/失去跟踪 → 结束。拖拽中：`thumbstick.y` 缩放（`1+0.008*y`/帧），`thumbstick.x` 沿 matte 法线推/拉（0.004 m/帧），z 限制 ≥15 cm。`menu` 切换隐藏/显示。每次 grab start/end 写日志（含 matte 参数）。
- 可见 UI（shader pass 1，RGB-only alpha 混合，不动 alpha）：matte 边缘内侧 ~6 mm 白色轮廓线；射线命中 matte 时显示青色圆点（radius 6–10 mm）；抓取中轮廓和光标变黄。alpha 掩码仍是 pass 0。
- 本地验证：`xrAttachSessionActionSets -> result=0 ready=1`；readback 仍 `matteCenter A=0 / outside A=255`；无崩溃。

### 6.4 手柄实测反馈与诊断增强（2026-12-27 23:02）

用户实测：**白色轮廓正常**；**只有左手柄能触发青点**（即只有左手 aim pose 有效 / 命中）；**扳机无反应、无法拖拽**。手柄为 PICO 4 Ultra 同款（`pico4_controller` profile）。日志：`current interaction profile hand[0/1] = (none)`（第 30 帧时），说明运行时并不把 PICO 手柄视为 simple_controller 的当前 profile。

已加诊断（无需改配置，重新进游戏即可）：
- `current interaction profile hand[n] = ...` 只在变化时打印（不再只看第 30 帧）；
- 每只手：`aim isActive/valid` 变化、`select/squeeze/menu` 的 `changedSinceLastSync / current / isActive` 变化都打日志；
- 每 300 帧一行 `edit diag`：hand0/hand1 的 valid/hit/sel/stick、cursor 状态、grabHand、matte 参数。

下一步根据日志决定：若 profile 是 `(none)` 但仍有效（左手能命中），说明运行时把 PICO 手柄的 aim 直接给了输入，需要另寻 button 映射（可能触发不是 select）；若 bytedance profile 最终被运行时分配，则问题在绑定建议方式（-22）。

### 6.5 手柄绑定打通：追加 `XR_BD_controller_interaction` 扩展（2026-12-27 23:10）

- 实测（pid 32300）：两手柄均有效，`current interaction profile = /interaction_profiles/khr/simple_controller`，**select 落在 A（右）/X（左）**；扳机、握持、摇杆、Menu 都无法触发（simple_controller 只有 select/aim）。
- 根因：PicoStreamingXR 上 `xrSuggestInteractionProfileBindings` 对 `/interaction_profiles/bytedance/*` 返回 -22 (`XR_ERROR_PATH_UNSUPPORTED`)，**因为应用（iRacing）的 instance 没启用 `XR_BD_controller_interaction` 扩展**（该 profile 由这个扩展定义）。
- 修复：层在 `xrCreateApiLayerInstance` 里给目标应用的 `XrInstanceCreateInfo` 追加 `XR_BD_controller_interaction`（复制 enabledExtensionNames 数组，不改原内存）。之后 suggest 结果：`pico4_controller` / `pico4s_controller` / `pico_general_controller_bd` / `pico_neo3_controller` 均 `suggest=0`（仅 `pico_g3_controller` 仍 -22，无害）。`xrAttachSessionActionSets -> 0`。
- 绑定（bytedance profiles）：aim=`/input/aim/pose`；select=`/input/trigger/click`；squeeze=`/input/squeeze/click`；stick=`/input/thumbstick`；menu=`/input/menu/click`。simple_controller 仍保留作回退（select=select/click）。
- 待真机复验：trigger 抓取、摇杆缩放/推拉、Menu 隐藏；日志 `current interaction profile` 应变为 `/interaction_profiles/bytedance/pico4_controller`。

### 6.6 里程碑 3a：多 matte（最多 8 个）+ 选择/添加/删除（2026-12-27 23:2x 本地验证，待 iRacing 实测）

- 数据：`Matte g_mattes[8]; int g_matteCount; int g_activeMatte;`。每个 matte 独立：enabled、pos/quat（相对锚点，米）、width/height/radius/feather（米）、strength、shape（圆角矩形/椭圆）。
- Shader：constant buffer 改为 `fov/cursor/info` + 每 matte 数组 `row0..2[8]/eyeOrigin[8]/shape[8]/misc[8]`（832 B，和 HLSL cbuffer 布局严格对应）。pass 0 对每个启用的 matte 求交并 `alpha = min(alpha, lerp(1, strength, inside))`（洞的并集）；pass 1 画所有启用 matte 的轮廓，只有 hovered/grabbed matte 变黄并画光标。
- 手柄：射线对所有启用的 matte 求交，取 t 最小且命中（含 6 cm 容差）的那个；按下 select 抓取的是**射线命中的那个 matte**，它同时成为 active matte；摇杆缩放/推拉、Menu 隐藏都作用于它。`edit diag` 扩为含 grabMatte/hoverMatte/active/count。
- 键盘热键（对 active matte）：`Ctrl+Alt+N` 新增（默认尺寸，1 m 正前，成为 active）；`Ctrl+Alt+Delete` 删除 active（至少保留 1 个）；`Ctrl+Alt+;` 切换 active 到下一个。其余热键同前，全部作用于 active matte。
- Profile 升级到 v2：`version=2 / count=N / active=K / matte{i}.enabled|pos|quat|width|height|radius|feather|strength|shape`。旧 v1 文件（无前缀键）仍可读（映射到 matte 0），保存时自动写 v2。
- 本地验证：v1 文件加载 → 1 个 matte，回读 `matteCenter A=0 / outside A=255`；v2 文件（2 个 matte，active=1，matte1 为椭圆 pos x=0.8）→ `mattes=2 active=1 centerUV=(0.9633,0.5031)`，回读 active 中心 `A=0`、outside `A=255`；无崩溃。

### 6.7 里程碑 4：拖拽防丢追 + 当前窗颜色 + 重置 + VR 工具栏 + 多档 Profile + 拖画矩形（2026-12-27 23:2x 本地验证，待 iRacing 实测）

1. **拖拽丢追防护**：拖拽每帧位移 > 0.25 m 视为跟踪跳变 → 丢弃该帧（记 `drag jump rejected`），连续 > 20 帧不稳定则中止抓取（`grab aborted`）；matte 位置强制限制在 x∈[-4,4], y∈[-3,3], z∈[-5,-0.15] 米。修复前手柄丢追会让 matte 飞到视野外。
2. **当前窗颜色**（shader pass 1，`g_info.z` = active 索引）：白色=普通、**绿色=当前窗(active)**（热键 / 工具栏按钮 / 手柄菜单的作用对象）、青色=射线悬停、琥珀=抓取中。
3. **一键重置**：`Ctrl+Alt+Backspace` 重载当前档 Profile（放弃未保存编辑；无存档则回到单默认窗）；工具栏 `重置已保存` 同。
4. **VR 工具栏（编辑模式）**：`Ctrl+Alt+T` 显示/隐藏（测试可用 env `PSP_TOOLBAR=1` 启动即显示）。世界锚定的面板：锚点系 pos=(0, 0.45, −1.15)，尺寸 1.0×0.384 m，位于视野上方居中。纹理 1000×384（1px=1mm）用 GDI 渲染（Microsoft YaHei，`B8G8R8A8_TYPELESS` 纹理 + `_SRGB` SRV，`UpdateSubresource` 上传），状态变化（悬停/数值/档位/active…）时经 hash 比较重绘。shader 在 UI pass 里按每眼射线-平面求交采样工具栏纹理（`g_tbRow0..2 / g_tbEyeOrigin / g_tbInfo`）。手柄射线命中工具栏时只交互按钮（不抓后面的 matte）。
   - 21 个按钮（5×4 网格 + 标题栏「关闭」）：新增矩形 / 新增椭圆 / 拖画矩形 / 删除当前 / 隐藏·显示 / 上一个 / 下一个 / 缩小 / 放大 / 切换形状 / 强度− · ＋ / 羽化− · ＋ / 圆角＋ / 重置已保存 / 回到前方 / 保存 / 档位◀ · ▶ / 关闭。悬停按钮绿色高亮；标题栏显示 `窗口 i/N 强度 羽化 宽×高 档位`。
5. **多档 Profile**：9 档 `%LOCALAPPDATA%\PSPDeskPortal\profiles\slotN.txt`，当前档号存 `current.txt`；旧 `matte.txt` 首次读取时自动当作 1 档。`档位◀/▶`：先保存当前档 → 切到相邻档 → 读取（空档给默认单窗）。
6. **拖画矩形**：点工具栏 `拖画矩形` 进入布防（按钮变琥珀色，标题栏提示）；在锚点系正前 1 m 平面上按住扳机定第一角、拖动、松开定对角 → 生成新矩形 matte（宽高=|Δx|,|Δy|，最小 0.05 m，否则取消并删除临时窗）；一次性，画完自动解除。

本地验证：testapp 冒充目标 + `PSP_TOOLBAR=1` → `toolbar texture rendered (hover=-1 active=1/2 slot=1 draw=0)`，alpha 回读 `matteCenter A=0 / outside A=255`，退出正常；无崩溃（首次 `CreateShaderResourceView 0x80070057` 是 UNORM 纹理建 SRGB SRV 被拒，改 TYPELESS + SRGB SRV 后正常）。

### 6.8 工具栏小修（2026-12-27 23:40）

- 尺寸：`kTbHalfW` 0.50 → **0.36 m**（面板 0.72×0.276 m，1.15 m 处约 35°×13.5°），`kTbHalfH = kTbHalfW*kTbH/kTbW`，`kTbPxToM = 2*kTbHalfW/kTbW` 统一像素→米换算（按钮命中测试同步）；位置 y 0.45→0.42；字体 27/25 px。
- 文案：「档位」全部改为 **Profile**（按钮 `Profile ◀` / `Profile ▶`，标题栏 `Profile N`）。
- 工具栏青点：`MaskParams.tbCursor`（工具栏局部坐标 + 状态）；每帧射线命中面板（优先按着扳机的或任一手）时在面板上画青色指针圆点（约 16 mm 直径），shader 在工具栏采样块里混入。

### 6.9 里程碑 5：多边形 / 撤销重做 / 描图 / 旋转 / 跟随头显 / 启动器（2026-12-27 23:5x 本地验证，待 iRacing 实测）

**跟随头显（HUD）**：`Matte.followHead`；`matte_anchor_pose()` 对 followHead 的 matte 用当前头显（双眼中点）姿态（`update_head_frame_locked` 每帧刷新到锚点系 `g_headPosA/g_headQuatA`）代替锚点系；shader 投影、手柄射线命中/拖拽/推拉（含边界与跳变限制，相对头显 z∈[-4,-0.15]）、profile 都兼容。热键 `Ctrl+Alt+F` 或工具栏 `跟随头显`；profile 键 `matteN.followHead`。

**多边形自定义形状**：`Matte.shape = 2`，`polyCount ≤ kMaxPolyPts(24)`，顶点为相对半宽高的归一化坐标 `poly[i][0..1]`（随 width/height 缩放、随 quat 旋转）。constant buffer 末尾加 `float poly[kMaxMattes*12][4]`（每 float4 存 2 个点）；HLSL `sdPoly()`（iq 的带符号距离，环内为负）在 `shape≥2` 分支：`sd = sdPoly(p/hx)*min(halfW,halfH)`；`misc.w` = 顶点数。工具栏 `画多边形` 布防后：在正前 1 m 平面用扳机逐点加点（每点写日志 `poly point n`；已放置点时实时更新包围盒预览，<3 点时显示为矩形预览）；点回起点（<6 cm）或按左手 Menu 或再点 `画多边形`/`T` 关闭结束；<3 点取消。profile 键 `matteN.polyCount` / `matteN.poly=x,y,x,y,...`。

**撤销/重做**：`EditSnapshot{Matte[8], count, active, slot}` 栈（undo/redo 各上限 32）；`push_undo_locked()` 在：工具栏所有编辑按钮（除 关闭/保存/撤销/重做/布防）、热键每个编辑键、手柄抓取开始、拖画/多边形首个点。工具栏标题栏右侧新增 `撤销` `重做` `关闭` 按钮（700/800/900 px）。

**描图模式**：工具栏 `描图` 切换：开启时追加一个 `trace=true` 的整屏背景 matte（pos (0,0,−2 m)、12×8 m、strength 0.50、feather 0、radius 0；在 min-alpha 并集下其他洞保持全透，周围整屏半透明可见真实座舱），再点一次删除；可当作普通 matte 用 强度± / 隐藏显示 调整；profile 键 `matteN.trace`。

**旋转**：`左转/右转`（绕自身 y 轴 ±5°）、`上仰/下俯`（绕自身 x 轴）、`滚转↺/↻`（绕法线 z 轴 ±5°），`rotate_matte_local()` post-multiply 局部轴四元数。

**工具栏布局**（1000×530 px，0.72×0.382 m，6 行 × 5 列 + 标题栏按钮）：
- 行0: 新增矩形 | 新增椭圆 | 拖画矩形 | 画多边形 | 删除当前
- 行1: 隐藏/显示 | 上一个 | 下一个 | 缩小 | 放大
- 行2: 切换形状 | 强度− | 强度＋ | 羽化− | 羽化＋
- 行3: 圆角＋ | 左转 | 右转 | 上仰 | 下俯
- 行4: 滚转↺ | 滚转↻ | 描图 | 跟随头显 | 回到前方
- 行5: 重置已保存 | 保存 | Profile ◀ | Profile ▶
- 标题栏: 状态文字（拖画/多边形模式时显示提示）+ 撤销 / 重做 / 关闭
- 标题栏不再显示「PSP 透视编辑」前缀（宽度让给按钮），状态文字：`窗口 i/N 强度 羽化 宽×高 Profile K [跟随头显|描图]`。

**启动器/预检**：`scripts/psp_launcher.ps1`（UTF-8 BOM 保存，WinForms GUI）+ `scripts/psp_launcher.cmd`；支持 `-Check`（控制台报告，不改动）、`-Fix`（重写 HKCU 层注册为当前清单；iRacing `rendererDX11OpenXR.ini` 备份后置 `OpenXREnabled=1`；运行时切换走 PICO 自带 `add_streaming_runtime.bat` 提权）、`-Launch`。检查项：层 DLL/清单存在、HKCU Implicit 中本层已启用（且路径一致）、ActiveRuntime=picostreaming-openxr.json、PICO 运行时文件存在、`rendererDX11OpenXR.ini` 的 OpenXREnabled/DepthLayerExtensionEnabled、iRacing 安装（注册表 Uninstall 找 InstallLocation，启动程序优先 `ui\iRacingUI.exe`）、PICO 串流服务进程、层日志最后一行。本机 `-Check` 全绿（7 项 OK）。

**关于按车自动切 Profile**：可以做到——iRacing 官方遥测共享内存（irsdk：`Local\IRSDKMemMapFileName`，SessionInfo 里有 `DriverInfo.DriverCarPath` / `CarScreenName`、`WeekendInfo.TrackName`），由启动器拉起的外部小助手进程只读读取（不注入 iRacing 进程，和 SimHub/CrewChief 同路），写一个 `current_car.txt`，层在会话第一帧按车名映射到 Profile 槽。待做（milestone 6）。

### 6.10 工具栏再缩小 + 可拖动；多边形绘制可视化（2026-12-28 03:45）

- **工具栏尺寸**：`kTbHalfW` 0.36 → **0.26 m**（面板 0.52×0.276 m，1.15 m 处约 25°×13.7°）；字体 30/24 px 保持可读；默认位置改到视野**下方**（锚点系 (0, −0.42, −1.15)），不再占头顶空间。
- **标题栏拖动**：手柄射线指着标题栏空白处（非按钮）按扳机可拖动整个工具栏（保持抓点跟手，x∈[−1.6,1.6], y∈[−1.0,1.0] 米）；位置写入 profile `toolbar.pos=x,y,z`，读档恢复；拖动中不触发按钮点击。日志 `toolbar: drag start/end`。
- **多边形绘制可视化**（shader pass 1）：新增 `MaskParams` 字段 `drawRow0..2 / drawEyeOrigin / drawInfo{visible, pointCount, cursorValid} / drawPts[24]{x,y} / drawCursor{x,y}`（锚点系平面坐标，平面 z=−holeDist）。HLSL 在 UI pass 里逐像素做该平面求交后绘制：**青点光标**（半径 9–14 mm，跟着射线在绘制平面上走）、**已放置的点**（首点绿色、其余琥珀色，半径 8–13 mm）、**相邻点之间的连线 + 末点→光标的橡皮筋线**（半宽 2.5–4.5 mm 白线）；当 ≥3 点且光标离首点 < 6 cm 时首点变青色（提示可点回结束）。
- 实现：`g_polyCursor/g_polyCursorValid` 在 `update_controller_edit_locked` 的多边形块里每帧由手柄射线与绘制平面求交更新；`finish_poly_locked`/非多边形模式清空。

### 6.11 多边形手锁定 + 里程碑 6：按车自动切 Profile（2026-12-28 04:20）

- **多边形绘制手锁定**：落第一点后锁定 `g_polyHand`——光标、连线、后续加点只来自该手（修复松扳机后橡皮筋线跳到另一只手在平面右下角的命中点、看起来像一条 120° 斜线）；首点之前光标优先跟按着扳机的手，其次 `g_lastSelHand`，最后任意命中手。用户实测通过。
- **车辆识别助手** `scripts/psp_car_watch.ps1`（ASCII，Add-Type C#，只读打开 iRacing 共享内存 `IRSDKMemMapFileName`）：读 header（status/sessionInfoLen/sessionInfoOffset/varBuf[0].bufOffset）→ 取 SessionInfo YAML → 解析 `WeekendInfo.TrackName`、`DriverInfo.DriverCarIdx` → `Drivers` 里对应 `- CarIdx: N` 块的 `CarPath` / `CarScreenName` → 写 `%LOCALAPPDATA%\PSPDeskPortal\current_car.txt`（`car= / carName= / track= / updated=`，临时文件+Move 原子替换；内容变化才写）。`-Once` 单次读。非 `-Once` 时每 0.7 s 轮询，iRacingSim64DX11 退出 15 s 后自动结束。不注入游戏进程。
- **层侧映射**：`profiles\car_map.txt`（`CarPath 或 CarScreenName=槽号`）。`find_car_profile_slot()` 读 `current_car.txt` + `car_map.txt`（大小写不敏感）；`xrCreateInstance`（`load_profile_index` 之后）与**会话第一帧**（`g_carAutoChecked` 一次性）调用 `autoload_car_profile_locked()`：映射槽 ≠ 当前槽时切换 `g_profileSlot` 并 `load_matte_profile()`（空槽保持默认单窗），日志 `car profile: slot X -> Y (car_map.txt)`。`DestroySession` 保存回该槽。
- **工具栏**：行5 新增 `绑定本车`（`TB_BIND_CAR`，x 800..992）：读 `current_car.txt`，把当前 `g_profileSlot` 写入 `car_map.txt`（key 优先 CarPath，其次 CarScreenName，已有条目覆盖）。不可撤销。
- **启动器**：`psp_launcher.ps1` 新增「车辆识别」检查项（显示 `car (carName) track` 及 `-> Profile N` 映射）；`-Launch` / GUI `启动 iRacing` 前自动以隐藏窗口启动 `psp_car_watch.ps1`（CimInstance 检查不重复启动）。
- 本地验证：伪造 `current_car.txt( car=testcar )` + `car_map.txt( testcar=3 )`，testapp 启动日志 `car profile: slot 1 -> 3 (car_map.txt, at instance create)`；启动器 `-Check` 显示车辆识别行（无文件时 WARN）。

### 6.12 车辆识别修复（2026-12-29 00:32）

用户反馈「完全没能触发自动切换」。查 `%LOCALAPPDATA%\PSPDeskPortal`：`current_car.txt`、`car_map.txt` 都不存在，layer.log 00:09:25 记录 `toolbar: bind car failed (no current_car.txt - is psp_car_watch.ps1 running?)` → 根因是**监视器没在跑**：
- 旧版 `psp_car_watch.ps1` 在 iRacingSim64DX11 进程不存在超过 ~10.5 s 就自行退出；启动器在打开 iRacing UI 时就拉起监视器，而模拟器进程往往要等用户加入会话才出现（常 >10 s）→ 监视器早已退出，什么都没写。
- 修复：
  1. 监视器改为**常驻循环**（每秒轮询，不再自动退出；`-Once` 保留单次诊断模式）；
  2. 诊断日志 `car_watch.log`（启动、检测到/退出模拟器、读取失败原因、识别的车）；`ReadSessionInfo` 依次尝试 `Local\IRSDKMemMapFileName` / 无前缀 / `Global\`，只读权限失败再试默认权限，`sessionInfoOffset` 同时尝试 `bufOffset+offset` 与 `offset` 两种语义并用 YAML 内容（含 `WeekendInfo:`）校验；status 要求 connected 位；
  3. 启动器：GUI 打开即 `Start-CarWatcher`（`Add_Shown`），`-Launch`/启动 iRacing 前同样；`车辆识别` 行无 `current_car.txt` 时附带 `car_watch.log` 最后一行。
- 已验证：`-Once` 在未开模拟器时能打开映射并报 `header not ready (status=0)`（说明名字/权限 OK）；待用户进游戏实测写入 `current_car.txt`。

### 6.13 绑定本车「无反应」的根因：PowerShell 逗号优先级（2026-12-29 00:40）

- 现象：车辆识别 OK（`current_car.txt` 写出），但点 `绑定本车` 像没反应。
- 现场：`current_car.txt` 内容是一整行空格分隔 `car=amvantageevogt3 carName=Aston Martin Vantage GT3 EVO track=... updated=...`（没有换行）；层 `read_current_car` 把整行当 `car` 值 → 匹配不到；`car_map.txt` 被写成 13 行同样的垃圾 key（每次点击追加一行）。
- 根因：`psp_car_watch.ps1` 的 `Write-CarFile` 里 `@( 'car=' + $info.Car, 'carName=' + $info.CarName, ... )`——**PowerShell 中逗号运算符优先级高于 `+`**，被解析成 `'car=' + ($info.Car, 'carName=') + ...` 数组字符串拼接（空格连接 $OFS）→ 写出一行。改为 `"car=$($info.Car)"` 等子表达式形式 + `[string[]]$lines`。
- 已清理损坏的 `current_car.txt` / `car_map.txt`（监视器/绑定会重新生成）。
- 工具栏反馈：`TB_BIND_CAR` 成功/失败时标题栏显示 3.5 s 的 toast（`g_tbToast` / `g_tbToastUntil`，参与 `toolbar_state_hash`，过期自动重绘），成功例：`已绑定: amvantageevogt3 → Profile 1（下次进入这辆车自动切换）`；失败给原因（无 current_car.txt / 写 car_map 失败）。
- 层日志：映射槽等于当前槽时也打 `car profile: slot N is already current (car_map.txt)`。
- 验证：伪造正确格式的 `current_car.txt` + `car_map.txt(testcar=2)` → testapp 日志 `car profile: slot 1 -> 2 (car_map.txt, at instance create)` ✓。

### 6.14 旧监视器进程残留（2026-12-29 00:42）

- 现象：改完脚本后启动器重新检查、工具栏绑定仍「没识别到车辆」。
- 根因：00:31 启动的监视器进程（pid 35644）**一直常驻**，内存里仍是修复前的脚本（旧 Write-CarFile 单行 bug，且 `$lastKey` 缓存导致文件被删后也不会重写）；我删除损坏文件后它继续跑旧代码 → `current_car.txt` 一直缺失。
- 修复/操作：
  - 杀掉旧监视器，重启新的监视器进程（新脚本已加载；`car_watch.log` 00:37:48 `watcher started`）。
  - `psp_car_watch.ps1`：模拟器每次启动时清空 `$lastKey`；`$key == $lastKey` 但 `current_car.txt` 不存在时也会重写。
  - `psp_launcher.ps1`：`Start-CarWatcher` 改为**先杀旧监视器再启动**（保证脚本更新后生效）；`Refresh-List` 时窗口标题显示「检查于 HH:mm:ss」，让“重新检查”有可见反应。
- 待用户再次进入 iRacing 验证：新监视器重新写出正确的 4 行 `current_car.txt` → 工具栏「绑定本车」应出现 toast 提示并写入 `car_map.txt`（如 `amvantageevogt3=1`）。

### 6.15 按车切换修复：不再在 instance 创建时用「上一个会话」的 current_car.txt（2026-12-29 00:55）

- 现象：Aston 绑定 slot1 成功后，换 BMW 进——显示的还是 Aston 的 Profile，且「快捷键/手柄都不认」。
- 日志（pid 46664，BMW）：00:40:06 / 00:40:10 `car profile: slot 2 -> 1 (car_map.txt, at instance create)` + `matte profile loaded: slot1.txt`——但 car_watch.log 显示 BMW 直到 00:40:31 才写入 `current_car.txt`。即 instance 创建时文件里仍是**上一场的 Aston**（watcher 要等新会话 SessionInfo 就绪，20–60 s 才更新）；层在创建时一次性读取 + 首帧一次性检查（当时还是旧车）→ 之后不再检查 → 整个 BMW 会话锁死在 slot1。用户切换到的 slot2 被覆盖。
- 修复：
  - instance 创建时**不再**读 car_map；记录 `g_instanceEpoch = time(nullptr)`，`g_carDecided=false`。
  - 每 30 帧（直到 decided）`poll_car_profile_locked()`：读 `current_car.txt`，只有 `updated >= g_instanceEpoch`（watcher 在本 instance 创建之后写过 = 本场新车）才采信：有映射且槽不同 → 切槽 + `load_matte_profile()`；无映射 → 保留用户当前槽；未更新（旧车/无 watcher）→ 继续等，不覆盖。
  - watcher 每次检测到 iRacingSim64DX11 启动就清空 `$lastKey`，确保每场都会刷新 `updated`。
  - 验证（testapp）：`updated=100`（旧）→ 不切换、无日志；`updated=now` → `car profile: fresh car info 'testcar' ...` → `slot 1 -> 2 (car_map.txt)` ✓。
- 同场日志里控制器问题：pid 46664 的 `current interaction profile` 在 `pico4s_controller` 与 `(none)` 间反复跳（00:40:13–00:40:52 aim valid=0 约 40 s，仅在 00:40:52–57 有效 5 s，之后一直 none）——那场 PICO 基本没在投递手柄跟踪/按键（疑似手柄休眠/未连接），不是层的过滤问题；该场也没有任何热键事件日志。`edit diag` 行新增 `ctrl=/alt=`（GetAsyncKeyState 实时状态），便于下次判断键盘热键是否到达层。

### 6.16 用户确认按车自动切换通过（2026-12-29）

- 用户实测通过：换车进入后车辆信息刷新 → 层采信新鲜 `current_car.txt` → 按 `car_map.txt` 自动切槽；未映射的车保留用户当前槽；`绑定本车` 正常写入（toast 提示）。里程碑 6 完成。

### 6.17 里程碑 7：Virtual Desktop / VDXR（chroma-key 后端）+ Quest Touch（2026-12-31 00:35）

- 结论依据（VDXR 开源版 `mbucchia/VirtualDesktop-OpenXR` main @ 2026-12-29）：`system.cpp:255` `xrEnumerateEnvironmentBlendModes` 只返回 `OPAQUE`；`frame.cpp:362` 非 OPAQUE 返回 `XR_ERROR_ENVIRONMENT_BLEND_MODE_UNSUPPORTED`；layer 0 的 alpha 不参与环境混合（交给 VD 的纹理 `B8G8R8A8_UNORM`）；`instance.cpp:356` `runtimeName = "VirtualDesktopXR"`。VD 的透视 = 头显端 **VR Passthrough chroma-key**（配置 key 色 / Similarity / Smoothness / Opacity，帧率 ≤ 90）。所以 alpha 后端在 VDXR 上会让每帧失败，需要 chroma 后端。
- 层改动：
  1. `enum class Backend { Alpha, Chroma }`；`resolve_runtime_backend()`：`xrCreateInstance` 成功后经 next `xrGetInstanceProperties` 读 `runtimeName`（日志 `runtime: name='...' version='...' vdxr=… -> backend=… (cfg=…, key=(…))`）；`PSP_BACKEND=auto|alpha|chroma`（默认 auto：VDXR→chroma，其余→alpha），`PSP_KEY=R,G,B`（sRGB 0–255，默认 `0,0,180`）。
  2. chroma 着色 pass（pass id 2）：`return float4(g_key.rgb, 1.0 - alpha)`；cbuffer 末尾 `float4 g_key`，`MaskParams.key[4]` 在 `build_mask_params_locked` 按交换链格式编码（sRGB 目标用 `srgb_to_linear`，UNORM 直接用原值；缺格式时按 sRGB）。新 blend state `g_blendChroma`（SRC_ALPHA / INV_SRC_ALPHA，只写 RGB，保留 alpha）；`draw_matte_locked` 按后端选 pass 0+alphaOnly 或 pass 2+blendChroma，UI pass 不变。
  3. `xrEndFrame`：仅 alpha 后端强制 `ALPHA_BLEND` 和 layer flags 0x6；chroma 后端保留应用 OPAQUE、不动 flags，日志尾部 `chroma key=(0,0,180)`。chroma 下若该交换链已有 `lastRects`（release 已画过）则跳过 endFrame 的重复绘制（色键混合在 strength>0 时不是幂等的；alpha 覆写幂等，不受影响）。`mask@release backend=…` 日志。
  4. 格式：`is_alpha_capable_color_format` 增加 `B8G8R8X8_UNORM/SRGB (88/93)`；回读改为 RGBA（`read_pixel_locked`，按格式做 BGRA→RGBA）。
  5. 扩展门控：`next_supports_instance_extension()` 通过 next `xrEnumerateInstanceExtensionProperties`（公开 4 参数签名，layerName 传 nullptr）枚举；只有运行时声明了 `XR_BD_controller_interaction` 才追加（PICO：追加；VDXR：不追加，避免 `EXTENSION_NOT_PRESENT`）。
  6. Quest Touch 绑定：对 `/interaction_profiles/oculus/touch_controller`（VDXR 对 Touch 手柄固定用这个）+ `meta/touch_plus_controller`、`meta/touch_controller_quest_2`、`meta/touch_pro_controller` 建议：aim pose、trigger/value（布尔动作绑 float，VDXR 按 >0.5 判真）、squeeze/click、thumbstick、左 menu/click；日志「some interaction profiles rejected by runtime」措辞改中性。注意 VDXR `xrAttachSessionActionSets` 只允许一次附加（`XR_ERROR_ACTIONSETS_ALREADY_ATTACHED`）——层在 `xrCreateSession` 内就 attach；iRacing 不自建 action set，所以不冲突。VD 需 Advanced Options → Forward tracking data to PC。
  7. 描图背景在 chroma 后端用 strength 0（全 key 色；色键无半透明）。
  8. 启动器：ActiveRuntime 接受 picostreaming（alpha 后端）或 virtualdesktop（VDXR，提示 VD 设置）；PICO 运行时文件缺失改为 WARN。
- 本地验证（本机同时装有 PICO Streaming Service 与 Virtual Desktop Streamer）：
  - PICO auto：`runtime: name='PICO XR Runtime' version='1.1.46' vdxr=0 -> backend=alpha`；`appended XR_BD_controller_interaction (1 -> 2)`；`xrEndFrame OPAQUE->ALPHA_BLEND … flags|=0x6`；回读 `matteCenter RGBA=(237,89,225,0)`（A=0）✓
  - PICO 上强制 `PSP_BACKEND=chroma`：`backend=chroma`；`xrEndFrame #1 OPAQUE->OPAQUE … chroma key=(0,0,180)`；回读 `matteCenter RGBA=(0,0,180,0)`（精确 key 色），`outside RGBA=(48,89,149,255)` 不变 ✓
  - `XR_RUNTIME_JSON=…\Virtual Desktop Streamer\OpenXR\virtualdesktop-openxr.json` 跑 testapp：`Runtime: VirtualDesktopXR 1.1.0`；`runtime: name='VirtualDesktopXR' version='1.1.0' vdxr=1 -> backend=chroma (cfg=auto)`；`runtime does not advertise XR_BD_controller_interaction; extension not appended`；`xrCreateInstance -> result=0`；随后 `xrGetSystem` → -35 `FORM_FACTOR_UNAVAILABLE`（VD 未连接头显，符合预期）✓
  - 待真机：Quest 3 / 3S 走 VD（VR Passthrough 开 Environment、key 0,0,180、帧率 ≤ 90、Forward tracking data to PC）进 iRacing 端到端验证。

## 7. 之后（里程碑 2+）

1. iRacing Test Drive 实测当前层（固定中央洞）→ 确认 H1' 与 iRacing 的 swapchain 布局（`layer.log`）。
2. 形状/放置系统：把 UV 固定洞换成 3D 空间锚定的透视窗（手柄拖拽/缩放/旋转），SDF 形状（圆角矩形、圆、多边形/曲线），羽化、强度、描边。
3. 游戏内 UI / 输入：自建 Action Set（手柄射线 + 扳机/摇杆）、图层内绘制工具栏、描图模式、布局 Profile（按车型）。
4. 眼睛/性能：alpha bar 分辨率对边缘的影响、dfr/眼追共存、Profile 切换。
