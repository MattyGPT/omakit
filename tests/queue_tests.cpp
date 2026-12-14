#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QWindow>
#include <QtTest>

#include <sys/stat.h>

#include "backupmanager.h"
#include "cli.h"
#include "executionqueue.h"

namespace {

bool writeScript(const QString &path, const QByteArray &body) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    if (f.write("#!/bin/bash\n" + body) < 0)
        return false;
    f.close();
    return ::chmod(QFile::encodeName(path).constData(), 0755) == 0;
}

QByteArray readFile(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
}

omakit::SystemPaths makeQueuePaths(const QTemporaryDir &tmp) {
    omakit::SystemPaths p;
    p.homeDir = tmp.filePath("home");
    p.omarchyShareDir = tmp.filePath("omarchy-share");
    p.etcDir = tmp.filePath("etc");
    p.stateDir = p.homeDir + "/.local/state/omakit";
    p.backupDir = p.stateDir + "/backups";
    p.omarchyBinDir = tmp.filePath("omarchy-bin");
    p.omarchyShellBin = tmp.filePath("omarchy-bin/omarchy-shell");
    p.pkexecBin = tmp.filePath("fake-bin/pkexec");
    p.pacmanBin = tmp.filePath("fake-bin/pacman");
    QDir().mkpath(p.homeDir);
    QDir().mkpath(p.omarchyShareDir);
    QDir().mkpath(p.omarchyBinDir);
    QDir().mkpath(tmp.filePath("fake-bin"));
    return p;
}

} // namespace

class QueueTests : public QObject {
    Q_OBJECT

private slots:
    void stripAnsiAndAsyncMergedStreaming() {
        QCOMPARE(omakit::ExecutionQueue::stripAnsi("\x1b[32mhello\x1b[0m \x1b]0;title\x07world"),
                 QString("hello world"));

        QTemporaryDir tmp;
        const auto paths = makeQueuePaths(tmp);
        const QString script = tmp.filePath("emit.sh");
        QVERIFY(writeScript(script,
                            "printf '\\033[32mline-one\\033[0m\\n'\n"
                            "printf '\\033[31merr-two\\033[0m\\n' >&2\n"));

        omakit::ExecutionQueue queue(paths);
        QSignalSpy startedSpy(&queue, &omakit::ExecutionQueue::jobStarted);
        QSignalSpy finishedSpy(&queue, &omakit::ExecutionQueue::jobFinished);
        QSignalSpy drainedSpy(&queue, &omakit::ExecutionQueue::queueDrained);

        omakit::ActionStep step;
        step.id = "step:stream";
        step.label = "Stream test";
        step.itemId = "pkg:demo";
        step.program = script;
        queue.enqueueStep(step);

        QCOMPARE(queue.count(), 1);
        QCOMPARE(queue.queuedCount(), 1);
        QVERIFY(queue.containsTargetId("pkg:demo"));

        queue.start();
        QTRY_COMPARE_WITH_TIMEOUT(drainedSpy.count(), 1, 5000);

        QVERIFY(!queue.isRunning());
        QCOMPARE(startedSpy.count(), 1);
        QCOMPARE(finishedSpy.count(), 1);
        QCOMPARE(queue.succeededCount(), 1);
        QCOMPARE(queue.failedCount(), 0);
        QCOMPARE(drainedSpy.at(0).at(0).toInt(), 1);
        QCOMPARE(drainedSpy.at(0).at(1).toInt(), 0);

        const QString log = queue.data(queue.index(0), omakit::ExecutionQueue::LogRole).toString();
        QVERIFY(log.contains("line-one"));
        QVERIFY(log.contains("err-two"));
        QVERIFY(!log.contains("\x1b["));
        QVERIFY(queue.combinedLog().contains("line-one"));
    }

