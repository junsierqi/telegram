#include "app_desktop/desktop_template_history.h"
#include "app_desktop/desktop_assets.h"
#include "app_desktop/native_photo_group.h"
#include "media/media_group.h"
#include "app_desktop/desktop_animation_policy.h"
#include "app_desktop/desktop_message_bubble.h"
#include "app_desktop/desktop_history_navigation.h"
#include "app_desktop/desktop_stories_viewer.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/desktop_rich_message.h"
#include "app_desktop/design_tokens.h"
#include "app_desktop/media/native_gif_playback.h"
#include "app_desktop/media/native_file_card.h"
#include "app_desktop/media/native_photo_content.h"
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QHash>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QPointer>
#include <QResizeEvent>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QSet>
#include <QStyle>
#include <QTextBlock>
#include <QTextLayout>
#include <QTimer>
#include <QWheelEvent>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace telegram_like::client::app_desktop {
namespace {

bool forwardTemplateWheel(NativeTemplateHistory* history,QWidget* source,QWheelEvent* wheel){
    const auto position=history->viewport()->mapFrom(source,wheel->position());
    QWheelEvent forwarded(position,wheel->globalPosition(),wheel->pixelDelta(),wheel->angleDelta(),
        wheel->buttons(),wheel->modifiers(),wheel->phase(),wheel->inverted(),wheel->source(),wheel->pointingDevice());
    QCoreApplication::sendEvent(history->viewport(),&forwarded);
    wheel->setAccepted(forwarded.isAccepted());return true;
}

class TemplateBubble final:public QWidget {
public:
    explicit TemplateBubble(NativeTemplateHistory* history,QWidget* parent)
        :QWidget(parent),history_(history),body_(new NativeRichMessageBody(this)){
        setObjectName("templateMessageBubble");
        body_->viewport()->installEventFilter(this);
        body_->formattingContextValid=[this]{return valid();};
        body_->linkActivated=[this](QString target){
            if(!valid())return;const auto callback=history_->linkActivated;
            QString id=message_.id;
            for (const auto& member : group_members_) {
                if (member && !member->message_.body.text.isEmpty()) {
                    id=member->message_.id;
                    break;
                }
            }
            if(callback)callback(id,std::move(target));
        };
        body_->messageContextMenuRequested=[this](QPoint point){showContextMenu(point);};
        body_->heightChanged=[this](int){if(layoutChanged)layoutChanged();};
        const QPointer<TemplateBubble> life(this);
        NativeGifPlayback::Callbacks callbacks;
        callbacks.state = [life](QString state) {
            if (life) {
                if (state == "loading") {
                    life->error_.clear();
                }
                if (life->message_.video_note && (state == "idle" || state == "failed" || state == "discarded")) {
                    life->video_playing_ = false;
                    life->setProperty("templateVideoNotePlaying", false);
                }
                life->setProperty("templateGifState", std::move(state));
                if (life->message_.video_note) {
                    life->setProperty("templateVideoNoteState", life->property("templateGifState"));
                }
            }
        };
        callbacks.frame = [life](QImage frame) {
            if (life) {
                const bool resized = life->frame_.size() != frame.size();
                life->frame_ = std::move(frame);
                if (life->message_.video_note && !life->frame_.isNull()) {
                    life->setProperty("templateVideoNoteFrames", ++life->video_frames_);
                }
                life->update();
                if (resized && life->layoutChanged) {
                    life->layoutChanged();
                }
            }
        };
        callbacks.error = [life](QString error) {
            if (life) {
                life->error_ = std::move(error);
                if (life->message_.video_note) {
                    life->video_requested_ = false;
                    life->video_show_progress_ = false;
                }
                life->update();
            }
        };
        callbacks.content_size = [life](std::size_t size) {
            if (life) {
                life->gif_size_bytes_ = size;
                life->update_gif_animation();
            }
        };
        callbacks.playing = [life](bool playing) {
            if (life && life->message_.video_note) {
                life->video_playing_ = playing;
                life->setProperty("templateVideoNotePlaying", playing);
                life->update();
            }
        };
        callbacks.position = [life](qint64 position) {
            if (life && life->message_.video_note) {
                life->video_position_ = position;
                life->setProperty("templateVideoNotePosition", position);
                life->update();
            }
        };
        callbacks.finished = [life] {
            if (life) {
                life->video_requested_ = false;
            }
        };
        gif_playback_ = std::make_unique<NativeGifPlayback>(std::move(callbacks), this);
    }
    void setMessage(const NativeTemplateMessage& message) {
        if (message_ == message) {
            return;
        }
        const bool media_changed = message_.id != message.id || message_.sticker != message.sticker
            || message_.gif != message.gif || message_.photo != message.photo || message_.file != message.file
            || message_.voice != message.voice || message_.video_note != message.video_note;
        message_ = message;
        setProperty("templateMessageId", message.id);
        setProperty("templateVoiceDuration", message.voice
            ? QVariant::fromValue<qlonglong>(message.voice->duration_ms) : QVariant());
        body_->setMessageState(message.body, true);
        setAccessibleName(message.body.text);
        if (media_changed) {
            gif_playback_->clear();
            photo_fetch_.clear();
            photo_requested_ = false;
            frame_ = {};
            error_.clear();
            gif_size_bytes_ = 0;
            gif_manual_.reset();
            video_requested_ = false;
            video_show_progress_ = false;
            video_playing_ = false;
            video_position_ = 0;
            video_pending_seek_ = -1;
            video_frames_ = 0;
        }
        body_->setVisible(!message.sticker && !message.voice && !message.video_note
            && ((!message.gif && !message.photo && !message.file) || !message.body.text.isEmpty()));
        if (message.sticker) {
            setAccessibleName(QString::fromStdString(message.sticker->document.sticker->alt));
        } else if (message.gif) {
            setAccessibleName(QString::fromStdString(message.gif->filename) + " " + message.body.text);
        } else if (message.photo) {
            setAccessibleName(QString::fromStdString(message.photo->filename) + " " + message.body.text);
        } else if (message.file) {
            setAccessibleName(QString::fromStdString(message.file->filename) + " " + message.body.text);
        } else if (message.voice) {
            setAccessibleName(QString("Voice message, %1 seconds").arg(message.voice->duration_ms / 1000));
        } else if (message.video_note) {
            setAccessibleName(QString("Video message, %1 seconds").arg(message.video_note->duration_ms / 1000));
        }
    }
    bool video_note_requested() const { return video_requested_; }
    void set_video_note_playback(bool playing, qreal progress) {
        if (!message_.video_note) {
            return;
        }
        if (playing && !error_.isEmpty()) {
            gif_playback_->clear();
            error_.clear();
        }
        video_requested_ = playing;
        if (playing || progress >= 0) {
            video_show_progress_ = true;
        }
        if (progress >= 0) {
            video_pending_seek_ = std::clamp(progress, qreal(0), qreal(1));
        }
        gif_playback_->set_animated(playing);
        if (!playing && progress == -2) {
            video_show_progress_ = false;
            gif_playback_->stop_video_note();
            video_pending_seek_ = 0;
            video_position_ = 0;
        }
        update();
    }
    void set_voice_playback(bool playing, qint64 position, qint64 duration, bool loading) {
        voice_playing_ = playing;
        voice_position_ = position;
        voice_duration_ = duration;
        voice_loading_ = loading;
        setProperty("templateVoicePlaying", playing);
        setProperty("templateVoicePosition", QVariant::fromValue<qlonglong>(position));
        setProperty("templateVoiceLoading", loading);
        update();
    }
    void present_sticker(QImage image, QString error) {
        frame_ = std::move(image);
        error_ = std::move(error);
        update();
    }
    QImage sticker_frame() const { return frame_; }
    void clear_gif() {
        gif_playback_->clear();
        photo_fetch_.clear();
        photo_requested_ = false;
        if (message_.photo) {
            frame_ = {};
            update();
        }
        gif_manual_.reset();
        gif_size_bytes_ = 0;
    }
    void update_gif_animation() {
        if (message_.video_note) {
            gif_playback_->set_animated(video_requested_);
            return;
        }
        const QPointer<TemplateBubble> life(this);
        const auto history = history_;
        const auto policy = history ? history->gifAnimationAllowed : std::function<bool(std::size_t)>();
        const bool allowed = !policy || policy(gif_size_bytes_);
        if (life && history) {
            gif_animation_allowed_ = allowed;
            gif_playback_->set_animated(gif_manual_.value_or(allowed));
        }
    }
    void sync_media(const animation::StickerPlaybackScope& scope, bool visible,
                  std::function<bool()> scope_current) {
        if ((!message_.gif && !message_.photo && !message_.video_note) || !visible) {
            gif_playback_->clear(true);
            photo_fetch_.clear();
            photo_requested_ = false;
            return;
        }
        const auto gif = message_.gif;
        const auto photo = message_.photo;
        const auto video_note = message_.video_note;
        const auto id = message_.id;
        const QPointer<TemplateBubble> life(this);
        const auto history = history_;
        update_gif_animation();
        if (!life || !history || message_.id != id || message_.gif != gif || message_.photo != photo
                || message_.video_note != video_note) {
            return;
        }
        auto invalid_reason = [life, history, id, gif, photo, video_note,
                scope_current = std::move(scope_current)]() -> QString {
            if (!life || !history || (scope_current && !scope_current())) {
                return "context";
            }
            if (!life || !history || life->message_.id != id || life->message_.gif != gif
                || life->message_.photo != photo || life->message_.video_note != video_note) {
                return "message";
            }
            const auto* modal = QApplication::activeModalWidget();
            return history->isVisible() && (!modal || modal == history->window())
                && QRect(life->visibility_bubble()->mapTo(history->viewport(), QPoint()), life->visibility_bubble()->size())
                .intersects(history->viewport()->rect()) ? QString() : QString("viewport");
        };
        if (video_note) {
            gif_playback_->load_video_note(*video_note, [provider = scope.backend, video_note] {
                return provider ? provider->fetch_attachment(video_note->attachment.attachment_id)
                    : backend::AttachmentFetchResult{};
            }, std::move(invalid_reason), video_requested_);
            if (!life || life->message_.id != id || life->message_.video_note != video_note) {
                return;
            }
            // The first seek can precede the poster fetch and its typed metadata.
            if (video_pending_seek_ >= 0) {
                const auto position = qint64(video_pending_seek_ * video_note->duration_ms);
                video_pending_seek_ = -1;
                gif_playback_->seek(position);
            }
            return;
        }
        if (photo) {
            const auto reason = invalid_reason();
            if (!life) {
                return;
            }
            if (reason.isEmpty() && !photo_requested_ && frame_.isNull()) {
                photo_requested_ = true;
                setProperty("templatePhotoState", "loading");
                if (!life) {
                    return;
                }
                photo_fetch_.load([provider = scope.backend, photo] {
                    return provider ? provider->fetch_attachment(photo->attachment_id) : backend::AttachmentFetchResult{};
                }, [life, photo, invalid_reason](backend::AttachmentFetchResult result) {
                    if (!invalid_reason().isEmpty() || !life) {
                        return;
                    }
                    life->accept_photo(*photo, std::move(result));
                });
            }
            return;
        }
        gif_playback_->load(*gif, [provider = scope.backend, gif] {
            return provider ? provider->fetch_attachment(gif->attachment_id) : backend::AttachmentFetchResult{};
        }, std::move(invalid_reason), gif_manual_.value_or(gif_animation_allowed_));
    }
    void accept_photo(const media::PhotoItem& photo, backend::AttachmentFetchResult result) {
        const QPointer<TemplateBubble> life(this);
        frame_ = decode_owned_photo(photo, result, QSize(430, 430));
        error_ = frame_.isNull() ? QString("Photo is unavailable.") : QString();
        setProperty("templatePhotoState", frame_.isNull() ? "failed" : "ready");
        if (!life) {
            return;
        }
        update();
        if (layoutChanged) {
            layoutChanged();
        }
    }
    void set_photo_group(QVector<QPointer<TemplateBubble>> members) {
        group_members_ = std::move(members);
        QVector<QString> captions;
        for (const auto& member : group_members_) {
            captions.push_back(member ? member->message_.body.text : QString());
        }
        const int caption = native_photo_group_caption(captions);
        group_body_ = caption >= 0 ? group_members_[caption]->message_.body : NativeRichTextState{};
        body_->setMessageState(group_members_.isEmpty() ? message_.body : group_body_, true);
        body_->setVisible(group_members_.isEmpty() ? !message_.body.text.isEmpty() : !group_body_.text.isEmpty());
        setProperty("templatePhotoGroupCount", group_members_.size());
    }
    TemplateBubble* visibility_bubble() const {
        return group_leader_ ? group_leader_.data() : const_cast<TemplateBubble*>(this);
    }
    QString photo_id_at(QPoint point) const {
        const int index = native_photo_group_hit(group_tiles_, point);
        return index >= 0 && group_members_.value(index) ? group_members_[index]->message_.id : message_.id;
    }
    void set_group_leader(TemplateBubble* leader) { group_leader_ = leader; }
    void setGrouping(bool previous,bool next){previous_=previous;next_=next;update();}
    void setSelected(bool value){selected_=value;setProperty("templateMessageSelected",value);update();if(group_leader_)group_leader_->update();}
    QSize fittedSize(int available){
        if (!group_members_.isEmpty()) {
            QVector<QSize> sizes;
            for (const auto& member : group_members_) {
                sizes.push_back(member && member->message_.photo
                    ? QSize(member->message_.photo->width, member->message_.photo->height) : QSize(4, 3));
            }
            const auto layout = native_photo_group_layout(sizes, std::max(1, available - 12));
            group_tiles_ = layout.tiles;
            gif_rect_ = QRect(QPoint(), layout.size);
            setProperty("templatePhotoGroupTiles", QVariant::fromValue(group_tiles_));
            const auto text = group_body_.text.isEmpty() ? QSize(0, 22)
                : fitted_text(layout.size.width() + 12, layout.size.height());
            return QSize(layout.size.width() + 12, layout.size.height() + text.height());
        }
        if (message_.video_note) {
            const int side = std::max(1, std::min(224, available - 12));
            gif_rect_ = QRect(0, 0, side, side);
            setProperty("templateVideoNoteRect", gif_rect_);
            return QSize(side + 12, side + 22);
        }
        if (message_.voice) {
            const int width = std::max(1, std::min(300, available));
            file_rect_ = QRect(11, 8, std::max(1, width - 28), 44);
            return QSize(width, 74);
        }
        if (message_.file) {
            const int width = std::max(1, std::min(430, available));
            file_rect_ = QRect(11, 8, std::max(1, width - 28), 44);
            if (message_.body.text.isEmpty()) {
                return QSize(width, 74);
            }
            const auto text = fitted_text(width, 52);
            return QSize(width, 52 + text.height());
        }
        if (message_.sticker) {
            const auto& document = message_.sticker->document;
            const int side = std::max(1, std::min(224, available - 12));
            QSize size(document.width, document.height);
            if (size.width() > side || size.height() > side) {
                size.scale(side, side, Qt::KeepAspectRatio);
            }
            return size + QSize(12, 22);
        }
        if (message_.gif || message_.photo) {
            const int side = std::max(1, std::min(message_.photo ? 430 : 224, available - 12));
            QSize size = message_.photo ? QSize(message_.photo->width, message_.photo->height)
                : QSize(message_.gif->document.width, message_.gif->document.height);
            if (size.isEmpty()) {
                size = frame_.isNull() ? QSize(4, 3) : frame_.size();
            }
            size.scale(side, side, Qt::KeepAspectRatio);
            const int media_width = message_.photo ? size.width() : side;
            const bool caption = !message_.body.text.isEmpty();
            gif_rect_ = QRect(caption ? 6 : 0, 0, media_width, size.height());
            if (!caption) {
                return QSize(media_width + 12, size.height() + 22);
            }
            const auto text = fitted_text(media_width + 12, size.height());
            return QSize(media_width + 12, size.height() + text.height());
        }
        return fitted_text(available, 0);
    }
    QSize fitted_text(int available, int offset_y) {
        // Source430 includes the11px horizontal padding on both sides.
        const int maximum = std::max(1, std::min(430, available) - 22);
        body_->resize(maximum, body_->height());
        (void)body_->document()->documentLayout()->documentSize();
        int content = std::clamp(qCeil(body_->document()->idealWidth()), std::min(32, maximum), maximum);
        const auto* document = body_->document();
        const auto last = document->lastBlock();
        const bool plain_last = last.blockFormat().leftMargin() == 0;
        const int skip = 28; // msgDateSpace12 + Shortcut state18 - delta.x2.
        if (document->blockCount() == 1 && message_.body.blocks.empty()) {
            if (content + skip <= maximum) {
                content += skip;
            }
        }
        body_->resize(content, body_->height());
        (void)document->documentLayout()->documentSize();
        const auto last_layout = document->lastBlock().layout();
        const auto line = last_layout && last_layout->lineCount()
            ? last_layout->lineAt(last_layout->lineCount() - 1) : QTextLine();
        const bool fits = plain_last && line.isValid() && line.naturalTextWidth() + skip <= content;
        QFont date_font("Open Sans");
        date_font.setPixelSize(13);
        const int footer = fits ? 0 : std::max(0, QFontMetrics(date_font).height() - 5);
        const int text_height = body_->heightForWidth(content);
        body_->setGeometry(11, 8 + offset_y, content, text_height);
        setProperty("templateFooterWidth", 18);
        setProperty("templateFooterHeight", footer);
        setProperty("templateBodyGeometry", body_->geometry());
        return QSize(content + 22, text_height + 16 + footer);
    }
    std::function<void()> layoutChanged;
protected:
    bool eventFilter(QObject* watched,QEvent* event)override{
        if(watched==body_->viewport()&&selectionMouseEvent(event))return true;
        if(watched==body_->viewport()&&event->type()==QEvent::Wheel&&history_){
            // The fixed-height text document has no scroll range of its own.
            // Preserve touchpad phases/deltas and let the enclosing history
            // handle wheel scrolling instead of losing it in QTextEdit.
            return forwardTemplateWheel(history_,body_->viewport(),static_cast<QWheelEvent*>(event));
        }
        return QWidget::eventFilter(watched,event);
    }
    void paintEvent(QPaintEvent*)override{
        QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);painter.setRenderHint(QPainter::TextAntialiasing);
        if (!group_members_.isEmpty()) {
            if (!group_body_.text.isEmpty()) {
                paint_bubble(painter, QRect(0, 0, width() - 6, height() - 1));
            }
            QVector<QImage> frames;
            QVector<bool> selected;
            for (const auto& member : group_members_) {
                frames.push_back(member ? member->frame_ : QImage());
                selected.push_back(member && member->selected_);
            }
            painter.save();
            QPainterPath clip;
            clip.addRoundedRect(QRectF(gif_rect_), 12, 12);
            painter.setClipPath(clip);
            paint_native_photo_group(painter, group_tiles_, frames, selected, QColor(53, 140, 212, 76));
            painter.restore();
            paintNativeShortcutSent(painter, QPoint(width() - 30, height() - 19),
                design::native_message_color(design::NativeMessageColor::OutgoingCheck));
            return;
        }
        if (message_.voice) {
            paint_bubble(painter, QRect(0, 0, std::max(1, width() - 6), std::max(1, height() - 1)));
            const auto accent = QColor(design::native_settings_colors().own_meta);
            const QRect circle(file_rect_.left(), file_rect_.top(), 44, 44);
            painter.setPen(Qt::NoPen);
            painter.setBrush(accent);
            painter.drawEllipse(circle);
            paint_native_audio_play_icon(painter, circle, voice_playing_);
            const int left = circle.right() + 11;
            const auto duration = voice_duration_ > 0 ? voice_duration_ : message_.voice->duration_ms;
            paint_native_voice_waveform(painter, QRect(left, file_rect_.top() + 12,
                std::max(0, file_rect_.right() - left - 2), 3),
                duration > 0 ? qreal(voice_position_) / duration : 0, accent);
            const auto seconds = (voice_playing_ || voice_position_ > 0 ? voice_position_ : duration) / 1000;
            QFont font("Open Sans");
            font.setPixelSize(13);
            painter.setFont(font);
            painter.setPen(accent);
            painter.drawText(QRect(left, file_rect_.top() + 26, std::max(0, file_rect_.right() - left), 18),
                Qt::AlignLeft | Qt::AlignTop, voice_loading_ ? QString("Loading...")
                    : QString("%1:%2").arg(seconds / 60).arg(seconds % 60, 2, 10, QLatin1Char('0')));
            paintNativeShortcutSent(painter, QPoint(width() - 30, height() - 19),
                design::native_message_color(design::NativeMessageColor::OutgoingCheck));
            return;
        }
        if (message_.file) {
            paint_bubble(painter, QRect(0, 0, std::max(1, width() - 6), std::max(1, height() - 1)));
            const QRect circle(file_rect_.left(), file_rect_.top(), 44, 44);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(design::native_settings_colors().own_meta));
            painter.drawEllipse(circle);
            paint_native_file_icon(painter, circle, false);
            const int left = circle.right() + 12;
            const int available = std::max(0, file_rect_.right() - left);
            QFont font("Open Sans");
            font.setPixelSize(13);
            font.setWeight(QFont::DemiBold);
            painter.setFont(font);
            painter.setPen(QColor(design::active_theme().own_bubble_text));
            painter.drawText(QRect(left, file_rect_.top() + 4, available, 20), Qt::AlignLeft | Qt::AlignTop,
                native_document_elided_name(QString::fromStdString(message_.file->filename), available, font));
            font.setWeight(QFont::Normal);
            painter.setFont(font);
            painter.setPen(QColor(design::native_settings_colors().own_meta));
            painter.drawText(QRect(left, file_rect_.top() + 26, available, 18), Qt::AlignLeft | Qt::AlignTop,
                native_media_file_size(message_.file->size_bytes));
            paintNativeShortcutSent(painter, QPoint(width() - 30, height() - 19),
                design::native_message_color(design::NativeMessageColor::OutgoingCheck));
            return;
        }
        if (message_.video_note) {
            painter.save();
            QPainterPath clip;
            clip.addEllipse(gif_rect_);
            painter.setClipPath(clip);
            painter.fillRect(gif_rect_, QColor("#17191c"));
            if (!frame_.isNull()) {
                painter.drawImage(gif_rect_, frame_);
            }
            if (!video_playing_) {
                const QRect control(gif_rect_.center() - QPoint(20, 20), QSize(40, 40));
                painter.setBrush(QColor(0, 0, 0, 100));
                painter.setPen(Qt::NoPen);
                painter.drawEllipse(control);
                paint_native_audio_play_icon(painter, control, false);
            }
            if (!error_.isEmpty()) {
                painter.fillRect(gif_rect_, QColor(0, 0, 0, 155));
                painter.setPen(Qt::white);
                painter.drawText(gif_rect_.adjusted(24, 24, -24, -24),
                    Qt::AlignCenter | Qt::TextWordWrap, error_ + "\nClick to retry");
            }
            painter.restore();
            painter.setPen(QPen(QColor(design::native_settings_colors().own_meta), 3));
            const auto progress = video_show_progress_
                ? qreal(video_position_) / message_.video_note->duration_ms : 0;
            painter.drawArc(gif_rect_.adjusted(2, 2, -2, -2), 90 * 16, -qRound(progress * 360 * 16));
            const auto seconds = (video_show_progress_ && (video_playing_ || video_position_ > 0)
                ? video_position_ : message_.video_note->duration_ms) / 1000;
            const auto stamp = QString("%1:%2").arg(seconds / 60)
                .arg(seconds % 60, 2, 10, QLatin1Char('0'));
            QFont font("Open Sans");
            font.setPixelSize(13);
            painter.setFont(font);
            const QRect duration(4, gif_rect_.bottom() + 2,
                QFontMetrics(font).horizontalAdvance(stamp) + 12, 20);
            painter.setPen(Qt::NoPen);
            painter.setBrush(native_theme_color("msgServiceBg", QColor(90, 120, 80, 150)));
            painter.drawRoundedRect(duration, 10, 10);
            painter.setPen(native_theme_color("msgServiceFg", Qt::white));
            painter.drawText(duration, Qt::AlignCenter, stamp);
            paintNativeShortcutSent(painter, QPoint(width() - 30, height() - 19),
                design::native_message_color(design::NativeMessageColor::OutgoingCheck));
            return;
        }
        if (message_.gif || message_.photo) {
            const QRect bubble(0, 0, std::max(1, width() - 6), std::max(1, height() - 1));
            if (!message_.body.text.isEmpty()) {
                paint_bubble(painter, bubble);
            } else if (selected_) {
                painter.fillRect(rect(), native_theme_color("msgOutBgSelected", QColor("#b7dbdb")));
            }
            if (!frame_.isNull()) {
                auto size = frame_.size();
                size.scale(gif_rect_.size(), Qt::KeepAspectRatio);
                const auto position = gif_rect_.center() - QPoint(size.width() / 2, size.height() / 2);
                painter.drawImage(QRect(position, size), frame_);
            } else {
                painter.setPen(QColor(design::active_theme().text_secondary));
                painter.drawText(gif_rect_, Qt::AlignCenter | Qt::TextWordWrap,
                    error_.isEmpty() ? (message_.photo ? "Loading photo..." : "Loading GIF...") : error_);
            }
            paintNativeShortcutSent(painter, QPoint(width() - 30, height() - 19),
                design::native_message_color(design::NativeMessageColor::OutgoingCheck));
            return;
        }
        if (message_.sticker) {
            const QRect media(0, 0, std::max(1, width() - 18), std::max(1, height() - 23));
            if (selected_) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(native_theme_color("msgOutBgSelected", QColor("#b7dbdb")));
                painter.drawRoundedRect(rect(), 10, 10);
            }
            if (!frame_.isNull()) {
                painter.drawImage(media, frame_);
            } else {
                painter.setPen(QColor(design::active_theme().text_secondary));
                painter.drawText(media, Qt::AlignCenter | Qt::TextWordWrap,
                    error_.isEmpty() ? "Loading sticker..." : error_);
            }
            paintNativeShortcutSent(painter, QPoint(width() - 30, height() - 19),
                design::native_message_color(design::NativeMessageColor::OutgoingCheck));
            return;
        }
        const QRect bubble(0,0,std::max(1,width()-6),std::max(1,height()-1));
        paint_bubble(painter, bubble);
        const int right=bubble.x()+bubble.width()-9,bottom=bubble.y()+bubble.height()-3;
        paintNativeShortcutSent(painter,QPoint(right-15,bottom-15),selected_?native_theme_color("msgOutSentIconSelected",design::native_message_color(design::NativeMessageColor::OutgoingCheck)):design::native_message_color(design::NativeMessageColor::OutgoingCheck));
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (selectionMouseEvent(event)) {
            return;
        }
        if (!group_members_.isEmpty() && event->button() == Qt::LeftButton
                && gif_rect_.contains(event->position().toPoint()) && valid()) {
            const auto callback = history_->photoOpenRequested;
            if (callback) {
                event->accept();
                callback(photo_id_at(event->position().toPoint()));
                return;
            }
        }
        if (message_.video_note && event->button() == Qt::LeftButton
                && gif_rect_.contains(event->position().toPoint()) && valid()) {
            const auto delta = event->position() - QPointF(gif_rect_.center());
            const auto radius = gif_rect_.width() / 2.0;
            const auto distance = std::hypot(delta.x(), delta.y());
            qreal progress = -1;
            if (distance >= radius - 16 && distance <= radius) {
                progress = (std::atan2(delta.y(), delta.x()) + (std::numbers::pi / 2)) / (2 * std::numbers::pi);
                if (progress < 0) {
                    progress += 1;
                }
            }
            const auto callback = history_->video_note_playback_requested;
            if (callback) {
                event->accept();
                callback(message_.id, progress);
                return;
            }
        }
        if (message_.voice && event->button() == Qt::LeftButton
                && file_rect_.contains(event->position().toPoint()) && valid()) {
            const auto callback = history_->voice_playback_requested;
            const auto id = message_.id;
            const auto left = file_rect_.left() + 44 + 11;
            const auto progress = event->position().x() < left ? qreal(-1)
                : std::clamp((event->position().x() - left) / std::max(1, file_rect_.right() - left - 2), qreal(0), qreal(1));
            if (callback) {
                event->accept();
                callback(id, progress);
                return;
            }
        }
        if (message_.photo && event->button() == Qt::LeftButton
            && gif_rect_.contains(event->position().toPoint()) && valid()) {
            const auto callback = history_->photoOpenRequested;
            const auto id = message_.id;
            if (callback) {
                event->accept();
                callback(id);
                return;
            }
        }
        if (message_.file && event->button() == Qt::LeftButton && file_rect_.contains(event->position().toPoint())
            && valid()) {
            const auto callback = history_->fileSaveRequested;
            const auto id = message_.id;
            if (callback) {
                event->accept();
                callback(id);
                return;
            }
        }
        if (message_.gif && event->button() == Qt::LeftButton && gif_rect_.contains(event->position().toPoint())) {
            const QPointer<TemplateBubble> life(this);
            if (!valid() || !life) {
                return;
            }
            gif_manual_ = !gif_manual_.value_or(gif_animation_allowed_);
            gif_playback_->set_animated(*gif_manual_);
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent* event)override{if(!selectionMouseEvent(event))QWidget::mouseReleaseEvent(event);}
    void contextMenuEvent(QContextMenuEvent* event)override{showContextMenu(event->globalPos());event->accept();}
