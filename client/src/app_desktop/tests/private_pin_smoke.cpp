#include "app_desktop/tests/private_pin_smoke.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QThread>
#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void settle() {
    QApplication::processEvents();
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void await(const std::function<bool()>& ready, const char* message) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 10000) {
        settle();
        QThread::msleep(5);
    }
    require(ready(), message);
}

void click(QWidget* button) {
    require(button && button->isEnabled(), "The actual pin control is unavailable");
    const QPointF local(button->rect().center()), global(button->mapToGlobal(local.toPoint()));
    QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(button, &press);
    QApplication::sendEvent(button, &release);
    settle();
}

QPushButton* confirm(QDialog* page) {
    if (page) {
        for (auto* button : page->findChildren<QPushButton*>()) {
            if (button->property("nativeStandardButton").toInt() == int(QMessageBox::Yes)) {
                return button;
            }
        }
    }
    return nullptr;
}

bool pinned(backend::ChatBackend& provider, const std::string& id) {
    const auto snapshot = provider.conversation_sync();
    require(snapshot.ok, "Actual native pin service readback failed");
    for (const auto& conversation : snapshot.conversations) {
        if (conversation.conversation_id == "conv_alice_bob") {
            for (const auto& message : conversation.messages) {
                if (message.message_id == id) {
                    return message.pinned;
                }
            }
        }
    }
    throw std::runtime_error("Actual native pin message disappeared");
}

} // namespace

void verify_private_pin(const PrivatePinSmokeActions& actions) {
    require(actions.host && actions.provider && actions.peer && actions.mirror, "Owned pin peers missing");
    const auto sent = actions.peer->send_message("conv_alice_bob", "Actual desktop private pin", false, 0);
    require(sent.ok, "Actual native pin fixture send failed");
    const auto id = sent.message_id;
    actions.refresh();
    actions.set_draft("Keep private pin draft");
    const auto capture = [&](QWidget* widget, const QString& name) {
        settle();
        require(widget && widget->grab().save(QDir(actions.output).filePath(name + ".png")),
                "Actual pin frame could not be captured");
    };
    const auto open = [&](bool desired) {
        const QPointer<QDialog> page(actions.open(desired, id));
        require(page && confirm(page), "Actual pin confirmation is missing");
        await([&] { return !page || confirm(page)->isEnabled(); }, "Authoritative pin context did not arrive");
        require(page, "Pin context lost its modal");
        return page;
    };
    auto page = open(true);
    auto* option = page->findChild<QCheckBox*>("pinForPeer");
    require(page->width() == 320 && option && !option->isChecked(), "Source private pin default changed");
    capture(page, "private-pin-default");
    page->reject();
    settle();
    require(!pinned(*actions.provider, id) && actions.draft() == "Keep private pin draft",
            "Cancel changed actual private pin or draft");

    page = open(true);
    actions.cover();
    click(confirm(page));
    require(!pinned(*actions.provider, id), "Covered private confirmation sent a request");
    actions.close();
    settle();
    page = open(true);
    actions.invalidate();
    click(confirm(page));
    require(page && page->findChild<QLabel*>("nativeMessageError") && !pinned(*actions.provider, id),
            "Stale private confirmation changed actual message");
    actions.restore();
    actions.close();
    settle();

    page = open(true);
    click(confirm(page));
    await([&] { return !page || !page->isVisible() || page->findChild<QLabel*>("nativeMessageError"); },
          "Actual private pin response did not finish");
    bool retried = false;
    if (page && page->isVisible()) {
        option = page->findChild<QCheckBox*>("pinForPeer");
        require(option && !option->isChecked() && option->isEnabled() && confirm(page)->isEnabled()
                && !pinned(*actions.provider, id) && !pinned(*actions.peer, id),
                "Denied private pin lost retry choice or fabricated success");
        capture(page, "private-pin-error-retained");
        retried = true;
        click(confirm(page));
    }
    await([&] { return !page || !page->isVisible(); }, "Private pin retry/readback failed");
    await([&] { return actions.bar_visible(); }, "Authoritative PinBar did not arrive");
    require(actions.local_pinned(id) && actions.bar_visible() && pinned(*actions.provider, id)
            && pinned(*actions.mirror, id) && !pinned(*actions.peer, id),
            "Actual private pin leaked to partner or did not update PinBar/mirror");
    capture(actions.host, "private-pin-own-bar");
    require(actions.open(true, id) == nullptr, "Already pinned actual message reopened a no-op confirmation");

    page = open(false);
    require(page->findChildren<QCheckBox*>().isEmpty(), "Direct unpin invented a private-scope checkbox");
    capture(page, "private-pin-unpin");
    click(confirm(page));
    await([&] { return !page || !page->isVisible(); }, "Actual global unpin did not finish");
    await([&] { return !actions.bar_visible(); }, "Authoritative PinBar did not clear");
    require(!actions.local_pinned(id) && !actions.bar_visible() && !pinned(*actions.peer, id),
            "Actual unpin retained stale PinBar");

    page = open(true);
    option = page->findChild<QCheckBox*>("pinForPeer");
    click(option);
    require(option->isChecked(), "Actual peer checkbox did not toggle");
    click(confirm(page));
    await([&] { return !page || !page->isVisible(); }, "Actual checked global pin did not finish");
    await([&] { return actions.bar_visible(); }, "Authoritative shared PinBar did not arrive");
    require(actions.local_pinned(id) && actions.bar_visible() && pinned(*actions.peer, id),
            "Checked private confirmation did not pin for both participants");
    capture(actions.host, "private-pin-both-bar");
    page = open(false);
    click(confirm(page));
    await([&] { return !page || !page->isVisible(); }, "Second global unpin did not finish");
    require(!pinned(*actions.mirror, id) && !pinned(*actions.peer, id), "Global unpin left partner pinned");
    page = open(true);
    click(confirm(page));
    await([&] { return !page || !page->isVisible(); }, "Final actual private pin did not finish");
    await([&] { return actions.bar_visible(); }, "Final authoritative PinBar did not arrive");
    require(actions.local_pinned(id) && actions.bar_visible() && !pinned(*actions.peer, id)
            && actions.draft() == "Keep private pin draft", "Final private state or composer draft lost");
    QFile result(QDir(actions.output).filePath("private-pin-result.json"));
    require(result.open(QIODevice::WriteOnly), "Actual pin report could not be saved");
    result.write(QJsonDocument(QJsonObject{{"actor", QString::fromStdString(actions.provider->user_id())},
        {"message_id", QString::fromStdString(id)}, {"only_me", true}, {"partner_unpinned", true},
        {"bar_visible", actions.bar_visible()}, {"denied_retry", retried}}).toJson());
    std::cout << "[ok] actual desktop private pin default/global/unpin/PinBar/mirror/guard/retry/readback/draft\n";
}

} // namespace telegram_like::client::app_desktop
