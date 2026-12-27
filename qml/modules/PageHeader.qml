import QtQuick
import QtQuick.Layouts
import POSE

// 页面标题模块：今天/复盘/日历 + 副标题（三日任务单 / 重要时间节点）+ 日期 + 任务进度。
// 纯展示，不读写 Today；由 Main 把数据绑进来。固定在任务模块上方，不随列表滚走。
Item {
    id: root

    property string dateLabel: ""
    property string title: "今天"
    property int done: 0
    property int total: 0
    property string todayOrdinalText: ""
    property string unitRangeLabel: ""
    // 默认沿用旧行为；日历页由 Main 覆盖成「重要时间节点」。
    property string metaText: "三日任务单 · " + root.unitRangeLabel

    implicitHeight: 88

    RowLayout {
        anchors.fill: parent
        spacing: 16

        ColumnLayout {
            spacing: 8
            Layout.alignment: Qt.AlignBottom

            Text {
                text: root.title
                color: Theme.ink
                font.pixelSize: 40
                font.weight: Font.DemiBold
                font.letterSpacing: 0.5
            }

            RowLayout {
                spacing: 9

                Rectangle {
                    visible: root.todayOrdinalText.length > 0
                    Layout.preferredWidth: ordinalLabel.implicitWidth + 16
                    Layout.preferredHeight: 22
                    radius: 11
                    color: Theme.accentSoft
                    Text {
                        id: ordinalLabel
                        anchors.centerIn: parent
                        text: root.todayOrdinalText
                        color: Theme.accent
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                        font.letterSpacing: 0.5
                    }
                }
                Text {
                    visible: root.metaText.length > 0
                    text: root.metaText
                    color: Theme.inkSoft
                    font.pixelSize: 13
                    Layout.alignment: Qt.AlignVCenter
                }
            }
        }

        Item { Layout.fillWidth: true }

        ColumnLayout {
            spacing: 6
            Layout.alignment: Qt.AlignBottom

            Text {
                Layout.alignment: Qt.AlignRight
                text: root.dateLabel
                color: Theme.inkSoft
                font.pixelSize: 13
            }
            Text {
                Layout.alignment: Qt.AlignRight
                visible: root.total > 0
                text: "已完成 " + root.done + " / " + root.total
                color: Theme.inkSoft
                font.pixelSize: 13
            }
            Rectangle {
                Layout.alignment: Qt.AlignRight
                visible: root.total > 0
                width: 100
                height: 4
                radius: 2
                color: "#EAE6DC"
                Rectangle {
                    width: root.total > 0 ? Math.round(100 * root.done / root.total) : 0
                    height: 4
                    radius: 2
                    color: Theme.accent
                    Behavior on width { NumberAnimation { duration: 160 } }
                }
            }
        }
    }
}
