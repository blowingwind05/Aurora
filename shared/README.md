# Aurora 跨端共享代码

[moonlight-common-c](moonlight-common-c) 是四端主控共用的独立串流库，包含 ENet 子模块。运行 `git submodule update --init --recursive -- shared/moonlight-common-c` 即可检出。Android 和 iOS 使用本目录的源码，Windows 和 macOS 从同一提交准备构建副本。更新时只需在主仓更新这个子模块指针。

`shared/` 是跨端源码目录。CMake 将 `protocol/` 和 `session/` 编译为 **AuroraCore** 静态库，调用方链接 `Aurora::Shared`。SwiftPM 和 qmake 使用同一份源文件。Go 节点单独构建，用户无需再安装共享库。

## 内置网络节点

[tailnet/](tailnet) 负责节点、连接租约、设备发现、路径识别、端口中继和 RPC。两个构建脚本共用 [Source.ps1](tailnet/Source.ps1) 里的 Tailscale 版本、提交和源码组装函数。各端都把公共源码与本端入口放进固定版本的 Tailscale 模块编译，保留原有 Go 包名。

- [桌面入口](../desktop/runtime/tailnet/) 负责独立进程、命令行、系统状态目录和平台回归。
- [手机入口](../mobile/tailnet/) 负责多账户、C ABI、移动网络监测和端口映射。

## 协议与会话规则

| 文件 | 维护的规则 |
| --- | --- |
| [aurora_presence.h](protocol/aurora_presence.h) | Tailscale 节点状态、地址分类、局域网子网与广播、发现报文、随机数匹配、GUID 字节序、身份冲突处理、跨来源设备合并、在线与可串流状态、serverinfo 字段解释、设备封面查询和校验 |
| [aurora_identity.h](protocol/aurora_identity.h) | 配对请求和应答、宿主地址、授权挑战、授权范围、续期间隔、签名原文、证书证明封装和 SHA-256 证书指纹格式校验 |
| [aurora_bitrate.h](protocol/aurora_bitrate.h) | 即时码率 v2 的请求、响应、会话令牌匹配、修订号、码率上限和编码器回报 |
| [aurora_display_wire.h](protocol/aurora_display_wire.h) | 主控生成显示器查询，宿主按同一字段表解析。指定虚拟屏模式还需要宿主按系统能力判断 |
| [aurora_session_wire.c](protocol/aurora_session_wire.c) | 隐私模式和屏保外观命令、会话安全请求及状态编码。宿主通过独立的协议源文件调用，不依赖主控状态机 |
| [aurora_video.h](protocol/aurora_video.h) | 视口与指针坐标、编码能力、开播参数、显示器清单与切屏、关屏恢复、画面格式与帧率调整、播放交接和失败恢复。平台负责 JSON 解析、实际出画回调和播放进程管理 |
| [aurora_route.h](session/aurora_route.h) | 桌面和手机共用开播候选顺序、Tailscale 路径采样和过期规则。各端共用三次测量的中位数计算、链路比较、弱网计时、断链分类和冷却规则，实际播放交接由各端执行 |
| [aurora_session.h](protocol/aurora_session.h) | 伴生服务能力和响应校验、会话安全、采集音量、隐私模式、屏保保存回执、延迟回读、码率确认和版本比较 |
| [aurora_adaptive.h](session/aurora_adaptive.h) | 默认码率、收帧统计、网络丢帧、平均解码耗时与自适应码率。桌面和手机使用同一套拥塞判断、降速和恢复算法 |
| [aurora_preferences.h](session/aurora_preferences.h) | 串流设置的默认值、范围、可选值、启动参数和会话中修改的分类。桌面负责设置文件读写 |
| [aurora_clipboard.h](session/aurora_clipboard.h) | 剪贴板同步、去重、容量限制、重试与会话清理。操作系统接口和敏感内容过滤由平台负责，手机端开启时记录远端首份摘要，只同步后续变化 |

## 调用方式

在仓库根目录可单独编译并验证共享核心。只需要 C11、C++17 和 CMake，不需要 Qt、移动端 SDK 或引擎子模块。

```sh
cmake -S shared -B desktop/obj/shared-tests -DBUILD_TESTING=ON
cmake --build desktop/obj/shared-tests --config Release
ctest --test-dir desktop/obj/shared-tests -C Release --output-on-failure
```

- [AuroraHost 构建入口](../desktop/runtime/host/AuroraHostShared.cmake) 只链接身份、码率、显示器和会话控制四份协议实现。授权、显示器租约、系统静音和遮罩执行仍由宿主负责。新增文件时同步检查 [Windows](../desktop/packaging/Build-Windows-Sunshine.ps1) 和 [macOS](../desktop/packaging/Build-Mac-Sunshine.sh) 的源码清单。
- 桌面端通过 [Qt 码率适配](../desktop/runtime/stream/qt-session/QtBitrate.h)、[C++ 签名原文适配](protocol/ClientProof.h)、[设备发现](../desktop/app/src/presence/PresencePacket.cpp) 和 [画面设置](../desktop/runtime/stream/qt-session/AuroraDisplayControls.h) 调用。构建脚本将引擎需要的源码复制到隔离源码树。
- [移动端 C 接口](../mobile/core/include/aurora_core.h) 保留已有调用约定。Android 通过 [JNI](../mobile/android/app/src/main/cpp/video_protocol_jni.cpp) 调用，iOS 从 AuroraCoreC 导入。
- 拖动码率时界面先显示选择值。手机端用 `aurora_bitrate_plan` 生成设置请求，随后用 `aurora_bitrate_reconcile` 判断确认、等待回读或失败。超时后只查询状态，不重复写。桌面复用同一份修订号判定和退避规则。只有确认后才保存实际接受的值。
- [配对](../desktop/app/src/pairing)和[会话控制](../desktop/app/src/session/control)负责桌面端的授权和平台交互。[协议设计](../docs/protocol-design/README.md)记录报文与兼容性，[上游入口](../engine/README.md)记录固定版本。

## 新增功能

迁移时以桌面端现有行为为准，按完整模块移动业务实现，再接入各平台。以显示器为例，三端共用 `aurora_display_switch_observe` 判断目标、切换编号和出画进度。用户等待帧率确认时主动换屏，旧回包不再提交偏好。切屏完成后按新屏的编码帧率调用 `aurora_cadence_followup`，已经达到目标则确认，否则在支持时按新尺寸补发一次。显示器刷新率不能代替编码帧率。

同一条规则由两个以上平台使用时，先考虑放在这里。接口放在 `.h`，协议实现放在 `.c`，需要 C++ 的策略放在 `.cpp` 并提供 C ABI。平台负责 UI、证书和密钥存储、网络请求调度与硬件调用。只有宿主需要的 [编码器状态机](../desktop/runtime/host/VideoBitrateControl.h) 由 Windows 与 macOS 被控端共用。

改动公共规则时，优先在[独立测试](session/tests)里补充用例。覆盖平台行为时再运行[移动桥接测试](../mobile/core/tests/aurora_core_test.c)、[主被控码率联测](../tests/upstream-bitrate/BitrateTests.cpp)与[桌面发现测试](../desktop/app/src/presence/PresenceFixtures.cpp)。新增引擎依赖时也要更新两平台打包脚本及测试用源码副本。
