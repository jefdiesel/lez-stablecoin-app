#include "OperationFlow.h"

#include <utility>

namespace {

QString text(const QVariantMap& map, const char* key)
{
    return map.value(QLatin1String(key)).toString();
}

} // namespace

OperationFlow::OperationFlow(Calls calls, QObject* parent)
    : QObject(parent)
    , m_calls(std::move(calls))
{
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &OperationFlow::poll);
}

void OperationFlow::start(const QString& kind, const QString& ownerId, const QStringList& steps)
{
    if (isRunning() || steps.isEmpty())
        return;
    m_kind = kind;
    m_ownerId = ownerId;
    m_state = QStringLiteral("running");
    m_error.clear();
    m_reason.clear();
    m_steps.clear();
    for (const QString& name : steps)
        m_steps.append(QVariantMap { { QStringLiteral("name"), name },
                                     { QStringLiteral("status"), QStringLiteral("waiting") } });
    m_current = 0;
    // Return to the caller first: submitting blocks while the wallet simulates.
    QTimer::singleShot(0, this, &OperationFlow::submitCurrent);
    emit changed();
}

void OperationFlow::clear()
{
    if (isRunning())
        return;
    m_state.clear();
    m_steps.clear();
    emit changed();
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
    };
}

void OperationFlow::submitCurrent()
{
    QVariantMap step = m_steps.at(m_current).toMap();
    step[QStringLiteral("status")] = QStringLiteral("submitting");
    m_steps[m_current] = step;
    emit changed();

    const QVariantMap result = m_calls.submit(text(step, "name"));
    const QString transactionId = text(result, "transactionId");
    if (text(result, "status") != QStringLiteral("ok") || transactionId.isEmpty()) {
        const QString error = text(result, "error");
        fail(error.isEmpty() ? QStringLiteral("backend_error") : error, text(result, "reason"));
        return;
    }
    step[QStringLiteral("status")] = QStringLiteral("pending");
    step[QStringLiteral("transactionId")] = transactionId;
    m_steps[m_current] = step;
    m_waited = 0;
    m_timer.start(pollMilliseconds);
    emit changed();
}

void OperationFlow::poll()
{
    QVariantMap step = m_steps.at(m_current).toMap();
    const QVariantMap receipt = m_calls.receipt(text(step, "transactionId"));
    const QString outcome = text(receipt, "transactionStatus");
    if (outcome == QStringLiteral("applied")) {
        step[QStringLiteral("status")] = QStringLiteral("done");
        step[QStringLiteral("feePaid")] = text(receipt, "feePaid");
        m_steps[m_current] = step;
        // Read the chain before showing the outcome, or the view would say "done" beside
        // the position as it was before.
        emit settled(text(step, "name"));
        if (m_current + 1 == m_steps.size()) {
            m_state = QStringLiteral("done");
            emit changed();
            return;
        }
        ++m_current;
        submitCurrent();
        return;
    }
    if (outcome == QStringLiteral("reverted")) {
        step[QStringLiteral("feePaid")] = text(receipt, "feePaid");
        m_steps[m_current] = step;
        fail(QStringLiteral("transaction_reverted"));
        return;
    }
    // No receipt yet, or the sequencer did not answer. Neither says the transaction
    // failed, so keep asking, and never send it twice.
    m_waited += pollMilliseconds;
    if (m_waited >= patienceMilliseconds) {
        fail(QStringLiteral("inclusion_timeout"), text(receipt, "error"));
        return;
    }
    m_timer.start(pollMilliseconds);
}

void OperationFlow::fail(const QString& error, const QString& reason)
{
    QVariantMap step = m_steps.at(m_current).toMap();
    step[QStringLiteral("status")] = QStringLiteral("failed");
    m_steps[m_current] = step;
    emit settled({});
    m_state = QStringLiteral("failed");
    m_error = error;
    m_reason = reason;
    emit changed();
}
