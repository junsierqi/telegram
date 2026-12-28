#include "chat/chat_store.h"
#include "backend/poll_forward.h"
#include "media/media_group.h"

#include "transport/contact_card_codec.h"
#include "transport/call_message_codec.h"
#include "transport/control_plane_client.h"
#include "transport/business_bot_codec.h"
#include "transport/text_formatting_codec.h"
#include "transport/poll_codec.h"
#include "transport/checklist_codec.h"
#include "transport/json_value.h"
#include "transport/conversation_unread_state.h"
#include "transport/conversation_preferences_state.h"
#include "transport/document_media_codec.h"
#include "transport/message_media_read.h"
#include "transport/schedule_codec.h"
#include "transport/pin_action_codec.h"
#include "transport/message_mentions.h"
#include "chat/message_mentions.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <ctime>
#include <cstdint>
#include <exception>
#include <fstream>
#include <iomanip>
#include <limits>
#include <random>
#include <set>
#include <sstream>
#include <string_view>
#include <type_traits>
#include <utility>
#include <unordered_set>

namespace telegram_like::client::chat {

bool valid_pending_message_forward(const PendingMessageForward& intent) {
    const auto valid_id = [](const std::string& value, std::size_t maximum) {
        return !value.empty() && value.size() <= maximum && value.find('\0') == std::string::npos;
    };
    return !intent.account_scope.empty() && valid_id(intent.sender_user_id, 128)
        && valid_id(intent.conversation_id, 128) && valid_id(intent.source_conversation_id, 128)
        && valid_id(intent.local_message_id, 256) && intent.local_message_id.starts_with("local_")
        && intent.local_message_id.size() > 6 && valid_id(intent.source_message_id, 256)
        && !intent.source_message_id.starts_with("local_") && backend::valid_send_request_id(intent.request_id)
        && intent.options.valid() && (!intent.options.scheduled_at_ms || !intent.comment) && (!intent.comment
            || (valid_id(intent.comment->local_message_id, 256)
                && intent.comment->local_message_id.starts_with("local_")
                && intent.comment->local_message_id.size() > 6
                && intent.comment->local_message_id != intent.local_message_id
                && backend::valid_text_send_request_id(intent.comment->request_id)
                && intent.comment->request_id != intent.request_id));
}

bool valid_pending_attachment_send(const PendingAttachmentSend& intent) {
    return intent.local_message_id.starts_with("local_") && intent.local_message_id.size() > 6
        && !intent.sender_user_id.empty() && !intent.conversation_id.empty()
        && backend::valid_send_request_id(intent.request_id)
        && intent.body_key == intent.request_id + (intent.comment ? ".comment-photo" : "")
        && backend::valid_send_request_id(intent.body_key)
        && (!intent.comment || (intent.comment->local_message_id.starts_with("local_")
            && intent.comment->local_message_id.size() > 6
            && intent.comment->local_message_id != intent.local_message_id
            && backend::valid_text_send_request_id(intent.comment->request_id)
            && intent.comment->request_id != intent.request_id
            && (intent.comment->confirmed_message_id.empty()
                || (!intent.comment->confirmed_message_id.starts_with("local_")
                    && intent.comment->confirmed_message_id.size() <= 256
                    && intent.comment->confirmed_message_id.find('\0') == std::string::npos))
            && intent.options.media_clear_draft == std::optional(false)
            && intent.options.reply_to_message_id.empty() && !intent.options.schedule_repeat_period
            && !intent.document_media && intent.mime_type == "image/png"))
        && !intent.filename.empty() && !intent.mime_type.empty() && intent.size_bytes > 0
        && intent.size_bytes <= static_cast<long long>(backend::attachment_upload_max_bytes)
        && intent.options.clear_draft && !intent.options.media_clear_draft.value_or(false)
        && backend::valid_message_send_options(intent.options)
        && (!intent.document_media || media::valid_document_media_for_mime(*intent.document_media, intent.mime_type));
}

bool valid_pending_photo_album_send(const PendingPhotoAlbumSend& intent) {
    if (intent.account_scope.empty() || intent.sender_user_id.empty() || intent.conversation_id.empty()
            || !backend::valid_send_request_id(intent.request_id) || intent.grouped_id.empty()
            || !media::valid_media_group_id(intent.grouped_id) || intent.parts.size() < 2
            || intent.parts.size() > media::media_group_max_items
            || !backend::valid_message_send_options(intent.options) || !intent.options.clear_draft
            || intent.options.media_clear_draft != std::optional(false)
            || intent.options.schedule_repeat_period) {
        return false;
    }
    std::unordered_set<std::string> locals;
    long long total = 0;
    for (std::size_t index = 0; index < intent.parts.size(); ++index) {
        const auto& part = intent.parts[index];
        const bool video = media::is_regular_album_video(part.document_media, part.mime_type);
        if (!part.local_message_id.starts_with("local_") || part.local_message_id.size() <= 6
                || !locals.insert(part.local_message_id).second || part.filename.empty()
                || part.filename.find('\0') != std::string::npos || part.filename.find_first_of("/\\") != std::string::npos
                || !media::is_album_member(part.document_media, part.mime_type)
                || part.size_bytes <= 0 || part.size_bytes > (video
                    ? static_cast<long long>(backend::attachment_upload_max_bytes) : media::photo_max_bytes)
                || part.body_key != intent.request_id + ".part." + std::to_string(index)
                || !backend::valid_send_request_id(part.body_key)
                || part.formatting.spans.size() > 256 || part.formatting.blocks.size() > 256) {
            return false;
        }
        for (const auto& span : part.formatting.spans) {
            if (span.offset < 0 || span.length <= 0 || span.tags.empty()) {
                return false;
            }
        }
        for (const auto& block : part.formatting.blocks) {
            if (block.position < 0 || block.length < 0 || block.quote_id < 0 || block.tag.empty()) {
                return false;
            }
        }
        total += part.size_bytes;
    }
    return total <= static_cast<long long>(backend::attachment_upload_max_bytes);
}

bool valid_pending_photo_album_forward(const PendingPhotoAlbumForward& intent) {
    const auto valid_id = [](const std::string& value, std::size_t maximum) {
        return !value.empty() && value.size() <= maximum && value.find('\0') == std::string::npos;
    };
    if (intent.account_scope.empty() || !valid_id(intent.sender_user_id, 128)
            || !valid_id(intent.conversation_id, 128) || !valid_id(intent.source_conversation_id, 128)
            || !backend::valid_send_request_id(intent.request_id) || !intent.options.valid()
            || (intent.options.scheduled_at_ms && intent.comment)
            || intent.grouped_id != "media_group_" + intent.request_id
            || !media::valid_media_group_id(intent.grouped_id)
            || intent.parts.size() < 2 || intent.parts.size() > media::media_group_max_items) {
        return false;
    }
    std::unordered_set<std::string> locals, sources;
    for (const auto& part : intent.parts) {
        if (!valid_id(part.local_message_id, 256) || !part.local_message_id.starts_with("local_")
                || part.local_message_id.size() <= 6 || !locals.insert(part.local_message_id).second
                || !valid_id(part.source_message_id, 256) || part.source_message_id.starts_with("local_")
                || !sources.insert(part.source_message_id).second) {
            return false;
        }
    }
    if (intent.comment && (!valid_id(intent.comment->local_message_id, 256)
            || !intent.comment->local_message_id.starts_with("local_")
            || intent.comment->local_message_id.size() <= 6
            || !backend::valid_text_send_request_id(intent.comment->request_id)
            || intent.comment->request_id == intent.request_id || locals.contains(intent.comment->local_message_id))) {
        return false;
    }
    return true;
}

namespace {
using telegram_like::client::transport::JsonObject;
using telegram_like::client::transport::JsonArray;
using telegram_like::client::transport::JsonParser;
using telegram_like::client::transport::JsonValue;
using telegram_like::client::transport::find_member;
using telegram_like::client::transport::string_or_empty;

backend::MessageSendOptions original_send_options(const Message& message) {
    return {message.reply_to_message_id, message.silent, message.scheduled_at_ms,
        message.schedule_repeat_period, message.send_clear_draft, message.send_media_clear_draft};
}

bool local_pending_identity(const Message& message, const std::string& actor) {
    return !actor.empty() && !message.deleted && message.message_id.starts_with("local_")
        && message.sender_user_id == actor
        && (message.delivery_state == "pending" || message.delivery_state == "failed");
}

bool text_send_metadata(const Message& message) {
    return !message.send_forward_source && !message.send_album_size && !message.send_album_index
        && !message.text.empty() && message.attachment_id.empty() && message.filename.empty()
        && !message.document_media && !message.send_media_clear_draft.has_value()
        && message.send_body_key.empty() && !message.contact_card && !message.poll && !message.checklist
        && !message.call_action && !message.pin_action && message.story_reply_to_id.empty()
        && message.forwarded_from_message_id.empty()
        && backend::valid_message_send_options(original_send_options(message));
}

bool attachment_send_metadata_base(const Message& message) {
    return !message.send_forward_source && message.attachment_id == "pending"
        && !message.filename.empty() && !message.mime_type.empty()
        && message.size_bytes > 0 && message.send_clear_draft
        && !message.contact_card && !message.poll && !message.checklist && !message.call_action && !message.pin_action
        && message.story_reply_to_id.empty() && message.forwarded_from_message_id.empty()
        && message.forwarded_from_conversation_id.empty() && message.forwarded_from_sender_user_id.empty()
        && message.forwarded_from_name.empty()
        && backend::valid_message_send_options(original_send_options(message));
}

bool attachment_send_metadata(const Message& message) {
    return !message.send_album_size && !message.send_album_index && attachment_send_metadata_base(message);
}

PendingAttachmentSend attachment_intent(const Message& message) {
    return {message.message_id, message.conversation_id, message.sender_user_id, message.send_request_id,
        message.text, original_send_options(message), message.formatting, message.filename, message.mime_type,
        message.size_bytes, message.document_media, message.send_body_key, message.send_attachment_comment};
}

bool reliable_attachment_metadata(const Message& message) {
    return attachment_send_metadata(message) && valid_pending_attachment_send(attachment_intent(message));
}

bool photo_album_member_metadata(const Message& message) {
    return message.send_album_size >= 2 && message.send_album_size <= static_cast<int>(media::media_group_max_items)
        && message.send_album_index >= 0 && message.send_album_index < message.send_album_size
        && attachment_send_metadata_base(message)
        && media::is_album_member(message.document_media, message.mime_type) && !message.scheduled
        && !message.schedule_repeat_period && !message.grouped_id.empty()
        && media::valid_media_group_id(message.grouped_id)
        && backend::valid_send_request_id(message.send_request_id)
        && message.send_body_key == message.send_request_id + ".part." + std::to_string(message.send_album_index)
        && backend::valid_send_request_id(message.send_body_key);
}

bool canonical_forward_album_member(const Message& message, bool media_album) {
    return !message.deleted && !message.message_id.empty() && !message.message_id.starts_with("local_")
        && !message.attachment_id.empty() && message.attachment_id != "pending"
        && !message.filename.empty()
        && (media_album ? media::is_album_member(message.document_media, message.mime_type)
            : message.mime_type == "image/png" && !message.document_media)
        && message.size_bytes > 0 && message.size_bytes <= (media::is_regular_album_video(
            message.document_media, message.mime_type)
            ? static_cast<long long>(backend::attachment_upload_max_bytes) : media::photo_max_bytes)
        && message.created_at_ms > 0
        && !message.grouped_id.empty() && media::valid_media_group_id(message.grouped_id)
        && !message.scheduled && !message.scheduled_at_ms && !message.schedule_repeat_period
        && !message.contact_card && !message.poll && !message.checklist
        && !message.call_action && !message.pin_action && !message.send_forward_source
        && message.send_request_id.empty() && message.send_body_key.empty()
        && !message.send_album_size && !message.send_album_index
        && message.delivery_state != "pending" && message.delivery_state != "failed";
}

bool scalar_forward_content(const Message& message, bool allow_schedule = false) {
    const bool reference_document = (media::is_sent_as_file(message.document_media)
            || (message.document_media && ((message.document_media->kind == media::DocumentMediaKind::Regular
                    && message.mime_type == "video/mp4")
                || message.document_media->kind == media::DocumentMediaKind::Animation
                || message.document_media->kind == media::DocumentMediaKind::Voice
                || message.document_media->kind == media::DocumentMediaKind::VideoNote
                || message.document_media->kind == media::DocumentMediaKind::Sticker
                || media::is_music(message.document_media, message.mime_type))))
        && message.grouped_id.empty()
        && media::valid_document_media_for_mime(*message.document_media, message.mime_type)
        && (!media::is_sticker(message.document_media, message.mime_type)
            || message.size_bytes <= media::maximum_sticker_bytes);
    const bool text = !message.text.empty() && message.attachment_id.empty() && message.filename.empty()
        && message.mime_type.empty() && !message.size_bytes && !message.document_media;
    const bool attachment = !message.attachment_id.empty() && message.attachment_id != "pending"
        && !message.filename.empty() && !message.mime_type.empty()
        && message.attachment_id.find('\0') == std::string::npos
        && message.filename.find('\0') == std::string::npos && message.mime_type.find('\0') == std::string::npos
        && message.size_bytes > 0 && message.size_bytes <= static_cast<long long>(backend::attachment_upload_max_bytes)
        && (!message.document_media || reference_document)
        && (message.mime_type != "image/png" || media::is_sent_as_file(message.document_media)
            || message.size_bytes <= media::photo_max_bytes);
    const bool formatting = message.formatting.spans.size() <= 256 && message.formatting.blocks.size() <= 256
        && std::all_of(message.formatting.spans.begin(), message.formatting.spans.end(), [](const auto& span) {
            return span.offset >= 0 && span.length > 0 && !span.tags.empty();
        })
        && std::all_of(message.formatting.blocks.begin(), message.formatting.blocks.end(), [](const auto& block) {
            return block.position >= 0 && block.length >= 0 && block.quote_id >= 0 && !block.tag.empty();
        });
    const bool contact = message.contact_card && backend::valid_message_contact_card(*message.contact_card)
        && message.attachment_id.empty() && message.filename.empty() && message.mime_type.empty()
        && !message.size_bytes && !message.document_media && message.grouped_id.empty() && !message.poll;
    const bool poll = message.poll && backend::valid_forward_poll(*message.poll, message.text)
        && (text || (attachment && message.mime_type == "image/png" && message.attachment_id.size() <= 128))
        && !message.document_media && message.grouped_id.empty() && !message.contact_card;
    return (message.contact_card ? contact : message.poll ? poll : (text || attachment))
        && formatting && message.created_at_ms > 0
        && !message.schedule_repeat_period
        && (allow_schedule ? (message.scheduled_at_ms >= 0 && message.scheduled_at_ms <= 253402300799999LL
                && message.scheduled == (message.scheduled_at_ms > 0)
                && (!message.scheduled || message.created_at_ms == message.scheduled_at_ms))
            : (!message.scheduled && !message.scheduled_at_ms))
        && !message.checklist
        && !message.call_action && !message.pin_action;
}

bool canonical_forward_message(const Message& message) {
    return scalar_forward_content(message) && !message.deleted && !message.message_id.empty()
        && !message.message_id.starts_with("local_") && message.message_id.size() <= 256
        && message.message_id.find('\0') == std::string::npos && !message.conversation_id.empty()
        && !message.send_forward_source && message.send_request_id.empty() && message.send_body_key.empty()
        && !message.send_album_size && !message.send_album_index
        && (message.grouped_id.empty() || (!message.attachment_id.empty()
            && message.mime_type == "image/png" && media::valid_media_group_id(message.grouped_id)))
        && message.delivery_state != "pending" && message.delivery_state != "failed";
}

bool message_forward_metadata(const Message& message) {
    const auto& source = message.send_forward_source;
    return source && !source->media_album && source->options.valid() && scalar_forward_content(message)
        && (!message.poll || (!message.poll->can_close.value_or(false)
            && !message.poll->can_add_option.value_or(false)))
        && !message.send_album_size && !message.send_album_index && message.grouped_id.empty()
        && !message.edited && !message.pinned && message.silent == source->options.silent && !message.business_bot
        && message.reply_to_message_id.empty() && message.story_reply_to_id.empty()
        && message.reaction_summary.empty() && message.preview_text.empty()
        && message.send_body_key.empty() && message.send_clear_draft && !message.send_media_clear_draft
        && !message.media_unread && !message.mention_status
        && message.forwarded_from_conversation_id == source->conversation_id
        && message.forwarded_from_message_id == source->message_id
        && message.forwarded_from_sender_user_id.size() <= 128
        && message.forwarded_from_sender_user_id.find('\0') == std::string::npos
        && message.forwarded_from_name.find('\0') == std::string::npos
        && (message.forwarded_from_name.empty() || message.forwarded_from_sender_user_id.empty())
        && (!source->options.drop_media_captions || message.poll || message.attachment_id.empty()
            || (message.text.empty() && message.formatting.empty()))
        && (source->comment ? (source->confirmed_comment_message_id.empty()
                || (!source->confirmed_comment_message_id.starts_with("local_")
                    && source->confirmed_comment_message_id.size() <= 256
                    && source->confirmed_comment_message_id.find('\0') == std::string::npos))
            : source->confirmed_comment_message_id.empty());
}

bool canonical_comment_id(const std::string& value) {
    return !value.empty() && value.size() <= 256 && !value.starts_with("local_")
        && value.find('\0') == std::string::npos;
}

bool photo_album_forward_member_metadata(const Message& message) {
    return message.send_forward_source && message.send_forward_source->options.valid()
        && (!message.send_forward_source->options.scheduled_at_ms
            || !message.send_forward_source->comment)
        && message.silent == message.send_forward_source->options.silent
        && (message.send_forward_source->comment
            ? (message.send_forward_source->confirmed_comment_message_id.empty()
                || canonical_comment_id(message.send_forward_source->confirmed_comment_message_id))
            : message.send_forward_source->confirmed_comment_message_id.empty())
        && message.send_album_size >= 2 && message.send_album_size <= static_cast<int>(media::media_group_max_items)
        && message.send_album_index >= 0 && message.send_album_index < message.send_album_size
        && !message.attachment_id.empty() && message.attachment_id != "pending"
        && !message.filename.empty()
        && (message.send_forward_source->media_album
            ? media::is_album_member(message.document_media, message.mime_type)
            : message.mime_type == "image/png" && !message.document_media)
        && message.size_bytes > 0 && message.size_bytes <= (media::is_regular_album_video(
            message.document_media, message.mime_type)
            ? static_cast<long long>(backend::attachment_upload_max_bytes) : media::photo_max_bytes)
        && message.created_at_ms > 0
        && !message.scheduled && !message.scheduled_at_ms && !message.schedule_repeat_period
        && !message.contact_card && !message.poll && !message.checklist
        && !message.call_action && !message.pin_action && !message.business_bot
        && message.reply_to_message_id.empty() && message.story_reply_to_id.empty()
        && message.forwarded_from_message_id.empty() && message.forwarded_from_conversation_id.empty()
        && message.forwarded_from_sender_user_id.empty() && message.forwarded_from_name.empty()
        && message.send_clear_draft && message.send_body_key.empty() && !message.send_media_clear_draft
        && message.grouped_id == "media_group_" + message.send_request_id
        && backend::valid_send_request_id(message.send_request_id)
        && (!message.send_forward_source->options.drop_media_captions
            || (message.text.empty() && message.formatting.empty()));
}

bool equal_formatting(const backend::TextFormatting& left, const backend::TextFormatting& right) {
    return left.spans.size() == right.spans.size() && left.blocks.size() == right.blocks.size()
        && std::equal(left.spans.begin(), left.spans.end(), right.spans.begin(), [](const auto& first, const auto& second) {
            return first.offset == second.offset && first.length == second.length && first.tags == second.tags;
        })
        && std::equal(left.blocks.begin(), left.blocks.end(), right.blocks.begin(), [](const auto& first, const auto& second) {
            return first.position == second.position && first.length == second.length
                && first.tag == second.tag && first.quote_id == second.quote_id;
        });
}

bool same_album_intent(const PendingPhotoAlbumSend& left, const PendingPhotoAlbumSend& right) {
    if (left.account_scope != right.account_scope || left.conversation_id != right.conversation_id
            || left.sender_user_id != right.sender_user_id || left.request_id != right.request_id
            || left.grouped_id != right.grouped_id || left.options != right.options || left.parts.size() != right.parts.size()) {
        return false;
    }
    for (std::size_t index = 0; index < left.parts.size(); ++index) {
        const auto& first = left.parts[index];
        const auto& second = right.parts[index];
        if (first.local_message_id != second.local_message_id || first.body_key != second.body_key
                || first.filename != second.filename || first.size_bytes != second.size_bytes || first.text != second.text
                || first.mime_type != second.mime_type || first.document_media != second.document_media
                || !equal_formatting(first.formatting, second.formatting)) {
            return false;
        }
    }
    return true;
}

bool valid_attachment_comments(const ChatStore& store) {
    for (const auto& peer : store.conversation_view()) {
        for (const auto& row : peer.messages) {
            if (!row.send_attachment_comment) {
                continue;
            }
            const auto photo = store.pending_attachment_send(peer.conversation_id, row.message_id);
            if (!photo || (!store.attachment_comment_confirmed(*photo)
                    && !store.pending_attachment_comment(*photo))) {
                return false;
            }
        }
    }
    return true;
}

bool valid_pending_photo_albums(const ChatStore& store) {
    std::unordered_set<std::string> checked;
    for (const auto& peer : store.conversation_view()) {
        for (const auto& message : peer.messages) {
            if (message.send_forward_source && !message.send_album_size && !message.send_album_index) {
                if (!message_forward_metadata(message)
                        || !store.pending_message_forward(peer.conversation_id, message.message_id)) {
                    return false;
                }
                continue;
            }
            if (!message.send_album_size && !message.send_album_index && !message.send_forward_source) {
                continue;
            }
            if (!(message.send_forward_source ? photo_album_forward_member_metadata(message)
                                              : photo_album_member_metadata(message))) {
                return false;
            }
            if (!checked.insert(message.send_request_id).second) {
                continue;
            }
            const bool complete = message.send_forward_source
                ? store.pending_photo_album_forward(peer.conversation_id, message.message_id).has_value()
                : store.pending_photo_album_send(peer.conversation_id, message.message_id).has_value();
            if (!complete) {
                return false;
            }
            if (std::any_of(store.local_drafts().begin(), store.local_drafts().end(), [&](const auto& entry) {
                    return entry.second.submitted_request_id == message.send_request_id;
                })) {
                return false;
            }
        }
    }
    return true;
}

template <typename Rows>
auto find_message(Rows& rows, const std::string& conversation_id, const std::string& message_id)
        -> decltype(&rows.front().messages.front()) {
    for (auto& peer : rows) {
        if (peer.conversation_id == conversation_id) {
            const auto found = std::find_if(peer.messages.begin(), peer.messages.end(), [&](const auto& message) {
                return message.message_id == message_id;
            });
            return found == peer.messages.end() ? nullptr : &*found;
        }
    }
    return nullptr;
}

void recover_local_message_counter(int& counter, std::string_view id) {
    if (!id.starts_with("local_")) {
        return;
    }
    id.remove_prefix(6);
    int value = 0;
    const auto result = std::from_chars(id.data(), id.data() + id.size(), value);
    if (result.ec == std::errc{} && result.ptr == id.data() + id.size() && value > counter) {
        counter = value;
    }
}

std::string next_local_message_id(int& counter, const std::vector<Conversation>& conversations,
                                  const std::unordered_map<std::string, std::unordered_set<std::string>>& deleted_ids) {
    for (;;) {
        counter = counter == (std::numeric_limits<int>::max)() ? 1 : counter + 1;
        const auto id = "local_" + std::to_string(counter);
        const auto occupied =
            std::any_of(conversations.begin(), conversations.end(),
                        [&](const auto& conversation) {
                            return std::any_of(conversation.messages.begin(), conversation.messages.end(),
                                               [&](const auto& message) { return message.message_id == id; });
                        }) ||
            std::any_of(deleted_ids.begin(), deleted_ids.end(),
                        [&](const auto& entry) { return entry.second.contains(id); });
        if (!occupied) {
            return id;
        }
    }
}

std::vector<Message> owned_local_pending(const Conversation& conversation, std::string_view user_id) {
    std::vector<Message> result;
    if (user_id.empty()) {
        return result;
    }
    for (const auto& message : conversation.messages) {
        if (message.sender_user_id == user_id && message.conversation_id == conversation.conversation_id &&
            message.message_id.starts_with("local_") && !message.deleted &&
            (!message.scheduled || backend::valid_text_send_request_id(message.send_request_id)) &&
            (message.delivery_state == "pending" || message.delivery_state == "failed")) {
            result.push_back(message);
        }
    }
    return result;
}

void append_local_pending(Conversation& conversation, const std::vector<Message>& pending,
                          const std::unordered_map<std::string, std::unordered_set<std::string>>& deleted_ids) {
    const auto deleted = deleted_ids.find(conversation.conversation_id);
    for (const auto& message : pending) {
        if (deleted != deleted_ids.end() && deleted->second.contains(message.message_id)) {
            continue;
        }
        const auto existing = std::find_if(conversation.messages.begin(), conversation.messages.end(),
            [&](const auto& row) { return row.message_id == message.message_id; });
        if (existing != conversation.messages.end()) {
            if (message.send_album_size) {
                *existing = message;
            }
            continue;
        }
        // Local outbox entries do not change authoritative unread/last-message facts.
        conversation.messages.push_back(message);
    }
}

std::string extract_payload_string(const std::string& envelope, std::string_view key) {
    JsonParser parser(envelope);
    JsonValue root;
    if (!parser.parse(root) || !root.is_object()) return {};
    const auto* payload = find_member(*root.as_object(), "payload");
    if (!payload || !payload->is_object()) return {};
    return string_or_empty(*payload->as_object(), key);
}

bool extract_bool(const JsonObject& object, std::string_view key, bool fallback = false) {
    const auto* value = find_member(object, key);
    if (value == nullptr) return fallback;
    if (const auto* boolean = std::get_if<bool>(&value->storage)) return *boolean;
    return fallback;
}

std::size_t extract_size(const JsonObject& object, std::string_view key) {
    const auto* value = find_member(object, key);
    if (value == nullptr) return 0;
    if (const auto* number = std::get_if<double>(&value->storage)) {
        return *number < 0 ? 0 : static_cast<std::size_t>(*number);
    }
    return 0;
}

std::optional<std::map<std::string, std::string>> read_user_display_names(const JsonObject& fields) {
    const auto* value = find_member(fields, "user_display_names");
    if (!value || !value->is_object()) {
        return std::nullopt;
    }
    std::map<std::string, std::string> result;
    for (const auto& [user, name] : *value->as_object()) {
        if (!user.empty() && name.is_string()) {
            result.emplace(user, *name.as_string());
        }
    }
    return result;
}

std::optional<int> read_nonnegative_version(const JsonObject& fields, std::string_view key) {
    const auto* value = find_member(fields, key);
    if (!value) {
        return 0;
    }
    const auto* number = std::get_if<double>(&value->storage);
    if (!number || !std::isfinite(*number) || *number < 0 || *number > (std::numeric_limits<int>::max)() ||
        std::floor(*number) != *number) {
        return std::nullopt;
    }
    return static_cast<int>(*number);
}

void merge_user_display_names(Conversation& conversation,
                              const std::optional<std::map<std::string, std::string>>& names, int version) {
    if (!names || version < 0 || version < conversation.user_names_version) {
        return;
    }
    conversation.user_display_names = *names;
    conversation.user_names_version = version;
}
std::optional<backend::GroupMemberTagSnapshot> read_group_member_tags(const JsonObject& fields) {
    const auto* tags = find_member(fields, "group_member_tags");
    if (!tags || !tags->is_object()) return std::nullopt;
    backend::GroupMemberTagSnapshot result;
    result.revision = static_cast<long long>(extract_size(fields, "group_member_tag_revision"));
    for (const auto& [user, tag] : *tags->as_object())
        if (const auto* text = tag.as_string(); text && !text->empty()) result.tags.emplace(user, *text);
    return result;
}

long long extract_number(const JsonObject& object, std::string_view key) {
    const auto* value = find_member(object, key);
    if (value == nullptr) return 0;
    if (const auto* number = std::get_if<double>(&value->storage)) {
        return static_cast<long long>(*number);
    }
    return 0;
}

long long extract_payload_number(const std::string& envelope, std::string_view key) {
    JsonParser parser(envelope);
    JsonValue root;
    if (!parser.parse(root) || !root.is_object()) return 0;
    const auto* payload = find_member(*root.as_object(), "payload");
    if (!payload || !payload->is_object()) return 0;
    return extract_number(*payload->as_object(), key);
}

std::string json_escape(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    for (const char ch : value) {
        switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            out += static_cast<unsigned char>(ch) < 0x20 ? ' ' : ch;
            break;
        }
    }
    return out;
}


void write_string(std::ostream& out, std::string_view value) {
    out << '"' << json_escape(value) << '"';
}

std::string formatting_bytes(const backend::TextFormatting& formatting) {
    std::ostringstream output;
    transport::write_text_formatting(output, formatting, write_string);
    return output.str();
}

std::optional<PendingTextSend> validated_local_draft_send(ChatStore& store, LocalDraftState& local) {
    if (local.submitted_request_id.empty()) {
        local.submitted_preserves_draft = false;
        return {};
    }
    for (const auto& conversation : store.conversation_view()) {
        if (conversation.conversation_id != local.draft.conversation_id) {
            continue;
        }
        for (const auto& message : conversation.messages) {
            if (message.send_request_id != local.submitted_request_id) {
                continue;
            }
            if (const auto pending = store.pending_text_send(conversation.conversation_id, message.message_id);
                    pending && store.link_local_draft_send(*pending, local.revision, local.draft,
                        local.submitted_preserves_draft)) {
                return pending;
            }
            break;
        }
        break;
    }
    // A stale association grants no rights, while the ordinary input remains.
    local.submitted_request_id.clear();
    local.submitted_preserves_draft = false;
    return {};
}

std::string lower_copy(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    for (const unsigned char ch : value) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

bool contains_case_insensitive(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) return true;
    return lower_copy(haystack).find(lower_copy(needle)) != std::string::npos;
}

bool message_matches_query(const Message& message, std::string_view query) {
    if(message.deleted) return false;
    if (query.empty()) return true;
    return contains_case_insensitive(message.message_id, query)
        || contains_case_insensitive(message.sender_user_id, query)
        || contains_case_insensitive(message.text, query)
        || contains_case_insensitive(message.filename, query)
        || contains_case_insensitive(message.mime_type, query)
        || contains_case_insensitive(message.preview_text, query)
        || contains_case_insensitive(message.reply_to_message_id, query)
        || contains_case_insensitive(message.forwarded_from_message_id, query)
        || contains_case_insensitive(message.reaction_summary, query);
}

std::string message_search_snippet(const Message& message) {
    std::string text = message.deleted ? "<deleted>" : message.text;
    if (text.empty() && !message.filename.empty()) text = message.filename;
    if (text.empty()) text = message.message_id;
    if (text.size() > 80) text = text.substr(0, 77) + "...";
    return text;
}


// Provider IDs are opaque. Only the loaded, server-ordered history can
// establish progress; an unloaded marker gives no relative ordering evidence.
bool read_marker_reaches(const Conversation& conversation,
                         const Message& message,
                         const std::string& marker_id) {
    if (message.message_id.empty() || marker_id.empty() || message.deleted
        || message.scheduled || message.delivery_state == "pending"
        || message.delivery_state == "failed") return false;
    if (marker_id == message.message_id) return true;
    auto target = conversation.messages.end();
    auto marker = conversation.messages.end();
    for (auto it = conversation.messages.begin(); it != conversation.messages.end(); ++it) {
        if (it->message_id == message.message_id) target = it;
        if (it->message_id == marker_id && !it->scheduled
            && it->delivery_state != "pending" && it->delivery_state != "failed") marker = it;
    }
    return target != conversation.messages.end() && marker != conversation.messages.end()
        && target <= marker;
}


long long now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::vector<std::string> readers_for(const Conversation& conversation,
                                     const Message& message,
                                     const std::string& current_user_id) {
    std::vector<std::string> readers;
    if (message.sender_user_id != current_user_id || message.message_id.empty()
        || message.delivery_state == "pending" || message.delivery_state == "failed") {
        return readers;
    }
    for (const auto& marker : conversation.read_markers) {
        if (marker.user_id.empty() || marker.user_id == current_user_id) continue;
        if (read_marker_reaches(conversation, message, marker.last_read_message_id)) {
            readers.push_back(marker.user_id);
        }
    }
    std::sort(readers.begin(), readers.end());
    readers.erase(std::unique(readers.begin(), readers.end()), readers.end());
    return readers;
}



bool eligible_media_read(const Message& message) {
    return !message.deleted && !message.scheduled && !message.attachment_id.empty()
        && message.document_media
        && media::valid_document_media_for_mime(*message.document_media, message.mime_type)
        && (message.document_media->kind == media::DocumentMediaKind::Voice
            || message.document_media->kind == media::DocumentMediaKind::VideoNote);
}

void preserve_media_read(Message& incoming, const Message& previous) {
    if (eligible_media_read(incoming) && !previous.deleted
            && previous.media_unread == std::optional<bool>(false)
            && incoming.conversation_id == previous.conversation_id
            && incoming.message_id == previous.message_id
            && incoming.sender_user_id == previous.sender_user_id
            && incoming.attachment_id == previous.attachment_id
            && incoming.mime_type == previous.mime_type
            && incoming.document_media == previous.document_media) {
        incoming.media_unread = false;
    }
}

using MediaReadIndex = std::unordered_map<std::string, const Message*>;

bool valid_sync_mentions(const backend::SyncResult& sync,
        const std::vector<Conversation>& previous, const std::string& owner) {
    for (const auto& source : sync.conversations) {
        const auto old = std::find_if(previous.begin(), previous.end(), [&](const auto& peer) {
            return peer.conversation_id == source.conversation_id;
        });
        if (source.mention_state) {
            if (!valid_mention_state(*source.mention_state, owner, source.conversation_id)
                    || (old != previous.end() && old->mention_state
                        && old->mention_state->version == source.mention_state->version
                        && *old->mention_state != *source.mention_state)) {
                return false;
            }
        }
        std::unordered_map<std::string, backend::MessageMentionStatus> accepted;
        const auto accept = [&](const std::string& id, const auto& status) {
            if (!status) {
                return true;
            }
            if (id.empty() || !valid_mention_status(*status, owner)) {
                return false;
            }
            if (old != previous.end()) {
                const auto row = std::find_if(old->messages.begin(), old->messages.end(), [&](const auto& message) {
                    return message.message_id == id;
                });
                if (row != old->messages.end() && row->mention_status
                        && row->mention_status->version == status->version && *row->mention_status != *status) {
                    return false;
                }
            }
            const auto [entry, inserted] = accepted.emplace(id, *status);
            return inserted || entry->second == *status;
        };
        for (const auto& message : source.messages) {
            if (!accept(message.message_id, message.mention_status)) {
                return false;
            }
        }
        for (const auto& change : source.changes) {
            if (!accept(change.message_id, change.mention_status)) {
                return false;
            }
        }
    }
    return true;
}

MediaReadIndex media_read_index(const std::vector<Message>& messages) {
    MediaReadIndex result;
    for (const auto& message : messages) {
        if (eligible_media_read(message) && message.media_unread == std::optional<bool>(false)) {
            result.emplace(message.message_id, &message);
        }
    }
    return result;
}

void preserve_media_read(Message& incoming, const MediaReadIndex& previous) {
    if (!eligible_media_read(incoming) || incoming.media_unread == std::optional<bool>(false)) {
        return;
    }
    const auto found = previous.find(incoming.message_id);
    if (found != previous.end()) {
        preserve_media_read(incoming, *found->second);
    }
}

bool read_grouped_id(const transport::JsonObject& fields, std::string& result) {
    const auto* value = transport::find_member(fields, "grouped_id");
    if (!value) {
        result.clear();
        return true;
    }
    const auto* identifier = value->as_string();
    if (!identifier || !media::valid_media_group_id(*identifier)) {
        return false;
    }
    result = *identifier;
    return true;
}

bool valid_sync_groups(const backend::SyncResult& sync) {
    const auto invalid_author = [](const auto& value) {
        return value.business_bot && !transport::valid_business_bot_author(*value.business_bot, value.sender_user_id);
    };
    for (const auto& conversation : sync.conversations) {
        if (!media::valid_media_groups(conversation.messages, [](const auto& message) {
                return message.deleted || (!message.attachment_id.empty()
                    && media::is_album_member(message.document_media, message.mime_type));
            }) || std::any_of(conversation.messages.begin(), conversation.messages.end(), invalid_author)
            || std::any_of(conversation.changes.begin(), conversation.changes.end(), [&](const auto& change) {
                return !media::valid_media_group_id(change.grouped_id) || invalid_author(change);
            })) {
            return false;
        }
    }
    return true;
}

Message message_from_synced(const std::string& conversation_id,
                                   const backend::SyncedMessage& source) {
    Message message;
    message.conversation_id = conversation_id;
    message.message_id = source.message_id;
    message.sender_user_id = source.sender_user_id;
    message.text = source.text;
    message.created_at_ms = source.created_at_ms;
    message.edited = source.edited;
    message.deleted = source.deleted;
    message.delivery_state = "sent";
    message.attachment_id = source.attachment_id;
    message.filename = source.filename;
    message.mime_type = source.mime_type;
    message.document_media = media::normalized_document_media(source.document_media);
    message.media_unread = source.media_unread;
    message.grouped_id = source.grouped_id;
    message.business_bot = source.business_bot;
    message.call_action = calls::normalized_call_message(source.call_action);
    message.pin_action = source.pin_action;
    message.mention_status = source.mention_status;
    message.size_bytes = source.size_bytes;
    message.reply_to_message_id = source.reply_to_message_id;
    message.story_reply_to_id = source.story_reply_to_id;
    message.forwarded_from_conversation_id = source.forwarded_from_conversation_id;
    message.forwarded_from_message_id = source.forwarded_from_message_id;
    message.forwarded_from_sender_user_id = source.forwarded_from_sender_user_id;
    message.forwarded_from_name = source.forwarded_from_name;
    message.reaction_summary = source.reaction_summary;
    message.pinned = source.pinned;
    message.silent = source.silent;
    message.scheduled_at_ms = source.scheduled_at_ms;
    message.scheduled = source.scheduled;
    message.schedule_repeat_period = source.schedule_repeat_period;
    message.contact_card = source.contact_card;
    message.formatting = source.formatting;
    message.poll = source.poll;
    message.checklist = source.checklist;
    return message;
}

Message message_from_result(const std::string& conversation_id,
                                   const backend::MessageResult& source) {
    Message message;
    message.conversation_id = conversation_id;
    message.message_id = source.message_id;
    message.sender_user_id = source.sender_user_id;
    message.text = source.text;
    message.created_at_ms = source.created_at_ms;
    message.delivery_state = "sent";
    message.attachment_id = source.attachment_id;
    message.filename = source.filename;
    message.mime_type = source.mime_type;
    message.document_media = media::normalized_document_media(source.document_media);
    message.media_unread = source.media_unread;
    message.grouped_id = source.grouped_id;
    message.business_bot = source.business_bot;
    message.call_action = calls::normalized_call_message(source.call_action);
    message.pin_action = source.pin_action;
    message.mention_status = source.mention_status;
    message.size_bytes = source.size_bytes;
    message.preview_text = source.preview_text;
    message.reply_to_message_id = source.reply_to_message_id;
    message.story_reply_to_id = source.story_reply_to_id;
    message.forwarded_from_conversation_id = source.forwarded_from_conversation_id;
    message.forwarded_from_message_id = source.forwarded_from_message_id;
    message.forwarded_from_sender_user_id = source.forwarded_from_sender_user_id;
    message.forwarded_from_name = source.forwarded_from_name;
    message.reaction_summary = source.reaction_summary;
    message.pinned = source.pinned;
    message.silent = source.silent;
    message.scheduled_at_ms = source.scheduled_at_ms;
    message.scheduled = source.scheduled;
    message.schedule_repeat_period = source.schedule_repeat_period;
    message.contact_card = source.contact_card;
    message.formatting = source.formatting;
    message.poll = source.poll;
    message.checklist = source.checklist;
    return message;
}

}  // namespace

