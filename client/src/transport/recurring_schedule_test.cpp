#include "backend/message_send_options.h"
#include "chat/chat_store.h"
#include "transport/control_plane_client.h"
#include "transport/request_messages.h"
#include "transport/response_messages.h"
#include "transport/schedule_codec.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace {
namespace backend = telegram_like::client::backend;
namespace chat = telegram_like::client::chat;
namespace transport = telegram_like::client::transport;
using transport::ControlPlaneClient;
constexpr auto peer = "conv_alice_bob";
constexpr std::array periods{86400, 604800, 1209600, 2592000, 7862400, 15724800, 31536000};

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

template <typename Predicate> bool wait(Predicate predicate) {
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!predicate() && std::chrono::steady_clock::now() < limit) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return predicate();
}

transport::JsonObject read_json(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    std::ostringstream bytes;
    bytes << input.rdbuf();
    transport::JsonValue value;
    require(input.good() || input.eof(), "Owned JSON input unavailable");
    require(transport::JsonParser(bytes.str()).parse(value) && value.is_object(), "Owned JSON input malformed");
    return *value.as_object();
}

long long number(const transport::JsonObject& object, const char* key) {
    const auto* value = transport::find_member(object, key);
    require(value != nullptr, "Owned numeric input missing");
    const auto* result = std::get_if<double>(&value->storage);
    require(result != nullptr && std::isfinite(*result), "Owned numeric input invalid");
    return static_cast<long long>(*result);
}

std::string file_bytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    require(input.good(), "Owned media fixture unavailable");
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

void write_json(const std::filesystem::path& path, const std::string& json) {
    auto temporary = path;
    temporary += ".tmp";
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        output << json << '\n';
        require(output.good(), "Owned evidence write failed");
    }
    std::filesystem::rename(temporary, path);
}

void command(const std::filesystem::path& directory, const std::string& name, long long now) {
    write_json(directory / (name + "-request.json"), "{\"now_ms\":" + std::to_string(now) + "}");
    require(wait([&] { return std::filesystem::exists(directory / (name + "-done.json")); }),
            "Owned service control did not complete");
    const auto result = read_json(directory / (name + "-done.json"));
    require(transport::string_or_empty(result, "error").empty(), "Owned service control failed");
}

void login(ControlPlaneClient& client, const std::string& host, unsigned short port, const std::string& user,
           const std::string& device) {
    require(client.connect(host, port) && client.login(user, user + "_pw", device).ok, "Actual SDK login failed");
}

backend::ScheduledMessagesResult queue(ControlPlaneClient& client) {
    auto value = client.list_scheduled_messages(peer);
    require(value.ok && value.conversation_id == peer, "Actual scheduled queue request failed");
    return value;
}

backend::SyncedMessage by_text(const backend::ScheduledMessagesResult& value, const std::string& text) {
    for (const auto& item : value.messages) {
        if (item.text == text) {
            return item;
        }
    }
    throw std::runtime_error("Expected actual scheduled record missing");
}

bool same_formatting(const backend::TextFormatting& left, const backend::TextFormatting& right) {
    return left.spans.size() == right.spans.size() && left.blocks.size() == right.blocks.size() &&
           std::equal(left.spans.begin(), left.spans.end(), right.spans.begin(),
                      [](const auto& a, const auto& b) {
                          return a.offset == b.offset && a.length == b.length && a.tags == b.tags;
                      }) &&
           std::equal(left.blocks.begin(), left.blocks.end(), right.blocks.begin(), [](const auto& a, const auto& b) {
               return a.position == b.position && a.length == b.length && a.tag == b.tag && a.quote_id == b.quote_id;
           });
}

