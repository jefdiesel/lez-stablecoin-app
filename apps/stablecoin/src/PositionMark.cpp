#include "PositionMark.h"

bool isLarger(const QString& a, const QString& b)
{
    return a.size() != b.size() ? a.size() > b.size() : a > b;
}

bool isBehind(const QString& nonceSignedAt, const QString& nonceRead)
{
    return !isLarger(nonceRead, nonceSignedAt);
}
