# Aurora（极光）

Aurora 是面向自有设备的开源远程桌面与串流应用，覆盖 Windows 和 macOS。登录、设备发现、配对、本机被控管理与远控会话都在同一个桌面客户端里完成，发布包内置 Moonlight 串流引擎、Sunshine 宿主引擎和 Tailscale 应用内节点。

当日常远程办公、管理家用电脑或串流游戏的工具逐渐走向付费和封闭时，Aurora 提供一个开箱即用、完全可自主掌控的开源方案。

## 核心特性

- **一体化组网与自动选路**：通过 Tailscale 核验账号与设备身份，串流按当前网络自动选择局域网、公网 IPv6 或 Tailscale 路径。内置节点可与系统 Tailscale 同时在线。
- **会话内实时调节**：连接中可直接热调码率（实时上限最高 150 Mbps）、切换分辨率和帧率（30 / 60 / 120 / 144 FPS）、调节采集音量，尽量减少断线重连。
- **多屏切换与扩展虚拟屏**：串流顶栏展示可用显示器，支持同会话切屏与扩展虚拟屏；实际可用项以被控端协商确认的能力为准。
- **隐私保护与自定义屏保**：支持 Windows 标准遮罩、UIAccess 高级遮罩、关屏虚拟输出，以及 macOS ScreenCaptureKit 隐私屏保，可在控制中心一键开关并自定义画面。
- **独立工作区与设备预览**：主窗口与远控窗口相互独立，设备卡片优先展示被控电脑壁纸的本地缩略图。

## 开始使用

1. **启动 Aurora**
   - **Windows**：便携包直接运行目录中的 `Aurora.exe`（移动时保留整个目录）；如果此前装过旧版安装器，先在「Windows 设置 → 已安装的应用」卸载旧版再安装新版。
   - **macOS**：解压后直接从访达打开 **Aurora**。
2. **登录账号并开启本机被控**
   - 在「Tailscale 账户」登录同一账号。
   - 在需要被连接的电脑上打开「本机被控 → 允许本机被控」。
   - macOS 被控端需要 **macOS 14.2 及以上版本**；按提示授予屏幕录制与辅助功能权限后，重启一次被控组件即可生效。
3. **发起远控**
   - 在「我的设备」点击在线设备卡片进入远控。已有配对会自动沿用，首次连接会在后台完成配对；同局域网可达时优先直连。

### 常用说明

- **Tailscale 网络来源**：macOS 使用内置节点；Windows 可在「Tailscale 账户」切换内置节点或系统客户端。内置节点首次登录跳转 Tailscale 官方网页，后续账号切换与状态均在 Aurora 内管理，不会干扰本机已有的系统 Tailscale。
- **关闭行为与开机自启**：关闭主窗口时，Windows 默认收进系统托盘，macOS 默认隐藏到菜单栏。可在「设置 → 通用」调整关闭方式和登录自启动。偏好设置保存在当前用户配置目录。
- **Windows 远程手柄**：依赖 ViGEmBus 驱动。安装器会在驱动缺失时自动安装；便携版可直接运行随包附带的 `Components/ViGEmBus` 安装程序。
- **Windows 便携版高级隐私屏保**：在被控 Windows 上运行同构建产物中的 `AuroraPrivacySetup.exe` 并确认管理员提示，之后在控制中心开启隐私屏保即自动走 UIAccess 高级遮罩。详见 [高级隐私屏保](desktop/runtime/host/PrivacyScreensaver.md)。

## 项目导航

| 文档 / 目录 | 说明 |
| --- | --- |
| [开发交接](docs/handoff.md) | 当前代码基线、CI 验证状态、目录结构与接手重点 |
| [贡献指南](CONTRIBUTING.md) | 开发环境、双平台构建命令、代码定位、QML 色板约定与测试步骤 |
| [跨端共享代码](shared/README.md) | 桌面与手机共用的设备发现、配对签名原文、码率协议和画面尺寸计算 |
| [串流运行时](docs/streaming.md) | 建连与控制通道、跨平台 `SessionControlCore`、热调画质与隐私策略 |
| [媒体引擎与能力边界](docs/sunshine-thin-patch-migration.md) | `sunshine-aurora` / `moonlight-aurora` 专用媒体引擎定位与非媒体解耦边界 |
| [完整视觉设计](docs/visual-design/README.md) | 布局、色彩规范、交互原型、平台适配与验收口径 |
| [上游引擎](desktop/upstream) · [内置 Tailscale](desktop/packaging/Tailnet.md) | Moonlight / Sunshine 子模块锁定机制与 `AuroraTailnet` 节点构建 |
| [签名与下载验证](docs/signing.md) | 构建签名、来源证明与下载包 SHA-256 校验方法 |

GitHub Actions 的 **Build Aurora for Windows** 产出 Windows x64 便携 ZIP 和安装器，**Build Aurora for macOS** 产出 Apple Silicon（`arm64`）与 Intel（`x64`）原生包，所有下载包均附带 SHA-256 校验文件。

旧版 `.NET` 桌面端及构建脚本已归档至 [desktop-dotnet-archive](https://github.com/blowingwind05/Aurora/tree/desktop-dotnet-archive)。

## 许可

Aurora 源码基于 [GPL-3.0-only](LICENSE) 发布。随包分发的第三方组件保留各自的许可证与源码记录，见 [第三方声明](THIRD-PARTY-NOTICES.txt)。
