#include "executionqueue.h"

#include "actionplanner.h"
#include "diffutil.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTimer>

#include <sys/stat.h>

namespace omakit {
namespace {

constexpr qsizetype kMaxJobLogChars = 131072;      // 128 KiB per job
constexpr qsizetype kMaxCombinedLogChars = 262144; // 256 KiB combined drawer log
constexpr int kCancelKillTimeoutMs = 3000;
constexpr int kPolkitExpectTimeoutMs = 2000;

void appendBoundedLog(QString &buffer, const QString &chunk, qsizetype maxChars) {
    buffer.append(chunk);
    if (buffer.size() <= maxChars)
        return;
    const qsizetype excess = buffer.size() - maxChars;
    const qsizetype nl = buffer.indexOf(QLatin1Char('\n'), excess);
    if (nl >= 0 && nl + 1 < buffer.size())
        buffer.remove(0, nl + 1);
    else
        buffer.remove(0, excess);
}

bool isPkexecProgram(const QString &program, const SystemPaths &paths) {
    if (program.isEmpty())
        return false;
    if (program == paths.pkexecBin)
        return true;
    return program == QLatin1String("pkexec") || program.endsWith(QLatin1String("/pkexec"));
}

// Extract the command line after `pkexec` (and after any pkexec-specific flags),
// joined with single spaces so `omarchy.polkit expect` matches the polkit prompt.
QString extractPkexecExpectCommand(const QStringList &pkexecArgs) {
    int i = 0;
    while (i < pkexecArgs.size()) {
        const QString &a = pkexecArgs.at(i);
        if (a == QLatin1String("--user") && i + 1 < pkexecArgs.size()) {
            i += 2;
            continue;
        }
        if (a == QLatin1String("--disable-internal-agent") || a == QLatin1String("--keep-cwd")) {
            ++i;
            continue;
        }
        break;
    }
    if (i >= pkexecArgs.size())
        return {};
    return pkexecArgs.mid(i).join(QLatin1Char(' '));
}

QString resolveOmarchyShellBin(const SystemPaths &paths) {
    if (!paths.omarchyShellBin.isEmpty() && QFileInfo::exists(paths.omarchyShellBin))
        return paths.omarchyShellBin;
    if (paths.omarchyShellBin == QLatin1String("/usr/share/omarchy/bin/omarchy-shell")
        && QFileInfo::exists(QStringLiteral("/usr/bin/omarchy-shell"))) {
        return QStringLiteral("/usr/bin/omarchy-shell");
    }
    return paths.omarchyShellBin;
}

QString resolveFloatingTerminalLauncher(const SystemPaths &paths) {
    if (!paths.omarchyBinDir.isEmpty()) {
        const QString inDir =
            QDir::cleanPath(paths.omarchyBinDir + QStringLiteral("/omarchy-launch-floating-terminal-with-presentation"));
        if (QFileInfo::exists(inDir))
            return inDir;
    }
    const QString usrBin = QStringLiteral("/usr/bin/omarchy-launch-floating-terminal-with-presentation");
    if (QFileInfo::exists(usrBin))
        return usrBin;
    return QStringLiteral("omarchy-launch-floating-terminal-with-presentation");
}

QString unwrapLauncherCommand(const QString &rawCmd) {
    const QString trimmed = rawCmd.trimmed();
    static const QRegularExpression prefixRe(
        QStringLiteral("^(?:'[^']*omarchy-launch-floating-terminal-with-presentation'|\\S*omarchy-launch-floating-terminal-with-presentation)\\s+(.+)$"));
    const auto m = prefixRe.match(trimmed);
    if (!m.hasMatch())
        return trimmed;

    QString inner = m.captured(1).trimmed();
    if (inner.size() >= 2 && inner.startsWith(QLatin1Char('\'')) && inner.endsWith(QLatin1Char('\''))) {
        inner = inner.mid(1, inner.size() - 2);
        inner.replace(QStringLiteral("'\\''"), QStringLiteral("'"));
    }
    return inner;
}

} // namespace

ExecutionQueue::ExecutionQueue(const SystemPaths &paths, QObject *parent)
    : QAbstractListModel(parent), m_paths(paths), m_backupManager(paths) {
    m_process.setProcessChannelMode(QProcess::MergedChannels);

    auto *killTimer = new QTimer(this);
    killTimer->setObjectName(QStringLiteral("killTimer"));
    killTimer->setSingleShot(true);
    connect(killTimer, &QTimer::timeout, this, [this] {
        if (m_process.state() != QProcess::NotRunning && m_activeIndex >= 0 && m_activeIndex < m_jobs.size()
            && !m_jobs.at(m_activeIndex).step.isPacmanTransaction) {
            appendLog(m_activeIndex, QStringLiteral("[Omakit] Process did not exit after SIGTERM; sending SIGKILL.\n"));
            m_process.kill();
        }
    });

    auto *polkitTimer = new QTimer(this);
    polkitTimer->setObjectName(QStringLiteral("polkitTimer"));
    polkitTimer->setSingleShot(true);
    connect(polkitTimer, &QTimer::timeout, this, [this] {
        if (m_polkitProcess.state() != QProcess::NotRunning)
            m_polkitProcess.kill();
        if (!m_polkitProcess.property("dispatched").toBool() && m_running && m_activeIndex >= 0) {
            m_polkitProcess.setProperty("dispatched", true);
            launchStepProcess(m_activeIndex);
        }
    });

    auto finishPolkitAndLaunch = [this, polkitTimer]() {
        polkitTimer->stop();
        if (m_polkitProcess.property("dispatched").toBool())
            return;
        m_polkitProcess.setProperty("dispatched", true);
        if (!m_running || m_activeIndex < 0 || m_activeIndex >= m_jobs.size())
            return;
        if (m_cancelAfterCurrent) {
            finishActiveJob(JobStatus::Cancelled, -1, QStringLiteral("Cancelled by user"));
            return;
        }
        launchStepProcess(m_activeIndex);
    };

    connect(&m_polkitProcess, &QProcess::finished, this,
            [finishPolkitAndLaunch](int, QProcess::ExitStatus) { finishPolkitAndLaunch(); });
    connect(&m_polkitProcess, &QProcess::errorOccurred, this,
            [finishPolkitAndLaunch](QProcess::ProcessError err) {
                if (err == QProcess::FailedToStart)
                    finishPolkitAndLaunch();
            });

    connect(&m_process, &QProcess::readyReadStandardOutput, this, [this] {
        if (m_activeIndex < 0 || m_activeIndex >= m_jobs.size())
            return;
        const QByteArray bytes = m_process.readAllStandardOutput();
        if (!bytes.isEmpty())
            appendLog(m_activeIndex, QString::fromUtf8(bytes));
    });

    connect(&m_process, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus exitStatus) {
        if (m_activeIndex < 0 || m_activeIndex >= m_jobs.size())
            return;
        const QByteArray tail = m_process.readAllStandardOutput();
        if (!tail.isEmpty())
            appendLog(m_activeIndex, QString::fromUtf8(tail));

        const bool userCancelled = m_process.property("userCancelled").toBool();
        if (userCancelled) {
            finishActiveJob(JobStatus::Cancelled, exitCode, QStringLiteral("Cancelled by user"));
        } else if (exitStatus == QProcess::NormalExit && exitCode == 0) {
            finishActiveJob(JobStatus::Succeeded, 0);
        } else {
            const QString err = exitStatus == QProcess::CrashExit
                                    ? QStringLiteral("Process terminated abnormally")
                                    : QStringLiteral("Command exited with status %1").arg(exitCode);
            finishActiveJob(JobStatus::Failed, exitCode, err);
        }
    });

    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        if (err != QProcess::FailedToStart)
            return;
        if (m_activeIndex < 0 || m_activeIndex >= m_jobs.size())
            return;
        const QString msg = QStringLiteral("Failed to start '%1': %2")
                                .arg(m_jobs.at(m_activeIndex).step.program, m_process.errorString());
        appendLog(m_activeIndex, msg + QLatin1Char('\n'));
        finishActiveJob(JobStatus::Failed, -1, msg);
    });
}

