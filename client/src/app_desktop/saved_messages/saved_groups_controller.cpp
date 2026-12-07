#include "app_desktop/saved_messages/saved_groups_controller.h"

#include <QCoreApplication>
#include <QPointer>

#include <algorithm>
#include <exception>
#include <thread>

namespace telegram_like::client::app_desktop {
SavedGroupsController::SavedGroupsController(QObject* parent, Context context,
                                             std::function<void()> changed)
    : QObject(parent), context_(std::move(context)), changed_(std::move(changed)) {
}

void SavedGroupsController::clear() {
    ++groups_epoch_;
    ++history_epoch_;
    groups_ = {};
    history_ = {};
    group_cursors_.clear();
    history_cursors_.clear();
    selected_.clear();
    groups_error_.clear();
    history_error_.clear();
    groups_request_ = Request::None;
    history_request_ = Request::None;
    // An old physical request remains in flight until its guarded completion.
}

bool SavedGroupsController::update_context() {
    auto current = context_();
    if (owner_ == current) {
        return false;
    }
    owner_ = std::move(current);
    clear();
    return true;
}

void SavedGroupsController::open() {
    open_ = true;
    refresh_groups();
}

void SavedGroupsController::close() {
    open_ = false;
    clear();
    changed_();
}

void SavedGroupsController::synchronize() {
    if (update_context()) {
        if (open_) {
            groups_request_ = Request::Refresh;
            pump();
        }
        changed_();
    }
}

bool SavedGroupsController::groups_loading() const {
    return open_ && (groups_request_ != Request::None || (pending_ && !pending_history_));
}

bool SavedGroupsController::history_loading() const {
    return open_ && !selected_.empty()
        && (history_request_ != Request::None || (pending_ && pending_history_));
}

void SavedGroupsController::refresh_groups() {
    update_context();
    if (!open_) {
        return;
    }
    ++groups_epoch_;
    groups_request_ = Request::Refresh;
    groups_error_.clear();
    pump();
    changed_();
}

void SavedGroupsController::load_more_groups() {
    if (update_context()) {
        refresh_groups();
        return;
    }
    if (!open_ || groups_loading() || !groups_.ok || groups_.next_before.empty()) {
        return;
    }
    groups_request_ = Request::More;
    groups_error_.clear();
    pump();
    changed_();
}

void SavedGroupsController::select_group(const std::string& group_id) {
    if (update_context()) {
        refresh_groups();
        return;
    }
    if (!open_) {
        return;
    }
    if (!group_id.empty() && std::none_of(groups_.groups.begin(), groups_.groups.end(),
            [&](const auto& group) { return group.group_id == group_id; })) {
        return;
    }
    ++history_epoch_;
    selected_ = group_id;
    history_ = {};
    history_cursors_.clear();
    history_error_.clear();
    history_request_ = selected_.empty() ? Request::None : Request::Refresh;
    pump();
    changed_();
}

void SavedGroupsController::refresh_history() {
    if (update_context()) {
        refresh_groups();
        return;
    }
    if (!open_ || selected_.empty()) {
        return;
    }
    ++history_epoch_;
    history_request_ = Request::Refresh;
    history_error_.clear();
    pump();
    changed_();
}

void SavedGroupsController::load_older() {
    if (update_context()) {
        refresh_groups();
        return;
    }
    if (!open_ || history_loading() || !history_.ok || !history_.conversation.has_more) {
        return;
    }
    history_request_ = Request::More;
    history_error_.clear();
    pump();
    changed_();
}

void SavedGroupsController::accept_groups(backend::SavedMessageGroupsResult result,
                                          const std::string& before) {
    if (!result.ok) {
        groups_error_ = result.error_code.empty() ? "request_failed" : result.error_code;
        return;
    }
    if (!before.empty() && (result.version != groups_.version
            || result.conversation_id != groups_.conversation_id)) {
        ++groups_epoch_;
        groups_request_ = Request::Refresh;
        return;
    }
    if (!result.next_before.empty() && (result.groups.empty() || result.next_before == before
            || (!before.empty() && group_cursors_.contains(result.next_before)))) {
        groups_error_ = "invalid_response";
        return;
    }
    if (before.empty()) {
        groups_ = std::move(result);
        group_cursors_.clear();
        if (!selected_.empty()) {
            // Absence from the first page is not proof that a selected group was removed.
            ++history_epoch_;
            history_request_ = Request::Refresh;
        }
    } else {
        std::set<std::string> ids;
        for (const auto& group : groups_.groups) {
            ids.insert(group.group_id);
        }
        for (auto& group : result.groups) {
            if (ids.insert(group.group_id).second) {
                groups_.groups.push_back(std::move(group));
            }
        }
        groups_.next_before = std::move(result.next_before);
    }
    if (!groups_.next_before.empty()) {
        group_cursors_.insert(groups_.next_before);
    }
    groups_error_.clear();
}

void SavedGroupsController::accept_history(backend::SavedMessageGroupHistoryResult result,
                                           const std::string& before) {
    if (!result.ok) {
        history_error_ = result.error_code.empty() ? "request_failed" : result.error_code;
        if (before.empty() || result.error_code == "unknown_message") {
            history_ = {};
            history_cursors_.clear();
        }
        return;
    }
    const auto& conversation = result.conversation;
    if (result.group.group_id != selected_ || conversation.conversation_id.empty()
            || conversation.participant_user_ids != std::vector<std::string>{owner_.actor}
            || (!groups_.conversation_id.empty() && conversation.conversation_id != groups_.conversation_id)) {
        history_error_ = "invalid_response";
        history_ = {};
        return;
    }
    if (!before.empty() && conversation.version != history_.conversation.version) {
        ++history_epoch_;
        history_request_ = Request::Refresh;
        return;
    }
    if (conversation.has_more && (conversation.messages.empty()
            || conversation.next_before_message_id.empty()
            || conversation.next_before_message_id == before
            || (!before.empty() && history_cursors_.contains(conversation.next_before_message_id)))) {
        history_error_ = "invalid_response";
        return;
    }
    if (before.empty()) {
        history_ = std::move(result);
        history_cursors_.clear();
    } else {
        std::set<std::string> ids;
        for (const auto& message : history_.conversation.messages) {
            ids.insert(message.message_id);
        }
        std::vector<backend::SyncedMessage> messages;
        for (auto& message : result.conversation.messages) {
            if (ids.insert(message.message_id).second) {
                messages.push_back(std::move(message));
            }
        }
        auto& existing = history_.conversation.messages;
        messages.insert(messages.end(), existing.begin(), existing.end());
        existing = std::move(messages);
        history_.conversation.has_more = conversation.has_more;
        history_.conversation.next_before_message_id = conversation.next_before_message_id;
        history_.group = std::move(result.group);
    }
    if (history_.conversation.has_more) {
        history_cursors_.insert(history_.conversation.next_before_message_id);
    }
    history_error_.clear();
}

void SavedGroupsController::pump() {
    if (pending_ || !open_) {
        return;
    }
    if (!owner_.provider || owner_.actor.empty()) {
        groups_request_ = Request::None;
        history_request_ = Request::None;
        groups_error_ = "not_authenticated";
        return;
    }
    if (groups_request_ == Request::None && history_request_ == Request::None) {
        return;
    }
    const bool history = history_request_ != Request::None;
    const auto request = history ? history_request_ : groups_request_;
    const auto epoch = history ? history_epoch_ : groups_epoch_;
    const auto before = request == Request::Refresh ? std::string{}
        : history ? history_.conversation.next_before_message_id : groups_.next_before;
    const auto group_id = selected_;
    const auto owner = owner_;
    (history ? history_request_ : groups_request_) = Request::None;
    pending_ = true;
    pending_history_ = history;
    std::thread([guard = QPointer<SavedGroupsController>(this), owner, history, epoch, before, group_id] {
        backend::SavedMessageGroupsResult groups_result;
        backend::SavedMessageGroupHistoryResult history_result;
        try {
            if (history) {
                history_result = owner.provider->saved_message_group_history(group_id, before, 50);
            } else {
                groups_result = owner.provider->saved_message_groups(before, 50);
            }
        } catch (const std::exception&) {
            groups_result.error_code = "request_failed";
            history_result.error_code = "request_failed";
        }
        QMetaObject::invokeMethod(QCoreApplication::instance(),
            [guard, owner, history, epoch, before, group_id,
             groups_result = std::move(groups_result), history_result = std::move(history_result)]() mutable {
                if (!guard) {
                    return;
                }
                guard->pending_ = false;
                const bool owner_changed = guard->update_context();
                if (owner_changed && guard->open_) {
                    guard->groups_request_ = Request::Refresh;
                }
                if (guard->open_ && guard->owner_ == owner) {
                    if (history && epoch == guard->history_epoch_ && group_id == guard->selected_) {
                        guard->accept_history(std::move(history_result), before);
                    } else if (!history && epoch == guard->groups_epoch_) {
                        guard->accept_groups(std::move(groups_result), before);
                    }
                }
                guard->pump();
                guard->changed_();
            }, Qt::QueuedConnection);
    }).detach();
}
} // namespace telegram_like::client::app_desktop
