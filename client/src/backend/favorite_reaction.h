#pragma once

#include "backend/backend_models.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace telegram_like::client::backend {

inline constexpr int max_favorite_reaction_revision = 2147483647;
inline constexpr std::array<std::string_view, 5> favorite_reaction_choices = {
    "+1", "heart", "fire", "laugh", "sad",
};

[[nodiscard]] constexpr bool valid_favorite_reaction(std::string_view emoji) {
    for (const auto choice : favorite_reaction_choices) {
        if (emoji == choice) {
            return true;
        }
    }
    return false;
}

struct FavoriteReactionSettings : AckResult {
    int revision = 0;
    std::optional<std::string> emoji;
};

struct FavoriteReactionSettingsUpdate {
    int revision = 0;
    std::string emoji;
};

} // namespace telegram_like::client::backend
