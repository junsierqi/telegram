#include "folders/chat_folder_membership.h"

#include <algorithm>
#include <vector>

namespace telegram_like::client::folders {
namespace {

bool contains_id(const std::vector<std::string>& values, const std::string& value) {
    return std::find(values.begin(), values.end(), value) != values.end();
}

} // namespace

bool folder_contains_conversation(const backend::ChatFolder& folder,
        const FolderConversationState& state, bool all_categories) {
    if (state.conversation_id.empty() || contains_id(folder.excluded, state.conversation_id)) {
        return false;
    }
    if (contains_id(folder.included, state.conversation_id)) {
        return true;
    }
    if (!all_categories && (state.category.empty() || !contains_id(folder.categories, state.category))) {
        return false;
    }
    return (!folder.exclude_archived || !state.archived)
        && (!folder.exclude_read || state.unread)
        && (!folder.exclude_muted || !state.muted);
}

bool can_remove_from_folder(const backend::ChatFolder& folder,
        const FolderConversationState& state, bool all_categories) {
    const bool another_explicit = std::any_of(folder.included.begin(), folder.included.end(),
        [&](const auto& id) { return id != state.conversation_id; });
    return folder_contains_conversation(folder, state, all_categories)
        && (all_categories || !folder.categories.empty() || another_explicit);
}

std::optional<backend::ChatFolder> change_folder_membership(const backend::ChatFolder& folder,
        const FolderConversationState& state, bool include, bool all_categories) {
    if (state.conversation_id.empty()) {
        return std::nullopt;
    }
    if (folder_contains_conversation(folder, state, all_categories) == include) {
        return folder;
    }
    if (!include && !can_remove_from_folder(folder, state, all_categories)) {
        return std::nullopt;
    }
    auto changed = folder;
    if (include) {
        std::erase(changed.excluded, state.conversation_id);
    } else {
        std::erase(changed.included, state.conversation_id);
    }
    if (folder_contains_conversation(changed, state, all_categories) != include) {
        auto& values = include ? changed.included : changed.excluded;
        if (!contains_id(values, state.conversation_id)) {
            values.push_back(state.conversation_id);
        }
    }
    return changed;
}

} // namespace telegram_like::client::folders
