# 贡献指南

[项目首页](README.md) · [开发交接](docs/handoff.md) · [串流运行时](docs/streaming.md) · [视觉与交互规范](docs/visual-design/README.md)

## 开发环境

- **通用要求**：C++17、Qt Quick、CMake、PowerShell 7.3+、Python 3.10+、Go 1.27.4（用于构建内置 Tailscale 节点，见[节点构建说明](desktop/packaging/Tailnet.md)）。
- **Windows x64**：
  - Aurora 主程序与 Moonlight 引擎：Visual Studio x64 开发者环境 + Qt 6.6.3 MSVC x64 SDK（含 `qmake`、`windeployqt`）。
  - Sunshine 宿主引擎：MSYS2 UCRT64（GCC 14+、CMake、Ninja、GNU `windres` 及预处理器）。
  - 安装器：Inno Setup 6。
- **macOS（Apple Silicon / Intel）**：
  - Xcode 命令行工具、Qt 6.6.3（需包含 `qtimageformats` 以部署 WebP 插件）及 Homebrew 构建依赖（`cmake`、`pkgconf`、`icu4c@78`、`openssl@3`、`opus`、Python Jinja2）。两平台宿主依赖详见[宿主构建说明](desktop/packaging/Sunshine.md)。

## 检出源码

