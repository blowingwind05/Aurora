# CNB 发布镜像

GitHub 是正式发布源。CNB 仓库只存放发布附件和更新清单，不复制项目历史，也不负责构建和签名。

## 首次启用

1. 在 CNB 新建公开仓库，创建 README 让默认分支 `main` 至少有一次提交。CNB 的版本标签指向这个分支，源码以 GitHub 标签为准。
2. 为该仓库创建有 `repo-release:rw` 权限的访问令牌。到 GitHub 仓库 Settings → Secrets and variables → Actions，先设置 Secret `CNB_TOKEN`，再设置 Variable `CNB_REPO`。变量只填组织和仓库路径，例如 `group/aurora`。
3. 在 Actions → Sync CNB release 选择 main，保留 dry_run 执行演练。演练只读取 GitHub，校验现有 main 清单，不使用 CNB 令牌。检查通过后，取消 dry_run 再运行一次，可补发与 main 清单相符的 GitHub 最新正式版。
4. 在未登录的浏览器检查 CNB 最新版，核对附件、无登录下载和两种架构的 Sparkle 更新。首次上线需实测国内网络和 GitHub Actions 到 CNB 的连通性。

## 日常发布

1. 运行 [Prepare release](../../docs/signing.md#从-github-准备发布)。公开 Markdown 填写更新内容即可。GitHub 草稿按本次实际附件自动生成完整包下载表，CNB 同步时改用本站直链。差分包只列在附件中。应用内纯文本单独写入更新清单。草稿仅上传安装包和差分。
2. 等工作流成功，再在 GitHub 网页公开草稿。Sync CNB release 按 Release ID 从 Actions 读取 `Aurora-feeds-<Release ID>`。只接受本仓库 main 上成功的手动 Prepare release 任务，构建提交必须与发布标签匹配。
3. 工作流检查 Artifact 摘要、发布附件、安装包和 Sparkle 签名。核验通过后一次提交三份清单和基线索引，并在同一次运行中同步 CNB。修改 Release 正文只更新公开说明。

Artifact 跟随仓库的保留期。发布后客户端从 main 和 CNB 读取清单，Artifact 过期不影响已发布的版本。如果公开时工作流还未完成，等成功后重跑发布事件的任务。若 Artifact 已过期或手动创建了 Release，使用 `python desktop/packaging/Write-UpdateManifest.py release.json --notes-file notes.txt`，再准备两个架构的签名 XML，将 updates 下三份清单和 baselines.json 一起推到 main。更正应用内文案时直接同步修改三份清单中的文案。普通 push 不会从 Release 正文重写清单。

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
