#include "cli.h"

#include "actionplanner.h"
#include "backupmanager.h"
#include "bundlemanager.h"
#include "itemmodel.h"
#include "livereconciler.h"
#include "manifeststore.h"
#include "skill_text.h"
#include "statestore.h"
#include "systemscanner.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTextStream>

namespace omakit {
namespace {

struct ScopedTempDirCleanup {
    QString dir;
    ~ScopedTempDirCleanup() {
        if (!dir.isEmpty())
            QDir(dir).removeRecursively();
    }
};

void printUsage(QTextStream &out) {
    out << "Omakit — inspect, recreate, and safely revert Omarchy customizations\n\n"
        << "Usage:\n"
        << "  omakit [open] [--search <query>] [manifest.json | bundle.omakit-bundle.tar.zst]\n"
        << "  omakit scan [--json] [--output <file>] [--portability portable|machine-specific|personal|all]\n"
        << "              [--category <cat>] [--status <status>] [--sort <mode>] [--reverse] [--group <mode>]\n"
        << "  omakit diff <manifest.json|bundle.tar.zst> [--json] [--check] [--portability ...] [--category <cat>]\n"
        << "              [--status <status>] [--sort <mode>] [--reverse] [--group <mode>]\n"
        << "  omakit show <id> [--manifest <file>] [--json]\n"
        << "  omakit plan <install|uninstall|disable|restore_stock> <id...> [--manifest <file>] [--json]\n"
        << "  omakit export <out.json> [--include-personal] [--include-machine] [--embed-payloads] [--json]\n"
        << "  omakit bundle export <out.omakit-bundle.tar.zst> [--include-personal] [--include-machine] [--json]\n"
        << "  omakit bundle inspect <file.omakit-bundle.tar.zst> [--json]\n"
        << "  omakit pull <manifest.json> [--item <id> | --all] [--write | --output <file>] [--json]\n"
        << "  omakit history [--limit <N>] [--json]\n"
        << "  omakit backups [--json] [--prune --keep <N> [--days <D>]]\n"
        << "  omakit restore <backup-id> [--diff] [--yes] [--json]\n"
        << "  omakit skill install\n"
        << "  omakit --version | --help\n\n"
        << "Sort modes: machine_modified, machine_added, manifest_updated, manifest_order, status, category, name, risk, source\n"
        << "Group modes: auto, none, time, status, category, risk, source\n";
}

bool isValidSortModeArg(const QString &s) {
    const QString low = s.trimmed().toLower();
    static const QSet<QString> kValid{
        QStringLiteral("machine_modified"), QStringLiteral("modified"),
        QStringLiteral("machine_added"),    QStringLiteral("added"),
        QStringLiteral("installed"),        QStringLiteral("manifest_updated"),
        QStringLiteral("manifest_modified"), QStringLiteral("manifest_order"),
        QStringLiteral("order"),            QStringLiteral("default"),
        QStringLiteral("status"),           QStringLiteral("drift"),
        QStringLiteral("category"),         QStringLiteral("name"),
        QStringLiteral("risk"),             QStringLiteral("safety"),
        QStringLiteral("source"),           QStringLiteral("origin"),
    };
    return kValid.contains(low);
}

bool isValidGroupModeArg(const QString &s) {
    const QString low = s.trimmed().toLower();
    static const QSet<QString> kValid{
        QStringLiteral("auto"),     QStringLiteral("none"), QStringLiteral("time"),
        QStringLiteral("status"),   QStringLiteral("category"), QStringLiteral("risk"),
        QStringLiteral("source"),
    };
    return kValid.contains(low);
}

QString computeCliGroupKey(const CustomizationItem &it, SortMode sortMode, const QString &groupArg,
                           const QDateTime &nowUtc) {
    const QString g = groupArg.trimmed().toLower();
    if (g.isEmpty() || g == QLatin1String("none"))
        return {};
    if (g == QLatin1String("auto"))
        return itemSectionGroupKey(it, sortMode, true, nowUtc);
    if (g == QLatin1String("time")) {
        const SortMode tm = sortModeIsChronological(sortMode) ? sortMode : SortMode::MachineModified;
        return itemSectionGroupKey(it, tm, true, nowUtc);
    }
    if (g == QLatin1String("status"))
        return itemSectionGroupKey(it, SortMode::Status, true, nowUtc);
    if (g == QLatin1String("category"))
        return itemSectionGroupKey(it, SortMode::Category, true, nowUtc);
    if (g == QLatin1String("risk"))
        return itemSectionGroupKey(it, SortMode::Risk, true, nowUtc);
    if (g == QLatin1String("source"))
        return itemSectionGroupKey(it, SortMode::Source, true, nowUtc);
    return {};
}

bool portabilityMatchesFilter(Portability p, const QString &filter) {
    if (filter.isEmpty() || filter == QLatin1String("all"))
        return true;
    return portabilityToString(p) == filter;
}

int cmdScan(const QStringList &args, const SystemPaths &paths) {
    QTextStream out(stdout);
    QTextStream err(stderr);

    bool jsonMode = false;
    QString outputPath;
    QString portabilityFilter = QStringLiteral("all");
    QString categoryFilter;
    QString statusFilter;
    QString sortArg;
    bool reverse = false;
    QString groupArg;

    for (int i = 0; i < args.size(); ++i) {
        const QString &a = args.at(i);
        if (a == QLatin1String("--json")) {
            jsonMode = true;
        } else if (a == QLatin1String("--output") && i + 1 < args.size()) {
            outputPath = args.at(++i);
        } else if (a == QLatin1String("--portability") && i + 1 < args.size()) {
            portabilityFilter = args.at(++i);
        } else if (a == QLatin1String("--category") && i + 1 < args.size()) {
            categoryFilter = args.at(++i);
        } else if (a == QLatin1String("--status") && i + 1 < args.size()) {
            statusFilter = args.at(++i);
        } else if (a == QLatin1String("--sort") && i + 1 < args.size()) {
            sortArg = args.at(++i);
            if (!isValidSortModeArg(sortArg)) {
                err << "omakit scan: invalid sort mode: " << sortArg << "\n";
                return 1;
            }
        } else if (a == QLatin1String("--reverse")) {
            reverse = true;
        } else if (a == QLatin1String("--group") && i + 1 < args.size()) {
            groupArg = args.at(++i);
            if (!isValidGroupModeArg(groupArg)) {
                err << "omakit scan: invalid group mode: " << groupArg << "\n";
                return 1;
            }
        } else {
            err << "omakit scan: unknown option: " << a << "\n";
            return 1;
        }
    }

    ScanSnapshot snap = SystemScanner::scanNow(paths);
    ManifestDocument doc = LiveReconciler::reconcile(snap.manifest, snap, paths, true);
    const StateStore stateStore(paths);
    StateStore::applyOverrides(doc, stateStore.loadOverrides());
    StateStore::enrichWithHistory(doc, stateStore.latestHistoryByItemId());

    if (portabilityFilter != QLatin1String("all") || !categoryFilter.isEmpty() || !statusFilter.isEmpty()) {
        QList<CustomizationItem> filteredItems;
        for (const auto &it : doc.items) {
            if (!portabilityMatchesFilter(it.portability, portabilityFilter))
                continue;
            if (!categoryFilter.isEmpty() && it.category != categoryFilter)
                continue;
            if (!statusFilter.isEmpty() && liveStatusToString(it.liveStatus) != statusFilter)
                continue;
            filteredItems.append(it);
        }
        doc.items = filteredItems;

        QList<CompositeStack> filteredStacks;
        for (const auto &st : doc.stacks) {
            if (!portabilityMatchesFilter(st.portability, portabilityFilter))
                continue;
            if (!statusFilter.isEmpty() && liveStatusToString(st.liveStatus) != statusFilter)
                continue;
            filteredStacks.append(st);
        }
        doc.stacks = filteredStacks;
    }

    const SortMode sortMode =
        sortArg.isEmpty() ? SortMode::MachineModified : sortModeFromString(sortArg, SortMode::MachineModified);
    const bool descending = reverse ? !sortModeDefaultDescending(sortMode) : sortModeDefaultDescending(sortMode);
    if (!sortArg.isEmpty() || reverse) {
        sortItems(doc.items, sortMode, descending);
        sortStacks(doc.stacks, sortMode, descending);
    }

    if (!outputPath.isEmpty()) {
        const auto saved = ManifestStore::saveToFile(doc, outputPath);
        if (!saved.ok) {
            err << "omakit scan: " << saved.error << "\n";
            return 1;
        }
    }

    if (jsonMode) {
        out << QString::fromUtf8(ManifestStore::toJsonDocument(doc).toJson(QJsonDocument::Indented));
        return 0;
    }

    out << "Host: " << doc.machine.hostname << " (Omarchy " << doc.machine.omarchyVersion << ", "
        << doc.machine.omarchyChannel << ")\n";
    out << "Items: " << doc.items.size() << " · Stacks: " << doc.stacks.size() << "\n";
    if (!sortArg.isEmpty() || !groupArg.isEmpty() || !categoryFilter.isEmpty() || !statusFilter.isEmpty()) {
        const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
        QString lastGroup;
        for (const auto &it : doc.items) {
            const QString gKey = computeCliGroupKey(it, sortMode, groupArg, nowUtc);
            if (!gKey.isEmpty() && gKey != lastGroup) {
                lastGroup = gKey;
                out << "\n[" << defaultSectionGroupLabel(gKey) << "]\n";
            }
            const QString ts = formatIsoTimestamp(it.machineModifiedAt);
            out << "  [" << liveStatusToString(it.liveStatus) << "] " << it.id << " (" << it.category << ")";
            if (!ts.isEmpty())
                out << " · " << ts;
            out << "\n";
        }
    }
    if (!outputPath.isEmpty())
        out << "Saved: " << outputPath << "\n";
    return 0;
}

int cmdDiff(const QStringList &args, const SystemPaths &paths) {
    QTextStream out(stdout);
    QTextStream err(stderr);

    bool jsonMode = false;
    bool checkMode = false;
    QString manifestPath;
    QString portabilityFilter = QStringLiteral("all");
    QString categoryFilter;
    QString statusFilter;
    QString sortArg;
    bool reverse = false;
    QString groupArg;

    for (int i = 0; i < args.size(); ++i) {
        const QString &a = args.at(i);
        if (a == QLatin1String("--json")) {
            jsonMode = true;
        } else if (a == QLatin1String("--check")) {
            checkMode = true;
        } else if (a == QLatin1String("--portability") && i + 1 < args.size()) {
            portabilityFilter = args.at(++i);
        } else if (a == QLatin1String("--category") && i + 1 < args.size()) {
            categoryFilter = args.at(++i);
        } else if (a == QLatin1String("--status") && i + 1 < args.size()) {
            statusFilter = args.at(++i);
        } else if (a == QLatin1String("--sort") && i + 1 < args.size()) {
            sortArg = args.at(++i);
            if (!isValidSortModeArg(sortArg)) {
                err << "omakit diff: invalid sort mode: " << sortArg << "\n";
                return 1;
            }
        } else if (a == QLatin1String("--reverse")) {
            reverse = true;
        } else if (a == QLatin1String("--group") && i + 1 < args.size()) {
            groupArg = args.at(++i);
            if (!isValidGroupModeArg(groupArg)) {
                err << "omakit diff: invalid group mode: " << groupArg << "\n";
                return 1;
            }
        } else if (!a.startsWith(QLatin1Char('-')) && manifestPath.isEmpty()) {
            manifestPath = a;
        } else {
            err << "omakit diff: unexpected argument: " << a << "\n";
            return 1;
        }
    }

    if (manifestPath.isEmpty()) {
        err << "omakit diff: missing <manifest.json> argument\n";
        return 1;
    }

    ScopedTempDirCleanup bundleCleanup;
    const auto loaded = BundleManager::loadManifestOrBundle(manifestPath, &bundleCleanup.dir);
    if (!loaded.ok) {
        err << "omakit diff: " << loaded.error << "\n";
        return 1;
    }

    const ScanSnapshot live = SystemScanner::scanNow(paths);
    ManifestDocument reconciled = LiveReconciler::reconcile(loaded.document, live, paths, false);
    const StateStore stateStore(paths);
    StateStore::applyOverrides(reconciled, stateStore.loadOverrides());
    StateStore::enrichWithHistory(reconciled, stateStore.latestHistoryByItemId());

    QList<CustomizationItem> filteredItems;
    for (const auto &it : reconciled.items) {
        if (!portabilityMatchesFilter(it.portability, portabilityFilter))
            continue;
        if (!categoryFilter.isEmpty() && it.category != categoryFilter)
            continue;
        if (!statusFilter.isEmpty() && liveStatusToString(it.liveStatus) != statusFilter)
            continue;
        filteredItems.append(it);
    }

    QList<CompositeStack> filteredStacks;
    for (const auto &st : reconciled.stacks) {
        if (!portabilityMatchesFilter(st.portability, portabilityFilter))
            continue;
        if (!statusFilter.isEmpty() && liveStatusToString(st.liveStatus) != statusFilter)
            continue;
        filteredStacks.append(st);
    }

    const SortMode sortMode =
        sortArg.isEmpty() ? SortMode::ManifestOrder : sortModeFromString(sortArg, SortMode::ManifestOrder);
    const bool descending = reverse ? !sortModeDefaultDescending(sortMode) : sortModeDefaultDescending(sortMode);
    if (!sortArg.isEmpty() || reverse) {
        sortItems(filteredItems, sortMode, descending);
        sortStacks(filteredStacks, sortMode, descending);
    }

    const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
    QHash<QString, int> statusCounts;
    QJsonArray itemArray;
    for (const auto &it : filteredItems) {
        const QString st = liveStatusToString(it.liveStatus);
        statusCounts[st] += 1;
        const QString gKey = computeCliGroupKey(it, sortMode, groupArg, nowUtc);
        QJsonObject io{
            {"id", it.id},
            {"name", it.name},
            {"category", it.category},
            {"portability", portabilityToString(it.portability)},
            {"live_status", st},
            {"live_detail", it.liveDetail},
            {"plain_summary", it.plainSummary},
            {"install_supported", it.reinstall.supported},
            {"uninstall_supported", it.uninstall.supported},
            {"drift_direction", it.driftDirection},
            {"user_note", it.userNote},
            {"ignored", it.ignored},
            {"diff_added_lines", it.configDiff.addedLines},
            {"diff_removed_lines", it.configDiff.removedLines},
            {"live_diff_added_lines", it.configDiff.liveAddedLines},
            {"live_diff_removed_lines", it.configDiff.liveRemovedLines},
            {"machine_created_at", formatIsoTimestamp(it.machineCreatedAt)},
            {"machine_modified_at", formatIsoTimestamp(it.machineModifiedAt)},
            {"machine_timestamp_source", it.machineTimestampSource},
            {"manifest_added_at", formatIsoTimestamp(it.manifestAddedAt)},
            {"manifest_updated_at", formatIsoTimestamp(it.manifestUpdatedAt)},
        };
        if (!gKey.isEmpty())
            io.insert(QStringLiteral("section_group"), gKey);
        itemArray.append(io);
    }

    QJsonArray stackArray;
    for (const auto &st : filteredStacks) {
        stackArray.append(QJsonObject{
            {"id", st.id},
            {"name", st.name},
            {"portability", portabilityToString(st.portability)},
            {"live_status", liveStatusToString(st.liveStatus)},
            {"installed_members", st.installedMemberCount},
            {"total_members", st.totalMemberCount},
            {"drift_direction", st.driftDirection},
            {"machine_modified_at", formatIsoTimestamp(st.latestMachineModifiedAt)},
            {"manifest_updated_at", formatIsoTimestamp(st.latestManifestUpdatedAt)},
        });
    }

    const int driftCount = statusCounts.value(QStringLiteral("not_installed"))
                         + statusCounts.value(QStringLiteral("differs"))
                         + statusCounts.value(QStringLiteral("unknown"));
    const int exitCode = (checkMode && driftCount > 0) ? 2 : 0;

    if (jsonMode) {
        QJsonObject countsObj;
        for (const QString &key :
             {QStringLiteral("installed"), QStringLiteral("not_installed"), QStringLiteral("differs"),
              QStringLiteral("removed_from_stock"), QStringLiteral("manual_only")}) {
            countsObj.insert(key, statusCounts.value(key, 0));
        }
        const QJsonObject payload{
            {"source_host", reconciled.machine.hostname},
            {"target_host", live.manifest.machine.hostname},
            {"total_items", filteredItems.size()},
            {"drift_detected", driftCount > 0},
            {"sort_mode", sortModeToString(sortMode)},
            {"sort_descending", descending},
            {"counts", countsObj},
            {"stacks", stackArray},
            {"items", itemArray},
        };
        out << QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Indented));
        return exitCode;
    }

