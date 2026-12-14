#include "backend.h"

#include "livereconciler.h"
#include "manifeststore.h"
#include "portalfilepicker.h"

#include <QClipboard>
#include <QCollator>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHostInfo>
#include <QMetaObject>
#include <QPointer>
#include <QProcess>
#include <QSettings>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <algorithm>

namespace {

bool itemMatchesTargetInMode(const omakit::CustomizationItem &item, bool importedMode) {
    if (importedMode) {
        if (item.liveStatus == omakit::LiveStatus::Installed)
            return true;
        if (item.category == QLatin1String("packages") && item.subcategory == QLatin1String("removed-stock")
            && item.liveStatus == omakit::LiveStatus::RemovedFromStock) {
            return true;
        }
        return false;
    }
    return item.liveStatus == omakit::LiveStatus::NotInstalled;
}

bool stackMatchesTargetInMode(const omakit::CompositeStack &stack, bool importedMode) {
    return importedMode ? stack.liveStatus == omakit::LiveStatus::Installed
                        : stack.liveStatus == omakit::LiveStatus::NotInstalled;
}

bool matchesPortabilityFilter(omakit::Portability p, bool showPortable, bool showPersonal, bool showMachine) {
    switch (p) {
    case omakit::Portability::Portable: return showPortable;
    case omakit::Portability::Personal: return showPersonal;
    case omakit::Portability::MachineSpecific: return showMachine;
    }
    return showPortable;
}

bool isUninstallOnlyWarning(const QString &w) {
    const QString low = w.toLower();
    return low.contains(QLatin1String("switches back to"))
        || low.contains(QLatin1String("switches active theme back"))
        || low.contains(QLatin1String("removed directly without local backup"))
        || low.contains(QLatin1String("cascade removal"))
        || low.contains(QLatin1String("keep backup before removing"))
        || low.contains(QLatin1String("stops automatic"))
        || low.contains(QLatin1String("reverting replaces"))
        || low.contains(QLatin1String("reverting configs"))
        || low.contains(QLatin1String("restores omarchy stock"))
        || low.contains(QLatin1String("resets bar layout"))
        || low.contains(QLatin1String("keeping stock omarchy"))
        || low.contains(QLatin1String("keeping shared package"))
        || low.contains(QLatin1String("disable only"))
        || low.contains(QLatin1String("never blindly delete"))
        || low.contains(QLatin1String("remove via vendor uninstaller"));
}

int walkthroughDependencyRank(const omakit::CustomizationItem &it) {
    if (it.id == QLatin1String("system:omarchy-repo-channel"))
        return 0;
    if (it.category == QLatin1String("packages"))
        return it.subcategory == QLatin1String("aur") ? 2 : 1;
    if (it.category == QLatin1String("languages"))
        return 3;
    if (it.category == QLatin1String("themes") || it.category == QLatin1String("fonts"))
        return 4;
    if (it.category == QLatin1String("plugins"))
        return 5;
    if (it.category == QLatin1String("hooks"))
        return 6;
    if (it.category == QLatin1String("configs"))
        return 7;
    if (it.category == QLatin1String("webapps"))
        return 8;
    if (it.category == QLatin1String("binaries") || it.category == QLatin1String("external_software"))
        return 9;
    if (it.category == QLatin1String("services"))
        return 10;
    if (it.category == QLatin1String("ai_agents"))
        return 11;
    if (it.category == QLatin1String("defaults"))
        return 12;
    return 13;
}

QVariantMap safetySummaryToMap(const omakit::SafetySummary &s) {
    return {
        {"impactText", s.impactText},
        {"reversibilityText", s.reversibilityText},
        {"requiresRoot", s.requiresRoot},
        {"willCreateBackup", s.willCreateBackup},
        {"isDestructive", s.isDestructive},
        {"blocked", s.blocked},
    };
}

} // namespace

Backend::Backend(const omakit::SystemPaths &paths, FilePicker *picker, bool autoScan, QObject *parent)
    : QObject(parent),
      m_paths(paths),
      m_picker(picker ? picker : new PortalFilePicker(this)),
      m_ownsPicker(picker == nullptr),
      m_scanner(paths, this),
      m_backupManager(paths),
      m_stateStore(paths),
      m_planner(paths),
      m_queue(paths, this) {
    m_itemProxy.setSourceModel(&m_itemModel);
    m_stackProxy.setSourceModel(&m_stackModel);
    m_stackProxy.setItemsModel(&m_itemModel);
    m_overrides = m_stateStore.loadOverrides();
    loadSortPreferences();
    loadLayoutPreferences();
    applySortConfig();

    connect(&m_itemProxy, &omakit::ItemFilterProxyModel::filterChanged, this, &Backend::filterStateChanged);
    connect(&m_stackProxy, &omakit::StackFilterProxyModel::filterChanged, this, &Backend::filterStateChanged);

    connect(&m_scanner, &omakit::SystemScanner::scanStarted, this, &Backend::scanStateChanged);
    connect(&m_scanner, &omakit::SystemScanner::scanFinished, this, [this](const omakit::ScanSnapshot &snapshot) {
        m_liveSnapshot = snapshot;
        m_stateStore.updateScanIndex(m_liveSnapshot.manifest);
        m_cascadeCache.clear();
        m_cascadeInFlight.clear();
        ++m_cascadeGen;
        m_hasData = true;
        rebuildActiveView();
        emit scanStateChanged();
    });
    connect(&m_scanner, &omakit::SystemScanner::scanFailed, this, [this](const QString &error) {
        setErrorBanner(error);
        emit scanStateChanged();
    });

    connect(&m_queue, &omakit::ExecutionQueue::summaryChanged, this, [this] {
        syncQueueSelectionStates();
        rebuildSelectedDetail();
        emit queueStateChanged();
    });
    connect(&m_queue, &omakit::ExecutionQueue::jobStarted, this, [this](const QString &jobId, const QString &) {
        for (const auto &job : m_queue.jobs()) {
            if (job.jobId == jobId) {
                if (const auto *it = m_itemModel.findById(job.step.itemId))
                    m_jobBeforeStatus.insert(jobId, omakit::liveStatusToString(it->liveStatus));
                break;
            }
        }
    });
    connect(&m_queue, &omakit::ExecutionQueue::jobFinished, this,
            [this](const QString &jobId, omakit::JobStatus status, const QStringList &) {
                recordJobHistory(jobId, status);
                if (status == omakit::JobStatus::Succeeded)
                    refreshBackups();
            });
    connect(&m_queue, &omakit::ExecutionQueue::queueDrained, this, [this](int succeeded, int failed) {
        refreshBackups();
        if (succeeded > 0) {
            refreshLiveScan();
            m_scanner.triggerExternalReportRefresh();
        }
        if (failed > 0 && m_errorBanner.isEmpty()) {
            for (const auto &job : m_queue.jobs()) {
                if (job.status == omakit::JobStatus::Failed && !job.errorText.isEmpty()) {
                    setErrorBanner(job.errorText);
                    break;
                }
            }
        }
    });
    connect(&m_queue, &omakit::ExecutionQueue::errorOccurred, this, [this](const QString &msg) {
        setErrorBanner(msg);
    });

    connect(m_picker, &FilePicker::fileOpened, this, [this](const QString &path) {
        openManifestFile(path);
    });
    connect(m_picker, &FilePicker::fileSaved, this, [this](const QString &path) {
        const PendingExport kind = m_pendingExport;
        m_pendingExport = PendingExport::None;
        if (kind == PendingExport::ManifestJson) {
            const auto res = omakit::ManifestStore::saveToFile(m_activeDoc, path);
            if (res.ok)
                setNoticeBanner(tr("Saved manifest to %1").arg(m_paths.tildePath(path)));
            else
                setErrorBanner(res.error);
        } else if (kind == PendingExport::ManifestJsonWithOptions) {
            exportManifestWithOptions(path, m_pendingExportOpts.includePersonal,
                                      m_pendingExportOpts.includeMachineSpecific, m_pendingExportOpts.embedPayloads);
        } else if (kind == PendingExport::BundleArchive) {
            exportBundle(path, m_pendingExportOpts.includePersonal, m_pendingExportOpts.includeMachineSpecific);
        } else if (kind == PendingExport::ManualChecklist) {
            exportManualChecklist(path);
        }
    });
    connect(m_picker, &FilePicker::failed, this, [this](const QString &error) {
        m_pendingExport = PendingExport::None;
        setErrorBanner(error);
    });
    connect(m_picker, &FilePicker::cancelled, this, [this] { m_pendingExport = PendingExport::None; });

    refreshBackups();
    refreshActionHistory();

    // Warm-load cached report manifest synchronously (milliseconds) so the window
    // displays populated data on frame 1 while the live background scan runs.
    if (autoScan && !m_paths.defaultReportManifest.isEmpty() && QFileInfo::exists(m_paths.defaultReportManifest)) {
        const auto cached = omakit::ManifestStore::loadFromFile(m_paths.defaultReportManifest);
        if (cached.ok) {
            m_liveSnapshot.manifest = cached.document;
            for (const auto &it : cached.document.items)
                m_liveSnapshot.liveItemsById.insert(it.id, it);
            m_hasData = true;
            rebuildActiveView();
        }
    }

    if (autoScan)
        QTimer::singleShot(0, this, &Backend::refreshLiveScan);
}

Backend::~Backend() {
    cleanupExtractedBundle();
}

void Backend::cleanupExtractedBundle() {
    if (!m_extractedBundleDir.isEmpty()) {
        QDir(m_extractedBundleDir).removeRecursively();
        m_extractedBundleDir.clear();
    }
}

QString Backend::sourceHost() const {
    if (!m_activeDoc.machine.hostname.isEmpty())
        return m_activeDoc.machine.hostname;
    return QHostInfo::localHostName();
}

QString Backend::sourceTimestamp() const { return m_activeDoc.generatedAt; }
QString Backend::omarchyVersion() const { return m_activeDoc.machine.omarchyVersion; }
QString Backend::omarchyChannel() const { return m_activeDoc.machine.omarchyChannel; }
bool Backend::cleanStockBox() const { return m_hasData && !m_importedMode && m_activeDoc.items.isEmpty(); }

void Backend::setStacksScope(bool stacks) {
    if (m_stacksScope == stacks)
        return;
    m_stacksScope = stacks;
    if (m_stacksScope && (!m_selectedIsStack || m_selectedId.isEmpty()) && m_stackProxy.rowCount() > 0)
        selectStack(m_stackProxy.idAt(0));
    else if (!m_stacksScope && (m_selectedIsStack || m_selectedId.isEmpty()) && m_itemProxy.rowCount() > 0)
        selectItem(m_itemProxy.idAt(0));
    emit filterStateChanged();
}

void Backend::setSearchText(const QString &text) {
    if (m_searchText == text)
        return;
    m_searchText = text;
    m_itemProxy.setSearchText(text);
    m_stackProxy.setSearchText(text);
    emit filterStateChanged();
}

