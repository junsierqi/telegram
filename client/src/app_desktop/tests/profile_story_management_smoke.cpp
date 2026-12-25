#include "app_desktop/tests/profile_story_management_smoke.h"

#include "app_desktop/desktop_profile_header.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/profile/profile_stories_controller.h"

#include <QAbstractButton>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>

#include <functional>
#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void settle(int milliseconds = 30) {
    QElapsedTimer timer;
    timer.start();
    do {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
    } while (timer.elapsed() < milliseconds);
}

bool wait(const std::function<bool()>& predicate) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < 8000) {
        settle(5);
    }
    return predicate();
}

void key(QWidget* widget, int value) {
    widget->setFocus();
    QKeyEvent event(QEvent::KeyPress, value, Qt::NoModifier);
    QCoreApplication::sendEvent(widget, &event);
    settle();
}

QPushButton* standard_button(QDialog* page, QMessageBox::StandardButton value) {
    for (auto* button : page->findChildren<QPushButton*>()) {
        if (button->property("nativeStandardButton").toInt() == static_cast<int>(value)) {
            return button;
        }
    }
    throw std::runtime_error("Actual native confirmation button missing");
}

void click_bar(NativeStorySelectionBar* bar, NativeStorySelectionAction action) {
    const auto rect = bar->actionRect(action);
    require(bar->isVisible() && bar->isEnabled() && !rect.isEmpty(), "Actual selection action is not visible/enabled");
    auto* button = qobject_cast<QAbstractButton*>(bar->childAt(rect.center()));
    require(button && button->isVisible() && button->isEnabled(), "Actual selection button is not reachable");
    button->click();
    settle();
}

QMenu* visible_menu() {
    for (auto* widget : QApplication::topLevelWidgets()) {
        if (auto* menu = qobject_cast<QMenu*>(widget);
            menu && menu->isVisible() && menu->objectName() == "storyGridContextMenu") {
            return menu;
        }
    }
    return nullptr;
}

void menu_action(QMenu* menu, const QString& text) {
    const QPointer<QMenu> owner(menu);
    for (auto* action : menu->actions()) {
        if (action->text() == text) {
            action->trigger();
            if (owner) {
                owner->close();
            }
            settle();
            return;
        }
    }
    throw std::runtime_error("Actual Story context action missing");
}
} // namespace

