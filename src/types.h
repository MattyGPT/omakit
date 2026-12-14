#pragma once

// Shared frozen data types and system path configuration for Omakit.
// Every module builds against this header so parallel workers stay decoupled.

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QLocale>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimeZone>
#include <QVariantMap>

#ifndef OMAKIT_VERSION
#define OMAKIT_VERSION "0.2.0"
#endif

namespace omakit {

enum class Portability {
    Portable,
    MachineSpecific,
    Personal,
};

enum class LiveStatus {
    Unknown,
    Installed,
    NotInstalled,
    Differs,
    RemovedFromStock,
    ManualOnly,
};

enum class ActionKind {
    Install,
    Uninstall,
    Disable,
    RestoreStock,
    Manual,
};

enum class JobStatus {
    Queued,
    Running,
    Succeeded,
    Failed,
    Cancelled,
    Skipped,
};

enum class SortMode {
    MachineModified,
    MachineAdded,
    ManifestUpdated,
    ManifestOrder,
    Status,
    Category,
    Name,
    Risk,
    Source,
};

inline QString portabilityToString(Portability p) {
    switch (p) {
    case Portability::Portable: return QStringLiteral("portable");
    case Portability::MachineSpecific: return QStringLiteral("machine-specific");
    case Portability::Personal: return QStringLiteral("personal");
    }
    return QStringLiteral("portable");
}

inline Portability portabilityFromString(const QString &s) {
    if (s == QLatin1String("machine-specific"))
        return Portability::MachineSpecific;
    if (s == QLatin1String("personal"))
        return Portability::Personal;
    return Portability::Portable;
}

inline QString liveStatusToString(LiveStatus s) {
    switch (s) {
    case LiveStatus::Unknown: return QStringLiteral("unknown");
    case LiveStatus::Installed: return QStringLiteral("installed");
    case LiveStatus::NotInstalled: return QStringLiteral("not_installed");
    case LiveStatus::Differs: return QStringLiteral("differs");
    case LiveStatus::RemovedFromStock: return QStringLiteral("removed_from_stock");
    case LiveStatus::ManualOnly: return QStringLiteral("manual_only");
    }
    return QStringLiteral("unknown");
}

inline LiveStatus liveStatusFromString(const QString &s) {
    if (s == QLatin1String("installed")) return LiveStatus::Installed;
    if (s == QLatin1String("not_installed")) return LiveStatus::NotInstalled;
    if (s == QLatin1String("differs")) return LiveStatus::Differs;
    if (s == QLatin1String("removed_from_stock")) return LiveStatus::RemovedFromStock;
    if (s == QLatin1String("manual_only")) return LiveStatus::ManualOnly;
    return LiveStatus::Unknown;
}

inline QString actionKindToString(ActionKind a) {
    switch (a) {
    case ActionKind::Install: return QStringLiteral("install");
    case ActionKind::Uninstall: return QStringLiteral("uninstall");
    case ActionKind::Disable: return QStringLiteral("disable");
    case ActionKind::RestoreStock: return QStringLiteral("restore_stock");
    case ActionKind::Manual: return QStringLiteral("manual");
    }
    return QStringLiteral("manual");
}

inline ActionKind actionKindFromString(const QString &s) {
    if (s == QLatin1String("install")) return ActionKind::Install;
    if (s == QLatin1String("uninstall") || s == QLatin1String("revert")) return ActionKind::Uninstall;
    if (s == QLatin1String("disable")) return ActionKind::Disable;
    if (s == QLatin1String("restore_stock")) return ActionKind::RestoreStock;
    return ActionKind::Manual;
}

inline QString jobStatusToString(JobStatus s) {
    switch (s) {
    case JobStatus::Queued: return QStringLiteral("queued");
    case JobStatus::Running: return QStringLiteral("running");
    case JobStatus::Succeeded: return QStringLiteral("succeeded");
    case JobStatus::Failed: return QStringLiteral("failed");
    case JobStatus::Cancelled: return QStringLiteral("cancelled");
    case JobStatus::Skipped: return QStringLiteral("skipped");
    }
    return QStringLiteral("queued");
}

inline QString sortModeToString(SortMode m) {
    switch (m) {
    case SortMode::MachineModified: return QStringLiteral("machine_modified");
    case SortMode::MachineAdded: return QStringLiteral("machine_added");
    case SortMode::ManifestUpdated: return QStringLiteral("manifest_updated");
    case SortMode::ManifestOrder: return QStringLiteral("manifest_order");
    case SortMode::Status: return QStringLiteral("status");
    case SortMode::Category: return QStringLiteral("category");
    case SortMode::Name: return QStringLiteral("name");
    case SortMode::Risk: return QStringLiteral("risk");
    case SortMode::Source: return QStringLiteral("source");
    }
    return QStringLiteral("machine_modified");
}

inline SortMode sortModeFromString(const QString &s, SortMode fallback = SortMode::MachineModified) {
    const QString low = s.trimmed().toLower();
    if (low == QLatin1String("machine_modified") || low == QLatin1String("modified"))
        return SortMode::MachineModified;
    if (low == QLatin1String("machine_added") || low == QLatin1String("added") || low == QLatin1String("installed"))
        return SortMode::MachineAdded;
    if (low == QLatin1String("manifest_updated") || low == QLatin1String("manifest_modified"))
        return SortMode::ManifestUpdated;
    if (low == QLatin1String("manifest_order") || low == QLatin1String("order") || low == QLatin1String("default"))
        return SortMode::ManifestOrder;
    if (low == QLatin1String("status") || low == QLatin1String("drift"))
        return SortMode::Status;
    if (low == QLatin1String("category"))
        return SortMode::Category;
    if (low == QLatin1String("name"))
        return SortMode::Name;
    if (low == QLatin1String("risk") || low == QLatin1String("safety"))
        return SortMode::Risk;
    if (low == QLatin1String("source") || low == QLatin1String("origin"))
        return SortMode::Source;
    return fallback;
}

inline bool sortModeIsChronological(SortMode m) {
    return m == SortMode::MachineModified || m == SortMode::MachineAdded || m == SortMode::ManifestUpdated;
}

inline bool sortModeDefaultDescending(SortMode m) {
    return sortModeIsChronological(m);
}

inline bool sortModeSupportsGrouping(SortMode m) {
    return sortModeIsChronological(m) || m == SortMode::Status || m == SortMode::Category
        || m == SortMode::Risk || m == SortMode::Source;
}

inline QDateTime parseIsoTimestamp(const QString &raw) {
    const QString s = raw.trimmed();
    if (s.isEmpty() || s == QLatin1String("unknown"))
        return {};

    // Standard ISO-8601 (with or without milliseconds / timezone)
    QDateTime dt = QDateTime::fromString(s, Qt::ISODateWithMs);
    if (!dt.isValid())
        dt = QDateTime::fromString(s, Qt::ISODate);
    if (dt.isValid())
        return dt.toUTC();

    // Pacman log style without colon in offset: 2026-12-13T08:33:56-0500
    if (s.size() >= 24 && (s.at(19) == QLatin1Char('+') || s.at(19) == QLatin1Char('-')) && s.at(22) != QLatin1Char(':')) {
        QString withColon = s;
        withColon.insert(22, QLatin1Char(':'));
        dt = QDateTime::fromString(withColon, Qt::ISODate);
        if (dt.isValid())
            return dt.toUTC();
    }

    // Date-only YYYY-MM-DD (e.g. demo-manifest details.install_date)
    if (s.size() == 10 && s.at(4) == QLatin1Char('-') && s.at(7) == QLatin1Char('-')) {
        const QDate d = QDate::fromString(s, Qt::ISODate);
        if (d.isValid())
            return QDateTime(d, QTime(0, 0, 0), QTimeZone::utc());
    }

    // C-locale pacman -Qi Install Date fallback: "Fri Dec 11 08:03:10 2026"
    const QLocale cLoc(QLocale::C);
    const QString simplified = s.simplified();
    dt = cLoc.toDateTime(simplified, QStringLiteral("ddd MMM d HH:mm:ss yyyy"));
    if (!dt.isValid())
        dt = cLoc.toDateTime(simplified, QStringLiteral("ddd dd MMM yyyy hh:mm:ss AP"));
    if (dt.isValid()) {
        dt.setTimeZone(QTimeZone::systemTimeZone());
        return dt.toUTC();
    }

    // Numeric Unix epoch seconds fallback
    bool ok = false;
    const qint64 secs = s.toLongLong(&ok);
    if (ok && secs > 946684800) // after 2000-01-01
        return QDateTime::fromSecsSinceEpoch(secs, QTimeZone::utc());

    return {};
}

inline QString formatIsoTimestamp(const QDateTime &dt) {
    if (!dt.isValid())
        return {};
    return dt.toUTC().toString(Qt::ISODate);
}

// Injectable filesystem paths & tool binaries so all components can run in
// isolated QTemporaryDir test environments without touching the host system.
struct SystemPaths {
    QString homeDir;
    QString omarchyShareDir = QStringLiteral("/usr/share/omarchy");
    QString etcDir = QStringLiteral("/etc");
    QString configDir;
    QString stateDir;
    QString backupDir;
    QString defaultReportManifest;
    QString annotationsPath;
    QString reportScriptPath;

