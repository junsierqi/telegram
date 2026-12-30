#pragma once

#include <QString>
#include <functional>

class QDialog;
class QWidget;

namespace telegram_like::client::app_desktop {
struct LanguagePacksSmokeActions {
    QWidget* host = nullptr;
    QString evidence;
    std::function<void()> connect;
    std::function<QDialog*()> open_page;
    std::function<QDialog*()> open_settings;
    std::function<QDialog*()> open_away;
    std::function<QDialog*()> open_media;
    std::function<QDialog*(bool)> open_notifications;
    std::function<void(const QString&)> select_conversation;
    std::function<QDialog*()> active;
    std::function<void(QDialog*, bool)> choose;
    std::function<void()> close_all;
    std::function<QDialog*()> cover;
    std::function<void()> invalidate;
    std::function<void()> change_connection;
    std::function<bool()> unauthenticated;
    std::function<unsigned()> pending;
    std::function<QDialog*()> open_login;
};

void verify_language_packs(const LanguagePacksSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
