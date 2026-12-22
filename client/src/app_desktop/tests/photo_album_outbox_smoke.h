#pragma once

#include <QByteArray>
#include <QString>
#include <functional>
#include <string>

class QWidget;
class QMenu;
namespace telegram_like::client::chat {
class ChatStore;
}

namespace telegram_like::client::app_desktop {
struct PhotoAlbumOutboxSmokeActions {
    QWidget* host = nullptr;
    QString evidence;
    std::function<void()> primary_sign_in;
    std::function<void()> restore;
    std::function<bool()> logged_in;
    std::function<bool()> media_ready;
    std::function<const chat::ChatStore&()> store;
    std::function<QString()> cache_path;
    std::function<QByteArray()> cache_key;
    std::function<void(int, bool)> send;
    std::function<bool()> sheet_kept;
    std::function<void()> disconnect_provider;
    std::function<QString()> composer_text;
    std::function<QMenu*(const std::string&)> open_menu;
    std::function<void(const std::string&)> exercise_video;
};
void verify_photo_album_outbox(const PhotoAlbumOutboxSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