    void polkitExpectInvokedWithExactArgvBeforePkexec() {
        QTemporaryDir tmp;
        const auto paths = makeQueuePaths(tmp);
        const QString polkitLog = tmp.filePath("polkit.log");
        const QString pkexecLog = tmp.filePath("pkexec.log");

        QVERIFY(writeScript(paths.omarchyShellBin,
                            "printf '%s\\n' \"$@\" > '" + polkitLog.toUtf8() + "'\n"));
        QVERIFY(writeScript(paths.pkexecBin,
                            "if [[ ! -f '" + polkitLog.toUtf8() + "' ]]; then\n"
                            "  echo 'polkit expect was NOT called before pkexec' >&2\n"
                            "  exit 9\n"
                            "fi\n"
                            "printf '%s\\n' \"$@\" > '" + pkexecLog.toUtf8() + "'\n"));

        omakit::ExecutionQueue queue(paths);
        QSignalSpy drainedSpy(&queue, &omakit::ExecutionQueue::queueDrained);

        omakit::ActionStep step;
        step.id = "step:elevated";
        step.label = "Install package ghostty";
        step.itemId = "pkg:ghostty";
        step.program = paths.pkexecBin;
        step.arguments = {paths.pacmanBin, "-S", "--noconfirm", "--needed", "--", "ghostty"};
        step.requiresElevation = true;
        step.isPacmanTransaction = true;
        step.polkitReason = "Omakit: Install package ghostty";
        queue.enqueueStep(step);

        QCOMPARE(queue.elevatedQueuedCount(), 1);
        queue.start();
        QTRY_COMPARE_WITH_TIMEOUT(drainedSpy.count(), 1, 5000);
        QCOMPARE(queue.succeededCount(), 1);

        const QStringList polkitArgs = QString::fromUtf8(readFile(polkitLog)).split('\n', Qt::SkipEmptyParts);
        QCOMPARE(polkitArgs.size(), 5);
        QCOMPARE(polkitArgs.at(0), QString("-q"));
        QCOMPARE(polkitArgs.at(1), QString("omarchy.polkit"));
        QCOMPARE(polkitArgs.at(2), QString("expect"));
        QCOMPARE(polkitArgs.at(3), step.arguments.join(' '));
        QCOMPARE(polkitArgs.at(4), QString("Omakit: Install package ghostty"));

        const QStringList pkexecArgs = QString::fromUtf8(readFile(pkexecLog)).split('\n', Qt::SkipEmptyParts);
        QCOMPARE(pkexecArgs, step.arguments);
    }

    void automaticBackupSnapshotBeforeDestructiveStep() {
        QTemporaryDir tmp;
        const auto paths = makeQueuePaths(tmp);

        const QString targetFile = paths.homeDir + "/.config/omarchy/hooks/theme-set.d/99-custom";
        QVERIFY(writeScript(targetFile, "echo custom-hook\n"));

        omakit::ExecutionQueue queue(paths);
        QSignalSpy drainedSpy(&queue, &omakit::ExecutionQueue::queueDrained);

        omakit::ActionStep step;
        step.id = "hook:remove";
        step.label = "Remove custom hook";
        step.itemId = "hook:theme-set.d/99-custom";
        step.action = omakit::ActionKind::Uninstall;
        step.program = "/usr/bin/rm";
        step.arguments = {"-f", "--", targetFile};
        step.isDestructive = true;
        step.backupPaths = {targetFile};
        queue.enqueueStep(step);

        QVERIFY(queue.hasDestructiveQueued());
        queue.start();
        QTRY_COMPARE_WITH_TIMEOUT(drainedSpy.count(), 1, 5000);

        QCOMPARE(queue.succeededCount(), 1);
        QVERIFY(!QFileInfo::exists(targetFile));

        const QString backupDir = queue.data(queue.index(0), omakit::ExecutionQueue::BackupDirRole).toString();
        QVERIFY(!backupDir.isEmpty());
        QVERIFY(QFileInfo::exists(backupDir + "/metadata.json"));

        // Restore using BackupManager and confirm file returns intact
        omakit::BackupManager mgr(paths);
        const auto restored = mgr.restoreBackup(backupDir);
        QVERIFY2(restored.ok, qPrintable(restored.error));
        QVERIFY(readFile(targetFile).contains("custom-hook"));
    }

