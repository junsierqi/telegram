#pragma once

#include "app_desktop/calls/conference_window.h"
#include "calls/conference_link.h"

#include <QDialog>

namespace telegram_like::client::app_desktop {

class ConferenceJoinBox final : public QDialog {
public:
    ConferenceJoinBox(ConferenceWindowOptions options, calls::ConferenceInvitation invitation,
                      QWidget* parent = nullptr);
    ~ConferenceJoinBox() override;

    std::function<void(backend::ConferenceResult, std::string)> joined;

private:
    struct State;
    std::unique_ptr<State> state_;
    void refresh();
    void join_call();
};

} // namespace telegram_like::client::app_desktop
