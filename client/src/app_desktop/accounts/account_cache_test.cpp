#include "app_desktop/accounts/account_cache.h"

#include "app_desktop/desktop_local_passcode.h"
#include "storage/chat_cache.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace desktop = telegram_like::client::app_desktop;
namespace chat = telegram_like::client::chat;
namespace backend = telegram_like::client::backend;
namespace storage = telegram_like::client::storage;

namespace {

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

void write(const QString& path, const QByteArray& bytes) {
    require(QDir().mkpath(QFileInfo(path).absolutePath()), "Owned fixture parent failed");
    QFile file(path);
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "Owned fixture write failed");
}

QByteArray read(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Owned fixture missing");
    return file.readAll();
}

QByteArray encode(const chat::ChatStore& store) {
    std::ostringstream output;
    require(store.save_to_stream(output), "Owned fixture codec failed");
    return QByteArray::fromStdString(output.str());
}

chat::ChatStore fixture(const QString& scope, const std::string& actor, const char* text = "owned pending") {
    chat::ChatStore store;
    store.set_account_scope(scope.toStdString());
    store.set_current_user(actor);
    store.set_selected_read_active(false);
    backend::SyncResult sync;
    sync.ok = true;
    backend::SyncedConversation peer;
    peer.conversation_id = "cache-room";
    peer.title = "Owned room";
    peer.peer_kind = "user";
    peer.participant_user_ids = {actor, "peer"};
    backend::SyncedMessage message;
    message.message_id = "cloud_1";
    message.sender_user_id = "peer";
    message.text = "cloud text";
    message.created_at_ms = 1700000000000;
    peer.messages.push_back(message);
    sync.conversations.push_back(peer);
    store.apply_sync(sync);
    const auto pending = store.add_pending_message("cache-room", text, 1700000001000);
    require(pending == "local_1", "Owned pending fixture identity failed");
    store.fail_pending_message("cache-room", pending, "owned retry");
    store.set_selected_conversation("cache-room");
    return store;
}

QString target(const desktop::AccountCacheRequest& request) {
    desktop::SavedAccount identity{request.connection, request.user_id, {}, {}, {}, {}, {}};
    return storage::cache_locations(desktop::account_cache_namespace(identity), request.app_data_root,
                                    request.working_directory, request.explicit_base, request.enabled)
        .path;
}

} // namespace

