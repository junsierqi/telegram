#include "app_desktop/tests/conference_invitation_smoke.h"

#include <QApplication>
#include <QAbstractButton>
#include <QDir>
#include <QElapsedTimer>
#include <QPointer>
#include <QPushButton>
#include <QThread>
#include <QLabel>

#include <iostream>
#include <algorithm>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

QWidget* visible_window(const char* name) {
    for (auto* widget : QApplication::topLevelWidgets()) {
        if (widget->isVisible() && widget->objectName() == QLatin1String(name)) {
            return widget;
        }
    }
    return nullptr;
}

template<typename Condition>
void wait_until(Condition condition, const char* message) {
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < 8000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QThread::msleep(2);
    }
    require(condition(), message);
}

} // namespace

void verify_incoming_conference_workflow(
        const std::shared_ptr<backend::ChatBackend>& peer, const std::string& actor,
        const QString& evidence_dir, QAbstractButton* call_action) {
    const auto other = qEnvironmentVariable("TELEGRAM_WORKFLOW_CONFERENCE_PEER").toStdString();
    require(!other.empty(), "The real conference summary fixture has no other participant");
    const auto incoming = peer->create_conference_with_options("Incoming conference fixture", {actor, other}, {actor});
    require(incoming.ok && incoming.participants.size() == 1, "The peer could not ring its conference");
    wait_until([] { return visible_window("nativeCallWindow"); }, "The incoming conference panel did not open");
    const QPointer panel(visible_window("nativeCallWindow"));
    auto* answer = panel->findChild<QPushButton*>("callAnswer");
    auto* camera = panel->findChild<QPushButton*>("callCamera");
    require(answer && camera && camera->isChecked(), "Incoming conference controls lost video intent");
    require(peer->get_conference(incoming.conference_id).participants.size() == 1,
            "Showing an incoming panel joined without consent");
    auto* summary = panel->findChild<QWidget*>("conferenceInvitationSummary");
    require(summary && summary->isVisible() && summary->property("participantCount").toInt() == 2
                && summary->accessibleName() == "2 participants"
                && summary->property("visibleParticipantIds").toStringList()
                    == QStringList({QString::fromStdString(peer->user_id()), QString::fromStdString(other)}),
            "The incoming conference omitted its authoritative participant summary");
    const int old_width = panel->width();
    panel->resize(400, 520);
    QCoreApplication::processEvents();
    require(summary->x() == (summary->parentWidget()->width() - summary->width()) / 2
                && summary->geometry().bottom() < panel->findChild<QWidget*>("callControls")->y(),
            "The incoming participant summary overlaps controls or loses its center at narrow width");
    panel->resize(old_width, 540);
    QCoreApplication::processEvents();
    const auto rendered = panel->grab().toImage();
    const auto origin = summary->mapTo(panel, QPoint(0, 0));
    const auto background = rendered.pixelColor(1, origin.y());
    for (const auto corner : {QPoint(0, 0), QPoint(summary->width() - 1, 0),
                              QPoint(0, summary->height() - 1), summary->rect().bottomRight()}) {
        require(rendered.pixelColor(origin + corner) == background,
                "The conference summary painted an opaque corner over the call background");
    }
    std::cout << "[ok ] Calls rendered authoritative other-participant identities without joining\n";

    if (!evidence_dir.isEmpty()) {
        require(panel->grab().save(QDir(evidence_dir).filePath("real-incoming-conference.png")),
                "The incoming conference render failed");
    }
    answer->click();
    wait_until([&] {
        return visible_window("conferenceWindow") && (!panel || !panel->isVisible());
    }, "Answering did not transfer the panel into its conference window");
    auto* joined_camera = visible_window("conferenceWindow")->findChild<QAbstractButton*>("conferenceCamera");
    require(joined_camera && joined_camera->isChecked(), "Answering lost the selected video intent");
    require(peer->get_conference(incoming.conference_id).participants.size() == 2,
            "Answering did not join the real conference");
    const QPointer active(visible_window("conferenceWindow"));
    require(call_action && call_action->isEnabled() && call_action->isVisible(),
            "The normal chat call action is not available for this workflow");
    call_action->click();
    QCoreApplication::processEvents();
    require(active && active->isVisible() && !visible_window("nativeCallWindow"),
            "Dialing from the chat header opened another call during a conference");
    const auto busy_phone = peer->call_invite(actor, {}, "audio");
    require(busy_phone.ok, "The incoming one-to-one busy fixture could not ring");
    wait_until([&] {
        const auto history = peer->list_call_history({}, 20);
        return history.ok && std::any_of(history.entries.begin(), history.entries.end(), [&](const auto& entry) {
            return entry.call_id == busy_phone.call_id && entry.outcome == "declined";
        });
    }, "The desktop did not reject a phone call while already in a conference");
    require(active && active->isVisible() && !visible_window("nativeCallWindow"),
            "The busy phone call replaced the existing conference");
    std::cout << "[ok ] Calls kept one active panel and returned real busy signaling across call types\n";

    const auto busy = peer->create_conference("Busy conference fixture", {actor});
    require(busy.ok && !busy.pending_invited_user_ids.empty(), "The busy fixture did not ring");
    wait_until([&] {
        const auto state = peer->get_conference(busy.conference_id);
        return state.ok && state.pending_invited_user_ids.empty();
    }, "The desktop did not decline a conference while already in a call");
    require(peer->get_conference(busy.conference_id).participants.size() == 1,
            "The busy receiver joined another conference");
    require(peer->end_conference(busy.conference_id, busy.revision).ok
                && peer->end_conference(incoming.conference_id, incoming.revision).ok,
            "The peer could not end its incoming conference fixtures");
    wait_until([] { return !visible_window("conferenceWindow"); }, "The ended conference window remained open");

    const auto declined = peer->create_conference("Declined conference fixture", {actor});
    require(declined.ok, "The conference decline fixture could not create");
    wait_until([] { return visible_window("nativeCallWindow"); }, "The conference decline panel did not open");
    auto* decline = visible_window("nativeCallWindow")->findChild<QPushButton*>("callHangup");
    require(decline, "The incoming conference had no decline control");
    decline->click();
    wait_until([&] {
        const auto state = peer->get_conference(declined.conference_id);
        return state.ok && state.pending_invited_user_ids.empty();
    }, "Declining did not clear real conference ringing");
    require(peer->get_conference(declined.conference_id).participants.size() == 1
                && peer->end_conference(declined.conference_id, declined.revision).ok,
            "Declining joined or stranded the conference");
    std::cout << "[ok ] Calls answered and declined incoming conferences and rejected a busy invitation\n";
}

} // namespace telegram_like::client::app_desktop
