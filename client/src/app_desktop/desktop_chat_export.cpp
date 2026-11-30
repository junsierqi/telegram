#include "app_desktop/desktop_chat_export.h"

#include "backend/chat_backend.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QUuid>

#include <algorithm>
#include <set>

namespace telegram_like::client::app_desktop {
namespace {

// Index order matches the export settings. Only known media formats get a
// browser-recognized suffix. Arbitrary files are saved as opaque downloads.
std::pair<int, QString> attachment_type(const backend::SyncedMessage& message) {
    const auto mime = QString::fromStdString(message.mime_type).toLower();
    const auto name = QString::fromStdString(message.filename).toLower();
    if (mime == "application/x-tgsticker" || (mime == "image/webp" && name.startsWith("sticker.")))
        return {4, mime == "image/webp" ? ".webp" : ".bin"};
    if (mime == "image/gif") return {5, ".gif"};
    if (mime == "image/jpeg") return {0, ".jpg"};
    if (mime == "image/png") return {0, ".png"};
    if (mime == "image/webp") return {0, ".webp"};
    if (mime.startsWith("image/")) return {0, ".bin"};
    if (mime.startsWith("video/") && name.startsWith("video-message."))
        return {3, mime == "video/mp4" ? ".mp4" : ".bin"};
    if (mime.startsWith("video/")) return {1, mime == "video/mp4" ? ".mp4" : ".bin"};
    if (mime.startsWith("audio/") && name.startsWith("voice-message."))
        return {2, mime == "audio/wav" ? ".wav" : ".bin"};
    return {6, ".bin"};
}

bool write_file(const QString& path, const QByteArray& bytes) {
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

bool in_range(const backend::SyncedMessage& message, const ChatExportOptions& options) {
    return !message.deleted && !message.scheduled
        && (!options.from.isValid() || message.created_at_ms >= options.from.toMSecsSinceEpoch())
        && (!options.till.isValid() || message.created_at_ms <= options.till.toMSecsSinceEpoch());
}

QJsonObject message_json(const backend::SyncedMessage& message, const QString& file) {
    const auto from_string = &QString::fromStdString;
    QJsonArray spans;
    for (const auto& span : message.formatting.spans) {
        spans.append(QJsonObject{{"offset", span.offset}, {"length", span.length}, {"tags", from_string(span.tags)}});
    }
    QJsonArray blocks;
    for (const auto& block : message.formatting.blocks) {
        blocks.append(QJsonObject{{"position", block.position}, {"length", block.length},
            {"tag", from_string(block.tag)}, {"quote_id", block.quote_id}});
    }
    QJsonObject row{{"id", from_string(message.message_id)}, {"sender_id", from_string(message.sender_user_id)},
        {"text", from_string(message.text)}, {"date_unix_ms", static_cast<qint64>(message.created_at_ms)},
        {"edited", message.edited}, {"formatting", QJsonObject{{"spans", spans}, {"blocks", blocks}}}};
    if (!message.reply_to_message_id.empty()) row.insert("reply_to_message_id", from_string(message.reply_to_message_id));
    if (!message.forwarded_from_message_id.empty()) {
        row.insert("forwarded_from", QJsonObject{{"message_id", from_string(message.forwarded_from_message_id)},
            {"sender_id", from_string(message.forwarded_from_sender_user_id)},
            {"conversation_id", from_string(message.forwarded_from_conversation_id)}});
    }
    if (!message.attachment_id.empty()) {
        row.insert("attachment", QJsonObject{{"name", from_string(message.filename)},
            {"mime_type", from_string(message.mime_type)}, {"size_bytes", static_cast<qint64>(message.size_bytes)},
            {"file", file.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(file)}});
    }
    return row;
}

QByteArray message_html(const backend::SyncedMessage& message, const QString& file) {
    const auto sender = QString::fromStdString(message.sender_user_id).toHtmlEscaped();
    const auto date = QDateTime::fromMSecsSinceEpoch(message.created_at_ms, QTimeZone::UTC).toString(Qt::ISODate);
    const auto body = QString::fromStdString(message.text).toHtmlEscaped();
    const auto name = QString::fromStdString(message.filename).toHtmlEscaped();
    QString html = "<article><p><strong>" + sender + "</strong> <time>" + date + "</time></p><div>" + body + "</div>";
    if (!file.isEmpty()) html += "<p><a download href=\"" + file + "\">" + name + "</a></p>";
    else if (!message.attachment_id.empty()) html += "<p>" + name + " (not included)</p>";
    return (html + "</article>\n").toUtf8();
}

bool assemble(const QDir& parts, const QString& suffix, int count, const QString& path,
              const QByteArray& header, const QByteArray& separator, const QByteArray& footer,
              const std::atomic_bool& cancelled) {
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly) || out.write(header) != header.size()) return false;
    for (int index = count - 1; index >= 0; --index) {
        if (cancelled.load()) return false;
        QFile part(parts.filePath(QString::number(index) + suffix));
        if (!part.open(QIODevice::ReadOnly)) return false;
        const auto bytes = part.readAll();
        if (part.error() != QFileDevice::NoError || out.write(bytes) != bytes.size()) return false;
        if (index > 0 && out.write(separator) != separator.size()) return false;
    }
    return out.write(footer) == footer.size() && out.commit();
}

} // namespace

