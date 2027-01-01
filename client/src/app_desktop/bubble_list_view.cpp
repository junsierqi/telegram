#include "app_desktop/bubble_list_view.h"
#include "app_desktop/native_photo_group.h"
#include "app_desktop/history/pin_service_text.h"
#include "presentation/message_media_summary.h"
#include "backend/story_album_link.h"
#include "backend/business_chat_link.h"

#include "contacts/vcard.h"
#include "app_desktop/design_tokens.h"
#include "app_desktop/desktop_animation_policy.h"
#include "app_desktop/desktop_message_bubble.h"
#include "app_desktop/desktop_history_navigation.h"
#include "app_desktop/desktop_assets.h"
#include "app_desktop/media/native_file_card.h"
#include "app_desktop/desktop_widgets.h"
#include "calls/conference_link.h"

#include <QContextMenuEvent>
#include <QHideEvent>
#include <QShowEvent>
#include <QHelpEvent>
#include <QToolTip>
#include <QPointer>
#include <QApplication>
#include <QKeyEvent>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHideEvent>
#include <QStyle>
#include <QSvgRenderer>
#include <utility>
#include <QDateTime>
#include <QFont>
#include <QFontMetrics>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QMainWindow>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QPen>
#include <QMap>
#include <QResizeEvent>
#include <QScrollBar>
#include <QTimer>
#include <QTextLayout>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QAbstractTextDocumentLayout>
#include <QStringList>
#include <QWheelEvent>
#include <QLocale>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <iterator>

Q_DECLARE_METATYPE(telegram_like::client::backend::TextFormatting)

namespace telegram_like::client::app_desktop {

QString native_schedule_repeat_label(int period) {
    switch (period) {
    case 86400:
        return QStringLiteral("daily");
    case 604800:
        return QStringLiteral("weekly");
    case 1209600:
        return QStringLiteral("biweekly");
    case 2592000:
        return QStringLiteral("monthly");
    case 7862400:
        return QStringLiteral("3-monthly");
    case 15724800:
        return QStringLiteral("6-monthly");
    case 31536000:
        return QStringLiteral("yearly");
    default:
        return {};
    }
}


static bool selectable_timeline_message(const QModelIndex& index);

namespace {

struct ProjectLinkRange {
    int offset;
    int length;
    QString url;
};

std::vector<ProjectLinkRange> project_message_links(const QString& text, const backend::TextFormatting& formatting) {
    std::vector<ProjectLinkRange> result;
    for (const auto& prefix : {QStringLiteral("telegram-like://user/"),
                              QStringLiteral("telegram-like://business/")}) {
        int from = 0;
        while ((from = text.indexOf(prefix, from)) >= 0) {
            int end = from;
            while (end < text.size() && !text[end].isSpace() && !QStringLiteral("<>\"'()[]{}").contains(text[end])) {
                ++end;
            }
            int trimmed = end;
            while (trimmed > from && QStringLiteral(".,!?:;").contains(text[trimmed - 1])) {
                --trimmed;
            }
            const auto url = text.mid(from, trimmed - from);
            if ((from == 0 || (!text[from - 1].isLetterOrNumber() && text[from - 1] != '_'))
                && (!backend::story_album_id_from_public_link(url.toStdString()).empty()
                    || !backend::business_chat_link_id(url.toStdString()).empty())) {
                result.push_back({from, trimmed - from, url});
            }
            from = (std::max)(from + 1, end);
        }
    }
    for (const auto& span : formatting.spans) {
        if (span.offset < 0 || span.length <= 0 || span.offset > text.size() - span.length) {
            continue;
        }
        for (const auto& tag : QString::fromStdString(span.tags).split(QChar(92))) {
            if (!tag.contains("://")) {
                continue;
            }
            // An explicit destination takes precedence over URL-shaped display text.
            result.erase(std::remove_if(result.begin(), result.end(), [&](const auto& range) {
                return range.offset < span.offset + span.length && span.offset < range.offset + range.length;
            }), result.end());
            if (!backend::story_album_id_from_public_link(tag.toStdString()).empty()
                || !backend::business_chat_link_id(tag.toStdString()).empty()) {
                result.push_back({span.offset, span.length, tag});
            }
        }
    }
    return result;
}

bool is_conference_invitation(const QModelIndex& index) {
    if (!index.isValid() || index.data(BubbleMessageModel::DeletedRole).toBool()
            || index.data(BubbleMessageModel::TextFormattingRole).isValid()
            || !index.data(BubbleMessageModel::AttachmentIdRole).toString().isEmpty()) {
        return false;
    }
    return calls::parse_conference_invitation(
        index.data(BubbleMessageModel::TextRole).toString().trimmed().toStdString()).has_value();
}

void prepare_formatted_body(QTextDocument& document,const QString& text,const backend::TextFormatting& formatting,
                            const QFont& font,int width,const QColor& accent,bool reveal) {
    document.setUndoRedoEnabled(false);
    document.setDefaultFont(font);
    document.setDocumentMargin(0);
    QTextOption options;
    options.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    document.setDefaultTextOption(options);
    document.setPlainText(text);
    QTextCursor cursor(&document);
    const auto album_links = project_message_links(text, formatting);
    for (const auto& link : album_links) {
        cursor.setPosition(link.offset);
        cursor.setPosition(link.offset + link.length, QTextCursor::KeepAnchor);
        QTextCharFormat style;
        style.setAnchor(true);
        style.setAnchorHref(link.url);
        style.setForeground(accent);
        style.setFontUnderline(false);
        cursor.mergeCharFormat(style);
    }
    for (const auto& span : formatting.spans) {
        if (span.offset<0 || span.offset>=text.size() || span.length<1 || span.length>text.size()-span.offset) continue;
        const auto tags=QString::fromStdString(span.tags);
        auto style=native_rich_character_format(font,tags);
        if (!reveal && span.is_spoiler()) {
            style.setForeground(accent);
            style.setBackground(accent);
            style.setFontUnderline(false);
            style.setFontStrikeOut(false);
        }
        cursor.setPosition(span.offset);
        cursor.setPosition(span.offset+span.length,QTextCursor::KeepAnchor);
        if (album_links.empty()) {
            cursor.setCharFormat(style);
        } else {
            cursor.mergeCharFormat(style);
        }
    }
    for (const auto& block : formatting.blocks) {
        if (block.position<0 || block.position>text.size()) continue;
        const auto paragraph=document.findBlock(block.position);
        if (!paragraph.isValid() || paragraph.position()!=block.position) continue;
        const auto tag=QString::fromStdString(block.tag);
        if (!tag.startsWith('>') && !tag.startsWith("```")) continue;
        cursor.setPosition(block.position);
        QTextBlockFormat style;
        style.setBackground(QColor(accent.red(),accent.green(),accent.blue(),30));
        style.setLeftMargin(8);
        style.setRightMargin(6);
        style.setTopMargin(3);
        style.setBottomMargin(3);
        cursor.setBlockFormat(style);
    }
    document.setTextWidth(width);
}

// Telegram Desktop chat.style anchors:
// msgMaxWidth 430, msgPhotoSize 33, msgPadding 11/8, msgMinWidth 160.
constexpr int kSideMargin      = 16;
constexpr int kAvatarSize      = 33;
constexpr int kAvatarBubbleGap = 7;
constexpr int kBubblePaddingX  = 11;
constexpr int kBubblePaddingY  = 8;
constexpr int kBubbleRadius    = 16; // chat_style_radius.cpp default large radius.
constexpr int kMinBubbleWidth  = 32; // Plain text has no media-card minimum.
constexpr int kMaxBubbleWidth  = 408; // 430 including native 11px left/right padding.

// Isolated settings previews retain the real message renderer and wallpaper,
// with the source settingsForwardPrivacyPadding around each sample message.
int settings_preview_padding(const QStyleOptionViewItem& option) {
    return option.widget ? std::clamp(option.widget->property("nativeSettingsPreviewPadding").toInt(),0,40) : 0;
}

// Photo::needsBubble / Gif::needsBubble: standalone media has no bubble
// padding. Names, captions and quotes retain their surrounding bubble.
bool native_video(const QModelIndex& index) {
    return !index.data(BubbleMessageModel::DeletedRole).toBool()
        && !index.data(BubbleMessageModel::AttachmentIdRole).toString().isEmpty()
        && !index.data(BubbleMessageModel::AnimatedDocumentRole).toBool()
        && !index.data(BubbleMessageModel::StickerDocumentRole).toBool()
        && index.data(BubbleMessageModel::AttachmentMimeRole).toString().startsWith("video/");
}

bool native_video_note(const QModelIndex& index) {
    return native_video(index) && index.data(BubbleMessageModel::VideoNoteDocumentRole).toBool();
}

bool native_gif(const QModelIndex& index) {
    return !index.data(BubbleMessageModel::DeletedRole).toBool()
        && index.data(BubbleMessageModel::AnimatedDocumentRole).toBool()
        && !index.data(BubbleMessageModel::AttachmentIdRole).toString().isEmpty()
        && index.data(BubbleMessageModel::GifKindRole).toInt()!=0;
}

QVector<QSize> photo_group_sizes(const QModelIndex& index) {
    QVector<QSize> result;
    for (const auto& value : index.data(BubbleMessageModel::PhotoGroupRole).toList()) {
        result.push_back(value.toMap().value("size").toSize());
    }
    return result;
}

QVector<QRect> photo_group_tiles(const QModelIndex& index, const QRect& bounds) {
    auto layout = native_photo_group_layout(photo_group_sizes(index), bounds.width());
    for (auto& tile : layout.tiles) {
        tile.translate(bounds.topLeft());
    }
    return layout.tiles;
}

bool native_media(const QModelIndex& index) {
    if (index.data(BubbleMessageModel::PhotoGroupRole).toList().size() >= 2) {
        return true;
    }
    if(index.data(BubbleMessageModel::StickerDocumentRole).toBool())return false;
    if(native_video(index)||native_gif(index)) return true;
    return !index.data(BubbleMessageModel::DeletedRole).toBool()
        && index.data(BubbleMessageModel::AttachmentMimeRole).toString().startsWith("image/")
        && !index.data(BubbleMessageModel::ThumbnailRole).value<QPixmap>().isNull();
}

bool standalone_media(const QModelIndex& index) {
    return native_media(index)
        && (native_video_note(index) || index.data(BubbleMessageModel::TextRole).toString().isEmpty())
        && index.data(BubbleMessageModel::SenderRole).toString().isEmpty()
        && index.data(BubbleMessageModel::ForwardedFromRole).toString().isEmpty()
        && index.data(BubbleMessageModel::ReplyToRole).toString().isEmpty();
}

// Media::Streaming::FrameResizeMayExpand, default3/4 visible threshold.
// Photo::adjustHeightForLessCrop only expands when this permits it.
bool photo_resize_may_expand(QSize outer,QSize original) {
    const int smallest=std::min({outer.width(),outer.height(),original.width(),original.height()});
    if(smallest<=0 || 6*smallest<8+4*smallest) return false;
    const auto big=original.scaled(outer,Qt::KeepAspectRatioByExpanding);
    return big.width()<=outer.width() && qint64(big.height())*(3*smallest-4)<=qint64(outer.height())*4*smallest;
}


QImage native_streamed_frame(const QImage& original,QSize outer) {
    if(original.isNull()||outer.isEmpty())return {};
    // media_streaming_utility::DecideVideoFrameResize,1/2 visible threshold.
    const auto big=original.size().scaled(outer,Qt::KeepAspectRatioByExpanding);
    const bool expand=big.width()<=outer.width()&&qint64(big.height())<=qint64(outer.height())*2;
    const auto size=expand?big:original.size().scaled(outer,Qt::KeepAspectRatio);
    QImage result(outer,QImage::Format_ARGB32_Premultiplied);result.fill(Qt::transparent);
    QPainter p(&result);p.setRenderHint(QPainter::SmoothPixmapTransform);
    if(!expand){
        const auto input=original.size();
        const int w=std::min(input.width(),std::max(1,int(qint64(outer.width())*input.height()/outer.height())));
        const int h=std::min(input.height(),std::max(1,int(qint64(outer.height())*input.width()/outer.width())));
        auto copy=original.copy((input.width()-w)/2,(input.height()-h)/2,w,h);
        if(copy.width()>100||copy.height()>100)copy=copy.scaled(40,40,Qt::KeepAspectRatio,Qt::FastTransformation);
        // Streaming's Blur(ignoreAlpha=true) filters the premultiplied RGB
        // channels and supplies opaque alpha, rather than blurring transparency.
        copy=copy.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        copy.reinterpretAsFormat(QImage::Format_RGB32);
        p.drawImage(QRect(QPoint(),outer),native_media_spoiler_blur(std::move(copy)));
        p.fillRect(QRect(QPoint(),outer),QColor(0,0,0,48));
    }
    const QRect target((outer.width()-size.width())/2,(outer.height()-size.height())/2,size.width(),size.height());
    if(original.hasAlphaChannel())p.fillRect(target,Qt::white);
    p.drawImage(target,original);return result;
}

QString initials_for(const QString& seed) {
    if (seed.isEmpty()) return QStringLiteral("?");
    QString out;
    out += seed.at(0).toUpper();
    int sp = seed.indexOf(QLatin1Char(' '));
    if (sp < 0) sp = seed.indexOf(QLatin1Char('_'));
    if (sp >= 0 && sp + 1 < seed.size()) out += seed.at(sp + 1).toUpper();
    return out;
}

QFont base_font(int px = 11, bool bold = false, bool italic = false) {
    QFont f(QStringLiteral("Open Sans"));
    f.setPixelSize(px);
    f.setWeight(bold ? QFont::DemiBold : QFont::Normal);
    f.setItalic(italic);
    return f;
}

constexpr int kContactPhotoSize = 42;
constexpr int kContactLeft = 10, kContactTop = 5, kContactRight = 7, kContactBottom = 7;
constexpr int kContactButtonHeight = 36;
constexpr int kContactHeight = kContactTop + kContactPhotoSize + kContactBottom + kContactButtonHeight;

bool contact_has_add(const QVariantMap& body) {
    return !body.value("user_id").toString().isEmpty() && !body.value("is_self").toBool()
        && body.contains("is_contact") && !body.value("is_contact").toBool();
}

QString contact_primary_label(const QVariantMap& body) {
    return body.value("user_id").toString().isEmpty() ? QStringLiteral("VIEW CONTACT") : QStringLiteral("SEND MESSAGE");
}

QString contact_subtitle(const QVariantMap& body) {
    const auto phone = body.value("phone").toString();
    const auto username = body.value("username").toString();
    return !phone.isEmpty() ? phone : username.isEmpty() ? QString{} : "@" + username;
}

QRect contact_button_rect(const QRect& card, const QVariantMap& body, bool adding) {
    const bool two = contact_has_add(body);
    if (body.isEmpty() || (adding && !two)) {
        return {};
    }
    const int width = std::max(0, card.width() - kContactLeft - kContactRight);
    const int first = two ? width / 2 : width;
    return QRect(card.left() + kContactLeft + (adding ? first : 0),
                 card.top() + kContactHeight - kContactButtonHeight,
                 adding ? width - first : first, kContactButtonHeight);
}

int contact_card_width(const QVariantMap& body) {
    const QFontMetrics title(base_font(13, true)), text(base_font(13));
    const auto subtitle = contact_subtitle(body);
    const int details = kContactPhotoSize + kContactLeft + std::max(
        title.horizontalAdvance(body.value("display_name").toString()),
        subtitle.isEmpty() ? 0 : text.horizontalAdvance(subtitle));
    const int send = title.horizontalAdvance(contact_primary_label(body)) + 26;
    const int buttons = contact_has_add(body)
        ? 2 * std::max(send, title.horizontalAdvance("ADD CONTACT") + 26) : send;
    return kContactLeft + std::max(details, buttons) + kContactRight;
}

void paint_contact_card(QPainter& painter, const QRect& card, const QVariantMap& body,
                        const QImage& photo, QColor accent, const QColor& text) {
    painter.save();
    auto wash = accent;
    wash.setAlpha(20);
    QPainterPath clip;
    clip.addRoundedRect(card, 5, 5);
    painter.setClipPath(clip, Qt::IntersectClip);
    painter.fillRect(card, wash);
    painter.fillRect(QRect(card.topLeft(), QSize(3, card.height())), accent);
    const QRect avatar(card.left() + kContactLeft, card.top() + kContactTop,
                       kContactPhotoSize, kContactPhotoSize);
    if (!photo.isNull()) {
        painter.save();
        QPainterPath circle;
        circle.addEllipse(avatar);
        painter.setClipPath(circle, Qt::IntersectClip);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const auto edge = std::min(photo.width(), photo.height());
        painter.drawImage(avatar, photo, QRectF((photo.width() - edge) / 2., (photo.height() - edge) / 2., edge, edge));
        painter.restore();
    } else {
        painter.setPen(Qt::NoPen);
        painter.setBrush(design::native_avatar_gradient(body.value("user_id").toString().isEmpty()
            ? body.value("display_name").toString() : body.value("user_id").toString(), avatar));
        painter.drawEllipse(avatar);
        painter.setFont(base_font(14, true));
        painter.setPen(Qt::white);
        painter.drawText(avatar, Qt::AlignCenter, initials_for(body.value("display_name").toString()));
    }
    const int left = avatar.right() + 1 + kContactLeft;
    const int width = std::max(0, card.right() + 1 - kContactRight - left);
    painter.setFont(base_font(13, true));
    painter.setPen(accent);
    painter.drawText(QRect(left, avatar.top(), width, 18), Qt::AlignLeft | Qt::AlignTop,
                     painter.fontMetrics().elidedText(body.value("display_name").toString(), Qt::ElideRight, width));
    const auto subtitle = contact_subtitle(body);
    if (!subtitle.isEmpty()) {
        painter.setFont(base_font(13));
        painter.setPen(text);
        painter.drawText(QRect(left, avatar.top() + 21, width, 18), Qt::AlignLeft | Qt::AlignTop,
                         painter.fontMetrics().elidedText(subtitle, Qt::ElideRight, width));
    }
    auto line = accent;
    line.setAlphaF(line.alphaF() * 0.3);
    const auto send = contact_button_rect(card, body, false);
    painter.fillRect(QRect(card.left() + kContactLeft, send.top(),
                           std::max(0, card.width() - kContactLeft - kContactRight), 1), line);
    painter.setFont(base_font(13, true));
    painter.setPen(accent);
    for (const bool adding : {false, true}) {
        const auto button = contact_button_rect(card, body, adding);
        if (!button.isEmpty()) {
            const auto label = adding ? QStringLiteral("ADD CONTACT") : contact_primary_label(body);
            painter.drawText(button.adjusted(13, 0, -13, 0), Qt::AlignCenter,
                             painter.fontMetrics().elidedText(label, Qt::ElideRight, std::max(0, button.width() - 26)));
        }
    }
    painter.restore();
}

// Unthumbed ordinary documents use HistoryDocumentNamed, not inferred
// song/voice/sticker flags or provider transfer states.
bool native_document(const QModelIndex& index) {
    const auto mime=index.data(BubbleMessageModel::AttachmentMimeRole).toString();
    return !index.data(BubbleMessageModel::DeletedRole).toBool()
        && !index.data(BubbleMessageModel::StickerDocumentRole).toBool()
        && (!index.data(BubbleMessageModel::AttachmentIdRole).toString().isEmpty()
            || !index.data(BubbleMessageModel::FilenameRole).toString().isEmpty())
        && !mime.startsWith("image/")&&!mime.startsWith("video/")&&!mime.startsWith("audio/")
        && index.data(BubbleMessageModel::ThumbnailRole).value<QPixmap>().isNull();
}

QString native_document_name(const QModelIndex& index) {
    const auto name=index.data(BubbleMessageModel::FilenameRole).toString();
    return name.isEmpty()?QStringLiteral("Unknown Track"):name;
}


QString native_document_progress_text(qint64 received, qint64 total) {
    if (total < 0) {
        return QStringLiteral("Downloading...");
    }
    if (total >= 1024 * 1024) {
        const auto tenths = [](qint64 bytes) {
            constexpr qint64 unit = 1024 * 1024;
            return QString::number(bytes / unit) + '.' + QString::number((bytes % unit) * 10 / unit);
        };
        return tenths(received) + " / " + tenths(total) + " MB";
    }
    const qint64 unit = total >= 1024 ? 1024 : 1;
    return QString::number(received / unit) + " / " + QString::number(total / unit)
        + (unit == 1024 ? " KB" : " B");
}

int native_document_status_width(qint64 bytes) {
    // Document::MaxStatusWidth reserves the real size and maximum download
    // text. This is geometry only; no fabricated progress is displayed.
    bytes=std::max<qint64>(0,bytes);
    const auto size=native_media_file_size(bytes),unit=size.mid(size.lastIndexOf(' ')+1);
    const auto number=bytes>=1024*1024?size.left(size.lastIndexOf(' ')):QString::number(bytes>=1024?bytes/1024:bytes);
    const QFontMetrics metrics(base_font(13));
    return std::max(metrics.horizontalAdvance(size),metrics.horizontalAdvance(number+" / "+number+" "+unit));
}

QPointer<BubbleDelegate> native_document_tooltip_owner;
QString native_document_tooltip_text;

constexpr int kLinkPreviewSkip=5; // chat.style mediaInBubbleSkip.
constexpr int kLinkPreviewRadius=5; // historyPagePreview inherits historyQuoteStyle.
struct LinkPreviewTextLayout {
    QString site;
    QStringList title;
    QStringList description;
    int lineHeight=0;
    int height() const { return 12+lineHeight*((site.isEmpty() ? 0 : 1)+title.size()+description.size()); }
};
QStringList native_text_lines(QString text,const QFont& font,int width,int limit) {
    QStringList result;
    if(text.isEmpty() || limit<=0) return result;
    text.replace(QLatin1Char('\n'),QChar::LineSeparator);
    QTextLayout layout(text,font); QTextOption option; option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere); layout.setTextOption(option); layout.beginLayout();
    while(result.size()<limit) {
        auto line=layout.createLine(); if(!line.isValid()) break; line.setLineWidth(std::max(1,width));
        const auto segment=text.mid(line.textStart(),line.textLength()).trimmed();
        if(result.size()==limit-1 && line.textStart()+line.textLength()<text.size()) {
            auto remainder=text.mid(line.textStart()); remainder.replace(QChar::LineSeparator,QLatin1Char(' '));
            result.push_back(QFontMetrics(font).elidedText(remainder,Qt::ElideRight,std::max(1,width)));
        } else result.push_back(segment);
    }
    layout.endLayout(); return result;
}

struct PollCardLayout {
    QStringList question;
    QStringList description;
    int optionHeight = 28;
};

PollCardLayout poll_card_layout(const QVariantMap& poll, int width) {
    PollCardLayout result;
    const int text_width = std::max(1, width - 4);
    result.question = native_text_lines(poll.value("question").toString(), base_font(13, true), text_width, 5);
    result.description = native_text_lines(poll.value("description").toString(), base_font(13), text_width, 3);
    const auto options = poll.value("options").toList();
    if (std::any_of(options.cbegin(), options.cend(), [](const auto& option) {
        return option.toMap().value("hasPhoto").toBool();
    })) result.optionHeight = 48;
    return result;
}

int poll_card_height(const QVariantMap& poll, const PollCardLayout& layout) {
    const auto title_height = QFontMetrics(base_font(13, true)).lineSpacing();
    const auto text_height = QFontMetrics(base_font(13)).lineSpacing();
    return int(layout.question.size()) * title_height + int(layout.description.size()) * text_height
        + 24 + int(poll.value("options").toList().size()) * layout.optionHeight + 22;
}

void paint_poll_card(QPainter* painter, const QRect& rect, const QVariantMap& poll,
                     const QColor& text, const QColor& secondary, const QColor& accent) {
    const auto layout = poll_card_layout(poll, rect.width());
    painter->save();
    painter->setClipRect(rect, Qt::IntersectClip);
    int y = rect.top();
    const auto paint_lines = [&](const QStringList& lines, const QFont& font) {
        painter->setFont(font);
        const auto height = painter->fontMetrics().lineSpacing();
        for (const auto& line : lines) {
            painter->drawText(QRect(rect.left(), y, rect.width(), height),
                              Qt::AlignVCenter | Qt::TextSingleLine, line);
            y += height;
        }
    };
    painter->setPen(text);
    paint_lines(layout.question, base_font(13, true));
    paint_lines(layout.description, base_font(13));
    painter->setPen(secondary);
    painter->setFont(base_font(11));
    painter->drawText(QRect(rect.left(), y, rect.width(), 18), Qt::AlignVCenter, poll.value("status").toString());
    y += 24;
    const auto options = poll.value("options").toList();
    const bool results = poll.value("results").toBool();
    const int leading = results ? 38 : 24;
    const int trailing = layout.optionHeight == 48 ? 48 : 0;
    const int option_width = std::max(1, rect.width() - leading - trailing - 4);
    for (const auto& option : options) {
        const auto row = option.toMap();
        const bool picked = row.value("picked").toBool();
        const int percent = row.value("percent").toInt();
        const int center_y = y + layout.optionHeight / 2;
        const auto photo = row.value("photo").value<QPixmap>();
        if (!photo.isNull()) {
            const auto size = photo.size().scaled(QSize(42, 42), Qt::KeepAspectRatio);
            painter->drawPixmap(QRect(rect.right() - 22 - size.width() / 2, center_y - size.height() / 2,
                                      size.width(), size.height()), photo);
        }
        if (results) {
            painter->setPen(picked ? accent : secondary);
            painter->setFont(base_font(11, picked));
            painter->drawText(QRect(rect.left(), y, leading - 4, layout.optionHeight), Qt::AlignVCenter,
                              QString::number(percent) + QLatin1Char('%'));
            QColor track = accent;
            track.setAlpha(60);
            painter->setPen(Qt::NoPen);
            painter->setBrush(track);
            const QRect progress(rect.left() + leading, center_y + 9, option_width, 3);
            painter->drawRoundedRect(progress, 1.5, 1.5);
            painter->setBrush(accent);
            if (percent > 0)
                painter->drawRoundedRect(QRect(progress.topLeft(), QSize(std::max(1, qRound(option_width * percent / 100.)), 3)),
                                         1.5, 1.5);
        } else {
            painter->setPen(QPen(picked ? accent : secondary, 1.3));
            painter->setBrush(Qt::NoBrush);
            painter->drawEllipse(QRect(rect.left() + 2, center_y - 7, 14, 14));
            if (picked) {
                painter->setPen(Qt::NoPen);
                painter->setBrush(accent);
                painter->drawEllipse(QRect(rect.left() + 6, center_y - 3, 6, 6));
            }
        }
        painter->setPen(text);
        painter->setFont(base_font(13));
        painter->drawText(QRect(rect.left() + leading, y - (results ? 3 : 0), option_width, layout.optionHeight),
                          Qt::AlignVCenter | Qt::TextSingleLine,
                          painter->fontMetrics().elidedText(row.value("text").toString(), Qt::ElideRight, option_width));
        y += layout.optionHeight;
    }
    painter->setPen(accent);
    painter->setFont(base_font(12, true));
    painter->drawText(QRect(rect.left(), y, rect.width(), 20), Qt::AlignVCenter, QStringLiteral("View poll"));
    painter->restore();
}
LinkPreviewTextLayout link_preview_layout(const BubbleLinkPreview& data,int width) {
    LinkPreviewTextLayout result; width=std::max(1,width-17);
    result.lineHeight=std::max(QFontMetrics(base_font(13)).height(),QFontMetrics(base_font(13,true)).height());
    result.site=data.siteName.isEmpty() ? QString() : QFontMetrics(base_font(13,true)).elidedText(data.siteName,Qt::ElideRight,width);
    result.title=native_text_lines(data.title,base_font(13,true),width,2);
    const int remaining=5-(result.site.isEmpty() ? 0 : 1)-result.title.size();
    result.description=native_text_lines(data.description,base_font(13),width,remaining);
    return result;
}



struct NativeReactionChip { QString symbol,count; int width=0; QString token; };
QVector<NativeReactionChip> native_reaction_chips(const QString& summary,int available) {
    static const QMap<QString,QString> symbols={{"+1",QStringLiteral("\U0001f44d")},{"heart",QStringLiteral("\u2764\ufe0f")},{"fire",QStringLiteral("\U0001f525")},{"laugh",QStringLiteral("\U0001f602")},{"sad",QStringLiteral("\U0001f622")}};
    const QFontMetrics metrics(base_font(13)); QVector<NativeReactionChip> result;
    for(const auto& entry:summary.split(',',Qt::SkipEmptyParts)) {
        const int separator=entry.lastIndexOf(':'); if(separator<=0) continue;
        bool ok=false; const auto number=entry.mid(separator+1).toULongLong(&ok); if(!ok || !number) continue;
        const auto token=entry.left(separator),count=QString::number(number);
        result.push_back({symbols.value(token,token),count,std::min(available,5+18+3+metrics.horizontalAdvance(count)+7),token});
    }
    return result;
}
QSize native_reaction_size(const QString& summary,int available) {
    int x=0,maximum=0,rows=0;
    for(const auto& chip:native_reaction_chips(summary,available)) {
        if(x && x+4+chip.width>available) { maximum=std::max(maximum,x); ++rows; x=0; }
        x+=(x ? 4 : 0)+chip.width;
    }
    if(x) { maximum=std::max(maximum,x); ++rows; }
    return {maximum,rows ? 5+22*rows+4*(rows-1) : 0};
}

QColor native_service_background() {
    // Upstream palettes use RGBA hex, whereas QColor's8-digit syntax is ARGB.
    static const QColor colors[]={QColor(0x51,0x7c,0x41,0x7f),QColor(0,0x51,0x80,0x59),
        QColor(0x21,0x30,0x40,0xd5),QColor(0x36,0x3c,0x43,0xc8)};
    return design::colorize_theme_color(colors[static_cast<int>(design::active_theme_variant())],design::active_theme_variant());
}
QPainterPath native_bubble_path(const QRectF& rectangle,bool outgoing,bool attached_previous,bool attached_next,bool tail) {
    const qreal large=std::min<qreal>(16,std::min(rectangle.width(),rectangle.height())/2.);
    const qreal small=std::min<qreal>(6,large);
    const qreal tl=attached_previous && !outgoing ? small : large;
    const qreal tr=attached_previous && outgoing ? small : large;
    const qreal bl=!outgoing ? (tail ? 0. : attached_next ? small : large) : large;
    const qreal br=outgoing ? (tail ? 0. : attached_next ? small : large) : large;
    const auto l=rectangle.left(),t=rectangle.top(),r=rectangle.right(),b=rectangle.bottom();
    QPainterPath path; path.moveTo(l+tl,t); path.lineTo(r-tr,t);
    if(tr) path.arcTo(QRectF(r-2*tr,t,2*tr,2*tr),90,-90); else path.lineTo(r,t);
    path.lineTo(r,b-br); if(br) path.arcTo(QRectF(r-2*br,b-2*br,2*br,2*br),0,-90); else path.lineTo(r,b);
    path.lineTo(l+bl,b); if(bl) path.arcTo(QRectF(l,b-2*bl,2*bl,2*bl),-90,-90); else path.lineTo(l,b);
    path.lineTo(l,t+tl); if(tl) path.arcTo(QRectF(l,t,2*tl,2*tl),180,-90); else path.lineTo(l,t);
    path.closeSubpath(); return path;
}
QColor native_bubble_shadow(bool outgoing) {
    const int scheme=static_cast<int>(design::active_theme_variant());
    if(scheme>=2) return Qt::transparent;
    const QColor color=outgoing ? (scheme==0 ? QColor(0x3a,0xc3,0x46,0x1d) : QColor(0x0d,0x5a,0x91,0x1a)) : QColor(0x74,0x8e,0xa2,0x29);
    return design::colorize_theme_color(color,design::active_theme_variant());
}
QPixmap native_bubble_tail(const QBrush& brush,const QPoint& target,int scale,bool right) {
    static QHash<int,QPixmap> masks;
    const int key=scale*2+int(right);
    if(!masks.contains(key)) {
        const QString suffix=scale==1 ? QString() : QString("@%1x").arg(scale);
        QImage source(":/native/icons/bubble_tail"+suffix+".png");
        QImage coverage(source.size(),QImage::Format_ARGB32_Premultiplied); coverage.fill(Qt::transparent);
        for(int y=0;y<source.height();++y) for(int x=0;x<source.width();++x) {
            const auto pixel=source.pixel(x,y); const int alpha=qGray(pixel)*qAlpha(pixel)/255; coverage.setPixel(x,y,qRgba(alpha,alpha,alpha,alpha));
        }
        if(right) coverage=coverage.flipped(Qt::Horizontal);
        auto mask=QPixmap::fromImage(coverage); mask.setDevicePixelRatio(scale); masks.insert(key,mask);
    }
    const auto mask=masks.value(key); if(mask.isNull()) return {};
    QPixmap result(mask.size()); result.setDevicePixelRatio(scale); result.fill(Qt::transparent);
    QPainter painter(&result); painter.translate(-target); painter.fillRect(QRect(target,QSize(6,10)),brush);
    painter.resetTransform(); painter.setCompositionMode(QPainter::CompositionMode_DestinationIn); painter.drawPixmap(0,0,mask);
    return result;
}

QSize service_pill_size(const QString& text,int viewport_width) {
    const QFontMetrics metrics(base_font(13,true));
    const int text_width=std::max(1,viewport_width-44);
    const QRect bounds=metrics.boundingRect(QRect(0,0,text_width,10000),Qt::AlignCenter|Qt::TextWordWrap,text);
    return QSize(std::min(text_width,bounds.width())+24,std::max(metrics.height(),bounds.height())+7);
}

// Legacy demonstration tags are opt-in fixture metadata. Real providers must
// supply typed service/poll data; ordinary message text cannot grant that role.
bool sample_system_message(const QModelIndex& index) {
    return index.data(BubbleMessageModel::SampleMetadataRole).toBool()
        && index.data(BubbleMessageModel::TextRole).toString().startsWith("[system]");
}
bool native_service_message(const QModelIndex& index) {
    return index.data(BubbleMessageModel::PinServiceRole).toBool() || sample_system_message(index);
}
bool sample_poll_message(const QModelIndex& index) {
    return index.data(BubbleMessageModel::SampleMetadataRole).toBool()
        && index.data(BubbleMessageModel::TextRole).toString().startsWith("[poll]");
}

// Service/date rows use10px top and2px bottom source margins;
// regular message rows may reserve a33px avatar.
int timeline_row_height(const QModelIndex& index,int bubble_height) {
    if(index.data(BubbleMessageModel::UnreadBarRole).toBool()) return 40;
    const bool service=native_service_message(index) || index.data(BubbleMessageModel::DateChipRole).toBool();
    return service ? bubble_height+12 : std::max(kAvatarSize,bubble_height)+(index.data(BubbleMessageModel::AttachedPreviousRole).toBool() ? 0 : 6)+2;
}

int message_top_padding(const QModelIndex& index) { return index.data(BubbleMessageModel::AttachedPreviousRole).toBool() ? 0 : 6; }

QString bottom_info_text(const QString& timeText,
                         const QString& tick,
                         bool edited, int schedule_repeat_period = 0) {
    QString out = timeText;
    const auto repeated = native_schedule_repeat_label(schedule_repeat_period);
    if (edited) {
        out = QStringLiteral("edited ") + out;
    } else if (!repeated.isEmpty()) {
        out = repeated + QLatin1Char(' ') + out;
    }
    if (!tick.isEmpty()) out += QStringLiteral(" ") + tick;
    return out;
}


QString message_bottom_info(const QModelIndex& index, const QString& time_text, bool edited) {
    auto stamp = bottom_info_text(time_text, QString(), edited,
        index.data(BubbleMessageModel::ScheduleRepeatPeriodRole).toInt());
    const auto author = index.data(BubbleMessageModel::BusinessBotAuthorRole).toMap();
    if (!author.isEmpty()) {
        // Telegram Desktop 7.4.4 chat.style maxSignatureSize / BottomInfo signature.
        const QFontMetrics metrics(base_font(13));
        const auto suffix = QStringLiteral(", ") + stamp;
        const auto name = metrics.elidedText(author.value("name").toString(), Qt::ElideRight,
            std::max(0, 144 - metrics.horizontalAdvance(suffix)));
        stamp = name + suffix;
    }
    return stamp;
}

QString compact_count(int count) {
    if(count<1000) return QString::number(count);
    const double unit=count>=1000000 ? 1000000. : 1000.; const double value=count/unit;
    auto result=QString::number(value,'f',value<10. ? 1 : 0); if(result.endsWith(".0")) result.chop(2);
    return result+(unit==1000. ? QStringLiteral("K") : QStringLiteral("M"));
}
int footer_info_width(const QModelIndex& index,const QString& stamp,bool outgoing) {
    const auto tick=index.data(BubbleMessageModel::TickRole).toString(); const bool sending=tick=="pending" || tick=="failed";
    const QFontMetrics font(base_font(13));
    int width=font.horizontalAdvance(stamp)+((outgoing || sending) ? 24 : 0)+(index.data(BubbleMessageModel::PinnedRole).toBool() ? 24 : 0);
    if(!sending) for(const auto role:{BubbleMessageModel::BottomViewsRole,BubbleMessageModel::BottomRepliesRole}) {
        const int count=index.data(role).toInt(); if(count>0) width+=28+font.horizontalAdvance(compact_count(count));
    }
    return width;
}
void paint_footer_icon(QPainter* painter,const QString& key,const QColor& color,const QPoint& position,const QSize& native_size) {
    const auto sprite=desktop_assets::native_icon(key,24,color).pixmap(QSize(24,24),painter->device()->devicePixelRatioF());
    if(sprite.isNull()) return; const auto ratio=sprite.devicePixelRatioF();
    const QPointF padding(qFloor((24-native_size.width())*ratio/2.)/ratio,qFloor((24-native_size.height())*ratio/2.)/ratio);
    painter->drawPixmap(QPointF(position)-padding,sprite);
}

int parsed_meta_count(const QString& text, const QString& key) {
    const QString marker = QStringLiteral("[meta ");
    const int start = text.indexOf(marker);
    if (start < 0) return 0;
    const int end = text.indexOf(QLatin1Char(']'), start);
    if (end < 0) return 0;
    const QStringList parts = text.mid(start + marker.size(), end - start - marker.size())
        .split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (const QString& part : parts) {
        const int eq = part.indexOf(QLatin1Char('='));
        if (eq <= 0 || part.left(eq) != key) continue;
        bool ok = false;
        const int value = part.mid(eq + 1).toInt(&ok);
        return ok ? value : 0;
    }
    return 0;
}

QString strip_message_markers(QString text,bool sample_metadata=false) {
    if (sample_metadata && text.startsWith(QStringLiteral("[system]"))) {
        return text.mid(QStringLiteral("[system]").size()).trimmed();
    }
    if (sample_metadata && text.startsWith(QStringLiteral("[date]"))) {
        return text.mid(QStringLiteral("[date]").size()).trimmed();
    }
    const int metaStart = text.indexOf(QStringLiteral("[meta "));
    if (sample_metadata && metaStart >= 0) {
        const int metaEnd = text.indexOf(QLatin1Char(']'), metaStart);
        if (metaEnd >= metaStart) {
            text.remove(metaStart, metaEnd - metaStart + 1);
        }
    }
    return text;
}

}  // namespace

