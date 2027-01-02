import QtQuick
import QtTest

import "../../qml" as App
import "../../qml/parts/StableText.js" as T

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
        property bool feePayerRead: true

        property string protocolError: ""
        property string positionsError: ""
        property bool positionsLoaded: true
        property string behindOwnerId: ""
        property bool behindExpired: false
        property string holdingsError: ""
        property string recordsError: ""
        property string recordsFile: "/config/StablecoinUI.transactions"
        property int refreshed: 0
        property var earlierTransactions: []
        property string seen: ""
        function dismissEarlier(id) { seen = id; earlierTransactions = [] }
        property int setAside: 0
        property string asideError: ""
        function setRecordsAside() { ++setAside }
        property var unreadAccounts: []
        property string warningMarginPercent: "20"
        property var flow: ({})
        property var collateralHoldings: [{ id: "collateralHolding", balance: "5000000" }]
        property var stablecoinHoldings: [{ id: "stablecoinHolding", balance: "1000" }]
        property var protocol: ({})
        property var positions: []
        property var privateFunds: ({})
        property string privateError: ""
        property var liquidations: ({})
        property var claimPlan: null
        property var looked: []
        function previewClaim(request) { asked.push(request); return claimPlan }
        function lookForLiquidations(on) { looked.push(on); return true }
        function auction(id, status, left) {
            return { auctionId: "auction-" + id, positionId: id, status: status, openedAt: "1790000000000", collateralSeized: "300", reward: "10",
                collateralSold: String(290 - left), collateralClaimed: status === "finished" ? "90" : "0", collateralLeft: String(left), debtToCover: "100" }
        }
        property int proofSeconds: 0
        property string provingSince: ""

        property var asked: []
        property var started: null
        property var answer: null
        // Answers by the question and the time instead, when set.
        property var respond: null
        // What startOperation says; null for yes.
        property var refusal: null
        property int projections: 0
        property int stopped: 0

        function standing(status, ratio) {
            return { status: status, collateralAmount: "3000", normalizedDebtAmount: "1000", debt: "1", debtText: "1000.000001", debtAmount: "1001", ratioPercent: ratio,
                minimumRatioPercent: "150.00", marginPercent: "10.00", redemptionPriceText: "1", redemptionPriceAtMinimumText: "1.06",
                redemptionPriceRisePercent: "6.66" }
        }
        function position(id, status, ratio) {
            const yes = { allowed: true, reason: "" }
            const limit = { exact: "900", suggested: "899", withMargin: "700", marginPercent: "20.00", allowanceText: "2 minutes", usableText: "1 minute" }
            return { ownerId: id, snapshot: { text: "2026-01-01 00:00 UTC" }, standing: standing(status, ratio),
                actions: { deposit: yes, withdraw: yes, mint: yes, repay: yes, close: yes }, mint: limit, withdraw: limit,
                repay: { full: "1001", fullWithAllowance: "1002", allowanceText: "2 minutes", usableText: "1 minute" } }
        }
        function state(frozen, feed) {
            return { snapshot: { text: "2026-01-01 00:00 UTC" }, programId: "cccccccccccccccccccc", revision: "1/2/3", isFrozen: frozen, redemptionPriceText: "1", minimumRatioPercent: "150.00",
                stabilityFeePerYearPercent: "4.84", redemptionRatePerYearPercent: "0.00", minimumDebtAmount: "1000",
                remainingUnderCeiling: "1000000", collateralDefinitionId: "aaaaaaaaaaaaaaaaaaaa", stablecoinDefinitionId: "bbbbbbbbbbbbbbbbbbbb",
                priceFeed: { status: feed, marketPriceText: "1", ageText: "2 days", maximumAgeText: "1 day" },
                actions: { open: { allowed: !frozen, reason: frozen ? "protocol_frozen" : "" } } }
        }

        function prepareOwner() { return "newOwner" }
        function previewOperation(request) { asked.push(request); return respond ? respond(request) : answer }
        property var estimate: null
        function estimateFee(request) { return estimate }
        function projectPosition(owner, horizon) {
            ++projections
            return { status: "ok", projection: { snapshot: { text: "2026-01-01 00:0" + projections + " UTC" }, points: [{ ratioPercent: "200.00" }, { ratioPercent: "190.00" }], end: standing("healthy", "190.00"),
                horizonText: "30 days", searchedText: "10 years", timeToMinimumMilliseconds: null, reachesMinimumWithinHorizon: false } }
        }
        function startOperation(request) {
            started = request
            if (respond) {
                // As the backend: the question again, now.
                const now = respond(request.preview || request)
                if (!now.preview.allowed || now.preview.violationLater !== "")
                    return { status: "error", error: "preview_changed", preview: now.preview }
            }
            return refusal || { status: "ok", error: "" }
        }
        function stopWaiting() { ++stopped; flow = {} }
        function setWarningMargin(points) { return false }
        function refreshProtocol() { ++refreshed }
        function dismissFlow() { flow = {} }
        property string left: ""
        function dismissUnfinished(ownerId) { left = ownerId; return true }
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
            fake.behindExpired = false
            fake.holdingsError = ""
            fake.recordsError = ""
            fake.asideError = ""
            fake.earlierTransactions = []
            fake.refusal = null
            fake.respond = null
            fake.refreshed = 0
            fake.projections = 0
            fake.stopped = 0
            fake.collateralHoldings = [{ id: "collateralHolding", balance: "5000000" }]
            fake.stablecoinHoldings = [{ id: "stablecoinHolding", balance: "1000" }]
            fake.positionsError = ""
            fake.unreadAccounts = []
            fake.estimate = { status: "ok", estimatedFee: "1234", transactions: "1", wouldRevert: false }
            fake.started = null
            fake.privateFunds = { native: "900", collateral: "7000", stablecoin: "0", exposed: [], owners: [], waiting: {}, unfinished: [] }
            fake.provingSince = ""
            fake.liquidations = {}
            fake.claimPlan = { status: "ok", collateral: "90", toId: "collateralHolding", payerId: "payer", estimatedFee: "1234", setAside: "2000", ownAccount: false }
            fake.looked = []
            fake.protocol = fake.state(false, "fresh")
            fake.positions = [fake.position("healthyOwner", "healthy", "290.00"), fake.position("riskyOwner", "warning", "160.00")]
            fake.answer = { status: "ok", preview: preview(true, "") }
        }

        function preview(allowed, violation) {
            return { allowed: allowed, violation: violation, violationLater: "", changesNothing: false, needsWarning: false, shortBy: "0",
                warningMarginPercent: "20.00", snapshot: { text: "now" }, before: fake.standing("healthy", "290.00"),
                after: fake.standing("healthy", "250.00"), mint: { exact: "1900", suggested: "1899", withMargin: "1700", marginPercent: "20.00", minimum: "1000", allowanceText: "2 minutes", usableText: "1 minute" } }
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

        // ---- the private way ---

        readonly property var privatePlan: ({ status: "ok", error: "", estimatedFee: "5", fees: "25000", most: "54000", setAside: "60", transactions: "4", proofs: "2",
            steps: [{ name: "fund", proof: true }, { name: "keep", proof: false }, { name: "supply", proof: true }, { name: "open", proof: false }] })
        function test_opening_is_private_unless_asked_otherwise() {
            fake.estimate = privatePlan
            open()
            press("stableOpenPosition")
            shown("stableOpenCollateral").text = "3000"
            tryVerify(function() { return shown("stableOpenSubmit").enabled })
            verify(shown("stablePrivateSteps"))
            compare(shown("stablePrivateTime").text.indexOf("4 transactions. This computer has to prove 2 of them"), 0)
            compare(shown("stablePreviewFeePayer").full, "newOwner")
            press("stableOpenSubmit")
            compare(fake.started.fromPrivate, true)
            compare(fake.started.userCollateralHoldingId, undefined)
        }
        function test_what_leaves_what_is_fees_and_what_stays_is_said_first() {
            fake.estimate = Object.assign({}, privatePlan, { leaves: "64000", fees: "25000", stays: "39000" })
            open()
            press("stableOpenPosition")
            shown("stableOpenCollateral").text = "3000"
            tryVerify(function() { return shown("stableOpenSubmit").enabled })
            compare(shown("stableMoneyLeaves").full, "64000")
            compare(shown("stableMoneyFees").full, "25000")
            verify(shown("stableMoneyFees").label.indexOf("4 transactions") > 0, shown("stableMoneyFees").label)
            compare(shown("stableMoneyStays").full, "39000")
            verify(shown("stableMoneyBack").text.indexOf("comes back to a private account when you close") > 0)
            // The preview says the same and not the fee of one transaction.
            compare(shown("stablePreviewFee").after, "25,000")
        }
        function test_nothing_is_said_to_stay_when_nothing_does() {
            fake.estimate = Object.assign({}, privatePlan, { setAside: "0", leaves: "0", fees: "25000", stays: "" })
            open()
            press("stableOpenPosition")
            shown("stableOpenCollateral").text = "3000"
            tryVerify(function() { return shown("stableOpenSubmit").enabled })
            compare(shown("stableMoneyLeaves"), null)
            compare(shown("stableMoneyStays"), null)
            compare(shown("stableMoneyBack"), null)
        }
        function test_what_private_accounts_lack_is_said_with_its_payer() {
            fake.estimate = { status: "error", error: "private_native_short", shortBy: "12", estimatedFee: "5", transactions: "0", proofs: "0", steps: [] }
            open()
            press("stableOpenPosition")
            shown("stableOpenCollateral").text = "3000"
            tryVerify(function() { return shown("stableOpenError") !== null })
            verify(shown("stableOpenError").message.indexOf("Move at least 12 more there") > 0, shown("stableOpenError").message)
            verify(!shown("stableOpenSubmit").enabled)
            compare(shown("stablePreviewFeePayer").full, "newOwner")
            // The fee of one step isn't the fee of all.
            compare(shown("stablePreviewFee").after, "not available")
        }
        function test_a_private_position_stays_private_when_it_changes() {
            fake.privateFunds = Object.assign({}, fake.privateFunds, { owners: ["riskyOwner"] })
            fake.estimate = privatePlan
            open()
            press("stableManage")
            press("stableAction_withdraw")
            shown("stableAmount").text = "1000"
            tryVerify(function() { return shown("stableOperationSubmit").enabled })
            verify(shown("stablePrivateSteps"))
            compare(shown("stableMoneyMost").full, "54000")
            press("stableOperationSubmit")
            compare(fake.started.fromPrivate, true)
            compare(fake.started.agreedFee.estimatedFee, "5")
        }
        // One read that failed must not turn it into a public one.
        function test_a_position_that_could_not_be_read_is_not_offered_the_public_way() {
            fake.privateFunds = Object.assign({}, fake.privateFunds, { unsure: ["riskyOwner"] })
            open()
            press("stableManage")
            press("stableAction_deposit")
            verify(!shown("stableAmount") || !shown("stableOperationSubmit").enabled)
            verify(shown("stableOperationError").message.indexOf("private accounts") > 0, shown("stableOperationError").message)
        }
        // The fake lists one position, so "Manage" is that one.
        function manage(position, action) {
            fake.positions = [position]
            wait(30)
            press("stableManage")
            press("stableAction_" + action)
        }
        function hintOf(name) {
            let field = shown(name)
            while (field.hint === undefined) field = field.parent
            return field.hint
        }
        function test_the_person_says_how_to_change_a_position_nobody_knows_data() { return [{ tag: "phone", width: 390 }, { tag: "desktop", width: 1280 }] }
        function test_the_person_says_how_to_change_a_position_nobody_knows(data) {
            fake.privateFunds = Object.assign({}, fake.privateFunds, { unknown: ["riskyOwner"] })
            fake.estimate = privatePlan
            open(data.width)
            manage(fake.position("riskyOwner", "warning", "160.00"), "deposit")
            verify(shown("stableMayBePrivate"))
            check(app, app, data.width, "the question")
            shown("stableAmount").text = "50"
            tryVerify(function() { return shown("stableOperationSubmit").enabled && shown("stablePrivateSteps") !== null })
            press("stableOperationSubmit")
            compare(fake.started.fromPrivate, true)
            compare(fake.started.knownPublic, undefined)
            // Still on the page of this position.
            press("stableAction_deposit")
            press("stableWayPublic")
            shown("stableAmount").text = "50"
            tryVerify(function() { return shown("stableOperationSubmit").enabled && shown("stablePrivateSteps") === null })
            press("stableOperationSubmit")
            compare(fake.started.fromPrivate, undefined)
            compare(fake.started.knownPublic.join(), "riskyOwner")
        }

        function test_accounts_nobody_knows_are_used_after_a_yes_data() { return [{ tag: "deposit" }, { tag: "open" }] }
        function test_accounts_nobody_knows_are_used_after_a_yes(data) {
            const opens = data.tag === "open"
            const again = opens ? "stableOpenUseAnyway" : "stableUseAnyway", send = opens ? "stableOpenSubmit" : "stableOperationSubmit"
            fake.refusal = { status: "error", error: "may_be_private", accounts: ["oldTillAccount12345"] }
            open()
            if (opens) {
                press("stableOpenPosition")
                press("stableFromPublic")
                shown("stableOpenCollateral").text = "3000"
            } else {
                manage(fake.position("healthyOwner", "healthy", "290.00"), "deposit")
                shown("stableAmount").text = "50"
            }
            tryVerify(function() { return shown(send).enabled })
            compare(shown(again), null)
            press(send)
            const error = shown(opens ? "stableOpenError" : "stableOperationError").message
            verify(error.indexOf("oldT") > 0, error)
            fake.refusal = null
            press(again)
            compare(fake.started.knownPublic.join(), "oldTillAccount12345")
        }

        function test_an_empty_position_is_closed_after_a_yes() {
            const empty = fake.position("healthyOwner", "no_debt", "")
            empty.standing = Object.assign({}, empty.standing, { collateralAmount: "0", normalizedDebtAmount: "0", debtAmount: "0", debt: "0", debtText: "0" })
            fake.privateFunds = Object.assign({}, fake.privateFunds, { owners: ["healthyOwner"] })
            fake.estimate = privatePlan
            fake.refusal = { status: "error", error: "liquidations_unread" }
            open()
            manage(empty, "close")
            tryVerify(function() { return shown("stableOperationSubmit").enabled })
            compare(shown("stableCloseAnyway"), null)
            press("stableOperationSubmit")
            verify(shown("stableOperationError").message.indexOf("liquidated") > 0)
            compare(fake.started.withoutLiquidations, undefined)
            fake.refusal = null
            press("stableCloseAnyway")
            compare(fake.started.withoutLiquidations, true)
        }

        function test_unread_money_is_not_called_none() {
            fake.collateralHoldings = []
            fake.stablecoinHoldings = []
            open()
            manage(fake.position("riskyOwner", "warning", "160.00"), "deposit")
            verify(hintOf("stableAmount").indexOf("You have 0") >= 0, hintOf("stableAmount"))
            fake.holdingsError = "account_read_failed"
            wait(30)
            compare(hintOf("stableAmount").indexOf("You have 0"), -1)
            verify(hintOf("stableAmount").indexOf("couldn't read") > 0)
            fake.holdingsError = ""
            fake.privateFunds = { owners: ["riskyOwner"] }
            wait(30)
            compare(hintOf("stableAmount").indexOf("You have 0"), -1)
        }

        function test_a_long_amount_never_hides_its_first_digits() {
            fake.estimate = privatePlan
            open(390)
            press("stableOpenPosition")
            const field = shown("stableOpenCollateral"), input = field.textInput
            input.forceActiveFocus()
            field.text = "600000000000000000000"
            input.cursorPosition = field.text.length
            shown("stableOpenMint").textInput.forceActiveFocus()
            compare(field.text, "600,000,000,000,000,000,000")
            verify(input.positionToRectangle(0).x >= 0, "the first digit is at " + input.positionToRectangle(0).x)
            verify(input.contentWidth <= input.width, input.contentWidth + " in " + input.width)
        }
        function test_unknown_programs_are_named_before_a_proof() {
            fake.estimate = privatePlan
            open(390)
            press("stableOpenPosition")
            shown("stableOpenCollateral").text = "3000"
            tryVerify(function() { return shown("stablePrivateSteps") !== null })
            compare(shown("stableUnknownPrograms"), null)
            fake.protocol = Object.assign({}, fake.protocol, { programsKnown: false })
            tryVerify(function() { return shown("stableUnknownPrograms") !== null })
            wait(300)
            check(app, app, 390, "unknown programs")
        }

        function test_a_claim_the_account_cannot_pay_shows_both_steps() {
            fake.claimPlan = { status: "ok", collateral: "90", toId: "first", estimatedFee: "5", feeEach: "10", setAside: "10", leaves: "15", transactions: "2",
                ownAccount: true, steps: [{ name: "fund", proof: true }, { name: "claim", proof: false }] }
            open(390)
            fake.liquidations = { state: "ready", coverage: "complete", rows: [fake.auction("first", "claimable", 90)] }
            tryVerify(function() { return shown("stableClaim") !== null })
            press("stableClaim")
            tryVerify(function() { return shown("stableClaimSteps") !== null })
            compare(shown("stableMoneyLeaves").full, "15")
            compare(shown("stableClaimFee"), null)
            check(app, app, 390, "a claim in two steps")
            compare(shown("stableUnknownPrograms"), null)
            fake.protocol = Object.assign({}, fake.protocol, { programsKnown: false })
            // Only the network's own token is proven here.
            wait(300)
            compare(shown("stableUnknownPrograms"), null)
            press("stableClaim")
            tryVerify(function() { return fake.started !== null })
            compare(fake.started.agreedFee.transactions, "2")
        }

        function test_what_moves_is_said() {
            fake.privateFunds = Object.assign({}, fake.privateFunds, { exposed: [{ id: "oldPayer", native: "15000", collateral: "", stablecoin: "" }] })
            fake.estimate = Object.assign({}, privatePlan, { moves: "12000", transactions: "1", proofs: "1", steps: [{ name: "refund", proof: true }] })
            open()
            shown("stablePrivacyTab").click()
            wait(50)
            press("stableHide_native")
            tryVerify(function() { return shown("stableMoves") !== null })
            compare(shown("stableMoves").full, "12000")
        }

        function test_a_move_that_leaves_too_little_for_fees_says_so_data() {
            return [
                { tag: "too little stays", held: "20000000", moves: "4000000", leaves: "9", fees: "500000", said: true },
                { tag: "just enough stays", held: "20000000", moves: "3999992", leaves: "9", fees: "500000", said: false },
                { tag: "one less than enough", held: "20000000", moves: "3999993", leaves: "9", fees: "500000", said: true },
                { tag: "its own fee counts", held: "20000000", moves: "3999992", leaves: "0", fees: "1", said: true },
                { tag: "all of it", held: "16000008", moves: "16000008", leaves: "9", fees: "1", said: true },
                { tag: "couldn't pay before either", held: "16000007", moves: "5", leaves: "9", fees: "1", said: false },
                { tag: "more than a number holds", held: "340282366920938463463374607431768211455", moves: "340282366920938463463374607431752211448", leaves: "9", fees: "1", said: true },
                { tag: "and just enough there", held: "340282366920938463463374607431768211455", moves: "340282366920938463463374607431752211447", leaves: "9", fees: "1", said: false },
            ]
        }
        function test_a_move_that_leaves_too_little_for_fees_says_so(data) {
            fake.privateFunds = Object.assign({}, fake.privateFunds, { exposed: [{ id: "oldPayer", native: data.held, collateral: "", stablecoin: "" }] })
            fake.estimate = Object.assign({}, privatePlan, { moves: data.moves, leaves: data.leaves, fees: data.fees, transactions: "1", proofs: "1", steps: [{ name: "refund", proof: true }] })
            open()
            shown("stablePrivacyTab").click()
            wait(50)
            compare(shown("stableHideReserve"), null)
            press("stableHide_native")
            tryVerify(function() { return shown("stableMoves") !== null })
            compare(shown("stableHideReserve") !== null, data.said)
            verify(shown("stablePrivateMemory").text.indexOf("memory") > 0)
        }

        function test_stablecoins_left_from_a_repayment_can_go_back() {
            fake.privateFunds = Object.assign({}, fake.privateFunds, { owners: ["riskyOwner"], waitingCoins: { riskyOwner: "40" } })
            fake.estimate = privatePlan
            open()
            press("stableManage")
            verify(shown("stableWaitingCoins").title.indexOf("40") === 0, shown("stableWaitingCoins").title)
            press("stableHide_stablecoin")
            press("stableHide_stablecoin")
            compare(fake.started.ownerId, "riskyOwner")
            compare(fake.started.assets[0], "stablecoin")
            compare(fake.started.agreedFee.setAside, "60")
            compare(fake.started.agreedFee.transactions, "4")
        }
        function test_an_opening_that_stopped_can_go_on_or_come_back() {
            fake.privateFunds = Object.assign({}, fake.privateFunds, { unfinished: [{ ownerId: "begunOwner", operation: "open", hasPosition: false, collateralAmount: "3000", stablecoinAmount: "0" }] })
            fake.estimate = privatePlan
            open()
            verify(shown("stableUnfinished"))
            press("stableResume")
            compare(shown("stableFromPublic"), null)
            tryVerify(function() { return shown("stableOpenSubmit").enabled })
            press("stableOpenSubmit")
            compare(fake.started.ownerId, "begunOwner")
            compare(fake.started.collateralAmount, "3000")
            app.show("list")
            press("stableTakeBack")
            press("stableFinishSubmit")
            compare(fake.started.operation, "hide")
            compare(fake.started.ownerId, "begunOwner")
        }
        function test_what_was_not_minted_is_filled_in() {
            fake.privateFunds = Object.assign({}, fake.privateFunds, { unfinished: [{ ownerId: "riskyOwner", operation: "open", hasPosition: true, collateralAmount: "3000", stablecoinAmount: "40" }] })
            open()
            press("stableResume")
            compare(shown("stableAmount").text, "40")
            // Chosen by hand it starts empty, as before.
            press("stableOperationCancel")
            press("stableAction_deposit")
            compare(shown("stableAmount").text, "")
        }
        function test_a_position_without_its_stablecoins_can_stay_so() {
            fake.privateFunds = Object.assign({}, fake.privateFunds, { unfinished: [{ ownerId: "riskyOwner", operation: "open", hasPosition: true, collateralAmount: "3000", stablecoinAmount: "40" }] })
            open()
            compare(shown("stableUnfinished").title, "The stablecoins weren't minted")
            compare(shown("stableTakeBack"), null)
            press("stableLeaveIt")
            compare(fake.left, "riskyOwner")
        }
        // The wallet module that Logos published signs nothing, and its own words don't say so.
        function test_a_wallet_module_that_cannot_sign_is_said_before_anything_is_sent() {
            fake.estimate = { status: "error", error: "wallet_cannot_sign" }
            open()
            press("stableOpenPosition")
            for (const way of ["stableFromPrivate", "stableFromPublic"]) {
                press(way)
                shown("stableOpenCollateral").text = way === "stableFromPrivate" ? "3000" : "4000"
                tryVerify(function() { return shown("stableOpenError") !== null })
                compare(shown("stableOpenError").message, "The Logos wallet module in this Basecamp can't sign this yet. Nothing was sent. It needs a newer version.")
                verify(!shown("stableOpenSubmit").enabled)
            }
        }
        function test_the_private_balance_says_that_part_of_a_fee_comes_later() {
            open()
            shown("stablePrivacyTab").click()
            tryVerify(function() { return shown("stablePrivateNative") !== null })
            verify(shown("stablePrivateNativeLater").text.indexOf("only after the same account's next payment") > 0)
            // Nothing read yet: no number, and no word about one.
            fake.privateFunds = {}
            tryVerify(function() { return shown("stablePrivateNative") === null && shown("stablePrivateNativeLater") === null })
        }

        function test_moving_to_private_shows_what_it_takes_first() {
            fake.privateFunds = Object.assign({}, fake.privateFunds, { exposed: [{ id: "openAccount", native: "0", collateral: "500", stablecoin: "" }] })
            fake.estimate = { status: "ok", estimatedFee: "5", transactions: "2", proofs: "2", steps: [{ name: "back", proof: true }, { name: "unlock", proof: true }] }
            open()
            shown("stablePrivacyTab").click()
            wait(50)
            press("stableHide_collateral")
            compare(fake.started, null)
            verify(shown("stablePrivateSteps") !== null || shown("stablePrivateStep") !== null)
            press("stableHide_collateral")
            compare(fake.started.operation, "hide")
            compare(fake.started.assets[0], "collateral")
        }
        // The numbers are read every few seconds. What somebody is looking at stays, unless it was
        // about another account or another balance.
        function test_a_new_reading_keeps_what_a_move_takes() {
            const other = { id: "otherAccount", native: "0", collateral: "70", stablecoin: "" }
            const own = { id: "openAccount", native: "0", collateral: "500", stablecoin: "" }
            const read = function(rows) { fake.privateFunds = Object.assign({}, fake.privateFunds, { exposed: rows }); wait(50) }
            read([own])
            fake.estimate = { status: "ok", estimatedFee: "5", transactions: "1", proofs: "1", steps: [{ name: "back", proof: true }] }
            open()
            shown("stablePrivacyTab").click()
            wait(50)
            press("stableHide_collateral")
            verify(shown("stablePrivateSteps") !== null || shown("stablePrivateStep") !== null)
            read([Object.assign({}, own)])
            verify(shown("stablePrivateSteps") !== null || shown("stablePrivateStep") !== null)
            read([other, own])
            compare(shown("stablePrivateSteps"), null)
            compare(shown("stablePrivateStep"), null)
            press("stableHide_collateral")
            compare(fake.started, null)
            press("stableHide_collateral")
            compare(fake.started.ownerId, "otherAccount")
        }
        function test_what_a_closing_leaves_in_public_is_said() {
            fake.flow = { state: "done", kind: "close", ownerId: "closedOwner", steps: [] }
            open()
            compare(shown("stableLeftBehind"), null)
            fake.privateFunds = Object.assign({}, fake.privateFunds, { exposed: [{ id: "closedOwner", native: "3254139", collateral: "0", stablecoin: "" }] })
            tryVerify(function() { return shown("stableLeftBehind") !== null })
            verify(shown("stableLeftBehind").message.indexOf("3,254,139") === 0, shown("stableLeftBehind").message)
        }
        // The page doesn't look dead while a proof runs.
        function test_a_proof_shows_how_long_it_runs() {
            fake.proofSeconds = 300
            fake.flow = { state: "running", kind: "open", ownerId: "x", steps: [{ name: "fund", status: "submitting" }], current: 0 }
            fake.provingSince = String(Date.now() - 65000)
            open()
            verify(shown("stableProving"))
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

        function test_a_preview_that_could_not_be_read_is_asked_again_data() { return [{ tag: "account_read_failed" }, { tag: "backend_error" }] }
        function test_a_preview_that_could_not_be_read_is_asked_again(data) {
            open()
            fake.answer = { status: "error", error: data.tag }
            press("stableManage")
            press("stableAction_withdraw")
            shown("stableAmount").text = "1000"
            tryVerify(function() { return shown("stableOperationError") !== null })
            verify(!shown("stableOperationSubmit").enabled)
            fake.answer = { status: "ok", preview: preview(true, "") }
            tryVerify(function() { return shown("stableOperationSubmit").enabled }, 9000)
            compare(shown("stableOperationError"), null)
            const asked = fake.asked.length
            wait(5500)
            compare(fake.asked.length, asked, "an answered question is not asked again")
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

        function test_the_fee_is_for_all_transactions_and_has_a_limit() {
            fake.estimate = { status: "ok", estimatedFee: "1234", fees: "8430", most: "12645", limits: { holding: "1851", mint: "10794" }, transactions: "2", wouldRevert: false }
            open()
            press("stableManage")
            press("stableAction_mint")
            shown("stableAmount").text = "100"
            tryVerify(function() { const card = shown("stablePreview"); return card !== null && card.fee === "8430" })
            verify(shown("stablePreview").feeNote.indexOf("for all 2 transactions") > 0)
            // And what it can cost at most, which is what gets signed.
            compare(shown("stablePreviewMost").after, "12,645")
            // Without a price there is nothing to agree to.
            const priced = fake.estimate
            fake.estimate = { status: "error", error: "account_read_failed" }
            shown("stableAmount").text = "101"
            tryVerify(function() { return shown("stableOperationError") !== null })
            verify(!shown("stableOperationSubmit").enabled)
            fake.estimate = priced
            shown("stableAmount").text = "102"
            tryVerify(function() { return shown("stableOperationSubmit").enabled })
            press("stableOperationSubmit")
            compare(fake.started.agreedFee.limits.mint, "10794")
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

        // The fee raises the amount at every read. The wallet's trial can take longer.
        function test_a_refresh_does_not_restart_the_trial_of_a_closing() {
            open()
            press("stableManage")
            press("stableAction_close")
            tryVerify(function() { return shown("stableOperationSubmit").enabled })
            const asked = fake.asked.length
            const rows = fake.positions.map(function(row) { return Object.assign({}, row, { repay: { full: "1002", fullWithAllowance: "1003", allowanceText: "2 minutes", usableText: "1 minute" } }) })
            fake.positions = rows
            wait(500)
            compare(fake.asked.length, asked)
            verify(shown("stableOperationSubmit").enabled)
            // Refused at the click, it asks with the amount of now.
            fake.refusal = { status: "error", error: "preview_changed", preview: preview(true, "") }
            press("stableOperationSubmit")
            tryVerify(function() { return fake.asked.length > asked })
            compare(fake.asked[fake.asked.length - 1].stablecoinAmount, "1003")
        }

        // Third review, 1. A debt of a thousand million at 4.8% a year, and a chain whose
        // answer depends on the amount and on when it is asked.
        property int seconds: 0
        function cost(at) { return 1000000000 + Math.floor(at * 1.5) }
        function bigDebt(offeredFor) {
            const row = fake.position("riskyOwner", "healthy", "300.00")
            row.standing.normalizedDebtAmount = "1000000000"
            row.repay = { full: String(cost(seconds)), fullWithAllowance: String(cost(seconds + offeredFor)), allowanceText: "10 minutes", usableText: "8 minutes" }
            return row
        }
        function settle(request) {
            const left = function(at) { return cost(at) - Number(request.stablecoinAmount) }
            const fits = function(at) { return left(at) <= 0 || left(at) >= 10000000 }
            const allowed = fits(seconds)
            return { status: "ok", preview: Object.assign(preview(allowed, allowed ? "" : "debt_below_minimum"),
                { violationLater: allowed && !fits(seconds + 120) ? "debt_below_minimum" : "", allowanceText: "2 minutes" }) }
        }
        function test_a_full_repayment_goes_through_some_blocks_after_the_read_data() {
            return [{ tag: "repay", operation: "repay" }, { tag: "close", operation: "close" }]
        }
        function test_a_full_repayment_goes_through_some_blocks_after_the_read(data) {
            seconds = 0
            fake.respond = settle
            fake.positions = [bigDebt(600)]
            open()
            press("stableManage")
            press("stableAction_" + data.operation)
            if (data.operation === "repay")
                press("stableAmountMax")
            tryVerify(function() { return shown("stableOperationSubmit").enabled })
            seconds = 90
            press("stableOperationSubmit")
            compare(shown("stableOperationError"), null)
            compare(fake.started.operation, data.operation)
        }
        // Left open for longer than the amount lasts, the way on must work and be named.
        function test_a_full_repayment_the_fee_outgrew_has_a_way_on_data() {
            return [{ tag: "repay, soon short", operation: "repay", at: 550, says: "Press All" },
                    { tag: "repay, short", operation: "repay", at: 700, says: "Press All" },
                    { tag: "close, soon short", operation: "close", at: 550, says: "takes a new" },
                    { tag: "close, short", operation: "close", at: 700, says: "takes a new" }]
        }
        function test_a_full_repayment_the_fee_outgrew_has_a_way_on(data) {
            seconds = 0
            fake.respond = settle
            fake.positions = [bigDebt(600)]
            open()
            press("stableManage")
            press("stableAction_" + data.operation)
            if (data.operation === "repay")
                press("stableAmountMax")
            tryVerify(function() { return shown("stableOperationSubmit").enabled })
            seconds = data.at
            press("stableOperationSubmit")
            const says = shown("stableOperationError").message
            wait(700)
            verify(data.operation === "repay" || shown("stableOperationError") !== null, "gone before there is a new amount")
            verify(says.indexOf(data.says) > 0, says)
            compare(says.indexOf("little less"), -1)
            verify(says.indexOf("Nothing was sent") === 0, says)
            // The next read, which came after the click.
            wait(400)
            fake.positions = [bigDebt(600)]
            if (data.operation === "repay")
                press("stableAmountMax")
            tryVerify(function() { return shown("stableOperationSubmit").enabled })
            // The refusal was about the amount before.
            compare(shown("stableOperationError"), null)
            press("stableOperationSubmit")
            compare(shown("stableOperationError"), null)
        }
        function test_going_on_without_success_says_so() {
            fake.recordsError = "records_damaged"
            open()
            compare(shown("stableAsideError"), null)
            fake.asideError = "aside_failed"
            verify(shown("stableAsideError").message.indexOf("/config/StablecoinUI.transactions") > 0)
            verify(shown("stableRecordsAside") !== null)
            fake.asideError = "records_busy"
            compare(shown("stableAsideError").message.indexOf("Another running copy"), 0)
        }
        function test_an_unreadable_outcome_is_not_called_final() {
            const says = T.explain("outcome_unreadable", "")
            verify(says.indexOf("probably") > 0 && says.indexOf("may still go through") > 0, says)
        }
        // Seen live: the payer was known again and named two lines above, the refusal stayed.
        function test_an_unread_payer_is_no_longer_reported_once_it_is_read_data() {
            return [{ tag: "open", opening: true }, { tag: "mint", opening: false }]
        }
        function test_an_unread_payer_is_no_longer_reported_once_it_is_read(data) {
            fake.answer = { status: "ok", preview: preview(true, "") }
            open()
            const submit = data.opening ? "stableOpenSubmit" : "stableOperationSubmit"
            const error = data.opening ? "stableOpenError" : "stableOperationError"
            if (data.opening) {
                press("stableOpenPosition")
                press("stableFromPublic")
                shown("stableOpenCollateral").text = "3000"
            } else {
                press("stableManage")
                press("stableAction_mint")
                shown("stableAmount").text = "100"
            }
            tryVerify(function() { return shown(submit).enabled })
            fake.feePayerRead = false
            fake.refusal = { status: "error", error: "fee_payer_unread" }
            press(submit)
            verify(shown(error).message.indexOf("didn't answer") > 0)
            fake.feePayerRead = true
            tryVerify(function() { return shown(error).message.indexOf("Press the button again") > 0 })
            // Any other refusal says something the payer doesn't change.
            fake.refusal = { status: "error", error: "wallet_unavailable" }
            press(submit)
            verify(shown(error) !== null)
            fake.feePayerRead = false
            fake.feePayerRead = true
            wait(50)
            verify(shown(error).message.indexOf("Connect your wallet") >= 0)
            // The network's price can have risen just as well as the balance be too low.
            fake.refusal = { status: "error", error: "fee_payer_short" }
            press(submit)
            verify(shown(error).message.indexOf("holds too little") > 0)
            verify(shown(error).message.indexOf("price of its fee rose") > 0)
            fake.refusal = null
            press(submit)
            compare(shown(error), null)
        }

        // Seen live at 1280: the refusal was below the visible part, and the press seemed dead.
        function test_a_refusal_is_brought_into_view_data() {
            const rows = []
            for (const width of [390, 700, 1280])
                for (const opening of [true, false])
                    for (const from of ["top", "bottom"])
                        rows.push({ tag: (opening ? "open" : "mint") + " at " + width + " from the " + from, width: width, opening: opening, from: from })
            return rows
        }
        function test_a_refusal_is_brought_into_view(data) {
            fake.answer = { status: "ok", preview: preview(true, "") }
            open(data.width)
            app.height = 500
            const page = shown("stablePage")
            const submit = data.opening ? "stableOpenSubmit" : "stableOperationSubmit"
            const error = data.opening ? "stableOpenError" : "stableOperationError"
            if (data.opening) {
                press("stableOpenPosition")
                press("stableFromPublic")
                shown("stableOpenCollateral").text = "3000"
            } else {
                press("stableManage")
                press("stableAction_mint")
                shown("stableAmount").text = "100"
            }
            tryVerify(function() { return shown(submit).enabled })
            for (const why of ["holding_found", "wallet_submission_failed"]) {
                page.contentY = data.from === "top" ? 0 : page.contentHeight - page.height
                fake.refusal = { status: "error", error: why }
                press(submit)
                tryVerify(function() {
                    const notice = shown(error)
                    const y = notice ? notice.mapToItem(page, 0, 0).y : -1
                    return notice && notice.height > 0 && y >= 0 && y + notice.height <= page.height
                }, 2000, why)
            }
        }

        // A refusal has no numbers for afterwards.
        function test_a_refusal_without_an_outcome_breaks_nothing_data() {
            return [{ tag: "open", opening: true }, { tag: "withdraw", opening: false }]
        }
        function test_a_refusal_without_an_outcome_breaks_nothing(data) {
            failOnWarning(/TypeError/)
            const refused = Object.assign(preview(false, "insufficient_locked_collateral"), { needsWarning: false })
            delete refused.after
            fake.answer = { status: "ok", preview: refused }
            open()
            if (data.opening) {
                press("stableOpenPosition")
                press("stableFromPublic")
                shown("stableOpenCollateral").text = "3000"
            } else {
                press("stableManage")
                press("stableAction_withdraw")
                shown("stableAmount").text = "9000"
            }
            tryVerify(function() { return shown(data.opening ? "stableOpenError" : "stableOperationError") !== null })
        }

        function test_the_advice_goes_the_right_way_data() {
            return [{ tag: "a repayment that will be too small", operation: "repay", code: "repayment_too_small", says: "little more" },
                    { tag: "a mint", operation: "mint", code: "position_undercollateralized", says: "little less" },
                    { tag: "a withdrawal", operation: "withdraw", code: "position_undercollateralized", says: "little less" }]
        }
        function test_the_advice_goes_the_right_way(data) {
            fake.answer = { status: "ok", preview: Object.assign(preview(true, ""), { violationLater: data.code, allowanceText: "2 minutes" }) }
            open()
            press("stableManage")
            press("stableAction_" + data.operation)
            shown("stableAmount").text = "900"
            tryVerify(function() { return shown("stableOperationError") !== null })
            verify(shown("stableOperationError").message.indexOf(data.says) > 0, shown("stableOperationError").message)
        }

        // Third review, 2.
        function test_unread_token_accounts_stop_a_mint() {
            fake.stablecoinHoldings = []
            fake.holdingsError = "backend_error"
            open()
            press("stableManage")
            press("stableAction_mint")
            shown("stableAmount").text = "100"
            wait(400)
            verify(!shown("stableOperationSubmit").enabled)
            verify(shown("stableOperationError").message.indexOf("already have one for this stablecoin") > 0)
            press("stableHoldingsRetry")
            compare(fake.refreshed, 1)
            fake.stablecoinHoldings = [{ id: "stablecoinHolding", balance: "1000" }]
            fake.holdingsError = ""
            tryVerify(function() { return shown("stableOperationSubmit").enabled })
            press("stableOperationSubmit")
            compare(fake.started.userStablecoinHoldingId, "stablecoinHolding")
        }
        function test_unread_token_accounts_stop_an_opening_only_if_it_mints() {
            fake.stablecoinHoldings = []
            fake.holdingsError = "backend_error"
            open()
            press("stableOpenPosition")
            press("stableFromPublic")
            shown("stableOpenCollateral").text = "3000"
            tryVerify(function() { return shown("stableOpenSubmit").enabled })
            shown("stableOpenMint").text = "1000"
            wait(400)
            verify(!shown("stableOpenSubmit").enabled)
            verify(shown("stableOpenError").message.indexOf("already have one for this stablecoin") > 0)
            press("stableOpenHoldingsRetry")
            compare(fake.refreshed, 1)
        }

        // Third review, 3 and 5.
        function test_notes_that_cannot_be_used_are_named_by_file_data() {
            return [{ tag: "damaged", code: "records_damaged", button: true }, { tag: "denied", code: "records_denied", button: false }]
        }
        function test_notes_that_cannot_be_used_are_named_by_file(data) {
            fake.recordsError = data.code
            open()
            // On the first page already.
            verify(shown("stableRecordsNotice").message.indexOf("/config/StablecoinUI.transactions") > 0)
            press("stableManage")
            press("stableAction_deposit")
            verify(shown("stableRecordsNotice").message.indexOf("/config/StablecoinUI.transactions") > 0)
            compare(shown("stableRecordsAside") !== null, data.button)
        }
        function test_an_earlier_transaction_that_may_be_included_is_not_said_to_wait() {
            fake.earlierTransactions = [{ kind: "mint", ownerId: "riskyOwner", transactionId: "", mayBeIncluded: true }]
            open()
            press("stableManage")
            press("stableAction_deposit")
            const notice = shown("stableEarlierNotice")
            compare(notice.title.indexOf("can still go through"), -1)
            verify(notice.message.indexOf("may have gone through already") > 0)
        }

        function test_a_late_transaction_stays_on_screen_until_it_was_seen_data() {
            return [{ tag: "applied", settled: "applied", followed: false, title: "went through", says: "carried it out" },
                { tag: "reverted", settled: "reverted", followed: false, title: "was refused", says: "No tokens moved" },
                { tag: "moved", settled: "moved", followed: false, title: "probably went through", says: "no receipt" },
                { tag: "followed", settled: "moved", followed: true, title: "One of your transactions", says: "can't tell which" }]
        }
        function test_a_late_transaction_stays_on_screen_until_it_was_seen(data) {
            fake.earlierTransactions = [{ kind: "mint", ownerId: "riskyOwner", transactionId: "", recordId: "waits", settled: "", mayBeIncluded: false },
                { kind: "mint", ownerId: "riskyOwner", transactionId: "", recordId: "late", settled: data.settled, followed: data.followed, mayBeIncluded: false }]
            open()
            verify(shown("stableEarlierNotice").title.indexOf(data.title) >= 0, shown("stableEarlierNotice").title)
            verify(shown("stableEarlierNotice").message.indexOf(data.says) >= 0, shown("stableEarlierNotice").message)
            press("stableEarlierSeen")
            compare(fake.seen, "late")
            compare(shown("stableEarlierSeen"), null)
        }

        // Moving money to private is refused until it is read, so it must be there to read.
        function test_the_notice_to_read_first_is_on_the_privacy_page_too() {
            fake.earlierTransactions = [{ kind: "hide", ownerId: "oldPayer", transactionId: "", recordId: "late", settled: "moved", followed: true, mayBeIncluded: false }]
            open()
            shown("stablePrivacyTab").click()
            wait(50)
            verify(shown("stableEarlierNotice") !== null)
            press("stableEarlierSeen")
            compare(fake.seen, "late")
        }

        function test_an_earlier_transaction_is_named_beside_the_button() {
            open()
            press("stableManage")
            press("stableAction_deposit")
            compare(shown("stableEarlierNotice"), null)
            fake.earlierTransactions = [{ kind: "mint", ownerId: "riskyOwner", transactionId: "abcdefabcdefabcdefabcdef" }]
            wait(30)
            verify(shown("stableEarlierNotice").title.indexOf("this position can still go through") > 0)
            shown("stableAmount").text = "10"
            tryVerify(function() { return shown("stableOperationSubmit").enabled })
            press("stableOperationSubmit")
            compare(fake.started.earlier, 1)
        }

        function test_damaged_notes_switch_every_action_off_until_the_user_decides() {
            fake.recordsError = "records_damaged"
            open()
            press("stableManage")
            press("stableAction_deposit")
            shown("stableAmount").text = "10"
            tryVerify(function() { return fake.asked.length > 0 })
            wait(50)
            verify(!shown("stableOperationSubmit").enabled)
            verify(shown("stableRecordsNotice").message.indexOf("damaged") > 0)
            press("stableRecordsAside")
            compare(fake.setAside, 1)
            fake.recordsError = ""
            tryVerify(function() { return shown("stableOperationSubmit").enabled })
        }

        function test_closing_without_debt_previews_the_withdrawal() {
            const row = fake.position("healthyOwner", "no_debt", undefined)
            row.standing.normalizedDebtAmount = "0"
            fake.positions = [row]
            open()
            press("stableManage")
            press("stableAction_close")
            verify(!shown("stableOperationSubmit").enabled)
            tryVerify(function() { return shown("stableOperationSubmit").enabled })
            compare(fake.asked[0].operation, "withdraw")
            compare(fake.asked[0].collateralAmount, "3000")
            verify(shown("stablePreviewFee"))
        }

        // What a liquidation leaves: no debt and nothing locked.
        function test_an_empty_position_isnt_said_to_hold_collateral() {
            const row = fake.position("healthyOwner", "no_debt", undefined)
            fake.positions = [row]
            open()
            verify(shown("stableMargin").text.indexOf("this collateral is not at risk") > 0)
            const empty = fake.position("healthyOwner", "no_debt", undefined)
            empty.standing.collateralAmount = "0"
            fake.positions = [empty]
            tryVerify(function() { return shown("stableMargin").text === "Nothing is owed, and no collateral is locked." })
        }

        // Finding 2: anything the ratio depends on, not only the position's own numbers.
        function test_the_projection_follows_the_protocol() {
            open()
            app.show("position", "healthyOwner")
            wait(50)
            const loaded = fake.projections
            verify(shown("stableProjectionAssumption").text.indexOf("Calculated for 2026-01-01 00:0" + loaded) >= 0)
            const raised = fake.state(false, "fresh")
            raised.minimumRatioPercent = "180.00"
            raised.revision = "9/2/3"
            fake.protocol = raised
            wait(50)
            compare(fake.projections, loaded + 1)
            verify(shown("stableProjectionAssumption").text.indexOf("00:0" + (loaded + 1)) > 0)
            // The same rules read again are no reason to ask.
            fake.protocol = Object.assign({}, raised)
            wait(50)
            compare(fake.projections, loaded + 1)
        }

        // Finding 3.
        function test_a_preview_that_no_longer_holds_is_shown_again_data() { return [{ tag: "mint" }, { tag: "open" }] }
        function test_a_preview_that_no_longer_holds_is_shown_again(data) {
            open()
            const opening = data.tag === "open"
            const submit = opening ? "stableOpenSubmit" : "stableOperationSubmit"
            if (opening) {
                press("stableOpenPosition")
                press("stableFromPublic")
                shown("stableOpenCollateral").text = "3000"
            } else {
                press("stableManage")
                press("stableAction_mint")
                shown("stableAmount").text = "100"
            }
            tryVerify(function() { return shown(submit).enabled })
            const other = Object.assign(preview(true, ""), { after: fake.standing("healthy", "210.00") })
            fake.refusal = { status: "error", error: "preview_changed", preview: other }
            press(submit)
            compare(fake.started.shown.after.ratioPercent, "250.00")
            compare(shown("stablePreviewRatio").after, "210.00%")
            verify(shown(opening ? "stableOpenError" : "stableOperationError").message.indexOf("Something changed") >= 0)
            // The next press agrees to the new one.
            fake.refusal = null
            press(submit)
            compare(fake.started.shown.after.ratioPercent, "210.00")
        }

        // The wallet's own trial may still refuse it.
        function test_nothing_can_be_sent_before_the_wallet_tried_it() {
            open()
            press("stableManage")
            press("stableAction_mint")
            logos.held = []
            logos.holding = true
            shown("stableAmount").text = "100"
            tryVerify(function() { return logos.held.length === 1 })
            logos.held[0]()
            tryCompare(logos.held, "length", 2)
            verify(shown("stablePreview"))
            verify(!shown("stableOperationSubmit").enabled)
            logos.held[1]()
            verify(shown("stableOperationSubmit").enabled)
        }

        // Findings 5 and 6.
        function test_an_unsettled_transaction_blocks_every_action_and_says_why() {
            fake.flow = { kind: "mint", ownerId: "riskyOwner", state: "unknown", error: "inclusion_timeout", reason: "", canStopWaiting: false, current: 1,
                steps: [{ name: "open", status: "done" }, { name: "mint", status: "unknown", transactionId: "abc" }] }
            open()
            const says = shown("stableFlowError").message
            verify(says.indexOf("may still go through") > 0, says)
            verify(says.indexOf("othing after") < 0 && says.indexOf("changed nothing") < 0, says)
            compare(shown("stableFlowDismiss"), null)
            compare(shown("stableFlowStop"), null)
            verify(shown("stableFlowStopHint").text.indexOf("Three minutes after it was sent you can stop") === 0)
            app.show("position", "riskyOwner")
            wait(50)
            for (const name of ["deposit", "repay", "mint", "withdraw", "close"])
                verify(!shown("stableAction_" + name).enabled, name)
            fake.flow = Object.assign({}, fake.flow, { canStopWaiting: true })
            wait(50)
            verify(shown("stableFlowStopHint").text.indexOf("refuses another transaction") > 0)
            verify(shown("stableFlowStopHint").text.indexOf("may have gone through already") < 0)
            fake.flow = Object.assign({}, fake.flow, { mayBeIncluded: true })
            wait(50)
            verify(shown("stableFlowStopHint").text.indexOf("may have gone through already") > 0)
            press("stableFlowStop")
            compare(fake.stopped, 1)
        }

        function test_a_slow_block_is_not_shown_as_a_failure() {
            fake.flow = { kind: "close", ownerId: "riskyOwner", state: "running", error: "", reason: "", canStopWaiting: false, current: 0, blocks: "0",
                steps: [{ name: "repay", status: "pending", transactionId: "abc" }, { name: "withdraw", status: "waiting" }] }
            open()
            compare(shown("stableFlowSlow"), null)
            compare(shown("stableFlowStop"), null)
            compare(shown("stableFlowDismiss"), null)
            verify(shown("stableFlowStopHint").text.indexOf("Three minutes after it was sent") > 0)
            fake.flow = Object.assign({}, fake.flow, { canStopWaiting: true, goesOn: true })
            wait(50)
            verify(shown("stableFlowSlow").text.indexOf("hasn't made a block") > 0)
            verify(shown("stableFlowSlow").text.indexOf("not a failure") > 0)
            compare(shown("stableFlowError"), null)
            compare(shown("stableFlowDismiss"), null)
            verify(shown("stableFlowStopHint").text.indexOf("The steps after it are then not sent") > 0)
            fake.flow = Object.assign({}, fake.flow, { blocks: "2" })
            wait(50)
            verify(shown("stableFlowSlow").text.indexOf("isn't in one yet") > 0)
            fake.flow = Object.assign({}, fake.flow, { state: "unknown", error: "inclusion_timeout" })
            wait(50)
            compare(shown("stableFlowSlow"), null)
            verify(shown("stableFlowStopHint").text.indexOf("goes on with the next step") > 0)
            fake.flow = Object.assign({}, fake.flow, { state: "running", error: "" })
            wait(50)
            press("stableFlowStop")
            compare(fake.stopped, 1)
        }

        // An old copy of a wallet sends what can never be taken, and the network doesn't say so.
        function test_a_private_step_that_stays_out_of_the_blocks_names_the_likely_reason() {
            fake.flow = { kind: "hide", ownerId: "riskyOwner", state: "running", error: "", reason: "", canStopWaiting: false, current: 0, blocks: "2",
                steps: [{ name: "refund", status: "pending", transactionId: "abc" }] }
            open()
            compare(shown("stableFlowStuck"), null)
            verify(shown("stableFlowStopHint").text.indexOf("a new one goes through") < 0)
            fake.flow = Object.assign({}, fake.flow, { blocks: "3" })
            tryVerify(function() { return shown("stableFlowStuck") !== null })
            // The app doesn't know that this is the reason: an ordinary payment can just be slow.
            const says = shown("stableFlowStuck").message
            verify(says.indexOf("If this wallet is also used on another computer") > 0, says)
            verify(says.indexOf("In that case your money hasn't left the wallet and this payment cost no fee") > 0, says)
            verify(says.indexOf("Otherwise it can still go through.") > 0, says)
            verify(shown("stableFlowStopHint").text.indexOf("a new one goes through") < 0)
            fake.flow = Object.assign({}, fake.flow, { state: "unknown", error: "inclusion_timeout", blocks: "12", canStopWaiting: true })
            wait(50)
            verify(shown("stableFlowStuck"))
            compare(shown("stableFlowError"), null)
            // Its account has moved on, so it may be in a block after all.
            fake.flow = Object.assign({}, fake.flow, { mayBeIncluded: true })
            wait(50)
            compare(shown("stableFlowStuck"), null)
            // Minting is private for a private position only.
            fake.flow = { kind: "mint", ownerId: "riskyOwner", state: "running", error: "", current: 0, blocks: "9", steps: [{ name: "mint", status: "pending", transactionId: "abc" }] }
            wait(50)
            compare(shown("stableFlowStuck"), null)
            fake.privateFunds = Object.assign({}, fake.privateFunds, { owners: ["riskyOwner"] })
            tryVerify(function() { return shown("stableFlowStuck") !== null })
        }

        function test_a_private_payment_confirmed_late_takes_the_notice_away() {
            fake.flow = { kind: "hide", ownerId: "riskyOwner", state: "running", error: "", reason: "", canStopWaiting: false, current: 0, blocks: "3",
                steps: [{ name: "back", status: "pending", transactionId: "abc" }, { name: "unlock", status: "waiting" }] }
            open()
            tryVerify(function() { return shown("stableFlowStuck") !== null })
            // In block 4: the next step starts, and its own blocks are counted from there.
            fake.flow = Object.assign({}, fake.flow, { current: 1, blocks: "0", steps: [{ name: "back", status: "done", transactionId: "abc" }, { name: "unlock", status: "pending", transactionId: "def" }] })
            tryVerify(function() { return shown("stableFlowStuck") === null })
            fake.flow = Object.assign({}, fake.flow, { blocks: "3" })
            tryVerify(function() { return shown("stableFlowStuck") !== null })
            fake.flow = Object.assign({}, fake.flow, { state: "done", blocks: "4", steps: [{ name: "back", status: "done", transactionId: "abc" }, { name: "unlock", status: "done", transactionId: "def" }] })
            tryVerify(function() { return shown("stableFlowStuck") === null })
        }

        // Finding 7.
        function test_a_read_that_stays_old_stops_blocking() {
            open()
            app.show("position", "healthyOwner")
            fake.behindOwnerId = "healthyOwner"
            wait(50)
            verify(!shown("stableAction_deposit").enabled)
            fake.behindExpired = true
            wait(50)
            verify(shown("stableAction_deposit").enabled)
            verify(shown("stableOldNumbers").message.indexOf("can't confirm") > 0)
        }

        // Finding 8.
        function test_unread_token_accounts_are_not_called_missing() {
            fake.collateralHoldings = []
            fake.holdingsError = "backend_error"
            open()
            press("stableManage")
            press("stableAction_deposit")
            verify(shown("stableOperationError").message.indexOf("couldn't be read") > 0)
            press("stableOperationCancel")
            fake.holdingsError = ""
            press("stableAction_deposit")
            verify(shown("stableOperationError").message.indexOf("has no account") > 0)
        }

        function test_two_long_amounts_stay_inside_their_card() {
            const change = Qt.createComponent("../../qml/parts/StableChange.qml")
            compare(change.status, Component.Ready, change.errorString())
            for (const width of [200, 226, 310, 500, 900]) {
                const row = createTemporaryObject(change, app, {
                    width: width, label: "Debt, fee included",
                    before: "200,000,013,502,100,455,756.64523", after: "150,000,013,502,100,455,757.084402"
                })
                wait(50)
                const after = findChild(row, "stableChangeAfter")
                const at = after.mapToItem(row, 0, 0)
                verify(at.x + after.contentWidth <= width, width + ": " + (at.x + after.contentWidth))
                compare(after.text.replace(/\u200b/g, ""), "150,000,013,502,100,455,757.084402")
                verify(at.y + after.height <= row.implicitHeight + 1, width + ": " + at.y)
            }
        }

        function test_a_long_amount_is_never_cut_off() {
            const value = Qt.createComponent("../../qml/parts/StableValue.qml")
            compare(value.status, Component.Ready, value.errorString())
            for (const width of [200, 226, 310, 500]) {
                const row = createTemporaryObject(value, app, {
                    width: width, label: "Debt, fee included",
                    value: "200,000,017,999,100,809,905.671462", full: "200000017999100809905.671462"
                })
                wait(50)
                const text = findChild(row, "stableValueText")
                verify(!text.truncated, String(width))
                verify(text.mapToItem(row, 0, 0).x + text.contentWidth <= width, width + ": " + text.contentWidth)
                verify(text.mapToItem(row, 0, 0).y + text.height <= row.implicitHeight + 1, String(width))
            }
        }

        function test_a_limit_says_how_long_it_can_be_sent() {
            const hintOf = function(name) {
                for (let item = shown(name); item; item = item.parent)
                    if (item.hint !== undefined) return item.hint
                return ""
            }
            const row = fake.position("riskyOwner", "warning", "160.00")
            row.mint = Object.assign({}, row.mint, { feeErodesLimit: true, limit: "ratio" })
            fake.positions = [row]
            open()
            press("stableManage")
            for (const operation of ["mint", "repay"]) {
                press("stableAction_" + operation)
                verify(hintOf("stableAmount").indexOf("if you send it within the next 1 minute") > 0, hintOf("stableAmount"))
                press("stableOperationCancel")
            }
        }

        // Past the limit the app says that the rest is up to the user.
        function test_a_wait_past_the_limit_says_the_next_step_is_not_sent() {
            open()
            const flow = { kind: "close", ownerId: "healthyOwner", state: "running", error: "", current: 0, canStopWaiting: true, goesOn: true, blocks: "0",
                steps: [{ name: "repay", status: "pending", transactionId: "abcdefabcdefabcdef" }, { name: "close", status: "waiting" }] }
            app.show("position", "healthyOwner")
            fake.flow = flow
            wait(50)
            verify(shown("stableFlowStopHint").text.indexOf("more than fifteen minutes") > 0)
            fake.flow = Object.assign({}, flow, { state: "unknown", error: "inclusion_timeout", goesOn: false })
            wait(50)
            verify(shown("stableFlowStopHint").text.indexOf("next step isn't sent from here by itself") > 0)
            verify(shown("stableFlowResume") === null)
        }

        function test_what_was_never_sent_is_said() {
            open()
            app.show("position", "healthyOwner")
            const step = { name: "deposit", status: "unknown" }
            const flow = { kind: "deposit", ownerId: "healthyOwner", state: "unknown", error: "restored", current: 0, canStopWaiting: true, blocks: "9", untouched: false, steps: [step] }
            for (const error of ["restored", "submission_unknown"]) {
                fake.flow = Object.assign({}, flow, { error: error })
                wait(20)
                verify(shown("stableFlowError").message.indexOf("never sent") < 0)
                fake.flow = Object.assign({}, flow, { error: error, blocks: "10", untouched: true })
                wait(20)
                const said = shown("stableFlowError").message
                verify(said.indexOf("never sent") > 0 && said.indexOf("Right before it sends") > 0, said)
            }
            // One that is known to have been sent says what it said before.
            fake.flow = Object.assign({}, flow, { error: "inclusion_timeout", blocks: "12" })
            wait(20)
            verify(shown("stableFlowError").message.indexOf("It was sent") > 0)
        }

        // Sixth review, 2: this copy sees the first step land while another one sends the next.
        function test_what_another_copy_may_still_send_is_not_called_unsent() {
            open()
            app.show("position", "healthyOwner")
            const steps = [{ name: "open", status: "unknown", transactionId: "abcdefabcdefabcdef" }, { name: "mint", status: "waiting" }]
            const flow = { kind: "open", ownerId: "healthyOwner", state: "unknown", error: "restored", current: 0, canStopWaiting: false, goesOn: false, blocks: "1", steps: steps }
            fake.flow = flow
            wait(50)
            verify(shown("stableFlowStopHint").text.indexOf("Another running copy of the app may still send it") > 0)
            fake.flow = Object.assign({}, flow, { state: "failed", error: "interrupted", steps: [Object.assign({}, steps[0], { status: "done" }), steps[1]] })
            wait(50)
            const says = shown("stableFlowError").message
            verify(says.indexOf("may still send them") > 0 && says.indexOf("Check the position first") > 0, says)
            verify(says.indexOf("were not sent") < 0 && says.indexOf("changed nothing") < 0, says)
            verify(says.indexOf("steps marked done are final") > 0, says)
        }

        // Sixth review, 4.
        function test_an_incomplete_list_of_accounts_is_used_and_named_data() {
            return [{ tag: "deposit" }, { tag: "withdraw" }, { tag: "mint" }, { tag: "repay" }]
        }
        function test_an_incomplete_list_of_accounts_is_used_and_named(data) {
            fake.holdingsError = "holdings_incomplete"
            open()
            press("stableManage")
            press("stableAction_" + data.tag)
            shown("stableAmount").text = "100"
            tryVerify(function() { return shown("stableOperationSubmit").enabled })
            verify(shown("stableHoldingsIncomplete").message.indexOf("may be missing") > 0)
            fake.holdingsError = ""
            wait(50)
            verify(shown("stableHoldingsIncomplete") === null)
        }
        function test_an_incomplete_list_never_makes_an_account() {
            fake.stablecoinHoldings = []
            fake.holdingsError = "holdings_incomplete"
            open()
            press("stableManage")
            press("stableAction_mint")
            shown("stableAmount").text = "100"
            wait(400)
            verify(!shown("stableOperationSubmit").enabled)
            verify(shown("stableOperationError").message.indexOf("already have one for this stablecoin") > 0)
            verify(shown("stableHoldingsIncomplete") === null)
        }

        // An amount the position can't give has no "after".
        function test_a_change_without_a_result_shows_what_is_now() {
            const change = Qt.createComponent("../../qml/parts/StableChange.qml")
            const row = createTemporaryObject(change, app, { width: 500, label: "Collateral locked", before: "560", after: "" })
            compare(row.changes, false)
            compare(findChild(row, "stableChangeAfter").text, "560")
        }

        function test_the_reason_for_the_limit_is_the_right_one() {
            const rows = JSON.parse(JSON.stringify(fake.positions))
            const said = function(limit) {
                for (const row of rows) row.mint = Object.assign({}, row.mint, { feeErodesLimit: true, limit: limit })
                fake.positions = JSON.parse(JSON.stringify(rows))
                wait(50)
                for (let item = shown("stableAmount"); item; item = item.parent)
                    if (item.hint !== undefined) return item.hint
                return ""
            }
            open()
            press("stableManage")
            press("stableAction_mint")
            verify(said("ratio").indexOf("below the minimum") > 0, said("ratio"))
            const ceiling = said("debt_ceiling")
            verify(ceiling.indexOf("may still lend") > 0, ceiling)
            verify(ceiling.indexOf("below the minimum") < 0, ceiling)
            verify(said("none").indexOf("below the minimum") < 0, said("none"))
        }

        function test_a_wallet_without_collateral_is_told_what_to_do() {
            fake.collateralHoldings = []
            open()
            press("stableOpenPosition")
            press("stableFromPublic")
            const field = shown("stableOpenCollateral")
            let said = ""
            for (let item = field; item && item !== app && said === ""; item = item.parent)
                if (item.hint !== undefined) said = item.hint
            verify(said.indexOf("Send some to one of its public accounts") > 0, said)
            verify(said.indexOf("Protocol page") > 0, said)
        }

        // Finding 9.
        function test_nothing_is_called_safe_and_the_margin_is_named() {
            open()
            const texts = []
            const collect = function(item) {
                if (!item.visible) return
                if (typeof item.text === "string") texts.push(item.text)
                for (const child of item.children) collect(child)
            }
            collect(app)
            const all = texts.join("|")
            verify(!/\bSafe\b/.test(all), all)
            verify(all.indexOf("10.00 points above minimum") >= 0, all)
        }

        function test_the_risks_name_what_the_administrator_can_do_and_what_closing_costs() {
            fake.positions = []
            open()
            verify(shown("stableRiskClosing").text.indexOf("more stablecoins than you minted") > 0)
        }

        // Finding 10.
        function test_a_paused_price_needs_a_price_feed() {
            fake.protocol = Object.assign(fake.state(false, "stale"), { isRedemptionPricePaused: true, isFeePaused: false })
            open()
            compare(shown("stablePausedNotice").title, "The redemption price has paused")
            verify(shown("stablePausedNotice").message.indexOf("usable market price") > 0)
            verify(shown("stableStaleNotice").message.indexOf("seven days") > 0)
            // One of them has paused, so there is no "each".
            verify(shown("stablePausedNotice").message.indexOf("It stops seven days") === 0, shown("stablePausedNotice").message)
            fake.protocol = Object.assign(fake.state(false, "stale"), { isRedemptionPricePaused: true, isFeePaused: true })
            wait(50)
            verify(shown("stablePausedNotice").message.indexOf("Each stops seven days") === 0)
        }

        // Finding 13.
        function test_a_preview_names_accounts_program_and_network() {
            open()
            press("stableManage")
            press("stableAction_deposit")
            shown("stableAmount").text = "100"
            tryVerify(function() { return shown("stablePreview") !== null })
            compare(shown("stablePreviewProgram").full, "cccccccccccccccccccc")
            compare(shown("stablePreviewNetwork").full, "http://127.0.0.1:3040")
            compare(shown("stablePreviewCollateralAccount").full, "collateralHolding")
            compare(shown("stablePreviewFeePayer").full, "payer")
            compare(shown("stablePreviewStablecoinAccount"), null)
        }

        function test_a_deposit_that_stays_inside_the_margin_says_so() {
            fake.answer = { status: "ok", preview: Object.assign(preview(true, ""), { staysClose: true, after: fake.standing("warning", "160.00") }) }
            open()
            press("stableManage")
            press("stableAction_deposit")
            shown("stableAmount").text = "1"
            tryVerify(function() { return shown("stableOperationStaysClose") !== null })
            verify(shown("stableOperationSubmit").enabled)
        }

        function test_the_fee_is_blamed_only_when_there_is_one() {
            open()
            press("stableManage")
            press("stableAction_mint")
            let field = shown("stableAmount")
            while (field.hint === undefined) field = field.parent
            compare(field.hint.indexOf("fee"), -1)
            const row = fake.position("riskyOwner", "warning", "160.00")
            row.mint = Object.assign({}, row.mint, { feeErodesLimit: true })
            fake.positions = [row]
            verify(field.hint.indexOf("fee alone soon takes") > 0)
        }

        function test_opening_uses_a_new_account() {
            open()
            press("stableOpenPosition")
            press("stableFromPublic")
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
            press("stableFromPublic")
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
            fake.flow = { kind: "close", ownerId: "riskyOwner", state: "failed", error: "position_changed", reason: "",
                steps: [{ name: "repay", status: "done" }, { name: "withdraw", status: "failed" }, { name: "close", status: "waiting" }] }
            open()
            press("stableFlowResume")
            // Not at once: first it shows what is left to repay.
            compare(fake.started, null)
            tryVerify(function() { return shown("stableOperationSubmit") && shown("stableOperationSubmit").enabled })
            press("stableOperationSubmit")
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
        // What an action says while it runs and after it, with the amounts of a token that has 18
        // decimals. 290 is what a 390 px window leaves the app.
        function test_an_action_fits_data() {
            const id = "878592aa00aa00aa00aa00aa00aa00aa00aa00aa00aa00aa00aa00aa0000a466"
            const step = function(name, status) { return { name: name, status: status, transactionId: status === "waiting" ? "" : id, feePaid: status === "done" ? "1312544" : "" } }
            const flows = {
                done: { kind: "open", state: "done", ownerId: "healthyOwner", steps: [step("open", "done"), step("mint", "done")] },
                slow: { kind: "close", state: "running", ownerId: "healthyOwner", canStopWaiting: true, blocks: "0", steps: [step("repay", "pending"), step("close", "waiting")] },
                unknown: { kind: "close", state: "unknown", error: "inclusion_timeout", ownerId: "healthyOwner", canStopWaiting: true, goesOn: true, mayBeIncluded: true, steps: [step("repay", "unknown"), step("close", "waiting")] },
                failed: { kind: "close", state: "failed", error: "interrupted", ownerId: "healthyOwner", steps: [step("repay", "done"), step("close", "failed")] }
            }
            const rows = []
            for (const width of [290, 390, 700, 1280])
                for (const name in flows) rows.push({ tag: name + " at " + width, width: width, flow: flows[name] })
            return rows
        }
        function test_an_action_fits(data) {
            const large = JSON.parse(JSON.stringify(fake.positions))
            for (const position of large) {
                position.standing.collateralAmount = "600000000000000000000"
                position.standing.debtText = "200000017999100809905.671462"
                position.standing.debtAmount = "200000017999100809906"
            }
            fake.positions = large
            open(data.width)
            app.show("position", "healthyOwner")
            fake.flow = data.flow
            wait(100)
            verify(shown("stableFlow") !== null)
            check(app, app, data.width, data.tag)
            const card = shown("stableFlow")
            const edge = card.mapToItem(app, card.width, 0).x
            for (const name of ["stableFlowTransaction", "stableFlowDismiss", "stableFlowStop", "stableFlowError"]) {
                const item = findChild(card, name)
                if (item && item.visible) verify(item.mapToItem(app, item.width, 0).x <= edge, name)
            }
        }

        function test_what_is_missing_for_liquidations_is_one_quiet_line_data() {
            return [
                { tag: "no module", found: { state: "missing" }, says: "isn't installed" },
                { tag: "never", found: { state: "never" }, says: "takes no liquidations" },
                { tag: "another", found: { state: "none" }, says: "isn't set to this stablecoin" },
                { tag: "unread", found: { state: "failed" }, says: "couldn't be read" },
                { tag: "nothing", found: { state: "ready", coverage: "complete", lastBlock: 37500, rows: [] }, says: "None of your positions was liquidated, up to block 37500" },
                { tag: "not looked", found: { state: "ready", coverage: "not_scanned", rows: [] }, says: "not all blocks were looked at" },
                { tag: "behind", found: { state: "ready", coverage: "node_behind", rows: [] }, says: "may be missing" },
                { tag: "no coverage", found: { state: "ready", rows: [] }, says: "not all blocks" }]
        }
        function test_what_is_missing_for_liquidations_is_one_quiet_line(data) {
            open(390)
            fake.liquidations = data.found
            tryVerify(function() { return shown("stableLiquidationsLine") !== null })
            verify(shown("stableLiquidationsLine").text.indexOf(data.says) >= 0, shown("stableLiquidationsLine").text)
            compare(shown("stableLiquidated"), null)
            if (data.tag !== "nothing") verify(shown("stableLiquidationsLine").text.indexOf("None of") < 0)
            compare(shown("stableLook") !== null, data.tag === "not looked" || data.tag === "no coverage")
            check(app, app, 390, data.tag)
        }

        function test_before_the_first_answer_nothing_is_said_about_liquidations() {
            open(1280)
            compare(shown("stableLiquidationsLine"), null)
        }

        function test_a_liquidated_position_shows_what_the_chain_says() {
            open(390)
            const bad = fake.auction("second", "finished", 0)
            delete bad.reward
            bad.collateralSeized = "a lot"
            fake.liquidations = { state: "ready", coverage: "complete", lastBlock: 5, rows: [bad, fake.auction("first", "claimable", 90), fake.auction("third", "open", 90)] }
            tryVerify(function() { return shown("stableLiquidated") !== null })
            // What can be claimed comes first.
            compare(shown("stableSeized").value, "300")
            compare(shown("stableCleared").value, "100")
            compare(shown("stablePenalty").value, "10")
            compare(shown("stableSold").value, "200")
            compare(shown("stableReturned").value, "90")
            compare(shown("stableLiquidatedAt").value, "2026-09-21 14:13 UTC")
            compare(shown("stableLiquidationsLine"), null)
            // Never 0 for what isn't known.
            fake.liquidations = { state: "ready", coverage: "complete", rows: [bad] }
            tryVerify(function() { return shown("stablePenalty") && shown("stablePenalty").value === "unknown" })
            compare(shown("stableSeized").value, "unknown")
            compare(shown("stableReturned").value, "90")
            compare(shown("stableClaim"), null)
            check(app, app, 390, "liquidated")
        }

        function test_a_claim_says_what_it_costs_and_shows_before_it_is_sent() {
            open(390)
            fake.liquidations = { state: "ready", coverage: "complete", rows: [fake.auction("first", "claimable", 90)] }
            press("stableClaim")
            tryVerify(function() { return shown("stableClaimFee") !== null })
            compare(fake.started, null)
            compare(shown("stableClaimFee").value, "1,234")
            compare(shown("stableClaimPayer").value, "payer")
            verify(shown("stableClaimPublic").text.indexOf("Public:") >= 0)
            check(app, app, 390, "claim")
            // The same numbers read again don't take the question away.
            fake.liquidations = { state: "ready", coverage: "complete", rows: [fake.auction("first", "claimable", 90)] }
            wait(50)
            verify(shown("stableClaimFee") !== null)
            press("stableClaim")
            tryVerify(function() { return fake.started !== null })
            compare(fake.started.operation, "claim")
            compare(fake.started.collateralAmount, "90")
            compare(fake.started.toId, "collateralHolding")
            compare(fake.started.agreedFee.setAside, "2000")
            // Claimed since: the button is gone.
            fake.liquidations = { state: "ready", coverage: "complete", rows: [fake.auction("first", "finished", 0)] }
            tryVerify(function() { return shown("stableClaim") === null })
        }

        function test_a_refused_claim_says_why() {
            open(1280)
            fake.liquidations = { state: "ready", coverage: "complete", rows: [fake.auction("first", "claimable", 90)] }
            fake.claimPlan = { status: "error", error: "nothing_to_claim" }
            press("stableClaim")
            tryVerify(function() { return shown("stableClaimError") !== null })
            verify(shown("stableClaimError").message.indexOf("Nothing is left to claim") >= 0)
            compare(fake.started, null)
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
                    // The line under the tabs slides to its new place, on a busy machine slowly.
                    wait(50)
                    tryVerify(function() { return overrun(app, app, width) === "" }, 5000)
                    check(app, app, width, step[0] + " at " + width)
                }
            }
        }
        function check(item, app, width, where) {
            const found = overrun(item, app, width)
            verify(found === "", where + ": " + found)
        }
        // The first item that ends past the window, or nothing.
        function overrun(item, app, width) {
            for (const child of item.children) {
                if (!child.visible || child.width <= 0 || child.height <= 0) continue
                // Parked beside the window (a page of the wallet menu): not on screen.
                if (child.mapToItem(app, 0, 0).x >= width) continue
                const right = child.mapToItem(app, child.width, 0).x
                // What a list scrolls is as wide as the list and starts anywhere; its items count.
                if (right > width + 1 && child !== item.contentItem) return child + " " + child.objectName + " ends at " + right
                const inside = overrun(child, app, width)
                if (inside !== "") return inside
            }
            return ""
        }
    }
}
