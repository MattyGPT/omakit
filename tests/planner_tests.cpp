#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include <sys/stat.h>
#include <unistd.h>

#include "actionplanner.h"
#include "backupmanager.h"

namespace {

bool writeFile(const QString &path, const QByteArray &content, mode_t mode = 0644) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    if (f.write(content) != content.size())
        return false;
    f.close();
    return ::chmod(QFile::encodeName(path).constData(), mode) == 0;
}

QByteArray readFile(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
}

QString readRawSymlink(const QString &path) {
    QByteArray buf(4096, '\0');
    const ssize_t n = ::readlink(QFile::encodeName(path).constData(), buf.data(), static_cast<size_t>(buf.size()));
    if (n < 0)
        return {};
    buf.truncate(static_cast<qsizetype>(n));
    return QFile::decodeName(buf);
}

mode_t fileMode(const QString &path) {
    struct stat st {};
    if (::lstat(QFile::encodeName(path).constData(), &st) != 0)
        return 0;
    return st.st_mode & 07777;
}

omakit::SystemPaths makeTestPaths(const QTemporaryDir &tmp) {
    omakit::SystemPaths p;
    p.homeDir = tmp.filePath("home");
    p.omarchyShareDir = tmp.filePath("omarchy-share");
    p.etcDir = tmp.filePath("etc");
    p.stateDir = p.homeDir + "/.local/state/omakit";
    p.backupDir = p.stateDir + "/backups";
    p.omarchyBin = "/usr/bin/omarchy";
    p.omarchyBinDir = tmp.filePath("omarchy-bin");
    p.omarchyShellBin = tmp.filePath("omarchy-bin/omarchy-shell");
    p.curatedPkgBin = "/usr/bin/omarchy-pkg-add-curated";
    p.curatedPolicyPath = tmp.filePath("polkit/org.omarchy.pkg-add-curated.policy");
    p.pacmanBin = tmp.filePath("fake-bin/pacman");
    p.yayBin = "/usr/bin/yay";
    p.systemctlBin = "/usr/bin/systemctl";
    p.pkexecBin = "/usr/bin/pkexec";
    p.gitBin = "/usr/bin/git";
    p.miseBin = "mise";
    p.hyprctlBin = "/usr/bin/hyprctl";
    p.xdgSettingsBin = "/usr/bin/xdg-settings";
    p.selfBinaryPath = "/usr/bin/omakit";

    QDir().mkpath(p.homeDir);
    QDir().mkpath(p.omarchyShareDir + "/install");
    QDir().mkpath(p.etcDir);
    QDir().mkpath(p.omarchyBinDir);
    QDir().mkpath(tmp.filePath("fake-bin"));
    return p;
}

QString createFakePacman(const QString &path, const QByteArray &scriptBody) {
    writeFile(path, "#!/bin/bash\n" + scriptBody, 0755);
    return path;
}

} // namespace

class PlannerTests : public QObject {
    Q_OBJECT

private slots:
    void backupAndRestoreRoundTrip() {
        QTemporaryDir tmp;
        const auto paths = makeTestPaths(tmp);
        omakit::BackupManager mgr(paths);

        // 1. Executable script
        const QString scriptPath = paths.homeDir + "/.config/omarchy/hooks/theme-set.d/50-custom";
        QVERIFY(writeFile(scriptPath, "#!/bin/bash\necho custom\n", 0755));

        // 2. Directory tree containing regular file + nested relative symlink
        const QString pluginDir = paths.homeDir + "/.config/omarchy/plugins/user.sample";
        QVERIFY(writeFile(pluginDir + "/manifest.json", "{\"id\":\"user.sample\"}\n", 0640));
        QVERIFY(writeFile(pluginDir + "/sub/data.txt", "nested-content\n", 0600));
        QCOMPARE(::symlink("sub/data.txt", QFile::encodeName(pluginDir + "/rel-link").constData()), 0);

        // 3. Standalone dangling symlink
        const QString danglingLink = paths.homeDir + "/.local/bin/dangling-tool";
        QDir().mkpath(QFileInfo(danglingLink).absolutePath());
        QCOMPARE(::symlink("../does-not-exist/bin", QFile::encodeName(danglingLink).constData()), 0);

        const auto res1 = mgr.createBackup("item:first", "First Snapshot", {scriptPath, pluginDir, danglingLink});
        QVERIFY2(res1.ok, qPrintable(res1.error));
        QVERIFY(!res1.record.backupId.isEmpty());
        QCOMPARE(res1.record.storedRelativePaths.size(), 3);

        // Verify metadata.json schema
        const QJsonObject meta = QJsonDocument::fromJson(readFile(res1.record.backupDir + "/metadata.json")).object();
        QCOMPARE(meta.value("itemId").toString(), QString("item:first"));
        QCOMPARE(meta.value("label").toString(), QString("First Snapshot"));
        QVERIFY(!meta.value("timestamp").toString().isEmpty());
        QCOMPARE(meta.value("entries").toArray().size(), 3);

        // Create a second backup slightly later to verify newest-first ordering
        QTest::qWait(15);
        const auto res2 = mgr.createBackup("item:second", "Second Snapshot", {scriptPath});
        QVERIFY(res2.ok);

        const auto backups = mgr.listBackups();
        QCOMPARE(backups.size(), 2);
        QCOMPARE(backups.at(0).itemId, QString("item:second"));
        QCOMPARE(backups.at(1).itemId, QString("item:first"));

        // Corrupt and delete originals
        QVERIFY(writeFile(scriptPath, "corrupted\n", 0644));
        QVERIFY(QDir(pluginDir).removeRecursively());
        QCOMPARE(::unlink(QFile::encodeName(danglingLink).constData()), 0);

        // Restore first backup by ID
        const auto restored = mgr.restoreBackup(res1.record.backupId);
        QVERIFY2(restored.ok, qPrintable(restored.error));
        QCOMPARE(restored.restoredPaths.size(), 3);

        QCOMPARE(readFile(scriptPath), QByteArray("#!/bin/bash\necho custom\n"));
        QCOMPARE(fileMode(scriptPath), static_cast<mode_t>(0755));
        QCOMPARE(readFile(pluginDir + "/manifest.json"), QByteArray("{\"id\":\"user.sample\"}\n"));
        QCOMPARE(fileMode(pluginDir + "/manifest.json"), static_cast<mode_t>(0640));
        QCOMPARE(readFile(pluginDir + "/sub/data.txt"), QByteArray("nested-content\n"));
        QCOMPARE(fileMode(pluginDir + "/sub/data.txt"), static_cast<mode_t>(0600));
        QCOMPARE(readRawSymlink(pluginDir + "/rel-link"), QString("sub/data.txt"));
        QCOMPARE(readRawSymlink(danglingLink), QString("../does-not-exist/bin"));

        // Also verify restoring by full backupDir path works cleanly
        QVERIFY(QFile::remove(scriptPath));
        const auto restoredByDir = mgr.restoreBackup(res1.record.backupDir);
        QVERIFY2(restoredByDir.ok, qPrintable(restoredByDir.error));
        QCOMPARE(readFile(scriptPath), QByteArray("#!/bin/bash\necho custom\n"));
    }