void Backend::setShowPortable(bool show) {
    if (m_showPortable == show)
        return;
    m_showPortable = show;
    m_itemProxy.setPortabilityFilters(m_showPortable, m_showPersonal, m_showMachineSpecific);
    m_stackProxy.setPortabilityFilters(m_showPortable, m_showPersonal, m_showMachineSpecific);
    if (m_walkthroughActive)
        rebuildWalkthroughEntries();
    emit filterStateChanged();
}

void Backend::setShowPersonal(bool show) {
    if (m_showPersonal == show)
        return;
    m_showPersonal = show;
    m_itemProxy.setPortabilityFilters(m_showPortable, m_showPersonal, m_showMachineSpecific);
    m_stackProxy.setPortabilityFilters(m_showPortable, m_showPersonal, m_showMachineSpecific);
    if (m_walkthroughActive)
        rebuildWalkthroughEntries();
    emit filterStateChanged();
}

void Backend::setShowMachineSpecific(bool show) {
    if (m_showMachineSpecific == show)
        return;
    m_showMachineSpecific = show;
    m_itemProxy.setPortabilityFilters(m_showPortable, m_showPersonal, m_showMachineSpecific);
    m_stackProxy.setPortabilityFilters(m_showPortable, m_showPersonal, m_showMachineSpecific);
    if (m_walkthroughActive)
        rebuildWalkthroughEntries();
    emit filterStateChanged();
}

void Backend::setShowInactive(bool show) {
    if (m_showInactive == show)
        return;
    m_showInactive = show;
    m_itemProxy.setShowInactive(show);
    if (m_walkthroughActive)
        rebuildWalkthroughEntries();
    emit filterStateChanged();
}

void Backend::setShowIgnored(bool show) {
    if (m_showIgnored == show)
        return;
    m_showIgnored = show;
    m_itemProxy.setShowIgnored(show);
    if (m_walkthroughActive)
        rebuildWalkthroughEntries();
    emit filterStateChanged();
}

void Backend::setCategoryFilter(const QString &category) {
    if (m_categoryFilter == category)
        return;
    m_categoryFilter = category;
    m_itemProxy.setCategoryFilter(category);
    emit filterStateChanged();
}

void Backend::setStatusFilter(const QString &status) {
    if (m_statusFilter == status)
        return;
    m_statusFilter = status;
    m_itemProxy.setStatusFilter(status);
    m_stackProxy.setStatusFilter(status);
    emit filterStateChanged();
}

void Backend::setSortMode(const QString &mode) {
    const omakit::SortMode parsed = omakit::sortModeFromString(mode, m_sortMode);
    if (m_sortMode == parsed)
        return;
    m_sortMode = parsed;
    applySortConfig();
    saveSortPreferences();
    if (m_walkthroughActive && m_walkthroughOrderMode == QLatin1String("active_sort"))
        rebuildWalkthroughEntries();
    emit sortStateChanged();
    emit filterStateChanged();
}

void Backend::setSortDescending(bool descending) {
    if (m_sortDescending == descending)
        return;
    m_sortDescending = descending;
    applySortConfig();
    saveSortPreferences();
    if (m_walkthroughActive && m_walkthroughOrderMode == QLatin1String("active_sort"))
        rebuildWalkthroughEntries();
    emit sortStateChanged();
    emit filterStateChanged();
}

void Backend::setGroupingEnabled(bool enabled) {
    if (m_groupingEnabled == enabled)
        return;
    m_groupingEnabled = enabled;
    applySortConfig();
    saveSortPreferences();
    emit sortStateChanged();
    emit filterStateChanged();
}

void Backend::selectSortMode(const QString &mode) {
    const omakit::SortMode parsed = omakit::sortModeFromString(mode, m_sortMode);
    const bool defaultDesc = omakit::sortModeDefaultDescending(parsed);
    if (m_sortMode == parsed && m_sortDescending == defaultDesc)
        return;
    m_sortMode = parsed;
    m_sortDescending = defaultDesc;
    applySortConfig();
    saveSortPreferences();
    if (m_walkthroughActive && m_walkthroughOrderMode == QLatin1String("active_sort"))
        rebuildWalkthroughEntries();
    emit sortStateChanged();
    emit filterStateChanged();
}

void Backend::toggleSortDirection() {
    setSortDescending(!m_sortDescending);
}

int Backend::sectionCount(const QString &sectionKey) const {
    return m_stacksScope ? m_stackProxy.sectionCount(sectionKey) : m_itemProxy.sectionCount(sectionKey);
}

void Backend::setWalkthroughSkipMatching(bool skip) {
    if (m_walkthroughSkipMatching == skip)
        return;
    m_walkthroughSkipMatching = skip;
    if (m_walkthroughActive)
        rebuildWalkthroughEntries();
    emit walkthroughChanged();
}

void Backend::setWalkthroughOrderMode(const QString &mode) {
    const QString norm = (mode == QLatin1String("active_sort")) ? QStringLiteral("active_sort")
                                                                : QStringLiteral("dependency");
    if (m_walkthroughOrderMode == norm)
        return;
    m_walkthroughOrderMode = norm;
    saveSortPreferences();
    if (m_walkthroughActive)
        rebuildWalkthroughEntries();
    emit walkthroughChanged();
}

void Backend::selectItem(const QString &id) {
    if (id.isEmpty())
        return;
    m_selectedId = id;
    m_selectedIsStack = false;
    rebuildSelectedDetail();
}

void Backend::selectStack(const QString &stackId) {
    if (stackId.isEmpty())
        return;
    m_selectedId = stackId;
    m_selectedIsStack = true;
    rebuildSelectedDetail();
}

void Backend::selectRow(int row) {
    if (m_stacksScope) {
        const QString id = m_stackProxy.idAt(row);
        if (!id.isEmpty())
            selectStack(id);
    } else {
        const QString id = m_itemProxy.idAt(row);
        if (!id.isEmpty())
            selectItem(id);
    }
}

void Backend::toggleQueued(const QString &id, bool isStack) {
    if (m_queue.containsTargetId(id)) {
        unqueueTarget(id);
        return;
    }
    if (isStack) {
        if (const auto *st = m_stackModel.findById(id))
            queueAction(id, true, omakit::actionKindToString(defaultActionForStack(*st)));
    } else {
        if (const auto *it = m_itemModel.findById(id))
            queueAction(id, false, omakit::actionKindToString(defaultActionForItem(*it)));
    }
}

void Backend::queueAction(const QString &id, bool isStack, const QString &actionKind) {
    const omakit::ActionKind kind = omakit::actionKindFromString(actionKind);
    omakit::ActionPlan plan;
    if (isStack) {
        if (const auto *st = m_stackModel.findById(id))
            plan = m_planner.planStack(*st, kind, m_liveSnapshot, m_activeDoc);
    } else {
        if (const auto *it = m_itemModel.findById(id))
            plan = m_planner.planItem(*it, kind, m_liveSnapshot, m_activeDoc);
    }

    if (plan.steps.isEmpty()) {
        if (!plan.warnings.isEmpty())
            setErrorBanner(plan.warnings.constFirst());
        return;
    }

    if (plan.blockedByStockBase && !plan.warnings.isEmpty())
        setErrorBanner(plan.warnings.constFirst());

    m_queue.enqueuePlan(plan);
    syncQueueSelectionStates();
    rebuildSelectedDetail();
}

void Backend::unqueueTarget(const QString &id) {
    m_queue.removeTarget(id);
    syncQueueSelectionStates();
    rebuildSelectedDetail();
}

void Backend::selectAllVisible() {
    QList<omakit::ActionPlan> plans;
    if (m_stacksScope) {
        for (const QString &id : m_stackProxy.visibleIds()) {
            if (m_queue.containsTargetId(id))
                continue;
            if (const auto *st = m_stackModel.findById(id)) {
                const auto plan = m_planner.planStack(*st, defaultActionForStack(*st), m_liveSnapshot, m_activeDoc);
                if (!plan.steps.isEmpty() && !plan.blockedByStockBase)
                    plans.append(plan);
            }
        }
    } else {
        for (const QString &id : m_itemProxy.visibleIds()) {
            if (m_queue.containsTargetId(id))
                continue;
            if (const auto *it = m_itemModel.findById(id)) {
                const auto action = defaultActionForItem(*it);
                if (action == omakit::ActionKind::Manual)
                    continue;
                const auto plan = m_planner.planItem(*it, action, m_liveSnapshot, m_activeDoc);
                if (!plan.steps.isEmpty() && !plan.blockedByStockBase)
                    plans.append(plan);
            }
        }
    }

    if (!plans.isEmpty()) {
        const omakit::ActionPlan combined = m_planner.combineAndOptimize(plans);
        m_queue.enqueuePlan(combined.steps.isEmpty() ? plans.constFirst() : combined);
    }
    syncQueueSelectionStates();
    rebuildSelectedDetail();
}

void Backend::clearQueue() {
    m_queue.clearQueued();
    syncQueueSelectionStates();
    rebuildSelectedDetail();
}

QVariantMap Backend::previewPlan(const QString &id, bool isStack, const QString &actionKind) {
    const omakit::ActionKind kind = omakit::actionKindFromString(actionKind);
    omakit::ActionPlan plan;
    if (isStack) {
        if (const auto *st = m_stackModel.findById(id))
            plan = m_planner.planStack(*st, kind, m_liveSnapshot, m_activeDoc);
    } else {
        if (const auto *it = m_itemModel.findById(id))
            plan = m_planner.planItem(*it, kind, m_liveSnapshot, m_activeDoc);
    }

    QStringList commands;
    QString terminalCmd;
    for (const auto &step : plan.steps) {
        if (!step.commandPreview.isEmpty())
            commands << step.commandPreview;
        if (terminalCmd.isEmpty() && !step.terminalFallbackCommand.isEmpty())
            terminalCmd = step.terminalFallbackCommand;
    }

    return {
        {"automated", plan.automated},
        {"commands", commands},
        {"terminalCommand", terminalCmd},
        {"warnings", plan.warnings},
        {"cascadeRemovals", plan.cascadeRemovals},
        {"blockedByStockBase", plan.blockedByStockBase},
        {"backupPaths", plan.backupPaths},
        {"elevatedStepCount", plan.elevatedStepCount},
        {"destructiveStepCount", plan.destructiveStepCount},
        {"manualStepCount", plan.manualStepCount},
    };
}

