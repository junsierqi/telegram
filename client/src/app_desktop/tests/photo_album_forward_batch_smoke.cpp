#include "app_desktop/tests/photo_album_forward_batch_smoke.h"

#include "app_desktop/bubble_list_view.h"
#include "app_desktop/desktop_local_passcode.h"
#include "chat/chat_store.h"
#include "backend/contact_card.h"
#include "backend/poll_forward.h"

#include <QAction>
#include <QAbstractButton>
#include <QApplication>
#include <QColor>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPixmap>
#include <QThread>
#include <algorithm>
#include <sstream>
#include <stdexcept>
#include <unordered_set>
#include <variant>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& predicate,
        const std::function<std::size_t()>& remaining = {}) {
    QElapsedTimer idle;
    QElapsedTimer total;
    idle.start();
    total.start();
    auto previous = remaining ? remaining() : 0;
    auto sampled_at = qint64(0);
    while (!predicate() && idle.elapsed() < 30000 && total.elapsed() < (remaining ? 90000 : 30000)) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        if (remaining && total.elapsed() - sampled_at >= 250) {
            const auto current = remaining();
            if (current < previous) {
                idle.restart();
            }
            previous = current;
            sampled_at = total.elapsed();
        }
        QThread::msleep(5);
    }
    return predicate();
}

QByteArray read(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Owned batch evidence unavailable");
    return file.readAll();
}

chat::ChatStore disk(const PhotoAlbumForwardSmokeActions& actions, const QString& snapshot = {}) {
    const auto sealed = read(snapshot.isEmpty() ? actions.cache_path() : snapshot);
    require(!sealed.trimmed().startsWith('{'), "Batch snapshot was not protected");
    auto clear = open_local_cache(sealed, actions.cache_key());
    require(clear.has_value(), "Batch snapshot authentication failed");
    std::istringstream input(clear->toStdString());
    clear_local_passcode_key(*clear);
    chat::ChatStore store;
    require(store.load_from_stream(input), "Batch snapshot graph decode failed");
    return store;
}

struct ObservedForward {
    std::variant<chat::PendingMessageForward, chat::PendingPhotoAlbumForward> intent;
    std::string request_id;
    std::string conversation_id;
    std::vector<chat::PendingPhotoAlbumForwardPart> parts;
    std::optional<chat::PhotoAlbumForwardCommentReference> comment;
    bool scalar = false;
    bool operator==(const ObservedForward&) const = default;
};

std::vector<ObservedForward> pending_operations(const chat::ChatStore& store) {
    std::vector<ObservedForward> result;
    std::unordered_set<std::string> seen;
    for (const auto& peer : store.conversation_view()) {
        for (const auto& message : peer.messages) {
            if (!message.send_forward_source || !seen.insert(message.send_request_id).second) {
                continue;
            }
            if (const auto scalar = store.pending_message_forward(peer.conversation_id, message.message_id)) {
                result.push_back({*scalar, scalar->request_id, scalar->conversation_id,
                    {{scalar->local_message_id, scalar->source_message_id}}, scalar->comment, true});
            } else {
                const auto group = store.pending_photo_album_forward(peer.conversation_id, message.message_id);
                require(group.has_value(), "Batch contains an incomplete reference operation");
                result.push_back({*group, group->request_id, group->conversation_id, group->parts, group->comment, false});
            }
        }
    }
    return result;
}

QJsonArray expected_operations(const QJsonObject& config) {
    if (config.contains("expected_operations")) {
        return config.value("expected_operations").toArray();
    }
    QJsonArray result;
    for (const auto& group : config.value("source_groups").toArray()) {
        result.push_back(QJsonObject{{"kind", "group"}, {"ids", group.toArray()}, {"photo", true}});
    }
    return result;
}

QJsonArray ids(const std::vector<ObservedForward>& groups) {
    QJsonArray result;
    for (const auto& group : groups) {
        result.push_back(QString::fromStdString(group.request_id));
    }
    return result;
}


void assert_no_forward_comment(const chat::ChatStore& store, const QJsonObject& config) {
    if (!config.value("without_comment").toBool()) {
        return;
    }
    for (const auto& operation : pending_operations(store)) {
        require(!operation.comment, "Comment-free forwarding acquired a linked comment");
    }
    const auto target = config.value("destination").toString().toStdString();
    for (const auto& peer : store.conversation_view()) {
        if (peer.conversation_id != target) {
            continue;
        }
        for (const auto& message : peer.messages) {
            require(!store.pending_text_send(target, message.message_id),
                "Comment-free forwarding created a text outbox operation");
        }
    }
}

std::optional<media::DocumentMedia> expected_document(const QJsonObject& operation) {
    if (!operation.contains("document_media") || operation.value("document_media").isNull()) {
        return std::nullopt;
    }
    const auto fields = operation.value("document_media").toObject();
    const auto kind = fields.value("kind").toString();
    const auto mime = operation.value("mime_type").toString();
    if (kind == "sticker") {
        const auto attributes = fields.value("sticker").toObject();
        const auto format = attributes.value("format").toString();
        const auto set_kind = attributes.value("set_kind").toString();
        require(format == "webp" || format == "tgs" || format == "webm", "Unknown expected sticker format");
        require(set_kind == "regular" || set_kind == "masks" || set_kind == "custom_emoji",
            "Unknown expected sticker set kind");
        const media::DocumentMedia document{media::DocumentMediaKind::Sticker,
            fields.value("width").toInt(), fields.value("height").toInt(), fields.value("duration_ms").toInteger(),
            media::StickerDocument{format == "webp" ? media::StickerFormat::Webp
                    : format == "tgs" ? media::StickerFormat::Tgs : media::StickerFormat::Webm,
                set_kind == "regular" ? media::StickerSetKind::Regular
                    : set_kind == "masks" ? media::StickerSetKind::Masks : media::StickerSetKind::CustomEmoji,
                attributes.value("alt").toString().toStdString(), attributes.value("set_id").toString().toStdString(),
                attributes.value("premium").toBool(), attributes.value("text_color").toBool()}};
        require(media::valid_document_media_for_mime(document, mime.toStdString()),
            "Invalid expected sticker document");
        return document;
    }
    require(kind == "file" || (kind == "regular" && mime == "video/mp4")
            || (kind == "animation" && (mime == "image/gif" || mime == "video/mp4"))
            || (kind == "video_note" && mime == "video/mp4")
            || ((kind == "voice" || kind == "music" || kind == "regular") && mime.startsWith("audio/")),
        "Expected attachment taxonomy unavailable");
    return media::DocumentMedia{kind == "file" ? media::DocumentMediaKind::File
            : kind == "animation" ? media::DocumentMediaKind::Animation
            : kind == "voice" ? media::DocumentMediaKind::Voice
            : kind == "music" ? media::DocumentMediaKind::Music
            : kind == "video_note" ? media::DocumentMediaKind::VideoNote : media::DocumentMediaKind::Regular,
        fields.value("width").toInt(), fields.value("height").toInt(),
        fields.value("duration_ms").toInteger()};
}

