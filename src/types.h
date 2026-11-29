#pragma once

// Shared frozen data types and system path configuration for Omakit.
// Every module builds against this header so parallel workers stay decoupled.

#include <QDateTime>
#include <QDir>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantMap>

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

// Injectable filesystem paths & tool binaries so all components can run in
// isolated QTemporaryDir test environments without touching the host system.
struct SystemPaths {
    QString homeDir;
    QString omarchyShareDir = QStringLiteral("/usr/share/omarchy");
    QString etcDir = QStringLiteral("/etc");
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
    QString hyprctlBin = QStringLiteral("/usr/bin/hyprctl");
    QString xdgSettingsBin = QStringLiteral("/usr/bin/xdg-settings");
    QString selfBinaryPath;

    static SystemPaths systemDefaults(const QString &selfPath = {}) {
        SystemPaths p;
        p.homeDir = QDir::homePath();
        p.stateDir = p.homeDir + QStringLiteral("/.local/state/omakit");
        p.backupDir = p.stateDir + QStringLiteral("/backups");
        p.defaultReportManifest = p.homeDir + QStringLiteral("/Documents/Omarchy-System-Report/omarchy-customization-manifest.json");
        p.annotationsPath = p.homeDir + QStringLiteral("/.config/omarchy-system-report/annotations.json");
        p.reportScriptPath = p.homeDir + QStringLiteral("/.local/bin/omarchy-system-report");
        p.selfBinaryPath = selfPath;
        return p;
    }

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

struct ConfigDiffInfo {
    QString stockPath;
    QString unifiedDiff;
    QString sha256;
    QString content;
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
    QVariantMap details;
};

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
};

struct ManifestDocument {
    QString schemaVersion = QStringLiteral("1.1");
    QString generatorVersion = QStringLiteral("0.1.0");
    QString generatedAt;
    QString semanticHash;
    QString sourcePath;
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
    QString omarchyChannel;
    QHash<QString, CustomizationItem> liveItemsById;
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
};

} // namespace omakit
