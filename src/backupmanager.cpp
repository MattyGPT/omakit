#include "backupmanager.h"

#include "diffutil.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSet>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace omakit {
namespace {

bool isPathWithin(const QString &cleanPath, const QString &cleanRoot) {
    if (cleanRoot.isEmpty() || cleanPath.isEmpty())
        return false;
    if (cleanRoot == QLatin1String("/"))
        return cleanPath.startsWith(QLatin1Char('/'));
    return cleanPath == cleanRoot || cleanPath.startsWith(cleanRoot + QLatin1Char('/'));
}

bool isProtectedOmarchyPath(const QString &rawPath, const SystemPaths &paths) {
    const QString clean = QDir::cleanPath(rawPath);
    if (clean.isEmpty() || clean == QLatin1String("/") || !QDir::isAbsolutePath(clean))
        return true;

    const QString stockLiteral = QStringLiteral("/usr/share/omarchy");
    const QString stockConfigured = QDir::cleanPath(paths.omarchyShareDir);

    if (isPathWithin(clean, stockLiteral))
        return true;
    if (!stockConfigured.isEmpty() && isPathWithin(clean, stockConfigured))
        return true;

    // Also resolve existing canonical paths (and parent directory) so a symlink
    // pointing into /usr/share/omarchy cannot bypass the guard.
    QFileInfo info(clean);
    if (info.exists()) {
        const QString canonical = info.canonicalFilePath();
        if (!canonical.isEmpty()) {
            if (isPathWithin(canonical, stockLiteral))
                return true;
            if (!stockConfigured.isEmpty() && isPathWithin(canonical, stockConfigured))
                return true;
        }
    }

    // Walk up to the nearest existing ancestor to catch symlinked parent dirs.
    QString ancestor = info.path();
    while (!ancestor.isEmpty() && ancestor != QLatin1String("/")) {
        QFileInfo ancInfo(ancestor);
        if (ancInfo.exists()) {
            const QString ancCanonical = ancInfo.canonicalFilePath();
            if (!ancCanonical.isEmpty()) {
                if (isPathWithin(ancCanonical, stockLiteral))
                    return true;
                if (!stockConfigured.isEmpty() && isPathWithin(ancCanonical, stockConfigured))
                    return true;
            }
            break;
        }
        const QString next = ancInfo.path();
        if (next == ancestor)
            break;
        ancestor = next;
    }

    return false;
}

bool isSafeRelativeBackupPath(const QString &relPath) {
    if (relPath.isEmpty() || relPath.startsWith(QLatin1Char('/')) || relPath.contains(QLatin1Char('\\')))
        return false;
    const QStringList parts = relPath.split(QLatin1Char('/'));
    for (const QString &part : parts) {
        if (part.isEmpty() || part == QLatin1String(".") || part == QLatin1String(".."))
            return false;
    }
    return true;
}

QString sanitizeSlug(const QString &raw) {
    QString out;
    out.reserve(48);
    bool lastDash = false;
    for (const QChar &ch : raw.toLower()) {
        if ((ch >= QLatin1Char('a') && ch <= QLatin1Char('z'))
            || (ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))
            || ch == QLatin1Char('_')) {
            out.append(ch);
            lastDash = false;
        } else if (!out.isEmpty() && !lastDash) {
            out.append(QLatin1Char('-'));
            lastDash = true;
        }
        if (out.size() >= 48)
            break;
    }
    while (out.endsWith(QLatin1Char('-')))
        out.chop(1);
    return out.isEmpty() ? QStringLiteral("backup") : out;
}

