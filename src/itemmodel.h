#pragma once

// Qt item models backing Omakit's left pane (Items, Composite Stacks, and
// Walkthrough progress checklist) with zero-lag QSortFilterProxyModel filtering,
// multi-mode sorting, and sticky ListView.section grouping.

#include "types.h"

#include <QAbstractListModel>
#include <QCollator>
#include <QDateTime>
#include <QHash>
#include <QSet>
#include <QSortFilterProxyModel>

namespace omakit {

// Shared sorting & section-grouping helpers used by both QML proxy models and CLI.
QString timeBucketKey(const QDateTime &dtUtc, const QDateTime &nowUtc = QDateTime::currentDateTimeUtc());
int liveStatusPriority(LiveStatus status);
int itemRiskTier(const CustomizationItem &item);
QString riskTierKey(int tier);
QString itemSectionGroupKey(const CustomizationItem &item, SortMode mode, bool groupingEnabled,
                            const QDateTime &nowUtc = QDateTime::currentDateTimeUtc());
QString stackSectionGroupKey(const CompositeStack &stack, SortMode mode, bool groupingEnabled,
                             const QDateTime &nowUtc = QDateTime::currentDateTimeUtc());
QString defaultSectionGroupLabel(const QString &groupKey);
bool itemLessThan(const CustomizationItem &a, const CustomizationItem &b, SortMode mode, bool descending,
                  const QCollator &collator);
bool stackLessThan(const CompositeStack &a, const CompositeStack &b, SortMode mode, bool descending,
                   const QCollator &collator);
void sortItems(QList<CustomizationItem> &items, SortMode mode, bool descending);
void sortStacks(QList<CompositeStack> &stacks, SortMode mode, bool descending);

class ItemListModel : public QAbstractListModel {
    Q_OBJECT

public:
    enum Roles {
        ItemIdRole = Qt::UserRole + 1,
        NameRole,
        CategoryRole,
        SubcategoryRole,
        DescriptionRole,
        PortabilityRole,
        ManifestStatusRole,
        LiveStatusRole,
        LiveDetailRole,
        ActiveRole,
        InstallSupportedRole,
        UninstallSupportedRole,
        RequiresElevationRole,
        SubtitleRole,
        CheckedRole,
        WalkthroughDecisionRole,
        SourceUrlRole,
        SourceCommitRole,
        VersionRole,
        HasWarningsRole,
        IsStackRole,
        HasHighRiskWarningRole,
        SourceTypeRole,
        SourceRepoRole,
        StockValueRole,
        CurrentValueRole,
        MachineCreatedAtRole,
        MachineModifiedAtRole,
        MachineModifiedEpochRole,
        MachineTimestampSourceRole,
        ManifestAddedAtRole,
        ManifestUpdatedAtRole,
        ManifestUpdatedEpochRole,
        UpstreamCommitAtRole,
        DriftDirectionRole,
        InstallDateRole,
        GroupRole,
        ScheduleRole,
        ExecStartRole,
        StackIdsRole,
        DiffStockPathRole,
        ManifestIndexRole,
        SectionGroupRole,
        SectionGroupKeyRole,
        PlainSummaryRole,
        UserNoteRole,
        IgnoredRole,
        PortabilityOverrideRole,
        LastAppliedAtRole,
        LastAppliedActionRole,
        LastBackupIdRole,
        DiffAddedLinesRole,
        DiffRemovedLinesRole,
        LiveDiffAddedLinesRole,
        LiveDiffRemovedLinesRole,
    };
    Q_ENUM(Roles)

    explicit ItemListModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setItems(const QList<CustomizationItem> &items);
    const QList<CustomizationItem> &items() const { return m_items; }
    const CustomizationItem *findById(const QString &id) const;

    void setCheckedIds(const QSet<QString> &ids);
    void setWalkthroughDecisions(const QHash<QString, QString> &decisions);
    void updateItemLiveStatus(const QString &id, LiveStatus status, const QString &detail = {});

    static QString formatSubtitle(const CustomizationItem &item);

private:
    QList<CustomizationItem> m_items;
    QHash<QString, int> m_indexById;
    QSet<QString> m_checkedIds;
    QHash<QString, QString> m_decisions;
};

class ItemFilterProxyModel : public QSortFilterProxyModel {
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY filterChanged)

public:
    explicit ItemFilterProxyModel(QObject *parent = nullptr);

    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;

    void setSearchText(const QString &text);
    void setPortabilityFilters(bool portable, bool personal, bool machineSpecific);
    void setShowInactive(bool show);
    void setShowIgnored(bool show);
    void setCategoryFilter(const QString &category);
    void setStatusFilter(const QString &status);
    void setStackFilter(const QString &stackId);

    void setSortConfig(SortMode mode, bool descending, bool groupingEnabled);
    SortMode sortMode() const { return m_sortMode; }
    bool sortDescending() const { return m_sortDescending; }
    bool groupingEnabled() const { return m_groupingEnabled; }

