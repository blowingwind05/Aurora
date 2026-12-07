# 即时码率与实时画质协议

[协议总览](README.md) · [连接与会话授权](connection.md) · [协议验收](verification.md)

串流过程中调节码率、分辨率或帧率，最差的体验是动不动断流重连。Aurora 为支持动态重配置的宿主提供两套同会话热调整机制：

1. **即时码率调整**：在不中断播放、不重建 RTSP 的前提下，动态调高或压低 Windows NVENC 编码器码率（最高可达独立的 **150 Mbps** 实时上限）。
2. **同连接热切分辨率与帧率**：在同一条媒体与控制连接内原地切换分辨率及 **30 / 60 / 120 / 144 FPS** 档位，配合显示屏障（Display Barrier）与输入释放确认，保证画面与鼠标坐标严格对齐。

两套控制均复用当前已验证路径上的配对 mTLS 连接；其中 Windows 端通过**活动播放进程的私有控制通道**直接收发命令，不再为每次拖动滑块拉起临时子进程。

---

## 一、独立热调上限与预算模型

过去即时码率只能向下压低，因为 RTSP 协商的起播码率同时充当了上限。现在两者彻底解耦：

- **起播码率与热调上限分离**：已配对的 `/launch` 与 `/resume` 请求附带可选参数 `auroraVideoBitrateLimitKbps=150000`。起播仍按用户当前画质设定的 RTSP 预算配置初始编码器；但实时调整允许的范围扩展到 `max(initial_kbps, live_ceiling_kbps)`（上限 **150000 kbps**，下限 **500 kbps**）。
- **向后兼容**：老客户端不带该参数时，实时上限退回起播预算；老宿主则安全忽略该参数。
- **统一开销扣除**：初始协商与实时重配置共用 Sunshine 同一套 FEC、音频与封包开销计算（`adjusted_encoder_kbps`），并叠加宿主自身配置上限 `host_max_kbps`，确保「初始开播 20 Mbps」与「播中调到 20 Mbps」落到 NVENC 的目标值完全一致。
- **三值分显**：主控界面区分展示「用户请求的预算」「编码器确认目标」和「实测接收码率」，避免把扣除 FEC/音频后的编码器值误当成网络预算。

核心定义：[ClientProtocol.h](../../desktop/protocol/bitrate/ClientProtocol.h) · [HostControl.h](../../desktop/protocol/bitrate/HostControl.h)

---

## 二、当前在线的即时码率协议（`v2`）

### 1. 请求传输与端点

控制请求沿当前会话已选路径发往 `POST /aurora-video-bitrate-v2`（请求体必须为空），复用已固定的宿主证书和客户端 mTLS 证书。

- **Windows**：桌面端通过与活跃 `AuroraStream` 进程之间的私有控制通道（`aurora-control/1,request` / `result`，单请求上限 512 字节、最多 5 个在途请求）发送指令，播放进程直接复用已验真的会话目标发起配对 HTTPS 请求；仅旧版运行时回退到独立子进程。
- **macOS**：直接由播放进程内的后台线程执行，并与 Windows 共用同一份 `BitrateSessionController` 状态机。

查询参数严格校验（拒绝空值、前导零、重复字段、未知字段或非空请求体）：

| 操作 | Query 格式 | 说明 |
| --- | --- | --- |
| 查询状态 | `action=status` | 读取当前会话令牌、预算、编码器目标、热调上限与 `revision`。 |
| 设置码率 | `action=set&session=<32位小写hex>&revision=<uint32>&kbps=<500..150000>` | 必须携带最新观察到的 `session` 与 `revision`。 |

### 2. 响应格式与状态语义

响应为 `text/plain`，上限 **96 字节**。

- 成功确认行（HTTP 200）：
  - 查询：`status <session> <requested_kbps> <encoder_kbps> <max_kbps> <revision>`
  - 设置：`applied <session> <requested_kbps> <encoder_kbps> <max_kbps> <revision>`（客户端严格校验 `revision == old + 1`、`session` 与 `requested_kbps` 完全一致，且 `encoder_kbps <= requested_kbps <= max_kbps`）
- 业务/暂态单词响应（HTTP 200）及 HTTP 状态处理：

| 响应 / 状态 | 被控端含义 | 主控端行为 |
| --- | --- | --- |
| `status ...` | 返回当前确认值、协商上限与最新版本。 | 刷新本次会话显示；纯查询不改写持久化设备偏好。 |
| `applied ...` | 编码线程已在 NVENC 生效并原子递增 `revision`。 | 校验字段匹配后更新界面，并提交该设备的持久化码率偏好。 |
| `busy` | 当前已有在途码率变更尚未收尾。 | 保持播放，稍后通过 `status` 重读，暂缓重复提交。 |
| `pending` | 请求已进入驱动调用，但超过 750 ms 响应窗口仍在执行。 | 保持播放；驱动稍后可能成功，主控需发起 `status` 同步远端真实值。 |
| `expired` | 请求在 750 ms 窗口内尚未被编码线程领取即已到期，已丢弃。 | 保持播放，发起 `status` 刷新并提示重试。 |
| `stale` | 会话令牌或 `revision` 已过期（例如被并发或重连取代）。 | 清理过期状态；若当前播放仍有效则重新查询。 |
| `rejected` / `failed` | 目标超出协商上限，或驱动拒绝重配置（保留上次确认值）。 | 保持播放并展示原因，保留原有持久化偏好。 |
| `unsupported` / 已验真 404 | 宿主明确报告当前编码器不支持动态重配置，或经固定证书验真的旧宿主缺少端点。 | 标记不可热调；若用户继续，则走同会话重协商流程。 |
| `unavailable` / 传输失败 | 编码器重建中或连接异常。 | 保留画面并按退避重查（或终止失效授权）；证书错误与超时各自独立归类，绝不混作 `unsupported`。 |
| HTTP 400 / 403 | 报文格式非法（400）或客户端证书无权访问（403）。 | 分别按协议错误 / 鉴权失败处理，不触发静默重连。 |

