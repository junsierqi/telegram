#include "app_desktop/native_call_audio.h"

#include <QAudioDevice>
#include <QAudioSink>
#include <QAudioSource>
#include <QBuffer>
#include <QCamera>
#include <QElapsedTimer>
#include <QIODevice>
#include <QImageReader>
#include <QMediaDevices>
#include <QMediaCaptureSession>
#include <QMessageAuthenticationCode>
#include <QNetworkDatagram>
#include <QTimer>
#include <QUdpSocket>
#include <QUrl>
#include <QVector>
#include <QVideoFrame>
#include <QVideoSink>
#include <QtEndian>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>

#include <limits>

namespace telegram_like::client::app_desktop {
namespace {

constexpr int kSampleRate = 48000;
constexpr int kFrameSamples = kSampleRate / 100;
constexpr int kFrameBytes = kFrameSamples * sizeof(qint16);
constexpr int kNonceBytes = 12;
constexpr int kTagBytes = 16;
constexpr quint32 kVideoFragmentTag = 0x56494445; // VIDE
constexpr int kVideoHeaderBytes = 12;
constexpr int kVideoFragmentBytes = 850;
constexpr int kMaxVideoFragments = 64;
constexpr int kVideoWidth = 320;
constexpr int kVideoHeight = 240;

PUCHAR bytes(char* value) { return reinterpret_cast<PUCHAR>(value); }
PUCHAR bytes(const char* value) { return bytes(const_cast<char*>(value)); }

QByteArray relayPacket(const QByteArray& sender, const QByteArray& body) {
    QByteArray frame(4, Qt::Uninitialized);
    qToBigEndian<quint32>(static_cast<quint32>(sender.size()), frame.data());
    frame += sender;
    frame += body;
    return frame;
}

template <typename Device>
Device chooseDevice(const QList<Device>& devices, const QByteArray& id, const Device& fallback) {
    for (const auto& device : devices) if (device.id() == id) return device;
    return fallback;
}

QAudioFormat pcmFormat(const QAudioDevice& device) {
    QAudioFormat format;
    format.setSampleRate(kSampleRate);
    format.setSampleFormat(QAudioFormat::Int16);
    format.setChannelCount(1);
    if (!device.isFormatSupported(format)) format.setChannelCount(2);
    return device.isFormatSupported(format) ? format : QAudioFormat{};
}

}  // namespace

struct NativeCallAudio::State {
    ~State() {
        stopDevices();
        stopCamera();
        if (key) BCryptDestroyKey(key);
        if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
        if (!keyObject.isEmpty()) SecureZeroMemory(keyObject.data(), keyObject.size());
        if (!registration.isEmpty()) SecureZeroMemory(registration.data(), registration.size());
    }

    void stopDevices() {
        QObject::disconnect(captureConnection);
        capture = nullptr;
        playback = nullptr;
        captureBuffer.clear();
        if (source) {
            source->stop();
            delete source;
            source = nullptr;
        }
        if (sink) {
            sink->stop();
            delete sink;
            sink = nullptr;
        }
    }

