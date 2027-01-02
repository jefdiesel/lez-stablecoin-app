#pragma once

#include <functional>
#include <memory>
#include <string>
#include <utility>

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QTemporaryDir>
#include <QStringList>
#include <QVariantMap>

#include "private_actions.h"

// The wallet of the test provider: its accounts besides "payer" and "me", and how many were made.
extern QMap<QString, bool> walletOthers;
extern int walletAccountsCreated;

// Test doubles for the generated module clients: a chain small enough to read, on which
// a test decides when transactions land and what the wallet answers.

namespace logos {
struct CallError {
    std::string code;
    std::string message;
    bool ok() const { return code.empty(); }
};
}

struct Timeout {
    int ms;
    explicit Timeout(int milliseconds = 20000) : ms(milliseconds) {}
};

struct FakeChain {
    struct Position {
        int collateral = 0;
        int debt = 0;
    };
    struct Sent {
        QString step;
        QString owner;
        int nonce = 0;
        int payerNonce = 0;
        int amount = 0;
        QString id;
        // What it moves besides the position, for the private way. False: it can't.
        std::function<bool()> moves;
    };
    // What an account holds for the private way. -1: no holding of that token yet.
    struct Funds {
        bool hidden = false;
        int native = 0;
        int collateral = -1;
        int stablecoin = -1;
    };
    static constexpr int FEE = 5;
    // Of a private step, now; and the most that was allowed for the last one.
    int fee = FEE;
    int maximumFee = 0;
    int unlimited = 0;
    // Of public steps: the price of gas, 0 if the trial doesn't tell, and the limit each was sent with.
    int gasPrice = 2;
    QStringList limits;
    // The price rises between the last look at it and the proof.
    int feeAtTheProof = 0;
    QMap<QString, Funds> funds;
    // Token accounts for the stablecoin that hold nothing, before the usual one.
    QStringList emptyStablecoin;
    // The proof takes this long, and what happens at its end instead of an answer.
    std::function<void()> duringProof;
    int proofs = 0;
    // The name the last private step was given, and what became of it by now, if that is known.
    QString submissionId;
    QStringList submissionIds;
    QVariantMap submission;
    // What became of those that were answered at once.
    QMap<QString, QVariantMap> ended;
    // The wallet can't try a private transaction out, and doesn't say why.
    bool trialFails = false;
    // It signs nothing, as the lez_core that was published first.
    bool cannotSign = false;
    // The program refuses what is tried out from public accounts.
    bool trialReverts = false;
    // For this many questions about nonces the node answers as it would have before.
    int staleReads = 0;
    QMap<QString, Funds> oldFunds;
    void goStale(int questions)
    {
        staleReads = questions;
        oldFunds = funds;
        oldNonces = nonces;
    }
    // What these accounts hold can't be read.
    QStringList unreadFunds;
    // Runs before what accounts hold is read: the wallet's new ones appear.
    std::function<void()> beforeFunds;

    QMap<QString, Position> positions;
    QMap<QString, int> nonces;
    QStringList unread;
    int minimumRatio = 150;
    // The transactions waiting for a block. One per owner and nonce, as in LEZ.
    QList<Sent> pending;
    QMap<QString, QString> receipts;
    // Everything the wallet accepted, in order.
    QList<Sent> accepted;
    bool includeAtOnce = true;
    bool revertNext = false;
    // The chain took it, but the caller hears this instead of a transaction ID.
    QString lostAnswer;
    // The same, as a failure of the call itself.
    std::string callError;
    bool sequencerDown = false;
    // Only what the protocol's own accounts hold can't be read.
    bool protocolDown = false;
    int nonceQuestions = 0;
    bool receiptsUnavailable = false;
    // Receipts stay "pending" although the state has moved on.
    bool receiptsLag = false;
    // The height, one higher at every question while blocks pass.
    int block = 100;
    bool blocksPass = true;
    // Runs when the wallet is about to pick its nonces: what other clients do just then.
    std::function<void()> beforeSend;
    // The wallet refuses the next transaction with this, having sent nothing.
    QString refuseNext;
    int programInfoFailures = 0;
    bool liquidates = true;
    // Runs once, when the app reads the nonces for the note it is about to write.
    std::function<void()> beforeNote;
    // Seconds since the start, and how many of them add a unit to a debt. 0: no fee.
    int now = 0;
    int secondsPerUnit = 0;
    int minimumDebt = 0;
    int cost(int debt, int at) const { return debt == 0 || secondsPerUnit == 0 ? debt : debt + at / secondsPerUnit; }
    // Reads show the chain as it was when this was set.
    bool readsAreOld = false;
    QMap<QString, Position> oldPositions;
    QMap<QString, int> oldNonces;
    int lastTimeout = 0;
    // The wallet's token accounts: the module says that it couldn't read them, always or for
    // this many questions.
    bool holdingsUnread = false;
    int unreadHoldings = 0;
    int holdingQuestions = 0;
    bool hasStablecoin = true;
    // Accounts the module couldn't read, for as long as this says so.
    QStringList unreadTokenAccounts;
    // Run once, while the answer that was read before is on its way back.
    std::function<void()> duringPositions;
    std::function<void()> duringHoldings;
    // Answers instead of the preview. An empty map is a call that timed out.
    std::function<QVariantMap()> onPreview;

    // The wallet takes longer than anyone waits, and sends it when wakeWallet() is called.
    bool walletIsSlow = false;
    QList<std::function<void()>> asleep;
    void wakeWallet()
    {
        walletIsSlow = false;
        for (const auto& go : std::exchange(asleep, {})) go();
    }

