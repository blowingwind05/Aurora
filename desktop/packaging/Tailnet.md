# AuroraTailnet 内置节点

跨端 Go 源码、节点与转发测试、Unix 目录锁和上游版本位于 [shared/tailnet](../../shared/tailnet)。[桌面入口](../runtime/tailnet) 保留进程启动、系统权限和独占锁测试。

桌面版 Aurora 启动独立的 `AuroraTailnet` 进程，通过标准输入和输出与它通信。内置节点使用 Tailscale 的 `tsnet` 库，首次登录时通过 Tailscale 官方页面加入网络。节点密钥和登录状态保存在当前用户的 `Aurora/Tailnet` 目录。退出 Aurora 会结束进程，退出账号才会清除该节点的登录。

macOS 使用内置节点。Windows 可选内置节点或系统 Tailscale。两者能同时在线，各自维护设备身份和登录状态。设备通过 Tailscale 核验身份，串流可走已验证的局域网、公网 IPv6 或 Tailscale 路径。详见[选路和证书绑定](../../docs/protocol-design/connection.md)。

构建需要 Go 1.27.4、Git 和 PowerShell 7。Windows 目标还需要 GNU `windres` 和它的 C 预处理器，例如 MSYS2 UCRT64 的工具链。用 `-SourceDirectory` 可复用固定版本的 Tailscale Git 仓库，用 `-CachedModuleDownloads` 可复用 Go 的模块下载缓存。

```powershell
pwsh -File ./desktop/packaging/Build-Tailnet.ps1 -Runtime win-x64 -OutputDirectory ./desktop/obj/tailnet-win -RunTests
pwsh -File ./desktop/packaging/Build-Tailnet.ps1 -Runtime osx-arm64 -OutputDirectory ./desktop/obj/tailnet-mac -RunTests
```

将对应平台的输出目录传给 `desktop/packaging/Build-Windows.ps1` 或 `desktop/packaging/Build-Mac.ps1` 的 `-TailscaleDirectory`。`-RunTests` 适用于在目标平台上运行构建。脚本从固定的 Tailscale v1.104.7 源码构建，并保存依赖许可证和源代码版本。