QVariantMap Backend::preflightSummary() {
    int jobCount = 0;
    int elevatedCount = 0;
    int destructiveCount = 0;
    QStringList backupPaths;
    QStringList warnings;
    QStringList pkgsToDrop;

    for (const auto &job : m_queue.jobs()) {
        if (job.status != omakit::JobStatus::Queued)
            continue;
        ++jobCount;
        if (job.step.requiresElevation)
            ++elevatedCount;
        if (job.step.isDestructive)
            ++destructiveCount;
        for (const QString &bp : job.step.backupPaths)
            if (!backupPaths.contains(bp))
                backupPaths << bp;
        if (job.step.isPacmanTransaction && job.step.action == omakit::ActionKind::Uninstall) {
            bool afterDashDash = false;
            for (const QString &arg : job.step.arguments) {
                if (arg == QLatin1String("--")) {
                    afterDashDash = true;
                    continue;
                }
                if (afterDashDash && !arg.startsWith(QLatin1Char('-')) && !pkgsToDrop.contains(arg))
                    pkgsToDrop << arg;
            }
        }
    }

    QStringList cascadeRemovals;
    QStringList stockBaseHits;
    bool blockedByStockBase = false;
    if (!pkgsToDrop.isEmpty()) {
        QStringList sortedPkgs = pkgsToDrop;
        sortedPkgs.sort();
        const QString cacheKey = sortedPkgs.join(QLatin1Char(','));
        omakit::ActionPlanner::CascadeCheck check;
        if (m_cascadeCache.contains(cacheKey)) {
            check = m_cascadeCache.value(cacheKey);
        } else {
            check = m_planner.checkPackageRemovalCascade(pkgsToDrop, m_liveSnapshot.stockBasePackages);
            m_cascadeCache.insert(cacheKey, check);
        }
        cascadeRemovals = check.wouldRemove;
        stockBaseHits = check.stockBaseHits;
        blockedByStockBase = !check.stockBaseHits.isEmpty();
        if (blockedByStockBase) {
            warnings << (tr("Blocked: removing this would remove protected stock Omarchy packages.")
                         + QStringLiteral(" (%1)").arg(check.stockBaseHits.join(QStringLiteral(", "))));
        }
    }

    const auto qSafety = omakit::LiveReconciler::buildQueueSafetySummary(
        jobCount, elevatedCount, destructiveCount, backupPaths, cascadeRemovals, stockBaseHits, blockedByStockBase,
        m_paths);

    return {
        {"jobCount", jobCount},
        {"elevatedCount", elevatedCount},
        {"destructiveCount", destructiveCount},
        {"backupDir", m_paths.tildePath(m_paths.backupDir)},
        {"backupPaths", backupPaths},
        {"warnings", warnings},
        {"cascadeRemovals", cascadeRemovals},
        {"stockBaseHits", stockBaseHits},
        {"blockedByStockBase", blockedByStockBase},
        {"safetySummary", safetySummaryToMap(qSafety)},
    };
}

void Backend::runSingleNow(const QString &id, bool isStack, const QString &actionKind) {
    queueAction(id, isStack, actionKind);
    runQueue();
}

void Backend::runQueue() {
    // Re-batch multiple pending queued steps cleanly before launching so the
    // user sees one polkit prompt per pacman batch instead of one per package.
    if (!m_queue.isRunning() && m_queue.queuedCount() > 1) {
        QList<omakit::ActionPlan> pendingPlans;
        for (const auto &job : m_queue.jobs()) {
            if (job.status != omakit::JobStatus::Queued)
                continue;
            omakit::ActionPlan single;
            single.steps.append(job.step);
            single.automated = !job.step.manual;
            single.backupPaths = job.step.backupPaths;
            single.elevatedStepCount = job.step.requiresElevation ? 1 : 0;
            single.destructiveStepCount = job.step.isDestructive ? 1 : 0;
            single.manualStepCount = job.step.manual ? 1 : 0;
            pendingPlans.append(single);
        }
        if (pendingPlans.size() > 1) {
            const omakit::ActionPlan optimized = m_planner.combineAndOptimize(pendingPlans);
            if (!optimized.steps.isEmpty()) {
                m_queue.clearQueued();
                m_queue.enqueuePlan(optimized);
            }
        }
    }
    m_queue.start();
}

void Backend::cancelQueue() { m_queue.cancel(); }
void Backend::retryFailed() { m_queue.retryFailed(); }
void Backend::dismissCompletedJobs() { m_queue.dismissCompleted(); }
void Backend::openJobInTerminal(int index) { m_queue.openJobInTerminal(index); }

void Backend::startWalkthrough() {
    m_walkthroughActive = true;
    m_walkthroughCompleted = false;
    m_walkthroughIndex = 0;
    rebuildWalkthroughEntries();
    emit walkthroughChanged();
}

void Backend::stopWalkthrough() {
    if (!m_walkthroughActive)
        return;
    m_walkthroughActive = false;
    emit walkthroughChanged();
}

void Backend::walkthroughQueueAndNext() {
    if (!m_walkthroughActive || m_walkthroughCompleted)
        return;
    const auto &entries = m_walkthroughModel.entries();
    if (m_walkthroughIndex < 0 || m_walkthroughIndex >= entries.size())
        return;

    const auto entry = entries.at(m_walkthroughIndex);
    if (!entry.manualOnly && !m_queue.containsTargetId(entry.id))
        toggleQueued(entry.id, entry.isStack);

    m_walkthroughModel.setDecision(m_walkthroughIndex, QStringLiteral("queued"));
    if (entry.isStack && !entry.memberIds.isEmpty())
        m_walkthroughModel.markResolvedByIds(QSet<QString>(entry.memberIds.begin(), entry.memberIds.end()));

    advanceWalkthroughToNextPending(m_walkthroughIndex + 1);
}

void Backend::walkthroughSkipAndNext() {
    if (!m_walkthroughActive || m_walkthroughCompleted)
        return;
    const auto &entries = m_walkthroughModel.entries();
    if (m_walkthroughIndex < 0 || m_walkthroughIndex >= entries.size())
        return;

    m_walkthroughModel.setDecision(m_walkthroughIndex, QStringLiteral("skipped"));
    advanceWalkthroughToNextPending(m_walkthroughIndex + 1);
}

void Backend::walkthroughBack() {
    if (!m_walkthroughActive)
        return;
    const auto &entries = m_walkthroughModel.entries();
    if (entries.isEmpty())
        return;

    if (m_walkthroughCompleted) {
        m_walkthroughCompleted = false;
        m_walkthroughIndex = entries.size() - 1;
    } else if (m_walkthroughIndex > 0) {
        int prev = m_walkthroughIndex - 1;
        while (prev > 0 && entries.at(prev).decision == QLatin1String("resolved"))
            --prev;
        m_walkthroughIndex = prev;
    }

    const auto &cur = entries.at(m_walkthroughIndex);
    if (cur.isStack) {
        if (const auto *st = m_stackModel.findById(cur.id))
            m_walkthroughCurrent = buildStackDetailMap(*st);
    } else {
        if (const auto *it = m_itemModel.findById(cur.id))
            m_walkthroughCurrent = buildItemDetailMap(*it);
    }
    emit walkthroughChanged();
}

void Backend::walkthroughJumpTo(int index) {
    const auto &entries = m_walkthroughModel.entries();
    if (!m_walkthroughActive || index < 0 || index >= entries.size())
        return;
    m_walkthroughCompleted = false;
    m_walkthroughIndex = index;
    const auto &cur = entries.at(m_walkthroughIndex);
    if (cur.isStack) {
        if (const auto *st = m_stackModel.findById(cur.id))
            m_walkthroughCurrent = buildStackDetailMap(*st);
    } else {
        if (const auto *it = m_itemModel.findById(cur.id))
            m_walkthroughCurrent = buildItemDetailMap(*it);
    }
    emit walkthroughChanged();
}

void Backend::openManifestDialog() {
    const QString initial = QFileInfo(m_paths.defaultReportManifest).absolutePath();
    m_picker->openFile(tr("Open Omarchy Manifest"), tr("Omarchy Manifest (*.json)"),
                       {QStringLiteral("*.json"), QStringLiteral("*.tar.zst")},
                       QFileInfo::exists(initial) ? initial : m_paths.homeDir);
}

bool Backend::openManifestFile(const QString &path) {
    QString extractedDir;
    const auto res = omakit::BundleManager::loadManifestOrBundle(path, &extractedDir);
    if (!res.ok) {
        if (!extractedDir.isEmpty())
            QDir(extractedDir).removeRecursively();
        setErrorBanner(res.error);
        return false;
    }
    cleanupExtractedBundle();
    m_extractedBundleDir = extractedDir;
    m_importedDoc = res.document;
    m_importedManifestPath = path;
    m_importedMode = true;
    m_isBundleMode = !m_extractedBundleDir.isEmpty();
    m_manifestDirty = false;
    m_hasData = true;
    // Per UX spec #4: imported manifests default to Portable only so personal
    // and machine-specific items are opt-in on a second machine.
    m_showPortable = true;
    m_showPersonal = false;
    m_showMachineSpecific = false;
    m_itemProxy.setPortabilityFilters(m_showPortable, m_showPersonal, m_showMachineSpecific);
    m_stackProxy.setPortabilityFilters(m_showPortable, m_showPersonal, m_showMachineSpecific);
    loadSortPreferences();
    applySortConfig();
    dismissErrorBanner();
    rebuildActiveView();
    emit sortStateChanged();
    emit filterStateChanged();
    return true;
}

void Backend::returnToLocalAudit() {
    if (!m_importedMode)
        return;
    cleanupExtractedBundle();
    m_importedMode = false;
    m_isBundleMode = false;
    m_manifestDirty = false;
    m_importedManifestPath.clear();
    m_showPortable = true;
    m_showPersonal = true;
    m_showMachineSpecific = true;
    m_itemProxy.setPortabilityFilters(m_showPortable, m_showPersonal, m_showMachineSpecific);
    m_stackProxy.setPortabilityFilters(m_showPortable, m_showPersonal, m_showMachineSpecific);
    loadSortPreferences();
    applySortConfig();
    rebuildActiveView();
    emit sortStateChanged();
    emit filterStateChanged();
}

void Backend::refreshLiveScan() { m_scanner.startScan(); }

void Backend::exportManifestDialog() {
    m_pendingExport = PendingExport::ManifestJson;
    m_picker->saveFile(tr("Export Omarchy Manifest"), QStringLiteral("omarchy-customization-manifest.json"),
                       tr("Omarchy Manifest (*.json)"), {QStringLiteral("*.json")}, m_paths.homeDir);
}

void Backend::exportManifestWithOptionsDialog(bool includePersonal, bool includeMachineSpecific, bool embedPayloads) {
    m_pendingExport = PendingExport::ManifestJsonWithOptions;
    m_pendingExportOpts.includePersonal = includePersonal;
    m_pendingExportOpts.includeMachineSpecific = includeMachineSpecific;
    m_pendingExportOpts.embedPayloads = embedPayloads;
    m_picker->saveFile(tr("Export Omarchy Manifest"), QStringLiteral("omarchy-customization-manifest.json"),
                       tr("Omarchy Manifest (*.json)"), {QStringLiteral("*.json")}, m_paths.homeDir);
}

void Backend::exportBundleDialog(bool includePersonal, bool includeMachineSpecific) {
    m_pendingExport = PendingExport::BundleArchive;
    m_pendingExportOpts.includePersonal = includePersonal;
    m_pendingExportOpts.includeMachineSpecific = includeMachineSpecific;
    m_pendingExportOpts.embedPayloads = false;
    m_picker->saveFile(tr("Export Omarchy Manifest"), QStringLiteral("omarchy-bundle.omakit-bundle.tar.zst"),
                       QStringLiteral("Omakit Portable Bundle (*.tar.zst)"), {QStringLiteral("*.tar.zst")},
                       m_paths.homeDir);
}

