// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import "../common" as Aurora

FocusScope {
    id: editor

    enum SaveState { Idle, Saving, Succeeded, Failed, Unconfirmed }

    // The caller owns placement, capability, dialogs, and device acknowledgements.
    property bool available: true
    property string disabledReason
    property string importHint
    property bool reduceMotion: false

    readonly property string deviceName: session.deviceName
    readonly property string savedId: session.saved ? session.saved.id : ""
    readonly property var draft: session.draft
    readonly property int saveState: session.saveState
    readonly property bool dirty: !!draft && !sameStyle(draft, session.saved)
    property var library: []
    readonly property bool custom: !!draft && draft.kind === "custom"
    readonly property bool narrow: width < 550
    readonly property int inset: narrow ? 14 : 20
    readonly property bool editingAllowed: session.active && available && saveState !== PrivacyScreensaverEditor.Saving
    readonly property bool canSave: editingAllowed && dirty && session.importRequest === 0
        && saveState !== PrivacyScreensaverEditor.Unconfirmed
        && preview.ready

    readonly property var presets: [
        { id: "aurora-gradient", name: qsTr("极光蓝 · A") },
        { id: "aurora-black", name: qsTr("纯黑 · A") },
        { id: "aurora-gradient-icon", name: qsTr("极光蓝 · B") },
        { id: "aurora-black-icon", name: qsTr("纯黑 · B") },
        { id: "aurora-gradient-caps", name: qsTr("极光蓝 · C") },
        { id: "aurora-black-caps", name: qsTr("纯黑 · C") },
        { id: "aurora-paper", name: qsTr("极光浅灰") },
        { id: "aurora-blue", name: qsTr("蓝屏蓝") }
    ]

    signal filesDropped(var urls)
    signal removeImageRequested(string id)
    signal importRequested(int requestId)
    signal saveRequested(int requestId, var style)
    signal closeRequested()

    implicitWidth: 778
    implicitHeight: Math.min(630, Math.ceil(sections.implicitHeight) + 142)

    QtObject {
        id: session
        property bool active: false
        property string deviceName
        property var saved: null
        property var draft: null
        property bool managing: false
        property var libraryIds: []
        property var crops: new Map()
        property string buttonResult
        property int serial: 0
        property int importRequest: 0
        property var candidate: null
        property bool detectAspect
        property int saveRequest: 0
        property var submitted: null
        property int saveState: PrivacyScreensaverEditor.Idle
    }

    function presetUrl(id) {
        return Aurora.AuroraTheme.desktopAsset("Wallpapers/" + id + ".webp")
    }

    function localPreviewUrl(value) {
        const source = value ? String(value) : ""
        if (source.startsWith("data:image/png;base64,") && source.length <= 12 * 1024 * 1024)
            return source
        if (/^qrc:\/[^/]/i.test(source))
            return source
        return /^file:\/\/\/[^/]/i.test(source) && !/%2f|%5c|\\/i.test(source) ? source : ""
    }

    function normalizeStyle(style) {
        if (!style || typeof style.id !== "string" || style.id.length === 0)
            return null
        if (style.kind === "preset") {
            for (let i = 0; i < presets.length; ++i) {
                const preset = presets[i]
                if (preset.id === style.id)
                    return { id: preset.id, kind: "preset", name: preset.name, previewUrl: String(presetUrl(preset.id)) }
            }
            return null
        }
        if (style.kind !== "custom")
            return null
        const aspect = isFinite(style.aspect) && style.aspect > 0 ? Number(style.aspect) : 16 / 9
        const scale = Math.max(1, Math.min(3, Number(style.scale) || 1))
        const limit = extent(aspect, scale)
        return { id: style.id, kind: style.kind, previewUrl: localPreviewUrl(style.previewUrl),
            name: style.name || qsTr("自定义图片"), aspect: aspect, scale: scale,
            x: clampOffset(style.x, limit.x), y: clampOffset(style.y, limit.y) }
    }

    function sameStyle(a, b) {
        return !!a && !!b && a.id === b.id && a.kind === b.kind && a.aspect === b.aspect
            && a.scale === b.scale && a.x === b.x && a.y === b.y
    }

    function beginEdit(name, savedStyle, initialDraft) {
        endEdit()
        session.deviceName = name
        session.saved = normalizeStyle(savedStyle) || normalizeStyle({kind: "preset", id: presets[0].id})
        session.draft = normalizeStyle(initialDraft) || session.saved
        session.active = true
        if (custom)
            session.crops.set(draft.id, draft)
        Qt.callLater(revealSelection)
    }

    function endEdit() {
        session.active = false
        session.deviceName = ""
        session.saved = null
        session.draft = null
        clearFeedback()
        session.managing = false
        session.crops.clear()
        strip.contentX = 0
        session.importRequest = 0
        session.candidate = null
        session.saveRequest = 0
        session.submitted = null
        session.saveState = PrivacyScreensaverEditor.Idle
        body.contentY = 0
    }

    function focusEditor() {
        closeButton.forceActiveFocus(Qt.TabFocusReason)
    }

    function selectStyle(style) {
        const selected = normalizeStyle(style)
        if (!editingAllowed || !selected)
            return
        session.importRequest = 0
        session.candidate = null
        session.managing = false
        clearFeedback()
        session.draft = selected
        if (custom) {
            session.crops.set(selected.id, selected)
            Qt.callLater(revealSelection)
        }
        if (saveState !== PrivacyScreensaverEditor.Unconfirmed)
            session.saveState = PrivacyScreensaverEditor.Idle
    }

    function requestImport() {
        if (!editingAllowed || session.importRequest)
            return
        session.importRequest = ++session.serial
        importRequested(session.importRequest)
    }

    function provideImport(requestId, style) {
        if (!editingAllowed || !requestId || requestId !== session.importRequest || session.candidate)
            return false
        const candidate = normalizeStyle(style)
        if (!candidate || candidate.kind !== "custom" || !candidate.previewUrl)
            return finishImport(requestId, qsTr("无法预览这张图片，请重新选择。"))
        session.detectAspect = !(style.aspect > 0)
        session.candidate = candidate
        Qt.callLater(checkImport)
        return true
    }

    // An empty message means the platform picker was canceled.
    function finishImport(requestId, message) {
        if (!requestId || requestId !== session.importRequest)
            return false
        session.importRequest = 0
        session.candidate = null
        return true
    }

    function checkImport() {
        const candidate = session.candidate
        if (!candidate || !editingAllowed || String(importProbe.source) !== candidate.previewUrl)
            return
        if (importProbe.status === Image.Ready) {
            if (session.detectAspect)
                candidate.aspect = importProbe.implicitWidth / importProbe.implicitHeight
            selectStyle(candidate)
        } else if (importProbe.status === Image.Error)
            finishImport(session.importRequest, qsTr("无法预览这张图片，请重新选择。"))
    }

    function requestSave() {
        if (!canSave)
            return
        clearFeedback()
        savingDelay.start()
        session.submitted = normalizeStyle(draft)
        session.saveRequest = ++session.serial
        session.saveState = PrivacyScreensaverEditor.Saving
        saveRequested(session.saveRequest, normalizeStyle(session.submitted))
    }

    function finishDesktopSave(requestId, success, submittedStyle) {
        return completeSave(requestId, success ? PrivacyScreensaverEditor.Succeeded : PrivacyScreensaverEditor.Failed,
                            "", submittedStyle)
    }

    function completeSave(requestId, outcome, message, confirmedStyle) {
        if (!requestId || requestId !== session.saveRequest)
            return false
        if (outcome === PrivacyScreensaverEditor.Unconfirmed) {
            session.saveState = outcome
            clearFeedback()
            return true
        }
        if (outcome === PrivacyScreensaverEditor.Succeeded) {
            const confirmed = confirmedStyle
                ? normalizeStyle(Object.assign({}, session.submitted, confirmedStyle)) : session.submitted
            if (!confirmed)
                return false
            if (confirmed.kind === "custom" && session.submitted.kind === "custom" && !confirmed.previewUrl) {
                confirmed.previewUrl = session.submitted.previewUrl
                if (confirmedStyle && !confirmedStyle.name)
                    confirmed.name = session.submitted.name
            }
            session.saved = confirmed
            if (sameStyle(draft, session.submitted))
                session.draft = confirmed
            if (confirmed.kind === "custom" && sameStyle(draft, confirmed))
                session.crops.set(confirmed.id, confirmed)
        } else if (outcome !== PrivacyScreensaverEditor.Failed) {
            return false
        }
        if (sameStyle(draft, session.submitted) || (outcome === PrivacyScreensaverEditor.Succeeded && !dirty)) {
            session.buttonResult = outcome === PrivacyScreensaverEditor.Succeeded ? qsTr("已应用") : qsTr("重试")
            if (!savingDelay.running)
                feedback.restart()
        }
        session.saveState = outcome
        session.saveRequest = 0
        session.submitted = null
        return true
    }

    // Reconcile a lost acknowledgement with a fresh read from this device.
    function reconcileSaved(requestId, style) {
        const confirmed = normalizeStyle(style)
        if (!requestId || requestId !== session.saveRequest || !confirmed
            || saveState !== PrivacyScreensaverEditor.Unconfirmed)
            return false
        if (sameStyle(confirmed, session.submitted))
            return completeSave(requestId, PrivacyScreensaverEditor.Succeeded, "", confirmed)
        session.saved = confirmed
        return completeSave(requestId, PrivacyScreensaverEditor.Failed,
                            qsTr("已核对设备上的样式，可重新保存当前草稿。"))
    }

    function extent(aspect, zoom) {
        return { x: (Math.max(1, aspect * 9 / 16) * zoom - 1) / 2,
                 y: (Math.max(1, 16 / 9 / aspect) * zoom - 1) / 2 }
    }

    function clampOffset(value, limit) {
        return Math.max(-limit, Math.min(limit, Number(value) || 0))
    }

    function setCrop(scale, x, y) {
        if (!editingAllowed || !custom)
            return
        const next = normalizeStyle(Object.assign({}, draft, {scale: scale, x: x, y: y}))
        if (sameStyle(next, draft))
            return
        clearFeedback()
        session.draft = next
        session.crops.set(next.id, next)
    }

    function zoom(percent) {
        if (!custom)
            return
        const scale = Math.max(100, Math.min(300, Math.round(percent))) / 100
        const before = extent(draft.aspect, draft.scale)
        const after = extent(draft.aspect, scale)
        // Preserve the relative position within the available travel on each axis.
        setCrop(scale, before.x ? draft.x * after.x / before.x : 0,
                before.y ? draft.y * after.y / before.y : 0)
    }

    function reveal(item) {
        const top = item.mapToItem(body.contentItem, 0, 0).y
        body.contentY = Math.max(0, Math.min(top, Math.max(body.contentY, top + item.height - body.height)))
    }

    function revealSelection() {
        if (!custom)
            return
        row.forceLayout()
        for (let i = 0; i < tiles.count; ++i) {
            const tile = tiles.itemAt(i)
            if (tile && tile.selected) {
                strip.contentX = Math.max(0, Math.min(tile.x, Math.max(strip.contentX,
                    tile.x + tile.width + 4 - strip.width)))
                return
            }
        }
    }

    onLibraryChanged: {
        if (!library.length)
            session.managing = false
        // Only fall back when a previously listed image actually disappears.
        const ids = Array.from(library, item => item.id)
        for (const id of session.libraryIds) {
            if (ids.indexOf(id) >= 0)
                continue
            session.crops.delete(id)
            if (custom && draft.id === id && editingAllowed) {
                const saved = session.saved
                session.draft = saved.kind === "preset" || ids.indexOf(saved.id) >= 0
                    ? saved : normalizeStyle({kind: "preset", id: presets[0].id})
                clearFeedback()
            }
        }
        session.libraryIds = ids
        Qt.callLater(revealSelection)
    }

    function clearFeedback() {
        savingDelay.stop()
        feedback.stop()
        session.buttonResult = ""
    }

    Timer {
        id: savingDelay
        interval: 500
        onTriggered: if (session.buttonResult) feedback.restart()
    }

    Timer {
        id: feedback
        interval: 1500
        onTriggered: session.buttonResult = ""
    }

    Keys.onEscapePressed: function(event) {
        event.accepted = true
        if (saveState !== PrivacyScreensaverEditor.Saving)
            closeRequested()
    }

    function acceptFiles(urls) {
        if (editingAllowed && !session.importRequest && urls && urls.length)
            filesDropped(Array.from(urls))
    }

    DropArea {
        id: dropArea
        anchors.fill: parent
        z: 1
        enabled: editor.editingAllowed && !session.importRequest
        onEntered: function(drag) { drag.accepted = drag.hasUrls }
        onDropped: function(drop) {
            if (drop.hasUrls) {
                editor.acceptFiles(drop.urls)
                drop.acceptProposedAction()
            }
        }
    }

    onEditingAllowedChanged: {
        if (editingAllowed)
            checkImport()
        else if (!available && session.importRequest)
            finishImport(session.importRequest, "")
    }

    Image {
        id: importProbe
        visible: false
        asynchronous: true
        cache: false
        sourceSize.width: 1024
        sourceSize.height: 1024
        source: session.candidate ? session.candidate.previewUrl : ""
        onStatusChanged: Qt.callLater(editor.checkImport)
    }

    Rectangle {
        anchors.fill: parent
        color: Aurora.AuroraTheme.surface
        radius: 13
        border.color: Aurora.AuroraTheme.panelLine
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 1
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: editor.inset
            Layout.rightMargin: editor.inset
            Layout.topMargin: 17
            Layout.bottomMargin: 12
            spacing: 12

            StreamText {
                objectName: "privacyEditorTitle"
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
                text: qsTr("设置隐私屏保")
                font.pixelSize: 21
                font.weight: Aurora.AuroraTheme.headingWeight
                Accessible.role: Accessible.Heading
            }

            Aurora.AuroraButton {
                id: closeButton
                objectName: "privacyEditorClose"
                Layout.alignment: Qt.AlignVCenter
                implicitWidth: 30
                implicitHeight: 30
                text: qsTr("关闭")
                display: AbstractButton.IconOnly
                icon.source: Aurora.AuroraTheme.icon("x")
                enabled: session.active && editor.saveState !== PrivacyScreensaverEditor.Saving
                onClicked: editor.closeRequested()
            }
        }

        Flickable {
            id: body
            objectName: "privacyEditorScroll"
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: width
            contentHeight: sections.implicitHeight + 22
            flickableDirection: Flickable.VerticalFlick
            boundsBehavior: Flickable.StopAtBounds
            clip: true
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            Grid {
                id: sections
                x: editor.inset
                y: 4
                width: Math.max(0, body.width - 2 * editor.inset)
                columns: editor.narrow ? 1 : 2
                spacing: editor.narrow ? 13 : 22

                Item {
                    id: previewSection
                    objectName: "privacyEditorPreviewSection"
                    width: editor.narrow ? sections.width : Math.floor((sections.width - sections.spacing) * 1.54 / 2.54)
                    height: Math.max(editor.narrow ? 0 : picker.height,
                                     preview.y + preview.height + (tools.visible ? 36 : 0) + 8 + gallery.height)

                    StreamText {
                        objectName: "privacyEditorPreviewHeading"
                        width: parent.width
                        height: 22
                        text: qsTr("本地预览")
                        font.pixelSize: 14
                        font.weight: Aurora.AuroraTheme.headingWeight
                        Accessible.role: Accessible.Heading
                    }

                    Rectangle {
                        id: preview
                        objectName: "privacyEditorPreview"
                        y: 30
                        width: parent.width
                        height: width * 9 / 16
                        radius: 11
                        clip: true
                        color: Aurora.AuroraTheme.subtleSurface
                        readonly property bool ready: picture.status === Image.Ready
                        readonly property var travel: editor.custom
                            ? editor.extent(editor.draft.aspect, editor.draft.scale) : ({x: 0, y: 0})

                        Image {
                            id: picture
                            objectName: "privacyEditorPicture"
                            asynchronous: true
                            source: editor.draft ? editor.draft.previewUrl : ""
                            sourceSize.width: 2048
                            sourceSize.height: 2048
                            width: preview.width * (1 + 2 * preview.travel.x)
                            height: preview.height * (1 + 2 * preview.travel.y)
                            x: editor.custom ? preview.width * (editor.draft.x - preview.travel.x) : 0
                            y: editor.custom ? preview.height * (editor.draft.y - preview.travel.y) : 0
                            fillMode: editor.custom ? Image.Stretch : Image.PreserveAspectCrop
                            Accessible.ignored: true
                        }

                        // Round the clipped viewport also on the software backend.
                        Canvas {
                            anchors.fill: parent
                            onWidthChanged: requestPaint()
                            onHeightChanged: requestPaint()
                            onPaint: {
                                const ctx = getContext("2d")
                                ctx.globalCompositeOperation = "source-over"
                                ctx.fillStyle = Aurora.AuroraTheme.surface
                                ctx.fillRect(0, 0, width, height)
                                ctx.globalCompositeOperation = "destination-out"
                                ctx.beginPath()
                                ctx.roundedRect(0, 0, width, height, preview.radius, preview.radius)
                                ctx.fill()
                            }
                        }

                        Rectangle {
                            anchors.fill: parent
                            radius: preview.radius
                            color: Aurora.AuroraTheme.clear
                            border.color: Aurora.AuroraTheme.privacyFrame
                        }

                        MouseArea {
                            anchors.fill: parent
                            enabled: editor.custom && editor.editingAllowed && preview.ready
                            preventStealing: true
                            cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                            property point origin
                            property var start
                            onPressed: function(mouse) {
                                origin = Qt.point(mouse.x, mouse.y)
                                start = editor.draft
                            }
                            onPositionChanged: function(mouse) {
                                if (pressed && start && editor.custom && start.id === editor.draft.id)
                                    editor.setCrop(start.scale, start.x + (mouse.x - origin.x) / width,
                                                   start.y + (mouse.y - origin.y) / height)
                            }
                        }
                    }

                    RowLayout {
                        id: tools
                        objectName: "privacyEditorTools"
                        visible: editor.custom
                        enabled: editor.editingAllowed
                        y: preview.y + preview.height + 8
                        width: parent.width
                        height: 28
                        spacing: 9
                        readonly property int percent: editor.custom ? Math.round(editor.draft.scale * 100) : 100

                        Aurora.AuroraButton {
                            objectName: "privacyEditorMinus"
                            implicitWidth: 26
                            implicitHeight: 26
                            quiet: true
                            text: qsTr("缩小")
                            display: AbstractButton.IconOnly
                            contentItem: Item {
                                Rectangle {
                                    anchors.centerIn: parent
                                    width: 10
                                    height: 1.5
                                    radius: 1
                                    color: Aurora.AuroraTheme.muted
                                }
                            }
                            onClicked: editor.zoom(tools.percent - 10)
                        }
                        StreamSlider {
                            objectName: "privacyEditorScale"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 24
                            Accessible.name: qsTr("缩放")
                            from: 100
                            to: 300
                            stepSize: 1
                            value: tools.percent
                            onMoved: editor.zoom(value)
                            onActiveFocusChanged: if (activeFocus) editor.reveal(tools)
                        }
                        Aurora.AuroraButton {
                            objectName: "privacyEditorPlus"
                            implicitWidth: 26
                            implicitHeight: 26
                            quiet: true
                            text: qsTr("放大")
                            display: AbstractButton.IconOnly
                            icon.source: Qt.resolvedUrl("icons/plus.svg")
                            onClicked: editor.zoom(tools.percent + 10)
                        }
                        StreamText {
                            Layout.minimumWidth: 42
                            horizontalAlignment: Text.AlignRight
                            text: tools.percent + "%"
                            font.pixelSize: 12
                            color: Aurora.AuroraTheme.muted
                        }
                        Aurora.AuroraButton {
                            objectName: "privacyEditorCenter"
                            implicitWidth: 26
                            implicitHeight: 26
                            quiet: true
                            text: qsTr("还原取景")
                            display: AbstractButton.IconOnly
                            icon.source: Aurora.AuroraTheme.icon("rotate-ccw")
                            onClicked: editor.setCrop(1, 0, 0)
                        }
                    }

                    Item {
                        id: gallery
                        anchors.bottom: parent.bottom
                        width: parent.width
                        height: strip.height + 28
                        StreamText {
                            height: 28
                            text: qsTr("我的图片")
                            font.pixelSize: 14
                            font.weight: Aurora.AuroraTheme.headingWeight
                            Accessible.role: Accessible.Heading
                        }
                        Aurora.AuroraButton {
                            objectName: "privacyEditorManage"
                            anchors.right: parent.right
                            visible: editor.library.length > 0
                            enabled: editor.editingAllowed
                            implicitHeight: 28
                            font.pixelSize: 12
                            foreground: Aurora.AuroraTheme.statusBlue
                            text: session.managing ? qsTr("完成") : qsTr("管理")
                            onClicked: session.managing = !session.managing
                            onActiveFocusChanged: if (activeFocus) editor.reveal(gallery)
                        }

                        Flickable {
                            id: strip
                            objectName: "privacyEditorStrip"
                            readonly property bool empty: editor.library.length === 0
                            readonly property real tileWidth: empty ? gallery.width : (gallery.width - 24) / 4
                            readonly property real tileHeight: empty ? 100 : tileWidth * 10 / 16
                            y: 28
                            width: gallery.width + 6
                            height: tileHeight + 6 + (editor.library.length > 3 ? 10 : 0)
                            contentWidth: row.width + 6
                            onContentWidthChanged: {
                                contentX = Math.min(contentX, Math.max(0, contentWidth - width))
                                Qt.callLater(editor.revealSelection)
                            }
                            contentHeight: height
                            clip: true
                            boundsBehavior: Flickable.StopAtBounds
                            flickableDirection: Flickable.HorizontalFlick
                            ScrollBar.horizontal: ScrollBar { policy: ScrollBar.AsNeeded }

                            Row {
                                id: row
                                y: 6
                                spacing: 8
                                Aurora.AuroraButton {
                                    id: add
                                    objectName: "privacyEditorImport"
                                    width: strip.tileWidth
                                    height: strip.tileHeight
                                    enabled: editor.editingAllowed && !session.importRequest
                                    text: qsTr("导入图片")
                                    padding: 0
                                    onClicked: editor.requestImport()
                                    onActiveFocusChanged: if (activeFocus) {
                                        strip.contentX = 0
                                        editor.reveal(gallery)
                                    }
                                    background: Rectangle {
                                        readonly property bool active: add.hovered || add.visualFocus || dropArea.containsDrag
                                        radius: 8
                                        color: active ? Aurora.AuroraTheme.wallpaperSelection : Aurora.AuroraTheme.subtleSurface
                                        Canvas {
                                            anchors.fill: parent
                                            readonly property color line: parent.active ? Aurora.AuroraTheme.blue : Aurora.AuroraTheme.frameLine
                                            onLineChanged: requestPaint()
                                            onWidthChanged: requestPaint()
                                            onHeightChanged: requestPaint()
                                            onPaint: {
                                                const ctx = getContext("2d")
                                                ctx.clearRect(0, 0, width, height)
                                                ctx.strokeStyle = line
                                                ctx.setLineDash([4, 3])
                                                ctx.beginPath()
                                                ctx.roundedRect(0.5, 0.5, width - 1, height - 1, 8, 8)
                                                ctx.stroke()
                                            }
                                        }
                                    }
                                    contentItem: Item {
                                        Row {
                                            anchors.centerIn: parent
                                            spacing: 6
                                            Aurora.AuroraGlyph {
                                                width: 21
                                                height: 21
                                                icon.source: Qt.resolvedUrl("icons/plus.svg")
                                                icon.color: Aurora.AuroraTheme.blue
                                            }
                                            StreamText {
                                                visible: strip.empty
                                                height: 21
                                                text: add.text
                                                font.pixelSize: 14
                                                color: Aurora.AuroraTheme.blue
                                            }
                                            StreamText {
                                                visible: strip.empty
                                                height: 21
                                                text: qsTr("或拖放到这里")
                                                font.pixelSize: 14
                                                color: Aurora.AuroraTheme.muted
                                            }
                                        }
                                    }
                                }

                                Repeater {
                                    id: tiles
                                    model: editor.library
                                    Aurora.AuroraButton {
                                        id: tile
                                        required property var modelData
                                        objectName: "privacyImage:" + modelData.id
                                        width: strip.tileWidth
                                        height: strip.tileHeight
                                        enabled: editor.editingAllowed
                                        selected: editor.custom && editor.draft.id === modelData.id
                                        text: session.managing ? qsTr("移除 %1").arg(modelData.name) : modelData.name
                                        Accessible.checkable: !session.managing
                                        Accessible.checked: selected
                                        padding: 0
                                        onClicked: {
                                            if (session.managing)
                                                editor.removeImageRequested(modelData.id)
                                            else
                                                editor.selectStyle(session.crops.get(modelData.id) || modelData)
                                        }
                                        onActiveFocusChanged: if (activeFocus) {
                                            editor.reveal(gallery)
                                            strip.contentX = Math.max(0, Math.min(x, Math.max(strip.contentX,
                                                x + width + 4 - strip.width)))
                                        }
                                        background: Rectangle {
                                            color: Aurora.AuroraTheme.surface
                                            radius: 8
                                            border.width: tile.selected || tile.visualFocus ? 2 : 0
                                            border.color: Aurora.AuroraTheme.blue
                                        }
                                        contentItem: Item {
                                            PrivacyWallpaperFrame {
                                                anchors.fill: parent
                                                anchors.margins: tile.selected || tile.visualFocus ? 4 : 0
                                                radius: tile.selected ? 5 : 8
                                                source: editor.localPreviewUrl(tile.modelData.previewUrl)
                                                decodeWidth: 256
                                            }
                                        }
                                        Rectangle {
                                            objectName: "privacyRemove:" + tile.modelData.id
                                            z: 2
                                            visible: session.managing
                                            x: tile.width - 16
                                            y: -4
                                            width: 20
                                            height: 20
                                            radius: 10
                                            color: Aurora.AuroraTheme.privacyRemove
                                            Aurora.AuroraGlyph {
                                                anchors.centerIn: parent
                                                width: 16
                                                height: 16
                                                icon.source: Aurora.AuroraTheme.icon("x")
                                                icon.color: Aurora.AuroraTheme.onAccent
                                            }
                                            MouseArea {
                                                anchors.fill: parent
                                                onClicked: editor.removeImageRequested(tile.modelData.id)
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                Column {
                    id: picker
                    objectName: "privacyEditorPicker"
                    width: editor.narrow ? sections.width
                        : Math.max(0, sections.width - sections.spacing - previewSection.width)
                    spacing: 8

                    StreamText {
                        width: parent.width
                        height: 22
                        text: qsTr("预设样式")
                        font.pixelSize: 14
                        font.weight: Aurora.AuroraTheme.headingWeight
                        Accessible.role: Accessible.Heading
                    }

                    Grid {
                        id: cards
                        width: parent.width
                        columns: 2
                        spacing: 6

                        Repeater {
                            model: editor.presets

                            Aurora.AuroraButton {
                                id: card
                                required property var modelData
                                objectName: "privacyPreset:" + modelData.id
                                width: Math.floor((cards.width - cards.spacing) / 2)
                                height: thumbnail.height + 25
                                text: modelData.name
                                selected: !!editor.draft && editor.draft.kind === "preset" && editor.draft.id === modelData.id
                                enabled: editor.editingAllowed
                                Accessible.checkable: true
                                Accessible.checked: selected

                                onClicked: editor.selectStyle({ id: modelData.id, kind: "preset" })
                                onActiveFocusChanged: if (activeFocus) editor.reveal(card)

                                background: Rectangle {
                                    radius: 8
                                    color: card.selected ? Aurora.AuroraTheme.wallpaperSelection
                                        : card.enabled && card.hovered ? Aurora.AuroraTheme.hover : Aurora.AuroraTheme.subtleSurface
                                    border.width: card.visualFocus ? 2 : card.selected ? 1 : 0
                                    border.color: Aurora.AuroraTheme.blue
                                }

                                contentItem: Item {
                                    PrivacyWallpaperFrame {
                                        id: thumbnail
                                        objectName: "privacyThumbnail:" + card.modelData.id
                                        x: 4
                                        y: 4
                                        width: Math.max(0, parent.width - 8)
                                        height: width * 9 / 16
                                        radius: 5
                                        backdrop: card.background.color
                                        source: editor.presetUrl(card.modelData.id)
                                        decodeWidth: 256
                                    }

                                    StreamText {
                                        x: 6
                                        y: thumbnail.y + thumbnail.height + 3
                                        width: Math.max(0, parent.width - 12)
                                        text: card.text
                                        font.pixelSize: 11
                                        color: card.selected ? Aurora.AuroraTheme.privacySelectedText : Aurora.AuroraTheme.ink
                                        elide: Text.ElideRight
                                        Accessible.ignored: true
                                    }
                                }
                            }
                        }
                    }

                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 1
            color: Aurora.AuroraTheme.divider
        }

        RowLayout {
            objectName: "privacyEditorFooter"
            Layout.fillWidth: true
            Layout.leftMargin: editor.inset
            Layout.rightMargin: editor.inset
            Layout.topMargin: 11
            Layout.bottomMargin: 13
            spacing: 8

            Item { Layout.fillWidth: true }

            Aurora.AuroraButton {
                id: saveButton
                objectName: "privacyEditorSave"
                primary: true
                enabled: editor.canSave
                opacity: enabled || editor.saveState === PrivacyScreensaverEditor.Saving ? 1 : Aurora.AuroraTheme.disabledControlOpacity
                implicitWidth: 92
                text: savingDelay.running || editor.saveState === PrivacyScreensaverEditor.Saving
                    ? qsTr("保存中…") : session.buttonResult || qsTr("保存并应用")
                onClicked: editor.requestSave()
            }
        }
    }
}
