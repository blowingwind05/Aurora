# 内置运行时裁剪与进程控制模型

[协议总览](README.md) · [连接与会话授权](connection.md) · [会话安全与隐私保护](session-safety.md) · [协议验收](verification.md)

Aurora 的运行时分工非常明确：**桌面壳程序负责设备身份、选路、自动配对、会话生命周期与统一 UI；内置的 Moonlight（`AuroraStream`）与 Sunshine（`AuroraHost`）专注做好 mTLS、RTSP、编解码与输入采集。**

本篇说明上游引擎的裁剪边界、跨平台共享控制层、活动播放进程控制通道，以及子进程诊断日志的安全收敛机制。

---

## 一、上游构建裁剪清单

凡已被 Aurora 接管的上游界面、发现和网络插件均从发布构建中裁除，既缩小包体积，也消除额外的后台端口与联网探测：

| 组件 | 从 Aurora 发布构建移除 | 保留并复用 |
| --- | --- | --- |
| **Moonlight（`AuroraStream`）** | 原版主窗口与设备/应用列表模型、原版设置页资源与 `qml.qrc`、图形化配对界面、上游更新检查、客户端 mDNS 发现、Discord 集成，以及联网拉取上游兼容数据库（改用本地兼容判定）。 | 已配对的 `list` / `route-probe`、后台首次配对与 `ClientProof` 签名、RTSP/音视频解码与 SDL 渲染、会话内私有控制通道，以及 Aurora 自研连接页与控制中心。 |
| **Sunshine（`AuroraHost`）** | UPnP 后台启动任务、相关源文件与 `miniupnpc` 链接依赖。 | Aurora 本地管理 API、局域网服务发布、GameStream mTLS 校验、RTSP/编解码与输入后端、显示/隐私/安全扩展接口。 |

