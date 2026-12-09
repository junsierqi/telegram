#pragma once

#include <QString>
#include <QStringList>
#include <cstddef>
#include <map>
#include <vector>

namespace telegram_like::client::app_desktop {

struct NativeSettingsSearchEntry {
    QString title;
    QString keywords;
    int section_depth = 1;
};

struct NativeSettingsSearchResults {
    bool empty_query = false;
    std::vector<std::size_t> entry_indices;
};

// Canonical, nonmutating section destinations supported by the desktop router.
QString settings_search_link(const QString& entry_id);
QString settings_search_link_entry(const QString& link);

class NativeSettingsSearchIndex {
public:
    explicit NativeSettingsSearchIndex(const std::vector<NativeSettingsSearchEntry>& entries);
    NativeSettingsSearchResults search(const QString& query) const;

private:
    struct IndexedEntry {
        QString title;
        QStringList terms;
        int depth;
    };
    std::vector<IndexedEntry> entries_;
    std::map<QChar, std::vector<std::size_t>> first_letter_index_;
};

} // namespace telegram_like::client::app_desktop
