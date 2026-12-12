#pragma once

#include "app_desktop/desktop_rich_text.h"
#include "animation/sticker_playback.h"
#include "media/sticker_catalog.h"
#include <QScrollArea>
#include <functional>
#include <memory>

namespace telegram_like::client::app_desktop {

// An ordered UI snapshot; IDs and text are supplied by the host. This is not a
// server contract, a persistence layer or an ordinary conversation store.
struct NativeTemplateMessage {
    QString id;
    NativeRichTextState body;
    std::optional<media::StickerItem> sticker;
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
    QImage sticker_frame(const QString& id) const;
    std::function<bool()> contextValid;
    std::function<void()> selectionChanged;
    std::function<void(QString,QString)> linkActivated;
    std::function<void(QString,QPoint)> messageContextMenuRequested;
protected:
    void resizeEvent(QResizeEvent* event) override;
    void scrollContentsBy(int dx,int dy) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace telegram_like::client::app_desktop
