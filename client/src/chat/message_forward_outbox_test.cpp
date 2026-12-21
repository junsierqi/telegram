#include "accounts/account_session.h"
#include "backend/poll_forward.h"
#include "media/photo_item.h"
#include "transport/control_plane_client.h"
#include "transport/document_media_codec.h"
#include "transport/contact_card_codec.h"
#include "transport/poll_codec.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
namespace backend = telegram_like::client::backend;
namespace chat = telegram_like::client::chat;
namespace accounts = telegram_like::client::accounts;
namespace media = telegram_like::client::media;
constexpr auto scope = "owned-photo-album-outbox";
constexpr auto source = "source-peer";
constexpr auto target = "target-peer";

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

chat::ChatStore owned_store() {
    chat::ChatStore result;
    result.set_account_scope(scope);
    result.set_current_user("u_alice");
    return result;
}

const chat::Message* row(const chat::ChatStore& store, const std::string& cid, const std::string& id) {
    for (const auto& peer : store.conversation_view()) {
        for (const auto& message : peer.messages) {
            if (peer.conversation_id == cid && message.message_id == id) {
                return &message;
            }
        }
    }
    return nullptr;
}

std::string snapshot(const chat::ChatStore& store) {
    std::ostringstream output;
    std::string error;
    const bool saved = store.save_to_stream(output, &error);
    require(saved, error.c_str());
    return output.str();
}

enum class SourceContent {
    Text, Photo, File, ExplicitFile, PhotoAsFile, VideoAsFile, Video, Gif, Gifv, Voice, Music, RegularAudio,
    VideoNote, StickerWebp, StickerTgs, StickerWebm, Contact, ContactVcard, RawVcard, ContactRedacted,
    PollSingle, PollMultiple, QuizSingle, QuizMultiple
};

bool poll_content(SourceContent content) {
    return content == SourceContent::PollSingle || content == SourceContent::PollMultiple
        || content == SourceContent::QuizSingle || content == SourceContent::QuizMultiple;
}

backend::PollSnapshot poll_metadata(SourceContent content, bool forwarded = false) {
    backend::PollSnapshot result;
    result.options = {{"A", 0, {}}, {"B", 0, {}}};
    result.multiple_choice = content == SourceContent::PollMultiple || content == SourceContent::QuizMultiple;
    result.revision = 1;
    result.my_choices = std::vector<int>{};
    result.can_close = !forwarded;
    if (content == SourceContent::QuizSingle || content == SourceContent::QuizMultiple) {
        result.quiz = true;
        result.revoting = false;
        result.correct_options = result.multiple_choice ? std::vector<int>{0, 1} : std::vector<int>{1};
        result.explanation = "Original answer feedback";
    }
    return result;
}

bool contact_content(SourceContent content) {
    return content == SourceContent::Contact || content == SourceContent::ContactVcard
        || content == SourceContent::RawVcard || content == SourceContent::ContactRedacted;
}

backend::ContactCard contact_metadata(SourceContent content) {
    const bool raw = content == SourceContent::RawVcard || content == SourceContent::ContactRedacted;
    return {raw ? "" : "u_bob", "Shared Contact", raw ? "" : "bob",
        content == SourceContent::Contact || content == SourceContent::ContactRedacted
            ? "" : "BEGIN:VCARD\r\nVERSION:3.0\r\nUID:u_bob\r\nEND:VCARD"};
}

void attachment_metadata(backend::MessageResult& message, SourceContent content) {
    if (content == SourceContent::StickerWebp || content == SourceContent::StickerTgs
            || content == SourceContent::StickerWebm) {
        const auto format = content == SourceContent::StickerWebp ? media::StickerFormat::Webp
            : content == SourceContent::StickerTgs ? media::StickerFormat::Tgs : media::StickerFormat::Webm;
        message.filename = "original-sticker." + std::string(media::sticker_format_name(format));
        message.mime_type = media::sticker_mime(format);
        message.size_bytes = 3;
        message.document_media = media::DocumentMedia{media::DocumentMediaKind::Sticker, 64, 64,
            format == media::StickerFormat::Webp ? 0 : 1000,
            media::StickerDocument{format, media::StickerSetKind::Regular, "owned sticker", "owned-set"}};
        return;
    }
    message.filename = content == SourceContent::Photo ? "owned.png"
        : content == SourceContent::PhotoAsFile ? "as-file.png"
        : content == SourceContent::VideoAsFile ? "as-file.mp4"
        : content == SourceContent::VideoNote ? "original-round.mp4"
        : content == SourceContent::Video ? "ordinary-video.mp4"
        : content == SourceContent::Gif ? "ordinary-animation.gif"
        : content == SourceContent::Gifv ? "ordinary-animation.mp4"
        : content == SourceContent::Voice ? "original-voice.wav"
        : content == SourceContent::Music || content == SourceContent::RegularAudio ? "original-track.wav" : "owned.txt";
    message.mime_type = content == SourceContent::Photo || content == SourceContent::PhotoAsFile ? "image/png"
        : content == SourceContent::Voice || content == SourceContent::Music
            || content == SourceContent::RegularAudio ? "audio/wav"
        : content == SourceContent::Gif ? "image/gif"
        : content == SourceContent::VideoAsFile || content == SourceContent::Video || content == SourceContent::VideoNote
            || content == SourceContent::Gifv ? "video/mp4" : "text/plain";
    message.size_bytes = 3;
    if (content == SourceContent::ExplicitFile || content == SourceContent::PhotoAsFile
            || content == SourceContent::VideoAsFile) {
        message.document_media = media::DocumentMedia{media::DocumentMediaKind::File, 64, 48, 1000};
    } else if (content == SourceContent::Music || content == SourceContent::RegularAudio) {
        message.document_media = media::DocumentMedia{content == SourceContent::Music
            ? media::DocumentMediaKind::Music : media::DocumentMediaKind::Regular, 0, 0, 1000};
    } else if (content == SourceContent::Voice) {
        message.document_media = media::DocumentMedia{media::DocumentMediaKind::Voice, 0, 0, 1000};
    } else if (content == SourceContent::VideoNote) {
        message.document_media = media::DocumentMedia{media::DocumentMediaKind::VideoNote, 64, 64, 1000};
    } else if (content == SourceContent::Video) {
        message.document_media = media::DocumentMedia{media::DocumentMediaKind::Regular, 128, 72, 1000};
    } else if (content == SourceContent::Gif || content == SourceContent::Gifv) {
        message.document_media = content == SourceContent::Gif
            ? media::DocumentMedia{media::DocumentMediaKind::Animation, 16, 8, 0}
            : media::DocumentMedia{media::DocumentMediaKind::Animation, 64, 48, 1000};
    }
}

chat::ChatStore source_store(SourceContent content = SourceContent::Text) {
    auto store = owned_store();
    for (int index = 0; index != 2; ++index) {
        backend::MessageResult message;
        message.ok = true;
        message.conversation_id = source;
        message.message_id = "msg_source_" + std::to_string(index);
        message.sender_user_id = "u_bob";
        message.text = "Original source text";
        message.created_at_ms = 1000 + index;
        message.formatting.spans.push_back({0, 8, "**"});
        if (contact_content(content)) {
            message.contact_card = contact_metadata(content);
            message.formatting = {};
        } else if (poll_content(content)) {
            message.poll = poll_metadata(content);
            message.formatting = {};
        } else if (content != SourceContent::Text) {
            message.attachment_id = "fixture-photo-" + std::to_string(index);
            attachment_metadata(message, content);
            if (content == SourceContent::Photo) {
                message.grouped_id = "media_group_" + std::string(32, 'a');
            }
        }
        store.apply_sent_message(source, message);
    }
    return store;
}

backend::MessageResult acknowledgement(
        const chat::PendingMessageForward& intent, SourceContent content = SourceContent::Text) {
    backend::MessageResult result;
    result.ok = true;
    result.message_id = "msg_forwarded";
    result.conversation_id = intent.conversation_id;
    result.sender_user_id = intent.sender_user_id;
    result.request_id = intent.request_id;
    result.created_at_ms = 2000;
    result.silent = intent.options.silent;
    result.text = "Original source text";
    if (!intent.options.drop_author) {
        result.forwarded_from_message_id = intent.source_message_id;
        result.forwarded_from_conversation_id = intent.source_conversation_id;
        result.forwarded_from_sender_user_id = "u_bob";
    }
    if (contact_content(content)) {
        result.contact_card = contact_metadata(content);
    } else if (poll_content(content)) {
        result.poll = poll_metadata(content, true);
    } else if (content != SourceContent::Text) {
        result.attachment_id = "forwarded-photo";
        attachment_metadata(result, content);
        if (intent.options.drop_media_captions) {
            result.text.clear();
        }
    }
    return result;
}

