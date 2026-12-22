# 宿主机伴生服务线协议（`AURORA/AGENT/1`）

Windows 的 [服务宿主](../../desktop/runtime/host/AuroraHostCompanion.cpp) 和 [Qt 宿主](../../desktop/app/src/companion/host/HostCompanionServer.cpp) 在 TCP 43827 上提供同一套接口。控制消息通过 WSS 传输，剪贴板图片和文件使用独立的 HTTPS 请求。两条连接都需要双向 TLS。

## 1. 传输与零信任鉴权

- **全路径强制 mTLS（TLS 1.2+）**：无论走局域网、公网 IPv6、系统 Tailscale 还是内置 `AuroraTailnet` 字节中继，全部运行在双向 TLS 之上；禁用 TLS Session Ticket 与 Session Sharing，绝不走明文 TCP，也不允许回环免密。
- **帧前宿主证书固定（Certificate Pinning）**：主控在发送包括 `ping` 在内的第一帧之前，必须校验经 Tailscale 认证通道获取的 32 字节宿主叶证书（DER）SHA-256 指纹，并使用已配对客户端证书及对应私钥完成握手；指纹不匹配、凭据缺失或握手失败立即断开。
- **服务端校验**：
  - 握手阶段核验客户端证书有效性与 Sunshine 配对记录（`named_devices` 中的 `enabled`、`aurora_unpaired` 及 Tailscale 短期 `ClientProof` 授权）；
  - 已建立的长连接在每条请求前继续核验配对未撤销/未禁用；宿主登出或清理授权（`clearGrants`）时立即断开活跃连接；
  - 遇到非法 JSON、超限帧或 HTTP 走私帧立即返回错误并断开连接。
- **报文中不携带明文 `auth` 字段**：证书指纹是公开信息，绝不充当静态口令。

## 2. 帧格式

客户端向 `/rpc` 发起 HTTP/1.1 WebSocket 升级。每条文本消息携带一个 UTF-8 JSON-RPC 2.0 对象，使用 WebSocket 消息边界。客户端掩码，不协商压缩扩展。控制消息上限 4 MiB，剪贴板控制消息上限 3 MiB。

- **请求**：
  ```json
  { "jsonrpc": "2.0", "id": 1, "method": "ping", "params": {} }
  ```
- **响应**：
  ```json
  { "jsonrpc": "2.0", "id": 1, "result": { "protocol": "AURORA/AGENT/1" } }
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
    "features": ["clipboard", "clipboardV3", "files", "lockState", "power"],
    "displays": []
  }
  ```

### 3.3 `system.lockState`

请求参数为 `{}`。示例响应为 `{"sessionStateKnown":true,"locked":true,"supported":false,"lockCurtain":true}`。

