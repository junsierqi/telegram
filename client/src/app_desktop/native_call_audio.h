#pragma once

#include "backend/backend_models.h"

#include <QByteArray>
#include <QImage>
#include <QObject>
#include <QString>
#include <QCapturableWindow>

#include <functional>
#include <memory>

class QScreen;

namespace telegram_like::client::app_desktop {

class NativeCallAudio final : public QObject {
public:
    explicit NativeCallAudio(QObject* parent = nullptr);
    ~NativeCallAudio() override;

    bool start(const backend::CallRendezvousResult& route, const QByteArray& input, const QByteArray& output, bool synthetic);
    void setDevices(const QByteArray& input, const QByteArray& output);
    void setCamera(bool enabled, const QByteArray& device);
    bool startScreenShare(QScreen* screen, const QCapturableWindow& window);
    void stopScreenShare(QString error = {});
    bool isScreenSharing() const;
    void setMuted(bool muted);
    bool sendFrame(const QByteArray& monoPcm);
    bool sendVideoFrame(const QImage& image);

    std::function<void(QString)> statusChanged;
    std::function<void(QByteArray)> frameReceived;
    std::function<void(QImage)> videoFrameReceived;
    std::function<void()> cameraUnavailable;
    std::function<void(bool, QString)> screenShareChanged;

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace telegram_like::client::app_desktop
