#pragma once

#include <QString>
#include <functional>

class QWidget;

namespace telegram_like::client::app_desktop {
struct LocalPasscodeWindowsSmokeActions {
    QWidget* main_window = nullptr;
    QWidget* archive_window = nullptr;
    QString evidence;
    std::function<void(const QString&)> enable;
    std::function<void()> lock;
    std::function<void()> prepare_search;
    std::function<void()> reopen_archive;
    std::function<bool()> all_locked;
    std::function<bool()> all_unlocked;
    std::function<bool()> root_owns_key;
    std::function<bool()> state_preserved;
    std::function<bool()> search_cancelled;
    std::function<void(bool)> set_dark;
};
void verify_local_passcode_windows(const LocalPasscodeWindowsSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
