#include "shared/protocol/message_types.h"
#include "transport/control_plane_client.h"

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using telegram_like::client::transport::ControlPlaneClient;
using telegram_like::client::transport::is_conversation_calls_changed_event;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void parser_boundaries() {
    const std::string event =
        R"({"type":"conversation_calls_changed","correlation_id":"push_calls_1",)"
        R"("session_id":"owned-session","actor_user_id":"u_alice","payload":{"user_id":"u_alice"}})";
    require(is_conversation_calls_changed_event(event, "owned-session", "u_alice"), "Owned call hint rejected");
    require(!is_conversation_calls_changed_event(event, "other-session", "u_alice") &&
                !is_conversation_calls_changed_event(event, "owned-session", "u_bob") &&
                !is_conversation_calls_changed_event(event, "", "u_alice"),
            "Call hint accepted another current identity");
    for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{
             {"conversation_calls_changed", "story_feed_changed"},
             {"push_calls_1", "ordinary-request"},
             {"\"actor_user_id\":\"u_alice\"", "\"actor_user_id\":\"u_bob\""},
             {"\"payload\":{\"user_id\":\"u_alice\"}", "\"payload\":[]"},
             {"\"user_id\":\"u_alice\"", "\"user_id\":\"u_bob\""},
             {"\"user_id\":\"u_alice\"", "\"user_id\":null"}}) {
        auto malformed = event;
        malformed.replace(malformed.find(from), from.size(), to);
        require(!is_conversation_calls_changed_event(malformed, "owned-session", "u_alice"),
                "Malformed private call hint accepted");
    }
    require(!telegram_like::client::transport::is_story_feed_changed_event(event, "owned-session", "u_alice") &&
                !telegram_like::client::transport::is_contacts_changed_event(event, "owned-session", "u_alice"),
            "Call hint changed another feature sequence");
    namespace wire = telegram_like::shared::protocol;
    require(static_cast<int>(wire::MessageType::kStoryReadRequest) == 61 &&
                static_cast<int>(wire::MessageType::kConversationCallsRequest) == 62 &&
                static_cast<int>(wire::MessageType::kConversationCallsChanged) == 66 &&
                wire::to_string(wire::MessageType::kConversationCallRequest) == "conversation_call_request" &&
                wire::to_string(wire::MessageType::kConversationCallsChanged) == "conversation_calls_changed",
            "Append-only conversation call wire mapping changed");
}

void wait_for_sequence(ControlPlaneClient& client, std::uint64_t expected) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (client.conversation_calls_change_sequence() < expected && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    require(client.conversation_calls_change_sequence() == expected, "Actual private call sequence mismatch");
}

