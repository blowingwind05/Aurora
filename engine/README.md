# 串流引擎

Windows 和 macOS 共用 Moonlight 与 Sunshine。四端主控直接使用主仓固定的 [Common C](../shared/moonlight-common-c)，移动端无需检出 Moonlight Qt。Sunshine 自己固定的协议和纠错依赖保持独立。主仓里的子模块提交固定引擎版本，[EngineSources.json](EngineSources.json) 记录所基于的上游发行版。第一方的[运行时入口](../desktop/runtime/README.md)、[通信协议](../shared/README.md)和 [AuroraTailnet](../desktop/packaging/Tailnet.md)在 Aurora 主仓维护。

| 组件 | 引擎源码 | Aurora 维护的子模块 |
| --- | --- | --- |
| AuroraStream | [moonlight-aurora](moonlight-aurora) | [moonlight-common-c](../shared/moonlight-common-c) |
| AuroraHost | [sunshine-aurora](sunshine-aurora) | [libvirtualhid-aurora](https://github.com/blowingwind05/libvirtualhid-aurora) |

在 Aurora 仓库根目录检出两份开发源码。

```sh
git submodule update --init -- engine/moonlight-aurora engine/sunshine-aurora
git submodule update --init --recursive -- shared/moonlight-common-c
```

修改 fork 时在对应子模块中切分支。需要更新 Aurora 的构建版本时，先将引擎提交推送到 fork，再在 Aurora 主仓提交该子模块的新指针。

## 源码归属

- [AuroraStream](../desktop/runtime/stream/) 维护串流入口、会话工具栏、光标同步、隐私与显示器控制。构建时，`backend/`、`cli/` 和 `session/` 分别放入 Moonlight 副本的 `app/backend/`、`app/cli/` 和 `app/streaming/`。
- [AuroraHost](../desktop/runtime/host/) 维护服务协作、显示器管理、隐私屏保、光标与平台实现。构建时，宿主模块及 `platform/` 下的实现放入 Sunshine 副本的 `src/`，配套测试放入 `tests/`。
- 直接依赖引擎内部对象的代码随引擎维护，例如 Moonlight 的 SDL 事件循环和 Sunshine 的 RTSP 会话处理。两端构建均由 [stage_runtime](Prepare-EngineSource.py) 组装源码。运行依赖引擎目录结构的 C++ 测试时使用构建副本。

## 构建副本

[源码准备脚本](Prepare-EngineSource.py)读取主仓的子模块提交，优先从已检出的源码取用该提交。CI 也可以从 fork 获取同一提交。[子模块初始化脚本](Initialize-BuildSubmodules.py)在构建副本里按平台取用所需依赖。Windows Sunshine 和 libvirtualhid 链接一份 lizardbyte-common。Sunshine 在 macOS 上的 Boost.Locale 兼容修正由引擎 fork 持有。[Boost.Locale 接入](https://github.com/blowingwind05/Sunshine-aurora/blob/1d1e55da5ca5a11b9a36584f6d348f3543bf209c/cmake/dependencies/Boost_Sunshine.cmake)

构建入口和工具链说明在 `packaging`。[Moonlight 构建](../desktop/packaging/Streamer.md) · [Sunshine 构建](../desktop/packaging/Sunshine.md)

构建副本、生成文件和对象文件放在 `obj`。排查实际编译的代码时，从 `desktop/obj/upstream-sources/<组件>/<平台>/latest-source.txt` 读取副本目录。组件名为 `moonlight` 或 `sunshine`，平台名为 `windows-x64`、`macos-arm64` 或 `macos-x64`。发行包的 `SOURCE.txt` 收录相同的版本和子模块记录。

```powershell
$source = (Get-Content desktop/obj/upstream-sources/moonlight/windows-x64/latest-source.txt -Raw).Trim()
Get-Content (Join-Path $source 'AURORA-SOURCE.txt')
Get-Content (Join-Path $source 'app/backend/nvhttp.cpp')
```

| 功能 | 源码 |
| --- | --- |
| 目标和已配对证书 | [Moonlight 寻址](https://github.com/blowingwind05/moonlight-aurora/blob/f89e322c4b7de55fc0aaa3ccca11419e4f8a12eb/app/backend/computerseeker.cpp) · [HTTPS](https://github.com/blowingwind05/moonlight-aurora/blob/f89e322c4b7de55fc0aaa3ccca11419e4f8a12eb/app/backend/nvhttp.cpp) |
| 配对与活动串流身份 | [Moonlight 配对](https://github.com/blowingwind05/moonlight-aurora/blob/f89e322c4b7de55fc0aaa3ccca11419e4f8a12eb/app/backend/nvpairingmanager.cpp) · [Sunshine GameStream](https://github.com/blowingwind05/Sunshine-aurora/blob/1d1e55da5ca5a11b9a36584f6d348f3543bf209c/src/nvhttp.cpp) · [Sunshine RTSP](https://github.com/blowingwind05/Sunshine-aurora/blob/1d1e55da5ca5a11b9a36584f6d348f3543bf209c/src/rtsp.cpp) |
| 码率更新 | [主控协议](../shared/protocol/aurora_bitrate.h) · [被控端协议](../desktop/runtime/host/VideoBitrateControl.h) · [Sunshine NVENC](https://github.com/blowingwind05/Sunshine-aurora/blob/1d1e55da5ca5a11b9a36584f6d348f3543bf209c/src/nvenc/nvenc_base.cpp) |

协议解析和码率状态机可独立运行测试。

```text
cmake -S tests/upstream-bitrate -B desktop/obj/upstream-bitrate-tests
cmake --build desktop/obj/upstream-bitrate-tests --config Release
ctest --test-dir desktop/obj/upstream-bitrate-tests -C Release --output-on-failure
```
