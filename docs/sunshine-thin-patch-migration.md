# 媒体引擎定位与非媒体能力解耦边界

本文说明 Aurora 对 `sunshine-aurora` 和 `moonlight-aurora` 两个上游 fork 的架构定位，以及媒体面与非媒体面宿主能力的划分原则。

## 1. 为什么放弃「<300 行极薄补丁 + 独立 `AuroraAgent.exe`」路线

早期设计曾尝试把 `sunshine-aurora` 压成 300 行以内的极薄补丁，再在桌面端拆出一个独立常驻进程 `AuroraAgent.exe` 承接其余宿主功能。随着桌面端实际落地，我们明确放弃了这个设想，原因很直接：

1. **核心串流体验天然长在媒体管线里**：无撕裂切屏屏障（Display Barrier）、无光标采集、同连接热切分辨率与帧率、实时动态码率重配、Windows 锁屏后采集自动恢复，全都强依赖采集表面句柄与编码器帧生命周期。强行拆到外部进程，不仅换不来低维护成本，反而会制造跨进程竞态、切屏黑闪和状态撕裂，客观上不可能压进 300 行。
2. **桌面端多一个常驻进程得不偿失**：在已经拥有 `Aurora` 主进程、`AuroraHost` 和 `AuroraTailnet` 的前提下，再引入一个常驻 `AuroraAgent.exe`，只会增加安装包体积、签名策略、保活联动和故障排查负担。

因此，Aurora 确立了更务实的双层架构：**把 `sunshine-aurora` 和 `moonlight-aurora` 当作 Aurora 专属媒体引擎库来维护，同时把非媒体宿主能力挡在媒体引擎之外。**

```text
┌─────────────────────────────────────────────────────────────────────────┐
│                    Aurora Desktop Host (Windows / macOS)                │
│                                                                         │
│  ┌───────────────────────────────────┐  ┌─────────────────────────────┐ │
│  │   AuroraHost (sunshine-aurora)    │  │  Aurora mTLS 宿主控制层     │ │
│  │        专用媒体引擎库             │  │  (内聚在 Aurora 桌面/宿主   │ │
│  │ ───────────────────────────────── │  │   体系内，无额外常驻 exe)   │ │
│  │ • 采集与硬编 (DXGI/WGC/SCK/NVENC) │  │ ─────────────────────────── │ │
│  │ • Display Barrier 无撕裂切屏      │  │ • 剪贴板同步（规划）        │ │
│  │ • 实时码率热调 (最高 150 Mbps)    │  │ • 文件快传（规划）          │ │
│  │ • 分辨率/帧率同连接热切           │  │ • 电源管理与远控辅助        │ │
│  │ • 无光标采集 & 虚拟屏绑定         │  │ • 后续自动解锁（规划）      │ │
│  │ • Windows 锁屏采集恢复            │  │ • 独立特权件按需拉起        │ │
│  └─────────────────┬─────────────────┘  │   (如 UIAccess 隐私遮罩)    │ │
│                    │                    └──────────────┬──────────────┘ │
└────────────────────┼───────────────────────────────────┼────────────────┘
                     │ RTSP / RTP / ENet / 配对 HTTPS    │ mTLS 控制信道
                     ▼                                   ▼
        ┌──────────────────────────────────────────────────────────┐
        │   AuroraStream (moonlight-aurora) + SessionControlCore   │
        │   桌面主程序 (Qt Quick / C++) + AuroraTailnet (tsnet)    │
        └──────────────────────────────────────────────────────────┘
```

## 2. 职责边界：什么进媒体引擎，什么留在外面

判断一项能力该不该放进 `sunshine-aurora` 或 `moonlight-aurora`，只看一条标准：**它是否直接依赖采集器、编解码器、传输会话或帧渲染生命周期。**

### 留在媒体引擎内（清晰模块化）

以下能力属于媒体面本身，直接保留在 `sunshine-aurora`（静态库 `aurora_sunshine_engine`）和 `moonlight-aurora`（静态库 `AuroraMoonlightEngine`）中，由第一方入口 `AuroraHost` 和 `AuroraStream` 链接（见[运行时入口说明](../desktop/runtime/README.md)）：

