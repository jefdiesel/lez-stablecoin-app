#ifndef LOGOS_OPERATION_FLOW_H
#define LOGOS_OPERATION_FLOW_H

#include <functional>

#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>

// One user action as the transactions it needs, sent one after the other.
//
// A program runs one operation in one transaction, so opening a loan and drawing it is
// two, and repaying in full and closing up to three. The next one is sent only after the
// sequencer's receipt says the last was applied. An included transaction that reverted
// ends the flow as a failure: its fee was charged and nothing else changed.
//
// A transaction can have been accepted although the wallet reported an error or nothing
// at all. The flow is then "unknown", and stays so until the chain settles it: by a
// receipt, or by the nonces of the accounts that signed. A transaction is good for one
// nonce of each signer. While those haven't moved, it may still go through. Once one is
// past it, it either did or never will.
//
// The wallet picks that nonce itself when it sends, and doesn't say which. So the nonces
// are read before and again after it answered. The later ones count: they can't be lower
// than the ones it picked, or a transaction that still waits would be declared dead.
//
// A slow network is not a failure. While the sequencer answers that the transaction still
// waits, and few blocks have come since, the action goes on, for up to `limitMilliseconds`.
class OperationFlow : public QObject {
    Q_OBJECT

public:
    // In the context of every step but the first: the nonces before the last one that was applied.
    // A read that still shows the signer's is older than that step.
    static inline const QString PASSED = QStringLiteral("passed");

    // `context` is the caller's own: what it needs to submit the steps, kept with the
    // record of a sent transaction.
    struct Calls {
        // The signers' nonces now, and the height of the chain: { status, nonces, block }.
        std::function<QVariantMap(const QVariantMap& context)> nonces;
        // Keeps the record of a transaction across restarts, or drops it when empty.
        // Called before the transaction is sent; an error code stops it from being sent,
        // empty means it was written. The context's recordId tells one transaction's
        // record from another's, and its actionId is the same for all steps of an action.
        // OperationRecords has what this must do when several copies of the app run.
        std::function<QString(const QVariantMap& context, const QVariantMap& record)> save;
        // Submits the named step. Returns { status, transactionId } or an error;
        // submission_unknown when it may have been sent all the same. No answer counts as
        // that too, so whatever can fail before sending belongs in `check`, or needs an
        // error code of its own.
        std::function<QVariantMap(const QString& step, QVariantMap& context)> submit;
        // What became of a transaction: { status, transactionStatus, feePaid }, with
        // transactionStatus pending, applied or reverted. An error receipt_unavailable
        // says that asking again won't help.
        std::function<QVariantMap(const QString& transactionId)> receipt;
        // Whether a step still holds. Asked before every step after the first, because the
        // caller's own checks were at the click. { status: ok }, or an error, and then the
        // step is not sent; no answer is one too (check_unanswered). With skip: true there is
        // nothing left for this step to do, and the flow goes on. May be left out.
        std::function<QVariantMap(const QString& step, const QVariantMap& context)> check = {};
        // What became of a submission whose answer this flow didn't get, by what remember()
        // kept in the context: { transactionId } if it was sent, { state: working } while it
        // is still being made, { error } if it surely wasn't sent, and nothing when nobody
        // knows. Asked while there is no transaction id. May be left out.
        std::function<QVariantMap(const QVariantMap& context)> resume = {};
    };

    explicit OperationFlow(Calls calls, QObject* parent = nullptr);

    bool isRunning() const { return m_state == QStringLiteral("running"); }
    bool isUnknown() const { return m_state == QStringLiteral("unknown"); }
    void start(const QString& kind, const QString& ownerId, const QStringList& steps,
               const QVariantMap& context = {});
    // Goes on asking about a transaction an earlier run sent. Never sends anything.
    void restore(const QVariantMap& record);
    // For `submit`: adds to the context and its record on disk before it answers.
    void remember(const QString& key, const QString& value);
    // Whether restore() can use it.
    static bool isRecord(const QVariantMap& record);
    // Whether the transaction of a record can't be waiting any more, by its signers'
    // nonces `now`. Completes a record whose nonces weren't read after it was sent.
    static bool isPast(QVariantMap& record, const QVariantMap& now);
    // Whether a signer moved on around the time it was sent: by this transaction or another.
    static bool mayBeIncluded(const QVariantMap& record);
    // Forgets the flow without touching its record: another wallet is open, or none.
    void suspend();
    // Takes an ended flow off the screen. Does nothing while a transaction is open.
    void clear();
    // Stops waiting for the open transaction, once that is allowed. Returns its record.
    QVariantMap stopWaiting();
    QVariantMap value() const;

