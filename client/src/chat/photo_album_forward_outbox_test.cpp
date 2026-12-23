#include "accounts/account_session.h"
#include "transport/control_plane_client.h"

#include <algorithm>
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
namespace accounts = telegram_like::client::accounts;
namespace transport = telegram_like::client::transport;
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

std::vector<std::string> source_ids(std::size_t count = 2) {
    std::vector<std::string> result;
    for (std::size_t index = 0; index != count; ++index) {
        result.push_back("msg_source_" + std::to_string(index));
    }
    return result;
}

chat::ChatStore source_store(std::size_t count = 2,
        const std::function<void(backend::MessageResult&)>& mutate = {}) {
    auto result = owned_store();
    for (const auto& id : source_ids(count)) {
        backend::MessageResult message;
        message.ok = true;
        message.message_id = id;
        message.conversation_id = source;
        message.sender_user_id = "u_bob";
        message.text = "Source caption";
        message.created_at_ms = 1000;
        message.attachment_id = "fixture-attachment";
        message.filename = "photo.png";
        message.mime_type = "image/png";
        message.size_bytes = 3;
        message.grouped_id = "media_group_" + std::string(32, 'a');
        if (mutate) {
            mutate(message);
        }
        result.apply_sent_message(source, message);
    }
    return result;
}

chat::PhotoAlbumForwardSourceSnapshot independent_source(std::size_t count = 2) {
    const auto original = source_store(count);
    return {scope, "u_alice", source, original.conversation_view().front().messages};
}

std::string snapshot(const chat::ChatStore& store) {
    std::ostringstream stream;
    require(store.save_to_stream(stream), "Portable forward snapshot failed");
    return stream.str();
}

const chat::Message* row(const chat::ChatStore& store, const std::string& peer, const std::string& id) {
    for (const auto& conversation : store.conversation_view()) {
        if (conversation.conversation_id == peer) {
            const auto found = std::find_if(conversation.messages.begin(), conversation.messages.end(),
                [&](const auto& message) { return message.message_id == id; });
            return found == conversation.messages.end() ? nullptr : &*found;
        }
    }
    return nullptr;
}

backend::PhotoAlbumForwardResult acknowledgement(const chat::PendingPhotoAlbumForward& intent) {
    backend::PhotoAlbumForwardResult result;
    result.ok = true;
    result.source_conversation_id = intent.source_conversation_id;
    result.conversation_id = intent.conversation_id;
    result.request_id = intent.request_id;
    result.drop_author = intent.options.drop_author;
    result.drop_media_captions = intent.options.drop_media_captions;
    result.silent = intent.options.silent;
    for (std::size_t index = 0; index != intent.parts.size(); ++index) {
        const auto& part = intent.parts[index];
        result.source_message_ids.push_back(part.source_message_id);
        backend::MessageResult message;
        message.ok = true;
        message.silent = intent.options.silent;
        message.message_id = "msg_forwarded_" + std::to_string(index);
        message.conversation_id = intent.conversation_id;
        message.sender_user_id = intent.sender_user_id;
        message.text = intent.options.drop_media_captions ? "" : "Source caption";
        message.attachment_id = "fixture-attachment";
        message.filename = "photo.png";
        message.mime_type = "image/png";
        message.size_bytes = 3;
        message.created_at_ms = 2000;
        if (intent.options.scheduled_at_ms) {
            message.scheduled = true;
            message.scheduled_at_ms = intent.options.scheduled_at_ms;
            message.created_at_ms = intent.options.scheduled_at_ms;
        }
        message.grouped_id = "media_group_" + std::string(32, 'b');
        if (!intent.options.drop_author) {
            message.forwarded_from_conversation_id = intent.source_conversation_id;
            message.forwarded_from_message_id = part.source_message_id;
            message.forwarded_from_sender_user_id = "u_bob";
        }
        result.message_ids.push_back(message.message_id);
        result.messages.push_back(std::move(message));
    }
    return result;
}

