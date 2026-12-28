#include "transport/control_plane_client.h"
#include "backend/business_chat_link.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
namespace backend = telegram_like::client::backend;
using telegram_like::client::transport::ControlPlaneClient;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void verify(ControlPlaneClient& alice, const std::string& host, unsigned short port, const std::string& mode) {
    const auto initial = alice.business_links();
    if (mode.starts_with("photo-")) {
        require(initial.ok && !initial.links.empty(), "Actual QR Business source missing");
        backend::PhotoSendPreflightRequest request;
        request.targets = {{"conv_alice_bob", {}}, {{}, "u_bob"}};
        request.filename = "qr-code.png";
        request.mime_type = "image/png";
        request.size_bytes = 68;
        request.caption = initial.links.front().url;
        request.comment = "Original QR comment";
        const auto result = alice.preflight_photo_send(request);
        if (mode == "photo-malformed") {
            require(!result.ok && result.error_code == "bad_response" && result.checks.empty(),
                "Malformed photo preflight retained partial permission grants");
        } else if (mode == "photo-unsupported") {
            require(!result.ok && result.checks.empty(), "Unsupported photo provider fabricated a grant");
        } else {
            require(result.ok && result.checks.size() == 2 && result.checks[0].allowed && result.checks[1].allowed
                && result.checks[0].target == request.targets[0] && result.checks[1].target == request.targets[1],
                "Actual Qt-free photo authority/target binding failed");
        }
        std::cout << "[ok] actual Qt-free QR photo preflight\n";
        return;
    }
    if (mode == "malformed") {
        require(!initial.ok && initial.error_code == "bad_response" && initial.links.empty()
            && initial.personal_links.empty(), "Malformed Business reply retained partial source data");
        return;
    }
    require(initial.ok, "Actual Business source GET failed");
    if (mode == "resolve-malformed") {
        require(initial.links.size() == 1, "Owned malformed resolution source missing");
        const auto result = alice.resolve_business_link(initial.links.front().id);
        require(!result.ok && result.error_code == "bad_response" && result.target_user_id.empty()
            && result.text.empty() && result.formatting.empty(), "Malformed Business resolution retained partial data");
        return;
    }
    if (mode == "legacy") {
        require(initial.links.size() == 1 && initial.links.front().clicks == 0
            && initial.links.front().title.empty() && initial.links.front().text.empty()
            && initial.revision == 0 && !initial.premium, "Optional legacy Business metadata changed");
        return;
    }
    backend::BusinessLinkMutation mutation;
    mutation.revision = initial.revision;
    mutation.link.title = "Actual Business SDK";
    mutation.link.text = "Business preset";
    mutation.link.formatting.spans.push_back({0, 8, "**"});
    const auto created = alice.business_links(mutation);
    require(created.ok && created.links.size() == initial.links.size() + 1, "Actual Business link create failed");
    const auto link = created.links.front();
    require(backend::business_chat_link_id(link.url) == link.id && link.clicks == 0
        && link.formatting.spans.size() == 1, "Typed Business source lost canonical ID or preset");
    for (int index = 0; index < 3; ++index) {
        const auto read = alice.business_links();
        require(read.ok && read.revision == created.revision && read.links.front().clicks == 0,
            "Readonly Business source check recorded a visit");
    }
    backend::MessageSendOptions options;
    options.clear_draft = false;
    const auto text = link.url + "\n" + "\xF0\x9F\x9A\x80" "Hello";
    backend::TextFormatting formatting;
    formatting.spans.push_back({static_cast<int>(link.url.size()) + 3, 5, "**"});
    const auto preflight = alice.preflight_text_send({{"conv_alice_bob", {}}, {{}, alice.user_id()}},
        text, options, formatting);
    require(preflight.ok && preflight.checks.size() == 2 && preflight.checks[0].allowed
        && preflight.checks[1].allowed, "Actual Business delivery preflight failed");
    require(alice.save_draft("conv_alice_bob", "Independent Business draft").ok, "SDK draft setup failed");
    const auto first = alice.send_text_once("conv_alice_bob", text, "business-sdk-original", options, formatting);
    const auto retry = alice.send_text_once("conv_alice_bob", text, "business-sdk-original", options, formatting);
    require(first.ok && retry.ok && first.message_id == retry.message_id && !first.message_id.empty(),
        "Actual Business text retry duplicated its original operation");
    const auto drafts = alice.list_drafts();
    require(drafts.ok && std::any_of(drafts.drafts.begin(), drafts.drafts.end(), [](const auto& draft) {
        return draft.conversation_id == "conv_alice_bob" && draft.text == "Independent Business draft";
    }), "Actual Business delivery cleared independent draft");
    ControlPlaneClient bob;
    require(bob.connect(host, port) && bob.login("bob", "bob_pw", "business-sdk-recipient").ok,
        "Actual Business recipient login failed");
    const auto resolved = bob.resolve_business_link(link.id);
    require(resolved.ok && resolved.target_user_id == alice.user_id() && resolved.text == link.text
        && resolved.formatting.spans.size() == 1, "Actual Business receiver lost preset or owner");
    const auto visited = alice.business_links();
    require(visited.ok && visited.links.front().clicks == 1 && visited.revision == created.revision,
        "Actual receiver visit did not persist separately from source revision");
    mutation.operation = backend::BusinessLinkOperation::Delete;
    mutation.revision = visited.revision;
    mutation.link = link;
    const auto deleted = alice.business_links(mutation);
    require(deleted.ok && !bob.resolve_business_link(link.id).ok, "Deleted Business source remained usable");
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 4, "Usage: business_links_test host port mode");
        const std::string canonical = "telegram-like://business/0123456789abcdef0123456789abcdef";
        require(backend::business_chat_link_id(canonical) == "0123456789abcdef0123456789abcdef",
            "Canonical Business URI parser rejected exact source");
        for (const auto& invalid : {canonical + "?visit=1", canonical + "#part", canonical + "/",
                std::string("https://business/0123456789abcdef0123456789abcdef"),
                std::string("telegram-like://business/0123456789ABCDEF0123456789ABCDEF"),
                canonical.substr(0, canonical.size() - 1)}) {
            require(backend::business_chat_link_id(invalid).empty(), "Noncanonical Business URI was accepted");
        }
        const auto port = static_cast<unsigned short>(std::stoi(argv[2]));
        ControlPlaneClient alice;
        require(alice.connect(argv[1], port) && alice.login("alice", "alice_pw", "business-sharing-sdk").ok,
            "Actual Business SDK login failed");
        verify(alice, argv[1], port, argv[3]);
        std::cout << "[ok] actual Qt-free Business sharing " << argv[3] << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
