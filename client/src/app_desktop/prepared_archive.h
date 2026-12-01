#pragma once

#include "files/prepared_file_content.h"
#include <QMap>
#include <QStringList>
#include <functional>
#include <vector>

namespace telegram_like::client::app_desktop {

struct PreparedArchiveEntry {
    QString name;
    ::telegram_like::client::files::PreparedFileContent content;
    qint64 modified_ms=0;
    bool directory=false;
};

enum class PreparedArchiveError { None, InvalidEntry, Read, Write, TooLarge, Cancelled, Compression };
struct PreparedArchiveResult {
    std::optional<::telegram_like::client::files::PreparedFileContent> content;
    PreparedArchiveError error=PreparedArchiveError::None;
};

enum class PreparedArchiveMode { FlatFiles, Folder };
struct PreparedFolderFile {
    QString path,name;
    ::telegram_like::client::files::PreparedFileContent content;
    qint64 modified_ms=0;
    bool unpackable=false;
};
struct PreparedFolderResult {
    QString name;
    PreparedArchiveResult archive;
    std::vector<PreparedFolderFile> files;
};

// Source naming/store-extension rules from pinned storage_folder_archive.cpp.
// Input streams own immutable snapshots. No original source path is reopened.
[[nodiscard]] QString prepared_archive_deduplicated_name(QMap<QString,int>& counts,const QString& name);
[[nodiscard]] PreparedArchiveResult prepare_archive_content(
    const std::vector<PreparedArchiveEntry>& entries,qint64 limit,
    const std::function<bool(qint64,qint64)>& progress={},
    PreparedArchiveMode mode=PreparedArchiveMode::FlatFiles);
// Worker-only preparation: snapshots own all bytes before the archive becomes
// sendable. Nested symlinks are skipped, matching native WalkFolder.
[[nodiscard]] PreparedFolderResult prepare_folder_archive(
    const QString& path,qint64 limit,
    const std::function<bool(qint64,qint64)>& progress={});
// Native explicit-media folder route: ordinary root files plus one sublevel.
[[nodiscard]] QStringList prepared_folder_media_paths(const QString& path);

} // namespace telegram_like::client::app_desktop