std::optional<backend::ContactCard> expected_contact(const QJsonObject& operation) {
    if (!operation.value("contact").toBool()) {
        return std::nullopt;
    }
    const auto fields = operation.value("contact_card").toObject();
    return backend::ContactCard{fields.value("user_id").toString().toStdString(),
        fields.value("display_name").toString().toStdString(), fields.value("username").toString().toStdString(),
        fields.value("vcard").toString().toStdString()};
}

void assert_poll_metadata(const chat::Message& message, const QJsonObject& operation) {
    require(message.poll.has_value() == operation.value("poll").toBool(), "Original poll presence changed");
    if (!message.poll) {
        return;
    }
    const auto expected = operation.value("poll_data").toObject();
    const auto options = expected.value("options").toArray();
    require(backend::valid_forward_poll(*message.poll, message.text)
        && message.text == operation.value("poll_question").toString().toStdString()
        && message.attachment_id == operation.value("attachment_id").toString().toStdString()
        && message.filename == operation.value("filename").toString().toStdString()
        && message.mime_type == operation.value("mime_type").toString().toStdString()
        && message.size_bytes == operation.value("size_bytes").toInteger()
        && message.poll->multiple_choice == expected.value("multiple_choice").toBool()
        && message.poll->quiz == expected.value("quiz").toBool()
        && message.poll->revoting == expected.value("revoting").toBool(true)
        && message.poll->description == expected.value("description").toString().toStdString()
        && message.poll->public_votes == expected.value("public_votes").toBool()
        && message.poll->shuffle_options == expected.value("shuffle_options").toBool()
        && message.poll->close_at_ms == expected.value("close_at_ms").toVariant().toLongLong()
        && message.poll->open_answers == expected.value("open_answers").toBool()
        && (message.poll->options.size() == static_cast<std::size_t>(options.size())
            || (message.poll->open_answers && message.poll->options.size() == 3 && options.size() == 2
                && message.poll->options[2].text == "C"
                && message.poll->revision > expected.value("revision").toInt()))
        && message.poll->can_close == false && !message.poll->can_add_option.value_or(false),
        "Protected poll definition or copy authority changed");
    std::vector<int> order;
    for (const auto& index : expected.value("option_order").toArray()) {
        order.push_back(index.toInt());
    }
    auto projected_order = message.poll->option_order;
    std::erase_if(projected_order, [&](int index) { return index >= options.size(); });
    require(projected_order == order, "Forwarded poll changed the viewer's option order");
    const auto photos = expected.value("option_photo_ids").toArray();
    for (std::size_t index = 0; index != static_cast<std::size_t>(options.size()); ++index) {
        require(message.poll->options[index].text == options[static_cast<int>(index)].toObject()
            .value("text").toString().toStdString(), "Original poll option changed");
        const auto photo = index < static_cast<std::size_t>(photos.size())
            ? photos[static_cast<int>(index)].toString().toStdString() : std::string();
        require(message.poll->options[index].photo_attachment_id == photo, "Original poll option photo changed");
    }
    for (std::size_t index = options.size(); index < message.poll->options.size(); ++index) {
        require(message.poll->options[index].photo_attachment_id.empty(), "Text-only appended option acquired a photo");
    }
    std::vector<int> known_answers;
    for (const auto& answer : expected.value("correct_options").toArray()) {
        known_answers.push_back(answer.toInt());
    }
    if (!known_answers.empty()) {
        require(message.poll->correct_options == known_answers
            && message.poll->explanation == expected.value("explanation").toString().toStdString()
            && message.poll->explanation_photo_id == expected.value("explanation_photo_id").toString().toStdString(),
            "Original known quiz feedback changed");
    } else if (!message.poll->closed && (!message.poll->my_choices || message.poll->my_choices->empty())) {
        require(message.poll->correct_options.empty() && message.poll->explanation.empty()
            && message.poll->explanation_photo_id.empty(),
            "Unanswered noncreator quiz disclosed hidden feedback");
    }
}

void assert_pending_file_metadata(const chat::ChatStore& store, const QJsonObject& config) {
    for (const auto& value : expected_operations(config)) {
        const auto operation = value.toObject();
        if (!operation.value("file").toBool() && !operation.value("contact").toBool()
                && !operation.value("poll").toBool()) {
            continue;
        }
        const auto source = operation.value("ids").toArray().first().toString().toStdString();
        bool found = false;
        for (const auto& peer : store.conversation_view()) {
            if (peer.conversation_id != config.value("destination").toString().toStdString()) {
                continue;
            }
            for (const auto& message : peer.messages) {
                if (!message.send_forward_source || message.send_forward_source->message_id != source) {
                    continue;
                }
                require(backend::equal_contact_card(message.contact_card, expected_contact(operation)),
                    "Protected contact metadata changed");
                assert_poll_metadata(message, operation);
                require(store.pending_message_forward(peer.conversation_id, message.message_id).has_value()
                    && message.filename == operation.value("filename").toString().toStdString()
                    && message.mime_type == operation.value("mime_type").toString().toStdString()
                    && message.size_bytes == operation.value("size_bytes").toInteger()
                    && message.send_body_key.empty() && message.document_media == expected_document(operation),
                    "Protected file metadata became an upload or changed");
                found = true;
            }
        }
        require(found, "Protected original file reference missing");
    }
}

QJsonArray original_groups(const std::vector<ObservedForward>& groups) {
    QJsonArray result;
    for (const auto& group : groups) {
        QJsonArray sources;
        for (const auto& part : group.parts) {
            sources.push_back(QString::fromStdString(part.source_message_id));
        }
        result.push_back(QJsonObject{{"request_id", QString::fromStdString(group.request_id)},
            {"source_ids", sources}, {"scalar", group.scalar}});
    }
    return result;
}