QString sanitizeFileName(const QString &name) {
    QString out;
    out.reserve(name.size());
    for (const QChar &ch : name) {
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
        return QStringLiteral("entry");
    return out;
}

bool readSymlinkTarget(const QString &path, QString *targetOut, QString *errorOut) {
    const QByteArray encoded = QFile::encodeName(path);
    struct stat st {};
    if (::lstat(encoded.constData(), &st) != 0) {
        if (errorOut)
            *errorOut = QStringLiteral("lstat failed for %1: %2")
                            .arg(path, QString::fromLocal8Bit(std::strerror(errno)));
        return false;
    }
    const qsizetype bufSize = st.st_size > 0 ? static_cast<qsizetype>(st.st_size) + 1 : 4096;
    QByteArray buf(bufSize, '\0');
    const ssize_t n = ::readlink(encoded.constData(), buf.data(), static_cast<size_t>(buf.size()));
    if (n < 0) {
        if (errorOut)
            *errorOut = QStringLiteral("readlink failed for %1: %2")
                            .arg(path, QString::fromLocal8Bit(std::strerror(errno)));
        return false;
    }
    buf.truncate(static_cast<qsizetype>(n));
    *targetOut = QFile::decodeName(buf);
    return true;
}

bool copyRegularFilePreserve(const QString &srcPath, const QString &dstPath, const struct stat &srcStat,
                             QString *errorOut) {
    QFile src(srcPath);
    if (!src.open(QIODevice::ReadOnly)) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to read %1: %2").arg(srcPath, src.errorString());
        return false;
    }

    QDir().mkpath(QFileInfo(dstPath).absolutePath());

    QSaveFile dst(dstPath);
    dst.setDirectWriteFallback(false);
    if (!dst.open(QIODevice::WriteOnly)) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to open destination %1: %2").arg(dstPath, dst.errorString());
        return false;
    }

    constexpr qint64 kChunkSize = 65536;
    QByteArray buffer;
    buffer.resize(kChunkSize);
    while (!src.atEnd()) {
        const qint64 readBytes = src.read(buffer.data(), kChunkSize);
        if (readBytes < 0) {
            dst.cancelWriting();
            if (errorOut)
                *errorOut = QStringLiteral("Read error on %1: %2").arg(srcPath, src.errorString());
            return false;
        }
        if (readBytes > 0 && dst.write(buffer.constData(), readBytes) != readBytes) {
            dst.cancelWriting();
            if (errorOut)
                *errorOut = QStringLiteral("Write error on %1: %2").arg(dstPath, dst.errorString());
            return false;
        }
    }

    if (!dst.commit()) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to commit %1: %2").arg(dstPath, dst.errorString());
        return false;
    }

    const QByteArray dstEnc = QFile::encodeName(dstPath);
    const mode_t mode = srcStat.st_mode & 07777;
    if (::chmod(dstEnc.constData(), mode) != 0) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to set permissions on %1: %2")
                            .arg(dstPath, QString::fromLocal8Bit(std::strerror(errno)));
        return false;
    }

    struct timespec times[2];
    times[0] = srcStat.st_atim;
    times[1] = srcStat.st_mtim;
    ::utimensat(AT_FDCWD, dstEnc.constData(), times, AT_SYMLINK_NOFOLLOW);
    return true;
}

bool createSymlinkAtomically(const QString &target, const QString &linkPath, QString *errorOut) {
    const QString parentDir = QFileInfo(linkPath).absolutePath();
    if (!QDir().mkpath(parentDir)) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to create parent directory: %1").arg(parentDir);
        return false;
    }

    const QString tempLink =
        parentDir + QStringLiteral("/.omakit-lnk-%1").arg(QRandomGenerator::global()->generate64(), 0, 16);
    const QByteArray targetEnc = QFile::encodeName(target);
    const QByteArray tempEnc = QFile::encodeName(tempLink);
    const QByteArray destEnc = QFile::encodeName(linkPath);

    if (::symlink(targetEnc.constData(), tempEnc.constData()) != 0) {
        if (errorOut)
            *errorOut = QStringLiteral("symlink failed for %1: %2")
                            .arg(linkPath, QString::fromLocal8Bit(std::strerror(errno)));
        return false;
    }

    // If destination is currently a real directory (not a symlink), rename() fails with EISDIR.
    struct stat existingSt {};
    if (::lstat(destEnc.constData(), &existingSt) == 0 && S_ISDIR(existingSt.st_mode)) {
        if (!QDir(linkPath).removeRecursively()) {
            ::unlink(tempEnc.constData());
            if (errorOut)
                *errorOut = QStringLiteral("Failed to remove existing directory before restoring symlink: %1")
                                .arg(linkPath);
            return false;
        }
    }

    if (::rename(tempEnc.constData(), destEnc.constData()) != 0) {
        const QString err = QString::fromLocal8Bit(std::strerror(errno));
        ::unlink(tempEnc.constData());
        if (errorOut)
            *errorOut = QStringLiteral("Failed to place symlink at %1: %2").arg(linkPath, err);
        return false;
    }
    return true;
}

