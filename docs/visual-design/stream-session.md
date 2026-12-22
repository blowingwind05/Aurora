# 独立串流窗口

## 连接阶段

点连接后立即进入串流窗口或横屏连接页。桌面中央只保留进度环和一行当前阶段，设备名仅出现在顶栏。手机中央显示白色进度弧、固定标题“正在连接「设备名」”和次级阶段文字。依次显示选择线路、验证设备、启动远程桌面和接收画面四个阶段。按实际进度切换，可跳过已完成阶段，无最短停留时间。首帧就绪时隐藏。桌面取消保留在窗口顶栏，移动端使用半透明底的「取消连接」按钮。


[打开可交互原型](aurora-stream-preview.html) · [状态截图](#截图) · [圆角规范](visual-guidelines.md#圆角规范)

串流在独立窗口打开。窗口化时，设备、控制中心和系统窗控合为一条顶栏，共用连续的浅蓝灰底色。画面紧贴顶栏底部。

## 排列与尺寸

| 区域 | 排列与规格 |
| --- | --- |
| 窗口 | 连接页参考尺寸 1000 × 620，最小 400 × 280。首次获知视频尺寸时，保留窗口宽度，按画面比例计算视频区高度，顶栏和边框另计。窗口最多占工作区宽高的 90%，优先保持中心位置。Windows 和 macOS 的串流窗口支持边缘和四角拖动缩放。正常窗口使用系统原生缩放边框，视频区贴齐客户区左右和底部。保留顶栏拖动和系统窗控。最大化或全屏时跳过初始适配，后续切屏和画质调整不再自动缩放。尺寸为逻辑像素，随系统缩放。窗口化沿用 13 px 外圆角与 #C6D1E0 窗口轮廓，最大化和全屏用直角。 |
| 顶栏 | 高 44 px，底色 #EDF1F8。Aurora 标志与设备名使用顶栏的垂直中心。定稿 SVG 占位为 28 × 28 px，A 的实际可见轮廓约 19 × 19 px。Windows 图标占位距左侧 10 px，距设备名 6 px。macOS 图标右侧留 10 px。设备名 14 px / 600，主文字 #19283F。 |
| 设备上下文 | 左侧依次排列设备名、连接状态、显示器页签和加号。状态跟随设备名，状态区固定 94 × 28 px。浏览器式页签高 37 px，贴齐 44 px 顶栏底边。选中页签为白底，上角 10 px 圆角，底部两侧各用 11 px 的反向圆弧展开。其余顶栏区域沿用同一浅蓝灰直至底边。页签文字、图标、下箭头和关闭按钮沿页签本身的垂直中心线排列。文字 12 px，屏幕图标 14 px。加号紧跟页签组。设备名溢出用省略号，悬停可读全称。 |
| 会话控件 | 控制中心靠近右侧窗控，宽 94 px、高 32 px。连接中在其左侧提供「取消」，宽 58 px、间距 4 px。常态透明，直接呈现顶栏的 #EDF1F8。图标 16 px，悬停底色 #E8EDF4，展开时为 #E2E7EF，键盘焦点 #087CF5。 |
| Windows 窗控 | 最右保留最小化、最大化和关闭区域。原型各 46 px。实现取系统实际尺寸，拖动区限于标题栏的空白和非交互区域，窗控接系统行为。 |
| macOS 窗控 | 左侧预留约 78 px 给红黄绿按钮，以系统实际尺寸为准。设备名接在窗控后，彩色 Aurora 图标放在顶栏右端。其余会话控件与 Windows 同序。 |
| 视频容器 | 从顶栏下边缘开始，占满剩余客户区。保留帧的原始宽高比，水平与垂直居中，呈现多余空间时填 #151D2A。首帧到达前及失败时，原位置展示 #F9FAFC 占位。 |

窗口不足 760 px 时，显示器页签收成图标入口，通过同一面板切换与查看详情，加号仍紧挨在旁边。控制中心变为 32 × 32 px 的图标按钮。窗口不足 490 px 时，连接状态保留在左侧，显示为 25 × 28 px 的圆点入口，连接中的取消缩成 32 px 图标按钮。图标入口可点击或用键盘打开详情。设备名始终优先保留空间。断点以窗口客户区宽度为准。

## 三种状态

| 状态 | 顶栏 | 同一画面容器内 |
| --- | --- | --- |
| 连接中 | 状态为「连接中」，以蓝色转圈提示。控制中心暂时禁用，其左侧提供「取消」。 | 居中放 26 px 进度环与一行当前阶段。连续转圈，开启减少动态效果时用静态环与文字。 |
| 已出画 | 蓝色实心状态点和「已连接」。控制中心可用，其中包含「断开远控」。 | 首帧实际可显示时，在同一窗口、同一容器内以视频替换占位。解码器就绪或子窗口挂载成功时仍保留占位，直到真的有画面。 |
| 失败 | 暗红状态点和「连接失败」。控制中心禁用。关闭使用平台窗控，控制中心位置保持稳定。 | 可以继续尝试连接时，居中显示「连接失败」、面向用户的具体原因和「重试」。重试在同一窗口内回到连接中，旧帧退下。 |

三种状态共用同一条标题栏、操作槽位、视频容器与起始坐标。窗口在发起连接时打开一次。连接中取消或系统关闭时，取消当前连接尝试，收到晚到的首帧也不再打开窗口。确认远端设备离线时，退出串流窗口，释放鼠标并回到该设备卡片。设备卡片显示离线状态。

## 显示器页签

- 点击其他页签切换已就绪的显示器。点击当前页签打开 248 px 宽的只读详情。顶部显示远端屏幕名，能确认时标明主显示器或虚拟显示器。下方显示有来源的桌面分辨率、系统刷新率和系统缩放。窄窗与连接详情一样向窗口左缘靠齐并留 8 px。
- 显示器参数描述远端桌面。连接详情中的画面分辨率和接收帧率描述实际串流。在协议提供远端屏幕数据时才展示相应字段。[Windows 显示器详情](screenshots/stream-session/windows-display-details.png) · [macOS 显示器详情](screenshots/stream-session/macos-display-details.png)
- 加号命名为「新增虚拟显示器」。远端会话支持创建时，点击加号向被控端发起一次新增请求。等待时加号原位转圈，避免重复提交，当前画面继续播放。远端新屏幕创建成功且首帧可显示后，在加号左侧追加「虚拟屏 1」等页签并切过去。详情和无障碍名称显示完整的「虚拟显示器 1」。失败时沿用当前页签，在加号附近显示具体原因并允许重试。切换本身不改变窗口大小和画面起点。
- 本次会话创建的虚拟显示器页签右端带 ×。关闭后释放对应的远端虚拟显示器。关闭当前页签时切到左侧相邻屏幕，关闭后台页签时继续显示当前画面。常驻的物理屏幕保留。窄窗在显示器列表使用相同的 ×。正式应用等待被控端确认后移除页签，失败时保留页签并提示原因。
- 相邻未选中页签之间用 1 × 14 px 浅蓝灰短线分隔。最后一个页签未选中时，也在它与加号之间放一根短线。选中页签和悬停页签的两侧收起分隔线，保留圆脚和悬停底色的完整轮廓。
- 创建能力以被控端回报为准。会话未就绪时禁用加号。远端不支持或未启用时，说明原因。窄窗可从显示器图标打开列表，宽窗的页签超出可用空间时只在页签区滚动，加号留在末端。
- 加号、分隔线与页签内容的中心位于同一水平线上。窄窗收起页签后，加号与显示器图标同高。页签区有空间时，加号随新增向右、随关闭向左，位移约 150 ms。页签区到达宽度上限后，加号停在可见页签区右端。系统启用减少动态效果时直接到达新位置。

## 连接详情

- 连接后，「已连接」状态位显示下箭头。点击状态位，在下方左对齐展开详情面板。面板为 292 px 宽，沿用控制中心的白底、9 px 圆角和描边。窄窗在窗口左侧留 8 px，避免越界。连接中和失败时保留状态位，仅显示状态。
- 顶部用一块浅灰蓝底突出网络延迟，延迟值用 25 px，右侧显示网络质量。下方的实测参数用两列对齐，值右对齐，各行用留白分隔。参数包括画面分辨率、接收帧率、接收码率、网络丢帧、视频编码和平均解码耗时。原型数值为示例，正式应用只显示串流会话实际提供的参数。没有数据的字段隐藏。全都缺失时显示「暂无连接参数」。网络延迟以实际往返时间呈现，解码耗时单独显示。
- 正常显示蓝点「已连接」。网络质量较差时显示黄点「网络较差」，严重时显示红点「网络很差」。文字和无障碍名称随颜色更新。这两档仍是活动会话，详情保持可用。使用串流端的质量信号，瞬间波动可沿用运行时的稳定判定。[网络较差](screenshots/stream-session/windows-network-poor.png) · [网络很差](screenshots/stream-session/windows-network-bad.png)
- 再点入口、点击外部或按 Esc 收起。用 Esc 收起时焦点回到打开面板的按钮。显示器详情、连接详情和控制中心一次只展开一个。面板浮在画面上，视频起点与大小保持一致。[Windows 连接详情](screenshots/stream-session/windows-connection-details.png) · [macOS 连接详情](screenshots/stream-session/macos-connection-details.png)

## 控制中心

首页依次显示画质、声音、输入和安全。右列只放当前有用的摘要，依次取分辨率与帧率、采集音量、指针模式、隐私状态。摘要跟随确认值，画质摘要与「连接详情」的实测数据各有用途。Windows 首页在「安全」后提供「控件」分类，里面是「显示悬浮球」和「全屏时顶边呼出顶栏」。首页底部是「全屏／退出全屏」与「断开远控」。Windows 全屏悬浮球和 macOS 原生全屏的控制中心在这一区域提供「连接详情」。窗口关闭同样结束远控；点「断开远控」直接回设备页，沿用现有会话停止流程。

### 排版和导航

- 顶栏双横向滑杆图标仍为 16 px。窄窗使用图标入口，保留悬停提示与无障碍名称。[图标源文件](assets/icons/prototype/stream-control-center.svg)
- 面板从入口下方右对齐。宽 344 px、高度上限 520 px，四边沿用白底、1 px 描边和 R9。窄窗距窗口右侧 8 px，宽度降至窗口宽度减 16 px。内容超高时在面板内滚动，标题和返回箭头固定在顶部。
- 首页入口行 36 px，图标 16 px，文字 13 px，摘要 11 px。子页内容距边缘 14 px，标题行 43 px，返回箭头 18 px，和标题沿同一水平中心线排列。子页直接从设置项开始。「隐私保护」保留一处 13 px、650 字重的组标题，用于说明其下的模式选项。首页及子页的内容用留白分组，取消设置项之间的分隔线。安全页的普通设置文字、模式组和状态说明与操作入口的图标左缘对齐。带图标的操作行文字紧跟图标，输入控件与开关对齐右侧。
- 选中的单选项铺浅蓝灰 #E2E7EF。帧率用 4 个并列选项，空间不足时换行。帧率选项与视频码率行之间留 12 px。分辨率和鼠标模式沿用 Aurora 设置下拉样式，选中项为浅蓝灰底、蓝字和右侧粗对勾。[下拉菜单规范](visual-guidelines.md#设置下拉菜单) · [展开效果](screenshots/stream-session/windows-control-dropdown.png)。滑杆触控区高 20 px，滑轨高 4 px，拖动时对应读数跟手更新。开关为 32 × 18 px，所在行至少 30 px。悬停和按住时整行保持透明，键盘操作显示蓝色轮廓。
- 点击菜单外收起。Esc 从子页先返回首页，并把焦点交回原分类。首页再按 Esc 收起，焦点回到顶栏入口。弹窗关闭后回安全页与原入口。Windows 全屏可通过悬浮球打开同一面板。顶边唤出顶栏的行为遵循 Windows 偏好。

### 功能与原型状态

能力对照主仓 0268287 的 [StreamControlCenter](../../desktop/app/qml/stream/StreamControlCenter.qml)、[StreamControlPreferences](../../desktop/app/qml/stream/StreamControlPreferences.qml)、[StreamPanel](../../desktop/app/qml/stream/StreamPanel.qml)、[Windows 会话窗口](../../desktop/app/qml/stream/NativeSessionWindow.qml) 与 [macOS 会话控件](../../desktop/app/qml/stream/MacStreamControls.qml)。原型里的回执、设备和音量属于示例。

| 位置 | 控件和生效时机 | 原型怎么验收 |
| --- | --- | --- |
| 画质 · 串流画面 | 分辨率含「跟随被控端」与 720p、1080p、1440p、2160p。帧率为 30、60、120、144 FPS。在当前连接内调整，无法应用时保留原画面。 | 改帧率或分辨率，观察选中值和首页摘要立即换成新值。收到失败回执时退回上一次确认的值。 |
| 画质 · 码率 | 拖动时滑块与 Mbps 数值跟手。松手或用键盘更改后停在提交值，应用失败时才退回上一次确认的码率。客户端和协议允许的最高设置值为 150 Mbps。即时上限来自会话回报的 `liveVideoBitrateLimit`，未获得回报时隐藏即时上限。超出即时范围时保留原码率。 | 默认会话示例回报 150 Mbps，可拖到最右验证即时路径。「兼容设置下次连接」示例隐藏即时上限。 |
| 画质 · 自适应码率 | 仅在串流控制中心显示，默认开启。弱网临时降码率，恢复时以手动值为上限。 | 关闭后恢复手动目标。 |
| 画质 · 色度采样与 HDR | 色度采样使用 4:2:0 和 4:4:4 两项。HDR 在下方开关区独占一行，与自适应码率平级。 | 编解码自动协商，实际格式显示在连接详情。见[格式协商原型](video-negotiation.md)。 |
| 声音 · 当前串流音量 | 固定请求立体声，不提供声道切换。不可用时禁用滑杆并显示「暂不可用」。`audioGain.available` 时显示 0–100% 采集音量。调的是主控收到的声音。用 `writable`、`pending` 和回执驱动滑杆与状态文案。 | 调到 72% 观察独立的音量回执。旧版被控端场景隐藏该滑杆。 |
| 声音 · 兼容静音 | 只有即时静音不可用且 `remoteAudioMuted` 确认可写时，才显示「远端扬声器静音」及「下次连接生效」。即时静音入口统一在安全页。 | 切「旧版被控端」可见；完整能力和能力暂未确认场景不出现。 |
| 输入 · 指针 | 「鼠标模式」下拉在「桌面指针」「锁定鼠标（相对）」间切换，选中项右侧保留对勾。释放按钮和快捷键由 `canReleaseMouse`、`mouseCaptured`、`releaseMouseShortcut` 决定。 | macOS 可点「释放当前鼠标」。Windows 模拟锁定时提示释放组合键。 |
| 输入 · 剪贴板和鼠标偏好 | 剪贴板默认开启，按设备保存，同步能力异常在开关下反馈。交换左右键和反转滚轮单独分组，按 `inputSettingsApplyDuringSession` 决定是否注明下次生效。 | 切到「剪贴板通道不可用」，观察提示仍允许保存偏好。Windows 样例注明下次连接，macOS 样例即时生效。 |
| 安全 · 会话安全 | 依次是「远程结束后自动锁屏」「被控端静音」「结束后恢复被控端声音」。分别读 `lockAvailable`、`muteAvailable`、`keepMutedAvailable`。关掉最后一项后，已静音的远端在会话结束时保持静音。 | 「无法保持静音」只禁用第三项；「状态暂未确认」整组暂不可操作，隐私和自动解锁按各自能力处理。 |
| 安全 · 隐私保护 | 切换时立即显示所选保护模式。按 `displayOffSupported` 隐藏不支持的关屏选项；仅支持默认屏保时保留模式切换，样式编辑置灰。设置屏保用左侧图片图标，右侧箭头贴齐操作列。 | 「不支持关闭显示器」「仅支持默认屏保」「切换模式失败」分别验证。编辑器流程见[设置隐私屏保](stream-privacy-screen.md)。 |
| 安全 · 自动解锁 | 默认关闭，按设备存储。仅本机安全存储保存密码。首次开启且未保存密码时，直接打开「设置解锁密码」。确认保存后开启自动解锁，取消或保存失败时保留关闭状态。已有密码时直接切换开关。密码入口左侧使用钥匙图标，右侧保留进入箭头。安全页通过「设置／更新解锁密码」区分状态，解锁结果与错误按需显示。入口根据 `hasUnlockPassword` 切换「设置／更新解锁密码」，已保存密码从不回填。输入遮盖时显示眼睛图标，显示明文时切换为划线眼睛，关闭或重开弹窗恢复遮盖。已有密码时，更新窗口底部左侧显示红字「清除密码」。清除后同时关闭自动解锁。 | 原型只模拟已保存状态。验收首次开启自动弹窗、取消后仍关闭、保存后开启，以及已有密码时直接开启。弹窗使用测试文字，无真实凭据存储。[密码窗口](screenshots/stream-session/unlock-password.png) · [更新与清除](screenshots/stream-session/unlock-password-update.png) |
| 会话操作 | 全屏恢复入口保留双折角图标。断开后结束会话，不能再操作旧会话的控件。 | Windows 可从悬浮球打开全屏菜单与连接详情。macOS 从全屏顶栏进入，控制中心也提供连接详情。退出后恢复原窗口布局。 |

### 锁屏时的一键解锁

当前被控设备已确认锁屏、主控端已为该设备保存解锁密码、自动解锁关闭时，在主控串流画面底部显示一个白底黑字的「一键解锁」按钮，文字左侧放开锁图标。点击后只发起一次手动解锁，按钮显示「正在解锁…」。确认已解锁后收起入口，失败时保留入口并允许重试。会话结束、锁屏状态消失、密码清除或自动解锁开启时收起入口。

[直接体验锁屏示例](aurora-lock-preview.html) · [画面效果](screenshots/stream-session/windows-manual-unlock.png)。原型使用模拟锁屏状态和已保存标记。切换顶部「锁屏场景」可复现解锁失败。

### 等待、失败与能力

| 状态 | 呈现和操作 |
| --- | --- |
| 可以操作 | 静态显示确认值和可用控件。常态无需反复出现「已应用」。 |
| 正在应用 | 设置立即显示最新选择，等待期间仍可操作。同一项只保留最后一次选择，旧回执不覆盖新选择。最终失败才回退并短暂提示。 |
| 成功 | 画质应用成功后将当前显示值确认为已生效，并恢复相关控件的操作。仅改变启动偏好时，保留「下次连接生效」说明。其他设置的简短成功提示可自动收起。画面实际参数在「连接详情」查看。 |
| 明确不支持 | 对应项置灰并给出具体原因。被控端没有关屏能力时，隐私模式选项中隐藏关屏。清楚区分被控端扬声器静音与采集音量。 |
| 暂未确认 | 后台自动复查，不显示等待回执的文案。保留其余分组的可用操作。收到明确的能力结果后刷新操作状态。 |
| 失败 / 断线 | 回到上一次确认的值，在对应项或组内显示原因并允许重试。断线取消等待，忽略旧会话的晚到回执。被控端拒绝在屏保遮挡中重连时，说明需要先退出屏保。 |

## 鼠标与全屏
- 每次新会话以「桌面指针」开始。窗口化时指针可以自由进出视频区。仅在实际视频显示矩形内将坐标映射到远端，进入黑边、顶栏或离开窗口后交还本地应用。
- 可选「锁定鼠标（相对）」。「桌面指针」与此项互斥。选中锁定后，下一次点击画面才抓取，失焦、菜单出现、断开或切回桌面指针时立即释放。Windows 当前释放组合键为 `Ctrl+Alt+Shift+Z`，锁定时在菜单底部提示。菜单仍可使用键盘打开。
- 进入全屏后，视频占满同一窗口。退出全屏使用双折角图标并恢复之前的窗口大小或最大化状态。若本地控件持有键盘焦点，Esc 先处理已打开的菜单，再退出全屏。[退出全屏图标](assets/icons/keyline/fullscreen-exit-2.svg) · [菜单截图](screenshots/stream-session/fullscreen-exit.png)
- macOS 串流窗口的绿灯和控制中心的「全屏」都会收起会话顶栏。点「退出全屏」后恢复串流窗口和顶栏。[macOS 全屏菜单](screenshots/stream-session/macos-controls-fullscreen.png)
- Windows 若以独立原生子窗口承载视频，菜单、提示和全屏控件用可盖住该视频的原生弹层呈现。占位和失败界面在视频不可见时显示在同一容器，不依赖把普通控件画在视频子窗口上面。

### Windows 全屏悬浮球

- 「显示悬浮球」默认开启。已连接且顶栏收起时，在右上显示 42 × 42 px 的悬浮球。沿用 R13、#F7F9FD 底色和控制中心滑杆图标，初始位置距顶边和右边各 12 px。离开全屏或会话结束时隐藏。顶栏显现时使用顶栏入口。关掉悬浮球会立刻隐藏球，已展开的面板留在原位，可以直接改回来。
- 点击悬浮球打开控制中心。从底部「连接详情」直接换成球旁的详情面板，顶栏继续收起。连接详情沿用实测参数和缺失值规则。从控制中心进入时，详情左上角的返回按钮和 Esc 都回到控制中心，焦点回到「连接详情」入口。从顶栏连接状态直接打开时，Esc 关闭详情。再次点击悬浮球或点击外部可收起当前面板。屏保或密码弹窗关闭后回到打开它的入口与安全页。
- 按下后以全局指针位移计算拖动。少于 5 px 视为点击，达到阈值立即跟手移动并收起已打开的球旁面板。悬浮球拖动时限于屏幕内，四边至少留 12 px。松手后先停留 500 ms，再以约 180 ms 吸附到最近的左边、右边或底边。等待期间再次拖动或打开面板会取消这次吸附，顶边不纳入吸附。开启减少动态效果时直接到位。吸附后收成贴边把手，侧边把手为 18 × 42 px，底边为 42 × 18 px。移入、键盘聚焦或打开面板时展开为 42 × 42 px。鼠标移开且面板关闭后自动收起。
- 控制中心与连接详情共用同一避边规则。浮层与球间距 6 px，球在左半屏时左缘与球对齐，右半屏时右缘与球对齐。下方可容纳时向下打开。下方不足且上方更宽裕时向上打开。浮层至少距屏幕边缘 8 px，空间不足时仅浮层内滚动。

[默认悬浮球](screenshots/stream-session/windows-fullscreen-orb.png) · [球旁连接详情](screenshots/stream-session/windows-fullscreen-orb-details.png) · [左下拖动与向上展开](screenshots/stream-session/windows-fullscreen-orb-drag.png) · [吸附底边](screenshots/stream-session/windows-fullscreen-orb-snap.png) · [贴边收纳](screenshots/stream-session/windows-fullscreen-orb-stowed.png)

### Windows 顶边呼出顶栏

「设置 → Aurora 窗口」提供「全屏时顶边呼出顶栏」，默认开启并保存。打开时，指针进入顶部 2 px 感应区可呼出顶栏，离开后重新收起。关掉时立即取消顶边感应层，视频顶部可以正常点击；已经打开的 Windows 全屏会话同步应用该设置。悬浮球仍可打开控制中心和连接详情。macOS 使用现有的全屏唤出方式。

Windows 在窗口化与全屏时都可从「控制中心 → 控件」调整这两个开关，并保留上次选择。[分类页](screenshots/stream-session/windows-fullscreen-controls-page.png)。两项都关掉且菜单已收起时，可用释放组合键唤出顶栏，或退出全屏后从窗口化控制中心的「控件」重新开启。顶边呼出偏好与主界面「设置 → 界面 → Aurora 窗口」共用，打开的串流原型即时同步。[开关效果](screenshots/stream-session/windows-fullscreen-top-bar-setting.png)

原型中的平台、网络质量和状态切换器位于窗口外。加号和 × 模拟新增与关闭虚拟显示器，主屏使用用户提供的晴空山谷图，虚拟屏使用冰湖钢琴图。显示器与连接详情使用示例数据。[壁纸素材](assets/README.md#设备壁纸)

## 截图

- 浏览器式显示器页签 [Windows 顶栏](screenshots/stream-session/windows-browser-tabs.png) · [macOS 顶栏](screenshots/stream-session/macos-browser-tabs.png)
- 多页签与分隔线 [Windows 顶栏](screenshots/stream-session/windows-tab-dividers.png) · [macOS 顶栏](screenshots/stream-session/macos-tab-dividers.png)
- 控制中心子页 [Windows 画质](screenshots/stream-session/windows-control-quality.png) · [Windows 声音](screenshots/stream-session/windows-control-audio.png) · [Windows 输入](screenshots/stream-session/windows-control-input.png) · [鼠标模式展开](screenshots/stream-session/windows-mouse-mode-dropdown.png) · [macOS 画质](screenshots/stream-session/macos-control-quality.png) · [macOS 声音](screenshots/stream-session/macos-control-audio.png) · [macOS 输入](screenshots/stream-session/macos-control-input.png)
- 控制中心安全页 [Windows 完整能力](screenshots/stream-session/windows-control-safety.png) · [macOS 无法保持静音](screenshots/stream-session/macos-control-safety-limited.png) · [Windows 窄窗](screenshots/stream-session/windows-control-narrow.png) · [macOS 窄窗](screenshots/stream-session/macos-control-narrow.png)
- 控制中心反馈 [画质切换期间](screenshots/stream-session/windows-control-quality-pending.png) · [画质应用失败](screenshots/stream-session/windows-control-quality-failed.png) · [安全更改失败](screenshots/stream-session/windows-control-safety-failed.png) · [安全状态暂未确认](screenshots/stream-session/windows-control-safety-unconfirmed.png) · [旧版扬声器静音](screenshots/stream-session/windows-control-audio-legacy.png)
- Windows [连接中](screenshots/stream-session/windows-connecting.png) · [已出画](screenshots/stream-session/windows-connected.png) · [新增屏幕](screenshots/stream-session/windows-added-display.png) · [连接失败](screenshots/stream-session/windows-failed.png) · [控制中心](screenshots/stream-session/windows-controls.png) · [连接详情](screenshots/stream-session/windows-connection-details.png)
- macOS [连接中](screenshots/stream-session/macos-connecting.png) · [已出画](screenshots/stream-session/macos-connected.png) · [新增屏幕](screenshots/stream-session/macos-added-display.png) · [连接失败](screenshots/stream-session/macos-failed.png) · [控制中心](screenshots/stream-session/macos-controls.png) · [连接详情](screenshots/stream-session/macos-connection-details.png)

密码弹窗不展示设备名称。标题下直接放输入框，不额外显示说明或重复标签，输入框保留无障碍名称。已有密码时，左下角的「清除密码」使用红色纯文字，常态、悬停和按下均无底色及边框，悬停和按下时仅加下划线。