    out << "Diff: " << reconciled.machine.hostname << " -> " << live.manifest.machine.hostname << " ("
        << filteredItems.size() << " items)\n";
    out << "  installed=" << statusCounts.value("installed")
        << " not_installed=" << statusCounts.value("not_installed")
        << " differs=" << statusCounts.value("differs")
        << " removed_from_stock=" << statusCounts.value("removed_from_stock")
        << " manual_only=" << statusCounts.value("manual_only") << "\n";
    QString lastGroup;
    for (const auto &it : filteredItems) {
        const QString gKey = computeCliGroupKey(it, sortMode, groupArg, nowUtc);
        if (!gKey.isEmpty() && gKey != lastGroup) {
            lastGroup = gKey;
            out << "\n[" << defaultSectionGroupLabel(gKey) << "]\n";
        }
        out << "  [" << liveStatusToString(it.liveStatus) << "] " << it.id << " (" << it.category << ")";
        if (!it.liveDetail.isEmpty())
            out << " — " << it.liveDetail;
        if (!it.driftDirection.isEmpty() && it.driftDirection != QLatin1String("in_sync"))
            out << " [" << it.driftDirection << "]";
        out << "\n";
    }
    return exitCode;
}

int cmdShow(const QStringList &args, const SystemPaths &paths) {
    QTextStream out(stdout);
    QTextStream err(stderr);

    bool jsonMode = false;
    QString manifestPath;
    QString targetId;

    for (int i = 0; i < args.size(); ++i) {
        const QString &a = args.at(i);
        if (a == QLatin1String("--json")) {
            jsonMode = true;
        } else if (a == QLatin1String("--manifest") && i + 1 < args.size()) {
            manifestPath = args.at(++i);
        } else if (!a.startsWith(QLatin1Char('-')) && targetId.isEmpty()) {
            targetId = a;
        } else {
            err << "omakit show: unexpected argument: " << a << "\n";
            return 1;
        }
    }

    if (targetId.isEmpty()) {
        err << "omakit show: missing <id> argument\n";
        return 1;
    }

    const ScanSnapshot live = SystemScanner::scanNow(paths);
    ManifestDocument doc;
    ScopedTempDirCleanup bundleCleanup;
    bool isLocalAudit = manifestPath.isEmpty();
    if (!isLocalAudit) {
        const auto loaded = BundleManager::loadManifestOrBundle(manifestPath, &bundleCleanup.dir);
        if (!loaded.ok) {
            err << "omakit show: " << loaded.error << "\n";
            return 1;
        }
        doc = LiveReconciler::reconcile(loaded.document, live, paths, false);
    } else {
        doc = LiveReconciler::reconcile(live.manifest, live, paths, true);
    }

    const StateStore stateStore(paths);
    StateStore::applyOverrides(doc, stateStore.loadOverrides());
    StateStore::enrichWithHistory(doc, stateStore.latestHistoryByItemId());

    const CustomizationItem *found = nullptr;
    for (const auto &it : doc.items) {
        if (it.id == targetId) {
            found = &it;
            break;
        }
    }
    if (!found) {
        err << "omakit show: unknown item ID: " << targetId << "\n";
        return 1;
    }

    const CustomizationItem &it = *found;
    const ActionPlanner planner(paths);
    const ActionKind primaryAction =
        isLocalAudit ? (it.liveStatus == LiveStatus::RemovedFromStock ? ActionKind::RestoreStock
                                                                      : (it.uninstall.supported ? ActionKind::Uninstall
                                                                                                : ActionKind::Manual))
                     : ((it.liveStatus == LiveStatus::NotInstalled || it.liveStatus == LiveStatus::Differs)
                            ? (it.reinstall.supported ? ActionKind::Install : ActionKind::Manual)
                            : (it.uninstall.supported ? ActionKind::Uninstall : ActionKind::Manual));
    const ActionPlan plan = planner.planItem(it, primaryAction, live, doc);
    const SafetySummary safety = LiveReconciler::buildSafetySummary(it, primaryAction, plan, paths);

    const BackupManager backupMgr(paths);
    QJsonArray backupsArr;
    for (const auto &b : backupMgr.listBackups(50)) {
        if (b.itemId == it.id) {
            backupsArr.append(QJsonObject{
                {"backup_id", b.backupId},
                {"created_at", b.createdAt},
                {"size_bytes", static_cast<qint64>(b.sizeBytes)},
                {"paths", QJsonArray::fromStringList(b.originalPaths)},
            });
        }
    }

    if (jsonMode) {
        const QJsonObject payload{
            {"id", it.id},
            {"name", it.name},
            {"category", it.category},
            {"subcategory", it.subcategory},
            {"description", it.description},
            {"plain_summary", it.plainSummary},
            {"portability", portabilityToString(it.portability)},
            {"portability_override", it.portabilityOverride},
            {"live_status", liveStatusToString(it.liveStatus)},
            {"live_detail", it.liveDetail},
            {"drift_direction", it.driftDirection},
            {"user_note", it.userNote},
            {"ignored", it.ignored},
            {"paths", QJsonArray::fromStringList(it.paths)},
            {"warnings", QJsonArray::fromStringList(it.warnings)},
            {"timestamps", QJsonObject{
                               {"machine_created_at", formatIsoTimestamp(it.machineCreatedAt)},
                               {"machine_modified_at", formatIsoTimestamp(it.machineModifiedAt)},
                               {"machine_timestamp_source", it.machineTimestampSource},
                               {"manifest_added_at", formatIsoTimestamp(it.manifestAddedAt)},
                               {"manifest_updated_at", formatIsoTimestamp(it.manifestUpdatedAt)},
                               {"upstream_commit_at", formatIsoTimestamp(it.upstreamCommitAt)},
                               {"last_applied_at", formatIsoTimestamp(it.lastAppliedAt)},
                               {"last_applied_action", it.lastAppliedAction},
                           }},
            {"config_diff", QJsonObject{
                                {"stock_path", it.configDiff.stockPath},
                                {"unified_diff", it.configDiff.unifiedDiff},
                                {"added_lines", it.configDiff.addedLines},
                                {"removed_lines", it.configDiff.removedLines},
                                {"live_unified_diff", it.configDiff.liveUnifiedDiff},
                                {"live_added_lines", it.configDiff.liveAddedLines},
                                {"live_removed_lines", it.configDiff.liveRemovedLines},
                                {"content", it.configDiff.content},
                            }},
            {"safety_summary", QJsonObject{
                                   {"primary_action", actionKindToString(primaryAction)},
                                   {"impact", safety.impactText},
                                   {"reversibility", safety.reversibilityText},
                                   {"requires_root", safety.requiresRoot},
                                   {"will_create_backup", safety.willCreateBackup},
                                   {"is_destructive", safety.isDestructive},
                                   {"blocked", safety.blocked},
                               }},
            {"backups", backupsArr},
        };
        out << QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Indented));
        return 0;
    }

    out << it.name << " (" << it.id << ")\n";
    out << "  Category: " << it.category << "/" << it.subcategory
        << " · Portability: " << portabilityToString(it.portability)
        << " · Status: " << liveStatusToString(it.liveStatus) << "\n";
    if (!it.plainSummary.isEmpty())
        out << "  Summary:  " << it.plainSummary << "\n";
    if (!it.userNote.isEmpty())
        out << "  Note:     " << it.userNote << "\n";
    if (it.machineModifiedAt.isValid())
        out << "  Machine:  " << formatIsoTimestamp(it.machineModifiedAt) << " (" << it.machineTimestampSource << ")\n";
    if (it.manifestUpdatedAt.isValid())
        out << "  Manifest: " << formatIsoTimestamp(it.manifestUpdatedAt) << "\n";
    out << "  Safety:   " << safety.impactText << " " << safety.reversibilityText << "\n";
    if (!it.configDiff.liveUnifiedDiff.isEmpty()) {
        out << "\n--- Live vs Manifest (+" << it.configDiff.liveAddedLines << "/-" << it.configDiff.liveRemovedLines
            << ") ---\n"
            << it.configDiff.liveUnifiedDiff << "\n";
    } else if (!it.configDiff.unifiedDiff.isEmpty()) {
        out << "\n--- Diff vs Stock (+" << it.configDiff.addedLines << "/-" << it.configDiff.removedLines << ") ---\n"
            << it.configDiff.unifiedDiff << "\n";
    }
    return 0;
}