bool copyDirectoryTreePreserve(const QString &srcDirPath, const QString &dstDirPath, QString *errorOut) {
    struct stat rootStat {};
    const QByteArray srcRootEnc = QFile::encodeName(srcDirPath);
    if (::lstat(srcRootEnc.constData(), &rootStat) != 0) {
        if (errorOut)
            *errorOut = QStringLiteral("lstat failed for directory %1: %2")
                            .arg(srcDirPath, QString::fromLocal8Bit(std::strerror(errno)));
        return false;
    }

    if (!QDir().mkpath(dstDirPath)) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to create directory %1").arg(dstDirPath);
        return false;
    }

    QDir dir(srcDirPath);
    const QFileInfoList entries =
        dir.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);

    for (const QFileInfo &entry : entries) {
        const QString childSrc = entry.filePath();
        const QString childDst = dstDirPath + QLatin1Char('/') + entry.fileName();

        struct stat st {};
        if (::lstat(QFile::encodeName(childSrc).constData(), &st) != 0) {
            if (errorOut)
                *errorOut = QStringLiteral("lstat failed for %1: %2")
                                .arg(childSrc, QString::fromLocal8Bit(std::strerror(errno)));
            return false;
        }

        if (S_ISLNK(st.st_mode)) {
            QString target;
            if (!readSymlinkTarget(childSrc, &target, errorOut))
                return false;
            if (!createSymlinkAtomically(target, childDst, errorOut))
                return false;
        } else if (S_ISDIR(st.st_mode)) {
            if (!copyDirectoryTreePreserve(childSrc, childDst, errorOut))
                return false;
        } else if (S_ISREG(st.st_mode)) {
            if (!copyRegularFilePreserve(childSrc, childDst, st, errorOut))
                return false;
        }
        // Skip sockets, FIFOs, and device nodes gracefully so backups never block.
    }

    const QByteArray dstRootEnc = QFile::encodeName(dstDirPath);
    const mode_t dirMode = rootStat.st_mode & 07777;
    if (::chmod(dstRootEnc.constData(), dirMode) != 0) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to set permissions on directory %1: %2")
                            .arg(dstDirPath, QString::fromLocal8Bit(std::strerror(errno)));
        return false;
    }
    return true;
}

bool makeWritableRecursivelyForRemoval(const QString &dirPath) {
    struct stat st {};
    const QByteArray enc = QFile::encodeName(dirPath);
    if (::lstat(enc.constData(), &st) != 0)
        return true;
    if (S_ISLNK(st.st_mode))
        return ::unlink(enc.constData()) == 0;
    if (S_ISDIR(st.st_mode)) {
        ::chmod(enc.constData(), (st.st_mode & 07777) | 0700);
        QDir dir(dirPath);
        const QFileInfoList entries =
            dir.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
        for (const QFileInfo &e : entries)
            makeWritableRecursivelyForRemoval(e.filePath());
        return QDir().rmdir(dirPath);
    }
    return QFile::remove(dirPath);
}

bool writeJsonAtomically(const QJsonObject &obj, const QString &path, QString *errorOut) {
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to open %1: %2").arg(path, file.errorString());
        return false;
    }
    const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Indented);
    if (file.write(bytes) != bytes.size()) {
        file.cancelWriting();
        if (errorOut)
            *errorOut = QStringLiteral("Failed to write %1: %2").arg(path, file.errorString());
        return false;
    }
    if (!file.commit()) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to commit %1: %2").arg(path, file.errorString());
        return false;
    }
    return true;
}

bool parseMetadataFile(const QString &backupDirPath, BackupRecord *recordOut, QJsonArray *entriesOut = nullptr,
                       QString *errorOut = nullptr) {
    const QString metaPath = backupDirPath + QStringLiteral("/metadata.json");
    QFile f(metaPath);
    if (!f.open(QIODevice::ReadOnly)) {
        if (errorOut)
            *errorOut = QStringLiteral("Backup metadata not found: %1").arg(metaPath);
        return false;
    }

    QJsonParseError parseErr;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
        if (errorOut)
            *errorOut = QStringLiteral("Invalid backup metadata in %1: %2").arg(metaPath, parseErr.errorString());
        return false;
    }

    const QJsonObject root = doc.object();
    BackupRecord rec;
    rec.backupDir = QDir::cleanPath(backupDirPath);
    rec.backupId = root.value(QStringLiteral("backupId")).toString();
    if (rec.backupId.isEmpty())
        rec.backupId = QFileInfo(rec.backupDir).fileName();
    rec.itemId = root.value(QStringLiteral("itemId")).toString();
    rec.itemName = root.value(QStringLiteral("itemName")).toString();
    if (rec.itemName.isEmpty())
        rec.itemName = root.value(QStringLiteral("label")).toString();
    rec.createdAt = root.value(QStringLiteral("timestamp")).toString();

    qint64 totalBytes = 0;
    {
        QDirIterator sizeIt(rec.backupDir, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
        while (sizeIt.hasNext()) {
            sizeIt.next();
            totalBytes += sizeIt.fileInfo().size();
        }
    }
    rec.sizeBytes = totalBytes;

    const QJsonArray entries = root.value(QStringLiteral("entries")).toArray();
    for (const QJsonValue &val : entries) {
        const QJsonObject e = val.toObject();
        const QString orig = e.value(QStringLiteral("originalPath")).toString();
        const QString rel = e.value(QStringLiteral("backupRelPath")).toString();
        if (!orig.isEmpty()) {
            rec.originalPaths.append(orig);
            if (!rel.isEmpty())
                rec.storedRelativePaths.insert(orig, rel);
        }
    }

    if (recordOut)
        *recordOut = rec;
    if (entriesOut)
        *entriesOut = entries;
    return true;
}

} // namespace