ExecutionQueue::~ExecutionQueue() {
    m_polkitProcess.disconnect(this);
    m_process.disconnect(this);
    if (auto *killTimer = findChild<QTimer *>(QStringLiteral("killTimer")))
        killTimer->stop();
    if (auto *polkitTimer = findChild<QTimer *>(QStringLiteral("polkitTimer")))
        polkitTimer->stop();

    if (m_polkitProcess.state() != QProcess::NotRunning) {
        m_polkitProcess.kill();
        m_polkitProcess.waitForFinished(1000);
    }
    if (m_process.state() != QProcess::NotRunning) {
        m_process.terminate();
        if (!m_process.waitForFinished(1500)) {
            m_process.kill();
            m_process.waitForFinished(1000);
        }
    }
    releaseLoopLocker();
}

int ExecutionQueue::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : m_jobs.size();
}

QVariant ExecutionQueue::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= m_jobs.size())
        return {};
    const ExecutionJob &job = m_jobs.at(index.row());
    switch (role) {
    case JobIdRole: return job.jobId;
    case LabelRole: return job.step.label;
    case DescriptionRole: return job.step.description;
    case ItemIdRole: return job.step.itemId;
    case CategoryRole: return job.step.category;
    case ActionRole: return actionKindToString(job.step.action);
    case StatusRole: return jobStatusToString(job.status);
    case RequiresElevationRole: return job.step.requiresElevation;
    case IsDestructiveRole: return job.step.isDestructive;
    case IsManualRole: return job.step.manual;
    case CommandPreviewRole: return job.step.commandPreview;
    case TerminalCommandRole: return job.step.terminalFallbackCommand;
    case ExitCodeRole: return job.exitCode;
    case ErrorTextRole: return job.errorText;
    case BackupDirRole: return job.backupDir;
    case BackupIdRole: return job.backupId;
    case LogRole: return job.log;
    case StartedAtRole: return formatIsoTimestamp(job.startedAt);
    case FinishedAtRole: return formatIsoTimestamp(job.finishedAt);
    case DurationMsRole:
        return (job.startedAt.isValid() && job.finishedAt.isValid())
                   ? job.startedAt.msecsTo(job.finishedAt)
                   : (job.startedAt.isValid() && job.status == JobStatus::Running
                          ? job.startedAt.msecsTo(QDateTime::currentDateTimeUtc())
                          : qint64(0));
    }
    return {};
}