private:
    void paint_bubble(QPainter& painter, const QRect& bubble) {
        const auto& theme = design::active_theme();
        QLinearGradient gradient(bubble.topLeft(), bubble.bottomLeft());
        gradient.setColorAt(0, selected_ ? native_theme_color("msgOutBgSelected", QColor("#b7dbdb"))
            : QColor(theme.own_bubble_top));
        gradient.setColorAt(1, selected_ ? native_theme_color("msgOutBgSelected", QColor("#b7dbdb"))
            : QColor(theme.own_bubble_bottom));
        paintNativeMessageBubble(painter, bubble, true, previous_, next_, !next_, gradient);
    }
    bool selectionMouseEvent(QEvent* event){
        if(event->type()!=QEvent::MouseButtonPress&&event->type()!=QEvent::MouseButtonRelease&&event->type()!=QEvent::MouseButtonDblClick)return false;
        auto* mouse=static_cast<QMouseEvent*>(event);if(mouse->button()!=Qt::LeftButton)return false;
        if(event->type()==QEvent::MouseButtonRelease&&selectionGesture_){selectionGesture_=false;mouse->accept();return true;}
        if(!history_||history_->selectedMessageIds().isEmpty())return false;
        mouse->accept();
        if(event->type()==QEvent::MouseButtonPress){selectionGesture_=true;const auto id=photo_id_at(mapFromGlobal(mouse->globalPosition().toPoint()));history_->setMessageSelected(id,!history_->selectedMessageIds().contains(id));}
        return true;
    }
    bool valid()const{
        if(!history_||!isEnabled())return false;
        const QPointer<const TemplateBubble> self(this);const auto history=history_;
        const auto check=history->contextValid;const bool allowed=!check||check();
        return self&&history&&allowed;
    }
    void showContextMenu(QPoint point){
        if(!valid())return;const auto callback=history_->messageContextMenuRequested;const auto id=photo_id_at(mapFromGlobal(point));
        if(callback)callback(id,point);
    }
    QPointer<NativeTemplateHistory> history_;
    NativeRichMessageBody* body_;
    NativeTemplateMessage message_;
    QVector<QPointer<TemplateBubble>> group_members_;
    QPointer<TemplateBubble> group_leader_;
    QVector<QRect> group_tiles_;
    NativeRichTextState group_body_;
    QRect file_rect_;
    bool voice_playing_ = false;
    bool voice_loading_ = false;
    bool video_requested_ = false;
    bool video_show_progress_ = false;
    bool video_playing_ = false;
    qint64 video_position_ = 0;
    qreal video_pending_seek_ = -1;
    int video_frames_ = 0;
    qint64 voice_position_ = 0;
    qint64 voice_duration_ = 0;
    QImage frame_;
    QString error_;
    std::unique_ptr<NativeGifPlayback> gif_playback_;
    NativeAttachmentFetch photo_fetch_;
    bool photo_requested_ = false;
    QRect gif_rect_;
    std::optional<bool> gif_manual_;
    std::size_t gif_size_bytes_ = 0;
    bool gif_animation_allowed_ = true;
    bool previous_=false,next_=false,selected_=false,selectionGesture_=false;
};

