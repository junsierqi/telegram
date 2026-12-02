#include "app_desktop/native_conference_media.h"

#include "app_desktop/native_call_audio.h"
#include "media/pcm_audio.h"
#include "media/noise_suppressor.h"

#include <QAudioDevice>
#include <QAudioSink>
#include <QAudioSource>
#include <QCamera>
#include <QElapsedTimer>
#include <QIODevice>
#include <QMediaCaptureSession>
#include <QMediaDevices>
#include <QPointer>
#include <QTimer>
#include <QVideoFrame>
#include <QVideoSink>

#include <algorithm>
#include <deque>
#include <map>
#include <set>
#include <vector>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {

constexpr int queued_audio_frames = 10;

QAudioDevice choose_audio_device(const QList<QAudioDevice>& devices, const QByteArray& id,
                                 const QAudioDevice& fallback) {
    for (const auto& device : devices) {
        if (device.id() == id) {
            return device;
        }
    }
    return fallback;
}

QAudioFormat capture_format(const QAudioDevice& device) {
    QAudioFormat format;
    format.setSampleRate(media::call_audio_sample_rate);
    format.setSampleFormat(QAudioFormat::Int16);
    format.setChannelCount(1);
    if (!device.isFormatSupported(format)) {
        format.setChannelCount(2);
    }
    return device.isFormatSupported(format) ? format : QAudioFormat{};
}

bool same_route(const backend::CallRendezvousResult& first, const backend::CallRendezvousResult& second) {
    return first.call_id == second.call_id && first.endpoint == second.endpoint
        && first.sender_id == second.sender_id && first.recipient_id == second.recipient_id
        && first.registration == second.registration && first.key_b64 == second.key_b64;
}

} // namespace

struct NativeConferenceMedia::State {
    struct Peer {
        backend::CallRendezvousResult route;
        std::unique_ptr<NativeCallAudio> transport;
        std::deque<QByteArray> frames;
        std::uint64_t epoch = 0;
    };

    explicit State(NativeConferenceMedia* owner) : owner(owner) {
        playback_timer.setTimerType(Qt::PreciseTimer);
        playback_timer.setInterval(10);
        QObject::connect(&playback_timer, &QTimer::timeout, owner, [this] { render_audio(); });
    }

    ~State() {
        stop_camera();
        stop_devices();
    }

    void stop_devices() {
        ++device_epoch;
        playback_timer.stop();
        if (source) {
            source->stop();
        }
        if (sink) {
            sink->stop();
        }
        source.reset();
        sink.reset();
        capture = nullptr;
        playback = nullptr;
        capture_buffer.clear();
        playback_buffer.clear();
        input_level = 0.f;
        level_updated.invalidate();
    }

    void notify_device_error(QString error) {
        QMetaObject::invokeMethod(owner, [guard = QPointer(owner), error = std::move(error)] {
            if (guard) {
                const auto callback = guard->device_error;
                if (callback) {
                    callback(error);
                }
            }
        }, Qt::QueuedConnection);
    }

    bool start_devices(const QByteArray& input_id, const QByteArray& output_id) {
        if (synthetic) {
            playback_timer.start();
            return true;
        }
        const auto input = choose_audio_device(QMediaDevices::audioInputs(), input_id,
                                               QMediaDevices::defaultAudioInput());
        const auto output = choose_audio_device(QMediaDevices::audioOutputs(), output_id,
                                                QMediaDevices::defaultAudioOutput());
        const auto input_format = capture_format(input);
        const auto output_format = capture_format(output);
        if (!input_format.isValid() || !output_format.isValid()) {
            return false;
        }
        input_channels = input_format.channelCount();
        output_channels = output_format.channelCount();
        source = std::make_unique<QAudioSource>(input, input_format);
        sink = std::make_unique<QAudioSink>(output, output_format);
        source->setBufferSize(media::call_audio_frame_bytes * input_channels * 4);
        sink->setBufferSize(media::call_audio_frame_bytes * output_channels * 4);
        capture = source->start();
        playback = sink->start();
        if (!capture || !playback) {
            source.reset();
            sink.reset();
            capture = nullptr;
            playback = nullptr;
            return false;
        }
        const auto epoch = ++device_epoch;
        QObject::connect(capture, &QIODevice::readyRead, owner, [this, epoch] {
            if (epoch != device_epoch || !capture) {
                return;
            }
            const auto input = capture->readAll();
            measure_input(input);
            if (muted) {
                capture_buffer.clear();
                return;
            }
            capture_buffer += input;
            const int size = media::call_audio_frame_bytes * input_channels;
            const auto excess = capture_buffer.size() / size - queued_audio_frames;
            if (excess > 0) {
                capture_buffer.remove(0, excess * size);
            }
            while (capture_buffer.size() >= size) {
                const auto frame = capture_buffer.first(size);
                capture_buffer.remove(0, size);
                const auto mono = media::downmix_call_audio(
                    {frame.constData(), static_cast<std::size_t>(frame.size())}, input_channels);
                if (mono) {
                    owner->send_capture_frame(QByteArray(mono->data(), static_cast<qsizetype>(mono->size())));
                }
            }
        });
        playback_timer.start();
        return true;
    }

