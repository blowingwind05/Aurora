# 串流运行时与会话控制

[贡献指南](../CONTRIBUTING.md) · [串流窗口视觉规范](visual-design/stream-session.md) · [媒体引擎与能力边界](sunshine-thin-patch-migration.md)

## 建连、路由与进程诊断

[NativeDesktopSessions.cpp](../desktop/app/src/desktop/NativeDesktopSessions.cpp) 负责整个建连前奏：核验设备身份、在局域网 / 公网 IPv6 / Tailscale 之间选路、确认配对状态，然后启动 `AuroraStream`（基于 [moonlight-aurora](../desktop/upstream/moonlight-aurora)）。

- **路由与转发租约**：macOS 的 Tailscale 路径走内置节点；Windows 可选内置节点或系统客户端。局域网直连复用已保存的设备信任和 Sunshine 证书校验。使用内置节点时，配对检查与后续串流共享同一条转发租约，由 [SessionSupervisor.cpp](../desktop/app/src/session/SessionSupervisor.cpp) 统一管理生命周期；账号变化或换路时立刻释放旧租约。
- **单进程核验与启动**：已配对主机在同一个 Moonlight 进程内完成证书核对、目标应用解析与串流启动，通过退出状态区分未配对、证书变更、网络不可达与启动失败，未配对时转入首次授权。
- **子进程诊断日志**：[StreamProcess.cpp](../desktop/app/src/adaptors/stream/StreamProcess.cpp) 持续排空子进程 `stderr`，在内存中维护一段**有界、脱敏的 64 KiB 尾部缓存**（自动脱敏私钥等敏感片段）。这套机制既不干扰 Windows 播放日志，又能在异常退出或建连失败时保留现场诊断信息。
- **分辨率与画幅**：「跟随被控端」使用宿主上报的采集尺寸。Windows 被控服务在配对连接的普通桌面上报所选输出的尺寸，自动选择时使用主显示器。720p、1080p、1440p 和 2160p 以档位高度为目标，按当前远端输出的比例计算宽度，并以编码器支持的偶数尺寸协商。会话内只改帧率时沿用当前视频尺寸。 [分辨率计算](../desktop/runtime/stream/qt-session/AuroraDisplayControls.h) · [宿主上报](../desktop/upstream/sunshine-aurora/src/nvhttp.cpp)

## 统一会话控制核心与控制通道

### 跨平台 `SessionControlCore`

Windows 和 macOS 现已共用 [`desktop/runtime/stream/session-control/`](../desktop/runtime/stream/session-control/SessionControlCore.h) 下的 `SessionControlCore`，把会话内四类核心控制逻辑收拢到同一套 C++ 状态机中：

| 控制器 | 负责范围 |
| --- | --- |
| `BitrateSessionController` | 实时码率查询、热调整状态与上限校验 |
| `DisplaySessionController` | 显示器枚举、虚拟屏增删、同会话切屏与分辨率/帧率热切换 |
| `PrivacySessionController` | 隐私模式（关闭 / 关屏 / 屏保）查询与切换、屏保素材读写状态 |
| `SafetySessionController` | 会话安全选项（如结束时锁屏）与采集音频增益调节 |

两端不再各自维护一份分叉的会话状态机，只需接入各自的传输适配层（`SessionControlTransport`）和窗口表现层。

### 活动播放进程控制通道

已连接状态下，会话内控制命令**直接复用当前活动播放进程的私有控制通道**，不再为每次 RPC 单独拉起子进程：

- **Windows**：主程序通过 [ControlAdapter.cpp](../desktop/app/src/adaptors/stream/control/ControlAdapter.cpp) 和 [AuroraStreamSessionProtocol.h](../desktop/runtime/stream/AuroraStreamSessionProtocol.h) 定义的控制通道，把显示器、隐私模式、视频码率、会话安全与采集音量请求直接派发给正在运行的播放子进程，并按请求令牌匹配回包。
- **macOS**：直接在同一 `AuroraStream` 进程的后台线程执行已配对 HTTPS 控制请求。
- **回退与素材传输**：仅针对离线场景（如设备电源控制、未连接时的壁纸/素材操作）或旧版运行时，才回退为独立短生命周期子进程。Windows 读取隐私屏保图片优先接收**原始二进制 PNG**，同时向后兼容旧运行时的 Base64 文本格式。

## Qt Quick 会话界面

两端默认启用 `AURORA_QT_SESSION=1`，共用同一套 Qt Quick 会话组件：

