# 协议验收与测试矩阵

[协议总览](README.md) · [连接与会话授权](connection.md) · [即时码率与实时画质](live-bitrate.md) · [会话安全与隐私保护](session-safety.md)

本篇把当前**已落地的自动化测试覆盖**与**仍需真实双机硬件补齐的实测项**清晰拆开，并保留核心协议门禁项的追踪记录。

---

## 一、自动化测试覆盖（CI 与本地离线回归）

### 1. Windows 自动化套件（支持 Qt5 / Qt6 离线回归与 CI）

| 测试目标 / 脚本 | 覆盖范围 | 入口 |
| --- | --- | --- |
| **`SessionControlTests`**（`aurora_session_control_tests`） | 跨平台 `SessionControlCore` 四大状态机：码率查询/设置/退避、Display Barrier 切换与热改分辨率/FPS、输入释放显式确认（`released` / `release-denied` / 超时兜底）、隐私模式与素材编辑器、安全开关与采集音量并发恢复。 | [SessionControlTests.cpp](../../desktop/runtime/stream/session-control/tests/SessionControlTests.cpp) |
| **`SupervisorTests`**（`AuroraSessionSupervisorTests`） | 会话监督全生命周期：弱网 8 秒计时清零、局域网回迁发现与冷却、换路安全交接、缺少指纹/强制停流、断链恢复、热调画质回退重协商、macOS 隐私否决与未请求退出码。 | [SupervisorTests.cpp](../../desktop/app/src/session/tests/SupervisorTests.cpp) |
| **`ControlTest`** | `ControlAdapter` 路由与租约复核、活动播放控制通道（`aurora-control/1`）分派与回退、响应大小上限与超时、码率/安全/隐私/显示/素材协议报文校验与错误码归类。 | [ControlTest.cpp](../../desktop/app/src/adaptors/stream/control/tests/ControlTest.cpp) |
| **`StreamTests`**（`AuroraNativeStreamTests`） | `StreamProcess` 进程启停、Windows Job Object 绑定、`stderr` 64 KiB 环形尾缓冲截断、超长行省略以及私钥/令牌/URL 凭据脱敏规则。 | [StreamTests.cpp](../../desktop/app/src/adaptors/stream/tests/StreamTests.cpp) |
| **`HostCompanionTests`** | 宿主机伴生服务 `HostCompanionServer`（TCP `43827`）：缺证/错指纹拒启、强制 mTLS 握手、未配对/过期/禁用客户端拒绝（含 `ping` 拦截）、剪贴板敏感格式防护、沙箱路径防逃逸与 JSON-RPC 2.0 严格词法校验。 | [HostCompanionTests.cpp](../../desktop/app/src/adaptors/host/companion/tests/HostCompanionTests.cpp) |
| **`CoverageGraceTests`**（`AuroraPrivacyCoverageTests`） | UIAccess 隐私遮罩 `CoverageGrace` 逻辑：2.8 秒宽限内自愈重置（`heal`）、宽限耗尽退出（`timeout`）、丢失 `WDA_EXCLUDEFROMCAPTURE` 零宽限立即退出（`affinity`）。 | [CoverageGraceTests.cpp](../../desktop/runtime/host/privacy-overlay/CoverageGraceTests.cpp) |
| **`AuroraUpstreamBitrateTests`** & **`AuroraPrivacyImageTests`** | 共享码率状态机与四版 NVENC 模拟回调、开销扣除对齐；Windows WIC 隐私素材解码、不透明度逐像素校验、共享内存像素交接格式。 | [BitrateTests.cpp](../../tests/upstream-bitrate/BitrateTests.cpp) · [PrivacyImageTests.cpp](../../tests/windows-privacy-image/PrivacyImageTests.cpp) |
| **QML 界面测试套件（11 项）** | `tests/qt-ui/tst_*.qml`：桌面视觉态、电源控制、失焦静音、宿主重启、Mac 顶栏与串流壳、菜单悬停、隐私屏保编辑器、Windows 串流全屏与 Sunshine 联动。 | [Replay.ps1](../../tests/qt-ui/Replay.ps1) |
| **双向 TLS 回环脚本** | `Test-PinnedStreamerAccess.py --check-session-controls`：空宿主缓存下 IPv4 / IPv6 回环双向 TLS 校验、`ClientProof` OpenSSL 验签、错指纹/错 UUID 拒发控制 POST、已认证 404 与 `unavailable` 区分。 | [Test-PinnedStreamerAccess.py](../../tests/runtime-entry/Test-PinnedStreamerAccess.py) |

