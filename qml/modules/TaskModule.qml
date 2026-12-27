import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import POSE
import POSE.App 1.0

// 「任务」模块：一张自适应高度的卡片。
//  - 上面是可滚动列表（只有这里在滚；滚动条贴在模块右侧，不贴窗口最右）；
//  - 下面是固定的输入栏（不随列表滚走）；
//  - 数据与操作走 Today 视图模型；标题 / 侧栏 / 时钟都在模块外，不跟着滚。
// 以后新增的模块（日历、复盘、资料…）也照这个方式各自成为独立组件，由 Main 组装。
Item {
    id: root

    signal openGoalsRequested()
    // v0.30：任务页「去结束本周期」按钮 → 主界面切到复盘页并打开确认卡。
    signal requestEndCycle()

    property string draft: ""
    // v0.24：快捷 AI 建议的同意门与逐条勾选（按 quickSerial 批次初始化，新批次默认全选、先过同意门）。
    property var quickChecked: ({})
    property bool quickGateOpen: true
    property int _lastQuickSerial: -1

    function quickSelectedCount() {
        var arr = Goals.quickSuggestions || []
        var c = 0
        for (var i = 0; i < arr.length; ++i) {
            if (root.quickChecked[i] === true)
                ++c
        }
        return c
    }
    function toggleQuick(i) {
        var m = {}
        for (var k in root.quickChecked) m[k] = root.quickChecked[k]
        m[i] = root.quickChecked[i] !== true
        root.quickChecked = m
    }
    function setAllQuick(value) {
        var arr = Goals.quickSuggestions || []
        var m = {}
        for (var i = 0; i < arr.length; ++i) m[i] = value
        root.quickChecked = m
    }
    function adoptSelectedQuick() {
        var arr = Goals.quickSuggestions || []
        var idx = []
        for (var i = 0; i < arr.length; ++i) {
            if (root.quickChecked[i] === true) idx.push(i)
        }
        Goals.adoptQuickSuggestions(idx)
    }
    function triggerQuickSuggest() {
        Goals.clearMessages()
        var docs = Goals.documents || []
        if (docs.length === 1)
            Goals.requestQuickSuggestions(docs[0].id)
        else if (docs.length === 0)
            Goals.requestQuickSuggestions(0)
        else
            quickGoalMenu.popup()
    }

    Connections {
        target: Goals
        function onChanged() {
            if (Goals.quickSerial !== root._lastQuickSerial) {
                root._lastQuickSerial = Goals.quickSerial
                root.quickGateOpen = true
                root.setAllQuick(true)
            }
        }
    }
    Menu {
        id: quickGoalMenu
        Repeater {
            model: Goals.documents || []
            delegate: MenuItem {
                text: modelData.title
                onTriggered: Goals.requestQuickSuggestions(modelData.id)
            }
        }
    }
    readonly property string errorText: Today.error.length > 0 ? Today.error : Today.storageError


    // v0.21（B3）：任务总结 / AI 简化目的——向用户提问卡的勾选状态（与 GoalModule 的 stageSelected 同构）。
    property var summarySelected: ({})
    property var summaryCustom: ({})
    property int _summarySerial: -1
    property string summaryEcho: JSON.stringify(root.summarySelected)

    function resetSummaryAnswers() {
        var sel = {}
        var cus = {}
        var qs = TaskSummary.questions || []
        for (var i = 0; i < qs.length; ++i) {
            var recs = []
            var opts = qs[i].options || []
            for (var j = 0; j < opts.length; ++j) {
                if (opts[j].recommended === true) {
                    recs.push(opts[j].label)
                    if (qs[i].multiSelect !== true)
                        break
                }
            }
            sel[i] = recs
            cus[i] = ""
        }
        root.summarySelected = sel
        root.summaryCustom = cus
    }
    function summaryIsSelected(qi, label) {
        var arr = root.summarySelected[qi] || []
        return arr.indexOf(label) >= 0
    }
    function summaryToggle(qi, label) {
        var qs = TaskSummary.questions || []
        var q = qs[qi] || {}
        var arr = (root.summarySelected[qi] || []).slice()
        var idx = arr.indexOf(label)
        if (q.multiSelect === true) {
            if (idx >= 0) arr.splice(idx, 1)
            else arr.push(label)
        } else {
            arr = (idx >= 0) ? [] : [label]
        }
        var sel = {}
        for (var k in root.summarySelected) sel[k] = root.summarySelected[k]
        sel[qi] = arr
        root.summarySelected = sel
    }
    function summaryCustomText(qi) { return root.summaryCustom[qi] || "" }
    function summarySetCustom(qi, text) {
        var cus = {}
        for (var k in root.summaryCustom) cus[k] = root.summaryCustom[k]
        cus[qi] = text
        root.summaryCustom = cus
    }
    function summarySkip(qi) {
        var sel = {}
        for (var k in root.summarySelected) sel[k] = root.summarySelected[k]
        sel[qi] = []
        root.summarySelected = sel
        root.summarySetCustom(qi, "")
    }
    function submitSummary() {
        Qt.inputMethod.commit()
        var qs = TaskSummary.questions || []
        var ans = {}
        for (var i = 0; i < qs.length; ++i) {
            ans[qs[i].qid || qs[i].id] = { selected: (root.summarySelected[i] || []).slice(),
                              custom: (root.summaryCustom[i] || "") }
        }
        TaskSummary.submitAnswers(ans)
    }

    function focusInput() {
        input.forceActiveFocus()
    }

    function submitAdd() {
        const title = root.draft.trim()
        if (Today.addTask(title)) {
            root.draft = ""
            input.forceActiveFocus()
            inputFlick.contentY = 0
            // 新任务接在清单末尾：把列表滚到最新位置；输入栏固定在模块底部，不会滚走。
            scrollTimer.restart()
        }
    }

    function scrollToNewest() {
        listFlick.contentY = Math.max(0, listFlick.contentHeight - listFlick.height)
    }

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

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 14
            spacing: 0

            // ── 可滚动区：只包含任务列表（空态也在这里） ──────────────
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true

                Flickable {
                    id: listFlick
                    anchors.fill: parent
                    clip: true
                    contentWidth: width
                    contentHeight: Math.max(height, listColumn.y + listColumn.implicitHeight)
                    boundsBehavior: Flickable.StopAtBounds
                    flickableDirection: Flickable.VerticalFlick
                    interactive: contentHeight > height

                    ScrollBar.vertical: ScrollBar {
                        // 列表超出模块高度时始终显示滚动条，位置在模块右侧（不是窗口最右）。
                        policy: listFlick.contentHeight > listFlick.height
                                ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                        width: 8
                    }

                    ColumnLayout {
                        id: listColumn
                        // 右侧留 18px 给滚动条；空态时垂直居中一点，不至于太贴顶。
                        width: Math.max(120, listFlick.width - 18)
                        y: (Today.total === 0 && !Today.hasCarryOver
                            && TaskSummary.state === "idle")
                           ? Math.max(0, (listFlick.height - implicitHeight) / 2 - 24) : 0
                        spacing: 0

                        // v0.30：这一轮全部做完 → 引导去复盘页结束本周期。
                        Rectangle {
                            objectName: "taskAllDoneBanner"
                            visible: Today.total > 0 && Today.done === Today.total
                                     && !Today.overdue && !Today.settling
                            Layout.fillWidth: true
                            Layout.topMargin: 2
                            Layout.bottomMargin: 8
                            implicitHeight: doneBannerRow.implicitHeight + 20
                            radius: 12
                            color: "#F2F7F4"
                            border.width: 1
                            border.color: "#CFE4D8"

                            RowLayout {
                                id: doneBannerRow
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                anchors.leftMargin: 14
                                anchors.rightMargin: 12
                                spacing: 10

                                Text {
                                    Layout.fillWidth: true
                                    text: "这一轮都做完了"
                                    color: Theme.ink
                                    font.pixelSize: 14
                                    font.weight: Font.DemiBold
                                    textFormat: Text.PlainText
                                }
                                PoseButton {
                                    objectName: "taskGoEndCycleButton"
                                    text: "去结束本周期"
                                    variant: "primary"
                                    enabled: !Today.settling
                                    onClicked: root.requestEndCycle()
                                }
                            }
                        }

                        // ── v0.21（B3）：任务总结入口（opt-in；不点不调 AI）──
                        RowLayout {
                            visible: TaskSummary.state === "idle"
                            Layout.fillWidth: true
                            Layout.leftMargin: 4
                            Layout.rightMargin: 6
                            Layout.topMargin: 2
                            Layout.bottomMargin: 4
                            spacing: 10

                            Text {
                                Layout.fillWidth: true
                                visible: TaskSummary.eligibleCount > 0
                                text: "有 " + TaskSummary.eligibleCount + " 条手写任务，想让 AI 帮你提炼成一句「目的」吗"
                                color: Theme.inkFaint
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                                textFormat: Text.PlainText
                            }
                            Item { Layout.fillWidth: true }
                            // v0.30：AI 生成任务建议入口在界面收起（后端 GoalsViewModel / 本按钮逻辑原样保留，不删）。
                            PoseButton {
                                objectName: "taskQuickSuggestButton"
                                visible: false
                                text: Goals.quickSuggesting ? "AI 思考中…" : "AI 给建议"
                                variant: "soft"
                                enabled: !Goals.quickSuggesting && !Today.settling && !Today.overdue
                                onClicked: root.triggerQuickSuggest()
                            }
                            PoseButton {
                                objectName: "taskSummaryButton"
                                visible: Today.total > 0
                                text: "任务总结"
                                variant: "soft"
                                enabled: TaskSummary.eligibleCount > 0 && !Today.settling
                                onClicked: TaskSummary.start()
                            }
                        }

                        Text {
                            visible: TaskSummary.state === "idle" && TaskSummary.notice.length > 0
                            Layout.fillWidth: true
                            Layout.leftMargin: 4
                            Layout.bottomMargin: 6
                            text: TaskSummary.notice
                            color: Theme.accent
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                        }

                        // v0.21（B3）：失败后 state 会回到 idle，错误提示也要在 idle 区可见（否则点按钮像没反应）。
                        Text {
                            visible: TaskSummary.state === "idle" && TaskSummary.error.length > 0
                            Layout.fillWidth: true
                            Layout.leftMargin: 4
                            Layout.bottomMargin: 6
                            text: TaskSummary.error
                            color: Theme.danger
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                        }

                        // ── v0.21（B3）：向用户提问卡（澄清 / 确认）──
                        Rectangle {
                            visible: TaskSummary.state !== "idle"
                            Layout.fillWidth: true
                            Layout.topMargin: 4
                            Layout.bottomMargin: 8
                            implicitHeight: summaryCol.implicitHeight + 28
                            radius: 14
                            color: "#F8F5EE"
                            border.width: 1
                            border.color: "#E6DEC9"

                            ColumnLayout {
                                id: summaryCol
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: 14
                                spacing: 8

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8
                                    Text {
                                        Layout.fillWidth: true
                                        text: TaskSummary.state === "requesting" ? "AI 正在读你的任务，总结「目的」…"
                                              : (TaskSummary.state === "clarify" ? "AI 想先问清你的想法（可跳过、可写自己的答案）"
                                                                                 : "AI 帮你把任务总结成了「目的」——用哪一个？")
                                        color: Theme.ink
                                        font.pixelSize: 15
                                        font.weight: Font.DemiBold
                                        wrapMode: Text.Wrap
                                    }
                                    PoseButton {
                                        objectName: "taskSummaryCancelButton"
                                        visible: TaskSummary.state !== "requesting"
                                        text: "取消"
                                        variant: "text"
                                        onClicked: TaskSummary.cancel()
                                    }
                                }
                                Text {
                                    Layout.fillWidth: true
                                    visible: TaskSummary.state === "requesting"
                                    text: "用设置里的当前模型，不点就不调用"
                                    color: Theme.inkFaint
                                    font.pixelSize: 11
                                    wrapMode: Text.Wrap
                                }
                                Text {
                                    Layout.fillWidth: true
                                    visible: TaskSummary.error.length > 0
                                    text: TaskSummary.error
                                    color: Theme.danger
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }

                                Repeater {
                                    model: TaskSummary.state === "requesting" ? [] : TaskSummary.questions
                                    delegate: ColumnLayout {
                                        id: qItem
                                        property int qi: index
                                        property var q: modelData
                                        Layout.fillWidth: true
                                        Layout.topMargin: 4
                                        spacing: 6

                                        Text {
                                            Layout.fillWidth: true
                                            visible: (q.header || "").length > 0
                                            text: q.header || ""
                                            color: Theme.accent
                                            font.pixelSize: 11
                                            font.weight: Font.DemiBold
                                            elide: Text.ElideRight
                                        }
                                        Text {
                                            Layout.fillWidth: true
                                            text: q.question || ""
                                            color: Theme.ink
                                            font.pixelSize: 14
                                            font.weight: Font.Medium
                                            wrapMode: Text.Wrap
                                            textFormat: Text.PlainText
                                        }

                                        Repeater {
                                            model: q.options || []
                                            delegate: Rectangle {
                                                property bool picked: root.summaryIsSelected(qItem.qi, modelData.label)
                                                Layout.fillWidth: true
                                                implicitHeight: optRow.implicitHeight + 14
                                                radius: 9
                                                color: picked ? Theme.accentSoft : Theme.surface
                                                border.width: 1
                                                border.color: picked ? Theme.accent : Theme.line
                                                RowLayout {
                                                    id: optRow
                                                    anchors.left: parent.left
                                                    anchors.right: parent.right
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    anchors.leftMargin: 10
                                                    anchors.rightMargin: 10
                                                    spacing: 8
                                                    Text {
                                                        text: parent.parent.picked ? "●" : "○"
                                                        color: parent.parent.picked ? Theme.accent : Theme.inkFaint
                                                        font.pixelSize: 13
                                                    }
                                                    ColumnLayout {
                                                        Layout.fillWidth: true
                                                        spacing: 1
                                                        Text {
                                                            text: modelData.label
                                                            color: Theme.ink
                                                            font.pixelSize: 13
                                                            font.weight: Font.Medium
                                                            wrapMode: Text.Wrap
                                                        }
                                                        Text {
                                                            Layout.fillWidth: true
                                                            visible: (modelData.description || "").length > 0
                                                            text: modelData.description || ""
                                                            color: Theme.inkFaint
                                                            font.pixelSize: 11
                                                            wrapMode: Text.Wrap
                                                        }
                                                    }
                                                }
                                                MouseArea {
                                                    anchors.fill: parent
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: root.summaryToggle(qItem.qi, modelData.label)
                                                }
                                            }
                                        }

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8
                                            Item {
                                                Layout.fillWidth: true
                                                Layout.preferredHeight: 30
                                                TextInput {
                                                    id: otherInput
                                                    anchors.fill: parent
                                                    verticalAlignment: TextInput.AlignVCenter
                                                    clip: true
                                                    color: Theme.ink
                                                    font.pixelSize: 13
                                                    selectByMouse: true
                                                    text: root.summaryCustomText(qItem.qi)
                                                    onTextEdited: root.summarySetCustom(qItem.qi, text)
                                                }
                                                Text {
                                                    anchors.fill: parent
                                                    verticalAlignment: Text.AlignVCenter
                                                    visible: otherInput.text.length === 0 && otherInput.preeditText.length === 0 && !otherInput.inputMethodComposing
                                                    text: "其他：写下你自己的想法（可留空）"
                                                    color: Theme.inkFaint
                                                    font.pixelSize: 13
                                                    elide: Text.ElideRight
                                                }
                                            }
                                            PoseButton {
                                                text: "跳过这题"
                                                variant: "text"
                                                onClicked: root.summarySkip(qItem.qi)
                                            }
                                        }
                                    }
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    visible: TaskSummary.state !== "requesting"
                                    spacing: 8
                                    Item { Layout.fillWidth: true }
                                    PoseButton {
                                        objectName: "taskSummarySubmitButton"
                                        visible: TaskSummary.state === "clarify"
                                        text: "提交回答，继续总结"
                                        variant: "primary"
                                        onClicked: root.submitSummary()
                                    }
                                    PoseButton {
                                        objectName: "taskSummaryConfirmButton"
                                        visible: TaskSummary.state === "confirming"
                                        text: "确认采用所选"
                                        variant: "primary"
                                        onClicked: root.submitSummary()
                                    }
                                }
                                Text {
                                    Layout.fillWidth: true
                                    visible: TaskSummary.state === "confirming"
                                    text: "默认选「使用 AI 总结（推荐）」，原来的话都会留着
想留原句就选「保留原写法」"
                                    color: Theme.inkFaint
                                    font.pixelSize: 11
                                    wrapMode: Text.Wrap
                                }
                            }
                        }

                        // v0.24：快捷建议的错误与成功提示（点按钮没建议时也必须看得见原因）。
                        Text {
                            objectName: "quickErrorText"
                            visible: false // v0.30：快捷建议入口收起，残留提示也不再显示

                            Layout.fillWidth: true
                            Layout.leftMargin: 4
                            Layout.rightMargin: 6
                            Layout.topMargin: 2
                            Layout.bottomMargin: 6
                            text: Goals.quickError
                            color: Theme.danger
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                        }
                        Text {
                            objectName: "quickNoticeText"
                            visible: false // v0.30：快捷建议入口收起，残留提示也不再显示
                            Layout.fillWidth: true
                            Layout.leftMargin: 4
                            Layout.rightMargin: 6
                            Layout.topMargin: 2
                            Layout.bottomMargin: 6
                            text: Goals.quickNotice
                            color: Theme.accent
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                        }

                        // v0.24：任务页快捷「AI 给建议」——先过同意门，再逐条挑选采用（与目标详情页规则一致）。
                        // v0.30：AI 生成任务建议卡片在界面收起（代码保留；后端与 JS 函数不变）。
                        Rectangle {
                            objectName: "quickSuggestCard"
                            visible: false
                            Layout.fillWidth: true
                            Layout.topMargin: 4
                            Layout.bottomMargin: 8
                            implicitHeight: quickCol.implicitHeight + 26
                            radius: 14
                            color: "#F4F8F5"
                            border.width: 1
                            border.color: "#CFE4D8"

                            ColumnLayout {
                                id: quickCol
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: 13
                                spacing: 8

                                Text {
                                    visible: Goals.quickSuggesting
                                    Layout.fillWidth: true
                                    text: Goals.quickGoalTitle.length > 0
                                          ? ("AI 正在读目标《" + Goals.quickGoalTitle + "》，准备当前三日周期的建议…")
                                          : "AI 正在准备当前三日周期的任务建议…"
                                    color: Theme.inkSoft
                                    font.pixelSize: 13
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }

                                ColumnLayout {
                                    visible: !Goals.quickSuggesting && Goals.hasQuickSuggestions
                                    Layout.fillWidth: true
                                    spacing: 8

                                    // 同意门（沿用 v0.17 用户口径：AI 给任务建议先问用不用）
                                    ColumnLayout {
                                        visible: root.quickGateOpen
                                        Layout.fillWidth: true
                                        spacing: 8
                                        Text {
                                            Layout.fillWidth: true
                                            text: "是否使用 AI 辅助制定任务？"
                                            color: Theme.ink
                                            font.pixelSize: 15
                                            font.weight: Font.DemiBold
                                        }
                                        Text {
                                            Layout.fillWidth: true
                                            text: "来自目标《" + Goals.quickGoalTitle + "》 · 共 " + Goals.quickSuggestions.length
                                                  + " 条建议，勾选后才放进清单"
                                            color: Theme.inkSoft
                                            font.pixelSize: 12
                                            wrapMode: Text.Wrap
                                            textFormat: Text.PlainText
                                        }
                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8
                                            PoseButton {
                                                objectName: "quickGateAcceptButton"
                                                text: "使用 AI 辅助制定任务"
                                                variant: "primary"
                                                onClicked: root.quickGateOpen = false
                                            }
                                            PoseButton {
                                                objectName: "quickGateDeclineButton"
                                                text: "不用，我自己写"
                                                variant: "soft"
                                                onClicked: Goals.discardQuickSuggestions()
                                            }
                                        }
                                    }

                                    // 逐条挑选（同意后）
                                    ColumnLayout {
                                        visible: !root.quickGateOpen
                                        Layout.fillWidth: true
                                        spacing: 6

                                        RowLayout {
                                            Layout.fillWidth: true
                                            Text {
                                                Layout.fillWidth: true
                                                text: "AI 建议（来自《" + Goals.quickGoalTitle + "》） · 已选 "
                                                      + root.quickSelectedCount() + " / " + Goals.quickSuggestions.length + " 条"
                                                color: Theme.ink
                                                font.pixelSize: 13
                                                font.weight: Font.DemiBold
                                                textFormat: Text.PlainText
                                            }
                                            Text {
                                                text: "全选"
                                                color: Theme.accent
                                                font.pixelSize: 12
                                                MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.setAllQuick(true) }
                                            }
                                            Item { Layout.preferredWidth: 10 }
                                            Text {
                                                text: "全不选"
                                                color: Theme.accent
                                                font.pixelSize: 12
                                                MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.setAllQuick(false) }
                                            }
                                        }

                                        Repeater {
                                            model: Goals.quickSuggestions
                                            delegate: Rectangle {
                                                property int qIndex: index
                                                objectName: "quickSuggestRow"
                                                Layout.fillWidth: true
                                                implicitHeight: Math.max(34, qTitle.implicitHeight + 14)
                                                radius: 8
                                                color: root.quickChecked[qIndex] === true ? Theme.accentSoft : "#F5F6F2"

                                                RowLayout {
                                                    anchors.left: parent.left
                                                    anchors.right: parent.right
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    anchors.leftMargin: 10
                                                    anchors.rightMargin: 10
                                                    spacing: 8
                                                    Text {
                                                        text: root.quickChecked[qIndex] === true ? "✓" : "○"
                                                        color: root.quickChecked[qIndex] === true ? Theme.accent : Theme.inkFaint
                                                        font.pixelSize: 13
                                                        font.weight: Font.Bold
                                                    }
                                                    Text {
                                                        id: qTitle
                                                        Layout.fillWidth: true
                                                        text: modelData
                                                        color: root.quickChecked[qIndex] === true ? Theme.ink : Theme.inkFaint
                                                        font.pixelSize: 13
                                                        wrapMode: Text.Wrap
                                                        textFormat: Text.PlainText
                                                    }
                                                    Text {
                                                        text: root.quickChecked[qIndex] === true ? "使用" : "不使用"
                                                        color: root.quickChecked[qIndex] === true ? Theme.accent : Theme.inkFaint
                                                        font.pixelSize: 11
                                                    }
                                                }
                                                MouseArea {
                                                    anchors.fill: parent
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: root.toggleQuick(qIndex)
                                                }
                                            }
                                        }

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8
                                            PoseButton {
                                                objectName: "quickAdoptButton"
                                                text: "采用所选（" + root.quickSelectedCount() + " 条），加入「任务」"
                                                variant: "primary"
                                                enabled: root.quickSelectedCount() > 0 && !Today.settling && !Today.overdue
                                                onClicked: root.adoptSelectedQuick()
                                            }
                                            PoseButton {
                                                objectName: "quickDiscardButton"
                                                text: "忽略"
                                                variant: "soft"
                                                onClicked: Goals.discardQuickSuggestions()
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        // v0.30：上一轮承接区（只看上一轮；认领划掉、可收起、预览显示原句；不自动带入）。
                        // 最近一次认领提示（绿色小字）。
                        Text {
                            objectName: "carryOverNoticeText"
                            visible: Today.carryOverNotice.length > 0
                            Layout.fillWidth: true
                            Layout.leftMargin: 4
                            Layout.rightMargin: 6
                            Layout.topMargin: 2
                            Layout.bottomMargin: 4
                            text: Today.carryOverNotice
                            color: Theme.accent
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                        }

                        // 收起态：一条细长低调横条，整行可点重新展开。
                        Rectangle {
                            objectName: "carryOverCollapsedBar"
                            visible: Today.hasCarryOver && Today.carryOverCollapsed
                            Layout.fillWidth: true
                            Layout.topMargin: 2
                            Layout.bottomMargin: 8
                            implicitHeight: 40
                            radius: 10
                            color: "#FBF8F0"
                            border.width: 1
                            border.color: "#E6DCC2"

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 13
                                anchors.rightMargin: 13
                                spacing: 8
                                Text {
                                    Layout.fillWidth: true
                                    text: "上一轮还有 " + Today.carryOverCount + " 条没做完 · 点击展开承接"
                                    color: Theme.inkSoft
                                    font.pixelSize: 12
                                    textFormat: Text.PlainText
                                }
                                Text {
                                    text: "展开"
                                    color: Theme.accent
                                    font.pixelSize: 12
                                    font.weight: Font.DemiBold
                                }
                            }
                            MouseArea {
                                objectName: "carryOverExpandButton"
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: Today.setCarryOverCollapsed(false)
                            }
                        }

                        // 展开态：逐条原句 + 「放入」；没放进前不会自动带入；同名跳过也划掉。
                        Rectangle {
                            objectName: "carryOverCard"
                            visible: Today.hasCarryOver && !Today.carryOverCollapsed
                            Layout.fillWidth: true
                            Layout.topMargin: 2
                            Layout.bottomMargin: 8
                            implicitHeight: carryCol.implicitHeight + 26
                            radius: 14
                            color: "#FBF8F0"
                            border.width: 1
                            border.color: "#E6DCC2"

                            ColumnLayout {
                                id: carryCol
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: 13
                                spacing: 7

                                Text {
                                    Layout.fillWidth: true
                                    text: "上一轮还有 " + Today.carryOverCount + " 条没做完（还没放进本轮）"
                                    color: Theme.ink
                                    font.pixelSize: 14
                                    font.weight: Font.DemiBold
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: "没放进前不会自动带入；放进哪条划掉哪条，同名不会重复加"
                                    color: Theme.inkSoft
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }
                                Repeater {
                                    model: Today.carryOverItems ? Today.carryOverItems.slice(0, 5) : []
                                    delegate: Rectangle {
                                        objectName: "carryOverItemRow"
                                        readonly property var itemData: modelData
                                        Layout.fillWidth: true
                                        implicitHeight: Math.max(40, itemText.implicitHeight + 14)
                                        radius: 9
                                        color: "#FFFFFF"
                                        border.width: 1
                                        border.color: "#EDE5D2"

                                        RowLayout {
                                            anchors.fill: parent
                                            anchors.leftMargin: 10
                                            anchors.rightMargin: 8
                                            spacing: 8

                                            ColumnLayout {
                                                id: itemText
                                                Layout.fillWidth: true
                                                spacing: 2
                                                Text {
                                                    Layout.fillWidth: true
                                                    visible: (modelData.purpose || "").length > 0
                                                    text: modelData.purpose || ""
                                                    color: Theme.ink
                                                    font.pixelSize: 13
                                                    font.weight: Font.Medium
                                                    wrapMode: Text.Wrap
                                                    textFormat: Text.PlainText
                                                }
                                                Text {
                                                    Layout.fillWidth: true
                                                    text: (modelData.purpose || "").length > 0
                                                          ? ("原句：" + modelData.title)
                                                          : modelData.title
                                                    color: (modelData.purpose || "").length > 0 ? Theme.inkFaint : Theme.ink
                                                    font.pixelSize: (modelData.purpose || "").length > 0 ? 11 : 13
                                                    wrapMode: Text.Wrap
                                                    textFormat: Text.PlainText
                                                }
                                            }
                                            PoseButton {
                                                objectName: "carryOverItemButton"
                                                readonly property var archiveId: modelData.archiveId
                                                text: "放入"
                                                variant: "soft"
                                                enabled: !Today.overdue && !Today.settling
                                                Layout.alignment: Qt.AlignVCenter
                                                onClicked: {
                                                    if (!Today.overdue && !Today.settling)
                                                        Today.claimCarryOverItems([archiveId])
                                                }
                                            }
                                        }
                                    }
                                }
                                Text {
                                    Layout.fillWidth: true
                                    visible: Today.carryOverCount > 5
                                    text: "…另有 " + (Today.carryOverCount - 5) + " 条，点全部放入一次认领"
                                    color: Theme.inkFaint
                                    font.pixelSize: 12
                                    textFormat: Text.PlainText
                                }
                                Text {
                                    Layout.fillWidth: true
                                    visible: Today.overdue || Today.settling
                                    text: Today.overdue
                                          ? "这一轮已超时，先去复盘页收尾再拿任务"
                                          : "正在写日报收尾，稍等一会儿再拿"
                                    color: Theme.inkFaint
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8
                                    PoseButton {
                                        objectName: "carryOverAdoptButton"
                                        text: "全部放入"
                                        variant: "primary"
                                        enabled: !Today.overdue && !Today.settling
                                        onClicked: {
                                            if (!Today.overdue && !Today.settling)
                                                Today.claimAllCarryOver()
                                        }
                                    }
                                    PoseButton {
                                        objectName: "carryOverCollapseButton"
                                        text: "先不接，收起"
                                        variant: "soft"
                                        enabled: !Today.settling
                                        onClicked: Today.setCarryOverCollapsed(true)
                                    }
                                }
                            }
                        }

                        // 空态
                        ColumnLayout {
                            visible: Today.total === 0
                            Layout.fillWidth: true
                            Layout.leftMargin: 8
                            spacing: 6

                            // 空态提示：按用户要求比原来的 17px 调大约 15%（取整 20px）。
                            Text {
                                text: "制定接下来三天的任务"
                                color: Theme.ink
                                font.pixelSize: 20
                                font.weight: Font.DemiBold
                            }
                        }

                        // 任务行：三天同页平铺，不按天分组；已完成项右侧带 1st/2nd/3rd。
                        Repeater {
                            model: Today.tasks
                            delegate: TaskRow {
                                taskId: modelData.id
                                title: modelData.title
                                purpose: modelData.purpose || ""
                                done: modelData.done
                                tag: modelData.tag
                                isCurrent: modelData.current
                                assistant: modelData.assistant === true
                                showDivider: index < Today.total - 1
                                editStartId: (typeof uiTaskEditId !== "undefined") ? uiTaskEditId : 0
                                onToggleRequested: function (id) { Today.toggleTask(id) }
                                onRemoveRequested: function (id) { Today.removeTask(id) }
                                onRevertPurposeRequested: function (id) { TaskSummary.revertPurpose(id) }
                                onMoveRequested: function (id, offset) { Today.moveTaskOrder(id, offset) }
                                onPromoteRequested: function (id) { Today.promoteTaskNext(id) }
                            }
                        }

                        Item {
                            visible: Today.total > 0
                            Layout.preferredHeight: 6
                        }
                    }
                }
            }

            // ── 固定输入栏：不属于列表，不随滚轮滚动 ─────────────────
            Rectangle {
                Layout.fillWidth: true
                Layout.topMargin: 8
                height: 1
                color: Theme.line
                opacity: 0.72
            }

            Text {
                visible: root.errorText.length > 0
                Layout.fillWidth: true
                Layout.topMargin: 6
                Layout.leftMargin: 4
                text: root.errorText
                textFormat: Text.PlainText
                color: Theme.danger
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }

            Rectangle {
                id: inputBar
                objectName: "taskInputBar"
                Layout.fillWidth: true
                // 单行时保持原来的 54 高；Shift+Enter 换行后跟着内容长高，最高 132（约 5 行），
                // 再多就在输入框内部滚，不会把上面的任务列表挤没。
                readonly property int inputHeight: Math.min(132, Math.max(26, Math.ceil(input.contentHeight)))
                implicitHeight: Math.max(54, inputHeight + 28)
                color: "transparent"

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 4
                    anchors.rightMargin: 2
                    spacing: 12

                    Item {
                        Layout.preferredWidth: 28
                        Layout.preferredHeight: 28
                        // 单行时和原来一样居中；长成多行后贴着输入框底边（和 DSH 的输入栏一样）。
                        Layout.alignment: inputBar.inputHeight > 26 ? Qt.AlignBottom : Qt.AlignVCenter
                        Layout.bottomMargin: inputBar.inputHeight > 26 ? 14 : 0

                        Rectangle {
                            anchors.centerIn: parent
                            width: 24
                            height: 24
                            radius: 12
                            color: "transparent"
                            border.width: 1.5
                            border.color: Theme.inkFaint

                            Text {
                                anchors.centerIn: parent
                                anchors.verticalCenterOffset: -1
                                text: "+"
                                color: Theme.inkSoft
                                font.pixelSize: 17
                                font.weight: Font.Normal
                            }
                        }
                    }

                    Flickable {
                        id: inputFlick
                        objectName: "taskInputFlick"
                        Layout.fillWidth: true
                        Layout.preferredHeight: inputBar.inputHeight
                        Layout.alignment: inputBar.inputHeight > 26 ? Qt.AlignBottom : Qt.AlignVCenter
                        Layout.bottomMargin: inputBar.inputHeight > 26 ? 14 : 0
                        clip: true
                        contentWidth: width
                        contentHeight: input.y + input.height
                        boundsBehavior: Flickable.StopAtBounds
                        flickableDirection: Flickable.VerticalFlick
                        interactive: contentHeight > height

                        ScrollBar.vertical: ScrollBar {
                            policy: inputFlick.contentHeight > inputFlick.height
                                    ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                            width: 6
                        }

                        // 用可换行的 TextEdit，而不是单行 TextInput：
                        //  - Enter / 小键盘 Enter 提交，Shift+Enter 让 TextEdit 自己插入换行；
                        //  - 中文输入法拼写/选字中按回车先交给输入法，不误提交；
                        //  - 保留 120 字上限（TextEdit 没有 maximumLength，这里在文字变化时截断）。
                        TextEdit {
                            id: input
                            objectName: "taskInput"
                            width: inputFlick.width - (inputFlick.contentHeight > inputFlick.height ? 8 : 0)
                            height: Math.max(26, contentHeight)
                            // 生成 AI 日报并结算期间锁住输入（完成后自动解锁；失败也会解锁）。
                            enabled: !Today.settling
                            clip: true
                            verticalAlignment: TextEdit.AlignVCenter
                            font.pixelSize: 16
                            color: Theme.ink
                            selectionColor: Theme.accentSoft
                            selectedTextColor: Theme.ink
                            textFormat: TextEdit.PlainText
                            wrapMode: TextEdit.Wrap
                            selectByMouse: true
                            textMargin: 0
                            text: root.draft
                            onTextChanged: {
                                Today.clearError()
                                if (text.length > 120) {
                                    root.draft = text.slice(0, 120)
                                    return
                                }
                                if (root.draft !== text)
                                    root.draft = text
                            }
                            onCursorRectangleChanged: {
                                // 内容超过输入框高度后，光标走到下面看不到时自动滚过去。
                                if (!inputFlick.interactive)
                                    return
                                const top = y + cursorRectangle.y
                                const bottom = top + cursorRectangle.height + 2
                                if (top < inputFlick.contentY) {
                                    inputFlick.contentY = Math.max(0, top)
                                } else if (bottom > inputFlick.contentY + inputFlick.height) {
                                    inputFlick.contentY = Math.min(inputFlick.contentHeight - inputFlick.height,
                                                                   bottom - inputFlick.height)
                                }
                            }
                            Keys.onPressed: function (event) {
                                if (event.key !== Qt.Key_Return && event.key !== Qt.Key_Enter)
                                    return
                                // 中文输入法正在拼写/选字：这个回车属于输入法，不能当成“添加任务”。
                                if (input.inputMethodComposing || input.preeditText.length > 0) {
                                    // 只让输入法把候选字/拼音落下来，不插入换行、也不提交任务。
                                    event.accepted = true
                                    Qt.inputMethod.commit()
                                    return
                                }
                                if (event.modifiers & Qt.ShiftModifier) {
                                    // 交给 TextEdit 自己插入换行。
                                    event.accepted = false
                                } else {
                                    event.accepted = true
                                    root.submitAdd()
                                }
                            }
                        }

                        Text {
                            objectName: "taskInputPlaceholder"
                            anchors.fill: parent
                            anchors.rightMargin: inputFlick.contentHeight > inputFlick.height ? 8 : 0
                            verticalAlignment: Text.AlignVCenter
                            // 中文输入法拼写（preedit）期间，TextInput.text 还没有提交，
                            // 但 preedit 已经显示在输入框里；只看 text 会让占位符留在下面，
                            // 与正在输入的拼音/候选字重叠。这里把 preedit / 组合态也算上。
                            visible: input.text.length === 0
                                     && input.preeditText.length === 0
                                     && !input.inputMethodComposing
                            text: Today.settling
                                  ? "正在生成 AI 日报并结束本周期…"
                                  : (Today.total === 0 ? "写下第一件要做的事…" : "再加一件…")
                            color: Theme.inkFaint
                            font.pixelSize: 16
                            elide: Text.ElideRight
                        }
                    }

                    PoseButton {
                        id: addButton
                        objectName: "taskAddButton"
                        visible: root.draft.trim().length > 0 && !Today.settling
                        text: "添加"
                        variant: "soft"
                        Layout.alignment: inputBar.inputHeight > 26 ? Qt.AlignBottom : Qt.AlignVCenter
                        Layout.bottomMargin: inputBar.inputHeight > 26 ? 14 : 0
                        onClicked: root.submitAdd()
                    }
                }
            }
        }
    }

    // 新增后把列表滚到最新位置（只改 listFlick.contentY，不动页面其它模块）。
    Timer {
        id: scrollTimer
        interval: 70
        repeat: false
        onTriggered: root.scrollToNewest()
    }

    // 每次新的「向用户提问」批次（serial 变）→ 勾选重置为默认（推荐项）。
    Connections {
        target: TaskSummary
        function onChanged() {
            if (root._summarySerial !== TaskSummary.serial) {
                root._summarySerial = TaskSummary.serial
                root.resetSummaryAnswers()
            }
        }
    }

    Component.onCompleted: {
        // 仅开发/截图用：--ui-task-draft=第一行\n第二行 预填输入框，方便看多行输入的样子。
        if (typeof uiTaskDraft !== "undefined" && uiTaskDraft.length > 0) {
            root.draft = uiTaskDraft
            input.cursorPosition = input.text.length
        }
        input.forceActiveFocus()
        // v0.21（B3）：重开时若已有待确认草稿（VM 启动时已载入），把勾选初始化为默认（推荐项）。
        root._summarySerial = TaskSummary.serial
        root.resetSummaryAnswers()
        root._lastQuickSerial = Goals.quickSerial
        root.setAllQuick(true)
    }
}
