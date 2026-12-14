#include "actionplanner.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QTextStream>

#include <algorithm>
#include <optional>
#include <sys/stat.h>

namespace omakit {
namespace {

const QSet<QString> &stockHooks() {
    static const QSet<QString> kHooks{
        QStringLiteral("post-update.d/install-voxtype.hook"),
        QStringLiteral("post-update.d/setup-agent.hook"),
        QStringLiteral("post-update.d/setup-fingerprint.hook"),
        QStringLiteral("theme-set.d/10-owe-sync"),
    };
    return kHooks;
}

const QSet<QString> &baseStockSystemUnits() {
    static const QSet<QString> kUnits{
        QStringLiteral("cups.path"),
        QStringLiteral("cups.socket"),
        QStringLiteral("cups.service"),
        QStringLiteral("avahi-daemon.socket"),
        QStringLiteral("avahi-daemon.service"),
        QStringLiteral("bluetooth.service"),
        QStringLiteral("docker.socket"),
        QStringLiteral("getty@.service"),
        QStringLiteral("limine-snapper-sync.service"),
        QStringLiteral("linux-modules-cleanup.service"),
        QStringLiteral("NetworkManager-dispatcher.service"),
        QStringLiteral("NetworkManager.service"),
        QStringLiteral("omarchy-mt7925-bluetooth-shutdown.service"),
        QStringLiteral("omarchy-shutdown-ramfs.timer"),
        QStringLiteral("power-profiles-daemon.service"),
        QStringLiteral("remote-fs.target"),
        QStringLiteral("sddm.service"),
        QStringLiteral("snapper-cleanup.timer"),
        QStringLiteral("systemd-oomd.service"),
        QStringLiteral("systemd-oomd.socket"),
        QStringLiteral("systemd-resolved-monitor.socket"),
        QStringLiteral("systemd-resolved-varlink.socket"),
        QStringLiteral("systemd-resolved.service"),
        QStringLiteral("systemd-timesyncd.service"),
        QStringLiteral("systemd-userdbd.socket"),
        QStringLiteral("ufw.service"),
    };
    return kUnits;
}

const QSet<QString> &baseStockUserUnits() {
    static const QSet<QString> kUnits{
        QStringLiteral("bt-agent.service"),
        QStringLiteral("gnome-keyring-daemon.socket"),
        QStringLiteral("omarchy-boot-notify.service"),
        QStringLiteral("omarchy-clock-resync.timer"),
        QStringLiteral("omarchy-crash-watch.service"),
        QStringLiteral("omarchy-fcitx5.service"),
        QStringLiteral("omarchy-migrate-notify.service"),
        QStringLiteral("omarchy-recover-internal-monitor.service"),
        QStringLiteral("omarchy-sleep-lock.service"),
        QStringLiteral("omarchy-tailscale-receive.service"),
        QStringLiteral("owed.service"),
        QStringLiteral("p11-kit-server.socket"),
        QStringLiteral("pipewire-pulse.service"),
        QStringLiteral("pipewire-pulse.socket"),
        QStringLiteral("pipewire.socket"),
        QStringLiteral("wireplumber.service"),
        QStringLiteral("xdg-user-dirs.service"),
    };
    return kUnits;
}

const QSet<QString> &criticalCorePackages() {
    static const QSet<QString> kCore{
        QStringLiteral("omarchy"),
        QStringLiteral("omarchy-keyring"),
        QStringLiteral("hyprland"),
        QStringLiteral("base"),
        QStringLiteral("linux"),
        QStringLiteral("systemd"),
        QStringLiteral("pacman"),
        QStringLiteral("glibc"),
        QStringLiteral("bash"),
    };
    return kCore;
}

bool isPathWithin(const QString &cleanPath, const QString &cleanRoot) {
    if (cleanPath.isEmpty() || cleanRoot.isEmpty())
        return false;
    if (cleanRoot == QLatin1String("/"))
        return cleanPath.startsWith(QLatin1Char('/'));
    return cleanPath == cleanRoot || cleanPath.startsWith(cleanRoot + QLatin1Char('/'));
}

QString shellQuote(const QString &arg) {
    if (arg.isEmpty())
        return QStringLiteral("''");
    static const QRegularExpression safeRe(QStringLiteral("^[A-Za-z0-9_./:@%+=,-]+$"));
    if (safeRe.match(arg).hasMatch())
        return arg;
    QString quoted = arg;
    quoted.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    return QLatin1Char('\'') + quoted + QLatin1Char('\'');
}

QString formatCommandPreview(const QString &program, const QStringList &args, const QVariantMap &extraEnv = {}) {
    QStringList parts;
    for (auto it = extraEnv.cbegin(); it != extraEnv.cend(); ++it) {
        const QString val = it.value().toString();
        parts << QStringLiteral("%1=%2").arg(it.key(), val.isEmpty() ? QStringLiteral("''") : shellQuote(val));
    }
    if (!program.isEmpty())
        parts << shellQuote(program);
    for (const QString &a : args)
        parts << shellQuote(a);
    return parts.join(QLatin1Char(' '));
}

bool isValidPackageName(const QString &pkg) {
    static const QRegularExpression re(QStringLiteral("^[a-z0-9][a-z0-9+._@-]*$"));
    return !pkg.isEmpty() && re.match(pkg).hasMatch();
}

bool isValidPluginId(const QString &id) {
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]*$"));
    return !id.isEmpty() && !id.contains(QLatin1String("..")) && re.match(id).hasMatch();
}

bool isValidThemeSlug(const QString &slug) {
    static const QRegularExpression re(QStringLiteral("^[a-z0-9_][a-z0-9._+-]*$"));
    return !slug.isEmpty() && !slug.contains(QLatin1String("..")) && re.match(slug).hasMatch();
}

bool isValidUnitName(const QString &unit) {
    static const QRegularExpression re(
        QStringLiteral("^[A-Za-z0-9@_.:-]+\\.(?:service|timer|socket|path|target)$"));
    return !unit.isEmpty() && !unit.startsWith(QLatin1Char('-')) && !unit.contains(QLatin1String(".."))
           && re.match(unit).hasMatch();
}

bool isValidSafeToken(const QString &token) {
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9._/@:+-]+$"));
    return !token.isEmpty() && !token.startsWith(QLatin1Char('-')) && !token.contains(QLatin1String(".."))
           && re.match(token).hasMatch();
}

QString normalizeSlug(const QString &raw) {
    QString out = raw.trimmed().toLower();
    out.replace(QRegularExpression(QStringLiteral("[^a-z0-9._+-]+")), QStringLiteral("-"));
    while (out.startsWith(QLatin1Char('-')))
        out.remove(0, 1);
    while (out.endsWith(QLatin1Char('-')))
        out.chop(1);
    return out;
}

QString omarchyToolBin(const SystemPaths &paths, const QString &toolName) {
    if (!paths.omarchyBinDir.isEmpty()) {
        const QString inDir = QDir::cleanPath(paths.omarchyBinDir + QLatin1Char('/') + toolName);
        if (QFileInfo::exists(inDir))
            return inDir;
        if (paths.omarchyBinDir != QLatin1String("/usr/share/omarchy/bin"))
            return inDir;
    }
    const QString usrBin = QStringLiteral("/usr/bin/") + toolName;
    if (QFileInfo::exists(usrBin))
        return usrBin;
    return QDir::cleanPath(paths.omarchyBinDir + QLatin1Char('/') + toolName);
}

QSet<QString> readStockBasePackages(const SystemPaths &paths, const QSet<QString> &provided) {
    QSet<QString> out = provided;
    for (const QString &core : criticalCorePackages())
        out.insert(core);

    if (provided.isEmpty()) {
        QFile f(paths.omarchyShareDir + QStringLiteral("/install/omarchy-base.packages"));
        if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            QTextStream in(&f);
            while (!in.atEnd()) {
                QString line = in.readLine().trimmed();
                const qsizetype hash = line.indexOf(QLatin1Char('#'));
                if (hash >= 0)
                    line = line.left(hash).trimmed();
                if (!line.isEmpty())
                    out.insert(line);
            }
        }
    }
    return out;
}

QSet<QString> readStockUnitsFromScript(const QString &scriptPath, const QSet<QString> &defaults) {
    QSet<QString> units = defaults;
    QFile f(scriptPath);
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        static const QRegularExpression unitRe(
            QStringLiteral("([A-Za-z0-9@_.-]+\\.(?:service|timer|socket|path))"));
        const QString text = QString::fromUtf8(f.readAll());
        for (auto it = unitRe.globalMatch(text); it.hasNext();)
            units.insert(it.next().captured(1));
    }
    return units;
}

bool isOwnedByPacman(const QString &expandedPath, const SystemPaths &paths, QString *ownerOut = nullptr) {
    if (expandedPath.isEmpty() || paths.pacmanBin.isEmpty() || !QFileInfo::exists(paths.pacmanBin))
        return false;
    struct stat st {};
    if (::lstat(QFile::encodeName(expandedPath).constData(), &st) != 0)
        return false;

    QProcess proc;
    proc.start(paths.pacmanBin, {QStringLiteral("-Qo"), QStringLiteral("--"), expandedPath});
    if (!proc.waitForStarted(2000))
        return false;
    if (!proc.waitForFinished(4000)) {
        proc.kill();
        proc.waitForFinished(1000);
        return false;
    }
    if (proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0) {
        if (ownerOut)
            *ownerOut = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
        return true;
    }
    return false;
}

bool isActiveBarHost(const QString &pluginId, const CustomizationItem &item, const ScanSnapshot &live,
                     const SystemPaths &paths) {
    if (pluginId.isEmpty())
        return false;

    if (live.defaults.value(QStringLiteral("shell_bar_id")) == pluginId)
        return true;

    if (item.details.value(QStringLiteral("isBarHost")).toBool()
        || item.details.value(QStringLiteral("barHost")).toBool()) {
        return true;
    }

    const QVariantMap pInfo = live.installedPlugins.value(pluginId);
    if (pInfo.value(QStringLiteral("isBarHost")).toBool() || pInfo.value(QStringLiteral("barHost")).toBool())
        return true;

    // Inspect ~/.config/omarchy/shell.json -> bar.id
    QFile shellFile(paths.homeDir + QStringLiteral("/.config/omarchy/shell.json"));
    if (shellFile.open(QIODevice::ReadOnly)) {
        const QJsonObject root = QJsonDocument::fromJson(shellFile.readAll()).object();
        const QJsonObject bar = root.value(QStringLiteral("bar")).toObject();
        if (bar.value(QStringLiteral("id")).toString() == pluginId)
            return true;
    }

    // Inspect plugin's manifest.json kinds for "bar" when plugin is currently active.
    const bool pluginActive =
        live.activePluginIds.contains(pluginId) || pInfo.value(QStringLiteral("active")).toBool();
    if (pluginActive) {
        QFile manFile(paths.homeDir + QStringLiteral("/.config/omarchy/plugins/") + pluginId
                      + QStringLiteral("/manifest.json"));
        if (manFile.open(QIODevice::ReadOnly)) {
            const QJsonObject root = QJsonDocument::fromJson(manFile.readAll()).object();
            const QJsonArray kinds = root.value(QStringLiteral("kinds")).toArray();
            for (const QJsonValue &k : kinds) {
                if (k.toString() == QLatin1String("bar"))
                    return true;
            }
        }
    }

    return false;
}

bool isActiveTheme(const QString &slug, const CustomizationItem &item, const ScanSnapshot &live,
                   const SystemPaths &paths) {
    const QString normSlug = normalizeSlug(slug);
    if (normSlug.isEmpty())
        return false;

    const QString liveTheme = normalizeSlug(live.defaults.value(QStringLiteral("theme")));
    if (!liveTheme.isEmpty())
        return liveTheme == normSlug;

    const QVariantMap tInfo = live.installedThemes.value(slug);
    if (tInfo.contains(QStringLiteral("active")))
        return tInfo.value(QStringLiteral("active")).toBool();

    // Check ~/.local/state/omarchy/current/theme.name
    QFile themeNameFile(paths.homeDir + QStringLiteral("/.local/state/omarchy/current/theme.name"));
    if (themeNameFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QString cur = normalizeSlug(QString::fromUtf8(themeNameFile.readAll()));
        if (!cur.isEmpty())
            return cur == normSlug;
    }

    // Check ~/.config/omarchy/current/theme symlink target basename
    QFileInfo currentLink(paths.homeDir + QStringLiteral("/.config/omarchy/current/theme"));
    if (currentLink.isSymLink()) {
        const QString targetName = normalizeSlug(QFileInfo(currentLink.symLinkTarget()).fileName());
        if (!targetName.isEmpty())
            return targetName == normSlug;
    }

    return item.active;
}

QString extractPackageName(const CustomizationItem &item) {
    if (item.id.startsWith(QLatin1String("pkg:")))
        return item.id.mid(4);
    if (item.id.startsWith(QLatin1String("pkg-removed:")))
        return item.id.mid(12);
    return item.name.trimmed();
}

QString extractPluginId(const CustomizationItem &item) {
    if (item.id.startsWith(QLatin1String("plugin:")))
        return item.id.mid(7);
    if (!item.paths.isEmpty())
        return QFileInfo(item.paths.constFirst()).fileName();
    return item.name.trimmed();
}

QString extractThemeSlug(const CustomizationItem &item) {
    if (item.id.startsWith(QLatin1String("theme:")))
        return item.id.mid(6);
    if (!item.paths.isEmpty())
        return QFileInfo(item.paths.constFirst()).fileName();
    return normalizeSlug(item.name);
}

QString extractHookRelPath(const CustomizationItem &item, const SystemPaths &paths) {
    if (item.id.startsWith(QLatin1String("hook:")))
        return item.id.mid(5);
    const QString hooksPrefix = QDir::cleanPath(paths.homeDir + QStringLiteral("/.config/omarchy/hooks")) + QLatin1Char('/');
    for (const QString &raw : item.paths) {
        const QString expanded = QDir::cleanPath(paths.expandHome(raw));
        if (expanded.startsWith(hooksPrefix))
            return expanded.mid(hooksPrefix.size());
    }
    return {};
}

QString browserDesktopToSlug(const QString &val) {
    const QString lower = val.trimmed().toLower();
    if (lower == QLatin1String("google-chrome.desktop") || lower == QLatin1String("chrome"))
        return QStringLiteral("chrome");
    if (lower == QLatin1String("chromium.desktop") || lower == QLatin1String("chromium"))
        return QStringLiteral("chromium");
    if (lower == QLatin1String("brave-browser.desktop") || lower == QLatin1String("brave"))
        return QStringLiteral("brave");
    if (lower == QLatin1String("brave-origin.desktop") || lower == QLatin1String("brave-origin"))
        return QStringLiteral("brave-origin");
    if (lower == QLatin1String("microsoft-edge.desktop") || lower == QLatin1String("edge"))
        return QStringLiteral("edge");
    if (lower == QLatin1String("firefox.desktop") || lower == QLatin1String("firefox"))
        return QStringLiteral("firefox");
    if (lower == QLatin1String("zen.desktop") || lower == QLatin1String("zen"))
        return QStringLiteral("zen");
    return {};
}

QString browserDesktopId(const QString &val) {
    const QString trimmed = val.trimmed();
    if (trimmed.endsWith(QLatin1String(".desktop")))
        return trimmed;
    const QString lower = trimmed.toLower();
    if (lower == QLatin1String("vivaldi"))
        return QStringLiteral("vivaldi-stable.desktop");
    if (lower == QLatin1String("chrome"))
        return QStringLiteral("google-chrome.desktop");
    return lower + QStringLiteral(".desktop");
}

QString editorToSlug(const QString &val) {
    const QString lower = val.trimmed().toLower();
    if (lower == QLatin1String("zeditor"))
        return QStringLiteral("zed");
    if (lower == QLatin1String("subl"))
        return QStringLiteral("sublime_text");
    static const QSet<QString> kEditors{
        QStringLiteral("plain"), QStringLiteral("code"), QStringLiteral("cursor"),
        QStringLiteral("zed"),   QStringLiteral("sublime_text"), QStringLiteral("helix"),
        QStringLiteral("vim"),   QStringLiteral("emacs"), QStringLiteral("nvim"),
    };
    return kEditors.contains(lower) ? lower : QString{};
}

QString terminalToSlug(const QString &val) {
    const QString lower = val.trimmed().toLower();
    static const QSet<QString> kTerms{
        QStringLiteral("alacritty"),
        QStringLiteral("foot"),
        QStringLiteral("ghostty"),
        QStringLiteral("kitty"),
    };
    return kTerms.contains(lower) ? lower : QString{};
}

void appendUnique(QStringList &list, const QString &value) {
    if (!value.isEmpty() && !list.contains(value))
        list.append(value);
}

void finalizePlanStats(ActionPlan &plan) {
    plan.elevatedStepCount = 0;
    plan.destructiveStepCount = 0;
    plan.manualStepCount = 0;
    int automatedSteps = 0;

    for (const ActionStep &s : plan.steps) {
        for (const QString &bp : s.backupPaths)
            appendUnique(plan.backupPaths, bp);
        if (s.manual) {
            ++plan.manualStepCount;
        } else {
            ++automatedSteps;
            if (s.requiresElevation)
                ++plan.elevatedStepCount;
            if (s.isDestructive)
                ++plan.destructiveStepCount;
        }
    }
    plan.automated = (automatedSteps > 0) && !plan.blockedByStockBase;
}

