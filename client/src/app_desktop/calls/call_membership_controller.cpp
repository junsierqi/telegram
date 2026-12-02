#include "app_desktop/calls/call_membership_controller.h"

#include <QCoreApplication>
#include <QPointer>
#include <QScopeGuard>
#include <QTimer>

#include <algorithm>
#include <thread>

namespace telegram_like::client::app_desktop {

struct CallMembershipController::State {
    CallMembershipOptions options;
    QTimer* timer = nullptr;
    bool pending = false;
};

CallMembershipController::CallMembershipController(CallMembershipOptions options, QObject* parent)
    : QObject(parent), state_(std::make_unique<State>()) {
    state_->options = std::move(options);
    if (!state_->options.account_valid) {
        state_->options.account_valid = [] { return true; };
    }
    setObjectName("callMembershipController");
    state_->timer = new QTimer(this);
    state_->timer->setObjectName("callLeaseTimer");
    connect(state_->timer, &QTimer::timeout, this, [this] { refresh(); });
    if (state_->options.provider && !state_->options.call_id.empty() && state_->options.timeout_ms > 0) {
        state_->timer->start(std::clamp(state_->options.timeout_ms / 3, 1000, 10000));
    }
}

CallMembershipController::~CallMembershipController() = default;

void CallMembershipController::refresh() {
    if (!state_->options.account_valid()) {
        state_->timer->stop();
        return;
    }
    if (state_->pending) {
        return;
    }
    state_->pending = true;
    const auto provider = state_->options.provider;
    const auto id = state_->options.call_id;
    const QPointer guard(this);
    std::thread([guard, provider, id] {
        auto result = provider->call_heartbeat(id);
        QMetaObject::invokeMethod(qApp, [guard, result = std::move(result)]() mutable {
            if (!guard) {
                return;
            }
            const auto reset = qScopeGuard([guard] {
                if (guard) {
                    guard->state_->pending = false;
                }
            });
            auto& state = *guard->state_;
            if (!state.options.account_valid()) {
                state.timer->stop();
                return;
            }
            if (result.ok) {
                const auto callback = state.options.renewed;
                if (callback) {
                    callback(std::move(result));
                }
            } else if (result.error_code == "call_not_active" || result.error_code == "unknown_call"
                    || result.error_code == "invalid_session" || result.error_code == "call_participant_denied") {
                state.timer->stop();
                const auto callback = state.options.lost;
                if (callback) {
                    callback(std::move(result.error_code));
                }
            }
        }, Qt::QueuedConnection);
    }).detach();
}

} // namespace telegram_like::client::app_desktop
