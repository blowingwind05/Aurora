# 串流引擎

克隆 Aurora 即可获得以下源码，直接在主仓开发和提交。Windows 和 macOS 共用两个引擎，Android 和 iOS 直接使用 Common C 和 ENet。

| 组件 | 桌面引擎 | 主仓维护的依赖源码 |
| --- | --- | --- |
| AuroraStream | [Moonlight Qt](moonlight-aurora) | 四端共用的 [Common C](../shared/moonlight-common-c) 和 [ENet](../shared/moonlight-common-c/enet) |
| AuroraHost | [Sunshine](sunshine-aurora) | [libvirtualhid](sunshine-aurora/third-party/libvirtualhid) 的 10 个修改文件及 `LICENSES/` |

## 源码归属

- [AuroraStream](../desktop/runtime/stream/) 维护串流入口、会话工具栏、光标同步、隐私与显示器控制。构建时，`backend/`、`cli/` 和 `session/` 分别放入 Moonlight 副本的 `app/backend/`、`app/cli/` 和 `app/streaming/`。
- [AuroraHost](../desktop/runtime/host/) 维护服务协作、显示器管理、隐私屏保、光标与平台实现。构建时，宿主模块及 `platform/` 下的实现放入 Sunshine 副本的 `src/`，配套测试放入 `tests/`。
- 直接依赖引擎内部对象的代码随引擎维护，例如 Moonlight 的 SDL 事件循环和 Sunshine 的 RTSP 会话处理。两端构建均由 [stage_runtime](Prepare-EngineSource.py) 组装源码。运行依赖引擎目录结构的 C++ 测试时使用构建副本。

## 构建副本

[Prepare-EngineSource.py](Prepare-EngineSource.py) 的 `checkout` 从主仓准备源码并组装运行时，`index` 记录最近的副本路径，`verify` 核对部署包中的源码记录。

[EngineSources.json](EngineSources.json) 保留各引擎的上游仓库、发行版和提交。每个组件的 `dependencies` 是以组件内相对路径为键的对象，每项用 `repository` 和 `revision` 锁定外部仓库和提交。[Initialize-BuildSubmodules.py](Initialize-BuildSubmodules.py) 按平台将这些依赖取到构建副本。本地已有的 Git 镜像可放在 `.local/cache/engine/<组件>/<依赖目录名>.git`，缺少指定提交时直接从上游获取。Sunshine 的协议和纠错依赖独立于主控库。

构建 libvirtualhid 时，先在副本中获取官方基线 `53e1a949`，再按原路径覆盖主仓保留的文件。各部分许可见[许可映射表](sunshine-aurora/third-party/libvirtualhid/LICENSES/license-map.md)。Windows 上 Sunshine 与 libvirtualhid 共用一份 lizardbyte-common。macOS 的兼容修正见 [Boost.Locale 接入](sunshine-aurora/cmake/dependencies/Boost_Sunshine.cmake)。

构建入口和工具链说明在 `packaging`。[Moonlight 构建](../desktop/packaging/Streamer.md) · [Sunshine 构建](../desktop/packaging/Sunshine.md)

构建副本、生成文件和对象文件放在 `obj`。排查实际编译的代码时，从 `desktop/obj/upstream-sources/<组件>/<平台>/latest-source.txt` 读取副本目录。组件名为 `moonlight` 或 `sunshine`，平台名为 `windows-x64`、`macos-arm64` 或 `macos-x64`。

发行包的 `SOURCE.txt` 保留上游版本信息。`Revision` 是对应组件目录的 Git tree ID，`Aurora commit` 是主仓提交。可在主仓根目录用 `git rev-parse <提交>:engine/moonlight-aurora` 核对 Moonlight，Sunshine 则使用 `engine/sunshine-aurora`。

```powershell
$source = (Get-Content desktop/obj/upstream-sources/moonlight/windows-x64/latest-source.txt -Raw).Trim()
Get-Content (Join-Path $source 'AURORA-SOURCE.txt')
Get-Content (Join-Path $source 'app/backend/nvhttp.cpp')
```

| 功能 | 源码 |
| --- | --- |
| 目标和已配对证书 | [Moonlight 寻址](moonlight-aurora/app/backend/computerseeker.cpp) · [HTTPS](moonlight-aurora/app/backend/nvhttp.cpp) |
| 配对与活动串流身份 | [Moonlight 配对](moonlight-aurora/app/backend/nvpairingmanager.cpp) · [Sunshine GameStream](sunshine-aurora/src/nvhttp.cpp) · [Sunshine RTSP](sunshine-aurora/src/rtsp.cpp) |
| 码率更新 | [主控协议](../shared/protocol/aurora_bitrate.h) · [被控端协议](../desktop/runtime/host/VideoBitrateControl.h) · [Sunshine NVENC](sunshine-aurora/src/nvenc/nvenc_base.cpp) |

协议解析和码率状态机可独立运行测试。

```text
cmake -S tests/upstream-bitrate -B desktop/obj/upstream-bitrate-tests
cmake --build desktop/obj/upstream-bitrate-tests --config Release
ctest --test-dir desktop/obj/upstream-bitrate-tests -C Release --output-on-failure
```
