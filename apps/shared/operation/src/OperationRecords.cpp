#include "OperationRecords.h"

#include <QDateTime>

#include <algorithm>

#include "OperationFlow.h"

namespace {

QString actionId(const QVariantMap& context)
{
    return context.value(QStringLiteral("actionId")).toString();
}

} // namespace

QString OperationRecords::id(const QVariantMap& record)
{
    return record.value(QStringLiteral("context")).toMap().value(QStringLiteral("recordId")).toString();
}

bool OperationRecords::keepValid(QVariantMap& records)
{
    bool complete = true;
    if (records.contains(OPEN) && !OperationFlow::isRecord(records.value(OPEN).toMap())) {
        records.remove(OPEN);
        complete = false;
    }
    if (records.contains(GIVEN_UP)) {
        const QVariant listed = records.value(GIVEN_UP);
        QVariantList kept;
        for (const QVariant& entry : listed.toList())
            if (OperationFlow::isRecord(entry.toMap()))
                kept << entry;
        complete = complete && listed.typeId() == QMetaType::QVariantList && kept.size() == listed.toList().size();
        if (kept.isEmpty())
            records.remove(GIVEN_UP);
        else
            records[GIVEN_UP] = kept;
    }
    if (records.contains(STOPPED) && records.value(STOPPED).typeId() != QMetaType::QVariantMap) {
        records.remove(STOPPED);
        complete = false;
    }
    return complete;
}

QString OperationRecords::save(QVariantMap& records, const QVariantMap& context, const QVariantMap& record)
{
    const QString own = context.value(QStringLiteral("recordId")).toString();
    const bool isOpen = records.contains(OPEN);
    const bool isOwn = isOpen && id(records.value(OPEN).toMap()) == own;
    const QString stopped = QStringLiteral("stopped_elsewhere");
    // Given up while this copy still follows it: what it learns belongs in that note.
    QVariantList givenUp = records.value(GIVEN_UP).toList();
    const auto given = std::find_if(givenUp.begin(), givenUp.end(),
                                    [&](const QVariant& entry) { return id(entry.toMap()) == own; });
    if (record.isEmpty()) {
        if (isOwn)
            records.remove(OPEN);
        if (given != givenUp.end()) {
            givenUp.erase(given);
            records[GIVEN_UP] = givenUp;
        }
        if (givenUp.isEmpty())
            records.remove(GIVEN_UP);
        return {};
    }
    if (given != givenUp.end()) {
        *given = record;
        records[GIVEN_UP] = givenUp;
        return stopped;
    }
    if (isOwn) {
        records[OPEN] = record;
        return {};
    }
    // A new one from here on. Only its action can say that it was stopped: the note of the
    // step before may be gone by now, settled by either copy.
    if (records.value(STOPPED).toMap().contains(actionId(context)))
        return stopped;
    if (isOpen)
        return QStringLiteral("records_taken");
    records[OPEN] = record;
    return {};
}

void OperationRecords::giveUp(QVariantMap& records, const QVariantMap& record)
{
    if (id(records.value(OPEN).toMap()) == id(record))
        records.remove(OPEN);
    records[GIVEN_UP] = records.value(GIVEN_UP).toList() << QVariant(record);
    const QString action = actionId(record.value(QStringLiteral("context")).toMap());
    const int left = int(record.value(QStringLiteral("steps")).toList().size())
        - record.value(QStringLiteral("current")).toInt() - 1;
    if (action.isEmpty() || left <= 0)
        return;
    QVariantMap stopped = records.value(STOPPED).toMap();
    stopped[action] = QString::number(QDateTime::currentMSecsSinceEpoch());
    records[STOPPED] = stopped;
}

void OperationRecords::forgetStopped(QVariantMap& records)
{
    if (!records.contains(STOPPED))
        return;
    // The other copy counts from when the wallet answered it, which can be later than what
    // the note said when this one read it. So twice the time an action goes on for.
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QVariantMap kept;
    const QVariantMap stopped = records.value(STOPPED).toMap();
    for (auto entry = stopped.cbegin(); entry != stopped.cend(); ++entry)
        if (qAbs(now - entry.value().toString().toLongLong()) < 2 * OperationFlow::LIMIT_MILLISECONDS)
            kept[entry.key()] = entry.value();
    if (kept.isEmpty())
        records.remove(STOPPED);
    else
        records[STOPPED] = kept;
}
