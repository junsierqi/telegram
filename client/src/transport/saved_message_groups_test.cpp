#include "backend/chat_backend.h"
#include "transport/control_plane_client.h"
#include "transport/json_value.h"

#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>
#include <map>
#include <set>
#include <stdexcept>

namespace {
namespace backend = telegram_like::client::backend;
namespace transport = telegram_like::client::transport;
using backend::ChatBackend;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

const transport::JsonValue& field(const transport::JsonObject& object, const char* key) {
    const auto* value = transport::find_member(object, key);
    require(value, "Owned SDK manifest field missing");
    return *value;
}

std::string text(const transport::JsonObject& object, const char* key) {
    const auto& value = field(object, key);
    require(value.is_string(), "Owned SDK manifest text invalid");
    return *value.as_string();
}

void local_boundaries(transport::ControlPlaneClient& client) {
    require(!client.ChatBackend::saved_message_groups().ok &&
            client.ChatBackend::saved_message_groups().error_code == "unsupported_provider",
            "Default provider invented Saved groups support");
    require(client.saved_message_groups({}, 0).error_code == "invalid_input_payload" &&
            client.saved_message_groups({}, 101).error_code == "invalid_input_payload" &&
            client.saved_message_groups(std::string(513, 'x')).error_code == "invalid_input_payload" &&
            client.saved_message_group_history({}).error_code == "invalid_input_payload" &&
            client.saved_message_group_history(std::string(129, 'x')).error_code == "invalid_input_payload",
            "Invalid Saved selectors reached transport or became success");
}

std::string kind_name(backend::SavedMessageGroupKind kind) {
    using Kind = backend::SavedMessageGroupKind;
    switch (kind) {
        case Kind::Notes: return "notes";
        case Kind::Chat: return "chat";
        case Kind::Author: return "author";
        case Kind::HiddenAuthor: return "hidden_author";
    }
    throw std::runtime_error("Unknown Saved group kind");
}

void normal(transport::ControlPlaneClient& client, const transport::JsonObject& manifest) {
    const auto& rows = field(manifest, "groups");
    require(rows.is_array(), "Owned SDK expected groups missing");
    std::map<std::string, transport::JsonObject> expected;
    for (const auto& row : *rows.as_array()) {
        require(row.is_object(), "Owned SDK group row invalid");
        expected.emplace(text(*row.as_object(), "group_id"), *row.as_object());
    }
    std::set<std::string> seen;
    std::string before;
    long long version = -1;
    do {
        const auto page = client.saved_message_groups(before, 2);
        require(page.ok && page.error_code.empty() && page.conversation_id == text(manifest, "conversation_id"),
                "Actual SDK Saved groups request failed or selected wrong store");
        require(version < 0 || version == page.version, "Quiet Saved pagination changed revision");
        version = page.version;
        for (const auto& group : page.groups) {
            require(expected.contains(group.group_id) && seen.insert(group.group_id).second,
                    "Actual SDK duplicated or invented a Saved group");
            const auto& wanted = expected.at(group.group_id);
            require(kind_name(group.kind) == text(wanted, "kind") && group.title == text(wanted, "title") &&
                    group.source_conversation_id == text(wanted, "source_conversation_id"),
                    "Actual SDK changed private/source group semantics");
            const auto& ids = field(wanted, "message_ids");
            require(ids.is_array() && group.message_count == static_cast<long long>(ids.as_array()->size()),
                    "Actual SDK group count differs from independently created messages");
            std::set<std::string> wanted_ids;
            for (const auto& id : *ids.as_array()) {
                require(id.is_string(), "Owned SDK message identifier invalid");
                wanted_ids.insert(*id.as_string());
            }
            require(wanted_ids.contains(group.last_message.message_id), "Actual SDK preview selected another group's message");
            std::set<std::string> delivered;
            std::string message_before;
            do {
                const auto history = client.saved_message_group_history(group.group_id, message_before, 2);
                require(history.ok && history.error_code.empty() && history.group.group_id == group.group_id &&
                        history.conversation.conversation_id == page.conversation_id &&
                        !history.conversation.full_snapshot &&
                        history.conversation.participant_user_ids == std::vector<std::string>{client.user_id()},
                        "Actual SDK group history became full/foreign conversation data");
                for (const auto& message : history.conversation.messages) {
                    require(wanted_ids.contains(message.message_id) && delivered.insert(message.message_id).second &&
                            !message.deleted && !message.scheduled && message.sender_user_id == client.user_id(),
                            "Actual SDK group history mixed records, private owner or duplicate page");
                }
                require(message_before != history.conversation.next_before_message_id || message_before.empty(),
                        "Actual SDK group message cursor looped");
                message_before = history.conversation.next_before_message_id;
            } while (!message_before.empty());
            require(delivered == wanted_ids, "Actual SDK lost Saved group messages");
        }
        require(before != page.next_before || before.empty(), "Actual SDK group cursor looped");
        before = page.next_before;
    } while (!before.empty());
    require(seen.size() == expected.size(), "Actual SDK lost Saved groups");
    const auto foreign = client.saved_message_group_history(text(manifest, "foreign_group_id"));
    require(!foreign.ok && foreign.error_code == "unknown_message" && foreign.conversation.messages.empty(),
            "Actual SDK obtained another owner's Saved group");
}
} // namespace

int main(int argc, char** argv) {
    try {
        transport::ControlPlaneClient client;
        local_boundaries(client);
        if (argc == 1) {
            std::cout << "Saved group local/default-provider boundaries passed\n";
            return 0;
        }
        require(argc == 8, "Expected host port user password manifest mode count");
        std::ifstream stream(argv[5]);
        const std::string encoded((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
        transport::JsonValue document;
        require(stream.good() || stream.eof(), "Owned SDK manifest not readable");
        require(transport::JsonParser(encoded).parse(document) && document.is_object(), "Owned SDK manifest invalid");
        require(client.connect(argv[1], static_cast<unsigned short>(std::stoi(argv[2]))) &&
                client.login(argv[3], argv[4], "saved-groups-sdk-test").ok, "Actual SDK authentication failed");
        const auto& manifest = *document.as_object();
        const std::string mode = argv[6];
        const int count = std::stoi(argv[7]);
        if (mode == "normal") {
            normal(client, manifest);
        } else {
            require(mode == "bad-groups" || mode == "bad-history", "Unknown owned SDK case");
            for (int index = 0; index < count; ++index) {
                if (mode == "bad-groups") {
                    const auto result = client.saved_message_groups({}, 2);
                    require(!result.ok && result.error_code == "bad_response" && result.groups.empty() &&
                            result.conversation_id.empty(), "Malformed Saved group list became partial success");
                } else {
                    const auto result = client.saved_message_group_history(text(manifest, "probe_group_id"), {}, 2);
                    require(!result.ok && result.error_code == "bad_response" && result.group.group_id.empty() &&
                            result.conversation.messages.empty(), "Malformed Saved group history became partial success");
                }
            }
        }
        std::cout << "Actual Qt-free Saved groups SDK " << mode << " passed " << count << " cases\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
