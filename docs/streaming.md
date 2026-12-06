# 串流运行时开发

[贡献指南](../CONTRIBUTING.md) · [串流窗口视觉规范](visual-design/stream-session.md)

## 当前实现

[建连入口](../desktop/app/src/desktop/NativeDesktopSessions.cpp) 核验设备身份、选择局域网或 Tailscale 路径、确认配对，再启动 [Moonlight 串流组件](../desktop/upstream/moonlight-aurora)。macOS 的 Tailscale 路径由内置节点提供。Windows 可以选用内置节点或已安装的系统客户端。局域网连接沿用已建立的设备信任和 Sunshine 证书校验。

确认配对时，Aurora 调用 `Moonlight list`。启动串流时，Moonlight 再解析主机和目标应用。内置 Tailscale 的配对检查和串流共用所选路由的[转发租约](../desktop/app/src/session/SessionSupervisor.cpp)。[启动警告处理](https://github.com/blowingwind05/moonlight-aurora/blob/f89e322c4b7de55fc0aaa3ccca11419e4f8a12eb/app/cli/commandlineparser.cpp) 将警告写入日志并让 CLI 继续执行。

[串流偏好](../desktop/app/src/preferences/DesktopPreferences.cpp) 保存手动选择。默认的「跟随被控端」会在连接时使用已配对 Windows 或 macOS 宿主报告的采集尺寸。源尺寸有效时，运行时按实际宽高比建立视频流。手动指定尺寸优先。旧宿主缺少尺寸信息时沿用串流组件的偏好。Windows 把视频嵌入 [Aurora 会话窗](../desktop/app/qml/stream/NativeSessionWindow.qml)。窗口化时，Windows 和 macOS 都根据实际视频宽高比调整视口。macOS 在发起连接时打开 SDL 串流窗口，在窗口内显示连接进度或失败状态。首个视频帧可显示时收起连接页，继续使用原窗口及 Qt 控制中心。原生连接入口在当前 Mac 入口中省略了 QML 提示所需的 1.5 秒等待。窗口化时从连接状态打开详情。全屏时可从悬浮控制中心打开同一详情。面板使用当前会话的实测指标，缺失值隐藏。隐私保护由被控端确认是否支持和开启。

## Qt Quick 会话界面

Aurora 默认启用 `AURORA_QT_SESSION=1`。Windows 的 Aurora 会话窗和两端的串流组件共用 [QML 连接页](../desktop/app/qml/stream/ConnectionStage.qml)。Windows 在 Aurora 会话窗中嵌入串流画面。macOS 的 AuroraStream 把 Qt Quick 连接页嵌入 SDL 串流窗口，播放时在同一窗口显示视频。连接页、已连接顶栏和控制中心的全部页面共用 Qt Quick。macOS 的系统窗控、全屏悬浮入口和控制中心浮层由 AppKit 管理。即使使用 AppKit 顶栏，菜单内容仍由同一份 Qt Quick 界面绘制。

桌面指针模式在已配对的 HTTPS 启动或恢复请求中协商。Windows WGC 和 macOS 常规 AVCapture 能确认采集帧排除桌面指针时，主控用本地指针显示操作位置。鼠标离开视频区后，远端物理屏继续显示系统指针。未确认排除指针的采集后端继续使用视频内指针。

### 被控 Mac 的同会话切屏

以下范围以主仓 `ede08495` 所固定的 Sunshine `1d1e55d` 和 Moonlight `f89e322` 为准。Windows 和 macOS 主控均有接入。当前候选的动态选屏路径以 **macOS 被控端**为目标，Windows 被控端的关屏虚拟输出属于独立的隐私保护模式。正式包的实际能力以该包的 `SOURCE.txt` 和当前会话响应为准。该链路尚缺 Windows 主控连 Mac 与 Mac 主控连 Mac 的两机实测。 [宿主打包与验证](../desktop/packaging/Sunshine.md)

- 主控在配对 HTTPS 启动或恢复时声明显示切换能力。宿主要求相应的加密控制协议、可用的 VideoToolbox 采集路径及关闭的隐私屏保。顶栏根据会话响应的 `canCreate`、`canSelect` 和各目标的 `selectable` 显示操作。创建附加屏只建立当前会话拥有的扩展屏。关闭虚拟屏标签只针对该会话的可移除租约。
- 切换在同一条视频串流已协商的宽高比内进行，保留远端应用、音频和连接。目标比例不兼容时切屏置灰。主控暂停鼠标，宿主将普通 AVCapture 重建到确切的 Quartz 显示 ID。主控真正呈现新画面后，通过有序、加密的可靠鼠标通道发送 `AURORA_DISPLAY_BARRIER`，携带切换代号和已呈现帧号。宿主校验后恢复绝对坐标移动、点击、拖拽和滚轮。宿主收到首帧只表示采集就绪。 [主控会话状态](../desktop/app/src/session/SessionDisplays.cpp) · [快照解析](../desktop/runtime/stream/qt-session/AuroraDisplayControls.h)
- Exact 捕获排除宿主系统光标，主控在切换后绘制本地指针。切换失败或确认超时会结束这次会话，并在停止采集、释放输入后回收虚拟屏。多块屏可出现在同一清单，当前会话一次采集一个目标。 [宿主实现](../desktop/upstream/sunshine-aurora/src/platform/macos/display.mm) · [Windows 和 macOS 主控实现](../desktop/upstream/moonlight-aurora)

### 被控 Windows 的扩展虚拟屏

两端主控都通过 Aurora 的已配对 HTTPS 接口 `/aurora-session-displays` 操作当前会话。Windows 宿主确认已经从可识别的输出发出视频帧后，才会允许新增或移除虚拟屏。新增会把 MttVDD 的一个待命输出作为扩展屏启用，优先使用当前串流的分辨率和帧率，并回读确认物理屏位置、主屏和模式。显示配置只在当前桌面生效。关闭标签或正常结束会话时回收该会话的输出。

Windows 新增扩展屏时保留当前采集目标。能切屏的会话通过 `canSelect` 和输出的 `selectable` 报告能力。切换时宿主按稳定的显示器标识重建采集，编码按当前协商的尺寸输出，新画面首次呈现后由主控回报帧号。宿主同时核对这个帧号和新显示器的鼠标坐标映射才恢复输入。切回物理屏后可以关闭新增的虚拟屏。 [Windows 设备与驱动](../desktop/packaging/Sunshine.md#windows-虚拟显示器)

同一串流会话最多创建五块虚拟显示器，实际数量还受被控端的可用输出限制。每次新增都有独立的请求编号。重传同一个编号会核对原请求，使用同一分辨率和刷新率的另一次新增仍会单独分配显示器。Windows 和 macOS 主控共用这一协议。

## 已配对设备的建连优化

- 让同一 Moonlight 进程验证已保存的主机证书，确认预期设备和目标应用，然后启动串流。通过进程状态区分未配对、证书变化、网络不可达和启动失败。未配对时进入首次授权流程。
- 保留当前转发租约的生命周期。账号或节点变化时取消连接，换路时释放旧租约。设备发现和首次授权继续按各自的操作使用转发。
- 分别记录点击、身份核验、选路、配对状态、宿主编码器就绪、RTSP 建连、首个视频包和首次呈现。Windows 当前的 `ready` 表示渲染器具备呈现条件。首次呈现计时从渲染端报告。按平台、网络路径、宿主冷启动和已就绪状态比较中位数与 P90。

## 会话内设置

已连接时，Windows 主程序经私有控制通道把会话内的小型命令交给当前串流进程，macOS 直接在该进程的后台线程执行这些命令。宿主仍通过已配对的 HTTPS 接口确认操作。切屏和热调画质期间，主控继续查询确认状态。旧运行时沿用独立命令进程，Windows 上的屏保图片读取优先返回原始 PNG，兼容旧式 Base64 回复。

| 操作 | 实现路径 |
| --- | --- |
| 全屏、鼠标模式、左右键互换、反向滚轮、本机静音和性能统计 | 全屏等窗口操作由当前串流进程执行。Mac 主控在 SDL 线程直接应用左右键互换和反向滚轮，更新按键映射前释放已转发的按键。Mac 鼠标模式通过计划重连更新指针采集协商。 |
| 分辨率、帧率 | 主控根据宿主能力在原媒体会话内更新采集和视频编码。支持的帧率档位为 30、60、120、144 FPS。实际帧率受采集输出和编解码能力限制。目标组合无法原地更新时，沿用当前会话的重连流程。 |
| 编码格式、HDR 和音频声道配置 | 两端主控在当前会话按新参数重协商。Mac 主控让当前串流进程正常收尾，然后使用已有路由和配对身份恢复原应用。出画后确认新设置，失败后尝试用原参数恢复。隐私状态未确认或保护开启时，暂停需要重连的设置。 |
| 切换显示器 | 支持的 Mac 宿主在现有视频参数内切换捕获目标。改变宽高比、编码格式、HDR 或帧率走上一行的会话参数流程。 |
| 采集音量 | 控制中心「声音」中的百分比作用于被控端编码前的音频采样，调节主控端听到的串流声音。使用当前已配对会话，拖动时连续应用，换路后沿用当前值。Windows 和 macOS 主控使用相同接口。 |
| 被控端静音 | Windows 在当前输出设备上应用静音，音频仍从原来的输出回采。关闭静音或结束会话时按会话的恢复设置处理。音频声道布局仍由建连协商。 |
| 视频码率 | Windows 和 macOS 主控可向支持重配置的 Windows NVENC 被控端请求即时调整，建连时独立请求 150 Mbps 的实时调整上限，起播仍用当前画质设定。宿主无法即时调整或目标超过确认上限时，由主控在当前会话发起重连。 |

已确认的画面偏好由主控端按账号、网络和被控端身份保存。初次连接时仍使用「跟随被控端」获取源画面比例，手动设置优先。按设备存储和参数校验见 [DesktopPreferences.cpp](../desktop/app/src/preferences/DesktopPreferences.cpp)。

### 同连接调整分辨率和帧率

支持热切换的现有会话通过已配对的显示器控制接口发送操作。宿主预检当前显示器的目标编码尺寸和帧率，重建视频管线时保留码率、音频、媒体连接和控制连接。主控等到新配置的画面实际呈现才确认变更和恢复鼠标，并在这些步骤完成后保存偏好。会话能力由宿主公布，旧端仍使用原有重连流程。

### 即时码率协议初稿

下文描述当前实现候选。后续版本、会话授权和合并条件见[协议设计与验收](protocol-design/README.md)。

控制请求沿当前会话选中的局域网或 Tailscale 路径发送，复用 GameStream 配对证书和转发租约。Moonlight 校验已配对的 Sunshine 证书，Sunshine 验证配对的客户端证书并将请求限定在该证书持有的唯一活动串流。修订后的端点为 `POST /aurora-video-bitrate-v2`，请求体为空。查询使用 `action=status`，设置使用 `action=set&session=<令牌>&revision=<版本>&kbps=<整数>`。

配对的 HTTPS 启动和恢复请求附带 `auroraVideoBitrateLimitKbps=150000`。RTSP 的起播预算继续决定初始编码器码率。未提供扩展的旧客户端以起播预算作为实时上限，旧宿主忽略扩展字段。

成功响应为 `status <令牌> <请求码率> <编码器码率> <协商上限> <版本>` 或同格式的 `applied`。码率单位为 kbps。版本从 0 开始，在接受变更时原子递增。Sunshine 同时只处理一个变更。`stale` 表示会话令牌或版本已过期，`busy` 表示已有变更，`expired` 表示到期前未执行，`pending` 表示驱动仍可能完成。收到非确认结果后，主控用状态查询更新当前会话值，只有匹配的 `applied` 结果才保存偏好。

`unsupported` 或经固定证书验证后的旧宿主 404 表示缺少当前版本的即时控制。编码器重建等暂时不可用状态以 `unavailable` 表示。两端继续使用同一套初始协商和实时调整的码率开销计算。

| 环节 | 代码 |
| --- | --- |
| 窗口状态、即时调整与重协商 | Windows 的 [SessionBitrate.cpp](../desktop/app/src/session/SessionBitrate.cpp) 和 [SessionVideo.cpp](../desktop/app/src/session/SessionVideo.cpp)、[macOS 控制中心](https://github.com/blowingwind05/moonlight-aurora/blob/f89e322c4b7de55fc0aaa3ccca11419e4f8a12eb/app/streaming/aurora-session-toolbar.mm) |
| 复用会话路由、验证工作进程结果 | [ControlAdapter.cpp](../desktop/app/src/adaptors/stream/control/ControlAdapter.cpp) |
| HTTPS、配对证书和请求校验 | [Moonlight HTTPS 实现](https://github.com/blowingwind05/moonlight-aurora/blob/f89e322c4b7de55fc0aaa3ccca11419e4f8a12eb/app/backend/nvhttp.cpp) |
| 活动会话校验、编码线程和 NVENC 重配置 | [Sunshine RTSP 实现](https://github.com/blowingwind05/Sunshine-aurora/blob/1d1e55da5ca5a11b9a36584f6d348f3543bf209c/src/rtsp.cpp) |
| 不重启播放进程、同窗口重协商和回复校验 | [会话测试](../desktop/app/src/session/tests/SupervisorTests.cpp)、[控制测试](../desktop/app/src/adaptors/stream/control/tests/ControlTest.cpp) |

## 串流组件裁剪

[Windows 构建](../desktop/packaging/Build-Windows-Streamer.ps1) 与 [macOS 构建](../desktop/packaging/Build-Mac-Streamer.sh) 定义 `AURORA_STREAM_RUNTIME`。该宏限制启动入口，现有目标仍编译原版 QML 资源并部署 Qt Quick 相关文件。

将 Aurora 的启动、连接状态和错误处理接入原生会话入口后，可从运行时构建清单移除原版界面源文件及 `qml.qrc`。拆除启动代码和偏好类的 QML 引用后，移除 Qt Quick/QML 链接项及部署脚本的 `-qmldir` 扫描。依据编译依赖保留网络、证书、SDL、编解码、平台窗口和实际使用的资源。

验收时检查部署依赖，并从 Aurora 正常入口测试已配对连接、首次授权、重连、取消和失败重试。覆盖 Windows 与 macOS，以及局域网和内置 Tailscale。
