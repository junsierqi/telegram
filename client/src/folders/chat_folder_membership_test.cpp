#include "folders/chat_folder_membership.h"

#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
namespace backend = telegram_like::client::backend;
namespace folders = telegram_like::client::folders;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

void verify_contract() {
    const folders::FolderConversationState peer{"opaque:group/42", "groups", false, true, false};
    backend::ChatFolder explicit_only;
    explicit_only.id = "folder-1";
    explicit_only.name = "My folder";
    explicit_only.included = {peer.conversation_id};
    require(folders::folder_contains_conversation(explicit_only, peer), "Explicit member was not included");
    require(!folders::can_remove_from_folder(explicit_only, peer)
        && !folders::change_folder_membership(explicit_only, peer, false), "Sole explicit chat could empty a folder");
    const auto noop = folders::change_folder_membership(explicit_only, peer, true);
    require(noop && noop->included == explicit_only.included, "No-op membership intent changed the folder");
    explicit_only.included.push_back("another-opaque-peer");
    const auto removed = folders::change_folder_membership(explicit_only, peer, false);
    require(removed && removed->included == std::vector<std::string>{"another-opaque-peer"}
        && !folders::folder_contains_conversation(*removed, peer), "Explicit removal lost another member or kept the target");
    auto duplicate = explicit_only;
    duplicate.included = {peer.conversation_id, peer.conversation_id};
    require(!folders::can_remove_from_folder(duplicate, peer), "Duplicate legacy IDs counted as another distinct chat");

    backend::ChatFolder rules;
    rules.id = "folder-2";
    rules.name = "Groups";
    rules.categories = {"groups"};
    rules.exclude_read = true;
    rules.exclude_muted = true;
    require(folders::folder_contains_conversation(rules, peer), "Matching unread group did not match its rules");
    const auto excluded = folders::change_folder_membership(rules, peer, false);
    require(excluded && excluded->included.empty()
        && excluded->excluded == std::vector<std::string>{peer.conversation_id}
        && !folders::folder_contains_conversation(*excluded, peer), "Category removal did not create an explicit exclusion");
    const auto restored = folders::change_folder_membership(*excluded, peer, true);
    require(restored && restored->included.empty() && restored->excluded.empty(),
        "Re-adding a category match invented an unnecessary explicit member");
    for (int flag = 0; flag != 3; ++flag) {
        auto hidden = peer;
        if (flag == 0) {
            hidden.archived = true;
        }
        if (flag == 1) {
            hidden.unread = false;
        }
        if (flag == 2) {
            hidden.muted = true;
        }
        require(!folders::folder_contains_conversation(rules, hidden), "A read/archive/mute exclusion was ignored");
        const auto included = folders::change_folder_membership(rules, hidden, true);
        require(included && included->included == std::vector<std::string>{peer.conversation_id}
            && folders::folder_contains_conversation(*included, hidden), "Explicit member did not override a rule exclusion");
        require(included->id == rules.id && included->name == rules.name
            && included->categories == rules.categories && included->exclude_read && included->exclude_muted,
            "Membership intent modified unrelated folder fields");
    }
    auto overlap = rules;
    overlap.included = {peer.conversation_id};
    overlap.excluded = {peer.conversation_id};
    require(!folders::folder_contains_conversation(overlap, peer), "Never exclusion lost precedence over explicit inclusion");
    const auto unexcluded = folders::change_folder_membership(overlap, peer, true);
    require(unexcluded && unexcluded->included == overlap.included && unexcluded->excluded.empty(),
        "Adding an excluded explicit member duplicated or lost its entry");
    auto unknown = peer;
    unknown.category.clear();
    require(!folders::folder_contains_conversation(rules, unknown), "Missing metadata was inferred as a category");
    require(folders::folder_contains_conversation(rules, unknown, true), "Explicit local legacy all flag lost its behavior");
    unknown.unread = false;
    require(!folders::folder_contains_conversation(rules, unknown, true), "Legacy all bypassed unread exclusion");
    unknown.conversation_id.clear();
    require(!folders::folder_contains_conversation(rules, unknown, true)
        && !folders::change_folder_membership(rules, unknown, true), "An empty peer identifier became a membership intent");
    require(rules.included.empty() && rules.excluded.empty(), "An intent mutated its original folder snapshot");
}
} // namespace

int main() {
    try {
        verify_contract();
        std::cout << "[ok] Qt-free folder rules, explicit/exclusion priority, category/read/archive/mute, "
            "sole member, legacy/unknown metadata and immutable intents\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
