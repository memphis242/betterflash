import QtQuick
Text {
    property string markdown: ""
    property string mediaRoot: ""
    property real baseFontSize: 15
    text: markdown
    wrapMode: Text.Wrap
}
