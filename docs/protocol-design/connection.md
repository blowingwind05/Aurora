# 连接与会话授权

[协议总览](README.md) · [即时码率与实时画质](live-bitrate.md) · [协议验收](verification.md)

Aurora 的连接安全基于一个简单且不可妥协的前提：**身份认证与信任定锚永远走 Tailscale，数据传输则按网络条件自动择优，且所有路径强制端到端 mTLS 与宿主证书指纹固定。**

无论是局域网直连、公网 IPv6 直连、系统 Tailscale 还是内置 Tailscale 中继，任何 IP、mDNS 广播或历史缓存都只作为「地址线索」，绝不单独作为信任依据。

---

## 一、零信任连接模型与生命周期

每次建连尝试都会绑定四项不可变锚点：**被控端 UUID**、**经 Tailscale 取得的 32 字节宿主 TLS 证书 SHA-256 指纹**、**精确目标端点（IP + 端口）**，以及**本次连接尝试标识**。

| 阶段 | 协议约定 | 为什么这么做 |
| --- | --- | --- |
| **1. 身份定锚（Tailscale）** | 主控通过已验证的 Tailscale 通道核对同账号与稳定节点 ID，取得被控端当前 GameStream 叶证书指纹、候选局域网/公网 IPv6 地址，以及本次授权挑战。 | 局域网广播可伪造、IP 会飘移；只有 Tailscale 控制面提供的账号与稳定节点 ID 是可信根。 |
| **2. 短期证书授权 / 配对** | 优先走基于 `ClientProof` 的无感短期证书授权（5 分钟有效、会话内后台续期）；老宿主回退到 GameStream PIN + 证书交换。 | 既消除手工输 PIN 摩擦，又把授权严格收敛到当前账号世代与节点，撤销或换号即可阻断新连接。 |
| **3. 路径优选与探测** | 按「局域网 → 公网 IPv6 → Tailscale」择优；任何探测（含 `route-probe <ip:port> <host-uuid> access`）都在发 HTTPS 请求前先校验固定证书指纹，再核对宿主 UUID 和 `PairStatus`。 | 防止发往错误主机或中间人节点；空宿主缓存场景同样具备完整防篡改能力。 |
| **4. 会话建立** | Sunshine 从已配对 `/launch` 或 `/resume` 的 mTLS 连接提取客户端证书身份，并将授权上下文绑定到随后的加密 RTSP 串流；视频真正开始输出后才开放会话控制。 | 确保控制请求只能由持有对应私钥且正在观看该串流的唯一主控发起。 |
| **5. 会话收尾与撤销** | 正常退出、换路、账号切换、解绑、禁用或中继租约失效均立即终止新的会话控制；子进程完全退出后再释放其占用的本地中继租约。 | 杜绝「旧租约被新连接复用」或「解绑后残余请求继续改写宿主状态」。 |

