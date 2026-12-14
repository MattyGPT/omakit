#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include "bundlemanager.h"
#include "livereconciler.h"
#include "manifeststore.h"
#include "statestore.h"
#include "systemscanner.h"

namespace {

bool writeFile(const QString &path, const QByteArray &data, bool executable = false) {
    const QFileInfo fi(path);
    if (!QDir().mkpath(fi.absolutePath()))
        return false;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    if (f.write(data) != data.size())
        return false;
    f.close();
    if (executable) {
        return QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner
                                               | QFile::ReadGroup | QFile::ExeGroup);
    }
    return true;
}

QString sha256Hex(const QByteArray &data) {
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

const omakit::CustomizationItem *findItem(const omakit::ManifestDocument &doc, const QString &id) {
    for (const auto &it : doc.items) {
        if (it.id == id)
            return &it;
    }
    return nullptr;
}

const omakit::CompositeStack *findStack(const omakit::ManifestDocument &doc, const QString &id) {
    for (const auto &st : doc.stacks) {
        if (st.id == id)
            return &st;
    }
    return nullptr;
}

bool initGitRepo(const QString &dirPath, const QString &remoteUrl, bool leaveDirty = false) {
    auto runGit = [&](const QStringList &args) {
        QProcess p;
        p.setWorkingDirectory(dirPath);
        p.start(QStringLiteral("/usr/bin/git"), args);
        return p.waitForFinished(5000) && p.exitCode() == 0;
    };
    if (!runGit({QStringLiteral("init"), QStringLiteral("-q")}))
        return false;
    if (!runGit({QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("test@omakit.local")}))
        return false;
    if (!runGit({QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Omakit Test")}))
        return false;
    if (!runGit({QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), remoteUrl}))
        return false;
    if (!runGit({QStringLiteral("add"), QStringLiteral(".")}))
        return false;
    if (!runGit({QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("init")}))
        return false;
    if (leaveDirty) {
        if (!writeFile(dirPath + QStringLiteral("/dirty.txt"), "local edit\n"))
            return false;
    }
    return true;
}

} // namespace

class ReconcilerTests : public QObject {
    Q_OBJECT

private slots:
    void parseV10ManifestSynthesizesV11Metadata();
    void roundTripV11AtomicSaveAndSemanticHash();
    void secretRedactionPreservesPortalSecret();
    void systemScannerAgainstMockSystemPaths();
    void reconcilerCoversAllStatusesAndStacks();
    void parsesLiveSampleManifestIfPresent();
    void liveHostScanSanityIfOmarchyInstalled();
    void dualTimestampsSemanticHashAndDriftDirection();
    void threeWayLiveVsManifestDiffAndPlainSummary();
    void stateStoreHistoryScanIndexAndOverrides();
    void phase3ScannerFlatpakDropinsFontsRulesAndBatchedPacmanQo();
    void phase3BundleRoundTripTraversalGuardAndBiDirectionalPull();
};

void ReconcilerTests::parseV10ManifestSynthesizesV11Metadata() {
        const QByteArray v10Json = R"JSON({
          "meta": {
            "schema_version": "1.0",
            "generator_version": "1.0.0",
            "generated_at": "2026-11-01T10:00:00-05:00",
            "machine": {
              "hostname": "OldBox",
              "user": "tester",
              "omarchy_version": "4.5.0-1",
              "omarchy_channel": "rc (release candidate)",
              "omarchy_repo_url": "https://pkgs.omarchy.org/rc/$arch"
            }
          },
          "composite_stacks": [
            {
              "id": "stack:demo-stack",
              "name": "Demo Stack",
              "portability": "portable",
              "summary": "Installs vivaldi and yakumy.station bar.",
              "detect_paths": ["~/.config/omarchy/plugins/yakumy.station"],
              "reinstall_commands": ["omarchy pkg add vivaldi"]
            }
          ],
          "items": [
            {
              "id": "system:omarchy-repo-channel",
              "category": "system",
              "subcategory": "pacman",
              "name": "Omarchy Repository Channel (rc (release candidate))",
              "portability": "portable",
              "status": "active",
              "source": {"type": "pacman-repo", "url": "https://pkgs.omarchy.org/rc/$arch"},
              "reinstall": {"supported": true, "method": "command", "commands": ["omarchy channel set rc"]},
              "paths": ["/etc/pacman.conf"]
            },
            {
              "id": "default:browser",
              "category": "defaults",
              "subcategory": "browser",
              "name": "Default Web Browser: vivaldi-stable.desktop",
              "portability": "portable",
              "status": "active",
              "source": {"type": "omarchy-default", "stock": "google-chrome.desktop", "current": "vivaldi-stable.desktop"},
              "reinstall": {"supported": true, "method": "command", "commands": ["omarchy default browser vivaldi"]},
              "paths": []
            },
            {
              "id": "pkg:vivaldi",
              "category": "packages",
              "subcategory": "arch-repo",
              "name": "vivaldi",
              "description": "Feature-packed browser",
              "portability": "portable",
              "status": "installed",
              "source": {"type": "pacman-arch", "repo": "extra", "version": "7.0-1"},
              "reinstall": {"supported": true, "method": "command", "commands": ["omarchy pkg add vivaldi"]},
              "paths": []
            },
            {
              "id": "pkg:qwen-code-bin",
              "category": "packages",
              "subcategory": "aur",
              "name": "qwen-code-bin",
              "portability": "portable",
              "status": "installed",
              "source": {"type": "pacman-aur", "repo": "AUR", "version": "1.0-1"},
              "reinstall": {"supported": true, "method": "command", "commands": ["omarchy pkg aur add qwen-code-bin"]},
              "paths": []
            },
            {
              "id": "pkg-removed:google-chrome",
              "category": "packages",
              "subcategory": "removed-stock",
              "name": "Removed/Absent Stock Package: google-chrome",
              "portability": "portable",
              "status": "removed_from_stock",
              "source": {"type": "omarchy-stock-base"},
              "reinstall": {"supported": true, "method": "command", "commands": ["omarchy pkg drop google-chrome"]},
              "paths": []
            },
            {
              "id": "plugin:yakumy.station",
              "category": "plugins",
              "subcategory": "git-plugin",
              "name": "Station Bar",
              "portability": "portable",
              "status": "locally_modified",
              "source": {"type": "git-plugin", "url": "https://github.com/yakumy/station.git", "commit": "abc1234"},
              "reinstall": {"supported": true, "method": "git-clone", "commands": ["git clone https://github.com/yakumy/station.git ~/.config/omarchy/plugins/yakumy.station"]},
              "paths": ["~/.config/omarchy/plugins/yakumy.station"]
            },
            {
              "id": "plugin:hancore.shibumi.ai",
              "category": "plugins",
              "subcategory": "Shibumi-Shell",
              "name": "Shibumi AI",
              "portability": "portable",
              "status": "inactive",
              "source": {"type": "git-plugin-suite", "url": "https://github.com/HANCORE-linux/Shibumi-Shell.git"},
              "reinstall": {"supported": true, "method": "git-clone", "commands": []},
              "paths": ["~/.config/omarchy/plugins/hancore.shibumi.ai"]
            },
            {
              "id": "theme:afterburn-phantom",
              "category": "themes",
              "subcategory": "theme-edition",
              "name": "afterburn-phantom",
              "portability": "portable",
              "status": "active",
              "source": {"type": "theme-edition"},
              "reinstall": {"supported": true, "method": "copy-config", "commands": []},
              "paths": ["~/.config/omarchy/themes/afterburn-phantom"]
            },
            {
              "id": "config:omarchy/shell.json",
              "category": "configs",
              "subcategory": "omarchy-shell",
              "name": "Omarchy Shell Layout",
              "portability": "portable",
              "status": "active",
              "source": {"type": "config-diff"},
              "reinstall": {"supported": false, "method": "copy-config", "commands": []},
              "paths": ["~/.config/omarchy/shell.json"]
            },
            {
              "id": "config:hypr/bindings.lua",
              "category": "configs",
              "subcategory": "hypr",
              "name": "hypr: bindings.lua",
              "portability": "portable",
              "status": "locally_modified",
              "source": {"type": "config-diff"},
              "reinstall": {"supported": false, "method": "copy-config", "commands": []},
              "paths": ["~/.config/hypr/bindings.lua"]
            },
            {
              "id": "service:system/nightly-backup.timer",
              "category": "services",
              "subcategory": "system",
              "name": "nightly-backup.timer",
              "portability": "personal",
              "status": "active",
              "source": {"type": "systemd-system"},
              "reinstall": {"supported": true, "method": "command", "commands": ["sudo systemctl enable --now nightly-backup.timer"]},
              "paths": ["/etc/systemd/system/nightly-backup.timer"]
            },
            {
              "id": "fstab:/mnt/nas",
              "category": "system",
              "subcategory": "fstab",
              "name": "fstab nfs: /mnt/nas",
              "portability": "personal",
              "status": "active",
              "source": {"type": "etc-fstab"},
              "reinstall": {"supported": false, "method": "manual", "commands": []},
              "paths": ["/etc/fstab"]
            },
            {
              "id": "etc:/etc/udev/rules.d/99-usb-scanner.rules",
              "category": "system",
              "subcategory": "etc-file",
              "name": "99-usb-scanner.rules",
              "portability": "machine-specific",
              "status": "active",
              "source": {"type": "etc-file"},
              "reinstall": {"supported": false, "method": "copy-config", "commands": []},
              "paths": ["/etc/udev/rules.d/99-usb-scanner.rules"]
            }
          ],
          "raw_sections": {
            "shell_diff": {
              "bar_id": "yakumy.station",
              "stock_path": "/usr/share/omarchy/config/omarchy/shell.json",
              "sha256": "deadbeef1234",
              "unified_diff": "--- stock\n+++ user\n@@ -1 +1 @@\n-omarchy.bar\n+yakumy.station"
            },
            "plugins": [
              {"id": "yakumy.station", "active": true, "git_dirty": true, "local_changes": ["M Bar.qml"]},
              {"id": "hancore.shibumi.ai", "active": false, "git_dirty": false}
            ],
            "configs": {
              "diffs": {
                "hypr": [
                  {
                    "rel": "bindings.lua",
                    "path": "~/.config/hypr/bindings.lua",
                    "stock_path": "/usr/share/omarchy/config/hypr/bindings.lua",
                    "status": "modified",
                    "sha256": "cafebabe5678",
                    "diff": "--- stock\n+++ user\n@@ -1 +1 @@\n+bind = SUPER, F, exec, strata"
                  }
                ]
              }
            },
            "system_etc": {
              "custom_etc_files": [
                {
                  "path": "/etc/udev/rules.d/99-usb-scanner.rules",
                  "sha256": "0123456789abcdef",
                  "content": "SUBSYSTEM==\"usb\", MODE=\"0666\""
                }
              ]
            }
          }
        })JSON";

        const auto res = omakit::ManifestStore::parseJson(v10Json, QStringLiteral("/tmp/v10.json"));
        QVERIFY2(res.ok, qPrintable(res.error));
        const auto &doc = res.document;
        QCOMPARE(doc.schemaVersion, QStringLiteral("1.0"));
        QCOMPARE(doc.machine.hostname, QStringLiteral("OldBox"));
        QVERIFY(!doc.semanticHash.isEmpty());

        // Repo channel synthesized
        const auto *ch = findItem(doc, QStringLiteral("system:omarchy-repo-channel"));
        QVERIFY(ch);
        QVERIFY(ch->reinstall.requiresElevation);
        QVERIFY(ch->uninstall.supported);
        QCOMPARE(ch->uninstall.commands, QStringList{QStringLiteral("omarchy channel set stable")});
        QCOMPARE(ch->checkInstalled.type, QStringLiteral("omarchy_default"));
        QCOMPARE(ch->checkInstalled.target, QStringLiteral("channel"));
        QCOMPARE(ch->checkInstalled.expected, QStringLiteral("rc"));

        // Default browser synthesized
        const auto *br = findItem(doc, QStringLiteral("default:browser"));
        QVERIFY(br);
        QVERIFY(br->uninstall.supported);
        QCOMPARE(br->uninstall.commands, QStringList{QStringLiteral("omarchy default browser chrome")});
        QCOMPARE(br->checkInstalled.type, QStringLiteral("omarchy_default"));
        QCOMPARE(br->checkInstalled.expected, QStringLiteral("vivaldi-stable.desktop"));
        QCOMPARE(br->backupPaths, QStringList{QStringLiteral("~/.config/mimeapps.list")});

        // Repo & AUR packages
        const auto *viv = findItem(doc, QStringLiteral("pkg:vivaldi"));
        QVERIFY(viv);
        QVERIFY(viv->reinstall.requiresElevation);
        QVERIFY(viv->uninstall.supported);
        QCOMPARE(viv->uninstall.commands, QStringList{QStringLiteral("omarchy pkg drop vivaldi")});
        QCOMPARE(viv->checkInstalled.type, QStringLiteral("pacman_pkg"));
        QCOMPARE(viv->checkInstalled.target, QStringLiteral("vivaldi"));
        QCOMPARE(viv->checkInstalled.expected, QStringLiteral("installed"));

        const auto *aur = findItem(doc, QStringLiteral("pkg:qwen-code-bin"));
        QVERIFY(aur);
        QVERIFY(aur->warnings.join(QLatin1Char(' ')).contains(QLatin1String("AUR")));

        // Removed stock package
        const auto *rem = findItem(doc, QStringLiteral("pkg-removed:google-chrome"));
        QVERIFY(rem);
        QCOMPARE(rem->uninstall.commands, QStringList{QStringLiteral("omarchy pkg add google-chrome")});
        QCOMPARE(rem->checkInstalled.expected, QStringLiteral("absent"));

        // Active bar-host plugin recovers active=true despite status="locally_modified"
        const auto *bar = findItem(doc, QStringLiteral("plugin:yakumy.station"));
        QVERIFY(bar);
        QVERIFY(bar->active);
        QCOMPARE(bar->uninstall.commands,
                 (QStringList{QStringLiteral("omarchy refresh shell"),
                              QStringLiteral("omarchy plugin remove yakumy.station --yes")}));
        QVERIFY(bar->warnings.contains(QStringLiteral("Modifies active bar host")));
        QVERIFY(bar->warnings.contains(QStringLiteral("Has local git edits")));
        QCOMPARE(bar->localModifications, QStringList{QStringLiteral("M Bar.qml")});

        // Inactive plugin
        const auto *inact = findItem(doc, QStringLiteral("plugin:hancore.shibumi.ai"));
        QVERIFY(inact);
        QVERIFY(!inact->active);
        QCOMPARE(inact->checkInstalled.expected, QStringLiteral("installed"));

        // Active theme uninstall switches back to tokyo-night first
        const auto *th = findItem(doc, QStringLiteral("theme:afterburn-phantom"));
        QVERIFY(th);
        QCOMPARE(th->uninstall.commands,
                 (QStringList{QStringLiteral("omarchy theme set tokyo-night"),
                              QStringLiteral("omarchy theme remove afterburn-phantom")}));

        // Hoisted config_diff from raw_sections
        const auto *sh = findItem(doc, QStringLiteral("config:omarchy/shell.json"));
        QVERIFY(sh);
        QCOMPARE(sh->configDiff.sha256, QStringLiteral("deadbeef1234"));
        QVERIFY(sh->configDiff.unifiedDiff.contains(QLatin1String("+yakumy.station")));
        QCOMPARE(sh->checkInstalled.expected, QStringLiteral("sha256:deadbeef1234"));

        const auto *hypr = findItem(doc, QStringLiteral("config:hypr/bindings.lua"));
        QVERIFY(hypr);
        QCOMPARE(hypr->configDiff.sha256, QStringLiteral("cafebabe5678"));
        QVERIFY(hypr->configDiff.unifiedDiff.contains(QLatin1String("strata")));
        QCOMPARE(hypr->uninstall.commands, QStringList{QStringLiteral("omarchy refresh config hypr/bindings.lua")});

        // System service requires elevation
        const auto *svc = findItem(doc, QStringLiteral("service:system/nightly-backup.timer"));
        QVERIFY(svc);
        QVERIFY(svc->reinstall.requiresElevation);
        QVERIFY(svc->uninstall.requiresElevation);
        QCOMPARE(svc->checkInstalled.target, QStringLiteral("system:nightly-backup.timer"));

        // fstab and etc-file stay manual-only for uninstall, etc-file hoists content
        const auto *fstab = findItem(doc, QStringLiteral("fstab:/mnt/nas"));
        QVERIFY(fstab);
        QVERIFY(!fstab->uninstall.supported);
        QCOMPARE(fstab->checkInstalled.type, QStringLiteral("manual"));

        const auto *etc = findItem(doc, QStringLiteral("etc:/etc/udev/rules.d/99-usb-scanner.rules"));
        QVERIFY(etc);
        QVERIFY(!etc->uninstall.supported);
        QCOMPARE(etc->configDiff.sha256, QStringLiteral("0123456789abcdef"));
        QVERIFY(etc->configDiff.content.contains(QLatin1String("SUBSYSTEM")));

        // Composite stack recovered memberIds, propagated stackIds, and synthesized uninstallCommands
        const auto *st = findStack(doc, QStringLiteral("stack:demo-stack"));
        QVERIFY(st);
        QVERIFY(st->memberIds.contains(QStringLiteral("plugin:yakumy.station")));
        QVERIFY(st->memberIds.contains(QStringLiteral("pkg:vivaldi")));
        QVERIFY(bar->stackIds.contains(QStringLiteral("stack:demo-stack")));
        QVERIFY(viv->stackIds.contains(QStringLiteral("stack:demo-stack")));
        QVERIFY(!st->uninstallCommands.isEmpty());

        // Exported JSON always upgrades to schema_version "1.2"
        const QJsonObject exported = omakit::ManifestStore::toJsonDocument(doc).object();
        QCOMPARE(exported.value(QStringLiteral("meta")).toObject().value(QStringLiteral("schema_version")).toString(),
                 QStringLiteral("1.2"));

        // Invalid JSON rejected cleanly
        QVERIFY(!omakit::ManifestStore::parseJson("{not json").ok);
        QVERIFY(!omakit::ManifestStore::parseJson("{\"unrelated\": 123}").ok);
}

