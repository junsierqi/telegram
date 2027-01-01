#include "app_desktop/tests/call_replacement_smoke.h"

#include "calls/conference_link.h"
#include "app_desktop/native_conference_media.h"

#include <QApplication>
#include <QColor>
#include <QImage>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QPushButton>
#include <QThread>

#include <iostream>
#include <set>
#include <stdexcept>
#include <string>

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

NativeConferenceMedia* conference_media(QWidget* window) {
    if (window) {
        for (auto* child : window->children()) {
            if (auto* media = dynamic_cast<NativeConferenceMedia*>(child)) {
                return media;
            }
        }
    }
    return nullptr;
}

void verify_pending_invitation_switch(const CallReplacementSmokeActions& actions) {
    const auto incoming = actions.peer->create_conference("Invitation switch ringing fixture", {actions.actor});
    require(incoming.ok, "The old invitation fixture did not ring");
    wait_until([] { return visible_window("nativeCallWindow"); }, "The old conference invitation did not present");
    const QPointer old_window(visible_window("nativeCallWindow"));
    const auto destination = actions.peer->create_conference_link("Invitation switch destination fixture");
    require(destination.ok, "The invitation switch destination could not create");
    const auto url = telegram_like::client::calls::conference_invitation_url(
        {destination.conference_id, destination.link_token});
    require(url.has_value(), "The invitation switch destination has no link");
    actions.open_invitation(QString::fromStdString(*url));
    wait_until([] { return visible_window("conferenceJoinBox"); }, "The invitation switch confirmation did not open");
    const QPointer confirmation(visible_window("conferenceJoinBox"));
    auto* join = confirmation->findChild<QPushButton*>("conferenceJoinSubmit");
    auto* status = confirmation->findChild<QLabel*>("conferenceJoinStatus");
    require(join && status, "The invitation switch confirmation has no join action");
    wait_until([&] { return join->isEnabled(); }, "The invitation switch preview did not load");
    join->click();
    wait_until([&] { return old_window && old_window->isEnabled() && join->isEnabled() && status->isVisible(); },
               "Failed invitation decline did not retain the old panel and new join retry");
    require(actions.peer->get_conference(destination.conference_id).participants.empty()
                && actions.peer->get_conference(incoming.conference_id).pending_invited_user_ids.size() == 1,
            "Failed invitation decline joined the next conference or stopped the old ring");
    if (!actions.evidence_dir.isEmpty()) {
        require(confirmation->grab().save(QDir(actions.evidence_dir).filePath("real-invitation-switch-retry.png")),
                "Invitation switch retry render failed");
    }
    join->click();
    wait_until([&] {
        return !old_window && visible_window("conferenceWindow")
            && actions.peer->get_conference(destination.conference_id).participants.size() == 1;
    }, "A lost invitation decline reply blocked the next conference");
    const auto old = actions.peer->get_conference(incoming.conference_id);
    require(old.ok && old.pending_invited_user_ids.empty() && old.participants.size() == 1
                && old.participants.front().user_id == actions.peer->user_id(),
            "Invitation replacement accepted the old ring or ended the caller's conference");
    require(actions.peer->end_conference(incoming.conference_id, old.revision).ok
                && actions.peer->end_conference(destination.conference_id, destination.revision).ok,
            "Invitation replacement fixtures could not end");
    wait_until([] { return !visible_window("conferenceWindow"); }, "The invitation switch destination did not close");
    std::cout << "[ok ] Calls retained failed incoming conference declines and recovered lost replies before switching\n";
}

