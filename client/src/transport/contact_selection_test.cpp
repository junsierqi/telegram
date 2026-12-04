#include "backend/contact_selection.h"
#include "transport/control_plane_client.h"
#include "shared/protocol/errors.h"
#include "shared/protocol/message_types.h"

#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace backend = telegram_like::client::backend;
namespace wire = telegram_like::shared::protocol;
using backend::ChatBackend;
using telegram_like::client::transport::ControlPlaneClient;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void local_boundaries(ControlPlaneClient& client) {
    require(wire::to_string(wire::MessageType::kContactRemoveMany) == "contact_remove_many" &&
                static_cast<int>(wire::MessageType::kSupportChatRequest) == 57 &&
                static_cast<int>(wire::MessageType::kContactRemoveMany) == 58,
            "Append-only contact operation mapping changed");
    require(wire::to_wire(wire::ErrorCode::kInvalidContactSelection) == "invalid_contact_selection" &&
                wire::error_code_from_wire("invalid_contact_selection") == wire::ErrorCode::kInvalidContactSelection,
            "Contact error wire mapping changed");
    const auto normalized = backend::normalized_contact_selection({"u_bob", "u_carol", "u_bob"});
    require(normalized && *normalized == std::vector<std::string>{"u_bob", "u_carol"},
            "Portable contact selection lost stable deduplication");
    const auto maximum = backend::normalized_contact_selection(std::vector<std::string>(10000, "absent"));
    require(maximum && maximum->size() == 1 &&
                !backend::normalized_contact_selection(std::vector<std::string>(10001, "absent")),
            "Portable contact selection count bounds changed");
    std::string wide;
    for (int index = 0; index < 128; ++index) {
        wide += "\xe4\xb8\xad";
    }
    require(backend::valid_contact_user_id(wide) && !backend::valid_contact_user_id(wide + "x") &&
                backend::valid_contact_user_id("a\xe3\x80\x80"
                                               "b"),
            "Unicode scalar/inner-space contact identifier semantics changed");
    const std::vector<std::string> invalid = {
        "",
        " padded",
        "padded ",
        "bad\nID",
        std::string("bad\0ID", 6),
        "bad\x7fID",
        "bad\xc2\x85"
        "ID",
        "\xc2\xa0"
        "u_bob",
        "u_bob\xe3\x80\x80",
        std::string(129, 'x'),
        "\xed\xa0\x80",
        "\xc0\xaf",
        "\xf4\x90\x80\x80",
        "\x80",
        "\xe4\xb8",
    };
    require(!client.remove_contacts({}).ok, "Empty SDK contact selection accepted");
    for (const auto& id : invalid) {
        require(!backend::valid_contact_user_id(id), "Malformed portable contact identifier accepted");
        const auto result = client.remove_contacts({"u_bob", id});
        require(!result.ok && result.contacts.empty() && result.error_code == "invalid_contact_selection",
                "Malformed mixed contact selection was sent or partially accepted");
    }
    const auto oversized = client.remove_contacts(std::vector<std::string>(10001, "u_bob"));
    require(!oversized.ok && oversized.error_code == "invalid_contact_selection", "Oversized SDK selection accepted");
    const auto unsupported = client.ChatBackend::remove_contacts({"u_bob"});
    require(!unsupported.ok && unsupported.error_code == "unsupported_provider" && unsupported.contacts.empty(),
            "Default provider attempted selected contact removal");
}

void verify_remaining(const backend::ContactListResult& result, const std::string& keep) {
    require(result.ok && result.contacts.size() == 1 && result.contacts.front().user_id == keep &&
                result.contacts.front().display_name == "Kept Dana",
            "SDK did not return the complete remaining owner list");
    const auto& note = result.contacts.front().note;
    require(note && note->text == "Keep \xe4\xb8\xad\xe6\x96\x87 \xf0\x9f\x99\x82" && note->spans.size() == 1 &&
                note->spans.front().offset == 8 && note->spans.front().length == 2 &&
                note->spans.front().tags == "**" && note->blocks.size() == 1 && note->blocks.front().position == 0 &&
                note->blocks.front().length == 10 && note->blocks.front().quote_id == 17,
            "Remaining private Unicode/formatted contact note was lost");
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 7 || argc == 8, "Expected owned SDK host port mode first second keep [recovery]");
        const std::string mode = argv[3];
        const std::vector<std::string> selected{argv[4], argv[5], argv[4]};
        const std::string keep = argv[6];
        ControlPlaneClient client;
        require(client.connect(argv[1], static_cast<unsigned short>(std::stoi(argv[2]))),
                "Contact SDK connection failed");
        if (mode == "replay") {
            require(argc == 8, "Owned SDK replay credentials missing");
            std::ifstream recovery(argv[7]);
            std::string credential, actor;
            require(static_cast<bool>(std::getline(recovery, credential)) &&
                        static_cast<bool>(std::getline(recovery, actor)) && client.resume_session(credential, actor).ok,
                    "Contact SDK persisted session did not resume");
        } else {
            const auto login = client.login("alice", "alice_pw", "owned-contact-selection-sdk");
            if (!login.ok) {
                throw std::runtime_error("Contact SDK primary sign-in failed: " + login.error_code);
            }
            require(client.user_id() == "u_alice", "Contact SDK did not bind the primary owner");
        }
        local_boundaries(client);
        if (mode == "first") {
            client.set_timeout_ms(800);
            require(argc == 8, "Owned SDK recovery file missing");
            {
                std::ofstream recovery(argv[7], std::ios::trunc);
                recovery << client.session_id() << '\n' << client.user_id() << '\n';
                require(recovery.good(), "Owned SDK recovery fixture could not be written");
            }
            const auto result = client.remove_contacts(selected);
            require(!result.ok && result.error_code == "transport_error" && result.contacts.empty(),
                    "Dropped committed batch response was reported as success");
        } else if (mode == "bad-ack") {
            const auto result = client.remove_contacts(selected);
            require(!result.ok && result.error_code == "bad_response" && result.contacts.empty(),
                    "Malformed/foreign/incomplete contact response accepted");
        } else {
            require(mode == "normal" || mode == "replay", "Unknown contact SDK mode");
            verify_remaining(client.remove_contacts(selected), keep);
            verify_remaining(client.remove_contacts(selected), keep);
            const auto legacy = client.remove_contact(selected.front());
            require(!legacy.ok && legacy.error_code == "contact_not_present", "Legacy single removal changed");
        }
        client.disconnect();
        std::cout << "Qt-free selected contact SDK checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
