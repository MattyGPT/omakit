// Native xdg-desktop-portal FileChooser over D-Bus (pattern from Omacut, MIT,
// David Heinemeier Hansson). Never falls back to QFileDialog so the desktop's
// Qt platform theme stays intact.
#include "portalfilepicker.h"

#include <QCoreApplication>
#include <QDBusArgument>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QFileInfo>
#include <QUrl>

namespace {

constexpr auto kPortalService = "org.freedesktop.portal.Desktop";
constexpr auto kPortalPath = "/org/freedesktop/portal/desktop";
constexpr auto kFileChooserIface = "org.freedesktop.portal.FileChooser";
constexpr auto kRequestIface = "org.freedesktop.portal.Request";

// Portal filter wire format: a(sa(us)) where u == 0 means glob pattern.
struct PortalFilterPattern {
    quint32 type = 0;
    QString pattern;
};

struct PortalFilter {
    QString name;
    QList<PortalFilterPattern> patterns;
};

QDBusArgument &operator<<(QDBusArgument &arg, const PortalFilterPattern &p) {
    arg.beginStructure();
    arg << p.type << p.pattern;
    arg.endStructure();
    return arg;
}

const QDBusArgument &operator>>(const QDBusArgument &arg, PortalFilterPattern &p) {
    arg.beginStructure();
    arg >> p.type >> p.pattern;
    arg.endStructure();
    return arg;
}

QDBusArgument &operator<<(QDBusArgument &arg, const PortalFilter &f) {
    arg.beginStructure();
    arg << f.name << f.patterns;
    arg.endStructure();
    return arg;
}

const QDBusArgument &operator>>(const QDBusArgument &arg, PortalFilter &f) {
    arg.beginStructure();
    arg >> f.name >> f.patterns;
    arg.endStructure();
    return arg;
}

void registerPortalTypes() {
    static const bool registered = [] {
        qDBusRegisterMetaType<PortalFilterPattern>();
        qDBusRegisterMetaType<QList<PortalFilterPattern>>();
        qDBusRegisterMetaType<PortalFilter>();
        qDBusRegisterMetaType<QList<PortalFilter>>();
        return true;
    }();
    Q_UNUSED(registered);
}

QString sanitizeSender(QString sender) {
    if (sender.startsWith(':'))
        sender.remove(0, 1);
    sender.replace('.', '_');
    return sender;
}

} // namespace

Q_DECLARE_METATYPE(PortalFilterPattern)
Q_DECLARE_METATYPE(QList<PortalFilterPattern>)
Q_DECLARE_METATYPE(PortalFilter)
Q_DECLARE_METATYPE(QList<PortalFilter>)

PortalFilePicker::PortalFilePicker(QObject *parent, const QDBusConnection &bus)
    : FilePicker(parent), m_bus(bus), m_watcher(kPortalService, bus, QDBusServiceWatcher::WatchForOwnerChange) {
    registerPortalTypes();
    connect(&m_watcher, &QDBusServiceWatcher::serviceOwnerChanged, this, &PortalFilePicker::onServiceOwnerChanged);

    // Guard against a portal that accepts the call on D-Bus without replying.
    m_callTimeout.setSingleShot(true);
    m_callTimeout.setInterval(10000);
    connect(&m_callTimeout, &QTimer::timeout, this, [this] {
        if (!m_callWatcher)
            return;
        finishPending();
        emit failed(tr("File chooser did not respond."));
    });
}

PortalFilePicker::~PortalFilePicker() {
    closeRemoteRequest();
    finishPending();
}

void PortalFilePicker::openFile(const QString &title, const QString &filterName, const QStringList &globs,
                                const QString &initialFolder) {
    startRequest(Mode::Open, "OpenFile", title, {}, filterName, globs, initialFolder);
}

void PortalFilePicker::saveFile(const QString &title, const QString &suggestedName, const QString &filterName,
                                const QStringList &globs, const QString &initialFolder) {
    QVariantMap extra;
    if (!suggestedName.isEmpty())
        extra.insert("current_name", suggestedName);
    startRequest(Mode::Save, "SaveFile", title, extra, filterName, globs, initialFolder);
}

