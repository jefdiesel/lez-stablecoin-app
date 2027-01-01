import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls

import "StableText.js" as T

// Brings what an account still holds back to private accounts, when there is no position on
// it: an opening that was given up, or the end of a closing.
StableCard {
    id: root

    property var backend: null
    property var runtime: null
    property string operation: ""
    property string ownerId: ""
    property var plan: null
    property bool working: false
    property string problem: ""

    objectName: "stableFinish"
    title: operation === "close" ? qsTr("Finish closing") : qsTr("Take it back")

    function request() { return { operation: root.operation, ownerId: root.ownerId, fromPrivate: true, isClosed: root.operation === "close" } }
    function ask(name, owner) {
        root.operation = name
        root.ownerId = T.clean(owner)
        root.plan = null
        root.problem = ""
        root.working = true
        root.runtime.watch(root.backend.estimateFee(root.request()), function(result) {
            root.working = false
            if (result.status === "ok")
                root.plan = result
            else
                root.problem = T.explain(result.error, result.shortBy)
        }, function() {
            root.working = false
            root.problem = T.explain("account_read_failed")
        })
    }
    function send() {
        root.problem = ""
        root.working = true
        const asked = Object.assign(root.request(), { agreedFee: T.priceOf(root.plan), earlier: (root.backend.earlierTransactions || []).length })
        root.runtime.watch(root.backend.startOperation(asked), function(result) {
            root.working = false
            if (result.status === "ok") {
                root.ownerId = ""
                return
            }
            // The new price, and then the button again.
            if (T.clean(result.error) === "fee_rose")
                root.ask(root.operation, root.ownerId)
            root.problem = T.explain(result.error, result.shortBy)
        }, function(error) {
            root.working = false
            root.problem = String(error)
        })
    }

    LogosSpinner {
        visible: root.working
        running: visible
        Accessible.name: qsTr("Calculating")
    }
    LogosText {
        Layout.fillWidth: true
        visible: root.plan !== null && root.plan.steps.length === 0
        wrapMode: Text.WordWrap
        text: qsTr("Nothing worth moving is left on it.")
    }
    StablePrivateSteps {
        Layout.fillWidth: true
        visible: root.plan !== null && root.plan.steps.length > 0
        steps: root.plan ? root.plan.steps : []
        money: root.plan
        proofSeconds: root.backend ? root.backend.proofSeconds : 0
        programsKnown: !root.backend || root.backend.protocol.programsKnown !== false
    }
    LogosNotice {
        Layout.fillWidth: true
        shown: root.problem !== ""
        severity: LogosNotice.Error
        message: root.problem
    }
    LogosButtonRow {
        Layout.fillWidth: true
        leftActions: [
            LogosButton {
                objectName: "stableFinishCancel"
                text: qsTr("Cancel")
                onClicked: root.ownerId = ""
            }
        ]
        rightActions: [
            LogosButton {
                objectName: "stableFinishSubmit"
                variant: LogosButton.Variant.Primary
                enabled: root.plan !== null && !root.working
                text: root.working ? qsTr("Checking…") : root.plan !== null && root.plan.steps.length === 0 ? qsTr("Remove it from the list") : qsTr("Move it to private")
                onClicked: root.send()
            }
        ]
    }
}