ChatStore::ChatStore(const ChatStore& other)
    : owned_data_(other.account_data()), selected_conversation_id_(other.selected_conversation_id_),
      selected_read_active_(other.selected_read_active_) {
}

ChatStore& ChatStore::operator=(const ChatStore& other) {
    if (this != &other) {
        ChatStore copy(other);
        *this = std::move(copy);
    }
    return *this;
}

ChatStore ChatStore::fork_view() {
    static_assert(std::is_nothrow_move_assignable_v<AccountData>);
    if (!shared_data_) {
        auto shared = std::make_shared<AccountData>();
        *shared = std::move(owned_data_);
        shared_data_ = std::move(shared);
    }
    ChatStore view;
    view.shared_data_ = shared_data_;
    view.selected_read_active_ = false;
    return view;
}

void ChatStore::clear() {
    account_data().current_user_id.clear();
    account_data().conversations.clear();
    account_data().deleted_message_ids.clear();
    selected_conversation_id_.clear();
    account_data().local_message_counter = 0;
    account_data().local_drafts.clear();
    // Keep the clock across clear/recreate so a late ACK cannot match a new intent.
}

const std::map<std::string, LocalDraftState>& ChatStore::local_drafts() const {
    return account_data().local_drafts;
}

const LocalDraftState* ChatStore::local_draft(const std::string& conversation_id) const {
    const auto found = local_drafts().find(conversation_id);
    return found == local_drafts().end() ? nullptr : &found->second;
}

std::uint64_t ChatStore::stage_local_draft(backend::ConversationDraft draft) {
    if (account_data().current_user_id.empty() || account_data().account_scope.empty()
            || draft.conversation_id.empty()) {
        return 0;
    }
    const auto* previous = local_draft(draft.conversation_id);
    if (previous && previous->draft.text == draft.text
            && previous->draft.reply_to_message_id == draft.reply_to_message_id
            && formatting_bytes(previous->draft.formatting) == formatting_bytes(draft.formatting)) {
        return previous->revision;
    }
    if (account_data().local_draft_revision == (std::numeric_limits<std::uint64_t>::max)()) {
        return 0;
    }
    const auto revision = ++account_data().local_draft_revision;
    const auto peer = draft.conversation_id;
    account_data().local_drafts[peer] = {std::move(draft), revision, true};
    return revision;
}

bool ChatStore::acknowledge_local_draft(const std::string& conversation_id, std::uint64_t revision) {
    const auto found = account_data().local_drafts.find(conversation_id);
    if (found == account_data().local_drafts.end() || revision == 0 || found->second.revision != revision) {
        return false;
    }
    found->second.dirty = false;
    return true;
}

bool ChatStore::link_local_draft_send(const PendingTextSend& intent, std::uint64_t expected_revision,
        const std::optional<backend::ConversationDraft>& submitted_input, bool preserve_draft) {
    const auto pending = pending_text_send(intent.conversation_id, intent.local_message_id);
    const auto found = account_data().local_drafts.find(intent.conversation_id);
    if (!pending || found == account_data().local_drafts.end() || (preserve_draft && !submitted_input)
            || (!preserve_draft && !pending->options.clear_draft)) {
        return false;
    }
    // Editors may submit typed Markdown as normalized text/formatting. The
    // explicit original input is checked independently of the real wire intent.
    // A preserving sender may submit unrelated contents while protecting the
    // explicitly supplied ordinary input; it never acquires consumption rights.
    const auto input = submitted_input.value_or(backend::ConversationDraft{
        pending->conversation_id, pending->text, pending->options.reply_to_message_id, 0, pending->formatting});
    if (expected_revision == 0 || found->second.revision != expected_revision
            || (!found->second.submitted_request_id.empty()
                && (found->second.submitted_request_id != pending->request_id
                    || found->second.submitted_preserves_draft != preserve_draft))
            || pending->request_id != intent.request_id
            || pending->sender_user_id != intent.sender_user_id || pending->text != intent.text
            || pending->options != intent.options || pending->options.scheduled_at_ms != 0
            || pending->options.schedule_repeat_period != 0
            || formatting_bytes(pending->formatting) != formatting_bytes(intent.formatting)
            || input.conversation_id != pending->conversation_id
            || (!preserve_draft && input.reply_to_message_id != pending->options.reply_to_message_id)
            || found->second.draft.text != input.text
            || found->second.draft.reply_to_message_id != input.reply_to_message_id
            || formatting_bytes(found->second.draft.formatting) != formatting_bytes(input.formatting)) {
        return false;
    }
    found->second.submitted_request_id = pending->request_id;
    found->second.submitted_preserves_draft = preserve_draft;
    return true;
}

bool ChatStore::has_dirty_local_drafts() const {
    return std::any_of(local_drafts().begin(), local_drafts().end(), [](const auto& item) {
        return item.second.dirty;
    });
}

std::uint64_t ChatStore::local_drafts_revision() const {
    return account_data().local_draft_revision;
}

void ChatStore::merge_cloud_drafts(const std::vector<backend::ConversationDraft>& drafts) {
    // A clearing send can remove the cloud draft before its completion arrives.
    // A preserving send cannot account for absence in a successful full list.
    // Accepted new cloud contents still replace a clean input and revoke rights.
    std::unordered_set<std::string> unresolved;
    for (auto& [peer, local] : account_data().local_drafts) {
        if (const auto pending = validated_local_draft_send(*this, local);
                pending && pending->options.clear_draft) {
            unresolved.insert(peer);
        }
    }
    std::map<std::string, backend::ConversationDraft> confirmed;
    for (const auto& draft : drafts) {
        if (!draft.conversation_id.empty()) {
            confirmed[draft.conversation_id] = draft;
        }
    }
    for (const auto& [peer, local] : local_drafts()) {
        if (!local.dirty && !unresolved.contains(peer) && !confirmed.contains(peer)) {
            confirmed[peer] = {peer, "", "", 0, {}};
        }
    }
    for (const auto& [peer, draft] : confirmed) {
        if (const auto* local = local_draft(peer); local && local->dirty) {
            continue;
        }
        const auto revision = stage_local_draft(draft);
        (void)acknowledge_local_draft(peer, revision);
    }
}

void ChatStore::set_account_scope(std::string scope) {
    if (account_data().account_scope != scope) {
        clear();
        account_data().account_scope = std::move(scope);
    }
}

void ChatStore::set_current_user(std::string user_id) {
    if (!account_data().current_user_id.empty() && account_data().current_user_id != user_id) clear();
    account_data().current_user_id = std::move(user_id);
}

void ChatStore::set_selected_read_active(bool active) {
    if (selected_read_active_ == active) return;
    selected_read_active_ = active;
    if (active && !selected_conversation_id_.empty())
        set_selected_conversation(selected_conversation_id_);
}

void ChatStore::set_selected_conversation(std::string conversation_id) {
    selected_conversation_id_ = std::move(conversation_id);
    if (!selected_conversation_id_.empty()) {
        auto selected = std::find_if(account_data().conversations.begin(), account_data().conversations.end(), [&](const auto& conversation) {
            return conversation.conversation_id == selected_conversation_id_;
        });
        if (selected != account_data().conversations.end()) {
            if (selected_read_active_) selected->unread_count = 0;
        } else selected_conversation_id_.clear();
    }
}

void ChatStore::ensure_local_conversation(
    std::string conversation_id,
    std::string title,
    std::vector<std::string> participants) {
    auto& conversation = ensure_conversation(conversation_id);
    if (!title.empty()) conversation.title = std::move(title);
    if (!participants.empty()) conversation.participant_user_ids = std::move(participants);
}

bool ChatStore::apply_message_mentions(const backend::MessageMentionsResult& result) {
    const auto& state = result.state;
    if (!result.ok || !valid_mention_state(state, current_user_id(), state.conversation_id)) {
        return false;
    }
    auto& peers = account_data().conversations;
    const auto peer = std::find_if(peers.begin(), peers.end(), [&](const auto& item) {
        return item.conversation_id == state.conversation_id;
    });
    if (peer == peers.end()) {
        return false;
    }
    if (peer->mention_state && state.version == peer->mention_state->version
            && state != *peer->mention_state) {
        return false;
    }
    std::unordered_set<std::string> identifiers;
    for (const auto& row : result.messages) {
        if (row.message_id.empty() || !identifiers.insert(row.message_id).second
                || row.status.version > state.version
                || !valid_mention_status(row.status, current_user_id())) {
            return false;
        }
        const auto message = std::find_if(peer->messages.begin(), peer->messages.end(), [&](const auto& item) {
            return item.message_id == row.message_id;
        });
        if (message != peer->messages.end() && message->mention_status
                && row.status.version == message->mention_status->version
                && row.status != *message->mention_status) {
            return false;
        }
    }
    if (!peer->mention_state || state.version > peer->mention_state->version) {
        peer->mention_state = state;
    }
    for (const auto& row : result.messages) {
        const auto message = std::find_if(peer->messages.begin(), peer->messages.end(), [&](const auto& item) {
            return item.message_id == row.message_id;
        });
        if (message != peer->messages.end() && (!message->mention_status
                || row.status.version > message->mention_status->version)) {
            message->mention_status = row.status;
        }
    }
    return true;
}

void ChatStore::apply_sync(const backend::SyncResult& sync) {
    if (!valid_sync_groups(sync)
            || !valid_sync_mentions(sync, account_data().conversations, current_user_id())) {
        return;
    }
    std::unordered_map<std::string, std::vector<Message>> local_pending;
    for (const auto& conversation : account_data().conversations) {
        auto pending = owned_local_pending(conversation, account_data().current_user_id);
        if (!pending.empty()) {
            local_pending.emplace(conversation.conversation_id, std::move(pending));
        }
    }
    auto previous_conversations = std::move(account_data().conversations);
    account_data().conversations.clear();
    for (const auto& source : sync.conversations) {
        Conversation conversation;
        conversation.conversation_id = source.conversation_id;
        conversation.title = source.title;
        conversation.peer_kind = source.peer_kind;
        conversation.roles = source.roles;
        conversation.channel_username = source.channel_username;
        conversation.channel_description = source.channel_description;
        conversation.group_permissions = source.group_permissions.value_or(0);
        conversation.group_member_tags = source.group_member_tags.value_or(backend::GroupMemberTagSnapshot{});
        conversation.auto_delete_seconds = source.auto_delete_seconds;
        conversation.avatar_attachment_id = source.avatar_attachment_id;
        conversation.participant_user_ids = source.participant_user_ids;
        merge_user_display_names(conversation, source.user_display_names, source.version);
        conversation.read_markers = source.read_markers;
        conversation.unread_count = static_cast<std::size_t>((std::max)(0LL, source.unread_count.value_or(0)));
        conversation.sync_version = source.version;
        // A fresh full bootstrap is authoritative over cached watermarks.
        conversation.unread_state_version = (std::max)(0, source.version);
        conversation.history_next_before_message_id = source.next_before_message_id;
        conversation.history_has_more = source.has_more;
        merge_preferences(conversation, source, true);
        const auto previous = std::find_if(previous_conversations.begin(), previous_conversations.end(),
            [&](const auto& item) { return item.conversation_id == source.conversation_id; });
        const auto previous_media = previous == previous_conversations.end()
            ? MediaReadIndex{} : media_read_index(previous->messages);
        if (previous != previous_conversations.end()) {
            conversation.mention_state = previous->mention_state;
        }
        if (source.mention_state && valid_mention_state(*source.mention_state,
                current_user_id(), source.conversation_id)
                && (!conversation.mention_state
                    || source.mention_state->version > conversation.mention_state->version)) {
            conversation.mention_state = source.mention_state;
        }
        for (const auto& message : source.messages) {
            auto incoming = message_from_synced(source.conversation_id, message);
            if (incoming.mention_status && !valid_mention_status(*incoming.mention_status, current_user_id())) {
                incoming.mention_status.reset();
            }
            if (previous != previous_conversations.end()) {
                const auto old = std::find_if(previous->messages.begin(), previous->messages.end(), [&](const auto& row) {
                    return row.message_id == incoming.message_id;
                });
                if (old != previous->messages.end() && old->mention_status
                        && (!incoming.mention_status || incoming.mention_status->version <= old->mention_status->version)) {
                    incoming.mention_status = old->mention_status;
                }
            }
            preserve_media_read(incoming, previous_media);
            preserve_message_deletion(incoming);
            conversation.messages.push_back(std::move(incoming));
        }
        if (!conversation.messages.empty()) {
            conversation.last_message_id = conversation.messages.back().message_id;
        }
        if (const auto pending = local_pending.find(conversation.conversation_id); pending != local_pending.end()) {
            append_local_pending(conversation, pending->second, account_data().deleted_message_ids);
        }
        account_data().conversations.push_back(std::move(conversation));
    }
    if (selected_conversation_id_.empty() && !account_data().conversations.empty()) {
        selected_conversation_id_ = account_data().conversations.front().conversation_id;
    }
    if (!selected_conversation_id_.empty()) {
        auto selected = std::find_if(account_data().conversations.begin(), account_data().conversations.end(), [&](const auto& conversation) {
            return conversation.conversation_id == selected_conversation_id_;
        });
        if (selected != account_data().conversations.end()) {
            if (selected_read_active_) selected->unread_count = 0;
        } else selected_conversation_id_.clear();
    }
}

std::vector<backend::MessageMediaReadTarget> ChatStore::media_read_targets(
        const std::string& attachment_id) const {
    std::vector<backend::MessageMediaReadTarget> result;
    if (attachment_id.empty() || account_data().current_user_id.empty()) {
        return result;
    }
    for (const auto& conversation : account_data().conversations) {
        for (const auto& message : conversation.messages) {
            if (message.attachment_id == attachment_id && eligible_media_read(message)
                    && message.media_unread == std::optional<bool>(true)
                    && !message.sender_user_id.empty()
                    && message.sender_user_id != account_data().current_user_id) {
                result.push_back({conversation.conversation_id, message.message_id, attachment_id});
            }
        }
    }
    return result;
}

bool ChatStore::apply_media_read(const backend::MessageMediaReadResult& result) {
    if (!result.ok || account_data().current_user_id.empty()) {
        return false;
    }
    const auto& target = result.target;
    for (auto& conversation : account_data().conversations) {
        if (conversation.conversation_id != target.conversation_id) {
            continue;
        }
        for (auto& message : conversation.messages) {
            if (message.message_id == target.message_id && message.attachment_id == target.attachment_id
                    && eligible_media_read(message) && message.media_unread.has_value()) {
                message.media_unread = false;
                return true;
            }
        }
    }
    return false;
}

