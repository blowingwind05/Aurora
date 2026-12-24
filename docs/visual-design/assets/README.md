# 视觉素材

## 主图标

全系列的 A 采用 **1∶1 的可见轮廓**。白底、透明、Windows、macOS 应用前景及菜单栏单色版共用该比例，画布留白按用途处理。

- [透明矢量原稿](brand/Aurora-transparent.svg) 和 [透明 512 px PNG](brand/Aurora-transparent-512.png) 可用于窗口与界面展示。
- [白底展示稿](brand/Aurora-white.svg) 用于品牌素材展示。
- Windows 使用[多尺寸 ICO](brand/Aurora-Windows.ico)，任务栏通知区域复用其中的小尺寸帧。附[对应矢量稿](brand/Aurora-Windows.svg)和[任务栏尺寸预览](brand/Windows-taskbar-size-preview.png)。
- macOS 程序坞采用 648 × 648 px 的 A 可见轮廓，约占现有 840 px 白底宽度的 77%。沿用青蓝定稿的等比轮廓。使用 [ICNS](brand/Aurora-mac-Dock-77.icns)作为白底图标，或将 1024 px 画布的[透明前景 PNG](brand/Aurora-mac-foreground-648.png)和独立白底导入 Icon Composer。[等比矢量源稿](brand/Aurora-mac-foreground-648.svg) · [三版尺寸对比](../screenshots/components/macos-dock-icon-spacing-77.png) · [对角留白对比](../screenshots/components/macos-dock-diagonal-comparison.png) · [Apple 图标分层指南](https://developer.apple.com/design/human-interface-guidelines/app-icons/)
- macOS 菜单栏使用 [AuroraMenuBarTemplate.imageset](brand/macOS-MenuBar/AuroraMenuBarTemplate.imageset/Contents.json)。把整个 imageset 加入 Assets.xcassets。附[矢量源稿](brand/macOS-MenuBar/AuroraMenuBarTemplate.svg)和[明暗背景预览](brand/macOS-MenuBar/preview.png)。

## 界面图标

本目录的素材供视觉稿与原型使用。正式客户端从 [desktop/Assets](../../../desktop/Assets) 读取并打包图标和品牌图。

[界面图标清单](icons/README.md)列出每个位置应取用的 SVG、品牌遮罩、图标来源及许可。

## 演示头像

[博丽灵梦头像](demo/reimu.png)来自 [Pixiv 作品 96859300](https://www.pixiv.net/artworks/96859300)，用于桌面端和移动端的 Tailscale 账户演示。

## 隐私屏保

[八款原创样式](wallpapers/screensavers/)由[生成脚本](wallpapers/render-screensavers.cjs)使用[深色字标](wallpapers/aurora-gradient.svg)和[浅灰横幅](wallpapers/aurora-paper.svg)生成。

## 设备壁纸

「我的设备」优先显示远端壁纸，没有缓存时按顺序使用内置照片。主屏演示使用「教会山极光」，虚拟屏演示使用「富士山下」。

[卡片取景对比](../screenshots/components/device-default-wallpapers.png) · [随包署名与许可](../../../THIRD-PARTY-NOTICES.txt)

| 顺序 | 壁纸 | 作者与原图 | 许可 |
| --- | --- | --- | --- |
| 1 | [教会山极光](wallpapers/default/kirkjufell-aurora.webp) | [vaidyanathan](https://commons.wikimedia.org/wiki/File:Aurora_Borealis_activity_on_top_of_the_Kirkjufell_mountain_in_September_2018.jpg) | [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/) |
| 2 | [祇园夜巷](wallpapers/default/gion-night.webp) | [lumoplank](https://commons.wikimedia.org/wiki/File:Streets_of_Gion,_Kyoto_-_Gion7708.jpg) | [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) |
| 3 | [五渔村海港](wallpapers/default/vernazza-harbour.webp) | [Federica Cidale](https://commons.wikimedia.org/wiki/File:Vernazza_Town_Cinque_Terre.jpg) | [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/) |
| 4 | [丽江灯火](wallpapers/default/lijiang-night.webp) | [chensiyuan](https://commons.wikimedia.org/wiki/File:1_lijiang_old_town_night.jpg) | [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/) |
| 5 | [富士山下](wallpapers/default/mount-fuji.webp) | [Simo Räsänen (Ximonic)](https://commons.wikimedia.org/wiki/File:Street_towards_Fuji_in_Shimoyoshida_3_in_Fujiyoshida,_Yamanashi,_Japan,_2024_May_-_3.jpg) | [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/) |
| 6 | [新天鹅堡](wallpapers/default/neuschwanstein.webp) | [Fjpuentes](https://commons.wikimedia.org/wiki/File:Castillo_de_Neuschwanstein_common.jpg) | [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) |
| 7 | [巴黎街头](wallpapers/default/paris-street.webp) | [Ali Sabbagh](https://commons.wikimedia.org/wiki/File:Paris_Street_scene_%2842791982090%29.jpg) | [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) |
| 8 | [圆光寺庭院](wallpapers/default/enkoji-garden.webp) | [Oilstreet](https://commons.wikimedia.org/wiki/File:Enk%C5%8D-ji_in_Kyoto_Japan04-r.jpg) | [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/) |

原图按 16∶9 裁切，缩放至 1920 × 1080 并转为 WebP。设备卡片按可用区域取景，截图中另有界面叠加。照片与改编图沿用各自的许可。客户端用原有资源 ID 读取已保存的选择，文件名与新名称的对应关系见随包声明。
