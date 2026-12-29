#ifndef COMPARISONNOTIFIER_H
#define COMPARISONNOTIFIER_H

#include <QString>

class QWidget;

// Shows the "comparison finished" message through the desktop notification
// area, and gives long-running batch comparisons a way to continue in the
// background. On Windows this is the system tray balloon/toast; when the
// platform has no system tray the calls fall back or become no-ops instead of
// failing the comparison.
namespace comparisonnotifier {

void setMainWindow(QWidget* window);
void minimizeToTray();
void notify(const QString& title, const QString& message);

} // namespace comparisonnotifier

#endif // COMPARISONNOTIFIER_H
