// Theme watching follows Omacut and Plain (MIT, David Heinemeier Hansson).
#include "theme.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QXmlStreamReader>
#include <algorithm>
#include <cmath>

namespace {

constexpr int kDefaultTextSize = 12;
constexpr int kMinTextSize = 9;
constexpr int kMaxTextSize = 20;

// Without Omarchy: a dark surface and Omarchy's fallback yellow.
const QHash<QString, QColor> &fallbackColors() {
    static const QHash<QString, QColor> colors{
        {"accent", QColor("#FFD60A")},    {"background", QColor("#0e0e10")}, {"foreground", QColor("#e6e6e9")},
        {"selection", QColor("#3a3a40")}, {"muted", QColor("#5c5c66")},      {"red", QColor("#f7768e")},
        {"green", QColor("#9ece6a")},     {"yellow", QColor("#e0af68")},     {"orange", QColor("#ff9e64")},
        {"blue", QColor("#7aa2f7")},      {"magenta", QColor("#bb9af7")},    {"cyan", QColor("#7dcfff")},
    };
    return colors;
}

// Older and hand-made themes name some colors differently. Each key takes the
// first of its other names the theme has, in the order omarchy-theme-color
// (Omarchy's full resolver) tries them.
const QList<QStringList> &aliases() {
    static const QList<QStringList> aliases{
        {"background", "bg", "color0"}, {"foreground", "fg", "color7"}, {"red", "color1"},
        {"green", "color2"}, {"yellow", "color3"}, {"blue", "color4"}, {"magenta", "color5", "purple"},
        {"cyan", "color6"}, {"muted", "color8", "dark_foreground"},
        {"selection", "selection_background", "color8", "background"}, {"orange", "yellow"},
    };
    return aliases;
}

double luminance(const QColor &c) {
    auto linear = [](double v) { return v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4); };
    return .2126 * linear(c.redF()) + .7152 * linear(c.greenF()) + .0722 * linear(c.blueF());
}

QString nearestExistingAncestor(QString path) {
    while (!QFileInfo::exists(path) && path != "/" && !path.isEmpty())
        path = QFileInfo(path).absolutePath();
    return path;
}

} // namespace

Theme::Theme(const QString &directory, QObject *parent, const QString &hyprctl, const QString &hyprlandEvents,
             const QString &shellConfig, const QString &fontConfig)
    : QObject(parent),
      m_directory(directory.isEmpty() ? QDir::homePath() + "/.local/state/omarchy/current" : directory),
      m_shellConfig(!shellConfig.isEmpty() ? shellConfig
                    : directory.isEmpty()  ? QDir::homePath() + "/.config/omarchy/shell.toml"
                                           : directory + "/shell.toml"),
      m_fontConfig(!fontConfig.isEmpty()  ? fontConfig
                   : directory.isEmpty()  ? QDir::homePath() + "/.config/fontconfig/fonts.conf"
                                          : directory + "/fonts.conf"),
      m_fallbackFontFamily(resolveSystemMonospaceFont()),
      m_fontFamily(m_fallbackFontFamily) {
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(80);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] { m_debounce.start(); });
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this] { m_debounce.start(); });
    connect(&m_debounce, &QTimer::timeout, this, &Theme::reload);

    // Corners follow Hyprland's effective rounding, which themes and personal
    // overrides can both set, so ask hyprctl rather than reading its config.
    // Without Hyprland the corners stay sharp, like Omarchy's default.
    const bool hyprland = directory.isEmpty() && !qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE");
    m_hyprctl = !hyprctl.isEmpty() ? hyprctl : hyprland ? QStandardPaths::findExecutable("hyprctl") : QString();
    m_roundingTimeout.setSingleShot(true);
    m_roundingTimeout.setInterval(500);
    connect(&m_roundingTimeout, &QTimer::timeout, &m_roundingProcess, &QProcess::kill);
    connect(&m_roundingProcess, &QProcess::errorOccurred, this, [this] { m_roundingTimeout.stop(); });
    connect(&m_roundingProcess, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        m_roundingTimeout.stop();
        const auto value = QJsonDocument::fromJson(m_roundingProcess.readAllStandardOutput()).object().value("int");
        if (code == 0 && status == QProcess::NormalExit && value.isDouble() && value.toInt(-1) >= 0
            && value.toInt() != m_radius) {
            m_radius = value.toInt();
            emit changed();
        }
        if (m_roundingAgain) {
            m_roundingAgain = false;
            refreshRounding();
        }
    });

    // Hyprland announces a reload on its event socket once the new values are
    // in effect (a theme switch, the user's own config), so ask again then
    // rather than polling.
    const QString events = !hyprlandEvents.isEmpty() ? hyprlandEvents
                         : hyprland ? qEnvironmentVariable("XDG_RUNTIME_DIR") + "/hypr/"
                                          + qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE") + "/.socket2.sock"
                                    : QString();
    connect(&m_events, &QLocalSocket::readyRead, this, [this] {
        while (m_events.canReadLine())
            if (m_events.readLine().startsWith("configreloaded>>"))
                refreshRounding();
    });
    // Asked again on every connection, since a reload may have come between.
    connect(&m_events, &QLocalSocket::connected, this, [this] {
        m_reconnect.setInterval(1000);
        refreshRounding();
    });
    // A socket that can't be reached or drops is tried again, less often each time.
    m_reconnect.setSingleShot(true);
    m_reconnect.setInterval(1000);
    connect(&m_events, &QLocalSocket::disconnected, &m_reconnect, qOverload<>(&QTimer::start));
    connect(&m_events, &QLocalSocket::errorOccurred, &m_reconnect, qOverload<>(&QTimer::start));
    connect(&m_reconnect, &QTimer::timeout, this, [this, events] {
        m_reconnect.setInterval(std::min(m_reconnect.interval() * 2, 60000));
        m_events.abort();
        m_events.connectToServer(events, QIODevice::ReadOnly);
    });
    if (!events.isEmpty())
        m_events.connectToServer(events, QIODevice::ReadOnly);
    refreshRounding();
    reload();
}

