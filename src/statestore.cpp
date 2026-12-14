#include "statestore.h"

#include "manifeststore.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <algorithm>

namespace omakit {
namespace {

bool writeJsonAtomically(const QJsonObject &obj, const QString &path, QString *errorOut) {
    const QFileInfo fi(path);
    if (!fi.absolutePath().isEmpty() && !QDir().mkpath(fi.absolutePath())) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to create parent directory: %1").arg(fi.absolutePath());
        return false;
    }
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to open %1: %2").arg(path, file.errorString());
        return false;
    }
    const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Indented);
    if (file.write(bytes) != bytes.size()) {
        file.cancelWriting();
        if (errorOut)
            *errorOut = QStringLiteral("Failed to write %1: %2").arg(path, file.errorString());
        return false;
    }
    if (!file.commit()) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to commit %1: %2").arg(path, file.errorString());
        return false;
    }
    return true;
}

} // namespace

StateStore::StateStore(const SystemPaths &paths) : m_paths(paths) {}

bool StateStore::appendHistory(const ActionHistoryEntry &entry, QString *errorOut) const {
    const QString path = m_paths.historyPath();
    const QFileInfo fi(path);
    if (!fi.absolutePath().isEmpty() && !QDir().mkpath(fi.absolutePath())) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to create state directory: %1").arg(fi.absolutePath());
        return false;
    }

    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append)) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to open %1: %2").arg(path, f.errorString());
        return false;
    }

    QJsonObject obj{
        {QStringLiteral("timestamp"),
         entry.timestamp.isEmpty() ? QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs) : entry.timestamp},
        {QStringLiteral("item_id"), entry.itemId},
        {QStringLiteral("item_name"), entry.itemName},
        {QStringLiteral("action"), entry.action},
        {QStringLiteral("success"), entry.success},
        {QStringLiteral("exit_code"), entry.exitCode},
        {QStringLiteral("backup_id"), entry.backupId},
        {QStringLiteral("before_status"), entry.beforeStatus},
        {QStringLiteral("after_status"), entry.afterStatus},
        {QStringLiteral("duration_ms"), static_cast<qint64>(entry.durationMs)},
        {QStringLiteral("error_text"), entry.errorText},
    };
    const QByteArray line = QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n';
    if (f.write(line) != line.size()) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed writing history entry: %1").arg(f.errorString());
        return false;
    }
    return true;
}

QList<ActionHistoryEntry> StateStore::loadHistory(int maxCount) const {
    QList<ActionHistoryEntry> entries;
    QFile f(m_paths.historyPath());
    if (!f.open(QIODevice::ReadOnly))
        return entries;

    while (!f.atEnd()) {
        const QByteArray raw = f.readLine().trimmed();
        if (raw.isEmpty())
            continue;
        const QJsonDocument doc = QJsonDocument::fromJson(raw);
        if (!doc.isObject())
            continue;
        const QJsonObject obj = doc.object();
        ActionHistoryEntry e;
        e.timestamp = obj.value(QStringLiteral("timestamp")).toString();
        e.itemId = obj.value(QStringLiteral("item_id")).toString();
        e.itemName = obj.value(QStringLiteral("item_name")).toString();
        e.action = obj.value(QStringLiteral("action")).toString();
        e.success = obj.value(QStringLiteral("success")).toBool(false);
        e.exitCode = obj.value(QStringLiteral("exit_code")).toInt(0);
        e.backupId = obj.value(QStringLiteral("backup_id")).toString();
        e.beforeStatus = obj.value(QStringLiteral("before_status")).toString();
        e.afterStatus = obj.value(QStringLiteral("after_status")).toString();
        e.durationMs = static_cast<qint64>(obj.value(QStringLiteral("duration_ms")).toDouble(0));
        e.errorText = obj.value(QStringLiteral("error_text")).toString();
        if (!e.itemId.isEmpty() || !e.action.isEmpty())
            entries.append(e);
    }

    std::reverse(entries.begin(), entries.end());
    if (maxCount > 0 && entries.size() > maxCount)
        entries.resize(maxCount);
    return entries;
}

bool StateStore::clearHistory(QString *errorOut) const {
    const QString path = m_paths.historyPath();
    if (!QFileInfo::exists(path))
        return true;
    if (!QFile::remove(path)) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to remove %1").arg(path);
        return false;
    }
    return true;
}

QHash<QString, ActionHistoryEntry> StateStore::latestHistoryByItemId() const {
    QHash<QString, ActionHistoryEntry> latest;
    const QList<ActionHistoryEntry> all = loadHistory(0); // newest-first
    for (const ActionHistoryEntry &e : all) {
        if (e.itemId.isEmpty())
            continue;
        if (!latest.contains(e.itemId))
            latest.insert(e.itemId, e);
    }
    return latest;
}

