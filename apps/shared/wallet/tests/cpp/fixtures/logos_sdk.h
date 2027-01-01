#pragma once

#include <QFile>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariant>
#include <QVariantList>

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace logos {
struct CallError {
    std::string code;
    bool ok() const { return code.empty(); }
};
}

struct Timeout {
    explicit Timeout(int = 20000) { }
};

class LogosAPI;

class FakeLezCore {
public:
    // Match the generated lez_core caller contract; delay selected replies to
    // exercise module teardown while IPC is in flight.
    QString deferredMethod;
    int deferredOccurrence = 1;
    std::vector<std::function<void()>> pendingReplies;

    void completePendingReplies()
    {
        auto replies = std::move(pendingReplies);
        pendingReplies.clear();
        for (auto& reply : replies)
            reply();
    }

    QString versionValue = QStringLiteral("1.0");
    int versionFailuresRemaining = 0;
    int openResult = 0;
    int saveResult = 0;
    int syncResult = 0;
    bool deferSync = false;
    std::function<void(int)> pendingSync;
    int lastSyncedBlock = 0;
    int currentBlockHeight = 0;
    QString sequencerAddress;
    QString mnemonic = QStringLiteral("one two three");
    QString publicAccountId;
    QString privateAccountId;
    QVariantList accounts;
    QHash<QString, QString> publicAccounts;
    QHash<QString, QString> balances;

    int openCalls = 0;
    int versionCalls = 0;
    int saveCalls = 0;
    int createAsyncCalls = 0;
    int syncCalls = 0;
    int listCalls = 0;
    int publicReadCalls = 0;
    int balanceCalls = 0;
    QString openedConfig;
    QString openedStorage;
    QString openedPassword;
    bool openedForceRpc = false;
    QString createdConfig;
    // What was in it then.
    QByteArray createdSettings;
    QString createdStorage;
    QString createdPassword;
    bool createdForceRpc = false;

    QString version()
    {
        ++versionCalls;
        if (versionFailuresRemaining != 0) {
            if (versionFailuresRemaining > 0)
                --versionFailuresRemaining;
            return {};
        }
        return versionValue;
    }

    void versionAsync(std::function<void(QString)> callback)
    {
        deliver(QStringLiteral("version"), std::move(callback), version());
    }

    int open(const QString& config, const QString& storage, const QString& password, bool forceRpc)
    {
        ++openCalls;
        openedConfig = config;
        openedStorage = storage;
        openedPassword = password;
        openedForceRpc = forceRpc;
        return openResult;
    }

    void openAsync(const QString& config, const QString& storage, const QString& password,
                   bool forceRpc, std::function<void(int)> callback)
    {
        deliver(QStringLiteral("open"), std::move(callback), open(config, storage, password, forceRpc));
    }

    QString create_new(const QString& config, const QString& storage, const QString& password,
                       bool forceRpc)
    {
        createdConfig = config;
        if (QFile file(config); file.open(QIODevice::ReadOnly))
            createdSettings = file.readAll();
        createdStorage = storage;
        createdPassword = password;
        createdForceRpc = forceRpc;
        return mnemonic;
    }

    void create_newAsync(const QString& config, const QString& storage, const QString& password,
                         bool forceRpc, std::function<void(QString)> callback, Timeout = Timeout())
    {
        ++createAsyncCalls;
        QTimer::singleShot(0, [this, config, storage, password, forceRpc,
                               callback = std::move(callback)]() mutable {
            deliver(QStringLiteral("create_new"), std::move(callback),
                    create_new(config, storage, password, forceRpc));
        });
    }

    // What restores answer, one after another, and the accounts each leaves.
    std::vector<std::pair<int, int>> restores;
    std::vector<unsigned> restoredDepths;
    QString restoredPhrase;
    // Shares its storage with what was sent, so it shows whether that was wiped.
    QString sentPhrase;
    void restore_storageAsync(const QString& phrase, unsigned depth, std::function<void(int)> callback,
                              Timeout = Timeout())
    {
        restoredPhrase = QString(phrase.constData(), phrase.size());
        sentPhrase = phrase;
        const auto [result, found] = restores.at(restoredDepths.size());
        restoredDepths.push_back(depth);
        accounts.clear();
        for (int index = 0; index < found; ++index)
            accounts << QVariantMap { { QStringLiteral("account_id"), QString::number(index) },
                                      { QStringLiteral("is_public"), false } };
        deliver(QStringLiteral("restore_storage"), std::move(callback), int(result));
    }

