#include "app_desktop/tests/real_emoji_status_workflow.h"

#include "app_desktop/desktop_animation_policy.h"
#include "app_desktop/desktop_assets.h"
#include "app_desktop/emoji/native_emoji_status_media.h"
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
#include <QMouseEvent>
#include <QKeyEvent>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QScrollArea>
#include <QThread>
#include <QTextEdit>
#include <QVariant>
#include <QVariantAnimation>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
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
    for (const auto* name : {"Available", "Working", "On a break", "At home", "Away"}) {
        auto* choice = page->findChild<QPushButton*>(QString("liveEmojiStatus") + name);
        require(choice && choice->text().isEmpty() && !choice->icon().isNull()
            && choice->iconSize() == QSize(24, 24) && choice->accessibleName() == name
            && choice->toolTip() == name, "Unicode shortcut did not use the native icon/accessibility path");
    }
    return page;
}

void choose_document(QDialog* page, const media::StickerItem& item, const RealEmojiStatusWorkflow& actions,
        bool capture_picker, const QString& query = QStringLiteral("Status documents")) {
    button(page, "liveEmojiStatusChooseDocument")->click();
    QPointer<QDialog> picker(visible_dialog("emojiStatusCatalogModal"));
    require(picker, "Actual custom catalogue did not open");
    auto* search = picker->findChild<QLineEdit*>("emojiStatusCatalogSearch");
    require(search, "Actual custom catalogue search missing");
    search->setText(query);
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

void click_widget(QWidget* widget) {
    require(widget && widget->isVisible(), "Actual primary trigger is not visible");
    const QPointF local(widget->rect().center());
    const QPointF global(widget->mapToGlobal(local.toPoint()));
    QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton,
        Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton,
        Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(widget, &press);
    QApplication::sendEvent(widget, &release);
}

void run_owned_status_workflow(const RealEmojiStatusWorkflow& actions) {
    const auto inventory = actions.service->emoji_status_catalog("u_alice");
    require(inventory.ok && inventory.collectibles.size() == 3, "Owned write inventory missing");
    QPointer<QWidget> drawer;
    QPointer<QWidget> primary;
    const auto open_owned = [&] {
        if (!drawer || !drawer->isVisible()) {
            drawer = actions.open_drawer();
        }
        require(wait_for([&] {
            for (auto* animation : actions.host->findChildren<QVariantAnimation*>("drawerSlideAnimation")) {
                if (animation->state() == QAbstractAnimation::Running) {
                    return false;
                }
            }
            return drawer && drawer->isVisible() && drawer->findChild<QLabel*>("drawerStatus");
        }), "Owned drawer did not settle");
        click_widget(drawer->findChild<QLabel*>("drawerStatus"));
        require(wait_for([&] {
            for (auto* widget : QApplication::allWidgets()) {
                if (widget->property("emojiStatusPrimary").toBool() && widget->isVisible()
                        && !widget->property("emojiStatusPrimaryClosed").toBool()) {
                    primary = widget;
                    return primary->findChild<QPushButton*>("emojiStatusCollectiblesTab") != nullptr;
                }
            }
            return false;
        }), "Owned primary did not load");
        button(primary, "emojiStatusCollectiblesTab")->click();
        require(wait_for([&] {
            const auto cells = primary->findChildren<QPushButton*>("emojiStatusCollectibleItem");
            return cells.size() == 3 && std::all_of(cells.begin(), cells.end(), [](auto* cell) {
                return cell->isVisible() && cell->isEnabled() && cell->property("stickerLoaded").toBool();
            });
        }), "Owned cells did not decode or enable");
    };
    bool captured_grid = false;
    const auto choose = [&](int index, int seconds = -1) -> QPointer<QDialog> {
        open_owned();
        const auto cells = primary->findChildren<QPushButton*>("emojiStatusCollectibleItem");
        require(cells[index]->property("emojiStatusCollectibleId").toString()
            == QString::fromStdString(inventory.collectibles[index].id), "Owned cell identity changed");
        if (!captured_grid) {
            capture(actions, "collectible-status-grid");
            captured_grid = true;
        }
        if (!seconds) {
            cells[index]->click();
            return {};
        }
        require(QMetaObject::invokeMethod(cells[index], "customContextMenuRequested", Qt::DirectConnection,
            Q_ARG(QPoint, QPoint(10, 10))), "Owned source duration menu did not open");
        const QPointer<QMenu> menu(cells[index]->findChild<QMenu*>("stickerCatalogMenu"));
        require(menu, "Owned source context menu missing");
        for (const auto preset : {3600, 28800, 86400, 604800, -1}) {
            require(menu->findChild<QAction*>("stickerStatusDuration" + QString::number(preset)),
                "Owned source duration action missing");
        }
        menu->findChild<QAction*>("stickerStatusDuration" + QString::number(seconds))->trigger();
        if (menu) {
            menu->close();
        }
        if (seconds != -1) {
            return {};
        }
        QPointer<QDialog> page;
        require(wait_for([&] {
            page = visible_dialog("emojiStatusCollectibleModal");
            auto* save = page ? page->findChild<QPushButton*>("emojiStatusCollectibleSave") : nullptr;
            return save && save->isEnabled()
                && page->property("emojiStatusCollectibleId").toString()
                    == QString::fromStdString(inventory.collectibles[index].id);
        }), "Owned source Custom duration did not open");
        return page;
    };
    auto page = choose(0);
    capture(actions, "collectible-status-preview");
    button(page, "emojiStatusDurationCancel")->click();
    require(actions.service->emoji_status().revision == 0, "Owned cancel wrote status");
    page = choose(0);
    button(page, "emojiStatusCollectibleSave")->click();
    require(wait_for([&] {
        auto* error = page ? page->findChild<QLabel*>("emojiStatusDurationMessage") : nullptr;
        return error && error->isVisible() && error->text().contains("could not be saved");
    }), "Owned save failure did not remain actionable");
    require(actions.service->emoji_status().revision == 0, "Failed owned Save changed current");
    capture(actions, "collectible-status-error");
    button(page, "emojiStatusCollectibleSave")->click();
    require(wait_for([&] { return !page || !page->isVisible(); }), "Owned retry did not close");
    for (int index = 0; index != 3; ++index) {
        if (index) {
            choose(index, index == 1 ? 3600 : 0);
            require(wait_for([&] { return actions.service->emoji_status().revision == index + 1; }),
                "Owned source direct/preset did not save");
        }
        const auto saved = actions.service->emoji_status();
        require(saved.ok && saved.revision == index + 1 && saved.collectible && saved.document
            && saved.collectible->id == inventory.collectibles[index].id
            && saved.document->id == inventory.collectibles[index].model.id
            && (index == 2 ? saved.expires_at_ms == 0 : saved.expires_at_ms > QDateTime::currentMSecsSinceEpoch()),
            "Native owned source Custom/preset/direct lost identity/model/duration");
        require(wait_for([&] {
            auto* badge = drawer ? drawer->findChild<QLabel*>("drawerEmojiStatusDocument") : nullptr;
            return badge && badge->property("emojiStatusDocumentLoaded").toBool()
                && badge->property("emojiStatusCollectibleId").toString()
                    == QString::fromStdString(saved.collectible->id);
        }), "Saved owned badge did not render canonical theme/model");
        require(wait_for([&] {
            for (auto* flight : actions.host->findChildren<QWidget*>("nativeEmojiStatusFlight")) {
                if (flight->isVisible()) {
                    return false;
                }
            }
            return true;
        }), "Owned flight did not finish before steady badge inspection");
        capture(actions, "collectible-status-saved-" + QString::number(index));
    }
    transport::ControlPlaneClient peer;
    require(peer.connect("127.0.0.1", actions.port) && peer.login("bob", "bob_pw", "owned-native-peer").ok,
        "Owned peer login failed");
    const auto published = peer.peer_profile_details("conv_alice_bob");
    require(published.ok && published.emoji_collectible && published.emoji_document
        && published.emoji_collectible->id == inventory.collectibles[2].id,
        "Actual peer SDK lost published collectible");
    open_owned();
    auto* source_catalog = primary->findChild<QWidget*>("nativeStickerCatalog");
    require(source_catalog && source_catalog->property("emojiStatusCollectibleChoiceCount").toInt() == 3
        && !primary->findChild<QLabel*>("emojiStatusTypedRecentHeader"),
        "Typed Recent did not reuse the source grid");
    std::vector<std::pair<bool, std::string>> source_order;
    for (auto* cell : primary->findChildren<QPushButton*>()) {
        if (cell->property("statusFeatured").toBool()) {
            const auto owned_id = cell->property("emojiStatusCollectibleId").toString();
            source_order.emplace_back(!owned_id.isEmpty(), (owned_id.isEmpty()
                ? cell->property("stickerId").toString() : owned_id).toStdString());
        }
    }
    require(source_order.size() == 12 && inventory.lists.colored.size() == 9,
        "Owned source grid lost seven-color/typed Recent/default composition");
    for (int index = 0; index != 7; ++index) {
        require(source_order[index] == std::pair(false, inventory.lists.colored[index].id),
            "Owned source grid moved the first seven colored choices");
    }
    for (int index = 0; index != 3; ++index) {
        require(source_order[index + 7] == std::pair(true, inventory.collectibles[2 - index].id),
            "Owned typed Recent flattened shared models or changed source order");
    }
    const auto recent_cells = primary->findChildren<QPushButton*>("emojiStatusTypedRecentItem");
    require(recent_cells.size() == 3, "Typed Recent collapsed shared-model collectibles");
    for (int index = 0; index != 3; ++index) {
        require(recent_cells[index]->property("emojiStatusCollectibleId").toString()
            == QString::fromStdString(inventory.collectibles[2 - index].id), "Typed Recent order changed");
    }
    if (auto* scroll = primary->findChild<QScrollArea*>("stickerCatalogScroll")) {
        scroll->ensureWidgetVisible(primary->findChild<QLabel*>("stickerCatalogHeader"), 0, 0);
    }
    capture(actions, "collectible-status-recent");
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(primary, &escape);
    page = choose(0);
    telegram_like::client::backend::EmojiStatusUpdate external{"\xE2\x98\x95", 0, 3, {}};
    require(actions.service->emoji_status(external).revision == 4, "External owned conflict setup failed");
    button(page, "emojiStatusCollectibleSave")->click();
    require(wait_for([&] {
        auto* error = page ? page->findChild<QLabel*>("emojiStatusDurationMessage") : nullptr;
        auto* save = page ? page->findChild<QPushButton*>("emojiStatusCollectibleSave") : nullptr;
        return error && !error->text().isEmpty() && save && save->isEnabled();
    }), "Owned stale Save did not show recoverable conflict");
    require(actions.service->emoji_status().revision == 4, "Stale owned Save overwrote current");
    require(wait_for([&] {
        auto* action = drawer ? drawer->findChild<QLabel*>("drawerStatus") : nullptr;
        auto* badge = drawer ? drawer->findChild<QLabel*>("drawerEmojiStatusDocument") : nullptr;
        if (!action || !badge || !badge->isVisible() || action->text() != "Change Emoji Status") {
            return false;
        }
        const auto expected = desktop_assets::native_emoji_pixmap(
            QString::fromUtf8("\xE2\x98\x95"), 18, badge->devicePixelRatioF());
        return !expected.isNull() && badge->pixmap().toImage() == expected.toImage();
    }), "Authoritative Unicode drawer did not use readable action and exact native badge");
    capture(actions, "collectible-status-conflict");
    button(page, "emojiStatusCollectibleSave")->click();
    require(wait_for([&] { return !page || !page->isVisible(); }), "Owned conflict retry did not close");
    require(actions.service->emoji_status().revision == 5, "Owned conflict retry lost revision");
    open_owned();
    button(primary, "emojiStatusCatalogClear")->click();
    require(wait_for([&] { return actions.service->emoji_status().revision == 6; }), "Owned Clear did not save");
    const auto cleared = actions.service->emoji_status();
    require(!cleared.document && !cleared.collectible
        && actions.service->emoji_status_catalog("u_alice").recent_statuses.size() == 3,
        "Owned Clear lost typed history or kept current");
    require(wait_for([&] {
        auto* badge = drawer ? drawer->findChild<QLabel*>("drawerEmojiStatusDocument") : nullptr;
        return (!primary || !primary->isVisible()) && badge
            && !badge->property("emojiStatusDocumentActive").toBool()
            && badge->property("emojiStatusCollectibleId").toString().isEmpty();
    }), "Owned Clear did not reach the actual primary and current badge");
    capture(actions, "collectible-status-clear");
    auto editor = open_ready(actions);
    button(editor, "liveEmojiStatusChooseDocument")->click();
    QPointer<QDialog> picker;
    require(wait_for([&] {
        picker = visible_dialog("emojiStatusCatalogModal");
        return picker && picker->findChild<QPushButton*>("emojiStatusCollectiblesTab");
    }), "Existing editor owned catalogue did not load");
    button(picker, "emojiStatusCollectiblesTab")->click();
    QPointer<QPushButton> regular_choice;
    require(wait_for([&] {
        for (auto* cell : picker->findChildren<QPushButton*>("emojiStatusCollectibleItem")) {
            if (cell->property("emojiStatusCollectibleId").toString()
                    == QString::fromStdString(inventory.collectibles[2].id)
                    && cell->isEnabled() && cell->property("stickerLoaded").toBool()) {
                regular_choice = cell;
                return true;
            }
        }
        return false;
    }), "Existing editor regular owned choice missing");
    regular_choice->click();
    require(wait_for([&] {
        auto* preview = editor ? editor->findChild<QLabel*>("liveEmojiStatusDocumentPreview") : nullptr;
        return (!picker || !picker->isVisible()) && preview
            && preview->property("emojiStatusCollectibleId").toString()
                == QString::fromStdString(inventory.collectibles[2].id)
            && preview->property("emojiStatusDocumentLoaded").toBool();
    }), "Existing editor lost typed regular owned draft or theme");
    require(actions.service->emoji_status().revision == 6, "Existing editor draft wrote owned status");
    capture(actions, "collectible-status-editor-draft");
    button(editor, "liveEmojiStatusSave")->click();
    require(wait_for([&] { return !editor || !editor->isVisible(); }), "Existing editor owned Save did not close");
    require(actions.service->emoji_status().revision == 7 && actions.service->emoji_status().collectible,
        "Existing editor did not submit dedicated collectible operation");
    editor = open_ready(actions);
    require(wait_for([&] {
        auto* preview = editor ? editor->findChild<QLabel*>("liveEmojiStatusDocumentPreview") : nullptr;
        return preview && preview->property("emojiStatusDocumentLoaded").toBool()
            && preview->property("emojiStatusCollectibleId").toString()
                == QString::fromStdString(inventory.collectibles[2].id);
    }), "Existing editor reopened current owned model as ordinary CustomEmoji");
    capture(actions, "collectible-status-editor-current");
    button(editor, "liveEmojiStatusClear")->click();
    require(wait_for([&] { return !editor || !editor->isVisible(); }), "Existing editor owned Clear did not close");
    require(actions.service->emoji_status().revision == 8 && !actions.service->emoji_status().collectible,
        "Existing editor Clear kept owned current");
    page = choose(1);
    actions.retire_primary_scope();
    button(page, "emojiStatusCollectibleSave")->click();
    require(actions.service->emoji_status().revision == 8, "Retired owned scope wrote a status");
    page->reject();
    const auto peer_inventory = peer.emoji_status_catalog("u_bob");
    require(peer_inventory.ok && peer_inventory.collectibles.size() == 1, "Peer own grant missing");
    telegram_like::client::backend::EmojiStatusUpdate peer_update;
    peer_update.collectible_id = peer_inventory.collectibles.front().id;
    peer_update.revision = peer.emoji_status().revision;
    require(peer.emoji_status(peer_update).ok, "Peer owned status Save failed");
    actions.close_drawer();
    actions.show_peer();
    require(wait_for([&] {
        for (auto* widget : actions.host->findChildren<QWidget*>()) {
            if (widget->isVisible() && widget->property("emojiStatusDocumentLoaded").toBool()
                    && widget->property("emojiStatusCollectibleId").toString()
                        == QString::fromStdString(peer_update.collectible_id)) {
                return true;
            }
        }
        return false;
    }), "Actual peer title did not render canonical collectible theme/model");
    capture(actions, "collectible-status-peer");
    peer.disconnect();
    std::cout << "[owned-status] saved=3 shared-model=2 revision=8 recent=3 source-direct/context cancel/error/conflict/editor/retired/Clear passed" << std::endl;
}

} // namespace

