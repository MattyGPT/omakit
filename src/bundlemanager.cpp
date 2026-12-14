#include "bundlemanager.h"

#include "actionplanner.h"
#include "diffutil.h"
#include "livereconciler.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSet>
#include <QTemporaryDir>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <sys/stat.h>

namespace omakit {
namespace {

constexpr qint64 kMaxEmbeddedFileBytes = 262144; // 256 KiB per embedded text file
constexpr qint64 kMaxBundleFileBytes = 32 * 1024 * 1024; // 32 MiB per bundle asset

bool isPathWithin(const QString &cleanPath, const QString &cleanRoot) {
    if (cleanPath.isEmpty() || cleanRoot.isEmpty())
        return false;
    if (cleanRoot == QLatin1String("/"))
        return cleanPath.startsWith(QLatin1Char('/'));
    return cleanPath == cleanRoot || cleanPath.startsWith(cleanRoot + QLatin1Char('/'));
}

bool isSafeUserPayloadPath(const QString &expandedPath, const SystemPaths &paths) {
    const QString clean = QDir::cleanPath(expandedPath);
    const QString homeClean = QDir::cleanPath(paths.homeDir);
    if (clean.isEmpty() || homeClean.isEmpty() || !isPathWithin(clean, homeClean))
        return false;
    if (ActionPlanner::isProtectedSystemPath(clean, paths))
        return false;
    const QFileInfo fi(clean);
    if (fi.exists()) {
        const QString canon = fi.canonicalFilePath();
        if (canon.isEmpty() || !isPathWithin(canon, homeClean) || ActionPlanner::isProtectedSystemPath(canon, paths))
            return false;
    }
    return true;
}

bool isBinaryData(const QByteArray &bytes) {
    const qsizetype limit = std::min<qsizetype>(bytes.size(), 4096);
    return bytes.left(limit).contains('\0');
}

int countRedactedLines(const QString &raw, const QString &redacted) {
    if (raw == redacted)
        return 0;
    const QStringList a = raw.split(QLatin1Char('\n'));
    const QStringList b = redacted.split(QLatin1Char('\n'));
    int count = 0;
    const int n = std::min(a.size(), b.size());
    for (int i = 0; i < n; ++i) {
        if (a.at(i) != b.at(i) && b.at(i).contains(QLatin1String("[REDACTED")))
            ++count;
    }
    return std::max(1, count);
}

QString sanitizeBundleSlug(const QString &id) {
    QString out;
    out.reserve(id.size());
    for (const QChar &ch : id) {
        if ((ch >= QLatin1Char('a') && ch <= QLatin1Char('z'))
            || (ch >= QLatin1Char('A') && ch <= QLatin1Char('Z'))
            || (ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))
            || ch == QLatin1Char('.') || ch == QLatin1Char('_') || ch == QLatin1Char('-')) {
            out.append(ch);
        } else {
            out.append(QLatin1Char('_'));
        }
    }
    if (out.isEmpty() || out == QLatin1String(".") || out == QLatin1String(".."))
        return QStringLiteral("item");
    return out;
}

bool itemIncludedByOptions(const CustomizationItem &it, const BundleManager::ExportOptions &opts) {
    if (it.ignored)
        return false;
    switch (it.portability) {
    case Portability::Portable: return true;
    case Portability::Personal: return opts.includePersonal;
    case Portability::MachineSpecific: return opts.includeMachineSpecific;
    }
    return true;
}

bool stackIncludedByOptions(const CompositeStack &st, const BundleManager::ExportOptions &opts) {
    switch (st.portability) {
    case Portability::Portable: return true;
    case Portability::Personal: return opts.includePersonal;
    case Portability::MachineSpecific: return opts.includeMachineSpecific;
    }
    return true;
}

bool itemSupportsPayloadCollection(const CustomizationItem &it) {
    if (it.category == QLatin1String("configs") || it.category == QLatin1String("hooks")
        || it.category == QLatin1String("webapps") || it.category == QLatin1String("fonts")) {
        return true;
    }
    if (it.category == QLatin1String("services")
        && (it.subcategory == QLatin1String("user") || it.subcategory == QLatin1String("user-dropin"))) {
        return true;
    }
    if (it.category == QLatin1String("binaries") && it.subcategory != QLatin1String("/usr/local/bin"))
        return true;
    if (it.category == QLatin1String("plugins")
        && (it.source.type == QLatin1String("local-plugin") || it.source.type == QLatin1String("cloned-stock-plugin"))) {
        return true;
    }
    if (it.category == QLatin1String("themes")
        && (it.source.type == QLatin1String("local-theme") || it.source.type == QLatin1String("stock-theme-overlay"))) {
        return true;
    }
    return false;
}

struct CollectedPayload {
    QString targetPath; // tilde path
    QString absSourcePath;
    QByteArray rawBytes;
    QString redactedText;
    bool isBinary = false;
    int mode = 0644;
    int redactedCount = 0;
};

QList<CollectedPayload> collectItemPayloads(const CustomizationItem &it, const SystemPaths &paths,
                                            bool allowBinaryAndDirs, qint64 maxFileBytes) {
    QList<CollectedPayload> out;
    if (!itemSupportsPayloadCollection(it))
        return out;

    auto addSingleFile = [&](const QString &absFile) {
        if (!isSafeUserPayloadPath(absFile, paths))
            return;
        const QFileInfo fi(absFile);
        if (!fi.isFile() || fi.isSymLink())
            return;
        if (fi.size() > maxFileBytes)
            return;
        const QString fname = fi.fileName();
        if (fname.contains(QLatin1String(".bak")) || fname.endsWith(QLatin1String(".orig")))
            return;

        QFile f(absFile);
        if (!f.open(QIODevice::ReadOnly))
            return;
        const QByteArray raw = f.read(maxFileBytes);
        const bool bin = isBinaryData(raw);
        if (bin && !allowBinaryAndDirs)
            return;

        struct stat st {};
        int mode = 0644;
        if (::lstat(QFile::encodeName(absFile).constData(), &st) == 0)
            mode = static_cast<int>(st.st_mode & 07777);

        CollectedPayload cp;
        cp.targetPath = paths.tildePath(absFile);
        cp.absSourcePath = absFile;
        cp.isBinary = bin;
        cp.mode = mode;
        if (bin) {
            cp.rawBytes = raw;
        } else {
            const QString rawTxt = QString::fromUtf8(raw);
            cp.redactedText = redactSecrets(rawTxt);
            cp.redactedCount = countRedactedLines(rawTxt, cp.redactedText);
        }
        out.append(cp);
    };

    for (const QString &rawPath : it.paths) {
        const QString expanded = QDir::cleanPath(paths.expandHome(rawPath));
        if (!isSafeUserPayloadPath(expanded, paths))
            continue;
        const QFileInfo fi(expanded);
        if (fi.isFile()) {
            addSingleFile(expanded);
        } else if (fi.isDir() && allowBinaryAndDirs) {
            int count = 0;
            QDirIterator dit(expanded, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
            while (dit.hasNext() && count < 200) {
                const QString child = dit.next();
                if (child.contains(QLatin1String("/.git/")) || child.endsWith(QLatin1String("/.git")))
                    continue;
                ++count;
                addSingleFile(child);
            }
        }
    }
    return out;
}

bool isSafeTarMemberPath(const QString &member) {
    QString m = member.trimmed();
    if (m.isEmpty())
        return false;
    while (m.startsWith(QLatin1String("./")))
        m = m.mid(2);
    if (m.isEmpty() || m == QLatin1String("."))
        return true;
    if (m.startsWith(QLatin1Char('/')) || m.contains(QLatin1Char('\\')) || m.contains(QLatin1Char('\0')))
        return false;
    for (const QString &part : m.split(QLatin1Char('/'))) {
        if (part == QLatin1String(".."))
            return false;
    }
    return true;
}

bool validateTarArchiveEntries(const QString &archivePath, QStringList *entriesOut, QString *errorOut) {
    QProcess proc;
    proc.start(QStringLiteral("/usr/bin/tar"),
               {QStringLiteral("--zstd"), QStringLiteral("-tf"), archivePath});
    if (!proc.waitForStarted(3000) || !proc.waitForFinished(15000)) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to inspect bundle archive with tar");
        return false;
    }
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        if (errorOut)
            *errorOut = QStringLiteral("Invalid or unreadable .omakit-bundle.tar.zst archive: %1")
                            .arg(QString::fromUtf8(proc.readAllStandardError()).trimmed());
        return false;
    }
    const QString out = QString::fromUtf8(proc.readAllStandardOutput());
    for (const QString &rawLine : out.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        if (!isSafeTarMemberPath(rawLine)) {
            if (errorOut)
                *errorOut = QStringLiteral("Refusing unsafe path in bundle archive: %1").arg(rawLine);
            return false;
        }
        if (entriesOut)
            entriesOut->append(rawLine.trimmed());
    }
    return true;
}

