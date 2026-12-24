# 会话安全与隐私保护控制

[协议总览](README.md) · [连接与会话授权](connection.md) · [内置运行时与进程模型](runtime.md) · [协议一致性](verification.md)

主控以宿主确认值为准。Windows 和 macOS 共用 [SessionControlCore](../../desktop/runtime/stream/session-control/SessionControlCore.h) 管理状态查询、写入和偏好恢复。

## 一、逻辑会话标识与跨端同步模型

### 1. 跨越传输重建的逻辑会话（`auroraSafetySession`）

- Aurora 为每一次远控生成一个 **32 位小写十六进制**随机标识，通过已配对 HTTPS 的 `/launch` 或 `/resume` 参数 `auroraSafetySession` 交给被控端。
- **跨传输复用**：同一远控内切换物理显示器、增删虚拟显示器、热调画质、自动换路或断链恢复时，均沿用同一个 `auroraSafetySession`；被控端同时校验客户端 mTLS 证书与逻辑会话 ID，并强制限制为单一活动主控。未携带标识的传输不参与逻辑会话续接。

### 2. 统一的状态拉取与偏好持久化（`SessionControlCore`）

- **后台退避补读**：串流建立后，主控在后台自动拉取安全、隐私、采集音量和显示器状态。状态暂未确认（例如宿主仍在初始化音频线程或短暂 `unavailable`）时按指数退避持续补读；用户提前打开控制中心仍可直接操作，较早返回的旧查询结果不会覆盖后续已确认的新状态。
- **按确认值回写偏好**：画质、全屏和输入偏好在建连时按「当前账号 + 被控设备」读取；安全开关、采集音量和隐私模式只按**被控端确认后的状态**持久化，并在下次连接且宿主具备对应能力时自动恢复（先确认宿主就绪，再下发恢复，避免状态错乱）。
- **关屏/复屏自动同步显示器清单**：开启或关闭「关闭显示器」模式后，`PrivacySessionController` 联动 `DisplaySessionController` 轮询重读显示器清单，用被控端确认的当前采集输出刷新顶栏标签。

---

## 二、会话安全与采集音量协议

控制请求沿当前已验证路径走配对 mTLS HTTPS，请求体为空：

```text
POST /aurora-session-safety?session=<32位小写hex>&action=<action>
```

### 1. 支持的操作（`action`）

| 分组 | `action` 值 | 含义 |
| --- | --- | --- |
| **Windows 安全选项** | `sas` | 由用户手动发起，仅用于当前已配对的活动控制会话。禁止自动重试、重放、写入偏好或在重连时恢复。 |
| **状态查询** | `status` | 读取当前会话静音、声音恢复、自动锁屏状态及三项平台能力位。 |
| **本地静音** | `mute-on` / `mute-off` | 切换被控端本地物理扬声器静音（不影响主控端听到的串流回采声音）。 |
| **结束声音策略** | `restore-on` / `restore-off` | 远控彻底结束时是否恢复被控端原本地声音状态（需宿主支持结束后保持静音）。 |
| **结束自动锁屏** | `lock-on` / `lock-off` | 远控彻底结束时是否锁定被控端交互桌面。 |
| **采集音量** | `gain-status` / `gain-<0..100>` | 查询或设置被控端编码前的音频采集增益百分比（0–100，无前导零），实时作用于主控听到的串流声音，换路后自动延续。 |
| **明确结束** | `finish` | 宣告主控主动结束本次远控，触发即时收尾而非等待断线宽限。 |

### 2. 响应格式与状态语义

| 响应格式 | 含义 |
| --- | --- |
| `ok <b1> <b2> <b3> <b4> <b5> <b6>` | 已确认状态；六个 `0`/`1` 布尔值依次为：<br>1. 被控端已静音　2. 结束时恢复声音　3. 结束时自动锁屏<br>4. 当前音频路径支持即时静音　5. 支持结束后保持静音　6. 当前交互桌面支持锁屏 |
| `starting <b1> <b2> <b3> <b4> <b5> <b6>` | 媒体流或音频线程尚在初始化，返回当前快照；主控将其视为「能力未就绪」，继续后台退避轮询，不提前触发设备偏好恢复。 |
| `gain <0..100>` | `gain-status` 或 `gain-<n>` 确认后的当前采集增益百分比。 |
| `policy-disabled` | 仅用于 `sas`，被控端的 `SoftwareSASGeneration` 策略被管理员明确配置为禁止服务发送安全注意序列（如 `0` 或 `2`）。客户端短暂提示，不覆盖管理员策略。策略未配置时，宿主在单次 `SendSAS(FALSE)` 期间临时写入 `1` 并在调用完成后立即删除恢复。 |
| `requested` | 仅用于 `sas`，表示宿主已向 Windows 提交请求。系统未提供界面呈现回执。 |
| `pending` | 静音请求已写入共享状态，正等待音频线程实际生效；主控后续重查确认。 |
| `unavailable` / `rejected` / `failed` / `unsupported` | 会话不匹配/未就绪、已进入 `finish` 拒绝变更、驱动执行失败或能力不支持；经固定证书验证的端点缺失按 `unsupported` 处理。 |

### 3. 明确结束与 45 秒断线宽限期

- **主动结束（`finish`）**：主控发送 `finish` 后，被控端等待媒体线程完全停止、恢复显示器配置并撤除隐私保护，再依次执行声音收尾与桌面锁屏。
- **意外断线（45 秒宽限）**：若未收到 `finish` 而传输意外断开，被控端保留当前逻辑会话 **45 秒**，等待同一客户端证书且携带同一 `auroraSafetySession` 的主控重新接入（换路或断链恢复）。一旦成功接回，旧延迟收尾任务立即失效；若期间有其他会话接入并接管交互桌面，旧会话的延迟任务被撤销，绝不会误锁新会话。

