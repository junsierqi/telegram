#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <stdexcept>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace telegram_like::client::app_desktop {

// Deny replacement only for one existing cache inside a fresh owned test root.
class OwnedCacheWriteBlocker final {
public:
    OwnedCacheWriteBlocker(const QDir& folder, const QString& path) {
        const QFileInfo target(path);
        require(target.isFile() && !target.isSymLink(), "Owned cache fault requires a regular file");
        const auto root = folder.canonicalPath();
        require(!root.isEmpty(), "Owned cache fault root is unavailable");
        cache_path_ = target.canonicalFilePath();
        const auto relative = QDir(root).relativeFilePath(cache_path_);
        require(!relative.isEmpty() && !QDir::isAbsolutePath(relative)
                    && relative != ".." && !relative.startsWith("../"),
            "Owned cache fault escaped its test root");
        backup_path_ = cache_path_ + ".owned-cache-write-blocker-backup";
        const QFileInfo backup(backup_path_);
        require(!backup.exists() && !backup.isSymLink(), "Owned cache fault backup already exists");
#ifdef Q_OS_WIN
        handle_ = CreateFileW(reinterpret_cast<LPCWSTR>(cache_path_.utf16()), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        require(handle_ != INVALID_HANDLE_VALUE, "Owned cache replacement blocker unavailable");
#else
        require(QFile::rename(cache_path_, backup_path_), "Owned cache fault backup failed");
        if (!QDir().mkdir(cache_path_)) {
            const bool restored = QFile::rename(backup_path_, cache_path_);
            throw std::runtime_error(restored ? "Owned cache obstruction failed"
                : "Owned cache obstruction failed; original backup retained");
        }
#endif
    }

    ~OwnedCacheWriteBlocker() {
#ifdef Q_OS_WIN
        if (handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
        }
#else
        const QFileInfo current(cache_path_);
        const QFileInfo backup(backup_path_);
        if (current.isSymLink() || !backup.isFile() || backup.isSymLink()) {
            return;
        }
        if (current.exists() && (!current.isDir() || !QDir().rmdir(cache_path_))) {
            return; // Preserve unexpected data and the original backup for failure evidence.
        }
        (void)QFile::rename(backup_path_, cache_path_);
        // Every caller checks the original bytes after scope; failed restoration stays a failure.
#endif
    }

    OwnedCacheWriteBlocker(const OwnedCacheWriteBlocker&) = delete;
    OwnedCacheWriteBlocker& operator=(const OwnedCacheWriteBlocker&) = delete;

private:
    static void require(bool condition, const char* message) {
        if (!condition) {
            throw std::runtime_error(message);
        }
    }

    QString cache_path_;
    QString backup_path_;
#ifdef Q_OS_WIN
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#endif
};

} // namespace telegram_like::client::app_desktop