    void cancelTerminatesNormalStepAndSkipsRemaining() {
        QTemporaryDir tmp;
        const auto paths = makeQueuePaths(tmp);

        const QString step1Script = tmp.filePath("slow.sh");
        const QString step2Marker = tmp.filePath("step2-ran");
        const QString step2Script = tmp.filePath("step2.sh");

        QVERIFY(writeScript(step1Script, "echo running-step1\nsleep 20\n"));
        QVERIFY(writeScript(step2Script, "touch '" + step2Marker.toUtf8() + "'\n"));

        omakit::ExecutionQueue queue(paths);
        QSignalSpy drainedSpy(&queue, &omakit::ExecutionQueue::queueDrained);

        omakit::ActionStep s1;
        s1.id = "s1";
        s1.label = "Slow step";
        s1.itemId = "item:1";
        s1.program = step1Script;

        omakit::ActionStep s2;
        s2.id = "s2";
        s2.label = "Second step";
        s2.itemId = "item:2";
        s2.program = step2Script;

        queue.enqueueStep(s1);
        queue.enqueueStep(s2);

        queue.start();
        QTRY_COMPARE_WITH_TIMEOUT(queue.runningCount(), 1, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(queue.combinedLog().contains("running-step1"), 3000);

        queue.cancel();
        QTRY_COMPARE_WITH_TIMEOUT(drainedSpy.count(), 1, 5000);

        QVERIFY(!queue.isRunning());
        QVERIFY(!queue.isCancelPending());
        QCOMPARE(queue.data(queue.index(0), omakit::ExecutionQueue::StatusRole).toString(), QString("cancelled"));
        QCOMPARE(queue.data(queue.index(1), omakit::ExecutionQueue::StatusRole).toString(), QString("cancelled"));
        QVERIFY(!QFileInfo::exists(step2Marker));
    }

    void cancelNeverKillsActivePacmanTransaction() {
        QTemporaryDir tmp;
        const auto paths = makeQueuePaths(tmp);

        const QString startedMarker = tmp.filePath("pacman-started");
        const QString committedMarker = tmp.filePath("pacman-committed");
        const QString step2Marker = tmp.filePath("step2-ran");
        const QString fakePacmanTx = tmp.filePath("fake-pacman-tx.sh");
        const QString step2Script = tmp.filePath("step2.sh");

        QVERIFY(writeScript(fakePacmanTx,
                            "touch '" + startedMarker.toUtf8() + "'\n"
                            "sleep 0.35\n"
                            "touch '" + committedMarker.toUtf8() + "'\n"
                            "echo 'pacman commit finished'\n"));
        QVERIFY(writeScript(step2Script, "touch '" + step2Marker.toUtf8() + "'\n"));

        omakit::ExecutionQueue queue(paths);
        QSignalSpy drainedSpy(&queue, &omakit::ExecutionQueue::queueDrained);

        omakit::ActionStep pacStep;
        pacStep.id = "batch:pacman";
        pacStep.label = "Pacman transaction";
        pacStep.itemId = "pkg:demo";
        pacStep.program = fakePacmanTx;
        pacStep.isPacmanTransaction = true;

        omakit::ActionStep nextStep;
        nextStep.id = "after:pacman";
        nextStep.label = "Follow-up step";
        nextStep.itemId = "item:after";
        nextStep.program = step2Script;

        queue.enqueueStep(pacStep);
        queue.enqueueStep(nextStep);

        queue.start();
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(startedMarker), 3000);

        queue.cancel();
        QVERIFY(queue.isCancelPending());
        QTRY_COMPARE_WITH_TIMEOUT(drainedSpy.count(), 1, 5000);

        // Active pacman step MUST finish cleanly; queued follow-up MUST be cancelled!
        QVERIFY(QFileInfo::exists(committedMarker));
        QVERIFY(!QFileInfo::exists(step2Marker));
        QCOMPARE(queue.data(queue.index(0), omakit::ExecutionQueue::StatusRole).toString(), QString("succeeded"));
        QCOMPARE(queue.data(queue.index(1), omakit::ExecutionQueue::StatusRole).toString(), QString("cancelled"));
    }

    void retryFailedDismissCompletedRemoveAtAndBlockedPlan() {
        QTemporaryDir tmp;
        const auto paths = makeQueuePaths(tmp);

        const QString flagFile = tmp.filePath("flaky.once");
        const QString flakyScript = tmp.filePath("flaky.sh");
        QVERIFY(writeScript(flakyScript,
                            "if [[ ! -f '" + flagFile.toUtf8() + "' ]]; then\n"
                            "  touch '" + flagFile.toUtf8() + "'\n"
                            "  echo 'transient error' >&2\n"
                            "  exit 2\n"
                            "fi\n"
                            "echo 'recovered'\n"));

        omakit::ExecutionQueue queue(paths);
        QSignalSpy drainedSpy(&queue, &omakit::ExecutionQueue::queueDrained);
        QSignalSpy errorSpy(&queue, &omakit::ExecutionQueue::errorOccurred);

        // Blocked stock-base plan is refused
        omakit::ActionPlan blocked;
        blocked.blockedByStockBase = true;
        blocked.warnings = {"Blocked stock package"};
        omakit::ActionStep blockedStep;
        blockedStep.id = "blocked";
        blockedStep.program = "/usr/bin/true";
        blocked.steps.append(blockedStep);
        queue.enqueuePlan(blocked);
        QCOMPARE(queue.count(), 0);
        QCOMPARE(errorSpy.count(), 1);

        // Enqueue flaky step + extra removable step
        omakit::ActionStep flaky;
        flaky.id = "step:flaky";
        flaky.label = "Flaky step";
        flaky.itemId = "item:flaky";
        flaky.program = flakyScript;

        omakit::ActionStep extra;
        extra.id = "step:extra";
        extra.label = "Extra step";
        extra.itemId = "item:extra";
        extra.program = "/usr/bin/true";

        queue.enqueueStep(flaky);
        queue.enqueueStep(extra);
        QCOMPARE(queue.count(), 2);

        queue.removeAt(1);
        QCOMPARE(queue.count(), 1);

        // First run fails with exit code 2
        queue.start();
        QTRY_COMPARE_WITH_TIMEOUT(drainedSpy.count(), 1, 5000);
        QCOMPARE(queue.failedCount(), 1);
        QCOMPARE(queue.data(queue.index(0), omakit::ExecutionQueue::ExitCodeRole).toInt(), 2);

        // Retry succeeds
        queue.retryFailed();
        QTRY_COMPARE_WITH_TIMEOUT(drainedSpy.count(), 2, 5000);
        QCOMPARE(queue.failedCount(), 0);
        QCOMPARE(queue.succeededCount(), 1);

        // Dismiss removes succeeded jobs
        queue.dismissCompleted();
        QCOMPARE(queue.count(), 0);
    }

