<p align="center">
  <img alt="Aurora" src="docs/visual-design/assets/brand/Aurora-banner.svg" width="100%">
</p>

Aurora 是一款开源远程桌面应用，一个程序搞定全部功能，无需额外配置异地组网或内网穿透，在应用内登录 Tailscale 账号即可直接连接同账号下的其他设备。项目基于 Moonlight、Sunshine、tsnet 等开源项目。

如今开源远程桌面百花齐放，却普遍缺乏真正零门槛的上手体验，也缺少成熟稳定的 P2P 直连方案；而简单易用的商业远控正陆续走向付费。Aurora 致力于补齐这些痛点，提供一套真正开箱即用、直连稳定且完全自主可控的开源方案。

## 核心特性

- **登录即用，免配对直连**：依托 Tailscale 自动发现同账号设备并完成身份鉴权，无需手动配对或远端确认，开箱即连的同时保障访问安全。
- **内置 Tailscale 且与客户端共存**：通过用户态 `tsnet` 在应用内部直接接入 Tailscale 网络，无需另装 Tailscale 客户端，也不创建系统虚拟网卡或接管全局路由。已安装的客户端及其他代理/VPN 工具可照常使用。
- **多路径自动选路**：串流不依赖单一的 Tailscale 隧道，自动按当前网络在局域网直连、公网 IPv6 与 Tailscale 路径间择优连接，优先直连以降低延迟和带宽损耗。
- **多屏切换与扩展虚拟屏**：远控过程中可直接切换远端显示器，并按需随时新增或关闭虚拟屏。
- **手柄输入**：支持将外接手柄的输入发送到被控端。
- **自动编码协商与动态切换**：根据双端硬件能力自动协商 H.264、HEVC、AV1 及 HDR / 4:4:4 色彩，无需手动选择编码器，画质参数变更时自动平滑切换。
- **隐私保护与自定义屏保**：远控时可一键开启隐私屏保并自定义遮挡画面（Windows 与 macOS 均支持），Windows 还支持直接关闭物理显示器，防止旁人窥屏且不影响正常操作。
- **锁屏自动解锁**：可为常用设备在本地加密保存解锁密码，连上锁屏电脑时自动唤醒并完成解锁，也支持随时一键解锁。

## 界面预览

<p align="center">
  <img width="100%" alt="Windows 上的「我的设备」，卡片显示各台电脑的壁纸和在线状态" src="docs/visual-design/screenshots/pages/01-devices.png">
</p>

<details>
  <summary>macOS 与 Windows 窄窗口布局</summary>
  <p align="center">
    <img width="74%" alt="macOS 上的「我的设备」" src="docs/visual-design/screenshots/macos/01-devices.png">
    <img width="24%" alt="Windows 窄窗口中的单列设备列表" src="docs/visual-design/screenshots/pages/08-devices-compact.png">
  </p>
</details>

<table>
  <tr><th width="50%">串流界面</th><th width="50%">自定义屏保</th></tr>
  <tr>
    <td><img alt="Mac 串流窗口中的显示器标签和控制中心" src="docs/visual-design/screenshots/stream-session/macos-added-display.png"></td>
    <td><img alt="选择屏保样式或导入图片，预览被控电脑上显示的屏保" src="docs/visual-design/screenshots/stream-session/privacy-screen-editor.png"></td>
  </tr>
  <tr><th>手机上的电脑键盘</th><th>手机上的性能统计</th></tr>
  <tr>
    <td><img alt="在手机上使用方向键、功能键和修饰键" src="docs/visual-design/screenshots/mobile/keyboard-landscape.png"></td>
    <td><img alt="手机端性能统计中的延迟曲线、连接路径和接收帧率" src="docs/visual-design/screenshots/mobile/control-stats.png"></td>
  </tr>
</table>

## 下载与平台支持