int cmdHistory(const QStringList &args, const SystemPaths &paths) {
    QTextStream out(stdout);
    QTextStream err(stderr);

    bool jsonMode = false;
    int limit = 50;

    for (int i = 0; i < args.size(); ++i) {
        const QString &a = args.at(i);
        if (a == QLatin1String("--json")) {
            jsonMode = true;
        } else if (a == QLatin1String("--limit") && i + 1 < args.size()) {
            bool ok = false;
            const int n = args.at(++i).toInt(&ok);
            if (!ok || n < 0) {
                err << "omakit history: invalid --limit value\n";
                return 1;
            }
            limit = n;
        } else {
            err << "omakit history: unknown option: " << a << "\n";
            return 1;
        }
    }

    const StateStore store(paths);
    const auto entries = store.loadHistory(limit);

    if (jsonMode) {
        QJsonArray arr;
        for (const auto &e : entries) {
            arr.append(QJsonObject{
                {"timestamp", e.timestamp},
                {"item_id", e.itemId},
                {"item_name", e.itemName},
                {"action", e.action},
                {"success", e.success},
                {"exit_code", e.exitCode},
                {"backup_id", e.backupId},
                {"before_status", e.beforeStatus},
                {"after_status", e.afterStatus},
                {"duration_ms", static_cast<qint64>(e.durationMs)},
                {"error_text", e.errorText},
            });
        }
        const QJsonObject payload{{"count", entries.size()}, {"entries", arr}};
        out << QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Indented));
        return 0;
    }

    if (entries.isEmpty()) {
        out << "No recorded actions yet.\n";
        return 0;
    }
    for (const auto &e : entries) {
        out << e.timestamp << "  [" << (e.success ? "ok" : "fail") << "] " << e.action << "  " << e.itemId;
        if (!e.backupId.isEmpty())
            out << "  (backup: " << e.backupId << ")";
        out << "\n";
    }
    return 0;
}