    int save()
    {
        ++saveCalls;
        return saveResult;
    }

    void saveAsync(std::function<void(int)> callback)
    {
        deliver(QStringLiteral("save"), std::move(callback), save());
    }

    QString create_account_public() { return publicAccountId; }
    QString create_account_private() { return privateAccountId; }

    int get_last_synced_block() const { return lastSyncedBlock; }
    int get_current_block_height() const { return currentBlockHeight; }

    void get_last_synced_blockAsync(std::function<void(int)> callback)
    {
        deliver(QStringLiteral("get_last_synced_block"), std::move(callback), get_last_synced_block());
    }

    // The wallet is busy for longer than a call waits.
    bool heightUnanswered = false;
    void get_current_block_heightAsync(std::function<void(int)> callback)
    {
        deliver(QStringLiteral("get_current_block_height"), std::move(callback),
                heightUnanswered ? 0 : get_current_block_height());
    }

    // The node refuses an answer with more blocks than this. 0: it never does.
    int mostBlocks = 0;
    int sync_to_block(int block)
    {
        ++syncCalls;
        if (mostBlocks > 0) {
            if (block - lastSyncedBlock > mostBlocks)
                return 16;
            lastSyncedBlock = qMax(lastSyncedBlock, block);
        }
        return syncResult;
    }

    void sync_to_blockAsync(int blockId, std::function<void(int)> callback)
    {
        const int result = sync_to_block(blockId);
        if (deferSync)
            pendingSync = std::move(callback);
        else
            deliver(QStringLiteral("sync_to_block"), std::move(callback), result);
    }

    void finishSync()
    {
        auto callback = std::move(pendingSync);
        if (callback)
            callback(syncResult);
    }

    // Busy with something long: the call ends without an answer.
    bool silent = false;
    QString get_sequencer_addr(logos::CallError* error = nullptr) const
    {
        if (silent && error)
            error->code = "timeout";
        return silent ? QString() : sequencerAddress;
    }

    void get_sequencer_addrAsync(std::function<void(QString)> callback)
    {
        deliver(QStringLiteral("get_sequencer_addr"), std::move(callback), get_sequencer_addr());
    }

    bool listUnanswered = false;
    QVariantList list_accounts(logos::CallError* error = nullptr)
    {
        ++listCalls;
        if (listUnanswered && error) {
            error->code = "timeout";
            return {};
        }
        return accounts;
    }

    void list_accountsAsync(std::function<void(QVariantList)> callback)
    {
        deliver(QStringLiteral("list_accounts"), std::move(callback), list_accounts());
    }

    QString get_account_public(const QString& accountId)
    {
        ++publicReadCalls;
        return publicAccounts.value(accountId);
    }

    void get_account_publicAsync(const QString& accountId,
                                 std::function<void(QString)> callback)
    {
        deliver(QStringLiteral("get_account_public"), std::move(callback), get_account_public(accountId));
    }

    QString get_balance(const QString& accountId, bool)
    {
        ++balanceCalls;
        return balances.value(accountId);
    }

    void get_balanceAsync(const QString& accountId,
                          bool isPublic,
                          std::function<void(QString)> callback)
    {
        deliver(QStringLiteral("get_balance"), std::move(callback), get_balance(accountId, isPublic));
    }

private:
    template<typename Result>
    void deliver(const QString& method, std::function<void(Result)> callback, Result result)
    {
        if (method == deferredMethod && --deferredOccurrence == 0) {
            pendingReplies.push_back([callback = std::move(callback),
                                      result = std::move(result)]() mutable {
                callback(std::move(result));
            });
            return;
        }
        callback(std::move(result));
    }
};

struct LogosModules {
    LogosModules() = default;
    explicit LogosModules(LogosAPI*) { }

    FakeLezCore lez_core;
};