QHash<int, QByteArray> ExecutionQueue::roleNames() const {
    return {
        {JobIdRole, "jobId"},
        {LabelRole, "label"},
        {DescriptionRole, "description"},
        {ItemIdRole, "itemId"},
        {CategoryRole, "category"},
        {ActionRole, "action"},
        {StatusRole, "status"},
        {RequiresElevationRole, "requiresElevation"},
        {IsDestructiveRole, "isDestructive"},
        {IsManualRole, "isManual"},
        {CommandPreviewRole, "commandPreview"},
        {TerminalCommandRole, "terminalCommand"},
        {ExitCodeRole, "exitCode"},
        {ErrorTextRole, "errorText"},
        {BackupDirRole, "backupDir"},
        {BackupIdRole, "backupId"},
        {LogRole, "log"},
        {StartedAtRole, "startedAt"},
        {FinishedAtRole, "finishedAt"},
        {DurationMsRole, "durationMs"},
    };
}

int ExecutionQueue::queuedCount() const {
    int n = 0;
    for (const auto &j : m_jobs)
        if (j.status == JobStatus::Queued)
            ++n;
    return n;
}

int ExecutionQueue::runningCount() const {
    int n = 0;
    for (const auto &j : m_jobs)
        if (j.status == JobStatus::Running)
            ++n;
    return n;
}

int ExecutionQueue::succeededCount() const {
    int n = 0;
    for (const auto &j : m_jobs)
        if (j.status == JobStatus::Succeeded)
            ++n;
    return n;
}

int ExecutionQueue::failedCount() const {
    int n = 0;
    for (const auto &j : m_jobs)
        if (j.status == JobStatus::Failed)
            ++n;
    return n;
}

int ExecutionQueue::elevatedQueuedCount() const {
    int n = 0;
    for (const auto &j : m_jobs)
        if (j.status == JobStatus::Queued && j.step.requiresElevation && !j.step.manual)
            ++n;
    return n;
}

bool ExecutionQueue::hasDestructiveQueued() const {
    for (const auto &j : m_jobs)
        if (j.status == JobStatus::Queued && j.step.isDestructive && !j.step.manual)
            return true;
    return false;
}

QString ExecutionQueue::activeJobLabel() const {
    if (m_activeIndex >= 0 && m_activeIndex < m_jobs.size())
        return m_jobs.at(m_activeIndex).step.label;
    return {};
}

