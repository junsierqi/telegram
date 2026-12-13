#include "app_desktop/tests/real_emoji_status_workflow.h"

#include "transport/control_plane_client.h"

#include <QApplication>
#include <QAction>
#include <QDialog>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QThread>
#include <QVariant>
#include <QVariantAnimation>

#include <set>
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
    while (!ready() && timer.elapsed() < 8000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return ready();
}

QDialog* visible_dialog(const char* name) {
    for (auto* widget : QApplication::allWidgets()) {
        if (widget->objectName() == name && widget->isVisible()) {
            return qobject_cast<QDialog*>(widget);
        }
    }
    return nullptr;
}

QPushButton* button(QWidget* owner, const char* name) {
    auto* result = owner ? owner->findChild<QPushButton*>(name) : nullptr;
    require(result && result->isEnabled(), "Actual status control missing or disabled");
    return result;
}

void capture(const RealEmojiStatusWorkflow& actions, const QString& name) {
    require(wait_for([&] {
        for (auto* animation : actions.host->findChildren<QVariantAnimation*>("drawerSlideAnimation")) {
            if (animation->state() == QAbstractAnimation::Running) {
                return false;
            }
        }
        return true;
    }), "Status host drawer animation did not settle");
    require(actions.host->grab().save(QDir(actions.output_directory).filePath(name + "-host.png")),
        "Status whole-host capture failed");
}

QPointer<QDialog> open_ready(const RealEmojiStatusWorkflow& actions) {
    QPointer<QDialog> page(actions.open());
    require(wait_for([&] {
        auto* save = page ? page->findChild<QPushButton*>("liveEmojiStatusSave") : nullptr;
        return save && save->isEnabled();
    }), "Actual Premium status editor did not load");
    return page;
}

void choose_document(QDialog* page, const media::StickerItem& item, const RealEmojiStatusWorkflow& actions,
        bool capture_picker) {
    button(page, "liveEmojiStatusChooseDocument")->click();
    QPointer<QDialog> picker(visible_dialog("emojiStatusCatalogModal"));
    require(picker, "Actual custom catalogue did not open");
    auto* search = picker->findChild<QLineEdit*>("emojiStatusCatalogSearch");
    require(search, "Actual custom catalogue search missing");
    search->setText("Status documents");
    QPointer<QPushButton> cell;
    require(wait_for([&] {
        if (!picker) {
            return false;
        }
        for (auto* candidate : picker->findChildren<QPushButton*>()) {
            if (candidate->property("stickerId").toString() == QString::fromStdString(item.id)
                    && candidate->property("stickerLoaded").toBool()) {
                cell = candidate;
                return true;
            }
        }
        return false;
    }), "Actual custom catalogue media did not load");
    if (capture_picker) {
        require(wait_for([&] {
            if (!picker) {
                return false;
            }
            std::set<QString> loaded;
            for (auto* candidate : picker->findChildren<QPushButton*>()) {
                const auto id = candidate->property("stickerId").toString();
                if (!id.isEmpty() && candidate->property("stickerLoaded").toBool()) {
                    loaded.insert(id);
                }
            }
            return loaded.size() == 3;
        }), "Status picker capture lacks three decoded document formats");
        capture(actions, "document-status-picker");
    }
    cell->click();
    require(wait_for([&] { return !picker || !picker->isVisible(); }), "Custom document draft selection failed");
    auto* preview = page->findChild<QLabel*>("liveEmojiStatusDocumentPreview");
    require(wait_for([&] {
        return preview && preview->property("emojiStatusDocumentLoaded").toBool()
            && preview->property("emojiStatusDocumentId").toString() == QString::fromStdString(item.id);
    }), "Selected document preview is not actual decoded media");
}

