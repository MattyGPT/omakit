#pragma once

// Backend: QML-facing QObject facade wiring SystemScanner, ManifestStore,
// LiveReconciler, ActionPlanner, BackupManager, ExecutionQueue, and FilePicker.
// Every state value shown in QML is a Q_PROPERTY with a NOTIFY signal so
// bindings stay reactive without polling.

#include "actionplanner.h"
#include "backupmanager.h"
#include "bundlemanager.h"
#include "executionqueue.h"
#include "filepicker.h"
#include "itemmodel.h"
#include "statestore.h"
#include "systemscanner.h"
#include "types.h"

#include <QObject>
#include <QVariantList>
#include <QVariantMap>

class Backend : public QObject {
    Q_OBJECT

    // --- Source Context & Scan Lifecycle ---
    Q_PROPERTY(bool importedMode READ importedMode NOTIFY stateChanged)
    Q_PROPERTY(bool isBundleMode READ isBundleMode NOTIFY stateChanged)
    Q_PROPERTY(bool manifestDirty READ manifestDirty NOTIFY stateChanged)
    Q_PROPERTY(QVariantMap paritySummary READ paritySummary NOTIFY stateChanged)
    Q_PROPERTY(QString sourceHost READ sourceHost NOTIFY stateChanged)
    Q_PROPERTY(QString sourceTimestamp READ sourceTimestamp NOTIFY stateChanged)
    Q_PROPERTY(QString sourceManifestPath READ sourceManifestPath NOTIFY stateChanged)
    Q_PROPERTY(QString omarchyVersion READ omarchyVersion NOTIFY stateChanged)
    Q_PROPERTY(QString omarchyChannel READ omarchyChannel NOTIFY stateChanged)
    Q_PROPERTY(bool scanning READ scanning NOTIFY scanStateChanged)
    Q_PROPERTY(bool hasData READ hasData NOTIFY stateChanged)
    Q_PROPERTY(bool cleanStockBox READ cleanStockBox NOTIFY stateChanged)
    Q_PROPERTY(QString errorBanner READ errorBanner NOTIFY bannerChanged)
    Q_PROPERTY(QString noticeBanner READ noticeBanner NOTIFY bannerChanged)
    Q_PROPERTY(QString defaultBackupDir READ defaultBackupDir CONSTANT)

    // --- Scope & Filters ---
    Q_PROPERTY(bool stacksScope READ stacksScope WRITE setStacksScope NOTIFY filterStateChanged)
    Q_PROPERTY(QString searchText READ searchText WRITE setSearchText NOTIFY filterStateChanged)
    Q_PROPERTY(bool showPortable READ showPortable WRITE setShowPortable NOTIFY filterStateChanged)
    Q_PROPERTY(bool showPersonal READ showPersonal WRITE setShowPersonal NOTIFY filterStateChanged)
    Q_PROPERTY(bool showMachineSpecific READ showMachineSpecific WRITE setShowMachineSpecific NOTIFY filterStateChanged)
    Q_PROPERTY(bool showInactive READ showInactive WRITE setShowInactive NOTIFY filterStateChanged)
    Q_PROPERTY(bool showIgnored READ showIgnored WRITE setShowIgnored NOTIFY filterStateChanged)
    Q_PROPERTY(QString categoryFilter READ categoryFilter WRITE setCategoryFilter NOTIFY filterStateChanged)
    Q_PROPERTY(QString statusFilter READ statusFilter WRITE setStatusFilter NOTIFY filterStateChanged)
    Q_PROPERTY(QVariantList categoryOptions READ categoryOptions NOTIFY stateChanged)

    // --- Ordering, Grouping & Overview ---
    Q_PROPERTY(QString sortMode READ sortMode WRITE setSortMode NOTIFY sortStateChanged)
    Q_PROPERTY(bool sortDescending READ sortDescending WRITE setSortDescending NOTIFY sortStateChanged)
    Q_PROPERTY(bool groupingEnabled READ groupingEnabled WRITE setGroupingEnabled NOTIFY sortStateChanged)
    Q_PROPERTY(bool sortSupportsGrouping READ sortSupportsGrouping NOTIFY sortStateChanged)
    Q_PROPERTY(QVariantMap overviewSummary READ overviewSummary NOTIFY stateChanged)

