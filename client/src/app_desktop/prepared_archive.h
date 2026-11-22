#pragma once

#include "prepared_files.h"
#include <QMap>
#include <functional>
#include <vector>

namespace telegram_like::client::app_desktop {

struct PreparedArchiveEntry {
    QString name;
    PreparedFileContent content;
    qint64 modified_ms=0;
};

enum class PreparedArchiveError { None, InvalidEntry, Read, Write, TooLarge, Cancelled, Compression };
struct PreparedArchiveResult {
    std::optional<PreparedFileContent> content;
    PreparedArchiveError error=PreparedArchiveError::None;
};

// Source naming/store-extension rules from pinned storage_folder_archive.cpp.
// Input streams own immutable snapshots. No original source path is reopened.
[[nodiscard]] QString prepared_archive_deduplicated_name(QMap<QString,int>& counts,const QString& name);
[[nodiscard]] PreparedArchiveResult prepare_archive_content(
    const std::vector<PreparedArchiveEntry>& entries,qint64 limit,
    const std::function<bool(qint64,qint64)>& progress={});

} // namespace telegram_like::client::app_desktop
