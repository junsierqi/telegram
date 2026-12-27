#include "app_desktop/tests/story_album_sharing_smoke.h"

#include "app_desktop/desktop_widgets.h"
#include "app_desktop/bubble_list_view.h"
#include "app_desktop/desktop_profile_header.h"
#include "app_desktop/desktop_stories_viewer.h"
#include "app_desktop/desktop_local_passcode.h"
#include "app_desktop/profile/profile_stories_controller.h"
#include "app_desktop/profile/profile_story_albums_controller.h"
#include "app_desktop/sharing/story_album_sharing_controller.h"
#include "app_desktop/tests/profile_stories_smoke.h"
#include "app_desktop/tests/contact_stories_smoke.h"
#include "chat/chat_store.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QTextCursor>
#include <QTextDocument>
#include <QTimer>
#include <QVariantAnimation>

#include <algorithm>
#include <functional>
#include <iostream>
#include <optional>
#include <set>
#include <sstream>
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

void tap(QWidget* widget, std::optional<QPoint> position = std::nullopt) {
    require(widget && widget->isVisible() && widget->isEnabled(), "Sharing click target is unavailable");
    const auto point = QPointF(position.value_or(widget->rect().center()));
    QMouseEvent press(QEvent::MouseButtonPress, point, widget->mapToGlobal(point),
        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, point, widget->mapToGlobal(point),
        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(widget, &press);
    QApplication::sendEvent(widget, &release);
    settle();
}

QMenu* popup(const QString& name) {
    for (auto* widget : QApplication::topLevelWidgets()) {
        if (auto* menu = qobject_cast<QMenu*>(widget); menu && menu->isVisible() && menu->objectName() == name) {
            return menu;
        }
    }
    return nullptr;
}

void choose(QMenu* menu, const QString& label) {
    require(menu, "Sharing popup missing");
    for (auto* action : menu->actions()) {
        if (action->text() == label) {
            require(action->isEnabled(), "Sharing popup action disabled");
            menu->close();
            action->trigger();
            settle();
            return;
        }
    }
    throw std::runtime_error("Sharing popup action missing: " + label.toStdString());
}

void choose_context(QWidget* target, QPoint point, const QString& label, const QString& image) {
    bool chosen = false;
    bool captured = false;
    QTimer inspect;
    inspect.setInterval(5);
    QObject::connect(&inspect, &QTimer::timeout, &inspect, [&] {
        for (auto* widget : QApplication::topLevelWidgets()) {
            auto* menu = dynamic_cast<QMenu*>(widget);
            if (!menu || !menu->isVisible()) {
                continue;
            }
            for (auto* action : menu->actions()) {
                if (action->text() == label && action->isEnabled()) {
                    inspect.stop();
                    chosen = true;
                    captured = menu->grab().save(image);
                    menu->close();
                    action->trigger();
                    return;
                }
            }
        }
    });
    QTimer::singleShot(1500, &inspect, [] {
        for (auto* widget : QApplication::topLevelWidgets()) {
            if (auto* menu = dynamic_cast<QMenu*>(widget); menu && menu->isVisible()) {
                menu->close();
            }
        }
    });
    inspect.start();
    QContextMenuEvent context(QContextMenuEvent::Mouse, point, target->mapToGlobal(point));
    QApplication::sendEvent(target, &context);
    inspect.stop();
    require(chosen && captured, "Actual message context menu action or original frame missing");
}

std::vector<chat::PendingTextSend> album_intents(const chat::ChatStore& store) {
    std::vector<chat::PendingTextSend> result;
    for (const auto& peer : store.conversations()) {
        for (const auto& message : peer.messages) {
            const auto intent = store.pending_text_send(peer.conversation_id, message.message_id);
            if (intent && intent->text.starts_with("telegram-like://user/")) {
                result.push_back(*intent);
            }
        }
    }
    return result;
}

chat::ChatStore protected_snapshot(const QDir& folder,
    const QString& phase, const std::string& actor, const std::string& scope, const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Actual sharing protected cache missing");
    const auto bytes = file.readAll();
    file.close();
    auto key = restore_local_cache_key(QSettings().value("security/localCacheKeyRecord").toByteArray());
    require(key.size() == 32, "Actual sharing device cache key missing");
    auto plaintext = open_local_cache(bytes, key);
    clear_local_passcode_key(key);
    require(plaintext.has_value() && !bytes.contains("telegram-like://user/"),
        "Sharing cache did not use the existing protected snapshot path");
    chat::ChatStore snapshot;
    snapshot.set_account_scope(scope);
    snapshot.set_current_user(actor);
    std::istringstream stream(plaintext->toStdString());
    clear_local_passcode_key(*plaintext);
    require(snapshot.load_from_stream(stream), "Actual sharing protected cache could not be decoded");
    QFile evidence(folder.filePath("sharing-cache-" + phase + ".protected"));
    require(evidence.open(QIODevice::WriteOnly) && evidence.write(bytes) == bytes.size(),
        "Sharing protected snapshot evidence could not be retained");
    return snapshot;
}

void verify_recovery(const ProfileStoriesSmokeActions& actions, const QDir& folder, const QString& cache_path) {
    QFile first(folder.filePath("sharing-recovery-first.json"));
    require(first.open(QIODevice::ReadOnly), "Original uncertain sharing observation missing");
    const auto original = QJsonDocument::fromJson(first.readAll()).object();
    require(original.value("client_pid").toDouble() != static_cast<double>(QCoreApplication::applicationPid()),
        "Sharing recovery did not restart the native process");
    require(wait([&] { return album_intents(actions.store()).size() == 1; }),
        "Native restart lost the original sharing intent");
    const auto intent = album_intents(actions.store()).front();
    require(QString::fromStdString(intent.request_id) == original.value("request_id").toString()
        && QString::fromStdString(intent.local_message_id) == original.value("local_message_id").toString()
        && QString::fromStdString(intent.conversation_id) == original.value("conversation_id").toString()
        && !intent.options.clear_draft, "Native restart changed original sharing operation or draft policy");
    require(actions.open_message_menu != nullptr, "Actual sharing Retry menu callback missing");
    QPointer<QMenu> menu(actions.open_message_menu(intent.conversation_id, intent.local_message_id));
    auto* retry = menu ? menu->findChild<QAction*>("retryTextSendAction") : nullptr;
    require(retry && retry->isEnabled() && retry->text() == "Retry", "Actual sharing Retry action missing");
    require(menu->grab().save(folder.filePath("sharing-recovery-retry.png")), "Actual sharing Retry frame missing");
    retry->trigger();
    retry->trigger();
    menu->close();
    require(wait([&] { return album_intents(actions.store()).empty(); }), "Sharing Retry did not settle original intent");
    int count = 0;
    QString message_id;
    for (const auto& peer : actions.store().conversations()) {
        if (peer.conversation_id != intent.conversation_id) {
            continue;
        }
        for (const auto& message : peer.messages) {
            if (!message.deleted && message.text == intent.text) {
                ++count;
                message_id = QString::fromStdString(message.message_id);
            }
        }
    }
    require(count == 1 && !message_id.startsWith("local_"), "Sharing Retry left duplicate or local-only messages");
    const auto disk = protected_snapshot(folder, "after-recovery", actions.store().current_user_id(),
        actions.store().account_scope(), cache_path);
    require(album_intents(disk).empty(), "Sharing Retry settlement did not reach protected cache");
    QFile evidence(folder.filePath("sharing-recovery-restore.json"));
    require(evidence.open(QIODevice::WriteOnly), "Native sharing recovery witness missing");
    evidence.write(QJsonDocument(QJsonObject{{"client_pid", static_cast<double>(QCoreApplication::applicationPid())},
        {"request_id", QString::fromStdString(intent.request_id)}, {"message_id", message_id},
        {"actual_retry", true}, {"double_retry_clicked", true}, {"one_local_message", true}}).toJson());
    menu->deleteLater();
}

void verify_receiver(const ProfileStoriesSmokeActions& actions, const QJsonObject& settings, const QString& mode) {
    const QDir folder(actions.evidence);
    const auto url = settings.value("url").toString();
    actions.host->resize(800, 720);
    settle(100);
    auto* messages = dynamic_cast<BubbleListView*>(actions.messages);
    require(messages, "Actual message timeline missing");
    QModelIndex row;
    require(wait([&] {
        for (int index = 0; index < messages->model()->rowCount(); ++index) {
            const auto candidate = messages->model()->index(index, 0);
            if (candidate.data(BubbleMessageModel::TextRole).toString().contains(url)) {
                row = candidate;
                return true;
            }
        }
        return false;
    }), "Actual received album message missing");
    messages->scrollTo(row, QAbstractItemView::PositionAtCenter);
    settle(100);
    auto* delegate = dynamic_cast<BubbleDelegate*>(messages->itemDelegate());
    require(delegate, "Actual message delegate missing");
    QStyleOptionViewItem option;
    option.initFrom(messages);
    option.rect = messages->visualRect(row);
    const auto body = delegate->text_body_rect(option, row);
    require(!body.isEmpty() && messages->viewport()->rect().intersects(body), "Album message body outside viewport");
    const auto capture = [&](QWidget* widget, const QString& label) {
        settle(150);
        require(widget && widget->isVisible() && widget->grab().save(folder.filePath("sharing-" + label + ".png")),
            "Actual receiver frame missing");
    };
    const auto mouse = [&](QEvent::Type type, QPoint point, Qt::MouseButtons buttons) {
        QMouseEvent event(type, QPointF(point), QPointF(messages->viewport()->mapToGlobal(point)),
            type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, buttons, Qt::NoModifier);
        QApplication::sendEvent(messages->viewport(), &event);
    };
    if (mode == "receiver-spoiler") {
        const auto point = body.topLeft() + QPoint(4, 8);
        require(messages->story_album_link_at(point).isEmpty(), "Hidden spoiler exposed album link activation");
        mouse(QEvent::MouseButtonPress, point, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, point, Qt::NoButton);
        settle(100);
        require(!actions.active(), "First spoiler click navigated instead of revealing");
        capture(actions.host, "spoiler-revealed");
    }
    QPoint target(-1, -1);
    for (int y = body.top(); y < body.bottom() && target.x() < 0; y += 3) {
        for (int x = body.left(); x < body.right(); x += 4) {
            if (messages->story_album_link_at(QPoint(x, y)) == url) {
                target = QPoint(x, y);
                break;
            }
        }
    }
    require(target.x() >= 0, "Actual wrapped album URI has no exact hit target");
    capture(actions.host, "received-message");
    const auto outside = QPoint(body.right() - 2, body.bottom() + 5);
    require(messages->story_album_link_at(outside).isEmpty(), "Unrelated message area activates the album URI");
    mouse(QEvent::MouseButtonPress, outside, Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease, outside, Qt::NoButton);
    settle(80);
    require(!actions.active(), "Unrelated message area opened an album");
    if (mode == "receiver-drag") {
        mouse(QEvent::MouseButtonPress, target, Qt::LeftButton);
        mouse(QEvent::MouseMove, target + QPoint(30, 0), Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, target + QPoint(30, 0), Qt::NoButton);
        settle(80);
        require(!actions.active(), "Dragging an album URL activated navigation");
    }
    if (mode == "receiver-context") {
        choose_context(messages->viewport(), target, "Open Story Album",
            folder.filePath("sharing-receiver-context.png"));
    } else {
        mouse(QEvent::MouseButtonPress, target, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, target, Qt::NoButton);
    }
    if (mode == "receiver-covered") {
        require(wait([&] { return QFile::exists(folder.filePath("sharing-receiver-held")); }),
            "Actual receiver resolve response was not held");
        QPointer<QDialog> cover(actions.cover());
        require(cover && actions.active() == cover, "Actual receiver cover did not open");
        QFile release(folder.filePath("sharing-receiver-release"));
        require(release.open(QIODevice::WriteOnly) && release.write("ready") == 5, "Receiver release signal failed");
        release.close();
        require(wait([&] { return QFile::exists(folder.filePath("sharing-receiver-released")); }),
            "Actual retired receiver response did not release");
        settle(200);
        require(actions.active() == cover, "Covered resolve opened a late receiver page");
        cover->reject();
        require(wait([&] { return !actions.active(); }), "Receiver cover did not close");
        mouse(QEvent::MouseButtonPress, target, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, target, Qt::NoButton);
    }
    QPointer<QDialog> page;
    require(wait([&] {
        page = actions.active();
        return page && page->objectName() == "projectStoryAlbumReceiver";
    }), "Actual message URI did not open the receiver album page");
    auto* controller = dynamic_cast<ProfileStoriesController*>(page->findChild<QObject*>("projectProfileStoriesController"));
    auto* albums = dynamic_cast<ProfileStoryAlbumsController*>(page->findChild<QObject*>("projectStoryAlbumsController"));
    auto* grid = dynamic_cast<NativeStoriesPhotoGrid*>(page->findChild<QWidget*>("profileModalStoriesGrid"));
    require(controller && albums && grid && wait([&] { return albums->snapshot().ok && grid->photoCount() == 2; }),
        "Actual foreign owner album grid did not load");
    require(albums->snapshot().owner_user_id == "u_alice" && !albums->snapshot().can_edit
        && !albums->snapshot().can_reorder && albums->snapshot().can_share,
        "Foreign album acquired management rights or lost independent Share");
    require(QString::fromStdString(controller->selected_album()) == settings.value("album_id").toString(),
        "Receiver opened a different album");
    const auto stories = controller->stories_snapshot();
    const auto expected = settings.value("story_ids").toArray();
    require(stories.size() == 2 && expected.size() == 2, "Receiver Story source size differs");
    for (int index = 0; index < 2; ++index) {
        require(QString::fromStdString(stories[index].id) == expected[index].toString(), "Receiver changed album member order");
    }
    require(grid->isVisible() && !controller->management_pending(), "Foreign receiver grid is not ready");
    require(wait([&] { return grid->videoDurationText(1) == "00:01"; }),
        "Actual foreign album MP4 thumbnail did not decode");
    capture(page, "receiver-grid");
    if (mode == "receiver-revoked") {
        QFile ready(folder.filePath("sharing-receiver-ready"));
        require(ready.open(QIODevice::WriteOnly) && ready.write("ready") == 5, "Receiver revocation readiness failed");
        ready.close();
        require(wait([&] { return QFile::exists(folder.filePath("sharing-receiver-revoked")); }),
            "Actual owner album deletion missing");
        albums->refresh();
        require(wait([&] { return grid->photoCount() == 0 && controller->stories_snapshot().empty(); }),
            "Revoked linked album retained usable cached tiles or playback source");
        require(QString::fromStdString(controller->selected_album()) == settings.value("album_id").toString(),
            "Revoked linked album silently opened a different collection");
        require(wait([&] {
            for (auto* label : page->findChildren<QLabel*>()) {
                if (label->isVisible() && label->text() == "Stories could not be loaded.") {
                    return true;
                }
            }
            return false;
        }), "Revoked linked album did not show a real loading error");
        capture(page, "receiver-revoked");
    }
    if (mode == "receiver-playback") {
        tap(grid, grid->photoRect(0).center());
        QPointer<QDialog> playback;
        QPointer<NativeStoriesPhotoViewer> viewer;
        require(wait([&] {
            playback = actions.active();
            viewer = playback ? dynamic_cast<NativeStoriesPhotoViewer*>(
                playback->findChild<QWidget*>("projectStoryViewer")) : nullptr;
            return viewer && viewer->currentPhoto().id == expected[0].toString()
                && viewer->currentPhoto().load == NativeStoryLoadState::Ready && viewer->imageReady();
        }), "Actual linked album PNG did not open through its grid tile");
        viewer->setPaused(true);
        require(wait([&] {
            if (!viewer) {
                return false;
            }
            const auto radial = viewer->radialState();
            return !radial.active || radial.opacity <= .01;
        }),
            "Actual linked album PNG loading indicator did not settle");
        capture(playback, "receiver-photo");
        viewer->step(1);
        require(wait([&] {
            return viewer && viewer->currentPhoto().id == expected[1].toString()
                && viewer->currentPhoto().video && viewer->currentPhoto().video->cached;
        }), "Actual linked album navigation lost supplied order or MP4 media");
        viewer->setPaused(true);
        activate_story_playback(viewer);
        auto* play = viewer->findChild<QAbstractButton*>("storyVideoPlayPause");
        tap(play);
        require(wait([&] { return viewer && viewer->imageReady() && viewer->playback_position_ms() > 0; }),
            "Actual linked album MP4 did not decode and play a frame");
        viewer->setPaused(true);
        capture(playback, "receiver-video");
        playback->reject();
        require(wait([&] { return actions.active() == page; }), "Linked album playback did not return to its grid");
    }
    page->reject();
    require(wait([&] { return !actions.active(); }), "Receiver page did not return to its source chat");
    if (mode == "receiver-drag") {
        mouse(QEvent::MouseButtonDblClick, target, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, target, Qt::NoButton);
        settle(100);
        require(!actions.active(), "Double-click release activated an album link");
        choose_context(messages->viewport(), target, "Select", folder.filePath("sharing-receiver-select-menu.png"));
        require(messages->selectedMessageIds().size() == 1, "Actual message Select action did not enter selection");
        mouse(QEvent::MouseButtonPress, target, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, target, Qt::NoButton);
        settle(100);
        require(!actions.active() && messages->selectedMessageIds().empty(),
            "Selected-message click activated an album instead of changing selection");
        capture(actions.host, "receiver-selection-cleared");
    }
    if (mode == "receiver-revoked") {
        mouse(QEvent::MouseButtonPress, target, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, target, Qt::NoButton);
        require(wait([&] {
            for (auto* toast : actions.host->findChildren<QLabel*>("nativeToast")) {
                if (toast->isVisible() && !toast->text().isEmpty()) {
                    return true;
                }
            }
            return false;
        }), "Old album URL did not fail visibly after deletion");
        require(!actions.active(), "Old album URL reopened deleted cached content");
        capture(actions.host, "receiver-old-link-error");
    }
    std::cout << "[ok] actual message album receiver " << mode.toStdString() << '\n';
}

} // namespace

