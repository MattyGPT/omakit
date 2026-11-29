#pragma once

// LiveReconciler: computes per-item and per-stack LiveStatus against a live
// ScanSnapshot using purely declarative, shell-free C++ probes (never runs
// arbitrary commands from an imported manifest during inspection).

#include "types.h"

namespace omakit {

class LiveReconciler {
public:
    // Reconcile every item and composite stack in `target` against `live`.
    // When `isLocalAudit` is true, `target` represents this box itself; when
    // false, `target` is an imported manifest being compared against this box.
    static ManifestDocument reconcile(const ManifestDocument &target, const ScanSnapshot &live,
                                      const SystemPaths &paths, bool isLocalAudit);

    // Reconcile a single item against the live snapshot.
    static LiveStatus probeItem(const CustomizationItem &item, const ScanSnapshot &live, const SystemPaths &paths,
                                bool isLocalAudit, QString *detailOut = nullptr);

    // Compute aggregate LiveStatus and installedMemberCount for a stack.
    static void reconcileStack(CompositeStack &stack, const QHash<QString, CustomizationItem> &itemsById,
                               const SystemPaths &paths);

    // Synthesize missing v1.1 fields (uninstall, checkInstalled, backupPaths,
    // warnings, stackIds) when loading v1.0 manifests.
    static void synthesizeMissingMetadata(ManifestDocument &doc);
};

} // namespace omakit
