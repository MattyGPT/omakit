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

    explicit BackupManager(const SystemPaths &paths = SystemPaths::systemDefaults());

    QString backupRootDir() const { return m_paths.backupDir; }

    // Create a timestamped backup of all existing paths in `pathsToBackup`.
    // Succeeds with empty storedRelativePaths if none of the paths exist yet.
    BackupResult createBackup(const QString &itemId, const QString &itemName, const QStringList &pathsToBackup) const;

    // List recorded backups newest-first.
    QList<BackupRecord> listBackups(int maxCount = 50) const;

    // Restore files/symlinks/directories from a recorded backup ID.
    RestoreResult restoreBackup(const QString &backupId) const;

private:
    SystemPaths m_paths;
};

} // namespace omakit