void prepared_body_checks() {
    QTemporaryDir directory;
    require(directory.isValid(), "Owned media body directory failed");
    const auto cache_path = directory.filePath("account.cache");
    auto store = fixture("owned-body-scope", "u_alice");
    const QByteArray body("Owned media\0bytes", 17);
    const auto local = store.add_pending_attachment_send("conv_alice_bob", "Original caption", "owned.bin",
        "application/octet-stream", body.size());
    const auto intent = store.pending_attachment_send("conv_alice_bob", local);
    require(intent.has_value(), "Owned typed body intent unavailable");
    const auto key = desktop::create_local_cache_key();
    require(key.size() == 32, "Owned body protection key unavailable");
    QString reason;
    require(desktop::save_prepared_attachment_body(cache_path, store.account_scope(), *intent, body, key, &reason)
        == desktop::CachePublishResult::Published, "Original sealed body was not published");
    QString body_path;
    QDirIterator files(directory.path(), {"send-*.bin"}, QDir::Files, QDirIterator::Subdirectories);
    while (files.hasNext()) {
        require(body_path.isEmpty(), "Body publication duplicated files");
        body_path = files.next();
    }
    require(!body_path.isEmpty(), "Published body path absent");
    const auto sealed = read(body_path);
    require(!sealed.contains(body) && desktop::read_prepared_attachment_body(
        cache_path, store.account_scope(), *intent, key) == body, "Body protection or original bytes failed");
    require(desktop::save_prepared_attachment_body(cache_path, store.account_scope(), *intent, body, key)
        == desktop::CachePublishResult::Existing && read(body_path) == sealed,
        "Identical publication replaced immutable protected bytes");
    const QByteArray changed(body.size(), 'x');
    require(desktop::save_prepared_attachment_body(cache_path, store.account_scope(), *intent, changed, key)
        == desktop::CachePublishResult::Failed && read(body_path) == sealed, "Conflicting body overwrote original");
    const auto refused_local = store.add_pending_attachment_send("conv_alice_bob", "Refused admission", "refused.bin",
        "application/octet-stream", body.size());
    const auto refused = store.pending_attachment_send("conv_alice_bob", refused_local);
    require(refused && desktop::save_prepared_attachment_body(cache_path, store.account_scope(), *refused, body, key)
        == desktop::CachePublishResult::Published, "Owned admission rollback body unavailable");
    require(desktop::discard_prepared_attachment_body(cache_path, store.account_scope(), *refused)
        && desktop::discard_prepared_attachment_body(cache_path, store.account_scope(), *refused)
        && !desktop::read_prepared_attachment_body(cache_path, store.account_scope(), *refused, key)
        && read(body_path) == sealed, "Admission rollback retired an existing operation or was not idempotent");
    store.apply_message_deleted("conv_alice_bob", refused_local);
    const auto foreign_key = desktop::create_local_cache_key();
    auto foreign_local = *intent;
    foreign_local.local_message_id = "local_999";
    require(!desktop::read_prepared_attachment_body(cache_path, "foreign-scope", *intent, key)
        && !desktop::read_prepared_attachment_body(cache_path, store.account_scope(), *intent, foreign_key)
        && !desktop::read_prepared_attachment_body(cache_path, store.account_scope(), foreign_local, key),
        "Foreign scope/key/local identity read the original body");
    auto corrupt = sealed;
    corrupt.back() = static_cast<char>(corrupt.back() ^ 1);
    write(body_path, corrupt);
    require(!desktop::read_prepared_attachment_body(cache_path, store.account_scope(), *intent, key),
        "Corrupt body authenticated");
    write(body_path, sealed);
    QFile oversized(body_path);
    require(oversized.open(QIODevice::WriteOnly) && oversized.resize(
        static_cast<qint64>(backend::attachment_upload_max_bytes) + 65536), "Owned oversized body fixture failed");
    oversized.close();
    require(!desktop::read_prepared_attachment_body(cache_path, store.account_scope(), *intent, key),
        "Oversized body bypassed the read bound");
    write(body_path, sealed);
    require(desktop::prune_prepared_attachment_bodies(cache_path, store) && read(body_path) == sealed,
        "Pending referenced body was removed");
    const auto unknown = QDir(QFileInfo(body_path).absolutePath()).filePath("unrelated.bin");
    write(unknown, "Owned unrelated data");
    auto bob = fixture("owned-body-scope", "u_bob");
    const auto bob_local = bob.add_pending_attachment_send("conv_alice_bob", "", "bob.bin", "application/octet-stream", body.size());
    const auto bob_intent = bob.pending_attachment_send("conv_alice_bob", bob_local);
    require(bob_intent && desktop::save_prepared_attachment_body(cache_path, bob.account_scope(), *bob_intent, body, key)
        == desktop::CachePublishResult::Published, "Independent actor body publication failed");
    store.apply_message_deleted("conv_alice_bob", local);
    require(storage::save_cache_snapshot(desktop::protect_local_cache(encode(store), key), cache_path),
        "Owned deletion snapshot failed");
    require(desktop::prune_prepared_attachment_bodies(cache_path, store) && !QFileInfo::exists(body_path)
        && read(unknown) == "Owned unrelated data"
        && desktop::read_prepared_attachment_body(cache_path, bob.account_scope(), *bob_intent, key) == body,
        "Retirement removed unrelated or another actor's data");
    const auto blocked = directory.filePath("blocked.cache");
    write(blocked + ".pending-media", "Owned directory blocker");
    require(desktop::save_prepared_attachment_body(blocked, bob.account_scope(), *bob_intent, body, key)
        == desktop::CachePublishResult::Failed && read(blocked + ".pending-media") == "Owned directory blocker",
        "Body directory failure replaced existing data");
    std::cout << "[ok] sealed immutable media bodies, original bytes, no overwrite, actor/scope/key/local binding, "
        "corruption/read bounds, durable retirement and unrelated-file preservation\n";
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try {
        prepared_body_checks();
        require(argc == 2 && QDir::isAbsolutePath(app.arguments()[1]), "Expected owned artifact directory");
        QTemporaryDir temporary(QDir(app.arguments()[1]).filePath("account-cache-XXXXXX"));
        require(temporary.isValid(), "Owned account cache root failed");
        const QDir root(temporary.path());
        const auto key = desktop::create_local_cache_key();
        require(key.size() == 32, "Native cache protection unavailable");
        desktop::SavedAccount account{{"project", "cache-fixture.invalid", 8787},
                                      "opaque-owner",
                                      "owned-session",
                                      "Owned name",
                                      "before@example.test",
                                      "owned-device",
                                      {}};
        const auto legacy_scope = desktop::legacy_account_cache_scope(account.connection, account.identifier);
        const auto owner = desktop::account_cache_namespace(account);
        require(desktop::valid_account_cache_scope(account, legacy_scope) &&
                    desktop::valid_account_cache_scope(account, owner),
                "Valid namespace rejected");
        auto renamed = account;
        renamed.identifier = "after@example.test";
        require(desktop::saved_account_key(renamed) == desktop::saved_account_key(account) &&
                    desktop::account_cache_namespace(renamed) == owner,
                "Mutable email changed authenticated cache identity");
        renamed.cache_scope = legacy_scope.toStdString();
        QString error;
        desktop::AccountRegistry registry(root.filePath("accounts.dat"));
        desktop::SavedAccountCatalogue catalogue{{renamed}, desktop::saved_account_key(renamed)};
        require(registry.save(catalogue, key, error), "Namespace catalogue save failed");
        auto restored = registry.load(key, error);
        require(restored && restored->accounts.front().identifier == renamed.identifier &&
                    restored->accounts.front().cache_scope == renamed.cache_scope,
                "Protected namespace hint did not survive email change");
        const auto retained_vault = read(root.filePath("accounts.dat"));
        auto invalid = catalogue;
        auto foreign = account;
        foreign.user_id = "another-owner";
        invalid.accounts.front().cache_scope = desktop::account_cache_namespace(foreign).toStdString();
        require(!registry.save(invalid, key, error) && read(root.filePath("accounts.dat")) == retained_vault,
                "Foreign namespace overwrote valid account catalogue");
        invalid.accounts.front().cache_scope = "[\"project\",\"tcp\",\"foreign.invalid\",8787,\"\",\"alias\"]";
        require(!registry.save(invalid, key, error) && read(root.filePath("accounts.dat")) == retained_vault,
                "Foreign endpoint namespace was accepted");
        catalogue.accounts.front().cache_scope.clear();
        require(registry.save(catalogue, key, error) && registry.load(key, error)->accounts.front().cache_scope.empty(),
                "Old version1 catalogue without namespace is incompatible");

        desktop::AccountCacheRequest request;
        request.connection = account.connection;
        request.user_id = account.user_id;
        request.app_data_root = root.filePath(QStringLiteral("app-\u6570\u636e"));
        request.working_directory = root.filePath("legacy-cwd");
        request.preferred_scope = owner;
        request.legacy_scopes = {legacy_scope};
        request.key = key;
        const auto old = storage::cache_locations(legacy_scope, request.app_data_root, request.working_directory);
        const auto original = fixture(legacy_scope, account.user_id);
        const auto plaintext = encode(original);
        const auto sealed = desktop::protect_local_cache(plaintext, key);
        write(old.legacy, sealed);
        auto result = desktop::read_account_cache(request);
        require(result.store && result.migrated && !result.write_blocked && result.path == target(request) &&
                    result.scope == legacy_scope && encode(*result.store) == plaintext && read(result.path) == sealed &&
                    read(old.legacy) == sealed,
                "Owned CWD legacy import lost namespace/pending/raw sealed bytes or source");
        const auto canonical = result.path;
        auto after = request;
        after.legacy_scopes = {desktop::legacy_account_cache_scope(account.connection, renamed.identifier)};
        after.preferred_scope = after.legacy_scopes.front();
        result = desktop::read_account_cache(after);
        require(result.store && !result.migrated && result.path == canonical && result.scope == legacy_scope &&
                    encode(*result.store) == plaintext,
                "Canonical self-described namespace changed with login hint");
        const auto replacement = fixture(owner, account.user_id, "new canonical pending");
        const auto replacement_bytes = desktop::protect_local_cache(encode(replacement), key);
        write(canonical, replacement_bytes);
        result = desktop::read_account_cache(request);
        require(result.store && result.scope == owner && encode(*result.store) == encode(replacement) &&
                    read(old.legacy) == sealed && read(canonical) == replacement_bytes,
                "Legacy data replaced a newer canonical namespace/snapshot");

        auto rejected = [&](const QByteArray& bytes, const char* message) {
            write(canonical, bytes);
            const auto failed = desktop::read_account_cache(request);
            require(!failed.store && failed.write_blocked && !failed.error.isEmpty() && read(canonical) == bytes &&
                        read(old.legacy) == sealed,
                    message);
        };
        rejected(desktop::protect_local_cache(encode(fixture(legacy_scope, foreign.user_id)), key),
                 "Foreign canonical actor was loaded or older source imported");
        rejected(desktop::protect_local_cache("invalid JSON", key), "Malformed canonical was overwritten");
        auto wrong_scope = QJsonDocument::fromJson(plaintext).object();
        wrong_scope["account_scope"] = desktop::account_cache_namespace(foreign);
        rejected(desktop::protect_local_cache(QJsonDocument(wrong_scope).toJson(), key),
                 "Foreign canonical namespace was adopted");
        auto empty_actor = QJsonDocument::fromJson(plaintext).object();
        empty_actor["current_user_id"] = "";
        rejected(desktop::protect_local_cache(QJsonDocument(empty_actor).toJson(), key),
                 "Nonempty data with empty actor impersonated a clear marker");
        write(canonical, sealed);
        auto wrong_key = request;
        const auto another_key = desktop::create_local_cache_key();
        wrong_key.key = another_key;
        result = desktop::read_account_cache(wrong_key);
        require(!result.store && result.write_blocked && read(canonical) == sealed,
                "Wrong key opened or overwrote canonical cache");
        wrong_key.key = {};
        require(desktop::read_account_cache(wrong_key).write_blocked && read(canonical) == sealed,
                "Missing protection key allowed canonical IO");

        chat::ChatStore empty;
        empty.set_account_scope(legacy_scope.toStdString());
        const auto cleared = desktop::protect_local_cache(encode(empty), key);
        write(canonical, cleared);
        result = desktop::read_account_cache(request);
        require(result.store && result.store->current_user_id().empty() && result.store->conversation_view().empty() &&
                    read(canonical) == cleared && read(old.legacy) == sealed,
                "Canonical clear marker resurrected older pending data");
        require(QFile::remove(canonical), "Owned target reset failed");
        write(old.path, cleared);
        result = desktop::read_account_cache(request);
        require(result.store && result.store->current_user_id().empty() && read(canonical) == cleared &&
                    read(old.path) == cleared && read(old.legacy) == sealed,
                "Old platform clear marker resurrected its CWD backup");
        require(QFile::remove(canonical), "Owned target reset failed");
        write(old.path, QByteArray(" \n") + plaintext + " \n");
        result = desktop::read_account_cache(request);
        require(result.store && result.migrated && read(canonical).startsWith("TLCC") &&
                    desktop::open_local_cache(read(canonical), key).has_value() && read(old.path).startsWith(" \n"),
                "Plain legacy was published without protection or source changed");

        auto other_actor = request;
        other_actor.user_id = foreign.user_id;
        result = desktop::read_account_cache(other_actor);
        require(!result.store && result.path != canonical && !QFileInfo::exists(result.path) &&
                    read(old.path).startsWith(" \n"),
                "Reused email imported another actor or destroyed old data");
        auto disabled = request;
        disabled.enabled = false;
        disabled.preferred_scope = legacy_scope;
        require(desktop::read_account_cache(disabled).path.isEmpty() &&
                    desktop::read_account_cache(disabled).scope == legacy_scope,
                "Disabled cache lost namespace or selected a path");
        disabled.enabled = true;
        disabled.explicit_base = QString();
        require(desktop::read_account_cache(disabled).path.isEmpty(), "Explicit empty base became a default");
        auto explicit_request = request;
        explicit_request.explicit_base = root.filePath(QStringLiteral("custom-\u7f13\u5b58"));
        require(desktop::read_account_cache(explicit_request).path == target(explicit_request) &&
                    !QFileInfo::exists(target(explicit_request)),
                "Explicit owned base lost hash semantics");

        auto tls = request;
        tls.connection.tls = true;
        const auto tls_scope = desktop::legacy_account_cache_scope(tls.connection, account.identifier);
        tls.legacy_scopes = {tls_scope};
        const auto tls_old = storage::cache_locations(tls_scope, tls.app_data_root, tls.working_directory);
        const auto tls_bytes = desktop::protect_local_cache(encode(fixture(tls_scope, account.user_id)), key);
        write(tls_old.path, tls_bytes);
        result = desktop::read_account_cache(tls);
        require(!result.store && !result.migrated && !QFileInfo::exists(result.path) &&
                    result.error == "account_cache_legacy_tls_policy_unknown" && read(tls_old.path) == tls_bytes,
                "TLS verification policy was guessed from old six-field scope");
        auto insecure = tls;
        insecure.connection.insecure_skip_verify = true;
        require(target(insecure) != target(tls) && target(tls) != canonical,
                "Canonical cache mixed complete connection/TLS policies");
        auto different_port = request;
        different_port.connection.port++;
        require(target(different_port) != canonical && !desktop::read_account_cache(different_port).store,
                "Different service origin loaded old cache");
        auto missing_actor = request;
        missing_actor.user_id.clear();
        require(desktop::read_account_cache(missing_actor).path.isEmpty() &&
                    desktop::read_account_cache(missing_actor).write_blocked,
                "Empty actor became an identity");

        const auto blocked = root.filePath("blocked-data-root");
        write(blocked, "owned parent blocker");
        auto blocked_request = request;
        blocked_request.app_data_root = blocked;
        result = desktop::read_account_cache(blocked_request);
        require(result.store && !result.migrated && !result.error.isEmpty() &&
                    read(blocked) == "owned parent blocker" && read(old.legacy) == sealed,
                "Failed publication damaged source or hid valid owned pending state");
        require(QDir(QFileInfo(canonical).absolutePath())
                    .entryList({".account-cache-*"}, QDir::Files | QDir::Hidden)
                    .isEmpty(),
                "Account cache migration left a staging file");
        std::cout << "[ok] owned actor/origin cache namespace/catalogue compatibility, sealed non-destructive legacy "
                     "migration, canonical precedence, clear no-resurrection, wrong actor/scope/key/corruption, "
                     "complete TLS policy separation/refused ambiguous legacy, explicit disabled/Unicode paths, "
                     "publication failure retains pending/source; artifact files only\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
}
