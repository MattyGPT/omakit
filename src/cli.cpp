#include "cli.h"

#include "actionplanner.h"
#include "itemmodel.h"
#include "livereconciler.h"
#include "manifeststore.h"
#include "skill_text.h"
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

void printUsage(QTextStream &out) {
    out << "Omakit — inspect, recreate, and safely revert Omarchy customizations\n\n"
        << "Usage:\n"
        << "  omakit [open] [--search <query>] [manifest.json]\n"
        << "  omakit scan [--json] [--output <file>] [--portability portable|machine-specific|personal|all]\n"
        << "              [--category <cat>] [--status <status>] [--sort <mode>] [--reverse] [--group <mode>]\n"
        << "  omakit diff <manifest.json> [--json] [--portability ...] [--category <cat>] [--status <status>]\n"
        << "              [--sort <mode>] [--reverse] [--group <mode>]\n"
        << "  omakit plan <install|uninstall|disable|restore_stock> <id...> [--manifest <file>] [--json]\n"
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

    const auto loaded = ManifestStore::loadFromFile(manifestPath);
    if (!loaded.ok) {
        err << "omakit diff: " << loaded.error << "\n";
        return 1;
    }

    const ScanSnapshot live = SystemScanner::scanNow(paths);
    const ManifestDocument reconciled = LiveReconciler::reconcile(loaded.document, live, paths, false);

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
            {"install_supported", it.reinstall.supported},
            {"uninstall_supported", it.uninstall.supported},
            {"drift_direction", it.driftDirection},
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
            {"sort_mode", sortModeToString(sortMode)},
            {"sort_descending", descending},
            {"counts", countsObj},
            {"stacks", stackArray},
            {"items", itemArray},
        };
        out << QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Indented));
        return 0;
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
    if (!manifestPath.isEmpty()) {
        const auto loaded = ManifestStore::loadFromFile(manifestPath);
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
        || arg1 == QLatin1String("plan") || arg1 == QLatin1String("skill")
        || arg1 == QLatin1String("--pkexec-pacman")) {
        return false;
    }
    // Positional manifest path opens the GUI directly (`omakit manifest.json`).
    return !arg1.startsWith(QLatin1Char('-')) && arg1.endsWith(QLatin1String(".json"), Qt::CaseInsensitive);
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
        || (!cmd.startsWith(QLatin1Char('-')) && cmd.endsWith(QLatin1String(".json"), Qt::CaseInsensitive))) {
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
    if (cmd == QLatin1String("plan")) {
        result.exitCode = cmdPlan(rest, paths);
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