BackupManager::BackupManager(const SystemPaths &paths) : m_paths(paths) {}

BackupManager::BackupResult BackupManager::createBackup(const QString &itemId, const QString &itemName,
                                                        const QStringList &pathsToBackup) const {
    BackupResult result;
    result.record.itemId = itemId;
    result.record.itemName = itemName;

    QStringList existingPaths;
    QSet<QString> seen;
    for (const QString &raw : pathsToBackup) {
        if (raw.trimmed().isEmpty())
            continue;
        const QString expanded = QDir::cleanPath(m_paths.expandHome(raw.trimmed()));
        if (seen.contains(expanded))
            continue;
        seen.insert(expanded);

        if (isProtectedOmarchyPath(expanded, m_paths)) {
            result.ok = false;
            result.error = QStringLiteral("Refusing to snapshot protected system path: %1").arg(expanded);
            return result;
        }

        // Use lstat so dangling symlinks are recognized as existing filesystem entries.
        struct stat st {};
        if (::lstat(QFile::encodeName(expanded).constData(), &st) == 0)
            existingPaths.append(expanded);
    }

    // Header contract: succeed with empty storedRelativePaths when no target exists yet.
    if (existingPaths.isEmpty()) {
        result.ok = true;
        result.record.originalPaths = pathsToBackup;
        return result;
    }

    const QString rootDir = QDir::cleanPath(m_paths.backupDir);
    if (rootDir.isEmpty()) {
        result.ok = false;
        result.error = QStringLiteral("Backup root directory is not configured");
        return result;
    }
    if (!QDir().mkpath(rootDir)) {
        result.ok = false;
        result.error = QStringLiteral("Failed to create backup directory: %1").arg(rootDir);
        return result;
    }

    const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
    const QString isoTimestamp = nowUtc.toString(Qt::ISODateWithMs);
    const QString dirStamp = nowUtc.toString(QStringLiteral("yyyyMMddTHHmmsszzz'Z'"));
    const QString slug = sanitizeSlug(!itemId.isEmpty() ? itemId : itemName);

    QString backupId = dirStamp + QLatin1Char('-') + slug;
    QString finalDir = rootDir + QLatin1Char('/') + backupId;
    int suffix = 2;
    while (QFileInfo::exists(finalDir)) {
        backupId = QStringLiteral("%1-%2-%3").arg(dirStamp, slug).arg(suffix++);
        finalDir = rootDir + QLatin1Char('/') + backupId;
    }

    const QString stageDir =
        rootDir + QStringLiteral("/.tmp-%1-%2").arg(backupId).arg(QRandomGenerator::global()->generate64(), 0, 16);
    const QString filesDir = stageDir + QStringLiteral("/files");
    if (!QDir().mkpath(filesDir)) {
        result.ok = false;
        result.error = QStringLiteral("Failed to create staging backup directory: %1").arg(stageDir);
        return result;
    }

    auto abortStage = [&](const QString &err) -> BackupResult {
        makeWritableRecursivelyForRemoval(stageDir);
        BackupResult failed;
        failed.ok = false;
        failed.error = err;
        return failed;
    };

    QJsonArray entriesArr;
    BackupRecord record;
    record.backupId = backupId;
    record.itemId = itemId;
    record.itemName = itemName;
    record.createdAt = isoTimestamp;
    record.backupDir = finalDir;

    for (int i = 0; i < existingPaths.size(); ++i) {
        const QString &origPath = existingPaths.at(i);
        struct stat st {};
        if (::lstat(QFile::encodeName(origPath).constData(), &st) != 0)
            continue;

        const QString baseName = sanitizeFileName(QFileInfo(origPath).fileName());
        const QString relPath = QStringLiteral("files/%1-%2").arg(i, 3, 10, QLatin1Char('0')).arg(baseName);
        const QString storedPath = stageDir + QLatin1Char('/') + relPath;

        bool isDir = false;
        bool isSymlink = false;
        QString symlinkTarget;
        QString copyErr;

        if (S_ISLNK(st.st_mode)) {
            isSymlink = true;
            if (!readSymlinkTarget(origPath, &symlinkTarget, &copyErr))
                return abortStage(copyErr);
            if (!createSymlinkAtomically(symlinkTarget, storedPath, &copyErr))
                return abortStage(copyErr);
        } else if (S_ISDIR(st.st_mode)) {
            isDir = true;
            if (!copyDirectoryTreePreserve(origPath, storedPath, &copyErr))
                return abortStage(copyErr);
        } else if (S_ISREG(st.st_mode)) {
            if (!copyRegularFilePreserve(origPath, storedPath, st, &copyErr))
                return abortStage(copyErr);
        } else {
            // Skip non-regular special entries (sockets/FIFOs).
            continue;
        }

        record.originalPaths.append(origPath);
        record.storedRelativePaths.insert(origPath, relPath);

        entriesArr.append(QJsonObject{
            {QStringLiteral("originalPath"), origPath},
            {QStringLiteral("displayPath"), m_paths.tildePath(origPath)},
            {QStringLiteral("backupRelPath"), relPath},
            {QStringLiteral("isDir"), isDir},
            {QStringLiteral("isSymlink"), isSymlink},
            {QStringLiteral("symlinkTarget"), symlinkTarget},
            {QStringLiteral("mode"), static_cast<int>(st.st_mode & 07777)},
        });
    }

    const QJsonObject metadata{
        {QStringLiteral("version"), 1},
        {QStringLiteral("backupId"), backupId},
        {QStringLiteral("timestamp"), isoTimestamp},
        {QStringLiteral("itemId"), itemId},
        {QStringLiteral("itemName"), itemName},
        {QStringLiteral("label"), itemName.isEmpty() ? itemId : itemName},
        {QStringLiteral("action"), QStringLiteral("backup")},
        {QStringLiteral("entries"), entriesArr},
    };

    QString metaErr;
    if (!writeJsonAtomically(metadata, stageDir + QStringLiteral("/metadata.json"), &metaErr))
        return abortStage(metaErr);

    if (::rename(QFile::encodeName(stageDir).constData(), QFile::encodeName(finalDir).constData()) != 0) {
        return abortStage(QStringLiteral("Failed to finalize backup directory %1: %2")
                              .arg(finalDir, QString::fromLocal8Bit(std::strerror(errno))));
    }

    result.ok = true;
    result.record = record;
    qint64 totalBytes = 0;
    {
        QDirIterator sizeIt(finalDir, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
        while (sizeIt.hasNext()) {
            sizeIt.next();
            totalBytes += sizeIt.fileInfo().size();
        }
    }
    result.record.sizeBytes = totalBytes;
    return result;
}

qint64 BackupManager::totalBackupBytes() const {
    qint64 total = 0;
    for (const BackupRecord &rec : listBackups(0))
        total += rec.sizeBytes;
    return total;
}

BackupDiffPreview BackupManager::previewRestoreDiff(const QString &backupId) const {
    BackupDiffPreview preview;
    preview.backupId = backupId;
    if (backupId.trimmed().isEmpty()) {
        preview.error = QStringLiteral("Backup ID is empty");
        return preview;
    }

    QString backupDirPath;
    if (QDir::isAbsolutePath(backupId)) {
        backupDirPath = QDir::cleanPath(backupId);
    } else {
        if (backupId.contains(QLatin1Char('/')) || backupId.contains(QLatin1Char('\\'))
            || backupId == QLatin1String(".") || backupId == QLatin1String("..")
            || backupId.contains(QLatin1String(".."))) {
            preview.error = QStringLiteral("Invalid backup ID: %1").arg(backupId);
            return preview;
        }
        backupDirPath = QDir::cleanPath(m_paths.backupDir + QLatin1Char('/') + backupId);
    }

    BackupRecord rec;
    QJsonArray entries;
    QString parseErr;
    if (!parseMetadataFile(backupDirPath, &rec, &entries, &parseErr)) {
        preview.error = parseErr;
        return preview;
    }

    auto readFileBytes = [](const QString &p, qint64 maxBytes = 256000) -> QByteArray {
        QFile f(p);
        if (!f.open(QIODevice::ReadOnly))
            return {};
        return f.read(maxBytes);
    };
    auto isBinaryBytes = [](const QByteArray &b) -> bool {
        const qsizetype limit = std::min<qsizetype>(b.size(), 4096);
        return b.left(limit).contains('\0');
    };

    auto diffOneFile = [&](const QString &origPath, const QString &storedPath) {
        BackupDiffEntry e;
        e.path = origPath;
        e.displayPath = m_paths.tildePath(origPath);

        const QByteArray backupBytes = readFileBytes(storedPath);
        const bool liveExists = QFileInfo::exists(origPath);
        if (!liveExists) {
            e.status = QStringLiteral("missing");
            if (isBinaryBytes(backupBytes)) {
                e.unifiedDiff = QStringLiteral("# Binary file missing on disk (will be restored)");
            } else {
                const QStringList backupLines = splitLines(QString::fromUtf8(backupBytes));
                const QStringList diffLines = computeUnifiedDiffLines(
                    {}, backupLines, QStringLiteral("(missing) ") + e.displayPath,
                    QStringLiteral("(backup) ") + e.displayPath);
                e.unifiedDiff = redactSecrets(diffLines.join(QLatin1Char('\n')));
                const DiffStats st = countUnifiedDiffLines(e.unifiedDiff);
                e.addedLines = st.added;
                e.removedLines = st.removed;
            }
            preview.totalAdded += e.addedLines;
            preview.totalRemoved += e.removedLines;
            preview.entries.append(e);
            return;
        }

        const QByteArray liveBytes = readFileBytes(origPath);
        if (liveBytes == backupBytes && QFileInfo(origPath).size() == QFileInfo(storedPath).size()) {
            e.status = QStringLiteral("identical");
            preview.entries.append(e);
            return;
        }

        if (isBinaryBytes(liveBytes) || isBinaryBytes(backupBytes)) {
            e.status = QStringLiteral("binary");
            e.unifiedDiff = QStringLiteral("# Binary files differ (%1 bytes live vs %2 bytes backup)")
                                .arg(QFileInfo(origPath).size())
                                .arg(QFileInfo(storedPath).size());
            preview.entries.append(e);
            return;
        }

        e.status = QStringLiteral("modified");
        const QStringList liveLines = splitLines(QString::fromUtf8(liveBytes));
        const QStringList backupLines = splitLines(QString::fromUtf8(backupBytes));
        const QStringList diffLines = computeUnifiedDiffLines(
            liveLines, backupLines, QStringLiteral("Current: ") + e.displayPath,
            QStringLiteral("Backup: ") + e.displayPath);
        e.unifiedDiff = redactSecrets(diffLines.join(QLatin1Char('\n')));
        const DiffStats st = countUnifiedDiffLines(e.unifiedDiff);
        e.addedLines = st.added;
        e.removedLines = st.removed;
        preview.totalAdded += e.addedLines;
        preview.totalRemoved += e.removedLines;
        preview.entries.append(e);
    };

    for (const QJsonValue &val : entries) {
        const QJsonObject obj = val.toObject();
        const QString origClean = QDir::cleanPath(m_paths.expandHome(obj.value(QStringLiteral("originalPath")).toString()));
        const QString relPath = obj.value(QStringLiteral("backupRelPath")).toString();
        if (!isSafeRelativeBackupPath(relPath))
            continue;
        const QString storedFull = QDir::cleanPath(backupDirPath + QLatin1Char('/') + relPath);
        if (!isPathWithin(storedFull, QDir::cleanPath(backupDirPath)))
            continue;

        const bool isDir = obj.value(QStringLiteral("isDir")).toBool();
        const bool isSymlink = obj.value(QStringLiteral("isSymlink")).toBool();
        if (isSymlink) {
            BackupDiffEntry e;
            e.path = origClean;
            e.displayPath = m_paths.tildePath(origClean);
            const QString storedTarget = obj.value(QStringLiteral("symlinkTarget")).toString();
            QString liveTarget;
            if (!readSymlinkTarget(origClean, &liveTarget, nullptr)) {
                e.status = QStringLiteral("missing");
                e.addedLines = 1;
                e.unifiedDiff = QStringLiteral("+symlink -> %1").arg(storedTarget);
            } else if (liveTarget == storedTarget) {
                e.status = QStringLiteral("identical");
            } else {
                e.status = QStringLiteral("modified");
                e.addedLines = 1;
                e.removedLines = 1;
                e.unifiedDiff = QStringLiteral("-symlink -> %1\n+symlink -> %2").arg(liveTarget, storedTarget);
            }
            preview.totalAdded += e.addedLines;
            preview.totalRemoved += e.removedLines;
            preview.entries.append(e);
        } else if (isDir) {
            int visited = 0;
            QDirIterator it(storedFull, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
            while (it.hasNext() && visited < 40) {
                const QString sf = it.next();
                if (sf.contains(QLatin1String("/.git/")))
                    continue;
                ++visited;
                const QString rel = QDir(storedFull).relativeFilePath(sf);
                diffOneFile(origClean + QLatin1Char('/') + rel, sf);
            }
        } else {
            diffOneFile(origClean, storedFull);
        }
    }

    preview.ok = true;
    return preview;
}

bool BackupManager::deleteBackup(const QString &backupId, QString *errorOut) const {
    if (backupId.trimmed().isEmpty() || backupId.contains(QLatin1Char('/')) || backupId.contains(QLatin1Char('\\'))
        || backupId == QLatin1String(".") || backupId == QLatin1String("..")
        || backupId.contains(QLatin1String(".."))) {
        if (errorOut)
            *errorOut = QStringLiteral("Invalid backup ID: %1").arg(backupId);
        return false;
    }
    const QString rootClean = QDir::cleanPath(m_paths.backupDir);
    const QString targetDir = QDir::cleanPath(rootClean + QLatin1Char('/') + backupId);
    if (rootClean.isEmpty() || targetDir == rootClean || !isPathWithin(targetDir, rootClean)) {
        if (errorOut)
            *errorOut = QStringLiteral("Refusing to delete path outside backup directory: %1").arg(targetDir);
        return false;
    }
    if (!QFileInfo(targetDir).isDir()) {
        if (errorOut)
            *errorOut = QStringLiteral("Backup not found: %1").arg(backupId);
        return false;
    }
    if (!makeWritableRecursivelyForRemoval(targetDir)) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to remove backup directory: %1").arg(targetDir);
        return false;
    }
    return true;
}

BackupManager::PruneResult BackupManager::pruneBackups(int keepCount, int keepDays) const {
    PruneResult res;
    const QList<BackupRecord> all = listBackups(0); // newest-first
    const QDateTime cutoff = (keepDays > 0) ? QDateTime::currentDateTimeUtc().addDays(-keepDays) : QDateTime{};

    for (int i = 0; i < all.size(); ++i) {
        const BackupRecord &rec = all.at(i);
        const bool keepByCount = (keepCount > 0 && i < keepCount);
        const QDateTime created = parseIsoTimestamp(rec.createdAt);
        const bool keepByAge = (cutoff.isValid() && created.isValid() && created >= cutoff);
        if (keepByCount || keepByAge)
            continue;
        if (deleteBackup(rec.backupId)) {
            ++res.removedCount;
            res.freedBytes += rec.sizeBytes;
            res.removedIds.append(rec.backupId);
        }
    }
    return res;
}

QList<BackupRecord> BackupManager::listBackups(int maxCount) const {
    QList<BackupRecord> records;
    const QDir root(m_paths.backupDir);
    if (!root.exists())
        return records;

    const QFileInfoList dirs = root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo &info : dirs) {
        if (info.fileName().startsWith(QLatin1Char('.')))
            continue;
        BackupRecord rec;
        if (parseMetadataFile(info.absoluteFilePath(), &rec))
            records.append(rec);
    }

    std::sort(records.begin(), records.end(), [](const BackupRecord &a, const BackupRecord &b) {
        if (a.createdAt != b.createdAt)
            return a.createdAt > b.createdAt;
        return a.backupId > b.backupId;
    });

    if (maxCount > 0 && records.size() > maxCount)
        records.resize(maxCount);
    return records;
}