bool frames_match(const PhotoAlbumForwardSmokeActions& actions, const QJsonArray& identifiers,
        bool media_album = false, bool videos_only = false) {
    auto* view = actions.host->findChild<BubbleListView*>("chatMessages");
    if (!view || !view->model()) {
        return false;
    }
    std::unordered_set<std::string> seen;
    for (int row = 0; row < view->model()->rowCount(); ++row) {
        const auto index = view->model()->index(row, 0);
        const auto scalar_id = index.data(BubbleMessageModel::MessageIdRole).toString();
        const auto scalar_position = std::find(identifiers.begin(), identifiers.end(), QJsonValue(scalar_id));
        if (scalar_position != identifiers.end() && index.data(BubbleMessageModel::PhotoGroupRole).toList().empty()) {
            const auto frame = index.data(BubbleMessageModel::ThumbnailRole).value<QPixmap>();
            if (frame.isNull()) {
                return false;
            }
            const auto image = frame.toImage();
            const auto expected = (scalar_position - identifiers.begin()) % 2 == 0
                ? QColor(220, 40, 60) : QColor(20, 100, 210);
            const bool video = media_album && (videos_only || (scalar_position - identifiers.begin()) % 2 == 1);
            if (video ? index.data(BubbleMessageModel::AttachmentMimeRole).toString() != "video/mp4"
                    || index.data(BubbleMessageModel::VideoDurationRole).toLongLong() != 1000
                    : image.pixelColor(image.width() / 2, image.height() / 2) != expected) {
                return false;
            }
            seen.insert(scalar_id.toStdString());
        }
        const auto members = view->model()->index(row, 0).data(BubbleMessageModel::PhotoGroupRole).toList();
        for (const auto& value : members) {
            const auto item = value.toMap();
            const auto id = item.value("id").toString();
            const auto position = std::find(identifiers.begin(), identifiers.end(), QJsonValue(id));
            if (position == identifiers.end()) {
                continue;
            }
            const auto frame = item.value("frame").value<QPixmap>();
            if (frame.isNull()) {
                return false;
            }
            const auto image = frame.toImage();
            const auto expected = (position - identifiers.begin()) % 2 == 0
                ? QColor(220, 40, 60) : QColor(20, 100, 210);
            const bool video = media_album && (videos_only || (position - identifiers.begin()) % 2 == 1);
            if (item.value("video").toBool() != video
                    || (video ? item.value("duration_ms").toLongLong() != 1000
                        : image.pixelColor(image.width() / 2, image.height() / 2) != expected)) {
                return false;
            }
            seen.insert(id.toStdString());
        }
    }
    return seen.size() == static_cast<std::size_t>(identifiers.size());
}

void assert_file_cards(const PhotoAlbumForwardSmokeActions& actions, const QJsonObject& config) {
    auto* view = actions.host->findChild<BubbleListView*>("chatMessages");
    require(view && view->model(), "Source file cards unavailable");
    for (const auto& value : expected_operations(config)) {
        const auto operation = value.toObject();
        if (operation.value("document_media").toObject().value("kind").toString() != "file") {
            continue;
        }
        const auto identifier = operation.value("ids").toArray().first().toString();
        bool found = false;
        for (int row = 0; row < view->model()->rowCount(); ++row) {
            const auto index = view->model()->index(row, 0);
            if (index.data(BubbleMessageModel::MessageIdRole).toString() != identifier) {
                continue;
            }
            require(index.data(BubbleMessageModel::AttachmentMimeRole).toString().isEmpty()
                && index.data(BubbleMessageModel::FilenameRole).toString() == operation.value("filename").toString(),
                "Explicit File source became inline media");
            found = true;
        }
        require(found, "Explicit File source card missing");
    }
}

QAction* action(QMenu* menu, const QString& name) {
    require(menu, "Batch outbox menu unavailable");
    for (auto* item : menu->actions()) {
        if (item->objectName() == name) {
            return item;
        }
    }
    throw std::runtime_error("Batch outbox action unavailable");
}

