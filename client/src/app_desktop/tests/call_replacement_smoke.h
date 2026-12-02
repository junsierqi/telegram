#pragma once

#include "backend/chat_backend.h"

#include <QPointer>
#include <QString>
#include <QWidget>

#include <functional>

namespace telegram_like::client::app_desktop {

struct CallReplacementSmokeActions {
    std::shared_ptr<backend::ChatBackend> peer;
    std::string actor;
    std::string call_id;
    QPointer<QWidget> phone_window;
    std::function<void(const QString&)> open_invitation;
    std::function<void()> verify_old_media;
    std::function<void()> verify_media_probes;
    QString evidence_dir;
};

void verify_call_replacement_workflow(const CallReplacementSmokeActions& actions);

} // namespace telegram_like::client::app_desktop