ActionStep makeStep(const CustomizationItem &item, ActionKind action, const QString &idSuffix,
                    const QString &label, const QString &description, const QString &program,
                    const QStringList &args) {
    ActionStep s;
    s.id = item.id + QLatin1Char(':') + idSuffix;
    s.label = label;
    s.description = description;
    s.itemId = item.id;
    s.category = item.category;
    s.action = action;
    s.program = program;
    s.arguments = args;
    s.commandPreview = formatCommandPreview(program, args);
    if (!item.id.isEmpty())
        s.affectedItemIds = {item.id};
    return s;
}

ActionStep makeManualStep(const CustomizationItem &item, ActionKind action, const QString &label,
                          const QString &description, const QString &previewHint = {}) {
    ActionStep s;
    s.id = item.id + QStringLiteral(":manual");
    s.label = label;
    s.description = description;
    s.itemId = item.id;
    s.category = item.category;
    s.action = action;
    s.manual = true;
    s.commandPreview = previewHint.isEmpty() ? (QStringLiteral("# ") + description) : previewHint;
    if (!item.id.isEmpty())
        s.affectedItemIds = {item.id};
    return s;
}

bool isEtcOrFstabItem(const CustomizationItem &item, const SystemPaths &paths) {
    if (item.id == QLatin1String("system:omarchy-repo-channel") || item.subcategory == QLatin1String("pacman")
        || item.source.type == QLatin1String("pacman-repo")) {
        return false;
    }
    if (item.id.startsWith(QLatin1String("fstab:")) || item.id.startsWith(QLatin1String("etc:"))
        || item.id.startsWith(QLatin1String("service-dropin:system/"))
        || item.subcategory == QLatin1String("fstab") || item.subcategory == QLatin1String("etc-file")
        || item.subcategory == QLatin1String("system-dropin")
        || item.source.type == QLatin1String("etc-fstab") || item.source.type == QLatin1String("etc-file")) {
        return true;
    }
    if (item.category == QLatin1String("system")) {
        for (const QString &p : item.paths) {
            const QString clean = QDir::cleanPath(paths.expandHome(p));
            if (isPathWithin(clean, QStringLiteral("/etc")) || isPathWithin(clean, QDir::cleanPath(paths.etcDir)))
                return true;
        }
    }
    return false;
}

bool isValidFlatpakId(const QString &id) {
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9_-]+(?:\\.[A-Za-z0-9_-]+)+$"));
    return !id.isEmpty() && !id.startsWith(QLatin1Char('-')) && !id.contains(QLatin1String(".."))
           && re.match(id).hasMatch();
}

// Builds a safe, atomic user-space payload write ActionStep if `item` carries
// bundle/embedded payloadFiles, configDiff.content, or reconstructable configDiff.unifiedDiff.
// Strictly refuses any target outside $HOME or inside /etc, /usr, /boot, /opt, /usr/share/omarchy.
std::optional<ActionStep> buildPayloadApplyStep(const CustomizationItem &item, ActionKind action,
                                                const ManifestDocument &contextDoc, const SystemPaths &paths,
                                                QStringList &warningsOut) {
    if (isEtcOrFstabItem(item, paths) || item.source.type == QLatin1String("external-installer")
        || item.subcategory == QLatin1String("/usr/local/bin")) {
        return std::nullopt;
    }

    const QString homeClean = QDir::cleanPath(paths.homeDir);
    if (homeClean.isEmpty())
        return std::nullopt;

    auto validateHomeTarget = [&](const QString &rawTarget, QString &expandedOut) -> bool {
        if (rawTarget.isEmpty() || rawTarget.contains(QLatin1Char('*')) || rawTarget.contains(QLatin1Char('?'))
            || rawTarget.contains(QLatin1String(".."))) {
            return false;
        }
        const QString expanded = QDir::cleanPath(paths.expandHome(rawTarget));
        if (expanded == homeClean || !isPathWithin(expanded, homeClean)
            || ActionPlanner::isProtectedSystemPath(expanded, paths)) {
            appendUnique(warningsOut,
                         QStringLiteral("Blocked unsafe payload target outside $HOME: %1").arg(rawTarget));
            return false;
        }
        expandedOut = expanded;
        return true;
    };

    QList<PayloadWriteOp> ops;
    const QString bundleRootClean =
        contextDoc.bundleRootDir.isEmpty() ? QString() : QDir::cleanPath(contextDoc.bundleRootDir);

    if (!item.payloadFiles.isEmpty()) {
        for (const PayloadFile &pf : item.payloadFiles) {
            QString expanded;
            if (!validateHomeTarget(pf.targetPath, expanded))
                return std::nullopt;
            PayloadWriteOp op;
            op.targetPath = expanded;
            op.mode = pf.mode > 0 ? pf.mode : 0644;
            if (!pf.bundleRelPath.isEmpty() && !bundleRootClean.isEmpty()
                && ActionPlanner::isSafeRelativePath(pf.bundleRelPath)) {
                const QString cleanSrc = QDir::cleanPath(bundleRootClean + QLatin1Char('/') + pf.bundleRelPath);
                if (isPathWithin(cleanSrc, bundleRootClean) && QFileInfo(cleanSrc).isFile()) {
                    op.sourceFile = cleanSrc;
                }
            }
            if (op.sourceFile.isEmpty()) {
                if (pf.content.isEmpty())
                    continue;
                op.content = pf.content;
            }
            ops.append(op);
        }
    }

    if (ops.isEmpty() && !item.paths.isEmpty()) {
        QString expanded;
        if (!validateHomeTarget(item.paths.constFirst(), expanded))
            return std::nullopt;
        const int defaultMode = (item.category == QLatin1String("hooks") || item.category == QLatin1String("binaries"))
                                    ? 0755
                                    : 0644;
        if (!item.configDiff.content.isEmpty()) {
            PayloadWriteOp op;
            op.targetPath = expanded;
            op.content = item.configDiff.content;
            op.mode = defaultMode;
            ops.append(op);
        } else if (!item.configDiff.unifiedDiff.isEmpty()) {
            const QString rawTarget = item.paths.constFirst();
            QString stockPath = item.configDiff.stockPath;
            if (stockPath.isEmpty() && rawTarget.startsWith(QLatin1String("~/.config/")))
                stockPath = paths.omarchyShareDir + QStringLiteral("/config/") + rawTarget.mid(10);
            else if (stockPath.isEmpty() && rawTarget == QLatin1String("~/.bashrc"))
                stockPath = paths.omarchyShareDir + QStringLiteral("/default/bashrc");
            if (!stockPath.isEmpty() && QFileInfo(stockPath).isFile()) {
                PayloadWriteOp op;
                op.targetPath = expanded;
                op.patchBaseFile = stockPath;
                op.unifiedDiff = item.configDiff.unifiedDiff;
                op.mode = defaultMode;
                ops.append(op);
            }
        }
    }

    if (ops.isEmpty())
        return std::nullopt;

    ActionStep s;
    s.id = item.id + QStringLiteral(":apply-payload");
    s.label = QStringLiteral("Apply %1").arg(item.name);
    s.description = ops.size() == 1
                        ? QStringLiteral("Backup and atomically write %1").arg(paths.tildePath(ops.first().targetPath))
                        : QStringLiteral("Backup and atomically write %1 user file(s) under ~").arg(ops.size());
    s.itemId = item.id;
    s.category = item.category;
    s.action = action;
    s.program = QStringLiteral("omakit:write-payload");
    s.payloadWrites = ops;
    s.requiresElevation = false;
    s.isDestructive = false;
    for (const PayloadWriteOp &op : ops)
        appendUnique(s.backupPaths, op.targetPath);
    if (ops.size() == 1) {
        s.commandPreview = QStringLiteral("write %1 (mode 0%2, auto-backup)")
                               .arg(paths.tildePath(ops.first().targetPath))
                               .arg(ops.first().mode, 0, 8);
    } else {
        s.commandPreview = QStringLiteral("write %1 file(s) under %2 (auto-backup)")
                               .arg(ops.size())
                               .arg(!item.paths.isEmpty() ? item.paths.constFirst() : QStringLiteral("~"));
    }
    if (!item.id.isEmpty())
        s.affectedItemIds = {item.id};
    return s;
}

bool isPacmanInstallStep(const ActionStep &s, const SystemPaths &paths, QStringList *pkgsOut = nullptr) {
    if (s.manual || !s.isPacmanTransaction)
        return false;
    if (s.action != ActionKind::Install && s.action != ActionKind::RestoreStock)
        return false;
    if (s.program != paths.pkexecBin)
        return false;
    if (s.arguments.size() < 6 || s.arguments.at(0) != paths.pacmanBin
        || s.arguments.at(1) != QLatin1String("-S")) {
        return false;
    }
    const qsizetype dd = s.arguments.indexOf(QStringLiteral("--"));
    if (dd < 0 || dd + 1 >= s.arguments.size())
        return false;
    if (pkgsOut)
        *pkgsOut = s.arguments.mid(dd + 1);
    return true;
}

bool isPacmanRemoveStep(const ActionStep &s, const SystemPaths &paths, QStringList *pkgsOut = nullptr) {
    if (s.manual || !s.isPacmanTransaction || s.action != ActionKind::Uninstall)
        return false;
    if (s.program != paths.pkexecBin)
        return false;
    if (s.arguments.size() < 5 || s.arguments.at(0) != paths.pacmanBin
        || s.arguments.at(1) != QLatin1String("-Rns")) {
        return false;
    }
    const qsizetype dd = s.arguments.indexOf(QStringLiteral("--"));
    if (dd < 0 || dd + 1 >= s.arguments.size())
        return false;
    if (pkgsOut)
        *pkgsOut = s.arguments.mid(dd + 1);
    return true;
}

bool isYayInstallStep(const ActionStep &s, const SystemPaths &paths, QStringList *pkgsOut = nullptr) {
    if (s.manual || s.action != ActionKind::Install || s.program != paths.yayBin)
        return false;
    if (!s.arguments.contains(QStringLiteral("--pkexec-pacman")))
        return false;
    const qsizetype dd = s.arguments.indexOf(QStringLiteral("--"));
    if (dd < 0 || dd + 1 >= s.arguments.size())
        return false;
    if (pkgsOut)
        *pkgsOut = s.arguments.mid(dd + 1);
    return true;
}

bool isSafetyPreStep(const ActionStep &s) {
    return s.id.startsWith(QLatin1String("safety:"));
}

int installRank(const ActionStep &s, const SystemPaths &paths) {
    if (s.manual)
        return 12;
    if (s.itemId == QLatin1String("system:omarchy-repo-channel")
        || s.commandPreview.contains(QLatin1String("omarchy-channel-set")))
        return 0;
    if (s.program == paths.curatedPkgBin)
        return 1;
    if (isPacmanInstallStep(s, paths))
        return 2;
    if (isYayInstallStep(s, paths))
        return 3;
    if (s.category == QLatin1String("languages"))
        return 4;
    if (s.category == QLatin1String("themes") || s.category == QLatin1String("fonts"))
        return 5;
    if (s.category == QLatin1String("plugins"))
        return 6;
    if (s.category == QLatin1String("hooks") || s.category == QLatin1String("configs"))
        return 7;
    if (s.category == QLatin1String("webapps"))
        return 8;
    if (s.category == QLatin1String("services"))
        return 9;
    if (s.category == QLatin1String("ai_agents"))
        return 10;
    if (s.category == QLatin1String("defaults"))
        return 11;
    return 11;
}

int uninstallRank(const ActionStep &s, const SystemPaths &paths) {
    if (isSafetyPreStep(s))
        return 0;
    if (s.manual)
        return 13;
    if (s.category == QLatin1String("defaults"))
        return 1;
    if (s.category == QLatin1String("services"))
        return s.arguments.contains(QStringLiteral("daemon-reload")) ? 3 : 2;
    if (s.category == QLatin1String("hooks"))
        return 4;
    if (s.category == QLatin1String("webapps"))
        return 5;
    if (s.category == QLatin1String("plugins"))
        return 6;
    if (s.category == QLatin1String("themes") || s.category == QLatin1String("fonts"))
        return 7;
    if (s.category == QLatin1String("configs"))
        return 8;
    if (s.category == QLatin1String("ai_agents") || s.category == QLatin1String("binaries")
        || s.category == QLatin1String("external_software"))
        return 9;
    if (s.category == QLatin1String("languages"))
        return 10;
    if (isPacmanRemoveStep(s, paths) || s.category == QLatin1String("packages"))
        return 11;
    if (s.itemId == QLatin1String("system:omarchy-repo-channel")
        || s.commandPreview.contains(QLatin1String("omarchy-channel-set")))
        return 12;
    return 12;
}

QString stripPacmanVersionSuffix(const QString &line) {
    // Handles both plain package names (`foo`) and `pacman -Rs --print` default format (`foo-1.2.3-1`).
    static const QRegularExpression verRe(QStringLiteral("^(.+)-[^-]+-[^-]+$"));
    const auto m = verRe.match(line);
    return m.hasMatch() ? m.captured(1) : line;
}

bool stackAppearsInstalled(const CompositeStack &stack, const QHash<QString, CustomizationItem> &itemsById,
                           const ScanSnapshot &live, const SystemPaths &paths) {
    if (stack.liveStatus == LiveStatus::Installed || stack.liveStatus == LiveStatus::Differs
        || stack.installedMemberCount > 0 || stack.active) {
        return true;
    }
    for (const QString &dp : stack.detectPaths) {
        if (QFileInfo::exists(paths.expandHome(dp)))
            return true;
    }
    for (const QString &mid : stack.memberIds) {
        if (mid.startsWith(QLatin1String("pkg:"))) {
            const QString pkg = mid.mid(4);
            if (live.installedPackages.contains(pkg))
                return true;
        } else if (itemsById.contains(mid)) {
            const auto &m = itemsById.value(mid);
            if (m.liveStatus == LiveStatus::Installed || m.liveStatus == LiveStatus::Differs)
                return true;
        }
    }
    return false;
}

} // namespace

ActionPlanner::ActionPlanner(const SystemPaths &paths) : m_paths(paths) {}

bool ActionPlanner::isSafeGitUrl(const QString &url) {
    if (url.isEmpty())
        return false;
    for (const QChar &ch : url) {
        if (ch == QLatin1Char('\0') || ch == QLatin1Char('\n') || ch == QLatin1Char('\r') || ch.isSpace())
            return false;
    }
    if (url.startsWith(QLatin1Char('-')))
        return false;

    // Reject git remote-helper syntax (`ext::...`, `fd::...`, etc.) matching omarchy-git-url-check.
    static const QRegularExpression helperRe(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9+.-]*::"));
    if (helperRe.match(url).hasMatch())
        return false;

    static const QRegularExpression schemeRe(QStringLiteral("^([A-Za-z0-9][A-Za-z0-9+.-]*)://"));
    const auto m = schemeRe.match(url);
    if (m.hasMatch()) {
        static const QSet<QString> kAllowedTransports{
            QStringLiteral("ssh"),     QStringLiteral("git"),  QStringLiteral("git+ssh"),
            QStringLiteral("ssh+git"), QStringLiteral("http"), QStringLiteral("https"),
            QStringLiteral("ftp"),     QStringLiteral("ftps"), QStringLiteral("file"),
        };
        return kAllowedTransports.contains(m.captured(1).toLower());
    }

    // Allow scp-style `user@host:org/repo.git` (must have a colon before any slash).
    const qsizetype colon = url.indexOf(QLatin1Char(':'));
    const qsizetype slash = url.indexOf(QLatin1Char('/'));
    if (colon > 0 && (slash < 0 || colon < slash))
        return true;

    return false;
}

bool ActionPlanner::isSafeRelativePath(const QString &relPath) {
    if (relPath.isEmpty() || relPath.startsWith(QLatin1Char('/')) || relPath.startsWith(QLatin1Char('~'))
        || relPath.contains(QLatin1Char('\\')) || relPath.contains(QLatin1Char('\0'))
        || relPath.contains(QLatin1Char('\n')) || relPath.contains(QLatin1Char('\r'))) {
        return false;
    }
    const QStringList parts = relPath.split(QLatin1Char('/'));
    for (const QString &part : parts) {
        if (part.isEmpty() || part == QLatin1String(".") || part == QLatin1String(".."))
            return false;
    }
    return true;
}