int cmdBackups(const QStringList &args, const SystemPaths &paths) {
    QTextStream out(stdout);
    QTextStream err(stderr);

    bool jsonMode = false;
    bool pruneMode = false;
    int keepCount = 0;
    int keepDays = 0;

    for (int i = 0; i < args.size(); ++i) {
        const QString &a = args.at(i);
        if (a == QLatin1String("--json")) {
            jsonMode = true;
        } else if (a == QLatin1String("--prune")) {
            pruneMode = true;
        } else if (a == QLatin1String("--keep") && i + 1 < args.size()) {
            bool ok = false;
            keepCount = args.at(++i).toInt(&ok);
            if (!ok || keepCount < 0) {
                err << "omakit backups: invalid --keep value\n";
                return 1;
            }
        } else if (a == QLatin1String("--days") && i + 1 < args.size()) {
            bool ok = false;
            keepDays = args.at(++i).toInt(&ok);
            if (!ok || keepDays < 0) {
                err << "omakit backups: invalid --days value\n";
                return 1;
            }
        } else {
            err << "omakit backups: unknown option: " << a << "\n";
            return 1;
        }
    }

    const BackupManager mgr(paths);
    if (pruneMode) {
        if (keepCount == 0 && keepDays == 0) {
            err << "omakit backups --prune requires --keep <N> and/or --days <D>\n";
            return 1;
        }
        const auto pruned = mgr.pruneBackups(keepCount, keepDays);
        if (jsonMode) {
            const QJsonObject payload{
                {"removed_count", pruned.removedCount},
                {"freed_bytes", static_cast<qint64>(pruned.freedBytes)},
                {"removed_ids", QJsonArray::fromStringList(pruned.removedIds)},
            };
            out << QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Indented));
            return 0;
        }
        out << "Pruned " << pruned.removedCount << " backup(s), freed " << pruned.freedBytes << " bytes.\n";
        return 0;
    }

    const auto backups = mgr.listBackups(0);
    qint64 totalBytes = 0;
    QJsonArray arr;
    for (const auto &b : backups) {
        totalBytes += b.sizeBytes;
        arr.append(QJsonObject{
            {"backup_id", b.backupId},
            {"item_id", b.itemId},
            {"item_name", b.itemName},
            {"created_at", b.createdAt},
            {"size_bytes", static_cast<qint64>(b.sizeBytes)},
            {"paths", QJsonArray::fromStringList(b.originalPaths)},
        });
    }

    if (jsonMode) {
        const QJsonObject payload{
            {"backup_dir", mgr.backupRootDir()},
            {"count", backups.size()},
            {"total_bytes", static_cast<qint64>(totalBytes)},
            {"backups", arr},
        };
        out << QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Indented));
        return 0;
    }

    out << "Backups (" << backups.size() << ", " << totalBytes << " bytes) in " << mgr.backupRootDir() << "\n";
    for (const auto &b : backups) {
        out << "  " << b.backupId << "  " << b.createdAt << "  " << b.itemId << " (" << b.sizeBytes << " B)\n";
    }
    return 0;
}

