#include "app_desktop/calls/call_authorization_controller.h"

#include <QCoreApplication>
#include <QPointer>
#include <QTimer>
#include <exception>
#include <thread>
#include <utility>

namespace telegram_like::client::app_desktop {

CallAuthorizationController::CallAuthorizationController(CallAuthorizationOptions options, QObject* parent)
    : QObject(parent), options_(std::move(options)) {
    setObjectName("callAuthorizationController");
    if (options_.provider) {
        actor_ = options_.provider->user_id();
        session_ = options_.provider->session_id();
    }
    QTimer::singleShot(0, this, [this] { refresh(); });
}

const CallAuthorizationState& CallAuthorizationController::state() const noexcept {
    return state_;
}

bool CallAuthorizationController::accepts_calls() const {
    return account_valid() && state_.loaded && !state_.pending && !state_.calls_disabled;
}

bool CallAuthorizationController::account_valid() const {
    return options_.provider && !actor_.empty() && !session_.empty()
        && options_.provider->user_id() == actor_ && options_.provider->session_id() == session_
        && (!options_.account_valid || options_.account_valid());
}

void CallAuthorizationController::refresh() {
    request({});
}

void CallAuthorizationController::set_calls_disabled(bool disabled) {
    if (state_.loaded && !state_.pending && state_.calls_disabled != disabled) {
        request(disabled);
    }
}

void CallAuthorizationController::request(std::optional<bool> disabled) {
    if (!account_valid() || state_.pending) {
        return;
    }
    const auto previous = state_;
    const auto operation = ++operation_;
    const auto provider = options_.provider;
    const QPointer guard(this);
    state_.pending = true;
    state_.error_code.clear();
    state_.error_message.clear();
    if (disabled.has_value()) {
        state_.calls_disabled = *disabled;
    }
    emit state_changed();
    if (!guard || !guard->account_valid() || guard->operation_ != operation) {
        return;
    }
    std::thread([guard, provider, operation, disabled, previous] {
        backend::SessionCallSettingsResult result;
        try {
            result = provider->session_call_settings(disabled);
        } catch (const std::exception&) {
            result.error_code = "transport_error";
            result.error_message = "Call settings could not be loaded. Please try again.";
        }
        QMetaObject::invokeMethod(qApp, [guard, operation, previous, disabled, result = std::move(result)] {
            if (!guard || guard->operation_ != operation || !guard->account_valid()) {
                return;
            }
            if (result.ok) {
                guard->state_ = {true, result.calls_disabled, false, {}, {}};
            } else {
                guard->state_ = previous;
                guard->state_.pending = false;
                if (disabled.has_value()) {
                    // A failed acknowledgment cannot confirm whether the write committed.
                    guard->state_.loaded = false;
                }
                guard->state_.error_code = result.error_code;
                guard->state_.error_message = result.error_message;
            }
            emit guard->state_changed();
            if (guard && !result.ok && disabled.has_value() && guard->account_valid()) {
                QTimer::singleShot(0, guard, [guard] {
                    if (guard) {
                        guard->refresh();
                    }
                });
            }
        }, Qt::QueuedConnection);
    }).detach();
}

} // namespace telegram_like::client::app_desktop
