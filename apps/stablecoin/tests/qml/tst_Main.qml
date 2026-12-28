import QtQuick
import QtTest

import "../../qml" as App

// The whole view against a backend with fixed data, on each design system
// scripts/test-apps.sh runs: a property the oldest one lacks fails every page.
Item {
    id: root

    width: 1280
    height: 900

    QtObject {
        id: fake

        property bool isWalletOpen: true
        property bool walletExists: true
        property string walletHome: "/tmp/wallet"
        property string sequencerAddr: "http://127.0.0.1:3040"
        property bool sequencerReachable: true
        property string syncStatus: "synced"
        property string syncError: ""
        property bool initialSync: false
        property bool syncProgressKnown: false
        property string syncCurrentBlock: ""
        property string syncTargetBlock: ""
        property string syncRemainingBlocks: ""
        property string feePayerId: "payer"

        property string protocolError: ""
        property string positionsError: ""
        property bool positionsLoaded: true
        property string behindOwnerId: ""
        property var unreadAccounts: []
        property string warningMarginPercent: "20"
        property var flow: ({})
        property var collateralHoldings: [{ id: "collateralHolding", balance: "5000000" }]
        property var stablecoinHoldings: [{ id: "stablecoinHolding", balance: "1000" }]
        property var protocol: ({})
        property var positions: []

        property var asked: []
        property var started: null
        property var answer: null

        function standing(status, ratio) {
            return { status: status, collateralAmount: "3000", normalizedDebtAmount: "1000", debt: "1", debtText: "1000.000001", debtAmount: "1001", ratioPercent: ratio,
                minimumRatioPercent: "150.00", marginPercent: "10.00", redemptionPriceText: "1", redemptionPriceAtMinimumText: "1.06",
                redemptionPriceRisePercent: "6.66" }
        }
        function position(id, status, ratio) {
            const yes = { allowed: true, reason: "" }
            const limit = { exact: "900", suggested: "899", withMargin: "700", marginPercent: "20.00", allowanceText: "2 minutes" }
            return { ownerId: id, snapshot: { text: "2026-01-01 00:00 UTC" }, standing: standing(status, ratio),
                actions: { deposit: yes, withdraw: yes, mint: yes, repay: yes, close: yes }, mint: limit, withdraw: limit,
                repay: { full: "1001", fullWithAllowance: "1002", allowanceText: "2 minutes" } }
        }
        function state(frozen, feed) {
            return { snapshot: { text: "2026-01-01 00:00 UTC" }, isFrozen: frozen, redemptionPriceText: "1", minimumRatioPercent: "150.00",
                stabilityFeePerYearPercent: "4.84", redemptionRatePerYearPercent: "0.00", minimumDebtAmount: "1000",
                remainingUnderCeiling: "1000000", collateralDefinitionId: "aaaaaaaaaaaaaaaaaaaa", stablecoinDefinitionId: "bbbbbbbbbbbbbbbbbbbb",
                priceFeed: { status: feed, marketPriceText: "1", ageText: "2 days", maximumAgeText: "1 day" },
                actions: { open: { allowed: !frozen, reason: frozen ? "protocol_frozen" : "" } } }
        }

        function prepareOwner() { return "newOwner" }
        function previewOperation(request) { asked.push(request); return answer }
        property var estimate: null
        function estimateFee(request) { return estimate }
        function projectPosition(owner, horizon) {
            return { status: "ok", projection: { points: [{ ratioPercent: "200.00" }, { ratioPercent: "190.00" }], end: standing("healthy", "190.00"),
                horizonText: "30 days", searchedText: "10 years", timeToMinimumMilliseconds: null, reachesMinimumWithinHorizon: false } }
        }
        function startOperation(request) { started = request; return { status: "ok", error: "" } }
        function setWarningMargin(points) { return false }
        function refreshProtocol() {}
        function dismissFlow() { flow = {} }
    }

    QtObject {
        id: logos

        property bool backendReady: true
        signal viewModuleReadyChanged(string moduleName, bool isReady)

        function module(name) { return backendReady ? fake : null }
        function model(name, model) { return null }
        function isViewModuleReady(name) { return backendReady }
        // While `holding`, answers wait here instead of arriving at once.
        property bool holding: false
        property var held: []
        function watch(result, success, failure) {
            if (holding)
                held.push(function() { success(result) })
            else
                success(result)
        }
    }

    Component {
        id: appComponent
        App.Main {}
    }

    TestCase {
        name: "Main"
        when: windowShown

        property var app: null

        function init() {
            logos.backendReady = true
            logos.holding = false
            fake.isWalletOpen = true
            fake.flow = {}
            fake.asked = []
            fake.behindOwnerId = ""
            fake.positionsError = ""
            fake.unreadAccounts = []
            fake.estimate = { status: "ok", estimatedFee: "1234", transactions: "1", wouldRevert: false }
            fake.started = null
            fake.protocol = fake.state(false, "fresh")
            fake.positions = [fake.position("healthyOwner", "healthy", "290.00"), fake.position("riskyOwner", "warning", "160.00")]
            fake.answer = { status: "ok", preview: preview(true, "") }
        }

        function preview(allowed, violation) {
            return { allowed: allowed, violation: violation, violationLater: "", changesNothing: false, needsWarning: false, shortBy: "0",
                warningMarginPercent: "20.00", snapshot: { text: "now" }, before: fake.standing("healthy", "290.00"),
                after: fake.standing("healthy", "250.00"), mint: { exact: "1900", suggested: "1899", withMargin: "1700", marginPercent: "20.00", minimum: "1000", allowanceText: "2 minutes" } }
        }

        function open(width) {
            app = createTemporaryObject(appComponent, root, { "width": width || 1280, "height": 900 })
            verify(app, "Main.qml failed to load")
            tryCompare(app, "ready", logos.backendReady)
            wait(50)
        }

        // Several copies can exist (a page that isn't shown keeps its own): the visible one.
        function shown(name) {
            const search = function(item) {
                if (!item.visible) return null
                if (item.objectName === name) return item
                for (const child of item.children) {
                    const found = search(child)
                    if (found) return found
                }
                return null
            }
            return search(app)
        }
        function press(name) {
            const item = shown(name)
            verify(item, name + " is not shown")
            verify(item.enabled, name + " is disabled")
            item.clicked()
            wait(30)
        }

        function test_loads_before_the_backend_data() { return [{ tag: "phone", width: 390 }, { tag: "tablet", width: 700 }, { tag: "desktop", width: 1280 }] }
        function test_loads_before_the_backend(data) {
            logos.backendReady = false
            open(data.width)
            compare(app.objectName, "stablecoinApp")
            verify(shown("stableEmpty"))
        }

        function test_the_riskiest_position_comes_first() {
            open()
            compare(shown("stablePositionRow").modelData.ownerId, "riskyOwner")
        }

        function test_an_amount_must_be_previewed_before_it_can_be_submitted() {
            open()
            press("stableManage")
            press("stableAction_withdraw")
            verify(!shown("stableOperationSubmit").enabled)
            shown("stableAmount").text = "1,000"
            verify(!shown("stableOperationSubmit").enabled, "no preview yet")
            tryVerify(function() { return shown("stableOperationSubmit").enabled })
            compare(fake.asked[0].collateralAmount, "1000")
            press("stableOperationSubmit")
            compare(fake.started.operation, "withdraw")
            compare(fake.started.ownerId, "riskyOwner")
            compare(fake.started.collateralAmount, "1000")
            compare(typeof fake.started.collateralAmount, "string")
        }

        function test_a_broken_rule_is_named_and_blocks() {
            open()
            fake.answer = { status: "ok", preview: preview(false, "position_undercollateralized") }
            press("stableManage")
            press("stableAction_mint")
            shown("stableAmount").text = "5000"
            tryVerify(function() { return shown("stableOperationError") !== null })
            verify(shown("stableOperationError").message.indexOf("minimum ratio") > 0)
            verify(!shown("stableOperationSubmit").enabled)
        }

        // The exact maximum passes now and fails by the time the transaction lands.
        function test_an_amount_the_fee_would_break_is_blocked() {
            fake.answer = { status: "ok", preview: Object.assign(preview(true, ""), { violationLater: "position_undercollateralized", allowanceText: "2 minutes" }) }
            open()
            press("stableManage")
            press("stableAction_mint")
            shown("stableAmount").text = "900"
            tryVerify(function() { return shown("stableOperationError") !== null })
            verify(shown("stableOperationError").message.indexOf("within 2 minutes") > 0)
            verify(!shown("stableOperationSubmit").enabled)
            press("stableAmountMax")
            compare(shown("stableAmount").text, "700")
        }

        // Sending it would cost the fee and change nothing.
        function test_a_failed_trial_run_blocks_and_says_why() {
            fake.estimate = { status: "ok", estimatedFee: "1234", transactions: "1", wouldRevert: true, revertReason: "too much" }
            open()
            press("stableManage")
            press("stableAction_mint")
            shown("stableAmount").text = "100"
            tryVerify(function() { return shown("stableOperationError") !== null })
            verify(shown("stableOperationError").message.indexOf("too much") > 0)
            verify(!shown("stableOperationSubmit").enabled)
        }

        function test_a_finished_result_goes_when_the_user_moves_on() {
            open()
            fake.flow = { state: "done", kind: "mint", ownerId: "healthyOwner", steps: [] }
            app.show("open")
            verify(fake.flow.state === undefined)
            fake.flow = { state: "failed", kind: "mint", ownerId: "healthyOwner", steps: [], error: "x" }
            app.show("list")
            compare(fake.flow.state, "failed")
        }

        // "Closed" only after a confirmed close that a read agrees with.
        function test_a_missing_position_is_not_called_closed_data() {
            return [
                { tag: "just opened", kind: "open", behind: "gone", says: "Waiting for the chain" },
                { tag: "opened, then absent", kind: "open", says: "No position on this account" },
                { tag: "opened, read failed", kind: "open", behind: "gone", error: "backend_error", says: "couldn't be read" },
                { tag: "opened, account unread", kind: "open", behind: "gone", unread: ["gone"], says: "couldn't be read" },
                { tag: "closed, read failed", kind: "close", behind: "gone", error: "backend_error", says: "couldn't be read" },
                { tag: "closed, account unread", kind: "close", unread: ["gone"], says: "couldn't be read" },
                { tag: "another one closed", kind: "close", owner: "other", says: "No position on this account" },
                { tag: "closed", kind: "close", says: "This position is closed" }
            ]
        }
        function test_a_missing_position_is_not_called_closed(data) {
            open()
            app.show("position", "gone")
            fake.positionsError = data.error || ""
            fake.unreadAccounts = data.unread || []
            fake.behindOwnerId = data.behind || ""
            fake.flow = { state: "done", kind: data.kind, ownerId: data.owner || "gone", steps: [] }
            wait(50)
            verify(shown("stableNoPosition").title.indexOf(data.says) >= 0, shown("stableNoPosition").title)
        }

        function test_old_numbers_say_so_and_offer_nothing() {
            open()
            app.show("position", "healthyOwner")
            wait(50)
            compare(shown("stableOldNumbers"), null)
            verify(shown("stableAction_mint").enabled)
            fake.behindOwnerId = "healthyOwner"
            fake.flow = { state: "done", kind: "mint", ownerId: "healthyOwner", steps: [] }
            wait(50)
            verify(shown("stableOldNumbers").title.indexOf("before your last transaction") > 0)
            for (const name of ["deposit", "repay", "mint", "withdraw", "close"])
                verify(!shown("stableAction_" + name).enabled, name)
            press("stableBack")
            verify(shown("stableListBehind"))
        }

        function test_a_failed_list_is_not_an_empty_one() {
            fake.positions = []
            fake.positionsLoaded = false
            fake.positionsError = "backend_error"
            open()
            verify(shown("stablePositionsError"))
            compare(shown("stableEmpty"), null)
            fake.positionsLoaded = true
        }

        function test_words_are_not_an_amount() {
            open()
            press("stableManage")
            press("stableAction_deposit")
            shown("stableAmount").text = "1.5"
            wait(400)
            compare(fake.asked.length, 0)
            verify(!shown("stableOperationSubmit").enabled)
        }

        function test_closing_previews_the_full_repayment() {
            open()
            press("stableManage")
            press("stableAction_close")
            tryVerify(function() { return shown("stableOperationSubmit").enabled })
            compare(fake.asked[0].operation, "repay")
            compare(fake.asked[0].stablecoinAmount, "1002")
            press("stableOperationSubmit")
            compare(fake.started.operation, "close")
        }

        function test_opening_uses_a_new_account() {
            open()
            press("stableOpenPosition")
            shown("stableOpenCollateral").text = "3000"
            shown("stableOpenMint").text = "1500"
            tryVerify(function() { return shown("stableOpenSubmit").enabled })
            press("stableOpenSubmit")
            compare(fake.started.ownerId, "newOwner")
            compare(fake.started.stablecoinAmount, "1500")
        }

        function mintHint() {
            let item = shown("stableOpenMint")
            while (item && item.hint === undefined)
                item = item.parent
            return item.hint
        }

        // The limit for one amount must not show beside another, not even when its answer
        // arrives late.
        function test_a_late_answer_does_not_bring_back_an_old_limit() {
            const limited = function(most) {
                const answer = { status: "ok", preview: preview(true, "") }
                answer.preview.mint.suggested = most
                return answer
            }
            open()
            press("stableOpenPosition")
            fake.answer = limited("39999")
            shown("stableOpenCollateral").text = "60000"
            tryVerify(function() { return mintHint().indexOf("39,999") >= 0 })

            shown("stableOpenCollateral").text = "60001"
            compare(mintHint().indexOf("39,999"), -1)
            logos.held = []
            logos.holding = true
            tryVerify(function() { return logos.held.length > 0 })
            const late = logos.held[0]
            shown("stableOpenCollateral").text = "40000"
            late()
            compare(mintHint().indexOf("39,999"), -1)

            logos.holding = false
            fake.answer = limited("26666")
            tryVerify(function() { return mintHint().indexOf("26,666") >= 0 })
        }

        function test_frozen_stops_new_positions_and_says_so() {
            fake.protocol = fake.state(true, "fresh")
            open()
            verify(shown("stableFrozenNotice"))
            verify(!shown("stableOpenPosition").enabled)
        }

        function test_a_stale_feed_is_explained_and_stops_nothing() {
            fake.protocol = fake.state(false, "stale")
            open()
            verify(shown("stableStaleNotice"))
            verify(shown("stableOpenPosition").enabled)
        }

        function test_a_failed_close_can_be_continued() {
            fake.flow = { kind: "close", ownerId: "riskyOwner", state: "failed", error: "inclusion_timeout", reason: "",
                steps: [{ name: "repay", status: "done" }, { name: "withdraw", status: "failed" }, { name: "close", status: "waiting" }] }
            open()
            verify(shown("stableFlowError").message.indexOf("may still go through") > 0)
            press("stableFlowResume")
            compare(fake.started.operation, "close")
            compare(fake.started.ownerId, "riskyOwner")
        }

        function test_fits_data() { return [{ tag: "phone", width: 390 }, { tag: "tablet", width: 700 }, { tag: "desktop", width: 1280 }] }
        function test_fits(data) {
            open(data.width)
            for (const next of ["", "stableManage", "stableAction_mint", "stableProtocolTab"]) {
                if (next === "stableProtocolTab") { shown(next).click(); wait(50) }
                else if (next !== "") press(next)
                check(app, app, data.width, next)
            }
        }
        // Basecamp's own bar takes about 100 px, so a 390 px window leaves the app 290. A
        // layout that never settles hangs here.
        function test_resizing_settles() {
            open(1280)
            const steps = [["positions", ""], ["position", "stableManage"], ["mint", "stableAction_mint"], ["protocol", "stableProtocolTab"]]
            for (const step of steps) {
                if (step[1] === "stableProtocolTab") { shown(step[1]).click(); wait(50) }
                else if (step[1] !== "") press(step[1])
                for (const width of [1180, 980, 700, 600, 480, 390, 350, 340, 330, 320, 310, 300, 290, 280, 270, 260, 290, 1280]) {
                    app.width = width
                    // The line under the tabs slides to its new place.
                    wait(300)
                    check(app, app, width, step[0] + " at " + width)
                }
            }
        }
        function check(item, app, width, where) {
            for (const child of item.children) {
                if (!child.visible || child.width <= 0 || child.height <= 0) continue
                // Parked beside the window (a page of the wallet menu): not on screen.
                if (child.mapToItem(app, 0, 0).x >= width) continue
                const right = child.mapToItem(app, child.width, 0).x
                verify(right <= width + 1, where + ": " + child + " " + child.objectName + " ends at " + right)
                check(child, app, width, where)
            }
        }
    }
}
