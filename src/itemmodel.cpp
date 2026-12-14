#include "itemmodel.h"

#include <algorithm>

namespace omakit {

namespace {

int compareTimestampsPinned(const QDateTime &a, const QDateTime &b, bool descending) {
    const qint64 ea = a.isValid() ? a.toSecsSinceEpoch() : 0;
    const qint64 eb = b.isValid() ? b.toSecsSinceEpoch() : 0;
    const bool aKnown = ea > 0;
    const bool bKnown = eb > 0;
    // Always pin unknown/unrecorded timestamps to the bottom regardless of asc/desc.
    if (aKnown != bKnown)
        return aKnown ? -1 : 1;
    if (!aKnown)
        return 0;
    if (ea == eb)
        return 0;
    if (descending)
        return ea > eb ? -1 : 1;
    return ea < eb ? -1 : 1;
}

int compareNamesNatural(const QString &a, const QString &b, const QCollator &collator) {
    const int cmp = collator.compare(a, b);
    if (cmp != 0)
        return cmp;
    return a.compare(b, Qt::CaseSensitive);
}

int stackRiskTier(const CompositeStack &st) {
    if (!st.warnings.isEmpty()) {
        for (const QString &w : st.warnings) {
            const QString low = w.toLower();
            if (low.contains(QLatin1String("/etc")) || low.contains(QLatin1String("manual"))
                || low.contains(QLatin1String("active theme")) || low.contains(QLatin1String("bar"))) {
                return 0;
            }
        }
    }
    if (st.liveStatus == LiveStatus::ManualOnly || (st.reinstallCommands.isEmpty() && st.memberIds.isEmpty()))
        return 1;
    return 2;
}

bool stackHasHighRiskWarning(const CompositeStack &st) {
    for (const QString &w : st.warnings) {
        const QString low = w.toLower();
        if (low == QLatin1String("requires administrator privileges")
            || low == QLatin1String("requires administrator privileges.")) {
            continue;
        }
        return true;
    }
    return false;
}

} // namespace

QString timeBucketKey(const QDateTime &dtUtc, const QDateTime &nowUtc) {
    if (!dtUtc.isValid() || dtUtc.toSecsSinceEpoch() <= 0)
        return QStringLiteral("unrecorded");
    const QDate localDate = dtUtc.toLocalTime().date();
    const QDate today = nowUtc.toLocalTime().date();
    const qint64 daysAgo = localDate.daysTo(today);
    if (daysAgo <= 0)
        return QStringLiteral("today");
    if (daysAgo == 1)
        return QStringLiteral("yesterday");
    if (daysAgo <= 7)
        return QStringLiteral("this_week");
    if (daysAgo <= 30)
        return QStringLiteral("this_month");
    return QStringLiteral("older");
}

int liveStatusPriority(LiveStatus status) {
    switch (status) {
    case LiveStatus::Differs: return 0;
    case LiveStatus::NotInstalled: return 1;
    case LiveStatus::RemovedFromStock: return 2;
    case LiveStatus::ManualOnly: return 3;
    case LiveStatus::Installed: return 4;
    case LiveStatus::Unknown: return 5;
    }
    return 5;
}

int itemRiskTier(const CustomizationItem &item) {
    if (hasHighRiskWarning(item))
        return 0;
    if (item.liveStatus == LiveStatus::ManualOnly || (!item.reinstall.supported && !item.uninstall.supported))
        return 1;
    if (item.reinstall.requiresElevation || item.uninstall.requiresElevation)
        return 2;
    return 3;
}

QString riskTierKey(int tier) {
    switch (tier) {
    case 0: return QStringLiteral("high_risk");
    case 1: return QStringLiteral("manual");
    case 2: return QStringLiteral("elevated");
    default: return QStringLiteral("safe");
    }
}

QString itemSectionGroupKey(const CustomizationItem &item, SortMode mode, bool groupingEnabled,
                            const QDateTime &nowUtc) {
    if (!groupingEnabled)
        return {};
    switch (mode) {
    case SortMode::MachineModified:
        return timeBucketKey(item.machineModifiedAt, nowUtc);
    case SortMode::MachineAdded:
        return timeBucketKey(item.machineCreatedAt, nowUtc);
    case SortMode::ManifestUpdated:
        return timeBucketKey(item.manifestUpdatedAt, nowUtc);
    case SortMode::Status:
        return liveStatusToString(item.liveStatus);
    case SortMode::Category:
        return item.category.isEmpty() ? QStringLiteral("other") : item.category;
    case SortMode::Risk:
        return riskTierKey(itemRiskTier(item));
    case SortMode::Source:
        return item.source.type.isEmpty() ? QStringLiteral("unknown") : item.source.type;
    case SortMode::Name:
    case SortMode::ManifestOrder:
        return {};
    }
    return {};
}

QString stackSectionGroupKey(const CompositeStack &stack, SortMode mode, bool groupingEnabled,
                             const QDateTime &nowUtc) {
    if (!groupingEnabled)
        return {};
    switch (mode) {
    case SortMode::MachineModified:
        return timeBucketKey(stack.latestMachineModifiedAt, nowUtc);
    case SortMode::MachineAdded:
        return timeBucketKey(stack.earliestMachineCreatedAt, nowUtc);
    case SortMode::ManifestUpdated:
        return timeBucketKey(stack.latestManifestUpdatedAt, nowUtc);
    case SortMode::Status:
        return liveStatusToString(stack.liveStatus);
    case SortMode::Risk:
        return riskTierKey(stackRiskTier(stack));
    case SortMode::Category:
    case SortMode::Source:
    case SortMode::Name:
    case SortMode::ManifestOrder:
        return {};
    }
    return {};
}

QString defaultSectionGroupLabel(const QString &groupKey) {
    if (groupKey.isEmpty())
        return {};
    if (groupKey == QLatin1String("today")) return QStringLiteral("Today");
    if (groupKey == QLatin1String("yesterday")) return QStringLiteral("Yesterday");
    if (groupKey == QLatin1String("this_week")) return QStringLiteral("This Week");
    if (groupKey == QLatin1String("this_month")) return QStringLiteral("This Month");
    if (groupKey == QLatin1String("older")) return QStringLiteral("Older");
    if (groupKey == QLatin1String("unrecorded")) return QStringLiteral("Unrecorded");
    if (groupKey == QLatin1String("differs")) return QStringLiteral("Differs");
    if (groupKey == QLatin1String("not_installed")) return QStringLiteral("Missing");
    if (groupKey == QLatin1String("removed_from_stock")) return QStringLiteral("Removed");
    if (groupKey == QLatin1String("manual_only")) return QStringLiteral("Manual");
    if (groupKey == QLatin1String("installed")) return QStringLiteral("Installed");
    if (groupKey == QLatin1String("unknown")) return QStringLiteral("Unknown");
    if (groupKey == QLatin1String("high_risk")) return QStringLiteral("Review Carefully");
    if (groupKey == QLatin1String("manual")) return QStringLiteral("Manual Only");
    if (groupKey == QLatin1String("elevated")) return QStringLiteral("Needs Root");
    if (groupKey == QLatin1String("safe")) return QStringLiteral("Safe Automated");
    if (groupKey == QLatin1String("packages")) return QStringLiteral("Packages");
    if (groupKey == QLatin1String("configs")) return QStringLiteral("Configs");
    if (groupKey == QLatin1String("defaults")) return QStringLiteral("Defaults");
    if (groupKey == QLatin1String("plugins")) return QStringLiteral("Plugins");
    if (groupKey == QLatin1String("themes")) return QStringLiteral("Themes");
    if (groupKey == QLatin1String("fonts")) return QStringLiteral("Fonts");
    if (groupKey == QLatin1String("hooks")) return QStringLiteral("Hooks");
    if (groupKey == QLatin1String("services")) return QStringLiteral("Services");
    if (groupKey == QLatin1String("webapps")) return QStringLiteral("Web Apps");
    if (groupKey == QLatin1String("binaries")) return QStringLiteral("Binaries");
    if (groupKey == QLatin1String("external_software")) return QStringLiteral("External");
    if (groupKey == QLatin1String("languages")) return QStringLiteral("Languages");
    if (groupKey == QLatin1String("system")) return QStringLiteral("System");
    if (groupKey == QLatin1String("ai_agents")) return QStringLiteral("AI Models");
    return groupKey;
}

bool itemLessThan(const CustomizationItem &a, const CustomizationItem &b, SortMode mode, bool descending,
                  const QCollator &collator) {
    int cmp = 0;
    switch (mode) {
    case SortMode::MachineModified:
        cmp = compareTimestampsPinned(a.machineModifiedAt, b.machineModifiedAt, descending);
        break;
    case SortMode::MachineAdded:
        cmp = compareTimestampsPinned(a.machineCreatedAt, b.machineCreatedAt, descending);
        break;
    case SortMode::ManifestUpdated:
        cmp = compareTimestampsPinned(a.manifestUpdatedAt, b.manifestUpdatedAt, descending);
        break;
    case SortMode::ManifestOrder: {
        const int ia = a.manifestIndex >= 0 ? a.manifestIndex : 1000000;
        const int ib = b.manifestIndex >= 0 ? b.manifestIndex : 1000000;
        if (ia != ib)
            cmp = descending ? (ia > ib ? -1 : 1) : (ia < ib ? -1 : 1);
        break;
    }
    case SortMode::Status: {
        const int pa = liveStatusPriority(a.liveStatus);
        const int pb = liveStatusPriority(b.liveStatus);
        if (pa != pb)
            cmp = descending ? (pa > pb ? -1 : 1) : (pa < pb ? -1 : 1);
        break;
    }
    case SortMode::Category: {
        cmp = a.category.compare(b.category, Qt::CaseInsensitive);
        if (cmp == 0)
            cmp = a.subcategory.compare(b.subcategory, Qt::CaseInsensitive);
        if (descending)
            cmp = -cmp;
        break;
    }
    case SortMode::Name: {
        cmp = compareNamesNatural(a.name, b.name, collator);
        if (descending)
            cmp = -cmp;
        break;
    }
    case SortMode::Risk: {
        const int ra = itemRiskTier(a);
        const int rb = itemRiskTier(b);
        if (ra != rb)
            cmp = descending ? (ra > rb ? -1 : 1) : (ra < rb ? -1 : 1);
        break;
    }
    case SortMode::Source: {
        const QString sa = a.source.type.isEmpty() ? QStringLiteral("zzz") : a.source.type;
        const QString sb = b.source.type.isEmpty() ? QStringLiteral("zzz") : b.source.type;
        cmp = sa.compare(sb, Qt::CaseInsensitive);
        if (cmp == 0)
            cmp = a.source.repo.compare(b.source.repo, Qt::CaseInsensitive);
        if (descending)
            cmp = -cmp;
        break;
    }
    }

    if (cmp != 0)
        return cmp < 0;

    // Deterministic secondary tie-breaker: natural name, then id.
    const int nameCmp = compareNamesNatural(a.name, b.name, collator);
    if (nameCmp != 0)
        return nameCmp < 0;
    return a.id < b.id;
}

bool stackLessThan(const CompositeStack &a, const CompositeStack &b, SortMode mode, bool descending,
                   const QCollator &collator) {
    int cmp = 0;
    switch (mode) {
    case SortMode::MachineModified:
        cmp = compareTimestampsPinned(a.latestMachineModifiedAt, b.latestMachineModifiedAt, descending);
        break;
    case SortMode::MachineAdded:
        cmp = compareTimestampsPinned(a.earliestMachineCreatedAt, b.earliestMachineCreatedAt, descending);
        break;
    case SortMode::ManifestUpdated:
        cmp = compareTimestampsPinned(a.latestManifestUpdatedAt, b.latestManifestUpdatedAt, descending);
        break;
    case SortMode::ManifestOrder: {
        const int ia = a.manifestIndex >= 0 ? a.manifestIndex : 1000000;
        const int ib = b.manifestIndex >= 0 ? b.manifestIndex : 1000000;
        if (ia != ib)
            cmp = descending ? (ia > ib ? -1 : 1) : (ia < ib ? -1 : 1);
        break;
    }
    case SortMode::Status: {
        const int pa = liveStatusPriority(a.liveStatus);
        const int pb = liveStatusPriority(b.liveStatus);
        if (pa != pb)
            cmp = descending ? (pa > pb ? -1 : 1) : (pa < pb ? -1 : 1);
        break;
    }
    case SortMode::Risk: {
        const int ra = stackRiskTier(a);
        const int rb = stackRiskTier(b);
        if (ra != rb)
            cmp = descending ? (ra > rb ? -1 : 1) : (ra < rb ? -1 : 1);
        break;
    }
    case SortMode::Name:
    case SortMode::Category:
    case SortMode::Source: {
        cmp = compareNamesNatural(a.name, b.name, collator);
        if (descending)
            cmp = -cmp;
        break;
    }
    }

    if (cmp != 0)
        return cmp < 0;

    const int nameCmp = compareNamesNatural(a.name, b.name, collator);
    if (nameCmp != 0)
        return nameCmp < 0;
    return a.id < b.id;
}

void sortItems(QList<CustomizationItem> &items, SortMode mode, bool descending) {
    QCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    collator.setNumericMode(true);
    std::stable_sort(items.begin(), items.end(), [&](const CustomizationItem &a, const CustomizationItem &b) {
        return itemLessThan(a, b, mode, descending, collator);
    });
}

void sortStacks(QList<CompositeStack> &stacks, SortMode mode, bool descending) {
    QCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    collator.setNumericMode(true);
    std::stable_sort(stacks.begin(), stacks.end(), [&](const CompositeStack &a, const CompositeStack &b) {
        return stackLessThan(a, b, mode, descending, collator);
    });
}

// --- ItemListModel ---

ItemListModel::ItemListModel(QObject *parent) : QAbstractListModel(parent) {}

int ItemListModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : m_items.size();
}