bool ActionPlanner::isProtectedSystemPath(const QString &expandedPath, const SystemPaths &paths) {
    const QString clean = QDir::cleanPath(expandedPath);
    if (clean.isEmpty() || clean == QLatin1String("/") || !QDir::isAbsolutePath(clean))
        return true;

    const QString omarchyConfigured = QDir::cleanPath(paths.omarchyShareDir);
    const QString etcConfigured = QDir::cleanPath(paths.etcDir);
    const QString homeClean = QDir::cleanPath(paths.homeDir);

    auto checkAgainstRoots = [&](const QString &p) -> bool {
        if (isPathWithin(p, QStringLiteral("/usr/share/omarchy")))
            return true;
        if (!omarchyConfigured.isEmpty() && isPathWithin(p, omarchyConfigured))
            return true;
        if (isPathWithin(p, QStringLiteral("/etc")))
            return true;
        if (!etcConfigured.isEmpty() && isPathWithin(p, etcConfigured))
            return true;

        static const QStringList kSystemRoots{
            QStringLiteral("/usr/bin"),  QStringLiteral("/usr/sbin"), QStringLiteral("/usr/lib"),
            QStringLiteral("/usr/lib64"), QStringLiteral("/usr/share"), QStringLiteral("/bin"),
            QStringLiteral("/sbin"),     QStringLiteral("/lib"),      QStringLiteral("/lib64"),
            QStringLiteral("/boot"),     QStringLiteral("/proc"),     QStringLiteral("/sys"),
            QStringLiteral("/dev"),      QStringLiteral("/root"),     QStringLiteral("/opt"),
        };
        for (const QString &root : kSystemRoots) {
            if (isPathWithin(p, root))
                return true;
        }
        if (p == QLatin1String("/usr") || p == QLatin1String("/usr/local")
            || p == QLatin1String("/usr/local/bin") || p == QLatin1String("/var")) {
            return true;
        }
        if (!homeClean.isEmpty()
            && (p == homeClean || p == homeClean + QStringLiteral("/.config")
                || p == homeClean + QStringLiteral("/.config/omarchy")
                || p == homeClean + QStringLiteral("/.local")
                || p == homeClean + QStringLiteral("/.local/bin"))) {
            return true;
        }
        return false;
    };

    if (checkAgainstRoots(clean))
        return true;

    QFileInfo info(clean);
    if (info.exists() && !info.isSymLink()) {
        const QString canonical = info.canonicalFilePath();
        if (!canonical.isEmpty() && checkAgainstRoots(canonical))
            return true;
    }

    return false;
}

