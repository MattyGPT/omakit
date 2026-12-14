// omakit — inspect, recreate, and safely revert Omarchy customizations.

#include <QCoreApplication>
#include <QFont>
#include <QGuiApplication>
#include <QIcon>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>
#include <QUrl>
#include <memory>

#include "backend.h"
#include "cli.h"
#include "theme.h"
#include "translator.h"

int main(int argc, char *argv[]) {
    // QGuiApplication aborts when there is no Wayland/X11 display, so headless
    // CLI subcommands, --help/--version, and the internal yay bridge run via
    // QCoreApplication with QT_QPA_PLATFORM=offscreen.
    if (!omakit::cliNeedsDisplay(argc, argv)) {
        if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
            qputenv("QT_QPA_PLATFORM", "offscreen");
        QCoreApplication app(argc, argv);
        app.setApplicationName("omakit");
        app.setApplicationVersion(QStringLiteral(OMAKIT_VERSION));
        const omakit::SystemPaths paths = omakit::SystemPaths::systemDefaults(QCoreApplication::applicationFilePath());
        return omakit::runCli(argc, argv, paths).exitCode;
    }

    QGuiApplication app(argc, argv);
    app.setApplicationName("omakit");
    app.setApplicationVersion(QStringLiteral(OMAKIT_VERSION));

    const omakit::SystemPaths paths = omakit::SystemPaths::systemDefaults(QCoreApplication::applicationFilePath());
    const omakit::CliResult cli = omakit::runCli(argc, argv, paths);
    if (!cli.launchGui)
        return cli.exitCode;

    // Matches the window to omakit.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("omakit");
    app.setWindowIcon(QIcon::fromTheme("omakit", QIcon(":/omakit.svg")));

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    auto applyAppFont = [&app, &theme]() {
        const QString family = theme.fontFamily();
        if (!family.isEmpty() && app.font().family() != family) {
            QFont f = app.font();
            f.setFamily(family);
            app.setFont(f);
        }
    };
    applyAppFont();
    QObject::connect(&theme, &Theme::changed, &app, applyAppFont);

    Backend backend(paths);
    if (!cli.initialManifestPath.isEmpty())
        backend.openManifestFile(cli.initialManifestPath);
    if (!cli.initialSearch.isEmpty()) {
        backend.setSearchText(cli.initialSearch);
        backend.selectRow(0);
    }

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // wait until initial data has populated (or fallback cap), press the keys
    // in OMARCHY_LOOK_KEYS through the window's Shortcuts, save it, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());

        auto scheduled = std::make_shared<bool>(false);
        auto scanSeenRunning = std::make_shared<bool>(backend.scanning());

        auto scheduleCapture = [&app, &engine, shot, scheduled]() {
            if (*scheduled)
                return;
            *scheduled = true;
            const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
            for (int i = 0; i < keys.size(); ++i) {
                QTimer::singleShot(400 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                    for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                        if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                            && shortcut->property("enabled").toBool()
                            && QKeySequence(shortcut->property("sequence").toString()) == key) {
                            QMetaObject::invokeMethod(shortcut, "activated");
                            break;
                        }
                    }
                });
            }
            const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS")
                                  ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS")
                                  : 1200;
            QTimer::singleShot(400 + keys.size() * 300 + delay, &app, [&engine, shot] {
                if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                    window->grabWindow().save(shot);
                QCoreApplication::quit();
            });
        };

        // Wait for the initial background live scan to finish before running
        // OMARCHY_LOOK_KEYS and capturing the screenshot so offscreen captures
        // never show mid-scan progress bars or unreconciled warm-cache counts.
        QObject::connect(&backend, &Backend::scanStateChanged, &app,
                         [&backend, scheduleCapture, scanSeenRunning]() {
                             if (backend.scanning()) {
                                 *scanSeenRunning = true;
                                 return;
                             }
                             if (*scanSeenRunning && backend.hasData())
                                 scheduleCapture();
                         });
        QObject::connect(&backend, &Backend::stateChanged, &app, [&backend, scheduleCapture, scanSeenRunning]() {
            if (*scanSeenRunning && !backend.scanning() && backend.hasData())
                scheduleCapture();
        });
        QTimer::singleShot(8000, &app, scheduleCapture);
    }

    return app.exec();
}
