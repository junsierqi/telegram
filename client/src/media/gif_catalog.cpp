#include "media/gif_catalog.h"

#include <algorithm>
#include <utility>

namespace telegram_like::client::media {

bool valid_gif_item(const GifItem& item) {
    return !item.id.empty() && item.id.size() <= 512 && item.id.find('\0') == std::string::npos &&
           !item.attachment_id.empty() && item.attachment_id.size() <= 512 &&
           item.attachment_id.find('\0') == std::string::npos && !item.filename.empty() &&
           item.filename.size() <= 1024 && item.filename.find('\0') == std::string::npos &&
           valid_document_media(item.document) &&
           item.document.kind == DocumentMediaKind::Animation &&
           (item.mime_type == "video/mp4" || item.mime_type == "image/gif");
}

GifRequest GifCatalog::begin(std::string query) {
    pending_ = {actor_, std::move(query), {}, ++serial_};
    waiting_ = true;
    append_ = false;
    used_offsets_.clear();
    page_ = {};
    page_.request = pending_;
    page_.state = GifState::Loading;
    return pending_;
}

std::optional<GifRequest> GifCatalog::more() {
    if (waiting_ || page_.state != GifState::Ready || page_.request.query.empty() ||
        page_.next_offset.empty()) {
        return {};
    }
    pending_ = {actor_, page_.request.query, page_.next_offset, ++serial_};
    waiting_ = true;
    append_ = true;
    return pending_;
}

void GifCatalog::invalidate() {
    ++serial_;
    waiting_ = false;
    append_ = false;
    page_ = {};
    used_offsets_.clear();
}

bool GifCatalog::accept(const GifPage& incoming) {
    if (!waiting_ || incoming.request != pending_ || actor_.empty() || actor_.size() > 512 ||
        pending_.query.size() > 4096) {
        return false;
    }
    if (incoming.state != GifState::Ready && incoming.state != GifState::Unavailable) {
        return false;
    }
    if (incoming.scope.size() > 512 || incoming.next_offset.size() > 4096 ||
        incoming.error.size() > 4096 || incoming.items.size() > 4096) {
        return false;
    }
    if (incoming.state == GifState::Ready && (incoming.scope.empty() || !incoming.revision)) {
        return false;
    }
    if (incoming.request.query.empty() &&
        (!incoming.request.offset.empty() || !incoming.next_offset.empty())) {
        return false;
    }
    if (append_ && incoming.state == GifState::Ready &&
        (incoming.scope != page_.scope || incoming.revision != page_.revision)) {
        return false;
    }

    auto combined = append_ ? page_.items : std::vector<GifItem>();
    for (const auto& item : incoming.items) {
        if (!valid_gif_item(item) || (incoming.request.query.empty() && !item.saved)) {
            return false;
        }
        const auto found =
            std::find_if(combined.begin(), combined.end(),
                         [&](const auto& existing) { return existing.id == item.id; });
        if (found == combined.end()) {
            combined.push_back(item);
        } else if (*found != item) {
            return false;
        }
    }
    if (combined.size() > 4096) {
        return false;
    }

    const auto added_count = combined.size() - (append_ ? page_.items.size() : 0);
    auto next_page = incoming;
    if (incoming.state == GifState::Ready) {
        next_page.items = std::move(combined);
        const bool repeated_offset = incoming.next_offset == pending_.offset ||
                                     std::find(used_offsets_.begin(), used_offsets_.end(),
                                               incoming.next_offset) != used_offsets_.end();
        if (!added_count || repeated_offset) {
            next_page.next_offset.clear();
        }
    } else {
        next_page.items.clear();
        next_page.next_offset.clear();
    }
    if (!pending_.offset.empty()) {
        used_offsets_.push_back(pending_.offset);
    }
    page_ = std::move(next_page);
    waiting_ = false;
    append_ = false;
    return true;
}

const GifItem* GifCatalog::find(const std::string& id) const {
    if (page_.state != GifState::Ready || waiting_) {
        return nullptr;
    }
    const auto found = std::find_if(page_.items.begin(), page_.items.end(),
                                    [&](const auto& item) { return item.id == id; });
    return found == page_.items.end() ? nullptr : &*found;
}

} // namespace telegram_like::client::media
