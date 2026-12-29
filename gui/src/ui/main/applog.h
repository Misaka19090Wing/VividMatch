#ifndef APPLOG_H
#define APPLOG_H

#include <QString>

// Optional application log. When enabled it appends timestamped lines to
// <application folder>/log/vividmatch.log; disabled by default. The directory is
// created only when logging is actually turned on or the user saves a
// comparison log there.
namespace applog {

bool initialize();
bool isEnabled();

// Returns false when the log directory or file cannot be opened; the caller can
// show the error and leave logging off.
bool setEnabled(bool enabled, QString* error = nullptr);

QString directory();
QString filePath();

void write(const QString& level, const QString& message);
void info(const QString& message);
void warning(const QString& message);
void error(const QString& message);

} // namespace applog

#endif // APPLOG_H
