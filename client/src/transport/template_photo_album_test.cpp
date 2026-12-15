#include "transport/control_plane_client.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::string read_file(const char* path) {
    std::ifstream input(path, std::ios::binary);
    std::string result((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    require(!result.empty(), "Missing owned photo fixture");
    return result;
}

} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 5, "Expected port, mode and two owned PNG paths");
        const int port = std::stoi(argv[1]);
        require(port > 0 && port <= 65535, "Invalid owned port");
        namespace backend = telegram_like::client::backend;
        const std::string first = read_file(argv[3]);
        const std::string second = read_file(argv[4]);
        const auto parts = [&] {
            backend::TextFormatting bold;
            bold.spans.push_back({0, 5, "**"});
            return std::vector<backend::QuickReplyPhotoUploadPart>{
                {"first.png", first, "First", bold}, {"second.png", second, "Second", {}},
            };
        };
        const std::string wanted_id = "local:30500000-0000-4000-8000-000000000077";
        const std::string wanted_key = "sdk.photo.album.create";
        std::string id = wanted_id;
        std::string key = wanted_key;
        backend::QuickReplyUpdate create;
        create.operation = backend::QuickReplyOperation::Create;
        create.revision = 1;
        create.name = "sdk_photo_album";
        const auto original_create = create;
        auto photos = parts();
        telegram_like::client::transport::ControlPlaneClient client;
        require(client.connect("127.0.0.1", static_cast<unsigned short>(port))
            && client.login("alice", "alice_pw", "photo-album-template-sdk").ok, "Owner login failed");
        const std::string mode = argv[2];
        if (mode == "valid-public") {
            const auto sent = client.send_message("conv_alice_bob", "Unmodified public positive control");
            require(sent.ok && sent.grouped_id.empty(), "Unmodified text send control failed");
            const auto sync = client.conversation_sync();
            bool grouped = false;
            for (const auto& peer : sync.conversations) {
                for (const auto& message : peer.messages) {
                    grouped = grouped || !message.grouped_id.empty();
                }
            }
            require(sync.ok && grouped, "Unmodified grouped public sync control failed");
        } else if (mode == "invalid-sync") {
            const auto result = client.conversation_sync();
            require(!result.ok && result.conversations.empty() && result.error_code == "bad_response", "Malformed public group snapshot was accepted");
        } else if (mode == "invalid-send") {
            const auto result = client.send_message("conv_alice_bob", "Malformed grouped reply fixture");
            require(!result.ok && result.error_code == "bad_response", "Nonphoto public group was accepted");
        } else if (mode == "invalid-input") {
            auto invalid = parts();
            invalid.pop_back();
            require(!client.upload_quick_reply_photo_album(id, create, invalid, key).ok,
                "Single item was accepted as a photo batch");
            invalid = parts();
            invalid[1].content.clear();
            require(!client.upload_quick_reply_photo_album(id, create, invalid, key).ok,
                "Empty photo was accepted");
            invalid = parts();
            invalid[0].filename = "../outside.png";
            require(!client.upload_quick_reply_photo_album(id, create, invalid, key).ok,
                "Photo parent path was accepted");
            create.text = "Unassigned caption";
            require(!client.upload_quick_reply_photo_album(id, create, photos, key).ok,
                "Unassigned batch caption was accepted");
        } else {
            bool edited_inputs = false;
            const auto saved = client.upload_quick_reply_photo_album(id, create, photos, key,
                [&](std::size_t, std::size_t) {
                    if (!edited_inputs) {
                        edited_inputs = true;
                        id = "changed-by-progress";
                        key = "changed-by-progress";
                        create.operation = backend::QuickReplyOperation::Delete;
                        create.revision = 999;
                        photos.clear();
                    }
                }, 32);
            if (mode == "invalid-upload") {
                require(!saved.ok && saved.messages.empty() && saved.error_code == "bad_response",
                    "Malformed batch acknowledgement published successful or partial data");
            } else if (mode == "valid-upload") {
                require(saved.ok && saved.replayed && saved.messages.size() == 2
                    && saved.uploaded_group_ids.size() == 1,
                    "Unmodified replay positive control failed");
            } else if (mode == "old") {
                require(!saved.ok && saved.messages.empty() && saved.error_code == "unsupported_provider",
                    "Unsupported service fabricated a photo album or exposed internal enum details");
            } else {
                require(mode == "read" && edited_inputs && saved.ok && !saved.replayed
                    && saved.id == wanted_id && saved.upload_request_id == wanted_key
                    && saved.revision == 2 && saved.messages.size() == 2
                    && saved.uploaded_photo_ids.size() == 2 && saved.uploaded_group_ids.size() == 1
                    && saved.messages[0].grouped_id == saved.uploaded_group_ids[0]
                    && saved.messages[1].grouped_id == saved.uploaded_group_ids[0],
                    "Actual batch upload or frozen input acknowledgement failed");
                for (std::size_t index = 0; index < 2; ++index) {
                    require(saved.messages[index].photo
                        && saved.messages[index].photo->id == saved.uploaded_photo_ids[index]
                        && saved.messages[index].text == (index == 0 ? "First" : "Second"),
                        "Ordered photo/caption/receipt mismatch");
                    const auto fetched = client.fetch_attachment(saved.messages[index].photo->attachment_id);
                    require(fetched.ok && fetched.content == (index == 0 ? first : second),
                        "Actual private photo bytes differ");
                }
                auto repeated = client.upload_quick_reply_photo_album(wanted_id, original_create, parts(), wanted_key);
                require(repeated.ok && repeated.replayed && repeated.revision == 2
                    && repeated.uploaded_group_ids == saved.uploaded_group_ids
                    && repeated.uploaded_photo_ids == saved.uploaded_photo_ids
                    && repeated.messages[0].id == saved.messages[0].id,
                    "Same immutable batch was duplicated");
                backend::QuickReplyUpdate append;
                append.operation = backend::QuickReplyOperation::Append;
                append.revision = 2;
                const auto added = client.upload_quick_reply_photo_album(wanted_id, append, parts(), "sdk.photo.album.append");
                require(added.ok && added.revision == 3 && added.messages.size() == 4
                    && added.messages[0].photo == saved.messages[0].photo
                    && added.uploaded_photo_ids[0] != saved.uploaded_photo_ids[0],
                    "Batch append lost previous state or reused private IDs");
                require(added.uploaded_group_ids.size() == 1
                    && added.uploaded_group_ids[0] != saved.uploaded_group_ids[0]
                    && added.messages[0].grouped_id == saved.uploaded_group_ids[0]
                    && added.messages[2].grouped_id == added.uploaded_group_ids[0],
                    "Append lost or reused group identity");
                backend::QuickReplyUpdate edit;
                edit.operation = backend::QuickReplyOperation::Edit;
                edit.revision = 3;
                edit.message_id = added.messages[0].id;
                edit.photo_id = added.messages[0].photo->id;
                edit.text = "Edited";
                const auto edited = client.quick_reply(wanted_id, edit);
                require(edited.ok && edited.revision == 4, "Actual current caption edit failed");
                repeated = client.upload_quick_reply_photo_album(wanted_id, original_create, parts(), wanted_key);
                require(repeated.ok && repeated.replayed && repeated.revision == 4
                    && repeated.messages[0].text == "Edited", "Replay reverted current caption");
                backend::QuickReplyUpdate remove;
                remove.operation = backend::QuickReplyOperation::Remove;
                remove.revision = 4;
                remove.message_id = edited.messages[0].id;
                const auto removed = client.quick_reply(wanted_id, remove);
                require(removed.ok && removed.revision == 5 && removed.messages.size() == 3,
                    "Actual partial removal failed");
                repeated = client.upload_quick_reply_photo_album(wanted_id, original_create, parts(), wanted_key);
                require(repeated.ok && repeated.replayed && repeated.messages.size() == 3
                    && repeated.uploaded_group_ids == saved.uploaded_group_ids
                    && repeated.uploaded_photo_ids == saved.uploaded_photo_ids,
                    "Replay resurrected a removed photo or changed its receipt");
                const auto sent = client.send_quick_reply("conv_alice_bob", wanted_id, 5,
                    "30500000000000000000000000000077");
                require(sent.ok && sent.messages.size() == 3, "Actual ordered recipient batch failed");
                require(sent.messages[0].grouped_id.empty()
                    && !sent.messages[1].grouped_id.empty()
                    && sent.messages[1].grouped_id == sent.messages[2].grouped_id
                    && sent.messages[1].grouped_id != added.uploaded_group_ids[0],
                    "Recipient group identity was not remapped or singleton was retained");
                backend::QuickReplyUpdate erase;
                erase.operation = backend::QuickReplyOperation::Delete;
                erase.revision = 5;
                require(client.quick_reply(wanted_id, erase).ok, "Actual template deletion failed");
                require(!client.upload_quick_reply_photo_album(wanted_id, original_create, parts(), wanted_key).ok,
                    "Replay resurrected a deleted template");
                require(!client.fetch_attachment(saved.uploaded_photo_ids[0]).ok,
                    "Deleted private photo remained readable");
            }
        }
        client.disconnect();
        std::cout << "[ok] portable grouped photo album " << mode << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Photo batch SDK validation failed: " << error.what() << '\n';
        return 1;
    }
}