void verify_media_state() {
    namespace media = telegram_like::client::media;
    for (const auto count : {2U, 10U}) {
        for (const bool videos_only : {false, true}) {
            for (const bool silent : {false, true}) {
                auto store = owned_store();
                auto captured = independent_source(count);
                for (std::size_t index = 0; index != captured.messages.size(); ++index) {
                    if (videos_only || index % 2 == 1) {
                        auto& message = captured.messages[index];
                        message.mime_type = "video/mp4";
                        message.filename = "video.mp4";
                        message.document_media = media::DocumentMedia{media::DocumentMediaKind::Regular, 128, 72, 1000};
                    }
                }
                const auto unchanged = snapshot(store);
                require(!store.add_pending_photo_album_forward(captured, target)
                    && snapshot(store) == unchanged, "Photo API accepted a media group");
                backend::MessageForwardOptions options;
                options.silent = silent;
                const auto intent = store.add_pending_media_album_forward(captured, target, options);
                require(intent && intent->media_album && intent->parts.size() == count,
                    "Typed media original was refused");
                auto reopened = owned_store();
                std::istringstream input(snapshot(store));
                require(reopened.load_from_stream(input), "Media original cache was refused");
                const auto restored = reopened.pending_photo_album_forward(target, intent->parts.front().local_message_id);
                require(restored == intent && reopened.retry_pending_photo_album_forward(target,
                    intent->parts.back().local_message_id) == intent, "Cold Retry lost original media kind or options");
                auto result = acknowledgement(*intent);
                for (std::size_t index = 0; index != result.messages.size(); ++index) {
                    result.messages[index].mime_type = captured.messages[index].mime_type;
                    result.messages[index].filename = captured.messages[index].filename;
                    result.messages[index].document_media = captured.messages[index].document_media;
                }
                auto bad = result;
                for (auto& message : bad.messages) {
                    message.mime_type = "image/png";
                    message.document_media.reset();
                }
                const auto retained = snapshot(reopened);
                require(!reopened.resolve_pending_photo_album_forward(*intent, bad)
                    && snapshot(reopened) == retained, "Initial media receipt accepted a photo-only replacement");
                auto foreign = *intent;
                foreign.media_album = false;
                require(!reopened.resolve_pending_photo_album_forward(foreign, result), "Original media kind changed at settlement");
                require(reopened.resolve_pending_photo_album_forward(*intent, result), "Typed media acknowledgement was refused");
                require(!reopened.pending_photo_album_forward(target, intent->parts.front().local_message_id),
                    "Settled media group stayed pending");
                // A replay may legitimately have no video left, or no visible members.
                for (const bool empty : {false, true}) {
                    auto current = owned_store();
                    const auto pending = current.add_pending_media_album_forward(captured, target, options);
                    require(pending.has_value(), "Current replay control failed admission");
                    auto replay = acknowledgement(*pending);
                    replay.replayed = true;
                    replay.messages.clear();
                    if (!empty && !videos_only) {
                        replay.messages.push_back(acknowledgement(*pending).messages.front());
                    }
                    require(current.resolve_pending_photo_album_forward(*pending, replay),
                        "Current sparse/empty media replay was refused");
                }
                const auto serialized = snapshot(store);
                const auto marker = serialized.find("\"media_album\":true");
                require(marker != std::string::npos, "Media kind was not persisted");
                for (const auto& replacement : {"false", "1", "\"true\"", "null"}) {
                    auto changed = serialized;
                    changed.replace(marker + std::string("\"media_album\":").size(), 4, replacement);
                    auto rejected = owned_store();
                    const auto before = snapshot(rejected);
                    std::istringstream invalid(changed);
                    require(!rejected.load_from_stream(invalid) && snapshot(rejected) == before,
                        "Malformed or mixed-kind media snapshot partially loaded");
                }
                const auto document_start = serialized.find("\"document_media\":");
                require(document_start != std::string::npos, "Original video document metadata missing");
                const auto value_start = document_start + std::string("\"document_media\":").size();
                const auto value_end = serialized.find('}', value_start);
                require(value_end != std::string::npos, "Original video document metadata incomplete");
                for (const auto& replacement : {"null", "{}", "true", "[]",
                        "{\"kind\":\"file\",\"width\":128,\"height\":72,\"duration_ms\":1000}"}) {
                    auto changed = serialized;
                    changed.replace(value_start, value_end - value_start + 1, replacement);
                    auto rejected = owned_store();
                    const auto before = snapshot(rejected);
                    std::istringstream invalid(changed);
                    require(!rejected.load_from_stream(invalid) && snapshot(rejected) == before,
                        "Malformed video document partially loaded as a media original");
                }
                if (!videos_only) {
                    auto changed = serialized;
                    const auto photo = changed.find("\"mime_type\":\"image/png\"");
                    require(photo != std::string::npos, "Mixed original photo metadata missing");
                    changed.insert(photo, "\"document_media\":true,");
                    auto rejected = owned_store();
                    std::istringstream invalid(changed);
                    require(!rejected.load_from_stream(invalid), "Malformed photo document became absent metadata");
                }
                auto scheduled = options;
                scheduled.scheduled_at_ms = 1900000000000LL;
                auto denied = owned_store();
                const auto before = snapshot(denied);
                require(!denied.add_pending_media_album_forward(captured, target, scheduled)
                    && snapshot(denied) == before, "Unaccepted media forward schedule was admitted");
            }
        }
    }
    auto store = owned_store();
    require(!store.add_pending_media_album_forward(independent_source(), target), "Media API admitted a photo-only original");
    std::cout << "[ok] portable media forward original kind/cache/retry/current receipt boundaries\n";
}

