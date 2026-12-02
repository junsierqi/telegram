#pragma once

#include "app_desktop/calls/conference_window.h"

#include <QDialog>

namespace telegram_like::client::app_desktop {

class ConferenceLinkBox final : public QDialog {
public:
    ConferenceLinkBox(ConferenceWindowOptions options, backend::ConferenceResult invitation,
                      QWidget* parent = nullptr);
    ~ConferenceLinkBox() override;

    std::function<void(backend::ConferenceResult, std::string)> joined;
    std::function<void(backend::ConferenceResult)> invitation_changed;
    std::function<void(std::string, backend::MessageResult)> message_sent;

private:
    struct State;
    std::unique_ptr<State> state_;
    void rotate_link();
    void join_call();
    void share_link();
};

} // namespace telegram_like::client::app_desktop