bool extractTarArchiveSafely(const QString &archivePath, const QString &destDir, QString *errorOut) {
    QStringList entries;
    if (!validateTarArchiveEntries(archivePath, &entries, errorOut))
        return false;

    if (!QDir().mkpath(destDir)) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to create bundle extraction directory: %1").arg(destDir);
        return false;
    }

    QProcess proc;
    proc.start(QStringLiteral("/usr/bin/tar"),
               {QStringLiteral("--zstd"), QStringLiteral("-xf"), archivePath,
                QStringLiteral("-C"), destDir, QStringLiteral("--no-same-owner")});
    if (!proc.waitForStarted(3000) || !proc.waitForFinished(30000)) {
        if (errorOut)
            *errorOut = QStringLiteral("Timed out extracting bundle archive");
        return false;
    }
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to extract bundle archive: %1")
                            .arg(QString::fromUtf8(proc.readAllStandardError()).trimmed());
        return false;
    }

    // Verify no extracted entry is a symlink escaping destDir.
    const QString cleanDest = QDir::cleanPath(destDir);
    QDirIterator it(cleanDest, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString p = it.next();
        const QFileInfo fi(p);
        if (fi.isSymLink()) {
            const QString canon = fi.canonicalFilePath();
            if (canon.isEmpty() || !isPathWithin(canon, cleanDest)) {
                QDir(cleanDest).removeRecursively();
                if (errorOut)
                    *errorOut = QStringLiteral("Refusing bundle containing symlink escaping archive root: %1").arg(p);
                return false;
            }
        }
    }
    return true;
}