void ReconcilerTests::roundTripV11AtomicSaveAndSemanticHash() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        omakit::ManifestDocument doc;
        doc.schemaVersion = QStringLiteral("1.1");
        doc.generatorVersion = QStringLiteral("0.1.0");
        doc.generatedAt = QStringLiteral("2026-11-28T22:00:00-05:00");
        doc.machine.hostname = QStringLiteral("RoundTripBox");
        doc.machine.user = QStringLiteral("alice");
        doc.machine.omarchyVersion = QStringLiteral("4.6.0-1");
        doc.machine.omarchyChannel = QStringLiteral("stable");
        doc.machine.memoryGiB = 32.0;
        doc.machine.gpus = {QStringLiteral("AMD Radeon 890M")};

        omakit::CustomizationItem pl;
        pl.id = QStringLiteral("plugin:alice.clock");
        pl.category = QStringLiteral("plugins");
        pl.subcategory = QStringLiteral("git-plugin");
        pl.name = QStringLiteral("Alice Clock");
        pl.description = QStringLiteral("Custom world clock widget");
        pl.portability = omakit::Portability::Portable;
        pl.manifestStatus = QStringLiteral("active");
        pl.active = true;
        pl.source = {QStringLiteral("git-plugin"), {}, QStringLiteral("https://github.com/alice/clock.git"),
                     QStringLiteral("1a2b3c4"), QStringLiteral("1.2.0"), {}, {}};
        pl.reinstall = {true, QStringLiteral("git-clone"),
                        {QStringLiteral("git clone https://github.com/alice/clock.git ~/.config/omarchy/plugins/alice.clock")},
                        false, QStringLiteral("Installs Alice Clock"), {}};
        pl.uninstall = {true, QStringLiteral("remove"),
                        {QStringLiteral("omarchy plugin remove alice.clock --yes")},
                        false, QStringLiteral("Removes Alice Clock"),
                        {QStringLiteral("omarchy plugin disable alice.clock")}};
        pl.checkInstalled = {QStringLiteral("plugin_active"), QStringLiteral("alice.clock"), QStringLiteral("active")};
        pl.paths = {QStringLiteral("~/.config/omarchy/plugins/alice.clock")};
        pl.backupPaths = {QStringLiteral("~/.config/omarchy/shell.json"), QStringLiteral("~/.config/omarchy/plugins/alice.clock")};
        pl.warnings = {QStringLiteral("Test warning")};
        pl.localModifications = {QStringLiteral("M Main.qml")};
        pl.stackIds = {QStringLiteral("stack:alice-suite")};
        pl.details.insert(QStringLiteral("install_date"), QStringLiteral("2026-11-28"));

        omakit::CompositeStack st;
        st.id = QStringLiteral("stack:alice-suite");
        st.name = QStringLiteral("Alice Suite");
        st.summary = QStringLiteral("Suite containing Alice Clock");
        st.portability = omakit::Portability::Portable;
        st.detectPaths = {QStringLiteral("~/.config/omarchy/plugins/alice.clock")};
        st.memberIds = {QStringLiteral("plugin:alice.clock")};
        st.reinstallCommands = {QStringLiteral("echo install")};
        st.uninstallCommands = {QStringLiteral("omarchy plugin remove alice.clock --yes")};
        st.warnings = {QStringLiteral("Watch out")};

        doc.items = {pl};
        doc.stacks = {st};

        const QString hash1 = omakit::ManifestStore::computeSemanticHash(doc);
        QCOMPARE(hash1.size(), 16);

        // Volatile timestamps must not alter semantic hash
        auto doc2 = doc;
        doc2.generatedAt = QStringLiteral("2027-01-01T00:00:00Z");
        doc2.items[0].details.insert(QStringLiteral("install_date"), QStringLiteral("2027-01-01"));
        QCOMPARE(omakit::ManifestStore::computeSemanticHash(doc2), hash1);

        // Meaningful change alters semantic hash
        doc2.items[0].source.commit = QStringLiteral("9f8e7d6");
        QVERIFY(omakit::ManifestStore::computeSemanticHash(doc2) != hash1);

        // Atomic save into nested subdirectory that does not yet exist
        const QString outPath = dir.filePath(QStringLiteral("nested/export/manifest.json"));
        const auto saveRes = omakit::ManifestStore::saveToFile(doc, outPath);
        QVERIFY2(saveRes.ok, qPrintable(saveRes.error));
        QVERIFY(QFileInfo::exists(outPath));

        // No stray temporary files left in export directory
        const QStringList files = QDir(QFileInfo(outPath).absolutePath()).entryList(QDir::Files | QDir::Hidden);
        QCOMPARE(files, QStringList{QStringLiteral("manifest.json")});

        const auto loadRes = omakit::ManifestStore::loadFromFile(outPath);
        QVERIFY2(loadRes.ok, qPrintable(loadRes.error));
        const auto &rt = loadRes.document;
        QCOMPARE(rt.schemaVersion, QStringLiteral("1.2"));
        QCOMPARE(rt.machine.hostname, QStringLiteral("RoundTripBox"));
        QCOMPARE(rt.machine.memoryGiB, 32.0);
        QCOMPARE(rt.stacks.size(), 1);
        QCOMPARE(rt.stacks.first().memberIds, QStringList{QStringLiteral("plugin:alice.clock")});
        QCOMPARE(rt.items.size(), 1);
        const auto &rtItem = rt.items.first();
        QCOMPARE(rtItem.id, pl.id);
        QCOMPARE(rtItem.source.commit, QStringLiteral("1a2b3c4"));
        QCOMPARE(rtItem.uninstall.tier1Commands, QStringList{QStringLiteral("omarchy plugin disable alice.clock")});
        QCOMPARE(rtItem.localModifications, QStringList{QStringLiteral("M Main.qml")});
        QCOMPARE(rtItem.stackIds, QStringList{QStringLiteral("stack:alice-suite")});

        // Markdown manual checklist export
        const QString md = omakit::ManifestStore::renderManualChecklistMarkdown(rt, rt.items, rt.stacks);
        QVERIFY(md.contains(QStringLiteral("RoundTripBox")));
        QVERIFY(md.contains(QStringLiteral("Alice Suite")));
        QVERIFY(md.contains(QStringLiteral("Alice Clock")));
        const QString mdPath = dir.filePath(QStringLiteral("nested/checklist.md"));
        const auto mdSave = omakit::ManifestStore::saveTextAtomically(md, mdPath);
        QVERIFY2(mdSave.ok, qPrintable(mdSave.error));
        QVERIFY(QFileInfo(mdPath).size() > 50);
}