void paintNativeMessageBubble(QPainter& painter,const QRect& rectangle,bool outgoing,
        bool attachedPrevious,bool attachedNext,bool tail,const QBrush& background) {
    const auto path=native_bubble_path(QRectF(rectangle),outgoing,attachedPrevious,attachedNext,tail);
    const auto shadow=native_bubble_shadow(outgoing);
    if(shadow.alpha())painter.fillPath(path.translated(0,1),shadow);
    painter.setPen(Qt::NoPen);painter.setBrush(background);painter.drawPath(path);
    if(tail){
        const QPoint target(outgoing?rectangle.x()+rectangle.width():rectangle.x()-6,rectangle.y()+rectangle.height()-10);
        painter.drawPixmap(target,native_bubble_tail(painter.brush(),target,std::clamp(qCeil(painter.device()->devicePixelRatioF()),1,3),outgoing));
        if(shadow.alpha()){
            const int left=rectangle.left()+(outgoing?kBubbleRadius:-6);
            const int right=rectangle.x()+rectangle.width()+(outgoing?6:-kBubbleRadius);
            painter.fillRect(QRect(left,rectangle.y()+rectangle.height(),std::max(0,right-left),1),shadow);
        }
    }
}
void paintNativeShortcutSent(QPainter& painter,QPoint position,const QColor& color){
    paint_footer_icon(&painter,"delivery_sent",color,position,QSize(13,11));
}


// ============================================================
// BubbleMessageModel
// ============================================================

BubbleMessageModel::BubbleMessageModel(QObject* parent)
    : QAbstractListModel(parent) {}

void BubbleMessageModel::setData(const DesktopChatStore* store,
                                 const std::string& current_user_id) {
    const bool account_changed = store && account_scope_ != store->account_scope();
    if (!store || account_changed || current_user_id_ != current_user_id) {
        contact_ids_.clear();
        contact_images_.clear();
        contacts_known_ = false;
    }
    if(store && account_scope_!=store->account_scope()) { account_scope_=store->account_scope(); thumbnails_.clear(); video_durations_.clear(); gif_infos_.clear(); gif_frames_.clear(); sticker_frames_.clear(); available_documents_.clear(); voice_durations_.clear(); active_voice_id_.clear(); voice_playing_=false; voice_position_=0; }
    const auto next_conversation=store ? store->selected_conversation_id() : std::string();
    const bool entered=store_!=store || current_user_id_!=current_user_id || conversation_id_!=next_conversation;
    if (entered || account_changed) {
        contact_presentations_.clear();
        document_transfer_peer_.clear();
        document_transfers_.clear();
    }
    if(entered) {unread_anchor_.clear();gif_frames_.clear();sticker_frames_.clear();available_documents_.clear();}
    unread_row_=-1;
    beginResetModel();
    store_ = store;
    current_user_id_ = current_user_id;
    messages_.clear();
    photo_groups_.clear();
    message_rows_.clear();
    cached_message_rows_.clear();
    conversation_id_.clear();
    if (store_ != nullptr) {
        if (const auto* conv = store_->selected_conversation()) {
            conversation_id_ = conv->conversation_id;
            // QListView virtualizes all currently loaded history; never discard older pages.
            const std::size_t total=conv->messages.size();
            const std::size_t tail=0;
            // A supplied read marker is authoritative. Missing markers and a
            // marker outside the loaded history cannot establish a boundary.
            // Freeze this entry boundary while read acknowledgements arrive.
            if((entered || (unread_anchor_.empty() && conv->unread_count>0)) && !scheduled_mode_) {
                const auto marker=std::find_if(conv->read_markers.begin(),conv->read_markers.end(),[&](const auto& m) { return m.user_id==current_user_id; });
                std::size_t first=total;
                if(marker!=conv->read_markers.end()) {
                    if(marker->last_read_message_id.empty() && tail==0) first=0;
                    else for(std::size_t i=tail;i<total;++i) if(conv->messages[i].message_id==marker->last_read_message_id) { first=i+1; break; }
                }
                for(std::size_t i=first;i<total;++i) if(!conv->messages[i].scheduled && !conv->messages[i].deleted && conv->messages[i].sender_user_id!=current_user_id && !conv->messages[i].message_id.empty()) { unread_anchor_=conv->messages[i].message_id; break; }
            }
            if(!entered && !unread_anchor_.empty()) {
                const auto anchor=std::find_if(conv->messages.begin(),conv->messages.end(),[&](const auto& m) { return m.message_id==unread_anchor_; });
                if(anchor!=conv->messages.end() && anchor->deleted) {
                    unread_anchor_.clear(); for(auto next=std::next(anchor);next!=conv->messages.end();++next) if(!next->deleted && !next->scheduled && next->sender_user_id!=current_user_id && !next->message_id.empty()) { unread_anchor_=next->message_id; break; }
                }
            }
            std::vector<const DesktopMessage*> visible;
            QSet<QString> needed_reply_targets;
            for (const auto& message : conv->messages) {
                if (message.scheduled == scheduled_mode_ && !message.deleted) {
                    visible.push_back(&message);
                    if (!message.reply_to_message_id.empty()) {
                        needed_reply_targets.insert(QString::fromStdString(message.reply_to_message_id));
                    }
                }
            }
            if (!needed_reply_targets.isEmpty()) {
                for (std::size_t position = 0; position < conv->messages.size(); ++position) {
                    const auto id = QString::fromStdString(conv->messages[position].message_id);
                    if (needed_reply_targets.remove(id)) {
                        cached_message_rows_.insert(id, position);
                        if (needed_reply_targets.isEmpty()) {
                            break;
                        }
                    }
                }
            }
            if(scheduled_mode_) std::stable_sort(visible.begin(),visible.end(),[](const auto* a,const auto* b) { return a->scheduled_at_ms<b->scheduled_at_ms; });
            QHash<QString, QString> group_leaders;
            for (std::size_t first = 0; first < visible.size();) {
                const auto* source = visible[first];
                std::size_t end = first + 1;
                if (!source->grouped_id.empty() && media::is_album_member(source->document_media, source->mime_type)
                        && !source->attachment_id.empty()) {
                    while (end < visible.size() && end - first < 10) {
                        const auto* next = visible[end];
                        if (next->grouped_id != source->grouped_id || next->sender_user_id != source->sender_user_id
                                || next->created_at_ms != source->created_at_ms
                                || !media::is_album_member(next->document_media, next->mime_type)
                                || next->attachment_id.empty() || next->reply_to_message_id != source->reply_to_message_id
                                || next->forwarded_from_conversation_id != source->forwarded_from_conversation_id) {
                            break;
                        }
                        ++end;
                    }
                }
                if (end - first >= 2) {
                    const auto lead = QString::fromStdString(visible[end - 1]->message_id);
                    std::vector<DesktopMessage> members;
                    for (auto position = first; position < end; ++position) {
                        group_leaders.insert(QString::fromStdString(visible[position]->message_id), lead);
                        members.push_back(*visible[position]);
                    }
                    photo_groups_.insert(lead, std::move(members));
                }
                first = end;
            }
            QDate day;
            for(const auto* selected:visible) {
                const auto member_id = QString::fromStdString(selected->message_id);
                if (group_leaders.contains(member_id) && group_leaders.value(member_id) != member_id) {
                    continue;
                }
                const auto& message=*selected;
                const auto shownTime=scheduled_mode_ ? message.scheduled_at_ms : message.created_at_ms;
                const auto next_day=QDateTime::fromMSecsSinceEpoch(shownTime).date();
                if(date_separators_enabled_ && shownTime>0 && day!=next_day && !(sample_metadata_enabled_ && QString::fromStdString(message.text).startsWith("[date]"))) {
                    decltype(messages_)::value_type chip;
                    const auto current=QDate::currentDate(); const bool includeYear=!scheduled_mode_ || (next_day.year()!=current.year() && std::abs(next_day.year()*12+next_day.month()-current.year()*12-current.month())>3);
                    chip.text="[date]"+std::string(scheduled_mode_ ? "Scheduled for " : "")+QLocale(QLocale::English,QLocale::UnitedStates).toString(next_day,includeYear ? "MMMM d, yyyy" : "MMMM d").toStdString();
                    chip.created_at_ms=shownTime;
                    messages_.push_back(std::move(chip)); day=next_day;
                }
                const auto members = photo_groups_.value(member_id);
                const bool unread_group = std::any_of(members.begin(), members.end(), [&](const auto& member) {
                    return member.message_id == unread_anchor_;
                });
                if(!unread_anchor_.empty() && (message.message_id==unread_anchor_ || unread_group)) {
                    unread_row_=static_cast<int>(messages_.size());
                    messages_.push_back({});
                }
                auto projected = message;
                if (!members.empty()) {
                    QVector<QString> captions;
                    for (const auto& member : members) {
                        captions.push_back(QString::fromStdString(member.text));
                    }
                    const int caption = native_photo_group_caption(captions);
                    projected.text = caption >= 0 ? members[caption].text : std::string{};
                    projected.edited = caption >= 0 ? members[caption].edited : message.edited;
                    projected.formatting = caption >= 0 ? members[caption].formatting : backend::TextFormatting{};
                }
                messages_.push_back(std::move(projected));
            }
        }
    }
    for(int row=0;row<static_cast<int>(messages_.size());++row) if(!messages_[row].message_id.empty()) message_rows_.insert(QString::fromStdString(messages_[row].message_id),row);
    for (auto it = photo_groups_.cbegin(); it != photo_groups_.cend(); ++it) {
        const int row = message_rows_.value(it.key(), -1);
        for (const auto& member : it.value()) {
            message_rows_.insert(QString::fromStdString(member.message_id), row);
        }
    }
    for(auto it=gif_frames_.begin();it!=gif_frames_.end();){
        const int row=message_rows_.value(it.key(),-1);
        if(row<0||messages_[row].deleted||!media::is_animation(messages_[row].document_media,messages_[row].mime_type)||QString::fromStdString(messages_[row].attachment_id)!=it->attachment)it=gif_frames_.erase(it);else ++it;
    }
    for(auto it=sticker_frames_.begin();it!=sticker_frames_.end();){
        const int row=message_rows_.value(it.key(),-1);
        if(row<0||messages_[row].deleted||!media::is_sticker(messages_[row].document_media,messages_[row].mime_type)
            ||messages_[row].document_media!=it->document||QString::fromStdString(messages_[row].attachment_id)!=it->attachment)it=sticker_frames_.erase(it);else ++it;
    }
    QHash<QString, ContactPresentation> next_presentations;
    for (const auto& message : messages_) {
        if (!message.contact_card || message.deleted) {
            continue;
        }
        const auto id = QString::fromStdString(message.message_id);
        const auto& vcard = message.contact_card->vcard;
        const auto previous = contact_presentations_.constFind(id);
        if (previous != contact_presentations_.cend() && previous->vcard == vcard) {
            next_presentations.insert(id, *previous);
            continue;
        }
        ContactPresentation presentation{vcard, {}, false};
        const auto fields = contacts::parse_vcard(vcard);
        presentation.has_details = !fields.empty();
        for (const auto& field : fields) {
            if (field.type <= contacts::VcardFieldType::PhoneOther) {
                presentation.phone = QString::fromStdString(field.value);
                break;
            }
        }
        next_presentations.insert(id, std::move(presentation));
    }
    contact_presentations_.swap(next_presentations);
    endResetModel();
}

void BubbleMessageModel::setSenderNames(const QHash<QString,QString>& names) {
    if(names==sender_names_) return; sender_names_=names;
    if(rowCount()>0) emit dataChanged(index(0),index(rowCount()-1),{SenderRole,AvatarNameRole,ReplyToSenderRole});
}

void BubbleMessageModel::set_contact_state(const std::string& actor, const std::string& scope,
                                          const QSet<QString>& contacts, bool known) {
    known = known && store_ && current_user_id_ == actor && account_scope_ == scope;
    const auto next = known ? contacts : QSet<QString>{};
    if (contacts_known_ == known && contact_ids_ == next) {
        return;
    }
    contacts_known_ = known;
    contact_ids_ = next;
    if (rowCount() > 0) {
        emit dataChanged(index(0), index(rowCount() - 1), {ContactBodyRole});
    }
}

void BubbleMessageModel::set_contact_images(const std::string& actor, const std::string& scope,
                                           const QHash<QString, QImage>& images) {
    const auto next = store_ && current_user_id_ == actor && account_scope_ == scope
        ? images : QHash<QString, QImage>{};
    if (contact_images_ != next) {
        contact_images_ = next;
        if (rowCount() > 0) {
            emit dataChanged(index(0), index(rowCount() - 1), {ContactAvatarRole});
        }
    }
}

void BubbleMessageModel::set_document_availability(QSet<QString> attachments) {
    if(available_documents_==attachments)return;
    available_documents_=std::move(attachments);
    if(!messages_.empty())emit dataChanged(index(0),index(int(messages_.size())-1),{DocumentAvailableRole});
}

void BubbleMessageModel::set_document_transfers(QString peer,
        QHash<QString, NativeDocumentTransfer> transfers) {
    if (document_transfer_peer_ == peer && document_transfers_ == transfers) {
        return;
    }
    document_transfer_peer_ = std::move(peer);
    document_transfers_ = std::move(transfers);
    if (!messages_.empty()) {
        emit dataChanged(index(0), index(int(messages_.size()) - 1),
                         {DocumentDownloadingRole, DocumentReceivedBytesRole, DocumentTotalBytesRole});
    }
}

void BubbleMessageModel::setThumbnailCache(const QHash<QString, QPixmap>& thumbnails,
                                            const QHash<QString,qint64>& videoDurations,
                                            const QHash<QString,NativeGifPreviewInfo>& gifs) {
    gif_infos_=gifs;
    thumbnails_ = thumbnails;
    video_durations_ = videoDurations;
    if (!messages_.empty()) {
        emit dataChanged(index(0), index(static_cast<int>(messages_.size()) - 1),
                         {ThumbnailRole,VideoDurationRole,GifKindRole,GifLoadedRole,MediaDimensionsRole,PollBodyRole,PhotoGroupRole});
    }
}

QModelIndex BubbleMessageModel::setGifFrame(const QString& message,const QString& attachment,QPixmap frame,bool active,QString error) {
    const int row=message_rows_.value(message,-1);
    if(row<0||messages_[row].deleted||QString::fromStdString(messages_[row].attachment_id)!=attachment||!media::is_animation(messages_[row].document_media,messages_[row].mime_type))return {};
    auto& value=gif_frames_[message];
    if(value.attachment!=attachment)value={attachment};
    value.active=active;value.error=std::move(error);
    if(!active)value.frame={};else if(!frame.isNull())value.frame=std::move(frame);
    return index(row);
}
void BubbleMessageModel::clearGifFrames(){gif_frames_.clear();}
QModelIndex BubbleMessageModel::set_sticker_frame(const QString& message, const QString& attachment,
    const media::DocumentMedia& document, QPixmap image, QString error) {
    const int row = message_rows_.value(message, -1);
    if (row < 0) {
        return {};
    }
    const auto& value = messages_[row];
    if (value.deleted || QString::fromStdString(value.attachment_id) != attachment
        || value.document_media != document || !media::is_sticker(value.document_media, value.mime_type)) {
        return {};
    }
    if (image.isNull() && error.isEmpty()) {
        sticker_frames_.remove(message);
    } else {
        sticker_frames_.insert(message, {attachment, document, std::move(image), std::move(error)});
    }
    const auto item = index(row);
    emit dataChanged(item, item, {ThumbnailRole, StickerLoadedRole, StickerErrorRole});
    return item;
}

void BubbleMessageModel::setSearchHighlight(const QString& search_query,
                                            const QString& focused_message_id) {
    if (search_query == search_query_ && focused_message_id == focused_message_id_) return;
    search_query_ = search_query;
    focused_message_id_ = focused_message_id;
    if (!messages_.empty()) {
        emit dataChanged(index(0), index(static_cast<int>(messages_.size()) - 1),
                         {MatchRole, FocusedRole});
    }
}

int BubbleMessageModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) return 0;
    return static_cast<int>(messages_.size());
}

void BubbleMessageModel::setVoicePlayback(const QString& id,bool playing,qint64 position,qint64 duration) {
    const auto previous=active_voice_id_; active_voice_id_=id; voice_playing_=playing; voice_position_=position;
    if(!id.isEmpty() && duration>0) voice_durations_[QString::fromStdString(conversation_id_)+"/"+id]=duration;
    for(int row=0;row<static_cast<int>(messages_.size());++row) { const auto message=QString::fromStdString(messages_[row].message_id); if(message==previous || message==id) emit dataChanged(index(row),index(row),{VoicePlayingRole,VoicePositionRole,VoiceDurationRole}); }
}

