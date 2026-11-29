#include "backend.h"

#include "livereconciler.h"
#include "manifeststore.h"
#include "portalfilepicker.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHostInfo>
#include <QProcess>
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

} // namespace

Backend::Backend(const omakit::SystemPaths &paths, FilePicker *picker, bool autoScan, QObject *parent)
    : QObject(parent),
      m_paths(paths),
      m_picker(picker ? picker : new PortalFilePicker(this)),
      m_ownsPicker(picker == nullptr),
      m_scanner(paths, this),
      m_backupManager(paths),
      m_planner(paths),
      m_queue(paths, this) {
    m_itemProxy.setSourceModel(&m_itemModel);
    m_stackProxy.setSourceModel(&m_stackModel);
    m_stackProxy.setItemsModel(&m_itemModel);

    connect(&m_itemProxy, &omakit::ItemFilterProxyModel::filterChanged, this, &Backend::filterStateChanged);
    connect(&m_stackProxy, &omakit::StackFilterProxyModel::filterChanged, this, &Backend::filterStateChanged);

    connect(&m_scanner, &omakit::SystemScanner::scanStarted, this, &Backend::scanStateChanged);
    connect(&m_scanner, &omakit::SystemScanner::scanFinished, this, [this](const omakit::ScanSnapshot &snapshot) {
        m_liveSnapshot = snapshot;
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
    connect(&m_queue, &omakit::ExecutionQueue::jobFinished, this,
            [this](const QString &, omakit::JobStatus status, const QStringList &) {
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
        } else if (kind == PendingExport::ManualChecklist) {
            QList<omakit::CustomizationItem> manualItems;
            for (const auto &it : m_activeDoc.items) {
                if (it.liveStatus == omakit::LiveStatus::ManualOnly || !it.reinstall.supported)
                    manualItems.append(it);
            }
            const QString md = omakit::ManifestStore::renderManualChecklistMarkdown(
                m_activeDoc, manualItems.isEmpty() ? m_activeDoc.items : manualItems, m_activeDoc.stacks);
            const auto res = omakit::ManifestStore::saveTextAtomically(md, path);
            if (res.ok)
                setNoticeBanner(tr("Saved checklist to %1").arg(m_paths.tildePath(path)));
            else
                setErrorBanner(res.error);
        }
    });
    connect(m_picker, &FilePicker::failed, this, [this](const QString &error) {
        m_pendingExport = PendingExport::None;
        setErrorBanner(error);
    });
    connect(m_picker, &FilePicker::cancelled, this, [this] { m_pendingExport = PendingExport::None; });

    refreshBackups();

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

Backend::~Backend() = default;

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

void Backend::setWalkthroughSkipMatching(bool skip) {
    if (m_walkthroughSkipMatching == skip)
        return;
    m_walkthroughSkipMatching = skip;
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
    bool blockedByStockBase = false;
    if (!pkgsToDrop.isEmpty()) {
        const auto check = m_planner.checkPackageRemovalCascade(pkgsToDrop, m_liveSnapshot.stockBasePackages);
        cascadeRemovals = check.wouldRemove;
        blockedByStockBase = !check.stockBaseHits.isEmpty();
        if (blockedByStockBase) {
            warnings << QStringLiteral("Removing selected packages would also remove stock Omarchy base packages: %1")
                            .arg(check.stockBaseHits.join(QStringLiteral(", ")));
        }
    }

    return {
        {"jobCount", jobCount},
        {"elevatedCount", elevatedCount},
        {"destructiveCount", destructiveCount},
        {"backupDir", m_paths.tildePath(m_paths.backupDir)},
        {"backupPaths", backupPaths},
        {"warnings", warnings},
        {"cascadeRemovals", cascadeRemovals},
        {"blockedByStockBase", blockedByStockBase},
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
    m_picker->openFile(tr("Open Omarchy Manifest"), tr("Omarchy Manifest (*.json)"), {QStringLiteral("*.json")},
                       QFileInfo::exists(initial) ? initial : m_paths.homeDir);
}

bool Backend::openManifestFile(const QString &path) {
    const auto res = omakit::ManifestStore::loadFromFile(path);
    if (!res.ok) {
        setErrorBanner(res.error);
        return false;
    }
    m_importedDoc = res.document;
    m_importedManifestPath = path;
    m_importedMode = true;
    m_hasData = true;
    // Per UX spec #4: imported manifests default to Portable only so personal
    // and machine-specific items are opt-in on a second machine.
    m_showPortable = true;
    m_showPersonal = false;
    m_showMachineSpecific = false;
    m_itemProxy.setPortabilityFilters(m_showPortable, m_showPersonal, m_showMachineSpecific);
    m_stackProxy.setPortabilityFilters(m_showPortable, m_showPersonal, m_showMachineSpecific);
    dismissErrorBanner();
    rebuildActiveView();
    emit filterStateChanged();
    return true;
}

void Backend::returnToLocalAudit() {
    if (!m_importedMode)
        return;
    m_importedMode = false;
    m_importedManifestPath.clear();
    m_showPortable = true;
    m_showPersonal = true;
    m_showMachineSpecific = true;
    m_itemProxy.setPortabilityFilters(m_showPortable, m_showPersonal, m_showMachineSpecific);
    m_stackProxy.setPortabilityFilters(m_showPortable, m_showPersonal, m_showMachineSpecific);
    rebuildActiveView();
    emit filterStateChanged();
}

void Backend::refreshLiveScan() { m_scanner.startScan(); }

void Backend::exportManifestDialog() {
    m_pendingExport = PendingExport::ManifestJson;
    m_picker->saveFile(tr("Export Omarchy Manifest"), QStringLiteral("omarchy-customization-manifest.json"),
                       tr("Omarchy Manifest (*.json)"), {QStringLiteral("*.json")}, m_paths.homeDir);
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
    m_categoryFilter.clear();
    m_statusFilter.clear();
    m_itemProxy.setSearchText({});
    m_itemProxy.setPortabilityFilters(m_showPortable, m_showPersonal, m_showMachineSpecific);
    m_itemProxy.setShowInactive(false);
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
    const auto res = m_backupManager.restoreBackup(backupId);
    if (res.ok) {
        setNoticeBanner(tr("Restored backup %1").arg(backupId));
        refreshBackups();
        refreshLiveScan();
    } else {
        setErrorBanner(res.error);
    }
}

void Backend::refreshBackups() {
    m_recentBackups.clear();
    for (const auto &rec : m_backupManager.listBackups()) {
        m_recentBackups.append(QVariantMap{
            {"backupId", rec.backupId},
            {"itemId", rec.itemId},
            {"itemName", rec.itemName},
            {"createdAt", rec.createdAt},
            {"backupDir", rec.backupDir},
            {"paths", rec.originalPaths},
        });
    }
    emit backupsChanged();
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
    }

    m_categoryOptions.clear();
    m_categoryOptions.append(QVariantMap{{"id", QString()}, {"count", m_activeDoc.items.size()}});
    QStringList cats = catCounts.keys();
    cats.sort();
    for (const QString &cat : cats)
        m_categoryOptions.append(QVariantMap{{"id", cat}, {"count", catCounts.value(cat)}});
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
    for (const auto &st : m_activeDoc.stacks) {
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

    // 2. Remaining items ordered by category then name.
    QList<omakit::CustomizationItem> sortedItems = m_activeDoc.items;
    std::sort(sortedItems.begin(), sortedItems.end(),
              [](const omakit::CustomizationItem &a, const omakit::CustomizationItem &b) {
                  if (a.category != b.category)
                      return a.category < b.category;
                  return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
              });

    for (const auto &it : sortedItems) {
        if (!matchesPortabilityFilter(it.portability, m_showPortable, m_showPersonal, m_showMachineSpecific))
            continue;
        if (!m_showInactive && !it.active)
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

    // Resolve planned commands so the preview shows the real execution plan even
    // when a v1.0 manifest left uninstall or elevation fields sparse.
    QStringList installCmds = item.reinstall.commands;
    bool installElev = item.reinstall.requiresElevation;
    QString installTerminalCmd;
    const auto installPlan = m_planner.planItem(item, omakit::ActionKind::Install, m_liveSnapshot, m_activeDoc);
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
    const auto uninstallPlan = m_planner.planItem(item, omakit::ActionKind::Uninstall, m_liveSnapshot, m_activeDoc);
    if (!uninstallPlan.steps.isEmpty()) {
        QStringList planned;
        for (const auto &s : uninstallPlan.steps)
            if (!s.commandPreview.isEmpty())
                planned << s.commandPreview;
        if (!planned.isEmpty())
            uninstallCmds = planned;
        uninstallElev = uninstallPlan.elevatedStepCount > 0;
    }

    QStringList mergedWarnings = item.warnings;
    for (const QString &w : uninstallPlan.warnings)
        if (!mergedWarnings.contains(w))
            mergedWarnings << w;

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
        {"installSupported", item.reinstall.supported || installPlan.automated},
        {"installMethod", item.reinstall.method},
        {"installRequiresElevation", installElev},
        {"installCommands", installCmds},
        {"installTerminalCommand", installTerminalCmd},
        {"installNotes", item.reinstall.notes},
        {"uninstallSupported", item.uninstall.supported || uninstallPlan.automated},
        {"uninstallMethod", item.uninstall.method},
        {"uninstallRequiresElevation", uninstallElev},
        {"uninstallCommands", uninstallCmds},
        {"uninstallTier1Commands", item.uninstall.tier1Commands},
        {"uninstallNotes", item.uninstall.notes},
        {"primaryAction", omakit::actionKindToString(defaultActionForItem(item))},
        {"warnings", mergedWarnings},
        {"backupPaths", backupPaths},
        {"paths", pathEntries},
        {"localModifications", item.localModifications},
        {"diffStockPath", item.configDiff.stockPath},
        {"diffText", item.configDiff.unifiedDiff},
        {"configContent", item.configDiff.content},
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
                {"portability", omakit::portabilityToString(it->portability)},
            });
        }
    }

    const auto installPlan = m_planner.planStack(stack, omakit::ActionKind::Install, m_liveSnapshot, m_activeDoc);
    const auto uninstallPlan = m_planner.planStack(stack, omakit::ActionKind::Uninstall, m_liveSnapshot, m_activeDoc);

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

    QStringList warnings = stack.warnings;
    for (const QString &w : installPlan.warnings)
        if (!warnings.contains(w))
            warnings << w;
    for (const QString &w : uninstallPlan.warnings)
        if (!warnings.contains(w))
            warnings << w;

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
        {"installSupported", installPlan.automated || !stack.reinstallCommands.isEmpty()},
        {"installRequiresElevation", installPlan.elevatedStepCount > 0},
        {"installCommands", installCmds},
        {"uninstallSupported", uninstallPlan.automated || !stack.uninstallCommands.isEmpty()},
        {"uninstallRequiresElevation", uninstallPlan.elevatedStepCount > 0},
        {"uninstallCommands", uninstallCmds},
        {"primaryAction", omakit::actionKindToString(defaultActionForStack(stack))},
        {"warnings", warnings},
        {"backupPaths", uninstallPlan.backupPaths},
        {"paths", pathEntries},
        {"members", members},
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
