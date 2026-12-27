#include "app_desktop/tests/profile_stories_smoke.h"
#include "app_desktop/tests/profile_story_management_smoke.h"
#include "app_desktop/tests/story_album_sharing_smoke.h"

#include "app_desktop/desktop_profile_header.h"
#include "app_desktop/profile/profile_stories_controller.h"

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QScrollArea>
#include <QTimer>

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

void settle(int duration = 30) {
    QElapsedTimer timer;
    timer.start();
    do {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
    } while (timer.elapsed() < duration);
}

bool wait(const std::function<bool()>& predicate) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < 8000) {
        settle(5);
    }
    return predicate();
}
} // namespace

void verify_profile_stories(const ProfileStoriesSmokeActions& actions) {
    const QDir folder(actions.evidence);
    QFile input(folder.filePath("profile-stories-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned profile fixture input missing");
    const auto scenario = QJsonDocument::fromJson(input.readAll()).object().value("case").toString();
    if (scenario.startsWith("share-")) {
        verify_story_album_sharing(actions);
        return;
    }
    if (scenario.startsWith("album-")) {
        verify_story_albums(actions);
        return;
    }
    if (scenario.startsWith("recent-")) {
        verify_story_recent(actions);
        return;
    }
    if (scenario.startsWith("archive-")) {
        verify_story_archive(actions);
        return;
    }
    if (scenario.startsWith("manage-")) {
        verify_profile_story_management(actions);
        return;
    }
    require(scenario == "refresh" || scenario == "failure" || scenario == "close" || scenario == "pagination",
        "Unknown owned profile freshness scenario");
    const auto signal = [&](const QString& name) {
        QFile file(folder.filePath(name));
        require(file.open(QIODevice::WriteOnly), "Owned profile signal could not be written");
        require(file.write("ready") == 5, "Owned profile signal was truncated");
    };
    const auto exists = [&](const QString& name) { return QFile::exists(folder.filePath(name)); };
    QPointer<QDialog> page(actions.open_profile());
    require(page, "Actual My Profile did not open");
    const QPointer<ProfileStoriesController> controller(dynamic_cast<ProfileStoriesController*>(
        page->findChild<QObject*>("projectProfileStoriesController")));
    const QPointer<NativeStoriesPhotoGrid> grid(dynamic_cast<NativeStoriesPhotoGrid*>(
        page->findChild<QWidget*>("profileModalStoriesGrid")));
    auto* status = page->findChild<QLabel*>("profileModalStoriesEmpty");
    require(controller && grid && status, "Actual profile Stories projection missing");
    // This case checks explicit refresh; the existing full workflow independently
    // checks the unchanged periodic refresh and loaded-page retention.
    int periodic_timers = 0;
    for (auto* timer : controller->findChildren<QTimer*>(QString(), Qt::FindDirectChildrenOnly)) {
        require(timer->interval() == 15000, "Production profile refresh interval changed");
        if (scenario != "pagination") {
            timer->stop();
        }
        ++periodic_timers;
    }
    require(periodic_timers == 1, "Profile refresh timer fixture did not identify its owner");
    const auto capture = [&](const QString& label) {
        auto* scroll = page->findChild<QScrollArea*>("profileModalScroll");
        require(scroll, "Actual profile scroll area missing");
        settle(250);
        for (int attempt = 0; attempt < 2; ++attempt) {
            scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
            settle(40);
        }
        const auto visible = grid->visibleRegion().boundingRect();
        QFile geometry(folder.filePath("profile-layout-" + label + ".json"));
        require(geometry.open(QIODevice::WriteOnly), "Profile visibility evidence could not be saved");
        geometry.write(QJsonDocument(QJsonObject{
            {"page_height", page->height()}, {"grid_height", grid->height()},
            {"grid_top_in_viewport", grid->mapTo(scroll->viewport(), QPoint()).y()},
            {"scroll_maximum", scroll->verticalScrollBar()->maximum()},
            {"scroll_value", scroll->verticalScrollBar()->value()},
            {"visible_width", visible.width()}, {"visible_height", visible.height()}
        }).toJson());
        require(visible.width() > 16 && visible.height() > 16,
            "Actual profile Stories grid was not reachable through its visible viewport");
        require(page->grab().save(folder.filePath("profile-" + label + "-refresh.png")),
            "Actual visible profile capture failed");
        require(grid->grab().save(folder.filePath("profile-" + label + "-grid.png")),
            "Actual profile tile capture failed");
    };
    const int initial_count = scenario == "pagination" ? 50 : 2;
    require(wait([&] { return grid && grid->photoCount() == initial_count && status->isHidden(); }),
        "Actual profile did not load persisted fixture photos");
    capture("before");
    if (scenario == "pagination") {
        auto* more = page->findChild<QPushButton*>("profileStoriesMore");
        require(more && more->isVisible() && more->isEnabled(), "Actual profile omitted its second page");
        more->click();
        require(wait([&] { return grid->photoCount() == 51 && more->isHidden(); }),
            "Actual profile did not append its persisted second page");
        signal("profile-mutate");
        require(wait([&] { return exists("profile-mutation-done"); }), "Remote profile publication failed");
        QElapsedTimer periodic;
        periodic.start();
        while (grid->photoCount() != 52 && periodic.elapsed() < 30000) {
            settle(10);
        }
        require(grid->photoCount() == 52 && status->isHidden() && more->isHidden(),
            "Automatic profile refresh lost loaded pages or the remote publication");
        capture("after");
        std::cout << "[ok] actual profile pagination and periodic refresh retained all loaded Stories\n";
        page->reject();
        return;
    }
    signal("profile-refresh-arm");
    controller->refresh();
    require(wait([&] { return exists("profile-refresh-held"); }), "Actual old profile snapshot was not held");
    signal("profile-mutate");
    require(wait([&] { return exists("profile-mutation-done"); }), "Remote real story mutation did not finish");
    for (int index = 0; index < 7; ++index) {
        controller->refresh();
    }
    if (scenario == "close") {
        page->reject();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    signal("profile-refresh-release");
    require(wait([&] { return exists("profile-refresh-released"); }), "Owned snapshot was not released");
    if (scenario == "close") {
        settle(500);
        require(!page || !page->isVisible(), "Closed profile was reopened by pending refresh");
        std::cout << "[ok] closed profile retired its queued explicit Stories refresh\n";
        return;
    }
    require(wait([&] { return grid && grid->photoCount() == 1 && status->isHidden(); }),
        "Explicit profile refresh was lost behind the old list or thumbnail response");
    capture("after");
    require(!status->text().contains("could not"), "Overtaken profile error replaced current state");
    std::cout << "[ok] explicit profile Stories refresh coalesced after real durable mutation\n";
    page->reject();
}
} // namespace telegram_like::client::app_desktop