bool ExecutionQueue::containsTargetId(const QString &itemOrStackId) const {
    if (itemOrStackId.isEmpty())
        return false;
    for (const auto &j : m_jobs) {
        if (j.status != JobStatus::Queued && j.status != JobStatus::Running)
            continue;
        if (j.step.itemId == itemOrStackId || j.step.affectedItemIds.contains(itemOrStackId))
            return true;
    }
    return false;
}

QString ExecutionQueue::queuedActionForTarget(const QString &itemOrStackId) const {
    if (itemOrStackId.isEmpty())
        return {};
    for (const auto &j : m_jobs) {
        if (j.status != JobStatus::Queued && j.status != JobStatus::Running)
            continue;
        if (j.step.itemId == itemOrStackId || j.step.affectedItemIds.contains(itemOrStackId))
            return actionKindToString(j.step.action);
    }
    return {};
}

void ExecutionQueue::enqueuePlan(const ActionPlan &plan) {
    if (plan.blockedByStockBase) {
        const QString msg =
            plan.warnings.isEmpty()
                ? QStringLiteral("Blocked: action would affect protected Omarchy/base packages.")
                : plan.warnings.join(QLatin1Char('\n'));
        emit errorOccurred(msg);
        return;
    }
    for (const ActionStep &step : plan.steps)
        enqueueStep(step);
}

void ExecutionQueue::enqueueStep(const ActionStep &step) {
    // Deduplicate pending identical queued steps.
    for (const auto &existing : m_jobs) {
        if (existing.status != JobStatus::Queued)
            continue;
        if (existing.step.action == step.action && existing.step.manual == step.manual
            && existing.step.program == step.program && existing.step.arguments == step.arguments
            && existing.step.itemId == step.itemId
            && (step.payloadWrites.isEmpty() || existing.step.id == step.id)) {
            return;
        }
    }

    ExecutionJob job;
    job.jobId = QStringLiteral("job-%1").arg(m_nextJobSeq++);
    job.step = step;
    if (job.step.commandPreview.isEmpty() && !job.step.program.isEmpty()) {
        QStringList parts;
        parts << job.step.program;
        parts.append(job.step.arguments);
        job.step.commandPreview = parts.join(QLatin1Char(' '));
    }
    if (!job.step.itemId.isEmpty() && !job.step.affectedItemIds.contains(job.step.itemId))
        job.step.affectedItemIds.append(job.step.itemId);
    job.status = JobStatus::Queued;

    const int row = m_jobs.size();
    beginInsertRows(QModelIndex(), row, row);
    m_jobs.append(job);
    endInsertRows();
    emit summaryChanged();
}

void ExecutionQueue::removeTarget(const QString &itemOrStackId) {
    if (itemOrStackId.isEmpty())
        return;
    bool removedAny = false;
    for (int i = m_jobs.size() - 1; i >= 0; --i) {
        const auto &job = m_jobs.at(i);
        if (job.status != JobStatus::Queued)
            continue;
        if (job.step.itemId == itemOrStackId || job.step.affectedItemIds.contains(itemOrStackId)) {
            beginRemoveRows(QModelIndex(), i, i);
            m_jobs.removeAt(i);
            if (m_activeIndex > i)
                --m_activeIndex;
            endRemoveRows();
            removedAny = true;
        }
    }
    if (removedAny)
        emit summaryChanged();
}

void ExecutionQueue::removeAt(int index) {
    if (index < 0 || index >= m_jobs.size())
        return;
    if (m_jobs.at(index).status == JobStatus::Running)
        return;

    beginRemoveRows(QModelIndex(), index, index);
    m_jobs.removeAt(index);
    if (m_activeIndex > index)
        --m_activeIndex;
    endRemoveRows();
    emit summaryChanged();
}

void ExecutionQueue::clearQueued() {
    bool removedAny = false;
    for (int i = m_jobs.size() - 1; i >= 0; --i) {
        if (m_jobs.at(i).status == JobStatus::Queued) {
            beginRemoveRows(QModelIndex(), i, i);
            m_jobs.removeAt(i);
            if (m_activeIndex > i)
                --m_activeIndex;
            endRemoveRows();
            removedAny = true;
        }
    }
    if (removedAny)
        emit summaryChanged();
}