QVariant BubbleMessageModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid()) return {};
    const auto row = index.row();
    if (row < 0 || row >= static_cast<int>(messages_.size())) return {};
    const auto& m = messages_[static_cast<std::size_t>(row)];
    if (role == Qt::ToolTipRole && m.business_bot && !m.deleted) {
        // As with document names, remote identity text must not become tooltip markup.
        return QStringLiteral("<qt>%1 (@%2)</qt>").arg(
            QString::fromStdString(m.business_bot->name).toHtmlEscaped(),
            QString::fromStdString(m.business_bot->username).toHtmlEscaped());
    }
    const auto* conv=store_ ? store_->selected_conversation() : nullptr;
    const auto reply_target = [&]() -> const DesktopMessage* {
        if (!store_ || !conv || m.reply_to_message_id.empty() || conv->conversation_id != conversation_id_ ||
            store_->account_scope() != account_scope_) {
            return nullptr;
        }
        const auto position = cached_message_rows_.constFind(QString::fromStdString(m.reply_to_message_id));
        if (position == cached_message_rows_.cend() || *position >= conv->messages.size()) {
            return nullptr;
        }
        const auto& target = conv->messages[*position];
        return target.message_id == m.reply_to_message_id ? &target : nullptr;
    };
    const auto adjacent=[&](int other_row) {
        if(!conv || conv->conversation_id!=conversation_id_ || conv->peer_kind=="channel" || other_row<0 || other_row>=static_cast<int>(messages_.size())) return false;
        const auto& other=messages_[other_row];
        if (bool(m.business_bot) != bool(other.business_bot)
            || (m.business_bot && m.business_bot->id != other.business_bot->id)) {
            return false;
        }
        if(m.pin_action || other.pin_action || m.message_id.empty() || other.message_id.empty() || m.deleted || other.deleted || m.sender_user_id.empty() || m.sender_user_id!=other.sender_user_id || m.created_at_ms<=0 || other.created_at_ms<=0) return false;
        if(sample_metadata_enabled_ && (m.text.rfind("[system]",0)==0 || other.text.rfind("[system]",0)==0 || m.text.rfind("[date]",0)==0 || other.text.rfind("[date]",0)==0)) return false;
        const auto time=scheduled_mode_ ? m.scheduled_at_ms : m.created_at_ms,otherTime=scheduled_mode_ ? other.scheduled_at_ms : other.created_at_ms;
        if(std::max(time,otherTime)-std::min(time,otherTime)>=900000) return false;
        if(conversation_id_==current_user_id_ && (m.forwarded_from_sender_user_id!=other.forwarded_from_sender_user_id
            || m.forwarded_from_conversation_id!=other.forwarded_from_conversation_id
            || m.forwarded_from_name!=other.forwarded_from_name)) return false;
        return true;
    };
    switch (role) {
        case UnreadBarRole:    return row==unread_row_;
        case DateChipRole: return m.text.rfind("[date]",0)==0 && (m.message_id.empty() || sample_metadata_enabled_);
        case SampleMetadataRole: return sample_metadata_enabled_;
        case AttachedPreviousRole: return adjacent(row-1);
        case AttachedNextRole: return adjacent(row+1);
        case AvatarVisibleRole: return !m.pin_action && !adjacent(row+1);
        case AvatarNameRole: { const auto id=QString::fromStdString(m.sender_user_id); return sender_names_.value(id,id); }
        case ColorSeedRole: return QString::fromStdString(conv && conv->peer_kind=="channel" ? conv->conversation_id : m.sender_user_id);
        case TailRole: return !m.pin_action && !m.message_id.empty() && (!sample_metadata_enabled_ || (m.text.rfind("[system]",0)!=0 && m.text.rfind("[date]",0)!=0)) && !adjacent(row+1)
            && !(!m.deleted && (m.inline_mime().rfind("image/",0)==0 || m.inline_mime().rfind("video/",0)==0) && strip_message_markers(QString::fromStdString(m.text),sample_metadata_enabled_).trimmed().isEmpty());
        case MessageIdRole:    return QString::fromStdString(m.message_id);
        case OutgoingRole:     return m.sender_user_id==current_user_id_ && (!conv || conv->peer_kind!="channel");
        case SenderRole: {
            if (m.pin_action) return QString();
            if (!conv || (conv->peer_kind != "group" && conv->peer_kind != "megagroup" && conv->peer_kind != "supergroup" && conv->peer_kind != "channel")) return QString();
            if(adjacent(row-1)) return QString();
            if(conv->peer_kind=="channel") return QString::fromStdString(conv->title);
            const QString id=QString::fromStdString(m.sender_user_id);
            const auto name = sender_names_.value(id, id);
            const auto tag = conv->group_member_tags.tags.find(m.sender_user_id);
            return tag == conv->group_member_tags.tags.end()
                ? name : QStringLiteral("%1 · %2").arg(name, QString::fromStdString(tag->second));
        }
        case CallMessageRole: return !m.deleted && m.call_action.has_value();
        case CallKindRole: return m.call_action ? QString::fromStdString(m.call_action->kind) : QString();
        case CallOutcomeRole: return m.call_action ? QString::fromStdString(m.call_action->outcome) : QString();
        case CallDurationRole: return m.call_action ? qint64(m.call_action->duration_ms) : qint64(0);
        case PinServiceRole: return !m.deleted && m.pin_action.has_value();
        case PinServiceHtmlRole:
            return !m.deleted && m.pin_action ? pin_service_text(
                sender_names_.value(QString::fromStdString(m.sender_user_id), QString::fromStdString(m.sender_user_id)),
                reply_target()).html : QString();
        case TextRole:
            if (!m.deleted && m.pin_action) return pin_service_text(
                sender_names_.value(QString::fromStdString(m.sender_user_id), QString::fromStdString(m.sender_user_id)),
                reply_target()).text;
            if (m.deleted) return QStringLiteral("<deleted>");
            if (m.call_action) return native_call_message_title(*m.call_action, m.sender_user_id == current_user_id_);
            if (const auto& card=m.contact_card) {
                auto title=QString::fromStdString(card->display_name);
                if(!card->username.empty()) title+=QStringLiteral("\n@")+QString::fromStdString(card->username);
                return title+QStringLiteral("\nContact");
            }
            if (m.poll) {
                auto status = m.poll->closed ? QStringLiteral("Poll ended") : m.poll->quiz ? QStringLiteral("Quiz") : QStringLiteral("Poll");
                if (!m.poll->results_hidden) status += " · " + QString::number(m.poll->total_voters);
                return QString::fromStdString(m.text) + "\n" + status;
            }
            if (m.checklist) {
                const auto& tasks = m.checklist->tasks;
                const auto completed = std::count_if(tasks.begin(), tasks.end(), [](const auto& task) { return task.done_at_ms > 0; });
                return QString::fromStdString(m.text) + "\n" + QString("%1 of %2 complete").arg(completed).arg(tasks.size());
            }
            return QString::fromStdString(m.text);
        case ContactProfileRole: return !m.deleted && m.contact_card && !m.contact_card->user_id.empty();
        case ContactAvatarRole:
            return !m.deleted && !m.scheduled && !scheduled_mode_ && m.contact_card
                ? QVariant::fromValue(contact_images_.value(QString::fromStdString(m.contact_card->user_id))) : QVariant{};
        case ContactBodyRole: {
            if (m.deleted || m.scheduled || scheduled_mode_ || !m.contact_card) {
                return {};
            }
            const auto& card = *m.contact_card;
            const auto presentation = contact_presentations_.value(QString::fromStdString(m.message_id));
            if (card.user_id.empty() && !presentation.has_details) {
                return {};
            }
            const auto user = QString::fromStdString(card.user_id);
            QVariantMap body{{"user_id", user}, {"display_name", QString::fromStdString(card.display_name)},
                             {"username", QString::fromStdString(card.username)}, {"is_self", card.user_id == current_user_id_},
                             {"phone", presentation.phone}, {"has_details", presentation.has_details}};
            if (contacts_known_) {
                body.insert("is_contact", contact_ids_.contains(user));
            }
            return body;
        }
        case PollMessageRole: return !m.deleted && m.poll.has_value();
        case PollBodyRole: {
            if (m.deleted || !m.poll) return {};
            const auto& poll = *m.poll;
            const bool voted = poll.my_choices && !poll.my_choices->empty();
            const bool results = !poll.results_hidden && (poll.closed || voted);
            QVariantList options;
            for (int position = 0; position < int(poll.options.size()); ++position) {
                const int choice_index = poll.option_at(position);
                const auto& choice = poll.options[choice_index];
                const bool picked = voted
                    && std::find(poll.my_choices->begin(), poll.my_choices->end(), choice_index) != poll.my_choices->end();
                const auto photo_id = QString::fromStdString(choice.photo_attachment_id);
                options.push_back(QVariantMap{
                    {"text", QString::fromStdString(choice.text)},
                    {"picked", picked},
                    {"percent", results && poll.total_voters > 0
                        ? int(std::clamp(qRound(100. * choice.vote_count / poll.total_voters), 0, 100)) : 0},
                    {"hasPhoto", !photo_id.isEmpty()},
                    {"photo", QVariant::fromValue(thumbnails_.value(photo_id))},
                });
            }
            return QVariantMap{
                {"question", QString::fromStdString(m.text)},
                {"description", QString::fromStdString(poll.description)},
                {"status", poll.closed ? QStringLiteral("Poll ended")
                    : poll.quiz ? QStringLiteral("Quiz")
                    : poll.public_votes ? QStringLiteral("Public poll") : QStringLiteral("Anonymous poll")},
                {"results", results},
                {"options", options},
            };
        }
        case ChecklistMessageRole: return !m.deleted && m.checklist.has_value();
        case TextFormattingRole:
            return !m.deleted && !m.formatting.empty() ? QVariant::fromValue(m.formatting) : QVariant();
        case BusinessBotAuthorRole:
            return m.business_bot && !m.deleted ? QVariant(QVariantMap{
                {"id", QString::fromStdString(m.business_bot->id)},
                {"name", QString::fromStdString(m.business_bot->name)},
                {"username", QString::fromStdString(m.business_bot->username)},
            }) : QVariant();
        case ScheduleRepeatPeriodRole:
            return scheduled_mode_ && m.scheduled ? m.schedule_repeat_period : 0;
        case CreatedAtMsRole:  return static_cast<qlonglong>(scheduled_mode_ && !m.message_id.empty() ? m.scheduled_at_ms : m.created_at_ms);
        case TickRole: {
            if(scheduled_mode_) return QString();
            if (store_ == nullptr) return QString();
            return QString::fromStdString(store_->delivery_tick(conversation_id_, m.message_id));
        }
        case EditedRole:       return m.edited;
        case DeletedRole:      return m.deleted;
        case ReplyToRole:      return m.deleted ? QString() : QString::fromStdString(m.reply_to_message_id);
        case StoryReplyToRole: return m.deleted ? QString() : QString::fromStdString(m.story_reply_to_id);
        case ReplyToColorSeedRole: {
            const auto* target = reply_target();
            if (m.deleted || !target || target->deleted) {
                return QString();
            }
            return QString::fromStdString(
                conv->peer_kind == "channel" ? conv->conversation_id : target->sender_user_id);
        }
        case ReplyToSenderRole: {
            const auto* target = reply_target();
            if (m.deleted || !target || target->deleted) {
                return QStringLiteral("Message");
            }
            const auto id = QString::fromStdString(target->sender_user_id);
            return sender_names_.value(id, QStringLiteral("Message"));
        }
        case ReplyToTextRole: {
            if (m.deleted || m.reply_to_message_id.empty()) {
                return QString();
            }
            const auto* target = reply_target();
            if (!target) {
                return QStringLiteral("Message unavailable");
            }
            const auto& other = *target;
            if(other.deleted) return QStringLiteral("Deleted message");
            if (other.call_action) return native_call_message_title(*other.call_action, other.sender_user_id == current_user_id_);
            if(other.formatting.has_spoilers()) return QStringLiteral("Spoiler");
            if(const auto summary=presentation::message_media_summary(other))return *summary;
            if(other.text.empty() && !other.attachment_id.empty()) return other.inline_mime().rfind("audio/",0)==0 ? QStringLiteral("Voice message") : other.inline_mime().rfind("image/",0)==0 ? QStringLiteral("Photo") : QString::fromStdString(other.filename);
            return QString::fromStdString(other.text);
        }
        case ForwardedFromRole: {
            if (m.deleted || (m.send_forward_source && m.send_forward_source->options.drop_author)) return QString();
            if (!m.forwarded_from_name.empty()) return QString::fromStdString(m.forwarded_from_name);
            if (m.forwarded_from_message_id.empty()) return QString();
            const auto id = QString::fromStdString(m.forwarded_from_sender_user_id.empty()
                ? m.forwarded_from_conversation_id : m.forwarded_from_sender_user_id);
            return sender_names_.value(id, id);
        }
        case ReactionsRole:    return m.deleted ? QString() : QString::fromStdString(m.reaction_summary);
        case PinnedRole:       return m.pinned && !m.deleted;
        case FailedRole:       return (m.delivery_state == "failed");
        case PendingRole:      return (m.delivery_state == "pending");
        case AvatarSeedRole: {
            return conv && m.sender_user_id!=current_user_id_ && (conv->peer_kind == "group" || conv->peer_kind == "megagroup" || conv->peer_kind == "supergroup")
                ? QString::fromStdString(m.sender_user_id) : QString();
        }
        case FocusedRole:
            return !focused_message_id_.isEmpty()
                && contains_message_at(index.row(), focused_message_id_);
        case MatchRole: {
            if (m.deleted || search_query_.isEmpty()) return false;
            const auto members = photo_groups_.value(QString::fromStdString(m.message_id));
            return QString::fromStdString(m.text).contains(search_query_, Qt::CaseInsensitive)
                || std::any_of(members.begin(), members.end(), [&](const auto& member) {
                    return QString::fromStdString(member.text).contains(search_query_, Qt::CaseInsensitive);
                });
        }
        case AttachmentIdRole: return m.deleted ? QString() : QString::fromStdString(m.attachment_id);
        case AttachmentMimeRole: return m.deleted || media::is_sent_as_file(m.document_media)
                ? QString() : QString::fromStdString(m.mime_type);
        case DocumentDownloadingRole:
        case DocumentReceivedBytesRole:
        case DocumentTotalBytesRole: {
            const auto found = document_transfers_.constFind(QString::fromStdString(m.attachment_id));
            const bool active = !scheduled_mode_ && !m.deleted && native_document(index)
                && document_transfer_peer_ == QString::fromStdString(conversation_id_)
                && found != document_transfers_.cend();
            if (role == DocumentDownloadingRole) {
                return active;
            }
            return QVariant::fromValue<qlonglong>(active
                ? (role == DocumentReceivedBytesRole ? found->received_bytes : found->total_bytes)
                : (role == DocumentReceivedBytesRole ? 0 : -1));
        }
        case DocumentAvailableRole:
            return !m.deleted && !m.attachment_id.empty()
                && !m.inline_mime().starts_with("image/") && !m.inline_mime().starts_with("video/") && !m.inline_mime().starts_with("audio/")
                && !media::is_sticker(m.document_media,m.mime_type) && !media::is_animation(m.document_media,m.mime_type)
                && available_documents_.contains(QString::fromStdString(m.attachment_id));
        case FilenameRole: return m.deleted ? QString() : QString::fromStdString(m.filename);
        case SizeBytesRole: return QVariant::fromValue<qlonglong>(m.deleted ? 0 : m.size_bytes);
        case BottomViewsRole: return sample_metadata_enabled_ ? parsed_meta_count(QString::fromStdString(m.text), QStringLiteral("views")) : 0;
        case BottomRepliesRole: {
            if(!sample_metadata_enabled_) return 0;
            const QString text = QString::fromStdString(m.text);
            const int comments = parsed_meta_count(text, QStringLiteral("comments"));
            return comments > 0 ? comments : parsed_meta_count(text, QStringLiteral("replies"));
        }
        case BottomForwardsRole: return sample_metadata_enabled_ ? parsed_meta_count(QString::fromStdString(m.text), QStringLiteral("forwards")) : 0;
        case VoicePlayingRole: return active_voice_id_==QString::fromStdString(m.message_id) && voice_playing_;
        case VoicePositionRole: return active_voice_id_==QString::fromStdString(m.message_id) ? voice_position_ : qint64(0);
        case VoiceDurationRole: {
            const auto cached = voice_durations_.value(QString::fromStdString(conversation_id_ + "/" + m.message_id), -1);
            if (cached >= 0) {
                return cached;
            }
            return m.document_media && (media::is_voice_message(m.document_media, m.mime_type, m.filename)
                || media::is_music(m.document_media, m.mime_type, m.filename))
                ? qint64(m.document_media->duration_ms) : qint64(0);
        }
        case VoiceDocumentRole:
            return !m.deleted && media::is_voice_message(m.document_media, m.mime_type, m.filename);
        case MediaUnreadRole:
            if (m.deleted || m.scheduled || !m.document_media
                    || !media::valid_document_media_for_mime(*m.document_media, m.mime_type)
                    || (m.document_media->kind != media::DocumentMediaKind::Voice
                        && m.document_media->kind != media::DocumentMediaKind::VideoNote)) {
                return {};
            }
            return m.media_unread ? QVariant(*m.media_unread) : QVariant{};
        case MusicDocumentRole:
            return !m.deleted && media::is_music(m.document_media, m.mime_type, m.filename);
        case VideoNoteDocumentRole:
            return !m.deleted && media::is_video_note(m.document_media, m.mime_type, m.filename);
        case AnimatedDocumentRole: return !m.deleted&&media::is_animation(m.document_media,m.mime_type);
        case StickerDocumentRole:return !m.deleted&&media::is_sticker(m.document_media,m.mime_type);
        case StickerLoadedRole:return !m.deleted&&media::is_sticker(m.document_media,m.mime_type)&&!sticker_frames_.value(QString::fromStdString(m.message_id)).image.isNull();
        case StickerErrorRole:return !m.deleted?sticker_frames_.value(QString::fromStdString(m.message_id)).error:QString();
        case StickerAltRole:return !m.deleted&&media::is_sticker(m.document_media,m.mime_type)?QString::fromStdString(m.document_media->sticker->alt):QString();
        case StickerSetIdRole:return !m.deleted&&media::is_sticker(m.document_media,m.mime_type)?QString::fromStdString(m.document_media->sticker->set_id):QString();
        case GifKindRole: {
            if (m.deleted || media::is_sent_as_file(m.document_media)) return 0;
            if (media::is_sticker(m.document_media, m.mime_type)) return -1;
            // A missing decoder entry has kind -1; it does not make a photo animated.
            if (!media::is_animation(m.document_media, m.mime_type)) {
                return 0;
            }
            const auto info = gif_infos_.value(QString::fromStdString(m.attachment_id));
            return info.kind ? info.kind : (media::is_gifv(m.document_media, m.mime_type) ? 1 : 0);
        }
        case GifLoadedRole: return !m.deleted&&!media::is_sticker(m.document_media,m.mime_type)&&gif_infos_.value(QString::fromStdString(m.attachment_id)).loaded;
        case GifActiveRole: {const auto state=gif_frames_.value(QString::fromStdString(m.message_id));return !m.deleted&&state.attachment==QString::fromStdString(m.attachment_id)&&state.active;}
        case GifErrorRole: {const auto state=gif_frames_.value(QString::fromStdString(m.message_id));return !m.deleted&&state.attachment==QString::fromStdString(m.attachment_id)?state.error:QString();}
        case MediaDimensionsRole: {
            if (m.deleted) {
                return QSize();
            }
            if (m.attachment_id == "pending" && !m.send_body_key.empty()
                    && m.mime_type == "image/png" && !m.document_media) {
                return thumbnails_.value(QStringLiteral("pending-photo-album:")
                    + QString::fromStdString(m.send_body_key)).size();
            }
            if (media::is_sticker(m.document_media, m.mime_type)) {
                return QSize(m.document_media->width, m.document_media->height);
            }
            const auto info = gif_infos_.value(QString::fromStdString(m.attachment_id));
            if (!info.dimensions.isEmpty()) {
                return info.dimensions;
            }
            if (m.document_media && m.document_media->width > 0 && m.document_media->height > 0) {
                return QSize(m.document_media->width, m.document_media->height);
            }
            return thumbnails_.value(QString::fromStdString(m.attachment_id)).size();
        }
        case VideoDurationRole: {if(m.deleted||media::is_sticker(m.document_media,m.mime_type))return qint64(-1);const auto decoded=video_durations_.value(QString::fromStdString(m.attachment_id),-1);return decoded>=0?decoded:m.document_media&&m.document_media->duration_ms>0?qint64(m.document_media->duration_ms):qint64(-1);}
        case PhotoGroupRole: {
            QVariantList result;
            const auto found = photo_groups_.constFind(QString::fromStdString(m.message_id));
            if (found != photo_groups_.cend()) {
                for (const auto& member : *found) {
                    const auto key = member.send_album_size > 0 && member.attachment_id == "pending"
                        ? QStringLiteral("pending-photo-album:") + QString::fromStdString(member.send_body_key)
                        : QString::fromStdString(member.attachment_id);
                    const auto frame = thumbnails_.value(key);
                    const bool video = media::is_regular_album_video(member.document_media, member.mime_type);
                    auto cell = QVariantMap{{"id", QString::fromStdString(member.message_id)},
                        {"attachment", QString::fromStdString(member.attachment_id)}, {"frame", frame},
                        {"size", frame.isNull() ? video
                            ? QSize(member.document_media->width, member.document_media->height) : QSize(4, 3)
                            : frame.size()}};
                    if (video) {
                        cell.insert("video", true);
                        cell.insert("duration_ms", member.document_media->duration_ms);
                    }
                    result.push_back(std::move(cell));
                }
            }
            return result;
        }
        case PhotoGroupCaptionIdRole: {
            const auto members = photo_groups_.value(QString::fromStdString(m.message_id));
            QVector<QString> captions;
            for (const auto& member : members) {
                captions.push_back(QString::fromStdString(member.text));
            }
            const int caption = native_photo_group_caption(captions);
            return caption >= 0 ? QString::fromStdString(members[caption].message_id)
                : QString::fromStdString(m.message_id);
        }
        case ThumbnailRole: {
            if (media::is_sent_as_file(m.document_media)) return QVariant::fromValue(QPixmap());
            if(m.deleted) return QVariant::fromValue(QPixmap());
            if (m.attachment_id.empty()) return QVariant::fromValue(QPixmap());
            const QString key = m.attachment_id == "pending" && !m.send_body_key.empty()
                    && media::is_album_member(m.document_media, m.mime_type)
                ? QStringLiteral("pending-photo-album:") + QString::fromStdString(m.send_body_key)
                : QString::fromStdString(m.attachment_id);
            if(media::is_sticker(m.document_media,m.mime_type))return QVariant::fromValue(sticker_frames_.value(QString::fromStdString(m.message_id)).image);
            const auto gif=gif_frames_.value(QString::fromStdString(m.message_id));
            if(gif.active&&gif.attachment==key&&!gif.frame.isNull())return QVariant::fromValue(gif.frame);
            auto it = thumbnails_.find(key);
            if (it == thumbnails_.end()) return QVariant::fromValue(QPixmap());
            return QVariant::fromValue(it.value());
        }
        default:               return {};
    }
}

QHash<int, QByteArray> BubbleMessageModel::roleNames() const {
    return {
        {MessageIdRole,     "messageId"},
        {UnreadBarRole,     "unreadBar"}, {DateChipRole,"dateChip"}, {SampleMetadataRole,"sampleMetadata"},
        {AttachedPreviousRole,"attachedPrevious"}, {AttachedNextRole,"attachedNext"},
        {TailRole,"tail"}, {AvatarVisibleRole,"avatarVisible"}, {AvatarNameRole,"avatarName"}, {ColorSeedRole,"colorSeed"},
        {OutgoingRole,      "outgoing"},
        {SenderRole,        "sender"},
        {TextRole,          "text"},
        {ScheduleRepeatPeriodRole, "scheduleRepeatPeriod"},
        {BusinessBotAuthorRole, "businessBotAuthor"},
        {CreatedAtMsRole,   "createdAtMs"},
        {TickRole,          "tick"},
        {EditedRole,        "edited"},
        {DeletedRole,       "deleted"},
        {ReplyToRole,       "replyTo"},
        {StoryReplyToRole,  "storyReplyTo"},
        {ReplyToTextRole,   "replyToText"},
        {ReplyToColorSeedRole, "replyToColorSeed"},
        {ReplyToSenderRole, "replyToSender"},
        {ForwardedFromRole, "forwardedFrom"},
        {ReactionsRole,     "reactions"},
        {PinnedRole,        "pinned"},
        {FailedRole,        "failed"},
        {PendingRole,       "pending"},
        {AvatarSeedRole,    "avatarSeed"},
        {FocusedRole,       "focused"},
        {MatchRole,         "match"},
        {AttachmentIdRole,  "attachmentId"},
        {AttachmentMimeRole,"attachmentMime"}, {DocumentAvailableRole,"documentAvailable"},
        {DocumentDownloadingRole, "documentDownloading"},
        {DocumentReceivedBytesRole, "documentReceivedBytes"},
        {DocumentTotalBytesRole, "documentTotalBytes"},
        {FilenameRole,      "filename"},
        {VideoDurationRole, "videoDuration"},
        {GifKindRole,"gifKind"},{GifActiveRole,"gifActive"},{GifLoadedRole,"gifLoaded"},{GifErrorRole,"gifError"},{MediaDimensionsRole,"mediaDimensions"},{AnimatedDocumentRole,"animatedDocument"},
        {StickerDocumentRole,"stickerDocument"},{StickerLoadedRole,"stickerLoaded"},{StickerErrorRole,"stickerError"},{StickerAltRole,"stickerAlt"},{StickerSetIdRole,"stickerSetId"},
        {VoiceDocumentRole, "voiceDocument"}, {MusicDocumentRole, "musicDocument"},
        {VideoNoteDocumentRole, "videoNoteDocument"},
        {MediaUnreadRole, "mediaUnread"},
        {ContactBodyRole, "contactBody"},
        {ContactAvatarRole, "contactAvatar"},
        {PinServiceRole, "pinService"},
        {PinServiceHtmlRole, "pinServiceHtml"},
        {PhotoGroupRole, "photoGroup"},
        {PhotoGroupCaptionIdRole, "photoGroupCaptionId"},
        {CallMessageRole, "callMessage"},
        {CallKindRole, "callKind"},
        {CallOutcomeRole, "callOutcome"},
        {CallDurationRole, "callDuration"},
        {SizeBytesRole,     "sizeBytes"},
        {BottomViewsRole,   "bottomViews"},
        {BottomRepliesRole, "bottomReplies"},
        {BottomForwardsRole,"bottomForwards"},
        {VoicePlayingRole,"voicePlaying"},
        {VoicePositionRole,"voicePosition"},
        {VoiceDurationRole,"voiceDuration"},
        {ThumbnailRole,     "thumbnail"},
    };
}

QString BubbleMessageModel::messageIdAt(int row) const {
    if (row < 0 || row >= static_cast<int>(messages_.size())) return {};
    return QString::fromStdString(messages_[static_cast<std::size_t>(row)].message_id);
}


QStringList BubbleMessageModel::member_ids_at(int row) const {
    QStringList result;
    const auto id = messageIdAt(row);
    const auto found = photo_groups_.constFind(id);
    if (found == photo_groups_.cend()) {
        if (!id.isEmpty()) {
            result.push_back(id);
        }
    } else {
        for (const auto& message : *found) {
            result.push_back(QString::fromStdString(message.message_id));
        }
    }
    return result;
}

bool BubbleMessageModel::contains_message_at(int row, const QString& id) const {
    return row >= 0 && !id.isEmpty() && message_rows_.value(id, -1) == row;
}

// ============================================================
// BubbleDelegate
// ============================================================

QString native_call_message_title(const calls::CallMessage& action, bool outgoing) {
    if (!calls::valid_call_message(action)) {
        return {};
    }
    const bool missed = action.outcome == "missed" || action.outcome == "canceled";
    const auto prefix = outgoing ? missed ? QStringLiteral("Canceled") : QStringLiteral("Outgoing")
        : missed ? QStringLiteral("Missed") : action.outcome == "declined" ? QStringLiteral("Declined")
        : QStringLiteral("Incoming");
    return prefix + (action.kind == "video" ? QStringLiteral(" video call") : QStringLiteral(" call"));
}

QString native_call_message_status(qint64 created_at_ms, qint64 duration_ms) {
    auto result = QLocale().toString(QDateTime::fromMSecsSinceEpoch(created_at_ms).time(), QLocale::ShortFormat);
    const auto seconds = duration_ms / 1000;
    if (seconds > 0) {
        const auto duration = seconds > 59
            ? QStringLiteral("%1 min %2 s").arg(seconds / 60).arg(seconds % 60)
            : QStringLiteral("%1 %2").arg(seconds).arg(seconds == 1 ? QStringLiteral("second") : QStringLiteral("seconds"));
        result += QStringLiteral(", ") + duration;
    }
    return result;
}

BubbleDelegate::BubbleDelegate(QObject* parent) : QStyledItemDelegate(parent) {}

void BubbleDelegate::clearDocumentTooltip() {
    if(native_document_tooltip_owner!=this)return;
    if(QToolTip::isVisible()&&QToolTip::text()==native_document_tooltip_text)QToolTip::hideText();
    native_document_tooltip_owner.clear();native_document_tooltip_text.clear();
}