QVariantMap Backend::exportReadinessSummary(bool includePersonal, bool includeMachineSpecific,
                                            bool embedPayloads) const {
    omakit::BundleManager::ExportOptions opts;
    opts.includePersonal = includePersonal;
    opts.includeMachineSpecific = includeMachineSpecific;
    opts.embedPayloads = embedPayloads;
    const auto r = omakit::BundleManager::computeExportReadiness(m_activeDoc, m_paths, opts);
    return {
        {"totalExported", r.totalExported},
        {"autoRecreatableCount", r.autoRecreatableCount},
        {"portableCount", r.portableCount},
        {"personalCount", r.personalCount},
        {"machineSpecificCount", r.machineSpecificCount},
        {"manualOnlyCount", r.manualOnlyCount},
        {"payloadItemCount", r.payloadItemCount},
        {"redactedSecretCount", r.redactedSecretCount},
        {"estimatedJsonBytes", r.estimatedJsonBytes},
        {"estimatedBundleBytes", r.estimatedBundleBytes},
        {"warnings", r.warnings},
    };
}

bool Backend::exportManifestWithOptions(const QString &path, bool includePersonal, bool includeMachineSpecific,
                                        bool embedPayloads) {
    if (path.isEmpty())
        return false;
    omakit::BundleManager::ExportOptions opts;
    opts.includePersonal = includePersonal;
    opts.includeMachineSpecific = includeMachineSpecific;
    opts.embedPayloads = embedPayloads;
    const omakit::ManifestDocument prepared = omakit::BundleManager::prepareExportDocument(m_activeDoc, m_paths, opts);
    const auto res = omakit::ManifestStore::saveToFile(prepared, path);
    if (res.ok) {
        setNoticeBanner(tr("Saved manifest to %1").arg(m_paths.tildePath(path)));
        return true;
    }
    setErrorBanner(res.error);
    return false;
}

bool Backend::exportBundle(const QString &path, bool includePersonal, bool includeMachineSpecific) {
    if (path.isEmpty())
        return false;
    omakit::BundleManager::ExportOptions opts;
    opts.includePersonal = includePersonal;
    opts.includeMachineSpecific = includeMachineSpecific;
    opts.embedPayloads = false;
    const auto res = omakit::BundleManager::exportBundle(m_activeDoc, path, m_paths, opts);
    if (res.ok) {
        setNoticeBanner(QStringLiteral("Saved portable bundle to %1 (%2 item(s), %3 payload file(s))")
                            .arg(m_paths.tildePath(path))
                            .arg(res.itemCount)
                            .arg(res.payloadFileCount));
        return true;
    }
    setErrorBanner(res.error);
    return false;
}

bool Backend::absorbItemToManifest(const QString &itemId) {
    if (!m_importedMode) {
        setErrorBanner(QStringLiteral("Open an imported manifest or bundle before updating it from this machine."));
        return false;
    }
    QString err;
    if (!omakit::BundleManager::absorbItemFromLive(m_importedDoc, itemId, m_liveSnapshot, m_paths, &err)) {
        setErrorBanner(err);
        return false;
    }
    m_manifestDirty = true;
    rebuildActiveView();
    setNoticeBanner(QStringLiteral("Updated '%1' in open manifest from this machine (unsaved).").arg(itemId));
    return true;
}

int Backend::absorbAllDriftedToManifest() {
    if (!m_importedMode) {
        setErrorBanner(QStringLiteral("Open an imported manifest or bundle before updating it from this machine."));
        return 0;
    }
    const auto res = omakit::BundleManager::absorbAllDriftedFromLive(m_importedDoc, m_liveSnapshot, m_paths);
    if (!res.error.isEmpty()) {
        setErrorBanner(res.error);
        return 0;
    }
    if (res.absorbedCount > 0) {
        m_manifestDirty = true;
        rebuildActiveView();
        setNoticeBanner(QStringLiteral("Updated %1 drifted item(s) in open manifest from this machine (unsaved).")
                            .arg(res.absorbedCount));
    } else {
        setNoticeBanner(QStringLiteral("Open manifest already matches this machine for all comparable items."));
    }
    return res.absorbedCount;
}

bool Backend::saveOpenManifest(const QString &targetPath) {
    if (!m_importedMode) {
        setErrorBanner(QStringLiteral("No open manifest to save."));
        return false;
    }
    const QString savePath = targetPath.isEmpty() ? m_importedManifestPath : targetPath;
    if (savePath.isEmpty()) {
        setErrorBanner(QStringLiteral("No target path specified for saving manifest."));
        return false;
    }

    if (omakit::BundleManager::isBundlePath(savePath)) {
        omakit::BundleManager::ExportOptions allOpts;
        allOpts.includePersonal = true;
        allOpts.includeMachineSpecific = true;
        allOpts.embedPayloads = false;
        const auto res = omakit::BundleManager::exportBundle(m_importedDoc, savePath, m_paths, allOpts);
        if (!res.ok) {
            setErrorBanner(res.error);
            return false;
        }
    } else {
        const auto res = omakit::ManifestStore::saveToFile(m_importedDoc, savePath);
        if (!res.ok) {
            setErrorBanner(res.error);
            return false;
        }
    }

    m_manifestDirty = false;
    m_importedManifestPath = savePath;
    emit stateChanged();
    setNoticeBanner(tr("Saved manifest to %1").arg(m_paths.tildePath(savePath)));
    return true;
}

QString Backend::manualChecklistMarkdown() const {
    QList<omakit::CustomizationItem> manualItems;
    for (const auto &it : m_activeDoc.items) {
        if (it.ignored)
            continue;
        if (it.liveStatus == omakit::LiveStatus::ManualOnly
            || ((it.liveStatus == omakit::LiveStatus::NotInstalled || it.liveStatus == omakit::LiveStatus::Differs)
                && !it.reinstall.supported)) {
            manualItems.append(it);
        }
    }
    return omakit::ManifestStore::renderManualChecklistMarkdown(
        m_activeDoc, manualItems.isEmpty() ? m_activeDoc.items : manualItems, m_activeDoc.stacks);
}

bool Backend::exportManualChecklist(const QString &path) {
    if (path.isEmpty())
        return false;
    const QString md = manualChecklistMarkdown();
    const auto res = omakit::ManifestStore::saveTextAtomically(md, path);
    if (res.ok) {
        setNoticeBanner(tr("Saved checklist to %1").arg(m_paths.tildePath(path)));
        return true;
    }
    setErrorBanner(res.error);
    return false;
}

void Backend::exportManualChecklistDialog() {
    m_pendingExport = PendingExport::ManualChecklist;
    m_picker->saveFile(tr("Export Manual Checklist"), QStringLiteral("omakit-manual-checklist.md"),
                       tr("Markdown (*.md)"), {QStringLiteral("*.md")}, m_paths.homeDir);
}

void Backend::resetFilters() {
    m_searchText.clear();
    m_showPortable = true;
    m_showPersonal = !m_importedMode;
    m_showMachineSpecific = !m_importedMode;
    m_showInactive = false;
    m_showIgnored = false;
    m_categoryFilter.clear();
    m_statusFilter.clear();
    m_itemProxy.setSearchText({});
    m_itemProxy.setPortabilityFilters(m_showPortable, m_showPersonal, m_showMachineSpecific);
    m_itemProxy.setShowInactive(false);
    m_itemProxy.setShowIgnored(false);
    m_itemProxy.setCategoryFilter({});
    m_itemProxy.setStatusFilter({});
    m_stackProxy.setSearchText({});
    m_stackProxy.setPortabilityFilters(m_showPortable, m_showPersonal, m_showMachineSpecific);
    m_stackProxy.setStatusFilter({});
    emit filterStateChanged();
}

void Backend::openUrl(const QString &url) {
    if (!url.isEmpty())
        QDesktopServices::openUrl(QUrl(url));
}

void Backend::openPathInEditor(const QString &path) {
    const QString expanded = m_paths.expandHome(path);
    if (expanded.isEmpty())
        return;
    const QString launcher = m_paths.omarchyBinDir + QStringLiteral("/omarchy-launch-editor");
    if (!QFileInfo::exists(launcher) || !QProcess::startDetached(launcher, {expanded}))
        QDesktopServices::openUrl(QUrl::fromLocalFile(expanded));
}

void Backend::revealPath(const QString &path) {
    const QString expanded = m_paths.expandHome(path);
    if (expanded.isEmpty())
        return;
    const QFileInfo info(expanded);
    const QString dir = info.isDir() ? info.absoluteFilePath() : info.absolutePath();
    if (QFileInfo::exists(dir))
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void Backend::copyToClipboard(const QString &text) {
    if (auto *cb = QGuiApplication::clipboard())
        cb->setText(text);
}

void Backend::restoreBackup(const QString &backupId) {
    QString itemId;
    QString itemName;
    for (const auto &v : m_recentBackups) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("backupId")).toString() == backupId) {
            itemId = m.value(QStringLiteral("itemId")).toString();
            itemName = m.value(QStringLiteral("itemName")).toString();
            break;
        }
    }

    const QDateTime start = QDateTime::currentDateTimeUtc();
    const auto res = m_backupManager.restoreBackup(backupId);
    omakit::ActionHistoryEntry entry;
    entry.timestamp = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    entry.itemId = itemId;
    entry.itemName = itemName.isEmpty() ? backupId : itemName;
    entry.action = QStringLiteral("restore");
    entry.success = res.ok;
    entry.exitCode = res.ok ? 0 : 1;
    entry.backupId = backupId;
    entry.durationMs = start.msecsTo(QDateTime::currentDateTimeUtc());
    entry.errorText = res.error;
    m_stateStore.appendHistory(entry);
    refreshActionHistory();

    if (res.ok) {
        setNoticeBanner(tr("Restored backup %1").arg(backupId));
        refreshBackups();
        refreshLiveScan();
    } else {
        setErrorBanner(res.error);
    }
}

QVariantMap Backend::previewBackupDiff(const QString &backupId) const {
    const auto preview = m_backupManager.previewRestoreDiff(backupId);
    QVariantList entries;
    entries.reserve(preview.entries.size());
    for (const auto &e : preview.entries) {
        entries.append(QVariantMap{
            {"path", e.path},
            {"displayPath", e.displayPath},
            {"status", e.status},
            {"addedLines", e.addedLines},
            {"removedLines", e.removedLines},
            {"unifiedDiff", e.unifiedDiff},
        });
    }
    return {
        {"ok", preview.ok},
        {"backupId", preview.backupId},
        {"error", preview.error},
        {"totalAdded", preview.totalAdded},
        {"totalRemoved", preview.totalRemoved},
        {"entries", entries},
    };
}

