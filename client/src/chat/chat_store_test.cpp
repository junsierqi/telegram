#include "chat/chat_store.h"
#include "transport/conversation_unread_state.h"

#include <algorithm>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <sstream>
#include <type_traits>

namespace chat=telegram_like::client::chat;
namespace backend=telegram_like::client::backend;
namespace {
void require(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
backend::SyncResult fixture(){
    backend::SyncResult result;result.ok=true;
    backend::SyncedConversation conversation;conversation.conversation_id="room";conversation.title="Shared room";conversation.peer_kind="group";conversation.participant_user_ids={"alice","blake","charlie"};
    backend::SyncedMessage first;first.message_id="opaque_z";first.sender_user_id="alice";first.text="first needle";first.created_at_ms=1700000000000;
    auto second=first;second.message_id="opaque_a";second.sender_user_id="blake";second.text="incoming";second.attachment_id="attachment";second.filename="image.png";second.mime_type="image/png";
    auto third=first;third.message_id="opaque_x";third.text="third needle";third.created_at_ms+=2000;
    conversation.messages={first,second,third};conversation.read_markers={{"blake","opaque_z"},{"charlie","unknown_later_looking_id"},{"blake","opaque_z"}};result.conversations.push_back(conversation);return result;
}

const chat::Message& cached_message(const chat::ChatStore& store, const std::string& room, const std::string& id) {
    for (const auto& conversation : store.conversation_view()) {
        if (conversation.conversation_id != room) {
            continue;
        }
        for (const auto& message : conversation.messages) {
            if (message.message_id == id) {
                return message;
            }
        }
    }
    throw std::runtime_error("Expected pending cache message missing");
}

bool has_cached_message(const chat::ChatStore& store, const std::string& room, const std::string& id) {
    return std::any_of(store.conversation_view().begin(), store.conversation_view().end(), [&](const auto& peer) {
        return peer.conversation_id == room &&
               std::any_of(peer.messages.begin(), peer.messages.end(),
                           [&](const auto& message) { return message.message_id == id; });
    });
}

void verify_pending_full_sync() {
    chat::ChatStore base;
    base.set_account_scope("sync-pending");
    base.set_current_user("alice");
    base.set_selected_read_active(false);
    base.ensure_local_conversation("room", "Room", {"alice", "bob"});
    base.ensure_local_conversation("removed", "Removed room", {"alice", "bob"});
    const auto text = base.add_pending_message("room", "Unsent original", 1000, "original-reply");
    backend::MessageSendOptions options;
    options.silent = true;
    options.reply_to_message_id = text;
    const auto attachment = base.add_pending_attachment_message("room", "Unsent attachment", "preserved.txt",
                                                                "text/plain", 9, 2000, {}, options);
    base.fail_pending_message("room", attachment, "Interrupted upload");
    const auto removed = base.add_pending_message("removed", "Must not revive removed room", 2500);
    base.set_selected_conversation("room");

    backend::SyncResult complete;
    complete.ok = complete.full_snapshot = true;
    backend::SyncedConversation room;
    room.conversation_id = "room";
    room.title = "Authoritative room";
    room.participant_user_ids = {"alice", "bob"};
    room.unread_count = 5;
    backend::SyncedMessage remote;
    remote.message_id = "cloud-message";
    remote.sender_user_id = "bob";
    remote.text = "Delivered remotely";
    remote.created_at_ms = 3000;
    room.messages.push_back(remote);
    complete.conversations.push_back(room);

    auto global = base;
    global.apply_incremental_sync(complete);
    require(cached_message(global, "room", text).text == "Unsent original" &&
                cached_message(global, "room", text).reply_to_message_id == "original-reply",
            "Authoritative full sync discarded local pending text/reply");
    const auto& retained = cached_message(global, "room", attachment);
    require(retained.delivery_state == "failed" && retained.delivery_error == "Interrupted upload" &&
                retained.filename == "preserved.txt" && retained.silent && retained.reply_to_message_id == text,
            "Authoritative full sync changed local attachment/error/options");
    require(global.conversation_view().size() == 1 && !has_cached_message(global, "removed", removed),
            "Pending outbox revived a conversation absent from authoritative sync");
    require(global.selected_conversation()->unread_count == 5 &&
                global.selected_conversation()->last_message_id == remote.message_id,
            "Local pending entries changed authoritative unread/last-delivered facts");
    global.apply_sync(complete);
    require(global.selected_conversation()->messages.size() == 3, "Repeated full sync duplicated pending entries");

    auto canonical = complete;
    auto delivered = remote;
    delivered.message_id = text;
    delivered.sender_user_id = "alice";
    delivered.text = "Canonical server content";
    canonical.conversations.front().messages.push_back(delivered);
    auto collided = base;
    collided.apply_sync(canonical);
    require(cached_message(collided, "room", text).text == "Canonical server content" &&
                collided.selected_conversation()->messages.size() == 3,
            "Pending preservation overwrote or duplicated an authoritative ID");

    auto partial = complete;
    partial.full_snapshot = false;
    partial.conversations.front().full_snapshot = true;
    partial.removed_conversation_ids.push_back("removed");
    auto refreshed = base;
    refreshed.apply_incremental_sync(partial);
    require(has_cached_message(refreshed, "room", text) && has_cached_message(refreshed, "room", attachment) &&
                !has_cached_message(refreshed, "removed", removed),
            "Per-conversation replacement lost outbox or ignored authoritative removal");
    backend::SyncedChange deletion;
    deletion.kind = "message_deleted";
    deletion.message_id = text;
    partial.conversations.front().changes.push_back(deletion);
    auto deleted = base;
    deleted.apply_incremental_sync(partial);
    require(!has_cached_message(deleted, "room", text) && has_cached_message(deleted, "room", attachment),
            "Outbox restoration revived an explicitly deleted local ID");

    chat::ChatStore foreign;
    foreign.set_account_scope("sync-pending");
    std::istringstream untrusted(R"({"account_scope":"sync-pending","current_user_id":"alice",
        "conversations":[{"conversation_id":"room","messages":[
        {"message_id":"local_90","sender_user_id":"bob","text":"Foreign","delivery_state":"pending"},
        {"message_id":"local_91","sender_user_id":"alice","text":"Already sent","delivery_state":"sent"},
        {"message_id":"local_92","sender_user_id":"alice","text":"Scheduled","delivery_state":"pending","scheduled":true},
        {"message_id":"local_93","sender_user_id":"alice","text":"Deleted","delivery_state":"failed","deleted":true},
        {"message_id":"server-opaque","sender_user_id":"alice","text":"Cloud ID","delivery_state":"failed"},
        {"message_id":"local_94","conversation_id":"other","sender_user_id":"alice","text":"Wrong room","delivery_state":"pending"}
        ]}]})");
    require(foreign.load_from_stream(untrusted), "Outbox boundary snapshot failed to decode");
    foreign.apply_sync(complete);
    require(foreign.conversation_view().front().messages.size() == 1 &&
                foreign.conversation_view().front().messages.front().message_id == remote.message_id,
            "Full sync preserved foreign, terminal, scheduled, deleted or inconsistent cached work");
    std::cout << "[ok] full/per-conversation sync preserves owned local outbox and metadata; "
                 "server IDs/unread/removals/deletions win; foreign/terminal/scheduled work excluded\n";
}

void verify_pending_cache_recovery(const std::string& path) {
    chat::ChatStore original;
    original.set_account_scope("pending-recovery");
    original.set_current_user("alice");
    original.ensure_local_conversation("pending-room", "Pending room", {"alice", "bob"});
    original.ensure_local_conversation("other-room", "Other room", {"alice", "bob"});
    const auto text = original.add_pending_message("pending-room", "Text before restart", 1000, "reply-target");
    original.fail_pending_message("pending-room", text, "Previous connection lost");
    backend::MessageSendOptions options;
    options.silent = true;
    options.reply_to_message_id = text;
    const auto attachment = original.add_pending_attachment_message(
        "pending-room", "Caption before restart", "retained.txt", "text/plain", 23, 2000, {}, options);
    const auto other = original.add_pending_message("other-room", "Other room pending", 3000);
    require(original.save_to_file(path), "Pending cache file save failed");

    chat::ChatStore restored;
    restored.set_account_scope("pending-recovery");
    restored.set_current_user("alice");
    require(restored.load_from_file(path), "Pending cache file reopen failed");
    const auto added = restored.add_pending_message("pending-room", "Text after restart", 4000);
    require(added != text && added != attachment && added != other,
            "Cache restore reused an occupied local pending ID");
    const auto added_attachment = restored.add_pending_attachment_message("pending-room", "Caption after restart",
                                                                          "new.txt", "text/plain", 17, 5000);
    require(added_attachment != text && added_attachment != attachment && added_attachment != other &&
                added_attachment != added,
            "Attachment after cache restore reused an occupied local pending ID");
    require(cached_message(restored, "pending-room", text).text == "Text before restart" &&
                cached_message(restored, "pending-room", text).reply_to_message_id == "reply-target" &&
                cached_message(restored, "other-room", other).text == "Other room pending",
            "New pending work replaced restored text or its reply reference");
    const auto& saved_attachment = cached_message(restored, "pending-room", attachment);
    require(saved_attachment.filename == "retained.txt" && saved_attachment.silent &&
                saved_attachment.reply_to_message_id == text,
            "New pending work changed restored attachment metadata/options");
    restored.fail_pending_message("pending-room", added, "New connection lost");
    require(cached_message(restored, "pending-room", text).delivery_error == "Previous connection lost" &&
                cached_message(restored, "pending-room", added).delivery_error == "New connection lost" &&
                cached_message(restored, "pending-room", attachment).delivery_state == "pending",
            "Failure after cache restore changed another pending message");
    backend::MessageResult ack;
    ack.ok = true;
    ack.message_id = "server-ack-for-old-text";
    ack.sender_user_id = "alice";
    ack.text = "Text before restart";
    ack.created_at_ms = 1000;
    restored.resolve_pending_message("pending-room", text, ack);
    require(cached_message(restored, "pending-room", ack.message_id).text == "Text before restart" &&
                cached_message(restored, "pending-room", added).text == "Text after restart" &&
                cached_message(restored, "pending-room", attachment).filename == "retained.txt",
            "ACK after restore resolved another local pending message");

    std::ostringstream serialized;
    require(restored.save_to_stream(serialized), "Pending stream save failed");
    chat::ChatStore again;
    again.set_account_scope("pending-recovery");
    std::istringstream stream(serialized.str());
    require(again.load_from_stream(stream), "Pending stream restore failed");
    const auto next = again.add_pending_message("pending-room", "Third generation", 6000);
    require(next != attachment && next != added && next != added_attachment && next != other,
            "Repeated stream restore reused a live local ID");

    chat::ChatStore boundary;
    boundary.set_account_scope("pending-boundary");
    boundary.set_current_user("alice");
    boundary.ensure_local_conversation("room", "Room", {"alice"});
    const auto maximum_id = "local_" + std::to_string((std::numeric_limits<int>::max)());
    for (const auto& id : {maximum_id, std::string("local_18446744073709551615"), std::string("local_not_a_number"),
                           std::string("local_"), std::string("local_4junk")}) {
        auto opaque = ack;
        opaque.message_id = id;
        opaque.text = "Opaque retained message";
        boundary.apply_sent_message("room", opaque);
    }
    boundary.apply_message_deleted("room", "local_1");
    std::ostringstream boundary_bytes;
    require(boundary.save_to_stream(boundary_bytes), "Boundary cache save failed");
    chat::ChatStore boundary_loaded;
    boundary_loaded.set_account_scope("pending-boundary");
    std::istringstream boundary_input(boundary_bytes.str());
    require(boundary_loaded.load_from_stream(boundary_input), "Boundary cache restore failed");
    const auto free_id = boundary_loaded.add_pending_message("room", "Survives numeric wrap", 7000);
    require(free_id != "local_1" && free_id != maximum_id &&
                !cached_message(boundary_loaded, "room", free_id).deleted &&
                cached_message(boundary_loaded, "room", free_id).text == "Survives numeric wrap",
            "Counter wrap reused a deletion tombstone or occupied maximum ID");
    require(cached_message(boundary_loaded, "room", "local_18446744073709551615").text == "Opaque retained message",
            "Out-of-range opaque ID was renamed or replaced");
    auto live_collision = ack;
    live_collision.message_id = "local_3";
    live_collision.text = "Arrived after cache restore";
    boundary_loaded.apply_sent_message("room", live_collision);
    const auto collision_safe =
        boundary_loaded.add_pending_attachment_message("room", "New attachment", "new.txt", "text/plain", 5, 7500);
    require(collision_safe != live_collision.message_id &&
                cached_message(boundary_loaded, "room", live_collision.message_id).text ==
                    "Arrived after cache restore",
            "Allocation replaced an opaque ID arriving after cache restore");
    boundary_loaded.clear();
    boundary_loaded.set_current_user("alice");
    const auto clean = boundary_loaded.add_pending_message("room", "After clear", 8000);
    require(!cached_message(boundary_loaded, "room", clean).deleted,
            "Cleared state retained a previous pending tombstone");
    std::cout << "[ok] pending text/attachment file and stream recovery, precise failure/ACK, rooms, opaque IDs, "
                 "counter wrap and deleted-ID exclusion\n";
}

}
void verify_authoritative_unread_state() {
    chat::ChatStore store;
    store.set_account_scope("unread-owned");
    store.set_current_user("alice");
    store.set_selected_read_active(false);
    backend::SyncResult initial;
    initial.ok = true;
    backend::SyncedConversation source;
    source.conversation_id = "unread-room";
    source.participant_user_ids = {"alice", "blake"};
    source.unread_count = 2;
    source.version = 1;
    backend::SyncedMessage first;
    first.message_id = "opaque-first";
    first.sender_user_id = "blake";
    first.text = "First unread";
    auto second = first;
    second.message_id = "opaque-second";
    source.messages = {first, second};
    initial.conversations = {source};
    store.apply_sync(initial);
    const auto current = [&]() -> const chat::Conversation& { return store.conversation_view().front(); };
    backend::ConversationUnreadState state{"unread-room", "alice", 1, 5, "opaque-first"};
    require(store.apply_unread_state(state) && current().unread_count == 1
                && current().sync_version == 1 && current().unread_state_version == 5,
            "Authoritative unread state lost partial unread or acknowledged missed changes");
    const std::string incoming = R"({"payload":{"conversation_id":"unread-room","message_id":"opaque-third","sender_user_id":"blake","text":"Later unread"},"unread_state":{"conversation_id":"unread-room","user_id":"alice","unread_count":2,"version":6,"last_read_message_id":"opaque-first"}})";
    store.apply_push("message_deliver", incoming);
    require(current().unread_count == 2 && current().unread_state_version == 6,
            "Newer incoming state did not include the new message once");
    require(!store.apply_unread_state(state) && current().unread_count == 2,
            "Delayed older read acknowledgement cleared a newer unread message");
    store.apply_push("message_read_update", R"({"payload":{"conversation_id":"unread-room","reader_user_id":"alice","last_read_message_id":"older-marker"},"unread_state":{"conversation_id":"unread-room","user_id":"alice","unread_count":0,"version":4,"last_read_message_id":"older-marker"}})");
    require(current().unread_count == 2 && current().read_markers.front().last_read_message_id == "opaque-first",
            "Old own receipt downgraded the marker or unread count");
    store.apply_push("message_deliver", R"({"payload":{"conversation_id":"unread-room","message_id":"late-unloaded-body","sender_user_id":"blake","text":"Already counted"},"unread_state":{"conversation_id":"unread-room","user_id":"alice","unread_count":1,"version":3,"last_read_message_id":""}})");
    require(current().unread_count == 2 && current().messages.size() == 4,
            "An old newly loaded body was counted again after a newer authoritative state");
    state = {"unread-room", "alice", 1, 7, "marker-outside-loaded-history"};
    require(store.apply_unread_state(state) && current().unread_count == 1,
            "Unknown local history was guessed instead of using the authoritative count");
    store.apply_push("message_deliver", incoming);
    require(current().unread_count == 1 && current().unread_state_version == 7,
            "Duplicate older delivery replaced the newer unread state");
    auto foreign = state;
    foreign.user_id = "blake";
    foreign.unread_count = 99;
    require(!store.apply_unread_state(foreign), "Foreign actor unread state was accepted");
    foreign = state;
    foreign.conversation_id = "unknown-room";
    require(!store.apply_unread_state(foreign) && store.conversation_view().size() == 1,
            "Unread metadata created an unknown account conversation");
    foreign = state;
    foreign.unread_count = -1;
    require(!store.apply_unread_state(foreign), "Negative unread state was accepted");
    backend::SyncResult older;
    older.ok = true;
    older.full_snapshot = false;
    source.full_snapshot = false;
    source.unread_count = 0;
    source.version = 4;
    source.read_markers = {{"alice", "older-marker"}};
    older.conversations = {source};
    store.apply_incremental_sync(older);
    require(current().unread_count == 1 && current().unread_state_version == 7
                && current().read_markers.front().last_read_message_id == "marker-outside-loaded-history"
                && current().sync_version == 4,
            "Older incremental state overwrote live unread or corrupted the missed-change cursor");
    std::stringstream cache;
    std::string error;
    require(store.save_to_stream(cache, &error), "Unread cache encode failed");
    chat::ChatStore restored;
    restored.set_account_scope("unread-owned");
    restored.set_current_user("alice");
    restored.set_selected_read_active(false);
    require(restored.load_from_stream(cache, &error)
                && restored.conversation_view().front().unread_state_version == 7
                && !restored.apply_unread_state({"unread-room", "alice", 0, 6, "opaque-second"}),
            "Cache lost the unread watermark or accepted an old replay");
    auto legacy = cache.str();
    const auto field = legacy.find(",\"unread_state_version\":7");
    require(field != std::string::npos, "Unread version absent from cache");
    legacy.erase(field, std::string(",\"unread_state_version\":7").size());
    std::stringstream legacy_stream(legacy);
    chat::ChatStore legacy_loaded;
    legacy_loaded.set_account_scope("unread-owned");
    legacy_loaded.set_current_user("alice");
    require(legacy_loaded.load_from_stream(legacy_stream, &error)
                && legacy_loaded.conversation_view().front().unread_state_version == 0,
            "Legacy cache without unread state version was rejected");
    source.version = 2;
    source.unread_count = 0;
    initial.conversations = {source};
    restored.apply_sync(initial);
    require(restored.conversation_view().front().unread_count == 0
                && restored.conversation_view().front().unread_state_version == 2,
            "A cached watermark overruled a fresh authoritative full bootstrap");
    for (const auto& count : {"true", "-1", "1.5", "\"1\"", "9007199254740992"}) {
        const std::string encoded = "{\"unread_state\":{\"conversation_id\":\"unread-room\",\"user_id\":\"alice\",\"unread_count\":"
            + std::string(count) + ",\"version\":8,\"last_read_message_id\":\"\"}}";
        telegram_like::client::transport::JsonValue parsed;
        require(telegram_like::client::transport::JsonParser(encoded).parse(parsed)
                    && !telegram_like::client::transport::parse_conversation_unread_state(*parsed.as_object()),
                "Malformed typed unread metadata was accepted");
    }
    std::cout << "[ok] authoritative unread ordering/partial/unknown history/duplicate/cache/legacy/owner/parser boundaries\n";
}

