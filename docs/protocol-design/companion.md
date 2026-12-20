# 宿主机伴生服务线协议（`AURORA/AGENT/1`）

本协议定义了 Aurora 桌面端宿主伴生服务 [`HostCompanionServer`](../../desktop/app/src/companion/host/HostCompanionServer.cpp) 与主控端 [`CompanionClient`](../../desktop/app/src/companion/CompanionClient.cpp) 之间在 TCP `43827` 上使用的 JSON-RPC 2.0 线协议。早期根目录下的独立 Go 实现（`agent/`）已退役，桌面端统一由宿主生命周期内托管的 `HostCompanionServer` 承接。

## 1. 传输与零信任鉴权

- **全路径强制 mTLS（TLS 1.2+）**：无论走局域网、公网 IPv6、系统 Tailscale 还是内置 `AuroraTailnet` 字节中继，全部运行在双向 TLS 之上；禁用 TLS Session Ticket 与 Session Sharing，绝不走明文 TCP，也不允许回环免密。
- **帧前宿主证书固定（Certificate Pinning）**：主控在发送包括 `ping` 在内的第一帧之前，必须校验经 Tailscale 认证通道获取的 32 字节宿主叶证书（DER）SHA-256 指纹，并出示已配对客户端证书与私钥；指纹不匹配、凭据缺失或握手失败立即断开。
- **服务端校验**：
  - 握手阶段核验客户端证书有效性与 Sunshine 配对记录（`named_devices` 中的 `enabled`、`aurora_unpaired` 及 Tailscale 短期 `ClientProof` 授权）；
  - 已建立的长连接在每条请求前继续核验配对未撤销/未禁用；宿主登出或清理授权（`clearGrants`）时立即断开活跃连接；
  - 遇到非法 JSON、超限帧或 HTTP 走私帧立即返回错误并断开连接。
- **报文中不携带明文 `auth` 字段**：证书指纹是公开信息，绝不充当静态口令。

## 2. 帧格式

- **编码**：UTF-8，换行符（`\n`）分隔的单行 JSON-RPC 2.0 对象，单行上限 4 MiB，单次剪贴板/文件块载荷上限 **256 KiB**。
- **请求**：
  ```json
  { "jsonrpc": "2.0", "id": 1, "method": "system.capabilities", "params": {} }
  ```
- **响应**：
  ```json
  { "jsonrpc": "2.0", "id": 1, "result": { ... } }
  ```
  失败时返回：
  ```json
  { "jsonrpc": "2.0", "id": 1, "error": { "code": -32000, "message": "..." } }
  ```

## 3. 方法清单

### 3.1 `ping`
- **Params**：`{}`
- **Result**：`{ "protocol": "AURORA/AGENT/1" }`

### 3.2 `system.capabilities`
- **Params**：`{}`
- **Result**：
  ```json
  {
    "protocol": "AURORA/AGENT/1",
    "hostname": "Study-PC",
    "os": "windows",
    "arch": "amd64",
    "agentVersion": "0.8.0",
    "features": ["clipboard", "files", "lockState", "power"],
    "displays": []
  }
  ```