bool BubbleDelegate::helpEvent(QHelpEvent* event,QAbstractItemView* view,
                              const QStyleOptionViewItem& option,const QModelIndex& index) {
    if(!event||!view)return false;
    if(event->type()==QEvent::ToolTip&&index.data(BubbleMessageModel::StickerDocumentRole).toBool()){
        const auto error=index.data(BubbleMessageModel::StickerErrorRole).toString();
        QToolTip::showText(event->globalPos(),error.isEmpty()?index.data(BubbleMessageModel::StickerAltRole).toString():error,view);return true;
    }
    if(event->type()!=QEvent::ToolTip||!native_document(index))
        return QStyledItemDelegate::helpEvent(event,view,option,index);
    const auto card=attachmentCardRect(option,index);
    const QRect name(card.left()+44+11,card.top()+4,std::max(0,card.width()-44-11),QFontMetrics(base_font(13,true)).height());
    const auto filename=native_document_name(index);
    if(!name.contains(event->pos())||native_document_elided_name(filename,name.width(),base_font(13,true))==filename) {
        clearDocumentTooltip();return true;
    }
    // QToolTip otherwise auto-detects HTML in a remote filename.
    native_document_tooltip_owner=this;native_document_tooltip_text="<qt>"+filename.toHtmlEscaped()+"</qt>";
    QToolTip::showText(event->globalPos(),native_document_tooltip_text,view->viewport(),name);
    return true;
}

void BubbleDelegate::setPalette(const DesktopBubblePalette& palette) {
    palette_ = palette;
}

void BubbleDelegate::setPeerColors(QHash<QString,QColor> colors) {
    if(peer_colors_==colors) return;
    peer_colors_=std::move(colors);
    if(auto* view=qobject_cast<QAbstractItemView*>(parent())) view->viewport()->update();
}

void BubbleDelegate::setPreviewPeerColor(QColor color) {
    preview_peer_color_=std::move(color);
    if(auto* view=qobject_cast<QAbstractItemView*>(parent())) view->viewport()->update();
}

void BubbleDelegate::setLinkPreviews(QHash<QString,BubbleLinkPreview> previews) {
    link_previews_=std::move(previews);
    if(auto* view=qobject_cast<QAbstractItemView*>(parent())) {
        if(view->model()) for(int row=0;row<view->model()->rowCount();++row) emit sizeHintChanged(view->model()->index(row,0));
        view->viewport()->update();
    }
}

QRect BubbleDelegate::linkPreviewRect(const QStyleOptionViewItem& option,const QModelIndex& index) const {
    const auto layout=measure(index,option.rect.width());
    if(!layout.linkPreviewHeight) return {};
    const bool outgoing=index.data(BubbleMessageModel::OutgoingRole).toBool();
    const int left=outgoing ? option.rect.right()-kSideMargin-layout.bubbleSize.width() : index.data(BubbleMessageModel::AvatarSeedRole).toString().isEmpty() ? kSideMargin : kSideMargin+kAvatarSize+kAvatarBubbleGap;
    return QRect(left+kBubblePaddingX,option.rect.top()+message_top_padding(index)+kBubblePaddingY+layout.senderHeight+layout.forwardedHeight+layout.replyHeight+layout.pinnedHeight+layout.thumbnailHeight+layout.fileCardHeight+layout.pollCardHeight+layout.systemHeight+layout.textHeight+kLinkPreviewSkip,layout.bubbleSize.width()-2*kBubblePaddingX,layout.linkPreviewHeight-kLinkPreviewSkip);
}

QRect BubbleDelegate::conference_link_rect(const QStyleOptionViewItem& original, const QModelIndex& index) const {
    if (!is_conference_invitation(index)) {
        return {};
    }
    auto option = original;
    option.rect.setTop(option.rect.top() + topPadding(original, index));
    const auto layout = measure(index, option.rect.width());
    const bool outgoing = index.data(BubbleMessageModel::OutgoingRole).toBool();
    int left = outgoing ? option.rect.right() - kSideMargin - layout.bubbleSize.width()
        : option.rect.left() + kSideMargin
            + (index.data(BubbleMessageModel::AvatarSeedRole).toString().isEmpty() ? 0 : kAvatarSize + kAvatarBubbleGap - 1);
    const int right = left + layout.bubbleSize.width() - 1;
    left += qRound(selection_progress_ * std::clamp(qreal(option.rect.right() - right - 11 - 30), -30., 0.));
    const int top = option.rect.top() + message_top_padding(index) + kBubblePaddingY
        + layout.senderHeight + layout.forwardedHeight + layout.replyHeight + layout.pinnedHeight;
    return QRect(left + kBubblePaddingX, top, layout.bubbleSize.width() - 2 * kBubblePaddingX, layout.textHeight);
}

void BubbleDelegate::setInteractionRows(int hovered_row, int pressed_row) {
    hovered_row_ = hovered_row;
    pressed_row_ = pressed_row;
}

QRect BubbleDelegate::replyRect(const QStyleOptionViewItem& original,const QModelIndex& index) const {
    if(!index.isValid() || index.data(BubbleMessageModel::ReplyToRole).toString().isEmpty() || index.data(BubbleMessageModel::DeletedRole).toBool()) return {};
    auto option=original; option.rect.setTop(option.rect.top()+topPadding(original,index)); const auto layout=measure(index,option.rect.width());
    const bool outgoing=index.data(BubbleMessageModel::OutgoingRole).toBool(); const bool avatar=!index.data(BubbleMessageModel::AvatarSeedRole).toString().isEmpty();
    const int x=outgoing ? option.rect.right()-kSideMargin-layout.bubbleSize.width() : option.rect.left()+kSideMargin+(avatar ? kAvatarSize+kAvatarBubbleGap-1 : 0);
    const int y=option.rect.top()+message_top_padding(index)+kBubblePaddingY+layout.senderHeight+layout.forwardedHeight;
    return QRect(x+kBubblePaddingX,y,layout.bubbleSize.width()-2*kBubblePaddingX,layout.replyHeight);
}

QVector<QPair<QString,QRect>> BubbleDelegate::reactionRects(const QStyleOptionViewItem& original,const QModelIndex& index) const {
    QVector<QPair<QString,QRect>> result;
    if(!selectable_timeline_message(index)) return result;
    auto option=original; option.rect.setTop(option.rect.top()+topPadding(original,index));
    const auto layout=measure(index,option.rect.width()); if(layout.reactionsHeight<=0) return result;
    const bool outgoing=index.data(BubbleMessageModel::OutgoingRole).toBool(),photo=native_media(index) && layout.textHeight==0 && layout.pollCardHeight==0;
    int x=outgoing ? option.rect.right()-kSideMargin-layout.bubbleSize.width() : option.rect.left()+kSideMargin+(index.data(BubbleMessageModel::AvatarSeedRole).toString().isEmpty() ? 0 : kAvatarSize+kAvatarBubbleGap-1);
    const int right=x+layout.bubbleSize.width()-1;
    x+=qRound(selection_progress_*std::clamp(qreal(option.rect.right()-right-11-30),-30.,0.));
    x+=photo ? 0 : kBubblePaddingX;
    const int width=layout.bubbleSize.width()-(photo ? 0 : 2*kBubblePaddingX),left=x;
    const int topInset=standalone_media(index) || (native_media(index) && layout.senderHeight+layout.forwardedHeight+layout.replyHeight==0) ? 0 : kBubblePaddingY;
    int y=option.rect.top()+message_top_padding(index)+topInset+layout.senderHeight+layout.forwardedHeight+layout.replyHeight+layout.pinnedHeight+layout.thumbnailHeight+layout.fileCardHeight+layout.pollCardHeight+layout.systemHeight+layout.textHeight+layout.linkPreviewHeight+5;
    for(const auto& chip:native_reaction_chips(index.data(BubbleMessageModel::ReactionsRole).toString(),width)) {
        if(x!=left && x+chip.width>left+width) { x=left; y+=26; }
        result.push_back({chip.token,QRect(x,y,chip.width,22)}); x+=chip.width+4;
    }
    return result;
}

QRect BubbleDelegate::photoRect(const QStyleOptionViewItem& original,const QModelIndex& index) const {
    if(!index.isValid() || index.data(BubbleMessageModel::DeletedRole).toBool() || !native_media(index)) return {};
    auto option=original; option.rect.setTop(option.rect.top()+topPadding(original,index));
    const auto layout=measure(index,option.rect.width()); if(layout.thumbnailHeight<=0) return {};
    const bool outgoing=index.data(BubbleMessageModel::OutgoingRole).toBool(),avatar=!index.data(BubbleMessageModel::AvatarSeedRole).toString().isEmpty();
    const int x=outgoing ? option.rect.right()-kSideMargin-layout.bubbleSize.width() : option.rect.left()+kSideMargin+(avatar ? kAvatarSize+kAvatarBubbleGap-1 : 0);
    const int inset=standalone_media(index) || layout.senderHeight+layout.forwardedHeight+layout.replyHeight==0 ? 0 : kBubblePaddingY;
    const int y=option.rect.top()+message_top_padding(index)+inset+layout.senderHeight+layout.forwardedHeight+layout.replyHeight;
    return QRect(x,y,layout.thumbnailWidth,layout.thumbnailHeight-(layout.textHeight>0 ? 5 : 0));
}

QString BubbleDelegate::photo_member_at(const QStyleOptionViewItem& option,
        const QModelIndex& index, QPoint point) const {
    const auto members = index.data(BubbleMessageModel::PhotoGroupRole).toList();
    const auto tiles = photo_group_tiles(index, photoRect(option, index));
    const int hit = native_photo_group_hit(tiles, point);
    if (hit >= 0 && hit < members.size()) {
        return members[hit].toMap().value("id").toString();
    }
    return {};
}

QRect BubbleDelegate::attachmentCardRect(const QStyleOptionViewItem& original,const QModelIndex& index) const {
    if(!index.isValid() || index.data(BubbleMessageModel::DeletedRole).toBool()) return {};
    auto option=original; option.rect.setTop(option.rect.top()+topPadding(original,index)); const auto layout=measure(index,option.rect.width()); if(layout.fileCardHeight==0) return {};
    const bool outgoing=index.data(BubbleMessageModel::OutgoingRole).toBool(); const bool avatar=!index.data(BubbleMessageModel::AvatarSeedRole).toString().isEmpty();
    const int x=outgoing ? option.rect.right()-kSideMargin-layout.bubbleSize.width() : option.rect.left()+kSideMargin+(avatar ? kAvatarSize+kAvatarBubbleGap-1 : 0);
    const int y=option.rect.top()+message_top_padding(index)+kBubblePaddingY+layout.senderHeight+layout.forwardedHeight+layout.replyHeight+layout.pinnedHeight+layout.thumbnailHeight+layout.systemHeight;
    const int topMinus=native_document(index)&&layout.senderHeight+layout.forwardedHeight+layout.replyHeight>0?6:0;
    return QRect(x+kBubblePaddingX+(native_document(index)?1:0),y-topMinus,layout.bubbleSize.width()-2*kBubblePaddingX,44);
}

QRect BubbleDelegate::contact_action_rect(const QStyleOptionViewItem& option, const QModelIndex& index, bool adding) const {
    return contact_button_rect(contactCardRect(option, index), index.data(BubbleMessageModel::ContactBodyRole).toMap(), adding);
}

QRect BubbleDelegate::contactCardRect(const QStyleOptionViewItem& original,const QModelIndex& index) const {
    if(!index.isValid() || (index.data(BubbleMessageModel::ContactBodyRole).toMap().isEmpty()
            && !index.data(BubbleMessageModel::PollMessageRole).toBool()
            && !index.data(BubbleMessageModel::ChecklistMessageRole).toBool())) return {};
    auto option=original;
    option.rect.setTop(option.rect.top()+topPadding(original,index));
    const auto layout=measure(index,option.rect.width());
    const bool outgoing=index.data(BubbleMessageModel::OutgoingRole).toBool();
    const bool avatar=!index.data(BubbleMessageModel::AvatarSeedRole).toString().isEmpty();
    const int x=outgoing ? option.rect.right()-kSideMargin-layout.bubbleSize.width()
                         : option.rect.left()+kSideMargin+(avatar ? kAvatarSize+kAvatarBubbleGap-1 : 0);
    const int y=option.rect.top()+message_top_padding(index)+kBubblePaddingY
        +layout.senderHeight+layout.forwardedHeight+layout.replyHeight+layout.pinnedHeight;
    if (index.data(BubbleMessageModel::PollMessageRole).toBool()) {
        const int top_inset = native_media(index)
            && layout.senderHeight + layout.forwardedHeight + layout.replyHeight == 0 ? 0 : kBubblePaddingY;
        const int poll_top = y - kBubblePaddingY + top_inset + layout.thumbnailHeight + layout.fileCardHeight;
        return QRect(x + kBubblePaddingX, poll_top,
                     std::min(layout.bubbleSize.width() - 2 * kBubblePaddingX, layout.pollCardWidth),
                     layout.pollCardHeight);
    }
    return QRect(x+kBubblePaddingX,y,layout.bubbleSize.width()-2*kBubblePaddingX,layout.textHeight);
}

QRect BubbleDelegate::text_body_rect(const QStyleOptionViewItem& original, const QModelIndex& index) const {
    if (!index.isValid() || index.data(BubbleMessageModel::DeletedRole).toBool()
        || index.data(BubbleMessageModel::UnreadBarRole).toBool() || index.data(BubbleMessageModel::DateChipRole).toBool()
        || index.data(BubbleMessageModel::PinServiceRole).toBool() || index.data(BubbleMessageModel::CallMessageRole).toBool()
        || index.data(BubbleMessageModel::PollMessageRole).toBool() || index.data(BubbleMessageModel::ChecklistMessageRole).toBool()
        || !index.data(BubbleMessageModel::ContactBodyRole).toMap().isEmpty()) {
        return {};
    }
    auto option = original;
    option.rect.setTop(option.rect.top() + topPadding(original, index));
    const auto layout = measure(index, option.rect.width());
    if (layout.textHeight <= 0 || layout.systemHeight > 0) {
        return {};
    }
    const bool outgoing = index.data(BubbleMessageModel::OutgoingRole).toBool();
    const bool avatar = !index.data(BubbleMessageModel::AvatarSeedRole).toString().isEmpty();
    int x = outgoing ? option.rect.right() - kSideMargin - layout.bubbleSize.width()
        : option.rect.left() + kSideMargin + (avatar ? kAvatarSize + kAvatarBubbleGap - 1 : 0);
    const int right = x + layout.bubbleSize.width() - 1;
    x += qRound(selection_progress_ * std::clamp(qreal(option.rect.right() - right - 11 - 30), -30., 0.));
    const int inset = native_media(index) && layout.senderHeight + layout.forwardedHeight + layout.replyHeight == 0
        ? 0 : kBubblePaddingY;
    const int y = option.rect.top() + message_top_padding(index) + inset + layout.senderHeight
        + layout.forwardedHeight + layout.replyHeight + layout.pinnedHeight + layout.thumbnailHeight
        + layout.fileCardHeight + layout.systemHeight + layout.pollCardHeight;
    return QRect(x + kBubblePaddingX, y, layout.bubbleSize.width() - 2 * kBubblePaddingX, layout.textHeight);
}

QString BubbleDelegate::project_link_at(const QStyleOptionViewItem& option,
    const QModelIndex& index, QPoint point) const {
    if (selection_progress_ > 0) {
        return {};
    }
    const auto body = text_body_rect(option, index);
    if (!body.contains(point)) {
        return {};
    }
    const auto text = strip_message_markers(index.data(BubbleMessageModel::TextRole).toString(),
        index.data(BubbleMessageModel::SampleMetadataRole).toBool());
    const auto formatting = index.data(BubbleMessageModel::TextFormattingRole).value<backend::TextFormatting>();
    const auto links = project_message_links(text, formatting);
    if (links.empty()) {
        return {};
    }
    QTextDocument document;
    prepare_formatted_body(document, text, formatting, base_font(13), body.width(), Qt::gray, false);
    const int offset = document.documentLayout()->hitTest(point - body.topLeft(), Qt::ExactHit);
    if (!revealed_spoilers_.contains(index.data(BubbleMessageModel::MessageIdRole).toString())
        && std::any_of(formatting.spans.begin(), formatting.spans.end(), [offset](const auto& span) {
            return span.is_spoiler() && offset >= span.offset && offset - span.offset < span.length;
        })) {
        return {};
    }
    for (const auto& link : links) {
        if (offset >= link.offset && offset - link.offset < link.length) {
            return link.url;
        }
    }
    return {};
}

QString BubbleDelegate::story_album_link_at(const QStyleOptionViewItem& option,
    const QModelIndex& index, QPoint point) const {
    const auto url = project_link_at(option, index, point);
    return backend::story_album_id_from_public_link(url.toStdString()).empty() ? QString() : url;
}

bool BubbleDelegate::revealSpoiler(const QStyleOptionViewItem& original,const QModelIndex& index,QPoint point) {
    const auto value=index.data(BubbleMessageModel::TextFormattingRole);
    if (!value.isValid()) return false;
    const auto id=index.data(BubbleMessageModel::MessageIdRole).toString();
    if (revealed_spoilers_.contains(id)) return false;
    const auto formatting=value.value<backend::TextFormatting>();
    if (!formatting.has_spoilers()) return false;
    const auto body = text_body_rect(original, index);
    if (!body.contains(point)) return false;
    QTextDocument document;
    prepare_formatted_body(document,index.data(BubbleMessageModel::TextRole).toString(),formatting,base_font(13),body.width(),Qt::gray,false);
    const int offset=document.documentLayout()->hitTest(point-body.topLeft(),Qt::ExactHit);
    const bool covered=std::any_of(formatting.spans.begin(),formatting.spans.end(),[offset](const auto& span) {
        return offset>=span.offset && offset-span.offset<span.length && span.is_spoiler();
    });
    if (covered) revealed_spoilers_.insert(id);
    return covered;
}

QRect BubbleDelegate::actionButtonRect(const QStyleOptionViewItem& original_option,
                                       const QModelIndex& index) const {
    auto option=original_option;
    option.rect.setTop(option.rect.top()+topPadding(original_option,index));
    if (!index.isValid() || index.data(BubbleMessageModel::UnreadBarRole).toBool()
        || index.data(BubbleMessageModel::DateChipRole).toBool() || index.data(BubbleMessageModel::DeletedRole).toBool()) return {};
    const bool outgoing = index.data(BubbleMessageModel::OutgoingRole).toBool();
    const auto layout = measure(index, option.rect.width());
    if(layout.systemHeight>0) return {};
    const QSize bubbleSize = layout.bubbleSize;
    QRect bubbleRect;
    if (outgoing) {
        bubbleRect = QRect(option.rect.right() - kSideMargin - bubbleSize.width(),
                           option.rect.top() + message_top_padding(index),
                           bubbleSize.width(), bubbleSize.height());
    } else {
        const QRect avatarRect(option.rect.left() + kSideMargin,
                               option.rect.top() + message_top_padding(index),
                               kAvatarSize, kAvatarSize);
        bubbleRect = QRect(index.data(BubbleMessageModel::AvatarSeedRole).toString().isEmpty()
                               ? option.rect.left() + kSideMargin : avatarRect.right() + kAvatarBubbleGap,
                           option.rect.top() + message_top_padding(index),
                           bubbleSize.width(), bubbleSize.height());
    }

    const int actionSize = 28;
    const int actionGap = 8;
    // A transient/reflowed item can be smaller than its hover action. Hide it
    // until it fits; reversed std::clamp bounds assert in the debug runtime.
    const QRect bounds=option.rect.adjusted(4,4,-4,-4);
    if(bounds.width()<actionSize || bounds.height()<actionSize) return {};
    int actionX = outgoing
        ? bubbleRect.left() - actionGap - actionSize
        : bubbleRect.right() + actionGap;
    actionX = std::clamp(actionX,
                         bounds.left(),
                         bounds.right() - actionSize + 1);
    const int actionY = std::clamp(bubbleRect.center().y() - actionSize / 2,
                                   bounds.top(),
                                   bounds.bottom() - actionSize + 1);
    return QRect(actionX, actionY, actionSize, actionSize);
}

int BubbleDelegate::maxBubbleContentWidth(int viewportWidth) const {
    int w = viewportWidth - 2 * kSideMargin - 2 * kBubblePaddingX;
    return std::clamp(w, kMinBubbleWidth, kMaxBubbleWidth);
}

QRect BubbleDelegate::call_card_rect(const QStyleOptionViewItem& original, const QModelIndex& index) const {
    if (!index.isValid() || !index.data(BubbleMessageModel::CallMessageRole).toBool()) {
        return {};
    }
    const auto size = measure(index, original.rect.width()).bubbleSize;
    const auto top = original.rect.top() + topPadding(original, index) + message_top_padding(index);
    const bool outgoing = index.data(BubbleMessageModel::OutgoingRole).toBool();
    const int avatar_space = index.data(BubbleMessageModel::AvatarSeedRole).toString().isEmpty()
        ? 0 : kAvatarSize + kAvatarBubbleGap;
    return QRect(outgoing ? original.rect.right() - kSideMargin - size.width()
                          : original.rect.left() + kSideMargin + avatar_space,
                 top, size.width(), size.height());
}

QString BubbleDelegate::tickGlyph(const QString& tick) const {
    if (tick == QLatin1String("pending")) return QString::fromUtf8("\xe2\x8c\x9b");        // ⌛
    if (tick == QLatin1String("failed"))  return QString::fromUtf8("\xe2\x9c\x95");        // ✕
    if (tick == QLatin1String("read"))    return QString::fromUtf8("\xe2\x9c\x93\xe2\x9c\x93"); // ✓✓
    if (tick == QLatin1String("sent"))    return QString::fromUtf8("\xe2\x9c\x93");        // ✓
    return QString();
}

QString BubbleDelegate::formatTime(qint64 ms) const {
    if (ms <= 0) return QString();
    return QDateTime::fromMSecsSinceEpoch(ms).toString(QStringLiteral("h:mm AP"));
}