int main(int argc,char** argv){
    try{
        require(argc==2,"Expected isolated cache path");
        verify_authoritative_unread_state();
        verify_pending_full_sync();
        verify_pending_cache_recovery(std::string(argv[1]) + ".pending");
        {
            chat::ChatStore unread_store;
            unread_store.set_current_user("alice");
            unread_store.set_selected_read_active(false);
            auto snapshot = fixture();
            snapshot.conversations.front().unread_count = 57;
            unread_store.apply_sync(snapshot);
            require(unread_store.conversation_view().front().unread_count == 57,
                    "Full sync lost the authoritative unread total outside the loaded page");
            snapshot.full_snapshot = false;
            snapshot.conversations.front().messages.clear();
            snapshot.conversations.front().unread_count = 3;
            unread_store.apply_incremental_sync(snapshot);
            require(unread_store.conversation_view().front().unread_count == 3,
                    "Incremental sync lost the authoritative unread total");
            snapshot.conversations.front().unread_count.reset();
            unread_store.apply_incremental_sync(snapshot);
            require(unread_store.conversation_view().front().unread_count == 3,
                    "A legacy snapshot cleared an existing unread total");
        }

        static_assert(std::is_same_v<decltype(chat::Conversation{}.messages),std::vector<chat::Message>>);
        chat::ChatStore store;store.set_account_scope("scope-a");store.set_current_user("alice");store.set_selected_read_active(false);const auto initial=fixture();store.apply_sync(initial);store.set_selected_conversation("room");
        require(store.delivery_state("missing","opaque_z").state==chat::DeliveryState::Unknown&&store.delivery_tick("room","missing").empty(),"Unknown identity became a delivery claim");
        const auto first=store.delivery_state("room","opaque_z");require(first.state==chat::DeliveryState::Read&&first.readers==std::vector<std::string>{"blake"}&&store.delivery_tick("room","opaque_z")=="read","Read facts were duplicated or inferred from opaque marker text");
        require(store.delivery_state("room","opaque_x").state==chat::DeliveryState::Sent&&store.delivery_tick("room","opaque_x")=="sent","Unknown read marker fabricated progress");
        require(store.delivery_state("room","opaque_a").state==chat::DeliveryState::Received&&store.delivery_state("room","opaque_a").readers.empty(),"Incoming message exposed outgoing delivery facts");
        require(store.search_selected_messages("needle").size()==2,"Common message search behavior changed");
        const auto pending=store.add_pending_message("room","pending needle",1700000004000,"opaque_a");require(store.delivery_state("room",pending).state==chat::DeliveryState::Pending&&store.delivery_tick("room",pending)=="pending","Pending state not common");
        store.fail_pending_message("room",pending,"fixture rejected");require(store.delivery_state("room",pending).state==chat::DeliveryState::Failed&&store.delivery_tick("room",pending)=="failed","Failed state not common");
        backend::MessageResult accepted;accepted.ok=true;accepted.message_id="ack_opaque";accepted.text="accepted needle";accepted.sender_user_id="alice";accepted.created_at_ms=1700000005000;store.resolve_pending_message("room",pending,accepted);require(store.delivery_state("room",pending).state==chat::DeliveryState::Unknown&&store.delivery_state("room","ack_opaque").state==chat::DeliveryState::Sent,"ACK did not replace pending identity");
        const auto read=[](const char* user){return std::string("{\"type\":\"message_read_update\",\"payload\":{\"conversation_id\":\"room\",\"reader_user_id\":\"")+user+"\",\"last_read_message_id\":\"ack_opaque\"}}";};
        {
            auto scheduled_store = store;
            const auto scheduled_pending = scheduled_store.add_pending_attachment_message(
                "room", "Future attachment", "future.bin", "application/octet-stream", 7,
                1700000006000, std::nullopt, {"opaque_a", true, 1700000010000});
            auto queued = accepted;
            queued.message_id = "scheduled_attachment";
            queued.scheduled = true;
            queued.scheduled_at_ms = 1700000010000;
            scheduled_store.resolve_pending_message("room", scheduled_pending, queued);
            require(scheduled_store.delivery_state("room", scheduled_pending).state == chat::DeliveryState::Unknown,
                    "Scheduled ACK left a pending attachment");
            require(scheduled_store.selected_conversation()->last_message_id == "ack_opaque",
                    "Scheduled ACK changed the last delivered message");
        }
        store.apply_push("message_read_update",read("charlie"));store.apply_push("message_read_update",read("blake"));require(store.delivery_state("room","ack_opaque").readers==std::vector<std::string>({"blake","charlie"}),"Canonical read recipients changed ordering or actor isolation");
        // Replay stale content without replacing independent authoritative read
        // markers. Deleted metadata remains internal, excluded from searches.
        store.apply_message_deleted("room","opaque_a");auto contentOnly=initial;contentOnly.conversations[0].read_markers.clear();store.apply_incremental_sync(contentOnly);const auto* conversation=store.selected_conversation();require(conversation,"Shared selected conversation disappeared");const auto deleted=std::find_if(conversation->messages.begin(),conversation->messages.end(),[](const auto& message){return message.message_id=="opaque_a";});require(deleted!=conversation->messages.end()&&deleted->deleted&&deleted->text.empty()&&store.search_selected_messages("image.png").empty()&&store.filtered_conversations("image/png").empty(),"Stale content resurrected a tombstone or exposed deleted attachment metadata");
        backend::PollActionResult poll;
        poll.ok = poll.created = true;
        poll.conversation_id = "room";
        poll.message_id = "poll-message";
        poll.sender_user_id = "blake";
        poll.question = "Preferred day?";
        poll.created_at_ms = 1700000006000;
        poll.poll.emplace();
        poll.poll->revision = 2;
        poll.poll->options = {{"Monday", 0}, {"Friday", 1}};
        poll.poll->my_choices = std::vector<int>{1};
        poll.poll->public_votes = true;
        poll.poll->open_answers = true;
        poll.poll->shuffle_options = true;
        poll.poll->option_order = {1, 0};
        poll.poll->can_close = false;
        store.apply_poll_update(poll);
        store.apply_push("poll_updated", R"({"payload":{"conversation_id":"room","message_id":"poll-message","poll":{"revision":3,"options":[{"text":"Monday","vote_count":1},{"text":"Friday","vote_count":1}],"total_voters":2,"public_votes":true,"open_answers":true,"shuffle_options":true}}})");
        poll.created = false;
        store.apply_poll_update(poll);
        store.apply_push("conversation_updated", R"({"payload":{"conversation_id":"room","group_policy":{"allowed":8192}}})");
        backend::MessageResult checklist;
        checklist.ok = true;
        checklist.message_id = "checklist-message";
        checklist.text = "Release checklist";
        checklist.sender_user_id = "alice";
        checklist.created_at_ms = 1700000007000;
        checklist.checklist = backend::ChecklistSnapshot{{{1, "Run tests", {}, 0}}, true, true, 1};
        store.apply_sent_message("room", checklist);
        store.apply_push("checklist_updated", R"({"payload":{"conversation_id":"room","message_id":"checklist-message","checklist":{"revision":2,"allow_add":true,"allow_mark":true,"tasks":[{"task_id":1,"text":"Run tests","done_by":"blake","done_at_ms":1700000008000}]}}})");
        store.apply_checklist_update("room", checklist);
        store.apply_push("message_deliver", R"({"payload":{"conversation_id":"room","message_id":"story-reply","sender_user_id":"blake","text":"Reply","story_reply_to_id":"original-story"}})");
        store.apply_push("message_deliver", R"({"payload":{"conversation_id":"room","message_id":"private-attribution","sender_user_id":"blake","text":"Forwarded text","forwarded_from_name":"Original Name"}})");
        backend::MessageResult poll_delivery;
        poll_delivery.ok = true;
        poll_delivery.message_id = "typed-poll-delivery";
        poll_delivery.sender_user_id = "alice";
        poll_delivery.text = "Forwarded poll";
        poll_delivery.poll = *poll.poll;
        store.apply_sent_message("room", poll_delivery);
        store.apply_push("message_deliver", R"({"payload":{"conversation_id":"room","message_id":"pushed-poll-delivery","sender_user_id":"blake","text":"Live poll","poll":{"revision":1,"options":[{"text":"A","vote_count":0},{"text":"B","vote_count":0}],"total_voters":0,"can_close":true}}})");
        store.apply_push("poll_updated", R"({"payload":{"conversation_id":"room","message_id":"pushed-poll-delivery","poll":{"revision":1,"options":[{"text":"A","vote_count":0},{"text":"B","vote_count":0}],"total_voters":0,"can_close":false}}})");
        store.apply_push("conversation_updated", R"({"payload":{"conversation_id":"room","group_member_tag_revision":2,"group_member_tags":{"blake":"Reviewer"}}})");
        store.apply_push("conversation_updated", R"({"payload":{"conversation_id":"room","group_member_tag_revision":1,"group_member_tags":{"blake":"Old tag"}}})");
        std::string error;require(store.save_to_file(argv[1],&error),"Shared cache save failed");chat::ChatStore loaded;loaded.set_account_scope("scope-a");loaded.set_current_user("alice");require(loaded.load_from_file(argv[1],&error)&&loaded.selected_conversation_id()=="room"&&loaded.delivery_state("room","ack_opaque").readers==std::vector<std::string>({"blake","charlie"}),"Shared cache lost identity/read facts");
        const auto& messages = loaded.selected_conversation()->messages;
        for (const auto id : {"typed-poll-delivery", "pushed-poll-delivery"}) {
            const auto delivered = std::find_if(messages.begin(), messages.end(), [id](const auto& message) {
                return message.message_id == id;
            });
            require(delivered != messages.end() && delivered->poll && delivered->poll->options.size() == 2
                    && delivered->poll->can_close == false,
                    "Typed/live poll delivery or permission revocation was lost through cache");
        }
        require(loaded.selected_conversation()->group_permissions == backend::GroupPolicy::kChangeInfo,
            "The shared cache lost the group permission updated by the service");
        const auto saved_poll = std::find_if(messages.begin(), messages.end(), [&](const auto& message) { return message.message_id == poll.message_id; });
        require(saved_poll != messages.end() && saved_poll->poll && saved_poll->poll->revision == 3
            && saved_poll->poll->total_voters == 2 && saved_poll->poll->public_votes && saved_poll->poll->open_answers
            && saved_poll->poll->shuffle_options && saved_poll->poll->option_order == std::vector<int>({1, 0})
            && saved_poll->poll->my_choices == std::vector<int>{1} && saved_poll->poll->can_close == false,
            "Cached poll lost newer tallies or the current account's choices");
        const auto saved_checklist = std::find_if(messages.begin(), messages.end(), [&](const auto& message) { return message.message_id == checklist.message_id; });
        require(saved_checklist != messages.end() && saved_checklist->checklist && saved_checklist->checklist->revision == 2
            && saved_checklist->checklist->tasks.front().done_by == "blake", "Cached checklist lost a newer task completion");
        const auto story_reply = std::find_if(messages.begin(), messages.end(),
            [](const auto& message) { return message.message_id == "story-reply"; });
        require(story_reply != messages.end() && story_reply->story_reply_to_id == "original-story",
            "The shared message cache lost the story reference");
        const auto forwarded = std::find_if(messages.begin(), messages.end(),
            [](const auto& message) { return message.message_id == "private-attribution"; });
        require(forwarded != messages.end() && forwarded->forwarded_from_name == "Original Name"
            && forwarded->forwarded_from_sender_user_id.empty() && forwarded->forwarded_from_message_id.empty()
            && forwarded->forwarded_from_conversation_id.empty(),
            "The shared message cache lost the forward label or displayed a private source identifier");
        require(loaded.selected_conversation()->group_member_tags.revision == 2
            && loaded.selected_conversation()->group_member_tags.tags.at("blake") == "Reviewer",
            "The shared cache lost the current group tags or accepted a stale push");
        chat::ChatStore other;other.set_account_scope("scope-b");other.set_current_user("bob");require(!other.load_from_file(argv[1],&error)&&other.conversation_view().empty(),"Another account loaded shared cached data");
        loaded.set_current_user("bob");require(loaded.conversation_view().empty()&&loaded.selected_conversation_id().empty()&&loaded.delivery_tick("room","ack_opaque").empty(),"Actor change retained prior account state");loaded.set_account_scope("scope-c");require(loaded.current_user_id().empty()&&loaded.account_scope()=="scope-c","Scope change failed to clear actor state");
        std::cout<<"[ok] shared Qt-free chat store canonical delivery/readers/opaque IDs/pending-failure-ACK/search/tombstones/cache/actor-scope isolation\n";
        return 0;
    }catch(const std::exception& error){std::cerr<<"[FAIL] "<<error.what()<<'\n';return 1;}
}
