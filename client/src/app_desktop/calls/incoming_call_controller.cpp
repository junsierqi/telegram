#include "app_desktop/calls/incoming_call_controller.h"

#include <QCoreApplication>
#include <QPointer>
#include <QScopeGuard>
#include <QTimer>

#include <deque>
#include <map>
#include <set>
#include <thread>

namespace telegram_like::client::app_desktop {

struct IncomingCallController::State {
    IncomingCallOptions options;
    QTimer* timer = nullptr;
    bool pending = false;
    std::set<std::string> ringing_ids;
    std::map<std::string, backend::CallStateResult> latest;
    std::deque<std::string> order;
};

IncomingCallController::IncomingCallController(IncomingCallOptions options, QObject* parent)
    : QObject(parent), state_(std::make_unique<State>()) {
    state_->options = std::move(options);
    if (!state_->options.account_valid) {
        state_->options.account_valid = [] { return true; };
    }
    setObjectName("incomingCallController");
    state_->timer = new QTimer(this);
    state_->timer->setInterval(2000);
    connect(state_->timer, &QTimer::timeout, this, [this] { refresh(); });
    if (state_->options.provider && !state_->options.actor_user_id.empty()) {
        state_->timer->start();
        QTimer::singleShot(0, this, [this] { refresh(); });
    }
}

IncomingCallController::~IncomingCallController() = default;

void IncomingCallController::observe(backend::CallStateResult call) {
    if (!call.ok || call.call_id.empty() || (call.callee_user_id != state_->options.actor_user_id
            && call.caller_user_id != state_->options.actor_user_id)
            || !state_->options.account_valid()) {
        return;
    }
    const auto found = state_->latest.find(call.call_id);
    if (found != state_->latest.end()) {
        const auto& previous = found->second.state;
        const bool terminal = previous != "ringing" && previous != "accepted";
        if ((terminal && (call.state == "ringing" || call.state == "accepted"))
                || (previous == "accepted" && call.state == "ringing")) {
            return;
        }
    } else {
        state_->order.push_back(call.call_id);
    }
    state_->latest[call.call_id] = call;
    if (state_->order.size() > 512) {
        state_->latest.erase(state_->order.front());
        state_->order.pop_front();
    }
    if (call.state == "ringing" && call.callee_user_id == state_->options.actor_user_id) {
        state_->ringing_ids.insert(call.call_id);
    } else {
        state_->ringing_ids.erase(call.call_id);
    }
    const auto callback = changed;
    if (callback) {
        callback(call);
    }
}

std::optional<backend::CallStateResult> IncomingCallController::latest_state(const std::string& id) const {
    const auto found = state_->latest.find(id);
    return found == state_->latest.end() ? std::nullopt : std::optional(found->second);
}

void IncomingCallController::refresh() {
    if (!state_->options.account_valid()) {
        state_->timer->stop();
        return;
    }
    if (state_->pending) {
        return;
    }
    state_->pending = true;
    const auto provider = state_->options.provider;
    const auto known = state_->ringing_ids;
    const auto request_id = state_->options.outgoing_request_id ? state_->options.outgoing_request_id() : std::string();
    const QPointer guard(this);
    std::thread([guard, provider, known, request_id] {
        auto pending = provider->pending_calls();
        std::vector<backend::CallStateResult> updates;
        std::vector<std::string> missing;
        if (pending.ok) {
            std::set<std::string> ids;
            for (const auto& call : pending.calls) {
                ids.insert(call.call_id);
            }
            int queried = 0;
            for (const auto& id : known) {
                if (!ids.count(id)) {
                    if (queried++ == 32) {
                        break;
                    }
                    auto state = provider->get_call(id);
                    if (state.ok) {
                        updates.push_back(std::move(state));
                    } else if (state.error_code == "unknown_call" || state.error_code == "call_not_active") {
                        missing.push_back(id);
                    }
                }
            }
            if (!request_id.empty()) {
                auto state = provider->get_call_request(request_id);
                if (state.ok) {
                    updates.push_back(std::move(state));
                }
            }
        }
        QMetaObject::invokeMethod(qApp, [guard, pending = std::move(pending), updates = std::move(updates),
                                       missing = std::move(missing)]() mutable {
            if (!guard) {
                return;
            }
            const auto reset = qScopeGuard([guard] {
                if (guard) {
                    guard->state_->pending = false;
                }
            });
            if (!guard->state_->options.account_valid()) {
                guard->state_->timer->stop();
                return;
            }
            if (!pending.ok) {
                if (pending.error_code == "unsupported_provider" || pending.error_code == "unknown_message_type"
                        || pending.error_code == "unsupported_message_type") {
                    guard->state_->timer->stop();
                }
                return;
            }
            for (auto& call : pending.calls) {
                if (!guard) {
                    return;
                }
                guard->observe(std::move(call));
            }
            for (auto& call : updates) {
                if (!guard) {
                    return;
                }
                guard->observe(std::move(call));
            }
            for (const auto& id : missing) {
                if (!guard) {
                    return;
                }
                if (guard->state_->ringing_ids.erase(id)) {
                    const auto callback = guard->unavailable;
                    if (callback) {
                        callback(id);
                    }
                }
            }
        }, Qt::QueuedConnection);
    }).detach();
}

} // namespace telegram_like::client::app_desktop
