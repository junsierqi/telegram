#pragma once

#include "app_desktop/join_requests_controller.h"

#include <QString>

#include <functional>

class QDialog;
class QWidget;

namespace telegram_like::client::app_desktop {

struct JoinRequestsSmokeActions {
    std::shared_ptr<backend::ChatBackend> provider;
    QWidget* window = nullptr;
    QString output;
    std::function<QDialog*(const std::string&)> open;
    std::function<void(const std::string&)> select;
    std::function<void()> back;
    std::function<void(bool)> cover;
    std::function<bool()> requests_active;
    std::function<bool(const std::string&, const std::string&)> has_member;
    std::function<NativeJoinRequestsController*()> controller;
    std::function<void()> replace_account;
    std::function<backend::ChatBackend*()> current_provider;
    std::function<bool()> canonical_account;
};

void verify_join_requests(const JoinRequestsSmokeActions& actions);

} // namespace telegram_like::client::app_desktop
