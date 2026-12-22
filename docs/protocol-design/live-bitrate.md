# 即时码率与实时画质协议

[协议总览](README.md) · [连接与会话授权](connection.md) · [协议一致性](verification.md)

即时码率、分辨率、帧率和色度调整沿当前会话的已验证路径发送配对 HTTPS 请求。控制通道与进程边界见[运行时协议](runtime.md)。

## 一、独立热调上限与预算模型

- **起播码率与热调上限分离**：已配对的 `/launch` 与 `/resume` 请求附带可选参数 `auroraVideoBitrateLimitKbps=150000`。起播仍按用户当前画质设定的 RTSP 预算配置初始编码器；但实时调整允许的范围扩展到 `max(initial_kbps, live_ceiling_kbps)`（上限 **150000 kbps**，下限 **500 kbps**）。
- **向后兼容**：老客户端不带该参数时，实时上限退回起播预算；老宿主则安全忽略该参数。
- **统一开销扣除**：初始协商与实时重配置共用 Sunshine 同一套 FEC、音频与封包开销计算（`adjusted_encoder_kbps`），并叠加宿主自身配置上限 `host_max_kbps`，确保「初始开播 20 Mbps」与「播中调到 20 Mbps」落到编码器的目标值完全一致。
- **三值分显**：主控界面区分展示「用户请求的预算」「编码器确认目标」和「实测接收码率」，避免把扣除 FEC/音频后的编码器值误当成网络预算。

核心定义：[aurora_bitrate.h](../../shared/protocol/aurora_bitrate.h) · [VideoBitrateControl.h](../../desktop/runtime/host/VideoBitrateControl.h)

## 二、即时码率协议（`v2`）

### 编码器生效条件

| 宿主与编码器 | 生效方式 |
| --- | --- |
| Windows NVENC | 在当前编码器实例上原地调整码率。 |
| Windows Intel QSV | libavcodec 63 及以上先尝试由 FFmpeg 在送帧时重置码率，返回错误时尝试候选编码器。确认代表 FFmpeg 接受了带新参数的帧，不能据此判定驱动实际输出码率。 |
| Windows AMF、MF（Media Foundation）和软件编码器 | 按新目标创建候选编码器，等候选输出 IDR 帧后接手。 |
| macOS VideoToolbox 和软件编码器 | 同样由候选编码器在输出 IDR 帧后接手。 |

等待 IDR 可以跨多个输入帧。候选编码器首次送帧后没有立即输出 IDR 时，保留原编码器并继续等待。只有候选输出可供解码器独立起解的 IDR 帧后，才切换输出并确认新码率。普通拒绝保留原有确认值，继续播放，不触发重连。

### 1. 请求传输与端点

控制请求沿当前会话已选路径发往 `POST /aurora-video-bitrate-v2`（请求体必须为空），复用已固定的宿主证书和客户端 mTLS 证书。

查询参数按下表顺序编码。拒绝空值、非规范整数、重复或未知字段和非空正文。`kbps` 的语法范围为 1 至 2147483647，宿主另行校验实际协商范围，超出预算返回 `rejected`。

| 操作 | Query 格式 | 说明 |
| --- | --- | --- |
| 查询状态 | `action=status` | 读取当前会话令牌、预算、编码器目标、热调上限与 `revision`。 |
| 设置码率 | `action=set&session=<32位小写hex>&revision=<uint32>&kbps=<500..150000>` | 必须携带最新观察到的 `session` 与 `revision`。 |

### 2. 响应格式与状态语义

响应为 `text/plain`，上限 **96 字节**。

- 成功确认行（HTTP 200）：
  - 查询：`status <session> <requested_kbps> <encoder_kbps> <max_kbps> <revision>`
  - 设置：`applied <session> <requested_kbps> <encoder_kbps> <max_kbps> <revision>`（客户端严格校验 `revision == old + 1`、`session` 与 `requested_kbps` 完全一致，且 `requested_kbps <= max_kbps`。`encoder_kbps` 取值为 1–999999，允许因取整高于请求预算）
- 业务/暂态单词响应（HTTP 200）及 HTTP 状态处理：

