#pragma once

#include "app_desktop/accounts/account_registry.h"
#include "chat/chat_store.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QStringList>
#include <optional>
#include <vector>

namespace telegram_like::client::app_desktop {

// Call only with the UID and connection accepted by the service. Namespace hints
// and cached data never establish authentication or permissions.
struct AccountCacheRequest {
    AccountConnection connection;
    std::string user_id;
    QString app_data_root;
    QString working_directory;
    std::optional<QString> explicit_base;
    QString preferred_scope;
    QStringList legacy_scopes;
    QByteArrayView key;
    bool enabled = true;
    bool require_protection = true;
};

struct AccountCacheReadResult {
    QString path;
    QString scope;
    QString error;
    std::optional<chat::ChatStore> store;
    bool write_blocked = false;
    bool migrated = false;
};

// Existing canonical data always wins, including empty clear markers and failed
// reads. Legacy sources remain untouched and cannot authorize another actor.
[[nodiscard]] AccountCacheReadResult read_account_cache(const AccountCacheRequest& request);

enum class CachePublishResult { Published, Existing, Failed };

// Immutable device-local bytes. The accepted scope/actor and body key are part
// of the protected payload; these values never establish service permissions.
[[nodiscard]] CachePublishResult save_prepared_attachment_body(
    const QString& cache_path, const std::string& scope, const chat::PendingAttachmentSend& intent,
    QByteArrayView content, QByteArrayView key, QString* error = nullptr);
[[nodiscard]] std::optional<QByteArray> read_prepared_attachment_body(
    const QString& cache_path, const std::string& scope, const chat::PendingAttachmentSend& intent,
    QByteArrayView key, QString* error = nullptr);
// Call after the corresponding snapshot is durably saved. Unknown files and
// symbolic links remain untouched; only unreferenced owned body names retire.
[[nodiscard]] bool prune_prepared_attachment_bodies(
    const QString& cache_path, const chat::ChatStore& saved_store, QString* error = nullptr);
// Admission rollback only: the caller tracks this exact body as newly published.
[[nodiscard]] bool discard_prepared_attachment_body(
    const QString& cache_path, const std::string& scope, const chat::PendingAttachmentSend& intent,
    QString* error = nullptr);

// One protected container binds every ordered part to the complete original
// album intent. Rollback applies only to a caller-known newly Published file.
[[nodiscard]] CachePublishResult save_prepared_photo_album_bodies(
    const QString& cache_path, const std::string& scope, const chat::PendingPhotoAlbumSend& intent,
    const std::vector<QByteArray>& contents, QByteArrayView key, QString* error = nullptr);
[[nodiscard]] std::optional<std::vector<QByteArray>> read_prepared_photo_album_bodies(
    const QString& cache_path, const std::string& scope, const chat::PendingPhotoAlbumSend& intent,
    QByteArrayView key, QString* error = nullptr);
[[nodiscard]] bool discard_prepared_photo_album_bodies(
    const QString& cache_path, const std::string& scope, const chat::PendingPhotoAlbumSend& intent,
    QString* error = nullptr);

} // namespace telegram_like::client::app_desktop
