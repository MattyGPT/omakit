#pragma once

// ExecutionQueue: QAbstractListModel + asynchronous QProcess executor.
// Holds a QEventLoopLocker while running so closing the window finishes active
// system/pacman commands safely. Precedes every pkexec call with
// `omarchy-shell -q omarchy.polkit expect` for native Omarchy polkit reasons.

#include "backupmanager.h"
#include "types.h"

#include <QAbstractListModel>
#include <QEventLoopLocker>
#include <QList>
#include <QProcess>
#include <memory>

namespace omakit {

class ExecutionQueue : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY summaryChanged)
    Q_PROPERTY(int queuedCount READ queuedCount NOTIFY summaryChanged)
    Q_PROPERTY(int runningCount READ runningCount NOTIFY summaryChanged)
    Q_PROPERTY(int succeededCount READ succeededCount NOTIFY summaryChanged)
    Q_PROPERTY(int failedCount READ failedCount NOTIFY summaryChanged)
    Q_PROPERTY(int elevatedQueuedCount READ elevatedQueuedCount NOTIFY summaryChanged)
    Q_PROPERTY(bool running READ isRunning NOTIFY summaryChanged)
    Q_PROPERTY(bool cancelPending READ isCancelPending NOTIFY summaryChanged)
    Q_PROPERTY(bool hasDestructiveQueued READ hasDestructiveQueued NOTIFY summaryChanged)
    Q_PROPERTY(QString combinedLog READ combinedLog NOTIFY logChanged)
    Q_PROPERTY(int activeJobIndex READ activeJobIndex NOTIFY summaryChanged)
    Q_PROPERTY(QString activeJobLabel READ activeJobLabel NOTIFY summaryChanged)

public:
    enum Roles {
        JobIdRole = Qt::UserRole + 1,
        LabelRole,
        DescriptionRole,
        ItemIdRole,
        CategoryRole,
        ActionRole,
        StatusRole,
        RequiresElevationRole,
        IsDestructiveRole,
        IsManualRole,
        CommandPreviewRole,
        TerminalCommandRole,
        ExitCodeRole,
        ErrorTextRole,
        BackupDirRole,
        BackupIdRole,
        LogRole,
        StartedAtRole,
        FinishedAtRole,
        DurationMsRole,
    };
    Q_ENUM(Roles)

    explicit ExecutionQueue(const SystemPaths &paths = SystemPaths::systemDefaults(), QObject *parent = nullptr);
    ~ExecutionQueue() override;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return m_jobs.size(); }
    int queuedCount() const;
    int runningCount() const;
    int succeededCount() const;
    int failedCount() const;
    int elevatedQueuedCount() const;
    bool isRunning() const { return m_running; }
    bool isCancelPending() const { return m_cancelAfterCurrent; }
    bool hasDestructiveQueued() const;
    QString combinedLog() const { return m_combinedLog; }
    int activeJobIndex() const { return m_activeIndex; }
    QString activeJobLabel() const;

    const QList<ExecutionJob> &jobs() const { return m_jobs; }
    bool containsTargetId(const QString &itemOrStackId) const;
    QString queuedActionForTarget(const QString &itemOrStackId) const;

    // Enqueue all steps from an ActionPlan (deduplicates pending identical item+action steps).
    void enqueuePlan(const ActionPlan &plan);
    void enqueueStep(const ActionStep &step);
    void removeTarget(const QString &itemOrStackId);

    Q_INVOKABLE void removeAt(int index);
    Q_INVOKABLE void clearQueued();
    Q_INVOKABLE void dismissCompleted();
    Q_INVOKABLE void start();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void retryFailed();
    Q_INVOKABLE bool openJobInTerminal(int index);

    // Strip ANSI escape codes from streamed command output for clean QML logs.
    static QString stripAnsi(const QString &text);

signals:
    void summaryChanged();
    void logChanged();
    void jobStarted(const QString &jobId, const QString &label);
    void jobFinished(const QString &jobId, omakit::JobStatus status, const QStringList &affectedItemIds);
    void queueDrained(int succeeded, int failed);
    void errorOccurred(const QString &message);

private:
    void startNextJob();
    void beginStepExecution(int index);
    void launchStepProcess(int index);
    void finishActiveJob(JobStatus status, int exitCode, const QString &errorText = {});
    void appendLog(int index, const QString &chunk);
    void releaseLoopLocker();

    SystemPaths m_paths;
    BackupManager m_backupManager;
    QList<ExecutionJob> m_jobs;
    QProcess m_polkitProcess;
    QProcess m_process;
    std::unique_ptr<QEventLoopLocker> m_loopLocker;
    bool m_running = false;
    bool m_cancelAfterCurrent = false;
    int m_activeIndex = -1;
    quint64 m_nextJobSeq = 1;
    QString m_combinedLog;
};

} // namespace omakit
