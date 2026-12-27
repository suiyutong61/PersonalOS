import QtQuick
import QtQuick.Layouts
import POSE
import POSE.App 1.0

// 一行任务：三日任务单中的一件（条数不限）。
// 当前项（第一件未完成）显示「下一步」与唯一的主按钮「做完了」；其它项可点圆圈完成。
// v0.30：未完成行行尾加「改」（行内改原句、保留已有目的句）/ ↑ / ↓ / 淡色「设为下一步」；
//        已完成行只保留撤销圆圈与完成标记，不显示改名/排序/删除按钮。
Item {
    id: root
    objectName: "taskRow"

    property int taskId: 0
    property string title: ""
    property bool done: false
    property bool isCurrent: false
    property bool showDivider: false
    property bool rowHovered: false
    property string tag: ""          // 完成标记："1st" / "2nd" / "3rd"（点击「做完了」时产生）
    property bool assistant: false   // v0.14：AI 助手生成的任务（行内小字标明「助手生成」）
    property string purpose: ""      // v0.21（B3）：AI 简化出的「目的」；非空时主文字显示它，原句留底
    // v0.30：仅截图开发用——创建后自动进入某条任务的行内编辑态（--ui-task-edit-id=<id>）。
    property int editStartId: 0
    property bool editingTitle: false
    property string editText: ""

    signal toggleRequested(int id)
    signal removeRequested(int id)
    signal revertPurposeRequested(int id)
    signal moveRequested(int id, int offset)
    signal promoteRequested(int id)

    // 行内改原句：Enter 保存（保留已有目的句）、Shift+Enter 换行、Esc 取消；空/超 120 字/失败保持编辑态。
    function beginTitleEdit() {
        if (root.done)
            return
        root.editText = root.title
        root.editingTitle = true
        Qt.callLater(function () { renameInput.forceActiveFocus(); renameInput.selectAll() })
    }
    function cancelTitleEdit() {
        root.editingTitle = false
        root.editText = ""
    }
    function saveTitleEdit() {
        var t = root.editText.trim()
        if (Today.renameTaskKeepPurpose(root.taskId, t)) {
            root.editingTitle = false
            root.editText = ""
        }
        // 失败（空 / 超 120 字 / 已完成 / 逾期等）保留编辑态；原因由 Today.error 在任务页错误提示区显示。
    }

    Component.onCompleted: {
        if (root.editStartId > 0 && root.editStartId === root.taskId && !root.done)
            beginTitleEdit()
    }

    // 标题可能因为 Shift+Enter 带换行：每多一行就把行高加上对应行高（单行时保持原高度不变）。
    readonly property real extraTitleHeight: titleText.lineCount > 1
                                                ? titleText.implicitHeight * (titleText.lineCount - 1) / titleText.lineCount
                                                : 0
    // v0.30：行内编辑框 + 保存/取消小按钮行比单行高，行高跟着长，避免被挤出边界。
    readonly property real editExtraHeight: root.editingTitle
                                                ? Math.max(0, renameInput.contentHeight + 12 - 24) + 38
                                                : 0
    // 「助手生成」小字多一行高度；当前项 + 两行标题时也留出空间，避免被压出边界。
    implicitHeight: Math.ceil((done ? 54 : (isCurrent ? 76 : 60)) + (assistant ? 16 : 0)
                              + (purpose.length > 0 ? 20 : 0) + extraTitleHeight + editExtraHeight)
    Layout.fillWidth: true
    Layout.preferredHeight: implicitHeight

    // 当前项淡淡的强调底色，其余保持白底。
    Rectangle {
        visible: root.isCurrent && !root.done
        anchors.fill: parent
        anchors.leftMargin: -8
        anchors.rightMargin: -8
        radius: Theme.radiusRow
        color: Theme.accentTint
    }

    // 行间分隔线（最后一行不画）。
    Rectangle {
        visible: root.showDivider
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: Theme.line
        opacity: 0.75
        z: 1
    }

    HoverHandler {
        id: rowHover
        onHoveredChanged: root.rowHovered = hovered
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 6
        anchors.rightMargin: 2
        spacing: 12

        // 完成 / 未完成：点一下切换。已完成的行点它可恢复。
        Item {
            Layout.preferredWidth: 28
            Layout.preferredHeight: 28
            Layout.alignment: Qt.AlignVCenter

            Rectangle {
                anchors.centerIn: parent
                width: 24
                height: 24
                radius: 12
                // 0 透明用 accent 自己的 RGB（#001F6B55），避免 done 切换动画中途闪灰。
                color: root.done ? Theme.accent : "#001F6B55"
                border.width: root.done ? 0 : 1.5
                border.color: (root.rowHovered || root.isCurrent) ? Theme.accent : "#C9C5B9"
                Behavior on color { ColorAnimation { duration: 120 } }
                Behavior on border.color { ColorAnimation { duration: 120 } }

                Text {
                    visible: root.done
                    anchors.centerIn: parent
                    anchors.verticalCenterOffset: -1
                    text: "✓"
                    color: "#FFFFFF"
                    font.pixelSize: 14
                    font.weight: Font.Bold
                }
            }

            MouseArea {
                objectName: "taskToggleArea"
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: root.toggleRequested(root.taskId)
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            spacing: 3

            Text {
                visible: root.isCurrent && !root.done
                text: "下一步"
                color: Theme.accent
                font.pixelSize: 11
                font.weight: Font.DemiBold
                font.letterSpacing: 1.2
            }

            // 编辑原句时：上方小字显示当前目的句供对照（主文字 taskRowTitle 在非编辑态保持单一来源）。
            Text {
                visible: root.purpose.length > 0 && root.editingTitle
                Layout.fillWidth: true
                text: "目的句：" + root.purpose
                textFormat: Text.PlainText
                color: Theme.inkSoft
                font.pixelSize: 13
                wrapMode: Text.Wrap
            }

            // 主文字：有目的句显示目的句，否则显示原句。
            Text {
                id: titleText
                objectName: "taskRowTitle"
                visible: !root.editingTitle
                Layout.fillWidth: true
                text: root.purpose.length > 0 ? root.purpose : root.title
                // 任务标题是纯文本：用户可能输入 <b>、<script>、<img> 等；自动富文本会把标签吃成样式/隐藏内容。
                textFormat: Text.PlainText
                color: root.done ? Theme.inkFaint : Theme.ink
                // 任务正文：普通项 16→18、当前项 18→20，约 +10%。
                font.pixelSize: root.isCurrent && !root.done ? 20 : 18
                font.weight: root.done ? Font.Normal : (root.isCurrent ? Font.DemiBold : Font.Medium)
                font.strikeout: root.done
                wrapMode: Text.Wrap
                opacity: root.done ? 0.78 : 1
            }

            // v0.30：行内改原句（只改原句 title；已有目的句保留不动）。
            Rectangle {
                visible: root.editingTitle
                Layout.fillWidth: true
                Layout.preferredHeight: Math.max(34, renameInput.contentHeight + 12)
                radius: 9
                color: Theme.surface
                border.width: 1
                border.color: Theme.accent

                TextEdit {
                    id: renameInput
                    objectName: "taskRenameInput"
                    x: 8
                    y: 5
                    width: parent.width - 16
                    height: Math.max(24, contentHeight)
                    visible: root.editingTitle
                    enabled: !Today.settling
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.Wrap
                    selectByMouse: true
                    font.pixelSize: 16
                    color: Theme.ink
                    selectionColor: Theme.accentSoft
                    selectedTextColor: Theme.ink
                    text: root.editText
                    onTextChanged: {
                        if (!root.editingTitle)
                            return
                        if (text.length > 120) {
                            root.editText = text.slice(0, 120)
                            return
                        }
                        if (root.editText !== text)
                            root.editText = text
                    }
                    Keys.onPressed: function (event) {
                        if (event.key === Qt.Key_Escape) {
                            event.accepted = true
                            root.cancelTitleEdit()
                            return
                        }
                        if (event.key !== Qt.Key_Return && event.key !== Qt.Key_Enter)
                            return
                        if (renameInput.inputMethodComposing || renameInput.preeditText.length > 0) {
                            event.accepted = true
                            Qt.inputMethod.commit()
                            return
                        }
                        if (event.modifiers & Qt.ShiftModifier) {
                            event.accepted = false
                        } else {
                            event.accepted = true
                            root.saveTitleEdit()
                        }
                    }
                }
            }

            // 行内编辑操作行：除快捷键外给出可见的保存/取消按钮与提示。
            RowLayout {
                visible: root.editingTitle
                Layout.fillWidth: true
                spacing: 8

                PoseButton {
                    objectName: "taskRenameSaveButton"
                    text: "保存"
                    variant: "primary"
                    enabled: !Today.settling
                    onClicked: root.saveTitleEdit()
                }
                PoseButton {
                    objectName: "taskRenameCancelButton"
                    text: "取消"
                    variant: "soft"
                    onClicked: root.cancelTitleEdit()
                }
                Item { Layout.fillWidth: true }
                Text {
                    text: "Enter 保存 · Shift+Enter 换行 · Esc 取消"
                    color: Theme.inkFaint
                    font.pixelSize: 11
                }
            }

            // v0.21（B3）：主文字显示目的句时，下面留原句 + 「撤销总结」恢复原句；编辑原句期间由输入框代替原句行。
            RowLayout {
                visible: root.purpose.length > 0 && !root.editingTitle
                Layout.fillWidth: true
                spacing: 8
                Text {
                    Layout.fillWidth: true
                    text: "原句：" + root.title
                    textFormat: Text.PlainText
                    color: Theme.inkFaint
                    font.pixelSize: 11
                    elide: Text.ElideRight
                }
                Text {
                    objectName: "taskPurposeRevert"
                    text: "撤销总结"
                    color: Theme.accent
                    font.pixelSize: 11
                    font.weight: Font.Medium
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.revertPurposeRequested(root.taskId)
                    }
                }
            }

            // v0.14：AI 助手生成的任务用浅灰小字标明来源；手写任务没有这一行。
            Text {
                visible: root.assistant
                text: "助手生成"
                textFormat: Text.PlainText
                color: Theme.inkFaint
                font.pixelSize: 11
            }
        }

        // 小字完成标记：完成日在三日单元中的位置。
        // 只在点过「做完了」的项上出现；撤销完成后消失。
        Rectangle {
            visible: root.done && root.tag.length > 0
            Layout.preferredWidth: tagLabel.implicitWidth + 14
            Layout.preferredHeight: 22
            Layout.alignment: Qt.AlignVCenter
            radius: 11
            color: Theme.accentSoft

            Text {
                id: tagLabel
                anchors.centerIn: parent
                text: root.tag
                color: Theme.accent
                font.pixelSize: 11
                font.weight: Font.DemiBold
                font.letterSpacing: 0.4
            }
        }

        // v0.30：设为下一步（仅非当前未完成项；淡色小字）。
        Text {
            objectName: "taskPromoteButton"
            visible: !root.done && !root.isCurrent && !root.editingTitle
            text: "设为下一步"
            color: promoteMouse.containsMouse ? Theme.accent : Theme.inkSoft
            font.pixelSize: 11
            font.weight: Font.Medium
            Layout.alignment: Qt.AlignVCenter
            MouseArea {
                id: promoteMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: root.promoteRequested(root.taskId)
            }
        }

        // v0.30：行尾小按钮 改 / ↑ / ↓（26×26 热区，淡灰；悬停提亮）。
        Rectangle {
            objectName: "taskRenameButton"
            visible: !root.done && !root.editingTitle
            Layout.preferredWidth: 26
            Layout.preferredHeight: 26
            Layout.alignment: Qt.AlignVCenter
            radius: 8
            color: renameMouse.containsMouse ? "#F0EDE4" : "#00F0EDE4"
            Behavior on color { ColorAnimation { duration: 90 } }
            Text {
                anchors.centerIn: parent
                text: "改"
                color: renameMouse.containsMouse ? Theme.ink : Theme.inkSoft
                font.pixelSize: 11
                font.weight: Font.Medium
            }
            MouseArea {
                id: renameMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: root.beginTitleEdit()
            }
        }

        Rectangle {
            objectName: "taskMoveUpButton"
            visible: !root.done && !root.editingTitle
            Layout.preferredWidth: 26
            Layout.preferredHeight: 26
            Layout.alignment: Qt.AlignVCenter
            radius: 8
            color: upMouse.containsMouse ? "#F0EDE4" : "#00F0EDE4"
            Behavior on color { ColorAnimation { duration: 90 } }
            Text {
                anchors.centerIn: parent
                text: "↑"
                color: upMouse.containsMouse ? Theme.ink : Theme.inkSoft
                font.pixelSize: 13
                font.weight: Font.Medium
            }
            MouseArea {
                id: upMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: root.moveRequested(root.taskId, -1)
            }
        }

        Rectangle {
            objectName: "taskMoveDownButton"
            visible: !root.done && !root.editingTitle
            Layout.preferredWidth: 26
            Layout.preferredHeight: 26
            Layout.alignment: Qt.AlignVCenter
            radius: 8
            color: downMouse.containsMouse ? "#F0EDE4" : "#00F0EDE4"
            Behavior on color { ColorAnimation { duration: 90 } }
            Text {
                anchors.centerIn: parent
                text: "↓"
                color: downMouse.containsMouse ? Theme.ink : Theme.inkSoft
                font.pixelSize: 13
                font.weight: Font.Medium
            }
            MouseArea {
                id: downMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: root.moveRequested(root.taskId, 1)
            }
        }

        // 移除（v0.26 用户口径）：已完成的任务不能删除 → 已完成行不显示 ×（后端 removeTask 也拒绝删已完成）；
        // 想删已完成任务需先点左侧 ✓ 撤销完成，未完成行才出现 ×（点一下直接删）。
        Rectangle {
            objectName: "taskRemoveButton"
            visible: !root.done && !root.editingTitle
            Layout.preferredWidth: 26
            Layout.preferredHeight: 26
            Layout.alignment: Qt.AlignVCenter
            radius: 13
            opacity: (root.rowHovered || removeMouse.containsMouse) ? 1.0 : 0.42
            color: removeMouse.containsMouse ? "#F4E6E1" : "#00F4E6E1"
            Behavior on color { ColorAnimation { duration: 90 } }
            Behavior on opacity { NumberAnimation { duration: 90 } }

            Text {
                anchors.centerIn: parent
                text: "×"
                color: removeMouse.containsMouse ? Theme.danger : Theme.inkFaint
                font.pixelSize: 19
                font.weight: Font.Normal
            }

            MouseArea {
                id: removeMouse
                objectName: "taskRemoveArea"
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: root.removeRequested(root.taskId)
            }
        }

        PoseButton {
            visible: root.isCurrent && !root.done && !root.editingTitle
            text: "做完了"
            variant: "primary"
            Layout.alignment: Qt.AlignVCenter
            onClicked: root.toggleRequested(root.taskId)
        }
    }
}
