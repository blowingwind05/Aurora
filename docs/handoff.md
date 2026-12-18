# Aurora 开发交接手册

这份手册给接手 Aurora 的维护者看。Aurora 是基于 Qt Quick 与 C++17 的跨平台远程桌面与串流应用，Windows 和 macOS 均可同时作为主控端与被控端，登录、设备发现、配对、本机被控管理和远控会话都收拢在同一个应用里。

## 从哪里开始

1. 从主仓 `main` 克隆代码，按[贡献指南](../CONTRIBUTING.md)装好工具链并初始化子模块。先把主程序跑起来并打通一条真实串流，再动引擎代码或调整目录。
2. 用两台自有测试机复现问题，记录主控/被控系统版本、构建提交、网络路径和复现步骤。测显示器切换或隐私屏保时，确保手边能直接物理操作被控设备。
3. 界面改动以[视觉方案](visual-design/README.md)为准，串流能力以两端实际协商结果和真机表现为准。改完 UI 一定要在真实程序里重走一遍完整交互。
4. 顺手维护文档：稳定的结构、命令和功能边界直接更新进对应文档，临时排查日志留在关联 Issue 里即可。

## 默认基线

日常开发与打包直接以当前主分支最新通过 CI 的提交为准，不再固守早期历史提交。实际参与构建的引擎版本由主仓 Git submodule 指针锁定，核对方式如下：

- 查看当前主仓与嵌套子模块锁定提交：`git submodule status --recursive`
- 查看上游发行基线记录：[desktop/upstream/EngineSources.json](../desktop/upstream/EngineSources.json)
- 核对单个发布包对应的源码：检查包内的 `SOURCE.txt` 及 SHA-256 校验文件

### 当前验证状态

| 类别 | 已通过自动化验证 | 仍需双机真机硬件验收 |
| --- | --- | --- |
| **Windows 桌面与运行时** | 224+ 项回归测试（含跨平台 `SessionControlCore`、`SessionSupervisor`、`ControlAdapter`、`StreamProcess`、`CoverageGrace`、隐私素材 WIC 解码、QML 回归、装配与包结构校验、`Aurora.exe --check-native`） | 双机真实串流下的热切分辨率/帧率（30/60/120/144 FPS）、150 Mbps 实时码率、扩展虚拟屏与切屏输入恢复；UIAccess 隐私遮罩在任务视图/热插拔/宽限重覆盖下的实机表现；MttVDD 在干净机上的安装、升级、卸载与显示布局恢复 |
| **macOS 桌面与运行时** | CI 原生构建与打包覆盖 Apple Silicon（`arm64`）和 Intel（`x64`），默认开启 `AURORA_MACOS_PRIVACY_PREVIEW=ON`；通过 4 套 QML 会话界面测试、6 项原生 Cocoa 测试（`tests/qt-macos-stream-toolbar`，含全屏复用、焦点、Qt 控制中心、记忆设置等）、单实例测试、`codesign --strict` 及 `--check-native` | Win ↔ Mac 与 Mac ↔ Mac 真机联调：同会话切屏与虚拟屏鼠标坐标映射、Retina 与外接屏混用、ScreenCaptureKit 隐私屏保（默认/自定义素材、切换 Space、锁屏与断线回收） |

## 身份验证与连接选路

Aurora 设备间的远控统一通过 Tailscale 核验账号、设备节点和授权。即便实际串流走局域网或公网 IPv6，也会先经已认证的 Tailscale 通道取得可信地址与宿主证书指纹，建连时再次核对证书和设备身份。

串流按网络可达性与质量自动选路，优先走已验真的局域网，条件允许时走公网 IPv6 或 Tailscale 中继，并支持会话内评估换路。详见[连接与会话授权](protocol-design/connection.md)。

内置 `AuroraTailnet` 使用独立的 `tsnet` 节点、登录状态与数据目录，可以和系统安装的 Tailscale 并行在线。Windows 可在应用内切换内置节点或系统客户端，互不影响各自登录状态；macOS 使用内置节点，宿主仍可照常运行系统 Tailscale。详见 [AuroraTailnet](../desktop/packaging/Tailnet.md)。

## 目录结构

