#include "app_desktop/tests/real_sticker_workflow.h"

#include "app_desktop/desktop_chat_export.h"
#include "app_desktop/bubble_list_view.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/emoji/native_sticker_panel.h"
#include "backend/chat_backend.h"
#include <QAction>
#include <QApplication>
#include <QCryptographicHash>
#include <QDialog>
#include <QDir>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMessageAuthenticationCode>
#include <QPointer>
#include <QPushButton>
#include <QTabBar>
#include <QThread>
#include <QTimer>
#include <algorithm>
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

bool wait_for(const std::function<bool()>& condition) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!condition() && elapsed.elapsed() < 8000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return condition();
}

QString fixture_factor(const QByteArray& secret, qint64 unix_seconds) {
    QByteArray key;
    unsigned int bucket = 0;
    int bits = 0;
    for (const auto character : secret.toUpper()) {
        if (character == '=') {
            break;
        }
        const int value = character >= 'A' && character <= 'Z' ? character - 'A'
            : character >= '2' && character <= '7' ? character - '2' + 26 : -1;
        require(value >= 0, "the fixture TOTP secret is not valid base32");
        bucket = (bucket << 5) | static_cast<unsigned int>(value);
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            key.append(static_cast<char>((bucket >> bits) & 255));
            bucket &= (1u << bits) - 1;
        }
    }
    require(!key.isEmpty(), "the fixture TOTP secret is empty");
    QByteArray counter(8, '\0');
    auto step = static_cast<quint64>(unix_seconds / 30);
    for (int index = 7; index >= 0; --index) {
        counter[index] = static_cast<char>(step & 255);
        step >>= 8;
    }
    const auto digest = QMessageAuthenticationCode::hash(counter, key, QCryptographicHash::Sha1);
    require(digest.size() == 20, "the fixture TOTP hash could not be computed");
    const auto offset = static_cast<unsigned char>(digest.back()) & 15;
    quint32 number = static_cast<unsigned char>(digest[offset]) & 127;
    for (int index = 1; index < 4; ++index) {
        number = (number << 8) | static_cast<unsigned char>(digest[offset + index]);
    }
    return QString::number(number % 1000000).rightJustified(6, '0');
}

std::string current_fixture_factor(const std::string& fallback) {
    const auto secret = qgetenv("TELEGRAM_WORKFLOW_FACTOR_SECRET");
    return secret.isEmpty() ? fallback : fixture_factor(secret, QDateTime::currentSecsSinceEpoch()).toStdString();
}

void refresh_fixture_factor() {
    if (qgetenv("TELEGRAM_WORKFLOW_FACTOR_SECRET").isEmpty()) {
        return;
    }
    require(fixture_factor("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", 59) == "287082",
        "the fixture TOTP calculation did not match its independent reference vector");
    const auto refresh = [] {
        const auto code = current_fixture_factor({});
        qputenv("TELEGRAM_WORKFLOW_FACTOR", QByteArray::fromStdString(code));
    };
    refresh();
    if (!qApp->findChild<QTimer*>("workflowFactorRefresh")) {
        auto* timer = new QTimer(qApp);
        timer->setObjectName("workflowFactorRefresh");
        timer->setInterval(5000);
        QObject::connect(timer, &QTimer::timeout, qApp, refresh);
        timer->start();
    }
}
}