void verify_scheduled_state() {
    constexpr auto due = 2000000000000LL;
    for (const auto content : {SourceContent::Text, SourceContent::Photo}) {
        for (const bool silent : {false, true}) {
            for (const int current : {0, 1, 2}) {
                auto store = source_store(content);
                backend::MessageResult previous;
                previous.ok = true;
                previous.conversation_id = target;
                previous.message_id = "msg_previous";
                previous.sender_user_id = "u_alice";
                previous.text = "Previous ordinary message";
                previous.created_at_ms = 2000;
                store.apply_sent_message(target, previous);
                const backend::MessageForwardOptions options{false, false, silent, due};
                const auto original = store.add_pending_message_forward(source, "msg_source_0", target, options);
                require(original && original->options == options, "Scheduled scalar original was not captured");
                const auto* pending = row(store, target, original->local_message_id);
                require(pending && !pending->scheduled && !pending->scheduled_at_ms
                    && pending->delivery_state == "pending", "Unconfirmed schedule lost its ordinary retry row");
                const auto encoded = snapshot(store);
                auto restored = owned_store();
                std::istringstream input(encoded);
                require(restored.load_from_stream(input)
                    && restored.pending_message_forward(target, original->local_message_id) == original,
                    "Protected scheduled original changed across reload");
                require(restored.fail_pending_message_forward(*original, "transport_error")
                    && row(restored, target, original->local_message_id)->delivery_state == "failed"
                    && restored.retry_pending_message_forward(target, original->local_message_id) == original,
                    "Scheduled failure/retry changed original key or time");
                auto result = acknowledgement(*original, content);
                result.scheduled = true;
                result.scheduled_at_ms = due;
                result.created_at_ms = due;
                const auto retained = snapshot(restored);
                for (const auto& change : std::vector<std::function<void(backend::MessageResult&)>>{
                        [](auto& value) { ++value.scheduled_at_ms; ++value.created_at_ms; },
                        [](auto& value) { value.scheduled = false; },
                        [](auto& value) { value.replayed = true; value.scheduled_at_ms = -1; },
                        [](auto& value) { value.schedule_repeat_period = 86400; }}) {
                    auto bad = result;
                    change(bad);
                    require(!restored.resolve_pending_message_forward(*original, bad)
                        && snapshot(restored) == retained, "Malformed scheduled receipt partly settled original");
                }
                if (current == 1) {
                    result.replayed = true;
                    result.scheduled_at_ms += 5000;
                    result.created_at_ms = result.scheduled_at_ms;
                } else if (current == 2) {
                    result.replayed = true;
                    result.scheduled = false;
                    result.scheduled_at_ms = 0;
                    result.created_at_ms = 5000;
                }
                require(restored.resolve_pending_message_forward(*original, result)
                    && !restored.pending_message_forward(target, original->local_message_id),
                    "Scheduled original did not settle current receipt");
                const auto* settled = row(restored, target, result.message_id);
                require(settled && settled->scheduled == result.scheduled
                    && settled->scheduled_at_ms == result.scheduled_at_ms,
                    "Current scheduled/released canonical state was lost");
                for (const auto& peer : restored.conversation_view()) {
                    if (peer.conversation_id == target) {
                        require(peer.last_message_id == (current == 2 ? result.message_id : previous.message_id),
                            "Queued future message advanced ordinary conversation summary");
                    }
                }
                for (const auto& replacement : {std::string("true"), std::string("0"),
                        std::string("-1"), std::string("2000000000000.5"), std::string("253402300800000")}) {
                    auto corrupt = encoded;
                    const auto at = corrupt.find("\"scheduled_at_ms\":" + std::to_string(due));
                    require(at != std::string::npos, "Original date field was not serialized");
                    corrupt.replace(at, std::string("\"scheduled_at_ms\":" + std::to_string(due)).size(),
                        "\"scheduled_at_ms\":" + replacement);
                    auto protected_store = owned_store();
                    const auto before = snapshot(protected_store);
                    std::istringstream invalid(corrupt);
                    require(!protected_store.load_from_stream(invalid) && snapshot(protected_store) == before,
                        "Malformed original date changed protected state");
                }
            }
        }
    }
    auto comments = source_store();
    const auto local = comments.add_pending_text_send(target, "Retained original comment");
    const auto comment = comments.pending_text_send(target, local);
    const auto before = snapshot(comments);
    require(comment && !comments.add_pending_message_forward(source, "msg_source_0", target,
        {false, false, false, due}, comment) && snapshot(comments) == before,
        "Unsupported scheduled linked comment created partial forward");
    std::cout << "[ok] scheduled scalar immutable cache/retry/current receipt/summary/type bounds\n";
}

