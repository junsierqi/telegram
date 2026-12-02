#pragma once

#include <QString>
#include <functional>
#include <memory>
#include <string>

class QDialog;
class QWidget;

namespace telegram_like::client::backend {
class ChatBackend;
}

namespace telegram_like::client::app_desktop {
struct RealMediaWorkflow {
    std::shared_ptr<backend::ChatBackend> service;
    std::string actor;
    std::string peer;
    QString output_directory;
    std::function<QWidget*()> open_profile;
    std::function<void()> close_profile;
    std::function<QDialog*(const QString&)> open_music_sender;
    std::function<bool(bool)> send_voice_capture;
    std::function<bool()> uploads_idle;
};

void run_real_media_workflow(const RealMediaWorkflow& actions);
}
