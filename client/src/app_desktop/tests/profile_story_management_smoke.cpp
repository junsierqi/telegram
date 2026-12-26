#include "app_desktop/tests/profile_story_management_smoke.h"

#include "app_desktop/desktop_profile_header.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/desktop_stories_viewer.h"
#include "app_desktop/profile/profile_stories_controller.h"
#include "app_desktop/profile/profile_story_collections_controller.h"
#include "app_desktop/profile/profile_story_albums_controller.h"

#include <QAbstractButton>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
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
#include <QTimer>

#include <algorithm>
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
class StoryActivationRecorder final : public QObject {
public:
    StoryActivationRecorder() {
        clock_.start();
        qApp->installEventFilter(this);
    }
    ~StoryActivationRecorder() override {
        qApp->removeEventFilter(this);
    }
    void record(const QString& phase, const QString& object = {}, int type = -1) {
        const auto* active = QApplication::activeWindow();
        events_.push_back(QJsonObject{{"phase", phase}, {"object", object}, {"event", type},
            {"elapsed_ms", clock_.elapsed()}, {"application_state", int(QApplication::applicationState())},
            {"active_window", active ? active->objectName() : QString()}});
    }
    void begin_settle() {
        last_activation_ms_ = clock_.elapsed();
    }
    [[nodiscard]] bool settled() const {
        return clock_.elapsed() - last_activation_ms_ >= 250;
    }
    void save(const QString& path) const {
        QFile file(path);
        require(file.open(QIODevice::WriteOnly), "Owned Story activation trace missing");
        require(file.write(QJsonDocument(events_).toJson()) > 0, "Owned Story activation trace truncated");
    }
protected:
    bool eventFilter(QObject* object, QEvent* event) override {
        if (event->type() == QEvent::WindowActivate || event->type() == QEvent::WindowDeactivate
            || event->type() == QEvent::ApplicationActivate || event->type() == QEvent::ApplicationDeactivate) {
            last_activation_ms_ = clock_.elapsed();
            record("event", object->objectName(), int(event->type()));
        }
        return false;
    }
private:
    QElapsedTimer clock_;
    qint64 last_activation_ms_ = 0;
    QJsonArray events_;
};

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
void verify_story_archive(const ProfileStoriesSmokeActions& actions) {
    const QDir folder(actions.evidence);
    QFile input(folder.filePath("profile-stories-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned archive input missing");
    const auto mode = QJsonDocument::fromJson(input.readAll()).object().value("case").toString().mid(8);
    require(QStringList{"post", "archive", "delete", "pin", "rollback", "drop", "capability-failure",
        "pagination", "media", "close", "covered", "switch", "empty"}.contains(mode), "Unknown archive case");
    const auto signal = [&](const QString& name) {
        QFile file(folder.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Archive fixture signal failed");
    };
    const auto exists = [&](const QString& name) { return QFile::exists(folder.filePath(name)); };
    const auto capture = [&](QWidget* widget, const QString& name) {
        require(widget && widget->isVisible(), "Archive capture target hidden");
        settle(350);
        require(widget->grab().save(folder.filePath("archive-" + name + ".png")), "Archive raw capture failed");
    };
    QPointer<QDialog> profile(actions.open_profile());
    require(profile, "Actual My Profile missing");
    auto* entry = dynamic_cast<NativeSettingsRow*>(profile->findChild<QWidget*>("profileStoryArchive"));
    require(entry && wait([&] { return entry->isVisible(); }), "Real nonempty archive entry missing");
    auto* profile_scroll = profile->findChild<QScrollArea*>("profileModalScroll");
    require(profile_scroll, "Archive entry profile scroll missing");
    profile_scroll->ensureWidgetVisible(entry);
    settle(50);
    require(entry->visibleRegion().boundingRect().height() > 16, "Archive entry was outside its viewport");
    capture(profile, "parent-before");
    signal("archive-entry-ready");
    entry->click();
    QPointer<QDialog> page(actions.active());
    require(page && page != profile && page->objectName() == "storyArchiveModal", "Real archive route missing");
    const QPointer<ProfileStoriesController> controller(dynamic_cast<ProfileStoriesController*>(
        page->findChild<QObject*>("projectProfileStoriesController")));
    const QPointer<NativeStoriesPhotoGrid> grid(dynamic_cast<NativeStoriesPhotoGrid*>(
        page->findChild<QWidget*>("profileModalStoriesGrid")));
    const QPointer<NativeStorySelectionBar> bar(dynamic_cast<NativeStorySelectionBar*>(
        page->findChild<QWidget*>("storyGridSelectionBar")));
    auto* status = page->findChild<QLabel*>("profileModalStoriesEmpty");
    auto* scroll = page->findChild<QScrollArea*>();
    require(controller && grid && bar && status && scroll, "Real archive projection missing");
    require(wait([&] { return grid->photoCount() == (mode == "pagination" ? 50 : 3); }), "Real archive rows missing");
    for (auto* timer : controller->findChildren<QTimer*>(QString(), Qt::FindDirectChildrenOnly)) {
        require(timer->interval() == 15000, "Archive periodic interval changed");
        timer->stop();
    }
    capture(page, "before");
    int menu_capture = 0;
    const auto select = [&](int index) {
        scroll->ensureWidgetVisible(grid, 0, 0);
        const auto position = grid->photoRect(index).center();
        QContextMenuEvent event(QContextMenuEvent::Mouse, position, grid->mapToGlobal(position));
        QCoreApplication::sendEvent(grid, &event);
        require(wait([] { return visible_menu() != nullptr; }), "Archive context menu missing");
        capture(visible_menu(), QString("menu-%1").arg(++menu_capture));
        menu_action(visible_menu(), "Select");
        require(wait([&] { return bar->state().count == 1; }), "Archive selection missing");
    };
    if (mode == "pagination") {
        auto* more = page->findChild<QPushButton*>("profileStoriesMore");
        require(more && more->isVisible(), "Archive second page missing");
        more->click();
        require(wait([&] { return grid->photoCount() == 52 && more->isHidden(); }), "Archive pagination incomplete");
        controller->refresh();
        require(wait([&] { return more->isEnabled() && grid->photoCount() == 52; }),
            "Archive refresh lost loaded pages");
    } else if (mode == "media") {
        StoryActivationRecorder activation;
        activation.record("before-open");
        const auto position = grid->photoRect(0).center();
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(position), QPointF(grid->mapToGlobal(position)),
            Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(position), QPointF(grid->mapToGlobal(position)),
            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(grid, &press);
        QCoreApplication::sendEvent(grid, &release);
        QPointer<NativeStoriesPhotoViewer> viewer;
        require(wait([&] {
            for (auto* widget : actions.host->findChildren<QWidget*>()) {
                if (auto* candidate = dynamic_cast<NativeStoriesPhotoViewer*>(widget); candidate && candidate->isVisible()) {
                    viewer = candidate;
                    return true;
                }
            }
            return false;
        }), "Archive media viewer missing");
        // A queued window deactivation can arrive after the sheet is shown.
        // Drive the owned Qt window after that transition has settled; use one
        // original eight-second budget for data, activation and the first frame.
        QElapsedTimer first_frame_clock;
        first_frame_clock.start();
        const auto await_frame = [&](const std::function<bool()>& predicate) {
            while (!predicate() && first_frame_clock.elapsed() < 8000) {
                settle(5);
            }
            return predicate();
        };
        const bool cached = await_frame([&] {
            return viewer && viewer->currentPhoto().video && viewer->currentPhoto().video->cached;
        });
        activation.record(cached ? "media-cache-ready" : "media-cache-wait-exhausted");
        activation.begin_settle();
        if (cached && await_frame([&] { return activation.settled(); })) {
            activation.record("before-owned-window-activation");
            QApplication::setActiveWindow(actions.host->window());
            activation.record("after-owned-window-activation");
        }
        const bool decoded = await_frame([&] { return viewer && !viewer->currentMediaFrame().isNull(); });
        activation.record("after-frame-wait");
        activation.save(folder.filePath("archive-media-activation.json"));
        if (!decoded) {
            QFile details(folder.filePath("archive-media-failure.json"));
            if (details.open(QIODevice::WriteOnly)) {
                details.write(QJsonDocument(QJsonObject{
                    {"viewer_exists", bool(viewer)}, {"visible", viewer && viewer->isVisible()},
                    {"index", viewer ? viewer->currentIndex() : -1},
                    {"ready", viewer && viewer->imageReady()}, {"paused", viewer && viewer->paused()},
                    {"closed", !viewer || viewer->closed()},
                    {"running", viewer && viewer->playbackRunning()},
                    {"load", viewer ? int(viewer->currentPhoto().load) : -1},
                    {"video_cached", viewer && viewer->currentPhoto().video && bool(viewer->currentPhoto().video->cached)},
                    {"description", viewer ? viewer->accessibleDescription() : QString()},
                    {"active_window", QApplication::activeWindow() ? QApplication::activeWindow()->objectName() : QString()},
                    {"is_active_window", viewer && viewer->isActiveWindow()},
                    {"status", actions.active() && actions.active()->findChild<QLabel*>("projectStoryPhotoStatus")
                        ? actions.active()->findChild<QLabel*>("projectStoryPhotoStatus")->text() : QString()},
                    {"active_dialog", actions.active() ? actions.active()->objectName() : QString()}
                }).toJson());
            }
        }
        require(decoded, "Archive MP4 did not decode");
        require(viewer->playbackRunning(), "Active archive video did not run");
        QApplication::setActiveWindow(nullptr);
        activation.record("after-owned-window-deactivation");
        activation.save(folder.filePath("archive-media-activation.json"));
        require(!viewer->playbackRunning(), "Inactive archive video did not pause");
        QApplication::setActiveWindow(actions.host->window());
        activation.record("after-owned-window-reactivation");
        activation.save(folder.filePath("archive-media-activation.json"));
        require(viewer->playbackRunning(), "Reactivated archive video did not resume");
        viewer->setPaused(true);
        capture(viewer, "media-video");
        viewer->step(-1);
        require(wait([&] { return viewer && viewer->currentIndex() == 1 && viewer->imageReady(); }),
            "Archive loaded source did not navigate to PNG");
        capture(viewer, "media-photo");
        viewer->close();
    } else if (mode == "capability-failure") {
        require(wait([&] { return status->isVisible() && status->text().contains("actions"); }),
            "Partial capability failure hid archive or omitted explicit error");
        select(1);
        require(!bar->state().can_toggle_pin, "Unconfirmed pin capability enabled");
        capture(page, "capability-error");
        click_bar(bar, NativeStorySelectionAction::Clear);
        auto* retry = page->findChild<QPushButton*>("profileStoriesMore");
        require(retry && retry->isVisible() && retry->text() == "Retry", "Capability retry missing");
        retry->click();
        require(wait([&] { return status->isHidden(); }), "Capability retry did not recover");
        select(1);
        require(bar->state().can_toggle_pin, "Recovered pin capability missing");
    } else {
        select(mode == "archive" || mode == "pin" ? 1 : 0);
        if (mode != "archive" && mode != "pin") {
            key(grid, Qt::Key_Right);
            key(grid, Qt::Key_Space);
            if (mode == "empty") {
                key(grid, Qt::Key_Right);
                key(grid, Qt::Key_Space);
            }
        }
        const int selected = mode == "archive" || mode == "pin" ? 1 : mode == "empty" ? 3 : 2;
        require(bar->state().count == selected, "Archive keyboard selected wrong rows");
        capture(page, "selected");
        if (mode == "pin") {
            require(bar->state().all_in_profile && bar->state().can_toggle_pin, "Archive pin unavailable");
            click_bar(bar, NativeStorySelectionAction::Pin);
            require(wait([&] { return !controller->management_pending() && bar->state().count == 0 && bar->isEnabled(); }),
                "Archive pin acknowledgement missing");
            select(1);
            require(bar->state().any_pinned, "Archive pin flag missing");
            capture(page, "pinned");
            click_bar(bar, NativeStorySelectionAction::Unpin);
            require(wait([&] { return !controller->management_pending() && bar->state().count == 0 && bar->isEnabled(); }),
                "Archive unpin acknowledgement missing");
        } else {
            const auto action = mode == "post" ? NativeStorySelectionAction::PostProfile
                : mode == "archive" ? NativeStorySelectionAction::Archive : NativeStorySelectionAction::Delete;
            click_bar(bar, action);
            QPointer<QDialog> confirmation(actions.active());
            require(confirmation && confirmation->objectName() == "storyGridConfirmModal", "Archive confirmation missing");
            capture(confirmation, "confirmation");
            standard_button(confirmation, QMessageBox::No)->click();
            require(wait([&] { return bar->isEnabled() && bar->state().count == selected; }), "Archive cancel lost selection");
            signal("management-cancelled");
            click_bar(bar, action);
            confirmation = actions.active();
            standard_button(confirmation, QMessageBox::Yes)->click();
            if (mode == "rollback" || mode == "drop") {
                require(wait([&] {
                    auto* error = confirmation ? confirmation->findChild<QLabel*>("nativeMessageError") : nullptr;
                    return error && error->isVisible() && !error->text().isEmpty()
                        && !confirmation->property("projectStoryManagementSaving").toBool();
                }), "Archive failed request lost error/retry");
                require(grid->photoCount() == 3 && bar->state().count == selected, "Unconfirmed archive update applied");
                capture(confirmation, "error");
                standard_button(confirmation, QMessageBox::Yes)->click();
            }
            QPointer<QDialog> cover;
            QPointer<QDialog> replacement;
            QPointer<NativeStoriesPhotoGrid> replacement_grid;
            if (mode == "close" || mode == "covered" || mode == "switch") {
                require(wait([&] { return exists("management-held"); }), "Archive committed response not held");
                if (mode == "close") {
                    page->reject();
                } else if (mode == "covered") {
                    cover = actions.cover();
                    require(cover && actions.active() == cover, "Archive covering sheet missing");
                } else {
                    actions.switch_account();
                    QFile witness(folder.filePath("management-account-switch.json"));
                    require(witness.open(QIODevice::ReadOnly), "Archive account witness missing");
                    const auto account = QJsonDocument::fromJson(witness.readAll()).object();
                    require(account.value("target_actor").toString() == "u_bob", "Archive target account incorrect");
                    for (const auto* field : {"provider_changed", "session_changed", "generation_changed", "source_retained",
                             "source_store_preserved", "independent_store", "canonical_target", "source_request_pending"}) {
                        require(account.value(QLatin1String(field)).toBool(), "Archive account isolation failed");
                    }
                    replacement = actions.open_profile();
                    replacement_grid = replacement ? dynamic_cast<NativeStoriesPhotoGrid*>(
                        replacement->findChild<QWidget*>("profileModalStoriesGrid")) : nullptr;
                    require(replacement && replacement_grid && wait([&] { return replacement_grid->photoCount() == 2; }),
                        "Archive account switch did not load independent Bob rows");
                }
                signal("management-release");
                require(wait([&] { return exists("management-released"); }), "Archive reply release missing");
            }
            if (mode == "close" || mode == "switch") {
                settle(500);
                require(!page || !page->isVisible(), "Retired archive reopened");
                if (replacement) {
                    require(actions.active() == replacement && replacement_grid && replacement_grid->photoCount() == 2,
                        "Old archive reply replaced new account rows");
                    capture(replacement, "after-switch");
                    capture(replacement, "parent-after");
                    replacement->reject();
                } else {
                    auto* parent_grid = profile ? dynamic_cast<NativeStoriesPhotoGrid*>(
                        profile->findChild<QWidget*>("profileModalStoriesGrid")) : nullptr;
                    require(profile && parent_grid && wait([&] {
                        return profile->isVisible() && parent_grid->photoCount() == 0;
                    }), "Closed archive did not refresh its parent profile");
                    capture(profile, "parent-after");
                }
                std::cout << "[ok] actual native Story archive " << mode.toStdString() << '\n';
                return;
            }
            const int expected = action == NativeStorySelectionAction::Delete ? 3 - selected : 3;
            require(wait([&] { return !controller->management_pending() && grid->photoCount() == expected
                    && bar->state().count == 0 && (cover || bar->isEnabled()); }),
                "Archive acknowledgement did not refresh authoritative rows");
            if (cover) {
                require(actions.active() == cover, "Covered archive reply dismissed unrelated sheet");
                cover->reject();
            }
            if (mode == "empty") {
                require(status->isVisible() && status->text() == "Your stories will be here.", "Archive empty state missing");
            }
        }
    }
    capture(page, "after");
    page->reject();
    require(wait([&] { return profile && profile->isVisible(); }), "Archive back lost My Profile");
    const bool keeps_profile = mode == "pin" || mode == "media" || mode == "capability-failure";
    const int expected_profile = mode == "pagination" ? 26 : mode == "post" ? 2 : keeps_profile ? 1 : 0;
    auto* parent_grid = dynamic_cast<NativeStoriesPhotoGrid*>(profile->findChild<QWidget*>("profileModalStoriesGrid"));
    require(parent_grid && wait([&] {
        return parent_grid->photoCount() == expected_profile && entry->isHidden() == (mode == "empty");
    }), "Returning archive did not refresh real profile rows and entry visibility");
    profile_scroll->ensureWidgetVisible(profile->findChild<QWidget*>("profileModalStories"));
    capture(profile, "parent-after");
    std::cout << "[ok] actual native Story archive " << mode.toStdString() << '\n';
}
void verify_story_recent(const ProfileStoriesSmokeActions& actions) {
    const QDir folder(actions.evidence);
    QFile input(folder.filePath("profile-stories-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned recent input missing");
    const auto mode = QJsonDocument::fromJson(input.readAll()).object().value("case").toString().mid(7);
    require(QStringList{"photo", "video", "pagination", "empty", "load-failure", "preview-failure",
        "refresh", "close", "covered", "switch"}.contains(mode), "Unknown native recent scenario");
    require(actions.host && actions.open_profile && actions.active, "Actual recent native hooks missing");
    const auto signal = [&](const QString& name) {
        QFile file(folder.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Owned recent signal failed");
    };
    const auto exists = [&](const QString& name) { return QFile::exists(folder.filePath(name)); };
    const auto capture = [&](QWidget* widget, const QString& name) {
        settle(50);
        require(widget && widget->grab().save(folder.filePath("recent-" + name + ".png")),
            "Actual recent raw frame missing");
    };
    QPointer<QDialog> profile(actions.open_profile());
    require(profile, "Actual recent My Profile missing");
    const QPointer<ProfileStoryCollectionsController> controller(dynamic_cast<ProfileStoryCollectionsController*>(
        profile->findChild<QObject*>("projectStoryCollectionsController")));
    const QPointer<NativeSettingsRow> row(dynamic_cast<NativeSettingsRow*>(
        profile->findChild<QWidget*>("profileStoryRecent")));
    const QPointer<NativeStoryRecentThumbnails> strip(dynamic_cast<NativeStoryRecentThumbnails*>(
        profile->findChild<QWidget*>("profileStoryRecentThumbnails")));
    auto* status = profile->findChild<QLabel*>("profileStoryCollectionsStatus");
    auto* retry = profile->findChild<QPushButton*>("profileStoryCollectionsRetry");
    auto* scroll = profile->findChild<QScrollArea*>("profileModalScroll");
    require(controller && row && strip && status && retry && scroll, "Actual recent projection missing");
    bool periodic_refresh = false;
    for (auto* timer : controller->findChildren<QTimer*>(QString(), Qt::FindDirectChildrenOnly)) {
        if (timer->interval() == 15000) {
            periodic_refresh = true;
            if (mode != "refresh") {
                timer->stop();
            }
        }
    }
    require(periodic_refresh, "Recent15s refresh policy missing");
    const auto save_source = [&](const QString& name, const std::vector<backend::StoryItem>& source) {
        QJsonArray rows;
        for (const auto& item : source) {
            rows.push_back(QJsonObject{{"story_id", QString::fromStdString(item.id)},
                {"owner_user_id", QString::fromStdString(item.owner_user_id)},
                {"publication_order", qint64(item.publication_order)}, {"read", item.read},
                {"viewed", item.viewed}, {"on_profile", item.on_profile}});
        }
        QFile file(folder.filePath("recent-source-" + name + ".json"));
        require(file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(rows).toJson()) > 0,
            "Actual recent source proof missing");
    };
    if (mode == "load-failure") {
        require(wait([&] { return !controller->pending() && status->isVisible()
                && status->text().contains("Recent stories"); }), "Recent load failure lost explicit error");
        require(row->isHidden() && controller->recent_snapshot().empty(), "Unconfirmed recent data became success");
        scroll->ensureWidgetVisible(retry);
        capture(profile, "error");
        require(retry->isVisible() && retry->isEnabled(), "Recent initial retry unavailable");
        retry->click();
    }
    if (mode == "empty") {
        require(wait([&] { return !controller->pending(); }), "Recent empty query did not finish");
        require(controller->recent_snapshot().empty() && row->isHidden() && strip->count() == 0
            && !status->isVisible(), "Actual empty recent state was fabricated or exposed foreign/expired data");
        save_source("after", controller->recent_snapshot());
        capture(profile, "empty");
        profile->reject();
        std::cout << "[ok] actual native Story recent " << mode.toStdString() << '\n';
        return;
    }
    const auto count = mode == "pagination" ? 52 : 3;
    require(wait([&] { return !controller->pending() && row->isVisible()
        && controller->recent_snapshot().size() == std::size_t(count) && strip->count() == 3; }),
        "Real complete recent source/newest-three row missing");
    const auto before = controller->recent_snapshot();
    for (std::size_t index = 0; index < before.size(); ++index) {
        require(before[index].owner_user_id == "u_alice" && before[index].read && before[index].viewed,
            "Recent source lost own actor/read authority");
        if (index) {
            require(before[index - 1].publication_order < before[index].publication_order,
                "Recent source was truncated, duplicated or ordered by profile pins");
        }
    }
    save_source("before", before);
    scroll->ensureWidgetVisible(row);
    settle(50);
    require(row->visibleRegion().boundingRect().height() > 16, "Recent row outside real viewport");
    capture(profile, "before");
    if (mode == "preview-failure") {
        signal("recent-preview-ready");
        require(wait([&] { return exists("recent-preview-published"); }), "Recent preview fixture publication missing");
        controller->refresh();
        require(wait([&] { return !controller->pending() && controller->recent_snapshot().size() == 4
                && status->isVisible() && status->text().contains("previews"); }),
            "Recent preview failure hid real source or omitted retry error");
        require(row->isVisible() && strip->count() == 3, "Recent partial media failure removed valid data");
        scroll->ensureWidgetVisible(retry);
        capture(profile, "error");
        retry->click();
        require(wait([&] { return !controller->pending() && !status->isVisible(); }), "Recent preview retry did not recover");
    } else if (mode == "close" || mode == "covered" || mode == "switch") {
        signal("recent-refresh-ready");
        controller->refresh();
        require(wait([&] { return exists("recent-read-held"); }), "Real recent read was not held");
        QPointer<QDialog> cover;
        QPointer<QDialog> replacement;
        QPointer<ProfileStoryCollectionsController> replacement_source;
        if (mode == "close") {
            profile->reject();
        } else if (mode == "covered") {
            cover = actions.cover();
            require(cover && actions.active() == cover, "Recent unrelated cover missing");
        } else {
            actions.switch_account();
            QFile witness(folder.filePath("management-account-switch.json"));
            require(witness.open(QIODevice::ReadOnly), "Recent actual account witness missing");
            const auto account = QJsonDocument::fromJson(witness.readAll()).object();
            require(account.value("target_actor").toString() == "u_bob", "Recent target account incorrect");
            for (const auto* field : {"provider_changed", "session_changed", "generation_changed", "source_retained",
                     "source_store_preserved", "independent_store", "canonical_target", "source_request_pending"}) {
                require(account.value(QLatin1String(field)).toBool(), "Recent account/session/store isolation failed");
            }
            replacement = actions.open_profile();
            replacement_source = replacement ? dynamic_cast<ProfileStoryCollectionsController*>(
                replacement->findChild<QObject*>("projectStoryCollectionsController")) : nullptr;
            require(replacement && replacement_source && wait([&] {
                return replacement_source->recent_snapshot().size() == 2;
            }), "Recent switch did not load Bob's independent source");
        }
        signal("recent-read-release");
        require(wait([&] { return exists("recent-read-released"); }), "Recent held reply release missing");
        if (mode == "close" || mode == "switch") {
            settle(500);
            require(!profile || !profile->isVisible(), "Retired recent source reopened");
            require(!controller || controller->recent_snapshot().empty(), "Closed recent source stayed available");
            if (replacement_source) {
                const auto source = replacement_source->recent_snapshot();
                require(source.size() == 2 && std::all_of(source.begin(), source.end(), [](const auto& item) {
                    return item.owner_user_id == "u_bob";
                }), "Late Alice read replaced Bob's source");
                save_source("after", source);
                capture(replacement, "after-switch");
                replacement->reject();
            }
            std::cout << "[ok] actual native Story recent " << mode.toStdString() << '\n';
            return;
        }
        require(wait([&] { return !controller->pending(); }), "Covered recent read did not settle");
        require(actions.active() == cover, "Recent read dismissed an unrelated covering sheet");
        capture(cover, "cover");
        cover->reject();
    } else {
        if (mode == "video") {
            const auto poster_ready = [&] {
                const auto image = strip->grab().toImage();
                int pixels = 0;
                for (int y = 0; y < image.height(); ++y) {
                    for (int x = 0; x < image.width(); ++x) {
                        const auto color = image.pixelColor(x, y);
                        pixels += color.blue() > 230 && color.red() < 30 && color.green() < 30;
                    }
                }
                return pixels > 12;
            };
            require(wait(poster_ready), "Real recent MP4 poster never reached the thumbnail strip");
            capture(profile, "video-row");
        }
        row->click();
        QPointer<QDialog> player_page(actions.active());
        require(player_page && player_page->objectName() == "projectStoryPhoto", "Recent entry retained generic list");
        const QPointer<NativeStoriesPhotoViewer> viewer(dynamic_cast<NativeStoriesPhotoViewer*>(
            player_page->findChild<QWidget*>("projectStoryViewer")));
        require(viewer && wait([&] { return viewer->currentPhoto().id == QString::fromStdString(before.front().id); }),
            "Recent direct player did not select first authoritative unread/all-read story");
        require(viewer->counterText() == QString::fromUtf8(" • 1/%1").arg(count), "Recent player source was incomplete");
        if (mode == "video") {
            StoryActivationRecorder activation;
            QElapsedTimer clock;
            clock.start();
            const auto await_frame = [&](const std::function<bool()>& predicate) {
                while (!predicate() && clock.elapsed() < 8000) {
                    settle(5);
                }
                return predicate();
            };
            require(await_frame([&] { return viewer && viewer->currentPhoto().video
                && viewer->currentPhoto().video->cached; }), "Recent real MP4 bytes were not loaded");
            activation.begin_settle();
            require(await_frame([&] { return activation.settled(); }), "Recent owned activation did not settle");
            QApplication::setActiveWindow(actions.host->window());
            require(await_frame([&] { return viewer && !viewer->currentMediaFrame().isNull(); }), "Recent MP4 did not decode");
            require(viewer->playbackRunning(), "Recent active video did not run");
            QApplication::setActiveWindow(nullptr);
            require(!viewer->playbackRunning(), "Recent inactive video did not pause");
            QApplication::setActiveWindow(actions.host->window());
            require(viewer->playbackRunning(), "Recent reactivated video did not resume");
            activation.save(folder.filePath("recent-media-activation.json"));
            viewer->setPaused(true);
            capture(viewer, "viewer-video");
            viewer->step(1);
            require(wait([&] { return viewer->currentIndex() == 1 && viewer->imageReady(); }),
                "Recent source failed video-to-PNG navigation");
        } else {
            require(wait([&] { return viewer->imageReady(); }), "Recent real PNG did not decode");
            viewer->setPaused(true);
        }
        capture(viewer, "viewer-photo");
        if (mode == "pagination") {
            for (int index = 1; index < 52; ++index) {
                viewer->step(1);
                require(wait([&] { return viewer && viewer->currentIndex() == index && viewer->imageReady(); }),
                    "Recent complete source navigation failed");
                viewer->setPaused(true);
            }
            require(wait([&] { return viewer->currentPhoto().id == QString::fromStdString(before.back().id)
                && viewer->imageReady(); }), "Recent tail after first50 was unreachable");
            require(viewer->counterText() == QString::fromUtf8(" • 52/52"), "Recent complete pagination counter incorrect");
            capture(viewer, "tail");
        } else if (mode == "refresh") {
            const auto old_first = before.front().id;
            signal("recent-refresh-ready");
            require(wait([&] { return exists("recent-source-changed"); }), "Actual recent source mutation fixture missing");
            QElapsedTimer clock;
            clock.start();
            const auto refreshed = [&] {
                const auto source = controller->recent_snapshot();
                return source.size() == 3 && source.front().id != old_first && viewer
                    && viewer->currentPhoto().id != QString::fromStdString(old_first) && viewer->imageReady();
            };
            while (!refreshed() && clock.elapsed() < 18000) {
                settle(5);
            }
            require(refreshed(), "Recent actual15s refresh kept removed source or stale player selection");
            capture(viewer, "refreshed");
        }
        viewer->close();
        require(wait([&] { return profile && profile->isVisible() && actions.active() == profile; }),
            "Recent player close lost its origin profile");
    }
    save_source("after", controller->recent_snapshot());
    scroll->ensureWidgetVisible(row);
    capture(profile, "after");
    profile->reject();
    require(!controller || controller->recent_snapshot().empty(), "Finished recent profile retained usable source");
    std::cout << "[ok] actual native Story recent " << mode.toStdString() << '\n';
}
void verify_story_albums(const ProfileStoriesSmokeActions& actions) {
    const QDir folder(actions.evidence);
    QFile input(folder.filePath("profile-stories-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned album native input missing");
    const auto mode = QJsonDocument::fromJson(input.readAll()).object().value("case").toString().mid(6);
    const auto signal = [&](const QString& name) {
        QFile file(folder.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Owned album signal failed");
    };
    const auto exists = [&](const QString& name) { return QFile::exists(folder.filePath(name)); };
    QPointer<QDialog> page(actions.open_profile());
    require(page, "Actual album My Profile missing");
    const QPointer<ProfileStoryAlbumsController> albums(dynamic_cast<ProfileStoryAlbumsController*>(
        page->findChild<QObject*>("projectStoryAlbumsController")));
    const QPointer<ProfileStoriesController> controller(dynamic_cast<ProfileStoriesController*>(
        page->findChild<QObject*>("projectProfileStoriesController")));
    auto* tabs = dynamic_cast<NativeStoryAlbumTabs*>(page->findChild<QWidget*>("profileStoryAlbums"));
    auto* grid = dynamic_cast<NativeStoriesPhotoGrid*>(page->findChild<QWidget*>("profileModalStoriesGrid"));
    auto* status = page->findChild<QLabel*>("profileStoryAlbumsStatus");
    auto* retry = page->findChild<QPushButton*>("profileStoryAlbumsRetry");
    auto* scroll = page->findChild<QScrollArea*>("profileModalScroll");
    require(albums && controller && tabs && grid && status && retry && scroll, "Actual album bindings missing");
    const auto periodic_ticks = std::make_shared<int>(0);
    const auto timers = albums->findChildren<QTimer*>(QString(), Qt::FindDirectChildrenOnly);
    require(timers.size() == 1 && timers.front()->interval() == 15000,
        "Production album refresh interval/owner changed");
    QObject::connect(timers.front(), &QTimer::timeout, page, [periodic_ticks] { ++*periodic_ticks; });
    const auto capture = [&](const QString& label, QWidget* target = nullptr) {
        QWidget* revealed = nullptr;
        if (!target) {
            target = page;
            revealed = tabs;
            if (label.contains("error")) {
                revealed = retry;
            } else if (label == "members") {
                revealed = grid;
            } else if (label == "empty") {
                revealed = page->findChild<QLabel*>("profileModalStoriesEmpty");
            }
            require(revealed, "Album capture target was missing");
            scroll->ensureWidgetVisible(revealed, 0, 20);
        }
        settle(180);
        if (revealed) {
            require(revealed->isVisible(), "Album capture target was not visible");
            // A feedback row changes the scroll range after the layout settles.
            scroll->ensureWidgetVisible(revealed, 0, 20);
            settle(40);
            require(!revealed->visibleRegion().isEmpty(), "Album capture target was outside its viewport");
        }
        require(target && target->grab().save(folder.filePath("album-" + label + ".png")),
            "Actual album raw frame missing");
    };
    const auto save_source = [&](const QString& name) {
        QJsonArray ids;
        for (const auto& story : controller->stories_snapshot()) {
            ids.push_back(QString::fromStdString(story.id));
        }
        QFile file(folder.filePath("album-source-" + name + ".json"));
        require(file.open(QIODevice::WriteOnly), "Album source evidence missing");
        file.write(QJsonDocument(ids).toJson());
    };
    if (mode == "load-failure") {
        require(wait([&] { return !albums->pending() && !status->text().isEmpty(); }), "Album load error hidden");
        require(!albums->snapshot().ok && !retry->isHidden(), "Unconfirmed albums became success");
        scroll->ensureWidgetVisible(retry);
        capture("load-error");
        retry->click();
    }
    require(wait([&] { return albums->snapshot().ok && !albums->pending() && tabs->tabs().size() == 4; }),
        "Actual canonical album tabs did not load");
    const auto initial = albums->snapshot();
    require(initial.can_reorder && initial.albums.size() == 3 && tabs->tabs().front().id == "all"
        && tabs->tabs().front().pinned, "Real album capability/fixed All Stories tab missing");
    for (std::size_t index = 0; index < initial.albums.size(); ++index) {
        require(tabs->tabs()[index + 1].id.toStdString() == initial.albums[index].id
            && initial.albums[index].id.starts_with("album_"), "Real album ID was coerced to a preview ordinal");
    }
    capture("tabs");
    const auto activate = [&](const std::string& id) {
        scroll->ensureWidgetVisible(tabs, 0, 20);
        settle(60);
        const auto position = tabs->tabRect(QString::fromStdString(id)).center();
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(position), QPointF(tabs->mapToGlobal(position)),
            Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(position), QPointF(tabs->mapToGlobal(position)),
            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(tabs, &press);
        QApplication::sendEvent(tabs, &release);
        settle();
    };
    const auto menu = [&](const QString& id, const QString& action) {
        scroll->ensureWidgetVisible(tabs, 0, 20);
        const auto position = tabs->tabRect(id).center();
        QContextMenuEvent event(QContextMenuEvent::Mouse, position, tabs->mapToGlobal(position));
        QApplication::sendEvent(tabs, &event);
        QPointer<QMenu> popup;
        require(wait([&] {
            for (auto* widget : QApplication::topLevelWidgets()) {
                if (auto* found = qobject_cast<QMenu*>(widget);
                    found && found->isVisible() && found->objectName() == "projectStoryAlbumMenu") {
                    popup = found;
                    return true;
                }
            }
            return false;
        }), "Real album context menu missing");
        menu_action(popup, action);
    };
    const auto drag = [&] {
        const auto current = albums->snapshot();
        menu(QString::fromStdString(current.albums.front().id), "Reorder Albums");
        require(tabs->reorderEnabled(), "Actual album reorder mode missing");
        const auto from = tabs->tabRect(QString::fromStdString(current.albums.front().id)).center();
        const auto to = tabs->tabRect(QString::fromStdString(current.albums.back().id)).center() + QPoint(20, 0);
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(from), QPointF(tabs->mapToGlobal(from)),
            Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent move(QEvent::MouseMove, QPointF(to), QPointF(tabs->mapToGlobal(to)),
            Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(to), QPointF(tabs->mapToGlobal(to)),
            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(tabs, &press);
        QApplication::sendEvent(tabs, &move);
        QApplication::sendEvent(tabs, &release);
        settle(200);
        require(tabs->tabs()[1].id.toStdString() != current.albums.front().id,
            "Real tab drag did not move an album");
        require(albums->snapshot().revision == current.revision
            && albums->snapshot().albums.front().id == current.albums.front().id,
            "Draft tab drag persisted before Apply");
        capture("draft");
    };
    if (mode == "empty") {
        activate(initial.albums.back().id);
        auto* empty = page->findChild<QLabel*>("profileModalStoriesEmpty");
        require(wait([&] { return controller->selected_album() == initial.albums.back().id
            && controller->stories_snapshot().empty() && grid->photoCount() == 0
            && empty->text() == "Add some of your stories to this album."; }), "Actual empty album source missing");
        capture("empty");
    } else if (mode == "reorder" || mode == "cancel" || mode == "rollback" || mode == "conflict" || mode == "drop") {
        drag();
        if (mode == "cancel") {
            key(tabs, Qt::Key_Escape);
            require(!tabs->reorderEnabled() && tabs->tabs()[1].id.toStdString() == initial.albums.front().id,
                "Escape did not discard the album draft");
        } else {
            menu(tabs->tabs()[1].id, "Apply Reorder");
            if (mode == "rollback" || mode == "conflict" || mode == "drop") {
                require(wait([&] { return !albums->pending() && !status->text().isEmpty(); }),
                    "Unconfirmed album mutation was reported as success");
                capture("mutation-error");
                retry->click();
                require(wait([&] { return !albums->pending() && status->text().isEmpty(); }),
                    "Actual album error Retry did not reconcile authoritative state");
                if (mode != "drop") {
                    drag();
                    menu(tabs->tabs()[1].id, "Apply Reorder");
                }
            }
            require(wait([&] { return !albums->pending() && albums->snapshot().revision > initial.revision
                && albums->snapshot().albums.front().id != initial.albums.front().id; }),
                "Actual album Apply did not confirm durable order");
        }
        capture("after-reorder");
    } else if (mode == "close" || mode == "covered" || mode == "switch") {
        signal("album-refresh-ready");
        albums->refresh();
        require(wait([&] { return exists("album-read-held"); }), "Owned album read was not held");
        QPointer<QDialog> cover;
        QPointer<QDialog> replacement;
        QPointer<ProfileStoryAlbumsController> replacement_albums;
        if (mode == "close") {
            capture("before-close");
            page->reject();
        } else if (mode == "covered") {
            cover = actions.cover();
            require(cover && actions.active() == cover, "Owned unrelated album cover missing");
        } else {
            actions.switch_account();
            QFile witness(folder.filePath("management-account-switch.json"));
            require(witness.open(QIODevice::ReadOnly), "Actual album account switch witness missing");
            const auto account = QJsonDocument::fromJson(witness.readAll()).object();
            require(account.value("target_actor").toString() == "u_bob", "Album switch target incorrect");
            for (const auto* field : {"provider_changed", "session_changed", "generation_changed", "source_retained",
                     "source_store_preserved", "independent_store", "canonical_target", "source_request_pending"}) {
                require(account.value(QLatin1String(field)).toBool(), "Album switch account/store isolation failed");
            }
            replacement = actions.open_profile();
            replacement_albums = replacement ? dynamic_cast<ProfileStoryAlbumsController*>(
                replacement->findChild<QObject*>("projectStoryAlbumsController")) : nullptr;
            require(replacement_albums && wait([&] { return replacement_albums->snapshot().ok
                && replacement_albums->snapshot().owner_user_id == "u_bob"
                && replacement_albums->snapshot().albums.size() == 1; }), "Bob's actual album source missing");
        }
        signal("album-read-release");
        require(wait([&] { return exists("album-read-released"); }), "Owned album read was not released");
        if (cover) {
            require(wait([&] { return !albums->pending(); }), "Covered album read never settled");
            require(actions.active() == cover, "Album refresh dismissed an unrelated sheet");
            capture("covered", cover);
            cover->reject();
        } else {
            settle(300);
            require(!albums || !albums->snapshot().ok, "Retired album source remained available");
            if (replacement) {
                require(replacement_albums->snapshot().owner_user_id == "u_bob", "Alice reply replaced Bob's albums");
                capture("after-switch", replacement);
                replacement->reject();
            }
            std::cout << "[ok] actual native Story albums " << mode.toStdString() << '\n';
            return;
        }
    } else {
        activate(initial.albums.front().id);
        const auto members = initial.albums.front().stories;
        require(wait([&] { const auto source = controller->stories_snapshot();
            return source.size() == members.size() && !source.empty() && source.front().id == members.front().id
                && grid->photoCount() == int(members.size()); }), "Actual album member grid order missing");
        save_source("before");
        scroll->ensureWidgetVisible(grid, 0, 12);
        capture("members");
        grid->photoActivated(0);
        auto* viewer_page = actions.active();
        auto* viewer = viewer_page ? dynamic_cast<NativeStoriesPhotoViewer*>(
            viewer_page->findChild<QWidget*>("projectStoryViewer")) : nullptr;
        require(viewer && wait([&] { return viewer->imageReady(); }), "Actual album member playback missing");
        viewer->setLayerPaused(true);
        require(viewer->currentPhoto().id.toStdString() == members.front().id,
            "Initial album playback reordered members by publication time");
        viewer->step(1);
        require(wait([&] { return viewer->imageReady() && viewer->currentPhoto().id.toStdString() == members[1].id; }),
            "Actual album next item ignored member order");
        capture("viewer", viewer_page);
        if (mode == "refresh") {
            signal("album-source-ready");
            require(wait([&] { return exists("album-source-changed"); }), "Owned changed album source missing");
            const auto refreshed = [&] {
                const auto source = controller->stories_snapshot();
                return *periodic_ticks > 0 && !albums->pending() && albums->snapshot().revision > initial.revision
                    && !source.empty() && source.front().id == members.back().id;
            };
            require(wait(refreshed) || wait(refreshed) || wait(refreshed),
                "Actual 15-second album timer did not refresh the changed source");
            QFile periodic(folder.filePath("album-periodic-refresh.json"));
            require(periodic.open(QIODevice::WriteOnly), "Actual album periodic witness missing");
            periodic.write(QJsonDocument(QJsonObject{{"interval_ms", timers.front()->interval()},
                {"observed_ticks", *periodic_ticks}}).toJson());
            settle(300); // Existing player source polling runs every 200 ms.
            viewer->step(-1);
            require(wait([&] { return viewer->imageReady() && viewer->currentPhoto().id.toStdString() == members.back().id; }),
                "Refreshed album playback sorted the supplied member order");
            save_source("after");
            capture("viewer-refreshed", viewer_page);
        }
        viewer_page->reject();
    }
    if (page) {
        capture("final");
        page->reject();
    }
    require(!albums || !albums->snapshot().ok, "Closed profile kept its album source available");
    std::cout << "[ok] actual native Story albums " << mode.toStdString() << '\n';
}

} // namespace telegram_like::client::app_desktop