- 仅当 `sessionStateKnown` 为真且 `locked` 为布尔值时报告锁屏状态。其他情况为未知。`supported` 单独表示操作能力。
- Windows 服务读取控制台的 [WTS 会话标志](https://learn.microsoft.com/en-us/windows/win32/api/wtsapi32/ns-wtsapi32-wtsinfoex_level1_w)。[输入桌面](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-openinputdesktop)名称不能单独确定锁屏状态。会话已锁定而输入桌面仍为 `Default` 时，`lockCurtain:true` 只表示锁屏封面。
- 可检查凭据输入焦点时返回 `focusSupported:true` 和 `passwordFocused`。自动解锁必须先确认输入框焦点，无法确认时停止输入。
- Windows 普通进程使用 WTS 会话信息，状态未知时再检查活动输入桌面。macOS 使用 `CGSessionCopyCurrentDictionary()` 的 `CGSSessionScreenIsLocked`。

### 3.4 剪贴板订阅与内容传输

剪贴板订阅要求宿主声明 `clipboard` 和 `clipboardV3`。主控在已认证的 WSS 连接上请求 `clipboard.subscribe`，成功回复 `{"ok":true,"session":"<UUID>"}`。订阅从当前剪贴板版本开始。初次连接、恢复焦点、重连都不上传旧内容。移动端只在允许控制、正在播放且前台获得焦点时启用。双方跳过系统标记的敏感内容。

主控复制后用 `clipboard.sync` 发送元数据。宿主复制后用不带请求编号的 `clipboard.changed` 主动通知，参数含 `ok:true`。空闲连接保活无需传送剪贴板内容。文字和图片的长度均以字节为单位。以下示例省略 JSON-RPC 外层。

```json
{"offer":{"kind":"text","id":"dfedc315-8159-4014-bde2-75366d272716","size":6,"text":"你好"}}
{"offer":{"kind":"png","id":"c50d4d54-132a-468d-9ca7-1ec3f604e239","size":3145728}}
```

- 文字用 UTF-8，最多 256 KiB，不含空字符。图片单边至多 16384 像素，最多 33554432 像素，PNG 最多 32 MiB。校验规则见 [共享实现](../../shared/session/aurora_clipboard.cpp)。
- 主控收到图片通知后，在同一端口另建双向 TLS 连接，用 `GET /clipboard/<id>` 请求图片。反向传输时，主控等到宿主的 `pull` 后再 `PUT /clipboard/<id>`。两者都带 `X-Aurora-Session` 订阅标识。宿主核对当前订阅、客户端证书、复制标识、方向和长度。正文为 `application/octet-stream`，须有准确的 `Content-Length`，不使用 JSON 分块。PUT 成功返回 `{"ok":true,"applied":"<id>"}`。
- 电脑之间的文件和目录只先发 `files` 清单，包含按顺序排列的 `entries`。接收端首次索取内容时才传输，正文按清单顺序排列，总量最多 16 GiB。剪贴板管理器读取也可能提前触发。移动端拒绝文件清单。
- `applied` 表示写入成功，`offered` 表示已提供延迟读取入口，`reject` 表示拒绝。新复制可以取消前一项，迟到的数据不能覆盖新内容。关闭同步用 `{"stop":true}` 或断开连接。剪贴板正文及凭据不得写入日志。
- Windows 服务与当前登录用户的桌面程序通过本机管道转交数据。管道内的 JSON 头标记 `binary:true` 和 `length`，换行后紧跟指定长度的原始字节。PNG 每张一次交接，文件分段读写。锁屏、换用户或撤销授权时停止交付。
- `clipboard.get/set` 仅作单次文本读写。设备壁纸沿用既有 HTTPS 接口返回 JPEG，和剪贴板订阅独立。

### 3.5 `system.power`

仅在宿主声明 `power` 且当前节点与授权仍有效时发送。内置节点使用租约提供的伴生端口，系统节点使用 43827。应答须确认同一动作，超时或断开后不重发。桌面锁屏使用此方法，重启和关机在宿主声明 `AuroraPower` 时使用对应的 HTTPS 操作。

- 参数 `action` 取 `lock`、`sleep`、`restart` 或 `shutdown`。可选布尔值 `dryRun` 默认关闭，为真时不执行动作。
- **Result**：`{ "accepted": true, "action": "restart" }`

### 3.6 沙箱文件传输（`fs.*`）
所有相对路径严格限定在宿主共享根目录（默认 `~/Downloads/AuroraShare`）内，拒绝 `..` 路径穿越、符号链接逃逸与 Windows NTFS ADS：
- `fs.list`：Params `{ "path": "." }` → Result `{ "entries": [ { "name": "...", "path": "...", "isDir": false, "size": 1024, "modTime": 1733130000 } ] }`
- `fs.upload`：Params `{ "path": "notes.txt", "offset": 0, "dataBase64": "...", "truncate": true }` → Result `{ "written": 512, "totalSize": 512 }`
- `fs.download`：Params `{ "path": "notes.txt", "offset": 0, "maxBytes": 65536 }` → Result `{ "dataBase64": "...", "offset": 0, "size": 512, "totalSize": 512, "eof": true, "sha256": "...", "sha256Scope": "chunk" }`

文件分块最多 256 KiB，`offset` 以字节为单位，下载的 `maxBytes` 默认为 65536。`sha256Scope` 为 `chunk`，摘要只覆盖本次返回的原始字节。

### 3.7 `terminal.*`

两种宿主均拒绝 `terminal.*`，返回 JSON-RPC 错误 `-32601`（`terminal feature disabled`）。