void ChatStore::apply_incremental_sync(const backend::SyncResult& sync) {
    if (!valid_sync_groups(sync)
            || !valid_sync_mentions(sync, account_data().conversations, current_user_id())) {
        return;
    }
    if (sync.full_snapshot) {
        apply_sync(sync);
        return;
    }
    for (const auto& id : sync.removed_conversation_ids) {
        std::erase_if(account_data().conversations, [&](const auto& conversation) { return conversation.conversation_id == id; });
        if (selected_conversation_id_ == id) selected_conversation_id_.clear();
    }
    for (const auto& source : sync.conversations) {
        auto& conversation = ensure_conversation(source.conversation_id);
        const auto previous_unread = capture_unread_state(conversation);
        const auto previous_preferences = capture_preferences_state(conversation);
        const auto previous_mentions = conversation.mention_state;
        const auto pending = source.full_snapshot
            ? owned_local_pending(conversation, account_data().current_user_id) : std::vector<Message>{};
        auto previous_messages = source.full_snapshot
            ? std::move(conversation.messages) : std::vector<Message>{};
        const auto previous_media = media_read_index(previous_messages);
        if (source.full_snapshot) {
            auto previous_names = std::move(conversation.user_display_names);
            const auto previous_names_version = conversation.user_names_version;
            conversation = Conversation{};
            conversation.conversation_id = source.conversation_id;
            conversation.user_display_names = std::move(previous_names);
            conversation.user_names_version = previous_names_version;
            merge_preference_state(conversation, previous_preferences);
            conversation.mention_state = previous_mentions;
        }
        conversation.title = source.title;
        conversation.peer_kind = source.peer_kind;
        conversation.roles = source.roles;
        conversation.channel_username = source.channel_username;
        conversation.channel_description = source.channel_description;
        if (source.group_permissions) conversation.group_permissions = *source.group_permissions;
        if (source.group_member_tags && source.group_member_tags->revision >= conversation.group_member_tags.revision)
            conversation.group_member_tags = *source.group_member_tags;
        conversation.auto_delete_seconds = source.auto_delete_seconds;
        conversation.avatar_attachment_id = source.avatar_attachment_id;
        conversation.participant_user_ids = source.participant_user_ids;
        merge_user_display_names(conversation, source.user_display_names, source.version);
        if (!source.read_markers.empty()) {
            conversation.read_markers = source.read_markers;
        }
        if (source.version > conversation.sync_version) {
            conversation.sync_version = source.version;
        }
        if (!source.next_before_message_id.empty() || source.has_more) {
            conversation.history_next_before_message_id = source.next_before_message_id;
            conversation.history_has_more = source.has_more;
        }
        merge_preferences(conversation, source, false);
        if (source.mention_state) {
            backend::MessageMentionsResult mention_update;
            mention_update.ok = true;
            mention_update.state = *source.mention_state;
            for (const auto& change : source.changes) {
                if (change.mention_status) {
                    const auto found = std::find_if(mention_update.messages.begin(), mention_update.messages.end(),
                        [&](const auto& row) { return row.message_id == change.message_id; });
                    if (found == mention_update.messages.end()) {
                        mention_update.messages.push_back({change.message_id, *change.mention_status});
                    }
                }
            }
            apply_message_mentions(mention_update);
        }
        for (const auto& message : source.messages) {
            auto incoming = message_from_synced(source.conversation_id, message);
            preserve_media_read(incoming, previous_media);
            if (source.full_snapshot) {
                const auto old = std::find_if(previous_messages.begin(), previous_messages.end(), [&](const auto& row) {
                    return row.message_id == incoming.message_id;
                });
                if (old != previous_messages.end() && old->mention_status
                        && (!incoming.mention_status || incoming.mention_status->version <= old->mention_status->version)) {
                    incoming.mention_status = old->mention_status;
                }
            }
            upsert_message(std::move(incoming), false);
        }
        if (source.unread_count) {
            conversation.unread_count = static_cast<std::size_t>((std::max)(0LL, *source.unread_count));
            conversation.unread_state_version = (std::max)(0, source.version);
        }
        for (const auto& change : source.changes) {
            if (change.business_bot) {
                if (auto* message = find_message(account_data().conversations, source.conversation_id, change.message_id)) {
                    message->business_bot = change.business_bot;
                }
            }
            if (change.kind == "message_edited") {
                apply_message_edited(source.conversation_id, change.message_id, change.text, change.formatting);
            } else if (change.kind == "message_deleted") {
                apply_message_deleted(source.conversation_id, change.message_id);
            } else if (change.kind == "read_marker") {
                apply_read_marker(source.conversation_id,
                                  change.reader_user_id,
                                  change.last_read_message_id);
            } else if (change.kind == "media_read"
                    && change.media_unread == std::optional<bool>(false)) {
                backend::MessageMediaReadResult read;
                read.ok = true;
                read.target = {source.conversation_id, change.message_id, change.attachment_id};
                apply_media_read(read);
            } else if (change.kind == "message_reaction_updated") {
                apply_reaction_summary(source.conversation_id,
                                       change.message_id,
                                       change.reaction_summary);
            } else if (change.kind == "message_pin_updated") {
                apply_pin_state(source.conversation_id,
                                change.message_id,
                                change.pinned);
            } else if (change.kind == "poll_updated" && change.poll) {
                apply_poll_snapshot(source.conversation_id, change.message_id, *change.poll);
            } else if (change.kind == "checklist_updated" && change.checklist) {
                apply_checklist_snapshot(source.conversation_id, change.message_id, *change.checklist);
            }
            if (change.version > conversation.sync_version) {
                conversation.sync_version = change.version;
            }
        }
        if (!source.unread_count || source.version < previous_unread.version) {
            conversation.unread_state_version = previous_unread.version;
            apply_unread_state(previous_unread);
        }
        append_local_pending(conversation, pending, account_data().deleted_message_ids);
    }
    if (selected_conversation_id_.empty() && !account_data().conversations.empty()) {
        selected_conversation_id_ = account_data().conversations.front().conversation_id;
    }
    if (!selected_conversation_id_.empty()) {
        auto selected = std::find_if(account_data().conversations.begin(), account_data().conversations.end(), [&](const auto& conversation) {
            return conversation.conversation_id == selected_conversation_id_;
        });
        if (selected != account_data().conversations.end()) {
            if (selected_read_active_) selected->unread_count = 0;
        } else selected_conversation_id_.clear();
    }
}

void ChatStore::apply_history_page(const backend::SyncResult& sync) {
    for (const auto& source : sync.conversations) {
        auto& conversation = ensure_conversation(source.conversation_id);
        const auto previous_unread = capture_unread_state(conversation);
        conversation.title = source.title;
        conversation.peer_kind = source.peer_kind;
        conversation.roles = source.roles;
        conversation.channel_username = source.channel_username;
        conversation.channel_description = source.channel_description;
        if (source.group_permissions) conversation.group_permissions = *source.group_permissions;
        if (source.group_member_tags && source.group_member_tags->revision >= conversation.group_member_tags.revision)
            conversation.group_member_tags = *source.group_member_tags;
        conversation.auto_delete_seconds = source.auto_delete_seconds;
        conversation.avatar_attachment_id = source.avatar_attachment_id;
        conversation.participant_user_ids = source.participant_user_ids;
        merge_user_display_names(conversation, source.user_display_names, source.version);
        if (!source.read_markers.empty()) {
            conversation.read_markers = source.read_markers;
        }
        if (source.version > conversation.sync_version) {
            conversation.sync_version = source.version;
        }
        conversation.history_next_before_message_id = source.next_before_message_id;
        conversation.history_has_more = source.has_more;
        merge_preferences(conversation, source, false);
        for (auto it = source.messages.rbegin(); it != source.messages.rend(); ++it) {
            const auto exists = std::find_if(
                conversation.messages.begin(),
                conversation.messages.end(),
                [&](const auto& current) { return current.message_id == it->message_id; });
            if(exists!=conversation.messages.end()) { if(it->deleted) { exists->deleted=true; preserve_message_deletion(*exists); } continue; }
            auto incoming=message_from_synced(source.conversation_id,*it); preserve_message_deletion(incoming);
            conversation.messages.insert(conversation.messages.begin(),std::move(incoming));
        }
        if (conversation.last_message_id.empty() && !conversation.messages.empty()) {
            conversation.last_message_id = conversation.messages.back().message_id;
        }
        if (source.unread_count && source.version >= previous_unread.version) {
            auto state = capture_unread_state(conversation);
            state.version = (std::max)(0, source.version);
            state.unread_count = (std::max)(0LL, *source.unread_count);
            apply_unread_state(state);
        } else {
            apply_unread_state(previous_unread);
        }
    }
}

void ChatStore::apply_scheduled_snapshot(const backend::ScheduledMessagesResult& result) {
    if (!result.ok) return;
    const auto conversation = std::find_if(account_data().conversations.begin(), account_data().conversations.end(), [&](const auto& value) {
        return value.conversation_id == result.conversation_id;
    });
    if (conversation == account_data().conversations.end()) return;
    auto& messages = conversation->messages;
    std::erase_if(messages, [](const auto& message) {
        const bool owned_intent = backend::valid_text_send_request_id(message.send_request_id) &&
                                  (message.delivery_state == "pending" || message.delivery_state == "failed");
        return message.scheduled && !owned_intent;
    });
    for (const auto& incoming : result.messages) {
        if (!incoming.scheduled || incoming.deleted || incoming.sender_user_id != account_data().current_user_id || incoming.message_id.empty()) continue;
        const auto exists = std::find_if(messages.begin(), messages.end(), [&](const auto& current) {
            return current.message_id == incoming.message_id;
        });
        if (exists == messages.end()) messages.push_back(message_from_synced(result.conversation_id, incoming));
    }
}

void ChatStore::apply_sent_message(const std::string& conversation_id,
                                          const backend::MessageResult& message) {
    if (!message.ok || (message.business_bot
            && !transport::valid_business_bot_author(*message.business_bot, message.sender_user_id))
            || !media::valid_media_group_id(message.grouped_id)
            || (!message.grouped_id.empty() && (message.mime_type != "image/png" || message.attachment_id.empty()))) {
        return;
    }
    upsert_message(message_from_result(conversation_id, message), false);
}

std::string ChatStore::add_pending_message(const std::string& conversation_id,
                                                  const std::string& text,
                                                  long long created_at_ms,
                                                  const std::string& reply_to_message_id,
                                                  const backend::TextFormatting& formatting) {
    Message message;
    message.conversation_id = conversation_id;
    message.message_id = next_local_message_id(account_data().local_message_counter, account_data().conversations, account_data().deleted_message_ids);
    message.sender_user_id = account_data().current_user_id;
    message.text = text;
    message.reply_to_message_id = reply_to_message_id;
    message.formatting = formatting;
    message.created_at_ms = created_at_ms > 0 ? created_at_ms : now_ms();
    message.delivery_state = "pending";
    upsert_message(message, false);
    return message.message_id;
}

std::string ChatStore::new_send_request_id() const {
    std::string request_id;
    try {
        std::random_device random;
        for (int attempt = 0; attempt < 4 && request_id.empty(); ++attempt) {
            std::ostringstream encoded;
            encoded << std::hex << std::setfill('0');
            for (int word = 0; word < 4; ++word) {
                encoded << std::setw(8) << static_cast<std::uint32_t>(random());
            }
            const auto candidate = encoded.str();
            const bool used = std::any_of(account_data().conversations.begin(), account_data().conversations.end(), [&](const auto& peer) {
                return std::any_of(peer.messages.begin(), peer.messages.end(), [&](const auto& message) {
                    return message.send_request_id == candidate || (message.send_forward_source
                        && message.send_forward_source->comment
                        && message.send_forward_source->comment->request_id == candidate);
                });
            });
            if (!used) {
                request_id = candidate;
            }
        }
    } catch (const std::exception&) {
        return {};
    }
    return request_id;
}

std::string ChatStore::add_pending_text_send(const std::string& conversation_id, const std::string& text,
    const backend::MessageSendOptions& options, const backend::TextFormatting& formatting) {
    if (account_data().current_user_id.empty() || conversation_id.empty() || text.empty() ||
        !backend::valid_message_send_options(options) || options.media_clear_draft.has_value()) {
        return {};
    }
    auto request_id = new_send_request_id();
    if (request_id.empty()) {
        return {};
    }
    const auto local_id = add_pending_message(conversation_id, text, 0, options.reply_to_message_id, formatting);
    auto* pending = find_message(account_data().conversations, conversation_id, local_id);
    pending->send_request_id = std::move(request_id);
    pending->silent = options.silent;
    pending->scheduled_at_ms = options.scheduled_at_ms;
    pending->scheduled = options.scheduled_at_ms > 0;
    pending->schedule_repeat_period = options.schedule_repeat_period;
    pending->send_clear_draft = options.clear_draft;
    return local_id;
}

std::optional<PendingTextSend> ChatStore::pending_text_send(const std::string& conversation_id,
    const std::string& local_message_id) const {
    const auto* message = find_message(account_data().conversations, conversation_id, local_message_id);
    if (!message || !local_pending_identity(*message, account_data().current_user_id)
            || message->conversation_id != conversation_id || !backend::valid_send_request_id(message->send_request_id)
            || !text_send_metadata(*message)) {
        return {};
    }
    return PendingTextSend{
        message->message_id,
        conversation_id,
        message->sender_user_id,
        message->send_request_id,
        message->text,
        original_send_options(*message),
        message->formatting};
}

std::optional<PendingTextSend> ChatStore::retry_pending_text_send(const std::string& conversation_id,
    const std::string& local_message_id) {
    auto intent = pending_text_send(conversation_id, local_message_id);
    if (!intent) {
        return {};
    }
    return mark_send_retry(conversation_id, local_message_id) ? intent : std::nullopt;
}

std::vector<PendingTextSend> ChatStore::add_pending_text_send_batch(
    const std::vector<std::string>& conversation_ids, const std::string& text,
    const backend::MessageSendOptions& options, const backend::TextFormatting& formatting) {
    if (conversation_ids.empty() || account_data().current_user_id.empty() || text.empty()
        || options.clear_draft || options.media_clear_draft.has_value()
        || !backend::valid_message_send_options(options)) {
        return {};
    }
    std::set<std::string> unique;
    for (const auto& id : conversation_ids) {
        if (id.empty() || !unique.insert(id).second
            || std::none_of(account_data().conversations.begin(), account_data().conversations.end(),
                [&](const auto& peer) { return peer.conversation_id == id; })) {
            return {};
        }
    }
    std::vector<PendingTextSend> result;
    for (const auto& id : conversation_ids) {
        const auto local = add_pending_text_send(id, text, options, formatting);
        const auto intent = pending_text_send(id, local);
        if (!intent) {
            if (!result.empty()) {
                (void)rollback_pending_text_send_batch(result);
            }
            return {};
        }
        result.push_back(*intent);
    }
    return result;
}

bool ChatStore::rollback_pending_text_send_batch(const std::vector<PendingTextSend>& intents) {
    if (intents.empty()) {
        return false;
    }
    std::set<std::string> targets;
    for (const auto& intent : intents) {
        const auto current = pending_text_send(intent.conversation_id, intent.local_message_id);
        const auto* row = find_message(account_data().conversations, intent.conversation_id, intent.local_message_id);
        const auto* draft = local_draft(intent.conversation_id);
        if (!targets.insert(intent.conversation_id).second || !current || !row || row->delivery_state != "pending"
            || current->sender_user_id != account_data().current_user_id || current->options.clear_draft
            || current->sender_user_id != intent.sender_user_id || current->request_id != intent.request_id
            || current->text != intent.text || current->options != intent.options
            || !equal_formatting(current->formatting, intent.formatting)
            || (draft && draft->submitted_request_id == intent.request_id)
            || !unconfirmed_photo_album_forwards(*current).empty()
            || !unconfirmed_message_forwards(*current).empty()
            || !unconfirmed_attachment_sends(*current).empty()) {
            return false;
        }
    }
    for (const auto& intent : intents) {
        auto& peer = ensure_conversation(intent.conversation_id);
        std::erase_if(peer.messages, [&](const auto& row) { return row.message_id == intent.local_message_id; });
    }
    // Local rows never replaced a server last-message ID or incremented unread.
    // Keep counter gaps so a later operation cannot reuse a rolled-back identity.
    return true;
}

bool ChatStore::mark_send_retry(const std::string& conversation_id, const std::string& local_message_id) {
    auto* message = find_message(account_data().conversations, conversation_id, local_message_id);
    if (!message || message->delivery_state != "failed") {
        return false;
    }
    message->delivery_state = "pending";
    message->delivery_error.clear();
    return true;
}

std::string ChatStore::add_pending_attachment_message(const std::string& conversation_id,
                                                             const std::string& caption,
                                                             const std::string& filename,
                                                             const std::string& mime_type,
                                                             long long size_bytes,
                                                             long long created_at_ms,
                                                             std::optional<media::DocumentMedia> document_media,
                                                             const backend::MessageSendOptions& options) {
    if (!backend::valid_message_send_options(options) || !options.clear_draft) {
        return {};
    }
    if (options.media_clear_draft.has_value()
            && (account_data().current_user_id.empty() || conversation_id.empty()
                || filename.empty() || mime_type.empty() || size_bytes <= 0)) {
        return {};
    }
    Message message;
    message.conversation_id = conversation_id;
    message.message_id = next_local_message_id(account_data().local_message_counter, account_data().conversations, account_data().deleted_message_ids);
    message.sender_user_id = account_data().current_user_id;
    message.text = caption;
    message.created_at_ms = created_at_ms > 0 ? created_at_ms : now_ms();
    message.delivery_state = "pending";
    message.attachment_id = "pending";
    message.filename = filename;
    message.mime_type = mime_type;
    message.document_media = media::normalized_document_media(std::move(document_media));
    message.size_bytes = size_bytes;
    message.reply_to_message_id = options.reply_to_message_id;
    message.silent = options.silent;
    message.scheduled_at_ms = options.scheduled_at_ms;
    message.scheduled = options.scheduled_at_ms > 0;
    message.schedule_repeat_period = options.schedule_repeat_period;
    message.send_media_clear_draft = options.media_clear_draft;
    upsert_message(message, false);
    return message.message_id;
}

std::string ChatStore::add_pending_attachment_send(
        const std::string& conversation_id, const std::string& caption, const std::string& filename,
        const std::string& mime_type, long long size_bytes, const backend::MessageSendOptions& options,
        const backend::TextFormatting& formatting, std::optional<media::DocumentMedia> document_media) {
    if (account_data().account_scope.empty() || account_data().current_user_id.empty()
            || conversation_id.empty() || filename.empty() || mime_type.empty() || size_bytes <= 0
            || size_bytes > static_cast<long long>(backend::attachment_upload_max_bytes)
            || !options.clear_draft || options.media_clear_draft.value_or(false)
            || !backend::valid_message_send_options(options)
            || (document_media && !media::valid_document_media_for_mime(*document_media, mime_type))) {
        return {};
    }
    const auto request_id = new_send_request_id();
    if (request_id.empty()) {
        return {};
    }
    const auto local = add_pending_attachment_message(conversation_id, caption, filename, mime_type, size_bytes,
        0, std::move(document_media), options);
    auto* pending = find_message(account_data().conversations, conversation_id, local);
    if (!pending) {
        return {};
    }
    pending->send_request_id = request_id;
    pending->send_body_key = request_id;
    pending->formatting = formatting;
    return local;
}

std::optional<PendingAttachmentSend> ChatStore::pending_attachment_send(
        const std::string& conversation_id, const std::string& local_message_id) const {
    const auto* message = find_message(account_data().conversations, conversation_id, local_message_id);
    if (account_data().account_scope.empty() || !message
            || !local_pending_identity(*message, account_data().current_user_id)
            || message->conversation_id != conversation_id || !reliable_attachment_metadata(*message)) {
        return {};
    }
    return attachment_intent(*message);
}

bool ChatStore::link_attachment_comment(const PendingAttachmentSend& photo, const PendingTextSend& comment) {
    auto* row = find_message(account_data().conversations, photo.conversation_id, photo.local_message_id);
    const auto current = pending_attachment_send(photo.conversation_id, photo.local_message_id);
    const auto text = pending_text_send(comment.conversation_id, comment.local_message_id);
    if (!row || !current || !text || current->comment || row->delivery_state != "pending"
            || current->request_id != photo.request_id || current->body_key != photo.body_key
            || current->sender_user_id != comment.sender_user_id || photo.conversation_id != comment.conversation_id
            || text->request_id != comment.request_id || text->options.clear_draft
            || text->options.media_clear_draft || !text->options.reply_to_message_id.empty()
            || text->options.schedule_repeat_period || text->options.silent != photo.options.silent
            || text->options.scheduled_at_ms != photo.options.scheduled_at_ms
            || photo.options.media_clear_draft != std::optional(false) || photo.document_media
            || photo.mime_type != "image/png" || !photo.options.reply_to_message_id.empty()
            || photo.options.schedule_repeat_period) {
        return false;
    }
    auto candidate = *current;
    candidate.comment = AttachmentCommentReference{comment.local_message_id, comment.request_id, {}};
    candidate.body_key += ".comment-photo";
    if (!valid_pending_attachment_send(candidate)) {
        return false;
    }
    row->send_body_key = candidate.body_key;
    row->send_attachment_comment = candidate.comment;
    return true;
}

std::optional<PendingTextSend> ChatStore::pending_attachment_comment(const PendingAttachmentSend& photo) const {
    const auto current = pending_attachment_send(photo.conversation_id, photo.local_message_id);
    if (!current || current->request_id != photo.request_id || !current->comment
            || !current->comment->confirmed_message_id.empty()) {
        return {};
    }
    const auto comment = pending_text_send(photo.conversation_id, current->comment->local_message_id);
    return comment && comment->request_id == current->comment->request_id
        && comment->sender_user_id == current->sender_user_id && !comment->options.clear_draft
        && !comment->options.media_clear_draft && comment->options.reply_to_message_id.empty()
        && !comment->options.schedule_repeat_period && comment->options.silent == current->options.silent
        && comment->options.scheduled_at_ms == current->options.scheduled_at_ms ? comment : std::nullopt;
}

bool ChatStore::attachment_comment_confirmed(const PendingAttachmentSend& photo) const {
    const auto current = pending_attachment_send(photo.conversation_id, photo.local_message_id);
    return current && current->request_id == photo.request_id
        && (!current->comment || !current->comment->confirmed_message_id.empty());
}

std::vector<PendingAttachmentSend> ChatStore::unconfirmed_attachment_sends(const PendingTextSend& comment) const {
    std::vector<PendingAttachmentSend> result;
    for (const auto& peer : account_data().conversations) {
        if (peer.conversation_id != comment.conversation_id) {
            continue;
        }
        for (const auto& row : peer.messages) {
            if (const auto intent = pending_attachment_send(peer.conversation_id, row.message_id);
                    intent && intent->comment && intent->comment->confirmed_message_id.empty()
                    && intent->comment->local_message_id == comment.local_message_id
                    && intent->comment->request_id == comment.request_id
                    && intent->sender_user_id == comment.sender_user_id) {
                result.push_back(*intent);
            }
        }
    }
    return result;
}

void ChatStore::confirm_attachment_comments(const PendingTextSend& comment, const std::string& message_id) {
    for (auto& peer : account_data().conversations) {
        if (peer.conversation_id != comment.conversation_id) {
            continue;
        }
        for (auto& row : peer.messages) {
            auto& dependency = row.send_attachment_comment;
            if (dependency && dependency->confirmed_message_id.empty()
                    && dependency->local_message_id == comment.local_message_id
                    && dependency->request_id == comment.request_id && row.sender_user_id == comment.sender_user_id) {
                dependency->confirmed_message_id = message_id;
            }
        }
    }
}

bool ChatStore::rollback_pending_attachment_sends(const std::vector<PendingAttachmentSend>& photos) {
    if (photos.empty()) {
        return false;
    }
    std::set<std::pair<std::string, std::string>> unique;
    for (const auto& photo : photos) {
        const auto current = pending_attachment_send(photo.conversation_id, photo.local_message_id);
        const auto* row = find_message(account_data().conversations, photo.conversation_id, photo.local_message_id);
        if (!current || !row || row->delivery_state != "pending"
                || !unique.emplace(photo.conversation_id, photo.local_message_id).second
                || current->request_id != photo.request_id || current->body_key != photo.body_key
                || current->comment != photo.comment || current->text != photo.text
                || current->filename != photo.filename || current->mime_type != photo.mime_type
                || current->size_bytes != photo.size_bytes || current->options != photo.options
                || !equal_formatting(current->formatting, photo.formatting)
                || (current->comment && !current->comment->confirmed_message_id.empty())) {
            return false;
        }
    }
    for (const auto& photo : photos) {
        auto& peer = ensure_conversation(photo.conversation_id);
        std::erase_if(peer.messages, [&](const auto& row) { return row.message_id == photo.local_message_id; });
    }
    return true;
}

std::optional<PendingAttachmentSend> ChatStore::retry_pending_attachment_send(
        const std::string& conversation_id, const std::string& local_message_id) {
    const auto intent = pending_attachment_send(conversation_id, local_message_id);
    return intent && mark_send_retry(conversation_id, local_message_id) ? intent : std::nullopt;
}

std::optional<PendingPhotoAlbumSend> ChatStore::add_pending_photo_album_send(
        const std::string& conversation_id, const std::vector<backend::PhotoAlbumUploadPart>& photos,
        const backend::MessageSendOptions& options) {
    return add_pending_album_send(conversation_id, photos, options, false);
}

std::optional<PendingPhotoAlbumSend> ChatStore::add_pending_media_album_send(
        const std::string& conversation_id, const std::vector<backend::PhotoAlbumUploadPart>& parts,
        const backend::MessageSendOptions& options) {
    return add_pending_album_send(conversation_id, parts, options, true);
}

std::optional<PendingPhotoAlbumSend> ChatStore::add_pending_album_send(
        const std::string& conversation_id, const std::vector<backend::PhotoAlbumUploadPart>& photos,
        const backend::MessageSendOptions& options, bool media_album) {
    if (photos.size() < 2 || photos.size() > media::media_group_max_items || options.media_clear_draft.value_or(false)) {
        return {};
    }
    const bool has_video = std::any_of(photos.begin(), photos.end(), [](const auto& part) {
        return media::is_regular_album_video(part.document_media, part.mime_type);
    });
    if (has_video != media_album
            || std::any_of(photos.begin(), photos.end(), [&](const auto& part) {
                return media_album ? !media::is_album_member(part.document_media, part.mime_type)
                    : part.mime_type != "image/png" || part.document_media.has_value();
            })) {
        return {};
    }
    PendingPhotoAlbumSend intent;
    intent.account_scope = account_scope();
    intent.conversation_id = conversation_id;
    intent.sender_user_id = current_user_id();
    intent.request_id = new_send_request_id();
    intent.grouped_id = "media_group_" + intent.request_id;
    intent.options = options;
    intent.options.media_clear_draft = false;
    auto counter = account_data().local_message_counter;
    for (std::size_t index = 0; index < photos.size(); ++index) {
        const auto& photo = photos[index];
        intent.parts.push_back({
            next_local_message_id(counter, account_data().conversations, account_data().deleted_message_ids),
            intent.request_id + ".part." + std::to_string(index), photo.filename,
            static_cast<long long>(photo.content.size()), photo.text, photo.formatting,
            photo.mime_type, photo.document_media,
        });
    }
    if (!valid_pending_photo_album_send(intent)) {
        return {};
    }
    if (std::any_of(local_drafts().begin(), local_drafts().end(), [&](const auto& entry) {
            return entry.second.submitted_request_id == intent.request_id;
        })) {
        return {};
    }
    for (const auto& peer : account_data().conversations) {
        if (std::any_of(peer.messages.begin(), peer.messages.end(), [&](const auto& row) {
                return row.grouped_id == intent.grouped_id;
            })) {
            return {};
        }
    }
    const auto found = std::find_if(account_data().conversations.begin(), account_data().conversations.end(),
        [&](const auto& peer) { return peer.conversation_id == conversation_id; });
    Conversation changed = found == account_data().conversations.end() ? Conversation{} : *found;
    changed.conversation_id = conversation_id;
    const auto timestamp = now_ms();
    for (std::size_t index = 0; index < intent.parts.size(); ++index) {
        const auto& part = intent.parts[index];
        Message message;
        message.message_id = part.local_message_id;
        message.conversation_id = conversation_id;
        message.sender_user_id = intent.sender_user_id;
        message.text = part.text;
        message.formatting = part.formatting;
        message.created_at_ms = timestamp;
        message.delivery_state = "pending";
        message.attachment_id = "pending";
        message.filename = part.filename;
        message.mime_type = part.mime_type;
        message.document_media = part.document_media;
        message.size_bytes = part.size_bytes;
        message.reply_to_message_id = options.reply_to_message_id;
        message.silent = options.silent;
        message.scheduled_at_ms = options.scheduled_at_ms;
        message.send_media_clear_draft = false;
        message.send_request_id = intent.request_id;
        message.send_body_key = part.body_key;
        message.grouped_id = intent.grouped_id;
        message.send_album_index = static_cast<int>(index);
        message.send_album_size = static_cast<int>(intent.parts.size());
        changed.messages.push_back(std::move(message));
    }
    static_assert(std::is_nothrow_move_assignable_v<Conversation>);
    if (found == account_data().conversations.end()) {
        account_data().conversations.push_back(std::move(changed));
    } else {
        *found = std::move(changed);
    }
    account_data().local_message_counter = counter;
    return intent;
}

