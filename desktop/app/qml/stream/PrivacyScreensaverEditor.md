# 串流隐私屏保编辑器

`PrivacyScreensaverEditor` 是可放入窗口、弹层或页面的 `FocusScope`。调用方提供尺寸、打开和关闭动作，并负责当前串流的设备身份和远端状态。编辑器只读取包内壁纸和本地预览 URL。

调用 `beginEdit(deviceName, savedStyle, initialDraft)` 打开一次编辑。`initialDraft` 可省略，默认使用已确认的 `savedStyle`。没有已保存图片时展示「极光蓝 · A」。打开后可调用 `focusEditor()` 设置键盘焦点。处理 `closeRequested()` 后调用 `endEdit()`，待返回的旧请求会失效。

## 图库和取景

将调用方的图片数组绑定到 `library`，默认值为 `[]`。增删图片后由调用方发布新数组。编辑器只读取数组和条目，按稳定的 `id` 在本次编辑期间记住每张图的取景。点击缩略图可切换，进入「管理」后点击缩略图或右上角的 × 会请求删除。删除当前图片后优先回到仍可用的已保存样式，否则选中「极光蓝 · A」。删除操作不会自动提交屏保。

预设只需提供 `{kind: "preset", id}`，名称和预览由包内目录解析。自定义条目和保存快照采用以下格式。

```js
{kind: "custom", id: "photo-1", name: "海岸.webp",
 previewUrl: "file:///C:/Pictures/coast.webp", aspect: 1.5, scale: 1, x: 0, y: 0}
```

- `previewUrl` 可用本地盘 `file:///…`、资源 `qrc:/…` 或受大小限制的 PNG 数据 URL。设备已确认的样式可以只保留标识，保存新选择前须有可读取的预览。
- `aspect` 是图片宽除以高。16∶9 画框以铺满为 100%，`scale` 范围为 1 至 3。滑块步长为 1%，加减按钮每次调整 10 个百分点。
- `x`、`y` 是图片中心相对画框中心的偏移，分别以框宽、框高为单位，向右、向下为正。取景时限制偏移以覆盖整个画框。还原取景设为 `scale = 1`、`x = y = 0`。

## 控制器接口

| 接口 | 调用方行为 |
| --- | --- |
| `filesDropped(var urls)` | 接收整批 URL，异步校验并导入。更新图库后调用 `selectStyle(style)` 选中首张就绪图片。这一路没有选择器请求号，调用方需丢弃旧会话的异步结果。 |
| `importRequested(int requestId)` | 打开原生多选文件选择器。更新图库后调用一次 `provideImport(requestId, style)` 提供首张可用图片。预览解码成功才切换草稿。取消或失败调用 `finishImport(requestId, message)`，取消可传空字符串。 |
| `removeImageRequested(string id)` | 由调用方删除并刷新 `library`。 |
| `saveRequested(int requestId, var style)` | 由调用方持久化样式及取景，向当前设备提交，保留本次提交快照。 |
| `finishDesktopSave(requestId, success, submittedStyle)` | 桌面控制器传回请求号、布尔结果及提交快照。返回值与 `completeSave` 一致，过期请求返回 `false`。 |
| `completeSave(requestId, outcome, message, confirmedStyle)` | 远端确认传 `PrivacyScreensaverEditor.Succeeded`，明确失败传 `Failed`。确认丢失传 `Unconfirmed`，允许关闭但禁止重复保存。保留 macOS 的调用方式。 |
| `reconcileSaved(requestId, confirmedStyle)` | 同一设备重新读取确认结果后调用。若与提交不符，更新已确认记录并保留草稿供重试。 |

`available` 控制编辑权限。保留 `disabledReason`、`importHint` 和消息参数以兼容调用方，界面不展示额外提示。保存按钮默认显示「保存并应用」，提交时显示「保存中…」至少 500 毫秒，收到明确结果后显示「已应用」或「重试」约 1.5 秒。切换或修改草稿时清除旧反馈。
