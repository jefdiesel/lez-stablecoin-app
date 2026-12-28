#include "OperationFlow.h"

#include <QDateTime>

#include <utility>

#include "PositionMark.h"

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

void OperationFlow::restore(const QVariantMap& record)
{
    const QVariantList steps = record.value(QStringLiteral("steps")).toList();
    const int current = record.value(QStringLiteral("current")).toInt();
    if (isRunning() || isUnknown() || current < 0 || current >= steps.size())
        return;
    ++m_session;
    m_kind = text(record, "kind");
    m_ownerId = text(record, "ownerId");
    m_context = record.value(QStringLiteral("context")).toMap();
    m_steps = steps;
    m_current = current;
    m_transactionId = text(record, "transactionId");
    m_nonces = record.value(QStringLiteral("nonces")).toMap();
    m_sentAt = text(record, "sentAt").toLongLong();
    m_nonceMoved = 0;
    m_noReceipts = false;
    leaveOpen(QStringLiteral("restored"));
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
    if (!isUnknown() || elapsed() < patienceMilliseconds)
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
        { QStringLiteral("nonces"), m_nonces },
        { QStringLiteral("sentAt"), QString::number(m_sentAt) },
    };
}

int OperationFlow::elapsed() const
{
    // A clock that was set back must not make the wait endless.
    const qint64 passed = QDateTime::currentMSecsSinceEpoch() - m_sentAt;
    return passed < 0 ? patienceMilliseconds : int(qMin<qint64>(passed, patienceMilliseconds));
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
        { QStringLiteral("canStopWaiting"), isUnknown() && elapsed() >= patienceMilliseconds },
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
    m_nonceMoved = 0;
    m_noReceipts = false;
    setStep("status", QStringLiteral("submitting"));
    emit changed();

    // First what will tell later whether it went through, then the transaction: after a
    // crash or a lost answer there is no other way to know.
    const QVariantMap before = m_calls.nonces(m_context);
    if (session != m_session)
        return;
    if (!isOk(before)) {
        fail(QStringLiteral("account_read_failed"));
        return;
    }
    m_nonces = before.value(QStringLiteral("nonces")).toMap();
    m_sentAt = QDateTime::currentMSecsSinceEpoch();
    if (!m_calls.save(m_context, record())) {
        fail(QStringLiteral("not_recorded"));
        return;
    }

    QVariantMap sent = record();
    QVariantMap context = m_context;
    const QVariantMap result = m_calls.submit(name, context);
    const QString id = text(result, "transactionId");
    const QString error = text(result, "error");
    const bool accepted = !id.isEmpty();
    const bool unknown = !accepted
        && (error.isEmpty() || error == QStringLiteral("submission_unknown"));
    if (session != m_session) {
        // The wallet was closed meanwhile. The record is all that is left to update.
        sent[QStringLiteral("transactionId")] = id;
        m_calls.save(m_context, accepted || unknown ? sent : QVariantMap());
        return;
    }
    m_context = context;
    // The wait starts when the wallet answered; simulating can take minutes.
    m_sentAt = QDateTime::currentMSecsSinceEpoch();
    if (accepted) {
        m_transactionId = id;
        setStep("status", QStringLiteral("pending"));
        setStep("transactionId", id);
        m_calls.save(m_context, record());
        m_timer.start(pollMilliseconds);
        emit changed();
    } else if (unknown) {
        m_calls.save(m_context, record());
        leaveOpen(QStringLiteral("submission_unknown"), text(result, "reason"));
    } else {
        fail(error, text(result, "reason"));
    }
}

void OperationFlow::poll()
{
    const quint64 session = m_session;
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
        if (text(receipt, "error") == QStringLiteral("receipt_unavailable")) {
            // Asking again won't help. The nonces still tell when it is over.
            m_noReceipts = true;
            leaveOpen(QStringLiteral("receipt_unavailable"));
            return;
        }
    }

    const QVariantMap read = m_calls.nonces(m_context);
    if (session != m_session)
        return;
    const QVariantMap now = read.value(QStringLiteral("nonces")).toMap();
    bool passed = false;
    bool behind = false;
    if (isOk(read)) {
        for (auto nonce = m_nonces.cbegin(); nonce != m_nonces.cend(); ++nonce) {
            passed = passed || isLarger(now.value(nonce.key()).toString(), nonce.value().toString());
            behind = behind || isLarger(nonce.value().toString(), now.value(nonce.key()).toString());
        }
    }
    // Twice, so that a receipt which appears a moment after the nonce moved still counts.
    m_nonceMoved = passed || behind ? m_nonceMoved + 1 : 0;
    if (m_nonceMoved > 1) {
        if (behind) {
            fail(QStringLiteral("other_chain"));
            return;
        }
        if (m_noReceipts || m_transactionId.isEmpty()) {
            fail(QStringLiteral("outcome_unreadable"), {}, true);
            return;
        }
        if (text(receipt, "transactionStatus") == QStringLiteral("pending")) {
            fail(QStringLiteral("transaction_replaced"), {}, true);
            return;
        }
    }

    // Neither a missing receipt nor silence says the transaction failed. Keep asking,
    // and never send it twice.
    if (isRunning() && elapsed() >= patienceMilliseconds) {
        leaveOpen(QStringLiteral("inclusion_timeout"), text(receipt, "error"));
        return;
    }
    m_timer.start(isUnknown() ? pollMilliseconds * UNKNOWN_POLL_FACTOR : pollMilliseconds);
    if (isUnknown())
        emit changed();
}

void OperationFlow::applied(const QString& feePaid)
{
    const quint64 session = m_session;
    setStep("status", QStringLiteral("done"));
    setStep("feePaid", feePaid);
    m_calls.save(m_context, {});
    // Read the chain before showing the outcome, or the view would say "done" beside
    // the position as it was before.
    emit settled(m_ownerId, m_nonces);
    if (session != m_session)
        return;
    if (m_current + 1 == m_steps.size()) {
        m_state = QStringLiteral("done");
        m_error.clear();
        m_reason.clear();
        emit changed();
        return;
    }
    if (isUnknown()) {
        // The user may have left long ago. What is left to do is theirs to start again.
        m_state = QStringLiteral("failed");
        m_error = QStringLiteral("interrupted");
        m_reason.clear();
        emit changed();
        return;
    }
    ++m_current;
    submitCurrent();
}

void OperationFlow::leaveOpen(const QString& error, const QString& reason)
{
    setStep("status", QStringLiteral("unknown"));
    m_state = QStringLiteral("unknown");
    m_error = error;
    m_reason = reason;
    m_timer.start(pollMilliseconds);
    emit changed();
}

void OperationFlow::fail(const QString& error, const QString& reason, bool settledOnChain)
{
    const quint64 session = m_session;
    setStep("status", QStringLiteral("failed"));
    m_calls.save(m_context, {});
    emit settled(m_ownerId, settledOnChain ? m_nonces : QVariantMap());
    if (session != m_session)
        return;
    m_state = QStringLiteral("failed");
    m_error = error;
    m_reason = reason;
    emit changed();
}
