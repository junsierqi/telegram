#include "backend/chat_backend.h"
#include "privacy/account_inactivity.h"

#include <climits>
#include <iostream>
#include <stdexcept>

namespace {
namespace privacy = telegram_like::client::privacy;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}
}

int main() {
    try {
        require(privacy::account_inactivity_days == std::array{30, 90, 180, 365, 548, 720},
                "Account inactivity periods changed");
        for (const auto days : privacy::account_inactivity_days) {
            require(privacy::valid_account_inactivity_days(days) &&
                        privacy::nearest_account_inactivity_days(days) == days,
                    "A selectable period does not round-trip");
        }
        for (const auto days : {INT_MIN, -1, 0, 7, 31, 360, 366, 540, 730, 86400, INT_MAX}) {
            require(!privacy::valid_account_inactivity_days(days), "Unsupported period became writable");
        }
        require(privacy::nearest_account_inactivity_days(INT_MIN) == 30 &&
                    privacy::nearest_account_inactivity_days(INT_MAX) == 720,
                "Nearest period overflows on extreme input");
        require(privacy::nearest_account_inactivity_days(60) == 30 &&
                    privacy::nearest_account_inactivity_days(61) == 90 &&
                    privacy::nearest_account_inactivity_days(500) == 548,
                "Nearest period failed for a legacy value or tie");

        require(privacy::valid_account_inactivity_snapshot({"actor", "scope", 1, 500}),
                "A positive legacy period must remain readable");
        require(!privacy::valid_account_inactivity_snapshot({"", "scope", 1, 365}) &&
                    !privacy::valid_account_inactivity_snapshot({"actor", "", 1, 365}) &&
                    !privacy::valid_account_inactivity_snapshot({"actor", "scope", 0, 365}) &&
                    !privacy::valid_account_inactivity_snapshot({"actor", "scope", 1, 0}),
                "An incomplete snapshot became a current policy");

        auto provider = telegram_like::client::backend::make_backend();
        require(provider && !provider->capabilities().account_inactivity,
                "Backend advertised a policy without implementing it");
        const auto get = provider->account_inactivity_get();
        const auto set = provider->account_inactivity_update({"actor", "scope", 1, 365}, 30);
        require(!get.ok && !get.snapshot && get.error_code == "account_inactivity_unavailable" &&
                    !set.ok && !set.snapshot && set.error_code == "account_inactivity_unavailable",
                "The unsupported backend accepted an inactivity policy operation");
        std::cout << "Account inactivity periods, legacy reads, identity and unsupported provider passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
