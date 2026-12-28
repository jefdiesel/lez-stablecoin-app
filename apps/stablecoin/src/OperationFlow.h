#ifndef STABLECOIN_OPERATION_FLOW_H
#define STABLECOIN_OPERATION_FLOW_H

#include <functional>

#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>

// One user action as the transactions it needs, sent one after the other.
//
// The program runs one operation in one transaction, so "open and mint" is two or
// three and "repay in full and close" up to three. The next one is sent only after the
// sequencer's receipt says the last was applied. An included transaction that reverted
// ends the flow as a failure: its fee was charged and nothing else changed.
class OperationFlow : public QObject {
    Q_OBJECT

public:
    struct Calls {
        // Submits the named step. Returns { status, transactionId } or an error.
        std::function<QVariantMap(const QString& step)> submit;
        // stablecoin_module.transactionStatus()
        std::function<QVariantMap(const QString& transactionId)> receipt;
    };

    explicit OperationFlow(Calls calls, QObject* parent = nullptr);

    bool isRunning() const { return m_state == QStringLiteral("running"); }
    void start(const QString& kind, const QString& ownerId, const QStringList& steps);
    void clear();
    QVariantMap value() const;

    // How often to ask for a receipt, and when to stop waiting. Tests shorten both.
    int pollMilliseconds = 2000;
    int patienceMilliseconds = 180000;

signals:
    void changed();
    // A step was applied, or the flow is ending: chain state may have changed. Comes
    // before the changed() that shows it. `applied` is that step's name, empty when none was.
    void settled(const QString& applied);

private:
    void submitCurrent();
    void poll();
    void fail(const QString& error, const QString& reason = {});

    Calls m_calls;
    QTimer m_timer;
    QString m_kind;
    QString m_ownerId;
    QString m_state;
    QString m_error;
    QString m_reason;
    QVariantList m_steps;
    int m_current = 0;
    int m_waited = 0;
};

#endif // STABLECOIN_OPERATION_FLOW_H