    void backupPreviewRestoreDiffAndPruning() {
        QTemporaryDir tmp;
        const auto paths = makeTestPaths(tmp);
        omakit::BackupManager mgr(paths);

        const QString cfgPath = paths.homeDir + "/.config/hypr/custom.conf";
        QVERIFY(writeFile(cfgPath, "alpha=1\nbeta=2\nTOKEN=oldsecret999\n"));
        const auto b1 = mgr.createBackup("config:hypr/custom.conf", "Custom Hypr", {cfgPath});
        QVERIFY2(b1.ok, qPrintable(b1.error));
        QVERIFY(b1.record.sizeBytes > 0);

        const auto pIdent = mgr.previewRestoreDiff(b1.record.backupId);
        QVERIFY(pIdent.ok);
        QCOMPARE(pIdent.entries.size(), 1);
        QCOMPARE(pIdent.entries.at(0).status, QString("identical"));

        QVERIFY(writeFile(cfgPath, "alpha=1\nbeta=99\nTOKEN=newsecret888\n"));
        const auto pMod = mgr.previewRestoreDiff(b1.record.backupId);
        QVERIFY(pMod.ok);
        QCOMPARE(pMod.entries.at(0).status, QString("modified"));
        QVERIFY(pMod.totalAdded >= 1 && pMod.totalRemoved >= 1);
        QVERIFY(pMod.entries.at(0).unifiedDiff.contains("-beta=99"));
        QVERIFY(pMod.entries.at(0).unifiedDiff.contains("+beta=2"));
        QVERIFY(!pMod.entries.at(0).unifiedDiff.contains("oldsecret999"));
        QVERIFY(!pMod.entries.at(0).unifiedDiff.contains("newsecret888"));

        QTest::qWait(15);
        const auto b2 = mgr.createBackup("config:hypr/custom.conf", "Snap 2", {cfgPath});
        QTest::qWait(15);
        const auto b3 = mgr.createBackup("config:hypr/custom.conf", "Snap 3", {cfgPath});
        QVERIFY(b2.ok && b3.ok);
        QCOMPARE(mgr.listBackups(0).size(), 3);
        QVERIFY(mgr.totalBackupBytes() >= b1.record.sizeBytes + b2.record.sizeBytes + b3.record.sizeBytes);

        QVERIFY(!mgr.deleteBackup("../etc"));

        const auto pruned = mgr.pruneBackups(1, 0);
        QCOMPARE(pruned.removedCount, 2);
        QVERIFY(pruned.freedBytes > 0);
        QCOMPARE(mgr.listBackups(0).size(), 1);
        QCOMPARE(mgr.listBackups(0).first().backupId, b3.record.backupId);
    }

    void backupGuardsProtectedPathsAndMissingTargets() {
        QTemporaryDir tmp;
        const auto paths = makeTestPaths(tmp);
        omakit::BackupManager mgr(paths);

        // Missing path succeeds without creating a backup directory
        const auto emptyRes = mgr.createBackup("item:missing", "Missing", {paths.homeDir + "/does-not-exist"});
        QVERIFY(emptyRes.ok);
        QVERIFY(emptyRes.record.storedRelativePaths.isEmpty());
        QCOMPARE(mgr.listBackups().size(), 0);

        // Protected /usr/share/omarchy path is refused on backup
        const QString protectedFile = paths.omarchyShareDir + "/config/test.conf";
        QVERIFY(writeFile(protectedFile, "stock\n"));
        const auto refusedBackup = mgr.createBackup("item:stock", "Stock", {protectedFile});
        QVERIFY(!refusedBackup.ok);

        // Crafted metadata attempting to overwrite /usr/share/omarchy is refused on restore
        const QString badBackupDir = paths.backupDir + "/20260101T000000000Z-evil";
        QVERIFY(writeFile(badBackupDir + "/files/000-test.conf", "pwned\n"));
        const QJsonObject evilMeta{
            {"version", 1},
            {"backupId", "20260101T000000000Z-evil"},
            {"timestamp", "2026-01-01T00:00:00.000Z"},
            {"itemId", "evil"},
            {"entries",
             QJsonArray{QJsonObject{
                 {"originalPath", protectedFile},
                 {"backupRelPath", "files/000-test.conf"},
                 {"isDir", false},
                 {"isSymlink", false},
             }}},
        };
        QVERIFY(writeFile(badBackupDir + "/metadata.json", QJsonDocument(evilMeta).toJson()));
        const auto evilRestore = mgr.restoreBackup("20260101T000000000Z-evil");
        QVERIFY(!evilRestore.ok);
        QCOMPARE(readFile(protectedFile), QByteArray("stock\n"));

        // Path traversal in backupId is refused
        QVERIFY(!mgr.restoreBackup("../outside").ok);
    }

