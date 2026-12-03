# Aurora 移动端（Android & iOS · Alpha）全栈解耦架构说明书

> **版本**：v0.8.0（移动端 Alpha 开发阶段，与桌面端基线对齐） · **定位**：全场景主控端（Android 8.0+ / iOS 16.0+） · **架构范式**：超薄媒体面 (`moonlight-common-c` + `Sunshine`) × 独立控制生产力面 (`AuroraAgent`) × 零权限组网 (`Tailscale tsnet`)

[Sunshine 极薄补丁演进与迁移指南](sunshine-thin-patch-migration.md) · [`AuroraAgent` 协议契约 (`AURORA/AGENT/1`)](../agent/SPEC.md) · [手机端基础视觉规范](visual-design/mobile.md) · [连接与会话授权协议](protocol-design/connection.md)

---

## 1. 架构重构洞察：汲取商业竞品与开源生态双重精华

在对网易 UU 远程（Windows / macOS `4.49.1` / Android `4.49.0`）进行全平台二进制逆向工程，并复盘 Aurora 早期重度分叉路线（`sunshine-aurora` `+9,031` 行、`moonlight-aurora` `+6,733` 行）后，Aurora 移动端确立了三大核心架构准则：

1. **媒体面与控制面彻底解耦**：
   - **媒体面（Media Plane）** 100% 复用上游 **`moonlight-common-c`**（仅保留 `+91/-6` 行极薄补丁）与 **Sunshine 硬件编码管线**，零成本继承开源社区持续演进的 **AV1 10-bit**、**YUV 4:4:4 原生桌面真彩**、**HDR10**、**60~144Hz ProMotion 高刷**、**Opus 多声道低延迟音频**、**10 点原生多点触控 (`LiSendTouchEvent`)** 与 **压感倾斜手写笔 (`LiSendPenEvent`)**。
   - **控制与生产力面（Control & Productivity Plane）** 剥离为独立跨平台守护进程 **`AuroraAgent` (`agent/` · TCP `43827` · `AURORA/AGENT/1` JSON-RPC 2.0)**，原生承载**持久远程终端（断线重连保留上下文，对标 UU 远程 macOS `tmux`）**、**沙盒文件直传（SHA-256 校验）**、**跨端双向剪贴板**与**电源/显示器管理**，使 Sunshine 补丁收敛在 `< 300` 行以内。
2. **双端纯原生 UI + 跨平台下沉 C17/Go 双核**：
   - 摒弃跨平台自绘 UI 带来的额外纹理拷贝与滚动阻尼违和感，Android 采用 **Kotlin + Jetpack Compose + `SurfaceView` HWC 硬件叠加层**，iOS 采用 **Swift + SwiftUI + `VideoToolbox` `AVSampleBufferDisplayLayer`**。
   - 底层共享 **C17 核心 (`mobile/core`: `moonlight-common-c` + `enet` + 自包含 NIST AES-128-GCM/CBC + 弹道触控与 `vkplan` 轮盘引擎)** 与 **Go 核心 (`mobile/tailnet` 进程内用户态 WireGuard 组网 + 本地 `127.0.0.1` 端口映射引擎)**，**零 `VpnService` / `NEPacketTunnelProvider` 系统权限**，零 OpenSSL 15MB 包体膨胀。
3. **体验升级：从静态侧边栏迈向「零黑边全屏 + 灵动悬浮胶囊 HUD + 四态输入」**：
   - 串流态取消固定占屏的 `64dp` 右侧黑边栏，改为**可自由拖拽半透明灵动悬浮胶囊 (`Floating Edge Capsule HUD`)**，最大化手机屏幕有效可视面积。
   - 针对办公、绘画、3A 游戏与极客运维四大场景，提供 **触控板（含底部修饰键胶囊栏）**、**多点直触/手写笔（S-Pen / Apple Pencil 压感倾斜）**、**开放 JSON 虚拟键鼠轮盘 (`vkplan` 支持 WASD 外推疾跑锁、画布拖拽编辑与免登录剪贴板分享)**、**虚拟手柄（双摇杆 + 线性扳机 + 100Hz 陀螺仪体感）** 四态无缝切换，并内置 **Windows / macOS / 极客终端** 可停靠扩展软键盘。

