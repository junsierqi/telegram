#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace telegram_like::client::sync {

struct ReadAcknowledgementAttempt {
    std::uint64_t attempt_id = 0;
    std::string conversation_id;
    std::string message_id;
    bool operator==(const ReadAcknowledgementAttempt&) const = default;
};

// Caller-serialized target policy. The adapter supplies monotonic milliseconds
// and observes only actually seen targets; this class grants no read permission.
class ReadAcknowledgementQueue final {
public:
    bool observe(const std::string& conversation_id, const std::string& message_id, long long now_ms);
    std::optional<ReadAcknowledgementAttempt> begin(long long now_ms);
    bool accepts(const ReadAcknowledgementAttempt& attempt) const;
    bool complete(const ReadAcknowledgementAttempt& attempt, bool success, bool retryable, long long now_ms);
    void forget(const std::string& conversation_id);
    std::optional<long long> next_due_ms() const;
    bool has_pending() const;

private:
    struct Entry {
        std::uint64_t epoch = 0;
        std::string desired;
        std::string confirmed;
        std::string blocked;
        long long due_ms = 0;
        unsigned failures = 0;
        bool queued = false;
    };
    void schedule(const std::string& conversation_id, Entry& entry);
    std::map<std::string, Entry> entries_;
    std::deque<std::pair<std::string, std::uint64_t>> ready_;
    std::optional<ReadAcknowledgementAttempt> in_flight_;
    std::uint64_t in_flight_epoch_ = 0;
    std::uint64_t sequence_ = 0;
};

} // namespace telegram_like::client::sync
