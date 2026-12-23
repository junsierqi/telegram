#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <functional>
#include <string>

class QWidget;
class QMenu;
namespace telegram_like::client::chat {
class ChatStore;
}

namespace telegram_like::client::app_desktop {
struct PhotoAlbumForwardSmokeActions {
    QWidget* host = nullptr;
    QString evidence;
    std::function<void()> sign_in;
    std::function<void()> restore;
    std::function<bool()> ready;
    std::function<const chat::ChatStore&()> store;
    std::function<QString()> cache_path;
    std::function<QByteArray()> cache_key;
    std::function<void(const QJsonObject&)> send;
    std::function<void(const std::string&)> select_peer;
    std::function<void(const QJsonObject&)> open_source;
    std::function<QWidget*()> source_view;
    std::function<bool()> idle;
    std::function<bool()> draft_kept;
    std::function<void()> disconnect;
    std::function<void()> newer_draft;
    std::function<QString()> composer_text;
    std::function<QMenu*(const std::string&)> open_menu;
    std::function<void(const QJsonObject&)> verify_sticker;
    std::function<void(const QJsonObject&)> verify_contact;
    std::function<void(const QJsonObject&)> verify_poll;
    std::function<void(const QJsonObject&)> verify_video;
    std::function<void(const QJsonObject&)> verify_animation;
    std::function<void(const QJsonObject&)> verify_audio;
    std::function<void(const std::string&)> exercise_video;
};
void verify_photo_album_forward(const PhotoAlbumForwardSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