    void measure_input(const QByteArray& input) {
        if (input.isEmpty()) {
            return;
        }
        const auto level = media::call_audio_level({input.constData(), static_cast<std::size_t>(input.size())});
        if (level) {
            input_level = std::max(input_level, *level);
            level_updated.restart();
        }
    }

    void render_audio() {
        std::vector<QByteArray> frames;
        frames.reserve(peers.size());
        for (auto& [user_id, peer] : peers) {
            if (!peer->frames.empty()) {
                frames.push_back(std::move(peer->frames.front()));
                peer->frames.pop_front();
            }
        }
        std::vector<std::string_view> views;
        views.reserve(frames.size());
        for (const auto& frame : frames) {
            views.emplace_back(frame.constData(), static_cast<std::size_t>(frame.size()));
        }
        const auto mixed = media::mix_call_audio(views);
        if (!mixed) {
            return;
        }
        const QByteArray mono(mixed->data(), static_cast<qsizetype>(mixed->size()));
        if (playback) {
            if (output_channels == 1) {
                playback_buffer += mono;
            } else {
                for (int offset = 0; offset < mono.size(); offset += 2) {
                    playback_buffer.append(mono.constData() + offset, 2);
                    playback_buffer.append(mono.constData() + offset, 2);
                }
            }
            const int size = media::call_audio_frame_bytes * output_channels;
            const auto excess = playback_buffer.size() / size - queued_audio_frames;
            if (excess > 0) {
                playback_buffer.remove(0, excess * size);
            }
            const auto available = std::min<qint64>(sink->bytesFree(), playback_buffer.size());
            if (available > 0) {
                const auto written = playback->write(playback_buffer.constData(), available);
                if (written > 0) {
                    playback_buffer.remove(0, written);
                } else if (written < 0) {
                    playback_buffer.clear();
                }
            }
        }
        const auto callback = owner->mixed_audio;
        if (callback) {
            // This is the final operation: the callback may destroy the owner.
            callback(mono);
        }
    }

    void stop_camera() {
        if (camera) {
            camera->stop();
        }
        camera.reset();
        camera_session.reset();
        video_sink.reset();
        video_interval.invalidate();
    }

    NativeConferenceMedia* owner;
    std::string conference_id;
    std::map<std::string, std::unique_ptr<Peer>> peers;
    QTimer playback_timer;
    std::unique_ptr<QAudioSource> source;
    std::unique_ptr<QAudioSink> sink;
    QIODevice* capture = nullptr;
    QIODevice* playback = nullptr;
    media::NoiseSuppressor noise_suppressor;
    QByteArray capture_buffer;
    QByteArray playback_buffer;
    int input_channels = 1;
    int output_channels = 1;
    bool started = false;
    bool synthetic = false;
    bool muted = false;
    float input_level = 0.f;
    QElapsedTimer level_updated;
    bool camera_enabled = false;
    std::uint64_t device_epoch = 0;
    std::uint64_t next_peer_epoch = 0;
    QByteArray input_id;
    QByteArray output_id;
    QByteArray camera_id;
    std::unique_ptr<QCamera> camera;
    std::unique_ptr<QMediaCaptureSession> camera_session;
    std::unique_ptr<QVideoSink> video_sink;
    QElapsedTimer video_interval;
};

NativeConferenceMedia::NativeConferenceMedia(QObject* parent)
    : QObject(parent), state_(std::make_unique<State>(this)) {
}

NativeConferenceMedia::~NativeConferenceMedia() = default;

