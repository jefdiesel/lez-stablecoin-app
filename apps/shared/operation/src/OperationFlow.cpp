#include "OperationFlow.h"

#include <QDateTime>
#include <QPointer>
#include <QUuid>

#include <utility>

#include "NonceOrder.h"

namespace {

// An unknown transaction is asked about less often: it can stay unknown for long.
constexpr int UNKNOWN_POLL_FACTOR = 5;

QString text(const QVariantMap& map, const char* key)
{
    return map.value(QLatin1String(key)).toString();
}

bool isOk(const QVariantMap& result)
{
    return text(result, "status") == QStringLiteral("ok");
}

// Each nonce as it was `before`, or as it is `now` if that is higher.
QVariantMap highest(QVariantMap before, const QVariantMap& now)
{
    for (auto nonce = before.begin(); nonce != before.end(); ++nonce)
        if (const QString later = now.value(nonce.key()).toString(); isLarger(later, nonce.value().toString()))
            nonce.value() = later;
    return before;
}

bool anyLarger(const QVariantMap& a, const QVariantMap& b)
{
    for (auto nonce = a.cbegin(); nonce != a.cend(); ++nonce)
        if (b.contains(nonce.key()) && isLarger(nonce.value().toString(), b.value(nonce.key()).toString()))
            return true;
    return false;
}

} // namespace

OperationFlow::OperationFlow(Calls calls, QObject* parent)
    : QObject(parent)
    , m_calls(std::move(calls))
{
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &OperationFlow::poll);
}

void OperationFlow::start(const QString& kind, const QString& ownerId, const QStringList& steps,
                          const QVariantMap& context)
{
    if (isRunning() || isUnknown() || steps.isEmpty())
        return;
    ++m_session;
    m_kind = kind;
    m_ownerId = ownerId;
    m_context = context;
    m_context[QStringLiteral("actionId")] = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_startedHere = true;
    m_state = QStringLiteral("running");
    m_error.clear();
    m_reason.clear();
    m_steps.clear();
    for (const QString& name : steps)
        m_steps.append(QVariantMap { { QStringLiteral("name"), name },
                                     { QStringLiteral("status"), QStringLiteral("waiting") } });
    m_current = 0;
    // Return to the caller first: submitting blocks while the wallet simulates.
    QTimer::singleShot(0, this, [this, session = m_session] {
        if (session == m_session)
            submitCurrent();
    });
    emit changed();
}

bool OperationFlow::isRecord(const QVariantMap& record)
{
    const int current = record.value(QStringLiteral("current"), -1).toInt();
    return !text(record, "kind").isEmpty() && !text(record, "ownerId").isEmpty()
        && !record.value(QStringLiteral("before")).toMap().isEmpty()
        && !text(record.value(QStringLiteral("context")).toMap(), "recordId").isEmpty()
        && current >= 0 && current < record.value(QStringLiteral("steps")).toList().size();
}

bool OperationFlow::isPast(QVariantMap& record, const QVariantMap& now)
{
    const QVariantMap nonces = record.value(QStringLiteral("nonces")).toMap();
    if (!nonces.isEmpty())
        return anyLarger(now, nonces);
    record[QStringLiteral("nonces")] = highest(record.value(QStringLiteral("before")).toMap(), now);
    return false;
}

bool OperationFlow::mayBeIncluded(const QVariantMap& record)
{
    return anyLarger(record.value(QStringLiteral("nonces")).toMap(), record.value(QStringLiteral("before")).toMap());
}

void OperationFlow::restore(const QVariantMap& record)
{
    if (isRunning() || isUnknown() || !isRecord(record))
        return;
    ++m_session;
    m_kind = text(record, "kind");
    m_ownerId = text(record, "ownerId");
    m_context = record.value(QStringLiteral("context")).toMap();
    m_steps = record.value(QStringLiteral("steps")).toList();
    m_current = record.value(QStringLiteral("current")).toInt();
    m_transactionId = text(record, "transactionId");
    m_before = record.value(QStringLiteral("before")).toMap();
    m_nonces = record.value(QStringLiteral("nonces")).toMap();
    m_waitedAt.clear();
    m_sentAt = text(record, "sentAt").toLongLong();
    m_sentBlock = 0;
    m_startedHere = false;
    m_pastSince = 0;
    m_belowSince = 0;
    m_block = 0;
    m_noReceipts = false;
    m_working = false;
    leaveOpen(QStringLiteral("restored"));
}

void OperationFlow::remember(const QString& key, const QString& value)
{
    m_context[key] = value;
    m_calls.save(m_context, record());
}

void OperationFlow::suspend()
{
    ++m_session;
    m_timer.stop();
    m_state.clear();
    m_steps.clear();
    emit changed();
}