QJsonArray canonical_ids(const PhotoAlbumForwardSmokeActions& actions, const QJsonObject& config) {
    QJsonArray result;
    std::vector<const chat::Message*> copies;
    const bool without_comment = config.value("without_comment").toBool();
    const auto baseline = config.value("baseline_target_ids").toArray();
    require(!without_comment || config.value("baseline_target_ids").isArray(),
        "Comment-free canonical selection needs its initial target IDs");
    for (const auto& peer : actions.store().conversation_view()) {
        if (peer.conversation_id != config.value("destination").toString().toStdString()) {
            continue;
        }
        bool comment_seen = without_comment;
        for (const auto& message : peer.messages) {
            if (!without_comment && !message.deleted && message.text == "Original forward comment"
                    && message.sender_user_id == "u_alice") {
                comment_seen = true;
                continue;
            }
            if (comment_seen && !message.deleted && !message.send_forward_source && message.sender_user_id == "u_alice"
                    && (!without_comment || !baseline.contains(QString::fromStdString(message.message_id)))) {
                copies.push_back(&message);
                result.push_back(QString::fromStdString(message.message_id));
            }
        }
    }
    auto expected = expected_operations(config);
    const auto scenario = config.value("scenario").toString(config.value("record_case").toString());
    if (scenario == "cancel-first") {
        expected.removeFirst();
    } else if (scenario == "cancel-last") {
        expected.removeLast();
    }
    std::size_t offset = 0;
    std::unordered_set<std::string> groups;
    for (const auto& value : expected) {
        const auto operation = value.toObject();
        const auto count = static_cast<std::size_t>(operation.value("ids").toArray().size());
        require(offset + count <= copies.size(), "Canonical reference copies missing");
        if (operation.value("kind").toString() == "scalar") {
            require(count == 1 && copies[offset]->grouped_id.empty(), "Scalar reference became a group");
            require(backend::equal_contact_card(copies[offset]->contact_card, expected_contact(operation)),
                "Canonical contact fields changed");
            assert_poll_metadata(*copies[offset], operation);
            if (operation.value("file").toBool()) {
                require(copies[offset]->filename == operation.value("filename").toString().toStdString()
                    && copies[offset]->mime_type == operation.value("mime_type").toString().toStdString()
                    && copies[offset]->size_bytes == operation.value("size_bytes").toInteger()
                    && copies[offset]->document_media == expected_document(operation),
                    "Canonical original file metadata changed");
            }
        } else {
            const auto group = copies[offset]->grouped_id;
            require(!group.empty() && groups.insert(group).second, "Distinct original groups were merged");
            for (std::size_t index = 0; index != count; ++index) {
                require(copies[offset + index]->grouped_id == group, "Canonical group boundary was split/interleaved");
            }
        }
        offset += count;
    }
    require(offset == copies.size(), "Unexpected canonical forward copies");
    if (!result.empty()) {
        require(actions.store().last_message_id(config.value("destination").toString().toStdString())
            == result.last().toString().toStdString(), "Reference last-message fact differs from canonical order");
    }
    if (config.contains("contact_form") && actions.host->isVisible()) {
        require(static_cast<bool>(actions.verify_contact), "Actual contact action callback unavailable");
        for (const auto* copy : copies) {
            if (copy->contact_card) {
                auto contact = config;
                contact.insert("message_id", QString::fromStdString(copy->message_id));
                contact.insert("contact_phase", "target");
                contact.insert("contact_card", QJsonObject{{"user_id", QString::fromStdString(copy->contact_card->user_id)},
                    {"display_name", QString::fromStdString(copy->contact_card->display_name)},
                    {"username", QString::fromStdString(copy->contact_card->username)},
                    {"vcard", QString::fromStdString(copy->contact_card->vcard)}});
                actions.verify_contact(contact);
                break;
            }
        }
    }
    if (config.contains("poll_form") && actions.host->isVisible()) {
        require(static_cast<bool>(actions.verify_poll), "Actual poll action callback unavailable");
        std::size_t position = 0;
        for (const auto& value : expected) {
            const auto operation = value.toObject();
            if (operation.value("poll").toBool()) {
                auto poll = config;
                poll.insert("message_id", QString::fromStdString(copies[position]->message_id));
                poll.insert("poll_phase", "target");
                poll.insert("poll_source_message", operation.value("ids").toArray().first());
                poll.insert("poll_question", operation.value("poll_question"));
                poll.insert("poll_data", operation.value("poll_data"));
                poll.insert("poll_feedback_photo_id", operation.value("feedback_photo_id"));
                actions.verify_poll(poll);
                break;
            }
            position += static_cast<std::size_t>(operation.value("ids").toArray().size());
        }
    }
    if (config.contains("video_file") && actions.host->isVisible()) {
        require(static_cast<bool>(actions.verify_video), "Actual forwarding video callback unavailable");
        for (const auto* copy : copies) {
            if (copy->document_media && (copy->document_media->kind == media::DocumentMediaKind::Regular
                    || copy->document_media->kind == media::DocumentMediaKind::VideoNote)
                    && copy->mime_type == "video/mp4") {
                auto video = config;
                video.insert("message_id", QString::fromStdString(copy->message_id));
                video.insert("video_phase", "target");
                actions.verify_video(video);
                break;
            }
        }
    }
    if (config.contains("sticker_document") && actions.host->isVisible()) {
        require(static_cast<bool>(actions.verify_sticker), "Actual forwarding sticker callback unavailable");
        for (const auto* copy : copies) {
            if (media::is_sticker(copy->document_media, copy->mime_type)) {
                auto sticker = config;
                sticker.insert("message_id", QString::fromStdString(copy->message_id));
                sticker.insert("sticker_phase", "target");
                actions.verify_sticker(sticker);
                break;
            }
        }
    }
    if (config.contains("animation_bytes") && actions.host->isVisible()) {
        require(static_cast<bool>(actions.verify_animation), "Actual forwarding animation callback unavailable");
        for (const auto* copy : copies) {
            if (copy->document_media && copy->document_media->kind == media::DocumentMediaKind::Animation) {
                auto animation = config;
                animation.insert("message_id", QString::fromStdString(copy->message_id));
                animation.insert("animation_phase", "target");
                actions.verify_animation(animation);
                break;
            }
        }
    }
    if (config.contains("audio_bytes") && actions.host->isVisible()) {
        require(static_cast<bool>(actions.verify_audio), "Actual forwarding audio callback unavailable");
        for (const auto* copy : copies) {
            if (copy->document_media && (copy->document_media->kind == media::DocumentMediaKind::Voice
                    || media::is_music(copy->document_media, copy->mime_type))) {
                auto audio = config;
                audio.insert("message_id", QString::fromStdString(copy->message_id));
                audio.insert("audio_phase", "target");
                actions.verify_audio(audio);
                break;
            }
        }
    }
    return result;
}

void assert_pending_author_roles(const PhotoAlbumForwardSmokeActions& actions,
        const QJsonObject& config, bool require_scalar) {
    auto* view = actions.host->findChild<BubbleListView*>("chatMessages");
    require(view && view->model(), "Pending reference model unavailable");
    bool observed = false;
    for (int index = 0; index != view->model()->rowCount(); ++index) {
        const auto row = view->model()->index(index, 0);
        const auto local = row.data(BubbleMessageModel::MessageIdRole).toString().toStdString();
        if (const auto intent = actions.store().pending_message_forward(
                config.value("destination").toString().toStdString(), local)) {
            const auto author = row.data(BubbleMessageModel::ForwardedFromRole).toString();
            require(intent->options.drop_author ? author.isEmpty() : !author.isEmpty(),
                "Pending scalar author role did not honor frozen forwarding policy");
            observed = true;
        }
    }
    require(!require_scalar || observed, "Expected actual pending scalar author role missing");
    const auto operations = expected_operations(config);
    if (config.value("options").toInt() == 2 && !operations.empty()
            && operations.last().toObject().value("file").toBool()) {
        auto* list = actions.host->findChild<QListWidget*>("chatList");
        require(list, "Actual file conversation list unavailable");
        bool found = false;
        for (int index = 0; index != list->count(); ++index) {
            const auto* item = list->item(index);
            if (item->data(Qt::UserRole).toString() == config.value("destination").toString()) {
                require(item->data(Qt::AccessibleDescriptionRole).toString()
                    == (operations.last().toObject().value("sticker").toBool() ? config.value("sticker_summary").toString()
                        : operations.last().toObject().value("video_note").toBool() ? QStringLiteral("Video message")
                        : operations.last().toObject().value("voice").toBool() ? QStringLiteral("Voice message")
                        : operations.last().toObject().value("animation").toBool() ? QStringLiteral("GIF")
                        : operations.last().toObject().value("video").toBool() ? QStringLiteral("Video")
                        : operations.last().toObject().value("filename").toString()),
                    "Forwarded attachment sidebar preview was mislabeled");
                found = true;
            }
        }
        require(found, "Actual file destination sidebar row missing");
    }
}

