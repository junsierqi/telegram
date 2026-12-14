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

struct TemplateVideoNoteSmokeActions {
    QWidget* host = nullptr;
    QString evidence;
    std::shared_ptr<backend::ChatBackend> service;
    std::function<QDialog*(const QString&, const QString&)> open_template;
    std::function<void()> retire_context;
    std::function<bool(QString)> media_command;
};

void verify_template_video_note(const TemplateVideoNoteSmokeActions& actions);

} // namespace telegram_like::client::app_desktop