    bool initializeKey(const QByteArray& secret) {
        DWORD objectSize = 0;
        DWORD returned = 0;
        if (secret.size() != 32 || BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_AES_ALGORITHM, nullptr, 0) < 0
            || BCryptSetProperty(algorithm, BCRYPT_CHAINING_MODE, bytes(reinterpret_cast<const char*>(BCRYPT_CHAIN_MODE_GCM)),
                sizeof(BCRYPT_CHAIN_MODE_GCM), 0) < 0
            || BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectSize),
                sizeof(objectSize), &returned, 0) < 0 || !objectSize) return false;
        keyObject.resize(objectSize);
        return BCryptGenerateSymmetricKey(algorithm, &key, bytes(keyObject.data()), objectSize,
            bytes(secret.constData()), 32, 0) >= 0;
    }

    QByteArray crypt(const QByteArray& input, bool seal) const {
        const auto payloadSize = seal ? input.size() : input.size() - kNonceBytes - kTagBytes;
        const bool video = payloadSize >= kVideoHeaderBytes && payloadSize <= kVideoHeaderBytes + kVideoFragmentBytes;
        if (payloadSize != kFrameBytes + 4 && !video) return {};
        QByteArray output(seal ? payloadSize + kNonceBytes + kTagBytes : payloadSize, Qt::Uninitialized);
        auto* nonce = seal ? bytes(output.data()) : bytes(input.constData());
        if (seal && BCryptGenRandom(nullptr, nonce, kNonceBytes, BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) return {};
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO auth;
        BCRYPT_INIT_AUTH_MODE_INFO(auth);
        auth.pbNonce = nonce;
        auth.cbNonce = kNonceBytes;
        const auto& identity = seal ? sender : recipient;
        auth.pbAuthData = bytes(identity.constData());
        auth.cbAuthData = static_cast<ULONG>(identity.size());
        auth.pbTag = seal ? bytes(output.data() + kNonceBytes + payloadSize)
                         : bytes(input.constData() + kNonceBytes + payloadSize);
        auth.cbTag = kTagBytes;
        auto* inputBytes = bytes(input.constData()) + (seal ? 0 : kNonceBytes);
        auto* destination = bytes(output.data()) + (seal ? kNonceBytes : 0);
        ULONG written = 0;
        const auto operation = seal ? BCryptEncrypt : BCryptDecrypt;
        if (operation(key, inputBytes, static_cast<ULONG>(payloadSize), &auth, nullptr, 0,
                      destination, static_cast<ULONG>(payloadSize), &written, 0) < 0
            || written != payloadSize) return {};
        return output;
    }

    bool sendEncrypted(const QByteArray& plain) {
        const auto sealed = crypt(plain, true);
        if (sealed.isEmpty()) return false;
        const auto packet = relayPacket(sender, "RELAY:" + recipient + ":" + sealed);
        return udp.write(packet) == packet.size();
    }

    std::optional<QImage> receiveVideo(const QByteArray& plain) {
        const auto* header=plain.constData();
        if(qFromBigEndian<quint32>(header)!=kVideoFragmentTag) return {};
        const auto id=qFromBigEndian<quint32>(header+4);
        const int part=qFromBigEndian<quint16>(header+8);
        const int total=qFromBigEndian<quint16>(header+10);
        if(plain.size()==kVideoHeaderBytes && !part && !total && id>inboundVideoId) {
            inboundVideoId=id;
            fragments.clear();
            videoPartsLeft=0;
            return QImage{};
        }
        if(!id || id<inboundVideoId || total<1 || total>kMaxVideoFragments || part>=total) return {};
        if(id>inboundVideoId) {
            inboundVideoId=id;
            fragments=QVector<QByteArray>(total);
            videoPartsLeft=total;
        }
        if(fragments.size()!=total || !fragments[part].isEmpty()) return {};
        fragments[part]=plain.sliced(kVideoHeaderBytes);
        if(--videoPartsLeft) return {};
        QByteArray encoded;
        for(const auto& fragment:fragments) encoded+=fragment;
        fragments.clear();
        QBuffer buffer(&encoded);
        if(!buffer.open(QIODevice::ReadOnly)) return {};
        QImageReader reader(&buffer,"JPEG");
        const auto dimensions=reader.size();
        if(!dimensions.isValid() || dimensions.width()>kVideoWidth || dimensions.height()>kVideoHeight) return {};
        auto image=reader.read();
        return image.isNull() ? std::nullopt : std::optional<QImage>(std::move(image));
    }

    bool stopVideoSending() {
        if(outboundVideoId==std::numeric_limits<quint32>::max()) return false;
        QByteArray header(kVideoHeaderBytes,'\0');
        qToBigEndian<quint32>(kVideoFragmentTag,header.data());
        qToBigEndian<quint32>(++outboundVideoId,header.data()+4);
        return sendEncrypted(header);
    }

    void stopCamera() {
        QObject::disconnect(videoConnection);
        QObject::disconnect(cameraErrorConnection);
        if(camera) camera->stop();
        delete cameraSession;
        delete cameraSink;
        delete camera;
        cameraSession=nullptr;
        cameraSink=nullptr;
        camera=nullptr;
        videoInterval.invalidate();
    }

    void startCamera(NativeCallAudio* owner) {
        if(!cameraEnabled || synthetic) return;
        const auto device=chooseDevice(QMediaDevices::videoInputs(),cameraId,QMediaDevices::defaultVideoInput());
        if(device.isNull()) {
            if(owner->cameraUnavailable) owner->cameraUnavailable();
            return;
        }
        camera=new QCamera(device,owner);
        cameraSink=new QVideoSink(owner);
        cameraSession=new QMediaCaptureSession(owner);
        cameraSession->setCamera(camera);
        cameraSession->setVideoSink(cameraSink);
        cameraErrorConnection=QObject::connect(camera,&QCamera::errorOccurred,owner,[owner](QCamera::Error,const QString&) {
            if(owner->cameraUnavailable) owner->cameraUnavailable();
        });
        videoConnection=QObject::connect(cameraSink,&QVideoSink::videoFrameChanged,owner,[owner,this](const QVideoFrame& frame) {
            if(!cameraEnabled || !frame.isValid() || (videoInterval.isValid() && !videoInterval.hasExpired(249))) return;
            videoInterval.start();
            owner->sendVideoFrame(frame.toImage());
        });
        camera->start();
    }

    bool startDevices(NativeCallAudio* owner) {
        if (synthetic) return true;
        const auto input = chooseDevice(QMediaDevices::audioInputs(), inputId, QMediaDevices::defaultAudioInput());
        const auto output = chooseDevice(QMediaDevices::audioOutputs(), outputId, QMediaDevices::defaultAudioOutput());
        const auto inputFormat = pcmFormat(input);
        const auto outputFormat = pcmFormat(output);
        if (!inputFormat.isValid() || !outputFormat.isValid()) return false;
        source = new QAudioSource(input, inputFormat, owner);
        sink = new QAudioSink(output, outputFormat, owner);
        inputChannels = inputFormat.channelCount();
        outputChannels = outputFormat.channelCount();
        source->setBufferSize(kFrameBytes * inputChannels * 4);
        sink->setBufferSize(kFrameBytes * outputChannels * 4);
        playback = sink->start();
        capture = source->start();
        if (!capture || !playback) {
            stopDevices();
            return false;
        }
        captureConnection = QObject::connect(capture, &QIODevice::readyRead, owner, [owner, this] {
            const auto input = capture->readAll();
            if (muted) return;
            captureBuffer += input;
            const int frameSize = kFrameBytes * inputChannels;
            while (captureBuffer.size() >= frameSize) {
                auto frame = captureBuffer.first(frameSize);
                captureBuffer.remove(0, frameSize);
                if (inputChannels == 2) {
                    QByteArray mono(kFrameBytes, Qt::Uninitialized);
                    for (int n = 0; n < kFrameSamples; ++n) {
                        const auto* sample = frame.constData() + n * 4;
                        const auto mixed = (int(qFromLittleEndian<qint16>(sample)) + qFromLittleEndian<qint16>(sample + 2)) / 2;
                        qToLittleEndian<qint16>(static_cast<qint16>(mixed), mono.data() + n * 2);
                    }
                    frame = std::move(mono);
                }
                owner->sendFrame(frame);
            }
        });
        return true;
    }

    void play(const QByteArray& pcm) {
        if (!playback) return;
        if (outputChannels == 1) {
            playback->write(pcm);
            return;
        }
        QByteArray stereo(kFrameBytes * 2, Qt::Uninitialized);
        for (int n = 0; n < kFrameSamples; ++n) {
            const auto sample = qFromLittleEndian<qint16>(pcm.constData() + n * 2);
            qToLittleEndian<qint16>(sample, stereo.data() + n * 4);
            qToLittleEndian<qint16>(sample, stereo.data() + n * 4 + 2);
        }
        playback->write(stereo);
    }

    QUdpSocket udp;
    QTimer registrationTimer;
    QTimer videoIdle;
    QByteArray sender, recipient, registration, keyObject;
    QByteArray inputId, outputId, captureBuffer;
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    QAudioSource* source = nullptr;
    QAudioSink* sink = nullptr;
    QMetaObject::Connection captureConnection;
    QMetaObject::Connection videoConnection, cameraErrorConnection;
    QMediaCaptureSession* cameraSession = nullptr;
    QCamera* camera = nullptr;
    QVideoSink* cameraSink = nullptr;
    QElapsedTimer videoInterval;
    QByteArray cameraId;
    bool cameraEnabled = false;
    QIODevice* capture = nullptr;
    QIODevice* playback = nullptr;
    int inputChannels = 1;
    int outputChannels = 1;
    int attempts = 0;
    quint32 lastReceived = 0;
    quint32 lastSent = 0;
    quint32 outboundVideoId = 0;
    quint32 inboundVideoId = 0;
    int videoPartsLeft = 0;
    QVector<QByteArray> fragments;
    bool ready = false;
    bool synthetic = false;
    bool muted = false;
};

