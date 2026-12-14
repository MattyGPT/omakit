#include "manifeststore.h"

#include "livereconciler.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QMap>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>

namespace omakit {

namespace {

QString redactSecrets(const QString &text) {
    if (text.isEmpty())
        return text;

    static const QRegularExpression secretLineRe(
        QStringLiteral(
            R"(^([+-]?\s*(?:export\s+)?["']?[A-Za-z0-9_.-]*(?:PASSWORD|PASSWD|SECRET|TOKEN|API_KEY|APIKEY|PRIVATE_KEY|ACCESS_KEY|AUTH_KEY|CLIENT_SECRET)[A-Za-z0-9_.-]*["']?\s*[:=]\s*)(.+)$)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression bearerRe(
        QStringLiteral(R"((Bearer\s+)[A-Za-z0-9._~+/=-]{8,})"),
        QRegularExpression::CaseInsensitiveOption);

    const QStringList inputLines = text.split(QLatin1Char('\n'));
    QStringList outLines;
    outLines.reserve(inputLines.size());

    bool inPrivateKey = false;
    for (QString line : inputLines) {
        if (line.contains(QLatin1String("BEGIN")) && line.contains(QLatin1String("PRIVATE KEY"))) {
            inPrivateKey = true;
            outLines.append(QStringLiteral("[REDACTED PRIVATE KEY BLOCK]"));
            continue;
        }
        if (inPrivateKey) {
            if (line.contains(QLatin1String("END")) && line.contains(QLatin1String("PRIVATE KEY")))
                inPrivateKey = false;
            continue;
        }

        if (!line.contains(QLatin1String("org.freedesktop.impl.portal.Secret="))) {
            const QRegularExpressionMatch m = secretLineRe.match(line);
            if (m.hasMatch()) {
                const QString prefix = m.captured(1);
                const QString rawVal = m.captured(2).trimmed();
                if (rawVal.startsWith(QLatin1Char('"')) && rawVal.endsWith(QLatin1String("\","))) {
                    line = prefix + QStringLiteral("\"[REDACTED]\",");
                } else if (rawVal.startsWith(QLatin1Char('"')) && rawVal.endsWith(QLatin1Char('"'))) {
                    line = prefix + QStringLiteral("\"[REDACTED]\"");
                } else if (rawVal.startsWith(QLatin1Char('\'')) && rawVal.endsWith(QLatin1Char('\''))) {
                    line = prefix + QStringLiteral("'[REDACTED]'");
                } else {
                    line = prefix + QStringLiteral("[REDACTED]");
                }
            }
        }

        line.replace(bearerRe, QStringLiteral("\\1[REDACTED]"));
        outLines.append(line);
    }

