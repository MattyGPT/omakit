#pragma once

// ActionPlanner: translates CustomizationItems and CompositeStacks into safe,
// ordered, batched ActionPlans for Install, Uninstall/Revert, Disable, and
// RestoreStock — including pacman -Rns --print cascade checks, active bar/theme
// guards, path-traversal checks, and git URL validation.

#include "types.h"

namespace omakit {

class ActionPlanner {
public:
    explicit ActionPlanner(const SystemPaths &paths = SystemPaths::systemDefaults());

    // Build an execution plan for a single item (install, uninstall, disable, restore_stock).
    // Set `runLiveCascadeCheck = false` for non-blocking UI preview paths where
    // pacman -Rs --print is run asynchronously or served from a cache.
    ActionPlan planItem(const CustomizationItem &item, ActionKind action, const ScanSnapshot &live,
                        const ManifestDocument &contextDoc, bool runLiveCascadeCheck = true) const;

    // Build a multi-step dependency-ordered plan for a composite stack.
    // Uninstall runs in strict reverse order and excludes packages shared with
    // other active stacks or stock Omarchy base packages.
    ActionPlan planStack(const CompositeStack &stack, ActionKind action, const ScanSnapshot &live,
                         const ManifestDocument &contextDoc, bool runLiveCascadeCheck = true) const;

    // Combine and optimize multiple queued plans:
    // - batches consecutive Arch/Omarchy repo pacman -S / -Rns calls into ONE pkexec prompt
    // - orders installs: channel -> curated -> repo pkgs -> AUR -> mise -> themes -> plugins -> hooks -> webapps -> services -> defaults
    // - orders uninstalls in strict reverse
    ActionPlan combineAndOptimize(const QList<ActionPlan> &plans, bool runLiveCascadeCheck = true) const;

    // Unprivileged dry-run (`pacman -Rns --print`) returning packages that would
    // be removed if `packages` are dropped, flagging any stock base collisions.
    struct CascadeCheck {
        bool ok = false;
        QStringList wouldRemove;
        QStringList stockBaseHits;
        QString error;
    };
    CascadeCheck checkPackageRemovalCascade(const QStringList &packages, const QSet<QString> &stockBase) const;

    // Check whether a package is allow-listed in Omarchy's curated polkit policy.
    bool isCuratedPackage(const QString &pkgName) const;

    // Validate a git URL (rejects option injection / unsafe transports) and safe config relative paths.
    static bool isSafeGitUrl(const QString &url);
    static bool isSafeRelativePath(const QString &relPath);
    static bool isProtectedSystemPath(const QString &expandedPath, const SystemPaths &paths);

private:
    SystemPaths m_paths;
};

} // namespace omakit
