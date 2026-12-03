#include "app_desktop/tests/session_end_smoke.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QThread>
#include <QWidget>

#include <stdexcept>

namespace telegram_like::client::app_desktop {
void verify_cold_session_end(const SessionEndSmokeActions& actions) {
    if (!actions.host || actions.evidence.isEmpty() || !actions.cold || !actions.cold() || !actions.start_history ||
        !actions.start_history()) {
        throw std::runtime_error("The cold session fixture did not start without a modal host");
    }
    QFile ready(QDir(actions.evidence).filePath("session-end-ready"));
    if (!ready.open(QIODevice::WriteOnly) || ready.write("ready\n") != 6) {
        throw std::runtime_error("The owned session-end readiness marker could not be written");
    }
    ready.close();
    QElapsedTimer timer;
    timer.start();
    while ((!actions.signed_out() || !actions.history_idle()) && timer.elapsed() < 12000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(3);
    }
    if (!actions.signed_out() || !actions.history_idle()) {
        throw std::runtime_error("Device revocation did not clear the old account and pending history");
    }
    actions.host->grab().save(QDir(actions.evidence).filePath("session-ended-login.png"));
}
} // namespace telegram_like::client::app_desktop