    return outLines.join(QLatin1Char('\n'));
}

QJsonValue redactJsonSnippets(const QJsonValue &val, const QString &keyHint = {}) {
    if (val.isObject()) {
        const QJsonObject inObj = val.toObject();
        QJsonObject outObj;
        for (auto it = inObj.constBegin(); it != inObj.constEnd(); ++it)
            outObj.insert(it.key(), redactJsonSnippets(it.value(), it.key()));
        return outObj;
    }
    if (val.isArray()) {
        const QJsonArray inArr = val.toArray();
        QJsonArray outArr;
        for (const QJsonValue &el : inArr)
            outArr.append(redactJsonSnippets(el, keyHint));
        return outArr;
    }
    if (val.isString()) {
        if (keyHint == QLatin1String("diff") || keyHint == QLatin1String("unified_diff")
            || keyHint == QLatin1String("content") || keyHint == QLatin1String("_raw_excerpt")) {
            return redactSecrets(val.toString());
        }
    }
    return val;
}

QStringList toStringList(const QJsonValue &val) {
    QStringList out;
    if (!val.isArray())
        return out;
    const QJsonArray arr = val.toArray();
    out.reserve(arr.size());
    for (const QJsonValue &el : arr) {
        if (el.isString())
            out.append(el.toString());
    }
    return out;
}

QJsonArray fromStringList(const QStringList &list) {
    QJsonArray arr;
    for (const QString &s : list)
        arr.append(s);
    return arr;
}

ActionSpec parseActionSpec(const QJsonObject &obj) {
    ActionSpec spec;
    spec.supported = obj.value(QStringLiteral("supported")).toBool(false);
    spec.method = obj.value(QStringLiteral("method")).toString();
    spec.commands = toStringList(obj.value(QStringLiteral("commands")));
    spec.requiresElevation = obj.value(QStringLiteral("requires_elevation")).toBool(false);
    spec.notes = obj.value(QStringLiteral("notes")).toString();
    spec.tier1Commands = toStringList(obj.value(QStringLiteral("tier1_commands")));
    return spec;
}

QJsonObject serializeActionSpec(const ActionSpec &spec, bool includeNotesWhenEmpty = false) {
    QJsonObject obj;
    obj.insert(QStringLiteral("supported"), spec.supported);
    obj.insert(QStringLiteral("method"), spec.method);
    obj.insert(QStringLiteral("commands"), fromStringList(spec.commands));
    obj.insert(QStringLiteral("requires_elevation"), spec.requiresElevation);
    if (!spec.notes.isEmpty() || includeNotesWhenEmpty)
        obj.insert(QStringLiteral("notes"), spec.notes);
    if (!spec.tier1Commands.isEmpty())
        obj.insert(QStringLiteral("tier1_commands"), fromStringList(spec.tier1Commands));
    return obj;
}

CheckSpec parseCheckSpec(const QJsonObject &obj) {
    CheckSpec spec;
    spec.type = obj.value(QStringLiteral("type")).toString();
    spec.target = obj.value(QStringLiteral("target")).toString();
    spec.expected = obj.value(QStringLiteral("expected")).toString();
    return spec;
}

QJsonObject serializeCheckSpec(const CheckSpec &spec) {
    QJsonObject obj;
    obj.insert(QStringLiteral("type"), spec.type);
    obj.insert(QStringLiteral("target"), spec.target);
    obj.insert(QStringLiteral("expected"), spec.expected);
    return obj;
}

SourceInfo parseSourceInfo(const QJsonObject &obj) {
    SourceInfo src;
    src.type = obj.value(QStringLiteral("type")).toString();
    src.repo = obj.value(QStringLiteral("repo")).toString();
    src.url = obj.value(QStringLiteral("url")).toString();
    src.commit = obj.value(QStringLiteral("commit")).toString();
    src.version = obj.value(QStringLiteral("version")).toString();
    src.stock = obj.value(QStringLiteral("stock")).toString();
    src.current = obj.value(QStringLiteral("current")).toString();
    return src;
}

QJsonObject serializeSourceInfo(const SourceInfo &src) {
    QJsonObject obj;
    if (!src.type.isEmpty())
        obj.insert(QStringLiteral("type"), src.type);
    if (!src.repo.isEmpty())
        obj.insert(QStringLiteral("repo"), src.repo);
    if (!src.url.isEmpty())
        obj.insert(QStringLiteral("url"), src.url);
    if (!src.commit.isEmpty())
        obj.insert(QStringLiteral("commit"), src.commit);
    if (!src.version.isEmpty())
        obj.insert(QStringLiteral("version"), src.version);
    if (!src.stock.isEmpty())
        obj.insert(QStringLiteral("stock"), src.stock);
    if (!src.current.isEmpty())
        obj.insert(QStringLiteral("current"), src.current);
    return obj;
}

ConfigDiffInfo parseConfigDiff(const QJsonObject &obj) {
    ConfigDiffInfo diff;
    diff.stockPath = obj.value(QStringLiteral("stock_path")).toString();
    diff.unifiedDiff = redactSecrets(obj.value(QStringLiteral("unified_diff")).toString());
    diff.sha256 = obj.value(QStringLiteral("sha256")).toString();
    diff.content = redactSecrets(obj.value(QStringLiteral("content")).toString());
    return diff;
}

QJsonObject serializeConfigDiff(const ConfigDiffInfo &diff) {
    QJsonObject obj;
    obj.insert(QStringLiteral("stock_path"), diff.stockPath);
    obj.insert(QStringLiteral("unified_diff"), redactSecrets(diff.unifiedDiff));
    obj.insert(QStringLiteral("sha256"), diff.sha256);
    if (!diff.content.isEmpty())
        obj.insert(QStringLiteral("content"), redactSecrets(diff.content));
    return obj;
}

QJsonArray serializeStacks(const QList<CompositeStack> &stacks) {
    QJsonArray arr;
    for (const CompositeStack &st : stacks) {
        QJsonObject obj;
        obj.insert(QStringLiteral("id"), st.id);
        obj.insert(QStringLiteral("name"), st.name);
        obj.insert(QStringLiteral("portability"), portabilityToString(st.portability));
        obj.insert(QStringLiteral("summary"), st.summary);
        obj.insert(QStringLiteral("detect_paths"), fromStringList(st.detectPaths));
        obj.insert(QStringLiteral("reinstall_commands"), fromStringList(st.reinstallCommands));
        obj.insert(QStringLiteral("uninstall_commands"), fromStringList(st.uninstallCommands));
        obj.insert(QStringLiteral("warnings"), fromStringList(st.warnings));
        obj.insert(QStringLiteral("member_ids"), fromStringList(st.memberIds));
        arr.append(obj);
    }
    return arr;
}

QJsonArray serializePayloadFiles(const QList<PayloadFile> &files, bool forSemanticHash) {
    QJsonArray arr;
    for (const PayloadFile &pf : files) {
        QJsonObject o;
        o.insert(QStringLiteral("target_path"), pf.targetPath);
        if (!pf.content.isEmpty())
            o.insert(QStringLiteral("content"), redactSecrets(pf.content));
        if (!pf.bundleRelPath.isEmpty() && !forSemanticHash)
            o.insert(QStringLiteral("bundle_rel_path"), pf.bundleRelPath);
        o.insert(QStringLiteral("mode"), pf.mode);
        if (pf.isBinary)
            o.insert(QStringLiteral("is_binary"), true);
        arr.append(o);
    }
    return arr;
}

QList<PayloadFile> parsePayloadFiles(const QJsonValue &val) {
    QList<PayloadFile> out;
    if (!val.isArray())
        return out;
    for (const QJsonValue &el : val.toArray()) {
        if (!el.isObject())
            continue;
        const QJsonObject o = el.toObject();
        PayloadFile pf;
        pf.targetPath = o.value(QStringLiteral("target_path")).toString();
        pf.content = redactSecrets(o.value(QStringLiteral("content")).toString());
        pf.bundleRelPath = o.value(QStringLiteral("bundle_rel_path")).toString();
        pf.mode = o.value(QStringLiteral("mode")).toInt(0644);
        pf.isBinary = o.value(QStringLiteral("is_binary")).toBool(false);
        if (!pf.targetPath.isEmpty())
            out.append(pf);
    }
    return out;
}

QJsonObject serializeTimestamps(const CustomizationItem &it) {
    QJsonObject ts;
    if (it.machineCreatedAt.isValid())
        ts.insert(QStringLiteral("machine_created_at"), formatIsoTimestamp(it.machineCreatedAt));
    if (it.machineModifiedAt.isValid())
        ts.insert(QStringLiteral("machine_modified_at"), formatIsoTimestamp(it.machineModifiedAt));
    if (!it.machineTimestampSource.isEmpty())
        ts.insert(QStringLiteral("machine_timestamp_source"), it.machineTimestampSource);
    if (it.manifestAddedAt.isValid())
        ts.insert(QStringLiteral("manifest_added_at"), formatIsoTimestamp(it.manifestAddedAt));
    if (it.manifestUpdatedAt.isValid())
        ts.insert(QStringLiteral("manifest_updated_at"), formatIsoTimestamp(it.manifestUpdatedAt));
    if (it.upstreamCommitAt.isValid())
        ts.insert(QStringLiteral("upstream_commit_at"), formatIsoTimestamp(it.upstreamCommitAt));
    return ts;
}

QJsonObject serializeItemObject(const CustomizationItem &it, bool forSemanticHash) {
    QJsonObject obj;
    obj.insert(QStringLiteral("id"), it.id);
    obj.insert(QStringLiteral("category"), it.category);
    obj.insert(QStringLiteral("subcategory"), it.subcategory);
    obj.insert(QStringLiteral("name"), it.name);
    obj.insert(QStringLiteral("description"), it.description);
    obj.insert(QStringLiteral("portability"), portabilityToString(it.portability));
    obj.insert(QStringLiteral("status"),
               it.manifestStatus.isEmpty() ? (it.active ? QStringLiteral("active") : QStringLiteral("inactive"))
                                           : it.manifestStatus);
    obj.insert(QStringLiteral("active"), it.active);
    obj.insert(QStringLiteral("source"), serializeSourceInfo(it.source));
    obj.insert(QStringLiteral("reinstall"), serializeActionSpec(it.reinstall));
    obj.insert(QStringLiteral("uninstall"), serializeActionSpec(it.uninstall, true));
    obj.insert(QStringLiteral("check_installed"), serializeCheckSpec(it.checkInstalled));
    obj.insert(QStringLiteral("paths"), fromStringList(it.paths));
    obj.insert(QStringLiteral("backup_paths"), fromStringList(it.backupPaths));
    obj.insert(QStringLiteral("warnings"), fromStringList(it.warnings));
    obj.insert(QStringLiteral("stack_ids"), fromStringList(it.stackIds));
    if (!it.localModifications.isEmpty())
        obj.insert(QStringLiteral("local_modifications"), fromStringList(it.localModifications));
    if (!it.configDiff.stockPath.isEmpty() || !it.configDiff.unifiedDiff.isEmpty()
        || !it.configDiff.sha256.isEmpty() || !it.configDiff.content.isEmpty()) {
        obj.insert(QStringLiteral("config_diff"), serializeConfigDiff(it.configDiff));
    }
    if (!it.payloadFiles.isEmpty())
        obj.insert(QStringLiteral("payload_files"), serializePayloadFiles(it.payloadFiles, forSemanticHash));
    if (!it.details.isEmpty()) {
        QVariantMap detailsCopy = it.details;
        if (forSemanticHash)
            detailsCopy.remove(QStringLiteral("install_date"));
        if (!detailsCopy.isEmpty())
            obj.insert(QStringLiteral("details"), QJsonObject::fromVariantMap(detailsCopy));
    }
    if (!forSemanticHash) {
        if (!it.userNote.trimmed().isEmpty())
            obj.insert(QStringLiteral("user_note"), it.userNote);
        const QJsonObject ts = serializeTimestamps(it);
        if (!ts.isEmpty())
            obj.insert(QStringLiteral("timestamps"), ts);
    }
    return obj;
}

QJsonArray serializeItems(const QList<CustomizationItem> &items, bool forSemanticHash) {
    QJsonArray arr;
    for (const CustomizationItem &it : items)
        arr.append(serializeItemObject(it, forSemanticHash));
    return arr;
}

QJsonObject serializeSummary(const QList<CustomizationItem> &items) {
    QMap<QString, int> byCategory;
    QMap<QString, int> byPortability;
    for (const CustomizationItem &it : items) {
        byCategory[it.category] += 1;
        byPortability[portabilityToString(it.portability)] += 1;
    }

    QJsonObject catObj;
    for (auto it = byCategory.constBegin(); it != byCategory.constEnd(); ++it)
        catObj.insert(it.key(), it.value());

    QJsonObject portObj;
    for (auto it = byPortability.constBegin(); it != byPortability.constEnd(); ++it)
        portObj.insert(it.key(), it.value());

    QJsonObject summary;
    summary.insert(QStringLiteral("total_items"), items.size());
    summary.insert(QStringLiteral("by_category"), catObj);
    summary.insert(QStringLiteral("by_portability"), portObj);
    return summary;
}

QString mdEscapeInline(QString s) {
    s.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return s.trimmed();
}

} // namespace

