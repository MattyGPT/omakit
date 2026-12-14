#include "livereconciler.h"

#include "diffutil.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

namespace omakit {

namespace {

QString resolveSystemPath(const QString &raw, const SystemPaths &paths) {
    if (raw.isEmpty())
        return {};
    if (raw == QLatin1String("~") || raw.startsWith(QLatin1String("~/")))
        return paths.expandHome(raw);
    if (raw == QLatin1String("/etc"))
        return paths.etcDir;
    if (raw.startsWith(QLatin1String("/etc/")))
        return paths.etcDir + raw.mid(4);
    if (paths.etcDir != QLatin1String("/etc")) {
        const QString sysRoot = QFileInfo(paths.etcDir).absolutePath();
        if (raw.startsWith(QLatin1String("/opt/")) || raw == QLatin1String("/opt")
            || raw.startsWith(QLatin1String("/usr/local/bin/")) || raw == QLatin1String("/usr/local/bin")) {
            return sysRoot + raw;
        }
    }
    return raw;
}

QString sha256File(const QString &filePath) {
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file))
        return {};
    return QString::fromLatin1(hash.result().toHex());
}

QString readTextSmall(const QString &filePath, qint64 maxBytes = 200000) {
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(file.read(maxBytes));
}

QString slugify(const QString &value) {
    static const QRegularExpression nonAlnum(QStringLiteral("[^a-z0-9]+"));
    QString s = value.trimmed().toLower();
    s.replace(nonAlnum, QStringLiteral("-"));
    while (s.startsWith(QLatin1Char('-')))
        s.remove(0, 1);
    while (s.endsWith(QLatin1Char('-')))
        s.chop(1);
    return s;
}

QString normalizeChannelSlug(const QString &channel) {
    const QString low = channel.trimmed().toLower();
    if (low.startsWith(QLatin1String("rc")) || low.contains(QLatin1String("/rc/")))
        return QStringLiteral("rc");
    if (low.startsWith(QLatin1String("edge")) || low.contains(QLatin1String("/edge/")))
        return QStringLiteral("edge");
    if (low.startsWith(QLatin1String("dev")) || low.contains(QLatin1String("/dev/")))
        return QStringLiteral("dev");
    if (low.startsWith(QLatin1String("stable")))
        return QStringLiteral("stable");
    return low.isEmpty() ? QStringLiteral("unknown") : low;
}

QString normalizeBrowser(const QString &browser) {
    QString s = browser.trimmed().toLower();
    if (s == QLatin1String("google-chrome.desktop") || s == QLatin1String("google-chrome")
        || s == QLatin1String("chrome")) {
        return QStringLiteral("chrome");
    }
    if (s == QLatin1String("vivaldi-stable.desktop") || s == QLatin1String("vivaldi"))
        return QStringLiteral("vivaldi");
    if (s == QLatin1String("chromium.desktop") || s == QLatin1String("chromium"))
        return QStringLiteral("chromium");
    if (s == QLatin1String("brave-browser.desktop") || s == QLatin1String("brave"))
        return QStringLiteral("brave");
    if (s == QLatin1String("brave-origin.desktop") || s == QLatin1String("brave-origin"))
        return QStringLiteral("brave-origin");
    if (s == QLatin1String("microsoft-edge.desktop") || s == QLatin1String("edge"))
        return QStringLiteral("edge");
    if (s == QLatin1String("firefox.desktop") || s == QLatin1String("firefox"))
        return QStringLiteral("firefox");
    if (s == QLatin1String("zen.desktop") || s == QLatin1String("zen-browser") || s == QLatin1String("zen"))
        return QStringLiteral("zen");
    if (s.endsWith(QLatin1String("-stable.desktop")))
        s.chop(15);
    else if (s.endsWith(QLatin1String(".desktop")))
        s.chop(8);
    return s;
}

QString normalizeTerminal(const QString &term) {
    QString s = term.trimmed().toLower();
    if (s == QLatin1String("com.mitchellh.ghostty.desktop") || s == QLatin1String("ghostty"))
        return QStringLiteral("ghostty");
    if (s == QLatin1String("foot.desktop") || s == QLatin1String("foot"))
        return QStringLiteral("foot");
    if (s == QLatin1String("alacritty.desktop") || s == QLatin1String("alacritty"))
        return QStringLiteral("alacritty");
    if (s == QLatin1String("kitty.desktop") || s == QLatin1String("kitty"))
        return QStringLiteral("kitty");
    if (s.endsWith(QLatin1String(".desktop")))
        s.chop(8);
    return s;
}

QString normalizeGitUrl(const QString &url) {
    QString s = url.trimmed().toLower();
    while (s.endsWith(QLatin1Char('/')))
        s.chop(1);
    if (s.endsWith(QLatin1String(".git")))
        s.chop(4);
    return s;
}

QString shellPathTilde(const QString &pathStr) {
    if (pathStr.isEmpty())
        return QStringLiteral("''");
    if (pathStr == QLatin1String("~"))
        return pathStr;
    static const QRegularExpression safeChars(QStringLiteral("^[A-Za-z0-9._/@:+-]+$"));
    if (pathStr.startsWith(QLatin1String("~/"))) {
        const QString rest = pathStr.mid(2);
        if (safeChars.match(rest).hasMatch())
            return pathStr;
        QString quoted = rest;
        quoted.replace(QLatin1Char('\''), QStringLiteral("'\"'\"'"));
        return QStringLiteral("~/") + QLatin1Char('\'') + quoted + QLatin1Char('\'');
    }
    if (safeChars.match(pathStr).hasMatch())
        return pathStr;
    QString quoted = pathStr;
    quoted.replace(QLatin1Char('\''), QStringLiteral("'\"'\"'"));
    return QLatin1Char('\'') + quoted + QLatin1Char('\'');
}

void addUnique(QStringList &list, const QString &value) {
    if (!value.isEmpty() && !list.contains(value))
        list.append(value);
}

bool fstabContainsMount(const QString &mountPoint, const QString &expectedSpec, const SystemPaths &paths) {
    const QString fstabTxt = readTextSmall(resolveSystemPath(QStringLiteral("/etc/fstab"), paths));
    if (fstabTxt.isEmpty())
        return false;
    const QStringList expectedTokens = expectedSpec.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const QString expectedSrc = expectedTokens.size() >= 1 ? expectedTokens.at(0) : QString();
    const QString expectedMnt = expectedTokens.size() >= 2 ? expectedTokens.at(1) : mountPoint;

    for (const QString &rawLine : fstabTxt.split(QLatin1Char('\n'))) {
        const QString line = rawLine.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        const QStringList cols = line.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        if (cols.size() < 3)
            continue;
        const QString &src = cols.at(0);
        const QString &mnt = cols.at(1);
        if (!expectedMnt.isEmpty() && mnt == expectedMnt) {
            if (expectedMnt == QLatin1String("none")) {
                if (expectedSrc.isEmpty() || src == expectedSrc)
                    return true;
            } else {
                return true;
            }
        }
    }
    return false;
}

bool snapshotHasProbeData(const ScanSnapshot &live) {
    return !live.installedPackages.isEmpty() || !live.explicitPackages.isEmpty() || !live.stockBasePackages.isEmpty()
        || !live.missingStockPackages.isEmpty() || !live.defaults.isEmpty() || !live.activePluginIds.isEmpty()
        || !live.installedPlugins.isEmpty() || !live.installedThemes.isEmpty() || !live.enabledUserUnits.isEmpty()
        || !live.enabledSystemUnits.isEmpty() || !live.miseTools.isEmpty() || !live.installedFlatpaks.isEmpty()
        || !live.omarchyChannel.isEmpty() || !live.liveItemsById.isEmpty();
}

bool isSafeHomeTarget(const QString &rawPath, const SystemPaths &paths) {
    if (rawPath.isEmpty() || rawPath.contains(QLatin1String("..")))
        return false;
    const QString homeClean = QDir::cleanPath(paths.homeDir);
    if (homeClean.isEmpty())
        return false;
    const QString clean = QDir::cleanPath(paths.expandHome(rawPath));
    if (clean == homeClean || !clean.startsWith(homeClean + QLatin1Char('/')))
        return false;
    if (clean.startsWith(QLatin1String("/etc/")) || clean == QLatin1String("/etc")
        || clean.startsWith(QLatin1String("/usr/")) || clean.startsWith(QLatin1String("/opt/"))
        || clean.startsWith(QLatin1String("/boot/"))) {
        return false;
    }
    return true;
}

bool hasApplyableUserPayload(const CustomizationItem &item, const QString &bundleRootDir, const SystemPaths &paths) {
    if (item.source.type == QLatin1String("etc-file") || item.source.type == QLatin1String("etc-fstab")
        || item.source.type == QLatin1String("external-installer")
        || item.subcategory == QLatin1String("system-dropin")
        || item.subcategory == QLatin1String("/usr/local/bin")) {
        return false;
    }

    for (const PayloadFile &pf : item.payloadFiles) {
        if (!isSafeHomeTarget(pf.targetPath, paths))
            continue;
        if (!pf.content.isEmpty())
            return true;
        if (!pf.bundleRelPath.isEmpty() && !bundleRootDir.isEmpty()) {
            const QString src = QDir::cleanPath(bundleRootDir + QLatin1Char('/') + pf.bundleRelPath);
            if (src.startsWith(QDir::cleanPath(bundleRootDir) + QLatin1Char('/')) && QFileInfo(src).isFile())
                return true;
        }
    }

    if (item.paths.isEmpty() || !isSafeHomeTarget(item.paths.constFirst(), paths))
        return false;

    const bool eligibleCat = (item.category == QLatin1String("configs") || item.category == QLatin1String("hooks")
                              || item.category == QLatin1String("webapps")
                              || item.category == QLatin1String("binaries")
                              || (item.category == QLatin1String("services")
                                  && item.subcategory != QLatin1String("system")
                                  && item.subcategory != QLatin1String("system-dropin")));
    if (!eligibleCat)
        return false;

    if (!item.configDiff.content.isEmpty())
        return true;

    if (!item.configDiff.unifiedDiff.isEmpty()) {
        const QString rawTarget = item.paths.constFirst();
        QString stockPath = item.configDiff.stockPath;
        if (stockPath.isEmpty() && rawTarget.startsWith(QLatin1String("~/.config/")))
            stockPath = paths.omarchyShareDir + QStringLiteral("/config/") + rawTarget.mid(10);
        else if (stockPath.isEmpty() && rawTarget == QLatin1String("~/.bashrc"))
            stockPath = paths.omarchyShareDir + QStringLiteral("/default/bashrc");
        if (!stockPath.isEmpty() && QFileInfo(stockPath).isFile())
            return true;
    }
    return false;
}

bool isManualMemberPresent(const CustomizationItem &it, const SystemPaths &paths) {
    if (it.source.type == QLatin1String("etc-fstab") || it.id.startsWith(QLatin1String("fstab:"))) {
        const QString mnt = it.id.startsWith(QLatin1String("fstab:")) ? it.id.mid(6) : QString();
        return fstabContainsMount(mnt, it.checkInstalled.expected, paths);
    }
    if (it.source.type == QLatin1String("etc-file") || it.id.startsWith(QLatin1String("etc:"))) {
        const QString target = !it.checkInstalled.target.isEmpty()
                                   ? it.checkInstalled.target
                                   : (!it.paths.isEmpty() ? it.paths.first() : it.id.mid(4));
        const QFileInfo fi(resolveSystemPath(target, paths));
        return fi.exists();
    }
    if (!it.paths.isEmpty()) {
        const QFileInfo fi(resolveSystemPath(it.paths.first(), paths));
        if (fi.exists() || fi.isSymLink())
            return true;
    }
    return it.liveDetail.startsWith(QLatin1String("Present")) || it.liveDetail.startsWith(QLatin1String("Matches"))
        || it.liveDetail.startsWith(QLatin1String("Mount entry found"));
}

