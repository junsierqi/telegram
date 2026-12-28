#include "app_desktop/accounts/account_cache.h"

#include "app_desktop/desktop_local_passcode.h"
#include "storage/chat_cache.h"

#include <QDir>
#include <QDateTime>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryFile>
#include <sstream>
#include <string_view>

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

std::optional<QByteArray> read_bytes(const QString& path, QString& error, qsizetype maximum = -1) {
    const QFileInfo before(path);
    if (!before.isFile() || before.isSymLink()) {
        error = "account_cache_not_regular";
        return std::nullopt;
    }
    if (maximum >= 0 && before.size() > maximum) {
        error = "account_cache_too_large";
        return std::nullopt;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        error = "account_cache_unreadable";
        return std::nullopt;
    }
    const auto bytes = maximum >= 0 ? file.read(maximum + 1) : file.readAll();
    if (maximum >= 0 && bytes.size() > maximum) {
        error = "account_cache_too_large";
        return std::nullopt;
    }
    const QFileInfo after(path);
    if (file.error() != QFileDevice::NoError || bytes.size() != before.size() || !after.isFile() || after.isSymLink() ||
        after.size() != before.size() || after.lastModified() != before.lastModified()) {
        error = "account_cache_read_failed";
        return std::nullopt;
    }
    return bytes;
}

CachePublishResult publish(const QString& path, const QByteArray& bytes, QString& error) {
    if (occupied(path)) {
        return CachePublishResult::Existing;
    }
    const auto parent = QFileInfo(path).absolutePath();
    if (!QDir().mkpath(parent)) {
        error = "account_cache_directory_failed";
        return CachePublishResult::Failed;
    }
    QTemporaryFile stage(QDir(parent).filePath(".account-cache-XXXXXX"));
    if (!stage.open()) {
        error = "account_cache_stage_failed";
        return CachePublishResult::Failed;
    }
    (void)stage.fileName();
    if (stage.write(bytes) != bytes.size() || !stage.flush()) {
        error = "account_cache_stage_failed";
        return CachePublishResult::Failed;
    }
    stage.close();
    if (!stage.rename(path)) {
        if (occupied(path)) {
            return CachePublishResult::Existing;
        }
        error = "account_cache_publish_failed";
        return CachePublishResult::Failed;
    }
    stage.setAutoRemove(false);
    return CachePublishResult::Published;
}

constexpr qsizetype body_header_limit = 16 * 1024;

QString body_directory(const QString& cache_path, const std::string& scope, const std::string& actor,
        bool create, QString& error) {
    if (cache_path.isEmpty() || scope.empty() || actor.empty()) {
        error = "pending_body_scope_missing";
        return {};
    }
    const auto base = QFileInfo(cache_path).absoluteFilePath() + ".pending-media";
    const auto identity = QByteArray::fromStdString(scope) + '\0' + QByteArray::fromStdString(actor);
    const auto hash = QString::fromLatin1(QCryptographicHash::hash(identity, QCryptographicHash::Sha256).toHex());
    const auto owned = QDir(base).filePath(hash);
    for (const auto& path : {base, owned}) {
        const QFileInfo before(path);
        if (before.isSymLink() || before.isJunction() || (before.exists() && !before.isDir())) {
            error = "pending_body_directory_invalid";
            return {};
        }
        if (create && !QDir().mkpath(path)) {
            error = "pending_body_directory_failed";
            return {};
        }
        const QFileInfo after(path);
        if (after.isSymLink() || after.isJunction() || (after.exists() && !after.isDir())) {
            error = "pending_body_directory_invalid";
            return {};
        }
    }
    return owned;
}

QString body_file(const QString& directory, const std::string& key) {
    return QDir(directory).filePath("send-" + QString::fromStdString(key) + ".bin");
}

bool retire_body(const QString& path, QString& error) {
    const QFileInfo file(path);
    if (!file.exists() && !file.isSymLink()) {
        return true;
    }
    if (file.isSymLink() || file.isJunction() || !file.isFile() || !QFile::remove(path)) {
        error = "pending_body_retirement_failed";
        return false;
    }
    return true;
}

