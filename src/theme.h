#pragma once

#include <QColor>
#include <QFileSystemWatcher>
#include <QHash>
#include <QLocalSocket>
#include <QObject>
#include <QProcess>
#include <QTimer>
#include <QVariantMap>

// Follows the Omarchy theme live: its whole palette, whether it is light or
// dark, Hyprland's window rounding as radius, the shell's base text size, and
// Omarchy's system monospace font family.
class Theme : public QObject {
    Q_OBJECT
    Q_PROPERTY(QColor accent READ accent NOTIFY changed)
    Q_PROPERTY(QColor accentForeground READ accentForeground NOTIFY changed)
    Q_PROPERTY(QColor background READ background NOTIFY changed)
    Q_PROPERTY(QColor foreground READ foreground NOTIFY changed)
    Q_PROPERTY(QVariantMap colors READ colors NOTIFY changed)
    Q_PROPERTY(bool light READ light NOTIFY changed)
    Q_PROPERTY(int radius READ radius NOTIFY changed)
    Q_PROPERTY(int textSize READ textSize NOTIFY changed)
    Q_PROPERTY(QString fontFamily READ fontFamily NOTIFY changed)

public:
    // Tests pass a temp directory, a fake hyprctl, their own event socket, and
    // optionally temp shell.toml / fonts.conf paths so nothing reads host files.
    explicit Theme(const QString &currentDirectory = {}, QObject *parent = nullptr, const QString &hyprctl = {},
                   const QString &hyprlandEvents = {}, const QString &shellConfig = {},
                   const QString &fontConfig = {});
    ~Theme() override;

    QColor accent() const { return color("accent"); }
    QColor accentForeground() const;
    QColor background() const { return color("background"); }
    QColor foreground() const { return color("foreground"); }
    QVariantMap colors() const;
    bool light() const { return m_light; }
    int radius() const { return m_radius; }
    int textSize() const { return m_textSize; }
    QString fontFamily() const { return m_fontFamily; }

    struct Palette {
        QHash<QString, QColor> colors;
        bool light = false;
    };
    static Palette readThemeColors(const QString &path);
    // Returns [font] base-size in pixels (9..20), or -1 if absent/invalid.
    static int readShellTextSize(const QString &path);
    // Parses ~/.config/fontconfig/fonts.conf for an explicit monospace family override.
    static QString readFontFamily(const QString &fontsConfPath);
    // Resolves the system monospace font via fc-match / QFontDatabase, falling back to JetBrainsMono Nerd Font.
    static QString resolveSystemMonospaceFont();

signals:
    void changed();

private:
    QColor color(const QString &key) const;
    void reload();
    void refreshRounding();

    QString m_directory;
    QString m_shellConfig;
    QString m_fontConfig;
    QString m_fallbackFontFamily;
    QString m_fontFamily;
    QHash<QString, QColor> m_colors;
    bool m_light = false;
    int m_textSize = 12;
    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
    QString m_hyprctl;
    int m_radius = 0;
    bool m_roundingAgain = false;
    QProcess m_roundingProcess;
    QTimer m_roundingTimeout;
    QLocalSocket m_events;
    QTimer m_reconnect;
};
