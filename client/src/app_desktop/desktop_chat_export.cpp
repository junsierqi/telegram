#include "app_desktop/desktop_chat_export.h"

#include "backend/chat_backend.h"
#include "transport/document_media_codec.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStringList>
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
    if (media::is_sent_as_file(message.document_media)) {
        return {6, ".bin"};
    }
    if (media::is_voice_message(message.document_media, message.mime_type, message.filename)) {
        return {2, mime == "audio/wav" ? ".wav" : mime == "audio/ogg" ? ".ogg" : ".bin"};
    }
    if (media::is_video_note(message.document_media, message.mime_type, message.filename)) {
        return {3, mime == "video/mp4" ? ".mp4" : ".bin"};
    }
    if (media::is_sticker(message.document_media, message.mime_type)) {
        return {4, mime == "image/webp" ? ".webp" : mime == "video/webm" ? ".webm" : ".tgs"};
    }
    if (media::is_animation(message.document_media, message.mime_type)) {
        return {5, mime == "video/mp4" ? ".mp4" : ".gif"};
    }
    if (mime == "application/x-tgsticker") {
        return {4, ".tgs"};
    }
    if (mime == "image/gif") return {5, ".gif"};
    if (mime == "image/jpeg") return {0, ".jpg"};
    if (mime == "image/png") return {0, ".png"};
    if (mime == "image/webp") return {0, ".webp"};
    if (mime.startsWith("image/")) return {0, ".bin"};
    if (mime.startsWith("video/")) return {1, mime == "video/mp4" ? ".mp4" : ".bin"};
    return {6, ".bin"};
}

