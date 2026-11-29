#pragma once

// Qt item models backing Omakit's left pane (Items, Composite Stacks, and
// Walkthrough progress checklist) with zero-lag QSortFilterProxyModel filtering.

#include "types.h"

#include <QAbstractListModel>
#include <QHash>
#include <QSet>
#include <QSortFilterProxyModel>

namespace omakit {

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

    void setSearchText(const QString &text);
    void setPortabilityFilters(bool portable, bool personal, bool machineSpecific);
    void setShowInactive(bool show);
    void setCategoryFilter(const QString &category);
    void setStatusFilter(const QString &status);
    void setStackFilter(const QString &stackId);

    Q_INVOKABLE QString idAt(int row) const;
    Q_INVOKABLE int rowForId(const QString &id) const;
    QStringList visibleIds() const;

signals:
    void filterChanged();

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;

private:
    QString m_search;
    bool m_showPortable = true;
    bool m_showPersonal = true;
    bool m_showMachineSpecific = true;
    bool m_showInactive = false;
    QString m_category;
    QString m_status;
    QString m_stackId;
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

    void setSearchText(const QString &text);
    void setPortabilityFilters(bool portable, bool personal, bool machineSpecific);
    void setStatusFilter(const QString &status);
    void setItemsModel(const ItemListModel *itemsModel);

    Q_INVOKABLE QString idAt(int row) const;
    Q_INVOKABLE int rowForId(const QString &id) const;
    QStringList visibleIds() const;

signals:
    void filterChanged();

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;

private:
    QString m_search;
    bool m_showPortable = true;
    bool m_showPersonal = true;
    bool m_showMachineSpecific = true;
    QString m_status;
    const ItemListModel *m_itemsModel = nullptr;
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
