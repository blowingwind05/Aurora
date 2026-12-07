# Aurora Host Companion Wire Contract (`AURORA/AGENT/1`)

## 1. Desktop host identity
Aurora runs the companion in its host lifecycle. LAN, public IPv6, system Tailscale and the embedded Tailscale byte relay all carry TLS 1.2 or later to TCP 43827. Before sending any frame, including ping, the controller pins the SHA-256 of the host leaf certificate (DER) obtained over its authorized Tailscale channel and presents the paired client certificate and private key. Revalidate the pin and authorization on reconnect or route change. Omit the JSON auth field. A pin mismatch, missing credentials or a failed handshake ends the attempt.

The standalone Go compatibility tool is loopback-only. It requires a case-sensitive shared token for every method except ping. Certificate fingerprints are public and cannot serve as tokens. Terminal methods below apply only to that tool.

## 2. Transport & Framing
- **Protocol**: Line-delimited JSON-RPC 2.0 (`\n`-terminated UTF-8 JSON objects over TCP `43827`).
- **Request Envelope**:
  ```json
  {
    "jsonrpc": "2.0",
    "id": 1,
    "method": "system.capabilities",
    "params": {}
  }
  ```
- **Response Envelope**:
  ```json
  {
    "jsonrpc": "2.0",
    "id": 1,
    "result": { ... },
    "error": null
  }
  ```
  On error: `"error": { "code": -32000, "message": "..." }`.

## 3. Standard Methods & Payloads

### 3.1 `system.capabilities`
- **Params**: `{}`
- **Result**:
  ```json
  {
    "protocol": "AURORA/AGENT/1",
    "hostname": "Study-PC",
    "os": "windows",
    "arch": "amd64",
    "agentVersion": "0.8.0",
    "features": ["clipboard", "files", "power"],
    "displays": []
  }
  ```

### 3.2 `system.power`
- **Params**: `{ "action": "lock" | "sleep" | "restart" | "shutdown", "dryRun": false }`
- **Result**: `{ "accepted": true, "action": "restart" }`

### 3.3 `clipboard.get` / `clipboard.set`
- `clipboard.get` Params: `{}` -> Result: `{ "text": "..." }`
- `clipboard.set` Params: `{ "text": "..." }` -> Result: `{ "ok": true }`

### 3.4 Persistent Terminal Sessions (`terminal.*`)
- `terminal.create`:
  - Params: `{ "name": "main", "cols": 100, "rows": 32, "shell": "" }`
  - Result: `{ "sessionId": "term-...", "name": "main", "shell": "pwsh.exe", "cols": 100, "rows": 32, "createdAt": 1733130000 }`
- `terminal.list`:
  - Params: `{}`
  - Result: `{ "sessions": [ { "sessionId": "term-...", "name": "main", "shell": "pwsh.exe", "alive": true } ] }`
- `terminal.write`:
  - Params: `{ "sessionId": "term-...", "data": "ls -la\n" }`
  - Result: `{ "written": 7 }`
- `terminal.read`:
  - Params: `{ "sessionId": "term-...", "offset": 0, "maxBytes": 16384 }`
  - Result: `{ "data": "...", "nextOffset": 128, "eof": false }` (ring/scrollback buffer so mobile clients can reconnect seamlessly!)
- `terminal.resize`:
  - Params: `{ "sessionId": "term-...", "cols": 120, "rows": 40 }`
  - Result: `{ "ok": true }`
- `terminal.close`:
  - Params: `{ "sessionId": "term-..." }`
  - Result: `{ "closed": true }`

### 3.5 Safe Sandboxed File Transfer (`fs.*`)
All relative paths resolve strictly inside the configured `rootDir` (default `~/Downloads/AuroraShare`), rejecting `..` or symlink escapes outside `rootDir`.
- `fs.list`:
  - Params: `{ "path": "." }`
  - Result: `{ "entries": [ { "name": "report.pdf", "path": "report.pdf", "isDir": false, "size": 10240, "modTime": 1733130000 } ] }`
- `fs.upload`:
  - Params: `{ "path": "notes.txt", "offset": 0, "dataBase64": "...", "truncate": true }`
  - Result: `{ "written": 512, "totalSize": 512 }`
- `fs.download`:
  - Params: `{ "path": "notes.txt", "offset": 0, "maxBytes": 65536 }`
  - Result: `{ "dataBase64": "...", "offset": 0, "size": 512, "totalSize": 512, "eof": true, "sha256": "..." }`