bool Backend::deleteBackup(const QString &backupId) {
    QString err;
    if (!m_backupManager.deleteBackup(backupId, &err)) {
        setErrorBanner(err);
        return false;
    }
    refreshBackups();
    rebuildSelectedDetail();
    return true;
}

QVariantMap Backend::pruneBackups(int keepCount, int keepDays) {
    const auto res = m_backupManager.pruneBackups(keepCount, keepDays);
    refreshBackups();
    rebuildSelectedDetail();
    return {
        {"removedCount", res.removedCount},
        {"freedBytes", res.freedBytes},
        {"removedIds", res.removedIds},
    };
}

void Backend::refreshBackups() {
    m_recentBackups.clear();
    qint64 totalBytes = 0;
    for (const auto &rec : m_backupManager.listBackups(100)) {
        totalBytes += rec.sizeBytes;
        m_recentBackups.append(QVariantMap{
            {"backupId", rec.backupId},
            {"itemId", rec.itemId},
            {"itemName", rec.itemName},
            {"createdAt", rec.createdAt},
            {"backupDir", rec.backupDir},
            {"paths", rec.originalPaths},
            {"sizeBytes", rec.sizeBytes},
        });
    }
    m_backupsTotalBytes = totalBytes;
    emit backupsChanged();
}

void Backend::clearActionHistory() {
    QString err;
    if (!m_stateStore.clearHistory(&err)) {
        setErrorBanner(err);
        return;
    }
    refreshActionHistory();
    rebuildActiveView();
}

void Backend::refreshActionHistory() {
    m_actionHistory.clear();
    for (const auto &e : m_stateStore.loadHistory(200)) {
        m_actionHistory.append(QVariantMap{
            {"timestamp", e.timestamp},
            {"itemId", e.itemId},
            {"itemName", e.itemName},
            {"action", e.action},
            {"success", e.success},
            {"exitCode", e.exitCode},
            {"backupId", e.backupId},
            {"beforeStatus", e.beforeStatus},
            {"afterStatus", e.afterStatus},
            {"durationMs", e.durationMs},
            {"errorText", e.errorText},
        });
    }
    emit historyChanged();
}

void Backend::setItemNote(const QString &id, const QString &note) {
    if (id.isEmpty())
        return;
    auto ov = m_overrides.value(id);
    ov.note = note.trimmed();
    if (ov.isEmpty())
        m_overrides.remove(id);
    else
        m_overrides.insert(id, ov);
    QString err;
    if (!m_stateStore.saveOverrides(m_overrides, &err))
        setErrorBanner(err);
    rebuildActiveView();
}

void Backend::setItemPortabilityOverride(const QString &id, const QString &tier) {
    if (id.isEmpty())
        return;
    const QString norm = tier.trimmed().toLower();
    if (!norm.isEmpty() && norm != QLatin1String("portable") && norm != QLatin1String("personal")
        && norm != QLatin1String("machine-specific")) {
        return;
    }
    auto ov = m_overrides.value(id);
    ov.portability = norm;
    if (ov.isEmpty())
        m_overrides.remove(id);
    else
        m_overrides.insert(id, ov);
    QString err;
    if (!m_stateStore.saveOverrides(m_overrides, &err))
        setErrorBanner(err);
    rebuildActiveView();
}

void Backend::setItemIgnored(const QString &id, bool ignored) {
    if (id.isEmpty())
        return;
    auto ov = m_overrides.value(id);
    ov.ignored = ignored;
    if (ov.isEmpty())
        m_overrides.remove(id);
    else
        m_overrides.insert(id, ov);
    QString err;
    if (!m_stateStore.saveOverrides(m_overrides, &err))
        setErrorBanner(err);
    rebuildActiveView();
}

void Backend::setWindowWidth(int w) {
    const int clamped = qBound(760, w, 4096);
    if (m_windowWidth == clamped)
        return;
    m_windowWidth = clamped;
    saveLayoutPreferences();
    emit layoutChanged();
}

void Backend::setWindowHeight(int h) {
    const int clamped = qBound(520, h, 2400);
    if (m_windowHeight == clamped)
        return;
    m_windowHeight = clamped;
    saveLayoutPreferences();
    emit layoutChanged();
}

void Backend::setSidebarWidth(int w) {
    const int clamped = qBound(260, w, 640);
    if (m_sidebarWidth == clamped)
        return;
    m_sidebarWidth = clamped;
    saveLayoutPreferences();
    emit layoutChanged();
}

void Backend::setQueueDrawerHeight(int h) {
    const int clamped = qBound(140, h, 600);
    if (m_queueDrawerHeight == clamped)
        return;
    m_queueDrawerHeight = clamped;
    saveLayoutPreferences();
    emit layoutChanged();
}

void Backend::dismissErrorBanner() {
    if (m_errorBanner.isEmpty())
        return;
    m_errorBanner.clear();
    emit bannerChanged();
}

void Backend::dismissNoticeBanner() {
    if (m_noticeBanner.isEmpty())
        return;
    m_noticeBanner.clear();
    emit bannerChanged();
}

void Backend::loadSnapshotForTesting(const omakit::ScanSnapshot &snapshot) {
    m_liveSnapshot = snapshot;
    m_cascadeCache.clear();
    m_cascadeInFlight.clear();
    ++m_cascadeGen;
    m_hasData = true;
    rebuildActiveView();
}

void Backend::rebuildActiveView() {
    const omakit::ManifestDocument &sourceDoc = m_importedMode ? m_importedDoc : m_liveSnapshot.manifest;
    const bool liveSnapshotPopulated = !m_liveSnapshot.installedPackages.isEmpty() || !m_liveSnapshot.defaults.isEmpty()
                                       || !m_liveSnapshot.omarchyChannel.isEmpty()
                                       || !m_liveSnapshot.installedPlugins.isEmpty()
                                       || !m_liveSnapshot.installedThemes.isEmpty();

    // Before the first real background scan completes, avoid reconciling cached
    // This Box data against an empty ScanSnapshot (which would falsely flag
    // installed items as Missing / Local: unknown).
    if (!m_importedMode && !liveSnapshotPopulated) {
        m_activeDoc = sourceDoc;
        QHash<QString, omakit::CustomizationItem> byId;
        for (auto &it : m_activeDoc.items) {
            if (it.liveStatus == omakit::LiveStatus::Unknown) {
                if (it.manifestStatus == QLatin1String("removed_from_stock"))
                    it.liveStatus = omakit::LiveStatus::RemovedFromStock;
                else if (it.checkInstalled.type == QLatin1String("manual")
                         || (!it.reinstall.supported && !it.uninstall.supported))
                    it.liveStatus = omakit::LiveStatus::ManualOnly;
                else
                    it.liveStatus = omakit::LiveStatus::Installed;
            }
            byId.insert(it.id, it);
        }
        for (auto &st : m_activeDoc.stacks) {
            st.totalMemberCount = st.memberIds.size();
            int installed = 0;
            for (const QString &mid : st.memberIds) {
                const auto it = byId.constFind(mid);
                if (it != byId.constEnd() && it->liveStatus == omakit::LiveStatus::Installed)
                    ++installed;
            }
            st.installedMemberCount = installed;
            if (st.liveStatus == omakit::LiveStatus::Unknown) {
                st.liveStatus = (st.totalMemberCount > 0 && installed == st.totalMemberCount)
                                    ? omakit::LiveStatus::Installed
                                    : (installed > 0 ? omakit::LiveStatus::Differs : omakit::LiveStatus::Installed);
            }
        }
    } else if (m_importedMode && !liveSnapshotPopulated) {
        // Imported manifest opened while initial live scan is still running:
        // preserve items as-is until scanFinished triggers full live reconciliation.
        m_activeDoc = sourceDoc;
    } else {
        m_activeDoc = omakit::LiveReconciler::reconcile(sourceDoc, m_liveSnapshot, m_paths, !m_importedMode);
    }

    // Apply user curation overrides (notes, portability, ignore) & action ledger enrichment.
    omakit::StateStore::applyOverrides(m_activeDoc, m_overrides);
    omakit::StateStore::enrichWithHistory(m_activeDoc, m_stateStore.latestHistoryByItemId());
    for (auto &it : m_activeDoc.items) {
        if (it.plainSummary.isEmpty())
            it.plainSummary = omakit::LiveReconciler::buildPlainSummary(it, !m_importedMode);
    }

    m_itemModel.setItems(m_activeDoc.items);
    m_stackModel.setStacks(m_activeDoc.stacks);
    rebuildCountsAndCategories();
    syncQueueSelectionStates();

    // Ensure selection stays valid after a re-scan or source switch.
    const bool validSelection = m_selectedIsStack ? (m_stackModel.findById(m_selectedId) != nullptr)
                                                  : (m_itemModel.findById(m_selectedId) != nullptr);
    if (!validSelection) {
        if (m_stacksScope && m_stackProxy.rowCount() > 0) {
            m_selectedId = m_stackProxy.idAt(0);
            m_selectedIsStack = true;
        } else if (m_itemProxy.rowCount() > 0) {
            m_selectedId = m_itemProxy.idAt(0);
            m_selectedIsStack = false;
        } else if (!m_activeDoc.items.isEmpty()) {
            m_selectedId = m_activeDoc.items.constFirst().id;
            m_selectedIsStack = false;
        } else if (!m_activeDoc.stacks.isEmpty()) {
            m_selectedId = m_activeDoc.stacks.constFirst().id;
            m_selectedIsStack = true;
        } else {
            m_selectedId.clear();
            m_selectedIsStack = false;
        }
    }

    rebuildSelectedDetail();
    if (m_walkthroughActive)
        rebuildWalkthroughEntries();
    emit stateChanged();
    emit filterStateChanged();
}