void unit_checks() {
    backend::MessageSendOptions options;
    require(options.is_default() && backend::valid_message_send_options(options), "Legacy defaults changed");
    for (int period : periods) {
        options = {{}, true, 4102444800000LL, period};
        require(backend::valid_message_send_options(options) && !options.is_default(), "Production interval rejected");
        options.scheduled_at_ms = 0;
        require(!backend::valid_message_send_options(options), "Repeat without scheduled intent accepted");
    }
    for (int period : {-1, 1, 60, 300, 86399, 31536001}) {
        require(!backend::valid_schedule_repeat_period(period), "Unsupported production interval accepted");
    }
    for (const auto& raw : {"true", "false", "null", "\"86400\"", "86400.5", "12345", "-1", "[]", "{}", "1e20"}) {
        const auto json =
            std::string("{\"type\":\"message_deliver\",\"payload\":{\"schedule_repeat_period\":") + raw + "}}";
        require(!transport::parse_response_json(json), "Malformed typed schedule metadata accepted");
    }
    const auto decoded =
        transport::parse_response_json(R"({"type":"message_deliver","payload":{"schedule_repeat_period":86400}})");
    require(decoded && std::get<transport::MessageDeliverPayload>(decoded->payload).schedule_repeat_period == 86400,
            "Typed response dropped interval");
    transport::MessageSendRequestMessage request;
    require(transport::serialize_request(request).find("schedule_repeat_period") == std::string::npos,
            "Legacy request bytes acquired a new default field");
    request.schedule_repeat_period = 86400;
    require(transport::serialize_request(request).find("\"schedule_repeat_period\":86400") != std::string::npos,
            "Typed request dropped interval");
    chat::ChatStore store;
    store.set_account_scope("recurring-cache");
    store.set_current_user("u_alice");
    std::istringstream old_cache(
        R"({"account_scope":"recurring-cache","current_user_id":"u_alice","conversations":[{"conversation_id":"peer","messages":[{"message_id":"old","sender_user_id":"u_alice","text":"legacy","scheduled":true,"scheduled_at_ms":4102444800000}]}]})");
    require(store.load_from_stream(old_cache), "Legacy cache rejected missing interval");
    store.set_selected_conversation("peer");
    require(store.selected_conversation() &&
                store.selected_conversation()->messages.front().schedule_repeat_period == 0,
            "Legacy cache invented recurrence");
    std::istringstream malformed(
        R"({"account_scope":"recurring-cache","conversations":[{"messages":[{"schedule_repeat_period":true}]}]})");
    std::string error;
    require(!store.load_from_stream(malformed, &error) && error == "invalid_schedule_repeat_period" &&
                store.selected_conversation()->messages.front().message_id == "old",
            "Malformed recurrence cache changed last-good data");
    std::cout << "Strict recurring options/typed wire/legacy cache/malformed metadata checks passed\n";
}

