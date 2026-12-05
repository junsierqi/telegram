#include "app_desktop/tests/media_stash_options_smoke.h"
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
    require(menu, "Actual media stash menu missing");
    for (auto* item : menu->actions()) {
        if (item->text() == text) {
            return item;
        }
    }
    throw std::runtime_error("Actual media stash action missing");
}
void choose(QMenu* menu, const QString& text) {
    auto* item = action(menu, text);
    require(menu->isVisible() && item->isEnabled(), "Actual media stash action not visible/enabled");
    const auto point = menu->actionGeometry(item).center();
    const QPointF global(menu->mapToGlobal(point));
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(menu, &press);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), global, Qt::LeftButton, Qt::NoButton,
                        Qt::NoModifier);
    QApplication::sendEvent(menu, &release);
}
} // namespace
void run_media_stash_options_smoke(const std::shared_ptr<backend::ChatBackend>& provider,
                                   const MediaStashSmokeActions& a) {
    require(provider && a.window && !a.output.isEmpty() && !a.reply.isEmpty(), "Owned media stash fixture missing");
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
    const auto live = a.composer();
    const QByteArray bytes("stash original\0payload", 22);
    const auto seed = [&](QString name, QString caption, QString reply = {}, std::optional<QByteArray> content = {},
                          bool silent = false) {
        a.seed({MediaStashFixtureFile{name, content.value_or(bytes), {}, silent, 0}}, caption, reply);
    };
    const auto pending = [&](const backend::MessageSendOptions& expected) {
        const auto actual = a.pendingOptions();
        if (!actual || *actual != expected) {
            std::cerr << "Stash file: " << a.state().name.toStdString()
                      << ", expected scheduled time: " << expected.scheduled_at_ms
                      << ", observed scheduled time: " << (actual ? actual->scheduled_at_ms : -1)
                      << ", expected silent: " << expected.silent
                      << ", observed silent: " << (actual ? actual->silent : -1)
                      << ", toast: " << a.toast().toStdString() << '\n';
        }
        require(actual && *actual == expected, "Actual pending file dropped send intent");
    };
    const auto complete = [&](std::size_t before, const backend::MessageSendOptions& expected, QString caption) {
        require(wait([&] { return !a.busy() && !a.state().exists && history().size() == before + 1; }),
                "Actual media stash option ACK missing");
        const auto last = history().back();
        require(last.silent == expected.silent && last.reply_to_message_id == expected.reply_to_message_id &&
                    last.scheduled_at_ms == expected.scheduled_at_ms &&
                    last.scheduled == (expected.scheduled_at_ms > 0) && last.text == caption.toStdString(),
                "Actual media stash canonical options/caption wrong");
        require(provider->fetch_attachment(last.attachment_id).content ==
                    std::string(bytes.constData(), std::size_t(bytes.size())),
                "Actual media stash original bytes changed");
        require(a.composer() == live, "Media stash send consumed newer live composer");
    };
    seed("silent-reply.bin", "Silent reply", a.reply);
    auto before = history().size();
    choose(a.menu(), "Send without sound");
    backend::MessageSendOptions expected{a.reply.toStdString(), true, 0};
    pending(expected);
    complete(before, expected, "Silent reply");
    seed("scheduled.bin", "Scheduled caption");
    before = history().size();
    choose(a.menu(), "Schedule message");
    require(wait([&] { return a.dialog() != nullptr; }), "Actual stash schedule dialog missing");
    require(a.window->grab().save(QDir(a.output).filePath("media-stash-schedule-runtime.png")),
            "Actual schedule composition capture failed");
    a.dialog()->reject();
    require(wait([&] { return !a.dialog(); }) && a.state().exists && !a.busy() && history().size() == before,
            "Schedule Cancel consumed media stash");
    choose(a.menu(), "Schedule message");
    require(wait([&] { return a.dialog() != nullptr; }), "Stash schedule reopen missing");
    const auto selected = a.date();
    a.submitDate();
    expected = {{}, false, selected};
    pending(expected);
    complete(before, expected, "Scheduled caption");
    seed("unsupported.bin", "Unsupported retained", a.reply);
    before = history().size();
    a.capability(false);
    choose(a.menu(), "Send without sound");
    require(!a.busy() && history().size() == before && a.state().exists && !a.state().options.silent &&
                a.state().bytes == bytes && a.state().caption == "Unsupported retained",
            "Unsupported media options lost payload/draft/intent or sent");
    a.capability(true);
    choose(a.menu(), "Send without sound");
    expected = {a.reply.toStdString(), true, 0};
    pending(expected);
    complete(before, expected, "Unsupported retained");
    // A read failure retains the exact chosen quiet/time/reply intent for retry.
    seed("failed-options.bin", "Failed options", a.reply, QByteArray{}, true);
    before = history().size();
    choose(a.menu(), "Schedule message");
    require(wait([&] { return a.dialog() != nullptr; }), "Failure schedule missing");
    const auto failureDate = a.date();
    a.submitDate();
    expected = {a.reply.toStdString(), true, failureDate};
    pending(expected);
    require(wait([&] { return !a.busy() && a.state().exists && !a.state().sending; }) && history().size() == before &&
                a.state().options == expected && a.state().caption == "Failed options",
            "Failed media option job lost retained intent/caption or invented ACK");
    a.repairPayload(bytes);
    choose(a.menu(), "Send message");
    pending(expected);
    complete(before, expected, "Failed options");
    seed("stale-menu.bin", "Stale menu");
    before = history().size();
    auto* stale = action(a.menu(), "Send without sound");
    a.invalidate();
    stale->trigger();
    a.close();
    require(!a.busy() && a.state().exists && history().size() == before, "Old actor stash menu sent");
    a.restore();
    seed("old-menu.bin", "Old menu");
    stale = action(a.menu(), "Send without sound");
    seed("replacement-menu.bin", "Replacement menu");
    stale->trigger();
    a.close();
    require(!a.busy() && a.state().name == "replacement-menu.bin" && history().size() == before,
            "Old menu sent replacement stash");
    seed("old-date.bin", "Old date");
    choose(a.menu(), "Schedule message");
    require(wait([&] { return a.dialog() != nullptr; }), "Replacement schedule missing");
    seed("replacement-date.bin", "Replacement date");
    a.submitDate();
    a.close();
    require(!a.busy() && a.state().name == "replacement-date.bin" && a.state().caption == "Replacement date" &&
                history().size() == before,
            "Old schedule sent replacement stash");
    seed("late-ack.bin", "Late ACK");
    choose(a.menu(), "Send without sound");
    seed("newer-stash.bin", "Newer stash");
    require(wait([&] { return !a.busy(); }) && history().size() == before + 1 && a.state().exists &&
                a.state().name == "newer-stash.bin" && a.state().caption == "Newer stash" &&
                !a.state().options.silent && a.composer() == live,
            "Late option ACK consumed newer stash/composer");
    std::cout << "[ok] actual media stash menu mouse/reply-silent-schedule/native submit-Cancel/pending-canonical "
                 "bytes/unsupported/failure intent retry/stale actor-menu-date/replacement/newer stash; real "
                 "server/durable outbox/general sheet/sticker options pending\n";
}
} // namespace telegram_like::client::app_desktop
