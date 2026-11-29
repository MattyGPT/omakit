# Omakit Tutorial & Reference Guide

A visual walkthrough for **humans** and **AI coding agents** covering how Omakit audits Omarchy customizations, safely reverts or uninstalls changes, recreates environments on a fresh machine, and integrates with headless scripts.

> **Try every step safely:** This repository ships a 100% synthetic sample manifest at [`docs/demo-manifest.json`](demo-manifest.json). Run `omakit open docs/demo-manifest.json` (or `omakit diff docs/demo-manifest.json --json`) to explore without mutating your system.

## Table of Contents

1. [How Omakit Works](#1-how-omakit-works)
2. [Workflow 1: Auditing, Searching & Reverting Changes on Your Machine](#2-workflow-1-auditing-searching--reverting-changes-on-your-machine)
3. [Workflow 2: Recreating Your Setup on a Fresh or Second Machine](#3-workflow-2-recreating-your-setup-on-a-fresh-or-second-machine)
4. [Workflow 3: Using Omakit from AI Agents & Scripts](#4-workflow-3-using-omakit-from-ai-agents--scripts)

---

## 1. How Omakit Works

Omakit compares live system state against Omarchy's read-only stock baselines in `/usr/share/omarchy/` (`omarchy-base.packages`, `omarchy-other.packages`, default configs, themes, shell plugins, hooks, desktop entries, and systemd unit lists).

### Two Source Contexts, One Window

The pill in the top-left header always shows which context you are working in:

- **`This Box: <hostname>` (Audit & Manage)** — Default on launch. Shows every customization detected on the current machine vs stock Omarchy. Primary actions revert or uninstall changes back to stock (or restore removed stock packages).
- **`Manifest: <hostname>` (Recreate / Diff)** — Opened via `Ctrl+O` or `omakit open <manifest.json>`. Compares another machine's exported manifest against *this* box in real time. Automatically narrows the portability filter to **`Portable`** so personal mounts and hardware-specific settings stay opt-in. Click `×` on the source pill or press `Ctrl+L` to return to **This Box**.

![Omakit main two-pane workspace](screenshots/hero-dark.png)

### Portability Tiers & Live Status Badges

Every item is tagged with a **portability tier** (`1` / `2` / `3` toggles each filter):

- **`Portable`** — Safe and useful to recreate from upstream sources on any Omarchy machine (packages, themes, git plugins, defaults, dev tools).
- **`Personal`** — Personal/household workflows (NAS mounts, private backup timers, custom scripts).
- **`Machine`** — Hardware-tied settings (HiDPI panel scale, GPU drivers, USB udev rules, fingerprint drop-ins).

When comparing against the live system, Omakit uses **purely declarative C++ probes** (`pacman -Q`, `systemctl`, `git`, SHA-256 file hashes, Omarchy state files — never executing shell commands from imported JSON) to assign each item's status:

| Badge | Meaning |
|---|---|
| **Installed** | Present on this machine and matches the manifest target |
| **Missing** | Absent on this machine — ready to install/recreate |
| **Differs** | Present locally, but diverges (different default, dirty git edits, or modified config hash) |
| **Removed** | A stock `omarchy-base` package absent from this system (can be restored to stock) |
| **Manual** | Requires manual review (local scripts without upstream URL, `/etc/fstab`, custom `/etc/*` files) |
| **Inactive** | Installed locally (e.g., an unused shell plugin) but disabled in `shell.json`; hidden unless `Inactive` is toggled on |

### Built-In Safety Guardrails

- **Exact command preview** before anything runs (both **Install** and **Uninstall / Revert** tabs).
- **Automatic local backups** in `~/.local/state/omakit/backups/<timestamp>-<slug>/` before reverting configs or deleting hooks, web apps, local binaries, or non-git/dirty plugins and themes — with one-click **Restore** from the **Backups** dialog.
- **Dependency cascade protection** — runs unprivileged `pacman -Rs --print` before dropping packages and **blocks** removals that would pull in protected `omarchy-base.packages`, `omarchy`, or `hyprland`.
- **Safe bar & theme teardown** — automatically prepends `omarchy bar defaults` before removing an active custom bar plugin, and switches to `tokyo-night` before removing the active theme.
- **Batched `pkexec` + native polkit reasons** — batches queued repo installs/removals into a single `pkexec pacman` transaction preceded by `omarchy-shell -q omarchy.polkit expect` so the polkit prompt explains exactly what Omakit is doing.
- **Window-close safety** — holds a `QEventLoopLocker` while a transaction is active and never `SIGKILL`s an active `pacman` commit (Cancel drains after the current package step).
- **Read-only stock & `/etc` safety** — never modifies `/usr/share/omarchy/`, never deletes `pacman -Qo`-owned binaries, and keeps `/etc/fstab` and `/etc/*` strictly manual-only.

---

## 2. Workflow 1: Auditing, Searching & Reverting Changes on Your Machine

### Step 1: Launch & Find What You Want to Inspect

Open **Omakit** from the app launcher (`Super + Space` → `Omakit`) or terminal (`omakit`).

Press **`/`** (or `Ctrl+F`) to search instantaneously across **names, IDs, categories, file paths, install/uninstall commands, upstream URLs, notes, and composite stack member names**. Space-separated words are AND-matched — for example:

- `ghostty` — finds the `ghostty` package, `Default Terminal: ghostty`, and `~/.config/ghostty/config`
- `refresh bindings.lua` — jumps straight to `hypr: bindings.lua`
- `extra drop` — narrows to Arch `extra` repository packages with drop commands

Press **`Enter`** to return focus to the list while keeping your filter active, click **`×`** inside the search box (or press `Escape`) to clear, or click **`Search everything`** if an active filter chip (like `Inactive` or `Personal`) is hiding a match.

![Omakit multi-field search filtering items in real time](screenshots/search.png)

### Step 2: Inspect Diffs, Warnings & Exact Revert Commands

Select any item with `j`/`k` (or arrow keys) and press **`U`** to view the **Uninstall / Revert** command tab:

- **Config files** (like `~/.config/hypr/bindings.lua` or `~/.config/ghostty/config`) display a color-coded unified diff against `/usr/share/omarchy/config/...`, an **Open in Editor** button, a Safety Caution banner noting the automatic backup path (`~/.local/state/omakit/backups`), and the exact revert command (`omarchy refresh config hypr/bindings.lua`).
- **Defaults** show a clean `stock → current` strip and revert cleanly (e.g., `omarchy default terminal foot`).
- **Plugins & Services** offer a non-destructive **Tier 1 (`Disable`)** action alongside full removal.
- **Composite Stacks** (press **`T`** to switch to `Stacks`) list every member item with its live status and plan teardown in **strict reverse order** (defaults → services → hooks → plugins/themes → configs → packages), automatically **excluding any package shared by stock Omarchy or another installed stack**.

![Omakit Uninstall and Revert preview with unified config diff and safety warning](screenshots/uninstall-revert.png)

### Step 3: Run Safely or Restore from Backup

1. Press **`Enter`** (or click the primary button) to open the **Pre-Flight Confirmation** dialog showing the exact commands, elevation notice, cascade check results, and backup path — or press **`Space`** on multiple items to batch them in the **Execution Queue (`E`)**.
2. Review the live streaming output in the Queue drawer. Once finished, Omakit automatically re-scans affected items so status pills update immediately.
3. Changed your mind after reverting a config, hook, web app, or local plugin? Click **`Backups`** in the header bar (or the quick-restore strip on the item itself) and click **`Restore`** to put the backed-up files right back with original permissions and symlinks intact.

---

## 3. Workflow 2: Recreating Your Setup on a Fresh or Second Machine

### Step 1: Export a Manifest from Your Source Machine

On your configured Omarchy machine, export a portable manifest in either of two ways:

- **GUI:** Press **`Ctrl+E`** (or click **Export**) and save `omarchy-customization-manifest.json` via the native desktop file picker.
- **CLI:**
  ```bash
  omakit scan --json --output ~/omarchy-customization-manifest.json
  ```

All secrets, API keys, tokens, and private key blocks are automatically excluded or redacted before export. Copy that single JSON file to your fresh or second Omarchy machine.

### Step 2: Open the Manifest on the Target Machine

Press **`Ctrl+O`** (or run `omakit open omarchy-customization-manifest.json`). Omakit immediately:

1. Switches the header pill to **`Manifest: <source-host>`**.
2. Reconciles every item and stack against the target box (`Missing`, `Installed`, `Differs`, `Manual`).
3. Defaults the filter strip to **`Portable`** only so personal NAS mounts and old hardware quirks aren't applied by accident (press `2` or `3` if you want to opt into `Personal` or `Machine` items).

### Step 3A: Guided Walkthrough (`W`) — Recommended for Fresh Machines

Press **`W`** (or click **Walkthrough** in the header) to walk through your setup one decision at a time without modal popups:

- **Composite Stacks come first** so multi-part setups (like a terminal kit or theme + bar widget suite) are decided as cohesive units; queuing a stack automatically marks its member items **resolved** so you aren't asked twice.
- Already-matching items are skipped automatically (toggleable if you want to review everything).
- Drive the whole walkthrough from the keyboard:
  - **`Space`** — Queue item/stack & advance
  - **`S`** — Skip & advance
  - **`I`** — Expand inline diff, stack members, and file paths
  - **`B`** / **`Backspace`** — Step back
  - **`R`** — Open the Execution Queue drawer to review & run

At the end, the Summary Card shows how many items are queued, skipped, or manual-only — with one-click **Review & Run Queue** and **Export Manual Checklist** (Markdown).

![Omakit Guided Walkthrough decision card for a composite stack](screenshots/walkthrough.png)

### Step 3B: Batch Queue & Execution Drawer (`E`)

In Manage mode, press **`Space`** on any rows you want to install, then press **`E`** to expand the non-blocking **Execution Queue** drawer (or **`Ctrl+Enter`** to run):

- Consecutive Arch/Omarchy repository packages are **automatically batched into a single `pkexec /usr/bin/pacman -S --noconfirm --needed`** call (one polkit prompt instead of twenty).
- Curated Omarchy apps install passwordlessly via `/usr/bin/omarchy-pkg-add-curated`.
- AUR packages build unprivileged via `yay` using Omakit's pacman-only polkit bridge — and every AUR job includes a **Terminal** button to launch `omarchy-launch-floating-terminal-with-presentation` if you prefer inspecting `PKGBUILD` diffs interactively.
- Failed jobs preserve their full log with one-click **Retry Failed** or **Open in Terminal**.

![Omakit Execution Queue drawer expanded with queued jobs and live log](screenshots/queue-drawer.png)

### Themes, Accessibility & Shortcuts (`?`)

Omakit adapts live whenever you switch Omarchy themes (dark or light), Hyprland corner rounding, display text size (`omarchy display text size`), or language (`omarchy language`, including full RTL mirroring with left-to-right shell blocks). Press **`?`** or **`F1`** anytime for the keyboard overlay:

| Light Theme (`catppuccin-latte`) | Keyboard Shortcuts (`?`) |
|---|---|
| ![Light theme](screenshots/light-theme.png) | ![Shortcuts overlay](screenshots/shortcuts.png) |

---

## 4. Workflow 3: Using Omakit from AI Agents & Scripts

Omakit's headless CLI runs cleanly over SSH, in CI, or inside coding agent tool calls without a Wayland/X11 display (`QT_QPA_PLATFORM=offscreen` is set automatically for non-GUI subcommands).

### Install the Bundled Agent Skill

```bash
omakit skill install
# Writes ~/.agents/skills/omakit/SKILL.md
```

### Headless Subcommands

All subcommands accept `--json`, write structured JSON to `stdout`, send diagnostics to `stderr`, and exit `0` on success or `1` on error.

#### 1. Audit the Live Machine (`scan`)

```bash
# Emit full Manifest Schema v1.1 JSON to stdout
omakit scan --json

# Export only portable customizations atomically to a file
omakit scan --json --portability portable --output /tmp/portable-manifest.json
```

#### 2. Compare a Manifest Against the Live Machine (`diff`)

Read-only, declarative reconciliation (never executes commands from the manifest):

```bash
omakit diff docs/demo-manifest.json --json --portability portable
```

Example JSON structure:

```json
{
  "source_host": "omarchy-workstation",
  "target_host": "fresh-laptop",
  "total_items": 16,
  "counts": {
    "installed": 4,
    "not_installed": 9,
    "differs": 2,
    "removed_from_stock": 1,
    "manual_only": 0
  },
  "stacks": [
    {
      "id": "stack:dev-terminal-kit",
      "name": "Ghostty & Dev Terminal Kit",
      "portability": "portable",
      "live_status": "differs",
      "installed_members": 2,
      "total_members": 6
    }
  ],
  "items": [
    {
      "id": "pkg:zen-browser-bin",
      "name": "zen-browser-bin",
      "category": "packages",
      "portability": "portable",
      "live_status": "not_installed",
      "live_detail": "Package not installed",
      "install_supported": true,
      "uninstall_supported": true
    }
  ]
}
```

#### 3. Dry-Run an Install or Uninstall Plan (`plan`)

Inspect exact resolved commands, elevation requirements, backup snapshots, warnings, and `pacman` cascade removals before deciding whether to apply:

```bash
# Plan recreating a composite stack from a manifest
omakit plan install stack:dev-terminal-kit --manifest docs/demo-manifest.json --json

# Plan uninstalling a package on the current box (includes cascade check)
omakit plan uninstall pkg:ghostty --json

# Plan disabling a service or restoring a removed stock package
omakit plan disable service:user/dotfiles-sync.timer --manifest docs/demo-manifest.json --json
omakit plan restore_stock pkg-removed:google-chrome --manifest docs/demo-manifest.json --json
```

Key fields in `omakit plan --json`:

- `automated` (`bool`) — `true` if at least one step can execute automatically
- `blocked_by_stock_base` (`bool`) — `true` if removal would cascade into protected stock Omarchy packages
- `cascade_removals` (`string[]`) — full package removal closure from `pacman -Rs --print`
- `elevated_step_count` / `destructive_step_count` / `manual_step_count` (`int`)
- `backup_paths` (`string[]`) — files/directories snapshotted automatically before destructive steps
- `warnings` (`string[]`) — user- and agent-facing safety cautions
- `steps[]` — ordered `argv` steps (`program`, `arguments`, `command_preview`, `requires_elevation`, `polkit_reason`, `is_destructive`, `is_pacman_transaction`, `manual`)

#### 4. Launch the GUI Pre-Filtered (`open`)

```bash
omakit open docs/demo-manifest.json
omakit open --search "ghostty" docs/demo-manifest.json
```

### Manifest Schema v1.1 Quick Reference

Omakit reads both **v1.0** (auto-synthesizing missing v1.1 fields on load) and **v1.1** manifests:

- `meta`: `schema_version` (`"1.1"`), `generator_version`, `generated_at`, `semantic_hash`, `machine` profile.
- `summary`: counts by `category` and `portability`.
- `composite_stacks[]`: `id`, `name`, `portability`, `summary`, `detect_paths[]`, `member_ids[]`, `reinstall_commands[]`, `uninstall_commands[]`, `warnings[]`.
- `items[]`:
  - Identity: `id`, `category`, `subcategory`, `name`, `description`, `portability`, `status`
  - Provenance: `source` (`type`, `repo`, `url`, `commit`, `version`, `stock`, `current`)
  - Actions: `reinstall` & `uninstall` (`supported`, `method`, `commands[]`, `tier1_commands[]`, `requires_elevation`, `notes`)
  - Declarative probe: `check_installed` (`type`, `target`, `expected` — `pacman_pkg`, `path_exists`, `omarchy_default`, `systemd_enabled`, `plugin_active`, `theme_installed`, `mise_tool`, `git_repo`, `manual`)
  - Safety & diffs: `paths[]`, `backup_paths[]`, `warnings[]`, `stack_ids[]`, `local_modifications[]`, `config_diff` (`stock_path`, `unified_diff`, `sha256`, `content`)
- **Secret redaction**: API keys, tokens, passwords, `Bearer` headers, and PEM private key blocks are always redacted (while preserving benign lines like `org.freedesktop.impl.portal.Secret=gnome-keyring`).