```text
Aurora/
├── .github/workflows/              # Windows / macOS 构建、验收测试与来源证明
├── mobile/                         # 移动端代码与文档（尚无桌面同级发布包）
├── shared/                         # 桌面和移动端共用的第一方实现
│   ├── protocol/                   # C 接口与实现、Qt/C++ 适配、会话回包与重试规则
│   ├── session/                    # 自适应码率等无 UI 依赖的会话策略
│   └── tailnet/                    # 内置 tsnet 节点、路径判断、转发、RPC 和上游版本
├── desktop/                        # 桌面端产品、运行时与构建打包
│   ├── Assets/                     # 正式随包分发的图标与默认壁纸素材
│   ├── app/
│   │   ├── qml/                    # Qt Quick 界面
│   │   │   ├── common/             # AuroraTheme 主题、图标与公共控件
│   │   │   ├── pages/              # 设备、账户、被控、设置与更多页面
│   │   │   ├── shell/              # 主窗口框架、侧栏与导航
│   │   │   ├── stream/             # 串流顶栏、连接页、Mac/Win 控制中心与屏保编辑器
│   │   └── src/                    # Qt / C++ 应用逻辑
│   │       ├── adaptors/           # 子进程与底层服务适配
│   │       │   ├── host/           # AuroraHost 配置、启停与本地管理适配
│   │       │   ├── stream/         # AuroraStream 进程诊断、控制通道与命令适配
│   │       │   └── tailscale/      # 内置节点与系统 Tailscale 适配
│   │       ├── desktop/            # 桌面应用编排、设备与建连协调
│   │       ├── discovery/          # 局域网与宿主发现
│   │       ├── pairing/            # 配对、授权交换与设备信任
│   │       ├── platform/           # 原生窗口、托盘、单实例、自启动等
│   │       ├── preferences/        # 全局与逐设备偏好持久化
│   │       ├── presence/           # 在线状态与设备目录
│   │       ├── session/            # 会话生命周期、换路、画质、显示器与隐私桥接
│   │       ├── ui/                 # C++ 到 QML 的状态桥接
│   │       └── wallpaper/          # 壁纸发现、预览与本地缓存
│   ├── runtime/                    # 第一方运行时入口与跨平台会话控制核心
│   │   ├── host/                   # AuroraHost 入口与 privacy-overlay (Windows UIAccess 遮罩)
│   │   ├── stream/                 # AuroraStream 入口、qt-session 外壳与 session-control 核心
│   │   └── tailnet/                # AuroraTailnet 桌面进程入口、状态目录和测试
│   ├── upstream/                   # 专用媒体引擎子模块与构建源码准备
│   │   ├── moonlight-aurora/       # Moonlight fork，静态编入 AuroraStream
│   │   └── sunshine-aurora/        # Sunshine fork，静态编入 AuroraHost
│   ├── packaging/                  # Windows / macOS 构建、打包、安装器与校验脚本
│   └── licenses/                   # 随桌面端分发的许可材料
├── docs/
│   ├── protocol-design/            # 建连、身份、选路与即时码率协议规范
│   ├── visual-design/              # 视觉规范、交互原型与参考截图
│   ├── handoff.md                  # 本交接手册
│   ├── signing.md                  # 签名、来源证明与校验
│   ├── streaming.md                # 串流运行时、SessionControlCore 与热调说明
│   └── sunshine-thin-patch-migration.md # 媒体引擎定位与非媒体能力边界
└── tests/                          # 跨模块回归、原生夹具与包结构校验
    ├── qt-ui/                      # QML 页面与交互回归
    ├── qt-macos-stream-toolbar/    # macOS 原生 Cocoa / SDL / Qt 控制中心 6 项测试
    ├── qt-more/                    # 「更多」页与外链测试
    ├── qt-native-instance/         # 单实例与退出行为测试
    ├── runtime-entry/              # 子程序启动与配对 HTTPS 回环测试
    ├── upstream-bitrate/           # 跨引擎码率协议与状态机测试
    ├── windows-privacy-image/      # Windows 隐私屏保素材与 WIC 解码测试
    └── winlogon-verification/      # Windows 锁屏场景验证夹具
```

各模块的单测通常放在对应目录下的 `tests/` 中（如 `desktop/runtime/stream/session-control/tests/`、`desktop/app/src/session/tests/`）。本地编译缓存落在 `desktop/obj/`，最终构建包输出在 `dist/`。

## 接手后的重点事项

### 1. 严守嵌套子模块的推送顺序

主仓锁定 `moonlight-aurora` 和 `sunshine-aurora` 提交；两个 fork 内部又各自锁定嵌套依赖（如 `moonlight-common-c-aurora` 和 `libvirtualhid-aurora`）。修改跨层代码时，务必按顺序提交并推送：**最深层嵌套依赖 → 引擎 fork → Aurora 主仓指针**，最后用全新检出验证每一层提交都能拉取成功。详见[上游引擎说明](../desktop/upstream/README.md)。

