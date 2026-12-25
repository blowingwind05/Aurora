// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Window 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import QtQuick.Templates 2.15 as T
import "../common"

Item {
    id: page
    property var preferences: null
    property bool compact: width <= 425
    property bool narrow: width <= 502
    property bool updating: false
    property string closeFeedback: ""
    property string startupFeedback: ""
    property string sleepFeedback: ""
    property string captureSystemKeysFeedback: ""
    property bool inputSelected: false
    property string floatingBallFeedback: ""
    property string fullScreenTopBarRevealFeedback: ""

    signal closeToTrayRequested(bool enabled)
    signal startupEnabledRequested(bool enabled)
    signal sleepModeRequested(string mode)
    signal captureSystemKeysRequested(string mode)
    signal fullScreenFloatingBallRequested(bool enabled)
    signal fullScreenTopBarRevealRequested(bool enabled)

    readonly property int inset: compact ? 8 : narrow ? 13 : 21
    readonly property int blockInset: narrow || compact ? 16 : 20
    readonly property int rowInset: compact ? 8 : 14
    readonly property int fieldWidth: Math.min(235, Math.floor((cards.width - 2 * rowInset) * 0.5))
    readonly property bool closeToTray: preferences !== null && preferences.closeToTray
    readonly property bool startupEnabled: preferences !== null && preferences.startupEnabled
    readonly property bool fullScreenFloatingBall: !preferences || preferences.fullScreenFloatingBall !== false
    readonly property bool fullScreenTopBarReveal: !preferences || preferences.fullScreenTopBarReveal !== false
    readonly property var sleepModes: ["System", "OnAc", "Always"]
    readonly property var captureModes: ["always", "fullscreen", "never"]

    function selectTab(input, reason) {
        const tab = input ? inputTab : generalTab
        tab.forceActiveFocus(reason)
        if (inputSelected !== input) {
            settingsScroll.cancelFlick()
            settingsScroll.contentY = 0
            inputSelected = input
        }
    }

    component SettingsTab: T.Button {
        id: tab
        property bool input: false
        readonly property bool selected: page.inputSelected === input
        width: Math.max(40, implicitContentWidth + (page.compact ? 8 : 12))
        height: 40
        hoverEnabled: true
        focusPolicy: selected ? Qt.StrongFocus : Qt.ClickFocus
        Accessible.role: Accessible.PageTab
        Accessible.selected: selected
        onClicked: page.selectTab(input, Qt.MouseFocusReason)
        Keys.onLeftPressed: page.selectTab(!input, Qt.TabFocusReason)
        Keys.onRightPressed: page.selectTab(!input, Qt.TabFocusReason)
        Keys.onPressed: function(event) {
            if (event.key === Qt.Key_Home || event.key === Qt.Key_End) {
                page.selectTab(event.key === Qt.Key_End, Qt.TabFocusReason)
                event.accepted = true
            }
        }

        contentItem: Text {
            text: tab.text
            font.family: AuroraTheme.font
            font.pixelSize: 15
            font.weight: tab.selected ? AuroraTheme.headingWeight : Font.Normal
            color: tab.selected || tab.hovered ? AuroraTheme.ink : AuroraTheme.muted
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            radius: 4
            color: AuroraTheme.clear
            border.width: tab.visualFocus ? 2 : 0
            border.color: AuroraTheme.blue
            Rectangle {
                visible: tab.selected
                width: 18
                height: 3
                radius: 2
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 2
                color: AuroraTheme.blue
            }
        }
    }

    function revealControl(control) {
        if (!control.activeFocus)
            return
        const top = control.mapToItem(settingsScroll.contentItem, 0, 0).y - 4
        const bottom = top + control.height + 8
        if (top < settingsScroll.contentY)
            settingsScroll.contentY = Math.max(0, top)
        else if (bottom > settingsScroll.contentY + settingsScroll.height)
            settingsScroll.contentY = Math.min(settingsScroll.contentHeight - settingsScroll.height,
                                               bottom - settingsScroll.height)
    }
    component SettingsCard: Rectangle {
        property string title
        default property alias contents: body.data
        width: parent.width
        height: body.implicitHeight + 4
        radius: 11
        color: AuroraTheme.surface
        border.color: AuroraTheme.panelLine

        Column {
            id: body
            y: 1
            x: page.rowInset
            width: parent.width - 2 * x

            Text {
                width: parent.width
                height: 46
                text: body.parent.title
                font.family: AuroraTheme.font
                font.pixelSize: 15
                font.weight: AuroraTheme.headingWeight
                color: AuroraTheme.ink
                verticalAlignment: Text.AlignVCenter
                Accessible.role: Accessible.Heading
            }
        }
    }

    component SettingRow: RowLayout {
        property string label
        width: parent.width
        height: Math.max(45, implicitHeight + 8)
        spacing: 10

        Text {
            text: parent.label
            color: AuroraTheme.ink
            font.family: AuroraTheme.font
            font.pixelSize: 13
            wrapMode: Text.Wrap
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
        }
    }

    component SettingsSwitch: T.Switch {
        id: control
        Layout.alignment: Qt.AlignVCenter
        onActiveFocusChanged: page.revealControl(control)
        implicitWidth: 32
        implicitHeight: 34
        focusPolicy: Qt.StrongFocus

        indicator: Rectangle {
            width: 32
            height: 18
            radius: height / 2
            y: (control.height - height) / 2
            opacity: control.enabled ? 1 : AuroraTheme.disabledControlOpacity
            color: control.checked ? AuroraTheme.blue : AuroraTheme.subtleSurface
            border.color: control.checked ? AuroraTheme.blue : AuroraTheme.switchOffLine

            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                x: control.checked ? 16 : 4
                width: 12
                height: 12
                radius: 6
                color: control.checked ? AuroraTheme.onAccent : AuroraTheme.switchOffThumb
            }
        }

        background: Rectangle {
            anchors.fill: control.indicator
            anchors.margins: -4
            radius: height / 2
            color: AuroraTheme.clear
            border.width: 2
            border.color: AuroraTheme.blue
            visible: control.visualFocus
        }
    }

    component FieldNote: Text {
        property alias message: notice.message
        text: notice.text
        anchors.right: parent.right
        width: page.fieldWidth
        visible: text.length > 0
        bottomPadding: 10
        color: AuroraTheme.muted
        font.family: AuroraTheme.font
        font.pixelSize: 12
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        Accessible.role: Accessible.StaticText

        AuroraTransientNotice {
            id: notice
            revision: page.preferences ? page.preferences.acknowledgedRequestId || 0 : 0
        }
    }

    Column {
        id: heading
        anchors.top: parent.top
        anchors.topMargin: page.blockInset
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: page.inset
        anchors.rightMargin: page.inset
        spacing: 6

        Text {
            height: 34
            text: qsTr("设置")
            font.family: AuroraTheme.font
            font.pixelSize: page.compact ? 21 : 26
            font.weight: AuroraTheme.headingWeight
            color: AuroraTheme.ink
            verticalAlignment: Text.AlignVCenter
            Accessible.role: Accessible.Heading
        }

        Row {
            spacing: page.compact ? 5 : 16
            Accessible.role: Accessible.PageTabList
            Accessible.name: qsTr("设置板块")
            SettingsTab {
                id: generalTab
                objectName: "generalTab"
                text: qsTr("通用")
            }
            SettingsTab {
                id: inputTab
                objectName: "inputTab"
                input: true
                text: qsTr("输入")
            }
        }
    }

    Flickable {
        id: settingsScroll
        objectName: "settingsScroll"
        anchors.top: heading.bottom
        anchors.topMargin: 11
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.bottomMargin: page.blockInset
        contentWidth: width
        contentHeight: cards.height + 2
        flickableDirection: Flickable.VerticalFlick
        boundsBehavior: Flickable.StopAtBounds
        clip: true

        ScrollBar.vertical: ScrollBar {
            width: 7
            padding: 1
            policy: settingsScroll.contentHeight > settingsScroll.height ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
            background: Rectangle { color: AuroraTheme.subtleSurface; radius: 3 }
            contentItem: Rectangle { color: AuroraTheme.scrollThumb; radius: 3 }
        }

        Column {
            id: cards
            x: AuroraTheme.panelEdge(page, page.inset, Screen.devicePixelRatio)
            width: AuroraTheme.panelEdge(page, page.width - page.inset, Screen.devicePixelRatio) - x
            spacing: 12

            SettingsCard {
                visible: !page.inputSelected
                title: qsTr("Aurora 窗口")

                SettingRow {
                    id: startupRow
                    label: qsTr("开机自启动")

                    SettingsSwitch {
                        objectName: "startupSwitch"
                        Accessible.name: startupRow.label
                        enabled: !page.updating && page.preferences !== null && page.preferences.startupAvailable
                        checked: page.startupEnabled

                        onToggled: {
                            const requested = checked
                            checked = Qt.binding(function() { return page.startupEnabled })
                            if (requested !== page.startupEnabled)
                                page.startupEnabledRequested(requested)
                        }
                    }
                }
                FieldNote {
                    objectName: "startupFeedback"
                    message: page.startupFeedback
                }

                SettingRow {
                    id: closeRow
                    visible: page.preferences === null || page.preferences.trayAvailable
                    label: qsTr("关闭窗口时")

                    AuroraSettingChoice {
                        id: closeChoice
                        objectName: "closeChoice"
                        Layout.alignment: Qt.AlignVCenter
                        onActiveFocusChanged: page.revealControl(closeChoice)
                        Layout.preferredWidth: page.fieldWidth
                        Accessible.name: closeRow.label
                        enabled: !page.updating && page.preferences !== null
                        model: [AuroraTheme.mac ? qsTr("隐藏到菜单栏") : qsTr("最小化到托盘"), qsTr("退出 Aurora")]
                        selectedIndex: page.preferences === null ? -1 : page.closeToTray ? 0 : 1
                        onSelectionRequested: function(index) { page.closeToTrayRequested(index === 0) }
                    }
                }
                FieldNote { message: closeRow.visible ? page.closeFeedback : "" }

                SettingRow {
                    id: floatingBallRow
                    visible: !!page.preferences && typeof page.preferences.fullScreenFloatingBall === "boolean"
                    label: qsTr("全屏时显示悬浮球")

                    SettingsSwitch {
                        objectName: "fullScreenFloatingBallSwitch"
                        Accessible.name: floatingBallRow.label
                        enabled: !page.updating
                        checked: page.fullScreenFloatingBall
                        onToggled: {
                            const requested = checked
                            checked = Qt.binding(function() { return page.fullScreenFloatingBall })
                            if (requested !== page.fullScreenFloatingBall)
                                page.fullScreenFloatingBallRequested(requested)
                        }
                    }
                }
                FieldNote { message: floatingBallRow.visible ? page.floatingBallFeedback : "" }

                SettingRow {
                    id: topBarRow
                    visible: !!page.preferences && typeof page.preferences.fullScreenTopBarReveal === "boolean"
                    label: qsTr("全屏时顶边呼出顶栏")

                    SettingsSwitch {
                        objectName: "fullScreenTopBarRevealSwitch"
                        Accessible.name: topBarRow.label
                        enabled: !page.updating
                        checked: page.fullScreenTopBarReveal
                        onToggled: {
                            const requested = checked
                            checked = Qt.binding(function() { return page.fullScreenTopBarReveal })
                            if (requested !== page.fullScreenTopBarReveal)
                                page.fullScreenTopBarRevealRequested(requested)
                        }
                    }
                }
                FieldNote { message: topBarRow.visible ? page.fullScreenTopBarRevealFeedback : "" }
            }

            SettingsCard {
                visible: !page.inputSelected
                title: qsTr("电源")

                SettingRow {
                    id: sleepRow
                    label: qsTr("防止电脑自动休眠")

                    AuroraSettingChoice {
                        id: sleep
                        objectName: "sleepChoice"
                        Layout.alignment: Qt.AlignVCenter
                        onActiveFocusChanged: page.revealControl(sleep)
                        Layout.preferredWidth: page.fieldWidth
                        Accessible.name: sleepRow.label
                        enabled: !page.updating && page.preferences !== null && selectedIndex >= 0
                        model: [qsTr("关闭"), qsTr("仅接通电源时"), qsTr("始终")]
                        selectedIndex: page.preferences === null ? -1 : page.sleepModes.indexOf(page.preferences.sleepMode)
                        onSelectionRequested: function(index) { page.sleepModeRequested(page.sleepModes[index]) }
                    }
                }
                FieldNote { message: page.sleepFeedback }
            }

            SettingsCard {
                visible: page.inputSelected
                title: qsTr("键盘")

                SettingRow {
                    id: captureRow
                    label: qsTr("发送系统快捷键到被控端")

                    AuroraSettingChoice {
                        id: capture
                        objectName: "captureSystemKeysChoice"
                        Layout.alignment: Qt.AlignVCenter
                        Layout.preferredWidth: page.fieldWidth
                        onActiveFocusChanged: page.revealControl(capture)
                        Accessible.name: captureRow.label
                        enabled: !page.updating && selectedIndex >= 0
                        model: [qsTr("始终"), qsTr("仅全屏时"), qsTr("从不")]
                        selectedIndex: page.preferences === null ? -1
                            : page.captureModes.indexOf(page.preferences.captureSystemKeys || "always")
                        onSelectionRequested: function(index) { page.captureSystemKeysRequested(page.captureModes[index]) }
                    }
                }
                FieldNote {
                    objectName: "captureSystemKeysFeedback"
                    message: page.captureSystemKeysFeedback
                }
            }
        }
    }
}
