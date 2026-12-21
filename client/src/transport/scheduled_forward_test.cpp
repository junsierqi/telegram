#include "chat/chat_store.h"
#include "transport/control_plane_client.h"

#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
namespace backend = telegram_like::client::backend;
namespace chat = telegram_like::client::chat;
namespace transport = telegram_like::client::transport;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::string snapshot(const chat::ChatStore& store) {
    std::ostringstream output;
    require(store.save_to_stream(output), "Owned scheduled snapshot serialization failed");
    return output.str();
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 8, "Expected owned port/source/message/target/date/case/cache path");
        const int port = std::stoi(argv[1]);
        require(port > 0 && port <= 65535, "Invalid owned scheduled service port");
        const std::string source = argv[2], message = argv[3], target = argv[4], mode = argv[6];
        const auto due = std::stoll(argv[5]);
        const std::string cache = argv[7];
        require(mode == "text" || mode == "quiet-text" || mode == "photo" || mode == "caption"
            || mode == "lost-ack" || mode == "lost-after-due" || mode == "rescheduled" || mode == "removed"
            || mode == "target-revoked" || mode == "changed-intent" || mode == "old-capability"
            || mode == "malformed-temporal", "Unknown scheduled SDK scenario");
        transport::ControlPlaneClient client;
        require(client.connect("127.0.0.1", static_cast<unsigned short>(port))
            && client.login("alice", "alice_pw", "scheduled-original-sdk").ok, "Owned scheduled login failed");
        backend::MessageForwardOptions options;
        options.silent = mode == "quiet-text" || mode == "caption";
        options.drop_author = options.drop_media_captions = mode == "caption";
        options.scheduled_at_ms = due;
        require(options.valid() && due > 0, "Invalid scheduled fixture time");
        for (const auto invalid : {-1LL, 253402300800000LL}) {
            auto bad = options;
            bad.scheduled_at_ms = invalid;
            const auto rejected = client.forward_message_once(source, message, target, "scheduled.invalid.sdk", bad);
            require(!rejected.ok && rejected.error_code == "invalid_input_payload",
                "Invalid typed date reached scheduled dispatch");
        }
        if (mode == "old-capability") {
            const auto rejected = client.forward_message_once(source, message, target,
                "scheduled.old-capability.sdk", options);
            require(!rejected.ok && rejected.error_code == "unsupported_provider",
                "Older provider silently sent a scheduled original immediately");
            std::cout << "[ok] older scheduled feature refused before forwarding\n";
            return 0;
        }
        const auto sync = client.conversation_sync();
        require(sync.ok, "Owned scheduled source synchronization failed");
        chat::ChatStore store;
        store.set_account_scope("owned-scheduled-sdk");
        store.set_current_user("u_alice");
        store.apply_sync(sync);
        const auto original = store.add_pending_message_forward(source, message, target, options);
        require(original && store.save_to_file(cache) && store.save_to_file(cache + ".original"),
            "Original scheduled admission/cache failed");
        auto receipt = client.forward_message_once(source, message, target, original->request_id, original->options);
        const bool unknown = mode == "lost-ack" || mode == "lost-after-due" || mode == "malformed-temporal";
        if (unknown) {
            require(!receipt.ok && receipt.error_code == (mode == "malformed-temporal" ? "bad_response" : "transport_error"),
                "Declared original ACK uncertainty was not observed");
            require(store.fail_pending_message_forward(*original, receipt.error_code)
                && store.save_to_file(cache) && store.save_to_file(cache + ".failed"),
                "Uncertain scheduled original was not retained");
            chat::ChatStore restored;
            restored.set_account_scope("owned-scheduled-sdk");
            restored.set_current_user("u_alice");
            require(restored.load_from_file(cache)
                && restored.retry_pending_message_forward(target, original->local_message_id) == original,
                "Scheduled restart/retry changed original date/key/options");
            store = std::move(restored);
            receipt = client.forward_message_once(source, message, target, original->request_id, original->options);
            require(receipt.ok && receipt.replayed, "Original scheduled retry did not resolve actual receipt");
        } else {
            require(receipt.ok && receipt.scheduled && receipt.scheduled_at_ms == due && !receipt.replayed,
                "Initial scheduled scalar was not queued at requested time");
        }
        if (mode == "rescheduled" || mode == "removed" || mode == "target-revoked") {
            transport::ControlPlaneClient other;
            require(other.connect("127.0.0.1", static_cast<unsigned short>(port))
                && other.login("alice", "alice_pw", "scheduled-original-other-device").ok,
                "Owned second scheduled device login failed");
            if (mode == "rescheduled") {
                require(other.reschedule_pending_message(target, receipt.message_id, due + 10000).ok,
                    "Actual other-device reschedule failed");
            } else if (mode == "removed") {
                require(other.delete_message(target, receipt.message_id).ok, "Actual scheduled deletion failed");
            } else {
                require(other.leave_conversation(target, true).ok, "Actual target membership removal failed");
            }
            receipt = client.forward_message_once(source, message, target, original->request_id, original->options);
            if (mode == "removed" || mode == "target-revoked") {
                require(!receipt.ok && (receipt.error_code == "message_already_deleted"
                    || receipt.error_code == "conversation_access_denied"), "Removed/revoked scheduled replay succeeded");
                require(store.fail_pending_message_forward(*original, receipt.error_code) && store.save_to_file(cache),
                    "Rejected scheduled replay lost its original");
                std::cout << "[ok] current scheduled removal/authority remains failure\n";
                return 0;
            }
            require(receipt.ok && receipt.replayed && receipt.scheduled_at_ms == due + 10000,
                "Replay returned stale original schedule instead of current copy");
        }
        if (mode == "changed-intent") {
            auto changed = options;
            ++changed.scheduled_at_ms;
            const auto conflict = client.forward_message_once(source, message, target, original->request_id, changed);
            require(!conflict.ok && conflict.error_code == "invalid_input_payload",
                "Original scheduled identity accepted a changed time");
            receipt = client.forward_message_once(source, message, target, original->request_id, original->options);
            require(receipt.ok && receipt.replayed && receipt.scheduled_at_ms == due,
                "Changed-time refusal rewrote original receipt");
        }
        if (mode == "lost-after-due") {
            require(!receipt.scheduled && !receipt.scheduled_at_ms,
                "Late original receipt did not resolve actually released canonical copy");
        }
        const auto retained = snapshot(store);
        auto wrong = receipt;
        wrong.request_id = "foreign-scheduled-original";
        require(!store.resolve_pending_message_forward(*original, wrong) && snapshot(store) == retained,
            "Foreign scheduled receipt changed protected original");
        require(store.resolve_pending_message_forward(*original, receipt)
            && !store.pending_message_forward(target, original->local_message_id) && store.save_to_file(cache),
            "Current scheduled canonical receipt failed Core settlement");
        std::cout << "[ok] original scheduled SDK/Core " << mode << " exact receipt/current time/cache\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "scheduled original: " << error.what() << '\n';
        return 1;
    }
}
