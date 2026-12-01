#include "media/gif_catalog.h"
#include <cstdlib>
#include <iostream>
using namespace telegram_like::client::media;
void check(bool v) {
    if (!v) {
        std::abort();
    }
}
int main() {
    const GifItem a{
        "a", "attachment-a", "a.mp4", "video/mp4", {DocumentMediaKind::Animation, 64, 48, 1000},
        true};
    auto b = a;
    b.id = "b";
    b.attachment_id = "attachment-b";
    auto invalid_id = a;
    invalid_id.id = std::string("gif\0hidden", 10);
    check(!valid_gif_item(invalid_id));
    auto invalid_attachment = a;
    invalid_attachment.attachment_id = std::string("file\0hidden", 11);
    check(!valid_gif_item(invalid_attachment));
    check(valid_gif_item(a));
    auto bad = a;
    bad.document.kind = DocumentMediaKind::Regular;
    check(!valid_gif_item(bad));
    GifCatalog s("alice");
    auto old = s.begin("old"), q = s.begin("cats");
    GifPage p{q, GifState::Ready, "scope", "opaque:X?+", {}, 3, {a}};
    auto stale = p;
    stale.request = old;
    check(!s.accept(stale));
    check(s.accept(p));
    check(s.find("a") && s.page().next_offset == "opaque:X?+");
    auto more = s.more();
    check(more && more->offset == "opaque:X?+" && !s.find("a") && !s.more());
    p.request = *more;
    p.items = {b};
    p.next_offset = "opaque:Y";
    p.revision = 4;
    check(!s.accept(p));
    p.revision = 3;
    check(s.accept(p) && s.page().items.size() == 2);
    more = s.more();
    p.request = *more;
    p.items = {b};
    p.next_offset = "unused";
    check(s.accept(p) && s.page().next_offset.empty() && !s.more());
    q = s.begin("");
    p = {q, GifState::Ready, "scope", {}, {}, 5, {a, b}};
    check(s.accept(p) && !s.more());
    q = s.begin("");
    p.request = q;
    p.items = {a, bad};
    check(!s.accept(p) && s.page().items.empty());
    p.items = {a};
    p.items[0].saved = false;
    check(!s.accept(p));
    p.items = {};
    check(s.accept(p) && s.page().items.empty());
    q = s.begin("outage");
    p = {q, GifState::Unavailable, {}, {}, "Unavailable", 0, {}};
    check(s.accept(p) && s.page().state == GifState::Unavailable && !s.find("a"));
    q = s.begin("reset");
    s.invalidate();
    p.request = q;
    check(!s.accept(p));
    q = s.begin("duplicates");
    p = {q, GifState::Ready, "scope", {}, {}, 1, {a, a}};
    check(s.accept(p) && s.page().items.size() == 1);
    q = s.begin("conflict");
    p.request = q;
    bad = a;
    bad.filename = "different.mp4";
    p.items = {a, bad};
    check(!s.accept(p));
    GifCatalog anonymous("");
    p = {anonymous.begin(""), GifState::Ready, "scope", {}, {}, 1, {a}};
    check(!anonymous.accept(p));
    auto third = a;
    third.id = "third";
    third.attachment_id = "attachment-third";
    q = s.begin("cursor cycle");
    p = {q, GifState::Ready, "scope", "offset-A", {}, 1, {a}};
    check(s.accept(p));
    p.request = *s.more();
    p.items = {b};
    p.next_offset = "offset-B";
    check(s.accept(p));
    p.request = *s.more();
    p.items = {third};
    p.next_offset = "offset-A";
    check(s.accept(p) && s.page().items.size() == 3);
    check(s.page().next_offset.empty() && !s.more());
    q = s.begin("new search");
    p = {q, GifState::Ready, "scope", "offset-A", {}, 2, {a}};
    check(s.accept(p) && s.more().has_value());
    std::cout << "portable GIF catalogue tests passed\n";
}