BubbleDelegate::LayoutMetrics BubbleDelegate::measure(const QModelIndex& index,
                                                      int viewportWidth) const {
    LayoutMetrics m;
    if (index.data(BubbleMessageModel::CallMessageRole).toBool()) {
        const auto title = index.data(BubbleMessageModel::TextRole).toString();
        const auto status = native_call_message_status(index.data(BubbleMessageModel::CreatedAtMsRole).toLongLong(),
                                                      index.data(BubbleMessageModel::CallDurationRole).toLongLong());
        const int text_width = std::max(QFontMetrics(base_font(13, true)).horizontalAdvance(title),
                                       16 + 4 + QFontMetrics(base_font(13)).horizontalAdvance(status));
        const int width = std::max(240, 16 + text_width + 8 + 36 + 12);
        const int avatar_space = index.data(BubbleMessageModel::AvatarSeedRole).toString().isEmpty()
            ? 0 : kAvatarSize + kAvatarBubbleGap;
        m.bubbleSize = QSize(std::min(width, std::max(1, viewportWidth - 2 * kSideMargin - avatar_space)), 56);
        m.footerHeight = 0;
        return m;
    }
    const bool sticker=index.data(BubbleMessageModel::StickerDocumentRole).toBool();
    if(sticker)m.footerHeight=24;
    const bool photo=native_media(index);
    const bool gif=native_gif(index), videoNote=native_video_note(index);
    const int mediaMaximum=videoNote ? 240 : gif ? 320 : 430;
    const int avatarSpace=index.data(BubbleMessageModel::AvatarSeedRole).toString().isEmpty() ? 0 : kAvatarSize+kAvatarBubbleGap;
    int contentMax = photo ? maxBubbleContentWidth(viewportWidth-avatarSpace)
        : std::max(kMinBubbleWidth,maxBubbleContentWidth(viewportWidth)-avatarSpace);

    const bool outgoing = index.data(BubbleMessageModel::OutgoingRole).toBool();
    const QString text = index.data(BubbleMessageModel::TextRole).toString();
    const QString sender = index.data(BubbleMessageModel::SenderRole).toString();
    const QString replyTo = index.data(BubbleMessageModel::ReplyToRole).toString();
    const QString replyToText = index.data(BubbleMessageModel::ReplyToTextRole).toString();
    const QString forwarded = index.data(BubbleMessageModel::ForwardedFromRole).toString();
    const QString reactions = index.data(BubbleMessageModel::ReactionsRole).toString();
    const QString filename = index.data(BubbleMessageModel::FilenameRole).toString();
    const QString mimeType = index.data(BubbleMessageModel::AttachmentMimeRole).toString();
    const bool deleted = index.data(BubbleMessageModel::DeletedRole).toBool();
    const bool systemMessage = native_service_message(index);
    const bool dateChipMessage = index.data(BubbleMessageModel::DateChipRole).toBool();
    const auto poll_body = index.data(BubbleMessageModel::PollBodyRole).toMap();
    const bool pollMessage = sample_poll_message(index) || !poll_body.isEmpty();
    if(systemMessage || dateChipMessage) { m.bubbleSize=service_pill_size(index.data(BubbleMessageModel::PinServiceRole).toBool() ? text : strip_message_markers(text,true),viewportWidth); m.systemHeight=m.bubbleSize.height(); return m; }
    // Section heights are shared with paint().
    if (!outgoing && !sender.isEmpty()) m.senderHeight = 18;

    if (!replyTo.isEmpty())             m.replyHeight = 2*QFontMetrics(base_font(13)).height()+8;
    else if (!index.data(BubbleMessageModel::StoryReplyToRole).toString().isEmpty())
        m.replyHeight = QFontMetrics(base_font(13)).height() + 8;
    // Pin status occupies the native bottom-info slot, not a body header.
    if (systemMessage || dateChipMessage) m.systemHeight = 30;

    // Photo::countCurrentSize: full-width media uses maxMediaSize (GIF320 / photo-video430);
    // captions/names/quotes retain the surrounding message bubble.
    const QPixmap thumb = index.data(BubbleMessageModel::ThumbnailRole).value<QPixmap>();
    const QSize knownSize=index.data(BubbleMessageModel::MediaDimensionsRole).toSize();
    const QSize mediaSize=videoNote ? QSize(240,240) : knownSize.isEmpty()
        ? (thumb.isNull()?QSize(1,1):thumb.size()) : knownSize;
    if(sticker){
        auto size=mediaSize;const int available=std::max(1,std::min(224,contentMax));
        if(size.width()>available||size.height()>available)size.scale(available,available,Qt::KeepAspectRatio);
        m.thumbnailWidth=std::max(1,size.width());m.thumbnailHeight=std::max(1,size.height());
    }
    if (standalone_media(index)) {
        // Native maxMediaSize (GIF320 / photo-video430) / minPhotoSize100; downscale original media
        // before fitting the available column. Do not enlarge a normal small photo.
        const int available=std::min(mediaMaximum,contentMax+2*kBubblePaddingX);
        QSize desired=mediaSize;
        if(desired.width()>mediaMaximum || desired.height()>mediaMaximum) desired.scale(mediaMaximum,mediaMaximum,Qt::KeepAspectRatio);
        if(desired.width()>available || desired.height()>available) desired.scale(available,available,Qt::KeepAspectRatio);
        const auto stamp=message_bottom_info(index, formatTime(index.data(BubbleMessageModel::CreatedAtMsRole).toLongLong()), index.data(BubbleMessageModel::EditedRole).toBool());
        const int minimum=std::min(available,std::max(100,footer_info_width(index,stamp,outgoing)+8));
        m.thumbnailWidth=std::max(minimum,desired.width()); m.thumbnailHeight=std::max(std::min(100,available),desired.height()); m.footerHeight=0;
        m.reactionsHeight=native_reaction_size(reactions,m.thumbnailWidth).height();
        if (const auto sizes = photo_group_sizes(index); sizes.size() >= 2) {
            const auto group = native_photo_group_layout(sizes, available);
            m.thumbnailWidth = group.size.width();
            m.thumbnailHeight = group.size.height();
        }
        m.bubbleSize=QSize(m.thumbnailWidth,m.thumbnailHeight+m.reactionsHeight); return m;
    }
    if(photo) {
        const int available=std::min(mediaMaximum,contentMax+2*kBubblePaddingX);
        auto desired=mediaSize; if(desired.width()>mediaMaximum || desired.height()>mediaMaximum) desired.scale(mediaMaximum,mediaMaximum,Qt::KeepAspectRatio);
        const auto caption=strip_message_markers(text,index.data(BubbleMessageModel::SampleMetadataRole).toBool());
        const QFontMetrics fm(base_font(13));
        const int captionWidth=caption.isEmpty() ? 0 : fm.boundingRect(QRect(0,0,contentMax,1),Qt::TextWordWrap,caption).width()+2*kBubblePaddingX;
        const int optimalWidth=std::min(mediaMaximum,std::max({200,desired.width(),desired.height(),captionWidth}));
        int optimalHeight=std::max(100,desired.height());
        if(native_video(index)||gif) optimalHeight=std::max(optimalHeight,std::min(optimalWidth*mediaSize.height()/mediaSize.width(),optimalHeight*4/3));
        else if(photo_resize_may_expand({optimalWidth,optimalHeight},thumb.size())) optimalHeight=std::max(optimalHeight,optimalWidth*thumb.height()/thumb.width());
        if(desired.width()>available || desired.height()>available) desired.scale(available,available,Qt::KeepAspectRatio);
        m.thumbnailWidth=std::min(available,std::max({200,desired.width(),captionWidth}));
        m.thumbnailHeight=std::max(100,desired.height());
        if(native_video(index)||gif) m.thumbnailHeight=std::max(m.thumbnailHeight,std::min(m.thumbnailWidth*mediaSize.height()/mediaSize.width(),m.thumbnailHeight*4/3));
        else if(photo_resize_may_expand({m.thumbnailWidth,m.thumbnailHeight},thumb.size())) m.thumbnailHeight=std::max(m.thumbnailHeight,m.thumbnailWidth*thumb.height()/thumb.width());
        if(m.thumbnailWidth>=optimalWidth) m.thumbnailHeight=std::min(m.thumbnailHeight,optimalHeight);
        if(videoNote) m.thumbnailHeight=m.thumbnailWidth;
        if (const auto sizes = photo_group_sizes(index); sizes.size() >= 2) {
            const auto group = native_photo_group_layout(sizes, available);
            m.thumbnailWidth = group.size.width();
            m.thumbnailHeight = group.size.height();
        }
        contentMax=std::max(1,m.thumbnailWidth-2*kBubblePaddingX);
    } else if (!thumb.isNull()&&!sticker) {
        const int maxW = std::min(240, contentMax);
        const int maxH = 240;
        const QSize scaled = thumb.size().scaled(QSize(maxW, maxH),
                                                  Qt::KeepAspectRatio);
        m.thumbnailWidth  = scaled.width();
        m.thumbnailHeight = scaled.height() + 6;  // 6px gap below image
    }
    if (!sticker && !gif
        && (!filename.isEmpty() || !index.data(BubbleMessageModel::AttachmentIdRole).toString().isEmpty())
        && !mimeType.startsWith(QStringLiteral("image/")) && !native_video(index)) {
        m.fileCardHeight = 44;
    }
    if (!poll_body.isEmpty()) {
        m.pollCardWidth = std::min(contentMax, std::max(250, m.thumbnailWidth));
        m.pollCardHeight = poll_card_height(poll_body, poll_card_layout(poll_body, m.pollCardWidth));
    } else if (pollMessage) {
        m.pollCardWidth = 250;
        m.pollCardHeight = 76;
    }

    if(!forwarded.isEmpty()) {
        const QFontMetrics service(base_font(13,true));
        m.forwardedHeight=native_text_lines(QStringLiteral("Forwarded from %1").arg(forwarded),base_font(13,true),contentMax,2).size()*service.height();
    }
    QString shownText = deleted ? QStringLiteral("<deleted>") : strip_message_markers(text,index.data(BubbleMessageModel::SampleMetadataRole).toBool());
    if (sticker || videoNote || systemMessage || dateChipMessage || pollMessage) {
        shownText.clear();
    }
    QFontMetrics fm(base_font(13));
    QRect textRect = fm.boundingRect(QRect(0, 0, contentMax, 1),
                                     Qt::TextWordWrap, shownText);
    const auto formatting=index.data(BubbleMessageModel::TextFormattingRole);
    const bool album_link = !project_message_links(shownText, formatting.value<backend::TextFormatting>()).empty();
    if((formatting.isValid() || album_link) && !shownText.isEmpty()) {
        QTextDocument document;
        prepare_formatted_body(document,shownText,formatting.value<backend::TextFormatting>(),base_font(13),contentMax,Qt::gray,false);
        textRect=QRect(0,0,contentMax,static_cast<int>(std::ceil(document.size().height())));
    }
    m.textHeight = shownText.isEmpty() ? 0 : std::max(textRect.height(), fm.lineSpacing());
    if(!sticker&&m.thumbnailHeight>0 && m.textHeight==0 && poll_body.isEmpty()) { m.footerHeight=0; if(!photo) m.thumbnailHeight-=6; }
    else if(photo && (m.textHeight>0 || !poll_body.isEmpty())) m.thumbnailHeight+=5; // mediaCaptionSkip

    int textWidth = std::min(contentMax, std::max(kMinBubbleWidth, textRect.width()));
    const auto contact = index.data(BubbleMessageModel::ContactBodyRole).toMap();
    if (!contact.isEmpty()) {
        textWidth = std::min(contentMax, contact_card_width(contact));
        m.textHeight = kContactHeight;
    }
    if(m.fileCardHeight>0) { if(m.textHeight==0 && reactions.isEmpty()) m.footerHeight=0; else m.fileCardHeight=50; }
    if(native_document(index)) {
        const int topMinus=m.senderHeight+m.forwardedHeight+m.replyHeight>0?6:0;
        // Document caption starts after its own 8+44+8 file area.
        if(m.textHeight>0)m.fileCardHeight=52;
        m.fileCardHeight-=topMinus;
    }

    const auto link=link_previews_.value(index.data(BubbleMessageModel::MessageIdRole).toString());
    if(!deleted && (!link.siteName.isEmpty() || !link.title.isEmpty() || !link.description.isEmpty())) {
        // historyPagePreview padding (10,5,7,7); five total text lines.
        m.linkPreviewHeight=kLinkPreviewSkip+link_preview_layout(link,contentMax).height();
        textWidth=contentMax;
    }

    m.reactionsHeight=native_reaction_size(reactions,photo && m.textHeight==0 && m.pollCardHeight==0 ? m.thumbnailWidth : contentMax).height();

    const auto stamp=message_bottom_info(index, formatTime(index.data(BubbleMessageModel::CreatedAtMsRole).toLongLong()), index.data(BubbleMessageModel::EditedRole).toBool());
    const int footer_width=footer_info_width(index,stamp,outgoing);
    if(m.textHeight>0 && m.textHeight<=fm.lineSpacing() && (m.thumbnailHeight==0 || photo) && m.fileCardHeight==0 && m.pollCardHeight==0 && m.linkPreviewHeight==0 && m.reactionsHeight==0 && m.systemHeight==0) {
        if(textWidth+footer_width+8<=contentMax) { textWidth+=footer_width+8; m.footerHeight=0; }
    }
    int contentHeight = m.senderHeight + m.forwardedHeight + m.replyHeight
                        + m.pinnedHeight + m.thumbnailHeight
                        + m.fileCardHeight + m.pollCardHeight + m.systemHeight
                        + m.textHeight + m.linkPreviewHeight + m.reactionsHeight
                        + m.footerHeight;
    int fileWidth=246;
    if(native_document(index)) {
        // Document::countOptimalSize: 12+44+11 name offset, right10;
        // native268 minimum and430 maximum, including status/skip-block.
        const int nameWidth=QFontMetrics(base_font(13,true)).horizontalAdvance(native_document_name(index));
        const int statusWidth=native_document_status_width(index.data(BubbleMessageModel::SizeBytesRole).toLongLong());
        fileWidth=std::min(430,std::max({268,67+nameWidth+10,67+statusWidth+footer_width+10+11}))-2*kBubblePaddingX;
    }
    int contentWidth = std::max({textWidth, footer_width, m.thumbnailWidth,native_reaction_size(reactions,contentMax).width(),
                                 m.fileCardHeight > 0 ? fileWidth : 0,
                                 m.pollCardWidth,
                                 m.systemHeight > 0 ? 230 : 0});
    // Reply quote needs at least ~60% of max width to look right.
    if (!replyTo.isEmpty()) {
        contentWidth = std::max(contentWidth,
                                static_cast<int>(contentMax * 0.6));
    }
    if (!forwarded.isEmpty() || (!outgoing && !sender.isEmpty())) {
        contentWidth = std::max(contentWidth, forwarded.isEmpty() ? fm.horizontalAdvance(sender)+16 : QFontMetrics(base_font(13,true)).horizontalAdvance(QStringLiteral("Forwarded from %1").arg(forwarded)));
    }
    contentWidth = std::min(contentWidth, contentMax);

    if (!forwarded.isEmpty()) {
        // Paint wraps at the final bubble width, which can be narrower than contentMax.
        const int forwarded_height = native_text_lines(
            QStringLiteral("Forwarded from %1").arg(forwarded),
            base_font(13, true), contentWidth, 2).size() * QFontMetrics(base_font(13, true)).height();
        contentHeight += forwarded_height - m.forwardedHeight;
        m.forwardedHeight = forwarded_height;
    }

    if(native_document(index)&&m.textHeight>0&&reactions.isEmpty() && !album_link) {
        // Element::skipBlockWidth/Height: dateSpace12 - delta.x2,
        // dateFont.height - delta.y5. Keep a fitting caption date inline.
        auto captionText=shownText;captionText.replace(QLatin1Char('\n'),QChar::LineSeparator);
        QTextLayout caption(captionText,base_font(13));QTextOption option;
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);caption.setTextOption(option);
        caption.beginLayout();qreal height=0.,lastWidth=0.;
        for(;;){auto line=caption.createLine();if(!line.isValid())break;line.setLineWidth(std::max(1,contentWidth));height+=line.height();lastWidth=line.naturalTextWidth();}
        caption.endLayout();
        const int textHeight=qCeil(height);
        m.footerHeight=lastWidth+footer_width+10<=contentWidth?0:std::max(0,fm.height()-5);
        contentHeight+=textHeight-m.textHeight;
        m.textHeight=textHeight;
        // contentHeight still contains the preceding common footer allocation.
        contentHeight+=m.footerHeight-14;
    }
    const int topInset=photo && m.senderHeight+m.forwardedHeight+m.replyHeight==0 ? 0 : kBubblePaddingY;
    const int bottomInset=photo && m.textHeight==0 && m.pollCardHeight==0 ? 0 : kBubblePaddingY;
    m.bubbleSize = QSize(contentWidth + 2 * kBubblePaddingX,contentHeight+topInset+bottomInset);
    return m;
}

int BubbleDelegate::topPadding(const QStyleOptionViewItem& option, const QModelIndex& index) const {
    const int padding = settings_preview_padding(option);
    if (index.row() != 0) {
        return padding;
    }
    const auto* view = qobject_cast<const QAbstractItemView*>(option.widget);
    if (!view || !index.model()) {
        return padding;
    }
    const int bottom_space = std::clamp(view->property("nativeWallpaperBottomSpace").toInt(), 0, 80);
    const int available_height = std::max(0, view->viewport()->height() - bottom_space);
    int total = 0;
    for (int row = 0; row < index.model()->rowCount(); ++row) {
        // Rows below a filled viewport cannot add top-alignment space.
        if (total >= available_height) {
            break;
        }
        const auto item = index.model()->index(row, 0);
        total += timeline_row_height(item, measure(item, view->viewport()->width()).bubbleSize.height())
            + 2 * padding;
    }
    return padding + std::max(0, available_height - total);
}

QSize BubbleDelegate::sizeHint(const QStyleOptionViewItem& option,
                               const QModelIndex& index) const {
    const auto* view = qobject_cast<const QAbstractItemView*>(option.widget);
    const int width = view != nullptr ? view->viewport()->width()
        : option.rect.width() > 0 ? option.rect.width()
        : (option.widget ? option.widget->width() : 600);
    if(index.data(BubbleMessageModel::UnreadBarRole).toBool()) return QSize(width,40+topPadding(option,index));
    const auto m = measure(index, width);
    const int rowHeight = timeline_row_height(index,m.bubbleSize.height()) + topPadding(option,index) + settings_preview_padding(option);
    return QSize(width, rowHeight);
}

void BubbleDelegate::paint_selection_marker(QPainter& painter, const QRect& row, const QRect& bubble,
                                            const QModelIndex& index) const {
    const auto id = index.data(BubbleMessageModel::MessageIdRole).toString();
    if (selection_progress_ <= 0. || id.isEmpty() || index.data(BubbleMessageModel::DeletedRole).toBool()
        || native_service_message(index) || index.data(BubbleMessageModel::PendingRole).toBool()
        || index.data(BubbleMessageModel::FailedRole).toBool()) {
        return;
    }
    painter.save();
    painter.setOpacity(selection_progress_);
    const QRectF circle(row.right() + 1 - 30, bubble.bottom() + 1 - 20 - 5, 20, 20);
    painter.setPen(QPen(selection_palette_.border, 2));
    painter.setBrush(native_service_background());
    painter.drawEllipse(circle);
    const qreal level = selected_levels_.value(id, selected_ids_.contains(id) ? 1. : 0.);
    if (level > 0.) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(selection_palette_.active);
        const qreal radius = 10 * (.3 + .7 * std::min(1., level / .75));
        painter.drawEllipse(circle.center(), radius, radius);
        painter.setOpacity(selection_progress_ * level);
        desktop_assets::native_icon("checkbox_check", 14, selection_palette_.check).paint(
            &painter, QRect(qRound(circle.left()) + 3, qRound(circle.top()) + 5, 14, 14));
    }
    painter.restore();
}

