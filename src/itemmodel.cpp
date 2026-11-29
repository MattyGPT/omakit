#include "itemmodel.h"

namespace omakit {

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

ItemFilterProxyModel::ItemFilterProxyModel(QObject *parent) : QSortFilterProxyModel(parent) {
    setDynamicSortFilter(true);
    connect(this, &QAbstractItemModel::rowsInserted, this, &ItemFilterProxyModel::filterChanged);
    connect(this, &QAbstractItemModel::rowsRemoved, this, &ItemFilterProxyModel::filterChanged);
    connect(this, &QAbstractItemModel::modelReset, this, &ItemFilterProxyModel::filterChanged);
}

void ItemFilterProxyModel::setSearchText(const QString &text) {
    const QString trimmed = text.trimmed();
    if (m_search == trimmed)
        return;
    beginFilterChange();
    m_search = trimmed;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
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
    emit filterChanged();
}

void ItemFilterProxyModel::setShowInactive(bool show) {
    if (m_showInactive == show)
        return;
    beginFilterChange();
    m_showInactive = show;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    emit filterChanged();
}

void ItemFilterProxyModel::setCategoryFilter(const QString &category) {
    if (m_category == category)
        return;
    beginFilterChange();
    m_category = category;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    emit filterChanged();
}

void ItemFilterProxyModel::setStatusFilter(const QString &status) {
    if (m_status == status)
        return;
    beginFilterChange();
    m_status = status;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    emit filterChanged();
}

void ItemFilterProxyModel::setStackFilter(const QString &stackId) {
    if (m_stackId == stackId)
        return;
    beginFilterChange();
    m_stackId = stackId;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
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

StackFilterProxyModel::StackFilterProxyModel(QObject *parent) : QSortFilterProxyModel(parent) {
    setDynamicSortFilter(true);
    connect(this, &QAbstractItemModel::rowsInserted, this, &StackFilterProxyModel::filterChanged);
    connect(this, &QAbstractItemModel::rowsRemoved, this, &StackFilterProxyModel::filterChanged);
    connect(this, &QAbstractItemModel::modelReset, this, &StackFilterProxyModel::filterChanged);
}

void StackFilterProxyModel::setSearchText(const QString &text) {
    const QString trimmed = text.trimmed();
    if (m_search == trimmed)
        return;
    beginFilterChange();
    m_search = trimmed;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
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
    emit filterChanged();
}

void StackFilterProxyModel::setStatusFilter(const QString &status) {
    if (m_status == status)
        return;
    beginFilterChange();
    m_status = status;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    emit filterChanged();
}

void StackFilterProxyModel::setItemsModel(const ItemListModel *itemsModel) {
    if (m_itemsModel == itemsModel)
        return;
    beginFilterChange();
    m_itemsModel = itemsModel;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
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
