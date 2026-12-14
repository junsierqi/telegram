#pragma once

#include <QString>
#include <functional>
#include <memory>

class QDialog;
class QWidget;

namespace telegram_like::client::backend {
class ChatBackend;
}

namespace telegram_like::client::app_desktop {

struct TemplateVoiceSmokeActions {
    QWidget* host = nullptr;
    QString evidence;
    std::shared_ptr<backend::ChatBackend> service;
    std::function<QDialog*(const QString&, const QString&)> open_template;
    std::function<void()> retire_context;
};

void verify_template_voice(const TemplateVoiceSmokeActions& actions);

} // namespace telegram_like::client::app_desktop
