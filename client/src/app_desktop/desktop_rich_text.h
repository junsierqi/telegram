#pragma once

#include <QString>
#include <QVector>
#include <optional>

namespace telegram_like::client::app_desktop {

struct NativeRichSpan {
    int offset=0,length=0;
    QString tags;
    bool operator==(const NativeRichSpan& other) const { return offset==other.offset && length==other.length && tags==other.tags; }
};
struct NativeRichBlock {
    int position=0,length=0,quoteId=0;
    QString tag;
    bool operator==(const NativeRichBlock& other) const { return position==other.position && length==other.length && quoteId==other.quoteId && tag==other.tag; }
};
// Native tag ids and UTF-16 offsets survive snapshots without HTML roundtrips.
struct NativeRichTextState {
    QString text;
    QString rawText;
    QVector<NativeRichSpan> spans;
    QVector<NativeRichBlock> blocks;
    bool hasFormatting() const { return !spans.empty() || !blocks.empty(); }
    bool operator==(const NativeRichTextState& other) const { return text==other.text && rawText==other.rawText && spans==other.spans && blocks==other.blocks; }
};
enum class NativeTextLinkKind { Url, Email, Mention };
struct NativeTextLinkRange {
    int offset=0,length=0;
    NativeTextLinkKind kind=NativeTextLinkKind::Url;
    bool operator==(const NativeTextLinkRange& other)const{return offset==other.offset&&length==other.length&&kind==other.kind;}
};
// Source Links/Mentions only; offsets refer to the supplied QString (UTF-16).
QVector<NativeTextLinkRange> native_detect_text_links(const QString& text,bool mentions=true);

QString native_text_link_target(NativeTextLinkKind kind,const QString& originalUrl);

// Nonmutating submit/save view; snapshots continue to contain the raw draft.
NativeRichTextState native_apply_typed_markdown(const NativeRichTextState& state);
bool native_requires_rich_submission(const NativeRichTextState& state);

// Source ordinary-input HTML paste rules. nullopt asks the caller to use
// the original plain clipboard text;native private MIME still takes priority.
std::optional<NativeRichTextState> native_parse_clipboard_html(const QString& html,const QString& plainText);

} // namespace telegram_like::client::app_desktop