bool write_file(const QString& path, const QByteArray& bytes) {
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

bool in_range(const backend::SyncedMessage& message, const ChatExportOptions& options) {
    return !message.deleted && !message.scheduled
        && (options.author_id.empty() || message.sender_user_id == options.author_id)
        && (!options.from.isValid() || message.created_at_ms >= options.from.toMSecsSinceEpoch())
        && (!options.till.isValid() || message.created_at_ms <= options.till.toMSecsSinceEpoch());
}

struct ExportedAttachments {
    QString file;
    QHash<QString, QString> poll_photos;

    QString poll_photo(const std::string& attachment) const {
        return poll_photos.value(QString::fromStdString(attachment));
    }
};

QJsonObject message_json(const backend::SyncedMessage& message, const ExportedAttachments& attachments) {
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
    if (!message.forwarded_from_name.empty()) {
        row.insert("forwarded_from", QJsonObject{{"name", from_string(message.forwarded_from_name)}});
    } else if (!message.forwarded_from_message_id.empty()) {
        row.insert("forwarded_from", QJsonObject{{"message_id", from_string(message.forwarded_from_message_id)},
            {"sender_id", from_string(message.forwarded_from_sender_user_id)},
            {"conversation_id", from_string(message.forwarded_from_conversation_id)}});
    }
    if (!message.attachment_id.empty()) {
        QJsonObject attachment{{"name", from_string(message.filename)},
            {"mime_type", from_string(message.mime_type)}, {"size_bytes", static_cast<qint64>(message.size_bytes)},
            {"file", attachments.file.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(attachments.file)}};
        if (message.document_media) {
            const auto attributes = QJsonDocument::fromJson(QByteArray::fromStdString(
                transport::document_media_json(*message.document_media)));
            if (attributes.isObject()) {
                attachment.insert("document_media", attributes.object());
            }
        }
        row.insert("attachment", attachment);
    }
    if (const auto& poll = message.poll) {
        QJsonArray choices;
        for (const auto& option : poll->options) {
            QJsonObject choice{{"text", from_string(option.text)}};
            if (!poll->results_hidden) choice.insert("votes", option.vote_count);
            const auto photo = attachments.poll_photo(option.photo_attachment_id);
            if (!photo.isEmpty()) choice.insert("photo_file", photo);
            choices.append(choice);
        }
        QJsonObject result{{"choices", choices}, {"multiple_choice", poll->multiple_choice},
            {"closed", poll->closed}, {"results_hidden", poll->results_hidden}};
        if (!poll->results_hidden) result.insert("total_voters", poll->total_voters);
        if (!poll->description.empty()) result.insert("description", from_string(poll->description));
        if (!poll->explanation.empty()) result.insert("explanation", from_string(poll->explanation));
        const auto explanation_photo = attachments.poll_photo(poll->explanation_photo_id);
        if (!explanation_photo.isEmpty()) result.insert("explanation_photo_file", explanation_photo);
        if (poll->close_at_ms > 0) result.insert("deadline_unix_ms", static_cast<qint64>(poll->close_at_ms));
        row.insert("poll", result);
    }
    if (const auto& checklist = message.checklist) {
        QJsonArray tasks;
        for (const auto& task : checklist->tasks) {
            QJsonObject row{{"id", task.id}, {"text", from_string(task.text)}, {"done", task.done_at_ms > 0}};
            if (task.done_at_ms > 0) row.insert("done_at_unix_ms", static_cast<qint64>(task.done_at_ms));
            tasks.append(row);
        }
        row.insert("checklist", QJsonObject{{"tasks", tasks}});
    }
    return row;
}

QByteArray message_html(const backend::SyncedMessage& message, const ExportedAttachments& attachments) {
    const auto sender = QString::fromStdString(message.sender_user_id).toHtmlEscaped();
    const auto date = QDateTime::fromMSecsSinceEpoch(message.created_at_ms, QTimeZone::UTC).toString(Qt::ISODate);
    const auto body = QString::fromStdString(message.text).toHtmlEscaped();
    const auto name = QString::fromStdString(message.filename).toHtmlEscaped();
    QString html = "<article><p><strong>" + sender + "</strong> <time>" + date + "</time></p><div>" + body + "</div>";
    if (const auto& poll = message.poll) {
        html += poll->closed ? "<p>Poll ended</p><ul>" : "<p>Poll</p><ul>";
        for (const auto& option : poll->options) {
            html += "<li>" + QString::fromStdString(option.text).toHtmlEscaped();
            if (!poll->results_hidden) html += " (" + QString::number(option.vote_count) + ")";
            const auto photo = attachments.poll_photo(option.photo_attachment_id);
            if (!photo.isEmpty()) html += " <a href=\"" + photo + "\">Option photo</a>";
            html += "</li>";
        }
        html += "</ul>";
        if (!poll->explanation.empty()) html += "<p>" + QString::fromStdString(poll->explanation).toHtmlEscaped() + "</p>";
        const auto explanation_photo = attachments.poll_photo(poll->explanation_photo_id);
        if (!explanation_photo.isEmpty()) html += "<p><a href=\"" + explanation_photo + "\">Explanation photo</a></p>";
    }
    if (const auto& checklist = message.checklist) {
        html += "<ul>";
        for (const auto& task : checklist->tasks)
            html += QString("<li>") + (task.done_at_ms > 0 ? "[x] " : "[ ] ") + QString::fromStdString(task.text).toHtmlEscaped() + "</li>";
        html += "</ul>";
    }
    if (!attachments.file.isEmpty()) html += "<p><a download href=\"" + attachments.file + "\">" + name + "</a></p>";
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

QString publish_archive(QDir& destination, QTemporaryDir& staged, const QString& prefix) {
    const auto name = prefix + QDateTime::currentDateTime().toString("yyyy-MM-dd_HHmmss")
        + "_" + QUuid::createUuid().toString(QUuid::Id128).left(12);
    if (!destination.rename(QFileInfo(staged.path()).fileName(), name)) return {};
    staged.setAutoRemove(false);
    return destination.filePath(name);
}

exports::Mask chat_category(const backend::AccountArchiveChat& chat) {
    using namespace exports::data;
    if (chat.kind == "user") return personal_chats;
    if (chat.kind == "bot") return bot_chats;
    if (chat.kind == "group") return chat.is_public ? public_groups : private_groups;
    if (chat.kind == "channel") return chat.is_public ? public_channels : private_channels;
    return 0;
}

} // namespace

ChatExportResult export_chat_history(backend::ChatBackend& service,
    const std::string& conversation_id, const ChatExportOptions& options,
    const std::atomic_bool& cancelled) {
    const ChatExportResult write_error{{}, "The export could not be written to the selected folder."};
    const ChatExportResult download_error{{}, "An attachment could not be downloaded. The export has not been saved."};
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
            ExportedAttachments attachments;
            if (!message.attachment_id.empty() && message.size_bytes >= 0 &&
                message.size_bytes <= options.max_attachment_size && options.media_mask != 0) {
                const auto [category, extension] = attachment_type(message);
                if (options.media_mask & (1 << category)) {
                    const auto bytes = service.fetch_attachment(message.attachment_id);
                    if (cancelled.load()) return {};
                    if (!bytes.ok || bytes.attachment_id != message.attachment_id ||
                        bytes.content.size() != static_cast<size_t>(message.size_bytes)) {
                        return download_error;
                    }
                    if (media_count == 0 && !output.mkdir("media")) return write_error;
                    attachments.file = "media/" + QString::number(++media_count) + extension;
                    if (!write_file(output.filePath(attachments.file), QByteArray::fromStdString(bytes.content))) return write_error;
                }
            }
            if (message.poll && (options.media_mask & 1) && options.max_attachment_size > 0) {
                std::set<std::string> photos;
                for (const auto& choice : message.poll->options)
                    if (!choice.photo_attachment_id.empty()) photos.insert(choice.photo_attachment_id);
                if (!message.poll->explanation_photo_id.empty()) photos.insert(message.poll->explanation_photo_id);
                for (const auto& id : photos) {
                    if (cancelled.load()) return {};
                    const auto response = service.fetch_attachment(id);
                    if (cancelled.load()) return {};
                    if (!response.ok || response.attachment_id != id || response.mime_type != "image/png"
                        || response.content.empty() || response.content.size() != size_t(response.size_bytes))
                        return download_error;
                    if (response.size_bytes > options.max_attachment_size) continue;
                    if (media_count == 0 && !output.mkdir("media")) return write_error;
                    const auto file = "media/" + QString::number(++media_count) + ".png";
                    if (!write_file(output.filePath(file), QByteArray::fromStdString(response.content))) return write_error;
                    attachments.poll_photos.insert(QString::fromStdString(id), file);
                }
            }
            has_messages = true;
            if (options.json) {
                if (!json.isEmpty()) json += ",\n";
                json += QJsonDocument(message_json(message, attachments)).toJson(QJsonDocument::Compact);
            }
            if (options.html) html += message_html(message, attachments);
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
    const auto directory = publish_archive(destination, staging, "ChatExport_");
    return directory.isEmpty() ? write_error : ChatExportResult{directory, {}};
}

ChatExportResult export_account_archive(backend::ChatBackend& service, const std::string& user_id,
    const exports::ExportOptions& options, const QString& path, const std::atomic_bool& cancelled) {
    using namespace exports::data;
    const ChatExportResult write_error{{}, "The account archive could not be written to the selected folder."};
    if (cancelled.load()) return {};
    if (!exports::can_start(options) || !(options.types & ~profile_music)) {
        return {{}, "Select account data available for export."};
    }
    if (path.isEmpty() || !QDir().mkpath(path)) return write_error;
    QDir destination(path);
    QTemporaryDir staged(destination.filePath(".account-export-XXXXXX"));
    if (!staged.isValid()) return write_error;
    const QDir output(staged.path());
    const bool include_chats = (options.types & chats) != 0;
    const bool html = options.format != exports::Format::Json;
    const bool json = options.format != exports::Format::Html;
    std::vector<std::string> sections;
    if (options.types & personal_info) sections.emplace_back("profile");
    if (options.types & userpics) sections.emplace_back("avatar");
    if (options.types & contacts) sections.emplace_back("contacts");
    if (options.types & sessions) sections.emplace_back("sessions");
    if (options.types & other) sections.emplace_back("other");

    QJsonObject metadata;
    QJsonArray entries;
    QString html_links;
    std::string cursor;
    for (;;) {
        if (cancelled.load()) return {};
        const auto page = service.account_archive_index(cursor, include_chats, sections);
        if (!page.ok || page.user_id != user_id) return {{}, "The account archive is unavailable from this service."};
        sections.clear();
        if (cursor.empty()) {
            const auto document = QJsonDocument::fromJson(QByteArray::fromStdString(page.metadata_json));
            if (!document.isObject()) return {{}, "The service returned incomplete account data."};
            metadata = document.object();
            const auto avatar_id = metadata.take("avatar_attachment_id").toString();
            if (!avatar_id.isEmpty()) {
                const auto image = service.fetch_attachment(avatar_id.toStdString());
                if (cancelled.load()) return {};
                if (!image.ok || image.attachment_id != avatar_id.toStdString() || image.mime_type != "image/png"
                        || image.uploader_user_id != user_id || !image.conversation_id.empty()) {
                    return {{}, "The profile picture could not be downloaded."};
                }
                if (!write_file(output.filePath("profile-photo.png"), QByteArray::fromStdString(image.content)))
                    return write_error;
                metadata.insert("profile_photo", "profile-photo.png");
            }
        }
        std::string last = cursor;
        for (const auto& chat : page.chats) {
            if (cancelled.load()) return {};
            if (chat.id <= last) return {{}, "The service returned an invalid chat list."};
            last = chat.id;
            const auto category = chat_category(chat);
            if (!(options.types & category)) continue;
            const auto parent = "chat-" + QString::number(entries.size() + 1);
            const auto title = QString::fromStdString(chat.title);
            ChatExportOptions chat_options{output.filePath(parent), title, {}, {}, html, json,
                int(options.media_types), options.media_size_limit};
            if (!(options.full_chats & category)) chat_options.author_id = user_id;
            const auto exported = export_chat_history(service, chat.id, chat_options, cancelled);
            if (cancelled.load()) return {};
            if (exported.directory.isEmpty()) return exported;
            const auto relative = output.relativeFilePath(exported.directory);
            QJsonObject entry{{"id", QString::fromStdString(chat.id)}, {"title", title},
                {"kind", QString::fromStdString(chat.kind)}, {"only_own_messages", !chat_options.author_id.empty()}};
            if (json) entry.insert("json", relative + "/result.json");
            if (html) {
                entry.insert("html", relative + "/messages.html");
                html_links += "<li><a href=\"" + relative + "/messages.html\">" + title.toHtmlEscaped() + "</a></li>\n";
            }
            entries.append(entry);
        }
        if (page.next_after_chat_id.empty()) break;
        if (last == cursor || page.next_after_chat_id != last) return {{}, "The service returned an invalid chat list."};
        cursor = last;
    }

    QJsonArray story_entries;
    QString story_rows;
    if (options.types & stories) {
        std::set<std::string> seen;
        for (const std::string section : {"active", "archive"}) {
            std::set<std::string> story_cursors;
            std::string before;
            do {
                if (cancelled.load()) return {};
                const auto page = service.list_stories(user_id, section, before);
                if (!page.ok) return {{}, "Your story archive could not be read."};
                for (const auto& story : page.stories) {
                    if (cancelled.load()) return {};
                    if (story.owner_user_id != user_id || story.id.empty()) return {{}, "The service returned an invalid story archive."};
                    if (!seen.insert(story.id).second) continue;
                    const bool video = story.mime_type == "video/mp4";
                    const backend::StoryPhotoResult media = video ? service.story_media(story.id, false)
                        : service.story_photo(story.id, false);
                    if (!media.ok) return {{}, "A story file could not be downloaded."};
                    QString file;
                    if (media.contents.size() <= static_cast<std::size_t>(options.media_size_limit)) {
                        if (!output.exists("stories") && !output.mkdir("stories")) return write_error;
                        file = "stories/" + QString::number(story_entries.size() + 1) + (video ? ".mp4" : ".png");
                        if (!write_file(output.filePath(file), QByteArray::fromStdString(media.contents))) return write_error;
                    }
                    const auto caption = QString::fromStdString(story.caption);
                    story_entries.append(QJsonObject{{"id", QString::fromStdString(story.id)}, {"caption", caption},
                        {"created_at_ms", static_cast<qint64>(story.created_at_ms)},
                        {"expires_at_ms", static_cast<qint64>(story.expires_at_ms)}, {"on_profile", story.on_profile},
                        {"mime_type", QString::fromStdString(story.mime_type)},
                        {"file", file.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(file)}});
                    if (html) {
                        const auto text = caption.isEmpty() ? QString(video ? "Video Story" : "Photo Story") : caption.toHtmlEscaped();
                        story_rows += file.isEmpty() ? "<li>" + text + " (media not included)</li>\n"
                            : "<li><a href=\"" + file + "\">" + text + "</a></li>\n";
                    }
                }
                before = page.next_before;
                if (!before.empty() && !story_cursors.insert(before).second)
                    return {{}, "The service returned an invalid story archive cursor."};
            } while (!before.empty());
        }
    }
    QJsonArray unavailable;
    if (options.types & profile_music) unavailable.append("Profile music");
    QJsonObject manifest{{"account", metadata}, {"chats", entries}, {"unavailable_sections", unavailable}};
    if (options.types & stories) manifest.insert("stories", story_entries);
    if (json && !write_file(output.filePath("result.json"), QJsonDocument(manifest).toJson())) return write_error;
    if (html) {
        QString info;
        if (metadata.contains("profile_photo")) info = "<p><a href=\"profile-photo.png\">Profile picture</a></p>";
        if (!unavailable.isEmpty()) {
            QStringList missing;
            for (const auto& section : unavailable) missing.push_back(section.toString());
            info += "<p>Unavailable sections: " + missing.join(", ").toHtmlEscaped() + "</p>";
        }
        if (options.types & stories) info += "<h2>Stories</h2><ul>" + story_rows + "</ul>";
        const auto details = QString::fromUtf8(QJsonDocument(metadata).toJson()).toHtmlEscaped();
        const auto index = "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\"><title>Account data</title>"
            "<body><h1>Account data</h1>" + info + "<pre>" + details + "</pre><ul>" + html_links + "</ul></body></html>";
        if (!write_file(output.filePath("index.html"), index.toUtf8())) return write_error;
    }
    if (cancelled.load()) return {};
    const auto directory = publish_archive(destination, staged, "AccountExport_");
    return directory.isEmpty() ? write_error : ChatExportResult{directory, {}};
}

} // namespace telegram_like::client::app_desktop
