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
// Nonmutating submit/save view; snapshots continue to contain the raw draft.
NativeRichTextState native_apply_typed_markdown(const NativeRichTextState& state);
bool native_requires_rich_submission(const NativeRichTextState& state);

// Source ordinary-input HTML paste rules. nullopt asks the caller to use
// the original plain clipboard text;native private MIME still takes priority.
std::optional<NativeRichTextState> native_parse_clipboard_html(const QString& html,const QString& plainText);

} // namespace telegram_like::client::app_desktop