void hoistRawSectionsIntoItems(ManifestDocument &doc, QHash<QString, QJsonObject> &rawPluginsById,
                               QHash<QString, QJsonObject> &rawThemesBySlug,
                               QHash<QString, QJsonObject> &rawOptByPath, QString &activeBarId) {
    const QJsonObject &raw = doc.rawSections;
    if (raw.isEmpty())
        return;

    const QJsonObject shellDiff = raw.value(QStringLiteral("shell_diff")).toObject();
    activeBarId = shellDiff.value(QStringLiteral("bar_id")).toString();

    for (const QJsonValue &pv : raw.value(QStringLiteral("plugins")).toArray()) {
        const QJsonObject po = pv.toObject();
        const QString pid = po.value(QStringLiteral("id")).toString();
        if (!pid.isEmpty())
            rawPluginsById.insert(pid, po);
    }

    for (const QJsonValue &tv : raw.value(QStringLiteral("themes")).toArray()) {
        const QJsonObject to = tv.toObject();
        const QString slug = to.value(QStringLiteral("slug")).toString();
        if (!slug.isEmpty())
            rawThemesBySlug.insert(slug, to);
    }

    const QJsonObject sec = raw.value(QStringLiteral("secondary_ecosystems")).toObject();
    for (const QJsonValue &ov : sec.value(QStringLiteral("unowned_opt")).toArray()) {
        const QJsonObject oo = ov.toObject();
        const QString p = oo.value(QStringLiteral("path")).toString();
        if (!p.isEmpty())
            rawOptByPath.insert(p, oo);
    }

    // Index raw_sections.configs.diffs.<area>[] by "config:<area>/<rel>" and by path
    QHash<QString, QJsonObject> configDiffById;
    QHash<QString, QJsonObject> configDiffByPath;
    const QJsonObject cfgDiffs = raw.value(QStringLiteral("configs")).toObject().value(QStringLiteral("diffs")).toObject();
    for (auto areaIt = cfgDiffs.constBegin(); areaIt != cfgDiffs.constEnd(); ++areaIt) {
        const QString area = areaIt.key();
        for (const QJsonValue &cv : areaIt.value().toArray()) {
            const QJsonObject co = cv.toObject();
            const QString rel = co.value(QStringLiteral("rel")).toString();
            const QString path = co.value(QStringLiteral("path")).toString();
            if (!rel.isEmpty())
                configDiffById.insert(QStringLiteral("config:%1/%2").arg(area, rel), co);
            if (!path.isEmpty())
                configDiffByPath.insert(path, co);
        }
    }

    // Index raw_sections.system_etc.custom_etc_files[] by path
    QHash<QString, QJsonObject> etcFilesByPath;
    const QJsonArray etcArr = raw.value(QStringLiteral("system_etc")).toObject()
                                  .value(QStringLiteral("custom_etc_files")).toArray();
    for (const QJsonValue &ev : etcArr) {
        const QJsonObject eo = ev.toObject();
        const QString path = eo.value(QStringLiteral("path")).toString();
        if (!path.isEmpty())
            etcFilesByPath.insert(path, eo);
    }

    for (CustomizationItem &it : doc.items) {
        const bool diffEmpty = it.configDiff.stockPath.isEmpty() && it.configDiff.unifiedDiff.isEmpty()
                            && it.configDiff.sha256.isEmpty() && it.configDiff.content.isEmpty();

        if (it.id == QLatin1String("config:omarchy/shell.json") && diffEmpty && !shellDiff.isEmpty()) {
            it.configDiff.stockPath = shellDiff.value(QStringLiteral("stock_path"))
                                          .toString(QStringLiteral("/usr/share/omarchy/config/omarchy/shell.json"));
            it.configDiff.unifiedDiff = shellDiff.value(QStringLiteral("unified_diff")).toString();
            it.configDiff.sha256 = shellDiff.value(QStringLiteral("sha256")).toString();
        } else if (it.id.startsWith(QLatin1String("config:")) && diffEmpty) {
            QJsonObject co = configDiffById.value(it.id);
            if (co.isEmpty() && !it.paths.isEmpty())
                co = configDiffByPath.value(it.paths.first());
            if (!co.isEmpty()) {
                it.configDiff.stockPath = co.value(QStringLiteral("stock_path")).toString();
                it.configDiff.unifiedDiff = co.value(QStringLiteral("diff")).toString();
                it.configDiff.sha256 = co.value(QStringLiteral("sha256")).toString();
                it.configDiff.content = co.value(QStringLiteral("content")).toString();
            }
        } else if (it.id.startsWith(QLatin1String("etc:")) && diffEmpty) {
            const QString epath = !it.paths.isEmpty() ? it.paths.first() : it.id.mid(4);
            const QJsonObject eo = etcFilesByPath.value(epath);
            if (!eo.isEmpty()) {
                it.configDiff.sha256 = eo.value(QStringLiteral("sha256")).toString();
                it.configDiff.content = eo.value(QStringLiteral("content")).toString();
            }
        }

        // Fill plugin local modifications from raw_sections if missing
        if (it.category == QLatin1String("plugins")) {
            const QString pid = it.id.startsWith(QLatin1String("plugin:")) ? it.id.mid(7) : it.name;
            const QJsonObject po = rawPluginsById.value(pid);
            if (!po.isEmpty() && it.localModifications.isEmpty()) {
                for (const QJsonValue &lv : po.value(QStringLiteral("local_changes")).toArray()) {
                    if (lv.isString())
                        it.localModifications.append(lv.toString());
                }
            }
        }
    }
}

