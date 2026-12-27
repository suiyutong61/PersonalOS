import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import POSE
import POSE.App 1.0

// v0.21（B1）：成就模块（只读）。
// 主页：三个大按钮 + 总数；点子按钮进子区，左上「返回」。
//  - 完成的任务：已结算的三天周期标签（起止日期 + 数量）→ 展开日志（归档任务清单 + 日报原文）
//  - 达成的目标：标题 + 验收时间 → 展开目标正文全文
//  - 我成为了：长远目标 / 待定占位
Item {
    id: root
    objectName: "achievementModule"

    property int view: 0            // 0 主页 / 1 完成的任务 / 2 达成的目标 / 3 我成为了
    property string expandedKey: ""
    property int expandedGoalId: 0

    function goHome() {
        root.view = 0
        root.expandedKey = ""
        root.expandedGoalId = 0
    }
    function openView(v) {
        if (v === 3)
            return // v0.25：「我成为了」内容还没定，先置灰不可进入空占位页
        root.view = v
        root.expandedKey = ""
        root.expandedGoalId = 0
    }

    Component.onCompleted: Achievements.refresh()

    // 极轻的卡片阴影
    Rectangle {
        anchors.fill: card
        anchors.topMargin: 5
        radius: Theme.radiusCard
        color: "#13000000"
    }

    Rectangle {
        id: card
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 8
        radius: Theme.radiusCard
        color: Theme.surface
        border.width: 1
        border.color: "#EEE9DF"

        // ─────────────────────────── 主页：三个大按钮 ───────────────────────────
        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 28
            spacing: 14
            visible: root.view === 0

            Text {
                text: "做过的事，都记在这里"
                color: Theme.inkSoft
                font.pixelSize: 14
            }
            Item { Layout.preferredHeight: 4 }

            Repeater {
                model: [
                    { key: 1, title: "完成的任务", countText: "完成的任务 " + Achievements.completedTaskCount + " 个", hint: "只算已结算周期：做了哪些、日报怎么说", badge: "✓", badgeSize: 21, obj: "achievementTasksButton" },
                    { key: 2, title: "达成的目标", countText: "完成的阶段目标 " + Achievements.achievedGoalCount + " 个", hint: "验收时间 + 目标原文", badge: "◇", badgeSize: 27, obj: "achievementGoalsButton" },
                    { key: 3, title: "我成为了", countText: "未开放", hint: "长远目标 · 内容还在想，先不开放", badge: "★", badgeSize: 23, obj: "achievementFutureButton" }
                ]
                delegate: Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 104
                    Layout.minimumHeight: 72
                    Layout.maximumHeight: 132
                    Layout.fillHeight: true
                    radius: 16
                    color: modelData.key === 3 ? "#F7F5F0" : (mouse.containsMouse ? Theme.accentTint : "#FBF9F4")
                    border.width: 1
                    border.color: (modelData.key !== 3 && mouse.containsMouse) ? Theme.accent : Theme.line

                    // 不用 RowLayout：Qt 6.11 里 RowLayout 嵌在 Repeater delegate 里时会把
                    // 「图标 / 文本列 / 箭头」三块摆歪（第二、三行文字右移、箭头不对齐）；
                    // 改成显式锚点，三行文字起点与箭头位置完全一致，随窗口高度伸缩不变形。
                    Rectangle {
                        id: badgeCircle
                        x: 22
                        anchors.verticalCenter: parent.verticalCenter
                        width: 52
                        height: 52
                        radius: 26
                        color: modelData.key === 3 ? "#ECEAE3" : Theme.accentSoft
                        Text {
                            anchors.centerIn: parent
                            text: modelData.badge
                            color: modelData.key === 3 ? Theme.inkFaint : Theme.accent
                            font.pixelSize: modelData.badgeSize
                            font.weight: Font.DemiBold
                        }
                    }
                    Column {
                        id: homeText
                        objectName: "achievementRowText"
                        anchors.left: badgeCircle.right
                        anchors.leftMargin: 18
                        anchors.right: arrowGlyph.left
                        anchors.rightMargin: 16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 4
                        Text {
                            width: homeText.width
                            text: modelData.title
                            color: Theme.ink
                            font.pixelSize: 21
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                        }
                        Text {
                            width: homeText.width
                            text: modelData.countText
                            color: Theme.accent
                            font.pixelSize: 14
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                        }
                        Text {
                            width: homeText.width
                            text: modelData.hint
                            color: Theme.inkFaint
                            font.pixelSize: 12
                            elide: Text.ElideRight
                        }
                    }
                    Text {
                        id: arrowGlyph
                        objectName: "achievementRowArrow"
                        anchors.right: parent.right
                        anchors.rightMargin: 22
                        anchors.verticalCenter: parent.verticalCenter
                        text: "→"
                        color: Theme.accent
                        font.pixelSize: 22
                    }
                    MouseArea {
                        id: mouse
                        objectName: modelData.obj
                        anchors.fill: parent
                        hoverEnabled: modelData.key !== 3
                        enabled: modelData.key !== 3
                        cursorShape: modelData.key === 3 ? Qt.ArrowCursor : Qt.PointingHandCursor
                        onClicked: root.openView(modelData.key)
                    }
                }
            }
            Item { Layout.fillHeight: true }
            Text {
                text: "只看不改，数据来自已结束的周期和你标过的目标"
                color: Theme.inkFaint
                font.pixelSize: 12
            }
        }

        // ─────────────────────────── 子区顶部：返回 + 标题 ───────────────────────────
        RowLayout {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.leftMargin: 24
            anchors.rightMargin: 24
            anchors.topMargin: 20
            spacing: 10
            visible: root.view !== 0

            PoseButton {
                objectName: "achievementBackButton"
                text: "← 返回"
                variant: "text"
                onClicked: root.goHome()
            }
            Text {
                text: root.view === 1 ? "完成的任务" : (root.view === 2 ? "达成的目标" : "我成为了")
                color: Theme.ink
                font.pixelSize: 19
                font.weight: Font.DemiBold
            }
            Item { Layout.fillWidth: true }
            Text {
                visible: root.view === 1
                text: "按三天周期 · 只统计已结算且有完成的周期 · 当前周期不统计"
                color: Theme.inkFaint
                font.pixelSize: 12
            }
            Text {
                visible: root.view === 2
                text: Achievements.achievedGoalCount + " 个阶段目标"
                color: Theme.inkFaint
                font.pixelSize: 12
            }
        }

        // ─────────────────────────── 子区一：完成的任务（周期标签 → 日志） ───────────────────────────
        Flickable {
            id: cyclesFlick
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.topMargin: 68
            anchors.bottom: parent.bottom
            anchors.leftMargin: 24
            anchors.rightMargin: 24
            anchors.bottomMargin: 16
            visible: root.view === 1
            clip: true
            contentWidth: width
            contentHeight: cyclesCol.implicitHeight
            boundsBehavior: Flickable.StopAtBounds

            Column {
                id: cyclesCol
                width: parent.width
                spacing: 10

                Text {
                    width: parent.width
                    visible: Achievements.cycles.length === 0
                    text: "还没有已结束的周期，结束这一轮后会出现在这里\n正在进行的这一轮不算"
                    color: Theme.inkFaint
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                    topPadding: 18
                }

                Repeater {
                    model: Achievements.cycles
                    delegate: Column {
                        id: cycItem
                        property var cyc: modelData
                        property bool open: root.expandedKey === cyc.key
                        width: cyclesCol.width
                        spacing: 0

                        Rectangle {
                            width: parent.width
                            height: 64
                            radius: 12
                            color: parent.open ? Theme.accentTint : "#FBF9F4"
                            border.width: 1
                            border.color: parent.open ? Theme.accent : Theme.line

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 16
                                anchors.rightMargin: 14
                                spacing: 10

                                Text {
                                    text: cycItem.open ? "▾" : "▸"
                                    color: Theme.accent
                                    font.pixelSize: 14
                                }
                                Text {
                                    text: cycItem.cyc.rangeLabel
                                    color: Theme.ink
                                    font.pixelSize: 16
                                    font.weight: Font.DemiBold
                                }
                                Item { Layout.fillWidth: true }
                                Text {
                                    text: (cycItem.cyc.totalCount || 0) + " 条 · 完成 " + (cycItem.cyc.doneCount || 0)
                                    color: Theme.inkSoft
                                    font.pixelSize: 13
                                }
                            }
                            MouseArea {
                                objectName: "achievementCycleTag"
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.expandedKey = (root.expandedKey === cycItem.cyc.key ? "" : cycItem.cyc.key)
                            }
                        }

                        Rectangle {
                            visible: parent.open
                            width: parent.width
                            height: visible ? detailCol.implicitHeight + 24 : 0
                            radius: 12
                            color: "#FDFCF8"
                            border.width: 1
                            border.color: Theme.lineSoft
                            clip: true

                            Column {
                                id: detailCol
                                x: 16
                                y: 12
                                width: parent.width - 32
                                spacing: 7

                                Repeater {
                                    model: cycItem.cyc.tasks || []
                                    delegate: Row {
                                        width: detailCol.width
                                        spacing: 8
                                        Text {
                                            text: modelData.done ? "✓" : "○"
                                            color: modelData.done ? Theme.accent : Theme.inkFaint
                                            font.pixelSize: 13
                                            font.weight: Font.DemiBold
                                            width: 18
                                        }
                                        Text {
                                            text: (modelData.displayTitle || modelData.title)
                                                  + ((modelData.purpose || "").length > 0 ? "\n原句：" + modelData.title : "")
                                            textFormat: Text.PlainText
                                            color: modelData.done ? Theme.inkSoft : Theme.ink
                                            font.pixelSize: 13
                                            font.strikeout: modelData.done
                                            wrapMode: Text.Wrap
                                            width: detailCol.width - 18 - 8 - 46 - 6 - 62
                                        }
                                        Text {
                                            visible: (modelData.tag || "").length > 0
                                            text: modelData.tag || ""
                                            color: Theme.inkFaint
                                            font.pixelSize: 11
                                            width: 40
                                        }
                                        Text {
                                            visible: modelData.assistant === true
                                            text: "助手生成"
                                            color: Theme.inkFaint
                                            font.pixelSize: 11
                                        }
                                    }
                                }

                                Rectangle {
                                    width: parent.width
                                    height: 1
                                    color: Theme.lineSoft
                                    visible: (cycItem.cyc.report || "").length > 0
                                }
                                Text {
                                    text: "日报"
                                    color: Theme.inkSoft
                                    font.pixelSize: 12
                                    font.weight: Font.DemiBold
                                }
                                Text {
                                    width: parent.width
                                    text: (cycItem.cyc.report || "").length > 0
                                          ? cycItem.cyc.report
                                          : "这个周期没有日报"
                                    color: (cycItem.cyc.report || "").length > 0 ? Theme.ink : Theme.inkFaint
                                    font.pixelSize: 13
                                    lineHeight: 1.45
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }
                            }
                        }
                    }
                }
            }
        }

        // ─────────────────────────── 子区二：达成的目标（标题 + 验收时间 → 原文） ───────────────────────────
        Flickable {
            id: goalsFlick
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.topMargin: 68
            anchors.bottom: parent.bottom
            anchors.leftMargin: 24
            anchors.rightMargin: 24
            anchors.bottomMargin: 16
            visible: root.view === 2
            clip: true
            contentWidth: width
            contentHeight: goalsCol.implicitHeight
            boundsBehavior: Flickable.StopAtBounds

            Column {
                id: goalsCol
                width: parent.width
                spacing: 10

                Text {
                    width: parent.width
                    visible: Achievements.completedGoals.length === 0
                    text: "还没有达成的目标，在「目标」里点「标记本阶段已完成」后会出现在这里"
                    color: Theme.inkFaint
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                    topPadding: 18
                }

                Repeater {
                    model: Achievements.completedGoals
                    delegate: Column {
                        id: goalItem
                        property var goal: modelData
                        property bool open: root.expandedGoalId === goal.id
                        width: goalsCol.width
                        spacing: 0

                        Rectangle {
                            width: parent.width
                            height: 64
                            radius: 12
                            color: parent.open ? Theme.accentTint : "#FBF9F4"
                            border.width: 1
                            border.color: parent.open ? Theme.accent : Theme.line

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 16
                                anchors.rightMargin: 14
                                spacing: 10
                                Text {
                                    text: goalItem.open ? "▾" : "▸"
                                    color: Theme.accent
                                    font.pixelSize: 14
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2
                                    Text {
                                        Layout.fillWidth: true
                                        text: goalItem.goal.title
                                        color: Theme.ink
                                        font.pixelSize: 15
                                        font.weight: Font.DemiBold
                                        elide: Text.ElideRight
                                    }
                                    Text {
                                        text: "验收时间：" + goalItem.goal.completedLabel
                                        color: Theme.inkSoft
                                        font.pixelSize: 12
                                    }
                                }
                            }
                            MouseArea {
                                objectName: "achievementGoalTag"
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.expandedGoalId = (root.expandedGoalId === goalItem.goal.id ? 0 : goalItem.goal.id)
                            }
                        }

                        Rectangle {
                            visible: parent.open
                            width: parent.width
                            height: visible ? goalContent.implicitHeight + 28 : 0
                            radius: 12
                            color: "#FDFCF8"
                            border.width: 1
                            border.color: Theme.lineSoft
                            clip: true

                            Text {
                                id: goalContent
                                x: 18
                                y: 14
                                width: parent.width - 36
                                text: goalItem.goal.content
                                color: Theme.ink
                                font.pixelSize: 13
                                lineHeight: 1.5
                                wrapMode: Text.Wrap
                                textFormat: Text.PlainText
                            }
                        }
                    }
                }
            }
        }

        // ─────────────────────────── 子区三：我成为了（待定占位） ───────────────────────────
        ColumnLayout {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.topMargin: 84
            anchors.leftMargin: 28
            anchors.rightMargin: 28
            visible: root.view === 3
            spacing: 10
            Text {
                text: "「我成为了」还在待定"
                color: Theme.ink
                font.pixelSize: 17
                font.weight: Font.DemiBold
            }
            Text {
                Layout.fillWidth: true
                text: "长远目标 / 我成为了\n这一块还没想好怎么做，先放在这里"
                color: Theme.inkSoft
                font.pixelSize: 13
                lineHeight: 1.5
                wrapMode: Text.Wrap
            }
        }
    }
}
