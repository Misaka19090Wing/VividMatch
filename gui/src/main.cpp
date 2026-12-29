#include <QApplication>
#include <QDir>
#include <QSettings>

#include "audio_fingerprint.hpp"
#include "ui/main/applog.h"
#include "ui/main/languagemanager.h"
#include "ui/main/mainwin.h"

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("VividMatch"));
    app.setApplicationName(QStringLiteral("VividMatchGui"));
    app.setStyle(QStringLiteral("Fusion"));

    // Keep every file the application creates inside its own folder: settings
    // in config/, logs in log/, and temporary audio in temp/. QSettings would
    // otherwise use the registry or the user's profile config directory.
    const QString appDir = QCoreApplication::applicationDirPath();
    // One-time migration of settings written by older versions to the old
    // native store (the Windows registry, or the profile config directory).
    QSettings legacy(QSettings::NativeFormat, QSettings::UserScope,
                     QStringLiteral("VividMatch"), QStringLiteral("VividMatchGui"));
    const QStringList legacyKeys = legacy.allKeys();
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       QDir(appDir).filePath(QStringLiteral("config")));
    QSettings portable;
    if (!legacyKeys.isEmpty() && portable.allKeys().isEmpty()) {
        for (const QString& key : legacyKeys) {
            portable.setValue(key, legacy.value(key));
        }
        portable.sync();
    }
    const QString tempDir = QDir(appDir).filePath(QStringLiteral("temp"));
    QDir().mkpath(tempDir);
    vividmatch::setTemporaryDirectory(tempDir.toStdString());

    applog::initialize();
    QObject::connect(&app, &QCoreApplication::aboutToQuit,
                     []() { applog::info(QStringLiteral("Application exiting")); });

    // The translation has to be installed before the window is built, so the
    // first paint is already in the right language rather than switching after a
    // visible flash of the other one.
    LanguageManager languages;
    languages.initialise(&app);

    MainWin window;
    window.show();
    return app.exec();
}
