#include "app_desktop/join_requests_controller.h"

#include <QCoreApplication>
#include <QMetaObject>
#include <QPointer>
#include <QVariant>

#include <algorithm>
#include <exception>
#include <thread>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {

bool same_entries(const std::vector<backend::ConversationJoinRequest>& first,
    const std::vector<backend::ConversationJoinRequest>& second) {
    return first.size() == second.size() && std::equal(first.begin(), first.end(), second.begin(),
        [](const auto& a, const auto& b) {
            return a.user_id == b.user_id && a.invite_id == b.invite_id
                && a.requested_at_ms == b.requested_at_ms && a.display_name == b.display_name;
        });
}

bool permission_failure(const std::string& code) {
    return code == "conversation_access_denied" || code == "conversation_permission_denied";
}

} // namespace

NativeJoinRequestsController::NativeJoinRequestsController(QObject* parent,
    std::shared_ptr<backend::ChatBackend> provider, std::string conversation_id,
    std::uint64_t context_generation, std::function<bool()> context_valid,
    std::function<void()> changed, std::function<void(bool)> resolved)
    : QObject(parent)
    , provider_(std::move(provider))
    , conversation_id_(std::move(conversation_id))
    , actor_(provider_ ? provider_->user_id() : std::string())
    , session_(provider_ ? provider_->session_id() : std::string())
    , context_generation_(context_generation)
    , context_valid_(std::move(context_valid))
    , changed_(std::move(changed))
    , resolved_(std::move(resolved))
    , refresh_timer_(this) {
    setObjectName("projectJoinRequestsController");
    refresh_timer_.setInterval(3000);
    connect(&refresh_timer_, &QTimer::timeout, this, [this] {
        if (current() && state_.error_code.empty()) {
            refresh();
        }
    });
}

const NativeJoinRequestsState& NativeJoinRequestsController::state() const noexcept {
    return state_;
}

bool NativeJoinRequestsController::matches(const std::shared_ptr<backend::ChatBackend>& provider,
    const std::string& conversation_id, std::uint64_t context_generation) const {
    return !retired_ && provider_ && provider_ == provider && conversation_id_ == conversation_id
        && context_generation_ == context_generation && provider_->user_id() == actor_
        && provider_->session_id() == session_;
}

bool NativeJoinRequestsController::active() const {
    return current();
}

bool NativeJoinRequestsController::current() const {
    return !retired_ && provider_ && !actor_.empty() && !session_.empty()
        && provider_->user_id() == actor_ && provider_->session_id() == session_
        && context_valid_ && context_valid_();
}

void NativeJoinRequestsController::notify_changed() {
    ++state_.revision;
    if (!retired_ && changed_) {
        changed_();
    }
}

void NativeJoinRequestsController::ensure_loaded() {
    if (!reading_ && !pending_ && state_.error_code.empty()
        && (!state_.loaded || !refresh_timer_.isActive())) {
        refresh();
    }
}

void NativeJoinRequestsController::refresh() {
    if (!current()) {
        return;
    }
    if (reading_ || pending_) {
        refresh_requested_ = true;
        return;
    }
    const bool changed = !state_.error_code.empty();
    state_.error_code.clear();
    state_.permission_denied = false;
    if (changed) {
        notify_changed();
    }
    begin_read();
}

void NativeJoinRequestsController::begin_read() {
    refresh_timer_.stop();
    refresh_requested_ = false;
    reading_ = true;
    const auto operation = ++operation_;
    if (!state_.loaded) {
        state_.loading = true;
        notify_changed();
    }
    const QPointer<NativeJoinRequestsController> guard(this);
    std::thread([guard, provider = provider_, conversation = conversation_id_, operation] {
        backend::ConversationJoinRequestsResult result;
        try {
            result = provider->conversation_join_requests(conversation);
        } catch (const std::exception&) {
            result.error_code = "transport_error";
        }
        QMetaObject::invokeMethod(QCoreApplication::instance(),
            [guard, operation, result = std::move(result)]() mutable {
                if (guard) {
                    guard->finish_read(operation, std::move(result));
                }
            }, Qt::QueuedConnection);
    }).detach();
}

