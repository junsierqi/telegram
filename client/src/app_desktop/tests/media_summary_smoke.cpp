#include "app_desktop/tests/media_summary_smoke.h"
#include "app_desktop/bubble_list_view.h"
#include "app_desktop/preview_backend.h"
#include "app_desktop/tests/fixtures/animation_mp4.h"
#include <QApplication>
#include <QDir>
#include <QLabel>
#include <QPointer>
#include <QSettings>
#include <QScopeGuard>
#include <array>
#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool ok, const char* text) {
    if (!ok) {
        throw std::runtime_error(text);
    }
}
} // namespace
void run_media_summary_smoke(const std::shared_ptr<backend::ChatBackend>& backend, const DesktopChatStore& store,
                             const MediaSummarySmokeActions& actions) {
    require(backend && is_preview_backend(*backend) && store.selected_conversation(),
            "Media summary requires isolated preview fixture");
    const auto peer = store.selected_conversation_id();
    const auto bytes = QByteArray::fromBase64(test_fixtures::animation_mp4_base64);
    const media::DocumentMedia document{media::DocumentMediaKind::Animation, 64, 48, 1000};
    const auto sent =
        backend->send_attachment_with_document_media(peer, "Summary GIF caption", "summary.mp4", "video/mp4",
                                                     std::string(bytes.constData(), bytes.size()), document);
    require(sent.ok, "Media summary local caption fixture seed failed");
    actions.refresh();
    const auto* current = store.selected_conversation();
    require(current, "Media summary selected peer vanished");
    const auto gif = std::find_if(current->messages.begin(), current->messages.end(),
                                  [&](const auto& m) { return m.message_id == sent.message_id; });
    require(gif != current->messages.end(), "Media summary caption sync missing");
    const auto captioned = *gif;
    std::vector<chat::Message> stickers;
    for (const auto format : {media::StickerFormat::Webp, media::StickerFormat::Tgs, media::StickerFormat::Webm}) {
        const auto found = std::find_if(current->messages.begin(), current->messages.end(), [&](const auto& m) {
            return media::is_sticker(m.document_media, m.mime_type) && m.document_media->sticker->format == format;
        });
        require(found != current->messages.end(), "Media summary actual typed sticker fixture missing");
        stickers.push_back(*found);
    }
    QSettings prefs;
    const QString names = "notifications/Show sender names", previews = "notifications/Show message previews";
    const auto oldNames = prefs.value(names), oldPreviews = prefs.value(previews);
    const bool hadNames = prefs.contains(names), hadPreviews = prefs.contains(previews);
    const auto restore = qScopeGuard([&] {
        if (hadNames) {
            prefs.setValue(names, oldNames);
        } else {
            prefs.remove(names);
        }
        if (hadPreviews) {
            prefs.setValue(previews, oldPreviews);
        } else {
            prefs.remove(previews);
        }
    });
    prefs.setValue(names, true);
    prefs.setValue(previews, true);
    const auto args = QCoreApplication::arguments();
    const int output = args.indexOf("--smoke-save-dir");
    const QDir captures(output >= 0 ? args[output + 1] : QString());
    const auto notice = [&](const chat::Message& message, const QString& expected, const QString& capture = {}) {
        QPointer<QWidget> widget = actions.notification(message);
        require(widget, "Actual notification widget missing");
        const auto cleanup = qScopeGuard([&] {
            if (widget) {
                delete widget.data();
            }
        });
        widget->show();
        qApp->processEvents();
        auto* body = widget->findChild<QLabel*>("notificationBody");
        require(body && body->textFormat() == Qt::PlainText && body->text() == expected,
                "Actual notification media summary/privacy/plain text differs");
        if (output >= 0 && !capture.isEmpty()) {
            widget->grab().save(captures.filePath(capture));
        }
    };
    for (const auto& sticker : stickers) {
        const auto expected = QString::fromStdString(sticker.document_media->sticker->alt) + " Sticker";
        notice(sticker, expected, "media-summary-sticker-notification.png");
        require(actions.messagePreview(sticker.message_id) == expected,
                "Actual generic/pinned preview still uses filename");
        for (const auto kind :
             {SummaryPreviewKind::Reply, SummaryPreviewKind::Forward, SummaryPreviewKind::ForwardWithoutCaption}) {
            require(actions.composerPreview(sticker.message_id, kind) == expected,
                    "Actual composer sticker summary differs");
        }
    }
    notice(captioned, "GIF, Summary GIF caption", "media-summary-gif-notification.png");
    require(actions.messagePreview(captioned.message_id) == "GIF, Summary GIF caption",
            "Actual GIF generic preview omitted type/caption");
    require(actions.composerPreview(captioned.message_id, SummaryPreviewKind::Reply) == "GIF, Summary GIF caption",
            "Actual reply GIF caption differs");
    require(actions.composerPreview(captioned.message_id, SummaryPreviewKind::Forward) == "GIF, Summary GIF caption",
            "Actual forward GIF caption differs");
    require(actions.composerPreview(captioned.message_id, SummaryPreviewKind::ForwardWithoutCaption) == "GIF",
            "Actual hidden forward caption leaked or became filename");
    auto literal = stickers.front();
    literal.document_media->sticker->alt = "<b>literal</b>";
    literal.text = "Ignored sticker caption";
    notice(literal, "<b>literal</b> Sticker");
    literal.deleted = true;
    notice(literal, "Deleted message");
    prefs.setValue(names, false);
    prefs.setValue(previews, true);
    notice(stickers.front(), "You have a new message");
    prefs.setValue(names, true);
    prefs.setValue(previews, false);
    notice(captioned, "You have a new message");
    prefs.setValue(previews, true);
    for (auto legacy : stickers) {
        const auto mime = legacy.mime_type;
        legacy.document_media.reset();
        legacy.text.clear();
        notice(legacy, mime == "image/webp"   ? QString("Photo")
                       : mime == "video/webm" ? QString("Video")
                                              : QString::fromStdString(legacy.filename));
    }
    // Real reply model against a separate store copy: no live conversation writes.
    DesktopChatStore sample = store;
    std::vector<std::pair<std::string, QString>> replies;
    for (const auto& sticker : stickers) {
        replies.push_back({sample.add_pending_message(peer, "Reply fixture", 0, sticker.message_id),
                           QString::fromStdString(sticker.document_media->sticker->alt) + " Sticker"});
    }
    replies.push_back(
        {sample.add_pending_message(peer, "Reply fixture", 0, captioned.message_id), "GIF, Summary GIF caption"});
    BubbleListView view;
    view.setStore(&sample, sample.current_user_id());
    for (const auto& [id, expected] : replies) {
        bool found = false;
        for (int n = 0; n < view.model()->rowCount(); ++n) {
            const auto index = view.model()->index(n, 0);
            if (index.data(BubbleMessageModel::MessageIdRole).toString() == QString::fromStdString(id)) {
                found = true;
                require(index.data(BubbleMessageModel::ReplyToTextRole).toString() == expected,
                        "Actual bubble reply role ignores document attributes");
            }
        }
        require(found, "Actual reply fixture row absent");
    }
    actions.clearCompose();
    require(actions.chatPreview(peer) == "GIF, Summary GIF caption",
            "Actual conversation list still labels a typed GIF Photo");
    if (output >= 0 && actions.window) {
        actions.window->grab().save(captures.filePath("media-summary-main-runtime.png"));
    }
    std::cout << "[ok] actual shared media summaries three sticker formats/source alt/GIF "
                 "comma-caption/forward-hide/chat-row/generic-pinned/composer/bubble reply/plain "
                 "literal/deleted/notification privacy/legacy fallback; fixture-only mobile projection and full "
                 "taxonomy/layout/service/device pending\n";
}
} // namespace telegram_like::client::app_desktop
