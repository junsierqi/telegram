#include "app_desktop/tests/contact_stories_smoke.h"
#include "app_desktop/contacts/contact_stories.h"
#include "app_desktop/desktop_stories_viewer.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/tests/contact_selection_smoke.h"
#include "transport/control_plane_client.h"

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>

#include <iostream>
#include <stdexcept>
#include <thread>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
void wait(const std::function<bool()>& ready) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 8000) {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    require(ready(), "Actual Contacts Stories asynchronous workflow timed out");
}
QDialog* dialog(const QString& name) {
    for (auto* widget : QApplication::allWidgets()) {
        auto* result = dynamic_cast<QDialog*>(widget);
        if (result && result->isVisible() && result->objectName() == name) {
            return result;
        }
    }
    return nullptr;
}
void mouse(QWidget* target, QEvent::Type type, QPoint point, Qt::KeyboardModifiers modifiers = {}) {
    QMouseEvent event(type, QPointF(point), QPointF(target->mapToGlobal(point)), Qt::LeftButton,
                      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, modifiers);
    QApplication::sendEvent(target, &event);
}
void click(QListWidget* list, QPoint point, Qt::KeyboardModifiers modifiers = {}) {
    mouse(list->viewport(), QEvent::MouseButtonPress, point, modifiers);
    mouse(list->viewport(), QEvent::MouseButtonRelease, point, modifiers);
    QApplication::processEvents();
}
}  // namespace

void activate_story_playback(QWidget* viewer) {
    auto* window = viewer->window();
    window->raise();
    window->activateWindow();
    wait([&] {
        return window->isActiveWindow() && QApplication::applicationState() == Qt::ApplicationActive;
    });
    viewer->setFocus(Qt::OtherFocusReason);
}

