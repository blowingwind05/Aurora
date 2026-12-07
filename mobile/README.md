# Aurora 移动端（Android & iOS · Alpha）

> **当前版本**：`0.8.0`（移动端处于 **Alpha** 开发阶段，与桌面端基线版本号对齐）。

Aurora 移动端采用 **「超薄 `moonlight-common-c` 媒体管线 + 宿主机 mTLS 伴生服务（[`AURORA/AGENT/1`](../docs/protocol-design/companion.md)）+ 免 VPN 用户态 `Tailscale tsnet` 组网」** 架构。详见 [移动端架构设计说明书](../docs/mobile-architecture.md) 与 [媒体引擎与能力边界](../docs/sunshine-thin-patch-migration.md)。

## 模块矩阵

| 目录 | 说明 |
| --- | --- |
| [`../docs/protocol-design/companion.md`](../docs/protocol-design/companion.md) | 宿主机伴生服务 `HostCompanionServer` 线协议契约（TCP `43827` over mTLS，早期独立 Go `agent/` 已退役） |
| [`core/`](core) | 跨平台纯 C17 核心库 `libauroracore`（直接链接 `moonlight-common-c-aurora` + `enet`，内置零 OpenSSL 依赖 NIST AES-128-GCM/CBC、WOL 魔术包、二阶弹道触控与 `vkplan` WASD 疾跑轮盘解析） |
| [`tailnet/`](tailnet) | 进程内免 VPN 权限的用户态 Tailscale 引擎（多账户秒级切换、串流端口簇中继与 `127.0.0.1` 本地安全端口映射 `port-forward-*`） |
| [`android/`](android) | Android 原生客户端（Alpha · Kotlin + Jetpack Compose + NDK JNI + `MediaCodec` AV1/HEVC/H.264/HDR10/4:4:4 + 内置 Opus 低延迟音频 + 灵动悬浮胶囊 HUD + 四态输入） |
| [`ios/`](ios) | iOS / iPadOS 原生客户端（Alpha · SwiftPM + XcodeGen + SwiftUI + `VideoToolbox` + Apple Pencil 压感倾斜 + CoreHaptics + CoreMotion 100Hz 体感） |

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

### 5. iOS 客户端 (`mobile/ios`，需 macOS + Xcode 16+)

```bash
bash ./mobile/ios/Build-iOS.sh
```
