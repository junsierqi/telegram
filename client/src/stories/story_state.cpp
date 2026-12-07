#include "stories/story_state.h"

#include <algorithm>
#include <tuple>

namespace telegram_like::client::stories {
bool story_is_read(const backend::StoryItem& story) noexcept {
    return story.read || story.viewed;
}

std::vector<backend::StoryItem> ordered_owner_stories(
    std::span<const backend::StoryItem> stories, std::string_view owner) {
    std::vector<backend::StoryItem> result;
    for (const auto& story : stories) {
        if (std::string_view(story.owner_user_id) == owner) {
            result.push_back(story);
        }
    }
    const bool has_order = std::all_of(result.begin(), result.end(), [](const auto& story) {
        return story.publication_order > 0;
    });
    std::sort(result.begin(), result.end(), [has_order](const auto& left, const auto& right) {
        if (has_order) {
            return std::tie(left.publication_order, left.created_at_ms, left.id) <
                   std::tie(right.publication_order, right.created_at_ms, right.id);
        }
        return std::tie(left.created_at_ms, left.id) < std::tie(right.created_at_ms, right.id);
    });
    return result;
}

std::optional<std::size_t> first_story_to_open(
    std::span<const backend::StoryItem> ordered_stories) noexcept {
    if (ordered_stories.empty()) {
        return std::nullopt;
    }
    for (std::size_t index = 0; index < ordered_stories.size(); ++index) {
        if (!story_is_read(ordered_stories[index])) {
            return index;
        }
    }
    return 0;
}
}  // namespace telegram_like::client::stories
