# Qt Quick 串流顶栏

将 `StreamSessionChrome` 放在串流窗口客户区的画面层之上，尺寸覆盖整个客户区。窗口化时图像层从 `contentTop` 开始。全屏时 `contentTop` 为 0，工具栏和菜单覆盖画面，图像层保持原位。设计和尺寸见[独立串流窗口](../../../../docs/visual-design/stream-session.md)及[圆角规范](../../../../docs/visual-design/visual-guidelines.md#圆角规范)。

```qml
import "qml/stream" as Stream

Stream.StreamSessionChrome {
    id: chrome
    anchors.fill: parent
    deviceName: session.deviceName
    phase: session.phase
    displays: session.displays
    activeDisplayId: session.activeDisplayId
    onDisplayRequested: function(displayId) { session.requestDisplay(displayId) }
}
```

使用支持自定义控件的 Quick Controls 样式，例如 Qt 5.15 与 Qt 6.6 都提供的 Fusion。平台窗口负责系统窗控、拖动、窗口外框和原生视频层的叠放。窗口化使用 `leadingWindowInset` 和 `trailingWindowInset` 提供系统窗控占用的逻辑像素。macOS 默认在右侧显示品牌图标。窗口宿主同步 `maximized`、`fullScreen` 及 `reduceMotion`。全屏时上缘悬停可唤出顶栏，宿主也可绑定 `revealControls` 或调用 `focusControls()`。宿主观察 `panelOpen` 和 `controlsVisible` 来协调本地鼠标释放、焦点和按键转发。串流画面存放在独立原生子窗口时，宿主需要为浮层提供适合该平台的叠放方式。

## 状态与操作

| 输入 | 约定 |
| --- | --- |
| `phase` | `Connecting`、`Connected`、`Failed`。首帧可显示后才传入 `Connected`。 |
| `networkQuality` | `Normal`、`Poor`、`Bad`，使用串流端已经判定的网络质量。 |
| `connectionMetrics` | 已格式化的字符串。键为 `latency`（往返时间）、`resolution`、`frameRate`、`bitrate`、`networkLoss`、`codec`、`decodeTime`。可以省略任何未提供的指标。 |
| `displays` | 数组，每项有唯一且稳定的字符串 `id`、完整 `name` 和布尔值 `ready`。可选 `shortName`、`kind`、`resolution`、`refreshRate`、`scale`，详情值为已格式化的字符串。宿主仅为本次会话创建且可移除的项设置 `removable: true`，移除等待确认时设置 `removalPending: true`。 |
| `activeDisplayId` | 已确认能显示的当前屏幕。宿主确认创建、切换、释放和关闭活动屏时的回退屏后发布快照。 |
| `canCreateDisplay` 等 | 宿主报告创建能力、`createDisplayUnavailableReason`、`creatingDisplay` 及 `displayActionError`。错误文案由宿主清除。`canCancel`、`canDisconnect`、`canSetFullScreen` 同样由宿主授予。 |

会话操作使用 `cancelRequested()`、`disconnectRequested()`、`displayRequested(string displayId)`、`createDisplayRequested()`、`removeDisplayRequested(string displayId)` 和 `fullScreenRequested(bool enabled)`。宿主接受创建或移除请求时应立即回报等待状态，并在运行时确认后更新显示器快照。处理函数也应拒绝重复或已过期的请求。

传入新的 JS 对象或数组发布快照，以触发 QML 更新。每个控制项的 `writable` 由宿主明确传入，`value` 表示已确认值。离散项还需传 `options: [{value, label, enabled}]`，其中 `enabled` 可省略。码率项传 `minimum`、`maximum` 和 `step`，单位均为 kbps。未提供的选项、数值和开关显示为不可用。画质和声道提交后立即显示候选值。宿主通过 `pendingPreferences` 发布在途值，确认后一次更新偏好和等待状态，失败时恢复确认值，并用 `videoSettingsErrorKey` 定位说明。码率拖动时实时预览，松手或键盘提交后同样等待回执；`bitrateError` 在滑杆下显示。

### 控制中心的画质设置

画质页提供分辨率、帧率、色度采样和码率。自适应码率和 HDR 在独立开关区。系统自动选择编解码路径。自适应码率以用户设定的码率为恢复上限，临时下调不覆盖用户偏好。

Windows NVENC 原地调整码率。Windows QSV、AMF、MF 和软件编码器，以及 macOS VideoToolbox 和软件编码器，均由候选编码器等待 IDR 帧后接手。等待可跨多个输入帧，界面以宿主确认为准。普通拒绝时恢复已确认值并继续播放，不重连。格式切换失败时在原会话内恢复上一组已确认参数。重新配置视频管线不重新启动播放器。详见[即时码率与实时画质协议](../../../../docs/protocol-design/live-bitrate.md)。各编码器仍待真机验收。

### 设置与请求信号

| 输入 | 请求信号 | 生效时机 |
| --- | --- | --- |
| `preferences.resolution`、`frameRate`、`bitrate` | `resolutionRequested(string resolution)`、`frameRateRequested(int fps)`、`bitrateRequested(int kbps)` | 当前会话，等待热调确认 |
| `preferences.hdr` | `hdrRequested(string value)` | on / off，与色度共同选择编解码格式 |
| `preferences.chroma` | `chromaRequested(string value)` | 4:2:0 / 4:4:4，会话内提交并等待呈现确认 |
| `adaptiveBitrateEnabled` | `adaptiveBitrateEnabledRequested(bool enabled)` | 当前会话，自动调整依赖宿主码率控制能力 |
| `remoteAudioMuted` | `remoteAudioMutedRequested(bool muted)` | 播放固定为立体声；兼容静音在下次连接生效 |
| `preferences.swapMouseButtons`、`reverseScroll` | `swapMouseButtonsRequested(bool enabled)`、`reverseScrollRequested(bool enabled)` | 下次连接 |
| `privacyScreen` | `privacyModeRequested(string mode)` | 当前会话 |

宿主将启动参数写入现有偏好存储。如果映射到 `audio-on-host`，远端扬声器静音与该偏好布尔值方向相反。隐私保护在状态未知时传入 `null`，状态确认后传入 `{mode, writable, displayOffSupported}`。`mode` 为 `off`、`display-off` 或 `screensaver`。`displayOffSupported` 为 `false` 时隐藏关闭显示器的选项。使用 `privacyScreenMessage` 说明等待或失败原因。串流默认使用桌面指针。

## 离线验收

在仓库根目录运行 Qt Quick 界面测试。

```powershell
pwsh -NoProfile -File ./tests/qt-ui/Replay.ps1
```

可用 Qt 5.15 的 `qmlscene tests/qt-ui/previews/Preview.qml` 浏览静态素材和演示数据。将窗口调整至 1000 × 620、760、759、490、489 和 400 × 280，查看页签圆脚、分隔线、留白、菜单对齐及滚动。用 Tab、Enter 和 Esc 操作。预览里的系统窗控区域按平台留白，系统行为由实际宿主提供。

`icons/` 中的七个 SVG 来自[串流原型](../../../../docs/visual-design/aurora-stream-preview.html)的内联图标。其余图标和品牌图从 `desktop/Assets` 随应用分发。
