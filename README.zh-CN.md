# Wheel Thru XR

[English](README.md) | **简体中文**

一个 **PC 端 OpenXR 隐式层（API layer）**：在 VR 游戏画面里切出世界锚定的 *透视窗* ——
主要面向并测试于 **iRacing**（D3D11、原生 OpenXR），带 VR 内手柄工具栏、多档 Profile、
按赛车自动切换和启动器。

支持两种串流运行时（按 OpenXR 运行时名自动选择后端）：

- **PICO Connect / PicoStreamingXR**（PICO Space Pro）：真正的逐像素 alpha —— 层强制
  `ALPHA_BLEND` 并向 D3D11 交换链写入 `alpha = 0`，运行时把该区域的 VST 透视显示出来。
- **Virtual Desktop / VDXR**（Quest 2/3/3S/Pro，Pico 走 VD 也可）：VDXR 没有 alpha 通路
  （只支持 OPAQUE），所以层把同一块遮罩画成 Virtual Desktop *VR Passthrough* 的 chroma-key
  颜色（默认 RGB `0,0,180`），由 VD 头显端把该颜色替换成摄像头画面。

"透视窗" 是世界锚定或跟随头显的一块平面（圆角矩形、椭圆或自由多边形）。窗口的增删、大小、羽化、
强度和 Profile 都可以戴着头显、用手柄通过世界内工具栏完成。

> 范围说明：**无法**读取或数字缩放/裁切 VST 像素（VST 由头显按真实世界 1:1 合成）。仅 PC 端，
> 头显上不安装任何东西。与 PICO、Virtual Desktop、iRacing 官方无关。

## 效果图

![透过透视窗看到真实的桌面显示器；世界内工具栏处于画多边形布防状态](docs/images/show1.png)

*通过 alpha 透视窗看到真实的显示器（绿色轮廓 = 当前窗）；世界内工具栏（`Ctrl+Alt+T`）处于编辑
模式，画多边形已布防（青色射线光标可见）。*

![在 iRacing 驾驶舱里透过透视窗看到真实的方向盘和按钮盒](docs/images/show2.png)

*iRacing 驾驶舱：真实方向盘、按钮盒和显示屏通过一块圆角矩形透视窗显现，与虚拟座舱对齐。*

## 功能

- **后端自动选择**：读 `xrGetInstanceProperties().runtimeName` —— PICO XR Runtime → `alpha` 后端；
  VirtualDesktopXR → `chroma` 后端（可用 `PSP_BACKEND=alpha|chroma` 强制）。
- alpha 后端：强制 `XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND` 以及投影层的
  `XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT | UNPREMULTIPLIED` 标志；在
  **`xrReleaseSwapchainImage` 之前** 把 alpha 写进颜色交换链（运行时在 release 时刻就桥接图像）。
- chroma 后端（Virtual Desktop）：保持应用的 `OPAQUE` 混合模式（VDXR 会拒绝其它模式）、不动层标志，
  在同一次交换链绘制里把遮罩区域混向 chroma-key 颜色（`PSP_KEY=R,G,B`，默认 `0,0,180`）。
  该后端下描图模式改为整屏全 key 色背景。
- 每档最多 8 个窗：圆角矩形 / 椭圆 / 多边形（拖画矩形；逐点画的 polygon 带实时连线与光标预览）；
  每眼射线投射投影（适配 PICO 不对称镜像 fov），立体视差正确。
- 手柄编辑（层把自带 Action Set 附加到游戏会话）：扳机 = 抓取拖拽，摇杆 = 缩放 / 沿法线推拉，
  左手 Menu = 隐藏 / 显示。PICO 手柄走 `pico4_controller` profile（层只在运行时声明了
  `XR_BD_controller_interaction` 时才追加该扩展）；Quest Touch 手柄走
  `/interaction_profiles/oculus/touch_controller`（VDXR）。带丢追保护（跳变丢弃、位置限幅）。
- 世界内工具栏（热键 `Ctrl+Alt+T`）：新增 / 删除、隐藏显示、上一个 / 下一个、缩放、切换形状、
  强度、羽化、圆角、旋转（左右转 / 俯仰 / 滚转）、描图模式（整屏半透明背景）、跟随头显（HUD）、
  画多边形、绑定本车、重置已保存、保存、Profile 档位、撤销 / 重做、标题栏可拖动、青色射线光标、
  操作反馈提示。