    void curatedRepoBatchingAndAurTerminalFallback() {
        QTemporaryDir tmp;
        const auto paths = makeTestPaths(tmp);
        QVERIFY(writeFile(paths.curatedPolicyPath,
                          "<policyconfig>\n"
                          "  <annotate key=\"org.freedesktop.policykit.exec.argv1\">claude-code</annotate>\n"
                          "  <annotate key=\"org.freedesktop.policykit.exec.argv1\">lmstudio-bin</annotate>\n"
                          "</policyconfig>\n"));
        createFakePacman(paths.pacmanBin,
                         "if [[ $1 == -Rs ]]; then\n"
                         "  for arg in \"$@\"; do [[ $arg != -* && $arg != '%n' ]] && echo \"$arg\"; done\n"
                         "  exit 0\n"
                         "fi\n"
                         "exit 1\n");

        omakit::ActionPlanner planner(paths);
        QVERIFY(planner.isCuratedPackage("claude-code"));
        QVERIFY(!planner.isCuratedPackage("vivaldi"));

        omakit::ScanSnapshot live;
        omakit::ManifestDocument doc;

        auto makePkg = [](const QString &name, const QString &subcat) {
            omakit::CustomizationItem it;
            it.id = "pkg:" + name;
            it.category = "packages";
            it.subcategory = subcat;
            it.name = name;
            return it;
        };

        // Curated package uses passwordless omarchy-pkg-add-curated
        const auto curatedPlan = planner.planItem(makePkg("claude-code", "omarchy-repo"), omakit::ActionKind::Install, live, doc);
        QCOMPARE(curatedPlan.steps.size(), 1);
        QCOMPARE(curatedPlan.steps.at(0).program, paths.curatedPkgBin);
        QCOMPARE(curatedPlan.steps.at(0).arguments, QStringList{"claude-code"});
        QVERIFY(!curatedPlan.steps.at(0).requiresElevation);

        // Batch 3 repo installs into ONE pkexec pacman -S step + 2 AUR into ONE yay step
        const auto p1 = planner.planItem(makePkg("vivaldi", "arch-repo"), omakit::ActionKind::Install, live, doc);
        const auto p2 = planner.planItem(makePkg("ghostty", "arch-repo"), omakit::ActionKind::Install, live, doc);
        const auto p3 = planner.planItem(makePkg("btop", "arch-repo"), omakit::ActionKind::Install, live, doc);
        const auto a1 = planner.planItem(makePkg("antigravity-ide", "aur"), omakit::ActionKind::Install, live, doc);
        const auto a2 = planner.planItem(makePkg("backup-tool-bin", "aur"), omakit::ActionKind::Install, live, doc);

        const auto combined = planner.combineAndOptimize({curatedPlan, p1, p2, p3, a1, a2});
        QCOMPARE(combined.steps.size(), 3);
        // Step 0: curated (rank 1)
        QCOMPARE(combined.steps.at(0).program, paths.curatedPkgBin);
        // Step 1: batched repo pacman -S (rank 2)
        QCOMPARE(combined.steps.at(1).program, paths.pkexecBin);
        QCOMPARE(combined.steps.at(1).arguments,
                 (QStringList{paths.pacmanBin, "-S", "--noconfirm", "--needed", "--", "vivaldi", "ghostty", "btop"}));
        QVERIFY(combined.steps.at(1).requiresElevation);
        QVERIFY(combined.steps.at(1).isPacmanTransaction);
        // Step 2: batched AUR yay -S with --pkexec-pacman + floating terminal fallback (rank 3)
        QCOMPARE(combined.steps.at(2).program, paths.yayBin);
        QVERIFY(combined.steps.at(2).arguments.contains("--pkexec-pacman"));
        QVERIFY(combined.steps.at(2).arguments.contains("antigravity-ide"));
        QVERIFY(combined.steps.at(2).arguments.contains("backup-tool-bin"));
        QVERIFY(combined.steps.at(2).terminalFallbackCommand.contains("omarchy-launch-floating-terminal-with-presentation"));
        QVERIFY(combined.steps.at(2).terminalFallbackCommand.contains("yay -S --needed --"));

        // Batch 2 repo drops into ONE pkexec pacman -Rns step
        const auto r1 = planner.planItem(makePkg("vivaldi", "arch-repo"), omakit::ActionKind::Uninstall, live, doc);
        const auto r2 = planner.planItem(makePkg("btop", "arch-repo"), omakit::ActionKind::Uninstall, live, doc);
        const auto dropCombined = planner.combineAndOptimize({r1, r2});
        QCOMPARE(dropCombined.steps.size(), 1);
        QCOMPARE(dropCombined.steps.at(0).program, paths.pkexecBin);
        QCOMPARE(dropCombined.steps.at(0).arguments,
                 (QStringList{paths.pacmanBin, "-Rns", "--noconfirm", "--", "vivaldi", "btop"}));
        QVERIFY(dropCombined.steps.at(0).isDestructive);
        QVERIFY(dropCombined.steps.at(0).isPacmanTransaction);
    }

