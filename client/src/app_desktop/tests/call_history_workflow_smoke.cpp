#include "app_desktop/tests/call_history_workflow_smoke.h"
#include "app_desktop/contacts/contact_presence_controller.h"

#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QGraphicsOpacityEffect>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QThread>
#include <QTimer>

#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& ready) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 8000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return ready();
}

QDialog* confirmation() {
    for (auto* widget : QApplication::allWidgets()) {
        if (widget->objectName() == "deleteCallModal" && widget->isVisible()) {
            return qobject_cast<QDialog*>(widget);
        }
    }
    return nullptr;
}

void verify_new_call_picker(QDialog* history, const QString& output) {
    QFile input(QDir(output).filePath("call-picker-input.json"));
    if (!input.exists()) {
        return;
    }
    require(input.open(QIODevice::ReadOnly), "Owned New Call input could not be read");
    const auto config = QJsonDocument::fromJson(input.readAll()).object();
    auto* start = history->findChild<QPushButton*>("callsStartNew");
    require(start, "Actual Start New Call control missing");
    start->click();
    QPointer<QDialog> picker;
    for (auto* widget : QApplication::allWidgets()) {
        if (widget->objectName() == "newCallModal" && widget->isVisible()) {
            picker = qobject_cast<QDialog*>(widget);
            break;
        }
    }
    auto* list = picker ? picker->findChild<QListWidget*>("newCallPeers") : nullptr;
    auto* search = picker ? picker->findChild<QLineEdit*>("newCallSearch") : nullptr;
    require(list && search, "Actual New Call picker controls missing");
    const auto row = [&](const QString& id) -> QListWidgetItem* {
        for (int index = 0; index < list->count(); ++index) {
            if (list->item(index)->data(Qt::UserRole).toString() == id) {
                return list->item(index);
            }
        }
        return nullptr;
    };
    const auto bob = config["bob"].toString();
    const auto carol = config["carol"].toString();
    const auto dana = config["dana"].toString();
    require(wait_for([&] {
        return row(bob) && row(carol) && row(dana) && row(bob)->text().contains("minutes ago") &&
            row(carol)->text().contains("hours ago") && row(dana)->text().endsWith("last seen within a week");
    }), "New Call lacks actual precise/private contact Presence");
    require(list->item(0) == row(carol) && list->item(1) == row(dana) && list->item(2) == row(bob),
            "New Call is not in source-default alphabetical order");
    require(row(bob)->data(Qt::UserRole + 1).toString() == "Zulu Bob" &&
            row(dana)->data(contact_presence_sort_role).toLongLong() == 0 &&
            !row(dana)->data(Qt::UserRole + 2).toBool(),
            "New Call corrupted display name or hidden Presence precision");
    QElapsedTimer settled;
    settled.start();
    require(wait_for([&] { return settled.elapsed() >= 240; }), "New Call initial frame did not settle");
    require(picker->grab().save(QDir(output).filePath("calls-picker-presence.png")), "New Call frame failed");
    search->setText("Zulu");
    require(!row(bob)->isHidden() && row(carol)->isHidden() && row(dana)->isHidden(),
            "New Call name filter failed");
    const auto point = QPoint(list->viewport()->width() - 28, list->visualItemRect(row(bob)).center().y());
    const auto global = list->viewport()->mapToGlobal(point);
    QMouseEvent press(QEvent::MouseButtonPress, point, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, point, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(list->viewport(), &press);
    QApplication::sendEvent(list->viewport(), &release);
    require(row(bob)->isSelected() && row(bob)->data(Qt::UserRole + 11).toBool(),
            "Actual New Call video action did not preserve peer selection");
    ContactPresenceController* presence = nullptr;
    for (auto* object : list->children()) {
        if (auto* candidate = dynamic_cast<ContactPresenceController*>(object)) {
            presence = candidate;
            break;
        }
    }
    require(presence, "New Call did not reuse existing scoped Presence controller");
    // Visible placeholder only, to observe completion of another actual server request.
    row(bob)->setText("Zulu Bob\npending refresh");
    presence->request_refresh();
    require(wait_for([&] { return row(bob)->text().contains("minutes ago"); }), "New Call actual refresh lost");
    require(row(bob)->isSelected() && row(bob)->data(Qt::UserRole + 11).toBool() &&
            row(bob)->data(Qt::UserRole).toString() == bob && !row(bob)->isHidden() &&
            row(carol)->isHidden() && row(dana)->isHidden() && search->text() == "Zulu",
            "Presence refresh changed peer/video selection, order or active filter");
    bool chip = false;
    for (auto* button : picker->findChildren<QAbstractButton*>()) {
        chip = chip || button->property("peerUserId").toString() == bob;
    }
    require(chip, "Presence refresh discarded the selected peer chip");
    settled.restart();
    require(wait_for([&] { return settled.elapsed() >= 240; }), "New Call selected frame did not settle");
    require(picker->grab().save(QDir(output).filePath("calls-picker-selected-video.png")), "New Call selected frame failed");
    picker->reject();
    require(!picker || !picker->isVisible(), "New Call Cancel did not close picker");
    require(history->isVisible(), "New Call Cancel closed original Calls history");
}

} // namespace