std::optional<PendingPhotoAlbumSend> ChatStore::pending_photo_album_send(
        const std::string& conversation_id, const std::string& local_message_id) const {
    const auto* first = find_message(account_data().conversations, conversation_id, local_message_id);
    if (!first || !photo_album_member_metadata(*first)
            || !local_pending_identity(*first, current_user_id())) {
        return {};
    }
    PendingPhotoAlbumSend intent{account_scope(), conversation_id, first->sender_user_id,
        first->send_request_id, first->grouped_id, original_send_options(*first), {}};
    intent.parts.resize(static_cast<std::size_t>(first->send_album_size));
    std::vector<bool> seen(intent.parts.size());
    std::size_t count = 0;
    for (const auto& peer : account_data().conversations) {
        for (const auto& message : peer.messages) {
            if (message.send_request_id != intent.request_id) {
                continue;
            }
            if (peer.conversation_id != conversation_id || message.conversation_id != conversation_id
                    || !photo_album_member_metadata(message) || !local_pending_identity(message, current_user_id())
                    || message.grouped_id != intent.grouped_id || message.send_album_size != first->send_album_size
                    || message.delivery_state != first->delivery_state || original_send_options(message) != intent.options) {
                return {};
            }
            const auto index = static_cast<std::size_t>(message.send_album_index);
            if (seen[index] || index != count) {
                return {};
            }
            seen[index] = true;
            ++count;
            intent.parts[index] = {message.message_id, message.send_body_key, message.filename,
                message.size_bytes, message.text, message.formatting, message.mime_type, message.document_media};
        }
    }
    return count == intent.parts.size() && valid_pending_photo_album_send(intent)
        ? std::optional(std::move(intent)) : std::nullopt;
}

std::optional<PendingPhotoAlbumSend> ChatStore::retry_pending_photo_album_send(
        const std::string& conversation_id, const std::string& local_message_id) {
    const auto intent = pending_photo_album_send(conversation_id, local_message_id);
    const auto* first = find_message(account_data().conversations, conversation_id, local_message_id);
    if (!intent || !first || first->delivery_state != "failed") {
        return {};
    }
    auto& peer = ensure_conversation(conversation_id);
    auto changed = peer;
    for (auto& message : changed.messages) {
        if (message.send_request_id == intent->request_id) {
            message.delivery_state = "pending";
            message.delivery_error.clear();
        }
    }
    peer = std::move(changed);
    return intent;
}

bool ChatStore::fail_pending_photo_album_send(const PendingPhotoAlbumSend& intent, const std::string& error) {
    if (intent.parts.empty()) {
        return false;
    }
    const auto current = pending_photo_album_send(intent.conversation_id, intent.parts.front().local_message_id);
    if (!current || !same_album_intent(*current, intent)) {
        return false;
    }
    auto& peer = ensure_conversation(intent.conversation_id);
    auto changed = peer;
    for (auto& message : changed.messages) {
        if (message.send_request_id == intent.request_id) {
            message.delivery_state = "failed";
            message.delivery_error = error;
        }
    }
    peer = std::move(changed);
    return true;
}

namespace {

bool valid_photo_album_receipt(const ChatStore& store, const std::string& conversation_id,
        const std::string& actor, std::size_t count, const std::vector<std::string>& message_ids,
        const std::vector<backend::MessageResult>& messages, bool replayed, long long scheduled_at_ms = 0,
        bool allow_initial_due = false, bool media_album = false) {
    if (message_ids.size() != count || messages.size() > count || (!replayed && messages.size() != count)) {
        return false;
    }
    std::unordered_set<std::string> ids;
    for (const auto& identifier : message_ids) {
        if (identifier.empty() || identifier.size() > 256 || identifier.starts_with("local_")
                || identifier.find('\0') != std::string::npos || !ids.insert(identifier).second) {
            return false;
        }
        const auto* known = find_message(store.conversation_view(), conversation_id, identifier);
        if (known && known->sender_user_id != actor) {
            return false;
        }
    }
    std::size_t next_position = 0;
    std::string group;
    for (const auto& message : messages) {
        const auto found = std::find(message_ids.begin() + next_position, message_ids.end(), message.message_id);
        if (found == message_ids.end() || !message.ok || message.conversation_id != conversation_id
                || message.sender_user_id != actor || message.attachment_id.empty()
                || message.attachment_id == "pending" || message.filename.empty()
                || (media_album ? !media::is_album_member(message.document_media, message.mime_type)
                    : message.mime_type != "image/png" || message.document_media.has_value())
                || message.size_bytes <= 0 || message.size_bytes > (media::is_regular_album_video(
                    message.document_media, message.mime_type)
                    ? static_cast<long long>(backend::attachment_upload_max_bytes) : media::photo_max_bytes)
                || message.created_at_ms <= 0
                || message.grouped_id.empty() || !media::valid_media_group_id(message.grouped_id)
                || (!group.empty() && message.grouped_id != group)
                || (scheduled_at_ms ? (message.scheduled_at_ms < 0 || message.scheduled_at_ms > 253402300799999LL
                    || message.created_at_ms > 253402300799999LL
                    || message.scheduled != (message.scheduled_at_ms > 0)
                    || (message.scheduled && message.created_at_ms != message.scheduled_at_ms)
                    || (!replayed && (message.scheduled ? message.scheduled_at_ms != scheduled_at_ms
                        : (!allow_initial_due || message.created_at_ms < scheduled_at_ms)))
                    || (!replayed && message.scheduled != messages.front().scheduled))
                    : (message.scheduled || message.scheduled_at_ms))
                || message.schedule_repeat_period || message.contact_card || message.poll
                || message.checklist || message.call_action || message.pin_action || message.business_bot
                || !message.story_reply_to_id.empty()) {
            return false;
        }
        next_position = static_cast<std::size_t>(found - message_ids.begin()) + 1;
        group = message.grouped_id;
        const auto* known = find_message(store.conversation_view(), conversation_id, message.message_id);
        if (known && !known->deleted && known->grouped_id != message.grouped_id) {
            return false;
        }
    }
    return true;
}

} // namespace

bool ChatStore::resolve_pending_photo_album_send(
        const PendingPhotoAlbumSend& intent, const backend::PhotoAlbumSendResult& result) {
    if (intent.parts.empty() || !result.ok || result.conversation_id != intent.conversation_id
            || result.request_id != intent.request_id) {
        return false;
    }
    const auto current = pending_photo_album_send(intent.conversation_id, intent.parts.front().local_message_id);
    if (!current || !same_album_intent(*current, intent)
            || !valid_photo_album_receipt(*this, intent.conversation_id, intent.sender_user_id,
                intent.parts.size(), result.message_ids, result.messages, result.replayed,
                intent.options.scheduled_at_ms, true,
                std::any_of(intent.parts.begin(), intent.parts.end(), [](const auto& part) {
                    return media::is_regular_album_video(part.document_media, part.mime_type);
                }))) {
        return false;
    }
    for (const auto& message : result.messages) {
        const auto found = std::find(result.message_ids.begin(), result.message_ids.end(), message.message_id);
        const auto& part = intent.parts[static_cast<std::size_t>(found - result.message_ids.begin())];
        if (!message.forwarded_from_message_id.empty() || !message.forwarded_from_conversation_id.empty()
                || !message.forwarded_from_sender_user_id.empty() || !message.forwarded_from_name.empty()
                || message.mime_type != part.mime_type || message.document_media != part.document_media
                || (!result.replayed && (message.filename != part.filename || message.size_bytes != part.size_bytes
                    || message.text != part.text || !equal_formatting(message.formatting, part.formatting)
                    || message.silent != intent.options.silent
                    || message.reply_to_message_id != intent.options.reply_to_message_id))) {
            return false;
        }
    }
    return publish_send_receipt(intent.conversation_id, intent.request_id, result.message_ids, result.messages);
}

bool ChatStore::publish_send_receipt(const std::string& conversation_id,
        const std::string& request_id, const std::vector<std::string>& message_ids,
        const std::vector<backend::MessageResult>& messages, const std::string& ordered_after_message_id) {
    const std::unordered_set<std::string> ids(message_ids.begin(), message_ids.end());
    auto& peer = ensure_conversation(conversation_id);
    auto changed = peer;
    std::vector<Message> canonical;
    const auto deleted = account_data().deleted_message_ids.find(conversation_id);
    for (const auto& identifier : message_ids) {
        if (const auto* known = find_message(account_data().conversations, conversation_id, identifier)) {
            canonical.push_back(*known);
            continue;
        }
        const auto delivered = std::find_if(messages.begin(), messages.end(),
            [&](const auto& message) { return message.message_id == identifier; });
        if (delivered != messages.end()
                && (deleted == account_data().deleted_message_ids.end() || !deleted->second.contains(identifier))) {
            canonical.push_back(message_from_result(conversation_id, *delivered));
        }
    }
    std::vector<Message> published;
    published.reserve(changed.messages.size());
    bool inserted = false;
    for (auto& message : changed.messages) {
        const bool member = (message.send_request_id == request_id && (message.send_album_size > 0 || message.send_forward_source))
            || ids.contains(message.message_id);
        if (!member) {
            published.push_back(std::move(message));
        } else if (!inserted) {
            for (auto& row : canonical) {
                published.push_back(std::move(row));
            }
            inserted = true;
        }
    }
    changed.messages = std::move(published);
    for (const auto& message : messages) {
        const auto known = std::find_if(changed.messages.begin(), changed.messages.end(),
            [&](const auto& row) { return row.message_id == message.message_id; });
        if (known == changed.messages.end()) {
            continue;
        }
        const auto last = std::find_if(changed.messages.begin(), changed.messages.end(),
            [&](const auto& row) { return row.message_id == changed.last_message_id; });
        if (!known->deleted && !known->scheduled
                && (last == changed.messages.end() || known->created_at_ms > last->created_at_ms
                || (known->created_at_ms == last->created_at_ms
                    && (ids.contains(last->message_id) || last->message_id == ordered_after_message_id)))) {
            changed.last_message_id = known->message_id;
        }
    }
    peer = std::move(changed);
    return true;
}

std::optional<PendingMessageForward> ChatStore::add_pending_message_forward(
        const std::string& source_conversation_id, const std::string& source_message_id,
        const std::string& conversation_id, const backend::MessageForwardOptions& options,
        const std::optional<PendingTextSend>& comment) {
    const auto* source = find_message(account_data().conversations, source_conversation_id, source_message_id);
    return source ? add_pending_message_forward_impl(*source, conversation_id, options, comment)
        : std::nullopt;
}

std::optional<PendingMessageForward> ChatStore::add_pending_message_forward(
        const MessageForwardSourceSnapshot& source, const std::string& conversation_id,
        const backend::MessageForwardOptions& options, const std::optional<PendingTextSend>& comment) {
    if (source.account_scope != account_scope() || source.actor_user_id != current_user_id()
            || source.messages.size() != 1 || source.conversation_id.empty()
            || source.messages.front().conversation_id != source.conversation_id
            || !canonical_forward_message(source.messages.front())) {
        return {};
    }
    const auto& preview = source.messages.front();
    const auto deleted = account_data().deleted_message_ids.find(source.conversation_id);
    if (deleted != account_data().deleted_message_ids.end() && deleted->second.contains(preview.message_id)) {
        return {};
    }
    const auto* canonical = find_message(account_data().conversations, source.conversation_id, preview.message_id);
    return add_pending_message_forward_impl(canonical ? *canonical : preview, conversation_id, options, comment);
}

std::optional<PendingMessageForward> ChatStore::add_pending_message_forward_impl(const Message& source,
        const std::string& conversation_id, const backend::MessageForwardOptions& options,
        const std::optional<PendingTextSend>& comment) {
    if (!canonical_forward_message(source)) {
        return {};
    }
    const auto deleted = account_data().deleted_message_ids.find(source.conversation_id);
    if (deleted != account_data().deleted_message_ids.end() && deleted->second.contains(source.message_id)) {
        return {};
    }
    auto counter = account_data().local_message_counter;
    PendingMessageForward intent{account_scope(), conversation_id, current_user_id(),
        next_local_message_id(counter, account_data().conversations, account_data().deleted_message_ids),
        new_send_request_id(), source.conversation_id, source.message_id, options, {}};
    if (comment) {
        const auto original = pending_text_send(conversation_id, comment->local_message_id);
        if (!original || original->sender_user_id != intent.sender_user_id
                || comment->sender_user_id != original->sender_user_id
                || original->conversation_id != comment->conversation_id || original->request_id != comment->request_id
                || original->text != comment->text || original->options != comment->options
                || !equal_formatting(original->formatting, comment->formatting)
                || comment->options.scheduled_at_ms || comment->options.schedule_repeat_period
                || comment->options.silent != options.silent) {
            return {};
        }
        intent.comment = PhotoAlbumForwardCommentReference{comment->local_message_id, comment->request_id};
    }
    if (!valid_pending_message_forward(intent)) {
        return {};
    }
    auto message = source;
    message.message_id = intent.local_message_id;
    message.conversation_id = conversation_id;
    message.sender_user_id = intent.sender_user_id;
    message.created_at_ms = now_ms();
    message.edited = false;
    message.deleted = false;
    message.delivery_state = "pending";
    message.delivery_error.clear();
    message.preview_text.clear();
    message.reply_to_message_id.clear();
    message.story_reply_to_id.clear();
    // Recognized original-reference binding also makes earlier text readers
    // reject this pending operation. Presentation must use the intent options.
    message.forwarded_from_conversation_id = intent.source_conversation_id;
    message.forwarded_from_message_id = intent.source_message_id;
    message.forwarded_from_sender_user_id = source.forwarded_from_name.empty()
        ? (source.forwarded_from_sender_user_id.empty() ? source.sender_user_id : source.forwarded_from_sender_user_id)
        : std::string();
    message.forwarded_from_name = source.forwarded_from_name;
    message.reaction_summary.clear();
    message.pinned = false;
    message.silent = options.silent;
    message.business_bot.reset();
    message.media_unread.reset();
    message.mention_status.reset();
    message.grouped_id.clear();
    message.send_request_id = intent.request_id;
    message.send_clear_draft = true;
    message.send_media_clear_draft.reset();
    message.send_forward_source = PendingPhotoAlbumForwardSource{intent.source_conversation_id,
        intent.source_message_id, options, intent.comment, {}};
    if (message.poll) {
        message.poll->can_close = false;
        message.poll->can_add_option = false;
    }
    if (options.drop_media_captions && !message.poll && !message.attachment_id.empty()) {
        message.text.clear();
        message.formatting = {};
    }
    if (!message_forward_metadata(message)) {
        return {};
    }
    auto& peer = ensure_conversation(conversation_id);
    peer.messages.push_back(std::move(message));
    account_data().local_message_counter = counter;
    return intent;
}

std::optional<PendingMessageForward> ChatStore::pending_message_forward(
        const std::string& conversation_id, const std::string& local_message_id) const {
    const auto* row = find_message(account_data().conversations, conversation_id, local_message_id);
    if (!row || !message_forward_metadata(*row) || !local_pending_identity(*row, current_user_id())
            || row->conversation_id != conversation_id) {
        return {};
    }
    const auto& source = *row->send_forward_source;
    PendingMessageForward intent{account_scope(), conversation_id, row->sender_user_id, local_message_id,
        row->send_request_id, source.conversation_id, source.message_id, source.options, source.comment};
    if (!valid_pending_message_forward(intent)) {
        return {};
    }
    std::size_t matches = 0;
    std::size_t comment_keys = 0;
    for (const auto& peer : account_data().conversations) {
        for (const auto& value : peer.messages) {
            if (value.send_request_id == intent.request_id) {
                if (peer.conversation_id != conversation_id || value.message_id != local_message_id) {
                    return {};
                }
                ++matches;
            }
            if (intent.comment && value.send_request_id == intent.comment->request_id) {
                if (peer.conversation_id != conversation_id || value.message_id != intent.comment->local_message_id) {
                    return {};
                }
                ++comment_keys;
            }
        }
    }
    if (matches != 1) {
        return {};
    }
    if (intent.comment) {
        if (source.confirmed_comment_message_id.empty()) {
            const auto original = pending_text_send(conversation_id, intent.comment->local_message_id);
            if (comment_keys != 1 || !original || original->request_id != intent.comment->request_id
                    || original->sender_user_id != intent.sender_user_id
                    || original->options.scheduled_at_ms || original->options.schedule_repeat_period
                    || original->options.silent != intent.options.silent) {
                return {};
            }
        } else if (comment_keys || find_message(account_data().conversations, conversation_id,
                intent.comment->local_message_id)) {
            return {};
        }
    }
    return intent;
}

bool ChatStore::message_forward_ready(const PendingMessageForward& intent) const {
    const auto current = pending_message_forward(intent.conversation_id, intent.local_message_id);
    if (!current || *current != intent) {
        return false;
    }
    const auto* row = find_message(account_data().conversations, intent.conversation_id, intent.local_message_id);
    return !intent.comment || !row->send_forward_source->confirmed_comment_message_id.empty();
}

std::optional<PendingTextSend> ChatStore::pending_message_forward_comment(const PendingMessageForward& intent) const {
    const auto current = pending_message_forward(intent.conversation_id, intent.local_message_id);
    if (!current || *current != intent || message_forward_ready(intent)) {
        return {};
    }
    return pending_text_send(intent.conversation_id, intent.comment->local_message_id);
}

std::vector<PendingMessageForward> ChatStore::unconfirmed_message_forwards(const PendingTextSend& comment) const {
    std::vector<PendingMessageForward> result;
    for (const auto& peer : account_data().conversations) {
        if (peer.conversation_id != comment.conversation_id) {
            continue;
        }
        for (const auto& row : peer.messages) {
            const auto& source = row.send_forward_source;
            if (!source || !source->comment || !source->confirmed_comment_message_id.empty()
                    || source->comment->local_message_id != comment.local_message_id
                    || source->comment->request_id != comment.request_id || row.sender_user_id != comment.sender_user_id) {
                continue;
            }
            if (const auto intent = pending_message_forward(peer.conversation_id, row.message_id)) {
                result.push_back(*intent);
            }
        }
    }
    return result;
}

std::optional<PendingMessageForward> ChatStore::retry_pending_message_forward(
        const std::string& conversation_id, const std::string& local_message_id) {
    const auto current = pending_message_forward(conversation_id, local_message_id);
    if (!current) {
        return {};
    }
    auto& peer = ensure_conversation(conversation_id);
    auto found = std::find_if(peer.messages.begin(), peer.messages.end(),
        [&](const auto& row) { return row.message_id == local_message_id; });
    if (found->delivery_state != "failed") {
        return {};
    }
    found->delivery_state = "pending";
    found->delivery_error.clear();
    return current;
}

bool ChatStore::fail_pending_message_forward(const PendingMessageForward& intent, const std::string& error) {
    const auto current = pending_message_forward(intent.conversation_id, intent.local_message_id);
    if (!current || *current != intent) {
        return false;
    }
    fail_pending_message(intent.conversation_id, intent.local_message_id, error);
    return true;
}

bool ChatStore::resolve_pending_message_forward(const PendingMessageForward& intent, const backend::MessageResult& result) {
    const auto current = pending_message_forward(intent.conversation_id, intent.local_message_id);
    if (!current || *current != intent || !message_forward_ready(intent) || !result.ok
            || result.request_id != intent.request_id || result.sender_user_id != intent.sender_user_id
            || result.conversation_id != intent.conversation_id || !canonical_comment_id(result.message_id)
            || result.message_id == intent.source_message_id || !result.grouped_id.empty()) {
        return false;
    }
    const auto delivered = message_from_result(intent.conversation_id, result);
    const bool provenance = !result.forwarded_from_message_id.empty() || !result.forwarded_from_conversation_id.empty()
        || !result.forwarded_from_sender_user_id.empty() || !result.forwarded_from_name.empty();
    const auto valid_actor = [](const std::string& value) {
        return !value.empty() && value.size() <= 128 && value.find('\0') == std::string::npos;
    };
    const bool full_reference = canonical_comment_id(result.forwarded_from_message_id)
        && valid_actor(result.forwarded_from_conversation_id) && valid_actor(result.forwarded_from_sender_user_id)
        && result.forwarded_from_name.empty();
    if (!scalar_forward_content(delivered, intent.options.scheduled_at_ms > 0)
            || (intent.options.scheduled_at_ms && !result.replayed
                && (!result.scheduled || result.scheduled_at_ms != intent.options.scheduled_at_ms))
            || !result.reply_to_message_id.empty() || !result.story_reply_to_id.empty()
            || result.silent != intent.options.silent || result.business_bot
            || result.forwarded_from_name.find('\0') != std::string::npos
            || (intent.options.drop_author && provenance)
            || (!intent.options.drop_author && !full_reference && (result.forwarded_from_name.empty()
                || !result.forwarded_from_message_id.empty() || !result.forwarded_from_conversation_id.empty()
                || !result.forwarded_from_sender_user_id.empty()))
            || (intent.options.drop_media_captions && !result.replayed && !result.poll && !result.attachment_id.empty()
                && (!result.text.empty() || !result.formatting.empty()))) {
        return false;
    }
    const auto* known = find_message(account_data().conversations, intent.conversation_id, result.message_id);
    if (known && known->sender_user_id != intent.sender_user_id) {
        return false;
    }
    const auto* row = find_message(account_data().conversations, intent.conversation_id, intent.local_message_id);
    if (!backend::equal_contact_card(row->contact_card, result.contact_card)
            || row->poll.has_value() != result.poll.has_value()
            || ((row->contact_card || row->poll)
                && (row->text != result.text || !equal_formatting(row->formatting, result.formatting)))) {
        return false;
    }
    if (row->poll && (row->attachment_id != result.attachment_id || row->filename != result.filename
            || row->mime_type != result.mime_type || row->size_bytes != result.size_bytes
            || !backend::valid_forward_poll_progress(*row->poll, *result.poll)
            || result.poll->revision < row->poll->revision || (row->poll->closed && !result.poll->closed)
            || result.poll->can_close.value_or(false) || result.poll->can_add_option.value_or(false))) {
        return false;
    }
    return publish_send_receipt(intent.conversation_id, intent.request_id, {result.message_id}, {result},
        row->send_forward_source->confirmed_comment_message_id);
}

bool ChatStore::rollback_pending_message_forward(const PendingMessageForward& intent) {
    return cancel_pending_message_forward(intent, false);
}

bool ChatStore::cancel_pending_message_forward(const PendingMessageForward& intent, bool remove_comment) {
    const auto current = pending_message_forward(intent.conversation_id, intent.local_message_id);
    if (!current || *current != intent) {
        return false;
    }
    const bool unconfirmed = intent.comment && !message_forward_ready(intent);
    if (!cancel_photo_album_members(intent.conversation_id, intent.request_id, {intent.local_message_id})) {
        return false;
    }
    if (remove_comment && unconfirmed) {
        const auto comment = pending_text_send(intent.conversation_id, intent.comment->local_message_id);
        if (comment && comment->request_id == intent.comment->request_id
                && unconfirmed_photo_album_forwards(*comment).empty() && unconfirmed_message_forwards(*comment).empty()
                && unconfirmed_attachment_sends(*comment).empty()) {
            apply_message_deleted(intent.conversation_id, comment->local_message_id);
        }
    }
    return true;
}

std::optional<PendingPhotoAlbumForward> ChatStore::add_pending_photo_album_forward(
        const std::string& source_conversation_id, const std::vector<std::string>& source_message_ids,
        const std::string& conversation_id, const backend::MessageForwardOptions& options) {
    return add_pending_photo_album_forward_impl(source_conversation_id, source_message_ids,
        conversation_id, options, nullptr);
}

std::optional<PendingPhotoAlbumForward> ChatStore::add_pending_photo_album_forward(
        const std::string& source_conversation_id, const std::vector<std::string>& source_message_ids,
        const std::string& conversation_id, const backend::MessageForwardOptions& options,
        const PendingTextSend& comment) {
    return add_pending_photo_album_forward_impl(source_conversation_id, source_message_ids,
        conversation_id, options, &comment);
}

std::optional<PendingPhotoAlbumForward> ChatStore::add_pending_photo_album_forward(
        const PhotoAlbumForwardSourceSnapshot& source, const std::string& conversation_id,
        const backend::MessageForwardOptions& options, const std::optional<PendingTextSend>& comment) {
    return add_pending_album_forward_source(source, conversation_id, options, comment, false);
}

std::optional<PendingPhotoAlbumForward> ChatStore::add_pending_media_album_forward(
        const PhotoAlbumForwardSourceSnapshot& source, const std::string& conversation_id,
        const backend::MessageForwardOptions& options, const std::optional<PendingTextSend>& comment) {
    return add_pending_album_forward_source(source, conversation_id, options, comment, true);
}

std::optional<PendingPhotoAlbumForward> ChatStore::add_pending_album_forward_source(
        const PhotoAlbumForwardSourceSnapshot& source, const std::string& conversation_id,
        const backend::MessageForwardOptions& options, const std::optional<PendingTextSend>& comment,
        bool media_album) {
    if (source.account_scope != account_scope() || source.actor_user_id != current_user_id()
            || source.conversation_id.empty() || source.messages.size() < 2
            || source.messages.size() > media::media_group_max_items) {
        return {};
    }
    const auto canonical = std::find_if(account_data().conversations.begin(), account_data().conversations.end(),
        [&](const auto& peer) { return peer.conversation_id == source.conversation_id; });
    const auto deleted = account_data().deleted_message_ids.find(source.conversation_id);
    auto previews = source.messages;
    std::vector<std::string> identifiers;
    std::unordered_set<std::string> seen;
    std::size_t next_known = 0;
    const auto& group = source.messages.front().grouped_id;
    for (auto& preview : previews) {
        if (preview.conversation_id != source.conversation_id || !canonical_forward_album_member(preview, media_album)
                || preview.grouped_id != group || !seen.insert(preview.message_id).second
                || (deleted != account_data().deleted_message_ids.end() && deleted->second.contains(preview.message_id))) {
            return {};
        }
        identifiers.push_back(preview.message_id);
        if (canonical != account_data().conversations.end()) {
            const auto known = std::find_if(canonical->messages.begin(), canonical->messages.end(),
                [&](const auto& row) { return row.message_id == preview.message_id; });
            if (known != canonical->messages.end()) {
                const auto position = static_cast<std::size_t>(known - canonical->messages.begin());
                if (position < next_known) {
                    return {};
                }
                next_known = position + 1;
                preview = *known;
                if (preview.conversation_id != source.conversation_id) {
                    return {};
                }
            }
        }
    }
    // Current canonical facts dominate preview metadata. Only destination rows
    // enter the account graph; source history and its cursors remain untouched.
    return add_pending_photo_album_forward_impl(source.conversation_id, identifiers, conversation_id,
        options, comment ? &*comment : nullptr, &previews, media_album);
}

