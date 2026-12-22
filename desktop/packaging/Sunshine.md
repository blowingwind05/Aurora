# Aurora 的 Sunshine 宿主组件

极光会保存「允许本机被控」的选择，并在下次启动时尝试恢复内置宿主。退出极光时，当前被控进程和远控连接随之结束。

Windows 和 macOS 共用 [AuroraHost 入口](../runtime/README.md)，由它读取启动凭据和监听停止信号，再调用 Sunshine 的托管运行接口。

可从[上游源码阅读入口](../upstream/README.md)查看各平台的完整源码和固定提交。两个平台共用 [AuroraHostShared.cmake](../runtime/host/AuroraHostShared.cmake) 引入身份、码率、显示器和会话控制的[协议实现](../../shared/README.md)。宿主的[码率状态机](../runtime/host/VideoBitrateControl.h)在 Aurora 仓库内维护，由构建送入 Sunshine 源码树。

## 版本口径

下文的 Windows 打包命令以主仓 `ede08495` 为可重放基线。它固定 Sunshine `1d1e55d` 和 Moonlight `f89e322`。是否已经发布，以发行渠道的记录、包内 `SOURCE.txt` 和校验值为准。本次可读资料未确认最新已发布 Windows 制品的版本或提交。当前 Windows 本地 VDD 候选仍待完整安装器验收。 [引擎固定提交与源码记录](../upstream/README.md)

## Windows

