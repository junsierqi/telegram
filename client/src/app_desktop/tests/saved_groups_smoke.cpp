#include "app_desktop/tests/saved_groups_smoke.h"

#include "app_desktop/saved_messages/saved_groups_widgets.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QScrollBar>

#include <set>
#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void wait(const std::function<bool()>& ready) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!ready() && elapsed.elapsed() < 10000) {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    require(ready(), "Actual Saved group native workflow timed out");
}

void click(QListWidget* list, const QString& id) {
    QListWidgetItem* row = nullptr;
    for (int index = 0; index < list->count(); ++index) {
        if (list->item(index)->data(Qt::UserRole).toString() == id) {
            row = list->item(index);
            break;
        }
    }
    require(row, "Actual Saved group row missing");
    list->scrollToItem(row);
    const auto point = list->visualItemRect(row).center();
    const QPointF global = list->viewport()->mapToGlobal(point);
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), global, Qt::LeftButton,
                      Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), global, Qt::LeftButton,
                        Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(list->viewport(), &press);
    QApplication::sendEvent(list->viewport(), &release);
}

bool capture(QWidget* host, const QString& path) {
    QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    QApplication::processEvents(QEventLoop::AllEvents, 20);
    return host->grab().save(path);
}
} // namespace

void verify_saved_groups(const SavedGroupsSmokeActions& actions) {
    QFile input(QDir(actions.evidence).filePath("saved-groups-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned Saved native input missing");
    const auto expected = QJsonDocument::fromJson(input.readAll()).object();
    const auto groups = expected["groups"].toArray();
    require(!groups.isEmpty() && actions.host && actions.controller, "Saved native workflow not configured");
    actions.host->resize(1180, 800);
    actions.open_info();
    wait([&] { return actions.controller->groups().ok && !actions.controller->groups_loading(); });
    auto* panel = dynamic_cast<SavedGroupsPanel*>(actions.host->findChild<QWidget*>("savedGroupsPanel"));
    auto* history = dynamic_cast<SavedGroupHistoryWidget*>(actions.host->findChild<QWidget*>("savedGroupHistory"));
    require(panel && history && panel->isVisible(), "Actual Saved info panel not visible");
    auto* rows = panel->rows;
    require(rows->count() == groups.size(), "Actual Saved info rows differ from real service");
    require(capture(actions.host, QDir(actions.evidence).filePath("saved-groups-info.png")),
            "Saved native Info frame failed");
    auto regular_cursors = actions.sync_cursors();
    QString available_source_group;
    int history_pages = 0;
    for (const auto& value : groups) {
        const auto group = value.toObject();
        const auto id = group["group_id"].toString();
        click(rows, id);
        wait([&] {
            return actions.controller->history().ok && !actions.controller->history_loading()
                && actions.controller->selected_group_id() == id.toStdString();
        });
        require(history->isVisible(), "Group history opened outside actual main chat surface");
        int pages = 0;
        while (actions.controller->history().conversation.has_more) {
            require(++pages < 10, "Actual Saved history paging did not terminate");
            auto* scrollbar = history->messages()->verticalScrollBar();
            if (scrollbar->value() == 0) {
                scrollbar->setValue(1);
            }
            scrollbar->setValue(0);
            wait([&] { return !actions.controller->history_loading(); });
            require(actions.controller->history_error().empty(), "Actual older history failed");
            ++history_pages;
        }
        std::set<QString> wanted;
        for (const auto& message : group["message_ids"].toArray()) {
            wanted.insert(message.toString());
        }
        std::set<QString> displayed;
        auto* model = history->messages()->model();
        for (int row = 0; row < model->rowCount(); ++row) {
            const auto message = model->index(row, 0).data(BubbleMessageModel::MessageIdRole).toString();
            if (!message.isEmpty()) {
                displayed.insert(message);
            }
            const auto forwarded = model->index(row, 0).data(BubbleMessageModel::ForwardedFromRole).toString();
            for (const auto& metadata : groups) {
                const auto peer = metadata.toObject();
                const auto user = peer["peer_user_id"].toString();
                if (!user.isEmpty() && peer["kind"].toString() != "notes"
                        && peer["title"].toString() != user) {
                    require(forwarded != user, "Known public Saved author rendered as a raw identifier");
                }
            }
        }
        require(displayed == wanted, "Actual bubble model lost or mixed Saved group messages");
        if (group["kind"].toString() == "notes") {
            const auto oldest = actions.controller->history().conversation.messages.front().message_id;
            history->messages()->verticalScrollBar()->setValue(0);
            QString visible_anchor;
            int anchor_top = 0;
            for (int row = 0; row < model->rowCount(); ++row) {
                const auto index = model->index(row, 0);
                const auto message = index.data(BubbleMessageModel::MessageIdRole).toString();
                const auto rectangle = history->messages()->visualRect(index);
                if (!message.isEmpty() && rectangle.intersects(history->messages()->viewport()->rect())) {
                    visible_anchor = message;
                    anchor_top = rectangle.top();
                    break;
                }
            }
            require(!visible_anchor.isEmpty(), "Native older Saved viewport has no anchor message");
            QFile ready(QDir(actions.evidence).filePath("saved-live-refresh-ready.txt"));
            require(ready.open(QIODevice::WriteOnly), "Could not signal owned live Saved fixture");
            ready.write("ready\n");
            ready.close();
            const auto receipt_path = QDir(actions.evidence).filePath("saved-live-refresh-receipt.json");
            wait([&] { return QFile::exists(receipt_path); });
            QFile receipt(receipt_path);
            require(receipt.open(QIODevice::ReadOnly), "Actual remote Saved receipt unavailable");
            const auto sent = QJsonDocument::fromJson(receipt.readAll()).object();
            const auto new_id = sent["message_id"].toString();
            require(!new_id.isEmpty(), "Actual remote Saved mutation failed");
            wanted.insert(new_id);
            wait([&] {
                std::set<QString> current;
                for (int row = 0; row < model->rowCount(); ++row) {
                    const auto message = model->index(row, 0).data(BubbleMessageModel::MessageIdRole).toString();
                    if (!message.isEmpty()) {
                        current.insert(message);
                    }
                }
                return !actions.controller->history_loading() && current == wanted;
            });
            require(actions.controller->history().conversation.messages.front().message_id == oldest,
                    "Real Saved push dropped previously loaded older range");
            bool anchor_retained = false;
            for (int row = 0; row < model->rowCount(); ++row) {
                const auto index = model->index(row, 0);
                if (index.data(BubbleMessageModel::MessageIdRole).toString() == visible_anchor) {
                    anchor_retained = std::abs(history->messages()->visualRect(index).top() - anchor_top) <= 2;
                    break;
                }
            }
            require(anchor_retained, "Live Saved refresh moved the visible older-message anchor");
            // The real push advances ordinary sync; grouped reads preserve its new cursor.
            regular_cursors = actions.sync_cursors();
            require(capture(actions.host, QDir(actions.evidence).filePath("saved-group-live-range.png")),
                    "Actual live Saved range frame failed");
            const auto background = history->messages()->palette().color(QPalette::Base);
            actions.toggle_theme();
            wait([&] { return history->messages()->palette().color(QPalette::Base) != background; });
            require(history->isVisible() && actions.sync_cursors() == regular_cursors,
                    "Live theme switch replaced grouped route or ordinary cursors");
            actions.toggle_theme();
            wait([&] { return history->messages()->palette().color(QPalette::Base) == background; });
        }
        auto* hidden = history->findChild<QLabel*>("savedGroupHiddenAuthor");
        auto* source = history->findChild<QPushButton*>("savedGroupOpenSource");
        const bool hidden_author = group["kind"].toString() == "hidden_author";
        require(hidden && source && hidden->isVisible() == hidden_author,
                "Native hidden-author bottom controls differ from source condition");
        require(!hidden_author || !source->isVisible(), "Hidden author exposes source navigation");
        if (source->isVisible() && group["can_open_source"].toBool()) {
            available_source_group = id;
        }
        require(actions.sync_cursors() == regular_cursors,
                "Partial grouped history changed ordinary conversation sync cursors");
        require(capture(actions.host, QDir(actions.evidence).filePath("saved-group-" + group["kind"].toString() + ".png")),
                "Actual Saved history frame failed");
        if (group["kind"].toString() == "notes") {
            require(source->isVisible(), "Source My Notes Open Chat control missing");
            source->click();
            require(!history->isVisible() && actions.controller->selected_group_id().empty()
                    && actions.sync_cursors() == regular_cursors,
                    "My Notes Open Chat did not restore ordinary Saved history");
            continue;
        }
        auto* back = history->findChild<QToolButton*>("savedGroupBack");
        require(back, "Native Saved history back button missing");
        if (hidden_author) {
            history->messages()->setFocus();
            QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QApplication::sendEvent(history->messages(), &escape);
        } else {
            back->click();
        }
        require(!history->isVisible() && actions.controller->selected_group_id().empty()
                && actions.sync_cursors() == regular_cursors,
                "Saved history back did not restore ordinary account history");
    }
    require(history_pages > 0, "Real native older Saved history path was not exercised");
    require(!available_source_group.isEmpty(), "Owned fixture lacks authorized source navigation");
    click(rows, available_source_group);
    wait([&] { return actions.controller->history().ok && !actions.controller->history_loading(); });
    history->findChild<QPushButton*>("savedGroupOpenSource")->click();
    require(!history->isVisible() && !actions.controller->is_open(), "Source action did not leave grouped route");
    actions.restore_saved();
    actions.open_info();
    wait([&] { return actions.controller->groups().ok && !actions.controller->groups_loading(); });
    click(rows, groups.first().toObject()["group_id"].toString());
    wait([&] { return actions.controller->history().ok && !actions.controller->history_loading(); });
    actions.invalidate_context();
    require(!actions.controller->is_open() && !history->isVisible() && !actions.controller->history().ok,
            "Session generation invalidation retained a foreign grouped route");
    std::cout << "Actual native Saved groups list/bubbles/paging/back/source/sync isolation/context passed\n";
}
} // namespace telegram_like::client::app_desktop
