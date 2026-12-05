#include "app_desktop/tests/sticker_catalog_smoke.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/bubble_list_view.h"
#include "app_desktop/preview_backend.h"
#include "app_desktop/desktop_animation_policy.h"
#include <QCryptographicHash>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <set>
#include <QTabBar>
#include <QTimer>
#include <QThreadPool>
#include <array>
#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool ok, const char* text) {
    if (!ok) {
        throw std::runtime_error(text);
    }
}
void settle(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}
bool wait(const std::function<bool()>& predicate) {
    if (predicate()) {
        return true;
    }
    QEventLoop loop;
    QTimer poll, deadline;
    poll.setInterval(10);
    deadline.setSingleShot(true);
    deadline.setTimerType(Qt::PreciseTimer);
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (predicate()) {
            loop.quit();
        }
    });
    QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
    poll.start();
    deadline.start(8000);
    loop.exec();
    return predicate();
}
QByteArray read(const QString& name) {
    QFile f(QDir(QString::fromUtf8(STICKER_TEST_FIXTURES)).filePath(name));
    require(f.open(QIODevice::ReadOnly), "Sticker catalogue fixture missing");
    return f.readAll();
}
} // namespace
void run_native_sticker_catalog_smoke(const std::shared_ptr<backend::ChatBackend>& backend,
                                      const DesktopChatStore& store, BubbleListView* view,
                                      std::function<NativeEmojiPanel*()> open, std::function<void()> refresh) {
    using namespace media;
    // Independent provider fixture: exercise the service contract without changing Main UI.
    {
        auto service = make_preview_backend(backend->conversation_sync(), store.current_user_id());
        require(service && is_preview_backend(*service) && service->capabilities().attachment_send_options,
                "Isolated media options capability missing");
        require(service->connect("preview", 0) && service->login("alice", "preview", "media-options").ok,
                "Isolated media options session failed");
        const auto peer = store.selected_conversation_id();
        const auto anchor = service->send_message(peer, "reply anchor");
        require(anchor.ok, "Media options reply fixture failed");
        const auto future = QDateTime::currentMSecsSinceEpoch() + 86400000;
        const std::array<backend::MessageSendOptions, 4> options{
            {{}, {{}, true, 0}, {anchor.message_id, false, 0}, {anchor.message_id, true, future}}};
        const auto total = [&] {
            std::size_t result = 0;
            for (const auto& room : service->conversation_sync().conversations) {
                result += room.messages.size();
            }
            return result;
        };
        for (const auto& source :
             std::array<std::pair<const char*, StickerFormat>, 3>{{{"square.webp", StickerFormat::Webp},
                                                                   {"moving_square.tgs", StickerFormat::Tgs},
                                                                   {"transparent.webm", StickerFormat::Webm}}}) {
            const auto bytes = read(source.first);
            const std::string content(bytes.constData(), std::size_t(bytes.size()));
            const auto mime = std::string(sticker_mime(source.second));
            const DocumentMedia attributes{
                DocumentMediaKind::Sticker, 64, 64, source.second == StickerFormat::Webp ? 0 : 1000,
                StickerDocument{source.second, StickerSetKind::Regular, "square", "media-options"}};
            for (const auto& intent : options) {
                for (const bool chunked : {false, true}) {
                    std::vector<std::pair<std::size_t, std::size_t>> progress;
                    const auto ack = chunked ? service->send_attachment_chunked_with_options(
                                                   peer, "", source.first, mime, content, intent, attributes,
                                                   [&](auto done, auto size) { progress.emplace_back(done, size); })
                                             : service->send_attachment_with_options(peer, "", source.first, mime,
                                                                                     content, intent, attributes);
                    require(ack.ok && ack.reply_to_message_id == intent.reply_to_message_id &&
                                ack.silent == intent.silent && ack.scheduled_at_ms == intent.scheduled_at_ms &&
                                ack.scheduled == (intent.scheduled_at_ms > 0) && ack.document_media == attributes,
                            "Media options ACK lost intent or typed metadata");
                    require(service->fetch_attachment(ack.attachment_id).content == content,
                            "Media options changed original attachment bytes");
                    require(!chunked || progress ==
                                            std::vector<std::pair<std::size_t, std::size_t>>{
                                                {0, content.size()}, {content.size(), content.size()}},
                            "Isolated chunk completion reported wrong bytes");
                    for (const auto& snapshot :
                         {service->conversation_sync(), service->conversation_history_page(peer)}) {
                        bool found = false;
                        for (const auto& room : snapshot.conversations) {
                            if (room.conversation_id == peer) {
                                for (const auto& message : room.messages) {
                                    if (message.message_id == ack.message_id) {
                                        found = true;
                                        require(message.reply_to_message_id == intent.reply_to_message_id &&
                                                    message.silent == intent.silent &&
                                                    message.scheduled_at_ms == intent.scheduled_at_ms &&
                                                    message.scheduled == ack.scheduled &&
                                                    message.document_media == attributes,
                                                "Media options lost in canonical sync/history");
                                    }
                                }
                            }
                        }
                        require(found, "Media options message missing from canonical sync/history");
                    }
                }
            }
            const auto count = total();
            auto bad = options.back();
            bad.scheduled_at_ms = -1;
            require(!service->send_attachment_with_options(peer, "", source.first, mime, content, bad, attributes).ok &&
                        total() == count,
                    "Invalid options partially wrote preview message");
            bad = options.back();
            bad.reply_to_message_id = "unknown-media-reply";
            std::vector<std::pair<std::size_t, std::size_t>> progress;
            require(!service->send_attachment_chunked_with_options(
                                peer, "", source.first, mime, content, bad, attributes,
                                [&](auto done, auto size) { progress.emplace_back(done, size); })
                            .ok &&
                        total() == count &&
                        std::none_of(progress.begin(), progress.end(),
                                     [](const auto& value) { return value.first == value.second; }),
                    "Invalid reply wrote or reported completed media");
            auto invalid = attributes;
            invalid.width = -1;
            int callbacks = 0;
            require(!service->send_attachment_chunked_with_options(peer, "", source.first, mime, content,
                                                                   options.back(), invalid,
                                                                   [&](auto, auto) { ++callbacks; })
                            .ok &&
                        total() == count && callbacks == 0,
                    "Invalid typed options started upload or partially wrote");
        }
        std::cout << "[ok] isolated shared media send options/default-silent-reply-scheduled/3 sticker "
                     "formats/plain-chunked/original bytes/ACK-sync-history/invalid atomicity; production service and "
                     "UI binding pending\n";
    }
    std::cout << "[sticker-catalog-stage] seed" << std::endl;
    const auto peer = store.selected_conversation_id();
    const std::array<std::pair<const char*, StickerFormat>, 3> sources{{{"square.webp", StickerFormat::Webp},
                                                                        {"moving_square.tgs", StickerFormat::Tgs},
                                                                        {"transparent.webm", StickerFormat::Webm}}};
    std::vector<StickerItem> items;
    for (int n = 0; n < 60; ++n) {
        const auto& [file, format] = sources[n % 3];
        const auto bytes = read(file);
        const auto mime = std::string(sticker_mime(format));
        DocumentMedia doc{DocumentMediaKind::Sticker, 64, 64, format == StickerFormat::Webp ? 0 : 1000,
                          StickerDocument{format, StickerSetKind::Regular, "square", "squares"}};
        const auto sent = backend->send_attachment_with_document_media(
            peer, "", file, mime, std::string(bytes.constData(), bytes.size()), doc);
        require(sent.ok, "Sticker catalogue byte fixture upload failed");
        items.push_back({"sticker-" + std::to_string(n), sent.attachment_id, "square-" + std::to_string(n) + "-" + file,
                         mime, doc, std::uint64_t(bytes.size()), n == 0});
    }
    std::vector<StickerGroup> groups{
        {StickerGroupKind::Favorites, {}, "Favorite stickers", false, {items[0]}},
        {StickerGroupKind::Recent, {}, "Recently used", false, {items.begin(), items.begin() + 24}},
        {StickerGroupKind::Pack, "squares", "Squares", true, items}};
    for (int n = 0; n < 20; ++n) {
        auto cover = items.front();
        cover.id = "cover-" + std::to_string(n);
        cover.filename = "cover.webp";
        cover.favorite = false;
        cover.document.sticker->set_id = "other-set-" + std::to_string(n);
        cover.document.sticker->alt = "shape";
        groups.push_back(
            {StickerGroupKind::Pack, cover.document.sticker->set_id, "Other pack " + std::to_string(n), true, {cover}});
    }
    const int home_count = 101;
    require(preview_seed_sticker_catalog(*backend, "alice", groups), "Sticker catalogue seed failed");
    const auto p = backend->sticker_catalog_query({"alice", {}, {}, {}, 1});
    require(p.state == StickerCatalogState::Ready && p.groups.size() == 23 && p.groups[1].items.size() == 20,
            "Sticker recent20/source group ordering failed");
    auto invalid = groups;
    invalid[2].items[0].size_bytes++;
    require(!preview_seed_sticker_catalog(*backend, "alice", invalid), "Invalid sticker seed changed state");
    require(backend->sticker_catalog_query({"bob", {}, {}, {}, 1}).state == StickerCatalogState::Unavailable,
            "Sticker catalogue actor leaked");
    require(backend->sticker_catalog_action(
                       {"alice", "wrong", items[0].id, p.revision, StickerActionKind::SetFavorite, false})
                    .status == StickerActionStatus::Stale,
            "Sticker stale scope mutation accepted");
    require(backend->sticker_catalog_query({"alice", {}, {}, {}, 2}).revision == p.revision,
            "Rejected sticker seed/mutation changed revision");
    refresh();
    auto* panel = open();
    require(panel, "Main sticker selector missing");
    panel->setHoverEnabled(false);
    auto* tabs = panel->findChild<QTabBar*>("emojiPanelTabs");
    require(tabs, "Selector tabs missing");
    tabs->setCurrentIndex(1);
    auto* stickers = dynamic_cast<NativeStickerPanel*>(panel->findChild<QWidget*>("nativeStickerCatalog"));
    require(stickers && stickers->isVisible(), "Actual sticker tab not configured");
    const auto cells = [&] { return stickers->findChildren<QPushButton*>("stickerCatalogItem"); };
    const auto loaded = [&] {
        int n = 0;
        for (auto* c : cells()) {
            if (c->property("stickerLoaded").toBool()) {
                ++n;
            }
        }
        return n;
    };
    require(wait([&] { return cells().size() == home_count && loaded() >= 3; }),
            "Actual shared sticker cells not decoded");
    require(stickers->findChild<QWidget*>("stickerCatalogFooter")->height() == 36,
            "Source sticker footer height differs");
    std::cout << "[sticker-catalog-stage] grid" << std::endl;
    // Independent large desktop viewport proves this controller is not stuck at
    // the chat controller's 16-entry cap; all bytes still use the real engines.
    QWidget host;
    host.resize(620, 600);
    NativeStickerPanel large(&host);
    large.setGeometry(host.rect());
    NativeStickerProvider provider;
    provider.backend = backend;
    provider.actor = "alice";
    bool live = true, uncovered = true;
    provider.valid = [&] { return live && uncovered; };
    provider.owner_valid = [&] { return live; };
    large.configure(provider);
    host.show();
    const bool large_ok = wait([&] {
        std::set<QString> ids;
        auto* viewport = large.findChild<QScrollArea*>("stickerCatalogScroll")->viewport();
        for (auto* c : large.findChildren<QPushButton*>("stickerCatalogItem")) {
            if (c->property("stickerLoaded").toBool() &&
                QRect(c->mapTo(viewport, QPoint()), c->size()).intersects(viewport->rect())) {
                ids.insert(c->property("stickerId").toString());
            }
        }
        return ids.size() > 16;
    });
    if (!large_ok) {
        int loaded_count = 0, visible_count = 0;
        for (auto* c : large.findChildren<QPushButton*>("stickerCatalogItem")) {
            if (c->property("stickerLoaded").toBool()) {
                ++loaded_count;
                std::cerr << " loadedId=" << c->property("stickerId").toString().toStdString();
            } else if (c->toolTip() != c->accessibleName()) {
                std::cerr << " error=" << c->toolTip().toStdString();
            }
            if (QRect(c->mapTo(&large, QPoint()), c->size()).intersects(large.rect())) {
                ++visible_count;
            }
        }
        std::cerr << "[sticker-grid-diagnostic] cells=" << large.findChildren<QPushButton*>("stickerCatalogItem").size()
                  << " loaded=" << loaded_count << " visible=" << visible_count << " bounds=" << large.width() << "x"
                  << large.height() << std::endl;
    }
    require(large_ok, "Sticker grid visible decoding limited to16");
    if (native_animation_allowed(NativeAnimationCategory::StickersPanel)) {
        const auto pixels = [](QPushButton* c) {
            const auto image = c->grab().toImage();
            return QCryptographicHash::hash(
                QByteArray(reinterpret_cast<const char*>(image.constBits()), image.sizeInBytes()),
                QCryptographicHash::Sha256);
        };
        std::vector<std::pair<QPointer<QPushButton>, QByteArray>> probes;
        std::set<QString> ids;
        auto* viewport = large.findChild<QScrollArea*>("stickerCatalogScroll")->viewport();
        for (auto* c : large.findChildren<QPushButton*>("stickerCatalogItem")) {
            const auto id = c->property("stickerId").toString();
            const auto found =
                std::find_if(items.begin(), items.end(), [&](const auto& i) { return i.id == id.toStdString(); });
            if (found != items.end() && found->mime_type != "image/webp" && c->property("stickerLoaded").toBool() &&
                QRect(c->mapTo(viewport, QPoint()), c->size()).intersects(viewport->rect()) && ids.insert(id).second) {
                probes.push_back({c, pixels(c)});
                if (probes.size() == 6) {
                    break;
                }
            }
        }
        require(probes.size() == 6, "Visible animated grid probes missing");
        std::set<QPushButton*> moved;
        require(wait([&] {
                    for (const auto& [c, hash] : probes) {
                        if (c && pixels(c) != hash) {
                            moved.insert(c);
                        }
                    }
                    return moved.size() == probes.size();
                }),
                "Grid animations starved after first posters");
    }
    // An independently valid actor stays mounted while another modal covers
    // selection. The query debounce expires during cover, then must restart.
    uncovered = false;
    large.setQuery("square-59-");
    settle(650);
    require(large.findChildren<QPushButton*>("stickerCatalogItem").empty(),
            "Covered delayed sticker query exposed cells");
    uncovered = true;
    const bool recovered = wait([&] {
        auto values = large.findChildren<QPushButton*>("stickerCatalogItem");
        return values.size() == 1 && values.front()->property("stickerLoaded").toBool();
    });
    if (!recovered) {
        std::cerr << "[sticker-cover-diagnostic] visible=" << large.isVisible() << " owner=" << live
                  << " uncovered=" << uncovered
                  << " cells=" << large.findChildren<QPushButton*>("stickerCatalogItem").size();
        for (auto* label : large.findChildren<QLabel*>("stickerCatalogState")) {
            std::cerr << " state=" << label->text().toStdString();
        }
        std::cerr << " pool=" << QThreadPool::globalInstance()->activeThreadCount() << "/"
                  << QThreadPool::globalInstance()->maxThreadCount() << " modal="
                  << (QApplication::activeModalWidget() ? QApplication::activeModalWidget()->objectName().toStdString()
                                                        : "none")
                  << std::endl;
    }
    require(recovered, "Covered delayed sticker query did not recover");
    large.setQuery({});
    require(wait([&] { return large.findChildren<QPushButton*>("stickerCatalogItem").size() == home_count; }),
            "Covered sticker home restore failed");
    std::cout << "[ok] sticker valid-owner temporarily covered400ms delayed query resumes decoded result without "
                 "changing query/actor or8s deadline\n";
    live = false;
    settle(150);
    require(large.findChildren<QPushButton*>("stickerCatalogItem").empty(), "Stale sticker owner retained cells");
    host.hide();
    if (!panel->isVisible()) {
        panel = open();
    }
    panel->setHoverEnabled(false);
    tabs = panel->findChild<QTabBar*>("emojiPanelTabs");
    tabs->setCurrentIndex(1);
    panel->raise();
    auto* search = panel->findChild<NativeTaggedTextEdit*>("stickerPanelSearch");
    require(search, "Sticker search editor missing");
    search->setPlainText("square-59-");
    settle(200);
    require(cells().empty(), "Sticker search did not invalidate old cells immediately");
    require(wait([&] { return cells().size() == 1 && loaded() == 1; }), "Source delayed sticker search missing");
    search->setPlainText("square");
    require(wait([&] { return cells().size() >= 60; }), "Sticker opaque near-end paging failed");
    search->setPlainText({});
    require(wait([&] { return cells().size() == home_count && loaded() > 0; }), "Sticker home recovery failed");
    const auto menuFor = [&](QPushButton* c) {
        QMetaObject::invokeMethod(c, "customContextMenuRequested", Qt::DirectConnection, Q_ARG(QPoint, QPoint(4, 4)));
        qApp->processEvents();
        auto* m = c->findChild<QMenu*>("stickerCatalogMenu");
        require(m, "Sticker context menu missing");
        return m;
    };
    std::cout << "[sticker-catalog-stage] mutations" << std::endl;
    auto* menu = menuFor(cells().first());
    QPointer<QMenu> guarded(menu);
    auto* favorite = menu->findChild<QAction*>("stickerCatalogFavorite");
    require(favorite && favorite->text() == "Remove from Favorites" && !favorite->icon().isNull(),
            "Sticker favorite source action/icon missing");
    favorite->trigger();
    if (guarded) {
        guarded->close();
    }
    require(wait([&] { return cells().size() == home_count - 1; }), "Actual unfavorite failed");
    menu = menuFor(cells().first());
    guarded = menu;
    auto* recent = menu->findChild<QAction*>("stickerCatalogRemoveRecent");
    require(recent && !recent->icon().isNull(), "Recent remove action missing");
    recent->trigger();
    if (guarded) {
        guarded->close();
    }
    require(wait([&] {
                return cells().size() == home_count - 1 && !cells().empty() &&
                       cells().first()->property("stickerId").toString() == "sticker-1" && loaded() > 0;
            }),
            "Recent removal failed");
    menu = menuFor(cells().first());
    guarded = menu;
    auto* pack = menu->findChild<QAction*>("stickerCatalogSet");
    require(pack && !pack->icon().isNull() && pack->text() == "View Sticker Set", "Source set action missing");
    pack->trigger();
    if (guarded) {
        guarded->close();
    }
    const auto dialog = [&]() -> QDialog* { return panel->window()->findChild<QDialog*>("stickerSetModal"); };
    require(wait([&] {
                return dialog() && dialog()->isVisible() &&
                       dialog()->findChild<QPushButton*>("stickerSetInstall")->isEnabled();
            }),
            "Native pack dialog unavailable or invalidated by parent modal guard");
    auto* toggle = dialog()->findChild<QPushButton*>("stickerSetInstall");
    require(toggle->text() == "Remove Stickers", "Installed set state wrong");
    toggle->click();
    const bool uninstalled = wait([&] { return toggle->text() == "Add stickers" && toggle->isEnabled(); });
    if (!uninstalled) {
        const auto current = backend->sticker_catalog_query({"alice", {}, "squares", {}, 999});
        std::cerr << "[sticker-set-diagnostic] visible=" << (dialog() && dialog()->isVisible())
                  << " toggle=" << toggle->text().toStdString() << " enabled=" << toggle->isEnabled()
                  << " backendState=" << int(current.state) << " revision=" << current.revision
                  << " groups=" << current.groups.size();
        if (!current.groups.empty()) {
            std::cerr << " installed=" << current.groups.front().installed;
        }
        if (dialog()) {
            for (auto* label : dialog()->findChildren<QLabel*>("stickerCatalogState")) {
                std::cerr << " childState=" << label->text().toStdString();
            }
        }
        std::cerr << std::endl;
    }
    require(uninstalled, "Actual set uninstall failed");
    toggle->click();
    require(wait([&] { return toggle->text() == "Remove Stickers" && toggle->isEnabled(); }),
            "Actual set install failed");
    dialog()->reject();
    settle(20);
    if (!panel->isVisible()) {
        panel = open();
    }
    panel->setHoverEnabled(false);
    tabs = panel->findChild<QTabBar*>("emojiPanelTabs");
    tabs->setCurrentIndex(1);
    require(wait([&] { return stickers->isVisible() && loaded() > 0; }), "Selector modal recovery failed");
    auto* media_viewport = stickers->findChild<QScrollArea*>("stickerCatalogScroll")->viewport();
    require(wait([&] {
                int visible = 0;
                for (auto* c : cells()) {
                    if (QRect(c->mapTo(media_viewport, QPoint()), c->size()).intersects(media_viewport->rect())) {
                        ++visible;
                        if (!c->property("stickerLoaded").toBool()) {
                            return false;
                        }
                    }
                }
                return visible > 0;
            }),
            "Visible composer stickers did not all decode");
    auto* footer_scroll = stickers->findChild<QScrollArea*>("stickerCatalogFooterScroll");
    require(footer_scroll && stickers->width() <= panel->width() && footer_scroll->horizontalScrollBar()->maximum() > 0,
            "Many installed packs expanded the selector instead of scrolling");
    const bool footer_ready = wait([&] {
        for (auto* button : stickers->findChildren<QPushButton*>("stickerCatalogSection")) {
            if (QRect(button->mapTo(footer_scroll->viewport(), QPoint()), button->size())
                    .intersects(footer_scroll->viewport()->rect()) &&
                button->icon().isNull()) {
                return false;
            }
        }
        return true;
    });
    if (!footer_ready) {
        for (auto* button : stickers->findChildren<QPushButton*>("stickerCatalogSection")) {
            const auto point = button->mapTo(footer_scroll->viewport(), QPoint());
            if (!QRect(point, button->size()).intersects(footer_scroll->viewport()->rect())) {
                continue;
            }
            std::cerr << "[sticker-footer-diagnostic] id=" << button->property("stickerCover").toString().toStdString()
                      << " title=" << button->toolTip().toStdString() << " null=" << button->icon().isNull()
                      << " visible=" << button->isVisible() << " x=" << point.x() << " y=" << point.y();
            for (auto* c : cells()) {
                if (c->property("stickerId") == button->property("stickerCover")) {
                    std::cerr << " loaded=" << c->property("stickerLoaded").toBool()
                              << " error=" << c->toolTip().toStdString() << " cell=" << c->width() << "x"
                              << c->height();
                }
            }
            std::cerr << std::endl;
        }
    }
    require(footer_ready, "Visible source footer clock/pack covers missing");
    const auto arguments = QCoreApplication::arguments();
    const auto output = arguments.indexOf("--smoke-save-dir");
    if (output >= 0) {
        panel->grab().save(QDir(arguments[output + 1]).filePath("sticker-catalog-runtime.png"));
    }
    std::cout << "[sticker-catalog-stage] actual-main-send" << std::endl;
    const auto count = [&] {
        for (const auto& c : backend->conversation_sync().conversations) {
            if (c.conversation_id == peer) {
                return c.messages.size();
            }
        }
        return std::size_t(0);
    };
    std::vector<std::string> before_ids;
    for (const auto& c : backend->conversation_sync().conversations) {
        if (c.conversation_id == peer) {
            for (const auto& m : c.messages) {
                before_ids.push_back(m.message_id);
            }
        }
    }
    const auto before = count();
    QPushButton* target = nullptr;
    for (auto* c : cells()) {
        if (c->property("stickerLoaded").toBool()) {
            target = c;
            break;
        }
    }
    require(target, "Sticker send cell not loaded");
    target->click();
    require(wait([&] { return count() == before + 1; }), "Actual Main selected sticker did not upload");
    std::string sent_id;
    require(wait([&] {
                for (const auto& c : backend->conversation_sync().conversations) {
                    if (c.conversation_id == peer) {
                        for (const auto& m : c.messages) {
                            if (std::find(before_ids.begin(), before_ids.end(), m.message_id) == before_ids.end()) {
                                sent_id = m.message_id;
                                return true;
                            }
                        }
                    }
                }
                return false;
            }),
            "New sticker ACK identity missing");
    const bool timeline_loaded = wait([&] {
        for (int n = 0; n < view->model()->rowCount(); ++n) {
            const auto index = view->model()->index(n, 0);
            if (index.data(BubbleMessageModel::MessageIdRole).toString() == QString::fromStdString(sent_id) &&
                index.data(BubbleMessageModel::StickerDocumentRole).toBool() &&
                index.data(BubbleMessageModel::StickerLoadedRole).toBool()) {
                return true;
            }
        }
        return false;
    });
    if (!timeline_loaded) {
        std::cerr << "[sticker-send-diagnostic] sent=" << sent_id << " rows=" << view->model()->rowCount()
                  << " scroll=" << view->verticalScrollBar()->value() << "/" << view->verticalScrollBar()->maximum();
        for (int n = 0; n < view->model()->rowCount(); ++n) {
            const auto index = view->model()->index(n, 0);
            if (index.data(BubbleMessageModel::MessageIdRole).toString() == QString::fromStdString(sent_id)) {
                const auto bounds = view->visualRect(index);
                std::cerr << " sticker=" << index.data(BubbleMessageModel::StickerDocumentRole).toBool()
                          << " loaded=" << index.data(BubbleMessageModel::StickerLoadedRole).toBool()
                          << " error=" << index.data(BubbleMessageModel::StickerErrorRole).toString().toStdString()
                          << " y=" << bounds.y() << " h=" << bounds.height();
            }
        }
        std::cerr << std::endl;
    }
    require(timeline_loaded, "Actual Main sent sticker timeline not decoded");
    const auto* current = store.selected_conversation();
    require(current && std::any_of(current->messages.begin(), current->messages.end(),
                                   [&](const auto& m) {
                                       return m.message_id == sent_id && m.delivery_state != "pending" &&
                                              m.delivery_state != "failed" &&
                                              media::is_sticker(m.document_media, m.mime_type);
                                   }),
            "Actual sticker ACK lost typed metadata");
    std::cout << "[ok] actual shared sticker catalogue source groups/recent20/actor-revision atomic seed/native "
                 "decoded grid>16/search400/opaque paging/favorite/recent/set modal/install/remove/actual Main typed "
                 "send ACK/timeline; fixture-only, full send modes/custom emoji/global UI/Python/mobile pending\n";
}
} // namespace telegram_like::client::app_desktop