void NativeJoinRequestsController::finish_read(std::uint64_t operation,
    backend::ConversationJoinRequestsResult result) {
    if (operation != operation_) {
        setProperty("discardedReplies", property("discardedReplies").toInt() + 1);
        return;
    }
    reading_ = false;
    state_.loading = false;
    if (!current()) {
        setProperty("discardedReplies", property("discardedReplies").toInt() + 1);
        clear_pending();
        refresh_timer_.start();
        return;
    }
    if (!result.ok) {
        state_.error_code = result.error_code.empty() ? "transport_error" : result.error_code;
        state_.permission_denied = permission_failure(state_.error_code);
        if (state_.permission_denied) {
            state_.entries.clear();
        }
        clear_pending();
        notify_changed();
        return;
    }
    const bool changed = !state_.loaded || !same_entries(state_.entries, result.requests);
    state_.entries = std::move(result.requests);
    state_.loaded = true;
    if (pending_) {
        const bool exists = std::any_of(state_.entries.begin(), state_.entries.end(),
            [this](const auto& row) { return row.user_id == pending_->user_id; });
        if (!exists) {
            state_.error_code = "join_request_not_found";
            clear_pending();
            notify_changed();
            return;
        }
        begin_decision();
    } else if (refresh_requested_) {
        begin_read();
    } else {
        refresh_timer_.start();
    }
    if (changed) {
        notify_changed();
    }
}

bool NativeJoinRequestsController::resolve(const std::string& user_id, bool approved) {
    if (!current() || !state_.loaded || pending_ || !state_.error_code.empty()
        || std::none_of(state_.entries.begin(), state_.entries.end(),
            [&user_id](const auto& row) { return row.user_id == user_id; })) {
        return false;
    }
    pending_ = Decision{user_id, approved};
    state_.busy = true;
    state_.pending_user_id = user_id;
    refresh_timer_.stop();
    notify_changed();
    if (!reading_) {
        begin_decision();
    }
    return true;
}

void NativeJoinRequestsController::begin_decision() {
    const auto decision = *pending_;
    const auto operation = ++operation_;
    const QPointer<NativeJoinRequestsController> guard(this);
    std::thread([guard, provider = provider_, conversation = conversation_id_, decision, operation] {
        backend::AckResult result;
        try {
            result = provider->resolve_conversation_join_request(conversation, decision.user_id, decision.approved);
        } catch (const std::exception&) {
            result.error_code = "transport_error";
        }
        QMetaObject::invokeMethod(QCoreApplication::instance(),
            [guard, operation, decision, result = std::move(result)]() mutable {
                if (guard) {
                    guard->finish_decision(operation, decision, std::move(result));
                }
            }, Qt::QueuedConnection);
    }).detach();
}

void NativeJoinRequestsController::clear_pending() {
    pending_.reset();
    state_.busy = false;
    state_.pending_user_id.clear();
}

void NativeJoinRequestsController::finish_decision(std::uint64_t operation, Decision decision,
    backend::AckResult result) {
    if (operation != operation_) {
        setProperty("discardedReplies", property("discardedReplies").toInt() + 1);
        return;
    }
    clear_pending();
    if (!current()) {
        setProperty("discardedReplies", property("discardedReplies").toInt() + 1);
        refresh_timer_.start();
        return;
    }
    if (!result.ok) {
        state_.error_code = result.error_code.empty() ? "transport_error" : result.error_code;
        state_.permission_denied = permission_failure(state_.error_code);
        if (state_.permission_denied) {
            state_.entries.clear();
        }
        notify_changed();
        return;
    }
    std::erase_if(state_.entries, [&decision](const auto& row) { return row.user_id == decision.user_id; });
    notify_changed();
    if (resolved_) {
        resolved_(decision.approved);
    }
    refresh();
}

void NativeJoinRequestsController::retire() {
    retired_ = true;
    ++operation_;
    refresh_timer_.stop();
    clear_pending();
    changed_ = {};
    resolved_ = {};
}

} // namespace telegram_like::client::app_desktop