bool NativeConferenceMedia::start(const backend::ConferenceMediaResult& routes, const QByteArray& input,
                                 const QByteArray& output, bool synthetic) {
    if (state_->started) {
        return false;
    }
    state_->synthetic = synthetic;
    if (!state_->start_devices(input, output)) {
        return false;
    }
    if (!update_peers(routes)) {
        state_->stop_devices();
        state_->peers.clear();
        state_->conference_id.clear();
        return false;
    }
    state_->input_id = input;
    state_->output_id = output;
    state_->started = true;
    if (state_->camera_enabled) {
        state_->camera_enabled = false;
        set_camera(true, state_->camera_id);
    }
    return true;
}

bool NativeConferenceMedia::set_devices(const QByteArray& input, const QByteArray& output) {
    auto& state = *state_;
    if (!state.started) {
        return false;
    }
    if (state.input_id == input && state.output_id == output) {
        return true;
    }
    state.stop_devices();
    if (!state.start_devices(input, output)) {
        state.stop_devices();
        static_cast<void>(state.start_devices(state.input_id, state.output_id));
        state.notify_device_error(QStringLiteral("Could not switch audio devices. Check your microphone and speaker."));
        return false;
    }
    state.input_id = input;
    state.output_id = output;
    return true;
}

bool NativeConferenceMedia::update_peers(const backend::ConferenceMediaResult& routes) {
    auto& state = *state_;
    if (!routes.ok || routes.conference_id.empty() || routes.peers.size() > media::max_call_audio_streams
            || (!state.conference_id.empty() && state.conference_id != routes.conference_id)) {
        return false;
    }
    std::set<std::string> users;
    std::set<std::string> route_ids;
    std::map<std::string, std::unique_ptr<State::Peer>> next;
    for (const auto& peer : routes.peers) {
        if (peer.peer_user_id.empty() || !peer.route.ok || peer.route.call_id.empty()
                || !users.insert(peer.peer_user_id).second || !route_ids.insert(peer.route.call_id).second) {
            return false;
        }
        const auto existing = state.peers.find(peer.peer_user_id);
        if (existing != state.peers.end() && same_route(existing->second->route, peer.route)) {
            continue;
        }
        auto value = std::make_unique<State::Peer>();
        value->epoch = ++state.next_peer_epoch;
        value->route = peer.route;
        value->transport = std::make_unique<NativeCallAudio>();
        const auto user_id = peer.peer_user_id;
        const auto epoch = value->epoch;
        const QPointer guard(this);
        value->transport->statusChanged = [guard, user_id, epoch](QString status) {
            if (guard) {
                QMetaObject::invokeMethod(guard, [guard, user_id, epoch, status = std::move(status)] {
                    if (!guard) {
                        return;
                    }
                    const auto found = guard->state_->peers.find(user_id);
                    if (found == guard->state_->peers.end() || found->second->epoch != epoch) {
                        return;
                    }
                    const auto callback = guard->peer_status_changed;
                    if (callback) {
                        callback(user_id, status);
                    }
                }, Qt::QueuedConnection);
            }
        };
        value->transport->frameReceived = [guard, user_id, epoch](QByteArray frame) {
            if (!guard) {
                return;
            }
            QMetaObject::invokeMethod(guard, [guard, user_id, epoch, frame = std::move(frame)] {
                if (!guard) {
                    return;
                }
                const auto found = guard->state_->peers.find(user_id);
                if (found == guard->state_->peers.end() || found->second->epoch != epoch) {
                    return;
                }
                auto& frames = found->second->frames;
                if (frames.size() >= queued_audio_frames) {
                    frames.pop_front();
                }
                frames.push_back(frame);
                const auto callback = guard->audio_received;
                if (callback) {
                    callback(user_id, frame);
                }
            }, Qt::QueuedConnection);
        };
        value->transport->videoFrameReceived = [guard, user_id, epoch](QImage frame) {
            if (guard) {
                QMetaObject::invokeMethod(guard, [guard, user_id, epoch, frame = std::move(frame)] {
                    if (!guard) {
                        return;
                    }
                    const auto found = guard->state_->peers.find(user_id);
                    if (found == guard->state_->peers.end() || found->second->epoch != epoch) {
                        return;
                    }
                    const auto callback = guard->video_received;
                    if (callback) {
                        callback(user_id, frame);
                    }
                }, Qt::QueuedConnection);
            }
        };
        value->transport->setCamera(state.camera_enabled, {});
        if (!value->transport->start(peer.route, {}, {}, true)) {
            return false;
        }
        next.emplace(user_id, std::move(value));
    }
    for (const auto& peer : routes.peers) {
        if (!next.contains(peer.peer_user_id)) {
            next.emplace(peer.peer_user_id, std::move(state.peers.at(peer.peer_user_id)));
        }
    }
    state.peers = std::move(next);
    state.conference_id = routes.conference_id;
    return true;
}

