#include "app_desktop/tests/favorite_reaction_smoke.h"

#include <QAbstractAnimation>
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLabel>
#include <QPushButton>
#include <QThread>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& predicate) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < 15000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return predicate();
}

QPushButton* choice(QDialog* page, const QString& token) {
    for (auto* button : page->findChildren<QPushButton*>("favoriteReactionOption")) {
        if (button->property("reactionToken").toString() == token) {
            return button;
        }
    }
    throw std::runtime_error("Native favorite choice missing");
}

void require_error_layout(QDialog* page) {
    auto* status = page->findChild<QLabel*>("favoriteReactionStatus");
    auto* save = page->findChild<QPushButton*>("favoriteReactionSave");
    auto* retry = page->findChild<QPushButton*>("favoriteReactionRetry");
    auto* last = choice(page, "sad");
    require(status && save && retry && status->isVisible(), "Favorite error controls missing");
    const auto top = status->mapTo(page, QPoint()).y();
    const auto bottom = top + status->height();
    require(top >= last->mapTo(page, QPoint()).y() + last->height(), "Favorite error overlaps choices");
    require(bottom <= save->mapTo(page, QPoint()).y(), "Favorite error overlaps footer");
    require(retry->height() == save->height() && retry->font() == save->font()
        && retry->styleSheet() == save->styleSheet(), "Favorite Retry differs from native footer style");
}

void capture(QWidget* page, const QDir& folder, const QString& name) {
    require(wait_for([&] {
        for (auto* animation : page->findChildren<QAbstractAnimation*>()) {
            if (animation->state() != QAbstractAnimation::Stopped) {
                return false;
            }
        }
        return page->isVisible() && !page->visibleRegion().isEmpty();
    }), "Favorite page animation did not settle");
    require(page->grab().save(folder.filePath(name + ".png")), "Favorite capture failed");
}
} // namespace

