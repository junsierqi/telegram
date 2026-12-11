#include "transport/control_plane_client.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace {
namespace backend = telegram_like::client::backend;
namespace media = telegram_like::client::media;
using telegram_like::client::transport::ControlPlaneClient;

constexpr auto peer = "conv_alice_bob";
constexpr auto caption = "Media caption";
constexpr auto content = "Owned media draft policy bytes";

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::optional<backend::ConversationDraft> draft(ControlPlaneClient& client) {
    const auto result = client.list_drafts();
    require(result.ok, "Owned media draft list failed");
    const auto found = std::find_if(result.drafts.begin(), result.drafts.end(), [](const auto& item) {
        return item.conversation_id == peer;
    });
    return found == result.drafts.end() ? std::nullopt : std::optional(*found);
}

bool same_formatting(const backend::TextFormatting& first, const backend::TextFormatting& second) {
    return std::equal(first.spans.begin(), first.spans.end(), second.spans.begin(), second.spans.end(),
        [](const auto& left, const auto& right) {
            return left.offset == right.offset && left.length == right.length && left.tags == right.tags;
        }) && std::equal(first.blocks.begin(), first.blocks.end(), second.blocks.begin(), second.blocks.end(),
        [](const auto& left, const auto& right) {
            return left.position == right.position && left.length == right.length
                && left.tag == right.tag && left.quote_id == right.quote_id;
        });
}

bool same_draft(const backend::ConversationDraft& first, const backend::ConversationDraft& second) {
    return first.conversation_id == second.conversation_id && first.text == second.text
        && first.reply_to_message_id == second.reply_to_message_id && same_formatting(first.formatting, second.formatting)
        && first.updated_at_ms == second.updated_at_ms;
}

void supported(ControlPlaneClient& client) {
    const auto anchor = client.send_message(peer, "Media reply anchor");
    require(anchor.ok, "Media SDK Reply anchor failed");
    backend::ConversationDraft original{peer, "Original draft", anchor.message_id};
    original.formatting.spans.push_back({0, 5, "**"});
    require(client.save_formatted_draft(original).ok, "Formatted media draft seed failed");
    const auto before = draft(client);
    require(before.has_value(), "Media draft disappeared before upload");
    backend::MessageSendOptions options;
    options.media_clear_draft = false;
    options.reply_to_message_id = anchor.message_id;
    options.silent = true;
    backend::TextFormatting formatting;
    formatting.spans.push_back({0, 5, "**"});
    int progress = 0;
    const auto sent = client.send_configured_attachment(peer, caption, "owned.txt", "text/plain", content,
        options, formatting, [&](auto, auto) { ++progress; }, 4);
    if (!sent.ok || !sent.silent || sent.reply_to_message_id != anchor.message_id
            || !same_formatting(sent.formatting, formatting) || progress <= 1) {
        std::cerr << "Media preserve diagnostic: ok=" << sent.ok << " error=" << sent.error_code
            << " detail=" << sent.error_message << " silent=" << sent.silent
            << " reply_matches=" << (sent.reply_to_message_id == anchor.message_id)
            << " spans=" << sent.formatting.spans.size() << " blocks=" << sent.formatting.blocks.size()
            << " progress=" << progress << '\n';
    }
    require(sent.ok && sent.silent && sent.reply_to_message_id == anchor.message_id
        && same_formatting(sent.formatting, formatting) && progress > 1, "Explicit preserving media intent failed");
    const auto fetched = client.fetch_attachment(sent.attachment_id);
    require(fetched.ok && fetched.content == content, "Preserving upload changed media bytes");
    const auto retained = draft(client);
    require(retained && same_draft(*before, *retained), "Preserving media changed exact cloud draft");
    options.media_clear_draft = true;
    const auto clearing = client.send_attachment_with_options(peer, caption, "clear.txt", "text/plain",
        content, options);
    require(clearing.ok && !draft(client), "Explicit clearing media did not clear original cloud draft");
}