void BubbleDelegate::paint(QPainter* painter,
                           const QStyleOptionViewItem& original_option,
                           const QModelIndex& index) const {
    auto option=original_option;
    option.rect.setTop(option.rect.top()+topPadding(original_option,index));
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setRenderHint(QPainter::TextAntialiasing, true);

    if(index.data(BubbleMessageModel::UnreadBarRole).toBool()) {
        const int scheme=static_cast<int>(design::active_theme_variant());
        const char* backgrounds[]={"#fcfbfa","#fcfbfa","#182433","#33393f"};
        const char* foregrounds[]={"#538bb4","#538bb4","#ffffff","#3cd3bf"};
        const auto area=option.rect; const int y=area.top()+9;
        painter->fillRect(QRect(area.left(),y,area.width(),30),QColor(backgrounds[scheme]));
        painter->fillRect(QRect(area.left(),area.top()+39,area.width(),1),scheme==2 ? QColor(3,8,13,0) : QColor(0,0,0,24));
        painter->setFont(base_font(13,true)); painter->setPen(design::colorize_theme_color(QColor(foregrounds[scheme]),design::active_theme_variant()));
        painter->drawText(QRect(area.left(),y,area.width(),30),Qt::AlignCenter,QStringLiteral("Unread messages"));
        painter->restore(); return;
    }
    const bool outgoing  = index.data(BubbleMessageModel::OutgoingRole).toBool();
    const QString text   = index.data(BubbleMessageModel::TextRole).toString();
    const QString sender = index.data(BubbleMessageModel::SenderRole).toString();
    const QString tick   = index.data(BubbleMessageModel::TickRole).toString();
    const bool failed    = index.data(BubbleMessageModel::FailedRole).toBool();
    const bool deleted   = index.data(BubbleMessageModel::DeletedRole).toBool();
    const bool edited    = index.data(BubbleMessageModel::EditedRole).toBool();
    const QString replyTo     = index.data(BubbleMessageModel::ReplyToRole).toString();
    const QString replyToText = index.data(BubbleMessageModel::ReplyToTextRole).toString();
    const QString forwarded   = index.data(BubbleMessageModel::ForwardedFromRole).toString();
    const QString reactions   = index.data(BubbleMessageModel::ReactionsRole).toString();
    const QString filename    = index.data(BubbleMessageModel::FilenameRole).toString();
    const QString mimeType    = index.data(BubbleMessageModel::AttachmentMimeRole).toString();
    const qint64 sizeBytes    = index.data(BubbleMessageModel::SizeBytesRole).toLongLong();
    const bool pinned    = index.data(BubbleMessageModel::PinnedRole).toBool();
    const qint64 createdMs = index.data(BubbleMessageModel::CreatedAtMsRole).toLongLong();
    const int bottomViews = index.data(BubbleMessageModel::BottomViewsRole).toInt();
    const int bottomReplies = index.data(BubbleMessageModel::BottomRepliesRole).toInt();
    const QString avatarSeed = index.data(BubbleMessageModel::AvatarSeedRole).toString();
    const bool focused = index.data(BubbleMessageModel::FocusedRole).toBool();
    const bool match = index.data(BubbleMessageModel::MatchRole).toBool();
    const bool systemMessage = native_service_message(index);
    const bool dateChipMessage = index.data(BubbleMessageModel::DateChipRole).toBool();
    const auto poll_body = index.data(BubbleMessageModel::PollBodyRole).toMap();
    const bool pollMessage = sample_poll_message(index) || !poll_body.isEmpty();
    const bool hovered = index.row() == hovered_row_;
    const bool pressed = index.row() == pressed_row_;

    const auto layout = measure(index, option.rect.width());
    const QSize bubbleSize = layout.bubbleSize;

    if (systemMessage || dateChipMessage) {
        const QString serviceText = index.data(BubbleMessageModel::PinServiceRole).toBool() ? text : strip_message_markers(text,true);
        QFont serviceFont = base_font(13,true);
        painter->setFont(serviceFont);
        const int chipW=layout.bubbleSize.width();
        QRect chip(option.rect.left()+(option.rect.width()-chipW)/2,
                   option.rect.top()+10,chipW,layout.systemHeight);
        const QColor serviceBg=native_service_background();
        painter->setPen(Qt::NoPen);
        painter->setBrush(serviceBg);
        painter->drawRoundedRect(chip, 12, 12);
        painter->setPen(Qt::white);
        if (index.data(BubbleMessageModel::PinServiceRole).toBool()) {
            QTextDocument document;
            document.setDocumentMargin(0);
            document.setDefaultFont(serviceFont);
            document.setDefaultStyleSheet("a { color:white; text-decoration:none; }");
            document.setHtml("<div align=\"center\" style=\"color:white;\">"
                + index.data(BubbleMessageModel::PinServiceHtmlRole).toString() + "</div>");
            const auto body = chip.adjusted(12, 3, -12, -4);
            document.setTextWidth(body.width());
            painter->translate(body.topLeft());
            document.drawContents(painter, QRectF(0, 0, body.width(), body.height()));
        } else {
            painter->drawText(chip.adjusted(12,3,-12,-4),Qt::AlignCenter|Qt::TextWordWrap,serviceText);
        }
        painter->restore();
        return;
    }

    QRect avatarRect;
    QRect bubbleRect;
    if (outgoing) {
        bubbleRect = QRect(option.rect.right() - kSideMargin - bubbleSize.width(),
                           option.rect.top() + message_top_padding(index),
                           bubbleSize.width(), bubbleSize.height());
    } else {
        avatarRect = QRect(option.rect.left() + kSideMargin,
                           option.rect.top() + message_top_padding(index),
                           kAvatarSize, kAvatarSize);
        bubbleRect = QRect(index.data(BubbleMessageModel::AvatarSeedRole).toString().isEmpty()
                               ? option.rect.left() + kSideMargin : avatarRect.right() + kAvatarBubbleGap,
                           option.rect.top() + message_top_padding(index),
                           bubbleSize.width(), bubbleSize.height());
    }

    // Message::needInfoDisplay keeps reactions outside a photo that ends
    // the bubble, including photos with a name/forward/reply header.
    const bool photoReactionsOutside=native_media(index) && layout.textHeight==0 && layout.pollCardHeight==0 && layout.reactionsHeight>0;
    const auto bubbleBody=photoReactionsOutside ? bubbleRect.adjusted(0,0,0,-layout.reactionsHeight) : bubbleRect;
    const auto id=index.data(BubbleMessageModel::MessageIdRole).toString();
    const bool selected=selected_ids_.contains(id);
    const qreal translation=selection_progress_*std::clamp(qreal(option.rect.right()+1-bubbleRect.right()-1-11-30),-30.,0.);
    painter->translate(translation,0);

    // ---- avatar (peer side only) ----
    if (!outgoing && !avatarSeed.isEmpty() && index.data(BubbleMessageModel::AvatarVisibleRole).toBool()) {
        avatarRect.moveTop(bubbleBody.bottom()+1-kAvatarSize);
        painter->setPen(Qt::NoPen);
        painter->setBrush(design::native_avatar_gradient(avatarSeed,avatarRect));
        painter->drawEllipse(avatarRect);
        painter->setPen(Qt::white);
        painter->setFont(base_font(13, true));
        painter->drawText(avatarRect, Qt::AlignCenter, initials_for(index.data(BubbleMessageModel::AvatarNameRole).toString()));
    }

    // Native message grouping changes only the sender-side corner; hover
    // does not add a halo and delivery state does not recolor the bubble.
    const bool attached_previous=index.data(BubbleMessageModel::AttachedPreviousRole).toBool();
    const bool attached_next=index.data(BubbleMessageModel::AttachedNextRole).toBool();
    const bool tail=index.data(BubbleMessageModel::TailRole).toBool();
    const bool standalonePhoto=standalone_media(index);
    if(!standalonePhoto&&!index.data(BubbleMessageModel::StickerDocumentRole).toBool()) {
        QBrush background;
        if(selected)background=outgoing?selection_palette_.outgoing:selection_palette_.incoming;
        else if(outgoing){QLinearGradient gradient(bubbleBody.topLeft(),bubbleBody.bottomLeft());gradient.setColorAt(0,QColor(palette_.own_bubble_top));gradient.setColorAt(1,QColor(palette_.own_bubble));background=gradient;}
        else background=QColor(palette_.peer_bubble);
        paintNativeMessageBubble(*painter,bubbleBody,outgoing,attached_previous,attached_next,tail,background);
    }

    // Match / focused outline.
    if (focused) {
        painter->setPen(QPen(QColor(palette_.primary), 2));
        painter->setBrush(Qt::NoBrush);
        painter->drawRoundedRect(bubbleBody, kBubbleRadius, kBubbleRadius);
    } else if (match) {
        painter->setPen(QPen(QColor("#f6c344"), 2));
        painter->setBrush(Qt::NoBrush);
        painter->drawRoundedRect(bubbleBody, kBubbleRadius, kBubbleRadius);
    }

    if (hovered) {
        QRect actionRect = actionButtonRect(original_option, index);
        if (option.rect.intersects(actionRect)) {
            QColor actionBg(palette_.peer_bubble);
            actionBg.setAlpha(pressed ? 235 : 210);
            painter->setPen(Qt::NoPen);
            painter->setBrush(actionBg);
            painter->drawEllipse(actionRect);
            QPen arrowPen(QColor(palette_.text_muted), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
            painter->setPen(arrowPen);
            painter->setBrush(Qt::NoBrush);
            QPainterPath arrow;
            const QPoint c = actionRect.center();
            if (outgoing) {
                arrow.moveTo(c.x() + 6, c.y() - 7);
                arrow.lineTo(c.x() - 4, c.y() - 7);
                arrow.cubicTo(c.x() - 10, c.y() - 7, c.x() - 10, c.y() + 3, c.x() - 3, c.y() + 5);
                arrow.moveTo(c.x() - 4, c.y() - 7);
                arrow.lineTo(c.x() + 1, c.y() - 12);
                arrow.moveTo(c.x() - 4, c.y() - 7);
                arrow.lineTo(c.x() + 1, c.y() - 2);
            } else {
                arrow.moveTo(c.x() - 6, c.y() - 7);
                arrow.lineTo(c.x() + 4, c.y() - 7);
                arrow.cubicTo(c.x() + 10, c.y() - 7, c.x() + 10, c.y() + 3, c.x() + 3, c.y() + 5);
                arrow.moveTo(c.x() + 4, c.y() - 7);
                arrow.lineTo(c.x() - 1, c.y() - 12);
                arrow.moveTo(c.x() + 4, c.y() - 7);
                arrow.lineTo(c.x() - 1, c.y() - 2);
            }
            painter->drawPath(arrow);
        }
    }

    if (index.data(BubbleMessageModel::CallMessageRole).toBool()) {
        const auto suffix = selected ? QStringLiteral("Selected") : QString();
        const auto title_key = QString(outgoing ? "historyFileNameOutFg" : "historyFileNameInFg") + suffix;
        const auto status_key = QString(outgoing ? "mediaOutFg" : "mediaInFg") + suffix;
        const auto icon_key = QString(outgoing ? "msgFileOutBg" : "msgFileInBg") + suffix;
        const auto fallback = QColor(outgoing ? palette_.own_bubble_text : palette_.peer_bubble_text);
        const auto status_ink = native_theme_color(status_key, QColor(palette_.text_muted));
        const bool video = index.data(BubbleMessageModel::CallKindRole).toString() == QStringLiteral("video");
        const auto outcome = index.data(BubbleMessageModel::CallOutcomeRole).toString();
        const bool missed = outcome != QStringLiteral("ended");
        const auto arrow_key = QString(missed ? "historyCallArrowMissedInFg"
                                             : outgoing ? "historyCallArrowOutFg" : "historyCallArrowInFg") + suffix;
        const auto title = index.data(BubbleMessageModel::TextRole).toString();
        const auto status = native_call_message_status(createdMs,
            index.data(BubbleMessageModel::CallDurationRole).toLongLong());
        const int available = std::max(0, bubbleRect.width() - 16 - 8 - 36 - 12);
        painter->setFont(base_font(13, true));
        painter->setPen(native_theme_color(title_key, fallback));
        const auto title_metrics = QFontMetrics(painter->font());
        painter->drawText(bubbleRect.left() + 16, bubbleRect.top() + 9 + title_metrics.ascent(),
                          title_metrics.elidedText(title, Qt::ElideRight, available));
        painter->setFont(base_font(13));
        painter->setPen(status_ink);
        const auto status_metrics = QFontMetrics(painter->font());
        painter->drawText(bubbleRect.left() + 16 + 16 + 4, bubbleRect.top() + 29 + status_metrics.ascent(),
                          status_metrics.elidedText(status, Qt::ElideRight, std::max(0, available - 20)));
        desktop_assets::native_icon(missed || !outgoing ? "call_arrow_in" : "call_arrow_out", 16,
                                    native_theme_color(arrow_key, missed ? QColor("#dd5b4a") : status_ink)).paint(painter,
            QRect(bubbleRect.left() + 16 - 1, bubbleRect.top() + 29 + 1, 16, 16));
        desktop_assets::native_icon(video ? "call_camera_active" : "call_answer", 36,
                                    native_theme_color(icon_key, status_ink)).paint(painter,
            QRect(bubbleRect.right() + 1 - 12 - 36, bubbleRect.top() + 10, 36, 36));
        painter->translate(-translation, 0);
        paint_selection_marker(*painter, option.rect, bubbleRect, index);
        painter->restore();
        return;
    }

    // ---- inner content ----
    const bool embeddedPhoto=native_media(index) && !standalonePhoto;
    const int contentTop=embeddedPhoto && layout.senderHeight+layout.forwardedHeight+layout.replyHeight==0 ? 0 : kBubblePaddingY;
    QRect content = standalonePhoto ? bubbleRect : bubbleRect.adjusted(kBubblePaddingX,contentTop,-kBubblePaddingX,-kBubblePaddingY);
    int y = content.top();

    using MessageColor=design::NativeMessageColor;
    const QColor primaryText(outgoing ? QColor(palette_.own_bubble_text) : QColor(palette_.peer_bubble_text));
    const QColor metaText=design::native_message_color(outgoing ? MessageColor::OutgoingDate : MessageColor::IncomingDate);
    const QColor accentText=design::native_message_color(outgoing ? MessageColor::OutgoingService : MessageColor::IncomingService);
    const QColor senderColor=preview_peer_color_.isValid() ? preview_peer_color_ : peer_colors_.value(index.data(BubbleMessageModel::ColorSeedRole).toString());
    const QColor replyColor=preview_peer_color_.isValid() ? preview_peer_color_ : peer_colors_.value(index.data(BubbleMessageModel::ReplyToColorSeedRole).toString());
    const QColor replyBar=replyColor.isValid() ? replyColor : design::native_message_color(outgoing ? MessageColor::OutgoingReply : MessageColor::IncomingReply);

    // Sender name (peer side, useful in groups; harmless in 1:1).
    if (layout.senderHeight > 0) {
        painter->setPen(senderColor.isValid() ? senderColor : design::native_peer_name_color(index.data(BubbleMessageModel::ColorSeedRole).toString()));
        painter->setFont(base_font(13, true));
        QRect r(content.left(), y, content.width(), layout.senderHeight);
        painter->drawText(r, Qt::AlignLeft | Qt::AlignTop, sender);
        y += layout.senderHeight;
    }

    // Forwarded header.
    if (layout.forwardedHeight > 0) {
        painter->setPen(accentText);
        painter->setFont(base_font(13,true));
        int lineY=y; const int lineHeight=QFontMetrics(base_font(13,true)).height();
        for(const auto& line:native_text_lines(QStringLiteral("Forwarded from %1").arg(forwarded),base_font(13,true),content.width(),2)) {
            painter->drawText(QRect(content.left(),lineY,content.width(),lineHeight),Qt::AlignLeft|Qt::AlignTop,line); lineY+=lineHeight;
        }
        y += layout.forwardedHeight;
    }

    // The quoted sender and preview resolve from loaded history, never raw IDs.
    if (layout.replyHeight > 0) {
        const int line=QFontMetrics(base_font(13)).height();
        QColor wash=replyColor.isValid() ? replyColor : accentText; wash.setAlpha(replyColor.isValid() ? 30 : 18);
        painter->fillRect(QRect(content.left(),y+2,content.width(),layout.replyHeight-4),wash);
        painter->fillRect(QRect(content.left(),y+2,3,layout.replyHeight-4),replyBar);
        painter->setPen(replyColor.isValid() ? replyColor : accentText); painter->setFont(base_font(13,true));
        const QRect title(content.left()+11,y+4,std::max(0,content.width()-17),line);
        const auto storyReply = !index.data(BubbleMessageModel::StoryReplyToRole).toString().isEmpty();
        const auto author = storyReply ? QStringLiteral("Story reply") : index.data(BubbleMessageModel::ReplyToSenderRole).toString();
        painter->drawText(title,Qt::AlignLeft|Qt::AlignTop,painter->fontMetrics().elidedText(author,Qt::ElideRight,title.width()));
        if (!storyReply || !replyTo.isEmpty()) {
            painter->setPen(primaryText); painter->setFont(base_font(13));
            const QRect preview(title.left(),y+4+line,title.width(),line);
            painter->drawText(preview,Qt::AlignLeft|Qt::AlignTop,painter->fontMetrics().elidedText(replyToText,Qt::ElideRight,preview.width()));
        }
        y += layout.replyHeight;
    }

    QRect imageInfoBounds;
    // Image information is painted once, with the common bottom-info state.
    if (layout.thumbnailHeight > 0) {
        const QPixmap thumb = index.data(BubbleMessageModel::ThumbnailRole).value<QPixmap>();
        const bool sticker=index.data(BubbleMessageModel::StickerDocumentRole).toBool();
        const bool video=native_video(index),gif=native_gif(index);
        if (!thumb.isNull() || video || gif || sticker || !photo_group_sizes(index).isEmpty()) {
            const bool photo=native_media(index);
            const QSize target(layout.thumbnailWidth,layout.thumbnailHeight-(layout.textHeight>0 ? (photo ? 5 : sticker ? 0 : 6) : 0));
            const int imageLeft=embeddedPhoto ? bubbleRect.left() : sticker&&outgoing?content.right()+1-target.width():content.left();
            const QRect media(imageLeft,y,target.width(),target.height());
            if(photo) {
                painter->save(); const auto rounded=standalonePhoto ? media : bubbleBody;
                if(native_video_note(index)) {
                    QPainterPath circle;
                    circle.addEllipse(media);
                    painter->setClipPath(circle);
                } else {
                    painter->setClipPath(native_bubble_path(QRectF(rounded),outgoing,attached_previous,attached_next,false));
                }
                painter->setClipRect(media,Qt::IntersectClip);
            }
            const auto group_members = index.data(BubbleMessageModel::PhotoGroupRole).toList();
            if (group_members.size() >= 2) {
                QVector<QImage> frames;
                QVector<bool> member_selection;
                for (const auto& value : group_members) {
                    const auto member = value.toMap();
                    frames.push_back(member.value("frame").value<QPixmap>().toImage());
                    member_selection.push_back(selected_ids_.contains(member.value("id").toString()));
                }
                paint_native_photo_group(*painter, photo_group_tiles(index, media), frames,
                    member_selection, selection_palette_.overlay);
                const auto tiles = photo_group_tiles(index, media);
                for (int position = 0; position < group_members.size() && position < tiles.size(); ++position) {
                    const auto member = group_members[position].toMap();
                    if (!member.value("video").toBool()) {
                        continue;
                    }
                    using Info = design::NativeImageInfoColor;
                    const auto foreground = design::native_image_info_color(Info::Foreground);
                    const auto background = design::native_image_info_color(member_selection[position]
                        ? Info::SelectedBackground : Info::Background);
                    const auto tile = tiles[position];
                    const int diameter = std::min(44, std::min(tile.width(), tile.height()));
                    const QRect play(tile.center().x() - diameter / 2, tile.center().y() - diameter / 2,
                        diameter, diameter);
                    painter->setPen(Qt::NoPen);
                    painter->setBrush(background);
                    painter->drawEllipse(play);
                    desktop_assets::application_grayscale_icon(":/controls/history_file_play", foreground)
                        .paint(painter, play.adjusted(6, 6, -6, -6));
                    const auto seconds = member.value("duration_ms").toLongLong() / 1000;
                    auto status = seconds >= 3600
                        ? QString("%1:%2:%3").arg(seconds / 3600)
                            .arg(seconds / 60 % 60, 2, 10, QLatin1Char('0'))
                            .arg(seconds % 60, 2, 10, QLatin1Char('0'))
                        : QString("%1:%2").arg(seconds / 60).arg(seconds % 60, 2, 10, QLatin1Char('0'));
                    painter->setFont(base_font(13));
                    const auto metrics = painter->fontMetrics();
                    status = metrics.elidedText(status, Qt::ElideRight, std::max(0, tile.width() - 24));
                    const QRect badge(tile.left() + 4, tile.top() + 4,
                        metrics.horizontalAdvance(status) + 16, metrics.height() + 4);
                    painter->setPen(Qt::NoPen);
                    painter->setBrush(background);
                    painter->drawRoundedRect(badge, 4, 4);
                    painter->setPen(foreground);
                    painter->drawText(badge.adjusted(8, 2, -8, -2), Qt::AlignLeft | Qt::AlignVCenter, status);
                }
            } else if(thumb.isNull()&&sticker){
                painter->setPen(QColor(palette_.text_muted));painter->setFont(base_font(13));
                const auto error=index.data(BubbleMessageModel::StickerErrorRole).toString();
                painter->drawText(media,Qt::AlignCenter|Qt::TextWordWrap,error.isEmpty()?index.data(BubbleMessageModel::StickerAltRole).toString():error);
            }else if(thumb.isNull()) painter->fillRect(media,QColor(palette_.text_muted));
            else {
                if(video||gif){
                    const auto ratio=painter->device()->devicePixelRatioF();auto frame=native_streamed_frame(thumb.toImage(),QSize(qRound(target.width()*ratio),qRound(target.height()*ratio)));frame.setDevicePixelRatio(ratio);painter->drawImage(media.topLeft(),frame);
                }else{
                    QPixmap scaled=thumb.scaled(target,photo ? Qt::KeepAspectRatioByExpanding : Qt::KeepAspectRatio,Qt::SmoothTransformation);
                    if(photo)scaled=scaled.copy((scaled.width()-target.width())/2,(scaled.height()-target.height())/2,target.width(),target.height());
                    painter->drawPixmap(imageLeft,y,scaled);
                }
            }
            if(selected && group_members.isEmpty()) painter->fillRect(media,selection_palette_.overlay);
            if(sticker)imageInfoBounds=QRect(bubbleRect.left(),media.bottom()+2,bubbleRect.width(),24);
            const bool gifInfo=gif&&(hovered||index.data(BubbleMessageModel::PendingRole).toBool()
                ||(!embeddedPhoto&&outgoing&&index.row()+1==index.model()->rowCount()));
            if((video||gif) && group_members.size() < 2) {
                using Info=design::NativeImageInfoColor;
                auto background=design::native_image_info_color(selected ? Info::SelectedBackground : Info::Background);
                auto controlBackground=background;if(hovered&&!selected)controlBackground.setAlpha(0x74);
                const auto foreground=design::native_image_info_color(Info::Foreground);
                const bool gifActive=index.data(BubbleMessageModel::GifActiveRole).toBool();
                if(!gif||!gifActive){
                    const QRect play(media.center().x()-22,media.center().y()-22,44,44);
                    painter->setPen(Qt::NoPen);painter->setBrush(controlBackground);painter->drawEllipse(play);
                    const auto icon=gif&&!index.data(BubbleMessageModel::GifLoadedRole).toBool()?":/native/icons/history_file_download":":/controls/history_file_play";
                    desktop_assets::application_grayscale_icon(icon,foreground).paint(painter,play.adjusted(6,6,-6,-6));
                }
                const auto duration=index.data(BubbleMessageModel::VideoDurationRole).toLongLong();
                const auto bytes=index.data(BubbleMessageModel::SizeBytesRole).toLongLong();
                QString status;
                if(gif){if(!index.data(BubbleMessageModel::GifErrorRole).toString().isEmpty())status="Failed";else status=index.data(BubbleMessageModel::GifLoadedRole).toBool()||bytes<=0?QString("GIF"):QString("GIF, ")+native_media_file_size(bytes);}
                else if(duration>=0) {const auto seconds=duration/1000;status=seconds>=3600 ? QString("%1:%2:%3").arg(seconds/3600).arg(seconds/60%60,2,10,QLatin1Char('0')).arg(seconds%60,2,10,QLatin1Char('0')) : QString("%1:%2").arg(seconds/60).arg(seconds%60,2,10,QLatin1Char('0'));}
                else if(bytes>0)status=native_media_file_size(bytes);
                if(!status.isEmpty()&&(!gif||gifInfo)) {
                    painter->setFont(base_font(13));const auto metrics=painter->fontMetrics();
                    const int maxText=std::max(0,media.width()-24);
                    if(metrics.horizontalAdvance(status)>maxText)status=metrics.elidedText(status,Qt::ElideRight,maxText);
                    const QRect badge(media.left()+4,media.top()+4,metrics.horizontalAdvance(status)+16,metrics.height()+4);
                    painter->setPen(Qt::NoPen);painter->setBrush(background);painter->drawRoundedRect(badge,4,4);
                    painter->setPen(foreground);painter->drawText(badge.adjusted(8,2,-8,-2),Qt::AlignLeft|Qt::AlignVCenter,status);
                }
            }
            if(!sticker&&layout.textHeight==0&&layout.pollCardHeight==0&&(!gif||gifInfo)) imageInfoBounds=media;
            if(photo) painter->restore();
            y += layout.thumbnailHeight;
        }
    }

    // System service message — compact centered pill inside the timeline.
    if (systemMessage && layout.systemHeight > 0) {
        QRect sysRect(content.left(), y, content.width(), layout.systemHeight - 6);
        painter->setPen(Qt::NoPen);
        painter->setBrush(outgoing && !failed ? QColor(255, 255, 255, 46)
                                              : QColor(palette_.text_muted).lighter(185));
        painter->drawRoundedRect(sysRect, 12, 12);
        painter->setPen(metaText);
        painter->setFont(base_font(13));
        painter->drawText(sysRect.adjusted(8, 0, -8, 0), Qt::AlignCenter,
                          text.mid(QStringLiteral("[system]").size()).trimmed());
        y += layout.systemHeight;
    }

    // Native document/voice controls:44px circle,11px gap,13px text and2px waveform bars.
    if(layout.fileCardHeight>0) {
        const int documentTopMinus=native_document(index)&&layout.senderHeight+layout.forwardedHeight+layout.replyHeight>0?6:0;
        y-=documentTopMinus;
        const QRect card(content.left(),y,content.width(),44); const QRect circle(card.left()+1,card.top(),44,44); const bool audio=mimeType.startsWith("audio/"); const bool voice=index.data(BubbleMessageModel::VoiceDocumentRole).toBool();
        const QColor accent=outgoing && !failed ? QColor(palette_.own_accent_text) : QColor(palette_.primary); painter->setPen(Qt::NoPen); painter->setBrush(accent); painter->drawEllipse(circle);
        const bool playing=index.data(BubbleMessageModel::VoicePlayingRole).toBool();
        if (audio) { paint_native_audio_play_icon(*painter, circle, playing); }
        else if (native_document(index)) {
            paint_native_file_icon(*painter, circle, index.data(BubbleMessageModel::DocumentAvailableRole).toBool(),
                index.data(BubbleMessageModel::DocumentDownloadingRole).toBool(),
                index.data(BubbleMessageModel::DocumentReceivedBytesRole).toLongLong(),
                index.data(BubbleMessageModel::DocumentTotalBytesRole).toLongLong());
        }
        else desktop_assets::native_icon("download",32,Qt::white).paint(painter,circle.adjusted(6,6,-6,-6));
        const bool document=native_document(index);const int left=circle.right()+(document?12:11); const qint64 duration=index.data(BubbleMessageModel::VoiceDurationRole).toLongLong(); const qint64 position=index.data(BubbleMessageModel::VoicePositionRole).toLongLong();
        painter->setFont(base_font(13,true)); painter->setPen(primaryText);
        if (voice) {
            const int width = std::max(0, card.right() - left - 2);
            const qreal progress = duration > 0 ? qreal(position) / duration : 0;
            paint_native_voice_waveform(*painter, QRect(left, card.top() + 12, width, 3), progress, accent);
        }
        else if(document) {
            const int width=std::max(0,bubbleRect.right()+1-10-left);
            painter->drawText(QRect(left,card.top()+4,width,20),Qt::AlignLeft|Qt::AlignTop|Qt::TextSingleLine,native_document_elided_name(native_document_name(index),width,base_font(13,true)));
        }else painter->drawText(QRect(left,card.top()+4,card.right()-left,20),Qt::AlignLeft|Qt::AlignTop,painter->fontMetrics().elidedText(filename.isEmpty() ? QStringLiteral("Attachment") : filename,Qt::ElideRight,card.right()-left));
        painter->setPen(metaText); painter->setFont(base_font(13)); QString status;
        if(audio) { const qint64 seconds=(playing ? position : duration)/1000; status=duration>0 ? QString("%1:%2").arg(seconds/60).arg(seconds%60,2,10,QLatin1Char('0')) : QStringLiteral("--:--"); }
        else if (document && index.data(BubbleMessageModel::DocumentDownloadingRole).toBool()) {
            status = native_document_progress_text(index.data(BubbleMessageModel::DocumentReceivedBytesRole).toLongLong(),
                                                   index.data(BubbleMessageModel::DocumentTotalBytesRole).toLongLong());
        }
        else { status=document&&sizeBytes>=0?native_media_file_size(sizeBytes):sizeBytes>0 ? QLocale().formattedDataSize(sizeBytes,1,QLocale::DataSizeTraditionalFormat) : QStringLiteral("File"); }
        const int reserve = layout.footerHeight == 0
            ? footer_info_width(index, message_bottom_info(index, formatTime(createdMs), edited), outgoing) + 8 : 0;
        const int status_width = std::max(0, card.right() - left - reserve);
        const bool unread_media = voice && index.data(BubbleMessageModel::MediaUnreadRole).toBool();
        constexpr int unread_size = 7, unread_skip = 5, unread_top = 6;
        const auto text = painter->fontMetrics().elidedText(status, Qt::ElideRight,
            std::max(0, status_width - (unread_media ? unread_skip + unread_size : 0)));
        painter->drawText(QRect(left, card.top() + 26, status_width, 18), Qt::AlignLeft | Qt::AlignTop, text);
        const int text_width = painter->fontMetrics().horizontalAdvance(text);
        if (unread_media && text_width + unread_skip + unread_size <= status_width) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(accent);
            painter->drawEllipse(QRectF(left + text_width + unread_skip, card.top() + 26 + unread_top,
                                       unread_size, unread_size));
        }
        y+=layout.fileCardHeight+documentTopMinus;
    }

    if (!poll_body.isEmpty() && layout.pollCardHeight > 0) {
        const QRect poll(content.left(), y, std::min(content.width(), layout.pollCardWidth), layout.pollCardHeight);
        paint_poll_card(painter, poll, poll_body, primaryText, metaText, accentText);
        y += layout.pollCardHeight;
    } else if (pollMessage && layout.pollCardHeight > 0) {
        QRect poll(content.left(), y, content.width(), layout.pollCardHeight - 6);
        painter->setPen(QPen(QColor(palette_.primary), 1));
        painter->setBrush(outgoing && !failed ? QColor(255, 255, 255, 36)
                                              : QColor("#f6fbff"));
        painter->drawRoundedRect(poll, 10, 10);
        painter->setPen(primaryText);
        painter->setFont(base_font(11, true));
        painter->drawText(QRect(poll.left() + 10, poll.top() + 8, poll.width() - 20, 16),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          text.mid(QStringLiteral("[poll]").size()).trimmed());
        painter->setPen(QPen(QColor(palette_.primary), 1));
        painter->setBrush(Qt::NoBrush);
        painter->drawRoundedRect(QRect(poll.left() + 10, poll.top() + 32, poll.width() - 20, 14), 7, 7);
        painter->drawRoundedRect(QRect(poll.left() + 10, poll.top() + 52, poll.width() - 20, 14), 7, 7);
        y += layout.pollCardHeight;
    }

    // Registered contact bodies share their geometry with actual action hit tests.
    const auto contact = index.data(BubbleMessageModel::ContactBodyRole).toMap();
    if (!contact.isEmpty()) {
        const auto user = contact.value("user_id").toString();
        const auto accent = outgoing ? accentText : peer_colors_.value(user, design::native_peer_name_color(user));
        paint_contact_card(*painter, QRect(content.left(), y, content.width(), layout.textHeight), contact,
                           index.data(BubbleMessageModel::ContactAvatarRole).value<QImage>(), accent, primaryText);
        y += layout.textHeight;
    } else {
        QString shownText = deleted ? QStringLiteral("<deleted>") : strip_message_markers(text,index.data(BubbleMessageModel::SampleMetadataRole).toBool());
        if (index.data(BubbleMessageModel::StickerDocumentRole).toBool()
            || native_video_note(index) || systemMessage || dateChipMessage || pollMessage) {
            shownText.clear();
        }
        painter->setPen(is_conference_invitation(index) ? accentText : primaryText);
        painter->setFont(base_font(13));
        QRect r(content.left(), y, content.width(), layout.textHeight);
        const auto formatting=index.data(BubbleMessageModel::TextFormattingRole);
        if((formatting.isValid() || !project_message_links(shownText, formatting.value<backend::TextFormatting>()).empty())
            && !shownText.isEmpty()) {
            QTextDocument document;
            prepare_formatted_body(document,shownText,formatting.value<backend::TextFormatting>(),base_font(13),
                r.width(),accentText,revealed_spoilers_.contains(index.data(BubbleMessageModel::MessageIdRole).toString()));
            QAbstractTextDocumentLayout::PaintContext context;
            context.palette.setColor(QPalette::Text,painter->pen().color());
            context.clip=QRect(QPoint(),r.size());
            painter->save();
            painter->setClipRect(r,Qt::IntersectClip);
            painter->translate(r.topLeft());
            document.documentLayout()->draw(painter,context);
            painter->restore();
        } else {
            painter->drawText(r, Qt::TextWordWrap, shownText);
        }
        y += layout.textHeight;
    }

    if(layout.linkPreviewHeight>0) {
        const auto link=link_previews_.value(index.data(BubbleMessageModel::MessageIdRole).toString());
        const QRect card(content.left(),y+kLinkPreviewSkip,content.width(),layout.linkPreviewHeight-kLinkPreviewSkip);
        const QColor color=senderColor.isValid() ? senderColor : accentText;
        QColor wash=color; wash.setAlpha(30);
        painter->save(); painter->setPen(Qt::NoPen); painter->setBrush(wash); painter->drawRoundedRect(card,kLinkPreviewRadius,kLinkPreviewRadius);
        QPainterPath clip; clip.addRoundedRect(card,kLinkPreviewRadius,kLinkPreviewRadius); painter->setClipPath(clip); painter->fillRect(QRect(card.left(),card.top(),3,card.height()),color); painter->restore();
        int top=card.top()+5;
        const auto lines=link_preview_layout(link,card.width());
        const auto drawLine=[&](const QString& text,const QFont& font,const QColor& ink) {
            painter->setFont(font); painter->setPen(ink);
            painter->drawText(QRect(card.left()+10,top,std::max(1,card.width()-17),lines.lineHeight),Qt::AlignLeft|Qt::AlignTop,text);
            top+=lines.lineHeight;
        };
        if(!lines.site.isEmpty()) drawLine(lines.site,base_font(13,true),color);
        for(const auto& title:lines.title) drawLine(title,base_font(13,true),primaryText);
        for(const auto& description:lines.description) drawLine(description,base_font(13),primaryText);
        y+=layout.linkPreviewHeight;
    }

    // history_view_reactions.cpp neutral pills:18px emoji,5/2/7/2 padding,
    // 3px emoji/count gap,4px between pills. Ownership is not in the SDK summary.
    if (layout.reactionsHeight > 0) {
        painter->setFont(base_font(13)); const QFontMetrics metrics=painter->fontMetrics();
        const auto outside=standalonePhoto || photoReactionsOutside;
        const int left=outside ? bubbleRect.left() : content.left(),width=outside ? bubbleRect.width() : content.width();
        int x=left,rowY=y+5;
        auto background=outside ? native_service_background() : native_theme_color(outgoing ? "msgFileOutBg" : "msgFileInBg",accentText);
        if(!outside) background.setAlphaF(background.alphaF()*(outgoing ? .18 : .12));
        const auto foreground=outside ? native_theme_color("msgServiceFg",Qt::white) : design::native_message_color(outgoing ? MessageColor::OutgoingService : MessageColor::IncomingService);
        for(const auto& chip:native_reaction_chips(reactions,width)) {
            if(x!=left && x+chip.width>left+width) { x=left; rowY+=26; }
            const QRect pill(x,rowY,chip.width,22); painter->setPen(Qt::NoPen); painter->setBrush(background); painter->drawRoundedRect(pill,11,11);
            const auto emoji=desktop_assets::native_emoji_pixmap(chip.symbol,18,painter->device()->devicePixelRatioF());
            if(!emoji.isNull()) painter->drawPixmap(x+5,rowY+2,emoji);
            else { painter->setPen(foreground); painter->drawText(QRect(x+5,rowY+2,18,18),Qt::AlignCenter,chip.symbol.left(2)); }
            painter->setPen(foreground); const QRect label(x+26,rowY,std::max(0,chip.width-33),22);
            painter->drawText(label,Qt::AlignVCenter|Qt::AlignLeft,metrics.elidedText(chip.count,Qt::ElideRight,label.width()));
            x+=chip.width+4;
        }
    }

    // Pinned bottom_info.cpp order from right: state,date,pin,views,replies.
    if(!native_gif(index)||layout.textHeight>0||!imageInfoBounds.isEmpty()) {
        const QString stamp=message_bottom_info(index, formatTime(createdMs), edited);
        const bool imageInfo=!imageInfoBounds.isEmpty();
        const auto footerInk=imageInfo ? design::native_image_info_color(design::NativeImageInfoColor::Foreground) : metaText;
        painter->setFont(base_font(13)); painter->setPen(footerInk);
        const QFontMetrics metrics(painter->font());
        const int right=imageInfo ? imageInfoBounds.right()+1-4-8 : bubbleRect.x()+bubbleRect.width()-9;
        const int bottom=imageInfo ? imageInfoBounds.bottom()+1-4-2 : bubbleRect.y()+bubbleRect.height()-3;
        if(imageInfo) {
            const int infoWidth=footer_info_width(index,stamp,outgoing);
            const QRect plate(right-infoWidth-8,bottom-metrics.height()-2,infoWidth+16,metrics.height()+4);
            painter->setPen(Qt::NoPen);
            painter->setBrush(design::native_image_info_color(selected ? design::NativeImageInfoColor::SelectedBackground : design::NativeImageInfoColor::Background));
            painter->drawRoundedRect(plate,plate.height()/2.,plate.height()/2.);
            painter->setPen(footerInk);
        }
        const bool sending=tick=="pending" || tick=="failed";
        int cursor=right-(outgoing ? 24 : 0)-metrics.horizontalAdvance(stamp);
        painter->drawText(QRect(cursor,bottom-metrics.height(),metrics.horizontalAdvance(stamp),metrics.height()),Qt::AlignLeft|Qt::AlignBottom,stamp);
        const auto counter_ink=imageInfo ? footerInk : design::native_message_color(outgoing ? MessageColor::OutgoingCheck : MessageColor::IncomingDate);
        if(pinned) { cursor-=24; paint_footer_icon(painter,"message_pin",counter_ink,QPoint(cursor,bottom-18),QSize(18,18)); }
        if(!sending) for(const auto count_key:{std::pair{bottomViews,QStringLiteral("message_views")},std::pair{bottomReplies,QStringLiteral("message_replies")}}) {
            if(count_key.first<=0) continue;
            const auto label=compact_count(count_key.first); const int width=metrics.horizontalAdvance(label);
            cursor-=8+width; painter->setPen(footerInk); painter->drawText(QRect(cursor,bottom-metrics.height(),width,metrics.height()),Qt::AlignLeft|Qt::AlignBottom,label);
            cursor-=20; paint_footer_icon(painter,count_key.second,counter_ink,QPoint(cursor,bottom-15),QSize(16,11));
        }
        if(outgoing || sending) {
            const int state_right=outgoing ? right : cursor; if(!outgoing) cursor-=24;
            if(failed) { painter->setPen(design::native_message_color(MessageColor::Error)); painter->drawText(QRect(state_right-20,bottom-18,20,18),Qt::AlignCenter,tickGlyph(QStringLiteral("failed"))); }
            else if(!tick.isEmpty()) {
                const auto ink=imageInfo ? footerInk : design::native_message_color(sending ? outgoing ? MessageColor::OutgoingSending : MessageColor::IncomingSending : MessageColor::OutgoingCheck);
                const QString key=sending ? QStringLiteral("delivery_pending") : tick=="read" ? QStringLiteral("delivery_read") : QStringLiteral("delivery_sent");
                paint_footer_icon(painter,key,ink,outgoing ? QPoint(state_right-(sending ? 12 : 15),bottom-(sending ? 14 : 15)) : QPoint(state_right-21,bottom-15),sending ? QSize(11,11) : tick=="read" ? QSize(18,11) : QSize(13,11));
            }
        }
    }

    painter->translate(-translation,0);
    paint_selection_marker(*painter, option.rect, bubbleRect, index);
    painter->restore();
}

// ============================================================
// BubbleListView
// ============================================================

