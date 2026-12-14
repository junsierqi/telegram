#include "transport/control_plane_client.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <stdexcept>

namespace transport = telegram_like::client::transport;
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
            && client.login("alice", "alice_pw", "owned-collectible-sdk").ok, "Owner login failed");
        const std::string mode = argv[2];
        if (mode == "invalid-status") {
            const auto status = client.emoji_status();
            require(!status.ok && status.error_code == "bad_response", "Malformed collectible current accepted");
            client.disconnect();
            std::cout << "[ok ] portable owned status malformed current rejected\n";
            return 0;
        }
        const auto catalog = client.emoji_status_catalog("u_alice");
        if (mode == "invalid") {
            require(!catalog.ok && catalog.error_code == "bad_response", "Malformed owned inventory accepted");
        } else if (mode == "old") {
            require(!catalog.ok, "Unsupported inventory synthesized success");
        } else {
            require(catalog.ok && catalog.status.ok && catalog.user_id == "u_alice"
                && media::valid_emoji_status_collectibles(catalog.collectibles, catalog.lists),
                "Typed owned inventory failed");
            require(!client.emoji_status_catalog("u_bob").ok, "Foreign inventory actor accepted");
            if (mode == "legacy") {
                require(catalog.collectibles.empty() && !catalog.collectibles_revision,
                    "Old missing fields invented owned inventory");
            } else {
                require((mode == "read" || mode == "write")
                    && catalog.collectibles.size() == 3 && catalog.collectibles_revision == 1,
                    "Expected actual three-item private inventory");
                require(catalog.collectibles[0].id != catalog.collectibles[1].id
                    && catalog.collectibles[0].model == catalog.collectibles[1].model,
                    "Shared model collapsed distinct collectible identities");
                std::set<std::string> identities;
                std::set<media::StickerFormat> formats;
                std::set<media::StickerSetKind> kinds;
                for (const auto& item : catalog.collectibles) {
                    require(identities.insert(item.id).second && item.center_color == 0x226699
                        && item.edge_color == 0x113355 && item.pattern_color == 0x88BBDD
                        && item.text_color == 0xFFFFFF, "Owned identity or colors changed");
                    for (const auto* asset : {&item.model, &item.pattern}) {
                        formats.insert(asset->document.sticker->format);
                        kinds.insert(asset->document.sticker->set_kind);
                        const auto filename = std::filesystem::path(asset->filename);
                        require(!filename.is_absolute() && filename == filename.filename(),
                            "Expected an owned original-byte filename");
                        std::ifstream source(std::filesystem::path(argv[3]) / filename, std::ios::binary);
                        require(source.good(), "Original owned media bytes missing");
                        const std::string original(std::istreambuf_iterator<char>(source), {});
                        const auto fetched = client.fetch_attachment(asset->attachment_id);
                        require(fetched.ok && fetched.content == original && fetched.size_bytes == asset->size_bytes
                            && fetched.mime_type == asset->mime_type, "Owned media bytes or metadata changed");
                    }
                }
                require(formats.size() == 3 && kinds.size() == 2, "Owned three-format/two-role coverage missing");
                if (mode == "write") {
                    auto previous = client.emoji_status();
                    require(previous.ok, "Initial owned status get failed");
                    for (const auto& item : catalog.collectibles) {
                        telegram_like::client::backend::EmojiStatusUpdate update;
                        update.collectible_id = item.id;
                        update.revision = previous.revision;
                        const auto saved = client.emoji_status(update);
                        require(saved.ok && saved.collectible && saved.collectible->id == item.id
                            && saved.document && saved.document->id == item.model.id
                            && saved.revision == previous.revision + 1 && !saved.expires_at_ms,
                            "SDK owned status did not preserve identity/model/revision");
                        require(client.emoji_status().collectible == saved.collectible,
                            "SDK owned current readback changed canonical metadata");
                        previous = saved;
                    }
                    const auto history = client.emoji_status_catalog("u_alice");
                    require(history.ok && history.recent_statuses.size() == 3
                        && history.status.collectible && !history.lists.current,
                        "SDK typed Recent/current confused ordinary media role");
                    for (std::size_t index = 0; index != 3; ++index) {
                        require(history.recent_statuses[index].collectible
                            && history.recent_statuses[index].collectible->id == catalog.collectibles[2 - index].id,
                            "SDK typed Recent order or distinct identity changed");
                    }
                    telegram_like::client::backend::EmojiStatusUpdate clear;
                    clear.revision = previous.revision;
                    const auto cleared = client.emoji_status(clear);
                    require(cleared.ok && !cleared.document && !cleared.collectible,
                        "SDK owned status Clear failed");
                }
            }
        }
        client.disconnect();
        std::cout << "[ok ] portable owned collectible SDK " << mode << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Owned collectible SDK failed: " << error.what() << '\n';
        return 1;
    }
}
