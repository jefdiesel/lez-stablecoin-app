#ifndef STABLECOIN_POSITION_MARK_H
#define STABLECOIN_POSITION_MARK_H

#include <QString>
#include <QVariantList>

// What a read of the chain said about one position, to tell whether it has caught up with
// a transaction: every operation changes the collateral, the debt or the existence.
//
// "absent" only when the read covered the account and found nothing. Empty when it
// didn't cover it, which says nothing about the position.
QString positionMark(const QVariantList& positions, const QVariantList& unreadAccounts,
                     const QString& ownerId);

// Whether a read after an applied transaction still shows the state before it.
bool isBehind(const QString& before, const QString& now);

#endif // STABLECOIN_POSITION_MARK_H