void run_real_emoji_status_workflow(const RealEmojiStatusWorkflow& actions) {
    QDir().mkpath(actions.output_directory);
    if (qEnvironmentVariableIntValue("TELEGRAM_TEST_COLLECTIBLE_WRITES")) {
        run_owned_status_workflow(actions);
        return;
    }
    const auto original = actions.service->emoji_status();
    require(original.ok && original.premium && !original.document, "Fresh status fixture is not empty Premium");
    const auto catalogue = actions.service->sticker_catalog_query(
        {"u_alice", "Status documents", {}, {}, 1, media::StickerSetKind::CustomEmoji});
    require(catalogue.state == media::StickerCatalogState::Ready && catalogue.groups.size() == 1
        && catalogue.groups.front().items.size() == 3, "Actual three-format status catalogue missing");
    const auto items = catalogue.groups.front().items;
    {
        auto page = open_ready(actions);
        capture(actions, "unicode-status-choices");
        const std::array<std::pair<const char*, QString>, 5> choices{{
            {"Available", QString::fromUtf8("\xF0\x9F\x99\x82")},
            {"Working", QString::fromUtf8("\xF0\x9F\x92\xBC")},
            {"On a break", QString::fromUtf8("\xE2\x98\x95")},
            {"At home", QString::fromUtf8("\xF0\x9F\x8F\xA0")},
            {"Away", QString::fromUtf8("\xF0\x9F\x8C\x99")}}};
        for (const auto& [name, symbol] : choices) {
            auto* choice = page->findChild<QPushButton*>(QString("liveEmojiStatus") + name);
            choice->click();
            auto* input = page->findChild<QLineEdit*>("liveEmojiStatusText");
            require(input && input->text() == symbol && !input->isReadOnly(),
                "Native Unicode shortcut changed its symbol or editable input");
            require(actions.service->emoji_status().revision == original.revision,
                "Unicode shortcut draft wrote a status");
        }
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
            if (cell->property("statusRecent").toBool()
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
                        && cell->property("statusRecent").toBool()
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
        QPointer<QPushButton> cell;
        require(wait_for([&] {
            if (!picker) {
                return false;
            }
            for (auto* candidate : picker->findChildren<QPushButton*>()) {
                if (candidate->property("stickerId").toString() == removed_id && candidate->isVisible()
                        && candidate->property("statusRecent").toBool()
                        && candidate->property("stickerLoaded").toBool()) {
                    cell = candidate;
                    return true;
                }
            }
            return false;
        }), "Actual owned recent document did not settle after catalogue refresh");
        require(cell && QMetaObject::invokeMethod(cell, "customContextMenuRequested",
            Qt::DirectConnection, Q_ARG(QPoint, QPoint(10, 10))), "Actual custom recent menu did not open");
        const QPointer<QMenu> menu(cell->findChild<QMenu*>("stickerCatalogMenu"));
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
        if (menu) {
            menu->close();
        }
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
    const auto choose_duration = [&](QDialog* editor, int seconds, bool capture_menu) {
        button(editor, "liveEmojiStatusChooseDocument")->click();
        QPointer<QDialog> catalog(visible_dialog("emojiStatusCatalogModal"));
        require(catalog, "Status context catalogue missing");
        QPointer<QPushButton> cell;
        require(wait_for([&] {
            if (!catalog) {
                return false;
            }
            for (auto* candidate : catalog->findChildren<QPushButton*>()) {
                if (candidate->isVisible() && candidate->property("stickerLoaded").toBool()
                        && candidate->property("stickerId").toString() == QString::fromStdString(items.front().id)) {
                    cell = candidate;
                    return true;
                }
            }
            return false;
        }), "Status context target is not decoded");
        require(QMetaObject::invokeMethod(cell, "customContextMenuRequested",
            Qt::DirectConnection, Q_ARG(QPoint, QPoint(10, 10))), "Status duration menu did not open");
        auto* menu = cell->findChild<QMenu*>("stickerCatalogMenu");
        require(menu, "Status duration menu missing");
        for (const auto preset : {3600, 28800, 86400, 604800, -1}) {
            require(menu->findChild<QAction*>("stickerStatusDuration" + QString::number(preset)),
                "Source duration action missing");
        }
        if (capture_menu) {
            require(menu->grab().save(QDir(actions.output_directory).filePath("document-status-duration-menu.png")),
                "Duration menu raw capture failed");
        }
        menu->findChild<QAction*>("stickerStatusDuration" + QString::number(seconds))->trigger();
        menu->close();
        require(wait_for([&] {
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            return !catalog;
        }), "Timed continuation depends on surviving selector");
    };
    int expected_revision = 4;
    for (const auto seconds : {3600, 28800, 86400, 604800}) {
        page = open_ready(actions);
        choose_duration(page, seconds, seconds == 3600);
        if (seconds == 3600) {
            require(wait_for([&] {
                const auto* message = page ? page->findChild<QLabel*>("liveEmojiStatusMessage") : nullptr;
                return message && message->text().contains("could not be saved");
            }), "Timed preset failure was not exposed");
            require(actions.service->emoji_status().revision == expected_revision,
                "Failed preset mutated canonical revision");
            capture(actions, "document-status-preset-error");
            button(page, "liveEmojiStatusSave")->click();
        }
        require(wait_for([&] { return !page || !page->isVisible(); }), "Timed preset did not save");
        const auto saved = actions.service->emoji_status();
        const auto remaining = saved.expires_at_ms - QDateTime::currentMSecsSinceEpoch();
        require(saved.ok && saved.document && saved.document->id == items.front().id
            && saved.revision == ++expected_revision && remaining > qint64(seconds) * 1000 - 10000
            && remaining <= qint64(seconds) * 1000, "Preset identity, revision or exact duration differs");
        auto* current_drawer = actions.open_drawer();
        verify_badge(current_drawer->findChild<QWidget*>("drawerEmojiStatusDocument"), items.front());
        capture(actions, "document-status-preset-" + QString::number(seconds));
        actions.close_drawer();
    }
    page = open_ready(actions);
    choose_duration(page, -1, false);
    QPointer<QDialog> custom_duration;
    require(wait_for([&] {
        custom_duration = visible_dialog("emojiStatusDurationModal");
        return bool(custom_duration);
    }), "Custom context did not open independent duration window");
    capture(actions, "document-status-context-custom");
    button(custom_duration, "emojiStatusDurationCancel")->click();
    require(actions.service->emoji_status().revision == expected_revision, "Custom cancel wrote a status");
    page->reject();
    page = open_ready(actions);
    choose_duration(page, -1, false);
    require(wait_for([&] {
        custom_duration = visible_dialog("emojiStatusDurationModal");
        return bool(custom_duration);
    }), "Custom context retry window missing");
    actions.select_two_hours(custom_duration);
    button(custom_duration, "emojiStatusDurationSave")->click();
    require(wait_for([&] {
        const auto* message = custom_duration ? custom_duration->findChild<QLabel*>("emojiStatusDurationMessage") : nullptr;
        return message && message->text().contains("could not be saved");
    }), "Context Custom failure did not retain retry control");
    require(actions.service->emoji_status().revision == expected_revision, "Failed context Custom wrote a status");
    capture(actions, "document-status-context-custom-error");
    button(custom_duration, "emojiStatusDurationSave")->click();
    require(wait_for([&] { return !page || !page->isVisible(); }), "Context Custom retry did not complete");
    const auto custom_saved = actions.service->emoji_status();
    const auto custom_remaining = custom_saved.expires_at_ms - QDateTime::currentMSecsSinceEpoch();
    require(custom_saved.ok && custom_saved.document && custom_saved.document->id == items.front().id
        && custom_saved.revision == ++expected_revision && custom_remaining > 7190000
        && custom_remaining <= 7200000, "Context Custom retry changed duration or identity");
    auto* final_drawer = actions.open_drawer();
    verify_badge(final_drawer->findChild<QWidget*>("drawerEmojiStatusDocument"), items.front());
    capture(actions, "document-status-context-custom-saved");
    actions.close_drawer();
    page = open_ready(actions);
    choose_duration(page, -1, false);
    require(wait_for([&] { return visible_dialog("emojiStatusDurationModal") != nullptr; }),
        "Closed parent guard duration window missing");
    page->reject();
    require(wait_for([&] { return !visible_dialog("emojiStatusDurationModal"); }),
        "Closed parent left active duration window");
    require(actions.service->emoji_status().revision == expected_revision, "Closed parent wrote status");
    page = open_ready(actions);
    button(page, "liveEmojiStatusClear")->click();
    require(wait_for([&] { return !page || !page->isVisible(); }), "Final timed status clear failed");
    const auto final_status = actions.service->emoji_status();
    require(final_status.ok && final_status.revision == 10 && !final_status.document,
        "Final timed status state differs");
    const auto source_catalog = actions.service->emoji_status_catalog("u_alice");
    require(source_catalog.ok && source_catalog.lists.colored.size() == 9
        && source_catalog.lists.defaults == source_catalog.lists.colored,
        "Configured real source catalogue missing");
    const auto& colored = source_catalog.lists.colored;
    const auto open_catalog = [&] {
        page = open_ready(actions);
        button(page, "liveEmojiStatusChooseDocument")->click();
        picker = visible_dialog("emojiStatusCatalogModal");
        require(picker, "Source status catalogue missing");
    };
    const auto featured_ids = [&] {
        std::vector<std::string> ids;
        if (picker) {
            for (auto* cell : picker->findChildren<QPushButton*>()) {
                if (cell->property("statusFeatured").toBool()) {
                    ids.push_back(cell->property("stickerId").toString().toStdString());
                }
            }
        }
        return ids;
    };
    const auto panel_revision = [&] {
        if (picker) {
            for (auto* widget : picker->findChildren<QWidget*>()) {
                const auto revision = widget->property("emojiStatusCatalogRevision");
                if (revision.isValid()) {
                    return revision.toInt();
                }
            }
        }
        return -1;
    };
    const auto capture_source = [&](const QString& name) {
        require(wait_for([&] {
            bool found = false;
            if (!picker) {
                return false;
            }
            for (auto* cell : picker->findChildren<QPushButton*>()) {
                if (cell->property("statusFeatured").toBool() && cell->isVisible()) {
                    found = true;
                    if (!cell->property("stickerLoaded").toBool()) {
                        return false;
                    }
                }
            }
            return found;
        }), "Source catalogue capture has undecoded visible documents");
        capture(actions, name);
    };
    open_catalog();
    std::vector<std::string> expected_featured;
    for (std::size_t index = 0; index < 7; ++index) {
        expected_featured.push_back(colored[index].id);
    }
    expected_featured.insert(expected_featured.end(), {items[0].id, items[1].id,
        colored[7].id, colored[8].id});
    require(wait_for([&] { return featured_ids() == expected_featured; }),
        "Source order must cap Colored at seven, merge own Recent and Default without duplicates");
    const auto source_row_ready = [&](const char* phase) {
        std::array<QPushButton*, 8> row{};
        bool ready = picker && featured_ids() == expected_featured;
        if (picker) {
            for (auto* candidate : picker->findChildren<QPushButton*>()) {
                if (!candidate->isVisible()) {
                    continue;
                }
                if (candidate->objectName() == "emojiStatusCatalogClear") {
                    if (row[0]) {
                        ready = false;
                    }
                    row[0] = candidate;
                }
                if (!candidate->property("statusFeatured").toBool()) {
                    continue;
                }
                for (std::size_t index = 0; index < 7; ++index) {
                    if (candidate->property("stickerId").toString() == QString::fromStdString(colored[index].id)) {
                        if (row[index + 1]) {
                            ready = false;
                        }
                        row[index + 1] = candidate;
                    }
                }
            }
        }
        for (std::size_t index = 0; index < row.size(); ++index) {
            auto* cell = row[index];
            if (!cell || !row[0]) {
                ready = false;
                continue;
            }
            const auto geometry = cell->geometry();
            ready = ready && cell->isEnabled() && !geometry.isEmpty()
                && cell->parentWidget() == row[0]->parentWidget()
                && geometry.top() == row[0]->geometry().top()
                && geometry.height() == row[0]->height()
                && geometry.right() < cell->parentWidget()->width();
            if (index) {
                ready = ready && row[index - 1]
                    && geometry.left() > row[index - 1]->geometry().right();
            }
        }
        if (phase) {
            std::cout << "[source-row-layout] phase=" << phase << " ready=" << ready << " rects=";
            for (const auto* cell : row) {
                const auto geometry = cell ? cell->geometry() : QRect();
                std::cout << geometry.x() << ':' << geometry.y() << ':'
                    << geometry.width() << ':' << geometry.height() << ';';
            }
            std::cout << std::endl;
        }
        return ready;
    };
    source_row_ready("initial");
    QElapsedTimer source_layout_timer;
    source_layout_timer.start();
    require(wait_for([&] { return source_row_ready(nullptr); }),
        "Clear must precede the seven Colored cells in the first row");
    require(source_row_ready("settled"), "Source row changed after layout readiness");
    std::cout << "[source-row-layout] elapsed_ms=" << source_layout_timer.elapsed() << std::endl;
    capture_source("document-status-source-order");
    transport::ControlPlaneClient owner_device;
    require(owner_device.connect("127.0.0.1", actions.port)
        && owner_device.login("alice", "alice_pw", "status-native-second-owner").ok,
        "Second owner device login failed");
    require(owner_device.emoji_status(backend::EmojiStatusUpdate{{}, 0, 10, items.back().id}).ok,
        "Second owner device status update failed");
    require(wait_for([&] { return panel_revision() == 11 && recent_ids().contains(removed_id); }),
        "Open catalogue did not refresh its own-account Recent after a second-device update");
    capture_source("document-status-source-live");
    require(owner_device.emoji_status(backend::EmojiStatusUpdate{{}, 0, 11, {}}).ok,
        "Second owner clear failed");
    require(wait_for([&] { return panel_revision() == 12; }), "Open catalogue did not refresh own clear");
    remove_recent(false);
    require(wait_for([&] { return !recent_ids().contains(removed_id) && recent_ids().size() == 2; }),
        "Live Recent removal failed");
    require(actions.service->emoji_status().revision == 12, "Recent removal changed current status");
    picker->reject();
    page->reject();
    page = open_ready(actions);
    choose_document(page, colored.front(), actions, false, QStringLiteral("Default status symbols"));
    button(page, "liveEmojiStatusSave")->click();
    require(wait_for([&] { return !page || !page->isVisible(); }), "Colored status save failed");
    require(actions.service->emoji_status().revision == 13, "Colored status revision differs");
    const auto clear_from_catalog = [&](int revision) {
        open_catalog();
        require(wait_for([&] { return panel_revision() == revision - 1; }), "Clear source did not load");
        capture_source("document-status-source-clear-" + QString::number(revision));
        button(picker, "emojiStatusCatalogClear")->click();
        require(wait_for([&] { return !page || !page->isVisible(); }), "Actual source Clear did not save");
        const auto cleared = actions.service->emoji_status();
        require(cleared.ok && cleared.revision == revision && !cleared.document,
            "Actual source Clear retained current document");
    };
    clear_from_catalog(14);
    require(owner_device.emoji_status(backend::EmojiStatusUpdate{{}, 0, 14, items.back().id}).ok,
        "Current-only status setup failed");
    open_catalog();
    require(wait_for([&] { return panel_revision() == 15 && recent_ids().contains(removed_id); }),
        "Current-only Recent did not load");
    remove_recent(false);
    require(wait_for([&] {
        const auto ids = featured_ids();
        return !recent_ids().contains(removed_id) && !ids.empty() && ids.back() == items.back().id;
    }), "Active current absent from all source lists was not appended");
    require(actions.service->emoji_status().revision == 15, "Removing current from history cleared status");
    capture_source("document-status-source-current");
    picker->reject();
    page->reject();
    clear_from_catalog(16);
    QPointer<QWidget> primary;
    QPointer<QWidget> primary_drawer;
    const auto find_primary = []() -> QWidget* {
        for (auto* widget : QApplication::allWidgets()) {
            if (widget->property("emojiStatusPrimary").toBool() && widget->isVisible()
                    && !widget->property("emojiStatusPrimaryClosed").toBool()) {
                return widget;
            }
        }
        return nullptr;
    };
    int generic_count = 0;
    const auto open_primary = [&] {
        const auto drawer_settled = [&] {
            for (auto* animation : actions.host->findChildren<QVariantAnimation*>("drawerSlideAnimation")) {
                if (animation->state() == QAbstractAnimation::Running) {
                    return false;
                }
            }
            return true;
        };
        require(wait_for(drawer_settled), "Previous primary drawer transition did not settle");
        if (!primary_drawer || !primary_drawer->isVisible()) {
            primary_drawer = actions.open_drawer();
        }
        require(wait_for([&] {
            return drawer_settled() && primary_drawer && primary_drawer->isVisible()
                && primary_drawer->findChild<QLabel*>("drawerStatus");
        }), "Actual primary drawer did not settle");
        click_widget(primary_drawer->findChild<QLabel*>("drawerStatus"));
        require(wait_for([&] {
            primary = find_primary();
            if (!primary) {
                return false;
            }
            int decoded = 0;
            for (auto* cell : primary->findChildren<QPushButton*>()) {
                if (cell->property("statusFeatured").toBool()) {
                    if (!cell->property("stickerLoaded").toBool()) {
                        return false;
                    }
                    ++decoded;
                }
            }
            auto* catalog = primary->findChild<QWidget*>("nativeStickerCatalog");
            if (!catalog) {
                return false;
            }
            generic_count = catalog->property("emojiStatusGenericEffectCount").toInt();
            return decoded == 11 && (!generic_count || catalog->property("emojiStatusGenericEffectLoaded").toBool());
        }), "Actual primary source Mode did not load eleven decoded documents");
        require(!visible_dialog("projectEmojiStatus") && !visible_dialog("emojiStatusCatalogModal"),
            "Actual primary opened the legacy editor or centred chooser");
    };
    const auto capture_primary = [&](const QString& name) {
        require(wait_for([&] {
            if (!primary) {
                return false;
            }
            for (auto* animation : primary->findChildren<QVariantAnimation*>()) {
                if ((animation->objectName() == "emojiPanelReveal"
                        || animation->objectName() == "emojiPanelOpacity")
                        && animation->state() == QAbstractAnimation::Running) {
                    return false;
                }
            }
            return true;
        }), "Primary source reveal did not settle");
        capture(actions, name);
    };
    const auto primary_cell = [&](const std::string& id) -> QPushButton* {
        require(primary, "Primary source is missing");
        for (auto* cell : primary->findChildren<QPushButton*>()) {
            if (cell->property("statusFeatured").toBool() && cell->property("stickerLoaded").toBool()
                    && cell->property("stickerId").toString() == QString::fromStdString(id)) {
                return cell;
            }
        }
        throw std::runtime_error("Primary source document is not decoded");
    };
    const auto primary_menu = [&](const std::string& id) -> QPointer<QMenu> {
        auto* cell = primary_cell(id);
        require(QMetaObject::invokeMethod(cell, "customContextMenuRequested", Qt::DirectConnection,
            Q_ARG(QPoint, QPoint(10, 10))), "Primary source context did not open");
        auto* menu = cell->findChild<QMenu*>("stickerCatalogMenu");
        require(menu, "Primary source context menu missing");
        return menu;
    };
    const auto primary_duration = [&](const std::string& id, int seconds) {
        const auto menu = primary_menu(id);
        auto* action = menu->findChild<QAction*>("stickerStatusDuration" + QString::number(seconds));
        require(action, "Primary source duration action missing");
        action->trigger();
        if (menu) {
            menu->close();
        }
    };
    open_primary();
    auto* name = primary_drawer->findChild<QLabel*>("drawerName");
    auto* anchor = primary_drawer->findChild<QLabel*>("drawerEmojiStatusDocument");
    require(name && anchor && anchor->isVisible() && anchor->parentWidget() == name->parentWidget()
        && std::abs(anchor->geometry().center().y() - name->geometry().center().y()) <= 1
        && anchor->x() > name->x(), "Primary origin is not the real name-side badge");
    const QRect owner(actions.host->mapToGlobal(QPoint()), actions.host->size());
    const auto anchor_global = anchor->mapToGlobal(QPoint());
    const int source_left = std::clamp(anchor_global.x() + anchor->width() * 3 - 365,
        owner.left(), std::max(owner.left(), owner.right() + 1 - 365)) + 10;
    require(primary->width() == 345 && primary->mapToGlobal(QPoint()).x() == source_left
        && primary->mapToGlobal(QPoint()).y() > anchor_global.y()
        && primary->mapToGlobal(QPoint()).y() < anchor_global.y() + 45,
        "Primary is not positioned by the pinned badge-relative source formula");
    capture_primary("document-status-primary-open");
    click_widget(anchor);
    require(wait_for([&] { return !primary || !primary->isVisible(); }), "Same badge did not toggle primary closed");
    require(actions.service->emoji_status().revision == 16, "Primary toggle wrote a status");
    open_primary();
    {
        const auto menu = primary_menu(colored.front().id);
        auto* view = menu->findChild<QAction*>("stickerCatalogSet");
        require(view, "Primary View Emoji Set action missing");
        view->trigger();
        std::cout << "[primary-menu] retired_after_view_set=" << !menu << std::endl;
        if (menu) {
            menu->close();
        }
        QPointer<QDialog> set;
        require(wait_for([&] {
            set = visible_dialog("stickerSetModal");
            return bool(set);
        }), "Primary actual set child did not open");
        require(wait_for([&] {
            std::set<QString> decoded;
            if (set) {
                for (auto* cell : set->findChildren<QPushButton*>()) {
                    if (cell->property("stickerLoaded").toBool()) {
                        decoded.insert(cell->property("stickerId").toString());
                    }
                }
            }
            return decoded.size() == 9;
        }), "Primary set child lost source ownership or real media");
        capture(actions, "document-status-primary-set");
        set->reject();
        require(actions.service->emoji_status().revision == 16, "Set child cancel wrote a status");
    }
    open_primary();
    const auto flight = [&]() -> QWidget* {
        for (auto* widget : actions.host->findChildren<QWidget*>("nativeEmojiStatusFlight")) {
            if (widget->isVisible()) {
                return widget;
            }
        }
        return nullptr;
    };
    auto* chosen_cell = primary_cell(colored[1].id);
    auto chosen_size = QSize(colored[1].document.width, colored[1].document.height);
    chosen_size.scale((chosen_cell->size() - QSize(6, 6)).boundedTo(QSize(28, 28)), Qt::KeepAspectRatio);
    const QRect chosen_origin(chosen_cell->mapToGlobal(QPoint(
        (chosen_cell->width() - chosen_size.width()) / 2,
        (chosen_cell->height() - chosen_size.height()) / 2)), chosen_size);
    chosen_cell->click();
    require(wait_for([&] { return flight(); }), "Actual selected status frame did not start flying");
    const QPointer<QWidget> moving(flight());
    const QPointer<QVariantAnimation> motion(moving->findChild<QVariantAnimation*>("emojiStatusFlightMotion"));
    require(motion && motion->duration() == 300 && moving->testAttribute(Qt::WA_TransparentForMouseEvents)
        && moving->property("emojiStatusFlightOriginGlobal").toRect() == chosen_origin,
        "Flight lost actual rendered cell origin, input transparency or source300ms duration");
    const auto chosen_frame = qvariant_cast<QImage>(moving->property("emojiStatusFlightImage"));
    require(!chosen_frame.isNull(), "Flight does not use a real decoded image");
    motion->pause();
    motion->setCurrentTime(0);
    require(moving->property("emojiStatusFlightFrameRect").toRect()
        == QRect(actions.host->mapFromGlobal(chosen_origin.topLeft()), chosen_origin.size()),
        "Flight initial frame differs from its actual rendered source");
    capture(actions, "document-status-flight-start");
    motion->setCurrentTime(150);
    const auto halfway = moving->property("emojiStatusFlightFrameRect").toRect();
    const auto target = moving->property("emojiStatusFlightTargetRect").toRect();
    auto* live_badge = primary_drawer->findChild<QWidget*>("drawerEmojiStatusDocument");
    require(live_badge, "Actual flight badge is missing");
    const QRect expected_target(moving->mapFromGlobal(live_badge->mapToGlobal(live_badge->rect().center()))
        - QPoint(7, 7), QSize(16, 16));
    std::cout << "[status-flight-target] actual=" << target.x() << ',' << target.y()
        << " expected=" << expected_target.x() << ',' << expected_target.y()
        << " badge=" << live_badge->width() << 'x' << live_badge->height() << std::endl;
    require(target == expected_target, "Flight target is not the actual name-side badge");
    const auto from = actions.host->mapFromGlobal(chosen_origin.topLeft());
    require(halfway.x() == qRound((from.x() + target.x()) / 2.)
        && halfway.width() == qRound((chosen_size.width() + 16) / 2.)
        && halfway.y() < std::min(from.y(), target.y()),
        "Flight midpoint is not the source parabolic position and interpolated size");
    capture(actions, "document-status-flight-midpoint");
    motion->resume();
    require(wait_for([&] { return !flight(); }), "Completed status flight left a visible overlay");
    start_emoji_status_flight(actions.host, live_badge, chosen_frame, chosen_origin, [] { return false; });
    require(!flight(), "Retired status context started decorative motion");
    start_emoji_status_flight(actions.host, live_badge, {}, chosen_origin, [] { return true; });
    require(!flight(), "Empty status frame started decorative motion");
    auto* transient_badge = new QWidget(actions.host);
    transient_badge->setGeometry(live_badge->geometry());
    transient_badge->show();
    start_emoji_status_flight(actions.host, transient_badge, chosen_frame, chosen_origin, [] { return true; });
    require(flight(), "Real-frame lifetime probe did not start");
    delete transient_badge;
    require(wait_for([&] { return !flight(); }), "Destroyed flight target left private motion visible");
    bool flight_current = true;
    start_emoji_status_flight(actions.host, live_badge, chosen_frame, chosen_origin,
        [&] { return flight_current; });
    require(flight(), "Current real-frame scope probe did not start");
    flight_current = false;
    require(wait_for([&] { return !flight(); }), "Retired in-flight account context left private motion visible");
    require(wait_for([&] {
        const auto* message = primary ? primary->findChild<QLabel*>("stickerCatalogState") : nullptr;
        return message && message->isVisible() && message->text().contains("could not");
    }), "Direct primary persistence failure is not visible");
    require(primary->isVisible() && actions.service->emoji_status().revision == 16,
        "Failed direct selection closed its source or changed current status");
    capture_primary("document-status-primary-error");
    primary_cell(colored[1].id)->click();
    require(wait_for([&] { return flight(); }), "Successful retry did not start its real frame flight");
    const QPointer<QWidget> retry_flight(flight());
    const QPointer<QVariantAnimation> retry_motion(
        retry_flight->findChild<QVariantAnimation*>("emojiStatusFlightMotion"));
    require(retry_motion && retry_motion->duration() == 300, "Retry changed the source flight clock");
    retry_motion->pause();
    retry_motion->setCurrentTime(150);
    require(wait_for([&] { return !primary || !primary->isVisible(); }), "Direct primary retry did not close source");
    const auto direct = actions.service->emoji_status();
    require(direct.ok && direct.revision == 17 && direct.document && direct.document->id == colored[1].id
        && direct.expires_at_ms == 0, "Ordinary primary choice did not directly save permanent status");
    verify_badge(primary_drawer->findChild<QWidget*>("drawerEmojiStatusDocument"), colored[1]);
    capture(actions, "document-status-effect-center");
    require(retry_flight->property("emojiStatusCanonicalFrameUsed").toBool()
        && retry_flight->property("emojiStatusCanonicalDocumentId").toString() == QString::fromStdString(colored[1].id),
        "Flight crossfade did not use the actual chosen canonical badge frame");
    retry_motion->resume();
    require(wait_for([&] {
        return retry_flight && retry_flight->property("emojiStatusEffectPhase").toBool()
            && (!generic_count || retry_flight->property("emojiStatusGenericEffectLoaded").toBool());
    }), "Actual generic or seven-copy continuation did not start");
    const QPointer<QVariantAnimation> effect_motion(
        retry_flight->findChild<QVariantAnimation*>("emojiStatusEffectMotion"));
    require(effect_motion && effect_motion->duration() == 1400, "Mini-copy continuation lost source1400ms clock");
    effect_motion->pause();
    effect_motion->setCurrentTime(100);
    capture(actions, "document-status-effect-continuation");
    auto* effect_badge = primary_drawer->findChild<QWidget*>("drawerEmojiStatusDocument");
    require(effect_badge && retry_flight->property("emojiStatusMiniCopyCount").toInt() == 7
        && retry_flight->property("emojiStatusVisibleMiniCopies").toInt() == 7,
        "Continuation did not paint seven actual custom-frame copies");
    const QRect effect_area(retry_flight->mapFromGlobal(effect_badge->mapToGlobal(QPoint()))
        + QPoint((effect_badge->width() - 64) / 2, (effect_badge->height() - 64) / 2), QSize(64, 64));
    require(retry_flight->property("emojiStatusGenericEffectRect").toRect() == effect_area,
        "Generic effect does not use source64px badge-relative geometry");
    if (generic_count) {
        require(!retry_flight->property("emojiStatusGenericEffectId").toString().isEmpty()
            && retry_flight->property("emojiStatusGenericEffectLoaded").toBool()
            && retry_flight->property("emojiStatusGenericEffectError").toString().isEmpty(),
            "Configured generic media was replaced by a fabricated effect");
        std::cout << "[status-effects-media] id="
            << retry_flight->property("emojiStatusGenericEffectId").toString().toStdString() << std::endl;
    } else {
        require(retry_flight->property("emojiStatusGenericEffectId").toString().isEmpty(),
            "Absent generic metadata invented an effect document");
    }
    bool generic_still_playing = false;
    if (generic_count) {
        auto* player = dynamic_cast<animation::StickerPlayback*>(
            retry_flight->findChild<QObject*>("emojiStatusGenericEffectPlayback"));
        const auto effect_catalog = actions.service->emoji_status_catalog("u_alice");
        require(player && effect_catalog.ok && effect_catalog.lists.generic_effects.size() == 1,
            "Actual effect player and authoritative metadata are missing");
        const auto& document = effect_catalog.lists.generic_effects.front();
        const int side = std::clamp(qRound(64 * retry_flight->devicePixelRatioF()), 1, 512);
        const animation::StickerPlaybackItem played{document.id, document.attachment_id,
            document.mime_type, document.document, QSize(side, side)};
        generic_still_playing = !player->terminal(played);
    }
    effect_motion->resume();
    effect_motion->setCurrentTime(1400);
    if (generic_still_playing) {
        require(retry_flight && retry_flight->isVisible(), "Mini-copy clock truncated the real generic clip");
    }
    require(wait_for([&] { return !flight(); }), "Successful retry flight did not retire");
    capture(actions, "document-status-primary-saved");
    const auto primary_clear = [&](int revision) {
        open_primary();
        capture_primary("document-status-primary-clear-" + QString::number(revision));
        start_emoji_status_flight(actions.host, primary_drawer->findChild<QWidget*>("drawerEmojiStatusDocument"),
            chosen_frame, chosen_origin, [] { return true; });
        require(flight(), "Clear retirement probe did not start from the real decoded frame");
        button(primary, "emojiStatusCatalogClear")->click();
        require(!flight(), "Actual Clear did not immediately dismiss a preceding document flight");
        require(wait_for([&] { return !primary || !primary->isVisible(); }), "Primary Clear did not close source");
        const auto cleared = actions.service->emoji_status();
        require(cleared.ok && cleared.revision == revision && !cleared.document && cleared.text.empty(),
            "Primary Clear did not commit the exact canonical state");
        require(!flight(), "Clear revived a previous document flight");
    };
    primary_clear(18);
    open_primary();
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(primary, &escape);
    require(wait_for([&] { return !primary || !primary->isVisible(); }), "Primary Escape did not dismiss source");
    open_primary();
    click_widget(actions.host);
    require(wait_for([&] { return !primary || !primary->isVisible(); }), "Primary outside press did not dismiss");
    require(primary_drawer && primary_drawer->isVisible() && actions.service->emoji_status().revision == 18,
        "Primary dismissal closed the drawer or wrote a status");
    open_primary();
    QSettings motion_settings;
    const auto motion_key = native_animation_settings_prefix() + "emoji_status";
    const auto original_motion = motion_settings.value(motion_key);
    motion_settings.setValue(motion_key, false);
    native_animation_reload();
    primary_duration(colored[2].id, 3600);
    require(wait_for([&] { return !primary || !primary->isVisible(); }), "Primary preset did not save directly");
    const auto primary_preset = actions.service->emoji_status();
    const auto preset_remaining = primary_preset.expires_at_ms - QDateTime::currentMSecsSinceEpoch();
    require(primary_preset.revision == 19 && primary_preset.document
        && primary_preset.document->id == colored[2].id && preset_remaining > 3590000
        && preset_remaining <= 3600000, "Primary preset identity/duration differs");
    require(!flight(), "Disabled EmojiStatus policy still created flight motion");
    if (original_motion.isValid()) {
        motion_settings.setValue(motion_key, original_motion);
    } else {
        motion_settings.remove(motion_key);
    }
    native_animation_reload();
    verify_badge(primary_drawer->findChild<QWidget*>("drawerEmojiStatusDocument"), colored[2]);
    capture(actions, "document-status-primary-preset");
    const auto open_primary_custom = [&] {
        open_primary();
        primary_duration(colored.front().id, -1);
        QPointer<QDialog> child;
        require(wait_for([&] {
            child = visible_dialog("emojiStatusDurationModal");
            return child && (!primary || !primary->isVisible());
        }), "Independent primary Custom did not outlive the hidden source");
        if (primary) {
            primary->deleteLater();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }
        require(!primary, "Primary destruction test did not retire its actual selector");
        return child;
    };
    auto primary_custom = open_primary_custom();
    capture(actions, "document-status-primary-custom-cancel");
    button(primary_custom, "emojiStatusDurationCancel")->click();
    require(actions.service->emoji_status().revision == 19, "Primary Custom cancel wrote a status");
    primary_custom = open_primary_custom();
    actions.select_two_hours(primary_custom);
    capture(actions, "document-status-primary-custom");
    button(primary_custom, "emojiStatusDurationSave")->click();
    require(wait_for([&] { return !primary_custom || !primary_custom->isVisible(); }),
        "Primary Custom could not save after selector destruction");
    const auto primary_custom_saved = actions.service->emoji_status();
    const auto primary_custom_remaining = primary_custom_saved.expires_at_ms - QDateTime::currentMSecsSinceEpoch();
    require(primary_custom_saved.revision == 20 && primary_custom_saved.document
        && primary_custom_saved.document->id == colored.front().id && primary_custom_remaining > 7190000
        && primary_custom_remaining <= 7200000, "Primary Custom exact state differs");
    if (!primary_drawer || !primary_drawer->isVisible()) {
        primary_drawer = actions.open_drawer();
    }
    verify_badge(primary_drawer->findChild<QWidget*>("drawerEmojiStatusDocument"), colored.front());
    capture(actions, "document-status-primary-custom-saved");
    require(!flight(), "Custom after selector destruction revived its obsolete flight");
    primary_clear(21);
    open_primary();
    require(bool(actions.retire_primary_scope), "Actual primary scope-retirement hook missing");
    primary_cell(colored[3].id)->click();
    actions.retire_primary_scope();
    require(wait_for([&] { return !primary || !primary->isVisible(); }), "Retired scope left a private primary visible");
    require(actions.service->emoji_status().revision == 21, "Late retired-scope source choice wrote status");
    require(!flight(), "Retired scope left private status flight visible");
    std::cout << "[status-flight] actual-origin source300ms parabolic-midpoint target-retirement policy-no-motion-save passed"
              << std::endl;
    capture(actions, "document-status-primary-retired");
    open_primary();
    primary_duration(colored[4].id, -1);
    QPointer<QDialog> live_custom;
    require(wait_for([&] {
        live_custom = visible_dialog("emojiStatusDurationModal");
        return live_custom && primary && !primary->isVisible();
    }), "Live Custom continuation lost its actual weak selector");
    actions.select_two_hours(live_custom);
    button(live_custom, "emojiStatusDurationSave")->click();
    require(wait_for([&] { return !live_custom || !live_custom->isVisible(); }), "Live Custom did not save");
    const auto live_saved = actions.service->emoji_status();
    require(live_saved.revision == 22 && live_saved.document && live_saved.document->id == colored[4].id
        && live_saved.expires_at_ms - QDateTime::currentMSecsSinceEpoch() > 7190000,
        "Live Custom continuation changed its durable identity or duration");
    require(primary && wait_for([&] { return flight(); }), "Live Custom with a surviving selector did not animate");
    capture(actions, "document-status-effect-live-custom");
    primary_clear(23);
    open_primary();
    const auto set_menu = primary_menu(colored[5].id);
    auto* view_set = set_menu->findChild<QAction*>("stickerCatalogSet");
    require(view_set, "Live set continuation action missing");
    view_set->trigger();
    if (set_menu) {
        set_menu->close();
    }
    QPointer<QDialog> live_set;
    QPointer<QPushButton> set_choice;
    require(wait_for([&] {
        live_set = visible_dialog("stickerSetModal");
        if (live_set) {
            for (auto* cell : live_set->findChildren<QPushButton*>()) {
                if (cell->property("stickerLoaded").toBool()
                        && cell->property("stickerId").toString() == QString::fromStdString(colored[5].id)) {
                    set_choice = cell;
                    return true;
                }
            }
        }
        return false;
    }), "Live set continuation did not decode the real selected member");
    set_choice->click();
    require(wait_for([&] { return !live_set || !live_set->isVisible(); }), "Live set choice did not save directly");
    const auto set_saved = actions.service->emoji_status();
    require(set_saved.revision == 24 && set_saved.document && set_saved.document->id == colored[5].id
        && set_saved.expires_at_ms == 0, "Live set choice changed its canonical durable result");
    require(wait_for([&] { return flight(); }), "Live set choice lost its actual selected-frame continuation");
    capture(actions, "document-status-effect-live-set");
    primary_clear(25);
    require(actions.service->emoji_status().revision == 25 && !flight(), "Final effect Clear did not retire cleanly");
    std::cout << "[status-effects] generic=" << generic_count
        << " canonical seven-copies live-custom22 set24 clear25 passed" << std::endl;
    const auto inventory = actions.service->emoji_status_catalog("u_alice");
    require(inventory.ok, "Final owned inventory catalogue could not be read");
    if (!inventory.collectibles.empty()) {
        require(inventory.collectibles.size() == 3 && inventory.collectibles_revision == 1,
            "Owned inventory fixture identity or revision changed");
        open_primary();
        auto* catalog = primary->findChild<QWidget*>("nativeStickerCatalog");
        require(catalog && catalog->property("emojiStatusCollectibleCount").toInt() == 3
            && catalog->property("emojiStatusCollectibleRevision").toULongLong() == 1,
            "Actual primary lost its authoritative private inventory");
        button(primary, "emojiStatusCollectiblesTab")->click();
        require(wait_for([&] {
            const auto cells = primary->findChildren<QPushButton*>("emojiStatusCollectibleItem");
            return cells.size() == 3 && std::all_of(cells.begin(), cells.end(), [](auto* cell) {
                return cell->isVisible() && cell->property("stickerLoaded").toBool();
            });
        }), "Owned model previews did not decode through the actual scoped player");
        const auto cells = primary->findChildren<QPushButton*>("emojiStatusCollectibleItem");
        auto* clear_cell = button(primary, "emojiStatusCatalogClear");
        require(cells[0]->width() == clear_cell->width()
            && cells[0]->mapToGlobal(QPoint()).x() == clear_cell->mapToGlobal(QPoint()).x()
            && cells[1]->mapToGlobal(QPoint()).x() == primary_cell(colored[0].id)->mapToGlobal(QPoint()).x()
            && cells[2]->mapToGlobal(QPoint()).x() == primary_cell(colored[1].id)->mapToGlobal(QPoint()).x(),
            "Sparse owned inventory lost the source eight-column cell alignment");
        for (int index = 0; index != 3; ++index) {
            const auto& item = inventory.collectibles[index];
            require(cells[index]->isEnabled() && !cells[index]->property("emojiStatusCollectiblePreview").toBool()
                && cells[index]->property("emojiStatusCollectibleId").toString() == QString::fromStdString(item.id)
                && cells[index]->property("stickerId").toString() == QString::fromStdString(item.model.id)
                && cells[index]->accessibleName().contains(QString::fromStdString(item.title)),
                "Owned identity/title or actual selection availability changed");
        }
        require(cells[0]->property("stickerId") == cells[1]->property("stickerId")
            && cells[0]->property("emojiStatusCollectibleId") != cells[1]->property("emojiStatusCollectibleId"),
            "Two owned collectibles sharing a model collapsed into one identity");
        require(actions.service->emoji_status().revision == 25 && primary->isVisible() && !flight(),
            "Read-only owned preview issued an unsupported status write");
        capture_primary("document-status-owned-collectibles");
        auto* search = primary->findChild<QTextEdit*>("stickerPanelSearch");
        require(search, "Actual owned inventory search missing");
        search->setPlainText(QString::fromStdString(inventory.collectibles[0].slug));
        require(wait_for([&] {
            const auto results = primary->findChildren<QPushButton*>("emojiStatusCollectibleItem");
            const auto* message = catalog->findChild<QLabel*>("stickerCatalogState");
            return results.size() == 1 && results.front()->property("stickerLoaded").toBool()
                && results.front()->property("emojiStatusCollectibleId").toString()
                    == QString::fromStdString(inventory.collectibles[0].id)
                && message && !message->isVisible();
        }), "Owned search did not filter by real slug or retained a false empty state");
        capture_primary("document-status-owned-search");
        search->setPlainText("owned-inventory-no-matching-record");
        require(wait_for([&] {
            const auto* message = catalog->findChild<QLabel*>("stickerCatalogState");
            return catalog->property("emojiStatusCollectibleCount").toInt() == 0
                && catalog->property("emojiStatusCollectibleRevision").toULongLong() == 1
                && primary->findChildren<QPushButton*>("emojiStatusCollectibleItem").empty()
                && message && message->isVisible() && message->text().contains("No stickers found");
        }), "Unrelated search leaked owned preview rows or hid the honest empty state");
        capture_primary("document-status-owned-search-empty");
        search->setPlainText({});
        require(wait_for([&] {
            return catalog->property("emojiStatusCollectibleCount").toInt() == 3
                && primary->findChildren<QPushButton*>("emojiStatusCollectibleItem").size() == 3;
        }) && actions.service->emoji_status().revision == 25,
            "Cleared owned search did not restore inventory without a status write");
        QApplication::sendEvent(primary, &escape);
        require(wait_for([&] { return !primary || !primary->isVisible(); }),
            "Owned preview did not retire with its actual selector");
        std::cout << "[owned-collectibles] browse=3 shared-model=2 revision=1 writes=0" << std::endl;
    }
    actions.close_drawer();
    owner_device.disconnect();
    peer.disconnect();
}

} // namespace telegram_like::client::app_desktop
