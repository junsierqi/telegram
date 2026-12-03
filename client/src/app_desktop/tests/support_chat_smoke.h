#pragma once

#include <QString>
#include <QStringList>
#include <functional>

class QDialog;
class QWidget;

namespace telegram_like::client::app_desktop {
struct SupportChatSmokeActions {
    QWidget* host = nullptr;
    QString evidence;
    std::function<QDialog*()> open_settings;
    std::function<void(QDialog*)> invoke;
    std::function<QDialog*()> confirmation;
    std::function<void(QDialog*, bool)> choose;
    std::function<bool(QDialog*)> submission_enabled;
    std::function<void()> close_all;
    std::function<QDialog*()> cover;
    std::function<void()> invalidate;
    std::function<bool()> barrier;
    std::function<QString()> selected_conversation;
    std::function<QStringList()> selected_members;
    std::function<void()> send_question;
    std::function<bool()> question_sent;
};

void verify_support_chat(const SupportChatSmokeActions& actions);
// Workflow-only observation of the actual queued UI completion.
void note_support_chat_response();
} // namespace telegram_like::client::app_desktop
