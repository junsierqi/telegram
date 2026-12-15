#pragma once

#include "app_desktop/desktop_rich_text.h"
#include "animation/sticker_playback.h"
#include "media/sticker_catalog.h"
#include "media/gif_catalog.h"
#include "media/photo_item.h"
#include "media/attachment_item.h"
#include <QScrollArea>
#include <cstddef>
#include <functional>
#include <memory>

namespace telegram_like::client::app_desktop {

// An ordered UI snapshot; IDs and text are supplied by the host. This is not a
// server contract, a persistence layer or an ordinary conversation store.
struct NativeTemplateMessage {
    QString id;
    NativeRichTextState body;
    std::optional<media::StickerItem> sticker;
    std::optional<media::GifItem> gif;
    std::optional<media::PhotoItem> photo;
    std::optional<media::AttachmentItem> file;
    std::optional<media::VoiceItem> voice;
    std::optional<media::VideoNoteItem> video_note;
    std::string grouped_id;
    bool operator==(const NativeTemplateMessage&)const=default;
};

class NativeTemplateHistory final:public QScrollArea {
public:
    explicit NativeTemplateHistory(QWidget* parent=nullptr);
    ~NativeTemplateHistory() override;
    bool setMessages(QVector<NativeTemplateMessage> messages);
    const QVector<NativeTemplateMessage>& messages()const;
    QStringList selectedMessageIds()const;
    bool setMessageSelected(const QString& id,bool selected);
    void clearSelection();
    void set_sticker_scope(animation::StickerPlaybackScope scope);
    void set_media_scope(animation::StickerPlaybackScope scope);
    QImage media_frame(const QString& id) const;
    QImage sticker_frame(const QString& id) const;
    void set_voice_playback(const QString& id, bool playing, qint64 position, qint64 duration, bool loading);
    void set_video_note_playback(const QString& id, bool playing, qreal progress = -1);
    bool video_note_requested(const QString& id) const;
    std::function<bool(std::size_t)> gifAnimationAllowed;
    std::function<bool()> contextValid;
    std::function<void()> selectionChanged;
    std::function<void(QString,QString)> linkActivated;
    std::function<void(QString,QPoint)> messageContextMenuRequested;
    std::function<void(QString)> fileSaveRequested;
    std::function<void(QString)> photoOpenRequested;
    std::function<void(QString, qreal)> voice_playback_requested;
    std::function<void(QString, qreal)> video_note_playback_requested;
protected:
    void resizeEvent(QResizeEvent* event) override;
    void scrollContentsBy(int dx,int dy) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace telegram_like::client::app_desktop
