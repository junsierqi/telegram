#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace telegram_like::client::backend {

enum class StarsHistoryFilter { All, Incoming, Outgoing };

struct StarsHistoryRequest {
    StarsHistoryFilter filter {StarsHistoryFilter::All};
    std::string cursor;
    int limit {50};
};

struct StarsHistoryEntry {
    std::string id;
    std::string peer_id;
    std::string transaction_id;
    std::string title;
    std::string description;
    std::string peer_name;
    std::int64_t whole {0};
    int nano {0};
    bool incoming {true};
    bool can_copy_id {true};
    std::string status;
    std::string kind;
    std::string origin;
    std::int64_t created_at_ms {0};
    std::optional<std::int64_t> success_at_ms;
    std::string success_url;
    bool operator==(const StarsHistoryEntry&) const = default;
};

struct StarsHistoryResult {
    bool ok {false};
    std::string user_id;
    std::string account_scope;
    std::uint64_t revision {0};
    StarsHistoryFilter filter {StarsHistoryFilter::All};
    std::vector<StarsHistoryEntry> entries;
    std::string next_cursor;
    bool all_loaded {false};
    bool has_incoming {false};
    bool has_outgoing {false};
    std::string error_code;
    std::string error_message;
};

struct StarsReceiptResult {
    bool ok {false};
    std::string user_id;
    std::string account_scope;
    std::uint64_t revision {0};
    std::string id;
    std::optional<StarsHistoryEntry> entry;
    std::string error_code;
    std::string error_message;
};

} // namespace telegram_like::client::backend