前往 [GitHub Releases](https://github.com/blowingwind05/Aurora/releases/latest) 下载对应平台版本：

| 平台 | 支持角色 | 系统要求 | 分发形式 |
| --- | --- | --- | --- |
| **Windows** | 主控 / 被控 | Windows 10 / 11 (x64) | 安装程序 |
| **macOS** | 主控 / 被控 | macOS 14.2 及以上 | DMG |
| **Android** | 主控 | Android 8.0 及以上 | APK |
| **iOS** | 主控 | iOS 16.0 及以上 | 未签名 IPA / 源码自行构建 |

受经费限制，目前无法提供可直接安装的 iOS 安装包。下载 IPA 后需自行签名。

## 开始使用

### 1. 登录 Tailscale

在电脑的「我的设备」页点击「前往登录」，再点击「登录 Tailscale」。

<p align="center">
  <img width="49%" alt="首次打开「我的设备」，点击「前往登录」" src="docs/visual-design/screenshots/getting-started/devices.png">
  <img width="49%" alt="在账户页点击「登录 Tailscale」" src="docs/visual-design/screenshots/getting-started/account.png">
</p>

在浏览器中完成授权后，回到 Aurora，确认账户旁显示「已连接」。

<p align="center">
  <img width="100%" alt="电脑端的 Tailscale 账户显示「已连接」" src="docs/visual-design/screenshots/pages/11-account.png">
</p>

手机上可以直接在「我的设备」点击「登录 Tailscale」。

<p align="center">
  <img width="32%" alt="手机首次登录入口" src="docs/visual-design/screenshots/mobile/devices-signed-out.png">
  <img width="32%" alt="博丽灵梦的 Tailscale 账户和所属网络" src="docs/visual-design/screenshots/mobile/account.png">
  <img width="32%" alt="手机设备列表中的书房主机" src="docs/visual-design/screenshots/mobile/devices.png">
</p>

### 2. 开启本机被控

在需要被连接的电脑上打开「本机被控」，开启「允许本机被控」，确认「这台电脑」显示「运行中」。

Mac 被控端需要在系统设置中允许「录屏与系统录音」和「辅助功能」，授权后返回 Aurora 按提示启动或重启被控服务。

<p align="center">
  <img width="60%" alt="允许本机被控开关和运行状态" src="docs/visual-design/screenshots/getting-started/host.png">
  <img width="38%" alt="Mac 的录屏与系统录音、辅助功能授权入口" src="docs/visual-design/screenshots/getting-started/mac-permissions.png">
</p>

### 3. 发起远控

<p align="center">
  <img width="46.6%" alt="点击显示器名称旁的箭头查看分辨率和刷新率" src="docs/visual-design/screenshots/stream-session/windows-display-details.png">
  <img width="51.4%" alt="在手机上选择远端显示器、分辨率和帧率" src="docs/visual-design/screenshots/mobile/control-video.png">
</p>

## 开发计划

文件传输、终端、端口映射以及移动端的虚拟控件和按键映射正在开发中，暂不可用，将在后续版本中陆续上线。

我也在积极考虑开发 Linux 版，欢迎感兴趣的开发者[一起参与](CONTRIBUTING.md)。

## 目录结构

```text
Aurora/
├─ desktop/      Windows 与 macOS
│ ├─ app/qml/    主窗口和串流界面
│ ├─ app/src/    设备管理、配对与会话
│ ├─ runtime/    主控、被控和组网进程
│ └─ packaging/  构建脚本和安装器
├─ engine/       Moonlight Qt、Sunshine
├─ mobile/       手机与平板
│ ├─ android/    Android（Compose）
│ ├─ ios/        iOS（SwiftUI）
│ ├─ core/       移动端共用的串流接口
│ └─ tailnet/    移动端组网和网络切换
├─ shared/       桌面端与移动端共用
│ ├─ moonlight-common-c/  四端主控串流库
│ ├─ protocol/   设备发现、配对和会话协议
│ ├─ session/    选路、码率和剪贴板
│ └─ tailnet/    内置 Tailscale 节点
├─ docs/         协议文档和界面原型
├─ tests/        界面、串流和打包测试
└─ .github/      自动构建与测试
```

[贡献指南](CONTRIBUTING.md) · [桌面端](desktop/README.md) · [移动端](mobile/README.md) · [共享代码](shared/README.md)

## 许可

Aurora 源码基于 [GPL-3.0-only](LICENSE) 发布。随包分发的第三方组件保留各自的许可证与源码记录，见 [第三方声明](THIRD-PARTY-NOTICES.txt)。

## 素材说明

- 设备占位壁纸的作者、原图和许可见[壁纸清单](docs/visual-design/assets/README.md#设备壁纸)。
- 界面预览中的博丽灵梦头像来自 [Pixiv 作品 96859300](https://www.pixiv.net/artworks/96859300)。