QString sha256OfFile(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash h(QCryptographicHash::Sha256);
    if (!h.addData(&f))
        return {};
    return QString::fromLatin1(h.result().toHex());
}

} // namespace

bool BundleManager::isBundlePath(const QString &filePath) {
    if (filePath.endsWith(QLatin1String(".omakit-bundle.tar.zst"), Qt::CaseInsensitive)
        || filePath.endsWith(QLatin1String(".tar.zst"), Qt::CaseInsensitive)) {
        return true;
    }
    QFile f(filePath);
    if (f.open(QIODevice::ReadOnly)) {
        const QByteArray magic = f.read(4);
        if (magic.size() == 4 && static_cast<unsigned char>(magic[0]) == 0x28
            && static_cast<unsigned char>(magic[1]) == 0xB5 && static_cast<unsigned char>(magic[2]) == 0x2F
            && static_cast<unsigned char>(magic[3]) == 0xFD) {
            return true;
        }
    }
    return false;
}

BundleManager::ExportReadiness BundleManager::computeExportReadiness(const ManifestDocument &doc,
                                                                     const SystemPaths &paths,
                                                                     const ExportOptions &opts) {
    ExportReadiness r;
    int redactedCount = 0;
    int payloadItems = 0;
    const ManifestDocument prepared = prepareExportDocument(doc, paths, opts, &redactedCount, &payloadItems);

    r.totalExported = prepared.items.size();
    r.payloadItemCount = payloadItems;
    r.redactedSecretCount = redactedCount;

    qint64 bundleExtraBytes = 0;
    int etcManualCount = 0;
    int skippedIgnored = 0;
    for (const auto &orig : doc.items) {
        if (orig.ignored)
            ++skippedIgnored;
    }

    for (const CustomizationItem &it : prepared.items) {
        switch (it.portability) {
        case Portability::Portable: ++r.portableCount; break;
        case Portability::Personal: ++r.personalCount; break;
        case Portability::MachineSpecific: ++r.machineSpecificCount; break;
        }

        const bool hasApplyablePayload = !it.payloadFiles.isEmpty() || !it.configDiff.content.isEmpty()
                                         || (!it.configDiff.unifiedDiff.isEmpty() && !it.paths.isEmpty()
                                             && isSafeUserPayloadPath(paths.expandHome(it.paths.constFirst()), paths));
        const bool isManualSystem = (it.source.type == QLatin1String("etc-fstab")
                                     || it.source.type == QLatin1String("etc-file")
                                     || it.id.startsWith(QLatin1String("fstab:"))
                                     || it.id.startsWith(QLatin1String("etc:")));
        if (isManualSystem) {
            ++r.manualOnlyCount;
            ++etcManualCount;
        } else if (it.reinstall.supported || hasApplyablePayload) {
            ++r.autoRecreatableCount;
        } else {
            ++r.manualOnlyCount;
        }

        const auto bundlePayloads = collectItemPayloads(it, paths, true, kMaxBundleFileBytes);
        for (const auto &cp : bundlePayloads) {
            bundleExtraBytes += cp.isBinary ? cp.rawBytes.size() : cp.redactedText.toUtf8().size();
            if (!opts.embedPayloads)
                r.redactedSecretCount += cp.redactedCount;
        }
    }

    const QByteArray jsonBytes = ManifestStore::toJsonDocument(prepared).toJson(QJsonDocument::Indented);
    r.estimatedJsonBytes = jsonBytes.size();
    // Conservative zstd estimate (~45% of raw text/assets + manifest)
    r.estimatedBundleBytes = std::max<qint64>(1024, (jsonBytes.size() + bundleExtraBytes) / 2);

    if (r.redactedSecretCount > 0) {
        r.warnings.append(QStringLiteral("%1 potential secret line(s) automatically redacted from exported payloads.")
                              .arg(r.redactedSecretCount));
    }
    if (etcManualCount > 0) {
        r.warnings.append(QStringLiteral("%1 /etc system entry(ies) remain strictly manual-only on target machines.")
                              .arg(etcManualCount));
    }
    if (skippedIgnored > 0) {
        r.warnings.append(QStringLiteral("%1 muted/ignored item(s) excluded from export.").arg(skippedIgnored));
    }
    if (!opts.embedPayloads && r.manualOnlyCount > etcManualCount) {
        r.warnings.append(QStringLiteral("Enable embedded payloads or export a .omakit-bundle.tar.zst archive to carry local configs, hooks, and plugins automatically."));
    }
    return r;
}

