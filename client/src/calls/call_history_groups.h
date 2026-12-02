#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace telegram_like::client::calls {

enum class CallHistoryDirection { Incoming, Outgoing, Missed };

// The frontend supplies the local calendar day. Preserve the service's newest-
// first ordering and opaque identifiers; time zones and permissions stay outside.
struct CallHistoryEntryKey {
    std::string call_id;
    std::string peer_user_id;
    std::int64_t local_day = 0;
    CallHistoryDirection direction = CallHistoryDirection::Incoming;

    bool operator==(const CallHistoryEntryKey&) const = default;
};

struct CallHistoryGroup {
    std::string peer_user_id;
    std::int64_t local_day = 0;
    CallHistoryDirection direction = CallHistoryDirection::Incoming;
    std::vector<std::string> call_ids;
};

inline std::optional<std::vector<CallHistoryGroup>> group_call_history(
    std::span<const CallHistoryEntryKey> entries) {
    std::vector<CallHistoryGroup> groups;
    std::unordered_map<std::string, const CallHistoryEntryKey*> seen;
    for (const auto& entry : entries) {
        if (entry.call_id.empty() || entry.peer_user_id.empty()) {
            return std::nullopt;
        }
        const auto [previous, inserted] = seen.emplace(entry.call_id, &entry);
        if (!inserted) {
            if (*previous->second != entry) {
                return std::nullopt;
            }
            continue;
        }
        if (groups.empty() || groups.back().peer_user_id != entry.peer_user_id
            || groups.back().local_day != entry.local_day || groups.back().direction != entry.direction) {
            groups.push_back({entry.peer_user_id, entry.local_day, entry.direction, {}});
        }
        groups.back().call_ids.push_back(entry.call_id);
    }
    return groups;
}

} // namespace telegram_like::client::calls