NativeCallAudio::NativeCallAudio(QObject* parent) : QObject(parent), state_(std::make_unique<State>()) {}
NativeCallAudio::~NativeCallAudio() = default;

bool NativeCallAudio::start(const backend::CallRendezvousResult& route, const QByteArray& input,
                            const QByteArray& output, bool synthetic) {
    auto& state = *state_;
    if (state.algorithm || !route.ok) return false;
    const QUrl url(QStringLiteral("udp://") + QString::fromStdString(route.endpoint));
    if (!url.isValid() || url.host().isEmpty() || url.port() < 1 || url.port() > 65535) return false;
    auto secret = QByteArray::fromBase64(QByteArray::fromStdString(route.key_b64),
        QByteArray::Base64Encoding | QByteArray::AbortOnBase64DecodingErrors);
    const bool keyed = state.initializeKey(secret);
    if (!secret.isEmpty()) SecureZeroMemory(secret.data(), secret.size());
    if (!keyed) return false;
    state.sender = QByteArray::fromStdString(route.sender_id);
    state.recipient = QByteArray::fromStdString(route.recipient_id);
    state.registration = QByteArray::fromStdString(route.registration);
    state.inputId = input;
    state.outputId = output;
    state.synthetic = synthetic;
    state.registrationTimer.setInterval(250);
    state.videoIdle.setSingleShot(true);
    state.videoIdle.setInterval(3000);
    connect(&state.videoIdle,&QTimer::timeout,this,[this] {
        if(videoFrameReceived) videoFrameReceived(QImage{});
    });
    const auto registerRoute = [this, &state] {
        if (state.udp.state() != QAbstractSocket::ConnectedState) return;
        if (!state.ready && ++state.attempts > 12) {
            state.registrationTimer.stop();
            if (statusChanged) statusChanged(QStringLiteral("Could not reach the call relay."));
            return;
        }
        state.udp.write(relayPacket(state.sender, state.ready ? "CALLPING" : "CALLHELLO"));
    };
    connect(&state.registrationTimer, &QTimer::timeout, this, registerRoute);
    connect(&state.udp, &QUdpSocket::connected, this, [registerRoute, &state] {
        state.registrationTimer.start();
        registerRoute();
    });
    connect(&state.udp, &QUdpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
        if (statusChanged) statusChanged(QStringLiteral("Call audio connection error."));
    });
    connect(&state.udp, &QUdpSocket::readyRead, this, [this, &state] {
        while (state.udp.hasPendingDatagrams()) {
            const auto packet = state.udp.receiveDatagram(1500).data();
            if (packet.size() < 4) continue;
            const auto idSize = qFromBigEndian<quint32>(packet.constData());
            if (idSize > packet.size() - 4) continue;
            const auto id = packet.sliced(4, idSize);
            const auto body = packet.sliced(4 + idSize);
            const auto challengePrefix = QByteArrayLiteral("CALLCHALLENGE:");
            if (id == state.sender && !state.ready && body.startsWith(challengePrefix)) {
                const auto challenge = body.sliced(challengePrefix.size());
                if (challenge.size() != 40) continue;
                const auto proof = QMessageAuthenticationCode::hash(challenge, state.registration, QCryptographicHash::Sha256);
                state.udp.write(relayPacket(state.sender, "CALLAUTH:" + challenge + proof));
            } else if (id == state.sender && body == "CALLREADY" && !state.ready) {
                state.ready = true;
                state.registrationTimer.start(15'000);
                const bool devicesReady = state.startDevices(this);
                state.startCamera(this);
                if (statusChanged) statusChanged(devicesReady ? QStringLiteral("Connected") : QStringLiteral("Audio devices are unavailable."));
            } else if (state.ready && id == state.recipient) {
                const auto plain = state.crypt(body, false);
                if (plain.isEmpty()) continue;
                if(plain.size()!=kFrameBytes+4) {
                    auto frame=state.receiveVideo(plain);
                    if(frame) {
                        if(frame->isNull()) state.videoIdle.stop();
                        else state.videoIdle.start();
                        if(videoFrameReceived) videoFrameReceived(std::move(*frame));
                    }
                    continue;
                }
                const auto sequence = qFromBigEndian<quint32>(plain.constData());
                if (sequence <= state.lastReceived) continue;
                state.lastReceived = sequence;
                const auto frame = plain.sliced(4);
                state.play(frame);
                if (frameReceived) frameReceived(frame);
            }
        }
    });
    state.udp.connectToHost(url.host(), static_cast<quint16>(url.port()));
    return true;
}

