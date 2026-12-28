#include "app_desktop/tests/conversation_calls_smoke.h"

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QThread>
#include <QToolButton>

#include <cstdlib>
#include <set>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& ready) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!ready() && elapsed.elapsed() < 8000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QThread::msleep(5);
    }
    return ready();
}

QWidget* window(const char* name) {
    for (auto* candidate : QApplication::allWidgets()) {
        if (candidate->isVisible() && candidate->objectName() == QLatin1String(name)) {
            return candidate;
        }
    }
    return nullptr;
}

QToolButton* join_button(QWidget* page, const std::string& conversation) {
    if (page) {
        for (auto* button : page->findChildren<QToolButton*>("conversationCallJoin")) {
            if (button->property("conversationId").toString().toStdString() == conversation) {
                return button;
            }
        }
    }
    return nullptr;
}

void remote_action(const QString& output, const QString& name) {
    QFile request(QDir(output).filePath(name + ".request"));
    require(request.open(QIODevice::WriteOnly) && request.write("requested") == 9,
            "Owned remote action marker could not be written");
    request.close();
    const auto result = QDir(output).filePath(name + ".result");
    QFile reply(result);
    require(wait_for([&] { return reply.isOpen() || reply.open(QIODevice::ReadOnly); }),
            "Actual remote TCP action did not finish");
    require(reply.isOpen() && reply.readAll() == "ok", "Actual remote TCP action failed");
}

void save_frame(QWidget* page, const QString& output, const QString& name) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    if (auto* title = page ? page->findChild<QLabel*>("conferenceTitle") : nullptr) {
        const auto image = page->grab().toImage();
        const auto origin = title->mapTo(page, QPoint());
        const auto background = image.pixelColor(origin);
        int contrast = 0;
        for (int y = 0; y < title->height(); ++y) {
            for (int x = 0; x < title->width(); ++x) {
                const auto color = image.pixelColor(origin + QPoint(x, y));
                if (std::abs(color.red() - background.red()) + std::abs(color.green() - background.green())
                        + std::abs(color.blue() - background.blue()) > 90) {
                    ++contrast;
                }
            }
        }
        require(contrast > 20, "Actual call title has no readable foreground contrast");
    }
    require(page && page->grab().save(QDir(output).filePath(name + ".png")),
            "Actual conversation-call frame could not be saved");
}

void verify_paged_calls(const ConversationCallsSmokeActions& actions, const QJsonObject& config) {
    const QPointer<QDialog> page(actions.open());
    auto* list = page ? page->findChild<QListWidget*>("conversationCallsList") : nullptr;
    auto* retry = page ? page->findChild<QPushButton*>("conversationCallsRetry") : nullptr;
    require(page && list && retry, "Actual paged call controls missing");
    require(wait_for([&] { return retry->isVisible() && retry->isEnabled(); }),
            "Failed second call page did not expose Retry");
    require(list->count() == 0, "Failed second page published a partial active-call snapshot");
    save_frame(page, actions.output, "calls-page-failure");
    retry->click();
    const auto expected = config["conversations"].toArray();
    require(expected.size() == 51, "Owned pagination configuration must cross the50-call boundary");
    require(wait_for([&] { return list->count() == expected.size() && !retry->isVisible(); }),
            "Call list Retry did not assemble both real pages");
    std::set<std::string> actual, required;
    for (int index = 0; index < list->count(); ++index) {
        actual.insert(list->item(index)->data(Qt::UserRole).toString().toStdString());
    }
    for (const auto& id : expected) {
        required.insert(id.toString().toStdString());
    }
    require(actual == required, "Active call pages lost or invented a conversation");
    list->scrollToItem(list->item(list->count() - 1), QAbstractItemView::PositionAtBottom);
    const auto last = list->item(list->count() - 1)->data(Qt::UserRole).toString().toStdString();
    require(wait_for([&] {
        const auto* button = join_button(page, last);
        return button && button->visibleRegion().boundingRect().height() == button->height();
    }), "Last paged Join action cannot be reached by scrolling");
    save_frame(page, actions.output, "calls-page-recovered-last");
    page->reject();
    QFile proof(QDir(actions.output).filePath("conversation-calls-paging.json"));
    require(proof.open(QIODevice::WriteOnly), "Owned pagination proof cannot be written");
    proof.write(QJsonDocument(QJsonObject{{"real_calls", 51}, {"partial_snapshot_rejected", true},
                                        {"retry_and_scroll", true}}).toJson());
}

} // namespace

