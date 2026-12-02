#include "app_desktop/calls/call_panel_window.h"

#include <QCloseEvent>

namespace telegram_like::client::app_desktop {

CallPanelWindow::CallPanelWindow(QWidget* parent, Qt::WindowFlags flags)
    : QMainWindow(parent, flags) {
}

void CallPanelWindow::closeEvent(QCloseEvent* event) {
    if (closing) {
        closing();
    }
    QMainWindow::closeEvent(event);
}

} // namespace telegram_like::client::app_desktop
