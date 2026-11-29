#pragma once

// Native xdg-desktop-portal FileChooser implementation over D-Bus
// (pattern from Omacut, MIT, David Heinemeier Hansson).
// Survives a portal service that stops answering or restarts mid-dialog.

#include "filepicker.h"

#include <QDBusConnection>
#include <QDBusServiceWatcher>
#include <QPointer>
#include <QTimer>

class QDBusPendingCallWatcher;

class PortalFilePicker : public FilePicker {
    Q_OBJECT

public:
    explicit PortalFilePicker(QObject *parent = nullptr,
                              const QDBusConnection &bus = QDBusConnection::sessionBus());
    ~PortalFilePicker() override;

    void openFile(const QString &title, const QString &filterName, const QStringList &globs,
                  const QString &initialFolder = {}) override;
    void saveFile(const QString &title, const QString &suggestedName, const QString &filterName,
                  const QStringList &globs, const QString &initialFolder = {}) override;

    bool isPending() const { return m_pending; }

private slots:
    void onPortalResponse(uint response, const QVariantMap &results);
    void onServiceOwnerChanged(const QString &service, const QString &oldOwner, const QString &newOwner);

private:
    enum class Mode { None, Open, Save };

    void startRequest(Mode mode, const QString &method, const QString &title, const QVariantMap &extraOptions,
                      const QString &filterName, const QStringList &globs, const QString &initialFolder);
    void finishPending();
    void closeRemoteRequest();

    QDBusConnection m_bus;
    QDBusServiceWatcher m_watcher;
    QPointer<QDBusPendingCallWatcher> m_callWatcher;
    QTimer m_callTimeout;
    bool m_pending = false;
    Mode m_mode = Mode::None;
    QString m_requestPath;
    quint64 m_counter = 0;
};
