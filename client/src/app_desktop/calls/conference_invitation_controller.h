#pragma once

#include "app_desktop/calls/conference_window.h"

#include <QObject>

namespace telegram_like::client::app_desktop {

class ConferenceInvitationController final : public QObject {
public:
    explicit ConferenceInvitationController(ConferenceWindowOptions options, QObject* parent = nullptr);
    ~ConferenceInvitationController() override;

    void observe(backend::ConferenceCallInvitation invitation);
    std::function<void(const backend::ConferenceCallInvitation&)> changed;

private:
    struct State;
    std::unique_ptr<State> state_;
    void refresh();
};

} // namespace telegram_like::client::app_desktop