bool ActionPlanner::isCuratedPackage(const QString &pkgName) const {
    if (!isValidPackageName(pkgName))
        return false;
    QFile f(m_paths.curatedPolicyPath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;
    const QString content = QString::fromUtf8(f.readAll());
    const QString needle =
        QStringLiteral("<annotate key=\"org.freedesktop.policykit.exec.argv1\">%1</annotate>").arg(pkgName);
    return content.contains(needle);
}

ActionPlanner::CascadeCheck ActionPlanner::checkPackageRemovalCascade(const QStringList &packages,
                                                                      const QSet<QString> &stockBase) const {
    CascadeCheck check;
    QStringList validPkgs;
    for (const QString &p : packages) {
        if (isValidPackageName(p) && !validPkgs.contains(p))
            validPkgs.append(p);
    }
    if (validPkgs.isEmpty()) {
        check.ok = true;
        return check;
    }

    const QSet<QString> protectedBase = readStockBasePackages(m_paths, stockBase);

    auto recordHitIfProtected = [&](const QString &pkg) {
        if (protectedBase.contains(pkg)) {
            appendUnique(check.stockBaseHits, pkg);
        } else if (pkg == QLatin1String("omarchy") || pkg.startsWith(QLatin1String("omarchy-"))
                   || pkg == QLatin1String("hyprland")) {
            if (protectedBase.contains(pkg) || pkg == QLatin1String("omarchy") || pkg == QLatin1String("hyprland"))
                appendUnique(check.stockBaseHits, pkg);
        }
    };

    // Always check direct targets against stock base first, even if pacman is unavailable.
    for (const QString &p : validPkgs)
        recordHitIfProtected(p);

    if (m_paths.pacmanBin.isEmpty() || !QFileInfo::exists(m_paths.pacmanBin)) {
        check.ok = false;
        check.wouldRemove = validPkgs;
        check.error = QStringLiteral("pacman binary not available for dry-run check");
        return check;
    }

    // Note: Arch pacman rejects combining --nosave (-n) with --print, while `-Rs --print`
    // computes the exact same package removal closure as `-Rns`.
    QStringList args{
        QStringLiteral("-Rs"),
        QStringLiteral("--print"),
        QStringLiteral("--print-format"),
        QStringLiteral("%n"),
        QStringLiteral("--"),
    };
    args.append(validPkgs);

    QProcess proc;
    proc.start(m_paths.pacmanBin, args);
    if (!proc.waitForStarted(3000)) {
        check.ok = false;
        check.wouldRemove = validPkgs;
        check.error = QStringLiteral("Failed to launch %1 for cascade check").arg(m_paths.pacmanBin);
        return check;
    }
    if (!proc.waitForFinished(10000)) {
        proc.kill();
        proc.waitForFinished(1000);
        check.ok = false;
        check.wouldRemove = validPkgs;
        check.error = QStringLiteral("Timed out running pacman cascade dry-run");
        return check;
    }

    const QString outStr = QString::fromUtf8(proc.readAllStandardOutput());
    const QString errStr = QString::fromUtf8(proc.readAllStandardError()).trimmed();

    if (proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0) {
        check.ok = true;
        for (const QString &rawLine : outStr.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            const QString line = rawLine.trimmed();
            if (line.isEmpty() || line.startsWith(QLatin1String("::")))
                continue;
            const QString pkg = protectedBase.contains(line) ? line : stripPacmanVersionSuffix(line);
            appendUnique(check.wouldRemove, pkg);
            recordHitIfProtected(pkg);
        }
        return check;
    }

    check.ok = false;
    check.error = errStr.isEmpty() ? outStr.trimmed() : errStr;

    // Parse dependency-break lines: `:: removing X breaks dependency '...' required by Y`
    static const QRegularExpression reqByRe(QStringLiteral("required by ([A-Za-z0-9@._+-]+)"));
    const QString combined = outStr + QLatin1Char('\n') + errStr;
    for (auto it = reqByRe.globalMatch(combined); it.hasNext();) {
        const QString dependent = it.next().captured(1);
        recordHitIfProtected(dependent);
    }
    return check;
}

ActionPlan ActionPlanner::planItem(const CustomizationItem &item, ActionKind action, const ScanSnapshot &live,
                                   const ManifestDocument &contextDoc, bool runLiveCascadeCheck) const {
    Q_UNUSED(contextDoc);
    ActionPlan plan;
    for (const QString &w : item.warnings)
        appendUnique(plan.warnings, w);

    // Hard guardrail: /etc/fstab and /etc/* (except omarchy-repo-channel) are strictly manual_only.
    if (isEtcOrFstabItem(item, m_paths)) {
        const QString msg = QStringLiteral(
            "System files under /etc and /etc/fstab are strictly manual-only to prevent unbootable states.");
        appendUnique(plan.warnings, msg);
        plan.steps.append(makeManualStep(item, ActionKind::Manual,
                                         QStringLiteral("Manual system config: %1").arg(item.name), msg));
        finalizePlanStats(plan);
        return plan;
    }

    // Hard guardrail: refuse any path targeting /usr/share/omarchy/.
    for (const QString &rawPath : item.paths) {
        const QString clean = QDir::cleanPath(m_paths.expandHome(rawPath));
        if (isPathWithin(clean, QStringLiteral("/usr/share/omarchy"))
            || isPathWithin(clean, QDir::cleanPath(m_paths.omarchyShareDir))) {
            const QString msg = QStringLiteral("Refusing to modify read-only Omarchy system path: %1").arg(clean);
            appendUnique(plan.warnings, msg);
            plan.steps.append(makeManualStep(item, ActionKind::Manual,
                                             QStringLiteral("Protected Omarchy path: %1").arg(item.name), msg));
            finalizePlanStats(plan);
            return plan;
        }
    }

    if (action == ActionKind::Manual) {
        const QString note = !item.reinstall.notes.isEmpty() ? item.reinstall.notes
                                                             : QStringLiteral("Manual action required for %1").arg(item.name);
        const QString hint = !item.reinstall.commands.isEmpty() ? item.reinstall.commands.join(QStringLiteral(" && "))
                                                                : QString{};
        plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name, note, hint));
        finalizePlanStats(plan);
        return plan;
    }

    const QString &cat = item.category;

    // =========================================================================
    // 0b. FLATPAK PACKAGES
    // =========================================================================
    if (item.id.startsWith(QLatin1String("flatpak:")) || item.subcategory == QLatin1String("flatpak")
        || item.source.type == QLatin1String("flatpak")) {
        const QString detailId = item.details.value(QStringLiteral("flatpak_id")).toString();
        const QString appId = (item.id.startsWith(QLatin1String("flatpak:"))
                                   ? item.id.mid(8)
                                   : (!detailId.isEmpty() ? detailId : item.name))
                                  .trimmed();
        if (!isValidFlatpakId(appId)) {
            appendUnique(plan.warnings, QStringLiteral("Invalid Flatpak application ID: %1").arg(appId));
            plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                             QStringLiteral("Invalid Flatpak identifier")));
            finalizePlanStats(plan);
            return plan;
        }
        const QString origin = !item.source.repo.isEmpty()
                                   ? item.source.repo.trimmed()
                                   : item.details.value(QStringLiteral("origin")).toString().trimmed();
        if (action == ActionKind::Install || action == ActionKind::RestoreStock) {
            QStringList args{QStringLiteral("install"), QStringLiteral("-y"), QStringLiteral("--noninteractive")};
            if (!origin.isEmpty() && isValidSafeToken(origin))
                args << origin;
            args << appId;
            plan.steps.append(makeStep(item, action, QStringLiteral("flatpak-install"),
                                       QStringLiteral("Install Flatpak %1").arg(item.name),
                                       QStringLiteral("Install Flatpak application"), m_paths.flatpakBin, args));
        } else {
            ActionStep s = makeStep(item, ActionKind::Uninstall, QStringLiteral("flatpak-uninstall"),
                                    QStringLiteral("Uninstall Flatpak %1").arg(item.name),
                                    QStringLiteral("Remove Flatpak application"), m_paths.flatpakBin,
                                    {QStringLiteral("uninstall"), QStringLiteral("-y"),
                                     QStringLiteral("--noninteractive"), appId});
            s.isDestructive = true;
            plan.steps.append(s);
        }
        finalizePlanStats(plan);
        return plan;
    }

    // =========================================================================
    // 1. PACKAGES
    // =========================================================================
    if (cat == QLatin1String("packages") || item.id.startsWith(QLatin1String("pkg:"))
        || item.id.startsWith(QLatin1String("pkg-removed:"))) {
        const QString pkg = extractPackageName(item);
        if (!isValidPackageName(pkg)) {
            appendUnique(plan.warnings, QStringLiteral("Invalid package name: %1").arg(pkg));
            plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                             QStringLiteral("Invalid package identifier")));
            finalizePlanStats(plan);
            return plan;
        }

        if (action == ActionKind::Install || action == ActionKind::RestoreStock) {
            const bool isAur = (item.subcategory == QLatin1String("aur")
                                || item.source.type == QLatin1String("pacman-aur")
                                || item.source.repo.compare(QLatin1String("AUR"), Qt::CaseInsensitive) == 0);

            if (isCuratedPackage(pkg)) {
                ActionStep s = makeStep(item, action, QStringLiteral("curated-install"),
                                        QStringLiteral("Install curated package %1").arg(pkg),
                                        QStringLiteral("Passwordless Omarchy curated package install"),
                                        m_paths.curatedPkgBin, {pkg});
                s.requiresElevation = false;
                s.isPacmanTransaction = true;
                plan.steps.append(s);
            } else if (isAur) {
                const QString selfBin =
                    !m_paths.selfBinaryPath.isEmpty() ? m_paths.selfBinaryPath : QStringLiteral("omakit");
                const QStringList yayArgs{
                    QStringLiteral("-S"),
                    QStringLiteral("--noconfirm"),
                    QStringLiteral("--needed"),
                    QStringLiteral("--answerclean"),
                    QStringLiteral("None"),
                    QStringLiteral("--answerdiff"),
                    QStringLiteral("None"),
                    QStringLiteral("--sudo"),
                    selfBin,
                    QStringLiteral("--sudoflags"),
                    QStringLiteral("--pkexec-pacman"),
                    QStringLiteral("--"),
                    pkg,
                };
                ActionStep s = makeStep(item, action, QStringLiteral("aur-install"),
                                        QStringLiteral("Build & install AUR package %1").arg(pkg),
                                        QStringLiteral("Runs yay unprivileged and elevates only pacman via polkit"),
                                        m_paths.yayBin, yayArgs);
                s.requiresElevation = true;
                s.isPacmanTransaction = true;
                s.polkitReason = QStringLiteral("Omakit: Install AUR package %1").arg(pkg);
                const QString launcher = omarchyToolBin(m_paths, QStringLiteral("omarchy-launch-floating-terminal-with-presentation"));
                s.terminalFallbackCommand =
                    QStringLiteral("%1 %2").arg(shellQuote(launcher),
                                                shellQuote(QStringLiteral("yay -S --needed -- ") + shellQuote(pkg)));
                appendUnique(plan.warnings,
                             QStringLiteral("AUR package '%1' builds from PKGBUILD; use Open in Terminal to review before building.")
                                 .arg(pkg));
                plan.steps.append(s);
            } else {
                const QStringList args{
                    m_paths.pacmanBin,
                    QStringLiteral("-S"),
                    QStringLiteral("--noconfirm"),
                    QStringLiteral("--needed"),
                    QStringLiteral("--"),
                    pkg,
                };
                const QString verb = (action == ActionKind::RestoreStock) ? QStringLiteral("Restore stock package")
                                                                          : QStringLiteral("Install package");
                ActionStep s = makeStep(item, action, QStringLiteral("pacman-install"),
                                        QStringLiteral("%1 %2").arg(verb, pkg),
                                        QStringLiteral("Install Arch/Omarchy repository package via pacman"),
                                        m_paths.pkexecBin, args);
                s.requiresElevation = true;
                s.isPacmanTransaction = true;
                s.polkitReason = QStringLiteral("Omakit: %1 %2").arg(verb, pkg);
                plan.steps.append(s);
            }
            finalizePlanStats(plan);
            return plan;
        }

        // Uninstall / Drop package
        CascadeCheck cc;
        if (runLiveCascadeCheck) {
            cc = checkPackageRemovalCascade({pkg}, live.stockBasePackages);
        } else {
            // Non-blocking path: perform O(1) direct stock-base check without spawning pacman.
            const QSet<QString> protectedBase = readStockBasePackages(m_paths, live.stockBasePackages);
            cc.ok = true;
            cc.wouldRemove = {pkg};
            if (protectedBase.contains(pkg) || pkg == QLatin1String("omarchy") || pkg == QLatin1String("hyprland"))
                cc.stockBaseHits = {pkg};
        }
        plan.cascadeRemovals = cc.wouldRemove;

        if (!cc.stockBaseHits.isEmpty()) {
            plan.blockedByStockBase = true;
            const QString msg = QStringLiteral(
                                    "Blocked: removing '%1' would affect protected Omarchy/base package(s): %2.")
                                    .arg(pkg, cc.stockBaseHits.join(QStringLiteral(", ")));
            appendUnique(plan.warnings, msg);
            ActionStep blocked = makeManualStep(item, ActionKind::Uninstall,
                                                QStringLiteral("Blocked removal: %1").arg(pkg), msg);
            blocked.isDestructive = true;
            plan.steps.append(blocked);
            finalizePlanStats(plan);
            return plan;
        }

        if (!cc.ok && !cc.error.isEmpty()) {
            appendUnique(plan.warnings, QStringLiteral("Pre-drop dependency check: %1").arg(cc.error));
            if (cc.error.contains(QLatin1String("breaks dependency"))
                || cc.error.contains(QLatin1String("could not satisfy dependencies"))) {
                ActionStep blocked = makeManualStep(item, ActionKind::Uninstall,
                                                    QStringLiteral("Dependency conflict removing %1").arg(pkg),
                                                    cc.error);
                blocked.isDestructive = true;
                plan.steps.append(blocked);
                finalizePlanStats(plan);
                return plan;
            }
        }

        QStringList extras;
        for (const QString &r : cc.wouldRemove) {
            if (r != pkg)
                extras.append(r);
        }
        if (!extras.isEmpty()) {
            appendUnique(plan.warnings,
                         QStringLiteral("Cascade removal of '%1' will also remove: %2")
                             .arg(pkg, extras.join(QStringLiteral(", "))));
        }

        const QStringList args{
            m_paths.pacmanBin,
            QStringLiteral("-Rns"),
            QStringLiteral("--noconfirm"),
            QStringLiteral("--"),
            pkg,
        };
        ActionStep s = makeStep(item, ActionKind::Uninstall, QStringLiteral("pacman-remove"),
                                QStringLiteral("Remove package %1").arg(pkg),
                                QStringLiteral("Remove package and unneeded dependencies via pacman -Rns"),
                                m_paths.pkexecBin, args);
        s.requiresElevation = true;
        s.isPacmanTransaction = true;
        s.isDestructive = true;
        s.polkitReason = QStringLiteral("Omakit: Remove package %1").arg(pkg);
        plan.steps.append(s);
        finalizePlanStats(plan);
        return plan;
    }

    // =========================================================================
    // 2. DEFAULTS
    // =========================================================================
    if (cat == QLatin1String("defaults") || item.id.startsWith(QLatin1String("default:"))) {
        const QString role = item.id.startsWith(QLatin1String("default:")) ? item.id.mid(8) : item.subcategory;
        const QString targetVal = item.source.current.trimmed();

        if (action == ActionKind::Install || action == ActionKind::RestoreStock) {
            if (role == QLatin1String("browser")) {
                const QString slug = browserDesktopToSlug(targetVal);
                if (!slug.isEmpty()) {
                    ActionStep s = makeStep(item, action, QStringLiteral("default-browser"),
                                            QStringLiteral("Set default browser to %1").arg(slug),
                                            QStringLiteral("Configure Omarchy and XDG default web browser"),
                                            m_paths.omarchyBin,
                                            {QStringLiteral("default"), QStringLiteral("browser"), slug});
                    plan.steps.append(s);
                } else if (!targetVal.isEmpty()) {
                    const QString desktop = browserDesktopId(targetVal);
                    if (!isValidSafeToken(desktop)) {
                        appendUnique(plan.warnings, QStringLiteral("Invalid browser desktop ID: %1").arg(desktop));
                        plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                                         QStringLiteral("Invalid browser desktop ID")));
                    } else {
                        ActionStep s = makeStep(item, action, QStringLiteral("xdg-default-browser"),
                                                QStringLiteral("Set default browser to %1").arg(desktop),
                                                QStringLiteral("Set browser outside Omarchy built-in list via xdg-settings"),
                                                m_paths.xdgSettingsBin,
                                                {QStringLiteral("set"), QStringLiteral("default-web-browser"), desktop});
                        s.extraEnv = QVariantMap{{QStringLiteral("XDG_CURRENT_DESKTOP"), QString()},
                                                 {QStringLiteral("BROWSER"), QString()}};
                        s.commandPreview = formatCommandPreview(s.program, s.arguments, s.extraEnv);
                        appendUnique(plan.warnings,
                                     QStringLiteral("Ensure '%1' is installed before switching default browser.").arg(desktop));
                        plan.steps.append(s);
                    }
                }
            } else if (role == QLatin1String("terminal")) {
                const QString slug = terminalToSlug(targetVal);
                if (!slug.isEmpty()) {
                    const bool pkgPresent = live.installedPackages.contains(slug)
                                            || QFileInfo::exists(QStringLiteral("/usr/bin/") + slug);
                    if (!pkgPresent && !live.installedPackages.isEmpty()) {
                        appendUnique(plan.warnings,
                                     QStringLiteral("Terminal '%1' is not currently installed; install package first.")
                                         .arg(slug));
                    }
                    ActionStep s = makeStep(item, action, QStringLiteral("default-terminal"),
                                            QStringLiteral("Set default terminal to %1").arg(slug),
                                            QStringLiteral("Update xdg-terminals.list via omarchy default terminal"),
                                            m_paths.omarchyBin,
                                            {QStringLiteral("default"), QStringLiteral("terminal"), slug});
                    plan.steps.append(s);
                } else {
                    plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                                     QStringLiteral("Unsupported terminal default '%1'").arg(targetVal)));
                }
            } else if (role == QLatin1String("editor")) {
                const QString slug = editorToSlug(targetVal);
                if (!slug.isEmpty()) {
                    ActionStep s = makeStep(item, action, QStringLiteral("default-editor"),
                                            QStringLiteral("Set default editor to %1").arg(slug),
                                            QStringLiteral("Configure default editor and text MIME handlers"),
                                            m_paths.omarchyBin,
                                            {QStringLiteral("default"), QStringLiteral("editor"), slug});
                    plan.steps.append(s);
                } else {
                    plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                                     QStringLiteral("Unsupported editor default '%1'").arg(targetVal)));
                }
            } else if (role == QLatin1String("dictation")) {
                const QString val = normalizeSlug(targetVal);
                if (!val.isEmpty()) {
                    ActionStep s = makeStep(item, action, QStringLiteral("default-dictation"),
                                            QStringLiteral("Set default dictation to %1").arg(val),
                                            QStringLiteral("Configure Omarchy dictation backend"),
                                            m_paths.omarchyBin,
                                            {QStringLiteral("default"), QStringLiteral("dictation"), val});
                    const QString launcher =
                        omarchyToolBin(m_paths, QStringLiteral("omarchy-launch-floating-terminal-with-presentation"));
                    s.terminalFallbackCommand = QStringLiteral("%1 %2").arg(
                        shellQuote(launcher), shellQuote(QStringLiteral("omarchy default dictation ") + val));
                    plan.steps.append(s);
                }
            } else if (role == QLatin1String("agent")) {
                const QString val = normalizeSlug(targetVal);
                if (!val.isEmpty() && val != QLatin1String("none")) {
                    ActionStep s = makeStep(item, action, QStringLiteral("default-agent"),
                                            QStringLiteral("Set default coding agent to %1").arg(val),
                                            QStringLiteral("Select default coding agent without opening a session"),
                                            m_paths.omarchyBin,
                                            {QStringLiteral("default"), QStringLiteral("agent"),
                                             QStringLiteral("--select"), val});
                    plan.steps.append(s);
                }
            } else if (role == QLatin1String("icons")) {
                const QString slug = normalizeSlug(targetVal);
                if (!slug.isEmpty()) {
                    plan.steps.append(makeStep(item, action, QStringLiteral("default-icons"),
                                               QStringLiteral("Set icon theme to %1").arg(slug),
                                               QStringLiteral("Apply Omarchy icon set"), m_paths.omarchyBin,
                                               {QStringLiteral("icons"), QStringLiteral("set"), slug}));
                }
            } else if (role == QLatin1String("font")) {
                if (!targetVal.isEmpty()) {
                    plan.steps.append(makeStep(item, action, QStringLiteral("default-font"),
                                               QStringLiteral("Set monospace font to %1").arg(targetVal),
                                               QStringLiteral("Apply Omarchy system monospace font"),
                                               m_paths.omarchyBin,
                                               {QStringLiteral("font"), QStringLiteral("set"), targetVal}));
                }
            } else if (role == QLatin1String("theme")) {
                const QString slug = normalizeSlug(targetVal);
                if (!slug.isEmpty()) {
                    plan.steps.append(makeStep(item, action, QStringLiteral("default-theme"),
                                               QStringLiteral("Apply theme %1").arg(slug),
                                               QStringLiteral("Switch active Omarchy theme"), m_paths.omarchyBin,
                                               {QStringLiteral("theme"), QStringLiteral("set"), slug}));
                }
            } else if (role == QLatin1String("internal-monitor-scale") || role == QLatin1String("display")) {
                QString scale = targetVal;
                if (scale.endsWith(QLatin1Char('x'), Qt::CaseInsensitive))
                    scale.chop(1);
                if (scale.isEmpty() && !item.reinstall.commands.isEmpty()) {
                    static const QRegularExpression scaleRe(QStringLiteral("scaling\\s+([0-9.]+)"));
                    const auto m = scaleRe.match(item.reinstall.commands.constFirst());
                    if (m.hasMatch())
                        scale = m.captured(1);
                }
                if (!scale.isEmpty() && isValidSafeToken(scale)) {
                    plan.steps.append(makeStep(
                        item, action, QStringLiteral("default-monitor-scale"),
                        QStringLiteral("Set internal monitor scale to %1").arg(scale),
                        QStringLiteral("Apply Hyprland monitor scaling"), m_paths.omarchyBin,
                        {QStringLiteral("hyprland"), QStringLiteral("monitor"), QStringLiteral("scaling"), scale}));
                } else {
                    plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                                     QStringLiteral("Configure monitor scaling manually")));
                }
            } else {
                plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                                 QStringLiteral("Unknown default role '%1'").arg(role)));
            }
            finalizePlanStats(plan);
            return plan;
        }

        // Uninstall / Revert default to STOCK_DEFAULTS
        if (role == QLatin1String("browser")) {
            plan.steps.append(makeStep(item, ActionKind::Uninstall, QStringLiteral("revert-browser"),
                                       QStringLiteral("Revert default browser to Chrome"),
                                       QStringLiteral("Restore stock Omarchy browser default"), m_paths.omarchyBin,
                                       {QStringLiteral("default"), QStringLiteral("browser"), QStringLiteral("chrome")}));
        } else if (role == QLatin1String("terminal")) {
            plan.steps.append(makeStep(item, ActionKind::Uninstall, QStringLiteral("revert-terminal"),
                                       QStringLiteral("Revert default terminal to foot"),
                                       QStringLiteral("Restore stock Omarchy terminal default"), m_paths.omarchyBin,
                                       {QStringLiteral("default"), QStringLiteral("terminal"), QStringLiteral("foot")}));
        } else if (role == QLatin1String("editor")) {
            plan.steps.append(makeStep(item, ActionKind::Uninstall, QStringLiteral("revert-editor"),
                                       QStringLiteral("Revert default editor to Plain"),
                                       QStringLiteral("Restore stock Omarchy editor default"), m_paths.omarchyBin,
                                       {QStringLiteral("default"), QStringLiteral("editor"), QStringLiteral("plain")}));
        } else if (role == QLatin1String("dictation")) {
            const QString dictFile = m_paths.homeDir + QStringLiteral("/.config/omarchy/defaults/dictation");
            ActionStep s = makeStep(item, ActionKind::Uninstall, QStringLiteral("revert-dictation"),
                                    QStringLiteral("Revert default dictation to Monologue"),
                                    QStringLiteral("Restore stock Omarchy dictation backend"), m_paths.omarchyBin,
                                    {QStringLiteral("default"), QStringLiteral("dictation"), QStringLiteral("monologue")});
            s.backupPaths = {dictFile};
            plan.steps.append(s);
        } else if (role == QLatin1String("agent")) {
            const QString agentFile = m_paths.homeDir + QStringLiteral("/.config/omarchy/defaults/agent");
            const QString modelFile = m_paths.homeDir + QStringLiteral("/.config/omarchy/defaults/local-model");
            ActionStep s = makeStep(item, ActionKind::Uninstall, QStringLiteral("revert-agent"),
                                    QStringLiteral("Clear default coding agent"),
                                    QStringLiteral("Backup and remove custom default agent preference"),
                                    QStringLiteral("/usr/bin/rm"), {QStringLiteral("-f"), QStringLiteral("--"), agentFile, modelFile});
            s.isDestructive = true;
            s.backupPaths = {agentFile, modelFile};
            plan.steps.append(s);
        } else if (role == QLatin1String("icons")) {
            const QString stockIcons =
                QFileInfo::exists(m_paths.omarchyShareDir + QStringLiteral("/icons/omarchy"))
                    ? QStringLiteral("omarchy")
                    : QStringLiteral("original");
            plan.steps.append(makeStep(item, ActionKind::Uninstall, QStringLiteral("revert-icons"),
                                       QStringLiteral("Revert app icons to stock (%1)").arg(stockIcons),
                                       QStringLiteral("Restore stock Omarchy icon theme"), m_paths.omarchyBin,
                                       {QStringLiteral("icons"), QStringLiteral("set"), stockIcons}));
        } else if (role == QLatin1String("font")) {
            plan.steps.append(makeStep(item, ActionKind::Uninstall, QStringLiteral("revert-font"),
                                       QStringLiteral("Revert font to JetBrainsMono Nerd Font"),
                                       QStringLiteral("Restore stock Omarchy monospace font"), m_paths.omarchyBin,
                                       {QStringLiteral("font"), QStringLiteral("set"),
                                        QStringLiteral("JetBrainsMono Nerd Font")}));
        } else if (role == QLatin1String("theme")) {
            plan.steps.append(makeStep(item, ActionKind::Uninstall, QStringLiteral("revert-theme"),
                                       QStringLiteral("Revert active theme to tokyo-night"),
                                       QStringLiteral("Restore stock Omarchy theme"), m_paths.omarchyBin,
                                       {QStringLiteral("theme"), QStringLiteral("set"), QStringLiteral("tokyo-night")}));
        } else if (role == QLatin1String("internal-monitor-scale") || role == QLatin1String("display")) {
            const QString togglePath =
                m_paths.homeDir + QStringLiteral("/.local/state/omarchy/toggles/hypr/internal-monitor-scale");
            ActionStep s = makeStep(item, ActionKind::Uninstall, QStringLiteral("revert-monitor-scale"),
                                    QStringLiteral("Remove internal monitor scale override"),
                                    QStringLiteral("Backup and remove custom monitor scaling toggle"),
                                    QStringLiteral("/usr/bin/rm"), {QStringLiteral("-f"), QStringLiteral("--"), togglePath});
            s.isDestructive = true;
            s.backupPaths = {togglePath};
            plan.steps.append(s);
            plan.steps.append(makeStep(item, ActionKind::Uninstall, QStringLiteral("reload-hyprland"),
                                       QStringLiteral("Reload Hyprland configuration"),
                                       QStringLiteral("Apply monitor scaling reset"), m_paths.hyprctlBin,
                                       {QStringLiteral("reload")}));
        } else {
            plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                             QStringLiteral("Revert default '%1' manually").arg(role)));
        }
        finalizePlanStats(plan);
        return plan;
    }

    // =========================================================================
    // 3. PLUGINS
    // =========================================================================
    if (cat == QLatin1String("plugins") || item.id.startsWith(QLatin1String("plugin:"))) {
        const QString pluginId = extractPluginId(item);
        if (!isValidPluginId(pluginId)) {
            appendUnique(plan.warnings, QStringLiteral("Invalid plugin identifier: %1").arg(pluginId));
            plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                             QStringLiteral("Refusing unsafe plugin identifier")));
            finalizePlanStats(plan);
            return plan;
        }
        const QString pluginDir = m_paths.homeDir + QStringLiteral("/.config/omarchy/plugins/") + pluginId;

        if (action == ActionKind::Install || action == ActionKind::RestoreStock) {
            if (item.source.type == QLatin1String("git-plugin") || item.subcategory == QLatin1String("git-plugin")) {
                if (!isSafeGitUrl(item.source.url)) {
                    const QString msg = QStringLiteral("Blocked unsafe git URL for plugin '%1': %2")
                                            .arg(pluginId, item.source.url);
                    appendUnique(plan.warnings, msg);
                    plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name, msg));
                } else {
                    QStringList args{QStringLiteral("plugin"), QStringLiteral("add"), item.source.url,
                                     QStringLiteral("--yes")};
                    if (item.active)
                        args << QStringLiteral("--enable");
                    plan.steps.append(makeStep(item, action, QStringLiteral("plugin-add"),
                                               QStringLiteral("Install plugin %1").arg(pluginId),
                                               QStringLiteral("Install shell plugin via omarchy plugin add"),
                                               m_paths.omarchyBin, args));
                }
            } else if (item.source.type == QLatin1String("git-plugin-suite")) {
                if (!isSafeGitUrl(item.source.url)) {
                    const QString msg = QStringLiteral("Blocked unsafe git URL for plugin suite '%1'").arg(pluginId);
                    appendUnique(plan.warnings, msg);
                    plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name, msg));
                } else {
                    const QString repoName = QFileInfo(item.source.url).completeBaseName();
                    const QString cloneTarget =
                        m_paths.homeDir + QStringLiteral("/Projects/")
                        + (isValidPluginId(repoName) ? repoName : pluginId);
                    const QString urlCheckBin = omarchyToolBin(m_paths, QStringLiteral("omarchy-git-url-check"));
                    plan.steps.append(makeStep(item, action, QStringLiteral("plugin-url-check"),
                                               QStringLiteral("Verify git URL for %1").arg(pluginId),
                                               QStringLiteral("Validate remote URL before cloning"), urlCheckBin,
                                               {item.source.url}));
                    plan.steps.append(makeStep(item, action, QStringLiteral("plugin-suite-clone"),
                                               QStringLiteral("Clone plugin suite for %1").arg(pluginId),
                                               QStringLiteral("Clone multi-plugin repository"), m_paths.gitBin,
                                               {QStringLiteral("clone"), QStringLiteral("--"), item.source.url,
                                                cloneTarget}));
                    appendUnique(plan.warnings,
                                 QStringLiteral("Plugin '%1' belongs to a multi-plugin suite; link/enable individual plugins after cloning.")
                                     .arg(pluginId));
                }
            } else if (item.source.type == QLatin1String("cloned-stock-plugin")
                       || item.subcategory == QLatin1String("cloned-stock-plugin")) {
                if (const auto payloadStep = buildPayloadApplyStep(item, action, contextDoc, m_paths, plan.warnings)) {
                    plan.steps.append(*payloadStep);
                    if (item.active) {
                        plan.steps.append(makeStep(item, action, QStringLiteral("plugin-enable"),
                                                   QStringLiteral("Enable plugin %1").arg(pluginId),
                                                   QStringLiteral("Enable restored plugin in Omarchy shell"),
                                                   m_paths.omarchyBin,
                                                   {QStringLiteral("plugin"), QStringLiteral("enable"), pluginId}));
                    }
                } else {
                    QString baseId = item.details.value(QStringLiteral("clonedFrom")).toString();
                    if (baseId.isEmpty() && !item.reinstall.commands.isEmpty()) {
                        static const QRegularExpression cloneRe(QStringLiteral("plugin\\s+clone\\s+([A-Za-z0-9._-]+)"));
                        const auto m = cloneRe.match(item.reinstall.commands.constFirst());
                        if (m.hasMatch())
                            baseId = m.captured(1);
                    }
                    if (baseId.isEmpty())
                        baseId = QStringLiteral("omarchy.") + pluginId.section(QLatin1Char('.'), -1);

                    if (isValidPluginId(baseId)) {
                        plan.steps.append(makeStep(item, action, QStringLiteral("plugin-clone"),
                                                   QStringLiteral("Clone stock plugin %1").arg(baseId),
                                                   QStringLiteral("Create editable local clone of built-in plugin"),
                                                   m_paths.omarchyBin,
                                                   {QStringLiteral("plugin"), QStringLiteral("clone"), baseId}));
                        appendUnique(plan.warnings,
                                     QStringLiteral("Custom edits inside '%1' must be re-applied manually after cloning '%2'.")
                                         .arg(pluginId, baseId));
                    } else {
                        plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                                         QStringLiteral("Clone base plugin manually")));
                    }
                }
            } else if (item.source.type == QLatin1String("bundled-by-package")
                       || item.subcategory == QLatin1String("bundled-by-package")) {
                plan.steps.append(makeManualStep(
                    item, ActionKind::Manual, QStringLiteral("Bundled plugin: %1").arg(pluginId),
                    QStringLiteral("Plugin '%1' is bundled with its parent package; install the owning package.")
                        .arg(pluginId)));
            } else {
                if (const auto payloadStep = buildPayloadApplyStep(item, action, contextDoc, m_paths, plan.warnings)) {
                    plan.steps.append(*payloadStep);
                    if (item.active) {
                        plan.steps.append(makeStep(item, action, QStringLiteral("plugin-enable"),
                                                   QStringLiteral("Enable plugin %1").arg(pluginId),
                                                   QStringLiteral("Enable restored plugin in Omarchy shell"),
                                                   m_paths.omarchyBin,
                                                   {QStringLiteral("plugin"), QStringLiteral("enable"), pluginId}));
                    }
                } else {
                    plan.steps.append(makeManualStep(
                        item, ActionKind::Manual, QStringLiteral("Local plugin: %1").arg(pluginId),
                        QStringLiteral("Local plugin '%1' has no upstream git URL; copy %2 manually.")
                            .arg(pluginId, m_paths.tildePath(pluginDir))));
                }
            }
            finalizePlanStats(plan);
            return plan;
        }

        // Disable or Uninstall plugin
        const bool activeBar = isActiveBarHost(pluginId, item, live, m_paths);
        if (activeBar) {
            appendUnique(plan.warnings,
                         QStringLiteral("'%1' is the active shell bar host; restoring Omarchy default bar first.")
                             .arg(pluginId));
            ActionStep revertBar = makeStep(item, action, QStringLiteral("bar-defaults"),
                                            QStringLiteral("Restore default Omarchy bar"),
                                            QStringLiteral("Safely revert active bar host before modifying plugin"),
                                            m_paths.omarchyBin,
                                            {QStringLiteral("bar"), QStringLiteral("defaults")});
            revertBar.id = QStringLiteral("safety:bar-defaults");
            plan.steps.append(revertBar);
        }

        if (action == ActionKind::Disable) {
            plan.steps.append(makeStep(item, ActionKind::Disable, QStringLiteral("plugin-disable"),
                                       QStringLiteral("Disable plugin %1").arg(pluginId),
                                       QStringLiteral("Non-destructively disable plugin in Omarchy shell"),
                                       m_paths.omarchyBin,
                                       {QStringLiteral("plugin"), QStringLiteral("disable"), pluginId}));
            finalizePlanStats(plan);
            return plan;
        }

        // Full Uninstall (Tier 2)
        if (item.source.type == QLatin1String("bundled-by-package")) {
            appendUnique(plan.warnings,
                         QStringLiteral("'%1' is bundled by a package and may be recreated on package updates.")
                             .arg(pluginId));
        }

        ActionStep rmStep = makeStep(item, ActionKind::Uninstall, QStringLiteral("plugin-remove"),
                                     QStringLiteral("Remove plugin %1").arg(pluginId),
                                     QStringLiteral("Backup and remove shell plugin via omarchy plugin remove"),
                                     m_paths.omarchyBin,
                                     {QStringLiteral("plugin"), QStringLiteral("remove"), pluginId,
                                      QStringLiteral("--yes")});
        rmStep.isDestructive = true;
        rmStep.backupPaths = {pluginDir};
        plan.steps.append(rmStep);
        finalizePlanStats(plan);
        return plan;
    }

    // =========================================================================
    // 4. THEMES
    // =========================================================================
    if (cat == QLatin1String("themes") || item.id.startsWith(QLatin1String("theme:"))) {
        const QString slug = extractThemeSlug(item);
        if (!isValidThemeSlug(slug)) {
            appendUnique(plan.warnings, QStringLiteral("Invalid theme slug: %1").arg(slug));
            plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                             QStringLiteral("Refusing unsafe theme identifier")));
            finalizePlanStats(plan);
            return plan;
        }
        const QString themeDir = m_paths.homeDir + QStringLiteral("/.config/omarchy/themes/") + slug;

        if (action == ActionKind::Install || action == ActionKind::RestoreStock) {
            if (!item.source.url.isEmpty()
                && (item.source.type == QLatin1String("git-theme") || item.subcategory == QLatin1String("git-theme"))) {
                if (!isSafeGitUrl(item.source.url)) {
                    const QString msg =
                        QStringLiteral("Blocked unsafe git URL for theme '%1': %2").arg(slug, item.source.url);
                    appendUnique(plan.warnings, msg);
                    plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name, msg));
                } else {
                    // Validate URL and git clone directly so non-active themes do NOT switch the active theme.
                    const QString urlCheckBin = omarchyToolBin(m_paths, QStringLiteral("omarchy-git-url-check"));
                    plan.steps.append(makeStep(item, action, QStringLiteral("theme-url-check"),
                                               QStringLiteral("Validate git URL for theme %1").arg(slug),
                                               QStringLiteral("Check theme git URL via omarchy-git-url-check"),
                                               urlCheckBin, {item.source.url}));
                    plan.steps.append(makeStep(
                        item, action, QStringLiteral("theme-clone"),
                        QStringLiteral("Clone theme %1").arg(slug),
                        QStringLiteral("Clone theme repository without switching active theme"), m_paths.gitBin,
                        {QStringLiteral("clone"), QStringLiteral("--"), item.source.url, themeDir}));
                    const bool shouldActivate =
                        item.active
                        && (item.manifestStatus.isEmpty() || item.manifestStatus == QLatin1String("active"))
                        && (item.checkInstalled.expected.isEmpty()
                            || item.checkInstalled.expected == QLatin1String("active"));
                    if (shouldActivate) {
                        plan.steps.append(makeStep(item, action, QStringLiteral("theme-set"),
                                                   QStringLiteral("Activate theme %1").arg(slug),
                                                   QStringLiteral("Apply active theme via omarchy theme set"),
                                                   m_paths.omarchyBin,
                                                   {QStringLiteral("theme"), QStringLiteral("set"), slug}));
                    }
                }
            } else if (item.source.type == QLatin1String("theme-edition")
                       || item.subcategory == QLatin1String("theme-edition")) {
                const QString scriptRaw = !item.reinstall.commands.isEmpty() ? item.reinstall.commands.constFirst().trimmed()
                                                                             : QString{};
                const QString expandedScript = QDir::cleanPath(m_paths.expandHome(scriptRaw));
                const QString themesRoot = QDir::cleanPath(m_paths.homeDir + QStringLiteral("/.config/omarchy/themes"));
                if (!scriptRaw.isEmpty() && !scriptRaw.startsWith(QLatin1Char('#'))
                    && isPathWithin(expandedScript, themesRoot) && !expandedScript.contains(QLatin1String(".."))) {
                    appendUnique(plan.warnings,
                                 QStringLiteral("Theme edition '%1' runs an external extras script (%2); confirm before running.")
                                     .arg(slug, m_paths.tildePath(expandedScript)));
                    ActionStep s = makeStep(item, action, QStringLiteral("theme-edition"),
                                            QStringLiteral("Run theme edition installer for %1").arg(slug),
                                            QStringLiteral("Execute theme extras installer script"),
                                            QStringLiteral("/usr/bin/bash"), {expandedScript});
                    s.isDestructive = true;
                    plan.steps.append(s);
                } else {
                    plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                                     QStringLiteral("Install theme edition '%1' manually").arg(slug)));
                }
            } else {
                if (const auto payloadStep = buildPayloadApplyStep(item, action, contextDoc, m_paths, plan.warnings)) {
                    plan.steps.append(*payloadStep);
                    const bool shouldActivate =
                        item.active
                        && (item.manifestStatus.isEmpty() || item.manifestStatus == QLatin1String("active"))
                        && (item.checkInstalled.expected.isEmpty()
                            || item.checkInstalled.expected == QLatin1String("active"));
                    if (shouldActivate) {
                        plan.steps.append(makeStep(item, action, QStringLiteral("theme-set"),
                                                   QStringLiteral("Activate theme %1").arg(slug),
                                                   QStringLiteral("Apply active theme via omarchy theme set"),
                                                   m_paths.omarchyBin,
                                                   {QStringLiteral("theme"), QStringLiteral("set"), slug}));
                    }
                } else {
                    plan.steps.append(makeManualStep(
                        item, ActionKind::Manual, QStringLiteral("Local theme: %1").arg(slug),
                        QStringLiteral("Local theme/overlay '%1' has no upstream git URL; copy %2 manually.")
                            .arg(slug, m_paths.tildePath(themeDir))));
                }
            }
            finalizePlanStats(plan);
            return plan;
        }

        // Uninstall theme
        const QString stockThemeDir = m_paths.omarchyShareDir + QStringLiteral("/themes/") + slug;
        if (QFileInfo::exists(stockThemeDir) && !QFileInfo::exists(themeDir)) {
            const QString msg = QStringLiteral("Refusing to remove stock Omarchy theme '%1' under /usr/share/omarchy/.")
                                    .arg(slug);
            appendUnique(plan.warnings, msg);
            plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name, msg));
            finalizePlanStats(plan);
            return plan;
        }

        if (isActiveTheme(slug, item, live, m_paths)) {
            appendUnique(plan.warnings,
                         QStringLiteral("'%1' is the active theme; switching to tokyo-night before removal.")
                             .arg(slug));
            ActionStep resetTheme = makeStep(item, ActionKind::Uninstall, QStringLiteral("theme-reset-tokyo"),
                                             QStringLiteral("Switch active theme to tokyo-night"),
                                             QStringLiteral("Restore stock theme before deleting active theme"),
                                             m_paths.omarchyBin,
                                             {QStringLiteral("theme"), QStringLiteral("set"),
                                              QStringLiteral("tokyo-night")});
            resetTheme.id = QStringLiteral("safety:theme-set-tokyo-night");
            plan.steps.append(resetTheme);
        }

        ActionStep rmStep = makeStep(item, ActionKind::Uninstall, QStringLiteral("theme-remove"),
                                     QStringLiteral("Remove theme %1").arg(slug),
                                     QStringLiteral("Backup and remove user theme via omarchy theme remove"),
                                     m_paths.omarchyBin,
                                     {QStringLiteral("theme"), QStringLiteral("remove"), slug});
        rmStep.isDestructive = true;
        rmStep.backupPaths = {themeDir};
        plan.steps.append(rmStep);
        finalizePlanStats(plan);
        return plan;
    }

    // =========================================================================
    // 5. HOOKS
    // =========================================================================
    if (cat == QLatin1String("hooks") || item.id.startsWith(QLatin1String("hook:"))) {
        const QString rel = extractHookRelPath(item, m_paths);
        if (!isSafeRelativePath(rel)) {
            appendUnique(plan.warnings, QStringLiteral("Unsafe hook relative path: %1").arg(rel));
            plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                             QStringLiteral("Invalid hook path")));
            finalizePlanStats(plan);
            return plan;
        }
        if (stockHooks().contains(rel)) {
            const QString msg = QStringLiteral("Refusing to modify or remove stock Omarchy hook: %1").arg(rel);
            appendUnique(plan.warnings, msg);
            plan.steps.append(makeManualStep(item, ActionKind::Manual,
                                             QStringLiteral("Protected stock hook: %1").arg(rel), msg));
            finalizePlanStats(plan);
            return plan;
        }

        const QString hookPath = QDir::cleanPath(m_paths.homeDir + QStringLiteral("/.config/omarchy/hooks/") + rel);
        if (action == ActionKind::Install || action == ActionKind::RestoreStock) {
            QString hookType = rel.section(QLatin1Char('/'), 0, 0);
            if (hookType.endsWith(QLatin1String(".d")))
                hookType.chop(2);
            if (const auto payloadStep = buildPayloadApplyStep(item, action, contextDoc, m_paths, plan.warnings)) {
                plan.steps.append(*payloadStep);
            } else if (QFileInfo::exists(hookPath) && isValidSafeToken(hookType)) {
                plan.steps.append(makeStep(item, action, QStringLiteral("hook-install"),
                                           QStringLiteral("Install hook %1").arg(rel),
                                           QStringLiteral("Register hook script with omarchy hook install"),
                                           m_paths.omarchyBin,
                                           {QStringLiteral("hook"), QStringLiteral("install"), hookType, hookPath}));
            } else {
                plan.steps.append(makeManualStep(
                    item, ActionKind::Manual, QStringLiteral("Copy hook script: %1").arg(rel),
                    QStringLiteral("Hook script source is not present locally; copy it and run `omarchy hook install %1 <script>`.")
                        .arg(hookType)));
            }
            finalizePlanStats(plan);
            return plan;
        }

        // Uninstall hook
        QString pkgOwner;
        if (isOwnedByPacman(hookPath, m_paths, &pkgOwner)) {
            const QString msg = QStringLiteral("Refusing to delete pacman-owned hook '%1' (%2).").arg(hookPath, pkgOwner);
            appendUnique(plan.warnings, msg);
            plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name, msg));
            finalizePlanStats(plan);
            return plan;
        }

        ActionStep rmStep = makeStep(item, ActionKind::Uninstall, QStringLiteral("hook-remove"),
                                     QStringLiteral("Remove custom hook %1").arg(rel),
                                     QStringLiteral("Backup and remove custom hook script"),
                                     QStringLiteral("/usr/bin/rm"), {QStringLiteral("-f"), QStringLiteral("--"), hookPath});
        rmStep.isDestructive = true;
        rmStep.backupPaths = {hookPath};
        plan.steps.append(rmStep);
        finalizePlanStats(plan);
        return plan;
    }

    // =========================================================================
    // 6. CONFIGS
    // =========================================================================
    if (cat == QLatin1String("configs") || item.id.startsWith(QLatin1String("config:"))) {
        if (action == ActionKind::Install || action == ActionKind::RestoreStock) {
            if (const auto payloadStep = buildPayloadApplyStep(item, action, contextDoc, m_paths, plan.warnings)) {
                plan.steps.append(*payloadStep);
                const QString configRoot = QDir::cleanPath(m_paths.homeDir + QStringLiteral("/.config"));
                const QString firstTarget = payloadStep->payloadWrites.first().targetPath;
                if (isPathWithin(firstTarget, configRoot)) {
                    const QString rel = firstTarget.mid(configRoot.size() + 1);
                    if (rel.startsWith(QLatin1String("hypr/"))) {
                        plan.steps.append(makeStep(item, action, QStringLiteral("hypr-reload"),
                                                   QStringLiteral("Reload Hyprland configuration"),
                                                   QStringLiteral("Apply updated Hyprland config"),
                                                   m_paths.hyprctlBin, {QStringLiteral("reload")}));
                    } else if (rel.startsWith(QLatin1String("foot/")) || rel.startsWith(QLatin1String("ghostty/"))
                               || rel.startsWith(QLatin1String("alacritty/"))
                               || rel.startsWith(QLatin1String("kitty/"))) {
                        plan.steps.append(makeStep(item, action, QStringLiteral("restart-terminal"),
                                                   QStringLiteral("Reload terminal configuration"),
                                                   QStringLiteral("Apply updated terminal config"),
                                                   m_paths.omarchyBin,
                                                   {QStringLiteral("restart"), QStringLiteral("terminal")}));
                    } else if (rel.startsWith(QLatin1String("tmux/"))) {
                        plan.steps.append(makeStep(item, action, QStringLiteral("restart-tmux"),
                                                   QStringLiteral("Reload tmux configuration"),
                                                   QStringLiteral("Apply updated tmux config"), m_paths.omarchyBin,
                                                   {QStringLiteral("restart"), QStringLiteral("tmux")}));
                    }
                }
            } else {
                plan.steps.append(makeManualStep(
                    item, ActionKind::Manual, QStringLiteral("Review & apply config: %1").arg(item.name),
                    QStringLiteral("No embedded or bundled file payload available; inspect the diff and apply changes manually.")));
            }
            finalizePlanStats(plan);
            return plan;
        }

        // Uninstall / Revert config
        QString rawPath = !item.paths.isEmpty() ? item.paths.constFirst() : QString{};
        if (rawPath.isEmpty() && item.id.startsWith(QLatin1String("config:")))
            rawPath = QStringLiteral("~/.config/") + item.id.mid(7);

        if (rawPath.contains(QLatin1Char('*')) || rawPath.contains(QLatin1Char('?'))) {
            const QString msg = QStringLiteral("Wildcard config path '%1' requires manual cleanup.").arg(rawPath);
            appendUnique(plan.warnings, msg);
            plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name, msg));
            finalizePlanStats(plan);
            return plan;
        }

        const QString expanded = QDir::cleanPath(m_paths.expandHome(rawPath));
        if (isProtectedSystemPath(expanded, m_paths)) {
            const QString msg = QStringLiteral("Refusing to modify protected path: %1").arg(expanded);
            appendUnique(plan.warnings, msg);
            plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name, msg));
            finalizePlanStats(plan);
            return plan;
        }

        const QString configRoot = QDir::cleanPath(m_paths.homeDir + QStringLiteral("/.config"));
        const QString shellJsonPath = configRoot + QStringLiteral("/omarchy/shell.json");
        const QString bashrcPath = QDir::cleanPath(m_paths.homeDir + QStringLiteral("/.bashrc"));

        if (expanded == shellJsonPath || item.id == QLatin1String("config:omarchy/shell.json")) {
            ActionStep s = makeStep(item, ActionKind::Uninstall, QStringLiteral("refresh-shell"),
                                    QStringLiteral("Reset Omarchy shell config (shell.json)"),
                                    QStringLiteral("Backup shell.json and restore Omarchy shell defaults"),
                                    m_paths.omarchyBin, {QStringLiteral("refresh"), QStringLiteral("shell")});
            s.isDestructive = true;
            s.backupPaths = {shellJsonPath};
            plan.steps.append(s);
        } else if (expanded == bashrcPath || item.id == QLatin1String("config:bashrc/.bashrc")) {
            const QString stockBashrc = m_paths.omarchyShareDir + QStringLiteral("/default/bashrc");
            ActionStep s = makeStep(item, ActionKind::Uninstall, QStringLiteral("revert-bashrc"),
                                    QStringLiteral("Restore stock ~/.bashrc"),
                                    QStringLiteral("Backup ~/.bashrc and copy Omarchy default bashrc"),
                                    QStringLiteral("/usr/bin/cp"),
                                    {QStringLiteral("-f"), QStringLiteral("--"), stockBashrc, bashrcPath});
            s.isDestructive = true;
            s.backupPaths = {bashrcPath};
            plan.steps.append(s);
        } else if (isPathWithin(expanded, configRoot)) {
            const QString rel = expanded.mid(configRoot.size() + 1);
            if (!isSafeRelativePath(rel)) {
                appendUnique(plan.warnings, QStringLiteral("Unsafe relative config path: %1").arg(rel));
                plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                                 QStringLiteral("Unsafe config path")));
            } else {
                const QString stockCfg = m_paths.omarchyShareDir + QStringLiteral("/config/") + rel;
                const bool hasStock = QFileInfo::exists(stockCfg)
                                      || (!item.configDiff.stockPath.isEmpty()
                                          && isPathWithin(QDir::cleanPath(item.configDiff.stockPath),
                                                          m_paths.omarchyShareDir + QStringLiteral("/config")));
                if (hasStock) {
                    ActionStep s = makeStep(item, ActionKind::Uninstall, QStringLiteral("refresh-config"),
                                            QStringLiteral("Reset ~/.config/%1 to Omarchy default").arg(rel),
                                            QStringLiteral("Backup current config and refresh from stock template"),
                                            m_paths.omarchyBin,
                                            {QStringLiteral("refresh"), QStringLiteral("config"), rel});
                    s.isDestructive = true;
                    s.backupPaths = {expanded};
                    plan.steps.append(s);

                    if (rel.startsWith(QLatin1String("hypr/"))) {
                        plan.steps.append(makeStep(item, ActionKind::Uninstall, QStringLiteral("hypr-reload"),
                                                   QStringLiteral("Reload Hyprland configuration"),
                                                   QStringLiteral("Apply refreshed Hyprland config"),
                                                   m_paths.hyprctlBin, {QStringLiteral("reload")}));
                    } else if (rel.startsWith(QLatin1String("foot/")) || rel.startsWith(QLatin1String("ghostty/"))
                               || rel.startsWith(QLatin1String("alacritty/"))
                               || rel.startsWith(QLatin1String("kitty/"))) {
                        plan.steps.append(makeStep(item, ActionKind::Uninstall, QStringLiteral("restart-terminal"),
                                                   QStringLiteral("Reload terminal configuration"),
                                                   QStringLiteral("Apply refreshed terminal config"),
                                                   m_paths.omarchyBin,
                                                   {QStringLiteral("restart"), QStringLiteral("terminal")}));
                    } else if (rel.startsWith(QLatin1String("tmux/"))) {
                        plan.steps.append(makeStep(item, ActionKind::Uninstall, QStringLiteral("restart-tmux"),
                                                   QStringLiteral("Reload tmux configuration"),
                                                   QStringLiteral("Apply refreshed tmux config"), m_paths.omarchyBin,
                                                   {QStringLiteral("restart"), QStringLiteral("tmux")}));
                    }
                } else {
                    appendUnique(plan.warnings,
                                 QStringLiteral("No stock template exists for ~/.config/%1; backing up and removing user-added file.")
                                     .arg(rel));
                    ActionStep s = makeStep(item, ActionKind::Uninstall, QStringLiteral("remove-user-config"),
                                            QStringLiteral("Remove user-added config ~/.config/%1").arg(rel),
                                            QStringLiteral("Backup and remove non-stock config file"),
                                            QStringLiteral("/usr/bin/rm"),
                                            {QStringLiteral("-f"), QStringLiteral("--"), expanded});
                    s.isDestructive = true;
                    s.backupPaths = {expanded};
                    plan.steps.append(s);
                }
            }
        } else {
            plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                             QStringLiteral("Config outside ~/.config requires manual revert.")));
        }

        finalizePlanStats(plan);
        return plan;
    }

    // =========================================================================
    // 6b. USER SYSTEMD DROP-INS (~/.config/systemd/user/*.d/*.conf)
    // =========================================================================
    if (item.id.startsWith(QLatin1String("service-dropin:user/")) || item.subcategory == QLatin1String("user-dropin")) {
        const QString rel = item.id.startsWith(QLatin1String("service-dropin:user/"))
                                ? item.id.mid(20)
                                : item.name;
        if (!isSafeRelativePath(rel)) {
            appendUnique(plan.warnings, QStringLiteral("Unsafe systemd drop-in path: %1").arg(rel));
            plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                             QStringLiteral("Invalid systemd drop-in path")));
            finalizePlanStats(plan);
            return plan;
        }
        const QString dropPath = QDir::cleanPath(m_paths.homeDir + QStringLiteral("/.config/systemd/user/") + rel);
        if (action == ActionKind::Install || action == ActionKind::RestoreStock) {
            if (const auto payloadStep = buildPayloadApplyStep(item, action, contextDoc, m_paths, plan.warnings)) {
                plan.steps.append(*payloadStep);
                plan.steps.append(makeStep(item, action, QStringLiteral("user-daemon-reload"),
                                           QStringLiteral("Reload systemd user daemon"),
                                           QStringLiteral("Apply new systemd user drop-in"), m_paths.systemctlBin,
                                           {QStringLiteral("--user"), QStringLiteral("daemon-reload")}));
            } else {
                plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                                 QStringLiteral("No drop-in content available; create %1 manually.")
                                                     .arg(m_paths.tildePath(dropPath))));
            }
            finalizePlanStats(plan);
            return plan;
        }

        ActionStep rmStep = makeStep(item, ActionKind::Uninstall, QStringLiteral("remove-user-dropin"),
                                     QStringLiteral("Remove user drop-in %1").arg(rel),
                                     QStringLiteral("Backup and remove custom systemd user drop-in"),
                                     QStringLiteral("/usr/bin/rm"),
                                     {QStringLiteral("-f"), QStringLiteral("--"), dropPath});
        rmStep.isDestructive = true;
        rmStep.backupPaths = {dropPath};
        plan.steps.append(rmStep);
        plan.steps.append(makeStep(item, ActionKind::Uninstall, QStringLiteral("user-daemon-reload"),
                                   QStringLiteral("Reload systemd user daemon"),
                                   QStringLiteral("Refresh systemd user configuration"), m_paths.systemctlBin,
                                   {QStringLiteral("--user"), QStringLiteral("daemon-reload")}));
        finalizePlanStats(plan);
        return plan;
    }

    // =========================================================================
    // 6c. USER FONTS (~/.local/share/fonts)
    // =========================================================================
    if (cat == QLatin1String("fonts") || item.id.startsWith(QLatin1String("font:"))) {
        const QString fontsRoot = QDir::cleanPath(m_paths.homeDir + QStringLiteral("/.local/share/fonts"));
        if (action == ActionKind::Install || action == ActionKind::RestoreStock) {
            if (const auto payloadStep = buildPayloadApplyStep(item, action, contextDoc, m_paths, plan.warnings)) {
                plan.steps.append(*payloadStep);
                plan.steps.append(makeStep(item, action, QStringLiteral("fc-cache"),
                                           QStringLiteral("Refresh user font cache"),
                                           QStringLiteral("Run fc-cache -f to register installed fonts"),
                                           QStringLiteral("/usr/bin/fc-cache"), {QStringLiteral("-f")}));
            } else {
                plan.steps.append(makeManualStep(item, ActionKind::Manual,
                                                 QStringLiteral("Install font: %1").arg(item.name),
                                                 QStringLiteral("Font files are not bundled; copy font files into ~/.local/share/fonts and run fc-cache -f.")));
            }
            finalizePlanStats(plan);
            return plan;
        }

        const QString rawPath = !item.paths.isEmpty() ? item.paths.constFirst() : QString{};
        const QString expanded = QDir::cleanPath(m_paths.expandHome(rawPath));
        if (expanded.isEmpty() || expanded == fontsRoot || !isPathWithin(expanded, fontsRoot)
            || isProtectedSystemPath(expanded, m_paths)) {
            const QString msg = QStringLiteral("Refusing to remove unsafe font path: %1").arg(expanded);
            appendUnique(plan.warnings, msg);
            plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name, msg));
            finalizePlanStats(plan);
            return plan;
        }
        const bool isDir = QFileInfo(expanded).isDir() || item.checkInstalled.expected == QLatin1String("directory");
        ActionStep rmStep = makeStep(item, ActionKind::Uninstall, QStringLiteral("remove-user-font"),
                                     QStringLiteral("Remove user font %1").arg(item.name),
                                     QStringLiteral("Backup and remove custom user font(s)"),
                                     QStringLiteral("/usr/bin/rm"),
                                     {isDir ? QStringLiteral("-rf") : QStringLiteral("-f"), QStringLiteral("--"),
                                      expanded});
        rmStep.isDestructive = true;
        rmStep.backupPaths = {expanded};
        plan.steps.append(rmStep);
        plan.steps.append(makeStep(item, ActionKind::Uninstall, QStringLiteral("fc-cache"),
                                   QStringLiteral("Refresh user font cache"),
                                   QStringLiteral("Update fontconfig cache after removing font"),
                                   QStringLiteral("/usr/bin/fc-cache"), {QStringLiteral("-f")}));
        finalizePlanStats(plan);
        return plan;
    }

    // =========================================================================
    // 7. SERVICES
    // =========================================================================
    if (cat == QLatin1String("services") || item.id.startsWith(QLatin1String("service:"))) {
        const bool isSystem = (item.subcategory == QLatin1String("system")
                               || item.source.type == QLatin1String("systemd-system")
                               || item.id.startsWith(QLatin1String("service:system/")));
        QString unit = item.name.trimmed();
        if (item.id.startsWith(QLatin1String("service:user/")))
            unit = item.id.mid(13);
        else if (item.id.startsWith(QLatin1String("service:system/")))
            unit = item.id.mid(15);

        if (!isValidUnitName(unit)) {
            appendUnique(plan.warnings, QStringLiteral("Invalid systemd unit name: %1").arg(unit));
            plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                             QStringLiteral("Invalid systemd unit identifier")));
            finalizePlanStats(plan);
            return plan;
        }

        const QSet<QString> stockUnits =
            isSystem ? readStockUnitsFromScript(
                           m_paths.omarchyShareDir + QStringLiteral("/install/config/enable-services.sh"),
                           baseStockSystemUnits())
                     : readStockUnitsFromScript(
                           m_paths.omarchyShareDir + QStringLiteral("/install/user/first-run/enable-user-units.sh"),
                           baseStockUserUnits());

        if (stockUnits.contains(unit) && (action == ActionKind::Uninstall || action == ActionKind::Disable)) {
            const QString msg = QStringLiteral("Refusing to disable or remove stock Omarchy/Arch unit: %1").arg(unit);
            appendUnique(plan.warnings, msg);
            plan.steps.append(makeManualStep(item, ActionKind::Manual,
                                             QStringLiteral("Protected stock unit: %1").arg(unit), msg));
            finalizePlanStats(plan);
            return plan;
        }

        const QString customUserUnitPath =
            QDir::cleanPath(m_paths.homeDir + QStringLiteral("/.config/systemd/user/") + unit);

        if (action == ActionKind::Install || action == ActionKind::RestoreStock) {
            // If manifest specifies a custom unit path that isn't present on disk yet, install its
            // payload automatically if available (strictly under $HOME); otherwise stay manual.
            bool wroteUserUnit = false;
            if (!item.paths.isEmpty()) {
                const QString declaredPath = QDir::cleanPath(m_paths.expandHome(item.paths.constFirst()));
                const bool isCustomLocation =
                    declaredPath.startsWith(m_paths.homeDir + QStringLiteral("/.config/systemd/"))
                    || declaredPath.startsWith(QStringLiteral("/etc/systemd/"));
                if (isCustomLocation && !QFileInfo::exists(declaredPath)) {
                    if (!isSystem) {
                        if (const auto payloadStep =
                                buildPayloadApplyStep(item, action, contextDoc, m_paths, plan.warnings)) {
                            plan.steps.append(*payloadStep);
                            plan.steps.append(makeStep(item, action, QStringLiteral("user-daemon-reload"),
                                                       QStringLiteral("Reload systemd user daemon"),
                                                       QStringLiteral("Load newly installed custom user unit"),
                                                       m_paths.systemctlBin,
                                                       {QStringLiteral("--user"), QStringLiteral("daemon-reload")}));
                            wroteUserUnit = true;
                        }
                    }
                    if (!wroteUserUnit) {
                        const QString msg =
                            QStringLiteral("Custom unit file %1 does not exist locally; install unit file before enabling.")
                                .arg(m_paths.tildePath(declaredPath));
                        appendUnique(plan.warnings, msg);
                        plan.steps.append(makeManualStep(item, ActionKind::Manual,
                                                         QStringLiteral("Install custom unit: %1").arg(unit), msg));
                        finalizePlanStats(plan);
                        return plan;
                    }
                }
            }

            if (isSystem) {
                ActionStep s = makeStep(
                    item, action, QStringLiteral("enable-system-unit"),
                    QStringLiteral("Enable & start system unit %1").arg(unit),
                    QStringLiteral("Enable and start systemd system unit"), m_paths.pkexecBin,
                    {m_paths.systemctlBin, QStringLiteral("enable"), QStringLiteral("--now"), QStringLiteral("--"),
                     unit});
                s.requiresElevation = true;
                s.polkitReason = QStringLiteral("Omakit: Enable system service %1").arg(unit);
                plan.steps.append(s);
            } else {
                plan.steps.append(makeStep(
                    item, action, QStringLiteral("enable-user-unit"),
                    QStringLiteral("Enable & start user unit %1").arg(unit),
                    QStringLiteral("Enable and start systemd user unit"), m_paths.systemctlBin,
                    {QStringLiteral("--user"), QStringLiteral("enable"), QStringLiteral("--now"), QStringLiteral("--"),
                     unit}));
            }
            finalizePlanStats(plan);
            return plan;
        }

        // Disable (Tier 1) or Uninstall (Tier 1 + optional custom user unit removal)
        if (isSystem) {
            ActionStep s = makeStep(
                item, action, QStringLiteral("disable-system-unit"),
                QStringLiteral("Disable & stop system unit %1").arg(unit),
                QStringLiteral("Disable and stop systemd system unit"), m_paths.pkexecBin,
                {m_paths.systemctlBin, QStringLiteral("disable"), QStringLiteral("--now"), QStringLiteral("--"), unit});
            s.requiresElevation = true;
            s.polkitReason = QStringLiteral("Omakit: Disable system service %1").arg(unit);
            plan.steps.append(s);
            if (action == ActionKind::Uninstall && !item.paths.isEmpty()
                && item.paths.constFirst().startsWith(QLatin1String("/etc/systemd/"))) {
                appendUnique(plan.warnings,
                             QStringLiteral("System unit '%1' will be disabled; removal of unit file under /etc/systemd/system/ is left manual.")
                                 .arg(unit));
            }
        } else {
            plan.steps.append(makeStep(
                item, action, QStringLiteral("disable-user-unit"),
                QStringLiteral("Disable & stop user unit %1").arg(unit),
                QStringLiteral("Disable and stop systemd user unit"), m_paths.systemctlBin,
                {QStringLiteral("--user"), QStringLiteral("disable"), QStringLiteral("--now"), QStringLiteral("--"),
                 unit}));

            if (action == ActionKind::Uninstall && QFileInfo::exists(customUserUnitPath)
                && !isOwnedByPacman(customUserUnitPath, m_paths)) {
                ActionStep rmUnit = makeStep(item, ActionKind::Uninstall, QStringLiteral("remove-user-unit"),
                                             QStringLiteral("Remove custom user unit file %1").arg(unit),
                                             QStringLiteral("Backup and remove custom systemd user unit"),
                                             QStringLiteral("/usr/bin/rm"),
                                             {QStringLiteral("-f"), QStringLiteral("--"), customUserUnitPath});
                rmUnit.isDestructive = true;
                rmUnit.backupPaths = {customUserUnitPath};
                plan.steps.append(rmUnit);

                plan.steps.append(makeStep(item, ActionKind::Uninstall, QStringLiteral("user-daemon-reload"),
                                           QStringLiteral("Reload systemd user daemon"),
                                           QStringLiteral("Refresh systemd user unit list"), m_paths.systemctlBin,
                                           {QStringLiteral("--user"), QStringLiteral("daemon-reload")}));
            }
        }
        finalizePlanStats(plan);
        return plan;
    }

    // =========================================================================
    // 8. WEBAPPS & DESKTOP LAUNCHERS
    // =========================================================================
    if (cat == QLatin1String("webapps") || item.id.startsWith(QLatin1String("desktop:"))) {
        const QString appsDir = QDir::cleanPath(m_paths.homeDir + QStringLiteral("/.local/share/applications"));
        QString desktopFile = item.id.startsWith(QLatin1String("desktop:")) ? item.id.mid(8) : QString{};
        if (desktopFile.isEmpty() && !item.paths.isEmpty())
            desktopFile = QFileInfo(item.paths.constFirst()).fileName();

        if (!isSafeRelativePath(desktopFile) || desktopFile.contains(QLatin1Char('/'))) {
            appendUnique(plan.warnings, QStringLiteral("Unsafe desktop launcher name: %1").arg(desktopFile));
            plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                             QStringLiteral("Refusing path-traversal desktop filename")));
            finalizePlanStats(plan);
            return plan;
        }

        const QString desktopPath = appsDir + QLatin1Char('/') + desktopFile;
        const QString appName = desktopFile.endsWith(QLatin1String(".desktop"))
                                    ? desktopFile.left(desktopFile.size() - 8)
                                    : item.name;

        if (action == ActionKind::Install || action == ActionKind::RestoreStock) {
            const QString url = item.details.value(QStringLiteral("url")).toString();
            const QString icon = item.details.value(QStringLiteral("icon")).toString();
            if ((item.subcategory == QLatin1String("webapp") || item.source.type == QLatin1String("webapp"))
                && !url.isEmpty() && !icon.isEmpty()) {
                plan.steps.append(makeStep(item, action, QStringLiteral("webapp-install"),
                                           QStringLiteral("Install web app %1").arg(appName),
                                           QStringLiteral("Create Omarchy web app launcher"), m_paths.omarchyBin,
                                           {QStringLiteral("webapp"), QStringLiteral("install"), appName, url, icon}));
            } else if (const auto payloadStep =
                           buildPayloadApplyStep(item, action, contextDoc, m_paths, plan.warnings)) {
                plan.steps.append(*payloadStep);
            } else {
                plan.steps.append(makeManualStep(
                    item, ActionKind::Manual, QStringLiteral("Recreate launcher: %1").arg(item.name),
                    QStringLiteral("Webapp/launcher metadata is incomplete; copy %1 or install via `omarchy webapp install`.")
                        .arg(m_paths.tildePath(desktopPath))));
            }
            finalizePlanStats(plan);
            return plan;
        }

        // Uninstall webapp / launcher
        QString pkgOwner;
        if (isOwnedByPacman(desktopPath, m_paths, &pkgOwner)) {
            const QString msg =
                QStringLiteral("Refusing to delete pacman-owned launcher '%1' (%2).").arg(desktopPath, pkgOwner);
            appendUnique(plan.warnings, msg);
            plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name, msg));
            finalizePlanStats(plan);
            return plan;
        }

        if (item.subcategory == QLatin1String("webapp") || item.source.type == QLatin1String("webapp")) {
            ActionStep s = makeStep(item, ActionKind::Uninstall, QStringLiteral("webapp-remove"),
                                    QStringLiteral("Remove web app %1").arg(appName),
                                    QStringLiteral("Backup .desktop file and remove Omarchy web app"),
                                    m_paths.omarchyBin,
                                    {QStringLiteral("webapp"), QStringLiteral("remove"), appName});
            s.extraEnv = QVariantMap{{QStringLiteral("OMARCHY_REMOVE_NOTIFY"), QStringLiteral("false")}};
            s.commandPreview = formatCommandPreview(s.program, s.arguments, s.extraEnv);
            s.isDestructive = true;
            s.backupPaths = {desktopPath};
            plan.steps.append(s);
        } else if (item.subcategory == QLatin1String("tui") || item.source.type == QLatin1String("tui")) {
            ActionStep s = makeStep(item, ActionKind::Uninstall, QStringLiteral("tui-remove"),
                                    QStringLiteral("Remove TUI launcher %1").arg(appName),
                                    QStringLiteral("Backup .desktop file and remove Omarchy TUI launcher"),
                                    m_paths.omarchyBin, {QStringLiteral("tui"), QStringLiteral("remove"), appName});
            s.extraEnv = QVariantMap{{QStringLiteral("OMARCHY_REMOVE_NOTIFY"), QStringLiteral("false")}};
            s.commandPreview = formatCommandPreview(s.program, s.arguments, s.extraEnv);
            s.isDestructive = true;
            s.backupPaths = {desktopPath};
            plan.steps.append(s);
        } else {
            ActionStep s = makeStep(item, ActionKind::Uninstall, QStringLiteral("desktop-remove"),
                                    QStringLiteral("Remove desktop launcher %1").arg(desktopFile),
                                    QStringLiteral("Backup and remove custom .desktop entry"),
                                    QStringLiteral("/usr/bin/rm"), {QStringLiteral("-f"), QStringLiteral("--"), desktopPath});
            s.isDestructive = true;
            s.backupPaths = {desktopPath};
            plan.steps.append(s);
        }
        finalizePlanStats(plan);
        return plan;
    }

    // =========================================================================
    // 9. BINARIES
    // =========================================================================
    if (cat == QLatin1String("binaries") || item.id.startsWith(QLatin1String("binary:"))) {
        if (action == ActionKind::Install || action == ActionKind::RestoreStock) {
            if (const auto payloadStep = buildPayloadApplyStep(item, action, contextDoc, m_paths, plan.warnings)) {
                plan.steps.append(*payloadStep);
                finalizePlanStats(plan);
                return plan;
            }
            const QString hint = !item.source.url.isEmpty()
                                     ? QStringLiteral("# Install from %1").arg(item.source.url)
                                     : (!item.reinstall.commands.isEmpty() ? item.reinstall.commands.constFirst()
                                                                           : QString{});
            plan.steps.append(makeManualStep(
                item, ActionKind::Manual, QStringLiteral("Install local binary: %1").arg(item.name),
                QStringLiteral("Local scripts/binaries are installed manually or via their parent stack for safety."),
                hint));
            finalizePlanStats(plan);
            return plan;
        }

        // Uninstall binary/script
        const QString rawPath = !item.paths.isEmpty() ? item.paths.constFirst() : QString{};
        const QString expanded = QDir::cleanPath(m_paths.expandHome(rawPath));
        if (rawPath.isEmpty() || isProtectedSystemPath(expanded, m_paths)) {
            const QString msg = QStringLiteral("Refusing to delete protected or unknown binary path: %1").arg(expanded);
            appendUnique(plan.warnings, msg);
            plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name, msg));
            finalizePlanStats(plan);
            return plan;
        }

        QString pkgOwner;
        if (isOwnedByPacman(expanded, m_paths, &pkgOwner)) {
            const QString msg =
                QStringLiteral("Refusing to delete pacman-owned binary '%1' (%2); remove its package instead.")
                    .arg(expanded, pkgOwner);
            appendUnique(plan.warnings, msg);
            plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name, msg));
            finalizePlanStats(plan);
            return plan;
        }

        const bool isLink = QFileInfo(expanded).isSymLink();
        if (isLink) {
            appendUnique(plan.warnings,
                         QStringLiteral("'%1' is a symlink; only the symlink will be removed (target repository is preserved).")
                             .arg(m_paths.tildePath(expanded)));
        }

        const bool needsRoot = !isPathWithin(expanded, QDir::cleanPath(m_paths.homeDir));
        if (needsRoot) {
            ActionStep s = makeStep(
                item, ActionKind::Uninstall, QStringLiteral("remove-local-bin-root"),
                QStringLiteral("Remove binary %1").arg(QFileInfo(expanded).fileName()),
                QStringLiteral("Backup and remove system-local binary via pkexec"), m_paths.pkexecBin,
                {QStringLiteral("/usr/bin/rm"), QStringLiteral("-f"), QStringLiteral("--"), expanded});
            s.requiresElevation = true;
            s.isDestructive = true;
            s.polkitReason = QStringLiteral("Omakit: Remove local binary %1").arg(QFileInfo(expanded).fileName());
            s.backupPaths = {expanded};
            plan.steps.append(s);
        } else {
            ActionStep s = makeStep(
                item, ActionKind::Uninstall, QStringLiteral("remove-local-bin"),
                QStringLiteral("Remove local binary %1").arg(QFileInfo(expanded).fileName()),
                isLink ? QStringLiteral("Backup and unlink symlink without deleting target")
                       : QStringLiteral("Backup and remove user binary"),
                QStringLiteral("/usr/bin/rm"), {QStringLiteral("-f"), QStringLiteral("--"), expanded});
            s.isDestructive = true;
            s.backupPaths = {expanded};
            plan.steps.append(s);
        }
        finalizePlanStats(plan);
        return plan;
    }

    // =========================================================================
    // 10. EXTERNAL SOFTWARE (AppImages & /opt/*)
    // =========================================================================
    if (cat == QLatin1String("external_software") || item.id.startsWith(QLatin1String("appimage:"))
        || item.id.startsWith(QLatin1String("external:"))) {
        if (action == ActionKind::Install || action == ActionKind::RestoreStock) {
            const QString hint = !item.source.url.isEmpty()
                                     ? QStringLiteral("# Download from %1").arg(item.source.url)
                                     : QString{};
            plan.steps.append(makeManualStep(
                item, ActionKind::Manual, QStringLiteral("Install external software: %1").arg(item.name),
                QStringLiteral("External installers and AppImages are guided/manual."), hint));
            finalizePlanStats(plan);
            return plan;
        }

        const bool isAppImage = (item.subcategory == QLatin1String("appimage")
                                 || item.source.type == QLatin1String("appimage")
                                 || item.id.startsWith(QLatin1String("appimage:")));
        if (isAppImage && !item.paths.isEmpty()) {
            const QString expanded = QDir::cleanPath(m_paths.expandHome(item.paths.constFirst()));
            if (isPathWithin(expanded, QDir::cleanPath(m_paths.homeDir)) && !isProtectedSystemPath(expanded, m_paths)
                && !isOwnedByPacman(expanded, m_paths)) {
                ActionStep s = makeStep(item, ActionKind::Uninstall, QStringLiteral("remove-appimage"),
                                        QStringLiteral("Remove AppImage %1").arg(QFileInfo(expanded).fileName()),
                                        QStringLiteral("Backup and remove AppImage"), QStringLiteral("/usr/bin/rm"),
                                        {QStringLiteral("-f"), QStringLiteral("--"), expanded});
                s.isDestructive = true;
                s.backupPaths = {expanded};
                plan.steps.append(s);
                finalizePlanStats(plan);
                return plan;
            }
        }

        const QString msg = QStringLiteral(
                                "External software under /opt is never blindly deleted; run the vendor uninstaller for %1.")
                                .arg(item.name);
        appendUnique(plan.warnings, msg);
        plan.steps.append(makeManualStep(item, ActionKind::Manual,
                                         QStringLiteral("Manual uninstall: %1").arg(item.name), msg));
        finalizePlanStats(plan);
        return plan;
    }

    // =========================================================================
    // 11. LANGUAGES (mise)
    // =========================================================================
    if (cat == QLatin1String("languages") || item.id.startsWith(QLatin1String("mise:"))) {
        const QString spec = item.id.startsWith(QLatin1String("mise:")) ? item.id.mid(5) : item.name.trimmed();
        if (!isValidSafeToken(spec)) {
            appendUnique(plan.warnings, QStringLiteral("Invalid mise tool spec: %1").arg(spec));
            plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                             QStringLiteral("Invalid mise tool specification")));
            finalizePlanStats(plan);
            return plan;
        }

        if (action == ActionKind::Install || action == ActionKind::RestoreStock) {
            plan.steps.append(makeStep(item, action, QStringLiteral("mise-install"),
                                       QStringLiteral("Install mise runtime %1").arg(spec),
                                       QStringLiteral("Install and set global mise language runtime"), m_paths.miseBin,
                                       {QStringLiteral("use"), QStringLiteral("-g"), spec}));
        } else {
            const QString miseCfg = m_paths.homeDir + QStringLiteral("/.config/mise/config.toml");
            ActionStep unuse = makeStep(item, ActionKind::Uninstall, QStringLiteral("mise-unuse"),
                                        QStringLiteral("Unuse global mise runtime %1").arg(spec),
                                        QStringLiteral("Remove tool from global mise config"), m_paths.miseBin,
                                        {QStringLiteral("unuse"), QStringLiteral("-g"), spec});
            unuse.backupPaths = {miseCfg};
            plan.steps.append(unuse);

            ActionStep uninstall = makeStep(item, ActionKind::Uninstall, QStringLiteral("mise-uninstall"),
                                            QStringLiteral("Uninstall mise runtime %1").arg(spec),
                                            QStringLiteral("Remove installed runtime files"), m_paths.miseBin,
                                            {QStringLiteral("uninstall"), spec});
            uninstall.isDestructive = true;
            plan.steps.append(uninstall);
        }
        finalizePlanStats(plan);
        return plan;
    }

    // =========================================================================
    // 12. AI AGENTS / LOCAL MODELS
    // =========================================================================
    if (cat == QLatin1String("ai_agents") || item.id.startsWith(QLatin1String("ai-model:"))) {
        if (item.subcategory == QLatin1String("lmstudio-model") || item.source.type == QLatin1String("lmstudio-model")) {
            QString modelRef;
            if (!item.reinstall.commands.isEmpty()) {
                static const QRegularExpression lmsRe(QStringLiteral("lms\\s+get\\s+([A-Za-z0-9._/@:-]+)"));
                const auto m = lmsRe.match(item.reinstall.commands.constFirst());
                if (m.hasMatch())
                    modelRef = m.captured(1);
            }
            if (action == ActionKind::Install || action == ActionKind::RestoreStock) {
                if (!modelRef.isEmpty() && isValidSafeToken(modelRef)) {
                    plan.steps.append(makeStep(item, action, QStringLiteral("lms-get"),
                                               QStringLiteral("Download LM Studio model %1").arg(modelRef),
                                               QStringLiteral("Download GGUF model via lms CLI"),
                                               QStringLiteral("lms"), {QStringLiteral("get"), modelRef}));
                } else {
                    plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                                     QStringLiteral("Download model manually in LM Studio")));
                }
            } else {
                const QString rawPath = !item.paths.isEmpty() ? item.paths.constFirst() : QString{};
                const QString expanded = QDir::cleanPath(m_paths.expandHome(rawPath));
                const QString modelsRoot = QDir::cleanPath(m_paths.homeDir + QStringLiteral("/.lmstudio/models"));
                if (!expanded.isEmpty() && isPathWithin(expanded, modelsRoot)
                    && !isProtectedSystemPath(expanded, m_paths)) {
                    const QFileInfo fi(expanded);
                    if (fi.exists()) {
                        const double gib = static_cast<double>(fi.size()) / (1024.0 * 1024.0 * 1024.0);
                        appendUnique(plan.warnings,
                                     QStringLiteral("Removing local GGUF model (%1 GiB); large weights are not duplicated into backup directory.")
                                         .arg(QString::number(gib, 'f', 2)));
                    }
                    ActionStep s = makeStep(item, ActionKind::Uninstall, QStringLiteral("remove-gguf"),
                                            QStringLiteral("Delete model %1").arg(item.name),
                                            QStringLiteral("Remove local LM Studio GGUF weights"),
                                            QStringLiteral("/usr/bin/rm"),
                                            {QStringLiteral("-f"), QStringLiteral("--"), expanded});
                    s.isDestructive = true;
                    plan.steps.append(s);
                } else {
                    plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                                     QStringLiteral("Remove LM Studio model manually")));
                }
            }
            finalizePlanStats(plan);
            return plan;
        }

        if (item.subcategory == QLatin1String("ollama-model") || item.source.type == QLatin1String("ollama-model")) {
            const QString model = item.name.trimmed();
            if (isValidSafeToken(model)) {
                if (action == ActionKind::Install || action == ActionKind::RestoreStock) {
                    plan.steps.append(makeStep(item, action, QStringLiteral("ollama-pull"),
                                               QStringLiteral("Pull Ollama model %1").arg(model),
                                               QStringLiteral("Download Ollama model"), QStringLiteral("ollama"),
                                               {QStringLiteral("pull"), model}));
                } else {
                    ActionStep s = makeStep(item, ActionKind::Uninstall, QStringLiteral("ollama-rm"),
                                            QStringLiteral("Remove Ollama model %1").arg(model),
                                            QStringLiteral("Delete Ollama model weights"), QStringLiteral("ollama"),
                                            {QStringLiteral("rm"), model});
                    s.isDestructive = true;
                    plan.steps.append(s);
                }
                finalizePlanStats(plan);
                return plan;
            }
        }

        plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                         QStringLiteral("Manage AI agent item manually")));
        finalizePlanStats(plan);
        return plan;
    }

    // =========================================================================
    // 13. SYSTEM (Omarchy Repo Channel — /etc/* & fstab already handled above!)
    // =========================================================================
    if (cat == QLatin1String("system") || item.id == QLatin1String("system:omarchy-repo-channel")) {
        const QString channelBin = omarchyToolBin(m_paths, QStringLiteral("omarchy-channel-set"));
        if (action == ActionKind::Install || action == ActionKind::RestoreStock) {
            QString channel;
            if (!item.reinstall.commands.isEmpty()) {
                static const QRegularExpression chRe(QStringLiteral("channel\\s+set\\s+([a-z]+)"));
                const auto m = chRe.match(item.reinstall.commands.constFirst());
                if (m.hasMatch())
                    channel = m.captured(1);
            }
            if (channel.isEmpty())
                channel = item.source.current.trimmed().toLower();
            if (channel == QLatin1String("stable") || channel == QLatin1String("rc")
                || channel == QLatin1String("edge")) {
                ActionStep s = makeStep(item, action, QStringLiteral("channel-set"),
                                        QStringLiteral("Switch Omarchy channel to %1").arg(channel),
                                        QStringLiteral("Update Omarchy pacman repository channel"), m_paths.pkexecBin,
                                        {channelBin, channel});
                s.requiresElevation = true;
                s.isPacmanTransaction = true;
                s.polkitReason = QStringLiteral("Omakit: Switch Omarchy channel to %1").arg(channel);
                plan.steps.append(s);
            } else {
                const QString msg = QStringLiteral(
                                        "Channel '%1' requires interactive terminal confirmation.")
                                        .arg(channel.isEmpty() ? QStringLiteral("dev") : channel);
                appendUnique(plan.warnings, msg);
                plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name, msg));
            }
        } else {
            ActionStep s = makeStep(item, ActionKind::Uninstall, QStringLiteral("channel-revert"),
                                    QStringLiteral("Revert Omarchy channel to stable"),
                                    QStringLiteral("Restore stock stable Omarchy repository channel"),
                                    m_paths.pkexecBin, {channelBin, QStringLiteral("stable")});
            s.requiresElevation = true;
            s.isPacmanTransaction = true;
            s.isDestructive = true;
            s.polkitReason = QStringLiteral("Omakit: Revert Omarchy channel to stable");
            plan.steps.append(s);
        }
        finalizePlanStats(plan);
        return plan;
    }

    plan.steps.append(makeManualStep(item, ActionKind::Manual, item.name,
                                     QStringLiteral("No automated planner rule for category '%1'").arg(cat)));
    finalizePlanStats(plan);
    return plan;
}