- 9 个 Profile 槽（`%LOCALAPPDATA%\PSPDeskPortal\profiles\slotN.txt`），退出自动保存；
  **按车自动切换**：经 iRacing 共享内存（只读监视器 `psp_car_watch.ps1` → `current_car.txt` +
  `car_map.txt`，工具栏按钮 `绑定本车`）。
- 启动器 / 预检（`scripts\psp_launcher.cmd`）：检查层文件与注册、当前 OpenXR 运行时
  （PicoStreamingXR 或 VDXR）、iRacing OpenXR ini、iRacing 安装、PICO 服务、车辆监视器、层日志；
  一键修复；启动 iRacing 并带起车辆监视器。

键盘热键（均为 `Ctrl+Alt+…`）：方向键移动 2 cm，PgUp/PgDn 深度 5 cm，`=`/`-` 缩放 ±5 %，
`[`/`]` 圆角，`,`/`.` 强度 ±0.05，`\` 切换形状，`F` 跟随头显，`H` 隐藏/显示，`R` 回到前方并
重设锚点，`N` 新增窗，`Delete` 删除当前窗，`;` 切到下一个窗，`T` 工具栏，`Backspace` 重置到
已保存，`S`/`L` 保存 / 重载 Profile。

## 仓库结构

```
src/layer/pspportal_layer.cpp   OpenXR 隐式层（pspportal_layer.dll）
src/common/psp_log.*            日志小工具（layer.log）
src/testapp/main.cpp            psp_testapp：D3D11 OpenXR 测试程序（alpha 图案 / 冒充目标应用）
manifest/pspportal_layer.json   层清单（构建时拷贝到 build/portal/portal/layer/）
scripts/                        构建、注册、启动器、车辆监视、运行辅助（.bat / .ps1）
docs/dev-environment.md         开发环境说明（工具链、OpenXR SDK、loader 基础）
docs/hello-layer.md             工程日志：里程碑 + 根因记录（6.1 … 6.16）
research/...-feasibility.md     可行性调研（PICO 串流透视、iRacing）
CMakeLists.txt, CMakePresets.json
```

不入库：`build/`（CMake 输出）、`third_party/`（OpenXR-SDK-Source 克隆 + OpenXR-Tracing，由脚本
获取）、`logs/`（运行/测试日志）、`dist/`（打包输出）。

## 构建（Windows 10/11 x64）

依赖：Visual Studio 2022（MSVC v143、CMake、Windows SDK 10.0.22621）、Git、PowerShell。

1. 把 OpenXR SDK 源码克隆到 `third_party/OpenXR-SDK-Source`（分支 `release-1.1.65`，含子模块）
   —— 详见 `docs/dev-environment.md`。
2. `scripts\build_hello_xr.bat` —— 把 OpenXR loader 编到 `build/openxr-sdk`
   （只开 `BUILD_API_LAYERS=OFF`；层只需要头文件和 `openxr_loader.lib`）。
3. `scripts\build_portal.bat` —— 编出 `pspportal_layer.dll` + `psp_testapp.exe` 到
   `build/portal/portal/{layer,testapp}`。
4. `scripts\layer_register.cmd` —— 按当前用户注册隐式层
   （`HKCU\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit`，无需管理员）。
   `scripts\layer_unregister.cmd` 注销；`PSP_DISABLE_LAYER=1` 可在单进程里临时禁用。

## 使用

- 预检与启动：双击 `scripts\psp_launcher.cmd`（GUI）。命令行：`psp_launcher.ps1 -Check | -Fix | -Launch`。
- 启动 PICO Connect 并连上 Space Pro，用 OpenXR 模式启动 iRacing 进入会话；按 `Ctrl+Alt+T`
  打开工具栏。进车后等几秒让车辆监视器识别到车，选好 Profile 槽、调好窗口，点 `绑定本车` 再 `保存`。
- 不启动 iRacing 也能测：`scripts\run_testapp.bat --mode hole|checker|gradient --blend opaque|alpha`；
  `scripts\run_testapp_layer_target.bat` 让 psp_testapp 冒充目标应用（`PSP_APPS=psp_testapp`），
  用来验证层的强制混合 + alpha 写入。

层的环境变量：`PSP_BACKEND=auto|alpha|chroma`、`PSP_KEY=R,G,B`、`PSP_APPS`、`PSP_DISABLE_LAYER`、
`PSP_FORCE_BLEND`、`PSP_ALPHA_PASS`、`PSP_HOLE`、`PSP_FEATHER`、`PSP_HOLE_DIST`、`PSP_MATTE_FILE`、
`PSP_TOOLBAR=1`。
层日志：`%LOCALAPPDATA%\PSPDeskPortal\logs\layer.log`（含 `runtime: name=... -> backend=...`）。

## Virtual Desktop（Quest）支持

用 Quest（或经 VD 的 Pico）时改走 Virtual Desktop：

1. PC 端 Virtual Desktop Streamer：Options → OpenXR runtime → **VDXR**；从 Virtual Desktop
   （Games 标签）以 **OpenXR** 模式启动 iRacing。层会自动选择 `chroma` 后端（日志出现
   `runtime: name='VirtualDesktopXR' ... -> backend=chroma`）。
2. 头显里 Virtual Desktop：**Streaming → VR Passthrough → Environment** 勾选 → *Configure…* →
   颜色 **R 0 / G 0 / B 180**（或用 `PSP_KEY` 改别的颜色）、**Similarity** 约 12–25 %、
   **Smoothness** 约 12 %、**Passthrough Opacity** 100 %。VR Passthrough 只在 **VR 帧率 ≤ 90**
   时生效。
3. Virtual Desktop **Advanced Options**：勾选 **Track controllers** 和
   **Forward tracking data to PC**（层的手柄编辑经 VDXR 需要它；改完重启串流）。
4. 想要干净的边缘：选 **HEVC 10-bit** 或 **AV1** 并提高码率（chroma-key 溢边来自压缩）；选一个
   画面里不出现的 key 色 —— 深蓝 `0,0,180` 是 VD 默认，洋红 `255,0,255` 是备选（VD 与
   `PSP_KEY=255,0,255` 设成同一个值）。
5. 手柄（Quest Touch）：**扳机** = 抓取射线指着的窗并拖拽，**摇杆**（抓取中）= 上下缩放、左右沿
   法线推拉，**左手 Menu** = 隐藏 / 显示当前窗。热键与工具栏和 PICO 上一样。

chroma 后端的注意点：

- 它是色键不是 alpha：**没有半透明** —— 窗的 **强度保持 0**（默认）才会被抠掉；描图模式在此后端
  变为整屏全 key 色。
- 边缘受视频压缩影响（会有轻微色边），可调 Similarity / Smoothness / 码率。
- Quest 3 / 3S / Pro 是彩色透视；Quest 2 透视是黑白的。

## 下载

预编译的发布包（层 DLL + 清单 + 运行时脚本）放在 [Releases](../../releases) 页面。解压到任意目录，
运行 `scripts\psp_launcher.cmd` 即可（它会找到 `scripts\` 旁边的 `layer\` 目录，并能帮你注册层 /
修 iRacing ini）。

## 状态与限制

- 已实现并验证：PicoStreamingXR（PICO Connect，alpha 后端）在 PICO Space Pro + iRacing 上实测通过；
  VDXR（Virtual Desktop，chroma 后端）的运行时识别 / 交换链绘制已用 `psp_testapp` 验证，Quest 3 /
  3S 真机端到端还有待实测。
- 只测试过 D3D11 + OpenXR + iRacing（没有 D3D12 / Vulkan）。
- VST 透视无法缩放/缩小，只能做挖洞（见调研文档）。
- chroma 后端是按颜色抠图，不是 alpha：没有半透明、边缘可能溢色、需要选一个画面里没有的 key 色。
- 按车自动切换依赖外部 PowerShell 监视器只读读取 iRacing 官方共享内存（irsdk），不向游戏进程注入。
- 不提供任何担保，使用风险自负。

## 许可

Apache License 2.0 —— 见 [LICENSE](LICENSE)。