    Q_INVOKABLE QString idAt(int row) const;
    Q_INVOKABLE int rowForId(const QString &id) const;
    Q_INVOKABLE int sectionCount(const QString &sectionKey) const;
    QStringList visibleIds() const;

signals:
    void filterChanged();

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;
    bool lessThan(const QModelIndex &sourceLeft, const QModelIndex &sourceRight) const override;

private:
    void rebuildSectionCounts();

    QString m_search;
    bool m_showPortable = true;
    bool m_showPersonal = true;
    bool m_showMachineSpecific = true;
    bool m_showInactive = false;
    bool m_showIgnored = false;
    QString m_category;
    QString m_status;
    QString m_stackId;

    SortMode m_sortMode = SortMode::MachineModified;
    bool m_sortDescending = true;
    bool m_groupingEnabled = true;
    QCollator m_collator;
    QHash<QString, int> m_sectionCounts;
};

class StackListModel : public QAbstractListModel {
    Q_OBJECT

public:
    enum Roles {
        StackIdRole = Qt::UserRole + 1,
        ItemIdRole,
        NameRole,
        SummaryRole,
        DescriptionRole,
        PortabilityRole,
        LiveStatusRole,
        MemberCountRole,
        InstalledMemberCountRole,
        SubtitleRole,
        CheckedRole,
        WalkthroughDecisionRole,
        InstallSupportedRole,
        UninstallSupportedRole,
        RequiresElevationRole,
        HasWarningsRole,
        IsStackRole,
        HasHighRiskWarningRole,
        MachineCreatedAtRole,
        MachineModifiedAtRole,
        MachineModifiedEpochRole,
        ManifestUpdatedAtRole,
        ManifestUpdatedEpochRole,
        DriftDirectionRole,
        ManifestIndexRole,
        SectionGroupRole,
        SectionGroupKeyRole,
    };
    Q_ENUM(Roles)

    explicit StackListModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setStacks(const QList<CompositeStack> &stacks);
    const QList<CompositeStack> &stacks() const { return m_stacks; }
    const CompositeStack *findById(const QString &id) const;

    void setCheckedIds(const QSet<QString> &ids);
    void setWalkthroughDecisions(const QHash<QString, QString> &decisions);

private:
    QList<CompositeStack> m_stacks;
    QHash<QString, int> m_indexById;
    QSet<QString> m_checkedIds;
    QHash<QString, QString> m_decisions;
};

class StackFilterProxyModel : public QSortFilterProxyModel {
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY filterChanged)

public:
    explicit StackFilterProxyModel(QObject *parent = nullptr);

    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;

    void setSearchText(const QString &text);
    void setPortabilityFilters(bool portable, bool personal, bool machineSpecific);
    void setStatusFilter(const QString &status);
    void setItemsModel(const ItemListModel *itemsModel);

    void setSortConfig(SortMode mode, bool descending, bool groupingEnabled);
    SortMode sortMode() const { return m_sortMode; }
    bool sortDescending() const { return m_sortDescending; }
    bool groupingEnabled() const { return m_groupingEnabled; }

    Q_INVOKABLE QString idAt(int row) const;
    Q_INVOKABLE int rowForId(const QString &id) const;
    Q_INVOKABLE int sectionCount(const QString &sectionKey) const;
    QStringList visibleIds() const;

signals:
    void filterChanged();

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;
    bool lessThan(const QModelIndex &sourceLeft, const QModelIndex &sourceRight) const override;

private:
    void rebuildSectionCounts();

    QString m_search;
    bool m_showPortable = true;
    bool m_showPersonal = true;
    bool m_showMachineSpecific = true;
    QString m_status;
    const ItemListModel *m_itemsModel = nullptr;

    SortMode m_sortMode = SortMode::MachineModified;
    bool m_sortDescending = true;
    bool m_groupingEnabled = true;
    QCollator m_collator;
    QHash<QString, int> m_sectionCounts;
};

struct WalkthroughEntry {
    QString id;
    bool isStack = false;
    QString name;
    QString subtitle;
    QString category;
    Portability portability = Portability::Portable;
    LiveStatus liveStatus = LiveStatus::Unknown;
    QString decision = QStringLiteral("pending"); // pending | queued | skipped | resolved
    bool manualOnly = false;
    QStringList memberIds;
};

class WalkthroughListModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY entriesChanged)

public:
    enum Roles {
        EntryIdRole = Qt::UserRole + 1,
        IsStackRole,
        NameRole,
        SubtitleRole,
        CategoryRole,
        PortabilityRole,
        LiveStatusRole,
        DecisionRole,
        ManualOnlyRole,
    };
    Q_ENUM(Roles)

    explicit WalkthroughListModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setEntries(const QList<WalkthroughEntry> &entries);
    const QList<WalkthroughEntry> &entries() const { return m_entries; }
    void setDecision(int index, const QString &decision);
    void markResolvedByIds(const QSet<QString> &ids);

signals:
    void entriesChanged();

private:
    QList<WalkthroughEntry> m_entries;
};

} // namespace omakit