### 3. 单槽并发与乱序防护

- **单槽 + 原子 `revision`**：每个活动串流同时最多容纳一个在途变更。Sunshine 在受保护的会话状态锁内校验 `revision` 并立即原子递增，再释放锁把目标交给编码线程执行 NVENC 调用（持锁绝不跨越驱动调用）。旧版本晚到请求必然命中 `stale`，不会覆盖新值。
- **超时后驱动晚到生效**：若请求在进入驱动后超时返回 `pending`，驱动完成时仍会更新远端确认值并清空槽位。主控通过后续 `status` 拿到真实确认值；即使用户重新选择与本地旧偏好相同的数值，只要与远端当前确认值不同，仍可合法发起新变更。
- **采集/编码器重建恢复**：内部编码器短暂重建时调用 `detach()` 暂停控制并返回 `unavailable`，重建完成时通过 `resume_target()` 延续上次确认的编码器目标，新 RTSP 串流则重新初始化会话预算。

> **暂缓提案说明（会话绑定 v3）**：曾规划过将码率令牌改由 `/launch` / `/resume` 响应字段（`AuroraVideoBitrateVersion`、`AuroraVideoBitrateSession`）直接下发，并在 `status` 查询也强制携带 `session` 的表单体协议（`application/x-www-form-urlencoded`，请求体上限 128 字节，`v`/`action`/`session`/`revision`/`kbps`）。该提案目前暂缓，主仓统一使用上述 `v2` 协议，Sunshine 端也保持对应实现；未来启用 v3 时，旧版未携带启动令牌的请求将统一返回 `stale`。

---

## 三、同连接热切换分辨率与帧率

支持 `canConfigure` 的会话可以在不重启播放器、不断开音视频的前提下，原地修改编码分辨率（含「跟随被控端」原生分辨率）与帧率档位（**30 / 60 / 120 / 144 FPS**），同时**保留当前已确认的码率与音频连接**。

### 1. 端到端时序（Display Barrier + 输入释放确认）

为了防止分辨率变化瞬间鼠标点击落偏到旧坐标，热切画质复用了显示器切换的同步屏障协议（详见 [DisplaySessionController.cpp](../../desktop/runtime/stream/session-control/DisplaySessionController.cpp) 与 [AuroraStreamSessionProtocol.h](../../desktop/runtime/stream/AuroraStreamSessionProtocol.h)）：

```text
  主控控制器 (DisplaySessionController)         播放进程 (AuroraStream)         被控端 (AuroraHost)
  ──────────────────────────────────           ───────────────────────         ──────────────────
  1. 校验隐私已关闭、无在途音量写、格式合法
     若目标与当前一致 → 立即完成并返回
  2. 发送 aurora-display/1,pause ───────────► 暂停转发本地鼠标输入
     ◄─────────────────── aurora-display/1,paused (2.2s 超时)
  3. 发送 aurora-video-format-prepare,<w,h,fps> ► 预备解码/渲染目标格式
     ◄─────────── aurora-video-format-prepared (2.2s 超时)
  4. 经配对 HTTPS 调用 /aurora-session-displays?op=configure ─────────────────► 预检目标尺寸与帧率
                                                                                原地重建视频管线
     ◄────────────────────────────── 返回切换代号 (generation) 与首帧号 ───────┘  (保留码率与音频)
  5. 发送 aurora-display/1,present,<gen>,<frame> ► 等待新帧真正渲染呈现
                                                   向宿主发送可靠加密 AURORA_DISPLAY_BARRIER ─► 校验代号与帧号
  6. 轮询 list 确认宿主已切换并解除屏障 ◄────────────────────────────────────────────────────────┘
  7. 发送 aurora-display/1,release ─────────► 恢复本地鼠标输入
     ◄────────────────── aurora-display/1,released (2.2s 超时，显式确认)
  8. 确认成功，提交设备偏好（保留原有 confirmed bitrate）
```

### 2. 失败语义与回退保护

- **降级重协商**：如果播放组件回复 `aurora-video-format-prepare-denied`，或宿主返回 `unsupported` / 不支持该组合，控制器先安全释放输入，再自动回退到原有的同会话重协商流程（前提是隐私已关闭且停止串流不会退出远端应用）。
- **状态不确定时强制收口**：整个切换窗口总超时约 **18 秒**，每次本地控制握手（pause / prepare / release）超时 **2.2 秒**。一旦新画面或鼠标坐标映射处于不确定状态，或 `aurora-display/1,release` 未收到播放进程的 `released` 确认（收到 `release-denied` 或超时），主控立即记录脱敏后的 `stderr` 诊断尾部，优先尝试按原配置恢复会话；无法安全恢复时直接终止串流，绝不把失步的鼠标输入留给用户。
- **改变编码格式 / HDR / 音频声道**：这类参数变更无法在原 RTSP 媒体流内热改，继续走同窗口安全重协商（停流 → 沿原路径 `/resume` → 出画确认；失败自动尝试恢复原参数）。

核心实现：[SessionBitrate.cpp](../../desktop/app/src/session/SessionBitrate.cpp) · [SessionVideo.cpp](../../desktop/app/src/session/SessionVideo.cpp) · [DisplaySessionController.cpp](../../desktop/runtime/stream/session-control/DisplaySessionController.cpp) · [NativeDesktopSessions.cpp](../../desktop/app/src/desktop/NativeDesktopSessions.cpp)
