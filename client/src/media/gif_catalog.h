#pragma once

#include "media/document_media.h"
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace telegram_like::client::media {

// Document GIF subset. Bot inline/photo results require their own send contract.
struct GifItem {
    std::string id;
    std::string attachment_id;
    std::string filename;
    std::string mime_type;
    DocumentMedia document;
    bool saved = false;
    bool operator==(const GifItem&) const = default;
};
enum class GifState { Loading, Ready, Unavailable };
struct GifRequest {
    std::string actor;
    std::string query;
    std::string offset;
    std::uint64_t serial = 0;
    bool operator==(const GifRequest&) const = default;
};
struct GifPage {
    GifRequest request;
    GifState state = GifState::Unavailable;
    std::string scope;
    std::string next_offset;
    std::string error;
    std::uint64_t revision = 0;
    std::vector<GifItem> items;
};
[[nodiscard]] bool valid_gif_item(const GifItem&);

// Per-selector state; portable and independent of transport and UI lifetime.
class GifCatalog {
  public:
    explicit GifCatalog(std::string actor) : actor_(std::move(actor)) {}
    GifRequest begin(std::string query);
    std::optional<GifRequest> more();
    bool accept(const GifPage&);
    void invalidate();
    [[nodiscard]] const GifPage& page() const { return page_; }
    [[nodiscard]] const GifItem* find(const std::string& id) const;

  private:
    std::string actor_;
    GifRequest pending_;
    GifPage page_;
    std::vector<std::string> used_offsets_;
    std::uint64_t serial_ = 0;
    bool waiting_ = false;
    bool append_ = false;
};

} // namespace telegram_like::client::media
