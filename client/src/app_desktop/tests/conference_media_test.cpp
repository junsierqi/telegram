#include "app_desktop/native_conference_media.h"
#include "app_desktop/platform/global_shortcut.h"
#include "app_desktop/calls/conference_window.h"
#include "app_desktop/calls/conference_link_box.h"
#include "app_desktop/calls/conference_join_box.h"
#include "app_desktop/calls/conference_invitation_controller.h"
#include "app_desktop/calls/conference_invitation_summary.h"
#include "calls/conference_link.h"
#include "media/pcm_audio.h"
#include "transport/control_plane_client.h"

#include <QElapsedTimer>
#include <QDialog>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QRadioButton>
#include <QScrollArea>
#include <QSettings>
#include <QSlider>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QEvent>
#include <QApplication>
#include <QClipboard>
#include <QLineEdit>
#include <QLabel>
#include <QAbstractButton>
#include <QFontDatabase>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QThread>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>

namespace {
namespace backend = telegram_like::client::backend;
namespace desktop = telegram_like::client::app_desktop;
namespace media = telegram_like::client::media;
namespace transport = telegram_like::client::transport;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

template<typename Condition>
void wait_until(Condition condition, const char* message, int timeout_ms = 5000) {
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < timeout_ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QThread::msleep(2);
    }
    require(condition(), message);
}

QByteArray audio_frame(int sample) {
    QByteArray frame(media::call_audio_frame_bytes, '\0');
    for (int offset = 0; offset < frame.size(); offset += 2) {
        frame[offset] = static_cast<char>(sample & 0xff);
        frame[offset + 1] = static_cast<char>((static_cast<unsigned int>(sample) >> 8) & 0xff);
    }
    return frame;
}

class DelayedJoinClient final : public transport::ControlPlaneClient {
public:
    backend::ConferenceResult join_conference(const std::string& id, const std::string& token) override {
        auto result = ControlPlaneClient::join_conference(id, token);
        if (result.ok && joins_.fetch_add(1) == 0) {
            first_join_received.store(true);
            std::unique_lock lock(mutex_);
            delay_timed_out.store(!wakeup_.wait_for(lock, std::chrono::seconds(5), [this] { return released_; }));
        }
        return result;
    }

    backend::ConferenceResult leave_conference(const std::string& id) override {
        auto result = ControlPlaneClient::leave_conference(id);
        cleanup_finished.store(true);
        return result;
    }

    backend::AckResult release_conference_membership(const std::string& id, std::uint64_t membership) override {
        auto result = ControlPlaneClient::release_conference_membership(id, membership);
        cleanup_finished.store(true);
        return result;
    }

    void release_first_join() {
        {
            std::lock_guard lock(mutex_);
            released_ = true;
        }
        wakeup_.notify_all();
    }

    std::atomic<bool> first_join_received = false;
    std::atomic<bool> cleanup_finished = false;
    std::atomic<bool> delay_timed_out = false;

private:
    std::atomic<int> joins_ = 0;
    std::mutex mutex_;
    std::condition_variable wakeup_;
    bool released_ = false;
};
} // namespace

