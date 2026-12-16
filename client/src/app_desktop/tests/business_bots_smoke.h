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
    std::function<void(bool)> select_chat;
    std::function<QWidget*()> open_name;
    std::function<QWidget*()> open_bio;
    std::function<QWidget*()> open_self;
    std::function<QWidget*()> open_peer;
    std::function<QWidget*()> open_privacy;
    std::function<QWidget*()> open_username;
};

void verify_business_bots(const BusinessBotsSmokeActions& actions);

} // namespace telegram_like::client::app_desktop