void synthesizeItemMetadata(CustomizationItem &it, const QHash<QString, QJsonObject> &rawPluginsById,
                            const QHash<QString, QJsonObject> &rawThemesBySlug,
                            const QHash<QString, QJsonObject> &rawOptByPath, const QString &activeBarId) {
    const bool needsUninstall = !it.uninstall.supported && it.uninstall.method.isEmpty() && it.uninstall.commands.isEmpty();
    const bool needsCheck = it.checkInstalled.type.isEmpty();
    const bool needsBackups = it.backupPaths.isEmpty();
    const bool needsWarnings = it.warnings.isEmpty();

    if (it.id == QLatin1String("system:omarchy-repo-channel")) {
        const QString chSlug = normalizeChannelSlug(!it.source.url.isEmpty() ? it.source.url : it.name);
        const bool canSwitch = (chSlug == QLatin1String("rc") || chSlug == QLatin1String("edge")
                                || chSlug == QLatin1String("dev"));
        it.reinstall.requiresElevation = true;
        if (needsUninstall) {
            it.uninstall.supported = canSwitch;
            it.uninstall.method = canSwitch ? QStringLiteral("command") : QStringLiteral("manual");
            it.uninstall.commands = canSwitch
                                        ? QStringList{QStringLiteral("omarchy channel set stable")}
                                        : QStringList{QStringLiteral("# Manually restore [omarchy] Server in /etc/pacman.conf to stable")};
            it.uninstall.requiresElevation = true;
            it.uninstall.notes = QStringLiteral("Switches the [omarchy] pacman repository channel back to stable.");
        }
        if (needsCheck)
            it.checkInstalled = {QStringLiteral("omarchy_default"), QStringLiteral("channel"), chSlug};
        if (needsBackups)
            it.backupPaths = {QStringLiteral("/etc/pacman.conf")};
        if (needsWarnings) {
            addUnique(it.warnings, QStringLiteral("Requires administrator privileges"));
            addUnique(it.warnings, QStringLiteral("Modifies /etc/pacman.conf repository channel"));
        }
        return;
    }

    if (it.category == QLatin1String("defaults") || it.id.startsWith(QLatin1String("default:"))) {
        const QString key = it.id.startsWith(QLatin1String("default:")) ? it.id.mid(8) : it.subcategory;
        QString target = key;
        QString expected = it.source.current;

        if (key == QLatin1String("internal-monitor-scale") || it.subcategory == QLatin1String("display")) {
            target = QStringLiteral("internal_monitor_scale");
            if (expected.isEmpty()) {
                static const QRegularExpression scaleRe(QStringLiteral("([0-9]+(?:\\.[0-9]+)?)x?"));
                for (const QString &cmd : it.reinstall.commands) {
                    const auto m = scaleRe.match(cmd);
                    if (m.hasMatch()) {
                        expected = m.captured(1);
                        break;
                    }
                }
                if (expected.isEmpty()) {
                    const auto m = scaleRe.match(it.name);
                    if (m.hasMatch())
                        expected = m.captured(1);
                }
            }
            const QString scalePath = QStringLiteral("~/.local/state/omarchy/toggles/hypr/internal-monitor-scale");
            if (needsUninstall) {
                it.uninstall = {true,
                                QStringLiteral("remove"),
                                {QStringLiteral("rm -f ") + scalePath},
                                false,
                                QStringLiteral("Removes explicit internal monitor scale override and restores automatic scaling."),
                                {}};
            }
            if (needsCheck)
                it.checkInstalled = {QStringLiteral("omarchy_default"), target, expected};
            if (needsBackups)
                it.backupPaths = {scalePath};
            if (needsWarnings)
                addUnique(it.warnings, QStringLiteral("Hardware/machine-specific display scaling override"));
            return;
        }

        if (expected.isEmpty()) {
            const int colon = it.name.indexOf(QLatin1Char(':'));
            if (colon >= 0)
                expected = it.name.mid(colon + 1).trimmed();
        }

        if (needsCheck)
            it.checkInstalled = {QStringLiteral("omarchy_default"), target, expected};

        if (needsUninstall) {
            it.uninstall.supported = true;
            it.uninstall.method = QStringLiteral("command");
            it.uninstall.requiresElevation = false;
            if (key == QLatin1String("browser")) {
                it.uninstall.commands = {QStringLiteral("omarchy default browser chrome")};
                it.uninstall.notes = QStringLiteral("Restores stock Omarchy default web browser (Google Chrome).");
            } else if (key == QLatin1String("terminal")) {
                it.uninstall.commands = {QStringLiteral("omarchy default terminal foot")};
                it.uninstall.notes = QStringLiteral("Restores stock Omarchy default terminal (foot).");
            } else if (key == QLatin1String("editor")) {
                it.uninstall.commands = {QStringLiteral("omarchy default editor plain")};
                it.uninstall.notes = QStringLiteral("Restores stock Omarchy default editor (plain).");
            } else if (key == QLatin1String("dictation")) {
                it.uninstall.commands = {QStringLiteral("omarchy default dictation monologue")};
                it.uninstall.notes = QStringLiteral("Restores stock Omarchy default dictation backend (monologue).");
            } else if (key == QLatin1String("agent")) {
                it.uninstall.method = QStringLiteral("remove");
                it.uninstall.commands = {QStringLiteral("rm -f ~/.config/omarchy/defaults/agent")};
                it.uninstall.notes = QStringLiteral("Clears the default coding agent back to stock (none).");
            } else if (key == QLatin1String("icons")) {
                const bool isPapercraft = expected.compare(QLatin1String("papercraft"), Qt::CaseInsensitive) == 0;
                it.uninstall.commands = {isPapercraft ? QStringLiteral("omarchy icons set original")
                                                      : QStringLiteral("omarchy icons set papercraft")};
                it.uninstall.notes = isPapercraft
                                         ? QStringLiteral("Switches icon set to Original (Papercraft is Omarchy's shipped default).")
                                         : QStringLiteral("Restores shipped Omarchy default icon set (Papercraft).");
            } else if (key == QLatin1String("theme")) {
                it.uninstall.commands = {QStringLiteral("omarchy theme set tokyo-night")};
                it.uninstall.notes = QStringLiteral("Restores stock Omarchy theme (Tokyo Night).");
            } else if (key == QLatin1String("font")) {
                it.uninstall.commands = {QStringLiteral("omarchy font set 'JetBrainsMono Nerd Font'")};
                it.uninstall.notes = QStringLiteral("Restores stock Omarchy monospace font (JetBrainsMono Nerd Font).");
            } else {
                it.uninstall.supported = false;
                it.uninstall.method = QStringLiteral("manual");
            }
        }

        if (needsBackups) {
            if (key == QLatin1String("browser"))
                it.backupPaths = {QStringLiteral("~/.config/mimeapps.list")};
            else if (key == QLatin1String("terminal"))
                it.backupPaths = {QStringLiteral("~/.config/xdg-terminals.list")};
            else if (key == QLatin1String("editor"))
                it.backupPaths = {QStringLiteral("~/.local/state/omarchy/defaults/editor")};
            else if (key == QLatin1String("dictation"))
                it.backupPaths = {QStringLiteral("~/.config/omarchy/defaults/dictation")};
            else if (key == QLatin1String("agent"))
                it.backupPaths = {QStringLiteral("~/.config/omarchy/defaults/agent")};
            else if (key == QLatin1String("icons"))
                it.backupPaths = {QStringLiteral("~/.local/state/omarchy/current/icons.name")};
            else if (key == QLatin1String("theme"))
                it.backupPaths = {QStringLiteral("~/.local/state/omarchy/current/theme.name")};
            else if (key == QLatin1String("font"))
                it.backupPaths = {QStringLiteral("~/.config/fontconfig/fonts.conf")};
        }
        return;
    }

    if (it.id.startsWith(QLatin1String("pkg-removed:")) || it.subcategory == QLatin1String("removed-stock")) {
        const QString pkg = it.id.startsWith(QLatin1String("pkg-removed:")) ? it.id.mid(12) : it.name;
        it.reinstall.requiresElevation = true;
        if (needsUninstall) {
            it.uninstall = {true,
                            QStringLiteral("command"),
                            {QStringLiteral("omarchy pkg add ") + pkg},
                            true,
                            QStringLiteral("Restores stock Omarchy package '%1' from repositories.").arg(pkg),
                            {}};
        }
        if (needsCheck)
            it.checkInstalled = {QStringLiteral("pacman_pkg"), pkg, QStringLiteral("absent")};
        if (needsWarnings) {
            addUnique(it.warnings, QStringLiteral("Requires administrator privileges"));
            addUnique(it.warnings, QStringLiteral("Stock Omarchy base package — reverting restores Omarchy default"));
        }
        return;
    }

    if (it.id.startsWith(QLatin1String("flatpak:")) || it.subcategory == QLatin1String("flatpak")
        || it.source.type == QLatin1String("flatpak")) {
        const QString detailId = it.details.value(QStringLiteral("flatpak_id")).toString();
        const QString appId = it.id.startsWith(QLatin1String("flatpak:"))
                                  ? it.id.mid(8)
                                  : (!detailId.isEmpty() ? detailId : it.name);
        if (needsUninstall) {
            it.uninstall = {true,
                            QStringLiteral("command"),
                            {QStringLiteral("flatpak uninstall -y ") + appId},
                            false,
                            QStringLiteral("Removes Flatpak application via flatpak uninstall."),
                            {}};
        }
        if (needsCheck)
            it.checkInstalled = {QStringLiteral("flatpak_app"), appId, QStringLiteral("installed")};
        return;
    }

    if (it.category == QLatin1String("packages") || it.id.startsWith(QLatin1String("pkg:"))) {
        const QString pkg = it.id.startsWith(QLatin1String("pkg:")) ? it.id.mid(4) : it.name;
        it.reinstall.requiresElevation = true;
        if (needsUninstall) {
            it.uninstall = {true,
                            QStringLiteral("command"),
                            {QStringLiteral("omarchy pkg drop ") + pkg},
                            true,
                            QStringLiteral("Removes package and unneeded dependencies via pacman -Rns (preview dependency cascade first)."),
                            {}};
        }
        if (needsCheck)
            it.checkInstalled = {QStringLiteral("pacman_pkg"), pkg, QStringLiteral("installed")};
        if (needsWarnings) {
            addUnique(it.warnings, QStringLiteral("Requires administrator privileges"));
            if (it.subcategory == QLatin1String("aur") || it.source.type == QLatin1String("pacman-aur"))
                addUnique(it.warnings, QStringLiteral("AUR package — builds from PKGBUILD on reinstall"));
            if (it.portability == Portability::MachineSpecific)
                addUnique(it.warnings, QStringLiteral("Hardware/machine-specific package"));
        }
        return;
    }

    if (it.id.startsWith(QLatin1String("external:")) || it.subcategory == QLatin1String("opt")) {
        const QString extPath = !it.paths.isEmpty() ? it.paths.first()
                                                    : (QStringLiteral("/opt/") + it.id.mid(9));
        it.reinstall.requiresElevation = true;
        if (needsUninstall) {
            QStringList cmds;
            const QJsonObject oo = rawOptByPath.value(extPath);
            for (const QJsonValue &cv : oo.value(QStringLiteral("uninstall_commands")).toArray()) {
                if (cv.isString())
                    cmds.append(cv.toString());
            }
            if (cmds.isEmpty()) {
                cmds.append(QStringLiteral("# Use the vendor uninstaller for %1 (never blindly rm -rf %2)")
                                .arg(it.name, extPath));
            }
            it.uninstall = {false,
                            QStringLiteral("manual"),
                            cmds,
                            true,
                            QStringLiteral("External /opt install outside pacman — uninstall manually via vendor uninstaller."),
                            {}};
        }
        if (needsCheck)
            it.checkInstalled = {QStringLiteral("path_exists"), extPath, QStringLiteral("directory")};
        if (needsWarnings) {
            addUnique(it.warnings, QStringLiteral("Requires administrator privileges"));
            addUnique(it.warnings, QStringLiteral("External /opt install — manual action only; never blindly delete /opt"));
        }
        return;
    }

    if (it.id.startsWith(QLatin1String("appimage:")) || it.subcategory == QLatin1String("appimage")) {
        const QString aiPath = !it.paths.isEmpty() ? it.paths.first()
                                                   : (QStringLiteral("~/Applications/") + it.id.mid(9));
        if (needsUninstall) {
            it.uninstall = {true,
                            QStringLiteral("remove"),
                            {QStringLiteral("rm -f ") + shellPathTilde(aiPath)},
                            false,
                            QStringLiteral("Backs up and removes the AppImage from ~/Applications."),
                            {}};
        }
        if (needsCheck)
            it.checkInstalled = {QStringLiteral("path_exists"), aiPath, QStringLiteral("file")};
        if (needsBackups && !aiPath.isEmpty())
            it.backupPaths = {aiPath};
        if (needsWarnings)
            addUnique(it.warnings, QStringLiteral("No automated upstream reinstall — keep backup before removing"));
        return;
    }

    if (it.id.startsWith(QLatin1String("mise:")) || it.category == QLatin1String("languages")) {
        const QString spec = it.id.startsWith(QLatin1String("mise:")) ? it.id.mid(5) : it.name;
        const int atPos = spec.indexOf(QLatin1Char('@'));
        const QString tool = atPos > 0 ? spec.left(atPos) : spec;
        const QString ver = atPos > 0 ? spec.mid(atPos + 1) : QString();
        if (needsUninstall) {
            QStringList cmds = {QStringLiteral("mise unuse -g ") + tool};
            if (!ver.isEmpty())
                cmds.append(QStringLiteral("mise uninstall %1@%2").arg(tool, ver));
            it.uninstall = {true,
                            QStringLiteral("command"),
                            cmds,
                            false,
                            QStringLiteral("Unpins global mise runtime and removes this installed version."),
                            {}};
        }
        if (needsCheck)
            it.checkInstalled = {QStringLiteral("mise_tool"), tool, ver};
        if (needsBackups)
            it.backupPaths = {!it.paths.isEmpty() ? it.paths.first() : QStringLiteral("~/.config/mise/config.toml")};
        return;
    }

    if (it.category == QLatin1String("plugins") || it.id.startsWith(QLatin1String("plugin:"))) {
        const QString pid = it.id.startsWith(QLatin1String("plugin:")) ? it.id.mid(7) : it.name;
        const QString ppath = !it.paths.isEmpty() ? it.paths.first()
                                                  : (QStringLiteral("~/.config/omarchy/plugins/") + pid);
        const QJsonObject rawPl = rawPluginsById.value(pid);
        const QString manifestId = rawPl.value(QStringLiteral("manifest_id")).toString();
        const bool isBarHost = !activeBarId.isEmpty() && (pid == activeBarId || manifestId == activeBarId);
        const QString clonedFrom = rawPl.value(QStringLiteral("cloned_from")).toString();
        const bool gitDirty = rawPl.value(QStringLiteral("git_dirty")).toBool(false);

        if (needsCheck) {
            it.checkInstalled = {QStringLiteral("plugin_active"), pid,
                                 it.active ? QStringLiteral("active") : QStringLiteral("installed")};
        }
        if (needsUninstall) {
            if (isBarHost) {
                it.uninstall = {true,
                                QStringLiteral("command"),
                                {QStringLiteral("omarchy refresh shell"),
                                 QStringLiteral("omarchy plugin remove %1 --yes").arg(pid)},
                                false,
                                QStringLiteral("Restores the stock Omarchy bar first, then removes this active bar-host plugin."),
                                {}};
            } else if (it.source.type == QLatin1String("bundled-by-package")) {
                it.uninstall = {true,
                                QStringLiteral("disable"),
                                {QStringLiteral("omarchy plugin disable ") + pid},
                                false,
                                QStringLiteral("Disables this package-bundled plugin in omarchy-shell without deleting package files."),
                                {}};
            } else {
                const QString clonedNote = !clonedFrom.isEmpty()
                                               ? QStringLiteral(" Restores stock %1.").arg(clonedFrom)
                                               : QString();
                it.uninstall = {true,
                                QStringLiteral("remove"),
                                {QStringLiteral("omarchy plugin remove %1 --yes").arg(pid)},
                                false,
                                QStringLiteral("Disables (if active) and removes plugin from ~/.config/omarchy/plugins/.")
                                    + clonedNote,
                                it.active ? QStringList{QStringLiteral("omarchy plugin disable ") + pid} : QStringList{}};
            }
        }
        if (needsBackups) {
            if (isBarHost || it.active) {
                it.backupPaths = {QStringLiteral("~/.config/omarchy/shell.json")};
                if (it.source.type != QLatin1String("bundled-by-package"))
                    addUnique(it.backupPaths, ppath);
            } else if (it.source.type == QLatin1String("bundled-by-package")) {
                it.backupPaths = {QStringLiteral("~/.config/omarchy/shell.json")};
            } else {
                it.backupPaths = {ppath};
            }
        }
        if (needsWarnings) {
            if (isBarHost)
                addUnique(it.warnings, QStringLiteral("Modifies active bar host"));
            if (gitDirty)
                addUnique(it.warnings, QStringLiteral("Has local git edits"));
            else if (!it.localModifications.isEmpty())
                addUnique(it.warnings, QStringLiteral("Has local modifications vs stock plugin"));
            if (it.source.type == QLatin1String("bundled-by-package"))
                addUnique(it.warnings, QStringLiteral("Bundled by installed package — disable only; drop owning package to uninstall"));
            else if (it.source.type == QLatin1String("local-plugin"))
                addUnique(it.warnings, QStringLiteral("No upstream git remote — keep backup before removing"));
        }
        return;
    }

    if (it.category == QLatin1String("themes") || it.id.startsWith(QLatin1String("theme:"))) {
        const QString slug = it.id.startsWith(QLatin1String("theme:")) ? it.id.mid(6) : it.name;
        const QString tpath = !it.paths.isEmpty() ? it.paths.first()
                                                  : (QStringLiteral("~/.config/omarchy/themes/") + slug);
        const QJsonObject rawTh = rawThemesBySlug.value(slug);
        const bool isActive = (it.manifestStatus == QLatin1String("active")) || rawTh.value(QStringLiteral("active")).toBool(false);
        const bool isOverlay = (it.source.type == QLatin1String("stock-theme-overlay"))
                            || rawTh.value(QStringLiteral("overlay_of_stock")).toBool(false);
        const bool gitDirty = rawTh.value(QStringLiteral("git_dirty")).toBool(false);

        if (needsCheck) {
            it.checkInstalled = {QStringLiteral("theme_installed"), slug,
                                 isActive ? QStringLiteral("active") : QStringLiteral("installed")};
        }
        if (needsUninstall) {
            QStringList cmds;
            QString notes;
            if (isActive) {
                cmds = {QStringLiteral("omarchy theme set tokyo-night"), QStringLiteral("omarchy theme remove ") + slug};
                notes = QStringLiteral("Switches active theme to stock Tokyo Night first, then removes this theme directory.");
            } else if (isOverlay) {
                cmds = {QStringLiteral("omarchy theme remove ") + slug};
                notes = QStringLiteral("Removes user overlay directory so the shipped stock Omarchy theme takes effect.");
            } else {
                cmds = {QStringLiteral("omarchy theme remove ") + slug};
                notes = QStringLiteral("Removes custom theme directory from ~/.config/omarchy/themes/.");
            }
            it.uninstall = {true, QStringLiteral("remove"), cmds, false, notes, {}};
        }
        if (needsBackups)
            it.backupPaths = {tpath};
        if (needsWarnings) {
            if (isActive)
                addUnique(it.warnings, QStringLiteral("Active theme — switches back to Tokyo Night before removal"));
            if (gitDirty)
                addUnique(it.warnings, QStringLiteral("Has local git edits"));
            if (it.source.type == QLatin1String("local-theme") || it.source.type == QLatin1String("stock-theme-overlay"))
                addUnique(it.warnings, QStringLiteral("No upstream git remote — keep backup before removing"));
        }
        return;
    }

    if (it.id == QLatin1String("config:omarchy/shell.json")) {
        const QString path = QStringLiteral("~/.config/omarchy/shell.json");
        if (needsUninstall) {
            it.uninstall = {true,
                            QStringLiteral("refresh"),
                            {QStringLiteral("omarchy refresh shell")},
                            false,
                            QStringLiteral("Backs up shell.json, resets Omarchy shell layout/bar/idle settings to stock defaults, and restarts the shell."),
                            {}};
        }
        if (needsCheck) {
            it.checkInstalled = {QStringLiteral("path_exists"), path,
                                 !it.configDiff.sha256.isEmpty() ? (QStringLiteral("sha256:") + it.configDiff.sha256)
                                                                 : QStringLiteral("file")};
        }
        if (needsBackups)
            it.backupPaths = {path};
        if (needsWarnings) {
            if (!activeBarId.isEmpty() && !activeBarId.startsWith(QLatin1String("omarchy.bar")))
                addUnique(it.warnings, QStringLiteral("Modifies active bar host"));
            addUnique(it.warnings, QStringLiteral("Resets bar layout, dock, and idle timeouts to stock defaults"));
        }
        return;
    }

    if (it.category == QLatin1String("configs") || it.id.startsWith(QLatin1String("config:"))) {
        const QString cpath = !it.paths.isEmpty() ? it.paths.first() : QString();
        const bool isModified = (it.manifestStatus == QLatin1String("locally_modified"))
                             || !it.configDiff.stockPath.isEmpty() || !it.configDiff.unifiedDiff.isEmpty();
        const bool isDir = cpath.endsWith(QLatin1Char('/'));

        if (needsUninstall) {
            if (isModified) {
                QString stockPath = it.configDiff.stockPath;
                if (stockPath.isEmpty() && cpath == QLatin1String("~/.bashrc"))
                    stockPath = QStringLiteral("/usr/share/omarchy/default/bashrc");

                QString cfgRel;
                const QString stockCfgPrefix = QStringLiteral("/usr/share/omarchy/config/");
                if (stockPath.startsWith(stockCfgPrefix)) {
                    cfgRel = stockPath.mid(stockCfgPrefix.size());
                } else if (cpath.startsWith(QLatin1String("~/.config/")) && stockPath.isEmpty()) {
                    cfgRel = cpath.mid(10);
                }

                if (!cfgRel.isEmpty()) {
                    it.uninstall = {true,
                                    QStringLiteral("refresh"),
                                    {QStringLiteral("omarchy refresh config ") + cfgRel},
                                    false,
                                    QStringLiteral("Backs up %1 and restores stock %2.").arg(cpath, cfgRel),
                                    {}};
                } else if (!stockPath.isEmpty()) {
                    it.uninstall = {true,
                                    QStringLiteral("refresh"),
                                    {QStringLiteral("cp -f %1 %2").arg(shellPathTilde(stockPath), shellPathTilde(cpath))},
                                    false,
                                    QStringLiteral("Restores stock %1 from %2 after backing up your customized file.")
                                        .arg(cpath, stockPath),
                                    {}};
                } else {
                    it.uninstall = {false,
                                    QStringLiteral("manual"),
                                    {QStringLiteral("# Manually revert ") + cpath},
                                    false,
                                    QStringLiteral("No stock template path recorded; revert manually."),
                                    {}};
                }
            } else if (isDir) {
                QString trimmed = cpath;
                while (trimmed.endsWith(QLatin1Char('/')))
                    trimmed.chop(1);
                it.uninstall = {true,
                                QStringLiteral("remove"),
                                {QStringLiteral("rm -rf ") + shellPathTilde(trimmed)},
                                false,
                                QStringLiteral("Removes user-added config directory %1 after backing it up.").arg(cpath),
                                {}};
            } else if (!cpath.isEmpty()) {
                it.uninstall = {true,
                                QStringLiteral("remove"),
                                {QStringLiteral("rm -f ") + shellPathTilde(cpath)},
                                false,
                                QStringLiteral("Removes user-added config file %1 after backing it up.").arg(cpath),
                                {}};
            }
        }
        if (needsCheck && !cpath.isEmpty()) {
            const QString exp = isDir
                                    ? QStringLiteral("directory")
                                    : (!it.configDiff.sha256.isEmpty()
                                           ? (QStringLiteral("sha256:") + it.configDiff.sha256)
                                           : QStringLiteral("file"));
            it.checkInstalled = {QStringLiteral("path_exists"), cpath, exp};
        }
        if (needsBackups && !cpath.isEmpty())
            it.backupPaths = {cpath};
        if (needsWarnings) {
            if (it.subcategory == QLatin1String("hypr"))
                addUnique(it.warnings, QStringLiteral("Modifies Hyprland session config — review before reverting or removing"));
            else if (it.subcategory == QLatin1String("xdg-desktop-portal"))
                addUnique(it.warnings, QStringLiteral("Changes XDG desktop portal file-chooser routing"));
            if (cpath.endsWith(QLatin1String("hyprchroma.css")))
                addUnique(it.warnings, QStringLiteral("Auto-generated by hyprchroma — will be recreated while hyprchromad/hooks remain active"));
        }
        return;
    }

    if (it.category == QLatin1String("hooks") || it.id.startsWith(QLatin1String("hook:"))) {
        const QString hpath = !it.paths.isEmpty() ? it.paths.first()
                                                  : (QStringLiteral("~/.config/omarchy/hooks/") + it.id.mid(5));
        if (needsUninstall) {
            it.uninstall = {true,
                            QStringLiteral("remove"),
                            {QStringLiteral("rm -f ") + shellPathTilde(hpath)},
                            false,
                            QStringLiteral("Removes custom Omarchy hook script after backing it up."),
                            {}};
        }
        if (needsCheck)
            it.checkInstalled = {QStringLiteral("path_exists"), hpath, QStringLiteral("file")};
        if (needsBackups)
            it.backupPaths = {hpath};
        return;
    }

    if (it.category == QLatin1String("webapps") || it.id.startsWith(QLatin1String("desktop:"))) {
        const QString wpath = !it.paths.isEmpty()
                                  ? it.paths.first()
                                  : (QStringLiteral("~/.local/share/applications/") + it.id.mid(8));
        if (needsUninstall) {
            it.uninstall = {true,
                            QStringLiteral("remove"),
                            {QStringLiteral("rm -f ") + shellPathTilde(wpath)},
                            false,
                            QStringLiteral("Removes user .desktop launcher / web app entry after backing it up."),
                            {}};
        }
        if (needsCheck)
            it.checkInstalled = {QStringLiteral("path_exists"), wpath, QStringLiteral("file")};
        if (needsBackups)
            it.backupPaths = {wpath};
        return;
    }

    if (it.category == QLatin1String("binaries") || it.id.startsWith(QLatin1String("binary:"))) {
        const QString bpath = !it.paths.isEmpty() ? it.paths.first()
                                                  : (QStringLiteral("~/.local/bin/") + it.id.mid(7));
        const bool isSysBin = (it.subcategory == QLatin1String("/usr/local/bin"))
                           || bpath.startsWith(QLatin1String("/usr/local/bin/"));
        bool reinstElev = isSysBin;
        for (const QString &cmd : it.reinstall.commands) {
            if (cmd.contains(QLatin1String("omarchy pkg ")) || cmd.contains(QLatin1String("sudo "))
                || cmd.contains(QLatin1String("pkexec "))) {
                reinstElev = true;
            }
        }
        if (reinstElev)
            it.reinstall.requiresElevation = true;

        if (needsUninstall) {
            if (isSysBin && it.source.type == QLatin1String("external-installer")) {
                it.uninstall = {false,
                                QStringLiteral("manual"),
                                {QStringLiteral("# Managed by external installer (%1); remove via vendor uninstaller").arg(bpath)},
                                true,
                                QStringLiteral("System-level symlink managed by an external /opt installer."),
                                {}};
            } else if (isSysBin) {
                it.uninstall = {true,
                                QStringLiteral("remove"),
                                {QStringLiteral("pkexec rm -f ") + shellPathTilde(bpath)},
                                true,
                                QStringLiteral("Removes local executable from /usr/local/bin (requires administrator privileges)."),
                                {}};
            } else {
                it.uninstall = {true,
                                QStringLiteral("remove"),
                                {QStringLiteral("rm -f ") + shellPathTilde(bpath)},
                                false,
                                QStringLiteral("Removes local binary/script after backing it up."),
                                {}};
            }
        }
        if (needsCheck)
            it.checkInstalled = {QStringLiteral("path_exists"), bpath, QStringLiteral("file")};
        if (needsBackups && !(isSysBin && it.source.type == QLatin1String("external-installer")))
            it.backupPaths = {bpath};
        if (needsWarnings) {
            if (isSysBin || reinstElev)
                addUnique(it.warnings, QStringLiteral("Requires administrator privileges"));
            if (isSysBin && it.source.type == QLatin1String("external-installer"))
                addUnique(it.warnings, QStringLiteral("Managed by external installer — remove via vendor uninstaller"));
            if (it.source.type == QLatin1String("local-script") && it.source.url.isEmpty())
                addUnique(it.warnings, QStringLiteral("Local script without upstream URL — keep backup before removing"));
            if (it.id == QLatin1String("binary:omarchy-system-report"))
                addUnique(it.warnings, QStringLiteral("Removing omarchy-system-report stops automatic report updates"));
        }
        return;
    }

    if (it.id.startsWith(QLatin1String("service-dropin:")) || it.subcategory == QLatin1String("user-dropin")
        || it.subcategory == QLatin1String("system-dropin")) {
        const bool isSys = it.id.startsWith(QLatin1String("service-dropin:system/"))
                        || it.subcategory == QLatin1String("system-dropin");
        const QString dpath = !it.paths.isEmpty()
                                  ? it.paths.first()
                                  : (isSys ? (QStringLiteral("/etc/systemd/system/") + it.id.mid(22))
                                           : (QStringLiteral("~/.config/systemd/user/") + it.id.mid(20)));
        if (isSys) {
            it.reinstall.requiresElevation = true;
            if (needsUninstall) {
                it.uninstall = {false,
                                QStringLiteral("manual"),
                                {QStringLiteral("# Manually inspect and remove %1 as root if no longer needed").arg(dpath)},
                                true,
                                QStringLiteral("System /etc file — manual action only to prevent system breakage."),
                                {}};
            }
            if (needsWarnings) {
                addUnique(it.warnings, QStringLiteral("Requires administrator privileges"));
                addUnique(it.warnings, QStringLiteral("System /etc file — manual action only"));
            }
        } else {
            if (needsUninstall) {
                it.uninstall = {true,
                                QStringLiteral("remove"),
                                {QStringLiteral("rm -f ") + shellPathTilde(dpath),
                                 QStringLiteral("systemctl --user daemon-reload")},
                                false,
                                QStringLiteral("Removes systemd user drop-in override after backing it up and reloads user systemd."),
                                {}};
            }
        }
        if (needsCheck && !dpath.isEmpty()) {
            it.checkInstalled = {QStringLiteral("path_exists"), dpath,
                                 !it.configDiff.sha256.isEmpty() ? (QStringLiteral("sha256:") + it.configDiff.sha256)
                                                                 : QStringLiteral("file")};
        }
        if (needsBackups && !dpath.isEmpty())
            it.backupPaths = {dpath};
        return;
    }

    if (it.category == QLatin1String("fonts") || it.id.startsWith(QLatin1String("font:"))) {
        const QString fpath = !it.paths.isEmpty() ? it.paths.first()
                                                  : (QStringLiteral("~/.local/share/fonts/") + it.id.mid(5));
        const bool isFile = fpath.endsWith(QLatin1String(".ttf"), Qt::CaseInsensitive)
                         || fpath.endsWith(QLatin1String(".otf"), Qt::CaseInsensitive)
                         || fpath.endsWith(QLatin1String(".ttc"), Qt::CaseInsensitive)
                         || fpath.endsWith(QLatin1String(".woff"), Qt::CaseInsensitive)
                         || fpath.endsWith(QLatin1String(".woff2"), Qt::CaseInsensitive);
        if (needsUninstall) {
            it.uninstall = {true,
                            QStringLiteral("remove"),
                            {(isFile ? QStringLiteral("rm -f ") : QStringLiteral("rm -rf ")) + shellPathTilde(fpath),
                             QStringLiteral("fc-cache -f")},
                            false,
                            QStringLiteral("Removes user font(s) after backing up and refreshes font cache."),
                            {}};
        }
        if (needsCheck && !fpath.isEmpty())
            it.checkInstalled = {QStringLiteral("path_exists"), fpath, isFile ? QStringLiteral("file") : QStringLiteral("directory")};
        if (needsBackups && !fpath.isEmpty())
            it.backupPaths = {fpath};
        return;
    }

    if (it.category == QLatin1String("services") || it.id.startsWith(QLatin1String("service:"))) {
        const bool isSys = (it.subcategory == QLatin1String("system"))
                        || it.id.startsWith(QLatin1String("service:system/"));
        QString unit = it.name;
        const int slash = it.id.indexOf(QLatin1Char('/'));
        if (slash > 0)
            unit = it.id.mid(slash + 1);
        if (isSys)
            it.reinstall.requiresElevation = true;
        if (needsUninstall) {
            it.uninstall = {true,
                            QStringLiteral("disable"),
                            {isSys ? (QStringLiteral("pkexec systemctl disable --now ") + unit)
                                   : (QStringLiteral("systemctl --user disable --now ") + unit)},
                            isSys,
                            isSys ? QStringLiteral("Stops and disables this systemd system unit (unit file kept on disk).")
                                  : QStringLiteral("Stops and disables this systemd user unit (unit file kept on disk)."),
                            {}};
        }
        if (needsCheck) {
            it.checkInstalled = {QStringLiteral("systemd_enabled"),
                                 (isSys ? QStringLiteral("system:") : QStringLiteral("user:")) + unit,
                                 QStringLiteral("enabled")};
        }
        if (needsBackups && !it.paths.isEmpty())
            it.backupPaths = it.paths;
        if (needsWarnings) {
            if (isSys)
                addUnique(it.warnings, QStringLiteral("Requires administrator privileges"));
            if (unit == QLatin1String("omarchy-system-report.timer"))
                addUnique(it.warnings, QStringLiteral("Disabling stops automatic scheduled report refreshes"));
        }
        return;
    }

    if (it.id.startsWith(QLatin1String("fstab:")) || it.source.type == QLatin1String("etc-fstab")) {
        const QString mountPt = it.id.startsWith(QLatin1String("fstab:")) ? it.id.mid(6) : it.name;
        it.reinstall.requiresElevation = true;
        if (needsUninstall) {
            it.uninstall = {false,
                            QStringLiteral("manual"),
                            {QStringLiteral("# Manually edit /etc/fstab to remove the mount entry for %1 and run 'sudo systemctl daemon-reload'")
                                 .arg(mountPt)},
                            true,
                            QStringLiteral("System /etc/fstab entry — manual action only to prevent boot or mount failures."),
                            {}};
        }
        if (needsCheck)
            it.checkInstalled = {QStringLiteral("manual"), QStringLiteral("/etc/fstab"), mountPt};
        if (needsBackups)
            it.backupPaths = {QStringLiteral("/etc/fstab")};
        if (needsWarnings) {
            addUnique(it.warnings, QStringLiteral("Requires administrator privileges"));
            addUnique(it.warnings, QStringLiteral("System /etc file — manual action only"));
        }
        return;
    }

    if (it.id.startsWith(QLatin1String("etc:")) || it.source.type == QLatin1String("etc-file")) {
        const QString epath = !it.paths.isEmpty() ? it.paths.first() : it.id.mid(4);
        it.reinstall.requiresElevation = true;
        if (needsUninstall) {
            it.uninstall = {false,
                            QStringLiteral("manual"),
                            {QStringLiteral("# Manually inspect and remove %1 as root if no longer needed").arg(epath)},
                            true,
                            QStringLiteral("System /etc file — manual action only to prevent system breakage."),
                            {}};
        }
        if (needsCheck) {
            it.checkInstalled = {QStringLiteral("path_exists"), epath,
                                 !it.configDiff.sha256.isEmpty() ? (QStringLiteral("sha256:") + it.configDiff.sha256)
                                                                 : QStringLiteral("file")};
        }
        if (needsBackups && !epath.isEmpty())
            it.backupPaths = {epath};
        if (needsWarnings) {
            addUnique(it.warnings, QStringLiteral("Requires administrator privileges"));
            addUnique(it.warnings, QStringLiteral("System /etc file — manual action only"));
        }
        return;
    }

    if (it.category == QLatin1String("ai_agents") || it.id.startsWith(QLatin1String("ai-model:"))) {
        const QString mpath = !it.paths.isEmpty() ? it.paths.first() : QString();
        const bool isOllama = it.id.startsWith(QLatin1String("ai-model:ollama/"))
                           || it.source.type == QLatin1String("ollama-model");
        if (needsUninstall) {
            if (isOllama) {
                const QString modelName = it.id.startsWith(QLatin1String("ai-model:ollama/")) ? it.id.mid(16) : it.name;
                it.uninstall = {true,
                                QStringLiteral("command"),
                                {QStringLiteral("ollama rm ") + modelName},
                                false,
                                QStringLiteral("Deletes local Ollama model to free disk space."),
                                {}};
            } else {
                it.uninstall = {true,
                                QStringLiteral("remove"),
                                {QStringLiteral("rm -f ") + shellPathTilde(mpath)},
                                false,
                                QStringLiteral("Deletes local GGUF model file to free disk space; re-downloadable via lms get."),
                                {}};
            }
        }
        if (needsCheck && !mpath.isEmpty())
            it.checkInstalled = {QStringLiteral("path_exists"), mpath, QStringLiteral("file")};
        if (needsWarnings) {
            addUnique(it.warnings,
                      isOllama ? QStringLiteral("Removed directly without local backup — re-downloadable via ollama pull")
                               : QStringLiteral("Removed directly without local backup — re-downloadable via lms get"));
        }
    }
}

