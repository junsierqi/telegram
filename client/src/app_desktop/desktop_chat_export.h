#pragma once

#include <QDateTime>
#include <QString>

#include <atomic>
#include <string>

namespace telegram_like::client::backend {
class ChatBackend;
}

namespace telegram_like::client::app_desktop {

struct ChatExportOptions {
    QString destination;
    QString title;
    QDateTime from;
    QDateTime till;
    bool html = true;
    bool json = false;
    int media_mask = 0;
    qint64 max_attachment_size = 0;
};

struct ChatExportResult {
    QString directory;
    QString error;
};

ChatExportResult export_chat_history(backend::ChatBackend& service,
    const std::string& conversation_id, const ChatExportOptions& options,
    const std::atomic_bool& cancelled);

} // namespace telegram_like::client::app_desktop