    // --- Inventory Counts ---
    Q_PROPERTY(int totalItemCount READ totalItemCount NOTIFY stateChanged)
    Q_PROPERTY(int visibleItemCount READ visibleItemCount NOTIFY filterStateChanged)
    Q_PROPERTY(int totalStackCount READ totalStackCount NOTIFY stateChanged)
    Q_PROPERTY(int visibleStackCount READ visibleStackCount NOTIFY filterStateChanged)
    Q_PROPERTY(int portableCount READ portableCount NOTIFY stateChanged)
    Q_PROPERTY(int personalCount READ personalCount NOTIFY stateChanged)
    Q_PROPERTY(int machineSpecificCount READ machineSpecificCount NOTIFY stateChanged)
    Q_PROPERTY(int missingCount READ missingCount NOTIFY stateChanged)
    Q_PROPERTY(int installedCount READ installedCount NOTIFY stateChanged)
    Q_PROPERTY(int differsCount READ differsCount NOTIFY stateChanged)
    Q_PROPERTY(int removedStockCount READ removedStockCount NOTIFY stateChanged)
    Q_PROPERTY(int manualCount READ manualCount NOTIFY stateChanged)
    Q_PROPERTY(int ignoredCount READ ignoredCount NOTIFY stateChanged)

    // --- Models ---
    Q_PROPERTY(QAbstractItemModel *itemsModel READ itemsModel CONSTANT)
    Q_PROPERTY(QAbstractItemModel *stacksModel READ stacksModel CONSTANT)
    Q_PROPERTY(QAbstractItemModel *walkthroughModel READ walkthroughModel CONSTANT)
    Q_PROPERTY(omakit::ExecutionQueue *queue READ queue CONSTANT)

    // --- Selected Item / Stack Detail Inspector ---
    Q_PROPERTY(QString selectedId READ selectedId NOTIFY selectionChanged)
    Q_PROPERTY(bool selectedIsStack READ selectedIsStack NOTIFY selectionChanged)
    Q_PROPERTY(QVariantMap selectedDetail READ selectedDetail NOTIFY selectionChanged)

    // --- Guided Walkthrough State ---
    Q_PROPERTY(bool walkthroughActive READ walkthroughActive NOTIFY walkthroughChanged)
    Q_PROPERTY(bool walkthroughSkipMatching READ walkthroughSkipMatching WRITE setWalkthroughSkipMatching NOTIFY walkthroughChanged)
    Q_PROPERTY(QString walkthroughOrderMode READ walkthroughOrderMode WRITE setWalkthroughOrderMode NOTIFY walkthroughChanged)
    Q_PROPERTY(int walkthroughIndex READ walkthroughIndex NOTIFY walkthroughChanged)
    Q_PROPERTY(int walkthroughTotal READ walkthroughTotal NOTIFY walkthroughChanged)
    Q_PROPERTY(bool walkthroughCompleted READ walkthroughCompleted NOTIFY walkthroughChanged)
    Q_PROPERTY(int walkthroughQueuedCount READ walkthroughQueuedCount NOTIFY walkthroughChanged)
    Q_PROPERTY(int walkthroughSkippedCount READ walkthroughSkippedCount NOTIFY walkthroughChanged)
    Q_PROPERTY(int walkthroughManualCount READ walkthroughManualCount NOTIFY walkthroughChanged)
    Q_PROPERTY(QVariantMap walkthroughCurrent READ walkthroughCurrent NOTIFY walkthroughChanged)

    // --- Queue Summary Mirrors ---
    Q_PROPERTY(int queuedCount READ queuedCount NOTIFY queueStateChanged)
    Q_PROPERTY(int runningCount READ runningCount NOTIFY queueStateChanged)
    Q_PROPERTY(int failedCount READ failedCount NOTIFY queueStateChanged)
    Q_PROPERTY(int succeededCount READ succeededCount NOTIFY queueStateChanged)
    Q_PROPERTY(int elevatedQueuedCount READ elevatedQueuedCount NOTIFY queueStateChanged)
    Q_PROPERTY(bool hasRunningJobs READ hasRunningJobs NOTIFY queueStateChanged)
    Q_PROPERTY(bool hasQueuedJobs READ hasQueuedJobs NOTIFY queueStateChanged)
    Q_PROPERTY(bool hasDestructiveQueued READ hasDestructiveQueued NOTIFY queueStateChanged)