---

## 2. Aurora 移动端全栈拓扑图

```mermaid
flowchart TB
    subgraph MobileUI["L1 · 双端原生 UI 与交互体验层"]
        direction LR
        AndroidApp["Android 客户端 (Alpha · Kotlin + Jetpack Compose)<br/>灵动悬浮胶囊 HUD · 四态输入 · 扩展软键盘<br/>远程终端 · 127.0.0.1 端口映射 · 文件/剪贴板中心"]
        iOSApp["iOS / iPadOS 客户端 (Alpha · Swift + SwiftUI)<br/>ProMotion 120Hz · Apple Pencil 压感倾斜<br/>远程终端 · Safari 本地端口映射 · 文件/剪贴板中心"]
    end

    subgraph MediaEngine["L2 · 超低延迟硬件音视频与外设管线"]
        direction LR
        AndroidMedia["Android MediaEngine<br/>MediaCodec (AV1/HEVC/H.264/HDR10/4:4:4)<br/>内置 Opus 硬解 + Low-Latency AudioTrack<br/>VibrationEffect 震动 + SensorManager 陀螺仪"]
        iOSMedia["Apple StreamEngine<br/>VideoToolbox + AVSampleBufferDisplayLayer<br/>AVAudioEngine + CoreHaptics + CoreMotion 100Hz"]
    end

    subgraph SharedCore["L3 · 跨平台下沉双核 (C17 + Go)"]
        direction LR
        C17Core["mobile/core (纯 C17 静态库)<br/>moonlight-common-c-aurora + enet<br/>自研零依赖 AES-128-GCM (12/16B IV) & CBC<br/>AURORA/PRESENCE/1 · ClientProof · WOL · vkplan 轮盘"]
        GoTailnet["mobile/tailnet (进程内 Go tsnet)<br/>免 VPN 权限用户态 WireGuard 隧道<br/>多账户热切换 · 串流端口簇中继<br/>port-forward-* 本地 127.0.0.1 安全端口映射"]
    end

    subgraph HostSide["L4 · 被控端解耦双服务 (Windows / macOS / Linux)"]
        direction LR
        SunshineHost["Upstream Sunshine + 极薄补丁 (<300 LOC)<br/>GPU 零拷贝采集 · NVENC/AMF/QSV/VT 硬编码<br/>AURORA_DISPLAY_BARRIER 无撕裂切屏 · 实时调码率"]
        AgentDaemon["AuroraAgent 伴生守护进程 (agent/ · Go · TCP 43827)<br/>AURORA/AGENT/1 JSON-RPC 2.0<br/>持久远程终端 · 沙盒文件直传 · 双向剪贴板 · 电源控制"]
    end

    AndroidApp --> AndroidMedia
    iOSApp --> iOSMedia
    AndroidMedia --> C17Core
    iOSMedia --> C17Core
    AndroidApp --> GoTailnet
    iOSApp --> GoTailnet
    C17Core == "RTP / ENet / RTSP (直连或经 Tailnet)" ==> SunshineHost
    GoTailnet == "AURORA/AGENT/1 (TCP 43827 加密隧道)" ==> AgentDaemon
```

---

## 3. 关键技术亮点

