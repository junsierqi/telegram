#include "app_desktop/tests/business_bots_smoke.h"

#include "app_desktop/design_tokens.h"
#include <QApplication>
#include <QAbstractAnimation>
#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QRadioButton>
#include <QScrollArea>
#include <QThread>
#include <QToolButton>
#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& ready, int limit = 8000) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < limit) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return ready();
}

bool animations_finished(QWidget* owner) {
    for (auto* animation : owner->findChildren<QAbstractAnimation*>()) {
        if (animation->duration() >= 0 && animation->loopCount() != -1
            && animation->state() == QAbstractAnimation::Running) {
            return false;
        }
    }
    return true;
}

void click(QWidget* widget, QPoint position = QPoint(-1, -1)) {
    require(widget && widget->isVisible() && widget->isEnabled(), "Actual bot control unavailable");
    require(wait_for([&] { return animations_finished(widget->window()); }), "Native bot controls did not settle");
    for (auto* ancestor = widget->parentWidget(); ancestor; ancestor = ancestor->parentWidget()) {
        if (auto* scroll = qobject_cast<QScrollArea*>(ancestor)) {
            scroll->ensureWidgetVisible(widget);
        }
    }
    qApp->processEvents();
    const auto point = position.x() < 0 ? widget->rect().center() : position;
    for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent event(type, point, widget->mapToGlobal(point), Qt::LeftButton,
            type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(widget, &event);
    }
}

bool status_visible(QDialog* page, QLabel* label) {
    return page && label && label->isVisibleTo(page)
        && page->rect().contains(QRect(label->mapTo(page, QPoint()), label->size()));
}

void leave_page(QDialog* page) {
    auto* back = page ? page->findChild<QToolButton*>("nativeSettingsBack") : nullptr;
    // Direct links have no modal history. Use the actual visible Close control.
    click(back && back->isVisible() ? back : page->findChild<QToolButton*>("nativeSettingsClose"));
}

QDialog* visible_dialog(const char* name) {
    for (auto* widget : QApplication::allWidgets()) {
        if (widget->objectName() == QLatin1String(name) && widget->isVisible()) {
            return qobject_cast<QDialog*>(widget);
        }
    }
    return nullptr;
}

} // namespace