    void preDropCascadeProtectionBlocksStockBase() {
        QTemporaryDir tmp;
        const auto paths = makeTestPaths(tmp);
        QVERIFY(writeFile(paths.omarchyShareDir + "/install/omarchy-base.packages", "hyprland\nfoot\nomarchy-base-tool\n"));

        createFakePacman(paths.pacmanBin,
                         "if [[ $1 == -Rs ]]; then\n"
                         "  if [[ $* == *danger-cascade* ]]; then\n"
                         "    echo danger-cascade\n"
                         "    echo omarchy-base-tool\n"
                         "    exit 0\n"
                         "  elif [[ $* == *dep-breaker* ]]; then\n"
                         "    echo \"error: failed to prepare transaction (could not satisfy dependencies)\" >&2\n"
                         "    echo \":: removing dep-breaker breaks dependency 'dep-breaker' required by hyprland\" >&2\n"
                         "    exit 1\n"
                         "  else\n"
                         "    echo safe-extra\n"
                         "    exit 0\n"
                         "  fi\n"
                         "fi\n"
                         "exit 1\n");

        omakit::ActionPlanner planner(paths);
        omakit::ScanSnapshot live;
        live.stockBasePackages = {"hyprland", "foot", "omarchy-base-tool"};
        omakit::ManifestDocument doc;

        omakit::CustomizationItem cascadePkg;
        cascadePkg.id = "pkg:danger-cascade";
        cascadePkg.category = "packages";
        cascadePkg.name = "danger-cascade";

        const auto blocked1 = planner.planItem(cascadePkg, omakit::ActionKind::Uninstall, live, doc);
        QVERIFY(blocked1.blockedByStockBase);
        QVERIFY(!blocked1.automated);
        QVERIFY(blocked1.cascadeRemovals.contains("omarchy-base-tool"));
        QCOMPARE(blocked1.steps.size(), 1);
        QVERIFY(blocked1.steps.at(0).manual);

        omakit::CustomizationItem breakerPkg;
        breakerPkg.id = "pkg:dep-breaker";
        breakerPkg.category = "packages";
        breakerPkg.name = "dep-breaker";

        const auto blocked2 = planner.planItem(breakerPkg, omakit::ActionKind::Uninstall, live, doc);
        QVERIFY(blocked2.blockedByStockBase);
        QVERIFY(!blocked2.automated);
        QVERIFY(blocked2.steps.at(0).manual);

        omakit::CustomizationItem safePkg;
        safePkg.id = "pkg:safe-extra";
        safePkg.category = "packages";
        safePkg.name = "safe-extra";

        const auto allowed = planner.planItem(safePkg, omakit::ActionKind::Uninstall, live, doc);
        QVERIFY(!allowed.blockedByStockBase);
        QVERIFY(allowed.automated);
        QCOMPARE(allowed.steps.size(), 1);
        QVERIFY(!allowed.steps.at(0).manual);
        QCOMPARE(allowed.steps.at(0).arguments,
                 (QStringList{paths.pacmanBin, "-Rns", "--noconfirm", "--", "safe-extra"}));
    }

    void activeBarAndThemeSafeRevertOrderAndNonActiveGitTheme() {
        QTemporaryDir tmp;
        const auto paths = makeTestPaths(tmp);
        QVERIFY(writeFile(paths.homeDir + "/.config/omarchy/shell.json",
                          "{\"bar\":{\"id\":\"yakumy.station\",\"position\":\"top\"}}\n"));

        omakit::ActionPlanner planner(paths);
        omakit::ScanSnapshot live;
        live.defaults.insert("theme", "afterburn-phantom");
        omakit::ManifestDocument doc;

        // 1. Removing active bar host prepends `omarchy bar defaults`
        omakit::CustomizationItem barPlugin;
        barPlugin.id = "plugin:yakumy.station";
        barPlugin.category = "plugins";
        barPlugin.subcategory = "git-plugin";
        barPlugin.name = "Station Bar";
        barPlugin.active = true;

        const auto barUninstall = planner.planItem(barPlugin, omakit::ActionKind::Uninstall, live, doc);
        QCOMPARE(barUninstall.steps.size(), 2);
        QCOMPARE(barUninstall.steps.at(0).program, paths.omarchyBin);
        QCOMPARE(barUninstall.steps.at(0).arguments, (QStringList{"bar", "defaults"}));
        QCOMPARE(barUninstall.steps.at(1).arguments, (QStringList{"plugin", "remove", "yakumy.station", "--yes"}));
        QVERIFY(!barUninstall.backupPaths.isEmpty());

        // 2. Removing active theme prepends `omarchy theme set tokyo-night`
        omakit::CustomizationItem activeTheme;
        activeTheme.id = "theme:afterburn-phantom";
        activeTheme.category = "themes";
        activeTheme.subcategory = "git-theme";
        activeTheme.name = "afterburn-phantom";
        activeTheme.active = true;

        const auto themeUninstall = planner.planItem(activeTheme, omakit::ActionKind::Uninstall, live, doc);
        QCOMPARE(themeUninstall.steps.size(), 2);
        QCOMPARE(themeUninstall.steps.at(0).arguments, (QStringList{"theme", "set", "tokyo-night"}));
        QCOMPARE(themeUninstall.steps.at(1).arguments, (QStringList{"theme", "remove", "afterburn-phantom"}));
        QVERIFY(!themeUninstall.backupPaths.isEmpty());

        // 3. Installing NON-active git theme validates URL & clones directly WITHOUT switching active theme
        omakit::CustomizationItem inactiveTheme;
        inactiveTheme.id = "theme:nord-extra";
        inactiveTheme.category = "themes";
        inactiveTheme.subcategory = "git-theme";
        inactiveTheme.name = "nord-extra";
        inactiveTheme.active = false;
        inactiveTheme.source.type = "git-theme";
        inactiveTheme.source.url = "https://github.com/example/omarchy-nord-extra-theme.git";

        const auto nonActiveInstall = planner.planItem(inactiveTheme, omakit::ActionKind::Install, live, doc);
        QCOMPARE(nonActiveInstall.steps.size(), 2);
        QVERIFY(nonActiveInstall.steps.at(0).program.endsWith("omarchy-git-url-check"));
        QCOMPARE(nonActiveInstall.steps.at(1).program, paths.gitBin);
        QCOMPARE(nonActiveInstall.steps.at(1).arguments.at(0), QString("clone"));
        for (const auto &s : nonActiveInstall.steps)
            QVERIFY(!s.commandPreview.contains("theme set"));

        // 4. Installing ACTIVE git theme appends `omarchy theme set`
        inactiveTheme.active = true;
        const auto activeInstall = planner.planItem(inactiveTheme, omakit::ActionKind::Install, live, doc);
        QCOMPARE(activeInstall.steps.size(), 3);
        QCOMPARE(activeInstall.steps.at(2).arguments, (QStringList{"theme", "set", "nord-extra"}));

        // 4b. Legacy manifest with active=true but manifestStatus="installed" must NOT switch active theme
        inactiveTheme.manifestStatus = "installed";
        const auto legacyNonActiveInstall = planner.planItem(inactiveTheme, omakit::ActionKind::Install, live, doc);
        QCOMPARE(legacyNonActiveInstall.steps.size(), 2);
        for (const auto &s : legacyNonActiveInstall.steps)
            QVERIFY(!s.commandPreview.contains("theme set"));
        inactiveTheme.manifestStatus.clear();

        // 5. Git URL safety checks reject remote helpers and option injection
        QVERIFY(!omakit::ActionPlanner::isSafeGitUrl("ext::sh -c id"));
        QVERIFY(!omakit::ActionPlanner::isSafeGitUrl("-u/tmp/evil"));
        QVERIFY(!omakit::ActionPlanner::isSafeGitUrl("fd::17/foo"));
        QVERIFY(omakit::ActionPlanner::isSafeGitUrl("https://github.com/example/repo.git"));
        QVERIFY(omakit::ActionPlanner::isSafeGitUrl("git@github.com:example/repo.git"));

        inactiveTheme.source.url = "ext::sh -c touch /tmp/pwn";
        const auto evilThemePlan = planner.planItem(inactiveTheme, omakit::ActionKind::Install, live, doc);
        QVERIFY(!evilThemePlan.automated);
        QVERIFY(evilThemePlan.steps.at(0).manual);
    }

