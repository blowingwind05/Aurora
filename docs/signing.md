# 签名与下载验证

## 从 GitHub 准备发布

1. 在同一提交中更新桌面、Android 和 iOS 版本，将改动推送至 main。版本号应高于 `updates/latest.json`。同一次发布的各平台使用相同的源代码提交。
2. 在 [Actions → Prepare release](https://github.com/blowingwind05/Aurora/actions/workflows/prepare-release.yml) 选择 main，填写公开说明 `release_notes` 和应用内纯文本 `update_notes`。单行输入框中可以用 `\n` 换行。两份文案独立保存。GitHub 与 CNB 的完整包下载表按实际附件自动生成，无需在文案中填写链接。勾选 `dry_run` 只构建和校验。
3. Windows、两个 Mac 架构、Android、iOS 在云端并行构建。检查 Windows 校验文件、Android 签名和差分还原、iOS 真机包、Mac 签名和 Sparkle 清单。草稿只包含正式安装文件和可用差分。工作流将三份待发布清单、基线索引和校验记录保存到 Actions Artifact `Aurora-feeds-<Release ID>`，保留期跟随仓库设置。
4. 等整个 Prepare release 工作流成功后，在运行摘要中核对版本、提交、附件大小和 SHA-256，打开草稿。确认后在 GitHub 网页点击 **Publish release**。由 [清单和镜像工作流](../.github/scripts/CNB.md) 更新 main 与 CNB。

单个任务失败时使用 **Re-run failed jobs**，已通过的构建可以复用。草稿上传失败时重新运行汇总任务，已存在且校验一致的附件会跳过。遇到正文、来源提交或附件内容冲突时，先在 GitHub 核对草稿。工作流不会覆盖已发布版本。若构建期间 main 已变化，按新提交重新准备。

## 桌面构建

Windows 安装器、独立高级屏保安装器和便携 ZIP，以及 macOS DMG 和 ZIP 都附带同名的 `.sha256` 文件。Windows 从源码构建的便携目录另有一份 `SHA256SUMS.txt`，包含目录内每个文件的摘要。摘要可用于确认下载或复制后的文件与发布的版本一致。

从 GitHub Actions 下载时，先解开 Actions 的外层归档，再校验其中的 Aurora 安装器、DMG 或 ZIP。公开仓库的 Windows 和 macOS 构建流程为这些文件出具来源证明，可用已登录的 GitHub CLI 核验。来源证明绑定仓库、构建流程、提交和文件摘要。Windows 的 Authenticode 和 Apple 的公证是独立的系统信任机制。[GitHub 构建来源证明](https://docs.github.com/en/actions/how-tos/secure-your-work/use-artifact-attestations/use-artifact-attestations)

```sh
gh attestation verify Aurora-0.9.0-Setup.exe --repo blowingwind05/Aurora
gh attestation verify AuroraPrivacySetup.exe --repo blowingwind05/Aurora
gh attestation verify Aurora-macOS-arm64-integrated.zip --repo blowingwind05/Aurora
gh attestation verify Aurora-macOS-arm64-integrated.dmg --repo blowingwind05/Aurora
```

本地编译或离线传输可用仓库里的脚本验证 SHA-256。保留原始文件名，将校验文件放在同一目录。便携目录把 `-Path` 指向解压后的目录。

```powershell
pwsh -File ./desktop/packaging/Artifact-Checksums.ps1 -Path ./Aurora-0.9.0-Setup.exe -Verify
```

```sh
shasum -a 256 -c Aurora-macOS-arm64-integrated.dmg.sha256
codesign --verify --strict Aurora-macOS-arm64-integrated.dmg
codesign --verify --deep --strict --verbose=2 Aurora.app
```

### Windows

当前安装器与 Aurora 自身的程序使用 SHA-256 和构建来源证明验证。ViGEmBus 沿用原厂签名的安装器，安装前会核对固定的摘要。Aurora 的 Windows 测试包仍可能显示 SmartScreen 提示。

Windows 正式安装器自动部署高级隐私屏保，使用本机代码签名证书。安装器经管理员授权为固定的遮罩组件签名，将公钥证书加入本机信任，并删除签名私钥。证书有效期为两年。升级时若组件更新或证书接近到期，安装器会自动重签。卸载时移除 Aurora 安装的该项信任。下载包的发布者验证仍通过上面的摘要和来源证明进行。 [微软 UIAccess 要求](https://learn.microsoft.com/en-us/windows/win32/winauto/uiauto-securityoverview)

### macOS

主仓库的 main 分支使用项目长期自签证书签署 Aurora.app 及其 DMG，构建时校验签名；未配置证书的本地测试构建使用 ad-hoc 应用签名。打开 DMG 并将 Aurora 拖入「应用程序」，安装前退出正在运行的旧版本。直接公开分发时，要获得 Apple 的发布者信任需 Developer ID 和公证。Apple Developer Program 通常是每年 99 美元。符合条件的学校可以作为机构申请免年费，个人学生身份本身不属于免年费范围。[Apple Developer ID](https://developer.apple.com/help/account/certificates/create-developer-id-certificates) · [Apple 年费减免](https://developer.apple.com/help/account/membership/fee-waivers)

Mac 客户端通过 Sparkle 检查更新。Apple Silicon 和 Intel 分别使用 `updates/macos-arm64.xml` 和 `updates/macos-x64.xml`。索引为空时，后台检查和手动检查都不会提供更新。

## 版本清单

Windows、Android 和 iOS 从 `updates/latest.json` 读取版本，macOS 使用分架构的 Sparkle 清单。客户端检查更新无需访问 GitHub REST API。

发布最新正式版时，工作流按 Release ID 找到对应的 [待发布清单](../.github/scripts/CNB.md)，核对构建来源、标签指向的提交和每个附件的摘要。工作流核验安装包与 Sparkle 签名后，将三份客户端清单和基线索引作为同一次提交写入 main，并直接同步 CNB。修改公开文案不需要重新签名。

需要手动生成时，保存该 Release 的 JSON 响应为 `published.json`，将 Windows 和 Android 更新弹窗文案单独写入 UTF-8 纯文本文件 `notes.txt`，每行一条。运行 `python desktop/packaging/Write-UpdateManifest.py published.json --notes-file notes.txt`。核对版本及文件名，将 `updates/latest.json` 和对应的 Sparkle 清单一同提交到 main。草稿、预发布版及不完整的附件不会写入清单。

## 三版本滑动窗口

`updates/baselines.json` 只记录最近三个正式版的完整包地址、大小、摘要及可选的 Windows 构建编号。按发布版本从新到旧排列，跳过草稿和预发布。发布新版本会将新基线放到首位并移除最旧一项，修改文案不推动窗口。回退时从同一次历史提交恢复索引和三份清单。索引只供构建使用，无需作为附件发布。

每个平台只编译一次。以 0.8.6 为例，Windows 和 Android 可分别从 0.8.3、0.8.4、0.8.5 直达 0.8.6。每个起始版本生成一个独立补丁，超过完整包大小 80% 的补丁不发布。无匹配补丁时客户端使用完整包。历史安装文件放入任务临时目录，用完清理，不写入 Actions 缓存。

macOS 0.8.5 的预检只接受单差分。首个支持多差分的正式版沿用单差分，发布后索引自动开启三版模式。之后 Sparkle 按当前构建选择一个补丁。跳过过渡版本的旧客户端可能需要手动安装。

## Android 增量更新

用前后两个正式签名 APK 生成 `Aurora-Android-旧版本-to-新版本.apk.zst`，还原后核对完整 APK 的 SHA-256。将差分包和完整 APK 一起上传。生成更新清单时，脚本从 `updates/baselines.json` 读取每个旧 APK 的摘要，写入差分附件的 `base_digest`。跨版本重新生成时可用 `--base-release 旧版发布记录.json` 指定基线。

从 0.8.3 起，已安装的单 APK 与基线匹配且差分包更小时才使用差分。0.8.2 升级到 0.8.3 仍下载完整 APK。下载失败时只换源重试同一文件，校验完成后由 Android 系统确认安装。

Windows 和 Android 下载时同时请求 GitHub 和 CNB，同一文件先返回前 64 KiB 的源继续传输。中途断线时向另一源请求剩余字节。服务器忽略 Range 时从头下载同一文件，最终仍校验完整文件大小与 SHA-256。仅保留本次下载会话的进度。

## 桌面端增量更新

空闲时每小时检查更新。首次发现新版本后，主窗口处于前台时显示详情。同一版本关闭后只保留下载图标，点击图标或手动检查可再次查看。确认后才下载。Windows 安装版使用 Inno Setup，便携版打开发布页。macOS 使用 Sparkle 原生更新详情。请先结束主控和被控会话再验收自动重启。检测到正在远控时，Windows 延后安装，Sparkle 延后重启。被控端媒体端口释放后保留 45 秒重连时间。

### Windows

1. 递增 `desktop/CMakeLists.txt` 的项目版本。运行 Build Aurora for Windows，留空 `base_run_id` 会按索引自动选择最多三条基线。优先使用 `windows_run_id`，缺失时按标签提交查找已成功的主分支构建。手动填写编号只覆盖最近一版。历史归档过期时跳过对应补丁。
2. Windows 构建从此前的便携目录获取基线并校验。没有 `AuroraWindows.json` 的老版本使用完整安装包。本地构建可给 `Build-Windows.ps1 -Setup` 传 `-PatchBaseDirectory` 指向原始解压目录。
3. 发布正式 GitHub Release，自动同步使用 v 加三段数字作为版本标签。以 0.9.0 为例，上传单独的 `Aurora-0.9.0-Setup.exe`，如有增量包，一起上传 `Aurora-0.8.0-to-0.9.0-Patch.exe`，保留原始文件名。首次安装说明、文件名和测试版标注仅放在 Release 页面。客户端启动 12 秒后首次检查，串流期间推迟到会话结束。
4. 安装版要求完整包可用，并核对静态清单中的文件大小和 SHA-256。只有精确匹配的较小增量包才优先下载。校验基线失败时安装器以 42 退出，应用重启后核对之前确认的完整包摘要再回退。用户取消管理员授权不会触发自动重试。校验摘要依赖上游发布账号和 HTTPS，不能替代 Authenticode 签名。
5. 安装期间只临时释放一个非管理员重启程序，负责等旧进程退出、校验安装文件、启动 Inno、按普通用户身份重启并回收缓存。增量包使用 Zstd 生成文件差分。新增文件、过小的文件和差分收益有限的文件直接打包。安装器在临时目录还原差分并逐个核对 SHA-256，全部通过后再替换文件。安装包和服务管理工具共用 Components/Host 下的文件，按内嵌清单验证后部署。补丁跳过未变化的被控服务、隐私屏保和驱动。0.8.1 及更早的基线只保存组合摘要，摘要变化时一起部署服务和屏保。0.8.2 起分别记录服务与屏保摘要。已有的手柄驱动沿用原安装器的归属规则。不得把打包的 SHA256SUMS.txt 当成允许删除用户文件的列表。

### macOS

以 0.8.1 为例，先确认 `desktop/packaging/Info.plist` 的 `CFBundleVersion` 和 `CFBundleShortVersionString` 均为 `0.8.1`。沿用原有的 `AURORA_MAC_SIGNING_CERT_SHA1`、对应的签名证书和 `AURORA_SPARKLE_PRIVATE_KEY`。工作流会核对 DMG 和其中 Aurora.app 的证书指纹，并使用应用内既有的 `SUPublicEDKey` 验证每个下载文件的 EdDSA 签名。

在主仓库 main 上手动运行一次 **Build Aurora for macOS**。工作流只保存 Actions 产物，不创建 Release，也不写入线上清单。

| 参数 | 0.8.1 取值 |
| --- | --- |
| `architecture` | `both` |
| `sparkle_prefix` | `https://github.com/blowingwind05/Aurora/releases/download/v0.8.1/` |
| `sparkle_notes` | 可选的纯文本更新说明 |
| `previous_mac_release` | 留空或 `auto` 自动选择，`full` 只生成完整包，指定标签只用该版本 |

两个架构共用同一目录，保留结尾斜杠，无需 `{arch}`。留空 `sparkle_prefix` 会跳过 Sparkle。指定上一版时按架构查找版本化 DMG、带 `-test` 后缀的旧 DMG（如 0.8.0 Intel）或历史 integrated ZIP。自动模式会跳过不可用的基线。手动指定的版本不可用时停止，可填写 `full` 重新准备完整包。Sparkle 未生成差分时仍保留完整包。

1. 解开 `Aurora-macOS-arm64-sparkle` 和 `Aurora-macOS-x64-sparkle` 两份 Actions 归档，核对 `macos-arm64.xml` 和 `macos-x64.xml` 分别指向 `Aurora-0.8.1-macOS-arm64.dmg` 和 `Aurora-0.8.1-macOS-x64.dmg`。两份 DMG 与本次构建相应的 integrated DMG 内容相同，可对照原始 SHA-256。
2. 人工发布时，将这两份 DMG 同时用作手动安装包和 Sparkle 完整包，按原名上传到同一个 `v0.8.1` Release。清单引用的 `Aurora-0.8.0-to-0.8.1-macOS-<架构>.delta` 也一并上传。不要重新打包、重签或改名。
3. 确认两份清单中的所有下载地址公开可访问，逐个下载并与 Actions 中对应文件按字节比对。如需重试签名，在 Stage Sparkle from signed macOS DMG 工作流中指定原始构建编号和架构，复用已签名的 DMG。

## 移动端

移动端工作流支持用 `platform` 单独选择 Android 或 iOS。发布 Android 正式版需启用 `android_release`。

Android 每次回到前台时检查距上次查询是否已满一小时，串流中推迟检查。正式安装包命名为 `Aurora-Android-<版本号>.apk`，使用对应标签的 GitHub Release 下载地址。客户端核对文件大小和 SHA-256，直接写入系统安装会话。首次安装更新可能需要允许 Aurora 安装应用。

[移动端构建工作流](../.github/workflows/build-mobile.yml) 使用 GitHub Actions 密钥 `AURORA_ANDROID_DEBUG_STORE_BASE64` 还原 Android 测试签名。缺少密钥时使用临时签名。发布前用以下命令核对新旧 APK 的签名证书 SHA-256 指纹，确保可以覆盖安装。

```sh
apksigner verify --print-certs Aurora.apk
```

iOS 真机构建产出未签名的 `Aurora-iOS-arm64-test-unsigned.ipa`，安装前需要自行签名。模拟器构建仅供模拟器使用。
