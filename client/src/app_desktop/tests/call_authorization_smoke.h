#pragma once

#include "backend/chat_backend.h"

#include <QString>
#include <functional>

class QDialog;
class QWidget;

namespace telegram_like::client::app_desktop {

struct CallAuthorizationSmokeActions {
    QString output;
    std::shared_ptr<backend::ChatBackend> provider, caller, mirror;
    std::function<void()> notifications, media, cover, close, invalidate, restore;
    std::function<QDialog*()> active;
    std::function<QWidget*()> call_window;
};

void verify_call_authorization(const CallAuthorizationSmokeActions& actions);

} // namespace telegram_like::client::app_desktop