void OperationFlow::clear()
{
    if (isRunning() || isUnknown())
        return;
    m_state.clear();
    m_steps.clear();
    emit changed();
}

QVariantMap OperationFlow::stopWaiting()
{
    if (!canStopWaiting())
        return {};
    const QVariantMap given = record();
    suspend();
    return given;
}

QVariantMap OperationFlow::record() const
{
    return {
        { QStringLiteral("kind"), m_kind },
        { QStringLiteral("ownerId"), m_ownerId },
        { QStringLiteral("context"), m_context },
        { QStringLiteral("steps"), m_steps },
        { QStringLiteral("current"), m_current },
        { QStringLiteral("transactionId"), m_transactionId },
        { QStringLiteral("before"), m_before },
        { QStringLiteral("nonces"), m_nonces },
        { QStringLiteral("sentAt"), QString::number(m_sentAt) },
    };
}

bool OperationFlow::isOver(qint64 since, int milliseconds)
{
    // A clock that was set back must not make the wait endless.
    const qint64 passed = QDateTime::currentMSecsSinceEpoch() - since;
    return passed < 0 || passed >= milliseconds;
}

bool OperationFlow::canStopWaiting() const
{
    const bool open = isUnknown()
        || (isRunning() && text(m_steps.value(m_current).toMap(), "status") == QStringLiteral("pending"));
    return open && !m_working && isOver(m_sentAt, patienceMilliseconds);
}

bool OperationFlow::goesOn() const
{
    // Later than that the amounts were not checked for, and the user may have left.
    return m_startedHere && !isOver(m_sentAt, limitMilliseconds)
        && (isRunning() || m_error == QStringLiteral("inclusion_timeout"));
}

bool OperationFlow::isUntouched() const
{
    return isUnknown() && !m_working && m_transactionId.isEmpty() && !m_nonces.isEmpty()
        && !anyLarger(m_nonces, m_before) && m_pastSince == 0 && m_belowSince == 0
        && blocksSinceSent() >= BLOCKS_TO_WAIT
        // Whoever was still making it would have sent it by then.
        && isOver(m_sentAt, limitMilliseconds);
}

int OperationFlow::blocksSinceSent() const
{
    return m_sentBlock == 0 ? 0 : qMax(0, m_block - m_sentBlock);
}

QVariantMap OperationFlow::value() const
{
    if (m_state.isEmpty())
        return {};
    return {
        { QStringLiteral("kind"), m_kind },       { QStringLiteral("ownerId"), m_ownerId },
        { QStringLiteral("state"), m_state },     { QStringLiteral("steps"), m_steps },
        { QStringLiteral("error"), m_error },     { QStringLiteral("reason"), m_reason },
        { QStringLiteral("current"), m_current },
        { QStringLiteral("canStopWaiting"), canStopWaiting() },
        // Whether a confirmation would still bring the next step.
        { QStringLiteral("goesOn"), m_current + 1 < m_steps.size() && goesOn() },
        { QStringLiteral("blocks"), QString::number(blocksSinceSent()) },
        { QStringLiteral("mayBeIncluded"), isUnknown() && anyLarger(m_nonces, m_before) },
        // Nobody knows a transaction of it, and enough blocks came without a change of its signers.
        { QStringLiteral("untouched"), isUntouched() },
    };
}

void OperationFlow::setStep(const char* key, const QString& value)
{
    QVariantMap step = m_steps.at(m_current).toMap();
    step[QLatin1String(key)] = value;
    m_steps[m_current] = step;
}

