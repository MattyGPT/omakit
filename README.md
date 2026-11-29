# Omakit

![Omakit dark mode showing an imported Omarchy customization manifest](docs/screenshots/hero-dark.png)

**Omakit** is a native C++/Qt Quick desktop app and headless CLI for **Omarchy Linux** that lets you inspect everything customized on your machine compared to stock `/usr/share/omarchy/`, safely **uninstall or revert** changes back to stock with automatic backups, and **recreate** your setup from upstream sources on a fresh or second machine.

## Highlights

- **Audit & Safely Revert (`This Box`)** — Scans packages, defaults, shell plugins, themes, hooks, Hyprland/terminal config diffs, systemd units, web apps, local binaries, composite stacks, and local AI models against stock Omarchy. Preview exact revert commands, unified diffs, and dependency cascades before changing anything.
- **Recreate & Guided Walkthrough (`Imported Manifest`)** — Open a manifest from another machine (`Ctrl+O` or `omakit open manifest.json`), reconcile every item live (`Missing`, `Installed`, `Differs`, `Removed`, `Manual`), default to `Portable` items, and step through stacks and items one by one (`W`) or batch-queue them (`Space`).
- **Safety Guardrails First** — Batched `pkexec` package transactions with native `omarchy.polkit` reason prompts, unprivileged `pacman -Rns --print` cascade protection blocking accidental removal of stock base packages, automatic snapshots under `~/.local/state/omakit/backups/` with one-click restore, active bar/theme revert guards, and strict manual-only protection for `/etc/fstab` and custom `/etc/*` files.
- **Native Omarchy Desktop & Agent CLI** — Follows your Omarchy theme (dark & light), Hyprland rounding, text size, and language (including RTL) live; opens native `xdg-desktop-portal` file dialogs; ships a zero-display `--json` CLI and bundled agent skill (`omakit skill install`).

> **New to Omakit?** Read the step-by-step **[Human & Agent Tutorial (`docs/TUTORIAL.md`)](docs/TUTORIAL.md)** for illustrated workflows covering reverting changes, recreating a machine from a manifest, and scripting/agent automation — or try it risk-free with [`docs/demo-manifest.json`](docs/demo-manifest.json).

### Light Theme & Guided Walkthrough

| Live Light Theme (`catppuccin-latte`) | Guided Walkthrough (`W`) |
|---|---|
| ![Omakit light theme](docs/screenshots/light-theme.png) | ![Omakit Guided Walkthrough](docs/screenshots/walkthrough.png) |

## Quick Start

### Dependencies (Included on Stock Omarchy)

`cmake`, `gcc`/`make`, `qt6-base`, `qt6-declarative`, `qt6-svg`, `qt6-wayland`, `xdg-desktop-portal`, `hicolor-icon-theme`.

### Build, Test & Install Locally

```bash
git clone https://github.com/MattyGPT/omakit.git
cd omakit

./bin/build
./bin/test -V

# Install into ~/.local so Omakit appears in the Omarchy app launcher (Super + Space)
cmake --install build --prefix ~/.local
update-desktop-database ~/.local/share/applications 2>/dev/null || true
```

Try the interactive demo without touching your system:

```bash
omakit open docs/demo-manifest.json
```

## Keyboard Shortcuts

| Keys | Action |
|---|---|
| `j` / `Down`, `k` / `Up` | Next / previous item or stack |
| `g` / `Home`, `G` / `End` | Jump to top / bottom of list |
| `Space` | Toggle queue checkbox (Manage) or queue & advance (Walkthrough) |
| `Enter` / `Return` | Run or confirm focused item action |
| `/` or `Ctrl+F` | Search names, paths, commands, URLs, and stack members |
| `1` / `2` / `3`, `0` | Toggle `Portable` / `Personal` / `Machine-specific`; `0` resets filters |
| `T` | Switch between **Composite Stacks** and **All Items** |
| `C` | Open category filter picker |
| `W` | Toggle **Guided Walkthrough** mode |
| `S` / `I` / `B` (`Backspace`) | Walkthrough: skip / inspect diff & paths / previous step |
| `U` | Switch command preview to **Uninstall / Revert** |
| `E` | Expand or collapse the **Execution Queue** drawer |
| `Ctrl+Enter` | Execute queued actions |
| `Ctrl+O` / `Ctrl+E` | Open manifest / export manifest |
| `Ctrl+R` / `Ctrl+L` | Re-scan live system / return to **This Box** audit |
| `?` / `F1` | Show or hide the keyboard shortcuts overlay |
| `Escape` | Close popup/dialog, clear search, exit walkthrough, or collapse queue |
| `Q` / `Ctrl+Q` | Quit (prompts if jobs are running or queued) |

## Headless CLI (Scripts & AI Agents)

All inspection and planning subcommands run headlessly without a display (`--json` supported, exit `0` on success, `1` with diagnostics on `stderr`):

```bash
omakit [open] [--search <query>] [manifest.json]
omakit scan [--json] [--output <file>] [--portability portable|machine-specific|personal|all]
omakit diff <manifest.json> [--json] [--portability ...] [--category <cat>]
omakit plan <install|uninstall|disable|restore_stock> <id...> [--manifest <file>] [--json]
omakit skill install
```

See **[`docs/TUTORIAL.md`](docs/TUTORIAL.md)** for full JSON schemas, workflows, and agent integration details.

## License

MIT — see [LICENSE](LICENSE). Starter files and Omarchy desktop patterns carry attribution to the Omarchy app templates (David Heinemeier Hansson).
