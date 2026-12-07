#pragma once

#include <QString>
#include <functional>

class QDialog;

namespace telegram_like::client::app_desktop {
struct ProfileStoriesSmokeActions {
    QString evidence;
    std::function<QDialog*()> open_profile;
};
void verify_profile_stories(const ProfileStoriesSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