Theme::~Theme() {
    // Nothing reconnects or asks again while the members go.
    m_events.disconnect();
    m_roundingProcess.disconnect();
    if (m_roundingProcess.state() != QProcess::NotRunning) {
        m_roundingProcess.kill();
        m_roundingProcess.waitForFinished(1000);
    }
}

void Theme::refreshRounding() {
    if (m_hyprctl.isEmpty())
        return;
    // A query still running may have read the value from before the reload.
    if (m_roundingProcess.state() != QProcess::NotRunning) {
        m_roundingAgain = true;
        return;
    }
    m_roundingProcess.start(m_hyprctl, {"-j", "getoption", "decoration:rounding"});
    m_roundingTimeout.start();
}

// Every `key = "#rrggbb"` in a colors.toml, quoted or bare, with or without a
// trailing comment, and whether the theme is light: its `mode`, a light.mode
// file beside it, or failing both a light background, as Omarchy decides it.
Theme::Palette Theme::readThemeColors(const QString &path) {
    Palette palette;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return palette;
    static const QRegularExpression entry(R"re(^\s*([a-z0-9_]+)\s*=\s*(["']?)(#[0-9a-fA-F]{6}|light|dark)\2\s*(#.*)?$)re");
    QHash<QString, QString> modes;
    while (!file.atEnd()) {
        const auto match = entry.match(QString::fromUtf8(file.readLine()).trimmed());
        if (!match.hasMatch())
            continue;
        const QString key = match.captured(1), value = match.captured(3);
        if (value.startsWith('#'))
            palette.colors.insert(key, QColor(value));
        else
            modes.insert(key, value);
    }
    for (const QStringList &names : aliases())
        for (const QString &name : names.mid(1))
            if (!palette.colors.contains(names.first()) && palette.colors.contains(name))
                palette.colors.insert(names.first(), palette.colors.value(name));

    QString mode = modes.value("mode", modes.value("theme_type"));
    if (mode.isEmpty() && QFileInfo::exists(QFileInfo(path).absolutePath() + "/light.mode"))
        mode = "light";
    if (mode.isEmpty() && palette.colors.contains("background")) {
        const QColor background = palette.colors.value("background");
        mode = background.red() + background.green() + background.blue() > 382 ? "light" : "dark";
    }
    palette.light = mode == "light";
    return palette;
}

// Reads `[font] base-size = <int>` from an Omarchy shell.toml, matching
// `omarchy display text size` (9..20 px).
int Theme::readShellTextSize(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return -1;
    static const QRegularExpression sectionRe("^\\s*\\[([a-zA-Z0-9_.-]+)\\]\\s*(?:#.*)?$");
    static const QRegularExpression baseSizeRe("^\\s*base-size\\s*=\\s*([0-9]+)\\s*(?:#.*)?$");
    bool inFont = false;
    while (!file.atEnd()) {
        const QString line = QString::fromUtf8(file.readLine()).trimmed();
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        if (const auto sec = sectionRe.match(line); sec.hasMatch()) {
            inFont = sec.captured(1) == "font";
            continue;
        }
        if (inFont) {
            if (const auto m = baseSizeRe.match(line); m.hasMatch()) {
                bool ok = false;
                const int px = m.captured(1).toInt(&ok);
                if (ok)
                    return std::clamp(px, kMinTextSize, kMaxTextSize);
            }
        }
    }
    return -1;
}

// Parses fontconfig XML (`~/.config/fontconfig/fonts.conf`) written by
// `omarchy font set` (<match>/<test name="family"><string>monospace</string>...
// <edit name="family"><string>...</string>) or standard <alias> blocks.
QString Theme::readFontFamily(const QString &fontsConfPath) {
    QFile file(fontsConfPath);
    if (!file.open(QIODevice::ReadOnly))
        return {};

    QXmlStreamReader xml(&file);
    bool inMatch = false;
    bool matchIsMonospace = false;
    bool inTestFamily = false;
    bool inEditFamily = false;

    bool inAlias = false;
    bool aliasIsMonospace = false;
    bool inPrefer = false;

    while (!xml.atEnd()) {
        const auto token = xml.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const auto name = xml.name();
            if (name == QLatin1String("match")) {
                inMatch = true;
                matchIsMonospace = false;
            } else if (inMatch && name == QLatin1String("test")) {
                inTestFamily = xml.attributes().value(QLatin1String("name")) == QLatin1String("family");
            } else if (inMatch && name == QLatin1String("edit")) {
                inEditFamily = xml.attributes().value(QLatin1String("name")) == QLatin1String("family");
            } else if (inMatch && inTestFamily && (name == QLatin1String("string") || name == QLatin1String("family"))) {
                if (xml.readElementText().trimmed().compare(QLatin1String("monospace"), Qt::CaseInsensitive) == 0)
                    matchIsMonospace = true;
            } else if (inMatch && matchIsMonospace && inEditFamily && name == QLatin1String("string")) {
                const QString fam = xml.readElementText().trimmed();
                if (!fam.isEmpty() && fam.compare(QLatin1String("monospace"), Qt::CaseInsensitive) != 0)
                    return fam;
            } else if (name == QLatin1String("alias")) {
                inAlias = true;
                aliasIsMonospace = false;
                inPrefer = false;
            } else if (inAlias && !inPrefer && name == QLatin1String("family")) {
                if (xml.readElementText().trimmed().compare(QLatin1String("monospace"), Qt::CaseInsensitive) == 0)
                    aliasIsMonospace = true;
            } else if (inAlias && aliasIsMonospace && name == QLatin1String("prefer")) {
                inPrefer = true;
            } else if (inAlias && aliasIsMonospace && inPrefer && name == QLatin1String("family")) {
                const QString fam = xml.readElementText().trimmed();
                if (!fam.isEmpty() && fam.compare(QLatin1String("monospace"), Qt::CaseInsensitive) != 0)
                    return fam;
            }
        } else if (token == QXmlStreamReader::EndElement) {
            const auto name = xml.name();
            if (name == QLatin1String("match")) {
                inMatch = false;
                matchIsMonospace = false;
                inTestFamily = false;
                inEditFamily = false;
            } else if (name == QLatin1String("test")) {
                inTestFamily = false;
            } else if (name == QLatin1String("edit")) {
                inEditFamily = false;
            } else if (name == QLatin1String("alias")) {
                inAlias = false;
                aliasIsMonospace = false;
                inPrefer = false;
            } else if (name == QLatin1String("prefer")) {
                inPrefer = false;
            }
        }
    }
    return {};
}