int cmdRestore(const QStringList &args, const SystemPaths &paths) {
    QTextStream out(stdout);
    QTextStream err(stderr);

    bool diffOnly = false;
    bool confirmYes = false;
    bool jsonMode = false;
    QString backupId;

    for (int i = 0; i < args.size(); ++i) {
        const QString &a = args.at(i);
        if (a == QLatin1String("--diff")) {
            diffOnly = true;
        } else if (a == QLatin1String("--yes")) {
            confirmYes = true;
        } else if (a == QLatin1String("--json")) {
            jsonMode = true;
        } else if (!a.startsWith(QLatin1Char('-')) && backupId.isEmpty()) {
            backupId = a;
        } else {
            err << "omakit restore: unexpected argument: " << a << "\n";
            return 1;
        }
    }

    if (backupId.isEmpty()) {
        err << "omakit restore: usage: omakit restore <backup-id> [--diff] [--yes] [--json]\n";
        return 1;
    }

    const BackupManager mgr(paths);
    if (diffOnly || !confirmYes) {
        const auto preview = mgr.previewRestoreDiff(backupId);
        if (!preview.ok) {
            err << "omakit restore: " << preview.error << "\n";
            return 1;
        }
        if (jsonMode) {
            QJsonArray entriesArr;
            for (const auto &e : preview.entries) {
                entriesArr.append(QJsonObject{
                    {"path", e.path},
                    {"display_path", e.displayPath},
                    {"status", e.status},
                    {"added_lines", e.addedLines},
                    {"removed_lines", e.removedLines},
                    {"unified_diff", e.unifiedDiff},
                });
            }
            const QJsonObject payload{
                {"backup_id", preview.backupId},
                {"dry_run", true},
                {"total_added", preview.totalAdded},
                {"total_removed", preview.totalRemoved},
                {"entries", entriesArr},
            };
            out << QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Indented));
            return 0;
        }

        out << "Restore preview for " << preview.backupId << " (+" << preview.totalAdded << "/-"
            << preview.totalRemoved << " lines across " << preview.entries.size() << " file(s)):\n";
        for (const auto &e : preview.entries) {
            out << "  [" << e.status << "] " << e.displayPath << "\n";
            if (!e.unifiedDiff.isEmpty())
                out << e.unifiedDiff << "\n";
        }
        if (!diffOnly)
            out << "\nPass --yes to apply this restore.\n";
        return 0;
    }

    const QDateTime started = QDateTime::currentDateTimeUtc();
    const auto res = mgr.restoreBackup(backupId);
    const StateStore store(paths);
    ActionHistoryEntry he;
    he.timestamp = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    he.itemId = backupId;
    he.itemName = backupId;
    he.action = QStringLiteral("restore");
    he.success = res.ok;
    he.exitCode = res.ok ? 0 : 1;
    he.backupId = backupId;
    he.durationMs = started.msecsTo(QDateTime::currentDateTimeUtc());
    he.errorText = res.error;
    store.appendHistory(he);

    if (!res.ok) {
        err << "omakit restore: " << res.error << "\n";
        return 1;
    }
    if (jsonMode) {
        const QJsonObject payload{
            {"backup_id", backupId},
            {"restored", true},
            {"restored_paths", QJsonArray::fromStringList(res.restoredPaths)},
        };
        out << QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Indented));
        return 0;
    }
    out << "Restored " << res.restoredPaths.size() << " path(s) from " << backupId << "\n";
    return 0;
}

int cmdPlan(const QStringList &args, const SystemPaths &paths) {
    QTextStream out(stdout);
    QTextStream err(stderr);

    if (args.size() < 2) {
        err << "omakit plan: usage: omakit plan <install|uninstall|disable|restore_stock> <id...> [--manifest <file>] [--json]\n";
        return 1;
    }

    const QString actionStr = args.at(0);
    if (actionStr != QLatin1String("install") && actionStr != QLatin1String("uninstall")
        && actionStr != QLatin1String("revert") && actionStr != QLatin1String("disable")
        && actionStr != QLatin1String("restore_stock")) {
        err << "omakit plan: invalid action '" << actionStr << "' (expected install|uninstall|disable|restore_stock)\n";
        return 1;
    }
    const ActionKind action = actionKindFromString(actionStr);

    bool jsonMode = false;
    QString manifestPath;
    QStringList targetIds;

    for (int i = 1; i < args.size(); ++i) {
        const QString &a = args.at(i);
        if (a == QLatin1String("--json")) {
            jsonMode = true;
        } else if (a == QLatin1String("--manifest") && i + 1 < args.size()) {
            manifestPath = args.at(++i);
        } else if (!a.startsWith(QLatin1Char('-'))) {
            targetIds << a;
        } else {
            err << "omakit plan: unknown option: " << a << "\n";
            return 1;
        }
    }

    if (targetIds.isEmpty()) {
        err << "omakit plan: specify at least one item or stack ID\n";
        return 1;
    }

    const ScanSnapshot live = SystemScanner::scanNow(paths);
    ManifestDocument contextDoc;
    ScopedTempDirCleanup bundleCleanup;
    if (!manifestPath.isEmpty()) {
        const auto loaded = BundleManager::loadManifestOrBundle(manifestPath, &bundleCleanup.dir);
        if (!loaded.ok) {
            err << "omakit plan: " << loaded.error << "\n";
            return 1;
        }
        contextDoc = LiveReconciler::reconcile(loaded.document, live, paths, false);
    } else {
        contextDoc = LiveReconciler::reconcile(live.manifest, live, paths, true);
    }

    QHash<QString, CustomizationItem> itemsById;
    for (const auto &it : contextDoc.items)
        itemsById.insert(it.id, it);
    QHash<QString, CompositeStack> stacksById;
    for (const auto &st : contextDoc.stacks)
        stacksById.insert(st.id, st);

    ActionPlanner planner(paths);
    QList<ActionPlan> plans;
    for (const QString &tid : targetIds) {
        if (stacksById.contains(tid)) {
            plans.append(planner.planStack(stacksById.value(tid), action, live, contextDoc));
        } else if (itemsById.contains(tid)) {
            plans.append(planner.planItem(itemsById.value(tid), action, live, contextDoc));
        } else {
            err << "omakit plan: unknown item or stack ID: " << tid << "\n";
            return 1;
        }
    }

    const ActionPlan combined = plans.size() == 1 ? plans.constFirst() : planner.combineAndOptimize(plans);

    if (jsonMode) {
        QJsonArray stepsArr;
        for (const auto &s : combined.steps) {
            stepsArr.append(QJsonObject{
                {"id", s.id},
                {"label", s.label},
                {"item_id", s.itemId},
                {"category", s.category},
                {"action", actionKindToString(s.action)},
                {"program", s.program},
                {"arguments", QJsonArray::fromStringList(s.arguments)},
                {"command_preview", s.commandPreview},
                {"terminal_fallback", s.terminalFallbackCommand},
                {"requires_elevation", s.requiresElevation},
                {"polkit_reason", s.polkitReason},
                {"is_destructive", s.isDestructive},
                {"is_pacman_transaction", s.isPacmanTransaction},
                {"manual", s.manual},
                {"backup_paths", QJsonArray::fromStringList(s.backupPaths)},
            });
        }
        const QJsonObject payload{
            {"action", actionKindToString(action)},
            {"automated", combined.automated},
            {"blocked_by_stock_base", combined.blockedByStockBase},
            {"elevated_step_count", combined.elevatedStepCount},
            {"destructive_step_count", combined.destructiveStepCount},
            {"manual_step_count", combined.manualStepCount},
            {"warnings", QJsonArray::fromStringList(combined.warnings)},
            {"cascade_removals", QJsonArray::fromStringList(combined.cascadeRemovals)},
            {"backup_paths", QJsonArray::fromStringList(combined.backupPaths)},
            {"steps", stepsArr},
        };
        out << QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Indented));
        return 0;
    }

    out << "Plan (" << actionKindToString(action) << "): " << combined.steps.size() << " step(s)\n";
    for (const QString &w : combined.warnings)
        out << "  WARNING: " << w << "\n";
    for (const auto &s : combined.steps)
        out << "  " << (s.manual ? "[manual] " : (s.requiresElevation ? "[pkexec] " : "[run] "))
            << s.commandPreview << "\n";
    return 0;
}

