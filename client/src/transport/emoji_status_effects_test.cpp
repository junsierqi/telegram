#include "transport/control_plane_client.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace transport = telegram_like::client::transport;
namespace backend = telegram_like::client::backend;
namespace media = telegram_like::client::media;

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 4, "Expected owned port, mode and original-byte directory");
        const int port = std::stoi(argv[1]);
        require(port > 0 && port <= 65535, "Invalid owned port");
        transport::ControlPlaneClient client;
        require(client.connect("127.0.0.1", static_cast<unsigned short>(port))
            && client.login("alice", "alice_pw", "status-effects-sdk").ok, "Owner login failed");
        const std::string mode = argv[2];
        const auto catalog = client.emoji_status_catalog("u_alice");
        if (mode == "invalid") {
            require(!catalog.ok && catalog.error_code == "bad_response", "Malformed effect catalogue accepted");
        } else if (mode == "old") {
            require(!catalog.ok, "Unsupported catalogue synthesized success");
        } else {
            require(catalog.ok && catalog.status.ok && catalog.user_id == "u_alice"
                && media::valid_emoji_status_lists(catalog.lists), "Typed effect catalogue failed");
            const auto choices = media::compose_emoji_status_items(catalog.lists);
            require(choices && choices->size() == 3, "Effects changed the custom status choices");
            require(!client.emoji_status_catalog("u_bob").ok, "Foreign effect actor accepted");
            if (mode == "legacy") {
                require(catalog.lists.generic_effects.empty(), "Old missing field invented effects");
            } else {
                require(mode == "read" && catalog.lists.generic_effects.size() == 3,
                    "Expected three configured real effect documents");
                for (const auto& item : catalog.lists.generic_effects) {
                    require(media::valid_sticker_item(item, media::StickerSetKind::Regular),
                        "Effect is not a regular document");
                    for (const auto& choice : *choices) {
                        require(choice.id != item.id, "Effect became a status choice");
                    }
                    const auto filename = std::filesystem::path(item.filename);
                    require(!filename.is_absolute() && filename == filename.filename(),
                        "Expected an owned original-byte filename");
                    std::ifstream source(std::filesystem::path(argv[3]) / filename, std::ios::binary);
                    require(source.good(), "Original effect bytes missing");
                    const std::string original(std::istreambuf_iterator<char>(source), {});
                    const auto fetched = client.fetch_attachment(item.attachment_id);
                    require(fetched.ok && fetched.content == original && fetched.size_bytes == item.size_bytes
                        && fetched.mime_type == item.mime_type, "Effect bytes or metadata changed");
                }
                const auto rejected = client.emoji_status(backend::EmojiStatusUpdate{
                    {}, 0, catalog.status.revision, catalog.lists.generic_effects.front().id});
                require(!rejected.ok && rejected.error_code == "invalid_input_payload"
                    && client.emoji_status().revision == catalog.status.revision,
                    "Regular effect was written as a status");
            }
        }
        client.disconnect();
        std::cout << "[ok ] portable generic status SDK " << mode << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Status effect SDK failed: " << error.what() << '\n';
        return 1;
    }
}
