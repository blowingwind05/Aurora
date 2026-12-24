# CNB 发布镜像

GitHub 是正式发布源。CNB 仓库只存放发布附件和更新清单，不复制项目历史，也不负责构建和签名。

## 首次启用

1. 在 CNB 新建公开仓库，创建 README 让默认分支 `main` 至少有一次提交。CNB 的版本标签指向这个分支，源码以 GitHub 标签为准。
2. 为该仓库创建有 `repo-release:rw` 权限的访问令牌。到 GitHub 仓库 Settings → Secrets and variables → Actions，先设置 Secret `CNB_TOKEN`，再设置 Variable `CNB_REPO`。变量只填组织和仓库路径，例如 `group/aurora`。
3. 在 Actions → Sync CNB release 选择 main，保留 dry_run 执行演练。演练不使用令牌，不写入 CNB。检查通过后，取消 dry_run 再运行一次，补发 GitHub 最新正式版。
4. 在未登录的浏览器检查 CNB 最新版，核对附件、无登录下载和两种架构的 Sparkle 更新。首次上线需实测国内网络和 GitHub Actions 到 CNB 的连通性。

## 日常发布

在 GitHub 手动发布最新正式版即触发同步，后续编辑标题与正文也会同步，草稿和预发布跳过。如果三份清单还未就绪，先发布安装包，再随 main 的 updates 清单提交补齐。使用 GitHub Actions 内置 GITHUB_TOKEN 提交的更新不会触发新的 push 工作流，这种情况手动执行同步。删除 CNB_REPO 可暂停自动同步。

- 所有安装包和增量包逐字节沿用 GitHub 附件。工作流检查文件长度和 SHA-256，清单副本只调整下载地址，保留 Sparkle 签名。
- 工作流从 CNB 草稿续传缺失的文件。重复执行时核对同名附件，冲突时停止。不会删除或覆盖已发布附件。
- 发布后匿名读取清单和每个附件的文件头，记录分段下载支持情况。此步失败时版本可能已经公开，可重跑复查。
- 接口定义见 [CNB Open API](https://docs.cnb.cool/zh/develops/openapi.html)。

删除 GitHub 正式版时，工作流确认发布 ID 和同名标签对应的 Release 均已不存在，才撤下 CNB 同名版本。保留 Git 标签，不改清单。回退时先把 main 的三份清单一起还原到仍在发布的版本，待固定地址生效后再下架。推送清单按其中的版本同步，缺少旧版附件时从对应的 GitHub Release 补齐。

## 固定地址

CNB_TOKEN 还需该镜像仓库的 Git 推送权限。版本附件中的清单保留首次上传的快照。客户端读取 main 的 updates 目录，三份清单在附件核对后以一次 Git 提交一起生效。版本号相同的文案修订也会更新固定地址。

- [Windows、Android 和 iOS](https://cnb.cool/Aurora_CNB/Aurora/-/git/raw/main/updates/latest.json)
- [Apple 芯片](https://cnb.cool/Aurora_CNB/Aurora/-/git/raw/main/updates/macos-arm64.xml)
- [Intel Mac](https://cnb.cool/Aurora_CNB/Aurora/-/git/raw/main/updates/macos-x64.xml)

## 客户端选源设计

- 优先从 GitHub 获取更新信息，失败时读取 CNB 固定清单。检查清单中的版本号、附件来源、摘要和大小。iOS 仅检查版本。
- 下载时先请求上次成功的源，没有记录就先试 GitHub。首个源 300 ms 未返回有效数据再试另一源。以目标文件前 64 KiB 的实际接收用时选源，保留胜出连接并立即停止另一条。自动检查不探测大文件。
- 连续 5 秒无数据或请求失败时尝试另一源。持续低速时，只有备用源明显更快且剩余时间有收益才切换。每个包最多换源一次，网络变化后清除历史偏好。
- 续传须验证 206 和 Content-Range 的起点及总长。返回 200 时从头写入，校验失败时丢弃损坏内容。Windows 优先同一补丁换源，再回退完整包。Android 重新下载时释放旧安装会话。macOS 由 Sparkle 处理签名和增量安装，选择对应架构的清单，避免双启动安装任务。
- 实机验证 CNB 稳定清单地址、下载重定向、Range 和限流后再启用。客户端不内置发布令牌。
