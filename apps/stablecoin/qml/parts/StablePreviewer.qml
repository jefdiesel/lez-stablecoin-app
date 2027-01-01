import QtQuick

import "StableText.js" as T

// Asks the module what an operation would do, shortly after the inputs stop changing,
// then asks the wallet what it would cost. Answers to old questions are dropped.
QtObject {
    id: root

    property var backend: null
    property var runtime: null
    // The question, or null when there is nothing to ask yet.
    property var request: null

    property var preview: null
    property string error: ""
    property string reason: ""
    property string fee: ""
    property string feeNote: ""
    property bool estimating: false
    // Of the private way: its transactions, and what goes to the position's account for fees.
    property var steps: []
    property var money: null
    // What the person sees of the price. The backend asks again before it takes much more.
    property var agreedFee: ({})
    // The request that `preview` answers. Only that one may be submitted.
    property var answered: null
    // Set once the wallet has answered as well, whatever it said.
    property bool tested: false
    readonly property bool ready: answered !== null && tested && preview !== null
        && preview.allowed === true && !preview.violationLater
    // Nothing more is coming for this question.
    readonly property bool settled: tested || error !== "" || (preview !== null && preview.allowed !== true)
    readonly property bool loading: request !== null && answered === null && error === ""

    property int serial: 0

    // Waiting for the answer to `request`. A second question would throw the first one away.
    property bool asking: false

    onRequestChanged: ask()

    // The question stays the same while nobody types, so without this a form would stay shut
    // after one read that failed.
    property Timer again: Timer {
        interval: 5000
        repeat: true
        running: root.request !== null && !root.asking
            && (root.error === "account_read_failed" || root.error === "backend_error")
        onTriggered: root.send()
    }

    function ask() {
        root.asking = false
        ++root.serial
        root.answered = null
        root.preview = null
        root.error = ""
        root.reason = ""
        root.fee = ""
        root.feeNote = ""
        root.estimating = false
        root.tested = false
        root.steps = []
        root.money = null
        root.agreedFee = ({})
        if (root.request && root.backend && root.runtime)
            delay.restart()
        else
            delay.stop()
    }

    property Timer delay: Timer {
        interval: 300
        onTriggered: root.send()
    }

    function send() {
        const asked = root.request
        const serial = root.serial
        if (!asked || !root.backend)
            return
        root.asking = true
        root.runtime.watch(root.backend.previewOperation(asked.preview || asked), function(result) {
            if (serial !== root.serial)
                return
            root.asking = false
            if (result.status !== "ok") {
                root.error = result.error || "backend_error"
                return
            }
            root.error = ""
            root.preview = result.preview
            root.answered = asked
            if (result.preview.allowed)
                root.askFee(asked, serial)
        }, function(failure) {
            if (serial !== root.serial)
                return
            root.asking = false
            root.error = "backend_error"
        })
    }

    // What startOperation takes: the request, and what the user saw when they agreed.
    function agreed() {
        return Object.assign({}, root.answered, { shown: root.preview, agreedFee: root.agreedFee, earlier: (root.backend.earlierTransactions || []).length })
    }

    // The answer startOperation gave instead of sending, in place of the one shown.
    function replace(preview) {
        const asked = root.request
        ++root.serial
        root.asking = false
        root.preview = preview
        root.answered = asked
        root.error = ""
        root.reason = ""
        root.tested = false
        if (preview.allowed)
            root.askFee(asked, root.serial)
    }

    function askFee(asked, serial) {
        root.estimating = true
        root.runtime.watch(root.backend.estimateFee(asked), function(result) {
            if (serial !== root.serial)
                return
            root.estimating = false
            root.tested = true
            if (asked.fromPrivate === true) {
                root.steps = result.steps || []
                root.money = result.status === "ok" ? result : null
                root.fee = String(result.fees || result.estimatedFee || "")
                root.agreedFee = T.priceOf(result)
                if (result.status !== "ok") {
                    root.error = String(result.error || "backend_error")
                    root.reason = String(result.shortBy || "")
                    root.answered = null
                } else if (root.fee !== "" && result.transactions !== "1") {
                    root.feeNote = qsTr("The fee is for all %1 transactions together.").arg(result.transactions)
                }
                return
            }
            if (result.error === "wallet_cannot_sign") {
                root.error = result.error
                root.answered = null
                return
            }
            if (result.status !== "ok") {
                root.feeNote = T.explain(result.error, result.reason)
                return
            }
            // The wallet tried it out. Sending it would cost the fee and change nothing.
            if (result.wouldRevert === true) {
                root.error = "trial_failed"
                root.reason = String(result.revertReason || "")
                root.answered = null
                return
            }
            root.fee = String(result.fees || result.estimatedFee || "")
            if (root.fee !== "" && result.transactions !== "1")
                root.feeNote = (result.fees
                    ? qsTr("The fee is for all %1 transactions together. The first was tried out, the others are estimated from it.")
                    : qsTr("The fee is for the first of %1 transactions; the others have fees of their own.")).arg(result.transactions)
        }, function() {
            if (serial !== root.serial)
                return
            root.estimating = false
            // Nobody can agree to a price that isn't there. It is asked again by itself.
            if (asked.fromPrivate === true) {
                root.error = "account_read_failed"
                root.answered = null
                return
            }
            root.tested = true
            root.feeNote = qsTr("The wallet didn't answer, so the fee is unknown.")
        })
    }
}