// Mirrors `/usr/bin/omarchy-font-current`: fc-match monospace -f %{family},
// taking the first comma-separated family name, with QFontDatabase and
// JetBrainsMono Nerd Font fallbacks.
QString Theme::resolveSystemMonospaceFont() {
    const QString fcMatch = QFileInfo::exists(QStringLiteral("/usr/bin/fc-match"))
                                ? QStringLiteral("/usr/bin/fc-match")
                                : QStandardPaths::findExecutable(QStringLiteral("fc-match"));
    if (!fcMatch.isEmpty()) {
        QProcess proc;
        proc.start(fcMatch, {QStringLiteral("monospace"), QStringLiteral("-f"), QStringLiteral("%{family}\n")});
        if (proc.waitForFinished(500) && proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0) {
            const QString firstLine = QString::fromUtf8(proc.readAllStandardOutput()).section(QLatin1Char('\n'), 0, 0);
            const QString firstFamily = firstLine.section(QLatin1Char(','), 0, 0).trimmed();
            if (!firstFamily.isEmpty())
                return firstFamily;
        }
    }

    const QString fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont).family().trimmed();
    if (!fixed.isEmpty())
        return fixed;
    return QStringLiteral("JetBrainsMono Nerd Font");
}

QColor Theme::color(const QString &key) const {
    if (const auto it = m_colors.constFind(key); it != m_colors.constEnd())
        return *it;
    return fallbackColors().value(key, fallbackColors().value("foreground"));
}