    void freezeReads()
    {
        readsAreOld = true;
        oldPositions = positions;
        oldNonces = nonces;
    }
    void apply(const Sent& sent)
    {
        ++nonces[sent.owner];
        if (sent.owner != QStringLiteral("payer") && !sent.moves)
            ++nonces[QStringLiteral("payer")];
        if (revertNext || (sent.moves && !sent.moves())) {
            revertNext = false;
            receipts[sent.id] = QStringLiteral("reverted");
            return;
        }
        receipts[sent.id] = QStringLiteral("applied");
        // It leaves the position as it is.
        if (sent.step == QStringLiteral("claim")) return;
        Position& position = positions[sent.owner];
        if (sent.step == QStringLiteral("transfer") || sent.step == QStringLiteral("prepare")) {
            if (position.collateral == 0 && position.debt == 0)
                positions.remove(sent.owner);
        } else if (sent.step == QStringLiteral("open") || sent.step == QStringLiteral("deposit"))
            position.collateral += sent.amount;
        else if (sent.step == QStringLiteral("withdraw"))
            position.collateral -= sent.amount;
        else if (sent.step == QStringLiteral("mint"))
            position.debt += sent.amount;
        else if (sent.step == QStringLiteral("repay"))
            position.debt -= qMin(position.debt, sent.amount);
        else if (sent.step == QStringLiteral("close"))
            positions.remove(sent.owner);
        if (sent.step == QStringLiteral("holding") && positions.value(sent.owner).collateral == 0)
            positions.remove(sent.owner);
    }
    void includePending()
    {
        const QList<Sent> block = pending;
        pending.clear();
        for (const Sent& sent : block)
            apply(sent);
    }
    // The nonce that the next one must have.
    QVariantMap expected;
    QVariantMap send(const QString& step, const QString& owner, int amount, logos::CallError* error, Timeout timeout,
                     const std::function<bool()>& moves = {})
    {
        lastTimeout = timeout.ms;
        const auto refuse = [&](const QString& code) {
            return QVariantMap { { QStringLiteral("status"), QStringLiteral("error") },
                                 { QStringLiteral("error"), code } };
        };
        if (sequencerDown)
            return refuse(QStringLiteral("submission_unknown"));
        if (walletIsSlow) {
            asleep << [this, step, owner, amount, timeout, moves] { send(step, owner, amount, nullptr, timeout, moves); };
            return refuse(QStringLiteral("submission_unknown"));
        }
        if (beforeSend)
            beforeSend();
        const QVariantMap must = std::exchange(expected, {});
        if (!must.isEmpty() && must.value(QStringLiteral("nonce")).toString()
                != QString::number(nonces.value(must.value(QStringLiteral("accountId")).toString())))
            return refuse(QStringLiteral("nonce_moved"));
        if (!refuseNext.isEmpty()) {
            const QString code = refuseNext;
            refuseNext.clear();
            return refuse(code);
        }
        const int payerNonce = moves ? -1 - int(accepted.size()) : nonces.value(QStringLiteral("payer"));
        for (const Sent& other : pending)
            if ((other.owner == owner && other.nonce == nonces.value(owner)) || other.payerNonce == payerNonce)
                return refuse(QStringLiteral("submission_unknown"));
        const Sent sent { step, owner, nonces.value(owner), payerNonce, amount,
                          QStringLiteral("tx%1").arg(accepted.size()), moves };
        accepted << sent;
        receipts[sent.id] = QStringLiteral("pending");
        if (includeAtOnce)
            apply(sent);
        else
            pending << sent;
        if (!callError.empty() && error) {
            error->code = callError;
            callError.clear();
            return {};
        }
        if (!lostAnswer.isEmpty()) {
            const QString answer = lostAnswer;
            lostAnswer.clear();
            return refuse(answer);
        }
        return { { QStringLiteral("status"), QStringLiteral("ok") }, { QStringLiteral("error"), QString() },
                 { QStringLiteral("transactionId"), sent.id } };
    }
};

struct FakeStablecoinModule {
    FakeChain* chain;

    static QVariantMap ok(const QString& key = {}, const QVariant& value = {})
    {
        QVariantMap result { { QStringLiteral("status"), QStringLiteral("ok") }, { QStringLiteral("error"), QString() } };
        if (!key.isEmpty())
            result[key] = value;
        return result;
    }
    static QVariantMap failed(const QString& error)
    {
        return { { QStringLiteral("status"), QStringLiteral("error") }, { QStringLiteral("error"), error } };
    }
    static QString owner(const QVariantMap& request) { return request.value(QStringLiteral("ownerId")).toString(); }
    static int number(const QVariantMap& request, const char* key) { return request.value(QLatin1String(key)).toString().toInt(); }

