#include "transport/control_plane_client.h"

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

} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 4, "Expected owned port, mode and MP4 path");
        const int port = std::stoi(argv[1]);
        require(port > 0 && port <= 65535, "Invalid owned port");
        std::ifstream input(argv[3], std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        require(!bytes.empty(), "Missing owned MP4 fixture");
        telegram_like::client::transport::ControlPlaneClient client;
        require(client.connect("127.0.0.1", static_cast<unsigned short>(port))
            && client.login("alice", "alice_pw", "video_note-template-sdk").ok, "Owner login failed");
        namespace backend = telegram_like::client::backend;
        const std::string id = "local:30200000-0000-4000-8000-000000000077";
        const std::string mode = argv[2];
        if (mode == "invalid") {
            require(!client.quick_reply(id).ok, "Malformed video_note template response was accepted");
        } else {
            backend::QuickReplyUpdate create;
            create.operation = backend::QuickReplyOperation::Create;
            create.revision = 1;
            create.name = "sdk_video_note";
            const auto saved = client.upload_quick_reply_video_note(id, create, "video-message.mp4", bytes, "sdk.video_note.create");
            if (mode == "invalid-upload") {
                require(!saved.ok, "Malformed video_note upload acknowledgement was accepted");
            } else if (mode == "old") {
                require(!saved.ok && saved.messages.empty(), "Unsupported video_note upload returned a successful template");
            } else {
                require(mode == "read" && saved.ok && saved.messages.size() == 1 && saved.messages.front().video_note,
                    "Actual SDK video_note upload failed");
                const auto& video_note = *saved.messages.front().video_note;
                require(video_note.width == 64 && video_note.height == 64 && video_note.duration_ms == 1000
                    && video_note.attachment.id == saved.uploaded_media_id,
                    "SDK video_note duration or identity differs");
                const auto repeated = client.upload_quick_reply_video_note(id, create, "video-message.mp4", bytes, "sdk.video_note.create");
                require(repeated.ok && repeated.replayed && repeated.messages.size() == 1
                    && repeated.messages.front().id == saved.messages.front().id
                    && repeated.messages.front().video_note == saved.messages.front().video_note,
                    "SDK video_note retry changed committed state");
                const auto reopened = client.quick_reply(id);
                require(reopened.ok && reopened.messages.size() == 1
                    && reopened.messages.front().id == saved.messages.front().id
                    && reopened.messages.front().video_note == saved.messages.front().video_note, "SDK video_note reopen differs");
                const auto fetched = client.fetch_attachment(video_note.attachment.attachment_id);
                require(fetched.ok && fetched.content == bytes, "SDK private video_note bytes differ");
                const auto sent = client.send_quick_reply("conv_alice_bob", id, saved.revision,
                    "30200000000000000000000000000077");
                require(sent.ok && sent.messages.size() == 1 && sent.messages.front().document_media
                    && sent.messages.front().document_media->kind == telegram_like::client::media::DocumentMediaKind::VideoNote
                    && sent.messages.front().document_media->duration_ms == 1000, "SDK video_note delivery lost metadata");
                backend::QuickReplyUpdate remove;
                remove.operation = backend::QuickReplyOperation::Delete;
                remove.revision = saved.revision;
                require(client.quick_reply(id, remove).ok
                    && !client.fetch_attachment(video_note.attachment.id).ok, "SDK private video_note deletion failed");
            }
        }
        client.disconnect();
        std::cout << "[ok ] portable video_note template " << mode << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "VideoNote template SDK validation failed: " << error.what() << '\n';
        return 1;
    }
}
