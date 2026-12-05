#include "app_desktop/settings/native_settings_search_index.h"

#include "text/search_words.h"
#include <algorithm>
#include <set>
#include <utility>

namespace telegram_like::client::app_desktop {

NativeSettingsSearchIndex::NativeSettingsSearchIndex(const std::vector<NativeSettingsSearchEntry>& entries) {
    entries_.reserve(entries.size());
    for (const auto& entry : entries) {
        const auto index = entries_.size();
        auto terms = text::search_words(entry.title + " " + entry.keywords);
        std::set<QChar> initials;
        for (const auto& term : terms) {
            if (!term.isEmpty()) {
                initials.insert(term.front());
            }
        }
        for (const auto initial : initials) {
            first_letter_index_[initial].push_back(index);
        }
        entries_.push_back({entry.title, std::move(terms), entry.section_depth});
    }
}

NativeSettingsSearchResults NativeSettingsSearchIndex::search(const QString& query) const {
    const auto words = text::search_words(query);
    NativeSettingsSearchResults result;
    result.empty_query = words.isEmpty();
    if (result.empty_query) {
        return result;
    }
    const std::vector<std::size_t>* candidates = nullptr;
    for (const auto& word : words) {
        const auto found = first_letter_index_.find(word.front());
        if (found == first_letter_index_.end()) {
            return result;
        }
        if (!candidates || found->second.size() < candidates->size()) {
            candidates = &found->second;
        }
    }
    struct Match {
        std::size_t index;
        qsizetype count;
    };
    std::vector<Match> matches;
    for (const auto index : *candidates) {
        qsizetype count = 0;
        for (const auto& word : words) {
            if (std::any_of(entries_[index].terms.begin(), entries_[index].terms.end(),
                            [&](const QString& term) { return term.startsWith(word); })) {
                ++count;
            }
        }
        if (count > 0) {
            matches.push_back({index, count});
        }
    }
    std::stable_sort(matches.begin(), matches.end(), [&](const Match& a, const Match& b) {
        if (a.count != b.count) {
            return a.count > b.count;
        }
        const auto& left = entries_[a.index];
        const auto& right = entries_[b.index];
        if (left.depth != right.depth) {
            return left.depth < right.depth;
        }
        return left.title < right.title;
    });
    for (const auto& match : matches) {
        result.entry_indices.push_back(match.index);
    }
    return result;
}

} // namespace telegram_like::client::app_desktop
