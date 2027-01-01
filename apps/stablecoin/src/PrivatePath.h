#ifndef STABLECOIN_PRIVATE_PATH_H
#define STABLECOIN_PRIVATE_PATH_H

#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVariantMap>

// A position paid for from private accounts, and paid out to them.
//
// Its owner is a public account made for it alone, so that it can be liquidated like any
// other. The owner holds the collateral on its way in and the network fees of everything that
// follows, signs every transaction, and pays for all but the first and the last, which a private
// account pays for. So its nonce tells of each whether it went through, and of two made at the
// same nonce only one can.
//
// What is left to do is worked out from the chain each time, never from what was sent. An
// action that stopped anywhere goes on from there.
namespace PrivatePath {

// The accounts of one position besides its owner. All are used for this position only.
inline const QString TILL = QStringLiteral("till");     // public, for stablecoins to repay with
inline const QString COINS = QStringLiteral("coins");   // private, takes minted stablecoins
inline const QString BACK = QStringLiteral("back");     // private, takes the collateral back
inline const QString CHANGE = QStringLiteral("change"); // private, takes the unused fees back

struct Step {
    QString name;
    // The module's method, and what it is asked.
    QString method;
    QVariantMap request;
    // Whether this device has to prove it, which takes minutes.
    bool proof = false;
    // The most the network may set aside for it at the price it was planned with, a quarter on top.
    QString most;
};

struct Chain {
    bool hasPosition = false;
    QString collateral;
    QString debt;
    // stablecoin_module.accountFunds() rows by account, and those of the private accounts.
    QMap<QString, QVariantMap> funds;
    QList<QVariantMap> savings;
};

struct Plan {
    QList<Step> steps;
    // private_collateral_short, private_stablecoin_short, private_native_short, owner_in_use,
    // not_worth_moving, more_than_there_is, a_fee_stays (with what can move), or empty; and by
    // how much.
    QString error;
    QString shortBy;
    // Of the native token, about: what all steps take in fees, what leaves private accounts for
    // that, and what then stays on the owner for later actions. Empty when the owner is emptied.
    QString fees;
    QString leaves;
    QString stays;
    QStringList names() const;
    int proofs() const;
};

// Which of the four an operation needs, so that they exist before it starts.
QStringList accountsFor(const QVariantMap& request, const Chain& chain);

// What is left of an operation. `request` has operation (open, deposit, withdraw, mint, repay,
// close, or hide: what the account holds goes to private accounts, or only the `assets` named,
// and of the native token no more than nativeAmount), ownerId, the amounts as for the public
// way, maximumBurn for closing, feeEach: what the network sets aside for one proven transfer,
// and estimatedFee: what that is likely to take. For hide a `payer` may be named, a private
// account that pays instead of the owner. For claim the owner gets the fee of a claim, which
// liquidation_module then sends. `accounts` are the four above.
Plan plan(const QVariantMap& request, const QVariantMap& accounts, const Chain& chain);

// Decimal strings up to u128. An amount that isn't one counts as zero.
QString sum(const QString& a, const QString& b);
QString difference(const QString& a, const QString& b);
QString times(const QString& a, int factor);
bool isZero(const QString& amount);

} // namespace PrivatePath

#endif // STABLECOIN_PRIVATE_PATH_H