    QVariantMap standing(const FakeChain::Position& position) const
    {
        const int ratio = position.debt == 0 ? 0 : position.collateral * 100 / position.debt;
        return { { QStringLiteral("collateralAmount"), QString::number(position.collateral) },
                 { QStringLiteral("normalizedDebtAmount"), QString::number(position.debt) },
                 { QStringLiteral("minimumRatio"), QString::number(chain->minimumRatio) },
                 { QStringLiteral("ratio"), QString::number(ratio) },
                 { QStringLiteral("status"), position.debt == 0 ? QStringLiteral("no_debt")
                       : ratio < chain->minimumRatio ? QStringLiteral("below_minimum") : QStringLiteral("healthy") } };
    }
    QVariantMap programInfo()
    {
        if (chain->programInfoFailures > 0) {
            --chain->programInfoFailures;
            return {};
        }
        QVariantMap result = ok(QStringLiteral("programIdHex"), QStringLiteral("program"));
        result[QStringLiteral("programId")] = QStringLiteral("program");
        return result;
    }
    QVariantMap protocolState()
    {
        if (chain->sequencerDown || chain->protocolDown) return failed(QStringLiteral("account_read_failed"));
        return ok(QStringLiteral("protocol"), QVariantMap {
            { QStringLiteral("programId"), QStringLiteral("program") },
            { QStringLiteral("programsKnown"), true },
            { QStringLiteral("liquidation"), chain->liquidates ? QVariant(QVariantMap { { QStringLiteral("ratioPercent"), QStringLiteral("150.00") } }) : QVariant() },
            { QStringLiteral("collateralDefinitionId"), QStringLiteral("collateral") },
            { QStringLiteral("stablecoinDefinitionId"), QStringLiteral("stable") } });
    }
    QVariantMap positions(const QVariantMap&)
    {
        if (chain->sequencerDown) return failed(QStringLiteral("account_read_failed"));
        const auto& shown = chain->readsAreOld ? chain->oldPositions : chain->positions;
        const auto& numbers = chain->readsAreOld ? chain->oldNonces : chain->nonces;
        QVariantList rows;
        QVariantMap nonces;
        for (auto entry = shown.cbegin(); entry != shown.cend(); ++entry)
            if (!chain->unread.contains(entry.key()))
                rows << QVariantMap { { QStringLiteral("ownerId"), entry.key() },
                                      { QStringLiteral("standing"), standing(entry.value()) } };
        for (auto entry = numbers.cbegin(); entry != numbers.cend(); ++entry)
            if (!chain->unread.contains(entry.key()))
                nonces[QStringLiteral("hex-") + entry.key()] = QString::number(entry.value());
        QVariantMap result = ok(QStringLiteral("positions"), rows);
        result[QStringLiteral("unreadAccounts")] = QVariant(chain->unread).toList();
        result[QStringLiteral("accountNonces")] = nonces;
        if (chain->duringPositions) std::exchange(chain->duringPositions, nullptr)();
        return result;
    }
    QVariantMap tokenHoldings()
    {
        ++chain->holdingQuestions;
        if (chain->sequencerDown || chain->holdingsUnread) return failed(QStringLiteral("account_read_failed"));
        if (chain->unreadHoldings > 0) {
            --chain->unreadHoldings;
            return failed(QStringLiteral("account_read_failed"));
        }
        const auto holding = [this](const char* id) {
            return chain->unreadTokenAccounts.contains(QLatin1String(id)) ? QVariantList() : QVariantList { QVariantMap { { QStringLiteral("accountId"), QLatin1String(id) },
                                                { QStringLiteral("balance"), QStringLiteral("1000") } } };
        };
        QVariantMap result = ok(QStringLiteral("collateral"), holding("collateralHolding"));
        QVariantList stablecoins = chain->hasStablecoin ? holding("stableHolding") : QVariantList();
        for (const QString& id : std::as_const(chain->emptyStablecoin))
            stablecoins << QVariantMap { { QStringLiteral("accountId"), id }, { QStringLiteral("balance"), QStringLiteral("0") } };
        result[QStringLiteral("stablecoin")] = stablecoins;
        result[QStringLiteral("unreadAccounts")] = QVariant(chain->unreadTokenAccounts).toList();
        if (chain->duringHoldings) std::exchange(chain->duringHoldings, nullptr)();
        return result;
    }
    QVariantMap accountNonces(const QVariantMap& request)
    {
        ++chain->nonceQuestions;
        if (chain->sequencerDown) return failed(QStringLiteral("account_read_failed"));
        if (chain->beforeNote && request.value(QStringLiteral("accountIds")).toList().size() > 1) {
            const auto once = std::exchange(chain->beforeNote, nullptr);
            once();
        }
        const QMap<QString, int>& seen = chain->staleReads > 0 ? chain->oldNonces : chain->nonces;
        QVariantMap nonces;
        for (const QVariant& id : request.value(QStringLiteral("accountIds")).toList())
            nonces[id.toString()] = QString::number(seen.value(id.toString()));
        if (chain->staleReads > 0) --chain->staleReads;
        return ok(QStringLiteral("nonces"), nonces);
    }
    QVariantMap previewOperation(const QVariantMap& request)
    {
        // A copy: it may take itself out while it runs.
        if (const auto answer = chain->onPreview) return answer();
        if (chain->sequencerDown) return failed(QStringLiteral("account_read_failed"));
        const QString operation = request.value(QStringLiteral("operation")).toString();
        if (chain->readsAreOld && operation != QStringLiteral("open") && !chain->oldPositions.contains(owner(request)))
            return failed(QStringLiteral("position_not_found"));
        const FakeChain::Position before = chain->positions.value(owner(request));
        FakeChain::Position after = before;
        after.collateral += number(request, "collateralAmount") * (operation == QStringLiteral("withdraw") ? -1 : 1);
        after.debt += operation == QStringLiteral("repay") ? -qMin(after.debt, number(request, "stablecoinAmount"))
                                                           : number(request, "stablecoinAmount");
        QVariantMap preview {
            { QStringLiteral("before"), standing(before) }, { QStringLiteral("after"), standing(after) },
            { QStringLiteral("allowed"), after.debt == 0 || after.collateral * 100 >= after.debt * chain->minimumRatio } };
        if (!preview[QStringLiteral("allowed")].toBool())
            preview[QStringLiteral("violation")] = QStringLiteral("position_undercollateralized");
        if (operation == QStringLiteral("repay") && chain->secondsPerUnit != 0) {
            // As the module: what is left must be nothing or the minimum debt, now and
            // still two minutes from now.
            const auto accepted = [&](int at) {
                const int left = chain->cost(before.debt, at) - number(request, "stablecoinAmount");
                return left <= 0 || left >= chain->minimumDebt;
            };
            preview[QStringLiteral("allowed")] = accepted(chain->now);
            if (accepted(chain->now) && !accepted(chain->now + 120))
                preview[QStringLiteral("violationLater")] = QStringLiteral("debt_below_minimum");
        }
        QVariantMap answer = preview;
        const QVariantMap shown = request.value(QStringLiteral("shown")).toMap();
        // As the module: only what the user was told counts.
        answer[QStringLiteral("changed")] = !shown.isEmpty()
            && (shown.value(QStringLiteral("before")) != preview.value(QStringLiteral("before"))
                || shown.value(QStringLiteral("after")) != preview.value(QStringLiteral("after")));
        return ok(QStringLiteral("preview"), answer);
    }
    QVariantMap projectPosition(const QVariantMap&) { return ok(QStringLiteral("projection"), QVariantMap()); }
    QVariantMap transactionStatus(const QVariantMap& request)
    {
        if (chain->receiptsUnavailable) return failed(QStringLiteral("receipt_unavailable"));
        if (chain->sequencerDown) return failed(QStringLiteral("account_read_failed"));
        if (chain->receiptsLag) return ok(QStringLiteral("transactionStatus"), QStringLiteral("pending"));
        return ok(QStringLiteral("transactionStatus"),
                  chain->receipts.value(request.value(QStringLiteral("transactionId")).toString(), QStringLiteral("pending")));
    }
    // The private way: the module proves when a private account takes part.
    static QString word(const QVariantMap& request, const char* key) { return request.value(QLatin1String(key)).toString(); }
    static int* part(FakeChain::Funds& funds, const QString& asset)
    {
        return asset == QStringLiteral("native") ? &funds.native
            : asset == QStringLiteral("collateral") ? &funds.collateral : &funds.stablecoin;
    }
    QVariantMap prove(const QString& step, const QVariantMap& request, int amount, const std::function<bool()>& moves,
                      logos::CallError* error, Timeout timeout)
    {
        const QString payer = word(request, "feePayerId");
        const QString signer = request.contains(QStringLiteral("signerId")) ? word(request, "signerId") : word(request, "ownerId");
        bool hidden = false;
        for (const char* key : { "fromId", "toId", "accountId", "feePayerId", "userCollateralHoldingId", "userStablecoinHoldingId" })
            hidden = hidden || chain->funds.value(word(request, key)).hidden;
        if (request.value(QStringLiteral("dryRun")).toBool()) {
            if (chain->cannotSign) {
                QVariantMap result = failed(QStringLiteral("wallet_submission_failed"));
                result[QStringLiteral("reason")] = QStringLiteral("send: wallet FFI error 99");
                return result;
            }
            if (chain->trialFails) return failed(QStringLiteral("wallet_submission_failed"));
            if (chain->funds.value(payer).native < 2 * chain->fee) return failed(QStringLiteral("fee_payer_short"));
            QVariantMap result = ok(QStringLiteral("estimatedFee"), QString::number(chain->fee));
            result[QStringLiteral("setAside")] = QString::number(2 * chain->fee);
            return result;
        }
        if (chain->trialFails) return failed(QStringLiteral("private_trial_failed"));
        if (hidden) {
            if (chain->feeAtTheProof != 0) chain->fee = std::exchange(chain->feeAtTheProof, 0);
            chain->maximumFee = word(request, "maximumFee").toInt();
            if (chain->maximumFee == 0) ++chain->unlimited;
            if (chain->maximumFee > 0 && 2 * chain->fee > chain->maximumFee) return failed(QStringLiteral("fee_rose"));
        }
        if (chain->funds.value(payer).native < 2 * chain->fee) return failed(QStringLiteral("fee_payer_short"));
        // What was said of an earlier one isn't about this one.
        if (!chain->submissionId.isEmpty() && word(request, "submissionId") != chain->submissionId) chain->submission.clear();
        chain->submissionIds << (chain->submissionId = word(request, "submissionId"));
        const QVariantMap must = request.value(QStringLiteral("expected")).toMap();
        if (!must.isEmpty() && word(must, "nonce") != QString::number(chain->nonces.value(word(must, "accountId"))))
            return failed(QStringLiteral("nonce_moved"));
        if (hidden) {
            ++chain->proofs;
            if (chain->duringProof) std::exchange(chain->duringProof, nullptr)();
        }
        FakeChain* const c = chain;
        QVariantMap sent = chain->send(step, signer, amount, error, timeout, [c, payer, moves] {
            c->funds[payer].native -= c->fee;
            return moves();
        });
        if (!request.value(QStringLiteral("answerAtOnce")).toBool()) return sent;
        if (error && !error->ok()) {
            *error = {};
            sent = failed(QStringLiteral("submission_unknown"));
        }
        chain->ended[chain->submissionId] = sent;
        return ok(QStringLiteral("state"), QStringLiteral("working"));
    }
    static QVariantMap row(const QString& id, const FakeChain::Funds& funds)
    {
        const auto held = [](int amount) { return amount < 0 ? QVariant() : QVariant(QString::number(amount)); };
        return { { QStringLiteral("accountId"), id }, { QStringLiteral("native"), QString::number(funds.native) },
                 { QStringLiteral("collateral"), held(funds.collateral) }, { QStringLiteral("stablecoin"), held(funds.stablecoin) },
                 { QStringLiteral("canHold"), funds.collateral < 0 && funds.stablecoin < 0 } };
    }
    QVariantMap syncPrivateAccounts(logos::CallError* = nullptr, Timeout = Timeout())
    {
        return chain->sequencerDown ? failed(QStringLiteral("account_read_failed")) : ok();
    }
    QVariantMap accountFunds(const QVariantMap& request)
    {
        if (chain->sequencerDown) return failed(QStringLiteral("account_read_failed"));
        if (chain->beforeFunds) chain->beforeFunds();
        const QMap<QString, FakeChain::Funds>& seen = chain->staleReads > 0 ? chain->oldFunds : chain->funds;
        QVariantList rows, unread;
        if (request.contains(QStringLiteral("accountIds"))) {
            for (const QVariant& id : request.value(QStringLiteral("accountIds")).toList()) {
                if (chain->unreadFunds.contains(id.toString())) unread << id;
                else rows << row(id.toString(), seen.value(id.toString()));
            }
        } else {
            for (auto entry = seen.cbegin(); entry != seen.cend(); ++entry)
                if (entry.value().hidden) rows << row(entry.key(), entry.value());
        }
        QVariantMap result = ok(QStringLiteral("accounts"), rows);
        result[QStringLiteral("unreadAccounts")] = unread;
        return result;
    }
    QVariantMap positionAccount(const QVariantMap& request)
    {
        if (chain->sequencerDown) return failed(QStringLiteral("account_read_failed"));
        if (!chain->positions.contains(owner(request))) return failed(QStringLiteral("not_found"));
        const FakeChain::Position position = chain->positions.value(owner(request));
        return ok(QStringLiteral("position"), QVariantMap {
            { QStringLiteral("collateralAmount"), QString::number(position.collateral) },
            { QStringLiteral("normalizedDebtAmount"), QString::number(position.debt) } });
    }
    QVariantMap submissionState(const QVariantMap& request, logos::CallError* error = nullptr, Timeout = Timeout())
    {
        if (silent && error) {
            error->code = "timeout";
            return {};
        }
        const QString id = word(request, "submissionId");
        if (chain->submission.isEmpty() || id != chain->submissionId) {
            if (forgets || !chain->ended.contains(id)) return failed(QStringLiteral("submission_not_found"));
            QVariantMap known = ok(QStringLiteral("state"), QStringLiteral("ended"));
            known[QStringLiteral("result")] = chain->ended.value(id);
            return known;
        }
        QVariantMap known = chain->submission;
        known[QStringLiteral("status")] = QStringLiteral("ok");
        return known;
    }
    QVariantMap prepareHolding(const QVariantMap& r, logos::CallError* e = nullptr, Timeout t = Timeout())
    {
        const QString id = word(r, "accountId"), asset = word(r, "asset");
        // From public accounts it is one step like the others.
        if (word(r, "feePayerId") == QStringLiteral("payer") && !chain->funds.value(id).hidden && !r.contains(QStringLiteral("submissionId")))
            return send("holding", { { QStringLiteral("ownerId"), id }, { QStringLiteral("feePayerId"), QStringLiteral("payer") },
                                     { QStringLiteral("dryRun"), r.value(QStringLiteral("dryRun")) },
                                     { QStringLiteral("maximumFee"), r.value(QStringLiteral("maximumFee")) },
                                     { QStringLiteral("expected"), r.value(QStringLiteral("expected")) } }, "amount", e, t);
        FakeChain* const c = chain;
        return prove(QStringLiteral("prepare"), r, 0, [c, id, asset] {
            int* const held = part(c->funds[id], asset);
            if (*held >= 0) return false;
            *held = 0;
            return true;
        }, e, t);
    }
    QVariantMap transferFunds(const QVariantMap& r, logos::CallError* e = nullptr, Timeout t = Timeout())
    {
        const QString from = word(r, "fromId"), to = word(r, "toId"), asset = word(r, "asset");
        const int amount = number(r, "amount");
        FakeChain* const c = chain;
        return prove(QStringLiteral("transfer"), r, amount, [c, from, to, asset, amount] {
            int* const paid = part(c->funds[from], asset);
            if (*paid < amount || *part(c->funds[to], asset) < 0) return false;
            *part(c->funds[from], asset) -= amount;
            *part(c->funds[to], asset) += amount;
            return true;
        }, e, t);
    }
    // One of the position's own steps with a holding of the private way.
    QVariantMap sendPrivately(const QString& step, const QVariantMap& request, int amount, logos::CallError* error, Timeout timeout)
    {
        const bool collateral = step == QStringLiteral("open") || step == QStringLiteral("deposit") || step == QStringLiteral("withdraw");
        const QString id = word(request, collateral ? "userCollateralHoldingId" : "userStablecoinHoldingId");
        const bool in = step == QStringLiteral("withdraw") || step == QStringLiteral("mint");
        FakeChain* const c = chain;
        return prove(step, request, amount, [c, id, collateral, in, amount, step] {
            if (step == QStringLiteral("close")) return true;
            int& held = collateral ? c->funds[id].collateral : c->funds[id].stablecoin;
            if (held < (in ? 0 : amount)) return false;
            held += in ? amount : -amount;
            return true;
        }, error, timeout);
    }

