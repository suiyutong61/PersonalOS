import QtQuick
import QtQuick.Layouts
import POSE
import POSE.App 1.0

// 「关于」页：只说明 POSE 是什么、数据在哪。不写口号。
Item {
    id: root

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Text {
            text: "关于"
            color: Theme.ink
            font.pixelSize: 22
            font.weight: Font.DemiBold
        }
        Item { Layout.preferredHeight: 6 }
        Text {
            objectName: "aboutVersionText"
            text: "POSE " + Settings.appVersion + " · 本地优先的个人执行工具"
            color: Theme.inkSoft
            font.pixelSize: 13
        }
        Item { Layout.preferredHeight: 20 }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: aboutColumn.implicitHeight + 36
            radius: 14
            color: Theme.surface
            border.width: 1
            border.color: "#E7E1D5"

            ColumnLayout {
                id: aboutColumn
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.leftMargin: 20
                anchors.rightMargin: 20
                anchors.topMargin: 18
                spacing: 10

                Text {
                    Layout.fillWidth: true
                    text: "一张三日任务单，做完标上第几天\n另有目标文档、复盘和日历"
                    color: Theme.ink
                    font.pixelSize: 14
                    wrapMode: Text.Wrap
                    lineHeight: 1.25
                }
                Text {
                    Layout.fillWidth: true
                    text: "数据只存在这台电脑上，没有账号也不用同步\n配了模型，日报和反馈由 AI 写，没配模型就用清单写日报\n只有点「让 AI 过目」才会把目标全文发给模型\nAPI Key 只用来连模型，不会显示在界面上"
                    color: Theme.inkSoft
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                    lineHeight: 1.25
                }
            }
        }
        Item { Layout.fillHeight: true }
    }
}