QString ItemListModel::formatSubtitle(const CustomizationItem &item) {
    if (item.category == QLatin1String("defaults") && !item.source.stock.isEmpty() && !item.source.current.isEmpty())
        return QStringLiteral("%1 · %2 → %3").arg(item.category, item.source.stock, item.source.current);
    if (!item.source.version.isEmpty() && !item.subcategory.isEmpty())
        return QStringLiteral("%1 · %2").arg(item.subcategory, item.source.version);
    if (!item.subcategory.isEmpty())
        return QStringLiteral("%1 · %2").arg(item.category, item.subcategory);
    return item.category;
}

QVariant ItemListModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= m_items.size())
        return {};
    const CustomizationItem &item = m_items.at(index.row());
    switch (role) {
    case ItemIdRole: return item.id;
    case NameRole: return item.name;
    case CategoryRole: return item.category;
    case SubcategoryRole: return item.subcategory;
    case DescriptionRole: return item.description;
    case PortabilityRole: return portabilityToString(item.portability);
    case ManifestStatusRole: return item.manifestStatus;
    case LiveStatusRole: return liveStatusToString(item.liveStatus);
    case LiveDetailRole: return item.liveDetail;
    case ActiveRole: return item.active;
    case InstallSupportedRole: return item.reinstall.supported;
    case UninstallSupportedRole: return item.uninstall.supported;
    case RequiresElevationRole: return item.reinstall.requiresElevation || item.uninstall.requiresElevation;
    case SubtitleRole: return formatSubtitle(item);
    case CheckedRole: return m_checkedIds.contains(item.id);
    case WalkthroughDecisionRole: return m_decisions.value(item.id, QStringLiteral("pending"));
    case SourceUrlRole: return item.source.url;
    case SourceCommitRole: return item.source.commit;
    case VersionRole: return item.source.version;
    case HasWarningsRole: return !item.warnings.isEmpty() || !item.localModifications.isEmpty();
    case IsStackRole: return false;
    case HasHighRiskWarningRole: return hasHighRiskWarning(item);
    case SourceTypeRole: return item.source.type;
    case SourceRepoRole: return item.source.repo;
    case StockValueRole: return item.source.stock;
    case CurrentValueRole: return item.source.current;
    case MachineCreatedAtRole: return formatIsoTimestamp(item.machineCreatedAt);
    case MachineModifiedAtRole: return formatIsoTimestamp(item.machineModifiedAt);
    case MachineModifiedEpochRole:
        return item.machineModifiedAt.isValid() ? item.machineModifiedAt.toSecsSinceEpoch() : qint64(0);
    case MachineTimestampSourceRole: return item.machineTimestampSource;
    case ManifestAddedAtRole: return formatIsoTimestamp(item.manifestAddedAt);
    case ManifestUpdatedAtRole: return formatIsoTimestamp(item.manifestUpdatedAt);
    case ManifestUpdatedEpochRole:
        return item.manifestUpdatedAt.isValid() ? item.manifestUpdatedAt.toSecsSinceEpoch() : qint64(0);
    case UpstreamCommitAtRole: return formatIsoTimestamp(item.upstreamCommitAt);
    case DriftDirectionRole: return item.driftDirection;
    case InstallDateRole: return item.details.value(QStringLiteral("install_date")).toString();
    case GroupRole: return item.details.value(QStringLiteral("group")).toString();
    case ScheduleRole: return item.details.value(QStringLiteral("schedule")).toString();
    case ExecStartRole: return item.details.value(QStringLiteral("exec_start")).toString();
    case StackIdsRole: return item.stackIds;
    case DiffStockPathRole: return item.configDiff.stockPath;
    case ManifestIndexRole: return item.manifestIndex;
    case SectionGroupRole: return QString();
    case SectionGroupKeyRole: return QString();
    case PlainSummaryRole: return item.plainSummary;
    case UserNoteRole: return item.userNote;
    case IgnoredRole: return item.ignored;
    case PortabilityOverrideRole: return item.portabilityOverride;
    case LastAppliedAtRole: return formatIsoTimestamp(item.lastAppliedAt);
    case LastAppliedActionRole: return item.lastAppliedAction;
    case LastBackupIdRole: return item.lastBackupId;
    case DiffAddedLinesRole: return item.configDiff.addedLines;
    case DiffRemovedLinesRole: return item.configDiff.removedLines;
    case LiveDiffAddedLinesRole: return item.configDiff.liveAddedLines;
    case LiveDiffRemovedLinesRole: return item.configDiff.liveRemovedLines;
    }
    return {};
}

