#pragma once

#include <QString>
#include <QImage>
#include <functional>
#include <memory>
#include <string>

class QDialog;
class QWidget;

namespace telegram_like::client::backend {
class ChatBackend;
}

namespace telegram_like::client::app_desktop {
class NativeEmojiPanel;

struct RealStickerWorkflow {
    std::shared_ptr<backend::ChatBackend> service;
    std::string actor, host, username, password, two_factor_code, peer;
    unsigned short port = 0;
    QString output_directory;
    std::function<NativeEmojiPanel*()> open_selector;
    std::function<bool()> uploads_idle;
    std::function<std::string()> uploaded_attachment;
};

void run_real_sticker_workflow(const RealStickerWorkflow& actions);

struct RealTemplateStickerWorkflow {
    std::shared_ptr<backend::ChatBackend> service;
    std::string actor;
    QString output_directory;
    std::function<QDialog*()> open_replies;
    std::function<void(const QString&)> name_shortcut;
    std::function<void(const QString&, const QString&)> send_saved;
    std::function<void()> close_dialogs;
    std::function<QWidget*()> photo_viewer;
    std::function<QImage()> viewer_image;
    std::function<QString()> viewer_message;
    std::function<int()> viewer_rotation;
};

void run_real_template_sticker_workflow(const RealTemplateStickerWorkflow& actions);

struct RealAutomaticStickerWorkflow {
    std::shared_ptr<backend::ChatBackend> service;
    std::shared_ptr<backend::ChatBackend> customer;
    std::string actor;
    std::string original_conversation;
    QString output_directory;
    std::function<QDialog*()> open_rule;
    std::function<void(const std::string&)> show_conversation;
    std::function<bool()> save_finished;
};

void run_real_automatic_sticker_workflow(const RealAutomaticStickerWorkflow& actions);
}