void Backend::rebuildCountsAndCategories() {
    m_portableCount = m_personalCount = m_machineSpecificCount = 0;
    m_missingCount = m_installedCount = m_differsCount = m_removedStockCount = m_manualCount = 0;
    m_ignoredCount = 0;
    int changedToday = 0;
    int changedThisWeek = 0;
    int changedThisMonth = 0;
    int unrecorded = 0;
    int highRisk = 0;
    int totalPortable = 0;
    int matchedPortable = 0;
    int missingPortable = 0;
    int differsPortable = 0;
    int manualRemaining = 0;
    QDateTime mostRecentDt;
    QString mostRecentName;
    const QDateTime nowUtc = QDateTime::currentDateTimeUtc();

    QHash<QString, int> catCounts;
    for (const auto &it : m_activeDoc.items) {
        switch (it.portability) {
        case omakit::Portability::Portable: ++m_portableCount; break;
        case omakit::Portability::Personal: ++m_personalCount; break;
        case omakit::Portability::MachineSpecific: ++m_machineSpecificCount; break;
        }
        switch (it.liveStatus) {
        case omakit::LiveStatus::NotInstalled: ++m_missingCount; break;
        case omakit::LiveStatus::Installed: ++m_installedCount; break;
        case omakit::LiveStatus::Differs: ++m_differsCount; break;
        case omakit::LiveStatus::RemovedFromStock: ++m_removedStockCount; break;
        case omakit::LiveStatus::ManualOnly: ++m_manualCount; break;
        case omakit::LiveStatus::Unknown: break;
        }
        catCounts[it.category] += 1;
        if (it.ignored)
            ++m_ignoredCount;
        if (omakit::hasHighRiskWarning(it))
            ++highRisk;

        if (!it.ignored && it.portability == omakit::Portability::Portable) {
            ++totalPortable;
            const bool isMatched =
                (it.liveStatus == omakit::LiveStatus::Installed)
                || (it.category == QLatin1String("packages") && it.subcategory == QLatin1String("removed-stock")
                    && it.liveStatus == omakit::LiveStatus::RemovedFromStock);
            if (isMatched) {
                ++matchedPortable;
            } else {
                if (it.liveStatus == omakit::LiveStatus::NotInstalled)
                    ++missingPortable;
                else if (it.liveStatus == omakit::LiveStatus::Differs)
                    ++differsPortable;
                if (it.liveStatus == omakit::LiveStatus::ManualOnly || !it.reinstall.supported)
                    ++manualRemaining;
            }
        }

        const QDateTime &ts = m_importedMode && !it.machineModifiedAt.isValid() ? it.manifestUpdatedAt
                                                                                : it.machineModifiedAt;
        const QString bucket = omakit::timeBucketKey(ts, nowUtc);
        if (bucket == QLatin1String("today")) {
            ++changedToday;
            ++changedThisWeek;
            ++changedThisMonth;
        } else if (bucket == QLatin1String("yesterday") || bucket == QLatin1String("this_week")) {
            ++changedThisWeek;
            ++changedThisMonth;
        } else if (bucket == QLatin1String("this_month")) {
            ++changedThisMonth;
        } else if (bucket == QLatin1String("unrecorded")) {
            ++unrecorded;
        }
        if (ts.isValid() && (!mostRecentDt.isValid() || ts > mostRecentDt)) {
            mostRecentDt = ts;
            mostRecentName = it.name;
        }
    }

    m_categoryOptions.clear();
    m_categoryOptions.append(QVariantMap{{"id", QString()}, {"count", m_activeDoc.items.size()}});
    QStringList cats = catCounts.keys();
    cats.sort();
    QVariantMap byCategoryMap;
    for (const QString &cat : cats) {
        const int c = catCounts.value(cat);
        m_categoryOptions.append(QVariantMap{{"id", cat}, {"count", c}});
        byCategoryMap.insert(cat, c);
    }

    const int remainingPortable = std::max(0, totalPortable - matchedPortable);
    const int percentComplete = totalPortable > 0 ? qRound((matchedPortable * 100.0) / totalPortable) : 100;
    m_paritySummary = {
        {"totalPortable", totalPortable},
        {"matchedPortable", matchedPortable},
        {"remainingPortable", remainingPortable},
        {"missingPortable", missingPortable},
        {"differsPortable", differsPortable},
        {"manualRemaining", manualRemaining},
        {"percentComplete", percentComplete},
    };

    m_overviewSummary = {
        {"totalCount", m_activeDoc.items.size()},
        {"stackCount", m_activeDoc.stacks.size()},
        {"importedMode", m_importedMode},
        {"sourceHost", sourceHost()},
        {"omarchyVersion", omarchyVersion()},
        {"omarchyChannel", omarchyChannel()},
        {"generatedAt", sourceTimestamp()},
        {"changedTodayCount", changedToday},
        {"changedThisWeekCount", changedThisWeek},
        {"changedThisMonthCount", changedThisMonth},
        {"unrecordedCount", unrecorded},
        {"mostRecentChangeAt", omakit::formatIsoTimestamp(mostRecentDt)},
        {"mostRecentItemName", mostRecentName},
        {"portableCount", m_portableCount},
        {"personalCount", m_personalCount},
        {"machineSpecificCount", m_machineSpecificCount},
        {"missingCount", m_missingCount},
        {"installedCount", m_installedCount},
        {"differsCount", m_differsCount},
        {"removedStockCount", m_removedStockCount},
        {"manualCount", m_manualCount},
        {"ignoredCount", m_ignoredCount},
        {"highRiskCount", highRisk},
        {"byCategory", byCategoryMap},
    };
}

void Backend::rebuildSelectedDetail() {
    if (m_selectedIsStack) {
        if (const auto *st = m_stackModel.findById(m_selectedId))
            m_selectedDetail = buildStackDetailMap(*st);
        else
            m_selectedDetail.clear();
    } else {
        if (const auto *it = m_itemModel.findById(m_selectedId))
            m_selectedDetail = buildItemDetailMap(*it);
        else
            m_selectedDetail.clear();
    }
    emit selectionChanged();
}

void Backend::rebuildWalkthroughEntries() {
    QList<omakit::WalkthroughEntry> entries;

    // 1. Composite stacks first so multi-part setups are decided as units.
    QList<omakit::CompositeStack> orderedStacks = m_activeDoc.stacks;
    if (m_walkthroughOrderMode == QLatin1String("active_sort"))
        omakit::sortStacks(orderedStacks, m_sortMode, m_sortDescending);

    for (const auto &st : orderedStacks) {
        if (!matchesPortabilityFilter(st.portability, m_showPortable, m_showPersonal, m_showMachineSpecific))
            continue;
        if (m_walkthroughSkipMatching && stackMatchesTargetInMode(st, m_importedMode))
            continue;
        omakit::WalkthroughEntry e;
        e.id = st.id;
        e.isStack = true;
        e.name = st.name;
        e.subtitle = st.totalMemberCount > 0
                         ? QStringLiteral("stack · %1/%2").arg(st.installedMemberCount).arg(st.totalMemberCount)
                         : QStringLiteral("stack");
        e.category = QStringLiteral("composite_stacks");
        e.portability = st.portability;
        e.liveStatus = st.liveStatus;
        e.manualOnly = st.reinstallCommands.isEmpty() && st.memberIds.isEmpty();
        e.memberIds = st.memberIds;
        if (m_queue.containsTargetId(st.id))
            e.decision = QStringLiteral("queued");
        entries.append(e);
    }

    // 2. Remaining items ordered by dependency rank (default) or active sort mode.
    QList<omakit::CustomizationItem> sortedItems = m_activeDoc.items;
    if (m_walkthroughOrderMode == QLatin1String("active_sort")) {
        omakit::sortItems(sortedItems, m_sortMode, m_sortDescending);
    } else {
        QCollator collator;
        collator.setCaseSensitivity(Qt::CaseInsensitive);
        collator.setNumericMode(true);
        std::stable_sort(sortedItems.begin(), sortedItems.end(),
                         [&](const omakit::CustomizationItem &a, const omakit::CustomizationItem &b) {
                             const int ra = walkthroughDependencyRank(a);
                             const int rb = walkthroughDependencyRank(b);
                             if (ra != rb)
                                 return ra < rb;
                             return collator.compare(a.name, b.name) < 0;
                         });
    }

    for (const auto &it : sortedItems) {
        if (!matchesPortabilityFilter(it.portability, m_showPortable, m_showPersonal, m_showMachineSpecific))
            continue;
        if (!m_showInactive && !it.active)
            continue;
        if (!m_showIgnored && it.ignored)
            continue;
        if (m_walkthroughSkipMatching && itemMatchesTargetInMode(it, m_importedMode))
            continue;

        omakit::WalkthroughEntry e;
        e.id = it.id;
        e.isStack = false;
        e.name = it.name;
        e.subtitle = omakit::ItemListModel::formatSubtitle(it);
        e.category = it.category;
        e.portability = it.portability;
        e.liveStatus = it.liveStatus;
        e.manualOnly = defaultActionForItem(it) == omakit::ActionKind::Manual;
        if (m_queue.containsTargetId(it.id))
            e.decision = QStringLiteral("queued");
        entries.append(e);
    }

    m_walkthroughModel.setEntries(entries);
    m_walkthroughQueuedCount = m_walkthroughSkippedCount = m_walkthroughManualCount = 0;
    for (const auto &e : entries) {
        if (e.decision == QLatin1String("queued"))
            ++m_walkthroughQueuedCount;
        else if (e.decision == QLatin1String("skipped"))
            ++m_walkthroughSkippedCount;
        if (e.manualOnly)
            ++m_walkthroughManualCount;
    }

    advanceWalkthroughToNextPending(0);
}

void Backend::advanceWalkthroughToNextPending(int fromIndex) {
    const auto &entries = m_walkthroughModel.entries();
    m_walkthroughQueuedCount = m_walkthroughSkippedCount = m_walkthroughManualCount = 0;
    QHash<QString, QString> itemDecisions;
    QHash<QString, QString> stackDecisions;
    for (const auto &e : entries) {
        if (e.decision == QLatin1String("queued"))
            ++m_walkthroughQueuedCount;
        else if (e.decision == QLatin1String("skipped"))
            ++m_walkthroughSkippedCount;
        if (e.manualOnly)
            ++m_walkthroughManualCount;
        if (e.isStack)
            stackDecisions.insert(e.id, e.decision);
        else
            itemDecisions.insert(e.id, e.decision);
    }
    m_itemModel.setWalkthroughDecisions(itemDecisions);
    m_stackModel.setWalkthroughDecisions(stackDecisions);

    for (int i = fromIndex; i < entries.size(); ++i) {
        if (entries.at(i).decision == QLatin1String("pending")) {
            m_walkthroughIndex = i;
            m_walkthroughCompleted = false;
            const auto &cur = entries.at(i);
            if (cur.isStack) {
                if (const auto *st = m_stackModel.findById(cur.id))
                    m_walkthroughCurrent = buildStackDetailMap(*st);
            } else {
                if (const auto *it = m_itemModel.findById(cur.id))
                    m_walkthroughCurrent = buildItemDetailMap(*it);
            }
            emit walkthroughChanged();
            return;
        }
    }

    m_walkthroughCompleted = true;
    m_walkthroughCurrent.clear();
    emit walkthroughChanged();
}

void Backend::syncQueueSelectionStates() {
    QSet<QString> ids;
    for (const auto &job : m_queue.jobs()) {
        if (job.status == omakit::JobStatus::Queued || job.status == omakit::JobStatus::Running) {
            if (!job.step.itemId.isEmpty())
                ids.insert(job.step.itemId);
            for (const QString &affected : job.step.affectedItemIds)
                ids.insert(affected);
        }
    }
    m_itemModel.setCheckedIds(ids);
    m_stackModel.setCheckedIds(ids);
}

QString Backend::preferencesFilePath() const {
    return m_paths.preferencesPath();
}

void Backend::loadLayoutPreferences() {
    const QSettings prefs(preferencesFilePath(), QSettings::IniFormat);
    m_windowWidth = qBound(760, prefs.value(QStringLiteral("layout/windowWidth"), 1200).toInt(), 4096);
    m_windowHeight = qBound(520, prefs.value(QStringLiteral("layout/windowHeight"), 780).toInt(), 2400);
    m_sidebarWidth = qBound(260, prefs.value(QStringLiteral("layout/sidebarWidth"), 360).toInt(), 640);
    m_queueDrawerHeight = qBound(140, prefs.value(QStringLiteral("layout/queueDrawerHeight"), 240).toInt(), 600);
}

