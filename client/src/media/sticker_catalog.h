#pragma once
#include "media/document_media.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace telegram_like::client::media {
// Portable normalized values. IDs and cursors are opaque within provider scope.
struct StickerItem {
    std::string id, attachment_id, filename, mime_type;
    DocumentMedia document;
    std::uint64_t size_bytes = 0;
    bool favorite = false;
    bool operator==(const StickerItem&) const = default;
};
struct EmojiStatusLists {
    std::vector<StickerItem> colored, recent, defaults;
    std::optional<StickerItem> current;
    std::vector<StickerItem> generic_effects;
};
struct OwnedEmojiStatusCollectible {
    std::string id, title, slug;
    StickerItem model, pattern;
    std::uint32_t center_color = 0, edge_color = 0, pattern_color = 0, text_color = 0;
    bool operator==(const OwnedEmojiStatusCollectible&) const = default;
};
struct EmojiStatusRecentEntry {
    std::optional<StickerItem> document;
    std::optional<OwnedEmojiStatusCollectible> collectible;
    bool operator==(const EmojiStatusRecentEntry&) const = default;
};
[[nodiscard]] bool valid_emoji_status_lists(const EmojiStatusLists&);
[[nodiscard]] bool valid_emoji_status_collectibles(const std::vector<OwnedEmojiStatusCollectible>&,
    const EmojiStatusLists& = {});
[[nodiscard]] bool valid_emoji_status_recent(const std::vector<EmojiStatusRecentEntry>&,
    const std::vector<OwnedEmojiStatusCollectible>&, const EmojiStatusLists& = {});
[[nodiscard]] std::optional<std::vector<StickerItem>> compose_emoji_status_items(const EmojiStatusLists&);
enum class StickerGroupKind { Favorites, Recent, Pack };
struct StickerGroup {
    StickerGroupKind kind = StickerGroupKind::Pack;
    std::string id, title;
    bool installed = false;
    std::vector<StickerItem> items;
    bool operator==(const StickerGroup&) const = default;
};
enum class StickerCatalogState { Loading, Ready, Unavailable };
struct StickerRequest {
    std::string actor, query, set_id, offset;
    std::uint64_t serial = 0;
    StickerSetKind set_kind = StickerSetKind::Regular;
    bool operator==(const StickerRequest&) const = default;
};
struct StickerPage {
    StickerRequest request;
    StickerCatalogState state = StickerCatalogState::Unavailable;
    std::string scope, next_offset, error;
    std::uint64_t revision = 0;
    std::vector<StickerGroup> groups;
};
enum class StickerActionKind { SetFavorite, RemoveRecent, SetInstalled, RecordRecent };
struct StickerAction {
    std::string actor, scope, id;
    std::uint64_t revision = 0;
    StickerActionKind kind = StickerActionKind::SetFavorite;
    bool enabled = false;
};
enum class StickerActionStatus { Applied, Unavailable, Stale, Invalid };
struct StickerActionResult {
    StickerActionStatus status = StickerActionStatus::Unavailable;
    std::string error;
};
[[nodiscard]] bool valid_sticker_item(const StickerItem&);
[[nodiscard]] bool valid_sticker_item(const StickerItem&, StickerSetKind);
[[nodiscard]] bool valid_sticker_groups(const std::vector<StickerGroup>&);
[[nodiscard]] bool valid_sticker_groups(const std::vector<StickerGroup>&, StickerSetKind);

// One selector's request state; neither widget ownership nor decoded bytes.
class StickerCatalog {
  public:
    explicit StickerCatalog(std::string actor, StickerSetKind set_kind = StickerSetKind::Regular)
        : actor_(std::move(actor)), set_kind_(set_kind) {}
    StickerRequest begin(std::string query = {}, std::string set_id = {});
    std::optional<StickerRequest> more();
    bool accept(const StickerPage&);
    void invalidate();
    [[nodiscard]] const StickerPage& page() const { return page_; }
    [[nodiscard]] const StickerItem* find(const std::string&) const;

  private:
    std::string actor_;
    StickerSetKind set_kind_;
    StickerRequest pending_;
    StickerPage page_;
    std::vector<std::string> used_offsets_;
    std::uint64_t serial_ = 0;
    bool waiting_ = false, append_ = false;
};
} // namespace telegram_like::client::media
