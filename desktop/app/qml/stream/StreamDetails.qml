// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Layouts 1.15
import "../common" as Aurora

Column {
    id: details
    property var session
    property bool connection: false
    readonly property var activeDisplay: {
        for (var i = 0; i < session.displays.length; ++i) {
            if (session.displays[i].id === session.activeDisplayId)
                return session.displays[i]
        }
        return null
    }
    readonly property var fields: {
        var metrics = session.connectionMetrics
        var display = activeDisplay
        var rows = connection ? [
            [qsTr("连接路径"), metrics.networkPath],
            [qsTr("画面分辨率"), metrics.resolution],
            [qsTr("接收帧率"), metrics.frameRate],
            [qsTr("接收码率"), metrics.bitrate],
            [qsTr("自适应目标"), metrics.adaptiveKbps > 0 ? (metrics.adaptiveKbps / 1000).toFixed(1) + " Mbps" : ""],
            [qsTr("网络丢帧"), metrics.networkLoss],
            [qsTr("视频编码"), metrics.codec],
            [qsTr("平均解码耗时"), metrics.decodeTime]
        ] : display ? [
            [qsTr("桌面分辨率"), display.resolution],
            [qsTr("刷新率"), display.refreshRate],
            [qsTr("系统缩放"), display.scale]
        ] : []
        return rows.filter(function(row) { return typeof row[1] === "string" && row[1].length > 0 })
    }
    readonly property bool hasHeader: connection ? !!session.connectionMetrics.latency || fields.length > 0 : activeDisplay !== null
    spacing: 7

    function focusInitial(reason) {
        for (var i = 0; i < displayOptions.count; ++i) {
            var button = displayOptions.itemAt(i).entry
            if (button.enabled && button.selected) {
                button.forceActiveFocus(reason)
                return true
            }
        }
        return false
    }

    Column {
        width: parent.width
        visible: !details.connection && details.session.compact
        spacing: 2

        Repeater {
            id: displayOptions
            model: parent.visible ? details.session.displays : []
            Item {
                readonly property alias entry: selectDisplay
                width: parent.width
                height: 32

                StreamButton {
                    id: selectDisplay
                    objectName: "displayOption:" + modelData.id
                    anchors.left: parent.left
                    anchors.right: closeOption.visible ? closeOption.left : parent.right
                    height: parent.height
                    text: modelData.name
                    selected: modelData.id === details.session.activeDisplayId
                    Accessible.selected: selected
                    enabled: selected || modelData.ready === true
                    rowStyle: true
                    cornerRadius: 5
                    font.pixelSize: 12
                    icon.source: Aurora.AuroraTheme.icon("monitor")
                    onClicked: if (!selected) details.session.displayRequested(modelData.id)
                }

                StreamButton {
                    id: closeOption
                    objectName: "closeOption:" + modelData.id
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    width: 24
                    height: 24
                    showLabel: false
                    cornerRadius: 5
                    visible: modelData.removable === true
                    enabled: modelData.removalPending !== true
                    text: qsTr("关闭 %1").arg(modelData.name)
                    hint: text
                    icon.source: Aurora.AuroraTheme.icon("x")
                    onClicked: details.session.removeDisplayRequested(modelData.id)
                }
            }
        }
    }

    Rectangle {
        visible: details.connection && details.hasHeader
        width: parent.width
        implicitHeight: Math.max(latency.implicitHeight, health.implicitHeight) + 20
        radius: 7
        color: Aurora.AuroraTheme.streamDetailsHeader

        Column {
            id: latency
            x: 11
            anchors.verticalCenter: parent.verticalCenter
            spacing: 2
            StreamText {
                text: qsTr("网络延迟")
                color: Aurora.AuroraTheme.muted
                font.pixelSize: 12
            }
            StreamText {
                text: details.session.connectionMetrics.latency || "—"
                font.pixelSize: 25
                font.weight: Aurora.AuroraTheme.emphasisWeight
            }
        }
        Row {
            id: health
            anchors.right: parent.right
            anchors.rightMargin: 11
            anchors.verticalCenter: parent.verticalCenter
            spacing: 4
            Aurora.AuroraGlyph {
                anchors.verticalCenter: parent.verticalCenter
                width: 14
                height: 14
                icon.source: Qt.resolvedUrl("icons/signal.svg")
                icon.color: details.session.statusColor
            }
            StreamText {
                text: details.session.statusText === qsTr("已连接") ? qsTr("良好") : details.session.statusText
                font.pixelSize: 12
                color: details.session.statusColor
            }
        }
    }

    RowLayout {
        x: 8
        width: parent.width - 16
        visible: !details.connection && !!details.activeDisplay
        height: 31
        spacing: 6
        Aurora.AuroraGlyph {
            Layout.preferredWidth: 15
            Layout.preferredHeight: 15
            icon.source: Aurora.AuroraTheme.icon("monitor")
            icon.color: details.session.statusColor
        }
        StreamText {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            wrapMode: Text.Wrap
            text: details.activeDisplay ? details.activeDisplay.name : ""
        }
        StreamText {
            text: details.activeDisplay ? details.activeDisplay.kind || "" : ""
            color: Aurora.AuroraTheme.muted
            font.pixelSize: 12
        }
    }

    Rectangle {
        x: 8
        width: parent.width - 16
        height: 1
        visible: !details.connection && details.hasHeader && details.fields.length > 0
        color: Aurora.AuroraTheme.divider
    }

    Column {
        x: details.connection ? 11 : 8
        width: parent.width - 2 * x
        visible: details.fields.length > 0
        spacing: details.connection ? 0 : 7
        Repeater {
            model: details.fields
            RowLayout {
                width: parent.width
                height: details.connection ? Math.max(24, implicitHeight + 6) : implicitHeight
                spacing: 8
                StreamText {
                    text: modelData[0]
                    font.pixelSize: 12
                    color: Aurora.AuroraTheme.muted
                }
                StreamText {
                    objectName: "metric:" + modelData[0]
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    wrapMode: Text.Wrap
                    horizontalAlignment: Text.AlignRight
                    text: modelData[1]
                    font.pixelSize: 12
                }
            }
        }
    }

    StreamText {
        x: 8
        width: parent.width - 16
        visible: details.fields.length === 0 && (details.connection ? !details.hasHeader : !details.activeDisplay)
        text: details.connection ? qsTr("暂无连接参数") : qsTr("暂无显示器详情")
        color: Aurora.AuroraTheme.muted
        font.pixelSize: 12
    }
}