ManifestDocument BundleManager::prepareExportDocument(const ManifestDocument &sourceDoc, const SystemPaths &paths,
                                                      const ExportOptions &opts, int *redactedCountOut,
                                                      int *payloadItemCountOut) {
    ManifestDocument out = sourceDoc;
    out.items.clear();
    out.stacks.clear();

    QSet<QString> keptItemIds;
    int redactedTotal = 0;
    int payloadItems = 0;

    for (CustomizationItem it : sourceDoc.items) {
        if (!itemIncludedByOptions(it, opts))
            continue;

        if (opts.embedPayloads) {
            const auto collected = collectItemPayloads(it, paths, false, kMaxEmbeddedFileBytes);
            if (!collected.isEmpty()) {
                it.payloadFiles.clear();
                for (const auto &cp : collected) {
                    PayloadFile pf;
                    pf.targetPath = cp.targetPath;
                    pf.content = cp.redactedText;
                    pf.mode = cp.mode;
                    pf.isBinary = false;
                    it.payloadFiles.append(pf);
                    redactedTotal += cp.redactedCount;
                }
                ++payloadItems;
                if (!it.reinstall.supported) {
                    it.reinstall.supported = true;
                    it.reinstall.method = QStringLiteral("payload-apply");
                }
            }
        }

        keptItemIds.insert(it.id);
        out.items.append(it);
    }

    for (CompositeStack st : sourceDoc.stacks) {
        if (!stackIncludedByOptions(st, opts))
            continue;
        QStringList filteredMembers;
        for (const QString &mid : st.memberIds) {
            if (keptItemIds.contains(mid))
                filteredMembers.append(mid);
        }
        st.memberIds = filteredMembers;
        st.totalMemberCount = filteredMembers.size();
        out.stacks.append(st);
    }

    out.semanticHash = ManifestStore::computeSemanticHash(out);
    if (redactedCountOut)
        *redactedCountOut = redactedTotal;
    if (payloadItemCountOut)
        *payloadItemCountOut = payloadItems;
    return out;
}