void verify_badge(QWidget* badge, const media::StickerItem& item) {
    require(wait_for([&] {
        return badge && badge->property("emojiStatusDocumentLoaded").toBool()
            && badge->property("emojiStatusDocumentId").toString() == QString::fromStdString(item.id);
    }), "Actual document status badge did not load");
    const auto first = badge->property("emojiStatusDocumentImage").value<QImage>();
    require(!first.isNull(), "Document badge frame missing");
    require(first.devicePixelRatio() == badge->devicePixelRatioF(), "Status frame lost display pixel ratio");
    if (item.document.sticker->format != media::StickerFormat::Webp) {
        require(wait_for([&] {
            return badge->property("emojiStatusDocumentImage").value<QImage>() != first;
        }), "Animated document badge never advanced");
    }
}

} // namespace

void run_real_emoji_status_workflow(const RealEmojiStatusWorkflow& actions) {
    QDir().mkpath(actions.output_directory);
    const auto original = actions.service->emoji_status();
    require(original.ok && original.premium && !original.document, "Fresh status fixture is not empty Premium");
    const auto catalogue = actions.service->sticker_catalog_query(
        {"u_alice", "Status documents", {}, {}, 1, media::StickerSetKind::CustomEmoji});
    require(catalogue.state == media::StickerCatalogState::Ready && catalogue.groups.size() == 1
        && catalogue.groups.front().items.size() == 3, "Actual three-format status catalogue missing");
    const auto items = catalogue.groups.front().items;
    {
        auto page = open_ready(actions);
        choose_document(page, items.front(), actions, true);
        capture(actions, "document-status-draft");
        require(actions.service->emoji_status().revision == original.revision, "Draft selection wrote a status");
        page->reject();
        require(actions.service->emoji_status().revision == original.revision, "Cancel wrote a status");
        const auto recent = actions.service->sticker_catalog_query(
            {"u_alice", {}, {}, {}, 2, media::StickerSetKind::CustomEmoji});
        require(recent.state == media::StickerCatalogState::Ready && recent.groups.empty(),
            "Cancelled draft entered recent history");
    }
    {
        auto page = open_ready(actions);
        button(page, "liveEmojiStatusChooseDocument")->click();
        auto* picker = visible_dialog("emojiStatusCatalogModal");
        require(picker, "Closed catalogue guard fixture missing");
        picker->findChild<QLineEdit*>("emojiStatusCatalogSearch")->setText("Status documents");
        picker->reject();
        page->reject();
        require(actions.service->emoji_status().revision == original.revision,
            "Closed catalogue callback wrote a status");
    }
    transport::ControlPlaneClient peer;
    require(peer.connect("127.0.0.1", actions.port) && peer.login("bob", "bob_pw", "status-native-peer").ok,
        "Actual peer session failed");
    std::set<media::StickerFormat> formats;
    for (std::size_t index = 0; index < items.size(); ++index) {
        const auto& item = items[index];
        formats.insert(item.document.sticker->format);
        auto page = open_ready(actions);
        choose_document(page, item, actions, false);
        QPointer<QDialog> duration;
        if (index == 0) {
            button(page, "liveEmojiStatusCustom")->click();
            duration = visible_dialog("emojiStatusDurationModal");
            require(duration, "Actual custom duration control missing");
            actions.select_two_hours(duration);
            const auto revision = actions.service->emoji_status().revision;
            button(duration, "emojiStatusDurationSave")->click();
            require(wait_for([&] {
                auto* message = page ? page->findChild<QLabel*>("liveEmojiStatusMessage") : nullptr;
                return message && message->text().contains("could not be saved");
            }), "Real storage failure did not remain visible");
            require(actions.service->emoji_status().revision == revision, "Failed document save changed revision");
            capture(actions, "document-status-save-error");
        }
        button(duration ? duration.data() : page.data(),
            duration ? "emojiStatusDurationSave" : "liveEmojiStatusSave")->click();
        require(wait_for([&] { return !page || !page->isVisible(); }), "Real document save did not close editor");
        const auto saved = actions.service->emoji_status();
        require(saved.ok && saved.document && saved.document->id == item.id, "Saved document identity differs");
        if (index == 0) {
            const auto remaining = saved.expires_at_ms - QDateTime::currentMSecsSinceEpoch();
            require(remaining > 7190000 && remaining <= 7200000, "Two-hour document expiry changed");
        }
        auto* drawer = actions.open_drawer();
        verify_badge(drawer ? drawer->findChild<QWidget*>("drawerEmojiStatusDocument") : nullptr, item);
        capture(actions, "document-status-self-" + QString::number(index));
        actions.close_drawer();
        const auto before = peer.emoji_status();
        const auto updated = peer.emoji_status(backend::EmojiStatusUpdate{{}, 0, before.revision, item.id});
        require(updated.ok && updated.document && updated.document->id == item.id, "Actual peer status save failed");
        actions.show_peer();
        verify_badge(actions.host->findChild<QWidget*>("chatHeaderTitle"), item);
        auto* profile_title = actions.host->findChild<QWidget*>("detailTitle");
        require(profile_title, "Actual profile title missing");
        verify_badge(profile_title, item);
        capture(actions, "document-status-peer-" + QString::number(index));
    }
    require(formats.size() == 3, "Native status omitted a media format");
    const auto peer_status = peer.emoji_status();
    const auto peer_cleared = peer.emoji_status(backend::EmojiStatusUpdate{{}, 0, peer_status.revision});
    require(peer_cleared.ok && !peer_cleared.document, "Actual peer status clear failed");
    actions.show_peer();
    require(wait_for([&] {
        const auto* header = actions.host->findChild<QWidget*>("chatHeaderTitle");
        const auto* profile = actions.host->findChild<QWidget*>("detailTitle");
        return header && profile && !header->property("emojiStatusDocumentActive").toBool()
            && !profile->property("emojiStatusDocumentActive").toBool();
    }), "Peer clear left active document frames");
    capture(actions, "document-status-peer-clear");
    const auto expiring = peer.emoji_status(backend::EmojiStatusUpdate{{}, 3,
        peer_cleared.revision, items.back().id});
    require(expiring.ok && expiring.document, "Actual short-lived peer status failed");
    actions.show_peer();
    verify_badge(actions.host->findChild<QWidget*>("chatHeaderTitle"), items.back());
    verify_badge(actions.host->findChild<QWidget*>("detailTitle"), items.back());
    require(wait_for([&] {
        if (QDateTime::currentMSecsSinceEpoch() < expiring.expires_at_ms) {
            return false;
        }
        const auto* header = actions.host->findChild<QWidget*>("chatHeaderTitle");
        const auto* profile = actions.host->findChild<QWidget*>("detailTitle");
        return header && profile && !header->property("emojiStatusDocumentActive").toBool()
            && !profile->property("emojiStatusDocumentActive").toBool()
            && header->property("emojiStatusDocumentImage").value<QImage>().isNull()
            && profile->property("emojiStatusDocumentImage").value<QImage>().isNull();
    }), "Expired peer document frames survived real wall-clock deadline");
    const auto expired = peer.emoji_status();
    require(expired.ok && !expired.document && expired.text.empty(), "Service still publishes expired peer status");
    capture(actions, "document-status-peer-expired");
    auto page = open_ready(actions);
    button(page, "liveEmojiStatusClear")->click();
    require(wait_for([&] { return !page || !page->isVisible(); }), "Document clear failed");
    require(!actions.service->emoji_status().document, "Clear retained active document");
    auto* drawer = actions.open_drawer();
    auto* badge = drawer ? drawer->findChild<QWidget*>("drawerEmojiStatusDocument") : nullptr;
    require(badge && !badge->property("emojiStatusDocumentActive").toBool()
        && !badge->property("emojiStatusDocumentLoaded").toBool()
        && badge->property("emojiStatusDocumentId").toString().isEmpty(), "Owner clear left a decoded badge");
    capture(actions, "document-status-self-clear");
    actions.close_drawer();
    page = open_ready(actions);
    button(page, "liveEmojiStatusChooseDocument")->click();
    QPointer<QDialog> picker(visible_dialog("emojiStatusCatalogModal"));
    require(wait_for([&] {
        if (!picker) {
            return false;
        }
        std::set<QString> recent;
        for (auto* cell : picker->findChildren<QPushButton*>()) {
            if (cell->property("stickerGroup").toInt() == int(media::StickerGroupKind::Recent)
                    && !cell->property("stickerId").toString().isEmpty()) {
                recent.insert(cell->property("stickerId").toString());
            }
        }
        return recent.size() == 3;
    }), "Reopened status recent does not contain exactly three saved documents");
    const auto removed_id = QString::fromStdString(items.back().id);
    const auto recent_ids = [&](bool require_loaded = false) {
        std::set<QString> result;
        if (picker) {
            for (auto* cell : picker->findChildren<QPushButton*>()) {
                const auto id = cell->property("stickerId").toString();
                if (!id.isEmpty() && cell->isVisible()
                        && cell->property("stickerGroup").toInt() == int(media::StickerGroupKind::Recent)
                        && (!require_loaded || cell->property("stickerLoaded").toBool())) {
                    result.insert(id);
                }
            }
        }
        return result;
    };
    require(wait_for([&] { return recent_ids(true).size() == 3; }), "Recent capture lacks decoded media");
    capture(actions, "document-status-recent");
    const auto remove_recent = [&](bool capture_menu) {
        QPushButton* cell = nullptr;
        for (auto* candidate : picker->findChildren<QPushButton*>()) {
            if (candidate->property("stickerId").toString() == removed_id && candidate->isVisible()) {
                cell = candidate;
                break;
            }
        }
        require(cell && QMetaObject::invokeMethod(cell, "customContextMenuRequested",
            Qt::DirectConnection, Q_ARG(QPoint, QPoint(10, 10))), "Actual custom recent menu did not open");
        auto* menu = cell->findChild<QMenu*>("stickerCatalogMenu");
        auto* remove = menu ? menu->findChild<QAction*>("stickerCatalogRemoveRecent") : nullptr;
        const auto* favorite = menu ? menu->findChild<QAction*>("stickerCatalogFavorite") : nullptr;
        const auto* pack = menu ? menu->findChild<QAction*>("stickerCatalogSet") : nullptr;
        require(menu && favorite && pack && pack->text() == "View Emoji Set" && remove,
            "Actual supported status recent removal control missing");
        if (capture_menu) {
            require(menu->grab().save(QDir(actions.output_directory).filePath("document-status-recent-menu.png")),
                "Actual recent context menu capture failed");
        }
        remove->trigger();
        menu->close();
    };
    remove_recent(true);
    require(wait_for([&] {
        const auto* message = picker ? picker->findChild<QLabel*>("stickerCatalogState") : nullptr;
        return message && message->isVisible() && message->text().contains("Could not save");
    }), "Real failed history removal did not expose its error");
    require(recent_ids().size() == 3 && recent_ids().contains(removed_id),
        "Failed history removal dropped a row before commit");
    capture(actions, "document-status-recent-error");
    remove_recent(false);
    require(wait_for([&] { return recent_ids(true).size() == 2 && recent_ids().size() == 2
            && !recent_ids().contains(removed_id); }),
        "Actual history removal retry did not remove exactly one row");
    const auto cleared_status = actions.service->emoji_status();
    require(cleared_status.ok && cleared_status.revision == 4 && !cleared_status.document,
        "History removal modified the canonical current status");
    capture(actions, "document-status-recent-removed");
    picker->reject();
    page->reject();
    page = open_ready(actions);
    button(page, "liveEmojiStatusChooseDocument")->click();
    picker = visible_dialog("emojiStatusCatalogModal");
    require(wait_for([&] { return recent_ids(true).size() == 2 && recent_ids().size() == 2
            && !recent_ids().contains(removed_id); }),
        "Reopened history restored the removed document");
    capture(actions, "document-status-recent-reopened");
    picker->reject();
    page->reject();
    peer.disconnect();
}

} // namespace telegram_like::client::app_desktop
