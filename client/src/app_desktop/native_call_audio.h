#pragma once

#include "backend/backend_models.h"

#include <QByteArray>
#include <QObject>
#include <QString>

#include <functional>
#include <memory>

namespace telegram_like::client::app_desktop {

class NativeCallAudio final : public QObject {
public:
    explicit NativeCallAudio(QObject* parent = nullptr);
    ~NativeCallAudio() override;

    bool start(const backend::CallRendezvousResult& route, const QByteArray& input, const QByteArray& output, bool synthetic);
    void setDevices(const QByteArray& input, const QByteArray& output);
    void setMuted(bool muted);
    bool sendFrame(const QByteArray& monoPcm);

    std::function<void(QString)> statusChanged;
    std::function<void(QByteArray)> frameReceived;

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace telegram_like::client::app_desktop
