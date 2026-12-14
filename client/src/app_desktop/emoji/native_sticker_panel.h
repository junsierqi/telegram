#pragma once
#include "backend/message_send_options.h"
#include "media/sticker_document.h"
#include "media/sticker_catalog.h"
#include <optional>
#include <QWidget>
#include <QImage>
#include <QRect>
#include <functional>
#include <memory>
#include <string>

class QDialog;
namespace telegram_like::client::backend {class ChatBackend;}
namespace telegram_like::client::media {struct StickerItem;}
namespace telegram_like::client::app_desktop {
enum class NativeStickerSendMode { Normal,Silent,Schedule };
struct NativeStickerSendIntent {
    backend::MessageSendOptions options;
    bool schedule=false;
    std::function<void()> queued;
    std::optional<int> status_duration_seconds;
    std::optional<QRect> status_origin_global;
    std::optional<media::StickerItem> status_generic_effect;
};
struct NativeStickerProvider {
    std::shared_ptr<backend::ChatBackend> backend;
    std::string actor;
    std::function<bool()> valid,owner_valid;
    std::function<std::optional<NativeStickerSendIntent>(NativeStickerSendMode)> prepare_send;
    std::function<void(media::StickerItem,QByteArray,QImage,NativeStickerSendIntent)> selected;
    bool silent_allowed=true,schedule_allowed=true,reminder=false;
    std::function<void(QDialog*)> present_dialog;
    media::StickerSetKind set_kind = media::StickerSetKind::Regular;
    bool status_context = false;
    bool status_catalog_mode = false;
    std::function<void()> clear_status;
    bool keep_status_set_open = false;
    std::vector<media::StickerItem> status_generic_effects;
    std::function<void(media::OwnedEmojiStatusCollectible, QImage, NativeStickerSendIntent)> collectible_selected;
};
class NativeStickerPanel final:public QWidget {
public:
    explicit NativeStickerPanel(QWidget* parent=nullptr);
    ~NativeStickerPanel()override;
    static QDialog* make_set_dialog(QWidget* owner, const std::string& id, NativeStickerProvider provider);
    void configure(NativeStickerProvider);
    void setQuery(QString);
    void reload();
    void set_status_feedback(QString message, bool pending = false);
protected:
    void showEvent(QShowEvent*)override;
    void hideEvent(QHideEvent*)override;
    void resizeEvent(QResizeEvent*)override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace telegram_like::client::app_desktop
