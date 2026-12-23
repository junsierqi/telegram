#include "app_desktop/tests/call_message_smoke.h"

#include "app_desktop/bubble_list_view.h"
#include "app_desktop/design_tokens.h"

#include <QAction>
#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <iostream>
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
    while (!ready() && timer.elapsed() < 10000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(4);
    }
    return ready();
}

QModelIndex message_index(BubbleListView* view, const QString& id) {
    for (int row = 0; row < view->model()->rowCount(); ++row) {
        const auto index = view->model()->index(row, 0);
        if (index.data(BubbleMessageModel::MessageIdRole).toString() == id) {
            return index;
        }
    }
    return {};
}

QWidget* visible_widget(const char* name) {
    for (auto* widget : QApplication::allWidgets()) {
        if (widget->objectName() == QLatin1String(name) && widget->isVisible()) {
            return widget;
        }
    }
    return nullptr;
}

void click(QWidget* widget, QPoint point) {
    const auto global = widget->mapToGlobal(point);
    QMouseEvent press(QEvent::MouseButtonPress, point, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, point, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(widget, &press);
    QApplication::sendEvent(widget, &release);
}

QStringList menu(const std::function<void()>& open, const QString& trigger = {}) {
    QStringList labels;
    bool found = false;
    QTimer timer;
    timer.setInterval(5);
    QObject::connect(&timer, &QTimer::timeout, &timer, [&] {
        auto* popup = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (!popup) {
            for (auto* widget : QApplication::allWidgets()) {
                auto* candidate = qobject_cast<QMenu*>(widget);
                if (candidate && candidate->isVisible()) {
                    popup = candidate;
                    break;
                }
            }
        }
        if (!popup) {
            return;
        }
        timer.stop();
        found = true;
        QPointer<QAction> chosen;
        for (auto* action : popup->actions()) {
            if (action->isVisible() && !action->isSeparator()) {
                labels.push_back(action->text());
                if (action->text() == trigger) {
                    chosen = action;
                }
            }
        }
        popup->close();
        if (chosen) {
            chosen->trigger();
        }
    });
    timer.start();
    open();
    timer.stop();
    require(found && (trigger.isEmpty() || labels.contains(trigger)), "Actual native menu action missing");
    return labels;
}
} // namespace

