#include "app_desktop/native_conference_media.h"
#include "app_desktop/calls/conference_window.h"
#include "media/pcm_audio.h"
#include "transport/control_plane_client.h"

#include <QElapsedTimer>
#include <QApplication>
#include <QAbstractButton>
#include <QFontDatabase>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QThread>

#include <array>
#include <iostream>
#include <map>
#include <memory>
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
} // namespace

int main(int argc, char** argv) {
    QApplication application(argc, argv);
    application.setQuitOnLastWindowClosed(false);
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
        QImage image(320, 240, QImage::Format_RGB32);
        image.fill(QColor(30, 220, 60));
        for (auto& engine : engines) {
            require(engine->send_video_frame(image), "Native video send failed");
        }
        wait_until([&] { return videos[0].size() == 2 && videos[1].size() == 2 && videos[2].size() == 2; },
                   "Native encrypted video lost a peer");
        engines[0]->set_muted(true);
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
            require(update.ok && engines[index]->update_peers(update), "The remote peer could not restart its media stream");
        }
        wait_until([&] { return connected[0].size() == 2; }, "Renewed native routes could not register");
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
        const auto window_call = clients[0]->create_conference("Window integration", {users[1]});
        require(window_call.ok && clients[1]->join_conference(window_call.conference_id, {}).ok,
                "Window fixture could not join the real service");
        std::array<QPointer<desktop::ConferenceWindow>, 2> windows;
        for (int index = 0; index < 2; ++index) {
            desktop::ConferenceWindowOptions options;
            options.provider = clients[index];
            options.actor_user_id = users[index];
            options.synthetic_media = true;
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
        auto* mute = windows[0]->findChild<QAbstractButton*>("conferenceMute");
        mute->click();
        require(mute->isChecked() && mute->text() == "Unmute", "Window mute action failed");
        const auto evidence = qEnvironmentVariable("TELEGRAM_CONFERENCE_EVIDENCE");
        if (!evidence.isEmpty()) {
            require(windows[0]->grab().save(evidence), "Conference screenshot failed");
        }
        windows[0]->findChild<QPushButton*>("conferenceEnd")->click();
        wait_until([&] { return !windows[0] && !windows[1]; }, "Ended call windows did not close", 10000);
        require(clients[0]->get_conference(window_call.conference_id).ended,
                "The window did not end the persisted conference");
        std::cout << "[ok] native three-peer PCM mix/video, mute, roster update and callback destruction\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