void verify_conference_switch(const CallReplacementSmokeActions& actions, const backend::ConferenceResult& origin) {
    const QPointer old_window(visible_window("conferenceWindow"));
    require(old_window, "The old conference window is missing before switching");
    const auto owner_joined = actions.peer->join_conference(origin.conference_id, origin.link_token);
    require(owner_joined.ok, "The old conference owner could not join its peer");
    bool peer_ready = false;
    bool recovering = false;
    bool recovery_ready_observed = false;
    QByteArray received_by_peer;
    NativeConferenceMedia peer_media;
    peer_media.peer_status_changed = [&](const std::string&, const QString& status) {
        peer_ready = status == "Connected";
        if (recovering && peer_ready) {
            std::cout << "[conference-recovery] peer_connected=1\n";
        }
    };
    peer_media.audio_received = [&](const std::string&, QByteArray bytes) { received_by_peer = std::move(bytes); };
    const auto routes = actions.peer->conference_media_rendezvous(origin.conference_id);
    require(routes.ok && peer_media.start(routes, {}, {}, true), "The real old conference peer media did not start");
    peer_media.set_camera(true);
    std::set<std::string> peer_route_ids;
    for (const auto& peer : routes.peers) {
        peer_route_ids.insert(peer.route.call_id);
    }
    const auto ready = [&] {
        // Exercise the valid ordering where the owner reconnects before its peer.
        if (recovering && (!old_window || old_window->property("conferenceConnectedPeers").toInt() != 1)) {
            return false;
        }
        const auto current = actions.peer->conference_media_rendezvous(origin.conference_id);
        if (!current.ok) {
            return false;
        }
        std::set<std::string> next_routes;
        for (const auto& peer : current.peers) {
            next_routes.insert(peer.route.call_id);
        }
        if (next_routes != peer_route_ids) {
            std::cout << "[conference-recovery] route_changed=1 old_ready=" << (peer_ready ? "1" : "0")
                      << " owner_first=" << (recovering ? "1" : "0") << '\n';
            peer_ready = false;
            peer_route_ids = std::move(next_routes);
        }
        const bool current_ready = peer_media.update_peers(current) && peer_ready && old_window
            && old_window->property("conferenceConnectedPeers").toInt() == 1 && conference_media(old_window);
        if (recovering && current_ready && !recovery_ready_observed) {
            recovery_ready_observed = true;
            std::cout << "[conference-recovery] current_route_ready=1 owner_first=1\n";
        }
        return current_ready;
    };
    wait_until(ready, "The old conference media did not connect");
    if (actions.verify_media_probes) {
        actions.verify_media_probes();
        std::cout << "[ok ] Calls suspended settings microphone and camera probes during a real conference\n";
    }
    QImage frame(64, 48, QImage::Format_RGB32);
    frame.fill(QColor("#287ecc"));
    require(peer_media.send_video_frame(frame), "The old conference peer could not send video");
    wait_until([&] { return old_window->findChild<QLabel*>("conferenceVideo"); }, "The old conference video did not render");
    const auto revoked = actions.peer->revoke_conference_link(origin.conference_id, owner_joined.revision);
    require(revoked.ok && !revoked.link_available, "The old guest invitation could not revoke");
    const auto destination = actions.peer->create_conference_link("Conference switch destination fixture");
    require(destination.ok, "The next conference link could not create");
    const auto url = telegram_like::client::calls::conference_invitation_url(
        {destination.conference_id, destination.link_token});
    require(url.has_value(), "The next conference has no valid link");
    actions.open_invitation(QString::fromStdString(*url));
    wait_until([] { return visible_window("conferenceJoinBox"); }, "The conference switch confirmation did not open");
    const QPointer confirmation(visible_window("conferenceJoinBox"));
    auto* join = confirmation->findChild<QPushButton*>("conferenceJoinSubmit");
    auto* status = confirmation->findChild<QLabel*>("conferenceJoinStatus");
    require(join && status, "The next conference confirmation has no join action");
    wait_until([&] { return join->isEnabled(); }, "The next conference preview did not load");
    join->click();
    wait_until([&] { return old_window && old_window->isEnabled() && join->isEnabled() && status->isVisible(); },
               "Failed conference departure did not restore its old window and join retry");
    require(actions.peer->get_conference(destination.conference_id).participants.empty(),
            "Failed departure joined the next conference anyway");
    recovering = true;
    wait_until(ready, "The old conference did not reconnect after failed departure");
    require(!old_window->findChild<QLabel*>("conferenceVideo"), "Failed conference switching retained a stale video frame");
    received_by_peer.clear();
    const QByteArray after_failure(960, 'g');
    require(conference_media(old_window)->send_audio_frame(after_failure), "Recovered conference microphone could not send");
    wait_until([&] { return received_by_peer == after_failure; }, "Recovered conference audio did not cross the real relay");
    frame.fill(QColor("#dd9922"));
    require(peer_media.send_video_frame(frame), "Recovered conference video could not send");
    wait_until([&] { return old_window->findChild<QLabel*>("conferenceVideo"); }, "Recovered conference video did not render");
    if (!actions.evidence_dir.isEmpty()) {
        require(confirmation->grab().save(QDir(actions.evidence_dir).filePath("real-conference-switch-retry.png")),
                "Conference switch retry render failed");
    }
    join->click();
    wait_until([&] {
        return !old_window && visible_window("conferenceWindow")
            && actions.peer->get_conference(destination.conference_id).participants.size() == 1;
    }, "The checked conference switch did not present its destination");
    QElapsedTimer elapsed;
    elapsed.start();
    wait_until([&] { return elapsed.elapsed() >= 1200; }, "The stale refresh observation interval did not elapse");
    const auto old = actions.peer->get_conference(origin.conference_id);
    require(old.ok && !old.ended && old.participants.size() == 1
                && old.participants.front().user_id == actions.peer->user_id(),
            "The old window rejoined after switching or ended another participant's call");
    require(actions.peer->end_conference(origin.conference_id, old.revision).ok
                && actions.peer->end_conference(destination.conference_id, destination.revision).ok,
            "The switched conference fixtures could not end");
    wait_until([] { return !visible_window("conferenceWindow"); }, "The destination conference did not close");
    std::cout << "[ok ] Calls restored real conference media after failed leave and switched without stale rejoin\n";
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
    verify_conference_switch(actions, invitation);
    verify_pending_invitation_switch(actions);
    std::cout << "[ok ] Calls retained live media after failed replacement and recovered a lost end reply before joining\n";
}

} // namespace telegram_like::client::app_desktop