bool matchesPathPrefix(const QString &itemPath, const QString &detectPath) {
    if (itemPath == detectPath)
        return true;
    const QString cleanDetect = detectPath.endsWith(QLatin1Char('/')) ? detectPath : (detectPath + QLatin1Char('/'));
    return itemPath.startsWith(cleanDetect);
}

} // namespace

void LiveReconciler::synthesizeMissingMetadata(ManifestDocument &doc) {
    QHash<QString, QJsonObject> rawPluginsById;
    QHash<QString, QJsonObject> rawThemesBySlug;
    QHash<QString, QJsonObject> rawOptByPath;
    QString activeBarId;

    hoistRawSectionsIntoItems(doc, rawPluginsById, rawThemesBySlug, rawOptByPath, activeBarId);

    for (CustomizationItem &it : doc.items) {
        synthesizeItemMetadata(it, rawPluginsById, rawThemesBySlug, rawOptByPath, activeBarId);
    }

    // Build item index for stack linking
    QHash<QString, int> itemIdxById;
    itemIdxById.reserve(doc.items.size());
    for (int i = 0; i < doc.items.size(); ++i)
        itemIdxById.insert(doc.items.at(i).id, i);

    for (CompositeStack &st : doc.stacks) {
        // Infer memberIds for v1.0 manifests that lacked stack.member_ids
        if (st.memberIds.isEmpty()) {
            const QString combinedText = st.summary + QLatin1Char(' ') + st.reinstallCommands.join(QLatin1Char(' '));
            for (const CustomizationItem &it : doc.items) {
                bool matched = false;
                for (const QString &dp : st.detectPaths) {
                    for (const QString &ip : it.paths) {
                        if (matchesPathPrefix(ip, dp)) {
                            matched = true;
                            break;
                        }
                    }
                    if (matched)
                        break;
                }
                if (!matched && !it.name.isEmpty() && it.name.size() >= 4) {
                    if (it.category == QLatin1String("packages") || it.category == QLatin1String("services")
                        || it.category == QLatin1String("plugins")) {
                        const QRegularExpression tokRe(
                            QStringLiteral("(?:^|[^A-Za-z0-9._-])") + QRegularExpression::escape(it.name)
                            + QStringLiteral("(?:$|[^A-Za-z0-9._-])"));
                        if (tokRe.match(combinedText).hasMatch())
                            matched = true;
                    }
                }
                if (matched)
                    addUnique(st.memberIds, it.id);
            }
        }

        // Propagate stackIds onto member items
        for (const QString &mid : st.memberIds) {
            const auto found = itemIdxById.constFind(mid);
            if (found != itemIdxById.constEnd())
                addUnique(doc.items[found.value()].stackIds, st.id);
        }

        // Synthesize stack uninstall commands / warnings if missing (v1.0)
        if (st.uninstallCommands.isEmpty() && !st.memberIds.isEmpty()) {
            // Order: services -> hooks -> plugins -> themes -> configs -> webapps -> binaries -> packages
            static const QStringList uninstallOrder = {
                QStringLiteral("services"), QStringLiteral("hooks"), QStringLiteral("plugins"),
                QStringLiteral("themes"), QStringLiteral("configs"), QStringLiteral("webapps"),
                QStringLiteral("binaries"), QStringLiteral("external_software"), QStringLiteral("languages"),
                QStringLiteral("packages"), QStringLiteral("system"), QStringLiteral("ai_agents"),
            };
            for (const QString &cat : uninstallOrder) {
                for (const QString &mid : st.memberIds) {
                    const auto found = itemIdxById.constFind(mid);
                    if (found == itemIdxById.constEnd())
                        continue;
                    const CustomizationItem &member = doc.items.at(found.value());
                    if (member.category != cat)
                        continue;
                    for (const QString &cmd : member.uninstall.commands)
                        addUnique(st.uninstallCommands, cmd);
                }
            }
        }

        if (st.warnings.isEmpty()) {
            bool anyElev = false;
            bool anyEtc = false;
            for (const QString &mid : st.memberIds) {
                const auto found = itemIdxById.constFind(mid);
                if (found == itemIdxById.constEnd())
                    continue;
                const CustomizationItem &member = doc.items.at(found.value());
                if (member.uninstall.requiresElevation || member.reinstall.requiresElevation)
                    anyElev = true;
                if (member.source.type == QLatin1String("etc-fstab") || member.source.type == QLatin1String("etc-file"))
                    anyEtc = true;
            }
            if (anyElev)
                addUnique(st.warnings, QStringLiteral("Requires administrator privileges."));
            if (anyEtc)
                addUnique(st.warnings, QStringLiteral("Includes system /etc entries — manual review required."));
        }

        st.totalMemberCount = st.memberIds.size();
    }

    for (CustomizationItem &it : doc.items) {
        if (it.stackIds.size() > 1) {
            const QString msg = QStringLiteral("Shared across %1 composite stacks (%2)")
                                    .arg(it.stackIds.size())
                                    .arg(it.stackIds.join(QStringLiteral(", ")));
            addUnique(it.warnings, msg);
        }
    }
}