QHash<int, QByteArray> ItemListModel::roleNames() const {
    return {
        {ItemIdRole, "itemId"},
        {NameRole, "name"},
        {CategoryRole, "category"},
        {SubcategoryRole, "subcategory"},
        {DescriptionRole, "description"},
        {PortabilityRole, "portability"},
        {ManifestStatusRole, "manifestStatus"},
        {LiveStatusRole, "liveStatus"},
        {LiveDetailRole, "liveDetail"},
        {ActiveRole, "active"},
        {InstallSupportedRole, "installSupported"},
        {UninstallSupportedRole, "uninstallSupported"},
        {RequiresElevationRole, "requiresElevation"},
        {SubtitleRole, "subtitle"},
        {CheckedRole, "checked"},
        {WalkthroughDecisionRole, "walkthroughDecision"},
        {SourceUrlRole, "sourceUrl"},
        {SourceCommitRole, "sourceCommit"},
        {VersionRole, "version"},
        {HasWarningsRole, "hasWarnings"},
        {IsStackRole, "isStack"},
        {HasHighRiskWarningRole, "hasHighRiskWarning"},
        {SourceTypeRole, "sourceType"},
        {SourceRepoRole, "sourceRepo"},
        {StockValueRole, "stockValue"},
        {CurrentValueRole, "currentValue"},
        {MachineCreatedAtRole, "machineCreatedAt"},
        {MachineModifiedAtRole, "machineModifiedAt"},
        {MachineModifiedEpochRole, "machineModifiedEpoch"},
        {MachineTimestampSourceRole, "machineTimestampSource"},
        {ManifestAddedAtRole, "manifestAddedAt"},
        {ManifestUpdatedAtRole, "manifestUpdatedAt"},
        {ManifestUpdatedEpochRole, "manifestUpdatedEpoch"},
        {UpstreamCommitAtRole, "upstreamCommitAt"},
        {DriftDirectionRole, "driftDirection"},
        {InstallDateRole, "installDate"},
        {GroupRole, "group"},
        {ScheduleRole, "schedule"},
        {ExecStartRole, "execStart"},
        {StackIdsRole, "stackIds"},
        {DiffStockPathRole, "diffStockPath"},
        {ManifestIndexRole, "manifestIndex"},
        {SectionGroupRole, "sectionGroup"},
        {SectionGroupKeyRole, "sectionGroupKey"},
        {PlainSummaryRole, "plainSummary"},
        {UserNoteRole, "userNote"},
        {IgnoredRole, "ignored"},
        {PortabilityOverrideRole, "portabilityOverride"},
        {LastAppliedAtRole, "lastAppliedAt"},
        {LastAppliedActionRole, "lastAppliedAction"},
        {LastBackupIdRole, "lastBackupId"},
        {DiffAddedLinesRole, "diffAddedLines"},
        {DiffRemovedLinesRole, "diffRemovedLines"},
        {LiveDiffAddedLinesRole, "liveDiffAddedLines"},
        {LiveDiffRemovedLinesRole, "liveDiffRemovedLines"},
    };
}

