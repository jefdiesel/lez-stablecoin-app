#ifndef STABLECOIN_POSITION_MARK_H
#define STABLECOIN_POSITION_MARK_H

#include <QString>

// Decimal strings without leading zeros, compared as numbers. An empty one is smaller
// than any other.
bool isLarger(const QString& a, const QString& b);

// Whether a read of an account still shows it from before a transaction it signed.
//
// Every included transaction, applied or reverted, takes the signer's nonce one further.
// So a read is up to date once its nonce is past the one the transaction was signed at,
// whether or not the position itself looks different. A read without a nonce didn't
// cover the account and says nothing.
bool isBehind(const QString& nonceSignedAt, const QString& nonceRead);

#endif // STABLECOIN_POSITION_MARK_H
