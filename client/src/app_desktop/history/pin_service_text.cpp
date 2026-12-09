#include "app_desktop/history/pin_service_text.h"

#include <QCoreApplication>
#include <algorithm>

namespace telegram_like::client::app_desktop {
namespace {

QString protected_text(const chat::Message& message) {
    auto text = QString::fromStdString(message.text);
    for (const auto& span : message.formatting.spans) {
        if (!span.is_spoiler() || span.offset < 0 || span.length <= 0 || span.offset >= text.size()) {
            continue;
        }
        const auto count = std::min<qsizetype>(span.length, text.size() - span.offset);
        text.replace(span.offset, count, QString(count, QChar(0x2588)));
    }
    return text.simplified();
}

QString media_label(const chat::Message& message) {
    const auto tr = [](const char* text) { return QCoreApplication::translate("PinService", text); };
    if (message.contact_card) {
        return tr("a contact information");
    }
    if (message.poll || message.checklist) {
        return QChar(171) + protected_text(message) + QChar(187);
    }
    if (message.attachment_id.empty()) {
        return {};
    }
    if (media::is_sticker(message.document_media, message.mime_type)) {
        const auto alt = QString::fromStdString(message.document_media->sticker->alt);
        return alt.isEmpty() ? tr("a sticker") : tr("a %1 sticker").arg(alt);
    }
    if (media::is_video_note(message.document_media, message.mime_type, message.filename)) {
        return tr("a video message");
    }
    if (media::is_animation(message.document_media, message.mime_type)) {
        return tr("a GIF");
    }
    if (media::is_voice_message(message.document_media, message.mime_type, message.filename)) {
        return tr("a voice message");
    }
    if (media::is_music(message.document_media, message.mime_type, message.filename)) {
        return tr("an audio file");
    }
    if (message.document_media && message.document_media->kind == media::DocumentMediaKind::File) {
        return tr("a file");
    }
    if (message.inline_mime().starts_with("image/")) {
        return tr("a photo");
    }
    return message.inline_mime().starts_with("video/") ? tr("a video") : tr("a file");
}

QString quote_text(const chat::Message& message) {
    auto text = protected_text(message);
    qsizetype cut = 0;
    for (int remaining = 16; remaining > 0 && cut < text.size(); --remaining) {
        cut += text.at(cut).isHighSurrogate() && cut + 1 < text.size()
            && text.at(cut + 1).isLowSurrogate() ? 2 : 1;
    }
    if (cut + 5 < text.size()) {
        text = text.left(cut) + QChar(0x2026);
    }
    return text;
}
} // namespace

PinServiceText pin_service_text(const QString& actor, const chat::Message* target) {
    const auto tr = [](const char* text) { return QCoreApplication::translate("PinService", text); };
    const auto actor_link = QStringLiteral("<a href=\"actor\">%1</a>").arg(actor.toHtmlEscaped());
    if (target && target->deleted) {
        return {tr("%1 pinned a deleted message").arg(actor),
                tr("%1 pinned a deleted message").arg(actor_link)};
    }
    const auto media = target ? media_label(*target) : tr("Loading...");
    const auto label = target && media.isEmpty() ? quote_text(*target) : media;
    const auto linked = QStringLiteral("<a href=\"target\">%1</a>").arg(label.toHtmlEscaped());
    return target && media.isEmpty()
        ? PinServiceText{tr("%1 pinned \"%2\"").arg(actor, label),
                         tr("%1 pinned &quot;%2&quot;").arg(actor_link, linked)}
        : PinServiceText{tr("%1 pinned %2").arg(actor, label), tr("%1 pinned %2").arg(actor_link, linked)};
}

} // namespace telegram_like::client::app_desktop