LiveStatus LiveReconciler::probeItem(const CustomizationItem &item, const ScanSnapshot &live, const SystemPaths &paths,
                                     bool isLocalAudit, QString *detailOut) {
    auto finish = [&](LiveStatus status, const QString &detail) {
        if (detailOut)
            *detailOut = detail;
        return status;
    };

    // If a test harness supplies a synthetic local-audit snapshot with pre-set liveStatus
    // and no live probe maps populated, preserve its status instead of falsely marking missing.
    if (isLocalAudit && !snapshotHasProbeData(live) && item.liveStatus != LiveStatus::Unknown) {
        return finish(item.liveStatus, item.liveDetail);
    }

    // Strict manual-only system/fstab/etc items (never automated, still probe disk read-only for liveDetail).
    if (item.source.type == QLatin1String("etc-fstab") || item.id.startsWith(QLatin1String("fstab:"))
        || item.checkInstalled.type == QLatin1String("manual")) {
        const QString mountPt = item.id.startsWith(QLatin1String("fstab:")) ? item.id.mid(6) : item.name;
        const bool present = fstabContainsMount(mountPt, item.checkInstalled.expected, paths);
        return finish(LiveStatus::ManualOnly,
                      present ? QStringLiteral("Mount entry found in /etc/fstab (manual edit only)")
                              : QStringLiteral("Mount entry not in /etc/fstab (manual edit only)"));
    }

    if (item.source.type == QLatin1String("etc-file") || item.id.startsWith(QLatin1String("etc:"))) {
        const QString target = !item.checkInstalled.target.isEmpty()
                                   ? item.checkInstalled.target
                                   : (!item.paths.isEmpty() ? item.paths.first() : item.id.mid(4));
        const QString resolved = resolveSystemPath(target, paths);
        const QFileInfo fi(resolved);
        if (!fi.exists())
            return finish(LiveStatus::ManualOnly, QStringLiteral("Absent on disk (manual /etc file)"));
        if (item.checkInstalled.expected.startsWith(QLatin1String("sha256:"))) {
            const QString expectedSha = item.checkInstalled.expected.mid(7).toLower();
            const QString liveSha = sha256File(resolved);
            if (!liveSha.isEmpty() && liveSha == expectedSha)
                return finish(LiveStatus::ManualOnly, QStringLiteral("Matches on disk (manual /etc file)"));
            return finish(LiveStatus::ManualOnly, QStringLiteral("Present on disk with different content (manual /etc file)"));
        }
        return finish(LiveStatus::ManualOnly, QStringLiteral("Present on disk (manual /etc file)"));
    }

    if (item.source.type == QLatin1String("external-installer") && !item.reinstall.supported && !item.uninstall.supported) {
        const QString target = !item.checkInstalled.target.isEmpty()
                                   ? item.checkInstalled.target
                                   : (!item.paths.isEmpty() ? item.paths.first() : QString());
        const bool exists = !target.isEmpty() && QFileInfo(resolveSystemPath(target, paths)).exists();
        return finish(LiveStatus::ManualOnly,
                      exists ? QStringLiteral("Present at %1 (manual external installer)").arg(target)
                             : QStringLiteral("Absent at %1 (manual external installer)").arg(target));
    }

    QString checkType = item.checkInstalled.type;
    QString target = item.checkInstalled.target;
    QString expected = item.checkInstalled.expected;

    // Fallback inference if probeItem() was called directly on an unsynthesized item
    if (checkType.isEmpty()) {
        if (item.id.startsWith(QLatin1String("pkg-removed:"))) {
            checkType = QStringLiteral("pacman_pkg");
            target = item.id.mid(12);
            expected = QStringLiteral("absent");
        } else if (item.id.startsWith(QLatin1String("flatpak:")) || item.subcategory == QLatin1String("flatpak")
                   || item.source.type == QLatin1String("flatpak")) {
            checkType = QStringLiteral("flatpak_app");
            target = item.id.startsWith(QLatin1String("flatpak:")) ? item.id.mid(8) : item.name;
            expected = QStringLiteral("installed");
        } else if (item.id.startsWith(QLatin1String("pkg:")) || item.category == QLatin1String("packages")) {
            checkType = QStringLiteral("pacman_pkg");
            target = item.id.startsWith(QLatin1String("pkg:")) ? item.id.mid(4) : item.name;
            expected = QStringLiteral("installed");
        } else if (item.id.startsWith(QLatin1String("plugin:")) || item.category == QLatin1String("plugins")) {
            checkType = QStringLiteral("plugin_active");
            target = item.id.startsWith(QLatin1String("plugin:")) ? item.id.mid(7) : item.name;
            expected = item.active ? QStringLiteral("active") : QStringLiteral("installed");
        } else if (item.id.startsWith(QLatin1String("theme:")) || item.category == QLatin1String("themes")) {
            checkType = QStringLiteral("theme_installed");
            target = item.id.startsWith(QLatin1String("theme:")) ? item.id.mid(6) : item.name;
            expected = item.manifestStatus == QLatin1String("active") ? QStringLiteral("active")
                                                                      : QStringLiteral("installed");
        } else if (item.id.startsWith(QLatin1String("service:")) || item.category == QLatin1String("services")) {
            checkType = QStringLiteral("systemd_enabled");
            const bool isSys = item.subcategory == QLatin1String("system") || item.id.startsWith(QLatin1String("service:system/"));
            const int slash = item.id.indexOf(QLatin1Char('/'));
            const QString unit = slash > 0 ? item.id.mid(slash + 1) : item.name;
            target = (isSys ? QStringLiteral("system:") : QStringLiteral("user:")) + unit;
            expected = QStringLiteral("enabled");
        } else if (item.id.startsWith(QLatin1String("default:")) || item.category == QLatin1String("defaults")) {
            checkType = QStringLiteral("omarchy_default");
            target = item.id.startsWith(QLatin1String("default:")) ? item.id.mid(8) : item.subcategory;
            if (target == QLatin1String("internal-monitor-scale"))
                target = QStringLiteral("internal_monitor_scale");
            expected = item.source.current;
        } else if (!item.paths.isEmpty()) {
            checkType = QStringLiteral("path_exists");
            target = item.paths.first();
            expected = target.endsWith(QLatin1Char('/')) ? QStringLiteral("directory") : QStringLiteral("file");
        }
    }

    // 1. pacman_pkg
    if (checkType == QLatin1String("pacman_pkg")) {
        const bool expectAbsent = (expected == QLatin1String("absent")) || item.id.startsWith(QLatin1String("pkg-removed:"));
        const bool isInstalled = live.installedPackages.contains(target);

        if (expectAbsent) {
            if (!isInstalled || live.missingStockPackages.contains(target))
                return finish(LiveStatus::RemovedFromStock, QStringLiteral("Absent from stock omarchy-base.packages"));
            const QString ver = live.installedPackages.value(target);
            if (!isLocalAudit) {
                return finish(LiveStatus::Differs,
                              QStringLiteral("Installed locally (%1); manifest removed from stock").arg(ver));
            }
            return finish(LiveStatus::Installed, QStringLiteral("Installed locally (%1)").arg(ver));
        }

        if (isInstalled) {
            const QString ver = live.installedPackages.value(target);
            if (!item.source.version.isEmpty() && !ver.isEmpty() && item.source.version != ver) {
                return finish(LiveStatus::Installed,
                              QStringLiteral("Installed (%1; manifest %2)").arg(ver, item.source.version));
            }
            return finish(LiveStatus::Installed,
                          ver.isEmpty() ? QStringLiteral("Installed") : QStringLiteral("Installed (%1)").arg(ver));
        }
        return finish(LiveStatus::NotInstalled, QStringLiteral("Package '%1' is not installed").arg(target));
    }

    // 1b. flatpak_app
    if (checkType == QLatin1String("flatpak_app")) {
        if (live.installedFlatpaks.contains(target)) {
            const QString origin = live.installedFlatpaks.value(target);
            return finish(LiveStatus::Installed,
                          origin.isEmpty() ? QStringLiteral("Installed (Flatpak)")
                                           : QStringLiteral("Installed via Flatpak (%1)").arg(origin));
        }
        return finish(LiveStatus::NotInstalled, QStringLiteral("Flatpak app '%1' is not installed").arg(target));
    }

    // 2. omarchy_default
    if (checkType == QLatin1String("omarchy_default")) {
        QString liveVal;
        if (target == QLatin1String("channel")) {
            liveVal = normalizeChannelSlug(live.omarchyChannel);
        } else {
            liveVal = live.defaults.value(target);
            if (liveVal.isEmpty() && target == QLatin1String("internal_monitor_scale")) {
                liveVal = readTextSmall(
                              resolveSystemPath(QStringLiteral("~/.local/state/omarchy/toggles/hypr/internal-monitor-scale"),
                                                paths))
                              .trimmed();
            }
        }

        const QString expVal = expected.isEmpty() ? item.source.current : expected;
        bool matches = false;
        if (target == QLatin1String("channel")) {
            matches = (normalizeChannelSlug(liveVal) == normalizeChannelSlug(expVal));
        } else if (target == QLatin1String("theme")) {
            matches = !liveVal.isEmpty() && (slugify(liveVal) == slugify(expVal));
        } else if (target == QLatin1String("browser")) {
            matches = !liveVal.isEmpty() && (normalizeBrowser(liveVal) == normalizeBrowser(expVal));
        } else if (target == QLatin1String("terminal")) {
            matches = !liveVal.isEmpty() && (normalizeTerminal(liveVal) == normalizeTerminal(expVal));
        } else {
            matches = !liveVal.isEmpty() && (liveVal.trimmed().compare(expVal.trimmed(), Qt::CaseInsensitive) == 0);
        }

        if (matches)
            return finish(LiveStatus::Installed, QStringLiteral("Matches (%1)").arg(liveVal));

        const bool liveUnset = liveVal.isEmpty() || liveVal == QLatin1String("unknown")
                            || liveVal == QLatin1String("(none)") || liveVal == QLatin1String("auto");
        if (liveUnset && (target == QLatin1String("agent") || target == QLatin1String("internal_monitor_scale")
                          || liveVal.isEmpty())) {
            return finish(LiveStatus::NotInstalled,
                          QStringLiteral("Not set locally (manifest: %1)").arg(expVal));
        }
        return finish(LiveStatus::Differs, QStringLiteral("Local: %1 (manifest: %2)").arg(liveVal, expVal));
    }

    // 3. plugin_active
    if (checkType == QLatin1String("plugin_active")) {
        const bool inSnapshot = live.installedPlugins.contains(target);
        const QString pluginDir = resolveSystemPath(QStringLiteral("~/.config/omarchy/plugins/") + target, paths);
        const bool dirExists = QFileInfo(pluginDir).isDir();
        if (!inSnapshot && !dirExists) {
            if (!isLocalAudit && !item.reinstall.supported && item.source.type == QLatin1String("local-plugin")) {
                return finish(LiveStatus::ManualOnly,
                              QStringLiteral("Local plugin not installed — manual copy required"));
            }
            return finish(LiveStatus::NotInstalled, QStringLiteral("Plugin '%1' is not installed").arg(target));
        }

        const QVariantMap info = live.installedPlugins.value(target);
        const bool liveActive = info.value(QStringLiteral("active")).toBool() || live.activePluginIds.contains(target);
        const bool liveDirty = info.value(QStringLiteral("dirty")).toBool();
        const QString liveCommit = info.value(QStringLiteral("commit")).toString();
        const QString liveRemote = info.value(QStringLiteral("remote")).toString();
        const bool expectActive = (expected == QLatin1String("active"));

        if (expectActive && !liveActive) {
            return finish(LiveStatus::Differs, QStringLiteral("Installed but inactive (manifest expects active)"));
        }
        if (!expectActive && liveActive && !isLocalAudit) {
            return finish(LiveStatus::Differs, QStringLiteral("Installed and active (manifest had inactive)"));
        }
        if (liveDirty) {
            return finish(LiveStatus::Differs,
                          liveActive ? QStringLiteral("Active with uncommitted local git edits")
                                     : QStringLiteral("Installed with uncommitted local git edits"));
        }
        if (!item.source.commit.isEmpty() && !liveCommit.isEmpty() && item.source.commit != liveCommit) {
            return finish(LiveStatus::Differs,
                          QStringLiteral("Commit differs (local %1 vs manifest %2)").arg(liveCommit, item.source.commit));
        }
        if (!item.source.url.isEmpty() && !liveRemote.isEmpty()
            && normalizeGitUrl(item.source.url) != normalizeGitUrl(liveRemote)) {
            return finish(LiveStatus::Differs, QStringLiteral("Git remote differs (%1)").arg(liveRemote));
        }
        return finish(LiveStatus::Installed,
                      liveActive ? QStringLiteral("Installed and active") : QStringLiteral("Installed (inactive)"));
    }

    // 4. theme_installed
    if (checkType == QLatin1String("theme_installed")) {
        const bool inSnapshot = live.installedThemes.contains(target);
        const QString themeDir = resolveSystemPath(QStringLiteral("~/.config/omarchy/themes/") + target, paths);
        const bool dirExists = QFileInfo(themeDir).isDir();
        if (!inSnapshot && !dirExists) {
            if (!isLocalAudit && !item.reinstall.supported
                && (item.source.type == QLatin1String("local-theme")
                    || item.source.type == QLatin1String("stock-theme-overlay"))) {
                return finish(LiveStatus::ManualOnly,
                              QStringLiteral("Local theme/overlay not installed — manual copy required"));
            }
            return finish(LiveStatus::NotInstalled, QStringLiteral("Theme '%1' is not installed").arg(target));
        }

        const QVariantMap info = live.installedThemes.value(target);
        const bool liveActive = info.value(QStringLiteral("active")).toBool()
                             || (!live.defaults.value(QStringLiteral("theme")).isEmpty()
                                 && slugify(live.defaults.value(QStringLiteral("theme"))) == slugify(target));
        const bool liveDirty = info.value(QStringLiteral("dirty")).toBool();
        const QString liveCommit = info.value(QStringLiteral("commit")).toString();
        const bool expectActive = (expected == QLatin1String("active"));

        if (liveDirty)
            return finish(LiveStatus::Differs, QStringLiteral("Theme has uncommitted local git edits"));
        if (expectActive && !liveActive)
            return finish(LiveStatus::Differs, QStringLiteral("Theme installed but not currently active"));
        if (!item.source.commit.isEmpty() && !liveCommit.isEmpty() && item.source.commit != liveCommit) {
            return finish(LiveStatus::Differs,
                          QStringLiteral("Commit differs (local %1 vs manifest %2)").arg(liveCommit, item.source.commit));
        }
        return finish(LiveStatus::Installed, liveActive ? QStringLiteral("Installed and active") : QStringLiteral("Installed"));
    }

    // 5. systemd_enabled
    if (checkType == QLatin1String("systemd_enabled")) {
        QString scope = QStringLiteral("user");
        QString unit = target;
        const int colon = target.indexOf(QLatin1Char(':'));
        if (colon > 0) {
            scope = target.left(colon);
            unit = target.mid(colon + 1);
        }
        const bool enabled = (scope == QLatin1String("system")) ? live.enabledSystemUnits.contains(unit)
                                                               : live.enabledUserUnits.contains(unit);
        if (enabled)
            return finish(LiveStatus::Installed, QStringLiteral("Enabled (%1 unit)").arg(scope));

        if (!item.paths.isEmpty() && QFileInfo(resolveSystemPath(item.paths.first(), paths)).exists())
            return finish(LiveStatus::NotInstalled, QStringLiteral("Unit file present but disabled"));
        return finish(LiveStatus::NotInstalled, QStringLiteral("Unit '%1' is not enabled").arg(unit));
    }

    // 6. mise_tool
    if (checkType == QLatin1String("mise_tool")) {
        if (!live.miseTools.contains(target))
            return finish(LiveStatus::NotInstalled, QStringLiteral("mise tool '%1' is not installed").arg(target));
        const QString liveVer = live.miseTools.value(target);
        if (expected.isEmpty() || liveVer == expected || liveVer.startsWith(expected + QLatin1Char('.')))
            return finish(LiveStatus::Installed, QStringLiteral("Installed (%1)").arg(liveVer));
        return finish(LiveStatus::Differs, QStringLiteral("Local: %1 (manifest: %2)").arg(liveVer, expected));
    }

    // 7. git_repo
    if (checkType == QLatin1String("git_repo")) {
        const QString resolved = resolveSystemPath(target, paths);
        if (QFileInfo(resolved + QStringLiteral("/.git")).exists())
            return finish(LiveStatus::Installed, QStringLiteral("Git repository present at %1").arg(target));
        if (QFileInfo(resolved).isDir())
            return finish(LiveStatus::Differs, QStringLiteral("Directory exists at %1 without .git").arg(target));
        return finish(LiveStatus::NotInstalled, QStringLiteral("Repository not cloned at %1").arg(target));
    }

    // 8. path_exists
    if (checkType == QLatin1String("path_exists")) {
        const QString resolved = resolveSystemPath(target, paths);
        const QFileInfo fi(resolved);
        if (!fi.exists() && !fi.isSymLink()) {
            const bool isManualLocal = !isLocalAudit && !item.reinstall.supported
                                    && ((item.source.type == QLatin1String("local-script") && item.source.url.isEmpty())
                                        || item.source.type == QLatin1String("appimage")
                                        || item.source.type == QLatin1String("local-plugin")
                                        || item.source.type == QLatin1String("local-theme"));
            if (isManualLocal)
                return finish(LiveStatus::ManualOnly, QStringLiteral("Not present locally — manual setup required"));
            return finish(LiveStatus::NotInstalled, QStringLiteral("Not found at %1").arg(target));
        }

        if (expected == QLatin1String("directory")) {
            if (fi.isDir())
                return finish(LiveStatus::Installed, QStringLiteral("Directory present at %1").arg(target));
            return finish(LiveStatus::Differs, QStringLiteral("Expected directory, found file at %1").arg(target));
        }

        if (expected.startsWith(QLatin1String("sha256:"))) {
            const QString expectedSha = expected.mid(7).toLower();
            const QString liveSha = sha256File(resolved);
            if (!liveSha.isEmpty() && liveSha == expectedSha)
                return finish(LiveStatus::Installed, QStringLiteral("Matches manifest checksum"));
            return finish(LiveStatus::Differs, QStringLiteral("Present at %1 with different content").arg(target));
        }

        return finish(LiveStatus::Installed, QStringLiteral("Present at %1").arg(target));
    }

    return finish(LiveStatus::ManualOnly, QStringLiteral("Manual verification required"));
}

