import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import POSE
import POSE.App 1.0

// 「模型」设置页：提供商列表 + 新增入口。版式参照截图：
// 标题「模型」+ 一行说明；下面是圆角描边的提供商卡片；底部是虚线风格的「＋ 添加模型提供商」。
Item {
    id: root

    function scrollToBottom() {
        flick.contentY = Math.max(0, flick.contentHeight - flick.height)
    }

    Connections {
        target: Settings
        function onEditingChanged() {
            if (Settings.editingId === "__new__" || Settings.editingId.length > 0)
                scrollTimer.restart()
        }
    }
    Timer {
        id: scrollTimer
        interval: 90
        repeat: false
        onTriggered: root.scrollToBottom()
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Text {
            text: "模型"
            color: Theme.ink
            font.pixelSize: 22
            font.weight: Font.DemiBold
        }
        Item { Layout.preferredHeight: 6 }
        Text {
            text: "填上模型平台申请的 API Key 就能用\n这里只读 POSE 自己的配置，不读其它软件的登录状态"
            color: Theme.inkSoft
            font.pixelSize: 13
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
        Text {
            visible: Settings.notice.length > 0
            Layout.topMargin: 10
            Layout.fillWidth: true
            text: Settings.notice
            color: Theme.accent
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }
        Text {
            visible: Settings.storageError.length > 0
            Layout.topMargin: 8
            Layout.fillWidth: true
            text: Settings.storageError
            color: Theme.danger
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }

        Item { Layout.preferredHeight: 16 }

        Flickable {
            id: flick
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: width
            contentHeight: Math.max(height, listColumn.implicitHeight + 8)
            boundsBehavior: Flickable.StopAtBounds
            flickableDirection: Flickable.VerticalFlick
            interactive: contentHeight > height

            ScrollBar.vertical: ScrollBar {
                policy: flick.contentHeight > flick.height ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                width: 8
            }

            ColumnLayout {
                id: listColumn
                width: Math.max(200, flick.width - 18)
                spacing: 12

                Repeater {
                    model: Settings.providers
                    delegate: ProviderCard {
                        Layout.fillWidth: true
                        provider: modelData
                        editing: Settings.editingId === modelData.id
                    }
                }

                // 新增中的卡片
                ProviderCard {
                    visible: Settings.editingId === "__new__"
                    Layout.fillWidth: true
                    isNew: true
                    editing: Settings.editingId === "__new__"
                    provider: ({ "builtin": false })
                }

                // ＋ 添加模型提供商（新增中时隐藏）
                Rectangle {
                    id: addButton
                    visible: Settings.editingId !== "__new__"
                    Layout.fillWidth: true
                    implicitHeight: 58
                    radius: 14
                    // 同 PoseButton：0 透明要带 accentTint 的 RGB，避免 hover 动画闪深灰。
                    color: addMouse.containsMouse ? Theme.accentTint : "#00F2F7F4"
                    border.width: 1
                    border.color: addMouse.containsMouse ? Qt.alpha(Theme.accent, 0.5) : "#D6CFC0"
                    Behavior on color { ColorAnimation { duration: 100 } }
                    Behavior on border.color { ColorAnimation { duration: 100 } }

                    Row {
                        anchors.centerIn: parent
                        spacing: 8
                        Text {
                            text: "＋"
                            color: addMouse.containsMouse ? Theme.accent : Theme.inkSoft
                            font.pixelSize: 16
                            font.weight: Font.DemiBold
                        }
                        Text {
                            text: "添加模型提供商"
                            color: addMouse.containsMouse ? Theme.accent : Theme.inkSoft
                            font.pixelSize: 14
                            font.weight: Font.Medium
                        }
                    }

                    MouseArea {
                        id: addMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: Settings.beginAdd()
                    }
                }
                Item { Layout.preferredHeight: 8 }
            }
        }
    }
}
