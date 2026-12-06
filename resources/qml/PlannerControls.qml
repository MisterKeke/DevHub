import QtQuick
import QtQuick.Controls

QtObject {
    // Keep every Planner control on the same palette, including popup content.
    component PlannerButton: Button {
        required property var plannerStyle
        font.family: control.plannerStyle.fontFamily
        id: control
        property bool primary: false
        property bool destructive: false
        property bool compact: false
        implicitHeight: compact ? 28 : 34
        implicitWidth: Math.max(compact ? 28 : 78, implicitContentWidth + leftPadding + rightPadding)
        leftPadding: compact ? 6 : 12
        rightPadding: leftPadding
        topPadding: 6; bottomPadding: 6
        hoverEnabled: true
        opacity: enabled ? 1 : 0.45
        contentItem: Text {
            font.family: control.plannerStyle.fontFamily
            text: control.text
            color: control.primary ? control.plannerStyle.onAccent : control.destructive ? control.plannerStyle.error : control.plannerStyle.text
            font.pixelSize: 11; font.weight: Font.Medium
            horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        background: Rectangle {
            radius: 0
            color: control.primary ? (control.down ? Qt.darker(control.plannerStyle.accent, 1.15) : control.hovered ? control.plannerStyle.accentHover : control.plannerStyle.accent)
                   : control.down ? control.plannerStyle.activeSurface : control.hovered ? control.plannerStyle.hoverSurface : control.compact ? "transparent" : control.plannerStyle.surface
            border.width: control.visualFocus ? 2 : 1
            border.color: control.visualFocus || control.hovered ? control.plannerStyle.info : control.destructive ? control.plannerStyle.error : control.primary ? control.plannerStyle.accent : control.compact ? "transparent" : control.plannerStyle.borderStrong
        }
    }

    component PlannerField: TextField {
        required property var plannerStyle
        font.family: control.plannerStyle.fontFamily
        id: control
        implicitHeight: 36
        implicitWidth: 180
        leftPadding: 10; rightPadding: 10
        color: control.plannerStyle.text; placeholderTextColor: control.plannerStyle.muted
        selectionColor: control.plannerStyle.accent; selectedTextColor: control.plannerStyle.onAccent
        font.pixelSize: 12
        selectByMouse: true
        opacity: enabled ? 1 : 0.45
        background: Rectangle {
            radius: 0; color: control.plannerStyle.surface
            border.width: control.activeFocus ? 2 : 1
            border.color: control.activeFocus ? control.plannerStyle.info : control.plannerStyle.borderStrong
        }
    }

    component PlannerTextArea: TextArea {
        required property var plannerStyle
        font.family: control.plannerStyle.fontFamily
        id: control
        padding: 10
        color: control.plannerStyle.text; placeholderTextColor: control.plannerStyle.muted
        selectionColor: control.plannerStyle.accent; selectedTextColor: control.plannerStyle.onAccent
        font.pixelSize: 12
        selectByMouse: true
        wrapMode: TextEdit.Wrap
        background: Rectangle {
            radius: 0; color: control.plannerStyle.surface
            border.width: control.activeFocus ? 2 : 1
            border.color: control.activeFocus ? control.plannerStyle.info : control.plannerStyle.borderStrong
        }
    }

    component PlannerComboBox: ComboBox {
        required property var plannerStyle
        font.family: control.plannerStyle.fontFamily
        id: control
        implicitHeight: 36
        implicitWidth: 160
        leftPadding: 10; rightPadding: 30
        hoverEnabled: true
        opacity: enabled ? 1 : 0.45
        contentItem: Text {
            font.family: control.plannerStyle.fontFamily
            text: control.displayText; color: control.plannerStyle.text; font.pixelSize: 12
            verticalAlignment: Text.AlignVCenter; elide: Text.ElideRight
        }
        indicator: Canvas {
            width: 12; height: 10
            x: control.width - width - 11; y: (control.height - height) / 2
            property color strokeColor: control.plannerStyle.secondary
            onStrokeColorChanged: requestPaint()
            onPaint: {
                var context = getContext("2d")
                context.clearRect(0, 0, width, height)
                context.beginPath()
                context.moveTo(2, 3); context.lineTo(6, 7); context.lineTo(10, 3)
                context.lineWidth = 1.5; context.strokeStyle = strokeColor
                context.stroke()
            }
        }
        background: Rectangle {
            radius: 0; color: control.down ? control.plannerStyle.activeSurface : control.hovered ? control.plannerStyle.hoverSurface : control.plannerStyle.surface
            border.width: control.visualFocus ? 2 : 1
            border.color: control.visualFocus ? control.plannerStyle.info : control.plannerStyle.borderStrong
        }
        delegate: ItemDelegate {
            font.family: control.plannerStyle.fontFamily
            required property var model
            required property int index
            width: ListView.view.width; height: 34
            highlighted: control.highlightedIndex === index
            hoverEnabled: true
            contentItem: Text {
                font.family: control.plannerStyle.fontFamily
                text: control.textRole ? model[control.textRole] : model.modelData
                color: control.plannerStyle.text; font.pixelSize: 12
                verticalAlignment: Text.AlignVCenter; elide: Text.ElideRight
            }
            background: Rectangle { radius: 0; color: parent.highlighted || parent.hovered ? control.plannerStyle.activeSurface : "transparent" }
        }
        popup: Popup {
            y: control.height + 4; width: control.width
            implicitHeight: Math.min(280, contentItem.implicitHeight + topPadding + bottomPadding)
            padding: 4; margins: 12
            contentItem: ListView {
                clip: true; implicitHeight: contentHeight
                model: control.popup.visible ? control.delegateModel : null
                currentIndex: control.highlightedIndex; highlightMoveDuration: 0
                ScrollIndicator.vertical: ScrollIndicator {}
            }
            background: Rectangle { radius: 0; color: control.plannerStyle.panel; border.color: control.plannerStyle.borderStrong }
        }
    }

    component PlannerCheckBox: CheckBox {
        required property var plannerStyle
        font.family: control.plannerStyle.fontFamily
        id: control
        implicitHeight: Math.max(30, implicitContentHeight + topPadding + bottomPadding)
        spacing: 8; padding: 4
        opacity: enabled ? 1 : 0.45
        indicator: Rectangle {
            implicitWidth: 18; implicitHeight: 18
            x: control.leftPadding; y: (control.height - height) / 2
            radius: 0; color: control.checked ? control.plannerStyle.accent : control.plannerStyle.surface
            border.width: control.visualFocus ? 2 : 1
            border.color: control.visualFocus ? control.plannerStyle.info : control.checked ? control.plannerStyle.accent : control.plannerStyle.borderStrong
            Text { font.family: control.plannerStyle.fontFamily; anchors.centerIn: parent; text: "✓"; visible: control.checked; color: control.plannerStyle.onAccent; font.pixelSize: 13 }
        }
        contentItem: Text {
            font.family: control.plannerStyle.fontFamily
            text: control.text; color: control.plannerStyle.secondary; font.pixelSize: 12
            leftPadding: control.indicator.width + control.spacing
            verticalAlignment: Text.AlignVCenter; wrapMode: Text.WordWrap
        }
    }

    component PlannerDialog: Dialog {
        required property var plannerStyle
        font.family: control.plannerStyle.fontFamily
        id: control
        property real preferredWidth: 560
        property real preferredHeight: 0
        parent: Overlay.overlay
        anchors.centerIn: parent
        // The shell creates its overlay before the host window receives a size.
        // Preserve a usable width during construction so wrapped text can be measured.
        width: parent && parent.width > 0 ? Math.min(preferredWidth, Math.max(0, parent.width - 32)) : preferredWidth
        height: parent && parent.height > 0 ? Math.min(preferredHeight > 0 ? preferredHeight : implicitHeight, Math.max(0, parent.height - 32)) : preferredHeight > 0 ? preferredHeight : implicitHeight
        padding: 18; spacing: 12
        palette.window: control.plannerStyle.panel
        palette.text: control.plannerStyle.text
        palette.buttonText: control.plannerStyle.text
        palette.base: control.plannerStyle.surface
        palette.button: control.plannerStyle.surface
        palette.highlight: control.plannerStyle.accent
        palette.dark: control.plannerStyle.border
        background: Rectangle { color: control.plannerStyle.panel; radius: 0; border.color: control.plannerStyle.borderStrong }
        header: Label {
            font.family: control.plannerStyle.fontFamily
            text: control.title; color: control.plannerStyle.text
            font.pixelSize: 16; font.weight: Font.DemiBold
            wrapMode: Text.WordWrap
            leftPadding: 18; rightPadding: 18; topPadding: 18; bottomPadding: 2
        }
        footer: DialogButtonBox {
            visible: count > 0
            padding: 18; topPadding: 6; spacing: 8
            alignment: Qt.AlignRight
            delegate: PlannerButton {
                plannerStyle: control.plannerStyle
                primary: DialogButtonBox.buttonRole === DialogButtonBox.AcceptRole || DialogButtonBox.buttonRole === DialogButtonBox.YesRole
                destructive: DialogButtonBox.buttonRole === DialogButtonBox.DestructiveRole
            }
            background: Item {}
        }
        Overlay.modal: Rectangle { color: "#99000000" }
    }

    component PlannerProgressBar: ProgressBar {
        required property var plannerStyle
        id: control
        implicitHeight: 6
        background: Rectangle { implicitHeight: 6; implicitWidth: 100; radius: 0; color: control.plannerStyle.surface }
        contentItem: Item {
            Rectangle { width: control.visualPosition * parent.width; height: parent.height; radius: 0; color: control.plannerStyle.success }
        }
    }
}
