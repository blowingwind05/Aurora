# 会话安全与隐私保护控制

[协议总览](README.md) · [连接与会话授权](connection.md) · [内置运行时与进程模型](runtime.md) · [协议验收](verification.md)

远程控制过程中，「声音不外放、离开自动锁屏、物理屏不泄密」属于强状态敏感操作，不能靠客户端本地猜测，必须以被控端确认后的真实状态为准。

Windows 与 macOS 现已共享同一套跨平台会话控制核心 `SessionControlCore`（[SessionControlCore.h](../../desktop/runtime/stream/session-control/SessionControlCore.h)），统一管理**会话安全（静音 / 结束后恢复声音 / 自动锁屏 / 采集音量）**、**隐私保护（屏保遮罩 / 关闭显示器）**、**显示器切换与热画质**以及**即时码率**四大状态机，彻底消除双端行为漂移。

---

## 一、逻辑会话标识与跨端同步模型

### 1. 跨越传输重建的逻辑会话（`auroraSafetySession`）

- Aurora 为每一次远控生成一个 **32 位小写十六进制**随机标识，通过已配对 HTTPS 的 `/launch` 或 `/resume` 参数 `auroraSafetySession` 交给被控端。
- **跨传输复用**：同一远控内切换物理显示器、增删虚拟显示器、热调画质、自动换路或断链恢复时，均沿用同一个 `auroraSafetySession`；被控端同时校验客户端 mTLS 证书与逻辑会话 ID，并强制限制为单一活动主控。Linux 宿主或不带该标识的旧客户端走原有兼容路径。

### 2. 统一的状态拉取与偏好持久化（`SessionControlCore`）

- **后台退避补读**：串流建立后，主控在后台自动拉取安全、隐私、采集音量和显示器状态。状态暂未确认（例如宿主仍在初始化音频线程或短暂 `unavailable`）时按指数退避持续补读；用户提前打开控制中心仍可直接操作，较早返回的旧查询结果不会覆盖后续已确认的新状态。
- **按确认值回写偏好**：画质、全屏、音频布局和输入偏好在建连时按「当前账号 + 被控设备」读取；安全开关、采集音量和隐私模式只按**被控端确认后的状态**持久化，并在下次连接且宿主具备对应能力时自动恢复（先确认宿主就绪，再下发恢复，避免状态错乱）。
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
| `pending` | 静音请求已写入共享状态，正等待音频线程实际生效；主控后续重查确认。 |
| `unavailable` / `rejected` / `failed` / `unsupported` | 会话不匹配/未就绪、已进入 `finish` 拒绝变更、驱动执行失败或能力不支持；旧版无此端点的宿主统一按 `unsupported` 处理。 |

### 3. 明确结束与 45 秒断线宽限期

- **主动结束（`finish`）**：主控发送 `finish` 后，被控端等待媒体线程完全停止、恢复显示器配置并撤除隐私保护，再依次执行声音收尾与桌面锁屏。
- **意外断线（45 秒宽限）**：若未收到 `finish` 而传输意外断开，被控端保留当前逻辑会话 **45 秒**，等待同一客户端证书且携带同一 `auroraSafetySession` 的主控重新接入（换路或断链恢复）。一旦成功接回，旧延迟收尾任务立即失效；若期间有其他会话接入并接管交互桌面，旧会话的延迟任务被撤销，绝不会误锁新会话。

实现与单测：[aurora_session_safety.h](../../desktop/upstream/sunshine-aurora/src/aurora_session_safety.h) · [被控端平台动作](../../desktop/upstream/sunshine-aurora/src/platform/aurora_session_safety.h) · [nvhttp.cpp](../../desktop/upstream/moonlight-aurora/app/backend/nvhttp.cpp) · [test_aurora_session_safety.cpp](../../desktop/upstream/sunshine-aurora/tests/unit/test_aurora_session_safety.cpp)

---

## 三、隐私遮罩与 UIAccess 宽限恢复机制

隐私保护分为「隐私屏保遮罩（`screensaver`）」与 Windows 独有的「关闭显示器（`display-off`）」两种模式。Windows 宿主提供**标准遮罩**（内建 WGC + `WDA_EXCLUDEFROMCAPTURE`）和**高级 UIAccess 遮罩**（独立进程 `AuroraPrivacyOverlay.exe`，要求 `TokenUIAccess=1` 且 `TokenElevation=0`、位于受信任目录并通过签名验证），详见 [PrivacyScreensaver.md](../../desktop/runtime/host/PrivacyScreensaver.md)。

针对 Windows 桌面环境中常见的显示器拓扑抖动、DPI 切换或窗口层级瞬间丢失，隐私遮罩采用**分场景精准处置**策略，在「不轻易误断流」与「绝不静默漏密」之间划清硬边界：

| 场景 | 处置机制 | 设计依据 |
| --- | --- | --- |
| **1. UIAccess 覆盖短暂异常（普通桌面）** | `AuroraPrivacyOverlay.exe` 持续以 **400 ms** 周期巡检覆盖状态（显示/DPI 变更事件 **150 ms** 防抖）。发现拓扑变化、几何错位、重绘缺失、层级丢失或短暂脱离输入桌面时，启动 **2.8 秒（`2800 ms`）覆盖宽限窗口**（`CoverageGrace`）并自动调用 `repairCovers` 补建/修复遮罩。 | 避免切换分辨率、热插拔副屏或系统短暂抢焦点时立刻破坏隐私状态，实现无感自愈。 |
| **2. 宽限期耗尽仍未修复（普通桌面）** | 超过 2.8 秒仍无法恢复全屏覆盖，overlay 清理窗口并上报 `.lost` 退出；普通桌面模式下隐私状态安全**回退为关闭（`off`）**并同步给主控端。 | 绝不让用户误以为「遮罩还开着」；状态诚实回落，普通桌面串流不受无谓中断。 |
| **3. 丢失 `WDA_EXCLUDEFROMCAPTURE`（零宽限）** | 任何可见遮罩窗口只要检测不到 `WDA_EXCLUDEFROMCAPTURE` 属性（且单次立即重设失败），**无视 2.8 秒宽限窗口，立即拆毁窗口并退出**（返回 `coverAffinityFailed`）。 | 失去捕获排除属性会导致远程画面直接录进黑屏/屏保或产生严重显示异常，必须零容忍立刻止损。 |
| **4. Windows 受保护服务模式（`AuroraHostService`）** | 维持**严格强制执法**：普通桌面隐私须基于当前授权服务代际，并在真实 WGC 采集纹理中验证下层参考特征后才确认激活；一旦受保护会话期间普通桌面隐私遮罩丢失，宿主直接**立即终止整条串流**（`stream::session::stop`），不降级为 `off`。 | 受保护服务模式面向锁屏/高敏无人值守场景，安全优先级高于连接连续性，遮罩失效必须硬断流。 |

此外，UIAccess 遮罩始终注册本机紧急热键 **`Ctrl+Alt+Shift+F11`**，物理机前用户随时可一键撤除遮罩并上报 `.lost`。

核心实现与单测：[CoverageGrace.h](../../desktop/runtime/host/privacy-overlay/CoverageGrace.h) · [PrivacyOverlay.cpp](../../desktop/runtime/host/privacy-overlay/PrivacyOverlay.cpp) · [CoverageGraceTests.cpp](../../desktop/runtime/host/privacy-overlay/CoverageGraceTests.cpp) · [SessionControlCore.h](../../desktop/runtime/stream/session-control/SessionControlCore.h)
