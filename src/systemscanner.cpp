#include "systemscanner.h"

#include "livereconciler.h"
#include "manifeststore.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHostInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QSysInfo>

#include <algorithm>
#include <cmath>
#include <exception>
#include <sys/stat.h>
#include <vector>

namespace omakit {

namespace {

struct CmdResult {
    bool started = false;
    int exitCode = -1;
    QString stdoutText;
    QString stderrText;
};

bool isInterrupted() {
    QThread *cur = QThread::currentThread();
    return cur && cur->isInterruptionRequested();
}

QString redactSecrets(const QString &text) {
    if (text.isEmpty())
        return text;

    static const QRegularExpression secretLineRe(
        QStringLiteral(
            R"(^([+-]?\s*(?:export\s+)?["']?[A-Za-z0-9_.-]*(?:PASSWORD|PASSWD|SECRET|TOKEN|API_KEY|APIKEY|PRIVATE_KEY|ACCESS_KEY|AUTH_KEY|CLIENT_SECRET)[A-Za-z0-9_.-]*["']?\s*[:=]\s*)(.+)$)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression bearerRe(
        QStringLiteral(R"((Bearer\s+)[A-Za-z0-9._~+/=-]{8,})"),
        QRegularExpression::CaseInsensitiveOption);

    const QStringList lines = text.split(QLatin1Char('\n'));
    QStringList out;
    out.reserve(lines.size());
    bool inPrivKey = false;

    for (QString line : lines) {
        if (line.contains(QLatin1String("BEGIN")) && line.contains(QLatin1String("PRIVATE KEY"))) {
            inPrivKey = true;
            out.append(QStringLiteral("[REDACTED PRIVATE KEY BLOCK]"));
            continue;
        }
        if (inPrivKey) {
            if (line.contains(QLatin1String("END")) && line.contains(QLatin1String("PRIVATE KEY")))
                inPrivKey = false;
            continue;
        }
        if (!line.contains(QLatin1String("org.freedesktop.impl.portal.Secret="))) {
            const QRegularExpressionMatch m = secretLineRe.match(line);
            if (m.hasMatch()) {
                const QString prefix = m.captured(1);
                const QString rawVal = m.captured(2).trimmed();
                if (rawVal.startsWith(QLatin1Char('"')) && rawVal.endsWith(QLatin1String("\",")))
                    line = prefix + QStringLiteral("\"[REDACTED]\",");
                else if (rawVal.startsWith(QLatin1Char('"')) && rawVal.endsWith(QLatin1Char('"')))
                    line = prefix + QStringLiteral("\"[REDACTED]\"");
                else if (rawVal.startsWith(QLatin1Char('\'')) && rawVal.endsWith(QLatin1Char('\'')))
                    line = prefix + QStringLiteral("'[REDACTED]'");
                else
                    line = prefix + QStringLiteral("[REDACTED]");
            }
        }
        line.replace(bearerRe, QStringLiteral("\\1[REDACTED]"));
        out.append(line);
    }
    return out.join(QLatin1Char('\n'));
}

CmdResult runCommand(const QString &program, const QStringList &args, const SystemPaths &paths, int timeoutMs = 15000,
                     const QString &cwd = {}) {
    CmdResult res;
    if (program.isEmpty() || isInterrupted())
        return res;

    QString resolvedProg = program;
    if (QFileInfo(program).isAbsolute()) {
        if (!QFileInfo::exists(program))
            return res;
    } else {
        resolvedProg = QStandardPaths::findExecutable(program);
        if (resolvedProg.isEmpty())
            return res;
    }

    QProcess proc;
    if (!cwd.isEmpty())
        proc.setWorkingDirectory(cwd);

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    // Force C locale so pacman -Qi, git, systemctl, etc. emit stable English keys and dates.
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    env.insert(QStringLiteral("LANG"), QStringLiteral("C"));
    if (!paths.homeDir.isEmpty()) {
        env.insert(QStringLiteral("HOME"), paths.homeDir);
        env.insert(QStringLiteral("XDG_CONFIG_HOME"), paths.homeDir + QStringLiteral("/.config"));
        env.insert(QStringLiteral("XDG_STATE_HOME"), paths.homeDir + QStringLiteral("/.local/state"));
        env.insert(QStringLiteral("XDG_DATA_HOME"), paths.homeDir + QStringLiteral("/.local/share"));
    }

    // Strip user PATH shims (e.g. ~/.config/omarchy/qwen/bin) and prioritize
    // explicit Omarchy/system binary directories so child lookups stay clean.
    const QString oldPath = env.value(QStringLiteral("PATH"));
    QStringList cleanDirs;
    if (!paths.omarchyBinDir.isEmpty())
        cleanDirs.append(paths.omarchyBinDir);
    cleanDirs.append(QStringLiteral("/usr/bin"));
    cleanDirs.append(QStringLiteral("/bin"));
    for (const QString &entry : oldPath.split(QLatin1Char(':'), Qt::SkipEmptyParts)) {
        if (entry.contains(QLatin1String("/.config/omarchy/qwen/bin")))
            continue;
        if (!cleanDirs.contains(entry))
            cleanDirs.append(entry);
    }
    env.insert(QStringLiteral("PATH"), cleanDirs.join(QLatin1Char(':')));
    proc.setProcessEnvironment(env);

    proc.start(resolvedProg, args);
    if (!proc.waitForStarted(3000))
        return res;
    res.started = true;
    if (!proc.waitForFinished(timeoutMs)) {
        proc.kill();
        proc.waitForFinished(1000);
        res.exitCode = -1;
        res.stderrText = QStringLiteral("timeout");
        return res;
    }
    res.exitCode = proc.exitCode();
    res.stdoutText = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
    res.stderrText = QString::fromUtf8(proc.readAllStandardError()).trimmed();
    return res;
}

QString resolveOmarchyHelper(const SystemPaths &paths, const QString &name) {
    if (!paths.omarchyBinDir.isEmpty()) {
        const QString candidate = paths.omarchyBinDir + QLatin1Char('/') + name;
        const QFileInfo fi(candidate);
        if (fi.exists() && fi.isExecutable())
            return candidate;
    }
    if (paths.omarchyBinDir == QLatin1String("/usr/share/omarchy/bin")) {
        const QString usrCandidate = QStringLiteral("/usr/bin/") + name;
        const QFileInfo fi(usrCandidate);
        if (fi.exists() && fi.isExecutable())
            return usrCandidate;
    }
    return {};
}

QString readTextSafe(const QString &path, qint64 maxBytes = 200000) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(file.read(maxBytes));
}

bool filesEqual(const QString &pathA, const QString &pathB) {
    QFile a(pathA);
    QFile b(pathB);
    if (a.size() != b.size())
        return false;
    if (!a.open(QIODevice::ReadOnly) || !b.open(QIODevice::ReadOnly))
        return false;
    constexpr qint64 chunkSize = 65536;
    while (!a.atEnd()) {
        if (a.read(chunkSize) != b.read(chunkSize))
            return false;
    }
    return true;
}

QString sha256File(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file))
        return {};
    return QString::fromLatin1(hash.result().toHex());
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

QStringList splitLines(const QString &text) {
    if (text.isEmpty())
        return {};
    QString normalized = text;
    normalized.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    if (normalized.endsWith(QLatin1Char('\n')))
        normalized.chop(1);
    return normalized.split(QLatin1Char('\n'));
}

// Fast native unified diff (LCS on trimmed differing window, 3 lines context).
QStringList computeUnifiedDiffLines(const QStringList &a, const QStringList &b, const QString &fromLabel,
                                    const QString &toLabel) {
    const int nA = static_cast<int>(a.size());
    const int nB = static_cast<int>(b.size());

    int prefix = 0;
    while (prefix < nA && prefix < nB && a.at(prefix) == b.at(prefix))
        ++prefix;

    int suffix = 0;
    while (suffix < (nA - prefix) && suffix < (nB - prefix)
           && a.at(nA - 1 - suffix) == b.at(nB - 1 - suffix)) {
        ++suffix;
    }

    const int midA = nA - prefix - suffix;
    const int midB = nB - prefix - suffix;
    if (midA == 0 && midB == 0)
        return {};

    struct EditOp {
        char kind; // ' ', '-', '+'
        QString line;
    };

    std::vector<EditOp> ops;
    ops.reserve(static_cast<size_t>(nA + nB));
    for (int i = 0; i < prefix; ++i)
        ops.push_back({' ', a.at(i)});

    const qint64 tableSize = static_cast<qint64>(midA + 1) * static_cast<qint64>(midB + 1);
    if (tableSize <= 2000000) {
        const int cols = midB + 1;
        std::vector<int> dp(static_cast<size_t>(tableSize), 0);
        for (int i = midA - 1; i >= 0; --i) {
            const int row = i * cols;
            const int nextRow = (i + 1) * cols;
            for (int j = midB - 1; j >= 0; --j) {
                if (a.at(prefix + i) == b.at(prefix + j))
                    dp[static_cast<size_t>(row + j)] = dp[static_cast<size_t>(nextRow + j + 1)] + 1;
                else
                    dp[static_cast<size_t>(row + j)] =
                        std::max(dp[static_cast<size_t>(nextRow + j)], dp[static_cast<size_t>(row + j + 1)]);
            }
        }
        int i = 0;
        int j = 0;
        while (i < midA || j < midB) {
            if (i < midA && j < midB && a.at(prefix + i) == b.at(prefix + j)) {
                ops.push_back({' ', a.at(prefix + i)});
                ++i;
                ++j;
            } else if (i < midA
                       && (j == midB
                           || dp[static_cast<size_t>((i + 1) * cols + j)]
                                  >= dp[static_cast<size_t>(i * cols + j + 1)])) {
                ops.push_back({'-', a.at(prefix + i)});
                ++i;
            } else {
                ops.push_back({'+', b.at(prefix + j)});
                ++j;
            }
        }
    } else {
        for (int i = 0; i < midA; ++i)
            ops.push_back({'-', a.at(prefix + i)});
        for (int j = 0; j < midB; ++j)
            ops.push_back({'+', b.at(prefix + j)});
    }

    for (int i = nA - suffix; i < nA; ++i)
        ops.push_back({' ', a.at(i)});

    constexpr int ctx = 3;
    const int totalOps = static_cast<int>(ops.size());
    std::vector<bool> keep(static_cast<size_t>(totalOps), false);
    for (int i = 0; i < totalOps; ++i) {
        if (ops[static_cast<size_t>(i)].kind != ' ') {
            const int lo = std::max(0, i - ctx);
            const int hi = std::min(totalOps - 1, i + ctx);
            for (int k = lo; k <= hi; ++k)
                keep[static_cast<size_t>(k)] = true;
        }
    }

    // Track 1-based line numbers for each op
    std::vector<int> oldLine(static_cast<size_t>(totalOps), 1);
    std::vector<int> newLine(static_cast<size_t>(totalOps), 1);
    int curOld = 1;
    int curNew = 1;
    for (int i = 0; i < totalOps; ++i) {
        oldLine[static_cast<size_t>(i)] = curOld;
        newLine[static_cast<size_t>(i)] = curNew;
        if (ops[static_cast<size_t>(i)].kind != '+')
            ++curOld;
        if (ops[static_cast<size_t>(i)].kind != '-')
            ++curNew;
    }

    QStringList result;
    result.append(QStringLiteral("--- ") + fromLabel);
    result.append(QStringLiteral("+++ ") + toLabel);

    int idx = 0;
    while (idx < totalOps) {
        if (!keep[static_cast<size_t>(idx)]) {
            ++idx;
            continue;
        }
        const int start = idx;
        int oldCount = 0;
        int newCount = 0;
        while (idx < totalOps && keep[static_cast<size_t>(idx)]) {
            if (ops[static_cast<size_t>(idx)].kind != '+')
                ++oldCount;
            if (ops[static_cast<size_t>(idx)].kind != '-')
                ++newCount;
            ++idx;
        }
        const int oldStart = oldCount == 0 ? std::max(0, oldLine[static_cast<size_t>(start)] - 1)
                                           : oldLine[static_cast<size_t>(start)];
        const int newStart = newCount == 0 ? std::max(0, newLine[static_cast<size_t>(start)] - 1)
                                           : newLine[static_cast<size_t>(start)];
        result.append(
            QStringLiteral("@@ -%1,%2 +%3,%4 @@").arg(oldStart).arg(oldCount).arg(newStart).arg(newCount));
        for (int k = start; k < idx; ++k)
            result.append(QChar::fromLatin1(ops[static_cast<size_t>(k)].kind) + ops[static_cast<size_t>(k)].line);
    }

    return result;
}

bool diffHasActiveChanges(const QStringList &diffLines, const QString &suffix) {
    const QString commentPrefix = (suffix == QLatin1String("lua")) ? QStringLiteral("--") : QStringLiteral("#");
    for (const QString &line : diffLines) {
        if (line.startsWith(QLatin1String("---")) || line.startsWith(QLatin1String("+++"))
            || line.startsWith(QLatin1String("@@"))) {
            continue;
        }
        if (line.startsWith(QLatin1Char('+')) || line.startsWith(QLatin1Char('-'))) {
            const QString body = line.mid(1).trimmed();
            if (body.isEmpty())
                continue;
            if (body.startsWith(commentPrefix) || body.startsWith(QLatin1String("//")))
                continue;
            return true;
        }
    }
    return false;
}

const QSet<QString> &coreOsBootstrapPackages() {
    static const QSet<QString> s = {
        QStringLiteral("amd-ucode"),
        QStringLiteral("intel-ucode"),
        QStringLiteral("base"),
        QStringLiteral("btrfs-progs"),
        QStringLiteral("efibootmgr"),
        QStringLiteral("gst-plugin-pipewire"),
        QStringLiteral("libpulse"),
        QStringLiteral("limine"),
        QStringLiteral("linux-firmware"),
        QStringLiteral("linux-omarchy"),
        QStringLiteral("linux-omarchy-headers"),
        QStringLiteral("mkinitcpio"),
        QStringLiteral("noto-fonts-cjk"),
        QStringLiteral("omarchy"),
        QStringLiteral("omarchy-keyring"),
        QStringLiteral("omarchy-settings"),
        QStringLiteral("pipewire"),
        QStringLiteral("pipewire-alsa"),
        QStringLiteral("pipewire-jack"),
        QStringLiteral("pipewire-pulse"),
        QStringLiteral("sudo"),
        QStringLiteral("zram-generator"),
    };
    return s;
}

const QSet<QString> &stockHooks() {
    static const QSet<QString> s = {
        QStringLiteral("post-update.d/install-voxtype.hook"),
        QStringLiteral("post-update.d/setup-agent.hook"),
        QStringLiteral("post-update.d/setup-fingerprint.hook"),
        QStringLiteral("theme-set.d/10-owe-sync"),
    };
    return s;
}