void NativeCallAudio::setDevices(const QByteArray& input, const QByteArray& output) {
    auto& state = *state_;
    if (state.inputId == input && state.outputId == output) return;
    state.inputId = input;
    state.outputId = output;
    if (!state.ready || state.synthetic) return;
    state.stopDevices();
    const bool devicesReady = state.startDevices(this);
    if (statusChanged) statusChanged(devicesReady ? QStringLiteral("Connected") : QStringLiteral("Audio devices are unavailable."));
}

void NativeCallAudio::setCamera(bool enabled, const QByteArray& device) {
    auto& state=*state_;
    if(state.cameraEnabled==enabled && state.cameraId==device) return;
    const bool closing=state.cameraEnabled && !enabled;
    state.cameraEnabled=enabled;
    state.cameraId=device;
    if(!state.ready) return;
    state.stopCamera();
    if(closing) state.stopVideoSending();
    state.startCamera(this);
}

void NativeCallAudio::setMuted(bool muted) {
    state_->muted = muted;
    if (muted) state_->captureBuffer.clear();
}

bool NativeCallAudio::sendFrame(const QByteArray& monoPcm) {
    auto& state = *state_;
    if (!state.ready || state.muted || monoPcm.size() != kFrameBytes
        || state.lastSent == std::numeric_limits<quint32>::max()) return false;
    QByteArray payload(4, Qt::Uninitialized);
    qToBigEndian<quint32>(++state.lastSent, payload.data());
    payload += monoPcm;
    return state.sendEncrypted(payload);
}