ChatExportResult export_chat_history(backend::ChatBackend& service,
    const std::string& conversation_id, const ChatExportOptions& options,
    const std::atomic_bool& cancelled) {
    const ChatExportResult write_error{{}, "The export could not be written to the selected folder."};
    if (cancelled.load()) return {};
    if (options.from.isValid() && options.till.isValid() && options.from > options.till)
        return {{}, "The start date must be before the end date."};
    if (options.destination.isEmpty() || !QDir().mkpath(options.destination)) return write_error;
    QDir destination(options.destination);
    QTemporaryDir staging(destination.filePath(".chat-export-XXXXXX"));
    QTemporaryDir scratch(destination.filePath(".chat-pages-XXXXXX"));
    if (!staging.isValid() || !scratch.isValid()) return write_error;
    const QDir output(staging.path()), parts(scratch.path());

    std::set<std::string> cursors;
    std::string before;
    int pages = 0;
    qint64 media_count = 0;
    for (;;) {
        if (cancelled.load()) return {};
        const auto result = service.conversation_history_page(conversation_id, before, 50);
        const auto page = std::find_if(result.conversations.begin(), result.conversations.end(),
            [&](const auto& conversation) { return conversation.conversation_id == conversation_id; });
        if (!result.ok || page == result.conversations.end()) {
            return {{}, "Chat history could not be read. Check your connection and access to the chat."};
        }

        QByteArray json, html;
        bool has_messages = false;
        for (const auto& message : page->messages) {
            if (cancelled.load()) return {};
            if (!in_range(message, options)) continue;
            QString file;
            if (!message.attachment_id.empty() && message.size_bytes >= 0 &&
                message.size_bytes <= options.max_attachment_size && options.media_mask != 0) {
                const auto [category, extension] = attachment_type(message);
                if (options.media_mask & (1 << category)) {
                    const auto bytes = service.fetch_attachment(message.attachment_id);
                    if (cancelled.load()) return {};
                    if (!bytes.ok || bytes.attachment_id != message.attachment_id ||
                        bytes.content.size() != static_cast<size_t>(message.size_bytes)) {
                        return {{}, "An attachment could not be downloaded. The export has not been saved."};
                    }
                    if (media_count == 0 && !output.mkdir("media")) return write_error;
                    file = "media/" + QString::number(++media_count) + extension;
                    if (!write_file(output.filePath(file), QByteArray::fromStdString(bytes.content))) return write_error;
                }
            }
            has_messages = true;
            if (options.json) {
                if (!json.isEmpty()) json += ",\n";
                json += QJsonDocument(message_json(message, file)).toJson(QJsonDocument::Compact);
            }
            if (options.html) html += message_html(message, file);
        }
        if (has_messages) {
            const auto number = QString::number(pages++);
            if (options.json && !write_file(parts.filePath(number + ".json"), json)) return write_error;
            if (options.html && !write_file(parts.filePath(number + ".html"), html)) return write_error;
        }
        if (!page->has_more) break;
        before = page->next_before_message_id;
        if (before.empty() || !cursors.insert(before).second)
            return {{}, "Chat history could not be read in full. Try exporting again."};
    }

    const auto json_metadata = QJsonDocument(QJsonObject{{"id", QString::fromStdString(conversation_id)},
        {"title", options.title}}).toJson(QJsonDocument::Compact);
    if (options.json && !assemble(parts, ".json", pages, output.filePath("result.json"),
            "{\"chat\":" + json_metadata + ",\"messages\":[\n", ",\n", "\n]}\n", cancelled))
        return write_error;
    if (options.html && !assemble(parts, ".html", pages, output.filePath("messages.html"),
            "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\"><title>Chat history</title>"
            "<style>body{font:16px system-ui,sans-serif;max-width:55rem;margin:2rem auto;padding:0 1rem}"
            "article{border-bottom:1px solid #999;padding-bottom:.7rem}article div{white-space:pre-wrap;overflow-wrap:anywhere}"
            "time{font-size:.85em}</style><body><h1>" + options.title.toHtmlEscaped().toUtf8() + "</h1>\n",
            {}, "</body></html>\n", cancelled))
        return write_error;

    if (cancelled.load()) return {};
    const auto name = "ChatExport_" + QDateTime::currentDateTime().toString("yyyy-MM-dd_HHmmss")
        + "_" + QUuid::createUuid().toString(QUuid::Id128).left(12);
    if (!destination.rename(QFileInfo(staging.path()).fileName(), name)) return write_error;
    staging.setAutoRemove(false);
    return {destination.filePath(name), {}};
}

} // namespace telegram_like::client::app_desktop