std::optional<PendingPhotoAlbumForward> ChatStore::add_pending_photo_album_forward_impl(
        const std::string& source_conversation_id, const std::vector<std::string>& source_message_ids,
        const std::string& conversation_id, const backend::MessageForwardOptions& options,
        const PendingTextSend* comment, const std::vector<Message>* source_preview, bool media_album) {
    PendingPhotoAlbumForward intent{account_scope(), conversation_id, current_user_id(), new_send_request_id(),
        {}, source_conversation_id, options, {}};
    intent.media_album = media_album;
    if (comment) {
        const auto original = pending_text_send(conversation_id, comment->local_message_id);
        if (!original || original->sender_user_id != intent.sender_user_id
                || comment->sender_user_id != intent.sender_user_id
                || original->conversation_id != comment->conversation_id || original->request_id != comment->request_id
                || original->text != comment->text || original->options != comment->options
                || !equal_formatting(original->formatting, comment->formatting)
                || comment->options.scheduled_at_ms || comment->options.schedule_repeat_period
                || comment->options.silent != options.silent) {
            return {};
        }
        intent.comment = PhotoAlbumForwardCommentReference{comment->local_message_id, comment->request_id};
    }
    intent.grouped_id = "media_group_" + intent.request_id;
    if (source_message_ids.size() < 2 || source_message_ids.size() > media::media_group_max_items) {
        return {};
    }
    const auto source = std::find_if(account_data().conversations.begin(), account_data().conversations.end(),
        [&](const auto& peer) { return peer.conversation_id == source_conversation_id; });
    if (!source_preview && source == account_data().conversations.end()) {
        return {};
    }
    const auto& source_messages = source_preview ? *source_preview : source->messages;
    auto next = source_messages.begin();
    auto counter = account_data().local_message_counter;
    std::vector<Message> previews;
    std::string group;
    for (const auto& identifier : source_message_ids) {
        const auto found = std::find_if(next, source_messages.end(),
            [&](const auto& row) { return row.message_id == identifier; });
        if (found == source_messages.end() || !canonical_forward_album_member(*found, media_album)
                || (!group.empty() && group != found->grouped_id)) {
            return {};
        }
        group = found->grouped_id;
        next = found + 1;
        intent.parts.push_back({next_local_message_id(counter, account_data().conversations,
            account_data().deleted_message_ids), identifier});
        previews.push_back(*found);
    }
    if ((media_album && std::none_of(previews.begin(), previews.end(), [](const auto& row) {
                return media::is_regular_album_video(row.document_media, row.mime_type);
            })) || !valid_pending_photo_album_forward(intent)
            || std::any_of(local_drafts().begin(), local_drafts().end(), [&](const auto& entry) {
                return entry.second.submitted_request_id == intent.request_id;
            })) {
        return {};
    }
    for (const auto& peer : account_data().conversations) {
        if (std::any_of(peer.messages.begin(), peer.messages.end(), [&](const auto& row) {
                return row.send_request_id == intent.request_id || row.grouped_id == intent.grouped_id;
            })) {
            return {};
        }
    }
    const auto found = std::find_if(account_data().conversations.begin(), account_data().conversations.end(),
        [&](const auto& peer) { return peer.conversation_id == conversation_id; });
    auto changed = found == account_data().conversations.end() ? Conversation{} : *found;
    changed.conversation_id = conversation_id;
    const auto timestamp = now_ms();
    for (std::size_t index = 0; index != previews.size(); ++index) {
        auto& message = previews[index];
        message.message_id = intent.parts[index].local_message_id;
        message.conversation_id = conversation_id;
        message.sender_user_id = intent.sender_user_id;
        message.created_at_ms = timestamp;
        message.edited = false;
        message.pinned = false;
        message.silent = options.silent;
        message.delivery_state = "pending";
        message.delivery_error.clear();
        message.preview_text.clear();
        message.reaction_summary.clear();
        message.reply_to_message_id.clear();
        message.story_reply_to_id.clear();
        message.forwarded_from_conversation_id.clear();
        message.forwarded_from_message_id.clear();
        message.forwarded_from_sender_user_id.clear();
        message.forwarded_from_name.clear();
        message.business_bot.reset();
        message.media_unread.reset();
        message.mention_status.reset();
        message.send_request_id = intent.request_id;
        message.send_clear_draft = true;
        message.send_media_clear_draft.reset();
        message.grouped_id = intent.grouped_id;
        message.send_album_index = static_cast<int>(index);
        message.send_album_size = static_cast<int>(previews.size());
        message.send_forward_source = PendingPhotoAlbumForwardSource{source_conversation_id,
            intent.parts[index].source_message_id, options};
        message.send_forward_source->comment = intent.comment;
        message.send_forward_source->media_album = media_album;
        if (options.drop_media_captions) {
            message.text.clear();
            message.formatting = {};
        }
        changed.messages.push_back(std::move(message));
    }
    if (found == account_data().conversations.end()) {
        account_data().conversations.push_back(std::move(changed));
    } else {
        *found = std::move(changed);
    }
    account_data().local_message_counter = counter;
    return intent;
}

std::optional<PendingPhotoAlbumForward> ChatStore::pending_photo_album_forward(
        const std::string& conversation_id, const std::string& local_message_id) const {
    const auto* first = find_message(account_data().conversations, conversation_id, local_message_id);
    if (!first || !photo_album_forward_member_metadata(*first)
            || !local_pending_identity(*first, current_user_id())) {
        return {};
    }
    PendingPhotoAlbumForward intent{account_scope(), conversation_id, first->sender_user_id,
        first->send_request_id, first->grouped_id, first->send_forward_source->conversation_id,
        first->send_forward_source->options, {}};
    intent.comment = first->send_forward_source->comment;
    intent.media_album = first->send_forward_source->media_album;
    bool contains_video = false;
    for (const auto& peer : account_data().conversations) {
        for (const auto& message : peer.messages) {
            if (message.send_request_id != intent.request_id) {
                continue;
            }
            if (peer.conversation_id != conversation_id || message.conversation_id != conversation_id
                    || !photo_album_forward_member_metadata(message)
                    || !local_pending_identity(message, current_user_id())
                    || message.grouped_id != intent.grouped_id || message.send_album_size != first->send_album_size
                    || message.delivery_state != first->delivery_state
                    || message.send_album_index != static_cast<int>(intent.parts.size())
                    || message.send_forward_source->conversation_id != intent.source_conversation_id
                    || message.send_forward_source->options != intent.options
                    || message.send_forward_source->comment != intent.comment
                    || message.send_forward_source->media_album != intent.media_album
                    || message.send_forward_source->confirmed_comment_message_id
                        != first->send_forward_source->confirmed_comment_message_id) {
                return {};
            }
            intent.parts.push_back({message.message_id, message.send_forward_source->message_id});
            contains_video = contains_video || media::is_regular_album_video(message.document_media, message.mime_type);
        }
    }
    if ((intent.media_album && !contains_video)
            || intent.parts.size() != static_cast<std::size_t>(first->send_album_size)
            || !valid_pending_photo_album_forward(intent)) {
        return {};
    }
    if (intent.comment) {
        const auto* local = find_message(account_data().conversations, conversation_id, intent.comment->local_message_id);
        std::size_t originals = 0;
        for (const auto& peer : account_data().conversations) {
            for (const auto& row : peer.messages) {
                if (row.send_request_id != intent.comment->request_id) {
                    continue;
                }
                if (peer.conversation_id != conversation_id || row.message_id != intent.comment->local_message_id) {
                    return {};
                }
                ++originals;
            }
        }
        if (first->send_forward_source->confirmed_comment_message_id.empty()) {
            const auto original = pending_text_send(conversation_id, intent.comment->local_message_id);
            if (originals != 1 || !original || original->request_id != intent.comment->request_id
                    || original->sender_user_id != intent.sender_user_id
                    || original->options.scheduled_at_ms || original->options.schedule_repeat_period
                    || original->options.silent != intent.options.silent) {
                return {};
            }
        } else if (local || originals) {
            return {};
        }
    }
    return intent;
}

bool ChatStore::photo_album_forward_ready(const PendingPhotoAlbumForward& intent) const {
    if (intent.parts.empty()) {
        return false;
    }
    const auto current = pending_photo_album_forward(intent.conversation_id, intent.parts.front().local_message_id);
    if (!current || *current != intent) {
        return false;
    }
    const auto* first = find_message(account_data().conversations, intent.conversation_id,
        intent.parts.front().local_message_id);
    return !intent.comment || !first->send_forward_source->confirmed_comment_message_id.empty();
}

std::optional<PendingTextSend> ChatStore::pending_photo_album_forward_comment(
        const PendingPhotoAlbumForward& intent) const {
    if (intent.parts.empty() || !intent.comment) {
        return {};
    }
    const auto current = pending_photo_album_forward(intent.conversation_id, intent.parts.front().local_message_id);
    if (!current || *current != intent || photo_album_forward_ready(intent)) {
        return {};
    }
    return pending_text_send(intent.conversation_id, intent.comment->local_message_id);
}

std::vector<PendingPhotoAlbumForward> ChatStore::unconfirmed_photo_album_forwards(
        const PendingTextSend& comment) const {
    std::vector<PendingPhotoAlbumForward> result;
    for (const auto& peer : account_data().conversations) {
        if (peer.conversation_id != comment.conversation_id) {
            continue;
        }
        for (const auto& row : peer.messages) {
            const auto& source = row.send_forward_source;
            if (!source || row.send_album_index || !source->comment
                    || !source->confirmed_comment_message_id.empty()
                    || source->comment->local_message_id != comment.local_message_id
                    || source->comment->request_id != comment.request_id || row.sender_user_id != comment.sender_user_id) {
                continue;
            }
            if (const auto intent = pending_photo_album_forward(peer.conversation_id, row.message_id)) {
                result.push_back(*intent);
            }
        }
    }
    return result;
}

void ChatStore::confirm_photo_album_forward_comment(const PendingTextSend& comment, const std::string& message_id) {
    for (auto& peer : account_data().conversations) {
        if (peer.conversation_id != comment.conversation_id) {
            continue;
        }
        for (auto& row : peer.messages) {
            auto& source = row.send_forward_source;
            if (source && source->comment && source->confirmed_comment_message_id.empty()
                    && source->comment->local_message_id == comment.local_message_id
                    && source->comment->request_id == comment.request_id && row.sender_user_id == comment.sender_user_id) {
                source->confirmed_comment_message_id = message_id;
            }
        }
    }
}

std::optional<PendingPhotoAlbumForward> ChatStore::retry_pending_photo_album_forward(
        const std::string& conversation_id, const std::string& local_message_id) {
    const auto intent = pending_photo_album_forward(conversation_id, local_message_id);
    const auto* first = find_message(account_data().conversations, conversation_id, local_message_id);
    if (!intent || !first || first->delivery_state != "failed") {
        return {};
    }
    auto& peer = ensure_conversation(conversation_id);
    auto changed = peer;
    for (auto& message : changed.messages) {
        if (message.send_request_id == intent->request_id) {
            message.delivery_state = "pending";
            message.delivery_error.clear();
        }
    }
    peer = std::move(changed);
    return intent;
}

bool ChatStore::fail_pending_photo_album_forward(const PendingPhotoAlbumForward& intent, const std::string& error) {
    if (intent.parts.empty()) {
        return false;
    }
    const auto current = pending_photo_album_forward(intent.conversation_id, intent.parts.front().local_message_id);
    if (!current || *current != intent) {
        return false;
    }
    auto& peer = ensure_conversation(intent.conversation_id);
    auto changed = peer;
    for (auto& message : changed.messages) {
        if (message.send_request_id == intent.request_id) {
            message.delivery_state = "failed";
            message.delivery_error = error;
        }
    }
    peer = std::move(changed);
    return true;
}

bool ChatStore::resolve_pending_photo_album_forward(
        const PendingPhotoAlbumForward& intent, const backend::PhotoAlbumForwardResult& result) {
    if (intent.parts.empty() || !result.ok || result.conversation_id != intent.conversation_id
            || result.request_id != intent.request_id || result.source_conversation_id != intent.source_conversation_id
            || result.source_message_ids.size() != intent.parts.size()
            || result.drop_author != intent.options.drop_author
            || result.drop_media_captions != intent.options.drop_media_captions
            || result.silent != intent.options.silent) {
        return false;
    }
    const auto current = pending_photo_album_forward(intent.conversation_id, intent.parts.front().local_message_id);
    if (!current || *current != intent
            || !valid_photo_album_receipt(*this, intent.conversation_id, intent.sender_user_id,
                intent.parts.size(), result.message_ids, result.messages, result.replayed,
                intent.options.scheduled_at_ms, false, intent.media_album)
            || (intent.media_album && !result.replayed
                && std::none_of(result.messages.begin(), result.messages.end(), [](const auto& message) {
                    return media::is_regular_album_video(message.document_media, message.mime_type);
                }))) {
        return false;
    }
    if (!photo_album_forward_ready(intent)) {
        return false;
    }
    for (std::size_t index = 0; index != intent.parts.size(); ++index) {
        if (result.source_message_ids[index] != intent.parts[index].source_message_id
                || std::find(result.message_ids.begin(), result.message_ids.end(), result.source_message_ids[index])
                    != result.message_ids.end()) {
            return false;
        }
    }
    const auto valid_id = [](const std::string& value, std::size_t maximum) {
        return !value.empty() && value.size() <= maximum && value.find('\0') == std::string::npos;
    };
    for (const auto& message : result.messages) {
        const bool any_reference = !message.forwarded_from_conversation_id.empty()
            || !message.forwarded_from_message_id.empty() || !message.forwarded_from_sender_user_id.empty();
        const bool full_reference = valid_id(message.forwarded_from_conversation_id, 128)
            && valid_id(message.forwarded_from_message_id, 256) && valid_id(message.forwarded_from_sender_user_id, 128);
        if (message.silent != intent.options.silent || !message.reply_to_message_id.empty()
                || (intent.options.drop_author && (any_reference || !message.forwarded_from_name.empty()))
                || (!intent.options.drop_author && (any_reference
                    ? !full_reference || !message.forwarded_from_name.empty()
                    : message.forwarded_from_name.empty() || message.forwarded_from_name.find('\0') != std::string::npos))
                || (intent.options.drop_media_captions && !result.replayed
                    && (!message.text.empty() || !message.formatting.empty()))) {
            return false;
        }
    }
    const auto* first = find_message(account_data().conversations, intent.conversation_id,
        intent.parts.front().local_message_id);
    const auto anchor = first->send_forward_source->confirmed_comment_message_id;
    return publish_send_receipt(intent.conversation_id, intent.request_id,
        result.message_ids, result.messages, anchor);
}


void ChatStore::resolve_pending_message(const std::string& conversation_id,
                                               const std::string& local_message_id,
                                               const backend::MessageResult& message) {
    if (!message.ok) return;
    if (!message.request_id.empty() && std::none_of(account_data().conversations.begin(), account_data().conversations.end(), [&](const auto& peer) {
            return peer.conversation_id == conversation_id;
        })) {
        return;
    }
    auto& conversation = ensure_conversation(conversation_id);
    auto it = std::find_if(conversation.messages.begin(), conversation.messages.end(), [&](const auto& m) {
        return m.message_id == local_message_id;
    });
    if (it != conversation.messages.end() && (it->send_album_size || it->send_forward_source)) {
        return;
    }
    if (it != conversation.messages.end() && !it->send_request_id.empty()) {
        if (it->deleted || it->sender_user_id != account_data().current_user_id ||
            (it->delivery_state != "pending" && it->delivery_state != "failed") ||
            message.request_id != it->send_request_id || message.sender_user_id != it->sender_user_id ||
            message.conversation_id != conversation_id || message.message_id.empty()) {
            return;
        }
    } else if (!message.request_id.empty()) {
        // A late completion cannot recreate an outbox entry removed or replaced
        // by account switching, local clearing or a prior completion.
        return;
    }
    if (it != conversation.messages.end() && it->send_attachment_comment
            && it->send_attachment_comment->confirmed_message_id.empty()) {
        return;
    }
    if (it != conversation.messages.end() && !it->send_body_key.empty()) {
        if (!reliable_attachment_metadata(*it) || message.attachment_id.empty() || message.attachment_id == "pending"
                || message.filename.empty() || message.mime_type.empty() || message.size_bytes <= 0
                || message.size_bytes > static_cast<long long>(backend::attachment_upload_max_bytes)
                || (!message.replayed && (message.filename != it->filename || message.mime_type != it->mime_type
                    || message.size_bytes != it->size_bytes))) {
            return;
        }
    }
    const auto pending_comment = pending_text_send(conversation_id, local_message_id);
    const auto dependents = pending_comment ? unconfirmed_photo_album_forwards(*pending_comment)
        : std::vector<PendingPhotoAlbumForward>{};
    const auto attachment_dependents = pending_comment ? unconfirmed_attachment_sends(*pending_comment)
        : std::vector<PendingAttachmentSend>{};
    if (!attachment_dependents.empty()) {
        const auto& original = *pending_comment;
        if (!canonical_comment_id(message.message_id) || message.created_at_ms <= 0
                || !message.attachment_id.empty() || !message.filename.empty() || !message.mime_type.empty()
                || message.document_media || message.contact_card || message.poll || message.checklist
                || message.call_action || message.pin_action || message.business_bot || !message.grouped_id.empty()
                || !message.forwarded_from_message_id.empty() || !message.forwarded_from_conversation_id.empty()
                || !message.forwarded_from_sender_user_id.empty() || !message.forwarded_from_name.empty()
                || !message.story_reply_to_id.empty()
                || (!message.replayed && (message.text != original.text
                    || !equal_formatting(message.formatting, original.formatting)
                    || message.reply_to_message_id != original.options.reply_to_message_id
                    || message.silent != original.options.silent
                    || message.scheduled_at_ms != original.options.scheduled_at_ms
                    || message.schedule_repeat_period != original.options.schedule_repeat_period))) {
            return;
        }
    }
    const bool linked_comment = !dependents.empty()
        || (pending_comment && !unconfirmed_message_forwards(*pending_comment).empty());
    if (linked_comment) {
        const auto& original = *pending_comment;
        const auto* known = find_message(account_data().conversations, conversation_id, message.message_id);
        if (!canonical_comment_id(message.message_id) || message.created_at_ms <= 0
                || !message.attachment_id.empty() || !message.filename.empty() || !message.mime_type.empty()
                || message.document_media || message.contact_card || message.poll || message.checklist
                || message.call_action || message.pin_action || message.business_bot || !message.grouped_id.empty()
                || !message.forwarded_from_message_id.empty() || !message.forwarded_from_conversation_id.empty()
                || !message.forwarded_from_sender_user_id.empty() || !message.forwarded_from_name.empty()
                || !message.story_reply_to_id.empty() || message.scheduled || message.scheduled_at_ms
                || message.schedule_repeat_period || (known && known->sender_user_id != original.sender_user_id)
                || (!message.replayed && (message.text != original.text
                    || !equal_formatting(message.formatting, original.formatting)
                    || message.reply_to_message_id != original.options.reply_to_message_id
                    || message.silent != original.options.silent))) {
            return;
        }
    }
    // Only an explicitly linked, still-current input may be consumed or
    // reasserted. New content drops the association, including A-to-B-to-A.
    if (it != conversation.messages.end() && !it->send_request_id.empty()) {
        const auto* draft = local_draft(conversation_id);
        if (draft && draft->submitted_request_id == it->send_request_id) {
            const auto pending = pending_text_send(conversation_id, local_message_id);
            const bool preserve = draft->submitted_preserves_draft;
            if (pending && link_local_draft_send(*pending, draft->revision, draft->draft, preserve)) {
                if (!preserve) {
                    (void)stage_local_draft({conversation_id, "", "", 0, {}});
                } else if (!pending->options.clear_draft) {
                    auto& retained = account_data().local_drafts.at(conversation_id);
                    retained.submitted_request_id.clear();
                    retained.submitted_preserves_draft = false;
                } else if (account_data().local_draft_revision != (std::numeric_limits<std::uint64_t>::max)()) {
                    // The independent sender has no permission to consume this
                    // input. A new version also rejects any earlier draft ACK.
                    auto reasserted = draft->draft;
                    const auto revision = ++account_data().local_draft_revision;
                    account_data().local_drafts[conversation_id] = {std::move(reasserted), revision, true};
                }
            }
        }
    }
    Message resolved = message_from_result(conversation_id, message);
    preserve_message_deletion(resolved);
    if (it != conversation.messages.end()) {
        if (resolved.created_at_ms <= 0) {
            resolved.created_at_ms = it->created_at_ms;
        }
        const auto authoritative = std::find_if(conversation.messages.begin(), conversation.messages.end(), [&](const auto& existing) {
            return existing.message_id == resolved.message_id && existing.message_id != local_message_id;
        });
        if (authoritative != conversation.messages.end()) {
            if (linked_comment) {
                resolved = *authoritative;
            } else {
                resolved.edited = authoritative->edited;
            }
        }
        // Sync/push may have installed the authoritative row before this ACK.
        // Remove that duplicate before finding the local iterator again.
        std::erase_if(conversation.messages, [&](const auto& existing) {
            return existing.message_id == resolved.message_id && existing.message_id != local_message_id;
        });
        it = std::find_if(conversation.messages.begin(), conversation.messages.end(), [&](const auto& existing) {
            return existing.message_id == local_message_id;
        });
        const auto resolved_id = resolved.message_id;
        *it = std::move(resolved);
        if (!attachment_dependents.empty()) {
            confirm_attachment_comments(*pending_comment, resolved_id);
        }
        if (linked_comment) {
            const auto last = std::find_if(conversation.messages.begin(), conversation.messages.end(),
                [&](const auto& row) { return row.message_id == conversation.last_message_id; });
            if (last == conversation.messages.end() || last->message_id.starts_with("local_")
                    || it->created_at_ms > last->created_at_ms) {
                conversation.last_message_id = resolved_id;
            }
            confirm_photo_album_forward_comment(*pending_comment, resolved_id);
        } else if (!it->scheduled && (!message.replayed || conversation.last_message_id.empty()
                || conversation.last_message_id.starts_with("local_"))) {
            conversation.last_message_id = resolved_id;
        }
        return;
    }
    upsert_message(std::move(resolved), false);
}

void ChatStore::fail_pending_message(const std::string& conversation_id,
                                     const std::string& local_message_id,
                                     const std::string& error) {
    const auto conversation = std::find_if(account_data().conversations.begin(), account_data().conversations.end(), [&](const auto& peer) {
        return peer.conversation_id == conversation_id;
    });
    if (conversation == account_data().conversations.end()) {
        return;
    }
    const auto message = std::find_if(conversation->messages.begin(), conversation->messages.end(), [&](const auto& value) {
        return value.message_id == local_message_id;
    });
    if (message == conversation->messages.end() || message->deleted ||
        (!message->send_request_id.empty() && message->sender_user_id != account_data().current_user_id)) {
        return;
    }
    if (message->send_album_size) {
        if (message->send_forward_source) {
            if (const auto intent = pending_photo_album_forward(conversation_id, local_message_id)) {
                (void)fail_pending_photo_album_forward(*intent, error);
            }
        } else if (const auto intent = pending_photo_album_send(conversation_id, local_message_id)) {
            (void)fail_pending_photo_album_send(*intent, error);
        }
        return;
    }
    message->delivery_state = "failed";
    message->delivery_error = error;
}

backend::ConversationUnreadState ChatStore::capture_unread_state(const Conversation& conversation) const {
    backend::ConversationUnreadState result;
    result.conversation_id = conversation.conversation_id;
    result.user_id = account_data().current_user_id;
    result.unread_count = static_cast<long long>((std::min)(
        static_cast<std::uint64_t>(conversation.unread_count),
        static_cast<std::uint64_t>((std::numeric_limits<long long>::max)())));
    result.version = conversation.unread_state_version;
    for (const auto& marker : conversation.read_markers) {
        if (marker.user_id == result.user_id) {
            result.last_read_message_id = marker.last_read_message_id;
            break;
        }
    }
    return result;
}

backend::ConversationPreferencesState ChatStore::capture_preferences_state(const Conversation& conversation) const {
    return {conversation.conversation_id, account_data().current_user_id, conversation.pinned,
        conversation.archived, conversation.muted_until_ms, conversation.preference_version, conversation.unread_mark};
}

bool ChatStore::merge_preference_state(Conversation& conversation, const backend::ConversationPreferencesState& state) {
    if (state.user_id.empty() || state.user_id != account_data().current_user_id
            || state.conversation_id.empty() || state.conversation_id != conversation.conversation_id
            || state.version < 0 || state.version < conversation.preference_version
            || state.muted_until_ms < -9007199254740991LL || state.muted_until_ms > 9007199254740991LL) {
        return false;
    }
    if (state.version == conversation.preference_version && state.version > 0
            && (state.pinned != conversation.pinned || state.archived != conversation.archived
                || state.muted_until_ms != conversation.muted_until_ms
                || (state.unread_mark && *state.unread_mark != conversation.unread_mark))) {
        return false;
    }
    conversation.pinned = state.pinned;
    conversation.archived = state.archived;
    conversation.muted_until_ms = state.muted_until_ms;
    conversation.preference_version = state.version;
    if (state.unread_mark) {
        conversation.unread_mark = *state.unread_mark;
    }
    return true;
}

void ChatStore::merge_preferences(Conversation& conversation, const backend::SyncedConversation& source, bool fresh) {
    if (fresh) {
        conversation.preference_version = 0;
        conversation.unread_mark = false;
    }
    if (source.preferences_state) {
        merge_preference_state(conversation, *source.preferences_state);
    } else if (conversation.preference_version == 0) {
        conversation.pinned = source.pinned;
        conversation.archived = source.archived;
        conversation.muted_until_ms = source.muted_until_ms;
    }
}

bool ChatStore::apply_preferences_state(const backend::ConversationPreferencesState& state) {
    auto& peers = account_data().conversations;
    const auto found = std::find_if(peers.begin(), peers.end(), [&](const auto& peer) {
        return peer.conversation_id == state.conversation_id;
    });
    return found != peers.end() && merge_preference_state(*found, state);
}