void PortalFilePicker::startRequest(Mode mode, const QString &method, const QString &title,
                                    const QVariantMap &extraOptions, const QString &filterName,
                                    const QStringList &globs, const QString &initialFolder) {
    if (m_pending) {
        emit failed(tr("Another file dialog is already open."));
        return;
    }
    if (!m_bus.isConnected()) {
        emit failed(tr("Cannot reach the desktop session bus for the file chooser."));
        return;
    }

    const QString token = QString("omakit_%1_%2").arg(QCoreApplication::applicationPid()).arg(++m_counter);
    const QString predictedPath =
        QString("/org/freedesktop/portal/desktop/request/%1/%2").arg(sanitizeSender(m_bus.baseService()), token);

    QVariantMap options = extraOptions;
    options.insert("handle_token", token);
    options.insert("modal", true);

    if (!globs.isEmpty()) {
        PortalFilter primary;
        primary.name = filterName.isEmpty() ? tr("Files") : filterName;
        for (const QString &glob : globs)
            primary.patterns.append(PortalFilterPattern{0u, glob});

        PortalFilter allFiles;
        allFiles.name = tr("All files");
        allFiles.patterns.append(PortalFilterPattern{0u, "*"});

        options.insert("filters", QVariant::fromValue(QList<PortalFilter>{primary, allFiles}));
    }

    if (!initialFolder.isEmpty() && QFileInfo::exists(initialFolder)) {
        // Portal expects a null-terminated byte array for filesystem paths.
        QByteArray folderBytes = QFile::encodeName(QDir::cleanPath(initialFolder));
        folderBytes.append('\0');
        options.insert("current_folder", folderBytes);
    }

    m_pending = true;
    m_mode = mode;
    m_requestPath = predictedPath;

    // Subscribe before invoking the portal so a fast response is never missed.
    m_bus.connect(kPortalService, m_requestPath, kRequestIface, "Response", this,
                  SLOT(onPortalResponse(uint, QVariantMap)));

    QDBusMessage call = QDBusMessage::createMethodCall(kPortalService, kPortalPath, kFileChooserIface, method);
    call << QString() << title << options;

    QDBusPendingCall pending = m_bus.asyncCall(call);
    m_callWatcher = new QDBusPendingCallWatcher(pending, this);
    m_callTimeout.start();

    connect(m_callWatcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *watcher) {
        m_callTimeout.stop();
        if (watcher != m_callWatcher) {
            watcher->deleteLater();
            return;
        }
        m_callWatcher = nullptr;
        QDBusPendingReply<QDBusObjectPath> reply = *watcher;
        watcher->deleteLater();

        if (!m_pending)
            return;

        if (reply.isError()) {
            const QString msg = reply.error().message();
            finishPending();
            emit failed(msg.isEmpty() ? tr("Desktop file chooser portal is unavailable.") : msg);
            return;
        }

        // Rebind if the portal returned a handle different from the predicted path.
        const QString actualPath = reply.value().path();
        if (!actualPath.isEmpty() && actualPath != m_requestPath) {
            m_bus.disconnect(kPortalService, m_requestPath, kRequestIface, "Response", this,
                             SLOT(onPortalResponse(uint, QVariantMap)));
            m_requestPath = actualPath;
            m_bus.connect(kPortalService, m_requestPath, kRequestIface, "Response", this,
                          SLOT(onPortalResponse(uint, QVariantMap)));
        }
    });
}

void PortalFilePicker::onPortalResponse(uint response, const QVariantMap &results) {
    if (!m_pending)
        return;

    const Mode completedMode = m_mode;
    finishPending();

    if (response == 1) {
        emit cancelled();
        return;
    }
    if (response != 0) {
        emit failed(tr("File chooser returned an error."));
        return;
    }

    const QStringList uris = results.value("uris").toStringList();
    if (uris.isEmpty()) {
        emit cancelled();
        return;
    }

    const QUrl url(uris.constFirst());
    const QString localPath = url.isLocalFile() ? url.toLocalFile() : uris.constFirst();
    if (completedMode == Mode::Open)
        emit fileOpened(localPath);
    else if (completedMode == Mode::Save)
        emit fileSaved(localPath);
}

void PortalFilePicker::onServiceOwnerChanged(const QString &, const QString &oldOwner, const QString &newOwner) {
    if (!m_pending || oldOwner == newOwner)
        return;
    finishPending();
    emit failed(tr("Desktop file chooser portal restarted before finishing."));
}

void PortalFilePicker::closeRemoteRequest() {
    if (!m_pending || m_requestPath.isEmpty() || !m_bus.isConnected())
        return;
    QDBusMessage closeCall = QDBusMessage::createMethodCall(kPortalService, m_requestPath, kRequestIface, "Close");
    m_bus.asyncCall(closeCall);
}

void PortalFilePicker::finishPending() {
    m_callTimeout.stop();
    if (m_callWatcher) {
        m_callWatcher->disconnect(this);
        m_callWatcher->deleteLater();
        m_callWatcher = nullptr;
    }
    if (!m_requestPath.isEmpty()) {
        m_bus.disconnect(kPortalService, m_requestPath, kRequestIface, "Response", this,
                         SLOT(onPortalResponse(uint, QVariantMap)));
        m_requestPath.clear();
    }
    m_pending = false;
    m_mode = Mode::None;
}