void LiveReconciler::reconcileStack(CompositeStack &stack, const QHash<QString, CustomizationItem> &itemsById,
                                    const SystemPaths &paths) {
    int total = 0;
    int installed = 0;
    int differs = 0;
    int manual = 0;
    int manualPresent = 0;
    int removedStock = 0;
    bool allOnlyMachine = true;
    stack.earliestMachineCreatedAt = {};
    stack.latestMachineModifiedAt = {};
    stack.latestManifestUpdatedAt = {};

    for (const QString &mid : stack.memberIds) {
        const auto found = itemsById.constFind(mid);
        if (found == itemsById.constEnd())
            continue;
        ++total;
        const CustomizationItem &member = found.value();
        if (member.driftDirection != QLatin1String("only_machine"))
            allOnlyMachine = false;
        if (member.machineCreatedAt.isValid()
            && (!stack.earliestMachineCreatedAt.isValid()
                || member.machineCreatedAt < stack.earliestMachineCreatedAt)) {
            stack.earliestMachineCreatedAt = member.machineCreatedAt;
        }
        if (member.machineModifiedAt.isValid()
            && (!stack.latestMachineModifiedAt.isValid()
                || member.machineModifiedAt > stack.latestMachineModifiedAt)) {
            stack.latestMachineModifiedAt = member.machineModifiedAt;
        }
        if (member.manifestUpdatedAt.isValid()
            && (!stack.latestManifestUpdatedAt.isValid()
                || member.manifestUpdatedAt > stack.latestManifestUpdatedAt)) {
            stack.latestManifestUpdatedAt = member.manifestUpdatedAt;
        }
        switch (member.liveStatus) {
        case LiveStatus::Installed:
            ++installed;
            break;
        case LiveStatus::Differs:
            ++differs;
            break;
        case LiveStatus::RemovedFromStock:
            ++removedStock;
            break;
        case LiveStatus::ManualOnly:
            ++manual;
            if (isManualMemberPresent(member, paths))
                ++manualPresent;
            break;
        case LiveStatus::NotInstalled:
        case LiveStatus::Unknown:
            break;
        }
    }

    stack.totalMemberCount = total;
    stack.installedMemberCount = installed + manualPresent;

    if (total == 0) {
        int foundDetect = 0;
        for (const QString &dp : stack.detectPaths) {
            const QFileInfo fi(resolveSystemPath(dp, paths));
            if (fi.exists() || fi.isSymLink())
                ++foundDetect;
        }
        if (stack.detectPaths.isEmpty()) {
            stack.liveStatus = LiveStatus::ManualOnly;
            stack.active = false;
        } else if (foundDetect == stack.detectPaths.size()) {
            stack.liveStatus = LiveStatus::Installed;
            stack.active = true;
        } else if (foundDetect > 0) {
            stack.liveStatus = LiveStatus::Differs;
            stack.active = true;
        } else {
            stack.liveStatus = LiveStatus::NotInstalled;
            stack.active = false;
        }
        return;
    }

    if (manual == total && manualPresent == 0) {
        stack.liveStatus = LiveStatus::ManualOnly;
        stack.active = false;
    } else if (stack.installedMemberCount == total && differs == 0 && removedStock == 0) {
        stack.liveStatus = LiveStatus::Installed;
        stack.active = true;
    } else if (stack.installedMemberCount == 0 && differs == 0 && removedStock == 0) {
        stack.liveStatus = LiveStatus::NotInstalled;
        stack.active = false;
    } else {
        stack.liveStatus = LiveStatus::Differs;
        stack.active = (stack.installedMemberCount > 0 || differs > 0);
    }

    if (total > 0 && allOnlyMachine) {
        stack.driftDirection = QStringLiteral("only_machine");
    } else if (stack.liveStatus == LiveStatus::NotInstalled
               || (stack.liveStatus == LiveStatus::ManualOnly && manualPresent == 0)) {
        stack.driftDirection = QStringLiteral("only_manifest");
    } else if (stack.liveStatus == LiveStatus::Installed) {
        stack.driftDirection = QStringLiteral("in_sync");
    } else if (stack.latestMachineModifiedAt.isValid() && stack.latestManifestUpdatedAt.isValid()) {
        const qint64 delta = stack.latestManifestUpdatedAt.secsTo(stack.latestMachineModifiedAt);
        if (delta > 2)
            stack.driftDirection = QStringLiteral("machine_newer");
        else if (delta < -2)
            stack.driftDirection = QStringLiteral("manifest_newer");
        else
            stack.driftDirection.clear();
    } else if (stack.latestMachineModifiedAt.isValid()) {
        stack.driftDirection = QStringLiteral("machine_newer");
    } else if (stack.latestManifestUpdatedAt.isValid()) {
        stack.driftDirection = QStringLiteral("manifest_newer");
    } else {
        stack.driftDirection.clear();
    }
}