bool StateStore::updateScanIndex(ManifestDocument &doc, QString *errorOut) const {
    const QString path = m_paths.scanIndexPath();
    QJsonObject prevItems;
    {
        QFile f(path);
        if (f.open(QIODevice::ReadOnly)) {
            const QJsonDocument prevDoc = QJsonDocument::fromJson(f.readAll());
            if (prevDoc.isObject())
                prevItems = prevDoc.object().value(QStringLiteral("items")).toObject();
        }
    }

    const QDateTime nowUtc = parseIsoTimestamp(doc.generatedAt).isValid()
                                 ? parseIsoTimestamp(doc.generatedAt)
                                 : QDateTime::currentDateTimeUtc();
    const QString nowIso = formatIsoTimestamp(nowUtc);

    QJsonObject nextItems;
    for (CustomizationItem &it : doc.items) {
        const QString fp = ManifestStore::computeItemFingerprint(it);
        const QJsonObject prev = prevItems.value(it.id).toObject();

        QString firstSeen = prev.value(QStringLiteral("first_seen_at")).toString();
        if (firstSeen.isEmpty()) {
            firstSeen = it.machineCreatedAt.isValid() ? formatIsoTimestamp(it.machineCreatedAt) : nowIso;
        }

        QString lastChanged = prev.value(QStringLiteral("last_changed_at")).toString();
        const QString prevFp = prev.value(QStringLiteral("fingerprint")).toString();
        if (prev.isEmpty() || prevFp != fp || lastChanged.isEmpty()) {
            lastChanged = it.machineModifiedAt.isValid() ? formatIsoTimestamp(it.machineModifiedAt) : nowIso;
        }

        // Backfill missing OS timestamps from scan-index history so even items
        // without backing files retain scan-to-scan change tracking.
        if (!it.machineCreatedAt.isValid()) {
            const QDateTime fs = parseIsoTimestamp(firstSeen);
            if (fs.isValid())
                it.machineCreatedAt = fs;
        }
        if (!it.machineModifiedAt.isValid()) {
            const QDateTime lc = parseIsoTimestamp(lastChanged);
            if (lc.isValid()) {
                it.machineModifiedAt = lc;
                if (it.machineTimestampSource.isEmpty())
                    it.machineTimestampSource = QStringLiteral("omakit_scan_index");
            }
        }

        nextItems.insert(it.id, QJsonObject{
                                    {QStringLiteral("fingerprint"), fp},
                                    {QStringLiteral("first_seen_at"), firstSeen},
                                    {QStringLiteral("last_changed_at"), lastChanged},
                                });
    }

    const QJsonObject root{
        {QStringLiteral("version"), 1},
        {QStringLiteral("last_scan_at"), nowIso},
        {QStringLiteral("items"), nextItems},
    };
    return writeJsonAtomically(root, path, errorOut);
}

QHash<QString, ItemOverride> StateStore::loadOverrides() const {
    QHash<QString, ItemOverride> out;
    QFile f(m_paths.overridesPath());
    if (!f.open(QIODevice::ReadOnly))
        return out;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject())
        return out;
    const QJsonObject items = doc.object().value(QStringLiteral("items")).toObject();
    for (auto it = items.constBegin(); it != items.constEnd(); ++it) {
        if (!it.value().isObject())
            continue;
        const QJsonObject o = it.value().toObject();
        ItemOverride ov;
        ov.note = o.value(QStringLiteral("note")).toString();
        ov.portability = o.value(QStringLiteral("portability")).toString();
        ov.ignored = o.value(QStringLiteral("ignored")).toBool(false);
        if (!ov.isEmpty())
            out.insert(it.key(), ov);
    }
    return out;
}

bool StateStore::saveOverrides(const QHash<QString, ItemOverride> &overrides, QString *errorOut) const {
    QJsonObject itemsObj;
    for (auto it = overrides.constBegin(); it != overrides.constEnd(); ++it) {
        if (it.value().isEmpty())
            continue;
        QJsonObject entry;
        if (!it.value().note.trimmed().isEmpty())
            entry.insert(QStringLiteral("note"), it.value().note);
        if (!it.value().portability.trimmed().isEmpty())
            entry.insert(QStringLiteral("portability"), it.value().portability);
        if (it.value().ignored)
            entry.insert(QStringLiteral("ignored"), true);
        itemsObj.insert(it.key(), entry);
    }
    const QJsonObject root{
        {QStringLiteral("version"), 1},
        {QStringLiteral("updated_at"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
        {QStringLiteral("items"), itemsObj},
    };
    return writeJsonAtomically(root, m_paths.overridesPath(), errorOut);
}

void StateStore::applyOverrides(ManifestDocument &doc, const QHash<QString, ItemOverride> &overrides) {
    for (CustomizationItem &it : doc.items) {
        it.originalPortability = it.portability;
        it.ignored = false;
        it.portabilityOverride.clear();

        const auto found = overrides.constFind(it.id);
        if (found == overrides.constEnd())
            continue;
        const ItemOverride &ov = found.value();
        if (!ov.note.trimmed().isEmpty())
            it.userNote = ov.note;
        if (ov.portability == QLatin1String("portable") || ov.portability == QLatin1String("personal")
            || ov.portability == QLatin1String("machine-specific")) {
            it.portabilityOverride = ov.portability;
            it.portability = portabilityFromString(ov.portability);
        }
        it.ignored = ov.ignored;
    }
}

void StateStore::enrichWithHistory(ManifestDocument &doc, const QHash<QString, ActionHistoryEntry> &latestByItem) {
    if (latestByItem.isEmpty())
        return;
    for (CustomizationItem &it : doc.items) {
        const auto found = latestByItem.constFind(it.id);
        if (found == latestByItem.constEnd())
            continue;
        const ActionHistoryEntry &e = found.value();
        it.lastAppliedAt = parseIsoTimestamp(e.timestamp);
        it.lastAppliedAction = e.action;
        if (!e.backupId.isEmpty())
            it.lastBackupId = e.backupId;
    }
}

} // namespace omakit
