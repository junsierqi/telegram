#include "app_desktop/tests/preview_document_media_test.h"
#include "app_desktop/preview_backend.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace {
namespace backend = telegram_like::client::backend;
namespace desktop = telegram_like::client::app_desktop;
namespace media = telegram_like::client::media;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

backend::SyncedConversation conversation(const std::string& id) {
    backend::SyncedConversation result;
    result.conversation_id = id;
    result.title = id;
    result.participant_user_ids = {"alice", "bob"};
    result.peer_kind = "user";
    return result;
}

backend::SyncedConversation snapshot(backend::ChatBackend& provider, const std::string& id) {
    const auto sync = provider.conversation_sync();
    require(sync.ok, "Preview sync failed");
    const auto found = std::find_if(sync.conversations.begin(), sync.conversations.end(),
                                    [&](const auto& value) { return value.conversation_id == id; });
    require(found != sync.conversations.end(), "Preview conversation missing");
    return *found;
}

void verify() {
    backend::SyncResult initial;
    initial.ok = true;
    initial.conversations = {conversation("source"), conversation("target")};
    auto provider = desktop::make_preview_backend(initial, "alice");
    const std::string bytes("owned\0media", 11);
    const std::vector<std::pair<media::DocumentMedia, std::string>> cases = {
        {{media::DocumentMediaKind::Voice, 0, 0, 1500, {}}, "audio/wav"},
        {{media::DocumentMediaKind::Music, 0, 0, 2000, {}}, "audio/mpeg"},
        {{media::DocumentMediaKind::VideoNote, 240, 240, 2500, {}}, "video/mp4"},
        {{media::DocumentMediaKind::Animation, 320, 200, 3000, {}}, "image/gif"},
        {{media::DocumentMediaKind::File, 320, 200, 0, {}}, "image/png"},
        {{media::DocumentMediaKind::Sticker, 512, 512, 0, media::StickerDocument{}}, "image/webp"},
    };
    for (const auto& [attributes, mime] : cases) {
        const auto sent =
            provider->send_attachment_with_document_media("source", "", "owned-media", mime, bytes, attributes);
        require(sent.ok, "Typed preview attachment rejected");
        require(sent.document_media == attributes && sent.text.empty() && !sent.attachment_id.empty(),
                "Typed preview ACK lost media attributes or empty caption");
        require(snapshot(*provider, "source").messages.back().document_media == attributes,
                "Typed preview sync lost media attributes");
        const auto fetched = provider->fetch_attachment(sent.attachment_id);
        require(fetched.ok && fetched.content == bytes && fetched.mime_type == mime,
                "Typed preview attachment content changed");
        const auto forwarded = provider->forward_message("source", sent.message_id, "target");
        require(forwarded.ok && forwarded.document_media == attributes && forwarded.text.empty(),
                "Forwarded preview ACK lost media attributes or empty caption");
        require(snapshot(*provider, "target").messages.back().document_media == attributes,
                "Forwarded preview sync lost media attributes");

        std::vector<std::pair<std::size_t, std::size_t>> progress;
        const auto chunked = provider->send_attachment_chunked_with_document_media(
            "source", "caption", "chunked-media", mime, bytes, attributes,
            [&](auto done, auto total) { progress.emplace_back(done, total); }, 3);
        require(chunked.ok && chunked.document_media == attributes, "Chunked preview ACK lost media attributes");
        require(progress ==
                    std::vector<std::pair<std::size_t, std::size_t>>{{0, bytes.size()}, {bytes.size(), bytes.size()}},
                "Chunked preview progress lost byte counts");
    }
    const auto unchanged = snapshot(*provider, "source").messages.size();
    const auto reject = [&](media::DocumentMedia attributes, const std::string& mime,
                            const std::string& content = "invalid") {
        std::size_t callbacks = 0;
        const auto direct =
            provider->send_attachment_with_document_media("source", "", "invalid", mime, content, attributes);
        const auto chunked = provider->send_attachment_chunked_with_document_media(
            "source", "", "invalid", mime, content, attributes, [&](auto, auto) { ++callbacks; }, 3);
        require(!direct.ok && !chunked.ok && direct.error_code == "invalid_document_media" &&
                    chunked.error_code == "invalid_document_media" && callbacks == 0,
                "Invalid typed preview input was accepted or began upload");
        require(snapshot(*provider, "source").messages.size() == unchanged,
                "Invalid typed preview input created a message");
    };
    reject(cases.front().first, "image/png");
    reject({media::DocumentMediaKind::Voice, 0, 0, -1, {}}, "audio/wav");
    reject({media::DocumentMediaKind::Music, 32, 32, 0, {}}, "audio/mpeg");
    reject({media::DocumentMediaKind::VideoNote, 320, 240, 1500, {}}, "video/mp4");
    reject({media::DocumentMediaKind::Animation, 0, 200, 1500, {}}, "image/gif");
    reject(cases.back().first, "audio/wav");
    reject(cases.back().first, "image/webp", std::string(media::maximum_sticker_bytes + 1, 'x'));
    const auto legacy = provider->send_attachment("source", "legacy", "ordinary", "application/octet-stream", bytes);
    require(legacy.ok && !legacy.document_media && !snapshot(*provider, "source").messages.back().document_media,
            "Untyped preview attachment acquired invented attributes");
    std::cout << "[ok] isolated preview typed media ACK/sync/forward/content/progress and invalid-before-write\n";
}
} // namespace

int telegram_like::client::app_desktop::run_preview_document_media_test() {
    try {
        verify();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Preview document media failed: " << error.what() << '\n';
        return 1;
    }
}
