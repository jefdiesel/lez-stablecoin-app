import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls

import "chrome"
import "pages"
import "parts"
import "parts/StableText.js" as T

Item {
    id: root

    objectName: "stablecoinApp"

    readonly property var runtime: logos
    readonly property var replica: logos.module("stablecoin_ui")
    readonly property var accountModel: logos.model("stablecoin_ui", "accountModel")
    property bool ready: false
    readonly property var backend: ready ? replica : null

    // "list", "open" or "position"
    property string view: "list"
    property string ownerId: ""
    readonly property var position: {
        for (const candidate of root.backend ? root.backend.positions : [])
            if (candidate.ownerId === root.ownerId) return candidate
        return null
    }

    function show(name, owner) {
        // A finished action's result stays until the user moves on. A failed one stays
        // until it is dismissed.
        if (root.backend && root.backend.flow.state === "done")
            root.runtime.watch(root.backend.dismissFlow(), function() {}, function() {})
        root.ownerId = owner || ""
        root.view = name
        page.contentY = 0
    }

    // Closing continues like any other action: with a preview of what is left.
    function closeAgain() {
        const owner = root.backend.flow.ownerId
        root.runtime.watch(root.backend.dismissFlow(), function() {}, function() {})
        bar.currentIndex = 0
        root.show("position", owner)
        if (root.position)
            positionPage.choose("close")
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.palette.background
    }

    Connections {
        target: logos
        function onViewModuleReadyChanged(moduleName, isReady) {
            if (moduleName === "stablecoin_ui")
                root.ready = isReady && root.replica !== null
        }
    }
    Component.onCompleted: root.ready = root.replica !== null && logos.isViewModuleReady("stablecoin_ui")

    // A locked or different wallet has other positions.
    Connections {
        target: root.backend
        ignoreUnknownSignals: true
        function onIsWalletOpenChanged() { if (!root.backend.isWalletOpen) root.show("list") }
    }

    StableBar {
        id: bar
        anchors { top: parent.top; left: parent.left; right: parent.right }
        backend: root.backend
        accountModel: root.accountModel
        runtime: root.runtime
        onCurrentIndexChanged: page.contentY = 0
    }

    StableScroll {
        id: page
        objectName: "stablePage"
        anchors { top: bar.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }

        LogosNotice {
            Layout.fillWidth: true
            objectName: "stableOffline"
            shown: root.backend !== null && root.backend.isWalletOpen && root.backend.sequencerAddr !== "" && !root.backend.sequencerReachable
            severity: LogosNotice.Error
            message: qsTr("Can't reach the network.")
        }
        StableNotices {
            Layout.fillWidth: true
            protocol: root.backend ? root.backend.protocol : ({})
            error: root.backend ? root.backend.protocolError : ""
        }
        StableFlow {
            flow: root.backend ? root.backend.flow : ({})
            privatePosition: root.backend !== null && ((root.backend.privateFunds || {}).owners || []).indexOf(flow.ownerId) >= 0
            onDismissed: root.runtime.watch(root.backend.dismissFlow(), function() {}, function() {})
            onResumeRequested: root.closeAgain()
            onStopRequested: root.runtime.watch(root.backend.stopWaiting(), function() {}, function() {})
        }

        LogosNotice {
            objectName: "stableLeftBehind"
            Layout.fillWidth: true
            shown: message !== ""
            severity: LogosNotice.Info
            message: root.backend ? T.leftBehind(root.backend.flow, root.backend.privateFunds) : ""
        }

        StableProving {
            Layout.fillWidth: true
            since: root.backend ? root.backend.provingSince : ""
            usual: root.backend ? root.backend.proofSeconds : 0
        }
        StableFinish {
            id: finish
            Layout.fillWidth: true
            visible: bar.currentIndex === 0 && root.view === "list" && ownerId !== ""
            backend: root.backend
            runtime: root.runtime
        }

        // Here as well as beside every button that sends: the first thing seen after a start.
        StableEarlier {
            Layout.fillWidth: true
            // Moving money to private sends as well, and is refused until the notice is read.
            shown: (bar.currentIndex === 0 && root.view === "list") || bar.currentIndex === 1
            backend: root.backend
        }
        StablePositionsPage {
            Layout.fillWidth: true
            visible: bar.currentIndex === 0 && root.view === "list"
            windowClass: page.windowClass
            backend: root.backend
            runtime: root.runtime
            onClaimStarted: page.contentY = 0
            onOpenRequested: {
                openPage.reset()
                root.show("open")
            }
            onSelected: function(ownerId) { root.show("position", ownerId) }
            onResumeRequested: function(begun) {
                if (begun.operation === "close" && begun.hasPosition !== true) {
                    finish.ask("close", begun.ownerId)
                } else if (begun.operation === "close") {
                    root.show("position", begun.ownerId)
                    positionPage.choose("close")
                } else if (begun.hasPosition === true) {
                    root.show("position", begun.ownerId)
                    positionPage.choose("mint", begun.stablecoinAmount)
                } else {
                    openPage.resume(begun)
                    root.show("open")
                }
            }
            onTakeBackRequested: function(ownerId) { finish.ask("hide", ownerId) }
            onLeaveRequested: function(ownerId) { root.runtime.watch(root.backend.dismissUnfinished(ownerId), function() {}, function() {}) }
        }
        StableOpenPage {
            id: openPage
            Layout.fillWidth: true
            visible: bar.currentIndex === 0 && root.view === "open"
            windowClass: page.windowClass
            backend: root.backend
            runtime: root.runtime
            onCanceled: root.show("list")
            onStarted: function(ownerId) { root.show("position", ownerId) }
            onExplained: function(notice) { page.show(notice) }
        }
        StablePositionPage {
            id: positionPage
            Layout.fillWidth: true
            visible: bar.currentIndex === 0 && root.view === "position"
            windowClass: page.windowClass
            backend: root.backend
            runtime: root.runtime
            ownerId: root.ownerId
            position: root.position
            onBack: root.show("list")
            onReveal: function(item) { page.reveal(item) }
            onExplained: function(notice) { page.show(notice) }
            onToTop: page.contentY = 0
        }
        StablePrivacyPage {
            Layout.fillWidth: true
            visible: bar.currentIndex === 1
            windowClass: page.windowClass
            backend: root.backend
            runtime: root.runtime
            onStarted: page.contentY = 0
        }
        StableProtocolPage {
            Layout.fillWidth: true
            visible: bar.currentIndex === 2
            windowClass: page.windowClass
            backend: root.backend
            runtime: root.runtime
        }
    }
}
