#pragma once

#include "exports/export_options.h"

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
    std::string author_id;
};

struct ChatExportResult {
    QString directory;
    QString error;
};

ChatExportResult export_chat_history(backend::ChatBackend& service,
    const std::string& conversation_id, const ChatExportOptions& options,
    const std::atomic_bool& cancelled);

ChatExportResult export_account_archive(backend::ChatBackend& service, const std::string& user_id,
    const exports::ExportOptions& options, const QString& destination, const std::atomic_bool& cancelled);

} // namespace telegram_like::client::app_desktop
