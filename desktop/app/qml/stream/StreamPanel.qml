// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Window 2.15
import "../common" as Aurora

FocusScope {
    id: panel
    objectName: "streamPanel"
    property var session
    property bool nativePopup: false
    property bool offerConnectionDetails: false
    property bool detailsReturnToControls: false
    signal backToControls(int reason)
    signal connectionDetailsRequested(int reason)
    signal controlPageOpened(string page)
    property bool overlayWindow: false
    property int widthLimit: 344
    property int heightLimit: session.floatingPanel ? Math.max(0, floatingAbove ? aboveSpace : belowSpace)
        : session.height - toolbarPanelTop - gutter
    readonly property bool controls: session.panelKind === "controls"
    // Keep quality requests alive across page and popup destruction.
    StreamQuality {
        id: qualityState
        session: panel.session
    }
    // Keep dismissal state when the panel unloads its contents.
    StreamControlNotices {
        id: controlNotices
        active: panel.visible && panel.controls
        session: panel.session
    }
    readonly property int gutter: 8
    readonly property int preferredWidth: controls ? 344 : session.panelKind === "connection" ? 292 : 248

    readonly property int preferredHeight: Math.min(controls ? 520 : 430, scroller.anchors.topMargin + scroller.contentHeight + scroller.anchors.bottomMargin)
    readonly property int toolbarPanelTop: session.barHeight + (controls || session.tight ? 2 : 3)
    readonly property int belowTop: session.floatingPanel ? session.floatingAnchor.y + session.overlays.floatingSize + 6 : 0
    readonly property int belowSpace: session.floatingPanel ? session.height - belowTop - gutter : 0
    readonly property int aboveSpace: session.floatingPanel ? session.floatingAnchor.y - 6 - gutter : 0
    readonly property bool floatingAbove: belowSpace < preferredHeight && aboveSpace > belowSpace
    readonly property int placementTop: !session.floatingPanel ? toolbarPanelTop
        : floatingAbove ? Math.max(gutter, session.floatingAnchor.y - 6 - height) : belowTop
    readonly property real placementLeft: {
        var anchor = session.panelAnchor
        if (session.floatingPanel) {
            const bx = session.floatingAnchor.x
            const bs = session.overlays.floatingSize
            const left = bx + bs / 2 >= session.width / 2 ? bx + bs - width : bx
            return Math.max(gutter, Math.min(left, session.width - width - gutter))
        }
        if (controls && session.width < 530)
            return session.width - width - gutter
        if (!anchor || (!controls && session.tight) || (session.compact && session.panelKind === "displays"))
            return gutter
        var origin = anchor.mapToItem(session, 0, 0).x
        return Math.max(gutter, Math.min(session.width - width - gutter,
                                        controls ? origin + anchor.width - width : origin - (session.panelKind === "displays" ? 11 : 0)))
    }

    y: nativePopup || overlayWindow ? 0 : placementTop
    x: nativePopup || overlayWindow ? 0 : placementLeft
    width: nativePopup ? Math.max(0, Math.min(preferredWidth, widthLimit)) : Math.max(0, Math.min(preferredWidth, session.width - 2 * gutter))
    height: Math.max(0, Math.min(preferredHeight, heightLimit))

    function layoutNativeHome() {
        if (controls && body.item)
            body.item.layoutNativeHome()
    }

    function showControlPage(page) {
        if (controls && body.item) {
            body.item.previousPage = ""
            body.item.page = page
            scroller.contentY = 0
        }
    }

    function focusDetailsEntry(reason) {
        if (controls && body.item)
            body.item.focusDetails(reason === undefined ? Qt.MouseFocusReason : reason)
    }

    function goBack(reason) {
        if (detailsReturnToControls) {
            backToControls(reason === undefined ? Qt.MouseFocusReason : reason)
            return true
        }
        return controls && body.item && body.item.goBack(reason)
    }

    function focusInitial(reason) {
        if (!visible || !body.item)
            return
        var focusReason = reason === undefined ? session.panelFocusReason : reason
        scroller.contentY = 0
        if (controls)
            body.item.focusInitial(focusReason)
        else if (detailsReturnToControls)
            detailsBack.forceActiveFocus(focusReason)
        else if (!body.item.focusInitial(focusReason))
            forceActiveFocus(focusReason)
    }

    function containsItem(ancestor, item) {
        for (var current = item; current; current = current.parent) {
            if (current === ancestor)
                return true
        }
        return false
    }

    function keepFocusVisible(item) {
        if (!visible || !item || !containsItem(body, item))
            return
        var top = item.mapToItem(scroller.contentItem, 0, 0).y
        var bottom = top + item.height
        if (top < scroller.contentY)
            scroller.contentY = top
        else if (bottom > scroller.contentY + scroller.height)
            scroller.contentY = bottom - scroller.height
    }

    function stepFocus(forward) {
        var current = Window.window.activeFocusItem || panel
        var next = current.nextItemInFocusChain(forward)
        while (next && next !== current) {
            if (containsItem(panel, next) && next !== panel) {
                next.forceActiveFocus(forward ? Qt.TabFocusReason : Qt.BacktabFocusReason)
                return
            }
            next = next.nextItemInFocusChain(forward)
        }
    }

    Keys.onEscapePressed: {
        if (!goBack(Qt.TabFocusReason))
            session.closePanel(true)
    }
    Shortcut {
        sequence: "Tab"
        enabled: panel.visible
        onActivated: panel.stepFocus(true)
    }
    Shortcut {
        sequence: "Shift+Tab"
        enabled: panel.visible
        onActivated: panel.stepFocus(false)
    }

    Connections {
        target: panel.Window.window
        function onActiveFocusItemChanged() {
            panel.keepFocusVisible(panel.Window.window.activeFocusItem)
        }
    }

    Rectangle {
        anchors.fill: parent
        radius: 9
        color: Aurora.AuroraTheme.surface
        border.color: Aurora.AuroraTheme.panelLine
    }
    MouseArea { anchors.fill: parent }
    Item {
        id: header
        x: 1
        y: 1
        width: parent.width - 2
        height: panel.controls && body.item ? 43 : panel.detailsReturnToControls ? 43 : 0
        z: 1
        StreamButton {
            id: detailsBack
            objectName: "detailsBack"
            visible: panel.detailsReturnToControls
            x: 7
            anchors.verticalCenter: parent.verticalCenter
            width: 27
            height: 27
            text: qsTr("返回控制中心")
            showLabel: false
            icon.source: Aurora.AuroraTheme.icon("chevron-right")
            icon.width: 18
            icon.height: 18
            contentItem.rotation: 180
            onClicked: panel.goBack(visualFocus ? Qt.TabFocusReason : Qt.MouseFocusReason)
        }
        StreamText {
            visible: panel.detailsReturnToControls
            x: 39
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("连接详情")
            font.pixelSize: 14
            font.weight: Aurora.AuroraTheme.headingWeight
        }
    }
    Flickable {
        id: scroller
        objectName: "streamPanelScroll"
        anchors.fill: parent
        readonly property bool connection: panel.session.panelKind === "connection"
        anchors.margins: connection ? 12 : 6
        anchors.topMargin: (connection ? (panel.detailsReturnToControls ? 7 : 10) : 6) + header.height
        contentWidth: width
        contentHeight: body.item ? body.item.implicitHeight : 0
        flickableDirection: Flickable.VerticalFlick
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        Loader {
            id: body
            active: panel.visible
            width: parent.width
            sourceComponent: panel.controls ? controlCenter : detailsBody
        }
    }

    Component {
        id: controlCenter
        StreamControlCenter {
            id: controls
            headerHost: header
            quality: qualityState
            notices: controlNotices
            session: panel.session
            offerConnectionDetails: panel.offerConnectionDetails
            onConnectionDetailsRequested: function(reason) { panel.connectionDetailsRequested(reason) }
            onPageChangedByUser: function(reason) {
                panel.controlPageOpened(controls.page)
                panel.focusInitial(reason)
            }
        }
    }
    Component {
        id: detailsBody
        StreamDetails {
            session: panel.session
            connection: panel.session.panelKind === "connection"
        }
    }
}
