import QtQuick
import QtQuick.Controls
import POSE

// 设置表单里的单行输入框：暖白底、圆角、聚焦时松绿描边。
// text 是普通属性：由父组件在进入编辑时显式 set；用户输入通过 edited 信号回传。
// 不在内部做双向绑定，避免“输入一次后绑定被破坏、再编辑另一项时残留旧值”。
Rectangle {
    id: root

    property alias text: input.text
    property string placeholder: ""
    property bool password: false

    signal edited()

    implicitHeight: 40
    radius: 10
    color: "#FFFFFF"
    border.width: 1
    border.color: input.activeFocus ? Theme.accent : "#DDD7CA"
    Behavior on border.color { ColorAnimation { duration: 100 } }

    TextInput {
        id: input
        anchors.fill: parent
        anchors.leftMargin: 12
        anchors.rightMargin: 12
        verticalAlignment: TextInput.AlignVCenter
        font.pixelSize: 14
        color: Theme.ink
        selectionColor: Theme.accentSoft
        selectedTextColor: Theme.ink
        echoMode: root.password ? TextInput.Password : TextInput.Normal
        selectByMouse: true
        clip: true
        onTextEdited: root.edited()
    }

    Text {
        anchors.fill: parent
        anchors.leftMargin: 12
        anchors.rightMargin: 12
        verticalAlignment: Text.AlignVCenter
        visible: input.text.length === 0 && input.preeditText.length === 0
                 && !input.inputMethodComposing
        text: root.placeholder
        color: Theme.inkFaint
        font.pixelSize: 14
        elide: Text.ElideRight
    }
}