void ItemListModel::setItems(const QList<CustomizationItem> &items) {
    beginResetModel();
    m_items = items;
    m_indexById.clear();
    m_indexById.reserve(m_items.size());
    for (int i = 0; i < m_items.size(); ++i)
        m_indexById.insert(m_items.at(i).id, i);
    endResetModel();
}

const CustomizationItem *ItemListModel::findById(const QString &id) const {
    const auto it = m_indexById.constFind(id);
    return it == m_indexById.constEnd() ? nullptr : &m_items.at(it.value());
}

void ItemListModel::setCheckedIds(const QSet<QString> &ids) {
    if (m_checkedIds == ids)
        return;
    m_checkedIds = ids;
    if (!m_items.isEmpty())
        emit dataChanged(index(0), index(m_items.size() - 1), {CheckedRole});
}

void ItemListModel::setWalkthroughDecisions(const QHash<QString, QString> &decisions) {
    m_decisions = decisions;
    if (!m_items.isEmpty())
        emit dataChanged(index(0), index(m_items.size() - 1), {WalkthroughDecisionRole});
}

void ItemListModel::updateItemLiveStatus(const QString &id, LiveStatus status, const QString &detail) {
    const auto it = m_indexById.constFind(id);
    if (it == m_indexById.constEnd())
        return;
    CustomizationItem &item = m_items[it.value()];
    item.liveStatus = status;
    item.liveDetail = detail;
    const QModelIndex idx = index(it.value());
    emit dataChanged(idx, idx, {LiveStatusRole, LiveDetailRole});
}

// --- ItemFilterProxyModel ---