namespace {
QColor corner_color(const QString& key,QColor fallback) {
    static const auto themes=[] { QFile file(":/native/themes/theme-map.json"); if(!file.open(QIODevice::ReadOnly)) return QJsonArray(); return QJsonDocument::fromJson(file.readAll()).object()["themes"].toArray(); }();
    const auto variant=design::active_theme_variant(); const int index=int(variant);
    const auto value=index>=0 && index<themes.size() ? themes[index].toObject()["resolved_colors"].toObject()[key].toString() : QString();
    QColor color(value.size()==9 ? value.left(7) : value); if(color.isValid() && value.size()==9) color.setAlpha(value.mid(7,2).toInt(nullptr,16));
    return design::colorize_theme_color(color.isValid() ? color : fallback,variant);
}
class NativeJumpDownButton final : public QAbstractButton {
public:
    explicit NativeJumpDownButton(QWidget* parent,bool stash=false):QAbstractButton(parent),ripple_(this),stash_(stash) {
        setObjectName("timelineJumpDown"); setFixedSize(52,62); setCursor(Qt::PointingHandCursor); setFocusPolicy(Qt::TabFocus);
        setAccessibleName("Jump to bottom"); setStyleSheet("background:transparent;border:0;padding:0;min-height:0;");
        animation_=new NativeVariantAnimation(this); animation_->setObjectName("timelineJumpDownAnimation"); animation_->setDuration(150); animation_->setEasingCurve(QEasingCurve::Linear);
        connect(animation_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) { progress_=value.toReal(); if(reposition) reposition(); });
        connect(animation_,&QVariantAnimation::finished,this,[this] { if(!shown_) hide(); }); hide();
        if(stash_) {
            setObjectName("composeStash"); setAccessibleName("Restore stashed message");
            animation_->setObjectName("composeStashAnimation");
            arrow_animation_=new NativeVariantAnimation(this); arrow_animation_->setObjectName("composeStashArrowAnimation"); arrow_animation_->setDuration(429);
            connect(arrow_animation_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) { arrow_progress_=value.toReal(); update(); });
        }
    }
    qreal progress() const { return progress_; }
    Qt::KeyboardModifiers activationModifiers() const { return activation_modifiers_; }
    void setCount(qulonglong count) { count_=count; setProperty("unreadCount",count); setAccessibleDescription(count ? QString("%1 unread messages").arg(count) : QString()); update(); }
    void setShown(bool shown,bool animated) {
        if(shown_==shown) { if(!animated) { animation_->stop(); progress_=shown ? 1. : 0.; setVisible(shown); } if(reposition) reposition(); return; }
        shown_=shown; animation_->stop();
        if(stash_) {
            arrow_animation_->stop();
            if(shown) { if(progress_<=0.) arrow_progress_=0.; arrow_animation_->setDuration(qRound(429*(1.-arrow_progress_))); arrow_animation_->setStartValue(arrow_progress_); arrow_animation_->setEndValue(1.); if(animated) arrow_animation_->start(); else arrow_progress_=1.; }
        }
        if(!animated || !parentWidget()->isVisible()) { progress_=shown ? 1. : 0.; setVisible(shown); if(reposition) reposition(); return; }
        if(shown) show(); animation_->setStartValue(progress_); animation_->setEndValue(shown ? 1. : 0.); animation_->start();
    }
    std::function<void()> reposition;
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this); const bool over=underMouse() || isDown();
        const auto mask=[&](const QString& name,const QColor& color) { desktop_assets::application_grayscale_icon(":/controls/history_down_"+name,color).paint(&painter,QRect(0,10,52,52)); };
        mask("shadow",corner_color("historyToDownShadow",QColor(0,0,0,64)));
        mask("circle",corner_color(over ? "historyToDownBgOver" : "historyToDownBg",Qt::white));
        painter.save(); QPainterPath clip; clip.addEllipse(QRectF(5,15,42,42)); painter.setClipPath(clip); ripple_.paint(painter,corner_color("historyToDownBgRipple",QColor("#e5e5e5"))); painter.restore();
        const auto ink=corner_color(over ? "historyToDownFgOver" : "historyToDownFg",QColor("#999999"));
        if(stash_) {
            const qreal till=256./429.,from=150./429.;
            const qreal bounce=arrow_progress_<=till ? 0. : (arrow_progress_-till)/(1.-till);
            const int dip=qRound(std::sin(2*3.141592653589793*bounce)*(1.-bounce)*4);
            const auto icon=[&](const QString& name,int shift) {
                const int scale=std::max(1,qCeil(devicePixelRatioF())); QImage image(40*scale,40*scale,QImage::Format_ARGB32_Premultiplied); image.fill(Qt::transparent);
                QSvgRenderer renderer(":/controls/history_stash_"+name+".svg"); QPainter imagePainter(&image); renderer.render(&imagePainter); imagePainter.setCompositionMode(QPainter::CompositionMode_SourceIn); imagePainter.fillRect(image.rect(),ink); imagePainter.end(); image.setDevicePixelRatio(scale);
                painter.drawImage(QPoint(6,16+dip+shift),image);
            };
            icon("bubble",0);
            const qreal shift=arrow_progress_<=from ? -1. : arrow_progress_>=till ? 0. : (arrow_progress_-till)/(till-from);
            if(shift>-1.) { painter.save(); painter.setClipRect(QRect(18,28+dip,16,12)); icon("arrow",qRound(shift*12)); painter.restore(); }
        } else mask("arrow",ink);
        if(count_) {
            auto text=QString::number(count_); if(text.size()>5) text=".."+text.right(4);
            const auto font=base_font(13,true); const QFontMetrics metrics(font); const int width=std::max(22,metrics.horizontalAdvance(text)+10); const QRect badge((52-width)/2,0,width,22);
            painter.setRenderHint(QPainter::Antialiasing); painter.setPen(Qt::NoPen); painter.setBrush(corner_color("dialogsUnreadBg",QColor("#4ecc5e"))); painter.drawRoundedRect(badge,11,11);
            painter.setFont(font); painter.setPen(corner_color("dialogsUnreadFg",Qt::white)); painter.drawText(QPoint(badge.x()+(width-metrics.horizontalAdvance(text))/2,(22-metrics.height())/2+qRound(QFontMetricsF(font).ascent())),text);
        }
    }
    void mousePressEvent(QMouseEvent* event) override { if(event->button()==Qt::LeftButton && isEnabled()) ripple_.start(event->position(),QRectF(5,15,42,42)); QAbstractButton::mousePressEvent(event); }
    void mouseReleaseEvent(QMouseEvent* event) override { const QPointer<NativeJumpDownButton> guard(this); activation_modifiers_=event->modifiers(); QAbstractButton::mouseReleaseEvent(event); if(guard) { activation_modifiers_=Qt::NoModifier; if(event->button()==Qt::LeftButton) ripple_.stop(); } }
    void keyPressEvent(QKeyEvent* event) override { if(event->key()==Qt::Key_Space || event->key()==Qt::Key_Return || event->key()==Qt::Key_Enter) { if(isEnabled() && !event->isAutoRepeat()) { setDown(true); ripple_.start(QPointF(26,36),QRectF(5,15,42,42)); } event->accept(); return; } QAbstractButton::keyPressEvent(event); }
    void keyReleaseEvent(QKeyEvent* event) override { if(event->key()==Qt::Key_Space || event->key()==Qt::Key_Return || event->key()==Qt::Key_Enter) { const bool activate=isEnabled() && isDown() && !event->isAutoRepeat(); if(activate) { const QPointer<NativeJumpDownButton> guard(this); setDown(false); ripple_.stop(); activation_modifiers_=event->modifiers(); click(); if(guard) activation_modifiers_=Qt::NoModifier; } event->accept(); return; } QAbstractButton::keyReleaseEvent(event); }
    void hideEvent(QHideEvent* event) override { ripple_.clear(); setDown(false); QAbstractButton::hideEvent(event); }
private:
    NativeRippleAnimation ripple_; NativeVariantAnimation* animation_=nullptr; qreal progress_=0.; bool shown_=false; qulonglong count_=0;
    Qt::KeyboardModifiers activation_modifiers_=Qt::NoModifier;
    bool stash_=false; NativeVariantAnimation* arrow_animation_=nullptr; qreal arrow_progress_=1.;
};
}

QAbstractButton* createNativeHistoryDownButton(QWidget* parent,std::function<void(qreal)> position) {
    auto* button=new NativeJumpDownButton(parent);
    const QPointer<NativeJumpDownButton> guard(button);
    button->reposition=[guard,position=std::move(position)] {
        if(guard&&position)position(guard->progress());
    };
    return button;
}
void setNativeHistoryDownShown(QAbstractButton* button,bool shown,bool animated) {
    if(auto* native=dynamic_cast<NativeJumpDownButton*>(button))native->setShown(shown,animated);
}

BubbleListView::BubbleListView(QWidget* parent)
    : QListView(parent),
      model_(new BubbleMessageModel(this)),
      delegate_(new BubbleDelegate(this)) {
    connect(model_,&QAbstractItemModel::modelAboutToBeReset,delegate_,&BubbleDelegate::clearDocumentTooltip);
    auto* jump=new NativeJumpDownButton(viewport()); jump_down_=jump;
    jump->reposition=[this] { positionCornerNavigation(); };
    connect(jump,&QAbstractButton::clicked,this,[this] { activateCornerNavigation(); });
    auto* stash=new NativeJumpDownButton(viewport(),true); compose_stash_=stash;
    stash->reposition=[this] { positionCornerNavigation(); };
    connect(stash,&QAbstractButton::clicked,this,&BubbleListView::composeStashRequested);
    stash->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(stash,&QWidget::customContextMenuRequested,this,[this,stash](const QPoint& point) { emit composeStashMenuRequested(stash->mapToGlobal(point)); });
    connect(verticalScrollBar(),&QScrollBar::rangeChanged,this,[this] { updateCornerNavigation(); });
    connect(verticalScrollBar(), &QScrollBar::actionTriggered, this, [this] {
        QTimer::singleShot(0, this, [this] { emit userReadingPositionChanged(); });
    });
    connect(verticalScrollBar(), &QScrollBar::sliderMoved, this, [this] {
        QTimer::singleShot(0, this, [this] { emit userReadingPositionChanged(); });
    });
    connect(verticalScrollBar(),&QScrollBar::valueChanged,this,[this] { updateCornerNavigation(); });
    selection_animation_=new NativeVariantAnimation(this); selection_animation_->setDuration(160); selection_animation_->setStartValue(0.); selection_animation_->setEndValue(1.);
    connect(selection_animation_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) { const qreal t=value.toReal(); selection_progress_=selection_start_+(selection_end_-selection_start_)*t; for(auto it=selection_from_.cbegin();it!=selection_from_.cend();++it) selection_levels_[it.key()]=it.value()+(selection_to_.value(it.key())-it.value())*t; delegate_->setMessageSelection(selected_ids_,selection_levels_,selection_progress_); viewport()->update(); });
    connect(selection_animation_,&QVariantAnimation::finished,this,[this] { if(selected_ids_.isEmpty()) { selection_levels_.clear(); selection_from_.clear(); selection_to_.clear(); } else { for(auto it=selection_levels_.begin();it!=selection_levels_.end();) { if(!selected_ids_.contains(it.key()) && it.value()<=0.) it=selection_levels_.erase(it); else ++it; } } delegate_->setMessageSelection(selected_ids_,selection_levels_,selection_progress_); });
    wallpaper_transition_=new NativeVariantAnimation(this); wallpaper_transition_->setNativeCategory(NativeAnimationCategory::ChatBackground); wallpaper_transition_->setObjectName("nativeWallpaperTransition"); wallpaper_transition_->setDuration(200); wallpaper_transition_->setStartValue(0.); wallpaper_transition_->setEndValue(1.); wallpaper_transition_->setEasingCurve(QEasingCurve::Linear);
    connect(wallpaper_transition_,&QVariantAnimation::valueChanged,this,[this] { viewport()->update(); });
    setModel(model_);
    setItemDelegate(delegate_);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setSelectionBehavior(QAbstractItemView::SelectRows);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setResizeMode(QListView::Adjust);
    setWordWrap(true);  // Width-only viewport changes must invalidate row geometry.
    setUniformItemSizes(false);
    setMouseTracking(true);
    // Smooth scroll feel + no item highlighting (the bubble paints its own).
    setStyleSheet(QStringLiteral("BubbleListView { border: none; } "
                                  "BubbleListView::item:selected { background: transparent; }"));    connect(verticalScrollBar(),&QScrollBar::valueChanged,this,[this](int value) {
        if(!restoring_viewport_) { follow_bottom_=value>=verticalScrollBar()->maximum()-2; emit readingPositionChanged(); }
    });

}

BubbleListView::~BubbleListView() {
    // QListView's base teardown can still change its scroll bars. Detach our
    // derived-state callbacks before the viewport and its corner child die.
    disconnect(verticalScrollBar(),nullptr,this,nullptr);
    if(auto* jump=static_cast<NativeJumpDownButton*>(jump_down_)) { jump->reposition={}; delete jump; jump_down_=nullptr; }
    if(auto* stash=static_cast<NativeJumpDownButton*>(compose_stash_)) { stash->reposition={}; delete stash; compose_stash_=nullptr; }
}

void BubbleListView::setCornerNavigationEnabled(bool enabled) { corner_navigation_enabled_=enabled; updateCornerNavigation(false); }
void BubbleListView::setComposeStashAvailable(bool available,bool enabled) {
    auto* stash=static_cast<NativeJumpDownButton*>(compose_stash_); stash->setEnabled(enabled); stash->setShown(corner_navigation_enabled_ && available,true); positionCornerNavigation();
}
void BubbleListView::positionCornerNavigation() {
    auto* jump=static_cast<NativeJumpDownButton*>(jump_down_); if(!jump) return;
    const auto bounds=viewport()->rect();
    const auto position=QStyle::visualRect(layoutDirection(),bounds,QRect(bounds.width()-64,bounds.height()-qRound(72*jump->progress()),52,62));
    jump->move(position.topLeft()); jump->raise();
    if(auto* stash=static_cast<NativeJumpDownButton*>(compose_stash_)) {
        stash->move(QStyle::visualRect(layoutDirection(),bounds,QRect(bounds.width()-qRound(64*stash->progress()),bounds.height()-72-qRound(66*jump->progress()),52,62)).topLeft()); stash->raise();
    }
}
void BubbleListView::updateCornerNavigation(bool animated) {
    if(!jump_down_ || restoring_viewport_) return;
    const auto* peer=store_ ? store_->selected_conversation() : nullptr;
    if(!corner_navigation_enabled_ || !peer) static_cast<NativeJumpDownButton*>(compose_stash_)->setShown(false,animated);
    const auto count=peer ? qulonglong(peer->unread_count) : 0;
    pruneReplyReturns();
    bool unreadBelow=false;
    if(count) for(int i=0;i<model_->rowCount();++i) if(model_->index(i,0).data(BubbleMessageModel::UnreadBarRole).toBool()) { unreadBelow=visualRect(model_->index(i,0)).top()>=viewport()->height(); break; }
    auto* jump=static_cast<NativeJumpDownButton*>(jump_down_); jump->setCount(count);
    jump->setShown(corner_navigation_enabled_ && peer && model_->rowCount()>0 && (!reply_returns_.isEmpty() || verticalScrollBar()->maximum()-verticalScrollBar()->value()>480 || unreadBelow),animated);
    positionCornerNavigation(); jump->update();
}
void BubbleListView::activateCornerNavigation() {
    if(!corner_navigation_enabled_ || !store_ || !store_->selected_conversation()) return;
    const auto modifiers=QApplication::keyboardModifiers() | static_cast<NativeJumpDownButton*>(jump_down_)->activationModifiers();
    if(!(modifiers & Qt::ControlModifier)) while(!reply_returns_.isEmpty()) {
        const auto target=reply_returns_.takeLast(); if(focusMessage(target)) { setFocus(Qt::OtherFocusReason); return; }
    }
    if(store_->selected_conversation()->unread_count) for(int i=0;i<model_->rowCount();++i) if(model_->index(i,0).data(BubbleMessageModel::UnreadBarRole).toBool()) {
        if(visualRect(model_->index(i,0)).top()>=viewport()->height()) { scrollTo(model_->index(i,0),QAbstractItemView::PositionAtTop); setFocus(Qt::OtherFocusReason); updateCornerNavigation(); return; } break;
    }
    scrollToBottom(); follow_bottom_=true; setFocus(Qt::OtherFocusReason); updateCornerNavigation();
}

void BubbleListView::pruneReplyReturns() {
    while(!reply_returns_.isEmpty()) {
        QModelIndex target;
        for(int row=0;row<model_->rowCount();++row) if(model_->contains_message_at(row,reply_returns_.back()) && !model_->index(row,0).data(BubbleMessageModel::DeletedRole).toBool()) { target=model_->index(row,0); break; }
        if(!target.isValid() || verticalScrollBar()->value()>=verticalScrollBar()->maximum() || visualRect(target).top()<viewport()->height()/2) reply_returns_.removeLast();
        else break;
    }
}

void BubbleListView::animateMessageSelection() {
    selection_animation_->stop(); selection_from_=selection_levels_; for(const auto& id:selected_ids_) if(!selection_from_.contains(id)) selection_from_[id]=0.; selection_to_.clear(); for(auto it=selection_from_.cbegin();it!=selection_from_.cend();++it) selection_to_[it.key()]=selected_ids_.contains(it.key()) ? 1. : 0.; selection_start_=selection_progress_; selection_end_=selected_ids_.isEmpty() ? 0. : 1.; delegate_->setMessageSelection(selected_ids_,selection_levels_,selection_progress_); selection_animation_->start(); emit messageSelectionChanged(); viewport()->update();
}

std::pair<QString, bool> BubbleListView::bottom_visible_message() const {
    for (int row = model_->rowCount() - 1; row >= 0; --row) {
        const auto index = model_->index(row, 0);
        const auto bounds = visualRect(index);
        if (bounds.top() >= viewport()->height() || bounds.bottom() < 0
                || index.data(BubbleMessageModel::DeletedRole).toBool()
                || index.data(BubbleMessageModel::DateChipRole).toBool()) {
            continue;
        }
        const auto identifier = index.data(BubbleMessageModel::MessageIdRole).toString();
        if (!identifier.isEmpty()) {
            return {identifier, bounds.bottom() < viewport()->height()};
        }
    }
    return {};
}

static bool selectable_timeline_message(const QModelIndex& index) {
    return index.isValid() && !index.data(BubbleMessageModel::MessageIdRole).toString().isEmpty()
        && !index.data(BubbleMessageModel::DeletedRole).toBool() && !index.data(BubbleMessageModel::DateChipRole).toBool()
        && !index.data(BubbleMessageModel::PendingRole).toBool() && !index.data(BubbleMessageModel::FailedRole).toBool()
        && !native_service_message(index);
}

bool BubbleListView::selectMessage(const QString& id,bool toggle) {
    if(id.isEmpty()) return false;
    QModelIndex chosen; for(int row=0;row<model_->rowCount();++row) if(model_->contains_message_at(row,id)) { const auto index=model_->index(row,0); if(selectable_timeline_message(index)) chosen=index; break; }
    if(!chosen.isValid()) return false; if(toggle && selected_ids_.contains(id)) selected_ids_.remove(id); else { if(selected_ids_.size()>=100 && !selected_ids_.contains(id)) return false; selected_ids_.insert(id); } selection_anchor_=id; setCurrentIndex(chosen); setInteractionRows(-1,-1); animateMessageSelection(); return true;
}

bool BubbleListView::selectRangeToMessage(const QString& id) {
    if(selected_ids_.isEmpty()) return selectMessage(id);
    int first=-1,last=-1; for(int row=0;row<model_->rowCount();++row) { const auto key=model_->messageIdAt(row); if(model_->contains_message_at(row,selection_anchor_)) first=row; if(model_->contains_message_at(row,id)) last=row; } if(first<0 || last<0 || !selectable_timeline_message(model_->index(last,0))) return false;
    auto result=selected_ids_; for(int row=std::min(first,last);row<=std::max(first,last);++row) { const auto index=model_->index(row,0); const auto key=model_->messageIdAt(row); if(!selectable_timeline_message(index)) continue; for(const auto& member:model_->member_ids_at(row)) result.insert(member); if(result.size()>100) return false; } selected_ids_=std::move(result); setCurrentIndex(model_->index(last,0)); animateMessageSelection(); return true;
}

QStringList BubbleListView::selectedMessageIds() const { QStringList result; for(int row=0;row<model_->rowCount();++row) { for(const auto& id:model_->member_ids_at(row)) if(selected_ids_.contains(id)) result.push_back(id); } return result; }
void BubbleListView::clearMessageSelection(bool animated) { const bool changed=!selected_ids_.isEmpty(); selected_ids_.clear(); selection_pressed_id_.clear(); selection_anchor_.clear(); selection_click_ms_=0; if(animated && changed) animateMessageSelection(); else if(!animated) { selection_animation_->stop(); selection_levels_.clear(); selection_from_.clear(); selection_to_.clear(); selection_progress_=0.; delegate_->setMessageSelection({}, {},0.); viewport()->update(); if(changed) emit messageSelectionChanged(); } }

void BubbleListView::setStore(const DesktopChatStore* store,const std::string& user) {
    pressed_album_message_.clear();
    pressed_album_link_.clear();
    reaction_pressed_id_.clear(); reaction_pressed_token_.clear();
    pressed_pin_message_.clear();
    pressed_pin_link_.clear();
    const auto* next=store ? store->selected_conversation() : nullptr;
    const auto next_id=next ? next->conversation_id : std::string();
    const bool same_account=store && current_user_id_==user && wallpaper_account_scope_==store->account_scope();
    if(!same_account) { wallpaper_transition_->stop(); wallpaper_phase_=previous_wallpaper_phase_=0; wallpaper_account_scope_=store ? store->account_scope() : std::string(); }
    const bool same=store_==store && current_user_id_==user && conversation_id_==next_id;
    if(!same || !same_account) reply_returns_.clear();
    if (!same || !same_account) {
        navigation_focus_id_.clear();
        focused_message_id_.clear();
        ++navigation_focus_generation_;
        ++focus_generation_;
        model_->setSearchHighlight(highlight_query_, {});
    }
    if(!same || !same_account) delegate_->clearRevealedSpoilers();
    if(!same || !same_account) clearMessageSelection(false);
    const bool own_pending=same && next && !next->messages.empty() && next->messages.back().message_id!=previous_last_message_id_ && next->messages.back().sender_user_id==user && next->messages.back().delivery_state=="pending";
    const bool follow=!same || own_pending || verticalScrollBar()->value()>=verticalScrollBar()->maximum()-2;
    QString anchor; int offset=0; const int old_value=verticalScrollBar()->value();
    if(!follow) {
        auto top=indexAt(QPoint(viewport()->width()/2,1));
        for(int row=top.isValid() ? top.row() : 0;row<model_->rowCount();++row) {
            auto index=model_->index(row); if(!visualRect(index).intersects(viewport()->rect())) break;
            if(!(anchor=model_->messageIdAt(row)).isEmpty()) { offset=visualRect(index).top(); break; }
        }
    }
    restoring_viewport_=true; setInteractionRows(-1,-1); model_->setData(store,user); doItemsLayout();
    if(!selected_ids_.isEmpty()) { QSet<QString> live; for(int row=0;row<model_->rowCount();++row) if(!model_->index(row,0).data(BubbleMessageModel::DeletedRole).toBool()) for(const auto& member:model_->member_ids_at(row)) live.insert(member); bool pruned=false; for(auto it=selected_ids_.begin();it!=selected_ids_.end();) { if(live.contains(*it)) ++it; else { it=selected_ids_.erase(it); pruned=true; } } if(pruned) animateMessageSelection(); }
    if(follow) scrollToBottom();
    else {
        bool found=false;
        for(int row=0;row<model_->rowCount();++row) if(!anchor.isEmpty() && model_->messageIdAt(row)==anchor) {
            scrollTo(model_->index(row),QAbstractItemView::PositionAtTop); verticalScrollBar()->setValue(verticalScrollBar()->value()-offset); found=true; break;
        }
        if(!found) verticalScrollBar()->setValue(old_value);
    }
    store_=store; current_user_id_=user; conversation_id_=next_id; previous_last_message_id_=next && !next->messages.empty() ? next->messages.back().message_id : std::string();
    follow_bottom_=follow; restoring_viewport_=false;
    updateCornerNavigation(same);
    emit readingPositionChanged();
    if(own_pending && same_account && native_animation_allowed(NativeAnimationCategory::ChatBackground) && custom_wallpaper_.isNull() && design::active_theme_variant()==design::ThemeVariant::Classic && wallpaper_transition_->state()==QAbstractAnimation::Stopped) { previous_wallpaper_phase_=wallpaper_phase_; wallpaper_phase_=(wallpaper_phase_+1)%16; wallpaper_transition_->start(); }
}

void BubbleListView::setBubblePalette(const DesktopBubblePalette& palette) {
    palette_ = palette;
    delegate_->setPalette(palette);
    QPalette pal = this->palette();
    pal.setColor(QPalette::Base, QColor(palette.chat_area_bg));
    pal.setColor(QPalette::Text, QColor(palette.peer_bubble_text));
    setPalette(pal);
    // Force a repaint after the delegate's palette flips.
    viewport()->update();
    if(jump_down_) jump_down_->update();
}

void BubbleListView::setCustomWallpaper(const QImage& image,bool tiled) {
    custom_wallpaper_=image; wallpaper_tiled_=tiled; if(!image.isNull()) wallpaper_transition_->stop(); viewport()->update();
}

void BubbleListView::setEmptyStateText(const QString& text) {
    empty_state_text_ = text;
    setAccessibleDescription(text);
    viewport()->update();
}

void BubbleListView::setBusinessIntro(backend::BusinessIntroFields intro) {
    business_intro_ = std::move(intro);
    if (business_intro_.title.empty() && business_intro_.description.empty() && business_intro_.greeting_icon.empty()) {
        setAccessibleDescription(empty_state_text_);
    } else {
        QStringList lines;
        for (const auto* text : {&business_intro_.title, &business_intro_.description, &business_intro_.greeting_icon})
            if (!text->empty()) lines.push_back(QString::fromStdString(*text));
        setAccessibleDescription(lines.join('\n'));
    }
    viewport()->update();
}

void BubbleListView::refresh() {
    pressed_album_message_.clear();
    pressed_album_link_.clear();
    reaction_pressed_id_.clear(); reaction_pressed_token_.clear();
    // setStore() re-snapshots the model and preserves the current anchor.
    // This method refreshes painting and follows the latest row when appropriate.
    if (model_->rowCount() == 0) {
        setInteractionRows(-1, -1);
    }
    if (model_->rowCount() > 0 && follow_bottom_) scrollToBottom();
    updateCornerNavigation();
    viewport()->update();
}

void BubbleListView::setSearchHighlight(const QString& query, const QString& focused) {
    if (!navigation_focus_id_.isEmpty() &&
        (!query.isEmpty() || (!focused.isEmpty() && focused != navigation_focus_id_))) {
        navigation_focus_id_.clear();
        ++navigation_focus_generation_;
    }
    // Root also projects the current (possibly empty) search on ordinary redraw.
    // It must not erase an unrelated, still-live message navigation highlight.
    const auto effective = query.isEmpty() && focused.isEmpty() ? navigation_focus_id_ : focused;
    const bool changed = highlight_query_ != query || focused_message_id_ != effective;
    if (changed) {
        ++focus_generation_;
    }
    highlight_query_ = query;
    focused_message_id_ = effective;
    model_->setSearchHighlight(query, effective);
    if (changed && !effective.isEmpty()) {
        for (int row = 0; row < model_->rowCount(); ++row) {
            if (!model_->contains_message_at(row, effective)) {
                continue;
            }
            const bool restoring = restoring_viewport_;
            restoring_viewport_ = true;
            scrollTo(model_->index(row), QAbstractItemView::PositionAtCenter);
            restoring_viewport_ = restoring;
            follow_bottom_ = false;
            if (!restoring) {
                updateCornerNavigation();
                emit readingPositionChanged();
            }
            break;
        }
    }
}

bool BubbleListView::focusMessage(const QString& id) {
    for (int row = 0; row < model_->rowCount(); ++row) {
        if (!model_->contains_message_at(row, id)) {
            continue;
        }
        while (!reply_returns_.isEmpty() && reply_returns_.back() == id) {
            reply_returns_.removeLast();
        }
        const auto generation = ++navigation_focus_generation_;
        ++focus_generation_;
        const bool restoring = restoring_viewport_;
        restoring_viewport_ = true;
        navigation_focus_id_ = id;
        focused_message_id_ = id;
        model_->setSearchHighlight(highlight_query_, id);
        scrollTo(model_->index(row), QAbstractItemView::PositionAtCenter);
        restoring_viewport_ = restoring;
        follow_bottom_ = false;
        QTimer::singleShot(1500, this, [this, generation] {
            if (generation != navigation_focus_generation_) {
                return;
            }
            navigation_focus_id_.clear();
            focused_message_id_.clear();
            ++focus_generation_;
            model_->setSearchHighlight(highlight_query_, {});
        });
        if (!restoring) {
            updateCornerNavigation();
            emit readingPositionChanged();
        }
        return true;
    }
    return false;
}

void BubbleListView::setSenderNames(const QHash<QString,QString>& names) {
    model_->setSenderNames(names);
}

void BubbleListView::set_contact_state(const std::string& actor, const std::string& scope,
                                      const QSet<QString>& contacts, bool known) {
    model_->set_contact_state(actor, scope, contacts, known);
}

void BubbleListView::set_contact_images(const std::string& actor, const std::string& scope,
                                       const QHash<QString, QImage>& images) {
    model_->set_contact_images(actor, scope, images);
}

QSet<QString> BubbleListView::visible_contact_users() const {
    QSet<QString> users;
    if (!isVisible() || window()->isMinimized()) {
        return users;
    }
    const auto visible = viewport()->rect();
    for (int row = 0; row < model_->rowCount(); ++row) {
        const auto index = model_->index(row, 0);
        if (!index.data(BubbleMessageModel::ContactProfileRole).toBool()) {
            continue;
        }
        if (visible.intersects(visualRect(index))) {
            const auto body = index.data(BubbleMessageModel::ContactBodyRole).toMap();
            const auto user = body.value("user_id").toString();
            if (!user.isEmpty()) {
                users.insert(user);
            }
        }
    }
    return users;
}