实现与单测：[aurora_session_safety.h](../../desktop/runtime/host/aurora_session_safety.h) · [被控端平台动作](../../desktop/runtime/host/platform/aurora_session_safety.h) · [nvhttp.cpp](../../engine/moonlight-aurora/app/backend/nvhttp.cpp) · [test_aurora_session_safety.cpp](../../desktop/runtime/host/tests/unit/test_aurora_session_safety.cpp)

## 三、隐私模式与屏保素材

主控通过已配对的 HTTPS 通道发送空体 `POST /aurora-session-privacy?action=<action>`。操作为 `status`、`on`、`off` 或 `display-off`。响应 `on` 对应界面模式 `screensaver`，`off` 表示关闭保护，`display-off` 表示关闭显示器。`unavailable` 表示暂不可用。经固定证书验证的查询返回 404 时，主控将该能力标为 `unsupported`。

主控本地保存图库、原图副本和每台被控设备的已应用样式。打开编辑器直接读取本地选择，未设定时使用「极光蓝 · A」。取景数据以 16∶9 画框为基准，缩放倍数为 1 至 3，水平和垂直偏移分别以画框宽高为单位。保存时才生成待传输的图片，文件名和本机路径不发往被控端。

屏保使用当前会话已配对的 HTTPS 接口 `POST /aurora-privacy-appearance`。请求仍需通过客户端证书和会话归属校验。

| 查询参数 | 正文和行为 |
|---|---|
| `action=preset&id=N` | 空正文。被控端选用随包的 4K 图片。 |
| `action=save` | 正文为 8 位不透明 RGB PNG，最多 8 MiB，长边不超过 4096，像素总数不超过 8,388,608。`X-Aurora-Privacy-Sha256` 为最终 PNG 字节的 SHA-256 小写十六进制值。摘要不符返回 422，保留原图。 |
| `action=cached&sha256=…` | 空正文。被控端比对最近一次自定义图片，命中后原地应用，缺失或不一致返回 409，主控补传 PNG。 |

编号 1–8 依次对应极光蓝 A、纯黑 A、极光蓝 B、纯黑 B、极光蓝 C、纯黑 C、极光浅灰、蓝屏蓝。编号和请求编码由[共享协议](../../shared/protocol/aurora_session_wire.c)定义。首次上传直接发送图片，主控按设备和证书记住已上传的摘要。切换至内置样式保留被控端最近一张自定义图。

成功返回 HTTP 204。`X-Aurora-Privacy-Apply` 为 `live-update` 表示已触发刷新，`next-activation` 表示下次开启时生效。应用样式不改变当前隐私模式。旧客户端仍可通过 GET 读取活动图或通过 `action=reset` 清除活动图。

隐私屏保尽力维护本机遮罩。开启屏保时可以增删和切换虚拟屏，也可以换路或重连应用画质。重连后按会话偏好恢复屏保，中间可能短暂看到本机桌面。「关闭显示器」模式独占显示器拓扑，保持与增删和切屏互斥。

## 四、Windows 遮罩约束

Windows 宿主提供**标准遮罩**（内建 WGC + `WDA_EXCLUDEFROMCAPTURE`）和**高级 UIAccess 遮罩**（独立进程 `AuroraPrivacyOverlay.exe`，要求 `TokenUIAccess=1` 且 `TokenElevation=0`、位于受信任目录并通过签名验证），详见 [PrivacyScreensaver.md](../../desktop/runtime/host/PrivacyScreensaver.md)。

| 场景 | 处理 |
| --- | --- |
| **1. UIAccess 覆盖短暂异常（普通桌面）** | `AuroraPrivacyOverlay.exe` 持续以 **400 ms** 周期巡检覆盖状态（显示/DPI 变更事件 **150 ms** 防抖）。发现拓扑变化、几何错位、重绘缺失、层级丢失或短暂脱离输入桌面时，启动 **2.8 秒（`2800 ms`）覆盖宽限窗口**（`CoverageGrace`）并自动调用 `repairCovers` 补建/修复遮罩。 |
| **2. 宽限期耗尽仍未修复（普通桌面）** | 超过 2.8 秒仍无法恢复全屏覆盖，overlay 清理窗口并上报 `.lost` 退出；普通桌面模式下隐私状态安全**回退为关闭（`off`）**并同步给主控端。 |
| **3. 丢失 `WDA_EXCLUDEFROMCAPTURE`（零宽限）** | 任何可见遮罩窗口只要检测不到 `WDA_EXCLUDEFROMCAPTURE` 属性（且单次立即重设失败），**无视 2.8 秒宽限窗口，立即拆毁窗口并退出**（返回 `coverAffinityFailed`）。 |
| **4. Windows 受保护服务模式（`AuroraHostService`）** | 标准遮罩开启时确认本机覆盖和 WGC 采集。显示器交接期间保留遮罩，遮罩或捕获排除持续失效时解除遮罩并恢复普通采集。 |

UIAccess 遮罩依次尝试注册 **`Ctrl+Alt+Shift+F11`** 和 **`Ctrl+Alt+Shift+F10`**，并在遮罩上显示实际可用的组合键。两个组合键均不可用时，宿主记录警告，遮罩继续启动。退出仍受宿主会话生命周期管理。

核心实现与单测：[CoverageGrace.h](../../desktop/runtime/host/privacy-overlay/CoverageGrace.h) · [PrivacyOverlay.cpp](../../desktop/runtime/host/privacy-overlay/PrivacyOverlay.cpp) · [CoverageGraceTests.cpp](../../desktop/runtime/host/privacy-overlay/CoverageGraceTests.cpp) · [SessionControlCore.h](../../desktop/runtime/stream/session-control/SessionControlCore.h)