void verify_favorite_reaction(const FavoriteReactionSmokeActions& actions) {
    const QDir folder(actions.evidence);
    QFile input(folder.filePath("favorite-case"));
    require(input.open(QIODevice::ReadOnly), "Owned favorite case missing");
    const auto scenario = QString::fromUtf8(input.readAll());
    const auto mark = [&](const QString& name) {
        QFile file(folder.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Favorite marker failed");
    };
    const auto ready = [&] { return actions.controller->settings() && actions.controller->pending() == 0; };
    QPointer<QDialog> page(actions.open());
    require(page && page->objectName() == "favoriteReactionModal", "Actual favorite picker did not open");
    require(page->findChildren<QPushButton*>("favoriteReactionOption").size() == 5,
        "Current favorite catalogue changed");
    if (scenario == "get-failure") {
        auto* retry = page->findChild<QPushButton*>("favoriteReactionRetry");
        require(retry && wait_for([&] { return retry->isVisible() && retry->isEnabled(); }),
            "Failed load did not expose retry");
        require(!page->findChild<QPushButton*>("favoriteReactionSave")->isEnabled(), "Unsourced Save enabled");
        require_error_layout(page);
        capture(page, folder, "favorite-load-failure");
        retry->click();
    }
    if (scenario == "late") {
        require(wait_for([&] { return QFile::exists(folder.filePath("favorite-get-held")); }),
            "Actual initial GET was not held");
        mark("favorite-remote-ready");
        require(wait_for([&] {
            const auto* settings = actions.controller->settings();
            return settings && settings->revision == 1 && settings->emoji == "sad";
        }), "Newer favorite push did not overtake held GET");
        mark("favorite-get-release");
        require(wait_for(ready) && actions.controller->settings()->revision == 1
            && actions.cached() == "sad" && choice(page, "sad")->isChecked(), "Old GET replaced newer preference");
        capture(page, folder, "favorite-newer-push");
        actions.close_all();
        mark("favorite-ui-passed");
        return;
    }
    require(wait_for(ready), "Actual favorite preference did not load");
    if (scenario == "restored") {
        require(actions.controller->settings()->emoji == "sad" && choice(page, "sad")->isChecked()
            && actions.cached() == "sad", "Cold client failed to load durable choice");
        capture(page, folder, "favorite-cold-restored");
        actions.close_all();
        mark("favorite-ui-passed");
        return;
    }
    require(actions.controller->settings()->revision == 0 && !actions.controller->settings()->emoji,
        "First read invented a configured preference");
    capture(page, folder, "favorite-unconfigured");
    choice(page, "heart")->click();
    page->reject();
    page = actions.open();
    require(page && wait_for(ready) && actions.controller->settings()->revision == 0,
        "Cancelled draft reached service");
    require(choice(page, "+1")->isChecked(), "Cancelled draft leaked into reopening");
    choice(page, "fire")->click();
    capture(page, folder, "favorite-draft");
    auto* save = page->findChild<QPushButton*>("favoriteReactionSave");
    require(save && save->isEnabled(), "Loaded favorite Save missing");
    if (scenario == "preclosed" || scenario == "precovered") {
        QPointer<QDialog> cover;
        if (scenario == "preclosed") {
            page->reject();
        } else {
            cover = actions.cover();
        }
        save->click();
        qApp->processEvents();
        require(actions.controller->settings()->revision == 0 && actions.controller->pending() == 0,
            "Closed or covered picker dispatched Save");
        actions.close_all();
        mark("favorite-ui-passed");
        return;
    }
    if (scenario == "conflict") {
        mark("favorite-conflict-ready");
        require(wait_for([&] { return QFile::exists(folder.filePath("favorite-conflict-released")); }),
            "Owned competing update missing");
    }
    save->click();
    if (scenario == "closed" || scenario == "covered" || scenario == "stale") {
        require(wait_for([&] { return QFile::exists(folder.filePath("favorite-save-held")); }),
            "Actual Save was not held");
        QPointer<QDialog> cover;
        if (scenario == "closed") {
            actions.close_all();
        } else if (scenario == "covered") {
            cover = actions.cover();
        } else {
            actions.invalidate();
        }
        mark("favorite-save-release");
        require(wait_for([&] { return actions.controller->pending() == 0; }), "Held Save did not drain");
        if (scenario == "covered") {
            require(cover && actions.active() == cover, "Late ACK dismissed covering dialog");
        }
        if (scenario == "stale") {
            require(actions.cached() != "fire", "Retired account ACK polluted current cache");
        }
        actions.close_all();
        mark("favorite-ui-passed");
        return;
    }
    if (scenario == "save-failure" || scenario == "conflict") {
        auto* status = page->findChild<QLabel*>("favoriteReactionStatus");
        require(status && wait_for([&] { return actions.controller->pending() == 0 && !status->text().isEmpty(); }),
            "Failed Save silently closed picker");
        require(page->isVisible() && choice(page, "fire")->isChecked(), "Failed Save discarded draft");
        require_error_layout(page);
        capture(page, folder, "favorite-save-error");
        require(save->isEnabled(), "Failed Save cannot be retried");
        save->click();
    }
    require(wait_for([&] { return !page || !page->isVisible(); }) && wait_for(ready), "Save ACK did not close picker");
    require(actions.controller->settings()->emoji == "fire" && actions.cached() == "fire",
        "Confirmed Save did not update actual consumer cache");
    page = actions.open();
    require(choice(page, "fire")->isChecked(), "Saved choice did not survive reopening");
    capture(page, folder, "favorite-confirmed");
    mark("favorite-remote-ready");
    require(wait_for([&] { return actions.controller->settings()->emoji == "sad"; }), "Second-device update missing");
    require(choice(page, "sad")->isChecked() && actions.cached() == "sad", "Push did not update idle picker/cache");
    capture(page, folder, "favorite-second-device");
    actions.close_all();
    actions.react();
    require(wait_for([&] { return QFile::exists(folder.filePath("favorite-message-received")); }),
        "Double-click did not reach real message reaction service");
    mark("favorite-ui-passed");
}
} // namespace telegram_like::client::app_desktop