void OperationFlow::submitCurrent()
{
    const quint64 session = m_session;
    const QString name = text(m_steps.at(m_current).toMap(), "name");
    m_transactionId.clear();
    m_nonces.clear();
    if (m_current > 0)
        m_context[PASSED] = m_before;
    m_waitedAt.clear();
    m_pastSince = 0;
    m_belowSince = 0;
    m_block = 0;
    m_context[QStringLiteral("recordId")] = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_sentBlock = 0;
    m_noReceipts = false;
    m_working = false;
    setStep("status", QStringLiteral("submitting"));
    emit changed();

    if (m_current > 0 && m_calls.check) {
        const QVariantMap answer = m_calls.check(name, m_context);
        if (session != m_session)
            return;
        if (!isOk(answer)) {
            const QString error = text(answer, "error");
            fail(error.isEmpty() ? QStringLiteral("check_unanswered") : error, text(answer, "reason"));
            return;
        }
        if (answer.value(QStringLiteral("skip")).toBool()) {
            applied({});
            return;
        }
    }

    // First what will tell later whether it went through, then the transaction: after a
    // crash or a lost answer there is no other way to know.
    const QVariantMap before = m_calls.nonces(m_context);
    if (session != m_session)
        return;
    if (!isOk(before)) {
        fail(QStringLiteral("account_read_failed"), text(before, "error"));
        return;
    }
    m_before = before.value(QStringLiteral("nonces")).toMap();
    m_sentAt = QDateTime::currentMSecsSinceEpoch();
    if (const QString problem = m_calls.save(m_context, record()); !problem.isEmpty()) {
        fail(problem);
        return;
    }

    QVariantMap sent = record();
    QVariantMap context = m_context;
    // The caller may wait in here for as long as a proof takes. This object can go meanwhile, and
    // the record is on disk already.
    const QPointer<OperationFlow> guard(this);
    const auto submit = m_calls.submit;
    const QVariantMap result = submit(name, context);
    if (!guard)
        return;
    const QString id = text(result, "transactionId");
    const QString error = text(result, "error");
    const bool accepted = !id.isEmpty();
    const bool unknown = !accepted
        && (error.isEmpty() || error == QStringLiteral("submission_unknown"));
    if (session != m_session) {
        // The wallet was closed meanwhile. The record is all that is left to update.
        // Its nonces are completed when it is restored.
        sent[QStringLiteral("transactionId")] = id;
        m_calls.save(sent.value(QStringLiteral("context")).toMap(), accepted || unknown ? sent : QVariantMap());
        return;
    }
    m_context = context;
    // The wait starts when the wallet answered; simulating can take minutes.
    m_sentAt = QDateTime::currentMSecsSinceEpoch();
    m_heardAt = m_sentAt;
    if (accepted) {
        m_transactionId = id;
        setStep("status", QStringLiteral("pending"));
        setStep("transactionId", id);
        m_calls.save(m_context, record());
        readNoncesAfter();
        if (session != m_session)
            return;
        askAgainIn(pollMilliseconds);
        emit changed();
    } else if (unknown) {
        m_calls.save(m_context, record());
        readNoncesAfter();
        if (session != m_session)
            return;
        leaveOpen(QStringLiteral("submission_unknown"), text(result, "reason"));
    } else {
        fail(error, text(result, "reason"));
    }
}

void OperationFlow::readNoncesAfter()
{
    const quint64 session = m_session;
    const QVariantMap after = m_calls.nonces(m_context);
    // If they can't be read now, the first read that works takes their place.
    if (session != m_session || !isOk(after))
        return;
    m_nonces = highest(m_before, after.value(QStringLiteral("nonces")).toMap());
    m_calls.save(m_context, record());
}

bool OperationFlow::resumes()
{
    if (!m_transactionId.isEmpty() || !m_calls.resume)
        return false;
    const quint64 session = m_session;
    const QVariantMap answer = m_calls.resume(m_context);
    if (session != m_session)
        return true;
    if (const QString id = text(answer, "transactionId"); !id.isEmpty()) {
        m_transactionId = id;
        setStep("transactionId", id);
        m_calls.save(m_context, record());
    } else if (const QString error = text(answer, "error"); !error.isEmpty()) {
        fail(error, text(answer, "reason"));
        return true;
    }
    const bool working = text(answer, "state") == QStringLiteral("working");
    const bool changes = working != m_working;
    m_working = working;
    if (working)
        askAgainIn(pollMilliseconds);
    if (changes) {
        m_error = working ? QStringLiteral("still_working") : QStringLiteral("restored");
        emit changed();
    }
    return working || session != m_session;
}

void OperationFlow::askAgainIn(int milliseconds)
{
    m_dueAt = QDateTime::currentMSecsSinceEpoch() + milliseconds;
    m_timer.start(milliseconds);
}