void ExecutionQueue::dismissCompleted() {
    bool removedAny = false;
    for (int i = m_jobs.size() - 1; i >= 0; --i) {
        const JobStatus st = m_jobs.at(i).status;
        if (st == JobStatus::Succeeded || st == JobStatus::Cancelled || st == JobStatus::Skipped) {
            beginRemoveRows(QModelIndex(), i, i);
            m_jobs.removeAt(i);
            if (m_activeIndex > i)
                --m_activeIndex;
            endRemoveRows();
            removedAny = true;
        }
    }
    if (removedAny)
        emit summaryChanged();
}

void ExecutionQueue::start() {
    if (m_running)
        return;
    if (queuedCount() == 0)
        return;

    m_running = true;
    m_cancelAfterCurrent = false;
    m_loopLocker = std::make_unique<QEventLoopLocker>();
    emit summaryChanged();
    startNextJob();
}

void ExecutionQueue::cancel() {
    if (!m_running)
        return;

    m_cancelAfterCurrent = true;
    emit summaryChanged();

    if (m_activeIndex < 0 || m_activeIndex >= m_jobs.size())
        return;

    const ActionStep &step = m_jobs.at(m_activeIndex).step;
    if (step.isPacmanTransaction) {
        // Never send SIGTERM/SIGKILL to pacman/alpm mid-commit; drain cleanly after current step.
        appendLog(m_activeIndex,
                  QStringLiteral("\n[Omakit] Cancel pending: waiting for active pacman transaction to finish safely...\n"));
        return;
    }

    appendLog(m_activeIndex, QStringLiteral("\n[Omakit] Cancelling active step...\n"));

    if (m_polkitProcess.state() != QProcess::NotRunning) {
        if (auto *polkitTimer = findChild<QTimer *>(QStringLiteral("polkitTimer")))
            polkitTimer->stop();
        m_polkitProcess.setProperty("dispatched", true);
        m_polkitProcess.kill();
        finishActiveJob(JobStatus::Cancelled, -1, QStringLiteral("Cancelled by user"));
        return;
    }

    if (m_process.state() != QProcess::NotRunning) {
        m_process.setProperty("userCancelled", true);
        m_process.terminate();
        if (auto *killTimer = findChild<QTimer *>(QStringLiteral("killTimer")))
            killTimer->start(kCancelKillTimeoutMs);
    }
}

void ExecutionQueue::retryFailed() {
    bool anyRetried = false;
    for (int i = 0; i < m_jobs.size(); ++i) {
        ExecutionJob &job = m_jobs[i];
        if (job.status == JobStatus::Failed || job.status == JobStatus::Cancelled) {
            job.status = JobStatus::Queued;
            job.exitCode = 0;
            job.errorText.clear();
            job.startedAt = {};
            job.finishedAt = {};
            const QModelIndex idx = index(i);
            emit dataChanged(idx, idx, {StatusRole, ExitCodeRole, ErrorTextRole});
            anyRetried = true;
        }
    }
    if (!anyRetried)
        return;
    emit summaryChanged();
    if (!m_running)
        start();
}

bool ExecutionQueue::openJobInTerminal(int index) {
    if (index < 0 || index >= m_jobs.size())
        return false;
    const ExecutionJob &job = m_jobs.at(index);
    const QString rawCmd =
        !job.step.terminalFallbackCommand.isEmpty() ? job.step.terminalFallbackCommand : job.step.commandPreview;
    if (rawCmd.trimmed().isEmpty())
        return false;

    const QString launcher = resolveFloatingTerminalLauncher(m_paths);
    const QString innerCmd = unwrapLauncherCommand(rawCmd);
    if (innerCmd.isEmpty())
        return false;
    return QProcess::startDetached(launcher, {innerCmd});
}

QString ExecutionQueue::stripAnsi(const QString &text) {
    if (!text.contains(QLatin1Char('\x1b')))
        return text;
    // Strip CSI (`ESC [ ...`), OSC (`ESC ] ... BEL/ST`), and 2-byte ESC sequences.
    static const QRegularExpression ansiRe(
        QStringLiteral("\\x1b(?:\\[[0-9;?]*[ -/]*[@-~]|\\][^\\x07\\x1b]*(?:\\x07|\\x1b\\\\)|[@-Z\\\\-_])"));
    QString out = text;
    out.remove(ansiRe);
    return out;
}

