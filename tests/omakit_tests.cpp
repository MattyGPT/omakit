#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

#include "backend.h"
#include "cli.h"
#include "filepicker.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

class FakeFilePicker : public FilePicker {
    Q_OBJECT

public:
    explicit FakeFilePicker(QObject *parent = nullptr) : FilePicker(parent) {}

    QString lastOpenTitle;
    QString lastSaveName;

    void openFile(const QString &title, const QString &, const QStringList &, const QString &) override {
        lastOpenTitle = title;
    }

    void saveFile(const QString &, const QString &suggestedName, const QString &, const QStringList &,
                  const QString &) override {
        lastSaveName = suggestedName;
    }
};

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

class OmakitTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
        QCOMPARE(theme.textSize(), 12);
    }

    void themeReadsThePaletteAndTextSize() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));
        QVERIFY(write(dir.path() + "/theme/shell.toml", "[font]\nbase-size = 14\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
        QCOMPARE(theme.textSize(), 14);

        // User shell.toml overrides the active theme's shell.toml live.
        QVERIFY(write(dir.path() + "/shell.toml", "[bar]\nsize = 26\n[font]\nbase-size = 16 # larger\n"));
        QTRY_COMPARE(theme.textSize(), 16);
    }

    void themeReadsAndWatchesFontFamily() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QVERIFY(!theme.fontFamily().isEmpty());
        const QString initialFallback = theme.fontFamily();

        // Omarchy's `omarchy font set` writes <match>/<test>/<edit> into fonts.conf.
        QVERIFY(write(dir.path() + "/fonts.conf",
                      "<?xml version=\"1.0\"?>\n"
                      "<fontconfig>\n"
                      "  <match target=\"pattern\">\n"
                      "    <test name=\"family\" qual=\"any\"><string>monospace</string></test>\n"
                      "    <edit name=\"family\" mode=\"prepend_first\" binding=\"strong\">\n"
                      "      <string>CaskaydiaMono Nerd Font</string>\n"
                      "    </edit>\n"
                      "  </match>\n"
                      "</fontconfig>\n"));
        QTRY_COMPARE(theme.fontFamily(), QString("CaskaydiaMono Nerd Font"));

        // Standard fontconfig <alias>/<prefer> format is also supported live.
        QVERIFY(write(dir.path() + "/fonts.conf",
                      "<?xml version=\"1.0\"?>\n"
                      "<fontconfig>\n"
                      "  <alias>\n"
                      "    <family>monospace</family>\n"
                      "    <prefer><family>FiraCode Nerd Font</family></prefer>\n"
                      "  </alias>\n"
                      "</fontconfig>\n"));
        QTRY_COMPARE(theme.fontFamily(), QString("FiraCode Nerd Font"));

        // Removing fonts.conf falls back cleanly to system monospace.
        QVERIFY(QFile::remove(dir.path() + "/fonts.conf"));
        QTRY_COMPARE(theme.fontFamily(), initialFallback);
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", "{\"Save\": \"Guardar\", \"Open\": \"Abrir\"}"));
        QVERIFY(write(dir.path() + "/pt-BR.json", "{\"Save\": \"Salvar\"}"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", "{\"Save\": \"Gem\"}"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json",
                      "{\"%n clips\": {\"one\": \"%n clip\", \"other\": \"%n clips\"},"
                      " \"%n files\": {\"one\": \"%n file\", \"other\": \"%n files\"}}"));
        QVERIFY(write(dir.path() + "/ru.json",
                      "{\"%n clips\": {\"one\": \"%n клип\", \"few\": \"%n клипа\", \"many\": \"%n клипов\", \"other\": \"%n клипа\"}}"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void backendFiltersAndUsesInjectedPicker() {
        QTemporaryDir dir;
        omakit::SystemPaths paths = omakit::SystemPaths::systemDefaults();
        paths.homeDir = dir.path();
        paths.backupDir = dir.path() + "/.local/state/omakit/backups";

        FakeFilePicker picker;
        Backend backend(paths, &picker, false);
        QCOMPARE(backend.defaultBackupDir(), QString("~/.local/state/omakit/backups"));

        omakit::ScanSnapshot snap;
        omakit::CustomizationItem pkg;
        pkg.id = "pkg:ghostty";
        pkg.category = "packages";
        pkg.subcategory = "arch-repo";
        pkg.name = "ghostty";
        pkg.portability = omakit::Portability::Portable;
        pkg.liveStatus = omakit::LiveStatus::Installed;
        pkg.active = true;

        omakit::CustomizationItem inactivePlugin;
        inactivePlugin.id = "plugin:shibumi.ai";
        inactivePlugin.category = "plugins";
        inactivePlugin.name = "Shibumi AI";
        inactivePlugin.portability = omakit::Portability::Portable;
        inactivePlugin.liveStatus = omakit::LiveStatus::Installed;
        inactivePlugin.active = false;

        omakit::CustomizationItem personalMount;
        personalMount.id = "fstab:/mnt/nas";
        personalMount.category = "system";
        personalMount.name = "NAS Mount";
        personalMount.portability = omakit::Portability::Personal;
        personalMount.liveStatus = omakit::LiveStatus::ManualOnly;
        personalMount.active = true;

        snap.manifest.items = {pkg, inactivePlugin, personalMount};
        backend.loadSnapshotForTesting(snap);

        QCOMPARE(backend.totalItemCount(), 3);
        // Inactive plugin is hidden by default until showInactive is enabled.
        QCOMPARE(backend.visibleItemCount(), 2);
        backend.setShowInactive(true);
        QCOMPARE(backend.visibleItemCount(), 3);
        backend.setShowPersonal(false);
        QCOMPARE(backend.visibleItemCount(), 2);
        backend.setSearchText("ghost");
        QCOMPARE(backend.visibleItemCount(), 1);

        backend.openManifestDialog();
        QCOMPARE(picker.lastOpenTitle, QString("Open Omarchy Manifest"));
        backend.exportManifestDialog();
        QCOMPARE(picker.lastSaveName, QString("omarchy-customization-manifest.json"));
    }

    void warmLoadDoesNotFlagCachedItemsMissing() {
        QTemporaryDir dir;
        omakit::SystemPaths paths = omakit::SystemPaths::systemDefaults();
        paths.homeDir = dir.path();
        paths.backupDir = dir.path() + "/.local/state/omakit/backups";

        FakeFilePicker picker;
        Backend backend(paths, &picker, false);
        QCOMPARE(backend.defaultBackupDir(), QString("~/.local/state/omakit/backups"));

        // Simulate warm-loaded cached manifest where installedPackages/defaults are not yet populated.
        omakit::ScanSnapshot cachedOnly;
        cachedOnly.manifest.machine.hostname = "CachedBox";
        omakit::CustomizationItem pkg;
        pkg.id = "pkg:ghostty";
        pkg.name = "ghostty";
        pkg.category = "packages";
        pkg.manifestStatus = "installed";
        pkg.liveStatus = omakit::LiveStatus::Unknown;
        pkg.reinstall.supported = true;
        pkg.uninstall.supported = true;

        omakit::CustomizationItem removed;
        removed.id = "pkg-removed:google-chrome";
        removed.name = "google-chrome";
        removed.category = "packages";
        removed.manifestStatus = "removed_from_stock";
        removed.liveStatus = omakit::LiveStatus::Unknown;
        removed.reinstall.supported = true;

        cachedOnly.manifest.items = {pkg, removed};
        backend.loadSnapshotForTesting(cachedOnly);

        QCOMPARE(backend.missingCount(), 0);
        QCOMPARE(backend.installedCount(), 1);
        QCOMPARE(backend.removedStockCount(), 1);
    }

    void multiWordItemAndStackSearch() {
        QTemporaryDir dir;
        omakit::SystemPaths paths = omakit::SystemPaths::systemDefaults();
        paths.homeDir = dir.path();
        paths.backupDir = dir.path() + "/.local/state/omakit/backups";

        FakeFilePicker picker;
        Backend backend(paths, &picker, false);
        QCOMPARE(backend.defaultBackupDir(), QString("~/.local/state/omakit/backups"));

        omakit::ScanSnapshot snap;
        snap.manifest.machine.hostname = "SearchBox";

        omakit::CustomizationItem pkg;
        pkg.id = "pkg:ghostty";
        pkg.name = "ghostty";
        pkg.category = "packages";
        pkg.subcategory = "arch-repo";
        pkg.description = "GPU-accelerated terminal emulator";
        pkg.portability = omakit::Portability::Portable;
        pkg.liveStatus = omakit::LiveStatus::Installed;
        pkg.liveDetail = "Installed v1.2.0";
        pkg.source.repo = "extra";
        pkg.source.url = "https://ghostty.org";
        pkg.reinstall.commands = {"omarchy pkg add ghostty"};
        pkg.reinstall.notes = "Fast OpenGL terminal";
        pkg.uninstall.commands = {"omarchy pkg drop ghostty"};
        pkg.paths = {"~/.config/ghostty/config"};
        pkg.stackIds = {"stack:terminal-kit"};

        omakit::CustomizationItem cfg;
        cfg.id = "config:hypr/bindings.lua";
        cfg.name = "hypr: bindings.lua";
        cfg.category = "configs";
        cfg.subcategory = "hypr";
        cfg.description = "Custom keybindings";
        cfg.portability = omakit::Portability::Portable;
        cfg.liveStatus = omakit::LiveStatus::Installed;
        cfg.paths = {"~/.config/hypr/bindings.lua"};
        cfg.uninstall.commands = {"omarchy refresh config hypr/bindings.lua"};

        omakit::CompositeStack stack;
        stack.id = "stack:terminal-kit";
        stack.name = "Terminal Kit";
        stack.summary = "GPU terminal and shaders";
        stack.portability = omakit::Portability::Portable;
        stack.memberIds = {"pkg:ghostty"};
        stack.liveStatus = omakit::LiveStatus::Installed;

        snap.manifest.items = {pkg, cfg};
        snap.manifest.stacks = {stack};
        backend.loadSnapshotForTesting(snap);

        // Multi-word across name + repo + command
        backend.setSearchText("extra drop ghost");
        QCOMPARE(backend.visibleItemCount(), 1);
        QCOMPARE(static_cast<omakit::ItemFilterProxyModel *>(backend.itemsModel())->idAt(0), QString("pkg:ghostty"));

        // Path + uninstall command search
        backend.setSearchText("refresh bindings.lua");
        QCOMPARE(backend.visibleItemCount(), 1);
        QCOMPARE(static_cast<omakit::ItemFilterProxyModel *>(backend.itemsModel())->idAt(0),
                 QString("config:hypr/bindings.lua"));

        // Notes + liveDetail + source URL search
        backend.setSearchText("opengl ghostty.org v1.2.0");
        QCOMPARE(backend.visibleItemCount(), 1);

        // Non-matching multi-word term rejects partial match
        backend.setSearchText("ghostty nonexistentword");
        QCOMPARE(backend.visibleItemCount(), 0);

        // Stack search across stack summary AND resolved member item name
        backend.setSearchText("shaders ghostty");
        QCOMPARE(backend.visibleStackCount(), 1);
        QCOMPARE(static_cast<omakit::StackFilterProxyModel *>(backend.stacksModel())->idAt(0),
                 QString("stack:terminal-kit"));

        backend.setSearchText("shaders unrelated");
        QCOMPARE(backend.visibleStackCount(), 0);
    }

    void cliDecidesDisplayBeforeGui() {
        char prog[] = "omakit";
        char scan[] = "scan";
        char open[] = "open";
        char help[] = "--help";
        char searchFlag[] = "--search";
        char query[] = "ghostty";
        char mf[] = "demo.json";
        char *argvNone[] = {prog};
        char *argvScan[] = {prog, scan};
        char *argvOpen[] = {prog, open};
        char *argvHelp[] = {prog, help};
        char *argvSearch[] = {prog, searchFlag, query, mf};
        QVERIFY(omakit::cliNeedsDisplay(1, argvNone));
        QVERIFY(!omakit::cliNeedsDisplay(2, argvScan));
        QVERIFY(omakit::cliNeedsDisplay(2, argvOpen));
        QVERIFY(!omakit::cliNeedsDisplay(2, argvHelp));
        QVERIFY(omakit::cliNeedsDisplay(4, argvSearch));

        const auto parsed = omakit::runCli(4, argvSearch);
        QVERIFY(parsed.launchGui);
        QCOMPARE(parsed.initialSearch, QString("ghostty"));
        QCOMPARE(parsed.initialManifestPath, QString("demo.json"));
    }

    void englishCatalogListsEveryString() {
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value()
                     && (value.toObject().keys() != QStringList{"one", "other"}
                         || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        omakit::SystemPaths paths = omakit::SystemPaths::systemDefaults();
        paths.homeDir = dir.path();
        paths.backupDir = dir.path() + "/backups";
        FakeFilePicker picker;
        Backend backend(paths, &picker, false);

        omakit::ScanSnapshot snap;
        snap.manifest.machine.hostname = "TestBox";
        snap.manifest.machine.omarchyVersion = "4.6.0";
        snap.manifest.machine.omarchyChannel = "stable";

        omakit::CustomizationItem item1;
        item1.id = "pkg:ghostty";
        item1.name = "ghostty";
        item1.category = "packages";
        item1.subcategory = "arch-repo";
        item1.description = "GPU-accelerated terminal emulator";
        item1.portability = omakit::Portability::Portable;
        item1.liveStatus = omakit::LiveStatus::Installed;
        item1.active = true;
        item1.machineModifiedAt = QDateTime::currentDateTimeUtc();
        item1.machineCreatedAt = item1.machineModifiedAt;
        item1.machineTimestampSource = "pacman_log_install";
        item1.reinstall.supported = true;
        item1.reinstall.commands = {"omarchy pkg add ghostty"};
        item1.uninstall.supported = true;
        item1.uninstall.commands = {"omarchy pkg drop ghostty"};
        item1.stackIds = {"stack:terminal-kit"};

        omakit::CustomizationItem item2;
        item2.id = "default:terminal";
        item2.name = "Default Terminal: ghostty";
        item2.category = "defaults";
        item2.subcategory = "terminal";
        item2.description = "Changed from stock (foot) to ghostty.";
        item2.portability = omakit::Portability::Portable;
        item2.liveStatus = omakit::LiveStatus::Installed;
        item2.active = true;
        item2.machineModifiedAt = QDateTime::currentDateTimeUtc().addDays(-2);
        item2.machineCreatedAt = item2.machineModifiedAt;
        item2.machineTimestampSource = "file_mtime";
        item2.source.stock = "foot";
        item2.source.current = "ghostty";
        item2.reinstall.supported = true;
        item2.reinstall.commands = {"omarchy install terminal ghostty"};
        item2.uninstall.supported = true;
        item2.uninstall.commands = {"omarchy default terminal foot"};

        omakit::CompositeStack stack1;
        stack1.id = "stack:terminal-kit";
        stack1.name = "Terminal Kit";
        stack1.summary = "Ghostty terminal stack";
        stack1.portability = omakit::Portability::Portable;
        stack1.memberIds = {"pkg:ghostty"};
        stack1.reinstallCommands = {"omarchy pkg add ghostty"};
        stack1.uninstallCommands = {"omarchy pkg drop ghostty"};
        stack1.liveStatus = omakit::LiveStatus::Installed;
        stack1.installedMemberCount = 1;
        stack1.totalMemberCount = 1;
        stack1.active = true;

        snap.installedPackages.insert("ghostty", "1.2.0-1");
        snap.defaults.insert("terminal", "ghostty");
        snap.manifest.items = {item1, item2};
        snap.manifest.stacks = {stack1};
        snap.liveItemsById.insert(item1.id, item1);
        snap.liveItemsById.insert(item2.id, item2);
        backend.loadSnapshotForTesting(snap);

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        // Wait for the 40ms Hyprland settle timer to reveal root content.
        QTRY_VERIFY(window->property("contentReady").toBool());

        // Header source context & primary CTA contrast on accent.
        auto *sourceLabel = item(window->contentItem(), "sourceContextLabel");
        QVERIFY(sourceLabel);
        QVERIFY(sourceLabel->property("text").toString().contains("TestBox"));

        auto *primaryBtn = item(window->contentItem(), "primaryActionButton");
        QVERIFY(primaryBtn);
        auto *primaryContent = primaryBtn->property("contentItem").value<QQuickItem *>();
        QVERIFY(primaryContent);
        QVERIFY(primaryContent->property("color").value<QColor>().isValid());

        // Keyboard navigation (j/k) and Space toggles queue checkbox.
        QCOMPARE(backend.selectedId(), QString("pkg:ghostty"));
        QTest::keyClick(window, Qt::Key_J);
        QTRY_COMPARE(backend.selectedId(), QString("default:terminal"));
        QTest::keyClick(window, Qt::Key_K);
        QTRY_COMPARE(backend.selectedId(), QString("pkg:ghostty"));

        // Toggle Queue drawer with E.
        auto *queueDrawer = item(window->contentItem(), "queueDrawer");
        QVERIFY(queueDrawer);
        QVERIFY(!queueDrawer->property("expanded").toBool());
        QTest::keyClick(window, Qt::Key_E);
        QTRY_VERIFY(queueDrawer->property("expanded").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!queueDrawer->property("expanded").toBool());

        // Toggle Stacks scope with T and back.
        QVERIFY(!backend.stacksScope());
        QTest::keyClick(window, Qt::Key_T);
        QTRY_VERIFY(backend.stacksScope());
        QTest::keyClick(window, Qt::Key_T);
        QTRY_VERIFY(!backend.stacksScope());

        // Search '/' focuses searchField and disables single-key shortcuts while typing.
        auto *searchField = item(window->contentItem(), "searchField");
        QVERIFY(searchField);
        QTest::keyClick(window, '/');
        QTRY_VERIFY(searchField->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_W);
        QCOMPARE(window->property("mode").toInt(), 0);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!searchField->hasActiveFocus());

        // Enter Walkthrough mode with W, then exit cleanly with Escape.
        QTest::keyClick(window, Qt::Key_W);
        QTRY_COMPARE(window->property("mode").toInt(), 1);
        QVERIFY(backend.walkthroughActive());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_COMPARE(window->property("mode").toInt(), 0);
        QVERIFY(!backend.walkthroughActive());

        // Shortcuts overlay '?' opens and Escape closes.
        auto *help = window->findChild<QObject *>("help");
        QVERIFY(help);
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void multiModeSortingGroupingPersistenceAndOverview() {
        QTemporaryDir dir;
        omakit::SystemPaths paths = omakit::SystemPaths::systemDefaults();
        paths.homeDir = dir.path();
        paths.stateDir = dir.path() + "/.local/state/omakit";
        paths.backupDir = paths.stateDir + "/backups";

        const QDateTime now = QDateTime::currentDateTimeUtc();

        auto makeSnap = [&]() {
            omakit::ScanSnapshot snap;
            snap.manifest.machine.hostname = "SortBox";
            snap.manifest.machine.omarchyVersion = "4.6.1-1";
            snap.manifest.machine.omarchyChannel = "stable";
            snap.manifest.generatedAt = omakit::formatIsoTimestamp(now);

            omakit::CustomizationItem a;
            a.id = "pkg:tool10";
            a.name = "tool10";
            a.category = "packages";
            a.subcategory = "arch-repo";
            a.source.type = "pacman-arch";
            a.liveStatus = omakit::LiveStatus::Installed;
            a.manifestIndex = 0;
            a.machineCreatedAt = now.addDays(-40);
            a.machineModifiedAt = now.addSecs(-600); // Today (upgraded)
            a.manifestUpdatedAt = now.addDays(-5);
            a.machineTimestampSource = "pacman_log_upgrade";
            a.warnings = {"Requires administrator privileges"};
            a.reinstall.supported = true;
            a.reinstall.requiresElevation = true;
            a.uninstall.supported = true;
            a.uninstall.requiresElevation = true;

            omakit::CustomizationItem b;
            b.id = "config:hypr/bindings.lua";
            b.name = "tool2";
            b.category = "configs";
            b.subcategory = "hypr";
            b.source.type = "config-diff";
            b.liveStatus = omakit::LiveStatus::Differs;
            b.manifestIndex = 1;
            b.machineCreatedAt = now.addDays(-3);
            b.machineModifiedAt = now.addDays(-3); // This Week
            b.manifestUpdatedAt = now.addSecs(-120); // Newest in manifest
            b.machineTimestampSource = "file_mtime";
            b.warnings = {"Modifies Hyprland session config — review before reverting or removing"};
            b.uninstall.supported = true;

            omakit::CustomizationItem c;
            c.id = "pkg:unknown-ts";
            c.name = "alpha-unrecorded";
            c.category = "packages";
            c.subcategory = "aur";
            c.source.type = "pacman-aur";
            c.liveStatus = omakit::LiveStatus::NotInstalled;
            c.manifestIndex = 2;
            // No timestamps set -> must ALWAYS stay pinned to bottom!
            c.reinstall.supported = true;
            c.warnings = {"Requires administrator privileges", "Removed directly without local backup — re-downloadable"};

            snap.manifest.items = {a, b, c};
            return snap;
        };

        FakeFilePicker picker;
        {
            Backend backend(paths, &picker, false);
            backend.loadSnapshotForTesting(makeSnap());

            // Default in This Box: machine_modified descending (Newest First) + groupingEnabled true
            QCOMPARE(backend.sortMode(), QString("machine_modified"));
            QVERIFY(backend.sortDescending());
            QVERIFY(backend.groupingEnabled());

            auto *proxy = static_cast<omakit::ItemFilterProxyModel *>(backend.itemsModel());
            QCOMPARE(proxy->idAt(0), QString("pkg:tool10"));
            QCOMPARE(proxy->idAt(1), QString("config:hypr/bindings.lua"));
            QCOMPARE(proxy->idAt(2), QString("pkg:unknown-ts")); // unknown pinned to bottom

            // Section keys & counts
            QCOMPARE(proxy->data(proxy->index(0, 0), omakit::ItemListModel::SectionGroupKeyRole).toString(), QString("today"));
            QCOMPARE(proxy->data(proxy->index(1, 0), omakit::ItemListModel::SectionGroupKeyRole).toString(), QString("this_week"));
            QCOMPARE(proxy->data(proxy->index(2, 0), omakit::ItemListModel::SectionGroupKeyRole).toString(), QString("unrecorded"));
            QCOMPARE(backend.sectionCount("today"), 1);
            QCOMPARE(backend.sectionCount("unrecorded"), 1);

            // Reverse direction (oldest first): unknown timestamp MUST STILL stay at the bottom!
            backend.toggleSortDirection();
            QVERIFY(!backend.sortDescending());
            QCOMPARE(proxy->idAt(0), QString("config:hypr/bindings.lua"));
            QCOMPARE(proxy->idAt(1), QString("pkg:tool10"));
            QCOMPARE(proxy->idAt(2), QString("pkg:unknown-ts"));

            // machine_added newest first -> tool2 (-3d) before tool10 (-40d), unknown last
            backend.selectSortMode("machine_added");
            QVERIFY(backend.sortDescending());
            QCOMPARE(proxy->idAt(0), QString("config:hypr/bindings.lua"));
            QCOMPARE(proxy->idAt(1), QString("pkg:tool10"));
            QCOMPARE(proxy->idAt(2), QString("pkg:unknown-ts"));

            // manifest_updated newest first -> bindings.lua (-2m) before tool10 (-5d)
            backend.selectSortMode("manifest_updated");
            QCOMPARE(proxy->idAt(0), QString("config:hypr/bindings.lua"));
            QCOMPARE(proxy->idAt(1), QString("pkg:tool10"));

            // Natural name sort: alpha-unrecorded < tool2 < tool10 (numeric mode!)
            backend.selectSortMode("name");
            QVERIFY(!backend.sortDescending());
            QVERIFY(!backend.sortSupportsGrouping());
            QCOMPARE(proxy->idAt(0), QString("pkg:unknown-ts"));
            QCOMPARE(proxy->idAt(1), QString("config:hypr/bindings.lua"));
            QCOMPARE(proxy->idAt(2), QString("pkg:tool10"));

            // Status sort: differs -> not_installed -> installed
            backend.selectSortMode("status");
            QCOMPARE(proxy->idAt(0), QString("config:hypr/bindings.lua"));
            QCOMPARE(proxy->idAt(1), QString("pkg:unknown-ts"));
            QCOMPARE(proxy->idAt(2), QString("pkg:tool10"));

            // High-risk warning distinction: routine admin notice alone is NOT high-risk
            QVERIFY(!proxy->data(proxy->index(2, 0), omakit::ItemListModel::HasHighRiskWarningRole).toBool());
            QVERIFY(proxy->data(proxy->index(0, 0), omakit::ItemListModel::HasHighRiskWarningRole).toBool());

            // Overview summary counts
            const QVariantMap ov = backend.overviewSummary();
            QCOMPARE(ov.value("totalCount").toInt(), 3);
            QCOMPARE(ov.value("changedTodayCount").toInt(), 1);
            QCOMPARE(ov.value("changedThisWeekCount").toInt(), 2);
            QCOMPARE(ov.value("unrecordedCount").toInt(), 1);

            // Disable grouping -> empty sectionGroupKey
            backend.setGroupingEnabled(false);
            QCOMPARE(proxy->data(proxy->index(0, 0), omakit::ItemListModel::SectionGroupKeyRole).toString(), QString());

            // Persist custom sort preference
            backend.selectSortMode("category");
            backend.setGroupingEnabled(false);
        }

        // Second Backend pointing at the same isolated temp stateDir loads saved preferences!
        {
            Backend backend2(paths, &picker, false);
            QCOMPARE(backend2.sortMode(), QString("category"));
            QVERIFY(!backend2.groupingEnabled());
        }
    }

    void phase2CurationHistoryBackupDiffAndLayoutPersistence() {
        QTemporaryDir dir;
        omakit::SystemPaths paths = omakit::SystemPaths::systemDefaults();
        paths.homeDir = dir.path() + "/home";
        paths.stateDir = dir.path() + "/state";
        paths.backupDir = paths.stateDir + "/backups";
        paths.configDir = dir.path() + "/config";
        QDir().mkpath(paths.homeDir + "/.config/hypr");

        const QString cfgFile = paths.homeDir + "/.config/hypr/bindings.lua";
        QVERIFY(write(cfgFile, "bind = SUPER, O, exec, omakit\n"));

        omakit::BackupManager bmgr(paths);
        const auto snapRes = bmgr.createBackup("config:hypr/bindings.lua", "bindings.lua", {cfgFile});
        QVERIFY(snapRes.ok);
        QVERIFY(write(cfgFile, "bind = SUPER, O, exec, changed\n"));

        auto makeSnap = [&]() {
            omakit::ScanSnapshot snap;
            snap.manifest.machine.hostname = "CurateBox";
            omakit::CustomizationItem cfg;
            cfg.id = "config:hypr/bindings.lua";
            cfg.category = "configs";
            cfg.subcategory = "hypr";
            cfg.name = "hypr: bindings.lua";
            cfg.portability = omakit::Portability::Portable;
            cfg.liveStatus = omakit::LiveStatus::Installed;
            cfg.paths = {"~/.config/hypr/bindings.lua"};
            cfg.uninstall.supported = true;
            cfg.uninstall.commands = {"omarchy refresh config hypr/bindings.lua"};
            snap.manifest.items = {cfg};
            return snap;
        };

        FakeFilePicker picker;
        {
            Backend backend(paths, &picker, false);
            backend.loadSnapshotForTesting(makeSnap());

            QCOMPARE(backend.visibleItemCount(), 1);
            QVERIFY(backend.backupsTotalBytes() > 0);

            // Backup diff preview + itemBackups + plainSummary + safetySummary
            const QVariantMap detail = backend.selectedDetail();
            QVERIFY(!detail.value("plainSummary").toString().isEmpty());
            QVERIFY(!detail.value("safetySummary").toMap().value("impactText").toString().isEmpty());
            QCOMPARE(detail.value("itemBackups").toList().size(), 1);

            const QVariantMap bdiff = backend.previewBackupDiff(snapRes.record.backupId);
            QVERIFY(bdiff.value("ok").toBool());
            QCOMPARE(bdiff.value("entries").toList().size(), 1);

            // User curation: note, portability override, ignore toggle
            backend.setItemNote("config:hypr/bindings.lua", "Custom launcher bind");
            backend.setItemPortabilityOverride("config:hypr/bindings.lua", "personal");
            QCOMPARE(backend.selectedDetail().value("userNote").toString(), QString("Custom launcher bind"));
            QCOMPARE(backend.selectedDetail().value("portability").toString(), QString("personal"));
            QCOMPARE(backend.selectedDetail().value("portabilityOverride").toString(), QString("personal"));
            QCOMPARE(backend.selectedDetail().value("originalPortability").toString(), QString("portable"));

            backend.setItemIgnored("config:hypr/bindings.lua", true);
            QCOMPARE(backend.ignoredCount(), 1);
            QCOMPARE(backend.visibleItemCount(), 0); // hidden by default
            backend.setShowIgnored(true);
            QCOMPARE(backend.visibleItemCount(), 1);

            // Layout geometry persistence
            backend.setWindowWidth(1440);
            backend.setWindowHeight(900);
            backend.setSidebarWidth(410);
            backend.setQueueDrawerHeight(300);
        }

        // Reload in fresh Backend instance -> overrides & layout persisted cleanly!
        {
            Backend backend2(paths, &picker, false);
            QCOMPARE(backend2.windowWidth(), 1440);
            QCOMPARE(backend2.windowHeight(), 900);
            QCOMPARE(backend2.sidebarWidth(), 410);
            QCOMPARE(backend2.queueDrawerHeight(), 300);

            backend2.loadSnapshotForTesting(makeSnap());
            QCOMPARE(backend2.ignoredCount(), 1);
            QCOMPARE(backend2.visibleItemCount(), 0);
            backend2.setShowIgnored(true);
            QCOMPARE(backend2.selectedDetail().value("userNote").toString(), QString("Custom launcher bind"));
            QCOMPARE(backend2.selectedDetail().value("portability").toString(), QString("personal"));
        }
    }

    void phase3BackendBundleParityAbsorbAndStackComponents() {
        QTemporaryDir dir;
        omakit::SystemPaths paths = omakit::SystemPaths::systemDefaults();
        paths.homeDir = dir.path() + "/home";
        paths.etcDir = dir.path() + "/etc";
        paths.stateDir = dir.path() + "/state";
        paths.backupDir = paths.stateDir + "/backups";
        paths.configDir = dir.path() + "/config";
        QDir().mkpath(paths.homeDir + "/.config/hypr");
        QVERIFY(write(paths.homeDir + "/.config/hypr/custom.conf", "bind = SUPER, P, exec, foot\n"));

        omakit::ScanSnapshot snap;
        snap.manifest.machine.hostname = "SourceBox";
        snap.manifest.machine.omarchyVersion = "4.6.1-1";
        snap.installedPackages.insert("omarchy", "4.6.1-1");
        snap.installedPackages.insert("ghostty", "1.0-1");

        omakit::CustomizationItem pkg;
        pkg.id = "pkg:ghostty";
        pkg.category = "packages";
        pkg.subcategory = "arch-repo";
        pkg.name = "ghostty";
        pkg.portability = omakit::Portability::Portable;
        pkg.liveStatus = omakit::LiveStatus::Installed;
        pkg.reinstall.supported = true;
        pkg.uninstall.supported = true;
        pkg.checkInstalled = {"pacman_pkg", "ghostty", "installed"};

        omakit::CustomizationItem cfg;
        cfg.id = "config:hypr/custom.conf";
        cfg.category = "configs";
        cfg.subcategory = "hypr";
        cfg.name = "hypr: custom.conf";
        cfg.portability = omakit::Portability::Portable;
        cfg.liveStatus = omakit::LiveStatus::Installed;
        cfg.paths = {"~/.config/hypr/custom.conf"};
        cfg.checkInstalled = {"path_exists", "~/.config/hypr/custom.conf", "file"};
        cfg.configDiff.content = "bind = SUPER, P, exec, foot\n";

        omakit::CompositeStack stack;
        stack.id = "stack:dev-setup";
        stack.name = "Dev Setup";
        stack.summary = "Terminal + Hypr config";
        stack.portability = omakit::Portability::Portable;
        stack.memberIds = {"pkg:ghostty", "config:hypr/custom.conf"};

        snap.manifest.items = {pkg, cfg};
        snap.manifest.stacks = {stack};
        snap.liveItemsById.insert(pkg.id, pkg);
        snap.liveItemsById.insert(cfg.id, cfg);

        FakeFilePicker picker;
        Backend backend(paths, &picker, false);
        backend.loadSnapshotForTesting(snap);

        // Stack detail includes stackComponents
        backend.selectStack("stack:dev-setup");
        const QVariantList comps = backend.selectedDetail().value("stackComponents").toList();
        QCOMPARE(comps.size(), 2);
        QVERIFY(!comps.first().toMap().value("plainSummary").toString().isEmpty());

        // Export readiness + portable bundle export + JSON export
        const QVariantMap ready = backend.exportReadinessSummary(false, false, true);
        QCOMPARE(ready.value("totalExported").toInt(), 2);
        QCOMPARE(ready.value("portableCount").toInt(), 2);

        const QString jsonOut = dir.filePath("exported.json");
        QVERIFY(backend.exportManifestWithOptions(jsonOut, false, false, true));
        QVERIFY(QFileInfo(jsonOut).isFile());

        const QString bundleOut = dir.filePath("exported.omakit-bundle.tar.zst");
        QVERIFY(backend.exportBundle(bundleOut, false, false));
        QVERIFY(QFileInfo(bundleOut).isFile());

        // Simulate second machine missing ghostty + edited custom.conf
        omakit::ScanSnapshot targetSnap;
        targetSnap.manifest.machine.hostname = "TargetBox";
        targetSnap.installedPackages.insert("omarchy", "4.6.1-1");
        QVERIFY(write(paths.homeDir + "/.config/hypr/custom.conf", "bind = SUPER, P, exec, alacritty\n"));
        omakit::CustomizationItem targetCfg = cfg;
        targetCfg.configDiff.content = "bind = SUPER, P, exec, alacritty\n";
        targetCfg.configDiff.sha256 = "different";
        targetSnap.liveItemsById.insert(targetCfg.id, targetCfg);
        backend.loadSnapshotForTesting(targetSnap);

        // Open bundle in Recreate mode
        QVERIFY(backend.openManifestFile(bundleOut));
        QVERIFY(backend.importedMode());
        QVERIFY(backend.isBundleMode());
        QVERIFY(!backend.manifestDirty());

        const QVariantMap parity = backend.paritySummary();
        QCOMPARE(parity.value("totalPortable").toInt(), 2);
        QCOMPARE(parity.value("missingPortable").toInt(), 1);
        QVERIFY(parity.value("percentComplete").toInt() < 100);

        // Absorb live item -> marks manifestDirty; saveOpenManifest clears manifestDirty
        QVERIFY(backend.absorbItemToManifest("config:hypr/custom.conf"));
        QVERIFY(backend.manifestDirty());
        const QString savedJson = dir.filePath("pulled.json");
        QVERIFY(backend.saveOpenManifest(savedJson));
        QVERIFY(!backend.manifestDirty());
        QVERIFY(QFileInfo(savedJson).isFile());

        // Manual checklist generation & export
        const QString md = backend.manualChecklistMarkdown();
        QVERIFY(md.contains("SourceBox"));
        const QString mdPath = dir.filePath("checklist.md");
        QVERIFY(backend.exportManualChecklist(mdPath));
        QVERIFY(QFileInfo(mdPath).isFile());
    }
};

QTEST_MAIN(OmakitTests)
#include "omakit_tests.moc"