void NativeConferenceMedia::set_muted(bool muted) {
    if (state_->muted != muted && state_->capture) {
        // Do not send device-buffered audio captured before an unmute transition.
        state_->measure_input(state_->capture->readAll());
    }
    state_->muted = muted;
    state_->capture_buffer.clear();
    for (auto& [user_id, peer] : state_->peers) {
        peer->transport->setMuted(muted);
    }
}

bool NativeConferenceMedia::set_noise_suppression(bool enabled) {
    return state_->noise_suppressor.set_enabled(enabled);
}

bool NativeConferenceMedia::noise_suppression_enabled() const {
    return state_->noise_suppressor.enabled();
}

bool NativeConferenceMedia::send_capture_frame(const QByteArray& mono_pcm) {
    if (!state_->started || mono_pcm.size() != media::call_audio_frame_bytes) {
        return false;
    }
    state_->measure_input(mono_pcm);
    if (state_->muted) {
        return false;
    }
    const auto frame = state_->noise_suppressor.process(
        {mono_pcm.constData(), static_cast<std::size_t>(mono_pcm.size())});
    if (!frame) {
        return false;
    }
    bool sent = false;
    const QByteArray output(frame->data(), static_cast<qsizetype>(frame->size()));
    for (auto& [user_id, peer] : state_->peers) {
        sent = peer->transport->sendFrame(output) || sent;
    }
    return sent;
}

bool NativeConferenceMedia::send_audio_frame(const QByteArray& mono_pcm) {
    if (!state_->started || mono_pcm.size() != media::call_audio_frame_bytes) {
        return false;
    }
    state_->measure_input(mono_pcm);
    if (state_->muted) {
        return false;
    }
    bool sent = false;
    for (auto& [user_id, peer] : state_->peers) {
        sent = peer->transport->sendFrame(mono_pcm) || sent;
    }
    return sent;
}

float NativeConferenceMedia::take_input_level() {
    if (!state_->level_updated.isValid() || state_->level_updated.hasExpired(200)) {
        state_->input_level = 0.f;
    }
    return std::exchange(state_->input_level, 0.f);
}

void NativeConferenceMedia::set_camera(bool enabled, const QByteArray& device) {
    auto& state = *state_;
    if (state.camera_enabled == enabled && state.camera_id == device) {
        return;
    }
    state.camera_enabled = enabled;
    state.camera_id = device;
    state.stop_camera();
    for (auto& [user_id, peer] : state.peers) {
        peer->transport->setCamera(enabled, {});
    }
    if (!enabled || state.synthetic || !state.started) {
        return;
    }
    const auto devices = QMediaDevices::videoInputs();
    auto selected = QMediaDevices::defaultVideoInput();
    for (const auto& candidate : devices) {
        if (candidate.id() == device) {
            selected = candidate;
        }
    }
    if (selected.isNull()) {
        state.notify_device_error(QStringLiteral("Camera is unavailable."));
        return;
    }
    state.camera = std::make_unique<QCamera>(selected);
    state.camera_session = std::make_unique<QMediaCaptureSession>();
    state.video_sink = std::make_unique<QVideoSink>();
    state.camera_session->setCamera(state.camera.get());
    state.camera_session->setVideoSink(state.video_sink.get());
    connect(state.camera.get(), &QCamera::errorOccurred, this, [this](QCamera::Error, const QString& error) {
        state_->notify_device_error(error);
    });
    connect(state.video_sink.get(), &QVideoSink::videoFrameChanged, this, [this](const QVideoFrame& frame) {
        auto& state = *state_;
        if (!frame.isValid() || (state.video_interval.isValid() && !state.video_interval.hasExpired(249))) {
            return;
        }
        state.video_interval.restart();
        send_video_frame(frame.toImage());
    });
    state.camera->start();
}

bool NativeConferenceMedia::send_video_frame(const QImage& image) {
    if (!state_->started || !state_->camera_enabled || image.isNull()) {
        return false;
    }
    bool sent = false;
    for (auto& [user_id, peer] : state_->peers) {
        sent = peer->transport->sendVideoFrame(image) || sent;
    }
    return sent;
}

} // namespace telegram_like::client::app_desktop
