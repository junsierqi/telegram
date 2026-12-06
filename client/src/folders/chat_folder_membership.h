#pragma once

#include "backend/backend_models.h"

#include <optional>
#include <string>

namespace telegram_like::client::folders {

struct FolderConversationState {
    std::string conversation_id;
    std::string category;
    bool archived = false;
    bool unread = false;
    bool muted = false;
};

// all_categories preserves the explicit local legacy flag without guessing a
// missing contact/category. Production folder descriptors use their categories.
[[nodiscard]] bool folder_contains_conversation(const backend::ChatFolder& folder,
    const FolderConversationState& state, bool all_categories = false);
[[nodiscard]] bool can_remove_from_folder(const backend::ChatFolder& folder,
    const FolderConversationState& state, bool all_categories = false);

// Returns an intent copy. Python still validates limits, permissions and the
// expected revision before accepting or durably storing any change.
[[nodiscard]] std::optional<backend::ChatFolder> change_folder_membership(
    const backend::ChatFolder& folder, const FolderConversationState& state,
    bool include, bool all_categories = false);

} // namespace telegram_like::client::folders