ActionPlan ActionPlanner::planStack(const CompositeStack &stack, ActionKind action, const ScanSnapshot &live,
                                    const ManifestDocument &contextDoc, bool runLiveCascadeCheck) const {
    ActionPlan combined;
    for (const QString &w : stack.warnings)
        appendUnique(combined.warnings, w);

    QHash<QString, CustomizationItem> itemsById;
    for (const auto &it : contextDoc.items)
        itemsById.insert(it.id, it);
    for (auto it = live.liveItemsById.cbegin(); it != live.liveItemsById.cend(); ++it) {
        if (!itemsById.contains(it.key()))
            itemsById.insert(it.key(), it.value());
    }

    // When uninstalling a composite stack, exclude packages shared by stock base
    // or by any other installed/active stack!
    QHash<QString, QStringList> sharedPkgOwners;
    QHash<QString, QStringList> sharedOtherOwners;
    const QSet<QString> stockBase = readStockBasePackages(m_paths, live.stockBasePackages);

    if (action == ActionKind::Uninstall || action == ActionKind::Disable) {
        for (const CompositeStack &other : contextDoc.stacks) {
            if (other.id == stack.id)
                continue;
            if (!stackAppearsInstalled(other, itemsById, live, m_paths))
                continue;
            for (const QString &mid : other.memberIds) {
                if (mid.startsWith(QLatin1String("pkg:"))) {
                    sharedPkgOwners[mid.mid(4)].append(other.name);
                } else {
                    sharedOtherOwners[mid].append(other.name);
                }
            }
        }
    }

    QList<ActionPlan> memberPlans;
    QStringList stackWarnings;

    for (const QString &mid : stack.memberIds) {
        if (!itemsById.contains(mid)) {
            appendUnique(stackWarnings, QStringLiteral("Stack member '%1' not found in manifest.").arg(mid));
            continue;
        }
        const CustomizationItem &member = itemsById.value(mid);

        if ((action == ActionKind::Uninstall || action == ActionKind::Disable)
            && (member.category == QLatin1String("packages") || member.id.startsWith(QLatin1String("pkg:")))) {
            const QString pkg = extractPackageName(member);
            if (stockBase.contains(pkg)) {
                appendUnique(stackWarnings,
                             QStringLiteral("Keeping stock Omarchy package '%1' during stack uninstall.").arg(pkg));
                continue;
            }
            if (sharedPkgOwners.contains(pkg)) {
                appendUnique(stackWarnings,
                             QStringLiteral("Keeping shared package '%1' (also required by: %2).")
                                 .arg(pkg, sharedPkgOwners.value(pkg).join(QStringLiteral(", "))));
                continue;
            }
        }

        if ((action == ActionKind::Uninstall || action == ActionKind::Disable) && sharedOtherOwners.contains(mid)) {
            appendUnique(stackWarnings,
                         QStringLiteral("Note: '%1' is also referenced by stack(s): %2.")
                             .arg(member.name, sharedOtherOwners.value(mid).join(QStringLiteral(", "))));
        }

        ActionPlan mp = planItem(member, action, live, contextDoc, runLiveCascadeCheck);
        for (ActionStep &step : mp.steps) {
            appendUnique(step.affectedItemIds, stack.id);
        }
        memberPlans.append(mp);
    }

    combined = combineAndOptimize(memberPlans, runLiveCascadeCheck);
    for (const QString &w : stack.warnings)
        appendUnique(combined.warnings, w);
    for (const QString &w : stackWarnings)
        appendUnique(combined.warnings, w);
    finalizePlanStats(combined);
    return combined;
}