void ReconcilerTests::secretRedactionPreservesPortalSecret() {
        const QString rawSnippet = QStringLiteral(
            "[preferred]\n"
            "org.freedesktop.impl.portal.FileChooser=strata;flea;gtk;\n"
            "org.freedesktop.impl.portal.Secret=gnome-keyring\n"
            "+org.freedesktop.impl.portal.Secret=gnome-keyring\n"
            "export OPENAI_API_KEY=sk-live-supersecret999\n"
            "+DB_PASSWORD=hunter2\n"
            "Authorization: Bearer eyJhbGciOiJIUzI1NiJ9.abcdef123456\n"
            "  \"client_secret\": \"oauth-secret-val\",\n"
            "-----BEGIN OPENSSH PRIVATE KEY-----\n"
            "b3BlbnNzaC1rZXktdjEAAAAABG5vbmU=\n"
            "-----END OPENSSH PRIVATE KEY-----\n"
            "SAFE_SETTING=hello\n");

        omakit::ManifestDocument doc;
        doc.machine.hostname = QStringLiteral("SecretTest");
        omakit::CustomizationItem cfg;
        cfg.id = QStringLiteral("config:xdg-desktop-portal/hyprland-portals.conf");
        cfg.category = QStringLiteral("configs");
        cfg.subcategory = QStringLiteral("xdg-desktop-portal");
        cfg.name = QStringLiteral("hyprland-portals.conf");
        cfg.manifestStatus = QStringLiteral("locally_modified");
        cfg.liveStatus = omakit::LiveStatus::ManualOnly;
        cfg.configDiff.unifiedDiff = rawSnippet;
        cfg.configDiff.content = rawSnippet;
        cfg.paths = {QStringLiteral("~/.config/xdg-desktop-portal/hyprland-portals.conf")};
        doc.items = {cfg};

        // Serialize -> check exported JSON text directly
        const QByteArray exportedBytes = omakit::ManifestStore::toJsonDocument(doc).toJson(QJsonDocument::Indented);
        const QString exportedStr = QString::fromUtf8(exportedBytes);

        // Must preserve portal Secret line intact
        QVERIFY(exportedStr.contains(QLatin1String("org.freedesktop.impl.portal.Secret=gnome-keyring")));
        QVERIFY(exportedStr.contains(QLatin1String("+org.freedesktop.impl.portal.Secret=gnome-keyring")));
        QVERIFY(exportedStr.contains(QLatin1String("SAFE_SETTING=hello")));

        // Must NEVER contain actual secrets
        QVERIFY(!exportedStr.contains(QLatin1String("sk-live-supersecret999")));
        QVERIFY(!exportedStr.contains(QLatin1String("hunter2")));
        QVERIFY(!exportedStr.contains(QLatin1String("eyJhbGciOiJIUzI1NiJ9.abcdef123456")));
        QVERIFY(!exportedStr.contains(QLatin1String("oauth-secret-val")));
        QVERIFY(!exportedStr.contains(QLatin1String("b3BlbnNzaC1rZXktdjE")));

        // Must contain redaction markers
        QVERIFY(exportedStr.contains(QLatin1String("[REDACTED]")));
        QVERIFY(exportedStr.contains(QLatin1String("[REDACTED PRIVATE KEY BLOCK]")));

        // Verify parseJson also redacts secrets in raw_sections and config_diff
        const auto parsed = omakit::ManifestStore::parseJson(exportedBytes);
        QVERIFY(parsed.ok);
        const QString parsedDiff = parsed.document.items.first().configDiff.unifiedDiff;
        QVERIFY(parsedDiff.contains(QLatin1String("org.freedesktop.impl.portal.Secret=gnome-keyring")));
        QVERIFY(!parsedDiff.contains(QLatin1String("hunter2")));

        // Verify Markdown checklist also redacts secrets while keeping portal line
        const QString md = omakit::ManifestStore::renderManualChecklistMarkdown(doc, doc.items, {});
        QVERIFY(md.contains(QLatin1String("org.freedesktop.impl.portal.Secret=gnome-keyring")));
        QVERIFY(!md.contains(QLatin1String("sk-live-supersecret999")));
        QVERIFY(!md.contains(QLatin1String("hunter2")));
        QVERIFY(!md.contains(QLatin1String("b3BlbnNzaC1rZXktdjE")));
}

void ReconcilerTests::systemScannerAgainstMockSystemPaths() {
        QTemporaryDir root;
        QVERIFY(root.isValid());

        const QString homeDir = root.filePath(QStringLiteral("home"));
        const QString shareDir = root.filePath(QStringLiteral("share"));
        const QString etcDir = root.filePath(QStringLiteral("etc"));
        const QString binDir = root.filePath(QStringLiteral("bin"));

        // --- Stock baseline under share/ ---
        QVERIFY(writeFile(shareDir + QStringLiteral("/version"), "4.6.0-1\n"));
        QVERIFY(writeFile(shareDir + QStringLiteral("/install/omarchy-base.packages"),
                          "foot\ngoogle-chrome\nhyprland\nneovim\n"));
        QVERIFY(writeFile(shareDir + QStringLiteral("/install/omarchy-other.packages"), "nvidia-open\n"));
        QVERIFY(writeFile(shareDir + QStringLiteral("/install/user/first-run/enable-user-units.sh"),
                          "systemctl --user enable pipewire.socket\n"));
        QVERIFY(writeFile(shareDir + QStringLiteral("/install/config/enable-services.sh"),
                          "systemctl enable NetworkManager.service\n"));
        QVERIFY(writeFile(shareDir + QStringLiteral("/config/omarchy/shell.json"),
                          R"({"bar":{"id":"omarchy.bar","layout":{"left":[{"id":"omarchy.workspaces"}]}},"idle":{"lock":300}})"));
        QVERIFY(writeFile(shareDir + QStringLiteral("/config/hypr/bindings.lua"),
                          "-- stock bindings\nbind = SUPER, T, exec, foot\n"));
        QVERIFY(writeFile(shareDir + QStringLiteral("/config/hypr/commentonly.lua"),
                          "-- stock comment\nkey = 1\n"));
        QVERIFY(writeFile(shareDir + QStringLiteral("/default/bashrc"), "export PATH=$PATH\n"));
        QVERIFY(writeFile(shareDir + QStringLiteral("/themes/tokyo-night/colors.toml"), "accent = '#7aa2f7'\n"));
        QVERIFY(writeFile(shareDir + QStringLiteral("/shell/plugins/services/idle/manifest.json"),
                          R"({"id":"omarchy.idle","name":"Idle"})"));
        QVERIFY(writeFile(shareDir + QStringLiteral("/shell/plugins/services/idle/Main.qml"), "Item {}\n"));
        QVERIFY(writeFile(shareDir + QStringLiteral("/applications/stock-app.desktop"), "[Desktop Entry]\nName=Stock\n"));
        QVERIFY(writeFile(shareDir + QStringLiteral("/etc-overrides/sysctl.d/99-stock.conf"), "vm.swappiness=10\n"));

        // --- Mock /etc & /var/log/pacman.log ---
        QVERIFY(writeFile(etcDir + QStringLiteral("/pacman.conf"),
                          "[omarchy]\nServer = https://pkgs.omarchy.org/rc/$arch\n"));
        QVERIFY(writeFile(etcDir + QStringLiteral("/fstab"),
                          "UUID=abc / btrfs defaults 0 0\n"
                          "10.0.0.10:/exports/media /mnt/nas nfs defaults 0 0\n"));
        QVERIFY(writeFile(etcDir + QStringLiteral("/sysctl.d/99-stock.conf"), "vm.swappiness=10\n"));
        QVERIFY(writeFile(etcDir + QStringLiteral("/udev/rules.d/99-usb-scanner.rules"),
                          "SUBSYSTEM==\"usb\", ATTR{idVendor}==\"2740\", MODE=\"0666\"\n"));
        QVERIFY(writeFile(root.filePath(QStringLiteral("var/log/pacman.log")),
                          "[2026-10-14T10:00:00-0400] [PACMAN] Running 'pacman -r /mnt -Sy mpv'\n"));

        // --- Mock /opt & /usr/local/bin ---
        QVERIFY(writeFile(root.filePath(QStringLiteral("opt/piavpn/bin/piactl")), "#!/bin/sh\n", true));
        QVERIFY(writeFile(root.filePath(QStringLiteral("usr/local/bin/custom-root-helper")), "#!/bin/sh\n", true));

        // --- Mock user $HOME ---
        QVERIFY(writeFile(homeDir + QStringLiteral("/.local/state/omarchy/current/theme.name"), "afterburn\n"));
        QVERIFY(writeFile(homeDir + QStringLiteral("/.local/state/omarchy/defaults/editor"), "code\n"));
        QVERIFY(writeFile(homeDir + QStringLiteral("/.config/omarchy/defaults/dictation"), "superwhisper\n"));
        QVERIFY(writeFile(homeDir + QStringLiteral("/.config/omarchy/defaults/agent"), "agy\n"));
        QVERIFY(writeFile(homeDir + QStringLiteral("/.local/state/omarchy/toggles/hypr/internal-monitor-scale"), "2\n"));
        QVERIFY(writeFile(homeDir + QStringLiteral("/.config/omarchy/shell.json"),
                          R"({"bar":{"id":"yakumy.station","layout":{"left":[{"id":"omarchy.workspaces"},{"id":"alice.clock"}]}},"idle":{"lock":600},"plugins":[{"id":"alice.idle"}]})"));
        QVERIFY(writeFile(homeDir + QStringLiteral("/.config/hypr/bindings.lua"),
                          "-- stock bindings\nbind = SUPER, T, exec, ghostty\n"));
        // Comment-only change should be ignored by diff_has_active_changes
        QVERIFY(writeFile(homeDir + QStringLiteral("/.config/hypr/commentonly.lua"),
                          "-- user comment edit only\nkey = 1\n"));
        QVERIFY(writeFile(homeDir + QStringLiteral("/.bashrc"),
                          "export PATH=$PATH\nexport API_KEY=super-secret-value\n"));

        // Plugins: active git bar host (dirty), cloned stock plugin, inactive shibumi plugin
        const QString stationDir = homeDir + QStringLiteral("/.config/omarchy/plugins/yakumy.station");
        QVERIFY(writeFile(stationDir + QStringLiteral("/manifest.json"),
                          R"({"id":"yakumy.station","name":"Yakumy Station","version":"1.0.0","description":"Custom bar"})"));
        QVERIFY(initGitRepo(stationDir, QStringLiteral("https://github.com/yakumy/station.git"), true));

        const QString idleDir = homeDir + QStringLiteral("/.config/omarchy/plugins/alice.idle");
        QVERIFY(writeFile(idleDir + QStringLiteral("/manifest.json"),
                          R"({"id":"alice.idle","name":"Custom Idle"})"));
        QVERIFY(writeFile(idleDir + QStringLiteral("/Main.qml"), "Item { property int timeout: 4800 }\n"));

        const QString shibumiDir = homeDir + QStringLiteral("/.config/omarchy/plugins/hancore.shibumi.ai");
        QVERIFY(writeFile(shibumiDir + QStringLiteral("/manifest.json"),
                          R"({"id":"hancore.shibumi.ai","name":"Shibumi AI","version":"0.4"})"));

        // Themes: active git theme + stock overlay
        const QString afterburnDir = homeDir + QStringLiteral("/.config/omarchy/themes/afterburn");
        QVERIFY(writeFile(afterburnDir + QStringLiteral("/colors.toml"), "accent = '#ff5500'\n"));
        QVERIFY(initGitRepo(afterburnDir, QStringLiteral("https://github.com/SilverWulf212/omarchy-afterburn-theme.git"), false));
        QVERIFY(writeFile(homeDir + QStringLiteral("/.config/omarchy/themes/tokyo-night/extra.conf"), "x=1\n"));

        // Hooks: 1 custom, 1 stock (must be filtered)
        QVERIFY(writeFile(homeDir + QStringLiteral("/.config/omarchy/hooks/theme-set.d/50-afterburn-extras"),
                          "#!/bin/bash\n# Sync afterburn theme extras\n", true));
        QVERIFY(writeFile(homeDir + QStringLiteral("/.config/omarchy/hooks/theme-set.d/10-owe-sync"),
                          "#!/bin/bash\n# Stock hook\n", true));

        // Webapp & stock desktop
        QVERIFY(writeFile(homeDir + QStringLiteral("/.local/share/applications/MyWebApp.desktop"),
                          "[Desktop Entry]\nName=My Web App\nExec=omarchy-launch-webapp https://example.com\n"));
        QVERIFY(writeFile(homeDir + QStringLiteral("/.local/share/applications/stock-app.desktop"),
                          "[Desktop Entry]\nName=Stock\n"));

        // Local binary, AppImage, systemd user unit, AI models
        QVERIFY(writeFile(homeDir + QStringLiteral("/.local/bin/my-helper"), "#!/bin/sh\necho hi\n", true));
        QVERIFY(writeFile(homeDir + QStringLiteral("/Applications/Demo.AppImage"), "fake-appimage-bytes"));
        QVERIFY(writeFile(homeDir + QStringLiteral("/.config/systemd/user/my-agent.service"),
                          "[Unit]\nDescription=My Agent Daemon\n[Service]\nExecStart=/usr/bin/true\n"));
        QVERIFY(writeFile(homeDir + QStringLiteral("/.lmstudio/models/org/Tiny-GGUF/Tiny-Q4.gguf"), "gguf-bytes"));
        QVERIFY(writeFile(homeDir + QStringLiteral("/.ollama/models/manifests/registry.ollama.ai/library/llama3/latest"),
                          "{}"));

        // Annotations with a composite stack
        const QString annotationsPath = homeDir + QStringLiteral("/.config/omarchy-system-report/annotations.json");
        QVERIFY(writeFile(annotationsPath, R"JSON({
          "packages": {
            "vivaldi": {"group": "Browsers", "portability": "portable", "notes": "Primary browser"}
          },
          "composite_stacks": [
            {
              "id": "stack:afterburn-test",
              "name": "Afterburn Test Stack",
              "portability": "portable",
              "summary": "Afterburn theme and hook",
              "detect_paths": ["~/.config/omarchy/themes/afterburn"],
              "member_match": ["theme:afterburn*", "hook:theme-set.d/50-afterburn-extras"],
              "reinstall_commands": ["omarchy theme install https://github.com/SilverWulf212/omarchy-afterburn-theme.git"],
              "uninstall_commands": ["omarchy theme set tokyo-night", "omarchy theme remove afterburn"]
            }
          ]
        })JSON"));

        // --- Mock binaries under bin/ ---
        const QString fakePacman = binDir + QStringLiteral("/pacman");
        QVERIFY(writeFile(fakePacman, R"SH(#!/bin/bash
case "$1" in
  -Q)
    if [[ "$2" == "omarchy" ]]; then echo "omarchy 4.6.0rc1-2"; exit 0; fi
    exit 1 ;;
  -Qqen)
    printf '%s\n' base foot hyprland neovim nvidia-open vivaldi opencode mpv ;;
  -Qqem)
    printf '%s\n' qwen-code-bin ;;
  -Qi)
    cat <<'EOF'