void verify_contact_stories(const ContactSelectionSmokeActions& actions, QDialog* page, const QJsonObject& config) {
    const QPointer<QDialog> contacts(page);
    const QPointer<QListWidget> list(page->findChild<QListWidget*>("contactsModalList"));
    require(list, "Actual Contacts list missing");
    const auto bob = config["bob"].toString();
    const auto carol = config["carol"].toString();
    const auto initial = config["initial_story"].toString();
    const auto next_story = config["next_story"].toString();
    const auto alias_story_id = config["alias_story"].toString();
    const auto last_story = config["last_story"].toString();
    const auto before = actions.selected_conversation();
    const auto row = [&](const QString& id) -> QListWidgetItem* {
        if (list) {
            for (int index = 0; index < list->count(); ++index) {
                if (list->item(index)->data(Qt::UserRole).toString() == id) {
                    return list->item(index);
                }
            }
        }
        return nullptr;
    };
    const auto count = [&](const QString& id, int role = contact_story_count_role) {
        const auto* item = row(id);
        return item ? item->data(role).toInt() : -1;
    };
    const auto avatar = [&] {
        auto* item = row(bob);
        require(item, "Actual story owner contact missing");
        list->scrollToItem(item);
        QApplication::processEvents();
        return QPoint(37, list->visualItemRect(item).center().y());
    };
    const auto save = [&](const char* name) {
        require(contacts && contacts->grab().save(QDir(actions.evidence).filePath(QString::fromLatin1(name))),
                "Actual Contacts Story frame was not saved");
    };
    wait([&] { return count(bob) == 52; });
    require(count(bob, contact_story_unread_role) == 52 && count(carol) == 0,
            "Paged feed/unread count or hidden audience was rendered incorrectly");
    save("contacts-stories-unread.png");
    const auto point = avatar();
    mouse(list->viewport(), QEvent::MouseButtonPress, point);
    mouse(list->viewport(), QEvent::MouseButtonRelease, QPoint(130, point.y()));
    QApplication::processEvents();
    require(!dialog("projectStoryPhoto") && contacts->isVisible() && actions.selected_conversation() == before,
            "Canceled avatar gesture opened a story or chat");

    if (config["playback"].toBool()) {
        transport::ControlPlaneClient writer, observer;
        const auto host = config["host"].toString().toStdString();
        const auto port = static_cast<unsigned short>(config["port"].toInt());
        require(writer.connect(host, port) && writer.login("bob", "bob_pw", "story-playback-author").ok &&
                    observer.connect(host, port) && observer.login("alice", "alice_pw", "story-playback-observer").ok,
                "Owned playback observers could not sign in");
        click(list, avatar());
        wait([&] {
            auto* photo = dialog("projectStoryPhoto");
            auto* retry = photo ? photo->findChild<QPushButton*>("projectStoryRetry") : nullptr;
            return retry && retry->isVisible() && retry->isEnabled();
        });
        const QPointer<QDialog> photo(dialog("projectStoryPhoto"));
        const QPointer<NativeStoriesPhotoViewer> viewer(
            dynamic_cast<NativeStoriesPhotoViewer*>(photo->findChild<QWidget*>("projectStoryViewer")));
        require(viewer, "Actual native playback viewer missing");
        activate_story_playback(viewer);
        require(viewer && viewer->currentPhoto().id == initial && !viewer->imageReady(),
                "Failed media did not remain an unviewed loading/error item");
        require(photo->grab().save(QDir(actions.evidence).filePath("story-playback-media-error.png")),
                "Failed playback frame missing");
        photo->findChild<QPushButton*>("projectStoryRetry")->click();
        wait([&] { return viewer && viewer->imageReady(); });
        viewer->setPaused(true);
        wait([&] { return QFile::exists(QDir(actions.evidence).filePath("story-prefetch-second")); });
        const auto opening_views = writer.story_viewers(initial.toStdString(), false);
        const auto prefetched_views = writer.story_viewers(next_story.toStdString(), false);
        require(viewer->counterText().contains("1/52") && opening_views.ok && prefetched_views.ok &&
                    opening_views.total == 0 && prefetched_views.total == 0,
                "Complete source/prefetch invented an actual view");
        viewer->step(1);
        wait([&] { return viewer->currentPhoto().id == next_story && viewer->imageReady(); });
        viewer->setPaused(true);
        wait([&] {
            const auto first = observer.story_details(initial.toStdString());
            return first.ok && first.story.read && !first.story.viewed;
        });
        wait([&] { return count(bob, contact_story_unread_role) == 51; });
        viewer->step(-1);
        viewer->setPaused(true);
        wait([&] {
            const auto* status = photo->findChild<QLabel*>("projectStoryPhotoStatus");
            return status && !status->text().contains("Retrying") &&
                   !status->text().contains("read state");
        });
        viewer->step(1);
        viewer->setPaused(true);
        require(dialog("projectStoryPhoto") == photo && viewer->counterText().contains("2/52"),
                "Forward navigation recreated the popup or lost the source sequence");
        auto* like = photo->findChild<QPushButton*>("projectStoryLike");
        require(like && like->isEnabled() && !like->isChecked(), "Current second Story Like action missing");
        like->click();
        wait([&] {
            const auto second = observer.story_details(next_story.toStdString());
            return second.ok && second.story.liked && second.story.viewed && like->isEnabled();
        });
        const auto opening_details = observer.story_details(initial.toStdString());
        const auto skipped_views = writer.story_viewers(initial.toStdString(), false);
        require(opening_details.ok && !opening_details.story.liked && skipped_views.ok && skipped_views.total == 0,
                "Second-item action mutated the opening Story");
        wait([&] { return QFile::exists(QDir(actions.evidence).filePath("story-prefetch-third")); });
        auto* editor = dynamic_cast<NativeTaggedTextEdit*>(photo->findChild<QWidget*>("projectStoryReply"));
        auto* send = photo->findChild<QPushButton*>("projectStorySendReply");
        require(editor && send, "Actual playback reply controls missing");
        editor->setPlainText("Reply to the second Story");
        require(send->isEnabled(), "Current second Story reply was disabled");
        send->click();
        wait([&] { return QFile::exists(QDir(actions.evidence).filePath("story-reply-held")); });
        viewer->step(1);
        wait([&] { return viewer->currentPhoto().id == alias_story_id && viewer->imageReady(); });
        viewer->setPaused(true);
        wait([&] { return editor->toPlainText().isEmpty() && editor->isEnabled(); });
        require(editor->toPlainText().isEmpty() && editor->isEnabled(),
                "Decoded third-item video retained the previous draft or disabled reply controls");
        editor->setPlainText("Keep the third Story draft");
        QFile release(QDir(actions.evidence).filePath("story-release-reply"));
        require(release.open(QIODevice::WriteOnly), "Owned late reply release marker failed");
        release.close();
        wait([&] { return QFile::exists(QDir(actions.evidence).filePath("story-reply-released")); });
        QElapsedTimer settled;
        settled.start();
        while (settled.elapsed() < 200) {
            QApplication::processEvents(QEventLoop::AllEvents, 10);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        require(editor->toPlainText() == "Keep the third Story draft",
                "Late second-item reply erased the current third-item draft");
        viewer->step(-1);
        viewer->setPaused(true);
        wait([&] { return viewer->currentPhoto().id == next_story && editor->toPlainText().isEmpty(); });
        viewer->step(1);
        viewer->setPaused(true);
        require(editor->toPlainText() == "Keep the third Story draft",
                "Navigating away discarded a different Story's unsent draft");
        viewer->setCaptionPaused(false);
        viewer->setFocus(Qt::OtherFocusReason);
        viewer->setPaused(false);
        wait([&] {
            const auto third = observer.story_details(alias_story_id.toStdString());
            return third.ok && third.story.viewed && viewer->currentPhoto().id == alias_story_id &&
                   viewer->playback_position_ms() > 200;
        });
        viewer->setPaused(true);
        require(photo->grab().save(QDir(actions.evidence).filePath("story-playback-third-current.png")),
                "Actual current-story playback frame missing");
        require(writer.manage_story(alias_story_id.toStdString(), "delete").ok,
                "Independent current-story deletion failed");
        wait([&] {
            return viewer && viewer->currentPhoto().id == config["fourth_story"].toString() &&
                   viewer->counterText().contains("3/51");
        });
        viewer->setPaused(true);
        require(writer.block_user(config["alice"].toString().toStdString()).ok,
                "Independent Story permission revocation failed");
        wait([&] { return !dialog("projectStoryPhoto") && count(bob) == 0; });
        require(writer.unblock_user(config["alice"].toString().toStdString()).ok,
                "Independent Story permission restore failed");
        wait([&] { return count(bob) == 51 && count(bob, contact_story_unread_role) == 49; });
        save("story-playback-restored-contacts.png");
        contacts->reject();
        return;
    }

    const auto open = [&](const QString& expected, const QString& name) {
        click(list, avatar());
        wait([&] {
            const auto* photo = dialog("projectStoryPhoto");
            const auto* viewer = photo
                ? dynamic_cast<NativeStoriesPhotoViewer*>(photo->findChild<QWidget*>("projectStoryViewer"))
                : nullptr;
            return viewer && viewer->isVisible() && viewer->imageReady() && viewer->currentPhoto().id == expected;
        });
        auto* photo = dialog("projectStoryPhoto");
        auto* viewer = dynamic_cast<NativeStoriesPhotoViewer*>(photo->findChild<QWidget*>("projectStoryViewer"));
        std::cerr << "[contact-story-proof] viewer=" << bool(viewer)
                  << " visible=" << (viewer && viewer->isVisible())
                  << " ready=" << (viewer && viewer->imageReady())
                  << " actual=" << (viewer ? viewer->currentPhoto().id.toStdString() : "missing")
                  << " expected=" << expected.toStdString() << '\n';
        photo->grab().save(QDir(actions.evidence).filePath("contact-story-initial-state.png"));
        require(viewer && viewer->isVisible() && viewer->imageReady() && viewer->currentPhoto().id == expected,
                "Avatar did not load the actual first unread media into the existing native viewer");
        activate_story_playback(viewer);
        QElapsedTimer playback_wait;
        playback_wait.start();
        bool playback_diagnostic = false;
        wait([&] {
            if (!playback_diagnostic && playback_wait.elapsed() > 7000) {
                playback_diagnostic = true;
                std::cerr << "[contact-story-playback] id=" << viewer->currentPhoto().id.toStdString()
                          << " paused=" << viewer->paused() << " running=" << viewer->playbackRunning()
                          << " visible=" << viewer->isVisible() << " focused=" << viewer->hasFocus()
                          << " window_active=" << viewer->window()->isActiveWindow()
                          << " app_state=" << static_cast<int>(QApplication::applicationState())
                          << " position=" << viewer->playback_position_ms() << '\n';
                photo->grab().save(QDir(actions.evidence).filePath("contact-story-playback-timeout.png"));
            }
            return viewer->playback_position_ms() > 200;
        });
        viewer->setPaused(true);
        wait([&] {
            const auto visible = page->findChild<QListWidget*>("contactsModalList");
            return visible && count(bob, contact_story_unread_role) <=
                (expected == initial ? 51 : expected == next_story ? 51 : 49);
        });
        require(viewer->accessibleName().startsWith(name) && !viewer->accessibleName().startsWith("My Story"),
                "Foreign story viewer retained the own-account identity");
        const auto* send = photo->findChild<QPushButton*>("projectStorySendReply");
        require(send && send->isVisible() &&
                    photo->rect().contains(QRect(send->mapTo(photo, QPoint()), send->size())),
                "Embedded Story minimum width clipped the real reply action");
        const auto layout = viewer->storyLayout();
        require(viewer->rect().contains(layout.content) && viewer->rect().contains(layout.header) &&
                    viewer->rect().contains(layout.views) &&
                    std::abs(layout.content.center().x() - viewer->rect().center().x()) <= 1,
                "Embedded Story canvas escaped or shifted outside the actual viewport");
        require(actions.selected_conversation() == before, "Story avatar navigated to a chat");
        require(photo->grab().save(QDir(actions.evidence).filePath("contact-story-viewer-" + expected + ".png")),
                "Actual loaded native Story viewer frame missing");
        photo->reject();
        wait([] { return dialog("projectStoryPhoto") == nullptr; });
    };
    open(initial, "Bob");
    wait([&] { return count(bob, contact_story_unread_role) == 51; });
    save("contacts-stories-viewed.png");

    transport::ControlPlaneClient writer, owner;
    const auto host = config["host"].toString().toStdString();
    const auto port = static_cast<unsigned short>(config["port"].toInt());
    require(writer.connect(host, port) && writer.login("bob", "bob_pw", "contact-stories-publisher").ok &&
                owner.connect(host, port) && owner.login("alice", "alice_pw", "contact-stories-owner-observer").ok,
            "Owned independent publisher/observer could not sign in");
    QFile file(config["png_file"].toString());
    require(file.open(QIODevice::ReadOnly), "Owned native Story image fixture missing");
    backend::StoryOptions options;
    options.caption = "Independent device Story";
    options.on_profile = false;
    const auto published = writer.publish_story(options, file.readAll().toStdString());
    require(published.ok, "Actual independent Story publication failed");
    wait([&] { return count(bob) == 53 && count(bob, contact_story_unread_role) == 52; });
    open(next_story, "Bob");
    wait([&] { return count(bob, contact_story_unread_role) == 51; });
    require(writer.manage_story(published.story.id, "delete").ok, "Independent Story deletion failed");
    wait([&] { return count(bob) == 52 && count(bob, contact_story_unread_role) == 50; });
    require(owner.edit_contact(bob.toStdString(), "Story Bob alias").ok, "Actual private alias edit failed");
    wait([&] {
        const auto* item = row(bob);
        return item && item->data(Qt::UserRole + 1).toString() == "Story Bob alias" && count(bob) == 52;
    });
    require(count(bob, contact_story_unread_role) == 50, "Directory recreation lost existing Story read state");
    save("contacts-stories-alias-rebound.png");
    open(alias_story_id, "Story Bob alias");
    wait([&] { return count(bob, contact_story_unread_role) == 49; });
    require(writer.block_user(config["alice"].toString().toStdString()).ok,
            "Independent author could not revoke Story visibility");
    wait([&] { return count(bob) == 0; });
    require(count(carol) == 0, "Permission update exposed a private unrelated author");
    save("contacts-stories-revoked.png");
    require(writer.unblock_user(config["alice"].toString().toStdString()).ok,
            "Independent author could not restore Story visibility");
    wait([&] { return count(bob) == 52 && count(bob, contact_story_unread_role) == 49; });
    const auto boundary = owner.mark_story_read(last_story.toStdString(), false);
    require(boundary.ok && boundary.story.read && !boundary.story.viewed,
            "Secondary-device cursor-only acknowledgement invented an actual view");
    wait([&] { return count(bob, contact_story_unread_role) == 0; });
    save("contacts-stories-all-read.png");
    open(initial, "Story Bob alias");
    require(count(bob, contact_story_unread_role) == 0,
            "All-read avatar did not retain the oldest fallback and stable read boundary");
    click(list, avatar(), Qt::ControlModifier);
    wait([&] { return list->property("contactsSelecting").toBool(); });
    require(!dialog("projectStoryPhoto") && list->property("contactsSelectedCount").toInt() == 1,
            "Story avatar stole the contact-selection gesture");
    save("contacts-stories-selection-priority.png");
    click(list, avatar());
    wait([&] { return !list->property("contactsSelecting").toBool(); });
    require(!dialog("projectStoryPhoto") && contacts->isVisible(), "Selection-mode avatar opened a Story/chat");
    const auto text_point = QPoint(135, list->visualItemRect(row(bob)).center().y());
    click(list, text_point);
    wait([&] { return !contacts || !contacts->isVisible(); });
    require(!dialog("projectStoryPhoto") && actions.selected_conversation() == "conv_alice_bob",
            "Active-story contact text did not use the existing chat navigation");
}
}  // namespace telegram_like::client::app_desktop
