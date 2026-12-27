import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import POSE
import POSE.App 1.0

// 「日历」模块（v0.12）：月视图（周一起始、含相邻月灰日、农历/节气/节日小字、今天高亮、标记圆点）
// + 右侧选中日期面板（标记 / 取消 / 该日全部标记 / 所有标记）。
// 交互：点日期选中 → 点「＋ 标记」→ 写事项 →（可选）点「重复：…」选 不重复/每年重复/每月重复/每周重复
//       → 点「标记」/回车。不重复的标记只加在今天或之后（过去日期只读）；重复标记从起始日期起算。
// 最近一个未到节点仍由首页顶部 NextImportantBanner 展示；没有未到节点时首页不显示任何东西。
Item {
    id: root

    property int viewYear: ImportantDates.todayYear
    property int viewMonth: ImportantDates.todayMonth
    property string selectedIso: ImportantDates.todayIso
    property bool marking: false
    property int repeatKind: 0          // 0 不重复 / 1 每年 / 2 每月 / 3 每周（与后端一致）
    property bool repeatChoicesOpen: false
    // v0.20：已有标记的「修改 / 删除」——点某条标记弹出小操作区；修改在原表单里进行。
    property bool editingMark: false      // 正在修改已有标记（而非新增）
    property int editingMarkId: 0
    property string editingStartIso: ""   // 修改时的「起始日期」输入（YYYY-MM-DD）
    property int activeMarkId: 0          // 当前选中的标记（高亮 + 弹出操作区）

    // 读取 revision 让绑定随事件/今天变化刷新；读 selectedIso 让绑定随选中日期刷新。
    property var cells: {
        var rev = ImportantDates.revision
        return ImportantDates.monthCells(viewYear, viewMonth)
    }
    property var selectedInfo: {
        var rev = ImportantDates.revision
        var iso = selectedIso
        return ImportantDates.dayInfo(parseInt(iso.substring(0, 4)),
                                      parseInt(iso.substring(5, 7)),
                                      parseInt(iso.substring(8, 10)))
    }
    property var selectedEvents: {
        var rev = ImportantDates.revision
        var iso = selectedIso
        return ImportantDates.eventsOn(parseInt(iso.substring(0, 4)),
                                       parseInt(iso.substring(5, 7)),
                                       parseInt(iso.substring(8, 10)))
    }

    readonly property string errorText: ImportantDates.error
    readonly property string noticeText: ImportantDates.notice
    readonly property string selectedDateText: selectedInfo.dateText || ""
    readonly property string selectedWeekday: selectedInfo.weekdayText || ""
    readonly property string selectedDetail: selectedInfo.detail || ""
    readonly property bool selectedIsPast: selectedInfo.isPast === true
    readonly property int eventTotal: ImportantDates.events.length
    readonly property string monthTitle: viewYear + "年" + viewMonth + "月"

    Component.onCompleted: {
        // 开发/截图用：--ui-calendar-action=<id> 打开某条标记的小操作区（普通启动该值为 0）。
        if (typeof uiCalendarAction !== "undefined" && uiCalendarAction > 0) {
            Qt.callLater(function() {
                var list = ImportantDates.events
                for (var i = 0; i < list.length; ++i) {
                    if (list[i].id === uiCalendarAction) {
                        root.selectDate(list[i].date, true)
                        root.openMarkActions(null, list[i].id, list[i].title,
                                             list[i].startDate, list[i].repeatKind)
                        break
                    }
                }
            })
        }
    }

    function pad2(n) {
        return n < 10 ? "0" + n : "" + n
    }
    function isoOf(y, m, d) {
        return y + "-" + pad2(m) + "-" + pad2(d)
    }
    function repeatLabel(kind) {
        if (kind === 1)
            return "每年重复"
        if (kind === 2)
            return "每月重复"
        if (kind === 3)
            return "每周重复"
        return "不重复"
    }
    function focusInput() {
        if (marking)
            markInput.forceActiveFocus()
    }
    function selectDate(iso, inMonth) {
        // 切换日期时收起标记表单，避免“看着 A 日期却把事项写到 B 日期”。
        root.marking = false
        root.editingMark = false
        root.editingMarkId = 0
        root.editingStartIso = ""
        root.activeMarkId = 0
        if (markPopup.opened)
            markPopup.close()
        root.repeatKind = 0
        root.repeatChoicesOpen = false
        root.selectedIso = iso
        if (!inMonth) {
            root.viewYear = parseInt(iso.substring(0, 4))
            root.viewMonth = parseInt(iso.substring(5, 7))
        }
        ImportantDates.clearMessages()
    }
    function shiftMonth(delta) {
        var y = root.viewYear
        var m = root.viewMonth + delta
        if (m < 1) {
            m = 12
            y -= 1
        } else if (m > 12) {
            m = 1
            y += 1
        }
        root.viewYear = y
        root.viewMonth = m
        root.marking = false
        root.editingMark = false
        root.editingMarkId = 0
        root.editingStartIso = ""
        root.activeMarkId = 0
        if (markPopup.opened)
            markPopup.close()
        root.repeatKind = 0
        root.repeatChoicesOpen = false
        if (y === ImportantDates.todayYear && m === ImportantDates.todayMonth)
            root.selectedIso = ImportantDates.todayIso
        else
            root.selectedIso = isoOf(y, m, 1)
        ImportantDates.clearMessages()
    }
    function goToday() {
        root.viewYear = ImportantDates.todayYear
        root.viewMonth = ImportantDates.todayMonth
        root.selectedIso = ImportantDates.todayIso
        root.marking = false
        root.editingMark = false
        root.editingMarkId = 0
        root.editingStartIso = ""
        root.activeMarkId = 0
        if (markPopup.opened)
            markPopup.close()
        root.repeatKind = 0
        root.repeatChoicesOpen = false
        ImportantDates.clearMessages()
    }
    function openMark() {
        ImportantDates.clearMessages()
        if (markPopup.opened)
            markPopup.close()
        root.editingMark = false
        root.editingMarkId = 0
        root.editingStartIso = ""
        root.activeMarkId = 0
        markInput.text = ""
        root.repeatKind = 0
        root.repeatChoicesOpen = false
        root.marking = true
        Qt.callLater(function() { markInput.forceActiveFocus() })
    }
    function cancelMark() {
        root.marking = false
        root.editingMark = false
        root.editingMarkId = 0
        root.editingStartIso = ""
        root.activeMarkId = 0
        root.repeatKind = 0
        root.repeatChoicesOpen = false
        markInput.text = ""
        ImportantDates.clearMessages()
    }
    function submitMark() {
        root.repeatChoicesOpen = false
        if (root.editingMark) {
            if (ImportantDates.updateEvent(root.editingMarkId, markInput.text,
                                           root.editingStartIso, root.repeatKind)) {
                root.marking = false
                root.editingMark = false
                root.editingMarkId = 0
                root.editingStartIso = ""
                root.activeMarkId = 0
                root.repeatKind = 0
                markInput.text = ""
            }
            return
        }
        if (ImportantDates.addEvent(markInput.text, root.selectedIso, root.repeatKind)) {
            root.marking = false
            root.repeatKind = 0
            markInput.text = ""
        }
    }
    // v0.20：点已有标记 → 弹出小操作区（修改 / 删除）。
    // anchorItem 是那一行（Item），负责把弹层定位到它旁边；不传则居中显示。
    function openMarkActions(anchorItem, id, title, startDate, repeatKind) {
        ImportantDates.clearMessages()
        root.activeMarkId = id
        markPopup.markId = id
        markPopup.markTitle = title
        markPopup.markDate = startDate
        markPopup.markRepeat = repeatKind
        var px = Math.round((root.width - markPopup.width) / 2)
        var py = Math.round((root.height - markPopup.height) / 2)
        if (anchorItem) {
            var p = anchorItem.mapToItem(root, 0, 0)
            px = Math.round(p.x + anchorItem.width - markPopup.width)
            py = Math.round(p.y + anchorItem.height + 6)
            if (py + markPopup.height > root.height - 10)
                py = Math.round(p.y - markPopup.height - 6)
        }
        px = Math.max(10, Math.min(px, root.width - markPopup.width - 10))
        py = Math.max(10, Math.min(py, root.height - markPopup.height - 10))
        markPopup.x = px
        markPopup.y = py
        markPopup.open()
    }
    // 关闭操作区后清掉高亮（从「修改」进入表单时保留编辑状态）。
    function onMarkPopupClosed() {
        root.activeMarkId = 0
    }
    // v0.20：从操作区点「修改」→ 收起操作区，在右侧表单里改（标题 / 日期 / 重复）。
    function beginEditMark(id, title, startDate, kind) {
        if (markPopup.opened)
            markPopup.close()
        ImportantDates.clearMessages()
        root.editingMark = true
        root.editingMarkId = id
        root.editingStartIso = startDate
        root.activeMarkId = 0
        root.marking = true
        root.repeatKind = kind
        root.repeatChoicesOpen = false
        markInput.text = title
        Qt.callLater(function() {
            markInput.forceActiveFocus()
            markInput.selectAll()
        })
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

        RowLayout {
            anchors.fill: parent
            anchors.margins: 22
            spacing: 22

            // ── 左：月视图 ───────────────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                RowLayout {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 34
                    spacing: 6

                    Text {
                        text: root.monthTitle
                        color: Theme.ink
                        font.pixelSize: 20
                        font.weight: Font.DemiBold
                        Layout.alignment: Qt.AlignVCenter
                    }
                    Item { Layout.fillWidth: true }
                    PoseButton {
                        text: "今天"
                        variant: "text"
                        Layout.alignment: Qt.AlignVCenter
                        enabled: !(root.viewYear === ImportantDates.todayYear
                                   && root.viewMonth === ImportantDates.todayMonth
                                   && root.selectedIso === ImportantDates.todayIso)
                        onClicked: root.goToday()
                    }
                    PoseButton {
                        text: "上月"
                        variant: "soft"
                        Layout.alignment: Qt.AlignVCenter
                        onClicked: root.shiftMonth(-1)
                    }
                    PoseButton {
                        text: "下月"
                        variant: "soft"
                        Layout.alignment: Qt.AlignVCenter
                        onClicked: root.shiftMonth(1)
                    }
                }

                Item { Layout.preferredHeight: 8 }

                Row {
                    id: weekdayRow
                    Layout.fillWidth: true
                    Layout.preferredHeight: 22
                    spacing: 4

                    Repeater {
                        model: ["一", "二", "三", "四", "五", "六", "日"]
                        delegate: Text {
                            width: (weekdayRow.width - 6 * weekdayRow.spacing) / 7
                            height: weekdayRow.height
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            text: modelData
                            color: Theme.inkFaint
                            font.pixelSize: 12
                        }
                    }
                }

                Item { Layout.preferredHeight: 4 }

                Grid {
                    id: dayGrid
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    columns: 7
                    rows: 6
                    columnSpacing: 4
                    rowSpacing: 4

                    Repeater {
                        model: root.cells

                        delegate: Item {
                            id: cellItem
                            readonly property bool selected: modelData.iso === root.selectedIso
                            readonly property bool today: modelData.isToday
                            width: (dayGrid.width - 6 * dayGrid.columnSpacing) / 7
                            height: (dayGrid.height - 5 * dayGrid.rowSpacing) / 6

                            Rectangle {
                                anchors.fill: parent
                                radius: 12
                                color: cellItem.selected ? Theme.accentTint
                                       : (cellMouse.containsMouse ? "#F6F3EC" : "#00FFFDF9")
                                border.width: cellItem.selected ? 1 : 0
                                border.color: "#BFD8CE"
                                Behavior on color { ColorAnimation { duration: 90 } }
                            }

                            Column {
                                anchors.centerIn: parent
                                spacing: 2

                                Item {
                                    width: 28
                                    height: 28
                                    anchors.horizontalCenter: parent.horizontalCenter

                                    Rectangle {
                                        visible: cellItem.today
                                        anchors.fill: parent
                                        radius: 14
                                        color: Theme.accent
                                    }
                                    Text {
                                        anchors.centerIn: parent
                                        text: modelData.day
                                        color: cellItem.today ? "#FFFFFF"
                                               : (cellItem.selected ? Theme.accent
                                                 : (modelData.inMonth ? Theme.ink : Theme.inkFaint))
                                        font.pixelSize: 15
                                        font.weight: (cellItem.today || cellItem.selected)
                                                     ? Font.DemiBold : Font.Medium
                                    }
                                }

                                Text {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    text: modelData.label
                                    color: (modelData.labelKind === "festival"
                                            || modelData.labelKind === "term")
                                           ? Theme.accent : Theme.inkFaint
                                    font.pixelSize: 11
                                    font.weight: (modelData.labelKind === "festival"
                                                  || modelData.labelKind === "term")
                                                 ? Font.DemiBold : Font.Normal
                                    opacity: modelData.inMonth ? 1.0 : 0.42
                                }

                                // 用户标记：一天有 N 个标记就显示最多 3 个圆点（与 iOS 月视图同理）。
                                Row {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    height: 6
                                    spacing: 3
                                    visible: modelData.eventCount > 0

                                    Repeater {
                                        model: Math.min(modelData.eventCount, 3)
                                        delegate: Rectangle {
                                            width: 5
                                            height: 5
                                            radius: 2.5
                                            color: Theme.accent
                                            opacity: modelData.inMonth ? 1.0 : 0.5
                                        }
                                    }
                                }
                            }

                            MouseArea {
                                id: cellMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.selectDate(modelData.iso, modelData.inMonth)
                            }
                        }
                    }
                }
            }

            // ── 右：选中日期 + 标记 + 所有标记 ───────────────────────────
            Rectangle {
                Layout.preferredWidth: 292
                Layout.fillHeight: true
                radius: 14
                color: "#FBF9F4"
                border.width: 1
                border.color: "#F0ECE3"

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 16
                    spacing: 0

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8

                        Text {
                            text: root.selectedDateText
                            color: Theme.ink
                            font.pixelSize: 20
                            font.weight: Font.DemiBold
                            Layout.alignment: Qt.AlignVCenter
                        }
                        Text {
                            text: root.selectedWeekday
                            color: Theme.inkSoft
                            font.pixelSize: 12
                            Layout.alignment: Qt.AlignBottom
                            Layout.bottomMargin: 3
                        }
                        Item { Layout.fillWidth: true }
                        Rectangle {
                            visible: root.selectedInfo.isToday === true
                            Layout.preferredWidth: todayLabel.implicitWidth + 16
                            Layout.preferredHeight: 22
                            radius: 11
                            color: Theme.accentSoft
                            Layout.alignment: Qt.AlignVCenter
                            Text {
                                id: todayLabel
                                anchors.centerIn: parent
                                text: "今天"
                                color: Theme.accent
                                font.pixelSize: 11
                                font.weight: Font.DemiBold
                            }
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        Layout.topMargin: 3
                        text: root.selectedDetail
                        color: Theme.inkSoft
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                        lineHeight: 1.3
                    }

                    Item { Layout.preferredHeight: 12 }

                    // 这一天的标记
                    Text {
                        visible: root.selectedEvents.length > 0
                        text: "这一天的标记"
                        color: Theme.inkFaint
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                    }
                    Item {
                        visible: root.selectedEvents.length > 0
                        Layout.fillWidth: true
                        Layout.topMargin: 5
                        Layout.preferredHeight: Math.min(selCol.implicitHeight, 88)
                        clip: true

                        Flickable {
                            id: selFlick
                            anchors.fill: parent
                            clip: true
                            contentWidth: width
                            contentHeight: selCol.implicitHeight
                            interactive: contentHeight > height
                            boundsBehavior: Flickable.StopAtBounds

                            ScrollBar.vertical: ScrollBar {
                                policy: selFlick.contentHeight > selFlick.height
                                        ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                                width: 6
                            }

                            ColumnLayout {
                                id: selCol
                                width: selFlick.width - 10
                                spacing: 4

                                Repeater {
                                    model: root.selectedEvents

                                    // v0.20：整行可点 → 弹出「修改 / 删除」小操作区（不再有直接删掉的 ×）。
                                    delegate: Rectangle {
                                        id: dayMarkRow
                                        Layout.fillWidth: true
                                        implicitHeight: 34
                                        radius: 9
                                        color: root.activeMarkId === modelData.id
                                               ? Theme.accentTint
                                               : (dayMarkMouse.containsMouse ? "#F4FBF8" : "#FFFFFF")
                                        border.width: 1
                                        border.color: root.activeMarkId === modelData.id
                                                      ? "#BFD8CE" : "#EEEAE0"
                                        Behavior on color { ColorAnimation { duration: 90 } }

                                        RowLayout {
                                            anchors.fill: parent
                                            anchors.leftMargin: 10
                                            anchors.rightMargin: 8
                                            spacing: 6

                                            Text {
                                                Layout.fillWidth: true
                                                text: modelData.title
                                                textFormat: Text.PlainText
                                                color: modelData.upcoming ? Theme.ink : Theme.inkFaint
                                                font.pixelSize: 13
                                                font.weight: Font.Medium
                                                elide: Text.ElideRight
                                                maximumLineCount: 1
                                            }
                                            Rectangle {
                                                visible: modelData.repeatKind !== 0
                                                Layout.preferredWidth: 36
                                                Layout.preferredHeight: 18
                                                radius: 9
                                                color: Theme.accentSoft
                                                Text {
                                                    anchors.centerIn: parent
                                                    text: modelData.repeatText || ""
                                                    color: Theme.accent
                                                    font.pixelSize: 10
                                                    font.weight: Font.DemiBold
                                                }
                                            }
                                            Text {
                                                text: "⋯"
                                                color: dayMarkMouse.containsMouse ? Theme.accent : Theme.inkFaint
                                                font.pixelSize: 15
                                                font.weight: Font.DemiBold
                                            }
                                        }
                                        MouseArea {
                                            id: dayMarkMouse
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: root.openMarkActions(dayMarkRow, modelData.id,
                                                                             modelData.title,
                                                                             modelData.startDate,
                                                                             modelData.repeatKind)
                                        }
                                    }
                                }
                            }
                        }
                    }

                    Text {
                        visible: root.selectedEvents.length === 0 && !root.marking
                        Layout.fillWidth: true
                        Layout.topMargin: 2
                        text: root.selectedIsPast
                              ? "这一天已经过去了"
                              : "这一天还没有标记，点「标记」写一件事"
                        color: Theme.inkFaint
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                        lineHeight: 1.3
                    }

                    Item { Layout.preferredHeight: 10 }

                    PoseButton {
                        visible: !root.marking && !root.selectedIsPast
                        text: "＋ 标记"
                        variant: "primary"
                        onClicked: root.openMark()
                    }

                    // 标记表单（选中日期后点「标记」才出现）
                    ColumnLayout {
                        visible: root.marking
                        Layout.fillWidth: true
                        spacing: 8

                        Text {
                            text: root.editingMark ? "修改标记" : ("标记 " + root.selectedDateText + " · " + root.selectedWeekday)
                            color: Theme.inkSoft
                            font.pixelSize: 12
                            font.weight: Font.DemiBold
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 38
                            radius: 10
                            color: "#FFFFFF"
                            border.width: 1
                            border.color: markInput.activeFocus ? Theme.accent : "#DDD7CA"
                            Behavior on border.color { ColorAnimation { duration: 100 } }

                            TextInput {
                                id: markInput
                                objectName: "markInput"
                                anchors.fill: parent
                                anchors.leftMargin: 12
                                anchors.rightMargin: 12
                                verticalAlignment: TextInput.AlignVCenter
                                font.pixelSize: 14
                                color: Theme.ink
                                selectionColor: Theme.accentSoft
                                selectedTextColor: Theme.ink
                                selectByMouse: true
                                clip: true
                                maximumLength: 60
                                onTextEdited: ImportantDates.clearMessages()
                                onAccepted: root.submitMark()
                            }
                            Text {
                                anchors.left: parent.left
                                anchors.leftMargin: 12
                                anchors.verticalCenter: parent.verticalCenter
                                width: parent.width - 24
                                visible: markInput.text.length === 0
                                         && markInput.preeditText.length === 0
                                         && !markInput.inputMethodComposing
                                text: "写上事项，如 冬至 / 期末考试"
                                color: Theme.inkFaint
                                font.pixelSize: 14
                                elide: Text.ElideRight
                            }
                        }

                        // v0.20：修改已有标记时可以改日期（新建时日期就是选中的那一天，不需要输入）。
                        Rectangle {
                            visible: root.editingMark
                            Layout.fillWidth: true
                            Layout.preferredHeight: 38
                            radius: 10
                            color: "#FFFFFF"
                            border.width: 1
                            border.color: markDateInput.activeFocus ? Theme.accent : "#DDD7CA"
                            Behavior on border.color { ColorAnimation { duration: 100 } }

                            TextInput {
                                id: markDateInput
                                objectName: "markDateInput"
                                anchors.fill: parent
                                anchors.leftMargin: 12
                                anchors.rightMargin: 12
                                verticalAlignment: TextInput.AlignVCenter
                                font.pixelSize: 14
                                color: Theme.ink
                                selectionColor: Theme.accentSoft
                                selectedTextColor: Theme.ink
                                selectByMouse: true
                                clip: true
                                maximumLength: 10
                                inputMask: "9999-99-99"
                                text: root.editingStartIso
                                onTextEdited: root.editingStartIso = text
                                onAccepted: root.submitMark()
                            }
                            Text {
                                anchors.left: parent.left
                                anchors.leftMargin: 12
                                anchors.verticalCenter: parent.verticalCenter
                                width: parent.width - 24
                                visible: markDateInput.text.length === 0
                                         && markDateInput.preeditText.length === 0
                                         && !markDateInput.inputMethodComposing
                                text: "日期（如 2026-12-22）"
                                color: Theme.inkFaint
                                font.pixelSize: 14
                                elide: Text.ElideRight
                            }
                        }
                        Text {
                            visible: root.editingMark
                            Layout.fillWidth: true
                            text: "重复的标记按起始日期往后算"
                            color: Theme.inkFaint
                            font.pixelSize: 11
                            wrapMode: Text.Wrap
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            // 「重复」入口：点开后才显示可选项（不重复 / 每年重复 / 每月重复 / 每周重复）。
                            Rectangle {
                                id: repeatTrigger
                                Layout.preferredHeight: 32
                                Layout.preferredWidth: repeatTriggerText.implicitWidth + 24
                                Layout.alignment: Qt.AlignVCenter
                                radius: 8
                                color: (repeatTriggerMouse.containsMouse || root.repeatChoicesOpen)
                                       ? Theme.accentTint : "#00F2F7F4"
                                border.width: 1
                                border.color: (root.repeatKind !== 0 || root.repeatChoicesOpen)
                                              ? Theme.accent : Theme.line
                                Behavior on color { ColorAnimation { duration: 90 } }

                                Text {
                                    id: repeatTriggerText
                                    anchors.centerIn: parent
                                    text: "重复：" + root.repeatLabel(root.repeatKind)
                                          + (root.repeatChoicesOpen ? " ▴" : " ▾")
                                    color: root.repeatKind !== 0 ? Theme.accent : Theme.inkSoft
                                    font.pixelSize: 12
                                    font.weight: root.repeatKind !== 0 ? Font.DemiBold : Font.Normal
                                }
                                MouseArea {
                                    id: repeatTriggerMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        root.repeatChoicesOpen = !root.repeatChoicesOpen
                                        ImportantDates.clearMessages()
                                    }
                                }
                            }

                            Item { Layout.fillWidth: true }
                            PoseButton {
                                objectName: "markCancelButton"
                                text: "取消"
                                variant: "text"
                                Layout.alignment: Qt.AlignVCenter
                                onClicked: root.cancelMark()
                            }
                            PoseButton {
                                objectName: "markSubmitButton"
                                text: root.editingMark ? "保存修改" : "标记"
                                variant: "soft"
                                Layout.alignment: Qt.AlignVCenter
                                onClicked: root.submitMark()
                            }
                        }

                        // 点「重复」后展开的四个可选项（2×2）。
                        GridLayout {
                            visible: root.repeatChoicesOpen
                            Layout.fillWidth: true
                            Layout.topMargin: 2
                            columns: 2
                            columnSpacing: 6
                            rowSpacing: 6

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 30
                                radius: 9
                                color: root.repeatKind === 0 ? Theme.accent
                                       : (optNoneMouse.containsMouse ? Theme.accentTint : "#FFFFFF")
                                border.width: 1
                                border.color: root.repeatKind === 0 ? Theme.accent : Theme.line
                                Behavior on color { ColorAnimation { duration: 90 } }
                                Text {
                                    anchors.centerIn: parent
                                    text: "不重复"
                                    color: root.repeatKind === 0 ? "#FFFFFF" : Theme.inkSoft
                                    font.pixelSize: 12
                                    font.weight: root.repeatKind === 0 ? Font.DemiBold : Font.Normal
                                }
                                MouseArea {
                                    id: optNoneMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        root.repeatKind = 0
                                        root.repeatChoicesOpen = false
                                        ImportantDates.clearMessages()
                                    }
                                }
                            }
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 30
                                radius: 9
                                color: root.repeatKind === 1 ? Theme.accent
                                       : (optYearlyMouse.containsMouse ? Theme.accentTint : "#FFFFFF")
                                border.width: 1
                                border.color: root.repeatKind === 1 ? Theme.accent : Theme.line
                                Behavior on color { ColorAnimation { duration: 90 } }
                                Text {
                                    anchors.centerIn: parent
                                    text: "每年重复"
                                    color: root.repeatKind === 1 ? "#FFFFFF" : Theme.inkSoft
                                    font.pixelSize: 12
                                    font.weight: root.repeatKind === 1 ? Font.DemiBold : Font.Normal
                                }
                                MouseArea {
                                    id: optYearlyMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        root.repeatKind = 1
                                        root.repeatChoicesOpen = false
                                        ImportantDates.clearMessages()
                                    }
                                }
                            }
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 30
                                radius: 9
                                color: root.repeatKind === 2 ? Theme.accent
                                       : (optMonthlyMouse.containsMouse ? Theme.accentTint : "#FFFFFF")
                                border.width: 1
                                border.color: root.repeatKind === 2 ? Theme.accent : Theme.line
                                Behavior on color { ColorAnimation { duration: 90 } }
                                Text {
                                    anchors.centerIn: parent
                                    text: "每月重复"
                                    color: root.repeatKind === 2 ? "#FFFFFF" : Theme.inkSoft
                                    font.pixelSize: 12
                                    font.weight: root.repeatKind === 2 ? Font.DemiBold : Font.Normal
                                }
                                MouseArea {
                                    id: optMonthlyMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        root.repeatKind = 2
                                        root.repeatChoicesOpen = false
                                        ImportantDates.clearMessages()
                                    }
                                }
                            }
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 30
                                radius: 9
                                color: root.repeatKind === 3 ? Theme.accent
                                       : (optWeeklyMouse.containsMouse ? Theme.accentTint : "#FFFFFF")
                                border.width: 1
                                border.color: root.repeatKind === 3 ? Theme.accent : Theme.line
                                Behavior on color { ColorAnimation { duration: 90 } }
                                Text {
                                    anchors.centerIn: parent
                                    text: "每周重复"
                                    color: root.repeatKind === 3 ? "#FFFFFF" : Theme.inkSoft
                                    font.pixelSize: 12
                                    font.weight: root.repeatKind === 3 ? Font.DemiBold : Font.Normal
                                }
                                MouseArea {
                                    id: optWeeklyMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        root.repeatKind = 3
                                        root.repeatChoicesOpen = false
                                        ImportantDates.clearMessages()
                                    }
                                }
                            }
                        }

                        Text {
                            visible: root.errorText.length > 0
                            Layout.fillWidth: true
                            text: root.errorText
                            textFormat: Text.PlainText
                            color: Theme.danger
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                            lineHeight: 1.3
                        }
                    }

                    // 非表单状态下的错误 / 成功提示
                    Text {
                        visible: root.errorText.length > 0 && !root.marking
                        Layout.fillWidth: true
                        Layout.topMargin: 8
                        text: root.errorText
                        textFormat: Text.PlainText
                        color: Theme.danger
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                        lineHeight: 1.3
                    }
                    Text {
                        visible: root.noticeText.length > 0 && root.errorText.length === 0
                        Layout.fillWidth: true
                        Layout.topMargin: 8
                        text: root.noticeText
                        textFormat: Text.PlainText
                        color: Theme.accent
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                    }

                    // 所有标记（按“下一个 occurrence”排序：未到在前，已过在后）
                    Rectangle {
                        visible: root.eventTotal > 0
                        Layout.fillWidth: true
                        Layout.topMargin: 12
                        Layout.preferredHeight: 1
                        color: Theme.line
                    }
                    RowLayout {
                        visible: root.eventTotal > 0
                        Layout.fillWidth: true
                        Layout.topMargin: 10
                        spacing: 0

                        Text {
                            text: "所有标记"
                            color: Theme.inkFaint
                            font.pixelSize: 11
                            font.weight: Font.DemiBold
                            Layout.fillWidth: true
                        }
                        Text {
                            text: root.eventTotal + " 个"
                            color: Theme.inkFaint
                            font.pixelSize: 11
                        }
                    }
                    Item {
                        visible: root.eventTotal > 0
                        Layout.preferredHeight: 5
                    }
                    Flickable {
                        id: allFlick
                        visible: root.eventTotal > 0
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        contentWidth: width
                        contentHeight: allCol.implicitHeight
                        interactive: contentHeight > height
                        boundsBehavior: Flickable.StopAtBounds

                        ScrollBar.vertical: ScrollBar {
                            policy: allFlick.contentHeight > allFlick.height
                                    ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                            width: 6
                        }

                        ColumnLayout {
                            id: allCol
                            width: allFlick.width - 10
                            spacing: 0

                            Repeater {
                                model: ImportantDates.events

                                delegate: Rectangle {
                                    id: allMarkRow
                                    Layout.fillWidth: true
                                    implicitHeight: 36
                                    radius: 9
                                    color: root.activeMarkId === modelData.id
                                           ? Theme.accentTint
                                           : (allMarkMouse.containsMouse ? "#F7F4EE" : "transparent")
                                    Behavior on color { ColorAnimation { duration: 90 } }

                                    RowLayout {
                                        anchors.fill: parent
                                        anchors.leftMargin: 6
                                        anchors.rightMargin: 6
                                        spacing: 6

                                        Text {
                                            Layout.preferredWidth: 76
                                            text: modelData.dateText
                                            color: modelData.upcoming ? Theme.inkSoft : Theme.inkFaint
                                            font.pixelSize: 11
                                            elide: Text.ElideRight
                                        }
                                        Text {
                                            Layout.fillWidth: true
                                            text: modelData.title
                                            textFormat: Text.PlainText
                                            color: modelData.upcoming ? Theme.ink : Theme.inkFaint
                                            font.pixelSize: 13
                                            font.weight: modelData.isNext ? Font.DemiBold : Font.Normal
                                            elide: Text.ElideRight
                                            maximumLineCount: 1
                                        }
                                        Text {
                                            text: modelData.countdownText
                                            color: modelData.isNext ? Theme.accent : Theme.inkFaint
                                            font.pixelSize: 11
                                            font.weight: modelData.isNext ? Font.DemiBold : Font.Normal
                                        }
                                    }
                                    MouseArea {
                                        id: allMarkMouse
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: root.openMarkActions(allMarkRow, modelData.id,
                                                                         modelData.title,
                                                                         modelData.startDate,
                                                                         modelData.repeatKind)
                                    }
                                }
                            }
                        }
                    }
                    // 没有任何标记时，用这个填充项把上面的内容压在顶部（否则 ColumnLayout 会把剩余高度摊到各项之间）。
                    Item {
                        visible: root.eventTotal === 0
                        Layout.fillHeight: true
                    }
                }
            }
        }
    }

    // v0.20：已有标记的小操作区——点某条标记弹出，给出「修改 / 删除」。
    // 位置贴着被点的那一行（上方或下方，自动避开边缘）；点外面 / Esc 关闭。
    Popup {
        id: markPopup
        objectName: "markActionPopup"
        parent: root
        width: 256
        padding: 0
        modal: false
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        onClosed: root.onMarkPopupClosed()

        property int markId: 0
        property string markTitle: ""
        property string markDate: ""
        property int markRepeat: 0

        background: Rectangle {
            radius: 15
            color: "#FFFFFF"
            border.width: 1
            border.color: "#DCD5C8"
            // 很淡的一层投影，让小区块浮起来。
            Rectangle {
                z: -1
                anchors.fill: parent
                anchors.topMargin: 5
                anchors.leftMargin: 2
                anchors.rightMargin: 2
                radius: 15
                color: "#18000000"
            }
        }

        contentItem: Item {
            implicitWidth: 256
            implicitHeight: popCol.implicitHeight + 30

            ColumnLayout {
                id: popCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.leftMargin: 16
                anchors.rightMargin: 16
                anchors.topMargin: 14
                spacing: 0

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    Text {
                        Layout.fillWidth: true
                        text: markPopup.markTitle
                        textFormat: Text.PlainText
                        color: Theme.ink
                        font.pixelSize: 15
                        font.weight: Font.DemiBold
                        wrapMode: Text.Wrap
                        maximumLineCount: 2
                        elide: Text.ElideRight
                        lineHeight: 1.15
                    }
                    Rectangle {
                        width: 22
                        height: 22
                        radius: 11
                        color: popCloseMouse.containsMouse ? "#F4EEE4" : "#00F4EEE4"
                        Behavior on color { ColorAnimation { duration: 90 } }
                        Text {
                            anchors.centerIn: parent
                            text: "×"
                            color: Theme.inkFaint
                            font.pixelSize: 15
                        }
                        MouseArea {
                            id: popCloseMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: markPopup.close()
                        }
                    }
                }

                Text {
                    Layout.fillWidth: true
                    Layout.topMargin: 5
                    text: markPopup.markDate
                          + (markPopup.markRepeat === 0
                             ? ""
                             : " · " + root.repeatLabel(markPopup.markRepeat))
                    color: Theme.inkSoft
                    font.pixelSize: 12
                    textFormat: Text.PlainText
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.topMargin: 11
                    Layout.preferredHeight: 1
                    color: "#F0ECE3"
                }

                RowLayout {
                    Layout.fillWidth: true
                    Layout.topMargin: 11
                    spacing: 8

                    PoseButton {
                        objectName: "markEditButton"
                        text: "修改"
                        variant: "soft"
                        Layout.fillWidth: true
                        onClicked: {
                            root.beginEditMark(markPopup.markId, markPopup.markTitle,
                                               markPopup.markDate, markPopup.markRepeat)
                        }
                    }
                    PoseButton {
                        objectName: "markDeleteButton"
                        text: "删除"
                        variant: "text"
                        foreground: Theme.danger
                        Layout.fillWidth: true
                        onClicked: {
                            var markId = markPopup.markId
                            if (ImportantDates.removeEvent(markId))
                                markPopup.close()
                        }
                    }
                }
            }
        }
    }
}