    // --- Backups, History & Persisted Layout ---
    Q_PROPERTY(QVariantList recentBackups READ recentBackups NOTIFY backupsChanged)
    Q_PROPERTY(qint64 backupsTotalBytes READ backupsTotalBytes NOTIFY backupsChanged)
    Q_PROPERTY(QVariantList actionHistory READ actionHistory NOTIFY historyChanged)
    Q_PROPERTY(int windowWidth READ windowWidth WRITE setWindowWidth NOTIFY layoutChanged)
    Q_PROPERTY(int windowHeight READ windowHeight WRITE setWindowHeight NOTIFY layoutChanged)
    Q_PROPERTY(int sidebarWidth READ sidebarWidth WRITE setSidebarWidth NOTIFY layoutChanged)
    Q_PROPERTY(int queueDrawerHeight READ queueDrawerHeight WRITE setQueueDrawerHeight NOTIFY layoutChanged)

public:
    explicit Backend(const omakit::SystemPaths &paths = omakit::SystemPaths::systemDefaults(),
                     FilePicker *picker = nullptr, bool autoScan = true, QObject *parent = nullptr);
    ~Backend() override;

    // Source & Scan Getters
    bool importedMode() const { return m_importedMode; }
    bool isBundleMode() const { return m_isBundleMode; }
    bool manifestDirty() const { return m_manifestDirty; }
    QVariantMap paritySummary() const { return m_paritySummary; }
    QString sourceHost() const;
    QString sourceTimestamp() const;
    QString sourceManifestPath() const { return m_importedManifestPath; }
    QString omarchyVersion() const;
    QString omarchyChannel() const;
    bool scanning() const { return m_scanner.isScanning(); }
    bool hasData() const { return m_hasData; }
    bool cleanStockBox() const;
    QString errorBanner() const { return m_errorBanner; }
    QString noticeBanner() const { return m_noticeBanner; }
    QString defaultBackupDir() const { return m_paths.tildePath(m_paths.backupDir); }

    // Filter Getters / Setters
    bool stacksScope() const { return m_stacksScope; }
    void setStacksScope(bool stacks);
    QString searchText() const { return m_searchText; }
    void setSearchText(const QString &text);
    bool showPortable() const { return m_showPortable; }
    void setShowPortable(bool show);
    bool showPersonal() const { return m_showPersonal; }
    void setShowPersonal(bool show);
    bool showMachineSpecific() const { return m_showMachineSpecific; }
    void setShowMachineSpecific(bool show);
    bool showInactive() const { return m_showInactive; }
    void setShowInactive(bool show);
    bool showIgnored() const { return m_showIgnored; }
    void setShowIgnored(bool show);
    QString categoryFilter() const { return m_categoryFilter; }
    void setCategoryFilter(const QString &category);
    QString statusFilter() const { return m_statusFilter; }
    void setStatusFilter(const QString &status);
    QVariantList categoryOptions() const { return m_categoryOptions; }

    // Sort, Grouping & Overview Getters / Setters
    QString sortMode() const { return omakit::sortModeToString(m_sortMode); }
    void setSortMode(const QString &mode);
    bool sortDescending() const { return m_sortDescending; }
    void setSortDescending(bool descending);
    bool groupingEnabled() const { return m_groupingEnabled; }
    void setGroupingEnabled(bool enabled);
    bool sortSupportsGrouping() const { return omakit::sortModeSupportsGrouping(m_sortMode); }
    QVariantMap overviewSummary() const { return m_overviewSummary; }