void verify_state() {
    int executions = 0;
    for (const auto content : {SourceContent::Text, SourceContent::Photo, SourceContent::File,
            SourceContent::ExplicitFile, SourceContent::PhotoAsFile, SourceContent::VideoAsFile,
            SourceContent::Video, SourceContent::Gif, SourceContent::Gifv, SourceContent::Voice,
            SourceContent::Music, SourceContent::RegularAudio, SourceContent::VideoNote,
            SourceContent::StickerWebp, SourceContent::StickerTgs, SourceContent::StickerWebm,
            SourceContent::Contact, SourceContent::ContactVcard, SourceContent::RawVcard,
            SourceContent::ContactRedacted, SourceContent::PollSingle, SourceContent::PollMultiple,
            SourceContent::QuizSingle, SourceContent::QuizMultiple}) {
        for (const auto flags : {backend::MessageForwardOptions{}, backend::MessageForwardOptions{true, false},
                backend::MessageForwardOptions{true, true}, backend::MessageForwardOptions{false, false, true},
                backend::MessageForwardOptions{true, false, true}, backend::MessageForwardOptions{true, true, true}}) {
            auto store = source_store(content);
            const auto original = store.add_pending_message_forward(source, "msg_source_0", target, flags);
            require(original && chat::valid_pending_message_forward(*original), "Original scalar reference refused");
            const auto local = original->local_message_id;
            require(row(store, target, local)->silent == flags.silent,
                "Pending scalar lost original silent choice");
            require(row(store, target, local)->forwarded_from_sender_user_id == "u_bob",
                "Pending scalar source author preview was not retained");
            if (poll_content(content)) {
                require(row(store, target, local)->poll && row(store, target, local)->poll->can_close == false
                    && row(store, source, "msg_source_0")->poll->can_close == true,
                    "Pending poll copy retained creator authority or changed its source");
            }
            require(!store.pending_text_send(target, local) && !store.pending_attachment_send(target, local)
                && !store.pending_photo_album_forward(target, local), "Scalar reference became an ordinary send/group");
            const auto initial = snapshot(store);
            store.resolve_pending_message(target, local, acknowledgement(*original, content));
            require(snapshot(store) == initial, "Generic settlement bypassed original scalar intent");
            require(store.fail_pending_message_forward(*original, "Owned loss"), "Scalar failure refused");
            auto restored = owned_store();
            std::istringstream input(snapshot(store));
            std::string load_error;
            const bool loaded = restored.load_from_stream(input, &load_error);
            require(loaded, load_error.c_str());
            const auto retry = restored.retry_pending_message_forward(target, local);
            require(retry && *retry == *original, "Retry changed original scalar references/options/key");
            require(row(restored, target, local)->forwarded_from_sender_user_id == "u_bob",
                "Pending scalar reload lost original source author preview");
            require(row(restored, target, local)->document_media == row(store, target, local)->document_media,
                "Original File presentation metadata changed across restart");
            restored.apply_message_deleted(source, "msg_source_0");
            require(restored.pending_message_forward(target, local) == original, "Source deletion rewrote original intent");
            auto receipt = acknowledgement(*original, content);
            const auto retained = snapshot(restored);
            const std::vector<std::function<void(backend::MessageResult&)>> invalid{
                [](auto& value) { value.request_id = "foreign"; },
                [](auto& value) { value.sender_user_id = "u_bob"; },
                [](auto& value) { value.conversation_id = "foreign"; },
                [](auto& value) { value.message_id = "local_fake"; },
                [](auto& value) { value.created_at_ms = 0; },
                [](auto& value) { value.silent = !value.silent; },
                [](auto& value) { value.grouped_id = "media_group_" + std::string(32, 'b'); },
            };
            for (const auto& change : invalid) {
                auto bad = receipt;
                change(bad);
                require(!restored.resolve_pending_message_forward(*original, bad) && snapshot(restored) == retained,
                    "Malformed scalar receipt partially published");
            }
            auto foreign = *original;
            foreign.source_message_id = "foreign-source";
            require(!restored.resolve_pending_message_forward(foreign, receipt), "Replaced scalar intent accepted");
            restored.apply_sent_message(target, receipt);
            if (!contact_content(content) && !poll_content(content)) {
                restored.apply_message_edited(target, receipt.message_id, "Newer canonical edit");
            }
            receipt.replayed = true;
            require(restored.resolve_pending_message_forward(*original, receipt)
                && !row(restored, target, local)
                && row(restored, target, receipt.message_id)->text
                    == (contact_content(content) || poll_content(content) ? "Original source text" : "Newer canonical edit"),
                "Scalar receipt overwrote current facts or retained placeholder");
            require(!restored.resolve_pending_message_forward(*original, receipt), "Late scalar receipt applied twice");
            auto removed = source_store(content);
            const auto pending = removed.add_pending_message_forward(source, "msg_source_0", target, flags);
            removed.apply_message_deleted(target, pending->local_message_id);
            require(!removed.pending_message_forward(target, pending->local_message_id)
                && !removed.resolve_pending_message_forward(*pending, acknowledgement(*pending, content)),
                "Removed scalar reference was resurrected");
            ++executions;
        }
    }
    auto store = source_store(SourceContent::Photo);
    const auto local = store.add_pending_text_send(target, "One original comment");
    const auto comment = store.pending_text_send(target, local);
    require(comment.has_value(), "Original comment missing");
    const auto scalar = store.add_pending_message_forward(source, "msg_source_0", target, {}, comment);
    const auto group = store.add_pending_photo_album_forward(source, {"msg_source_0", "msg_source_1"}, target, {}, *comment);
    require(scalar && group && !store.message_forward_ready(*scalar) && !store.photo_album_forward_ready(*group),
        "Mixed references did not share original comment gate");
    store.apply_message_deleted(target, scalar->local_message_id);
    require(store.pending_text_send(target, local).has_value(), "Removing scalar consumed surviving group's comment");
    const auto second = store.add_pending_message_forward(source, "msg_source_1", target, {}, comment);
    auto ack = acknowledgement(*second);
    ack.message_id = "msg_comment";
    ack.request_id = comment->request_id;
    ack.text = comment->text;
    ack.forwarded_from_conversation_id.clear();
    ack.forwarded_from_message_id.clear();
    ack.forwarded_from_sender_user_id.clear();
    store.resolve_pending_message(target, local, ack);
    require(store.message_forward_ready(*second) && store.photo_album_forward_ready(*group)
        && !store.pending_text_send(target, local), "Shared comment confirmation did not ready both operations");
    require(store.resolve_pending_message_forward(*second, acknowledgement(*second, SourceContent::Photo)), "Ready scalar did not settle");
    auto empty = owned_store();
    chat::MessageForwardSourceSnapshot preview{scope, "u_alice", source, {*row(store, source, "msg_source_0")}};
    require(empty.add_pending_message_forward(preview, target).has_value()
        && std::none_of(empty.conversation_view().begin(), empty.conversation_view().end(),
            [](const auto& peer) { return peer.conversation_id == source; }), "Snapshot imported canonical source history");
    auto stale = source_store(SourceContent::Photo);
    stale.apply_message_deleted(source, "msg_source_0");
    const auto before_stale = snapshot(stale);
    require(!stale.add_pending_message_forward(preview, target) && snapshot(stale) == before_stale,
        "Stale independent preview defeated canonical deletion");
    auto foreign_preview = preview;
    foreign_preview.actor_user_id = "u_bob";
    require(!empty.add_pending_message_forward(foreign_preview, target), "Foreign preview actor admitted");
    foreign_preview = preview;
    foreign_preview.account_scope = "foreign-scope";
    require(!empty.add_pending_message_forward(foreign_preview, target), "Foreign preview scope admitted");
    auto pending_store = source_store();
    const auto pending = pending_store.add_pending_message_forward(source, "msg_source_0", target);
    require(pending && !pending_store.retry_pending_message_forward(target, pending->local_message_id),
        "Pending scalar operation was concurrently retried");
    auto alias = pending_store.fork_view();
    require(pending_store.fail_pending_message_forward(*pending, "Owned loss")
        && alias.retry_pending_message_forward(target, pending->local_message_id).has_value()
        && !pending_store.retry_pending_message_forward(target, pending->local_message_id),
        "Shared scalar retry applied twice");
    auto cancelled = source_store(SourceContent::Photo);
    const auto original_text = cancelled.add_pending_text_send(target, "One cancel comment");
    const auto original_comment = cancelled.pending_text_send(target, original_text);
    const auto one = cancelled.add_pending_message_forward(source, "msg_source_0", target, {}, original_comment);
    const auto two = cancelled.add_pending_message_forward(source, "msg_source_1", target, {}, original_comment);
    require(one && two, "Shared scalar cancellation setup failed");
    cancelled.apply_message_deleted(target, one->local_message_id);
    require(cancelled.pending_text_send(target, original_text).has_value(), "One scalar removed shared comment");
    cancelled.apply_message_deleted(target, original_text);
    require(!cancelled.pending_message_forward(target, two->local_message_id), "Comment Remove left scalar dependent");
    const auto files = source_store(SourceContent::File);
    const auto file = *row(files, source, "msg_source_0");
    const std::vector<std::function<void(chat::Message&)>> invalid_files{
        [](auto& value) { value.attachment_id = "pending"; },
        [](auto& value) { value.attachment_id.push_back('\0'); },
        [](auto& value) { value.filename.clear(); },
        [](auto& value) { value.filename.push_back('\0'); },
        [](auto& value) { value.mime_type.clear(); },
        [](auto& value) { value.mime_type.push_back('\0'); },
        [](auto& value) { value.size_bytes = 0; },
        [](auto& value) { value.size_bytes = backend::attachment_upload_max_bytes + 1; },
        [](auto& value) { value.grouped_id = "media_group_" + std::string(32, 'a'); },
    };
    for (const auto& change : invalid_files) {
        auto invalid = file;
        change(invalid);
        auto empty = owned_store();
        const auto before = snapshot(empty);
        const chat::MessageForwardSourceSnapshot preview{scope, "u_alice", source, {invalid}};
        require(!empty.add_pending_message_forward(preview, target) && snapshot(empty) == before,
            "Malformed ordinary file reference partially admitted");
    }
    for (const auto mime : {"text/plain", "application/octet-stream", "application/pdf"}) {
        auto boundary = file;
        boundary.mime_type = mime;
        boundary.size_bytes = backend::attachment_upload_max_bytes;
        auto empty = owned_store();
        const chat::MessageForwardSourceSnapshot preview{scope, "u_alice", source, {boundary}};
        const auto intent = empty.add_pending_message_forward(preview, target);
        require(intent.has_value(), "Established ordinary file metadata size limit changed");
        auto receipt = acknowledgement(*intent, SourceContent::File);
        receipt.mime_type = mime;
        receipt.size_bytes = boundary.size_bytes;
        const auto before = snapshot(empty);
        auto malformed = receipt;
        malformed.size_bytes = backend::attachment_upload_max_bytes + 1;
        require(!empty.resolve_pending_message_forward(*intent, malformed) && snapshot(empty) == before,
            "Oversized ordinary file receipt published");
        require(empty.resolve_pending_message_forward(*intent, receipt), "Ordinary file receipt refused");
    }
    for (const auto content : {SourceContent::ExplicitFile, SourceContent::PhotoAsFile,
            SourceContent::VideoAsFile, SourceContent::Video, SourceContent::Gif, SourceContent::Gifv, SourceContent::Voice,
            SourceContent::Music, SourceContent::RegularAudio, SourceContent::VideoNote,
            SourceContent::StickerWebp, SourceContent::StickerTgs, SourceContent::StickerWebm}) {
        const auto source_rows = source_store(content);
        const auto original = *row(source_rows, source, "msg_source_0");
        const std::vector<std::function<void(chat::Message&)>> invalid_documents{
            [](auto& value) {
                value.document_media = media::DocumentMedia{media::DocumentMediaKind::Regular, 64, 64, 1000};
                value.mime_type = "application/pdf";
            },
            [](auto& value) { value.document_media->width = -1; },
            [](auto& value) {
                value.document_media->width = 1;
                value.document_media->height = 0;
            },
            [](auto& value) { value.document_media->duration_ms = -1; },
            [](auto& value) {
                value.document_media->duration_ms = media::maximum_document_duration_ms + 1;
            },
            [](auto& value) {
                value.document_media->sticker = media::StickerDocument{};
                value.document_media->sticker->text_color = true;
            },
            [](auto& value) { value.grouped_id = "media_group_" + std::string(32, 'a'); },
            [](auto& value) {
                value.attachment_id.clear();
                value.filename.clear();
                value.mime_type.clear();
                value.size_bytes = 0;
            },
        };
        for (const auto& change : invalid_documents) {
            auto invalid = original;
            change(invalid);
            auto empty = owned_store();
            const auto before = snapshot(empty);
            const chat::MessageForwardSourceSnapshot preview{scope, "u_alice", source, {invalid}};
            require(!empty.add_pending_message_forward(preview, target) && snapshot(empty) == before,
                "Malformed/other-kind/grouped/attachmentless File metadata admitted");
        }
        auto maximum = original;
        maximum.size_bytes = media::is_sticker(maximum.document_media, maximum.mime_type)
            ? media::maximum_sticker_bytes : backend::attachment_upload_max_bytes;
        auto empty = owned_store();
        const chat::MessageForwardSourceSnapshot preview{scope, "u_alice", source, {maximum}};
        const auto intent = empty.add_pending_message_forward(preview, target);
        require(intent && row(empty, target, intent->local_message_id)->document_media == maximum.document_media,
            "Valid File metadata/size boundary lost its presentation");
    }
    const auto video = *row(source_store(SourceContent::Video), source, "msg_source_0");
    for (const auto* mime : {"video/webm", "image/png", "application/octet-stream"}) {
        auto wrong_mime = video;
        wrong_mime.mime_type = mime;
        auto empty = owned_store();
        const auto before = snapshot(empty);
        const chat::MessageForwardSourceSnapshot preview{scope, "u_alice", source, {wrong_mime}};
        require(!empty.add_pending_message_forward(preview, target) && snapshot(empty) == before,
            "Unsupported Regular document MIME admitted");
    }
    auto unknown_details = video;
    unknown_details.document_media = media::DocumentMedia{media::DocumentMediaKind::Regular, 0, 0, 0};
    auto unknown_store = owned_store();
    const chat::MessageForwardSourceSnapshot unknown_preview{scope, "u_alice", source, {unknown_details}};
    require(unknown_store.add_pending_message_forward(unknown_preview, target).has_value(),
        "Valid unknown video details lost original reference admission");
    for (const auto content : {SourceContent::Gif, SourceContent::Gifv}) {
        const auto original = *row(source_store(content), source, "msg_source_0");
        for (const auto* mime : {"image/png", "video/webm", "audio/mpeg"}) {
            auto invalid = original;
            invalid.mime_type = mime;
            auto empty = owned_store();
            const auto before = snapshot(empty);
            const chat::MessageForwardSourceSnapshot preview{scope, "u_alice", source, {invalid}};
            require(!empty.add_pending_message_forward(preview, target) && snapshot(empty) == before,
                "Unsupported Animation document MIME admitted");
        }
        auto unknown = original;
        unknown.document_media = media::DocumentMedia{media::DocumentMediaKind::Animation, 0, 0, 0};
        auto empty = owned_store();
        const chat::MessageForwardSourceSnapshot preview{scope, "u_alice", source, {unknown}};
        require(empty.add_pending_message_forward(preview, target).has_value(),
            "Valid unknown Animation details lost original reference admission");
    }
    const auto voice = *row(source_store(SourceContent::Voice), source, "msg_source_0");
    for (const auto* mime : {"video/mp4", "image/png", "application/octet-stream"}) {
        auto invalid = voice;
        invalid.mime_type = mime;
        auto empty = owned_store();
        const auto before = snapshot(empty);
        const chat::MessageForwardSourceSnapshot preview{scope, "u_alice", source, {invalid}};
        require(!empty.add_pending_message_forward(preview, target) && snapshot(empty) == before,
            "Unsupported Voice document MIME admitted");
    }
    for (const auto content : {SourceContent::StickerWebp, SourceContent::StickerTgs, SourceContent::StickerWebm}) {
        const auto original = *row(source_store(content), source, "msg_source_0");
        for (const auto bytes : {media::maximum_sticker_bytes, media::maximum_sticker_bytes + 1}) {
            auto candidate = original;
            candidate.size_bytes = bytes;
            auto store = owned_store();
            const auto before = snapshot(store);
            const chat::MessageForwardSourceSnapshot preview{scope, "u_alice", source, {candidate}};
            const auto admitted = store.add_pending_message_forward(preview, target);
            require(bool(admitted) == (bytes == media::maximum_sticker_bytes), "Sticker byte boundary changed");
            require(admitted || snapshot(store) == before, "Rejected oversized Sticker mutated state");
        }
        auto invalid = original;
        invalid.mime_type = "application/octet-stream";
        auto store = owned_store();
        const auto before = snapshot(store);
        const chat::MessageForwardSourceSnapshot preview{scope, "u_alice", source, {invalid}};
        require(!store.add_pending_message_forward(preview, target) && snapshot(store) == before,
            "Mismatched Sticker MIME admitted");
    }
    const auto video_note = *row(source_store(SourceContent::VideoNote), source, "msg_source_0");
    for (const auto* mime : {"video/webm", "audio/wav", "image/png"}) {
        auto invalid = video_note;
        invalid.mime_type = mime;
        auto empty = owned_store();
        const auto before = snapshot(empty);
        const chat::MessageForwardSourceSnapshot preview{scope, "u_alice", source, {invalid}};
        require(!empty.add_pending_message_forward(preview, target) && snapshot(empty) == before,
            "Unsupported VideoNote MIME admitted");
    }
    auto nonsquare = video_note;
    nonsquare.document_media->width = 128;
    auto nonsquare_store = owned_store();
    const chat::MessageForwardSourceSnapshot nonsquare_preview{scope, "u_alice", source, {nonsquare}};
    require(!nonsquare_store.add_pending_message_forward(nonsquare_preview, target),
        "Nonsquare VideoNote metadata admitted");
    auto ordinary_png = *row(source_store(SourceContent::Photo), source, "msg_source_0");
    ordinary_png.size_bytes = media::photo_max_bytes + 1;
    auto empty_png = owned_store();
    const chat::MessageForwardSourceSnapshot oversized_png{scope, "u_alice", source, {ordinary_png}};
    require(!empty_png.add_pending_message_forward(oversized_png, target), "Ordinary PNG photo limit changed");
    for (const auto content : {SourceContent::Contact, SourceContent::ContactVcard, SourceContent::RawVcard,
            SourceContent::ContactRedacted}) {
        auto contacts = source_store(content);
        const auto pending = contacts.add_pending_message_forward(source, "msg_source_0", target, {});
        require(pending.has_value(), "Canonical contact source refused");
        const auto retained = snapshot(contacts);
        std::vector<std::function<void(backend::MessageResult&)>> changes{
            [](auto& value) { value.contact_card.reset(); },
            [](auto& value) { value.contact_card->user_id = "u_other"; },
            [](auto& value) { value.contact_card->display_name = "Other name"; },
            [](auto& value) { value.contact_card->username = "other"; },
            [](auto& value) { value.contact_card->vcard += "\r\nNOTE:changed"; },
            [](auto& value) { value.text = "Changed raw label"; },
            [](auto& value) { value.formatting.spans.push_back({0, 1, "**"}); },
            [](auto& value) { value.attachment_id = "unexpected"; },
        };
        if (!contact_metadata(content).vcard.empty()) {
            changes.push_back([](auto& value) { value.contact_card->vcard.clear(); });
        }
        for (const auto& change : changes) {
            auto malformed = acknowledgement(*pending, content);
            change(malformed);
            require(!contacts.resolve_pending_message_forward(*pending, malformed) && snapshot(contacts) == retained,
                "Changed immutable contact receipt published or consumed the original intent");
        }
        require(contacts.resolve_pending_message_forward(*pending, acknowledgement(*pending, content)),
            "Unchanged contact receipt did not recover");
    }
    for (const auto content : {SourceContent::PollSingle, SourceContent::PollMultiple}) {
        auto polls = source_store(content);
        const auto pending = polls.add_pending_message_forward(source, "msg_source_0", target, {});
        require(pending.has_value(), "Canonical plain poll source refused");
        const auto retained = snapshot(polls);
        const std::vector<std::function<void(backend::MessageResult&)>> changes{
            [](auto& value) { value.poll.reset(); },
            [](auto& value) { value.poll->options[0].text = "Changed definition"; },
            [](auto& value) { value.poll->multiple_choice = !value.poll->multiple_choice; },
            [](auto& value) { value.poll->can_close = true; },
            [](auto& value) { value.poll->revision = 0; },
            [](auto& value) { value.poll->options[0].vote_count = -1; },
            [](auto& value) { value.poll->my_choices = std::vector<int>{0, 0}; },
            [](auto& value) { value.poll->description = "Configured poll"; },
            [](auto& value) { value.text = "Changed question"; },
            [](auto& value) { value.attachment_id = "unexpected"; },
        };
        for (const auto& change : changes) {
            auto invalid = acknowledgement(*pending, content);
            change(invalid);
            require(!polls.resolve_pending_message_forward(*pending, invalid) && snapshot(polls) == retained,
                "Changed poll definition/authority consumed the original intent");
        }
        auto advanced = acknowledgement(*pending, content);
        advanced.poll->revision = 3;
        advanced.poll->closed = true;
        advanced.poll->total_voters = 1;
        advanced.poll->options[1].vote_count = 1;
        advanced.poll->my_choices = std::vector<int>{1};
        require(polls.resolve_pending_message_forward(*pending, advanced)
            && row(polls, target, advanced.message_id)->poll->closed
            && row(polls, target, advanced.message_id)->poll->total_voters == 1,
            "Canonical shared poll progress was frozen at the captured snapshot");
        auto closed_source = source_store(content);
        auto closed_message = acknowledgement(*pending, content);
        closed_message.conversation_id = source;
        closed_message.message_id = "msg_closed_source";
        closed_message.sender_user_id = "u_bob";
        closed_message.poll->closed = true;
        closed_source.apply_sent_message(source, closed_message);
        const auto closed_pending = closed_source.add_pending_message_forward(source, closed_message.message_id, target, {});
        require(closed_pending.has_value(), "Closed ordinary poll could not be forwarded");
        auto reopened = acknowledgement(*closed_pending, content);
        require(!closed_source.resolve_pending_message_forward(*closed_pending, reopened),
            "Closed poll replay reopened the captured poll");
    }
    for (const auto content : {SourceContent::QuizSingle, SourceContent::QuizMultiple}) {
        auto quizzes = source_store(content);
        const auto pending = quizzes.add_pending_message_forward(source, "msg_source_0", target, {});
        require(pending.has_value(), "Canonical quiz original refused");
        const auto before = snapshot(quizzes);
        const std::vector<std::function<void(backend::MessageResult&)>> changes{
            [](auto& value) { value.poll->correct_options = {0}; },
            [](auto& value) { value.poll->explanation = "Changed feedback"; },
            [](auto& value) {
                value.poll->correct_options.clear();
                value.poll->explanation.clear();
            },
            [](auto& value) { value.poll->revoting = true; },
            [](auto& value) {
                value.poll->quiz = false;
                value.poll->correct_options.clear();
                value.poll->explanation.clear();
            },
        };
        for (const auto& change : changes) {
            auto receipt = acknowledgement(*pending, content);
            change(receipt);
            require(!quizzes.resolve_pending_message_forward(*pending, receipt) && snapshot(quizzes) == before,
                "Changed quiz policy or known feedback consumed the original intent");
        }
        require(quizzes.resolve_pending_message_forward(*pending, acknowledgement(*pending, content)),
            "Unchanged quiz feedback could not settle");
        auto hidden = *row(source_store(content), source, "msg_source_0");
        hidden.poll->correct_options.clear();
        hidden.poll->explanation.clear();
        hidden.poll->can_close = false;
        const chat::MessageForwardSourceSnapshot preview{scope, "u_alice", source, {hidden}};
        auto voter = owned_store();
        const auto hidden_pending = voter.add_pending_message_forward(preview, target);
        require(hidden_pending.has_value(), "Noncreator hidden quiz snapshot refused");
        auto revealed = acknowledgement(*hidden_pending, content);
        const auto hidden_before = snapshot(voter);
        require(!voter.resolve_pending_message_forward(*hidden_pending, revealed) && snapshot(voter) == hidden_before,
            "An unanswered open quiz disclosed hidden feedback in its receipt");
        revealed.poll->my_choices = std::vector<int>{1};
        revealed.poll->total_voters = 1;
        revealed.poll->options[1].vote_count = 1;
        revealed.poll->revision = 2;
        require(voter.resolve_pending_message_forward(*hidden_pending, revealed)
            && row(voter, target, revealed.message_id)->poll->explanation == "Original answer feedback",
            "Answered canonical quiz could not reveal its feedback");
        auto ended = owned_store();
        const auto ended_pending = ended.add_pending_message_forward(preview, target);
        require(ended_pending.has_value(), "Hidden quiz close fixture admission failed");
        auto closed = acknowledgement(*ended_pending, content);
        closed.poll->closed = true;
        closed.poll->revision = 2;
        require(ended.resolve_pending_message_forward(*ended_pending, closed),
            "Closed canonical quiz could not reveal its feedback");
    }
    for (const auto content : {SourceContent::QuizSingle, SourceContent::QuizMultiple}) {
        for (const bool known_feedback : {false, true}) {
            auto original = *row(source_store(content), source, "msg_source_0");
            original.poll->options[0].photo_attachment_id.assign(128, 'p');
            original.poll->options[1].photo_attachment_id = content == SourceContent::QuizMultiple
                ? "other-option-photo" : "";
            if (!known_feedback) {
                original.poll->correct_options.clear();
                original.poll->explanation.clear();
                original.poll->can_close = false;
            }
            const chat::MessageForwardSourceSnapshot preview{scope, "u_alice", source, {original}};
            auto photos = owned_store();
            const auto pending = photos.add_pending_message_forward(preview, target);
            require(pending.has_value(), "Quiz option-photo original refused");
            const auto retained = snapshot(photos);
            auto receipt = acknowledgement(*pending, content);
            for (std::size_t index = 0; index < original.poll->options.size(); ++index) {
                receipt.poll->options[index].photo_attachment_id = original.poll->options[index].photo_attachment_id;
            }
            if (!known_feedback) {
                require(!photos.resolve_pending_message_forward(*pending, receipt) && snapshot(photos) == retained,
                    "Unanswered photo quiz revealed unknown feedback");
                receipt.poll->my_choices = std::vector<int>{1};
                receipt.poll->total_voters = 1;
                receipt.poll->options[1].vote_count = 1;
                receipt.poll->revision = 2;
            }
            const std::vector<std::function<void(backend::PollSnapshot&)>> changes{
                [](auto& poll) { poll.options[0].photo_attachment_id = "different-photo"; },
                [](auto& poll) { poll.options[0].photo_attachment_id.clear(); },
                [](auto& poll) {
                    poll.options[1].photo_attachment_id = poll.options[0].photo_attachment_id;
                    poll.options[0].photo_attachment_id.clear();
                },
                [](auto& poll) { poll.can_close = true; },
                [](auto& poll) { poll.can_add_option = true; },
                [](auto& poll) { poll.explanation_photo_id.assign(129, 'f'); },
            };
            for (const auto& change : changes) {
                auto invalid = receipt;
                change(*invalid.poll);
                require(!photos.resolve_pending_message_forward(*pending, invalid) && snapshot(photos) == retained,
                    "Quiz photo mutation or copied authority consumed original intent");
            }
            if (known_feedback) {
                auto changed = receipt;
                changed.poll->correct_options = {0};
                require(!photos.resolve_pending_message_forward(*pending, changed) && snapshot(photos) == retained,
                    "Photo quiz changed known answer truth");
                changed = receipt;
                changed.poll->explanation = "Changed feedback";
                require(!photos.resolve_pending_message_forward(*pending, changed) && snapshot(photos) == retained,
                    "Photo quiz changed known answer feedback");
            }
            auto restored = owned_store();
            std::istringstream input(retained);
            require(restored.load_from_stream(input) && restored.resolve_pending_message_forward(*pending, receipt),
                "Quiz option-photo cache recovery failed");
            const auto* settled = row(restored, target, receipt.message_id);
            require(settled && settled->poll
                && settled->poll->options[0].photo_attachment_id == original.poll->options[0].photo_attachment_id
                && settled->poll->options[1].photo_attachment_id == original.poll->options[1].photo_attachment_id
                && settled->poll->correct_options == receipt.poll->correct_options
                && settled->poll->explanation == receipt.poll->explanation,
                "Quiz photos or canonical feedback changed during cache recovery");
            if (!known_feedback) {
                auto ended = owned_store();
                const auto ended_pending = ended.add_pending_message_forward(preview, target);
                require(ended_pending.has_value(), "Hidden photo quiz close fixture refused");
                auto closed = acknowledgement(*ended_pending, content);
                for (std::size_t index = 0; index < original.poll->options.size(); ++index) {
                    closed.poll->options[index].photo_attachment_id = original.poll->options[index].photo_attachment_id;
                }
                closed.poll->closed = true;
                closed.poll->revision = 2;
                closed.poll->my_choices = std::vector<int>{};
                closed.poll->total_voters = 0;
                closed.poll->options[1].vote_count = 0;
                require(ended.resolve_pending_message_forward(*ended_pending, closed),
                    "Closed photo quiz could not reveal canonical feedback");
            }
        }
    }
    for (const auto content : {SourceContent::PollSingle, SourceContent::PollMultiple,
            SourceContent::QuizSingle, SourceContent::QuizMultiple}) {
        for (const bool question_photo : {false, true}) {
            for (const bool known_feedback : {false, true}) {
                const bool quiz = content == SourceContent::QuizSingle || content == SourceContent::QuizMultiple;
                auto original = *row(source_store(content), source, "msg_source_0");
                original.formatting.spans.push_back({0, 8, "**"});
                if (question_photo) {
                    original.attachment_id.assign(128, 'q');
                    original.filename = "question.png";
                    original.mime_type = "image/png";
                    original.size_bytes = 70;
                }
                if (quiz) {
                    original.poll->options[0].photo_attachment_id = "option-photo";
                    if (known_feedback) {
                        original.poll->explanation_photo_id.assign(128, 'f');
                    } else {
                        original.poll->correct_options.clear();
                        original.poll->explanation.clear();
                        original.poll->can_close = false;
                    }
                }
                const chat::MessageForwardSourceSnapshot preview{scope, "u_alice", source, {original}};
                for (const bool drop_caption : {false, true}) {
                    auto media = owned_store();
                    const auto pending = media.add_pending_message_forward(preview, target, {true, drop_caption});
                    require(pending.has_value(), "Canonical poll question/feedback media original refused");
                    const auto* local = row(media, target, pending->local_message_id);
                    require(local && local->text == original.text
                        && local->formatting.spans.size() == original.formatting.spans.size()
                        && local->attachment_id == original.attachment_id,
                        "Media caption flag erased structured poll question/formatting/media");
                    const auto retained = snapshot(media);
                    auto receipt = acknowledgement(*pending, content);
                    receipt.formatting = original.formatting;
                    receipt.attachment_id = original.attachment_id;
                    receipt.filename = original.filename;
                    receipt.mime_type = original.mime_type;
                    receipt.size_bytes = original.size_bytes;
                    receipt.poll->options[0].photo_attachment_id = original.poll->options[0].photo_attachment_id;
                    if (quiz) {
                        receipt.poll->explanation_photo_id.assign(128, 'f');
                        if (!known_feedback) {
                            require(!media.resolve_pending_message_forward(*pending, receipt) && snapshot(media) == retained,
                                "Unanswered quiz disclosed feedback photo");
                            receipt.poll->my_choices = std::vector<int>{1};
                            receipt.poll->total_voters = 1;
                            receipt.poll->options[1].vote_count = 1;
                            receipt.poll->revision = 2;
                        }
                    }
                    std::vector<std::function<void(backend::MessageResult&)>> changes{
                        [](auto& value) { value.attachment_id = "different-question-photo"; },
                        [](auto& value) { value.filename = "different.png"; },
                        [](auto& value) { value.mime_type = "image/jpeg"; },
                        [](auto& value) { ++value.size_bytes; },
                        [](auto& value) { value.text.clear(); },
                        [](auto& value) { value.formatting = {}; },
                        [](auto& value) { value.poll->explanation_photo_id.assign(129, 'f'); },
                        [](auto& value) { value.poll->explanation_photo_id = std::string("bad\0id", 6); },
                        [](auto& value) { value.poll->can_close = true; },
                    };
                    if (question_photo) {
                        changes.push_back([](auto& value) { value.attachment_id.clear(); });
                    }
                    for (const auto& change : changes) {
                        auto bad = receipt;
                        change(bad);
                        require(!media.resolve_pending_message_forward(*pending, bad) && snapshot(media) == retained,
                            "Changed poll question media/formatting or malformed feedback consumed intent");
                    }
                    if (quiz && known_feedback) {
                        for (const auto& changed : {std::string(), std::string("replacement-feedback")}) {
                            auto bad = receipt;
                            bad.poll->explanation_photo_id = changed;
                            require(!media.resolve_pending_message_forward(*pending, bad) && snapshot(media) == retained,
                                "Known feedback photo was removed/replaced");
                        }
                    }
                    auto restored = owned_store();
                    std::istringstream input(retained);
                    require(restored.load_from_stream(input)
                        && restored.resolve_pending_message_forward(*pending, receipt),
                        "Canonical poll question/feedback media cache recovery failed");
                    const auto* settled = row(restored, target, receipt.message_id);
                    require(settled && settled->text == original.text && settled->attachment_id == original.attachment_id
                        && settled->poll->explanation_photo_id == receipt.poll->explanation_photo_id,
                        "Canonical question or feedback media changed on publication");
                    if (quiz && !known_feedback) {
                        auto ended = owned_store();
                        const auto ended_pending = ended.add_pending_message_forward(preview, target, {true, drop_caption});
                        require(ended_pending.has_value(), "Hidden feedback closure fixture refused");
                        auto closed = receipt;
                        closed.request_id = ended_pending->request_id;
                        closed.poll->closed = true;
                        closed.poll->my_choices = std::vector<int>{};
                        closed.poll->total_voters = 0;
                        closed.poll->options[1].vote_count = 0;
                        require(ended.resolve_pending_message_forward(*ended_pending, closed),
                            "Canonical closed quiz could not reveal feedback photo");
                    }
                }
                if (question_photo) {
                    const std::vector<std::function<void(chat::Message&)>> changes{
                        [](auto& value) { value.attachment_id = "pending"; },
                        [](auto& value) { value.attachment_id.assign(129, 'q'); },
                        [](auto& value) { value.attachment_id.push_back('\0'); },
                        [](auto& value) { value.filename.clear(); },
                        [](auto& value) { value.mime_type = "application/pdf"; },
                        [](auto& value) { value.size_bytes = 0; },
                        [](auto& value) { value.size_bytes = media::photo_max_bytes + 1; },
                        [](auto& value) { value.document_media = media::DocumentMedia{}; },
                        [](auto& value) { value.grouped_id = "media_group_" + std::string(32, 'a'); },
                    };
                    for (const auto& change : changes) {
                        auto invalid = preview;
                        change(invalid.messages[0]);
                        auto refused = owned_store();
                        const auto before = snapshot(refused);
                        require(!refused.add_pending_message_forward(invalid, target) && snapshot(refused) == before,
                            "Malformed or unsupported poll question media admitted");
                    }
                }
            }
        }
    }
    const auto plain_source = *row(source_store(SourceContent::PollSingle), source, "msg_source_0");
    const std::vector<std::function<void(backend::PollSnapshot&)>> configurations{
        [](auto& poll) { poll.description = "Configured description"; },
        [](auto& poll) { poll.revoting = false; },
        [](auto& poll) { poll.public_votes = true; },
        [](auto& poll) {
            poll.shuffle_options = true;
            poll.option_order = {1, 0};
        },
        [](auto& poll) { poll.close_at_ms = 1000; },
        [](auto& poll) {
            poll.close_at_ms = 1000;
            poll.results_hidden = true;
        },
        [](auto& poll) {
            poll.quiz = true;
            poll.correct_options = {1};
            poll.explanation = "Original answer feedback";
        },
        [](auto& poll) {
            poll.description = "Configured description";
            poll.revoting = false;
            poll.public_votes = true;
            poll.shuffle_options = true;
            poll.option_order = {1, 0};
            poll.close_at_ms = 1000;
            poll.results_hidden = true;
            poll.quiz = true;
            poll.correct_options = {1};
            poll.explanation = "Original answer feedback";
        },
    };
    for (const auto& configure : configurations) {
        auto original = plain_source;
        configure(*original.poll);
        const chat::MessageForwardSourceSnapshot preview{scope, "u_alice", source, {original}};
        auto configured = owned_store();
        const auto pending = configured.add_pending_message_forward(preview, target);
        require(pending.has_value(), "Fixed configured text poll original refused");
        const auto retained = snapshot(configured);
        const std::vector<std::function<void(backend::PollSnapshot&)>> changes{
            [](auto& poll) { poll.description += "Changed"; },
            [](auto& poll) { poll.revoting = !poll.revoting; },
            [](auto& poll) { poll.public_votes = !poll.public_votes; },
            [](auto& poll) { ++poll.close_at_ms; },
            [](auto& poll) { poll.shuffle_options = !poll.shuffle_options; poll.option_order.clear(); },
        };
        for (const auto& change : changes) {
            auto receipt = acknowledgement(*pending, SourceContent::PollSingle);
            receipt.poll = original.poll;
            receipt.poll->can_close = false;
            change(*receipt.poll);
            require(!configured.resolve_pending_message_forward(*pending, receipt)
                && snapshot(configured) == retained, "Changed fixed poll settings consumed original intent");
        }
        auto receipt = acknowledgement(*pending, SourceContent::PollSingle);
        receipt.poll = original.poll;
        receipt.poll->can_close = false;
        if (original.poll->results_hidden) {
            auto premature = receipt;
            premature.poll->results_hidden = false;
            require(!configured.resolve_pending_message_forward(*pending, premature)
                && snapshot(configured) == retained, "Open timed poll exposed hidden results");
            receipt.poll->closed = true;
            receipt.poll->results_hidden = false;
            ++receipt.poll->revision;
        }
        require(configured.resolve_pending_message_forward(*pending, receipt),
            "Canonical configured poll or timed result disclosure did not settle");
    }
    for (const bool shuffled : {false, true}) {
        for (const bool multiple : {false, true}) {
            for (const bool option_photo : {false, true}) {
                auto original = plain_source;
                original.poll->public_votes = true;
                original.poll->open_answers = true;
                original.poll->multiple_choice = multiple;
                original.poll->can_add_option = true;
                original.poll->shuffle_options = shuffled;
                original.poll->option_order = shuffled ? std::vector<int>{1, 0} : std::vector<int>{};
                if (option_photo) {
                    original.poll->options[0].photo_attachment_id.assign(128, 'p');
                }
                const chat::MessageForwardSourceSnapshot preview{scope, "u_alice", source, {original}};
                auto opened = owned_store();
                const auto pending = opened.add_pending_message_forward(preview, target);
                require(pending.has_value(), "Open poll original refused");
                require(row(opened, target, pending->local_message_id)->poll->can_add_option == false,
                    "Pending copy retained source append capability");
                const auto retained = snapshot(opened);
                auto receipt = acknowledgement(*pending, SourceContent::PollSingle);
                receipt.poll = original.poll;
                receipt.poll->can_close = false;
                receipt.poll->can_add_option = false;
                receipt.poll->options.push_back({"C", 0, {}});
                ++receipt.poll->revision;
                if (shuffled) {
                    receipt.poll->option_order = {1, 2, 0};
                }
                const std::vector<std::function<void(backend::PollSnapshot&)>> changes{
                    [](auto& poll) { poll.options[0].text = "Changed"; },
                    [](auto& poll) { poll.options[0].photo_attachment_id = "different-photo"; },
                    [](auto& poll) { poll.options.back().photo_attachment_id = "unexpected-new-photo"; },
                    [](auto& poll) { poll.revision = 1; },
                    [](auto& poll) { poll.options.resize(1); },
                    [](auto& poll) { poll.can_add_option = true; },
                    [](auto& poll) { poll.can_close = true; },
                    [](auto& poll) { poll.open_answers = false; },
                    [](auto& poll) { poll.options.resize(13, poll.options.back()); },
                };
                for (const auto& change : changes) {
                    auto invalid = receipt;
                    change(*invalid.poll);
                    require(!opened.resolve_pending_message_forward(*pending, invalid) && snapshot(opened) == retained,
                        "Invalid open poll growth consumed original intent");
                }
                if (option_photo) {
                    auto removed = receipt;
                    removed.poll->options[0].photo_attachment_id.clear();
                    require(!opened.resolve_pending_message_forward(*pending, removed) && snapshot(opened) == retained,
                        "Original option photo reference disappeared during recovery");
                    auto moved = removed;
                    moved.poll->options[1].photo_attachment_id = original.poll->options[0].photo_attachment_id;
                    require(!opened.resolve_pending_message_forward(*pending, moved) && snapshot(opened) == retained,
                        "Original option photo moved to a different choice");
                }
                if (shuffled) {
                    auto reordered = receipt;
                    reordered.poll->option_order = {0, 2, 1};
                    require(!opened.resolve_pending_message_forward(*pending, reordered) && snapshot(opened) == retained,
                        "Old viewer order changed during option growth");
                }
                auto restored = owned_store();
                std::istringstream input(retained);
                require(restored.load_from_stream(input), "Open poll pending cache reload failed");
                require(restored.resolve_pending_message_forward(*pending, receipt),
                    "Legitimate appended source option did not settle restored intent");
                const auto* settled = row(restored, target, receipt.message_id);
                require(settled && settled->poll
                    && settled->poll->options[0].photo_attachment_id == original.poll->options[0].photo_attachment_id
                    && settled->poll->options.back().photo_attachment_id.empty(),
                    "Original option photo reference or text-only tail changed after cache recovery");
                auto ended = original;
                ended.poll->closed = true;
                ended.poll->can_close = false;
                ended.poll->can_add_option = false;
                require(!backend::valid_forward_poll_progress(*ended.poll, *receipt.poll),
                    "Closed captured poll accepted new options");
            }
        }
    }
    for (const bool multiple : {false, true}) {
        auto original = plain_source;
        original.poll->multiple_choice = multiple;
        original.poll->options[0].photo_attachment_id = "owned-fixed-option-photo";
        const chat::MessageForwardSourceSnapshot preview{scope, "u_alice", source, {original}};
        auto fixed = owned_store();
        const auto pending = fixed.add_pending_message_forward(preview, target);
        require(pending.has_value(), "Fixed anonymous option-photo original refused");
        auto receipt = acknowledgement(*pending, SourceContent::PollSingle);
        receipt.poll = original.poll;
        receipt.poll->can_close = false;
        receipt.poll->can_add_option = false;
        auto restored = owned_store();
        std::istringstream input(snapshot(fixed));
        require(restored.load_from_stream(input) && restored.resolve_pending_message_forward(*pending, receipt),
            "Fixed option-photo original did not survive cache recovery");
        const auto* settled = row(restored, target, receipt.message_id);
        require(settled && settled->poll
            && settled->poll->options[0].photo_attachment_id == "owned-fixed-option-photo",
            "Fixed option-photo reference disappeared from the receipt");
    }
    const std::vector<std::function<void(chat::Message&)>> unsupported_polls{
        [](auto& value) { value.poll->description.assign(4097, 'x'); },
        [](auto& value) { value.poll->close_at_ms = -1; },
        [](auto& value) { value.poll->close_at_ms = 9007199254740992LL; },
        [](auto& value) { value.poll->results_hidden = true; },
        [](auto& value) { value.poll->correct_options = {0}; },
        [](auto& value) { value.poll->explanation = "Feedback"; },
        [](auto& value) { value.poll->open_answers = true; },
        [](auto& value) {
            value.poll->shuffle_options = true;
            value.poll->option_order = {0, 0};
        },
        [](auto& value) {
            value.poll->shuffle_options = true;
            value.poll->option_order = {1};
        },
        [](auto& value) { value.poll->option_order = {1, 0}; },
        [](auto& value) { value.poll->explanation_photo_id = "photo"; },
        [](auto& value) { value.poll->options[0].photo_attachment_id.assign(129, 'p'); },
        [](auto& value) { value.poll->options[0].photo_attachment_id = std::string("bad\0photo", 9); },
        [](auto& value) {
            value.poll->quiz = true;
            value.poll->explanation_photo_id = "answerless-feedback-photo";
        },
        [](auto& value) { value.poll->options.resize(1); },
        [](auto& value) { value.poll->options.resize(13, value.poll->options.front()); },
        [](auto& value) { value.poll->options[0].text.assign(401, 'x'); },
        [](auto& value) { value.text.clear(); },
        [](auto& value) { value.poll->total_voters = -1; },
        [](auto& value) { value.contact_card = contact_metadata(SourceContent::Contact); },
    };
    for (const auto& change : unsupported_polls) {
        auto invalid = plain_source;
        change(invalid);
        auto empty = owned_store();
        const auto before = snapshot(empty);
        const chat::MessageForwardSourceSnapshot preview{scope, "u_alice", source, {invalid}};
        require(!empty.add_pending_message_forward(preview, target) && snapshot(empty) == before,
            "Unsupported poll shape fell back to an ordinary text forward");
    }
    auto historical_poll = plain_source;
    historical_poll.text.assign(1100, 'x');
    historical_poll.formatting.spans.push_back({0, 6, "**"});
    auto historical_store = owned_store();
    const chat::MessageForwardSourceSnapshot historical_preview{scope, "u_alice", source, {historical_poll}};
    const auto historical_pending = historical_store.add_pending_message_forward(historical_preview, target);
    require(historical_pending.has_value(), "Creation length rejected a historical canonical poll question");
    auto historical_receipt = acknowledgement(*historical_pending, SourceContent::PollSingle);
    historical_receipt.text = historical_poll.text;
    historical_receipt.formatting = historical_poll.formatting;
    require(historical_store.resolve_pending_message_forward(*historical_pending, historical_receipt)
        && row(historical_store, target, historical_receipt.message_id)->text == historical_poll.text,
        "Historical poll question or formatting did not survive canonical settlement");
    auto ordinary_text = source_store();
    const auto text_pending = ordinary_text.add_pending_message_forward(source, "msg_source_0", target, {});
    auto injected_poll = acknowledgement(*text_pending);
    injected_poll.poll = poll_metadata(SourceContent::PollSingle, true);
    require(!ordinary_text.resolve_pending_message_forward(*text_pending, injected_poll)
        && ordinary_text.pending_message_forward(target, text_pending->local_message_id) == text_pending,
        "Ordinary text receipt introduced an unrelated poll");
    std::cout << "[ok] " << executions << " scalar text/PNG/file/explicit-File/video/Animation/Voice/Music/VideoNote/Sticker/Contact/Poll/options lifecycles, original-key restart, strict receipts, mixed shared comment and independent source snapshot\n";
}

