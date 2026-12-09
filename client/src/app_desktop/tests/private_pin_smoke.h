#pragma once

#include "backend/chat_backend.h"

#include <QString>
#include <functional>

class QDialog;
class QWidget;

namespace telegram_like::client::app_desktop {

struct PrivatePinSmokeActions {
    QWidget* host = nullptr;
    QString output;
    std::shared_ptr<backend::ChatBackend> provider, peer, mirror;
    std::function<QDialog*(bool, const std::string&)> open;
    std::function<void()> refresh, cover, close, invalidate, restore;
    std::function<bool(const std::string&)> local_pinned;
    std::function<bool()> bar_visible;
    std::function<QString()> draft;
    std::function<void(const QString&)> set_draft;
};

void verify_private_pin(const PrivatePinSmokeActions& actions);

} // namespace telegram_like::client::app_desktop