| 模块 | 位置 | 保留原因 |
| --- | --- | --- |
| 采集、硬编解码与音频流 | `sunshine-aurora` / `moonlight-aurora` | 媒体引擎核心，直接复用并演进 DXGI、WGC、ScreenCaptureKit、AVCapture、NVENC、VideoToolbox 等底层管线。 |
| `AURORA_DISPLAY_BARRIER` 无撕裂切屏 | `sunshine-aurora` + `moonlight-common-c-aurora` | 需要与新显示器首帧 IDR 及加密可靠控制流回执严格同步，避免切屏黑闪和错位点击。 |
| 实时动态码率热调（`/aurora-video-bitrate-v2`） | `sunshine-aurora` + `desktop/protocol/bitrate/` | 需在不中断 RTSP/RTP 的前提下直接重配编码器码率与上限（独立协商 150 Mbps 上限）。 |
| 同连接分辨率 / 帧率热切换与虚拟屏绑定 | `sunshine-aurora` + `moonlight-aurora` | 需原子预检显示模式、重建视频管线并保持音频与控制连接不断开。 |
| 无光标采集（`cursorless capture`） | `sunshine-aurora` | 主控使用本地指针时，必须在采集参数层关闭系统光标合成，避免双鼠标残影。 |
| Windows 锁屏采集恢复 | `sunshine-aurora` | 锁屏 / 安全桌面切换会触发采集会话失效，必须在采集线程内部完成恢复与重建。 |
| 用户态回环中继端口簇（`auroraRelayBasePort`） | `moonlight-common-c-aurora` | 让内置 `AuroraTailnet` 和移动端用户态组网免系统 VPN 权限即可透明中继串流。 |

### 留在媒体引擎之外（Aurora mTLS 宿主控制层）

以下非媒体能力**不进入** Sunshine 或 Moonlight 的源码树，由 Aurora 自己的 mTLS 宿主伴生层或桌面主程序承接，且桌面端不再拆出独立的 `AuroraAgent.exe` 进程：

- **通用远控与生产力能力**：双向剪贴板、文件传输、主机电源控制、后续的自动解锁能力。
- **身份、选路与会话状态机**：Tailscale 节点管理（[`desktop/tailnet`](../desktop/tailnet/README.md)）、设备发现、配对授权与跨平台 [`SessionControlCore`](../desktop/runtime/stream/session-control/SessionControlCore.h)。
- **需要特殊权限边界的平台辅助件**：例如 Windows UIAccess 隐私遮罩（[`desktop/runtime/host/privacy-overlay`](../desktop/runtime/host/privacy-overlay/PrivacyOverlay.cpp)），只在开启屏保时由宿主按本地租约按需拉起，既不污染媒体进程权限，也不常驻后台。

## 3. 原独立 `agent/` Go 包已退役

早期在仓库根目录试验过的独立 Go 伴生守护进程 `agent/` 已整体移除，原因很简单：
- **桌面端不再打包或维护独立的 `AuroraAgent.exe` 常驻进程**，所有非媒体宿主能力统一收拢到桌面宿主生命周期内的 mTLS [`HostCompanionServer`](../desktop/app/src/adaptors/host/companion/HostCompanionServer.cpp)。
- `AURORA/AGENT/1` 线协议契约已迁至 [docs/protocol-design/companion.md](protocol-design/companion.md)，供桌面端与后续移动端统一对接。

## 4. 引擎分叉的长期维护原则

把两个 fork 定位为专用媒体引擎，并不意味着可以随意改乱上游代码。日常开发遵守四条纪律：

1. **扩展独立成文件**：Aurora 专属的协议解析、状态机和平台逻辑尽量放在独立头文件/源文件中（公共协议如 `desktop/protocol/bitrate/`、`desktop/protocol/identity/` 直接放在主仓维护，构建时注入），上游原有文件只留最小接入点。
2. **保持 `moonlight-common-c-aurora` 极简**：底层的 `moonlight-common-c` 只维护 `auroraRelayBasePort` 和 `LiSendAuroraDisplayBarrier` 两处轻量改动，桌面端与移动端共享，跟进上游时几乎零冲突。
3. **版本显式锁定**：主仓通过 Git submodule 指针固定引擎提交，[`desktop/upstream/EngineSources.json`](../desktop/upstream/EngineSources.json) 记录上游发行版基线，每次发行产物都在 `SOURCE.txt` 中留档可追溯的源码提交。
4. **按深度顺序推进提交**：修改嵌套依赖时，严格按照「嵌套子模块 → 引擎 fork → Aurora 主仓」的顺序提交并推送，确保任意全新克隆都能完整还原构建。