    // Explicit binary paths avoid user PATH shims shadowing stock Omarchy tools.
    QString omarchyBin = QStringLiteral("/usr/bin/omarchy");
    QString omarchyBinDir = QStringLiteral("/usr/share/omarchy/bin");
    QString omarchyShellBin = QStringLiteral("/usr/share/omarchy/bin/omarchy-shell");
    QString curatedPkgBin = QStringLiteral("/usr/bin/omarchy-pkg-add-curated");
    QString curatedPolicyPath = QStringLiteral("/usr/share/polkit-1/actions/org.omarchy.pkg-add-curated.policy");
    QString pacmanBin = QStringLiteral("/usr/bin/pacman");
    QString yayBin = QStringLiteral("/usr/bin/yay");
    QString systemctlBin = QStringLiteral("/usr/bin/systemctl");
    QString pkexecBin = QStringLiteral("/usr/bin/pkexec");
    QString gitBin = QStringLiteral("/usr/bin/git");
    QString miseBin = QStringLiteral("mise");
    QString flatpakBin = QStringLiteral("flatpak");
    QString hyprctlBin = QStringLiteral("/usr/bin/hyprctl");
    QString xdgSettingsBin = QStringLiteral("/usr/bin/xdg-settings");
    QString selfBinaryPath;