    void pkexecPacmanBridgeAllowListAndSudoValidate() {
        QTemporaryDir tmp;
        const auto paths = makeQueuePaths(tmp);
        const QString polkitLog = tmp.filePath("bridge-polkit.log");
        const QString pkexecLog = tmp.filePath("bridge-pkexec.log");

        QVERIFY(writeScript(paths.omarchyShellBin, "printf '%s\\n' \"$@\" > '" + polkitLog.toUtf8() + "'\n"));
        QVERIFY(writeScript(paths.pkexecBin, "printf '%s\\n' \"$@\" > '" + pkexecLog.toUtf8() + "'\n"));

        auto invokeBridge = [&](const QStringList &bridgeArgs) {
            QList<QByteArray> storage;
            storage.append("omakit");
            storage.append("--pkexec-pacman");
            for (const QString &a : bridgeArgs)
                storage.append(a.toLocal8Bit());
            QList<char *> argv;
            for (QByteArray &b : storage)
                argv.append(b.data());
            return omakit::runCli(static_cast<int>(argv.size()), argv.data(), paths);
        };

        // 1. `sudo -v` keepalive is a safe no-op returning exit 0 without calling pkexec
        const auto vRes = invokeBridge({"-v"});
        QCOMPARE(vRes.exitCode, 0);
        QVERIFY(!QFileInfo::exists(pkexecLog));

        // 2. Non-pacman command is strictly rejected
        const auto badRes = invokeBridge({"/usr/bin/bash", "-c", "id"});
        QCOMPARE(badRes.exitCode, 1);
        QVERIFY(!QFileInfo::exists(pkexecLog));

        // 3. Allowed pacman command sets polkit expect and runs pkexec <pacman> ...
        const auto okRes = invokeBridge({"pacman", "-U", "--noconfirm", "/tmp/fake.pkg.tar.zst"});
        QCOMPARE(okRes.exitCode, 0);
        QVERIFY(QFileInfo::exists(polkitLog));
        QVERIFY(QFileInfo::exists(pkexecLog));
        const QStringList calledPkexec = QString::fromUtf8(readFile(pkexecLog)).split('\n', Qt::SkipEmptyParts);
        QCOMPARE(calledPkexec, (QStringList{paths.pacmanBin, "-U", "--noconfirm", "/tmp/fake.pkg.tar.zst"}));
    }

    void eventLoopLockerCompletesActiveJobAcrossWindowClose() {
        QTemporaryDir tmp;
        const auto paths = makeQueuePaths(tmp);
        const QString startedMarker = tmp.filePath("locker-started");
        const QString doneMarker = tmp.filePath("locker-done");
        const QString script = tmp.filePath("locker.sh");
        QVERIFY(writeScript(script,
                            "touch '" + startedMarker.toUtf8() + "'\n"
                            "sleep 0.25\n"
                            "touch '" + doneMarker.toUtf8() + "'\n"));

        omakit::ExecutionQueue queue(paths);
        QSignalSpy drainedSpy(&queue, &omakit::ExecutionQueue::queueDrained);

        omakit::ActionStep step;
        step.id = "step:locker";
        step.label = "Locked step";
        step.itemId = "item:locker";
        step.program = script;
        queue.enqueueStep(step);

        QWindow win;
        win.resize(200, 120);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        queue.start();
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(startedMarker), 3000);
        QVERIFY(queue.isRunning());

