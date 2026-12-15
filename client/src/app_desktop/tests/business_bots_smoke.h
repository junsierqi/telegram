#pragma once

#include <QString>
#include <functional>

class QDialog;
class QWidget;

namespace telegram_like::client::app_desktop {

struct BusinessBotsSmokeActions {
    QWidget* host = nullptr;
    QString evidence;
    std::function<QDialog*()> open_page;
    std::function<void()> retire_context;
};

void verify_business_bots(const BusinessBotsSmokeActions& actions);

} // namespace telegram_like::client::app_desktop