### 2. macOS 自动化与 GitHub Actions 流水线（`arm64` & `x64`）

[build-macos.yml](../../.github/workflows/build-macos.yml) 与 [verify-native-macos.yml](../../.github/workflows/verify-native-macos.yml) 在 `macos-15`（arm64）与 `macos-15-intel`（x64）原生 runner 上执行：

- **全组件源码校验与深度签名检查**：核验 Moonlight / Sunshine 子模块锁定提交与 `SOURCE.txt`，对 `Aurora.app` 与 `AuroraHost.app` 执行 `codesign --verify --deep --strict`、`lipo` 架构核对、`otool` 动态库与 `@rpath` 闭环扫描，以及纯净环境下的 `--check-native` 与 `--aurora-runtime-info` 探针。
- **QML Chrome 套件（4 项）**：`tst_MacStreamChrome.qml`、`tst_MacConnectedTitleBar.qml`、`tst_PrivacyScreensaverEditor.qml`、`tst_HostRestart.qml`。
- **6 项原生 Cocoa 窗口与工具栏集成测试**（[tests/qt-macos-stream-toolbar/CMakeLists.txt](../../tests/qt-macos-stream-toolbar/CMakeLists.txt)）：
  1. `MacStreamToolbarCocoa`：SDL/Metal 窗口内 44pt Qt 顶栏布局、Cocoa 坐标点击、F6/Space 本地焦点拦截、素材编辑器、音频增益恢复与原生回退。
  2. `MacStreamFullscreenCocoa`：原生绿色全屏与沉浸全屏往返切换，验证 SDL 窗口与 Metal 视图复用。
  3. `MacStreamUnconfirmedSafetyCocoa`：启动期安全状态未确认时的自动补读、并发写与重试确认。
  4. `MacStreamRememberedSettingsCocoa`：等待宿主安全就绪后再恢复记忆偏好，以及关屏后自动跟随虚拟显示器刷新顶栏。
  5. `MacMainTitleBarCocoa`：主窗口原生交通灯垂直居中对齐与全屏往返恢复。
  6. `MacConnectionTitleDragCocoa`：连接页/失败页空白标题栏拖拽交接，以及首帧出画后无缝复用同一原生窗口与 Metal 渲染视图。

### 3. 网络中继、配对与宿主管理离线测试

- **AuroraTailnet（Go）**：[relay_test.go](../../desktop/tailnet/relay_test.go)、[pair_source_test.go](../../desktop/tailnet/pair_source_test.go)、双节点真实 DERP + 本地控制面认证通道集成测试 [node_integration_test.go](../../desktop/tailnet/node_integration_test.go)。
- **配对与宿主管理**：[PairingClientFixtures.cpp](../../desktop/app/src/pairing/client/PairingClientFixtures.cpp)、[HostAdminClientTest.cpp](../../desktop/app/src/adaptors/host/admin/tests/HostAdminClientTest.cpp)、系统 Tailscale 与配对宿主单测。

---

## 二、仍需真实双机硬件补齐的验收项

自动化测试已覆盖协议解析、状态机边界、mTLS 回环与打包完整性，但以下依赖真实物理硬件、网卡与驱动的行为仍需在两机环境中实测签收：

