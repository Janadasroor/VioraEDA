/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: root
    implicitWidth: 400
    implicitHeight: 600
    color: (typeof geminiBridge !== "undefined" && geminiBridge) ? geminiBridge.backgroundColor : "#141417"

    // Top Navigation/Header
    PanelHeader {
        id: header
        anchors.top: parent.top
        z: 10
        onShowDashboardRequested: dashboard.visible = !dashboard.visible
        onRequestInputFocus: composer.forceFocus()
    }

    // Main Chat History
    ListView {
        id: chatListView
        width: parent.width
        anchors.top: header.bottom
        anchors.bottom: composer.top
        anchors.topMargin: 4
        anchors.bottomMargin: 4
        spacing: 8
        clip: true
        
        model: (typeof geminiBridge !== "undefined" && geminiBridge && geminiBridge.messages) ? geminiBridge.messages : []
        
        delegate: ChatCard {
            width: chatListView.width
            onShowDashboardRequested: dashboard.visible = true
        }
        
        // Auto-scroll to bottom on new items or content updates
        onCountChanged: {
            if (count > 0) {
                Qt.callLater(positionViewAtEnd)
            }
        }
        
        onContentHeightChanged: {
            // Keep at bottom if we were already at or very near the bottom
            // This threshold (100px) allows for small gaps but keeps autoscroll active
            var threshold = 100
            if (contentHeight > height && (contentY + height >= contentHeight - threshold)) {
                Qt.callLater(positionViewAtEnd)
            }
        }

        ScrollBar.vertical: ScrollBar {
            policy: ScrollBar.AsNeeded
            active: true
        }

        // Global Zoom (Ctrl + Wheel)
        WheelHandler {
            acceptedModifiers: Qt.ControlModifier
            onWheel: (event) => {
                if (event.angleDelta.y > 0) {
                    if (typeof geminiBridge !== "undefined" && geminiBridge) geminiBridge.zoomIn()
                } else {
                    if (typeof geminiBridge !== "undefined" && geminiBridge) geminiBridge.zoomOut()
                }
            }
        }
    }

    // Floating Composer (as designed in Composer.qml)
    Composer {
        id: composer
        onSendMessage: (msg) => {
            if (typeof geminiBridge !== "undefined" && geminiBridge) geminiBridge.sendMessage(msg)
        }
        onStopRun: {
            if (typeof geminiBridge !== "undefined" && geminiBridge) geminiBridge.stopRun()
        }
    }

    // Tool Activity Dashboard (Overlay)
    ToolDashboard {
        id: dashboard
        z: 20
        anchors.fill: parent
        anchors.margins: 20
        visible: false
    }
}
