#include "stories/story_state.h"

#include <iostream>
#include <stdexcept>

namespace {
namespace backend = telegram_like::client::backend;
namespace stories = telegram_like::client::stories;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

backend::StoryItem item(const std::string& id, long long order, long long created, bool read = false) {
    backend::StoryItem result;
    result.id = id;
    result.owner_user_id = "u_alice";
    result.publication_order = order;
    result.created_at_ms = created;
    result.read = read;
    return result;
}

void verify() {
    auto oldest = item("random-z", 1, 900, true);
    auto middle = item("random-a", 2, 800);
    auto newest = item("random-b", 3, 100);
    auto foreign = item("other", 1, 0);
    foreign.owner_user_id = "u_bob";
    const auto ordered = stories::ordered_owner_stories(std::vector{newest, foreign, oldest, middle}, "u_alice");
    require(ordered.size() == 3 && ordered[0].id == oldest.id && ordered[1].id == middle.id &&
                ordered[2].id == newest.id,
            "Owner ordering used arbitrary UUID/wall-clock ordering or included another source");
    require(stories::first_story_to_open(ordered) == 1, "Source did not select the earliest unread item");
    auto all_read = ordered;
    for (auto& story : all_read) {
        story.read = true;
    }
    require(stories::first_story_to_open(all_read) == 0, "All-read source did not fall back to its oldest item");
    require(!stories::first_story_to_open({}), "Empty source invented a selection");
    require(!middle.viewed && stories::story_is_read(all_read[1]), "Read state required a fake actual view");
    oldest.read = false;
    oldest.viewed = true;
    require(stories::story_is_read(oldest), "Legacy actual-view metadata lost read compatibility");
    newest.publication_order = 0;
    const auto mixed = stories::ordered_owner_stories(std::vector{middle, newest, oldest}, "u_alice");
    require(mixed[0].id == newest.id && mixed[1].id == middle.id && mixed[2].id == oldest.id,
            "Incomplete legacy order metadata did not use one coherent chronological fallback");
}
}  // namespace

int main() {
    try {
        verify();
        std::cout << "Portable Story read/order/first-unread/oldest/legacy rules passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
