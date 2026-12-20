// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Window 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import "../../common"

Item {
    id: page
    property var hostState: ({})
    property bool compact: false
    property bool narrow: false
    property bool reduceMotion: false
    signal actionRequested(string action)
    signal hostSettingsRequested(string action, var data)
    readonly property bool hasUnfinishedSettings: settingsEditor.dirty || settingsEditor.inFlight !== null

    function finishSettings(callback) { settingsEditor.finish(callback, true) }

    function confirmServiceRestart() {
        settingsEditor.finish(function() { restartDialog.open() }, false)
    }

    HostSettingsEditor {
        id: settingsEditor
        state: page.hostState.settings || ({})
        onStateChanged: loadIfNeeded(page.visible)
        onRequest: function(action, data) { page.hostSettingsRequested(action, data) }
        onConfirmDiscard: discardDialog.open()
    }

    readonly property int inset: compact ? 8 : narrow ? 13 : 21
    readonly property int panelInset: compact ? 8 : 14
    readonly property bool busy: hostState.busy === true
    readonly property bool allowed: hostState.allowed === true
    readonly property bool running: hostState.status === "running"
    readonly property bool serviceMode: hostState.serviceMode === true
    readonly property bool serviceInstalled: hostState.serviceInstalled !== undefined ? hostState.serviceInstalled === true : serviceMode
    readonly property bool canRestartService: hostState.serviceRestartAvailable === true
    readonly property bool restartInCommonSettings: running && settingsEditor.ready && (!serviceMode || canRestartService)
    readonly property bool showPermissionGuide: hostState.permissionsAvailable === true && hostState.permissionsGranted !== true
    readonly property int grantedPermissionCount: (hostState.screenRecordingGranted === true ? 1 : 0)
        + (hostState.accessibilityGranted === true ? 1 : 0)
    readonly property bool canToggle: hostState.toggleAvailable === true && !busy

    AuroraTransientNotice {
        id: hostNotice
        message: page.hostState.feedback || ""
    }
    AuroraTransientNotice {
        id: hostHint
        message: page.hostState.hint || ""
    }
    AuroraTransientNotice {
        id: pairingNotice
        message: settingsEditor.state.pairingFeedback || ""
    }
    AuroraTransientNotice {
        id: permissionsNotice
        message: page.hostState.permissionsFeedback || ""
        revision: page.hostState.refreshRevision || 0
    }

    function statusText(status) {
        switch (status) {
        case "running": return qsTr("运行中")
        case "starting": return qsTr("正在启动")
        case "stopping": return qsTr("正在关闭")
        case "preparing": return qsTr("正在就绪")
        case "notReady": return qsTr("未就绪")
        case "disabled": return qsTr("未启用")
        case "unknown": return qsTr("状态未知")
        default: return qsTr("正在检测")
        }
    }

    onCanToggleChanged: {
        if (!canToggle && stopDialog.visible)
            stopDialog.close()
    }
    onAllowedChanged: {
        if (!allowed && stopDialog.visible)
            stopDialog.close()
    }
    onVisibleChanged: {
        settingsEditor.loadIfNeeded(visible)
        if (!visible && stopDialog.visible)
            stopDialog.close()
    }

    component HostText: Text {
        font.family: AuroraTheme.font
        font.pixelSize: 13
        color: AuroraTheme.ink
        textFormat: Text.PlainText
    }

    component Panel: Rectangle {
        color: AuroraTheme.surface
        radius: 11
        border.color: AuroraTheme.panelLine
    }

    component PermissionRow: AuroraButton {
        id: permission
        required property string actionName
        required property string label
        required property string detail
        required property bool granted
        readonly property string status: granted ? qsTr("已授权") : qsTr("未授权")
        readonly property int rowBleed: page.compact ? 4 : 10

        objectName: permission.actionName
        x: -rowBleed
        width: parent ? parent.width + 2 * rowBleed : 0
        leftPadding: rowBleed
        rightPadding: rowBleed
        topPadding: 10
        bottomPadding: 10
        implicitHeight: Math.max(52, rowBody.implicitHeight + topPadding + bottomPadding)
        focusPolicy: Qt.StrongFocus
        hint: permission.granted ? qsTr("点击可在 macOS 系统设置中查看") : ""
        Accessible.name: qsTr("%1，%2").arg(permission.label).arg(permission.status)
        Accessible.description: permission.detail
        onClicked: page.actionRequested(permission.actionName)

        background: Rectangle {
            radius: 8
            color: permission.hovered || permission.down ? AuroraTheme.hover : AuroraTheme.clear
            border.width: permission.visualFocus ? 2 : 0
            border.color: AuroraTheme.blue
        }

        contentItem: RowLayout {
            id: rowBody
            spacing: 11

            Item {
                Layout.preferredWidth: 20
                Layout.preferredHeight: 20
                Layout.alignment: Qt.AlignVCenter

                Rectangle {
                    anchors.centerIn: parent
                    width: 18
                    height: 18
                    radius: 9
                    visible: permission.granted
                    color: AuroraTheme.statusBlue

                    AuroraGlyph {
                        anchors.centerIn: parent
                        width: 11
                        height: 11
                        icon.source: AuroraTheme.iconAsset("phosphor/check-bold.svg")
                        icon.color: AuroraTheme.surface
                    }
                }

                Canvas {
                    anchors.centerIn: parent
                    width: 18
                    height: 18
                    visible: !permission.granted
                    antialiasing: true
                    onVisibleChanged: if (visible) requestPaint()
                    onPaint: {
                        var ctx = getContext("2d")
                        ctx.reset()
                        ctx.clearRect(0, 0, width, height)
                        var cx = width / 2
                        var cy = height / 2
                        var r = 7.3
                        var count = 10
                        var step = (Math.PI * 2) / count
                        var dash = step * 0.56
                        ctx.strokeStyle = AuroraTheme.warning
                        ctx.lineWidth = 1.4
                        ctx.lineCap = "butt"
                        for (var i = 0; i < count; ++i) {
                            var start = i * step - Math.PI / 2
                            ctx.beginPath()
                            ctx.arc(cx, cy, r, start, start + dash, false)
                            ctx.stroke()
                        }
                        ctx.fillStyle = AuroraTheme.warning
                        ctx.beginPath()
                        ctx.arc(cx, cy, 2.2, 0, Math.PI * 2)
                        ctx.fill()
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
                spacing: 1

                HostText {
                    Layout.fillWidth: true
                    text: permission.label
                    font.pixelSize: 13
                    font.weight: Font.Medium
                    wrapMode: Text.Wrap
                    Accessible.ignored: true
                }
                HostText {
                    Layout.fillWidth: true
                    text: permission.detail
                    font.pixelSize: 12
                    color: AuroraTheme.muted
                    wrapMode: Text.Wrap
                    Accessible.ignored: true
                }
            }

            RowLayout {
                Layout.alignment: Qt.AlignVCenter
                spacing: 10

                HostText {
                    objectName: permission.actionName + "Status"
                    text: permission.status
                    font.pixelSize: 12
                    font.weight: Font.Medium
                    color: permission.granted ? AuroraTheme.statusBlue : AuroraTheme.warning
                    Accessible.ignored: true
                }

                Rectangle {
                    objectName: permission.actionName + "Action"
                    visible: !permission.granted
                    implicitWidth: ctaRow.implicitWidth + 22
                    implicitHeight: 30
                    radius: 7
                    color: permission.hovered || permission.down ? AuroraTheme.permissionActionHover : AuroraTheme.surface
                    border.color: permission.hovered || permission.down ? AuroraTheme.permissionActionBorder : AuroraTheme.panelLine

                    Row {
                        id: ctaRow
                        anchors.centerIn: parent
                        spacing: 4

                        HostText {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("前往授权")
                            font.pixelSize: 12
                            font.weight: Font.Medium
                            color: permission.hovered || permission.down ? AuroraTheme.actionBlue : AuroraTheme.ink
                            Accessible.ignored: true
                        }
                        AuroraGlyph {
                            anchors.verticalCenter: parent.verticalCenter
                            width: 13
                            height: 13
                            rotation: -45
                            icon.source: AuroraTheme.icon("arrow-right")
                            icon.color: permission.hovered || permission.down ? AuroraTheme.actionBlue : AuroraTheme.ink
                        }
                    }
                }
            }
        }
    }

    component NetworkField: Column {
        id: field
        required property string label
        property alias value: valueText.text
        property bool monospace: false
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        Layout.alignment: Qt.AlignTop
        spacing: 2

        HostText {
            width: parent.width
            text: field.label
            font.pixelSize: 12
            color: AuroraTheme.muted
            wrapMode: Text.Wrap
        }
        HostText {
            id: valueText
            width: parent.width
            font.family: !field.monospace ? AuroraTheme.font
                : AuroraTheme.windows ? "Consolas" : AuroraTheme.mac ? "Menlo" : "monospace"
            font.weight: Font.Medium
            wrapMode: field.monospace ? Text.WrapAnywhere : Text.Wrap
        }
    }

    Item {
        id: heading
        anchors.top: parent.top
        anchors.topMargin: page.narrow ? 16 : 20
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: page.inset
        anchors.rightMargin: page.inset
        height: 34

        HostText {
            objectName: "hostPageTitle"
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("本机被控")
            font.pixelSize: page.compact ? 21 : 26
            font.weight: AuroraTheme.headingWeight
            Accessible.role: Accessible.Heading
        }
        AuroraRefreshButton {
            id: refresh
            objectName: "refreshHost"
            anchors.right: parent.right
            available: page.hostState.refreshAvailable === true && !page.busy
            refreshing: page.hostState.refreshing === true
            reduceMotion: page.reduceMotion
            idleLabel: qsTr("重新检测本机被控")
            busyLabel: qsTr("正在检测本机被控")
            lastFailure: feedbackSlot.visibleFailure
            onRefreshRequested: page.actionRequested("hostRefresh")
        }
    }

    AuroraRefreshFeedback {
        id: feedbackSlot
        anchors.top: heading.bottom
        anchors.topMargin: 15
        anchors.left: heading.left
        anchors.right: heading.right
        pending: refresh.showingProgress
        message: page.hostState.refreshFeedback || ""
        failed: page.hostState.refreshFailed === true
        revision: page.hostState.refreshRevision || 0
        reduceMotion: page.reduceMotion
    }

    Flickable {
        id: scroll
        objectName: "hostPageScroll"
        anchors.top: feedbackSlot.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        contentWidth: width
        contentHeight: panels.height + page.inset
        ScrollBar.vertical: ScrollBar {}

        Column {
            id: panels
            x: AuroraTheme.panelEdge(page, page.inset, Screen.devicePixelRatio)
            width: AuroraTheme.panelEdge(page, page.width - page.inset, Screen.devicePixelRatio) - x
            spacing: 12

            Panel {
                objectName: "hostSummary"
                width: parent.width
                height: summary.implicitHeight

                Column {
                    id: summary
                    x: page.panelInset
                    width: parent.width - 2 * x

                    RowLayout {
                        width: parent.width
                        height: 54
                        spacing: 10

                        AuroraGlyph {
                            objectName: "hostComputerIcon"
                            implicitWidth: 28
                            implicitHeight: 28
                            icon.source: AuroraTheme.desktopAsset("panel-top-tight.svg")
                        }
                        HostText {
                            objectName: "hostComputerTitle"
                            Layout.fillWidth: true
                            text: qsTr("这台电脑")
                            font.pixelSize: 15
                            font.weight: AuroraTheme.headingWeight
                            Accessible.role: Accessible.Heading
                        }
                        RowLayout {
                            spacing: 6

                            Rectangle {
                                Layout.preferredWidth: 7
                                Layout.preferredHeight: 7
                                radius: width / 2
                                color: page.running ? AuroraTheme.statusBlue : AuroraTheme.clear
                                border.color: page.running ? AuroraTheme.statusBlue : AuroraTheme.muted
                            }
                            HostText {
                                objectName: "hostStatus"
                                text: page.statusText(page.hostState.status)
                                font.pixelSize: 12
                                color: page.running ? AuroraTheme.statusBlue : AuroraTheme.muted
                            }
                        }
                    }

                    Button {
                        id: allowSwitch
                        objectName: "allowHost"
                        width: parent.width
                        height: 45
                        visible: page.hostState.managed === true
                        enabled: page.canToggle
                        text: qsTr("允许本机被控")
                        Accessible.role: Accessible.CheckBox
                        Accessible.name: text
                        Accessible.checkable: true
                        Accessible.checked: page.allowed
                        hoverEnabled: true
                        padding: 0
                        background: null
                        contentItem: Item {
                            HostText {
                                anchors.verticalCenter: parent.verticalCenter
                                text: allowSwitch.text
                                Accessible.ignored: true
                            }
                            Rectangle {
                                width: 32
                                height: 18
                                radius: 9
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                color: page.allowed ? AuroraTheme.blue : AuroraTheme.subtleSurface
                                border.color: page.allowed ? AuroraTheme.blue : AuroraTheme.switchOffLine
                                opacity: allowSwitch.enabled ? 1 : AuroraTheme.disabledControlOpacity

                                Rectangle {
                                    width: 12
                                    height: 12
                                    radius: 6
                                    x: page.allowed ? 17 : 3
                                    anchors.verticalCenter: parent.verticalCenter
                                    color: page.allowed ? AuroraTheme.onAccent : AuroraTheme.switchOffThumb
                                }
                                Rectangle {
                                    anchors.fill: parent
                                    anchors.margins: -3
                                    visible: allowSwitch.visualFocus
                                    color: AuroraTheme.clear
                                    border.color: AuroraTheme.blue
                                    border.width: 2
                                    radius: 12
                                }
                            }
                        }
                        Keys.onReturnPressed: clicked()
                        Keys.onEnterPressed: clicked()
                        onClicked: {
                            if (!page.canToggle)
                                return
                            if (page.allowed)
                                stopDialog.open()
                            else
                                page.actionRequested("hostEnable")
                        }
                    }

                    Column {
                        objectName: "hostNetworkInfo"
                        width: parent.width
                        bottomPadding: 10
                        spacing: 10
                        visible: page.hostState.available !== false

                        Rectangle {
                            width: parent.width
                            height: 1
                            color: AuroraTheme.divider
                        }

                        GridLayout {
                            id: hostNetworkGrid
                            objectName: "hostNetworkGrid"
                            width: parent.width
                            height: implicitHeight
                            columns: width < 420 ? 1 : 2
                            columnSpacing: 2 * page.panelInset
                            rowSpacing: 10

                            NetworkField {
                                objectName: "hostNetworkAdapter"
                                label: qsTr("活动网卡")
                                value: page.hostState.networkAdapter || qsTr("未检测到")
                            }
                            NetworkField {
                                objectName: "hostLanGateway"
                                label: qsTr("局域网 / 网关")
                                value: {
                                    const ip = page.hostState.lanIp
                                    const gateway = page.hostState.defaultGateway
                                    if (ip)
                                        return gateway ? ip + qsTr(" · 网关 ") + gateway : ip
                                    return gateway ? qsTr("网关 ") + gateway : qsTr("未连接")
                                }
                            }
                            NetworkField {
                                objectName: "hostTailscaleAdapter"
                                label: qsTr("Tailscale 网卡")
                                value: page.hostState.tailscaleAdapter || qsTr("未启动")
                            }
                            NetworkField {
                                objectName: "hostTailscaleIp"
                                label: qsTr("Tailscale IP")
                                value: page.hostState.tailscaleIp || "—"
                                monospace: true
                            }
                            NetworkField {
                                objectName: "hostIpv6"
                                Layout.columnSpan: hostNetworkGrid.columns
                                visible: value.length > 0
                                label: qsTr("公网 IPv6")
                                value: page.hostState.ipv6Address || ""
                                monospace: true
                            }
                        }
                    }
                    HostText {
                        width: parent.width
                        topPadding: page.panelInset
                        bottomPadding: page.panelInset
                        visible: text.length > 0
                        text: hostHint.text
                        color: AuroraTheme.muted
                        wrapMode: Text.Wrap
                    }
                    HostText {
                        width: parent.width
                        visible: page.serviceMode && !settingsEditor.state.status && text.length > 0
                        text: pairingNotice.text
                        color: AuroraTheme.muted
                        wrapMode: Text.Wrap
                    }
                    Flow {
                        id: serviceActions
                        readonly property bool showReauthorize: page.serviceMode && !settingsEditor.state.status
                            && settingsEditor.state.reauthorizeAvailable === true
                        readonly property bool retrySetup: !page.serviceInstalled && page.hostState.provisionRetryAvailable === true
                        readonly property bool upgrade: page.hostState.serviceUpgradeNeeded === true
                        readonly property bool showProvision: (!page.serviceInstalled || upgrade)
                            && (page.hostState.provisionAvailable === true || retrySetup)
                        visible: showReauthorize || showProvision
                        width: parent.width
                        spacing: 8
                        topPadding: 8
                        bottomPadding: 8

                        AuroraButton {
                            visible: serviceActions.showReauthorize
                            enabled: !page.busy && !settingsEditor.state.busy
                            quiet: true
                            text: qsTr("允许当前账号的设备连接")
                            onClicked: settingsEditor.command("hostSettingsReauthorize", {
                                pairingConfirmation: settingsEditor.state.pairingConfirmation || ""
                            })
                        }
                        AuroraButton {
                            objectName: "hostProvisionService"
                            visible: serviceActions.showProvision
                            enabled: !page.busy
                            primary: true
                            text: serviceActions.upgrade ? qsTr("升级被控服务") : serviceActions.retrySetup ? qsTr("重试安装被控服务") : qsTr("安装被控服务")
                            onClicked: {
                                settingsEditor.finish(function() {
                                    if (serviceActions.retrySetup) {
                                        page.actionRequested("hostProvisionRetry")
                                        return
                                    }
                                    provisionDialog.upgradeService = serviceActions.upgrade
                                    if (!provisionDialog.upgradeService)
                                        page.actionRequested("hostProvisionCheckMigration")
                                    provisionDialog.removeService = false
                                    provisionDialog.open()
                                }, true)
                            }
                        }
                    }
                    AuroraButton {
                        anchors.right: parent.right
                        objectName: "hostRetry"
                        visible: page.hostState.retryAvailable === true && !page.showPermissionGuide
                        enabled: page.hostState.refreshAvailable === true && !page.busy
                        primary: true
                        text: qsTr("重试启动")
                        onClicked: page.actionRequested("hostRetry")
                    }
                }
            }

            Panel {
                objectName: "hostPermissions"
                width: parent.width
                height: permissions.implicitHeight + 30
                visible: page.showPermissionGuide

                Column {
                    id: permissions
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.leftMargin: page.panelInset
                    anchors.rightMargin: page.panelInset
                    anchors.topMargin: 16
                    spacing: 12

                    RowLayout {
                        width: parent.width
                        spacing: 12

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 4

                            HostText {
                                Layout.fillWidth: true
                                text: qsTr("允许 Aurora 控制这台 Mac")
                                font.pixelSize: 15
                                font.weight: AuroraTheme.headingWeight
                                wrapMode: Text.Wrap
                                Accessible.role: Accessible.Heading
                            }
                            HostText {
                                Layout.fillWidth: true
                                text: qsTr("开启以下两项 macOS 隐私权限后，其他设备才能查看画面并控制这台电脑。")
                                font.pixelSize: 12
                                color: AuroraTheme.muted
                                wrapMode: Text.Wrap
                            }
                        }

                        Rectangle {
                            Layout.alignment: Qt.AlignTop
                            implicitWidth: permissionProgress.implicitWidth + 18
                            implicitHeight: 24
                            radius: 6
                            color: page.grantedPermissionCount === 2 ? AuroraTheme.permissionGrantedSurface : AuroraTheme.frame

                            HostText {
                                id: permissionProgress
                                objectName: "hostPermissionProgress"
                                anchors.centerIn: parent
                                text: page.grantedPermissionCount === 2
                                    ? qsTr("已全部授权")
                                    : qsTr("已授权 %1 / 2").arg(page.grantedPermissionCount)
                                font.pixelSize: 12
                                font.weight: Font.Medium
                                color: page.grantedPermissionCount === 2 ? AuroraTheme.statusBlue : AuroraTheme.muted
                            }
                        }
                    }

                    Column {
                        width: parent.width
                        spacing: 2

                        PermissionRow {
                            actionName: "hostOpenScreenRecording"
                            label: qsTr("录屏与系统录音")
                            detail: qsTr("用于采集桌面画面与系统音频")
                            granted: page.hostState.screenRecordingGranted === true
                        }
                        PermissionRow {
                            actionName: "hostOpenAccessibility"
                            label: qsTr("辅助功能")
                            detail: qsTr("用于接收远程键鼠控制（系统设置中可能显示为“设备控制和数据访问”）")
                            granted: page.hostState.accessibilityGranted === true
                        }
                    }

                    Rectangle {
                        width: parent.width
                        implicitHeight: dragHelperLayout.implicitHeight + 20
                        radius: 8
                        color: AuroraTheme.permissionDropSurface
                        border.color: AuroraTheme.divider

                        GridLayout {
                            id: dragHelperLayout
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            columns: page.narrow || page.hostState.permissionAppDraggable !== true ? 1 : 2
                            columnSpacing: 14
                            rowSpacing: 10

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2

                                HostText {
                                    Layout.fillWidth: true
                                    text: qsTr("系统设置列表里没有 Aurora？")
                                    font.pixelSize: 12
                                    font.weight: Font.Medium
                                    wrapMode: Text.Wrap
                                }
                                HostText {
                                    Layout.fillWidth: true
                                    text: page.hostState.permissionAppDraggable === true
                                        ? qsTr("直接将右侧应用拖入权限列表，或点列表下方的「＋」手动添加。")
                                        : qsTr("点权限列表下方的「＋」，手动添加当前运行的 Aurora.app。")
                                    font.pixelSize: 12
                                    color: AuroraTheme.muted
                                    wrapMode: Text.Wrap
                                }
                            }

                            Rectangle {
                                id: dragChip
                                objectName: "hostPermissionAppDrag"
                                visible: page.hostState.permissionAppDraggable === true
                                Layout.alignment: page.narrow ? Qt.AlignLeft : (Qt.AlignRight | Qt.AlignVCenter)
                                Layout.maximumWidth: dragHelperLayout.width
                                implicitWidth: dragChipContent.implicitWidth + 21
                                implicitHeight: 38
                                radius: 7
                                clip: true
                                color: dragHover.hovered ? AuroraTheme.permissionActionHover : AuroraTheme.surface
                                border.width: dragHover.hovered ? 1 : 0
                                border.color: AuroraTheme.blue
                                Accessible.name: qsTr("把 Aurora 拖到系统设置的权限列表")
                                Accessible.role: Accessible.StaticText

                                Canvas {
                                    anchors.fill: parent
                                    visible: !dragHover.hovered
                                    antialiasing: true
                                    onWidthChanged: requestPaint()
                                    onHeightChanged: requestPaint()
                                    onVisibleChanged: if (visible) requestPaint()
                                    onPaint: {
                                        if (width <= 2 || height <= 2)
                                            return
                                        var ctx = getContext("2d")
                                        ctx.reset()
                                        ctx.clearRect(0, 0, width, height)
                                        var x = 0.5
                                        var y = 0.5
                                        var w = width - 1
                                        var h = height - 1
                                        var r = 6.5
                                        ctx.strokeStyle = AuroraTheme.permissionDropLine
                                        ctx.lineWidth = 1
                                        ctx.setLineDash([4, 3])
                                        ctx.beginPath()
                                        ctx.moveTo(x + r, y)
                                        ctx.lineTo(x + w - r, y)
                                        ctx.arcTo(x + w, y, x + w, y + r, r)
                                        ctx.lineTo(x + w, y + h - r)
                                        ctx.arcTo(x + w, y + h, x + w - r, y + h, r)
                                        ctx.lineTo(x + r, y + h)
                                        ctx.arcTo(x, y + h, x, y + h - r, r)
                                        ctx.lineTo(x, y + r)
                                        ctx.arcTo(x, y, x + r, y, r)
                                        ctx.closePath()
                                        ctx.stroke()
                                    }
                                }

                                Row {
                                    id: dragChipContent
                                    x: 8
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: 4

                                    Image {
                                        width: 30
                                        height: 30
                                        sourceSize.width: 60
                                        sourceSize.height: 60
                                        anchors.verticalCenter: parent.verticalCenter
                                        source: AuroraTheme.desktopAsset("Aurora.png")
                                        fillMode: Image.PreserveAspectFit
                                        smooth: true
                                        mipmap: true
                                    }
                                    HostText {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: "Aurora"
                                        font.pixelSize: 13
                                        font.weight: AuroraTheme.emphasisWeight
                                        color: dragHover.hovered ? AuroraTheme.actionBlue : AuroraTheme.ink
                                    }
                                }
                                HoverHandler {
                                    id: dragHover
                                    cursorShape: Qt.OpenHandCursor
                                }
                                DragHandler {
                                    target: null
                                    acceptedButtons: Qt.LeftButton
                                    onActiveChanged: if (active) page.actionRequested("hostDragPermissionApp")
                                }
                            }
                        }
                    }

                    Rectangle {
                        width: parent.width
                        height: 1
                        color: AuroraTheme.divider
                    }

                    GridLayout {
                        width: parent.width
                        columns: page.narrow || page.restartInCommonSettings ? 1 : 2
                        columnSpacing: 14
                        rowSpacing: 10

                        HostText {
                            Layout.fillWidth: true
                            Layout.alignment: Qt.AlignVCenter
                            text: page.restartInCommonSettings
                                ? qsTr("两项权限都开启后，再到「常用设置」重启被控服务一次。")
                                : page.running
                                    ? (page.grantedPermissionCount === 2
                                        ? qsTr("两项权限均已开启，重启被控服务后立即生效。")
                                        : qsTr("开启剩余权限后，重启被控服务一次即可生效。"))
                                    : (page.grantedPermissionCount === 2
                                        ? qsTr("两项权限均已就绪，点击右侧按钮启动被控服务。")
                                        : qsTr("两项权限都开启后，再重启被控服务一次。"))
                            font.pixelSize: 12
                            color: AuroraTheme.muted
                            wrapMode: Text.Wrap
                        }

                        AuroraButton {
                            objectName: "hostContinuePermissions"
                            Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                            visible: !page.restartInCommonSettings
                            primary: true
                            enabled: page.hostState.refreshAvailable === true && !page.busy
                                && !page.hostState.refreshing && !page.hostState.permissionsRetrying && !settingsEditor.continuation
                            text: page.hostState.permissionsRetrying ? qsTr("正在重新启动…")
                                : page.hostState.status === "running" ? qsTr("重启被控服务")
                                : page.grantedPermissionCount === 2 ? qsTr("启动被控服务") : qsTr("授权后重试启动")
                            onClicked: {
                                if (page.running)
                                    page.confirmServiceRestart()
                                else
                                    settingsEditor.finish(function() { page.actionRequested("hostContinuePermissions") }, false)
                            }
                        }
                    }

                    HostText {
                        objectName: "hostPermissionsFeedback"
                        width: parent.width
                        visible: text.length > 0
                        text: permissionsNotice.text
                        font.pixelSize: 12
                        color: page.hostState.permissionsFailed ? AuroraTheme.danger : AuroraTheme.muted
                        wrapMode: Text.Wrap
                        Accessible.role: Accessible.StaticText
                    }
                }
            }

            HostSettings {
                width: parent.width
                pairingFeedback: pairingNotice.text
                visible: !!settingsEditor.state.status
                active: page.visible
                inset: page.panelInset
                editor: settingsEditor
                showRestart: page.restartInCommonSettings
                onRestartRequested: page.confirmServiceRestart()
            }

            HostText {
                objectName: "hostFeedback"
                width: parent.width
                visible: text.length > 0
                text: hostNotice.text
                color: page.hostState.feedbackFailed ? AuroraTheme.danger : AuroraTheme.muted
                wrapMode: Text.Wrap
            }
        }
    }

    HostSettingsConfirm {
        id: restartDialog
        objectName: "hostSettingsRestartDialog"
        heading: qsTr("要重启被控服务吗？")
        message: qsTr("重启被控服务会断开正在进行的远控会话。")
        action: qsTr("确认重启")
        onAccepted: {
            if (page.busy)
                return
            if (page.serviceMode) {
                if (page.canRestartService)
                    page.actionRequested("hostRestart")
            } else if (!page.running) {
                return
            } else if (page.hostState.permissionsAvailable === true)
                page.actionRequested("hostContinuePermissions")
            else
                settingsEditor.command("hostSettingsRestart")
        }
    }

    HostSettingsConfirm {
        id: provisionDialog
        objectName: "hostProvisionDialog"
        property bool removeService: false
        property bool upgradeService: false
        danger: removeService
        heading: removeService ? qsTr("卸载被控服务？") : upgradeService ? qsTr("升级被控服务？") : qsTr("安装被控服务？")
        message: removeService
            ? qsTr("卸载会停止本机被控，断开当前远控会话，并移除 Aurora 的 Windows 服务及其设备配对记录。")
            : upgradeService ? qsTr("升级将断开当前远控会话并保留已配对的设备。请在 Windows 管理员权限提示中确认。")
            : qsTr("Aurora 将在 Windows 中注册被控服务。请在系统弹出的管理员权限提示中确认一次。")
        action: removeService ? qsTr("卸载") : upgradeService ? qsTr("升级") : qsTr("安装")
        optionLabel: !removeService && !upgradeService && page.hostState.provisionMigrationAvailable === true
            ? qsTr("保留已配对的设备") : ""
        onAccepted: {
            if (page.busy || page.serviceInstalled !== (removeService || upgradeService)
                    || (upgradeService && page.hostState.serviceUpgradeNeeded !== true))
                return
            page.actionRequested(removeService ? "hostProvisionRemove"
                : upgradeService ? "hostProvisionUpgrade" : optionChecked ? "hostProvisionMigrate" : "hostProvisionInstall")
        }
    }

    HostSettingsConfirm {
        id: discardDialog
        objectName: "hostSettingsDiscardDialog"
        heading: qsTr("要放弃未保存的设置吗？")
        message: qsTr("有被控设置未能保存。取消后可继续编辑或重试。")
        action: qsTr("放弃改动")
        onAccepted: settingsEditor.discard()
        onCanceled: settingsEditor.continuation = null
    }

    Popup {
        id: stopDialog
        objectName: "hostStopDialog"
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(412, parent.width - 32)
        padding: parent.width <= 420 ? 16 : 22
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        onOpened: cancelStop.forceActiveFocus(Qt.TabFocusReason)
        onClosed: {
            if (page.visible && allowSwitch.enabled)
                allowSwitch.forceActiveFocus(Qt.TabFocusReason)
        }

        Overlay.modal: Rectangle { color: AuroraTheme.scrim }
        background: Rectangle {
            radius: 13
            color: AuroraTheme.surface
            border.color: AuroraTheme.panelLine
        }
        contentItem: ColumnLayout {
            spacing: 10

            HostText {
                Layout.fillWidth: true
                text: qsTr("要关闭本机被控吗？")
                font.pixelSize: 21
                font.weight: AuroraTheme.headingWeight
                wrapMode: Text.Wrap
                Accessible.role: Accessible.Heading
            }
            HostText {
                Layout.fillWidth: true
                text: qsTr("关闭被控会断开正在进行的远控会话。")
                color: AuroraTheme.muted
                wrapMode: Text.Wrap
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Layout.topMargin: 10
                spacing: 8

                AuroraButton {
                    id: cancelStop
                    objectName: "hostCancelStop"
                    Layout.minimumWidth: 72
                    text: qsTr("取消")
                    background: Rectangle {
                        radius: 7
                        color: cancelStop.hovered ? AuroraTheme.hover : AuroraTheme.surface
                        border.color: cancelStop.visualFocus ? AuroraTheme.blue : AuroraTheme.panelLine
                        border.width: cancelStop.visualFocus ? 2 : 1
                    }
                    onClicked: stopDialog.close()
                }
                AuroraButton {
                    id: applyStop
                    objectName: "hostApplyStop"
                    Layout.minimumWidth: 76
                    text: qsTr("关闭被控")
                    foreground: AuroraTheme.danger
                    background: Rectangle {
                        radius: 7
                        color: applyStop.hovered || applyStop.visualFocus ? AuroraTheme.dangerHover : AuroraTheme.dangerFill
                        border.width: applyStop.visualFocus ? 2 : 0
                        border.color: AuroraTheme.blue
                    }
                    onClicked: {
                        stopDialog.close()
                        if (page.canToggle && page.allowed)
                            settingsEditor.finish(function() { page.actionRequested("hostDisable") }, true)
                    }
                }
            }
        }
    }
}
