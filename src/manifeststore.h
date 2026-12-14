#pragma once

// ManifestStore: parses and exports Omarchy Customization Manifest JSON
// (backward-compatible v1.0, v1.1, and v1.2), hoisting raw_sections diffs onto
// items, preserving manifestAddedAt/manifestUpdatedAt on re-export, and writing
// atomically via QSaveFile(setDirectWriteFallback(false)).

#include "types.h"

#include <QByteArray>
#include <QJsonDocument>
#include <QString>

namespace omakit {

class ManifestStore {
public:
    struct LoadResult {
        bool ok = false;
        ManifestDocument document;
        QString error;
    };

    struct SaveResult {
        bool ok = false;
        QString error;
    };

    static LoadResult loadFromFile(const QString &filePath);
    static LoadResult parseJson(const QByteArray &jsonBytes, const QString &sourcePath = {});

    static QJsonDocument toJsonDocument(const ManifestDocument &doc);
    static SaveResult saveToFile(const ManifestDocument &doc, const QString &filePath);

    // Export a human-readable Markdown checklist of manual/guided steps.
    static QString renderManualChecklistMarkdown(const ManifestDocument &doc, const QList<CustomizationItem> &items,
                                                 const QList<CompositeStack> &stacks);
    static SaveResult saveTextAtomically(const QString &content, const QString &filePath);

    static QString computeSemanticHash(const ManifestDocument &doc);
    static QString computeItemFingerprint(const CustomizationItem &item);
    static void preserveManifestTimestamps(ManifestDocument &nextDoc, const ManifestDocument &previousDoc);
};

} // namespace omakit
