#include "app_desktop/archive/archive_search_controller.h"

#include <set>
#include <utility>

namespace telegram_like::client::app_desktop {
ArchiveSearchController::ArchiveSearchController(QObject* parent, Context context)
    : QObject(parent), context_(std::move(context)), requests_(this) {
    debounce_.setSingleShot(true);
    debounce_.setInterval(250);
    QObject::connect(&debounce_, &QTimer::timeout, this, [this] { request_page(0); });
}

ArchiveSearchController::~ArchiveSearchController() { requests_.invalidate(); }

bool ArchiveSearchController::synchronize() {
    const auto next = context_();
    if (next == current_) {
        return false;
    }
    current_ = next;
    cancel();
    if (scope_changed) {
        scope_changed();
    }
    return true;
}

void ArchiveSearchController::publish() {
    if (changed) {
        changed();
    }
}

void ArchiveSearchController::cancel() {
    requests_.next_generation();
    debounce_.stop();
    state_ = {};
}

void ArchiveSearchController::set_query(const QString& query) {
    if (synchronize()) {
        publish();
        return;
    }
    const auto normalized = query.trimmed();
    if (state_.query == normalized) {
        return;
    }
    cancel();
    state_.query = normalized;
    if (!normalized.isEmpty()) {
        state_.loading = true;
        debounce_.start();
    }
    publish();
}

void ArchiveSearchController::submit() {
    if (synchronize()) {
        publish();
        return;
    }
    if (state_.query.isEmpty()) {
        return;
    }
    if (debounce_.isActive()) {
        debounce_.stop();
        request_page(0);
    } else if (!state_.loading) {
        const auto query = state_.query;
        cancel();
        state_.query = query;
        state_.loading = true;
        request_page(0);
    }
}

void ArchiveSearchController::refresh() {
    if (synchronize()) {
        publish();
        return;
    }
    const auto query = state_.query;
    cancel();
    state_.query = query;
    if (!query.isEmpty()) {
        state_.loading = true;
        debounce_.start();
    }
    publish();
}

void ArchiveSearchController::load_more() {
    if (synchronize()) {
        publish();
        return;
    }
    if (state_.loading || !state_.has_more || !state_.error.isEmpty()) {
        return;
    }
    state_.loading = true;
    request_page(state_.next_offset);
}

void ArchiveSearchController::request_page(int offset) {
    if (synchronize()) {
        publish();
        return;
    }
    if (state_.query.isEmpty()) {
        return;
    }
    if (!current_.provider || current_.actor.empty()) {
        state_.loading = false;
        state_.error = "Search is unavailable.";
        publish();
        return;
    }
    const auto context = current_;
    const auto query = state_.query;
    const auto token = requests_.capture();
    state_.loading = true;
    state_.error.clear();
    requests_.run([this, token, context, query, offset] {
        const auto result = context.provider->search_archived_messages(query.toStdString(), 20, offset);
        async::QtRequestContext::post(token, [this, context, query, offset, result] {
            if (context_() != context || current_ != context || state_.query != query) {
                synchronize();
                publish();
                return;
            }
            state_.loading = false;
            if (!result.ok || (result.has_more && (result.results.empty() || result.next_offset <= offset)) ||
                result.next_offset < offset) {
                state_.error = result.ok                      ? QString("Search returned an invalid page. Try again.")
                               : result.error_message.empty() ? QString("Could not search. Try again.")
                                                              : QString::fromStdString(result.error_message);
                publish();
                return;
            }
            if (!offset) {
                state_.results.clear();
            }
            const auto previous_size = state_.results.size();
            std::set<std::pair<std::string, std::string>> known;
            for (const auto& item : state_.results) {
                known.emplace(item.conversation_id, item.message_id);
            }
            for (const auto& item : result.results) {
                if (!item.conversation_id.empty() && !item.message_id.empty() &&
                    known.emplace(item.conversation_id, item.message_id).second) {
                    state_.results.push_back(item);
                }
            }
            if (result.has_more && state_.results.size() == previous_size) {
                state_.error = "Search returned a repeated page. Try again.";
                publish();
                return;
            }
            state_.next_offset = result.next_offset;
            state_.has_more = result.has_more;
            publish();
        });
    });
    publish();
}
} // namespace telegram_like::client::app_desktop
