#pragma once

#include <QString>
#include <functional>

class QWidget;

namespace telegram_like::client::app_desktop {
struct UserNamesUiSmokeActions {
    QWidget* main_window = nullptr;
    QWidget* archive_window = nullptr;
    QString evidence;
    std::function<void()> prepare;
    std::function<void()> restore;
    std::function<void()> request_rename;
    std::function<void()> add_alias;
    std::function<void()> remove_alias;
    std::function<bool(const QString&)> rendered;
    std::function<void(const QString&, const QString&)> verify_direct;
};
void verify_user_names_ui(const UserNamesUiSmokeActions& actions);

struct ProfileNamesUiSmokeActions {
    QWidget* main_window = nullptr;
    QString evidence;
    std::function<QWidget*()> open;
    std::function<void()> retire_context;
};
void verify_profile_names_ui(const ProfileNamesUiSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
