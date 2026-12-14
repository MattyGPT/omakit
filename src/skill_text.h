#pragma once

#include <QString>

namespace omakit {

inline QString bundledSkillMarkdown() {
    return QStringLiteral(
        "---\n"
        "name: omakit\n"
        "description: >\n"
        "  Audit, diff, plan, and manage Omarchy Linux customizations headlessly with the omakit CLI.\n"
        "  Use when inspecting what diverges from stock Omarchy, comparing a customization manifest\n"
        "  against the current machine, or generating safe install/uninstall plans.\n"
        "---\n"
        "\n"
        "# Omakit CLI for Agents\n"
        "\n"
        "`omakit` inspects Omarchy customizations against `/usr/share/omarchy/`, reconciles imported\n"
        "manifests against live machine state, and builds safe install/uninstall plans without needing\n"
        "a display.\n"
        "\n"
        "## Commands\n"
        "\n"
        "```bash\n"
        "# Audit this machine and emit Manifest Schema v1.2 JSON (with machine & manifest timestamps)\n"
        "omakit scan --json\n"
        "omakit scan --json --portability portable --sort machine_modified --output /tmp/manifest.json\n"
        "omakit scan --sort machine_modified --group time --status installed\n"
        "\n"
        "# Compare an imported manifest against the live machine (read-only declarative probes + drift direction)\n"
        "omakit diff ~/Documents/Omarchy-System-Report/omarchy-customization-manifest.json --json\n"
        "omakit diff manifest.json --json --portability portable --category packages --sort status --group auto\n"
        "omakit diff manifest.json --check --portability portable   # exits 0 if in sync, 2 if drift exists\n"
        "\n"
        "# Inspect full item details, timestamps, 3-way diffs, user notes, and safety summary\n"
        "omakit show config:hypr/bindings.lua [--manifest manifest.json] --json\n"
        "\n"
        "# Dry-run an install or uninstall plan (commands, backups, warnings, pacman cascade check)\n"
        "omakit plan install pkg:ghostty stack:afterburn-cursor-fx --manifest manifest.json --json\n"
        "omakit plan uninstall pkg:vivaldi --json\n"
        "\n"
        "# Inspect local action history, backups, diff-before-restore, and prune old snapshots\n"
        "omakit history --limit 25 --json\n"
        "omakit backups --json\n"
        "omakit backups --prune --keep 20 --days 30\n"
        "omakit restore <backup-id> --diff\n"
        "omakit restore <backup-id> --yes\n"
        "\n"
        "# Launch the desktop app (optionally opening a manifest in Recreate / Diff mode)\n"
        "omakit open [manifest.json]\n"
        "```\n"
        "\n"
        "## Exit Codes & Safety\n"
        "\n"
        "- Exits `0` on success and `1` on errors (with diagnostics on `stderr`).\n"
        "- `scan`, `diff`, and `plan` are strictly read-only and never execute commands from manifests.\n"
        "- Always inspect `warnings`, `blocked_by_stock_base`, `cascade_removals`, and `backup_paths`\n"
        "  in `omakit plan --json` before applying destructive or privileged changes.\n");
}

} // namespace omakit
