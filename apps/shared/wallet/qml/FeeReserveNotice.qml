import QtQuick

import Logos.Controls

// Says before a move that the account will hold too little afterwards to pay network fees. The
// wallet takes an account as fee payer only from `minimum` on. Silent for one that can't pay now.
LogosNotice {
    id: root

    // Decimal strings of the network's own token: what the account holds, what goes, and the fee if
    // this account pays it.
    property string held: ""
    property string moves: ""
    property string fee: ""
    // MIN_FEE_RESERVE in src/WalletProvider.h.
    readonly property string minimum: "16000008"

    function isLess(a, b) {
        return a.length !== b.length ? a.length < b.length : a < b
    }
    function plain(text) {
        return /^[0-9]+$/.test(text) ? text.replace(/^0+(?=[0-9])/, "") : ""
    }
    // a + b. The amounts go beyond what a number holds exactly.
    function sum(a, b) {
        let result = "", carry = 0
        for (let i = 1; i <= Math.max(a.length, b.length) || carry > 0; ++i) {
            const digit = Number(a.charAt(a.length - i)) + Number(b.charAt(b.length - i)) + carry
            result = String(digit % 10) + result
            carry = digit > 9 ? 1 : 0
        }
        return plain(result)
    }

    shown: {
        const before = plain(held), gone = plain(moves)
        if (before === "" || gone === "" || gone === "0" || isLess(before, minimum))
            return false
        return isLess(before, sum(sum(gone, plain(fee) || "0"), minimum))
    }
    severity: LogosNotice.Warning
    title: qsTr("This account can't pay network fees afterwards")
    message: qsTr("The wallet needs 16,000,008 on an account to pay with it, and less would stay. Move less, or keep another public account that can pay.")
}