void verify_conversation_calls(const ConversationCallsSmokeActions& actions) {
    QFile input(QDir(actions.output).filePath("conversation-calls-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned call configuration missing");
    const auto config = QJsonDocument::fromJson(input.readAll()).object();
    if (config["paged"].toBool()) {
        verify_paged_calls(actions, config);
        return;
    }
    const auto group = config["group"].toString().toStdString();
    const auto channel = config["channel"].toString().toStdString();
    const auto original = config["call"].toString().toStdString();
    require(!group.empty() && !channel.empty() && !original.empty(), "Owned call IDs missing");
    QPointer<QDialog> page = actions.open();
    require(page && wait_for([&] { return join_button(page, group); }),
            "Calls omitted the actual active group call");
    require(wait_for([&] {
        const auto* button = join_button(page, group);
        return button && button->visibleRegion().boundingRect().height() == button->height();
    }), "Active call Join action is clipped by its section layout");
    auto* list = page->findChild<QListWidget*>("conversationCallsList");
    require(list && list->count() == 1, "Calls active list invented unrelated rows");
    save_frame(page, actions.output, "calls-active-group");
    require(actions.provider->get_conference(original).participants.size() == 1,
            "Showing Calls joined without consent");
    const auto point = list->visualItemRect(list->item(0)).center() - QPoint(50, 0);
    QMouseEvent press(QEvent::MouseButtonPress, point, list->viewport()->mapToGlobal(point),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, point, list->viewport()->mapToGlobal(point),
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(list->viewport(), &press);
    QApplication::sendEvent(list->viewport(), &release);
    require(wait_for([&] { return actions.selected() == group && (!page || !page->isVisible()); }),
            "Active row did not open its chat");
    require(!window("conferenceWindow") && actions.provider->get_conference(original).participants.size() == 1,
            "Row chat navigation joined the call");
    page = actions.open();
    require(page && wait_for([&] { return join_button(page, group); }), "Active call did not survive reopening Calls");
    join_button(page, group)->click();
    require(wait_for([] { return window("conferenceWindow"); }), "Right action did not join actual group call");
    QPointer panel(window("conferenceWindow"));
    auto* end = panel->findChild<QPushButton*>("conferenceEnd");
    require(end && end->isVisible() && actions.provider->get_conference(original).participants.size() == 2,
            "Current administrator cannot manage another creator's call");
    require(panel->findChild<QToolButton*>("conferenceInvite")->isHidden(),
            "Conversation call exposes standalone invitation authority");
    save_frame(panel, actions.output, "group-admin-call");
    remote_action(actions.output, "demote");
    require(wait_for([&] { return panel && end->isHidden(); }), "Demoted administrator retained End control");
    remote_action(actions.output, "promote");
    require(wait_for([&] { return panel && end->isVisible(); }), "Promoted administrator lacks End control");
    remote_action(actions.output, "rename");
    require(wait_for([&] { return panel && panel->windowTitle() == "Renamed live group"; }),
            "Actual call window did not refresh group title");
    remote_action(actions.output, "remove");
    require(wait_for([] { return !window("conferenceWindow"); }), "Removed member kept its media window open");
    page = actions.open();
    require(page && wait_for([&] { return !join_button(page, group); }), "Removed group retained an active row");
    remote_action(actions.output, "restore");
    require(wait_for([&] { return join_button(page, group); }), "Restored member did not receive active call hint");
    page->reject();
    actions.select(group);
    require(wait_for([&] { return actions.header()->isVisible() && actions.header()->isEnabled()
        && actions.header()->property("conversationCallJoin").toBool(); }), "Production group header lacks Join");
    actions.header()->click();
    require(wait_for([] { return window("conferenceWindow"); }), "Production header Join did not open call");
    remote_action(actions.output, "end");
    require(wait_for([] { return !window("conferenceWindow"); }), "Remote End did not close current call");
    require(wait_for([&] { return actions.header()->isVisible() && actions.header()->isEnabled()
        && !actions.header()->property("conversationCallJoin").toBool(); }), "Group header did not offer new Start");
    actions.header()->click();
    require(wait_for([&] { return actions.header()->isEnabled()
        && actions.header()->property("conversationCallJoin").toBool(); }),
        "Committed lost reply did not converge to the real active call");
    require(!window("conferenceWindow"), "Lost start reply fabricated an opened media window");
    actions.header()->click();
    require(wait_for([] { return window("conferenceWindow"); }), "Original-key retry did not recover committed call");
    panel = window("conferenceWindow");
    save_frame(panel, actions.output, "group-recovered-start");
    end = panel->findChild<QPushButton*>("conferenceEnd");
    require(end && end->isVisible(), "Recovered administrator call lost End control");
    end->click();
    require(wait_for([] { return !window("conferenceWindow"); }), "Actual administrator End did not close call");
    actions.select(channel);
    require(wait_for([&] { return actions.header()->isVisible() && actions.header()->isEnabled()
        && actions.header()->property("conversationCall").toBool()
        && !actions.header()->property("conversationCallJoin").toBool(); }), "Production channel header lacks Start");
    actions.header()->click();
    require(wait_for([] { return window("conferenceWindow"); }), "Channel header did not create a bound call");
    panel = window("conferenceWindow");
    save_frame(panel, actions.output, "channel-call");
    page = actions.open();
    require(page && wait_for([&] { return join_button(page, channel); }), "Actual channel omitted from Calls");
    const QPointer stale_join(join_button(page, channel));
    actions.invalidate();
    require(wait_for([&] { return !window("conferenceWindow")
        && (!page || !page->findChild<QWidget*>("conversationCallsSection")->isVisible()); }),
            "Invalidated account retained active call controls");
    if (stale_join) {
        stale_join->click();
    }
    require(!window("conferenceWindow"), "Stale account action reopened a media window");
    if (page) {
        page->reject();
    }
    actions.restore();
    actions.select(channel);
    require(wait_for([&] { return actions.header()->isVisible() && actions.header()->isEnabled()
        && actions.header()->property("conversationCallJoin").toBool(); }), "Restored account lost channel Join");
    actions.header()->click();
    require(wait_for([] { return window("conferenceWindow"); }), "Restored channel could not rejoin");
    window("conferenceWindow")->findChild<QPushButton*>("conferenceEnd")->click();
    require(wait_for([] { return !window("conferenceWindow"); }), "Channel End did not close bound call");
    QFile proof(QDir(actions.output).filePath("conversation-calls-verification.json"));
    require(proof.open(QIODevice::WriteOnly), "Owned call proof cannot be written");
    proof.write(QJsonDocument(QJsonObject{{"real_production_controls", true}, {"lost_reply_retry", true},
        {"current_admin_permissions", true}, {"removed_member_closed", true}, {"account_guard", true}}).toJson());
}

} // namespace telegram_like::client::app_desktop
