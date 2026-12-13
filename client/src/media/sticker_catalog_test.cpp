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
    std::cout << "portable sticker catalogue "
                 "atomic/stale/canonical/scope/revision/opaque-cycle/set tests passed\n";
}
