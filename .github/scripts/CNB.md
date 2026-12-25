# CNB 发布镜像

GitHub 是正式发布源。CNB 仓库只存放发布附件和更新清单，不复制项目历史，也不负责构建和签名。

## 首次启用

1. 在 CNB 新建公开仓库，创建 README 让默认分支 `main` 至少有一次提交。CNB 的版本标签指向这个分支，源码以 GitHub 标签为准。
2. 为该仓库创建有 `repo-release:rw` 权限的访问令牌。到 GitHub 仓库 Settings → Secrets and variables → Actions，先设置 Secret `CNB_TOKEN`，再设置 Variable `CNB_REPO`。变量只填组织和仓库路径，例如 `group/aurora`。
3. 在 Actions → Sync CNB release 选择 main，保留 dry_run 执行演练。演练只读取 GitHub，校验现有 main 清单，不使用 CNB 令牌。检查通过后，取消 dry_run 再运行一次，可补发与 main 清单相符的 GitHub 最新正式版。
4. 在未登录的浏览器检查 CNB 最新版，核对附件、无登录下载和两种架构的 Sparkle 更新。首次上线需实测国内网络和 GitHub Actions 到 CNB 的连通性。

## 日常发布

使用 [Prepare release](../../docs/signing.md#从-github-准备发布) 时，附件汇总和注释生成都由工作流完成，直接在草稿中核对后发布。以下步骤用于手动组装草稿或修复既有发布。

1. 发布前在同一份 GitHub Release 草稿里备齐安装包和增量包。标签用 `vX.Y.Z`。从两个 `Aurora-macOS-<架构>-sparkle` 构建产物中取出 `macos-arm64.xml`、`macos-x64.xml` 原名上传，同时上传 XML 引用的全部 DMG 和 delta。无需上传 latest.json。各版本的 Android 差分包对应的旧 APK 摘要来自 `updates/baselines.json`。
2. 在正文里放一段下列注释，标记后换行。注释外可自由写公开 Markdown。注释内写纯文本，避免嵌套注释和结束标记。Windows、Android 的 JSON 和两份 Sparkle 的纯文本描述使用同一段文案，CNB 公开正文移除该注释。隐藏注释在 API 和源码中可见，不要放秘密。

```markdown
首次安装请下载对应平台的安装包。

<!-- aurora-update-notes
优化连接体验。
修复更新提示显示问题。
-->
```

3. 发布为 GitHub 最新正式版。Sync CNB release 从 main 取脚本，检查附件摘要、XML 版本、架构、链接和长度，用 main Info.plist 的 Ed25519 公钥验证 DMG 和 delta。校验完整后用 GITHUB_TOKEN 一次写入 main 三份清单和滚动基线索引，需允许 Actions 写入该分支。若保护规则阻止写入，走手动清单流程。配置了 CNB_REPO 时同一次运行继续同步，无需等待机器人提交触发 push。清空 CNB_REPO 只暂停镜像。
4. 新版缺注释时等待手动提交清单，空白、重复或未闭合的标记会报错。自动发布失败后修正附件或文案，重跑原 published 任务。单独编辑只能更新 main 当前同版本，不能推进版本或发布 CNB 草稿。公开说明单独修改不会重写应用文案。main 或 Release 在准备期间改变时，检查最新状态后再重跑。

手动流程仍可用 `python desktop/packaging/Write-UpdateManifest.py release.json --notes-file notes.txt`，也可用 `--release-notes` 代替 `--notes-file notes.txt`。需要时加 `--base-release previous.json`。手动准备两份已签名的 Sparkle 清单后，将 updates 下三份清单和 baselines.json 一起推到 main。普通 push 触发 CNB 校验和同步，不会从 Release 重写 main。

- 所有安装包和增量包逐字节沿用 GitHub 附件。工作流检查文件长度和 SHA-256，清单副本只调整下载地址，保留 Sparkle 签名。
- 工作流从 CNB 草稿续传缺失的文件。重复执行时核对同名附件，冲突时停止。不会删除或覆盖已发布附件。
- 发布后匿名读取清单和每个附件的文件头，记录分段下载支持情况。此步失败时版本可能已经公开，可重跑复查。
- 接口定义见 [CNB Open API](https://docs.cnb.cool/zh/develops/openapi.html)。

删除或撤回 GitHub 正式版时，工作流按 ID 和标签复核，仅在已不存在或原版本已转草稿时撤下 CNB 同名版本。保留 Git 标签，不改清单。回退时先把 main 的三份清单与基线索引一起还原到仍在发布的版本，待固定地址生效后再下架。推送清单按其中的版本同步，缺少旧版附件时从对应的 GitHub Release 补齐，不把历史版本设为 latest。发布后如 updates 已有更新提交，重跑旧发布事件不会跨版本覆盖回滚。

## 固定地址

CNB_TOKEN 还需该镜像仓库的 Git 推送权限。版本附件中的清单保留首次上传的快照。客户端读取 main 的 updates 目录，三份清单在附件核对后以一次 Git 提交一起生效。版本号相同的文案修订也会更新固定地址。

- [Windows、Android 和 iOS](https://cnb.cool/Aurora_CNB/Aurora/-/git/raw/main/updates/latest.json)
- [Apple 芯片](https://cnb.cool/Aurora_CNB/Aurora/-/git/raw/main/updates/macos-arm64.xml)
- [Intel Mac](https://cnb.cool/Aurora_CNB/Aurora/-/git/raw/main/updates/macos-x64.xml)

## 客户端选源设计

- 四端同时请求 GitHub 和 CNB 的更新清单，使用最先通过校验的结果。单个来源失败时继续等待另一份。iOS 只检查版本。
- Windows 和 Android 开始下载时同时请求两个来源的同一文件，先收到 64 KiB 的连接继续传输，取消另一条。小于 64 KiB 的文件按实际长度比较。清单和安装包分别选源。
- Windows 和 Android 下载中断时，向另一源请求同一文件的剩余部分，校验起点和总长度。若返回完整文件则清空原有前缀从头写入，最终校验文件大小和 SHA-256。补丁下载失败不会触发完整包下载。Windows 安装器报告基线不符时才重试完整包。
- macOS 在展示更新详情时对 Sparkle 选定的实际增量包或完整包做前 64 KiB 竞速。由 Sparkle 下载和验签，完整包传输失败可换源重试一次，重新下载时不保留前缀。客户端不内置发布令牌。
