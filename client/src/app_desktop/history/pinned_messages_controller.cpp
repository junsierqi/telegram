#include "app_desktop/history/pinned_messages_controller.h"

#include <QCoreApplication>
#include <QPointer>

#include <exception>
#include <thread>
#include <utility>

namespace telegram_like::client::app_desktop {

PinnedMessagesController::PinnedMessagesController(QObject* parent, Context context, std::function<void()> changed)
    : QObject(parent), context_(std::move(context)), changed_(std::move(changed)) {
}

bool PinnedMessagesController::update_context() {
    auto current = context_();
    if (current == owner_) {
        return false;
    }
    owner_ = std::move(current);
    ++epoch_;
    queued_.reset();
    refresh_query_ = {};
    state_.reset(owner_.scope, owner_.conversation);
    error_.clear();
    return true;
}

void PinnedMessagesController::synchronize() {
    if (update_context()) {
        refresh();
    }
}

void PinnedMessagesController::set_preview(const backend::MessagePinsResult& result) {
    (void)update_context();
    ++epoch_;
    queued_.reset();
    error_.clear();
    if (!state_.apply(owner_.scope, result)) {
        state_.reset(owner_.scope, owner_.conversation);
        error_ = "bad_preview";
    } else {
        refresh_query_ = result.query;
    }
}

void PinnedMessagesController::refresh(std::string around, bool include_anchor, std::string search,
                                      std::string sender, long long around_created_at_ms) {
    (void)update_context();
    ++epoch_;
    backend::MessagePinsQuery query;
    query.conversation_id = owner_.conversation;
    query.around_message_id = std::move(around);
    query.include_anchor = include_anchor;
    query.text_query = std::move(search);
    query.sender_user_id = std::move(sender);
    query.around_created_at_ms = around_created_at_ms;
    refresh_query_ = query;
    queued_ = std::move(query);
    error_.clear();
    pump();
    changed_();
}

void PinnedMessagesController::refresh_current() {
    if (update_context()) {
        refresh();
        return;
    }
    const auto query = refresh_query_;
    refresh(query.around_message_id, query.include_anchor, query.text_query,
        query.sender_user_id, query.around_created_at_ms);
}

void PinnedMessagesController::page(bool older) {
    if (update_context()) {
        refresh();
        return;
    }
    const auto* metadata = state_.metadata();
    if (loading() || clearing_ || !metadata) {
        return;
    }
    const auto cursor = older ? state_.before_cursor() : state_.after_cursor();
    if (cursor.empty()) {
        return;
    }
    auto query = metadata->query;
    query.around_message_id.clear();
    query.around_created_at_ms = 0;
    query.before_message_id = older ? cursor : std::string{};
    query.after_message_id = older ? std::string{} : cursor;
    query.expected_token = metadata->page_token;
    queued_ = std::move(query);
    error_.clear();
    pump();
    changed_();
}

void PinnedMessagesController::load_older() {
    page(true);
}

void PinnedMessagesController::load_newer() {
    page(false);
}

void PinnedMessagesController::pump() {
    if (pending_ || clearing_ || !queued_) {
        return;
    }
    if (!owner_.provider || owner_.actor.empty() || owner_.session.empty() || owner_.scope.empty()
            || owner_.conversation.empty()) {
        queued_.reset();
        return;
    }
    const auto owner = owner_;
    const auto epoch = epoch_;
    const auto query = std::move(*queued_);
    queued_.reset();
    pending_ = true;
    std::thread([guard = QPointer<PinnedMessagesController>(this), owner, epoch, query] {
        backend::MessagePinsResult result;
        try {
            result = owner.provider->message_pins(query);
        } catch (const std::exception&) {
            result.error_code = "request_failed";
        }
        QMetaObject::invokeMethod(qApp, [guard, owner, epoch, result = std::move(result)] {
            if (!guard) {
                return;
            }
            guard->pending_ = false;
            (void)guard->update_context();
            if (guard->owner_ == owner && guard->epoch_ == epoch) {
                if (!result.ok || !guard->state_.apply(owner.scope, result)) {
                    guard->error_ = result.error_code.empty() ? "bad_response" : result.error_code;
                } else {
                    guard->error_.clear();
                }
            }
            guard->pump();
            guard->changed_();
        }, Qt::QueuedConnection);
    }).detach();
}

void PinnedMessagesController::clear_all(std::function<void(const backend::MessagePinsClearResult&)> completed) {
    if (update_context()) {
        refresh();
        return;
    }
    const auto* metadata = state_.metadata();
    if (!metadata || !metadata->can_manage || loading() || clearing_ || !owner_.provider) {
        return;
    }
    const auto owner = owner_;
    const auto epoch = ++epoch_;
    const auto token = metadata->state_token;
    const auto count = metadata->count;
    clearing_ = true;
    std::thread([guard = QPointer<PinnedMessagesController>(this), owner, epoch, token, count,
                 completed = std::move(completed)] {
        backend::MessagePinsClearResult result;
        try {
            result = owner.provider->clear_message_pins(owner.conversation, token, count);
            if (!result.ok && (result.error_code == "transport_error" || result.error_code == "bad_response"
                    || result.error_code == "unknown")) {
                backend::MessagePinsQuery query;
                query.conversation_id = owner.conversation;
                const auto readback = owner.provider->message_pins(query);
                if (readback.ok && readback.count == 0) {
                    result = {};
                    result.ok = true;
                    result.conversation_id = owner.conversation;
                    result.expected_token = token;
                    result.remaining_count = 0;
                    result.state_token = readback.state_token;
                    result.version = readback.conversation.version;
                }
            }
        } catch (const std::exception&) {
            result.error_code = "request_failed";
        }
        QMetaObject::invokeMethod(qApp, [guard, owner, epoch, result = std::move(result), completed] {
            if (!guard) {
                return;
            }
            guard->clearing_ = false;
            (void)guard->update_context();
            if (guard->owner_ == owner && guard->epoch_ == epoch) {
                if (completed) {
                    completed(result);
                }
                guard->refresh();
            } else {
                guard->pump();
                guard->changed_();
            }
        }, Qt::QueuedConnection);
    }).detach();
    changed_();
}

} // namespace telegram_like::client::app_desktop