int cmdExport(const QStringList &args, const SystemPaths &paths) {
    QTextStream out(stdout);
    QTextStream err(stderr);

    QString outPath;
    BundleManager::ExportOptions opts;
    opts.includePersonal = false;
    opts.includeMachineSpecific = false;
    opts.embedPayloads = false;
    bool jsonMode = false;

    for (int i = 0; i < args.size(); ++i) {
        const QString &a = args.at(i);
        if (a == QLatin1String("--include-personal")) {
            opts.includePersonal = true;
        } else if (a == QLatin1String("--include-machine")) {
            opts.includeMachineSpecific = true;
        } else if (a == QLatin1String("--embed-payloads")) {
            opts.embedPayloads = true;
        } else if (a == QLatin1String("--no-embed-payloads")) {
            opts.embedPayloads = false;
        } else if (a == QLatin1String("--json")) {
            jsonMode = true;
        } else if (!a.startsWith(QLatin1Char('-')) && outPath.isEmpty()) {
            outPath = a;
        } else {
            err << "omakit export: unexpected argument: " << a << "\n";
            return 1;
        }
    }

    if (outPath.isEmpty()) {
        err << "omakit export: usage: omakit export <out.json> [--include-personal] [--include-machine] [--embed-payloads] [--json]\n";
        return 1;
    }

    const ScanSnapshot snap = SystemScanner::scanNow(paths);
    ManifestDocument doc = LiveReconciler::reconcile(snap.manifest, snap, paths, true);
    const StateStore stateStore(paths);
    StateStore::applyOverrides(doc, stateStore.loadOverrides());

    int redactedCount = 0;
    int payloadItemCount = 0;
    const ManifestDocument prepared =
        BundleManager::prepareExportDocument(doc, paths, opts, &redactedCount, &payloadItemCount);
    const auto saved = ManifestStore::saveToFile(prepared, outPath);
    if (!saved.ok) {
        err << "omakit export: " << saved.error << "\n";
        return 1;
    }

    if (jsonMode) {
        const QJsonObject payload{
            {"output_path", outPath},
            {"item_count", prepared.items.size()},
            {"stack_count", prepared.stacks.size()},
            {"payload_item_count", payloadItemCount},
            {"redacted_secret_count", redactedCount},
            {"embed_payloads", opts.embedPayloads},
            {"include_personal", opts.includePersonal},
            {"include_machine", opts.includeMachineSpecific},
        };
        out << QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Indented));
        return 0;
    }

    out << "Exported " << prepared.items.size() << " item(s) to " << outPath;
    if (opts.embedPayloads)
        out << " (" << payloadItemCount << " with embedded payloads, " << redactedCount << " secret(s) redacted)";
    out << "\n";
    return 0;
}

int cmdBundle(const QStringList &args, const SystemPaths &paths) {
    QTextStream out(stdout);
    QTextStream err(stderr);

    if (args.isEmpty()) {
        err << "omakit bundle: usage: omakit bundle <export|inspect> ...\n";
        return 1;
    }

    const QString sub = args.first();
    const QStringList rest = args.mid(1);

    if (sub == QLatin1String("export")) {
        QString outPath;
        BundleManager::ExportOptions opts;
        opts.includePersonal = false;
        opts.includeMachineSpecific = false;
        opts.embedPayloads = false;
        bool jsonMode = false;

        for (int i = 0; i < rest.size(); ++i) {
            const QString &a = rest.at(i);
            if (a == QLatin1String("--include-personal")) {
                opts.includePersonal = true;
            } else if (a == QLatin1String("--include-machine")) {
                opts.includeMachineSpecific = true;
            } else if (a == QLatin1String("--json")) {
                jsonMode = true;
            } else if (!a.startsWith(QLatin1Char('-')) && outPath.isEmpty()) {
                outPath = a;
            } else {
                err << "omakit bundle export: unexpected argument: " << a << "\n";
                return 1;
            }
        }
        if (outPath.isEmpty()) {
            err << "omakit bundle export: missing <out.omakit-bundle.tar.zst> path\n";
            return 1;
        }

        const ScanSnapshot snap = SystemScanner::scanNow(paths);
        ManifestDocument doc = LiveReconciler::reconcile(snap.manifest, snap, paths, true);
        const StateStore stateStore(paths);
        StateStore::applyOverrides(doc, stateStore.loadOverrides());

        const auto res = BundleManager::exportBundle(doc, outPath, paths, opts);
        if (!res.ok) {
            err << "omakit bundle export: " << res.error << "\n";
            return 1;
        }
        if (jsonMode) {
            const QJsonObject payload{
                {"bundle_path", outPath},
                {"item_count", res.itemCount},
                {"payload_file_count", res.payloadFileCount},
                {"redacted_secret_count", res.redactedSecretCount},
                {"bundle_bytes", static_cast<qint64>(res.archiveSizeBytes)},
            };
            out << QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Indented));
            return 0;
        }
        out << "Created bundle: " << outPath << " (" << res.itemCount << " item(s), " << res.payloadFileCount
            << " payload file(s), " << res.archiveSizeBytes << " bytes)\n";
        return 0;
    }

    if (sub == QLatin1String("inspect")) {
        QString bundlePath;
        bool jsonMode = false;
        for (int i = 0; i < rest.size(); ++i) {
            const QString &a = rest.at(i);
            if (a == QLatin1String("--json")) {
                jsonMode = true;
            } else if (!a.startsWith(QLatin1Char('-')) && bundlePath.isEmpty()) {
                bundlePath = a;
            } else {
                err << "omakit bundle inspect: unexpected argument: " << a << "\n";
                return 1;
            }
        }
        if (bundlePath.isEmpty()) {
            err << "omakit bundle inspect: missing <file.omakit-bundle.tar.zst> path\n";
            return 1;
        }

        const auto res = BundleManager::inspectBundle(bundlePath);
        if (!res.ok) {
            err << "omakit bundle inspect: " << res.error << "\n";
            return 1;
        }
        if (jsonMode) {
            const QJsonObject payload{
                {"bundle_path", bundlePath},
                {"source_host", res.sourceHost},
                {"omarchy_version", res.omarchyVersion},
                {"generated_at", res.generatedAt},
                {"item_count", res.itemCount},
                {"stack_count", res.stackCount},
                {"payload_file_count", res.payloadFileCount},
                {"redacted_secret_count", res.redactedSecretCount},
                {"bundle_bytes", static_cast<qint64>(res.archiveSizeBytes)},
                {"payload_entries", QJsonArray::fromStringList(res.payloadEntries)},
            };
            out << QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Indented));
            return 0;
        }
        out << "Bundle: " << bundlePath << " (" << res.archiveSizeBytes << " bytes)\n";
        out << "  Host: " << res.sourceHost << " (Omarchy " << res.omarchyVersion << ")\n";
        out << "  Items: " << res.itemCount << " · Stacks: " << res.stackCount << " · Payload files: "
            << res.payloadFileCount << "\n";
        for (const QString &p : res.payloadEntries)
            out << "  + " << p << "\n";
        return 0;
    }

    err << "omakit bundle: unknown subcommand '" << sub << "' (expected export|inspect)\n";
    return 1;
}

