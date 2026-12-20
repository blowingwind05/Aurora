// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Window 2.15
import "../common" as Aurora

Item {
    id: overlays
    property var owner
    property var session
    property var panel
    readonly property Item panelContent: panelWindow.contentItem
    readonly property Item toolbarContent: toolbarWindow.contentItem
    readonly property Item floatingButton: floating
    readonly property bool edgeHovered: edge.hovered
    readonly property bool windowUsable: !!owner && owner.visible && owner.visibility !== Window.Minimized
    readonly property bool foreground: windowUsable && (owner.active || panelWindow.active || floatingWindow.active || toolbarWindow.active)
        && Qt.application.state === Qt.ApplicationActive
    readonly property int floatingInset: 12
    readonly property int floatingSize: 42
    property point draggedPosition: Qt.point(-1, floatingInset)
    property string dockSide: ""
    property string snapSide: ""
    property real snapProgress: 0
    readonly property bool stowed: dockSide !== "" && !pointer.containsMouse && !floating.visualFocus
        && !session.floatingPanel && !pointer.dragging
    readonly property int freeX: clampPosition(draggedPosition.x < 0 ? session.width : draggedPosition.x, session.width)
    readonly property int freeY: clampPosition(draggedPosition.y, session.height)
    // Panel anchors always use the expanded footprint, including while the handle changes size.
    readonly property int floatingX: freeX + snapProgress * ((snapSide === "left" ? 0
        : snapSide === "right" ? session.width - floatingSize : freeX) - freeX)
    readonly property int floatingY: freeY + snapProgress * ((snapSide === "bottom"
        ? session.height - floatingSize : freeY) - freeY)

    function cancelSnap() {
        snapDelayTimer.stop()
        initialSnapTimer.stop()
        if (snapAnimation.running) {
            const currentX = floatingX
            const currentY = floatingY
            snapAnimation.stop()
            dockSide = ""
            snapSide = ""
            snapProgress = 0
            draggedPosition = Qt.point(clampPosition(currentX, session.width), clampPosition(currentY, session.height))
        }
    }

    function scheduleInitialSnap() {
        if (session && session.fullScreen && session.connected && session.fullScreenFloatingBall
                && dockSide === "" && !snapAnimation.running && !session.panelOpen && !pointer.pressed)
            initialSnapTimer.restart()
        else
            initialSnapTimer.stop()
    }

    function snapToEdge() {
        if (!session.fullScreen || !session.fullScreenFloatingBall || session.panelOpen || pointer.pressed) return
        const right = session.width - floatingSize - freeX
        const bottom = session.height - floatingSize - freeY
        snapSide = freeX <= right && freeX <= bottom ? "left" : right <= bottom ? "right" : "bottom"
        snapAnimation.restart()
    }

    Timer {
        id: snapDelayTimer
        interval: 500
        onTriggered: overlays.snapToEdge()
    }
    Timer {
        id: initialSnapTimer
        interval: 2200
        onTriggered: overlays.snapToEdge()
    }
    NumberAnimation {
        id: snapAnimation
        target: overlays
        property: "snapProgress"
        from: 0
        to: 1
        duration: overlays.session.reduceMotion ? 0 : 180
        easing.type: Easing.OutCubic
        onFinished: overlays.dockSide = overlays.snapSide
    }

    function revealTopBarFromShortcut() {
        toolbarWindow.requestActivate()
    }

    Component.onCompleted: scheduleInitialSnap()

    Connections {
        target: overlays.session
        function onPanelOpenChanged() {
            if (overlays.session.panelOpen) overlays.cancelSnap()
            else overlays.scheduleInitialSnap()
        }
        function onFullScreenChanged() {
            overlays.cancelSnap()
            if (overlays.session.fullScreen) overlays.scheduleInitialSnap()
        }
        function onFullScreenFloatingBallChanged() {
            overlays.cancelSnap()
            if (overlays.session.fullScreenFloatingBall) overlays.scheduleInitialSnap()
        }
        function onConnectedChanged() {
            overlays.cancelSnap()
            if (overlays.session.connected) overlays.scheduleInitialSnap()
        }
    }

    function clampPosition(position, extent) {
        return Math.max(floatingInset, Math.min(position, extent - floatingSize - floatingInset))
    }

    onWindowUsableChanged: if (!windowUsable && session) session.closePanel(false)
    onForegroundChanged: if (!foreground) Qt.callLater(closeBackgroundPanel)

    function closeBackgroundPanel() {
        if (!foreground && !panelWindow.active && session)
            session.closePanel(false)
    }

    Connections {
        target: overlays.owner
        function onXChanged() { overlays.session.closePanel(false) }
        function onYChanged() { overlays.session.closePanel(false) }
        function onWidthChanged() { overlays.session.closePanel(false) }
        function onHeightChanged() { overlays.session.closePanel(false) }
    }

    Window {
        id: toolbarWindow
        objectName: "streamToolbarOverlay"
        transientParent: overlays.owner
        flags: Qt.Tool | Qt.FramelessWindowHint | Qt.NoDropShadowWindowHint
            | (overlays.session.keyboardReveal ? 0 : Qt.WindowDoesNotAcceptFocus)
        color: Aurora.AuroraTheme.clear
        x: overlays.owner ? overlays.owner.x : 0
        y: overlays.owner ? overlays.owner.y : 0
        width: overlays.session.width
        height: overlays.session.controlsVisible ? overlays.session.barHeight : 2
        visible: overlays.windowUsable && (overlays.foreground || overlays.session.keyboardReveal) && overlays.session.fullScreen
            && (overlays.session.fullScreenTopBarReveal || overlays.session.controlsVisible)
        HoverHandler {
            id: edge
            onHoveredChanged: if (!hovered && overlays.session.keyboardReveal)
                overlays.session.dismissKeyboardReveal()
        }
        Shortcut {
            sequence: "Esc"
            enabled: overlays.session.keyboardReveal && !overlays.session.panelOpen
            onActivated: overlays.session.dismissKeyboardReveal()
        }
        onActiveChanged: if (!active && visible && overlays.session.keyboardReveal)
            Qt.callLater(function() {
                if (!toolbarWindow.active && !overlays.session.panelOpen)
                    overlays.session.dismissKeyboardReveal()
            })
    }

    Window {
        id: floatingWindow
        objectName: "streamFloatingOverlay"
        transientParent: overlays.owner
        flags: Qt.Tool | Qt.FramelessWindowHint | Qt.NoDropShadowWindowHint
        color: Aurora.AuroraTheme.clear
        x: overlays.owner ? overlays.owner.x + (overlays.dockSide === "right" ? overlays.session.width - width : overlays.floatingX) : 0
        y: overlays.owner ? overlays.owner.y + (overlays.dockSide === "bottom" ? overlays.session.height - height : overlays.floatingY) : 0
        width: overlays.stowed && overlays.dockSide !== "bottom" ? 18 : overlays.floatingSize
        height: overlays.stowed && overlays.dockSide === "bottom" ? 18 : overlays.floatingSize
        Behavior on width { NumberAnimation { duration: overlays.session.reduceMotion ? 0 : 140; easing.type: Easing.OutCubic } }
        Behavior on height { NumberAnimation { duration: overlays.session.reduceMotion ? 0 : 140; easing.type: Easing.OutCubic } }
        visible: overlays.foreground && overlays.session.fullScreen && overlays.session.connected
            && overlays.session.fullScreenFloatingBall
            && (!overlays.session.controlsVisible || overlays.session.floatingPanel || pointer.pressed)

        StreamButton {
            id: floating
            objectName: "floatingControlCenter"
            anchors.fill: parent
            text: qsTr("控制中心")
            showLabel: false
            hint: text
            cornerRadius: 13
            idleFill: Aurora.AuroraTheme.floatingControlSurface
            selected: overlays.session.floatingPanel
            icon.width: 18
            icon.height: 18
            icon.source: overlays.stowed ? "" : Aurora.AuroraTheme.iconAsset("aurora/stream-control-center.svg")
            onClicked: overlays.session.togglePanel("controls", floating)

            background: Item {
                clip: true
                Rectangle {
                    anchors.fill: parent
                    radius: overlays.dockSide ? 11 : 13
                    anchors.leftMargin: overlays.dockSide === "left" ? -radius : 0
                    anchors.rightMargin: overlays.dockSide === "right" ? -radius : 0
                    anchors.bottomMargin: overlays.dockSide === "bottom" ? -radius : 0
                    color: floating.selected ? Aurora.AuroraTheme.selected
                        : pointer.containsMouse ? Aurora.AuroraTheme.hover : floating.idleFill
                    border.width: floating.visualFocus ? 2 : 1
                    border.color: floating.visualFocus ? Aurora.AuroraTheme.blue : Aurora.AuroraTheme.panelLine
                }
                Rectangle {
                    visible: overlays.stowed
                    anchors.centerIn: parent
                    width: overlays.dockSide === "bottom" ? 15 : 3
                    height: overlays.dockSide === "bottom" ? 3 : 15
                    radius: 3
                    color: Aurora.AuroraTheme.muted
                }
            }

            MouseArea {
                id: pointer
                hoverEnabled: true
                anchors.fill: parent
                property point pressGlobal
                property point ballStart
                property bool dragging: false
                property bool dismissOnRelease: false

                onPressed: function(mouse) {
                    overlays.cancelSnap()
                    pressGlobal = mapToGlobal(mouse.x, mouse.y)
                    ballStart = Qt.point(overlays.floatingX, overlays.floatingY)
                    dragging = false
                    dismissOnRelease = overlays.session.floatingPanel
                    floating.forceActiveFocus(Qt.MouseFocusReason)
                }

                function updateDrag(mouse) {
                    const pos = mapToGlobal(mouse.x, mouse.y)
                    const dx = pos.x - pressGlobal.x
                    const dy = pos.y - pressGlobal.y
                    if (!dragging) {
                        if (dx * dx + dy * dy < 25)
                            return
                        dragging = true
                        overlays.dockSide = ""
                        overlays.snapSide = ""
                        overlays.snapProgress = 0
                        if (overlays.session.floatingPanel) {
                            overlays.owner.requestActivate()
                            overlays.session.closePanel(false)
                        }
                    }
                    overlays.draggedPosition = Qt.point(
                        overlays.clampPosition(ballStart.x + dx, overlays.session.width),
                        overlays.clampPosition(ballStart.y + dy, overlays.session.height))
                }

                onPositionChanged: function(mouse) { if (pressed) updateDrag(mouse) }
                onReleased: function(mouse) {
                    updateDrag(mouse)
                    if (dragging || dismissOnRelease) {
                        overlays.owner.requestActivate()
                        if (dismissOnRelease)
                            overlays.session.closePanel(false)
                    } else {
                        floating.clicked()
                    }
                    if (dragging) snapDelayTimer.restart()
                    dragging = false
                }
                onCanceled: dragging = false
            }
        }
    }

    Window {
        id: panelWindow
        objectName: "streamPanelOverlay"
        transientParent: overlays.owner
        // Qt.Popup becomes a global topmost HWND on Windows. Keep this panel owned by the session window.
        flags: Qt.Tool | Qt.FramelessWindowHint | Qt.NoDropShadowWindowHint
        color: Aurora.AuroraTheme.clear
        x: overlays.owner && overlays.panel ? overlays.owner.x + overlays.panel.placementLeft : 0
        y: overlays.owner && overlays.panel ? overlays.owner.y + overlays.panel.placementTop : 0
        width: overlays.panel ? Math.max(1, overlays.panel.width) : 1
        height: overlays.panel ? Math.max(1, overlays.panel.height) : 1
        visible: overlays.windowUsable && overlays.session.panelOpen
        onActiveChanged: if (!active && visible) Qt.callLater(closeAfterBlur)
        Connections {
            target: panelWindow.contentItem
            function onActiveFocusChanged() {
                if (!panelWindow.contentItem.activeFocus && panelWindow.visible)
                    Qt.callLater(panelWindow.closeAfterBlur)
            }
        }

        function closeAfterBlur() {
            if (visible && !floatingWindow.contentItem.activeFocus && (!active || !contentItem.activeFocus))
                overlays.session.closePanel(false)
        }

        onVisibleChanged: {
            if (visible) {
                requestActivate()
                Qt.callLater(function() {
                    if (panelWindow.visible)
                        overlays.panel.focusInitial()
                })
            } else if (overlays.windowUsable) {
                overlays.session.closePanel(false)
            }
        }
        onClosing: overlays.session.closePanel(false)
    }
}
