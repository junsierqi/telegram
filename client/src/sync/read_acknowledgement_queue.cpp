#include "sync/read_acknowledgement_queue.h"

#include <algorithm>
#include <limits>

namespace telegram_like::client::sync {

void ReadAcknowledgementQueue::schedule(const std::string& conversation_id, Entry& entry) {
    if (!entry.queued) {
        entry.queued = true;
        ready_.emplace_back(conversation_id, entry.epoch);
    }
}

bool ReadAcknowledgementQueue::observe(
        const std::string& conversation_id, const std::string& message_id, long long now_ms) {
    if (conversation_id.empty() || message_id.empty()) {
        return false;
    }
    auto [found, inserted] = entries_.try_emplace(conversation_id);
    auto& entry = found->second;
    if (inserted) {
        entry.epoch = ++sequence_;
    }
    const bool pending = in_flight_ && in_flight_->conversation_id == conversation_id
        && in_flight_epoch_ == entry.epoch;
    if (message_id == entry.confirmed || message_id == entry.blocked
            || (message_id == entry.desired && (entry.queued || pending))) {
        return false;
    }
    entry.desired = message_id;
    entry.blocked.clear();
    entry.failures = 0;
    entry.due_ms = (std::max)(0LL, now_ms);
    if (!pending) {
        schedule(conversation_id, entry);
    }
    return true;
}

std::optional<ReadAcknowledgementAttempt> ReadAcknowledgementQueue::begin(long long now_ms) {
    if (in_flight_) {
        return std::nullopt;
    }
    const auto remaining = ready_.size();
    for (std::size_t index = 0; index < remaining; ++index) {
        auto [conversation_id, epoch] = std::move(ready_.front());
        ready_.pop_front();
        const auto found = entries_.find(conversation_id);
        if (found == entries_.end() || found->second.epoch != epoch || !found->second.queued) {
            continue;
        }
        auto& entry = found->second;
        if (entry.due_ms > now_ms) {
            ready_.emplace_back(conversation_id, epoch);
            continue;
        }
        entry.queued = false;
        in_flight_ = ReadAcknowledgementAttempt{++sequence_, conversation_id, entry.desired};
        in_flight_epoch_ = epoch;
        return in_flight_;
    }
    return std::nullopt;
}

bool ReadAcknowledgementQueue::accepts(const ReadAcknowledgementAttempt& attempt) const {
    if (!in_flight_ || *in_flight_ != attempt) {
        return false;
    }
    const auto found = entries_.find(attempt.conversation_id);
    return found != entries_.end() && found->second.epoch == in_flight_epoch_;
}

bool ReadAcknowledgementQueue::complete(
        const ReadAcknowledgementAttempt& attempt, bool success, bool retryable, long long now_ms) {
    if (!in_flight_ || *in_flight_ != attempt) {
        return false;
    }
    const auto epoch = in_flight_epoch_;
    in_flight_.reset();
    const auto found = entries_.find(attempt.conversation_id);
    if (found == entries_.end() || found->second.epoch != epoch) {
        return true;
    }
    auto& entry = found->second;
    now_ms = (std::max)(0LL, now_ms);
    if (success) {
        entry.confirmed = attempt.message_id;
        entry.failures = 0;
        entry.blocked.clear();
    }
    if (entry.desired != attempt.message_id) {
        // The newer observed target subsumes the old one. Keep peer fairness.
        entry.due_ms = now_ms;
        entry.failures = 0;
        schedule(attempt.conversation_id, entry);
    } else if (!success && retryable) {
        entry.failures = (std::min)(7U, entry.failures + 1);
        const auto delay = (std::min)(30000LL, 500LL << (entry.failures - 1));
        const auto maximum = (std::numeric_limits<long long>::max)();
        entry.due_ms = delay > maximum - now_ms ? maximum : now_ms + delay;
        schedule(attempt.conversation_id, entry);
    } else if (!success) {
        entry.blocked = attempt.message_id;
    }
    return true;
}

void ReadAcknowledgementQueue::forget(const std::string& conversation_id) {
    entries_.erase(conversation_id);
    // An already running request still owns the slot until its completion.
}

std::optional<long long> ReadAcknowledgementQueue::next_due_ms() const {
    std::optional<long long> result;
    for (const auto& [conversation_id, epoch] : ready_) {
        const auto found = entries_.find(conversation_id);
        if (found != entries_.end() && found->second.epoch == epoch && found->second.queued) {
            if (!result || found->second.due_ms < *result) {
                result = found->second.due_ms;
            }
        }
    }
    return result;
}

bool ReadAcknowledgementQueue::has_pending() const {
    return in_flight_.has_value() || next_due_ms().has_value();
}

} // namespace telegram_like::client::sync
