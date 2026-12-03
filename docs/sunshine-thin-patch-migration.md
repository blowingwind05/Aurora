# Sunshine 极薄补丁演进与 `AuroraAgent` 解耦迁移指南

## 1. 背景与技术路线重构动因

在早期 Aurora Desktop 分支中，`desktop/upstream/sunshine-aurora` 累积了 **+9,031 / -140 行（横跨 41 个文件）** 的侵入式改动，大量非媒体能力（桌面壁纸抓取、隐私屏保窗口、电源控制、多屏枚举等）直接耦合进 `src/nvhttp.cpp` 与采集线程。这导致跟进上游 LizardByte/Sunshine 的新特性（如 **AV1 10-bit**、**YUV 4:4:4 原生桌面真彩**、**Vulkan/WGC 低延迟管线**、**macOS ScreenCaptureKit 增强**）时面临极高的合并冲突成本。

相比之下，`moonlight-common-c-aurora` 仅改动 **+91 / -6 行（6 个文件）**，证明底层串流协议完全可以通过极薄补丁维持 100% 上游兼容。

因此，Aurora 确立 **「超薄媒体面补丁 (<300 行) + 独立伴生守护进程 (`AuroraAgent`)」** 的双平面架构：

```
┌─────────────────────────────────────────────────────────────────────────┐
│                        Aurora Host (Windows / macOS / Linux)            │
│                                                                         │
│  ┌───────────────────────────────────┐  ┌─────────────────────────────┐ │
│  │  Upstream Sunshine + Thin Patch   │  │   AuroraAgent Sidecar (Go)  │ │
│  │        (< 300 LOC total)          │  │  (`agent/` · TCP 43827)     │ │
│  │ ───────────────────────────────── │  │ ─────────────────────────── │ │
│  │ • GPU 零拷贝采集 (DXGI/WGC/SCK)   │  │ • `system.capabilities`     │ │
│  │ • 硬编码 (AV1/HEVC/H.264/4:4:4)   │  │ • `system.power` 电源控制   │ │
│  │ • Opus 低延迟音频 & 多点触控/笔   │  │ • `terminal.*` 持久远程终端 │ │
│  │ • 保留薄钩子 1: Display Barrier   │  │ • `fs.*` 沙盒文件快传       │ │
│  │ • 保留薄钩子 2: 实时动态码率调节  │  │ • `clipboard.*` 双向剪贴板  │ │
│  │ • 保留薄钩子 3: 无光标/虚拟屏钩子 │  │ • 壁纸缓存与隐私遮罩窗口    │ │
│  └─────────────────┬─────────────────┘  └──────────────┬──────────────┘ │
└────────────────────┼───────────────────────────────────┼────────────────┘
                     │ RTP / ENet / mTLS                 │ JSON-RPC 2.0 (`AURORA/AGENT/1`)
                     ▼                                   ▼
        ┌──────────────────────────────────────────────────────────┐
        │   Aurora Mobile (Alpha · Android Compose / iOS SwiftUI)  │
        │   Shared C17 (`moonlight-common-c` + `aurora_core`)      │
        │   Shared Go (`mobile/tailnet` Userspace WireGuard Mesh)  │
        └──────────────────────────────────────────────────────────┘
```

---

## 2. 职责边界与逐项迁移映射表

### 2.1 必须保留在 Sunshine 媒体管线内的极薄补丁（合计目标 `< 260` 行）

只有**强依赖编码器帧生命周期或采集表面句柄**的能力才允许留在 Sunshine 内部：