void verify_independent_source() {
    for (const auto count : {2U, 10U}) {
        auto store = owned_store();
        const auto captured = independent_source(count);
        const auto intent = store.add_pending_photo_album_forward(captured, target);
        require(intent && intent->parts.size() == count, "Independent source group refused");
        for (const auto& message : captured.messages) {
            require(!row(store, source, message.message_id), "Captured source imported into canonical history");
        }
        auto reopened = owned_store();
        std::istringstream input(snapshot(store));
        require(reopened.load_from_stream(input)
            && reopened.pending_photo_album_forward(target, intent->parts.front().local_message_id) == intent,
            "Independent source original group did not survive cache restore");
        for (const auto& message : captured.messages) {
            require(!row(reopened, source, message.message_id), "Restore imported captured source history");
        }
        reopened.fail_pending_message(target, intent->parts.back().local_message_id, "owned-source-fault");
        require(reopened.retry_pending_photo_album_forward(target, intent->parts.front().local_message_id) == intent,
            "Independent source retry rebuilt original identity");
        require(reopened.rollback_pending_photo_album_forward(*intent)
            && !reopened.pending_photo_album_forward(target, intent->parts.front().local_message_id),
            "Independent source whole rollback failed");
    }
    const std::vector<std::function<void(chat::PhotoAlbumForwardSourceSnapshot&)>> malformed{
        [](auto& value) { value.account_scope = "foreign"; },
        [](auto& value) { value.actor_user_id = "u_bob"; },
        [](auto& value) { value.conversation_id.clear(); },
        [](auto& value) { value.conversation_id = "another-source"; },
        [](auto& value) { value.messages.clear(); },
        [](auto& value) { value.messages.resize(1); },
        [](auto& value) { value.messages.resize(11, value.messages.front()); },
        [](auto& value) { value.messages.back() = value.messages.front(); },
        [](auto& value) { value.messages.front().conversation_id = "foreign"; },
        [](auto& value) { value.messages.front().deleted = true; },
        [](auto& value) { value.messages.front().scheduled = true; },
        [](auto& value) { value.messages.front().mime_type = "video/mp4"; },
        [](auto& value) { value.messages.front().attachment_id.clear(); },
        [](auto& value) { value.messages.front().grouped_id += "different"; },
        [](auto& value) { value.messages.front().send_request_id = std::string(32, 'd'); },
        [](auto& value) { value.messages.front().delivery_state = "failed"; },
    };
    for (const auto& mutate : malformed) {
        auto captured = independent_source();
        mutate(captured);
        auto store = owned_store();
        const auto retained = snapshot(store);
        require(!store.add_pending_photo_album_forward(captured, target) && snapshot(store) == retained,
            "Malformed independent preview partially changed account");
    }
    auto reversed = independent_source();
    std::reverse(reversed.messages.begin(), reversed.messages.end());
    auto canonical = source_store();
    const auto before = snapshot(canonical);
    require(!canonical.add_pending_photo_album_forward(reversed, target) && snapshot(canonical) == before,
        "Captured order overrode known canonical source order");
    auto captured = independent_source();
    auto partial = owned_store();
    const auto& original = captured.messages.front();
    backend::MessageResult current;
    current.ok = true;
    current.message_id = original.message_id;
    current.conversation_id = source;
    current.sender_user_id = original.sender_user_id;
    current.text = "Current canonical caption";
    current.created_at_ms = original.created_at_ms;
    current.attachment_id = original.attachment_id;
    current.filename = original.filename;
    current.mime_type = original.mime_type;
    current.size_bytes = original.size_bytes;
    current.grouped_id = original.grouped_id;
    partial.apply_sent_message(source, current);
    const auto intent = partial.add_pending_photo_album_forward(captured, target);
    require(intent && row(partial, target, intent->parts.front().local_message_id)->text == current.text
        && row(partial, source, original.message_id)->text == current.text
        && !row(partial, source, captured.messages.back().message_id),
        "Independent admission overwrote current canonical caption or imported missing source");
    auto deleted = owned_store();
    deleted.apply_sent_message(source, current);
    deleted.apply_message_deleted(source, captured.messages.back().message_id);
    const auto deleted_before = snapshot(deleted);
    require(!deleted.add_pending_photo_album_forward(captured, target) && snapshot(deleted) == deleted_before,
        "Absent known-deleted source resurrected through preview");
    auto deleted_known = source_store();
    deleted_known.apply_message_deleted(source, original.message_id);
    const auto known_before = snapshot(deleted_known);
    require(!deleted_known.add_pending_photo_album_forward(captured, target) && snapshot(deleted_known) == known_before,
        "Captured source replaced canonical deletion");
    std::cout << "[ok] independent2/10 source metadata,16 malformed owner/source controls, canonical order/edit/deletion precedence, no source import, original cache/retry/rollback\n";
}