| 响应 / 状态 | 被控端含义 | 主控端行为 |
| --- | --- | --- |
| `status ...` | 返回当前确认值、协商上限与最新版本。 | 刷新本次会话显示；纯查询不改写持久化设备偏好。 |
| `applied ...` | 编码线程已确认原地调节生效或候选编码器完成接手，返回本次变更的 `revision`。 | 校验字段匹配后更新界面，并提交该设备的持久化码率偏好。 |
| `busy` | 当前已有在途码率变更尚未收尾。 | 保持播放，稍后通过 `status` 重读，暂缓重复提交。 |
| `pending` | 编码线程已开始处理，但超过 750 ms 响应窗口仍未完成。 | 保持播放；变更稍后可能生效，主控需发起 `status` 同步远端真实值。 |
| `expired` | 请求在 750 ms 窗口内尚未被编码线程领取即已到期，已丢弃。 | 保持播放，发起 `status` 刷新并提示重试。 |
| `stale` | 会话令牌或 `revision` 已过期（例如被并发或重连取代）。 | 清理过期状态；若当前播放仍有效则重新查询。 |
| `rejected` / `failed` | 目标超出协商上限，或驱动拒绝重配置（保留上次确认值）。 | 保持播放并展示原因，保留原有持久化偏好。 |
| `unsupported` / 已验真 404 | 宿主明确报告当前编码器不支持动态重配置，或经固定证书验真的旧宿主缺少端点。 | 标记不可热调，保持播放，不自动重连。 |
| `unavailable` / 传输失败 | 编码器重建中或连接异常。 | 保留画面并按退避策略重查（或终止失效授权）；证书错误与超时各自独立归类，绝不混作 `unsupported`。 |
| HTTP 400 / 403 | 报文格式非法（400）或客户端证书无权访问（403）。 | 分别按协议错误 / 鉴权失败处理，不触发静默重连。 |

### 3. 单槽并发与乱序防护

- **单槽 + 原子 `revision`**：每个活动串流同时最多容纳一个在途变更。Sunshine 在受保护的会话状态锁内校验 `revision` 并立即原子递增，再释放锁把目标交给编码线程执行原地调节或候选切换（持锁绝不跨越驱动调用）。旧版本晚到请求必然命中 `stale`，不会覆盖新值。
- **超时后的确认**：若已开始的请求超时返回 `pending`，编码线程稍后成功时仍会更新远端确认值并清空槽位。主控通过后续 `status` 拿到真实确认值；即使用户重新选择与本地旧偏好相同的数值，只要与远端当前确认值不同，仍可合法发起新变更。
- **采集/编码器重建恢复**：内部编码器短暂重建时调用 `detach()` 暂停控制并返回 `unavailable`，重建完成时通过 `resume_target()` 延续上次确认的编码器目标，新 RTSP 串流则重新初始化会话预算。

### 4. 弱网自适应

四端共用[收帧统计和自适应算法](../../shared/session/aurora_adaptive.cpp)。Windows 和 macOS 通过[码率控制器](../../desktop/runtime/stream/session-control/BitrateSessionController.cpp)调度，Android 和 iOS 通过[移动串流桥接层](../../mobile/core/src/aurora_moonlight_bridge.c)采样。只有播放已经开始，且已配对宿主通过 v2 返回有效的当前码率、上限和修订号，才会自动调整。没有该能力时保持用户选定的参数，不为自动调节重连。

手机端默认启用，按设备记忆，关闭时恢复手动上限。仅在被控端确认后保存关闭状态。色度切换期间暂停自适应调节，完成后重新采样。关闭角落实时统计不影响采样。每秒检查一次本地样本，同一个采样窗口只参与一次决策。首次需要调节依据时读取宿主状态，之后缓存到写入或切屏、调帧为止。写入后重新读取状态，手动设置优先并暂停自动调整 5 秒。仅观看模式不发调节命令。

用户选择的码率是恢复上限。自动调整只改变临时预算，不改写设备码率偏好、分辨率、帧率或 FEC 比例。接收码率指实际收到的视频载荷。