Name            : vivaldi
Version         : 7.1-1
Description     : Feature-packed browser
URL             : https://vivaldi.com
Install Date    : Tue 10 Nov 2026

Name            : opencode
Version         : 0.9-1
Description     : Local AI coding CLI
URL             : https://opencode.ai
Install Date    : Wed 11 Nov 2026

Name            : qwen-code-bin
Version         : 1.2-1
Description     : Qwen Code CLI
URL             : https://github.com/QwenLM/qwen-code
Install Date    : Thu 12 Nov 2026

Name            : mpv
Version         : 0.39-1
Description     : Media player
URL             : https://mpv.io
Install Date    : Fri 13 Nov 2026

Name            : foot
Version         : 1.19-1
Description     : Wayland terminal
URL             : https://codeberg.org/dnkl/foot
Install Date    : Fri 13 Nov 2026
EOF
    ;;
  -Sl)
    printf 'extra vivaldi 7.1-1\nomarchy opencode 0.9-1\nextra mpv 0.39-1\n' ;;
  -T)
    echo "google-chrome"
    exit 127 ;;
  -Qo)
    exit 1 ;;
esac
exit 0
)SH", true));

        const QString fakeSystemctl = binDir + QStringLiteral("/systemctl");
        QVERIFY(writeFile(fakeSystemctl, R"SH(#!/bin/bash
if [[ "$1" == "--user" ]]; then
  printf 'pipewire.socket enabled\nmy-agent.service enabled\n'
else
  printf 'NetworkManager.service enabled\ntailscaled.service enabled\n'
fi
exit 0
)SH", true));

        const QString fakeMise = binDir + QStringLiteral("/mise");
        QVERIFY(writeFile(fakeMise, R"SH(#!/bin/bash
echo '{"node":[{"version":"22.11.0","requested_version":"22","active":true,"source":{"path":"'"$HOME"'/.config/mise/config.toml"}}]}'
)SH", true));

        QVERIFY(writeFile(binDir + QStringLiteral("/omarchy-default-browser"), "#!/bin/sh\necho vivaldi-stable.desktop\n", true));
        QVERIFY(writeFile(binDir + QStringLiteral("/omarchy-default-terminal"), "#!/bin/sh\necho ghostty\n", true));
        QVERIFY(writeFile(binDir + QStringLiteral("/omarchy-icons-current"), "#!/bin/sh\necho Papercraft\n", true));
        QVERIFY(writeFile(binDir + QStringLiteral("/omarchy-font-current"), "#!/bin/sh\necho JetBrainsMono Nerd Font\n", true));

        omakit::SystemPaths paths = omakit::SystemPaths::systemDefaults();
        paths.homeDir = homeDir;
        paths.omarchyShareDir = shareDir;
        paths.etcDir = etcDir;
        paths.annotationsPath = annotationsPath;
        paths.omarchyBinDir = binDir;
        paths.pacmanBin = fakePacman;
        paths.systemctlBin = fakeSystemctl;
        paths.miseBin = fakeMise;
        paths.gitBin = QStringLiteral("/usr/bin/git");

        // Synchronous scanNow test
        const omakit::ScanSnapshot snap = omakit::SystemScanner::scanNow(paths);
        const auto &doc = snap.manifest;

        QCOMPARE(snap.omarchyChannel, QStringLiteral("rc"));
        QCOMPARE(doc.machine.omarchyVersion, QStringLiteral("4.6.0rc1-2"));
        QCOMPARE(doc.machine.installDate, QStringLiteral("2026-10-14"));

        // Channel, defaults, packages
        QVERIFY(findItem(doc, QStringLiteral("system:omarchy-repo-channel")));
        QVERIFY(findItem(doc, QStringLiteral("default:browser")));
        QVERIFY(findItem(doc, QStringLiteral("default:terminal")));
        QVERIFY(findItem(doc, QStringLiteral("default:theme")));
        QVERIFY(findItem(doc, QStringLiteral("default:internal-monitor-scale")));

        // CORE_OS_BOOTSTRAP (`base`) and stock (`foot`, `nvidia-open`) excluded
        QVERIFY(!findItem(doc, QStringLiteral("pkg:base")));
        QVERIFY(!findItem(doc, QStringLiteral("pkg:foot")));
        QVERIFY(!findItem(doc, QStringLiteral("pkg:nvidia-open")));

        const auto *viv = findItem(doc, QStringLiteral("pkg:vivaldi"));
        QVERIFY(viv);
        QCOMPARE(viv->subcategory, QStringLiteral("arch-repo"));
        QCOMPARE(viv->liveStatus, omakit::LiveStatus::Installed);

        const auto *oc = findItem(doc, QStringLiteral("pkg:opencode"));
        QVERIFY(oc);
        QCOMPARE(oc->subcategory, QStringLiteral("omarchy-repo"));

        const auto *qwen = findItem(doc, QStringLiteral("pkg:qwen-code-bin"));
        QVERIFY(qwen);
        QCOMPARE(qwen->subcategory, QStringLiteral("aur"));

        const auto *mpv = findItem(doc, QStringLiteral("pkg:mpv"));
        QVERIFY(mpv);
        QCOMPARE(mpv->subcategory, QStringLiteral("legacy-omarchy-iso"));

        const auto *remChrome = findItem(doc, QStringLiteral("pkg-removed:google-chrome"));
        QVERIFY(remChrome);
        QCOMPARE(remChrome->liveStatus, omakit::LiveStatus::RemovedFromStock);

        // Plugins (dirty git bar host, cloned stock plugin, inactive shibumi)
        const auto *station = findItem(doc, QStringLiteral("plugin:yakumy.station"));
        QVERIFY(station);
        QVERIFY(station->active);
        QCOMPARE(station->liveStatus, omakit::LiveStatus::Differs); // dirty git working tree
        QVERIFY(station->warnings.contains(QStringLiteral("Modifies active bar host")));

        const auto *idle = findItem(doc, QStringLiteral("plugin:alice.idle"));
        QVERIFY(idle);
        QVERIFY(idle->active);
        QCOMPARE(idle->source.type, QStringLiteral("cloned-stock-plugin"));
        QVERIFY(!idle->localModifications.isEmpty());

        const auto *shibumi = findItem(doc, QStringLiteral("plugin:hancore.shibumi.ai"));
        QVERIFY(shibumi);
        QVERIFY(!shibumi->active);

        // Themes
        const auto *ab = findItem(doc, QStringLiteral("theme:afterburn"));
        QVERIFY(ab);
        QCOMPARE(ab->liveStatus, omakit::LiveStatus::Installed);
        QVERIFY(ab->stackIds.contains(QStringLiteral("stack:afterburn-test")));

        const auto *tn = findItem(doc, QStringLiteral("theme:tokyo-night"));
        QVERIFY(tn);
        QCOMPARE(tn->source.type, QStringLiteral("stock-theme-overlay"));

        // Config diffs (active change captured, comment-only skipped, bashrc secret redacted!)
        const auto *shItem = findItem(doc, QStringLiteral("config:omarchy/shell.json"));
        QVERIFY(shItem);
        QVERIFY(!shItem->configDiff.unifiedDiff.isEmpty());

        const auto *bindItem = findItem(doc, QStringLiteral("config:hypr/bindings.lua"));
        QVERIFY(bindItem);
        QVERIFY(bindItem->configDiff.unifiedDiff.contains(QLatin1String("ghostty")));
        QVERIFY(!findItem(doc, QStringLiteral("config:hypr/commentonly.lua")));

        const auto *bashrc = findItem(doc, QStringLiteral("config:bashrc/.bashrc"));
        QVERIFY(bashrc);
        QVERIFY(!bashrc->configDiff.unifiedDiff.contains(QLatin1String("super-secret-value")));
        QVERIFY(bashrc->configDiff.unifiedDiff.contains(QLatin1String("[REDACTED]")));

        // Hooks: custom kept, stock ignored
        QVERIFY(findItem(doc, QStringLiteral("hook:theme-set.d/50-afterburn-extras")));
        QVERIFY(!findItem(doc, QStringLiteral("hook:theme-set.d/10-owe-sync")));

        // Webapps, binaries, external /opt, appimage, mise, services, fstab, etc-file, AI models
        QVERIFY(findItem(doc, QStringLiteral("desktop:MyWebApp.desktop")));
        QVERIFY(!findItem(doc, QStringLiteral("desktop:stock-app.desktop")));
        QVERIFY(findItem(doc, QStringLiteral("binary:my-helper")));
        QVERIFY(findItem(doc, QStringLiteral("binary:custom-root-helper")));
        QVERIFY(findItem(doc, QStringLiteral("external:piavpn")));
        QVERIFY(findItem(doc, QStringLiteral("appimage:Demo.AppImage")));
        QVERIFY(findItem(doc, QStringLiteral("mise:node@22")));
        QVERIFY(findItem(doc, QStringLiteral("service:user/my-agent.service")));
        QVERIFY(!findItem(doc, QStringLiteral("service:user/pipewire.socket")));
        QVERIFY(findItem(doc, QStringLiteral("service:system/tailscaled.service")));
        QVERIFY(!findItem(doc, QStringLiteral("service:system/NetworkManager.service")));
        QVERIFY(findItem(doc, QStringLiteral("fstab:/mnt/nas")));
        QVERIFY(!findItem(doc, QStringLiteral("fstab:/")));
        QVERIFY(findItem(doc, QStringLiteral("etc:/etc/udev/rules.d/99-usb-scanner.rules")));
        QVERIFY(!findItem(doc, QStringLiteral("etc:/etc/sysctl.d/99-stock.conf")));
        QVERIFY(findItem(doc, QStringLiteral("ai-model:lmstudio/org/Tiny-GGUF/Tiny-Q4.gguf")));
        QVERIFY(findItem(doc, QStringLiteral("ai-model:ollama/registry.ollama.ai/library/llama3/latest")));

        // Composite stack detected & reconciled
        const auto *st = findStack(doc, QStringLiteral("stack:afterburn-test"));
        QVERIFY(st);
        QCOMPARE(st->totalMemberCount, 2);
        QCOMPARE(st->installedMemberCount, 2);
        QCOMPARE(st->liveStatus, omakit::LiveStatus::Installed);

        // Async QThread scan test
        omakit::SystemScanner scanner(paths);
        QSignalSpy startedSpy(&scanner, &omakit::SystemScanner::scanStarted);
        QSignalSpy finishedSpy(&scanner, &omakit::SystemScanner::scanFinished);
        QSignalSpy failedSpy(&scanner, &omakit::SystemScanner::scanFailed);
        scanner.startScan();
        QCOMPARE(startedSpy.count(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(finishedSpy.count(), 1, 10000);
        QCOMPARE(failedSpy.count(), 0);
        QVERIFY(!scanner.isScanning());
        const auto asyncSnap = qvariant_cast<omakit::ScanSnapshot>(finishedSpy.first().first());
        QCOMPARE(asyncSnap.manifest.items.size(), doc.items.size());
}

void ReconcilerTests::reconcilerCoversAllStatusesAndStacks() {
        QTemporaryDir root;
        QVERIFY(root.isValid());

        omakit::SystemPaths paths = omakit::SystemPaths::systemDefaults();
        paths.homeDir = root.filePath(QStringLiteral("home"));
        paths.etcDir = root.filePath(QStringLiteral("etc"));

        // Populate local filesystem for declarative path/checksum/fstab checks
        const QByteArray matchContent = "matching config content\n";
        const QByteArray diffContent = "modified local config\n";
        QVERIFY(writeFile(paths.homeDir + QStringLiteral("/.config/hypr/match.conf"), matchContent));
        QVERIFY(writeFile(paths.homeDir + QStringLiteral("/.config/hypr/diff.conf"), diffContent));
        QVERIFY(writeFile(paths.etcDir + QStringLiteral("/fstab"),
                          "10.0.0.10:/exports/media /mnt/nas nfs defaults 0 0\n"));
        QVERIFY(writeFile(paths.etcDir + QStringLiteral("/udev/rules.d/99-present.rules"), "RULE=1\n"));

        // Live ScanSnapshot of target machine
        omakit::ScanSnapshot live;
        live.installedPackages.insert(QStringLiteral("vivaldi"), QStringLiteral("7.1-1"));
        live.installedPackages.insert(QStringLiteral("google-chrome"), QStringLiteral("130.0-1"));
        live.missingStockPackages.insert(QStringLiteral("plain"));
        live.omarchyChannel = QStringLiteral("stable");
        live.defaults.insert(QStringLiteral("browser"), QStringLiteral("chrome"));
        live.defaults.insert(QStringLiteral("terminal"), QStringLiteral("ghostty"));
        live.defaults.insert(QStringLiteral("theme"), QStringLiteral("Afterburn Phantom"));
        live.activePluginIds.insert(QStringLiteral("ok.plugin"));
        live.installedPlugins.insert(QStringLiteral("ok.plugin"),
                                     {{QStringLiteral("remote"), QStringLiteral("https://github.com/a/b.git")},
                                      {QStringLiteral("commit"), QStringLiteral("1111111")},
                                      {QStringLiteral("dirty"), false},
                                      {QStringLiteral("active"), true}});
        live.installedPlugins.insert(QStringLiteral("dirty.plugin"),
                                     {{QStringLiteral("remote"), QStringLiteral("https://github.com/a/c.git")},
                                      {QStringLiteral("commit"), QStringLiteral("2222222")},
                                      {QStringLiteral("dirty"), true},
                                      {QStringLiteral("active"), true}});
        live.installedPlugins.insert(QStringLiteral("inactive.plugin"),
                                     {{QStringLiteral("remote"), QStringLiteral("https://github.com/a/d.git")},
                                      {QStringLiteral("commit"), QStringLiteral("3333333")},
                                      {QStringLiteral("dirty"), false},
                                      {QStringLiteral("active"), false}});
        live.installedThemes.insert(QStringLiteral("afterburn-phantom"),
                                    {{QStringLiteral("active"), true}, {QStringLiteral("dirty"), false}});
        live.enabledUserUnits.insert(QStringLiteral("enabled.service"));
        live.miseTools.insert(QStringLiteral("node"), QStringLiteral("22.11.0"));
        live.miseTools.insert(QStringLiteral("python"), QStringLiteral("3.12.0"));

        // Imported manifest document exercising every status + never-run-shell proof
        const QString poisonFile = root.filePath(QStringLiteral("SHOULD_NEVER_EXIST"));
        omakit::ManifestDocument imported;
        auto makeItem = [](const QString &id, const QString &cat, const QString &srcType, omakit::CheckSpec chk,
                           bool reinstSup = true, bool uninstSup = true) {
            omakit::CustomizationItem it;
            it.id = id;
            it.category = cat;
            it.name = id;
            it.source.type = srcType;
            it.checkInstalled = chk;
            it.reinstall.supported = reinstSup;
            it.uninstall.supported = uninstSup;
            return it;
        };

        // Installed items
        auto pkgInstalled = makeItem(QStringLiteral("pkg:vivaldi"), QStringLiteral("packages"),
                                     QStringLiteral("pacman-arch"),
                                     {QStringLiteral("pacman_pkg"), QStringLiteral("vivaldi"), QStringLiteral("installed")});
        pkgInstalled.reinstall.commands = {QStringLiteral("touch ") + poisonFile}; // must NEVER execute!

        auto termMatch = makeItem(QStringLiteral("default:terminal"), QStringLiteral("defaults"),
                                  QStringLiteral("omarchy-default"),
                                  {QStringLiteral("omarchy_default"), QStringLiteral("terminal"), QStringLiteral("com.mitchellh.ghostty.desktop")});
        auto themeMatch = makeItem(QStringLiteral("theme:afterburn-phantom"), QStringLiteral("themes"),
                                   QStringLiteral("git-theme"),
                                   {QStringLiteral("theme_installed"), QStringLiteral("afterburn-phantom"), QStringLiteral("active")});
        auto pluginMatch = makeItem(QStringLiteral("plugin:ok.plugin"), QStringLiteral("plugins"),
                                    QStringLiteral("git-plugin"),
                                    {QStringLiteral("plugin_active"), QStringLiteral("ok.plugin"), QStringLiteral("active")});
        pluginMatch.source.commit = QStringLiteral("1111111");
        auto svcEnabled = makeItem(QStringLiteral("service:user/enabled.service"), QStringLiteral("services"),
                                   QStringLiteral("systemd-user"),
                                   {QStringLiteral("systemd_enabled"), QStringLiteral("user:enabled.service"), QStringLiteral("enabled")});
        auto miseMatch = makeItem(QStringLiteral("mise:node@22"), QStringLiteral("languages"),
                                  QStringLiteral("mise"),
                                  {QStringLiteral("mise_tool"), QStringLiteral("node"), QStringLiteral("22")});
        auto cfgMatch = makeItem(QStringLiteral("config:hypr/match.conf"), QStringLiteral("configs"),
                                 QStringLiteral("config-diff"),
                                 {QStringLiteral("path_exists"), QStringLiteral("~/.config/hypr/match.conf"),
                                  QStringLiteral("sha256:") + sha256Hex(matchContent)}, false, true);

        // NotInstalled items
        auto pkgMissing = makeItem(QStringLiteral("pkg:missing-pkg"), QStringLiteral("packages"),
                                   QStringLiteral("pacman-arch"),
                                   {QStringLiteral("pacman_pkg"), QStringLiteral("missing-pkg"), QStringLiteral("installed")});
        auto svcDisabled = makeItem(QStringLiteral("service:user/disabled.service"), QStringLiteral("services"),
                                    QStringLiteral("systemd-user"),
                                    {QStringLiteral("systemd_enabled"), QStringLiteral("user:disabled.service"), QStringLiteral("enabled")});
        auto gitPluginMissing = makeItem(QStringLiteral("plugin:remote.missing"), QStringLiteral("plugins"),
                                         QStringLiteral("git-plugin"),
                                         {QStringLiteral("plugin_active"), QStringLiteral("remote.missing"), QStringLiteral("active")});

        // Differs items
        auto browserDiffers = makeItem(QStringLiteral("default:browser"), QStringLiteral("defaults"),
                                       QStringLiteral("omarchy-default"),
                                       {QStringLiteral("omarchy_default"), QStringLiteral("browser"), QStringLiteral("vivaldi-stable.desktop")});
        auto pluginDirty = makeItem(QStringLiteral("plugin:dirty.plugin"), QStringLiteral("plugins"),
                                    QStringLiteral("git-plugin"),
                                    {QStringLiteral("plugin_active"), QStringLiteral("dirty.plugin"), QStringLiteral("active")});
        auto pluginInactiveDiff = makeItem(QStringLiteral("plugin:inactive.plugin"), QStringLiteral("plugins"),
                                           QStringLiteral("git-plugin"),
                                           {QStringLiteral("plugin_active"), QStringLiteral("inactive.plugin"), QStringLiteral("active")});
        auto cfgDiff = makeItem(QStringLiteral("config:hypr/diff.conf"), QStringLiteral("configs"),
                                QStringLiteral("config-diff"),
                                {QStringLiteral("path_exists"), QStringLiteral("~/.config/hypr/diff.conf"),
                                 QStringLiteral("sha256:") + sha256Hex(matchContent)}, false, true);
        auto miseDiff = makeItem(QStringLiteral("mise:python@3.13"), QStringLiteral("languages"),
                                 QStringLiteral("mise"),
                                 {QStringLiteral("mise_tool"), QStringLiteral("python"), QStringLiteral("3.13")});
        auto removedStillPresent = makeItem(QStringLiteral("pkg-removed:google-chrome"), QStringLiteral("packages"),
                                            QStringLiteral("omarchy-stock-base"),
                                            {QStringLiteral("pacman_pkg"), QStringLiteral("google-chrome"), QStringLiteral("absent")});

        // RemovedFromStock item
        auto removedAbsent = makeItem(QStringLiteral("pkg-removed:plain"), QStringLiteral("packages"),
                                      QStringLiteral("omarchy-stock-base"),
                                      {QStringLiteral("pacman_pkg"), QStringLiteral("plain"), QStringLiteral("absent")});

        // ManualOnly items
        auto fstabPresent = makeItem(QStringLiteral("fstab:/mnt/nas"), QStringLiteral("system"),
                                     QStringLiteral("etc-fstab"),
                                     {QStringLiteral("manual"), QStringLiteral("/etc/fstab"),
                                      QStringLiteral("10.0.0.10:/exports/media /mnt/nas nfs")}, false, false);
        auto etcPresent = makeItem(QStringLiteral("etc:/etc/udev/rules.d/99-present.rules"), QStringLiteral("system"),
                                   QStringLiteral("etc-file"),
                                   {QStringLiteral("path_exists"), QStringLiteral("/etc/udev/rules.d/99-present.rules"),
                                    QStringLiteral("sha256:") + sha256Hex("RULE=1\n")}, false, false);
        auto etcAbsent = makeItem(QStringLiteral("etc:/etc/udev/rules.d/99-absent.rules"), QStringLiteral("system"),
                                  QStringLiteral("etc-file"),
                                  {QStringLiteral("path_exists"), QStringLiteral("/etc/udev/rules.d/99-absent.rules"),
                                   QStringLiteral("file")}, false, false);
        auto localAppImageAbsent = makeItem(QStringLiteral("appimage:Custom.AppImage"), QStringLiteral("external_software"),
                                            QStringLiteral("appimage"),
                                            {QStringLiteral("path_exists"), QStringLiteral("~/Applications/Custom.AppImage"),
                                             QStringLiteral("file")}, false, true);

        imported.items = {pkgInstalled, termMatch, themeMatch, pluginMatch, svcEnabled, miseMatch, cfgMatch,
                          pkgMissing, svcDisabled, gitPluginMissing,
                          browserDiffers, pluginDirty, pluginInactiveDiff, cfgDiff, miseDiff, removedStillPresent,
                          removedAbsent,
                          fstabPresent, etcPresent, etcAbsent, localAppImageAbsent};

        // Stacks covering every aggregation outcome
        omakit::CompositeStack stInstalled;
        stInstalled.id = QStringLiteral("stack:all-installed");
        stInstalled.memberIds = {QStringLiteral("pkg:vivaldi"), QStringLiteral("etc:/etc/udev/rules.d/99-present.rules")};

        omakit::CompositeStack stPartial;
        stPartial.id = QStringLiteral("stack:partial");
        stPartial.memberIds = {QStringLiteral("pkg:vivaldi"), QStringLiteral("pkg:missing-pkg")};

        omakit::CompositeStack stMissing;
        stMissing.id = QStringLiteral("stack:missing");
        stMissing.memberIds = {QStringLiteral("pkg:missing-pkg"), QStringLiteral("service:user/disabled.service")};

        omakit::CompositeStack stManualOnly;
        stManualOnly.id = QStringLiteral("stack:manual");
        stManualOnly.memberIds = {QStringLiteral("etc:/etc/udev/rules.d/99-absent.rules"),
                                  QStringLiteral("appimage:Custom.AppImage")};

        imported.stacks = {stInstalled, stPartial, stMissing, stManualOnly};

        const auto reconciled = omakit::LiveReconciler::reconcile(imported, live, paths, false);

        // Declarative safety guarantee: command never executed
        QVERIFY(!QFileInfo::exists(poisonFile));

        // Verify Installed
        QCOMPARE(findItem(reconciled, QStringLiteral("pkg:vivaldi"))->liveStatus, omakit::LiveStatus::Installed);
        QCOMPARE(findItem(reconciled, QStringLiteral("default:terminal"))->liveStatus, omakit::LiveStatus::Installed);
        QCOMPARE(findItem(reconciled, QStringLiteral("theme:afterburn-phantom"))->liveStatus, omakit::LiveStatus::Installed);
        QCOMPARE(findItem(reconciled, QStringLiteral("plugin:ok.plugin"))->liveStatus, omakit::LiveStatus::Installed);
        QCOMPARE(findItem(reconciled, QStringLiteral("service:user/enabled.service"))->liveStatus, omakit::LiveStatus::Installed);
        QCOMPARE(findItem(reconciled, QStringLiteral("mise:node@22"))->liveStatus, omakit::LiveStatus::Installed);
        QCOMPARE(findItem(reconciled, QStringLiteral("config:hypr/match.conf"))->liveStatus, omakit::LiveStatus::Installed);

        // Verify NotInstalled
        QCOMPARE(findItem(reconciled, QStringLiteral("pkg:missing-pkg"))->liveStatus, omakit::LiveStatus::NotInstalled);
        QCOMPARE(findItem(reconciled, QStringLiteral("service:user/disabled.service"))->liveStatus, omakit::LiveStatus::NotInstalled);
        QCOMPARE(findItem(reconciled, QStringLiteral("plugin:remote.missing"))->liveStatus, omakit::LiveStatus::NotInstalled);

        // Verify Differs
        QCOMPARE(findItem(reconciled, QStringLiteral("default:browser"))->liveStatus, omakit::LiveStatus::Differs);
        QCOMPARE(findItem(reconciled, QStringLiteral("plugin:dirty.plugin"))->liveStatus, omakit::LiveStatus::Differs);
        QCOMPARE(findItem(reconciled, QStringLiteral("plugin:inactive.plugin"))->liveStatus, omakit::LiveStatus::Differs);
        QCOMPARE(findItem(reconciled, QStringLiteral("config:hypr/diff.conf"))->liveStatus, omakit::LiveStatus::Differs);
        QCOMPARE(findItem(reconciled, QStringLiteral("mise:python@3.13"))->liveStatus, omakit::LiveStatus::Differs);
        QCOMPARE(findItem(reconciled, QStringLiteral("pkg-removed:google-chrome"))->liveStatus, omakit::LiveStatus::Differs);

        // Verify RemovedFromStock
        QCOMPARE(findItem(reconciled, QStringLiteral("pkg-removed:plain"))->liveStatus, omakit::LiveStatus::RemovedFromStock);

        // Verify ManualOnly + informative liveDetails
        const auto *rFstab = findItem(reconciled, QStringLiteral("fstab:/mnt/nas"));
        QCOMPARE(rFstab->liveStatus, omakit::LiveStatus::ManualOnly);
        QVERIFY(rFstab->liveDetail.contains(QLatin1String("found")));

        const auto *rEtcPres = findItem(reconciled, QStringLiteral("etc:/etc/udev/rules.d/99-present.rules"));
        QCOMPARE(rEtcPres->liveStatus, omakit::LiveStatus::ManualOnly);
        QVERIFY(rEtcPres->liveDetail.contains(QLatin1String("Matches")));

        const auto *rEtcAbs = findItem(reconciled, QStringLiteral("etc:/etc/udev/rules.d/99-absent.rules"));
        QCOMPARE(rEtcAbs->liveStatus, omakit::LiveStatus::ManualOnly);
        QVERIFY(rEtcAbs->liveDetail.contains(QLatin1String("Absent")));

        QCOMPARE(findItem(reconciled, QStringLiteral("appimage:Custom.AppImage"))->liveStatus, omakit::LiveStatus::ManualOnly);

        // Verify stack aggregations
        const auto *rStInst = findStack(reconciled, QStringLiteral("stack:all-installed"));
        QCOMPARE(rStInst->liveStatus, omakit::LiveStatus::Installed);
        QCOMPARE(rStInst->installedMemberCount, 2);
        QCOMPARE(rStInst->totalMemberCount, 2);
        QVERIFY(rStInst->active);

        const auto *rStPart = findStack(reconciled, QStringLiteral("stack:partial"));
        QCOMPARE(rStPart->liveStatus, omakit::LiveStatus::Differs);
        QCOMPARE(rStPart->installedMemberCount, 1);
        QCOMPARE(rStPart->totalMemberCount, 2);

        const auto *rStMiss = findStack(reconciled, QStringLiteral("stack:missing"));
        QCOMPARE(rStMiss->liveStatus, omakit::LiveStatus::NotInstalled);
        QCOMPARE(rStMiss->installedMemberCount, 0);
        QCOMPARE(rStMiss->totalMemberCount, 2);

        const auto *rStMan = findStack(reconciled, QStringLiteral("stack:manual"));
        QCOMPARE(rStMan->liveStatus, omakit::LiveStatus::ManualOnly);
        QCOMPARE(rStMan->installedMemberCount, 0);
        QCOMPARE(rStMan->totalMemberCount, 2);

        // Audit mode check: pkg-removed:google-chrome when installed locally reports Installed
        const auto auditReconciled = omakit::LiveReconciler::reconcile(imported, live, paths, true);
        QCOMPARE(findItem(auditReconciled, QStringLiteral("pkg-removed:google-chrome"))->liveStatus,
                 omakit::LiveStatus::Installed);
}

void ReconcilerTests::parsesLiveSampleManifestIfPresent() {
        const QString samplePath =
            QDir::homePath() + QStringLiteral("/Documents/Omarchy-System-Report/omarchy-customization-manifest.json");
        if (!QFileInfo::exists(samplePath))
            QSKIP("Host sample manifest not present");

        const auto res = omakit::ManifestStore::loadFromFile(samplePath);
        QVERIFY2(res.ok, qPrintable(res.error));
        QVERIFY(res.document.items.size() > 50);
        QVERIFY(!res.document.stacks.isEmpty());

        // Verify portal secret line is preserved intact if hyprland-portals.conf is present
        if (const auto *portal = findItem(res.document, QStringLiteral("config:xdg-desktop-portal/hyprland-portals.conf"))) {
            if (portal->configDiff.unifiedDiff.contains(QLatin1String("org.freedesktop.impl.portal.Secret"))) {
                QVERIFY(!portal->configDiff.unifiedDiff.contains(QLatin1String("org.freedesktop.impl.portal.Secret=[REDACTED]")));
            }
        }
}

void ReconcilerTests::liveHostScanSanityIfOmarchyInstalled() {
    const auto paths = omakit::SystemPaths::systemDefaults();
    if (!QFileInfo::exists(paths.omarchyShareDir + QStringLiteral("/install/omarchy-base.packages")))
        QSKIP("Stock /usr/share/omarchy baseline not installed");

    QElapsedTimer timer;
    timer.start();
    const auto snap = omakit::SystemScanner::scanNow(paths);
    const qint64 elapsedMs = timer.elapsed();

    QVERIFY2(!snap.installedPackages.isEmpty(), "Expected live pacman packages to be discovered");
    QVERIFY(!snap.defaults.value(QStringLiteral("theme")).isEmpty());
    QVERIFY(!snap.manifest.machine.hostname.isEmpty());
    QVERIFY(!snap.manifest.semanticHash.isEmpty());
    QVERIFY2(elapsedMs < 15000, qPrintable(QStringLiteral("Live scan too slow: %1ms").arg(elapsedMs)));

    // Verify every scanned item carries valid v1.1 check_installed and liveStatus != Unknown
    for (const auto &it : snap.manifest.items) {
        QVERIFY2(!it.id.isEmpty(), "Item missing id");
        QVERIFY2(!it.checkInstalled.type.isEmpty(), qPrintable(QStringLiteral("Missing check_installed on ") + it.id));
        QVERIFY2(it.liveStatus != omakit::LiveStatus::Unknown,
                 qPrintable(QStringLiteral("Unknown liveStatus on ") + it.id));
    }

    // Reconciling the live sample manifest against the live snapshot should produce mostly Installed
    if (QFileInfo::exists(paths.defaultReportManifest)) {
        const auto loaded = omakit::ManifestStore::loadFromFile(paths.defaultReportManifest);
        QVERIFY(loaded.ok);
        const auto rec = omakit::LiveReconciler::reconcile(loaded.document, snap, paths, false);
        int installedCount = 0;
        for (const auto &it : rec.items) {
            if (it.liveStatus == omakit::LiveStatus::Installed)
                ++installedCount;
        }
        QVERIFY2(installedCount > 100, qPrintable(QStringLiteral("Expected >100 matching items on host, got %1").arg(installedCount)));
    }
}

void ReconcilerTests::dualTimestampsSemanticHashAndDriftDirection() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QDateTime tOld = omakit::parseIsoTimestamp(QStringLiteral("2026-10-01T12:00:00Z"));
    const QDateTime tMid = omakit::parseIsoTimestamp(QStringLiteral("2026-11-15T12:00:00Z"));
    const QDateTime tNew = omakit::parseIsoTimestamp(QStringLiteral("2026-12-10T12:00:00Z"));

    omakit::ManifestDocument doc;
    doc.generatedAt = omakit::formatIsoTimestamp(tMid);
    doc.machine.hostname = QStringLiteral("SourceBox");

    omakit::CustomizationItem cfg;
    cfg.id = QStringLiteral("config:hypr/bindings.lua");
    cfg.category = QStringLiteral("configs");
    cfg.subcategory = QStringLiteral("hypr");
    cfg.name = QStringLiteral("hypr: bindings.lua");
    cfg.paths = {QStringLiteral("~/.config/hypr/bindings.lua")};
    cfg.checkInstalled = {QStringLiteral("path_exists"), QStringLiteral("~/.config/hypr/bindings.lua"),
                          QStringLiteral("sha256:aaaa")};
    cfg.configDiff.sha256 = QStringLiteral("aaaa");
    cfg.machineCreatedAt = tOld;
    cfg.machineModifiedAt = tMid;
    cfg.machineTimestampSource = QStringLiteral("file_mtime");
    cfg.manifestAddedAt = tOld;
    cfg.manifestUpdatedAt = tMid;

    omakit::CustomizationItem pkg;
    pkg.id = QStringLiteral("pkg:missing-tool");
    pkg.category = QStringLiteral("packages");
    pkg.subcategory = QStringLiteral("arch-repo");
    pkg.name = QStringLiteral("missing-tool");
    pkg.checkInstalled = {QStringLiteral("pacman_pkg"), QStringLiteral("missing-tool"), QStringLiteral("installed")};
    pkg.manifestAddedAt = tOld;
    pkg.manifestUpdatedAt = tMid;

    doc.items = {cfg, pkg};

    // Semantic hash MUST ignore live machine timestamps
    const QString h1 = omakit::ManifestStore::computeSemanticHash(doc);
    doc.items[0].machineModifiedAt = tNew;
    QCOMPARE(omakit::ManifestStore::computeSemanticHash(doc), h1);

    // Save -> re-save unchanged preserves manifestAddedAt & manifestUpdatedAt
    const QString mfPath = dir.filePath(QStringLiteral("m.json"));
    doc.items[0].machineModifiedAt = tMid;
    QVERIFY(omakit::ManifestStore::saveToFile(doc, mfPath).ok);

    omakit::ManifestDocument docResave = doc;
    docResave.generatedAt = omakit::formatIsoTimestamp(tNew);
    docResave.items[0].manifestAddedAt = {};
    docResave.items[0].manifestUpdatedAt = {};
    docResave.items[1].source.version = QStringLiteral("2.0-1"); // meaningful change!
    docResave.items[1].manifestAddedAt = {};
    docResave.items[1].manifestUpdatedAt = {};
    QVERIFY(omakit::ManifestStore::saveToFile(docResave, mfPath).ok);

    const auto reloaded = omakit::ManifestStore::loadFromFile(mfPath);
    QVERIFY(reloaded.ok);
    QCOMPARE(reloaded.document.items[0].manifestAddedAt, tOld);
    QCOMPARE(reloaded.document.items[0].manifestUpdatedAt, tMid); // unchanged item kept old manifestUpdatedAt
    QCOMPARE(reloaded.document.items[1].manifestAddedAt, tOld);  // preserved addedAt
    QCOMPARE(reloaded.document.items[1].manifestUpdatedAt, tNew); // bumped because version changed!

    // Reconcile imported manifest against live snapshot where local file is NEWER and differs
    omakit::SystemPaths paths = omakit::SystemPaths::systemDefaults();
    paths.homeDir = dir.filePath(QStringLiteral("home"));
    paths.etcDir = dir.filePath(QStringLiteral("etc"));
    QVERIFY(writeFile(paths.homeDir + QStringLiteral("/.config/hypr/bindings.lua"), "local newer edit\n"));

    omakit::ScanSnapshot live;
    live.installedPackages.insert(QStringLiteral("omarchy"), QStringLiteral("4.6.1-1"));
    omakit::CustomizationItem liveCfg = cfg;
    liveCfg.machineModifiedAt = tNew;
    liveCfg.machineCreatedAt = tOld;
    liveCfg.machineTimestampSource = QStringLiteral("file_mtime");
    live.liveItemsById.insert(liveCfg.id, liveCfg);

    const auto rec = omakit::LiveReconciler::reconcile(reloaded.document, live, paths, false);
    const auto *rCfg = findItem(rec, cfg.id);
    const auto *rPkg = findItem(rec, pkg.id);
    QVERIFY(rCfg && rPkg);
    QCOMPARE(rCfg->liveStatus, omakit::LiveStatus::Differs);
    QCOMPARE(rCfg->machineModifiedAt, tNew);
    QCOMPARE(rCfg->manifestUpdatedAt, tMid);
    QCOMPARE(rCfg->driftDirection, QStringLiteral("machine_newer"));
    QCOMPARE(rPkg->liveStatus, omakit::LiveStatus::NotInstalled);
    QCOMPARE(rPkg->driftDirection, QStringLiteral("only_manifest"));
    QVERIFY(!rPkg->machineModifiedAt.isValid());
}

void ReconcilerTests::threeWayLiveVsManifestDiffAndPlainSummary() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    omakit::SystemPaths paths = omakit::SystemPaths::systemDefaults();
    paths.homeDir = dir.filePath(QStringLiteral("home"));
    paths.omarchyShareDir = dir.filePath(QStringLiteral("omarchy-share"));
    paths.etcDir = dir.filePath(QStringLiteral("etc"));

    // Stock file vs manifest patch vs live machine edit (3-way diff!)
    const QString stockPath = paths.omarchyShareDir + QStringLiteral("/config/hypr/bindings.lua");
    QVERIFY(writeFile(stockPath, "line1\nline2\nline3\n"));
    const QString livePath = paths.homeDir + QStringLiteral("/.config/hypr/bindings.lua");
    QVERIFY(writeFile(livePath, "line1\nline2-live\nline3\nAPI_KEY=supersecretvalue123\n"));

    omakit::ManifestDocument doc;
    doc.machine.hostname = QStringLiteral("SourceBox");
    doc.generatedAt = QStringLiteral("2026-12-01T12:00:00Z");

    omakit::CustomizationItem cfg;
    cfg.id = QStringLiteral("config:hypr/bindings.lua");
    cfg.category = QStringLiteral("configs");
    cfg.subcategory = QStringLiteral("hypr");
    cfg.name = QStringLiteral("hypr: bindings.lua");
    cfg.manifestStatus = QStringLiteral("locally_modified");
    cfg.paths = {QStringLiteral("~/.config/hypr/bindings.lua")};
    cfg.checkInstalled = {QStringLiteral("path_exists"), QStringLiteral("~/.config/hypr/bindings.lua"),
                          QStringLiteral("sha256:0000")};
    cfg.configDiff.stockPath = stockPath;
    cfg.configDiff.unifiedDiff = QStringLiteral("--- stock\n+++ manifest\n@@ -1,3 +1,3 @@\n line1\n-line2\n+line2-manifest\n line3\n");
    doc.items = {cfg};

    omakit::ScanSnapshot live;
    live.installedPackages.insert(QStringLiteral("omarchy"), QStringLiteral("4.6.1-1"));

    const auto rec = omakit::LiveReconciler::reconcile(doc, live, paths, false);
    const auto *rCfg = findItem(rec, cfg.id);
    QVERIFY(rCfg);
    QCOMPARE(rCfg->liveStatus, omakit::LiveStatus::Differs);
    QCOMPARE(rCfg->configDiff.addedLines, 1);
    QCOMPARE(rCfg->configDiff.removedLines, 1);
    QVERIFY(!rCfg->configDiff.liveUnifiedDiff.isEmpty());
    QVERIFY(rCfg->configDiff.liveUnifiedDiff.contains(QLatin1String("-line2-live")));
    QVERIFY(rCfg->configDiff.liveUnifiedDiff.contains(QLatin1String("+line2-manifest")));
    // Secrets from live file MUST be redacted in liveUnifiedDiff
    QVERIFY(!rCfg->configDiff.liveUnifiedDiff.contains(QLatin1String("supersecretvalue123")));
    QVERIFY(rCfg->configDiff.liveUnifiedDiff.contains(QLatin1String("[REDACTED]")));
    QVERIFY(rCfg->configDiff.liveAddedLines >= 1);
    QVERIFY(rCfg->configDiff.liveRemovedLines >= 2);
    QVERIFY(rCfg->plainSummary.contains(QLatin1String("Differs from manifest")));
}

void ReconcilerTests::stateStoreHistoryScanIndexAndOverrides() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    omakit::SystemPaths paths = omakit::SystemPaths::systemDefaults();
    paths.homeDir = dir.filePath(QStringLiteral("home"));
    paths.stateDir = dir.filePath(QStringLiteral("state"));
    paths.backupDir = paths.stateDir + QStringLiteral("/backups");
    paths.configDir = dir.filePath(QStringLiteral("config"));

    omakit::StateStore store(paths);

    // 1. Action history JSONL append, newest-first load, latest lookup, clear
    omakit::ActionHistoryEntry e1;
    e1.timestamp = QStringLiteral("2026-12-10T10:00:00Z");
    e1.itemId = QStringLiteral("pkg:ghostty");
    e1.itemName = QStringLiteral("Install ghostty");
    e1.action = QStringLiteral("install");
    e1.success = true;
    e1.durationMs = 1234;
    QVERIFY(store.appendHistory(e1));

    omakit::ActionHistoryEntry e2 = e1;
    e2.timestamp = QStringLiteral("2026-12-12T15:00:00Z");
    e2.action = QStringLiteral("uninstall");
    e2.backupId = QStringLiteral("20261212-ghostty");
    QVERIFY(store.appendHistory(e2));

    const auto loaded = store.loadHistory(50);
    QCOMPARE(loaded.size(), 2);
    QCOMPARE(loaded.at(0).action, QStringLiteral("uninstall")); // newest first
    QCOMPARE(loaded.at(1).action, QStringLiteral("install"));
    const auto latest = store.latestHistoryByItemId();
    QCOMPARE(latest.value(QStringLiteral("pkg:ghostty")).backupId, QStringLiteral("20261212-ghostty"));

    // 2. Scan index backfills missing OS timestamps and preserves firstSeen across scans
    omakit::ManifestDocument doc;
    doc.generatedAt = QStringLiteral("2026-12-01T00:00:00Z");
    omakit::CustomizationItem it;
    it.id = QStringLiteral("pkg:ghostty");
    it.category = QStringLiteral("packages");
    it.name = QStringLiteral("ghostty");
    it.portability = omakit::Portability::Portable;
    doc.items = {it};
    QVERIFY(store.updateScanIndex(doc));
    QCOMPARE(doc.items[0].machineTimestampSource, QStringLiteral("omakit_scan_index"));
    const QDateTime firstSeen = doc.items[0].machineCreatedAt;
    QVERIFY(firstSeen.isValid());

    omakit::ManifestDocument doc2 = doc;
    doc2.generatedAt = QStringLiteral("2026-12-14T00:00:00Z");
    doc2.items[0].machineCreatedAt = {};
    doc2.items[0].machineModifiedAt = {};
    doc2.items[0].machineTimestampSource.clear();
    QVERIFY(store.updateScanIndex(doc2));
    QCOMPARE(doc2.items[0].machineCreatedAt, firstSeen);
    QCOMPARE(doc2.items[0].machineModifiedAt, firstSeen); // unchanged fingerprint kept original timestamp

    // 3. Overrides persistence & application
    QHash<QString, omakit::ItemOverride> ovs;
    ovs.insert(QStringLiteral("pkg:ghostty"),
               {QStringLiteral("Primary dev terminal"), QStringLiteral("personal"), true});
    QVERIFY(store.saveOverrides(ovs));
    const auto ovLoaded = store.loadOverrides();
    QCOMPARE(ovLoaded.value(QStringLiteral("pkg:ghostty")).note, QStringLiteral("Primary dev terminal"));
    QCOMPARE(ovLoaded.value(QStringLiteral("pkg:ghostty")).portability, QStringLiteral("personal"));
    QVERIFY(ovLoaded.value(QStringLiteral("pkg:ghostty")).ignored);

    omakit::StateStore::applyOverrides(doc2, ovLoaded);
    omakit::StateStore::enrichWithHistory(doc2, latest);
    QCOMPARE(doc2.items[0].portability, omakit::Portability::Personal);
    QCOMPARE(doc2.items[0].originalPortability, omakit::Portability::Portable);
    QCOMPARE(doc2.items[0].userNote, QStringLiteral("Primary dev terminal"));
    QVERIFY(doc2.items[0].ignored);
    QCOMPARE(doc2.items[0].lastAppliedAction, QStringLiteral("uninstall"));
    QCOMPARE(doc2.items[0].lastBackupId, QStringLiteral("20261212-ghostty"));

    QVERIFY(store.clearHistory());
    QVERIFY(store.loadHistory().isEmpty());
}

