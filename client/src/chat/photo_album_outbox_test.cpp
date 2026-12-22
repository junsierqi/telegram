#include "chat/chat_store.h"
#include "transport/control_plane_client.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>

namespace {
namespace backend = telegram_like::client::backend;
namespace chat = telegram_like::client::chat;
constexpr auto peer = "conv_alice_bob";
constexpr auto scope = "owned-photo-album-outbox";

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

std::vector<backend::PhotoAlbumUploadPart> parts(std::string first = "one", std::string second = "two") {
    backend::TextFormatting bold;
    bold.spans.push_back({0, 5, "**"});
    return {{"first.png", std::move(first), "First", bold}, {"second.png", std::move(second), "Second", {}}};
}

backend::MessageSendOptions options() {
    backend::MessageSendOptions result;
    result.reply_to_message_id = "msg_1";
    result.silent = true;
    result.media_clear_draft = false;
    return result;
}

std::string snapshot(const chat::ChatStore& store) {
    std::ostringstream output;
    require(store.save_to_stream(output), "Portable snapshot failed");
    return output.str();
}

bool formatting_matches(const backend::TextFormatting& first, const backend::TextFormatting& second) {
    return first.spans.size() == second.spans.size() && first.blocks.size() == second.blocks.size()
        && std::equal(first.spans.begin(), first.spans.end(), second.spans.begin(), [](const auto& left, const auto& right) {
            return left.offset == right.offset && left.length == right.length && left.tags == right.tags;
        })
        && std::equal(first.blocks.begin(), first.blocks.end(), second.blocks.begin(), [](const auto& left, const auto& right) {
            return left.position == right.position && left.length == right.length
                && left.tag == right.tag && left.quote_id == right.quote_id;
        });
}

std::size_t count(const chat::ChatStore& store, const std::string& identifier) {
    std::size_t result = 0;
    for (const auto& conversation : store.conversation_view()) {
        result += std::count_if(conversation.messages.begin(), conversation.messages.end(),
            [&](const auto& message) { return message.message_id == identifier; });
    }
    return result;
}

backend::PhotoAlbumSendResult acknowledgement(const chat::PendingPhotoAlbumSend& intent) {
    backend::PhotoAlbumSendResult result;
    result.ok = true;
    result.conversation_id = intent.conversation_id;
    result.request_id = intent.request_id;
    for (std::size_t index = 0; index < intent.parts.size(); ++index) {
        const auto& part = intent.parts[index];
        backend::MessageResult message;
        message.ok = true;
        message.conversation_id = intent.conversation_id;
        message.sender_user_id = intent.sender_user_id;
        message.message_id = "msg_album_" + std::to_string(index);
        message.attachment_id = "att_album_" + std::to_string(index);
        message.filename = part.filename;
        message.mime_type = part.mime_type;
        message.document_media = part.document_media;
        message.size_bytes = part.size_bytes;
        message.text = part.text;
        message.formatting = part.formatting;
        message.created_at_ms = 10000;
        message.silent = intent.options.silent;
        message.reply_to_message_id = intent.options.reply_to_message_id;
        message.grouped_id = "media_group_" + std::string(32, 'a');
        result.message_ids.push_back(message.message_id);
        result.messages.push_back(std::move(message));
    }
    return result;
}

void media_album_checks() {
    namespace media = telegram_like::client::media;
    auto input = parts();
    input[1].filename = "second.mp4";
    input[1].mime_type = "video/mp4";
    input[1].document_media = media::DocumentMedia{media::DocumentMediaKind::Regular, 128, 72, 1000};
    auto store = owned_store();
    const auto before = snapshot(store);
    require(!store.add_pending_photo_album_send(peer, input, options()), "Photo entry accepted video");
    auto scheduled = options();
    scheduled.scheduled_at_ms = -1;
    require(!store.add_pending_media_album_send(peer, input, scheduled), "Media entry accepted invalid schedule");
    auto invalid = input;
    invalid[1].document_media->duration_ms = 0;
    require(!store.add_pending_media_album_send(peer, invalid, options()), "Media entry accepted missing duration");
    invalid[1].document_media = media::DocumentMedia{media::DocumentMediaKind::Animation, 128, 72, 1000};
    require(!store.add_pending_media_album_send(peer, invalid, options()), "Media entry accepted animation");
    require(!store.add_pending_media_album_send(peer, parts(), options()), "Media entry accepted photo-only batch");
    require(snapshot(store) == before, "Rejected media admission changed state");
    const auto intent = store.add_pending_media_album_send(peer, input, options());
    require(intent.has_value(), "Mixed media admission failed");
    auto restored = owned_store();
    std::istringstream saved(snapshot(store));
    require(restored.load_from_stream(saved), "Mixed media cache failed to restore");
    const auto original = restored.pending_photo_album_send(peer, intent->parts.front().local_message_id);
    require(original && original->parts[1].document_media == input[1].document_media
        && original->parts[1].mime_type == "video/mp4", "Mixed media cache lost typed original");
    auto changed = *intent;
    changed.parts[1].document_media->duration_ms += 1;
    require(!restored.fail_pending_photo_album_send(changed, "offline"), "Changed metadata matched original");
    require(restored.fail_pending_photo_album_send(*intent, "offline"), "Mixed media failure was not retained");
    require(restored.retry_pending_photo_album_send(peer, intent->parts.front().local_message_id).has_value(),
        "Mixed media retry failed");
    auto receipt = acknowledgement(*intent);
    receipt.messages[1].document_media->duration_ms += 1;
    require(!restored.resolve_pending_photo_album_send(*intent, receipt), "Changed receipt metadata accepted");
    receipt = acknowledgement(*intent);
    require(restored.resolve_pending_photo_album_send(*intent, receipt), "Mixed media receipt failed");
    std::istringstream canonical(snapshot(restored));
    auto reopened = owned_store();
    require(reopened.load_from_stream(canonical), "Canonical mixed media cache failed");
    std::cout << "[ok] mixed media admission, original metadata, cache, retry and bound receipt\n";
}

void scheduled_checks(bool media_album = false, bool videos_only = false) {
    constexpr long long due = 4102444800000LL;
    auto original_options = options();
    original_options.scheduled_at_ms = due;
    auto members = parts();
    if (media_album) {
        namespace media = telegram_like::client::media;
        for (std::size_t index = 0; index < members.size(); ++index) {
            if (videos_only || index == 1) {
                members[index].filename = std::to_string(index) + ".mp4";
                members[index].mime_type = "video/mp4";
                members[index].document_media = media::DocumentMedia{media::DocumentMediaKind::Regular, 128, 72, 1000};
            }
        }
    }
    const auto admit = [&](chat::ChatStore& store) {
        return media_album ? store.add_pending_media_album_send(peer, members, original_options)
            : store.add_pending_photo_album_send(peer, members, original_options);
    };
    for (const bool elapsed : {false, true}) {
        auto store = owned_store();
        const auto intent = admit(store);
        require(intent.has_value(), "Valid scheduled album refused");
        const auto local = intent->parts.front().local_message_id;
        const auto saved = snapshot(store);
        chat::ChatStore restored;
        std::istringstream input(saved);
        require(restored.load_from_stream(input), "Scheduled original cache failed to restore");
        restored.set_account_scope(scope);
        const auto recovered = restored.pending_photo_album_send(peer, local);
        require(recovered && recovered->options.scheduled_at_ms == due
            && recovered->request_id == intent->request_id, "Original album date/key changed");
        for (std::size_t index = 0; index < members.size(); ++index) {
            require(recovered->parts[index].mime_type == members[index].mime_type
                && recovered->parts[index].document_media == members[index].document_media,
                "Scheduled original cache changed typed media");
        }
        if (media_album) {
            auto changed = *recovered;
            changed.options.scheduled_at_ms += 1;
            require(!restored.fail_pending_photo_album_send(changed, "offline"),
                "Changed scheduled original matched pending identity");
            require(restored.fail_pending_photo_album_send(*recovered, "offline"),
                "Scheduled media failure was not retained");
            const auto retried = restored.retry_pending_photo_album_send(peer, local);
            require(retried && retried->request_id == intent->request_id
                && retried->options.scheduled_at_ms == due, "Scheduled media Retry changed original intent");
        }
        const auto recovered_snapshot = snapshot(restored);
        auto ack = acknowledgement(*intent);
        for (auto& message : ack.messages) {
            message.scheduled = !elapsed;
            message.scheduled_at_ms = elapsed ? 0 : due;
            message.created_at_ms = elapsed ? due + 1 : due;
        }
        for (int corruption = 0; corruption < (media_album ? 6 : 5); ++corruption) {
            auto invalid = ack;
            auto& message = invalid.messages.front();
            if (corruption == 0) {
                message.created_at_ms = due - 1;
            } else if (corruption == 1) {
                message.scheduled = !message.scheduled;
            } else if (corruption == 2) {
                message.scheduled = elapsed;
                message.scheduled_at_ms = elapsed ? due : 0;
                message.created_at_ms = due;
            } else if (corruption == 3) {
                message.schedule_repeat_period = 86400;
            } else if (corruption == 4) {
                message.scheduled_at_ms = -1;
            } else {
                invalid.messages.back().document_media->duration_ms += 1;
            }
            require(!restored.resolve_pending_photo_album_send(*recovered, invalid)
                && snapshot(restored) == recovered_snapshot, "Malformed scheduled receipt changed original cache");
        }
        require(restored.resolve_pending_photo_album_send(*recovered, ack),
                "Valid queued or elapsed-upload receipt refused");
        require(!restored.pending_photo_album_send(peer, local), "Settled scheduled intent retained");
        require(count(restored, ack.message_ids.front()) == 1, "Canonical album duplicated");
    }
    if (media_album) {
        for (int variant = 0; variant != 3; ++variant) {
            auto store = owned_store();
            const auto intent = admit(store);
            require(intent.has_value(), "Current scheduled media admission failed");
            auto current = acknowledgement(*intent);
            current.replayed = true;
            current.messages.front().scheduled = true;
            current.messages.front().scheduled_at_ms = due + 60000;
            current.messages.front().created_at_ms = due + 60000;
            current.messages.back().created_at_ms = due + 1;
            if (variant == 1) {
                current.messages.erase(current.messages.begin());
            } else if (variant == 2) {
                current.messages.clear();
            }
            require(store.resolve_pending_photo_album_send(*intent, current),
                "Current rescheduled/delivered/sparse scheduled media receipt refused");
            require(count(store, current.message_ids.front()) == (variant == 0 ? 1 : 0)
                && count(store, current.message_ids.back()) == (variant == 2 ? 0 : 1),
                "Current scheduled media receipt duplicated or resurrected a member");
        }
    }
    std::cout << "[ok] scheduled original album cache and strict temporal receipt fixtures"
        << (media_album ? (videos_only ? " all-video" : " mixed-media") : " photo") << '\n';
}

void media_split_checks() {
    namespace media = telegram_like::client::media;
    for (const int total : {11, 12, 20}) {
        for (const int shape : {0, 1, 2, 3}) {
            for (const bool scheduled : {false, true}) {
                auto store = owned_store();
                auto original_options = options();
                original_options.scheduled_at_ms = scheduled ? 4102444800000LL : 0;
                std::vector<chat::PendingPhotoAlbumSend> albums;
                std::optional<chat::PendingAttachmentSend> singleton;
                for (int offset = 0; offset < total; offset += 10) {
                    std::vector<backend::PhotoAlbumUploadPart> group;
                    for (int index = offset; index < (std::min)(offset + 10, total); ++index) {
                        auto part = parts().front();
                        const bool video = shape == 0 ? index >= 10 : shape == 1 ? index < 10
                            : shape == 2 ? true : index % 2 == 0;
                        part.filename = std::to_string(index) + (video ? ".mp4" : ".png");
                        part.content = "Explicit opaque Core fixture " + std::to_string(index);
                        if (video) {
                            part.mime_type = "video/mp4";
                            part.document_media = media::DocumentMedia{media::DocumentMediaKind::Regular, 128, 72, 1000};
                        }
                        group.push_back(std::move(part));
                    }
                    if (group.size() == 1) {
                        const auto& part = group.front();
                        const auto local = store.add_pending_attachment_send(peer, part.text, part.filename,
                            part.mime_type, static_cast<long long>(part.content.size()), original_options,
                            part.formatting, part.document_media);
                        singleton = store.pending_attachment_send(peer, local);
                        require(singleton && singleton->mime_type == part.mime_type
                            && singleton->document_media == part.document_media,
                            "Media split scalar tail lost original type/attributes");
                    } else {
                        const bool video = std::any_of(group.begin(), group.end(), [](const auto& part) {
                            return media::is_regular_album_video(part.document_media, part.mime_type);
                        });
                        const auto intent = video ? store.add_pending_media_album_send(peer, group, original_options)
                            : store.add_pending_photo_album_send(peer, group, original_options);
                        require(intent.has_value(), "Typed media split group admission failed");
                        albums.push_back(*intent);
                    }
                }
                require(albums.size() + (singleton ? 1 : 0) == 2, "Media split changed operation count");
                auto restored = owned_store();
                std::istringstream input(snapshot(store));
                require(restored.load_from_stream(input), "Media split cache restore failed");
                for (std::size_t operation = 0; operation < albums.size(); ++operation) {
                    const auto& original = albums[operation];
                    const auto local = original.parts.front().local_message_id;
                    const auto intent = restored.pending_photo_album_send(peer, local);
                    require(intent && intent->request_id == original.request_id && intent->options == original_options
                        && intent->parts.size() == original.parts.size(), "Media split original metadata changed on restore");
                    for (std::size_t index = 0; index < original.parts.size(); ++index) {
                        const auto& part = intent->parts[index];
                        const auto& expected = original.parts[index];
                        require(part.local_message_id == expected.local_message_id && part.body_key == expected.body_key
                            && part.filename == expected.filename && part.mime_type == expected.mime_type
                            && part.document_media == expected.document_media && part.size_bytes == expected.size_bytes
                            && part.text == expected.text && formatting_matches(part.formatting, expected.formatting),
                            "Media split restored member changed original fields");
                    }
                    require(restored.fail_pending_photo_album_send(original, "Owned committed ACK loss"),
                        "Media split original failure was not retained");
                    const auto retry = restored.retry_pending_photo_album_send(peer, local);
                    require(retry && retry->request_id == original.request_id && retry->options == original_options,
                        "Media split original Retry changed key/options");
                    auto receipt = acknowledgement(original);
                    for (auto& row : receipt.messages) {
                        row.message_id += "_operation_" + std::to_string(operation);
                        row.attachment_id += "_operation_" + std::to_string(operation);
                        row.grouped_id = "media_group_" + std::string(32, static_cast<char>('a' + operation));
                        row.scheduled = scheduled;
                        row.scheduled_at_ms = original_options.scheduled_at_ms;
                        row.created_at_ms = scheduled ? original_options.scheduled_at_ms : row.created_at_ms;
                    }
                    for (std::size_t index = 0; index < receipt.messages.size(); ++index) {
                        receipt.message_ids[index] = receipt.messages[index].message_id;
                    }
                    require(restored.resolve_pending_photo_album_send(original, receipt),
                        "Media split original receipt failed to settle");
                }
                if (singleton) {
                    const auto retained = restored.pending_attachment_send(peer, singleton->local_message_id);
                    require(retained && retained->request_id == singleton->request_id
                        && retained->mime_type == singleton->mime_type
                        && retained->document_media == singleton->document_media
                        && retained->options == original_options,
                        "Other group completion changed scalar tail original");
                    restored.fail_pending_message(peer, singleton->local_message_id, "Owned scalar failure");
                    const auto retry = restored.retry_pending_attachment_send(peer, singleton->local_message_id);
                    require(retry && retry->request_id == singleton->request_id
                        && retry->document_media == singleton->document_media, "Scalar tail Retry lost video metadata");
                }
            }
        }
    }
    std::cout << "[ok] 24typed11/12/20media composition/cache/failure/retry/partial-settlement fixtures\n";
}

void scheduled_split_checks() {
    constexpr long long due = 4102444800000LL;
    for (const int total_count : {11, 12, 20}) {
        auto store = owned_store();
        auto original_options = options();
        original_options.scheduled_at_ms = due;
        const auto samples = parts();
        std::vector<chat::PendingPhotoAlbumSend> albums;
        std::optional<chat::PendingAttachmentSend> singleton;
        std::vector<std::string> locals;
        for (int offset = 0; offset < total_count; offset += 10) {
            const int size = (std::min)(10, total_count - offset);
            if (size == 1) {
                const auto& photo = samples.front();
                const auto local = store.add_pending_attachment_send(peer, photo.text, photo.filename,
                    "image/png", static_cast<long long>(photo.content.size()), original_options, photo.formatting);
                singleton = store.pending_attachment_send(peer, local);
                require(singleton.has_value(), "Scheduled singleton tail admission failed");
                locals.push_back(local);
            } else {
                std::vector<backend::PhotoAlbumUploadPart> group;
                for (int index = 0; index < size; ++index) {
                    group.push_back(samples[index % 2]);
                }
                const auto intent = store.add_pending_photo_album_send(peer, group, original_options);
                require(intent.has_value(), "Scheduled source-sized group admission failed");
                albums.push_back(*intent);
                for (const auto& part : intent->parts) {
                    locals.push_back(part.local_message_id);
                }
            }
        }
        require(albums.size() + (singleton ? 1 : 0) == 2
            && locals.size() == static_cast<std::size_t>(total_count),
                "Prepared scheduled composition did not use two original operations");
        require(albums.front().request_id != (singleton ? singleton->request_id : albums.back().request_id),
                "Scheduled split reused one key across operations");
        auto restored = owned_store();
        std::istringstream input(snapshot(store));
        require(restored.load_from_stream(input), "Scheduled split metadata failed to restore");
        backend::ScheduledMessagesResult queue;
        queue.ok = true;
        queue.conversation_id = peer;
        restored.apply_scheduled_snapshot(queue);
        backend::SyncResult sync;
        sync.ok = true;
        sync.full_snapshot = true;
        backend::SyncedConversation conversation;
        conversation.conversation_id = peer;
        sync.conversations.push_back(std::move(conversation));
        restored.apply_sync(sync);
        for (const auto& original : albums) {
            const auto local = original.parts.front().local_message_id;
            const auto retained = restored.pending_photo_album_send(peer, local);
            require(retained && retained->request_id == original.request_id && retained->options == original_options,
                    "Scheduled group date/key/options changed across cache/queue/full sync");
            require(restored.fail_pending_photo_album_send(*retained, "Owned split failure"),
                    "Scheduled split failure could not retain original group");
            const auto retry = restored.retry_pending_photo_album_send(peer, local);
            require(retry && retry->request_id == original.request_id && retry->options == original_options,
                    "Scheduled split group Retry reset original options or key");
        }
        if (singleton) {
            const auto retained = restored.pending_attachment_send(peer, singleton->local_message_id);
            require(retained && retained->request_id == singleton->request_id && retained->options == original_options,
                    "Scheduled singleton tail lost original date/key across queue/full sync");
            restored.fail_pending_message(peer, singleton->local_message_id, "Owned singleton split failure");
            const auto retry = restored.retry_pending_attachment_send(peer, singleton->local_message_id);
            require(retry && retry->request_id == singleton->request_id && retry->options == original_options,
                    "Scheduled singleton tail Retry changed original operation");
        }
        for (const auto& local : locals) {
            require(count(restored, local) == 1, "Scheduled split lost or duplicated original member");
        }
    }
    std::cout << "[ok] scheduled11/12/20photo original operation cache/queue/full-sync/retry fixtures\n";
}

void state_checks() {
    auto store = owned_store();
    const auto draft_revision = store.stage_local_draft({peer, "Keep composer", "", 0, {}});
    auto input = parts();
    const auto before = snapshot(store);
    auto invalid = input;
    invalid.pop_back();
    require(!store.add_pending_photo_album_send(peer, invalid), "Single album member admitted");
    invalid = input;
    invalid[1].content.clear();
    require(!store.add_pending_photo_album_send(peer, invalid), "Empty member admitted");
    invalid = input;
    invalid[1].filename = "../outside.png";
    require(!store.add_pending_photo_album_send(peer, invalid), "Escaping filename admitted");
    auto scheduled = options();
    scheduled.scheduled_at_ms = -1;
    require(!store.add_pending_photo_album_send(peer, input, scheduled) && snapshot(store) == before,
            "Invalid admission partially changed model");
    const auto intent = store.add_pending_photo_album_send(peer, input, options());
    require(intent && chat::valid_pending_photo_album_send(*intent), "Original album absent");
    const auto local = intent->parts[0].local_message_id;
    require(intent->parts.size() == 2 && intent->parts[0].body_key != intent->request_id
        && intent->parts[0].body_key != intent->parts[1].body_key, "Member body keys are not distinct");
    require(!store.pending_attachment_send(peer, local) && !store.pending_text_send(peer, local)
        && !store.retry_pending_attachment_send(peer, local), "Album exposed as scalar retry");
    const auto original = snapshot(store);
    store.apply_message_edited(peer, local, "Must not replace original caption");
    auto scalar = acknowledgement(*intent).messages.front();
    scalar.message_id = local;
    store.apply_sent_message(peer, scalar);
    require(snapshot(store) == original, "Canonical/scalar input overwrote original pending part");
    require(store.fail_pending_photo_album_send(*intent, "Owned offline failure"), "Whole failure refused");
    auto alias = store.fork_view();
    require(alias.retry_pending_photo_album_send(peer, intent->parts[1].local_message_id).has_value()
        && !store.retry_pending_photo_album_send(peer, local), "Double/shared-view retry admitted");
    require(store.local_draft(peer)->revision == draft_revision && store.local_draft(peer)->draft.text == "Keep composer",
            "Album consumed composer draft");
    auto restored = owned_store();
    std::istringstream cache(snapshot(store));
    require(restored.load_from_stream(cache), "Pending group cache restore failed");
    const auto recovered = restored.retry_pending_photo_album_send(peer, local);
    require(recovered && recovered->request_id == intent->request_id
        && recovered->parts[0].body_key == intent->parts[0].body_key
        && recovered->parts[0].text == "First" && !recovered->parts[0].formatting.empty(), "Restore changed original intent");
    auto ack = acknowledgement(*intent);
    const std::vector<std::function<void(backend::PhotoAlbumSendResult&)>> corruptions{
        [](auto& value) { value.request_id = "foreign-operation"; },
        [](auto& value) { value.conversation_id = "foreign-peer"; },
        [](auto& value) { value.message_ids.pop_back(); },
        [](auto& value) { value.message_ids[1] = value.message_ids[0]; },
        [](auto& value) { value.message_ids[0] = value.messages[0].message_id = "local_foreign"; },
        [](auto& value) { value.messages.pop_back(); },
        [](auto& value) { std::reverse(value.messages.begin(), value.messages.end()); },
        [](auto& value) { value.messages[0].sender_user_id = "u_bob"; },
        [](auto& value) { ++value.messages[0].size_bytes; },
        [](auto& value) { value.messages[0].text = "Mutated caption"; },
        [](auto& value) { value.messages[0].grouped_id.clear(); },
        [](auto& value) { value.messages[0].forwarded_from_name = "Anonymous forward"; },
    };
    const auto retained = snapshot(restored);
    for (const auto& corrupt : corruptions) {
        auto invalid_ack = ack;
        corrupt(invalid_ack);
        require(!restored.resolve_pending_photo_album_send(*intent, invalid_ack) && snapshot(restored) == retained,
                "Malformed receipt partially published model");
    }
    auto foreign = *intent;
    foreign.account_scope = "foreign-scope";
    require(!restored.resolve_pending_photo_album_send(foreign, ack) && snapshot(restored) == retained,
            "Foreign-scope completion applied");
    foreign = *intent;
    foreign.parts[0].text = "Changed original";
    require(!restored.resolve_pending_photo_album_send(foreign, ack), "Replaced intent completion applied");
    restored.apply_sent_message(peer, ack.messages[0]);
    restored.apply_message_edited(peer, ack.messages[0].message_id, "Newer canonical edit");
    backend::MessageResult newer;
    newer.ok = true;
    newer.conversation_id = peer;
    newer.sender_user_id = "u_alice";
    newer.message_id = "msg_newer";
    newer.text = "Newer message";
    newer.created_at_ms = 20000;
    restored.apply_sent_message(peer, newer);
    require(restored.resolve_pending_photo_album_send(*intent, ack), "Whole receipt refused");
    require(!restored.pending_photo_album_send(peer, local) && count(restored, local) == 0
        && count(restored, ack.message_ids[0]) == 1 && restored.last_message_id(peer) == newer.message_id,
        "Settlement duplicated a row or replaced newer last-message fact");
    for (const auto& message : restored.conversation_view().front().messages) {
        if (message.message_id == ack.message_ids[0]) {
            require(message.text == "Newer canonical edit" && message.edited, "Receipt overwrote current canonical edit");
        }
    }
    const auto& rows = restored.conversation_view().front().messages;
    const auto first_row = std::find_if(rows.begin(), rows.end(),
        [&](const auto& message) { return message.message_id == ack.message_ids[0]; });
    require(first_row != rows.end() && std::next(first_row) != rows.end()
        && std::next(first_row)->message_id == ack.message_ids[1], "Canonical album order changed after early sync");
    const auto settled = snapshot(restored);
    require(!restored.resolve_pending_photo_album_send(*intent, ack) && snapshot(restored) == settled,
            "Late receipt recreated pending state");
    auto cancelled = owned_store();
    const auto cancelled_intent = cancelled.add_pending_photo_album_send(peer, input, options());
    cancelled.apply_message_deleted(peer, cancelled_intent->parts[1].local_message_id);
    require(!cancelled.pending_photo_album_send(peer, cancelled_intent->parts[0].local_message_id)
        && !cancelled.resolve_pending_photo_album_send(*cancelled_intent, acknowledgement(*cancelled_intent)),
        "Member cancellation retained or resurrected a partial album");
    auto deleted = owned_store();
    const auto deleted_intent = deleted.add_pending_photo_album_send(peer, input, options());
    const auto deleted_ack = acknowledgement(*deleted_intent);
    deleted.apply_message_deleted(peer, deleted_ack.message_ids[0]);
    require(deleted.resolve_pending_photo_album_send(*deleted_intent, deleted_ack)
        && count(deleted, deleted_ack.message_ids[0]) == 0, "Known deletion resurrected from receipt");
    auto cleared = owned_store();
    const auto cleared_intent = cleared.add_pending_photo_album_send(peer, input, options());
    auto empty_ack = acknowledgement(*cleared_intent);
    empty_ack.replayed = true;
    empty_ack.messages.clear();
    require(cleared.resolve_pending_photo_album_send(*cleared_intent, empty_ack)
        && cleared.conversation_view().front().messages.empty(), "Deleted replay retained placeholders");
    auto synced = owned_store();
    const auto sync_intent = synced.add_pending_photo_album_send(peer, input, options());
    backend::SyncResult sync;
    sync.ok = true;
    sync.full_snapshot = true;
    backend::SyncedConversation conversation;
    conversation.conversation_id = peer;
    sync.conversations.push_back(std::move(conversation));
    synced.apply_sync(sync);
    require(synced.pending_photo_album_send(peer, sync_intent->parts[0].local_message_id).has_value(),
            "Full snapshot lost complete pending group");
    auto ten = owned_store();
    while (input.size() < 10) {
        input.push_back(input[input.size() % 2]);
    }
    require(ten.add_pending_photo_album_send(peer, input, options())->parts.size() == 10, "Ten-part group refused");
    input.push_back(input.front());
    const auto ten_before = snapshot(ten);
    require(!ten.add_pending_photo_album_send(peer, input, options()) && snapshot(ten) == ten_before,
            "Oversize group changed model");
    std::cout << "[ok] portable group admission/immutable metadata/whole lifecycle/aliases/drafts/typed negatives/late/current facts/sync\n";
}

std::string read_file(const char* path) {
    std::ifstream input(path, std::ios::binary);
    return {(std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>()};
}

void emit_fixtures(const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    auto pending = owned_store();
    (void)pending.stage_local_draft({peer, "Keep composer", "", 0, {}});
    const auto intent = pending.add_pending_photo_album_send(peer, parts(), options());
    require(intent && pending.save_to_file((directory / "pending.json").string()), "Pending fixture save failed");
    require(pending.resolve_pending_photo_album_send(*intent, acknowledgement(*intent))
        && pending.save_to_file((directory / "canonical.json").string()), "Canonical fixture save failed");
    auto scalar = owned_store();
    require(!scalar.add_pending_attachment_send(peer, "Scalar", "scalar.bin", "application/octet-stream", 7).empty()
        && scalar.save_to_file((directory / "scalar.json").string()), "Scalar fixture save failed");
}

void sdk_checks(int port, const std::string& mode, const char* first_path, const char* second_path, const char* cache_path) {
    telegram_like::client::transport::ControlPlaneClient client;
    require(client.connect("127.0.0.1", static_cast<unsigned short>(port))
        && client.login("alice", "alice_pw", "photo-album-core-outbox").ok, "Owner login failed");
    auto input = parts(read_file(first_path), read_file(second_path));
    auto store = owned_store();
    std::optional<chat::PendingPhotoAlbumSend> intent;
    const bool resume = mode == "resume" || mode == "scheduled-resume";
    if (resume) {
        require(store.load_from_file(cache_path), "Original metadata reopen failed");
        for (const auto& conversation : store.conversation_view()) {
            for (const auto& message : conversation.messages) {
                if (message.send_album_size) {
                    intent = store.retry_pending_photo_album_send(peer, message.message_id);
                    break;
                }
            }
            if (intent) {
                break;
            }
        }
    } else {
        store.apply_sync(client.conversation_sync());
        (void)store.stage_local_draft({peer, "Keep composer", "", 0, {}});
        if (mode == "ten") {
            while (input.size() < 10) {
                input.push_back(input[input.size() % 2]);
            }
        }
        auto original_options = options();
        if (mode.starts_with("scheduled-")) {
            original_options.scheduled_at_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count() + 120000;
        }
        intent = store.add_pending_photo_album_send(peer, input, original_options);
        require(intent && store.save_to_file(cache_path), "Original metadata admission save failed");
    }
    require(intent.has_value(), "Original pending intent absent");
    std::vector<backend::PhotoAlbumUploadPart> original;
    for (std::size_t index = 0; index < intent->parts.size(); ++index) {
        const auto& part = intent->parts[index];
        const auto& body = input[index % 2].content;
        require(static_cast<long long>(body.size()) == part.size_bytes, "Explicit test PNG changed size");
        original.push_back({part.filename, body, part.text, part.formatting});
    }
    const auto result = client.send_photo_album_once(peer, original, intent->request_id, intent->options, {}, 31);
    require(result.ok && result.replayed == resume, "Actual Core/SDK send or replay failed");
    if (mode == "stage" || mode == "scheduled-stage") {
        std::cout << "[ok] committed service batch, portable metadata intentionally left pending for process recovery\n";
        return;
    }
    // A real sync may install canonical facts before the queued completion.
    store.apply_sync(client.conversation_sync());
    require(store.resolve_pending_photo_album_send(*intent, result), "Actual whole settlement failed");
    for (const auto& id : result.message_ids) {
        require(count(store, id) == 1, "Actual canonical ID duplicated or absent");
    }
    require(!store.pending_photo_album_send(peer, intent->parts[0].local_message_id)
        && store.local_draft(peer)->draft.text == "Keep composer" && store.save_to_file(cache_path),
        "Settlement retained pending rows or lost composer");
    auto reopened = owned_store();
    require(reopened.load_from_file(cache_path), "Settled metadata reopen failed");
    for (const auto& id : result.message_ids) {
        require(count(reopened, id) == 1, "Settled cache changed canonical identity");
    }
    std::cout << "[ok] actual portable Core/SDK " << mode << " metadata/cache/full receipt/current sync\n";
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) {
            state_checks();
            media_album_checks();
            scheduled_checks();
            scheduled_checks(true);
            scheduled_checks(true, true);
            scheduled_split_checks();
            media_split_checks();
        } else if (argc == 3 && std::string(argv[1]) == "emit") {
            emit_fixtures(argv[2]);
        } else if (argc == 4 && std::string(argv[1]) == "decode") {
            auto store = owned_store();
            (void)store.add_pending_text_send(peer, "Existing protected state");
            const auto before = snapshot(store);
            const bool accepted = store.load_from_file(argv[2]);
            const bool expected = std::string(argv[3]) == "accept";
            require(accepted == expected, "Unexpected portable cache acceptance");
            require(accepted || snapshot(store) == before, "Rejected cache partially changed published model");
        } else if (argc == 7 && std::string(argv[1]) == "sdk") {
            const auto port = std::stoi(argv[2]);
            require(port > 0 && port <= 65535, "Invalid owned port");
            sdk_checks(port, argv[3], argv[4], argv[5], argv[6]);
        } else {
            throw std::runtime_error("Unknown owned outbox test arguments");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "photo album outbox: " << error.what() << '\n';
        return 1;
    }
}