    static SystemPaths systemDefaults(const QString &selfPath = {}) {
        SystemPaths p;
        p.homeDir = QDir::homePath();
        const QString envConfig = qEnvironmentVariable("OMAKIT_CONFIG_DIR").trimmed();
        const QString envState = qEnvironmentVariable("OMAKIT_STATE_DIR").trimmed();
        p.configDir = envConfig.isEmpty() ? (p.homeDir + QStringLiteral("/.config/omakit")) : envConfig;
        p.stateDir = envState.isEmpty() ? (p.homeDir + QStringLiteral("/.local/state/omakit")) : envState;
        p.backupDir = p.stateDir + QStringLiteral("/backups");
        p.defaultReportManifest = p.homeDir + QStringLiteral("/Documents/Omarchy-System-Report/omarchy-customization-manifest.json");
        p.annotationsPath = p.homeDir + QStringLiteral("/.config/omarchy-system-report/annotations.json");
        p.reportScriptPath = p.homeDir + QStringLiteral("/.local/bin/omarchy-system-report");
        p.selfBinaryPath = selfPath;
        return p;
    }

    QString resolvedStateDir() const {
        if (!backupDir.isEmpty())
            return QFileInfo(backupDir).absolutePath();
        if (!stateDir.isEmpty())
            return stateDir;
        return homeDir + QStringLiteral("/.local/state/omakit");
    }

    QString resolvedConfigDir() const {
        if (!configDir.isEmpty() && (homeDir.isEmpty() || configDir != (QDir::homePath() + QStringLiteral("/.config/omakit"))
                                     || homeDir == QDir::homePath())) {
            return configDir;
        }
        return homeDir + QStringLiteral("/.config/omakit");
    }