void write(const QDir& folder, const QString& phase, const QJsonObject& proof) {
    QFile file(folder.filePath("album-batch-" + phase + ".json"));
    auto result = proof;
    result.insert("client_pid", static_cast<double>(QCoreApplication::applicationPid()));
    const auto bytes = QJsonDocument(result).toJson(QJsonDocument::Indented);
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "Batch proof write failed");
}

void capture(const PhotoAlbumForwardSmokeActions& actions, const QDir& folder, const QString& name) {
    require(wait_for([&] {
        const auto* toast = actions.host->findChild<QLabel*>("nativeToast");
        return !toast || !toast->isVisible();
    }), "Batch feedback did not settle before capture");
    require(actions.host->grab().save(folder.filePath(name)), "Batch full-page capture failed");
}

void verify_scheduled_forward(const PhotoAlbumForwardSmokeActions& actions,
        const QDir& folder, const QJsonObject& config) {
    const bool media_album = config.value("media_album").toBool();
    const bool videos_only = config.value("videos_only").toBool();
    const auto phase = config.value("phase").toString();
    require(phase == "first" || phase == "due", "Unknown scheduled native phase");
    if (phase == "first") {
        actions.sign_in();
    } else {
        actions.restore();
    }
    require(wait_for([&] { return actions.ready() && QFileInfo::exists(actions.cache_path()); }),
        "Scheduled native account/cache/capability unavailable");
    const auto destination = config.value("destination").toString().toStdString();
    if (phase == "due") {
        actions.select_peer(destination);
        const auto identifier = config.value("canonical_id").toString();
        const auto canonical = config.contains("canonical_ids")
            ? config.value("canonical_ids").toArray() : QJsonArray{identifier};
        require(wait_for([&] {
            QJsonArray found;
            for (const auto& peer : actions.store().conversation_view()) {
                for (const auto& row : peer.messages) {
                    if (peer.conversation_id == destination && canonical.contains(QString::fromStdString(row.message_id))
                            && !row.deleted && !row.scheduled && !row.scheduled_at_ms) {
                        found.push_back(QString::fromStdString(row.message_id));
                    }
                }
            }
            return found.size() == canonical.size();
        }), "Due original did not appear in actual ordinary history");
        require(!config.value("photo").toBool()
            || wait_for([&] { return frames_match(actions, canonical, media_album, videos_only); }),
            "Due original photo frame unavailable");
        require(actions.composer_text() == "Newer forward draft", "Due delivery replaced newer ordinary input");
        capture(actions, folder, "scheduled-forward-due.png");
        if (media_album) {
            require(actions.exercise_video && canonical.size() >= 2, "Due media group player unavailable");
            actions.exercise_video(canonical[1].toString().toStdString());
        }
        write(folder, phase, {{"canonical_id", identifier}, {"canonical_ids", canonical}, {"due_ordinary_history", true},
            {"newer_input_preserved", true}});
        return;
    }
    const auto control = config.value("schedule_control").toString();
    const auto before = read(actions.cache_path());
    if (control == "cache") {
#ifdef Q_OS_WIN
        const auto path = actions.cache_path();
        const auto relative = folder.relativeFilePath(QFileInfo(path).canonicalFilePath());
        require(!QDir::isAbsolutePath(relative) && relative != ".." && !relative.startsWith("../"),
            "Scheduled cache fault escaped owned root");
        const auto handle = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        require(handle != INVALID_HANDLE_VALUE, "Owned scheduled cache blocker unavailable");
        try {
            actions.send(config);
        } catch (...) {
            CloseHandle(handle);
            throw;
        }
        CloseHandle(handle);
#else
        throw std::runtime_error("Owned scheduled cache refusal requires Windows");
#endif
        require(read(actions.cache_path()) == before, "Scheduled refusal changed protected cache");
    } else {
        actions.send(config);
    }
    if (control != "normal" && control != "lost-ack") {
        require(pending_operations(actions.store()).empty() && pending_operations(disk(actions)).empty(),
            "Refused/canceled/stale schedule created partial original");
        require(actions.composer_text() == (control == "stale" ? QStringLiteral("Newer forward draft")
            : config.value("comment").toString()), "Refused scheduled choice lost current input");
        capture(actions, folder, "scheduled-forward-refusal-host.png");
        write(folder, phase, {{"scheduled_refusal", true}, {"control", control},
            {"no_pending_original", true}, {"input_preserved", true}});
        return;
    }
    const auto pending = pending_operations(actions.store());
    const bool group = config.value("case").toString() == "normal" || config.value("case").toString() == "large";
    require(pending.size() == 1 && pending.front().scalar != group && !pending.front().comment,
        "Scheduled single original operation was not admitted atomically");
    const auto& original = pending.front();
    const auto options = std::visit([](const auto& intent) { return intent.options; }, original.intent);
    require(options.scheduled_at_ms == config.value("scheduled_at_ms").toVariant().toLongLong()
        && options.silent == config.value("silent").toBool()
        && pending_operations(disk(actions)) == pending, "Protected original date/quiet/key differs from admission");
    if (media_album) {
        require(group && std::get<chat::PendingPhotoAlbumForward>(original.intent).media_album,
            "Scheduled protected original lost media kind");
    }
    QFile original_file(folder.filePath("scheduled-forward-original-cache.bin"));
    const auto sealed = read(actions.cache_path());
    require(original_file.open(QIODevice::WriteOnly) && original_file.write(sealed) == sealed.size(),
        "Scheduled original snapshot capture failed");
    original_file.close();
    actions.newer_draft();
    require(wait_for([&] { return actions.idle(); }), "Scheduled original completion did not settle");
    if (control == "lost-ack") {
        require(pending_operations(actions.store()) == pending && pending_operations(disk(actions)) == pending,
            "Unknown scheduled original lost its original pending identity");
        capture(actions, folder, "scheduled-forward-retry.png");
        auto* menu = actions.open_menu(original.parts.front().local_message_id);
        auto* retry = action(menu, group ? "retryPhotoAlbumForwardAction" : "retryMessageForwardAction");
        require(retry->isEnabled(), "Actual scheduled original Retry unavailable");
        retry->trigger();
        menu->close();
        require(wait_for([&] { return actions.idle() && pending_operations(actions.store()).empty(); }),
            "Original scheduled Retry did not settle");
    }
    require(pending_operations(actions.store()).empty() && pending_operations(disk(actions)).empty(),
        "Confirmed scheduled original remained in protected pending list");
    QString identifier;
    QJsonArray canonical;
    for (const auto& peer : actions.store().conversation_view()) {
        for (const auto& row : peer.messages) {
            if (peer.conversation_id == destination && !row.deleted && row.scheduled
                    && row.scheduled_at_ms == options.scheduled_at_ms) {
                canonical.push_back(QString::fromStdString(row.message_id));
                if (identifier.isEmpty()) {
                    identifier = QString::fromStdString(row.message_id);
                }
            }
        }
    }
    require(canonical.size() == static_cast<qsizetype>(original.parts.size())
        && !identifier.isEmpty() && actions.composer_text() == "Newer forward draft",
        "Queued original missing or receipt replaced newer input");
    auto* scheduled = actions.host->findChild<QAbstractButton*>("composerScheduled");
    require(scheduled && scheduled->isVisible(), "Actual sender scheduled history entry unavailable");
    scheduled->click();
    auto* title = actions.host->findChild<QLabel*>("chatHeaderTitle");
    auto* back = actions.host->findChild<QAbstractButton*>("chatInfoBtn");
    require(wait_for([&] {
        return title && title->text() == "Scheduled Messages" && back && back->isVisible()
            && !scheduled->isVisible();
    }), "Actual scheduled history did not open");
    require(!config.value("photo").toBool()
        || wait_for([&] { return frames_match(actions, canonical, media_album, videos_only); }),
        "Queued original photo frame unavailable");
    capture(actions, folder, "scheduled-forward-queue.png");
    require(back && back->isVisible(), "Scheduled history Back unavailable");
    back->click();
    require(actions.composer_text() == "Newer forward draft", "Scheduled history replaced ordinary input");
    write(folder, phase, {{"canonical_id", identifier}, {"canonical_ids", canonical},
        {"request_id", QString::fromStdString(original.request_id)},
        {"scheduled_at_ms", options.scheduled_at_ms}, {"original_cache_captured", true},
        {"newer_input_preserved", true}, {"actual_sender_queue_opened", true}});
}
} // namespace