void verify_story_album_sharing(const ProfileStoriesSmokeActions& actions) {
    const QDir folder(actions.evidence);
    QFile input(folder.filePath("profile-stories-input.json"));
    require(input.open(QIODevice::ReadOnly), "Sharing owned input missing");
    const auto settings = QJsonDocument::fromJson(input.readAll()).object();
    const auto mode = settings.value("case").toString().mid(6);
    require(actions.open_source_chat && actions.store && actions.cache_path && actions.composer_text,
        "Actual sharing source/cache observation callbacks missing");
    require(wait([&] { return actions.store().current_user_id() == (mode.startsWith("receiver") ? "u_bob" : "u_alice"); }),
        "Actual sharing authenticated account missing");
    actions.open_source_chat();
    require(wait([&] { return actions.store().selected_conversation_id() == "conv_alice_bob"; }),
        "Actual source chat did not open through its ordinary conversation row");
    if (!mode.startsWith("receiver")) {
        require(wait([&] { return actions.composer_text() == settings.value("active_draft").toString(); }),
            "Actual independent source composer draft did not load");
    }
    const auto cache_path = actions.cache_path();
    const bool cache_enabled = settings.value("cache_enabled").toBool(true);
    require(cache_enabled ? !cache_path.isEmpty() : cache_path.isEmpty(),
        "Actual workflow cache policy differs from the explicitly requested fixture");
    QFile client_state(folder.filePath("sharing-client-state.json"));
    require(client_state.open(QIODevice::WriteOnly), "Actual sharing client state witness missing");
    client_state.write(QJsonDocument(QJsonObject{{"actor", QString::fromStdString(actions.store().current_user_id())},
        {"scope", QString::fromStdString(actions.store().account_scope())}, {"cache_path", cache_path},
        {"cache_enabled", cache_enabled}, {"selected_conversation", QString::fromStdString(actions.store().selected_conversation_id())}}).toJson());
    client_state.close();
    if (mode == "recovery" && settings.value("phase").toString() == "restore") {
        verify_recovery(actions, folder, cache_path);
        return;
    }
    if (mode.startsWith("receiver")) {
        verify_receiver(actions, settings, mode);
        return;
    }
    const auto contact = settings.value("contact_user_id").toString();
    const auto url = settings.value("url").toString();
    const auto signal = [&](const QString& name) {
        QFile file(folder.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Sharing signal failed");
    };
    const auto exists = [&](const QString& name) { return QFile::exists(folder.filePath(name)); };
    const auto capture = [&](QWidget* widget, const QString& label) {
        settle(180);
        require(widget && widget->isVisible() && widget->grab().save(folder.filePath("sharing-" + label + ".png")),
            "Actual sharing frame missing");
    };
    QPointer<QDialog> page(actions.open_profile());
    require(page, "Sharing source profile missing");
    auto* albums = dynamic_cast<ProfileStoryAlbumsController*>(page->findChild<QObject*>("projectStoryAlbumsController"));
    auto* tabs = dynamic_cast<NativeStoryAlbumTabs*>(page->findChild<QWidget*>("profileStoryAlbums"));
    auto* scroll = page->findChild<QScrollArea*>("profileModalScroll");
    require(albums && tabs && scroll && wait([&] { return !albums->pending() && albums->snapshot().ok; }),
        "Real source albums did not load");
    require(albums->snapshot().can_share && !albums->snapshot().albums.empty(), "Real source album cannot share");
    scroll->ensureWidgetVisible(tabs);
    capture(page, "source");
    const auto album = QString::fromStdString(albums->snapshot().albums.front().id);
    const auto point = tabs->tabRect(album).center();
    QContextMenuEvent context(QContextMenuEvent::Mouse, point, tabs->mapToGlobal(point));
    QApplication::sendEvent(tabs, &context);
    require(wait([&] { return popup("projectStoryAlbumMenu"); }), "Real source album menu missing");
    capture(popup("projectStoryAlbumMenu"), "menu");
    choose(popup("projectStoryAlbumMenu"), "Share");
    QPointer<QDialog> share;
    require(wait([&] {
        share = actions.active();
        return share && share->objectName() == "storyAlbumShareModal";
    }), "Actual album Share did not open");
    auto* controller = dynamic_cast<StoryAlbumSharingController*>(share->findChild<QObject*>("projectStoryAlbumSharingController"));
    auto* selected = share->findChild<QListWidget*>("storyAlbumShareSelection");
    auto* search = share->findChild<QLineEdit*>("storyAlbumShareSearch");
    auto* comment = share->findChild<NativeTaggedTextEdit*>("storyAlbumShareComment");
    auto* send = share->findChild<QPushButton*>("storyAlbumShareSend");
    auto* cancel = share->findChild<QPushButton*>("storyAlbumShareCancel");
    auto* error = share->findChild<QLabel*>("storyAlbumShareError");
    require(controller && selected && search && comment && send && cancel && error,
        "Actual sharing controls missing");
    require(error->textFormat() == Qt::PlainText, "Sharing errors did not retain literal display names and messages");
    if (mode == "load-failure") {
        require(wait([&] { return !controller->busy() && error->isVisible() && send->isEnabled()
            && send->text() == "Retry" && controller->url().empty(); }), "Initial album Share failure lost Retry");
        capture(share, "load-error");
        tap(send);
    }
    require(wait([&] { return !controller->busy() && !controller->url().empty() && send->isEnabled(); }),
        "Actual sharing recipients did not load");
    require(share->width() == 364 && controller->url() == url.toStdString(), "Sharing source size/link differs");
    capture(share, "initial");
    if (mode == "copy") {
        QApplication::clipboard()->setText("owned prior clipboard");
        tap(send);
        require(wait([&] { return QApplication::clipboard()->text() == url; }), "Real album Copy did not copy canonical URI");
        require(share && share->isVisible() && selected->selectedItems().empty(), "Copy closed Share or selected a recipient");
        capture(share, "copied");
        require(wait([&] {
            for (auto* toast : actions.host->findChildren<QLabel*>("nativeToast")) {
                if (toast->isVisible() && toast->text() == "Link copied") {
                    return true;
                }
            }
            return false;
        }), "Actual Copy toast missing");
        capture(actions.host, "copied-window");
        tap(cancel);
        return;
    }
    const auto select = [&](const QString& key) {
        auto* button = share->findChild<QAbstractButton*>("storyAlbumShareRecipient_" + key);
        require(button && button->isVisible() && !button->isChecked(), "Real sharing recipient missing or duplicated");
        tap(button);
        require(button->isChecked(), "Real sharing recipient was not selected");
    };
    select("c:conv_alice_bob");
    search->setText("sharetarget");
    require(wait([&] {
        auto* button = share->findChild<QAbstractButton*>("storyAlbumShareRecipient_u:" + contact);
        auto* previous = share->findChild<QAbstractButton*>("storyAlbumShareRecipient_c:conv_alice_bob");
        auto* saved = share->findChild<QAbstractButton*>("storyAlbumShareRecipient_u:u_alice");
        return button && button->isVisible() && (!previous || !previous->isVisible())
            && (!saved || !saved->isVisible());
    }), "Real contact-only search did not settle to the owned user");
    capture(share, "search");
    select("u:" + contact);
    require(selected->selectedItems().size() == 2, "Search lost previous selection");
    search->clear();
    require(wait([&] {
        auto* button = share->findChild<QAbstractButton*>("storyAlbumShareRecipient_u:u_alice");
        return button && button->isVisible();
    }), "Real Saved Messages candidate missing");
    select("u:u_alice");
    if (mode == "reminder") {
        tap(share->findChild<QAbstractButton*>("storyAlbumShareRecipient_c:conv_alice_bob"));
        tap(share->findChild<QAbstractButton*>("storyAlbumShareRecipient_u:" + contact));
        require(selected->selectedItems().size() == 1, "Actual reminder has a non-Saved recipient");
    } else if (mode == "recovery") {
        tap(share->findChild<QAbstractButton*>("storyAlbumShareRecipient_u:u_alice"));
        tap(share->findChild<QAbstractButton*>("storyAlbumShareRecipient_u:" + contact));
        require(selected->selectedItems().size() == 1, "Actual recovery did not retain exactly the Bob target");
    }
    comment->window()->activateWindow();
    comment->setFocus(Qt::MouseFocusReason);
    comment->setPlainText(QString::fromUtf8("\xF0\x9F\x9A\x80") + " Bold\nQuote");
    if (mode == "rich") {
        auto cursor = comment->document()->find("Bold");
        require(!cursor.isNull() && cursor.selectedText() == "Bold", "Actual rich comment word selection missing");
        comment->setTextCursor(cursor);
        comment->applyFormatting(NativeFormattingAction::Bold);
        cursor = comment->document()->find("Quote");
        require(!cursor.isNull() && cursor.selectedText() == "Quote", "Actual rich comment quote selection missing");
        comment->setTextCursor(cursor);
        comment->applyFormatting(NativeFormattingAction::Blockquote);
        require(comment->appliedRichState().hasFormatting() && !comment->appliedRichState().blocks.empty(),
            "Actual sharing rich editor lost bold or quote formatting");
    }
    const auto submitted_comment = comment->appliedRichState();
    QJsonArray spans;
    for (const auto& span : submitted_comment.spans) {
        spans.push_back(QJsonObject{{"offset", span.offset}, {"length", span.length}, {"tags", span.tags}});
    }
    QJsonArray blocks;
    for (const auto& block : submitted_comment.blocks) {
        blocks.push_back(QJsonObject{{"position", block.position}, {"length", block.length},
            {"tag", block.tag}, {"quote_id", block.quoteId}});
    }
    QFile comment_state(folder.filePath("sharing-comment-state.json"));
    require(comment_state.open(QIODevice::WriteOnly), "Actual logical rich comment witness missing");
    comment_state.write(QJsonDocument(QJsonObject{{"text", submitted_comment.text}, {"spans", spans},
        {"blocks", blocks}}).toJson());
    comment_state.close();
    auto* placeholder = comment->findChild<QVariantAnimation*>("shareCommentHiddenAnimation");
    require(placeholder && wait([&] {
        return placeholder->state() == QAbstractAnimation::Stopped
            && placeholder->currentValue().toDouble() >= 1.;
    }), "Actual comment placeholder did not finish hiding");
    capture(share, "selected");
    signal("sharing-ready");
    if (mode == "cancel") {
        tap(cancel);
        return;
    }
    if (mode == "parent-close") {
        page->reject();
        require(wait([&] { return !share || !share->isVisible(); }), "Share survived its source page close");
        return;
    }
    if (mode == "sender-block" || mode == "link-changed") {
        require(wait([&] { return exists("sharing-policy-changed"); }), "Owned sharing policy change missing");
        tap(send);
        require(wait([&] { return !controller->busy() && error->isVisible() && !error->text().isEmpty(); }),
            "Changed sharing policy did not keep a visible failure");
        require(comment->appliedRichState() == submitted_comment && selected->selectedItems().size() == 3,
            "Policy failure lost original comment or selection");
        capture(share, "policy-error");
        tap(cancel);
        return;
    }
    if (mode == "schedule" || mode == "reminder") {
        QContextMenuEvent event(QContextMenuEvent::Mouse, send->rect().center(), send->mapToGlobal(send->rect().center()));
        QApplication::sendEvent(send, &event);
        require(wait([&] { return popup("storyAlbumShareMenu"); }), "Actual scheduling menu missing");
        capture(popup("storyAlbumShareMenu"), "options");
        choose(popup("storyAlbumShareMenu"), mode == "reminder" ? "Set a reminder" : "Schedule message");
        QPointer<QDialog> picker;
        require(wait([&] {
            picker = actions.active();
            return picker && picker->objectName() == "storyAlbumShareScheduleModal";
        }), "Actual Share date/time child did not open");
        capture(picker, "schedule");
        QAbstractButton* commit = nullptr;
        for (auto* button : picker->findChildren<QAbstractButton*>()) {
            if (button->text() == (mode == "reminder" ? "Remind" : "Schedule")) {
                commit = button;
                break;
            }
        }
        tap(commit);
    } else if (mode == "prepare-close" || mode == "prepare-covered" || mode == "prepare-switch") {
        tap(send);
        require(wait([&] { return exists("sharing-preflight-held"); }), "Actual preparation response was not held");
        if (mode == "prepare-close") {
            tap(cancel);
        } else if (mode == "prepare-switch") {
            actions.switch_account();
        } else {
            auto* cover = actions.cover();
            require(cover && actions.active() == cover, "Actual unrelated cover missing");
            signal("sharing-preflight-release");
            require(wait([&] { return !controller->busy(); }), "Covered preparation did not release its local busy state");
            require(album_intents(actions.store()).empty(), "Covered preparation admitted late messages");
            cover->reject();
            require(wait([&] { return actions.active() == share && send->isEnabled(); }), "Share did not recover after cover");
            capture(share, "after-cover");
            tap(send);
        }
        if (mode != "prepare-covered") {
            signal("sharing-preflight-release");
            require(wait([&] { return exists("sharing-preflight-released"); }), "Retired preparation response did not release");
            settle(200);
            require(!share || !share->isVisible(), "Retired Share reopened after preparation");
            return;
        }
    } else if (mode == "cache-failure") {
        require(wait([&] { return exists("sharing-cache-blocked"); }), "Owned cache replacement fault was not installed");
        const auto previous = album_intents(actions.store()).size();
        tap(send);
        require(wait([&] { return error->isVisible() && error->text().startsWith("Could not save these messages."); }),
            "Actual failed cache admission did not stay in Share");
        require(album_intents(actions.store()).size() == previous && comment->appliedRichState() == submitted_comment,
            "Failed cache admission left new pending operations or lost comment");
        capture(share, "cache-error");
        signal("sharing-cache-fault-observed");
        require(wait([&] { return exists("sharing-cache-released"); }), "Owned cache fault did not release");
        tap(send);
    } else if (mode == "silent") {
        QContextMenuEvent event(QContextMenuEvent::Mouse, send->rect().center(), send->mapToGlobal(send->rect().center()));
        QApplication::sendEvent(send, &event);
        require(wait([&] { return popup("storyAlbumShareMenu"); }), "Real sharing send menu missing");
        capture(popup("storyAlbumShareMenu"), "options");
        choose(popup("storyAlbumShareMenu"), "Send Silently");
    } else {
        tap(send);
    }
    if (!wait([&] { return !share || !share->isVisible(); })) {
        capture(share, "admission-error");
        throw std::runtime_error("Actual sharing batch was not admitted: " + error->text().toStdString());
    }
    if (mode == "admission" || mode == "send-switch" || mode == "send-close") {
        require(wait([&] { return exists("sharing-send-held"); }), "Actual first message request was not held");
        const auto snapshot = protected_snapshot(folder, "before-first-ack",
            actions.store().current_user_id(), actions.store().account_scope(), cache_path);
        const auto originals = album_intents(snapshot);
        require(originals.size() == 3, "Protected cache did not contain every original batch operation");
        std::set<std::string> ids;
        QJsonArray saved;
        for (const auto& intent : originals) {
            require(!intent.options.clear_draft && ids.insert(intent.request_id).second
                && intent.text == url.toStdString() + "\n" + submitted_comment.text.toStdString(),
                "Protected batch changed an original message identity or independent draft option");
            saved.push_back(QJsonObject{{"request_id", QString::fromStdString(intent.request_id)},
                {"conversation_id", QString::fromStdString(intent.conversation_id)}});
        }
        QFile evidence(folder.filePath("sharing-original-operations.json"));
        require(evidence.open(QIODevice::WriteOnly), "Original protected operation witness missing");
        evidence.write(QJsonDocument(saved).toJson());
        evidence.close();
        if (mode == "send-switch") {
            actions.switch_account();
        } else if (mode == "send-close") {
            page->reject();
        }
        signal("sharing-send-release");
    }
    if (mode == "recovery") {
        require(wait([&] {
            const auto intents = album_intents(actions.store());
            if (intents.size() != 1) {
                return false;
            }
            const auto* peer = actions.store().selected_conversation();
            return peer && std::any_of(peer->messages.begin(), peer->messages.end(), [&](const auto& message) {
                return message.send_request_id == intents.front().request_id && message.delivery_state == "failed";
            });
        }), "Dropped sharing ACK did not leave an explicitly retryable original operation");
        const auto intent = album_intents(actions.store()).front();
        const auto disk = protected_snapshot(folder, "uncertain", actions.store().current_user_id(),
            actions.store().account_scope(), cache_path);
        const auto saved = disk.pending_text_send(intent.conversation_id, intent.local_message_id);
        require(saved && saved->request_id == intent.request_id && saved->text == intent.text
            && saved->formatting.empty() && intent.formatting.empty() && saved->options == intent.options,
            "Uncertain sharing operation changed before disk persistence");
        QFile evidence(folder.filePath("sharing-recovery-first.json"));
        require(evidence.open(QIODevice::WriteOnly), "Native uncertain sharing witness missing");
        evidence.write(QJsonDocument(QJsonObject{{"client_pid", static_cast<double>(QCoreApplication::applicationPid())},
            {"request_id", QString::fromStdString(intent.request_id)},
            {"local_message_id", QString::fromStdString(intent.local_message_id)},
            {"conversation_id", QString::fromStdString(intent.conversation_id)}}).toJson());
        require(actions.composer_text() == settings.value("active_draft").toString(),
            "Uncertain sharing replaced the independent active draft");
        return;
    }
    require(wait([&] { return QFile::exists(folder.filePath("sharing-acknowledged")); }),
        "Actual sharing operations did not reach Python");
    require(mode == "send-switch" || actions.composer_text() == settings.value("active_draft").toString(),
        "Sharing replaced the independent active composer draft");
    settle(200);
    std::cout << "[ok] actual native album sharing " << mode.toStdString() << '\n';
}

} // namespace telegram_like::client::app_desktop
