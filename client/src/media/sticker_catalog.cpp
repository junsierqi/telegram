#include "media/sticker_catalog.h"
#include <algorithm>
#include <map>
#include <set>

namespace telegram_like::client::media {
namespace {
bool valid_catalog_token(const std::string& value, std::size_t maximum = 512) {
    return !value.empty() && value.size() <= maximum && value.find('\0') == std::string::npos;
}
auto group_key(const StickerGroup& group) { return std::pair(group.kind, group.id); }
} // namespace
bool valid_sticker_item(const StickerItem& item) {
    return valid_sticker_item(item, StickerSetKind::Regular);
}
bool valid_sticker_item(const StickerItem& item, StickerSetKind set_kind) {
    return valid_catalog_token(item.id) && valid_catalog_token(item.attachment_id) &&
           valid_catalog_token(item.filename, 1024) && is_sticker(item.document, item.mime_type) &&
           (set_kind == StickerSetKind::Regular || set_kind == StickerSetKind::CustomEmoji) &&
           item.document.sticker->set_kind == set_kind &&
           item.document.sticker->alt.size() <= 4096 &&
           item.document.sticker->set_id.size() <= 512 && item.size_bytes > 0 &&
           item.size_bytes <= maximum_sticker_bytes;
}
bool valid_sticker_groups(const std::vector<StickerGroup>& groups) {
    return valid_sticker_groups(groups, StickerSetKind::Regular);
}
bool valid_sticker_groups(const std::vector<StickerGroup>& groups, StickerSetKind set_kind) {
    if (groups.size() > 512 || (set_kind != StickerSetKind::Regular
        && set_kind != StickerSetKind::CustomEmoji)) {
        return false;
    }
    std::set<std::pair<StickerGroupKind, std::string>> keys;
    std::map<std::string, StickerItem> canonical;
    std::size_t total = 0;
    for (const auto& group : groups) {
        if (group.kind != StickerGroupKind::Favorites && group.kind != StickerGroupKind::Recent &&
            group.kind != StickerGroupKind::Pack) {
            return false;
        }
        if ((group.kind == StickerGroupKind::Pack ? !valid_catalog_token(group.id)
                                                  : !group.id.empty()) ||
            !valid_catalog_token(group.title, 1024) || !keys.insert(group_key(group)).second) {
            return false;
        }
        if ((total += group.items.size()) > 8192) {
            return false;
        }
        std::set<std::string> ids;
        for (const auto& item : group.items) {
            if (!valid_sticker_item(item, set_kind) || !ids.insert(item.id).second ||
                (group.kind == StickerGroupKind::Favorites && !item.favorite) ||
                (group.kind == StickerGroupKind::Pack &&
                 item.document.sticker->set_id != group.id)) {
                return false;
            }
            const auto [existing_entry, inserted] = canonical.emplace(item.id, item);
            if (!inserted && existing_entry->second != item) {
                return false;
            }
        }
    }
    return true;
}
bool valid_emoji_status_lists(const EmojiStatusLists& lists) {
    if (lists.colored.size() > 120 || lists.defaults.size() > 120 || lists.recent.size() > 40
            || lists.generic_effects.size() > 120) {
        return false;
    }
    std::map<std::string, StickerItem> canonical;
    const auto accept = [&](const StickerItem& item, StickerSetKind kind = StickerSetKind::CustomEmoji) {
        if (!valid_sticker_item(item, kind)) {
            return false;
        }
        const auto [position, inserted] = canonical.emplace(item.id, item);
        return inserted || position->second == item;
    };
    for (const auto* list : {&lists.colored, &lists.recent, &lists.defaults}) {
        std::set<std::string> identifiers;
        for (const auto& item : *list) {
            if (!identifiers.insert(item.id).second || !accept(item)) {
                return false;
            }
        }
    }
    if (lists.current && !accept(*lists.current)) {
        return false;
    }
    std::set<std::string> effects;
    std::string effect_set;
    for (const auto& item : lists.generic_effects) {
        if (!accept(item, StickerSetKind::Regular) || item.document.sticker->set_id.empty()
                || !effects.insert(item.id).second) {
            return false;
        }
        if (effect_set.empty()) {
            effect_set = item.document.sticker->set_id;
        } else if (item.document.sticker->set_id != effect_set) {
            return false;
        }
    }
    return true;
}

bool valid_emoji_status_collectibles(const std::vector<OwnedEmojiStatusCollectible>& items,
        const EmojiStatusLists& lists) {
    if (items.size() > 120 || !valid_emoji_status_lists(lists)) {
        return false;
    }
    std::map<std::string, StickerItem> canonical;
    const auto accept = [&](const StickerItem& item) {
        if (!item.document.sticker || !valid_sticker_item(item, item.document.sticker->set_kind)) {
            return false;
        }
        const auto [position, inserted] = canonical.emplace(item.id, item);
        return inserted || position->second == item;
    };
    for (const auto* list : {&lists.colored, &lists.recent, &lists.defaults, &lists.generic_effects}) {
        for (const auto& item : *list) {
            if (!accept(item)) {
                return false;
            }
        }
    }
    if (lists.current && !accept(*lists.current)) {
        return false;
    }
    std::set<std::string> identifiers;
    for (const auto& item : items) {
        if (!valid_catalog_token(item.id) || !valid_catalog_token(item.title, 256)
                || !valid_catalog_token(item.slug, 128) || !identifiers.insert(item.id).second
                || !std::all_of(item.slug.begin(), item.slug.end(), [](unsigned char ch) {
                    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')
                        || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
                }) || item.center_color > 0xFFFFFF || item.edge_color > 0xFFFFFF
                || item.pattern_color > 0xFFFFFF || item.text_color > 0xFFFFFF
                || !accept(item.model) || !accept(item.pattern)) {
            return false;
        }
    }
    return true;
}

bool valid_emoji_status_recent(const std::vector<EmojiStatusRecentEntry>& recent,
        const std::vector<OwnedEmojiStatusCollectible>& owned, const EmojiStatusLists& lists) {
    if (recent.size() > 40 || !valid_emoji_status_collectibles(owned, lists)) {
        return false;
    }
    std::map<std::string, StickerItem> canonical;
    const auto accept = [&](StickerItem item) {
        item.favorite = false;
        const auto [position, inserted] = canonical.emplace(item.id, item);
        return inserted || position->second == item;
    };
    for (const auto* items : {&lists.colored, &lists.recent, &lists.defaults, &lists.generic_effects}) {
        for (const auto& item : *items) {
            if (!accept(item)) {
                return false;
            }
        }
    }
    if (lists.current && !accept(*lists.current)) {
        return false;
    }
    for (const auto& item : owned) {
        if (!accept(item.model) || !accept(item.pattern)) {
            return false;
        }
    }
    std::set<std::pair<bool, std::string>> seen;
    for (const auto& entry : recent) {
        if (entry.document.has_value() == entry.collectible.has_value()) {
            return false;
        }
        if (entry.document) {
            if (!valid_sticker_item(*entry.document, StickerSetKind::CustomEmoji)
                    || !accept(*entry.document) || !seen.emplace(false, entry.document->id).second) {
                return false;
            }
        } else {
            auto item = *entry.collectible;
            item.model.favorite = item.pattern.favorite = false;
            const bool matches = std::any_of(owned.begin(), owned.end(), [&](auto candidate) {
                candidate.model.favorite = candidate.pattern.favorite = false;
                return candidate == item;
            });
            if (!matches || !seen.emplace(true, item.id).second) {
                return false;
            }
        }
    }
    return true;
}

std::optional<std::vector<StickerItem>> compose_emoji_status_items(const EmojiStatusLists& lists) {
    if (!valid_emoji_status_lists(lists)) {
        return {};
    }
    std::vector<StickerItem> result;
    std::set<std::string> seen;
    const auto append = [&](const StickerItem& item) {
        if (seen.insert(item.id).second) {
            result.push_back(item);
        }
    };
    for (std::size_t index = 0; index < std::min<std::size_t>(7, lists.colored.size()); ++index) {
        append(lists.colored[index]);
    }
    for (const auto* list : {&lists.recent, &lists.defaults}) {
        for (const auto& item : *list) {
            append(item);
        }
    }
    if (lists.current) {
        append(*lists.current);
    }
    return result;
}

StickerRequest StickerCatalog::begin(std::string query, std::string set_id) {
    pending_ = {actor_, std::move(query), std::move(set_id), {}, ++serial_, set_kind_};
    waiting_ = true;
    append_ = false;
    used_offsets_.clear();
    page_ = {};
    page_.request = pending_;
    page_.state = StickerCatalogState::Loading;
    return pending_;
}
std::optional<StickerRequest> StickerCatalog::more() {
    if (waiting_ || page_.state != StickerCatalogState::Ready || page_.next_offset.empty()) {
        return {};
    }
    pending_ = {actor_, page_.request.query, page_.request.set_id, page_.next_offset, ++serial_, set_kind_};
    waiting_ = true;
    append_ = true;
    return pending_;
}
void StickerCatalog::invalidate() {
    ++serial_;
    waiting_ = false;
    append_ = false;
    page_ = {};
    used_offsets_.clear();
}
bool StickerCatalog::accept(const StickerPage& incoming) {
    if (!waiting_ || incoming.request != pending_ || !valid_catalog_token(actor_) ||
        (set_kind_ != StickerSetKind::Regular && set_kind_ != StickerSetKind::CustomEmoji) ||
        pending_.query.size() > 4096 || pending_.set_id.size() > 512 ||
        (!pending_.query.empty() && !pending_.set_id.empty()) || pending_.offset.size() > 4096) {
        return false;
    }
    if (incoming.state != StickerCatalogState::Ready &&
        incoming.state != StickerCatalogState::Unavailable) {
        return false;
    }
    if (incoming.scope.size() > 512 || incoming.error.size() > 4096 ||
        incoming.next_offset.size() > 4096) {
        return false;
    }
    if (incoming.state == StickerCatalogState::Unavailable) {
        if (!incoming.groups.empty() || !incoming.next_offset.empty()) {
            return false;
        }
        page_ = incoming;
        waiting_ = append_ = false;
        return true;
    }
    if (!valid_catalog_token(incoming.scope) || !incoming.revision ||
        !valid_sticker_groups(incoming.groups, set_kind_)) {
        return false;
    }
    if (append_ && (incoming.scope != page_.scope || incoming.revision != page_.revision)) {
        return false;
    }
    if (!pending_.set_id.empty() &&
        std::any_of(incoming.groups.begin(), incoming.groups.end(), [&](const auto& group) {
            return group.kind != StickerGroupKind::Pack || group.id != pending_.set_id;
        })) {
        return false;
    }
    auto combined = append_ ? page_.groups : std::vector<StickerGroup>();
    std::size_t added = 0;
    for (const auto& group : incoming.groups) {
        auto destination =
            std::find_if(combined.begin(), combined.end(), [&](const auto& existing) {
                return group_key(existing) == group_key(group);
            });
        if (destination == combined.end()) {
            combined.push_back(group);
            added += group.items.size();
            continue;
        }
        if (destination->title != group.title || destination->installed != group.installed) {
            return false;
        }
        for (const auto& item : group.items) {
            const auto old =
                std::find_if(destination->items.begin(), destination->items.end(),
                             [&](const auto& existing) { return existing.id == item.id; });
            if (old == destination->items.end()) {
                destination->items.push_back(item);
                ++added;
            } else if (*old != item) {
                return false;
            }
        }
    }
    if (!valid_sticker_groups(combined, set_kind_)) {
        return false;
    }
    auto next = incoming;
    next.groups = std::move(combined);
    if (!added || next.next_offset == pending_.offset ||
        std::find(used_offsets_.begin(), used_offsets_.end(), next.next_offset) !=
            used_offsets_.end()) {
        next.next_offset.clear();
    }
    if (!pending_.offset.empty()) {
        used_offsets_.push_back(pending_.offset);
    }
    page_ = std::move(next);
    waiting_ = append_ = false;
    return true;
}
const StickerItem* StickerCatalog::find(const std::string& id) const {
    if (waiting_ || page_.state != StickerCatalogState::Ready) {
        return nullptr;
    }
    for (const auto& group : page_.groups) {
        for (const auto& item : group.items) {
            if (item.id == id) {
                return &item;
            }
        }
    }
    return nullptr;
}
} // namespace telegram_like::client::media
