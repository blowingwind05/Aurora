# Aurora 移动端（Android & iOS · Alpha）

> **当前版本**：`0.8.0`（移动端处于 **Alpha** 开发阶段，与桌面端基线版本号对齐）。

Aurora 手机和平板客户端共用 `moonlight-common-c`、Aurora Core 和内置 Tailscale。Android 用 Compose，iOS 用 SwiftUI。两端使用各自的应用资源，运行时不需要设计文档。交互约定见[移动端设计](../docs/visual-design/mobile.md)。

## 串流与设备能力

- 设备页、Tailscale 账户和更多页面使用底栏导航。文件、剪贴板、终端和电源操作以已配对 PC 的 `system.capabilities` 为准。当前桌面端未开放终端。端口映射独立使用内置组网服务。
- 伴生请求通过 TCP 43827 双向 TLS，使用移动端自己的客户端身份及已验证的 PC 证书指纹。传输失败时不降级到旧版明文 JSON-RPC。详见[伴生协议](../docs/protocol-design/companion.md)。
- 串流中点悬浮球展开右侧控制中心。手机播放音量默认 80%，按设备保存。关闭声音同步不会丢失音量。被控端静音、采集音量、结束时恢复声音和锁定电脑分别由[会话安全协议](../docs/protocol-design/session-safety.md)确认。
- 视频码率使用 kbps 保存，滑杆以 0.5 Mbps 为步长。切屏时等待实际视频帧和主机清单确认。屏保编辑器的保存与开启遮罩是两个独立操作。
- 仅提供锁屏状态读取。移动端没有接入密码管理、自动解锁或一键解锁。界面禁用相应入口。

## 模块矩阵

| 目录 | 说明 |
| --- | --- |
| [`../docs/protocol-design/companion.md`](../docs/protocol-design/companion.md) | 宿主机伴生服务 `HostCompanionServer` 线协议契约（TCP `43827` over mTLS，早期独立 Go `agent/` 已退役） |
| [`core/`](core) | 跨平台纯 C17 核心库 `libauroracore`（直接链接 `moonlight-common-c-aurora` + `enet`，内置零 OpenSSL 依赖 NIST AES-128-GCM/CBC、WOL 魔术包、二阶弹道触控与 `vkplan` WASD 疾跑轮盘解析） |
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

### 1. 跨平台 C17 原生核心 (`mobile/core`)

```powershell
cmake -S ./mobile/core -B ./mobile/obj/core-test
cmake --build ./mobile/obj/core-test
ctest --test-dir ./mobile/obj/core-test --output-on-failure
```

### 2. 内置用户态 Tailscale 与端口映射引擎 (`mobile/tailnet`)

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