| 条件 | 当前动作 |
| --- | --- |
| 正常采样 | 复用约每秒一次的接收统计。Windows 使用现有 `aurora-connection/1`，Mac 在播放进程读取带单调时间戳的同一份统计。相邻样本不足 700 ms 不计，间隔超过 3 秒重建基线。 |
| 持续拥塞 | 以最近 30 秒最小 RTT 为基线。排队增量至少达到 25 ms 和基线一半两者中的较大值，同时网络丢帧率达到 2%，或收到弱网标记且丢帧率达到 15%，连续两次才下调。 |
| 明显排队但丢帧少 | 满足延迟条件、增量至少 80 ms、载荷达到编码目标一半、解码未超出接收帧间隔时，连续两次满足时可降一次，健康样本出现后才允许再次仅因排队下调。 |
| 降低与恢复 | 每次按当前预算与接收载荷的相对比例估算，下降约 20% 至 50%，下限 500 kbps，两次下调至少相隔 2 秒。下调后至少等待 6 秒，连续六个健康样本后才上调，每次增加 12.5% 或 500 kbps 中较大者，至少间隔 3 秒，受用户目标和协商上限共同约束。 |
| 手动调整、过期及失败 | 切屏、画质协商、采集音量写入或已有请求在途时让出控制权。手动码率确认后替换恢复上限。自动写入复用令牌、revision 和状态回读，失败后退避 10 秒，不触发保存或重连。 |

丢帧率按接收端缺失的视频帧统计，与网络丢包率分开。没有新样本时不外推。

## 三、显示器、分辨率、帧率与色度

[显示控制协议](../../shared/protocol/aurora_display_wire.c)通过空体 `POST /aurora-session-displays` 传递查询参数。响应体最多 32 KiB。

| `operation` | 字段约束 |
| --- | --- |
| `list` | 仅查询清单。 |
| `select`、`remove` | 提供非零显示器 `id`，不携带画面参数。 |
| `create` | 不携带 `id`。带请求编号 `request` 时使用 `/aurora-session-displays-v2`，只有经固定证书验证的 404 才回退到 `operation=create`。 |
| `configure`、`cadence` | 提供非零 `id` 和完整的 `width`、`height`、`fps`。只有 `configure` 可带 `chroma`。 |

宽度为 320–7680，高度为 200–4320，宽高均为偶数。帧率为 30–240 的整数。主控根据清单中的 `canConfigure`、`canSetFps` 和 `canConfigureChroma` 判断支持的操作。

| 同屏调整 | 宿主处理 |
| --- | --- |
| Windows NVENC 仅改帧率 | 保留采集对象，优先调用原生重配置更新帧率和 VBV。驱动拒绝后才尝试创建另一编码器。 |
| Windows Intel QSV 仅改帧率 | 先准备候选，libavcodec 63 及以上优先在当前编码器提交新帧率，提交失败再用候选。 |
| Windows 其他帧率调整和分辨率调整 | 在现有采集对象上试编码。未残留测试帧的候选可以接手，更新采集节奏与输入映射。无法复用时仍可重建本地视频管线。 |
| macOS | 在可用的 ScreenCaptureKit 路径上准备新采集与编码器。VideoToolbox 限 SDR 4:2:0，软件编码的色度能力按 H.264 SDR 路径单独判断。 |

主控保留协商的编码格式。H.264、HEVC 8/10 位和 AV1 Main 8/10 位均要求解码器能确认实际呈现。

### 1. 只调帧率

列表返回 `canSetFps: true`，目标仍是当前显示器且编码宽高不变时，主控直接发送配对 HTTPS 请求。以下示例把 1920 × 1080 的显示器 10 调到 120 FPS。

```http
POST /aurora-session-displays?operation=cadence&id=10&width=1920&height=1080&fps=120
```

宿主发送新模式首个真实关键帧后确认帧率。若先收到 pending，主控通过 list 查询结果，确认后仅通知播放器调整帧队列节奏。此过程无需暂停鼠标、重建解码器或等待回传呈现帧号。主控等待 5 秒后仍未确认则短暂提示，继续播放。后台显示器查询正在进行时，先等查询完成再使用最新能力。刷新率未知或低于目标时允许尝试，内容实际更新速度仍取决于屏幕和采集源。

### 2. 会话内色度采样与分辨率切换

主控和被控通过同一个显示器接口切换 4:2:0 与 4:4:4。例如，保持当前屏幕、分辨率、帧率和编码格式，切换为 4:4:4 时发送

```http
POST /aurora-session-displays?operation=configure&id=10&width=1920&height=1080&fps=60&chroma=444
```

