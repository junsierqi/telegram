#pragma once

#include <QString>
#include <functional>

class QDialog;
class QWidget;

namespace telegram_like::client::app_desktop {
struct ProfileStoriesSmokeActions {
    QString evidence;
    std::function<QDialog*()> open_profile;
    QWidget* host = nullptr;
    std::function<QDialog*()> active;
    std::function<QDialog*()> cover;
    std::function<void()> switch_account;
};
void verify_profile_stories(const ProfileStoriesSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
