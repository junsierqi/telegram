#include "app_desktop/tests/contact_stories_smoke.h"
#include "app_desktop/contacts/contact_stories.h"
#include "app_desktop/desktop_stories_viewer.h"
#include "app_desktop/tests/contact_selection_smoke.h"
#include "transport/control_plane_client.h"

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonObject>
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
