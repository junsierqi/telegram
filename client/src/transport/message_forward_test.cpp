#include "backend/chat_backend.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
namespace backend = telegram_like::client::backend;
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 7, "Expected port, source, message, target, mode and caption flag");
        auto api = backend::make_backend();
        require(bool(api) && api->connect("127.0.0.1", static_cast<unsigned short>(std::stoi(argv[1]))),
                "Owned SDK connection failed");
        require(api->login("alice", "alice_pw", "forward-options-sdk").ok, "Owned SDK login failed");
        require(api->capabilities().message_forward_options, "Typed forward capability missing");
        const std::string mode = argv[5];
        const backend::MessageForwardOptions options{true, std::string(argv[6]) == "caption"};
        const auto first = api->forward_message_with_options(argv[2], argv[3], argv[4], options);
        if (mode == "basic") {
            require(first.ok && !first.replayed && !first.request_id.empty(), "Typed initial forward failed");
        } else {
            require(!first.ok && (first.error_code == "bad_response" || first.error_code == "transport_error"),
                    "Corrupt or lost forwarding acknowledgement was accepted");
        }
        const auto second = api->forward_message_with_options(argv[2], argv[3], argv[4], options);
        require(second.ok && !second.message_id.empty() && !second.request_id.empty(), "Typed forwarding retry failed");
        require(second.forwarded_from_name.empty() && second.forwarded_from_message_id.empty()
                    && second.forwarded_from_sender_user_id.empty() && second.forwarded_from_conversation_id.empty(),
                "Hidden forward retained public provenance");
        if (mode == "basic") {
            require(!second.replayed && second.message_id != first.message_id && second.request_id != first.request_id,
                    "Intentional repeat reused completed forward intent");
        } else {
            require(second.replayed, "Uncertain forward did not replay the committed copy");
        }
        if (options.drop_media_captions) {
            require(!second.attachment_id.empty(), "Caption removal lost media");
            if (mode == "edited-caption") {
                require(second.text == "Caption edited on another device" && second.formatting.empty(),
                        "Replay did not resolve the current authorized edited copy");
            } else {
                require(second.text.empty() && second.formatting.empty(), "Caption removal retained caption content");
            }
        }
        const auto invalid = api->forward_message_with_options(argv[2], argv[3], argv[4], {false, true});
        require(!invalid.ok && invalid.error_code == "invalid_input_payload", "Invalid option combination accepted");
        api->disconnect();
        std::cout << "Actual static SDK forward options and immutable intent passed " << mode << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Forward SDK failed: " << error.what() << '\n';
        return 1;
    }
}