void verify_silent_state() {
    for (const auto silent : {false, true}) {
        for (const auto count : {2U, 10U}) {
            for (const auto flags : {0, 1, 2}) {
                auto store = source_store(count);
                backend::MessageForwardOptions options{flags > 0, flags == 2, silent};
                const auto intent = store.add_pending_photo_album_forward(source, source_ids(count), target, options);
                require(intent && intent->options == options, "Captured group delivery choice lost");
                for (const auto& part : intent->parts) {
                    require(row(store, target, part.local_message_id)->silent == silent,
                        "Group preview delivery choice differs");
                }
                auto restored = owned_store();
                std::istringstream cache(snapshot(store));
                require(restored.load_from_stream(cache)
                    && restored.pending_photo_album_forward(target, intent->parts[0].local_message_id) == intent,
                    "Group delivery choice lost across cache restore");
                const auto expected = acknowledgement(*intent);
                const auto retained = snapshot(restored);
                auto wrong_top = expected;
                wrong_top.silent = !silent;
                require(!restored.resolve_pending_photo_album_forward(*intent, wrong_top)
                    && snapshot(restored) == retained, "Wrong top-level quiet receipt changed outbox");
                auto wrong_member = expected;
                wrong_member.messages.back().silent = !silent;
                require(!restored.resolve_pending_photo_album_forward(*intent, wrong_member)
                    && snapshot(restored) == retained, "Wrong member quiet receipt changed outbox");
                auto empty = wrong_top;
                empty.replayed = true;
                empty.messages.clear();
                require(!restored.resolve_pending_photo_album_forward(*intent, empty)
                    && snapshot(restored) == retained, "Empty replay lost original quiet choice");
                restored.fail_pending_message(target, intent->parts[0].local_message_id, "owned quiet failure");
                require(restored.retry_pending_photo_album_forward(target, intent->parts[0].local_message_id) == intent,
                    "Quiet retry rebuilt original group");
                require(restored.resolve_pending_photo_album_forward(*intent, expected),
                    "Matching group delivery receipt refused");
            }
        }
    }
    std::cout << "[ok] 12 group delivery/privacy/count combinations; cache, immutable retry, top/member/empty receipt rejection\n";
}

void verify_scheduled_state() {
    constexpr long long due_at_ms = 2000000000000LL;
    for (const auto count : {2U, 10U}) {
        for (const auto silent : {false, true}) {
            for (const auto flags : {0, 1, 2}) {
                for (const auto state : {0, 1, 2, 3, 4}) {
                    auto store = source_store(count);
                    backend::MessageResult previous;
                    previous.ok = true;
                    previous.message_id = "msg_before";
                    previous.conversation_id = target;
                    previous.sender_user_id = "u_alice";
                    previous.text = "Existing ordinary message";
                    previous.created_at_ms = 1500;
                    store.apply_sent_message(target, previous);
                    const backend::MessageForwardOptions options{flags > 0, flags == 2, silent, due_at_ms};
                    const auto intent = store.add_pending_photo_album_forward(source, source_ids(count), target, options);
                    require(intent && intent->options == options, "Scheduled original group admission lost options");
                    for (const auto& part : intent->parts) {
                        const auto* pending = row(store, target, part.local_message_id);
                        require(pending && !pending->scheduled && !pending->scheduled_at_ms,
                            "Unconfirmed group became inaccessible in scheduled history");
                    }
                    const auto encoded = snapshot(store);
                    const auto token = "\"scheduled_at_ms\":" + std::to_string(due_at_ms);
                    const auto position = encoded.find(token);
                    require(position != std::string::npos, "Scheduled original date missing from cache");
                    for (const auto& invalid : {"true", "0", "-1", "0.5", "253402300800000", "2000000000001"}) {
                        auto malformed = encoded;
                        malformed.replace(position, token.size(), "\"scheduled_at_ms\":" + std::string(invalid));
                        auto guarded = owned_store();
                        require(!guarded.add_pending_text_send(target, "Protected existing input").empty(),
                            "Scheduled cache sentinel unavailable");
                        const auto retained = snapshot(guarded);
                        std::istringstream input(malformed);
                        require(!guarded.load_from_stream(input) && snapshot(guarded) == retained,
                            "Malformed or inconsistent group date partially changed cache");
                    }
                    auto reopened = owned_store();
                    std::istringstream input(encoded);
                    require(reopened.load_from_stream(input)
                        && reopened.pending_photo_album_forward(target, intent->parts[0].local_message_id) == intent,
                        "Original group date/key changed across cache reload");
                    reopened.fail_pending_message(target, intent->parts[0].local_message_id, "Owned scheduled ACK loss");
                    require(reopened.retry_pending_photo_album_forward(target, intent->parts[0].local_message_id) == intent,
                        "Scheduled group Retry rebuilt original intent");
                    auto result = acknowledgement(*intent);
                    const auto retained = snapshot(reopened);
                    for (const auto variant : {0, 1, 2, 3, 4, 5}) {
                        auto malformed = result;
                        auto& member = malformed.messages.back();
                        if (variant == 0) {
                            member.scheduled = false;
                        } else if (variant == 1) {
                            member.scheduled_at_ms = 0;
                        } else if (variant == 2) {
                            ++member.created_at_ms;
                        } else if (variant == 3) {
                            member.schedule_repeat_period = 60;
                        } else if (variant == 4) {
                            member.scheduled_at_ms = -1;
                        } else {
                            member.scheduled_at_ms = 253402300800000LL;
                            member.created_at_ms = member.scheduled_at_ms;
                        }
                        require(!reopened.resolve_pending_photo_album_forward(*intent, malformed)
                            && snapshot(reopened) == retained, "Malformed scheduled member changed original group");
                    }
                    if (state > 0) {
                        result.replayed = true;
                    }
                    if (state == 1) {
                        result.messages.back().scheduled_at_ms += 60000;
                        result.messages.back().created_at_ms = result.messages.back().scheduled_at_ms;
                    } else if (state == 2) {
                        result.messages.front().scheduled = false;
                        result.messages.front().scheduled_at_ms = 0;
                    } else if (state == 3) {
                        result.messages.erase(result.messages.begin());
                    } else if (state == 4) {
                        result.messages.clear();
                    }
                    require(reopened.resolve_pending_photo_album_forward(*intent, result)
                        && !reopened.pending_photo_album_forward(target, intent->parts[0].local_message_id),
                        "Current scheduled group receipt did not settle original intent");
                    for (const auto& room : reopened.conversation_view()) {
                        if (room.conversation_id == target) {
                            require(room.last_message_id == (state == 2 ? result.message_ids[0] : "msg_before"),
                                "Queued group advanced ordinary last-message summary");
                        }
                    }
                    if (state == 3 || state == 4) {
                        require(!row(reopened, target, result.message_ids.front()), "Deleted replay member resurrected");
                    }
                    auto settled = owned_store();
                    std::istringstream settled_input(snapshot(reopened));
                    require(settled.load_from_stream(settled_input), "Canonical scheduled group cache failed reload");
                }
            }
        }
    }
    auto linked = source_store();
    const auto local = linked.add_pending_text_send(target, "Linked comment");
    const auto comment = linked.pending_text_send(target, local);
    require(comment.has_value(), "Scheduled linked-comment control unavailable");
    const auto retained = snapshot(linked);
    require(!linked.add_pending_photo_album_forward(source, source_ids(), target,
        {false, false, false, due_at_ms}, *comment) && snapshot(linked) == retained,
        "Scheduled group admitted an unsupported linked comment");
    std::cout << "[ok] 60 scheduled group count/privacy/quiet/current-state combinations, immutable retry/cache, malformed dates and summary\n";
}