### 3.1 零 OpenSSL 依赖的 `moonlight-common-c` 原生集成 (`mobile/core`)
- 直接链接 `desktop/upstream/moonlight-aurora/moonlight-common-c/moonlight-common-c` 与 `enet`，无需在 Kotlin/Swift 重写复杂的 RTP FEC Reed-Solomon 纠错、RTSP SDP 协商与 ENet 可靠控制流。
- 在 [`aurora_platform_crypto.c`](../mobile/core/src/aurora_platform_crypto.c) 中实现符合 NIST SP 800-38A / SP 800-38D 标准测试向量的自包含 **AES-128-GCM（同时支持 RTSP/Video/Control 的 12 字节 IV 与 InputStream 的 16 字节 IV）**、**AES-128-CBC (PKCS#7)** 与系统级 CSPRNG（`BCryptGenRandom` / `arc4random_buf` / `/dev/urandom`），为移动端省去约 15MB 的 OpenSSL 动态库体积。

### 3.2 `AuroraAgent` 伴生生产力守护进程 (`agent/`)
- **持久终端 (`terminal.*`)**：维护独立于视频流的后台 Shell 会话（PowerShell / cmd / zsh / bash）与 **256KB 环形重连输出缓冲 (`offset` 增量拉取)**，手机切后台或网络切换重连后完整恢复上下文。
- **零公网暴露端口映射 (`mobile/tailnet/port_forward.go`)**：将远端主机的内网开发端口（如 `:5173` Vite、`:8888` JupyterLab、`:3000` Ollama WebUI、`:22` SSH）通过用户态 `tsnet` 安全映射至手机本地 `127.0.0.1:<localPort>`，同一公共 Wi-Fi 下的第三方设备无法扫描或访问。
- **沙盒文件快传与双向剪贴板 (`fs.*` & `clipboard.*`)**：默认锚定 `~/Downloads/AuroraShare`，严格校验规范化路径，拒绝 `..` 目录穿越、符号链接逃逸与 Windows NTFS ADS 备用数据流，并对传输块执行 SHA-256 完整性校验。

### 3.3 开放式 JSON `vkplan` 键鼠轮盘与多系统扩展软键盘
- 内置 [`default_vk_plans.json`](../mobile/android/app/src/main/assets/vkplan/default_vk_plans.json)（FPS 战术竞技、ARPG/MOBA、Blender/CAD 创意单手盘）与 [`aurora_keyboards.json`](../mobile/android/app/src/main/assets/keyboard/aurora_keyboards.json)（Windows 全功能键、macOS `⌘/⌥` 快捷键、极客终端 `Ctrl+C` / `tmux ^B` 符号行）。
- 支持画布内实时拖拽微调键位坐标，并可一键将自定义 `vkplan` JSON 导出至剪贴板分享或导入，无需强制绑定中心化云端账号。

---

## 4. 代码仓库结构总览

```text
Aurora/
├── agent/                                  # 跨平台 AuroraAgent 伴生控制与生产力守护进程 (Go)
│   ├── SPEC.md                             # AURORA/AGENT/1 JSON-RPC 2.0 协议契约
│   ├── server.go / protocol.go             # TCP 43827 帧解析、Token/证书指纹鉴权与并发分发
│   ├── terminal.go / process_*.go          # 持久终端会话管理与 256KB 环形重连缓冲
│   ├── files.go / clipboard.go / system.go # 沙盒文件传输、跨平台剪贴板与电源控制
│   ├── agent_test.go                       # 鉴权、终端重连、防路径穿越与并发回归单测
│   └── cmd/aurora-agent/main.go            # 独立守护进程 CLI 入口
├── docs/
│   ├── mobile-architecture.md              # 移动端全栈架构说明书 (本文档)
│   └── sunshine-thin-patch-migration.md    # Sunshine <300 行极薄补丁边界与解耦迁移映射
└── mobile/
    ├── core/                               # 跨端共享纯 C17 核心 (moonlight-common-c + enet + aurora_core)
    │   ├── include/aurora_core.h           # 统一 C ABI (JNI 与 Swift Clang Module 共用)
    │   ├── src/aurora_core.c               # Presence / Pairing / Touchpad 弹道物理 / WOL / vkplan 轮盘
    │   ├── src/aurora_moonlight_bridge.c   # Moonlight 会话生命周期、AV1/4:4:4 掩码、OpusHead 与外设桥接
    │   ├── src/aurora_platform_crypto.c    # 零依赖 NIST AES-128-GCM/CBC 加密实现
    │   └── tests/aurora_core_test.c        # CTest 原生单测套件 (含 NIST 向量与协议回归)
    ├── tailnet/                            # 进程内用户态 Tailscale 组网与本地端口映射引擎 (Go)
    │   ├── manager.go / port_forward.go    # 多账户切换、串流中继租约与 127.0.0.1 安全端口转发
    │   └── manager_test.go                 # 组网桥接与回环 TCP 端口转发往返单测
    ├── android/                            # Android 客户端 (Alpha · Kotlin + Jetpack Compose + NDK)
    └── ios/                                # iOS / iPadOS 客户端 (Alpha · Swift + SwiftUI + VideoToolbox)
```