void run_real_sticker_workflow(const RealStickerWorkflow& actions) {
    refresh_fixture_factor();
    QPointer<NativeEmojiPanel> panel;
    const auto open = [&] {
        panel = actions.open_selector();
        require(panel, "the real sticker selector did not open");
        panel->setHoverEnabled(false);
        panel->resize(345, 320);
        auto* tabs = panel->findChild<QTabBar*>("emojiPanelTabs");
        require(tabs, "the real sticker selector tabs were missing");
        tabs->setCurrentIndex(1);
    };
    open();
    auto* stickers = panel->findChild<QWidget*>("nativeStickerCatalog");
    auto* search = panel->findChild<NativeTaggedTextEdit*>("stickerPanelSearch");
    require(stickers && search, "the real sticker selector controls were missing");
    const auto cells = [&] { return stickers->findChildren<QPushButton*>("stickerCatalogItem"); };
    const auto loaded = [&] { return cells().size() == 1 && cells().front()->property("stickerLoaded").toBool(); };
    const auto menu_for = [&](QPushButton* cell) {
        QMetaObject::invokeMethod(cell, "customContextMenuRequested", Qt::DirectConnection,
            Q_ARG(QPoint, QPoint(10, 10)));
        auto* menu = cell->findChild<QMenu*>("stickerCatalogMenu");
        require(menu, "the real sticker context menu did not open");
        return QPointer<QMenu>(menu);
    };
    search->setPlainText("Desktop sticker library");
    require(wait_for(loaded), "the real sticker search result did not decode its WebP file");
    const auto identifier = cells().front()->property("stickerId").toString().toStdString();
    auto menu = menu_for(cells().front());
    auto* view_set = menu->findChild<QAction*>("stickerCatalogSet");
    require(view_set, "the real sticker context menu omitted View Pack");
    view_set->trigger();
    if (menu) {
        menu->close();
    }
    QPointer<QDialog> set_dialog;
    require(wait_for([&] {
        for (auto* widget : QApplication::allWidgets()) {
            if (widget->objectName() == "stickerSetModal" && widget->isVisible()) {
                set_dialog = qobject_cast<QDialog*>(widget);
            }
        }
        return bool(set_dialog);
    }), "View Pack did not open its real service dialog");
    auto* install = set_dialog->findChild<QPushButton*>("stickerSetInstall");
    require(install && wait_for([&] { return install->isEnabled(); }), "the real set could not be installed");
    install->click();
    require(wait_for([&] { return install->isEnabled() && install->text() == "Remove Stickers"; }),
        "the installed sticker set was not read back from the service");
    install->click();
    require(wait_for([&] { return install->isEnabled() && install->text() == "Add stickers"; }),
        "the removed sticker set remained installed");
    set_dialog->reject();
    open();
    require(wait_for(loaded), "the selector did not recover after its set dialog closed");
    menu = menu_for(cells().front());
    auto* favorite = menu->findChild<QAction*>("stickerCatalogFavorite");
    require(favorite, "the real sticker favorite action was missing");
    favorite->trigger();
    if (menu) {
        menu->close();
    }
    search->clear();
    require(wait_for(loaded), "the saved real sticker favorite was not rendered");
    require(panel->grab().save(QDir(actions.output_directory).filePath("real-sticker-library.png")),
        "the real sticker selector screenshot failed");
    auto observer = backend::make_backend("project");
    require(observer && observer->connect(actions.host, actions.port)
        && observer->login_with_two_factor(actions.username, actions.password,
            "desktop-sticker-second-device", current_fixture_factor(actions.two_factor_code)).ok,
        "the second sticker device could not sign in");
    const auto saved = observer->sticker_catalog_query({actions.actor, {}, {}, {}, 1});
    require(saved.state == media::StickerCatalogState::Ready
        && observer->sticker_catalog_action({actions.actor, saved.scope, identifier, saved.revision,
            media::StickerActionKind::SetFavorite, false}).status == media::StickerActionStatus::Applied,
        "the second device could not remove the sticker favorite");
    auto* state = stickers->findChild<QLabel*>("stickerCatalogState");
    require(state && wait_for([&] {
        return cells().empty() && state->isVisible() && state->text() == "No stickers found";
    }), "the open sticker selector did not refresh the second device's removal");
    search->setPlainText("Desktop sticker library");
    require(wait_for(loaded), "the real sticker search did not recover after favorite removal");
    const auto expected = actions.service->fetch_attachment(identifier);
    require(expected.ok, "the selected real sticker file became unavailable");
    cells().front()->click();
    require(wait_for([&] { return actions.uploads_idle() && !actions.uploaded_attachment().empty(); }),
        "clicking the real sticker did not send its document to the service");
    const auto uploaded = actions.service->fetch_attachment(actions.uploaded_attachment());
    require(uploaded.ok && uploaded.mime_type == "image/webp" && uploaded.content == expected.content,
        "the sent real sticker bytes changed during upload");
    const auto sent_history = actions.service->conversation_history_page(actions.peer, {}, 50);
    std::string sent_message_id;
    std::optional<media::DocumentMedia> sent_document;
    for (const auto& conversation : sent_history.conversations) {
        if (conversation.conversation_id != actions.peer) {
            continue;
        }
        for (const auto& message : conversation.messages) {
            if (message.attachment_id == actions.uploaded_attachment()) {
                sent_message_id = message.message_id;
                sent_document = message.document_media;
            }
        }
    }
    require(sent_history.ok && !sent_message_id.empty(), "the sent sticker history is unavailable");
    static_assert(BubbleMessageModel::DocumentAvailableRole == BubbleMessageModel::ChecklistMessageRole + 1);
    QPointer<BubbleListView> timeline;
    require(wait_for([&] {
        for (auto* widget : QApplication::allWidgets()) {
            auto* view = qobject_cast<BubbleListView*>(widget);
            if (!view || !view->isVisible()) {
                continue;
            }
            for (int row = 0; row < view->model()->rowCount(); ++row) {
                const auto index = view->model()->index(row, 0);
                if (index.data(BubbleMessageModel::MessageIdRole).toString().toStdString() != sent_message_id) {
                    continue;
                }
                timeline = view;
                view->scrollTo(index);
                return index.data(BubbleMessageModel::StickerDocumentRole).toBool()
                    && index.data(BubbleMessageModel::StickerLoadedRole).toBool()
                    && !index.data(BubbleMessageModel::AnimatedDocumentRole).toBool()
                    && index.data(BubbleMessageModel::MediaDimensionsRole).toSize() == QSize(64, 64);
            }
        }
        return false;
    }), "the sent service sticker did not decode in the actual chat timeline");
    require(timeline && timeline->grab().save(QDir(actions.output_directory).filePath("real-sticker-timeline.png")),
        "the real sticker timeline screenshot failed");
    require(sent_document.has_value(), "the sent sticker lost its document attributes");
    DesktopChatStore signal_store;
    signal_store.set_account_scope("sticker-signal-lifetime-regression");
    signal_store.set_current_user(actions.actor);
    signal_store.apply_sync(sent_history);
    signal_store.set_selected_conversation(actions.peer);
    QPointer<BubbleListView> signal_view(new BubbleListView);
    signal_view->setStore(&signal_store, actions.actor);
    QObject::connect(signal_view->model(), &QAbstractItemModel::dataChanged, qApp, [signal_view] {
        delete signal_view.data();
    });
    QPixmap signal_frame(64, 64);
    signal_frame.fill(Qt::transparent);
    signal_view->set_sticker_frame(QString::fromStdString(sent_message_id),
        QString::fromStdString(actions.uploaded_attachment()), *sent_document, signal_frame);
    require(!signal_view, "the sticker data-change lifetime regression did not close its test view");
    for (const bool include_stickers : {true, false}) {
        ChatExportOptions options;
        options.destination = actions.output_directory;
        options.title = "Sticker export classification";
        options.html = false;
        options.json = true;
        options.media_mask = include_stickers ? exports::media::sticker : exports::media::photo;
        options.max_attachment_size = 8 * exports::mebibyte;
        const auto exported = export_chat_history(*actions.service, actions.peer, options, std::atomic_bool(false));
        require(exported.error.isEmpty() && !exported.directory.isEmpty(),
            "the real sticker history could not be exported");
        QFile manifest(QDir(exported.directory).filePath("result.json"));
        require(manifest.open(QIODevice::ReadOnly), "the sticker history export manifest is missing");
        bool found = false;
        for (const auto& value : QJsonDocument::fromJson(manifest.readAll()).object()["messages"].toArray()) {
            const auto message = value.toObject();
            const auto attachment = message["attachment"].toObject();
            if (message["id"].toString().toStdString() != sent_message_id) {
                continue;
            }
            found = true;
            const auto file = attachment["file"];
            require(include_stickers ? file.isString() && file.toString().endsWith(".webp") : file.isNull(),
                "the export selected a real sticker as a photo or omitted it from stickers");
            if (include_stickers) {
                QFile media_file(QDir(exported.directory).filePath(file.toString()));
                require(media_file.open(QIODevice::ReadOnly) && media_file.readAll().toStdString() == expected.content,
                    "the exported real sticker file differs from its service bytes");
            }
        }
        require(found, "the sent sticker is absent from the exported history");
    }
    const auto shared = actions.service->shared_media_page(actions.peer, "media", 0, 100);
    require(shared.ok && std::none_of(shared.entries.begin(), shared.entries.end(), [&](const auto& entry) {
        return entry.attachment_id == actions.uploaded_attachment() || entry.filename == "smile.webp";
    }), "a sent sticker leaked into the shared photos/videos directory");
    require(wait_for([&] {
        const auto recent = actions.service->sticker_catalog_query({actions.actor, {}, {}, {}, 2});
        return recent.state == media::StickerCatalogState::Ready
            && std::any_of(recent.groups.begin(), recent.groups.end(), [&](const auto& group) {
                return group.kind == media::StickerGroupKind::Recent && !group.items.empty()
                    && group.items.front().id == identifier;
            });
    }), "the queued sticker selection was not persisted in Recent");
    observer->disconnect();

    const auto animated_page = actions.service->sticker_catalog_query(
        {actions.actor, "Desktop animated stickers", {}, {}, 3});
    std::vector<media::StickerItem> animated_items;
    for (const auto& group : animated_page.groups) {
        animated_items.insert(animated_items.end(), group.items.begin(), group.items.end());
    }
    require(animated_page.state == media::StickerCatalogState::Ready && animated_items.size() == 2,
        "the real animated sticker fixture catalogue is incomplete");
    require(std::count_if(animated_items.begin(), animated_items.end(), [](const auto& item) {
        return item.mime_type == "application/x-tgsticker";
    }) == 1 && std::count_if(animated_items.begin(), animated_items.end(), [](const auto& item) {
        return item.mime_type == "video/webm";
    }) == 1, "the real fixture must cover both TGS and WebM sticker formats");
    for (const auto& item : animated_items) {
        panel = actions.open_selector();
        require(panel, "the animated service sticker selector did not open");
        panel->setHoverEnabled(false);
        panel->findChild<QTabBar*>("emojiPanelTabs")->setCurrentIndex(1);
        auto* animated_panel = panel->findChild<QWidget*>("nativeStickerCatalog");
        auto* animated_search = panel->findChild<NativeTaggedTextEdit*>("stickerPanelSearch");
        require(animated_panel && animated_search, "the animated sticker selector controls are missing");
        animated_search->setPlainText("Desktop animated stickers");
        QPointer<QPushButton> selected;
        require(wait_for([&] {
            for (auto* cell : animated_panel->findChildren<QPushButton*>("stickerCatalogItem")) {
                if (cell->property("stickerId").toString().toStdString() == item.id
                    && cell->property("stickerLoaded").toBool()) {
                    selected = cell;
                    return true;
                }
            }
            return false;
        }), "the service TGS/WebM sticker did not decode in the selector");
        const auto original = actions.service->fetch_attachment(item.attachment_id);
        std::set<std::string> previous_attachments;
        const auto previous_history = actions.service->conversation_history_page(actions.peer, {}, 50);
        require(previous_history.ok, "the animated sticker history baseline is unavailable");
        for (const auto& conversation : previous_history.conversations) {
            for (const auto& message : conversation.messages) {
                previous_attachments.insert(message.attachment_id);
            }
        }
        std::string attachment;
        selected->click();
        require(wait_for([&] {
            if (!actions.uploads_idle()) {
                return false;
            }
            const auto history = actions.service->conversation_history_page(actions.peer, {}, 50);
            if (!history.ok) {
                return false;
            }
            for (const auto& conversation : history.conversations) {
                if (conversation.conversation_id != actions.peer) {
                    continue;
                }
                for (const auto& message : conversation.messages) {
                    if (message.sender_user_id == actions.actor && message.mime_type == item.mime_type
                        && message.document_media == item.document && message.filename == item.filename
                        && !message.attachment_id.empty() && !previous_attachments.contains(message.attachment_id)) {
                        attachment = message.attachment_id;
                        return true;
                    }
                }
            }
            return false;
        }), "the animated sticker selection did not complete a real service upload");
        const auto transferred = actions.service->fetch_attachment(attachment);
        require(original.ok && transferred.ok && transferred.mime_type == item.mime_type
            && transferred.content == original.content, "the animated sticker send changed its original bytes");
        const auto animated_index = [&] {
            if (timeline) {
                for (int row = 0; row < timeline->model()->rowCount(); ++row) {
                    const auto index = timeline->model()->index(row, 0);
                    if (index.data(BubbleMessageModel::AttachmentIdRole).toString().toStdString() == attachment) {
                        timeline->scrollTo(index);
                        return index;
                    }
                }
            }
            return QModelIndex{};
        };
        require(wait_for([&] {
            const auto index = animated_index();
            return index.isValid() && index.data(BubbleMessageModel::StickerLoadedRole).toBool()
                && index.data(BubbleMessageModel::StickerDocumentRole).toBool()
                && !index.data(BubbleMessageModel::AnimatedDocumentRole).toBool();
        }), "the sent TGS/WebM sticker did not decode in the actual chat timeline");
        const auto frame_hash = [&] {
            const auto frame = animated_index().data(BubbleMessageModel::ThumbnailRole)
                .value<QPixmap>().toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
            return QCryptographicHash::hash(QByteArray(reinterpret_cast<const char*>(frame.constBits()),
                frame.sizeInBytes()), QCryptographicHash::Sha256);
        };
        const auto first_frame = frame_hash();
        require(wait_for([&] {
            return animated_index().data(BubbleMessageModel::StickerLoadedRole).toBool()
                && frame_hash() != first_frame;
        }),
            "the real service TGS/WebM chat sticker remained on a static poster");
    }
    require(timeline && timeline->grab().save(QDir(actions.output_directory).filePath("real-animated-sticker-timeline.png")),
        "the real animated sticker timeline screenshot failed");
    std::cout << "[ok ] desktop sent and animated real service TGS and WebM stickers in the chat timeline\n";

    const auto legacy_gif = QByteArray::fromBase64(
        "R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7");
    require(actions.service->send_attachment(actions.peer, "", "legacy-selector.gif", "image/gif",
        legacy_gif.toStdString()).ok, "the legacy image GIF source could not be uploaded");
    panel = actions.open_selector();
    require(panel, "the legacy GIF selector did not open");
    panel->setHoverEnabled(false);
    panel->findChild<QTabBar*>("emojiPanelTabs")->setCurrentIndex(2);
    auto* gifs = panel->findChild<QWidget*>("nativeGifCatalog");
    auto* gif_search = panel->findChild<NativeTaggedTextEdit*>("gifPanelSearch");
    require(gifs && gif_search, "the legacy GIF selector controls were missing");
    gif_search->setPlainText("legacy-selector");
    require(wait_for([&] { return gifs->findChildren<QPushButton*>("gifCatalogItem").size() == 1; }),
        "the real service did not return the legacy GIF result");
    auto* cell = gifs->findChildren<QPushButton*>("gifCatalogItem").front();
    QMetaObject::invokeMethod(cell, "customContextMenuRequested", Qt::DirectConnection,
        Q_ARG(QPoint, QPoint(10, 10)));
    QPointer<QMenu> gif_menu(cell->findChild<QMenu*>("gifCatalogMenu"));
    auto* save = gif_menu ? gif_menu->findChild<QAction*>("gifCatalogSave") : nullptr;
    require(save, "the legacy image GIF context menu omitted Add to GIFs");
    save->trigger();
    if (gif_menu) {
        gif_menu->close();
    }
    media::GifPage saved_gif;
    require(wait_for([&] {
        saved_gif = actions.service->gif_catalog_query({actions.actor, {}, {}, 1});
        return saved_gif.state == media::GifState::Ready && saved_gif.items.size() == 1
            && saved_gif.items.front().filename == "legacy-selector.gif" && saved_gif.items.front().saved;
    }), "the legacy GIF favorite was not persisted by the selector");
    require(actions.service->gif_catalog_set_saved(actions.actor, saved_gif.scope, saved_gif.revision,
        saved_gif.items.front(), false), "the legacy GIF favorite could not be removed");
    std::cout << "[ok ] desktop saved and removed a legacy image GIF through the real selector\n";
}
}