BundleManager::BundleExportResult BundleManager::exportBundle(const ManifestDocument &sourceDoc,
                                                              const QString &bundlePath, const SystemPaths &paths,
                                                              const ExportOptions &opts) {
    BundleExportResult res;
    if (bundlePath.trimmed().isEmpty()) {
        res.error = QStringLiteral("Bundle output path is empty");
        return res;
    }

    QTemporaryDir stageDir;
    if (!stageDir.isValid()) {
        res.error = QStringLiteral("Failed to create temporary staging directory for bundle");
        return res;
    }

    ExportOptions manifestOpts = opts;
    manifestOpts.embedPayloads = false; // Payloads live in payloads/<safe-id>/ inside archive
    ManifestDocument bundleDoc = prepareExportDocument(sourceDoc, paths, manifestOpts);

    int totalPayloadFiles = 0;
    int totalRedacted = 0;

    for (CustomizationItem &it : bundleDoc.items) {
        const auto collected = collectItemPayloads(it, paths, true, kMaxBundleFileBytes);
        if (collected.isEmpty())
            continue;

        const QString safeId = sanitizeBundleSlug(it.id);
        it.payloadFiles.clear();

        for (int i = 0; i < collected.size(); ++i) {
            const auto &cp = collected.at(i);
            const QString fileBase = sanitizeBundleSlug(QFileInfo(cp.absSourcePath).fileName());
            const QString relPath = QStringLiteral("payloads/%1/%2-%3").arg(safeId).arg(i, 3, 10, QLatin1Char('0')).arg(fileBase);
            const QString stagedFull = stageDir.filePath(relPath);
            if (!QDir().mkpath(QFileInfo(stagedFull).absolutePath())) {
                res.error = QStringLiteral("Failed to create staged payload directory: %1").arg(stagedFull);
                return res;
            }
            QFile outF(stagedFull);
            if (!outF.open(QIODevice::WriteOnly)) {
                res.error = QStringLiteral("Failed to write staged payload file %1: %2").arg(stagedFull, outF.errorString());
                return res;
            }
            const QByteArray data = cp.isBinary ? cp.rawBytes : cp.redactedText.toUtf8();
            if (outF.write(data) != data.size()) {
                res.error = QStringLiteral("Short write on staged payload file %1").arg(stagedFull);
                return res;
            }
            outF.close();
            ::chmod(QFile::encodeName(stagedFull).constData(), static_cast<mode_t>(cp.mode & 07777));

            PayloadFile pf;
            pf.targetPath = cp.targetPath;
            pf.bundleRelPath = relPath;
            pf.mode = cp.mode;
            pf.isBinary = cp.isBinary;
            it.payloadFiles.append(pf);

            ++totalPayloadFiles;
            totalRedacted += cp.redactedCount;
        }
        if (!it.reinstall.supported) {
            it.reinstall.supported = true;
            it.reinstall.method = QStringLiteral("payload-apply");
        }
    }

    bundleDoc.semanticHash = ManifestStore::computeSemanticHash(bundleDoc);
    const auto savedManifest = ManifestStore::saveToFile(bundleDoc, stageDir.filePath(QStringLiteral("manifest.json")));
    if (!savedManifest.ok) {
        res.error = savedManifest.error;
        return res;
    }

    const QJsonObject metaObj{
        {QStringLiteral("version"), 1},
        {QStringLiteral("created_at"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
        {QStringLiteral("source_host"), bundleDoc.machine.hostname},
        {QStringLiteral("omarchy_version"), bundleDoc.machine.omarchyVersion},
        {QStringLiteral("item_count"), bundleDoc.items.size()},
        {QStringLiteral("stack_count"), bundleDoc.stacks.size()},
        {QStringLiteral("payload_file_count"), totalPayloadFiles},
        {QStringLiteral("redacted_secret_count"), totalRedacted},
    };
    const auto savedMeta = ManifestStore::saveTextAtomically(
        QString::fromUtf8(QJsonDocument(metaObj).toJson(QJsonDocument::Indented)),
        stageDir.filePath(QStringLiteral("bundle-meta.json")));
    if (!savedMeta.ok) {
        res.error = savedMeta.error;
        return res;
    }

    const QFileInfo outFi(bundlePath);
    if (!outFi.absolutePath().isEmpty() && !QDir().mkpath(outFi.absolutePath())) {
        res.error = QStringLiteral("Failed to create output directory: %1").arg(outFi.absolutePath());
        return res;
    }

    const QString tmpArchive =
        outFi.absolutePath() + QStringLiteral("/.omakit-bundle-%1.tmp").arg(QRandomGenerator::global()->generate64(), 0, 16);

    QProcess tarProc;
    tarProc.start(QStringLiteral("/usr/bin/tar"),
                  {QStringLiteral("--zstd"), QStringLiteral("-cf"), tmpArchive,
                   QStringLiteral("-C"), stageDir.path(), QStringLiteral(".")});
    if (!tarProc.waitForStarted(3000) || !tarProc.waitForFinished(60000)) {
        QFile::remove(tmpArchive);
        res.error = QStringLiteral("Failed or timed out creating .omakit-bundle.tar.zst archive");
        return res;
    }
    if (tarProc.exitStatus() != QProcess::NormalExit || tarProc.exitCode() != 0) {
        QFile::remove(tmpArchive);
        res.error = QStringLiteral("tar --zstd failed: %1")
                        .arg(QString::fromUtf8(tarProc.readAllStandardError()).trimmed());
        return res;
    }

    if (::rename(QFile::encodeName(tmpArchive).constData(), QFile::encodeName(bundlePath).constData()) != 0) {
        const QString err = QString::fromLocal8Bit(std::strerror(errno));
        QFile::remove(tmpArchive);
        res.error = QStringLiteral("Failed to commit bundle archive %1: %2").arg(bundlePath, err);
        return res;
    }

    res.ok = true;
    res.itemCount = bundleDoc.items.size();
    res.payloadFileCount = totalPayloadFiles;
    res.redactedSecretCount = totalRedacted;
    res.archiveSizeBytes = QFileInfo(bundlePath).size();
    return res;
}

BundleManager::BundleInspectResult BundleManager::inspectBundle(const QString &bundlePath) {
    BundleInspectResult res;
    if (!QFileInfo::exists(bundlePath)) {
        res.error = QStringLiteral("Bundle file not found: %1").arg(bundlePath);
        return res;
    }
    res.archiveSizeBytes = QFileInfo(bundlePath).size();

    QTemporaryDir tmp;
    if (!tmp.isValid()) {
        res.error = QStringLiteral("Failed to create temporary inspection directory");
        return res;
    }

    QString err;
    if (!extractTarArchiveSafely(bundlePath, tmp.path(), &err)) {
        res.error = err;
        return res;
    }

    const auto loaded = ManifestStore::loadFromFile(tmp.filePath(QStringLiteral("manifest.json")));
    if (!loaded.ok) {
        res.error = QStringLiteral("Bundle missing valid manifest.json: %1").arg(loaded.error);
        return res;
    }

    res.sourceHost = loaded.document.machine.hostname;
    res.omarchyVersion = loaded.document.machine.omarchyVersion;
    res.generatedAt = loaded.document.generatedAt;
    res.itemCount = loaded.document.items.size();
    res.stackCount = loaded.document.stacks.size();

    for (const auto &it : loaded.document.items) {
        for (const auto &pf : it.payloadFiles) {
            ++res.payloadFileCount;
            res.payloadEntries.append(pf.targetPath);
        }
    }

    QFile metaF(tmp.filePath(QStringLiteral("bundle-meta.json")));
    if (metaF.open(QIODevice::ReadOnly)) {
        const QJsonObject meta = QJsonDocument::fromJson(metaF.readAll()).object();
        res.redactedSecretCount = meta.value(QStringLiteral("redacted_secret_count")).toInt(0);
    }

    res.ok = true;
    return res;
}

ManifestStore::LoadResult BundleManager::loadManifestOrBundle(const QString &filePath,
                                                              QString *extractedTempDirOut) {
    if (extractedTempDirOut)
        extractedTempDirOut->clear();

    if (!isBundlePath(filePath))
        return ManifestStore::loadFromFile(filePath);

    const QString extractDir =
        QDir::tempPath()
        + QStringLiteral("/omakit-bundle-%1").arg(QRandomGenerator::global()->generate64(), 0, 16);
    QString err;
    if (!extractTarArchiveSafely(filePath, extractDir, &err))
        return {false, {}, err};

    auto loaded = ManifestStore::loadFromFile(extractDir + QStringLiteral("/manifest.json"));
    if (!loaded.ok) {
        QDir(extractDir).removeRecursively();
        return {false, {}, QStringLiteral("Bundle missing valid manifest.json: %1").arg(loaded.error)};
    }

    // Validate all bundleRelPath references stay strictly inside extractDir/payloads/
    const QString payloadsRoot = QDir::cleanPath(extractDir + QStringLiteral("/payloads"));
    for (CustomizationItem &it : loaded.document.items) {
        for (PayloadFile &pf : it.payloadFiles) {
            if (!pf.bundleRelPath.isEmpty()) {
                const QString full = QDir::cleanPath(extractDir + QLatin1Char('/') + pf.bundleRelPath);
                if (!isPathWithin(full, payloadsRoot)) {
                    QDir(extractDir).removeRecursively();
                    return {false, {}, QStringLiteral("Unsafe payload reference in bundle: %1").arg(pf.bundleRelPath)};
                }
            }
        }
    }

    loaded.document.sourcePath = filePath;
    loaded.document.bundleRootDir = extractDir;
    if (extractedTempDirOut)
        *extractedTempDirOut = extractDir;
    return loaded;
}

bool BundleManager::absorbItemFromLive(ManifestDocument &targetDoc, const QString &itemId, const ScanSnapshot &live,
                                       const SystemPaths &paths, QString *errorOut) {
    int targetIdx = -1;
    for (int i = 0; i < targetDoc.items.size(); ++i) {
        if (targetDoc.items.at(i).id == itemId) {
            targetIdx = i;
            break;
        }
    }
    if (targetIdx < 0) {
        if (errorOut)
            *errorOut = QStringLiteral("Item not found in manifest: %1").arg(itemId);
        return false;
    }

    CustomizationItem &dst = targetDoc.items[targetIdx];
    const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
    const QDateTime preservedAdded = dst.manifestAddedAt.isValid() ? dst.manifestAddedAt : nowUtc;
    const QString preservedNote = dst.userNote;
    const int preservedIndex = dst.manifestIndex;
    const Portability preservedPort = dst.portability;
    const QString preservedPortOverride = dst.portabilityOverride;
    const QStringList preservedStacks = dst.stackIds;

    const auto liveIt = live.liveItemsById.constFind(itemId);
    if (liveIt != live.liveItemsById.constEnd()) {
        CustomizationItem updated = liveIt.value();
        updated.manifestIndex = preservedIndex;
        updated.manifestAddedAt = preservedAdded;
        updated.manifestUpdatedAt = nowUtc;
        updated.userNote = preservedNote;
        updated.portability = preservedPort;
        updated.portabilityOverride = preservedPortOverride;
        updated.stackIds = preservedStacks;
        if (!dst.payloadFiles.isEmpty()) {
            const auto refreshed = collectItemPayloads(updated, paths, false, kMaxEmbeddedFileBytes);
            if (!refreshed.isEmpty()) {
                updated.payloadFiles.clear();
                for (const auto &cp : refreshed)
                    updated.payloadFiles.append({cp.targetPath, cp.redactedText, {}, cp.mode, false});
            }
        }
        dst = updated;
        targetDoc.semanticHash = ManifestStore::computeSemanticHash(targetDoc);
        return true;
    }

    // Fallback: direct live probe absorption when item wasn't in liveItemsById (e.g. modified file or package version).
    if (dst.checkInstalled.type == QLatin1String("pacman_pkg")) {
        const QString pkg = dst.checkInstalled.target;
        if (live.installedPackages.contains(pkg)) {
            dst.source.version = live.installedPackages.value(pkg);
            dst.manifestUpdatedAt = nowUtc;
            dst.manifestAddedAt = preservedAdded;
            targetDoc.semanticHash = ManifestStore::computeSemanticHash(targetDoc);
            return true;
        }
    }

    if (!dst.paths.isEmpty()) {
        const QString rawPath = dst.paths.constFirst();
        const QString expanded = paths.expandHome(rawPath);
        if (QFileInfo(expanded).isFile()) {
            const QString liveSha = sha256OfFile(expanded);
            QFile f(expanded);
            if (f.open(QIODevice::ReadOnly)) {
                const QByteArray bytes = f.read(kMaxEmbeddedFileBytes);
                if (!isBinaryData(bytes)) {
                    const QString liveText = redactSecrets(QString::fromUtf8(bytes));
                    dst.configDiff.sha256 = liveSha;
                    if (!liveSha.isEmpty())
                        dst.checkInstalled.expected = QStringLiteral("sha256:") + liveSha;
                    if (!dst.configDiff.stockPath.isEmpty() && QFileInfo(dst.configDiff.stockPath).isFile()) {
                        QFile sf(dst.configDiff.stockPath);
                        if (sf.open(QIODevice::ReadOnly)) {
                            const QString stockText = QString::fromUtf8(sf.read(kMaxEmbeddedFileBytes));
                            const QStringList dlines = computeUnifiedDiffLines(
                                splitLines(stockText), splitLines(liveText), dst.configDiff.stockPath, rawPath);
                            dst.configDiff.unifiedDiff = redactSecrets(dlines.join(QLatin1Char('\n')));
                        }
                    } else {
                        dst.configDiff.content = liveText;
                    }
                    if (!dst.payloadFiles.isEmpty()) {
                        dst.payloadFiles[0].content = liveText;
                    }
                    dst.manifestUpdatedAt = nowUtc;
                    dst.manifestAddedAt = preservedAdded;
                    targetDoc.semanticHash = ManifestStore::computeSemanticHash(targetDoc);
                    return true;
                }
            }
        }
    }

    if (errorOut)
        *errorOut = QStringLiteral("No live machine state available to absorb for '%1'").arg(itemId);
    return false;
}

BundleManager::AbsorbResult BundleManager::absorbAllDriftedFromLive(ManifestDocument &targetDoc,
                                                                    const ScanSnapshot &live,
                                                                    const SystemPaths &paths) {
    AbsorbResult res;
    const ManifestDocument reconciled = LiveReconciler::reconcile(targetDoc, live, paths, false);
    QStringList driftedIds;
    for (const auto &it : reconciled.items) {
        if (it.liveStatus == LiveStatus::Differs
            || (it.liveStatus == LiveStatus::ManualOnly
                && it.liveDetail.contains(QLatin1String("different content")))) {
            driftedIds.append(it.id);
        }
    }

    for (const QString &id : driftedIds) {
        if (absorbItemFromLive(targetDoc, id, live, paths)) {
            ++res.absorbedCount;
            res.absorbedIds.append(id);
        }
    }
    return res;
}

} // namespace omakit