- `chroma` 只允许出现在 `configure` 中。可选值为 `420` 和 `444`。省略时保留已确认的色度，避免调整帧率或尺寸时退回 4:2:0。
- 清单的 `videoChroma` 是当前实际色度，`canConfigureChroma` 是本次编码会话支持的切换能力。主控还需要确认本地解码与呈现能力。相同宽高和帧率不能替代色度确认。
- 宿主预备新编码器，检查目标关键帧后交接。主控以新帧呈现和宿主状态确认结果，成功后保存设备偏好。失败保留原值，必要时在当前连接内请求恢复，不能为切色度重启播放进程。
- 桌面主控当前的 4:4:4 路径使用 8 位 SDR 软件解码和 D3D11 或 Metal 呈现。强制硬解及 HDR 不开放。Windows 宿主按编码器实际探测结果开放，macOS 宿主仅在支持的 H.264 SDR 软件编码路径开放。手机按平台解码器能力判断。

#### 画面切换时序

为了防止分辨率变化瞬间鼠标点击落偏到旧坐标，热切画质复用了显示器切换的同步屏障协议（详见 [DisplaySessionController.cpp](../../desktop/runtime/stream/session-control/DisplaySessionController.cpp) 与 [AuroraStreamSessionProtocol.h](../../desktop/runtime/stream/AuroraStreamSessionProtocol.h)）：

```text
  主控控制器 (DisplaySessionController)         播放进程 (AuroraStream)         被控端 (AuroraHost)
  ──────────────────────────────────           ───────────────────────         ──────────────────
  1. 确认未处于或请求 display-off、无在途音量写、格式合法
     若目标与当前一致 → 立即完成并返回
  2. 发送 aurora-display/1,pause ───────────► 暂停转发本地鼠标输入
     ◄─────────────────── aurora-display/1,paused (2.2s 超时)
  3. 发送 aurora-video-format-prepare,<w,h,fps[,chroma]> ► 预备解码/渲染目标格式
     ◄─────────── aurora-video-format-prepared (2.2s 超时)
  4. 经配对 HTTPS 调用 /aurora-session-displays?operation=configure ──────────► 预检目标尺寸、帧率与色度
                                                                                原地调整或交接编码器
     ◄────────────────────────────── 返回切换代号 (generation) 与首帧号 ───────┘  (保留码率与音频)
  5. 发送 aurora-display/1,present,<gen>,<frame> ► 等待新帧真正渲染呈现
                                                   向宿主发送可靠加密 AURORA_DISPLAY_BARRIER ─► 校验代号与帧号
  6. 轮询 list 确认宿主已切换并解除屏障 ◄────────────────────────────────────────────────────────┘
  7. 发送 aurora-display/1,release ─────────► 恢复本地鼠标输入
     ◄────────────────── aurora-display/1,released (2.2s 超时，显式确认)
  8. 确认成功，提交设备偏好（保留原有 confirmed bitrate）
```

### 3. 失败语义与回退保护

改分辨率时，若已确认新画面和输入映射，宿主实际帧率低于请求值不会导致重连。主控使用宿主回报的有效帧率。

- **明确拒绝**：如果播放组件回复 `aurora-video-format-prepare-denied`，或宿主明确不支持该组合，且原画面和输入映射仍然有效，控制器释放输入，保留原配置并提示原因，不自动重连。
- **呈现状态未知时的恢复**：整个切换窗口总超时**18050 ms**，每次本地控制握手（pause / prepare / release）超时 **2.2 秒**。一旦新画面或鼠标坐标映射处于不确定状态，或 `aurora-display/1,release` 未收到播放进程的 `released` 确认（收到 `release-denied` 或超时），必要时可按原配置重连以恢复播放；无法安全恢复时直接终止串流，绝不把失步的鼠标输入留给用户。
- **音频声道**：Aurora 固定请求立体声。Windows 和 macOS 在解析启动参数后覆盖旧声道偏好，控制中心不触发声道重协商。采集音量和被控端静音独立控制。

核心实现：[SessionBitrate.cpp](../../desktop/app/src/session/SessionBitrate.cpp) · [SessionVideo.cpp](../../desktop/app/src/session/SessionVideo.cpp) · [DisplaySessionController.cpp](../../desktop/runtime/stream/session-control/DisplaySessionController.cpp) · [NativeDesktopSessions.cpp](../../desktop/app/src/desktop/NativeDesktopSessions.cpp)
