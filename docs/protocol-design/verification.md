# 协议一致性要求

[协议总览](README.md) · [连接与会话授权](connection.md) · [即时码率与实时画质](live-bitrate.md) · [会话安全与隐私保护](session-safety.md) · [伴生服务](companion.md) · [运行时](runtime.md)

| 范围 | 一致性要求 |
| --- | --- |
| 身份与选路 | 应用清单、播放、会话控制和伴生请求绑定同一宿主 UUID、固定证书和所选路径对应的端点。中继租约失效后停止使用映射端口。换路重新核对目标，禁止回退到未经验证的缓存地址。 |
| 授权与撤销 | 校验客户端证书、配对或短期授权及活动会话所有权。禁用、解绑、停流后，旧请求不得修改新会话。伴生服务在每次请求时复核授权。 |
| 消息与错误 | 校验字段、类型、长度、取值范围及请求与响应的对应关系。仅将明确的 `unsupported` 或经认证的端点缺失视为缺少能力。超时、`unavailable`、证书不符和授权失败分别处理。 |
| 码率 | 初始协商和热调共用预算算法。每个活动串流只允许一个在途变更，原子校验并消耗 `revision`。区分已执行中的 `pending` 和未领取的 `expired`，只凭匹配的手动设置确认保存偏好。 |
| 视频格式 | 核对完整 VF、目标代次、关键帧和实际呈现。覆盖同尺寸换编码、位深变化、旧帧迟到、首帧先到、失败恢复和旧宿主兼容。画质变化不得重启播放器或重建串流连接。 |
| 显示与输入 | 改变画面映射时，核对切换代号、实际呈现帧及输入释放确认。状态不明时不得继续按旧坐标发送输入。 |
| 安全与隐私 | 同一逻辑会话重建传输时保留安全标识。旧会话的延迟收尾不得影响新会话。静音、增益、锁屏策略、隐私模式和素材保存均以宿主确认为准。 |
| 伴生数据 | 订阅、证书、复制标识、方向和长度必须匹配。拒绝敏感剪贴板内容、越界文件路径和已失效的传输。凭据及剪贴板正文不得写入日志。 |

## 实现与校验入口

- 连接与授权见 [HostCompanionTests.cpp](../../desktop/app/src/companion/host/tests/HostCompanionTests.cpp) · [Test-PinnedStreamerAccess.py](../../tests/runtime-entry/Test-PinnedStreamerAccess.py) · [转发测试](../../shared/tailnet/relay_test.go) · [配对来源测试](../../shared/tailnet/pair_source_test.go) · [双节点集成测试](../../shared/tailnet/node_integration_test.go) · [PairingClientFixtures.cpp](../../desktop/app/src/pairing/client/PairingClientFixtures.cpp) · [HostAdminClientTest.cpp](../../desktop/app/src/host/tests/HostAdminClientTest.cpp)。
- 会话与控制见 [SessionControlTests.cpp](../../desktop/runtime/stream/session-control/tests/SessionControlTests.cpp) · [SupervisorTests.cpp](../../desktop/app/src/session/tests/SupervisorTests.cpp) · [ControlTest.cpp](../../desktop/app/src/session/control/tests/ControlTest.cpp) · [StreamTests.cpp](../../desktop/app/src/session/tests/StreamTests.cpp) · [ControlAdapter.cpp](../../desktop/app/src/session/control/ControlAdapter.cpp)。
- 码率与隐私见 [CoverageGraceTests.cpp](../../desktop/runtime/host/privacy-overlay/CoverageGraceTests.cpp) · [BitrateTests.cpp](../../tests/upstream-bitrate/BitrateTests.cpp) · [PrivacyImageTests.cpp](../../tests/windows-privacy-image/PrivacyImageTests.cpp) · [VideoBitrateControl.h](../../desktop/runtime/host/VideoBitrateControl.h) · [BitrateSessionController.cpp](../../desktop/runtime/stream/session-control/BitrateSessionController.cpp)。
- 构建与平台见 [Replay.ps1](../../tests/qt-ui/Replay.ps1) · [build-macos.yml](../../.github/workflows/build-macos.yml) · [verify-native-macos.yml](../../.github/workflows/verify-native-macos.yml) · [tests/qt-macos-stream-toolbar/CMakeLists.txt](../../tests/qt-macos-stream-toolbar/CMakeLists.txt)。