QJsonObject body_identity(const std::string& scope, const chat::PendingAttachmentSend& intent) {
    QJsonObject result{{"kind", "prepared_attachment_v1"}, {"scope", QString::fromStdString(scope)},
        {"actor", QString::fromStdString(intent.sender_user_id)},
        {"conversation_id", QString::fromStdString(intent.conversation_id)},
        {"local_message_id", QString::fromStdString(intent.local_message_id)},
        {"request_id", QString::fromStdString(intent.request_id)},
        {"size_bytes", static_cast<double>(intent.size_bytes)}};
    if (intent.comment) {
        result.insert("comment_local_message_id", QString::fromStdString(intent.comment->local_message_id));
        result.insert("comment_request_id", QString::fromStdString(intent.comment->request_id));
    }
    return result;
}

QJsonObject album_body_identity(const chat::PendingPhotoAlbumSend& intent) {
    const bool media_album = std::any_of(intent.parts.begin(), intent.parts.end(), [](const auto& part) {
        return media::is_regular_album_video(part.document_media, part.mime_type);
    });
    const auto kind = media_album ? "prepared_media_album_v1" : "prepared_photo_album_v1";
    QCryptographicHash digest(QCryptographicHash::Sha256);
    // Length framing preserves raw UTF-8 bytes and separates adjacent fields.
    const auto append = [&](std::string_view value) {
        auto length = QByteArray::number(static_cast<qulonglong>(value.size()));
        length.append(':');
        digest.addData(length);
        digest.addData(QByteArrayView(value.data(), static_cast<qsizetype>(value.size())));
    };
    append(kind);
    append(intent.account_scope);
    append(intent.sender_user_id);
    append(intent.conversation_id);
    append(intent.request_id);
    append(intent.grouped_id);
    append(intent.options.reply_to_message_id);
    append(intent.options.silent ? "1" : "0");
    append(std::to_string(intent.options.scheduled_at_ms));
    append(std::to_string(intent.options.schedule_repeat_period));
    append(intent.options.clear_draft ? "1" : "0");
    append(intent.options.media_clear_draft.has_value()
        ? *intent.options.media_clear_draft ? "1" : "0" : "unset");
    append(std::to_string(intent.parts.size()));
    for (const auto& part : intent.parts) {
        append(part.local_message_id);
        append(part.body_key);
        append(part.filename);
        append(std::to_string(part.size_bytes));
        append(part.text);
        if (media_album) {
            append(part.mime_type);
            append(part.document_media ? "1" : "0");
            if (part.document_media) {
                append(media::document_media_kind_name(part.document_media->kind));
                append(std::to_string(part.document_media->width));
                append(std::to_string(part.document_media->height));
                append(std::to_string(part.document_media->duration_ms));
            }
        }
        append(std::to_string(part.formatting.spans.size()));
        for (const auto& span : part.formatting.spans) {
            append(std::to_string(span.offset));
            append(std::to_string(span.length));
            append(span.tags);
        }
        append(std::to_string(part.formatting.blocks.size()));
        for (const auto& block : part.formatting.blocks) {
            append(std::to_string(block.position));
            append(std::to_string(block.length));
            append(block.tag);
            append(std::to_string(block.quote_id));
        }
    }
    return {{"kind", kind},
        {"intent_sha256", QString::fromLatin1(digest.result().toHex())}};
}

std::optional<QByteArray> read_prepared_body(
        const QString& cache_path, const std::string& scope, const std::string& actor,
        const std::string& body_key, const QJsonObject& identity, long long size_bytes,
        QByteArrayView key, QString* error);

CachePublishResult save_prepared_body(
        const QString& cache_path, const std::string& scope, const std::string& actor,
        const std::string& body_key, const QJsonObject& identity, long long size_bytes,
        QByteArrayView content, QByteArrayView key, QString* error) {
    QString reason;
    if (key.size() != 32 || content.size() != size_bytes) {
        if (error) {
            *error = "pending_body_invalid";
        }
        return CachePublishResult::Failed;
    }
    const auto directory = body_directory(cache_path, scope, actor, true, reason);
    if (directory.isEmpty()) {
        if (error) {
            *error = reason;
        }
        return CachePublishResult::Failed;
    }
    auto plaintext = QJsonDocument(identity).toJson(QJsonDocument::Compact);
    if (plaintext.size() > body_header_limit) {
        if (error) {
            *error = "pending_body_header_too_large";
        }
        return CachePublishResult::Failed;
    }
    plaintext.append('\n');
    plaintext.append(content.data(), content.size());
    const auto sealed = protect_local_cache(plaintext, key);
    clear_local_passcode_key(plaintext);
    if (sealed.isEmpty()) {
        if (error) {
            *error = "pending_body_protection_failed";
        }
        return CachePublishResult::Failed;
    }
    const auto result = publish(body_file(directory, body_key), sealed, reason);
    if (result == CachePublishResult::Existing) {
        auto previous = read_prepared_body(cache_path, scope, actor, body_key, identity, size_bytes, key, &reason);
        const bool identical = previous && QByteArrayView(*previous) == content;
        if (previous) {
            clear_local_passcode_key(*previous);
        }
        if (!identical) {
            if (error) {
                *error = "pending_body_conflict";
            }
            return CachePublishResult::Failed;
        }
    }
    if (error) {
        *error = reason;
    }
    return result;
}

