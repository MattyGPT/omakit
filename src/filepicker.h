#pragma once

// Abstract file picker interface (pattern from Omacut, MIT, David Heinemeier Hansson).
// Allows unit and UI tests to inject a fake picker without touching D-Bus.

#include <QObject>
#include <QString>
#include <QStringList>

class FilePicker : public QObject {
    Q_OBJECT

public:
    explicit FilePicker(QObject *parent = nullptr) : QObject(parent) {}
    ~FilePicker() override = default;

    // Open a single existing file matching the given glob patterns (e.g. {"*.json"}).
    virtual void openFile(const QString &title, const QString &filterName, const QStringList &globs,
                          const QString &initialFolder = {}) = 0;

    // Choose a destination path to save a file.
    virtual void saveFile(const QString &title, const QString &suggestedName, const QString &filterName,
                          const QStringList &globs, const QString &initialFolder = {}) = 0;

signals:
    void fileOpened(const QString &path);
    void fileSaved(const QString &path);
    void cancelled();
    void failed(const QString &error);
};
