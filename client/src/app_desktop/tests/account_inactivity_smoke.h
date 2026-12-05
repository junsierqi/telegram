#pragma once
#include "privacy/account_inactivity.h"
#include <QString>
#include <functional>
class QDialog;
namespace telegram_like::client::app_desktop {
struct AccountInactivitySmokeActions {
    QString output;
    std::function<QDialog*()> privacy, active;
    std::function<void()> close, search, invalidate, restoreOwner;
    std::function<void(bool)> useOther, setAvailable;
    std::function<::telegram_like::client::privacy::AccountInactivityResult()> read;
    std::function<::telegram_like::client::privacy::AccountInactivityResult(
        const ::telegram_like::client::privacy::AccountInactivitySnapshot&, int)>
        write;
    std::function<QString()> actor, composer;
    std::function<int()> messageCount;
};
void run_account_inactivity_smoke(const AccountInactivitySmokeActions&);
} // namespace telegram_like::client::app_desktop
