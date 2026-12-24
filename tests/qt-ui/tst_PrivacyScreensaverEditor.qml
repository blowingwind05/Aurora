// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtTest 1.2
import "../../desktop/app/qml/stream" as Stream
import "../../desktop/app/qml/common" as Aurora

Item {
    id: fixture
    width: 800
    height: 660

    Stream.PrivacyScreensaverEditor {
        id: editor
        width: 686
        height: 460
        reduceMotion: true
    }

    SignalSpy { id: removals; target: editor; signalName: "removeImageRequested" }
    SignalSpy { id: drops; target: editor; signalName: "filesDropped" }
    SignalSpy { id: imports; target: editor; signalName: "importRequested" }
    SignalSpy { id: saves; target: editor; signalName: "saveRequested" }
    SignalSpy { id: closes; target: editor; signalName: "closeRequested" }

    TestCase {
        name: "PrivacyScreensaverEditor"
        when: windowShown

        function preset(id) { return { kind: "preset", id: id } }

        function custom(id, url) {
            return { kind: "custom", id: id, name: "本机图片.webp", previewUrl: url }
        }

        function control(name) {
            var item = findChild(editor, name)
            verify(item !== null, name)
            return item
        }

        function click(name) {
            var button = control(name)
            verify(button.enabled && button.visible, name + " is available")
            if (name.indexOf("privacyPreset:") === 0)
                button.forceActiveFocus(Qt.TabFocusReason)
            if (name === "privacyEditorImport")
                button.forceActiveFocus(Qt.TabFocusReason)
            mouseClick(button)
        }

        function init() {
            editor.library = []
            removals.clear()
            drops.clear()
            imports.clear()
            saves.clear()
            closes.clear()
            editor.available = true
            editor.disabledReason = ""
            editor.width = 686
            editor.height = 630
            editor.beginEdit("书房主机", preset("aurora-black"))
            tryCompare(control("privacyEditorPreview"), "ready", true)
        }

        function test_headerAndPreview() {
            const title = control("privacyEditorTitle")
            const close = control("privacyEditorClose")
            const section = control("privacyEditorPreviewSection")
            const heading = control("privacyEditorPreviewHeading")
            const preview = control("privacyEditorPreview")
            compare(title.text, "设置隐私屏保")
            compare(heading.text, "本地预览")
            verify(!findChild(editor, "privacyEditorDevice"))
            verify(!findChild(editor, "privacyEditorDraftName"))
            for (const w of [686, 386]) {
                editor.width = w
                waitForRendering(editor)
                verify(title.visible && close.visible && heading.visible)
                verify(Math.abs(title.mapToItem(editor, 0, title.height / 2).y
                                - close.mapToItem(editor, 0, close.height / 2).y) <= 0.5)
                compare(heading.width, section.width)
                verify(section.height > preview.y + preview.height)
                verify(Math.abs(preview.height * 16 / 9 - preview.width) < 0.01)
            }
        }

        function test_firstUseHasOnlyRealPresets() {
            editor.beginEdit("Mac", null)
            compare(editor.savedId, "aurora-gradient")
            verify(control("privacyPreset:aurora-gradient").selected)
            verify(!editor.dirty)
            verify(!editor.normalizeStyle({id: "default", kind: "default"}))
        }

        function test_presetsAndDraft() {
            verify(!editor.normalizeStyle(preset("mountain-valley")))
            var expected = ["aurora-gradient", "aurora-black", "aurora-gradient-icon", "aurora-black-icon", "aurora-gradient-caps", "aurora-black-caps", "aurora-paper", "aurora-blue"]
            compare(editor.presets.length, expected.length)
            compare(editor.savedId, "aurora-black")
            compare(editor.draft.id, editor.savedId)
            verify(!control("privacyEditorSave").enabled)
            for (var i = 0; i < expected.length; ++i) {
                var id = expected[i]
                compare(editor.presets[i].id, id)
                verify(control("privacyPreset:" + id).visible)
                compare(control("privacyPreset:" + id).text, editor.presets[i].name)
                tryCompare(control("privacyThumbnail:" + id), "ready", true)
                verify(String(editor.presetUrl(id)).endsWith("/Wallpapers/" + id + ".webp"))
            }

            click("privacyPreset:aurora-blue")
            compare(editor.draft.id, "aurora-blue")
            verify(control("privacyPreset:aurora-blue").selected)
            verify(!control("privacyPreset:aurora-black").selected)
            verify(!findChild(editor, "privacyEditorReset"))
            click("privacyPreset:aurora-gradient")
            compare(editor.draft.id, "aurora-gradient")
            compare(editor.savedId, "aurora-black")
            compare(saves.count, 0)
            click("privacyPreset:aurora-black")
            verify(!editor.dirty)
            verify(!control("privacyEditorSave").enabled)
        }

        function test_importChecksAndRaces() {
            compare(editor.localPreviewUrl("file://not-local.invalid/example.webp"), "")
            compare(editor.localPreviewUrl("file:////not-local.invalid/example.webp"), "")
            click("privacyEditorImport")
            compare(imports.count, 1)
            var id = imports.signalArguments[0][0]
            verify(editor.provideImport(id, custom("untrusted", "https://example.invalid/picture.webp")))
            compare(editor.draft.id, "aurora-black")
            verify(!findChild(editor, "privacyEditorImportFeedback"))

            click("privacyEditorImport")
            id = imports.signalArguments[1][0]
            ignoreWarning(/QML (?:QQuick)?Image: Cannot open: .*\/Wallpapers\/missing\.webp$/)
            verify(editor.provideImport(id, custom("bad", Aurora.AuroraTheme.desktopAsset("Wallpapers/missing.webp"))))
            tryCompare(control("privacyEditorImport"), "enabled", true)
            compare(editor.draft.id, "aurora-black")

            click("privacyEditorImport")
            id = imports.signalArguments[2][0]
            verify(editor.provideImport(id, custom("custom-a", editor.presetUrl("aurora-paper"))))
            tryVerify(function() { return editor.draft.name === "本机图片.webp" })
            tryCompare(control("privacyEditorPreview"), "ready", true)
            compare(editor.draft.id, "custom-a")
            compare(editor.savedId, "aurora-black")
            compare(saves.count, 0)

            click("privacyEditorImport")
            id = imports.signalArguments[3][0]
            editor.beginEdit("卧室主机", preset("aurora-paper"))
            verify(!editor.provideImport(id, custom("stale", editor.presetUrl("aurora-paper"))))
            compare(editor.draft.id, "aurora-paper")
        }

        function test_localPreviewAndClose() {
            verify(!findChild(editor, "privacyEditorTogglePreview"))
            verify(!findChild(editor, "privacyEditorStatus"))
            compare(control("privacyEditorSave").text, "保存并应用")
            editor.focusEditor()
            keyClick(Qt.Key_Escape)
            compare(closes.count, 1)
            compare(editor.savedId, "aurora-black")
        }

        function test_saveTransitionsAndConfirmation() {
            click("privacyPreset:aurora-blue")
            tryVerify(function() { return control("privacyEditorSave").enabled })
            click("privacyEditorSave")
            compare(saves.count, 1)
            var id = saves.signalArguments[0][0]
            compare(saves.signalArguments[0][1].id, "aurora-blue")
            compare(editor.saveState, Stream.PrivacyScreensaverEditor.Saving)
            compare(editor.savedId, "aurora-black")
            verify(!control("privacyEditorClose").enabled)
            verify(!control("privacyEditorImport").enabled)
            editor.requestSave()
            compare(saves.count, 1)
            verify(editor.completeSave(id, Stream.PrivacyScreensaverEditor.Failed, "保存失败"))
            compare(control("privacyEditorSave").text, "保存中…")
            tryCompare(control("privacyEditorSave"), "text", "重试")
            compare(editor.savedId, "aurora-black")
            compare(editor.draft.id, "aurora-blue")

            click("privacyEditorSave")
            var retryId = saves.signalArguments[1][0]
            verify(id !== retryId)
            verify(!editor.completeSave(id, Stream.PrivacyScreensaverEditor.Succeeded))
            verify(editor.completeSave(retryId, Stream.PrivacyScreensaverEditor.Unconfirmed))
            compare(control("privacyEditorSave").text, "保存并应用")
            verify(control("privacyEditorClose").enabled)
            verify(!control("privacyEditorSave").enabled)
            click("privacyPreset:aurora-paper")
            verify(editor.reconcileSaved(retryId, preset("aurora-blue")))
            compare(editor.savedId, "aurora-blue")
            compare(editor.draft.id, "aurora-paper")
            compare(control("privacyEditorSave").text, "保存并应用")
            verify(editor.dirty)
        }

        function test_onlyButtonShowsResult() {
            click("privacyPreset:aurora-blue")
            tryVerify(function() { return control("privacyEditorSave").enabled })
            click("privacyEditorSave")
            const id = saves.signalArguments[0][0]
            const message = "样式已保存，正在更新当前屏保。"
            verify(editor.completeSave(id, Stream.PrivacyScreensaverEditor.Succeeded, message))
            verify(!findChild(editor, "privacyEditorStatus"))
            tryCompare(control("privacyEditorSave"), "text", "已应用")
            tryCompare(control("privacyEditorSave"), "text", "保存并应用")
            compare(editor.savedId, "aurora-blue")
        }

        function test_importAndSaveFailuresExpire() {
            click("privacyPreset:aurora-blue")
            tryVerify(function() { return control("privacyEditorSave").enabled })
            click("privacyEditorImport")
            verify(editor.finishImport(imports.signalArguments[0][0], "无法读取这张图片。"))
            verify(!findChild(editor, "privacyEditorImportFeedback"))
            click("privacyEditorSave")
            verify(editor.finishDesktopSave(saves.signalArguments[0][0], false, saves.signalArguments[0][1]))
            tryCompare(control("privacyEditorSave"), "text", "重试")
            tryCompare(control("privacyEditorSave"), "text", "保存并应用")
            verify(control("privacyEditorSave").enabled)
        }

        function test_importSavedWithCanonicalId() {
            click("privacyEditorImport")
            var token = imports.signalArguments[0][0]
            var source = editor.presetUrl("aurora-blue")
            verify(editor.provideImport(token, custom("local-id", source)))
            tryVerify(function() { return control("privacyEditorSave").enabled })
            click("privacyEditorSave")
            compare(saves.signalArguments[0][1].id, "local-id")
            compare(saves.signalArguments[0][1].previewUrl, String(source))
            verify(editor.completeSave(saves.signalArguments[0][0], Stream.PrivacyScreensaverEditor.Succeeded, "",
                                       { kind: "custom", id: "host-id" }))
            compare(editor.savedId, "host-id")
            compare(editor.draft.id, "host-id")
            compare(editor.draft.previewUrl, String(source))
            compare(editor.draft.name, "本机图片.webp")
            verify(!editor.dirty)
        }

        function test_galleryAndRemove() {
            const items = ["a", "b", "c", "d", "e"].map(id => custom(id, editor.presetUrl("aurora-blue")))
            editor.library = items
            editor.selectStyle(items[4])
            const strip = control("privacyEditorStrip")
            tryVerify(function() { return strip.contentX > 0 })
            verify(control("privacyImage:e").selected)
            const remove = control("privacyRemove:e")
            verify(!remove.visible)
            click("privacyEditorManage")
            verify(remove.visible)
            compare(remove.y, -4)
            compare(remove.x + remove.width, control("privacyImage:e").width + 4)
            verify(Math.abs(remove.color.a - 0.85) < 0.005)
            waitForRendering(editor)
            const rendered = grabImage(editor)
            const point = remove.mapToItem(editor, 5, 10)
            const px = Math.round(point.x * rendered.width / editor.width)
            const py = Math.round(point.y * rendered.height / editor.height)
            verify(rendered.red(px, py) > rendered.green(px, py) + 100, "badge above thumbnail")
            mouseClick(remove, 18, 8)
            compare(removals.count, 1)
            compare(removals.signalArguments[0][0], "e")
            compare(editor.library.length, 5)
            compare(editor.draft.id, "e")
            editor.library = items.slice(0, 4)
            compare(editor.draft.id, "aurora-black")
            editor.library = []
            verify(!control("privacyEditorManage").visible)
            tryCompare(strip, "contentX", 0)
        }

        function test_cropAndDesktopSave() {
            const item = Object.assign(custom("wide", editor.presetUrl("aurora-paper")),
                                       {aspect: 32 / 9, scale: 1, x: 0, y: 0})
            editor.library = [item]
            editor.beginEdit("Windows", item, item)
            const preview = control("privacyEditorPreview")
            tryCompare(preview, "ready", true)
            verify(control("privacyEditorTools").visible)
            verify(!editor.dirty)
            mouseDrag(preview, 25, 25, 80, 30)
            verify(editor.draft.x > 0)
            compare(editor.draft.y, 0)
            verify(editor.dirty)
            compare(item.x, 0)
            compare(editor.library[0].x, 0)
            click("privacyEditorPlus")
            compare(editor.draft.scale, 1.1)
            click("privacyEditorMinus")
            compare(editor.draft.scale, 1)
            const slider = control("privacyEditorScale")
            mouseClick(slider, slider.width - 1, slider.height / 2)
            tryCompare(editor.draft, "scale", 3)
            editor.setCrop(4, 10, -10)
            compare(editor.draft.scale, 3)
            compare(editor.draft.x, 2.5)
            compare(editor.draft.y, -1)
            const picture = control("privacyEditorPicture")
            compare(picture.x, 0)
            compare(picture.y + picture.height, preview.height)
            editor.selectStyle(preset("aurora-black"))
            verify(!control("privacyEditorTools").visible)
            click("privacyImage:wide")
            compare(editor.draft.x, 2.5)
            click("privacyEditorCenter")
            verify(!editor.dirty)
            editor.setCrop(2, 0.25, -0.15)
            tryCompare(control("privacyEditorSave"), "enabled", true)
            click("privacyEditorSave")
            const args = saves.signalArguments[0]
            compare(args[1].aspect, item.aspect)
            compare(args[1].scale, 2)
            compare(args[1].x, 0.25)
            compare(args[1].y, -0.15)
            verify(editor.finishDesktopSave(args[0], true, args[1]))
            verify(!editor.dirty)
            compare(item.scale, 1)
        }

        function test_dropAndPickerAreIndependent() {
            const urls = ["file:///C:/pics/a.png", "file:///C:/pics/b.webp"]
            editor.acceptFiles(urls)
            compare(drops.count, 1)
            compare(drops.signalArguments[0][0], urls)
            compare(imports.count, 0)
            const portrait = Object.assign(custom("portrait", editor.presetUrl("aurora-paper")),
                                           {aspect: 0.5, scale: 1, x: 1, y: 0.35})
            editor.library = [portrait, custom("second", editor.presetUrl("aurora-blue"))]
            editor.selectStyle(portrait)
            compare(editor.draft.x, 0)
            compare(editor.draft.y, 0.35)
            waitForRendering(editor)
            click("privacyEditorImport")
            verify(editor.finishImport(imports.signalArguments[0][0], ""))
            compare(editor.draft.id, "portrait")
            editor.available = false
            editor.acceptFiles(urls)
            compare(drops.count, 1)
        }

        function test_narrowReveal() {
            editor.width = 386
            editor.height = 320
            waitForRendering(editor)
            control("privacyPreset:aurora-paper").forceActiveFocus(Qt.TabFocusReason)
            tryVerify(function() { return control("privacyEditorScroll").contentY > 0 })
        }

        function test_discardUnsubmittedAndIgnoreLateSave() {
            click("privacyPreset:aurora-gradient")
            tryVerify(function() { return control("privacyEditorSave").enabled })
            click("privacyEditorSave")
            var id = saves.signalArguments[0][0]
            editor.endEdit()
            editor.beginEdit("卧室主机", preset("aurora-paper"), preset("aurora-blue"))
            verify(!editor.completeSave(id, Stream.PrivacyScreensaverEditor.Succeeded))
            compare(editor.savedId, "aurora-paper")
            compare(editor.draft.id, "aurora-blue")
            compare(editor.deviceName, "卧室主机")
        }

        function test_disabledAndRevealedFooterOnNarrow() {
            editor.width = 386
            editor.height = 320
            editor.available = false
            editor.disabledReason = "被控端暂不支持自定义屏保。"
            verify(!findChild(editor, "privacyEditorStatus"))
            verify(!control("privacyPreset:aurora-gradient").enabled)
            verify(!control("privacyEditorImport").enabled)
            verify(!control("privacyEditorSave").enabled)
            var scroller = control("privacyEditorScroll")
            var previewSection = control("privacyEditorPreviewSection")
            var picker = control("privacyEditorPicker")
            var footer = control("privacyEditorFooter")
            verify(picker.y >= previewSection.y + previewSection.height)
            verify(scroller.contentHeight > scroller.height)
            verify(footer.mapToItem(editor, 0, footer.height).y <= editor.height)
            var footerY = footer.mapToItem(editor, 0, 0).y
            scroller.contentY = scroller.contentHeight - scroller.height
            compare(footer.mapToItem(editor, 0, 0).y, footerY)
        }
    }
}
