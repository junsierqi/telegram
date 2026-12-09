#include "app_desktop/settings/native_settings_search_index.h"

#include "text/search_words.h"
#include <algorithm>
#include <array>
#include <set>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {

// Fixed744 core/deep_links/deep_links_settings.cpp. Do not guess paths for
// controls that do not yet have a corresponding desktop destination.
constexpr std::array<std::pair<const char*, const char*>, 17> section_links = {{
    {"main", ""},
    {"search", "search"},
    {"account", "my-profile"},
    {"notifications", "notifications"},
    {"privacy", "privacy"},
    {"devices", "devices"},
    {"folders", "folders"},
    {"chat", "appearance"},
    {"power", "power-saving"},
    {"language", "language"},
    {"premium", "premium"},
    {"stars", "stars"},
    {"business", "business"},
    {"advanced", "advanced"},
    {"storage", "data/storage"},
    {"connection/proxy", "data/proxy"},
    {"chat/shortcuts", "appearance/shortcuts"},
}};

QString section_link(const char* path) {
    const auto suffix = QString::fromLatin1(path);
    return suffix.isEmpty() ? QStringLiteral("tg://settings") : QStringLiteral("tg://settings/") + suffix;
}

} // namespace

QString settings_search_link(const QString& entry_id) {
    for (const auto& [id, path] : section_links) {
        if (entry_id == QLatin1String(id)) {
            return section_link(path);
        }
    }
    return {};
}

QString settings_search_link_entry(const QString& link) {
    // Accept only the literal canonical links we emit. This also excludes
    // credentials, ports, extra query/fragment data and encoded path aliases.
    if (link.size() > 128 || !link.startsWith(QLatin1String("tg://settings"))) {
        return {};
    }
    for (const auto& [id, path] : section_links) {
        if (link == section_link(path)) {
            return QString::fromLatin1(id);
        }
    }
    return {};
}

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