class TemplateCanvas final:public QWidget {
public:
    explicit TemplateCanvas(QScrollArea* area):area_(area){setObjectName("templateHistoryCanvas");}
protected:
    void paintEvent(QPaintEvent* event)override{
        const auto variant=design::active_theme_variant();const bool dark=variant==design::ThemeVariant::Tinted||variant==design::ThemeVariant::Night;
        QPainter painter(this);const QRect viewport(0,area_->verticalScrollBar()->value(),area_->viewport()->width(),area_->viewport()->height());
        desktop_assets::paint_native_wallpaper(painter,viewport,event->rect(),dark,QColor(design::active_theme().app_background));
    }
private:
    QScrollArea* area_;
};

class HistoryNavigationEvents final:public QObject {
public:
    explicit HistoryNavigationEvents(QObject* parent):QObject(parent){}
    std::function<void()> directionChanged;
    std::function<bool(QObject*,QWheelEvent*)> wheel;
protected:
    bool eventFilter(QObject* watched,QEvent* event)override{
        if(event->type()==QEvent::LayoutDirectionChange&&directionChanged)directionChanged();
        if(event->type()==QEvent::Wheel&&wheel)return wheel(watched,static_cast<QWheelEvent*>(event));
        return false;
    }
};

} // namespace

struct NativeTemplateHistory::Impl {
    explicit Impl(NativeTemplateHistory* owner):owner(owner),canvas(new TemplateCanvas(owner)) {
        playback = new animation::StickerPlayback({
            [this](const auto& expected, const auto& item) {
                const QPointer<NativeTemplateHistory> life(this->owner);
                const auto check = this->owner->contextValid;
                if (check && !check()) {
                    return false;
                }
                if (!life || closing || expected != sticker_scope) {
                    return false;
                }
                return std::any_of(messages.begin(), messages.end(), [&](const auto& message) {
                    return message.sticker && message.id.toStdString() == item.message
                        && message.sticker->attachment_id == item.attachment
                        && message.sticker->document == item.document;
                });
            },
            [this](const auto& item, QImage image, QString error) {
                if (auto* bubble = bubbles.value(QString::fromStdString(item.message), nullptr)) {
                    bubble->present_sticker(std::move(image), std::move(error));
                }
            }}, owner, 20); // A tall viewport can show the entire shortcut at once.
        playback_watch.setInterval(100);
        QObject::connect(&playback_watch, &QTimer::timeout, owner, [this] { sync_stickers(); });
        playback_watch.start();
    }
    void sync_stickers() {
        if (closing) {
            return;
        }
        const QPointer<NativeTemplateHistory> life(owner);
        const auto check = owner->contextValid;
        const bool valid = !check || check();
        if (!life) {
            return;
        }
        const auto scope = sticker_scope;
        const auto scope_current = [life, scope] {
            if (!life || scope != life->impl_->sticker_scope) {
                return false;
            }
            const auto context = life->contextValid;
            const bool current = !context || context();
            return life && current && scope.backend && scope.backend->user_id() == scope.actor;
        };
        std::vector<animation::StickerPlaybackItem> visible;
        const auto* modal = QApplication::activeModalWidget();
        const bool uncovered = !modal || modal == owner->window();
        const auto snapshot = messages;
        for (const auto& message : snapshot) {
            auto* bubble = bubbles.value(message.id, nullptr);
            if (!bubble || (!message.gif && !message.photo && !message.video_note)) {
                continue;
            }
            if (!valid) {
                bubble->clear_gif();
            } else {
                const bool shown = owner->isVisible() && uncovered && QRect(bubble->visibility_bubble()->mapTo(owner->viewport(), QPoint()),
                    bubble->visibility_bubble()->size()).intersects(owner->viewport()->rect());
                bubble->sync_media(scope, shown, scope_current);
            }
            if (!life) {
                return;
            }
        }
        if (valid && owner->isVisible()) {
            for (const auto& message : messages) {
                const auto* bubble = bubbles.value(message.id, nullptr);
                if (message.sticker && bubble && QRect(bubble->mapTo(owner->viewport(), QPoint()),
                        bubble->size()).intersects(owner->viewport()->rect())) {
                    const auto& sticker = *message.sticker;
                    const auto size = QSize(bubble->width() - 18, bubble->height() - 23)
                        * owner->devicePixelRatioF();
                    visible.push_back({message.id.toStdString(), sticker.attachment_id,
                        sticker.mime_type, sticker.document, size});
                }
            }
        }
        playback->synchronize(sticker_scope, std::move(visible), valid && owner->isVisible()
            && uncovered,
            native_animation_allowed(NativeAnimationCategory::StickersChat), true);
    }
    void positionDown(qreal progress){
        if(closing||!down)return;
        const auto bounds=owner->viewport()->rect();
        const auto position=QStyle::visualRect(owner->layoutDirection(),bounds,
            QRect(bounds.width()-64,bounds.height()-qRound(72*progress),52,62));
        down->move(position.topLeft());down->raise();
    }
    void updateDown(bool animated=true){
        if(closing||!down)return;
        const auto* scroll=owner->verticalScrollBar();
        setNativeHistoryDownShown(down,!messages.isEmpty()&&scroll->maximum()-scroll->value()>480,animated);
    }
    void updateBar(){
        if(closing||!bar)return;
        const auto bounds=owner->viewport()->rect();
        bar->trackColor=native_theme_color("scrollBg",QColor(0,0,0,26));
        bar->trackOverColor=native_theme_color("scrollBgOver",QColor(0,0,0,44));
        bar->thumbColor=native_theme_color("scrollBarBg",QColor(0,0,0,83));
        bar->thumbOverColor=native_theme_color("scrollBarBgOver",QColor(0,0,0,122));
        bar->setGeometry(QStyle::visualRect(owner->layoutDirection(),bounds,QRect(bounds.width()-10,3,10,std::max(0,bounds.height()-6))));
        const int from=owner->verticalScrollBar()->value();
        bar->setScrollState({canvas->height(),from,from+bounds.height()});bar->raise();
    }
    void scrollFromBar(int top){
        const QPointer<NativeTemplateHistory> guard(owner);const auto check=owner->contextValid;
        if(check&&!check())return;
        if(guard)guard->verticalScrollBar()->setValue(top);
    }
    void activateDown(){
        const QPointer<NativeTemplateHistory> guard(owner);
        const auto check=owner->contextValid;
        if(check&&!check())return;
        if(!guard)return;
        guard->impl_->followBottom=true;
        guard->verticalScrollBar()->setValue(guard->verticalScrollBar()->maximum());
        guard->impl_->updateDown();
    }
    void requestLayout(){
        if(closing||pending)return;pending=true;
        QTimer::singleShot(0,owner,[this]{pending=false;if(!closing)layout();});
    }
    void layout(){
        if(closing||layingOut)return;const QScopedValueRollback guard(layingOut,true);
        auto* scroll=owner->verticalScrollBar();const int oldValue=scroll->value();const bool follow=followBottom;
        const int width=std::max(1,owner->viewport()->width());const int available=std::max(1,width-32);
        QVector<QSize> sizes;int total=0;
        for(int i=0;i<messages.size();++i){
            auto* bubble=bubbles.value(messages[i].id);
            if (bubble->visibility_bubble() != bubble) {
                sizes.push_back({});
                continue;
            }
            bubble->setGrouping(i>0,i+1<messages.size());
            const auto size=bubble->fittedSize(available);sizes.push_back(size);
            total+=size.height()+1+(i?0:6);
        }
        total+=2;const int height=std::max(total,owner->viewport()->height());
        canvas->setMinimumSize(width,height);canvas->resize(width,height);
        int y=std::max(0,height-total);
        for(int i=0;i<messages.size();++i){
            auto* bubble=bubbles.value(messages[i].id);
            if (bubble->visibility_bubble() != bubble) {
                bubble->hide();
                continue;
            }
            y+=(i?0:6);const auto size=sizes[i];
            // Six extra pixels contain the source tail; one contains shadow.
            bubble->setGeometry(std::max(0,width-16-size.width()),y,size.width()+6,size.height()+1);
            bubble->show();y+=size.height()+1;
        }
        scroll->setValue(follow?scroll->maximum():std::min(oldValue,scroll->maximum()));canvas->update();updateDown();updateBar();
    }
    NativeTemplateHistory* owner;
    TemplateCanvas* canvas;
    QAbstractButton* down=nullptr;
    NativeCaptionScrollBar* bar=nullptr;
    QVector<NativeTemplateMessage> messages;
    QHash<QString,TemplateBubble*> bubbles;
    QSet<QString> selected;
    bool pending=false,layingOut=false,closing=false,followBottom=true;
    animation::StickerPlayback* playback = nullptr;
    animation::StickerPlaybackScope sticker_scope;
    QTimer playback_watch;
};