    // Counts
    int totalItemCount() const { return m_itemModel.rowCount(); }
    int visibleItemCount() const { return m_itemProxy.rowCount(); }
    int totalStackCount() const { return m_stackModel.rowCount(); }
    int visibleStackCount() const { return m_stackProxy.rowCount(); }
    int portableCount() const { return m_portableCount; }
    int personalCount() const { return m_personalCount; }
    int machineSpecificCount() const { return m_machineSpecificCount; }
    int missingCount() const { return m_missingCount; }
    int installedCount() const { return m_installedCount; }
    int differsCount() const { return m_differsCount; }
    int removedStockCount() const { return m_removedStockCount; }
    int manualCount() const { return m_manualCount; }
    int ignoredCount() const { return m_ignoredCount; }

    // Models
    QAbstractItemModel *itemsModel() { return &m_itemProxy; }
    QAbstractItemModel *stacksModel() { return &m_stackProxy; }
    QAbstractItemModel *walkthroughModel() { return &m_walkthroughModel; }
    omakit::ExecutionQueue *queue() { return &m_queue; }

    // Selection
    QString selectedId() const { return m_selectedId; }
    bool selectedIsStack() const { return m_selectedIsStack; }
    QVariantMap selectedDetail() const { return m_selectedDetail; }

    // Walkthrough
    bool walkthroughActive() const { return m_walkthroughActive; }
    bool walkthroughSkipMatching() const { return m_walkthroughSkipMatching; }
    void setWalkthroughSkipMatching(bool skip);
    QString walkthroughOrderMode() const { return m_walkthroughOrderMode; }
    void setWalkthroughOrderMode(const QString &mode);
    int walkthroughIndex() const { return m_walkthroughIndex; }
    int walkthroughTotal() const { return m_walkthroughModel.rowCount(); }
    bool walkthroughCompleted() const { return m_walkthroughCompleted; }
    int walkthroughQueuedCount() const { return m_walkthroughQueuedCount; }
    int walkthroughSkippedCount() const { return m_walkthroughSkippedCount; }
    int walkthroughManualCount() const { return m_walkthroughManualCount; }
    QVariantMap walkthroughCurrent() const { return m_walkthroughCurrent; }

    // Queue Mirrors
    int queuedCount() const { return m_queue.queuedCount(); }
    int runningCount() const { return m_queue.runningCount(); }
    int failedCount() const { return m_queue.failedCount(); }
    int succeededCount() const { return m_queue.succeededCount(); }
    int elevatedQueuedCount() const { return m_queue.elevatedQueuedCount(); }
    bool hasRunningJobs() const { return m_queue.isRunning(); }
    bool hasQueuedJobs() const { return m_queue.queuedCount() > 0; }
    bool hasDestructiveQueued() const { return m_queue.hasDestructiveQueued(); }

    QVariantList recentBackups() const { return m_recentBackups; }
    qint64 backupsTotalBytes() const { return m_backupsTotalBytes; }
    QVariantList actionHistory() const { return m_actionHistory; }
    int windowWidth() const { return m_windowWidth; }
    void setWindowWidth(int w);
    int windowHeight() const { return m_windowHeight; }
    void setWindowHeight(int h);
    int sidebarWidth() const { return m_sidebarWidth; }
    void setSidebarWidth(int w);
    int queueDrawerHeight() const { return m_queueDrawerHeight; }
    void setQueueDrawerHeight(int h);

    // --- QML Actions ---
    Q_INVOKABLE void selectItem(const QString &id);
    Q_INVOKABLE void selectStack(const QString &stackId);
    Q_INVOKABLE void selectRow(int row);

    Q_INVOKABLE void toggleQueued(const QString &id, bool isStack);
    Q_INVOKABLE void queueAction(const QString &id, bool isStack, const QString &actionKind);
    Q_INVOKABLE void unqueueTarget(const QString &id);
    Q_INVOKABLE void selectAllVisible();
    Q_INVOKABLE void clearQueue();
    Q_INVOKABLE QVariantMap previewPlan(const QString &id, bool isStack, const QString &actionKind);
    Q_INVOKABLE QVariantMap preflightSummary();
    Q_INVOKABLE void runSingleNow(const QString &id, bool isStack, const QString &actionKind);
    Q_INVOKABLE void runQueue();
    Q_INVOKABLE void cancelQueue();
    Q_INVOKABLE void retryFailed();
    Q_INVOKABLE void dismissCompletedJobs();
    Q_INVOKABLE void openJobInTerminal(int index);