    void compositeStackReverseUninstallExcludesSharedPackages() {
        QTemporaryDir tmp;
        const auto paths = makeTestPaths(tmp);
        createFakePacman(paths.pacmanBin,
                         "if [[ $1 == -Rs ]]; then\n"
                         "  for arg in \"$@\"; do [[ $arg != -* && $arg != '%n' ]] && echo \"$arg\"; done\n"
                         "  exit 0\n"
                         "fi\n"
                         "exit 1\n");

        omakit::ActionPlanner planner(paths);
        omakit::ScanSnapshot live;
        live.stockBasePackages = {"hyprland", "foot"};
        live.installedPackages.insert("lmstudio-bin", "1.0");
        live.installedPackages.insert("unpaper", "7.0");
        live.installedPackages.insert("opencode", "1.0");

        // Create custom user unit file so uninstall exercises full service teardown
        const QString userUnit = paths.homeDir + "/.config/systemd/user/doc-filer.service";
        QVERIFY(writeFile(userUnit, "[Unit]\nDescription=Doc Filer\n"));

        omakit::ManifestDocument doc;

        auto addItem = [&](const omakit::CustomizationItem &it) { doc.items.append(it); };

        omakit::CustomizationItem pkgUnpaper;
        pkgUnpaper.id = "pkg:unpaper";
        pkgUnpaper.category = "packages";
        pkgUnpaper.subcategory = "arch-repo";
        pkgUnpaper.name = "unpaper";
        addItem(pkgUnpaper);

        omakit::CustomizationItem pkgShared;
        pkgShared.id = "pkg:lmstudio-bin";
        pkgShared.category = "packages";
        pkgShared.subcategory = "omarchy-repo";
        pkgShared.name = "lmstudio-bin";
        addItem(pkgShared);

        omakit::CustomizationItem pkgStock;
        pkgStock.id = "pkg:hyprland";
        pkgStock.category = "packages";
        pkgStock.subcategory = "arch-repo";
        pkgStock.name = "hyprland";
        addItem(pkgStock);

        omakit::CustomizationItem svc;
        svc.id = "service:user/doc-filer.service";
        svc.category = "services";
        svc.subcategory = "user";
        svc.name = "doc-filer.service";
        svc.paths = {"~/.config/systemd/user/doc-filer.service"};
        addItem(svc);

        omakit::CustomizationItem hook;
        hook.id = "hook:theme-set.d/50-doc-filer";
        hook.category = "hooks";
        hook.name = "theme-set.d/50-doc-filer";
        hook.paths = {"~/.config/omarchy/hooks/theme-set.d/50-doc-filer"};
        QVERIFY(writeFile(paths.homeDir + "/.config/omarchy/hooks/theme-set.d/50-doc-filer", "#!/bin/bash\n", 0755));
        addItem(hook);

        omakit::CustomizationItem theme;
        theme.id = "theme:doc-dark";
        theme.category = "themes";
        theme.subcategory = "git-theme";
        theme.name = "doc-dark";
        theme.active = false;
        theme.source.type = "git-theme";
        theme.source.url = "https://github.com/example/omarchy-doc-dark-theme.git";
        addItem(theme);

        omakit::CustomizationItem defBrowser;
        defBrowser.id = "default:browser";
        defBrowser.category = "defaults";
        defBrowser.subcategory = "browser";
        defBrowser.name = "Default Browser";
        defBrowser.source.current = "vivaldi-stable.desktop";
        addItem(defBrowser);

        omakit::CustomizationItem etcRule;
        etcRule.id = "etc:/etc/udev/rules.d/99-usb-scanner.rules";
        etcRule.category = "system";
        etcRule.subcategory = "etc-file";
        etcRule.name = "99-usb-scanner.rules";
        etcRule.paths = {"/etc/udev/rules.d/99-usb-scanner.rules"};
        addItem(etcRule);

        omakit::CompositeStack otherStack;
        otherStack.id = "stack:local-ai-assistant";
        otherStack.name = "Local AI Assistant";
        otherStack.liveStatus = omakit::LiveStatus::Installed;
        otherStack.installedMemberCount = 2;
        otherStack.memberIds = {"pkg:lmstudio-bin", "pkg:opencode"};
        doc.stacks.append(otherStack);

        omakit::CompositeStack targetStack;
        targetStack.id = "stack:doc-scanner-filer";
        targetStack.name = "Doc Scanner Filer";
        targetStack.liveStatus = omakit::LiveStatus::Installed;
        targetStack.installedMemberCount = 5;
        targetStack.memberIds = {
            "default:browser",
            "service:user/doc-filer.service",
            "hook:theme-set.d/50-doc-filer",
            "theme:doc-dark",
            "pkg:unpaper",
            "pkg:lmstudio-bin",
            "pkg:hyprland",
            "etc:/etc/udev/rules.d/99-usb-scanner.rules",
        };
        doc.stacks.append(targetStack);

        // 1. Install plan ordering: repo pkgs -> themes -> hooks -> services -> defaults -> manual
        const auto installPlan = planner.planStack(targetStack, omakit::ActionKind::Install, live, doc);
        QVERIFY(installPlan.automated);
        auto findIndex = [](const omakit::ActionPlan &p, const QString &needle) {
            for (int i = 0; i < p.steps.size(); ++i)
                if (p.steps.at(i).commandPreview.contains(needle))
                    return i;
            return -1;
        };
        const int iPkg = findIndex(installPlan, "-S --noconfirm --needed");
        const int iTheme = findIndex(installPlan, "git clone");
        const int iHook = findIndex(installPlan, "hook install");
        const int iSvc = findIndex(installPlan, "enable --now");
        const int iDef = findIndex(installPlan, "xdg-settings set default-web-browser");
        QVERIFY(iPkg >= 0 && iTheme > iPkg && iHook > iTheme && iSvc > iHook && iDef > iSvc);

        // 2. Uninstall plan: strict reverse order AND shared/stock packages EXCLUDED!
        const auto uninstallPlan = planner.planStack(targetStack, omakit::ActionKind::Uninstall, live, doc);
        QVERIFY(uninstallPlan.automated);
        const int uDef = findIndex(uninstallPlan, "default browser chrome");
        const int uSvc = findIndex(uninstallPlan, "disable --now");
        const int uHook = findIndex(uninstallPlan, "50-doc-filer");
        const int uTheme = findIndex(uninstallPlan, "theme remove doc-dark");
        const int uPkg = findIndex(uninstallPlan, "-Rns --noconfirm");
        QVERIFY(uDef >= 0 && uSvc > uDef && uHook > uSvc && uTheme > uHook && uPkg > uHook && uPkg > uTheme);

        // Verify `unpaper` IS removed, while shared `lmstudio-bin` and stock `hyprland` are EXCLUDED!
        const QString pkgCmd = uninstallPlan.steps.at(uPkg).commandPreview;
        QVERIFY(pkgCmd.contains("unpaper"));
        QVERIFY(!pkgCmd.contains("lmstudio-bin"));
        QVERIFY(!pkgCmd.contains("hyprland"));

        bool warnedShared = false;
        bool warnedStock = false;
        for (const QString &w : uninstallPlan.warnings) {
            if (w.contains("lmstudio-bin") && w.contains("Local AI Assistant"))
                warnedShared = true;
            if (w.contains("hyprland") && w.contains("stock"))
                warnedStock = true;
        }
        QVERIFY(warnedShared);
        QVERIFY(warnedStock);
    }