ActionPlan ActionPlanner::combineAndOptimize(const QList<ActionPlan> &plans, bool runLiveCascadeCheck) const {
    ActionPlan out;
    QList<ActionStep> rawSteps;

    for (const ActionPlan &p : plans) {
        for (const QString &w : p.warnings)
            appendUnique(out.warnings, w);
        for (const QString &c : p.cascadeRemovals)
            appendUnique(out.cascadeRemovals, c);
        for (const QString &b : p.backupPaths)
            appendUnique(out.backupPaths, b);
        if (p.blockedByStockBase)
            out.blockedByStockBase = true;
        rawSteps.append(p.steps);
    }

    if (rawSteps.isEmpty()) {
        finalizePlanStats(out);
        return out;
    }

    // 1. Batch repo installs (pkexec pacman -S), repo drops (pkexec pacman -Rns), and AUR installs (yay -S).
    QStringList batchInstallPkgs;
    QStringList batchInstallAffected;
    QString batchInstallFirstItem;
    ActionKind batchInstallAction = ActionKind::Install;

    QStringList batchRemovePkgs;
    QStringList batchRemoveAffected;
    QString batchRemoveFirstItem;

    QStringList batchAurPkgs;
    QStringList batchAurAffected;
    QString batchAurFirstItem;
    QString batchAurSelfBin;

    QList<ActionStep> unbatched;
    QSet<QString> seenStepSigs;

    for (const ActionStep &s : rawSteps) {
        QStringList pkgs;
        if (isPacmanInstallStep(s, m_paths, &pkgs)) {
            if (batchInstallFirstItem.isEmpty()) {
                batchInstallFirstItem = s.itemId;
                batchInstallAction = s.action;
            }
            for (const QString &p : pkgs)
                appendUnique(batchInstallPkgs, p);
            for (const QString &aid : s.affectedItemIds)
                appendUnique(batchInstallAffected, aid);
            appendUnique(batchInstallAffected, s.itemId);
            continue;
        }
        if (isPacmanRemoveStep(s, m_paths, &pkgs)) {
            if (batchRemoveFirstItem.isEmpty())
                batchRemoveFirstItem = s.itemId;
            for (const QString &p : pkgs)
                appendUnique(batchRemovePkgs, p);
            for (const QString &aid : s.affectedItemIds)
                appendUnique(batchRemoveAffected, aid);
            appendUnique(batchRemoveAffected, s.itemId);
            continue;
        }
        if (isYayInstallStep(s, m_paths, &pkgs)) {
            if (batchAurFirstItem.isEmpty()) {
                batchAurFirstItem = s.itemId;
                const qsizetype sudoIdx = s.arguments.indexOf(QStringLiteral("--sudo"));
                if (sudoIdx >= 0 && sudoIdx + 1 < s.arguments.size())
                    batchAurSelfBin = s.arguments.at(sudoIdx + 1);
            }
            for (const QString &p : pkgs)
                appendUnique(batchAurPkgs, p);
            for (const QString &aid : s.affectedItemIds)
                appendUnique(batchAurAffected, aid);
            appendUnique(batchAurAffected, s.itemId);
            continue;
        }

        // Deduplicate identical non-package steps (e.g., two plugins both adding `omarchy bar defaults`
        // or two Hyprland configs both adding `hyprctl reload`), while preserving distinct payload writes.
        auto stepSignature = [](const ActionStep &st) -> QString {
            QStringList payloadTargets;
            payloadTargets.reserve(st.payloadWrites.size());
            for (const PayloadWriteOp &op : st.payloadWrites)
                payloadTargets.append(op.targetPath);
            return QStringLiteral("%1|%2|%3|%4|%5|%6")
                .arg(st.manual ? QStringLiteral("M") : QStringLiteral("A"), actionKindToString(st.action), st.program,
                     st.arguments.join(QChar(0x1f)), st.payloadWrites.isEmpty() ? QString() : st.id,
                     payloadTargets.join(QChar(0x1f)));
        };

        const QString sig = stepSignature(s);
        if (!s.manual && seenStepSigs.contains(sig)) {
            // Merge affectedItemIds into the kept step.
            for (ActionStep &kept : unbatched) {
                if (stepSignature(kept) == sig) {
                    for (const QString &aid : s.affectedItemIds)
                        appendUnique(kept.affectedItemIds, aid);
                    for (const QString &bp : s.backupPaths)
                        appendUnique(kept.backupPaths, bp);
                    break;
                }
            }
            continue;
        }
        seenStepSigs.insert(sig);
        unbatched.append(s);
    }

    if (!batchInstallPkgs.isEmpty()) {
        ActionStep s;
        s.id = QStringLiteral("batch:pacman-install");
        s.itemId = batchInstallPkgs.size() == 1 ? batchInstallFirstItem : QStringLiteral("batch:packages-install");
        s.category = QStringLiteral("packages");
        s.action = batchInstallAction;
        s.program = m_paths.pkexecBin;
        s.arguments = QStringList{m_paths.pacmanBin, QStringLiteral("-S"), QStringLiteral("--noconfirm"),
                                  QStringLiteral("--needed"), QStringLiteral("--")}
                      + batchInstallPkgs;
        s.commandPreview = formatCommandPreview(s.program, s.arguments);
        s.requiresElevation = true;
        s.isPacmanTransaction = true;
        const QString previewList = batchInstallPkgs.mid(0, 4).join(QStringLiteral(", "))
                                    + (batchInstallPkgs.size() > 4 ? QStringLiteral(", ...") : QString{});
        s.label = batchInstallPkgs.size() == 1
                      ? QStringLiteral("Install package %1").arg(batchInstallPkgs.constFirst())
                      : QStringLiteral("Install %1 repo packages (%2)").arg(batchInstallPkgs.size()).arg(previewList);
        s.description = QStringLiteral("Batched pacman install (single elevation prompt)");
        s.polkitReason = QStringLiteral("Omakit: Install %1 package(s): %2").arg(batchInstallPkgs.size()).arg(previewList);
        s.affectedItemIds = batchInstallAffected;
        unbatched.append(s);
    }

    if (!batchAurPkgs.isEmpty()) {
        const QString selfBin = !batchAurSelfBin.isEmpty()
                                    ? batchAurSelfBin
                                    : (!m_paths.selfBinaryPath.isEmpty() ? m_paths.selfBinaryPath
                                                                         : QStringLiteral("omakit"));
        ActionStep s;
        s.id = QStringLiteral("batch:aur-install");
        s.itemId = batchAurPkgs.size() == 1 ? batchAurFirstItem : QStringLiteral("batch:aur-install");
        s.category = QStringLiteral("packages");
        s.action = ActionKind::Install;
        s.program = m_paths.yayBin;
        s.arguments = QStringList{QStringLiteral("-S"),
                                  QStringLiteral("--noconfirm"),
                                  QStringLiteral("--needed"),
                                  QStringLiteral("--answerclean"),
                                  QStringLiteral("None"),
                                  QStringLiteral("--answerdiff"),
                                  QStringLiteral("None"),
                                  QStringLiteral("--sudo"),
                                  selfBin,
                                  QStringLiteral("--sudoflags"),
                                  QStringLiteral("--pkexec-pacman"),
                                  QStringLiteral("--")}
                      + batchAurPkgs;
        s.commandPreview = formatCommandPreview(s.program, s.arguments);
        s.requiresElevation = true;
        s.isPacmanTransaction = true;
        const QString previewList = batchAurPkgs.mid(0, 4).join(QStringLiteral(", "))
                                    + (batchAurPkgs.size() > 4 ? QStringLiteral(", ...") : QString{});
        s.label = batchAurPkgs.size() == 1
                      ? QStringLiteral("Build & install AUR package %1").arg(batchAurPkgs.constFirst())
                      : QStringLiteral("Install %1 AUR packages (%2)").arg(batchAurPkgs.size()).arg(previewList);
        s.description = QStringLiteral("Batched AUR build via yay with polkit pacman bridge");
        s.polkitReason = QStringLiteral("Omakit: Install %1 AUR package(s): %2").arg(batchAurPkgs.size()).arg(previewList);
        QStringList quotedPkgs;
        for (const QString &p : batchAurPkgs)
            quotedPkgs << shellQuote(p);
        const QString launcher =
            omarchyToolBin(m_paths, QStringLiteral("omarchy-launch-floating-terminal-with-presentation"));
        s.terminalFallbackCommand =
            QStringLiteral("%1 %2").arg(shellQuote(launcher),
                                        shellQuote(QStringLiteral("yay -S --needed -- ") + quotedPkgs.join(QLatin1Char(' '))));
        s.affectedItemIds = batchAurAffected;
        unbatched.append(s);
    }

    if (!batchRemovePkgs.isEmpty()) {
        bool batchBlocked = false;
        if (batchRemovePkgs.size() > 1 && runLiveCascadeCheck) {
            const CascadeCheck cc = checkPackageRemovalCascade(batchRemovePkgs, {});
            for (const QString &r : cc.wouldRemove)
                appendUnique(out.cascadeRemovals, r);
            if (!cc.stockBaseHits.isEmpty()) {
                batchBlocked = true;
                out.blockedByStockBase = true;
                appendUnique(out.warnings,
                             QStringLiteral("Blocked: batched removal would affect protected Omarchy/base package(s): %1.")
                                 .arg(cc.stockBaseHits.join(QStringLiteral(", "))));
            }
        }

        const QString previewList = batchRemovePkgs.mid(0, 4).join(QStringLiteral(", "))
                                    + (batchRemovePkgs.size() > 4 ? QStringLiteral(", ...") : QString{});
        if (batchBlocked) {
            ActionStep blocked;
            blocked.id = QStringLiteral("batch:pacman-remove-blocked");
            blocked.itemId = batchRemovePkgs.size() == 1 ? batchRemoveFirstItem : QStringLiteral("batch:packages-remove");
            blocked.category = QStringLiteral("packages");
            blocked.action = ActionKind::Uninstall;
            blocked.manual = true;
            blocked.isDestructive = true;
            blocked.label = QStringLiteral("Blocked package removal (%1)").arg(previewList);
            blocked.description = QStringLiteral("Removal blocked because it hits stock Omarchy/base packages.");
            blocked.commandPreview = QStringLiteral("# Blocked: %1").arg(previewList);
            blocked.affectedItemIds = batchRemoveAffected;
            unbatched.append(blocked);
        } else {
            ActionStep s;
            s.id = QStringLiteral("batch:pacman-remove");
            s.itemId = batchRemovePkgs.size() == 1 ? batchRemoveFirstItem : QStringLiteral("batch:packages-remove");
            s.category = QStringLiteral("packages");
            s.action = ActionKind::Uninstall;
            s.program = m_paths.pkexecBin;
            s.arguments = QStringList{m_paths.pacmanBin, QStringLiteral("-Rns"), QStringLiteral("--noconfirm"),
                                      QStringLiteral("--")}
                          + batchRemovePkgs;
            s.commandPreview = formatCommandPreview(s.program, s.arguments);
            s.requiresElevation = true;
            s.isPacmanTransaction = true;
            s.isDestructive = true;
            s.label = batchRemovePkgs.size() == 1
                          ? QStringLiteral("Remove package %1").arg(batchRemovePkgs.constFirst())
                          : QStringLiteral("Remove %1 packages (%2)").arg(batchRemovePkgs.size()).arg(previewList);
            s.description = QStringLiteral("Batched pacman -Rns removal (single elevation prompt)");
            s.polkitReason =
                QStringLiteral("Omakit: Remove %1 package(s): %2").arg(batchRemovePkgs.size()).arg(previewList);
            s.affectedItemIds = batchRemoveAffected;
            unbatched.append(s);
        }
    }

    // 2. Stable-sort steps by dependency order (installs forward, uninstalls strict reverse, manual last).
    auto stepSortKey = [&](const ActionStep &s) -> int {
        if (s.manual)
            return 200;
        const bool isUninstall = (s.action == ActionKind::Uninstall || s.action == ActionKind::Disable);
        if (isUninstall)
            return 100 + uninstallRank(s, m_paths);
        return installRank(s, m_paths);
    };

    std::stable_sort(unbatched.begin(), unbatched.end(),
                     [&](const ActionStep &a, const ActionStep &b) { return stepSortKey(a) < stepSortKey(b); });

    out.steps = unbatched;
    finalizePlanStats(out);
    return out;
}

} // namespace omakit