    Q_INVOKABLE void startWalkthrough();
    Q_INVOKABLE void stopWalkthrough();
    Q_INVOKABLE void walkthroughQueueAndNext();
    Q_INVOKABLE void walkthroughSkipAndNext();
    Q_INVOKABLE void walkthroughBack();
    Q_INVOKABLE void walkthroughJumpTo(int index);

    Q_INVOKABLE void openManifestDialog();
    Q_INVOKABLE bool openManifestFile(const QString &path);
    Q_INVOKABLE void returnToLocalAudit();
    Q_INVOKABLE void refreshLiveScan();
    Q_INVOKABLE void exportManifestDialog();
    Q_INVOKABLE void exportManifestWithOptionsDialog(bool includePersonal = false,
                                                     bool includeMachineSpecific = false,
                                                     bool embedPayloads = true);
    Q_INVOKABLE void exportBundleDialog(bool includePersonal = false, bool includeMachineSpecific = false);
    Q_INVOKABLE QVariantMap exportReadinessSummary(bool includePersonal = false,
                                                   bool includeMachineSpecific = false,
                                                   bool embedPayloads = true) const;
    Q_INVOKABLE bool exportManifestWithOptions(const QString &path, bool includePersonal = false,
                                               bool includeMachineSpecific = false, bool embedPayloads = true);
    Q_INVOKABLE bool exportBundle(const QString &path, bool includePersonal = false,
                                  bool includeMachineSpecific = false);
    Q_INVOKABLE bool absorbItemToManifest(const QString &itemId);
    Q_INVOKABLE int absorbAllDriftedToManifest();
    Q_INVOKABLE bool saveOpenManifest(const QString &targetPath = QString());
    Q_INVOKABLE QString manualChecklistMarkdown() const;
    Q_INVOKABLE bool exportManualChecklist(const QString &path);
    Q_INVOKABLE void exportManualChecklistDialog();

    Q_INVOKABLE void resetFilters();
    Q_INVOKABLE void selectSortMode(const QString &mode);
    Q_INVOKABLE void toggleSortDirection();
    Q_INVOKABLE int sectionCount(const QString &sectionKey) const;
    Q_INVOKABLE void openUrl(const QString &url);
    Q_INVOKABLE void openPathInEditor(const QString &path);
    Q_INVOKABLE void revealPath(const QString &path);
    Q_INVOKABLE void copyToClipboard(const QString &text);
    Q_INVOKABLE void restoreBackup(const QString &backupId);
    Q_INVOKABLE QVariantMap previewBackupDiff(const QString &backupId) const;
    Q_INVOKABLE bool deleteBackup(const QString &backupId);
    Q_INVOKABLE QVariantMap pruneBackups(int keepCount, int keepDays = 0);
    Q_INVOKABLE void refreshBackups();
    Q_INVOKABLE void clearActionHistory();
    Q_INVOKABLE void refreshActionHistory();
    Q_INVOKABLE void setItemNote(const QString &id, const QString &note);
    Q_INVOKABLE void setItemPortabilityOverride(const QString &id, const QString &tier);
    Q_INVOKABLE void setItemIgnored(const QString &id, bool ignored);
    Q_INVOKABLE void dismissErrorBanner();
    Q_INVOKABLE void dismissNoticeBanner();

    // Test hook: injects a synthetic ScanSnapshot synchronously without touching host tools.
    void loadSnapshotForTesting(const omakit::ScanSnapshot &snapshot);

signals:
    void stateChanged();
    void scanStateChanged();
    void filterStateChanged();
    void sortStateChanged();
    void selectionChanged();
    void walkthroughChanged();
    void queueStateChanged();
    void backupsChanged();
    void historyChanged();
    void layoutChanged();
    void bannerChanged();

private:
    enum class PendingExport { None, ManifestJson, ManifestJsonWithOptions, BundleArchive, ManualChecklist };