        // Closing the window while the queue holds QEventLoopLocker must not abort the active job.
        win.close();
        QTRY_COMPARE_WITH_TIMEOUT(drainedSpy.count(), 1, 5000);
        QVERIFY(QFileInfo::exists(doneMarker));
        QCOMPARE(queue.succeededCount(), 1);
        QVERIFY(!queue.isRunning());
    }

    void payloadWriteAtomicBackupPermissionsAndSymlinkEscapeGuard() {
        QTemporaryDir tmp;
        const auto paths = makeQueuePaths(tmp);
        QDir().mkpath(paths.homeDir + "/.config/hypr");
        QDir().mkpath(paths.homeDir + "/.config/omarchy/hooks/theme-set.d");

        const QString existingCfg = paths.homeDir + "/.config/hypr/custom.conf";
        {
            QFile f(existingCfg);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("original=1\n");
        }
        const QString stockBase = tmp.filePath("stock-foot.ini");
        {
            QFile f(stockBase);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("font=mono\nsize=10\n");
        }
        const QString patchedTarget = paths.homeDir + "/.config/foot/foot.ini";
        const QString hookTarget = paths.homeDir + "/.config/omarchy/hooks/theme-set.d/50-sync";

        omakit::ActionStep step;
        step.id = "step:payload-ok";
        step.label = "Apply user configs";
        step.itemId = "config:hypr/custom.conf";
        step.program = "omakit:write-payload";
        step.backupPaths = {existingCfg, patchedTarget, hookTarget};

        omakit::PayloadWriteOp op1;
        op1.targetPath = existingCfg;
        op1.content = "updated=2\n";
        op1.mode = 0644;

        omakit::PayloadWriteOp op2;
        op2.targetPath = hookTarget;
        op2.content = "#!/bin/sh\necho ok\n";
        op2.mode = 0755;

        omakit::PayloadWriteOp op3;
        op3.targetPath = patchedTarget;
        op3.patchBaseFile = stockBase;
        op3.unifiedDiff = "--- stock\n+++ user\n@@ -1,2 +1,2 @@\n font=mono\n-size=10\n+size=14\n";
        op3.mode = 0644;

        step.payloadWrites = {op1, op2, op3};

        omakit::ExecutionQueue queue(paths);
        QSignalSpy drainedSpy(&queue, &omakit::ExecutionQueue::queueDrained);
        queue.enqueueStep(step);
        queue.start();
        QTRY_COMPARE_WITH_TIMEOUT(drainedSpy.count(), 1, 5000);

        QCOMPARE(queue.succeededCount(), 1);
        QCOMPARE(queue.failedCount(), 0);
        QCOMPARE(readFile(existingCfg), QByteArray("updated=2\n"));
        QCOMPARE(readFile(patchedTarget), QByteArray("font=mono\nsize=14\n"));
        QCOMPARE(readFile(hookTarget), QByteArray("#!/bin/sh\necho ok\n"));
        QVERIFY(QFileInfo(hookTarget).permissions() & QFileDevice::ExeOwner);

        // Automatic backup captured the original file before overwrite and restores cleanly!
        const QString backupId = queue.data(queue.index(0), omakit::ExecutionQueue::BackupIdRole).toString();
        QVERIFY(!backupId.isEmpty());
        omakit::BackupManager bmgr(paths);
        QVERIFY(bmgr.restoreBackup(backupId).ok);
        QCOMPARE(readFile(existingCfg), QByteArray("original=1\n"));

        // Symlink escape guard: target symlink pointing outside $HOME MUST fail!
        const QString outsideFile = tmp.filePath("outside-secret.txt");
        {
            QFile f(outsideFile);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("untouched\n");
        }
        const QString escapeLink = paths.homeDir + "/.config/hypr/escape.conf";
        QVERIFY(QFile::link(outsideFile, escapeLink));

        omakit::ActionStep evilStep;
        evilStep.id = "step:payload-escape";
        evilStep.label = "Escape attempt";
        evilStep.itemId = "config:hypr/escape.conf";
        evilStep.program = "omakit:write-payload";
        omakit::PayloadWriteOp evilOp;
        evilOp.targetPath = escapeLink;
        evilOp.content = "pwned\n";
        evilOp.mode = 0644;
        evilStep.payloadWrites = {evilOp};

        queue.enqueueStep(evilStep);
        queue.start();
        QTRY_COMPARE_WITH_TIMEOUT(drainedSpy.count(), 2, 5000);
        QCOMPARE(queue.failedCount(), 1);
        QCOMPARE(readFile(outsideFile), QByteArray("untouched\n"));
    }
};

QTEST_MAIN(QueueTests)
#include "queue_tests.moc"