裁剪入口：[Moonlight 构建裁剪](https://github.com/blowingwind05/moonlight-aurora/blob/639e79c997beda47126763f3785c14a2ef9a44a6/app/backend/computermanager.cpp) · [Moonlight 发现裁剪](https://github.com/blowingwind05/moonlight-aurora/blob/639e79c997beda47126763f3785c14a2ef9a44a6/moonlight-qt.pro) · [Sunshine UPnP 裁剪](https://github.com/blowingwind05/Sunshine-aurora/blob/c6a2b19e8cc1ff1fd909971721b8edbea1d985c6/cmake/dependencies/common.cmake)

---

## 二、进程入口、共享控制核与依赖布局

### 1. 第一方入口与静态库封装

`AuroraStream` 和 `AuroraHost` 均由 Aurora 仓内的第一方 `main` 驱动，分别链接私有静态库 `AuroraMoonlightEngine` 与 `aurora_sunshine_engine`（上游 `main()` 不进入构建目标）。两平台共用同一套启动输入契约与退出码，仅将窗口嵌入、停止事件与系统权限留在各自平台适配层。详见 [运行时源码说明](../../desktop/runtime/README.md)。

- **Qt 运行时共享**：Aurora 桌面主程序与 `AuroraStream` 共用同一份 Qt 部署（macOS 与 Windows CI 均基于 Qt 6.6.3，本地支持 Qt5/Qt6 回归）。
- **工具链边界**：Windows 上 `AuroraStream` 与桌面端走 MSVC，而 `AuroraHost`（Sunshine）仍使用 MSYS2 UCRT64 构建，两者按稳定进程协议与本地管理接口解耦。

### 2. 跨平台共享的 `SessionControlCore`

过去 Windows（桌面主进程监管）和 macOS（`AuroraStream` 进程内托管控制中心）各自维护一套会话状态逻辑。现在两者统一复用 [desktop/runtime/stream/session-control/](../../desktop/runtime/stream/session-control/SessionControlCore.h) 中的 **`SessionControlCore`**：

- 内含四大子控制器：`BitrateSessionController`、`DisplaySessionController`、`PrivacySessionController`、`SafetySessionController`。
- 通过抽象传输接口 `SessionControlTransport` 屏蔽平台差异：Windows 侧由 `SessionSupervisor` 驱动，macOS 侧由 `aurora-session-toolbar.mm` 驱动。
- 保证双端在退避轮询、并发互斥、Display Barrier 握手、输入释放确认以及设备偏好回写上完全同源。

---

## 三、活动播放控制通道与脱敏诊断尾缓冲

### 1. 活动播放进程控制通道（免按请求冷启进程）

早期 Windows 在会话内查询隐私、拖动码率或切换显示器时，每次请求都要冷启动一个短命的 `AuroraStream` 子进程，既引入进程创建开销，又增加了并发管理复杂度。

现在播放期间已切换为**常驻通道复用**：

- **Windows 私有通道（`aurora-control/1`）**：活跃播放进程启动后上报 `aurora-control/1,ready`。此后，会话内高频控制操作（隐私查询/开关、码率查询/设置、显示器与热画质控制、安全状态与采集音量；主动停流时的 `finish` 仍独立收尾）全部通过 `ControlAdapter` 经父子进程管道发送 `aurora-control/1,request\t...` / 接收 `aurora-control/1,result\t...`。
  - 通道设置硬性边界：单条请求上限 **512 字节**、单条原始响应上限 **8194 字节**、最大在途并发 **5 个请求**（[AuroraStreamSessionProtocol.h](../../desktop/runtime/stream/AuroraStreamSessionProtocol.h)）。
  - 仍保留对旧版播放运行时的兼容回退：未宣告 `aurora-control/1,ready` 时自动退回独立控制子进程。
- **macOS 进程内直发**：会话控制本身位于播放进程内，由后台线程直接复用当前会话的固定证书目标执行配对 HTTPS 请求。
- **Windows 屏保素材读取**：优先传输原始 PNG 字节流（兼容旧式 Base64 响应），避免大图编解码开销。

实现入口：[ControlAdapter.cpp](../../desktop/app/src/adaptors/stream/control/ControlAdapter.cpp) · [SessionControl.cpp](../../desktop/app/src/session/SessionControl.cpp)

### 2. 子进程 `stderr` 脱敏诊断尾缓冲（64 KiB）

为了在生产环境控制失败、输入释放未确认或播放异常退出时保留有效现场，同时杜绝日志泄露敏感凭据，`StreamProcess`（[StreamProcess.cpp](../../desktop/app/src/adaptors/stream/StreamProcess.cpp)）引入了受限的诊断采集机制：

- **持续排空防阻塞**：按行实时读取子进程 `stderr`，防止管道写满反压导致播放器卡死。
- **64 KiB 环形尾缓冲**：只保留最近 **64 KiB**（`DiagnosticTailLimit = 64 * 1024`）的诊断尾部；单行超出缓冲上限时直接整行丢弃并替换为 `[oversized stderr line omitted]`，避免截断半截凭据绕过脱敏。
- **入库前强脱敏**：每行写入环形缓冲前均执行正则清洗，自动抹除：
  - PEM 私钥块（`-----BEGIN ... PRIVATE KEY-----` 至 `END`）；
  - 常见凭据键值对（`password`、`secret`、`token`、`api_key`、`private_key`、`authorization`、`cookie`、`rikey`、`rikeyid` 等）；
  - URL 用户信息（`://user:pass@`）与查询参数（`?key=val`）；
  - 长度 ≥ 32 位的十六进制字符串（覆盖会话令牌、证书摘要与随机密钥）。
- **按需落盘**：仅在控制失败、异常结果或显示输入释放未确认（`releaseUnconfirmed`）等异常路径，通过 `aurora.stream.diagnostics` 日志类别输出脱敏尾部；正常流程保持静默。
- **Windows 进程生命周期绑定**：Windows 侧将子进程在创建瞬间即纳入带 `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` 的 Job Object，主进程崩溃时自动清理子进程，不留孤儿播放进程。

---

## 四、已配对直连的冷启动路径优化

当 Aurora 已持有目标的 UUID、精确端点与固定证书指纹时：

- **裁剪无用探测**：内置 Moonlight 直接向选定端点发起固定证书的 HTTPS `serverinfo`，一次核对 UUID、证书指纹与配对状态；彻底省去原版 Moonlight 的局域网唤醒/广播发现、明文 HTTP 首探、5 秒重试与公网连通性测试。
- **失败清晰归因**：证书变化、未配对、网络不可达与启动失败按明确状态交还 Aurora 建连状态机处置；首次授权走 `ClientProof` 或回退到后台 PIN 配对。
- **进一步演进方向**：当前桌面端仍先通过 `list` 复核配对再拉起播放进程；后续可将核验与起播合并为单一播放进程，并完整覆盖证书轮换、未配对、租约撤销与中途取消。

实现入口：[StreamCommand.cpp](../../desktop/app/src/adaptors/stream/StreamCommand.cpp) · [NativeDesktopSessions.cpp](../../desktop/app/src/desktop/NativeDesktopSessions.cpp) · [PairingClient.cpp](../../desktop/app/src/pairing/client/PairingClient.cpp)

---

## 五、运行时裁剪验收要点

1. **产物纯净度**：内置 Moonlight 不含原版 `qml.qrc`、客户端 mDNS 与 Discord 依赖；内置 Sunshine 在无 `miniupnpc` 工具链下可正常配置与编译；运行时可执行文件通过 `--aurora-runtime-info` 自检。
2. **回环协议合规**：用本地合成宿主验证固定证书与 UUID 校验后仅向指定端点发送 HTTPS 请求，覆盖证书变化、未配对、UUID 错误以及局域网/中继端口映射。
3. **关键路径时延基线**：按「局域网 / 系统 Tailscale / 内置 Tailscale」与「宿主冷启动 / 已就绪」分组，实测并对比从点击连接到配对复核完成、RTSP 建立及首帧呈现的 P50 与 P90 耗时。
