# 签名与下载验证

## 桌面构建

Windows 安装器、独立高级屏保安装器和便携 ZIP，以及 macOS DMG 和 ZIP 都附带同名的 `.sha256` 文件。Windows 从源码构建的便携目录另有一份 `SHA256SUMS.txt`，包含目录内每个文件的摘要。摘要可用于确认下载或复制后的文件与发布的版本一致。

从 GitHub Actions 下载时，先解开 Actions 的外层归档，再校验其中的 Aurora 安装器、DMG 或 ZIP。公开仓库的 Windows 和 macOS 构建流程为这些文件出具来源证明，可用已登录的 GitHub CLI 核验。来源证明绑定仓库、构建流程、提交和文件摘要。Windows 的 Authenticode 和 Apple 的公证是独立的系统信任机制。[GitHub 构建来源证明](https://docs.github.com/en/actions/how-tos/secure-your-work/use-artifact-attestations/use-artifact-attestations)

```sh
gh attestation verify AuroraSetup.exe --repo blowingwind05/Aurora
gh attestation verify AuroraPrivacySetup.exe --repo blowingwind05/Aurora
gh attestation verify Aurora-macOS-arm64-integrated.zip --repo blowingwind05/Aurora
gh attestation verify Aurora-macOS-arm64-integrated.dmg --repo blowingwind05/Aurora
```

本地编译或离线传输可用仓库里的脚本验证 SHA-256。保留原始文件名，将校验文件放在同一目录。便携目录把 `-Path` 指向解压后的目录。

```powershell
pwsh -File ./desktop/packaging/Artifact-Checksums.ps1 -Path ./AuroraSetup.exe -Verify
```

```sh
shasum -a 256 -c Aurora-macOS-arm64-integrated.dmg.sha256
codesign --verify --strict Aurora-macOS-arm64-integrated.dmg
codesign --verify --deep --strict --verbose=2 Aurora.app
```

### Windows

当前安装器与 Aurora 自身的程序使用 SHA-256 和构建来源证明验证。ViGEmBus 沿用原厂签名的安装器，安装前会核对固定的摘要。Aurora 的 Windows 测试包仍可能显示 SmartScreen 提示。

Windows 正式安装器自动部署高级隐私屏保，使用本机代码签名证书。安装器经管理员授权为固定的遮罩组件签名，将公钥证书加入本机信任，并删除签名私钥。证书有效期为两年。升级时若组件更新或证书接近到期，安装器会自动重签。卸载时移除 Aurora 安装的该项信任。下载包的发布者验证仍通过上面的摘要和来源证明进行。 [微软 UIAccess 要求](https://learn.microsoft.com/en-us/windows/win32/winauto/uiauto-securityoverview)

正式的 Authenticode 可申请免费的 SignPath Foundation 开源签名。它要求项目已有可验证的发布和一定信誉，并对修改后的上游二进制有单独条件。申请通过后再接入签名流水线，签过的包重新生成最终摘要和来源证明。Microsoft Store 的 MSIX 路线可由商店免费签名，适合评估主控版。系统驱动的部署需单独设计。[SignPath 条件](https://signpath.org/terms) · [微软签名选项](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/code-signing-options) · [MSIX 打包限制](https://learn.microsoft.com/en-us/windows/msix/desktop/desktop-to-uwp-prepare)

### macOS

主仓库的 main 分支使用项目长期自签证书签署 Aurora.app 及其 DMG，构建时校验签名；未配置证书的本地测试构建使用 ad-hoc 应用签名。打开 DMG 并将 Aurora 拖入「应用程序」，安装前退出正在运行的旧版本。直接公开分发时，要获得 Apple 的发布者信任需 Developer ID 和公证。Apple Developer Program 通常是每年 99 美元。符合条件的学校可以作为机构申请免年费，个人学生身份本身不属于免年费范围。[Apple Developer ID](https://developer.apple.com/help/account/certificates/create-developer-id-certificates) · [Apple 年费减免](https://developer.apple.com/help/account/membership/fee-waivers)

Mac 客户端通过 Sparkle 检查更新。Apple Silicon 和 Intel 分别使用 `docs/updates/macos-arm64.xml` 和 `docs/updates/macos-x64.xml`。在首个正式版本发布前，这两个索引保持为空；后台检查和手动检查均不提供安装包。

发布更新时，递增 `desktop/CMakeLists.txt` 和 `desktop/packaging/Info.plist` 中的版本号，继续使用现有长期证书签署整包。使用 Sparkle 的 `sign_update --account org.aurora-remote.desktop.updates <更新包>` 签署 ZIP 或 DMG，并将签名、版本、下载地址和文件大小写入相应架构的更新索引。Ed25519 私钥保存在开发 Mac 的钥匙串中，公钥已嵌入应用。自动发布前需将该私钥安全配置到 CI 的 Secret 中。GitHub Releases 应托管正式更新包，发布成功后再更新索引，避免客户端下载到缺失的资源。[Sparkle 发布说明](https://sparkle-project.org/documentation/publishing/)

## 未来的移动端

- **Android**。给发布版 APK 使用自己的长期签名密钥，备份密钥和密码，并把签名证书的 SHA-256 指纹与 APK 一起公布。构建时使用 `apksigner verify --print-certs` 核验签名。签 APK 本身免费。小范围分发可用 Android Developer Console 的免费限量账户，最多 20 台授权设备。广泛分发再按目标地区和渠道确认开发者验证规则。Google Play Console 注册费目前是一次性 25 美元。[APK 签名工具](https://developer.android.com/tools/apksigner) · [免费限量分发](https://developer.android.com/developer-verification/guides/limited-distribution) · [Play Console 费用](https://support.google.com/googleplay/android-developer/answer/6112435)
- **iOS**。自己的设备先用免费 Apple 账号和 Xcode Personal Team 测试，配置文件通常 7 天到期，需要重新安装。TestFlight 和 App Store 分发使用 Apple Developer Program。同一份会员可用于 iOS 分发与 macOS Developer ID。[Personal Team](https://developer.apple.com/help/account/basics/about-your-developer-account) · [Apple 开发者计划](https://developer.apple.com/help/account/membership/programs-overview/)

签名私钥、密码和配置文件放在仓库外。Android 的正式签名密钥在首次对外发布时创建并备份，后续版本沿用。iOS 和 Android 的构建流程等客户端源码落地后接入。