ManifestStore::LoadResult ManifestStore::loadFromFile(const QString &filePath) {
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return {false, {}, QStringLiteral("Failed to open manifest '%1': %2").arg(filePath, file.errorString())};
    }
    return parseJson(file.readAll(), filePath);
}

ManifestStore::LoadResult ManifestStore::parseJson(const QByteArray &jsonBytes, const QString &sourcePath) {
    QJsonParseError err;
    const QJsonDocument jdoc = QJsonDocument::fromJson(jsonBytes, &err);
    if (err.error != QJsonParseError::NoError || !jdoc.isObject()) {
        return {false, {},
                QStringLiteral("Invalid manifest JSON (%1 at offset %2)")
                    .arg(err.errorString())
                    .arg(err.offset)};
    }

    const QJsonObject root = jdoc.object();
    const bool hasItems = root.contains(QStringLiteral("items")) && root.value(QStringLiteral("items")).isArray();
    const bool hasMeta = root.contains(QStringLiteral("meta")) && root.value(QStringLiteral("meta")).isObject();
    if (!hasItems && !hasMeta) {
        return {false, {}, QStringLiteral("JSON file is not an Omarchy customization manifest (missing meta/items)")};
    }

    ManifestDocument doc;
    doc.sourcePath = sourcePath;

    const QJsonObject meta = root.value(QStringLiteral("meta")).toObject();
    doc.schemaVersion = meta.value(QStringLiteral("schema_version")).toString(QStringLiteral("1.0"));
    doc.generatorVersion = meta.value(QStringLiteral("generator_version")).toString();
    doc.generatedAt = meta.value(QStringLiteral("generated_at")).toString();
    doc.semanticHash = meta.value(QStringLiteral("semantic_hash")).toString();

    const QJsonObject machineObj = meta.value(QStringLiteral("machine")).toObject();
    doc.machine.hostname = machineObj.value(QStringLiteral("hostname")).toString();
    doc.machine.user = machineObj.value(QStringLiteral("user")).toString();
    doc.machine.kernel = machineObj.value(QStringLiteral("kernel")).toString();
    doc.machine.arch = machineObj.value(QStringLiteral("arch")).toString();
    doc.machine.omarchyVersion = machineObj.value(QStringLiteral("omarchy_version")).toString();
    doc.machine.omarchyPackage = machineObj.value(QStringLiteral("omarchy_package")).toString();
    doc.machine.omarchyChannel = machineObj.value(QStringLiteral("omarchy_channel")).toString();
    doc.machine.omarchyRepoUrl = machineObj.value(QStringLiteral("omarchy_repo_url")).toString();
    doc.machine.hardwareModel = machineObj.value(QStringLiteral("hardware_model")).toString();
    doc.machine.cpu = machineObj.value(QStringLiteral("cpu")).toString();
    doc.machine.memoryGiB = machineObj.value(QStringLiteral("memory_gib")).toDouble(0.0);
    doc.machine.gpus = toStringList(machineObj.value(QStringLiteral("gpus")));
    doc.machine.hyprlandPackage = machineObj.value(QStringLiteral("hyprland_package")).toString();
    doc.machine.installDate = machineObj.value(QStringLiteral("install_date")).toString();

    if (root.value(QStringLiteral("raw_sections")).isObject()) {
        doc.rawSections = redactJsonSnippets(root.value(QStringLiteral("raw_sections"))).toObject();
    }

    // Build plugin active lookup from raw_sections.plugins to disambiguate
    // plugins whose status is "locally_modified" in v1.0 manifests.
    QHash<QString, bool> rawPluginActive;
    const QJsonArray rawPlugins = doc.rawSections.value(QStringLiteral("plugins")).toArray();
    for (const QJsonValue &pv : rawPlugins) {
        const QJsonObject po = pv.toObject();
        const QString pid = po.value(QStringLiteral("id")).toString();
        if (!pid.isEmpty() && po.contains(QStringLiteral("active")))
            rawPluginActive.insert(pid, po.value(QStringLiteral("active")).toBool(true));
    }

    // Parse composite_stacks
    const QJsonArray stacksArr = root.value(QStringLiteral("composite_stacks")).toArray();
    doc.stacks.reserve(stacksArr.size());
    int stackIdx = 0;
    for (const QJsonValue &sv : stacksArr) {
        if (!sv.isObject())
            continue;
        const QJsonObject so = sv.toObject();
        CompositeStack st;
        st.manifestIndex = stackIdx++;
        st.id = so.value(QStringLiteral("id")).toString();
        st.name = so.value(QStringLiteral("name")).toString();
        st.summary = so.value(QStringLiteral("summary")).toString();
        st.portability = portabilityFromString(so.value(QStringLiteral("portability")).toString());
        st.detectPaths = toStringList(so.value(QStringLiteral("detect_paths")));
        st.memberIds = toStringList(so.value(QStringLiteral("member_ids")));
        st.reinstallCommands = toStringList(so.value(QStringLiteral("reinstall_commands")));
        st.uninstallCommands = toStringList(so.value(QStringLiteral("uninstall_commands")));
        st.warnings = toStringList(so.value(QStringLiteral("warnings")));
        st.totalMemberCount = st.memberIds.size();
        doc.stacks.append(st);
    }

    // Parse items
    const QDateTime docGenDt = parseIsoTimestamp(doc.generatedAt);
    const QJsonArray itemsArr = root.value(QStringLiteral("items")).toArray();
    doc.items.reserve(itemsArr.size());
    int itemIdx = 0;
    for (const QJsonValue &iv : itemsArr) {
        if (!iv.isObject())
            continue;
        const QJsonObject io = iv.toObject();
        CustomizationItem it;
        it.manifestIndex = itemIdx++;
        it.id = io.value(QStringLiteral("id")).toString();
        it.category = io.value(QStringLiteral("category")).toString();
        it.subcategory = io.value(QStringLiteral("subcategory")).toString();
        it.name = io.value(QStringLiteral("name")).toString();
        it.description = io.value(QStringLiteral("description")).toString();
        it.portability = portabilityFromString(io.value(QStringLiteral("portability")).toString());
        it.manifestStatus = io.value(QStringLiteral("status")).toString();
        it.source = parseSourceInfo(io.value(QStringLiteral("source")).toObject());
        it.reinstall = parseActionSpec(io.value(QStringLiteral("reinstall")).toObject());
        if (io.value(QStringLiteral("uninstall")).isObject())
            it.uninstall = parseActionSpec(io.value(QStringLiteral("uninstall")).toObject());
        if (io.value(QStringLiteral("check_installed")).isObject())
            it.checkInstalled = parseCheckSpec(io.value(QStringLiteral("check_installed")).toObject());

        it.paths = toStringList(io.value(QStringLiteral("paths")));
        it.backupPaths = toStringList(io.value(QStringLiteral("backup_paths")));
        it.warnings = toStringList(io.value(QStringLiteral("warnings")));
        it.localModifications = toStringList(io.value(QStringLiteral("local_modifications")));
        it.stackIds = toStringList(io.value(QStringLiteral("stack_ids")));
        if (io.value(QStringLiteral("config_diff")).isObject())
            it.configDiff = parseConfigDiff(io.value(QStringLiteral("config_diff")).toObject());
        if (io.value(QStringLiteral("payload_files")).isArray())
            it.payloadFiles = parsePayloadFiles(io.value(QStringLiteral("payload_files")));
        if (io.value(QStringLiteral("details")).isObject())
            it.details = io.value(QStringLiteral("details")).toObject().toVariantMap();
        it.userNote = io.value(QStringLiteral("user_note")).toString();
        it.originalPortability = it.portability;

        if (io.value(QStringLiteral("timestamps")).isObject()) {
            const QJsonObject ts = io.value(QStringLiteral("timestamps")).toObject();
            it.machineCreatedAt = parseIsoTimestamp(ts.value(QStringLiteral("machine_created_at")).toString());
            it.machineModifiedAt = parseIsoTimestamp(ts.value(QStringLiteral("machine_modified_at")).toString());
            it.machineTimestampSource = ts.value(QStringLiteral("machine_timestamp_source")).toString();
            it.manifestAddedAt = parseIsoTimestamp(ts.value(QStringLiteral("manifest_added_at")).toString());
            it.manifestUpdatedAt = parseIsoTimestamp(ts.value(QStringLiteral("manifest_updated_at")).toString());
            it.upstreamCommitAt = parseIsoTimestamp(ts.value(QStringLiteral("upstream_commit_at")).toString());
        }

        // Backward-compatible v1.0/v1.1 timestamp synthesis
        const QDateTime legacyInstallDt =
            parseIsoTimestamp(it.details.value(QStringLiteral("install_date")).toString());
        if (!it.machineCreatedAt.isValid() && legacyInstallDt.isValid())
            it.machineCreatedAt = legacyInstallDt;
        if (!it.machineModifiedAt.isValid() && legacyInstallDt.isValid()) {
            it.machineModifiedAt = legacyInstallDt;
            if (it.machineTimestampSource.isEmpty())
                it.machineTimestampSource = QStringLiteral("pacman_db");
        }
        if (!it.manifestUpdatedAt.isValid()) {
            if (it.machineModifiedAt.isValid())
                it.manifestUpdatedAt = it.machineModifiedAt;
            else if (docGenDt.isValid())
                it.manifestUpdatedAt = docGenDt;
        }
        if (!it.manifestAddedAt.isValid()) {
            if (it.machineCreatedAt.isValid())
                it.manifestAddedAt = it.machineCreatedAt;
            else
                it.manifestAddedAt = it.manifestUpdatedAt;
        }

        if (io.contains(QStringLiteral("active")) && io.value(QStringLiteral("active")).isBool()) {
            it.active = io.value(QStringLiteral("active")).toBool();
        } else if (it.manifestStatus == QLatin1String("inactive")) {
            it.active = false;
        } else if (it.category == QLatin1String("plugins")) {
            const QString pid = it.id.startsWith(QLatin1String("plugin:")) ? it.id.mid(7) : it.name;
            if (it.checkInstalled.type == QLatin1String("plugin_active") && !it.checkInstalled.expected.isEmpty()) {
                it.active = (it.checkInstalled.expected == QLatin1String("active"));
            } else if (rawPluginActive.contains(pid)) {
                it.active = rawPluginActive.value(pid);
            } else {
                it.active = true;
            }
        } else {
            it.active = true;
        }

        doc.items.append(it);
    }

    // Synthesize any missing v1.1 fields (and hoist raw_sections config diffs onto items).
    LiveReconciler::synthesizeMissingMetadata(doc);

    // Ensure hoisted config diffs are strictly secret-redacted as well.
    for (CustomizationItem &it : doc.items) {
        if (!it.configDiff.unifiedDiff.isEmpty())
            it.configDiff.unifiedDiff = redactSecrets(it.configDiff.unifiedDiff);
        if (!it.configDiff.content.isEmpty())
            it.configDiff.content = redactSecrets(it.configDiff.content);
    }

    if (doc.semanticHash.isEmpty())
        doc.semanticHash = computeSemanticHash(doc);

    return {true, doc, {}};
}

