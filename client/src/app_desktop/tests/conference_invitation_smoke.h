#pragma once

#include "backend/chat_backend.h"

#include <QString>

class QAbstractButton;

namespace telegram_like::client::app_desktop {

void verify_incoming_conference_workflow(
    const std::shared_ptr<backend::ChatBackend>& peer, const std::string& actor,
    const QString& evidence_dir, QAbstractButton* call_action);

} // namespace telegram_like::client::app_desktop