    void etcStockHooksUnitsAndPacmanOwnedGuardrails() {
        QTemporaryDir tmp;
        const auto paths = makeTestPaths(tmp);
        createFakePacman(paths.pacmanBin,
                         "if [[ $1 == -Qo && $* == *owned-bin* ]]; then\n"
                         "  echo '/tmp/owned-bin is owned by foo-pkg 1.0-1'\n"
                         "  exit 0\n"
                         "fi\n"
                         "exit 1\n");

        omakit::ActionPlanner planner(paths);
        omakit::ScanSnapshot live;
        omakit::ManifestDocument doc;

        // 1. /etc/fstab strictly manual for both install & uninstall
        omakit::CustomizationItem fstab;
        fstab.id = "fstab:/mnt/nas";
        fstab.category = "system";
        fstab.subcategory = "fstab";
        fstab.name = "NAS Mount";
        fstab.paths = {"/etc/fstab"};
        QVERIFY(!planner.planItem(fstab, omakit::ActionKind::Install, live, doc).automated);
        QVERIFY(!planner.planItem(fstab, omakit::ActionKind::Uninstall, live, doc).automated);

        // 2. Stock hooks refused
        omakit::CustomizationItem stockHook;
        stockHook.id = "hook:theme-set.d/10-owe-sync";
        stockHook.category = "hooks";
        stockHook.name = "10-owe-sync";
        const auto hookPlan = planner.planItem(stockHook, omakit::ActionKind::Uninstall, live, doc);
        QVERIFY(!hookPlan.automated);
        QVERIFY(hookPlan.steps.at(0).manual);

        // 3. Stock user and system units refused
        omakit::CustomizationItem stockUserUnit;
        stockUserUnit.id = "service:user/pipewire.socket";
        stockUserUnit.category = "services";
        stockUserUnit.subcategory = "user";
        stockUserUnit.name = "pipewire.socket";
        QVERIFY(!planner.planItem(stockUserUnit, omakit::ActionKind::Uninstall, live, doc).automated);
        QVERIFY(!planner.planItem(stockUserUnit, omakit::ActionKind::Disable, live, doc).automated);

        omakit::CustomizationItem stockSysUnit;
        stockSysUnit.id = "service:system/sddm.service";
        stockSysUnit.category = "services";
        stockSysUnit.subcategory = "system";
        stockSysUnit.name = "sddm.service";
        QVERIFY(!planner.planItem(stockSysUnit, omakit::ActionKind::Uninstall, live, doc).automated);

        // 4. Pacman-owned binary refused
        const QString ownedBin = paths.homeDir + "/.local/bin/owned-bin";
        QVERIFY(writeFile(ownedBin, "#!/bin/sh\n", 0755));
        omakit::CustomizationItem binItem;
        binItem.id = "binary:owned-bin";
        binItem.category = "binaries";
        binItem.name = "owned-bin";
        binItem.paths = {ownedBin};
        const auto binPlan = planner.planItem(binItem, omakit::ActionKind::Uninstall, live, doc);
        QVERIFY(!binPlan.automated);
        QVERIFY(binPlan.steps.at(0).manual);

        // 5. /opt/* external software strictly manual on uninstall
        omakit::CustomizationItem optItem;
        optItem.id = "external:piavpn";
        optItem.category = "external_software";
        optItem.subcategory = "opt";
        optItem.name = "PIA VPN";
        optItem.paths = {"/opt/piavpn"};
        QVERIFY(!planner.planItem(optItem, omakit::ActionKind::Uninstall, live, doc).automated);

        // 6. Stock-backed Hyprland config reverts via `omarchy refresh config` + `hyprctl reload`
        QVERIFY(writeFile(paths.omarchyShareDir + "/config/hypr/bindings.lua", "-- stock\n"));
        omakit::CustomizationItem hyprCfg;
        hyprCfg.id = "config:hypr/bindings.lua";
        hyprCfg.category = "configs";
        hyprCfg.name = "hypr: bindings.lua";
        hyprCfg.paths = {"~/.config/hypr/bindings.lua"};
        QVERIFY(!planner.planItem(hyprCfg, omakit::ActionKind::Install, live, doc).automated);
        const auto hyprRevert = planner.planItem(hyprCfg, omakit::ActionKind::Uninstall, live, doc);
        QVERIFY(hyprRevert.automated);
        QCOMPARE(hyprRevert.steps.size(), 2);
        QCOMPARE(hyprRevert.steps.at(0).arguments, (QStringList{"refresh", "config", "hypr/bindings.lua"}));
        QCOMPARE(hyprRevert.steps.at(1).program, paths.hyprctlBin);
        QCOMPARE(hyprRevert.steps.at(1).arguments, QStringList{"reload"});
    }