    QVariantMap send(const char* step, const QVariantMap& request, const char* amount, logos::CallError* error, Timeout timeout)
    {
        if (chain->funds.contains(owner(request)) && word(request, "feePayerId") != QStringLiteral("payer"))
            return sendPrivately(QLatin1String(step), request, number(request, amount), error, timeout);
        if (request.value(QStringLiteral("dryRun")).toBool()) {
            QVariantMap result = ok(QStringLiteral("estimatedFee"), QStringLiteral("5"));
            if (chain->gasPrice > 0) {
                result[QStringLiteral("gasPrice")] = QString::number(chain->gasPrice);
                result[QStringLiteral("leastLimit")] = QStringLiteral("6");
            }
            result[QStringLiteral("wouldRevert")] = chain->cannotSign || chain->trialReverts;
            return result;
        }
        chain->limits << word(request, "maximumFee");
        chain->expected = request.value(QStringLiteral("expected")).toMap();
        return chain->send(QLatin1String(step), owner(request), number(request, amount), error, timeout);
    }
    QVariantMap openPosition(const QVariantMap& r, logos::CallError* e = nullptr, Timeout t = Timeout()) { return send("open", r, "initialCollateralAmount", e, t); }
    QVariantMap depositCollateral(const QVariantMap& r, logos::CallError* e = nullptr, Timeout t = Timeout()) { return send("deposit", r, "amount", e, t); }
    QVariantMap withdrawCollateral(const QVariantMap& r, logos::CallError* e = nullptr, Timeout t = Timeout()) { return send("withdraw", r, "amount", e, t); }
    QVariantMap generateDebt(const QVariantMap& r, logos::CallError* e = nullptr, Timeout t = Timeout()) { return send("mint", r, "amount", e, t); }
    QVariantMap repayDebt(const QVariantMap& r, logos::CallError* e = nullptr, Timeout t = Timeout()) { return send("repay", r, "amount", e, t); }
    QVariantMap repayAndCloseStep(const QVariantMap& request, logos::CallError* e = nullptr, Timeout t = Timeout())
    {
        if (!chain->positions.contains(owner(request)))
            return ok(QStringLiteral("step"), QStringLiteral("done"));
        const FakeChain::Position position = chain->positions.value(owner(request));
        const QString step = position.debt != 0 ? QStringLiteral("repay")
            : position.collateral != 0 ? QStringLiteral("withdraw") : QStringLiteral("close");
        const QString expected = request.value(QStringLiteral("expectedStep")).toString();
        if (!expected.isEmpty()
            && (expected != step || step == QStringLiteral("repay") && !word(request, "maximumBurn").isEmpty() && position.debt > number(request, "maximumBurn")))
            return failed(QStringLiteral("position_changed"));
        QVariantMap submission = request;
        submission[QStringLiteral("amount")] = QString::number(step == QStringLiteral("repay") ? position.debt : position.collateral);
        QVariantMap result = send(step.toLatin1().constData(), submission, "amount", e, t);
        result[QStringLiteral("step")] = step;
        return result;
    }

