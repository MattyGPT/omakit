#pragma once

// StateStore: manages durable local machine state under <stateDir>/ and
// user curation overrides under <configDir>/:
// - history.jsonl: append-only action ledger of omakit executions & restores
// - scan-index.json: native scan-to-scan item fingerprint & first/last-changed index
// - overrides.json: user-authored notes, portability overrides, and ignore flags

#include "types.h"

#include <QHash>
#include <QList>
#include <QString>

namespace omakit {

class StateStore {
public:
    explicit StateStore(const SystemPaths &paths = SystemPaths::systemDefaults());

    // --- Action Ledger (<stateDir>/history.jsonl) ---
    bool appendHistory(const ActionHistoryEntry &entry, QString *errorOut = nullptr) const;
    QList<ActionHistoryEntry> loadHistory(int maxCount = 200) const;
    bool clearHistory(QString *errorOut = nullptr) const;
    QHash<QString, ActionHistoryEntry> latestHistoryByItemId() const;

    // --- Scan Index (<stateDir>/scan-index.json) ---
    // Persists per-item semantic fingerprints across scans and backfills
    // firstSeenAt / lastChangedAt onto items that lack OS timestamps.
    bool updateScanIndex(ManifestDocument &doc, QString *errorOut = nullptr) const;

    // --- User Curation Overrides (<configDir>/overrides.json) ---
    QHash<QString, ItemOverride> loadOverrides() const;
    bool saveOverrides(const QHash<QString, ItemOverride> &overrides, QString *errorOut = nullptr) const;
    static void applyOverrides(ManifestDocument &doc, const QHash<QString, ItemOverride> &overrides);
    static void enrichWithHistory(ManifestDocument &doc, const QHash<QString, ActionHistoryEntry> &latestByItem);

private:
    SystemPaths m_paths;
};

} // namespace omakit