    QString historyPath() const { return resolvedStateDir() + QStringLiteral("/history.jsonl"); }
    QString scanIndexPath() const { return resolvedStateDir() + QStringLiteral("/scan-index.json"); }
    QString preferencesPath() const { return resolvedStateDir() + QStringLiteral("/preferences.ini"); }
    QString overridesPath() const { return resolvedConfigDir() + QStringLiteral("/overrides.json"); }
    QString rulesPath() const { return resolvedConfigDir() + QStringLiteral("/rules.json"); }

    QString expandHome(const QString &path) const {
        if (path == QLatin1String("~"))
            return homeDir;
        if (path.startsWith(QLatin1String("~/")))
            return homeDir + path.mid(1);
        return path;
    }

    QString tildePath(const QString &path) const {
        if (path == homeDir)
            return QStringLiteral("~");
        if (!homeDir.isEmpty() && path.startsWith(homeDir + QLatin1Char('/')))
            return QStringLiteral("~/") + path.mid(homeDir.size() + 1);
        return path;
    }
};

struct MachineMeta {
    QString hostname;
    QString user;
    QString kernel;
    QString arch;
    QString omarchyVersion;
    QString omarchyPackage;
    QString omarchyChannel;
    QString omarchyRepoUrl;
    QString hardwareModel;
    QString cpu;
    double memoryGiB = 0.0;
    QStringList gpus;
    QString hyprlandPackage;
    QString installDate;
};

struct SourceInfo {
    QString type;
    QString repo;
    QString url;
    QString commit;
    QString version;
    QString stock;
    QString current;
};

struct ActionSpec {
    bool supported = false;
    QString method;
    QStringList commands;
    bool requiresElevation = false;
    QString notes;
    // Optional non-destructive Tier-1 commands (e.g. disable plugin/service before removal).
    QStringList tier1Commands;
};

// Purely declarative installed-state probe (never runs arbitrary shell commands).
struct CheckSpec {
    QString type;     // pacman_pkg | path_exists | omarchy_default | systemd_enabled | plugin_active | theme_installed | mise_tool | git_repo | manual
    QString target;
    QString expected;
};

struct PayloadFile {
    QString targetPath;    // e.g. "~/.config/hypr/bindings.lua"
    QString content;       // secret-redacted text content (embedded JSON mode)
    QString bundleRelPath; // relative path inside extracted bundle payloads/ dir
    int mode = 0644;       // POSIX permission bits (e.g. 0755 for hooks/scripts)
    bool isBinary = false;
};

struct PayloadWriteOp {
    QString targetPath;    // expanded absolute destination path (MUST be inside $HOME)
    QString sourceFile;    // optional absolute source file inside extracted bundle
    QString content;       // optional inline text content
    QString patchBaseFile; // optional stock file to patch in-memory
    QString unifiedDiff;   // optional unified diff applied to patchBaseFile
    int mode = 0644;
};

struct ConfigDiffInfo {
    QString stockPath;
    QString unifiedDiff;
    QString sha256;
    QString content;
    // 3-way diff: live local file vs imported manifest target
    QString liveUnifiedDiff;
    int addedLines = 0;
    int removedLines = 0;
    int liveAddedLines = 0;
    int liveRemovedLines = 0;
};

struct CustomizationItem {
    QString id;
    QString category;
    QString subcategory;
    QString name;
    QString description;
    Portability portability = Portability::Portable;
    QString manifestStatus;
    LiveStatus liveStatus = LiveStatus::Unknown;
    QString liveDetail;
    bool active = true;

    SourceInfo source;
    ActionSpec reinstall;
    ActionSpec uninstall;
    CheckSpec checkInstalled;

    QStringList paths;
    QStringList backupPaths;
    QStringList warnings;
    QStringList localModifications;
    QStringList stackIds;
    ConfigDiffInfo configDiff;
    QList<PayloadFile> payloadFiles;
    QVariantMap details;

    // 0-based order in source manifest or scan output (for ManifestOrder sort).
    int manifestIndex = -1;