void ExecutionQueue::startNextJob() {
    if (!m_running)
        return;

    if (m_cancelAfterCurrent) {
        for (int i = 0; i < m_jobs.size(); ++i) {
            if (m_jobs.at(i).status == JobStatus::Queued) {
                m_jobs[i].status = JobStatus::Cancelled;
                m_jobs[i].errorText = QStringLiteral("Cancelled before execution");
                const QModelIndex idx = index(i);
                emit dataChanged(idx, idx, {StatusRole, ErrorTextRole});
            }
        }
        m_running = false;
        m_cancelAfterCurrent = false;
        m_activeIndex = -1;
        releaseLoopLocker();
        emit summaryChanged();
        emit queueDrained(succeededCount(), failedCount());
        return;
    }

    int nextIndex = -1;
    for (int i = 0; i < m_jobs.size(); ++i) {
        if (m_jobs.at(i).status == JobStatus::Queued) {
            nextIndex = i;
            break;
        }
    }

    if (nextIndex < 0) {
        m_running = false;
        m_cancelAfterCurrent = false;
        m_activeIndex = -1;
        releaseLoopLocker();
        emit summaryChanged();
        emit queueDrained(succeededCount(), failedCount());
        return;
    }

    beginStepExecution(nextIndex);
}

void ExecutionQueue::beginStepExecution(int index) {
    if (index < 0 || index >= m_jobs.size())
        return;

    m_activeIndex = index;
    ExecutionJob &job = m_jobs[index];
    job.status = JobStatus::Running;
    job.startedAt = QDateTime::currentDateTimeUtc();
    job.exitCode = 0;
    job.errorText.clear();
    m_process.setProperty("userCancelled", false);

    const QModelIndex modelIdx = this->index(index);
    emit dataChanged(modelIdx, modelIdx, {StatusRole, ExitCodeRole, ErrorTextRole});
    emit summaryChanged();
    emit jobStarted(job.jobId, job.step.label);

    appendLog(index, QStringLiteral("=== %1 ===\n").arg(job.step.label));

    if (job.step.manual) {
        if (!job.step.description.isEmpty())
            appendLog(index, QStringLiteral("[Manual] %1\n").arg(job.step.description));
        if (!job.step.commandPreview.isEmpty())
            appendLog(index, job.step.commandPreview + QLatin1Char('\n'));
        QTimer::singleShot(0, this, [this, jobId = job.jobId] {
            if (m_activeIndex >= 0 && m_activeIndex < m_jobs.size() && m_jobs.at(m_activeIndex).jobId == jobId)
                finishActiveJob(JobStatus::Skipped, 0);
        });
        return;
    }

    if (job.step.program.isEmpty() && job.step.payloadWrites.isEmpty()) {
        const QString err = QStringLiteral("No executable configured for step");
        appendLog(index, err + QLatin1Char('\n'));
        finishActiveJob(JobStatus::Failed, -1, err);
        return;
    }

    // Snapshot target paths automatically before destructive local steps or payload writes.
    if (!job.step.backupPaths.isEmpty()) {
        const auto backupRes = m_backupManager.createBackup(job.step.itemId, job.step.label, job.step.backupPaths);
        if (!backupRes.ok) {
            const QString err = QStringLiteral("Pre-action backup failed: %1").arg(backupRes.error);
            appendLog(index, err + QLatin1Char('\n'));
            emit errorOccurred(err);
            finishActiveJob(JobStatus::Failed, -1, err);
            return;
        }
        if (!backupRes.record.storedRelativePaths.isEmpty()) {
            job.backupId = backupRes.record.backupId;
            job.backupDir = backupRes.record.backupDir;
            emit dataChanged(modelIdx, modelIdx, {BackupDirRole, BackupIdRole});
            appendLog(index, QStringLiteral("[Backup] Snapshot saved to %1\n").arg(job.backupDir));
        }
    }

    // Built-in atomic user-space payload writer (no shell invocation, strictly $HOME-only).
    if (!job.step.payloadWrites.isEmpty()) {
        const QString homeClean = QDir::cleanPath(m_paths.homeDir);
        const QString homeCanon = QFileInfo(homeClean).canonicalFilePath();
        const QString effectiveHome = homeCanon.isEmpty() ? homeClean : homeCanon;

        QString writeErr;
        for (const PayloadWriteOp &op : job.step.payloadWrites) {
            const QString cleanTarget = QDir::cleanPath(m_paths.expandHome(op.targetPath));
            if (cleanTarget.isEmpty() || cleanTarget == homeClean
                || !cleanTarget.startsWith(homeClean + QLatin1Char('/'))
                || ActionPlanner::isProtectedSystemPath(cleanTarget, m_paths)) {
                writeErr = QStringLiteral("Blocked unsafe target path outside $HOME: %1").arg(op.targetPath);
                break;
            }

            // Refuse writing through a symlink target that points outside $HOME.
            const QFileInfo targetInfo(cleanTarget);
            if (targetInfo.isSymLink()) {
                const QString symTarget = QFileInfo(targetInfo.symLinkTarget()).canonicalFilePath();
                if (!symTarget.isEmpty() && !symTarget.startsWith(effectiveHome + QLatin1Char('/'))) {
                    writeErr = QStringLiteral("Blocked symlink target escaping $HOME: %1").arg(cleanTarget);
                    break;
                }
            }

            QByteArray data;
            if (!op.sourceFile.isEmpty()) {
                QFile src(op.sourceFile);
                if (!src.open(QIODevice::ReadOnly)) {
                    writeErr = QStringLiteral("Could not read payload source '%1': %2")
                                   .arg(op.sourceFile, src.errorString());
                    break;
                }
                data = src.readAll();
            } else if (!op.patchBaseFile.isEmpty() && !op.unifiedDiff.isEmpty()) {
                QFile baseFile(op.patchBaseFile);
                if (!baseFile.open(QIODevice::ReadOnly)) {
                    writeErr = QStringLiteral("Could not read stock base '%1': %2")
                                   .arg(op.patchBaseFile, baseFile.errorString());
                    break;
                }
                bool patchOk = false;
                const QString patched =
                    applyUnifiedPatchInMemory(QString::fromUtf8(baseFile.readAll()), op.unifiedDiff, &patchOk);
                if (!patchOk) {
                    writeErr = QStringLiteral("Failed to reconstruct patched config for %1 from stock base %2")
                                   .arg(m_paths.tildePath(cleanTarget), op.patchBaseFile);
                    break;
                }
                data = patched.toUtf8();
            } else {
                data = op.content.toUtf8();
            }

            const QString parentDir = QFileInfo(cleanTarget).absolutePath();
            if (!QDir().mkpath(parentDir)) {
                writeErr = QStringLiteral("Could not create parent directory: %1").arg(parentDir);
                break;
            }
            const QString parentCanon = QFileInfo(parentDir).canonicalFilePath();
            if (parentCanon.isEmpty()
                || (parentCanon != effectiveHome && !parentCanon.startsWith(effectiveHome + QLatin1Char('/')))) {
                writeErr = QStringLiteral("Blocked parent directory symlink escaping $HOME: %1").arg(parentDir);
                break;
            }

            QSaveFile out(cleanTarget);
            out.setDirectWriteFallback(false);
            if (!out.open(QIODevice::WriteOnly) || out.write(data) != data.size() || !out.commit()) {
                writeErr = QStringLiteral("Failed to atomically write '%1': %2")
                               .arg(m_paths.tildePath(cleanTarget), out.errorString());
                break;
            }

            const mode_t mode = static_cast<mode_t>((op.mode > 0 ? op.mode : 0644) & 07777);
            ::chmod(QFile::encodeName(cleanTarget).constData(), mode);
            appendLog(index, QStringLiteral("[Write] %1 (%2 bytes, mode 0%3)\n")
                                 .arg(m_paths.tildePath(cleanTarget))
                                 .arg(data.size())
                                 .arg(static_cast<int>(mode), 0, 8));
        }

        const QString jobId = job.jobId;
        if (!writeErr.isEmpty()) {
            appendLog(index, QStringLiteral("[Error] %1\n").arg(writeErr));
            QTimer::singleShot(0, this, [this, jobId, writeErr] {
                if (m_activeIndex >= 0 && m_activeIndex < m_jobs.size() && m_jobs.at(m_activeIndex).jobId == jobId)
                    finishActiveJob(JobStatus::Failed, 1, writeErr);
            });
        } else {
            QTimer::singleShot(0, this, [this, jobId] {
                if (m_activeIndex >= 0 && m_activeIndex < m_jobs.size() && m_jobs.at(m_activeIndex).jobId == jobId)
                    finishActiveJob(JobStatus::Succeeded, 0);
            });
        }
        return;
    }

    // Immediately before any pkexec call, set the native Omarchy polkit prompt reason.
    if (isPkexecProgram(job.step.program, m_paths) && !job.step.arguments.isEmpty()) {
        const QString shellBin = resolveOmarchyShellBin(m_paths);
        const QString expectCmd = extractPkexecExpectCommand(job.step.arguments);
        if (!shellBin.isEmpty() && !expectCmd.isEmpty() && QFileInfo::exists(shellBin)) {
            const QString reason = !job.step.polkitReason.isEmpty()
                                       ? job.step.polkitReason
                                       : QStringLiteral("Omakit: %1").arg(job.step.label);
            m_polkitProcess.setProperty("dispatched", false);
            if (auto *polkitTimer = findChild<QTimer *>(QStringLiteral("polkitTimer")))
                polkitTimer->start(kPolkitExpectTimeoutMs);
            m_polkitProcess.start(shellBin,
                                  {QStringLiteral("-q"), QStringLiteral("omarchy.polkit"), QStringLiteral("expect"),
                                   expectCmd, reason});
            return;
        }
    }

    launchStepProcess(index);
}