int cmdPull(const QStringList &args, const SystemPaths &paths) {
    QTextStream out(stdout);
    QTextStream err(stderr);

    QString manifestPath;
    QString outputPath;
    QStringList itemIds;
    bool pullAll = false;
    bool writeInPlace = false;
    bool jsonMode = false;

    for (int i = 0; i < args.size(); ++i) {
        const QString &a = args.at(i);
        if (a == QLatin1String("--item") && i + 1 < args.size()) {
            itemIds.append(args.at(++i));
        } else if (a == QLatin1String("--all")) {
            pullAll = true;
        } else if (a == QLatin1String("--write")) {
            writeInPlace = true;
        } else if (a == QLatin1String("--output") && i + 1 < args.size()) {
            outputPath = args.at(++i);
        } else if (a == QLatin1String("--json")) {
            jsonMode = true;
        } else if (!a.startsWith(QLatin1Char('-')) && manifestPath.isEmpty()) {
            manifestPath = a;
        } else {
            err << "omakit pull: unexpected argument: " << a << "\n";
            return 1;
        }
    }

    if (manifestPath.isEmpty() || (!pullAll && itemIds.isEmpty())) {
        err << "omakit pull: usage: omakit pull <manifest.json> [--item <id> | --all] [--write | --output <file>] [--json]\n";
        return 1;
    }

    ScopedTempDirCleanup bundleCleanup;
    const auto loaded = BundleManager::loadManifestOrBundle(manifestPath, &bundleCleanup.dir);
    if (!loaded.ok) {
        err << "omakit pull: " << loaded.error << "\n";
        return 1;
    }

    ManifestDocument doc = loaded.document;
    const ScanSnapshot live = SystemScanner::scanNow(paths);
    QStringList updatedIds;
    if (pullAll) {
        const auto res = BundleManager::absorbAllDriftedFromLive(doc, live, paths);
        if (!res.error.isEmpty()) {
            err << "omakit pull: " << res.error << "\n";
            return 1;
        }
        updatedIds = res.absorbedIds;
    } else {
        for (const QString &id : itemIds) {
            QString absorbErr;
            if (!BundleManager::absorbItemFromLive(doc, id, live, paths, &absorbErr)) {
                err << "omakit pull: " << absorbErr << "\n";
                return 1;
            }
            updatedIds.append(id);
        }
    }

    const QString saveTarget = !outputPath.isEmpty() ? outputPath : (writeInPlace ? manifestPath : QString());
    bool wroteFile = false;
    if (!saveTarget.isEmpty()) {
        if (BundleManager::isBundlePath(saveTarget)) {
            BundleManager::ExportOptions allOpts;
            allOpts.includePersonal = true;
            allOpts.includeMachineSpecific = true;
            const auto bres = BundleManager::exportBundle(doc, saveTarget, paths, allOpts);
            if (!bres.ok) {
                err << "omakit pull: " << bres.error << "\n";
                return 1;
            }
        } else {
            const auto sres = ManifestStore::saveToFile(doc, saveTarget);
            if (!sres.ok) {
                err << "omakit pull: " << sres.error << "\n";
                return 1;
            }
        }
        wroteFile = true;
    }

    if (jsonMode) {
        const QJsonObject payload{
            {"manifest_path", manifestPath},
            {"updated_count", updatedIds.size()},
            {"updated_ids", QJsonArray::fromStringList(updatedIds)},
            {"wrote_file", wroteFile},
            {"output_path", saveTarget},
        };
        out << QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Indented));
        return 0;
    }

    out << "Pulled " << updatedIds.size() << " item(s) from this machine into manifest";
    if (wroteFile)
        out << " -> saved to " << saveTarget;
    else
        out << " (dry-run; pass --write or --output <file> to save)";
    out << "\n";
    for (const QString &id : updatedIds)
        out << "  * " << id << "\n";
    return 0;
}

int cmdSkill(const QStringList &args, const SystemPaths &paths) {
    QTextStream out(stdout);
    QTextStream err(stderr);

    if (args.size() != 1 || args.first() != QLatin1String("install")) {
        err << "omakit skill: usage: omakit skill install\n";
        return 1;
    }

    const QString targetDir = paths.homeDir + QStringLiteral("/.agents/skills/omakit");
    if (!QDir().mkpath(targetDir)) {
        err << "omakit skill: failed to create directory: " << targetDir << "\n";
        return 1;
    }
    const QString targetFile = targetDir + QStringLiteral("/SKILL.md");
    const auto res = ManifestStore::saveTextAtomically(bundledSkillMarkdown(), targetFile);
    if (!res.ok) {
        err << "omakit skill: " << res.error << "\n";
        return 1;
    }
    out << "Installed agent skill: " << targetFile << "\n";
    return 0;
}