核心实现：[NativeDesktopSessions.cpp](../../desktop/app/src/desktop/NativeDesktopSessions.cpp) · [PairingClient.cpp](../../desktop/app/src/pairing/client/PairingClient.cpp) · [EmbeddedPairingHost.cpp](../../desktop/app/src/pairing/host/EmbeddedPairingHost.cpp) · [SystemPairingHost.cpp](../../desktop/app/src/pairing/systemhost/SystemPairingHost.cpp) · [Sunshine 会话身份](https://github.com/blowingwind05/Sunshine-aurora/blob/1d1e55da5ca5a11b9a36584f6d348f3543bf209c/src/nvhttp.cpp)

---

## 二、端到端 mTLS 与 `ClientProof` 短期授权

### 1. 应用层加密与证书固定

被控端按应用层规则强制加密 RTSP、控制通道、音频与视频，客户端与宿主私钥均只留在各自本地设备上，每次直连会话重新协商媒体加密密钥。

- **证书固定（Certificate Pinning）**：播放组件（`AuroraStream`）支持从空宿主缓存启动。在发出任何 GameStream HTTPS 请求前，先用 Tailscale 通道下发的 32 字节 SHA-256 指纹核对服务端叶证书；指纹不匹配时直接中止握手，绝不发出 HTTP 报文。
- **双向身份证明（mTLS）**：主控端同时出示已配对的 Moonlight 客户端证书并完成 TLS 私钥签名证明。若直连路径的指纹校验失败，可回退尝试已验证的 Tailscale 路径。

实现与验证：[Moonlight TLS 校验](../../desktop/upstream/moonlight-aurora/app/backend/nvhttp.cpp) · [双向 TLS 回环测试](../../tests/runtime-entry/Test-PinnedStreamerAccess.py)

### 2. `ClientProof` 挑战-应答授权流程

当主控与被控端都支持新授权协议时，首次授权与续期在同一次 Tailscale 认证通道内完成：

1. **发挑战**：被控端核对对端的 Tailscale 账号和稳定节点 ID，确认本机允许该节点连接后，生成随机挑战（仅在当前通道内有效）并返回宿主证书指纹与候选地址。
2. **签证明**：主控播放组件核对预期宿主指纹后，用本地客户端私钥对固定格式的二进制转录（Transcript）签名，向父进程返回公钥证书（上限 4096 字节）与签名（上限 1024 字节）。
3. **验签登记**：被控端在写入授权前再次复核对端节点与账号世代，通过已认证的本机管理接口将证明提交给 Sunshine。Sunshine 核对自身 GameStream 证书指纹并验签后登记该客户端。

`ClientProof` 签名转录严格按字节顺序拼接，定义见 [ClientProof.h](../../shared/protocol/ClientProof.h)：

| 顺序 | 字段 | 长度 | 说明 |
| --- | --- | --- | --- |
| 1 | 域分隔符 | 22 字节 | 以 `\0` 结尾的 `aurora-client-proof/1` |
| 2 | 随机数（Nonce） | 32 字节 | 本次挑战生成的随机值，防重放 |
| 3 | 宿主 TLS 指纹 | 32 字节 | 被控端 GameStream 叶证书 DER 的 SHA-256 |
| 4 | 授权范围摘要 | 32 字节 | 绑定双方节点与账号世代的 Tailscale 授权范围摘要 |
| 5 | 主控证书摘要 | 32 字节 | 主控端客户端证书 DER 的 SHA-256 |

### 3. 授权有效期、续期与撤销

- **5 分钟短租期**：经 `ClientProof` 签发的短期客户端证书授权单次有效期为 **5 分钟**，同一范围只允许续期原证书；桌面、Android 与 iOS 共用续期间隔，成功后约 210 秒再次申请，临时网络故障后约 5 秒重试。已建立的串流和新建的伴生 TLS 连接有不同的生命周期。
- **快速重连复用条件**：同账号快速重连时，必须同时满足「宿主证书指纹、本次宿主进程运行实例、主控证书、本地未过期续期时间」四项一致，才跳过重新签发。
- **重启与撤销不留后门**：证书绑定与撤销记录落盘；宿主重启后需重新取得短期授权；已被禁用或解绑的记录拒绝自动续期。被控端切换账号时，先经本机管理接口使旧授权全部失效，再开放新账号的授权入口。

实现入口：[内置节点复核](../../shared/tailnet/auxiliary.go) · [系统节点复核](../../desktop/app/src/pairing/systemhost/SystemPairingHost.cpp) · [引擎版本说明](../../desktop/upstream/README.md)

---

## 三、非媒体伴生服务的同源安全边界

除 GameStream 媒体通道外，宿主机生命周期内还会拉起非媒体伴生服务 `HostCompanionServer`（协议 `AURORA/AGENT/1`，换行分隔的 JSON-RPC 2.0，默认监听 TCP `43827`，提供剪贴板读写、锁屏状态只读查询、沙箱文件传输和系统电源操作）。

它**完全继承上述零信任模型，没有例外**：

- **同一套传输与证书**：无论走局域网、公网 IPv6、系统 Tailscale 还是内置 Tailscale 字节中继，全部强制 **TLS 1.2+** 双向认证（禁用 TLS Session Ticket 与 Session Sharing），且复用宿主的 GameStream 证书与私钥。
- **帧前强制 Pinning**：主控在发送包括 `ping` 在内的第一帧 JSON 之前，必须先校验从 Tailscale 认证通道获得的 32 字节宿主叶证书 SHA-256 指纹，并出示已配对的客户端证书与私钥；指纹不匹配、凭据缺失或握手失败直接断开。
- **服务端逐连接鉴权**：服务端读取 Sunshine 配对状态（`named_devices`）及当前短期授权表核验对端证书有效性、启用状态与过期时间；不走明文 TCP，也不允许通过 `127.0.0.1` / loopback 绕过校验（非内置中继模式下，控制适配器会直接拒绝 loopback 端点）。
- **换路与重连重验**：重连或路径切换时重新校验宿主指纹与授权，JSON 报文中不再携带明文 `auth` 令牌（证书指纹属于公开信息，绝不充当令牌）。

详细线协议与方法清单见 [companion.md](companion.md)，服务端与单测见 [HostCompanionServer.cpp](../../desktop/app/src/companion/host/HostCompanionServer.cpp) 与 [HostCompanionTests.cpp](../../desktop/app/src/companion/host/tests/HostCompanionTests.cpp)。

---

## 四、四类网络路径与租约规则

| 路径类型 | 媒体播放与会话控制如何路由 | 关键约束 |
| --- | --- | --- |
| **局域网（IPv4 / IPv6）** | 直连所选 Sunshine 地址；控制请求复用同一地址的 GameStream HTTPS 端口与已固定证书。 | 只要身份与连通性探测通过，优先直连，不经中继。 |
| **公网 IPv6** | 由 Tailscale 认证通道返回宿主指纹与至多 **4 个**公网 IPv6 候选；仅在无可用局域网或持续弱网时逐一实测。 | 仍强制固定证书 mTLS；需要宿主具备 IPv6 监听与公网可达性。 |
| **系统 Tailscale** | 经本机系统 Tailscale 虚拟网卡直连目标节点，沿用直连证书固定规则。 | 账号与节点状态由系统客户端适配器持续核验。 |
| **内置 Tailscale（`AuroraTailnet`）** | 主控为目标节点申请本地回环转发租约，透传 GameStream TCP（`base`、`base-5`、`base+21`）、UDP（`base+9/+10/+11`）及伴生 TCP `43827`；绝不暴露 Web 管理口（`base+1`）。 | 中继仅做字节透传，TLS 握手与证书校验仍由两端端到端完成；租约失效即停止新控制请求。 |

控制请求必须沿当前会话已选路径发出。一旦租约失效、账号变化或证书指纹不匹配，立即中止新请求并交由建连流程重新选路。

实现入口：[relay.go](../../shared/tailnet/relay.go) · [EmbeddedStatusClient.cpp](../../desktop/app/src/tailscale/EmbeddedStatusClient.cpp) · [SessionPrivacy.cpp](../../desktop/app/src/session/SessionPrivacy.cpp) · [ControlAdapter.cpp](../../desktop/app/src/session/control/ControlAdapter.cpp)

---

## 五、自动选路、弱网切换与断链恢复

所有探测与切换都严格绑定到**同一次连接尝试、同一 Tailscale 授权和同一宿主证书指纹**；账号或节点授权变化会立刻取消在途探测并丢弃旧样本。

### 1. 首次建连与后台比选

宿主通过同账号 Tailscale 查询和授权应答返回当前可用网卡上的公网 IPv6 候选。新宿主默认双栈，管理接口保持本机访问。返回地址前检查 IPv6 HTTPS 和 RTSP 监听，成功的空列表撤回旧候选。主控在每轮测路前通过系统路由表检查到目标的 IPv6 出口，不向外部测速站发送流量。无路由的候选直接跳过，连续三次未成功的公网候选暂停 60 秒后重测，换网或候选变化可提前重试。监听和本机出口都无法保证公网入站，仍需固定证书的 HTTPS 探测和实际收帧确认。

桌面设备列表在空闲且能查询同账号在线设备时，按节点缓存公网 IPv6 的查询结果。距上次查询满 30 秒后，下次刷新设备目录时可重新查询。对端 Tailscale 地址改变时可提前查。成功返回空列表会清除旧公网地址，网络超时则保留上次结果等待复查。

播放期间，使用短期授权的会话在续期成功时同步更新候选列表，正常续期间隔为 210 秒。只有宿主证书与会话绑定一致才接受。候选变化后丢弃旧的后台比较结果，当前画面继续播放。断链恢复也会重新请求候选。桌面和移动主控共用同一组路线比较规则。

- 局域网可用时直接起播。
- 无可用局域网时，先用已验证的 Tailscale 路径起播以保障首帧速度，出画后再在后台用加密探测比选公网 IPv6 候选（若 Tailscale 起播失败，则直接尝试已认证的 IPv6 候选）。
- 后台比选窗口最长 **12 秒**：候选路径需至少成功 **2 次**加密探测，并在延迟或成功率上超过配置阈值才会触发切换。

### 2. 运行期弱网切换与局域网回迁

连接详情按实际选中的端点区分局域网、公网 IPv6 和 Tailscale。进入播放后每 3 秒查询一次当前 Tailscale 节点，内置与 Windows 系统节点共用 [路径判断](../../shared/tailnet/path.go)。只有本机、对端节点 ID、地址与活动记录匹配，才使用 `CurAddr` 或 `PeerRelay`。缺少这两类证据时，最多发起一次有时限的 Tailscale 路径探测，以实际回复中的区域 ID 确认 DERP。配置区域、回环地址和本地转发租约不构成中继证据。晚于 2.5 秒的回复丢弃，8 秒无有效刷新则显示未知。该信息只用于诊断，不直接决定换路或码率。

手机通过内置节点的 `stream-path` RPC 查询本次 `open` 返回的媒体租约。节点从租约和当前账户快照取得两端稳定 ID 与实际对端地址，使用同一套路径判断，返回前再次核对租约。租约已关闭、对端已变化或没有路径证据时返回 `unknown`，性能统计仅标注 Tailscale。这个请求不会更改授权或路由。

同一 Tailscale 路线内部可能从 DERP 转成 P2P。切换局域网、尾网和公网 IPv6 时，主控停止原传输并通过 `/resume` 续接同一应用，期间可能短暂停画。短时拥塞优先由[会话内码率调整](live-bitrate.md)处理，两套机制独立观察。

- **定时比选**：播放中每轮结束约 30 秒后重新测量。主控在 Tailscale 和公网 IPv6 之间双向比较，公网候选不会因为之前测过就永久跳过。弱网提示和自适应码率不参与测路计时。移动端换网会提前测路，切换后保留 30 秒冷却，传输中断时直接尝试恢复。
- **局域网优先**：先测当前路径和可用的局域网候选。局域网连续 3 次成功且中位延迟不超过 50 毫秒就结束本轮，当前路线没有明显优势时优先使用这条局域网。普通候选至少成功 2 次且成功次数不低于当前路线。中位延迟至少降低 15 毫秒或当前值的 20%（取较大者），或成功次数更多且延迟不增加，才具备切换条件。

### 3. 安全交接与断链自动恢复

手机先核对候选的证书指纹、宿主 UUID 和当前应用。主动换路期间保留原中继租约，候选出画后再释放。失败可退回原路径一次。操作沿用逻辑会话标识，不发送结束动作。只有传输层明确报告失联才进入断链恢复，用户主动退出不会触发恢复。手机真机跨网仍待验收。

- **交接前提**：换路前必须确认隐私保护已关闭（或宿主经认证返回不支持隐私接口），且没有在途的显示/音量等互斥操作。Windows 走会话窗口停流通知；macOS 由父进程通过标准输入发送 `aurora-route-switch/1,stop`，播放进程在 SDL 主线程核对隐私状态与在途操作，若不满足安全条件则否决交接并保持原播放。
- **应用无感续接**：旧播放进程正常停流退出后，新路径调用 GameStream `/resume` 恢复原远端应用，并协商全新的媒体密钥与控制令牌；若新路径起播失败，最多回退尝试原路径一次。旧子进程完全退出后再释放旧中继租约。
- **断链自动恢复**：已绑定证书的会话若意外中断传输（含 Windows 中继租约失效），先通过 Tailscale 复核原宿主指纹，再对备用路径做固定证书 HTTPS 实测，通过后自动 `/resume` 原应用。用户主动退出、被控端正常结束、`--quit-after` 退出，以及隐私状态未确认或变更中时，绝不自动恢复。

实现与回归：[NativeDesktopRouteQuality.cpp](../../desktop/app/src/desktop/NativeDesktopRouteQuality.cpp) · [SessionSupervisor.cpp](../../desktop/app/src/session/SessionSupervisor.cpp) · [AuroraStreamSessionProtocol.h](../../desktop/runtime/stream/AuroraStreamSessionProtocol.h) · [SupervisorTests.cpp](../../desktop/app/src/session/tests/SupervisorTests.cpp)

---

## 六、会话控制权限边界

- **唯一活动串流所有权**：Sunshine 先校验请求方客户端证书，再定位由该证书启动的唯一活动加密 RTSP 串流，且要求视频帧已开始输出。
- **编码线程二次复核**：所有排队进入编码线程或音频线程的控制操作都会关联所属授权；执行前再次确认授权未被撤销、会话仍在运行。
- **隐私与重协商互斥**：隐私控制涉及整机屏幕遮挡，任何重协商、换路或切屏前必须先确认遮罩已关闭，避免旧串流退出释放遮罩而主控界面误报「仍受保护」。

参考实现：[Sunshine 码率所有权校验](https://github.com/blowingwind05/Sunshine-aurora/blob/1d1e55da5ca5a11b9a36584f6d348f3543bf209c/src/rtsp.cpp) · [Sunshine 隐私资格检查](https://github.com/blowingwind05/Sunshine-aurora/blob/1d1e55da5ca5a11b9a36584f6d348f3543bf209c/src/nvhttp.cpp)