    void cleanupExtractedBundle();
    void rebuildActiveView();
    void rebuildCountsAndCategories();
    void rebuildSelectedDetail();
    void rebuildWalkthroughEntries();
    void advanceWalkthroughToNextPending(int fromIndex);
    void syncQueueSelectionStates();
    void loadSortPreferences();
    void saveSortPreferences() const;
    void loadLayoutPreferences();
    void saveLayoutPreferences() const;
    void applySortConfig();
    QString preferencesFilePath() const;
    void recordJobHistory(const QString &jobId, omakit::JobStatus status);
    QVariantList backupsForItem(const QString &itemId) const;
    void requestAsyncCascadeCheck(const QString &pkgName) const;
    QVariantMap buildItemDetailMap(const omakit::CustomizationItem &item) const;
    QVariantMap buildStackDetailMap(const omakit::CompositeStack &stack) const;
    omakit::ActionKind defaultActionForItem(const omakit::CustomizationItem &item) const;
    omakit::ActionKind defaultActionForStack(const omakit::CompositeStack &stack) const;
    void setErrorBanner(const QString &msg);
    void setNoticeBanner(const QString &msg);

    omakit::SystemPaths m_paths;
    FilePicker *m_picker = nullptr;
    bool m_ownsPicker = false;
    PendingExport m_pendingExport = PendingExport::None;

    omakit::SystemScanner m_scanner;
    omakit::BackupManager m_backupManager;
    omakit::StateStore m_stateStore;
    omakit::ActionPlanner m_planner;
    omakit::ExecutionQueue m_queue;

    omakit::ScanSnapshot m_liveSnapshot;
    omakit::ManifestDocument m_importedDoc;
    omakit::ManifestDocument m_activeDoc;

    bool m_importedMode = false;
    bool m_isBundleMode = false;
    bool m_manifestDirty = false;
    bool m_hasData = false;
    QString m_importedManifestPath;
    QString m_extractedBundleDir;
    omakit::BundleManager::ExportOptions m_pendingExportOpts;
    QVariantMap m_paritySummary;
    QString m_errorBanner;
    QString m_noticeBanner;

    omakit::ItemListModel m_itemModel;
    omakit::ItemFilterProxyModel m_itemProxy;
    omakit::StackListModel m_stackModel;
    omakit::StackFilterProxyModel m_stackProxy;
    omakit::WalkthroughListModel m_walkthroughModel;

    bool m_stacksScope = false;
    QString m_searchText;
    bool m_showPortable = true;
    bool m_showPersonal = true;
    bool m_showMachineSpecific = true;
    bool m_showInactive = false;
    bool m_showIgnored = false;
    QString m_categoryFilter;
    QString m_statusFilter;
    QVariantList m_categoryOptions;

    omakit::SortMode m_sortMode = omakit::SortMode::MachineModified;
    bool m_sortDescending = true;
    bool m_groupingEnabled = true;
    QVariantMap m_overviewSummary;

    mutable QHash<QString, omakit::ActionPlanner::CascadeCheck> m_cascadeCache;
    mutable QSet<QString> m_cascadeInFlight;
    quint64 m_cascadeGen = 0;

    int m_portableCount = 0;
    int m_personalCount = 0;
    int m_machineSpecificCount = 0;
    int m_missingCount = 0;
    int m_installedCount = 0;
    int m_differsCount = 0;
    int m_removedStockCount = 0;
    int m_manualCount = 0;
    int m_ignoredCount = 0;

    QString m_selectedId;
    bool m_selectedIsStack = false;
    QVariantMap m_selectedDetail;

    bool m_walkthroughActive = false;
    bool m_walkthroughSkipMatching = true;
    QString m_walkthroughOrderMode = QStringLiteral("dependency");
    int m_walkthroughIndex = 0;
    bool m_walkthroughCompleted = false;
    int m_walkthroughQueuedCount = 0;
    int m_walkthroughSkippedCount = 0;
    int m_walkthroughManualCount = 0;
    QVariantMap m_walkthroughCurrent;

    QVariantList m_recentBackups;
    qint64 m_backupsTotalBytes = 0;
    QVariantList m_actionHistory;
    QHash<QString, omakit::ItemOverride> m_overrides;
    QHash<QString, QString> m_jobBeforeStatus;

    int m_windowWidth = 1200;
    int m_windowHeight = 780;
    int m_sidebarWidth = 360;
    int m_queueDrawerHeight = 240;
};
