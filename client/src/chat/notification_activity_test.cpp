#include "transport/control_plane_client.h"
#include "notifications/activity_state.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace {
namespace backend = telegram_like::client::backend;
using telegram_like::client::transport::ControlPlaneClient;
using telegram_like::client::transport::parse_notification_activity_event;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::string changed(std::string value, const std::string& before, const std::string& after) {
    const auto offset = value.find(before);
    require(offset != std::string::npos, "Activity parser fixture field missing");
    value.replace(offset, before.size(), after);
    return value;
}

void verify_parser() {
    const std::string event =
        R"({"type":"notification_activity_changed","session_id":"owned-session","actor_user_id":"owned-user","payload":{"next_cursor":"","items":[{"event_id":"event_1","kind":"reaction","conversation_id":"peer_1","message_id":"msg_1","actor_user_id":"sender_1","actor_display_name":"Sender","version":4,"created_at_ms":1000,"unread":true,"can_notify":true,"notify":true,"show_sender":false,"show_preview":true,"emoji":"+","option_index":-1,"target_text":"Target","target_formatting":{},"target_mime_type":"","target_filename":"","target_document_media":null,"poll_question":"","poll_option":"","poll_quiz":false}]}})";
    const auto parsed = parse_notification_activity_event(event, "owned-session", "owned-user");
    require(parsed && parsed->ok && parsed->items.size() == 1, "Typed activity parser failed");
    const auto& item = parsed->items.front();
    require(item.notify && item.can_notify && item.unread && !item.show_sender && item.show_preview &&
                item.version == 4 && item.actor_user_id == "sender_1" && item.target_text == "Target",
            "Activity parser lost policy, content or identity");
    for (const auto& invalid : {
             std::string("null"),
             std::string("{"),
             changed(event, "owned-session", "foreign-session"),
             changed(event, "owned-user", "foreign-user"),
             changed(event, "notification_activity_changed", "notification_rules_changed"),
             changed(event, "\"kind\":\"reaction\"", "\"kind\":\"future_kind\""),
             changed(event, "\"version\":4", "\"version\":true"),
             changed(event, "\"version\":4", "\"version\":-1"),
             changed(event, "\"version\":4", "\"version\":4.5"),
             changed(event, "\"version\":4", "\"version\":9007199254740992"),
             changed(event, "\"created_at_ms\":1000", "\"created_at_ms\":\"1000\""),
             changed(event, "\"unread\":true", "\"unread\":false"),
             changed(event, "\"can_notify\":true", "\"can_notify\":false"),
             changed(event, "\"show_sender\":false", "\"show_sender\":0"),
             changed(event, "\"option_index\":-1", "\"option_index\":12"),
             changed(event, "\"event_id\":\"event_1\"", "\"event_id\":\"\""),
             changed(event, "\"emoji\":\"+\"", "\"emoji\":\"\""),
             changed(event, "\"target_formatting\":{}", "\"target_formatting\":[]"),
             changed(event, "\"target_document_media\":null", "\"target_document_media\":false"),
             changed(event, "\"next_cursor\":\"\"", "\"next_cursor\":false"),
             changed(event, "\"notify\":true,", ""),
         }) {
        require(!parse_notification_activity_event(invalid, "owned-session", "owned-user"),
                "Malformed, foreign or contradictory activity was accepted");
    }
    require(!parse_notification_activity_event(event, "", "owned-user") &&
                !parse_notification_activity_event(event, "owned-session", ""),
            "Empty activity auth scope accepted");
    std::cout << "notification activity parser ownership/types/versions/policy checks ok\n";
}

struct ReaderLifetime {
    ControlPlaneClient& reader;
    ~ReaderLifetime() {
        reader.set_push_handler({});
        reader.disconnect();
    }
};