bool ChatStore::apply_unread_state(const backend::ConversationUnreadState& state) {
    if (state.user_id.empty() || state.user_id != account_data().current_user_id
            || state.conversation_id.empty() || state.unread_count < 0 || state.version < 0) {
        return false;
    }
    auto& peers = account_data().conversations;
    const auto found = std::find_if(peers.begin(), peers.end(), [&](const auto& peer) {
        return peer.conversation_id == state.conversation_id;
    });
    if (found == peers.end() || state.version < found->unread_state_version) {
        return false;
    }
    found->unread_count = static_cast<std::size_t>((std::min)(
        static_cast<std::uint64_t>(state.unread_count),
        static_cast<std::uint64_t>((std::numeric_limits<std::size_t>::max)())));
    found->unread_state_version = state.version;
    std::erase_if(found->read_markers, [&](const auto& marker) { return marker.user_id == state.user_id; });
    if (!state.last_read_message_id.empty()) {
        found->read_markers.push_back({state.user_id, state.last_read_message_id});
    }
    if (selected_read_active_ && selected_conversation_id_ == state.conversation_id) {
        found->unread_count = 0;
    }
    return true;
}

void ChatStore::apply_push(const std::string& type, const std::string& envelope_json) {
    if (type == "conversation_mentions_updated") {
        JsonValue root;
        if (JsonParser(envelope_json).parse(root) && root.is_object()) {
            if (const auto update = transport::read_message_mentions_update(*root.as_object(),
                    transport::string_or_empty(*root.as_object(), "session_id"), current_user_id())) {
                apply_message_mentions(*update);
            }
        }
        return;
    }
    if (type == "message_deliver") {
        JsonValue root;
        if (!JsonParser(envelope_json).parse(root) || !root.is_object()) {
            return;
        }
        const auto* value = find_member(*root.as_object(), "payload");
        const auto* fields = value ? value->as_object() : nullptr;
        if (!fields || !transport::valid_pin_action_metadata(*value)
                || !transport::valid_pin_action_message(*fields)) {
            return;
        }
        if (transport::has_pin_action(*fields)) {
            const auto id = string_or_empty(*fields, "conversation_id");
            const auto& peers = account_data().conversations;
            const auto peer = std::find_if(peers.begin(), peers.end(), [&](const auto& item) {
                return item.conversation_id == id;
            });
            // Unknown peers wait for authoritative sync; a service push cannot
            // invent group identity or publish an unread update by itself.
            if (peer == peers.end() || (peer->peer_kind != "group"
                    && peer->peer_kind != "supergroup" && peer->peer_kind != "megagroup")) {
                return;
            }
        }
    }
    if (type == "conversation_preferences_changed") {
        JsonValue root;
        if (!JsonParser(envelope_json).parse(root) || !root.is_object()
                || !transport::valid_conversation_preferences_state(*root.as_object())) {
            return;
        }
        const auto id = extract_payload_string(envelope_json, "conversation_id");
        if (const auto state = transport::parse_conversation_preferences_state(*root.as_object())) {
            if (state->conversation_id == id) {
                apply_preferences_state(*state);
            }
            return;
        }
        const auto* payload_value = find_member(*root.as_object(), "payload");
        const auto* payload = payload_value ? payload_value->as_object() : nullptr;
        if (!payload) {
            return;
        }
        const auto* archived_value = find_member(*payload, "archived");
        const auto* mute_value = find_member(*payload, "muted_until_ms");
        const auto* archived = archived_value ? std::get_if<bool>(&archived_value->storage) : nullptr;
        const auto* mute = mute_value ? std::get_if<double>(&mute_value->storage) : nullptr;
        if (!archived || !mute || !std::isfinite(*mute) || std::floor(*mute) != *mute
                || *mute < -9007199254740991.0 || *mute > 9007199254740991.0) {
            return;
        }
        for (auto& peer : account_data().conversations) {
            if (peer.conversation_id == id && peer.preference_version == 0) {
                peer.archived = *archived;
                peer.muted_until_ms = static_cast<long long>(*mute);
                break;
            }
        }
        return;
    }
    std::optional<backend::ConversationUnreadState> state;
    std::optional<backend::ConversationUnreadState> previous;
    JsonValue root;
    if (JsonParser(envelope_json).parse(root) && root.is_object()) {
        state = transport::parse_conversation_unread_state(*root.as_object());
        if (state && (state->user_id != account_data().current_user_id
                || state->conversation_id != extract_payload_string(envelope_json, "conversation_id"))) {
            state.reset();
        }
        if (state) {
            for (const auto& peer : account_data().conversations) {
                if (peer.conversation_id == state->conversation_id) {
                    previous = capture_unread_state(peer);
                    break;
                }
            }
        }
    }
    apply_push_payload(type, envelope_json);
    if (state) {
        if (previous && state->version < previous->version) {
            // Its body may be newly loaded, but its unread effect is already
            // covered by the newer authoritative count. Do not count it twice.
            apply_unread_state(*previous);
        } else {
            apply_unread_state(*state);
        }
    }
}

void ChatStore::apply_push_payload(const std::string& type, const std::string& envelope_json) {
    JsonValue envelope_value;
    if (!JsonParser(envelope_json).parse(envelope_value) ||
        !transport::valid_schedule_repeat_metadata(envelope_value)) {
        return;
    }
    if (type == "message_media_read_update" && envelope_value.is_object()) {
        if (const auto target = transport::read_media_read_update(*envelope_value.as_object())) {
            backend::MessageMediaReadResult read;
            read.ok = true;
            read.target = *target;
            apply_media_read(read);
        }
        return;
    }
    if (type == "conversation_history_updated" || type == "saved_messages_history_updated") {
        const auto update = transport::parse_conversation_history_event(envelope_json);
        if (!update.ok || update.conversation_id.empty()) return;
        backend::SyncResult changed;
        changed.ok = true;
        if (update.removed) {
            changed.removed_conversation_ids.push_back(update.conversation_id);
        } else if (update.conversation && update.conversation->conversation_id == update.conversation_id) {
            const auto existing = std::find_if(account_data().conversations.begin(), account_data().conversations.end(), [&](const auto& peer) {
                return peer.conversation_id == update.conversation_id;
            });
            if (existing != account_data().conversations.end() && update.conversation->version < existing->sync_version) return;
            changed.conversations.push_back(*update.conversation);
        }
        apply_incremental_sync(changed);
        return;
    }
    const std::string conversation_id = extract_payload_string(envelope_json, "conversation_id");
    if (conversation_id.empty()) return;

    if (type == "checklist_updated") {
        JsonValue root;
        if (JsonParser(envelope_json).parse(root) && root.is_object()) {
            const auto* payload = find_member(*root.as_object(), "payload");
            if (payload && payload->is_object()) {
                const auto& fields = *payload->as_object();
                if (auto checklist = transport::read_checklist(fields)) {
                    apply_checklist_snapshot(conversation_id, string_or_empty(fields, "message_id"),
                                             std::move(*checklist));
                }
            }
        }
        return;
    }
    if (type == "poll_updated") {
        JsonValue root;
        if (!JsonParser(envelope_json).parse(root) || !root.is_object()) return;
        const auto* value = find_member(*root.as_object(), "payload");
        const auto* data = value ? value->as_object() : nullptr;
        if (!data) return;
        const auto* created = find_member(*data, "created");
        const auto* created_flag = created ? std::get_if<bool>(&created->storage) : nullptr;
        backend::PollActionResult update;
        update.conversation_id = conversation_id;
        update.message_id = string_or_empty(*data, "message_id");
        update.sender_user_id = string_or_empty(*data, "sender_user_id");
        update.question = string_or_empty(*data, "question");
        update.created_at_ms = extract_payload_number(envelope_json, "created_at_ms");
        update.created = created_flag && *created_flag;
        update.poll = transport::read_poll(*data);
        update.attachment_id = string_or_empty(*data, "attachment_id");
        update.filename = string_or_empty(*data, "filename");
        update.mime_type = string_or_empty(*data, "mime_type");
        update.size_bytes = extract_payload_number(envelope_json, "size_bytes");
        update.ok = update.poll.has_value();
        apply_poll_update(update);
        return;
    }

    if (type == "message_deliver") {
        JsonValue root;
        if (!JsonParser(envelope_json).parse(root) || !root.is_object()) {
            return;
        }
        const auto* payload = find_member(*root.as_object(), "payload");
        const auto* fields = payload ? payload->as_object() : nullptr;
        if (!fields) {
            return;
        }
        Message message;
        message.conversation_id = conversation_id;
        message.message_id = string_or_empty(*fields, "message_id");
        message.sender_user_id = string_or_empty(*fields, "sender_user_id");
        message.text = string_or_empty(*fields, "text");
        message.contact_card = transport::read_envelope_contact_card(envelope_json);
        message.formatting = transport::read_envelope_text_formatting(envelope_json);
        message.checklist = transport::read_checklist(*fields);
        message.poll = transport::read_poll(*fields);
        message.created_at_ms = extract_number(*fields, "created_at_ms");
        message.delivery_state = "sent";
        message.attachment_id = string_or_empty(*fields, "attachment_id");
        message.filename = string_or_empty(*fields, "filename");
        message.mime_type = string_or_empty(*fields, "mime_type");
        message.document_media = transport::read_document_media(*fields);
        message.media_unread = transport::read_media_unread(*fields);
        if (!transport::read_business_bot_author(*fields, message.business_bot)) {
            return;
        }
        if (!read_grouped_id(*fields, message.grouped_id)
                || (!message.grouped_id.empty() && (message.mime_type != "image/png" || message.attachment_id.empty()))) {
            return;
        }
        message.call_action = transport::read_call_message(*fields);
        message.pin_action = transport::read_pin_action(*fields);
        if (!transport::read_message_mention_status(*fields, message.mention_status)
                || (message.mention_status && !valid_mention_status(*message.mention_status, current_user_id()))) {
            return;
        }
        message.size_bytes = static_cast<long long>(extract_size(*fields, "size_bytes"));
        message.silent = extract_bool(*fields, "silent");
        message.reply_to_message_id = string_or_empty(*fields, "reply_to_message_id");
        message.story_reply_to_id = string_or_empty(*fields, "story_reply_to_id");
        message.forwarded_from_conversation_id = string_or_empty(*fields, "forwarded_from_conversation_id");
        message.forwarded_from_message_id = string_or_empty(*fields, "forwarded_from_message_id");
        message.forwarded_from_sender_user_id = string_or_empty(*fields, "forwarded_from_sender_user_id");
        message.forwarded_from_name = string_or_empty(*fields, "forwarded_from_name");
        const bool unread = message.sender_user_id != account_data().current_user_id
                         && (conversation_id != selected_conversation_id_ || !selected_read_active_);
        upsert_message(std::move(message), unread);
        return;
    }

    if (type == "message_edited") {
        apply_message_edited(conversation_id,
                             extract_payload_string(envelope_json, "message_id"),
                             extract_payload_string(envelope_json, "text"),
                             transport::read_envelope_text_formatting(envelope_json));
        return;
    }

    if (type == "message_deleted") {
        JsonValue root;
        if (!JsonParser(envelope_json).parse(root) || !root.is_object()) {
            return;
        }
        const auto* payload = find_member(*root.as_object(), "payload");
        if (!payload || !payload->is_object()) {
            return;
        }
        const auto& fields = *payload->as_object();
        const auto* batch = find_member(fields, "message_ids");
        if (!batch) {
            apply_message_deleted(conversation_id, string_or_empty(fields, "message_id"));
            return;
        }
        if (!batch->is_array() || batch->as_array()->empty() || batch->as_array()->size() > 10000) {
            return;
        }
        std::unordered_set<std::string> identifiers;
        identifiers.reserve(batch->as_array()->size());
        for (const auto& value : *batch->as_array()) {
            if (!value.is_string() || value.as_string()->empty() || value.as_string()->size() > 256 ||
                value.as_string()->find('\0') != std::string::npos ||
                !identifiers.insert(*value.as_string()).second) {
                return;
            }
        }
        if (!identifiers.contains(string_or_empty(fields, "message_id"))) {
            return;
        }
        const auto peer = std::find_if(account_data().conversations.begin(), account_data().conversations.end(), [&](const auto& item) {
            return item.conversation_id == conversation_id;
        });
        if (peer == account_data().conversations.end()) {
            return;
        }
        auto& deleted = account_data().deleted_message_ids[conversation_id];
        deleted.insert(identifiers.begin(), identifiers.end());
        for (auto& item : peer->messages) {
            if (identifiers.contains(item.message_id)) {
                item.deleted = true;
                preserve_message_deletion(item);
            }
        }
        return;
    }

    if (type == "message_read_update") {
        apply_read_marker(conversation_id,
                          extract_payload_string(envelope_json, "reader_user_id"),
                          extract_payload_string(envelope_json, "last_read_message_id"));
        return;
    }

    if (type == "message_reaction_updated") {
        apply_reaction_summary(conversation_id,
                               extract_payload_string(envelope_json, "message_id"),
                               extract_payload_string(envelope_json, "reaction_summary"));
        return;
    }

    if (type == "message_pin_updated") {
        JsonParser parser(envelope_json);
        JsonValue root;
        bool pinned = false;
        if (parser.parse(root) && root.is_object()) {
            const auto* payload = find_member(*root.as_object(), "payload");
            if (payload && payload->is_object()) {
                pinned = extract_bool(*payload->as_object(), "pinned");
            }
        }
        apply_pin_state(conversation_id,
                        extract_payload_string(envelope_json, "message_id"),
                        pinned);
        return;
    }

    if (type == "conversation_updated") {
        // Server fans out CONVERSATION_UPDATED on conversation_create /
        // add_participant / remove_participant. Refresh title + participants
        // locally so a participant added by another client shows up without
        // requiring a manual sync.
        JsonParser parser(envelope_json);
        JsonValue root;
        if (!parser.parse(root) || !root.is_object()) return;
        const auto* payload = find_member(*root.as_object(), "payload");
        if (payload == nullptr || !payload->is_object()) return;
        auto& conversation = ensure_conversation(conversation_id);
        const std::string peer_kind = string_or_empty(*payload->as_object(), "peer_kind");
        if (!peer_kind.empty()) conversation.peer_kind = peer_kind;
        const auto& fields = *payload->as_object();
        if (const auto version = read_nonnegative_version(fields, "version")) {
            // A names-only push cannot acknowledge unrelated missed changes.
            merge_user_display_names(conversation, read_user_display_names(fields), *version);
        }
        if (const auto* roles = find_member(fields, "roles"); roles && roles->is_object()) {
            conversation.roles.clear();
            for (const auto& [user, role] : *roles->as_object()) {
                if (role.is_string()) conversation.roles.emplace(user, *role.as_string());
            }
        }
        if (find_member(fields, "channel_username")) conversation.channel_username = string_or_empty(fields, "channel_username");
        if (find_member(fields, "channel_description")) conversation.channel_description = string_or_empty(fields, "channel_description");
        if (const auto* policy = find_member(fields, "group_policy"); policy && policy->is_object())
            conversation.group_permissions = static_cast<int>(extract_size(*policy->as_object(), "allowed"));
        if (auto tags = read_group_member_tags(fields); tags && tags->revision >= conversation.group_member_tags.revision)
            conversation.group_member_tags = std::move(*tags);
        if (find_member(fields, "auto_delete_seconds")) conversation.auto_delete_seconds = static_cast<int>(extract_size(fields, "auto_delete_seconds"));
        if (find_member(fields, "avatar_attachment_id")) conversation.avatar_attachment_id = string_or_empty(fields, "avatar_attachment_id");
        const std::string title = string_or_empty(*payload->as_object(), "title");
        if (!title.empty()) conversation.title = title;
        if (const auto* participants = find_member(*payload->as_object(), "participant_user_ids");
            participants && participants->is_array()) {
            std::vector<std::string> ids;
            for (const auto& value : *participants->as_array()) {
                if (value.is_string()) ids.push_back(*value.as_string());
            }
            if (!ids.empty()) conversation.participant_user_ids = std::move(ids);
        }
        return;
    }
}

const std::string& ChatStore::selected_conversation_id() const noexcept {
    return selected_conversation_id_;
}

const Conversation* ChatStore::selected_conversation() const {
    auto it = std::find_if(account_data().conversations.begin(), account_data().conversations.end(), [&](const auto& c) {
        return c.conversation_id == selected_conversation_id_;
    });
    return it == account_data().conversations.end() ? nullptr : &*it;
}

std::vector<Conversation> ChatStore::conversations() const {
    return account_data().conversations;
}

std::vector<Conversation> ChatStore::filtered_conversations(const std::string& query) const {
    if (query.empty()) return account_data().conversations;
    std::vector<Conversation> matches;
    for (const auto& conversation : account_data().conversations) {
        bool matched = contains_case_insensitive(conversation.conversation_id, query)
                    || contains_case_insensitive(conversation.title, query);
        for (const auto& user_id : conversation.participant_user_ids) {
            matched = matched || contains_case_insensitive(user_id, query);
        }
        for (const auto& message : conversation.messages) {
            matched = matched || (!message.scheduled && message_matches_query(message, query));
        }
        if (matched) matches.push_back(conversation);
    }
    return matches;
}

std::vector<MessageSearchResult> ChatStore::search_selected_messages(const std::string& query) const {
    std::vector<MessageSearchResult> results;
    if (query.empty()) return results;
    const auto* conversation = selected_conversation();
    if (conversation == nullptr) return results;
    for (std::size_t i = 0; i < conversation->messages.size(); ++i) {
        const auto& message = conversation->messages[i];
        if (message.scheduled || !message_matches_query(message, query)) continue;
        results.push_back(MessageSearchResult {
            .index = i,
            .message_id = message.message_id,
            .sender_user_id = message.sender_user_id,
            .snippet = message_search_snippet(message),
            .created_at_ms = message.created_at_ms,
        });
    }
    return results;
}



DeliverySnapshot ChatStore::delivery_state(const std::string& conversation_id,
                                              const std::string& message_id) const {
    const auto conversation=std::find_if(account_data().conversations.begin(),account_data().conversations.end(),
        [&](const auto& value){return value.conversation_id==conversation_id;});
    if(conversation==account_data().conversations.end())return {};
    const auto message=std::find_if(conversation->messages.begin(),conversation->messages.end(),
        [&](const auto& value){return value.message_id==message_id;});
    if(message==conversation->messages.end())return {};
    DeliverySnapshot result;
    if(message->sender_user_id!=account_data().current_user_id)result.state=DeliveryState::Received;
    else if(message->delivery_state=="pending")result.state=DeliveryState::Pending;
    else if(message->delivery_state=="failed")result.state=DeliveryState::Failed;
    else {result.readers=readers_for(*conversation,*message,account_data().current_user_id);result.state=result.readers.empty()?DeliveryState::Sent:DeliveryState::Read;}
    return result;
}

std::string ChatStore::delivery_tick(const std::string& conversation_id,
                                     const std::string& message_id) const {
    switch(delivery_state(conversation_id,message_id).state){
    case DeliveryState::Received:return "received";
    case DeliveryState::Pending:return "pending";
    case DeliveryState::Failed:return "failed";
    case DeliveryState::Sent:return "sent";
    case DeliveryState::Read:return "read";
    default:return {};
    }
}


std::string ChatStore::last_message_id(const std::string& conversation_id) const {
    auto it = std::find_if(account_data().conversations.begin(), account_data().conversations.end(), [&](const auto& c) {
        return c.conversation_id == conversation_id;
    });
    return it == account_data().conversations.end() ? std::string {} : it->last_message_id;
}

std::string ChatStore::last_history_message_id(const std::string& conversation_id) const {
    const auto peer=std::find_if(account_data().conversations.begin(),account_data().conversations.end(),[&](const auto& value) { return value.conversation_id==conversation_id; });
    if(peer!=account_data().conversations.end()) for(auto message=peer->messages.rbegin();message!=peer->messages.rend();++message) if(!message->scheduled && !message->deleted && !message->message_id.empty() && message->message_id.rfind("local_",0)!=0 && message->delivery_state!="pending" && message->delivery_state!="failed") return message->message_id;
    return {};
}

std::string ChatStore::history_next_before_message_id(const std::string& conversation_id) const {
    auto it = std::find_if(account_data().conversations.begin(), account_data().conversations.end(), [&](const auto& c) {
        return c.conversation_id == conversation_id;
    });
    return it == account_data().conversations.end() ? std::string {} : it->history_next_before_message_id;
}

bool ChatStore::history_has_more(const std::string& conversation_id) const {
    auto it = std::find_if(account_data().conversations.begin(), account_data().conversations.end(), [&](const auto& c) {
        return c.conversation_id == conversation_id;
    });
    return it != account_data().conversations.end() && it->history_has_more;
}

std::string ChatStore::latest_attachment_id(const std::string& conversation_id) const {
    auto it = std::find_if(account_data().conversations.begin(), account_data().conversations.end(), [&](const auto& c) {
        return c.conversation_id == conversation_id;
    });
    if (it == account_data().conversations.end()) return {};
    for (auto message = it->messages.rbegin(); message != it->messages.rend(); ++message) {
        if (!message->attachment_id.empty()) return message->attachment_id;
    }
    return {};
}

std::string ChatStore::latest_attachment_filename(const std::string& conversation_id) const {
    auto it = std::find_if(account_data().conversations.begin(), account_data().conversations.end(), [&](const auto& c) {
        return c.conversation_id == conversation_id;
    });
    if (it == account_data().conversations.end()) return {};
    for (auto message = it->messages.rbegin(); message != it->messages.rend(); ++message) {
        if (!message->attachment_id.empty() && !message->filename.empty()) return message->filename;
    }
    return {};
}

std::string ChatStore::attachment_filename(const std::string& conversation_id,
                                                  const std::string& attachment_id) const {
    auto it = std::find_if(account_data().conversations.begin(), account_data().conversations.end(), [&](const auto& c) {
        return c.conversation_id == conversation_id;
    });
    if (it == account_data().conversations.end()) return {};
    for (auto message = it->messages.rbegin(); message != it->messages.rend(); ++message) {
        if (message->attachment_id == attachment_id && !message->filename.empty()) {
            return message->filename;
        }
    }
    return {};
}

std::vector<backend::SyncCursor> ChatStore::sync_cursors() const {
    std::vector<backend::SyncCursor> cursors;
    for (const auto& conversation : account_data().conversations) {
        if (!conversation.conversation_id.empty()) {
            cursors.push_back(backend::SyncCursor {
                .conversation_id = conversation.conversation_id,
                .last_message_id = conversation.last_message_id,
                .version = conversation.sync_version,
                .preference_version = conversation.preference_version,
            });
        }
    }
    return cursors;
}

bool ChatStore::save_to_file(const std::string& path, std::string* error) const {
    if (!valid_attachment_comments(*this)) {
        if (error) {
            *error = "invalid_attachment_comment";
        }
        return false;
    }
    if (!valid_pending_photo_albums(*this)) {
        if (error) {
            *error = "invalid_photo_album_send_intent";
        }
        return false;
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        if (error) *error = "open_for_write_failed";
        return false;
    }

    return save_to_stream(out,error);
}

