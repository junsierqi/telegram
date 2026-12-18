#include "accounts/account_session.h"
#include "notifications/notification_policy.h"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
namespace accounts = telegram_like::client::accounts;
namespace backend = telegram_like::client::backend;
namespace chat = telegram_like::client::chat;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}
chat::ChatStore snapshot(backend::ChatBackend& provider, const std::string& scope) {
    auto sync = provider.conversation_sync();
    require(sync.ok, "The actual account snapshot is unavailable");
    chat::ChatStore result;
    result.set_account_scope(scope);
    result.set_current_user(provider.user_id());
    result.apply_sync(sync);
    return result;
}
const chat::Conversation& peer(const chat::ChatStore& store, const std::string& id) {
    const auto& peers = store.conversation_view();
    const auto found = std::find_if(peers.begin(), peers.end(), [&](const auto& value) {
        return value.conversation_id == id;
    });
    require(found != peers.end(), "The expected authoritative peer is missing");
    return *found;
}
void verify_preferences(const std::string& host, unsigned short port) {
    auto desktop = backend::make_backend("project");
    auto other = backend::make_backend("project");
    auto bob = backend::make_backend("project");
    require(desktop->connect(host, port) && other->connect(host, port) && bob->connect(host, port),
            "Preference SDK connections failed");
    const auto auth = desktop->login("alice", "alice_pw", "preferences-core-desktop");
    require(auth.ok && other->login("alice", "alice_pw", "preferences-core-other").ok
                && bob->login("bob", "bob_pw", "preferences-core-bob").ok,
            "Preference SDK authentication failed");
    auto session = accounts::AccountSession::adopt("preferences-core", desktop, auth,
        snapshot(*desktop, "preferences-owner"));
    require(session && bob->profile_get().ok, "Preference SDK session unavailable");
    struct Inbox {
        std::mutex mutex;
        std::vector<std::pair<std::string, std::string>> events;
    };
    auto inbox = std::make_shared<Inbox>();
    desktop->set_push_handler([inbox](const std::string& type, const std::string& envelope) {
        std::lock_guard lock(inbox->mutex);
        inbox->events.emplace_back(type, envelope);
    });
    const auto scope = session->store().account_scope();
    const auto before = peer(session->store(), "conv_alice_bob").sync_version;
    const auto pin = other->set_conversation_pinned("conv_alice_bob", true);
    require(pin.ok && pin.preferences_state && pin.preferences_state->user_id == auth.user_id,
            "Actual pin ACK omitted actor-private typed state");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!peer(session->store(), "conv_alice_bob").pinned && std::chrono::steady_clock::now() < deadline) {
        std::vector<std::pair<std::string, std::string>> events;
        {
            std::lock_guard lock(inbox->mutex);
            events.swap(inbox->events);
        }
        for (const auto& event : events) {
            session->apply_background_push(event.first, event.second);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    require(peer(session->store(), "conv_alice_bob").pinned, "Actual other-device push did not update retained Core");
    const auto archive = other->set_conversation_archived("conv_alice_bob", true);
    require(archive.ok && archive.preferences_state
                && archive.preferences_state->version > pin.preferences_state->version,
            "Actual archive ACK did not advance preference state");
    require(!session->settle_preferences("foreign-scope", "conv_alice_bob", archive)
                && session->settle_preferences(scope, "conv_alice_bob", archive)
                && session->settle_preferences(scope, "conv_alice_bob", pin)
                && peer(session->store(), "conv_alice_bob").archived,
            "Foreign scope or old real ACK reversed newer retained preferences");
    auto foreign = archive;
    foreign.preferences_state->user_id = "u_bob";
    require(!session->settle_preferences(scope, "conv_alice_bob", foreign), "Foreign actor settled preferences");
    const auto cursors = session->store().sync_cursors();
    const auto mute = other->set_conversation_mute("conv_alice_bob", -1);
    require(mute.ok && mute.preferences_state, "Actual mute ACK omitted typed state");
    const auto delta = desktop->conversation_sync_since(cursors);
    require(delta.ok, "Actual preference delta failed");
    const auto changed = std::find_if(delta.conversations.begin(), delta.conversations.end(), [](const auto& value) {
        return value.conversation_id == "conv_alice_bob";
    });
    require(changed != delta.conversations.end() && changed->preferences_state
                && changed->preferences_state->version == mute.preferences_state->version
                && changed->messages.empty() && changed->changes.empty() && !changed->full_snapshot,
            "Missed preference delta replayed message history or lost its independent state");
    session->store().apply_incremental_sync(delta);
    require(peer(session->store(), "conv_alice_bob").muted_until_ms == -1
                && peer(session->store(), "conv_alice_bob").sync_version == before,
            "Preference delta changed unrelated message cursor");
    require(desktop->capabilities().unread_mark, "Actual project backend did not advertise manual reminder support");
    const auto last = session->store().last_history_message_id("conv_alice_bob");
    const auto baseline_read = desktop->mark_read_with_state("conv_alice_bob", last);
    require(session->settle_read(scope, "conv_alice_bob", baseline_read)
                && peer(session->store(), "conv_alice_bob").unread_count == 0,
            "Actual SDK reminder baseline did not reach real count zero");
    const auto baseline_delta = desktop->conversation_sync_since(session->store().sync_cursors());
    require(baseline_delta.ok, "Reminder baseline message delta failed");
    session->store().apply_incremental_sync(baseline_delta);
    const auto manual_cursor = session->store().sync_cursors();
    const auto manual = other->set_conversation_unread_mark("conv_alice_bob", true);
    require(manual.ok && manual.preferences_state && manual.preferences_state->unread_mark.value_or(false),
            "Actual SDK manual mark omitted typed bool");
    const auto manual_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!peer(session->store(), "conv_alice_bob").unread_mark
            && std::chrono::steady_clock::now() < manual_deadline) {
        std::vector<std::pair<std::string, std::string>> events;
        {
            std::lock_guard lock(inbox->mutex);
            events.swap(inbox->events);
        }
        for (const auto& event : events) {
            session->apply_background_push(event.first, event.second);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    require(peer(session->store(), "conv_alice_bob").unread_mark
                && peer(session->store(), "conv_alice_bob").unread_count == 0,
            "Actual other-device reminder push was lost or fabricated unread messages");
    const auto manual_delta = desktop->conversation_sync_since(manual_cursor);
    require(manual_delta.ok, "Actual SDK manual missed sync failed");
    const auto manual_peer = std::find_if(manual_delta.conversations.begin(), manual_delta.conversations.end(),
        [](const auto& value) { return value.conversation_id == "conv_alice_bob"; });
    require(manual_peer != manual_delta.conversations.end() && manual_peer->preferences_state
                && manual_peer->preferences_state->unread_mark.value_or(false)
                && manual_peer->messages.empty() && manual_peer->changes.empty() && !manual_peer->full_snapshot,
            "Manual preference delta replayed history or omitted its independent flag");
    const auto old_read = desktop->mark_read_with_state("conv_alice_bob", last);
    require(old_read.ok && old_read.preferences_state && old_read.preferences_state->unread_mark == false,
            "Actual read of an already-read marker did not clear reminder");
    const auto newer_mark = other->set_conversation_unread_mark("conv_alice_bob", true);
    require(session->settle_preferences(scope, "conv_alice_bob", newer_mark)
                && session->settle_read(scope, "conv_alice_bob", old_read)
                && peer(session->store(), "conv_alice_bob").unread_mark,
            "Old real read ACK cleared a newer manual reminder");
    const auto old_clear = other->set_conversation_unread_mark("conv_alice_bob", false);
    const auto newest_mark = other->set_conversation_unread_mark("conv_alice_bob", true);
    require(session->settle_preferences(scope, "conv_alice_bob", newest_mark)
                && session->settle_preferences(scope, "conv_alice_bob", old_clear)
                && peer(session->store(), "conv_alice_bob").unread_mark,
            "Old real flag ACK cleared newer reminder state");
    const auto cleanup_mark = other->set_conversation_unread_mark("conv_alice_bob", false);
    require(session->settle_preferences(scope, "conv_alice_bob", cleanup_mark)
                && !peer(session->store(), "conv_alice_bob").unread_mark,
            "Actual SDK manual reminder cleanup failed");
    std::cout << "[ok] real SDK/private manual mark, zero actual unread, missed delta and old read/mark ACK ordering\n";
    require(session->retire() && !session->settle_preferences(scope, "conv_alice_bob", mute),
            "Retired account accepted a preference completion");
    require(other->set_conversation_pinned("conv_alice_bob", false).ok
                && other->set_conversation_archived("conv_alice_bob", false).ok
                && other->set_conversation_mute("conv_alice_bob", 0).ok,
            "Actual preference SDK cleanup failed");
    other->disconnect();
    bob->disconnect();
    std::cout << "[ok] real SDK/private preference push, scoped old ACK and independent missed delta\n";
}

void verify_authoritative_unread(const std::string& host, unsigned short port) {
    auto desktop = backend::make_backend("project");
    auto sender = backend::make_backend("project");
    auto other = backend::make_backend("project");
    require(desktop->connect(host, port) && sender->connect(host, port) && other->connect(host, port),
            "Owned unread connections failed");
    const auto auth = desktop->login("alice", "alice_pw", "unread-core-desktop");
    require(auth.ok && sender->login("bob", "bob_pw", "unread-core-sender").ok
                && other->login("alice", "alice_pw", "unread-core-other").ok,
            "Owned unread authentication failed");
    const auto group = sender->create_group({auth.user_id}, "Authoritative unread fixture", std::nullopt);
    require(group.ok, "Owned unread group creation failed");
    const auto id = group.conversation.conversation_id;
    auto initial = snapshot(*desktop, "unread-core-origin");
    const auto session = accounts::AccountSession::adopt("unread-core/alice", desktop, auth, initial.fork_view());
    require(bool(session), "Unread canonical session adoption failed");
    struct Event { std::string type, envelope; };
    struct Inbox { std::mutex mutex; std::vector<Event> events; };
    const auto inbox = std::make_shared<Inbox>();
    desktop->set_push_handler([inbox](const auto& type, const auto& envelope) {
        std::lock_guard lock(inbox->mutex);
        inbox->events.push_back({type, envelope});
    });
    const auto pump = [&](const auto& ready) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!ready() && std::chrono::steady_clock::now() < deadline) {
            std::vector<Event> events;
            {
                std::lock_guard lock(inbox->mutex);
                events.swap(inbox->events);
            }
            for (const auto& event : events) {
                session->apply_background_push(event.type, event.envelope);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        require(ready(), "Real unread state push deadline exceeded");
    };
    const auto first = sender->send_message(id, "Real other-device full read");
    require(first.ok, "Owned unread first send failed");
    pump([&] { return peer(session->store(), id).unread_count == 1; });
    require(other->mark_read(id, first.message_id).ok, "Other device full read failed");
    pump([&] { return peer(session->store(), id).unread_count == 0; });
    const auto older = sender->send_message(id, "Older partial read target");
    const auto newer = sender->send_message(id, "Newer message stays unread");
    require(older.ok && newer.ok, "Owned partial unread sends failed");
    pump([&] { return peer(session->store(), id).unread_count == 2; });
    require(other->mark_read(id, older.message_id).ok, "Other device partial read failed");
    pump([&] { return peer(session->store(), id).unread_count == 1; });
    const auto read = desktop->mark_read_with_state(id, newer.message_id);
    require(read.ok && read.unread_state && read.unread_state->unread_count == 0
                && read.unread_state->user_id == auth.user_id && read.conversation_id == id,
            "Typed SDK read acknowledgement lost its authoritative state");
    const auto later = sender->send_message(id, "New arrival before applying read acknowledgement");
    require(later.ok, "Owned late unread send failed");
    pump([&] {
        const auto& current = peer(session->store(), id);
        return current.unread_count == 1 && current.unread_state_version > read.unread_state->version;
    });
    require(!session->store().apply_unread_state(*read.unread_state)
                && peer(session->store(), id).unread_count == 1,
            "Applying a delayed typed read acknowledgement erased a newer real message");
    const auto authoritative = snapshot(*desktop, "unread-confirm-origin");
    require(peer(authoritative, id).unread_count == 1,
            "Real canonical unread differs from the durable service snapshot");
    require(session->inbox_tail_loaded(id) && session->read_target(id) == later.message_id,
            "Portable visible-read target lost the actual incoming tail");
    require(!session->settle_read("foreign-origin", id, read)
                && peer(session->store(), id).unread_count == 1,
            "A foreign account scope settled a read");
    auto foreign = read;
    foreign.unread_state->user_id = sender->user_id();
    require(!session->settle_read("unread-core-origin", id, foreign),
            "Another actor's read state was accepted");
    auto malformed = read;
    malformed.unread_state->unread_count = -1;
    require(!session->settle_read("unread-core-origin", id, malformed),
            "Malformed successful read state was accepted");
    require(session->settle_read("unread-core-origin", id, read)
                && peer(session->store(), id).unread_count == 1
                && session->read_target(id) == later.message_id,
            "An older acknowledged operation erased or retried newer unread");
    std::ostringstream encoded;
    require(session->store().save_to_stream(encoded), "The negative cached-tail fixture could not serialize");
    auto gapped = encoded.str();
    const auto expected = std::string("\"last_message_id\":\"") + later.message_id + "\"";
    const auto position = gapped.find(expected);
    require(position != std::string::npos && gapped.find(expected, position + 1) == std::string::npos,
            "The cached-tail fixture did not identify one actual peer");
    gapped.replace(position, expected.size(), "\"last_message_id\":\"owned-unloaded-newer-tail\"");
    std::istringstream cached(gapped);
    require(session->store().load_from_stream(cached), "The negative cached-tail fixture could not load");
    require(!session->inbox_tail_loaded(id) && session->read_target(id).empty(),
            "An unloaded newer tail authorized automatic read");
    const auto restored = desktop->conversation_sync();
    require(restored.ok, "The real target baseline could not be restored");
    session->store().apply_sync(restored);
    require(session->inbox_tail_loaded(id) && session->read_target(id) == later.message_id,
            "The real loaded tail was not restored after the negative fixture");
    const auto acknowledged = desktop->mark_read_with_state(id, later.message_id);
    require(acknowledged.ok && session->settle_read("unread-core-origin", id, acknowledged)
                && peer(session->store(), id).unread_count == 0 && session->read_target(id).empty(),
            "Actual typed read did not settle the owning canonical session");
    require(other->end_current_session().ok && sender->end_current_session().ok
                && desktop->end_current_session().ok, "Owned unread credential cleanup failed");
    require(session->retire() && !session->settle_read("unread-core-origin", id, acknowledged),
            "A retired account accepted an old read acknowledgement");
    desktop->set_push_handler({});
    desktop->disconnect();
    sender->disconnect();
    other->disconnect();
    std::cout << "[ok] actual SDK/Core other-device full/partial unread and delayed typed ACK/new arrival\n";
}

void verify_notifications(const std::string& host, unsigned short port) {
    auto desktop = backend::make_backend("project");
    auto other = backend::make_backend("project");
    require(desktop->connect(host, port) && other->connect(host, port), "Notification SDK connection failed");
    const auto auth = desktop->login("alice", "alice_pw", "notification-core-desktop");
    require(auth.ok && other->login("alice", "alice_pw", "notification-core-other").ok,
            "Notification SDK authentication failed");
    auto session = accounts::AccountSession::adopt("notification-core", desktop, auth,
        snapshot(*desktop, "notification-owner"));
    require(session && session->owns_identity() && !session->notification_rules(),
            "A new account guessed accepted notification metadata");
    const auto original = desktop->notification_rules();
    require(original.ok && session->settle_notification_rules("notification-owner", original),
            "Actual notification snapshot could not settle its owner");
    auto failed = original;
    failed.ok = false;
    auto negative = original;
    negative.revision = -1;
    require(!session->settle_notification_rules("foreign-owner", original)
                && !session->settle_notification_rules("notification-owner", failed)
                && !session->settle_notification_rules("notification-owner", negative),
            "Foreign, failed or invalid-revision notification metadata was accepted");
    struct Inbox {
        std::mutex mutex;
        std::vector<std::pair<std::string, std::string>> events;
    };
    const auto inbox = std::make_shared<Inbox>();
    desktop->set_push_handler([inbox](const auto& type, const auto& envelope) {
        std::lock_guard lock(inbox->mutex);
        inbox->events.emplace_back(type, envelope);
    });
    backend::NotificationRulesUpdate update;
    update.revision = original.revision;
    update.category = "private";
    update.enabled = !original.categories.at("private");
    // Earlier real preference checks deliberately leave an explicit unmute.
    // Isolate category inheritance, then restore every owned private exception.
    update.clear_exceptions = true;
    const auto changed = other->notification_rules(update);
    require(changed.ok && changed.revision > original.revision, "Actual other-device policy update failed");
    std::string delivered;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (delivered.empty() && std::chrono::steady_clock::now() < deadline) {
        std::vector<std::pair<std::string, std::string>> events;
        {
            std::lock_guard lock(inbox->mutex);
            events.swap(inbox->events);
        }
        for (const auto& [type, envelope] : events) {
            if (type == "notification_rules_changed") {
                delivered = envelope;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    require(!delivered.empty(), "Actual private notification event did not reach the retained connection");
    auto foreign = delivered;
    auto position = foreign.find(auth.session_id);
    require(position != std::string::npos, "Private notification event omitted its session binding");
    foreign.replace(position, auth.session_id.size(), "foreign-notification-session");
    session->apply_background_push("notification_rules_changed", foreign);
    require(session->notification_rules()->revision == original.revision,
            "A foreign session changed private notification metadata");
    foreign = delivered;
    position = foreign.find(auth.user_id);
    require(position != std::string::npos, "Private notification event omitted its actor binding");
    foreign.replace(position, auth.user_id.size(), "foreign-notification-actor");
    session->apply_background_push("notification_rules_changed", foreign);
    require(session->notification_rules()->revision == original.revision,
            "A foreign actor changed private notification metadata");
    session->apply_background_push("notification_rules_changed", delivered);
    require(session->notification_rules()->revision == changed.revision
                && session->notification_rules()->categories == changed.categories
                && !session->settle_notification_rules("notification-owner", original),
            "A late GET replaced a newer private notification event");
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const auto policy = telegram_like::client::notifications::peer_mute_policy(
        session->notification_rules(), "conv_alice_bob", "private", 0, now);
    require(policy.known && policy.muted == !changed.categories.at("private"),
            "Retained effective policy ignored its actual category state");
    session->store().set_account_scope("different-store-scope");
    require(!session->notification_rules() && !session->settle_notification_rules("notification-owner", changed),
            "Notification metadata crossed canonical store scopes");
    session->store().set_account_scope("notification-owner");
    update.revision = changed.revision;
    update.enabled = original.categories.at("private");
    update.clear_exceptions = false;
    for (const auto& exception : original.exceptions) {
        if (exception.category == "private") {
            update.exceptions.push_back(exception);
        }
    }
    require(other->notification_rules(update).ok, "Owned notification policy cleanup failed");
    require(other->end_current_session().ok && desktop->end_current_session().ok,
            "Owned notification credential cleanup failed");
    require(session->retire() && !session->owns_identity() && !session->notification_rules()
                && !session->settle_notification_rules("notification-owner", changed),
            "Retired identity retained usable notification metadata");
    other->disconnect();
    std::cout << "[ok] real private notification snapshots/events, effective categories, stale/foreign/scope/retirement guards\n";
}

void run(const std::string& host, unsigned short port) {
    auto alice = backend::make_backend("project"), bob = backend::make_backend("project");
    require(alice && bob && alice->connect(host, port) && bob->connect(host, port),
            "The two owned account connections failed");
    const auto auth_a = alice->login("alice", "alice_pw", "runtime-core-alice");
    const auto auth_b = bob->login("bob", "bob_pw", "runtime-core-bob");
    require(auth_a.ok && auth_b.ok, "The actual accounts could not authenticate");
    const auto group = bob->create_group({auth_a.user_id}, "Runtime owned group", std::nullopt);
    require(group.ok, "The actual membership fixture could not create its owned group");
    auto root_a = snapshot(*alice, "runtime-origin/alice");
    auto root_b = snapshot(*bob, "runtime-origin/bob");
    auto a = accounts::AccountSession::adopt("origin/alice", alice, auth_a, root_a.fork_view());
    auto b = accounts::AccountSession::adopt("origin/bob", bob, auth_b, root_b.fork_view());
    require(a && b && a->valid() && b->valid(), "Accepted account adoption failed");
    require(!accounts::AccountSession::adopt({}, alice, auth_a, root_a.fork_view()),
            "An empty account key was accepted");
    require(!accounts::AccountSession::adopt("foreign", alice, auth_b, root_a.fork_view()),
            "A foreign credential was accepted for another provider");
    auto wrong_actor = auth_a;
    wrong_actor.user_id = auth_b.user_id;
    require(!accounts::AccountSession::adopt("wrong-actor", alice, wrong_actor, root_a.fork_view()),
            "A mismatched authoritative actor was accepted");
    auto wrong_store = root_b.fork_view();
    require(!accounts::AccountSession::adopt("wrong-store", alice, auth_a, std::move(wrong_store)),
            "Another account's canonical store was adopted");
    require(a->store().selected_conversation_id().empty() && !a->store().selected_read_active(),
            "The background canonical view reads a visible conversation");
    root_a = chat::ChatStore{};
    require(a->store().current_user_id() == auth_a.user_id && !a->store().conversation_view().empty(),
            "Detaching the active view destroyed the retained canonical account");

    struct Event { std::string type, envelope; };
    struct Inbox { std::mutex mutex; std::vector<Event> events; };
    const auto inbox = std::make_shared<Inbox>();
    alice->set_push_handler([inbox](const std::string& type, const std::string& envelope) {
        std::lock_guard lock(inbox->mutex);
        inbox->events.push_back({type, envelope});
    });
    const auto initial_unread = peer(a->store(), "conv_alice_bob").unread_count;
    const auto sent = bob->send_message("conv_alice_bob", "Real inactive account session delivery");
    require(sent.ok, "The other real account could not send a message");
    std::string delivered;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (delivered.empty() && std::chrono::steady_clock::now() < deadline) {
        std::vector<Event> events;
        {
            std::lock_guard lock(inbox->mutex);
            events.swap(inbox->events);
        }
        for (const auto& event : events) {
            if (event.type == "message_deliver" && event.envelope.find(sent.message_id) != std::string::npos) {
                delivered = event.envelope;
            }
            a->apply_background_push(event.type, event.envelope);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    require(!delivered.empty(), "The retained actual connection missed its inactive server push");
    const auto& received = peer(a->store(), "conv_alice_bob");
    require(received.unread_count == initial_unread + 1
                && std::count_if(received.messages.begin(), received.messages.end(), [&](const auto& message) {
                    return message.message_id == sent.message_id;
                }) == 1,
            "The retained canonical account lost or prematurely read its real incoming message");
    auto forged = delivered;
    const auto position = forged.find(auth_a.session_id);
    require(position != std::string::npos, "The actual push omitted its accepted credential binding");
    forged.replace(position, auth_a.session_id.size(), "foreign-owned-fixture-session");
    require(!a->accepts_push("message_deliver", forged)
                && !b->accepts_push("message_deliver", delivered)
                && !a->accepts_push("message_edited", delivered)
                && !a->accepts_push("message_deliver", "{"),
            "A foreign, malformed or mismatched account push was accepted");
    require(bob->remove_conversation_participant(group.conversation.conversation_id, auth_a.user_id).ok,
            "The actual group owner could not revoke its member");
    const auto revoked = [&] {
        const auto& peers = a->store().conversation_view();
        return std::none_of(peers.begin(), peers.end(), [&](const auto& value) {
            return value.conversation_id == group.conversation.conversation_id;
        });
    };
    const auto revoke_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!revoked() && std::chrono::steady_clock::now() < revoke_deadline) {
        std::vector<Event> events;
        {
            std::lock_guard lock(inbox->mutex);
            events.swap(inbox->events);
        }
        for (const auto& event : events) {
            a->apply_background_push(event.type, event.envelope);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    require(revoked(), "An inactive account retained a server-revoked conversation");
    require(peer(b->store(), group.conversation.conversation_id).conversation_id
                == group.conversation.conversation_id,
            "An account revocation removed another account's authoritative conversation");
    auto returned = a->fork_view();
    require(returned.current_user_id() == auth_a.user_id
                && peer(returned, "conv_alice_bob").unread_count == initial_unread + 1,
            "Returning to the retained account lost its canonical state");
    require(alice->profile_get().ok && bob->profile_get().ok, "Retaining a view disconnected an account");
    const auto local = a->store().add_pending_text_send("conv_alice_bob", "Retained portable completion");
    const auto intent = a->store().pending_text_send("conv_alice_bob", local);
    require(intent.has_value(), "The owned portable text intent is missing");
    const auto acknowledgement = alice->send_text_once(intent->conversation_id, intent->text, intent->request_id,
                                                       intent->options, intent->formatting);
    require(acknowledgement.ok, "The actual retained text send failed");
    require(!a->settle_text_send("foreign-origin", *intent, acknowledgement)
                && !b->settle_text_send(b->store().account_scope(), *intent, acknowledgement),
            "A foreign scope or account accepted a text completion");
    auto foreign_result = acknowledgement;
    foreign_result.request_id = "foreign-owned-operation";
    require(!a->settle_text_send(a->store().account_scope(), *intent, foreign_result),
            "A different operation replaced the retained pending intent");
    require(a->settle_text_send(a->store().account_scope(), *intent, acknowledgement)
                && !a->store().pending_text_send(intent->conversation_id, local)
                && !a->settle_text_send(a->store().account_scope(), *intent, acknowledgement),
            "Retained text completion was lost or applied more than once");
    const auto features = alice->account_features_get();
    require(features.ok && !a->settle_account_features("foreign-scope", features)
        && a->settle_account_features(a->store().account_scope(), features)
        && a->account_features() && a->account_features()->media_send_once_supported,
        "Accepted account capabilities lost their local identity binding");
    auto foreign_features = features;
    foreign_features.user_id = "u_bob";
    require(!a->settle_account_features(a->store().account_scope(), foreign_features),
        "Another actor replaced accepted send capabilities");
    const std::string body("Owned media\0bytes", 17);
    const auto media_local = a->store().add_pending_attachment_send("conv_alice_bob", "Retained media caption",
        "owned.bin", "application/octet-stream", body.size());
    const auto media_intent = a->store().pending_attachment_send("conv_alice_bob", media_local);
    require(media_intent.has_value(), "Retained media intent unavailable");
    const auto media_result = alice->send_attachment_once(media_intent->conversation_id, media_intent->text,
        media_intent->filename, media_intent->mime_type, body, media_intent->request_id, media_intent->options);
    require(media_result.ok && alice->fetch_attachment(media_result.attachment_id).content == body,
        "Actual retained media bytes failed");
    auto malformed_media = media_result;
    malformed_media.attachment_id.clear();
    require(!a->settle_attachment_send(a->store().account_scope(), *media_intent, malformed_media)
        && !b->settle_attachment_send(b->store().account_scope(), *media_intent, media_result)
        && !a->settle_attachment_send("foreign-scope", *media_intent, media_result),
        "Invalid media ACK or foreign scope/account settled a retained body");
    require(a->settle_attachment_send(a->store().account_scope(), *media_intent, media_result)
        && !a->store().pending_attachment_send(media_intent->conversation_id, media_local)
        && !a->settle_attachment_send(a->store().account_scope(), *media_intent, media_result),
        "Retained media settlement duplicated or retained the pending row");
    // Explicit generated PNG fixture; exercise the actual ordinary SDK/service.
    const unsigned char album_png[]{
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
        0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02,
        0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xb6, 0x0d, 0x24, 0x00, 0x00, 0x00,
        0x11, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xb8, 0xa3, 0x61, 0xf3,
        0x1f, 0x84, 0x19, 0x60, 0x0c, 0x00, 0x4f, 0xf4, 0x08, 0xfd, 0xa3, 0xac,
        0x5c, 0x36, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42,
        0x60, 0x82,
    };
    const std::string album_body(reinterpret_cast<const char*>(album_png), sizeof(album_png));
    const std::vector<backend::PhotoAlbumUploadPart> album_parts{
        {"one.png", album_body, "Retained album first", {}},
        {"two.png", album_body, "Retained album second", {}},
    };
    const auto album_intent = a->store().add_pending_photo_album_send("conv_alice_bob", album_parts);
    require(album_intent.has_value(), "Retained original album intent absent");
    const auto album_result = alice->send_photo_album_once(album_intent->conversation_id, album_parts,
        album_intent->request_id, album_intent->options);
    require(album_result.ok && album_result.messages.size() == 2
        && bob->fetch_attachment(album_result.messages[0].attachment_id).content == album_body,
        "Actual retained album send/recipient bytes failed");
    auto malformed_album = album_result;
    malformed_album.message_ids[1] = malformed_album.message_ids[0];
    require(!a->settle_photo_album_send(a->store().account_scope(), *album_intent, malformed_album)
        && !a->settle_photo_album_send("foreign-scope", *album_intent, album_result)
        && !b->settle_photo_album_send(b->store().account_scope(), *album_intent, album_result),
        "Foreign/malformed whole album completion applied");
    auto shared_album_view = a->fork_view();
    a->store().apply_sent_message(album_intent->conversation_id, album_result.messages[0]);
    a->store().apply_message_edited(album_intent->conversation_id, album_result.message_ids[0], "Current album edit");
    require(a->settle_photo_album_send(a->store().account_scope(), *album_intent, album_result)
        && !shared_album_view.pending_photo_album_send(album_intent->conversation_id,
            album_intent->parts[0].local_message_id)
        && !a->settle_photo_album_send(a->store().account_scope(), *album_intent, album_result),
        "Retained album settlement was partial, late or lost shared ownership");
    const auto& settled_album = peer(a->store(), album_intent->conversation_id).messages;
    const auto edited_album = std::find_if(settled_album.begin(), settled_album.end(), [&](const auto& message) {
        return message.message_id == album_result.message_ids[0];
    });
    require(edited_album != settled_album.end() && edited_album->text == "Current album edit",
        "Retained album completion overwrote a current canonical edit");
    alice->disconnect();
    require(!a->valid() && a->owns_local_identity() && a->account_features(),
        "A transient disconnection discarded owned local recovery capability metadata");
    const auto offline_local = a->store().add_pending_attachment_send("conv_alice_bob", "",
        "offline.bin", "application/octet-stream", 1);
    const auto offline_intent = a->store().pending_attachment_send("conv_alice_bob", offline_local);
    backend::MessageResult unavailable;
    unavailable.error_code = "transport_error";
    require(offline_intent && a->settle_attachment_send(a->store().account_scope(), *offline_intent, unavailable)
        && a->store().retry_pending_attachment_send("conv_alice_bob", offline_local),
        "Offline media failure could not preserve and retry its original local intent");
    const auto offline_album = a->store().add_pending_photo_album_send("conv_alice_bob", album_parts);
    backend::PhotoAlbumSendResult offline_album_result;
    offline_album_result.error_code = "transport_error";
    require(offline_album && a->settle_photo_album_send(a->store().account_scope(), *offline_album, offline_album_result)
        && a->store().retry_pending_photo_album_send(offline_album->conversation_id,
            offline_album->parts[1].local_message_id), "Offline whole album original retry was lost");
    alice->disconnect();
    require(alice->connect(host, port), "The owned rebound-provider fixture could not reconnect");
    const auto rebound = alice->login("bob", "bob_pw", "runtime-core-rebound");
    require(rebound.ok && !a->valid(), "A provider rebound to another actor kept the old runtime valid");
    require(a->retire() && alice->is_connected() && alice->profile_get().ok,
            "Retiring a stale owner disconnected another bound identity");
    require(!a->accepts_push("message_deliver", delivered) && !a->account_features() && !a->owns_local_identity(),
        "A retired account still accepts queued events or local capabilities");
    require(!a->settle_photo_album_send(a->store().account_scope(), *offline_album, offline_album_result),
        "Retired/rebound account accepted a queued album completion");
    require(b->retire() && !bob->is_connected() && alice->profile_get().ok,
            "Retiring one account stopped a different account transport");
    alice->disconnect();
    std::cout << "[ok] portable accepted account identity/canonical views, real inactive delivery/unread, "
                 "foreign queued-event isolation and selective transport retirement\n";
}
} // namespace
int main(int argc, char** argv) {
    try {
        require(argc == 3, "Expected owned host and port");
        run(argv[1], static_cast<unsigned short>(std::stoi(argv[2])));
        verify_authoritative_unread(argv[1], static_cast<unsigned short>(std::stoi(argv[2])));
        verify_preferences(argv[1], static_cast<unsigned short>(std::stoi(argv[2])));
        verify_notifications(argv[1], static_cast<unsigned short>(std::stoi(argv[2])));
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
