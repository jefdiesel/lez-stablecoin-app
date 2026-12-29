#ifndef LOGOS_OPERATION_RECORDS_H
#define LOGOS_OPERATION_RECORDS_H

#include <QString>
#include <QVariantMap>

// The records of sent transactions that running copies of an app share, for one wallet,
// program and network:
//
//   open     the transaction that isn't settled yet; one at a time
//   givenUp  those the user stopped waiting for, as long as they can still go through
//   stopped  the actions that must not send their next step, with the time they were
//            stopped at: another copy may be running one
//
// The caller keeps the map in a file, and reads, changes and writes it under one lock.
namespace OperationRecords {

inline const QString OPEN = QStringLiteral("open");
inline const QString GIVEN_UP = QStringLiteral("givenUp");
inline const QString STOPPED = QStringLiteral("stopped");

QString id(const QVariantMap& record);
// Takes out what isn't a record. False if there was any: the rest is still good.
bool keepValid(QVariantMap& records);
// What OperationFlow::Calls::save does to the map: keeps the open record, or drops it when
// `record` is empty. For a new record it can refuse, and then nothing may be sent:
// records_taken if another transaction is open, stopped_elsewhere if the user stopped the
// action in another copy. The caller writes the map in every case: a record given up in
// another copy is completed although the answer is stopped_elsewhere.
QString save(QVariantMap& records, const QVariantMap& context, const QVariantMap& record);
// For a record from OperationFlow::stopWaiting(): it isn't open any more, and the steps
// after it are not sent, whichever copy runs the action.
void giveUp(QVariantMap& records, const QVariantMap& record);
// Drops the marks of actions that wouldn't go on by now anyway.
void forgetStopped(QVariantMap& records);

} // namespace OperationRecords

#endif // LOGOS_OPERATION_RECORDS_H