void verify_photo_album_forward_batch(const PhotoAlbumForwardSmokeActions& actions) {
    const QDir folder(actions.evidence);
    const auto config = QJsonDocument::fromJson(read(folder.filePath("album-forward-input.json"))).object();
    if (config.value("scheduled").toBool()) {
        verify_scheduled_forward(actions, folder, config);
        return;
    }
    const auto phase = config.value("phase").toString();
    const auto scenario = config.value("scenario").toString(config.value("record_case").toString());
    const auto source_groups = config.value("source_groups").toArray();
    const auto expected = expected_operations(config);
    const bool without_comment = config.value("without_comment").toBool();
    require(!without_comment || (config.value("comment").toString().isEmpty()
        && config.value("baseline_target_ids").isArray()), "Invalid comment-free fixture configuration");
    require(!expected.empty(), "Reference fixture needs original operations");
    if (phase == "first") {
        actions.sign_in();
    } else {
        require(phase == "restore", "Unknown batch process phase");
        actions.restore();
    }
    require(wait_for([&] { return actions.ready() && QFileInfo::exists(actions.cache_path()); }),
        "Batch accepted account/capability/cache unavailable");
    if (phase == "first") {
        actions.select_peer(config.value("source").toString().toStdString());
        const auto visible_source = config.contains("pixel_ids")
            ? config.value("pixel_ids").toArray() : source_groups.last().toArray();
        require(wait_for([&] { return frames_match(actions, visible_source); }),
            "Actual final source group photo pixels unavailable");
        assert_file_cards(actions, config);
        if (config.contains("poll_form")) {
            require(static_cast<bool>(actions.verify_poll), "Actual source poll callback unavailable");
            for (const auto& value : expected) {
                const auto operation = value.toObject();
                if (operation.value("poll").toBool()) {
                    auto poll = config;
                    poll.insert("message_id", operation.value("ids").toArray().first());
                    poll.insert("poll_phase", "source");
                    poll.insert("poll_question", operation.value("poll_question"));
                    poll.insert("poll_data", operation.value("poll_data"));
                    poll.insert("poll_feedback_photo_id", operation.value("feedback_photo_id"));
                    actions.verify_poll(poll);
                    break;
                }
            }
        }
        if (config.contains("contact_form")) {
            require(static_cast<bool>(actions.verify_contact), "Source contact action callback unavailable");
            for (const auto& value : expected) {
                const auto operation = value.toObject();
                if (operation.value("contact").toBool()) {
                    auto contact = config;
                    contact.insert("message_id", operation.value("ids").toArray().first().toString());
                    contact.insert("contact_phase", "source");
                    contact.insert("contact_card", operation.value("contact_card"));
                    actions.verify_contact(contact);
                    break;
                }
            }
        }
        if (config.contains("video_file")) {
            for (const auto& value : expected) {
                const auto operation = value.toObject();
                if (operation.value("video").toBool()) {
                    require(static_cast<bool>(actions.verify_video), "Actual source video callback unavailable");
                    auto video = config;
                    video.insert("message_id", operation.value("ids").toArray().first().toString());
                    video.insert("video_phase", "source");
                    actions.verify_video(video);
                    break;
                }
            }
        }
        if (config.contains("sticker_document")) {
            require(static_cast<bool>(actions.verify_sticker), "Actual source sticker callback unavailable");
            for (const auto& value : expected) {
                const auto operation = value.toObject();
                if (operation.value("sticker").toBool()) {
                    auto sticker = config;
                    sticker.insert("message_id", operation.value("ids").toArray().first().toString());
                    sticker.insert("sticker_phase", "source");
                    actions.verify_sticker(sticker);
                    break;
                }
            }
        }
        if (config.contains("animation_bytes")) {
            require(static_cast<bool>(actions.verify_animation), "Actual source animation callback unavailable");
            for (const auto& value : expected) {
                const auto operation = value.toObject();
                if (operation.value("animation").toBool()) {
                    auto animation = config;
                    animation.insert("message_id", operation.value("ids").toArray().first().toString());
                    animation.insert("animation_phase", "source");
                    actions.verify_animation(animation);
                    break;
                }
            }
        }
        if (config.contains("audio_bytes")) {
            require(static_cast<bool>(actions.verify_audio), "Actual source audio callback unavailable");
            for (const auto& value : expected) {
                const auto operation = value.toObject();
                if (operation.value("audio").toBool()) {
                    auto audio = config;
                    audio.insert("message_id", operation.value("ids").toArray().first().toString());
                    audio.insert("audio_phase", "source");
                    actions.verify_audio(audio);
                    break;
                }
            }
        }
        capture(actions, folder, "album-batch-source.png");
        const auto current_draft = (config.value("entry").toString() == "stash"
                || config.value("entry").toString() == "batch")
            ? QStringLiteral("Newer forward draft") : config.value("comment").toString();
        if (config.value("stash_menu_stale").toBool()) {
            actions.send(config);
            require(pending_operations(actions.store()).empty() && pending_operations(disk(actions)).empty()
                && actions.draft_kept() && actions.composer_text() == current_draft,
                "Replaced stash accepted its stale menu or discarded current input");
            capture(actions, folder, "scalar-stash-menu-refused.png");
            assert_no_forward_comment(actions.store(), config);
            assert_no_forward_comment(disk(actions), config);
            write(folder, phase, {{"rejected_before_transport", true}, {"stale_stash_menu", true}});
            return;
        }
        if (config.value("silent_group_refusal").toBool()) {
            actions.send(config);
            require(pending_operations(actions.store()).empty() && pending_operations(disk(actions)).empty(),
                "Unsupported silent grouped selection created a partial outbox operation");
            require(actions.composer_text() == current_draft
                && (config.value("entry").toString() != "stash" || actions.draft_kept()),
                "Unsupported silent grouped selection discarded its comment");
            capture(actions, folder, "scalar-silent-group-refused.png");
            assert_no_forward_comment(actions.store(), config);
            assert_no_forward_comment(disk(actions), config);
            write(folder, phase, {{"rejected_before_transport", true}});
            return;
        }
        if (config.value("expect_rejected").toBool()) {
            const auto draft = actions.composer_text();
            bool refused = false;
            try {
                actions.send(config);
            } catch (const std::exception& error) {
                refused = std::string(error.what()).find("Actual album recipient chooser unavailable") != std::string::npos;
            }
            require(refused && pending_operations(actions.store()).empty() && actions.composer_text() == draft,
                "Unsupported batch selection was admitted or changed input");
            write(folder, phase, {{"rejected_before_transport", true}});
            return;
        }
        if (scenario == "cache") {
            const auto before = read(actions.cache_path());
#ifdef Q_OS_WIN
            const auto path = actions.cache_path();
            const auto relative = folder.relativeFilePath(QFileInfo(path).canonicalFilePath());
            require(!QDir::isAbsolutePath(relative) && relative != ".." && !relative.startsWith("../"),
                "Batch cache fault escaped owned root");
            const auto handle = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            require(handle != INVALID_HANDLE_VALUE, "Owned batch cache blocker unavailable");
            try {
                actions.send(config);
            } catch (...) {
                CloseHandle(handle);
                throw;
            }
            CloseHandle(handle);
#else
            throw std::runtime_error("Owned batch cache refusal requires Windows");
#endif
            require(pending_operations(actions.store()).empty(), "Batch cache refusal retained pending operations");
            require(read(actions.cache_path()) == before, "Batch cache refusal changed the protected snapshot");
            require(actions.draft_kept() && actions.composer_text() == current_draft,
                "Batch cache refusal lost the original forwarding draft");
            assert_no_forward_comment(actions.store(), config);
            assert_no_forward_comment(disk(actions), config);
            write(folder, phase, {{"cache_refused", true}, {"without_comment", without_comment}});
            return;
        }
        actions.send(config);
        const bool batch_entry = config.value("entry").toString() == "batch";
        if (batch_entry) {
            require(actions.store().selected_conversation_id() == config.value("source").toString().toStdString()
                && actions.composer_text() == "Newer forward draft",
                "Recipient batch replaced its original current input before navigation");
        }
        std::vector<ObservedForward> batch_originals;
        if (config.value("audit_batch_originals").toBool()) {
            const auto captured = disk(actions, folder.filePath("recipient-batch-first-cache.bin"));
            require(captured.current_user_id() == actions.store().current_user_id()
                && captured.account_scope() == actions.store().account_scope(), "Batch snapshot account changed");
            batch_originals = pending_operations(captured);
            require(!batch_originals.empty(), "Batch first error did not retain protected originals");
            assert_no_forward_comment(captured, config);
            for (const auto& operation : batch_originals) {
                require(operation.conversation_id == config.value("destination").toString().toStdString(),
                    "Completed extra recipient remained in original Retry snapshot");
                std::visit([&](const auto& intent) {
                    require(intent.options.silent == config.value("silent").toBool()
                        && intent.options.drop_author == (config.value("options").toInt() > 0)
                        && intent.options.drop_media_captions == (config.value("options").toInt() == 2),
                        "Batch Retry changed its original captured send options");
                    if (intent.comment) {
                        if (const auto comment = captured.pending_text_send(
                                intent.conversation_id, intent.comment->local_message_id)) {
                            require(comment->options.silent == intent.options.silent
                                && !comment->options.clear_draft, "Batch original comment changed its send policy");
                        }
                    }
                }, operation.intent);
            }
        }
        auto original = pending_operations(actions.store());
        assert_no_forward_comment(actions.store(), config);
        assert_no_forward_comment(disk(actions), config);
        if (config.value("silent").toBool()) {
            for (const auto& operation : original) {
                std::visit([&](const auto& intent) {
                    require(intent.options.silent, "Silent forward choice lost before dispatch");
                    if (intent.comment) {
                        const auto comment = actions.store().pending_text_send(
                            intent.conversation_id, intent.comment->local_message_id);
                        require(comment && comment->options.silent, "Silent forward comment became audible");
                    }
                }, operation.intent);
            }
        }
        if (scenario != "modal-retry") {
            require(original.size() == static_cast<std::size_t>(expected.size()),
                "Complete batch was not admitted before dispatch");
            require(pending_operations(disk(actions)) == original, "Protected batch omitted an original group");
            assert_pending_file_metadata(actions.store(), config);
            assert_pending_file_metadata(disk(actions), config);
            for (std::size_t index = 0; index != original.size(); ++index) {
                QJsonArray sources;
                for (const auto& part : original[index].parts) {
                    sources.push_back(QString::fromStdString(part.source_message_id));
                }
                require(sources == expected[static_cast<qsizetype>(index)].toObject().value("ids").toArray()
                    && original[index].scalar == (expected[static_cast<qsizetype>(index)].toObject().value("kind").toString() == "scalar")
                    && original[index].comment == original.front().comment,
                    "Batch source order or single original comment changed");
            }
        }
        actions.select_peer(config.value("destination").toString().toStdString());
        if (!batch_entry) {
            actions.newer_draft();
        }
        const auto expected_current_draft = actions.composer_text();
        const bool cancel = scenario == "cancel-first" || scenario == "cancel-last";
        if (config.value("capture_pending").toBool()) {
            const bool has_scalar = std::any_of(expected.begin(), expected.end(), [](const auto& value) {
                return value.toObject().value("kind").toString() == "scalar";
            });
            assert_pending_author_roles(actions, config, has_scalar);
            capture(actions, folder, "album-batch-pending-initial.png");
            if (!cancel) {
                QFile release(folder.filePath("album-batch-comment-release"));
                require(release.open(QIODevice::WriteOnly) && release.write("release") == 7,
                    "Owned pending preview comment gate could not be released");
            }
        }

        QString removed;
        if (cancel) {
            const auto index = scenario == "cancel-first" ? 0U : original.size() - 1;
            const auto& intent = original[index];
            removed = QString::fromStdString(intent.request_id);
            auto* menu = actions.open_menu(intent.parts.front().local_message_id);
            action(menu, "removeTextOutboxAction")->trigger();
            menu->close();
            QFile release(folder.filePath("album-batch-comment-release"));
            require(release.open(QIODevice::WriteOnly) && release.write("release") == 7,
                "Owned batch comment gate could not be released");
        }
        const bool closed = scenario == "closed";
        if (closed) {
            qApp->setQuitOnLastWindowClosed(false);
            require(actions.host->close() && !actions.host->isVisible(), "Batch initiating window did not close");
        }
        require(wait_for([&] {
            return closed ? pending_operations(actions.store()).empty() : actions.idle();
        }, [&] { return pending_operations(actions.store()).size(); }),
            "Batch account-domain sequence did not finish");
        assert_no_forward_comment(actions.store(), config);
        assert_no_forward_comment(disk(actions), config);
        if (cancel || closed || scenario == "modal-retry" || config.value("first_only").toBool()) {
            require(pending_operations(actions.store()).empty() && pending_operations(disk(actions)).empty(),
                "Resolved batch remained pending");
            require(!closed || !actions.host->isVisible(), "Batch completion reopened closed presentation");
            require(actions.composer_text() == expected_current_draft, "Resolved batch replaced the observed current input");
            const auto canonical = canonical_ids(actions, config);
            const auto expected = config.value("count").toInt() - (cancel
                ? static_cast<int>(original[scenario == "cancel-first" ? 0U : original.size() - 1].parts.size()) : 0);
            require(canonical.size() == expected, "Batch cancelled/closed/modal canonical count changed");
            const auto* toast = actions.host->findChild<QLabel*>("nativeToast");
            require(!cancel || !toast || !toast->text().contains("Could not confirm"),
                "Removed batch member published a stale Retry error");
            if (config.value("entry").toString() == "batch") {
                capture(actions, folder, "recipient-batch-confirmed.png");
            }
            write(folder, phase, {{"resolved", true}, {"removed_request", removed}, {"message_ids", canonical},
                {"closed_owner", closed}, {"same_process_modal_retry", scenario == "modal-retry"},
                {"without_comment", without_comment}, {"batch_original_groups", original_groups(batch_originals)},
                {"batch_origin_draft_preserved", batch_entry}});
            return;
        }
        const auto pending = pending_operations(actions.store());
        assert_pending_author_roles(actions, config, false);
        require(!pending.empty() && pending_operations(disk(actions)) == pending,
            "Unknown batch outcome lost original pending groups");
        for (const auto& group : pending) {
            require(std::find(original.begin(), original.end(), group) != original.end(),
                "Partial batch created another operation identity");
        }
        require(actions.composer_text() == expected_current_draft, "Batch completion replaced the observed current input");
        capture(actions, folder, "album-batch-pending.png");
        write(folder, phase, {{"original_groups", original_groups(original)}, {"pending_requests", ids(pending)},
            {"comment_key", original.front().comment
                ? QString::fromStdString(original.front().comment->request_id) : QString()},
            {"without_comment", without_comment},
            {"protected_complete_admission", true},
            {"client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
        return;
    }
    const auto originals = pending_operations(actions.store());
    assert_no_forward_comment(actions.store(), config);
    assert_no_forward_comment(disk(actions), config);
    require(ids(originals) == config.value("pending_requests").toArray(), "Fresh GUI changed pending batch keys");
    for (const auto& original : originals) {
        auto* menu = actions.open_menu(original.parts.front().local_message_id);
        auto* retry = action(menu, original.scalar ? "retryMessageForwardAction" : "retryPhotoAlbumForwardAction");
        require(retry->isEnabled(), "Original batch member Retry unavailable");
        actions.newer_draft();
        retry->trigger();
        retry->trigger();
        menu->close();
        require(wait_for([&] {
            return actions.idle() && !actions.store().pending_photo_album_forward(original.conversation_id, original.parts.front().local_message_id)
                && !actions.store().pending_message_forward(original.conversation_id, original.parts.front().local_message_id);
        }), "Original batch member did not finish retry");
    }
    require(pending_operations(actions.store()).empty() && pending_operations(disk(actions)).empty(),
        "Restored batch left original pending groups");
    assert_no_forward_comment(actions.store(), config);
    assert_no_forward_comment(disk(actions), config);
    require(actions.composer_text() == "Newer forward draft", "Restored batch replaced newer input");
    const auto canonical = canonical_ids(actions, config);
    require(canonical.size() == config.value("count").toInt(), "Restored batch canonical count changed");
    QJsonArray visible;
    qsizetype offset = 0;
    for (const auto& value : expected) {
        const auto operation = value.toObject();
        const auto count = operation.value("ids").toArray().size();
        if (operation.value("photo").toBool()) {
            visible = {};
            for (qsizetype index = 0; index != count; ++index) {
                visible.push_back(canonical[offset + index]);
            }
        }
        offset += count;
    }
    require(visible.empty() || wait_for([&] { return frames_match(actions, visible); }),
        "Restored final original photo pixels changed");
    capture(actions, folder, "album-batch-restored.png");
    write(folder, phase, {{"retried_requests", ids(originals)}, {"message_ids", canonical},
        {"original_group_retry", true}, {"canonical_pixels_verified", !visible.empty()},
        {"without_comment", without_comment},
        {"no_photo_preview", visible.empty()},
        {"client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
}
} // namespace telegram_like::client::app_desktop
