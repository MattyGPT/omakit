#pragma once

// SystemScanner: self-contained native Omarchy customization auditor.
// Runs off the GUI thread (QThread) against /usr/share/omarchy stock baselines,
// pacman, systemctl, git, mise, and Omarchy user configs — works identically
// on a fresh Omarchy install where ~/.local/bin/omarchy-system-report is absent.

#include "types.h"

#include <QObject>
#include <QPointer>
#include <QThread>

namespace omakit {

class SystemScanner : public QObject {
    Q_OBJECT

public:
    explicit SystemScanner(const SystemPaths &paths = SystemPaths::systemDefaults(), QObject *parent = nullptr);
    ~SystemScanner() override;

    bool isScanning() const { return m_scanning; }
    const SystemPaths &paths() const { return m_paths; }

    // Synchronous scan intended for worker threads and headless CLI commands.
    static ScanSnapshot scanNow(const SystemPaths &paths);

    // Asynchronous scan on a background QThread; emits scanFinished / scanFailed.
    void startScan();

    // Optionally runs ~/.local/bin/omarchy-system-report --if-changed --quiet
    // asynchronously when that script exists, keeping external report/changelog synced.
    void triggerExternalReportRefresh();

signals:
    void scanStarted();
    void scanFinished(const omakit::ScanSnapshot &snapshot);
    void scanFailed(const QString &error);

private:
    SystemPaths m_paths;
    bool m_scanning = false;
    bool m_scanAgain = false;
    QPointer<QThread> m_worker;
};

} // namespace omakit

Q_DECLARE_METATYPE(omakit::ScanSnapshot)