ItemFilterProxyModel::ItemFilterProxyModel(QObject *parent) : QSortFilterProxyModel(parent) {
    m_collator.setCaseSensitivity(Qt::CaseInsensitive);
    m_collator.setNumericMode(true);
    setDynamicSortFilter(true);
    sort(0, Qt::AscendingOrder);

    auto onLayoutOrRows = [this] {
        rebuildSectionCounts();
        emit filterChanged();
    };
    connect(this, &QAbstractItemModel::rowsInserted, this, onLayoutOrRows);
    connect(this, &QAbstractItemModel::rowsRemoved, this, onLayoutOrRows);
    connect(this, &QAbstractItemModel::modelReset, this, onLayoutOrRows);
    connect(this, &QAbstractItemModel::layoutChanged, this, onLayoutOrRows);
}

QVariant ItemFilterProxyModel::data(const QModelIndex &index, int role) const {
    if (role == ItemListModel::SectionGroupKeyRole || role == ItemListModel::SectionGroupRole) {
        if (!index.isValid())
            return {};
        const auto *src = qobject_cast<const ItemListModel *>(sourceModel());
        const QModelIndex srcIdx = mapToSource(index);
        if (!src || !srcIdx.isValid() || srcIdx.row() < 0 || srcIdx.row() >= src->items().size())
            return {};
        const QString key = itemSectionGroupKey(src->items().at(srcIdx.row()), m_sortMode, m_groupingEnabled);
        return role == ItemListModel::SectionGroupKeyRole ? key : defaultSectionGroupLabel(key);
    }
    return QSortFilterProxyModel::data(index, role);
}

void ItemFilterProxyModel::setSearchText(const QString &text) {
    const QString trimmed = text.trimmed();
    if (m_search == trimmed)
        return;
    beginFilterChange();
    m_search = trimmed;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    rebuildSectionCounts();
    emit filterChanged();
}

void ItemFilterProxyModel::setPortabilityFilters(bool portable, bool personal, bool machineSpecific) {
    if (m_showPortable == portable && m_showPersonal == personal && m_showMachineSpecific == machineSpecific)
        return;
    beginFilterChange();
    m_showPortable = portable;
    m_showPersonal = personal;
    m_showMachineSpecific = machineSpecific;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    rebuildSectionCounts();
    emit filterChanged();
}

void ItemFilterProxyModel::setShowInactive(bool show) {
    if (m_showInactive == show)
        return;
    beginFilterChange();
    m_showInactive = show;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    rebuildSectionCounts();
    emit filterChanged();
}

void ItemFilterProxyModel::setShowIgnored(bool show) {
    if (m_showIgnored == show)
        return;
    beginFilterChange();
    m_showIgnored = show;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    rebuildSectionCounts();
    emit filterChanged();
}

void ItemFilterProxyModel::setCategoryFilter(const QString &category) {
    if (m_category == category)
        return;
    beginFilterChange();
    m_category = category;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    rebuildSectionCounts();
    emit filterChanged();
}

void ItemFilterProxyModel::setStatusFilter(const QString &status) {
    if (m_status == status)
        return;
    beginFilterChange();
    m_status = status;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    rebuildSectionCounts();
    emit filterChanged();
}

void ItemFilterProxyModel::setStackFilter(const QString &stackId) {
    if (m_stackId == stackId)
        return;
    beginFilterChange();
    m_stackId = stackId;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    rebuildSectionCounts();
    emit filterChanged();
}

void ItemFilterProxyModel::setSortConfig(SortMode mode, bool descending, bool groupingEnabled) {
    if (m_sortMode == mode && m_sortDescending == descending && m_groupingEnabled == groupingEnabled)
        return;
    const bool sortOrderChanged = (m_sortMode != mode || m_sortDescending != descending);
    m_sortMode = mode;
    m_sortDescending = descending;
    m_groupingEnabled = groupingEnabled;
    if (sortOrderChanged) {
        invalidate();
        sort(0, Qt::AscendingOrder);
    }
    rebuildSectionCounts();
    if (rowCount() > 0) {
        emit dataChanged(index(0, 0), index(rowCount() - 1, 0),
                         {ItemListModel::SectionGroupRole, ItemListModel::SectionGroupKeyRole});
    }
    emit filterChanged();
}

QString ItemFilterProxyModel::idAt(int row) const {
    if (row < 0 || row >= rowCount())
        return {};
    return data(index(row, 0), ItemListModel::ItemIdRole).toString();
}

int ItemFilterProxyModel::rowForId(const QString &id) const {
    for (int r = 0; r < rowCount(); ++r)
        if (data(index(r, 0), ItemListModel::ItemIdRole).toString() == id)
            return r;
    return -1;
}

int ItemFilterProxyModel::sectionCount(const QString &sectionKey) const {
    return m_sectionCounts.value(sectionKey, 0);
}

QStringList ItemFilterProxyModel::visibleIds() const {
    QStringList ids;
    ids.reserve(rowCount());
    for (int r = 0; r < rowCount(); ++r)
        ids << data(index(r, 0), ItemListModel::ItemIdRole).toString();
    return ids;
}

