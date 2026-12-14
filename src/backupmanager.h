#pragma once

// BackupManager: snapshots target user files/directories before any destructive
// revert or removal into ~/.local/state/omakit/backups/<timestamp>-<slug>/
// with metadata.json, and supports atomic restore back to original paths.

#include "types.h"

#include <QList>
#include <QString>
#include <QStringList>

namespace omakit {

class BackupManager {
public:
    struct BackupResult {
        bool ok = false;
        BackupRecord record;
        QString error;
    };

    struct RestoreResult {
        bool ok = false;
        QStringList restoredPaths;
        QString error;
    };

    struct PruneResult {
        int removedCount = 0;
        qint64 freedBytes = 0;
        QStringList removedIds;
    };

    explicit BackupManager(const SystemPaths &paths = SystemPaths::systemDefaults());

    QString backupRootDir() const { return m_paths.backupDir; }

    // Create a timestamped backup of all existing paths in `pathsToBackup`.
    // Succeeds with empty storedRelativePaths if none of the paths exist yet.
    BackupResult createBackup(const QString &itemId, const QString &itemName, const QStringList &pathsToBackup) const;

    // List recorded backups newest-first (maxCount <= 0 returns all).
    QList<BackupRecord> listBackups(int maxCount = 50) const;

    // Total bytes consumed by recorded backups under backupRootDir().
    qint64 totalBackupBytes() const;

    // Compute per-file unified diffs comparing current files on disk against
    // the snapshot stored in `backupId` without mutating anything.
    BackupDiffPreview previewRestoreDiff(const QString &backupId) const;

    // Restore files/symlinks/directories from a recorded backup ID.
    RestoreResult restoreBackup(const QString &backupId) const;

    // Delete a single backup directory safely (must reside strictly inside backupRootDir()).
    bool deleteBackup(const QString &backupId, QString *errorOut = nullptr) const;

    // Prune older backups, keeping up to `keepCount` newest backups and/or
    // backups newer than `keepDays` days.
    PruneResult pruneBackups(int keepCount, int keepDays = 0) const;

private:
    SystemPaths m_paths;
};

} // namespace omakit
