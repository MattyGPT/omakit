#pragma once

// BundleManager: handles fresh-install export readiness, self-contained JSON
// export with optional embedded secret-redacted payloads, portable
// .omakit-bundle.tar.zst archive export/inspect/load (with strict path-traversal
// guards), and bi-directional "Update Manifest from This Box" (pull/absorb).

#include "manifeststore.h"
#include "types.h"

#include <QString>
#include <QStringList>

namespace omakit {

class BundleManager {
public:
    struct ExportOptions {
        bool includePersonal = false;
        bool includeMachineSpecific = false;
        bool embedPayloads = false;
    };

    struct ExportReadiness {
        int totalExported = 0;
        int autoRecreatableCount = 0;
        int portableCount = 0;
        int personalCount = 0;
        int machineSpecificCount = 0;
        int manualOnlyCount = 0;
        int payloadItemCount = 0;
        int redactedSecretCount = 0;
        qint64 estimatedJsonBytes = 0;
        qint64 estimatedBundleBytes = 0;
        QStringList warnings;
    };

    struct BundleExportResult {
        bool ok = false;
        QString error;
        int itemCount = 0;
        int payloadFileCount = 0;
        int redactedSecretCount = 0;
        qint64 archiveSizeBytes = 0;
    };

    struct BundleInspectResult {
        bool ok = false;
        QString error;
        QString sourceHost;
        QString omarchyVersion;
        QString generatedAt;
        int itemCount = 0;
        int stackCount = 0;
        int payloadFileCount = 0;
        int redactedSecretCount = 0;
        qint64 archiveSizeBytes = 0;
        QStringList payloadEntries;
    };

    struct AbsorbResult {
        int absorbedCount = 0;
        QStringList absorbedIds;
        QString error;
    };

    static bool isBundlePath(const QString &filePath);

    static ExportReadiness computeExportReadiness(const ManifestDocument &doc, const SystemPaths &paths,
                                                  const ExportOptions &opts);

    static ManifestDocument prepareExportDocument(const ManifestDocument &sourceDoc, const SystemPaths &paths,
                                                  const ExportOptions &opts, int *redactedCountOut = nullptr,
                                                  int *payloadItemCountOut = nullptr);

    static BundleExportResult exportBundle(const ManifestDocument &sourceDoc, const QString &bundlePath,
                                           const SystemPaths &paths, const ExportOptions &opts);

    static BundleInspectResult inspectBundle(const QString &bundlePath);

    // Loads either a plain manifest JSON or a .omakit-bundle.tar.zst archive.
    // When loading a bundle, extracts safely into a managed temp directory whose
    // path is returned in *extractedTempDirOut (caller cleans up when done).
    static ManifestStore::LoadResult loadManifestOrBundle(const QString &filePath,
                                                          QString *extractedTempDirOut = nullptr);

    // Bi-directional sync: absorbs live machine state for one item (or all drifted
    // items) back into an open manifest, preserving manifestAddedAt & user notes
    // while bumping manifestUpdatedAt and recomputing semanticHash.
    static bool absorbItemFromLive(ManifestDocument &targetDoc, const QString &itemId, const ScanSnapshot &live,
                                   const SystemPaths &paths, QString *errorOut = nullptr);
    static AbsorbResult absorbAllDriftedFromLive(ManifestDocument &targetDoc, const ScanSnapshot &live,
                                                 const SystemPaths &paths);
};

} // namespace omakit