bool ItemFilterProxyModel::filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const {
    const auto *src = qobject_cast<const ItemListModel *>(sourceModel());
    if (!src || sourceParent.isValid() || sourceRow < 0 || sourceRow >= src->items().size())
        return false;
    const CustomizationItem &item = src->items().at(sourceRow);

    switch (item.portability) {
    case Portability::Portable:
        if (!m_showPortable) return false;
        break;
    case Portability::Personal:
        if (!m_showPersonal) return false;
        break;
    case Portability::MachineSpecific:
        if (!m_showMachineSpecific) return false;
        break;
    }

    if (!m_showInactive && !item.active)
        return false;

    if (!m_showIgnored && item.ignored)
        return false;

    if (!m_category.isEmpty() && item.category != m_category)
        return false;

    if (!m_status.isEmpty() && liveStatusToString(item.liveStatus) != m_status)
        return false;

    if (!m_stackId.isEmpty() && !item.stackIds.contains(m_stackId))
        return false;

    if (!m_search.isEmpty()) {
        const QStringList terms = m_search.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
        const QString group = item.details.value(QStringLiteral("group")).toString();

        auto listContains = [](const QStringList &list, const QString &term) {
            for (const QString &s : list)
                if (s.contains(term, Qt::CaseInsensitive))
                    return true;
            return false;
        };

        for (const QString &term : terms) {
            const auto contains = [&](const QString &s) { return s.contains(term, Qt::CaseInsensitive); };
            const bool matched = contains(item.name) || contains(item.id) || contains(item.category)
                                 || contains(item.subcategory) || contains(item.description)
                                 || contains(item.source.url) || contains(item.source.repo)
                                 || contains(item.source.version) || contains(item.source.stock)
                                 || contains(item.source.current) || contains(item.liveDetail)
                                 || contains(item.reinstall.notes) || contains(item.uninstall.notes)
                                 || contains(item.userNote) || contains(item.plainSummary)
                                 || contains(group) || listContains(item.paths, term)
                                 || listContains(item.reinstall.commands, term)
                                 || listContains(item.uninstall.commands, term)
                                 || listContains(item.stackIds, term);
            if (!matched)
                return false;
        }
    }

    return true;
}

bool ItemFilterProxyModel::lessThan(const QModelIndex &sourceLeft, const QModelIndex &sourceRight) const {
    const auto *src = qobject_cast<const ItemListModel *>(sourceModel());
    if (!src || !sourceLeft.isValid() || !sourceRight.isValid())
        return false;
    const int l = sourceLeft.row();
    const int r = sourceRight.row();
    if (l < 0 || l >= src->items().size() || r < 0 || r >= src->items().size())
        return false;
    return itemLessThan(src->items().at(l), src->items().at(r), m_sortMode, m_sortDescending, m_collator);
}

void ItemFilterProxyModel::rebuildSectionCounts() {
    m_sectionCounts.clear();
    const auto *src = qobject_cast<const ItemListModel *>(sourceModel());
    if (!src || !m_groupingEnabled)
        return;
    const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
    const int rows = rowCount();
    for (int r = 0; r < rows; ++r) {
        const QModelIndex srcIdx = mapToSource(index(r, 0));
        if (!srcIdx.isValid() || srcIdx.row() < 0 || srcIdx.row() >= src->items().size())
            continue;
        const QString key = itemSectionGroupKey(src->items().at(srcIdx.row()), m_sortMode, true, nowUtc);
        if (!key.isEmpty())
            m_sectionCounts[key] += 1;
    }
}

// --- StackListModel ---

StackListModel::StackListModel(QObject *parent) : QAbstractListModel(parent) {}

int StackListModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : m_stacks.size();
}

QVariant StackListModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= m_stacks.size())
        return {};
    const CompositeStack &st = m_stacks.at(index.row());
    switch (role) {
    case StackIdRole:
    case ItemIdRole: return st.id;
    case NameRole: return st.name;
    case SummaryRole:
    case DescriptionRole: return st.summary;
    case PortabilityRole: return portabilityToString(st.portability);
    case LiveStatusRole: return liveStatusToString(st.liveStatus);
    case MemberCountRole: return st.totalMemberCount;
    case InstalledMemberCountRole: return st.installedMemberCount;
    case SubtitleRole:
        return st.totalMemberCount > 0
                   ? QStringLiteral("stack · %1/%2").arg(st.installedMemberCount).arg(st.totalMemberCount)
                   : QStringLiteral("stack");
    case CheckedRole: return m_checkedIds.contains(st.id);
    case WalkthroughDecisionRole: return m_decisions.value(st.id, QStringLiteral("pending"));
    case InstallSupportedRole: return !st.reinstallCommands.isEmpty() || !st.memberIds.isEmpty();
    case UninstallSupportedRole: return !st.uninstallCommands.isEmpty() || !st.memberIds.isEmpty();
    case RequiresElevationRole: return true;
    case HasWarningsRole: return !st.warnings.isEmpty();
    case IsStackRole: return true;
    case HasHighRiskWarningRole: return stackHasHighRiskWarning(st);
    case MachineCreatedAtRole: return formatIsoTimestamp(st.earliestMachineCreatedAt);
    case MachineModifiedAtRole: return formatIsoTimestamp(st.latestMachineModifiedAt);
    case MachineModifiedEpochRole:
        return st.latestMachineModifiedAt.isValid() ? st.latestMachineModifiedAt.toSecsSinceEpoch() : qint64(0);
    case ManifestUpdatedAtRole: return formatIsoTimestamp(st.latestManifestUpdatedAt);
    case ManifestUpdatedEpochRole:
        return st.latestManifestUpdatedAt.isValid() ? st.latestManifestUpdatedAt.toSecsSinceEpoch() : qint64(0);
    case DriftDirectionRole: return st.driftDirection;
    case ManifestIndexRole: return st.manifestIndex;
    case SectionGroupRole: return QString();
    case SectionGroupKeyRole: return QString();
    }
    return {};
}

QHash<int, QByteArray> StackListModel::roleNames() const {
    return {
        {StackIdRole, "stackId"},
        {ItemIdRole, "itemId"},
        {NameRole, "name"},
        {SummaryRole, "summary"},
        {DescriptionRole, "description"},
        {PortabilityRole, "portability"},
        {LiveStatusRole, "liveStatus"},
        {MemberCountRole, "memberCount"},
        {InstalledMemberCountRole, "installedMemberCount"},
        {SubtitleRole, "subtitle"},
        {CheckedRole, "checked"},
        {WalkthroughDecisionRole, "walkthroughDecision"},
        {InstallSupportedRole, "installSupported"},
        {UninstallSupportedRole, "uninstallSupported"},
        {RequiresElevationRole, "requiresElevation"},
        {HasWarningsRole, "hasWarnings"},
        {IsStackRole, "isStack"},
        {HasHighRiskWarningRole, "hasHighRiskWarning"},
        {MachineCreatedAtRole, "machineCreatedAt"},
        {MachineModifiedAtRole, "machineModifiedAt"},
        {MachineModifiedEpochRole, "machineModifiedEpoch"},
        {ManifestUpdatedAtRole, "manifestUpdatedAt"},
        {ManifestUpdatedEpochRole, "manifestUpdatedEpoch"},
        {DriftDirectionRole, "driftDirection"},
        {ManifestIndexRole, "manifestIndex"},
        {SectionGroupRole, "sectionGroup"},
        {SectionGroupKeyRole, "sectionGroupKey"},
    };
}

