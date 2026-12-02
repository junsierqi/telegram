#include "app_desktop/tests/call_membership_smoke.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QLabel>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <QWidget>

#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {

void verify_native_call_membership(QWidget* window) {
    const QPointer guard(window);
    const auto* timer = window ? window->findChild<QTimer*>("callLeaseTimer") : nullptr;
    if (!timer || !timer->isActive() || timer->interval() < 1000 || timer->interval() > 10000) {
        throw std::runtime_error("The accepted call did not start its negotiated control heartbeat");
    }
    QElapsedTimer elapsed;
    elapsed.start();
    window->hide();
    while (guard && guard->property("callLeaseRenewals").toInt() == 0 && elapsed.elapsed() < 15000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    if (guard) {
        guard->show();
    }
    const auto* status = guard ? guard->findChild<QLabel*>("callStateLabel") : nullptr;
    if (!guard || !guard->isVisible() || guard->property("callLeaseRenewals").toInt() == 0
            || !status || status->text() != "Connected") {
        throw std::runtime_error("The real heartbeat failed to retain the connected call and its panel status");
    }
    std::cout << "[ok ] Calls renewed exact-session membership without interrupting connected media\n";
}

} // namespace telegram_like::client::app_desktop
