#include "PositionMark.h"

#include <QVariantMap>

QString positionMark(const QVariantList& positions, const QVariantList& unreadAccounts,
                     const QString& ownerId)
{
    for (const QVariant& entry : positions) {
        const QVariantMap position = entry.toMap();
        if (position.value(QStringLiteral("ownerId")).toString() != ownerId)
            continue;
        const QVariantMap standing = position.value(QStringLiteral("standing")).toMap();
        return standing.value(QStringLiteral("collateralAmount")).toString() + QLatin1Char('/')
            + standing.value(QStringLiteral("normalizedDebtAmount")).toString();
    }
    return unreadAccounts.contains(ownerId) ? QString() : QStringLiteral("absent");
}

bool isBehind(const QString& before, const QString& now)
{
    return now.isEmpty() || now == before;
}