bool ChatStore::save_to_stream(std::ostream& out, std::string* error) const {
    if (!valid_attachment_comments(*this)) {
        if (error) {
            *error = "invalid_attachment_comment";
        }
        return false;
    }
    if (!valid_pending_photo_albums(*this)) {
        if (error) {
            *error = "invalid_photo_album_send_intent";
        }
        return false;
    }
    out << "{";
    out << "\"version\":2,";
    out << "\"account_scope\":";
    write_string(out, account_data().account_scope);
    out << ",";
    out << "\"current_user_id\":";
    write_string(out, account_data().current_user_id);
    out << ",\"selected_conversation_id\":";
    write_string(out, selected_conversation_id_);
    out << ",\"local_drafts\":{\"version\":1,\"revision\":";
    write_string(out, std::to_string(local_drafts_revision()));
    out << ",\"entries\":[";
    bool first_draft = true;
    for (const auto& [peer, local] : local_drafts()) {
        if (!std::exchange(first_draft, false)) {
            out << ',';
        }
        out << "{\"conversation_id\":";
        write_string(out, peer);
        out << ",\"text\":";
        write_string(out, local.draft.text);
        out << ",\"reply_to_message_id\":";
        write_string(out, local.draft.reply_to_message_id);
        out << ",\"revision\":";
        write_string(out, std::to_string(local.revision));
        if (!local.submitted_request_id.empty()) {
            out << ",\"submitted_request_id\":";
            write_string(out, local.submitted_request_id);
            if (local.submitted_preserves_draft) {
                out << ",\"submitted_preserves_draft\":true";
            }
        }
        out << ",\"dirty\":" << (local.dirty ? "true" : "false") << ",\"formatting\":";
        transport::write_text_formatting(out, local.draft.formatting, write_string);
        out << '}';
    }
    out << "]}";
    out << ",\"conversations\":[";
    for (std::size_t ci = 0; ci < account_data().conversations.size(); ++ci) {
        const auto& conversation = account_data().conversations[ci];
        if (ci > 0) out << ",";
        out << "{";
        out << "\"conversation_id\":";
        write_string(out, conversation.conversation_id);
        out << ",\"peer_kind\":";
        write_string(out, conversation.peer_kind);
        out << ",\"channel_username\":";
        write_string(out, conversation.channel_username);
        out << ",\"channel_description\":";
        write_string(out, conversation.channel_description);
        out << ",\"group_permissions\":" << conversation.group_permissions;
        out << ",\"group_member_tag_revision\":" << conversation.group_member_tags.revision << ",\"group_member_tags\":{";
        bool first_tag = true;
        for (const auto& [user, tag] : conversation.group_member_tags.tags) {
            if (!std::exchange(first_tag, false)) out << ',';
            write_string(out, user);
            out << ':';
            write_string(out, tag);
        }
        out << '}';
        out << ",\"auto_delete_seconds\":" << conversation.auto_delete_seconds;
        out << ",\"avatar_attachment_id\":";
        write_string(out, conversation.avatar_attachment_id);
        out << ",\"roles\":{";
        bool first_role = true;
        for (const auto& [user, role] : conversation.roles) {
            if (!first_role) out << ',';
            first_role = false;
            write_string(out, user);
            out << ':';
            write_string(out, role);
        }
        out << '}';
        out << ",\"title\":";
        write_string(out, conversation.title);
        out << ",\"unread_count\":" << conversation.unread_count;
        out << ",\"unread_state_version\":" << conversation.unread_state_version;
        if (conversation.mention_state) {
            const auto& state = *conversation.mention_state;
            out << ",\"mention_state\":{\"conversation_id\":";
            write_string(out, state.conversation_id);
            out << ",\"user_id\":";
            write_string(out, state.user_id);
            out << ",\"unread_count\":" << state.unread_count
                << ",\"pinned_unread_count\":" << state.pinned_unread_count
                << ",\"version\":" << state.version << '}';
        }
        out << ",\"preference_version\":" << conversation.preference_version;
        out << ",\"unread_mark\":" << (conversation.unread_mark ? "true" : "false");
        out << ",\"last_message_id\":";
        write_string(out, conversation.last_message_id);
        out << ",\"sync_version\":" << conversation.sync_version;
        out << ",\"history_next_before_message_id\":";
        write_string(out, conversation.history_next_before_message_id);
        out << ",\"history_has_more\":" << (conversation.history_has_more ? "true" : "false");
        out << ",\"user_names_version\":" << conversation.user_names_version;
        out << ",\"user_display_names\":{";
        bool first_name = true;
        for (const auto& [user, name] : conversation.user_display_names) {
            if (!first_name) {
                out << ",";
            }
            first_name = false;
            write_string(out, user);
            out << ":";
            write_string(out, name);
        }
        out << "}";
        out << ",\"pinned\":" << (conversation.pinned ? "true" : "false");
        out << ",\"archived\":" << (conversation.archived ? "true" : "false");
        out << ",\"muted_until_ms\":" << conversation.muted_until_ms;
        out << ",\"deleted_message_ids\":[";
        if(const auto known=account_data().deleted_message_ids.find(conversation.conversation_id);known!=account_data().deleted_message_ids.end()) {
            std::vector<std::string> ids(known->second.begin(),known->second.end()); std::sort(ids.begin(),ids.end());
            bool first=true; for(const auto& id:ids) { if(!first) out << ","; first=false; write_string(out,id); }
        }
        out << "]";
        out << ",\"read_markers\":{";
        for (std::size_t ri = 0; ri < conversation.read_markers.size(); ++ri) {
            if (ri > 0) out << ",";
            write_string(out, conversation.read_markers[ri].user_id);
            out << ":";
            write_string(out, conversation.read_markers[ri].last_read_message_id);
        }
        out << "}";
        out << ",\"participant_user_ids\":[";
        for (std::size_t pi = 0; pi < conversation.participant_user_ids.size(); ++pi) {
            if (pi > 0) out << ",";
            write_string(out, conversation.participant_user_ids[pi]);
        }
        out << "],\"messages\":[";
        for (std::size_t mi = 0; mi < conversation.messages.size(); ++mi) {
            const auto& message = conversation.messages[mi];
            if (mi > 0) out << ",";
            out << "{";
            out << "\"message_id\":";
            write_string(out, message.message_id);
            out << ",\"conversation_id\":";
            write_string(out, message.conversation_id);
            out << ",\"sender_user_id\":";
            write_string(out, message.sender_user_id);
            out << ",\"text\":";
            write_string(out, message.text);
            out << ",\"created_at_ms\":" << message.created_at_ms;
            out << ",\"edited\":" << (message.edited ? "true" : "false");
            out << ",\"deleted\":" << (message.deleted ? "true" : "false");
            out << ",\"delivery_state\":";
            write_string(out, message.delivery_state);
            out << ",\"delivery_error\":";
            write_string(out, message.delivery_error);
            if (!message.send_request_id.empty()) {
                out << ",\"send_request_id\":";
                write_string(out, message.send_request_id);
                if (!message.send_clear_draft) {
                    out << ",\"send_clear_draft\":false";
                }
            }
            if (!message.send_body_key.empty()) {
                out << ",\"send_body_key\":";
                write_string(out, message.send_body_key);
            }
            if (const auto& comment = message.send_attachment_comment) {
                out << ",\"send_attachment_comment\":{\"local_message_id\":";
                write_string(out, comment->local_message_id);
                out << ",\"request_id\":";
                write_string(out, comment->request_id);
                out << ",\"confirmed_message_id\":";
                write_string(out, comment->confirmed_message_id);
                out << "}";
            }
            if (const auto& source = message.send_forward_source) {
                out << ",\"send_forward_source\":{\"conversation_id\":";
                write_string(out, source->conversation_id);
                out << ",\"message_id\":";
                write_string(out, source->message_id);
                out << ",\"drop_author\":" << (source->options.drop_author ? "true" : "false")
                    << ",\"drop_media_captions\":" << (source->options.drop_media_captions ? "true" : "false");
                if (source->options.silent) {
                    out << ",\"silent\":true";
                }
                if (source->media_album) {
                    out << ",\"media_album\":true";
                }
                if (source->options.scheduled_at_ms) {
                    out << ",\"scheduled_at_ms\":" << source->options.scheduled_at_ms;
                }
                if (source->comment) {
                    out << ",\"comment\":{\"local_message_id\":";
                    write_string(out, source->comment->local_message_id);
                    out << ",\"request_id\":";
                    write_string(out, source->comment->request_id);
                    out << ",\"confirmed_message_id\":";
                    write_string(out, source->confirmed_comment_message_id);
                    out << '}';
                }
                out << '}';
            }
            if (message.send_album_size) {
                out << ",\"send_album_index\":" << message.send_album_index
                    << ",\"send_album_size\":" << message.send_album_size;
            }
            if (message.send_media_clear_draft.has_value()) {
                out << ",\"send_media_clear_draft\":" << (*message.send_media_clear_draft ? "true" : "false");
            }
            out << ",\"attachment_id\":";
            write_string(out, message.attachment_id);
            out << ",\"filename\":";
            write_string(out, message.filename);
            out << ",\"mime_type\":";
            write_string(out, message.mime_type);
            if (message.pin_action && !message.deleted) {
                out << ",\"pin_action\":{\"message_id\":";
                write_string(out, message.pin_action->message_id);
                out << ",\"notify_members\":" << (message.pin_action->notify_members ? "true" : "false") << '}';
            }
            if (message.call_action && !message.deleted) {
                const auto encoded = transport::call_message_json(*message.call_action);
                if (!encoded.empty()) {
                    out << ",\"call_action\":" << encoded;
                }
            }
            if (message.document_media) {
                const auto encoded = transport::document_media_json(*message.document_media);
                if (!encoded.empty()) {
                    out << ",\"document_media\":" << encoded;
                }
            }
            if (message.business_bot) {
                const auto& author = *message.business_bot;
                out << ",\"business_bot\":{\"id\":";
                write_string(out, author.id);
                out << ",\"name\":";
                write_string(out, author.name);
                out << ",\"username\":";
                write_string(out, author.username);
                out << '}';
            }
            if (!message.grouped_id.empty() || (message.send_forward_source && !message.send_album_size)) {
                out << ",\"grouped_id\":";
                write_string(out, message.grouped_id);
            }
            out << ",\"size_bytes\":" << message.size_bytes;
            if (message.media_unread) {
                out << ",\"media_unread\":" << (*message.media_unread ? "true" : "false");
            }
            if (message.mention_status) {
                const auto& status = *message.mention_status;
                out << ",\"mention_status\":{\"user_id\":";
                write_string(out, status.user_id);
                out << ",\"mentioned\":" << (status.mentioned ? "true" : "false")
                    << ",\"unread\":" << (status.unread ? "true" : "false")
                    << ",\"pinned\":" << (status.pinned ? "true" : "false")
                    << ",\"version\":" << status.version << '}';
            }
            out << ",\"preview_text\":";
            write_string(out, message.preview_text);
            out << ",\"reply_to_message_id\":";
            write_string(out, message.reply_to_message_id);
            if (!message.story_reply_to_id.empty()) {
                out << ",\"story_reply_to_id\":";
                write_string(out, message.story_reply_to_id);
            }
            out << ",\"forwarded_from_conversation_id\":";
            write_string(out, message.forwarded_from_conversation_id);
            out << ",\"forwarded_from_message_id\":";
            write_string(out, message.forwarded_from_message_id);
            out << ",\"forwarded_from_sender_user_id\":";
            write_string(out, message.forwarded_from_sender_user_id);
            out << ",\"forwarded_from_name\":";
            write_string(out, message.forwarded_from_name);
            out << ",\"reaction_summary\":";
            write_string(out, message.reaction_summary);
            out << ",\"pinned\":" << (message.pinned ? "true" : "false");
            out << ",\"silent\":" << (message.silent ? "true" : "false");
            out << ",\"scheduled_at_ms\":" << message.scheduled_at_ms;
            out << ",\"schedule_repeat_period\":" << message.schedule_repeat_period;
            out << ",\"scheduled\":" << (message.scheduled ? "true" : "false");
            if (const auto& card = message.contact_card) {
                out << ",\"contact_card\":{\"user_id\":";
                write_string(out, card->user_id);
                out << ",\"display_name\":";
                write_string(out, card->display_name);
                out << ",\"username\":";
                write_string(out, card->username);
                if (!card->vcard.empty()) {
                    out << ",\"vcard\":";
                    write_string(out, card->vcard);
                }
                out << '}';
            }
            if (!message.formatting.empty()) {
                out << ",\"formatting\":";
                transport::write_text_formatting(out, message.formatting, write_string);
            }
            if (message.poll) {
                out << ",\"poll\":";
                transport::write_poll(out, *message.poll, write_string);
            }
            if (message.checklist) {
                out << ",\"checklist\":";
                transport::write_checklist(out, *message.checklist, write_string);
            }
            out << "}";
        }
        out << "]}";
    }
    out << "]}";
    if (!out) {
        if (error) *error = "write_failed";
        return false;
    }
    return true;
}

bool ChatStore::load_from_file(const std::string& path, std::string* error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        if (error) *error = "open_for_read_failed";
        return false;
    }
    return load_from_stream(in,error);
}