NativeTemplateHistory::NativeTemplateHistory(QWidget* parent):QScrollArea(parent),impl_(std::make_unique<Impl>(this)){
    setObjectName("nativeTemplateHistory");setFrameShape(QFrame::NoFrame);setMinimumWidth(0);
    setStyleSheet("QScrollArea#nativeTemplateHistory {background:transparent;border:none;} QWidget#templateHistoryCanvas, QWidget#templateMessageBubble {background:transparent;}");
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setWidget(impl_->canvas);viewport()->setAutoFillBackground(false);
    impl_->down=createNativeHistoryDownButton(viewport(),[this](qreal progress){impl_->positionDown(progress);});
    impl_->down->setObjectName("templateHistoryJumpDown");
    connect(impl_->down,&QAbstractButton::clicked,this,[this]{impl_->activateDown();});
    impl_->bar=new NativeCaptionScrollBar(viewport());impl_->bar->setScrollAreaStyle();
    impl_->bar->setObjectName("templateHistoryScrollBar");impl_->bar->setAccessibleName("Scroll quick reply messages");
    impl_->bar->animationAllowed=[]{return native_animation_allowed(NativeAnimationCategory::Interface);};
    impl_->bar->scrollTo=[this](int top){impl_->scrollFromBar(top);};
    auto* navigationEvents=new HistoryNavigationEvents(this);
    navigationEvents->directionChanged=[this]{impl_->updateDown(false);impl_->updateBar();};installEventFilter(navigationEvents);
    navigationEvents->wheel=[this](QObject* watched,QWheelEvent* wheel){
        if(watched!=impl_->bar)return false;
        const QPointer<NativeTemplateHistory> guard(this);const auto check=contextValid;
        if(check&&!check()){wheel->accept();return true;}
        if(!guard){wheel->accept();return true;}
        return forwardTemplateWheel(guard,guard->impl_->bar,wheel);
    };
    impl_->bar->installEventFilter(navigationEvents);
    connect(verticalScrollBar(),&QScrollBar::valueChanged,this,[this](int value){
        if(impl_->closing)return;
        if(!impl_->layingOut)impl_->followBottom=value>=verticalScrollBar()->maximum()-2;
        impl_->canvas->update();impl_->updateDown();impl_->updateBar();
    });
    // Hidden stack pages can receive their range only after first show. Keep
    // the prior reader intent instead of treating that late range as a scroll.
    connect(verticalScrollBar(),&QScrollBar::rangeChanged,this,[this]{if(!impl_->closing&&!impl_->layingOut)impl_->requestLayout();});
}
NativeTemplateHistory::~NativeTemplateHistory(){
    impl_->closing=true;disconnect(verticalScrollBar(),nullptr,this,nullptr);
    impl_->playback_watch.stop();
    impl_->playback->clear();
    delete impl_->playback;
    impl_->playback = nullptr;
    impl_->bar->stop();impl_->bar->scrollTo={};impl_->bar->animationAllowed={};delete impl_->bar;impl_->bar=nullptr;
    delete impl_->down;impl_->down=nullptr;delete takeWidget();
}
bool NativeTemplateHistory::setMessages(QVector<NativeTemplateMessage> messages){
    for (const auto& message : messages) {
        const int count = int(bool(message.sticker)) + int(bool(message.gif))
            + int(bool(message.photo)) + int(bool(message.file)) + int(bool(message.voice))
            + int(bool(message.video_note));
        if (count > 1 || (message.sticker && !media::valid_sticker_item(*message.sticker))
            || (message.gif && !media::valid_gif_item(*message.gif))
            || (message.photo && !media::valid_photo_item(*message.photo))
            || (message.file && !media::valid_attachment_item(*message.file, backend::attachment_upload_max_bytes))
            || (message.voice && (!message.body.text.isEmpty()
                || !media::valid_voice_item(*message.voice, backend::attachment_upload_max_bytes)))
            || (message.video_note && (!message.body.text.isEmpty()
                || !media::valid_video_note_item(*message.video_note, backend::attachment_upload_max_bytes)))) {
            return false;
        }
    }
    if (!media::valid_media_groups(messages, [](const auto& message) { return message.photo.has_value(); })) {
        return false;
    }
    for (auto* bubble : impl_->bubbles) {
        bubble->set_group_leader(nullptr);
        bubble->set_photo_group({});
    }
    QSet<QString> ids;for(const auto& message:messages){if(message.id.isEmpty()||ids.contains(message.id))return false;ids.insert(message.id);}
    for(auto it=impl_->bubbles.begin();it!=impl_->bubbles.end();){
        if(!ids.contains(it.key())){delete it.value();it=impl_->bubbles.erase(it);}else ++it;
    }
    for(const auto& message:messages){
        auto*& bubble=impl_->bubbles[message.id];if(!bubble){bubble=new TemplateBubble(this,impl_->canvas);bubble->layoutChanged=[this]{impl_->requestLayout();};}
        bubble->setMessage(message);
    }
    for (int first = 0; first < messages.size();) {
        int end = first + 1;
        if (!messages[first].grouped_id.empty()) {
            while (end < messages.size() && messages[end].grouped_id == messages[first].grouped_id) {
                ++end;
            }
        }
        if (end - first >= 2) {
            auto* leader = impl_->bubbles.value(messages[first].id);
            QVector<QPointer<TemplateBubble>> members;
            for (int index = first; index < end; ++index) {
                auto* member = impl_->bubbles.value(messages[index].id);
                members.push_back(member);
                if (member != leader) {
                    member->set_group_leader(leader);
                }
            }
            leader->set_photo_group(std::move(members));
        }
        first = end;
    }
    const auto oldSelection=impl_->selected;impl_->selected.intersect(ids);
    impl_->messages=std::move(messages);impl_->layout();
    if(oldSelection!=impl_->selected){const auto callback=selectionChanged;if(callback)callback();}
    return true;
}
const QVector<NativeTemplateMessage>& NativeTemplateHistory::messages()const{return impl_->messages;}
void NativeTemplateHistory::set_video_note_playback(const QString& id, bool playing, qreal progress) {
    for (auto it = impl_->bubbles.begin(); it != impl_->bubbles.end(); ++it) {
        if (it.key() == id) {
            it.value()->set_video_note_playback(playing, progress);
        } else {
            it.value()->set_video_note_playback(false, -2);
        }
    }
    impl_->sync_stickers();
}
bool NativeTemplateHistory::video_note_requested(const QString& id) const {
    const auto* bubble = impl_->bubbles.value(id, nullptr);
    return bubble && bubble->video_note_requested();
}
void NativeTemplateHistory::set_voice_playback(const QString& id, bool playing, qint64 position,
                                              qint64 duration, bool loading) {
    for (auto it = impl_->bubbles.begin(); it != impl_->bubbles.end(); ++it) {
        const bool active = it.key() == id;
        it.value()->set_voice_playback(active && playing, active ? position : 0,
            active ? duration : 0, active && loading);
    }
}
void NativeTemplateHistory::set_sticker_scope(animation::StickerPlaybackScope scope) {
    set_media_scope(std::move(scope));
}
void NativeTemplateHistory::set_media_scope(animation::StickerPlaybackScope scope) {
    if (scope == impl_->sticker_scope) {
        return;
    }
    impl_->playback->clear();
    for (auto* bubble : impl_->bubbles) {
        bubble->clear_gif();
    }
    impl_->sticker_scope = std::move(scope);
    impl_->sync_stickers();
}
QImage NativeTemplateHistory::sticker_frame(const QString& id) const {
    return media_frame(id);
}
QImage NativeTemplateHistory::media_frame(const QString& id) const {
    const auto* bubble = impl_->bubbles.value(id, nullptr);
    return bubble ? bubble->sticker_frame() : QImage();
}
QStringList NativeTemplateHistory::selectedMessageIds()const{
    QStringList result;for(const auto& message:impl_->messages)if(impl_->selected.contains(message.id))result.push_back(message.id);return result;
}
bool NativeTemplateHistory::setMessageSelected(const QString& id,bool selected){
    const QPointer<NativeTemplateHistory> guard(this);const auto check=contextValid;
    if(check&&!check())return false;if(!guard)return false;
    auto* bubble=impl_->bubbles.value(id,nullptr);if(!bubble)return false;
    if(impl_->selected.contains(id)==selected)return true;
    if(selected)impl_->selected.insert(id);else impl_->selected.remove(id);
    bubble->setSelected(selected);const auto callback=selectionChanged;if(callback)callback();return true;
}
void NativeTemplateHistory::clearSelection(){
    if(impl_->selected.isEmpty())return;impl_->selected.clear();
    for(auto* bubble:impl_->bubbles)bubble->setSelected(false);
    const auto callback=selectionChanged;if(callback)callback();
}
void NativeTemplateHistory::resizeEvent(QResizeEvent* event){const QScopedValueRollback guard(impl_->layingOut,true);QScrollArea::resizeEvent(event);impl_->requestLayout();}
void NativeTemplateHistory::scrollContentsBy(int dx,int dy){QScrollArea::scrollContentsBy(dx,dy);if(impl_&&!impl_->closing){viewport()->update();impl_->canvas->update();}}

} // namespace telegram_like::client::app_desktop