默认从最新主分支与[默认基线](docs/handoff.md#默认基线)开工。克隆主仓后，初始化两个媒体引擎子模块：

```sh
git submodule update --init -- desktop/upstream/moonlight-aurora desktop/upstream/sunshine-aurora
```

发布构建从主仓索引读取锁定的子模块提交，并按平台拉取嵌套依赖。源码副本位置与排错方式见[子模块与构建副本](desktop/upstream/README.md)。

## 本地构建

### Windows

本地构建优先使用仓库根目录下的 `.local/`，该目录不提交。显式传入的工具路径优先，未配置本地工具时仍可使用系统安装或 CI 提供的路径。

| 目录 | 内容 |
|---|---|
| `.local/toolchains/` | `qt/6.6.3/msvc2019_64`、`msys64`、`go/1.27.4`、`inno`、`android` |
| `.local/deps/` | `tailscale` 源码、`sunshine` 下的 Boost、FFmpeg、NVENC 头文件，以及 `ViGEmBus` 和 `MttVDD-26.12.3` |
| `.local/cache/go/` | 桌面和移动端共用的 `modules` 下载缓存与可重建的 `build` 编译缓存 |
| `desktop/obj/`、`mobile/obj/` | 生成的源码镜像、构建目录与测试产物。清理前先检查未入库的实验和归档。 |
| `dist/` | 可交付的安装包与便携目录 |

使用本地工具时可省略下面的 `-Qmake`、`-Msys2Root` 和 `-Windres`。Android Studio 的 SDK 目录指向 `.local/toolchains/android`，路径记录在不提交的 `mobile/android/local.properties`。更新工具版本时一并核对工作流和构建脚本。NVENC 的 11、12、13、13.1 各有独立编译目标，不能仅按版本高低裁剪。

在 Visual Studio x64 开发者 PowerShell 中执行。按本机路径修改 `$qmake` 和 `$msys2`，再把前两步产出的部署目录填入 `$streamer` 和 `$sunshine`：

```powershell
$qmake = 'C:\Qt\6.6.3\msvc2019_64\bin\qmake.exe'
$msys2 = 'C:\msys64'

pwsh -File ./desktop/packaging/Build-Windows-Streamer.ps1 -Qmake $qmake
pwsh -File ./desktop/packaging/Build-Windows-Sunshine.ps1 -Msys2Root $msys2
pwsh -File ./desktop/packaging/Build-Tailnet.ps1 -Runtime win-x64 -OutputDirectory ./desktop/obj/tailnet-win -RunTests -Windres (Join-Path $msys2 'ucrt64/bin/windres.exe')

$streamer = 'C:\build\aurora\Streamer'
$sunshine = 'C:\build\aurora\Sunshine'
pwsh -File ./desktop/packaging/Build-Windows.ps1 -StreamerDirectory $streamer -SunshineDirectory $sunshine -TailscaleDirectory ./desktop/obj/tailnet-win -Qmake $qmake -Setup
```

`Build-Windows.ps1` 会使用同一套 Qt 编译桌面主程序并组装便携包与校验文件；加上 `-Setup` 同时产出安装器。

### macOS

以下以 Apple Silicon（`arm64`）原生构建为例；Intel 环境把 `arm64` 和 `osx-arm64` 换成 `x64` 和 `osx-x64`。如果 `qmake` 不在 `PATH` 中，传 `-Qmake` 指定完整路径：

```powershell
pwsh -File ./desktop/packaging/Build-Tailnet.ps1 -Runtime osx-arm64 -OutputDirectory ./desktop/obj/tailnet-mac -RunTests
pwsh -File ./desktop/packaging/Build-Mac.ps1 -Architecture arm64 -TailscaleDirectory ./desktop/obj/tailnet-mac
```

构建脚本会从源码编译 Aurora、Moonlight 和 Sunshine，并把节点、Qt 框架与许可材料封装进 `Aurora.app`。中间产物默认写入 `desktop/obj/`，最终发布包输出到 `dist/`。

DMG 打包需要 Python 3.11 或以上。脚本在临时虚拟环境安装锁定版本的布局依赖，也可以通过 `AURORA_DMG_PYTHON` 指定已安装 `desktop/packaging/dmg/requirements.txt` 的 Python 解释器。

需要让各版本使用同一签名身份时，在构建环境设置 `AURORA_MAC_SIGNING_CERT_SHA1`，填入钥匙串中代码签名证书的 40 位 SHA-1 指纹。若使用独立钥匙串，可用 `AURORA_MAC_SIGNING_KEYCHAIN` 指定其路径。主程序和内置的 `AuroraHost.app` 会使用同一证书，保留各自的应用标识。首次切换自签名证书后，应在两次安装之间验证录屏和设备控制授权能否沿用。

GitHub Actions 在 `main` 上读取同名仓库变量，并通过 `AURORA_MAC_SIGNING_P12_BASE64` 和 `AURORA_MAC_SIGNING_P12_PASSWORD` 两个仓库秘密导入固定证书及私钥。配置任一项后，缺少其余配置会使构建失败。未设置签名配置的构建使用 ad hoc 签名。更新发布版时继续使用同一证书，并在仓库之外备份证书和私钥。

## 代码结构

| 路径 | 职责 |
| --- | --- |
| [desktop/app/src/main.cpp](desktop/app/src/main.cpp) | Qt 进程入口与应用组装 |
| [desktop/app/qml](desktop/app/qml) | `Main.qml`、页面、主题与串流会话控件 |
| [desktop/app/src/ui](desktop/app/src/ui) | QML 状态桥接与串流窗口适配 |
| [shared/](shared/README.md) | 跨端协议与业务规则。新增桌面和手机都需要的逻辑时，优先在这里实现一次并补跨端测试 |
| [desktop/app/src/desktop](desktop/app/src/desktop) | 账号、设备、会话与被控流程编排 |
| [桌面被控](desktop/app/src/host) · [Tailscale](desktop/app/src/tailscale) | 被控生命周期、内置节点与系统 Tailscale 接入 |
| [desktop/app/src/platform](desktop/app/src/platform) | 单实例、系统托盘、开机自启与平台窗口适配 |
| [desktop/app/src](desktop/app/src) | 会话管理、配对、设备发现、偏好设置与壁纸缓存 |
| [desktop/runtime/stream/session-control](desktop/runtime/stream/session-control) | Windows 与 macOS 共用的 `SessionControlCore` 会话控制状态机 |
| [desktop/runtime](desktop/runtime) | `AuroraStream` / `AuroraHost` 第一方入口与 Windows UIAccess 隐私遮罩 |
| [desktop/packaging](desktop/packaging) | Windows / macOS 构建、打包、安装器与校验脚本 |
| [desktop/upstream](desktop/upstream) | `moonlight-aurora`、`sunshine-aurora` 子模块与构建源码准备 |
| [desktop/CMakeLists.txt](desktop/CMakeLists.txt) | 桌面主程序统一 CMake 入口 |
| [tests/qt-ui](tests/qt-ui) | Qt Quick 页面与交互回归测试 |

## QML 色板约定

桌面和移动端按相同用途命名，允许各平台使用不同的色值。先核对[设计规范](docs/visual-design/visual-guidelines.md#色彩)和原型，再在对应色板中复用或新增颜色，最后修改组件。

- 桌面 QML 使用 [AuroraTheme.qml](desktop/app/qml/common/AuroraTheme.qml)。[独立连接页](desktop/runtime/stream/qt-session/connection-stage.qrc)也打包这一份文件。原生窗口绘制前的底色和托盘颜色集中在 [WindowsPalette.h](desktop/app/src/platform/WindowsPalette.h) 和 [AuroraNativePalette.h](desktop/runtime/stream/qt-session/AuroraNativePalette.h)。
- Android 使用 [AuroraColors](mobile/android/app/src/main/kotlin/io/github/blowingwind05/aurora/ui/theme/AuroraPalette.kt)，iOS 使用 [AuroraPalette](mobile/ios/Sources/AuroraMobileKit/UI/AuroraPalette.swift)。登录按钮使用交互蓝派生的登录色，保存等其他主按钮继续使用 PrimarySolid 或 primarySolid。
- 普通颜色、预置色、渐变色标、遮罩、阴影及固定状态透明度都在色板定义。系统高对比度、动画进度、用户控制的透明度和视频像素处理继续使用运行时数据。
- 两端应用图标和关于页复用与 `desktop/Assets/Aurora.png` 一致的母版。Android 使用同一个 drawable，iOS 的正式构建入口会生成不透明的 AppIcon 资产目录。打包不得读取设计文档目录。

运行 `python tests/Check-UiPalettes.py` 检查颜色和图标引用。新增状态还要在对应平台验证实际渲染。

## 验证与提交 PR

提交改动前，按涉及范围运行对应的自动化校验：

```powershell
# QML 界面回归
pwsh -NoProfile -File ./tests/qt-ui/Replay.ps1

# 桌面端组装与发布包结构校验
python ./tests/Test-NativeDesktopAssembly.py
python ./tests/Check-NativeDesktopPackage.py ./dist/Aurora-0.8-source-integrated
```

按模块细测时，可直接跑对应子目录的 CTest：
- 跨平台会话控制核心：`desktop/runtime/stream/session-control`
- 会话编排与控制通道：`desktop/app/src/session`、`desktop/app/src/session/control`
- Windows 隐私素材与宽限策略：`tests/windows-privacy-image`、`desktop/runtime/host/privacy-overlay`
- macOS 原生 Cocoa 窗口与控制栏：`tests/qt-macos-stream-toolbar`（CI 自动执行 6 项原生测试）
- 打包后冒烟探针：运行 `Aurora --check-native` 验证 QML 加载、进程内请求和退出路径

提交 PR 前请确认：
- **子模块更新顺序正确**：改了嵌套依赖或引擎 fork 时，先提交并推送最深层依赖，再推引擎 fork，最后更新主仓子模块指针，并核对随包许可证与 `EngineSources.json`。
- **关键链路实测通过**：涉及建连、选路、切屏、画质热调或隐私屏保的改动，在两台真机上走完首次配对、重连、局域网/Tailscale 选路和重启恢复。
- **改动聚焦**：保持 PR 范围清晰，附带简短的测试记录或截图说明。
