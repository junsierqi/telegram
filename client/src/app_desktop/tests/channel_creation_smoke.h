#pragma once

#include <QString>
#include <functional>

class QDialog;
class QImage;
class QWidget;

namespace telegram_like::client::app_desktop {
struct ChannelCreationSmokeActions {
    QString evidence;
    QWidget* host = nullptr;
    std::function<QDialog*()> open_creation;
    std::function<void()> retire_context;
    std::function<QDialog*(const QString&)> open_invitation;
    std::function<QString()> selected_conversation;
    std::function<QDialog*(const QString&)> open_setup;
    std::function<bool(int, const QString&)> member_count_matches;
};
QString complete_channel_creation(QDialog* creation, const QString& title,
    const QString& description, const QString& username, const QImage& photo);
void verify_channel_creation(const ChannelCreationSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