| 补丁点 | 涉及上游文件 | 预估行数 | 保留原因（为何不能放到外部进程） |
| :--- | :--- | :---: | :--- |
| **1. `AURORA_DISPLAY_BARRIER` 无撕裂切屏屏障** | `src/stream.cpp`, `src/video.cpp` | ~75 行 | 必须在编码器切出新显示器首帧 IDR 并收到客户端加密控制流确认 (`0x41554453 "AUDS"`) 后，才能释放旧帧状态并解除隐私遮罩，消除切屏黑闪与旧画面泄露。 |
| **2. `/aurora-video-bitrate-v2` 实时码率热调节** | `src/nvhttp.cpp`, `src/video.cpp` | ~65 行 | 需要在不断开 RTSP/RTP 会话的前提下直接重配 NVENC / AMF / QSV / VideoToolbox 的 `averageBitrate` 与 VBV 缓冲区并按需插入 IDR。 |
| **3. 无光标采集开关 (`cursorless capture`)** | `src/platform/windows/display_base.cpp`, `src/platform/macos/av_video.m` | ~45 行 | 客户端触控板模式使用本地 120Hz 预测光标渲染时，需在 DXGI/WGC/ScreenCaptureKit 采集参数中关闭宿主硬件光标合成，消除“双鼠标残影”。 |
| **4. 虚拟显示器输出绑定句柄** | `src/video.cpp` | ~55 行 | 当 `AuroraAgent` 调用虚拟显示器驱动（如 IddSampleDriver / VirtualDisplay）创建匹配手机屏幕比例的扩展屏后，Sunshine 只需按指定 `output_name` 绑定采集目标。 |

### 2.2 从 `sunshine-aurora` 剥离并下沉至 `AuroraAgent` (`agent/`) 的模块（削减 `> 8,700` 行分叉代码）

| 原 `sunshine-aurora` 侵入实现 | 现 `AuroraAgent` (`AURORA/AGENT/1`) 替代方案 | 收益 |
| :--- | :--- | :--- |
| `nvhttp.cpp` `/aurora-power` 及平台关机/锁屏实现 | `agent/system.go` (`system.power`: `lock` / `sleep` / `restart` / `shutdown`) | 零侵入 `nvhttp.cpp`；即使 Sunshine 未启动串流也可管理主机电源。 |
| `nvhttp.cpp` `/aurora-wallpaper` 桌面壁纸读取与缓存 | `AuroraAgent` 壁纸与外观服务 | 避免在 Sunshine HTTPS 线程内链接 GDI+/Shell/AppKit 图像编码库。 |
| `aurora_privacy_shield.*` (~2,400 行跨平台遮罩窗口与 PNG 持久化) | 独立伴生进程渲染置顶遮罩窗口，通过本地 IPC 与 `AURORA_DISPLAY_BARRIER` 联动 | 彻底解除 Sunshine 对 GUI 窗口消息循环与 PNG 解码器的耦合。 |
| 旧版无远程终端能力（需先开视频流再点开 CMD） | `agent/terminal.go` (`terminal.create/list/write/read/resize/close` + 256KB 环形重连缓冲) | 对标并超越 UU 远程 macOS `tmux` 终端：弱网免视频流即可秒开 PowerShell / zsh，断线重连不丢上下文。 |
| 旧版无文件传输与双向剪贴板能力 | `agent/files.go` (`fs.list/upload/download` 沙盒防穿越 + SHA-256 校验) 与 `agent/clipboard.go` | 补齐生产力核心闭环，严格限制在 `~/Downloads/AuroraShare` 安全沙盒内并拦截符号链接与 NTFS ADS 逃逸。 |
| 客户端硬编码端口与无通用端口映射 | `mobile/tailnet/port_forward.go` (`127.0.0.1:<localPort> -> <peer>:<remotePort>`) | 零系统 VPN 权限即可在手机浏览器安全访问远端 Vite、Jupyter、SSH、Ollama 等内网服务。 |

---

## 3. `moonlight-common-c` 极薄补丁维持策略

`desktop/upstream/moonlight-aurora/moonlight-common-c/moonlight-common-c` 当前仅包含两处轻量扩展，由桌面端与移动端 (`mobile/core`) 100% 共享：

1. **`auroraRelayBasePort` (`Limelight.h`, `Connection.c`, `RtspConnection.c`, `ControlStream.c`, `VideoStream.c`, `AudioStream.c`)**：允许 `mobile/tailnet` 在用户态打开单组本地回环中继端口簇，透明承载 RTSP/Video/Audio/Control，无需系统级 `VpnService` / `NEPacketTunnelProvider`。
2. **`LiSendAuroraDisplayBarrier(uint32_t generation, uint32_t firstFrameIndex)` (`ControlStream.c`)**：复用 Moonlight 现有 AES-128-GCM 加密 ENet 控制通道发送 12 字节屏障帧，零额外端口、零明文侧信道。

后续升级上游 `moonlight-common-c` 时，只需对上述 6 个文件执行 `git rebase upstream/master`，预计每次升级维护工作量不超过 15 分钟。