    // The module's own actions, on this chain. They and their notes live on when the app is closed.
    using Json = nlohmann::json;
    static Json toJson(const QVariantMap& map)
    {
        return Json::parse(QJsonDocument(QJsonObject::fromVariantMap(map)).toJson(QJsonDocument::Compact).toStdString());
    }
    static QVariantMap fromJson(const Json& map)
    {
        return QJsonDocument::fromJson(QByteArray::fromStdString(map.dump())).object().toVariantMap();
    }
    using Actions = stablecoin_module::private_actions::Actions;
    std::shared_ptr<QTemporaryDir> folder = std::make_shared<QTemporaryDir>();
    std::shared_ptr<Actions> running;
    stablecoin_module::private_notes::Notes book() const
    {
        return stablecoin_module::private_notes::Notes(folder->path().toStdString(), "program", "chain");
    }
    QVariantMap note(const QString& ownerId) const
    {
        const Json positions = book().read().positions;
        return fromJson(positions.value(ownerId.toStdString(), Json::object()));
    }
    Json called(const std::string& method, const Json& asked)
    {
        using Call = std::function<QVariantMap(const QVariantMap&, logos::CallError*)>;
        const std::map<std::string, Call> calls {
            { "syncPrivateAccounts", [this](const QVariantMap&, logos::CallError* e) { return syncPrivateAccounts(e); } },
            { "accountNonces", [this](const QVariantMap& r, logos::CallError*) { return accountNonces(r); } },
            { "accountFunds", [this](const QVariantMap& r, logos::CallError*) { return accountFunds(r); } },
            { "positionAccount", [this](const QVariantMap& r, logos::CallError*) { return positionAccount(r); } },
            { "positions", [this](const QVariantMap& r, logos::CallError*) { return positions(r); } },
            { "protocolState", [this](const QVariantMap&, logos::CallError*) { return protocolState(); } },
            // The clock whose code this module knows.
            { "clockProgram", [](const QVariantMap&, logos::CallError*) { return QVariantMap { { QStringLiteral("status"), QStringLiteral("ok") } }; } },
            { "previewOperation", [this](const QVariantMap& r, logos::CallError*) { return previewOperation(r); } },
            { "transactionStatus", [this](const QVariantMap& r, logos::CallError*) { return transactionStatus(r); } },
            { "submissionState", [this](const QVariantMap& r, logos::CallError* e) { return submissionState(r, e); } },
            { "prepareHolding", [this](const QVariantMap& r, logos::CallError* e) { return prepareHolding(r, e); } },
            { "transferFunds", [this](const QVariantMap& r, logos::CallError* e) { return transferFunds(r, e); } },
            { "openPosition", [this](const QVariantMap& r, logos::CallError* e) { return openPosition(r, e); } },
            { "depositCollateral", [this](const QVariantMap& r, logos::CallError* e) { return depositCollateral(r, e); } },
            { "withdrawCollateral", [this](const QVariantMap& r, logos::CallError* e) { return withdrawCollateral(r, e); } },
            { "generateDebt", [this](const QVariantMap& r, logos::CallError* e) { return generateDebt(r, e); } },
            { "repayDebt", [this](const QVariantMap& r, logos::CallError* e) { return repayDebt(r, e); } },
            { "repayAndCloseStep", [this](const QVariantMap& r, logos::CallError* e) { return repayAndCloseStep(r, e); } } };
        logos::CallError error;
        const QVariantMap answer = calls.at(method)(fromJson(asked), &error);
        return error.ok() ? toJson(answer) : Json { { "status", "error" }, { "error", "submission_unknown" } };
    }
    Actions& actions()
    {
        if (running) return *running;
        stablecoin_module::private_actions::Host host;
        host.call = [this](const std::string& method, const Json& asked) { return called(method, asked); };
        host.accounts = [this]() -> std::optional<stablecoin_module::private_actions::Host::Accounts> {
            stablecoin_module::private_actions::Host::Accounts own;
            own.open = { "payer", "me", "collateralHolding", "stableHolding" };
            for (const QString& id : std::as_const(chain->emptyStablecoin)) own.open.insert(id.toStdString());
            for (auto other = walletOthers.cbegin(); other != walletOthers.cend(); ++other)
                (other.value() ? own.open : own.hidden).insert(other.key().toStdString());
            return own;
        };
        host.makeAccount = [](bool isPublic) {
            const QString made = QStringLiteral("fresh%1").arg(++walletAccountsCreated);
            walletOthers[made] = isPublic;
            return made.toStdString();
        };
        // The app names some in the wallet's spelling.
        host.spell = [](const std::string& id) { return id.rfind("hex-", 0) == 0 ? id.substr(4) : id; };
        host.notes = [this] { return book(); };
        host.newId = [this] { return "action" + std::to_string(++ids); };
        host.now = [] { return QDateTime::currentMSecsSinceEpoch(); };
        running = std::make_shared<Actions>(std::move(host));
        return *running;
    }
    int ids = 0;
    // The module doesn't answer, or its process is a new one.
    bool silent = false, forgets = false;
    QVariantMap privateAccounts(const QVariantMap& r) { return fromJson(actions().accounts(toJson(r))); }
    QVariantMap previewPrivate(const QVariantMap& r, logos::CallError* = nullptr, Timeout = Timeout()) { return fromJson(actions().preview(toJson(r))); }
    QVariantMap startPrivate(const QVariantMap& r, logos::CallError* = nullptr, Timeout = Timeout()) { return fromJson(actions().start(toJson(r))); }
    QVariantMap nextPrivateStep(const QVariantMap& r, logos::CallError* = nullptr, Timeout = Timeout()) { return fromJson(actions().next(toJson(r))); }
    QVariantMap unfinishedPrivate(const QVariantMap& r) { return fromJson(actions().overview(toJson(r))); }
    QVariantMap dismissPrivate(const QVariantMap& r) { return fromJson(actions().dismiss(toJson(r))); }
    QVariantMap checkPublicUse(const QVariantMap& r) { return fromJson(actions().checkPublicUse(toJson(r))); }
    QVariantMap agreePublicUse(const QVariantMap& r) { return fromJson(actions().agreePublicUse(toJson(r))); }
};