void StackListModel::setStacks(const QList<CompositeStack> &stacks) {
    beginResetModel();
    m_stacks = stacks;
    m_indexById.clear();
    m_indexById.reserve(m_stacks.size());
    for (int i = 0; i < m_stacks.size(); ++i)
        m_indexById.insert(m_stacks.at(i).id, i);
    endResetModel();
}

const CompositeStack *StackListModel::findById(const QString &id) const {
    const auto it = m_indexById.constFind(id);
    return it == m_indexById.constEnd() ? nullptr : &m_stacks.at(it.value());
}

void StackListModel::setCheckedIds(const QSet<QString> &ids) {
    if (m_checkedIds == ids)
        return;
    m_checkedIds = ids;
    if (!m_stacks.isEmpty())
        emit dataChanged(index(0), index(m_stacks.size() - 1), {CheckedRole});
}

void StackListModel::setWalkthroughDecisions(const QHash<QString, QString> &decisions) {
    m_decisions = decisions;
    if (!m_stacks.isEmpty())
        emit dataChanged(index(0), index(m_stacks.size() - 1), {WalkthroughDecisionRole});
}

// --- StackFilterProxyModel ---

StackFilterProxyModel::StackFilterProxyModel(QObject *parent) : QSortFilterProxyModel(parent) {
    m_collator.setCaseSensitivity(Qt::CaseInsensitive);
    m_collator.setNumericMode(true);
    setDynamicSortFilter(true);
    sort(0, Qt::AscendingOrder);

    auto onLayoutOrRows = [this] {
        rebuildSectionCounts();
        emit filterChanged();
    };
    connect(this, &QAbstractItemModel::rowsInserted, this, onLayoutOrRows);
    connect(this, &QAbstractItemModel::rowsRemoved, this, onLayoutOrRows);
    connect(this, &QAbstractItemModel::modelReset, this, onLayoutOrRows);
    connect(this, &QAbstractItemModel::layoutChanged, this, onLayoutOrRows);
}

QVariant StackFilterProxyModel::data(const QModelIndex &index, int role) const {
    if (role == StackListModel::SectionGroupKeyRole || role == StackListModel::SectionGroupRole) {
        if (!index.isValid())
            return {};
        const auto *src = qobject_cast<const StackListModel *>(sourceModel());
        const QModelIndex srcIdx = mapToSource(index);
        if (!src || !srcIdx.isValid() || srcIdx.row() < 0 || srcIdx.row() >= src->stacks().size())
            return {};
        const QString key = stackSectionGroupKey(src->stacks().at(srcIdx.row()), m_sortMode, m_groupingEnabled);
        return role == StackListModel::SectionGroupKeyRole ? key : defaultSectionGroupLabel(key);
    }
    return QSortFilterProxyModel::data(index, role);
}

void StackFilterProxyModel::setSearchText(const QString &text) {
    const QString trimmed = text.trimmed();
    if (m_search == trimmed)
        return;
    beginFilterChange();
    m_search = trimmed;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    rebuildSectionCounts();
    emit filterChanged();
}

void StackFilterProxyModel::setPortabilityFilters(bool portable, bool personal, bool machineSpecific) {
    if (m_showPortable == portable && m_showPersonal == personal && m_showMachineSpecific == machineSpecific)
        return;
    beginFilterChange();
    m_showPortable = portable;
    m_showPersonal = personal;
    m_showMachineSpecific = machineSpecific;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    rebuildSectionCounts();
    emit filterChanged();
}

void StackFilterProxyModel::setStatusFilter(const QString &status) {
    if (m_status == status)
        return;
    beginFilterChange();
    m_status = status;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    rebuildSectionCounts();
    emit filterChanged();
}

void StackFilterProxyModel::setItemsModel(const ItemListModel *itemsModel) {
    if (m_itemsModel == itemsModel)
        return;
    beginFilterChange();
    m_itemsModel = itemsModel;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    rebuildSectionCounts();
    emit filterChanged();
}

void StackFilterProxyModel::setSortConfig(SortMode mode, bool descending, bool groupingEnabled) {
    if (m_sortMode == mode && m_sortDescending == descending && m_groupingEnabled == groupingEnabled)
        return;
    const bool sortOrderChanged = (m_sortMode != mode || m_sortDescending != descending);
    m_sortMode = mode;
    m_sortDescending = descending;
    m_groupingEnabled = groupingEnabled;
    if (sortOrderChanged) {
        invalidate();
        sort(0, Qt::AscendingOrder);
    }
    rebuildSectionCounts();
    if (rowCount() > 0) {
        emit dataChanged(index(0, 0), index(rowCount() - 1, 0),
                         {StackListModel::SectionGroupRole, StackListModel::SectionGroupKeyRole});
    }
    emit filterChanged();
}

QString StackFilterProxyModel::idAt(int row) const {
    if (row < 0 || row >= rowCount())
        return {};
    return data(index(row, 0), StackListModel::StackIdRole).toString();
}

int StackFilterProxyModel::rowForId(const QString &id) const {
    for (int r = 0; r < rowCount(); ++r)
        if (data(index(r, 0), StackListModel::StackIdRole).toString() == id)
            return r;
    return -1;
}

int StackFilterProxyModel::sectionCount(const QString &sectionKey) const {
    return m_sectionCounts.value(sectionKey, 0);
}

