#pragma once

#include <QString>
#include <functional>
#include <memory>
#include <string>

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
}