### 2. 补齐双机真机硬件回归

自动化测试已经覆盖了状态机、控制通道和原生窗口夹具，但真实采集编码、显示器拓扑与硬件光标仍需要两台真机把关。每次大改优先跑通四条组合：Win 控 Mac、Mac 控 Win，再补 Mac 控 Mac 与 Win 控 Win。重点核对：
- 首次配对、重连、断网恢复、退出和后台托盘驻留
- 会话内热切分辨率/帧率（30/60/120/144 FPS）、实时码率（最高 150 Mbps）和采集音量
- 窗口拖拽、HiDPI 缩放、反复进出全屏、多屏切换、鼠标离开视频区与快速连点

### 3. 先改视觉原型，再落正式 UI

调整布局、交互或文案前，先在 `docs/visual-design/` 中更新原型与规范，确认大小窗口、平台差异和键盘焦点后再改 QML。所有颜色统一走 `AuroraTheme.qml` token（见[QML 色板约定](../CONTRIBUTING.md#qml-色板约定)）。

### 4. macOS 测新包前先重置系统权限

同一台测试 Mac 从不同解压目录反复运行多个 `Aurora.app` 构建时，系统隐私列表很容易留着失效条目。测试新包前，先退出旧进程和旧被控服务，在「系统设置 → 隐私与安全」的「录屏与系统录音」和「辅助功能」里移除旧的 Aurora / Aurora Host 项，再从固定路径启动新包并重新授权、重启被控组件。这项操作务必在本地物理操作，避免把自己当前的远控踢断。

### 5. 完成 Windows 隐私遮罩与 MttVDD 干净机验收

- **隐私遮罩**：Windows UIAccess 遮罩已实现 2.8 秒宽限自动重覆盖、失败降级关闭，以及 `WDA_EXCLUDEFROMCAPTURE` 丢失时立刻拆除（见[串流运行时](streaming.md#windows-uiaccess-隐私遮罩策略)与[隐私屏保说明](../desktop/runtime/host/PrivacyScreensaver.md)）。需在真实双机下验证任务视图、切换虚拟桌面、UAC 安全桌面、显示器热插拔，以及安装器/便携版 `AuroraPrivacySetup.exe` 的本机签名和卸载清理。
- **MttVDD 虚拟显示器**：核对固定版本（MttVDD 25.7.23）的签名、安装、升级、卸载、关屏切换与异常退出后的物理屏布局恢复，分别记录安装器与便携包在干净系统上的表现。

### 6. 真机验证 macOS 虚拟显示器与隐私屏保

`build-macos.yml` 已默认开启 `AURORA_MACOS_PRIVACY_PREVIEW=ON`。接下来的重点是双机真机覆盖：
- **虚拟显示器**：创建、切入、切回、关闭虚拟屏，核对新帧渲染、`AURORA_DISPLAY_BARRIER`、输入释放确认、鼠标拖拽/滚轮，以及 Retina、外接屏和断线回收场景。
- **隐私屏保**：验证默认样式与自定义 PNG 素材、全屏、切换 Space 重置前、显示拓扑变更与断开恢复（当前限定单内建屏、SDR 4:2:0 VideoToolbox）。

### 7. 保持媒体引擎与非媒体能力的清晰边界

`sunshine-aurora` 和 `moonlight-aurora` 是 Aurora 专属媒体引擎库，负责采集、编解码、Display Barrier、实时码率/格式热切换、无光标采集与 Windows 锁屏恢复。剪贴板同步、文件传输、自动解锁等非媒体宿主功能统一留在 Aurora 自己的 mTLS 宿主控制层里，桌面端不再额外引入独立的 `AuroraAgent.exe` 常驻进程。详见[媒体引擎与能力边界](sunshine-thin-patch-migration.md)。

### 8. 移动端主控与长尾功能靠后排期

桌面核心稳定性与双机真机验收优先级最高。移动端已有[视觉方案](visual-design/mobile.md)、[交互原型](visual-design/aurora-mobile-preview.html)以及 `mobile/` 的基础实现（伴生线协议统一见 [companion.md](protocol-design/companion.md)），后续精力充裕时再推进移动端主控（登录、发现、配对、出画、触控与键盘）并切换至桌面同源 mTLS 伴生通道。