std::optional<QByteArray> read_prepared_body(
        const QString& cache_path, const std::string& scope, const std::string& actor,
        const std::string& body_key, const QJsonObject& identity, long long size_bytes,
        QByteArrayView key, QString* error) {
    QString reason;
    if (key.size() != 32 || size_bytes <= 0
            || size_bytes > static_cast<long long>(backend::attachment_upload_max_bytes)) {
        if (error) {
            *error = "pending_body_invalid";
        }
        return std::nullopt;
    }
    const auto directory = body_directory(cache_path, scope, actor, false, reason);
    const auto encoded = directory.isEmpty() ? std::nullopt : read_bytes(body_file(directory, body_key),
        reason, static_cast<qsizetype>(backend::attachment_upload_max_bytes) + body_header_limit + 4096);
    auto plaintext = encoded ? open_local_cache(*encoded, key) : std::nullopt;
    std::optional<QByteArray> result;
    if (plaintext) {
        const auto boundary = plaintext->indexOf('\n');
        if (boundary >= 0 && boundary <= body_header_limit
                && plaintext->size() - boundary - 1 == size_bytes) {
            QJsonParseError parse_error;
            const auto header = QJsonDocument::fromJson(plaintext->first(boundary), &parse_error);
            if (parse_error.error == QJsonParseError::NoError && header.isObject()
                    && header.object() == identity) {
                result = QByteArray(plaintext->constData() + boundary + 1, size_bytes);
            }
        }
        clear_local_passcode_key(*plaintext);
    }
    if (!result && reason.isEmpty()) {
        reason = "pending_body_protection_or_identity_failed";
    }
    if (error) {
        *error = reason;
    }
    return result;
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
        if (published == CachePublishResult::Existing) {
            read_canonical(result, request, identity);
            return result;
        }
        result.scope = scope;
        result.store = std::move(candidate);
        result.migrated = published == CachePublishResult::Published;
        result.error = published == CachePublishResult::Failed ? reason : QString();
        return result;
    }
    return result;
}

CachePublishResult save_prepared_attachment_body(
        const QString& cache_path, const std::string& scope, const chat::PendingAttachmentSend& intent,
        QByteArrayView content, QByteArrayView key, QString* error) {
    if (!chat::valid_pending_attachment_send(intent)) {
        if (error) {
            *error = "pending_body_invalid";
        }
        return CachePublishResult::Failed;
    }
    return save_prepared_body(cache_path, scope, intent.sender_user_id, intent.body_key,
        body_identity(scope, intent), intent.size_bytes, content, key, error);
}

std::optional<QByteArray> read_prepared_attachment_body(
        const QString& cache_path, const std::string& scope, const chat::PendingAttachmentSend& intent,
        QByteArrayView key, QString* error) {
    if (!chat::valid_pending_attachment_send(intent)) {
        if (error) {
            *error = "pending_body_invalid";
        }
        return std::nullopt;
    }
    return read_prepared_body(cache_path, scope, intent.sender_user_id, intent.body_key,
        body_identity(scope, intent), intent.size_bytes, key, error);
}

