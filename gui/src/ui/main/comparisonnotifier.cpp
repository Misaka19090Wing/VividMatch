#include "comparisonnotifier.h"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QIcon>
#include <QMenu>
#include <QPointer>
#include <QStyle>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QWidget>

namespace comparisonnotifier {
namespace {

QPointer<QWidget> g_window;
bool g_background = false;
QSystemTrayIcon* g_tray = nullptr;
QTimer* g_hideTimer = nullptr;

void restoreWindow()
{
    g_background = false;
    if (g_window != nullptr) {
        g_window->showNormal();
        g_window->raise();
        g_window->activateWindow();
    }
    if (g_tray != nullptr) {
        g_tray->hide();
    }
}

QSystemTrayIcon* ensureTray()
{
    if (g_tray != nullptr) {
        return g_tray;
    }
    if (!QSystemTrayIcon::isSystemTrayAvailable()) {
        return nullptr;
    }

    QIcon icon = QApplication::windowIcon();
    if (icon.isNull()) {
        icon = QApplication::style()->standardIcon(QStyle::SP_MessageBoxInformation);
    }
    g_tray = new QSystemTrayIcon(icon, QApplication::instance());
    g_tray->setToolTip(QStringLiteral("VividMatch"));

    QMenu* menu = g_window != nullptr ? new QMenu(g_window) : new QMenu();
    QAction* showAction = menu->addAction(
        QCoreApplication::translate("ComparisonNotifier", "Show VividMatch"));
    QAction* quitAction =
        menu->addAction(QCoreApplication::translate("ComparisonNotifier", "Quit"));
    QObject::connect(showAction, &QAction::triggered, g_tray,
                     []() { restoreWindow(); });
    QObject::connect(quitAction, &QAction::triggered, g_tray,
                     []() { QApplication::quit(); });
    g_tray->setContextMenu(menu);
    QObject::connect(g_tray, &QSystemTrayIcon::activated, g_tray,
                     [](QSystemTrayIcon::ActivationReason reason) {
                         if (reason == QSystemTrayIcon::Trigger
                             || reason == QSystemTrayIcon::DoubleClick) {
                             restoreWindow();
                         }
                     });

    g_hideTimer = new QTimer(QApplication::instance());
    g_hideTimer->setSingleShot(true);
    QObject::connect(g_hideTimer, &QTimer::timeout, g_tray, []() {
        if (!g_background && g_tray != nullptr) {
            g_tray->hide();
        }
    });
    return g_tray;
}

} // namespace

void setMainWindow(QWidget* window)
{
    g_window = window;
}

void minimizeToTray()
{
    if (g_window == nullptr) {
        return;
    }
    QSystemTrayIcon* tray = ensureTray();
    if (tray == nullptr) {
        g_window->showMinimized();
        return;
    }

    g_background = true;
    if (g_hideTimer != nullptr) {
        g_hideTimer->stop();
    }
    tray->show();
    g_window->hide();
}

void notify(const QString& title, const QString& message)
{
    if (!QSystemTrayIcon::supportsMessages()) {
        return;
    }
    QSystemTrayIcon* tray = ensureTray();
    if (tray == nullptr) {
        return;
    }

    if (!tray->isVisible()) {
        tray->show();
    }
    tray->showMessage(title, message, QSystemTrayIcon::Information, 6000);
    // Keep the icon while the message is on screen, then give the tray back.
    // A second notification restarts the timer; a minimized window keeps it.
    if (!g_background && g_hideTimer != nullptr) {
        g_hideTimer->start(9000);
    }
}

} // namespace comparisonnotifier