BackupManager::RestoreResult BackupManager::restoreBackup(const QString &backupId) const {
    RestoreResult result;
    if (backupId.trimmed().isEmpty()) {
        result.error = QStringLiteral("Backup ID is empty");
        return result;
    }

    QString backupDirPath;
    if (QDir::isAbsolutePath(backupId)) {
        backupDirPath = QDir::cleanPath(backupId);
    } else {
        if (backupId.contains(QLatin1Char('/')) || backupId.contains(QLatin1Char('\\'))
            || backupId == QLatin1String(".") || backupId == QLatin1String("..")
            || backupId.contains(QLatin1String(".."))) {
            result.error = QStringLiteral("Invalid backup ID: %1").arg(backupId);
            return result;
        }
        backupDirPath = QDir::cleanPath(m_paths.backupDir + QLatin1Char('/') + backupId);
    }

    BackupRecord rec;
    QJsonArray entries;
    QString parseErr;
    if (!parseMetadataFile(backupDirPath, &rec, &entries, &parseErr)) {
        result.error = parseErr;
        return result;
    }

    struct PlannedEntry {
        QString originalPath;
        QString storedPath;
        bool isDir = false;
        bool isSymlink = false;
        QString symlinkTarget;
        mode_t mode = 0644;
        bool hasMode = false;
    };

    QList<PlannedEntry> planned;
    planned.reserve(entries.size());

    // Pre-flight validation before mutating any destination file.
    for (const QJsonValue &val : entries) {
        const QJsonObject obj = val.toObject();
        const QString rawOrig = obj.value(QStringLiteral("originalPath")).toString();
        const QString relPath = obj.value(QStringLiteral("backupRelPath")).toString();
        const bool isDir = obj.value(QStringLiteral("isDir")).toBool();
        const bool isSymlink = obj.value(QStringLiteral("isSymlink")).toBool();
        const QString symlinkTarget = obj.value(QStringLiteral("symlinkTarget")).toString();

        const QString origClean = QDir::cleanPath(m_paths.expandHome(rawOrig));
        if (isProtectedOmarchyPath(origClean, m_paths)) {
            result.error = QStringLiteral("Refusing to restore into protected path: %1").arg(origClean);
            return result;
        }

        if (!isSafeRelativeBackupPath(relPath)) {
            result.error = QStringLiteral("Unsafe backup entry path in metadata: %1").arg(relPath);
            return result;
        }

        const QString storedFull = QDir::cleanPath(backupDirPath + QLatin1Char('/') + relPath);
        if (!isPathWithin(storedFull, QDir::cleanPath(backupDirPath))) {
            result.error = QStringLiteral("Backup entry escapes backup directory: %1").arg(relPath);
            return result;
        }

        struct stat storedSt {};
        const bool storedExists = (::lstat(QFile::encodeName(storedFull).constData(), &storedSt) == 0);
        if (!isSymlink && !storedExists) {
            result.error = QStringLiteral("Backed-up payload missing: %1").arg(storedFull);
            return result;
        }
        if (isSymlink && symlinkTarget.isEmpty() && !storedExists) {
            result.error = QStringLiteral("Backed-up symlink target missing for: %1").arg(origClean);
            return result;
        }

        PlannedEntry p;
        p.originalPath = origClean;
        p.storedPath = storedFull;
        p.isDir = isDir;
        p.isSymlink = isSymlink;
        p.symlinkTarget = symlinkTarget;
        if (obj.contains(QStringLiteral("mode"))) {
            p.mode = static_cast<mode_t>(obj.value(QStringLiteral("mode")).toInt(0644) & 07777);
            p.hasMode = true;
        }
        planned.append(p);
    }

    // Perform restoration per validated entry.
    for (const PlannedEntry &entry : planned) {
        const QString parentDir = QFileInfo(entry.originalPath).absolutePath();
        if (!QDir().mkpath(parentDir)) {
            result.error = QStringLiteral("Failed to create parent directory: %1").arg(parentDir);
            return result;
        }

        // Re-check protected paths after mkpath in case an ancestor resolved unexpectedly.
        if (isProtectedOmarchyPath(entry.originalPath, m_paths)) {
            result.error = QStringLiteral("Refusing to overwrite protected path: %1").arg(entry.originalPath);
            return result;
        }

        QString opErr;
        if (entry.isSymlink) {
            QString target = entry.symlinkTarget;
            if (target.isEmpty() && !readSymlinkTarget(entry.storedPath, &target, &opErr)) {
                result.error = opErr;
                return result;
            }
            if (!createSymlinkAtomically(target, entry.originalPath, &opErr)) {
                result.error = opErr;
                return result;
            }
        } else if (entry.isDir) {
            const QString tempDir =
                parentDir
                + QStringLiteral("/.omakit-restore-%1").arg(QRandomGenerator::global()->generate64(), 0, 16);
            if (!copyDirectoryTreePreserve(entry.storedPath, tempDir, &opErr)) {
                makeWritableRecursivelyForRemoval(tempDir);
                result.error = opErr;
                return result;
            }

            const QByteArray origEnc = QFile::encodeName(entry.originalPath);
            struct stat origSt {};
            const bool origExists = (::lstat(origEnc.constData(), &origSt) == 0);
            QString oldAside;
            if (origExists) {
                oldAside =
                    parentDir
                    + QStringLiteral("/.omakit-old-%1").arg(QRandomGenerator::global()->generate64(), 0, 16);
                if (::rename(origEnc.constData(), QFile::encodeName(oldAside).constData()) != 0) {
                    const QString err = QString::fromLocal8Bit(std::strerror(errno));
                    makeWritableRecursivelyForRemoval(tempDir);
                    result.error = QStringLiteral("Failed to move existing target %1 aside: %2")
                                       .arg(entry.originalPath, err);
                    return result;
                }
            }

            if (::rename(QFile::encodeName(tempDir).constData(), origEnc.constData()) != 0) {
                const QString err = QString::fromLocal8Bit(std::strerror(errno));
                if (!oldAside.isEmpty())
                    ::rename(QFile::encodeName(oldAside).constData(), origEnc.constData());
                makeWritableRecursivelyForRemoval(tempDir);
                result.error = QStringLiteral("Failed to restore directory %1: %2").arg(entry.originalPath, err);
                return result;
            }

            if (!oldAside.isEmpty())
                makeWritableRecursivelyForRemoval(oldAside);
        } else {
            struct stat storedSt {};
            if (::lstat(QFile::encodeName(entry.storedPath).constData(), &storedSt) != 0) {
                result.error = QStringLiteral("Failed to stat backup file %1").arg(entry.storedPath);
                return result;
            }
            if (entry.hasMode)
                storedSt.st_mode = (storedSt.st_mode & ~static_cast<mode_t>(07777)) | entry.mode;

            // If a directory currently sits where a regular file should be restored, move it aside.
            struct stat destSt {};
            const QByteArray origEnc = QFile::encodeName(entry.originalPath);
            if (::lstat(origEnc.constData(), &destSt) == 0 && S_ISDIR(destSt.st_mode)) {
                if (!makeWritableRecursivelyForRemoval(entry.originalPath)) {
                    result.error =
                        QStringLiteral("Failed to remove existing directory at %1").arg(entry.originalPath);
                    return result;
                }
            }

            if (!copyRegularFilePreserve(entry.storedPath, entry.originalPath, storedSt, &opErr)) {
                result.error = opErr;
                return result;
            }
        }

        result.restoredPaths.append(entry.originalPath);
    }

    result.ok = true;
    return result;
}

} // namespace omakit
