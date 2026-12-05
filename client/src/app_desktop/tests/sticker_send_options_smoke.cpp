#include "app_desktop/tests/sticker_send_options_smoke.h"
#include "backend/chat_backend.h"
#include "app_desktop/preview_backend.h"
#include "app_desktop/desktop_widgets.h"
#include "media/sticker_catalog.h"
#include <QFile>
#include <QPushButton>
#include <QTabBar>
#include <QApplication>
#include <QAction>
#include <QEvent>
#include <QDialog>
#include <QDir>
#include <QEventLoop>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QScopeGuard>
#include <QTimer>
#include <QWidget>
#include <iostream>
#include <stdexcept>
namespace telegram_like::client::app_desktop {
namespace {
void require(bool ok, const char* text) {
    if (!ok) {
        throw std::runtime_error(text);
    }
}
bool wait(const std::function<bool()>& check) {
    if (check()) {
        return true;
    }
    QEventLoop loop;
    QTimer poll, deadline;
    poll.setInterval(10);
    deadline.setSingleShot(true);
    deadline.setTimerType(Qt::PreciseTimer);
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        if (check()) {
            loop.quit();
        }
    });
    QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
    poll.start();
    deadline.start(8000);
    loop.exec();
    return check();
}
QAction* action(QMenu* menu, const QString& text) {
    require(menu, "Actual sticker send menu missing");
    for (auto* item : menu->actions()) {
        if (item->text() == text) {
            return item;
        }
    }
    throw std::runtime_error("Actual sticker send action missing");
}
void choose(QMenu* menu, const QString& text) {
    auto* item = action(menu, text);
    require(menu->isVisible() && item->isEnabled(), "Actual sticker send action not visible/enabled");
    const auto point = menu->actionGeometry(item).center();
    const QPointF global(menu->mapToGlobal(point));
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(menu, &press);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), global, Qt::LeftButton, Qt::NoButton,
                        Qt::NoModifier);
    QApplication::sendEvent(menu, &release);
}
} // namespace
void run_sticker_send_options_smoke(const std::shared_ptr<backend::ChatBackend>& provider,
                                    const StickerSendSmokeActions& a) {
    require(provider && a.window && !a.reply.isEmpty(), "Sticker send fixture missing");
    const auto cleanup = qScopeGuard([&] {
        a.capability(true);
        a.restore();
        a.close();
    });
    QFile file(QDir(QString::fromUtf8(STICKER_TEST_FIXTURES)).filePath("square.webp"));
    require(file.open(QIODevice::ReadOnly), "Sticker option bytes missing");
    const auto bytes = file.readAll();
    media::DocumentMedia document{
        media::DocumentMediaKind::Sticker, 64, 64, 0,
        media::StickerDocument{media::StickerFormat::Webp, media::StickerSetKind::Regular, "square", "send-options"}};
    const auto seed = provider->send_attachment_with_document_media(
        a.peer.toStdString(), "", "square.webp", "image/webp",
        std::string(bytes.constData(), std::size_t(bytes.size())), document);
    require(seed.ok, "Sticker send original fixture failed");
    media::StickerItem item{"send-options-sticker",
                            seed.attachment_id,
                            "square.webp",
                            "image/webp",
                            document,
                            std::uint64_t(bytes.size()),
                            false};
    require(preview_seed_sticker_catalog(
                *provider, "alice", {{media::StickerGroupKind::Pack, "send-options", "Send options", true, {item}}}),
            "Sticker send catalogue seed failed");
    a.refresh();
    const auto history = [&] {
        for (const auto& room : provider->conversation_sync().conversations) {
            if (room.conversation_id == a.peer.toStdString()) {
                return room.messages;
            }
        }
        return std::vector<backend::SyncedMessage>{};
    };
    const auto open = [&](QString caption, QString reply) -> QPushButton* {
        auto* panel = dynamic_cast<NativeEmojiPanel*>(a.open(caption, reply));
        require(panel, "Actual sticker selector missing");
        panel->setHoverEnabled(false);
        auto* tabs = panel->findChild<QTabBar*>("emojiPanelTabs");
        require(tabs, "Actual sticker tabs missing");
        tabs->setCurrentIndex(1);
        QPushButton* result = nullptr;
        require(wait([&] {
                    for (auto* cell : panel->findChildren<QPushButton*>("stickerCatalogItem")) {
                        if (cell->isVisible() && cell->property("stickerLoaded").toBool()) {
                            result = cell;
                            return true;
                        }
                    }
                    return false;
                }),
                "Actual sticker cell did not decode");
        return result;
    };
    const auto menu = [&](QPushButton* cell) {
        QMetaObject::invokeMethod(cell, "customContextMenuRequested", Qt::DirectConnection,
                                  Q_ARG(QPoint, QPoint(4, 4)));
        for (auto* value : cell->findChildren<QMenu*>("stickerCatalogMenu")) {
            if (value->isVisible()) {
                return value;
            }
        }
        return static_cast<QMenu*>(nullptr);
    };
    const auto click = [](QWidget* widget) {
        const QPoint point = widget->rect().center();
        const QPointF global(widget->mapToGlobal(point));
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), global, Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier);
        QApplication::sendEvent(widget, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), global, Qt::LeftButton, Qt::NoButton,
                            Qt::NoModifier);
        QApplication::sendEvent(widget, &release);
    };
    const auto complete = [&](std::size_t before, backend::MessageSendOptions expected) {
        require(wait([&] { return !a.busy() && history().size() == before + 1; }),
                "Sticker send canonical ACK missing");
        const auto last = history().back();
        require(last.reply_to_message_id == expected.reply_to_message_id && last.silent == expected.silent &&
                    last.scheduled_at_ms == expected.scheduled_at_ms &&
                    last.scheduled == (expected.scheduled_at_ms > 0) && last.document_media == document &&
                    last.text.empty(),
                "Sticker send options or typed metadata lost");
        require(provider->fetch_attachment(last.attachment_id).content ==
                    std::string(bytes.constData(), std::size_t(bytes.size())),
                "Sticker option send changed original bytes");
        require(wait([&] { return a.pendingOptions().has_value(); }) &&
                    a.pendingOptions() == std::optional<backend::MessageSendOptions>(expected),
                "Sticker actual pending model intent missing");
    };
    auto* cell = open("Keep sticker text", a.reply);
    auto before = history().size();
    click(cell);
    complete(before, {a.reply.toStdString(), false, 0});
    require(a.composer() == "Keep sticker text" && a.replyTarget().isEmpty(),
            "Sticker reply consumed caption or kept accepted reply");
    cell = open("Old sticker text", a.reply);
    before = history().size();
    auto* options = menu(cell);
    require(options && options->actions().size() >= 4 && options->actions()[0]->text() == "Send without sound" &&
                options->actions()[1]->text() == "Schedule message",
            "Source sticker send option ordering missing");
    require(options->grab().save(QDir(a.output).filePath("sticker-send-menu-runtime.png")),
            "Sticker send menu capture failed");
    choose(options, "Send without sound");
    a.setComposer("Newer sticker text");
    complete(before, {a.reply.toStdString(), true, 0});
    require(a.composer() == "Newer sticker text" && a.replyTarget() == a.reply,
            "Asynchronous sticker send consumed newer reply draft");
    cell = open("Scheduled sticker", a.reply);
    before = history().size();
    choose(menu(cell), "Schedule message");
    require(wait([&] { return a.dateDialog() != nullptr; }), "Actual sticker schedule form missing");
    require(a.window->grab().save(QDir(a.output).filePath("sticker-schedule-runtime.png")),
            "Sticker schedule composition capture failed");
    a.dateDialog()->reject();
    require(wait([&] { return !a.dateDialog(); }) && history().size() == before &&
                a.composer() == "Scheduled sticker" && a.replyTarget() == a.reply,
            "Sticker schedule Cancel sent or consumed draft");
    cell = open("Scheduled sticker", a.reply);
    choose(menu(cell), "Schedule message");
    require(wait([&] { return a.dateDialog() != nullptr; }), "Sticker schedule reopen missing");
    const auto chosen = a.date();
    a.capability(false);
    a.submitDate();
    require(a.dateDialog() && history().size() == before && a.date() == chosen && a.composer() == "Scheduled sticker" &&
                a.replyTarget() == a.reply,
            "Unsupported sticker schedule lost date/draft or sent");
    a.capability(true);
    a.submitDate();
    complete(before, {a.reply.toStdString(), false, chosen});
    require(a.composer() == "Scheduled sticker" && a.replyTarget().isEmpty(),
            "Accepted sticker schedule changed text or kept reply");
    cell = open("Stale sticker date", a.reply);
    before = history().size();
    choose(menu(cell), "Schedule message");
    require(wait([&] { return a.dateDialog() != nullptr; }), "Stale sticker date missing");
    a.invalidate();
    a.submitDate();
    require(history().size() == before && a.composer() == "Stale sticker date",
            "Old actor sticker date sent or consumed draft");
    a.restore();
    a.close();
    std::cout << "[ok] actual sticker cell-menu mouse/reply-silent-schedule/native date Cancel/unsupported retained "
                 "choice/pending-canonical typed bytes/immutable fetch intent/newer reply draft/stale actor; "
                 "document-reference/recents/durable outbox/real scheduling pending\n";
}
} // namespace telegram_like::client::app_desktop