void ReconcilerTests::phase3ScannerFlatpakDropinsFontsRulesAndBatchedPacmanQo() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString home = dir.filePath("home");
    const QString sysRoot = dir.filePath("sys");
    const QString etcDir = sysRoot + "/etc";
    const QString shareDir = dir.filePath("share/omarchy");
    const QString binDir = dir.filePath("bin");
    const QString configDir = dir.filePath("omakit-config");

    QVERIFY(writeFile(etcDir + "/pacman.conf", "[omarchy]\nServer = https://pkgs.omarchy.org/stable/$arch\n"));
    QVERIFY(writeFile(shareDir + "/version", "4.6.1\n"));
    QVERIFY(writeFile(shareDir + "/install/omarchy-base.packages", "omarchy\n"));

    // Batched pacman -Qo mock: /opt/owned is owned, /opt/custom is unowned
    const QString optOwned = sysRoot + "/opt/owned";
    const QString optCustom = sysRoot + "/opt/custom";
    QDir().mkpath(optOwned);
    QDir().mkpath(optCustom);
    const QString qoLog = dir.filePath("pacman-qo.log");
    const QString fakePacman = binDir + "/pacman";
    QVERIFY(writeFile(fakePacman,
                      "#!/bin/bash\n"
                      "case \"$1\" in\n"
                      "  -Q) echo 'omarchy 4.6.1-1' ;;\n"
                      "  -Qe) echo 'omarchy 4.6.1-1' ;;\n"
                      "  -Qm) ;;\n"
                      "  -Qi) ;;\n"
                      "  -Sl) ;;\n"
                      "  -T) exit 0 ;;\n"
                      "  -Qo)\n"
                      "    echo \"$*\" >> '" + qoLog.toUtf8() + "'\n"
                      "    shift\n"
                      "    rc=0\n"
                      "    for p in \"$@\"; do\n"
                      "      if [[ \"$p\" == */owned ]]; then\n"
                      "        echo \"$p is owned by owned-pkg 1.0-1\"\n"
                      "      else\n"
                      "        echo \"error: No package owns $p\" >&2\n"
                      "        rc=1\n"
                      "      fi\n"
                      "    done\n"
                      "    exit $rc ;;\n"
                      "esac\n"
                      "exit 0\n",
                      true));

    // Mock flatpak binary
    const QString fakeFlatpak = binDir + "/flatpak";
    QVERIFY(writeFile(fakeFlatpak,
                      "#!/bin/bash\n"
                      "printf 'com.example.Notes\\tExample Notes\\t1.4.0\\tflathub\\n'\n",
                      true));

    // User & system systemd drop-ins
    QVERIFY(writeFile(home + "/.config/systemd/user/waybar.service.d/override.conf", "[Service]\nRestart=always\n"));
    QVERIFY(writeFile(etcDir + "/systemd/system/docker.service.d/limits.conf", "[Service]\nLimitNOFILE=65535\n"));

    // User font collection
    QVERIFY(writeFile(home + "/.local/share/fonts/MonoCustom/MonoCustom.ttf", "FAKEFONTBYTES"));

    // Extensible rules.json adding a custom config area + bundled plugin
    QVERIFY(writeFile(configDir + "/rules.json",
                      R"JSON({"extra_config_areas": ["mycustomapp"], "bundled_plugins": ["vendor.bundled"]})JSON"));
    QVERIFY(writeFile(home + "/.config/mycustomapp/settings.toml", "theme = \"dark\"\n"));
    QVERIFY(writeFile(home + "/.config/omarchy/plugins/vendor.bundled/manifest.json",
                      R"JSON({"id":"vendor.bundled","name":"Vendor Bundled"})JSON"));

    omakit::SystemPaths paths = omakit::SystemPaths::systemDefaults();
    paths.homeDir = home;
    paths.etcDir = etcDir;
    paths.omarchyShareDir = shareDir;
    paths.omarchyBinDir = binDir;
    paths.configDir = configDir;
    paths.pacmanBin = fakePacman;
    paths.flatpakBin = fakeFlatpak;
    paths.systemctlBin = binDir + "/missing-systemctl";
    paths.miseBin = binDir + "/missing-mise";

    const auto snap = omakit::SystemScanner::scanNow(paths);
    QVERIFY(snap.installedFlatpaks.contains("com.example.Notes"));
    QVERIFY(findItem(snap.manifest, "flatpak:com.example.Notes") != nullptr);
    QVERIFY(findItem(snap.manifest, "service-dropin:user/waybar.service.d/override.conf") != nullptr);
    const auto *sysDrop = findItem(snap.manifest, "service-dropin:system/docker.service.d/limits.conf");
    QVERIFY(sysDrop != nullptr);
    QVERIFY(!sysDrop->reinstall.supported);
    QVERIFY(!sysDrop->uninstall.supported);
    QVERIFY(findItem(snap.manifest, "font:monocustom") != nullptr);
    QVERIFY(findItem(snap.manifest, "config:mycustomapp/settings.toml") != nullptr);
    const auto *bundledPl = findItem(snap.manifest, "plugin:vendor.bundled");
    QVERIFY(bundledPl != nullptr);
    QCOMPARE(bundledPl->source.type, QStringLiteral("bundled-by-package"));

    // Batched pacman -Qo skipped /opt/owned and kept /opt/custom in a single /opt invocation
    QVERIFY(findItem(snap.manifest, "external:owned") == nullptr);
    QVERIFY(findItem(snap.manifest, "external:custom") != nullptr);
    QFile qoFile(qoLog);
    QVERIFY(qoFile.open(QIODevice::ReadOnly));
    const QString qoText = QString::fromUtf8(qoFile.readAll());
    QVERIFY(qoText.contains(optOwned) && qoText.contains(optCustom));

    // Reconcile flatpak_app probe: installed when present, not_installed when absent
    const auto recPresent = omakit::LiveReconciler::reconcile(snap.manifest, snap, paths, false);
    QCOMPARE(findItem(recPresent, "flatpak:com.example.Notes")->liveStatus, omakit::LiveStatus::Installed);

    omakit::ScanSnapshot emptySnap = snap;
    emptySnap.installedFlatpaks.clear();
    const auto recMissing = omakit::LiveReconciler::reconcile(snap.manifest, emptySnap, paths, false);
    QCOMPARE(findItem(recMissing, "flatpak:com.example.Notes")->liveStatus, omakit::LiveStatus::NotInstalled);
    QCOMPARE(findItem(recMissing, "service-dropin:system/docker.service.d/limits.conf")->liveStatus,
             omakit::LiveStatus::ManualOnly);
}