QJsonDocument ManifestStore::toJsonDocument(const ManifestDocument &doc) {
    QJsonObject machineObj;
    machineObj.insert(QStringLiteral("hostname"), doc.machine.hostname);
    machineObj.insert(QStringLiteral("user"), doc.machine.user);
    machineObj.insert(QStringLiteral("kernel"), doc.machine.kernel);
    machineObj.insert(QStringLiteral("arch"), doc.machine.arch);
    machineObj.insert(QStringLiteral("omarchy_version"), doc.machine.omarchyVersion);
    machineObj.insert(QStringLiteral("omarchy_package"), doc.machine.omarchyPackage);
    machineObj.insert(QStringLiteral("omarchy_channel"), doc.machine.omarchyChannel);
    machineObj.insert(QStringLiteral("omarchy_repo_url"), doc.machine.omarchyRepoUrl);
    machineObj.insert(QStringLiteral("hardware_model"), doc.machine.hardwareModel);
    machineObj.insert(QStringLiteral("cpu"), doc.machine.cpu);
    machineObj.insert(QStringLiteral("memory_gib"), doc.machine.memoryGiB);
    machineObj.insert(QStringLiteral("gpus"), fromStringList(doc.machine.gpus));
    machineObj.insert(QStringLiteral("hyprland_package"), doc.machine.hyprlandPackage);
    machineObj.insert(QStringLiteral("install_date"), doc.machine.installDate);

    QJsonObject metaObj;
    metaObj.insert(QStringLiteral("schema_version"), QStringLiteral("1.2"));
    metaObj.insert(QStringLiteral("generator_version"),
                   doc.generatorVersion.isEmpty() ? QStringLiteral(OMAKIT_VERSION) : doc.generatorVersion);
    metaObj.insert(QStringLiteral("generated_at"),
                   doc.generatedAt.isEmpty() ? QDateTime::currentDateTimeUtc().toString(Qt::ISODate) : doc.generatedAt);
    metaObj.insert(QStringLiteral("semantic_hash"),
                   doc.semanticHash.isEmpty() ? computeSemanticHash(doc) : doc.semanticHash);
    metaObj.insert(QStringLiteral("machine"), machineObj);

    QJsonObject root;
    root.insert(QStringLiteral("meta"), metaObj);
    root.insert(QStringLiteral("summary"), serializeSummary(doc.items));
    root.insert(QStringLiteral("composite_stacks"), serializeStacks(doc.stacks));
    root.insert(QStringLiteral("items"), serializeItems(doc.items, false));
    root.insert(QStringLiteral("raw_sections"),
                doc.rawSections.isEmpty() ? QJsonObject{} : redactJsonSnippets(doc.rawSections).toObject());

    return QJsonDocument(root);
}