void verify(const std::string& host, unsigned short port, const std::string& conversation, const std::string& mode) {
    ControlPlaneClient owner, admin;
    require(owner.connect(host, port) && admin.connect(host, port) &&
                owner.login("alice", "alice_pw", "conversation-call-owner").ok &&
                admin.login("bob", "bob_pw", "conversation-call-admin").ok,
            "Owned static SDK sign-in failed");
    const auto owner_start = owner.conversation_calls_change_sequence();
    const auto admin_start = admin.conversation_calls_change_sequence();
    const auto initial = owner.get_conversation_call(conversation);
    require(initial.ok && initial.can_start && initial.can_manage && !initial.call,
            "Actual empty managed conversation capabilities missing");
    const auto key = std::string(32, 'a');
    auto started = owner.start_conversation_call(conversation, key);
    if (mode == "bad-start-binding" || mode == "bad-start-member") {
        require(!started.ok && started.error_code == "bad_response" && !started.call,
                "Malformed committed start was reported as SDK success");
        const auto committed = owner.get_conversation_call(conversation);
        require(committed.ok && committed.call && committed.call->member_here &&
                    committed.call->local_membership_id == 0,
                "Unknown committed start was mistaken for rollback or borrowed local ownership");
        started = owner.start_conversation_call(conversation, key);
        require(started.ok && started.call && started.call->local_membership_id != 0,
                "Original-key replay did not recover the actual owned call");
    }
    require(started.ok && started.call && started.call->conversation_id == conversation &&
                started.call->member_here && started.call->local_membership_id != 0 &&
                !started.call->link_available && started.call->link_token.empty(),
            "Actual bound start did not establish private local membership without a public token");
    wait_for_sequence(owner, owner_start + 1);
    wait_for_sequence(admin, admin_start + 1);
    const auto id = started.call->conference_id;
    if (mode.starts_with("bad-list-")) {
        const auto listed = owner.list_conversation_calls();
        require(!listed.ok && listed.error_code == "bad_response" && listed.calls.empty(),
                "Malformed active-call list retained a partial success");
        return;
    }
    if (mode == "bad-get-binding") {
        const auto listed = owner.get_conversation_call(conversation);
        require(!listed.ok && listed.error_code == "bad_response" && !listed.call,
                "A call from another conversation was accepted");
        return;
    }
    const auto replay = owner.start_conversation_call(conversation, key);
    require(replay.ok && replay.call && replay.call->conference_id == id &&
                replay.call->local_membership_id != 0,
            "Original start key created a duplicate call");
    const auto conflict = owner.start_conversation_call(conversation, std::string(32, 'b'));
    require(!conflict.ok && conflict.error_code == "conversation_call_already_active",
            "Another start key silently joined or replaced the active call");
    require(owner.conversation_calls_change_sequence() == owner_start + 1,
            "Idempotent or rejected start emitted a change");
    const auto joined = admin.join_conversation_call(conversation, id);
    require(joined.ok && joined.can_manage && joined.call && joined.call->owner_user_id != "u_bob" &&
                joined.call->member_here && joined.call->local_membership_id != 0,
            "Current group admin could not join through member authority");
    wait_for_sequence(owner, owner_start + 2);
    wait_for_sequence(admin, admin_start + 2);
    const auto listed = owner.list_conversation_calls();
    require(listed.ok && listed.calls.size() == 1 && listed.calls[0].conversation_id == conversation &&
                listed.calls[0].conference_id == id && listed.calls[0].participant_count == 2 &&
                listed.calls[0].can_manage && listed.next_before.empty(),
            "Actual authorized active call projection mismatch");
    const auto ended = admin.end_conversation_call(conversation, id, joined.call->revision);
    require(ended.ok && ended.call && ended.call->ended && ended.call->participants.empty(),
            "A current admin could not end another creator's conversation call");
    wait_for_sequence(owner, owner_start + 3);
    wait_for_sequence(admin, admin_start + 3);
    const auto terminal = owner.start_conversation_call(conversation, key);
    require(terminal.ok && terminal.call && terminal.call->conference_id == id && terminal.call->ended &&
                terminal.call->local_membership_id == 0,
            "An ended original-key replay created a replacement or local ownership");
    const auto fresh = owner.start_conversation_call(conversation, std::string(32, 'c'));
    require(fresh.ok && fresh.call && fresh.call->conference_id != id && !fresh.call->ended,
            "An explicit new start could not create the replacement call");
    const auto old = owner.start_conversation_call(conversation, key);
    require(old.ok && old.call && old.call->ended && old.call->conference_id == id,
            "Old-key replay redirected to the replacement call");
    const auto stale = admin.end_conversation_call(conversation, id, joined.call->revision);
    require(stale.ok && stale.call && stale.call->ended && stale.call->conference_id == id,
            "Terminal exact-ID end did not replay its original result");
    const auto current = owner.get_conversation_call(conversation);
    require(current.ok && current.call && current.call->conference_id == fresh.call->conference_id &&
                !current.call->ended && current.call->member_here,
            "A stale end affected the replacement call");
    require(admin.end_conversation_call(conversation, fresh.call->conference_id, fresh.call->revision).ok,
            "Owned SDK replacement cleanup failed");
    require(owner.list_conversation_calls().calls.empty(), "Terminal calls remained in the active projection");
}
}  // namespace

int main(int argc, char** argv) {
    try {
        parser_boundaries();
        if (argc == 5) {
            verify(argv[1], static_cast<unsigned short>(std::stoi(argv[2])), argv[3], argv[4]);
        } else {
            require(argc == 1, "Expected optional host/port/conversation/mode");
        }
        std::cout << "Conversation call private-event and requested actual SDK checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