void ReconcilerTests::phase3BundleRoundTripTraversalGuardAndBiDirectionalPull() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    omakit::SystemPaths paths = omakit::SystemPaths::systemDefaults();
    paths.homeDir = dir.filePath("home");
    paths.etcDir = dir.filePath("etc");
    paths.omarchyShareDir = dir.filePath("share/omarchy");
    paths.stateDir = dir.filePath("state");
    paths.backupDir = paths.stateDir + "/backups";

    QVERIFY(writeFile(paths.homeDir + "/.config/hypr/custom.conf",
                      "bind = SUPER, K, exec, foot\nAPI_KEY=topsecret999\n"));
    QVERIFY(writeFile(paths.homeDir + "/.local/share/fonts/MyFont/MyFont.ttf",
                      QByteArray("\x00\x01\x00\x00FONTBIN", 11)));
    QVERIFY(writeFile(paths.homeDir + "/.config/omarchy/plugins/user.demo/manifest.json",
                      R"JSON({"id":"user.demo","name":"Demo"})JSON"));

    omakit::ManifestDocument doc;
    doc.schemaVersion = "1.2";
    doc.generatedAt = "2026-12-01T10:00:00Z";
    doc.machine.hostname = "SourceBox";
    doc.machine.omarchyVersion = "4.6.1-1";

    omakit::CustomizationItem cfg;
    cfg.id = "config:hypr/custom.conf";
    cfg.category = "configs";
    cfg.subcategory = "hypr";
    cfg.name = "hypr: custom.conf";
    cfg.portability = omakit::Portability::Portable;
    cfg.paths = {"~/.config/hypr/custom.conf"};
    cfg.checkInstalled = {"path_exists", "~/.config/hypr/custom.conf", "file"};
    cfg.manifestAddedAt = omakit::parseIsoTimestamp("2026-11-01T00:00:00Z");
    cfg.manifestUpdatedAt = omakit::parseIsoTimestamp("2026-12-01T10:00:00Z");
    cfg.userNote = "Keep this note";

    omakit::CustomizationItem font;
    font.id = "font:myfont";
    font.category = "fonts";
    font.subcategory = "user-font";
    font.name = "MyFont";
    font.portability = omakit::Portability::Portable;
    font.paths = {"~/.local/share/fonts/MyFont"};
    font.checkInstalled = {"path_exists", "~/.local/share/fonts/MyFont", "directory"};

    omakit::CustomizationItem plugin;
    plugin.id = "plugin:user.demo";
    plugin.category = "plugins";
    plugin.subcategory = "local-plugin";
    plugin.source.type = "local-plugin";
    plugin.name = "Demo";
    plugin.portability = omakit::Portability::Portable;
    plugin.paths = {"~/.config/omarchy/plugins/user.demo"};
    plugin.checkInstalled = {"plugin_active", "user.demo", "installed"};

    omakit::CustomizationItem ignoredItem;
    ignoredItem.id = "pkg:ignored-pkg";
    ignoredItem.category = "packages";
    ignoredItem.name = "ignored-pkg";
    ignoredItem.portability = omakit::Portability::Portable;
    ignoredItem.ignored = true;

    omakit::CustomizationItem personalItem;
    personalItem.id = "pkg:personal-pkg";
    personalItem.category = "packages";
    personalItem.name = "personal-pkg";
    personalItem.portability = omakit::Portability::Personal;

    doc.items = {cfg, font, plugin, ignoredItem, personalItem};

    // 1. Export readiness + embedded JSON redacts secrets and filters ignored/personal
    omakit::BundleManager::ExportOptions opts;
    opts.includePersonal = false;
    opts.includeMachineSpecific = false;
    opts.embedPayloads = true;
    const auto readiness = omakit::BundleManager::computeExportReadiness(doc, paths, opts);
    QCOMPARE(readiness.totalExported, 3);
    QVERIFY(readiness.redactedSecretCount >= 1);

    int redacted = 0;
    int payloadItems = 0;
    const auto prepared = omakit::BundleManager::prepareExportDocument(doc, paths, opts, &redacted, &payloadItems);
    QCOMPARE(prepared.items.size(), 3);
    QVERIFY(redacted >= 1);
    QVERIFY(payloadItems >= 1);
    const auto *pCfg = findItem(prepared, cfg.id);
    QVERIFY(pCfg && !pCfg->payloadFiles.isEmpty());
    QVERIFY(!pCfg->payloadFiles.first().content.contains("topsecret999"));
    QVERIFY(pCfg->payloadFiles.first().content.contains("[REDACTED]"));

    // 2. Portable .omakit-bundle.tar.zst export -> inspect -> load round-trip
    const QString bundlePath = dir.filePath("test.omakit-bundle.tar.zst");
    const auto expRes = omakit::BundleManager::exportBundle(doc, bundlePath, paths, opts);
    QVERIFY2(expRes.ok, qPrintable(expRes.error));
    QCOMPARE(expRes.itemCount, 3);
    QVERIFY(expRes.payloadFileCount >= 3);
    QVERIFY(expRes.redactedSecretCount >= 1);
    QVERIFY(expRes.archiveSizeBytes > 0);

    const auto inspRes = omakit::BundleManager::inspectBundle(bundlePath);
    QVERIFY2(inspRes.ok, qPrintable(inspRes.error));
    QCOMPARE(inspRes.sourceHost, QStringLiteral("SourceBox"));
    QCOMPARE(inspRes.itemCount, 3);
    QVERIFY(inspRes.payloadFileCount >= 3);

    QString extractedDir;
    const auto loadRes = omakit::BundleManager::loadManifestOrBundle(bundlePath, &extractedDir);
    QVERIFY2(loadRes.ok, qPrintable(loadRes.error));
    QVERIFY(!extractedDir.isEmpty());
    QVERIFY(!loadRes.document.bundleRootDir.isEmpty());
    QCOMPARE(loadRes.document.items.size(), 3);
    const auto *lFont = findItem(loadRes.document, "font:myfont");
    QVERIFY(lFont && lFont->payloadFiles.size() == 1);
    QVERIFY(lFont->payloadFiles.first().isBinary);
    QVERIFY(QFileInfo(loadRes.document.bundleRootDir + "/" + lFont->payloadFiles.first().bundleRelPath).isFile());
    QDir(extractedDir).removeRecursively();

    // 3. Path traversal archive MUST be rejected before extraction!
    const QString badTar = dir.filePath("evil.omakit-bundle.tar.zst");
    const QString badStage = dir.filePath("bad-stage");
    QVERIFY(writeFile(badStage + "/safe.txt", "x"));
    QProcess tarProc;
    tarProc.start("/usr/bin/tar", {"--zstd", "-cf", badTar, "-C", badStage,
                                   "--transform=s,^safe.txt,../escape.txt,", "safe.txt"});
    QVERIFY(tarProc.waitForFinished(5000));
    QCOMPARE(tarProc.exitCode(), 0);
    const auto badInsp = omakit::BundleManager::inspectBundle(badTar);
    QVERIFY(!badInsp.ok);
    QVERIFY(badInsp.error.contains("unsafe", Qt::CaseInsensitive)
            || badInsp.error.contains("traversal", Qt::CaseInsensitive)
            || badInsp.error.contains("path", Qt::CaseInsensitive));
    QString badExtract;
    const auto badLoad = omakit::BundleManager::loadManifestOrBundle(badTar, &badExtract);
    QVERIFY(!badLoad.ok);
    QVERIFY(badExtract.isEmpty());

    // 4. Bi-directional pull/absorb preserves manifestAddedAt & userNote, bumps manifestUpdatedAt
    QVERIFY(writeFile(paths.homeDir + "/.config/hypr/custom.conf", "bind = SUPER, M, exec, foot\n"));
    omakit::ScanSnapshot liveSnap;
    omakit::CustomizationItem liveCfg = cfg;
    liveCfg.configDiff.content = "bind = SUPER, M, exec, foot\n";
    liveCfg.configDiff.sha256 = "newsha256";
    liveCfg.machineModifiedAt = omakit::parseIsoTimestamp("2026-12-14T12:00:00Z");
    liveSnap.liveItemsById.insert(liveCfg.id, liveCfg);

    QString absorbErr;
    QVERIFY2(omakit::BundleManager::absorbItemFromLive(doc, cfg.id, liveSnap, paths, &absorbErr),
             qPrintable(absorbErr));
    const auto *absorbed = findItem(doc, cfg.id);
    QVERIFY(absorbed);
    QCOMPARE(absorbed->manifestAddedAt, omakit::parseIsoTimestamp("2026-11-01T00:00:00Z"));
    QCOMPARE(absorbed->userNote, QStringLiteral("Keep this note"));
    QVERIFY(absorbed->manifestUpdatedAt > omakit::parseIsoTimestamp("2026-12-01T10:00:00Z"));
    QVERIFY(absorbed->configDiff.content.contains("SUPER, M"));
}

QTEST_MAIN(ReconcilerTests)
#include "reconciler_tests.moc"