CachePublishResult save_prepared_photo_album_bodies(
        const QString& cache_path, const std::string& scope, const chat::PendingPhotoAlbumSend& intent,
        const std::vector<QByteArray>& contents, QByteArrayView key, QString* error) {
    if (!chat::valid_pending_photo_album_send(intent) || scope != intent.account_scope
            || contents.size() != intent.parts.size() || key.size() != 32) {
        if (error) {
            *error = "pending_album_body_invalid";
        }
        return CachePublishResult::Failed;
    }
    qsizetype size = 0;
    for (std::size_t index = 0; index < contents.size(); ++index) {
        if (contents[index].size() != intent.parts[index].size_bytes) {
            if (error) {
                *error = "pending_album_body_invalid";
            }
            return CachePublishResult::Failed;
        }
        size += contents[index].size();
    }
    QByteArray joined;
    joined.reserve(size);
    for (const auto& content : contents) {
        joined.append(content);
    }
    const auto result = save_prepared_body(cache_path, scope, intent.sender_user_id, intent.request_id,
        album_body_identity(intent), size, joined, key, error);
    clear_local_passcode_key(joined);
    return result;
}

std::optional<std::vector<QByteArray>> read_prepared_photo_album_bodies(
        const QString& cache_path, const std::string& scope, const chat::PendingPhotoAlbumSend& intent,
        QByteArrayView key, QString* error) {
    if (!chat::valid_pending_photo_album_send(intent) || scope != intent.account_scope || key.size() != 32) {
        if (error) {
            *error = "pending_album_body_invalid";
        }
        return std::nullopt;
    }
    long long size = 0;
    for (const auto& part : intent.parts) {
        size += part.size_bytes;
    }
    auto joined = read_prepared_body(cache_path, scope, intent.sender_user_id, intent.request_id,
        album_body_identity(intent), size, key, error);
    if (!joined) {
        return std::nullopt;
    }
    std::vector<QByteArray> result;
    result.reserve(intent.parts.size());
    qsizetype offset = 0;
    for (const auto& part : intent.parts) {
        result.push_back(joined->mid(offset, static_cast<qsizetype>(part.size_bytes)));
        offset += static_cast<qsizetype>(part.size_bytes);
    }
    clear_local_passcode_key(*joined);
    return result;
}

bool discard_prepared_photo_album_bodies(const QString& cache_path, const std::string& scope,
        const chat::PendingPhotoAlbumSend& intent, QString* error) {
    QString reason;
    const auto directory = chat::valid_pending_photo_album_send(intent) && scope == intent.account_scope
        ? body_directory(cache_path, scope, intent.sender_user_id, false, reason) : QString();
    const bool removed = !directory.isEmpty() && retire_body(body_file(directory, intent.request_id), reason);
    if (error) {
        *error = reason.isEmpty() && !removed ? "pending_album_body_invalid" : reason;
    }
    return removed;
}

bool prune_prepared_attachment_bodies(
        const QString& cache_path, const chat::ChatStore& saved_store, QString* error) {
    QString reason;
    const auto directory = body_directory(cache_path, saved_store.account_scope(), saved_store.current_user_id(),
        false, reason);
    if (directory.isEmpty()) {
        if (error) {
            *error = reason;
        }
        return false;
    }
    QSet<QString> retained;
    for (const auto& peer : saved_store.conversation_view()) {
        for (const auto& message : peer.messages) {
            if (!message.send_body_key.empty()) {
                retained.insert(QString::fromStdString(message.send_body_key));
            }
            if (message.send_album_size > 0 && !message.send_request_id.empty()) {
                retained.insert(QString::fromStdString(message.send_request_id));
            }
        }
    }
    const QDir folder(directory);
    for (const auto& name : folder.entryList({"send-*.bin"}, QDir::Files | QDir::NoSymLinks)) {
        const auto key = name.sliced(5, name.size() - 9);
        if (backend::valid_send_request_id(key.toStdString()) && !retained.contains(key)) {
            if (!retire_body(folder.filePath(name), reason)) {
                break;
            }
        }
    }
    if (error) {
        *error = reason;
    }
    return reason.isEmpty();
}

bool discard_prepared_attachment_body(const QString& cache_path, const std::string& scope,
        const chat::PendingAttachmentSend& intent, QString* error) {
    QString reason;
    const auto directory = chat::valid_pending_attachment_send(intent)
        ? body_directory(cache_path, scope, intent.sender_user_id, false, reason) : QString();
    const bool removed = !directory.isEmpty() && retire_body(body_file(directory, intent.body_key), reason);
    if (error) {
        *error = reason.isEmpty() && !removed ? "pending_body_invalid" : reason;
    }
    return removed;
}

} // namespace telegram_like::client::app_desktop