- **连接页**：Windows 会话窗与两端串流运行时共用 [ConnectionStage.qml](../desktop/app/qml/stream/ConnectionStage.qml)。
- **Windows**：视频画面嵌入 [NativeSessionWindow.qml](../desktop/app/qml/stream/NativeSessionWindow.qml)，顶栏、控制中心与详情面板全部在同一窗口内呈现。
- **macOS**：`AuroraStream` 在 SDL 串流窗口内直接承载 Qt Quick 连接页，首帧就绪后无缝切换为视频画面。控制中心已完全统一到 Qt Quick 的 [MacStreamControls.qml](../desktop/app/qml/stream/MacStreamControls.qml)（已移除旧版 Cocoa 原生控制中心回退），AppKit 仅负责系统窗口按钮、全屏悬浮入口和弹出容器。
- **无光标桌面指针**：在已配对 HTTPS 启动/恢复请求中协商。当 Windows WGC 或 macOS 常规 AVCapture 明确确认采集帧已排除系统指针时，主控使用本地指针渲染；鼠标离开视频区后远端物理屏照常显示系统指针。未确认排除指针的采集后端继续显示视频内指针。

## 多屏切换、扩展虚拟屏与输入释放确认

### 被控 Mac 同会话切屏

- 主控在建连时声明切屏能力，宿主在加密控制通道可用、VideoToolbox 采集正常且未开启隐私屏保时开放能力；顶栏按会话响应的 `canCreate`、`canSelect` 及目标 `selectable` 控制按钮状态。
- 切换在当前已协商宽高比内原地完成，保留远端应用、音频和连接。主控先暂停鼠标输入，宿主将 AVCapture 重建到目标 Quartz 显示 ID 并产出新关键帧。
- 主控实际呈现新画面后，经有序、加密的可靠控制通道回传 `AURORA_DISPLAY_BARRIER`（携带切换代号与首帧号），宿主校验通过后再恢复绝对坐标输入。切换失败或超时会终止本次会话并回收本会话创建的虚拟屏。

### 被控 Windows 扩展虚拟屏

