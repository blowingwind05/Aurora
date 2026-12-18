# Aurora 远程桌面协议设计

本文档集定义了 Aurora 桌面端（Windows / macOS）在**身份鉴权、多路径传输、会话内实时控制（码率 / 画质 / 显示器 / 隐私 / 安全）以及运行时裁剪**上的协议边界与验收标准。

Aurora 复用了 Moonlight / Sunshine 的 GameStream 配对、RTSP 协商与媒体通道，但把「设备身份与信任」统一收口到 Tailscale，再在此之上叠加端到端 mTLS、宿主证书固定（Pinning）与会话级控制状态机。

---

## 核心心智模型：认证走 Tailscale，传输择优直连

Aurora 的网络与安全设计围绕一条铁律展开：**控制面的信任锚点与数据面的传输路径解耦，但安全强度不打折。**

```text
  [控制面 · 始终走 Tailscale]                      [数据面 · 按网络条件自动择优]
  ───────────────────────────                     ────────────────────────────
  • 校验同一账号与稳定节点 ID                       优先级：局域网 → 公网 IPv6 → Tailscale
  • 下发 32 字节宿主 TLS 证书 SHA-256 指纹           • 每条路径均强制端到端双向 TLS (mTLS)
  • 交换候选 LAN / 公网 IPv6 地址                   • 握手前先固定校验宿主叶证书指纹
  • 经 ClientProof 签发短期客户端证书授权            • 媒体流与伴生服务共用同一套零信任规则
```

- **局域网和公网 IPv6 不是免检通道**：任何直连地址在发包前都必须拿 Tailscale 通道里拿到的宿主指纹做 TLS 校验，绝不信任局域网广播或历史缓存 IP。
- **非媒体伴生服务同等待遇**：宿主机伴生服务（`HostCompanionServer`，TCP `43827`，负责剪贴板、沙箱文件传输和电源操作）与媒体通道共享同一套「Tailscale 鉴权定锚 + 择优 mTLS + 宿主证书固定」约束，不走明文 TCP，也不提供 `loopback` 信任豁免。
- **新控制接口先对齐，再合入**：凡涉及跨端状态变更的控制接口，必须写清调用者身份、所属会话边界、确认语义、并发与超时处理以及旧版本降级路径，并配齐自动化回归用例。

---

## 文档导航

| 主题 | 说明 | 文档 |
| --- | --- | --- |
| 连接与会话授权 | 零信任身份模型、`ClientProof` 短期授权、多路径自动选路与故障切换、伴生服务安全边界 | [connection.md](connection.md) |
| 即时码率与实时画质 | 独立 150 Mbps 热调上限、码率控制协议、活动播放控制通道、同连接热切分辨率与帧率（30/60/120/144 FPS） | [live-bitrate.md](live-bitrate.md) |
| 会话安全与隐私控制 | `SessionControlCore` 跨端状态机、会话静音/音量/锁屏协议、45 秒断线续接、UIAccess 隐私遮罩宽限恢复与受保护服务强约束 | [session-safety.md](session-safety.md) |
| 内置运行时裁剪与进程模型 | Moonlight / Sunshine 裁剪清单、私有控制通道、64 KiB 脱敏 `stderr` 诊断尾缓冲、直连冷启动优化 | [runtime.md](runtime.md) |
| 协议验收与测试矩阵 | 自动化测试覆盖（Windows Qt5/Qt6、macOS CI 与 Cocoa 套件）、设计门禁追踪、待补两机真机清单 | [verification.md](verification.md) |

相关参考文档：
- [串流运行时开发](../streaming.md)
- [独立串流窗口视觉规范](../visual-design/stream-session.md)
- [上游引擎源码与构建入口](../../desktop/upstream/README.md)
- [运行时子程序入口](../../desktop/runtime/README.md)
- [宿主机伴生服务线协议（`AURORA/AGENT/1`）](companion.md)

---

## 组件边界与职责

| 组件 | 核心职责 | 主要实现入口 |
| --- | --- | --- |
| **Aurora 桌面主控** | 设备身份与选路决策、会话窗口与播放子进程监督、展示被控端确认后的状态、按设备持久化偏好。 | [NativeDesktopSessions.cpp](../../desktop/app/src/desktop/NativeDesktopSessions.cpp) · [SessionSupervisor.cpp](../../desktop/app/src/session/SessionSupervisor.cpp) |
| **SessionControlCore** | Windows 与 macOS 共用的会话内控制状态机（码率、显示/热画质、隐私、安全与采集音量）。 | [SessionControlCore.h](../../desktop/runtime/stream/session-control/SessionControlCore.h) |
| **AuroraStream（Moonlight）** | 基于固定证书指纹和客户端私钥完成 mTLS 建连、RTSP 协商、音视频播放及会话内控制通道复用。 | [nvhttp.cpp](../../desktop/upstream/moonlight-aurora/app/backend/nvhttp.cpp) · [配对实现](https://github.com/blowingwind05/moonlight-aurora/blob/639e79c997beda47126763f3785c14a2ef9a44a6/app/backend/nvpairingmanager.cpp) |
| **AuroraHost（Sunshine）** | 校验客户端 mTLS 证书与活动会话所有权，执行编码器热调、显示管线重建、隐私遮罩与会话收尾。 | [aurora_session_safety.h](../../desktop/upstream/sunshine-aurora/src/aurora_session_safety.h) · [VideoBitrateControl.h](../../desktop/runtime/host/VideoBitrateControl.h) |
| **HostCompanionServer** | 运行在宿主生命周期内的非媒体伴生服务（TCP `43827`），复用宿主 TLS 证书与配对客户端列表。 | [HostCompanionServer.cpp](../../desktop/app/src/adaptors/host/companion/HostCompanionServer.cpp) |
| **AuroraTailnet（Tailscale）** | 提供同账号节点认证通道、直连节点可达性及内置端口中继租约（透传 GameStream 与伴生端口）。 | [relay.go](../../shared/tailnet/relay.go) · [auxiliary.go](../../shared/tailnet/auxiliary.go) |