bool ChatStore::load_from_stream(std::istream& in, std::string* error) {
    if (!in.good()) {
        if (error) {
            *error = "read_failed";
        }
        return false;
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();

    const std::string json = buffer.str();
    JsonParser parser(json);
    JsonValue root;
    if (!parser.parse(root) || !root.is_object()) {
        if (error) {
            *error = "invalid_json";
        }
        return false;
    }

    if (!transport::valid_schedule_repeat_metadata(root)) {
        if (error) {
            *error = "invalid_schedule_repeat_period";
        }
        return false;
    }
    if (!transport::valid_pin_action_metadata(root) || !transport::valid_message_mention_metadata(root)) {
        if (error) {
            *error = "invalid_pin_action";
        }
        return false;
    }
    const auto& object = *root.as_object();
    const auto saved_scope = string_or_empty(object, "account_scope");
    if (!account_data().account_scope.empty() && saved_scope != account_data().account_scope) {
        if (error) {
            *error = "cache_scope_mismatch";
        }
        return false;
    }
    // Decode without changing the published model, including invisible deletion state.
    ChatStore decoded;
    decoded.account_data().deleted_message_ids = account_data().deleted_message_ids;
    decoded.account_data().local_message_counter = account_data().local_message_counter;
    decoded.selected_read_active_ = selected_read_active_;
    std::vector<Conversation> loaded;
    std::unordered_set<std::string> send_request_ids;
    const auto saved_user = string_or_empty(object, "current_user_id");
    decoded.account_data().local_draft_revision = account_data().local_draft_revision;
    if (const auto* value = find_member(object, "local_drafts")) {
        const auto read_revision = [](const JsonObject& parent, const char* key)
                -> std::optional<std::uint64_t> {
            const auto* value = find_member(parent, key);
            const auto* text = value ? value->as_string() : nullptr;
            std::uint64_t revision = 0;
            if (!text || text->empty()) {
                return {};
            }
            const auto result = std::from_chars(text->data(), text->data() + text->size(), revision);
            if (result.ec != std::errc{} || result.ptr != text->data() + text->size()) {
                return {};
            }
            return revision;
        };
        const auto decode_drafts = [&]() {
            const auto* drafts = value->as_object();
            if (!drafts) {
                return false;
            }
            const auto* version_value = find_member(*drafts, "version");
            const auto* version = version_value ? std::get_if<double>(&version_value->storage) : nullptr;
            const auto clock = read_revision(*drafts, "revision");
            const auto* entries_value = find_member(*drafts, "entries");
            const auto* entries = entries_value ? entries_value->as_array() : nullptr;
            if (!version || *version != 1 || !clock || !entries
                    || (!entries->empty() && (saved_user.empty() || saved_scope.empty()))) {
                return false;
            }
            for (const auto& entry : *entries) {
                const auto* fields = entry.as_object();
                if (!fields) {
                    return false;
                }
                const auto* peer = find_member(*fields, "conversation_id");
                const auto* text = find_member(*fields, "text");
                const auto* reply = find_member(*fields, "reply_to_message_id");
                const auto* dirty_value = find_member(*fields, "dirty");
                const auto* dirty = dirty_value ? std::get_if<bool>(&dirty_value->storage) : nullptr;
                const auto revision = read_revision(*fields, "revision");
                const auto* format_value = find_member(*fields, "formatting");
                const auto* format = format_value ? format_value->as_object() : nullptr;
                if (!peer || !peer->is_string() || peer->as_string()->empty()
                        || !text || !text->is_string() || !reply || !reply->is_string()
                        || !dirty || !revision || *revision == 0 || *revision > *clock || !format) {
                    return false;
                }
                const auto* spans = find_member(*format, "spans");
                const auto* blocks = find_member(*format, "blocks");
                auto formatting = transport::read_text_formatting(*fields);
                if (!spans || !spans->is_array() || !blocks || !blocks->is_array()
                        || spans->as_array()->size() != formatting.spans.size()
                        || blocks->as_array()->size() != formatting.blocks.size()) {
                    return false;
                }
                backend::ConversationDraft draft{*peer->as_string(), *text->as_string(),
                    *reply->as_string(), 0, std::move(formatting)};
                std::string submitted_request_id;
                if (const auto* submitted = find_member(*fields, "submitted_request_id")) {
                    if (!submitted->is_string() || !backend::valid_text_send_request_id(*submitted->as_string())) {
                        return false;
                    }
                    submitted_request_id = *submitted->as_string();
                }
                bool submitted_preserves_draft = false;
                if (const auto* preserve_value = find_member(*fields, "submitted_preserves_draft")) {
                    const auto* preserve = std::get_if<bool>(&preserve_value->storage);
                    if (!preserve || (*preserve && submitted_request_id.empty())) {
                        return false;
                    }
                    submitted_preserves_draft = *preserve;
                }
                if (!decoded.account_data().local_drafts.emplace(draft.conversation_id,
                        LocalDraftState{draft, *revision, *dirty, std::move(submitted_request_id),
                            submitted_preserves_draft}).second) {
                    return false;
                }
            }
            decoded.account_data().local_draft_revision =
                (std::max)(decoded.account_data().local_draft_revision, *clock);
            return true;
        };
        if (!decode_drafts()) {
            if (error) {
                *error = "invalid_local_drafts";
            }
            return false;
        }
    }
    const auto* conversations = find_member(object, "conversations");
    if (conversations && conversations->is_array()) {
        for (const auto& conv_value : *conversations->as_array()) {
            if (!conv_value.is_object()) {
                continue;
            }
            const auto& conv_object = *conv_value.as_object();
            Conversation conversation;
            conversation.conversation_id = string_or_empty(conv_object, "conversation_id");
            if (!transport::read_conversation_mention_state(conv_object, conversation.mention_state)
                    || (conversation.mention_state && !valid_mention_state(
                        *conversation.mention_state, saved_user, conversation.conversation_id))) {
                if (error) {
                    *error = "invalid_mention_state";
                }
                return false;
            }
            if (conversation.conversation_id.empty()) {
                continue;
            }
            conversation.title = string_or_empty(conv_object, "title");
            conversation.peer_kind = string_or_empty(conv_object, "peer_kind");
            conversation.channel_username = string_or_empty(conv_object, "channel_username");
            conversation.channel_description = string_or_empty(conv_object, "channel_description");
            conversation.group_permissions = static_cast<int>(extract_size(conv_object, "group_permissions"));
            conversation.group_member_tags =
                read_group_member_tags(conv_object).value_or(backend::GroupMemberTagSnapshot{});
            conversation.auto_delete_seconds = static_cast<int>(extract_size(conv_object, "auto_delete_seconds"));
            conversation.avatar_attachment_id = string_or_empty(conv_object, "avatar_attachment_id");
            if (const auto* roles = find_member(conv_object, "roles"); roles && roles->is_object()) {
                for (const auto& [user, role] : *roles->as_object()) {
                    if (role.is_string()) {
                        conversation.roles.emplace(user, *role.as_string());
                    }
                }
            }
            conversation.unread_count = extract_size(conv_object, "unread_count");
            conversation.last_message_id = string_or_empty(conv_object, "last_message_id");
            conversation.sync_version = static_cast<int>(extract_size(conv_object, "sync_version"));
            if (find_member(conv_object, "unread_state_version")) {
                const auto version = read_nonnegative_version(conv_object, "unread_state_version");
                if (!version) {
                    if (error) {
                        *error = "Invalid cached unread state version";
                    }
                    return false;
                }
                conversation.unread_state_version = *version;
            }
            if (find_member(conv_object, "preference_version")) {
                const auto version = read_nonnegative_version(conv_object, "preference_version");
                if (!version) {
                    if (error) {
                        *error = "Invalid cached conversation preference version";
                    }
                    return false;
                }
                conversation.preference_version = *version;
            }
            if (const auto* mark = find_member(conv_object, "unread_mark")) {
                const auto* value = std::get_if<bool>(&mark->storage);
                if (!value) {
                    if (error) {
                        *error = "Invalid cached unread reminder";
                    }
                    return false;
                }
                conversation.unread_mark = *value;
            }
            conversation.history_next_before_message_id =
                string_or_empty(conv_object, "history_next_before_message_id");
            conversation.history_has_more = extract_bool(conv_object, "history_has_more");
            if (const auto version = read_nonnegative_version(conv_object, "user_names_version")) {
                merge_user_display_names(conversation, read_user_display_names(conv_object), *version);
            }
            conversation.pinned = extract_bool(conv_object, "pinned");
            conversation.archived = extract_bool(conv_object, "archived");
            conversation.muted_until_ms = extract_number(conv_object, "muted_until_ms");
            if (const auto* deleted = find_member(conv_object, "deleted_message_ids"); deleted && deleted->is_array()) {
                for (const auto& id : *deleted->as_array()) {
                    if (id.is_string() && !id.as_string()->empty()) {
                        decoded.account_data().deleted_message_ids[conversation.conversation_id].insert(*id.as_string());
                    }
                }
            }
            const auto* markers = find_member(conv_object, "read_markers");
            if (markers && markers->is_object()) {
                for (const auto& [user_id, marker_value] : *markers->as_object()) {
                    if (marker_value.is_string()) {
                        conversation.read_markers.push_back(backend::ReadMarker{
                            .user_id = user_id,
                            .last_read_message_id = *marker_value.as_string(),
                        });
                    }
                }
            }

            const auto* participants = find_member(conv_object, "participant_user_ids");
            if (participants && participants->is_array()) {
                for (const auto& participant : *participants->as_array()) {
                    if (participant.is_string()) {
                        conversation.participant_user_ids.push_back(*participant.as_string());
                    }
                }
            }

            const auto* messages = find_member(conv_object, "messages");
            if (messages && messages->is_array()) {
                for (const auto& msg_value : *messages->as_array()) {
                    if (!msg_value.is_object()) {
                        continue;
                    }
                    const auto& msg_object = *msg_value.as_object();
                    std::optional<PendingPhotoAlbumForwardSource> forward_source;
                    if (const auto* value = find_member(msg_object, "send_forward_source")) {
                        const auto* fields = value->as_object();
                        const auto* source = fields ? find_member(*fields, "conversation_id") : nullptr;
                        const auto* identifier = fields ? find_member(*fields, "message_id") : nullptr;
                        const auto* author = fields ? find_member(*fields, "drop_author") : nullptr;
                        const auto* captions = fields ? find_member(*fields, "drop_media_captions") : nullptr;
                        const auto* drop_author = author ? std::get_if<bool>(&author->storage) : nullptr;
                        const auto* drop_captions = captions ? std::get_if<bool>(&captions->storage) : nullptr;
                        const auto* silent_value = fields ? find_member(*fields, "silent") : nullptr;
                        const auto* silent = silent_value ? std::get_if<bool>(&silent_value->storage) : nullptr;
                        const auto* date_value = fields ? find_member(*fields, "scheduled_at_ms") : nullptr;
                        const auto* date = date_value ? std::get_if<double>(&date_value->storage) : nullptr;
                        const auto* media_value = fields ? find_member(*fields, "media_album") : nullptr;
                        const auto* media_album = media_value ? std::get_if<bool>(&media_value->storage) : nullptr;
                        const auto* comment_value = fields ? find_member(*fields, "comment") : nullptr;
                        if (!fields || fields->size() != 4 + (comment_value ? 1 : 0)
                                    + (silent_value ? 1 : 0) + (date_value ? 1 : 0) + (media_value ? 1 : 0)
                                || (media_value && (!media_album || !*media_album))
                                || (date_value && (!date || !std::isfinite(*date) || *date <= 0
                                    || *date > 253402300799999.0 || std::floor(*date) != *date || comment_value))
                                || (silent_value && (!silent || !*silent)) || !source || !source->as_string()
                                || !identifier || !identifier->as_string() || !drop_author || !drop_captions
                                || (*drop_captions && !*drop_author)) {
                            if (error) {
                                *error = "invalid_photo_album_forward_intent";
                            }
                            return false;
                        }
                        forward_source = PendingPhotoAlbumForwardSource{*source->as_string(), *identifier->as_string(),
                            {*drop_author, *drop_captions, silent && *silent, date ? static_cast<long long>(*date) : 0}};
                        forward_source->media_album = media_album && *media_album;
                        if (comment_value) {
                            const auto* comment = comment_value->as_object();
                            const auto* local = comment ? find_member(*comment, "local_message_id") : nullptr;
                            const auto* key = comment ? find_member(*comment, "request_id") : nullptr;
                            const auto* confirmed = comment ? find_member(*comment, "confirmed_message_id") : nullptr;
                            if (!comment || comment->size() != 3 || !local || !local->as_string()
                                    || !key || !key->as_string() || !confirmed || !confirmed->as_string()
                                    || (!confirmed->as_string()->empty()
                                        && !canonical_comment_id(*confirmed->as_string()))) {
                                if (error) {
                                    *error = "invalid_photo_album_forward_comment";
                                }
                                return false;
                            }
                            forward_source->comment = PhotoAlbumForwardCommentReference{
                                *local->as_string(), *key->as_string()};
                            forward_source->confirmed_comment_message_id = *confirmed->as_string();
                        }
                        for (const auto* name : {"message_id", "conversation_id", "sender_user_id", "attachment_id",
                                                 "filename", "mime_type", "text", "delivery_state", "grouped_id",
                                                 "send_request_id"}) {
                            const auto* field = find_member(msg_object, name);
                            if (!field || !field->as_string()) {
                                if (error) {
                                    *error = "invalid_photo_album_forward_intent";
                                }
                                return false;
                            }
                        }
                        for (const auto* name : {"silent", "deleted", "edited", "scheduled", "pinned"}) {
                            const auto* field = find_member(msg_object, name);
                            if (!field || !std::get_if<bool>(&field->storage)) {
                                if (error) {
                                    *error = "invalid_photo_album_forward_intent";
                                }
                                return false;
                            }
                        }
                    }
                    if (forward_source || find_member(msg_object, "send_album_size") || find_member(msg_object, "send_album_index")) {
                        const auto size = transport::read_nonnegative_integer(msg_object, "size_bytes",
                            (!forward_source || forward_source->media_album)
                                && string_or_empty(msg_object, "mime_type") == "video/mp4"
                                ? static_cast<long long>(backend::attachment_upload_max_bytes) : media::photo_max_bytes);
                        const auto timestamp = transport::read_nonnegative_integer(
                            msg_object, "created_at_ms", 9007199254740991LL);
                        const auto* text = find_member(msg_object, "text");
                        if (!size || (!*size && !(forward_source && !find_member(msg_object, "send_album_size")))
                                || !timestamp || !*timestamp || !text || !text->as_string()) {
                            if (error) {
                                *error = "invalid_photo_album_send_intent";
                            }
                            return false;
                        }
                        for (const auto* name : {"silent", "deleted", "edited", "scheduled", "pinned"}) {
                            const auto* field = find_member(msg_object, name);
                            if (field && !std::get_if<bool>(&field->storage)) {
                                if (error) {
                                    *error = "invalid_photo_album_send_intent";
                                }
                                return false;
                            }
                        }
                        for (const auto* name : {"scheduled_at_ms", "schedule_repeat_period"}) {
                            if (find_member(msg_object, name)) {
                                const auto maximum = !forward_source && std::string_view(name) == "scheduled_at_ms"
                                    ? 253402300799999LL : 0LL;
                                const auto value = transport::read_nonnegative_integer(msg_object, name, maximum);
                                if (!value) {
                                    if (error) {
                                        *error = "invalid_photo_album_send_intent";
                                    }
                                    return false;
                                }
                            }
                        }
                        for (const auto* name : {"reply_to_message_id", "story_reply_to_id",
                                "forwarded_from_message_id", "forwarded_from_conversation_id",
                                "forwarded_from_sender_user_id", "forwarded_from_name"}) {
                            const auto* field = find_member(msg_object, name);
                            if (field && !field->as_string()) {
                                if (error) {
                                    *error = "invalid_photo_album_send_intent";
                                }
                                return false;
                            }
                        }
                    }
                    if (!transport::valid_pin_action_message(msg_object)
                            || (transport::has_pin_action(msg_object)
                                && (conversation.peer_kind != "group" && conversation.peer_kind != "supergroup"
                                    && conversation.peer_kind != "megagroup"))) {
                        if (error) {
                            *error = "invalid_pin_action";
                        }
                        return false;
                    }
                    Message message;
                    message.send_forward_source = std::move(forward_source);
                    message.message_id = string_or_empty(msg_object, "message_id");
                    if (message.message_id.empty()) {
                        continue;
                    }
                    message.conversation_id = string_or_empty(msg_object, "conversation_id");
                    if (message.conversation_id.empty()) {
                        message.conversation_id = conversation.conversation_id;
                    }
                    message.sender_user_id = string_or_empty(msg_object, "sender_user_id");
                    message.text = string_or_empty(msg_object, "text");
                    message.created_at_ms = extract_number(msg_object, "created_at_ms");
                    message.edited = extract_bool(msg_object, "edited");
                    message.deleted = extract_bool(msg_object, "deleted");
                    message.delivery_state = string_or_empty(msg_object, "delivery_state");
                    message.delivery_error = string_or_empty(msg_object, "delivery_error");
                    message.attachment_id = string_or_empty(msg_object, "attachment_id");
                    message.filename = string_or_empty(msg_object, "filename");
                    message.mime_type = string_or_empty(msg_object, "mime_type");
                    message.document_media = transport::read_document_media(msg_object);
                    message.media_unread = transport::read_media_unread(msg_object);
                    if (!transport::read_business_bot_author(msg_object, message.business_bot)) {
                        if (error) {
                            *error = "invalid_business_bot_author";
                        }
                        return false;
                    }
                    if (!read_grouped_id(msg_object, message.grouped_id)
                            || (!message.grouped_id.empty() && !message.deleted
                                && (!media::is_album_member(message.document_media, message.mime_type)
                                    || message.attachment_id.empty()))) {
                        if (error) {
                            *error = "invalid_media_group";
                        }
                        return false;
                    }
                    if (!transport::read_message_mention_status(msg_object, message.mention_status)
                            || (message.mention_status && !valid_mention_status(*message.mention_status, saved_user))) {
                        if (error) {
                            *error = "invalid_mention_status";
                        }
                        return false;
                    }
                    message.call_action = transport::read_call_message(msg_object);
                    message.pin_action = transport::read_pin_action(msg_object);
                    message.size_bytes = static_cast<long long>(extract_size(msg_object, "size_bytes"));
                    message.preview_text = string_or_empty(msg_object, "preview_text");
                    message.reply_to_message_id = string_or_empty(msg_object, "reply_to_message_id");
                    message.story_reply_to_id = string_or_empty(msg_object, "story_reply_to_id");
                    message.forwarded_from_conversation_id =
                        string_or_empty(msg_object, "forwarded_from_conversation_id");
                    message.forwarded_from_message_id = string_or_empty(msg_object, "forwarded_from_message_id");
                    message.forwarded_from_sender_user_id =
                        string_or_empty(msg_object, "forwarded_from_sender_user_id");
                    message.forwarded_from_name = string_or_empty(msg_object, "forwarded_from_name");
                    message.reaction_summary = string_or_empty(msg_object, "reaction_summary");
                    message.pinned = extract_bool(msg_object, "pinned");
                    message.silent = extract_bool(msg_object, "silent");
                    message.scheduled_at_ms = extract_number(msg_object, "scheduled_at_ms");
                    message.scheduled = extract_bool(msg_object, "scheduled");
                    message.schedule_repeat_period = transport::read_schedule_repeat_period(msg_object).value_or(0);
                    message.contact_card = transport::read_contact_card(msg_object);
                    message.formatting = transport::read_text_formatting(msg_object);
                    message.poll = transport::read_poll(msg_object);
                    message.checklist = transport::read_checklist(msg_object);
                    if (message.send_forward_source && !find_member(msg_object, "send_album_size")
                            && !find_member(msg_object, "send_album_index")) {
                        if (const auto* document = find_member(msg_object, "document_media"); document
                                && !std::holds_alternative<std::nullptr_t>(document->storage)
                                && (!(media::is_sent_as_file(message.document_media)
                                        || (message.document_media
                                            && ((message.document_media->kind == media::DocumentMediaKind::Regular
                                                    && message.mime_type == "video/mp4")
                                                || message.document_media->kind == media::DocumentMediaKind::Animation
                                                || message.document_media->kind == media::DocumentMediaKind::Voice
                                                || message.document_media->kind == media::DocumentMediaKind::VideoNote
                                                || message.document_media->kind == media::DocumentMediaKind::Sticker
                                                || media::is_music(message.document_media, message.mime_type))))
                                    || !media::valid_document_media_for_mime(*message.document_media, message.mime_type))) {
                            if (error) {
                                *error = "invalid_message_forward_intent";
                            }
                            return false;
                        }
                        if (!transport::valid_optional_contact_card(msg_object)
                                || !transport::valid_optional_poll(msg_object)) {
                            if (error) {
                                *error = "invalid_message_forward_intent";
                            }
                            return false;
                        }
                        for (const auto* name : {"checklist",
                                                 "call_action", "pin_action", "business_bot"}) {
                            const auto* value = find_member(msg_object, name);
                            if (value && !std::holds_alternative<std::nullptr_t>(value->storage)) {
                                if (error) {
                                    *error = "invalid_message_forward_intent";
                                }
                                return false;
                            }
                        }
                        if (const auto* value = find_member(msg_object, "formatting"); value
                                && !std::holds_alternative<std::nullptr_t>(value->storage)) {
                            const auto* layout = value->as_object();
                            const auto* spans = layout ? find_member(*layout, "spans") : nullptr;
                            const auto* blocks = layout ? find_member(*layout, "blocks") : nullptr;
                            if (!spans || !spans->is_array() || !blocks || !blocks->is_array()
                                    || spans->as_array()->size() != message.formatting.spans.size()
                                    || blocks->as_array()->size() != message.formatting.blocks.size()) {
                                if (error) {
                                    *error = "invalid_message_forward_intent";
                                }
                                return false;
                            }
                        }
                    }
                    const auto* album_size = find_member(msg_object, "send_album_size");
                    const auto* album_index = find_member(msg_object, "send_album_index");
                    if (album_size || album_index) {
                        const auto size = transport::read_nonnegative_integer(
                            msg_object, "send_album_size", static_cast<long long>(media::media_group_max_items));
                        const auto index = transport::read_nonnegative_integer(
                            msg_object, "send_album_index", static_cast<long long>(media::media_group_max_items));
                        if (!size || !index || *size < 2 || *index >= *size) {
                            if (error) {
                                *error = "invalid_photo_album_send_intent";
                            }
                            return false;
                        }
                        message.send_album_size = static_cast<int>(*size);
                        message.send_album_index = static_cast<int>(*index);
                        const auto* document = find_member(msg_object, "document_media");
                        if (document && !std::holds_alternative<std::nullptr_t>(document->storage)
                                && ((message.send_forward_source && !message.send_forward_source->media_album)
                                    || !media::is_regular_album_video(
                                        message.document_media, message.mime_type))) {
                            if (error) {
                                *error = "invalid_photo_album_send_intent";
                            }
                            return false;
                        }
                        for (const auto* name : {"contact_card", "poll", "checklist",
                                                 "call_action", "pin_action", "business_bot"}) {
                            const auto* field = find_member(msg_object, name);
                            if (field && !std::holds_alternative<std::nullptr_t>(field->storage)) {
                                if (error) {
                                    *error = "invalid_photo_album_send_intent";
                                }
                                return false;
                            }
                        }
                        if (const auto* layout_value = find_member(msg_object, "formatting");
                                layout_value && !std::holds_alternative<std::nullptr_t>(layout_value->storage)) {
                            const auto* layout = layout_value->as_object();
                            const auto* spans = layout ? find_member(*layout, "spans") : nullptr;
                            const auto* blocks = layout ? find_member(*layout, "blocks") : nullptr;
                            if (!spans || !spans->is_array() || !blocks || !blocks->is_array()
                                    || spans->as_array()->size() != message.formatting.spans.size()
                                    || blocks->as_array()->size() != message.formatting.blocks.size()) {
                                if (error) {
                                    *error = "invalid_photo_album_send_intent";
                                }
                                return false;
                            }
                        }
                    }
                    if (const auto* clear_value = find_member(msg_object, "send_clear_draft")) {
                        const auto* clear = std::get_if<bool>(&clear_value->storage);
                        if (!clear || (!*clear && string_or_empty(msg_object, "send_request_id").empty())) {
                            if (error) {
                                *error = "invalid_text_send_intent";
                            }
                            return false;
                        }
                        message.send_clear_draft = *clear;
                    }
                    if (const auto* value = find_member(msg_object, "send_attachment_comment")) {
                        const auto* object = value->as_object();
                        const auto* local = object ? find_member(*object, "local_message_id") : nullptr;
                        const auto* request = object ? find_member(*object, "request_id") : nullptr;
                        const auto* confirmed = object ? find_member(*object, "confirmed_message_id") : nullptr;
                        if (!object || object->size() != 3 || !local || !local->as_string()
                                || !request || !request->as_string() || !confirmed || !confirmed->as_string()
                                || (!confirmed->as_string()->empty() && !canonical_comment_id(*confirmed->as_string()))) {
                            if (error) {
                                *error = "invalid_attachment_comment";
                            }
                            return false;
                        }
                        const auto* policy_value = find_member(msg_object, "send_media_clear_draft");
                        const auto* policy = policy_value ? std::get_if<bool>(&policy_value->storage) : nullptr;
                        if (!policy || *policy || message.send_album_size || message.send_forward_source
                                || string_or_empty(msg_object, "send_body_key").empty()
                                || string_or_empty(msg_object, "send_request_id").empty()) {
                            if (error) {
                                *error = "invalid_attachment_comment";
                            }
                            return false;
                        }
                        message.send_media_clear_draft = false;
                        message.send_attachment_comment = AttachmentCommentReference{
                            *local->as_string(), *request->as_string(), *confirmed->as_string()};
                    }
                    if (const auto* body = find_member(msg_object, "send_body_key")) {
                        const auto* value = body->as_string();
                        if (!value || !backend::valid_send_request_id(*value)) {
                            if (error) {
                                *error = "invalid_attachment_send_intent";
                            }
                            return false;
                        }
                        message.send_body_key = *value;
                    }
                    if (const auto* key = find_member(msg_object, "send_request_id")) {
                        const auto* value = key->as_string();
                        if (!value) {
                            if (error) {
                                *error = "invalid_text_send_intent";
                            }
                            return false;
                        }
                        message.send_request_id = *value;
                        if (!value->empty() && (!backend::valid_send_request_id(*value)
                                || !local_pending_identity(message, saved_user)
                                || (!account_data().current_user_id.empty() && account_data().current_user_id != saved_user)
                                || message.conversation_id != conversation.conversation_id
                                || (message.send_album_size ? !(message.send_forward_source
                                    ? photo_album_forward_member_metadata(message) : photo_album_member_metadata(message))
                                    : message.send_forward_source ? !message_forward_metadata(message)
                                    : message.send_body_key.empty() ? !text_send_metadata(message)
                                                                  : !reliable_attachment_metadata(message))
                                || (!message.send_album_size && !send_request_ids.insert(*value).second))) {
                            if (error) {
                                *error = message.send_body_key.empty()
                                    ? "invalid_text_send_intent" : "invalid_attachment_send_intent";
                            }
                            return false;
                        }
                        if (!value->empty() && !message.send_album_size && message.delivery_state == "pending") {
                            message.delivery_state = "failed";
                            message.delivery_error = "Delivery was interrupted. Retry this message to check its status.";
                        }
                    }
                    if (const auto* policy_value = find_member(msg_object, "send_media_clear_draft")) {
                        const auto* policy = std::get_if<bool>(&policy_value->storage);
                        const auto deleted = decoded.account_data().deleted_message_ids.find(conversation.conversation_id);
                        const bool known_deleted = deleted != decoded.account_data().deleted_message_ids.end()
                            && deleted->second.contains(message.message_id);
                        if (!policy || !local_pending_identity(message, saved_user)
                                || (!account_data().current_user_id.empty() && account_data().current_user_id != saved_user)
                                || known_deleted || (!message.send_request_id.empty() && message.send_body_key.empty())
                                || message.conversation_id != conversation.conversation_id
                                || (message.send_album_size ? !photo_album_member_metadata(message)
                                                            : !attachment_send_metadata(message))) {
                            if (error) {
                                *error = "invalid_attachment_send_intent";
                            }
                            return false;
                        }
                        message.send_media_clear_draft = *policy;
                    }
                    if (!message.send_body_key.empty()) {
                        const auto deleted = decoded.account_data().deleted_message_ids.find(conversation.conversation_id);
                        if (saved_scope.empty() || !local_pending_identity(message, saved_user)
                                || (deleted != decoded.account_data().deleted_message_ids.end()
                                    && deleted->second.contains(message.message_id))
                                || (message.send_album_size ? !photo_album_member_metadata(message)
                                                            : !reliable_attachment_metadata(message))) {
                            if (error) {
                                *error = "invalid_attachment_send_intent";
                            }
                            return false;
                        }
                    }
                    if ((message.send_album_size && !message.send_forward_source && message.send_body_key.empty())
                            || (message.send_forward_source && !(message.send_album_size
                                ? photo_album_forward_member_metadata(message) : message_forward_metadata(message)))) {
                        if (error) {
                            *error = "invalid_photo_album_send_intent";
                        }
                        return false;
                    }
                    decoded.preserve_message_deletion(message);
                    conversation.messages.push_back(std::move(message));
                }
            }
            if (!media::valid_media_groups(conversation.messages, [](const auto& message) {
                    return message.deleted || (!message.attachment_id.empty()
                        && media::is_album_member(message.document_media, message.mime_type));
                })) {
                if (error) {
                    *error = "invalid_media_group";
                }
                return false;
            }
            if (conversation.last_message_id.empty() && !conversation.messages.empty()) {
                conversation.last_message_id = conversation.messages.back().message_id;
            }
            loaded.push_back(std::move(conversation));
        }
    }

    decoded.account_data().conversations = std::move(loaded);
    decoded.account_data().account_scope = saved_scope;
    decoded.account_data().current_user_id = string_or_empty(object, "current_user_id");
    if (!valid_attachment_comments(decoded)) {
        if (error) {
            *error = "invalid_attachment_comment";
        }
        return false;
    }
    if (!valid_pending_photo_albums(decoded)) {
        if (error) {
            *error = "invalid_photo_album_send_intent";
        }
        return false;
    }
    for (auto& peer : decoded.account_data().conversations) {
        for (auto& message : peer.messages) {
            if (message.send_album_size && message.delivery_state == "pending") {
                message.delivery_state = "failed";
                message.delivery_error = "Delivery was interrupted. Retry this album to check its status.";
            }
        }
    }
    for (auto& entry : decoded.account_data().local_drafts) {
        (void)validated_local_draft_send(decoded, entry.second);
    }
    // Legacy snapshots carry local IDs but no allocator state. Recover only
    // representable numbers; opaque IDs remain unchanged and collision-checked.
    for (const auto& conversation : decoded.account_data().conversations) {
        for (const auto& message : conversation.messages) {
            recover_local_message_counter(decoded.account_data().local_message_counter, message.message_id);
        }
    }
    for (const auto& entry : decoded.account_data().deleted_message_ids) {
        for (const auto& id : entry.second) {
            recover_local_message_counter(decoded.account_data().local_message_counter, id);
        }
    }
    decoded.selected_conversation_id_ = string_or_empty(object, "selected_conversation_id");
    if (decoded.selected_conversation_id_.empty() && !decoded.account_data().conversations.empty()) {
        decoded.selected_conversation_id_ = decoded.account_data().conversations.front().conversation_id;
    }
    static_assert(std::is_nothrow_move_assignable_v<ChatStore>);
    static_assert(std::is_nothrow_move_assignable_v<AccountData>);
    // Preserve explicitly shared account bindings while committing atomically.
    account_data() = std::move(decoded.account_data());
    selected_conversation_id_ = std::move(decoded.selected_conversation_id_);
    selected_read_active_ = decoded.selected_read_active_;
    return true;
}

Conversation& ChatStore::ensure_conversation(const std::string& conversation_id) {
    auto it = std::find_if(account_data().conversations.begin(), account_data().conversations.end(), [&](const auto& c) {
        return c.conversation_id == conversation_id;
    });
    if (it != account_data().conversations.end()) return *it;

    Conversation conversation;
    conversation.conversation_id = conversation_id;
    account_data().conversations.push_back(std::move(conversation));
    return account_data().conversations.back();
}

void ChatStore::preserve_message_deletion(Message& message) {
    if(message.message_id.empty()) return;
    if(message.deleted) account_data().deleted_message_ids[message.conversation_id].insert(message.message_id);
    else if(const auto known=account_data().deleted_message_ids.find(message.conversation_id);known!=account_data().deleted_message_ids.end() && known->second.contains(message.message_id)) message.deleted=true;
    if(message.deleted) {
        message.send_request_id.clear();
        message.send_body_key.clear();
        message.send_attachment_comment.reset();
        message.send_forward_source.reset();
        message.send_album_index = 0;
        message.send_album_size = 0;
        message.send_clear_draft = true;
        message.send_media_clear_draft.reset();
        message.text.clear();
        message.story_reply_to_id.clear();
        message.call_action.reset();
        message.pin_action.reset();
        message.contact_card.reset();
        message.formatting = {};
        message.poll.reset();
        message.checklist.reset();
        message.media_unread.reset();
    }
}

void ChatStore::upsert_message(Message message, bool count_unread) {
    preserve_message_deletion(message);
    auto& conversation = ensure_conversation(message.conversation_id);
    auto it = std::find_if(conversation.messages.begin(), conversation.messages.end(), [&](const auto& m) {
        return m.message_id == message.message_id;
    });
    if (it != conversation.messages.end() && it->send_album_size && !message.send_album_size) {
        return;
    }
    if (it == conversation.messages.end()) {
        conversation.messages.push_back(std::move(message));
        if (conversation.messages.back().message_id.rfind("local_", 0) != 0) {
            conversation.last_message_id = conversation.messages.back().message_id;
        }
        if(count_unread && !conversation.messages.back().deleted) ++conversation.unread_count;
    } else {
        preserve_media_read(message, *it);
        if (it->mention_status && (!message.mention_status
                || message.mention_status->version <= it->mention_status->version)) {
            message.mention_status = it->mention_status;
        }
        if (!message.deleted && it->poll) {
            if (!message.poll || message.poll->revision < it->poll->revision) message.poll = it->poll;
            else {
                if (!message.poll->my_choices) message.poll->my_choices = it->poll->my_choices;
                if (!message.poll->can_close) message.poll->can_close = it->poll->can_close;
            }
        }
        if (!message.deleted && it->checklist && (!message.checklist || message.checklist->revision < it->checklist->revision))
            message.checklist = it->checklist;
        *it = std::move(message);
        if (!conversation.messages.empty()) {
            const auto& last_id = conversation.messages.back().message_id;
            if (last_id.rfind("local_", 0) != 0) conversation.last_message_id = last_id;
        }
    }
}

void ChatStore::apply_poll_snapshot(const std::string& conversation_id, const std::string& message_id,
                                  backend::PollSnapshot poll) {
    auto peer = std::find_if(account_data().conversations.begin(), account_data().conversations.end(),
        [&](const auto& item) { return item.conversation_id == conversation_id; });
    if (peer == account_data().conversations.end()) return;
    auto message = std::find_if(peer->messages.begin(), peer->messages.end(),
        [&](const auto& item) { return item.message_id == message_id; });
    if (message == peer->messages.end() || message->deleted) return;
    if (message->poll) {
        if (message->poll->revision > poll.revision) return;
        if (!poll.can_close) poll.can_close = message->poll->can_close;
        if (poll.shuffle_options && poll.option_order.empty()
            && message->poll->option_order.size() == poll.options.size())
            poll.option_order = message->poll->option_order;
        if (!poll.my_choices) {
            poll.my_choices = message->poll->my_choices;
            if (poll.correct_options.empty()) {
                poll.correct_options = message->poll->correct_options;
                poll.explanation = message->poll->explanation;
                poll.explanation_photo_id = message->poll->explanation_photo_id;
            }
        }
    }
    message->poll = std::move(poll);
}

void ChatStore::apply_poll_update(const backend::PollActionResult& update) {
    if (!update.ok || !update.poll || update.conversation_id.empty() || update.message_id.empty()) return;
    if (!update.created || update.sender_user_id.empty() || update.question.empty() || update.created_at_ms <= 0) {
        apply_poll_snapshot(update.conversation_id, update.message_id, *update.poll);
        return;
    }
    Message message;
    message.conversation_id = update.conversation_id;
    message.message_id = update.message_id;
    message.sender_user_id = update.sender_user_id;
    message.text = update.question;
    message.created_at_ms = update.created_at_ms;
    message.delivery_state = "sent";
    message.poll = update.poll;
    message.attachment_id = update.attachment_id;
    message.filename = update.filename;
    message.mime_type = update.mime_type;
    message.size_bytes = update.size_bytes;
    const bool unread = message.sender_user_id != account_data().current_user_id
        && (message.conversation_id != selected_conversation_id_ || !selected_read_active_);
    upsert_message(std::move(message), unread);
}

void ChatStore::apply_checklist_snapshot(const std::string& conversation_id, const std::string& message_id,
                                       backend::ChecklistSnapshot checklist) {
    auto peer = std::find_if(account_data().conversations.begin(), account_data().conversations.end(),
        [&](const auto& item) { return item.conversation_id == conversation_id; });
    if (peer == account_data().conversations.end()) return;
    auto message = std::find_if(peer->messages.begin(), peer->messages.end(),
        [&](const auto& item) { return item.message_id == message_id; });
    if (message == peer->messages.end() || message->deleted) return;
    if (!message->checklist || message->checklist->revision <= checklist.revision)
        message->checklist = std::move(checklist);
}

void ChatStore::apply_checklist_update(const std::string& conversation_id, const backend::MessageResult& update) {
    if (update.ok && update.checklist)
        apply_checklist_snapshot(conversation_id, update.message_id, *update.checklist);
}

bool ChatStore::cancel_photo_album_members(const std::string& conversation_id, const std::string& request_id,
        const std::vector<std::string>& local_message_ids) {
    auto peer = std::find_if(account_data().conversations.begin(), account_data().conversations.end(),
        [&](const auto& value) { return value.conversation_id == conversation_id; });
    if (peer == account_data().conversations.end()) {
        return false;
    }
    auto changed = *peer;
    const auto previous = account_data().deleted_message_ids.find(conversation_id);
    auto deleted = previous == account_data().deleted_message_ids.end()
        ? std::unordered_set<std::string>{} : previous->second;
    deleted.insert(local_message_ids.begin(), local_message_ids.end());
    account_data().deleted_message_ids.insert_or_assign(conversation_id, std::move(deleted));
    for (auto& message : changed.messages) {
        if (message.send_request_id == request_id) {
            message.deleted = true;
            preserve_message_deletion(message);
        }
    }
    *peer = std::move(changed);
    return true;
}

bool ChatStore::rollback_pending_photo_album_forward(const PendingPhotoAlbumForward& intent) {
    return cancel_pending_photo_album_forward(intent, false);
}

bool ChatStore::cancel_pending_photo_album_forward(const PendingPhotoAlbumForward& intent, bool remove_comment) {
    if (intent.parts.empty()) {
        return false;
    }
    const auto current = pending_photo_album_forward(intent.conversation_id, intent.parts.front().local_message_id);
    if (!current || *current != intent) {
        return false;
    }
    const bool unconfirmed = intent.comment && !photo_album_forward_ready(intent);
    std::vector<std::string> locals;
    for (const auto& part : intent.parts) {
        locals.push_back(part.local_message_id);
    }
    if (!cancel_photo_album_members(intent.conversation_id, intent.request_id, locals)) {
        return false;
    }
    if (remove_comment && unconfirmed) {
        const auto comment = pending_text_send(intent.conversation_id, intent.comment->local_message_id);
        if (comment && comment->request_id == intent.comment->request_id
                && unconfirmed_photo_album_forwards(*comment).empty() && unconfirmed_message_forwards(*comment).empty()
                && unconfirmed_attachment_sends(*comment).empty()) {
            apply_message_deleted(intent.conversation_id, comment->local_message_id);
        }
    }
    return true;
}

void ChatStore::apply_message_deleted(const std::string& conversation_id, const std::string& message_id) {
    if (message_id.empty()) {
        return;
    }
    auto peer = std::find_if(account_data().conversations.begin(), account_data().conversations.end(),
                            [&](const auto& item) { return item.conversation_id == conversation_id; });
    if (peer == account_data().conversations.end()) {
        return;
    }
    const auto* queued = find_message(account_data().conversations, conversation_id, message_id);
    if (const auto comment = pending_text_send(conversation_id, message_id)) {
        const auto dependents = unconfirmed_photo_album_forwards(*comment);
        const auto scalars = unconfirmed_message_forwards(*comment);
        const auto photos = unconfirmed_attachment_sends(*comment);
        if (!dependents.empty() || !scalars.empty() || !photos.empty()) {
            for (const auto& intent : scalars) {
                if (!cancel_pending_message_forward(intent, false)) {
                    return;
                }
            }
            for (const auto& intent : dependents) {
                if (!cancel_pending_photo_album_forward(intent, false)) {
                    return;
                }
            }
            for (const auto& photo : photos) {
                if (!cancel_photo_album_members(photo.conversation_id, photo.request_id, {photo.local_message_id})) {
                    return;
                }
            }
            // Reacquire the scalar after complete-group publication invalidated iterators.
            apply_message_deleted(conversation_id, message_id);
            return;
        }
    }
    if (const auto photo = pending_attachment_send(conversation_id, message_id); photo && photo->comment) {
        const auto comment = pending_attachment_comment(*photo);
        if (!cancel_photo_album_members(photo->conversation_id, photo->request_id, {photo->local_message_id})) {
            return;
        }
        if (comment && unconfirmed_attachment_sends(*comment).empty()
                && unconfirmed_photo_album_forwards(*comment).empty() && unconfirmed_message_forwards(*comment).empty()) {
            apply_message_deleted(conversation_id, comment->local_message_id);
        }
        return;
    }
    if (queued && queued->send_forward_source && !queued->send_album_size) {
        if (const auto intent = pending_message_forward(conversation_id, message_id)) {
            (void)cancel_pending_message_forward(*intent, true);
        }
        return;
    }
    if (queued && queued->send_album_size) {
        if (queued->send_forward_source) {
            if (const auto intent = pending_photo_album_forward(conversation_id, message_id)) {
                (void)cancel_pending_photo_album_forward(*intent, true);
            }
        } else if (const auto intent = pending_photo_album_send(conversation_id, message_id)) {
            std::vector<std::string> locals;
            for (const auto& part : intent->parts) {
                locals.push_back(part.local_message_id);
            }
            (void)cancel_photo_album_members(conversation_id, intent->request_id, locals);
        }
        return;
    }
    account_data().deleted_message_ids[conversation_id].insert(message_id);
    auto found = std::find_if(peer->messages.begin(), peer->messages.end(),
                             [&](const auto& message) { return message.message_id == message_id; });
    if (found != peer->messages.end()) {
        const auto request = found->send_request_id;
        found->deleted = true;
        preserve_message_deletion(*found);
        const auto local = account_data().local_drafts.find(conversation_id);
        if (!request.empty() && local != account_data().local_drafts.end()
                && local->second.submitted_request_id == request) {
            local->second.submitted_request_id.clear();
            local->second.submitted_preserves_draft = false;
        }
    }
}

void ChatStore::apply_conversation_flags(const std::string& conversation_id,
                                                bool pinned,
                                                bool archived,
                                                long long muted_until_ms) {
    auto& conversation = ensure_conversation(conversation_id);
    conversation.pinned = pinned;
    conversation.archived = archived;
    conversation.muted_until_ms = muted_until_ms;
}

void ChatStore::apply_group_member_tags(const std::string& conversation_id, const backend::GroupMemberTagSnapshot& tags) {
    const auto conversation = std::find_if(account_data().conversations.begin(), account_data().conversations.end(), [&](const auto& item) {
        return item.conversation_id == conversation_id;
    });
    if (conversation != account_data().conversations.end() && tags.revision >= conversation->group_member_tags.revision)
        conversation->group_member_tags = tags;
}

void ChatStore::apply_message_edited(const std::string& conversation_id,
                                            const std::string& message_id,
                                            const std::string& text,
                                            const backend::TextFormatting& formatting) {
    auto& conversation = ensure_conversation(conversation_id);
    auto it = std::find_if(conversation.messages.begin(), conversation.messages.end(), [&](const auto& m) {
        return m.message_id == message_id;
    });
    if (const auto comment = pending_text_send(conversation_id, message_id);
            comment && (!unconfirmed_photo_album_forwards(*comment).empty()
                || !unconfirmed_attachment_sends(*comment).empty())) {
        return;
    }
    if (it != conversation.messages.end() && !it->deleted && !it->send_album_size) {
        it->text = text;
        it->formatting = formatting;
        it->edited = true;
    }
}

void ChatStore::apply_read_marker(const std::string& conversation_id,
                                         const std::string& reader_user_id,
                                         const std::string& last_read_message_id) {
    if (reader_user_id.empty() || last_read_message_id.empty()) return;
    auto& conversation = ensure_conversation(conversation_id);
    auto it = std::find_if(conversation.read_markers.begin(), conversation.read_markers.end(),
                           [&](const auto& marker) { return marker.user_id == reader_user_id; });
    if (it == conversation.read_markers.end()) {
        conversation.read_markers.push_back(backend::ReadMarker {
            .user_id = reader_user_id,
            .last_read_message_id = last_read_message_id,
        });
    } else {
        it->last_read_message_id = last_read_message_id;
    }
}

void ChatStore::mark_conversation_read(const std::string& conversation_id,
                                              const std::string& message_id) {
    if (conversation_id.empty() || message_id.empty()) return;
    auto& conversation = ensure_conversation(conversation_id);
    conversation.unread_count = 0;
    apply_read_marker(conversation_id, account_data().current_user_id, message_id);
}

void ChatStore::apply_reaction_summary(const std::string& conversation_id,
                                              const std::string& message_id,
                                              const std::string& reaction_summary) {
    auto& conversation = ensure_conversation(conversation_id);
    auto it = std::find_if(conversation.messages.begin(), conversation.messages.end(), [&](const auto& m) {
        return m.message_id == message_id;
    });
    if (it != conversation.messages.end()) {
        it->reaction_summary = reaction_summary;
    }
}

void ChatStore::apply_pin_state(const std::string& conversation_id,
                                       const std::string& message_id,
                                       bool pinned) {
    auto& conversation = ensure_conversation(conversation_id);
    auto it = std::find_if(conversation.messages.begin(), conversation.messages.end(), [&](const auto& m) {
        return m.message_id == message_id;
    });
    if (it != conversation.messages.end()) {
        it->pinned = pinned;
    }
}

}  // namespace telegram_like::client::chat
