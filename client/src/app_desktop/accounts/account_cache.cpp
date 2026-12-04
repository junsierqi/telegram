#include "app_desktop/accounts/account_cache.h"

#include "app_desktop/desktop_local_passcode.h"
#include "storage/chat_cache.h"

#include <QDir>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryFile>
#include <sstream>

namespace telegram_like::client::app_desktop {
namespace {

bool occupied(const QString& path) {
    const QFileInfo file(path);
    return file.exists() || file.isSymLink();
}

bool empty_marker(const chat::ChatStore& store) {
    chat::ChatStore empty;
    empty.set_account_scope(store.account_scope());
    std::ostringstream actual;
    std::ostringstream expected;
    return store.save_to_stream(actual) && empty.save_to_stream(expected) && actual.str() == expected.str();
}

std::optional<chat::ChatStore> decode(const QByteArray& bytes, const AccountCacheRequest& request,
                                      const SavedAccount& identity, QString& error) {
    auto plaintext =
        bytes.trimmed().startsWith('{') ? std::optional<QByteArray>(bytes) : open_local_cache(bytes, request.key);
    if (!plaintext) {
        error = "account_cache_protection_failed";
        return std::nullopt;
    }
    std::istringstream input(plaintext->toStdString());
    clear_local_passcode_key(*plaintext);
    chat::ChatStore candidate;
    std::string reason;
    if (!candidate.load_from_stream(input, &reason)) {
        error = QString::fromStdString(reason);
        return std::nullopt;
    }
    if (!valid_account_cache_scope(identity, QString::fromStdString(candidate.account_scope()))) {
        error = "account_cache_scope_mismatch";
        return std::nullopt;
    }
    if (candidate.current_user_id() != request.user_id &&
        (!candidate.current_user_id().empty() || !empty_marker(candidate))) {
        error = "account_cache_actor_mismatch";
        return std::nullopt;
    }
    return candidate;
}

std::optional<QByteArray> read_bytes(const QString& path, QString& error) {
    const QFileInfo before(path);
    if (!before.isFile() || before.isSymLink()) {
        error = "account_cache_not_regular";
        return std::nullopt;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        error = "account_cache_unreadable";
        return std::nullopt;
    }
    const auto bytes = file.readAll();
    const QFileInfo after(path);
    if (file.error() != QFileDevice::NoError || bytes.size() != before.size() || !after.isFile() || after.isSymLink() ||
        after.size() != before.size() || after.lastModified() != before.lastModified()) {
        error = "account_cache_read_failed";
        return std::nullopt;
    }
    return bytes;
}

enum class PublishResult { Published, Existing, Failed };

PublishResult publish(const QString& path, const QByteArray& bytes, QString& error) {
    if (occupied(path)) {
        return PublishResult::Existing;
    }
    const auto parent = QFileInfo(path).absolutePath();
    if (!QDir().mkpath(parent)) {
        error = "account_cache_directory_failed";
        return PublishResult::Failed;
    }
    QTemporaryFile stage(QDir(parent).filePath(".account-cache-XXXXXX"));
    if (!stage.open()) {
        error = "account_cache_stage_failed";
        return PublishResult::Failed;
    }
    (void)stage.fileName();
    if (stage.write(bytes) != bytes.size() || !stage.flush()) {
        error = "account_cache_stage_failed";
        return PublishResult::Failed;
    }
    stage.close();
    if (!stage.rename(path)) {
        if (occupied(path)) {
            return PublishResult::Existing;
        }
        error = "account_cache_publish_failed";
        return PublishResult::Failed;
    }
    stage.setAutoRemove(false);
    return PublishResult::Published;
}

void read_canonical(AccountCacheReadResult& result, const AccountCacheRequest& request, const SavedAccount& identity) {
    const auto bytes = read_bytes(result.path, result.error);
    if (bytes) {
        result.store = decode(*bytes, request, identity, result.error);
    }
    result.write_blocked = !result.store.has_value();
    if (result.store) {
        result.scope = QString::fromStdString(result.store->account_scope());
        result.error.clear();
    }
}

} // namespace

AccountCacheReadResult read_account_cache(const AccountCacheRequest& request) {
    AccountCacheReadResult result;
    SavedAccount identity{request.connection, request.user_id, {}, {}, {}, {}, {}};
    if (request.connection.provider != "project" || request.connection.host.empty() || request.connection.port == 0 ||
        request.user_id.empty()) {
        result.error = "account_cache_identity_invalid";
        result.write_blocked = true;
        return result;
    }
    const auto owner = account_cache_namespace(identity);
    result.scope = valid_account_cache_scope(identity, request.preferred_scope) ? request.preferred_scope : owner;
    const auto locations = storage::cache_locations(owner, request.app_data_root, request.working_directory,
                                                    request.explicit_base, request.enabled);
    result.path = locations.path;
    result.error = locations.error;
    if (result.path.isEmpty()) {
        result.write_blocked = !result.error.isEmpty();
        return result;
    }
    if (request.require_protection && request.key.size() != 32) {
        result.error = "account_cache_key_unavailable";
        result.write_blocked = true;
        return result;
    }
    if (occupied(result.path)) {
        read_canonical(result, request, identity);
        return result;
    }
    QStringList seen;
    for (const auto& scope : request.legacy_scopes) {
        if (!valid_account_cache_scope(identity, scope) || seen.contains(scope)) {
            continue;
        }
        seen.push_back(scope);
        const auto legacy = storage::cache_locations(scope, request.app_data_root, request.working_directory,
                                                     request.explicit_base, request.enabled);
        QString source;
        // The previous platform/explicit destination wins over its retained CWD
        // backup, including empty markers or invalid data; do not resurrect it.
        if (!legacy.path.isEmpty() && legacy.path != result.path && occupied(legacy.path)) {
            source = legacy.path;
        } else if (!legacy.legacy.isEmpty() && legacy.legacy != result.path && occupied(legacy.legacy)) {
            source = legacy.legacy;
        }
        if (source.isEmpty()) {
            continue;
        }
        if (request.connection.tls && scope != owner) {
            result.error = "account_cache_legacy_tls_policy_unknown";
            continue;
        }
        QString reason;
        const auto bytes = read_bytes(source, reason);
        auto candidate = bytes ? decode(*bytes, request, identity, reason) : std::nullopt;
        if (!candidate || QString::fromStdString(candidate->account_scope()) != scope) {
            result.error = reason.isEmpty() ? "account_cache_legacy_scope_mismatch" : reason;
            continue;
        }
        QByteArray sealed = *bytes;
        if (bytes->trimmed().startsWith('{') && !request.key.isEmpty()) {
            sealed = protect_local_cache(*bytes, request.key);
            if (sealed.isEmpty()) {
                result.error = "account_cache_protection_failed";
                continue;
            }
        }
        const auto published = publish(result.path, sealed, reason);
        if (published == PublishResult::Existing) {
            read_canonical(result, request, identity);
            return result;
        }
        result.scope = scope;
        result.store = std::move(candidate);
        result.migrated = published == PublishResult::Published;
        result.error = published == PublishResult::Failed ? reason : QString();
        return result;
    }
    return result;
}

} // namespace telegram_like::client::app_desktop