- 两端主控共用已配对 HTTPS 接口 `/aurora-session-displays`。Windows 宿主确认当前已有有效视频帧输出后，才允许增删虚拟屏。
- 新增虚拟屏会启用一块 MttVDD 待命输出作为扩展屏，优先匹配当前串流分辨率与帧率，并回读确认物理屏布局。单会话最多创建 5 块虚拟屏（同时受被控端可用输出限制），每次请求带独立编号，重传幂等。
- Windows 被控端可在安装时按需勾选 MttVDD 26.12.3（默认不勾选；已有 Aurora 安装的旧驱动会自动升级，取消勾选或卸载 Aurora 可自动清理）。若检测到 GameViewer 等其他虚拟显示驱动，安装程序会提示同类 UMDF 驱动将短暂重启，并在安装、升级、重载和移除前后保存并尝试恢复物理屏的 HDR 开关状态。
- 切换采集目标时同样等待新画面呈现并核对帧号及鼠标坐标映射后再恢复输入；切回物理屏后可关闭虚拟屏，会话正常结束也会自动回收。详见 [Windows 虚拟显示器](../desktop/packaging/Sunshine.md#windows-虚拟显示器)。

### 输入释放确认（`DisplayRelease`）

切屏或同连接热切视频格式结束时，主控通过控制通道发送 `DisplayRelease` 通知播放端恢复输入捕获，并等待显式的 `DisplayReleased` 或 `DisplayReleaseDenied` 回执（见 [DisplaySessionController.h](../desktop/runtime/stream/session-control/DisplaySessionController.h) 与 [AuroraStreamSessionProtocol.h](../desktop/runtime/stream/AuroraStreamSessionProtocol.h)）。只有收到确认结果后，状态机才正式结束本次切换，避免输入仍被锁住或处于未确认状态。

## 会话内热调与协议说明

| 控制项 | 当前实现路径 |
| --- | --- |
| 全屏、鼠标模式、左右键互换、反向滚轮、本机静音、性能统计 | 由当前播放进程直接处理。macOS 在 SDL 线程原地应用左右键互换与反向滚轮（切换前释放已按下的键）；切换鼠标模式通过计划重连重新协商指针采集。 |
| 分辨率、帧率 | 支持热切换的会话直接走显示器控制接口原地重建采集与编码，保留音频和连接。帧率支持 **30 / 60 / 120 / 144 FPS**（受采集源与编解码能力上限约束）。目标配置无实际变化时立即恢复输入；不支持热切的组合自动回退为同会话重连。 |
| 编码格式、HDR、音频声道 | 在当前会话内按新参数重协商；出画确认后保存新偏好，失败时尝试按原参数恢复。隐私状态未确认或已开启隐私保护时暂停需要重连的变更。 |
| 切换显示器 | 在已协商比例内原地切换采集目标；涉及宽高比、编码格式或 HDR 变化时走重协商流程。 |
| 采集音量 | 作用于被控端编码前的音频采样，拖动时连续下发，换路后自动保持；Windows 与 macOS 共用接口。 |
| 被控端静音 | Windows 对当前输出设备静音并保留音频回采，关闭静音或结束会话时按恢复策略还原。 |
| 视频码率 | 建连时独立声明 **150 Mbps** 实时调整上限（起播码率仍遵循用户画质设定）。支持热重配的 Windows NVENC 宿主在上限内即时生效，超限或不支持的宿主由主控在当前会话发起重连。 |

### 即时码率协议（`/aurora-video-bitrate-v2`）

控制请求沿当前会话路由走已配对 HTTPS，复用 GameStream 证书与转发租约；Sunshine 校验客户端证书并将其限定在该证书持有的唯一活动串流上。完整协议规范见[协议设计与验收](protocol-design/README.md)和[即时码率协议](protocol-design/live-bitrate.md)。

- **建连协商**：HTTPS 启动/恢复请求携带 `auroraVideoBitrateLimitKbps=150000`；RTSP 起播预算仍决定初始码率。旧宿主忽略扩展字段，旧客户端以起播预算作为实时上限。
- **请求格式**：`POST /aurora-video-bitrate-v2`（空请求体）。查询传 `action=status`，修改传 `action=set&session=<令牌>&revision=<版本>&kbps=<整数>`。
- **状态回复**：成功返回 `status` 或 `applied`（附令牌、请求码率、编码器码率、协商上限和单调递增版本号）；并发或异常返回 `stale`、`busy`、`expired`、`pending`、`unavailable` 或 `unsupported`。收到非确认回复后，主控先查询同步真实状态，只有匹配的 `applied` 才会持久化偏好。

| 环节 | 核心源码 |
| --- | --- |
| 跨平台状态机 | [SessionControlCore.h](../desktop/runtime/stream/session-control/SessionControlCore.h) |
| Windows 会话桥接 | [SessionBitrate.cpp](../desktop/app/src/session/SessionBitrate.cpp) · [SessionVideo.cpp](../desktop/app/src/session/SessionVideo.cpp) · [SessionDisplays.cpp](../desktop/app/src/session/SessionDisplays.cpp) |
| 控制通道与子进程管理 | [ControlAdapter.cpp](../desktop/app/src/adaptors/stream/control/ControlAdapter.cpp) · [StreamProcess.cpp](../desktop/app/src/adaptors/stream/StreamProcess.cpp) |
| macOS Qt 控制中心 | [MacStreamControls.qml](../desktop/app/qml/stream/MacStreamControls.qml) |
| 单元测试 | [SupervisorTests.cpp](../desktop/app/src/session/tests/SupervisorTests.cpp) · [ControlTest.cpp](../desktop/app/src/adaptors/stream/control/tests/ControlTest.cpp) · [session-control/tests](../desktop/runtime/stream/session-control/tests/SessionControlTests.cpp) |

## Windows UIAccess 隐私遮罩策略

Windows 隐私屏保提供标准遮罩和 UIAccess 高级遮罩两种实现（安装、签名与素材格式见 [PrivacyScreensaver.md](../desktop/runtime/host/PrivacyScreensaver.md)）。UIAccess 遮罩独立运行在 `AuroraPrivacyOverlay.exe`（[PrivacyOverlay.cpp](../desktop/runtime/host/privacy-overlay/PrivacyOverlay.cpp)），采用明确的容错与防泄露策略：

- **宽限期自动重覆盖（2.8 秒）**：遇到短暂的显示拓扑抖动、DPI 变化或窗口被系统短时遮挡时，遮罩进程先防抖并尝试重新对齐、重绘和置顶，同时由 [CoverageGrace.h](../desktop/runtime/host/privacy-overlay/CoverageGrace.h) 计时 2.8 秒宽限窗口。只要宽限期内恢复完整覆盖就保持开启，不会因为短暂抖动突然断开串流。
- **无法恢复时降级为关闭**：超过 2.8 秒宽限仍无法修复覆盖时，遮罩进程主动退出并上报丢失，会话降级回「关闭隐私屏保」状态，避免误杀正在进行的远控。
- **采集排除失效立即拆除**：一旦检测到遮罩窗口的 `WDA_EXCLUDEFROMCAPTURE` 属性丢失且立刻重设失败，不进入宽限等待，当场拆除遮罩退出，防止把本地遮罩画面录进视频流。

## 串流组件裁剪

[Build-Windows-Streamer.ps1](../desktop/packaging/Build-Windows-Streamer.ps1) 与 [Build-Mac-Streamer.sh](../desktop/packaging/Build-Mac-Streamer.sh) 均定义了 `AURORA_STREAM_RUNTIME` 来收口运行时入口，目前构建仍顺带编入了部分上游原版 QML 资源。后续完成所有入口替换后，可以从运行时目标移除原版界面源文件、`qml.qrc` 及多余的 Qt Quick 扫描依赖，只保留网络、证书、SDL、编解码、平台窗口和 Aurora 自身会话页面。每次裁剪后，务必覆盖 Windows / macOS 以及局域网 / 内置 Tailscale 的配对、连接、重连与失败重试回归。
