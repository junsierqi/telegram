#pragma once

#include <QByteArray>
#include <QString>
#include <functional>

class QDialog;
class QDir;
class QImage;
class QJsonObject;
class QListView;
class QModelIndex;
class QWidget;

namespace telegram_like::client::app_desktop {

class BubbleListView;

struct BusinessBotsSmokeActions {
    QWidget* host = nullptr;
    QString evidence;
    std::function<QDialog*()> open_page;
    std::function<void()> retire_context;
    std::function<void(bool)> select_chat;
    std::function<QWidget*()> open_name;
    std::function<QWidget*()> open_bio;
    std::function<QWidget*()> open_self;
    std::function<QWidget*()> open_peer;
    std::function<QWidget*()> open_privacy;
    std::function<QWidget*()> open_username;
    std::function<QDialog*(const QString&, const QString&)> open_photo_sender;
    std::function<QDialog*(const QString&, const QString&)> open_file_sender;
    std::function<QWidget*(const QString&)> start_voice_recording;
    std::function<QByteArray()> recorded_voice;
    std::function<QWidget*(const QString&)> start_video_note_recording;
    std::function<QByteArray()> recorded_video_note;
    std::function<QWidget*(const QString&)> open_sticker_selector;
    std::function<QString()> compose_text;
    BubbleListView* messages = nullptr;
    std::function<QWidget*(const QString&)> open_message_photo;
    std::function<QImage()> message_photo_image;
    std::function<QWidget*(const QString&, const QString&)> open_text_editor;
    std::function<QDialog*(const QString&, const QString&)> open_message_deleter;
};

void verify_business_bots(const BusinessBotsSmokeActions& actions);
bool sticker_frame_matches(const QImage& image, const QJsonObject& document,
                           const QString& webm_reference);
void verify_hidden_media_text(QListView* view, const QModelIndex& target, const QDir& directory,
                             const QString& probe_name);

} // namespace telegram_like::client::app_desktop