void verify_state() {
    using telegram_like::client::notifications::NotificationActivityState;
    NotificationActivityState state;
    backend::NotificationActivity event;
    event.event_id = "first";
    event.conversation_id = "peer";
    event.message_id = "message";
    event.actor_user_id = "actor";
    event.version = 1;
    event.unread = event.can_notify = event.notify = true;
    const auto page = [](const backend::NotificationActivity& item) {
        backend::NotificationActivityPage result;
        result.ok = true;
        result.items.push_back(item);
        return result;
    };
    require(state.apply_live(page(event)).size() == 1 && state.apply_live(page(event)).empty(),
            "Activity state repeated an event notification");
    auto read = event;
    read.version = 3;
    read.unread = read.can_notify = read.notify = false;
    require(state.apply_live(page(read)).empty() && state.unread().empty(), "Read tombstone was not retained");
    auto older = event;
    older.version = 2;
    older.event_id = "delayed";
    require(state.apply_live(page(older)).empty() && state.unread().empty(), "Delayed unread replaced newer read");
    state.begin_refresh();
    state.append_snapshot(page(event));
    state.finish_refresh();
    require(state.unread().empty() && state.find("first")->version == 3, "Older refresh resurrected read activity");
    state.begin_refresh();
    auto latest = event;
    latest.event_id = "latest";
    latest.version = 4;
    require(state.apply_live(page(latest)).size() == 1, "Live event during refresh was lost");
    state.append_snapshot(page(event));
    state.finish_refresh();
    require(state.unread().size() == 1 && state.find("latest"), "Snapshot replaced newer live activity");
    state.begin_refresh();
    auto policy = latest;
    policy.can_notify = policy.notify = false;
    state.append_snapshot(page(policy));
    state.finish_refresh();
    require(!state.find("latest")->can_notify, "Equal-version older policy overrode fresh snapshot");
    require(state.apply_verified(page(latest)) && state.find("latest")->can_notify,
            "Targeted same-version policy verification was ignored");
    state.forget_event("latest");
    require(state.unread().empty(), "Missing verified event stayed unread locally");
    require(state.apply_verified(page(latest)) && state.unread().size() == 1,
            "Authoritative verification failed to restore an available event");
    state.begin_refresh();
    auto other = latest;
    other.actor_user_id = "other";
    other.event_id = "other-event";
    other.version = 5;
    require(state.apply_live(page(other)).size() == 1, "Independent actor event was lost");
    state.fail_refresh();
    require(state.find("other-event") && state.unread().size() == 2, "Failed refresh discarded live state");
    state.forget_target("peer", "message");
    require(state.unread().empty() && state.apply_live(page(other)).empty(), "Deleted target resurrected");
    state.reset();
    state.begin_refresh();
    state.append_snapshot(page(event));
    state.finish_refresh();
    latest = event;
    latest.version = 10;
    require(state.apply_live(page(latest)).empty(), "Quiet restored event repeated on newer metadata");
    state.reset();
    require(state.apply_live(page(event)).size() == 1, "Account reset kept another account's observed IDs");
    std::cout << "notification activity pure state versions/read/refresh/policy/duplicates/account checks ok\n";
}

std::size_t unread_count(const backend::NotificationActivityPage& page) {
    return std::count_if(page.items.begin(), page.items.end(), [](const auto& item) { return item.unread; });
}