void legacy(ControlPlaneClient& client) {
    require(client.save_draft(peer, "Legacy retained draft").ok, "Legacy draft seed failed");
    const auto before = draft(client);
    require(before.has_value(), "Legacy draft missing");
    require(client.send_attachment(peer, caption, "inline.txt", "text/plain", content).ok,
        "Legacy inline media failed");
    require(client.send_attachment_chunked(peer, caption, "chunked.txt", "text/plain", content, {}, 4).ok,
        "Legacy chunked media failed");
    backend::MessageSendOptions options;
    options.silent = true;
    require(client.send_configured_attachment(peer, caption, "configured.txt", "text/plain", content,
        options, {}).ok, "Legacy configured media failed");
    const media::DocumentMedia document{media::DocumentMediaKind::File};
    require(client.send_attachment_with_document_media(peer, caption, "document.txt", "text/plain",
        content, document).ok, "Legacy document media failed");
    const auto retained = draft(client);
    require(retained && same_draft(*before, *retained), "Legacy media changed exact cloud draft");
}

class RebindingClient final : public ControlPlaneClient {
public:
    explicit RebindingClient(bool change_user) : change_user_(change_user) {}

    backend::AccountFeaturesResult account_features_get() override {
        const auto result = ControlPlaneClient::account_features_get();
        require(result.ok, "Media capability rebind baseline failed");
        const auto previous = session_id();
        const auto rebound = login(change_user_ ? "bob" : "alice", change_user_ ? "bob_pw" : "alice_pw",
            "owned-media-rebind");
        require(rebound.ok && previous != session_id(), "Actual media capability rebind failed");
        return result;
    }

private:
    bool change_user_;
};

void boundaries(ControlPlaneClient& client) {
    backend::MessageSendOptions options;
    options.media_clear_draft = false;
    require(client.send_text_once(peer, "Must stay local", "owned-invalid-media-text", options).error_code
        == "invalid_input_payload", "Text SDK ignored a media policy");
    require(client.backend::ChatBackend::send_configured_attachment(peer, caption, "owned.txt", "text/plain",
        content, options, {}).error_code == "unsupported_provider", "Base provider silently dropped media policy");
}

void bad_acknowledgement(ControlPlaneClient& client) {
    backend::ConversationDraft original{peer, "Draft retained across rejected acknowledgement"};
    require(client.save_formatted_draft(original).ok, "Bad-ACK draft setup failed");
    const auto before = draft(client);
    backend::MessageSendOptions options;
    options.media_clear_draft = false;
    const auto result = client.send_attachment_with_options(peer, caption, "owned.txt", "text/plain", content, options);
    require(!result.ok && result.error_code == "bad_response" && result.message_id.empty()
                && result.attachment_id.empty() && result.conversation_id.empty(),
            "Mismatched attachment acknowledgement published accepted identity");
    const auto after = draft(client);
    require(before && after && same_draft(*before, *after), "Rejected acknowledgement changed the original draft");
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 4, "Expected owned host, port and media policy mode");
        const auto port = static_cast<unsigned short>(std::stoi(argv[2]));
        const std::string mode = argv[3];
        backend::MessageSendOptions options;
        options.media_clear_draft = false;
        if (mode == "rebind-user" || mode == "rebind-session") {
            RebindingClient client(mode == "rebind-user");
            require(client.connect(argv[1], port) && client.login("alice", "alice_pw", "owned-media-original").ok,
                "Media rebind original login failed");
            const auto result = client.send_configured_attachment(peer, caption, "owned.txt", "text/plain",
                content, options, {});
            require(!result.ok && result.error_code == "invalid_session", "Media upload crossed a capability rebind");
            client.disconnect();
        } else {
            ControlPlaneClient client;
            boundaries(client);
            require(client.connect(argv[1], port) && client.login("alice", "alice_pw", "owned-media-sdk").ok,
                "Owned media SDK login failed");
            if (mode == "supported") {
                supported(client);
            } else if (mode == "legacy") {
                legacy(client);
            } else if (mode.starts_with("ack-")) {
                bad_acknowledgement(client);
            } else {
                int progress = 0;
                const auto result = client.send_configured_attachment(peer, caption, "owned.txt", "text/plain",
                    content, options, {}, [&](auto uploaded, auto) {
                        ++progress;
                        if (mode == "rebind-progress" && uploaded == 0) {
                            require(client.login("bob", "bob_pw", "owned-media-progress-rebind").ok,
                                "Actual media progress rebind failed");
                        }
                    }, 4);
                const bool changed = mode == "foreign" || mode == "rebind-progress";
                require(!result.ok && result.message_id.empty()
                    && result.error_code == (changed ? "invalid_session" : "unsupported_provider"),
                    "Unsupported or rebound media policy was transmitted or lost structured error");
                require(progress == (mode == "rebind-progress" ? 1 : 0),
                    "Media admission failure started upload progress");
            }
            client.disconnect();
        }
        std::cout << "Qt-free media draft policy checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