    // How often to ask for a receipt.
    int pollMilliseconds = 2000;
    // How long after sending the user can stop waiting, and how long the network may be
    // silent before the transaction counts as unknown.
    int patienceMilliseconds = 180000;
    // How long an action waits for one of its transactions and still sends the next. The
    // caller's checks must hold for as long, or the next step can be refused. Tests
    // shorten all three.
    static constexpr int LIMIT_MILLISECONDS = 900000;
    int limitMilliseconds = LIMIT_MILLISECONDS;
    // A network that makes blocks takes a transaction within a few. Past this many it
    // counts as unknown too.
    static constexpr int BLOCKS_TO_WAIT = 10;
    // How many blocks a nonce must have been past a transaction, still without a receipt,
    // before the transaction counts as dead. State and receipts needn't appear together.
    static constexpr int BLOCKS_TO_SETTLE = 3;

signals:
    void changed();
    // Chain state may have changed. Comes before the changed() that shows it. `nonces`
    // are the signers' while the transaction that settled still waited, so a read that
    // includes it is past them; empty when none settled.
    void settled(const QString& ownerId, const QVariantMap& nonces);

private:
    void submitCurrent();
    void poll();
    void askAgainIn(int milliseconds);
    // Asks `resume`. True when there is nothing else to ask now.
    bool resumes();
    void applied(const QString& feePaid);
    void setStep(const char* key, const QString& value);
    // The transaction can still go through: keep asking, send nothing.
    void leaveOpen(const QString& error, const QString& reason = {});
    // The transaction is settled, or was never sent: the flow ends here.
    void fail(const QString& error, const QString& reason = {}, bool settledOnChain = false);
    // Reads the nonces again after the wallet answered.
    void readNoncesAfter();
    QVariantMap record() const;
    static bool isOver(qint64 since, int milliseconds);
    bool canStopWaiting() const;
    // Whether to send the next step now that this one was applied.
    bool goesOn() const;
    int blocksSinceSent() const;
    bool isUntouched() const;
    QVariantMap settledPast() const { return m_waitedAt.isEmpty() ? m_before : m_waitedAt; }

    Calls m_calls;
    QTimer m_timer;
    QString m_kind;
    QString m_ownerId;
    QString m_state;
    QString m_error;
    QString m_reason;
    QVariantList m_steps;
    int m_current = 0;
    QVariantMap m_context;
    // About the transaction of the current step.
    QString m_transactionId;
    // The signers' nonces before it was sent.
    QVariantMap m_before;
    // And the highest it can have been sent with. Not known yet while `m_nonces` is empty.
    QVariantMap m_nonces;
    // The same, once a receipt asked for later said that it was still waiting. Until then
    // `m_nonces` may have been read after it was included.
    QVariantMap m_waitedAt;
    qint64 m_sentAt = 0;
    // When the sequencer last said that it still waits, or when it was sent.
    qint64 m_heardAt = 0;
    // When the next question was due.
    qint64 m_dueAt = 0;
    // The height after it was sent; 0 while not known.
    int m_sentBlock = 0;
    // Started here and not taken up from a record: the user is waiting for the rest.
    bool m_startedHere = false;
    // What the last poll told about the wait.
    QVariantMap m_told;
    // The height at which a nonce was first seen past it, or below the ones before it.
    int m_pastSince = 0;
    int m_belowSince = 0;
    // The height at the last read.
    int m_block = 0;
    bool m_noReceipts = false;
    // It is still being made, and nothing was sent yet.
    bool m_working = false;
    // Changes with start, restore and suspend: a call that spans one is not for us any more.
    quint64 m_session = 0;
};

#endif // LOGOS_OPERATION_FLOW_H