ManifestStore::SaveResult ManifestStore::saveToFile(const ManifestDocument &doc, const QString &filePath) {
    ManifestDocument toSave = doc;
    if (QFileInfo::exists(filePath)) {
        const auto existing = loadFromFile(filePath);
        if (existing.ok)
            preserveManifestTimestamps(toSave, existing.document);
    }
    const QDateTime fallbackDt = parseIsoTimestamp(toSave.generatedAt).isValid()
                                     ? parseIsoTimestamp(toSave.generatedAt)
                                     : QDateTime::currentDateTimeUtc();
    for (CustomizationItem &it : toSave.items) {
        if (!it.manifestUpdatedAt.isValid())
            it.manifestUpdatedAt = it.machineModifiedAt.isValid() ? it.machineModifiedAt : fallbackDt;
        if (!it.manifestAddedAt.isValid())
            it.manifestAddedAt = it.machineCreatedAt.isValid() ? it.machineCreatedAt : it.manifestUpdatedAt;
    }

    const QByteArray bytes = toJsonDocument(toSave).toJson(QJsonDocument::Indented);
    const QFileInfo fi(filePath);
    if (!fi.absolutePath().isEmpty() && !QDir().mkpath(fi.absolutePath())) {
        return {false, QStringLiteral("Failed to create parent directory: %1").arg(fi.absolutePath())};
    }

    QSaveFile file(filePath);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        return {false, QStringLiteral("Failed to open '%1' for writing: %2").arg(filePath, file.errorString())};
    }
    if (file.write(bytes) != bytes.size()) {
        file.cancelWriting();
        return {false, QStringLiteral("Failed writing manifest '%1': %2").arg(filePath, file.errorString())};
    }
    if (!file.commit()) {
        return {false, QStringLiteral("Failed to atomically commit '%1': %2").arg(filePath, file.errorString())};
    }
    return {true, {}};
}