void Backend::saveLayoutPreferences() const {
    const QString path = preferencesFilePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSettings prefs(path, QSettings::IniFormat);
    prefs.setValue(QStringLiteral("layout/windowWidth"), m_windowWidth);
    prefs.setValue(QStringLiteral("layout/windowHeight"), m_windowHeight);
    prefs.setValue(QStringLiteral("layout/sidebarWidth"), m_sidebarWidth);
    prefs.setValue(QStringLiteral("layout/queueDrawerHeight"), m_queueDrawerHeight);
    prefs.sync();
}

void Backend::recordJobHistory(const QString &jobId, omakit::JobStatus status) {
    if (status != omakit::JobStatus::Succeeded && status != omakit::JobStatus::Failed)
        return;
    for (const auto &job : m_queue.jobs()) {
        if (job.jobId != jobId)
            continue;
        if (job.step.manual)
            return;
        omakit::ActionHistoryEntry e;
        e.timestamp = job.finishedAt.isValid() ? job.finishedAt.toUTC().toString(Qt::ISODateWithMs)
                                               : QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        e.itemId = job.step.itemId;
        e.itemName = job.step.label;
        e.action = omakit::actionKindToString(job.step.action);
        e.success = (status == omakit::JobStatus::Succeeded);
        e.exitCode = job.exitCode;
        e.backupId = job.backupId;
        e.beforeStatus = m_jobBeforeStatus.take(jobId);
        e.afterStatus = e.success ? QStringLiteral("applied") : QStringLiteral("failed");
        if (job.startedAt.isValid() && job.finishedAt.isValid())
            e.durationMs = job.startedAt.msecsTo(job.finishedAt);
        e.errorText = job.errorText;
        m_stateStore.appendHistory(e);
        refreshActionHistory();
        return;
    }
}

QVariantList Backend::backupsForItem(const QString &itemId) const {
    QVariantList out;
    if (itemId.isEmpty())
        return out;
    for (const auto &v : m_recentBackups) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("itemId")).toString() == itemId)
            out.append(m);
    }
    return out;
}

void Backend::loadSortPreferences() {
    const QSettings prefs(preferencesFilePath(), QSettings::IniFormat);
    const QString group = m_importedMode ? QStringLiteral("imported") : QStringLiteral("thisBox");
    const omakit::SortMode defaultMode = m_importedMode ? omakit::SortMode::Status : omakit::SortMode::MachineModified;
    const bool defaultDesc = omakit::sortModeDefaultDescending(defaultMode);

    const QString rawMode = prefs.value(group + QStringLiteral("/sortMode"), omakit::sortModeToString(defaultMode)).toString();
    m_sortMode = omakit::sortModeFromString(rawMode, defaultMode);
    m_sortDescending = prefs.value(group + QStringLiteral("/sortDescending"), defaultDesc).toBool();
    m_groupingEnabled = prefs.value(group + QStringLiteral("/groupingEnabled"), true).toBool();

    const QString wtMode = prefs.value(QStringLiteral("walkthrough/orderMode"), QStringLiteral("dependency")).toString();
    m_walkthroughOrderMode = (wtMode == QLatin1String("active_sort")) ? QStringLiteral("active_sort")
                                                                      : QStringLiteral("dependency");
}

void Backend::saveSortPreferences() const {
    const QString path = preferencesFilePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSettings prefs(path, QSettings::IniFormat);
    const QString group = m_importedMode ? QStringLiteral("imported") : QStringLiteral("thisBox");
    prefs.setValue(group + QStringLiteral("/sortMode"), omakit::sortModeToString(m_sortMode));
    prefs.setValue(group + QStringLiteral("/sortDescending"), m_sortDescending);
    prefs.setValue(group + QStringLiteral("/groupingEnabled"), m_groupingEnabled);
    prefs.setValue(QStringLiteral("walkthrough/orderMode"), m_walkthroughOrderMode);
    prefs.sync();
}

void Backend::applySortConfig() {
    m_itemProxy.setSortConfig(m_sortMode, m_sortDescending, m_groupingEnabled);
    m_stackProxy.setSortConfig(m_sortMode, m_sortDescending, m_groupingEnabled);
}