// Security-hardened bridge invoked by `yay --sudo <omakit> --sudoflags --pkexec-pacman`.
// Ignores sudo's `-v` keepalive check and strictly allow-lists `/usr/bin/pacman` only.
int cmdPkexecPacmanBridge(const QStringList &args, const SystemPaths &paths) {
    QTextStream err(stderr);

    int idx = 0;
    bool validateOnly = false;
    while (idx < args.size()) {
        const QString &a = args.at(idx);
        if (a == QLatin1String("--")) {
            ++idx;
            break;
        }
        if (a == QLatin1String("-v") || a == QLatin1String("--validate")) {
            validateOnly = true;
            ++idx;
            continue;
        }
        if (a == QLatin1String("-n") || a == QLatin1String("-E") || a == QLatin1String("-k")
            || a == QLatin1String("-K") || a == QLatin1String("-S")) {
            ++idx;
            continue;
        }
        if ((a == QLatin1String("-p") || a == QLatin1String("-u")) && idx + 1 < args.size()) {
            idx += 2;
            continue;
        }
        break;
    }

    if (idx >= args.size()) {
        if (validateOnly)
            return 0;
        err << "omakit --pkexec-pacman: missing pacman command\n";
        return 1;
    }

    const QString targetBin = args.at(idx);
    const QString allowedPacman = paths.pacmanBin.isEmpty() ? QStringLiteral("/usr/bin/pacman") : paths.pacmanBin;
    if (targetBin != QLatin1String("pacman") && targetBin != QLatin1String("/usr/bin/pacman")
        && targetBin != allowedPacman) {
        err << "omakit --pkexec-pacman: refused non-pacman command: " << targetBin << "\n";
        return 1;
    }

    QStringList pkexecArgs;
    pkexecArgs << allowedPacman;
    for (int i = idx + 1; i < args.size(); ++i)
        pkexecArgs << args.at(i);

    if (!paths.omarchyShellBin.isEmpty() && QFileInfo::exists(paths.omarchyShellBin)) {
        QProcess polkit;
        polkit.start(paths.omarchyShellBin,
                     {QStringLiteral("-q"), QStringLiteral("omarchy.polkit"), QStringLiteral("expect"),
                      pkexecArgs.join(QLatin1Char(' ')), QStringLiteral("Omakit: Install AUR package via pacman")});
        polkit.waitForFinished(2000);
    }

    QProcess proc;
    proc.setProcessChannelMode(QProcess::ForwardedChannels);
    proc.setInputChannelMode(QProcess::ForwardedInputChannel);
    proc.start(paths.pkexecBin, pkexecArgs);
    if (!proc.waitForStarted(5000)) {
        err << "omakit --pkexec-pacman: failed to launch " << paths.pkexecBin << "\n";
        return 1;
    }
    proc.waitForFinished(-1);
    return proc.exitStatus() == QProcess::NormalExit ? proc.exitCode() : 1;
}

} // namespace

bool cliNeedsDisplay(int argc, char *argv[]) {
    if (argc <= 1)
        return true;
    const QString arg1 = QString::fromLocal8Bit(argv[1]);
    if (arg1 == QLatin1String("open") || arg1 == QLatin1String("--search"))
        return true;
    if (arg1 == QLatin1String("-h") || arg1 == QLatin1String("--help") || arg1 == QLatin1String("-v")
        || arg1 == QLatin1String("--version") || arg1 == QLatin1String("scan") || arg1 == QLatin1String("diff")
        || arg1 == QLatin1String("show") || arg1 == QLatin1String("plan") || arg1 == QLatin1String("export")
        || arg1 == QLatin1String("bundle") || arg1 == QLatin1String("pull") || arg1 == QLatin1String("history")
        || arg1 == QLatin1String("backups") || arg1 == QLatin1String("restore") || arg1 == QLatin1String("skill")
        || arg1 == QLatin1String("--pkexec-pacman")) {
        return false;
    }
    // Positional manifest or portable bundle path opens the GUI directly.
    return !arg1.startsWith(QLatin1Char('-'))
           && (arg1.endsWith(QLatin1String(".json"), Qt::CaseInsensitive)
               || arg1.endsWith(QLatin1String(".tar.zst"), Qt::CaseInsensitive));
}

CliResult runCli(int argc, char *argv[], const SystemPaths &paths) {
    CliResult result;
    if (argc <= 1) {
        result.launchGui = true;
        return result;
    }

    QStringList args;
    for (int i = 1; i < argc; ++i)
        args << QString::fromLocal8Bit(argv[i]);

    const QString cmd = args.first();
    const QStringList rest = args.mid(1);

    auto parseGuiArgs = [&](const QStringList &guiArgs) -> CliResult {
        CliResult r;
        QTextStream err(stderr);
        for (int i = 0; i < guiArgs.size(); ++i) {
            const QString &a = guiArgs.at(i);
            if (a == QLatin1String("--search")) {
                if (i + 1 >= guiArgs.size()) {
                    err << "omakit: --search requires a query argument\n";
                    r.exitCode = 1;
                    return r;
                }
                r.initialSearch = guiArgs.at(++i);
            } else if (!a.startsWith(QLatin1Char('-')) && r.initialManifestPath.isEmpty()) {
                r.initialManifestPath = a;
            } else {
                err << "omakit: unexpected option '" << a << "'\n";
                r.exitCode = 1;
                return r;
            }
        }
        r.launchGui = true;
        return r;
    };

    if (cmd == QLatin1String("-h") || cmd == QLatin1String("--help")) {
        QTextStream out(stdout);
        printUsage(out);
        result.exitCode = 0;
        return result;
    }
    if (cmd == QLatin1String("-v") || cmd == QLatin1String("--version")) {
        QTextStream out(stdout);
        out << "omakit " << QCoreApplication::applicationVersion() << "\n";
        result.exitCode = 0;
        return result;
    }
    if (cmd == QLatin1String("open")) {
        return parseGuiArgs(rest);
    }
    if (cmd == QLatin1String("--search")
        || (!cmd.startsWith(QLatin1Char('-'))
            && (cmd.endsWith(QLatin1String(".json"), Qt::CaseInsensitive)
                || cmd.endsWith(QLatin1String(".tar.zst"), Qt::CaseInsensitive)))) {
        return parseGuiArgs(args);
    }
    if (cmd == QLatin1String("scan")) {
        result.exitCode = cmdScan(rest, paths);
        return result;
    }
    if (cmd == QLatin1String("diff")) {
        result.exitCode = cmdDiff(rest, paths);
        return result;
    }
    if (cmd == QLatin1String("show")) {
        result.exitCode = cmdShow(rest, paths);
        return result;
    }
    if (cmd == QLatin1String("plan")) {
        result.exitCode = cmdPlan(rest, paths);
        return result;
    }
    if (cmd == QLatin1String("export")) {
        result.exitCode = cmdExport(rest, paths);
        return result;
    }
    if (cmd == QLatin1String("bundle")) {
        result.exitCode = cmdBundle(rest, paths);
        return result;
    }
    if (cmd == QLatin1String("pull")) {
        result.exitCode = cmdPull(rest, paths);
        return result;
    }
    if (cmd == QLatin1String("history")) {
        result.exitCode = cmdHistory(rest, paths);
        return result;
    }
    if (cmd == QLatin1String("backups")) {
        result.exitCode = cmdBackups(rest, paths);
        return result;
    }
    if (cmd == QLatin1String("restore")) {
        result.exitCode = cmdRestore(rest, paths);
        return result;
    }
    if (cmd == QLatin1String("skill")) {
        result.exitCode = cmdSkill(rest, paths);
        return result;
    }
    if (cmd == QLatin1String("--pkexec-pacman")) {
        result.exitCode = cmdPkexecPacmanBridge(rest, paths);
        return result;
    }

    QTextStream err(stderr);
    err << "omakit: unknown command '" << cmd << "'\n";
    printUsage(err);
    result.exitCode = 1;
    return result;
}

} // namespace omakit
