# 会话安全控制

串流建立后，主控在后台读取安全状态。会话活跃且状态未确认时，主控会继续读取，间隔逐步延长。Mac 进入「安全」时也会补读，期间仍可直接操作。Mac 主控收到较早的读取结果时，会保留后续操作已确认的状态。自动锁屏和恢复声音在当前会话内生效。静音只影响被控端本地播放，主控继续收到串流的声音。旧版被控端保留原有的下次连接声音设置。

Aurora 为每次远控生成一个由 32 个小写十六进制字符组成的会话标识。在已配对的 HTTPS 连接中，Moonlight 通过 /launch 或 /resume 的 auroraSafetySession 参数交付该标识。切换物理显示器、切换虚拟显示器、切换连接路径与重新建立播放时沿用同一个标识。被控端同时校验主控证书和活动会话标识，并限制为单一活动主控。Linux 和不带此标识的旧客户端沿用原有路径。

主控按当前账号和已配对的被控设备保存控制中心的选项。画质、全屏、音频布局和输入偏好在下次建连时读取。安全开关、采集音量和隐私模式按被控端的确认结果保存，在下一次会话具备相应能力时恢复。关屏或恢复显示器后，主控重读显示器清单，使用被控端确认的当前采集输出更新顶栏。

## 请求与应答

请求使用当前已验证路径上的配对 HTTPS。

`POST /aurora-session-safety?session=<id>&action=<action>`

请求体为空。操作值是 `status`、`mute-on`、`mute-off`、`restore-on`、`restore-off`、`lock-on`、`lock-off` 和 `finish`。响应 `ok` 后依次返回六个布尔值，用单个空格分隔，每个值为 `0` 或 `1`：

1. 被控端已静音。
2. 远控结束时恢复声音。
3. 远控结束时锁屏。
4. 当前音频路径支持即时静音。
5. 当前输出支持结束后保持静音。
6. 当前交互桌面支持锁屏。

`pending` 表示等待音频线程确认。主控刷新状态后更新开关。`unavailable`、`rejected`、`failed` 和 `unsupported` 表示操作未确认或当前不适用。没有该端点的旧版被控端按不支持处理。

## 会话结束

明确结束时，主控可以发送 `finish`。被控端等媒体线程停下、还原显示器和隐私保护后执行声音收尾及锁屏。遇到意外断线时，先留 45 秒给同一证书、同一标识恢复串流。成功接回后旧的结束任务失效。其他会话开始后，旧会话的延迟任务不会锁住新会话。

实现见 [被控端会话状态](../../desktop/upstream/sunshine-aurora/src/aurora_session_safety.h)、[被控端平台动作](../../desktop/upstream/sunshine-aurora/src/platform/aurora_session_safety.h)、[主控 HTTPS 封装](../../desktop/upstream/moonlight-aurora/app/backend/nvhttp.cpp) 和 [会话状态回归](../../desktop/upstream/sunshine-aurora/tests/unit/test_aurora_session_safety.cpp)。
