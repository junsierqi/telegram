#pragma once
#include <QString>
#include <functional>
#include <memory>
#include <string>

class QWidget;
namespace telegram_like::client::backend {
class ChatBackend;
}
namespace telegram_like::client::chat {
struct Message;
}
namespace telegram_like::client::app_desktop {
class DesktopChatStore;
enum class SummaryPreviewKind { Reply, Forward, ForwardWithoutCaption };
struct MediaSummarySmokeActions {
    QWidget* window = nullptr;
    std::function<void()> refresh, clearCompose;
    std::function<QWidget*(const chat::Message&)> notification;
    std::function<QString(const std::string&)> messagePreview, chatPreview;
    std::function<QString(const std::string&, SummaryPreviewKind)> composerPreview;
};
void run_media_summary_smoke(const std::shared_ptr<backend::ChatBackend>&, const DesktopChatStore&,
                             const MediaSummarySmokeActions&);
} // namespace telegram_like::client::app_desktop