void verify_state() {
    verify_independent_source();
    auto store = source_store();
    const auto before = snapshot(store);
    require(!store.add_pending_photo_album_forward(source, source_ids(), target,
        {false, false, false, -1})
        && !store.add_pending_photo_album_forward(source, source_ids(), target,
            {false, false, false, 253402300800000LL}) && snapshot(store) == before,
        "Invalid grouped schedule changed the model");
    for (const auto& identifiers : {std::vector<std::string>{}, std::vector<std::string>{source_ids()[0]},
            std::vector<std::string>(11, source_ids()[0]), std::vector<std::string>{source_ids()[0], source_ids()[0]},
            std::vector<std::string>{source_ids()[1], source_ids()[0]}}) {
        require(!store.add_pending_photo_album_forward(source, identifiers, target) && snapshot(store) == before,
                "Invalid source count/order/duplicate changed model");
    }
    require(!store.add_pending_photo_album_forward(source, source_ids(), target, {false, true})
        && !store.add_pending_photo_album_forward("foreign", source_ids(), target)
        && !store.add_pending_photo_album_forward(source, source_ids(), "") && snapshot(store) == before,
        "Invalid source/target/options admitted");
    const std::vector<std::function<void(backend::MessageResult&)>> bad_sources{
        [](auto& value) { value.scheduled = true; },
        [](auto& value) { value.mime_type = "video/mp4"; },
        [](auto& value) { value.attachment_id.clear(); },
        [](auto& value) { value.size_bytes = 0; },
        [](auto& value) { value.grouped_id.clear(); },
        [](auto& value) { value.grouped_id += value.message_id; },
        [](auto& value) {
            if (value.message_id == "msg_source_1") {
                value.grouped_id = "media_group_" + std::string(32, 'c');
            }
        },
    };
    for (const auto& mutate : bad_sources) {
        auto invalid = source_store(2, mutate);
        const auto retained = snapshot(invalid);
        require(!invalid.add_pending_photo_album_forward(source, source_ids(), target)
            && snapshot(invalid) == retained, "Unsupported source admitted or partially published");
    }
    auto deleted_source = source_store();
    deleted_source.apply_message_deleted(source, source_ids()[0]);
    const auto deleted_before = snapshot(deleted_source);
    require(!deleted_source.add_pending_photo_album_forward(source, source_ids(), target)
        && snapshot(deleted_source) == deleted_before, "Deleted original source admitted");
    const auto intent = store.add_pending_photo_album_forward(source, source_ids(), target);
    require(intent && chat::valid_pending_photo_album_forward(*intent), "Original forward refused");
    const auto local = intent->parts.front().local_message_id;
    require(row(store, target, local)->send_body_key.empty()
        && row(store, target, local)->attachment_id == "fixture-attachment"
        && row(store, target, local)->forwarded_from_message_id.empty(), "Forward preview copied bytes or attribution");
    require(!store.pending_text_send(target, local) && !store.pending_attachment_send(target, local)
        && !store.pending_photo_album_send(target, local), "Forward reinterpreted as upload/scalar");
    auto scalar = acknowledgement(*intent).messages.front();
    scalar.request_id = intent->request_id;
    const auto pending = snapshot(store);
    store.resolve_pending_message(target, local, scalar);
    require(snapshot(store) == pending, "Scalar ACK collapsed group");
    store.fail_pending_message(target, intent->parts.back().local_message_id, "owned failure");
    auto fork = store.fork_view();
    require(fork.retry_pending_photo_album_forward(target, local).has_value()
        && !store.retry_pending_photo_album_forward(target, local), "Shared group retry duplicated");
    auto restored = owned_store();
    std::istringstream cache(snapshot(store));
    require(restored.load_from_stream(cache), "Forward cache reload failed");
    const auto recovered = restored.retry_pending_photo_album_forward(target, local);
    require(recovered && *recovered == *intent, "Reload changed original references/options/key");
    restored.apply_message_edited(source, source_ids()[0], "New source caption");
    restored.apply_message_deleted(source, source_ids()[1]);
    require(restored.pending_photo_album_forward(target, local) == intent, "Source change rewrote queued intent");
    const auto ack = acknowledgement(*intent);
    const std::vector<std::function<void(backend::PhotoAlbumForwardResult&)>> bad_acks{
        [](auto& value) { value.request_id = "foreign"; },
        [](auto& value) { value.conversation_id = "foreign"; },
        [](auto& value) { value.source_conversation_id = "foreign"; },
        [](auto& value) { std::reverse(value.source_message_ids.begin(), value.source_message_ids.end()); },
        [](auto& value) { value.drop_author = true; },
        [](auto& value) { value.message_ids.pop_back(); },
        [](auto& value) { value.message_ids[1] = value.message_ids[0]; },
        [](auto& value) { value.messages.pop_back(); },
        [](auto& value) { std::reverse(value.messages.begin(), value.messages.end()); },
        [](auto& value) { value.messages[0].sender_user_id = "u_bob"; },
        [](auto& value) { value.messages[0].mime_type = "video/mp4"; },
        [](auto& value) { value.messages[0].grouped_id.clear(); },
        [](auto& value) { value.messages[0].forwarded_from_sender_user_id.clear(); },
        [](auto& value) { value.messages[0].forwarded_from_name = "Mixed private/public origin"; },
    };
    const auto retained = snapshot(restored);
    for (const auto& mutate : bad_acks) {
        auto invalid = ack;
        mutate(invalid);
        require(!restored.resolve_pending_photo_album_forward(*intent, invalid) && snapshot(restored) == retained,
                "Malformed receipt changed model");
    }
    auto foreign = *intent;
    foreign.account_scope = "foreign-scope";
    require(!restored.resolve_pending_photo_album_forward(foreign, ack), "Foreign scope accepted");
    foreign = *intent;
    foreign.parts[0].source_message_id = "replaced-original";
    require(!restored.resolve_pending_photo_album_forward(foreign, ack), "Replaced intent accepted");
    restored.apply_sent_message(target, ack.messages[0]);
    restored.apply_message_edited(target, ack.message_ids[0], "Newer canonical edit");
    auto newer = ack.messages[0];
    newer.message_id = "msg_newer";
    newer.created_at_ms = 3000;
    newer.grouped_id.clear();
    restored.apply_sent_message(target, newer);
    require(restored.resolve_pending_photo_album_forward(*intent, ack)
        && !restored.pending_photo_album_forward(target, local) && !row(restored, target, local)
        && row(restored, target, ack.message_ids[0])->text == "Newer canonical edit"
        && restored.last_message_id(target) == newer.message_id, "Settlement lost current facts or placeholders");
    auto cancelled = source_store();
    const auto removed = cancelled.add_pending_photo_album_forward(source, source_ids(), target);
    cancelled.apply_message_deleted(target, removed->parts.back().local_message_id);
    require(!cancelled.pending_photo_album_forward(target, removed->parts.front().local_message_id)
        && row(cancelled, target, removed->parts.front().local_message_id)->deleted
        && !cancelled.resolve_pending_photo_album_forward(*removed, acknowledgement(*removed)),
        "Whole cancellation or late completion failed");
    auto ten = source_store(10);
    require(ten.add_pending_photo_album_forward(source, source_ids(10), target)->parts.size() == 10,
            "Ten-member reference forward refused");
    for (const auto& flags : {backend::MessageForwardOptions{}, backend::MessageForwardOptions{true, false},
                             backend::MessageForwardOptions{true, true}}) {
        for (const auto visible : {0, 1, 2}) {
            auto replay_store = source_store();
            const auto original = replay_store.add_pending_photo_album_forward(source, source_ids(), target, flags);
            auto current = acknowledgement(*original);
            current.replayed = true;
            current.messages.erase(current.messages.begin(), current.messages.end() - visible);
            if (visible) {
                current.messages.front().text = "Current edited caption";
            }
            require(replay_store.resolve_pending_photo_album_forward(*original, current)
                && !replay_store.pending_photo_album_forward(target, original->parts[0].local_message_id),
                "Edited/partial/empty replay refused");
        }
    }
    auto synced = source_store();
    const auto surviving = synced.add_pending_photo_album_forward(source, source_ids(), target);
    backend::SyncResult sync;
    sync.ok = true;
    sync.full_snapshot = true;
    backend::SyncedConversation room;
    room.conversation_id = target;
    sync.conversations.push_back(room);
    synced.apply_sync(sync);
    require(synced.pending_photo_album_forward(target, surviving->parts[0].local_message_id) == surviving,
            "Full sync lost original forward group");
    auto protected_store = source_store();
    require(protected_store.add_pending_photo_album_forward(source, source_ids(), target).has_value(),
            "Owned save-preflight control admission failed");
    // Deliberately corrupt an owned model to exercise preflight before writing.
    auto& rooms = const_cast<std::vector<chat::Conversation>&>(protected_store.conversation_view());
    auto& corrupt = *std::find_if(rooms.begin(), rooms.end(), [](const auto& value) {
        return value.conversation_id == target;
    });
    corrupt.messages[0].send_forward_source->options.drop_media_captions = true;
    std::ostringstream preflight;
    preflight << "existing output";
    require(!protected_store.save_to_stream(preflight) && preflight.str() == "existing output",
            "Invalid forward snapshot wrote before preflight");
    std::cout << "[ok] portable forward admission/references/whole lifecycle/forks/strict ACK/current facts/cancel\n";
}

