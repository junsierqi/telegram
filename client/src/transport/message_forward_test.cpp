#include "backend/chat_backend.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace backend = telegram_like::client::backend;
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void caller_owned_forward(char** argv) {
    const std::string mode = argv[5];
    const std::string flag = argv[6];
    const std::string key = argv[7];
    require(mode.starts_with("caller-"), "Unknown owned caller mode");
    require(flag == "default" || flag == "names" || flag == "caption", "Unknown owned options");
    const backend::MessageForwardOptions options{flag != "default", flag == "caption"};
    auto api = backend::make_backend();
    require(api && api->connect("127.0.0.1", static_cast<unsigned short>(std::stoi(argv[1]))),
        "Owned caller SDK connection failed");
    require(api->login("alice", "alice_pw", "forward-once-" + mode).ok, "Owned caller login failed");
    const auto fallback = api->backend::ChatBackend::forward_message_once(argv[2], argv[3], argv[4], key, options);
    require(!fallback.ok && fallback.error_code == "unsupported_provider", "Optional default claimed support");
    backend::MessageResult result;
    if (mode == "caller-invalid") {
        for (const auto& invalid : std::vector<std::string>{"", std::string(129, 'x'), "with space",
                "-prefix", std::string("a\0b", 3)}) {
            result = api->forward_message_once(argv[2], argv[3], argv[4], invalid, options);
            require(!result.ok && result.error_code == "invalid_input_payload", "Invalid caller key reached send");
        }
        for (const auto& invalid : std::vector<std::string>{"", std::string(257, 'x'), std::string("a\0b", 3)}) {
            result = api->forward_message_once(invalid, argv[3], argv[4], key, options);
            require(!result.ok && result.error_code == "invalid_input_payload", "Invalid caller source accepted");
        }
        result = api->forward_message_once(argv[2], argv[3], argv[4], key, {false, true});
        require(!result.ok && result.error_code == "invalid_input_payload", "Invalid caller flags accepted");
    } else if (mode == "caller-interleave") {
        const auto uncertain = api->forward_message_with_options(argv[2], argv[3], argv[4], options);
        require(!uncertain.ok, "Legacy reply-loss control did not lose its result");
        const auto explicit_copy = api->forward_message_once(argv[2], argv[3], argv[4], key, options);
        require(explicit_copy.ok && !explicit_copy.replayed && explicit_copy.request_id == key,
            "Explicit operation did not keep its own original key");
        const auto legacy = api->forward_message_with_options(argv[2], argv[3], argv[4], options);
        require(legacy.ok && legacy.replayed && legacy.request_id != key
            && legacy.message_id != explicit_copy.message_id, "Explicit operation cleared the uncertain legacy key");
        result = api->forward_message_once(argv[2], argv[3], argv[4], key, options);
        require(result.ok && result.replayed && result.message_id == explicit_copy.message_id,
            "Legacy recovery changed the explicit original copy");
    } else {
        result = api->forward_message_once(argv[2], argv[3], argv[4], key, options);
        if (mode == "caller-lost") {
            require(!result.ok && (result.error_code == "transport_error" || result.error_code == "bad_response"),
                "Lost or corrupted explicit result was accepted");
        } else if (mode == "caller-error") {
            require(!result.ok && !result.error_code.empty(), "Owned authority/intent rejection was accepted");
        } else {
            require(result.ok && result.request_id == key && !result.message_id.empty(),
                "Caller original identity was not confirmed");
            if (mode == "caller-fresh") {
                require(!result.replayed, "New caller identity replayed another copy");
            } else if (mode == "caller-replay" || mode == "caller-edited") {
                require(result.replayed, "Original caller identity created a second copy");
            } else {
                require(mode.starts_with("caller-concurrent-"), "Unknown caller success mode");
            }
            if (mode == "caller-edited") {
                require(result.text == "Current scalar target edit", "Replay replaced current target content");
            }
        }
    }
    api->disconnect();
    const auto token = [](const std::string& value) { return value.empty() ? "-" : value; };
    std::cout << "[caller] " << result.ok << ' ' << result.replayed << ' ' << token(result.request_id)
        << ' ' << token(result.message_id) << ' ' << token(result.error_code) << '\n';
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 8) {
            caller_owned_forward(argv);
            return 0;
        }
        require(argc == 7, "Expected port, source, message, target, mode and caption flag");
        auto api = backend::make_backend();
        require(bool(api) && api->connect("127.0.0.1", static_cast<unsigned short>(std::stoi(argv[1]))),
                "Owned SDK connection failed");
        require(api->login("alice", "alice_pw", "forward-options-sdk").ok, "Owned SDK login failed");
        require(api->capabilities().message_forward_options, "Typed forward capability missing");
        const std::string mode = argv[5];
        const bool checklist = mode.starts_with("checklist");
        const bool poll = mode.starts_with("poll");
        const bool initial_success = mode == "basic" || mode == "silent" || mode == "checklist" || mode == "poll"
            || mode == "poll-media" || mode == "poll-option-photo" || mode == "poll-quiz-option-photo"
            || mode == "poll-quiz-media";
        const backend::MessageForwardOptions options{
            true, std::string(argv[6]) == "caption", mode.starts_with("silent")};
        const auto first = api->forward_message_with_options(argv[2], argv[3], argv[4], options);
        if (mode == "silent-old-provider" || mode == "silent-invalid-feature") {
            require(!first.ok && first.error_code == "unsupported_provider",
                "Unadvertised silent forwarding was submitted");
            api->disconnect();
            std::cout << "Actual static SDK refused unadvertised silent forward " << mode << '\n';
            return 0;
        }
        if (initial_success) {
            require(first.ok && !first.replayed && !first.request_id.empty(), "Typed initial forward failed");
        } else {
            require(!first.ok && (first.error_code == "bad_response" || first.error_code == "transport_error"),
                    "Corrupt or lost forwarding acknowledgement was accepted");
        }
        const auto second = api->forward_message_with_options(argv[2], argv[3], argv[4], options);
        require(second.ok && !second.message_id.empty() && !second.request_id.empty(), "Typed forwarding retry failed");
        require(second.silent == options.silent, "Typed forwarding lost original silent choice");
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
            if (mode == "poll-media" || mode == "poll-quiz-media") {
                require(!second.attachment_id.empty(), "Poll forwarding lost question media");
                if (mode == "poll-quiz-media") {
                    const auto original = api->get_poll(argv[2], argv[3]);
                    require(original.ok && original.poll && data.quiz && data.correct_options.empty()
                        && data.explanation.empty() && data.explanation_photo_id.empty()
                        && data.options[0].photo_attachment_id == original.poll->options[0].photo_attachment_id
                        && !data.options[0].photo_attachment_id.empty(),
                        "Typed combined quiz media changed references or disclosed hidden feedback");
                    const auto voted = api->vote_poll(argv[4], second.message_id, {1});
                    require(voted.ok && voted.poll && voted.poll->correct_options == std::vector<int>{1}
                        && voted.poll->explanation == "Original answer feedback"
                        && !voted.poll->explanation_photo_id.empty(),
                        "Typed quiz media answer did not reveal canonical feedback");
                    const auto feedback = api->fetch_attachment(voted.poll->explanation_photo_id);
                    require(feedback.ok && !feedback.content.empty(), "Typed quiz feedback photo unavailable after answer");
                }
            } else if (mode == "poll-option-photo" || mode == "poll-quiz-option-photo") {
                const auto original = api->get_poll(argv[2], argv[3]);
                require(original.ok && original.poll && !data.options[0].photo_attachment_id.empty()
                    && data.options[0].photo_attachment_id == original.poll->options[0].photo_attachment_id
                    && data.options[1].photo_attachment_id.empty() && second.attachment_id.empty()
                    && data.quiz == (mode == "poll-quiz-option-photo")
                    && data.correct_options.empty() && data.explanation.empty(),
                    "Typed poll option photo reference changed or became question media");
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
