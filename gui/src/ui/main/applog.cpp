#include "applog.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QSettings>

namespace applog {
namespace {

QMutex g_mutex;
bool g_enabled = false;
QFile g_file;

QString logDirectory()
{
    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("log"));
}

QString logFilePath()
{
    return QDir(logDirectory()).filePath(QStringLiteral("vividmatch.log"));
}

bool openLog(QString* error)
{
    if (g_file.isOpen()) {
        return true;
    }
    if (!QDir().mkpath(logDirectory())) {
        if (error != nullptr) {
            *error = QStringLiteral("cannot create the log folder: %1").arg(logDirectory());
        }
        return false;
    }
    g_file.setFileName(logFilePath());
    if (!g_file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        if (error != nullptr) {
            *error = g_file.errorString();
        }
        return false;
    }
    return true;
}

void writeLine(const QString& level, const QString& message)
{
    if (!g_enabled) {
        return;
    }
    QMutexLocker locker(&g_mutex);
    if (!openLog(nullptr)) {
        return;
    }
    const QString line =
        QStringLiteral("[%1] [%2] %3\n")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")),
                 level, message);
    g_file.write(line.toUtf8());
    g_file.flush();
}

} // namespace

bool initialize()
{
    QMutexLocker locker(&g_mutex);
    g_enabled = false;
    if (!QSettings().value(QStringLiteral("logging/enabled"), false).toBool()) {
        return false;
    }
    if (!openLog(nullptr)) {
        return false;
    }
    g_enabled = true;
    locker.unlock();
    writeLine(QStringLiteral("INFO"), QStringLiteral("Application started"));
    return true;
}

bool isEnabled()
{
    QMutexLocker locker(&g_mutex);
    return g_enabled;
}

bool setEnabled(bool enabled, QString* error)
{
    QMutexLocker locker(&g_mutex);
    if (enabled == g_enabled) {
        QSettings().setValue(QStringLiteral("logging/enabled"), enabled);
        return true;
    }
    if (enabled) {
        if (!openLog(error)) {
            return false;
        }
        g_enabled = true;
        locker.unlock();
        writeLine(QStringLiteral("INFO"), QStringLiteral("Logging enabled"));
        QSettings().setValue(QStringLiteral("logging/enabled"), true);
        return true;
    }

    locker.unlock();
    writeLine(QStringLiteral("INFO"), QStringLiteral("Logging disabled"));
    locker.relock();
    g_enabled = false;
    g_file.close();
    QSettings().setValue(QStringLiteral("logging/enabled"), false);
    return true;
}

QString directory()
{
    return logDirectory();
}

QString filePath()
{
    return logFilePath();
}

void write(const QString& level, const QString& message)
{
    writeLine(level, message);
}

void info(const QString& message)
{
    writeLine(QStringLiteral("INFO"), message);
}

void warning(const QString& message)
{
    writeLine(QStringLiteral("WARN"), message);
}

void error(const QString& message)
{
    writeLine(QStringLiteral("ERROR"), message);
}

} // namespace applog