ManifestDocument LiveReconciler::reconcile(const ManifestDocument &target, const ScanSnapshot &live,
                                           const SystemPaths &paths, bool isLocalAudit) {
    ManifestDocument result = target;
    synthesizeMissingMetadata(result);

    const QDateTime docGenDt = parseIsoTimestamp(result.generatedAt);
    QHash<QString, CustomizationItem> itemsById;
    itemsById.reserve(result.items.size());

    for (int i = 0; i < result.items.size(); ++i) {
        CustomizationItem &item = result.items[i];
        if (item.manifestIndex < 0)
            item.manifestIndex = i;

        // If a safe user-space payload/content/diff is available, mark reinstall supported so
        // UI/CLI and probeItem treat it as an actionable apply rather than ManualOnly.
        if (!item.reinstall.supported && hasApplyableUserPayload(item, result.bundleRootDir, paths)) {
            item.reinstall.supported = true;
            if (item.reinstall.method.isEmpty())
                item.reinstall.method = QStringLiteral("copy-config");
        }

        QString detail;
        item.liveStatus = probeItem(item, live, paths, isLocalAudit, &detail);
        item.liveDetail = detail;

        if (isLocalAudit) {
            if (!item.manifestUpdatedAt.isValid())
                item.manifestUpdatedAt = item.machineModifiedAt.isValid() ? item.machineModifiedAt : docGenDt;
            if (!item.manifestAddedAt.isValid())
                item.manifestAddedAt = item.machineCreatedAt.isValid() ? item.machineCreatedAt : item.manifestUpdatedAt;
            item.driftDirection = QStringLiteral("only_machine");
        } else {
            // Preserve the imported manifest's own recorded timestamps before overwriting
            // machine* fields with THIS machine's live state.
            if (!item.manifestUpdatedAt.isValid())
                item.manifestUpdatedAt = item.machineModifiedAt.isValid() ? item.machineModifiedAt : docGenDt;
            if (!item.manifestAddedAt.isValid())
                item.manifestAddedAt = item.machineCreatedAt.isValid() ? item.machineCreatedAt : item.manifestUpdatedAt;

            // Populate THIS machine's live timestamps from `live` snapshot or direct stat.
            item.machineCreatedAt = {};
            item.machineModifiedAt = {};
            item.machineTimestampSource.clear();

            const auto liveIt = live.liveItemsById.constFind(item.id);
            if (liveIt != live.liveItemsById.constEnd() && item.liveStatus != LiveStatus::NotInstalled) {
                item.machineCreatedAt = liveIt->machineCreatedAt;
                item.machineModifiedAt = liveIt->machineModifiedAt;
                item.machineTimestampSource = liveIt->machineTimestampSource;
                if (!item.upstreamCommitAt.isValid())
                    item.upstreamCommitAt = liveIt->upstreamCommitAt;
            } else if (item.checkInstalled.type == QLatin1String("pacman_pkg")) {
                const QString pkg = item.checkInstalled.target;
                if (item.liveStatus == LiveStatus::RemovedFromStock) {
                    if (live.pacmanLastRemoved.contains(pkg)) {
                        item.machineModifiedAt = live.pacmanLastRemoved.value(pkg);
                        item.machineCreatedAt = item.machineModifiedAt;
                        item.machineTimestampSource = QStringLiteral("pacman_log_remove");
                    }
                } else if (item.liveStatus != LiveStatus::NotInstalled) {
                    if (live.pacmanFirstInstalled.contains(pkg))
                        item.machineCreatedAt = live.pacmanFirstInstalled.value(pkg);
                    if (live.pacmanLastModified.contains(pkg)) {
                        item.machineModifiedAt = live.pacmanLastModified.value(pkg);
                        item.machineTimestampSource =
                            live.pacmanTimestampSource.value(pkg, QStringLiteral("pacman_db"));
                    }
                    if (!item.machineCreatedAt.isValid())
                        item.machineCreatedAt = item.machineModifiedAt;
                }
            } else if (item.liveStatus != LiveStatus::NotInstalled && !item.paths.isEmpty()) {
                const QFileInfo fi(resolveSystemPath(item.paths.constFirst(), paths));
                if (fi.exists() || fi.isSymLink()) {
                    if (fi.lastModified().isValid()) {
                        item.machineModifiedAt = fi.lastModified().toUTC();
                        item.machineTimestampSource = QStringLiteral("file_mtime");
                    }
                    item.machineCreatedAt = fi.birthTime().isValid() ? fi.birthTime().toUTC() : item.machineModifiedAt;
                }
            }

            // Compute directional drift between this machine and the imported manifest.
            if (item.liveStatus == LiveStatus::NotInstalled) {
                item.driftDirection = QStringLiteral("only_manifest");
            } else if (item.liveStatus == LiveStatus::Installed || item.liveStatus == LiveStatus::RemovedFromStock) {
                item.driftDirection = QStringLiteral("in_sync");
            } else if (item.liveStatus == LiveStatus::ManualOnly && !isManualMemberPresent(item, paths)) {
                item.driftDirection = QStringLiteral("only_manifest");
            } else if (item.machineModifiedAt.isValid() && item.manifestUpdatedAt.isValid()) {
                const qint64 delta = item.manifestUpdatedAt.secsTo(item.machineModifiedAt);
                if (delta > 2)
                    item.driftDirection = QStringLiteral("machine_newer");
                else if (delta < -2)
                    item.driftDirection = QStringLiteral("manifest_newer");
                else
                    item.driftDirection.clear();
            } else if (item.machineModifiedAt.isValid()) {
                item.driftDirection = QStringLiteral("machine_newer");
            } else if (item.manifestUpdatedAt.isValid()) {
                item.driftDirection = QStringLiteral("manifest_newer");
            } else {
                item.driftDirection.clear();
            }
        }

        itemsById.insert(item.id, item);
    }

    // Compute diff line stats, 3-way live-vs-manifest diffs, and plain-language summaries.
    for (CustomizationItem &item : result.items) {
        if (!item.configDiff.unifiedDiff.isEmpty()) {
            const DiffStats st = countUnifiedDiffLines(item.configDiff.unifiedDiff);
            item.configDiff.addedLines = st.added;
            item.configDiff.removedLines = st.removed;
        } else if (!item.configDiff.content.isEmpty()) {
            item.configDiff.addedLines = splitLines(item.configDiff.content).size();
            item.configDiff.removedLines = 0;
        }

        item.configDiff.liveUnifiedDiff.clear();
        item.configDiff.liveAddedLines = 0;
        item.configDiff.liveRemovedLines = 0;

        if (!isLocalAudit
            && (item.liveStatus == LiveStatus::Differs
                || (item.liveStatus == LiveStatus::ManualOnly
                    && item.liveDetail.contains(QLatin1String("different content"))))
            && !item.paths.isEmpty()) {
            const QString rawTarget = item.paths.constFirst();
            const QString resolvedLive = resolveSystemPath(rawTarget, paths);
            if (QFileInfo(resolvedLive).isFile()) {
                const QString liveText = readTextSmall(resolvedLive);
                QString manifestText;
                bool haveManifestText = false;

                if (!item.configDiff.content.isEmpty()) {
                    manifestText = item.configDiff.content;
                    haveManifestText = true;
                } else {
                    for (const PayloadFile &pf : item.payloadFiles) {
                        if (pf.isBinary)
                            continue;
                        if (pf.targetPath == rawTarget || paths.expandHome(pf.targetPath) == resolvedLive) {
                            if (!pf.content.isEmpty()) {
                                manifestText = pf.content;
                                haveManifestText = true;
                                break;
                            }
                            if (!pf.bundleRelPath.isEmpty() && !result.bundleRootDir.isEmpty()) {
                                const QString src =
                                    QDir::cleanPath(result.bundleRootDir + QLatin1Char('/') + pf.bundleRelPath);
                                if (src.startsWith(QDir::cleanPath(result.bundleRootDir) + QLatin1Char('/'))
                                    && QFileInfo(src).isFile()) {
                                    manifestText = readTextSmall(src);
                                    haveManifestText = true;
                                    break;
                                }
                            }
                        }
                    }
                }
                if (!haveManifestText && !item.configDiff.unifiedDiff.isEmpty()) {
                    QString stockPath = item.configDiff.stockPath;
                    if (stockPath.isEmpty() && rawTarget.startsWith(QLatin1String("~/.config/")))
                        stockPath = paths.omarchyShareDir + QStringLiteral("/config/") + rawTarget.mid(10);
                    else if (stockPath.isEmpty() && rawTarget == QLatin1String("~/.bashrc"))
                        stockPath = paths.omarchyShareDir + QStringLiteral("/default/bashrc");
                    if (!stockPath.isEmpty() && QFileInfo(stockPath).isFile()) {
                        const QString stockText = readTextSmall(stockPath);
                        bool ok = false;
                        const QString reconstructed =
                            applyUnifiedPatchInMemory(stockText, item.configDiff.unifiedDiff, &ok);
                        if (ok) {
                            manifestText = reconstructed;
                            haveManifestText = true;
                        }
                    }
                }

                if (haveManifestText) {
                    const QStringList dlines = computeUnifiedDiffLines(
                        splitLines(liveText), splitLines(manifestText),
                        QStringLiteral("This Machine: ") + rawTarget,
                        QStringLiteral("Manifest: ") + rawTarget);
                    if (!dlines.isEmpty()) {
                        item.configDiff.liveUnifiedDiff = redactSecrets(dlines.join(QLatin1Char('\n')));
                        const DiffStats lst = countUnifiedDiffLines(item.configDiff.liveUnifiedDiff);
                        item.configDiff.liveAddedLines = lst.added;
                        item.configDiff.liveRemovedLines = lst.removed;
                    }
                }
            }
        }

        item.plainSummary = buildPlainSummary(item, isLocalAudit);
        itemsById.insert(item.id, item);
    }

    for (int i = 0; i < result.stacks.size(); ++i) {
        CompositeStack &stack = result.stacks[i];
        if (stack.manifestIndex < 0)
            stack.manifestIndex = i;
        reconcileStack(stack, itemsById, paths);
    }

    return result;
}

