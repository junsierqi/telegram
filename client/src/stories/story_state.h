#pragma once

#include "backend/backend_models.h"

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace telegram_like::client::stories {
[[nodiscard]] bool story_is_read(const backend::StoryItem& story) noexcept;
[[nodiscard]] std::vector<backend::StoryItem> ordered_owner_stories(
    std::span<const backend::StoryItem> stories, std::string_view owner);
[[nodiscard]] std::optional<std::size_t> first_story_to_open(
    std::span<const backend::StoryItem> ordered_stories) noexcept;
}  // namespace telegram_like::client::stories
