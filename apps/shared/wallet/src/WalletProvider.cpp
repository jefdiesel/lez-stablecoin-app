#include "WalletProvider.h"

#include <algorithm>

#include <QCryptographicHash>
#include <QFile>
#include <QLockFile>
#include <QScopeGuard>
#include <QStringList>
#include <QStringView>

#include "RecoveryWords.h"

QString walletFailureCode(WalletFailure failure)
{
    switch (failure) {
    case WalletFailure::None:
        return {};
    case WalletFailure::WalletMissing:
        return QStringLiteral("wallet_missing");
    case WalletFailure::WalletUnavailable:
        return QStringLiteral("wallet_unavailable");
    case WalletFailure::OpenFailed:
        return QStringLiteral("open_failed");
    case WalletFailure::WrongPassword:
        return QStringLiteral("wrong_password");
    case WalletFailure::CreateFailed:
        return QStringLiteral("create_failed");
    case WalletFailure::SaveFailed:
        return QStringLiteral("save_failed");
    case WalletFailure::ReadFailed:
        return QStringLiteral("read_failed");
    case WalletFailure::CapabilityUnavailable:
        return QStringLiteral("capability_unavailable");
    case WalletFailure::WalletExists:
        return QStringLiteral("wallet_exists");
    case WalletFailure::InvalidPhrase:
        return QStringLiteral("invalid_phrase");
    case WalletFailure::RestoreFailed:
        return QStringLiteral("restore_failed");
    case WalletFailure::RestartNeeded:
        return QStringLiteral("restart_needed");
    case WalletFailure::RestoreRunning:
        return QStringLiteral("restore_running");
    case WalletFailure::ReopenNeeded:
        return QStringLiteral("reopen_needed");
    case WalletFailure::OtherPhrase:
        return QStringLiteral("other_phrase");
    case WalletFailure::Unfinished:
        return QStringLiteral("restore_unfinished");
    case WalletFailure::PhraseUnconfirmed:
        return QStringLiteral("phrase_unconfirmed");
    case WalletFailure::FolderUnwritable:
        return QStringLiteral("folder_unwritable");
    }
    return QStringLiteral("wallet_unavailable");
}

QString unfinishedRestorePath(const QString& storage)
{
    return storage + QStringLiteral(".unfinished-restore");
}

QString restoreLockPath(const QString& storage)
{
    return storage + QStringLiteral(".restore-lock");
}

QString unconfirmedPhrasePath(const QString& storage)
{
    return storage + QStringLiteral(".phrase-unconfirmed");
}

bool phraseIsUnconfirmed(const QString& storage)
{
    return QFile::exists(unconfirmedPhrasePath(storage)) && QFile::exists(storage);
}

QString restoreSettingsPath(const QString& storage)
{
    return storage + QStringLiteral(".restore-settings");
}

void removeRestoreSettings(const QString& storage)
{
    const QString settings = restoreSettingsPath(storage);
    if (!QFile::exists(settings))
        return;
    QLockFile lock(restoreLockPath(storage));
    lock.setStaleLockTime(0);
    if (lock.tryLock(0))
        QFile::remove(settings);
}

void wipe(QString& secret)
{
    // A text that is part of the program can't be written to, and is no secret.
    if (secret.data_ptr().isMutable()) {
        volatile char16_t* text = reinterpret_cast<char16_t*>(const_cast<QChar*>(secret.constData()));
        for (qsizetype index = 0; index < secret.size(); ++index)
            text[index] = 0;
    }
    secret = QString();
}

QString tidyPhrase(const QString& phrase)
{
    // One piece of memory and no copies on the way, so that wiping the answer leaves nothing.
    QString tidy;
    tidy.reserve(phrase.size() + 1);
    for (const QChar letter : phrase) {
        if (!letter.isSpace())
            tidy.append(letter.toLower());
        else if (!tidy.isEmpty() && tidy.back() != QLatin1Char(' '))
            tidy.append(QLatin1Char(' '));
    }
    if (tidy.endsWith(QLatin1Char(' ')))
        tidy.chop(1);
    return tidy;
}

QString recoveryPhraseProblem(const QString& phrase)
{
    static const QStringList list = QString::fromLatin1(RECOVERY_WORDS).split(QLatin1Char(' '));
    QString tidy = tidyPhrase(phrase);
    const auto clean = qScopeGuard([&tidy] { wipe(tidy); });
    const QList<QStringView> words = QStringView(tidy).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (words.size() < 12 || words.size() > 24 || words.size() % 3 != 0)
        return QStringLiteral("phrase_length");
    // Eleven bits a word: the entropy, then one bit of its hash for every 32 of it.
    QByteArray bits;
    for (qsizetype index = 0; index < words.size(); ++index) {
        const auto found = std::lower_bound(list.cbegin(), list.cend(), words.at(index));
        if (found == list.cend() || *found != words.at(index))
            return QStringLiteral("phrase_word:%1").arg(index + 1);
        const auto number = found - list.cbegin();
        for (int bit = 10; bit >= 0; --bit)
            bits.append((number >> bit) & 1 ? 1 : 0);
    }
    const qsizetype entropyBits = bits.size() / 33 * 32;
    QByteArray entropy(entropyBits / 8, 0);
    for (qsizetype bit = 0; bit < entropyBits; ++bit)
        entropy[bit / 8] = char(entropy.at(bit / 8) | (bits.at(bit) << (7 - bit % 8)));
    const QByteArray hash = QCryptographicHash::hash(entropy, QCryptographicHash::Sha256);
    bool good = true;
    for (qsizetype bit = entropyBits; bit < bits.size(); ++bit)
        good = good && ((uchar(hash.at(0)) >> (7 - (bit - entropyBits))) & 1) == bits.at(bit);
    entropy.fill(0);
    bits.fill(0);
    return good ? QString() : QStringLiteral("phrase_checksum");
}

bool balanceLess(QString left, QString right)
{
    while (left.size() > 1 && left.startsWith(QLatin1Char('0')))
        left.remove(0, 1);
    while (right.size() > 1 && right.startsWith(QLatin1Char('0')))
        right.remove(0, 1);
    return left.size() != right.size() ? left.size() < right.size() : left < right;
}

bool canPayFees(const WalletAccount& account, const QString& minimumBalance)
{
    if (!account.isPublic || account.balance.isEmpty())
        return false;
    for (const QChar c : account.balance) {
        if (!c.isDigit())
            return false;
    }
    return !balanceLess(account.balance, minimumBalance);
}