int main(int argc, char** argv) {
    QApplication application(argc, argv);
    application.setQuitOnLastWindowClosed(false);
    QTemporaryDir settings_directory;
    if (!settings_directory.isValid()) {
        return 1;
    }
    QCoreApplication::setOrganizationName("ConferenceMediaFixture");
    QCoreApplication::setApplicationName("ConferenceMediaFixture");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_directory.path());
    try {
        require(QFontDatabase::addApplicationFont(
                    "client/src/app_desktop/assets/native/fonts/OpenSans-Regular.ttf") >= 0,
                "Pinned test font could not load");
        application.setFont(QFont("Open Sans", 10));
        require(argc == 2, "Usage: conference_media_test port");
        bool parsed = false;
        const auto port = QString::fromLocal8Bit(argv[1]).toInt(&parsed);
        require(parsed && port > 0 && port <= 65535, "Invalid fixture port");
        std::array<std::shared_ptr<transport::ControlPlaneClient>, 3> clients;
        std::array<std::string, 3> users;
        std::array<std::string, 3> names{"alice", "bob", "conference_guest"};
        for (int index = 0; index < 3; ++index) {
            clients[index] = std::make_shared<transport::ControlPlaneClient>();
            clients[index]->set_timeout_ms(5000);
            require(clients[index]->connect("127.0.0.1", static_cast<unsigned short>(port)), "Connect failed");
            const auto login = clients[index]->login(names[index], names[index] + "_pw", "qt-conference-" + names[index]);
            require(login.ok, "Login failed");
            users[index] = login.user_id;
        }
        {
            const auto ringing = clients[0]->create_conference("Controller recovery", {users[1], users[2]});
            require(ringing.ok, "Controller recovery fixture could not create");
            desktop::ConferenceWindowOptions options;
            options.provider = clients[2];
            options.actor_user_id = users[2];
            desktop::ConferenceInvitationController controller(options);
            std::map<std::string, backend::ConferenceCallInvitation> observed;
            controller.changed = [&](const auto& invitation) { observed[invitation.invitation_id] = invitation; };
            wait_until([&] { return !observed.empty(); }, "The controller did not recover offline ringing");
            const auto invitation = observed.begin()->second;
            require(invitation.state == "ringing" && invitation.conference_id == ringing.conference_id,
                    "The controller recovered the wrong incoming conference");
            require(invitation.other_participants.size() == 2
                        && invitation.other_participants.front().user_id == users[0]
                        && invitation.other_participants.back().user_id == users[1],
                    "The recovered invitation lost its authoritative participant identities");
            QWidget summary_body;
            summary_body.resize(720, 540);
            const auto avatar = [](const std::string&, const QString&, int size) {
                QPixmap image(size, size);
                image.fill(QColor("#5294d8"));
                return image;
            };
            desktop::ConferenceInvitationSummary summary(invitation, avatar, &summary_body);
            summary_body.show();
            require(summary.isVisible() && summary.property("participantCount").toInt() == 2,
                    "A multi-person incoming call omitted its participant pill");
            auto one = invitation;
            one.other_participants.resize(1);
            desktop::ConferenceInvitationSummary single(one, avatar, &summary_body);
            require(single.isHidden(), "A single other participant incorrectly showed the summary");
            auto many = invitation;
            many.other_participants.push_back({"fixture_extra_one", "Extra One"});
            many.other_participants.push_back({"fixture_extra_two", "Extra Two"});
            desktop::ConferenceInvitationSummary four(many, avatar, &summary_body);
            const auto shown = four.property("visibleParticipantIds").toStringList();
            require(shown.size() == 3 && !shown.contains(QString::fromStdString(invitation.caller_user_id))
                        && four.accessibleName() == "4 participants",
                    "The source participant avatar limit or caller exclusion is missing");

            require(clients[2]->decline_conference_invitation(invitation.invitation_id, "declined").ok,
                    "Controller recovery fixture could not decline");
            wait_until([&] { return observed.at(invitation.invitation_id).state == "declined"; },
                       "Polling did not recover a terminal state without a push handler");
            controller.observe(invitation);
            require(observed.at(invitation.invitation_id).state == "declined",
                    "An old pending response revived terminal ringing");
            require(clients[0]->end_conference(ringing.conference_id, ringing.revision).ok,
                    "Controller recovery fixture could not end");
        }
        desktop::ConferenceWindowOptions confirmation_options;
        confirmation_options.provider = clients[2];
        confirmation_options.actor_user_id = users[2];
        confirmation_options.background = Qt::white;
        confirmation_options.text = QColor("#222222");
        confirmation_options.muted = QColor("#888888");
        confirmation_options.button_background = QColor("#eeeeee");
        const auto confirmation_call = clients[0]->create_conference("Link confirmation", {});
        require(confirmation_call.ok, "Confirmation fixture creation failed");
        QPointer confirmation = new desktop::ConferenceJoinBox(confirmation_options,
            {confirmation_call.conference_id, confirmation_call.link_token});
        backend::ConferenceResult confirmed;
        confirmation->joined = [&](backend::ConferenceResult result, std::string token) {
            require(token == confirmation_call.link_token, "Confirmation changed the invitation credential");
            confirmed = std::move(result);
        };
        confirmation->show();
        auto* join_confirmation = confirmation->findChild<QPushButton*>("conferenceJoinSubmit");
        wait_until([&] { return join_confirmation->isEnabled(); }, "The invitation summary did not load");
        const auto confirmation_logo = confirmation->findChild<QLabel*>("conferenceJoinLogo")->pixmap().toImage();
        const int logo_scale = qRound(confirmation_logo.devicePixelRatio());
        int white_pixels = 0;
        for (int y = 8 * logo_scale; y < 56 * logo_scale; ++y) {
            for (int x = 8 * logo_scale; x < 56 * logo_scale; ++x) {
                const auto color = confirmation_logo.pixelColor(x, y);
                if (color.red() > 240 && color.green() > 240 && color.blue() > 240) {
                    ++white_pixels;
                }
            }
        }
        require(white_pixels > 100 * logo_scale * logo_scale && white_pixels < 1600 * logo_scale * logo_scale,
                "The conference logo was missing or rendered as an opaque square");
        require(clients[0]->get_conference(confirmation_call.conference_id).participants.size() == 1,
                "The confirmation joined before consent");
        const auto preview_evidence = qEnvironmentVariable("TELEGRAM_CONFERENCE_PREVIEW_EVIDENCE");
        if (!preview_evidence.isEmpty()) {
            require(confirmation->grab().save(preview_evidence), "Confirmation screenshot failed");
        }
        join_confirmation->click();
        wait_until([&] { return confirmed.ok && !confirmation; }, "Explicit confirmation did not join");
        require(confirmed.participants.size() == 2, "Confirmed membership was not returned");
        require(clients[2]->leave_conference(confirmation_call.conference_id).ok,
                "Confirmed participant could not leave");
        require(clients[0]->end_conference(confirmation_call.conference_id, confirmation_call.revision).ok,
                "The confirmed call did not end");
        const auto cancelled_confirmation_call = clients[0]->create_conference_link("Cancelled confirmation");
        auto cancellation_state = std::make_shared<std::atomic<int>>(0);
        clients[0]->set_push_handler([cancellation_state, id = cancelled_confirmation_call.conference_id](
                const std::string&, const std::string& event) {
            const auto update = transport::parse_conference_state_event(event);
            if (!update.ok || update.conference_id != id) {
                return;
            }
            if (!update.participants.empty()) {
                cancellation_state->store(1);
            } else if (cancellation_state->load() == 1) {
                cancellation_state->store(2);
            }
        });
        QPointer cancelled_confirmation = new desktop::ConferenceJoinBox(confirmation_options,
            {cancelled_confirmation_call.conference_id, cancelled_confirmation_call.link_token});
        bool cancelled_callback = false;
        cancelled_confirmation->joined = [&](backend::ConferenceResult, std::string) { cancelled_callback = true; };
        cancelled_confirmation->show();
        auto* cancelled_submit = cancelled_confirmation->findChild<QPushButton*>("conferenceJoinSubmit");
        wait_until([&] { return cancelled_submit->isEnabled(); }, "Cancellation summary did not load");
        cancelled_submit->click();
        cancelled_confirmation->reject();
        wait_until([&] { return !cancelled_confirmation && cancellation_state->load() == 2; },
                   "Closing a submitted confirmation left live membership");
        require(!cancelled_callback, "A canceled confirmation opened a late call");
        require(clients[0]->get_conference(cancelled_confirmation_call.conference_id).participants.empty(),
                "The canceled confirmation retained a participant");
        clients[0]->set_push_handler({});
        require(clients[0]->end_conference(cancelled_confirmation_call.conference_id,
                    cancelled_confirmation_call.revision).ok, "The canceled confirmation fixture did not end");
        std::cout << "[ok] invitation preview, explicit consent and canceled join cleanup\n";
        const auto overlapping_call = clients[0]->create_conference_link("Overlapping confirmations");
        require(overlapping_call.ok, "The overlapping confirmation fixture did not create");
        auto delayed_client = std::make_shared<DelayedJoinClient>();
        delayed_client->set_timeout_ms(5000);
        require(delayed_client->connect("127.0.0.1", static_cast<unsigned short>(port)),
                "Overlapping confirmation client could not connect");
        require(delayed_client->login("conference_guest", "conference_guest_pw", "delayed-confirmation").ok,
                "Overlapping confirmation client could not authenticate");
        auto overlapping_options = confirmation_options;
        overlapping_options.provider = delayed_client;
        QPointer previous_confirmation = new desktop::ConferenceJoinBox(overlapping_options,
            {overlapping_call.conference_id, overlapping_call.link_token});
        previous_confirmation->show();
        auto* previous_submit = previous_confirmation->findChild<QPushButton*>("conferenceJoinSubmit");
        wait_until([&] { return previous_submit->isEnabled(); }, "The previous confirmation did not load");
        previous_submit->click();
        wait_until([&] { return delayed_client->first_join_received.load(); },
                   "The previous confirmation did not reach the service");
        previous_confirmation->reject();
        wait_until([&] { return !previous_confirmation; }, "The previous confirmation did not close");
        QPointer replacement_confirmation = new desktop::ConferenceJoinBox(overlapping_options,
            {overlapping_call.conference_id, overlapping_call.link_token});
        backend::ConferenceResult replacement_membership;
        replacement_confirmation->joined = [&](backend::ConferenceResult result, std::string) {
            replacement_membership = std::move(result);
        };
        replacement_confirmation->show();
        auto* replacement_submit = replacement_confirmation->findChild<QPushButton*>("conferenceJoinSubmit");
        wait_until([&] { return replacement_submit->isEnabled(); }, "The replacement confirmation did not load");
        replacement_submit->click();
        wait_until([&] { return replacement_membership.ok && !replacement_confirmation; },
                   "The replacement confirmation did not join");
        require(!delayed_client->delay_timed_out.load(), "The owned join delay expired before replacement");
        delayed_client->release_first_join();
        wait_until([&] { return delayed_client->cleanup_finished.load(); },
                   "The previous confirmation did not finish its cleanup");
        require(clients[0]->get_conference(overlapping_call.conference_id).participants.size() == 1,
                "A canceled old confirmation removed a newer accepted membership");
        require(delayed_client->leave_conference(overlapping_call.conference_id).ok,
                "The replacement membership could not leave");
        require(clients[0]->end_conference(overlapping_call.conference_id, overlapping_call.revision).ok,
                "The overlapping confirmation fixture did not end");
        std::cout << "[ok] superseded confirmation cleanup preserved the newer accepted membership\n";
        const auto retained_call = clients[0]->create_conference_link("Retained membership");
        const auto retained_membership = delayed_client->join_conference(
            retained_call.conference_id, retained_call.link_token);
        require(retained_membership.ok && retained_membership.local_membership_id,
                "The retained membership did not receive local ownership");
        delayed_client->cleanup_finished.store(false);
        QPointer redundant_confirmation = new desktop::ConferenceJoinBox(overlapping_options,
            {retained_call.conference_id, retained_call.link_token});
        redundant_confirmation->show();
        auto* redundant_submit = redundant_confirmation->findChild<QPushButton*>("conferenceJoinSubmit");
        wait_until([&] { return redundant_submit->isEnabled(); }, "The redundant confirmation did not load");
        redundant_submit->click();
        redundant_confirmation->reject();
        wait_until([&] { return !redundant_confirmation && delayed_client->cleanup_finished.load(); },
                   "The redundant confirmation did not release its own claim");
        require(clients[0]->get_conference(retained_call.conference_id).participants.size() == 1,
                "Canceling a redundant join removed the already accepted membership");
        require(delayed_client->release_conference_membership(retained_call.conference_id,
                    retained_membership.local_membership_id).ok,
                "The retained view could not release its final membership");
        require(clients[0]->get_conference(retained_call.conference_id).participants.empty(),
                "Releasing the last local claim retained a participant");
        require(clients[0]->end_conference(retained_call.conference_id, retained_call.revision).ok,
                "The retained membership fixture did not end");
        const auto conference = clients[0]->create_conference("Native media fixture", {users[1]});
        require(conference.ok && conference.media_available, "Native conference creation failed");
        require(clients[1]->join_conference(conference.conference_id, {}).ok
                    && clients[2]->join_conference(conference.conference_id, conference.link_token).ok,
                "Native conference join failed");
        std::array<backend::ConferenceMediaResult, 3> routes;
        std::array<std::unique_ptr<desktop::NativeConferenceMedia>, 3> engines;
        std::array<std::set<std::string>, 3> connected;
        std::array<std::map<std::string, QByteArray>, 3> received;
        std::array<std::set<std::string>, 3> videos;
        std::array<bool, 3> mixed{};
        for (int index = 0; index < 3; ++index) {
            routes[index] = clients[index]->conference_media_rendezvous(conference.conference_id);
            require(routes[index].ok && routes[index].peers.size() == 2, "Native media assignment failed");
            engines[index] = std::make_unique<desktop::NativeConferenceMedia>();
            engines[index]->peer_status_changed = [&, index](std::string user_id, const QString& status) {
                if (status == "Connected") {
                    connected[index].insert(std::move(user_id));
                }
            };
            engines[index]->audio_received = [&, index](std::string user_id, QByteArray pcm) {
                received[index][std::move(user_id)] = std::move(pcm);
            };
            engines[index]->video_received = [&, index](std::string user_id, const QImage& image) {
                if (!image.isNull() && image.width() == 320 && image.height() == 240
                        && image.pixelColor(160, 120).green() > 180) {
                    videos[index].insert(std::move(user_id));
                }
            };
            engines[index]->mixed_audio = [&, index](const QByteArray& pcm) {
                const int sum = 6000 - (index + 1) * 1000;
                if (pcm == audio_frame(sum)) {
                    mixed[index] = true;
                }
            };
            require(engines[index]->start(routes[index], {}, {}, true), "Synthetic conference start failed");
            engines[index]->set_camera(true);
        }
        wait_until([&] { return connected[0].size() == 2 && connected[1].size() == 2 && connected[2].size() == 2; },
                   "Native transports did not register all peer routes");
        for (int index = 0; index < 3; ++index) {
            require(engines[index]->send_audio_frame(audio_frame((index + 1) * 1000)), "Native audio send failed");
        }
        wait_until([&] { return received[0].size() == 2 && received[1].size() == 2 && received[2].size() == 2; },
                   "Native encrypted audio lost a peer");
        for (int first = 0; first < 3; ++first) {
            for (int second = 0; second < 3; ++second) {
                if (first != second) {
                    require(received[first].at(users[second]) == audio_frame((second + 1) * 1000),
                            "Native decryption changed PCM bytes");
                }
            }
        }
        wait_until([&] {
            for (int index = 0; index < 3; ++index) {
                engines[index]->send_audio_frame(audio_frame((index + 1) * 1000));
            }
            return mixed[0] && mixed[1] && mixed[2];
        }, "Native playback did not mix both remote speakers");
        // Finish the preceding playback test before collecting this processor's frames.
        // The transport rejects older packet sequences after this distinct marker.
        const auto capture_marker = audio_frame(-12345);
        require(engines[0]->send_audio_frame(capture_marker), "The microphone test boundary could not send");
        wait_until([&] { return received[1].contains(users[0]) && received[1].at(users[0]) == capture_marker; },
                   "The previous audio stream did not reach its test boundary");
        require(engines[0]->set_noise_suppression(true) && engines[0]->noise_suppression_enabled(),
                "Microphone noise suppression could not initialize");
        const auto previous_audio = engines[1]->audio_received;
        int filtered_frames = 0;
        double filtered_energy = 0.;
        double original_energy = 0.;
        engines[1]->audio_received = [&](const std::string& user_id, const QByteArray& pcm) {
            if (user_id != users[0]) {
                return;
            }
            ++filtered_frames;
            if (filtered_frames > 300) {
                for (int offset = 0; offset < pcm.size(); offset += 2) {
                    const double sample = media::read_pcm_sample(
                        {pcm.constData(), static_cast<std::size_t>(pcm.size())}, offset);
                    filtered_energy += sample * sample;
                }
            }
        };
        std::uint32_t noise_random = 42;
        QByteArray noise_frame(media::call_audio_frame_bytes, '\0');
        for (int frame = 0; frame < 400; ++frame) {
            std::string samples(media::call_audio_frame_bytes, '\0');
            for (int index = 0; index < media::call_audio_frame_samples; ++index) {
                noise_random = noise_random * 1664525u + 1013904223u;
                const int sample = static_cast<int>((noise_random >> 16) % 2001) - 1000;
                media::write_pcm_sample(samples, index * 2, sample);
                if (frame >= 300) {
                    original_energy += static_cast<double>(sample) * sample;
                }
            }
            noise_frame = QByteArray(samples.data(), static_cast<qsizetype>(samples.size()));
            require(engines[0]->send_capture_frame(noise_frame), "Filtered microphone audio could not send");
            wait_until([&] { return filtered_frames > frame; }, "Filtered encrypted audio did not reach its peer");
        }
        std::cout << "Filtered capture frames: " << filtered_frames
                  << ", noise energy ratio: " << filtered_energy / original_energy << '\n';
        require(filtered_frames == 400, "The capture test counted audio outside its marked stream");
        require(filtered_energy < original_energy * .25,
                "The encrypted capture path did not suppress stationary microphone noise");
        require(engines[0]->set_noise_suppression(false) && !engines[0]->noise_suppression_enabled(),
                "Noise suppression could not switch off without restarting the call");
        engines[1]->audio_received = previous_audio;
        received[1].clear();
        require(engines[0]->send_capture_frame(noise_frame), "Unprocessed microphone audio could not send");
        wait_until([&] { return received[1].contains(users[0]) && received[1].at(users[0]) == noise_frame; },
                   "Disabling noise suppression did not restore exact capture bytes");
        std::cout << "[ok] real encrypted microphone suppression and exact disabled capture bytes\n";
        QImage image(320, 240, QImage::Format_RGB32);
        image.fill(QColor(30, 220, 60));
        for (auto& engine : engines) {
            require(engine->send_video_frame(image), "Native video send failed");
        }
        wait_until([&] { return videos[0].size() == 2 && videos[1].size() == 2 && videos[2].size() == 2; },
                   "Native encrypted video lost a peer");
        engines[0]->set_muted(true);
        require(engines[0]->set_devices("alternate-input", "alternate-output")
                    && engines[0]->set_devices("alternate-input", "alternate-output"),
                "A live conference could not switch audio devices idempotently");
        require(!engines[0]->send_audio_frame(audio_frame(1000)), "Changing devices unmuted the conference");
        static_cast<void>(engines[0]->take_input_level());
        require(!engines[0]->send_audio_frame(audio_frame(16384)) && engines[0]->take_input_level() == .5f
                    && engines[0]->take_input_level() == 0.f,
                "Muted input metering sent audio, lost its amplitude or retained consumed samples");

        received[0].clear();
        require(engines[1]->send_audio_frame(audio_frame(6000)), "Remote audio stopped during a device switch");
        wait_until([&] {
            const auto found = received[0].find(users[1]);
            return found != received[0].end() && found->second == audio_frame(6000);
        }, "A device switch discarded the live encrypted transport");
        require(received[0].at(users[1]) == audio_frame(6000), "A device switch changed incoming PCM bytes");
        require(engines[0]->take_input_level() == 0.f, "Remote playback entered the local microphone meter");

        require(engines[0]->set_devices({}, {}), "The conference could not return to default devices");
        require(!engines[0]->send_audio_frame(audio_frame(1000)), "Muted conference still sent microphone audio");
        require(engines[0]->update_peers(routes[0]), "An unchanged roster reset working routes");
        auto wrong_room = routes[0];
        wrong_room.conference_id = "different-account-room";
        require(!engines[0]->update_peers(wrong_room), "A different conference replaced a live session");
        const auto renewed = clients[0]->conference_media_rendezvous(conference.conference_id, true);
        require(renewed.ok && renewed.peers.size() == 2
                    && renewed.peers.front().route.call_id != routes[0].peers.front().route.call_id
                    && renewed.peers.front().route.key_b64 != routes[0].peers.front().route.key_b64
                    && renewed.peers.front().route.registration != routes[0].peers.front().route.registration,
                "Media reconnect did not restart its pair identities and keys");
        connected[0].clear();
        require(engines[0]->update_peers(renewed), "Native media could not replace its UDP sockets");
        for (int index = 1; index < 3; ++index) {
            const auto update = clients[index]->conference_media_rendezvous(conference.conference_id);
            connected[index].erase(users[0]);
            require(update.ok && engines[index]->update_peers(update), "The remote peer could not restart its media stream");
        }
        wait_until([&] {
            return connected[0].size() == 2
                && connected[1].size() == 2 && connected[2].size() == 2;
        }, "Renewed native routes could not register");
        received[0].clear();
        received[1].clear();
        engines[0]->set_muted(false);
        require(engines[0]->send_audio_frame(audio_frame(7000))
                    && engines[1]->send_audio_frame(audio_frame(8000)), "Reconnected audio send failed");
        wait_until([&] {
            return received[0].contains(users[1]) && received[1].contains(users[0]);
        }, "Reconnected native routes did not deliver both directions");
        require(received[0].at(users[1]) == audio_frame(8000)
                    && received[1].at(users[0]) == audio_frame(7000), "Reconnected PCM changed bytes");
        require(clients[2]->leave_conference(conference.conference_id).ok, "Native leave failed");
        for (int index = 0; index < 2; ++index) {
            const auto update = clients[index]->conference_media_rendezvous(conference.conference_id);
            require(update.ok && update.peers.size() == 1 && engines[index]->update_peers(update),
                    "Native roster did not remove a departed peer");
        }
        // A queued playback callback can close its window and destroy the
        // media engine. The timer must return without touching freed state.
        engines[2]->mixed_audio = [&](const QByteArray&) { engines[2].reset(); };
        wait_until([&] { return !engines[2]; }, "Destruction callback did not run");
        require(clients[0]->end_conference(conference.conference_id, conference.revision).ok,
                "Native conference end failed");
        for (auto& engine : engines) {
            engine.reset();
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        const auto invitation = clients[0]->create_conference_link("Link integration");
        require(invitation.ok && invitation.participants.empty(), "Link creation joined a call");
        desktop::ConferenceWindowOptions link_options;
        link_options.provider = clients[0];
        link_options.actor_user_id = users[0];
        QPointer link_box = new desktop::ConferenceLinkBox(link_options, invitation);
        link_box->show();
        link_box->findChild<QPushButton*>("conferenceLinkCopy")->click();
        const auto old_url = QApplication::clipboard()->text();
        require(telegram_like::client::calls::parse_conference_invitation(old_url.toStdString()).has_value(),
                "Call link copy did not contain a valid invitation");
        link_box->findChild<QPushButton*>("conferenceLinkRotate")->click();
        wait_until([&] { return link_box->findChild<QLineEdit*>("conferenceLinkValue")->text() != old_url; },
                   "Link rotation did not update the visible URL");
        auto fresh_url = link_box->findChild<QLineEdit*>("conferenceLinkValue")->text();
        const auto before_external_rotation = clients[0]->get_conference(invitation.conference_id);
        require(clients[0]->rotate_conference_link(invitation.conference_id, before_external_rotation.revision).ok,
                "External link rotation failed");
        wait_until([&] {
            return link_box->findChild<QLineEdit*>("conferenceLinkValue")->text().isEmpty()
                && !link_box->findChild<QPushButton*>("conferenceLinkCopy")->isEnabled();
        }, "The link box kept advertising a secret replaced on another device");
        link_box->findChild<QPushButton*>("conferenceLinkRotate")->click();
        wait_until([&] { return !link_box->findChild<QLineEdit*>("conferenceLinkValue")->text().isEmpty(); },
                   "The owner could not create a replacement link");
        fresh_url = link_box->findChild<QLineEdit*>("conferenceLinkValue")->text();
        int shared_acknowledgements = 0;
        link_box->message_sent = [&](const std::string& id, const auto& message) {
            require(id == "conv_alice_bob" && message.ok && message.text == fresh_url.toStdString(),
                    "The share callback lost its canonical service message");
            ++shared_acknowledgements;
        };
        require(clients[1]->join_conference(invitation.conference_id, invitation.link_token).error_code
                    == "call_participant_denied", "The UI retained a revoked call link");
        link_box->findChild<QPushButton*>("conferenceLinkShare")->click();
        auto* share_box = link_box->findChild<QDialog*>("conferenceLinkShareBox");
        auto* chats = share_box ? share_box->findChild<QListWidget*>("conferenceShareChats") : nullptr;
        require(chats, "Real call link share picker did not open");
        wait_until([&] { return chats->count() > 0; }, "The share picker did not load real conversations");
        bool selected = false;
        for (int row = 0; row < chats->count(); ++row) {
            if (chats->item(row)->data(Qt::UserRole).toString() == "conv_alice_bob") {
                chats->item(row)->setSelected(true);
                selected = true;
            }
        }
        require(selected, "Share fixture conversation missing");
        QPointer share_guard(share_box);
        share_box->findChild<QPushButton*>("conferenceShareSend")->click();
        wait_until([&] { return !share_guard && shared_acknowledgements == 1; },
                   "The shared call link did not receive a service ACK");
        const auto delivered = clients[1]->conversation_sync();
        bool found_link = false;
        for (const auto& chat : delivered.conversations) {
            for (const auto& message : chat.messages) {
                found_link = found_link || message.text == fresh_url.toStdString();
            }
        }
        require(found_link, "The recipient did not receive the actual call link");
        link_box->findChild<QPushButton*>("conferenceLinkShare")->click();
        auto* closing_share = link_box->findChild<QDialog*>("conferenceLinkShareBox");
        auto* closing_chats = closing_share->findChild<QListWidget*>("conferenceShareChats");
        wait_until([&] { return closing_chats->count() > 0; }, "Closing share fixture did not load");
        for (int row = 0; row < closing_chats->count(); ++row) {
            if (closing_chats->item(row)->data(Qt::UserRole).toString() == "conv_alice_bob") {
                closing_chats->item(row)->setSelected(true);
            }
        }
        closing_share->findChild<QPushButton*>("conferenceShareSend")->click();
        closing_share->reject();
        wait_until([&] { return shared_acknowledgements == 2; },
                   "Closing the picker lost the ACK of an already submitted share");
        bool joined_from_link = false;
        link_box->joined = [&](const auto& result, const auto& token) {
            joined_from_link = result.ok && !token.empty() && result.participants.size() == 1;
        };
        link_box->findChild<QPushButton*>("conferenceLinkJoin")->click();
        wait_until([&] { return joined_from_link && !link_box; }, "Open call did not join through the real service");
        const auto link_state = clients[0]->get_conference(invitation.conference_id);
        require(clients[0]->end_conference(invitation.conference_id, link_state.revision).ok,
                "Link fixture cleanup failed");
        const auto window_call = clients[0]->create_conference("Window integration", {users[1]});
        require(window_call.ok && clients[1]->join_conference(window_call.conference_id, {}).ok,
                "Window fixture could not join the real service");
        std::array<QPointer<desktop::ConferenceWindow>, 2> windows;
        for (int index = 0; index < 2; ++index) {
            desktop::ConferenceWindowOptions options;
            options.provider = clients[index];
            options.actor_user_id = users[index];
            options.synthetic_media = true;
            options.synthetic_global_shortcuts = true;
            options.account_valid = [] { return true; };
            windows[index] = new desktop::ConferenceWindow(std::move(options));
            require(windows[index]->open_conference(clients[index]->get_conference(window_call.conference_id)),
                    "The real conference window could not open");
        }
        wait_until([&] {
            return windows[0]->property("conferenceConnectedPeers").toInt() == 1
                && windows[1]->property("conferenceConnectedPeers").toInt() == 1
                && windows[0]->findChild<QListWidget*>("conferenceParticipants")->count() == 2;
        }, "Conference windows did not render and negotiate their real roster", 10000);
        const auto window_media = [](desktop::ConferenceWindow* window) {
            for (auto* child : window->children()) {
                if (auto* engine = dynamic_cast<desktop::NativeConferenceMedia*>(child)) {
                    return engine;
                }
            }
            return static_cast<desktop::NativeConferenceMedia*>(nullptr);
        };
        auto* first_media = window_media(windows[0]);
        auto* second_media = window_media(windows[1]);
        require(first_media && second_media, "The actual window media engines are missing");
        const auto before_devices = clients[0]->conference_media_rendezvous(window_call.conference_id);
        auto* settings_button = windows[0]->findChild<QAbstractButton*>("conferenceSettings");
        require(settings_button && !settings_button->icon().isNull(), "The conference has no native Settings control");
        require(windows[0]->rect().contains(settings_button->mapTo(windows[0], settings_button->rect().center())),
                "The conference Settings control was clipped outside the window");
        auto* device_mute = windows[0]->findChild<QAbstractButton*>("conferenceMute");
        device_mute->click();
        require(!first_media->send_audio_frame(audio_frame(9000)),
                "Publishing mute state delayed the local microphone send gate");
        auto* media_state_error = windows[0]->findChild<QLabel*>("conferenceError");
        wait_until([&] { return media_state_error->isVisible() && media_state_error->text().contains("Could not update"); },
                   "A failed service update concealed its unsynchronized microphone state");
        require(device_mute->isChecked() && !first_media->send_audio_frame(audio_frame(9000)),
                "A failed state update restored unmuted audio");
        windows[0]->refresh();
        const auto remote_row = [&]() -> QWidget* {
            for (auto* row : windows[1]->findChildren<QWidget*>("conferenceParticipant")) {
                if (row->property("conferenceParticipantId").toString().toStdString() == users[0]) {
                    return row;
                }
            }
            return nullptr;
        };
        wait_until([&] {
            windows[1]->refresh();
            const auto* row = remote_row();
            return row && row->property("conferenceMediaStateKnown").toBool()
                && row->property("conferenceParticipantMuted").toBool()
                && row->findChild<QLabel*>("conferenceParticipantStatus")->text() == "Muted";
        }, "The other participant did not render the service-backed muted state");
        wait_until([&] { return !media_state_error->isVisible(); },
                   "The call did not reconcile its committed media state after losing the reply", 12000);
        const auto remote_state_evidence = qEnvironmentVariable("TELEGRAM_CONFERENCE_REMOTE_STATE_EVIDENCE");
        if (!remote_state_evidence.isEmpty()) {
            require(windows[1]->grab().save(remote_state_evidence), "The remote muted roster did not render");
        }
        settings_button->click();
        QCoreApplication::processEvents();
        const QPointer settings_box(windows[0]->findChild<QDialog*>("conferenceSettingsBox"));
        require(settings_box && settings_box->isVisible(), "The actual conference Settings control did not open its page");
        auto* noise_toggle = settings_box->findChild<QCheckBox*>("conferenceNoiseSuppression");
        desktop::NativeConferenceMedia* settings_media = nullptr;
        for (auto* child : windows[0]->children()) {
            if (auto* engine = dynamic_cast<desktop::NativeConferenceMedia*>(child)) {
                settings_media = engine;
            }
        }
        require(noise_toggle && settings_media && !noise_toggle->isChecked()
                    && !settings_media->noise_suppression_enabled(),
                "The actual conference did not apply its default noise suppression preference");
        noise_toggle->click();
        require(settings_media->noise_suppression_enabled(), "The Settings switch did not enable microphone processing");
        noise_toggle->click();
        require(!settings_media->noise_suppression_enabled(), "The Settings switch did not disable microphone processing");
        settings_box->findChild<QPushButton*>("conferenceMicrophone")->click();
        const QPointer device_picker(settings_box->findChild<QDialog*>("conferenceDevicePicker"));
        require(device_picker, "The actual conference microphone picker did not open");
        bool selected_microphone = false;
        for (auto* option : device_picker->findChildren<QRadioButton*>("conferenceDeviceOption")) {
            if (option->property("deviceId").toByteArray() == "preview-usb-microphone") {
                option->click();
                selected_microphone = true;
                break;
            }
        }
        QCoreApplication::processEvents();
        require(selected_microphone && QSettings().value("media/call_capture_device").toByteArray() == "preview-usb-microphone"
                    && settings_box->findChild<QLabel*>("conferenceMicrophoneValue")->text() == "USB Microphone",
                "The actual conference device selection did not save or update its page");
        auto* level_meter = settings_box->findChild<QWidget*>("conferenceMicrophoneLevel");
        require(level_meter && level_meter->height() == 18, "The actual call Settings page has no input meter");
        {
            int leaked_frames = 0;
            const auto clear_receiver = qScopeGuard([guard = QPointer(second_media)] {
                if (guard) {
                    guard->audio_received = {};
                }
            });
            second_media->audio_received = [&](const std::string&, QByteArray) { ++leaked_frames; };
            wait_until([&] {
                require(!first_media->send_audio_frame(audio_frame(16384)), "Metering a muted microphone sent its PCM");
                const auto rendered = level_meter->grab().toImage();
                const auto ratio = level_meter->devicePixelRatioF();
                const auto color = rendered.pixelColor(qRound(ratio), qRound(9 * ratio));
                return color.blue() > 220 && color.green() > 120 && color.red() < 130;
            }, "The real muted call input did not reach its Settings meter");
            require(leaked_frames == 0, "The Settings input meter leaked muted microphone frames");
        }
        const auto settings_evidence = qEnvironmentVariable("TELEGRAM_CONFERENCE_SETTINGS_INTEGRATION_EVIDENCE");
        if (!settings_evidence.isEmpty()) {
            require(settings_box->grab().save(settings_evidence), "The actual conference Settings page did not render");
        }
        settings_box->findChild<QDialogButtonBox*>()->buttons().front()->click();
        wait_until([&] { return !settings_box; }, "Done did not close the actual conference Settings page");
        require(device_mute->isChecked() && !first_media->send_audio_frame(audio_frame(9000)),
                "Changing devices unmuted the actual conference");
        device_mute->click();
        QByteArray after_device_switch;
        const auto reset_received = qScopeGuard([guard = QPointer(second_media)] {
            if (guard) {
                guard->audio_received = {};
            }
        });
        second_media->audio_received = [&](const std::string& sender, QByteArray frame) {
            if (sender == users[0]) {
                after_device_switch = std::move(frame);
            }
        };
        require(first_media->send_audio_frame(audio_frame(9000)), "The actual conference could not send after choosing a microphone");
        wait_until([&] { return after_device_switch == audio_frame(9000); },
                   "The actual Settings device selection interrupted encrypted audio");
        second_media->audio_received = {};
        const auto after_devices = clients[0]->conference_media_rendezvous(window_call.conference_id);
        require(before_devices.ok && after_devices.ok && before_devices.peers.size() == 1 && after_devices.peers.size() == 1
                    && before_devices.peers.front().route.call_id == after_devices.peers.front().route.call_id
                    && before_devices.peers.front().route.key_b64 == after_devices.peers.front().route.key_b64,
                "A local device selection replaced the conference's encrypted peer route");
        std::cout << "[ok] actual conference Settings applied device selection without losing mute or encrypted audio\n";

        {
            settings_button->click();
            const QPointer talk_box(windows[0]->findChild<QDialog*>("conferenceSettingsBox"));
            auto* talk_enabled = talk_box->findChild<QCheckBox*>("conferencePushToTalk");
            auto* recorder = talk_box->findChild<QPushButton*>("conferenceRecordShortcut");
            auto* shortcut_source = dynamic_cast<desktop::NativeGlobalShortcut*>(
                windows[0]->findChild<QObject*>("conferenceGlobalShortcut"));
            require(talk_enabled && recorder && shortcut_source && !talk_enabled->isChecked(),
                    "The actual conference has no default-disabled push-to-talk settings");
            talk_enabled->click();
            recorder->click();
            require(shortcut_source->recording(), "The actual shortcut recorder did not start");
            shortcut_source->feed_preview_key(0xa2, true);
            shortcut_source->feed_preview_key(0x20, true);
            shortcut_source->feed_preview_key(0x20, false);
            shortcut_source->feed_preview_key(0xa2, false);
            require(!shortcut_source->recording() && !shortcut_source->shortcut().isEmpty() &&
                        !talk_box->findChild<QLabel*>("conferenceShortcutValue")->text().isEmpty(),
                    "The actual recorder did not save and display the chosen chord");
            auto* delay = talk_box->findChild<QSlider*>("conferenceShortcutDelay");
            require(delay && delay->maximum() == 200, "The source's release-delay range is missing");
            delay->setValue(20);
            require(QSettings().value("media/group_call_push_to_talk_delay_ms").toInt() == 200,
                    "The chosen release delay was not persisted");
            const auto talk_evidence = qEnvironmentVariable("TELEGRAM_CONFERENCE_PUSH_TO_TALK_EVIDENCE");
            wait_until(
                [&] {
                    const auto rendered = talk_enabled->grab().toImage();
                    const auto ratio = talk_enabled->devicePixelRatioF();
                    const int x = talk_enabled->width() - 58 + 8;
                    return rendered.pixelColor(qRound(x * ratio), qRound(talk_enabled->height() / 2 * ratio)) ==
                           QColor("#4db8ff");
                },
                "The enabled push-to-talk switch did not finish rendering its active state");
            if (!talk_evidence.isEmpty()) {
                require(talk_box->grab().save(talk_evidence), "Push-to-talk Settings did not render");
            }
            talk_box->findChild<QDialogButtonBox*>()->buttons().front()->click();
            wait_until(
                [&] {
                    return !talk_box;
                },
                "The push-to-talk Settings page did not close");
            device_mute->click();
            require(device_mute->isChecked() && !first_media->send_capture_frame(audio_frame(12222)),
                    "The muted microphone sent audio before its shortcut");
            QByteArray talk_audio;
            second_media->audio_received = [&](const std::string&, const QByteArray& pcm) {
                talk_audio = pcm;
            };
            const auto clear_talk_audio = qScopeGuard([guard = QPointer(second_media)] {
                if (guard) {
                    guard->audio_received = {};
                }
            });
            shortcut_source->feed_preview_key(0xa2, true);
            shortcut_source->feed_preview_key(0x20, true);
            require(!device_mute->isChecked() && first_media->send_capture_frame(audio_frame(12222)),
                    "Holding the chosen shortcut did not open the actual send gate");
            wait_until(
                [&] {
                    return talk_audio == audio_frame(12222);
                },
                "The held shortcut did not deliver real encrypted microphone audio");
            QElapsedTimer release_timer;
            release_timer.start();
            shortcut_source->feed_preview_key(0x20, false);
            require(!device_mute->isChecked(), "The microphone ignored its configured release delay");
            wait_until(
                [&] {
                    return device_mute->isChecked();
                },
                "Releasing the shortcut left the microphone open");
            require(release_timer.elapsed() >= 180 && !first_media->send_capture_frame(audio_frame(12222)),
                    "The release delay ended early or left microphone transmission enabled");
            shortcut_source->feed_preview_key(0x20, true);
            require(!device_mute->isChecked(), "The shortcut could not resume after its delay");
            device_mute->click();
            shortcut_source->feed_preview_key(0x20, true);
            require(device_mute->isChecked() && !first_media->send_capture_frame(audio_frame(12222)),
                    "A held shortcut overrode explicit manual mute");
            shortcut_source->feed_preview_key(0x20, false);
            shortcut_source->feed_preview_key(0xa2, false);
            settings_button->click();
            const QPointer disable_box(windows[0]->findChild<QDialog*>("conferenceSettingsBox"));
            disable_box->findChild<QCheckBox*>("conferencePushToTalk")->click();
            disable_box->findChild<QDialogButtonBox*>()->buttons().front()->click();
            wait_until(
                [&] {
                    return !disable_box;
                },
                "The shortcut disable page did not close");
            require(device_mute->isChecked(), "Disabling the shortcut discarded manual mute intent");
            device_mute->click();
            std::cout
                << "[ok] actual push-to-talk recording, encrypted audio, release delay and manual mute priority\n";
        }

        windows[0]->findChild<QAbstractButton*>("conferenceCamera")->click();
        wait_until([&] {
            windows[1]->refresh();
            const auto* row = remote_row();
            return row && row->property("conferenceParticipantCamera").toBool()
                && !row->property("conferenceParticipantMuted").toBool();
        }, "The remote roster did not receive the live camera and unmute preferences");
        std::cout << "[ok] actual desktop mute and camera controls published ordered state to a remote roster\n";
        require(windows[0]->findChild<QAbstractButton*>("conferenceCamera")->accessibleName() == "Stop Video",
                "The active camera control kept a stale accessible action");
        windows[1]->findChild<QAbstractButton*>("conferenceCamera")->click();
        wait_until([&] {
            first_media->send_video_frame(image);
            second_media->send_video_frame(image);
            return windows[0]->findChild<QLabel*>("conferenceVideo")
                && windows[1]->findChild<QLabel*>("conferenceVideo");
        }, "Conference windows did not render actual peer video");
        windows[1]->findChild<QAbstractButton*>("conferenceCamera")->click();
        wait_until([&] { return !windows[0]->findChild<QLabel*>("conferenceVideo"); },
                   "Camera-off left a remote video tile visible", 1000);
        windows[1]->findChild<QAbstractButton*>("conferenceCamera")->click();
        wait_until([&] {
            second_media->send_video_frame(image);
            return windows[0]->findChild<QLabel*>("conferenceVideo") != nullptr;
        }, "The reenabled camera did not return to the window");
        require(clients[0]->conference_media_rendezvous(window_call.conference_id, true).ok,
                "Window media restart failed");
        wait_until([&] {
            return !windows[0]->findChild<QLabel*>("conferenceVideo")
                && !windows[1]->findChild<QLabel*>("conferenceVideo")
                && !windows[0]->findChild<QScrollArea*>("conferenceVideos")->isVisible()
                && !windows[1]->findChild<QScrollArea*>("conferenceVideos")->isVisible();
        }, "A restarted media stream retained its old video frame or empty video area");
        auto* mute = windows[0]->findChild<QAbstractButton*>("conferenceMute");
        mute->click();
        require(mute->isChecked() && mute->text() == "Unmute" && mute->accessibleName() == "Unmute", "Window mute action failed");
        const auto evidence = qEnvironmentVariable("TELEGRAM_CONFERENCE_EVIDENCE");
        if (!evidence.isEmpty()) {
            require(windows[0]->grab().save(evidence), "Conference screenshot failed");
        }
        windows[0]->findChild<QPushButton*>("conferenceEnd")->click();
        wait_until([&] { return !windows[0] && !windows[1]; }, "Ended call windows did not close", 10000);
        require(clients[0]->get_conference(window_call.conference_id).ended,
                "The window did not end the persisted conference");
        const auto cancelled_call = clients[0]->create_conference_link("Cancelled window");
        desktop::ConferenceWindowOptions cancellation_options;
        cancellation_options.provider = clients[0];
        cancellation_options.actor_user_id = users[0];
        cancellation_options.synthetic_media = true;
        cancellation_options.synthetic_global_shortcuts = true;
        QPointer cancelled_window = new desktop::ConferenceWindow(cancellation_options);
        require(cancelled_window->open_conference(cancelled_call), "Cancellation fixture could not open");
        cancelled_window->deleteLater();
        wait_until([&] { return !cancelled_window; }, "The cancelled window did not destroy");
        wait_until([&] { return clients[0]->get_conference(cancelled_call.conference_id).participants.empty(); },
                   "An asynchronous join survived window destruction");
        const auto queued_call = clients[0]->create_conference("Queued end", {});
        QPointer queued_window = new desktop::ConferenceWindow(cancellation_options);
        require(queued_window->open_conference(queued_call), "Queued end fixture could not open");
        queued_window->findChild<QPushButton*>("conferenceEnd")->click();
        wait_until([&] { return !queued_window; }, "An end click was lost during the initial roster request");
        require(clients[0]->get_conference(queued_call.conference_id).ended,
                "The queued end action did not reach the service");
        std::cout << "[ok] native three-peer PCM mix/video, mute, roster update and callback destruction\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
