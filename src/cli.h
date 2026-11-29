#pragma once

// Headless CLI entry point for agents, scripts, and internal yay->pkexec shim
// (pattern from Hype's src/cli.cpp). Decides GUI vs offscreen before
// QGuiApplication constructs so commands work without a display.

#include "types.h"

#include <QString>

namespace omakit {

struct CliResult {
    bool launchGui = false;
    QString initialManifestPath;
    QString initialSearch;
    int exitCode = 0;
};

// Returns true when argv asks for a GUI window (`omakit`, `omakit open [...]`,
// or `omakit <file.json>`). Returns false for headless commands (`scan`, `diff`,
// `plan`, `skill`, `--pkexec-pacman`, `--help`, `--version`), allowing main()
// to set QT_QPA_PLATFORM=offscreen before constructing QGuiApplication.
bool cliNeedsDisplay(int argc, char *argv[]);

// Executes headless subcommands (printing JSON or human-readable output to
// stdout and errors to stderr) or returns launchGui=true for GUI invocations.
CliResult runCli(int argc, char *argv[], const SystemPaths &paths = SystemPaths::systemDefaults());

} // namespace omakit