### 3.3 `system.lockState`（只读锁屏状态）
供主控端「锁屏时自动解锁」在注入密码前向宿主机确认当前是否确实处于锁屏界面：
- **Params**：`{}`
- **Result**：`{ "locked": true, "supported": true }`
- Windows 服务模式从当前控制台会话读取 [WTS 会话标志](https://learn.microsoft.com/en-us/windows/win32/api/wtsapi32/ns-wtsapi32-wtsinfoex_level1_w)。[输入桌面](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-openinputdesktop)的名字不能单独说明会话是否已锁定。
- 只读显示使用 `sessionStateKnown` 和 `locked`。只有前者为真且后者为布尔值时才显示已锁屏或已解锁，其余情况显示未知。普通宿主和 Windows 服务宿主都显式报告状态是否已知。操作能力由 `supported` 和平台权限独立决定。
- Windows 11 会话已锁定、输入桌面仍为 `Default` 时，宿主返回 `{"sessionStateKnown":true,"locked":true,"supported":false,"lockCurtain":true}`，本机记录 `state.locked_default`。兼容字段 `lockCurtain` 只标识锁屏封面，不能视作凭据输入框已聚焦。新主控也能解析早期宿主仅用 `lockCurtain` 标识封面的回复。
- 从封面切换期间，主控仍须确认凭据输入框的焦点。超时或无法确认时停止并提示手动解锁。会话标志未知或当前桌面不可用时，宿主记录 `state.unknown`。
- Windows 服务将最近 128 条请求摘要写入 `%ProgramData%\Aurora Host Control\companion-requests.log`。按本机生成的编号关联请求、处理结果及写入结果。`reply.written` 仅表示本机 TLS 写入完成，无法证明对方已处理回复。日志不含输入内容、原始请求或剪贴板数据。
- Windows 普通进程使用 WTS 会话信息，状态未知时再检查活动输入桌面。macOS 使用 `CGSessionCopyCurrentDictionary()` 的 `CGSSessionScreenIsLocked`。

### 3.4 `clipboard.get` / `clipboard.set`

桌面与手机使用[同一同步状态机](../../shared/session/aurora_clipboard.cpp)。手机按设备选择是否启用，默认关闭。启用时仅记录远端现有文本的 SHA-256 摘要，不覆盖本机或上传原有文本。会话在前台且允许控制时，监听本机复制，约每 1.2 秒检查远端。发生读写故障后按 2、4、8 秒退避。切换设备或停用后丢弃前一次会话的回包。

- Windows 服务仅在当前会话明确已解锁且普通桌面可用时连接剪贴板。读写前和返回结果前均复核，避免在会话刚锁定时交付前一次请求的内容。
- `clipboard.get`：Params `{}` → Result `{ "text": "..." }`
- `clipboard.set`：Params `{ "text": "..." }` → Result `{ "ok": true }`
- **约束**：UTF-8 文本不超过 256 KiB、不含空字符（`\0`）；读取时自动跳过密码管理器等标记的隐私/敏感剪贴板格式（Windows `ExcludeClipboardContentFromMonitorProcessing` 等，macOS `org.nspasteboard.ConcealedType` 等）。

### 3.5 `system.power`

Windows 和 macOS 设备卡片保留已声明 `AuroraPower` 的 HTTPS 操作。缺少该字段时，已识别的在线 Tailnet 被控设备可以进入确认弹窗。确认后通过当前账号和节点取得短期授权与宿主指纹，使用双向 TLS 查询 `system.capabilities`。内置节点走租约提供的伴生端口，系统节点走 43827。仅在协议匹配、声明 `power` 且节点仍有效时发送一次。应答必须确认同一动作，超时或断开均不重发。

- **Params**：`{ "action": "lock" | "sleep" | "restart" | "shutdown", "dryRun": false }`
- **Result**：`{ "accepted": true, "action": "restart" }`

### 3.6 沙箱文件传输（`fs.*`）
所有相对路径严格限定在宿主共享根目录（默认 `~/Downloads/AuroraShare`）内，拒绝 `..` 路径穿越、符号链接逃逸与 Windows NTFS ADS：
- `fs.list`：Params `{ "path": "." }` → Result `{ "entries": [ { "name": "...", "path": "...", "isDir": false, "size": 1024, "modTime": 1733130000 } ] }`
- `fs.upload`：Params `{ "path": "notes.txt", "offset": 0, "dataBase64": "...", "truncate": true }` → Result `{ "written": 512, "totalSize": 512 }`
- `fs.download`：Params `{ "path": "notes.txt", "offset": 0, "maxBytes": 65536 }` → Result `{ "dataBase64": "...", "offset": 0, "size": 512, "totalSize": 512, "eof": true, "sha256": "..." }`

### 3.7 `terminal.*`（桌面宿主默认禁用）
桌面端 `HostCompanionServer` 默认拒绝所有 `terminal.*` 调用并返回 JSON-RPC `-32601`（`terminal feature disabled`），避免在未设计独立终端隔离策略前暴露远程 Shell 攻击面。
