#include "media/sticker_catalog.h"
#include <cstdlib>
#include <iostream>
using namespace telegram_like::client::media;
void check(bool condition) {
    if (!condition) {
        std::abort();
    }
}
int main() {
    StickerItem a{"a",
                  "attachment-a",
                  "a.webp",
                  "image/webp",
                  {DocumentMediaKind::Sticker, 64, 64, 0,
                   StickerDocument{StickerFormat::Webp, StickerSetKind::Regular, "square", "set"}},
                  100,
                  true};
    auto b = a;
    b.id = "b";
    b.attachment_id = "attachment-b";
    StickerGroup favorites{StickerGroupKind::Favorites, {}, "Favorite stickers", false, {a}};
    StickerGroup pack{StickerGroupKind::Pack, "set", "Squares", true, {a, b}};
    check(valid_sticker_item(a) && valid_sticker_groups({favorites, pack}));
    auto bad = a;
    bad.size_bytes = maximum_sticker_bytes + 1;
    check(!valid_sticker_item(bad));
    bad = a;
    bad.mime_type = "video/mp4";
    check(!valid_sticker_item(bad));
    bad = a;
    bad.document.sticker->set_kind = StickerSetKind::CustomEmoji;
    check(!valid_sticker_item(bad));
    auto wrong = pack;
    wrong.id = "wrong";
    check(!valid_sticker_groups({wrong}));
    wrong = pack;
    wrong.items.push_back(a);
    check(!valid_sticker_groups({wrong}));
    wrong = pack;
    wrong.items[0].favorite = false;
    check(!valid_sticker_groups({favorites, wrong}));
    StickerCatalog s("alice");
    auto old = s.begin("old"), q = s.begin("square");
    StickerPage p{q, StickerCatalogState::Ready, "scope", "opaque:A?+", {}, 3, {pack}};
    auto stale = p;
    stale.request = old;
    check(!s.accept(stale));
    check(s.accept(p) && s.find("a"));
    auto more = s.more();
    check(more && more->offset == "opaque:A?+" && !s.find("a") && !s.more());
    auto c = a;
    c.id = "c";
    c.attachment_id = "attachment-c";
    p.request = *more;
    p.groups[0].items = {b, c};
    p.next_offset = "opaque:B";
    p.revision = 4;
    check(!s.accept(p));
    p.revision = 3;
    p.scope = "other";
    check(!s.accept(p));
    p.scope = "scope";
    check(s.accept(p) && s.page().groups[0].items.size() == 3);
    more = s.more();
    auto d = c;
    d.id = "d";
    p.request = *more;
    p.groups[0].items = {d};
    p.next_offset = "opaque:A?+";
    check(s.accept(p) && s.page().next_offset.empty() &&
          !s.more()); // Earlier cursor cycle, not just self-loop.
    q = s.begin();
    p = {q, StickerCatalogState::Ready, "scope", {}, {}, 5, {favorites, pack}};
    check(s.accept(p) && s.find("b"));
    q = s.begin();
    p.request = q;
    p.groups = {favorites, wrong};
    check(!s.accept(p) && s.page().groups.empty());
    p.groups = {};
    check(s.accept(p));
    q = s.begin("square", "set");
    p.request = q;
    check(!s.accept(p));
    q = s.begin({}, "set");
    p.request = q;
    p.groups = {favorites};
    check(!s.accept(p));
    p.groups = {pack};
    check(s.accept(p));
    q = s.begin("failure");
    p = {q, StickerCatalogState::Unavailable, {}, {}, "Unavailable", 0, {}};
    check(s.accept(p) && !s.find("a"));
    q = s.begin("reset");
    s.invalidate();
    p.request = q;
    check(!s.accept(p));
    StickerCatalog anonymous("");
    p = {anonymous.begin(), StickerCatalogState::Ready, "scope", {}, {}, 1, {pack}};
    check(!anonymous.accept(p));
    auto custom = a;
    custom.document.sticker->set_kind = StickerSetKind::CustomEmoji;
    custom.document.sticker->text_color = true;
    check(!valid_sticker_item(custom));
    check(valid_sticker_item(custom, StickerSetKind::CustomEmoji));
    for (const auto format : {StickerFormat::Tgs, StickerFormat::Webm}) {
        auto animated = custom;
        animated.document.sticker->format = format;
        animated.mime_type = format == StickerFormat::Tgs ? "application/x-tgsticker" : "video/webm";
        check(valid_sticker_item(animated, StickerSetKind::CustomEmoji));
        check(!valid_sticker_item(animated));
    }
    check(!valid_sticker_item(a, StickerSetKind::CustomEmoji));
    auto masks = custom;
    masks.document.sticker->set_kind = StickerSetKind::Masks;
    masks.document.sticker->text_color = false;
    check(!valid_sticker_item(masks, StickerSetKind::Masks));
    check(!valid_sticker_groups({}, StickerSetKind::Masks));
    StickerGroup custom_pack{StickerGroupKind::Pack, "set", "Custom documents", true, {custom}};
    StickerCatalog custom_catalog("alice", StickerSetKind::CustomEmoji);
    const auto custom_request = custom_catalog.begin("custom");
    check(custom_request.set_kind == StickerSetKind::CustomEmoji);
    p = {custom_request, StickerCatalogState::Ready, "custom-scope", "custom-next", {}, 1, {pack}};
    check(!custom_catalog.accept(p));
    p.groups = {custom_pack};
    auto wrong_kind = p;
    wrong_kind.request.set_kind = StickerSetKind::Regular;
    check(!custom_catalog.accept(wrong_kind));
    check(custom_catalog.accept(p) && custom_catalog.find(custom.id));
    const auto custom_more = custom_catalog.more();
    check(custom_more && custom_more->set_kind == StickerSetKind::CustomEmoji);
    p.request = *custom_more;
    p.groups = {pack};
    check(!custom_catalog.accept(p));
    p.groups.clear();
    p.next_offset.clear();
    check(custom_catalog.accept(p) && !custom_catalog.more());
    StickerCatalog invalid_kind("alice", StickerSetKind::Masks);
    p = {invalid_kind.begin(), StickerCatalogState::Unavailable, {}, {}, "Unavailable", 0, {}};
    check(!invalid_kind.accept(p));
    std::vector<StickerItem> status_items;
    for (int index = 0; index < 121; ++index) {
        auto item = custom;
        item.id = "status-" + std::to_string(index);
        item.attachment_id = "status-attachment-" + std::to_string(index);
        status_items.push_back(std::move(item));
    }
    EmojiStatusLists lists;
    lists.colored.assign(status_items.begin(), status_items.begin() + 9);
    lists.recent = {status_items[1], status_items[9], status_items[0]};
    lists.defaults = {status_items[9], status_items[8], status_items[10]};
    lists.current = status_items[11];
    const auto composed = compose_emoji_status_items(lists);
    const std::vector<std::string> expected_status_ids{
        "status-0", "status-1", "status-2", "status-3", "status-4", "status-5", "status-6",
        "status-9", "status-8", "status-10", "status-11"};
    check(composed && composed->size() == expected_status_ids.size());
    for (std::size_t index = 0; index < expected_status_ids.size(); ++index) {
        check((*composed)[index].id == expected_status_ids[index]);
    }
    lists.current = status_items[0];
    check(compose_emoji_status_items(lists)->size() == 10);
    auto invalid_lists = lists;
    invalid_lists.current->filename = "contradictory.webp";
    check(!valid_emoji_status_lists(invalid_lists) && !compose_emoji_status_items(invalid_lists));
    invalid_lists = lists;
    invalid_lists.recent.push_back(status_items[1]);
    check(!valid_emoji_status_lists(invalid_lists));
    invalid_lists = lists;
    invalid_lists.defaults.front().favorite = !invalid_lists.defaults.front().favorite;
    check(!valid_emoji_status_lists(invalid_lists));
    invalid_lists = lists;
    invalid_lists.colored = status_items;
    check(!valid_emoji_status_lists(invalid_lists));
    invalid_lists = lists;
    invalid_lists.recent.assign(status_items.begin(), status_items.begin() + 41);
    check(!valid_emoji_status_lists(invalid_lists));
    invalid_lists = lists;
    invalid_lists.current = a;
    check(!valid_emoji_status_lists(invalid_lists));
    const auto empty_status = compose_emoji_status_items({});
    check(empty_status && empty_status->empty());
    auto effect = a;
    effect.id = "generic-effect";
    effect.attachment_id = "generic-attachment";
    lists.generic_effects = {effect};
    check(valid_emoji_status_lists(lists) && compose_emoji_status_items(lists)->size() == 10);
    invalid_lists = lists;
    invalid_lists.generic_effects.push_back(effect);
    check(!valid_emoji_status_lists(invalid_lists));
    invalid_lists = lists;
    invalid_lists.generic_effects.front() = custom;
    check(!valid_emoji_status_lists(invalid_lists));
    invalid_lists = lists;
    invalid_lists.generic_effects.front().id = lists.colored.front().id;
    check(!valid_emoji_status_lists(invalid_lists));
    invalid_lists = lists;
    invalid_lists.generic_effects.front().document.sticker->set_id.clear();
    check(!valid_emoji_status_lists(invalid_lists));
    invalid_lists = lists;
    effect.id = "second-generic";
    effect.document.sticker->set_id = "other-pack";
    invalid_lists.generic_effects.push_back(effect);
    check(!valid_emoji_status_lists(invalid_lists));
    invalid_lists = lists;
    invalid_lists.generic_effects.resize(121, effect);
    check(!valid_emoji_status_lists(invalid_lists));
    const OwnedEmojiStatusCollectible collectible{"owned-one", "Owned model", "OwnedModel-1",
        status_items[0], lists.generic_effects.front(), 0x123456, 0x234567, 0x345678, 0xFFFFFF};
    auto second_collectible = collectible;
    second_collectible.id = "owned-two";
    auto owned = std::vector{collectible, second_collectible};
    check(valid_emoji_status_collectibles(owned, lists));
    std::vector<EmojiStatusRecentEntry> typed_recent{
        {std::nullopt, collectible}, {std::nullopt, second_collectible}, {status_items[0], std::nullopt}};
    check(valid_emoji_status_recent(typed_recent, owned, lists));
    auto invalid_recent = typed_recent;
    invalid_recent.push_back(typed_recent.front());
    check(!valid_emoji_status_recent(invalid_recent, owned, lists));
    invalid_recent = typed_recent;
    invalid_recent[0].collectible->title = "Forged owned title";
    check(!valid_emoji_status_recent(invalid_recent, owned, lists));
    invalid_recent = typed_recent;
    invalid_recent[0].document = status_items[0];
    check(!valid_emoji_status_recent(invalid_recent, owned, lists));
    invalid_recent = typed_recent;
    invalid_recent[2].document->filename = "Contradictory.webp";
    check(!valid_emoji_status_recent(invalid_recent, owned, lists));
    invalid_recent.resize(41);
    check(!valid_emoji_status_recent(invalid_recent, owned, lists));
    check(compose_emoji_status_items(lists)->size() == 10);
    owned[1].id = owned[0].id;
    check(!valid_emoji_status_collectibles(owned, lists));
    owned = {collectible};
    owned[0].model = a;
    owned[0].pattern = custom;
    owned[0].pattern.id = "owned-custom-pattern";
    owned[0].pattern.attachment_id = "owned-pattern-attachment";
    check(valid_emoji_status_collectibles(owned));
    owned[0].model.document.sticker->set_kind = StickerSetKind::Masks;
    check(!valid_emoji_status_collectibles(owned));
    owned = {collectible};
    owned[0].pattern.document.sticker.reset();
    check(!valid_emoji_status_collectibles(owned));
    owned = {collectible};
    owned[0].center_color = 0x1000000;
    check(!valid_emoji_status_collectibles(owned));
    owned = {collectible};
    owned[0].slug = "invalid slug";
    check(!valid_emoji_status_collectibles(owned));
    owned = {collectible};
    owned[0].title.assign(257, 'x');
    check(!valid_emoji_status_collectibles(owned));
    owned = {collectible};
    owned[0].model.filename = "contradictory.webp";
    check(!valid_emoji_status_collectibles(owned, lists));
    owned.clear();
    for (int index = 0; index != 120; ++index) {
        auto item = collectible;
        item.id = "owned-" + std::to_string(index);
        owned.push_back(std::move(item));
    }
    check(valid_emoji_status_collectibles(owned, lists));
    owned.push_back(second_collectible);
    check(!valid_emoji_status_collectibles(owned, lists));
    std::cout << "portable sticker catalogue "
                 "atomic/stale/canonical/scope/revision/opaque-cycle/set/status-source-order/generic-role/owned-collectibles tests passed\n";
}
