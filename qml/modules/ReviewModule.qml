import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import POSE
import POSE.App 1.0

// 「复盘」模块：三日日报。
// v0.30：结算界面收敛成一张统一的「结束/结算处理卡」（cycleSettleCard）：
//  - 手动结束（全部完成或提前结束含未完成）都先进入确认态（不点确认或取消会一直保留；状态跨态变化自动取消）；
//  - 逾期：未配模型仍自动用本地简单日报；配了模型绝不自动调 AI，卡上等用户点「生成 AI 日报」或「用简单清单日报结束」；
//  - 失败后在同一张卡显示原因与重试 / 改用简单日报按钮；
//  - 结束方式标签统一：逾期强制 / 主动结束 / 主动提前结束（所有位置一致）；
//  - 复盘只展示最近一次结束周期的日报，不列举当前任务清单。
Item {
    id: root
    objectName: "reviewModule"

    property bool copied: false
    property bool copiedHistory: false

    // v0.30：统一「结束/结算处理卡」状态（界面从始至终只有这一套结算动作与一张卡）。
    property bool confirmArmed: false
    property bool _snapAllDone: false
    property bool _snapHasTasks: false
    property bool _snapOverdue: false
    readonly property bool settleCardVisible: (Review.overdue && Review.hasTasks) || root.confirmArmed || Review.generating || Review.canRetry
    readonly property int pendingUndoneCount: Math.max(0, Today.total - Today.done)

    // 任务页「去结束本周期」/复盘页「结束本周期」都走这里：进入确认态并记下进入时的状态快照。
    function openEndCycleConfirm() {
        if (Review.generating || !Review.hasTasks || Review.overdue)
            return
        root._snapAllDone = Review.allDone
        root._snapHasTasks = Review.hasTasks
        root._snapOverdue = Review.overdue
        root.confirmArmed = true
    }
    function cancelEndCycleConfirm() {
        root.confirmArmed = false
    }

    // 确认期间 Review.allDone / hasTasks / overdue 跨态变化（或已成功结算开启新周期）→ 立即取消确认态。
    Connections {
        target: Review
        function onStateChanged() {
            if (!root.confirmArmed || Review.generating)
                return
            if (Review.allDone !== root._snapAllDone
                || Review.hasTasks !== root._snapHasTasks
                || Review.overdue !== root._snapOverdue)
                root.cancelEndCycleConfirm()
        }
    }

    Component.onCompleted: {
        // 仅开发/截图用：--ui-review-end-cycle 启动后自动打开「结束本周期」确认卡（配合 --ui-check + 副本库）。
        if (typeof uiReviewEndCycle !== "undefined" && uiReviewEndCycle)
            Qt.callLater(function() { root.openEndCycleConfirm() })
        // 开发/截图用：--ui-review-history=<搜索词> → 预置搜索、展开第一条匹配、滚到往期区。
        if (typeof uiReviewHistory !== "undefined" && uiReviewHistory.length > 0) {
            Qt.callLater(function() {
                Review.setHistoryQuery(uiReviewHistory)
                if (Review.historyCount > 0) {
                    Review.selectHistory(1)
                    historyScrollTimer.restart()
                }
            })
        }
    }

    // v0.20：复制某一条往期日报（含当时的归档任务）——作为「导出」的单条入口。
    property string historyCopyText: {
        if (!Review.hasSelectedHistory)
            return ""
        var s = Review.selectedHistoryRangeLabel
                + (Review.selectedHistoryReasonLabel.length > 0 ? " · " + Review.selectedHistoryReasonLabel : "")
                + " · " + Review.selectedHistoryModelLabel
                + " · " + Review.selectedHistoryGeneratedLabel + "\n\n" + Review.selectedHistoryText
        var tasks = Review.selectedHistoryTasks
        if (tasks.length > 0) {
            s += "\n\n归档任务："
            for (var i = 0; i < tasks.length; ++i) {
                var t = tasks[i]
                s += "\n" + (t.done ? "✓ " : "○ ") + (t.displayTitle || t.title)
                     + (t.done && t.tag.length > 0 ? "（" + t.tag + "）" : "")
                     + (t.done ? "" : "（未完成）")
                     + (t.assistant ? " · 助手生成" : "")
            }
        }
        return s
    }

    function copyLog() {
        clip.selectAll()
        clip.copy()
        root.copied = true
        copiedTimer.restart()
    }

    Timer {
        id: copiedTimer
        interval: 1600
        repeat: false
        onTriggered: root.copied = false
    }

    function copyHistoryLog() {
        clipHistory.text = root.historyCopyText
        clipHistory.selectAll()
        clipHistory.copy()
        root.copiedHistory = true
        copiedHistoryTimer.restart()
    }

    // v0.22 修复：往期日报的详情不再堆在整张列表下面（点了以后在屏幕外，看起来像没反应）。
    // 现在详情就在被点的那条下面展开；选中后把那条滚到可见区顶部。
    function findHistoryRow(item) {
        var kids = item.children || []
        for (var i = 0; i < kids.length; ++i) {
            if (kids[i].objectName === "historyRow" && kids[i].h && kids[i].h.id === Review.selectedHistoryId)
                return kids[i]
            var hit = root.findHistoryRow(kids[i])
            if (hit)
                return hit
        }
        return null
    }
    function revealSelectedHistory() {
        if (!Review.hasSelectedHistory)
            return
        var row = root.findHistoryRow(contentColumn)
        if (!row)
            return
        var y = row.mapToItem(contentColumn, 0, 0).y
        var maxY = Math.max(0, flick.contentHeight - flick.height)
        flick.contentY = Math.min(Math.max(0, y - 12), maxY)
    }
    Timer {
        id: historyScrollTimer
        interval: 90
        repeat: false
        onTriggered: root.revealSelectedHistory()
    }

    Timer {
        id: copiedHistoryTimer
        interval: 1600
        repeat: false
        onTriggered: root.copiedHistory = false
    }

    Rectangle {
        anchors.fill: card
        anchors.topMargin: 5
        radius: Theme.radiusCard
        color: "#13000000"
    }

    Rectangle {
        id: card
        anchors.fill: parent
        anchors.bottomMargin: 8
        radius: Theme.radiusCard
        color: Theme.surface
        border.width: 1
        border.color: "#EEE9DF"

        Flickable {
            id: flick
            anchors.fill: parent
            anchors.margins: 26
            clip: true
            contentWidth: width
            contentHeight: Math.max(height, contentColumn.implicitHeight + 4)
            boundsBehavior: Flickable.StopAtBounds
            flickableDirection: Flickable.VerticalFlick
            interactive: contentHeight > height

            ScrollBar.vertical: ScrollBar {
                policy: flick.contentHeight > flick.height ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                width: 8
            }

            ColumnLayout {
                id: contentColumn
                width: Math.max(200, flick.width - 16)
                spacing: 0

                // ── 标题行 ─────────────────────────────────────────────
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    Text {
                        text: "三日日报"
                        color: Theme.ink
                        font.pixelSize: 20
                        font.weight: Font.DemiBold
                        Layout.alignment: Qt.AlignVCenter
                    }
                    Item { Layout.fillWidth: true }

                    PoseButton {
                        visible: Review.hasLog && !Review.generating
                        text: root.copied ? "已复制" : "复制"
                        variant: "text"
                        Layout.alignment: Qt.AlignVCenter
                        onClicked: root.copyLog()
                    }
                }

                // ── v0.30：统一「结束/结算处理卡」——确认待选 / 生成中 / 失败重试全在这一张卡里 ──
                Rectangle {
                    objectName: "cycleSettleCard"
                    visible: root.settleCardVisible
                    Layout.fillWidth: true
                    Layout.topMargin: 16
                    implicitHeight: settleCol.implicitHeight + 28
                    radius: 14
                    color: "#F8F5EE"
                    border.width: 1
                    border.color: "#E6DEC9"

                    ColumnLayout {
                        id: settleCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 14
                        spacing: 8

                        // 生成中态
                        ColumnLayout {
                            visible: Review.generating
                            Layout.fillWidth: true
                            spacing: 8

                            RowLayout {
                                spacing: 10
                                Rectangle {
                                    width: 8
                                    height: 8
                                    radius: 4
                                    color: Theme.accent
                                    Layout.alignment: Qt.AlignVCenter

                                    SequentialAnimation on opacity {
                                        running: Review.generating
                                        loops: Animation.Infinite
                                        NumberAnimation { to: 0.25; duration: 600 }
                                        NumberAnimation { to: 1.0; duration: 600 }
                                    }
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: Review.generatingLabel
                                    color: Theme.ink
                                    font.pixelSize: 15
                                    font.weight: Font.DemiBold
                                    wrapMode: Text.Wrap
                                }
                            }
                            Text {
                                Layout.fillWidth: true
                                text: "正在整理这一轮的结果\n日报存好后才会开新一轮，失败不会丢任务，可以再试"
                                color: Theme.inkFaint
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                            }
                        }

                        // 逾期待选态（配了模型时一直停在这里等用户选；不处理就一直保留，不会自动调 AI）。
                        ColumnLayout {
                            visible: !Review.generating && Review.overdue && Review.hasTasks
                            Layout.fillWidth: true
                            spacing: 8

                            Text {
                                Layout.fillWidth: true
                                text: "本周期已逾期（" + Review.currentRangeLabel + "）"
                                color: Theme.ink
                                font.pixelSize: 16
                                font.weight: Font.DemiBold
                                textFormat: Text.PlainText
                            }
                            Text {
                                Layout.fillWidth: true
                                text: "这一轮超时了，还有 " + Today.total + " 条任务没收尾\n不点不会自己跑、不会调 AI，收尾前清单先不能改"
                                color: Theme.inkSoft
                                font.pixelSize: 13
                                wrapMode: Text.Wrap
                                lineHeight: 1.35
                                textFormat: Text.PlainText
                            }
                            Text {
                                visible: Review.canRetry && Review.error.length > 0
                                Layout.fillWidth: true
                                text: Review.error
                                textFormat: Text.PlainText
                                color: Theme.danger
                                font.pixelSize: 13
                                wrapMode: Text.Wrap
                                lineHeight: 1.35
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                PoseButton {
                                    objectName: "overdueAiButton"
                                    text: Review.canRetry ? "重试生成 AI 日报" : "生成 AI 日报"
                                    variant: "primary"
                                    enabled: !Review.generating
                                    onClicked: Review.generateOverdueAiReport()
                                }
                                PoseButton {
                                    objectName: "overdueLocalButton"
                                    text: "用简单清单日报结束"
                                    variant: "soft"
                                    enabled: !Review.generating
                                    onClicked: Review.endWithLocalReportDirect()
                                }
                            }
                        }

                        // 非逾期：确认待选态（不点确认或取消会一直保留，状态跨态变化才自动取消）与失败重试态（不自动消失、只给重试/简单日报两个动作）同卡切换。
                        ColumnLayout {
                            visible: !Review.generating && !Review.overdue && (root.confirmArmed || Review.canRetry)
                            Layout.fillWidth: true
                            spacing: 8

                            Text {
                                Layout.fillWidth: true
                                text: {
                                    if (Review.canRetry)
                                        return "这一轮还没结束（" + Review.currentRangeLabel + "），日报没写成，任务都在\n可以重试让 AI 写，或者改用清单直接结束"
                                    if (Review.allDone)
                                        return "现在结束这一轮（" + Review.currentRangeLabel + "）？\n会写好日报、存好历史，从今天起开新一轮"
                                    return "还有 " + root.pendingUndoneCount + " 条没做完，要提前结束这一轮？\n没做完的会记在日报和历史里，下一轮还能接着做"
                                }
                                color: Theme.ink
                                font.pixelSize: 15
                                font.weight: Font.DemiBold
                                wrapMode: Text.Wrap
                                lineHeight: 1.35
                                textFormat: Text.PlainText
                            }
                            Text {
                                visible: !Review.aiConfigured && !Review.canRetry
                                Layout.fillWidth: true
                                text: "没连模型，会用本地简单日报收尾"
                                color: Theme.inkFaint
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                            }
                            Text {
                                visible: Review.canRetry && Review.error.length > 0
                                Layout.fillWidth: true
                                text: Review.error
                                textFormat: Text.PlainText
                                color: Theme.danger
                                font.pixelSize: 13
                                wrapMode: Text.Wrap
                                lineHeight: 1.35
                            }
                            RowLayout {
                                visible: !Review.canRetry
                                Layout.fillWidth: true
                                spacing: 8
                                PoseButton {
                                    objectName: "confirmEndCycleButton"
                                    text: Review.allDone ? "确认结束并生成日报" : "确认提前结束并生成日报"
                                    variant: "primary"
                                    enabled: !Review.generating
                                    onClicked: Review.endCycleConfirmed()
                                }
                                PoseButton {
                                    objectName: "cancelEndCycleButton"
                                    text: "再想想 / 取消"
                                    variant: "soft"
                                    enabled: !Review.generating
                                    onClicked: root.cancelEndCycleConfirm()
                                }
                            }
                            RowLayout {
                                visible: Review.canRetry
                                Layout.fillWidth: true
                                spacing: 8
                                PoseButton {
                                    objectName: "settleRetryButton"
                                    text: Review.aiConfigured ? "重试生成 AI 日报" : "重试整理简单日报"
                                    variant: "soft"
                                    enabled: !Review.generating
                                    onClicked: Review.retryGeneration()
                                }
                                PoseButton {
                                    objectName: "reviewLocalFallbackButton"
                                    visible: Review.canRetry && Review.aiConfigured
                                    text: "不等 AI 了，这次用简单日报结束"
                                    variant: "soft"
                                    enabled: !Review.generating
                                    onClicked: Review.endWithLocalReport()
                                }
                            }
                            Text {
                                visible: !Review.canRetry
                                Layout.fillWidth: true
                                text: "不点确认或取消就会一直等\n任务变了会自动取消"
                                color: Theme.inkFaint
                                font.pixelSize: 11
                            }
                        }
                    }
                }

                // 非卡片态的错误提示（例如直接调接口时的前置条件说明；重试/失败错误显示在上面的处理卡里）。
                Text {
                    visible: Review.error.length > 0 && !Review.generating && !root.settleCardVisible
                    Layout.fillWidth: true
                    Layout.topMargin: 14
                    text: Review.error
                    textFormat: Text.PlainText
                    color: Theme.danger
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                    lineHeight: 1.35
                }

                // ── 已结束周期：日报正文 ───────────────────────────────
                Text {
                    visible: Review.hasClosed && Review.hasLog && !Review.generating
                    Layout.fillWidth: true
                    Layout.topMargin: 8
                    text: {
                        var parts = [Review.closedRangeLabel]
                        if (Review.closedReasonLabel.length > 0)
                            parts.push(Review.closedReasonLabel)
                        if (Review.logModelLabel.length > 0)
                            parts.push(Review.logModelLabel)
                        if (Review.logGeneratedLabel.length > 0)
                            parts.push("生成于 " + Review.logGeneratedLabel)
                        return parts.join(" · ")
                    }
                    // 模型标签含提供商名/模型名（用户可编辑），按纯文本显示。
                    textFormat: Text.PlainText
                    color: Theme.inkFaint
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }

                Item { Layout.preferredHeight: 16 }

                Text {
                    visible: Review.hasClosed && Review.hasLog && !Review.generating
                    Layout.fillWidth: true
                    text: Review.logText
                    color: Theme.ink
                    font.pixelSize: 15
                    lineHeight: 1.55
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                }

                // 新周期已开始提示
                Rectangle {
                    visible: Review.hasClosed && !Review.generating
                    Layout.fillWidth: true
                    Layout.topMargin: 24
                    implicitHeight: 40
                    radius: 10
                    color: Theme.accentTint

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 14
                        spacing: 8
                        Text {
                            text: "新周期已开始"
                            color: Theme.accent
                            font.pixelSize: 12
                            font.weight: Font.DemiBold
                        }
                        Text {
                            // 逾期或系统日期回退到起点之前时 currentOrdinalText 为空，今天已不在这个范围里，
                            // 不能写“今天 · 12/18 – 12/20”。
                            text: (Review.currentOrdinalText.length > 0
                                   ? "今天 " + Review.currentOrdinalText + " 日"
                                   : (Review.overdue ? "已逾期" : "今天不在本周期内")) + " · " + Review.currentRangeLabel
                            color: Theme.inkSoft
                            font.pixelSize: 12
                        }
                        Item { Layout.fillWidth: true }
                    }
                }

                // ── 当前周期状态：不管之前是否结束过周期都要显示 ─────────
                // （首次结算后 hasClosed 恒为 true；若这里再绑 !hasClosed，新周期就永远看不到「结束本周期」。）
                ColumnLayout {
                    visible: !Review.generating
                    Layout.fillWidth: true
                    Layout.topMargin: 22
                    spacing: 8

                    Text {
                        visible: Review.hasClosed
                        text: "当前周期"
                        color: Theme.inkFaint
                        font.pixelSize: 12
                        font.weight: Font.DemiBold
                    }
                    Text {
                        text: !Review.hasTasks ? "这张单还没有任务"
                              : (Review.overdue ? "本周期已逾期"
                                 : (Review.allDone ? "这三天的任务都做完了" : "本周期进行中"))
                        color: Theme.ink
                        font.pixelSize: 17
                        font.weight: Font.DemiBold
                    }
                    Text {
                        visible: !(root.confirmArmed && !Review.overdue)
                        Layout.fillWidth: true
                        text: !Review.hasTasks
                              ? "先去任务页写几条要做的事，写完就可以结束这一轮了"
                              : (Review.overdue
                                 ? (Review.aiConfigured
                                    ? "这一轮超时了，在上面处理卡里选一种方式收尾就行"
                                    : "这一轮超时了，没连模型，会直接用清单写日报收尾")
                                 : (Review.allDone
                                    ? (Review.aiConfigured
                                       ? "都做完啦，点「结束本周期」确认后让 AI 写日报，接着开新一轮"
                                       : "都做完啦，点「结束本周期」确认后会用清单直接写日报，不用连模型")
                                    : "没做完也可以现在结束，剩的会记在日报里，下一轮还能接着做"))
                        color: Theme.inkSoft
                        font.pixelSize: 13
                        wrapMode: Text.Wrap
                        lineHeight: 1.35
                    }
                    Text {
                        visible: Review.hasTasks && !Review.aiConfigured && !root.confirmArmed
                        Layout.fillWidth: true
                        text: "没连模型时到期会自动写清单日报，连了模型时到期要等你点一下才写"
                        color: Theme.inkFaint
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                    }
                    Item { Layout.preferredHeight: 6; visible: !root.confirmArmed || Review.overdue }
                    RowLayout {
                        visible: !root.confirmArmed || Review.overdue
                        spacing: 10
                        PoseButton {
                            objectName: "endCycleOpenButton"
                            visible: Review.hasTasks && !Review.overdue && !Review.generating && !root.confirmArmed
                            text: "结束本周期"
                            variant: "primary"
                            enabled: !Review.generating
                            onClicked: root.openEndCycleConfirm()
                        }
                    }
                    Text {
                        visible: Review.hasTasks && !Review.overdue && !Review.generating && !root.confirmArmed
                        Layout.fillWidth: true
                        text: "做完没做完都能结束，没做完的会留在历史里，下一轮可以再拿"
                        color: Theme.inkFaint
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                    }
                }

                Item { Layout.preferredHeight: 10 }

                // ── v0.14：往期日报（只读，来自本机 unit_logs + cycle_archive） ─────────
                // 最近结束的周期仍在上面作为主日报显示；这里有 2 份以上时才值得展开查看历史。
                ColumnLayout {
                    visible: !Review.generating && Review.historyTotal > 1
                    Layout.fillWidth: true
                    Layout.topMargin: 22
                    spacing: 8

                    Rectangle {
                        Layout.fillWidth: true
                        height: 1
                        color: Theme.line
                    }
                    Text {
                        text: "往期日报"
                        color: Theme.ink
                        font.pixelSize: 16
                        font.weight: Font.DemiBold
                    }
                    Text {
                        Layout.fillWidth: true
                        text: "共 " + Review.historyTotal + " 份记录，点一条在下面看详情，再点收起\n只能看不能改，可搜文字或日期（如 12/18）"
                        color: Theme.inkSoft
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                        textFormat: Text.PlainText
                    }

                    // v0.20：搜索（匹配日报正文或归档任务标题）
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 36
                        radius: 9
                        color: "#FFFFFF"
                        border.width: 1
                        border.color: histSearchInput.activeFocus ? Theme.accent : "#DDD7CA"
                        Behavior on border.color { ColorAnimation { duration: 100 } }

                        TextInput {
                            id: histSearchInput
                            objectName: "historySearchInput"
                            anchors.fill: parent
                            anchors.leftMargin: 11
                            anchors.rightMargin: 34
                            verticalAlignment: TextInput.AlignVCenter
                            font.pixelSize: 13
                            color: Theme.ink
                            selectionColor: Theme.accentSoft
                            selectedTextColor: Theme.ink
                            selectByMouse: true
                            clip: true
                            maximumLength: 60
                            text: Review.historyQuery
                            onTextEdited: Review.setHistoryQuery(text)
                        }
                        Text {
                            anchors.left: parent.left
                            anchors.leftMargin: 11
                            anchors.verticalCenter: parent.verticalCenter
                            visible: histSearchInput.text.length === 0
                                     && histSearchInput.preeditText.length === 0
                                     && !histSearchInput.inputMethodComposing
                            text: "搜往期日报、归档任务或日期…"
                            color: Theme.inkFaint
                            font.pixelSize: 13
                        }
                        Rectangle {
                            visible: histSearchInput.text.length > 0
                            anchors.right: parent.right
                            anchors.rightMargin: 6
                            anchors.verticalCenter: parent.verticalCenter
                            width: 24
                            height: 24
                            radius: 12
                            color: histClearMouse.containsMouse ? "#F1EDE4" : "#00F1EDE4"
                            Text {
                                anchors.centerIn: parent
                                text: "×"
                                color: Theme.inkFaint
                                font.pixelSize: 15
                            }
                            MouseArea {
                                id: histClearMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    histSearchInput.text = ""
                                    Review.setHistoryQuery("")
                                }
                            }
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: Review.historyQuery.length > 0
                        text: "找到 " + Review.historyCount + " 份往期日报"
                        color: Review.historyCount > 0 ? Theme.accent : Theme.inkFaint
                        font.pixelSize: 12
                        textFormat: Text.PlainText
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: Review.historyQuery.length > 0 && Review.historyCount === 0
                        text: "没找到匹配的日报，换个词或清空试试"
                        color: Theme.inkSoft
                        font.pixelSize: 13
                        wrapMode: Text.Wrap
                        textFormat: Text.PlainText
                    }
                    Repeater {
                        model: Review.history
                        delegate: Rectangle {
                            id: histCard
                            objectName: "historyRow"
                            property var h: modelData
                            property bool sel: modelData.id === Review.selectedHistoryId
                            Layout.fillWidth: true
                            implicitHeight: histBody.implicitHeight + 14
                            radius: 10
                            color: histCard.sel ? Theme.accentSoft : "#FFFFFF"
                            border.width: 1
                            border.color: histCard.sel ? Theme.accent : Theme.line

                            ColumnLayout {
                                id: histBody
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.leftMargin: 12
                                anchors.rightMargin: 12
                                anchors.topMargin: 7
                                spacing: 6

                                // 可点区域 = 标题行 + 摘要（点它展开/收起；详情在这下面，不挡「复制这份日报」）
                                Item {
                                    Layout.fillWidth: true
                                    implicitHeight: histHead.implicitHeight

                                    ColumnLayout {
                                        id: histHead
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.top: parent.top
                                        spacing: 2

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8
                                            Text {
                                                text: histCard.sel ? "▾" : "▸"
                                                color: Theme.accent
                                                font.pixelSize: 13
                                                Layout.alignment: Qt.AlignVCenter
                                            }
                                            Text {
                                                text: modelData.rangeLabel
                                                color: Theme.ink
                                                font.pixelSize: 13
                                                font.weight: Font.DemiBold
                                                textFormat: Text.PlainText
                                            }
                                            Text {
                                                visible: (modelData.reasonLabel || "").length > 0
                                                text: modelData.reasonLabel || ""
                                                color: Theme.inkSoft
                                                font.pixelSize: 11
                                                textFormat: Text.PlainText
                                            }
                                            Text {
                                                text: "完成 " + modelData.doneCount + "/" + modelData.totalCount
                                                color: modelData.totalCount > 0 && modelData.doneCount === modelData.totalCount
                                                       ? Theme.accent : Theme.inkFaint
                                                font.pixelSize: 11
                                                font.weight: modelData.totalCount > 0 && modelData.doneCount === modelData.totalCount
                                                             ? Font.DemiBold : Font.Normal
                                            }
                                            Text {
                                                text: modelData.modelLabel
                                                color: Theme.inkFaint
                                                font.pixelSize: 11
                                                elide: Text.ElideRight
                                                Layout.fillWidth: true
                                                textFormat: Text.PlainText
                                            }
                                            Text {
                                                text: modelData.generatedLabel
                                                color: Theme.inkFaint
                                                font.pixelSize: 11
                                            }
                                        }
                                        Text {
                                            Layout.fillWidth: true
                                            text: modelData.summary
                                            color: Theme.inkSoft
                                            font.pixelSize: 12
                                            wrapMode: Text.Wrap
                                            maximumLineCount: 2
                                            elide: Text.ElideRight
                                            textFormat: Text.PlainText
                                        }
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            if (histCard.sel) {
                                                Review.selectHistory(0)
                                            } else {
                                                Review.selectHistory(histCard.h.id)
                                                historyScrollTimer.restart()
                                            }
                                        }
                                    }
                                }

                                // 展开详情（只对选中那条可见）——紧跟在被点的那条下面
                                ColumnLayout {
                                    objectName: "historyDetail"
                                    visible: histCard.sel
                                    Layout.fillWidth: true
                                    Layout.topMargin: 2
                                    spacing: 6

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 8

                                        Text {
                                            text: Review.selectedHistoryRangeLabel
                                                + (Review.selectedHistoryReasonLabel.length > 0 ? " · " + Review.selectedHistoryReasonLabel : "")
                                                + " · " + Review.selectedHistoryModelLabel + " · " + Review.selectedHistoryGeneratedLabel
                                                + (Review.selectedHistoryTasks.length > 0
                                                   ? " · 完成 " + Review.selectedHistoryTasks.filter(function (t) { return t.done }).length + "/" + Review.selectedHistoryTasks.length
                                                   : "")
                                            color: Theme.inkFaint
                                            font.pixelSize: 12
                                            textFormat: Text.PlainText
                                            wrapMode: Text.Wrap
                                            Layout.fillWidth: true
                                        }
                                        PoseButton {
                                            objectName: "historyCopyButton"
                                            text: root.copiedHistory ? "已复制" : "复制这份日报"
                                            variant: "text"
                                            Layout.alignment: Qt.AlignTop
                                            onClicked: root.copyHistoryLog()
                                        }
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: Review.selectedHistoryText
                                        color: Theme.ink
                                        font.pixelSize: 14
                                        lineHeight: 1.45
                                        wrapMode: Text.Wrap
                                        textFormat: Text.PlainText
                                    }
                                    Text {
                                        visible: Review.selectedHistoryTasks.length === 0
                                        text: "这一轮没有留存的任务"
                                        color: Theme.inkFaint
                                        font.pixelSize: 12
                                    }
                                    Text {
                                        visible: Review.selectedHistoryTasks.length > 0
                                        text: "归档任务（" + Review.selectedHistoryTasks.length + " 条）"
                                        color: Theme.inkSoft
                                        font.pixelSize: 12
                                        font.weight: Font.DemiBold
                                    }
                                    Repeater {
                                        model: Review.selectedHistoryTasks
                                        delegate: Text {
                                            Layout.fillWidth: true
                                            text: (modelData.done ? "✓ " : "○ ") + (modelData.displayTitle || modelData.title)
                                                  + (modelData.done && modelData.tag.length > 0 ? "（" + modelData.tag + "）" : "")
                                                  + (modelData.done ? "" : "（未完成）")
                                                  + (modelData.assistant ? " · 助手生成" : "")
                                                  + (modelData.purpose && modelData.purpose.length > 0 ? "\n　原句：" + modelData.title : "")
                                            color: modelData.done ? Theme.ink : Theme.inkSoft
                                            font.pixelSize: 13
                                            wrapMode: Text.Wrap
                                            textFormat: Text.PlainText
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // 只用于把日报复制到剪贴板；不显示。
    TextEdit {
        id: clip
        visible: false
        readOnly: true
        text: Review.logText
    }

    // v0.20：复制某条往期日报（含归档任务）；不显示。
    TextEdit {
        id: clipHistory
        visible: false
        readOnly: true
    }
}