void verify_profile_story_management(const ProfileStoriesSmokeActions& actions) {
    const QDir folder(actions.evidence);
    QFile input(folder.filePath("profile-stories-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned management input missing");
    const auto mode = QJsonDocument::fromJson(input.readAll()).object().value("case").toString().mid(7);
    require(QStringList{"delete", "archive", "rollback", "drop", "close", "covered", "switch",
        "pin", "pin-rollback", "pin-drop"}.contains(mode),
        "Unknown owned native Story management scenario");
    require(actions.host && actions.open_profile && actions.active, "Actual native management hooks missing");
    const auto signal = [&](const QString& name) {
        QFile file(folder.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Owned management signal failed");
    };
    const auto exists = [&](const QString& name) { return QFile::exists(folder.filePath(name)); };
    const auto capture = [&](QWidget* widget, const QString& name) {
        require(widget && widget->isVisible(), "Actual management capture target is hidden");
        settle(150);
        require(widget->grab().save(folder.filePath(name + ".png")), "Actual management raw capture failed");
    };
    QPointer<QDialog> page(actions.open_profile());
    require(page, "Actual My Profile did not open for Story management");
    const QPointer<ProfileStoriesController> controller(dynamic_cast<ProfileStoriesController*>(
        page->findChild<QObject*>("projectProfileStoriesController")));
    const QPointer<NativeStoriesPhotoGrid> grid(dynamic_cast<NativeStoriesPhotoGrid*>(
        page->findChild<QWidget*>("profileModalStoriesGrid")));
    const QPointer<NativeStorySelectionBar> bar(dynamic_cast<NativeStorySelectionBar*>(
        page->findChild<QWidget*>("storyGridSelectionBar")));
    require(controller && grid && bar, "Actual profile management controller/grid/bar missing");
    require(wait([&] { return grid->photoCount() == 3; }), "Actual management fixture did not load its own three Stories");
    auto* scroll = page->findChild<QScrollArea*>("profileModalScroll");
    require(scroll, "Actual profile scroll area missing");
    settle(250);
    scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
    settle(150);
    require(grid->visibleRegion().boundingRect().width() > 16 && grid->visibleRegion().boundingRect().height() > 16,
        "Actual Story grid is not reachable through the profile viewport");
    capture(page, "management-before");

    int menu_capture = 0;
    const auto select_two = [&](int first = 0) {
        const auto position = grid->photoRect(first).center();
        QContextMenuEvent context(QContextMenuEvent::Mouse, position, grid->mapToGlobal(position));
        QCoreApplication::sendEvent(grid, &context);
        require(wait([] { return visible_menu() != nullptr; }), "Actual Story context menu did not open");
        for (auto* action : visible_menu()->actions()) {
            require(action->text() != "Forward", "Actual unfinished forwarding capability was advertised");
        }
        capture(visible_menu(), QString("management-menu-%1").arg(++menu_capture));
        menu_action(visible_menu(), "Select");
        key(grid, Qt::Key_Right);
        key(grid, Qt::Key_Space);
        require(wait([&] { return bar->state().count == 2 && bar->isEnabled(); }),
            "Actual keyboard selection did not reach two own Stories");
        for (int index = 0; index < 3; ++index) {
            require(grid->selected(index) == (index == first || index == first + 1),
                "Actual selection chose different visual rows");
        }
        require(bar->state().can_toggle_pin && !bar->actionRect(bar->state().any_pinned
            ? NativeStorySelectionAction::Unpin : NativeStorySelectionAction::Pin).isEmpty(),
            "Actual supported profile pin action is missing");
    };
    select_two(mode.startsWith("pin") ? 1 : 0);
    if (mode.startsWith("pin")) {
        capture(page, "pin-selected");
        click_bar(bar, NativeStorySelectionAction::Pin);
        if (mode == "pin-rollback" || mode == "pin-drop") {
            require(wait([&] {
                auto* status = page ? page->findChild<QLabel*>("profileModalStoriesEmpty") : nullptr;
                return controller && !controller->management_pending() && bar->isEnabled()
                    && bar->state().count == 2 && status && status->isVisible() && !status->text().isEmpty()
                    && scroll->viewport()->rect().contains(QRect(status->mapTo(scroll->viewport(), QPoint()), status->size()));
            }), "Unconfirmed pin did not retain selection/error/retry inside the profile viewport");
            require(grid->photoCount() == 3, "Unconfirmed pin lost actual Story rows");
            capture(page, "pin-error");
            auto* status = page->findChild<QLabel*>("profileModalStoriesEmpty");
            require(status && scroll->viewport()->rect().contains(
                QRect(status->mapTo(scroll->viewport(), QPoint()), status->size())),
                "Captured pin error moved outside the actual profile viewport");
            click_bar(bar, NativeStorySelectionAction::Pin);
        }
        require(wait([&] { return !controller->management_pending() && bar->state().count == 0 && bar->isEnabled(); }),
            "Acknowledged pin did not refresh the real profile");
        select_two();
        require(bar->state().any_pinned, "Authoritative pinned rows did not reach the native selection bar");
        capture(page, "pin-pinned");
        click_bar(bar, NativeStorySelectionAction::Unpin);
        require(wait([&] { return !controller->management_pending() && bar->state().count == 0 && bar->isEnabled(); }),
            "Acknowledged unpin did not refresh the real profile");
        select_two(1);
        require(!bar->state().any_pinned, "Native unpin retained stale pinned flags");
        capture(page, "pin-after");
        page->reject();
        std::cout << "[ok] actual native Story management " << mode.toStdString() << '\n';
        return;
    }
    // Exercise a real range preview and Escape rather than editing model state.
    const auto from = grid->photoRect(0).center();
    const auto to = grid->photoRect(2).center();
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(from), QPointF(grid->mapToGlobal(from)),
        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(grid, &press);
    QMouseEvent move(QEvent::MouseMove, QPointF(to), QPointF(grid->mapToGlobal(to)),
        Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(grid, &move);
    key(grid, Qt::Key_Escape);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(to), QPointF(grid->mapToGlobal(to)),
        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(grid, &release);
    require(page && page->isVisible() && bar->state().count == 0, "Range Escape closed the page or retained a selection");
    select_two();
    capture(page, "management-selected");
    const auto action = mode == "archive" ? NativeStorySelectionAction::Archive : NativeStorySelectionAction::Delete;
    click_bar(bar, action);
    QPointer<QDialog> confirmation(actions.active());
    require(confirmation && confirmation != page && confirmation->objectName() == "storyGridConfirmModal",
        "Actual source-shaped Story confirmation missing");
    capture(confirmation, "management-confirmation");
    standard_button(confirmation, QMessageBox::No)->click();
    require(wait([&] { return page && page->isVisible() && bar->state().count == 2 && bar->isEnabled(); }),
        "Cancelled native Story management lost the selection or left it disabled");
    require(grid->photoCount() == 3 && !controller->management_pending(), "Cancel changed the actual Story projection");
    signal("management-cancelled");
    click_bar(bar, action);
    confirmation = actions.active();
    require(confirmation && confirmation != page && confirmation->objectName() == "storyGridConfirmModal",
        "Retryable actual Story confirmation missing");
    standard_button(confirmation, QMessageBox::Yes)->click();
    if (mode == "rollback" || mode == "drop") {
        require(wait([&] {
            const auto* error = confirmation ? confirmation->findChild<QLabel*>("nativeMessageError") : nullptr;
            return error && error->isVisible() && !error->text().isEmpty()
                && !confirmation->property("projectStoryManagementSaving").toBool();
        }), "Real failed/uncertain Story request did not retain its native error and retry");
        require(controller->management_pending() && grid->photoCount() == 3 && bar->state().count == 2,
            "Unconfirmed native result was presented as an authoritative list update");
        capture(confirmation, "management-error");
        standard_button(confirmation, QMessageBox::Yes)->click();
    }
    QPointer<QDialog> cover;
    QPointer<QDialog> replacement;
    QPointer<NativeStoriesPhotoGrid> replacement_grid;
    if (mode == "close" || mode == "covered" || mode == "switch") {
        require(wait([&] { return exists("management-held"); }), "Actual committed management reply was not held");
        if (mode == "close") {
            page->reject();
        } else if (mode == "covered") {
            require(static_cast<bool>(actions.cover), "Owned cover hook missing");
            cover = actions.cover();
            require(cover && actions.active() == cover, "Unrelated covering sheet was not active");
            capture(cover, "management-covered");
        } else {
            require(static_cast<bool>(actions.switch_account), "Actual distinct-account switch hook missing");
            actions.switch_account();
            QFile witness(folder.filePath("management-account-switch.json"));
            require(witness.open(QIODevice::ReadOnly), "Actual Story account switch witness missing");
            const auto account = QJsonDocument::fromJson(witness.readAll()).object();
            require(account.value("source_actor").toString() == "u_alice"
                && account.value("target_actor").toString() == "u_bob", "Actual Story account identity did not change");
            for (const auto* field : {"provider_changed", "session_changed", "generation_changed", "source_retained",
                     "source_store_preserved", "independent_store", "canonical_target", "source_request_pending"}) {
                require(account.value(QLatin1String(field)).isBool() && account.value(QLatin1String(field)).toBool(),
                    "Actual Story account isolation witness failed");
            }
            replacement = actions.open_profile();
            replacement_grid = replacement ? dynamic_cast<NativeStoriesPhotoGrid*>(
                replacement->findChild<QWidget*>("profileModalStoriesGrid")) : nullptr;
            require(replacement && replacement_grid && wait([&] { return replacement_grid->photoCount() == 2; }),
                "Actual Bob profile did not load its independent two Stories");
        }
        signal("management-release");
        require(wait([&] { return exists("management-released"); }), "Owned committed management reply was not released");
    }
    if (mode == "close") {
        settle(500);
        require((!page || !page->isVisible()) && (!confirmation || !confirmation->isVisible()),
            "Closed Story profile/confirmation was reopened by its old reply");
        capture(actions.host, "management-after-close");
    } else if (mode == "switch") {
        settle(500);
        require(replacement && actions.active() == replacement && replacement_grid->photoCount() == 2,
            "Old Story management reply replaced the actual Bob profile");
        require(!page || !page->isVisible(), "Old Alice profile remained visible in the switched view");
        capture(replacement, "management-after-switch");
        replacement->reject();
    } else {
        const bool refreshed = wait([&] {
            return controller && !controller->management_pending() && grid->photoCount() == 1;
        });
        if (!refreshed) {
            const auto* active = actions.active();
            const auto* error = confirmation ? confirmation->findChild<QLabel*>("nativeMessageError") : nullptr;
            const auto* status = page ? page->findChild<QLabel*>("profileModalStoriesEmpty") : nullptr;
            const QJsonObject details{
                {"case", mode}, {"page_exists", bool(page)}, {"page_visible", page && page->isVisible()},
                {"controller_exists", bool(controller)},
                {"management_pending", controller && controller->management_pending()},
                {"grid_count", grid ? grid->photoCount() : -1},
                {"selection_count", bar ? bar->state().count : -1},
                {"active_dialog", active ? active->objectName() : QString()},
                {"confirmation_exists", bool(confirmation)},
                {"confirmation_visible", confirmation && confirmation->isVisible()},
                {"saving", confirmation && confirmation->property("projectStoryManagementSaving").toBool()},
                {"confirmation_error", error ? error->text() : QString()},
                {"profile_status", status ? status->text() : QString()},
                {"page_actor", page ? page->property("nativeProfileAccountId").toString() : QString()},
                {"page_generation", page ? QJsonValue::fromVariant(page->property("nativeProfileAccountGeneration"))
                                         : QJsonValue()}};
            QFile file(folder.filePath("management-failure.json"));
            if (file.open(QIODevice::WriteOnly)) {
                file.write(QJsonDocument(details).toJson());
            }
            if (actions.host && actions.host->isVisible()) {
                actions.host->grab().save(folder.filePath("management-failure.png"));
            }
        }
        require(refreshed,
            "Actual committed management did not refresh its exact remaining profile row");
        if (mode == "covered") {
            require(cover && actions.active() == cover, "Covered ACK dismissed an unrelated top sheet");
            cover->reject();
        }
        require(page && wait([&] { return page->isVisible() && bar->state().count == 0; }),
            "Actual ACK did not clear selection on the returning own profile");
        capture(page, "management-after");
        page->reject();
    }
    std::cout << "[ok] actual native Story management " << mode.toStdString() << '\n';
}
} // namespace telegram_like::client::app_desktop