| 类别 | 待实测场景 | 关注指标 / 通过标准 |
| --- | --- | --- |
| **真实多路径与切网** | 真实公网 IPv6 直连；播放中插拔网线 / 切换 Wi-Fi 触发断链恢复与局域网自动回迁；跨设备连续换路。 | 切网后无感 `/resume` 原应用、无残余旧租约、不误触隐私拦截。 |
| **冷启动时延基线** | 局域网 / 系统 Tailscale / 内置 Tailscale 三条路径，分别在宿主冷启动与已就绪状态下实测。 | 记录并对比「点击 → 配对复核 → RTSP 建立 → 首帧呈现」的 P50 / P90。 |
| **真实 NVENC 码率与热画质** | 支持与不支持动态 CBR 重配置的 Windows 显卡实测：150 Mbps 上限内连续拖拉码率、原地热切分辨率与 `30/60/120/144 FPS`（含跟随被控端）。 | 画面连续无花屏卡死，超限或不支持时顺滑回退重协商，鼠标落点零偏移。 |
| **跨端真机切屏** | Windows 主控连 Mac、Mac 主控连 Mac、双端连 Windows 虚拟扩展屏（增删多块并切屏）。 | Display Barrier 与鼠标坐标映射准确，结束会话自动回收虚拟屏。 |
| **隐私遮罩与锁屏服务** | `AuroraPrivacySetup.exe` 真实签名安装、UIAccess 令牌验真、Windows 物理屏/控制端双视角实拍、锁屏受保护服务模式（`AuroraHostService`）下遮罩丢失断流验证；macOS 隐私屏保与调度中心/Space 切换双机实测。 | 物理屏全程不漏桌面，控制端画面不含遮罩层，异常断流与热键 `Ctrl+Alt+Shift+F11` 立即生效。 |

---

## 三、协议合并门禁追踪（原审计 P1 / P2 项）

下表保留历次协议评审确立的核心不变量，作为持续回归门禁：

| 级别 | 协议不变量 | 当前落地状态与锚点 |
| --- | --- | --- |
| **P1** | **寻址与控制目标严格同源**：`list`、播放与控制必须绑定同一 UUID、精确端点与固定证书指纹，禁止直连回退到缓存旧地址。 | 已在直连、公网 IPv6 与中继路径统一强制固定指纹校验（[ControlAdapter.cpp](../../desktop/app/src/adaptors/stream/control/ControlAdapter.cpp) · [Test-PinnedStreamerAccess.py](../../tests/runtime-entry/Test-PinnedStreamerAccess.py)）。 |
| **P1** | **会话所有权与撤销复核**：控制请求校验客户端证书与唯一活动串流所有权；停流/解绑/禁用立即阻断在途变更。 | 已落地活动串流证书匹配与编码/音频线程执行前复核；将码率令牌改由 `/launch` 响应下发的 v3 提案暂缓，待后续整体升级时同步验证。 |
| **P1** | **单槽并发与原子 `revision`**：防旧请求乱序覆盖新值、区分驱动超时后的 `pending` 与 `expired`、仅按对应 ACK 保存偏好。 | 已在 [HostControl.h](../../desktop/protocol/bitrate/HostControl.h) 与 [BitrateSessionController.cpp](../../desktop/runtime/stream/session-control/BitrateSessionController.cpp) 实现并覆盖离线回归。 |
| **P1** | **明确缺能力与暂态严格分离**：区分经固定证书验真的旧宿主 404 / `unsupported` 与编码器重建 `unavailable` / 网络超时，未知能力先查再决。 | 已在 `ControlAdapter` 与 `SessionControlCore` 分离处理并加入指数退避重查。 |
| **P2** | **统一配对 POST 与预算算法**：初始 RTSP 协商与实时调整复用 `adjusted_encoder_kbps`；伴生与会话控制共用标准 mTLS 与长度上限。 | 预算算法已合二为一（[HostControl.h](../../desktop/protocol/bitrate/HostControl.h#L107)），会话控制统一经活动播放通道或受限适配器收发。 |

---

## 四、历史审计快照（可追溯基线）

- 初始协议审计基线提交：`ea421b0b4af9eeb51474696aba64c70c36f7d62f`（2026-11-25），后续演进已直接收编至主仓子模块（`desktop/upstream/moonlight-aurora` 与 `desktop/upstream/sunshine-aurora`）及第一方 `desktop/protocol/`、`desktop/runtime/` 目录。
- 历史参考补丁摘要（归档留痕）：
  - Moonlight `0029-aurora-live-bitrate.patch` SHA-256：`792e41af871ca383d9b97faf72f30e1ec6926e7102ab26668aeb75eea27b6485`
  - Sunshine 主仓 `0015-aurora-windows-live-video-bitrate.patch` SHA-256：`24f5a2ed852d5482a0b5df101886295bccc6b0ed3e0a3db259b279efdf635cdc`
  - Sunshine 外部候选 `Aurora-sunshine-live-bitrate-ea421b0.patch` SHA-256：`50a2351a30fa9ca07b01d27309553e7173b8a37aef04ed3367d1f0c8f8720640`