void emit_fixtures(const char* directory) {
    const std::filesystem::path root(directory);
    require(std::filesystem::create_directories(root), "Owned scalar fixture directory already exists");
    for (const auto content : {SourceContent::Text, SourceContent::Photo, SourceContent::File,
            SourceContent::ExplicitFile, SourceContent::PhotoAsFile, SourceContent::VideoAsFile,
            SourceContent::Video, SourceContent::Gif, SourceContent::Gifv, SourceContent::Voice,
            SourceContent::Music, SourceContent::RegularAudio, SourceContent::VideoNote,
            SourceContent::StickerWebp, SourceContent::StickerTgs, SourceContent::StickerWebm,
            SourceContent::Contact, SourceContent::ContactVcard, SourceContent::RawVcard,
            SourceContent::ContactRedacted, SourceContent::PollSingle, SourceContent::PollMultiple,
            SourceContent::QuizSingle, SourceContent::QuizMultiple}) {
        auto store = source_store(content);
        const auto pending = store.add_pending_message_forward(source, "msg_source_0", target, {true, content != SourceContent::Text});
        const auto name = content == SourceContent::Text ? "text.json"
            : content == SourceContent::Photo ? "photo.json" : content == SourceContent::File ? "file.json"
            : content == SourceContent::ExplicitFile ? "explicit-file.json"
            : content == SourceContent::PhotoAsFile ? "photo-as-file.json"
            : content == SourceContent::VideoAsFile ? "video-as-file.json"
            : content == SourceContent::Gif ? "gif.json"
            : content == SourceContent::Gifv ? "gifv.json"
            : content == SourceContent::Voice ? "voice.json"
            : content == SourceContent::Music ? "music.json"
            : content == SourceContent::RegularAudio ? "regular-audio.json"
            : content == SourceContent::VideoNote ? "video-note.json"
            : content == SourceContent::StickerWebp ? "sticker-webp.json"
            : content == SourceContent::StickerTgs ? "sticker-tgs.json"
            : content == SourceContent::StickerWebm ? "sticker-webm.json"
            : content == SourceContent::Contact ? "contact.json"
            : content == SourceContent::ContactVcard ? "contact-vcard.json"
            : content == SourceContent::RawVcard ? "raw-vcard.json"
            : content == SourceContent::ContactRedacted ? "redacted-contact.json"
            : content == SourceContent::PollSingle ? "poll-single.json"
            : content == SourceContent::PollMultiple ? "poll-multiple.json"
            : content == SourceContent::QuizSingle ? "quiz-single.json"
            : content == SourceContent::QuizMultiple ? "quiz-multiple.json" : "video.json";
        require(pending && store.save_to_file((root / name).string()),
            "Scalar fixture emission failed");
    }
    auto silent = source_store();
    const auto original = silent.add_pending_message_forward(source, "msg_source_0", target, {false, false, true});
    require(original && silent.save_to_file((root / "silent-text.json").string()),
        "Silent scalar fixture emission failed");
}

