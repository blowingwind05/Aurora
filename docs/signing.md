# 签名与下载验证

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

## 桌面端增量更新

自动发现版本时只显示标题栏图标。点击图标或手动检查后显示版本详情，确认后才下载。Windows 安装版使用 Inno Setup，便携版打开发布页。macOS 使用 Sparkle 原生更新详情。请先结束主控和被控会话再验收自动重启。检测到正在远控时，Windows 延后安装，Sparkle 延后重启。被控端媒体端口释放后保留 45 秒重连时间。

### Windows

1. 递增 `desktop/CMakeLists.txt` 的项目版本。运行 Build Aurora for Windows，首次构建不填 `base_run_id`。后续可填上个已发布 Windows 版本对应的 Actions 运行编号。若旧产物已过期则留空生成完整包。
2. Windows 构建从此前的便携目录获取基线并校验。没有 `AuroraWindows.json` 的老版本使用完整安装包。本地构建可给 `Build-Windows.ps1 -Setup` 传 `-PatchBaseDirectory` 指向原始解压目录。
3. 发布正式 GitHub Release，版本标签使用三段数字，可加 v。以 0.9.0 为例，上传单独的 `Aurora-0.9.0-Setup.exe`，如有增量包，一起上传 `Aurora-0.8.0-to-0.9.0-Patch.exe`，保留原始文件名。更新说明来自 Release 正文。客户端启动 12 秒后检查，随后每 6 小时检查一次。
4. 安装版要求完整包可用，并核对 GitHub Releases API 返回的文件大小和 SHA-256。只有精确匹配的较小增量包才优先下载。校验基线失败时安装器以 42 退出，应用重启后核对之前确认的完整包摘要再回退。用户取消管理员授权不会触发自动重试。校验摘要依赖上游发布账号和 HTTPS，不能替代 Authenticode 签名。
5. 安装期间只临时释放一个非管理员重启程序，负责等旧进程退出、校验安装文件、启动 Inno、按普通用户身份重启并回收缓存。服务、驱动及隐私组件变化走整包安装。不得把打包的 SHA256SUMS.txt 当成允许删除用户文件的列表。

### macOS

1. 同步递增 `desktop/packaging/Info.plist` 中两个版本号。继续使用与上一版相同的签名身份，Sparkle 的私钥放在 `AURORA_SPARKLE_PRIVATE_KEY`，需与应用内公钥匹配。
2. 在 main 手动运行 Build Aurora for macOS 时填入以斜杠结尾的 `sparkle_prefix`。它指向即将发布的 HTTPS 下载目录。可用 `{arch}` 区分 arm64 和 x64。用 `sparkle_notes` 输入更新说明，`previous_mac_release` 指定已有完整签名 ZIP 的上一版标签。留空上一版只生成完整包索引。
3. 从 Actions 的 `Aurora-macOS-<架构>-sparkle` 产物取出索引、ZIP 和可能生成的 .delta。先托管文件并确认索引中下载地址均可访问，再更新 `updates/macos-arm64.xml` 或 `updates/macos-x64.xml`。仅保存构建产物不会发布更新。Sparkle 未生成差分时保留完整 ZIP。

## 移动端

[移动端构建工作流](../.github/workflows/build-mobile.yml) 使用 GitHub Actions 密钥 `AURORA_ANDROID_DEBUG_STORE_BASE64` 还原 Android 测试签名。缺少密钥时使用临时签名。发布前用以下命令核对新旧 APK 的签名证书 SHA-256 指纹，确保可以覆盖安装。

```sh
apksigner verify --print-certs Aurora.apk
```

iOS 真机构建产出未签名的 `Aurora-iOS-arm64-test-unsigned.ipa`，安装前需要自行签名。模拟器构建仅供模拟器使用。
