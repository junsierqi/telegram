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
        const bool checklist = mode.starts_with("checklist");
        const bool poll = mode.starts_with("poll");
        const bool initial_success = mode == "basic" || mode == "checklist" || mode == "poll" || mode == "poll-media";
        const backend::MessageForwardOptions options{true, std::string(argv[6]) == "caption"};
        const auto first = api->forward_message_with_options(argv[2], argv[3], argv[4], options);
        if (initial_success) {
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
        if (initial_success) {
            require(!second.replayed && second.message_id != first.message_id && second.request_id != first.request_id,
                    "Intentional repeat reused completed forward intent");
        } else {
            require(second.replayed, "Uncertain forward did not replay the committed copy");
        }
        if (options.drop_media_captions && !poll) {
            require(!second.attachment_id.empty(), "Caption removal lost media");
            if (mode == "edited-caption") {
                require(second.text == "Caption edited on another device" && second.formatting.empty(),
                        "Replay did not resolve the current authorized edited copy");
            } else {
                require(second.text.empty() && second.formatting.empty(), "Caption removal retained caption content");
            }
        }
        if (poll) {
            require(second.poll.has_value(), "Forwarding downgraded structured poll to text");
            const auto& data = *second.poll;
            require(data.options.size() == 2 && data.options[0].text == "A" && data.options[1].text == "B"
                        && data.can_close == false && !data.closed && !data.multiple_choice,
                    "Typed poll lost options or original creator authority");
            require(second.text == "SDK shared poll", "Forwarding media caption flags erased the poll question");
            if (mode == "poll-edited") {
                require(data.revision == 2 && data.total_voters == 1 && data.options[1].vote_count == 1,
                        "Poll replay lost current canonical edited state");
            } else {
                require(data.revision == 1 && data.total_voters == 0, "Poll forwarding reset or invented votes");
            }
            if (mode == "poll-media") {
                require(!second.attachment_id.empty(), "Poll forwarding lost question media");
            }
        }
        if (checklist) {
            require(second.checklist.has_value(), "Forwarding downgraded structured checklist to text");
            const auto& data = *second.checklist;
            require(data.tasks.size() == 2 && data.allow_mark && !data.allow_add,
                    "Forwarded checklist lost tasks or collaboration flags");
            require(data.tasks[0].id == 1 && data.tasks[0].text == "Build"
                        && data.tasks[0].done_by == "u_alice" && data.tasks[0].done_at_ms > 0
                        && data.tasks[1].id == 2 && data.tasks[1].text == "Test",
                    "Forwarded checklist lost stable task IDs, content or completion");
            if (mode == "checklist-edited") {
                require(data.revision == 2 && data.tasks[1].done_by == "u_alice" && data.tasks[1].done_at_ms > 0,
                        "Forward replay did not project the current edited checklist copy");
            } else {
                require(data.revision == 1 && data.tasks[1].done_at_ms == 0,
                        "Forwarded checklist did not start an independent revision");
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