Windows 宿主从 [Sunshine v2026.914.233613](https://github.com/SunshineStream/Sunshine/tree/v2026.914.233613) 的 Aurora fork 锁定提交编译。极光复用 Sunshine 的采集、编码、输入及配对实现。托管入口由极光指定用户配置目录和退出事件，并将 HTTPS 管理端口限制在本机回环地址。

Windows x64 构建使用 [Sunshine 上游的 MSYS2 UCRT64 依赖](https://github.com/SunshineStream/Sunshine/blob/v2026.914.233613/.github/workflows/ci-windows.yml)、Git 和 PowerShell 7。宿主编译和打包只包含采集所需的资源与极光调用的本机管理接口；托盘和设置界面由极光提供。

在 Visual Studio x64 开发终端运行。使用同一个 Qt SDK 构建和部署 AuroraStream 与桌面程序。安装器还需要 Inno Setup。以下命令在准备好依赖的临时 checkout 中运行。 [Windows CI](../../.github/workflows/build-windows.yml)

```powershell
$msys = 'C:\msys64'
$qmake = 'C:\Qt\6.6.3\msvc2019_64\bin\qmake.exe' # 改为实际安装路径
$stream = ./desktop/packaging/Build-Windows-Streamer.ps1 -Qmake $qmake |
    Where-Object { $_ -is [IO.DirectoryInfo] } | Select-Object -Last 1
$hostRuntime = ./desktop/packaging/Build-Windows-Sunshine.ps1 -Msys2Root $msys -WorkDirectory C:\aurora-native |
    Where-Object { $_ -is [IO.DirectoryInfo] } | Select-Object -Last 1
$tailnet = Join-Path $env:TEMP ('aurora-tailnet-' + [guid]::NewGuid())
./desktop/packaging/Build-Tailnet.ps1 -Runtime win-x64 -OutputDirectory $tailnet -RunTests `
    -Windres (Join-Path $msys 'ucrt64/bin/windres.exe')
./desktop/packaging/Build-Windows.ps1 -StreamerDirectory $stream.FullName `
    -SunshineDirectory $hostRuntime.FullName -TailscaleDirectory $tailnet -Qmake $qmake -Setup

$portable = (Resolve-Path 'dist/Aurora-0.8-source-integrated').Path
$setup = 'dist/Aurora-0.8-source-integrated-setup/Aurora-0.8.0-Setup.exe'
./desktop/packaging/Artifact-Checksums.ps1 -Path $portable -Verify
./desktop/packaging/Artifact-Checksums.ps1 -Path $setup -Verify
$zip = Join-Path (Resolve-Path 'dist').Path 'Aurora-Windows-x64-portable.zip'
[IO.Compression.ZipFile]::CreateFromDirectory($portable, $zip, [IO.Compression.CompressionLevel]::Optimal, $false)
./desktop/packaging/Artifact-Checksums.ps1 -Path $zip
./desktop/packaging/Artifact-Checksums.ps1 -Path $zip -Verify
python tests/Check-NativeDesktopPackage.py $zip
```

Windows CI 另从便携树运行 `Aurora.exe --check-native`，限制 PATH 并清除 Qt 环境变量。包内的 `Components/Host/licenses/SOURCE.txt` 用于核对 Sunshine 版本。校验和、包结构、启动探测和 Inno 编译各自验证制品的一部分。驱动安装、覆盖、显示布局恢复和卸载仍需在测试机上观察。

极光在「本机被控」启动宿主，配置和配对数据随当前 Windows 用户保存。内置版用 `48989` 作为串流基准端口，和独立安装的 Sunshine 并行运行。退出极光会停止内置宿主。极光用本地公开证书指纹校验 HTTPS 管理连接，管理端口及证书路径等参数在应用内显示为由极光管理的值。

每次启动内置宿主时，极光通过父子进程管道传递本次运行所需的随机管理凭据。Sunshine 使用上游逻辑保存凭据校验值，并在本机 HTTPS 接口继续验证凭据。设置通过极光管理。升级会保留原有 Sunshine 配置、配对和证书，只更新内置宿主私有目录中的管理凭据校验值。

远控 Windows 时，在主控端的「控制中心 → 安全 → 隐私保护」选择「关闭」「关闭显示器」或「隐私屏保」。Aurora 会自动选用 Windows 已识别的兼容虚拟输出，切换后验证仅该输出启用。选择「关闭」或结束会话时恢复原显示布局。没有可用虚拟输出时，界面会提示关屏未生效。

隐私屏保使用支持排除遮罩的采集方式，遮罩随会话结束移除。以旧版宿主配置预先启用的隐私设置仍按原配置生效。

常用设置会自动保存。手动重启被控组件后，新的配置才会用于之后的连接。

### Windows 安装目录与升级

正式安装器默认沿用上次选择的本地安装目录。在可由普通用户任意替换的上级目录中，安装器会要求选择受保护的位置，避免高权限服务被替换。不会修改用户现有的上级目录权限。

| 相对目录 | 用途 |
| --- | --- |
| `Components` | 播放器、宿主、内置网络和驱动安装资源 |
| `Service\Bin` | Windows 服务与被控程序的受保护副本 |
| `Service\Profile` | 服务配置、设备配对和证书私钥，仅管理员和系统可访问 |
| `Service\Control` | 供服务所有者读取的管理状态和公钥 |
| `Installer` | Inno Setup 卸载器和卸载记录 |

高级隐私组件安装在 `%ProgramFiles%\Aurora\Privacy`，独立插件使用同级的 `Privacy Add-on`。两个安装器分别管理自己的文件和签名记录。Windows 驱动存储和每位用户的偏好目录不变。

升级时保留旧服务程序和配置，停服后在目标盘准备新副本。切换 Windows 服务登记、恢复原运行状态成功后才清理旧目录。切换失败时回退服务路径和启动状态。跨目录升级先复制受保护的卸载记录，注册新版卸载器后再移除旧入口。卸载从系统登记的路径执行，用户目录中的偏好和独立安装的另一套屏保不随之删除。

便携版不把高权限服务放在可移动的包中。维护工具沿用现有服务位置，首次启用且没有安装版登记时使用 `%ProgramFiles%\Aurora\Service`。可用 Windows PowerShell 5.1 运行 `desktop/packaging/tests/Test-InstallationLayout.ps1` 验证模拟升级和回滚。

### Windows 虚拟显示器

Windows x64 正式安装器自动安装或升级 Aurora 管理的 [MttVDD 26.12.3](https://github.com/VirtualDrivers/Virtual-Display-Driver/releases/tag/26.12.3)，卸载时只移除 Aurora 管理的虚拟显示器。

如果检测到 UU 远程的 GameViewer 等其他虚拟显示适配器，安装确认页会提示同类 UMDF 驱动将短暂重启，远程画面可能中断。手动运行安装工具时会列出检测到的适配器，确认后才继续。安装工具会检查待命输出，恢复显示布局，并回读、尝试恢复物理屏原有的 HDR 开关状态。安装、升级、重新加载和移除驱动时都保留物理屏的 HDR 设置。

串流时的「关闭显示器」从已有兼容虚拟输出中选用一块，以当前串流分辨率启用，并核实系统实际应用了该分辨率。无法匹配分辨率时会尝试恢复物理屏布局。退出关屏或结束会话时恢复原布局。

便携包随附 `Install Virtual Display.exe` 和 `Remove Virtual Display.exe`。需要虚拟屏时，在 Windows 被控电脑上运行安装工具一次。驱动是系统组件，可供安装版和便携版共用。卸载 Aurora 时会清理它安装的设备及未被使用的驱动包，也可以单独运行移除工具。请先退出关屏模式并结束占用虚拟屏的会话。

`Build-Windows.ps1` 默认下载固定版本并验证 SHA-256、发行者签名和驱动编录。离线构建可以用 `-VirtualDisplayDriverDirectory` 传入同版本已解包文件及许可证，或用 `-SkipVirtualDisplayDriver` 跳过打包。

Windows 安装器提供高级隐私屏保选项，使用本机代码签名证书部署 UIAccess 遮罩。开发用临时组件仍可独立测试。 [屏保安装和测试](../runtime/host/PrivacyScreensaver.md)

## macOS

macOS 使用同一个上游提交。构建脚本复用 Sunshine 的 macOS 应用打包和动态库部署，安装到 `Aurora.app/Contents/Helpers/AuroraHost.app`。宿主使用自己的应用标识和极光数据目录，与独立安装的 Sunshine 分开。串流基准端口为 `48989`，管理接口仅绑定 `127.0.0.1:48990`，极光验证本地公开证书的 SHA-256 指纹。

按 [上游 macOS 构建流程](https://github.com/SunshineStream/Sunshine/blob/v2026.914.233613/.github/workflows/ci-macos.yml) 准备 Xcode、Git 和构建依赖。Homebrew 依赖为 `cmake pkgconf icu4c@78 openssl@3 opus`，构建使用的 Python 需要 Jinja2。由 `desktop/packaging/Build-Mac.ps1` 调用宿主构建，再与 Moonlight 一起封装。macOS 14.2 及以上可启用被控端。

首次使用时，从被控页面打开 macOS 的「录屏与系统录音」及「设备控制和数据访问」设置。部分 macOS 版本将设备控制列为「辅助功能」。如果页面里没有 Aurora，用「＋」添加当前运行的 Aurora.app。两项都开启后再重启被控服务一次。其他音频和局域网权限按所用功能授权。极光管理宿主的启动与退出。使用内置 Tailscale 时，同账号设备可以自动配对。也可以在本机被控页面确认手动配对的 PIN。

标准 macOS 构建包含 ScreenCaptureKit 隐私屏保。需要省略屏保时，在构建前设置 `AURORA_MACOS_PRIVACY_PREVIEW=OFF`。下面使用原生 arm64 和已配置的 Qt 6 SDK，Intel 测试机用 `x64`。终端应能找到具备 Jinja2 的 Python。 [macOS CI](../../.github/workflows/build-macos.yml) · [macOS 屏保要求](../runtime/host/PrivacyScreensaver.md)

```bash
arch=arm64
: "${QT_ROOT_DIR:?Set the native Qt SDK directory}"
tailnet="$(mktemp -d)"
pwsh -NoProfile -File ./desktop/packaging/Build-Tailnet.ps1 \
  -Runtime "osx-$arch" -OutputDirectory "$tailnet" -RunTests
pwsh -NoProfile -File ./desktop/packaging/Build-Mac.ps1 \
  -Architecture "$arch" -Qmake "$QT_ROOT_DIR/bin/qmake" -TailscaleDirectory "$tailnet"

zip="dist/Aurora-macOS-$arch-integrated.zip"
(cd dist && shasum -a 256 -c "$(basename "$zip").sha256")
check="$(mktemp -d)"
ditto -x -k "$zip" "$check"
app="$check/Aurora.app"
host="$app/Contents/Helpers/AuroraHost.app"
codesign --verify --deep --strict "$app"
codesign --verify --deep --strict "$host"
python3 tests/Check-NativeDesktopPackage.py "$app"
python3 desktop/upstream/Prepare-EngineSource.py verify sunshine \
  "$host/Contents/Resources/licenses/SOURCE.txt"
python3 desktop/upstream/Prepare-EngineSource.py verify moonlight \
  "$app/Contents/Resources/ThirdParty/Moonlight/SOURCE.txt"
clean_env=(/usr/bin/env -i "HOME=$HOME" "TMPDIR=${TMPDIR:-/tmp}" PATH=/usr/bin:/bin QT_QPA_PLATFORM=cocoa)
test "$("${clean_env[@]}" "$host/Contents/MacOS/AuroraHost" --aurora-runtime-info)" = aurora-host/1
test "$("${clean_env[@]}" "$app/Contents/MacOS/AuroraStream" --aurora-runtime-info)" = aurora-stream/1
test "$("${clean_env[@]}" "$app/Contents/MacOS/AuroraStream" --aurora-gamestream-relay-info)" = aurora-gamestream-relay/1
"${clean_env[@]}" "$app/Contents/MacOS/Aurora" --check-native
```

构建脚本执行的本地 ad-hoc 签名用于包结构和嵌套程序签名检查。宿主遮罩、指针排除和切屏需另行做两机验收。
