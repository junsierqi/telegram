#include "app_desktop/tests/call_replacement_smoke.h"

#include "calls/conference_link.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QPushButton>
#include <QThread>

#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

QWidget* visible_window(const char* name) {
    for (auto* window : QApplication::allWidgets()) {
        if (window->isVisible() && window->objectName() == QLatin1String(name)) {
            return window;
        }
    }
    return nullptr;
}

template <typename Condition>
void wait_until(Condition ready, const char* message) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 15000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QThread::msleep(2);
    }
    require(ready(), message);
}

} // namespace

void verify_call_replacement_workflow(const CallReplacementSmokeActions& actions) {
    const auto invitation = actions.peer->create_conference_link("Replacement conference fixture");
    require(invitation.ok && invitation.participants.empty(), "The replacement link fixture could not create");
    const auto url = telegram_like::client::calls::conference_invitation_url(
        {invitation.conference_id, invitation.link_token});
    require(url.has_value(), "The replacement fixture has no valid invitation");
    actions.open_invitation(QString::fromStdString(*url));
    wait_until([] { return visible_window("conferenceJoinBox"); }, "The embedded replacement confirmation did not appear");
    const QPointer box(visible_window("conferenceJoinBox"));
    auto* join = box ? box->findChild<QPushButton*>("conferenceJoinSubmit") : nullptr;
    auto* status = box ? box->findChild<QLabel*>("conferenceJoinStatus") : nullptr;
    require(join && status, "The real replacement confirmation did not open");
    wait_until([&] { return join->isEnabled(); }, "The replacement preview did not load");
    join->click();
    wait_until([&] { return box && join->isEnabled() && status->isVisible(); },
               "Failed old-call persistence did not retain an actionable join confirmation");
    require(actions.phone_window && actions.phone_window->isVisible()
                && actions.peer->get_call(actions.call_id).state == "accepted"
                && actions.peer->get_conference(invitation.conference_id).participants.empty()
                && !visible_window("conferenceWindow"),
            "A failed old-call end closed the phone panel or joined the new conference");
    actions.verify_old_media();
    if (!actions.evidence_dir.isEmpty()) {
        require(box->grab().save(QDir(actions.evidence_dir).filePath("real-call-replacement-retry.png")),
                "The real replacement retry render failed");
    }
    join->click();
    wait_until([&] {
        return !actions.phone_window
            && actions.peer->get_conference(invitation.conference_id).participants.size() == 1;
    }, "The replacement did not finish its old call and reach the new service membership");
    require(!visible_window("conferenceWindow"), "The owned fixture did not delay the actual join acknowledgement");
    const auto busy = actions.peer->create_conference("Pending replacement busy fixture", {actions.actor});
    require(busy.ok, "The pending replacement busy fixture could not ring");
    wait_until([&] {
        return actions.peer->get_conference(busy.conference_id).pending_invited_user_ids.empty();
    }, "A conference invitation was not rejected while replacement presentation was pending");
    require(!visible_window("nativeCallWindow")
                && actions.peer->get_conference(busy.conference_id).participants.size() == 1,
            "A pending replacement opened or joined another incoming call");
    require(actions.peer->end_conference(busy.conference_id, busy.revision).ok,
            "The pending replacement busy fixture could not end");
    wait_until([&] { return visible_window("conferenceWindow") && !actions.phone_window; },
               "Retrying did not replace the phone panel with its conference");
    const auto old_call = actions.peer->get_call(actions.call_id);
    const auto joined = actions.peer->get_conference(invitation.conference_id);
    require(old_call.ok && old_call.state == "ended" && joined.ok && joined.participants.size() == 1
                && joined.participants.front().user_id == actions.actor,
            "The desktop did not end the old call before joining its new conference");
    require(actions.peer->end_conference(invitation.conference_id, joined.revision).ok,
            "The replacement fixture could not end");
    wait_until([] { return !visible_window("conferenceWindow"); }, "The ended replacement conference remained open");
    std::cout << "[ok ] Calls retained live media after failed replacement and recovered a lost end reply before joining\n";
}

} // namespace telegram_like::client::app_desktop