    // Dual-timestamp & provenance model (Manifest Schema v1.2; backward-compatible with v1.0/v1.1).
    QDateTime machineCreatedAt;      // UTC: first installed/created on this machine
    QDateTime machineModifiedAt;     // UTC: most recently changed/upgraded on this machine
    QString machineTimestampSource;  // pacman_log_install | pacman_log_upgrade | pacman_log_remove | pacman_db | file_mtime | file_btime | git_head_mtime | git_dirty_mtime | systemd_wants_symlink | mise_install_dir | unknown
    QDateTime manifestAddedAt;       // UTC: when first recorded in the manifest
    QDateTime manifestUpdatedAt;     // UTC: when last updated in the manifest
    QDateTime upstreamCommitAt;      // UTC: upstream git HEAD commit timestamp (plugins/themes)
    QString driftDirection;          // machine_newer | manifest_newer | in_sync | only_machine | only_manifest | ""

    // Phase 2 clarity, local action ledger & user curation
    QString plainSummary;            // 1-line human-readable summary
    QDateTime lastAppliedAt;         // UTC: last time omakit acted on this item locally
    QString lastAppliedAction;       // install | uninstall | disable | restore_stock | restore
    QString lastBackupId;            // most recent backup snapshot ID for this item
    QString userNote;                // user-authored "why I changed this" note
    bool ignored = false;            // muted intentional machine-local deviation
    QString portabilityOverride;     // "" | portable | personal | machine-specific
    Portability originalPortability = Portability::Portable;
};

inline bool hasHighRiskWarning(const CustomizationItem &item) {
    if (!item.localModifications.isEmpty())
        return true;
    if (item.source.type == QLatin1String("etc-fstab") || item.source.type == QLatin1String("etc-file")
        || item.id.startsWith(QLatin1String("fstab:")) || item.id.startsWith(QLatin1String("etc:"))) {
        return true;
    }
    if (item.liveStatus == LiveStatus::RemovedFromStock)
        return true;
    for (const QString &w : item.warnings) {
        const QString low = w.toLower();
        if (low == QLatin1String("requires administrator privileges"))
            continue;
        if (low.contains(QLatin1String("blocked")) || low.contains(QLatin1String("active bar"))
            || low.contains(QLatin1String("active theme")) || low.contains(QLatin1String("local git edits"))
            || low.contains(QLatin1String("local modifications")) || low.contains(QLatin1String("manual action only"))
            || low.contains(QLatin1String("no upstream")) || low.contains(QLatin1String("shared across"))
            || low.contains(QLatin1String("cascade")) || low.contains(QLatin1String("breaks dependency"))
            || low.contains(QLatin1String("external installer")) || low.contains(QLatin1String("hyprland session"))
            || low.contains(QLatin1String("desktop portal")) || low.contains(QLatin1String("large local model"))
            || low.contains(QLatin1String("stops automatic")) || low.contains(QLatin1String("never blindly"))
            || low.contains(QLatin1String("pacman.conf")) || low.contains(QLatin1String("resets bar layout"))) {
            return true;
        }
    }
    return false;
}

struct CompositeStack {
    QString id;
    QString name;
    QString summary;
    Portability portability = Portability::Portable;
    QStringList detectPaths;
    QStringList memberIds;
    QStringList reinstallCommands;
    QStringList uninstallCommands;
    QStringList warnings;

    LiveStatus liveStatus = LiveStatus::Unknown;
    int installedMemberCount = 0;
    int totalMemberCount = 0;
    bool active = false;

    int manifestIndex = -1;
    QDateTime earliestMachineCreatedAt;
    QDateTime latestMachineModifiedAt;
    QDateTime latestManifestUpdatedAt;
    QString driftDirection;
};

struct ManifestDocument {
    QString schemaVersion = QStringLiteral("1.2");
    QString generatorVersion = QStringLiteral(OMAKIT_VERSION);
    QString generatedAt;
    QString semanticHash;
    QString sourcePath;
    QString bundleRootDir; // Non-empty when loaded from an extracted .omakit-bundle.tar.zst
    MachineMeta machine;
    QList<CompositeStack> stacks;
    QList<CustomizationItem> items;
    // Preserved on load so round-trip export stays backward-compatible.
    QJsonObject rawSections;

