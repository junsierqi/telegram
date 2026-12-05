#pragma once
#include <functional>
#include <memory>
namespace telegram_like::client::backend {
class ChatBackend;
}
namespace telegram_like::client::app_desktop {
class NativeEmojiPanel;
class DesktopChatStore;
class BubbleListView;
void run_native_sticker_catalog_smoke(const std::shared_ptr<backend::ChatBackend>&, const DesktopChatStore&,
                                      BubbleListView*, std::function<NativeEmojiPanel*()>,
                                      std::function<void()> refresh);
} // namespace telegram_like::client::app_desktop
