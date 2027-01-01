#pragma once

#include "backend/chat_backend.h"

#include <QString>
#include <functional>
#include <memory>

class QDialog;
class QWidget;

namespace telegram_like::client::app_desktop {

struct PhoneSignInSmokeActions {
    QWidget* host = nullptr;
    QString evidence;
    std::function<void()> connect_primary;
    std::function<QDialog*()> open_primary;
    std::function<QDialog*()> open_secondary;
    std::function<QDialog*()> active_dialog;
    std::function<std::string()> current_user;
    std::function<std::shared_ptr<backend::ChatBackend>()> client;
    std::function<void()> invalidate;
    std::function<QDialog*()> cover;
    std::function<void(bool)> set_locked;
    std::function<void()> restore_saved;
    std::function<bool(QWidget*)> native_phone_error;
};

void verify_phone_sign_in(const PhoneSignInSmokeActions& actions);

} // namespace telegram_like::client::app_desktop