void ExecutionQueue::launchStepProcess(int index) {
    if (!m_running || index != m_activeIndex || index < 0 || index >= m_jobs.size())
        return;
    if (m_process.state() != QProcess::NotRunning)
        return;

    const ExecutionJob &job = m_jobs.at(index);

    if (!job.step.workingDirectory.isEmpty() && QDir(job.step.workingDirectory).exists())
        m_process.setWorkingDirectory(job.step.workingDirectory);
    else if (!m_paths.homeDir.isEmpty() && QDir(m_paths.homeDir).exists())
        m_process.setWorkingDirectory(m_paths.homeDir);

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    for (auto it = job.step.extraEnv.cbegin(); it != job.step.extraEnv.cend(); ++it) {
        const QString val = it.value().toString();
        if (it.key() == QLatin1String("BROWSER") && val.isEmpty())
            env.remove(it.key());
        else
            env.insert(it.key(), val);
    }
    m_process.setProcessEnvironment(env);

    appendLog(index, QStringLiteral("$ %1\n").arg(job.step.commandPreview));
    m_process.start(job.step.program, job.step.arguments);
}

void ExecutionQueue::finishActiveJob(JobStatus status, int exitCode, const QString &errorText) {
    if (auto *killTimer = findChild<QTimer *>(QStringLiteral("killTimer")))
        killTimer->stop();
    if (auto *polkitTimer = findChild<QTimer *>(QStringLiteral("polkitTimer")))
        polkitTimer->stop();

    if (m_activeIndex < 0 || m_activeIndex >= m_jobs.size())
        return;

    const int completedIdx = m_activeIndex;
    ExecutionJob &job = m_jobs[completedIdx];
    job.status = status;
    job.exitCode = exitCode;
    job.errorText = errorText;
    job.finishedAt = QDateTime::currentDateTimeUtc();
    m_process.setProperty("userCancelled", false);

    const QString finishedJobId = job.jobId;
    QStringList affected = job.step.affectedItemIds;
    if (!job.step.itemId.isEmpty() && !affected.contains(job.step.itemId))
        affected.append(job.step.itemId);

    const QModelIndex modelIdx = index(completedIdx);
    emit dataChanged(modelIdx, modelIdx,
                     {StatusRole, ExitCodeRole, ErrorTextRole, FinishedAtRole, DurationMsRole, BackupIdRole});

    m_activeIndex = -1;
    emit summaryChanged();
    emit jobFinished(finishedJobId, status, affected);

    QTimer::singleShot(0, this, &ExecutionQueue::startNextJob);
}

void ExecutionQueue::appendLog(int index, const QString &chunk) {
    if (index < 0 || index >= m_jobs.size() || chunk.isEmpty())
        return;

    QString clean = stripAnsi(chunk);
    clean.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    clean.replace(QLatin1Char('\r'), QLatin1Char('\n'));

    appendBoundedLog(m_jobs[index].log, clean, kMaxJobLogChars);
    appendBoundedLog(m_combinedLog, clean, kMaxCombinedLogChars);

    const QModelIndex modelIdx = this->index(index);
    emit dataChanged(modelIdx, modelIdx, {LogRole});
    emit logChanged();
}

void ExecutionQueue::releaseLoopLocker() {
    m_loopLocker.reset();
}

} // namespace omakit