void verify_sdk(const std::string& host, int port) {
    ControlPlaneClient owner, actor, reader;
    require(owner.connect(host, port) && actor.connect(host, port) && reader.connect(host, port),
            "Actual activity service unavailable");
    const auto login = reader.login("alice", "alice_pw", "activity-sdk-reader");
    require(login.ok && owner.login("alice", "alice_pw", "activity-sdk-owner").ok &&
                actor.login("bob", "bob_pw", "activity-sdk-actor").ok,
            "Actual activity SDK login failed");
    std::mutex mutex;
    std::condition_variable arrived;
    std::vector<backend::NotificationActivity> changes;
    int foreign = 0;
    ReaderLifetime reader_lifetime{reader}, actor_lifetime{actor};
    reader.set_push_handler([&](const std::string& type, const std::string& envelope) {
        if (type == "notification_activity_changed") {
            if (auto page = parse_notification_activity_event(envelope, login.session_id, login.user_id)) {
                const std::lock_guard lock(mutex);
                changes.insert(changes.end(), page->items.begin(), page->items.end());
                arrived.notify_one();
            }
        }
    });
    actor.set_push_handler([&](const std::string& type, const std::string&) {
        if (type == "notification_activity_changed") {
            const std::lock_guard lock(mutex);
            ++foreign;
        }
    });
    const auto wait_event = [&](const std::string& id, bool unread) {
        std::unique_lock lock(mutex);
        require(arrived.wait_for(lock, std::chrono::seconds(5),
                                 [&] {
                                     for (const auto& item : changes) {
                                         if (item.event_id == id && item.unread == unread) {
                                             return true;
                                         }
                                     }
                                     return false;
                                 }),
                "Actual owned activity push/read update missing");
    };
    auto page = owner.notification_activity();
    require(page.ok && page.items.empty() && page.next_cursor.empty(), "Legacy activity defaults changed");
    const auto message = owner.send_message("conv_alice_bob", "Actual SDK activity target");
    require(message.ok && actor.toggle_reaction("conv_alice_bob", message.message_id, "+").ok,
            "Actual SDK reaction failed");
    page = owner.notification_activity();
    require(page.ok && page.items.size() == 1 && page.items[0].unread && !page.items[0].notify &&
                page.items[0].target_text == "Actual SDK activity target",
            "Actual activity list lost reaction/quiet restore");
    const auto reaction = page.items[0];
    wait_event(reaction.event_id, true);
    const auto verified = owner.notification_activity_event("conv_alice_bob", message.message_id, reaction.event_id);
    require(verified.ok && verified.items.size() == 1 && verified.items[0].can_notify && !verified.items[0].notify,
            "Actual SDK targeted verification failed");
    require(actor.notification_activity_event("conv_alice_bob", message.message_id, reaction.event_id).error_code ==
                "conversation_permission_denied",
            "Another actor verified private activity");
    require(actor.read_notification_activity("conv_alice_bob", message.message_id, {reaction.event_id}).error_code ==
                "conversation_permission_denied",
            "Another actor read private activity");
    backend::PollSettings settings;
    settings.public_votes = true;
    const auto poll =
        owner.create_configured_poll("conv_alice_bob", "Actual SDK poll", {"First", "Second"}, false, settings);
    require(poll.ok && actor.vote_poll("conv_alice_bob", poll.message_id, {0}).ok, "Actual SDK public vote failed");
    const auto first_page = owner.notification_activity({}, 1);
    require(first_page.ok && first_page.items.size() == 1 && !first_page.next_cursor.empty(),
            "Actual bounded cursor missing");
    const auto next = owner.notification_activity(first_page.next_cursor, 1);
    require(next.ok && next.items.size() == 1 && next.next_cursor.empty() &&
                next.items[0].event_id != first_page.items[0].event_id,
            "Actual activity cursor repeated or lost records");
    page = owner.notification_activity();
    require(page.ok && page.items.size() == 2, "SDK vote/reaction activity not retained together");
    const auto vote = page.items[0].kind == backend::NotificationActivityKind::PollVote ? page.items[0] : page.items[1];
    require(vote.kind == backend::NotificationActivityKind::PollVote && vote.poll_option == "First" &&
                vote.poll_question == "Actual SDK poll",
            "Typed vote fields missing");
    wait_event(vote.event_id, true);
    const auto read = owner.read_notification_activity("conv_alice_bob", message.message_id, {reaction.event_id});
    require(read.ok && read.items.size() == 1 && !read.items[0].unread && !read.items[0].notify,
            "Actual SDK read did not persist a typed tombstone");
    wait_event(reaction.event_id, false);
    require(unread_count(owner.notification_activity()) == 1, "Read event remained unread");
    require(owner.read_notification_activity("conv_alice_bob", poll.message_id, {vote.event_id}).ok,
            "Actual SDK public vote read failed");
    wait_event(vote.event_id, false);
    require(unread_count(owner.notification_activity()) == 0 && actor.notification_activity().items.empty(),
            "Read activity survived or foreign owner data leaked");
    require(owner.notification_activity("bad cursor").error_code == "invalid_input_payload",
            "Malformed cursor accepted");
    {
        const std::lock_guard lock(mutex);
        require(foreign == 0, "Owner activity leaked to reactor session");
    }
    std::cout << "actual Qt-free activity RPC/push/owner/reaction/public-vote/cursor/read/quiet restore ok\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        verify_parser();
        verify_state();
        if (argc == 3) {
            verify_sdk(argv[1], std::stoi(argv[2]));
        } else {
            require(argc == 1, "Expected no arguments or owned host/port");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
