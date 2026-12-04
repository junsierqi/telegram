#pragma once
#include "chat/chat_store.h"
#include <QString>
#include <QByteArrayView>
#include <functional>

#include <optional>

class QIODevice;

namespace telegram_like::client::storage {
struct CacheLocations {
    QString path;
    QString legacy;
    QString error;
};
// The frontend supplies its own platform app-data root. An explicitly empty
// base disables caching; an unset base selects the shared default policy.
[[nodiscard]] CacheLocations cache_locations(const QString& scope, const QString& app_data_root,
                                             const QString& working_directory,
                                             const std::optional<QString>& explicit_base = {}, bool enabled = true);
[[nodiscard]] bool save_chat_cache(const chat::ChatStore&, const QString& path, QString* error = nullptr);
// Atomically stores an already encoded snapshot (including frontend-sealed bytes).
// The caller owns format, scope and protection validation.
[[nodiscard]] bool save_cache_snapshot(QByteArrayView bytes, const QString& path, QString* error = nullptr);
[[nodiscard]] bool load_chat_cache(chat::ChatStore&, const QString& path, QString* error = nullptr);
// Explicit clearing leaves a minimal empty scoped snapshot so retained legacy
// backups cannot silently restore cleared messages on the next startup.
[[nodiscard]] bool clear_chat_cache(const QString& scope, const QString& path, QString* error = nullptr);

enum class LegacyCacheState { NotNeeded, Imported, Failed };
struct LegacyCacheResult {
    LegacyCacheState state = LegacyCacheState::NotNeeded;
    QString error;
};
// Copies only a validated exact-scope default snapshot. It neither removes
// the legacy source nor replaces any existing canonical destination.
[[nodiscard]] LegacyCacheResult import_legacy_cache(const CacheLocations&, const QString& scope);
// The frontend validates the exact staged bytes with its own scope/key policy.
// Only raw source bytes are staged/published; existing destinations always win.
using LegacyCacheValidator = std::function<bool(QIODevice&, QString*)>;
[[nodiscard]] LegacyCacheResult import_legacy_cache(const CacheLocations&, const QString& scope,
                                                    const LegacyCacheValidator& validator);
} // namespace telegram_like::client::storage