void verify_call_history_workflow(const CallHistoryWorkflowActions& actions) {
    require(actions.reload_history_after_account_change && actions.history_ready
                && actions.reload_history_after_account_change() && wait_for(actions.history_ready),
            "An old account's pending history request blocked the current account");
    auto* page = actions.open();
    auto* list = page ? page->findChild<QListWidget*>("callsHistoryList") : nullptr;
    auto* retry = page ? page->findChild<QPushButton*>("callsLoadMore") : nullptr;
    require(list && retry && wait_for([list] { return list->count() == 11; }),
            "Calls did not merge the group across automatically loaded pages");
    verify_new_call_picker(page, actions.output);
    require(list->item(0)->text().contains("(110)"), "Calls did not display the full repeated-call count");
    require(!retry->isVisible(), "Successful history pagination added a Load More footer");
    auto* scroll = list->verticalScrollBar();
    require(wait_for([scroll] { return scroll->maximum() > 0; }), "Call history has no scroll range");
    scroll->setValue(scroll->maximum());
    require(wait_for([list] { return list->count() == 21; }), "Scrolling did not request the next history page");
    list->scrollToTop();
    qApp->processEvents();
    if (!actions.output.isEmpty()) {
        page->grab().save(QDir(actions.output).filePath("calls-grouped-history.png"));
    }

    const auto open_delete = [list] {
        list->scrollToTop();
        qApp->processEvents();
        QTimer::singleShot(0, list, [] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu) {
                return;
            }
            QAction* remove = nullptr;
            for (auto* action : menu->actions()) {
                if (action->text() == "Delete") {
                    remove = action;
                }
            }
            menu->close();
            if (remove) {
                remove->trigger();
            }
        });
        const auto point = list->visualItemRect(list->item(0)).center();
        QMetaObject::invokeMethod(list, "customContextMenuRequested", Qt::DirectConnection, Q_ARG(QPoint, point));
        return confirmation();
    };

    auto* box = open_delete();
    require(box, "A grouped call row did not open its delete confirmation");
    box->reject();
    require(list->count() == 21, "Cancel deleted grouped call history");
    box = open_delete();
    auto* remove = box ? box->findChild<QPushButton*>("callsDeleteConfirm") : nullptr;
    require(remove, "Grouped deletion has no submit action");
    actions.invalidate();
    remove->click();
    actions.restore();
    require(box->isVisible() && actions.provider->list_call_history({}, 100).entries.size() == 100,
            "An old-account confirmation changed grouped call history");
    remove->click();
    require(wait_for([remove] { return remove->isEnabled(); }) && box->isVisible() && list->count() == 21,
            "Failed atomic deletion closed the confirmation or changed the list");
    require(wait_for([] {
        for (auto* widget : QApplication::allWidgets()) {
            auto* toast = qobject_cast<QLabel*>(widget);
            if (toast && toast->objectName() == "nativeToast" && toast->isVisible()
                && toast->text().contains("Could not delete")) {
                const auto* opacity = qobject_cast<QGraphicsOpacityEffect*>(toast->graphicsEffect());
                return !opacity || opacity->opacity() > .9;
            }
        }
        return false;
    }), "Failed grouped deletion did not show the service error");
    if (!actions.output.isEmpty()) {
        box->window()->grab().save(QDir(actions.output).filePath("calls-grouped-delete-retry.png"));
    }
    remove->click();
    require(wait_for([remove] { return remove->isEnabled(); }) && box->isVisible(),
            "A lost deletion reply closed the confirmation before recovery");
    const auto committed = actions.provider->list_call_history({}, 100);
    require(committed.ok && committed.entries.size() == 20,
            "The lost-reply fixture did not commit the full deletion");
    remove->click();
    require(wait_for([list] { return !confirmation() && list->count() == 20; }),
            "Retry did not delete every call in the grouped row");
    const auto remaining = actions.provider->list_call_history({}, 100);
    require(remaining.ok && remaining.entries.size() == 20, "The grouped deletion was not reflected by the service");
    // Redial uses voice even when the selected history row describes video.
    QListWidgetItem* video_row = nullptr;
    for (int index = 0; index < list->count(); ++index) {
        if (list->item(index)->data(Qt::UserRole + 11).toBool()) {
            video_row = list->item(index);
            break;
        }
    }
    require(video_row, "The redial fixture has no video history row");
    list->scrollToItem(video_row);
    qApp->processEvents();
    const auto point = QPoint(list->viewport()->width() - 36, list->visualItemRect(video_row).center().y());
    const auto global = list->viewport()->mapToGlobal(point);
    QMouseEvent press(QEvent::MouseButtonPress, point, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, point, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(list->viewport(), &press);
    QApplication::sendEvent(list->viewport(), &release);
    require(actions.current_call && wait_for([&] { return !actions.current_call().empty(); }),
            "The Calls redial button did not create a real call");
    const auto call_id = actions.current_call();
    const auto call = actions.provider->get_call(call_id);
    require(call.ok && call.kind == "audio" && call.state == "ringing",
            "Calls redial reused the previous video mode instead of voice");
    QPointer<QWidget> window;
    for (auto* widget : QApplication::allWidgets()) {
        if (widget->objectName() == "nativeCallWindow" && widget->isVisible()) {
            window = widget;
            break;
        }
    }
    auto* camera = window ? window->findChild<QPushButton*>("callCamera") : nullptr;
    auto* hangup = window ? window->findChild<QPushButton*>("callHangup") : nullptr;
    require(camera && !camera->isChecked() && hangup, "Voice redial opened with an active video control");
    if (!actions.output.isEmpty()) {
        window->grab().save(QDir(actions.output).filePath("calls-video-history-voice-redial.png"));
    }
    hangup->click();
    require(wait_for([&] {
        const auto ended = actions.provider->get_call(call_id);
        return (!window || !window->isVisible()) && ended.ok && ended.state == "canceled";
    }), "Redial hangup did not finish the real ringing call");
    require(actions.provider->list_call_history({}, 100).entries.size() == 21,
            "Voice redial did not persist a new call history result");
}

} // namespace telegram_like::client::app_desktop