void real_checks(int port, const std::string& mode, const char* cache_path, const char* manifest_path) {
    std::ifstream stream(manifest_path, std::ios::binary);
    std::ostringstream input;
    input << stream.rdbuf();
    telegram_like::client::transport::JsonValue manifest;
    require(telegram_like::client::transport::JsonParser(input.str()).parse(manifest) && manifest.is_object(),
        "Invalid owned scalar manifest");
    const auto& fields = *manifest.as_object();
    const auto text = [&](const char* key) { return telegram_like::client::transport::string_or_empty(fields, key); };
    const auto flag = [&](const char* key) {
        const auto* value = telegram_like::client::transport::find_member(fields, key);
        const auto* boolean = value ? std::get_if<bool>(&value->storage) : nullptr;
        require(boolean != nullptr, "Missing owned scalar boolean");
        return *boolean;
    };
    const auto expected_document = telegram_like::client::transport::read_document_media(fields);
    const auto expected_contact = telegram_like::client::transport::read_contact_card(fields);
    const auto expected_poll = telegram_like::client::transport::read_poll(fields);
    auto client = std::dynamic_pointer_cast<telegram_like::client::transport::ControlPlaneClient>(backend::make_backend());
    require(client && client->connect("127.0.0.1", static_cast<unsigned short>(port)), "Owned scalar connect failed");
    const auto auth = client->login("alice", "alice_pw", "portable-scalar-reference");
    require(auth.ok, "Owned scalar authentication failed");
    auto root = owned_store();
    if (mode == "resume") {
        std::string error;
        const bool loaded = root.load_from_file(cache_path, &error);
        require(loaded, error.c_str());
    } else {
        const auto sync = client->conversation_sync();
        require(sync.ok, "Owned scalar source sync failed");
        root.apply_sync(sync);
    }
    auto owner = accounts::AccountSession::adopt("owned-scalar-account", client, auth, std::move(root));
    require(owner && owner->valid(), "Owned scalar accepted account unavailable");
    std::optional<chat::PendingMessageForward> intent;
    {
        auto view = owner->fork_view();
        if (mode == "resume") {
            std::string local;
            for (const auto& peer : view.conversation_view()) {
                for (const auto& message : peer.messages) {
                    if (peer.conversation_id == text("target") && message.send_forward_source
                            && !message.send_album_size && !message.deleted) {
                        require(local.empty(), "Multiple unexpected scalar reference intents");
                        local = message.message_id;
                    }
                }
            }
            intent = view.retry_pending_message_forward(text("target"), local);
        } else {
            std::optional<chat::PendingTextSend> comment;
            if (flag("with_comment")) {
                const auto local = view.add_pending_text_send(text("target"), "One original scalar comment");
                comment = view.pending_text_send(text("target"), local);
                require(comment.has_value(), "Owned scalar original comment refused");
            }
            intent = view.add_pending_message_forward(text("source"), text("source_message"), text("target"),
                {flag("drop_author"), flag("drop_captions")}, comment);
            (void)view.stage_local_draft({text("target"), "Newer scalar destination input", "", 0, {}});
        }
        require(intent && view.save_to_file(cache_path), "Original scalar protected admission failed");
        require(row(view, intent->conversation_id, intent->local_message_id)->document_media == expected_document,
            "Protected original File metadata differs from configured source");
        require(backend::equal_contact_card(row(view, intent->conversation_id, intent->local_message_id)->contact_card,
            expected_contact), "Protected original contact fields differ from configured source");
        const auto& pending_poll = row(view, intent->conversation_id, intent->local_message_id)->poll;
        require(pending_poll.has_value() == expected_poll.has_value()
            && (!pending_poll || (backend::valid_forward_poll_progress(*expected_poll, *pending_poll)
                && pending_poll->can_close == false)), "Protected poll definition or copy authority changed");
    }
    // Only the accepted account owner survives the presentation view.
    const auto comment = owner->store().pending_message_forward_comment(*intent);
    backend::MessageResult comment_result;
    if (comment) {
        comment_result = client->send_text_once(comment->conversation_id, comment->text, comment->request_id,
            comment->options, comment->formatting);
        require(owner->settle_message_forward_comment(scope, *intent, comment_result),
            "Original scalar comment settlement refused");
    }
    backend::MessageResult receipt;
    if (owner->store().message_forward_ready(*intent)) {
        receipt = client->forward_message_once(intent->source_conversation_id, intent->source_message_id,
            intent->conversation_id, intent->request_id, intent->options);
    } else {
        receipt.error_code = "comment_unconfirmed";
    }
    if (mode == "comment-drop") {
        require(comment && !comment_result.ok && !receipt.ok, "Lost comment did not stop scalar transport");
    } else if (mode == "forward-drop") {
        require(!receipt.ok && receipt.error_code == "transport_error", "Owned scalar committed reply loss missing");
    } else if (mode == "forward-corrupt") {
        require(!receipt.ok && receipt.error_code == "bad_response", "Malformed contact receipt was accepted");
    } else if (flag("expect_rejection")) {
        require(!receipt.ok && (receipt.error_code == "message_already_deleted"
            || receipt.error_code == "conversation_access_denied"), "Current target authority did not reject replay");
    } else {
        require(receipt.ok && receipt.replayed == flag("forward_replayed"), "Original scalar receipt identity changed");
        if (comment) {
            require(comment_result.ok && comment_result.replayed == flag("comment_replayed"),
                "Original scalar comment identity changed");
        }
    }
    if (receipt.ok) {
        require(receipt.document_media == expected_document, "Canonical File presentation metadata changed");
        require(backend::equal_contact_card(receipt.contact_card, expected_contact), "Canonical contact fields changed");
        require(receipt.poll.has_value() == expected_poll.has_value()
            && (!receipt.poll || (backend::valid_forward_poll_progress(*expected_poll, *receipt.poll)
                && receipt.poll->can_close == false)), "Canonical poll definition or copy authority changed");
        const auto sync = client->conversation_sync();
        require(sync.ok, "Current scalar destination sync failed");
        owner->store().apply_sync(sync);
        if (!receipt.attachment_id.empty()) {
            const auto fetched = client->fetch_attachment(receipt.attachment_id);
            require(fetched.ok && !fetched.content.empty(), "Forwarded original PNG could not be downloaded");
        }
    }
    client->disconnect();
    require(!owner->settle_message_forward("foreign-scope", *intent, receipt), "Foreign scalar scope applied completion");
    require(owner->settle_message_forward(scope, *intent, receipt), "Closed original owner refused scalar settlement");
    require(receipt.ok == !owner->store().pending_message_forward(intent->conversation_id, intent->local_message_id),
        "Scalar settlement did not preserve failed/remove confirmed intent");
    require(owner->store().local_draft(intent->conversation_id)
        && owner->store().local_draft(intent->conversation_id)->draft.text == "Newer scalar destination input",
        "Scalar settlement consumed unrelated newer input");
    require(owner->store().save_to_file(cache_path), "Settled scalar snapshot save failed");
    require(owner->retire() && !owner->settle_message_forward(scope, *intent, receipt), "Retired scalar owner applied completion");
    std::cout << "[ok] actual portable scalar reference " << mode << " original key/comment/owner/current receipt\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) {
            verify_state();
            verify_scheduled_state();
        } else if (argc == 3 && std::string(argv[1]) == "emit") {
            emit_fixtures(argv[2]);
        } else if (argc == 4 && std::string(argv[1]) == "decode") {
            auto store = owned_store();
            require(!store.add_pending_text_send(target, "Existing protected state").empty(), "Control failed");
            const auto before = snapshot(store);
            const bool accepted = store.load_from_file(argv[2]);
            require(accepted == (std::string(argv[3]) == "accept"), "Unexpected scalar snapshot acceptance");
            require(accepted || snapshot(store) == before, "Rejected scalar snapshot partly changed account");
        } else if (argc == 6 && std::string(argv[1]) == "sdk") {
            const int port = std::stoi(argv[2]);
            require(port > 0 && port <= 65535, "Invalid owned scalar port");
            real_checks(port, argv[3], argv[4], argv[5]);
        } else {
            throw std::runtime_error("Unknown scalar forward test arguments");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "scalar forward outbox: " << error.what() << '\n';
        return 1;
    }
}
