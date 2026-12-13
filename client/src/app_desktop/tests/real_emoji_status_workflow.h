#pragma once

#include <QString>
#include <functional>
#include <memory>

class QDialog;
class QWidget;

namespace telegram_like::client::backend { class ChatBackend; }
namespace telegram_like::client::app_desktop {

struct RealEmojiStatusWorkflow {
    std::shared_ptr<backend::ChatBackend> service;
    QString output_directory;
    unsigned short port = 0;
    QWidget* host = nullptr;
    std::function<QDialog*()> open;
    std::function<QWidget*()> open_drawer;
    std::function<void()> close_drawer, show_peer;
    std::function<void(QDialog*)> select_two_hours;
    std::function<void()> retire_primary_scope;
};

void run_real_emoji_status_workflow(const RealEmojiStatusWorkflow& actions);

} // namespace telegram_like::client::app_desktop