    void phase3SafeUserPayloadApplyFlatpakDropinFontAndRefusal() {
        QTemporaryDir tmp;
        auto paths = makeTestPaths(tmp);
        omakit::ActionPlanner planner(paths);
        omakit::ScanSnapshot live;
        omakit::ManifestDocument doc;

        // 1. User config with embedded content -> atomic payload write + hyprctl reload + auto-backup
        omakit::CustomizationItem cfg;
        cfg.id = "config:hypr/custom.conf";
        cfg.category = "configs";
        cfg.subcategory = "hypr";
        cfg.name = "hypr: custom.conf";
        cfg.paths = {"~/.config/hypr/custom.conf"};
        cfg.configDiff.content = "bind = SUPER, G, exec, ghostty\n";
        const auto cfgPlan = planner.planItem(cfg, omakit::ActionKind::Install, live, doc);
        QVERIFY(cfgPlan.automated);
        QCOMPARE(cfgPlan.steps.size(), 2);
        QCOMPARE(cfgPlan.steps.at(0).program, QStringLiteral("omakit:write-payload"));
        QCOMPARE(cfgPlan.steps.at(0).payloadWrites.size(), 1);
        QCOMPARE(cfgPlan.steps.at(0).payloadWrites.at(0).mode, 0644);
        QCOMPARE(cfgPlan.steps.at(0).backupPaths.size(), 1);
        QCOMPARE(cfgPlan.steps.at(1).program, paths.hyprctlBin);

        // 2. User config with stock base + unifiedDiff -> patchBaseFile payload op
        const QString stockFile = paths.omarchyShareDir + "/config/foot/foot.ini";
        QVERIFY(writeFile(stockFile, "font=mono\nsize=10\n"));
        omakit::CustomizationItem patchedCfg;
        patchedCfg.id = "config:foot/foot.ini";
        patchedCfg.category = "configs";
        patchedCfg.subcategory = "foot";
        patchedCfg.name = "foot: foot.ini";
        patchedCfg.paths = {"~/.config/foot/foot.ini"};
        patchedCfg.configDiff.stockPath = stockFile;
        patchedCfg.configDiff.unifiedDiff = "--- stock\n+++ user\n@@ -1,2 +1,2 @@\n font=mono\n-size=10\n+size=12\n";
        const auto patchPlan = planner.planItem(patchedCfg, omakit::ActionKind::Install, live, doc);
        QVERIFY(patchPlan.automated);
        QCOMPARE(patchPlan.steps.size(), 2);
        QCOMPARE(patchPlan.steps.at(0).payloadWrites.at(0).patchBaseFile, stockFile);
        QVERIFY(!patchPlan.steps.at(0).payloadWrites.at(0).unifiedDiff.isEmpty());

        // 3. Hook payload preserves executable mode 0755
        omakit::CustomizationItem hook;
        hook.id = "hook:theme-set.d/50-sync";
        hook.category = "hooks";
        hook.name = "theme-set.d/50-sync";
        hook.paths = {"~/.config/omarchy/hooks/theme-set.d/50-sync"};
        omakit::PayloadFile hpf;
        hpf.targetPath = "~/.config/omarchy/hooks/theme-set.d/50-sync";
        hpf.content = "#!/bin/sh\necho hi\n";
        hpf.mode = 0755;
        hook.payloadFiles = {hpf};
        const auto hookPlan = planner.planItem(hook, omakit::ActionKind::Install, live, doc);
        QVERIFY(hookPlan.automated);
        QCOMPARE(hookPlan.steps.size(), 1);
        QCOMPARE(hookPlan.steps.at(0).payloadWrites.at(0).mode, 0755);

        // 4. Payload targeting /etc MUST be strictly refused
        omakit::CustomizationItem evilCfg;
        evilCfg.id = "config:evil/etc";
        evilCfg.category = "configs";
        evilCfg.name = "evil";
        omakit::PayloadFile epf;
        epf.targetPath = "/etc/evil.conf";
        epf.content = "nope=1\n";
        evilCfg.payloadFiles = {epf};
        const auto evilPlan = planner.planItem(evilCfg, omakit::ActionKind::Install, live, doc);
        QVERIFY(!evilPlan.automated);
        QVERIFY(!evilPlan.warnings.isEmpty());

        // 5. Flatpak install/uninstall are unprivileged
        omakit::CustomizationItem fp;
        fp.id = "flatpak:org.mozilla.firefox";
        fp.category = "packages";
        fp.subcategory = "flatpak";
        fp.name = "Firefox";
        fp.source.type = "flatpak";
        fp.source.repo = "flathub";
        const auto fpInst = planner.planItem(fp, omakit::ActionKind::Install, live, doc);
        QVERIFY(fpInst.automated);
        QCOMPARE(fpInst.elevatedStepCount, 0);
        QCOMPARE(fpInst.steps.at(0).arguments,
                 (QStringList{"install", "-y", "--noninteractive", "flathub", "org.mozilla.firefox"}));
        const auto fpRm = planner.planItem(fp, omakit::ActionKind::Uninstall, live, doc);
        QVERIFY(fpRm.automated);
        QCOMPARE(fpRm.elevatedStepCount, 0);
        QCOMPARE(fpRm.steps.at(0).arguments,
                 (QStringList{"uninstall", "-y", "--noninteractive", "org.mozilla.firefox"}));

        // 6. User systemd drop-in vs system systemd drop-in
        omakit::CustomizationItem uDrop;
        uDrop.id = "service-dropin:user/waybar.service.d/override.conf";
        uDrop.category = "services";
        uDrop.subcategory = "user-dropin";
        uDrop.name = "waybar.service.d/override.conf";
        uDrop.paths = {"~/.config/systemd/user/waybar.service.d/override.conf"};
        uDrop.configDiff.content = "[Service]\nRestart=always\n";
        const auto uDropInst = planner.planItem(uDrop, omakit::ActionKind::Install, live, doc);
        QVERIFY(uDropInst.automated);
        QCOMPARE(uDropInst.steps.size(), 2);
        QCOMPARE(uDropInst.steps.at(1).arguments, (QStringList{"--user", "daemon-reload"}));

        omakit::CustomizationItem sDrop;
        sDrop.id = "service-dropin:system/fprintd.service.d/override.conf";
        sDrop.category = "services";
        sDrop.subcategory = "system-dropin";
        sDrop.source.type = "etc-file";
        sDrop.paths = {"/etc/systemd/system/fprintd.service.d/override.conf"};
        QVERIFY(!planner.planItem(sDrop, omakit::ActionKind::Install, live, doc).automated);
        QVERIFY(!planner.planItem(sDrop, omakit::ActionKind::Uninstall, live, doc).automated);

        // 7. User font install & uninstall invoke fc-cache -f
        omakit::CustomizationItem font;
        font.id = "font:my-font";
        font.category = "fonts";
        font.subcategory = "user-font";
        font.name = "MyFont";
        font.paths = {"~/.local/share/fonts/MyFont"};
        omakit::PayloadFile fpf;
        fpf.targetPath = "~/.local/share/fonts/MyFont/MyFont.ttf";
        fpf.content = "TTFDATA";
        font.payloadFiles = {fpf};
        const auto fInst = planner.planItem(font, omakit::ActionKind::Install, live, doc);
        QVERIFY(fInst.automated);
        QCOMPARE(fInst.steps.size(), 2);
        QCOMPARE(fInst.steps.at(1).program, QStringLiteral("/usr/bin/fc-cache"));
        const auto fRm = planner.planItem(font, omakit::ActionKind::Uninstall, live, doc);
        QVERIFY(fRm.automated);
        QCOMPARE(fRm.steps.size(), 2);
        QCOMPARE(fRm.steps.at(1).program, QStringLiteral("/usr/bin/fc-cache"));

        // 8. Regression: combineAndOptimize & planStack MUST preserve all distinct payload writes
        // while still deduplicating identical reload steps (e.g., two hypr configs -> 1 hyprctl reload).
        omakit::CustomizationItem cfgA;
        cfgA.id = "config:ghostty/config";
        cfgA.category = "configs";
        cfgA.subcategory = "ghostty";
        cfgA.name = "ghostty: config";
        cfgA.paths = {"~/.config/ghostty/config"};
        cfgA.configDiff.content = "font-size = 13\n";

        omakit::CustomizationItem cfgB;
        cfgB.id = "config:hypr/bindings.lua";
        cfgB.category = "configs";
        cfgB.subcategory = "hypr";
        cfgB.name = "hypr: bindings.lua";
        cfgB.paths = {"~/.config/hypr/bindings.lua"};
        cfgB.configDiff.content = "bind = SUPER, T, exec, ghostty\n";

        omakit::CustomizationItem cfgC;
        cfgC.id = "config:hypr/looknfeel.conf";
        cfgC.category = "configs";
        cfgC.subcategory = "hypr";
        cfgC.name = "hypr: looknfeel.conf";
        cfgC.paths = {"~/.config/hypr/looknfeel.conf"};
        cfgC.configDiff.content = "general { gaps_in = 4 }\n";

        omakit::ManifestDocument stackDoc;
        stackDoc.items = {cfgA, cfgB, cfgC};
        omakit::CompositeStack kit;
        kit.id = "stack:dev-terminal-kit";
        kit.name = "Dev Terminal Kit";
        kit.memberIds = {cfgA.id, cfgB.id, cfgC.id};
        stackDoc.stacks = {kit};

        const auto stackPlan = planner.planStack(kit, omakit::ActionKind::Install, live, stackDoc);
        QVERIFY(stackPlan.automated);
        int payloadSteps = 0;
        int hyprReloads = 0;
        QStringList payloadItemIds;
        for (const auto &st : stackPlan.steps) {
            if (!st.payloadWrites.isEmpty()) {
                ++payloadSteps;
                payloadItemIds.append(st.itemId);
            }
            if (st.program == paths.hyprctlBin && st.arguments == QStringList{"reload"})
                ++hyprReloads;
        }
        QCOMPARE(payloadSteps, 3);
        QVERIFY(payloadItemIds.contains(cfgA.id));
        QVERIFY(payloadItemIds.contains(cfgB.id));
        QVERIFY(payloadItemIds.contains(cfgC.id));
        QCOMPARE(hyprReloads, 1);

        // Duplicate payload plan for the same item still deduplicates cleanly
        const auto pA = planner.planItem(cfgA, omakit::ActionKind::Install, live, stackDoc);
        const auto dupCombined = planner.combineAndOptimize({pA, pA});
        int dupPayloadSteps = 0;
        for (const auto &st : dupCombined.steps)
            if (!st.payloadWrites.isEmpty())
                ++dupPayloadSteps;
        QCOMPARE(dupPayloadSteps, 1);
    }
};

QTEST_MAIN(PlannerTests)
#include "planner_tests.moc"