QString ManifestStore::renderManualChecklistMarkdown(const ManifestDocument &doc, const QList<CustomizationItem> &items,
                                                     const QList<CompositeStack> &stacks) {
    QStringList out;
    auto w = [&](const QString &line) { out.append(line); };

    const QString host = doc.machine.hostname.isEmpty() ? QStringLiteral("Omarchy") : doc.machine.hostname;
    w(QStringLiteral("# Omakit Manual & Guided Checklist — `%1`").arg(host));
    w({});
    w(QStringLiteral("> **Generated:** `%1` · **Omarchy:** `%2` (%3) · **Schema:** `1.2`")
          .arg(doc.generatedAt.isEmpty() ? QDateTime::currentDateTime().toString(Qt::ISODate) : doc.generatedAt,
               doc.machine.omarchyVersion.isEmpty() ? QStringLiteral("unknown") : doc.machine.omarchyVersion,
               doc.machine.omarchyChannel.isEmpty() ? QStringLiteral("unknown") : doc.machine.omarchyChannel));
    w(QStringLiteral("> **Secrets:** Strictly redacted from all embedded snippets and diffs."));
    w({});

    QList<CustomizationItem> manualItems;
    QList<CustomizationItem> automatedItems;
    for (const CustomizationItem &it : items) {
        if (it.liveStatus == LiveStatus::ManualOnly || !it.reinstall.supported || !it.uninstall.supported)
            manualItems.append(it);
        else
            automatedItems.append(it);
    }

    w(QStringLiteral("## Summary"));
    w({});
    w(QStringLiteral("- **Tracked Items:** %1 (%2 manual/guided, %3 automated)")
          .arg(items.size())
          .arg(manualItems.size())
          .arg(automatedItems.size()));
    w(QStringLiteral("- **Composite Feature Stacks:** %1").arg(stacks.size()));
    w({});

    if (!stacks.isEmpty()) {
        w(QStringLiteral("## Composite Feature Stacks"));
        w({});
        for (const CompositeStack &st : stacks) {
            const QString stStatus = liveStatusToString(st.liveStatus);
            w(QStringLiteral("- [ ] **%1** (`%2`, `%3`, status: `%4`, %5/%6 members)")
                  .arg(mdEscapeInline(st.name), st.id, portabilityToString(st.portability), stStatus)
                  .arg(st.installedMemberCount)
                  .arg(st.totalMemberCount));
            if (!st.summary.isEmpty())
                w(QStringLiteral("  - %1").arg(mdEscapeInline(st.summary)));
            if (!st.warnings.isEmpty())
                w(QStringLiteral("  - **Warnings:** %1").arg(mdEscapeInline(st.warnings.join(QStringLiteral("; ")))));
            if (!st.reinstallCommands.isEmpty()) {
                w(QStringLiteral("  - Recreate commands:"));
                w(QStringLiteral("    ```bash"));
                for (const QString &cmd : st.reinstallCommands)
                    w(QStringLiteral("    %1").arg(redactSecrets(cmd)));
                w(QStringLiteral("    ```"));
            }
            if (!st.uninstallCommands.isEmpty()) {
                w(QStringLiteral("  - Uninstall commands:"));
                w(QStringLiteral("    ```bash"));
                for (const QString &cmd : st.uninstallCommands)
                    w(QStringLiteral("    %1").arg(redactSecrets(cmd)));
                w(QStringLiteral("    ```"));
            }
            w({});
        }
    }

    w(QStringLiteral("## Manual & Guided Items (%1)").arg(manualItems.size()));
    w({});
    if (manualItems.isEmpty()) {
        w(QStringLiteral("_No manual-only items in this checklist._"));
        w({});
    } else {
        QMap<QString, QList<CustomizationItem>> byCategory;
        for (const CustomizationItem &it : manualItems)
            byCategory[it.category.isEmpty() ? QStringLiteral("other") : it.category].append(it);

        for (auto catIt = byCategory.constBegin(); catIt != byCategory.constEnd(); ++catIt) {
            w(QStringLiteral("### `%1` (%2)").arg(catIt.key()).arg(catIt.value().size()));
            w({});
            for (const CustomizationItem &it : catIt.value()) {
                const QString statusStr = liveStatusToString(it.liveStatus);
                w(QStringLiteral("- [ ] **%1** (`%2` · `%3` · status: `%4`)")
                      .arg(mdEscapeInline(it.name), it.id, portabilityToString(it.portability), statusStr));
                if (!it.description.isEmpty())
                    w(QStringLiteral("  - %1").arg(mdEscapeInline(it.description)));
                if (!it.liveDetail.isEmpty())
                    w(QStringLiteral("  - **Live probe:** %1").arg(mdEscapeInline(it.liveDetail)));
                if (!it.source.url.isEmpty())
                    w(QStringLiteral("  - **Upstream:** %1").arg(it.source.url));
                if (!it.paths.isEmpty())
                    w(QStringLiteral("  - **Paths:** %1").arg(it.paths.join(QStringLiteral(", "))));
                if (!it.warnings.isEmpty())
                    w(QStringLiteral("  - **Warnings:** %1").arg(mdEscapeInline(it.warnings.join(QStringLiteral("; ")))));
                if (!it.reinstall.commands.isEmpty()) {
                    w(QStringLiteral("  - **Install / Recreate:**"));
                    w(QStringLiteral("    ```bash"));
                    for (const QString &cmd : it.reinstall.commands)
                        w(QStringLiteral("    %1").arg(redactSecrets(cmd)));
                    w(QStringLiteral("    ```"));
                }
                if (!it.uninstall.commands.isEmpty()) {
                    w(QStringLiteral("  - **Uninstall / Revert:**"));
                    w(QStringLiteral("    ```bash"));
                    for (const QString &cmd : it.uninstall.commands)
                        w(QStringLiteral("    %1").arg(redactSecrets(cmd)));
                    w(QStringLiteral("    ```"));
                }
                if (!it.configDiff.unifiedDiff.isEmpty()) {
                    w(QStringLiteral("  <details><summary>Config diff vs stock</summary>"));
                    w({});
                    w(QStringLiteral("  ```diff"));
                    for (const QString &dline : redactSecrets(it.configDiff.unifiedDiff).split(QLatin1Char('\n')))
                        w(QStringLiteral("  %1").arg(dline));
                    w(QStringLiteral("  ```"));
                    w(QStringLiteral("  </details>"));
                } else if (!it.configDiff.content.isEmpty()) {
                    w(QStringLiteral("  <details><summary>Config contents (redacted)</summary>"));
                    w({});
                    w(QStringLiteral("  ```"));
                    for (const QString &cline : redactSecrets(it.configDiff.content).split(QLatin1Char('\n')))
                        w(QStringLiteral("  %1").arg(cline));
                    w(QStringLiteral("  ```"));
                    w(QStringLiteral("  </details>"));
                }
                w({});
            }
        }
    }

    if (!automatedItems.isEmpty()) {
        w(QStringLiteral("## Automated Items Reference (%1)").arg(automatedItems.size()));
        w({});
        for (const CustomizationItem &it : automatedItems) {
            const QString cmd = !it.reinstall.commands.isEmpty() ? it.reinstall.commands.join(QStringLiteral(" && "))
                                                                 : QString();
            w(QStringLiteral("- [ ] `%1` (**%2**, `%3`, `%4`)%5")
                  .arg(it.id, mdEscapeInline(it.name), portabilityToString(it.portability),
                       liveStatusToString(it.liveStatus),
                       cmd.isEmpty() ? QString() : QStringLiteral(" — `%1`").arg(mdEscapeInline(redactSecrets(cmd)))));
        }
        w({});
    }

    return out.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

ManifestStore::SaveResult ManifestStore::saveTextAtomically(const QString &content, const QString &filePath) {
    const QFileInfo fi(filePath);
    if (!fi.absolutePath().isEmpty() && !QDir().mkpath(fi.absolutePath())) {
        return {false, QStringLiteral("Failed to create parent directory: %1").arg(fi.absolutePath())};
    }

    const QByteArray bytes = content.toUtf8();
    QSaveFile file(filePath);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        return {false, QStringLiteral("Failed to open '%1' for writing: %2").arg(filePath, file.errorString())};
    }
    if (file.write(bytes) != bytes.size()) {
        file.cancelWriting();
        return {false, QStringLiteral("Failed writing file '%1': %2").arg(filePath, file.errorString())};
    }
    if (!file.commit()) {
        return {false, QStringLiteral("Failed to atomically commit '%1': %2").arg(filePath, file.errorString())};
    }
    return {true, {}};
}

