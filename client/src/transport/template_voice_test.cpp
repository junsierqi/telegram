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
        require(argc == 4, "Expected owned port, mode and WAV path");
        const int port = std::stoi(argv[1]);
        require(port > 0 && port <= 65535, "Invalid owned port");
        std::ifstream input(argv[3], std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        require(!bytes.empty(), "Missing owned WAV fixture");
        telegram_like::client::transport::ControlPlaneClient client;
        require(client.connect("127.0.0.1", static_cast<unsigned short>(port))
            && client.login("alice", "alice_pw", "voice-template-sdk").ok, "Owner login failed");
        namespace backend = telegram_like::client::backend;
        const std::string id = "local:30100000-0000-4000-8000-000000000077";
        const std::string mode = argv[2];
        if (mode == "invalid") {
            require(!client.quick_reply(id).ok, "Malformed voice template response was accepted");
        } else {
            backend::QuickReplyUpdate create;
            create.operation = backend::QuickReplyOperation::Create;
            create.revision = 1;
            create.name = "sdk_voice";
            const auto saved = client.upload_quick_reply_voice(id, create, "recording.wav", bytes, "sdk.voice.create");
            if (mode == "invalid-upload") {
                require(!saved.ok, "Malformed voice upload acknowledgement was accepted");
            } else if (mode == "old") {
                require(!saved.ok && saved.messages.empty(), "Unsupported voice upload returned a successful template");
            } else {
                require(mode == "read" && saved.ok && saved.messages.size() == 1 && saved.messages.front().voice,
                    "Actual SDK voice upload failed");
                const auto& voice = *saved.messages.front().voice;
                require(voice.duration_ms == 1000 && voice.attachment.id == saved.uploaded_media_id,
                    "SDK voice duration or identity differs");
                const auto repeated = client.upload_quick_reply_voice(id, create, "recording.wav", bytes, "sdk.voice.create");
                require(repeated.ok && repeated.replayed && repeated.messages.size() == 1
                    && repeated.messages.front().id == saved.messages.front().id
                    && repeated.messages.front().voice == saved.messages.front().voice,
                    "SDK voice retry changed committed state");
                const auto reopened = client.quick_reply(id);
                require(reopened.ok && reopened.messages.size() == 1
                    && reopened.messages.front().id == saved.messages.front().id
                    && reopened.messages.front().voice == saved.messages.front().voice, "SDK voice reopen differs");
                const auto fetched = client.fetch_attachment(voice.attachment.attachment_id);
                require(fetched.ok && fetched.content == bytes, "SDK private voice bytes differ");
                const auto sent = client.send_quick_reply("conv_alice_bob", id, saved.revision,
                    "30100000000000000000000000000077");
                require(sent.ok && sent.messages.size() == 1 && sent.messages.front().document_media
                    && sent.messages.front().document_media->kind == telegram_like::client::media::DocumentMediaKind::Voice
                    && sent.messages.front().document_media->duration_ms == 1000, "SDK voice delivery lost metadata");
                backend::QuickReplyUpdate remove;
                remove.operation = backend::QuickReplyOperation::Delete;
                remove.revision = saved.revision;
                require(client.quick_reply(id, remove).ok
                    && !client.fetch_attachment(voice.attachment.id).ok, "SDK private voice deletion failed");
            }
        }
        client.disconnect();
        std::cout << "[ok ] portable voice template " << mode << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Voice template SDK validation failed: " << error.what() << '\n';
        return 1;
    }
}
