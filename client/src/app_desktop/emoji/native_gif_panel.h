#pragma once
#include <QWidget>
#include <QByteArray>
#include <QImage>
#include <functional>
#include <memory>
#include <string>

namespace telegram_like::client::backend {class ChatBackend;}
namespace telegram_like::client::media {struct GifItem;}

namespace telegram_like::client::app_desktop {

// Widget ownership and async delivery stay desktop-specific. Shared catalogue
// values/state and backend methods are usable by the mobile frontend as well.
struct NativeGifProvider {
    std::shared_ptr<backend::ChatBackend> backend;
    std::string actor;
    std::function<bool()> valid;
    std::function<void(media::GifItem,QByteArray,QImage,bool)> selected;
};
class NativeGifPanel final : public QWidget {
public:
    explicit NativeGifPanel(QWidget* parent=nullptr);
    ~NativeGifPanel() override;
    void configure(NativeGifProvider);
    void setQuery(QString);
    void reload();
protected:
    void showEvent(QShowEvent*)override;
    void hideEvent(QHideEvent*)override;
    void resizeEvent(QResizeEvent*)override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace telegram_like::client::app_desktop