    bool isValid() const { return !items.isEmpty() || !machine.hostname.isEmpty(); }
};

// Fast in-memory snapshot of live machine state produced by SystemScanner and
// consumed by LiveReconciler so reconciling 260+ items takes milliseconds.
struct ScanSnapshot {
    ManifestDocument manifest;
    QHash<QString, QString> installedPackages; // pkg -> version
    QSet<QString> explicitPackages;
    QSet<QString> foreignPackages;
    QSet<QString> stockBasePackages;
    QSet<QString> missingStockPackages;
    QHash<QString, QString> defaults; // browser, terminal, editor, dictation, agent, icons, font, theme, region, internal_monitor_scale
    QSet<QString> activePluginIds;
    QHash<QString, QVariantMap> installedPlugins; // id -> {remote, commit, dirty, active}
    QHash<QString, QVariantMap> installedThemes;  // slug -> {remote, commit, dirty, active, overlay}
    QSet<QString> enabledUserUnits;
    QSet<QString> enabledSystemUnits;
    QHash<QString, QString> miseTools; // tool -> requested/installed version
    QHash<QString, QString> installedFlatpaks; // appId -> version
    QString omarchyChannel;
    QHash<QString, CustomizationItem> liveItemsById;

    // Live pacman timestamp caches populated in a single pass for fast reconciliation.
    QHash<QString, QDateTime> pacmanFirstInstalled;
    QHash<QString, QDateTime> pacmanLastModified;
    QHash<QString, QDateTime> pacmanLastRemoved;
    QHash<QString, QString> pacmanTimestampSource;
};

struct ActionStep {
    QString id;
    QString label;
    QString description;
    QString itemId;
    QString category;
    ActionKind action = ActionKind::Install;

    QString program;
    QStringList arguments;
    QString workingDirectory;
    QVariantMap extraEnv;

    bool requiresElevation = false;
    QString polkitReason;
    bool isPacmanTransaction = false;
    bool isDestructive = false;
    bool manual = false;

    QStringList backupPaths;
    QString commandPreview;
    QString terminalFallbackCommand;
    QStringList affectedItemIds;
    // Built-in atomic user-space file writes executed directly by ExecutionQueue (no shell).
    QList<PayloadWriteOp> payloadWrites;
};

struct ActionPlan {
    QList<ActionStep> steps;
    QStringList warnings;
    QStringList cascadeRemovals;
    bool blockedByStockBase = false;
    QStringList backupPaths;
    int elevatedStepCount = 0;
    int destructiveStepCount = 0;
    int manualStepCount = 0;
    bool automated = false;
};

struct ExecutionJob {
    QString jobId;
    ActionStep step;
    JobStatus status = JobStatus::Queued;
    int exitCode = 0;
    QString errorText;
    QString backupId;
    QString backupDir;
    QString log;
    QDateTime startedAt;
    QDateTime finishedAt;
};

struct BackupRecord {
    QString backupId;
    QString itemId;
    QString itemName;
    QString createdAt;
    QString backupDir;
    QStringList originalPaths;
    QHash<QString, QString> storedRelativePaths; // originalPath -> relative path inside backupDir
    qint64 sizeBytes = 0;
};

struct BackupDiffEntry {
    QString path;
    QString displayPath;
    QString status; // modified | missing | identical | binary
    int addedLines = 0;
    int removedLines = 0;
    QString unifiedDiff;
};

struct BackupDiffPreview {
    bool ok = false;
    QString backupId;
    QString error;
    QList<BackupDiffEntry> entries;
    int totalAdded = 0;
    int totalRemoved = 0;
};

struct ActionHistoryEntry {
    QString timestamp; // ISO-8601 UTC
    QString itemId;
    QString itemName;
    QString action;
    bool success = false;
    int exitCode = 0;
    QString backupId;
    QString beforeStatus;
    QString afterStatus;
    qint64 durationMs = 0;
    QString errorText;
};

struct SafetySummary {
    QString impactText;
    QString reversibilityText;
    bool requiresRoot = false;
    bool willCreateBackup = false;
    bool isDestructive = false;
    bool blocked = false;
};

struct ItemOverride {
    QString note;
    QString portability; // "" | portable | personal | machine-specific
    bool ignored = false;

    bool isEmpty() const { return note.trimmed().isEmpty() && portability.trimmed().isEmpty() && !ignored; }
};

} // namespace omakit