struct FakeLezCore {
    FakeChain* chain;
    int get_current_block_height()
    {
        if (chain->sequencerDown)
            return 0;
        return chain->blocksPass ? ++chain->block : chain->block;
    }
    QString account_id_to_base58(const QString& id) { return id; }
    QString account_id_from_base58(const QString& id) { return QStringLiteral("hex-") + id; }
};

// The auctions of liquidated positions, as liquidation_module tells them.
struct FakeLiquidationModule {
    FakeChain* chain;
    bool installed = true;
    bool configured = true;
    QString stablecoin = QStringLiteral("program");
    QString coverage = QStringLiteral("complete");
    int scannedTo = 0;
    int asked = 0;
    int synced = 0;
    QVariantList rows;
    QStringList askedFor;
    // What the next calls answer instead.
    std::function<QVariantMap()> onClaim;
    std::function<QVariantMap()> onPreview;
    std::function<QVariantMap()> onOwn;
    int maximumFee = 9;
    QVariantMap lastClaim;

    static QVariantMap failed(const char* error) { return { { QStringLiteral("status"), QStringLiteral("error") }, { QStringLiteral("error"), QLatin1String(error) } }; }
    static QVariantMap ok(QVariantMap values = {})
    {
        values[QStringLiteral("status")] = QStringLiteral("ok");
        values[QStringLiteral("error")] = QString();
        return values;
    }
    bool gone(logos::CallError* error)
    {
        ++asked;
        if (!installed && error) *error = { "object_unavailable", "not loaded" };
        return !installed;
    }
    static QVariantMap auction(const QString& position, int left, const char* status = "claimable")
    {
        return { { QStringLiteral("auctionId"), QStringLiteral("auction-") + position }, { QStringLiteral("positionId"), position },
                 { QStringLiteral("status"), QLatin1String(status) }, { QStringLiteral("openedAt"), QStringLiteral("1790000000000") },
                 { QStringLiteral("collateralSeized"), QStringLiteral("300") }, { QStringLiteral("reward"), QStringLiteral("10") },
                 { QStringLiteral("collateralSold"), QString::number(290 - left) }, { QStringLiteral("collateralClaimed"), QStringLiteral("0") },
                 { QStringLiteral("collateralLeft"), QString::number(left) }, { QStringLiteral("debtToCover"), QStringLiteral("100") } };
    }
    QVariantMap* find(const QVariantMap& request)
    {
        static QVariantMap found;
        for (const QVariant& row : std::as_const(rows))
            if (row.toMap().value(QStringLiteral("auctionId")) == request.value(QStringLiteral("auctionId"))) {
                found = row.toMap();
                return &found;
            }
        return nullptr;
    }
    QVariantMap programInfo(logos::CallError* error = nullptr, Timeout = Timeout())
    {
        return gone(error) ? QVariantMap() : configured ? ok() : failed("config_missing");
    }
    QVariantMap deployment(logos::CallError* error = nullptr, Timeout = Timeout())
    {
        return gone(error) ? QVariantMap() : ok({ { QStringLiteral("deployment"), QVariantMap { { QStringLiteral("stablecoinProgramId"), stablecoin } } } });
    }
    QVariantMap ownAuctions(const QVariantMap& request, logos::CallError* error = nullptr, Timeout = Timeout())
    {
        if (gone(error)) return {};
        if (onOwn) return onOwn();
        askedFor = request.value(QStringLiteral("positionIds")).toStringList();
        return ok({ { QStringLiteral("auctions"), rows }, { QStringLiteral("coverage"), coverage },
                    { QStringLiteral("block"), 1000 }, { QStringLiteral("scannedTo"), scannedTo } });
    }
    QVariantMap sync(const QVariantMap&, logos::CallError* error = nullptr, Timeout = Timeout())
    {
        if (gone(error)) return {};
        ++synced;
        scannedTo = qMin(1000, scannedTo + 400);
        if (scannedTo == 1000) coverage = QStringLiteral("complete");
        return ok({ { QStringLiteral("scannedTo"), scannedTo }, { QStringLiteral("lastBlock"), 1000 },
                    { QStringLiteral("upToDate"), scannedTo == 1000 }, { QStringLiteral("unchecked"), 0 } });
    }
    QVariantMap previewClaim(const QVariantMap& request, logos::CallError* error = nullptr, Timeout = Timeout())
    {
        if (gone(error)) return {};
        if (onPreview) return onPreview();
        const QVariantMap* row = find(request);
        if (!row) return failed("auction_not_found");
        const QString status = row->value(QStringLiteral("status")).toString();
        const QString payer = request.value(QStringLiteral("feePayerId")).toString();
        if (status == QStringLiteral("claimable") && chain->funds.contains(payer) && chain->funds.value(payer).native < 5)
            return ok({ { QStringLiteral("accepted"), false }, { QStringLiteral("refusals"), QVariantList { QVariantMap {
                { QStringLiteral("code"), QStringLiteral("fee_payer_short") } } } } });
        if (status != QStringLiteral("claimable"))
            return ok({ { QStringLiteral("accepted"), false }, { QStringLiteral("refusals"), QVariantList { QVariantMap {
                { QStringLiteral("code"), status == QStringLiteral("open") ? QStringLiteral("auction_running") : QStringLiteral("nothing_to_claim") } } } } });
        return ok({ { QStringLiteral("accepted"), true }, { QStringLiteral("collateral"), row->value(QStringLiteral("collateralLeft")) },
                    { QStringLiteral("ownerId"), row->value(QStringLiteral("positionId")) },
                    { QStringLiteral("fee"), QVariantMap { { QStringLiteral("expected"), QStringLiteral("5") },
                                                           { QStringLiteral("maximum"), QString::number(maximumFee) } } } });
    }
    QVariantMap claimCollateral(const QVariantMap& request, logos::CallError* error = nullptr, Timeout timeout = Timeout())
    {
        if (gone(error)) return {};
        lastClaim = request;
        if (onClaim) return onClaim();
        const QVariantMap about = previewClaim(request);
        if (!about.value(QStringLiteral("accepted")).toBool()) {
            QVariantMap refused = about;
            refused[QStringLiteral("status")] = QStringLiteral("error");
            refused[QStringLiteral("error")] = QStringLiteral("refused");
            return refused;
        }
        const QString owner = about.value(QStringLiteral("ownerId")).toString();
        const QString to = request.value(QStringLiteral("toId")).toString();
        const int left = about.value(QStringLiteral("collateral")).toString().toInt();
        return chain->send(QStringLiteral("claim"), owner, left, error, timeout, [this, to, left, owner] {
            if (chain->funds.contains(to)) chain->funds[to].collateral += left;
            for (QVariant& row : rows) {
                QVariantMap now = row.toMap();
                if (now.value(QStringLiteral("positionId")) != owner) continue;
                now[QStringLiteral("status")] = QStringLiteral("finished");
                now[QStringLiteral("collateralLeft")] = QStringLiteral("0");
                now[QStringLiteral("collateralClaimed")] = QString::number(left);
                row = now;
            }
            return true;
        });
    }
};

struct LogosModules {
    FakeChain chain;
    FakeLezCore lez_core { &chain };
    FakeStablecoinModule stablecoin_module { &chain };
    FakeLiquidationModule liquidation_module { &chain };
};