void verify_call_messages(const CallMessageSmokeActions& actions) {
    std::cout << "[call-messages] native fixture entered\n";
    require(actions.host && actions.timeline && actions.provider, "Call-message test is not attached");
    QFile file(QDir(actions.evidence).filePath("fixture.json"));
    require(file.open(QIODevice::ReadOnly), "Call-message fixture metadata missing");
    const auto fixture = QJsonDocument::fromJson(file.readAll()).object();
    require(design::is_dark_theme() == (fixture.value("theme").toString() == QStringLiteral("dark")),
            "Actual desktop theme differs from the requested fixture");
    const auto cards = fixture.value("cards").toArray();
    require(cards.size() >= 6, "Call-message fixture does not cover terminal variants");
    auto* view = actions.timeline;
    auto* delegate = dynamic_cast<BubbleDelegate*>(view->itemDelegate());
    require(delegate, "Native bubble delegate missing");
    for (const auto& value : cards) {
        const auto card = value.toObject();
        const auto id = card.value("message_id").toString();
        require(wait_for([&] { return message_index(view, id).isValid(); }), "Real call message not synchronized");
        const auto index = message_index(view, id);
        require(index.data(BubbleMessageModel::CallMessageRole).toBool() &&
                    index.data(BubbleMessageModel::TextRole).toString() == card.value("title").toString(),
                "Real terminal call title differs from pinned source");
        view->scrollTo(index, QAbstractItemView::PositionAtCenter);
        qApp->processEvents();
        QStyleOptionViewItem option;
        option.widget = view;
        option.rect = view->visualRect(index);
        const auto bounds = delegate->call_card_rect(option, index);
        require(bounds.height() == 56 && bounds.width() == 240, "Call card lost source 240x56 geometry");
        require(view->selectMessage(id), "Call card cannot be selected");
        const auto* global_forward = actions.host->findChild<QAbstractButton*>("selectionSendNow");
        const auto* stage = actions.host->findChild<QWidget*>("chatHeaderStage");
        const auto* header = stage
            ? stage->findChild<QWidget*>("scheduledSelectionHeader", Qt::FindDirectChildrenOnly)
            : nullptr;
        require(header, "Actual call-message timeline selection header missing");
        const auto* forward = header->findChild<QAbstractButton*>("selectionSendNow", Qt::FindDirectChildrenOnly);
        const auto* remove = header->findChild<QAbstractButton*>("selectionDelete", Qt::FindDirectChildrenOnly);
        std::cout << "[call-messages] selection owner=" << header->objectName().toStdString()
                  << " global_forward_owner="
                  << (global_forward ? global_forward->parent()->objectName().toStdString() : "missing")
                  << " forward_hidden=" << (forward && forward->isHidden())
                  << " delete_hidden=" << (!remove || remove->isHidden()) << '\n';
        require(forward && forward->isHidden() && remove && !remove->isHidden(),
                "Call selection retained Forward or lost Delete in the source top bar");
        view->clearMessageSelection(false);
    }
    const auto plain = message_index(view, fixture.value("plain_message_id").toString());
    require(plain.isValid() && !plain.data(BubbleMessageModel::CallMessageRole).toBool(),
            "Ordinary call-like text became a trusted card");
    const auto reply = message_index(view, fixture.value("reply_message_id").toString());
    require(reply.isValid() && reply.data(BubbleMessageModel::ReplyToTextRole).toString()
                == QStringLiteral("Outgoing video call"), "Call reply quote used the compatibility fallback");
    view->scrollToTop();
    qApp->processEvents();
    actions.host->grab().save(QDir(actions.evidence).filePath("call-messages.png"));
    view->scrollToBottom();
    qApp->processEvents();
    actions.host->grab().save(QDir(actions.evidence).filePath("call-messages-bottom.png"));
    std::cout << "[call-messages] all typed card labels, sizes and selection verified\n";

    const auto incoming = fixture.value("incoming_message_id").toString();
    const auto open_message_menu = [&] {
        const auto index = message_index(view, incoming);
        view->scrollTo(index, QAbstractItemView::PositionAtCenter);
        qApp->processEvents();
        const auto point = view->visualRect(index).center();
        QContextMenuEvent event(QContextMenuEvent::Mouse, point, view->viewport()->mapToGlobal(point));
        QApplication::sendEvent(view->viewport(), &event);
    };
    const auto labels = menu(open_message_menu);
    std::cout << "[call-messages] actual message context menu opened\n";
    require(labels.contains("Reply") && labels.contains("Delete") && labels.contains("Select") &&
                !labels.contains("Edit") && !labels.contains("Forward") && !labels.contains("Pin"),
            "Call card exposes unsupported native menu actions");

    const auto check_jump = [&](bool context) {
        QPointer<QDialog> page = actions.open_calls();
        auto* list = page ? page->findChild<QListWidget*>("callsHistoryList") : nullptr;
        require(list && wait_for([&] { return list->count() > 0; }), "Actual Calls list not loaded");
        QListWidgetItem* grouped = nullptr;
        for (int row = 0; row < list->count(); ++row) {
            if (list->item(row)->data(Qt::UserRole + 12).toStringList().size() >= 3) {
                grouped = list->item(row);
                break;
            }
        }
        require(grouped, "Same-time call group missing");
        const auto history = actions.provider->list_call_history({}, 100);
        QStringList ids;
        for (const auto& call : history.entries) {
            if (grouped->data(Qt::UserRole + 12).toStringList().contains(QString::fromStdString(call.call_id))) {
                ids.push_back(QString::fromStdString(call.message_id));
            }
        }
        const auto expected = actions.latest_message(ids);
        require(!expected.isEmpty(), "Group has no actual message target");
        list->scrollToItem(grouped);
        qApp->processEvents();
        const auto point = list->visualItemRect(grouped).center();
        page->grab().save(QDir(actions.evidence).filePath(context ? "calls-context.png" : "calls-linked-group.png"));
        if (context) {
            menu([&] {
                QMetaObject::invokeMethod(list, "customContextMenuRequested", Qt::DirectConnection, Q_ARG(QPoint, point));
            }, "Show in Chat");
        } else {
            click(list->viewport(), point);
        }
        require(wait_for([&] {
            const auto index = message_index(view, expected);
            return (!page || !page->isVisible()) && index.isValid()
                && index.data(BubbleMessageModel::FocusedRole).toBool();
        }), "Calls did not focus the actual newest grouped message");
    };
    check_jump(false);
    check_jump(true);
    std::cout << "[call-messages] grouped row/context navigation verified\n";

    {
        QPointer<QDialog> page = actions.open_calls();
        auto* list = page ? page->findChild<QListWidget*>("callsHistoryList") : nullptr;
        require(list && wait_for([&] { return list->count() > 0; }), "Linked Calls delete list missing");
        QListWidgetItem* grouped = nullptr;
        for (int row = 0; row < list->count(); ++row) {
            if (list->item(row)->data(Qt::UserRole + 12).toStringList().size() >= 3) {
                grouped = list->item(row);
                break;
            }
        }
        require(grouped, "Linked call group missing before deletion");
        list->scrollToItem(grouped);
        qApp->processEvents();
        const auto point = list->visualItemRect(grouped).center();
        menu([&] {
            QMetaObject::invokeMethod(list, "customContextMenuRequested", Qt::DirectConnection, Q_ARG(QPoint, point));
        }, "Delete");
        QPointer<QDialog> remove = qobject_cast<QDialog*>(visible_widget("deleteCallModal"));
        QPointer<QPushButton> submit = remove ? remove->findChild<QPushButton*>("callsDeleteConfirm") : nullptr;
        auto* everyone = remove ? remove->findChild<QCheckBox*>("callsDeleteForEveryone") : nullptr;
        require(submit && everyone, "Linked Calls confirmation missing");
        everyone->setChecked(false);
        submit->click();
        require(wait_for([&] { return submit && submit->isEnabled(); }) && remove && remove->isVisible(),
                "Failed linked call deletion lost its confirmation");
        submit->click();
        require(wait_for([&] { return submit && submit->isEnabled(); }) && remove && remove->isVisible(),
                "Lost linked call deletion reply lost its retry");
        for (const auto& id : fixture.value("group_message_ids").toArray()) {
            const auto current = message_index(view, id.toString());
            require(!current.isValid() || current.data(BubbleMessageModel::DeletedRole).toBool(),
                    "Committed private Calls deletion left its chat message visible");
        }
        remove->grab().save(QDir(actions.evidence).filePath("call-group-lost-ack-retry.png"));
        submit->click();
        require(wait_for([&] { return !remove || !remove->isVisible(); }),
                "Linked Calls retry could not recover after push removed its targets");
        if (page) {
            page->reject();
        }
        qApp->processEvents();
    }
    std::cout << "[call-messages] linked Calls rollback and lost-ack retry verified\n";

    const auto video = fixture.value("video_message_id").toString();
    auto index = message_index(view, video);
    view->scrollTo(index, QAbstractItemView::PositionAtCenter);
    qApp->processEvents();
    QStyleOptionViewItem option;
    option.widget = view;
    option.rect = view->visualRect(index);
    click(view->viewport(), delegate->call_card_rect(option, index).center());
    require(wait_for([&] { return !actions.current_call().isEmpty(); }), "Card did not create a real call");
    const auto call = actions.provider->get_call(actions.current_call().toStdString());
    require(call.ok && call.kind == "video", "Video card redial lost its original kind");
    QPointer<QWidget> window = visible_widget("nativeCallWindow");
    auto* hangup = window ? window->findChild<QPushButton*>("callHangup") : nullptr;
    require(hangup, "Actual card redial window missing");
    window->grab().save(QDir(actions.evidence).filePath("call-card-video-redial.png"));
    hangup->click();
    require(wait_for([&] { return !window || !window->isVisible(); }), "Card redial did not hang up");
    std::cout << "[call-messages] actual video-card redial verified\n";

    menu(open_message_menu, "Delete");
    auto* remove = qobject_cast<QDialog*>(visible_widget("deleteMessageModal"));
    auto* revoke = remove ? remove->findChild<QCheckBox*>("deleteForEveryone") : nullptr;
    require(revoke, "Incoming real call has no shared-delete choice");
    revoke->setChecked(true);
    actions.confirm_delete(remove);
    require(wait_for([&] {
        const auto current = message_index(view, incoming);
        return actions.delete_idle() && (!current.isValid() || current.data(BubbleMessageModel::DeletedRole).toBool());
    }), "Actual shared call-message delete failed");
    const auto remaining = actions.provider->list_call_history({}, 100);
    const auto removed_call = fixture.value("incoming_call_id").toString().toStdString();
    require(remaining.ok && std::none_of(remaining.entries.begin(), remaining.entries.end(), [&](const auto& item) {
        return item.call_id == removed_call;
    }), "Chat delete retained linked Calls history");
    actions.host->grab().save(QDir(actions.evidence).filePath("call-message-deleted.png"));
}
} // namespace telegram_like::client::app_desktop
