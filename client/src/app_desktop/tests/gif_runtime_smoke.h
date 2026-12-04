#pragma once

#include <QJsonObject>
#include <QString>
#include <functional>
#include <memory>
#include <string>

namespace telegram_like::client::backend {
class ChatBackend;
}
namespace telegram_like::client::app_desktop {
class NativeEmojiPanel;
struct GifRuntimeSmokeActions {
    std::shared_ptr<backend::ChatBackend> provider;
    QString evidence;
    std::function<void()> prepare;
    std::function<NativeEmojiPanel*()> open_selector;
    std::function<std::shared_ptr<backend::ChatBackend>()> second_device;
    std::function<bool(const std::string&)> animation_sent;
    std::function<QJsonObject()> context;
};
void verify_gif_runtime(const GifRuntimeSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