void seed(const std::string& host, unsigned short port, const std::filesystem::path& directory) {
    std::atomic<int> owner_events{0}, owner_rows{0}, bob_deliveries{0}, privacy_errors{0};
    ControlPlaneClient alice, observer, bob;
    observer.set_push_handler([&](const std::string& type, const std::string& envelope) {
        if (type == "scheduled_messages_response") {
            transport::JsonValue value;
            if (transport::JsonParser(envelope).parse(value) && value.is_object()) {
                const auto* payload = transport::find_member(*value.as_object(), "payload");
                if (payload && payload->is_object()) {
                    owner_rows = static_cast<int>(transport::array_size(*payload->as_object(), "messages"));
                    ++owner_events;
                }
            }
        }
    });
    bob.set_push_handler([&](const std::string& type, const std::string&) {
        if (type == "scheduled_messages_response") {
            ++privacy_errors;
        } else if (type == "message_deliver") {
            ++bob_deliveries;
        }
    });
    login(alice, host, port, "alice", "recurring-seed");
    login(observer, host, port, "alice", "recurring-owner-observer");
    login(bob, host, port, "bob", "recurring-bob-observer");
    const auto features = alice.account_features_get();
    require(features.ok && features.premium && features.scheduled_repeats_supported,
            "Real service capability/grant missing");
    const auto plan = read_json(directory / "plan.json");
    const auto due = number(plan, "due_ms");
    const backend::MessageSendOptions daily{"msg_1", true, due, 86400};
    require(bob.send_text_once(peer, "Denied repeat", "denied-recurring", daily).error_code ==
                "schedule_repeat_premium_required",
            "Server Premium authority bypassed");
    backend::TextFormatting formatting;
    formatting.spans.push_back({0, 9, "**"});
    for (int period : periods) {
        auto options = daily;
        options.schedule_repeat_period = period;
        const auto text = "Recurring period " + std::to_string(period);
        const auto key = "repeat-seed-" + std::to_string(period);
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        const auto sent = alice.send_text_once(peer, text, key, options, formatting);
        require(sent.ok && sent.scheduled && sent.silent && sent.schedule_repeat_period == period &&
                    sent.scheduled_at_ms == due && sent.reply_to_message_id == "msg_1" &&
                    sent.formatting.spans.size() == 1,
                "Actual recurring text lost intent");
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        const auto repeated = alice.send_text_once(peer, text, key, options, formatting);
        if (!repeated.ok) {
            throw std::runtime_error("Recurring retry RPC failed: " + repeated.error_code + ": " +
                                     repeated.error_message);
        }
        require(repeated.ok && repeated.message_id == sent.message_id && repeated.replayed,
                "Recurring text retry duplicated intent");
        options.schedule_repeat_period = period == 86400 ? 604800 : 86400;
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        require(alice.send_text_once(peer, text, key, options, formatting).error_code == "invalid_input_payload",
                "Operation key accepted a different repeat period");
    }
    const auto body = file_bytes(directory / "animation.mp4");
    backend::TextFormatting caption;
    caption.spans.push_back({0, 6, "**"});
    const auto file = alice.send_attachment_chunked_with_options(peer, "Review recurring file", "recurring-file.txt",
                                                                 "text/plain", "Actual recurring file bytes", daily);
    require(file.ok && file.scheduled && file.schedule_repeat_period == 86400 && !file.attachment_id.empty(),
            "Actual recurring configured file failed");
    const telegram_like::client::media::DocumentMedia animation{
        telegram_like::client::media::DocumentMediaKind::Animation, 64, 32, 1000};
    const auto media = alice.send_configured_attachment(peer, "Review recurring animation", "recurring-animation.mp4",
                                                        "video/mp4", body, daily, caption, {}, 256 * 1024, &animation);
    require(media.ok && media.scheduled && media.schedule_repeat_period == 86400 && media.document_media == animation,
            "Actual recurring animation failed");
    require(!bob.fetch_attachment(file.attachment_id).ok && !bob.fetch_attachment(media.attachment_id).ok,
            "Private queued attachment leaked");
    require(queue(alice).messages.size() == 9 && queue(bob).messages.empty(), "Seed queue owner/count invalid");
    require(wait([&] { return owner_events == 9 && owner_rows == 9; }) && bob_deliveries == 0 && privacy_errors == 0,
            "Actual owner snapshots were lost/duplicated or leaked");
    ControlPlaneClient old;
    login(old, host, port, "alice", "recurring-old-server");
    require(old.send_text_once(peer, "Must not downgrade", "old-repeat", daily).error_code == "unsupported_provider",
            "Missing old-server capability silently downgraded a text");
    int progress = 0;
    require(old.send_attachment_chunked_with_options(
                   peer, "No upload", "old.txt", "text/plain", "bytes", daily, std::nullopt,
                   [&](auto, auto) {
                       ++progress;
                   }).error_code == "unsupported_provider" &&
                progress == 0,
            "Old server accepted recurring upload mutation");
    ControlPlaneClient malformed;
    login(malformed, host, port, "alice", "recurring-malformed");
    require(malformed.list_scheduled_messages(peer).error_code == "bad_response", "Malformed live period was accepted");
    std::ostringstream proof;
    proof << "{\"queue\":9,\"owner_events\":" << owner_events.load()
          << ",\"file_id\":" << std::quoted(file.attachment_id)
          << ",\"animation_id\":" << std::quoted(media.attachment_id) << '}';
    write_json(directory / "seed.json", proof.str());
}

