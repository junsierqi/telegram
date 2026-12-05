#include "app_desktop/tests/media_sheet_options_smoke.h"
#include "backend/chat_backend.h"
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
    require(menu, "Actual media sheet menu missing");
    for (auto* item : menu->actions()) {
        if (item->text() == text) {
            return item;
        }
    }
    throw std::runtime_error("Actual media sheet action missing");
}
void choose(QMenu* menu, const QString& text) {
    auto* item = action(menu, text);
    require(menu->isVisible() && item->isEnabled(), "Actual media sheet action not visible/enabled");
    const auto point = menu->actionGeometry(item).center();
    const QPointF global(menu->mapToGlobal(point));
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(menu, &press);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), global, Qt::LeftButton, Qt::NoButton,
                        Qt::NoModifier);
    QApplication::sendEvent(menu, &release);
}
} // namespace
void run_media_sheet_options_smoke(const std::shared_ptr<backend::ChatBackend>& provider,
                                   const MediaSheetSmokeActions& a) {
    require(provider && a.window && !a.reply.isEmpty(), "Sheet options fixture missing");
    const auto cleanup = qScopeGuard([&] {
        a.capability(true);
        a.restore();
        a.close();
    });
    const auto history = [&] {
        for (const auto& room : provider->conversation_sync().conversations) {
            if (room.conversation_id == a.peer.toStdString()) {
                return room.messages;
            }
        }
        return std::vector<backend::SyncedMessage>{};
    };
    const QByteArray bytes("sheet original\0payload", 22);
    const auto pending = [&](backend::MessageSendOptions expected) {
        const auto actual = a.pendingOptions();
        require(actual && *actual == expected, "Sheet pending intent lost");
    };
    const auto complete = [&](std::size_t before, backend::MessageSendOptions expected, QString caption) {
        require(wait([&] { return !a.busy() && !a.sheet() && history().size() == before + 1; }),
                "Sheet option ACK missing");
        auto last = history().back();
        require(last.reply_to_message_id == expected.reply_to_message_id && last.silent == expected.silent &&
                    last.scheduled_at_ms == expected.scheduled_at_ms &&
                    last.scheduled == (expected.scheduled_at_ms > 0) && last.text == caption.toStdString(),
                "Sheet canonical options/caption changed");
        require(provider->fetch_attachment(last.attachment_id).content ==
                    std::string(bytes.constData(), std::size_t(bytes.size())),
                "Sheet original payload changed");
    };
    a.open(bytes, "Sheet silent reply", a.reply);
    auto before = history().size();
    choose(a.menu(), "Send without sound");
    backend::MessageSendOptions expected{a.reply.toStdString(), true, 0};
    pending(expected);
    complete(before, expected, "Sheet silent reply");
    a.open(bytes, "Sheet scheduled reply", a.reply);
    before = history().size();
    choose(a.menu(), "Schedule message");
    require(wait([&] { return a.dateDialog() != nullptr; }), "Sheet native date form missing");
    require(a.window->grab().save(QDir(a.output).filePath("media-sheet-schedule-runtime.png")),
            "Sheet actual composition capture failed");
    a.dateDialog()->reject();
    require(wait([&] { return !a.dateDialog(); }) && a.sheet() && a.caption() == "Sheet scheduled reply" &&
                a.payload() == bytes && history().size() == before,
            "Sheet schedule Cancel consumed files");
    choose(a.menu(), "Schedule message");
    require(wait([&] { return a.dateDialog() != nullptr; }), "Sheet schedule reopen missing");
    const auto selected = a.date();
    a.setComposer("Keep newer sheet composer");
    a.submitDate();
    expected = {a.reply.toStdString(), false, selected};
    pending(expected);
    complete(before, expected, "Sheet scheduled reply");
    require(a.composer() == "Keep newer sheet composer", "Sheet ACK consumed newer live composer");
    a.open(bytes, "Sheet unsupported", a.reply);
    before = history().size();
    a.capability(false);
    choose(a.menu(), "Schedule message");
    require(wait([&] { return a.dateDialog() != nullptr; }), "Unsupported sheet date missing");
    const auto retained = a.date();
    a.submitDate();
    require(a.dateDialog() && a.sheet() && !a.busy() && a.date() == retained && a.caption() == "Sheet unsupported" &&
                a.payload() == bytes && history().size() == before,
            "Unsupported sheet lost choice/data or sent");
    a.capability(true);
    a.submitDate();
    expected = {a.reply.toStdString(), false, retained};
    pending(expected);
    complete(before, expected, "Sheet unsupported");
    a.open(bytes, "Old actor sheet", {});
    before = history().size();
    auto* stale = action(a.menu(), "Send without sound");
    a.invalidate();
    stale->trigger();
    require(!a.busy() && history().size() == before, "Stale sheet menu sent");
    a.restore();
    a.close();
    a.open(bytes, "Old actor date", {});
    choose(a.menu(), "Schedule message");
    require(wait([&] { return a.dateDialog() != nullptr; }), "Stale date fixture missing");
    a.invalidate();
    a.submitDate();
    require(!a.busy() && history().size() == before, "Stale sheet date sent");
    a.restore();
    a.close();
    std::cout << "[ok] actual ordinary media sheet mouse/reply-silent-schedule/native date Cancel/unsupported "
                 "retention/pending-canonical bytes/newer composer/stale actor; production scheduling/durable "
                 "outbox/sticker options pending\n";
}
} // namespace telegram_like::client::app_desktop
