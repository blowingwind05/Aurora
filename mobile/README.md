# Aurora 移动端（Android & iOS · Alpha）

> **当前版本**：`0.8.0`（移动端处于 **Alpha** 开发阶段，与桌面端基线版本号对齐）。

Aurora 手机和平板客户端共用 `moonlight-common-c`、Aurora Core 和内置 Tailscale。Android 用 Compose，iOS 用 SwiftUI。两端使用各自的应用资源，运行时不需要设计文档。交互约定见[移动端设计](../docs/visual-design/mobile.md)。

## 串流与设备能力

「我的设备」只展示自动发现的电脑。打开页面后可手动刷新，设备工具里可以查看和复制地址。旧版本保存的手动添加地址不再作为独立设备列出，已有的配对和逐设备偏好仍然保留。

三端共用 [AuroraCore](../shared/README.md) 的设备合并、选路顺序、编码能力计算和会话控制规则。Compose 和 SwiftUI 负责呈现，平台适配器负责网络请求、媒体播放和系统调用。

开播时优先探测局域网。地址失效且同一设备有 Tailscale 地址时，再探测后者。Android 通过本机转发租约连接，iOS 在验证宿主证书和设备 ID 后将本次会话绑定到可用地址。出画后，手机使用与桌面相同的采样、比较和冷却规则，切换路径时按原应用续接。

移动端首连通过已验证的 Tailscale 节点交换授权和宿主指纹，局域网首连也走同一身份校验。授权失败会显示原因，手机没有手动 PIN 配对入口。

前台设备页约每 3 秒复查设备。Android 重新探测局域网和在线节点，iOS 先比较节点和设备公告，变化时再刷新授权与能力。换网事件会提前唤醒检查。正在播放时使用单独的 30 秒选路周期，不依赖丢帧计时。iOS 在设备页检查 Tailscale 直连端点提供的私网 IPv4 线索，验证宿主证书和设备 ID 后更新地址。仅有中继连接时可能拿不到新的局域网地址。公网 IPv6 仅采用宿主授权应答中的候选。比较路径时核对宿主证书、设备 UUID 和当前应用。

- 设备页、Tailscale 账户和更多页面使用底栏导航。文件传输、终端和端口映射入口暂时置灰，远程开机（WOL）已停用。剪贴板只提供自动同步。在串流控制中心的「输入」中按设备开启，默认关闭。其他电源操作仍按已配对 PC 的 `system.capabilities` 开放。
- 伴生请求通过 TCP 43827 双向 TLS，使用移动端自己的客户端身份及已验证的 PC 证书指纹。传输失败时不降级到旧版明文 JSON-RPC。详见[伴生协议](../docs/protocol-design/companion.md)。
- 串流中点悬浮球展开右侧控制中心。手机播放音量默认 80%，按设备保存。关闭声音同步不会丢失音量。被控端静音、采集音量、结束时恢复声音和锁定电脑分别由[会话安全协议](../docs/protocol-design/session-safety.md)确认。
- 视频码率使用 kbps 保存，滑杆以 0.5 Mbps 为步长。网络拥塞时可临时降低码率，恢复时以用户选择为上限。性能统计显示实测接收速率及媒体路径。切屏和调整分辨率时等待实际视频帧和主机清单确认。同一连接可以发出调帧和分辨率请求，不支持或失败时保留原偏好。屏保编辑器的保存与开启遮罩是两个独立操作。
- 仅提供锁屏状态读取。移动端没有接入密码管理、自动解锁或一键解锁。界面禁用相应入口。

## 模块矩阵

桌面和手机共同使用 [shared/](../shared/README.md) 中的协议代码。720p、1080p、1440p 和 2160p 档位按远端当前屏幕比例计算，手机的铺满屏幕选项仍由平台处理。

| 目录 | 说明 |
| --- | --- |
| [`../docs/protocol-design/companion.md`](../docs/protocol-design/companion.md) | 宿主机伴生服务 `HostCompanionServer` 线协议契约（TCP `43827` over mTLS，早期独立 Go `agent/` 已退役） |
| [`core/`](core) | 跨平台移动端桥接库 `AuroraMobileBridge` 和共享库 `AuroraCore`（直接链接 `moonlight-common-c-aurora` + `enet`，内置零 OpenSSL 依赖 NIST AES-128-GCM/CBC、WOL 魔术包、二阶弹道触控与 `vkplan` WASD 疾跑轮盘解析） |
| [`tailnet/`](tailnet) | 进程内免 VPN 权限的用户态 Tailscale 引擎（多账户秒级切换、串流端口簇中继与 `127.0.0.1` 本地安全端口映射 `port-forward-*`） |
| [`android/`](android) | Kotlin、Jetpack Compose、NDK JNI、MediaCodec 和 AudioTrack |
| [`ios/`](ios) | SwiftPM、XcodeGen、SwiftUI、VideoToolbox 和通过 SwiftPM 固定版本的 libopus，当前视频路径支持 H.264 和 HEVC |

## 快速构建与验证

### 0. 初始化 `moonlight-common-c` 极薄子模块

```powershell
git submodule update --init desktop/upstream/moonlight-aurora
git -C desktop/upstream/moonlight-aurora submodule update --init moonlight-common-c/moonlight-common-c
git -C desktop/upstream/moonlight-aurora/moonlight-common-c/moonlight-common-c submodule update --init enet
```

### 1. 移动端原生桥接层 (`mobile/core`)

```powershell
cmake -S ./mobile/core -B ./mobile/obj/core-test
cmake --build ./mobile/obj/core-test
ctest --test-dir ./mobile/obj/core-test --output-on-failure
```

### 2. 内置用户态 Tailscale 与端口映射引擎 (`mobile/tailnet`)

节点、连接租约、发现和转发与桌面共用 [shared/tailnet](../shared/tailnet)。移动端只追加自己的入口和平台功能。

```powershell
pwsh -NoProfile -File ./mobile/tailnet/Build-MobileTailnet.ps1 -Runtime host-test -RunTests
pwsh -NoProfile -File ./mobile/tailnet/Build-MobileTailnet.ps1 -Runtime android-arm64 -OutputDirectory ./mobile/android/app/src/main/jniLibs
pwsh -NoProfile -File ./mobile/tailnet/Build-MobileTailnet.ps1 -Runtime android-x64 -OutputDirectory ./mobile/android/app/src/main/jniLibs
```

### 3. Android 客户端 (`mobile/android`)

```powershell
cd ./mobile/android
./gradlew testDebugUnitTest lintVitalRelease assembleDebug assembleRelease --no-daemon
android describe mobile/android/app/build/outputs/apk/debug/app-debug.apk
```

### 4. iOS 客户端 (`mobile/ios`，需 macOS + Xcode 16+)

```bash
bash ./mobile/ios/Build-iOS.sh
```