std::string read_file(const char* path) {
    std::ifstream input(path, std::ios::binary);
    require(input.good(), "Missing owned input");
    return {(std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>()};
}

void emit_fixtures(const char* directory) {
    const std::filesystem::path root(directory);
    require(std::filesystem::create_directories(root), "Owned fixture directory already exists");
    auto pending = source_store();
    const auto original = pending.add_pending_photo_album_forward(source, source_ids(), target);
    require(original && pending.save_to_file((root / "pending.json").string()), "Pending fixture failed");
    auto quiet = source_store();
    require(quiet.add_pending_photo_album_forward(source, source_ids(), target, {false, false, true})
        && quiet.save_to_file((root / "silent-pending.json").string()), "Quiet pending fixture failed");
    auto canonical = source_store();
    require(canonical.save_to_file((root / "canonical.json").string()), "Canonical fixture failed");
    auto scalar = owned_store();
    require(!scalar.add_pending_text_send(target, "Existing scalar").empty()
        && scalar.save_to_file((root / "scalar.json").string()), "Scalar fixture failed");
    auto& rooms = const_cast<std::vector<chat::Conversation>&>(pending.conversation_view());
    auto& target_room = *std::find_if(rooms.begin(), rooms.end(), [](const auto& value) {
        return value.conversation_id == target;
    });
    target_room.messages[0].send_forward_source->options.drop_media_captions = true;
    const auto sentinel = root / "save-preflight.txt";
    {
        std::ofstream output(sentinel);
        output << "Keep existing file";
    }
    require(!pending.save_to_file(sentinel.string()) && read_file(sentinel.string().c_str()) == "Keep existing file",
            "Invalid save truncated an existing file");
}

void real_checks(int port, const std::string& mode, const char* cache_path, const char* manifest_path,
        const char* first_path, const char* second_path) {
    transport::JsonValue manifest;
    require(transport::JsonParser(read_file(manifest_path)).parse(manifest) && manifest.is_object(),
            "Invalid real-path fixture manifest");
    const auto& fields = *manifest.as_object();
    const auto destination = transport::string_or_empty(fields, "target");
    auto client = std::dynamic_pointer_cast<transport::ControlPlaneClient>(backend::make_backend());
    require(client && client->connect("127.0.0.1", static_cast<unsigned short>(port)), "Owned connection failed");
    const auto auth = client->login("alice", "alice_pw", "portable-photo-forward");
    require(auth.ok, "Owned accepted authentication failed");
    auto root = owned_store();
    if (mode == "resume") {
        require(root.load_from_file(cache_path), "Original forward snapshot unavailable");
    } else {
        const auto sync = client->conversation_sync();
        require(sync.ok, "Authoritative source sync failed");
        root.apply_sync(sync);
    }
    auto owner = accounts::AccountSession::adopt("owned-forward-account", client, auth, std::move(root));
    require(owner && owner->valid(), "Portable accepted owner missing");
    std::optional<chat::PendingPhotoAlbumForward> intent;
    {
        auto view = owner->fork_view();
        if (mode == "resume") {
            for (const auto& room : view.conversation_view()) {
                for (const auto& message : room.messages) {
                    if (room.conversation_id == destination && message.send_forward_source) {
                        intent = view.retry_pending_photo_album_forward(destination, message.message_id);
                        break;
                    }
                }
                if (intent) {
                    break;
                }
            }
        } else {
            const auto* values = transport::find_member(fields, "ids");
            require(values && values->is_array(), "Missing real source IDs");
            std::vector<std::string> identifiers;
            for (const auto& value : *values->as_array()) {
                require(value.is_string(), "Invalid real source ID");
                identifiers.push_back(*value.as_string());
            }
            const auto boolean = [&](const char* key) {
                const auto* value = transport::find_member(fields, key);
                require(value && std::get_if<bool>(&value->storage), "Invalid real drop flag");
                return std::get<bool>(value->storage);
            };
            intent = view.add_pending_photo_album_forward(transport::string_or_empty(fields, "source"),
                identifiers, destination, {boolean("drop_author"), boolean("drop_media_captions")});
            require(view.stage_local_draft({destination, "Newer destination input", "", 0, {}}) != 0,
                    "Owned newer draft unavailable");
        }
        require(intent && view.save_to_file(cache_path), "Whole original intent was not durably admitted");
    }
    // The frontend view is gone; the retained accepted account owns completion.
    std::vector<std::string> identifiers;
    for (const auto& part : intent->parts) {
        identifiers.push_back(part.source_message_id);
    }
    if (mode == "create-drop") {
        client->set_timeout_ms(300);
    }
    const auto result = client->forward_photo_album_once(intent->source_conversation_id, identifiers,
        intent->conversation_id, intent->request_id, intent->options);
    const auto retained = snapshot(owner->store());
    require(!owner->settle_photo_album_forward("foreign-scope", *intent, result)
        && snapshot(owner->store()) == retained, "Foreign scope changed retained owner");
    if (mode == "create-drop") {
        require(!result.ok && result.error_code == "transport_error", "Committed ACK loss not observed");
        client->disconnect();
        require(owner->settle_photo_album_forward(scope, *intent, result), "Retained owner did not fail whole group");
        for (const auto& part : intent->parts) {
            require(row(owner->store(), destination, part.local_message_id)->delivery_state == "failed",
                    "Lost ACK left a partial group");
        }
    } else {
        require(result.ok && result.replayed == (mode == "resume")
            && result.source_conversation_id == intent->source_conversation_id
            && result.source_message_ids == identifiers && result.message_ids.size() == intent->parts.size(),
            "Original reference operation was changed or duplicated");
        const auto* visible = transport::find_member(fields, "visible_count");
        require(visible && std::get_if<double>(&visible->storage)
            && result.messages.size() == static_cast<std::size_t>(std::get<double>(visible->storage)),
            "Current visible receipt subset changed");
        const auto first = read_file(first_path);
        const auto second = read_file(second_path);
        for (const auto& message : result.messages) {
            const auto found = std::find(result.message_ids.begin(), result.message_ids.end(), message.message_id);
            const auto position = static_cast<std::size_t>(found - result.message_ids.begin());
            const auto bytes = client->fetch_attachment(message.attachment_id);
            require(bytes.ok && bytes.content == (position % 2 ? second : first), "Forwarded original bytes changed");
        }
        const auto sync = client->conversation_sync();
        require(sync.ok, "Current canonical sync failed");
        owner->store().apply_sync(sync);
        client->disconnect();
        require(owner->settle_photo_album_forward(scope, *intent, result)
            && !owner->store().pending_photo_album_forward(destination, intent->parts[0].local_message_id),
            "Retained accepted owner failed whole settlement");
        require(owner->store().local_draft(destination)
            && owner->store().local_draft(destination)->draft.text == "Newer destination input",
            "Forward settlement consumed newer input");
    }
    require(owner->store().save_to_file(cache_path), "Retained forward state save failed");
    auto reopened = owned_store();
    require(reopened.load_from_file(cache_path), "Retained forward snapshot reopen failed");
    require(owner->retire(), "Owned account retirement failed");
    require(!owner->settle_photo_album_forward(scope, *intent, result), "Retired owner applied completion");
    std::cout << "[ok] actual portable reference forward " << mode << " original intent/owner/cache/current receipt\n";
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) {
            verify_state();
            verify_silent_state();
            verify_scheduled_state();
            verify_media_state();
        } else if (argc == 3 && std::string(argv[1]) == "emit") {
            emit_fixtures(argv[2]);
        } else if (argc == 4 && std::string(argv[1]) == "decode") {
            auto store = owned_store();
            require(!store.add_pending_text_send(target, "Existing protected state").empty(), "Control state failed");
            const auto retained = snapshot(store);
            const bool accepted = store.load_from_file(argv[2]);
            require(accepted == (std::string(argv[3]) == "accept"), "Unexpected forward snapshot acceptance");
            require(accepted || snapshot(store) == retained, "Rejected snapshot partially changed account");
        } else if (argc == 8 && std::string(argv[1]) == "sdk") {
            const auto port = std::stoi(argv[2]);
            require(port > 0 && port <= 65535, "Invalid owned port");
            real_checks(port, argv[3], argv[4], argv[5], argv[6], argv[7]);
        } else {
            throw std::runtime_error("Unknown owned forward test arguments");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "photo album forward outbox: " << error.what() << '\n';
        return 1;
    }
}
