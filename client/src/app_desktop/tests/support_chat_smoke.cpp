#include "app_desktop/tests/support_chat_smoke.h"

#include <QApplication>
#include <QAbstractButton>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QPointer>
#include <QThread>

#include <iostream>
#include <cstddef>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
std::size_t support_responses = 0;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& ready) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!ready() && elapsed.elapsed() < 6000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return ready();
}
} // namespace

void note_support_chat_response() { ++support_responses; }

void verify_support_chat(const SupportChatSmokeActions& actions) {
    require(actions.host && !actions.evidence.isEmpty(), "Owned support workflow missing");
    support_responses = 0;
    const QDir folder(actions.evidence);
    QFile input(folder.filePath("support-test-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned support test input missing");
    const auto fixture = QJsonDocument::fromJson(input.readAll()).object();
    const auto scenario = fixture["case"].toString();
    const auto operator_id = fixture["operator_id"].toString();
    require(!operator_id.isEmpty(), "Owned support operator ID missing");
    const auto capture = [&](QWidget* widget, const char* name) {
        require(widget && widget->grab().save(folder.filePath(QString::fromLatin1(name) + ".png")),
                "Support workflow capture failed");
    };
    const auto before = actions.selected_conversation();
    QPointer<QDialog> page = actions.open_settings();
    require(page, "Actual support Settings page missing");
    QPointer<QDialog> cover = actions.cover();
    actions.invoke(page);
    require(!actions.confirmation() && actions.selected_conversation() == before,
            "Covered Settings opened support confirmation");
    cover->reject();
    actions.close_all();
    page = actions.open_settings();
    page->setAttribute(Qt::WA_DeleteOnClose, false);
    page->reject();
    actions.invoke(page);
    require(!actions.confirmation(), "Closed Settings opened support confirmation");
    page->deleteLater();
    qApp->processEvents();

    page = actions.open_settings();
    actions.invoke(page);
    QPointer<QDialog> dialog = actions.confirmation();
    require(dialog && dialog->isVisible(), "Actual support confirmation missing");
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(dialog, &escape);
    require(wait_for([&] { return !dialog || !dialog->isVisible(); }) && actions.selected_conversation() == before,
            "Support Escape navigated or retained its confirmation");
    actions.invoke(page);
    dialog = actions.confirmation();
    require(dialog, "Support confirmation did not reopen");
    capture(dialog, "support-confirm");
    QString presentation;
    for (auto* label : dialog->findChildren<QLabel*>()) {
        presentation += label->text();
    }
    bool own_support_action = false;
    for (auto* button : dialog->findChildren<QAbstractButton*>()) {
        own_support_action = own_support_action || button->text() == "Contact Support";
    }
    require(!presentation.contains("Telegram Support") && own_support_action,
            "Own service support dialog claims Telegram volunteer support");
    const auto responses_before = support_responses;
    actions.choose(dialog, true);
    require(dialog->property("supportBusy").toBool() && !actions.submission_enabled(dialog),
            "Support request did not disable duplicate submission");
    actions.choose(dialog, true);
    if (scenario == "cancel-pending" || scenario == "stale-account" || scenario == "covered-pending" ||
        scenario == "dismiss-covered") {
        require(wait_for([&] { return QFile::exists(folder.filePath("support-request-started")); }),
                "The owned support response was not held");
        if (scenario == "stale-account") {
            actions.invalidate();
        } else if (scenario == "covered-pending" || scenario == "dismiss-covered") {
            cover = actions.cover();
        } else {
            dialog->reject();
        }
        QFile release(folder.filePath("support-response-release"));
        require(release.open(QIODevice::WriteOnly) && release.write("release") == 7,
                "Support response barrier marker failed");
        release.close();
        require(actions.barrier(), "Support response barrier RPC failed");
        require(wait_for([&] { return support_responses > responses_before; }),
                "The actual queued support completion was not observed");
        require(actions.selected_conversation() == before, "Closed or stale support result navigated");
        if (scenario == "covered-pending") {
            cover->reject();
            require(wait_for([&] {
                        return actions.selected_conversation() != before &&
                               actions.selected_members().contains(operator_id);
                    }),
                    "Covered support result did not resume when its confirmation became active");
            capture(actions.host, "support-covered-result");
        }
        actions.close_all();
        if (scenario == "dismiss-covered") {
            capture(actions.host, "support-dismissed-result");
            require(actions.selected_conversation() == before,
                    "Dismissing all settings applied a buffered support result");
        }
    } else if (scenario == "unavailable") {
        require(wait_for(
                    [&] { return dialog && dialog->property("supportErrorCode").toString() == "support_unavailable"; }),
                "Real support unavailable error missing");
        require(actions.selected_conversation() == before && actions.submission_enabled(dialog),
                "Unavailable support navigated or lost retry");
        capture(dialog, "support-unavailable");
        dialog->reject();
        actions.close_all();
    } else {
        if (scenario == "save-failure") {
            require(wait_for([&] { return dialog && dialog->property("supportErrorCode").toString() == "unknown"; }),
                    "Actual support save failure missing");
            require(actions.selected_conversation() == before && actions.submission_enabled(dialog),
                    "Failed support creation navigated or lost retry");
            capture(dialog, "support-save-error");
            actions.choose(dialog, true);
        } else {
            require(scenario == "success", "Unknown owned support scenario");
        }
        require(wait_for([&] {
                    return actions.selected_conversation() != before &&
                           actions.selected_members().contains(operator_id);
                }),
                "Actual support success did not select configured operator");
        require(!dialog || !dialog->isVisible(), "Successful support request retained its confirmation");
        actions.send_question();
        require(wait_for(actions.question_sent), "Actual desktop support question was not acknowledged");
        capture(actions.host, "support-chat-sent");
    }
    std::cout << "[ok] actual desktop support " << scenario.toStdString()
              << " owner/Escape/duplicate-submit/real-response/navigation\n";
}
} // namespace telegram_like::client::app_desktop