bool NativeCallAudio::sendVideoFrame(const QImage& image) {
    auto& state=*state_;
    if(!state.ready || image.isNull() || state.outboundVideoId==std::numeric_limits<quint32>::max()) return false;
    const auto scaled=image.scaled(kVideoWidth,kVideoHeight,Qt::KeepAspectRatio,Qt::SmoothTransformation);
    QByteArray encoded;
    QBuffer buffer(&encoded);
    if(!buffer.open(QIODevice::WriteOnly) || !scaled.save(&buffer,"JPEG",55)) return false;
    const auto count=(encoded.size()+kVideoFragmentBytes-1)/kVideoFragmentBytes;
    if(count<1 || count>kMaxVideoFragments) return false;
    const auto id=++state.outboundVideoId;
    for(int index=0;index<count;++index) {
        auto part=encoded.mid(index*kVideoFragmentBytes,kVideoFragmentBytes);
        QByteArray header(kVideoHeaderBytes,Qt::Uninitialized);
        qToBigEndian<quint32>(kVideoFragmentTag,header.data());
        qToBigEndian<quint32>(id,header.data()+4);
        qToBigEndian<quint16>(static_cast<quint16>(index),header.data()+8);
        qToBigEndian<quint16>(static_cast<quint16>(count),header.data()+10);
        if(!state.sendEncrypted(header+part)) return false;
    }
    return true;
}

}  // namespace telegram_like::client::app_desktop