QVariantMap Theme::colors() const {
    QVariantMap colors;
    for (auto it = fallbackColors().begin(); it != fallbackColors().end(); ++it)
        colors.insert(it.key(), it.value());
    for (auto it = m_colors.begin(); it != m_colors.end(); ++it)
        colors.insert(it.key(), it.value());
    return colors;
}

// Black or white, whichever reads on the accent (WCAG relative luminance).
QColor Theme::accentForeground() const {
    return luminance(accent()) > .179 ? QColor("black") : QColor("white");
}

void Theme::reload() {
    const auto paths = m_watcher.files() + m_watcher.directories();
    if (!paths.isEmpty())
        m_watcher.removePaths(paths);

    // A theme/font switch replaces symlinks and files, so watch the parents
    // too and re-arm after every change. Watching nearest existing ancestors
    // means writing shell.toml or fonts.conf later works without a restart.
    const QString themeAncestor = nearestExistingAncestor(m_directory);
    const QString shellAncestor = nearestExistingAncestor(m_shellConfig);
    const QString fontAncestor = nearestExistingAncestor(m_fontConfig);
    QStringList candidates{
        themeAncestor,
        QFileInfo(themeAncestor).absolutePath(),
        m_directory,
        m_directory + "/theme",
        m_directory + "/theme/colors.toml",
        m_directory + "/theme/shell.toml",
        shellAncestor,
        QFileInfo(shellAncestor).absolutePath(),
        m_shellConfig,
        fontAncestor,
        QFileInfo(fontAncestor).absolutePath(),
        m_fontConfig,
    };
    candidates.removeDuplicates();
    for (const auto &path : candidates)
        if (!path.isEmpty() && QFileInfo::exists(path))
            m_watcher.addPath(path);

    const Palette palette = readThemeColors(m_directory + "/theme/colors.toml");
    const bool light = palette.colors.isEmpty() ? false : palette.light;

    // User's ~/.config/omarchy/shell.toml layers over the active theme's shell.toml.
    int nextTextSize = readShellTextSize(m_shellConfig);
    if (nextTextSize < 0)
        nextTextSize = readShellTextSize(m_directory + "/theme/shell.toml");
    if (nextTextSize < 0)
        nextTextSize = kDefaultTextSize;

    // User's ~/.config/fontconfig/fonts.conf layers over system fc-match monospace.
    QString nextFontFamily = readFontFamily(m_fontConfig);
    if (nextFontFamily.isEmpty())
        nextFontFamily = m_fallbackFontFamily;

    if (palette.colors != m_colors || light != m_light || nextTextSize != m_textSize
        || nextFontFamily != m_fontFamily) {
        m_colors = palette.colors;
        m_light = light;
        m_textSize = nextTextSize;
        m_fontFamily = nextFontFamily;
        emit changed();
    }
}
