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
#include <QImage>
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
#include <QTextEdit>
#include <QThread>
#include <QThreadPool>
#include <QWheelEvent>

#include <algorithm>
#include <atomic>
#include <functional>
#include <iostream>
#include <memory>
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
        "pagination", "media", "first-frame-handoff", "close", "covered", "switch", "empty"}.contains(mode), "Unknown archive case");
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
    } else if (mode == "first-frame-handoff") {
        QElapsedTimer observation;
        observation.start();
        const auto await_observation = [&](const std::function<bool()>& predicate) {
            while (!predicate() && observation.elapsed() < 8000) {
                settle(5);
            }
            return predicate();
        };
        grid->photoActivated(0);
        QPointer<NativeStoriesPhotoViewer> viewer;
        require(await_observation([&] {
            for (auto* widget : actions.host->findChildren<QWidget*>()) {
                auto* candidate = dynamic_cast<NativeStoriesPhotoViewer*>(widget);
                if (candidate && candidate->isVisible() && candidate->currentPhoto().video
                    && candidate->currentPhoto().video->cached) {
                    viewer = candidate;
                    return true;
                }
            }
            return false;
        }), "Handoff probe did not obtain actual cached Archive video");
        const auto asset = viewer->currentPhoto().video->cached;
        viewer->close();
        QObject delivery_context;
        const auto gate = std::make_shared<std::atomic_bool>(false);
        QImage first_frame;
        qint64 first_start_ms = -1, first_span_ms = -1, first_delivery_ms = -1, eof_ms = -1;
        qint64 position_ms = -1, duration_ms = -1;
        int frame_count = 0;
        QString error;
        NativeCachedVideoPlayer::Callbacks callbacks;
        callbacks.frame = [&](QImage image, qint64 start, qint64 span) {
            if (!frame_count++) {
                first_frame = std::move(image);
                first_start_ms = start;
                first_span_ms = span;
                first_delivery_ms = observation.elapsed();
            }
        };
        callbacks.position = [&](qint64 value) { position_ms = value; };
        callbacks.duration = [&](qint64 value) { duration_ms = value; };
        callbacks.finished = [&] { eof_ms = observation.elapsed(); };
        callbacks.error = [&](QString value) { error = std::move(value); };
        NativeCachedVideoPlayer player(asset->content, asset->filename, &delivery_context,
            std::move(callbacks), false, false, gate, false, 0.);
        const auto blocked_from_ms = observation.elapsed();
        gate->store(true, std::memory_order_release);
        // Owned fixture: let the real decoder run without a GUI delivery turn.
        QThread::msleep(1500);
        const auto blocked_until_ms = observation.elapsed();
        const bool completed = await_observation([&] {
            return (!first_frame.isNull() && eof_ms >= 0) || !error.isEmpty();
        });
        const bool frame_saved = !first_frame.isNull()
            && first_frame.save(folder.filePath("archive-first-frame.png"));
        const auto presented_ms = eof_ms >= 0 && first_delivery_ms >= 0 ? eof_ms - first_delivery_ms : -1;
        QFile witness(folder.filePath("archive-first-frame-handoff.json"));
        require(witness.open(QIODevice::WriteOnly), "Handoff diagnostic could not be retained");
        witness.write(QJsonDocument(QJsonObject{
            {"completed", completed}, {"frames", frame_count}, {"frame_saved", frame_saved},
            {"first_start_ms", first_start_ms}, {"first_span_ms", first_span_ms},
            {"first_delivery_ms", first_delivery_ms}, {"eof_ms", eof_ms},
            {"presented_ms", presented_ms}, {"position_ms", position_ms}, {"duration_ms", duration_ms},
            {"blocked_from_ms", blocked_from_ms}, {"blocked_until_ms", blocked_until_ms},
            {"observation_ms", observation.elapsed()}, {"observation_limit_ms", 8000},
            {"error", error}, {"source", "actual authenticated immutable Archive MP4"},
            {"fixture", "owned GUI delivery stall; real decoder and existing atomic start gate"}
        }).toJson());
        witness.close();
        require(completed && error.isEmpty() && frame_saved, "Actual handoff probe did not decode and finish");
        require(duration_ms >= 950 && duration_ms <= 1050, "Handoff probe changed the real short-video duration");
        require(first_start_ms == 0 && presented_ms >= duration_ms / 2,
            "Short video consumed its first frame before GUI handoff");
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
        const bool running_after_frame = viewer && viewer->playbackRunning();
        if (!decoded || !running_after_frame) {
            QFile details(folder.filePath("archive-media-failure.json"));
            if (details.open(QIODevice::WriteOnly)) {
                details.write(QJsonDocument(QJsonObject{
                    {"viewer_exists", bool(viewer)}, {"visible", viewer && viewer->isVisible()},
                    {"decoded", decoded}, {"running_after_frame", running_after_frame},
                    {"position_ms", viewer ? viewer->playback_position_ms() : qint64(-1)},
                    {"progress", viewer ? viewer->progress() : -1.0},
                    {"application_state", static_cast<int>(QGuiApplication::applicationState())},
                    {"frame_wait_ms", first_frame_clock.elapsed()},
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
    const bool keeps_profile = mode == "pin" || mode == "media" || mode == "first-frame-handoff"
        || mode == "capability-failure";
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
                revealed = page->findChild<QWidget*>("storyAlbumEmpty");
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
    const bool crud = mode.startsWith("crud-");
    require(wait([&] { return albums->snapshot().ok && !albums->pending(); }),
        "Actual canonical album source did not load");
    const auto initial = albums->snapshot();
    const bool add_available = initial.can_edit && initial.has_own_stories;
    const auto expected_tabs = initial.albums.size() + (initial.albums.empty() ? 0 : 1) + (add_available ? 1 : 0);
    require(tabs->tabs().size() == expected_tabs, "Actual album entry count disagreed with service data");
    if (!crud && !mode.startsWith("members-")) {
        require(tabs->tabs().size() == 5 && add_available, "Existing real album fixture lost its Add entry");
        require(initial.can_reorder && initial.albums.size() == 3 && tabs->tabs().front().id == "all"
            && tabs->tabs().front().pinned, "Real album capability/fixed All Stories tab missing");
    }
    if (!initial.albums.empty()) {
        require(tabs->tabs().front().id == "all" && tabs->tabs().front().pinned,
            "Actual All Stories fixed tab missing");
    }
    if (add_available) {
        require(tabs->tabs().back().id == "add" && tabs->tabs().back().pinned,
            "Actual Add Album entry was not pinned after real albums");
    }
    for (std::size_t index = 0; index < initial.albums.size(); ++index) {
        require(tabs->tabs()[index + 1].id.toStdString() == initial.albums[index].id
            && initial.albums[index].id.starts_with("album_"), "Real album ID was coerced to a preview ordinal");
    }
    capture("tabs", tabs->isVisible() ? nullptr : page.data());
    const auto reachable_tab = [&](const QString& id) {
        scroll->ensureWidgetVisible(tabs, 0, 20);
        settle(60);
        require(wait([&] { return albums && !albums->pending() && tabs->isEnabled(); }),
            "Actual album tabs remained busy before interaction");
        for (int attempt = 0; attempt < 200; ++attempt) {
            if (!tabs->isEnabled() || albums->pending()) {
                settle(8);
                continue;
            }
            const auto rect = tabs->tabRect(id);
            const auto viewport = tabs->rect().intersected(tabs->visibleRegion().boundingRect());
            const auto visible = rect.intersected(viewport);
            if (visible.width() >= std::min(20, rect.width()) && !visible.isEmpty()) {
                return visible.center();
            }
            const int direction = rect.right() < viewport.left() ? 1 : -1;
            const auto position = tabs->rect().center();
            QWheelEvent wheel(QPointF(position), QPointF(tabs->mapToGlobal(position)),
                QPoint(direction * 60, 0), QPoint(direction * 120, 0), Qt::NoButton, Qt::NoModifier,
                Qt::NoScrollPhase, false);
            QApplication::sendEvent(tabs, &wheel);
            settle(8);
        }
        throw std::runtime_error("Actual album tab could not be scrolled into its viewport");
    };
    const auto activate = [&](const std::string& id) {
        const auto position = reachable_tab(QString::fromStdString(id));
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(position), QPointF(tabs->mapToGlobal(position)),
            Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(position), QPointF(tabs->mapToGlobal(position)),
            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(tabs, &press);
        QApplication::sendEvent(tabs, &release);
        settle();
    };
    const auto menu = [&](const QString& id, const QString& action,
                          const std::function<void(QMenu*)>& inspect = {}) {
        const auto position = reachable_tab(id);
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
        if (inspect) {
            inspect(popup);
        }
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
    if (mode.startsWith("members-")) {
        QFile specification(folder.filePath("profile-stories-input.json"));
        require(specification.open(QIODevice::ReadOnly), "Member input missing");
        const auto data = QJsonDocument::fromJson(specification.readAll()).object();
        QStringList candidate_ids;
        for (const auto& value : data.value("candidate_ids").toArray()) {
            candidate_ids.push_back(value.toString());
        }
        const auto album_id = QString::fromStdString(initial.albums.front().id);
        const auto original_count = static_cast<int>(initial.albums.front().stories.size());
        const auto add_id = data.value("add_id").toString();
        const auto remove_id = data.value("remove_id").toString();
        auto revision = initial.revision;
        if (mode == "members-basic") {
            activate(initial.albums.front().id);
            require(wait([&] { return controller->selected_album() == initial.albums.front().id
                && controller->stories_snapshot().size() == static_cast<std::size_t>(original_count); }),
                "Selected member album did not load its original ordered source");
        }
        QPointer<QDialog> form;
        NativeStoriesPhotoGrid* members = nullptr;
        QPushButton* save_members = nullptr;
        QPushButton* more_members = nullptr;
        QLabel* member_error = nullptr;
        const auto open = [&] {
            menu(album_id, "Add Stories");
            form = actions.active();
            require(form && form->isVisible() && form->objectName() == "projectStoryAlbumMembersModal",
                "Actual member editor did not open");
            members = dynamic_cast<NativeStoriesPhotoGrid*>(form->findChild<QWidget*>("storyAlbumSelectionGrid"));
            save_members = form->findChild<QPushButton*>("storyAlbumSelectionSave");
            more_members = form->findChild<QPushButton*>("storyAlbumSelectionMore");
            member_error = form->findChild<QLabel*>("storyAlbumSelectionError");
            require(members && save_members && more_members && member_error && save_members->height() == 42,
                "Native member controls/42px footer missing");
        };
        const auto ready = [&] {
            return form && form->property("projectStoryAlbumCandidatesLoaded").toBool()
                && save_members->isEnabled();
        };
        const auto selected = [&] { return form->property("projectStoryAlbumSelectedCount").toInt(); };
        const auto click_more = [&] {
            auto* member_scroll = form->findChild<QScrollArea*>("storyAlbumSelectionScroll");
            require(member_scroll && more_members->isVisible() && more_members->isEnabled(),
                "Candidate More/Retry control was unavailable");
            require(wait([&] {
                member_scroll->ensureWidgetVisible(more_members, 0, 20);
                settle(40);
                return more_members->visibleRegion().contains(more_members->rect().center());
            }), "Candidate More/Retry click point did not become visible");
            require(more_members->visibleRegion().contains(more_members->rect().center()),
                "Candidate More/Retry click point was outside its viewport");
            more_members->click();
        };
        const auto save_current = [&] {
            require(save_members->isVisible() && save_members->isEnabled()
                && save_members->visibleRegion().contains(save_members->rect().center()),
                "Native member Save click point was outside its viewport or disabled");
            save_members->click();
        };
        const auto click = [&](const QString& id) {
            const int index = candidate_ids.indexOf(id);
            require(index >= 0 && index < members->photoCount(), "Actual candidate was not loaded");
            auto* member_scroll = form->findChild<QScrollArea*>("storyAlbumSelectionScroll");
            require(member_scroll, "Member scroll missing");
            // Page layout and viewport changes can arrive after the catalogue reply.
            // Use the existing wait budget and Qt scroll path before injecting a click.
            QJsonArray scroll_attempts;
            const bool card_visible = wait([&] {
                const auto rect = members->photoRect(index);
                const int previous_value = member_scroll->verticalScrollBar()->value();
                const int previous_maximum = member_scroll->verticalScrollBar()->maximum();
                const int previous_viewport_height = member_scroll->viewport()->height();
                const auto center = members->mapTo(member_scroll->widget(), rect.center());
                member_scroll->ensureVisible(center.x(), center.y(),
                    rect.width() / 2 + 8, rect.height() / 2 + 8);
                const int requested_value = member_scroll->verticalScrollBar()->value();
                settle(40);
                const auto actual_rect = members->photoRect(index);
                const QRect viewport_rect(members->mapTo(member_scroll->viewport(), actual_rect.topLeft()),
                    actual_rect.size());
                const bool visible = member_scroll->viewport()->rect().contains(viewport_rect)
                    && members->visibleRegion().contains(actual_rect.center());
                scroll_attempts.append(QJsonObject{
                    {"previous_value", previous_value}, {"previous_maximum", previous_maximum},
                    {"previous_viewport_height", previous_viewport_height},
                    {"requested_value", requested_value},
                    {"actual_value", member_scroll->verticalScrollBar()->value()},
                    {"actual_maximum", member_scroll->verticalScrollBar()->maximum()},
                    {"actual_viewport_height", member_scroll->viewport()->height()},
                    {"whole_card_visible", visible}});
                return visible;
            });
            QFile scroll_details(folder.filePath("members-last-scroll.json"));
            require(scroll_details.open(QIODevice::WriteOnly), "Member scroll evidence could not be retained");
            scroll_details.write(QJsonDocument(QJsonObject{{"index", index}, {"id", id},
                {"whole_card_visible", card_visible}, {"attempts", scroll_attempts}}).toJson());
            scroll_details.close();
            const auto rect = members->photoRect(index);
            const auto position = rect.center();
            const bool hit_visible = members->visibleRegion().contains(position);
            if (!hit_visible) {
                const auto rectangle = [](QRect value) {
                    return QJsonArray{value.x(), value.y(), value.width(), value.height()};
                };
                const auto point = [](QPoint value) { return QJsonArray{value.x(), value.y()}; };
                const auto* body = member_scroll->widget();
                const QJsonObject geometry{
                    {"index", index}, {"id", id}, {"candidate_count", members->photoCount()},
                    {"requested_rect", rectangle(rect)}, {"actual_rect", rectangle(members->photoRect(index))},
                    {"grid_rect", rectangle(members->rect())}, {"grid_geometry", rectangle(members->geometry())},
                    {"grid_in_body", point(members->mapTo(body, QPoint()))},
                    {"point_in_grid", point(position)},
                    {"point_in_viewport", point(members->mapTo(member_scroll->viewport(), position))},
                    {"visible_bounds", rectangle(members->visibleRegion().boundingRect())},
                    {"viewport_rect", rectangle(member_scroll->viewport()->rect())},
                    {"body_rect", rectangle(body->rect())},
                    {"body_minimum_hint", QJsonArray{body->minimumSizeHint().width(), body->minimumSizeHint().height()}},
                    {"scroll_value", member_scroll->verticalScrollBar()->value()},
                    {"scroll_maximum", member_scroll->verticalScrollBar()->maximum()},
                    {"scroll_page_step", member_scroll->verticalScrollBar()->pageStep()},
                    {"dialog_rect", rectangle(form->rect())},
                    {"dialog_geometry", rectangle(form->geometry())},
                    {"host_rect", rectangle(actions.host->rect())},
                    {"device_pixel_ratio", members->devicePixelRatioF()},
                    {"grid_visible", members->isVisible()}, {"grid_enabled", members->isEnabled()},
                    {"dialog_visible", form->isVisible()},
                    {"selected_count", selected()}, {"hit_visible_before_capture", hit_visible}};
                QFile details(folder.filePath("members-hit-failure.json"));
                require(details.open(QIODevice::WriteOnly), "Member hit diagnostics could not be retained");
                details.write(QJsonDocument(geometry).toJson());
                details.close();
                require(form->grab().save(folder.filePath("members-hit-failure.png")),
                    "Original member hit failure image could not be retained");
                require(actions.host->grab().save(folder.filePath("members-hit-host-failure.png")),
                    "Original member host failure image could not be retained");
            }
            require(hit_visible, "Candidate click point was outside its viewport");
            require(card_visible, "Candidate card did not become fully visible within its scroll wait");
            QMouseEvent press(QEvent::MouseButtonPress, QPointF(position), QPointF(members->mapToGlobal(position)),
                Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease, QPointF(position), QPointF(members->mapToGlobal(position)),
                Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(members, &press);
            QApplication::sendEvent(members, &release);
            settle();
        };
        const auto commit = [&] {
            save_current();
            require(wait([&] { return albums && !albums->pending() && albums->snapshot().revision == revision + 1
                && (!form || !form->isVisible()); }), "Native member write did not confirm its exact child");
            ++revision;
        };
        const bool video_mode = mode.startsWith("members-video");
        const auto video_ready = [&](NativeStoriesPhotoGrid* target, int index) {
            if (!target || target->videoDurationText(index) != "00:01") {
                return false;
            }
            const auto image = target->grab().toImage();
            const auto point = target->photoRect(index).center() * image.devicePixelRatio();
            const auto color = image.pixelColor(point);
            return color.blue() > color.red() + 60 && color.blue() > color.green() + 60;
        };
        open();
        const bool read_hold = mode == "members-read-close" || mode == "members-read-covered" || mode == "members-read-switch";
        const bool write_hold = mode == "members-close" || mode == "members-covered" || mode == "members-switch";
        if (!read_hold) {
            if (mode == "members-load-failure" || mode == "members-media-failure"
                || mode == "members-foreign" || mode == "members-duplicate") {
                require(wait([&] { return member_error->isVisible() && more_members->isEnabled(); }),
                    "Malformed/unavailable candidate load lost error/retry");
                require(members->photoCount() == 0 && !save_members->isEnabled(),
                    "Rejected candidate page became selectable or writable");
                capture("members-load-error", form);
                click_more();
            }
            require(wait(ready), "Real own catalogue did not load");
            require(selected() == original_count && members->selecting(),
                "Loading candidates pruned unseen members or left player mode");
            capture("members-initial", form);
            if (mode == "members-empty") {
                auto* empty = form->findChild<QLabel*>("storyAlbumSelectionEmpty");
                require(members->photoCount() == 0 && selected() == 0 && empty && empty->isVisible()
                    && empty->text() == "Your stories will be here.", "Known empty own catalogue lost its native message");
                capture("members-empty", form);
            }
            if (mode == "members-basic") {
                key(members, Qt::Key_Space);
                require(selected() == original_count - 1, "Member keyboard deselection failed");
                key(members, Qt::Key_Space);
                require(selected() == original_count, "Member keyboard selection failed");
                const auto from = members->photoRect(0).center();
                const auto to = members->photoRect(1).center();
                QMouseEvent press(QEvent::MouseButtonPress, QPointF(from), QPointF(members->mapToGlobal(from)),
                    Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QMouseEvent move(QEvent::MouseMove, QPointF(to), QPointF(members->mapToGlobal(to)),
                    Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
                QMouseEvent release(QEvent::MouseButtonRelease, QPointF(to), QPointF(members->mapToGlobal(to)),
                    Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(members, &press);
                QApplication::sendEvent(members, &move);
                QApplication::sendEvent(members, &release);
                require(selected() == original_count - 1 && !members->selected(0) && !members->selected(1),
                    "Member range drag did not commit its exact visible range");
                click(candidate_ids[0]);
                require(selected() == original_count, "Range draft restoration failed");
            }
        }
        if (video_mode) {
            const int index = candidate_ids.indexOf(add_id);
            require(index >= 0 && index < members->photoCount(), "Real video candidate missing");
            if (mode == "members-video-close" || mode == "members-video-switch" || mode == "members-video-quit") {
                require(wait([&] { return exists("members-held"); }), "Actual member media read was not held");
                require(selected() == original_count && members->videoDurationText(index).isEmpty(),
                    "Pending media fabricated duration or changed draft");
                capture("video-pending", form);
                if (mode == "members-video-quit") {
                    const QPointer<QThreadPool> pool(qApp->findChild<QThreadPool*>("profileStoryVideoQueue"));
                    require(pool && pool->activeThreadCount() > 0, "No owned media work remained before quit");
                    const int active_before = pool->activeThreadCount();
                    QObject::connect(qApp, &QCoreApplication::aboutToQuit, qApp, [folder, pool, active_before] {
                        QFile witness(folder.filePath("video-quit-drained.json"));
                        if (witness.open(QIODevice::WriteOnly)) {
                            witness.write(QJsonDocument(QJsonObject{{"active_before", active_before},
                                {"active_after", pool ? pool->activeThreadCount() : -1},
                                {"released", QFile::exists(folder.filePath("members-released"))}}).toJson());
                        }
                    });
                    signal("video-quit-armed");
                } else {
                    QPointer<QDialog> replacement;
                    if (mode == "members-video-switch") {
                        actions.switch_account();
                        replacement = actions.open_profile();
                        require(replacement && replacement != page, "Video account replacement missing");
                    } else {
                        page->reject();
                    }
                    signal("members-release");
                    require(wait([&] { return exists("members-released"); }), "Retired video read did not finish");
                    settle(400);
                    require(!form || !form->isVisible(), "Late video reply reopened its retired member editor");
                    if (replacement) {
                        auto* target = dynamic_cast<ProfileStoryAlbumsController*>(
                            replacement->findChild<QObject*>("projectStoryAlbumsController"));
                        require(target && wait([&] { return target->snapshot().ok; })
                            && target->snapshot().owner_user_id == "u_bob", "Late video reply crossed account");
                        capture("video-switched", replacement);
                        replacement->reject();
                    } else {
                        capture("video-closed", actions.host);
                    }
                }
                std::cout << "[ok] actual native Story albums " << mode.toStdString() << '\n';
                return;
            }
            if (mode == "members-video-failure") {
                require(wait([&] { return exists("video-invalid-returned"); }), "Invalid-media fixture was not returned");
                auto* source = form->findChild<QObject*>("projectStoryAlbumMembersController");
                require(source, "Actual member source missing after invalid video");
                require(wait([&] {
                    auto* pool = qApp->findChild<QThreadPool*>("profileStoryVideoQueue");
                    return pool && pool->activeThreadCount() == 0;
                }), "Invalid video worker did not finish within original wait");
                settle();
                require(members->videoDurationText(index).isEmpty() && selected() == original_count
                    && save_members->isEnabled() && member_error->isHidden(),
                    "Invalid preview fabricated metadata, revoked draft or replaced editor errors");
                capture("video-unavailable", form);
                form->reject();
                open();
                require(wait(ready), "Video failure reopen did not reload real metadata");
            }
            if (mode == "members-video-gesture") {
                require(wait([&] { return exists("members-held"); }), "Video gesture read was not held");
                const auto from = members->photoRect(index).center();
                const auto to = members->photoRect(index - 1).center();
                members->setFocus();
                const bool focus_before_activation = members->hasFocus();
                // Injected mouse events do not perform native window activation.
                QApplication::setActiveWindow(members->window());
                members->setFocus(Qt::MouseFocusReason);
                require(wait([&] { return members->hasFocus(); }),
                    "Video gesture focus precondition was not established");
                require(index > 0 && !members->selected(index) && !members->selected(index - 1),
                    "Video range fixture did not supply two unselected neighbours");
                QMouseEvent press(QEvent::MouseButtonPress, QPointF(from), QPointF(members->mapToGlobal(from)),
                    Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QMouseEvent move(QEvent::MouseMove, QPointF(to), QPointF(members->mapToGlobal(to)),
                    Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(members, &press);
                QApplication::sendEvent(members, &move);
                require(selected() == original_count + 2, "Video range preview did not select both neighbours");
                const auto geometry_before = members->geometry();
                QJsonObject publication_state{{"focus_before_activation", focus_before_activation},
                    {"focus_before_publication", members->hasFocus()},
                    {"selected_before", selected()}, {"video_selected_before", members->selected(index)},
                    {"neighbour_selected_before", members->selected(index - 1)}};
                signal("members-release");
                require(wait([&] { return video_ready(members, index); }), "Actual video frame/time did not arrive during gesture");
                publication_state.insert("focus_after_publication", members->hasFocus());
                publication_state.insert("selected_after", selected());
                publication_state.insert("video_selected_after", members->selected(index));
                publication_state.insert("neighbour_selected_after", members->selected(index - 1));
                publication_state.insert("geometry_unchanged", members->geometry() == geometry_before);
                QFile publication_witness(folder.filePath("video-publication-state.json"));
                require(publication_witness.open(QIODevice::WriteOnly), "Video publication witness missing");
                publication_witness.write(QJsonDocument(publication_state).toJson());
                publication_witness.close();
                require(selected() == original_count + 2 && members->selected(index) && members->selected(index - 1)
                    && members->hasFocus() && members->geometry() == geometry_before,
                    "Video publication reset draft range, focus or geometry");
                capture("video-range-preview", form);
                QMouseEvent release(QEvent::MouseButtonRelease, QPointF(to), QPointF(members->mapToGlobal(to)),
                    Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(members, &release);
                // Restore the original draft so the shared Save assertions remain exact.
                click(candidate_ids[index]);
                click(candidate_ids[index - 1]);
                require(selected() == original_count, "Video range commit/restoration failed");
            }
            require(wait([&] { return video_ready(members, index); }), "Actual MP4 poster/time was not decoded");
            require(selected() == original_count && members->selecting() && members->videoBadgeRect(index).isEmpty(),
                "Decoded media changed selection or exposed a badge in selection mode");
            capture("video-decoded", form);
        }
        if (read_hold || write_hold) {
            if (write_hold) {
                click(add_id);
                save_current();
                // A second event must not issue a second write while the first is held.
                save_members->click();
            }
            require(wait([&] { return exists("members-held"); }), "Owned member request was not held");
            QPointer<QDialog> cover;
            QPointer<QDialog> replacement;
            if (mode.endsWith("covered")) {
                cover = actions.cover();
                require(cover && actions.active() == cover, "Member covering sheet missing");
            } else if (mode.endsWith("switch")) {
                actions.switch_account();
                replacement = actions.open_profile();
                require(replacement && replacement != page, "Member account replacement missing");
            } else {
                page->reject();
            }
            signal("members-release");
            require(wait([&] { return exists("members-released"); }), "Held member request did not finish");
            settle(400);
            if (cover) {
                require(actions.active() == cover, "Member reply dismissed unrelated top sheet");
                if (write_hold) {
                    require(wait([&] { return albums && !albums->pending() && albums->snapshot().revision == revision + 1; })
                        && (!form || !form->isVisible()), "Covered member acknowledgement did not close exact child");
                } else {
                    require(form && wait(ready), "Covered catalogue result was lost");
                }
                capture("members-covered", cover);
                cover->reject();
                if (form && form->isVisible()) {
                    form->reject();
                }
                page->reject();
            } else if (replacement) {
                const auto* replacement_albums = dynamic_cast<ProfileStoryAlbumsController*>(
                    replacement->findChild<QObject*>("projectStoryAlbumsController"));
                require(replacement_albums && wait([&] { return replacement_albums->snapshot().ok; })
                    && replacement_albums->snapshot().owner_user_id == "u_bob", "Old member reply crossed account");
                capture("members-switched", replacement);
                replacement->reject();
            } else {
                require(!page || !page->isVisible(), "Member reply reopened closed profile");
                capture("members-closed", actions.host);
            }
        } else if (mode == "members-noop" || mode == "members-cancel" || mode == "members-empty") {
            if (mode.endsWith("cancel")) {
                click(add_id);
                key(members, Qt::Key_Escape);
            } else {
                save_current();
            }
            require(wait([&] { return !form || !form->isVisible(); }) && albums->snapshot().revision == revision,
                "Cancel/unchanged Save mutated album");
            page->reject();
        } else {
            if (mode == "members-limit") {
                require(selected() == 100, "Limit fixture missing original 100");
                click(add_id);
                require(selected() == 100 && member_error->isVisible() && member_error->text().contains("100"),
                    "Member limit silently accepted/pruned selection");
                capture("members-limit", form);
                click(remove_id);
            }
            if (mode == "members-clear") {
                for (const auto& story : initial.albums.front().stories) {
                    click(QString::fromStdString(story.id));
                }
                require(selected() == 0 && members->selecting(), "Clear entered player mode or retained members");
            } else {
                click(add_id);
                require(save_members->text() == (mode == "members-limit" ? "Save" : "Add Stories"),
                    "Addition/removal footer label disagreed with draft");
            }
            capture("members-selected", form);
            if (mode == "members-rollback" || mode == "members-conflict" || mode == "members-drop") {
                save_current();
                require(wait([&] { return form && member_error->isVisible() && save_members->isEnabled()
                    && !albums->pending(); }), "Unconfirmed member write lost draft/error");
                capture("members-write-error", form);
                require(selected() == original_count + 1, "Failed write lost selected draft");
                if (mode == "members-rollback") {
                    commit();
                } else {
                    form->reject();
                    require(wait([&] { return albums && !albums->pending()
                        && albums->snapshot().revision == revision + 1; }), "Uncertain member write did not reconcile");
                    ++revision;
                }
            } else {
                commit();
            }
            if (mode == "members-paging" || mode == "members-cycle") {
                open();
                require(wait(ready) && members->photoCount() == 50, "Candidate first page boundary changed");
                click_more();
                if (mode == "members-cycle") {
                    require(wait([&] { return member_error->isVisible() && more_members->isEnabled(); })
                        && members->photoCount() == 50 && !save_members->isEnabled(),
                        "Cyclic candidate page was appended or became writable");
                    capture("members-cycle-error", form);
                    click_more();
                }
                require(wait(ready) && members->photoCount() == candidate_ids.size() && more_members->isHidden(),
                    "Candidate pagination lost final page");
                require(selected() == original_count + 1, "Pagination pruned unseen selected member");
                click(remove_id);
                capture("members-paged", form);
                commit();
            }
            if (mode == "members-basic") {
                std::vector<std::string> expected;
                for (const auto& story : initial.albums.front().stories) {
                    expected.push_back(story.id);
                }
                expected.push_back(add_id.toStdString());
                require(wait([&] {
                    std::vector<std::string> actual;
                    for (const auto& story : controller->stories_snapshot()) {
                        actual.push_back(story.id);
                    }
                    return controller->selected_album() == initial.albums.front().id && actual == expected
                        && grid->photoCount() == static_cast<int>(expected.size());
                }), "Confirmed member update did not refresh the selected album's exact ordered grid source");
                capture("members");
            }
            if (mode == "members-video") {
                const auto has_video = [&] {
                    const auto rows = controller->stories_snapshot();
                    const auto found = std::find_if(rows.begin(), rows.end(),
                        [&](const auto& row) { return row.id == add_id.toStdString(); });
                    return found != rows.end() && video_ready(grid, static_cast<int>(found - rows.begin()))
                        && !grid->videoBadgeRect(static_cast<int>(found - rows.begin())).isEmpty();
                };
                require(wait(has_video), "Real Profile video poster/badge missing after member Save");
                scroll->ensureWidgetVisible(grid);
                capture("video-profile", page);
                activate(initial.albums.front().id);
                require(wait([&] { return controller->selected_album() == initial.albums.front().id && has_video(); }),
                    "Selected album did not decode its real video poster/badge");
                capture("video-album", page);
                auto* archive_entry = dynamic_cast<NativeSettingsRow*>(page->findChild<QWidget*>("profileStoryArchive"));
                require(archive_entry && archive_entry->isVisible(), "Real video Archive entry missing");
                scroll->ensureWidgetVisible(archive_entry);
                settle();
                archive_entry->click();
                QPointer<QDialog> archive(actions.active());
                require(archive && archive != page && archive->objectName() == "storyArchiveModal",
                    "Real video Archive route missing");
                auto* archive_source = dynamic_cast<ProfileStoriesController*>(
                    archive->findChild<QObject*>("projectProfileStoriesController"));
                auto* archive_grid = dynamic_cast<NativeStoriesPhotoGrid*>(
                    archive->findChild<QWidget*>("profileModalStoriesGrid"));
                require(archive_source && archive_grid && wait([&] {
                    const auto rows = archive_source->stories_snapshot();
                    const auto found = std::find_if(rows.begin(), rows.end(),
                        [&](const auto& row) { return row.id == add_id.toStdString(); });
                    return found != rows.end() && video_ready(archive_grid, static_cast<int>(found - rows.begin()))
                        && !archive_grid->videoBadgeRect(static_cast<int>(found - rows.begin())).isEmpty();
                }), "Real Archive video poster/badge missing");
                capture("video-archive", archive);
                archive->reject();
            }
            capture("members-final", page);
            page->reject();
        }
        std::cout << "[ok] actual native Story albums " << mode.toStdString() << '\n';
        return;
    }

    if (crud) {
        require(initial.owner_user_id == "u_alice", "Native album edit crossed account ownership");
        const auto sheet = [&](const QString& name) {
            QPointer<QDialog> dialog(actions.active());
            require(dialog && dialog->isVisible() && dialog->objectName() == name,
                "Actual native album sheet was not active");
            return dialog;
        };
        const auto editor = [&](QDialog* dialog) {
            auto* value = dialog->findChild<QTextEdit*>("projectStoryAlbumTitleEdit");
            require(value && value->isVisible(), "Actual native album name field missing");
            return value;
        };
        const auto capture_sheet = [&](const QString& label, QDialog* dialog) {
            const auto value = QMessageBox::StandardButton(dialog->objectName() == "projectStoryAlbumLimitModal"
                ? QMessageBox::Ok : QMessageBox::Yes);
            auto* button = standard_button(dialog, value);
            require(button->isVisible() && dialog->rect().contains(button->mapTo(dialog, button->rect().topLeft()))
                && dialog->rect().contains(button->mapTo(dialog, button->rect().bottomRight())),
                "Native album sheet confirmation was outside its captured viewport");
            if (dialog->objectName() == "projectStoryAlbumNameModal") {
                auto* field = editor(dialog);
                require(dialog->rect().contains(field->mapTo(dialog, field->rect().topLeft()))
                    && dialog->rect().contains(field->mapTo(dialog, field->rect().bottomRight())),
                    "Native album title field was outside its captured viewport");
            }
            capture(label, dialog);
        };
        const auto open_create = [&] {
            activate("add");
            return sheet("projectStoryAlbumNameModal");
        };
        const auto open_name = [&](const std::string& id) {
            menu(QString::fromStdString(id), "Edit Name");
            return sheet("projectStoryAlbumNameModal");
        };
        const auto save = [&](QDialog* dialog, const QString& title) {
            editor(dialog)->setPlainText(title);
            auto* button = standard_button(dialog, QMessageBox::Yes);
            require(button->isEnabled(), "Native album form remained busy");
            button->click();
            settle();
        };
        const auto closed = [&](const QPointer<QDialog>& dialog) {
            return wait([&] { return !dialog || !dialog->isVisible(); });
        };
        const auto settled_revision = [&](long long revision) {
            return wait([&] { return albums && !albums->pending() && albums->snapshot().revision == revision; });
        };
        const auto lookup = [&](const std::string& id) {
            const auto current = albums->snapshot();
            for (const auto& album : current.albums) {
                if (album.id == id) {
                    return album;
                }
            }
            throw std::runtime_error("Confirmed native album target missing");
        };
        const auto member_ids = [](const backend::StoryAlbum& album) {
            std::vector<std::string> ids;
            for (const auto& story : album.stories) {
                ids.push_back(story.id);
            }
            return ids;
        };
        const auto confirm_delete = [&](const std::string& id, bool cancel) {
            menu(QString::fromStdString(id), "Delete Album");
            auto dialog = sheet("projectStoryAlbumDeleteModal");
            capture_sheet(cancel ? "crud-delete-cancel" : "crud-delete-confirm", dialog);
            standard_button(dialog, cancel ? QMessageBox::No : QMessageBox::Yes)->click();
            require(closed(dialog), "Native album delete confirmation did not close");
        };
        const auto check_error = [&](const QPointer<QDialog>& dialog) {
            require(wait([&] {
                auto* error = dialog ? dialog->findChild<QLabel*>("nativeMessageError") : nullptr;
                return dialog && actions.active() == dialog && error && error->isVisible() && !error->text().isEmpty()
                    && !dialog->property("projectStoryAlbumSubmitting").toBool() && !albums->pending();
            }), "Unconfirmed native album write was hidden or reported as success");
            capture_sheet("crud-write-error", dialog);
        };
        int raster_sequence = 0;
        const auto require_stars = [&](const std::string& id, int expected) {
            scroll->ensureWidgetVisible(tabs, 0, 20);
            const auto key = QString::fromStdString(id);
            require(wait([&] {
                const auto box = tabs->tabRect(key);
                return !box.isEmpty() && tabs->visibleRegion().contains(box);
            }), "Selected emoji album tab was not fully visible");
            ++raster_sequence;
            capture("crud-star-before-scroll-" + QString::number(raster_sequence));
            const auto clear_viewport = [&] {
                return tabs->rect().intersected(tabs->visibleRegion().boundingRect()).adjusted(24, 0, -24, 0);
            };
            for (int attempt = 0; attempt < 40 && !clear_viewport().contains(tabs->tabRect(key)); ++attempt) {
                const auto box = tabs->tabRect(key);
                const auto viewport = clear_viewport();
                const int direction = box.center().x() > viewport.center().x() ? -1 : 1;
                const auto position = viewport.center();
                QWheelEvent wheel(QPointF(position), QPointF(tabs->mapToGlobal(position)),
                    QPoint(direction * 40, 0), QPoint(direction * 120, 0), Qt::NoButton, Qt::NoModifier,
                    Qt::NoScrollPhase, false);
                QApplication::sendEvent(tabs, &wheel);
                settle(20);
            }
            capture("crud-star-raster-" + QString::number(raster_sequence));
            const auto box = tabs->tabRect(key);
            require(clear_viewport().contains(box), "Emoji album label remained under the actual edge fade");
            const auto pixels = tabs->grab(box).toImage();
            require(pixels.save(folder.filePath("album-raster-tab-" + QString::number(raster_sequence) + ".png")),
                "Actual album tab raster evidence missing");
            const auto dpr = pixels.devicePixelRatio();
            int gold_pixels = 0;
            int gold_runs = 0;
            bool previous = false;
            for (int x = 0; x < pixels.width(); ++x) {
                int gold = 0;
                for (int y = 0; y < pixels.height(); ++y) {
                    const auto color = pixels.pixelColor(x, y);
                    // Use the sprite's saturated core, excluding ClearType text fringes.
                    if (color.red() > 200 && color.green() > 150 && color.blue() < 60) {
                        ++gold;
                    }
                }
                gold_pixels += gold;
                const bool current = gold >= std::max(1, qRound(2 * dpr));
                if (current && !previous) {
                    ++gold_runs;
                }
                previous = current;
            }
            std::cerr << "[album-raster] expected=" << expected << " gold_runs=" << gold_runs
                << " gold_pixels=" << gold_pixels << " dpr=" << dpr << '\n';
            require(gold_runs == expected && gold_pixels >= expected * 24 * dpr * dpr,
                "Actual album tab did not render the expected separate gold star emoji");
        };
        if (mode == "crud-basic") {
            auto form = open_create();
            require(editor(form)->toPlainText().isEmpty(), "New native album invented an initial name");
            capture_sheet("crud-create", form);
            save(form, QString());
            require(form && !editor(form)->accessibleDescription().isEmpty()
                && albums->snapshot().revision == initial.revision, "Empty native name sent a write");
            save(form, QString(13, QLatin1Char('A')));
            require(form && !editor(form)->accessibleDescription().isEmpty()
                && albums->snapshot().revision == initial.revision, "Oversize native name sent a write");
            capture_sheet("crud-invalid-name", form);
            standard_button(form, QMessageBox::Cancel)->click();
            require(closed(form), "Native create Cancel did not close");
            form = open_create();
            const auto title = QString::fromUtf8("🌟🌟🌟🌟🌟🌟");
            require(title.size() == 12, "Native UTF16 name fixture changed");
            save(form, title);
            require(closed(form) && settled_revision(initial.revision + 1), "Native creation did not confirm");
            const auto created = albums->snapshot().albums.back();
            require(created.title == title.toStdString() && created.stories.empty()
                && controller->selected_album() == created.id, "Native create invented ID/content/selection");
            require_stars(created.id, 6);
            capture("crud-created");
            form = open_name(created.id);
            save(form, title);
            require(closed(form) && albums->snapshot().revision == initial.revision + 1,
                "Unchanged native name sent a mutation");
            form = open_name(created.id);
            capture_sheet("crud-name", form);
            const auto mixed = QString::fromUtf8("Album 🌟");
            save(form, mixed);
            require(closed(form) && settled_revision(initial.revision + 2)
                && lookup(created.id).title == mixed.toStdString(), "Native name edit did not persist");
            require_stars(created.id, 1);
            capture("crud-mixed-title");
            form = open_name(initial.albums.front().id);
            const auto rtl = QString::fromUtf8("مرحبا 🌟");
            save(form, rtl);
            require(closed(form) && settled_revision(initial.revision + 3)
                && member_ids(lookup(initial.albums.front().id)) == member_ids(initial.albums.front()),
                "Native rename cleared or reordered private/hidden/expired members");
            require(lookup(initial.albums.front().id).title == rtl.toStdString(), "RTL album title did not persist");
            activate(initial.albums.front().id);
            require_stars(initial.albums.front().id, 1);
            capture("crud-rtl-title");
            activate(created.id);
            confirm_delete(created.id, true);
            require(albums->snapshot().revision == initial.revision + 3, "Delete Cancel sent a write");
            confirm_delete(created.id, false);
            require(settled_revision(initial.revision + 4) && albums->snapshot().albums.size() == initial.albums.size()
                && controller->selected_album().empty(), "Native delete did not remove only its album selection");
        } else if (mode == "crud-legacy-name") {
            const auto original = initial.albums.front();
            const auto legacy = QString::fromStdString(original.title);
            require(legacy.size() == 48, "Legacy native title fixture changed");
            auto form = open_name(original.id);
            require(editor(form)->toPlainText() == legacy, "Opening native rename truncated a legal service title");
            capture_sheet("crud-legacy-name", form);
            standard_button(form, QMessageBox::Cancel)->click();
            require(closed(form) && lookup(original.id).title == original.title, "Legacy Cancel changed the title");
            form = open_name(original.id);
            save(form, legacy);
            require(closed(form) && albums->snapshot().revision == initial.revision,
                "Unchanged legacy native title was rejected or rewritten");
            form = open_name(original.id);
            save(form, "Native title");
            require(closed(form) && settled_revision(initial.revision + 1)
                && lookup(original.id).title == "Native title"
                && member_ids(lookup(original.id)) == member_ids(original), "Legacy rename lost ordered members");
        } else if (mode == "crud-add-only") {
            require(initial.albums.empty() && initial.has_own_stories && tabs->tabs().size() == 1
                && tabs->tabs().front().id == "add", "Own Story with no album lost its Add-only strip");
            auto form = open_create();
            capture_sheet("crud-add-only-name", form);
            save(form, "First Album");
            require(closed(form) && settled_revision(1) && albums->snapshot().albums.size() == 1
                && tabs->tabs().size() == 3 && tabs->tabs().front().id == "all"
                && tabs->tabs().back().id == "add", "Real first album did not replace the Add-only state");
        } else if (mode == "crud-no-own") {
            require(!initial.has_own_stories && initial.albums.size() == 1 && tabs->tabs().size() == 2,
                "Existing empty album invented own Story availability");
            const auto id = initial.albums.front().id;
            menu(QString::fromStdString(id), "Edit Name", [&](QMenu* popup) {
                require(popup->actions().size() == 4 && popup->actions()[0]->text() == "Share"
                    && popup->actions()[1]->text() == "Add Stories" && popup->actions()[2]->text() == "Edit Name"
                    && popup->actions()[3]->text() == "Delete Album",
                    "One album lost share/member/name/delete actions or exposed reorder permission");
                capture("crud-no-own-menu", popup);
            });
            auto form = sheet("projectStoryAlbumNameModal");
            capture_sheet("crud-no-own-name", form);
            save(form, "Kept");
            require(closed(form) && settled_revision(initial.revision + 1), "Existing empty album could not be renamed");
            confirm_delete(id, false);
            require(settled_revision(initial.revision + 2) && albums->snapshot().albums.empty()
                && tabs->isHidden(), "Deleting last empty album invented an Add entry");
        } else if (mode == "crud-foreign-only") {
            require(!initial.has_own_stories && initial.albums.empty() && tabs->isHidden(),
                "Foreign Stories enabled own album creation");
        } else if (mode == "crud-legacy-capability") {
            require(!initial.has_own_stories && initial.albums.size() == 3 && tabs->tabs().size() == 4,
                "Missing optional metadata invented an Add entry or removed old albums");
            activate(initial.albums.front().id);
            require(wait([&] { return controller->stories_snapshot().size() == initial.albums.front().stories.size(); }),
                "Legacy response disabled existing album member reads");
        } else if (mode == "crud-limit") {
            require(initial.albums.size() == 100 && initial.has_own_stories, "Native album limit fixture changed");
            activate("add");
            auto limit = sheet("projectStoryAlbumLimitModal");
            capture_sheet("crud-limit", limit);
            standard_button(limit, QMessageBox::Ok)->click();
            require(closed(limit) && albums->snapshot().revision == initial.revision,
                "Native album limit sent an unconfirmed write");
        } else if (mode == "crud-deleted-last") {
            require(initial.has_own_stories, "Deleted-last fixture began without own Stories");
            signal("crud-delete-source-ready");
            require(wait([&] { return exists("crud-source-deleted"); }), "Owned deletion source fixture missing");
            albums->refresh();
            controller->refresh();
            require(wait([&] { return !albums->pending() && !albums->snapshot().has_own_stories
                && controller->stories_snapshot().empty(); }), "Last own deletion left stale creation availability");
            require(tabs->tabs().size() == initial.albums.size() + 1
                && std::none_of(tabs->tabs().begin(), tabs->tabs().end(), [](const auto& tab) { return tab.id == "add"; }),
                "Last own deletion removed albums or retained Add");
        } else if (mode == "crud-conflict" || mode == "crud-rollback" || mode == "crud-drop") {
            auto form = open_create();
            save(form, "Native Album");
            check_error(form);
            if (mode == "crud-rollback") {
                require(albums->snapshot().revision == initial.revision
                    && albums->snapshot().albums.size() == initial.albums.size(), "Failed create escaped save rollback");
                save(form, "Native Album");
                require(closed(form) && settled_revision(initial.revision + 1), "Manual native retry did not confirm");
            } else {
                save(form, "Native Album");
                check_error(form);
                standard_button(form, QMessageBox::Cancel)->click();
                require(closed(form), "Uncertain native form could not be cancelled");
                if (albums->snapshot().revision != initial.revision + 1) {
                    retry->click();
                }
                require(settled_revision(initial.revision + 1), "Uncertain native write did not read canonical state");
                if (mode == "crud-conflict") {
                    form = open_create();
                    save(form, "Native Album");
                    require(closed(form) && settled_revision(initial.revision + 2),
                        "Reopened native form did not use the current revision");
                } else {
                    require(albums->snapshot().albums.size() == initial.albums.size() + 1
                        && albums->snapshot().albums.back().title == "Native Album",
                        "Dropped native reply lost or duplicated its durable album");
                }
            }
        } else if (mode == "crud-close" || mode == "crud-covered" || mode == "crud-switch") {
            auto form = open_create();
            save(form, "Held Album");
            require(wait([&] { return exists("crud-write-held"); }), "Owned native write hold missing");
            capture_sheet("crud-write-pending", form);
            QPointer<QDialog> cover;
            QPointer<QDialog> replacement;
            QPointer<ProfileStoryAlbumsController> replacement_albums;
            if (mode == "crud-close") {
                page->reject();
            } else if (mode == "crud-covered") {
                cover = actions.cover();
                require(cover && actions.active() == cover, "Owned native write cover missing");
            } else {
                actions.switch_account();
                QFile witness(folder.filePath("management-account-switch.json"));
                require(witness.open(QIODevice::ReadOnly), "Actual native write account witness missing");
                const auto account = QJsonDocument::fromJson(witness.readAll()).object();
                require(account.value("target_actor").toString() == "u_bob", "Native write switch target incorrect");
                for (const auto* field : {"provider_changed", "session_changed", "generation_changed", "source_retained",
                         "source_store_preserved", "independent_store", "canonical_target", "source_request_pending"}) {
                    require(account.value(QLatin1String(field)).toBool(), "Native pending write account isolation failed");
                }
                replacement = actions.open_profile();
                replacement_albums = replacement ? dynamic_cast<ProfileStoryAlbumsController*>(
                    replacement->findChild<QObject*>("projectStoryAlbumsController")) : nullptr;
                require(replacement_albums && wait([&] { return replacement_albums->snapshot().ok
                    && replacement_albums->snapshot().owner_user_id == "u_bob"; }), "Actual Bob album source missing");
            }
            signal("crud-write-release");
            require(wait([&] { return exists("crud-write-released"); }), "Owned native write never completed");
            if (cover) {
                require(settled_revision(initial.revision + 1) && actions.active() == cover,
                    "Completed native write dismissed an unrelated sheet");
                require(!form || !form->isVisible(), "Covered native form did not close after its confirmed write");
                capture("crud-covered", cover);
                cover->reject();
            } else {
                settle(300);
                require(!albums || !albums->snapshot().ok, "Retired native edit source remained available");
                if (replacement) {
                    require(replacement_albums->snapshot().owner_user_id == "u_bob",
                        "Alice write response replaced Bob's source");
                    capture("crud-after-switch", replacement);
                    replacement->reject();
                }
                std::cout << "[ok] actual native Story albums " << mode.toStdString() << '\n';
                return;
            }
        } else {
            throw std::runtime_error("Unknown native album CRUD case");
        }
        if (page) {
            capture("crud-final", page);
            page->reject();
        }
        require(!albums || !albums->snapshot().ok, "Closed native edit page kept a usable source");
        std::cout << "[ok] actual native Story albums " << mode.toStdString() << '\n';
        return;
    }

    if (mode == "empty" || mode.startsWith("empty-")) {
        activate(initial.albums.back().id);
        auto* empty = page->findChild<QLabel*>("profileModalStoriesEmpty");
        require(wait([&] { return controller->selected_album() == initial.albums.back().id
            && controller->stories_snapshot().empty() && grid->photoCount() == 0
            && empty->text() == "Add some of your stories to this album."; }), "Actual empty album source missing");
        auto* card = page->findChild<QWidget*>("storyAlbumEmpty");
        auto* title = page->findChild<QLabel*>("storyAlbumEmptyTitle");
        auto* help = page->findChild<QLabel*>("storyAlbumEmptyText");
        const QPointer<QPushButton> add(page->findChild<QPushButton*>("storyAlbumEmptyAdd"));
        require(card && title && help && add && wait([&] { return card->isVisible() && add->isEnabled(); }),
            "Authenticated empty album card/action missing");
        require(title->text() == "Organize Your Stories" && title->font().pixelSize() == 16
            && title->font().weight() == QFont::DemiBold
            && help->text() == "Add some of your stories to this album."
            && add->text() == "Add Stories" && add->height() == 34,
            "Authenticated empty album source presentation changed");
        capture("empty");
        require(wait([&] {
            scroll->ensureWidgetVisible(add, 0, 20);
            return add->visibleRegion().contains(add->rect());
        }), "Authenticated empty album action was clipped");
        if (mode == "empty-close" || mode == "empty-covered" || mode == "empty-switch") {
            if (mode == "empty-switch") {
                signal("album-refresh-ready");
                albums->refresh();
                require(wait([&] { return exists("album-read-held"); }), "Empty action source read was not held");
            }
            QPointer<QDialog> cover;
            QPointer<QDialog> replacement;
            if (mode == "empty-close") {
                page->reject();
            } else if (mode == "empty-covered") {
                cover = actions.cover();
                require(cover && actions.active() == cover, "Empty action cover missing");
            } else {
                actions.switch_account();
                replacement = actions.open_profile();
                require(replacement && replacement != page, "Empty action account replacement missing");
            }
            if (add) {
                require(QMetaObject::invokeMethod(add, "clicked", Qt::DirectConnection, Q_ARG(bool, false)),
                    "Retired empty action callback could not be exercised");
            }
            if (mode == "empty-switch") {
                signal("album-read-release");
                require(wait([&] { return exists("album-read-released"); }), "Empty action source read not released");
            }
            settle(80);
            require(!actions.active() || actions.active()->objectName() != "projectStoryAlbumMembersModal",
                "Retired or covered empty action opened member editor");
            if (cover) {
                require(actions.active() == cover, "Empty action dismissed unrelated cover");
                capture("empty-covered", cover);
                cover->reject();
            } else {
                require(!albums || !albums->snapshot().ok, "Retired empty source remained available");
                if (replacement) {
                    const auto* target = dynamic_cast<ProfileStoryAlbumsController*>(
                        replacement->findChild<QObject*>("projectStoryAlbumsController"));
                    require(target && wait([&] { return target->snapshot().ok; })
                        && target->snapshot().owner_user_id == "u_bob", "Old empty action crossed account");
                    capture("empty-switched", replacement);
                    replacement->reject();
                } else {
                    capture("empty-closed", actions.host);
                }
                std::cout << "[ok] actual native Story albums " << mode.toStdString() << '\n';
                return;
            }
        } else {
            add->click();
            QPointer<QDialog> form(actions.active());
            require(form && form->objectName() == "projectStoryAlbumMembersModal",
                "Empty action did not open real member editor");
            auto* members = dynamic_cast<NativeStoriesPhotoGrid*>(form->findChild<QWidget*>("storyAlbumSelectionGrid"));
            auto* save = form->findChild<QPushButton*>("storyAlbumSelectionSave");
            require(members && save && wait([&] {
                return form->property("projectStoryAlbumCandidatesLoaded").toBool() && save->isEnabled();
            }) && form->property("projectStoryAlbumSelectedCount").toInt() == 0,
                "Empty action did not load real unselected candidates");
            capture("empty-editor", form);
            if (mode == "empty-add") {
                require(members->photoCount() > 0, "Empty action candidate source missing");
                members->photoActivated(0);
                require(form->property("projectStoryAlbumSelectedCount").toInt() == 1,
                    "Empty action candidate selection failed");
                require(save->isEnabled() && save->visibleRegion().contains(save->rect().center()),
                    "Empty action Save point was not reachable");
                save->click();
                require(wait([&] { return (!form || !form->isVisible()) && !albums->pending()
                    && albums->snapshot().revision == initial.revision + 1
                    && controller->stories_snapshot().size() == 1 && grid->photoCount() == 1; }),
                    "Empty action did not apply canonical member Save");
                require(card->isHidden() && controller->selected_album() == initial.albums.back().id,
                    "Successful empty action retained empty card or changed album");
                save_source("empty-added");
                capture("empty-added");
            } else {
                key(form, Qt::Key_Escape);
                require(wait([&] { return !form || !form->isVisible(); })
                    && albums->snapshot().revision == initial.revision
                    && controller->stories_snapshot().empty() && card->isVisible(),
                    "Empty action Cancel changed canonical album");
            }
        }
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