void verify_business_bots(const BusinessBotsSmokeActions& actions) {
    const QDir directory(actions.evidence);
    QFile input(directory.filePath("business-bots-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned bot input missing");
    const auto parameters = QJsonDocument::fromJson(input.readAll()).object();
    const auto scenario = parameters.value("case").toString();
    const auto identifier = parameters.value("bot_id").toString();
    require(design::is_dark_theme() == (parameters.value("theme").toString() == "dark")
        && qFuzzyCompare(actions.host->devicePixelRatioF(), qreal(parameters.value("scale").toInt())),
        "Actual bot theme or scale differs");
    const auto capture = [&](const QString& name) {
        require(wait_for([&] { return animations_finished(actions.host); }), "Actual bot animation did not finish");
        qApp->processEvents();
        require(actions.host->grab().save(directory.filePath(name + ".png")), "Original bot capture failed");
    };
    const auto signal = [&](const char* name) {
        QFile file(directory.filePath(QLatin1String(name)));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Bot barrier failed");
    };
    QPointer<QDialog> page(actions.open_page());
    require(page && page->isVisible(), "Actual bot page missing");
    auto* search = page->findChild<QLineEdit*>("businessBotUsername");
    auto* error = page->findChild<QLabel*>("businessBotError");
    auto* execution = page->findChild<QLabel*>("businessBotExecutionUnavailable");
    require(search && error && execution && execution->isVisible()
        && execution->text().contains("not available", Qt::CaseInsensitive), "Execution boundary missing");
    if (scenario == "old" || scenario == "initial-retry") {
        require(wait_for([&] { return !error->text().isEmpty() && status_visible(page, error); }), "Actual load rejection missing");
        auto* retry = page->findChild<QPushButton*>("businessBotRetry");
        require(retry && retry->isVisible() && status_visible(page, error), "Actual visible load status/retry missing");
        capture("business-bots-load-error");
        if (scenario == "old") {
            require(!search->isEnabled(), "Old service allowed editing");
            leave_page(page);
            require(wait_for([&] { return !page || !page->isVisible(); }), "Unavailable page trapped navigation");
            std::cout << "[ok] actual native business bots old provider\n";
            return;
        }
        click(retry);
    }
    if (scenario == "nonpremium") {
        auto* status = page->findChild<QLabel*>("businessBotLookupState");
        require(wait_for([&] { return status && status->text().contains("Premium", Qt::CaseInsensitive); }),
            "Actual Premium boundary missing");
        require(!search->isEnabled(), "Non-Premium edit enabled");
        capture("business-bots-premium");
        leave_page(page);
        require(wait_for([&] { return !page || !page->isVisible(); }), "Non-Premium navigation blocked");
        std::cout << "[ok] actual native business bots Premium boundary\n";
        return;
    }
    require(wait_for([&] { return search->isEnabled(); }), "Actual initial load did not enable lookup");
    capture("business-bots-empty");
    if (scenario == "private-clean") {
        signal("business-bots-push-ready");
        require(wait_for([&] { return page->findChild<QPushButton*>("businessBotSelected") != nullptr; }),
            "Clean page did not refresh from a real private hint");
        auto* marked = page->findChild<QCheckBox*>("businessBotPermission_4");
        require(marked && marked->isChecked(), "Private hint did not read authoritative policy");
        capture("business-bots-private-clean");
        click(page->findChild<QPushButton*>("businessBotRemove"));
        leave_page(page);
        require(wait_for([&] { return !page || !page->isVisible(); }), "Clean push disconnect failed");
        std::cout << "[ok] actual native business bots clean private hint/readback/disconnect\n";
        return;
    }
    search->setText(scenario == "unsupported" ? "legacybot" : scenario == "empty" ? "humanbot" : "@studio");
    auto* status = page->findChild<QLabel*>("businessBotLookupState");
    require(status, "Actual lookup status missing");
    if (scenario == "empty" || scenario == "unsupported") {
        require(wait_for([&] { return !status->text().isEmpty()
            && !status->text().contains("Loading", Qt::CaseInsensitive); }), "Actual empty lookup unresolved");
        require(page->findChildren<QPushButton*>(QRegularExpression("^businessBotAdd_")).empty(),
            "Unsupported bot or ordinary human offered as bot");
        capture("business-bots-lookup-boundary");
        search->clear();
        leave_page(page);
        require(wait_for([&] { return !page || !page->isVisible(); }), "Boundary navigation blocked");
        std::cout << "[ok] actual native business bots lookup boundary\n";
        return;
    }
    require(wait_for([&] { return page->findChildren<QPushButton*>(
        QRegularExpression("^businessBotAdd_")).size() == 3; }), "Actual trusted lookup did not return three bots");
    capture("business-bots-lookup");
    click(page->findChild<QPushButton*>("businessBotAdd_" + identifier));
    require(wait_for([&] { return page->findChild<QPushButton*>("businessBotSelected") != nullptr; }),
        "Actual bot selection missing");
    click(page->findChild<QPushButton*>("businessBotGroup_lng_chatbots_manage_messages"));
    require(wait_for([&] { return page->findChild<QCheckBox*>("businessBotPermission_2")->isVisible(); }),
        "Actual message policy group did not expand");
    auto* mandatory = page->findChild<QCheckBox*>("businessBotPermission_1");
    auto* reply = page->findChild<QCheckBox*>("businessBotPermission_2");
    require(mandatory && mandatory->isChecked() && !mandatory->isEnabled(), "Mandatory view policy changed");
    require(reply && reply->isVisible() && reply->isEnabled(), "Actual reply policy unavailable");
    click(reply);
    require(reply->isChecked(), "Actual requested reply policy unchanged");
    if (scenario == "policy") {
        for (const auto* group : {"businessBotGroup_lng_chatbots_manage_profile", "businessBotGroup_lng_chatbots_manage_gifts"}) {
            click(page->findChild<QPushButton*>(group));
        }
        for (unsigned flag = 2; flag <= 0x4000; flag <<= 1) {
            auto* check = page->findChild<QAbstractButton*>("businessBotPermission_" + QString::number(flag));
            require(wait_for([&] { return check && check->isVisible(); }), "Actual policy group remained collapsed");
            if (!check->isChecked()) {
                if (flag == 0x4000) {
                    click(page->findChild<QPushButton*>("businessBotPermissionRow_16384"));
                } else {
                    click(check);
                }
            }
            if (flag == 0x100 || flag == 0x400 || flag == 0x1000 || flag == 0x2000) {
                require(wait_for([&] { return visible_dialog("businessBotPermissionWarning"); }), "Actual risky policy warning missing");
                auto* warning = visible_dialog("businessBotPermissionWarning");
                capture("business-bots-policy-warning-" + QString::number(flag));
                QPushButton* okay = nullptr;
                for (auto* button : warning->findChildren<QPushButton*>()) {
                    if (button->property("nativeStandardButton").toInt() == int(QMessageBox::Ok)) {
                        okay = button;
                    }
                }
                click(okay);
                require(wait_for([&] { return !visible_dialog("businessBotPermissionWarning"); }), "Actual policy warning did not close");
            }
            require(check->isChecked(), "Actual policy bit did not change");
        }
    }
    if (scenario == "recipients" || scenario == "covered") {
        click(page->findChild<QRadioButton*>("businessRecipientsSelected"));
        require(wait_for([&] { return visible_dialog("businessRecipientsPicker"); }), "Actual recipient picker missing");
        auto* picker = visible_dialog("businessRecipientsPicker");
        auto* list = picker->findChild<QListWidget*>("businessRecipientsList");
        require(list, "Actual recipient list missing");
        if (scenario == "covered") {
            signal("business-bots-push-ready");
            require(wait_for([&] { return error->text().contains("changed", Qt::CaseInsensitive); }),
                "Covered page did not read a real private hint");
            require(picker->isVisible() && reply->isChecked(), "Private hint displaced covered picker or draft");
        }
        for (const auto* key : {"type:new", "user:u_bob"}) {
            QListWidgetItem* item = nullptr;
            for (int row = 0; row < list->count(); ++row) {
                if (list->item(row)->data(Qt::UserRole).toString() == QLatin1String(key)) {
                    item = list->item(row);
                }
            }
            require(item, "Actual recipient option missing");
            list->scrollToItem(item);
            qApp->processEvents();
            click(list->viewport(), list->visualItemRect(item).center());
            require(item->isSelected(), "Actual recipient selection unchanged");
        }
        capture("business-bots-recipients");
        click(picker->findChild<QPushButton*>("businessRecipientsSave"));
        require(wait_for([&] { return !visible_dialog("businessRecipientsPicker"); }), "Actual recipient picker did not close");
    }
    if (scenario == "private-dirty") {
        signal("business-bots-push-ready");
        require(wait_for([&] { return error->text().contains("changed", Qt::CaseInsensitive); }),
            "Dirty page did not read a real private hint");
        require(reply->isChecked(), "Private hint replaced the dirty policy draft");
    }
    capture("business-bots-selected");
    leave_page(page);
    if (scenario == "close" || scenario == "retired") {
        require(wait_for([&] { return QFile::exists(directory.filePath("business-bots-committed")); }),
            "Actual pending save barrier missing");
        if (scenario == "retired") {
            actions.retire_context();
            require(wait_for([&] { return !page || !page->isVisible(); }), "Retired page remained active");
        } else {
            leave_page(page);
            require(wait_for([&] { return visible_dialog("businessBotUnknownCloseModal"); }),
                "Actual unconfirmed save leave prompt missing");
            auto* confirm = visible_dialog("businessBotUnknownCloseModal");
            capture("business-bots-unconfirmed-leave");
            QPushButton* yes = nullptr;
            for (auto* button : confirm->findChildren<QPushButton*>()) {
                if (button->property("nativeStandardButton").toInt() == int(QMessageBox::Yes)) {
                    yes = button;
                }
            }
            click(yes);
            require(wait_for([&] { return !page || !page->isVisible(); }), "Confirmed leave did not close page");
        }
        signal("business-bots-release");
        require(wait_for([&] { return QFile::exists(directory.filePath("business-bots-returned")); }),
            "Owned pending response did not release");
        QElapsedTimer settle;
        settle.start();
        while (settle.elapsed() < 350) {
            qApp->processEvents();
            QThread::msleep(5);
        }
        require(!visible_dialog("businessBotsModal"), "Late callback reopened a closed or retired page");
        capture("business-bots-after-late-result");
        std::cout << "[ok] actual native business bots pending lifecycle\n";
        return;
    }
    if (scenario == "unknown-retry") {
        require(wait_for([&] {
            auto* retry = page ? page->findChild<QPushButton*>("businessBotRetry") : nullptr;
            return retry && retry->isVisible() && !reply->isEnabled() && status_visible(page, error)
                && error->text().contains("Owned unconfirmed readback failure");
        }), "Unconfirmed save/readback did not keep a locked retryable draft");
        capture("business-bots-unconfirmed-retry");
        click(page->findChild<QPushButton*>("businessBotRetry"));
    }
    if (scenario == "retry" || scenario == "conflict" || scenario == "private-dirty" || scenario == "covered") {
        require(wait_for([&] { return page && page->isVisible() && reply->isEnabled()
            && !error->text().isEmpty() && status_visible(page, error); }), "Actual rejected save/readback did not preserve draft");
        require(reply->isChecked() && status_visible(page, error), "Rejected save discarded draft or hid its error");
        capture("business-bots-save-error");
        leave_page(page);
    }
    require(wait_for([&] { return !page || !page->isVisible(); }, 12000), "Actual async save did not close page");
    page = actions.open_page();
    require(page, "Actual saved page did not reopen");
    require(wait_for([&] { return page->findChild<QPushButton*>("businessBotSelected") != nullptr; }),
        "Actual saved bot did not reload");
    reply = page->findChild<QCheckBox*>("businessBotPermission_2");
    require(reply && reply->isChecked(), "Requested policy did not reload");
    if (scenario == "policy") {
        for (unsigned flag = 1; flag <= 0x4000; flag <<= 1) {
            auto* check = page->findChild<QAbstractButton*>("businessBotPermission_" + QString::number(flag));
            require(check && check->isChecked(), "Stored requested policy bit did not reload");
        }
    }
    capture("business-bots-reopened");
    click(page->findChild<QPushButton*>("businessBotRemove"));
    require(wait_for([&] { return page->findChild<QLineEdit*>("businessBotUsername")->isVisible(); }),
        "Actual disconnect draft missing");
    leave_page(page);
    require(wait_for([&] { return !page || !page->isVisible(); }), "Actual disconnect did not save");
    std::cout << "[ok] actual native business bots lookup/configure/reload/disconnect\n";
}

} // namespace telegram_like::client::app_desktop
