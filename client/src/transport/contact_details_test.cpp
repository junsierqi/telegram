#include "transport/control_plane_client.h"

#include "chat/chat_store.h"
#include "transport/contact_card_codec.h"

#include <chrono>
#include <condition_variable>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <string>

namespace {
namespace backend = telegram_like::client::backend;
namespace chat = telegram_like::client::chat;
namespace transport = telegram_like::client::transport;
using transport::ControlPlaneClient;
using backend::ChatBackend;

void require(bool condition, const char* reason) {
    if (!condition) {
        throw std::runtime_error(reason);
    }
}

std::string read_file(const char* path) {
    std::ifstream input(path, std::ios::binary);
    require(bool(input), "vCard fixture is unavailable");
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

const chat::Message* contact_message(const chat::ChatStore& store, const std::string& user, const std::string& vcard) {
    const auto* conversation = store.selected_conversation();
    if (conversation) {
        for (const auto& message : conversation->messages) {
            if (!message.deleted && message.contact_card && message.contact_card->user_id == user
                    && message.contact_card->vcard == vcard) {
                return &message;
            }
        }
    }
    return nullptr;
}

void units() {
    ControlPlaneClient api;
    const backend::ContactCard raw{"", "Shared Contact", "", "BEGIN:VCARD\nVERSION:3.0\nFN:Shared Contact\nEND:VCARD"};
    require(api.send_contact_card_once("room", raw, "bad key").error_code == "invalid_input_payload", "Invalid nonce escaped preflight");
    require(api.send_contact_card_once("", raw, "valid").error_code == "invalid_input_payload", "Empty conversation escaped preflight");
    require(api.send_contact_card_once("room", {"", "", "", raw.vcard}, "valid").error_code == "invalid_input_payload", "Raw card without name escaped preflight");
    require(api.send_contact_card_once("room", {"", "Name", "", ""}, "valid").error_code == "invalid_input_payload", "Raw card without data escaped preflight");
    require(api.send_contact_card_once("room", raw, "valid").error_code == "invalid_session", "Unauthenticated operation sent");
    const auto unsupported = api.ChatBackend::send_contact_card_once("room", raw, "valid");
    require(!unsupported.ok && unsupported.error_code == "unsupported_provider" && !unsupported.contact_card,
            "Optional provider pretended to send reliable contact");
    const auto legacy = transport::read_envelope_contact_card(
        R"({"payload":{"contact_card":{"user_id":"u_bob","display_name":"Bob","username":"bob"}}})");
    require(legacy && legacy->vcard.empty(), "Legacy three-field codec changed");
    require(!transport::read_envelope_contact_card(
        R"({"payload":{"contact_card":{"user_id":"u_bob","display_name":"Bob","username":"bob","vcard":null}}})"),
        "Malformed optional detail was silently accepted");
    const auto strict = [](const std::string& encoded) {
        transport::JsonValue value;
        require(transport::JsonParser(encoded).parse(value) && value.is_object(), "Invalid contact unit fixture");
        return transport::valid_optional_contact_card(*value.as_object());
    };
    require(strict("{}") && strict(R"({"contact_card":null})"), "Absent optional contact changed");
    require(strict(R"({"contact_card":{"user_id":"u_bob","display_name":"Bob","username":"bob"}})"),
        "Legacy registered contact refused by protected codec");
    require(strict(R"({"contact_card":{"user_id":"","display_name":"Raw","username":"","vcard":"UID:u_bob"}})"),
        "Opaque vCard was parsed as an identity or display requirement");
    require(strict(R"({"contact_card":{"user_id":"","display_name":"New user","username":""}})"),
        "Canonical legacy privacy-redacted contact was treated as a new raw creation intent");
    for (const auto* encoded : {
            R"({"contact_card":true})",
            R"({"contact_card":{"user_id":false,"display_name":"Raw","username":"","vcard":"UID:u_bob"}})",
            R"({"contact_card":{"user_id":"","display_name":"Raw","username":false,"vcard":"UID:u_bob"}})",
            R"({"contact_card":{"user_id":"u_bob","display_name":false,"username":"bob"}})",
            R"({"contact_card":{"user_id":"u_bob","display_name":"Bob","username":"bob","vcard":false}})",
            R"({"contact_card":{"user_id":"","display_name":"Raw","username":"bob","vcard":"UID:u_bob"}})",
            R"({"contact_card":{"user_id":"u_bob","display_name":"   ","username":"bob"}})"}) {
        require(!strict(encoded), "Malformed protected contact normalized to a valid card");
    }
    auto bounded = raw;
    bounded.vcard.assign(telegram_like::client::contacts::MAX_VCARD_BYTES, 'x');
    require(backend::valid_message_contact_card(bounded), "Opaque vCard byte boundary refused");
    bounded.vcard.push_back('x');
    require(!backend::valid_message_contact_card(bounded), "Oversized vCard accepted");
    for (const auto invalid : {std::string("\xc0\x80"), std::string(1, '\0'), std::string(1, '\x7f')}) {
        bounded = raw;
        bounded.vcard = invalid;
        require(!backend::valid_message_contact_card(bounded), "Malformed UTF8/control vCard accepted");
    }
}

void actual(int argc, char** argv) {
    require(argc == 6, "Expected port, mode, vCard file and cache file plus registered target");
    const std::string mode = argv[2], vcard = read_file(argv[3]), target = argv[5];
    chat::ChatStore store;
    store.set_account_scope("contact-details-sdk");
    store.set_current_user("u_bob");
    if (mode == "restore") {
        require(store.load_from_file(argv[4]), "Independent process did not read actual cache");
        store.set_selected_conversation("conv_alice_bob");
        require(contact_message(store, "", vcard), "Independent cache process lost raw detail data");
        require(contact_message(store, target, ""), "Independent cache process lost legacy card");
        std::cout << "Actual independent Core cache process preserved contact details and legacy card\n";
        return;
    }
    const auto port = static_cast<unsigned short>(std::stoi(argv[1]));
    std::mutex mutex;
    std::condition_variable arrived;
    std::string pushed;
    ControlPlaneClient api, observer;
    require(api.connect("127.0.0.1", port) && observer.connect("127.0.0.1", port), "Owned SDK connection failed");
    require(api.login("alice", "alice_pw", "contact-details-sdk").ok
        && observer.login("bob", "bob_pw", "contact-details-observer").ok, "Owned SDK authentication failed");
    observer.set_push_handler([&](const std::string& type, const std::string& envelope) {
        const auto card = transport::read_envelope_contact_card(envelope);
        if (type == "message_deliver" && card && card->user_id.empty() && card->vcard == vcard) {
            std::lock_guard lock(mutex);
            pushed = envelope;
            arrived.notify_one();
        }
    });
    const backend::ContactCard raw{"", "Shared Contact", "ignored caller username", vcard};
    const auto first = api.send_contact_card_once("conv_alice_bob", raw, "contact-sdk-raw");
    if (mode == "basic") {
        require(first.ok && !first.replayed && first.contact_card && first.contact_card->vcard == vcard,
                "Actual initial raw contact SDK failed");
    } else {
        const auto expected = mode == "drop" ? "transport_error" : mode == "error" ? "blocked_by_recipient" : "bad_response";
        require(!first.ok && first.error_code == expected && first.message_id.empty() && first.request_id.empty()
            && first.sender_user_id.empty() && !first.contact_card, "Unconfirmed contact response escaped strict validation");
    }
    const auto retried = api.send_contact_card_once("conv_alice_bob", raw, "contact-sdk-raw");
    require(retried.ok && retried.replayed && !retried.message_id.empty()
        && retried.request_id == "contact-sdk-raw" && retried.contact_card
        && retried.contact_card->user_id.empty() && retried.contact_card->display_name == raw.display_name
        && retried.contact_card->username.empty() && retried.contact_card->vcard == vcard,
        "Actual same-operation contact retry failed");
    const auto known = api.send_contact_card_once("conv_alice_bob", {target, "Forged private name", "", vcard}, "contact-sdk-known");
    require(known.ok && known.contact_card && known.contact_card->user_id == target
        && known.contact_card->display_name == "Bob" && known.contact_card->vcard == vcard,
        "Registered contact SDK did not preserve authoritative public data");
    const auto plain = api.send_contact_card_once("conv_alice_bob", {target, "Ignored alias", "", ""}, "contact-sdk-plain");
    require(plain.ok && plain.contact_card && plain.contact_card->vcard.empty(), "Plain registered send lost compatibility");
    std::string envelope;
    {
        std::unique_lock lock(mutex);
        require(arrived.wait_for(lock, std::chrono::seconds(5), [&] { return !pushed.empty(); }), "Actual raw push did not arrive");
        envelope = pushed;
    }
    store.ensure_local_conversation("conv_alice_bob", "Alice", {"u_alice", "u_bob"});
    store.set_selected_conversation("conv_alice_bob");
    store.apply_push("message_deliver", envelope);
    require(contact_message(store, "", vcard), "Actual Core push projection discarded vcard");
    const auto sync = observer.conversation_sync();
    require(sync.ok, "Actual rich contact sync failed");
    store.apply_sync(sync);
    store.set_selected_conversation("conv_alice_bob");
    require(contact_message(store, "", vcard) && contact_message(store, target, vcard)
        && contact_message(store, target, ""), "Actual Core sync lost rich or legacy data");
    require(store.save_to_file(argv[4]), "Actual Core rich contact cache save failed");
    const auto saved = api.open_direct_conversation(api.user_id());
    require(saved.ok, "Actual Saved destination unavailable");
    const auto forward = api.forward_message_with_options("conv_alice_bob", retried.message_id,
        saved.conversation.conversation_id, backend::MessageForwardOptions{true, false});
    require(forward.ok && forward.contact_card && forward.contact_card->user_id.empty()
        && forward.contact_card->vcard == vcard, "Actual SDK forward discarded raw contact details");
    observer.disconnect();
    api.disconnect();
    std::cout << "Actual strict contact SDK/retry/live/sync/cache/forward passed: " << mode << '\n';
}

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) {
            units();
        } else {
            actual(argc, argv);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