QString ManifestStore::computeSemanticHash(const ManifestDocument &doc) {
    QJsonObject payload;
    payload.insert(QStringLiteral("composite_stacks"), serializeStacks(doc.stacks));
    payload.insert(QStringLiteral("items"), serializeItems(doc.items, true));
    payload.insert(QStringLiteral("summary"), serializeSummary(doc.items));
    const QByteArray canonical = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    const QByteArray digest = QCryptographicHash::hash(canonical, QCryptographicHash::Sha256).toHex();
    return QString::fromLatin1(digest.left(16));
}

QString ManifestStore::computeItemFingerprint(const CustomizationItem &item) {
    const QByteArray canonical = QJsonDocument(serializeItemObject(item, true)).toJson(QJsonDocument::Compact);
    const QByteArray digest = QCryptographicHash::hash(canonical, QCryptographicHash::Sha256).toHex();
    return QString::fromLatin1(digest.left(16));
}

void ManifestStore::preserveManifestTimestamps(ManifestDocument &nextDoc, const ManifestDocument &previousDoc) {
    // Compare both documents in canonical synthesized form so unsynthesized
    // in-memory docs match manifests loaded via loadFromFile().
    ManifestDocument canonicalNext = nextDoc;
    LiveReconciler::synthesizeMissingMetadata(canonicalNext);

    QHash<QString, QString> prevFingerprints;
    QHash<QString, QDateTime> prevAdded;
    QHash<QString, QDateTime> prevUpdated;
    prevFingerprints.reserve(previousDoc.items.size());
    prevAdded.reserve(previousDoc.items.size());
    prevUpdated.reserve(previousDoc.items.size());

    for (const CustomizationItem &prev : previousDoc.items) {
        prevFingerprints.insert(prev.id, computeItemFingerprint(prev));
        if (prev.manifestAddedAt.isValid())
            prevAdded.insert(prev.id, prev.manifestAddedAt);
        if (prev.manifestUpdatedAt.isValid())
            prevUpdated.insert(prev.id, prev.manifestUpdatedAt);
    }

    const QDateTime nowUtc = parseIsoTimestamp(nextDoc.generatedAt).isValid()
                                 ? parseIsoTimestamp(nextDoc.generatedAt)
                                 : QDateTime::currentDateTimeUtc();

    for (int i = 0; i < nextDoc.items.size(); ++i) {
        CustomizationItem &it = nextDoc.items[i];
        if (prevAdded.contains(it.id))
            it.manifestAddedAt = prevAdded.value(it.id);
        else if (!it.manifestAddedAt.isValid())
            it.manifestAddedAt = nowUtc;

        const QString curFp = computeItemFingerprint(canonicalNext.items.at(i));
        if (prevFingerprints.contains(it.id) && prevFingerprints.value(it.id) == curFp
            && prevUpdated.contains(it.id)) {
            it.manifestUpdatedAt = prevUpdated.value(it.id);
        } else if (!it.manifestUpdatedAt.isValid() || prevFingerprints.contains(it.id)) {
            it.manifestUpdatedAt = nowUtc;
        }
    }
}

} // namespace omakit