QStringList StackFilterProxyModel::visibleIds() const {
    QStringList ids;
    ids.reserve(rowCount());
    for (int r = 0; r < rowCount(); ++r)
        ids << data(index(r, 0), StackListModel::StackIdRole).toString();
    return ids;
}

bool StackFilterProxyModel::filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const {
    const auto *src = qobject_cast<const StackListModel *>(sourceModel());
    if (!src || sourceParent.isValid() || sourceRow < 0 || sourceRow >= src->stacks().size())
        return false;
    const CompositeStack &st = src->stacks().at(sourceRow);

    switch (st.portability) {
    case Portability::Portable:
        if (!m_showPortable) return false;
        break;
    case Portability::Personal:
        if (!m_showPersonal) return false;
        break;
    case Portability::MachineSpecific:
        if (!m_showMachineSpecific) return false;
        break;
    }

    if (!m_status.isEmpty() && liveStatusToString(st.liveStatus) != m_status)
        return false;

    if (!m_search.isEmpty()) {
        const QStringList terms = m_search.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
        auto listContains = [](const QStringList &list, const QString &term) {
            for (const QString &s : list)
                if (s.contains(term, Qt::CaseInsensitive))
                    return true;
            return false;
        };

        for (const QString &term : terms) {
            bool matched = st.name.contains(term, Qt::CaseInsensitive)
                           || st.summary.contains(term, Qt::CaseInsensitive)
                           || st.id.contains(term, Qt::CaseInsensitive)
                           || listContains(st.memberIds, term)
                           || listContains(st.detectPaths, term)
                           || listContains(st.reinstallCommands, term)
                           || listContains(st.uninstallCommands, term);
            if (!matched && m_itemsModel) {
                for (const QString &mid : st.memberIds) {
                    if (const CustomizationItem *member = m_itemsModel->findById(mid)) {
                        if (member->name.contains(term, Qt::CaseInsensitive)
                            || member->category.contains(term, Qt::CaseInsensitive)
                            || member->description.contains(term, Qt::CaseInsensitive)) {
                            matched = true;
                            break;
                        }
                    }
                }
            }
            if (!matched)
                return false;
        }
    }

    return true;
}

bool StackFilterProxyModel::lessThan(const QModelIndex &sourceLeft, const QModelIndex &sourceRight) const {
    const auto *src = qobject_cast<const StackListModel *>(sourceModel());
    if (!src || !sourceLeft.isValid() || !sourceRight.isValid())
        return false;
    const int l = sourceLeft.row();
    const int r = sourceRight.row();
    if (l < 0 || l >= src->stacks().size() || r < 0 || r >= src->stacks().size())
        return false;
    return stackLessThan(src->stacks().at(l), src->stacks().at(r), m_sortMode, m_sortDescending, m_collator);
}

void StackFilterProxyModel::rebuildSectionCounts() {
    m_sectionCounts.clear();
    const auto *src = qobject_cast<const StackListModel *>(sourceModel());
    if (!src || !m_groupingEnabled)
        return;
    const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
    const int rows = rowCount();
    for (int r = 0; r < rows; ++r) {
        const QModelIndex srcIdx = mapToSource(index(r, 0));
        if (!srcIdx.isValid() || srcIdx.row() < 0 || srcIdx.row() >= src->stacks().size())
            continue;
        const QString key = stackSectionGroupKey(src->stacks().at(srcIdx.row()), m_sortMode, true, nowUtc);
        if (!key.isEmpty())
            m_sectionCounts[key] += 1;
    }
}

// --- WalkthroughListModel ---

WalkthroughListModel::WalkthroughListModel(QObject *parent) : QAbstractListModel(parent) {}

int WalkthroughListModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : m_entries.size();
}

QVariant WalkthroughListModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= m_entries.size())
        return {};
    const WalkthroughEntry &e = m_entries.at(index.row());
    switch (role) {
    case EntryIdRole: return e.id;
    case IsStackRole: return e.isStack;
    case NameRole: return e.name;
    case SubtitleRole: return e.subtitle;
    case CategoryRole: return e.category;
    case PortabilityRole: return portabilityToString(e.portability);
    case LiveStatusRole: return liveStatusToString(e.liveStatus);
    case DecisionRole: return e.decision;
    case ManualOnlyRole: return e.manualOnly;
    }
    return {};
}

QHash<int, QByteArray> WalkthroughListModel::roleNames() const {
    return {
        {EntryIdRole, "entryId"},
        {IsStackRole, "isStack"},
        {NameRole, "name"},
        {SubtitleRole, "subtitle"},
        {CategoryRole, "category"},
        {PortabilityRole, "portability"},
        {LiveStatusRole, "liveStatus"},
        {DecisionRole, "decision"},
        {ManualOnlyRole, "manualOnly"},
    };
}

void WalkthroughListModel::setEntries(const QList<WalkthroughEntry> &entries) {
    beginResetModel();
    m_entries = entries;
    endResetModel();
    emit entriesChanged();
}

void WalkthroughListModel::setDecision(int index, const QString &decision) {
    if (index < 0 || index >= m_entries.size())
        return;
    if (m_entries[index].decision == decision)
        return;
    m_entries[index].decision = decision;
    const QModelIndex idx = this->index(index);
    emit dataChanged(idx, idx, {DecisionRole});
}

void WalkthroughListModel::markResolvedByIds(const QSet<QString> &ids) {
    if (ids.isEmpty() || m_entries.isEmpty())
        return;
    for (int i = 0; i < m_entries.size(); ++i) {
        if (!m_entries[i].isStack && ids.contains(m_entries[i].id) && m_entries[i].decision == QLatin1String("pending")) {
            m_entries[i].decision = QStringLiteral("resolved");
            const QModelIndex idx = index(i);
            emit dataChanged(idx, idx, {DecisionRole});
        }
    }
}

} // namespace omakit
