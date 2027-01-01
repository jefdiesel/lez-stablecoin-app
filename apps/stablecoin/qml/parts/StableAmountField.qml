import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls
import Logos.Layouts

import "StableText.js" as T

// A whole number of units. `amount` is digits only, or empty while it isn't a number.
LogosFormField {
    id: root

    property string fieldName: ""
    property string hint: ""
    property string maximum: ""
    property string maximumText: qsTr("Max")
    readonly property string amount: T.digitsOf(field.text)
    readonly property bool invalid: field.text.trim() !== "" && amount === ""

    function set(value) {
        field.text = T.group(value)
        field.textInput.cursorPosition = 0
    }
    function clear() { field.text = "" }

    Layout.fillWidth: true
    help: invalid ? "" : T.breakable(hint)
    error: invalid ? qsTr("Enter a whole number, like 1234567 or 1,234,567. There are no fractions of a unit.") : ""

    GridLayout {
        // On a phone the button goes below, so that a long amount fits.
        columns: root.width < 300 ? 1 : 2
        columnSpacing: Theme.spacing.small
        rowSpacing: Theme.spacing.small

        LogosTextField {
            id: field
            objectName: root.fieldName
            Layout.fillWidth: true
            placeholderText: "0"
            Accessible.name: root.label
            // Separators are added when the field is left, never while typing in it. What doesn't fit
            // is then cut off at the end: an amount without its first digits reads as another one.
            textInput.onActiveFocusChanged: if (!textInput.activeFocus && root.amount !== "") root.set(root.amount)
            textInput.inputMethodHints: Qt.ImhDigitsOnly
        }

        LogosButton {
            objectName: root.fieldName + "Max"
            visible: root.maximum !== ""
            enabled: !T.isZero(root.maximum)
            text: root.maximumText
            Accessible.name: qsTr("%1: use %2").arg(root.label).arg(T.group(root.maximum))
            onClicked: root.set(root.maximum)
        }
    }
}