QString LiveReconciler::buildPlainSummary(const CustomizationItem &item, bool isLocalAudit) {
    if (!isLocalAudit && item.liveStatus == LiveStatus::Differs) {
        if (item.configDiff.liveAddedLines > 0 || item.configDiff.liveRemovedLines > 0) {
            return QStringLiteral("Differs from manifest (+%1 / -%2 lines)")
                .arg(item.configDiff.liveAddedLines)
                .arg(item.configDiff.liveRemovedLines);
        }
        if (!item.liveDetail.isEmpty())
            return item.liveDetail;
        return QStringLiteral("Local machine state differs from manifest");
    }

    if (!isLocalAudit && item.liveStatus == LiveStatus::NotInstalled) {
        if (item.category == QLatin1String("packages")) {
            if (item.subcategory == QLatin1String("flatpak") || item.source.type == QLatin1String("flatpak"))
                return QStringLiteral("Not installed — available via Flatpak");
            if (item.subcategory == QLatin1String("aur") || item.source.type == QLatin1String("pacman-aur"))
                return QStringLiteral("Not installed — available on AUR");
            if (!item.source.repo.isEmpty())
                return QStringLiteral("Not installed — available in %1").arg(item.source.repo);
            return QStringLiteral("Not installed on this machine");
        }
        if (item.category == QLatin1String("configs"))
            return item.reinstall.supported ? QStringLiteral("Missing locally — ready to apply safely")
                                            : QStringLiteral("Missing locally — review diff or apply config");
        if (item.category == QLatin1String("fonts"))
            return item.reinstall.supported ? QStringLiteral("Font missing locally — ready to install from bundle")
                                            : QStringLiteral("Custom user font not installed locally");
        if (item.category == QLatin1String("services")) {
            if (item.subcategory == QLatin1String("user-dropin"))
                return QStringLiteral("User systemd drop-in missing locally");
            return QStringLiteral("Service not enabled on this machine");
        }
        return QStringLiteral("Not present on this machine yet");
    }

    if (item.liveStatus == LiveStatus::RemovedFromStock)
        return QStringLiteral("Removed stock Omarchy base package");

    if (item.category == QLatin1String("configs")) {
        if (item.configDiff.addedLines > 0 || item.configDiff.removedLines > 0) {
            if (!item.configDiff.stockPath.isEmpty() || item.manifestStatus == QLatin1String("locally_modified")) {
                return QStringLiteral("Overrides stock config (+%1 / -%2 lines)")
                    .arg(item.configDiff.addedLines)
                    .arg(item.configDiff.removedLines);
            }
            return QStringLiteral("User-added config (%1 lines)").arg(item.configDiff.addedLines);
        }
        return item.manifestStatus == QLatin1String("locally_modified")
                   ? QStringLiteral("Modified relative to stock Omarchy")
                   : QStringLiteral("User-added configuration file");
    }

    if (item.category == QLatin1String("packages")) {
        const QString ver = item.source.version.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(item.source.version);
        if (item.subcategory == QLatin1String("flatpak") || item.source.type == QLatin1String("flatpak"))
            return QStringLiteral("Installed via Flatpak%1").arg(ver);
        if (item.subcategory == QLatin1String("aur") || item.source.type == QLatin1String("pacman-aur"))
            return QStringLiteral("Installed via AUR%1").arg(ver);
        if (!item.source.repo.isEmpty())
            return QStringLiteral("Installed from %1%2").arg(item.source.repo, ver);
        return QStringLiteral("Explicitly installed package%1").arg(ver);
    }

    if (item.category == QLatin1String("defaults")) {
        if (!item.source.stock.isEmpty() && !item.source.current.isEmpty())
            return QStringLiteral("Changed from %1 to %2").arg(item.source.stock, item.source.current);
        return QStringLiteral("Customized Omarchy default");
    }

    if (item.category == QLatin1String("plugins")) {
        if (!item.localModifications.isEmpty())
            return item.active ? QStringLiteral("Active plugin with local edits")
                               : QStringLiteral("Inactive plugin with local edits");
        return item.active ? QStringLiteral("Active Omarchy shell plugin")
                           : QStringLiteral("Installed shell plugin (inactive)");
    }

    if (item.category == QLatin1String("themes")) {
        if (item.source.type == QLatin1String("stock-theme-overlay"))
            return QStringLiteral("User overlay on stock Omarchy theme");
        return item.active ? QStringLiteral("Active custom Omarchy theme")
                           : QStringLiteral("Installed custom Omarchy theme");
    }

    if (item.category == QLatin1String("services")) {
        if (item.subcategory == QLatin1String("user-dropin"))
            return QStringLiteral("Custom systemd user drop-in override");
        if (item.subcategory == QLatin1String("system-dropin"))
            return QStringLiteral("Protected /etc systemd drop-in (manual only)");
        const QString scope = (item.subcategory == QLatin1String("system")) ? QStringLiteral("system")
                                                                            : QStringLiteral("user");
        const QString kind = item.name.endsWith(QLatin1String(".timer")) ? QStringLiteral("timer")
                                                                         : QStringLiteral("service");
        const QString sched = item.details.value(QStringLiteral("schedule")).toString();
        if (!sched.isEmpty())
            return QStringLiteral("Enabled %1 %2 (%3)").arg(scope, kind, sched);
        return QStringLiteral("Enabled %1 %2").arg(scope, kind);
    }

    if (item.category == QLatin1String("fonts"))
        return QStringLiteral("Custom user font in ~/.local/share/fonts");
    if (item.category == QLatin1String("hooks"))
        return QStringLiteral("Custom Omarchy lifecycle hook");
    if (item.category == QLatin1String("webapps"))
        return (item.subcategory == QLatin1String("webapp")) ? QStringLiteral("Custom Omarchy web app")
                                                             : QStringLiteral("Custom desktop launcher");
    if (item.category == QLatin1String("binaries"))
        return QStringLiteral("Local executable in %1").arg(item.subcategory.isEmpty() ? QStringLiteral("~/.local/bin") : item.subcategory);
    if (item.category == QLatin1String("languages"))
        return QStringLiteral("Global runtime managed by mise");
    if (item.category == QLatin1String("ai_agents"))
        return QStringLiteral("Local AI model weights");
    if (item.source.type == QLatin1String("etc-fstab") || item.source.type == QLatin1String("etc-file"))
        return QStringLiteral("Protected /etc system file (manual only)");

    return !item.liveDetail.isEmpty() ? item.liveDetail : item.description;
}

SafetySummary LiveReconciler::buildSafetySummary(const CustomizationItem &item, ActionKind action,
                                                 const ActionPlan &plan, const SystemPaths &paths) {
    SafetySummary s;
    s.requiresRoot = plan.elevatedStepCount > 0;
    s.willCreateBackup = !plan.backupPaths.isEmpty();
    s.isDestructive = plan.destructiveStepCount > 0;
    s.blocked = plan.blockedByStockBase;

    const QString backupRoot = paths.tildePath(paths.backupDir);

    if (plan.blockedByStockBase) {
        s.impactText = QStringLiteral("Blocked: removing '%1' would affect protected stock Omarchy packages.")
                           .arg(item.name);
        s.reversibilityText = QStringLiteral("No changes will be applied while stock base packages are affected.");
        return s;
    }

    if (!plan.automated || action == ActionKind::Manual) {
        s.impactText = QStringLiteral("Manual review only — Omakit will not modify '%1' automatically.")
                           .arg(item.name);
        s.reversibilityText = QStringLiteral("Inspect the diff, paths, or vendor instructions before making manual edits.");
        return s;
    }

    if (action == ActionKind::Install || action == ActionKind::RestoreStock) {
        if (item.category == QLatin1String("packages")) {
            if (item.subcategory == QLatin1String("flatpak") || item.source.type == QLatin1String("flatpak")) {
                s.impactText = QStringLiteral("Installs Flatpak application '%1'.").arg(item.name);
                s.reversibilityText = QStringLiteral("Runs unprivileged via flatpak; can be removed cleanly later.");
                return s;
            }
            s.impactText = (action == ActionKind::RestoreStock)
                               ? QStringLiteral("Reinstalls stock Omarchy package '%1' from repositories.").arg(item.name)
                               : QStringLiteral("Installs '%1' (%2) onto this machine.").arg(item.name, item.subcategory);
            s.reversibilityText = QStringLiteral("Requires root (pkexec); can be removed cleanly later with cascade checks.");
        } else if (item.category == QLatin1String("defaults")) {
            s.impactText = QStringLiteral("Switches %1 to '%2'.").arg(item.subcategory, item.source.current);
            s.reversibilityText = QStringLiteral("Reversible in 1 click back to stock (%1).").arg(item.source.stock);
        } else if (item.category == QLatin1String("services")) {
            if (item.subcategory == QLatin1String("user-dropin")) {
                s.impactText = QStringLiteral("Writes user systemd drop-in '%1' and reloads user systemd.").arg(item.name);
                s.reversibilityText = QStringLiteral("Automatic backup saved to %1 before writing.").arg(backupRoot);
            } else {
                s.impactText = QStringLiteral("Enables and starts systemd unit '%1'.").arg(item.name);
                s.reversibilityText = s.requiresRoot
                                          ? QStringLiteral("Requires root (pkexec); can be disabled anytime without deleting unit files.")
                                          : QStringLiteral("Can be disabled anytime without deleting unit files.");
            }
        } else if (item.category == QLatin1String("fonts")) {
            s.impactText = QStringLiteral("Installs user font '%1' into ~/.local/share/fonts and refreshes font cache.").arg(item.name);
            s.reversibilityText = QStringLiteral("Automatic backup saved to %1 before changes.").arg(backupRoot);
        } else {
            s.impactText = QStringLiteral("Installs or applies '%1' (%2 step(s)).").arg(item.name).arg(plan.steps.size());
            s.reversibilityText = s.willCreateBackup
                                      ? QStringLiteral("Automatic backup saved to %1 before changes.").arg(backupRoot)
                                      : QStringLiteral("Can be reverted or removed later via Omakit.");
        }
        return s;
    }

    if (action == ActionKind::Disable) {
        s.impactText = QStringLiteral("Disables '%1' without deleting its files on disk.").arg(item.name);
        s.reversibilityText = QStringLiteral("Non-destructive — re-enable anytime with zero data loss.");
        return s;
    }

    // Uninstall / Revert
    if (item.category == QLatin1String("configs") && !item.paths.isEmpty()) {
        s.impactText = !item.configDiff.stockPath.isEmpty()
                           ? QStringLiteral("Replaces %1 with stock Omarchy defaults.").arg(item.paths.constFirst())
                           : QStringLiteral("Removes user-added config %1.").arg(item.paths.constFirst());
    } else if (item.category == QLatin1String("packages")) {
        const int extraCount = std::max(0, static_cast<int>(plan.cascadeRemovals.size()) - 1);
        s.impactText = extraCount > 0
                           ? QStringLiteral("Removes package '%1' and %2 unneeded dependent package(s).")
                                 .arg(item.name)
                                 .arg(extraCount)
                           : QStringLiteral("Removes package '%1' via pacman -Rns.").arg(item.name);
    } else if (item.category == QLatin1String("defaults")) {
        s.impactText = QStringLiteral("Reverts %1 back to stock Omarchy default (%2).")
                           .arg(item.subcategory, item.source.stock);
    } else {
        s.impactText = QStringLiteral("Reverts or removes '%1' (%2 step(s)).").arg(item.name).arg(plan.steps.size());
    }

    if (s.willCreateBackup) {
        s.reversibilityText = QStringLiteral("Automatic backup saved to %1 — 1-click restore anytime.").arg(backupRoot);
    } else if (item.category == QLatin1String("packages") || item.category == QLatin1String("ai_agents")) {
        s.reversibilityText = s.requiresRoot
                                  ? QStringLiteral("Requires root (pkexec); can be reinstalled from upstream repositories.")
                                  : QStringLiteral("Removed without local copy; re-downloadable from upstream.");
    } else {
        s.reversibilityText = s.requiresRoot
                                  ? QStringLiteral("Requires root (pkexec); review commands before running.")
                                  : QStringLiteral("Reversible by re-applying from manifest or Omarchy defaults.");
    }
    return s;
}

SafetySummary LiveReconciler::buildQueueSafetySummary(int jobCount, int elevatedCount, int destructiveCount,
                                                      const QStringList &backupPaths,
                                                      const QStringList &cascadeRemovals,
                                                      const QStringList &stockBaseHits, bool blocked,
                                                      const SystemPaths &paths) {
    SafetySummary s;
    s.requiresRoot = elevatedCount > 0;
    s.willCreateBackup = !backupPaths.isEmpty();
    s.isDestructive = destructiveCount > 0;
    s.blocked = blocked;

    const QString backupRoot = paths.tildePath(paths.backupDir);
    if (blocked) {
        s.impactText = QStringLiteral("Blocked: queued package removal hits protected stock Omarchy packages (%1).")
                           .arg(stockBaseHits.join(QStringLiteral(", ")));
        s.reversibilityText = QStringLiteral("Remove the blocked package step(s) from the queue before running.");
        return s;
    }

    QStringList parts;
    parts << QStringLiteral("%1 queued step(s)").arg(jobCount);
    if (elevatedCount > 0)
        parts << QStringLiteral("%1 elevated").arg(elevatedCount);
    if (destructiveCount > 0)
        parts << QStringLiteral("%1 destructive").arg(destructiveCount);
    if (!cascadeRemovals.isEmpty())
        parts << QStringLiteral("%1 total package(s) removed").arg(cascadeRemovals.size());
    s.impactText = QStringLiteral("Will execute ") + parts.join(QStringLiteral(", ")) + QLatin1Char('.');

    if (s.willCreateBackup) {
        s.reversibilityText = QStringLiteral("%1 path(s) will be snapshotted to %2 before editing — 1-click restore anytime.")
                                  .arg(backupPaths.size())
                                  .arg(backupRoot);
    } else if (s.requiresRoot) {
        s.reversibilityText = QStringLiteral("Batched pkexec elevation with Omarchy polkit prompts.");
    } else {
        s.reversibilityText = QStringLiteral("Runs unprivileged user actions with live output streaming.");
    }
    return s;
}

} // namespace omakit
