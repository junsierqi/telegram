#include "transport/control_plane_client.h"

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 4, "Expected owned port, case and optional GIF identifier");
        const int port = std::stoi(argv[1]);
        require(port > 0 && port <= 65535, "Invalid owned port");
        const std::string mode = argv[2];
        namespace backend = telegram_like::client::backend;
        telegram_like::client::transport::ControlPlaneClient client;
        require(client.connect("127.0.0.1", static_cast<unsigned short>(port))
            && client.login("alice", "alice_pw", "quick-reply-late-ack-sdk").ok, "Owner login failed");
        // Preserve the product's default per-RPC deadline rather than making
        // the injected delay fit a more permissive timeout.
        const std::string id = "local:37500000-0000-4000-8000-000000000001";
        backend::QuickReplyUpdate update;
        update.operation = mode == "create" ? backend::QuickReplyOperation::Create
                                           : backend::QuickReplyOperation::Append;
        update.revision = mode == "create" ? 1 : mode == "error" ? 1 : 2;
        update.name = mode == "create" ? "sdk_late_ack" : "";
        update.text = "second";
        if (mode == "gif") {
            update.text.clear();
            update.gif_id = argv[3];
        }
        if (mode == "rename") {
            update.operation = backend::QuickReplyOperation::Rename;
            update.name = "renamed_without_recovery";
        }
        const auto started = std::chrono::steady_clock::now();
        const auto reply = mode == "get" ? client.quick_reply(id) : client.quick_reply(id, update);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started).count();
        const bool success = mode == "normal" || mode == "append" || mode == "create"
            || mode == "gif" || mode == "newer";
        require(reply.ok == success, "Late-ACK success/failure did not match declared case");
        if (success) {
            require(reply.id == id && !reply.deleted && reply.premium, "Wrong canonical reply ownership/state");
            require(reply.revision == (mode == "create" ? 2 : mode == "newer" ? 4 : 3),
                "Wrong current canonical revision");
            require(reply.messages.size() == (mode == "create" ? 1 : 2), "Duplicate or missing append");
            if (mode == "newer") {
                require(reply.name == "newer_other_device", "Late ACK overwrote newer canonical state");
            }
            if (mode == "gif") {
                require(reply.messages.back().gif.has_value()
                    && reply.messages.back().gif->id != update.gif_id, "GIF did not use independent canonical copy");
            } else {
                require(reply.messages.back().text == "second", "Wrong appended text");
            }
        } else if (mode == "error") {
            require(reply.error_code == "quick_reply_conflict", "Definitive original error was hidden");
        } else {
            require(!reply.error_code.empty(), "Uncertain result did not retain failure");
        }
        require(elapsed < 7500, "More than one bounded recovery RPC was used");
        if (mode != "normal") {
            require(elapsed >= 2800, "Declared delay did not exercise original RPC deadline");
        }
        client.disconnect();
        std::cout << "[ok ] " << mode << " exact original ACK/current-state boundary elapsed_ms=" << elapsed << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[fail] " << error.what() << '\n';
        return 1;
    }
}