void restore(const std::string& host, unsigned short port, const std::filesystem::path& directory) {
    std::atomic<int> bob_deliveries{0}, privacy_errors{0};
    std::mutex private_mutex;
    std::set<std::string> private_deletions;
    ControlPlaneClient alice, bob;
    bob.set_push_handler([&](const std::string& type, const std::string& envelope) {
        transport::JsonValue value;
        if (!transport::JsonParser(envelope).parse(value) || !value.is_object()) {
            return;
        }
        const auto* payload = transport::find_member(*value.as_object(), "payload");
        if (!payload || !payload->is_object()) {
            return;
        }
        const auto& fields = *payload->as_object();
        if (type == "scheduled_messages_response" || transport::read_schedule_repeat_period(fields).value_or(-1) != 0) {
            ++privacy_errors;
        }
        if (type == "message_deliver") {
            ++bob_deliveries;
        }
        if (type == "message_deleted") {
            std::lock_guard lock(private_mutex);
            if (private_deletions.contains(transport::string_or_empty(fields, "message_id"))) {
                ++privacy_errors;
            }
        }
    });
    login(alice, host, port, "alice", "recurring-restore");
    login(bob, host, port, "bob", "recurring-bob-restore");
    const auto plan = read_json(directory / "plan.json");
    const auto release = number(plan, "release_ms");
    const auto final_tick = number(plan, "final_tick_ms");
    const auto before = queue(alice);
    require(before.messages.size() == 9 && queue(bob).messages.empty(), "Process restart lost owner queue");
    const auto file = by_text(before, "Review recurring file");
    const auto animation = by_text(before, "Review recurring animation");
    require(!bob.fetch_attachment(file.attachment_id).ok, "Restart leaked a queued attachment");
    command(directory, "release", release);
    require(number(read_json(directory / "release-done.json"), "delivered") == 9,
            "Due tick duplicated/missed occurrences");
    const auto after = queue(alice);
    require(after.messages.size() == 9 && wait([&] { return bob_deliveries == 9; }),
            "Actual repeat delivery/push missing");
    for (const auto& old : before.messages) {
        const auto next = by_text(after, old.text);
        require(next.message_id != old.message_id && next.schedule_repeat_period == old.schedule_repeat_period &&
                    next.scheduled_at_ms == release + old.schedule_repeat_period * 1000LL &&
                    next.attachment_id == old.attachment_id && next.document_media == old.document_media &&
                    next.reply_to_message_id == old.reply_to_message_id && next.silent == old.silent &&
                    same_formatting(next.formatting, old.formatting),
                "Restored delivery lost content/metadata, reused an ID or caught up from stale due time");
    }
    require(bob.fetch_attachment(file.attachment_id).content == "Actual recurring file bytes" &&
                bob.fetch_attachment(animation.attachment_id).content == file_bytes(directory / "animation.mp4"),
            "Real delivered attachment bytes changed after restart");
    backend::MessageSendOptions original{"msg_1", true, number(plan, "due_ms"), 86400};
    backend::TextFormatting formatting;
    formatting.spans.push_back({0, 9, "**"});
    const auto replay = alice.send_text_once(peer, "Recurring period 86400", "repeat-seed-86400", original, formatting);
    require(replay.ok && replay.replayed && !replay.scheduled && queue(alice).messages.size() == 9,
            "Replay after process restart/delivery created another series");
    auto current = by_text(after, "Review recurring file");
    require(alice.send_pending_message_now(peer, current.message_id).ok, "Recurring Send Now failed");
    current = by_text(queue(alice), current.text);
    require(current.scheduled_at_ms == release + 86400000 &&
                current.message_id != by_text(after, current.text).message_id,
            "Send Now lost the next occurrence or anchored it to old due time");
    current = by_text(queue(alice), "Recurring period 604800");
    require(alice.reschedule_pending_message(peer, current.message_id, release + 7200000).schedule_repeat_period ==
                604800,
            "Legacy reschedule cleared recurrence");
    require(alice.reschedule_pending_message(peer, current.message_id, release + 7200001, 0).schedule_repeat_period ==
                0,
            "Explicit Never did not disable repetition");
    require(alice.send_pending_message_now(peer, current.message_id).ok && queue(alice).messages.size() == 8,
            "Disabled recurrence created another occurrence");
    current = by_text(queue(alice), "Recurring period 86400");
    require(
        alice.reschedule_pending_message(peer, current.message_id, release + 7200000, 604800).schedule_repeat_period ==
            604800,
        "Explicit repeat period edit failed");
    const auto remove = queue(alice);
    require(!bob.delete_message(peer, remove.messages.front().message_id).ok && queue(alice).messages.size() == 8,
            "Foreign actor changed private schedule");
    {
        std::lock_guard lock(private_mutex);
        for (const auto& row : remove.messages) {
            private_deletions.insert(row.message_id);
        }
    }
    for (const auto& row : remove.messages) {
        require(alice.delete_message(peer, row.message_id).ok, "Queued recurring cancellation failed");
    }
    command(directory, "final-tick", final_tick);
    require(number(read_json(directory / "final-tick-done.json"), "delivered") == 0 && queue(alice).messages.empty(),
            "Deleted recurring jobs reappeared from heap/restart state");
    backend::MessageSendOptions future{{}, false, final_tick + 3600000, 86400};
    const auto final = alice.send_text_once(peer, "Revoke final once", "revoke-final", future);
    const auto clear = alice.send_text_once(peer, "Revoke clear repeat", "revoke-clear", future);
    require(final.ok && clear.ok, "Owned revocation fixture did not schedule");
    command(directory, "revoke", final_tick);
    require(!alice.account_features_get().premium, "Service revocation not visible");
    require(alice.send_pending_message_now(peer, final.message_id).ok,
            "Accepted final occurrence was lost after revocation");
    const auto disabled = alice.reschedule_pending_message(peer, clear.message_id, final_tick + 7200000, 0);
    require(disabled.ok && disabled.schedule_repeat_period == 0 &&
                alice.send_pending_message_now(peer, clear.message_id).ok,
            "Revoked account could not turn off an accepted repeat");
    require(alice.send_text_once(peer, "Denied after revoke", "revoked-new", future).error_code ==
                "schedule_repeat_premium_required",
            "Revoked account created another series");
    require(queue(alice).messages.empty() && wait([&] { return bob_deliveries == 13; }) && privacy_errors == 0,
            "Final delivery count, owner queue or recipient privacy failed");
    write_json(directory / "restore.json",
               "{\"initial_queue\":9,\"delivered\":13,\"final_queue\":0,\"privacy_errors\":0}");
}
} // namespace

int main(int argc, char** argv) {
    try {
        unit_checks();
        if (argc != 1) {
            require(argc == 5, "Expected host port seed|restore owned-evidence-directory");
            const auto port = static_cast<unsigned short>(std::stoi(argv[2]));
            const std::filesystem::path directory(argv[4]);
            require(std::filesystem::is_directory(directory), "Owned evidence directory missing");
            if (std::string(argv[3]) == "seed") {
                seed(argv[1], port, directory);
            } else {
                require(std::string(argv[3]) == "restore", "Unknown owned process phase");
                restore(argv[1], port, directory);
            }
            std::cout << "Actual recurring schedule Core SDK process phase " << argv[3] << " passed\n";
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