QSet<QString> baseStockSystemUnits() {
    return {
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
}

QSet<QString> baseStockUserUnits() {
    return {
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
}

QJsonObject loadAnnotations(const SystemPaths &paths) {
    if (paths.annotationsPath.isEmpty())
        return {};
    const QString raw = readTextSafe(paths.annotationsPath, 1000000);
    if (raw.isEmpty())
        return {};
    const QJsonDocument doc = QJsonDocument::fromJson(raw.toUtf8());
    return doc.isObject() ? doc.object() : QJsonObject{};
}

struct PluginSuiteRule {
    QString prefix;
    QString suiteName;
    QString remoteUrl;
    QStringList reinstallCommands;
};

struct ThemeEditionRule {
    QString prefix;
    QString reinstallCommand;
};

struct HelperScriptRule {
    QString path; // tilde or relative to homeDir
    QString description;
    Portability portability = Portability::Portable;
};

struct ScannerRules {
    QList<PluginSuiteRule> pluginSuites;
    QSet<QString> bundledPlugins;
    QList<ThemeEditionRule> themeEditions;
    QList<HelperScriptRule> helperScripts;
    QSet<QString> ignoreEtc;
    QStringList etcScanSubdirs;
    QStringList extraConfigAreas;
};

ScannerRules loadScannerRules(const SystemPaths &paths) {
    ScannerRules rules;
    // Built-in defaults preserving backward compatibility with existing setups
    rules.pluginSuites = {
        {QStringLiteral("hancore.shibumi."), QStringLiteral("Shibumi-Shell"),
         QStringLiteral("https://github.com/HANCORE-linux/Shibumi-Shell.git"),
         {QStringLiteral("git clone https://github.com/HANCORE-linux/Shibumi-Shell.git ~/Projects/Shibumi-Shell")}},
    };
    rules.bundledPlugins = {
        QStringLiteral("io.voxtype.settings"),
        QStringLiteral("superwhisper-panel"),
    };
    rules.themeEditions = {
        {QStringLiteral("afterburn-"), QStringLiteral("~/.config/omarchy/themes/afterburn/extras/install.sh")},
    };
    rules.helperScripts = {
        {QStringLiteral("~/remote-desktop-setup.sh"),
         QStringLiteral("Bootstrap script for WayVNC remote desktop over Tailscale"), Portability::Portable},
        {QStringLiteral("~/.local/lib/agent-sleep-guard/guard.py"),
         QStringLiteral("Daemon script inhibiting sleep while AI coding agents run"), Portability::Portable},
    };
    rules.ignoreEtc = {
        QStringLiteral("/etc/modprobe.d/hid_apple.conf"),
        QStringLiteral("/etc/modprobe.d/nvidia.conf"),
        QStringLiteral("/etc/mkinitcpio.conf.d/nvidia.conf"),
        QStringLiteral("/etc/mkinitcpio.conf.d/omarchy_resume.conf"),
        QStringLiteral("/etc/pacman.d/hooks/99-omarchy-limine.hook"),
        QStringLiteral("/etc/systemd/system/omarchy-mt7925-bluetooth-shutdown.service"),
    };
    rules.etcScanSubdirs = {
        QStringLiteral("udev/rules.d"),
        QStringLiteral("NetworkManager/conf.d"),
        QStringLiteral("sysctl.d"),
        QStringLiteral("modprobe.d"),
        QStringLiteral("modules-load.d"),
        QStringLiteral("pacman.d/hooks"),
    };

    const QString rp = paths.rulesPath();
    if (rp.isEmpty() || !QFileInfo::exists(rp))
        return rules;
    const QString raw = readTextSafe(rp, 512000);
    if (raw.isEmpty())
        return rules;
    const QJsonDocument doc = QJsonDocument::fromJson(raw.toUtf8());
    if (!doc.isObject())
        return rules;
    const QJsonObject root = doc.object();

    for (const QJsonValue &v : root.value(QStringLiteral("plugin_suites")).toArray()) {
        const QJsonObject o = v.toObject();
        const QString prefix = o.value(QStringLiteral("prefix")).toString();
        const QString name = o.value(QStringLiteral("suite")).toString();
        if (prefix.isEmpty() || name.isEmpty())
            continue;
        PluginSuiteRule r;
        r.prefix = prefix;
        r.suiteName = name;
        r.remoteUrl = o.value(QStringLiteral("remote_url")).toString();
        for (const QJsonValue &cv : o.value(QStringLiteral("reinstall_commands")).toArray()) {
            if (cv.isString())
                r.reinstallCommands.append(cv.toString());
        }
        rules.pluginSuites.append(r);
    }
    for (const QJsonValue &v : root.value(QStringLiteral("bundled_plugins")).toArray()) {
        if (v.isString() && !v.toString().isEmpty())
            rules.bundledPlugins.insert(v.toString());
    }
    for (const QJsonValue &v : root.value(QStringLiteral("theme_editions")).toArray()) {
        const QJsonObject o = v.toObject();
        const QString prefix = o.value(QStringLiteral("prefix")).toString();
        const QString cmd = o.value(QStringLiteral("reinstall_command")).toString();
        if (!prefix.isEmpty() && !cmd.isEmpty())
            rules.themeEditions.append({prefix, cmd});
    }
    for (const QJsonValue &v : root.value(QStringLiteral("helper_scripts")).toArray()) {
        const QJsonObject o = v.toObject();
        const QString p = o.value(QStringLiteral("path")).toString();
        if (p.isEmpty())
            continue;
        HelperScriptRule r;
        r.path = p;
        r.description = o.value(QStringLiteral("description")).toString(QStringLiteral("Custom helper script"));
        r.portability =
            portabilityFromString(o.value(QStringLiteral("portability")).toString(QStringLiteral("portable")));
        rules.helperScripts.append(r);
    }
    for (const QJsonValue &v : root.value(QStringLiteral("ignore_etc")).toArray()) {
        if (v.isString() && !v.toString().isEmpty())
            rules.ignoreEtc.insert(v.toString());
    }
    for (const QJsonValue &v : root.value(QStringLiteral("etc_scan_subdirs")).toArray()) {
        const QString s = v.toString().trimmed();
        if (!s.isEmpty() && !rules.etcScanSubdirs.contains(s))
            rules.etcScanSubdirs.append(s);
    }
    for (const QJsonValue &v : root.value(QStringLiteral("extra_config_areas")).toArray()) {
        const QString s = v.toString().trimmed();
        if (!s.isEmpty() && !s.contains(QLatin1Char('/')) && s != QLatin1String("..")
            && !rules.extraConfigAreas.contains(s)) {
            rules.extraConfigAreas.append(s);
        }
    }
    return rules;
}

// Batched `pacman -Qo` lookup: queries up to 128 paths per invocation instead of spawning
// one subprocess per file. Returns the set of clean/canonical paths owned by a pacman package.
QSet<QString> batchPacmanOwned(const QStringList &absPaths, const SystemPaths &paths) {
    QSet<QString> owned;
    if (absPaths.isEmpty() || paths.pacmanBin.isEmpty())
        return owned;

    QStringList uniquePaths;
    uniquePaths.reserve(absPaths.size());
    QSet<QString> seen;
    for (const QString &p : absPaths) {
        const QString clean = QDir::cleanPath(p);
        if (!clean.isEmpty() && !seen.contains(clean)) {
            seen.insert(clean);
            uniquePaths.append(clean);
        }
    }

    static const QRegularExpression ownedLineRe(QStringLiteral("^(.+) is owned by "));
    constexpr int chunkSize = 128;
    for (int offset = 0; offset < uniquePaths.size(); offset += chunkSize) {
        if (isInterrupted())
            break;
        const QStringList chunk = uniquePaths.mid(offset, chunkSize);
        QStringList args;
        args.reserve(chunk.size() + 1);
        args.append(QStringLiteral("-Qo"));
        args.append(chunk);
        const CmdResult r = runCommand(paths.pacmanBin, args, paths, 10000);
        if (!r.started)
            continue;

        bool matchedAnyLine = false;
        for (const QString &line : r.stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            const auto m = ownedLineRe.match(line);
            if (m.hasMatch()) {
                matchedAnyLine = true;
                const QString p = QDir::cleanPath(m.captured(1).trimmed());
                owned.insert(p);
                const QString canon = QFileInfo(p).canonicalFilePath();
                if (!canon.isEmpty())
                    owned.insert(canon);
            }
        }
        // Compatibility with simple test mocks that exit 0 without formatted stdout.
        if (!matchedAnyLine && r.exitCode == 0) {
            for (const QString &p : chunk) {
                owned.insert(p);
                const QString canon = QFileInfo(p).canonicalFilePath();
                if (!canon.isEmpty())
                    owned.insert(canon);
            }
        }
    }
    return owned;
}

bool isOwnedInBatch(const QString &absPath, const QSet<QString> &ownedSet) {
    const QString clean = QDir::cleanPath(absPath);
    if (ownedSet.contains(clean))
        return true;
    const QString canon = QFileInfo(clean).canonicalFilePath();
    return !canon.isEmpty() && ownedSet.contains(canon);
}

QSet<QString> readPkgListFile(const QString &path) {
    QSet<QString> pkgs;
    const QString raw = readTextSafe(path);
    for (const QString &rawLine : raw.split(QLatin1Char('\n'))) {
        const QString s = rawLine.trimmed();
        if (!s.isEmpty() && !s.startsWith(QLatin1Char('#')))
            pkgs.insert(s);
    }
    return pkgs;
}

struct FileTimes {
    QDateTime created;
    QDateTime modified;
    QString source;
};

FileTimes statPathTimes(const QString &path, bool followSymlink = true,
                        const QString &sourceTag = QStringLiteral("file_mtime")) {
    FileTimes ft;
    if (path.isEmpty())
        return ft;
    if (!followSymlink) {
        struct stat st {};
        if (::lstat(QFile::encodeName(path).constData(), &st) == 0) {
            if (st.st_mtim.tv_sec > 0) {
                ft.modified = QDateTime::fromSecsSinceEpoch(st.st_mtim.tv_sec, QTimeZone::utc());
                ft.source = sourceTag;
            }
            if (st.st_ctim.tv_sec > 0)
                ft.created = QDateTime::fromSecsSinceEpoch(st.st_ctim.tv_sec, QTimeZone::utc());
            if (!ft.created.isValid() || (ft.modified.isValid() && ft.created > ft.modified))
                ft.created = ft.modified;
            return ft;
        }
    }
    const QFileInfo fi(path);
    if (!fi.exists() && !fi.isSymLink())
        return ft;
    if (fi.lastModified().isValid()) {
        ft.modified = fi.lastModified().toUTC();
        ft.source = sourceTag;
    }
    if (fi.birthTime().isValid())
        ft.created = fi.birthTime().toUTC();
    else
        ft.created = ft.modified;
    return ft;
}

FileTimes statDirTreeLatest(const QString &dirPath, const QString &sourceTag = QStringLiteral("file_mtime")) {
    FileTimes ft = statPathTimes(dirPath, true, sourceTag);
    if (!QFileInfo(dirPath).isDir())
        return ft;
    QDateTime latest = ft.modified;
    int scanned = 0;
    QDirIterator it(dirPath, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext() && scanned < 256) {
        const QString f = it.next();
        if (f.contains(QLatin1String("/.git/")) || f.contains(QLatin1String(".bak")))
            continue;
        ++scanned;
        const QDateTime lm = QFileInfo(f).lastModified().toUTC();
        if (lm.isValid() && (!latest.isValid() || lm > latest))
            latest = lm;
    }
    if (latest.isValid()) {
        ft.modified = latest;
        ft.source = sourceTag;
        if (!ft.created.isValid())
            ft.created = latest;
    }
    return ft;
}

QDateTime findSystemdWantsMtime(const QString &unitDir, const QString &unitName) {
    QDateTime best;
    const QDir dir(unitDir);
    if (!dir.exists())
        return best;
    for (const QFileInfo &sub : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (!sub.fileName().endsWith(QLatin1String(".wants")) && !sub.fileName().endsWith(QLatin1String(".requires")))
            continue;
        const QString linkPath = sub.absoluteFilePath() + QLatin1Char('/') + unitName;
        struct stat st {};
        if (::lstat(QFile::encodeName(linkPath).constData(), &st) == 0 && st.st_mtim.tv_sec > 0) {
            const QDateTime dt = QDateTime::fromSecsSinceEpoch(st.st_mtim.tv_sec, QTimeZone::utc());
            if (!best.isValid() || dt > best)
                best = dt;
        }
    }
    return best;
}

struct PacmanLogData {
    QString firstLineDate;
    QSet<QString> isoBootstrap;
    QHash<QString, QDateTime> firstInstalled;
    QHash<QString, QDateTime> lastModified;
    QHash<QString, QDateTime> lastRemoved;
    QHash<QString, QString> timestampSource;
};

PacmanLogData parsePacmanLog(const QString &pacmanLogPath) {
    PacmanLogData data;
    QFile file(pacmanLogPath);
    if (!file.open(QIODevice::ReadOnly))
        return data;

    static const QRegularExpression runningRe(QStringLiteral("Running '([^']+)'"));
    static const QRegularExpression alpmRe(
        QStringLiteral("^\\[([^\\]]+)\\] \\[ALPM\\] (installed|upgraded|removed) ([A-Za-z0-9@._+-]+) "));
    static const QRegularExpression firstDateRe(QStringLiteral("^\\[(\\d{4}-\\d{2}-\\d{2})T"));

    bool firstLine = true;
    while (!file.atEnd()) {
        const QString line = QString::fromUtf8(file.readLine());
        if (firstLine) {
            firstLine = false;
            const auto dm = firstDateRe.match(line);
            if (dm.hasMatch())
                data.firstLineDate = dm.captured(1);
        }

        if (line.contains(QLatin1String(" -r /mnt ")) && line.contains(QLatin1String("[PACMAN] Running"))) {
            const QRegularExpressionMatch m = runningRe.match(line);
            if (m.hasMatch()) {
                const QStringList toks = m.captured(1).split(QLatin1Char(' '), Qt::SkipEmptyParts);
                for (int i = 1; i < toks.size(); ++i) {
                    const QString &tok = toks.at(i);
                    if (!tok.startsWith(QLatin1Char('-')) && !tok.startsWith(QLatin1Char('/')))
                        data.isoBootstrap.insert(tok);
                }
            }
            continue;
        }

        if (!line.contains(QLatin1String("[ALPM] ")))
            continue;
        const auto m = alpmRe.match(line);
        if (!m.hasMatch())
            continue;
        const QDateTime dt = parseIsoTimestamp(m.captured(1));
        if (!dt.isValid())
            continue;
        const QString verb = m.captured(2);
        const QString pkg = m.captured(3);
        if (verb == QLatin1String("installed")) {
            if (!data.firstInstalled.contains(pkg))
                data.firstInstalled.insert(pkg, dt);
            data.lastModified.insert(pkg, dt);
            data.timestampSource.insert(pkg, QStringLiteral("pacman_log_install"));
        } else if (verb == QLatin1String("upgraded")) {
            if (!data.firstInstalled.contains(pkg))
                data.firstInstalled.insert(pkg, dt);
            data.lastModified.insert(pkg, dt);
            data.timestampSource.insert(pkg, QStringLiteral("pacman_log_upgrade"));
        } else if (verb == QLatin1String("removed")) {
            data.lastRemoved.insert(pkg, dt);
        }
    }
    return data;
}

QHash<QString, QDateTime> parseAlpmLocalDbDates(const QString &alpmLocalDir) {
    QHash<QString, QDateTime> dates;
    const QDir dir(alpmLocalDir);
    if (!dir.exists())
        return dates;
    for (const QFileInfo &entry : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        QFile f(entry.absoluteFilePath() + QStringLiteral("/desc"));
        if (!f.open(QIODevice::ReadOnly))
            continue;
        QString name;
        qint64 installEpoch = 0;
        QString section;
        while (!f.atEnd()) {
            const QString line = QString::fromUtf8(f.readLine()).trimmed();
            if (line.isEmpty()) {
                section.clear();
                continue;
            }
            if (line.startsWith(QLatin1Char('%')) && line.endsWith(QLatin1Char('%'))) {
                section = line;
                continue;
            }
            if (section == QLatin1String("%NAME%") && name.isEmpty()) {
                name = line;
            } else if (section == QLatin1String("%INSTALLDATE%") && installEpoch == 0) {
                bool ok = false;
                const qint64 v = line.toLongLong(&ok);
                if (ok && v > 0)
                    installEpoch = v;
            }
            if (!name.isEmpty() && installEpoch > 0)
                break;
        }
        if (!name.isEmpty() && installEpoch > 0)
            dates.insert(name, QDateTime::fromSecsSinceEpoch(installEpoch, QTimeZone::utc()));
    }
    return dates;
}

struct GitInfo {
    bool isGit = false;
    QString remote;
    QString commit;
    bool dirty = false;
    QStringList modifiedFiles;
    QDateTime upstreamCommitAt;
    QDateTime machineModifiedAt;
    QDateTime machineCreatedAt;
    QString machineTimestampSource;
};

GitInfo inspectGitRepo(const QString &dirPath, const SystemPaths &paths) {
    GitInfo info;
    if (!QFileInfo::exists(dirPath + QStringLiteral("/.git")))
        return info;
    info.isGit = true;
    info.remote = runCommand(paths.gitBin, {QStringLiteral("-C"), dirPath, QStringLiteral("remote"),
                                            QStringLiteral("get-url"), QStringLiteral("origin")},
                             paths, 5000)
                      .stdoutText;
    info.commit = runCommand(paths.gitBin,
                             {QStringLiteral("-C"), dirPath, QStringLiteral("rev-parse"), QStringLiteral("--short"),
                              QStringLiteral("HEAD")},
                             paths, 5000)
                      .stdoutText;
    const QString commitIso = runCommand(paths.gitBin,
                                         {QStringLiteral("-C"), dirPath, QStringLiteral("log"), QStringLiteral("-1"),
                                          QStringLiteral("--format=%cI")},
                                         paths, 5000)
                                  .stdoutText;
    info.upstreamCommitAt = parseIsoTimestamp(commitIso);

    const QString statusOut = runCommand(paths.gitBin,
                                         {QStringLiteral("-C"), dirPath, QStringLiteral("status"),
                                          QStringLiteral("--porcelain")},
                                         paths, 5000)
                                  .stdoutText;
    QDateTime latestDirty;
    for (const QString &rawLine : statusOut.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QString s = rawLine.trimmed();
        if (!s.isEmpty() && !s.contains(QLatin1String(".bak"))) {
            info.modifiedFiles.append(s);
            const QString relFile = rawLine.size() > 3 ? rawLine.mid(3).trimmed() : QString();
            if (!relFile.isEmpty()) {
                const QFileInfo dfi(dirPath + QLatin1Char('/') + relFile);
                if (dfi.exists() && dfi.lastModified().isValid()) {
                    const QDateTime dt = dfi.lastModified().toUTC();
                    if (!latestDirty.isValid() || dt > latestDirty)
                        latestDirty = dt;
                }
            }
        }
    }
    info.dirty = !info.modifiedFiles.isEmpty();

    const FileTimes dirFt = statPathTimes(dirPath, true, QStringLiteral("git_head_mtime"));
    info.machineCreatedAt = dirFt.created;
    QDateTime headMtime;
    for (const QString &cand : {dirPath + QStringLiteral("/.git/FETCH_HEAD"),
                                dirPath + QStringLiteral("/.git/HEAD"),
                                dirPath + QStringLiteral("/.git/index")}) {
        const QFileInfo cfi(cand);
        if (cfi.exists() && cfi.lastModified().isValid()) {
            const QDateTime dt = cfi.lastModified().toUTC();
            if (!headMtime.isValid() || dt > headMtime)
                headMtime = dt;
        }
    }
    if (!headMtime.isValid())
        headMtime = dirFt.modified;

    if (latestDirty.isValid() && (!headMtime.isValid() || latestDirty >= headMtime)) {
        info.machineModifiedAt = latestDirty;
        info.machineTimestampSource = QStringLiteral("git_dirty_mtime");
    } else if (headMtime.isValid()) {
        info.machineModifiedAt = headMtime;
        info.machineTimestampSource = QStringLiteral("git_head_mtime");
    }
    if (!info.machineCreatedAt.isValid())
        info.machineCreatedAt = info.machineModifiedAt;
    return info;
}

QHash<QString, QString> parseUnitSummary(const QString &unitPath) {
    QHash<QString, QString> info;
    const QString txt = readTextSafe(unitPath, 32768);
    static const QStringList keys = {
        QStringLiteral("Description"), QStringLiteral("ExecStart"), QStringLiteral("OnCalendar"),
        QStringLiteral("OnUnitActiveSec"), QStringLiteral("OnBootSec"),
    };
    for (const QString &rawLine : txt.split(QLatin1Char('\n'))) {
        const QString s = rawLine.trimmed();
        for (const QString &k : keys) {
            if (s.startsWith(k + QLatin1Char('=')) && !info.contains(k))
                info.insert(k, s.mid(k.size() + 1).trimmed());
        }
    }
    return info;
}

QStringList toStringList(const QJsonValue &val) {
    QStringList out;
    if (!val.isArray())
        return out;
    for (const QJsonValue &el : val.toArray()) {
        if (el.isString())
            out.append(el.toString());
    }
    return out;
}

QJsonArray fromStringList(const QStringList &list) {
    QJsonArray arr;
    for (const QString &s : list)
        arr.append(s);
    return arr;
}

void addUnique(QStringList &list, const QString &val) {
    if (!val.isEmpty() && !list.contains(val))
        list.append(val);
}

QString resolveSystemPathForDetect(const QString &raw, const SystemPaths &paths, bool isHostSystem,
                                   const QString &sysRoot) {
    if (raw == QLatin1String("~") || raw.startsWith(QLatin1String("~/")))
        return paths.expandHome(raw);
    if (raw == QLatin1String("/etc"))
        return paths.etcDir;
    if (raw.startsWith(QLatin1String("/etc/")))
        return paths.etcDir + raw.mid(4);
    if (!isHostSystem
        && (raw.startsWith(QLatin1String("/opt/")) || raw.startsWith(QLatin1String("/usr/local/bin/")))) {
        return sysRoot + raw;
    }
    return raw;
}

QString titleCaseSlug(const QString &slug) {
    const QStringList parts = slug.split(QLatin1Char('-'), Qt::SkipEmptyParts);
    QStringList out;
    for (QString p : parts) {
        if (!p.isEmpty())
            p[0] = p[0].toUpper();
        out.append(p);
    }
    return out.join(QLatin1Char(' '));
}

} // namespace

SystemScanner::SystemScanner(const SystemPaths &paths, QObject *parent) : QObject(parent), m_paths(paths) {
    qRegisterMetaType<omakit::ScanSnapshot>("omakit::ScanSnapshot");
}

SystemScanner::~SystemScanner() {
    if (m_worker) {
        m_worker->requestInterruption();
        m_worker->quit();
        m_worker->wait();
    }
}

void SystemScanner::startScan() {
    if (m_scanning) {
        m_scanAgain = true;
        return;
    }
    m_scanning = true;
    m_scanAgain = false;
    emit scanStarted();

    const SystemPaths paths = m_paths;
    QPointer<SystemScanner> self(this);
    QThread *worker = QThread::create([self, paths]() {
        ScanSnapshot snapshot;
        QString error;
        try {
            snapshot = SystemScanner::scanNow(paths);
        } catch (const std::exception &ex) {
            error = QString::fromUtf8(ex.what());
        } catch (...) {
            error = QStringLiteral("Unexpected error during live system scan");
        }
        if (QThread::currentThread()->isInterruptionRequested())
            return;
        if (self) {
            QMetaObject::invokeMethod(
                self,
                [self, snap = std::move(snapshot), error]() {
                    if (!self)
                        return;
                    self->m_scanning = false;
                    if (error.isEmpty())
                        emit self->scanFinished(snap);
                    else
                        emit self->scanFailed(error);
                    if (self->m_scanAgain) {
                        self->m_scanAgain = false;
                        self->startScan();
                    }
                },
                Qt::QueuedConnection);
        }
    });
    m_worker = worker;
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
}

void SystemScanner::triggerExternalReportRefresh() {
    if (m_paths.reportScriptPath.isEmpty())
        return;
    const QFileInfo fi(m_paths.reportScriptPath);
    if (!fi.exists() || !fi.isExecutable())
        return;
    QProcess::startDetached(m_paths.reportScriptPath,
                            {QStringLiteral("--if-changed"), QStringLiteral("--quiet")});
}

ScanSnapshot SystemScanner::scanNow(const SystemPaths &paths) {
    ScanSnapshot snap;
    const bool isHostSystem = (paths.etcDir == QLatin1String("/etc"));
    const QString sysRoot = isHostSystem ? QString() : QFileInfo(paths.etcDir).absolutePath();
    const QString pacmanLogPath =
        isHostSystem ? QStringLiteral("/var/log/pacman.log") : (sysRoot + QStringLiteral("/var/log/pacman.log"));
    const QString alpmLocalDir = isHostSystem ? QStringLiteral("/var/lib/pacman/local")
                                              : (sysRoot + QStringLiteral("/var/lib/pacman/local"));
    const QString optDirPath = isHostSystem ? QStringLiteral("/opt") : (sysRoot + QStringLiteral("/opt"));
    const QString usrLocalBinPath =
        isHostSystem ? QStringLiteral("/usr/local/bin") : (sysRoot + QStringLiteral("/usr/local/bin"));

    const QJsonObject annotations = loadAnnotations(paths);
    const ScannerRules scannerRules = loadScannerRules(paths);
    QJsonObject rawSections;

    ManifestDocument &doc = snap.manifest;
    doc.schemaVersion = QStringLiteral("1.2");
    doc.generatorVersion = QStringLiteral(OMAKIT_VERSION);
    doc.generatedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);

    const PacmanLogData pacmanLog = parsePacmanLog(pacmanLogPath);
    const QHash<QString, QDateTime> alpmDbDates = parseAlpmLocalDbDates(alpmLocalDir);
    snap.pacmanFirstInstalled = pacmanLog.firstInstalled;
    snap.pacmanLastModified = pacmanLog.lastModified;
    snap.pacmanLastRemoved = pacmanLog.lastRemoved;
    snap.pacmanTimestampSource = pacmanLog.timestampSource;
    for (auto it = alpmDbDates.constBegin(); it != alpmDbDates.constEnd(); ++it) {
        if (!snap.pacmanLastModified.contains(it.key())) {
            snap.pacmanLastModified.insert(it.key(), it.value());
            snap.pacmanTimestampSource.insert(it.key(), QStringLiteral("pacman_db"));
        }
        if (!snap.pacmanFirstInstalled.contains(it.key()))
            snap.pacmanFirstInstalled.insert(it.key(), it.value());
    }

    // -----------------------------------------------------------------------
    // 1. Machine & Omarchy Baseline Metadata
    // -----------------------------------------------------------------------
    MachineMeta &m = doc.machine;
    m.hostname = QHostInfo::localHostName();
    m.user = qEnvironmentVariable("USER");
    if (m.user.isEmpty())
        m.user = QFileInfo(paths.homeDir).fileName();
    m.kernel = QSysInfo::kernelVersion();
    m.arch = QSysInfo::currentCpuArchitecture();

    const QString shareVersion = readTextSafe(paths.omarchyShareDir + QStringLiteral("/version"), 1024).trimmed();
    const CmdResult omarchyPkgCmd =
        runCommand(paths.pacmanBin, {QStringLiteral("-Q"), QStringLiteral("omarchy")}, paths, 5000);
    QString pkgVer;
    if (omarchyPkgCmd.started && omarchyPkgCmd.exitCode == 0 && !omarchyPkgCmd.stdoutText.isEmpty()) {
        m.omarchyPackage = omarchyPkgCmd.stdoutText.split(QLatin1Char('\n')).first().trimmed();
        const QStringList toks = m.omarchyPackage.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (toks.size() >= 2)
            pkgVer = toks.last();
    } else {
        m.omarchyPackage = QStringLiteral("unknown");
    }
    m.omarchyVersion = !pkgVer.isEmpty() ? pkgVer : (!shareVersion.isEmpty() ? shareVersion : QStringLiteral("unknown"));

    // Parse [omarchy] channel from etcDir/pacman.conf
    const QString pacmanConf = readTextSafe(paths.etcDir + QStringLiteral("/pacman.conf"));
    bool inOmarchyRepo = false;
    for (const QString &rawLine : pacmanConf.split(QLatin1Char('\n'))) {
        const QString s = rawLine.trimmed();
        if (s.startsWith(QLatin1Char('['))) {
            inOmarchyRepo = (s == QLatin1String("[omarchy]"));
        } else if (inOmarchyRepo && s.startsWith(QLatin1String("Server"))) {
            const int eq = s.indexOf(QLatin1Char('='));
            if (eq > 0) {
                m.omarchyRepoUrl = s.mid(eq + 1).trimmed();
                break;
            }
        }
    }
    if (m.omarchyRepoUrl.contains(QLatin1String("/rc/"))) {
        m.omarchyChannel = QStringLiteral("rc (release candidate)");
        snap.omarchyChannel = QStringLiteral("rc");
    } else if (m.omarchyRepoUrl.contains(QLatin1String("/edge/"))) {
        m.omarchyChannel = QStringLiteral("edge");
        snap.omarchyChannel = QStringLiteral("edge");
    } else if (m.omarchyRepoUrl.contains(QLatin1String("/dev/"))) {
        m.omarchyChannel = QStringLiteral("dev");
        snap.omarchyChannel = QStringLiteral("dev");
    } else if (!m.omarchyRepoUrl.isEmpty()) {
        m.omarchyChannel = QStringLiteral("stable");
        snap.omarchyChannel = QStringLiteral("stable");
    } else {
        m.omarchyChannel = QStringLiteral("unknown");
        snap.omarchyChannel = QStringLiteral("unknown");
    }

    if (isHostSystem && !isInterrupted()) {
        const QString vendor = readTextSafe(QStringLiteral("/sys/class/dmi/id/sys_vendor"), 256).trimmed();
        const QString product = readTextSafe(QStringLiteral("/sys/class/dmi/id/product_name"), 256).trimmed();
        m.hardwareModel = (vendor + QLatin1Char(' ') + product).trimmed();
        if (m.hardwareModel.isEmpty())
            m.hardwareModel = QStringLiteral("Unknown");

        const QString cpuinfo = readTextSafe(QStringLiteral("/proc/cpuinfo"), 65536);
        m.cpu = QStringLiteral("Unknown");
        for (const QString &l : cpuinfo.split(QLatin1Char('\n'))) {
            if (l.startsWith(QLatin1String("model name"))) {
                const int c = l.indexOf(QLatin1Char(':'));
                if (c > 0) {
                    m.cpu = l.mid(c + 1).trimmed();
                    break;
                }
            }
        }

        const QString meminfo = readTextSafe(QStringLiteral("/proc/meminfo"), 16384);
        for (const QString &l : meminfo.split(QLatin1Char('\n'))) {
            if (l.startsWith(QLatin1String("MemTotal:"))) {
                const QStringList parts = l.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
                if (parts.size() >= 2) {
                    const double kb = parts.at(1).toDouble();
                    m.memoryGiB = std::round((kb / (1024.0 * 1024.0)) * 10.0) / 10.0;
                }
                break;
            }
        }

        const CmdResult lspciCmd = runCommand(QStringLiteral("/usr/bin/lspci"), {}, paths, 5000);
        if (lspciCmd.started && lspciCmd.exitCode == 0) {
            for (const QString &l : lspciCmd.stdoutText.split(QLatin1Char('\n'))) {
                if (l.contains(QLatin1String("VGA compatible controller"))
                    || l.contains(QLatin1String("3D controller"))
                    || l.contains(QLatin1String("Display controller"))) {
                    const int sep = l.indexOf(QLatin1String(": "));
                    m.gpus.append(sep >= 0 ? l.mid(sep + 2).trimmed() : l.trimmed());
                }
            }
        }

        const CmdResult hyprCmd =
            runCommand(paths.pacmanBin, {QStringLiteral("-Q"), QStringLiteral("hyprland")}, paths, 5000);
        m.hyprlandPackage = (hyprCmd.started && hyprCmd.exitCode == 0 && !hyprCmd.stdoutText.isEmpty())
                                ? hyprCmd.stdoutText.split(QLatin1Char('\n')).first().trimmed()
                                : QStringLiteral("unknown");
    }

    m.installDate = !pacmanLog.firstLineDate.isEmpty() ? pacmanLog.firstLineDate : QStringLiteral("unknown");

    if (m.omarchyChannel != QLatin1String("stable") && m.omarchyChannel != QLatin1String("unknown")) {
        const QString chSlug = snap.omarchyChannel;
        const bool canSwitch = (chSlug == QLatin1String("rc") || chSlug == QLatin1String("edge")
                                || chSlug == QLatin1String("dev"));
        CustomizationItem item;
        item.id = QStringLiteral("system:omarchy-repo-channel");
        item.category = QStringLiteral("system");
        item.subcategory = QStringLiteral("pacman");
        item.name = QStringLiteral("Omarchy Repository Channel (%1)").arg(m.omarchyChannel);
        item.description = QStringLiteral("[omarchy] repo points to %1").arg(m.omarchyRepoUrl);
        item.portability = Portability::Portable;
        item.manifestStatus = QStringLiteral("active");
        item.active = true;
        item.source = {QStringLiteral("pacman-repo"), {}, m.omarchyRepoUrl, {}, {}, {}, {}};
        item.reinstall = {true,
                          canSwitch ? QStringLiteral("command") : QStringLiteral("manual"),
                          canSwitch ? QStringList{QStringLiteral("omarchy channel set ") + chSlug}
                                    : QStringList{QStringLiteral("# Update [omarchy] Server in /etc/pacman.conf to ")
                                                  + m.omarchyRepoUrl},
                          true,
                          {},
                          {}};
        item.uninstall = {canSwitch,
                          canSwitch ? QStringLiteral("command") : QStringLiteral("manual"),
                          canSwitch ? QStringList{QStringLiteral("omarchy channel set stable")}
                                    : QStringList{QStringLiteral("# Manually restore [omarchy] Server in /etc/pacman.conf to stable")},
                          true,
                          QStringLiteral("Switches the [omarchy] pacman repository channel back to stable."),
                          {}};
        item.checkInstalled = {QStringLiteral("omarchy_default"), QStringLiteral("channel"), chSlug};
        item.paths = {QStringLiteral("/etc/pacman.conf")};
        item.backupPaths = {QStringLiteral("/etc/pacman.conf")};
        item.warnings = {QStringLiteral("Requires administrator privileges"),
                         QStringLiteral("Modifies /etc/pacman.conf repository channel")};
        const FileTimes ft = statPathTimes(paths.etcDir + QStringLiteral("/pacman.conf"));
        item.machineCreatedAt = ft.created;
        item.machineModifiedAt = ft.modified;
        item.machineTimestampSource = ft.source;
        doc.items.append(item);
    }

    if (isInterrupted())
        return snap;

    // -----------------------------------------------------------------------
    // 2. Core Omarchy Defaults & Active State
    // -----------------------------------------------------------------------
    auto runHelperFirstLine = [&](const QString &helperName, const QString &fallback) -> QString {
        const QString bin = resolveOmarchyHelper(paths, helperName);
        if (bin.isEmpty())
            return fallback;
        const CmdResult r = runCommand(bin, {}, paths, 5000);
        if (r.started && r.exitCode == 0 && !r.stdoutText.isEmpty())
            return r.stdoutText.split(QLatin1Char('\n')).first().trimmed();
        return fallback;
    };

    QString themeName =
        readTextSafe(paths.homeDir + QStringLiteral("/.local/state/omarchy/current/theme.name"), 256).trimmed();
    if (themeName.isEmpty())
        themeName = runHelperFirstLine(QStringLiteral("omarchy-theme-current"), QStringLiteral("unknown"));

    QString wallpaper;
    {
        const QFileInfo bgInfo(paths.homeDir + QStringLiteral("/.local/state/omarchy/current/background"));
        if (bgInfo.exists())
            wallpaper = paths.tildePath(bgInfo.canonicalFilePath());
    }

    const QString font = runHelperFirstLine(QStringLiteral("omarchy-font-current"), QStringLiteral("unknown"));

    QString icons = runHelperFirstLine(QStringLiteral("omarchy-icons-current"), QString());
    if (icons.isEmpty()) {
        const QString iconsRaw =
            readTextSafe(paths.homeDir + QStringLiteral("/.local/state/omarchy/current/icons.name"), 256).trimmed();
        icons = iconsRaw.isEmpty() ? QStringLiteral("unknown") : titleCaseSlug(iconsRaw);
    }

    const QString region = runHelperFirstLine(QStringLiteral("omarchy-region-current"), QStringLiteral("global"));

    QString browser = runHelperFirstLine(QStringLiteral("omarchy-default-browser"), QString());
    if (browser.isEmpty()) {
        const CmdResult xdg = runCommand(paths.xdgSettingsBin,
                                         {QStringLiteral("get"), QStringLiteral("default-web-browser")}, paths, 5000);
        if (xdg.started && xdg.exitCode == 0 && !xdg.stdoutText.isEmpty())
            browser = xdg.stdoutText.split(QLatin1Char('\n')).first().trimmed();
    }
    if (browser.isEmpty()) {
        const QString mimeTxt = readTextSafe(paths.homeDir + QStringLiteral("/.config/mimeapps.list"), 32768);
        bool inDefaults = false;
        for (const QString &l : mimeTxt.split(QLatin1Char('\n'))) {
            const QString s = l.trimmed();
            if (s.startsWith(QLatin1Char('['))) {
                inDefaults = (s == QLatin1String("[Default Applications]"));
            } else if (inDefaults
                       && (s.startsWith(QLatin1String("x-scheme-handler/https="))
                           || s.startsWith(QLatin1String("text/html=")))) {
                browser = s.mid(s.indexOf(QLatin1Char('=')) + 1).trimmed().split(QLatin1Char(';')).first();
                break;
            }
        }
    }
    if (browser.isEmpty())
        browser = QStringLiteral("unknown");

    QString terminal = runHelperFirstLine(QStringLiteral("omarchy-default-terminal"), QString());
    if (terminal.isEmpty()) {
        const QString xt = readTextSafe(paths.homeDir + QStringLiteral("/.config/xdg-terminals.list"), 4096);
        for (const QString &l : xt.split(QLatin1Char('\n'))) {
            const QString s = l.trimmed();
            if (!s.isEmpty() && !s.startsWith(QLatin1Char('#'))) {
                terminal = normalizeTerminal(s);
                break;
            }
        }
    }
    if (terminal.isEmpty())
        terminal = QStringLiteral("unknown");

    QString editor =
        readTextSafe(paths.homeDir + QStringLiteral("/.local/state/omarchy/defaults/editor"), 256).trimmed();
    if (editor.isEmpty())
        editor = runHelperFirstLine(QStringLiteral("omarchy-default-editor"), QStringLiteral("plain"));

    QString dictation =
        readTextSafe(paths.homeDir + QStringLiteral("/.config/omarchy/defaults/dictation"), 256).trimmed();
    if (dictation.isEmpty())
        dictation = runHelperFirstLine(QStringLiteral("omarchy-default-dictation"), QStringLiteral("unknown"));

    QString agent = readTextSafe(paths.homeDir + QStringLiteral("/.config/omarchy/defaults/agent"), 256).trimmed();
    if (agent.isEmpty())
        agent = runHelperFirstLine(QStringLiteral("omarchy-default-agent"), QStringLiteral("(none)"));

    const QString internalScale =
        readTextSafe(paths.homeDir + QStringLiteral("/.local/state/omarchy/toggles/hypr/internal-monitor-scale"), 256)
            .trimmed();

    snap.defaults.insert(QStringLiteral("browser"), browser);
    snap.defaults.insert(QStringLiteral("terminal"), terminal);
    snap.defaults.insert(QStringLiteral("editor"), editor);
    snap.defaults.insert(QStringLiteral("dictation"), dictation);
    snap.defaults.insert(QStringLiteral("agent"), agent);
    snap.defaults.insert(QStringLiteral("icons"), icons);
    snap.defaults.insert(QStringLiteral("font"), font);
    snap.defaults.insert(QStringLiteral("theme"), themeName);
    snap.defaults.insert(QStringLiteral("region"), region);
    snap.defaults.insert(QStringLiteral("internal_monitor_scale"),
                         internalScale.isEmpty() ? QStringLiteral("auto") : internalScale);

    {
        QJsonObject defaultsObj;
        for (auto it = snap.defaults.constBegin(); it != snap.defaults.constEnd(); ++it)
            defaultsObj.insert(it.key(), it.value());
        defaultsObj.insert(QStringLiteral("wallpaper"), wallpaper);
        rawSections.insert(QStringLiteral("defaults"), defaultsObj);
    }

    struct DefaultRow {
        QString key;
        QString cur;
        QString stock;
        QString label;
        QStringList reinstallCmds;
        ActionSpec uninstall;
        QStringList backupPaths;
        bool differs;
    };

    const QString browserSlug = normalizeBrowser(browser);
    const QString themeSlug = slugify(themeName);
    const bool iconsPapercraft = (icons.compare(QLatin1String("papercraft"), Qt::CaseInsensitive) == 0);

    const QList<DefaultRow> defaultRows = {
        {QStringLiteral("browser"),
         browser,
         QStringLiteral("google-chrome.desktop"),
         QStringLiteral("Default Web Browser"),
         {QStringLiteral("omarchy default browser ") + browserSlug},
         {true, QStringLiteral("command"), {QStringLiteral("omarchy default browser chrome")}, false,
          QStringLiteral("Restores stock Omarchy default web browser (Google Chrome)."), {}},
         {QStringLiteral("~/.config/mimeapps.list")},
         !browser.isEmpty() && browser != QLatin1String("unknown")
             && browserSlug != QLatin1String("chrome")},
        {QStringLiteral("terminal"),
         terminal,
         QStringLiteral("foot"),
         QStringLiteral("Default Terminal"),
         {QStringLiteral("omarchy install terminal ") + normalizeTerminal(terminal)},
         {true, QStringLiteral("command"), {QStringLiteral("omarchy default terminal foot")}, false,
          QStringLiteral("Restores stock Omarchy default terminal (foot)."), {}},
         {QStringLiteral("~/.config/xdg-terminals.list")},
         !terminal.isEmpty() && terminal != QLatin1String("unknown")
             && normalizeTerminal(terminal) != QLatin1String("foot")},
        {QStringLiteral("editor"),
         editor,
         QStringLiteral("plain"),
         QStringLiteral("Default Editor"),
         {QStringLiteral("omarchy default editor ") + editor},
         {true, QStringLiteral("command"), {QStringLiteral("omarchy default editor plain")}, false,
          QStringLiteral("Restores stock Omarchy default editor (plain)."), {}},
         {QStringLiteral("~/.local/state/omarchy/defaults/editor")},
         !editor.isEmpty() && editor != QLatin1String("unknown")
             && editor.compare(QLatin1String("plain"), Qt::CaseInsensitive) != 0},
        {QStringLiteral("dictation"),
         dictation,
         QStringLiteral("monologue"),
         QStringLiteral("Default Dictation"),
         {QStringLiteral("omarchy default dictation ") + dictation},
         {true, QStringLiteral("command"), {QStringLiteral("omarchy default dictation monologue")}, false,
          QStringLiteral("Restores stock Omarchy default dictation backend (monologue)."), {}},
         {QStringLiteral("~/.config/omarchy/defaults/dictation")},
         !dictation.isEmpty() && dictation != QLatin1String("unknown")
             && dictation.compare(QLatin1String("monologue"), Qt::CaseInsensitive) != 0},
        {QStringLiteral("agent"),
         agent,
         QStringLiteral("(none)"),
         QStringLiteral("Default Coding Agent"),
         {QStringLiteral("omarchy default agent ") + agent},
         {true, QStringLiteral("remove"), {QStringLiteral("rm -f ~/.config/omarchy/defaults/agent")}, false,
          QStringLiteral("Clears the default coding agent back to stock (none)."), {}},
         {QStringLiteral("~/.config/omarchy/defaults/agent")},
         !agent.isEmpty() && agent != QLatin1String("unknown") && agent != QLatin1String("(none)")},
        {QStringLiteral("icons"),
         icons,
         QStringLiteral("Omarchy"),
         QStringLiteral("App Icon Set"),
         {QStringLiteral("omarchy icons set ") + icons.toLower()},
         {true, QStringLiteral("command"),
          {iconsPapercraft ? QStringLiteral("omarchy icons set original")
                           : QStringLiteral("omarchy icons set papercraft")},
          false,
          iconsPapercraft ? QStringLiteral("Switches icon set to Original (Papercraft is Omarchy's shipped default).")
                          : QStringLiteral("Restores shipped Omarchy default icon set (Papercraft)."),
          {}},
         {QStringLiteral("~/.local/state/omarchy/current/icons.name")},
         !icons.isEmpty() && icons != QLatin1String("unknown")
             && icons.compare(QLatin1String("Omarchy"), Qt::CaseInsensitive) != 0},
        {QStringLiteral("theme"),
         themeName,
         QStringLiteral("Tokyo Night"),
         QStringLiteral("Active Theme"),
         {QStringLiteral("omarchy theme set ") + themeSlug},
         {true, QStringLiteral("command"), {QStringLiteral("omarchy theme set tokyo-night")}, false,
          QStringLiteral("Restores stock Omarchy theme (Tokyo Night)."), {}},
         {QStringLiteral("~/.local/state/omarchy/current/theme.name")},
         !themeName.isEmpty() && themeName.compare(QLatin1String("unknown"), Qt::CaseInsensitive) != 0
             && themeSlug != QLatin1String("tokyo-night")},
        {QStringLiteral("font"),
         font,
         QStringLiteral("JetBrainsMono Nerd Font"),
         QStringLiteral("System Font"),
         {QStringLiteral("omarchy font set ") + shellPathTilde(font)},
         {true, QStringLiteral("command"), {QStringLiteral("omarchy font set 'JetBrainsMono Nerd Font'")}, false,
          QStringLiteral("Restores stock Omarchy monospace font (JetBrainsMono Nerd Font)."), {}},
         {QStringLiteral("~/.config/fontconfig/fonts.conf")},
         !font.isEmpty() && font.compare(QLatin1String("unknown"), Qt::CaseInsensitive) != 0
             && font.compare(QLatin1String("JetBrainsMono Nerd Font"), Qt::CaseInsensitive) != 0
             && font.compare(QLatin1String("JetBrainsMono NF"), Qt::CaseInsensitive) != 0},
    };

    for (const DefaultRow &dr : defaultRows) {
        if (!dr.differs)
            continue;
        CustomizationItem item;
        item.id = QStringLiteral("default:") + dr.key;
        item.category = QStringLiteral("defaults");
        item.subcategory = dr.key;
        item.name = QStringLiteral("%1: %2").arg(dr.label, dr.cur);
        item.description = QStringLiteral("Changed from stock (%1) to %2.").arg(dr.stock, dr.cur);
        item.portability = Portability::Portable;
        item.manifestStatus = QStringLiteral("active");
        item.active = true;
        item.source = {QStringLiteral("omarchy-default"), {}, {}, {}, {}, dr.stock, dr.cur};
        item.reinstall = {true, QStringLiteral("command"), dr.reinstallCmds, false, {}, {}};
        item.uninstall = dr.uninstall;
        item.checkInstalled = {QStringLiteral("omarchy_default"), dr.key, dr.cur};
        item.backupPaths = dr.backupPaths;
        if (!dr.backupPaths.isEmpty()) {
            const FileTimes ft = statPathTimes(paths.expandHome(dr.backupPaths.constFirst()));
            item.machineCreatedAt = ft.created;
            item.machineModifiedAt = ft.modified;
            item.machineTimestampSource = ft.source;
        }
        doc.items.append(item);
    }

    if (!internalScale.isEmpty() && internalScale != QLatin1String("auto")) {
        const QString scalePath = QStringLiteral("~/.local/state/omarchy/toggles/hypr/internal-monitor-scale");
        CustomizationItem item;
        item.id = QStringLiteral("default:internal-monitor-scale");
        item.category = QStringLiteral("defaults");
        item.subcategory = QStringLiteral("display");
        item.name = QStringLiteral("Internal Monitor Scale: %1x").arg(internalScale);
        item.description = QStringLiteral("Explicit HiDPI scale factor for built-in laptop panel.");
        item.portability = Portability::MachineSpecific;
        item.manifestStatus = QStringLiteral("active");
        item.active = true;
        item.source = {QStringLiteral("omarchy-toggle"), {}, {}, {}, {}, QStringLiteral("auto"), internalScale};
        item.reinstall = {true,
                          QStringLiteral("command"),
                          {QStringLiteral("omarchy hyprland monitor scaling ") + internalScale},
                          false,
                          {},
                          {}};
        item.uninstall = {true,
                          QStringLiteral("remove"),
                          {QStringLiteral("rm -f ") + scalePath},
                          false,
                          QStringLiteral("Removes explicit internal monitor scale override and restores automatic scaling."),
                          {}};
        item.checkInstalled = {QStringLiteral("omarchy_default"), QStringLiteral("internal_monitor_scale"),
                               internalScale};
        item.paths = {scalePath};
        item.backupPaths = {scalePath};
        item.warnings = {QStringLiteral("Hardware/machine-specific display scaling override")};
        const FileTimes ft = statPathTimes(paths.expandHome(scalePath));
        item.machineCreatedAt = ft.created;
        item.machineModifiedAt = ft.modified;
        item.machineTimestampSource = ft.source;
        doc.items.append(item);
    }

    if (isInterrupted())
        return snap;

    // -----------------------------------------------------------------------
    // 3. Packages vs Stock Omarchy
    // -----------------------------------------------------------------------
    snap.stockBasePackages =
        readPkgListFile(paths.omarchyShareDir + QStringLiteral("/install/omarchy-base.packages"));
    const QSet<QString> stockOther =
        readPkgListFile(paths.omarchyShareDir + QStringLiteral("/install/omarchy-other.packages"));
    const QSet<QString> &isoBootstrap = pacmanLog.isoBootstrap;

    QSet<QString> explicitRepo;
    {
        const CmdResult r = runCommand(paths.pacmanBin, {QStringLiteral("-Qqen")}, paths, 10000);
        if (r.started && r.exitCode == 0) {
            for (const QString &l : r.stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
                explicitRepo.insert(l.trimmed());
        }
    }
    {
        const CmdResult r = runCommand(paths.pacmanBin, {QStringLiteral("-Qqem")}, paths, 10000);
        if (r.started && r.exitCode == 0) {
            for (const QString &l : r.stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
                snap.foreignPackages.insert(l.trimmed());
        }
    }
    snap.explicitPackages = explicitRepo;
    snap.explicitPackages.unite(snap.foreignPackages);

    struct PkgMeta {
        QString version;
        QString description;
        QString url;
        QString installDate;
    };
    QHash<QString, PkgMeta> qiMap;
    {
        const CmdResult r = runCommand(paths.pacmanBin, {QStringLiteral("-Qi")}, paths, 20000);
        if (r.started && r.exitCode == 0 && !r.stdoutText.isEmpty()) {
            QHash<QString, QString> cur;
            QString lastKey;
            auto flush = [&]() {
                const QString name = cur.value(QStringLiteral("Name"));
                if (!name.isEmpty()) {
                    PkgMeta pm;
                    pm.version = cur.value(QStringLiteral("Version"));
                    pm.description = cur.value(QStringLiteral("Description"));
                    pm.url = cur.value(QStringLiteral("URL"));
                    pm.installDate = cur.value(QStringLiteral("Install Date"));
                    qiMap.insert(name, pm);
                    snap.installedPackages.insert(name, pm.version);
                }
                cur.clear();
                lastKey.clear();
            };
            for (const QString &line : r.stdoutText.split(QLatin1Char('\n'))) {
                if (line.trimmed().isEmpty()) {
                    flush();
                    continue;
                }
                if (line.size() > 18 && line.mid(16, 2) == QLatin1String(": ")) {
                    const QString key = line.left(16).trimmed();
                    const QString val = line.mid(18).trimmed();
                    cur.insert(key, val);
                    lastKey = key;
                } else if (!lastKey.isEmpty() && line.startsWith(QLatin1Char(' '))) {
                    cur[lastKey] = cur.value(lastKey) + QLatin1Char(' ') + line.trimmed();
                }
            }
            flush();
        }
    }

    // Ensure explicit packages are reflected in installedPackages even if a minimal mock skipped -Qi
    for (const QString &pkg : snap.explicitPackages) {
        if (!snap.installedPackages.contains(pkg))
            snap.installedPackages.insert(pkg, QString());
    }

    QHash<QString, QStringList> repoMap;
    {
        const CmdResult r = runCommand(paths.pacmanBin, {QStringLiteral("-Sl")}, paths, 15000);
        if (r.started && r.exitCode == 0) {
            for (const QString &line : r.stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                const QStringList parts = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
                if (parts.size() >= 2)
                    repoMap[parts.at(1)].append(parts.at(0));
            }
        }
    }

    // Check missing stock base packages respecting pacman virtual `provides` via `pacman -T`
    QStringList missingStockList;
    if (!snap.stockBasePackages.isEmpty()) {
        QStringList sortedStock = snap.stockBasePackages.values();
        sortedStock.sort();
        QStringList args = {QStringLiteral("-T")};
        args.append(sortedStock);
        const CmdResult r = runCommand(paths.pacmanBin, args, paths, 10000);
        if (r.started) {
            if (!r.stdoutText.isEmpty()) {
                QSet<QString> missSet;
                for (const QString &l : r.stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                    const QString p = l.trimmed();
                    if (!p.isEmpty())
                        missSet.insert(p);
                }
                missingStockList = missSet.values();
                missingStockList.sort();
                snap.missingStockPackages = missSet;
            }
        } else if (!snap.installedPackages.isEmpty()) {
            for (const QString &p : sortedStock) {
                if (!snap.installedPackages.contains(p)) {
                    missingStockList.append(p);
                    snap.missingStockPackages.insert(p);
                }
            }
        }
    }

    QStringList extraExplicit;
    for (const QString &pkg : snap.explicitPackages) {
        if (!snap.stockBasePackages.contains(pkg) && !stockOther.contains(pkg)
            && !coreOsBootstrapPackages().contains(pkg)) {
            extraExplicit.append(pkg);
        }
    }
    extraExplicit.sort();

    const QJsonObject pkgNotes = annotations.value(QStringLiteral("packages")).toObject();
    QList<CustomizationItem> archItems;
    QList<CustomizationItem> omarchyItems;
    QList<CustomizationItem> aurItems;
    QList<CustomizationItem> legacyItems;

    for (const QString &pkg : extraExplicit) {
        const PkgMeta pm = qiMap.value(pkg);
        const QStringList repos = repoMap.value(pkg);
        const QJsonObject ann = pkgNotes.value(pkg).toObject();
        const bool isForeign = snap.foreignPackages.contains(pkg);
        const bool isOmarchyRepo = !isForeign && repos.contains(QStringLiteral("omarchy"));
        const bool isLegacyIso = !isForeign && isoBootstrap.contains(pkg);

        QString sourceType;
        QString subcat;
        QString repoLabel;
        QStringList defaultCmds;
        if (isForeign) {
            sourceType = QStringLiteral("pacman-aur");
            subcat = QStringLiteral("aur");
            repoLabel = QStringLiteral("AUR");
            defaultCmds = {QStringLiteral("omarchy pkg aur add ") + pkg};
        } else if (isOmarchyRepo) {
            sourceType = QStringLiteral("pacman-omarchy");
            subcat = isLegacyIso ? QStringLiteral("legacy-omarchy-iso") : QStringLiteral("omarchy-repo");
            repoLabel = repos.join(QLatin1Char(','));
            defaultCmds = {QStringLiteral("omarchy pkg add ") + pkg};
        } else {
            sourceType = QStringLiteral("pacman-arch");
            subcat = isLegacyIso ? QStringLiteral("legacy-omarchy-iso") : QStringLiteral("arch-repo");
            repoLabel = repos.isEmpty() ? QStringLiteral("repo") : repos.join(QLatin1Char(','));
            defaultCmds = {QStringLiteral("omarchy pkg add ") + pkg};
        }

        const QString notes = ann.value(QStringLiteral("notes")).toString();
        const QString group = ann.value(QStringLiteral("group")).toString(QStringLiteral("General"));
        const Portability port =
            portabilityFromString(ann.value(QStringLiteral("portability")).toString(QStringLiteral("portable")));
        const QStringList annCmds = toStringList(ann.value(QStringLiteral("reinstall_commands")));

        CustomizationItem item;
        item.id = QStringLiteral("pkg:") + pkg;
        item.category = QStringLiteral("packages");
        item.subcategory = subcat;
        item.name = pkg;
        item.description = !pm.description.isEmpty() ? pm.description : notes;
        item.portability = port;
        item.manifestStatus = QStringLiteral("installed");
        item.active = true;
        item.source = {sourceType, repoLabel, pm.url, {}, pm.version, {}, {}};
        item.reinstall = {true, QStringLiteral("command"), annCmds.isEmpty() ? defaultCmds : annCmds, true, notes, {}};
        item.uninstall = {true,
                          QStringLiteral("command"),
                          {QStringLiteral("omarchy pkg drop ") + pkg},
                          true,
                          QStringLiteral("Removes package and unneeded dependencies via pacman -Rns (preview dependency cascade first)."),
                          {}};
        item.checkInstalled = {QStringLiteral("pacman_pkg"), pkg, QStringLiteral("installed")};
        item.warnings = {QStringLiteral("Requires administrator privileges")};
        if (isForeign)
            item.warnings.append(QStringLiteral("AUR package — builds from PKGBUILD on reinstall"));
        if (port == Portability::MachineSpecific)
            item.warnings.append(QStringLiteral("Hardware/machine-specific package"));
        item.details.insert(QStringLiteral("group"), group);
        if (!pm.installDate.isEmpty())
            item.details.insert(QStringLiteral("install_date"), pm.installDate);

        // Populate live package timestamps: prefer single-pass pacman.log (distinguishes
        // first install vs last upgrade), falling back to ALPM local DB epoch, then pacman -Qi.
        if (snap.pacmanFirstInstalled.contains(pkg))
            item.machineCreatedAt = snap.pacmanFirstInstalled.value(pkg);
        if (snap.pacmanLastModified.contains(pkg)) {
            item.machineModifiedAt = snap.pacmanLastModified.value(pkg);
            item.machineTimestampSource = snap.pacmanTimestampSource.value(pkg, QStringLiteral("pacman_db"));
        } else if (!pm.installDate.isEmpty()) {
            const QDateTime qiDt = parseIsoTimestamp(pm.installDate);
            if (qiDt.isValid()) {
                item.machineModifiedAt = qiDt;
                if (!item.machineCreatedAt.isValid())
                    item.machineCreatedAt = qiDt;
                item.machineTimestampSource = QStringLiteral("pacman_db");
                snap.pacmanLastModified.insert(pkg, qiDt);
                snap.pacmanFirstInstalled.insert(pkg, qiDt);
                snap.pacmanTimestampSource.insert(pkg, QStringLiteral("pacman_db"));
            }
        }
        if (!item.machineCreatedAt.isValid())
            item.machineCreatedAt = item.machineModifiedAt;

        if (isLegacyIso)
            legacyItems.append(item);
        else if (isForeign)
            aurItems.append(item);
        else if (isOmarchyRepo)
            omarchyItems.append(item);
        else
            archItems.append(item);
    }

    doc.items.append(archItems);
    doc.items.append(omarchyItems);
    doc.items.append(aurItems);
    doc.items.append(legacyItems);

    for (const QString &pkg : missingStockList) {
        CustomizationItem item;
        item.id = QStringLiteral("pkg-removed:") + pkg;
        item.category = QStringLiteral("packages");
        item.subcategory = QStringLiteral("removed-stock");
        item.name = QStringLiteral("Removed/Absent Stock Package: ") + pkg;
        item.description = QStringLiteral("Present in stock omarchy-base.packages but not installed on this machine.");
        item.portability = Portability::Portable;
        item.manifestStatus = QStringLiteral("removed_from_stock");
        item.active = true;
        item.source = {QStringLiteral("omarchy-stock-base"), {}, {}, {}, {}, {}, {}};
        item.reinstall = {true, QStringLiteral("command"), {QStringLiteral("omarchy pkg drop ") + pkg}, true, {}, {}};
        item.uninstall = {true,
                          QStringLiteral("command"),
                          {QStringLiteral("omarchy pkg add ") + pkg},
                          true,
                          QStringLiteral("Restores stock Omarchy package '%1' from repositories.").arg(pkg),
                          {}};
        item.checkInstalled = {QStringLiteral("pacman_pkg"), pkg, QStringLiteral("absent")};
        item.warnings = {QStringLiteral("Requires administrator privileges"),
                         QStringLiteral("Stock Omarchy base package — reverting restores Omarchy default")};
        if (snap.pacmanLastRemoved.contains(pkg)) {
            item.machineModifiedAt = snap.pacmanLastRemoved.value(pkg);
            item.machineCreatedAt = item.machineModifiedAt;
            item.machineTimestampSource = QStringLiteral("pacman_log_remove");
        }
        doc.items.append(item);
    }

    if (isInterrupted())
        return snap;

    // -----------------------------------------------------------------------
    // 4. Secondary Ecosystems (unowned /opt, AppImages, Flatpaks, mise)
    // -----------------------------------------------------------------------
    {
        const QJsonObject extOptNotes = annotations.value(QStringLiteral("external_opt")).toObject();
        const QDir optDir(optDirPath);
        if (optDir.exists()) {
            const QFileInfoList entries = optDir.entryInfoList(QDir::NoDotAndDotDot | QDir::Dirs | QDir::Files, QDir::Name);
            QStringList optPathsToCheck;
            for (const QFileInfo &fi : entries) {
                const QString name = fi.fileName();
                if (name == QLatin1String("containerd") || name == QLatin1String("packages"))
                    continue;
                optPathsToCheck.append(fi.absoluteFilePath());
            }
            const QSet<QString> optOwned = batchPacmanOwned(optPathsToCheck, paths);

            for (const QFileInfo &fi : entries) {
                const QString name = fi.fileName();
                if (name == QLatin1String("containerd") || name == QLatin1String("packages"))
                    continue;
                const QString canonicalOptPath = QStringLiteral("/opt/") + name;
                if (isOwnedInBatch(fi.absoluteFilePath(), optOwned))
                    continue;
                const QJsonObject ann = extOptNotes.value(canonicalOptPath).toObject();
                const QStringList reinstCmds = toStringList(ann.value(QStringLiteral("reinstall_commands")));
                QStringList uninstCmds = toStringList(ann.value(QStringLiteral("uninstall_commands")));
                const QString dispName = ann.value(QStringLiteral("name")).toString(name);
                if (uninstCmds.isEmpty()) {
                    uninstCmds.append(QStringLiteral("# Use the vendor uninstaller for %1 (never blindly rm -rf %2)")
                                          .arg(dispName, canonicalOptPath));
                }

                CustomizationItem item;
                item.id = QStringLiteral("external:") + name;
                item.category = QStringLiteral("external_software");
                item.subcategory = QStringLiteral("opt");
                item.name = dispName;
                item.description = ann.value(QStringLiteral("description"))
                                       .toString(QStringLiteral("Software installed in /opt outside pacman."));
                item.portability = portabilityFromString(
                    ann.value(QStringLiteral("portability")).toString(QStringLiteral("portable")));
                item.manifestStatus = QStringLiteral("installed");
                item.active = true;
                item.source = {ann.value(QStringLiteral("source_type")).toString(QStringLiteral("external-installer")),
                               {},
                               ann.value(QStringLiteral("source_url")).toString(),
                               {},
                               {},
                               {},
                               {}};
                item.reinstall = {!reinstCmds.isEmpty(), QStringLiteral("manual"), reinstCmds, true, {}, {}};
                item.uninstall = {false,
                                  QStringLiteral("manual"),
                                  uninstCmds,
                                  true,
                                  QStringLiteral("External /opt install outside pacman — uninstall manually via vendor uninstaller."),
                                  {}};
                item.checkInstalled = {QStringLiteral("path_exists"), canonicalOptPath, QStringLiteral("directory")};
                item.paths = {canonicalOptPath};
                item.warnings = {QStringLiteral("Requires administrator privileges"),
                                 QStringLiteral("External /opt install — manual action only; never blindly delete /opt")};
                const FileTimes ft = statPathTimes(fi.absoluteFilePath());
                item.machineCreatedAt = ft.created;
                item.machineModifiedAt = ft.modified;
                item.machineTimestampSource = ft.source;
                doc.items.append(item);
            }
        }

        const QDir appsDir(paths.homeDir + QStringLiteral("/Applications"));
        if (appsDir.exists()) {
            for (const QFileInfo &fi : appsDir.entryInfoList(QDir::Files, QDir::Name)) {
                const QString aiPath = paths.tildePath(fi.absoluteFilePath());
                const double sizeMb = std::round((static_cast<double>(fi.size()) / (1024.0 * 1024.0)) * 10.0) / 10.0;
                CustomizationItem item;
                item.id = QStringLiteral("appimage:") + fi.fileName();
                item.category = QStringLiteral("external_software");
                item.subcategory = QStringLiteral("appimage");
                item.name = fi.fileName();
                item.description = QStringLiteral("AppImage in ~/Applications (%1 MiB).").arg(sizeMb, 0, 'f', 1);
                item.portability = Portability::Portable;
                item.manifestStatus = QStringLiteral("installed");
                item.active = true;
                item.source = {QStringLiteral("appimage"), {}, {}, {}, {}, {}, {}};
                item.reinstall = {false, QStringLiteral("manual"), {}, false, {}, {}};
                item.uninstall = {true,
                                  QStringLiteral("remove"),
                                  {QStringLiteral("rm -f ") + shellPathTilde(aiPath)},
                                  false,
                                  QStringLiteral("Backs up and removes the AppImage from ~/Applications."),
                                  {}};
                item.checkInstalled = {QStringLiteral("path_exists"), aiPath, QStringLiteral("file")};
                item.paths = {aiPath};
                item.backupPaths = {aiPath};
                item.warnings = {QStringLiteral("No automated upstream reinstall — keep backup before removing")};
                const FileTimes ft = statPathTimes(fi.absoluteFilePath());
                item.machineCreatedAt = ft.created;
                item.machineModifiedAt = ft.modified;
                item.machineTimestampSource = ft.source;
                doc.items.append(item);
            }
        }

        // Flatpak applications (if flatpak is installed)
        const CmdResult flatpakCmd = runCommand(
            paths.flatpakBin,
            {QStringLiteral("list"), QStringLiteral("--app"),
             QStringLiteral("--columns=application,name,version,origin")},
            paths, 6000);
        if (flatpakCmd.started && flatpakCmd.exitCode == 0 && !flatpakCmd.stdoutText.isEmpty()) {
            QStringList lines = flatpakCmd.stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            lines.sort();
            for (const QString &line : lines) {
                const QStringList cols = line.split(QLatin1Char('\t'));
                const QString appId = cols.value(0).trimmed();
                if (appId.isEmpty() || !appId.contains(QLatin1Char('.')))
                    continue;
                const QString appName = cols.value(1).trimmed();
                const QString appVer = cols.value(2).trimmed();
                const QString origin = cols.value(3).trimmed();
                snap.installedFlatpaks.insert(appId, origin.isEmpty() ? QStringLiteral("flathub") : origin);

                CustomizationItem item;
                item.id = QStringLiteral("flatpak:") + appId;
                item.category = QStringLiteral("packages");
                item.subcategory = QStringLiteral("flatpak");
                item.name = appName.isEmpty() ? appId : appName;
                item.description = origin.isEmpty()
                                       ? QStringLiteral("Flatpak app (%1)").arg(appId)
                                       : QStringLiteral("Flatpak app (%1 from %2)").arg(appId, origin);
                item.portability = Portability::Portable;
                item.manifestStatus = QStringLiteral("installed");
                item.active = true;
                item.source = {QStringLiteral("flatpak"), origin, {}, {}, appVer, {}, {}};
                const QString installCmd = origin.isEmpty()
                                               ? QStringLiteral("flatpak install -y %1").arg(appId)
                                               : QStringLiteral("flatpak install -y %1 %2").arg(origin, appId);
                item.reinstall = {true, QStringLiteral("command"), {installCmd}, false, {}, {}};
                item.uninstall = {true,
                                  QStringLiteral("command"),
                                  {QStringLiteral("flatpak uninstall -y ") + appId},
                                  false,
                                  QStringLiteral("Removes Flatpak application via flatpak uninstall."),
                                  {}};
                item.checkInstalled = {QStringLiteral("flatpak_app"), appId, QStringLiteral("installed")};
                item.details.insert(QStringLiteral("flatpak_id"), appId);
                if (!origin.isEmpty())
                    item.details.insert(QStringLiteral("origin"), origin);

                const QString userFpDir = paths.homeDir + QStringLiteral("/.local/share/flatpak/app/") + appId
                                          + QStringLiteral("/current");
                const QString sysFpDir =
                    (isHostSystem ? QStringLiteral("/var/lib/flatpak/app/")
                                  : (sysRoot + QStringLiteral("/var/lib/flatpak/app/")))
                    + appId + QStringLiteral("/current");
                FileTimes ft = statPathTimes(userFpDir, true, QStringLiteral("flatpak_app_dir"));
                if (!ft.modified.isValid())
                    ft = statPathTimes(sysFpDir, true, QStringLiteral("flatpak_app_dir"));
                item.machineCreatedAt = ft.created;
                item.machineModifiedAt = ft.modified;
                item.machineTimestampSource = ft.source;
                doc.items.append(item);
            }
        }

        // mise managed runtimes
        const CmdResult miseCmd =
            runCommand(paths.miseBin, {QStringLiteral("ls"), QStringLiteral("--json")}, paths, 8000);
        if (miseCmd.started && miseCmd.exitCode == 0 && !miseCmd.stdoutText.isEmpty()) {
            const QJsonDocument miseDoc = QJsonDocument::fromJson(miseCmd.stdoutText.toUtf8());
            if (miseDoc.isObject()) {
                const QJsonObject miseObj = miseDoc.object();
                QStringList toolNames = miseObj.keys();
                toolNames.sort();
                for (const QString &tool : toolNames) {
                    for (const QJsonValue &vv : miseObj.value(tool).toArray()) {
                        const QJsonObject vo = vv.toObject();
                        const QString version = vo.value(QStringLiteral("version")).toString();
                        const QString requested = vo.value(QStringLiteral("requested_version")).toString();
                        const QString installPath = vo.value(QStringLiteral("install_path")).toString();
                        const bool active = vo.value(QStringLiteral("active")).toBool(false);
                        const QString srcPath = paths.tildePath(
                            vo.value(QStringLiteral("source")).toObject().value(QStringLiteral("path")).toString());

                        if (!requested.isEmpty() || !version.isEmpty())
                            snap.miseTools.insert(tool, !requested.isEmpty() ? requested : version);

                        if (requested.isEmpty())
                            continue;

                        const QString miseSrc = srcPath.isEmpty() ? QStringLiteral("~/.config/mise/config.toml") : srcPath;
                        CustomizationItem item;
                        item.id = QStringLiteral("mise:%1@%2").arg(tool, requested);
                        item.category = QStringLiteral("languages");
                        item.subcategory = QStringLiteral("mise");
                        item.name = QStringLiteral("mise %1 %2").arg(tool, requested);
                        item.description = QStringLiteral("Global runtime managed by mise (installed: %1).").arg(version);
                        item.portability = Portability::Portable;
                        item.manifestStatus = active ? QStringLiteral("active") : QStringLiteral("installed");
                        item.active = true;
                        item.source = {QStringLiteral("mise"), {}, {}, {}, version, {}, {}};
                        item.reinstall = {true,
                                          QStringLiteral("command"),
                                          {QStringLiteral("mise use -g %1@%2").arg(tool, requested)},
                                          false,
                                          {},
                                          {}};
                        item.uninstall = {true,
                                          QStringLiteral("command"),
                                          {QStringLiteral("mise unuse -g ") + tool,
                                           QStringLiteral("mise uninstall %1@%2").arg(tool, requested)},
                                          false,
                                          QStringLiteral("Unpins global mise runtime and removes this installed version."),
                                          {}};
                        item.checkInstalled = {QStringLiteral("mise_tool"), tool, requested};
                        if (!srcPath.isEmpty())
                            item.paths = {srcPath};
                        item.backupPaths = {miseSrc};
                        FileTimes ft;
                        if (!installPath.isEmpty())
                            ft = statPathTimes(installPath, true, QStringLiteral("mise_install_dir"));
                        if (!ft.modified.isValid())
                            ft = statPathTimes(paths.expandHome(miseSrc));
                        item.machineCreatedAt = ft.created;
                        item.machineModifiedAt = ft.modified;
                        item.machineTimestampSource = ft.source;
                        doc.items.append(item);
                    }
                }
            }
        }
    }

    if (isInterrupted())
        return snap;

    // -----------------------------------------------------------------------
    // 5. Omarchy Shell Config (shell.json) & Active Plugin IDs
    // -----------------------------------------------------------------------
    QString activeBarId;
    {
        const QString stockShellPath = paths.omarchyShareDir + QStringLiteral("/config/omarchy/shell.json");
        const QString userShellPath = paths.homeDir + QStringLiteral("/.config/omarchy/shell.json");
        const QJsonObject stockShell =
            QJsonDocument::fromJson(readTextSafe(stockShellPath).toUtf8()).object();
        const QJsonObject userShell =
            QJsonDocument::fromJson(readTextSafe(userShellPath).toUtf8()).object();

        auto collectWidgets = [](const QJsonObject &cfg) -> QSet<QString> {
            QSet<QString> ids;
            const QJsonObject layout = cfg.value(QStringLiteral("bar")).toObject().value(QStringLiteral("layout")).toObject();
            static const QStringList slotsList = {QStringLiteral("left"), QStringLiteral("centerBegin"),
                                                  QStringLiteral("center"), QStringLiteral("centerEnd"),
                                                  QStringLiteral("right"), QStringLiteral("tray")};
            for (const QString &slot : slotsList) {
                for (const QJsonValue &wv : layout.value(slot).toArray()) {
                    const QString wid = wv.toObject().value(QStringLiteral("id")).toString();
                    if (!wid.isEmpty())
                        ids.insert(wid);
                }
            }
            return ids;
        };

        const QSet<QString> stockWidgets = collectWidgets(stockShell);
        const QSet<QString> userWidgets = collectWidgets(userShell);
        snap.activePluginIds = userWidgets;

        activeBarId = userShell.value(QStringLiteral("bar")).toObject().value(QStringLiteral("id")).toString();
        if (!activeBarId.isEmpty())
            snap.activePluginIds.insert(activeBarId);
        for (const QJsonValue &pv : userShell.value(QStringLiteral("plugins")).toArray()) {
            const QString pid = pv.toObject().value(QStringLiteral("id")).toString();
            if (!pid.isEmpty())
                snap.activePluginIds.insert(pid);
        }

        const bool shellModified = !userShell.isEmpty() && (stockShell != userShell);
        const QString shellSha = sha256File(userShellPath);
        QString shellDiffStr;
        if (shellModified) {
            const QString stockPretty = QString::fromUtf8(QJsonDocument(stockShell).toJson(QJsonDocument::Indented));
            const QString userPretty = QString::fromUtf8(QJsonDocument(userShell).toJson(QJsonDocument::Indented));
            const QStringList diffLines =
                computeUnifiedDiffLines(splitLines(stockPretty), splitLines(userPretty), stockShellPath,
                                        paths.tildePath(userShellPath));
            shellDiffStr = redactSecrets(diffLines.join(QLatin1Char('\n')));
        }

        QSet<QString> addedWidgets = userWidgets;
        addedWidgets.subtract(stockWidgets);

        QJsonObject shRaw;
        shRaw.insert(QStringLiteral("modified"), shellModified);
        shRaw.insert(QStringLiteral("bar_id"),
                     activeBarId.isEmpty() ? QStringLiteral("omarchy.bar (stock)") : activeBarId);
        shRaw.insert(QStringLiteral("stock_path"), stockShellPath);
        shRaw.insert(QStringLiteral("sha256"), shellSha);
        shRaw.insert(QStringLiteral("unified_diff"), shellDiffStr);
        rawSections.insert(QStringLiteral("shell_diff"), shRaw);

        // Emit shell.json item after plugins/themes below so ordering stays clean, or right here:
        if (shellModified) {
            const int lockSec = userShell.value(QStringLiteral("idle")).toObject().value(QStringLiteral("lock")).toInt(300);
            CustomizationItem item;
            item.id = QStringLiteral("config:omarchy/shell.json");
            item.category = QStringLiteral("configs");
            item.subcategory = QStringLiteral("omarchy-shell");
            item.name = QStringLiteral("Omarchy Shell Layout & Idle Config (shell.json)");
            item.description = QStringLiteral("Bar=%1, idle lock=%2s, +%3 custom widgets.")
                                   .arg(activeBarId.isEmpty() ? QStringLiteral("omarchy.bar (stock)") : activeBarId)
                                   .arg(lockSec)
                                   .arg(addedWidgets.size());
            item.portability = Portability::Portable;
            item.manifestStatus = QStringLiteral("active");
            item.active = true;
            item.source = {QStringLiteral("config-diff"), {}, {}, {}, {}, {}, {}};
            item.reinstall = {false,
                              QStringLiteral("copy-config"),
                              {QStringLiteral("# Copy ~/.config/omarchy/shell.json after installing plugins")},
                              false,
                              {},
                              {}};
            item.uninstall = {true,
                              QStringLiteral("refresh"),
                              {QStringLiteral("omarchy refresh shell")},
                              false,
                              QStringLiteral("Backs up shell.json, resets Omarchy shell layout/bar/idle settings to stock defaults, and restarts the shell."),
                              {}};
            item.checkInstalled = {QStringLiteral("path_exists"), QStringLiteral("~/.config/omarchy/shell.json"),
                                   !shellSha.isEmpty() ? (QStringLiteral("sha256:") + shellSha)
                                                       : QStringLiteral("file")};
            item.paths = {QStringLiteral("~/.config/omarchy/shell.json")};
            item.backupPaths = {QStringLiteral("~/.config/omarchy/shell.json")};
            if (!activeBarId.isEmpty() && !activeBarId.startsWith(QLatin1String("omarchy.bar")))
                item.warnings.append(QStringLiteral("Modifies active bar host"));
            item.warnings.append(QStringLiteral("Resets bar layout, dock, and idle timeouts to stock defaults"));
            item.configDiff.stockPath = stockShellPath;
            item.configDiff.unifiedDiff = shellDiffStr;
            item.configDiff.sha256 = shellSha;
            const FileTimes ft = statPathTimes(userShellPath);
            item.machineCreatedAt = ft.created;
            item.machineModifiedAt = ft.modified;
            item.machineTimestampSource = ft.source;
            doc.items.append(item);
        }
    }

    if (isInterrupted())
        return snap;

    // -----------------------------------------------------------------------
    // 6. Shell Plugins
    // -----------------------------------------------------------------------
    {
        QHash<QString, QString> stockPluginDirBySuffix;
        const QString stockPluginsRoot = paths.omarchyShareDir + QStringLiteral("/shell/plugins");
        if (QFileInfo(stockPluginsRoot).isDir()) {
            QDirIterator it(stockPluginsRoot, {QStringLiteral("manifest.json")}, QDir::Files,
                            QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QString mf = it.next();
                const QJsonObject mo = QJsonDocument::fromJson(readTextSafe(mf, 32768).toUtf8()).object();
                const QString pid = mo.value(QStringLiteral("id")).toString();
                if (!pid.isEmpty()) {
                    const QString parentDir = QFileInfo(mf).absolutePath();
                    stockPluginDirBySuffix.insert(pid, parentDir);
                    const int dot = pid.indexOf(QLatin1Char('.'));
                    if (dot > 0)
                        stockPluginDirBySuffix.insert(pid.mid(dot + 1), parentDir);
                }
            }
        }

        const QDir pluginsDir(paths.homeDir + QStringLiteral("/.config/omarchy/plugins"));
        const QJsonObject pluginAnn = annotations.value(QStringLiteral("plugins")).toObject();
        QJsonArray rawPlugins;

        if (pluginsDir.exists()) {
            for (const QFileInfo &entry : pluginsDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
                if (isInterrupted())
                    break;
                const QString pid = entry.fileName();
                const QString dirPath = entry.absoluteFilePath();
                const QJsonObject manifest =
                    QJsonDocument::fromJson(readTextSafe(dirPath + QStringLiteral("/manifest.json"), 65536).toUtf8())
                        .object();
                const GitInfo g = inspectGitRepo(dirPath, paths);
                const QJsonObject ann = pluginAnn.value(pid).toObject();

                const QString manifestId = manifest.value(QStringLiteral("id")).toString(pid);
                const bool isActive = snap.activePluginIds.contains(pid) || snap.activePluginIds.contains(manifestId);
                QString suite;
                const PluginSuiteRule *matchedSuite = nullptr;
                for (const PluginSuiteRule &sr : scannerRules.pluginSuites) {
                    if (pid.startsWith(sr.prefix)) {
                        suite = sr.suiteName;
                        matchedSuite = &sr;
                        break;
                    }
                }

                QString clonedFrom =
                    manifest.value(QStringLiteral("omarchy")).toObject().value(QStringLiteral("clonedFrom")).toString();
                QStringList localChanges = g.modifiedFiles;
                if (!g.isGit && pid.contains(QLatin1Char('.'))) {
                    const QString suffix = pid.mid(pid.indexOf(QLatin1Char('.')) + 1);
                    if (stockPluginDirBySuffix.contains(suffix)) {
                        if (clonedFrom.isEmpty())
                            clonedFrom = QStringLiteral("omarchy.") + suffix;
                        const QString stockDir = stockPluginDirBySuffix.value(suffix);
                        QDirIterator uit(dirPath, QDir::Files, QDirIterator::Subdirectories);
                        while (uit.hasNext()) {
                            const QString uf = uit.next();
                            if (uf.contains(QLatin1String(".bak")))
                                continue;
                            const QString rel = QDir(dirPath).relativeFilePath(uf);
                            const QString sf = stockDir + QLatin1Char('/') + rel;
                            if (!QFileInfo::exists(sf))
                                localChanges.append(QStringLiteral("Only in %1: %2").arg(paths.tildePath(dirPath), rel));
                            else if (!filesEqual(sf, uf))
                                localChanges.append(QStringLiteral("Modified: %1").arg(rel));
                        }
                    }
                }

                QString sourceType;
                QStringList defaultCmds;
                QString remoteUrl = g.remote;
                if (!g.remote.isEmpty()) {
                    sourceType = QStringLiteral("git-plugin");
                    defaultCmds = {QStringLiteral("git clone %1 ~/.config/omarchy/plugins/%2").arg(g.remote, pid)};
                } else if (matchedSuite) {
                    sourceType = QStringLiteral("git-plugin-suite");
                    remoteUrl = matchedSuite->remoteUrl;
                    defaultCmds = matchedSuite->reinstallCommands;
                } else if (scannerRules.bundledPlugins.contains(pid)) {
                    sourceType = QStringLiteral("bundled-by-package");
                } else if (!clonedFrom.isEmpty()) {
                    sourceType = QStringLiteral("cloned-stock-plugin");
                    defaultCmds = {QStringLiteral("omarchy plugin clone ") + clonedFrom,
                                   QStringLiteral("# Then copy custom edits from ~/.config/omarchy/plugins/") + pid};
                } else {
                    sourceType = QStringLiteral("local-plugin");
                    defaultCmds = {QStringLiteral("# Copy local plugin directory ~/.config/omarchy/plugins/") + pid};
                }

                const QStringList annCmds = toStringList(ann.value(QStringLiteral("reinstall_commands")));
                const QString tildePath = paths.tildePath(dirPath);
                const bool isBarHost = !activeBarId.isEmpty() && (pid == activeBarId || manifestId == activeBarId);

                snap.installedPlugins.insert(pid,
                                             QVariantMap{
                                                 {QStringLiteral("remote"), remoteUrl},
                                                 {QStringLiteral("commit"), g.commit},
                                                 {QStringLiteral("dirty"), g.dirty},
                                                 {QStringLiteral("active"), isActive},
                                             });

                QJsonObject rpo;
                rpo.insert(QStringLiteral("id"), pid);
                rpo.insert(QStringLiteral("manifest_id"), manifestId);
                rpo.insert(QStringLiteral("active"), isActive);
                rpo.insert(QStringLiteral("git_dirty"), g.dirty);
                rpo.insert(QStringLiteral("cloned_from"), clonedFrom);
                rpo.insert(QStringLiteral("local_changes"), fromStringList(localChanges));
                rawPlugins.append(rpo);

                CustomizationItem item;
                item.id = QStringLiteral("plugin:") + pid;
                item.category = QStringLiteral("plugins");
                item.subcategory = suite.isEmpty() ? sourceType : suite;
                item.name = manifest.value(QStringLiteral("name")).toString(pid);
                item.description = manifest.value(QStringLiteral("description")).toString();
                item.portability = portabilityFromString(
                    ann.value(QStringLiteral("portability")).toString(QStringLiteral("portable")));
                item.manifestStatus = g.dirty ? QStringLiteral("locally_modified")
                                              : (isActive ? QStringLiteral("active") : QStringLiteral("inactive"));
                item.active = isActive;
                item.source = {sourceType, {}, remoteUrl, g.commit,
                               manifest.value(QStringLiteral("version")).toString(), {}, {}};
                item.reinstall = {!remoteUrl.isEmpty(),
                                  !remoteUrl.isEmpty() ? QStringLiteral("git-clone") : QStringLiteral("copy-config"),
                                  annCmds.isEmpty() ? defaultCmds : annCmds,
                                  false,
                                  ann.value(QStringLiteral("notes")).toString(),
                                  {}};

                if (isBarHost) {
                    item.uninstall = {true,
                                      QStringLiteral("command"),
                                      {QStringLiteral("omarchy refresh shell"),
                                       QStringLiteral("omarchy plugin remove %1 --yes").arg(pid)},
                                      false,
                                      QStringLiteral("Restores the stock Omarchy bar first, then removes this active bar-host plugin."),
                                      {}};
                    item.backupPaths = {QStringLiteral("~/.config/omarchy/shell.json"), tildePath};
                } else if (sourceType == QLatin1String("bundled-by-package")) {
                    item.uninstall = {true,
                                      QStringLiteral("disable"),
                                      {QStringLiteral("omarchy plugin disable ") + pid},
                                      false,
                                      QStringLiteral("Disables this package-bundled plugin in omarchy-shell without deleting package files."),
                                      {}};
                    item.backupPaths = {QStringLiteral("~/.config/omarchy/shell.json")};
                } else {
                    const QString clonedNote = !clonedFrom.isEmpty()
                                                   ? QStringLiteral(" Restores stock %1.").arg(clonedFrom)
                                                   : QString();
                    item.uninstall = {true,
                                      QStringLiteral("remove"),
                                      {QStringLiteral("omarchy plugin remove %1 --yes").arg(pid)},
                                      false,
                                      QStringLiteral("Disables (if active) and removes plugin from ~/.config/omarchy/plugins/.")
                                          + clonedNote,
                                      isActive ? QStringList{QStringLiteral("omarchy plugin disable ") + pid}
                                               : QStringList{}};
                    item.backupPaths = isActive ? QStringList{QStringLiteral("~/.config/omarchy/shell.json"), tildePath}
                                                : QStringList{tildePath};
                }

                item.checkInstalled = {QStringLiteral("plugin_active"), pid,
                                       isActive ? QStringLiteral("active") : QStringLiteral("installed")};
                item.paths = {tildePath};
                item.localModifications = localChanges;
                if (isBarHost)
                    item.warnings.append(QStringLiteral("Modifies active bar host"));
                if (g.dirty)
                    item.warnings.append(QStringLiteral("Has local git edits"));
                else if (!localChanges.isEmpty())
                    item.warnings.append(QStringLiteral("Has local modifications vs stock plugin"));
                if (sourceType == QLatin1String("bundled-by-package"))
                    item.warnings.append(QStringLiteral("Bundled by installed package — disable only; drop owning package to uninstall"));
                else if (sourceType == QLatin1String("local-plugin"))
                    item.warnings.append(QStringLiteral("No upstream git remote — keep backup before removing"));
                if (g.isGit) {
                    item.machineCreatedAt = g.machineCreatedAt;
                    item.machineModifiedAt = g.machineModifiedAt;
                    item.machineTimestampSource = g.machineTimestampSource;
                    item.upstreamCommitAt = g.upstreamCommitAt;
                } else {
                    const FileTimes ft = statDirTreeLatest(dirPath);
                    item.machineCreatedAt = ft.created;
                    item.machineModifiedAt = ft.modified;
                    item.machineTimestampSource = ft.source;
                }
                doc.items.append(item);
            }
        }
        rawSections.insert(QStringLiteral("plugins"), rawPlugins);
    }

    if (isInterrupted())
        return snap;

    // -----------------------------------------------------------------------
    // 7. Themes
    // -----------------------------------------------------------------------
    {
        QSet<QString> stockThemes;
        const QDir stockThemesDir(paths.omarchyShareDir + QStringLiteral("/themes"));
        if (stockThemesDir.exists()) {
            for (const QString &name : stockThemesDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
                stockThemes.insert(name);
        }

        const QDir userThemesDir(paths.homeDir + QStringLiteral("/.config/omarchy/themes"));
        const QString activeSlug = slugify(themeName);
        QJsonArray rawThemes;

        if (userThemesDir.exists()) {
            for (const QFileInfo &entry : userThemesDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
                if (isInterrupted())
                    break;
                const QString slug = entry.fileName();
                const QString dirPath = entry.absoluteFilePath();
                const GitInfo g = inspectGitRepo(dirPath, paths);
                const bool isOverlay = stockThemes.contains(slug);
                const bool isActive = (!activeSlug.isEmpty() && slug == activeSlug)
                                   || (QString(slug).replace(QLatin1Char('-'), QLatin1Char(' '))
                                       == themeName.toLower());
                QString editionReinstallCmd;
                if (g.remote.isEmpty()) {
                    for (const ThemeEditionRule &tr : scannerRules.themeEditions) {
                        if (slug.startsWith(tr.prefix)) {
                            editionReinstallCmd = tr.reinstallCommand;
                            break;
                        }
                    }
                }
                const bool isThemeEdition = !editionReinstallCmd.isEmpty();

                QString sourceType;
                QStringList reinstCmds;
                if (!g.remote.isEmpty()) {
                    sourceType = QStringLiteral("git-theme");
                    reinstCmds = {QStringLiteral("omarchy theme install ") + g.remote};
                } else if (isThemeEdition) {
                    sourceType = QStringLiteral("theme-edition");
                    reinstCmds = {editionReinstallCmd};
                } else if (isOverlay) {
                    sourceType = QStringLiteral("stock-theme-overlay");
                    reinstCmds = {QStringLiteral("# Copy overlay files into ~/.config/omarchy/themes/") + slug};
                } else {
                    sourceType = QStringLiteral("local-theme");
                    reinstCmds = {QStringLiteral("# Copy local theme directory ~/.config/omarchy/themes/") + slug};
                }

                snap.installedThemes.insert(slug,
                                            QVariantMap{
                                                {QStringLiteral("remote"), g.remote},
                                                {QStringLiteral("commit"), g.commit},
                                                {QStringLiteral("dirty"), g.dirty},
                                                {QStringLiteral("active"), isActive},
                                                {QStringLiteral("overlay"), isOverlay},
                                            });

                QJsonObject rto;
                rto.insert(QStringLiteral("slug"), slug);
                rto.insert(QStringLiteral("active"), isActive);
                rto.insert(QStringLiteral("overlay_of_stock"), isOverlay);
                rto.insert(QStringLiteral("git_dirty"), g.dirty);
                rawThemes.append(rto);

                const QString tildePath = paths.tildePath(dirPath);
                CustomizationItem item;
                item.id = QStringLiteral("theme:") + slug;
                item.category = QStringLiteral("themes");
                item.subcategory = sourceType;
                item.name = slug;
                item.description = isActive
                                       ? QStringLiteral("Active custom theme.")
                                       : (isOverlay ? QStringLiteral("Overlay on stock theme.")
                                                    : QStringLiteral("Installed custom Omarchy theme."));
                item.portability = Portability::Portable;
                item.manifestStatus = isActive ? QStringLiteral("active") : QStringLiteral("installed");
                item.active = isActive;
                item.source = {sourceType, {}, g.remote, g.commit, {}, {}, {}};
                item.reinstall = {!g.remote.isEmpty() || isThemeEdition,
                                  !g.remote.isEmpty() ? QStringLiteral("command") : QStringLiteral("copy-config"),
                                  reinstCmds,
                                  false,
                                  {},
                                  {}};
                if (isActive) {
                    item.uninstall = {true,
                                      QStringLiteral("remove"),
                                      {QStringLiteral("omarchy theme set tokyo-night"),
                                       QStringLiteral("omarchy theme remove ") + slug},
                                      false,
                                      QStringLiteral("Switches active theme to stock Tokyo Night first, then removes this theme directory."),
                                      {}};
                } else if (isOverlay) {
                    item.uninstall = {true,
                                      QStringLiteral("remove"),
                                      {QStringLiteral("omarchy theme remove ") + slug},
                                      false,
                                      QStringLiteral("Removes user overlay directory so the shipped stock Omarchy theme takes effect."),
                                      {}};
                } else {
                    item.uninstall = {true,
                                      QStringLiteral("remove"),
                                      {QStringLiteral("omarchy theme remove ") + slug},
                                      false,
                                      QStringLiteral("Removes custom theme directory from ~/.config/omarchy/themes/."),
                                      {}};
                }
                item.checkInstalled = {QStringLiteral("theme_installed"), slug,
                                       isActive ? QStringLiteral("active") : QStringLiteral("installed")};
                item.paths = {tildePath};
                item.backupPaths = {tildePath};
                if (isActive)
                    item.warnings.append(QStringLiteral("Active theme — switches back to Tokyo Night before removal"));
                if (g.dirty)
                    item.warnings.append(QStringLiteral("Has local git edits"));
                if (sourceType == QLatin1String("local-theme") || sourceType == QLatin1String("stock-theme-overlay"))
                    item.warnings.append(QStringLiteral("No upstream git remote — keep backup before removing"));
                if (g.isGit) {
                    item.machineCreatedAt = g.machineCreatedAt;
                    item.machineModifiedAt = g.machineModifiedAt;
                    item.machineTimestampSource = g.machineTimestampSource;
                    item.upstreamCommitAt = g.upstreamCommitAt;
                } else {
                    const FileTimes ft = statDirTreeLatest(dirPath);
                    item.machineCreatedAt = ft.created;
                    item.machineModifiedAt = ft.modified;
                    item.machineTimestampSource = ft.source;
                }
                doc.items.append(item);
            }
        }
        rawSections.insert(QStringLiteral("themes"), rawThemes);
    }

    if (isInterrupted())
        return snap;

    // -----------------------------------------------------------------------
    // 8. Custom Hooks & Omarchy Extras
    // -----------------------------------------------------------------------
    {
        const QString omarchyCfgBase = paths.homeDir + QStringLiteral("/.config/omarchy");
        const QString hooksDirPath = omarchyCfgBase + QStringLiteral("/hooks");
        if (QFileInfo(hooksDirPath).isDir()) {
            QStringList hookFiles;
            QDirIterator it(hooksDirPath, QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext())
                hookFiles.append(it.next());
            hookFiles.sort();

            for (const QString &hf : hookFiles) {
                const QFileInfo fi(hf);
                const QString fname = fi.fileName();
                if (fname.endsWith(QLatin1String(".sample")) || fname.contains(QLatin1String(".bak")))
                    continue;
                const QString rel = QDir(hooksDirPath).relativeFilePath(hf);
                if (stockHooks().contains(rel))
                    continue;

                const QString txt = readTextSafe(hf, 16384);
                QString summary;
                if (txt.contains(QLatin1String("/usr/bin/hyprchroma"))) {
                    summary = QStringLiteral("Runs `hyprchroma --force --quiet` to sync active Omarchy theme/font to GTK, Qt, browsers & web apps.");
                } else {
                    const QStringList lines = txt.split(QLatin1Char('\n'));
                    for (int i = 1; i < lines.size() && i < 10; ++i) {
                        const QString s = lines.at(i).trimmed();
                        if (s.startsWith(QLatin1Char('#')) && s.size() > 2) {
                            QString cleaned = s;
                            while (cleaned.startsWith(QLatin1Char('#')))
                                cleaned.remove(0, 1);
                            summary = cleaned.trimmed();
                            if (!summary.isEmpty())
                                break;
                        }
                    }
                }
                if (summary.isEmpty())
                    summary = QStringLiteral("Custom Omarchy hook script");

                const QString tildePath = paths.tildePath(hf);
                const QString hookType = rel.section(QLatin1Char('.'), 0, 0);
                CustomizationItem item;
                item.id = QStringLiteral("hook:") + rel;
                item.category = QStringLiteral("hooks");
                item.subcategory = rel.section(QLatin1Char('/'), 0, 0);
                item.name = rel;
                item.description = summary;
                item.portability = Portability::Portable;
                item.manifestStatus = QStringLiteral("active");
                item.active = true;
                item.source = {QStringLiteral("omarchy-hook"), {}, {}, {}, {}, {}, {}};
                item.reinstall = {false,
                                  QStringLiteral("copy-config"),
                                  {QStringLiteral("omarchy hook install %1 %2").arg(hookType, tildePath)},
                                  false,
                                  {},
                                  {}};
                item.uninstall = {true,
                                  QStringLiteral("remove"),
                                  {QStringLiteral("rm -f ") + shellPathTilde(tildePath)},
                                  false,
                                  QStringLiteral("Removes custom Omarchy hook script after backing it up."),
                                  {}};
                item.checkInstalled = {QStringLiteral("path_exists"), tildePath, QStringLiteral("file")};
                item.paths = {tildePath};
                item.backupPaths = {tildePath};
                const FileTimes ft = statPathTimes(hf);
                item.machineCreatedAt = ft.created;
                item.machineModifiedAt = ft.modified;
                item.machineTimestampSource = ft.source;
                doc.items.append(item);
            }
        }

        // Menu extensions & branding metadata in rawSections
        QJsonObject extrasObj;
        const QString menuFile = omarchyCfgBase + QStringLiteral("/extensions/omarchy-menu.jsonc");
        if (QFileInfo::exists(menuFile)) {
            const QString rawMenu = readTextSafe(menuFile, 65536);
            QStringList stripped;
            for (const QString &l : rawMenu.split(QLatin1Char('\n'))) {
                if (!l.trimmed().startsWith(QLatin1String("//")))
                    stripped.append(l);
            }
            const QJsonDocument mdoc = QJsonDocument::fromJson(stripped.join(QLatin1Char('\n')).toUtf8());
            if (mdoc.isObject())
                extrasObj.insert(QStringLiteral("menu_extensions"), mdoc.object());
        }
        rawSections.insert(QStringLiteral("omarchy_extras"), extrasObj);
    }

    if (isInterrupted())
        return snap;

    // -----------------------------------------------------------------------
    // 9. Config Diffs vs /usr/share/omarchy/config & default/bashrc
    // -----------------------------------------------------------------------
    {
        const QString stockCfgRoot = paths.omarchyShareDir + QStringLiteral("/config");
        QStringList areas = {
            QStringLiteral("hypr"), QStringLiteral("uwsm"), QStringLiteral("ghostty"), QStringLiteral("foot"),
            QStringLiteral("alacritty"), QStringLiteral("kitty"), QStringLiteral("git"),
            QStringLiteral("xdg-desktop-portal"), QStringLiteral("gtk-3.0"), QStringLiteral("gtk-4.0"),
            QStringLiteral("tmux"), QStringLiteral("btop"), QStringLiteral("lazygit"), QStringLiteral("fastfetch"),
            QStringLiteral("fcitx5"),
        };
        for (const QString &extraArea : scannerRules.extraConfigAreas) {
            if (!areas.contains(extraArea))
                areas.append(extraArea);
        }

        auto emitConfigItem = [&](const QString &area, const QString &rel, const QString &tildePath,
                                  const QString &stockPath, bool isModified, const QString &sha,
                                  const QString &unifiedDiff, const QString &content, const QString &summary) {
            const bool isDir = tildePath.endsWith(QLatin1Char('/'));
            CustomizationItem item;
            item.id = QStringLiteral("config:%1/%2").arg(area, rel);
            item.category = QStringLiteral("configs");
            item.subcategory = area;
            item.name = QStringLiteral("%1: %2").arg(area, rel);
            item.description = !summary.isEmpty()
                                   ? summary
                                   : QStringLiteral("%1 relative to stock Omarchy.")
                                         .arg(isModified ? QStringLiteral("modified") : QStringLiteral("user_added"));
            item.portability = Portability::Portable;
            item.manifestStatus = isModified ? QStringLiteral("locally_modified") : QStringLiteral("active");
            item.active = true;
            item.source = {QStringLiteral("config-diff"), {}, {}, {}, {}, {}, {}};
            item.reinstall = {false,
                              QStringLiteral("copy-config"),
                              {QStringLiteral("# Sync ") + tildePath},
                              false,
                              {},
                              {}};

            if (isModified) {
                QString cfgRel;
                if (!stockPath.isEmpty() && stockPath.startsWith(stockCfgRoot + QLatin1Char('/')))
                    cfgRel = stockPath.mid(stockCfgRoot.size() + 1);
                if (!cfgRel.isEmpty()) {
                    item.uninstall = {true,
                                      QStringLiteral("refresh"),
                                      {QStringLiteral("omarchy refresh config ") + cfgRel},
                                      false,
                                      QStringLiteral("Backs up %1 and restores stock %2.").arg(tildePath, cfgRel),
                                      {}};
                } else if (!stockPath.isEmpty()) {
                    item.uninstall = {true,
                                      QStringLiteral("refresh"),
                                      {QStringLiteral("cp -f %1 %2").arg(shellPathTilde(stockPath), shellPathTilde(tildePath))},
                                      false,
                                      QStringLiteral("Restores stock %1 from %2 after backing up your customized file.")
                                          .arg(tildePath, stockPath),
                                      {}};
                }
                item.checkInstalled = {QStringLiteral("path_exists"), tildePath,
                                       !sha.isEmpty() ? (QStringLiteral("sha256:") + sha) : QStringLiteral("file")};
            } else if (isDir) {
                QString trimmed = tildePath;
                while (trimmed.endsWith(QLatin1Char('/')))
                    trimmed.chop(1);
                item.uninstall = {true,
                                  QStringLiteral("remove"),
                                  {QStringLiteral("rm -rf ") + shellPathTilde(trimmed)},
                                  false,
                                  QStringLiteral("Removes user-added config directory %1 after backing it up.").arg(tildePath),
                                  {}};
                item.checkInstalled = {QStringLiteral("path_exists"), tildePath, QStringLiteral("directory")};
            } else {
                item.uninstall = {true,
                                  QStringLiteral("remove"),
                                  {QStringLiteral("rm -f ") + shellPathTilde(tildePath)},
                                  false,
                                  QStringLiteral("Removes user-added config file %1 after backing it up.").arg(tildePath),
                                  {}};
                item.checkInstalled = {QStringLiteral("path_exists"), tildePath,
                                       !sha.isEmpty() ? (QStringLiteral("sha256:") + sha) : QStringLiteral("file")};
            }

            item.paths = {tildePath};
            item.backupPaths = {tildePath};
            if (area == QLatin1String("hypr"))
                item.warnings.append(QStringLiteral("Modifies Hyprland session config — review before reverting or removing"));
            else if (area == QLatin1String("xdg-desktop-portal"))
                item.warnings.append(QStringLiteral("Changes XDG desktop portal file-chooser routing"));
            if (rel.endsWith(QLatin1String("hyprchroma.css")))
                item.warnings.append(QStringLiteral("Auto-generated by hyprchroma — will be recreated while hyprchromad/hooks remain active"));

            item.configDiff.stockPath = stockPath;
            item.configDiff.unifiedDiff = unifiedDiff;
            item.configDiff.sha256 = sha;
            item.configDiff.content = content;
            const QString expandedCfg = paths.expandHome(tildePath);
            const FileTimes ft = isDir ? statDirTreeLatest(expandedCfg) : statPathTimes(expandedCfg);
            item.machineCreatedAt = ft.created;
            item.machineModifiedAt = ft.modified;
            item.machineTimestampSource = ft.source;
            doc.items.append(item);
        };

        for (const QString &area : areas) {
            if (isInterrupted())
                break;
            const QString sdir = stockCfgRoot + QLatin1Char('/') + area;
            const QString udir = paths.homeDir + QStringLiteral("/.config/") + area;
            if (!QFileInfo(udir).isDir())
                continue;

            QSet<QString> stockFiles;
            if (QFileInfo(sdir).isDir()) {
                QDirIterator sit(sdir, QDir::Files, QDirIterator::Subdirectories);
                while (sit.hasNext())
                    stockFiles.insert(QDir(sdir).relativeFilePath(sit.next()));
            }

            QSet<QString> userFiles;
            QDirIterator uit(udir, QDir::Files, QDirIterator::Subdirectories);
            while (uit.hasNext()) {
                const QString uf = uit.next();
                const QString rel = QDir(udir).relativeFilePath(uf);
                if (rel.contains(QLatin1String(".git/")) || rel == QLatin1String(".git"))
                    continue;
                const QString fname = QFileInfo(uf).fileName();
                if (fname.contains(QLatin1String(".bak")) || fname.endsWith(QLatin1String(".orig"))
                    || fname.contains(QLatin1String(".before-"))) {
                    continue;
                }
                userFiles.insert(rel);
            }

            QStringList allRels = (stockFiles | userFiles).values();
            allRels.sort();

            QStringList ghosttyPresets;
            QStringList ghosttyShaders;

            for (const QString &rel : allRels) {
                const QString sp = sdir + QLatin1Char('/') + rel;
                const QString up = udir + QLatin1Char('/') + rel;
                const QFileInfo sfi(sp);
                const QFileInfo ufi(up);
                if (!ufi.isFile())
                    continue;

                if (sfi.isFile()) {
                    if (filesEqual(sp, up))
                        continue;
                    const QString stxt = readTextSafe(sp);
                    const QString utxt = readTextSafe(up);
                    const QStringList dlines =
                        computeUnifiedDiffLines(splitLines(stxt), splitLines(utxt), sp, paths.tildePath(up));
                    if (!diffHasActiveChanges(dlines, ufi.suffix()))
                        continue;
                    constexpr int maxLines = 120;
                    QString diffStr;
                    if (dlines.size() > maxLines) {
                        diffStr = redactSecrets(dlines.mid(0, maxLines).join(QLatin1Char('\n')))
                                + QStringLiteral("\n... (%1 more lines truncated)").arg(dlines.size() - maxLines);
                    } else {
                        diffStr = redactSecrets(dlines.join(QLatin1Char('\n')));
                    }
                    emitConfigItem(area, rel, paths.tildePath(up), sp, true, sha256File(up), diffStr, {}, {});
                } else {
                    if (rel == QLatin1String("themes/current.theme") || rel == QLatin1String("conf/cached_layouts")
                        || rel == QLatin1String("profile")) {
                        continue;
                    }
                    if (area == QLatin1String("ghostty")) {
                        if (rel.startsWith(QLatin1String("cursor-effects/"))) {
                            if (!rel.endsWith(QLatin1String(".json")))
                                ghosttyPresets.append(QFileInfo(rel).completeBaseName());
                            continue;
                        }
                        if (rel.startsWith(QLatin1String("shaders/"))) {
                            ghosttyShaders.append(QFileInfo(rel).fileName());
                            continue;
                        }
                    }

                    QString summary;
                    QString content;
                    if (ufi.fileName() == QLatin1String("hyprchroma.css")) {
                        summary = QStringLiteral("Auto-generated by `hyprchroma` to apply the active Omarchy theme palette to GTK.");
                    } else if (ufi.size() < 4096) {
                        const QString ext = ufi.suffix().toLower();
                        if (ext.isEmpty() || ext == QLatin1String("lua") || ext == QLatin1String("conf")
                            || ext == QLatin1String("ini") || ext == QLatin1String("toml")
                            || ext == QLatin1String("sh") || ext == QLatin1String("json")
                            || ext == QLatin1String("css")) {
                            content = redactSecrets(readTextSafe(up, 4096));
                        }
                    }
                    emitConfigItem(area, rel, paths.tildePath(up), {}, false, sha256File(up), {}, content, summary);
                }
            }

            if (area == QLatin1String("ghostty")) {
                if (!ghosttyPresets.isEmpty()) {
                    ghosttyPresets.sort();
                    emitConfigItem(area, QStringLiteral("cursor-effects/*"),
                                   QStringLiteral("~/.config/ghostty/cursor-effects/"), {}, false, {}, {}, {},
                                   QStringLiteral("%1 Ghostty cursor-fx presets: %2")
                                       .arg(ghosttyPresets.size())
                                       .arg(ghosttyPresets.join(QStringLiteral(", "))));
                }
                if (!ghosttyShaders.isEmpty()) {
                    emitConfigItem(area, QStringLiteral("shaders/*"), QStringLiteral("~/.config/ghostty/shaders/"), {},
                                   false, {}, {}, {},
                                   QStringLiteral("%1 GLSL cursor shaders installed by ghostty-cursor-fx")
                                       .arg(ghosttyShaders.size()));
                }
            }
        }

        // Single-file stock diffs (~/.bashrc, ~/.config/starship.toml)
        const QList<std::tuple<QString, QString, QString>> singleFiles = {
            {QStringLiteral("bashrc"), paths.omarchyShareDir + QStringLiteral("/default/bashrc"),
             paths.homeDir + QStringLiteral("/.bashrc")},
            {QStringLiteral("starship"), paths.omarchyShareDir + QStringLiteral("/config/starship.toml"),
             paths.homeDir + QStringLiteral("/.config/starship.toml")},
        };
        for (const auto &[label, sp, up] : singleFiles) {
            if (QFileInfo(sp).isFile() && QFileInfo(up).isFile() && !filesEqual(sp, up)) {
                const QStringList dlines = computeUnifiedDiffLines(splitLines(readTextSafe(sp)),
                                                                   splitLines(readTextSafe(up)), sp, paths.tildePath(up));
                if (!dlines.isEmpty()) {
                    emitConfigItem(label, QFileInfo(up).fileName(), paths.tildePath(up), sp, true, sha256File(up),
                                   redactSecrets(dlines.join(QLatin1Char('\n'))), {}, {});
                }
            }
        }
    }

    if (isInterrupted())
        return snap;

    // -----------------------------------------------------------------------
    // 10. Web Apps & Desktop Launchers
    // -----------------------------------------------------------------------
    {
        QSet<QString> stockApps;
        const QDir stockAppsDir(paths.omarchyShareDir + QStringLiteral("/applications"));
        if (stockAppsDir.exists()) {
            for (const QString &name : stockAppsDir.entryList(QDir::Files))
                stockApps.insert(name);
        }

        static const QSet<QString> ignoredDesktop = {
            QStringLiteral("omarchy-browser.desktop"), QStringLiteral("omarchy-launch-editor.desktop"),
            QStringLiteral("omarchy-terminal.desktop"), QStringLiteral("foot.desktop"),
            QStringLiteral("Game Vibes.desktop"),
        };

        const QDir userAppsDir(paths.homeDir + QStringLiteral("/.local/share/applications"));
        if (userAppsDir.exists()) {
            for (const QFileInfo &fi : userAppsDir.entryInfoList({QStringLiteral("*.desktop")}, QDir::Files, QDir::Name)) {
                const QString fname = fi.fileName();
                if (stockApps.contains(fname) || fname.startsWith(QLatin1String("omarchy-agent-"))
                    || ignoredDesktop.contains(fname)) {
                    continue;
                }
                const QString txt = readTextSafe(fi.absoluteFilePath(), 16384);
                QString name, execCmd, comment, iconName;
                for (const QString &l : txt.split(QLatin1Char('\n'))) {
                    if (l.startsWith(QLatin1String("Name=")) && name.isEmpty())
                        name = l.mid(5).trimmed();
                    else if (l.startsWith(QLatin1String("Exec=")) && execCmd.isEmpty())
                        execCmd = l.mid(5).trimmed();
                    else if (l.startsWith(QLatin1String("Comment=")) && comment.isEmpty())
                        comment = l.mid(8).trimmed();
                    else if (l.startsWith(QLatin1String("Icon=")) && iconName.isEmpty())
                        iconName = l.mid(5).trimmed();
                }

                const QString kind = execCmd.contains(QLatin1String("omarchy-launch-webapp"))
                                         ? QStringLiteral("webapp")
                                         : QStringLiteral("desktop-launcher");
                QString webappUrl;
                if (kind == QLatin1String("webapp")) {
                    static const QRegularExpression urlRe(QStringLiteral(R"((https?://[^\s"']+))"));
                    const auto um = urlRe.match(execCmd);
                    if (um.hasMatch())
                        webappUrl = um.captured(1);
                }

                const QJsonObject webappAnn = annotations.value(QStringLiteral("webapps")).toObject().value(fname).toObject();
                const Portability port = portabilityFromString(
                    webappAnn.value(QStringLiteral("portability")).toString(QStringLiteral("portable")));
                const QString tildePath = paths.tildePath(fi.absoluteFilePath());
                const QString appName = name.isEmpty() ? fi.completeBaseName() : name;

                CustomizationItem item;
                item.id = QStringLiteral("desktop:") + fname;
                item.category = QStringLiteral("webapps");
                item.subcategory = kind;
                item.name = appName;
                item.description = comment.isEmpty() ? execCmd : comment;
                item.portability = port;
                item.manifestStatus = QStringLiteral("active");
                item.active = true;
                item.source = {kind, {}, webappUrl, {}, {}, {}, {}};
                if (kind == QLatin1String("webapp") && !webappUrl.isEmpty() && !iconName.isEmpty()) {
                    item.details.insert(QStringLiteral("url"), webappUrl);
                    item.details.insert(QStringLiteral("icon"), iconName);
                    item.reinstall = {true,
                                      QStringLiteral("command"),
                                      {QStringLiteral("omarchy webapp install %1 %2 %3")
                                           .arg(shellPathTilde(appName), shellPathTilde(webappUrl), shellPathTilde(iconName))},
                                      false,
                                      {},
                                      {}};
                } else {
                    if (!webappUrl.isEmpty())
                        item.details.insert(QStringLiteral("url"), webappUrl);
                    if (!iconName.isEmpty())
                        item.details.insert(QStringLiteral("icon"), iconName);
                    item.reinstall = {false,
                                      QStringLiteral("copy-config"),
                                      {QStringLiteral("# Copy ") + tildePath},
                                      false,
                                      {},
                                      {}};
                }
                item.uninstall = {true,
                                  QStringLiteral("remove"),
                                  {QStringLiteral("rm -f ") + shellPathTilde(tildePath)},
                                  false,
                                  QStringLiteral("Removes user .desktop launcher / web app entry after backing it up."),
                                  {}};
                item.checkInstalled = {QStringLiteral("path_exists"), tildePath, QStringLiteral("file")};
                item.paths = {tildePath};
                item.backupPaths = {tildePath};
                const FileTimes ft = statPathTimes(fi.absoluteFilePath());
                item.machineCreatedAt = ft.created;
                item.machineModifiedAt = ft.modified;
                item.machineTimestampSource = ft.source;
                doc.items.append(item);
            }
        }
    }

    if (isInterrupted())
        return snap;

    // -----------------------------------------------------------------------
    // 11. Local Binaries & Helper Scripts
    // -----------------------------------------------------------------------
    {
        const QJsonObject binAnn = annotations.value(QStringLiteral("binaries")).toObject();

        QSet<QString> sysBinOwned;
        const QDir sysBinDir(usrLocalBinPath);
        const QFileInfoList sysBinEntries =
            sysBinDir.exists() ? sysBinDir.entryInfoList(QDir::Files | QDir::System | QDir::NoDotAndDotDot, QDir::Name)
                               : QFileInfoList{};
        if (!sysBinEntries.isEmpty()) {
            QStringList sysBinPaths;
            sysBinPaths.reserve(sysBinEntries.size());
            for (const QFileInfo &fi : sysBinEntries)
                sysBinPaths.append(fi.absoluteFilePath());
            sysBinOwned = batchPacmanOwned(sysBinPaths, paths);
        }

        auto inspectBin = [&](const QFileInfo &fi, const QString &scope, const QString &canonicalPath) {
            if (!fi.isFile() && !fi.isSymLink())
                return;
            const QString fname = fi.fileName();
            if (fname.contains(QLatin1String(".bak")) || fname.startsWith(QLatin1Char('.'))
                || fname == QLatin1String("__pycache__")) {
                return;
            }
            if (scope == QLatin1String("/usr/local/bin")) {
                if (isOwnedInBatch(fi.absoluteFilePath(), sysBinOwned))
                    return;
            }
            const QString symTarget = fi.isSymLink() ? fi.canonicalFilePath() : QString();
            if (fi.isSymLink()) {
                if (symTarget.contains(QLatin1String("/.local/share/uv/")))
                    return;
                if (symTarget == QStringLiteral("/usr/bin/") + fname)
                    return;
            }

            QString repoRemote;
            if (fi.isSymLink() && !symTarget.isEmpty()) {
                QDir cur = QFileInfo(symTarget).dir();
                for (int depth = 0; depth < 5; ++depth) {
                    if (QFileInfo::exists(cur.filePath(QStringLiteral(".git")))) {
                        repoRemote = runCommand(paths.gitBin,
                                                {QStringLiteral("-C"), cur.absolutePath(), QStringLiteral("remote"),
                                                 QStringLiteral("get-url"), QStringLiteral("origin")},
                                                paths, 4000)
                                         .stdoutText;
                        break;
                    }
                    if (!cur.cdUp())
                        break;
                }
            }

            const QJsonObject ann = binAnn.value(fname).toObject();
            const QString srcType = ann.value(QStringLiteral("source_type"))
                                        .toString(!repoRemote.isEmpty() ? QStringLiteral("git-repo")
                                                                        : QStringLiteral("local-script"));
            const QString srcUrl = ann.value(QStringLiteral("source_url")).toString(repoRemote);
            const QStringList annCmds = toStringList(ann.value(QStringLiteral("reinstall_commands")));
            const QStringList reinstCmds = !annCmds.isEmpty()
                                               ? annCmds
                                               : (!srcUrl.isEmpty() ? QStringList{QStringLiteral("# From ") + srcUrl}
                                                                    : QStringList{QStringLiteral("# Copy ") + canonicalPath});
            bool reinstElev = (scope == QLatin1String("/usr/local/bin"));
            for (const QString &c : reinstCmds) {
                if (c.contains(QLatin1String("omarchy pkg ")) || c.contains(QLatin1String("sudo "))
                    || c.contains(QLatin1String("pkexec "))) {
                    reinstElev = true;
                }
            }

            CustomizationItem item;
            item.id = QStringLiteral("binary:") + fname;
            item.category = QStringLiteral("binaries");
            item.subcategory = scope;
            item.name = ann.value(QStringLiteral("name")).toString(fname);
            item.description = ann.value(QStringLiteral("description"))
                                   .toString(QStringLiteral("Custom local executable in %1").arg(scope));
            item.portability = portabilityFromString(
                ann.value(QStringLiteral("portability"))
                    .toString(scope == QLatin1String("/usr/local/bin") ? QStringLiteral("personal")
                                                                       : QStringLiteral("portable")));
            item.manifestStatus = QStringLiteral("installed");
            item.active = true;
            item.source = {srcType, {}, srcUrl, {}, {}, {}, {}};
            item.reinstall = {!annCmds.isEmpty() || !srcUrl.isEmpty(),
                              !annCmds.isEmpty() ? QStringLiteral("command")
                                                 : (!srcUrl.isEmpty() ? QStringLiteral("git-clone")
                                                                      : QStringLiteral("copy-config")),
                              reinstCmds,
                              reinstElev,
                              {},
                              {}};

            if (scope == QLatin1String("/usr/local/bin") && srcType == QLatin1String("external-installer")) {
                item.uninstall = {false,
                                  QStringLiteral("manual"),
                                  {QStringLiteral("# Managed by external installer (%1); remove via vendor uninstaller")
                                       .arg(!symTarget.isEmpty() ? paths.tildePath(symTarget) : canonicalPath)},
                                  true,
                                  QStringLiteral("System-level symlink managed by an external /opt installer."),
                                  {}};
                item.warnings = {QStringLiteral("Requires administrator privileges"),
                                 QStringLiteral("Managed by external installer — remove via vendor uninstaller")};
            } else if (scope == QLatin1String("/usr/local/bin")) {
                item.uninstall = {true,
                                  QStringLiteral("remove"),
                                  {QStringLiteral("pkexec rm -f ") + shellPathTilde(canonicalPath)},
                                  true,
                                  QStringLiteral("Removes local executable from /usr/local/bin (requires administrator privileges)."),
                                  {}};
                item.backupPaths = {canonicalPath};
                item.warnings = {QStringLiteral("Requires administrator privileges")};
            } else {
                item.uninstall = {true,
                                  QStringLiteral("remove"),
                                  {QStringLiteral("rm -f ") + shellPathTilde(canonicalPath)},
                                  false,
                                  QStringLiteral("Removes local binary/script after backing it up."),
                                  {}};
                item.backupPaths = {canonicalPath};
                if (reinstElev)
                    item.warnings.append(QStringLiteral("Requires administrator privileges"));
            }

            if (srcType == QLatin1String("local-script") && srcUrl.isEmpty())
                item.warnings.append(QStringLiteral("Local script without upstream URL — keep backup before removing"));
            if (fname == QLatin1String("omarchy-system-report"))
                item.warnings.append(QStringLiteral("Removing omarchy-system-report stops automatic report updates"));

            item.checkInstalled = {QStringLiteral("path_exists"), canonicalPath, QStringLiteral("file")};
            item.paths = {canonicalPath};
            const FileTimes ft = statPathTimes(fi.absoluteFilePath(), false);
            item.machineCreatedAt = ft.created;
            item.machineModifiedAt = ft.modified;
            item.machineTimestampSource = ft.source;
            doc.items.append(item);
        };

        const QDir localBinDir(paths.homeDir + QStringLiteral("/.local/bin"));
        if (localBinDir.exists()) {
            for (const QFileInfo &fi : localBinDir.entryInfoList(QDir::Files | QDir::System | QDir::NoDotAndDotDot, QDir::Name))
                inspectBin(fi, QStringLiteral("~/.local/bin"), paths.tildePath(fi.absoluteFilePath()));
        }

        for (const QFileInfo &fi : sysBinEntries)
            inspectBin(fi, QStringLiteral("/usr/local/bin"), QStringLiteral("/usr/local/bin/") + fi.fileName());

        for (const HelperScriptRule &hr : scannerRules.helperScripts) {
            const QString hpath = hr.path.startsWith(QLatin1String("~/"))
                                      ? paths.expandHome(hr.path)
                                      : (QDir::isAbsolutePath(hr.path) ? hr.path : (paths.homeDir + QLatin1Char('/') + hr.path));
            const QFileInfo fi(hpath);
            if (!fi.isFile())
                continue;
            const QString tildePath = paths.tildePath(hpath);
            CustomizationItem item;
            item.id = QStringLiteral("binary:") + fi.fileName();
            item.category = QStringLiteral("binaries");
            item.subcategory = QStringLiteral("helper-script");
            item.name = fi.fileName();
            item.description = hr.description;
            item.portability = hr.portability;
            item.manifestStatus = QStringLiteral("installed");
            item.active = true;
            item.source = {QStringLiteral("local-script"), {}, {}, {}, {}, {}, {}};
            item.reinstall = {false, QStringLiteral("copy-config"), {QStringLiteral("# Copy ") + tildePath}, false, {}, {}};
            item.uninstall = {true,
                              QStringLiteral("remove"),
                              {QStringLiteral("rm -f ") + shellPathTilde(tildePath)},
                              false,
                              QStringLiteral("Removes local binary/script after backing it up."),
                              {}};
            item.checkInstalled = {QStringLiteral("path_exists"), tildePath, QStringLiteral("file")};
            item.paths = {tildePath};
            item.backupPaths = {tildePath};
            item.warnings = {QStringLiteral("Local script without upstream URL — keep backup before removing")};
            const FileTimes ft = statPathTimes(hpath);
            item.machineCreatedAt = ft.created;
            item.machineModifiedAt = ft.modified;
            item.machineTimestampSource = ft.source;
            doc.items.append(item);
        }
    }

    if (isInterrupted())
        return snap;

    // -----------------------------------------------------------------------
    // 11b. User Fonts (~/.local/share/fonts)
    // -----------------------------------------------------------------------
    {
        const QDir fontsDir(paths.homeDir + QStringLiteral("/.local/share/fonts"));
        if (fontsDir.exists()) {
            static const QSet<QString> kFontExts = {
                QStringLiteral("ttf"), QStringLiteral("otf"), QStringLiteral("ttc"),
                QStringLiteral("woff"), QStringLiteral("woff2"), QStringLiteral("pcf"),
                QStringLiteral("bdf"), QStringLiteral("pfb"),
            };
            auto isFontFile = [&](const QFileInfo &fi) {
                return fi.isFile() && kFontExts.contains(fi.suffix().toLower());
            };

            // Group by top-level subdirectory first
            for (const QFileInfo &sub : fontsDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
                int fontCount = 0;
                QDirIterator it(sub.absoluteFilePath(), QDir::Files, QDirIterator::Subdirectories);
                while (it.hasNext()) {
                    if (isFontFile(QFileInfo(it.next())))
                        ++fontCount;
                }
                if (fontCount == 0)
                    continue;
                const QString slug = slugify(sub.fileName());
                if (slug.isEmpty())
                    continue;
                const QString tildePath = paths.tildePath(sub.absoluteFilePath());
                CustomizationItem item;
                item.id = QStringLiteral("font:") + slug;
                item.category = QStringLiteral("fonts");
                item.subcategory = QStringLiteral("user-font");
                item.name = sub.fileName();
                item.description = QStringLiteral("Custom user font collection (%1 file(s)) in %2")
                                       .arg(fontCount)
                                       .arg(tildePath);
                item.portability = Portability::Portable;
                item.manifestStatus = QStringLiteral("installed");
                item.active = true;
                item.source = {QStringLiteral("user-font"), {}, {}, {}, {}, {}, {}};
                item.reinstall = {false,
                                  QStringLiteral("copy-config"),
                                  {QStringLiteral("# Copy %1 and run fc-cache -f").arg(tildePath)},
                                  false,
                                  {},
                                  {}};
                item.uninstall = {true,
                                  QStringLiteral("remove"),
                                  {QStringLiteral("rm -rf ") + shellPathTilde(tildePath),
                                   QStringLiteral("fc-cache -f")},
                                  false,
                                  QStringLiteral("Removes user font directory after backing it up and refreshes font cache."),
                                  {}};
                item.checkInstalled = {QStringLiteral("path_exists"), tildePath, QStringLiteral("directory")};
                item.paths = {tildePath};
                item.backupPaths = {tildePath};
                item.details.insert(QStringLiteral("font_files"), fontCount);
                const FileTimes ft = statDirTreeLatest(sub.absoluteFilePath());
                item.machineCreatedAt = ft.created;
                item.machineModifiedAt = ft.modified;
                item.machineTimestampSource = ft.source;
                doc.items.append(item);
            }

            // Root-level standalone font files
            for (const QFileInfo &fi : fontsDir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name)) {
                if (!isFontFile(fi))
                    continue;
                const QString slug = slugify(fi.fileName());
                if (slug.isEmpty())
                    continue;
                const QString tildePath = paths.tildePath(fi.absoluteFilePath());
                CustomizationItem item;
                item.id = QStringLiteral("font:") + slug;
                item.category = QStringLiteral("fonts");
                item.subcategory = QStringLiteral("user-font");
                item.name = fi.completeBaseName();
                item.description = QStringLiteral("Custom user font file at %1").arg(tildePath);
                item.portability = Portability::Portable;
                item.manifestStatus = QStringLiteral("installed");
                item.active = true;
                item.source = {QStringLiteral("user-font"), {}, {}, {}, {}, {}, {}};
                item.reinstall = {false,
                                  QStringLiteral("copy-config"),
                                  {QStringLiteral("# Copy %1 and run fc-cache -f").arg(tildePath)},
                                  false,
                                  {},
                                  {}};
                item.uninstall = {true,
                                  QStringLiteral("remove"),
                                  {QStringLiteral("rm -f ") + shellPathTilde(tildePath),
                                   QStringLiteral("fc-cache -f")},
                                  false,
                                  QStringLiteral("Removes user font file after backing it up and refreshes font cache."),
                                  {}};
                item.checkInstalled = {QStringLiteral("path_exists"), tildePath, QStringLiteral("file")};
                item.paths = {tildePath};
                item.backupPaths = {tildePath};
                const FileTimes ft = statPathTimes(fi.absoluteFilePath());
                item.machineCreatedAt = ft.created;
                item.machineModifiedAt = ft.modified;
                item.machineTimestampSource = ft.source;
                doc.items.append(item);
            }
        }
    }

    if (isInterrupted())
        return snap;

    // -----------------------------------------------------------------------
    // 12. Systemd Units (User & System)
    // -----------------------------------------------------------------------
    {
        static const QRegularExpression unitRe(QStringLiteral("([a-zA-Z0-9@_.-]+\\.(?:service|timer|socket|path))"));
        QSet<QString> stockUser = baseStockUserUnits();
        const QString uScript =
            readTextSafe(paths.omarchyShareDir + QStringLiteral("/install/user/first-run/enable-user-units.sh"));
        for (auto it = unitRe.globalMatch(uScript); it.hasNext();)
            stockUser.insert(it.next().captured(1));

        QSet<QString> stockSys = baseStockSystemUnits();
        const QString sScript =
            readTextSafe(paths.omarchyShareDir + QStringLiteral("/install/config/enable-services.sh"));
        for (auto it = unitRe.globalMatch(sScript); it.hasNext();)
            stockSys.insert(it.next().captured(1));

        auto scanUnits = [&](bool isSys) {
            QStringList args;
            if (!isSys)
                args.append(QStringLiteral("--user"));
            args << QStringLiteral("list-unit-files") << QStringLiteral("--state=enabled")
                 << QStringLiteral("--no-legend") << QStringLiteral("--no-pager");
            const CmdResult r = runCommand(paths.systemctlBin, args, paths, 8000);
            if (!r.started || r.exitCode != 0)
                return;

            QSet<QString> enabled;
            for (const QString &line : r.stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                const QString unit = line.trimmed().split(QRegularExpression(QStringLiteral("\\s+"))).value(0);
                if (!unit.isEmpty())
                    enabled.insert(unit);
            }
            if (isSys)
                snap.enabledSystemUnits = enabled;
            else
                snap.enabledUserUnits = enabled;

            const QSet<QString> &stockSet = isSys ? stockSys : stockUser;
            const QString unitDir = isSys ? (paths.etcDir + QStringLiteral("/systemd/system"))
                                          : (paths.homeDir + QStringLiteral("/.config/systemd/user"));
            const QJsonObject annMap =
                annotations.value(isSys ? QStringLiteral("services_system") : QStringLiteral("services_user")).toObject();

            QStringList sortedUnits = enabled.values();
            sortedUnits.sort();
            for (const QString &unit : sortedUnits) {
                if (stockSet.contains(unit))
                    continue;
                const QString upath = unitDir + QLatin1Char('/') + unit;
                const bool hasCustomFile = QFileInfo(upath).isFile();
                QHash<QString, QString> meta = hasCustomFile ? parseUnitSummary(upath) : QHash<QString, QString>{};
                if (unit.endsWith(QLatin1String(".timer"))) {
                    QString svcName = unit;
                    svcName.replace(QLatin1String(".timer"), QLatin1String(".service"));
                    const QString svcPath = unitDir + QLatin1Char('/') + svcName;
                    if (QFileInfo(svcPath).isFile()) {
                        const auto smeta = parseUnitSummary(svcPath);
                        if (!meta.contains(QStringLiteral("ExecStart")) && smeta.contains(QStringLiteral("ExecStart")))
                            meta.insert(QStringLiteral("ExecStart"), smeta.value(QStringLiteral("ExecStart")));
                    }
                }
                const QJsonObject ann = annMap.value(unit).toObject();
                QStringList schedParts;
                for (const QString &k :
                     {QStringLiteral("OnCalendar"), QStringLiteral("OnUnitActiveSec"), QStringLiteral("OnBootSec")}) {
                    if (!meta.value(k).isEmpty())
                        schedParts.append(meta.value(k));
                }
                const QString schedule = schedParts.join(QStringLiteral(" / "));
                const QString scope = isSys ? QStringLiteral("system") : QStringLiteral("user");
                const QString canonicalUnitPath =
                    hasCustomFile ? (isSys ? (QStringLiteral("/etc/systemd/system/") + unit) : paths.tildePath(upath))
                                  : QString();

                CustomizationItem item;
                item.id = QStringLiteral("service:%1/%2").arg(scope, unit);
                item.category = QStringLiteral("services");
                item.subcategory = scope;
                item.name = unit;
                const QString notes = ann.value(QStringLiteral("notes")).toString();
                item.description = !meta.value(QStringLiteral("Description")).isEmpty()
                                       ? meta.value(QStringLiteral("Description"))
                                       : (!notes.isEmpty() ? notes : meta.value(QStringLiteral("ExecStart")));
                item.portability = portabilityFromString(
                    ann.value(QStringLiteral("portability")).toString(QStringLiteral("portable")));
                item.manifestStatus = QStringLiteral("active");
                item.active = true;
                item.source = {QStringLiteral("systemd-") + scope, {}, {}, {}, {}, {}, {}};
                item.reinstall = {true,
                                  QStringLiteral("command"),
                                  {isSys ? (QStringLiteral("sudo systemctl enable --now ") + unit)
                                         : (QStringLiteral("systemctl --user enable --now ") + unit)},
                                  isSys,
                                  notes,
                                  {}};
                item.uninstall = {true,
                                  QStringLiteral("disable"),
                                  {isSys ? (QStringLiteral("pkexec systemctl disable --now ") + unit)
                                         : (QStringLiteral("systemctl --user disable --now ") + unit)},
                                  isSys,
                                  isSys ? QStringLiteral("Stops and disables this systemd system unit (unit file kept on disk).")
                                        : QStringLiteral("Stops and disables this systemd user unit (unit file kept on disk)."),
                                  {}};
                item.checkInstalled = {QStringLiteral("systemd_enabled"), QStringLiteral("%1:%2").arg(scope, unit),
                                       QStringLiteral("enabled")};
                if (!canonicalUnitPath.isEmpty()) {
                    item.paths = {canonicalUnitPath};
                    item.backupPaths = {canonicalUnitPath};
                }
                if (isSys)
                    item.warnings.append(QStringLiteral("Requires administrator privileges"));
                if (unit == QLatin1String("omarchy-system-report.timer"))
                    item.warnings.append(QStringLiteral("Disabling stops automatic scheduled report refreshes"));
                if (!schedule.isEmpty())
                    item.details.insert(QStringLiteral("schedule"), schedule);
                if (!meta.value(QStringLiteral("ExecStart")).isEmpty())
                    item.details.insert(QStringLiteral("exec_start"), meta.value(QStringLiteral("ExecStart")));

                const QDateTime wantsMtime = findSystemdWantsMtime(unitDir, unit);
                const FileTimes unitFt = hasCustomFile ? statPathTimes(upath) : FileTimes{};
                const FileTimes dropinFt = statDirTreeLatest(upath + QStringLiteral(".d"));
                QDateTime bestMod = wantsMtime;
                QString bestSrc = wantsMtime.isValid() ? QStringLiteral("systemd_wants_symlink") : QString();
                if (unitFt.modified.isValid() && (!bestMod.isValid() || unitFt.modified > bestMod)) {
                    bestMod = unitFt.modified;
                    bestSrc = QStringLiteral("file_mtime");
                }
                if (dropinFt.modified.isValid() && (!bestMod.isValid() || dropinFt.modified > bestMod)) {
                    bestMod = dropinFt.modified;
                    bestSrc = QStringLiteral("file_mtime");
                }
                item.machineModifiedAt = bestMod;
                item.machineCreatedAt = wantsMtime.isValid() ? wantsMtime : (unitFt.created.isValid() ? unitFt.created : bestMod);
                item.machineTimestampSource = bestSrc;
                doc.items.append(item);
            }
        };

        scanUnits(false);
        scanUnits(true);

        // General systemd user drop-ins (~/.config/systemd/user/*.d/*.conf)
        const QDir userSysdDir(paths.homeDir + QStringLiteral("/.config/systemd/user"));
        if (userSysdDir.exists()) {
            for (const QFileInfo &sub : userSysdDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
                if (!sub.fileName().endsWith(QLatin1String(".d")))
                    continue;
                const QDir dropDir(sub.absoluteFilePath());
                for (const QFileInfo &fi : dropDir.entryInfoList({QStringLiteral("*.conf")}, QDir::Files | QDir::NoSymLinks, QDir::Name)) {
                    if (fi.fileName().contains(QLatin1String(".bak")))
                        continue;
                    const QString rel = sub.fileName() + QLatin1Char('/') + fi.fileName();
                    const QString tildePath = paths.tildePath(fi.absoluteFilePath());
                    const QString sha = sha256File(fi.absoluteFilePath());
                    const QString content = redactSecrets(readTextSafe(fi.absoluteFilePath(), 8192));

                    CustomizationItem item;
                    item.id = QStringLiteral("service-dropin:user/") + rel;
                    item.category = QStringLiteral("services");
                    item.subcategory = QStringLiteral("user-dropin");
                    item.name = rel;
                    item.description = QStringLiteral("Custom systemd user drop-in override (%1)").arg(rel);
                    item.portability = Portability::Portable;
                    item.manifestStatus = QStringLiteral("active");
                    item.active = true;
                    item.source = {QStringLiteral("systemd-user-dropin"), {}, {}, {}, {}, {}, {}};
                    item.reinstall = {true,
                                      QStringLiteral("copy-config"),
                                      {QStringLiteral("# Write %1 && systemctl --user daemon-reload").arg(tildePath)},
                                      false,
                                      {},
                                      {}};
                    item.uninstall = {true,
                                      QStringLiteral("remove"),
                                      {QStringLiteral("rm -f ") + shellPathTilde(tildePath),
                                       QStringLiteral("systemctl --user daemon-reload")},
                                      false,
                                      QStringLiteral("Removes systemd user drop-in override after backing it up and reloads user systemd."),
                                      {}};
                    item.checkInstalled = {QStringLiteral("path_exists"), tildePath,
                                           !sha.isEmpty() ? (QStringLiteral("sha256:") + sha) : QStringLiteral("file")};
                    item.paths = {tildePath};
                    item.backupPaths = {tildePath};
                    item.configDiff.sha256 = sha;
                    item.configDiff.content = content;
                    const FileTimes ft = statPathTimes(fi.absoluteFilePath());
                    item.machineCreatedAt = ft.created;
                    item.machineModifiedAt = ft.modified;
                    item.machineTimestampSource = ft.source;
                    doc.items.append(item);
                }
            }
        }
    }

    if (isInterrupted())
        return snap;

    // -----------------------------------------------------------------------
    // 13. System /etc/fstab & Custom /etc Files
    // -----------------------------------------------------------------------
    {
        const QString fstabTxt = readTextSafe(paths.etcDir + QStringLiteral("/fstab"));
        static const QSet<QString> baseMounts = {
            QStringLiteral("/"), QStringLiteral("/home"), QStringLiteral("/boot"),
            QStringLiteral("/var/cache/pacman/pkg"), QStringLiteral("/var/log"),
        };
        for (const QString &rawLine : fstabTxt.split(QLatin1Char('\n'))) {
            const QString s = rawLine.trimmed();
            if (s.isEmpty() || s.startsWith(QLatin1Char('#')))
                continue;
            const QStringList parts = s.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
            if (parts.size() < 4)
                continue;
            const QString &src = parts.at(0);
            const QString &mnt = parts.at(1);
            const QString &fstype = parts.at(2);
            const QString &opts = parts.at(3);
            if (baseMounts.contains(mnt))
                continue;

            CustomizationItem item;
            item.id = QStringLiteral("fstab:") + mnt;
            item.category = QStringLiteral("system");
            item.subcategory = QStringLiteral("fstab");
            item.name = QStringLiteral("fstab %1: %2").arg(fstype, mnt);
            item.description = QStringLiteral("%1 -> %2 (%3)").arg(src, mnt, opts);
            item.portability = (fstype == QLatin1String("swap")) ? Portability::MachineSpecific : Portability::Personal;
            item.manifestStatus = QStringLiteral("active");
            item.active = true;
            item.source = {QStringLiteral("etc-fstab"), {}, {}, {}, {}, {}, {}};
            item.reinstall = {false, QStringLiteral("manual"), {QStringLiteral("# Add entry to /etc/fstab")}, true, {}, {}};
            item.uninstall = {false,
                              QStringLiteral("manual"),
                              {QStringLiteral("# Manually edit /etc/fstab to remove the mount entry for %1 and run 'sudo systemctl daemon-reload'")
                                   .arg(mnt)},
                              true,
                              QStringLiteral("System /etc/fstab entry — manual action only to prevent boot or mount failures."),
                              {}};
            item.checkInstalled = {QStringLiteral("manual"), QStringLiteral("/etc/fstab"),
                                   QStringLiteral("%1 %2 %3").arg(src, mnt, fstype)};
            item.paths = {QStringLiteral("/etc/fstab")};
            item.backupPaths = {QStringLiteral("/etc/fstab")};
            item.warnings = {QStringLiteral("Requires administrator privileges"),
                             QStringLiteral("System /etc file — manual action only")};
            const FileTimes ft = statPathTimes(paths.etcDir + QStringLiteral("/fstab"));
            item.machineCreatedAt = ft.created;
            item.machineModifiedAt = ft.modified;
            item.machineTimestampSource = ft.source;
            doc.items.append(item);
        }

        // Custom /etc files & system systemd drop-ins (unowned by pacman, non-stock)
        QSet<QString> stockEtc;
        const QString etcOvDir = paths.omarchyShareDir + QStringLiteral("/etc-overrides");
        if (QFileInfo(etcOvDir).isDir()) {
            QDirIterator it(etcOvDir, QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext())
                stockEtc.insert(QStringLiteral("/etc/") + QDir(etcOvDir).relativeFilePath(it.next()));
        }
        const QString stockSysdDir = paths.omarchyShareDir + QStringLiteral("/default/systemd/system");
        if (QFileInfo(stockSysdDir).isDir()) {
            QDirIterator it(stockSysdDir, QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext())
                stockEtc.insert(QStringLiteral("/etc/systemd/system/") + QDir(stockSysdDir).relativeFilePath(it.next()));
        }
        const QString udevScript = readTextSafe(paths.omarchyShareDir + QStringLiteral("/install/post-install/udev.sh"));
        static const QRegularExpression udevRe(QStringLiteral("/etc/udev/rules\\.d/[A-Za-z0-9_.-]+"));
        for (auto it = udevRe.globalMatch(udevScript); it.hasNext();)
            stockEtc.insert(it.next().captured(0));

        struct EtcCandidate {
            QFileInfo fi;
            QString canonicalEtcPath;
            bool isSystemDropin = false;
            QString dropinRel;
        };
        QList<EtcCandidate> etcCandidates;
        QStringList etcAbsPaths;

        for (const QString &sub : scannerRules.etcScanSubdirs) {
            const QDir dp(paths.etcDir + QLatin1Char('/') + sub);
            if (!dp.exists())
                continue;
            for (const QFileInfo &fi : dp.entryInfoList(QDir::Files | QDir::NoSymLinks, QDir::Name)) {
                const QString canonicalEtcPath = QStringLiteral("/etc/%1/%2").arg(sub, fi.fileName());
                if (stockEtc.contains(canonicalEtcPath) || scannerRules.ignoreEtc.contains(canonicalEtcPath))
                    continue;
                etcCandidates.append({fi, canonicalEtcPath, false, {}});
                etcAbsPaths.append(fi.absoluteFilePath());
            }
        }

        // General /etc/systemd/system/*.d/*.conf drop-ins (always manual-only)
        const QDir sysDropinRoot(paths.etcDir + QStringLiteral("/systemd/system"));
        if (sysDropinRoot.exists()) {
            for (const QFileInfo &sub : sysDropinRoot.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
                if (!sub.fileName().endsWith(QLatin1String(".d")))
                    continue;
                const QDir ddir(sub.absoluteFilePath());
                for (const QFileInfo &fi : ddir.entryInfoList({QStringLiteral("*.conf")}, QDir::Files | QDir::NoSymLinks, QDir::Name)) {
                    const QString rel = sub.fileName() + QLatin1Char('/') + fi.fileName();
                    const QString canonicalEtcPath = QStringLiteral("/etc/systemd/system/") + rel;
                    if (stockEtc.contains(canonicalEtcPath) || scannerRules.ignoreEtc.contains(canonicalEtcPath))
                        continue;
                    etcCandidates.append({fi, canonicalEtcPath, true, rel});
                    etcAbsPaths.append(fi.absoluteFilePath());
                }
            }
        }

        const QSet<QString> etcOwned = batchPacmanOwned(etcAbsPaths, paths);

        for (const EtcCandidate &cand : etcCandidates) {
            if (isOwnedInBatch(cand.fi.absoluteFilePath(), etcOwned))
                continue;
            const QString &canonicalEtcPath = cand.canonicalEtcPath;
            const QString sha = sha256File(cand.fi.absoluteFilePath());
            const QString content = redactSecrets(readTextSafe(cand.fi.absoluteFilePath(), 4096));
            const Portability port = (canonicalEtcPath.startsWith(QLatin1String("/etc/udev/rules.d/"))
                                      || canonicalEtcPath.contains(QLatin1String("fprintd")))
                                         ? Portability::MachineSpecific
                                         : Portability::Portable;

            CustomizationItem item;
            if (cand.isSystemDropin) {
                item.id = QStringLiteral("service-dropin:system/") + cand.dropinRel;
                item.category = QStringLiteral("services");
                item.subcategory = QStringLiteral("system-dropin");
                item.name = cand.dropinRel;
                item.description = QStringLiteral("Custom systemd system drop-in override at ") + canonicalEtcPath;
            } else {
                item.id = QStringLiteral("etc:") + canonicalEtcPath;
                item.category = QStringLiteral("system");
                item.subcategory = QStringLiteral("etc-file");
                item.name = cand.fi.fileName();
                item.description = QStringLiteral("Custom system file at ") + canonicalEtcPath;
            }
            item.portability = port;
            item.manifestStatus = QStringLiteral("active");
            item.active = true;
            item.source = {QStringLiteral("etc-file"), {}, {}, {}, {}, {}, {}};
            item.reinstall = {false, QStringLiteral("copy-config"),
                              {QStringLiteral("# Install ") + canonicalEtcPath}, true, {}, {}};
            item.uninstall = {false,
                              QStringLiteral("manual"),
                              {QStringLiteral("# Manually inspect and remove %1 as root if no longer needed")
                                   .arg(canonicalEtcPath)},
                              true,
                              QStringLiteral("System /etc file — manual action only to prevent system breakage."),
                              {}};
            item.checkInstalled = {QStringLiteral("path_exists"), canonicalEtcPath,
                                   !sha.isEmpty() ? (QStringLiteral("sha256:") + sha) : QStringLiteral("file")};
            item.paths = {canonicalEtcPath};
            item.backupPaths = {canonicalEtcPath};
            item.warnings = {QStringLiteral("Requires administrator privileges"),
                             QStringLiteral("System /etc file — manual action only")};
            item.configDiff.sha256 = sha;
            item.configDiff.content = content;
            const FileTimes ft = statPathTimes(cand.fi.absoluteFilePath());
            item.machineCreatedAt = ft.created;
            item.machineModifiedAt = ft.modified;
            item.machineTimestampSource = ft.source;
            doc.items.append(item);
        }
    }

    if (isInterrupted())
        return snap;

    // -----------------------------------------------------------------------
    // 14. AI Local Models (LM Studio GGUF & Ollama)
    // -----------------------------------------------------------------------
    {
        const QString lmsDirPath = paths.homeDir + QStringLiteral("/.lmstudio/models");
        if (QFileInfo(lmsDirPath).isDir()) {
            QStringList ggufs;
            QDirIterator it(lmsDirPath, {QStringLiteral("*.gguf")}, QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext())
                ggufs.append(it.next());
            ggufs.sort();

            for (const QString &gf : ggufs) {
                const QFileInfo fi(gf);
                if (fi.fileName().startsWith(QLatin1String("mmproj-")))
                    continue;
                const QString rel = QDir(lmsDirPath).relativeFilePath(gf);
                const QString modelPath = QStringLiteral("~/.lmstudio/models/") + rel;
                const double sizeGiB = static_cast<double>(fi.size()) / (1024.0 * 1024.0 * 1024.0);
                const QString parentName = fi.dir().dirName();

                CustomizationItem item;
                item.id = QStringLiteral("ai-model:lmstudio/") + rel;
                item.category = QStringLiteral("ai_agents");
                item.subcategory = QStringLiteral("lmstudio-model");
                item.name = fi.completeBaseName();
                item.description = QStringLiteral("LM Studio GGUF model (%1 GiB): %2")
                                       .arg(sizeGiB, 0, 'f', 2)
                                       .arg(rel);
                item.portability = Portability::Portable;
                item.manifestStatus = QStringLiteral("installed");
                item.active = true;
                item.source = {QStringLiteral("lmstudio-model"), {}, {}, {}, {}, {}, {}};
                item.reinstall = {true,
                                  QStringLiteral("command"),
                                  {QStringLiteral("lms get ") + parentName},
                                  false,
                                  {},
                                  {}};
                item.uninstall = {true,
                                  QStringLiteral("remove"),
                                  {QStringLiteral("rm -f ") + shellPathTilde(modelPath)},
                                  false,
                                  QStringLiteral("Deletes local GGUF model file (%1 GiB) to free disk space; re-downloadable via lms get.")
                                      .arg(sizeGiB, 0, 'f', 1),
                                  {}};
                item.checkInstalled = {QStringLiteral("path_exists"), modelPath, QStringLiteral("file")};
                item.paths = {modelPath};
                if (sizeGiB >= 1.0)
                    item.warnings.append(QStringLiteral("Large local model (%1 GiB)").arg(sizeGiB, 0, 'f', 1));
                item.warnings.append(QStringLiteral("Removed directly without local backup — re-downloadable via lms get"));
                const FileTimes ft = statPathTimes(gf);
                item.machineCreatedAt = ft.created;
                item.machineModifiedAt = ft.modified;
                item.machineTimestampSource = ft.source;
                doc.items.append(item);
            }
        }

        const QString ollamaDirPath = paths.homeDir + QStringLiteral("/.ollama/models/manifests");
        if (QFileInfo(ollamaDirPath).isDir()) {
            QStringList manifests;
            QDirIterator it(ollamaDirPath, QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext())
                manifests.append(it.next());
            manifests.sort();

            for (const QString &mf : manifests) {
                const QString rel = QDir(ollamaDirPath).relativeFilePath(mf);
                const QString mPath = QStringLiteral("~/.ollama/models/manifests/") + rel;
                const QStringList parts = rel.split(QLatin1Char('/'), Qt::SkipEmptyParts);
                const QString modelTag =
                    parts.size() >= 2 ? QStringLiteral("%1:%2").arg(parts.at(parts.size() - 2), parts.last()) : rel;

                CustomizationItem item;
                item.id = QStringLiteral("ai-model:ollama/") + rel;
                item.category = QStringLiteral("ai_agents");
                item.subcategory = QStringLiteral("ollama-model");
                item.name = modelTag;
                item.description = QStringLiteral("Ollama local model: %1").arg(rel);
                item.portability = Portability::Portable;
                item.manifestStatus = QStringLiteral("installed");
                item.active = true;
                item.source = {QStringLiteral("ollama-model"), {}, {}, {}, {}, {}, {}};
                item.reinstall = {true,
                                  QStringLiteral("command"),
                                  {QStringLiteral("ollama pull ") + modelTag},
                                  false,
                                  {},
                                  {}};
                item.uninstall = {true,
                                  QStringLiteral("command"),
                                  {QStringLiteral("ollama rm ") + modelTag},
                                  false,
                                  QStringLiteral("Deletes local Ollama model to free disk space; re-downloadable via ollama pull."),
                                  {}};
                item.checkInstalled = {QStringLiteral("path_exists"), mPath, QStringLiteral("file")};
                item.paths = {mPath};
                item.warnings = {QStringLiteral("Removed directly without local backup — re-downloadable via ollama pull")};
                const FileTimes ft = statPathTimes(mf);
                item.machineCreatedAt = ft.created;
                item.machineModifiedAt = ft.modified;
                item.machineTimestampSource = ft.source;
                doc.items.append(item);
            }
        }
    }

    // -----------------------------------------------------------------------
    // 15. Composite Feature Stacks (from optional annotations.json)
    // -----------------------------------------------------------------------
    {
        QHash<QString, int> itemIndexById;
        itemIndexById.reserve(doc.items.size());
        QStringList orderedIds;
        orderedIds.reserve(doc.items.size());
        for (int i = 0; i < doc.items.size(); ++i) {
            itemIndexById.insert(doc.items.at(i).id, i);
            orderedIds.append(doc.items.at(i).id);
        }

        for (const QJsonValue &sv : annotations.value(QStringLiteral("composite_stacks")).toArray()) {
            const QJsonObject so = sv.toObject();
            const QStringList detectPaths = toStringList(so.value(QStringLiteral("detect_paths")));
            bool detected = false;
            for (const QString &dp : detectPaths) {
                const QString resolved = resolveSystemPathForDetect(dp, paths, isHostSystem, sysRoot);
                const QFileInfo fi(resolved);
                if (fi.exists() || fi.isSymLink()) {
                    detected = true;
                    break;
                }
            }
            if (!detected)
                continue;

            CompositeStack st;
            st.id = so.value(QStringLiteral("id")).toString();
            st.name = so.value(QStringLiteral("name")).toString();
            st.summary = so.value(QStringLiteral("summary")).toString();
            st.portability =
                portabilityFromString(so.value(QStringLiteral("portability")).toString(QStringLiteral("portable")));
            st.detectPaths = detectPaths;
            st.reinstallCommands = toStringList(so.value(QStringLiteral("reinstall_commands")));
            st.uninstallCommands = toStringList(so.value(QStringLiteral("uninstall_commands")));
            st.warnings = toStringList(so.value(QStringLiteral("warnings")));

            const QStringList patterns = toStringList(so.value(QStringLiteral("member_match")));
            QSet<QString> seen;
            if (!patterns.isEmpty()) {
                for (const QString &pat : patterns) {
                    if (pat.endsWith(QLatin1Char('*'))) {
                        const QString prefix = pat.left(pat.size() - 1);
                        for (const QString &iid : orderedIds) {
                            if (iid.startsWith(prefix) && !seen.contains(iid)) {
                                st.memberIds.append(iid);
                                seen.insert(iid);
                            }
                        }
                    } else if (itemIndexById.contains(pat) && !seen.contains(pat)) {
                        st.memberIds.append(pat);
                        seen.insert(pat);
                    }
                }
            } else {
                const QSet<QString> detectSet(detectPaths.begin(), detectPaths.end());
                for (const CustomizationItem &it : doc.items) {
                    for (const QString &p : it.paths) {
                        if (detectSet.contains(p) && !seen.contains(it.id)) {
                            st.memberIds.append(it.id);
                            seen.insert(it.id);
                        }
                    }
                }
            }

            st.totalMemberCount = st.memberIds.size();
            for (const QString &mid : st.memberIds) {
                const auto found = itemIndexById.constFind(mid);
                if (found != itemIndexById.constEnd())
                    addUnique(doc.items[found.value()].stackIds, st.id);
            }
            doc.stacks.append(st);
        }

        for (CustomizationItem &it : doc.items) {
            if (it.stackIds.size() > 1) {
                addUnique(it.warnings,
                          QStringLiteral("Shared across %1 composite stacks (%2)")
                              .arg(it.stackIds.size())
                              .arg(it.stackIds.join(QStringLiteral(", "))));
            }
        }
    }

    // Assign deterministic 0-based manifest indices and initialize manifest timestamps
    const QDateTime scanGenDt = parseIsoTimestamp(doc.generatedAt);
    for (int i = 0; i < doc.items.size(); ++i) {
        doc.items[i].manifestIndex = i;
        if (!doc.items[i].manifestUpdatedAt.isValid())
            doc.items[i].manifestUpdatedAt = doc.items[i].machineModifiedAt.isValid() ? doc.items[i].machineModifiedAt : scanGenDt;
        if (!doc.items[i].manifestAddedAt.isValid())
            doc.items[i].manifestAddedAt = doc.items[i].machineCreatedAt.isValid() ? doc.items[i].machineCreatedAt : doc.items[i].manifestUpdatedAt;
    }
    for (int i = 0; i < doc.stacks.size(); ++i)
        doc.stacks[i].manifestIndex = i;

    doc.rawSections = rawSections;
    doc.semanticHash = ManifestStore::computeSemanticHash(doc);

    // Populate liveItemsById and run LiveReconciler in local audit mode so
    // snapshot.manifest carries accurate liveStatus/liveDetail/stack counts.
    snap.liveItemsById.reserve(doc.items.size());
    for (const CustomizationItem &it : doc.items)
        snap.liveItemsById.insert(it.id, it);

    doc = LiveReconciler::reconcile(doc, snap, paths, true);

    snap.liveItemsById.clear();
    snap.liveItemsById.reserve(doc.items.size());
    for (const CustomizationItem &it : doc.items)
        snap.liveItemsById.insert(it.id, it);

    return snap;
}

} // namespace omakit
