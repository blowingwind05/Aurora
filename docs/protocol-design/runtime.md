# 内置运行时与进程控制

[协议总览](README.md) · [连接与会话授权](connection.md) · [会话安全与隐私保护](session-safety.md) · [协议一致性](verification.md) · [桌面接口](desktop-runtime.md)

## 进程边界

`AuroraStream` 和 `AuroraHost` 均由 Aurora 仓内的第一方 `main` 驱动，分别链接私有静态库 `AuroraMoonlightEngine` 与 `aurora_sunshine_engine`（上游 `main()` 不进入构建目标）。两平台共用同一套启动输入契约与退出码，仅将窗口嵌入、停止事件与系统权限留在各自平台适配层。详见 [运行时源码说明](../../desktop/runtime/README.md)。

桌面主程序管理设备身份、选路、配对和会话生命周期。播放与被控进程的职责如下。

| 组件 | 从 Aurora 发布构建移除 | 保留并复用 |
| --- | --- | --- |
| **Moonlight（`AuroraStream`）** | 原版主窗口与设备/应用列表模型、原版设置页资源与 `qml.qrc`、图形化配对界面、上游更新检查、客户端 mDNS 发现、Discord 集成，以及联网拉取上游兼容数据库（改用本地兼容判定）。 | 已配对的 `list` / `route-probe`、后台首次配对与 `ClientProof` 签名、RTSP/音视频解码与 SDL 渲染、会话内私有控制通道，以及 Aurora 自研连接页与控制中心。 |
| **Sunshine（`AuroraHost`）** | UPnP 后台启动任务、相关源文件与 `miniupnpc` 链接依赖。 | Aurora 本地管理 API、局域网服务发布、GameStream mTLS 校验、RTSP/编解码与输入后端、显示/隐私/安全扩展接口。 |

Windows 的 `SessionSupervisor` 和 macOS 播放进程内的工具栏共用 [SessionControlCore](../../desktop/runtime/stream/session-control/SessionControlCore.h)。`SessionControlTransport` 负责平台传输，`BitrateSessionController`、`DisplaySessionController`、`PrivacySessionController` 和 `SafetySessionController` 分别管理码率、显示、隐私保护和会话安全。

## 播放生命周期

[进程协议](../../desktop/runtime/stream/AuroraStreamSessionProtocol.h)定义播放状态与退出原因。播放进程通过 `aurora-playback/1,ready` 和 `aurora-playback/1,ending` 标记播放就绪和结束。`pinned-control` 表示支持固定证书控制，独立于控制管道的就绪信号。

换路请求为 `aurora-route-switch/1,stop`，播放进程通过 `aurora-playback/1,switch-ready` 或 `aurora-playback/1,switch-denied` 报告交接结果。退出码 `45` 表示授权过期，`76` 表示传输丢失，`77` 表示换路退出。

- **Windows 进程生命周期绑定**：Windows 侧将子进程在创建瞬间即纳入带 `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` 的 Job Object，主进程崩溃时自动清理子进程，不留孤儿播放进程。

## 画面与输入

「跟随被控端」采用宿主上报的采集尺寸。固定分辨率档位以目标高度和远端显示器的宽高比计算视频宽度，协商时对齐到编码器支持的偶数尺寸。单独调整帧率时保留当前画幅。

启动或恢复串流时，双方通过已配对的 HTTPS 请求协商指针渲染方式。采集端确认画面不含系统指针时，主控在视频区域内绘制指针。其他情况下使用视频中的指针，避免显示两个光标。

切屏或热切视频格式期间，播放端暂停输入捕获。切屏后的新画面呈现时，主控通过有序控制通道向宿主发送带切换代号和帧号的 `AURORA_DISPLAY_BARRIER`。恢复本地输入时，[显示控制器](../../desktop/runtime/stream/session-control/DisplaySessionController.cpp) 向播放端发送 `DisplayRelease`，按 `DisplayReleased` 或 `DisplayReleaseDenied` 处理结果。回执超时走失败处理。

## 活动播放控制通道

Windows 播放进程声明 `aurora-control/1,ready` 后，主程序通过父子进程管道提交码率、显示器、隐私、安全与采集音量请求。以下各字段用制表符分隔，每条消息以换行结束。

```text
aurora-control/1,request<TAB>uuid<TAB>argument[<TAB>argument...]
aurora-control/1,result<TAB>uuid<TAB>exitCode<TAB>base64
```

- 请求标识为不带花括号的 UUID。参数非空，字符范围为 ASCII `!` 至 `~`。请求在换行前最多 512 字节，最多同时处理 5 个请求。
- 回复按 UUID 关联。退出码使用 0–255 的规范十进制表示，输出使用规范 Base64。显示器快照最多 32 KiB，原始输出最多 32770 字节，编码后的响应行最多 43792 字节。
- 未声明控制通道时使用独立控制进程。主动结束会话的 `finish` 独立收尾。Windows 屏保素材读取支持原始 PNG 和 Base64 两种返回格式。
- macOS 播放进程在后台线程向当前已验证端点发送配对 HTTPS 请求。

实现入口：[ControlAdapter.cpp](../../desktop/app/src/session/control/ControlAdapter.cpp) · [SessionControl.cpp](../../desktop/app/src/session/SessionControl.cpp) · [SessionSupervisor.cpp](../../desktop/app/src/session/SessionSupervisor.cpp)

## 子进程诊断边界

[StreamProcess](../../desktop/app/src/session/StreamProcess.cpp) 持续排空 `stderr`，仅保留最近 64 KiB。超长行整行替换为 `[oversized stderr line omitted]`。写入缓冲前清除 PEM 私钥、凭据键值、URL 用户信息与查询参数，以及长度至少 32 位的十六进制串。控制失败、异常退出或输入释放未确认时只能输出脱敏内容。

## 已配对端点

主控持有主机 UUID、精确端点和固定证书指纹时，播放运行时向该端点发送 HTTPS `serverinfo`，核对 UUID、证书和配对状态。证书变化、未配对、不可达与启动失败分别返回给连接状态机。首次授权使用 `ClientProof` 或后台 PIN 配对。

实现入口：[StreamCommand.cpp](../../desktop/app/src/session/StreamCommand.cpp) · [NativeDesktopSessions.cpp](../../desktop/app/src/desktop/NativeDesktopSessions.cpp) · [PairingClient.cpp](../../desktop/app/src/pairing/client/PairingClient.cpp)
