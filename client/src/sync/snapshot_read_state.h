#pragma once

#include <cstdint>
#include <utility>

namespace telegram_like::client::sync {
// Caller-serialized request policy only. The owner keeps data, scope and permissions.
class SnapshotReadState {
public:
    [[nodiscard]] bool begin_read(bool force) noexcept {
        if (pending_) {
            refresh_queued_ = refresh_queued_ || force;
            return false;
        }
        if (requested_ && !force) {
            return false;
        }
        requested_ = true;
        pending_ = true;
        retry_needed_ = false;
        ++attempt_id_;
        return true;
    }

    // A queued force supersedes this result: discard it and start one new read.
    [[nodiscard]] bool complete_read(bool success) noexcept {
        if (!pending_) {
            return false;
        }
        pending_ = false;
        const bool followup = std::exchange(refresh_queued_, false);
        retry_needed_ = !success;
        has_snapshot_ = has_snapshot_ || (success && !followup);
        return followup;
    }

    // A caller-guarded timer may release eligibility without querying an inactive peer.
    void finish_retry_backoff() noexcept {
        if (retry_needed_ && !pending_) {
            requested_ = false;
        }
    }

    void mark_snapshot() noexcept {
        requested_ = true;
        has_snapshot_ = true;
        retry_needed_ = false;
    }

    [[nodiscard]] bool read_pending() const noexcept { return pending_; }
    [[nodiscard]] bool has_snapshot() const noexcept { return has_snapshot_; }
    [[nodiscard]] bool retry_needed() const noexcept { return retry_needed_; }
    [[nodiscard]] std::uint64_t attempt_id() const noexcept { return attempt_id_; }

private:
    bool requested_ = false;
    bool pending_ = false;
    bool refresh_queued_ = false;
    bool has_snapshot_ = false;
    bool retry_needed_ = false;
    std::uint64_t attempt_id_ = 0;
};
} // namespace telegram_like::client::sync
