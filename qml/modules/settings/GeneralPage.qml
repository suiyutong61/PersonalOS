import QtQuick
import QtQuick.Layouts
import QtQuick.Dialogs
import POSE
import POSE.App 1.0

// 「通用设置」页：本机数据位置 + 打开数据文件夹 + 数据备份 / 导出（v0.20）。
// 不做主题、通知等 POSE 还没有的东西。
Item {
    id: root

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Text {
            text: "通用设置"
            color: Theme.ink
            font.pixelSize: 22
            font.weight: Font.DemiBold
        }
        Item { Layout.preferredHeight: 6 }
        Text {
            text: "数据只保存在这台电脑上"
            color: Theme.inkSoft
            font.pixelSize: 13
        }
        Item { Layout.preferredHeight: 18 }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: infoColumn.implicitHeight + 36
            radius: 14
            color: Theme.surface
            border.width: 1
            border.color: "#E7E1D5"

            ColumnLayout {
                id: infoColumn
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.leftMargin: 20
                anchors.rightMargin: 20
                anchors.topMargin: 18
                spacing: 14

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 4
                    Text { text: "任务数据库"; color: Theme.inkSoft; font.pixelSize: 12 }
                    Text {
                        Layout.fillWidth: true
                        text: Settings.dbPath
                        color: Theme.ink
                        font.pixelSize: 13
                        wrapMode: Text.WrapAnywhere
                    }
                }
                Rectangle { Layout.fillWidth: true; height: 1; color: Theme.line; opacity: 0.7 }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 4
                    Text { text: "设置文件（API Key 加密保存，不显示明文）"; color: Theme.inkSoft; font.pixelSize: 12 }
                    Text {
                        Layout.fillWidth: true
                        text: Settings.configPath
                        color: Theme.ink
                        font.pixelSize: 13
                        wrapMode: Text.WrapAnywhere
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    PoseButton {
                        text: "打开数据文件夹"
                        variant: "soft"
                        onClicked: Settings.openDataFolder()
                    }
                    PoseButton {
                        text: "打开配置文件"
                        variant: "soft"
                        onClicked: Settings.openConfigFile()
                    }
                    Item { Layout.fillWidth: true }
                }
            }
        }

        Item { Layout.preferredHeight: 16 }

        // v0.20（五.4）：数据备份 / 导出。
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: backupColumn.implicitHeight + 36
            radius: 14
            color: Theme.surface
            border.width: 1
            border.color: "#E7E1D5"

            ColumnLayout {
                id: backupColumn
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.leftMargin: 20
                anchors.rightMargin: 20
                anchors.topMargin: 18
                spacing: 10

                Text {
                    text: "数据备份与导出"
                    color: Theme.ink
                    font.pixelSize: 15
                    font.weight: Font.DemiBold
                }
                Text {
                    Layout.fillWidth: true
                    text: "备份是整份数据库文件（.db），用来恢复\n导出是能直接看的 JSON 文件\nAPI Key 不会进备份或导出"
                    color: Theme.inkSoft
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    PoseButton {
                        objectName: "backupDatabaseButton"
                        text: "备份数据库…"
                        variant: "soft"
                        onClicked: {
                            Settings.clearMessages()
                            backupDialog.open()
                        }
                    }
                    PoseButton {
                        objectName: "exportDataButton"
                        text: "导出全部数据（JSON）…"
                        variant: "soft"
                        onClicked: {
                            Settings.clearMessages()
                            exportDialog.open()
                        }
                    }
                    Item { Layout.fillWidth: true }
                }
                Text {
                    Layout.fillWidth: true
                    text: "恢复方法：先关掉 POSE，留好现在的 pose.db\n把备份文件改名成 pose.db 放回上面的文件夹"
                    color: Theme.inkFaint
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                }
                Text {
                    Layout.fillWidth: true
                    visible: Settings.error.length > 0
                    text: Settings.error
                    color: Theme.danger
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                }
                Text {
                    Layout.fillWidth: true
                    visible: Settings.notice.length > 0 && Settings.error.length === 0
                    text: Settings.notice
                    color: Theme.accent
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                }
            }
        }
        Item { Layout.fillHeight: true }
    }

    FileDialog {
        id: backupDialog
        title: "备份数据库"
        fileMode: FileDialog.SaveFile
        defaultSuffix: "db"
        nameFilters: ["POSE 数据库备份 (*.db)"]
        onAccepted: Settings.backupDatabase(selectedFile.toString())
        onRejected: Settings.clearMessages()
    }

    FileDialog {
        id: exportDialog
        title: "导出全部数据（JSON）"
        fileMode: FileDialog.SaveFile
        defaultSuffix: "json"
        nameFilters: ["JSON 文件 (*.json)"]
        onAccepted: Settings.exportDataJson(selectedFile.toString())
        onRejected: Settings.clearMessages()
    }
}
