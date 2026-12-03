#pragma once

#include <QString>

#include <functional>

class QWidget;

namespace telegram_like::client::app_desktop {
struct SessionEndSmokeActions {
    QWidget* host = nullptr;
    QString evidence;
    std::function<bool()> cold;
    std::function<bool()> start_history;
    std::function<bool()> signed_out;
    std::function<bool()> history_idle;
};

void verify_cold_session_end(const SessionEndSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