std::vector<std::string> BubbleListView::visible_message_mentions(
        const telegram_like::client::chat::Conversation& conversation,
        const std::string& actor, bool notify_pinned) const {
    std::vector<std::string> result;
    if (!isVisible() || window()->isMinimized() || actor.empty()) {
        return result;
    }
    for (int row = 0; row < model_->rowCount() && result.size() < 100; ++row) {
        const auto index = model_->index(row, 0);
        if (!visualRect(index).intersects(viewport()->rect())) {
            continue;
        }
        const auto id = index.data(BubbleMessageModel::MessageIdRole).toString().toStdString();
        const auto message = std::find_if(conversation.messages.begin(), conversation.messages.end(), [&](const auto& item) {
            return item.message_id == id;
        });
        if (message == conversation.messages.end() || message->deleted || message->scheduled
                || message->sender_user_id == actor || message->delivery_state == "pending"
                || message->delivery_state == "failed" || message->message_id.starts_with("local_")
                || !message->mention_status || message->mention_status->user_id != actor
                || !message->mention_status->unread || !message->mention_status->mentioned
                || (!notify_pinned && message->mention_status->pinned)
                || (message->document_media
                    && (message->document_media->kind == telegram_like::client::media::DocumentMediaKind::Voice
                        || message->document_media->kind == telegram_like::client::media::DocumentMediaKind::VideoNote))
                || message->media_unread == std::optional<bool>(true)) {
            continue;
        }
        result.push_back(id);
    }
    return result;
}

void BubbleListView::setVoicePlayback(const QString& id,bool playing,qint64 position,qint64 duration) { model_->setVoicePlayback(id,playing,position,duration); }

void BubbleListView::setThumbnailCache(const QHash<QString, QPixmap>& thumbnails,
                                       const QHash<QString,qint64>& videoDurations,
                                       const QHash<QString,NativeGifPreviewInfo>& gifs) {
    // Decoding a first poster can change row height. Keep a reader's visible
    // message at its pixel offset, or follow the bottom if already there.
    const bool follow=verticalScrollBar()->value()>=verticalScrollBar()->maximum()-2;
    QPersistentModelIndex anchor;
    int offset=0;
    if(!follow) {
        const auto top=indexAt(QPoint(viewport()->width()/2,1));
        for(int row=top.isValid()?top.row():0;row<model_->rowCount();++row) {
            const auto item=model_->index(row);
            if(!visualRect(item).intersects(viewport()->rect()))break;
            if(!model_->messageIdAt(row).isEmpty()){anchor=item;offset=visualRect(item).top();break;}
        }
    }
    const int oldValue=verticalScrollBar()->value();
    const bool wasRestoring=restoring_viewport_;
    restoring_viewport_=true;
    model_->setThumbnailCache(thumbnails,videoDurations,gifs);
    doItemsLayout();
    if(follow)scrollToBottom();
    else if(anchor.isValid()){scrollTo(anchor,QAbstractItemView::PositionAtTop);verticalScrollBar()->setValue(verticalScrollBar()->value()-offset);}
    else verticalScrollBar()->setValue(oldValue);
    restoring_viewport_=wasRestoring;
    follow_bottom_=follow;
    updateCornerNavigation(false);
    viewport()->update();
}

void BubbleListView::setGifFrame(const QString& message,const QString& attachment,QPixmap frame,bool active,QString error){
    const auto item=model_->setGifFrame(message,attachment,std::move(frame),active,std::move(error));
    if(item.isValid())viewport()->update(visualRect(item));
}
void BubbleListView::clearGifFrames(){model_->clearGifFrames();viewport()->update();}
void BubbleListView::set_sticker_frame(const QString& message, const QString& attachment,
    const media::DocumentMedia& document, QPixmap image, QString error) {
    const QPointer<BubbleListView> life(this);
    const auto item = model_->set_sticker_frame(message, attachment, document, std::move(image), std::move(error));
    if (life && item.isValid()) {
        viewport()->update(visualRect(item));
    }
}

void BubbleListView::paintTelegramDoodleWallpaper(QPainter& painter, const QRect& rect) const {
    const QColor base(palette_.chat_area_bg);
    const auto* main=qobject_cast<const QMainWindow*>(window());
    const QWidget* body=main && main->centralWidget() ? main->centralWidget() : window();
    const QPoint origin=viewport()->mapTo(body,QPoint(0,0));
    const QRect full_body(0,-origin.y(),viewport()->width(),body->height());
    painter.save(); painter.setClipRect(rect); painter.fillRect(rect,base);
    if(!custom_wallpaper_.isNull()) {
        if(wallpaper_tiled_) {
            painter.drawTiledPixmap(rect,QPixmap::fromImage(custom_wallpaper_),rect.topLeft()-full_body.topLeft());
        } else {
            const QSize scaled=custom_wallpaper_.size().scaled(full_body.size(),Qt::KeepAspectRatioByExpanding);
            const QRect target(full_body.center()-QPoint(scaled.width()/2,scaled.height()/2),scaled);
            painter.setRenderHint(QPainter::SmoothPixmapTransform); painter.drawImage(target,custom_wallpaper_);
        }
    } else if(design::active_theme_variant()==design::ThemeVariant::Classic) {
        if(wallpaper_transition_->state()!=QAbstractAnimation::Stopped) {
            desktop_assets::paint_native_wallpaper(painter,full_body,rect,false,base,previous_wallpaper_phase_);
            painter.setOpacity(painter.opacity()*wallpaper_transition_->currentValue().toReal());
        }
        desktop_assets::paint_native_wallpaper(painter,full_body,rect,false,base,wallpaper_phase_);
    } else painter.fillRect(rect,base);
    painter.restore();
}

void BubbleListView::resizeEvent(QResizeEvent* event) {
    const bool at_bottom=verticalScrollBar()->value()>=verticalScrollBar()->maximum();
    QListView::resizeEvent(event);
    scheduleDelayedItemsLayout();
    if (at_bottom) {
        const auto focus_generation = focus_generation_;
        QTimer::singleShot(0, this, [this, focus_generation] {
            if (follow_bottom_ && focus_generation_ == focus_generation) {
                scrollToBottom();
            }
        });
    }
    positionCornerNavigation(); QTimer::singleShot(0,this,[this] { updateCornerNavigation(); emit readingPositionChanged(); });
}

void BubbleListView::showEvent(QShowEvent* event) {
    QListView::showEvent(event);
    QTimer::singleShot(0, this, [this] { emit readingPositionChanged(); });
}

void BubbleListView::hideEvent(QHideEvent* event) {
    pressed_album_message_.clear();
    pressed_album_link_.clear();
    QListView::hideEvent(event);
    emit readingPositionChanged();
}

void BubbleListView::changeEvent(QEvent* event) {
    QListView::changeEvent(event);
    if(event->type()==QEvent::LayoutDirectionChange) positionCornerNavigation();
}

void BubbleListView::paintEvent(QPaintEvent* event) {
    {
        QPainter background(viewport());
        paintTelegramDoodleWallpaper(background, event->rect());
    }
    QListView::paintEvent(event);
    if (model_ && model_->rowCount() == 0 && (!business_intro_.title.empty()
            || !business_intro_.description.empty() || !business_intro_.greeting_icon.empty())) {
        QPainter painter(viewport());
        painter.setRenderHint(QPainter::Antialiasing);
        const int width = std::min(306, viewport()->width() - 28);
        if (width < 80 || viewport()->height() < 64) return;
        const int flags = Qt::TextWordWrap | Qt::AlignHCenter;
        QFont heading("Open Sans"), body("Open Sans"), icon("Segoe UI Emoji");
        heading.setPixelSize(16);
        heading.setWeight(QFont::DemiBold);
        body.setPixelSize(14);
        icon.setPixelSize(28);
        const auto title = QString::fromStdString(business_intro_.title);
        const auto description = QString::fromStdString(business_intro_.description);
        const auto greeting = QString::fromStdString(business_intro_.greeting_icon);
        const QRect textArea(0, 0, width - 32, viewport()->height());
        const int titleHeight = title.isEmpty() ? 0 : QFontMetrics(heading).boundingRect(textArea, flags, title).height() + 8;
        const int bodyHeight = description.isEmpty() ? 0 : QFontMetrics(body).boundingRect(textArea, flags, description).height() + 8;
        const int iconHeight = greeting.isEmpty() ? 0 : 42;
        const int height = titleHeight + bodyHeight + iconHeight + 26;
        const QRect box((viewport()->width() - width) / 2, std::max(4, (viewport()->height() - height) / 2), width, height);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(palette_.peer_bubble));
        painter.drawRoundedRect(box, 12, 12);
        painter.setPen(QColor(palette_.peer_bubble_text));
        int top = box.top() + 13;
        for (const auto& [text, font, rowHeight] : {std::tuple{greeting, icon, iconHeight},
                std::tuple{title, heading, titleHeight}, std::tuple{description, body, bodyHeight}}) {
            if (rowHeight == 0) continue;
            painter.setFont(font);
            painter.drawText(QRect(box.left() + 16, top, textArea.width(), rowHeight), flags, text);
            top += rowHeight;
        }
        return;
    }
    if (model_ != nullptr && model_->rowCount() == 0 && !empty_state_text_.isEmpty()) {
        QPainter painter(viewport());
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        QFont font(QStringLiteral("Open Sans"));
        font.setPixelSize(13);
        font.setWeight(QFont::DemiBold);
        painter.setFont(font);
        const QFontMetrics fm(font);
        const int w = fm.horizontalAdvance(empty_state_text_) + 22;
        const int h = fm.height()+7;
        const QRect bubble((viewport()->width() - w) / 2,
                           10+(viewport()->height()-46-h-12)/2,
                           w,
                           h);
        const QColor bg=native_service_background();
        painter.setPen(Qt::NoPen);
        painter.setBrush(bg);
        painter.drawRoundedRect(bubble, h/2., h/2.);
        painter.setPen(Qt::white);
        painter.drawText(QPointF(bubble.left()+11,bubble.top()+3+qRound(QFontMetricsF(font).ascent())),empty_state_text_);
        painter.restore();
    }
}

QString BubbleListView::messageIdAtRow(int row) const {
    return model_->messageIdAt(row);
}

QString BubbleListView::message_id_at_position(QPoint point) const {
    const auto index = indexAt(point);
    QStyleOptionViewItem option;
    initViewItemOption(&option);
    option.rect = visualRect(index);
    const auto member = delegate_->photo_member_at(option, index, point);
    if (!member.isEmpty()) {
        return member;
    }
    const auto caption = index.data(BubbleMessageModel::PhotoGroupCaptionIdRole).toString();
    return caption.isEmpty() ? model_->messageIdAt(index.row()) : caption;
}

QString BubbleListView::project_link_at(QPoint point) const {
    if (!selected_ids_.isEmpty() || scheduled_mode_) {
        return {};
    }
    const auto index = indexAt(point);
    QStyleOptionViewItem option;
    initViewItemOption(&option);
    option.rect = visualRect(index);
    return delegate_->project_link_at(option, index, point);
}

QString BubbleListView::story_album_link_at(QPoint point) const {
    const auto url = project_link_at(point);
    return backend::story_album_id_from_public_link(url.toStdString()).empty() ? QString() : url;
}

QString BubbleListView::business_chat_link_at(QPoint point) const {
    const auto url = project_link_at(point);
    return backend::business_chat_link_id(url.toStdString()).empty() ? QString() : url;
}

void BubbleListView::contextMenuEvent(QContextMenuEvent* event) {
    const auto idx = indexAt(event->pos());
    if (!idx.isValid()) return;
    const auto id = message_id_at_position(event->pos());
    if (id.isEmpty()) return;
    setCurrentIndex(idx);
    emit messageContextMenuRequested(id, event->globalPos());
}

void BubbleListView::mouseDoubleClickEvent(QMouseEvent* event) {
    pressed_album_message_.clear();
    pressed_album_link_.clear();
    if (event->button() == Qt::LeftButton && !project_link_at(event->pos()).isEmpty()) {
        event->accept();
        return;
    }
    if (indexAt(event->pos()).data(BubbleMessageModel::PinServiceRole).toBool()) {
        event->accept();
        return;
    }
    if(!selected_ids_.isEmpty() || (selection_click_ms_>0 && QDateTime::currentMSecsSinceEpoch()-selection_click_ms_<QApplication::doubleClickInterval())) { selection_pressed_id_.clear(); selection_press_consumed_=true; event->accept(); return; }
    const auto idx = indexAt(event->pos());
    QStyleOptionViewItem option; initViewItemOption(&option); option.rect=visualRect(idx);
    if (event->button() == Qt::LeftButton && delegate_->conference_link_rect(option, idx).contains(event->pos())) {
        event->accept();
        return;
    }
    if(event->button()==Qt::LeftButton && delegate_->photoRect(option,idx).contains(event->pos())) { event->accept(); return; }
    if(event->button()==Qt::LeftButton && !scheduled_mode_) for(const auto& reaction:delegate_->reactionRects(option,idx)) if(reaction.second.contains(event->pos())) { mousePressEvent(event); return; }
    if (event->button() == Qt::LeftButton && idx.isValid()
        && !idx.data(BubbleMessageModel::DeletedRole).toBool()) {
        const auto id = model_->messageIdAt(idx.row());
        if (!id.isEmpty()) emit messageActivated(id);
    }
    QListView::mouseDoubleClickEvent(event);
}

void BubbleListView::mouseMoveEvent(QMouseEvent* event) {
    if(!selected_ids_.isEmpty()) { setInteractionRows(-1,-1); viewport()->setCursor(selectable_timeline_message(indexAt(event->pos())) ? Qt::PointingHandCursor : Qt::ArrowCursor); event->accept(); return; }
    const auto idx = indexAt(event->pos());
    setInteractionRows(idx.isValid() ? idx.row() : -1, pressed_row_);
    bool overAction = false;
    if (idx.isValid()) {
        QStyleOptionViewItem option;
        initViewItemOption(&option);
        option.rect = visualRect(idx);
        overAction = !delegate_->pin_service_link(option, idx, event->pos()).isEmpty()
            || (!scheduled_mode_ && !delegate_->project_link_at(option, idx, event->pos()).isEmpty());
        overAction = overAction || delegate_->conference_link_rect(option, idx).contains(event->pos());
        for(const auto& reaction:delegate_->reactionRects(option,idx)) if(reaction.second.contains(event->pos())) overAction=true;
        const auto card = delegate_->attachmentCardRect(option, idx);
        const bool document_action = idx.data(BubbleMessageModel::DocumentDownloadingRole).toBool()
            ? QRect(card.topLeft(), QSize(44, 44)).contains(event->pos()) : card.contains(event->pos());
        overAction = overAction || document_action || delegate_->actionButtonRect(option, idx).contains(event->pos())
            || delegate_->photoRect(option, idx).contains(event->pos())
            || delegate_->contactCardRect(option, idx).contains(event->pos())
            || delegate_->call_card_rect(option, idx).contains(event->pos());
    }
    if (overAction) {
        viewport()->setCursor(Qt::PointingHandCursor);
    } else {
        viewport()->unsetCursor();
    }
    if(!reaction_pressed_id_.isEmpty()) { event->accept(); return; }
    QListView::mouseMoveEvent(event);
}

void BubbleListView::mousePressEvent(QMouseEvent* event) {
    pressed_pin_message_.clear();
    pressed_pin_link_.clear();
    pressed_album_message_.clear();
    pressed_album_link_.clear();
    if (event->button() == Qt::LeftButton && event->modifiers() == Qt::NoModifier) {
        const auto link = project_link_at(event->pos());
        if (!link.isEmpty()) {
            pressed_album_message_ = model_->messageIdAt(indexAt(event->pos()).row());
            pressed_album_link_ = link;
            pressed_album_position_ = event->pos();
            event->accept();
            return;
        }
    }
    if (event->button() == Qt::LeftButton && selected_ids_.isEmpty() && !scheduled_mode_) {
        const auto index = indexAt(event->pos());
        QStyleOptionViewItem option;
        initViewItemOption(&option);
        option.rect = visualRect(index);
        const auto link = delegate_->pin_service_link(option, index, event->pos());
        if (!link.isEmpty()) {
            pressed_pin_message_ = model_->messageIdAt(index.row());
            pressed_pin_link_ = link;
            pressed_pin_position_ = event->pos();
            event->accept();
            return;
        }
    }
    pressed_invitation_id_.clear();
    if (event->button() == Qt::LeftButton && selected_ids_.isEmpty() && !scheduled_mode_) {
        const auto index = indexAt(event->pos());
        QStyleOptionViewItem option;
        initViewItemOption(&option);
        option.rect = visualRect(index);
        if (delegate_->conference_link_rect(option, index).contains(event->pos())) {
            pressed_invitation_id_ = model_->messageIdAt(index.row());
            pressed_invitation_position_ = event->pos();
        }
    }
    reaction_pressed_id_.clear(); reaction_pressed_token_.clear();
    if(event->button()==Qt::LeftButton && selected_ids_.isEmpty() && !scheduled_mode_) {
        const auto index=indexAt(event->pos()); QStyleOptionViewItem option; initViewItemOption(&option); option.rect=visualRect(index);
        for(const auto& reaction:delegate_->reactionRects(option,index)) if(reaction.second.contains(event->pos())) { reaction_pressed_id_=model_->messageIdAt(index.row()); reaction_pressed_token_=reaction.first; event->accept(); return; }
    }
    if(event->button()==Qt::LeftButton) { selection_press_consumed_=!selected_ids_.isEmpty(); if(selection_press_consumed_) { const auto index=indexAt(event->pos()); selection_pressed_id_=index.isValid() ? message_id_at_position(event->pos()) : QString(); event->accept(); return; } }
    if (event->button() == Qt::LeftButton) {
        const auto idx = indexAt(event->pos());
        setInteractionRows(idx.isValid() ? idx.row() : -1,
                           idx.isValid() ? idx.row() : -1);
    }
    QListView::mousePressEvent(event);
}

void BubbleListView::mouseReleaseEvent(QMouseEvent* event) {
    const auto album_message = std::exchange(pressed_album_message_, {});
    const auto album_link = std::exchange(pressed_album_link_, {});
    if (event->button() == Qt::LeftButton && !album_message.isEmpty()) {
        const auto index = indexAt(event->pos());
        if (index.isValid() && model_->messageIdAt(index.row()) == album_message
            && (event->pos() - pressed_album_position_).manhattanLength() < QApplication::startDragDistance()
            && project_link_at(event->pos()) == album_link) {
            if (!backend::business_chat_link_id(album_link.toStdString()).empty()) {
                emit businessChatLinkRequested(album_message, album_link);
            } else {
                emit storyAlbumLinkRequested(album_message, album_link);
            }
        }
        event->accept();
        return;
    }
    const auto pin_message = std::exchange(pressed_pin_message_, {});
    const auto pin_link = std::exchange(pressed_pin_link_, {});
    if (event->button() == Qt::LeftButton && !pin_message.isEmpty()) {
        const auto index = indexAt(event->pos());
        QStyleOptionViewItem option;
        initViewItemOption(&option);
        option.rect = visualRect(index);
        if (selected_ids_.isEmpty() && !scheduled_mode_ && index.isValid()
                && model_->messageIdAt(index.row()) == pin_message
                && (event->pos() - pressed_pin_position_).manhattanLength() < QApplication::startDragDistance()
                && delegate_->pin_service_link(option, index, event->pos()) == pin_link) {
            if (pin_link == "actor") {
                emit pinActorProfileRequested(pin_message);
            } else if (pin_link == "target") {
                const auto target = index.data(BubbleMessageModel::ReplyToRole).toString();
                if (corner_navigation_enabled_) reply_returns_.push_back(pin_message);
                if (!focusMessage(target)) {
                    if (corner_navigation_enabled_) reply_returns_.removeLast();
                    emit replyTargetUnavailable(target);
                }
            }
        }
        event->accept();
        return;
    }
    const auto invitation = std::exchange(pressed_invitation_id_, {});
    if (event->button() == Qt::LeftButton && !invitation.isEmpty() && selected_ids_.isEmpty() && !scheduled_mode_) {
        const auto index = indexAt(event->pos());
        QStyleOptionViewItem option;
        initViewItemOption(&option);
        option.rect = visualRect(index);
        if (index.isValid() && model_->messageIdAt(index.row()) == invitation
                && (event->pos() - pressed_invitation_position_).manhattanLength() < QApplication::startDragDistance()
                && delegate_->conference_link_rect(option, index).contains(event->pos())) {
            setInteractionRows(index.row(), -1);
            emit conferenceInvitationRequested(invitation);
            event->accept();
            return;
        }
    }
    if(event->button()==Qt::LeftButton && !reaction_pressed_id_.isEmpty()) {
        const auto id=std::exchange(reaction_pressed_id_,{}),token=std::exchange(reaction_pressed_token_,{});
        const auto index=indexAt(event->pos()); QStyleOptionViewItem option; initViewItemOption(&option); option.rect=visualRect(index);
        if(selected_ids_.isEmpty() && !scheduled_mode_ && index.isValid() && model_->messageIdAt(index.row())==id) for(const auto& reaction:delegate_->reactionRects(option,index)) if(reaction.first==token && reaction.second.contains(event->pos())) { emit messageReactionRequested(id,token); break; }
        event->accept(); return;
    }
    if(event->button()==Qt::LeftButton && selection_press_consumed_) { selection_press_consumed_=false; selection_click_ms_=QDateTime::currentMSecsSinceEpoch(); const auto pressed=std::exchange(selection_pressed_id_,{}); const auto index=indexAt(event->pos()); if(!pressed.isEmpty() && index.isValid() && message_id_at_position(event->pos())==pressed) { if(event->modifiers() & Qt::ShiftModifier) selectRangeToMessage(pressed); else selectMessage(pressed,true); } event->accept(); return; }
    const auto idx = indexAt(event->pos());
    if (event->button() == Qt::LeftButton && idx.isValid()) {
        QStyleOptionViewItem option;
        initViewItemOption(&option);
        option.rect = visualRect(idx);
        if(selected_ids_.isEmpty() && delegate_->revealSpoiler(option,idx,event->pos())) {
            viewport()->update(option.rect);
            event->accept();
            return;
        }
        const auto reply=delegate_->replyRect(option,idx);
        if(reply.contains(event->pos())) {
            const auto target=idx.data(BubbleMessageModel::ReplyToRole).toString(),origin=model_->messageIdAt(idx.row());
            const bool remember=corner_navigation_enabled_ && !origin.isEmpty() && origin!=target;
            if(remember) reply_returns_.push_back(origin);
            if(!focusMessage(target)) { if(remember) reply_returns_.removeLast(); emit replyTargetUnavailable(target); }
            event->accept(); return;
        }
        if (delegate_->call_card_rect(option, idx).contains(event->pos())) {
            emit callRequested(model_->messageIdAt(idx.row()));
            event->accept();
            return;
        }
        if(delegate_->contactCardRect(option,idx).contains(event->pos())) {
            const auto id = model_->messageIdAt(idx.row());
            if (idx.data(BubbleMessageModel::PollMessageRole).toBool()) {
                emit pollRequested(id);
            } else if (idx.data(BubbleMessageModel::ChecklistMessageRole).toBool()) {
                emit checklistRequested(id);
            } else if (delegate_->contact_action_rect(option, idx, true).contains(event->pos())) {
                emit contactAddRequested(id);
            } else {
                const auto body = idx.data(BubbleMessageModel::ContactBodyRole).toMap();
                if (body.value("has_details").toBool() && (body.value("user_id").toString().isEmpty()
                        || !delegate_->contact_action_rect(option, idx, false).contains(event->pos()))) {
                    emit contactDetailsRequested(id);
                } else {
                    emit contactProfileRequested(id);
                }
            }
            event->accept();
            return;
        }
        if(delegate_->photoRect(option,idx).contains(event->pos())) { emit attachmentDownloadRequested(message_id_at_position(event->pos())); event->accept(); return; }
        const auto media=delegate_->attachmentCardRect(option,idx);
        if (media.contains(event->pos()) && idx.data(BubbleMessageModel::DocumentDownloadingRole).toBool()) {
            if (QRect(media.topLeft(), QSize(44, 44)).contains(event->pos())) {
                emit attachmentDownloadCancelRequested(model_->messageIdAt(idx.row()));
            }
            event->accept();
            return;
        }
        if(media.contains(event->pos())) { const auto id=model_->messageIdAt(idx.row()); if(idx.data(BubbleMessageModel::AttachmentMimeRole).toString().startsWith("audio/")) { const qreal progress=event->pos().x()<media.left()+56 ? -1.0 : std::clamp(qreal(event->pos().x()-media.left()-56)/std::max(1,media.width()-56),qreal(0),qreal(1)); emit voicePlaybackRequested(id,progress); } else emit attachmentDownloadRequested(id); event->accept(); return; }
        const QRect actionRect = delegate_->actionButtonRect(option, idx);
        if (actionRect.contains(event->pos())) {
            setInteractionRows(idx.row(), -1);
            const auto id = model_->messageIdAt(idx.row());
            if (!id.isEmpty()) {
                emit messageContextMenuRequested(
                    id,
                    viewport()->mapToGlobal(actionRect.bottomRight()));
            }
            event->accept();
            return;
        }
    }
    setInteractionRows(idx.isValid() ? idx.row() : -1, -1);
    QListView::mouseReleaseEvent(event);
}

void BubbleListView::wheelEvent(QWheelEvent* event) {
    QListView::wheelEvent(event);
    if(!restoring_viewport_ && event->angleDelta().y()>0 && verticalScrollBar()->value()<=64) emit olderHistoryRequested();
}

void BubbleListView::leaveEvent(QEvent* event) {
    setInteractionRows(-1, -1);
    viewport()->unsetCursor();
    QListView::leaveEvent(event);
}

void BubbleListView::setInteractionRows(int hovered_row, int pressed_row) {
    if (hovered_row_ == hovered_row && pressed_row_ == pressed_row) return;
    const int old_hovered = hovered_row_;
    const int old_pressed = pressed_row_;
    hovered_row_ = hovered_row;
    pressed_row_ = pressed_row;
    delegate_->setInteractionRows(hovered_row_, pressed_row_);
    const auto update_row = [this](int row) {
        if (row < 0 || row >= model_->rowCount()) return;
        viewport()->update(visualRect(model_->index(row)));
    };
    update_row(old_hovered);
    update_row(old_pressed);
    update_row(hovered_row_);
    update_row(pressed_row_);
}

}  // namespace telegram_like::client::app_desktop

void telegram_like::client::app_desktop::BubbleListView::keyPressEvent(QKeyEvent* event) {
    if(!selected_ids_.isEmpty()) {
        if(event->key()==Qt::Key_Escape) { clearMessageSelection(); event->accept(); return; }
        if((event->modifiers() & Qt::ShiftModifier) && (event->key()==Qt::Key_Up || event->key()==Qt::Key_Down)) { const int step=event->key()==Qt::Key_Up ? -1 : 1; for(int row=currentIndex().row()+step;row>=0 && row<model_->rowCount();row+=step) { const auto id=model_->messageIdAt(row); const auto index=model_->index(row,0); if(selectable_timeline_message(index)) { if(selectRangeToMessage(id)) scrollTo(index); break; } } event->accept(); return; }
    }
    QListView::keyPressEvent(event);
}

namespace telegram_like::client::app_desktop {
QString BubbleDelegate::pin_service_link(
        const QStyleOptionViewItem& option, const QModelIndex& index, QPoint point) const {
    if (!index.data(BubbleMessageModel::PinServiceRole).toBool()) {
        return {};
    }
    const auto layout = measure(index, option.rect.width());
    const QRect chip(option.rect.left() + (option.rect.width() - layout.bubbleSize.width()) / 2,
                     option.rect.top() + 10, layout.bubbleSize.width(), layout.systemHeight);
    const auto body = chip.adjusted(12, 3, -12, -4);
    if (!body.contains(point)) {
        return {};
    }
    QTextDocument document;
    document.setDocumentMargin(0);
    document.setDefaultFont(base_font(13, true));
    document.setDefaultStyleSheet("a { color:white; text-decoration:none; }");
    document.setHtml("<div align=\"center\" style=\"color:white;\">"
        + index.data(BubbleMessageModel::PinServiceHtmlRole).toString() + "</div>");
    document.setTextWidth(body.width());
    return document.documentLayout()->anchorAt(point - body.topLeft());
}
} // namespace telegram_like::client::app_desktop