void Backend::requestAsyncCascadeCheck(const QString &pkgName) const {
    if (pkgName.isEmpty() || m_cascadeCache.contains(pkgName) || m_cascadeInFlight.contains(pkgName))
        return;
    if (!m_liveSnapshot.installedPackages.contains(pkgName))
        return;

    m_cascadeInFlight.insert(pkgName);
    const omakit::SystemPaths paths = m_paths;
    const QSet<QString> stockBase = m_liveSnapshot.stockBasePackages;
    const quint64 gen = m_cascadeGen;
    QPointer<Backend> self(const_cast<Backend *>(this));

    QThread *worker = QThread::create([self, paths, stockBase, pkgName, gen]() {
        const omakit::ActionPlanner planner(paths);
        const auto check = planner.checkPackageRemovalCascade({pkgName}, stockBase);
        if (self) {
            QMetaObject::invokeMethod(
                self,
                [self, pkgName, check, gen]() {
                    if (!self)
                        return;
                    self->m_cascadeInFlight.remove(pkgName);
                    if (self->m_cascadeGen != gen)
                        return;
                    self->m_cascadeCache.insert(pkgName, check);
                    if (!self->m_selectedIsStack && self->m_selectedId == (QStringLiteral("pkg:") + pkgName))
                        self->rebuildSelectedDetail();
                },
                Qt::QueuedConnection);
        }
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
}

QVariantMap Backend::buildItemDetailMap(const omakit::CustomizationItem &item) const {
    QVariantList pathEntries;
    for (const QString &p : item.paths) {
        const QString resolved = m_paths.expandHome(p);
        pathEntries.append(QVariantMap{
            {"path", p},
            {"resolvedPath", resolved},
            {"exists", QFileInfo::exists(resolved)},
        });
    }

    // Resolve planned commands without blocking the GUI thread on pacman -Rs --print.
    QStringList installCmds = item.reinstall.commands;
    bool installElev = item.reinstall.requiresElevation;
    QString installTerminalCmd;
    const auto installPlan = m_planner.planItem(item, omakit::ActionKind::Install, m_liveSnapshot, m_activeDoc, false);
    if (!installPlan.steps.isEmpty()) {
        QStringList planned;
        for (const auto &s : installPlan.steps) {
            if (!s.commandPreview.isEmpty())
                planned << s.commandPreview;
            if (installTerminalCmd.isEmpty() && !s.terminalFallbackCommand.isEmpty())
                installTerminalCmd = s.terminalFallbackCommand;
        }
        if (!planned.isEmpty())
            installCmds = planned;
        installElev = installPlan.elevatedStepCount > 0;
    }

    QStringList uninstallCmds = item.uninstall.commands;
    bool uninstallElev = item.uninstall.requiresElevation;
    auto uninstallPlan = m_planner.planItem(item, omakit::ActionKind::Uninstall, m_liveSnapshot, m_activeDoc, false);

    // Enrich package uninstall preview from async cascade cache (non-blocking!).
    QStringList cascadeRemovals = uninstallPlan.cascadeRemovals;
    bool blockedByStockBase = uninstallPlan.blockedByStockBase;
    if (item.id.startsWith(QLatin1String("pkg:"))) {
        const QString pkg = item.id.mid(4);
        if (m_cascadeCache.contains(pkg)) {
            const auto cc = m_cascadeCache.value(pkg);
            cascadeRemovals = cc.wouldRemove;
            if (!cc.stockBaseHits.isEmpty()) {
                blockedByStockBase = true;
                const QString msg =
                    QStringLiteral("Blocked: removing '%1' would affect protected Omarchy/base package(s): %2.")
                        .arg(pkg, cc.stockBaseHits.join(QStringLiteral(", ")));
                if (!uninstallPlan.warnings.contains(msg))
                    uninstallPlan.warnings.append(msg);
            } else {
                QStringList extras;
                for (const QString &r : cc.wouldRemove)
                    if (r != pkg)
                        extras.append(r);
                if (!extras.isEmpty()) {
                    const QString msg = QStringLiteral("Cascade removal of '%1' will also remove: %2")
                                            .arg(pkg, extras.join(QStringLiteral(", ")));
                    if (!uninstallPlan.warnings.contains(msg))
                        uninstallPlan.warnings.append(msg);
                }
            }
        } else {
            requestAsyncCascadeCheck(pkg);
        }
    }

    if (!uninstallPlan.steps.isEmpty()) {
        QStringList planned;
        for (const auto &s : uninstallPlan.steps)
            if (!s.commandPreview.isEmpty())
                planned << s.commandPreview;
        if (!planned.isEmpty())
            uninstallCmds = planned;
        uninstallElev = uninstallPlan.elevatedStepCount > 0;
    }

    QStringList installWarnings;
    for (const QString &w : item.warnings) {
        if (!isUninstallOnlyWarning(w) && !installWarnings.contains(w))
            installWarnings << w;
    }
    for (const QString &w : installPlan.warnings) {
        if (!isUninstallOnlyWarning(w) && !installWarnings.contains(w))
            installWarnings << w;
    }

    QStringList uninstallWarnings = item.warnings;
    for (const QString &w : uninstallPlan.warnings)
        if (!uninstallWarnings.contains(w))
            uninstallWarnings << w;

    const omakit::ActionKind primary = defaultActionForItem(item);
    const bool primaryIsInstall = (primary == omakit::ActionKind::Install || primary == omakit::ActionKind::RestoreStock);
    const QStringList &mergedWarnings = primaryIsInstall ? installWarnings : uninstallWarnings;

    omakit::ActionPlan primaryPlan = primaryIsInstall ? installPlan : uninstallPlan;
    primaryPlan.cascadeRemovals = cascadeRemovals;
    primaryPlan.blockedByStockBase = blockedByStockBase;
    const auto safety = omakit::LiveReconciler::buildSafetySummary(item, primary, primaryPlan, m_paths);

    QStringList backupPaths = item.backupPaths;
    for (const QString &bp : uninstallPlan.backupPaths)
        if (!backupPaths.contains(bp))
            backupPaths << bp;

    bool queued = m_queue.containsTargetId(item.id);
    QString queuedAction = m_queue.queuedActionForTarget(item.id);
    if (!queued) {
        for (const auto &job : m_queue.jobs()) {
            if ((job.status == omakit::JobStatus::Queued || job.status == omakit::JobStatus::Running)
                && job.step.affectedItemIds.contains(item.id)) {
                queued = true;
                queuedAction = omakit::actionKindToString(job.step.action);
                break;
            }
        }
    }

    return {
        {"id", item.id},
        {"isStack", false},
        {"name", item.name},
        {"description", item.description},
        {"category", item.category},
        {"subcategory", item.subcategory},
        {"portability", omakit::portabilityToString(item.portability)},
        {"liveStatus", omakit::liveStatusToString(item.liveStatus)},
        {"liveDetail", item.liveDetail},
        {"manifestStatus", item.manifestStatus},
        {"active", item.active},
        {"sourceType", item.source.type},
        {"sourceUrl", item.source.url},
        {"sourceRepo", item.source.repo},
        {"sourceCommit", item.source.commit},
        {"sourceVersion", item.source.version},
        {"stockValue", item.source.stock},
        {"currentValue", item.source.current},
        {"installDate", item.details.value(QStringLiteral("install_date")).toString()},
        {"group", item.details.value(QStringLiteral("group")).toString()},
        {"schedule", item.details.value(QStringLiteral("schedule")).toString()},
        {"execStart", item.details.value(QStringLiteral("exec_start")).toString()},
        {"machineCreatedAt", omakit::formatIsoTimestamp(item.machineCreatedAt)},
        {"machineModifiedAt", omakit::formatIsoTimestamp(item.machineModifiedAt)},
        {"machineTimestampSource", item.machineTimestampSource},
        {"manifestAddedAt", omakit::formatIsoTimestamp(item.manifestAddedAt)},
        {"manifestUpdatedAt", omakit::formatIsoTimestamp(item.manifestUpdatedAt)},
        {"upstreamCommitAt", omakit::formatIsoTimestamp(item.upstreamCommitAt)},
        {"driftDirection", item.driftDirection},
        {"hasHighRiskWarning", omakit::hasHighRiskWarning(item) || blockedByStockBase},
        {"cascadeRemovals", cascadeRemovals},
        {"blockedByStockBase", blockedByStockBase},
        {"installSupported", item.reinstall.supported || installPlan.automated},
        {"installMethod", item.reinstall.method},
        {"installRequiresElevation", installElev},
        {"installCommands", installCmds},
        {"installTerminalCommand", installTerminalCmd},
        {"installNotes", item.reinstall.notes},
        {"uninstallSupported", (item.uninstall.supported || uninstallPlan.automated) && !blockedByStockBase},
        {"uninstallMethod", item.uninstall.method},
        {"uninstallRequiresElevation", uninstallElev},
        {"uninstallCommands", uninstallCmds},
        {"uninstallTier1Commands", item.uninstall.tier1Commands},
        {"uninstallNotes", item.uninstall.notes},
        {"primaryAction", omakit::actionKindToString(primary)},
        {"warnings", mergedWarnings},
        {"installWarnings", installWarnings},
        {"uninstallWarnings", uninstallWarnings},
        {"backupPaths", backupPaths},
        {"paths", pathEntries},
        {"localModifications", item.localModifications},
        {"diffStockPath", item.configDiff.stockPath},
        {"diffText", item.configDiff.unifiedDiff},
        {"liveDiffText", item.configDiff.liveUnifiedDiff},
        {"diffAddedLines", item.configDiff.addedLines},
        {"diffRemovedLines", item.configDiff.removedLines},
        {"liveDiffAddedLines", item.configDiff.liveAddedLines},
        {"liveDiffRemovedLines", item.configDiff.liveRemovedLines},
        {"configContent", item.configDiff.content},
        {"plainSummary", item.plainSummary},
        {"safetySummary", safetySummaryToMap(safety)},
        {"userNote", item.userNote},
        {"ignored", item.ignored},
        {"portabilityOverride", item.portabilityOverride},
        {"originalPortability", omakit::portabilityToString(item.originalPortability)},
        {"lastAppliedAt", omakit::formatIsoTimestamp(item.lastAppliedAt)},
        {"lastAppliedAction", item.lastAppliedAction},
        {"lastBackupId", item.lastBackupId},
        {"itemBackups", backupsForItem(item.id)},
        {"hasPayload", !item.payloadFiles.isEmpty() || !item.configDiff.content.isEmpty()},
        {"payloadFileCount", item.payloadFiles.size()},
        {"stackIds", item.stackIds},
        {"members", QVariantList{}},
        {"queued", queued},
        {"queuedAction", queuedAction},
    };
}

QVariantMap Backend::buildStackDetailMap(const omakit::CompositeStack &stack) const {
    QVariantList pathEntries;
    for (const QString &p : stack.detectPaths) {
        const QString resolved = m_paths.expandHome(p);
        pathEntries.append(QVariantMap{
            {"path", p},
            {"resolvedPath", resolved},
            {"exists", QFileInfo::exists(resolved)},
        });
    }

    QVariantList members;
    for (const QString &mid : stack.memberIds) {
        if (const auto *it = m_itemModel.findById(mid)) {
            members.append(QVariantMap{
                {"id", it->id},
                {"name", it->name},
                {"category", it->category},
                {"liveStatus", omakit::liveStatusToString(it->liveStatus)},
                {"plainSummary", it->plainSummary},
                {"portability", omakit::portabilityToString(it->portability)},
            });
        }
    }

    const auto installPlan = m_planner.planStack(stack, omakit::ActionKind::Install, m_liveSnapshot, m_activeDoc, false);
    const auto uninstallPlan = m_planner.planStack(stack, omakit::ActionKind::Uninstall, m_liveSnapshot, m_activeDoc, false);

    QStringList installCmds = stack.reinstallCommands;
    if (!installPlan.steps.isEmpty()) {
        installCmds.clear();
        for (const auto &s : installPlan.steps)
            if (!s.commandPreview.isEmpty())
                installCmds << s.commandPreview;
    }

    QStringList uninstallCmds = stack.uninstallCommands;
    if (!uninstallPlan.steps.isEmpty()) {
        uninstallCmds.clear();
        for (const auto &s : uninstallPlan.steps)
            if (!s.commandPreview.isEmpty())
                uninstallCmds << s.commandPreview;
    }

    QStringList installWarnings;
    for (const QString &w : stack.warnings) {
        if (!isUninstallOnlyWarning(w) && !installWarnings.contains(w))
            installWarnings << w;
    }
    for (const QString &w : installPlan.warnings) {
        if (!isUninstallOnlyWarning(w) && !installWarnings.contains(w))
            installWarnings << w;
    }

    QStringList uninstallWarnings = stack.warnings;
    for (const QString &w : uninstallPlan.warnings)
        if (!uninstallWarnings.contains(w))
            uninstallWarnings << w;

    const omakit::ActionKind primary = defaultActionForStack(stack);
    const bool primaryIsInstall = (primary == omakit::ActionKind::Install || primary == omakit::ActionKind::RestoreStock);
    const QStringList &warnings = primaryIsInstall ? installWarnings : uninstallWarnings;
    const auto &primaryStackPlan = primaryIsInstall ? installPlan : uninstallPlan;
    const QString stackPlainSummary =
        stack.totalMemberCount > 0
            ? QStringLiteral("%1 of %2 stack members match on this machine")
                  .arg(stack.installedMemberCount)
                  .arg(stack.totalMemberCount)
            : stack.summary;
    const auto stackSafety = omakit::LiveReconciler::buildQueueSafetySummary(
        primaryStackPlan.steps.size(), primaryStackPlan.elevatedStepCount, primaryStackPlan.destructiveStepCount,
        primaryStackPlan.backupPaths, primaryStackPlan.cascadeRemovals, {}, primaryStackPlan.blockedByStockBase,
        m_paths);

    return {
        {"id", stack.id},
        {"isStack", true},
        {"name", stack.name},
        {"description", stack.summary},
        {"category", QStringLiteral("composite_stacks")},
        {"subcategory", QStringLiteral("stack")},
        {"portability", omakit::portabilityToString(stack.portability)},
        {"liveStatus", omakit::liveStatusToString(stack.liveStatus)},
        {"active", stack.active},
        {"memberCount", stack.totalMemberCount},
        {"installedMemberCount", stack.installedMemberCount},
        {"machineCreatedAt", omakit::formatIsoTimestamp(stack.earliestMachineCreatedAt)},
        {"machineModifiedAt", omakit::formatIsoTimestamp(stack.latestMachineModifiedAt)},
        {"manifestUpdatedAt", omakit::formatIsoTimestamp(stack.latestManifestUpdatedAt)},
        {"driftDirection", stack.driftDirection},
        {"installSupported", installPlan.automated || !stack.reinstallCommands.isEmpty()},
        {"installRequiresElevation", installPlan.elevatedStepCount > 0},
        {"installCommands", installCmds},
        {"uninstallSupported", uninstallPlan.automated || !stack.uninstallCommands.isEmpty()},
        {"uninstallRequiresElevation", uninstallPlan.elevatedStepCount > 0},
        {"uninstallCommands", uninstallCmds},
        {"primaryAction", omakit::actionKindToString(primary)},
        {"plainSummary", stackPlainSummary},
        {"safetySummary", safetySummaryToMap(stackSafety)},
        {"warnings", warnings},
        {"installWarnings", installWarnings},
        {"uninstallWarnings", uninstallWarnings},
        {"backupPaths", uninstallPlan.backupPaths},
        {"paths", pathEntries},
        {"members", members},
        {"stackComponents", members},
        {"queued", m_queue.containsTargetId(stack.id)},
        {"queuedAction", m_queue.queuedActionForTarget(stack.id)},
    };
}

omakit::ActionKind Backend::defaultActionForItem(const omakit::CustomizationItem &item) const {
    if (!m_importedMode) {
        if (item.liveStatus == omakit::LiveStatus::RemovedFromStock)
            return omakit::ActionKind::RestoreStock;
        return item.uninstall.supported ? omakit::ActionKind::Uninstall : omakit::ActionKind::Manual;
    }
    if (item.category == QLatin1String("packages") && item.subcategory == QLatin1String("removed-stock")) {
        return item.liveStatus == omakit::LiveStatus::Differs ? omakit::ActionKind::Uninstall
                                                              : omakit::ActionKind::Manual;
    }
    if (item.liveStatus == omakit::LiveStatus::NotInstalled || item.liveStatus == omakit::LiveStatus::Differs)
        return item.reinstall.supported ? omakit::ActionKind::Install : omakit::ActionKind::Manual;
    if (item.liveStatus == omakit::LiveStatus::Installed)
        return item.uninstall.supported ? omakit::ActionKind::Uninstall : omakit::ActionKind::Manual;
    return omakit::ActionKind::Manual;
}

omakit::ActionKind Backend::defaultActionForStack(const omakit::CompositeStack &stack) const {
    if (!m_importedMode)
        return omakit::ActionKind::Uninstall;
    return stack.liveStatus == omakit::LiveStatus::Installed ? omakit::ActionKind::Uninstall
                                                             : omakit::ActionKind::Install;
}

void Backend::setErrorBanner(const QString &msg) {
    if (m_errorBanner == msg)
        return;
    m_errorBanner = msg;
    emit bannerChanged();
}

void Backend::setNoticeBanner(const QString &msg) {
    if (m_noticeBanner == msg)
        return;
    m_noticeBanner = msg;
    emit bannerChanged();
}
