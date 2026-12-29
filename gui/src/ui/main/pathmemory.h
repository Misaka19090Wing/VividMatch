#ifndef PATHMEMORY_H
#define PATHMEMORY_H

#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>
#include <QString>

// Remembers the last path chosen for each file/folder button. The path is
// checked before it is reused, so deleting a remembered folder or file simply
// falls back to the platform's default Pictures/Movies/home directory.
namespace pathmemory {

inline QString defaultDirectory(QStandardPaths::StandardLocation location)
{
    const QString preferred = QStandardPaths::writableLocation(location);
    if (QFileInfo(preferred).isDir()) {
        return preferred;
    }
    const QString home = QDir::homePath();
    return QFileInfo(home).isDir() ? home : QString();
}

inline QString imagesDirectory()
{
    return defaultDirectory(QStandardPaths::PicturesLocation);
}

inline QString videosDirectory()
{
    return defaultDirectory(QStandardPaths::MoviesLocation);
}

inline QString startFolder(const QString& key, const QString& preferredDefault)
{
    const QString remembered =
        QSettings().value(QStringLiteral("paths/") + key).toString();
    if (!remembered.isEmpty() && QFileInfo(remembered).isDir()) {
        return QFileInfo(remembered).absoluteFilePath();
    }
    return preferredDefault;
}

inline QString startFile(const QString& key, const QString& preferredDefault)
{
    const QString remembered =
        QSettings().value(QStringLiteral("paths/") + key).toString();
    if (!remembered.isEmpty()) {
        const QFileInfo info(remembered);
        if (info.exists()) {
            return info.isDir() ? info.absoluteFilePath() : info.absolutePath();
        }
    }
    return preferredDefault;
}

inline void remember(const QString& key, const QString& selectedPath)
{
    if (!selectedPath.isEmpty()) {
        QSettings().setValue(QStringLiteral("paths/") + key, selectedPath);
    }
}

} // namespace pathmemory

#endif // PATHMEMORY_H
