import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import POSE
import POSE.App 1.0

// 应用外壳（组合根）：只负责背景、窗口与模块组装。
// 顶层 StackLayout 两页：0 = 主壳体（左侧 SideNav + 右侧工作区），1 = 设置整窗页。
// 主壳体右侧：PageHeader（固定标题/进度）→ [首页「下一个重要日子」] → StackLayout（任务/目标/成就/复盘/日历）→ 底栏时钟。
// 新增模块时在 SideNav.items 加一项，并在内容区加一个独立组件；不要把功能塞进 TaskModule。
// v0.21：左栏不再有「记忆」（A1，后端保留）；「目标」正下方新增「成就」（B1）；跨午夜 30s 检查（A2）。
ApplicationWindow {
    id: win

    width: 1120
    height: 720
    minimumWidth: 1000
    minimumHeight: 640
    visible: true
    title: "POSE"
    color: Theme.bgTop

    // 仅 --today 开发模拟时，让右下角日期与模拟的“今天”一致；普通启动为空串。
    readonly property string devDate: (typeof devClockDate !== "undefined") ? devClockDate : ""

    // 当前模块：tasks / goals / achievements / review / calendar / settings（设置=整窗页）。
    property string activeKey: "tasks"
    // v0.21（A2）：跨午夜检查——日期变了就刷新 Today（触发逾期结算）与 Goals（触发次日 0 点后归档）。
    property string _lastDay: Qt.formatDate(new Date(), "yyyy-MM-dd")

    function checkDayChanged() {
        if (win.devDate.length > 0)
            return // --today 模拟日：不跟真实日期走
        var now = Qt.formatDate(new Date(), "yyyy-MM-dd")
        if (now === win._lastDay)
            return
        win._lastDay = now
        Today.refreshIfDayChanged()
        Goals.refresh()
        ImportantDates.refresh()
        Achievements.refresh()
    }

    Timer {
        interval: 30000
        running: true
        repeat: true
        onTriggered: win.checkDayChanged()
    }

    Component.onCompleted: {
        if (typeof initialModule !== "undefined" && initialModule.length > 0)
            win.activeKey = initialModule
        // 仅开发/截图用：--ui-edit=<providerId> 直接进入某提供商的编辑态。
        if (typeof uiEditProvider !== "undefined" && uiEditProvider.length > 0)
            Settings.beginEdit(uiEditProvider)
        // 从复盘点「去设置」进入设置时，直接落在模型页；--ui-section 指定时以它为准（别把它盖回 models）。
        if (win.activeKey === "settings" && (typeof initialSection === "undefined" || initialSection.length === 0))
            settingsModule.section = "models"
        // 仅开发/截图用：--ui-achievement-view=1|2|3 直接进入成就子区。
        if (typeof uiAchievementView !== "undefined" && uiAchievementView > 0) {
            Achievements.refresh()
            achievementsModule.openView(uiAchievementView)
            if (typeof uiAchievementExpand !== "undefined" && uiAchievementExpand.length > 0)
                achievementsModule.expandedKey = uiAchievementExpand
        }
    }

    background: Rectangle {
        gradient: Gradient {
            GradientStop { position: 0.0; color: Theme.bgTop }
            GradientStop { position: 1.0; color: Theme.bgBottom }
        }
        Rectangle {
            width: 560
            height: 560
            radius: 280
            color: "#0A1F6B55"
            x: parent.width - 250
            y: -340
        }
        Rectangle {
            width: 340
            height: 340
            radius: 170
            color: "#071F6B55"
            x: -170
            y: parent.height - 180
        }
    }

    StackLayout {
        anchors.fill: parent
        currentIndex: win.activeKey === "settings" ? 1 : 0

        // ── 页 0：主壳体（导航 + 任务/目标/成就/复盘/日历） ─────────────────
        Item {
            id: shellPage

            RowLayout {
                anchors.fill: parent
                anchors.margins: 20
                spacing: 20

                // 模块一：左侧导航（数据驱动，可直接加模块项）；v0.21：无「记忆」，目标正下方=成就
                SideNav {
                    Layout.preferredWidth: Theme.sidebarWidth
                    Layout.fillHeight: true
                    activeKey: win.activeKey
                    items: [
                        { key: "tasks", glyph: "✓", label: "任务" },
                        { key: "goals", glyph: "◇", label: "目标" },
                        { key: "achievements", glyph: "★", label: "成就" },
                        { key: "review", glyph: "◎", label: "复盘" },
                        { key: "calendar", glyph: "▦", label: "日历" },
                        { key: "settings", glyph: "≡", label: "设置" }
                    ]
                    footerTitle: win.activeKey === "review" ? "复盘"
                                 : (win.activeKey === "calendar" ? "日历"
                                 : (win.activeKey === "goals" ? "目标"
                                 : (win.activeKey === "achievements" ? "成就" : "三日任务单")))
                    footerSubtitle: win.activeKey === "review" ? "三日日报"
                                    : (win.activeKey === "calendar" ? "重要时间节点"
                                    : (win.activeKey === "goals" ? "长期目标文档"
                                    : (win.activeKey === "achievements" ? "做过的事，都在这里" : "1st–3rd 标记")))
                    onItemClicked: function (key) {
                        if (key === "settings") {
                            settingsModule.section = "models"
                            Settings.refresh()
                        }
                        win.activeKey = key
                        if (key === "tasks")
                            taskModule.focusInput()
                        if (key === "calendar")
                            calendarModule.focusInput()
                        if (key === "achievements") {
                            Achievements.refresh()
                            achievementsModule.goHome()
                        }
                    }
                }

                // 右侧工作区：固定标题 + 模块内容 + 固定底栏
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 0

                    PageHeader {
                        Layout.fillWidth: true
                        Layout.preferredHeight: implicitHeight
                        title: win.activeKey === "review" ? "复盘"
                               : (win.activeKey === "calendar" ? "日历"
                               : (win.activeKey === "goals" ? "目标"
                               : (win.activeKey === "achievements" ? "成就" : "今天")))
                        dateLabel: Today.dateLabel
                        done: (win.activeKey === "calendar" || win.activeKey === "goals" || win.activeKey === "achievements") ? 0 : Today.done
                        total: (win.activeKey === "calendar" || win.activeKey === "goals" || win.activeKey === "achievements") ? 0 : Today.total
                        todayOrdinalText: (win.activeKey === "calendar" || win.activeKey === "goals" || win.activeKey === "achievements") ? "" : Today.todayOrdinalText
                        unitRangeLabel: Today.unitRangeLabel
                        metaText: win.activeKey === "calendar" ? "重要时间节点"
                                                                : (win.activeKey === "goals" ? "长期目标文档"
                                                                : (win.activeKey === "achievements" ? "完成的任务 · 达成的目标 · 我成为了"
                                                                                            : ("三日任务单 · " + Today.unitRangeLabel)))
                    }

                    Item { Layout.preferredHeight: 16 }

                    // 首页（仅「今天」页）：有未到的重要时间节点才显示；没有时 visible=false，完全不占位。
                    NextImportantBanner {
                        Layout.fillWidth: true
                        visible: win.activeKey === "tasks" && ImportantDates.hasNext
                        Layout.bottomMargin: visible ? 14 : 0
                    }

                    // 内容区：每个模块是独立组件，按 activeKey 切换（tasks=0 / review=1 / calendar=2 / goals=3 / achievements=4）。
                    StackLayout {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        currentIndex: win.activeKey === "review" ? 1
                                      : (win.activeKey === "calendar" ? 2
                                      : (win.activeKey === "goals" ? 3
                                      : (win.activeKey === "achievements" ? 4 : 0)))

                        TaskModule {
                            id: taskModule
                            objectName: "taskModule"
                            // v0.30：任务页「去结束本周期」→ 切到复盘页并打开统一结算确认卡。
                            onRequestEndCycle: {
                                win.activeKey = "review"
                                reviewModule.openEndCycleConfirm()
                            }
                            onOpenGoalsRequested: {
                                Goals.refresh()
                                win.activeKey = "goals"
                                if (Goals.documentCount === 1)
                                    goalModule.openDocument(Goals.documents[0].id)
                                else
                                    goalModule.goList()
                            }
                        }

                        ReviewModule {
                            id: reviewModule
                        }

                        CalendarModule {
                            id: calendarModule
                            objectName: "calendarModule"
                        }

                        GoalModule {
                            id: goalModule
                            objectName: "goalModule"
                        }

                        AchievementModule {
                            id: achievementsModule
                            objectName: "achievementModule"
                        }
                    }

                    Item { Layout.preferredHeight: 8 }

                    // 底部信息栏：固定的时钟不随列表滚动
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 42
                        spacing: 12

                        Text {
                            text: "仅保存在本机"
                            color: Theme.inkFaint
                            font.pixelSize: 11
                            Layout.alignment: Qt.AlignVCenter
                        }
                        Item { Layout.fillWidth: true }
                        SystemClock {
                            Layout.alignment: Qt.AlignVCenter
                            dateOverride: win.devDate
                        }
                    }
                }
            }
        }

        // ── 页 1：设置（整窗白底页，关闭回到任务） ─────────────────────
        SettingsModule {
            id: settingsModule
            onClosed: win.activeKey = "tasks"
        }
    }

    Shortcut {
        sequences: ["Ctrl+N"]
        onActivated: {
            if (win.activeKey === "tasks")
                taskModule.focusInput()
        }
    }
}
