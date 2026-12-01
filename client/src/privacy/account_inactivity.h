#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace telegram_like::client::privacy {

inline constexpr std::array account_inactivity_days{30, 90, 180, 365, 548, 720};
inline constexpr std::uint64_t maximum_account_inactivity_revision = 9'007'199'254'740'991;

constexpr bool valid_account_inactivity_days(int days) noexcept {
    for (const auto value : account_inactivity_days) {
        if (value == days) {
            return true;
        }
    }
    return false;
}

constexpr int nearest_account_inactivity_days(int days) noexcept {
    auto result = account_inactivity_days.front();
    const auto distance = [days](int candidate) {
        const auto delta = std::int64_t(days) - candidate;
        return delta < 0 ? -delta : delta;
    };
    for (const auto candidate : account_inactivity_days) {
        if (distance(candidate) < distance(result)) {
            result = candidate;
        }
    }
    return result;
}

struct AccountInactivitySnapshot {
    std::string actor;
    std::string account_scope;
    std::uint64_t revision = 0;
    int days = 0;
    bool configured = false;
    bool expiration_enforced = false;
    bool operator==(const AccountInactivitySnapshot&) const = default;
};

inline bool valid_account_inactivity_snapshot(const AccountInactivitySnapshot& value) noexcept {
    return !value.actor.empty() && !value.account_scope.empty() && value.revision > 0 && value.days > 0;
}

struct AccountInactivityResult {
    bool ok = false;
    std::optional<AccountInactivitySnapshot> snapshot;
    std::string error_code;
    std::string error_message;
};

inline AccountInactivityResult account_inactivity_unavailable() {
    return {false, {}, "account_inactivity_unavailable", "Account inactivity settings are unavailable for this account."};
}

} // namespace telegram_like::client::privacy