void OperationFlow::poll()
{
    const quint64 session = m_session;
    // Far later than it was due: this computer slept, or the app stood still. Then it was the app
    // that didn't ask, not the network that was silent. What was sent can be in a block by now.
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_dueAt >= patienceMilliseconds / 4)
        m_heardAt = now;
    if (resumes())
        return;
    QVariantMap receipt;
    if (!m_transactionId.isEmpty() && !m_noReceipts) {
        receipt = m_calls.receipt(m_transactionId);
        if (session != m_session)
            return;
        const QString outcome = text(receipt, "transactionStatus");
        if (outcome == QStringLiteral("applied")) {
            applied(text(receipt, "feePaid"));
            return;
        }
        if (outcome == QStringLiteral("reverted")) {
            setStep("feePaid", text(receipt, "feePaid"));
            fail(QStringLiteral("transaction_reverted"), {}, true);
            return;
        }
        if (outcome == QStringLiteral("pending") && m_waitedAt.isEmpty())
            m_waitedAt = m_nonces;
        if (text(receipt, "error") == QStringLiteral("receipt_unavailable")) {
            // Asking again won't help. The nonces still tell when it is over.
            m_noReceipts = true;
            leaveOpen(QStringLiteral("receipt_unavailable"));
            return;
        }
    }

    // The receipt above was asked for after the height of the last read.
    const int heightBefore = m_block;
    const QVariantMap read = m_calls.nonces(m_context);
    if (session != m_session)
        return;
    const int block = read.value(QStringLiteral("block")).toInt();
    if (isOk(read) && block > 0) {
        m_block = block;
        if (m_sentBlock == 0)
            m_sentBlock = block;
        if (text(receipt, "transactionStatus") == QStringLiteral("pending"))
            m_heardAt = QDateTime::currentMSecsSinceEpoch();
        const QVariantMap now = read.value(QStringLiteral("nonces")).toMap();
        if (m_nonces.isEmpty()) {
            m_nonces = highest(m_before, now);
            m_calls.save(m_context, record());
        }
        if (!anyLarger(now, m_nonces))
            m_pastSince = 0;
        else if (m_pastSince == 0)
            m_pastSince = block;
        if (!anyLarger(m_before, now))
            m_belowSince = 0;
        else if (m_belowSince == 0)
            m_belowSince = block;

        if (m_pastSince != 0 && heightBefore - m_pastSince >= BLOCKS_TO_SETTLE) {
            if (m_noReceipts || m_transactionId.isEmpty()) {
                fail(QStringLiteral("outcome_unreadable"), {}, true);
                return;
            }
            if (text(receipt, "transactionStatus") == QStringLiteral("pending")) {
                fail(QStringLiteral("transaction_replaced"), {}, true);
                return;
            }
        }
        // A nonce never goes down, so this is not the network it was sent to, or that
        // network started over. Neither says that it can't go through: keep the record.
        const QString otherChain = QStringLiteral("other_chain");
        if (m_belowSince != 0 && qAbs(block - m_belowSince) >= BLOCKS_TO_SETTLE) {
            if (m_error != otherChain) {
                leaveOpen(otherChain);
                return;
            }
        } else if (m_belowSince == 0 && m_error == otherChain) {
            m_error = QStringLiteral("inclusion_timeout");
        }
    }

    // Neither a missing receipt nor silence says the transaction failed. Keep asking,
    // and never send it twice.
    const bool manyBlocks = blocksSinceSent() >= BLOCKS_TO_WAIT && isOver(m_sentAt, patienceMilliseconds);
    if (isRunning() && (manyBlocks || isOver(m_heardAt, patienceMilliseconds) || isOver(m_sentAt, limitMilliseconds))) {
        leaveOpen(QStringLiteral("inclusion_timeout"), text(receipt, "error"));
        return;
    }
    askAgainIn(isUnknown() ? pollMilliseconds * UNKNOWN_POLL_FACTOR : pollMilliseconds);
    if (QVariantMap now = value(); isUnknown() || now != m_told) {
        m_told = std::move(now);
        emit changed();
    }
}

void OperationFlow::applied(const QString& feePaid)
{
    const quint64 session = m_session;
    setStep("status", QStringLiteral("done"));
    setStep("feePaid", feePaid);
    m_calls.save(m_context, {});
    // Read the chain before showing the outcome, or the view would say "done" beside
    // the state as it was before.
    emit settled(m_ownerId, settledPast());
    if (session != m_session)
        return;
    if (m_current + 1 == m_steps.size()) {
        m_state = QStringLiteral("done");
        m_error.clear();
        m_reason.clear();
        emit changed();
        return;
    }
    if (!goesOn()) {
        // What is left to do is the user's to start again.
        m_state = QStringLiteral("failed");
        m_error = QStringLiteral("interrupted");
        m_reason.clear();
        emit changed();
        return;
    }
    ++m_current;
    m_state = QStringLiteral("running");
    m_error.clear();
    m_reason.clear();
    submitCurrent();
}

void OperationFlow::leaveOpen(const QString& error, const QString& reason)
{
    setStep("status", QStringLiteral("unknown"));
    m_state = QStringLiteral("unknown");
    m_error = error;
    m_reason = reason;
    askAgainIn(pollMilliseconds);
    emit changed();
}

void OperationFlow::fail(const QString& error, const QString& reason, bool settledOnChain)
{
    const quint64 session = m_session;
    setStep("status", QStringLiteral("failed"));
    m_calls.save(m_context, {});
    emit settled(m_ownerId, settledOnChain ? settledPast() : QVariantMap());
    if (session != m_session)
        return;
    m_state = QStringLiteral("failed");
    m_error = error;
    m_reason = reason;
    emit changed();
}
