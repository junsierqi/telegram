#include "storage/chat_cache.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <algorithm>
#include <iostream>
#include <sstream>
#include <stdexcept>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
namespace storage = telegram_like::client::storage;
namespace chat = telegram_like::client::chat;
namespace backend = telegram_like::client::backend;
namespace {
void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}
QByteArray read(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Owned fixture missing");
    return file.readAll();
}
void write(const QString& path, const QByteArray& bytes) {
    require(QDir().mkpath(QFileInfo(path).absolutePath()), "Owned fixture parent failed");
    QFile file(path);
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "Owned fixture write failed");
}
QByteArray encoded(const chat::ChatStore& store) {
    std::ostringstream out;
    require(store.save_to_stream(out), "Codec stream failed");
    return QByteArray::fromStdString(out.str());
}
chat::ChatStore fixture(const QString& scope, const char* text = "cache original") {
    chat::ChatStore store;
    store.set_account_scope(scope.toStdString());
    store.set_current_user("opaque-user-not-entered-name");
    store.set_selected_read_active(false);
    backend::SyncResult sync;
    sync.ok = true;
    backend::SyncedConversation peer;
    peer.conversation_id = "cache-peer";
    peer.title = "Cached peer";
    peer.peer_kind = "group";
    peer.participant_user_ids = {"opaque-user-not-entered-name", "peer"};
    backend::SyncedMessage message;
    message.message_id = "opaque_message_z";
    message.sender_user_id = "peer";
    message.text = text;
    message.created_at_ms = 1700000000000;
    peer.messages.push_back(message);
    message.message_id = "opaque_deleted_a";
    message.text = "deleted text";
    peer.messages.push_back(message);
    sync.conversations.push_back(peer);
    store.apply_sync(sync);
    store.apply_message_deleted("cache-peer", "opaque_deleted_a");
    store.set_selected_conversation("cache-peer");
    const auto local = store.add_pending_message("cache-peer", "pending retry", 1700000001000);
    store.fail_pending_message("cache-peer", local, "fixture retry");
    return store;
}
void verify_shared_cache_views(const QDir& directory) {
    const QString scope = "shared-cache-views";
    auto owner = fixture(scope);
    owner.ensure_local_conversation("other-peer", "Other peer", {"opaque-user-not-entered-name", "peer"});
    auto child = owner.fork_view();
    child.set_selected_conversation("other-peer");
    const auto before_owner = encoded(owner), before_child = encoded(child);
    const auto path = directory.filePath("shared-views.json");
    write(path, "{malformed cache");
    QString error;
    require(!storage::load_chat_cache(owner, path, &error) && encoded(owner) == before_owner &&
                encoded(child) == before_child && &owner.conversation_view() == &child.conversation_view(),
            "Rejected Qt cache changed or detached a live view");
    auto incoming = fixture(scope, "Reloaded shared cache");
    incoming.ensure_local_conversation("other-peer", "Other peer", {"opaque-user-not-entered-name", "peer"});
    require(storage::save_chat_cache(incoming, path, &error), "Shared-view fixture save failed");
    require(storage::load_chat_cache(owner, path, &error), "Shared-view cache did not load");
    require(&owner.conversation_view() == &child.conversation_view() &&
                child.conversation_view().front().messages.front().text == "Reloaded shared cache" &&
                owner.selected_conversation_id() == "cache-peer" && child.selected_conversation_id() == "other-peer",
            "Qt cache load detached a live view or changed independent selection");
    owner.apply_message_edited("cache-peer", "opaque_message_z", "Still shared");
    require(child.conversation_view().front().messages.front().text == "Still shared",
            "Qt cache reload stopped later canonical updates");
    std::cout << "[ok] actual Qt file cache rejection/success preserve shared account data and independent view selection\n";
}
} // namespace
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    try {
        if (args.size() == 4 && args[1] == "--read-helper") {
            chat::ChatStore store;
            store.set_account_scope(args[3].toStdString());
            require(storage::load_chat_cache(store, args[2]) &&
                        store.current_user_id() == "opaque-user-not-entered-name" &&
                        store.conversation_view().size() == 1,
                    "Own helper could not reopen native cache");
            const auto& old_messages = store.conversation_view().front().messages;
            const auto pending = std::find_if(old_messages.begin(), old_messages.end(),
                                              [](const auto& message) { return message.text == "pending retry"; });
            require(pending != old_messages.end(), "Own helper lost the saved pending retry");
            const auto pending_id = pending->message_id;
            const auto old_count = old_messages.size();
            const auto next_id = store.add_pending_message("cache-peer", "After process restart", 1700000002000);
            const auto& updated = store.conversation_view().front().messages;
            require(next_id != pending_id && updated.size() == old_count + 1 &&
                        std::any_of(updated.begin(), updated.end(),
                                    [&](const auto& message) {
                                        return message.message_id == pending_id && message.text == "pending retry" &&
                                               message.delivery_state == "failed";
                                    }),
                    "Own process cache reopen replaced the saved pending message");
            return 0;
        }
        require(args.size() == 2 && QDir::isAbsolutePath(args[1]), "Expected owned artifact directory");
        QTemporaryDir temporary(QDir(args[1]).filePath("chat-cache-XXXXXX"));
        require(temporary.isValid(), "Owned cache root failed");
        const QDir dir(temporary.path());
        verify_shared_cache_views(dir);
        const QString scope = "[\"project\",\"tcp\",\"cache-fixture.invalid\",8787,\"\",\"entered-alias\"]";
        const auto appRoot = dir.filePath(QStringLiteral("\u7528\u6237\u6570\u636e"));
        const auto cwd = dir.filePath(QStringLiteral("\u65e7\u76ee\u5f55"));
        require(QDir().mkpath(cwd), "Owned legacy directory failed");
        const auto locations = storage::cache_locations(scope, appRoot, cwd);
        const auto elsewhere = storage::cache_locations(scope, appRoot, dir.filePath("other-cwd"));
        require(locations.error.isEmpty() && locations.path == elsewhere.path && locations.legacy != elsewhere.legacy &&
                    QFileInfo(locations.path).fileName().size() == 69,
                "Default depends on launch directory or loses full hash");
        require(storage::cache_locations(scope + "other", appRoot, cwd).path != locations.path,
                "Cache accounts share path");
        require(storage::cache_locations(scope, {}, cwd).path.isEmpty() &&
                    !storage::cache_locations(scope, {}, cwd).error.isEmpty(),
                "Unavailable platform root fell back to CWD");
        require(storage::cache_locations(scope, appRoot, cwd, QString()).path.isEmpty() &&
                    storage::cache_locations(scope, appRoot, cwd, {}, false).legacy.isEmpty(),
                "Explicit empty/preview did not disable cache");
        const auto explicitPath = storage::cache_locations(scope, {}, cwd, QString("custom.json"));
        const auto suffix = QFileInfo(locations.path).fileName();
        require(explicitPath.path == QDir(cwd).filePath("custom.json." + suffix) && explicitPath.legacy.isEmpty(),
                "Explicit base/hash compatibility changed");
        require(!storage::cache_locations(scope, {}, {}, dir.filePath("absolute.json")).path.isEmpty(),
                "Absolute explicit path needs a CWD/platform root");
        auto original = fixture(scope);
        const auto expected = encoded(original);
        QString error;
        require(storage::save_chat_cache(original, locations.path, &error) && read(locations.path) == expected,
                "Native atomic snapshot changed codec bytes");
        const auto raw_path = dir.filePath(QStringLiteral("sealed-\u7f13\u5b58/nested/cache.bin"));
        const QByteArray raw_snapshot("sealed\0snapshot\xff", 16);
        require(storage::save_cache_snapshot(raw_snapshot, raw_path, &error) && error.isEmpty() &&
                    read(raw_path) == raw_snapshot,
                "Atomic encoded snapshot writer changed bytes or failed nested native path");
        require(!storage::save_cache_snapshot(raw_snapshot, "relative-cache.bin", &error) &&
                    error == "cache_path_invalid",
                "Encoded snapshot writer accepted a relative native path");
#ifdef Q_OS_WIN
        {
            const auto handle = CreateFileW(reinterpret_cast<LPCWSTR>(raw_path.utf16()), GENERIC_READ, FILE_SHARE_READ,
                                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            require(handle != INVALID_HANDLE_VALUE, "Owned encoded snapshot lock failed");
            const auto release = qScopeGuard([&] { CloseHandle(handle); });
            require(!storage::save_cache_snapshot("replacement bytes", raw_path, &error) &&
                        read(raw_path) == raw_snapshot,
                    "Failed encoded snapshot replacement changed original bytes");
        }
#endif
        const auto validated =
            storage::cache_locations(scope, dir.filePath("validated-import"), dir.filePath("validated-source"));
        write(validated.legacy, raw_snapshot);
        bool validator_called = false;
        const auto validated_result =
            storage::import_legacy_cache(validated, scope, [&](QIODevice& stage, QString* reason) {
                validator_called = true;
                if (stage.readAll() != raw_snapshot) {
                    if (reason) {
                        *reason = "fixture_bytes_changed";
                    }
                    return false;
                }
                return true;
            });
        require(validator_called && validated_result.state == storage::LegacyCacheState::Imported &&
                    read(validated.path) == raw_snapshot && read(validated.legacy) == raw_snapshot,
                "Caller-validated staged import changed raw protected bytes or source");
        validator_called = false;
        require(storage::import_legacy_cache(
                    validated, scope,
                    [&](QIODevice&, QString*) {
                        validator_called = true;
                        return false;
                    }).state == storage::LegacyCacheState::NotNeeded &&
                    !validator_called && read(validated.path) == raw_snapshot,
                "Existing canonical import invoked validator or changed destination");
        const auto rejected =
            storage::cache_locations(scope, dir.filePath("rejected-import"), dir.filePath("rejected-source"));
        write(rejected.legacy, raw_snapshot);
        const auto rejected_result = storage::import_legacy_cache(rejected, scope, [](QIODevice&, QString* reason) {
            if (reason) {
                *reason = "fixture_validation_failed";
            }
            return false;
        });
        require(rejected_result.state == storage::LegacyCacheState::Failed &&
                    rejected_result.error == "fixture_validation_failed" && !QFileInfo::exists(rejected.path) &&
                    read(rejected.legacy) == raw_snapshot,
                "Rejected staged validation published or changed source bytes");
        require(storage::import_legacy_cache(rejected, scope, {}).state == storage::LegacyCacheState::Failed &&
                    !QFileInfo::exists(rejected.path) && read(rejected.legacy) == raw_snapshot,
                "Missing staged validator accepted a snapshot");
        require(QDir(QFileInfo(rejected.path).absolutePath())
                    .entryList({".cache-import-*"}, QDir::Files | QDir::Hidden)
                    .isEmpty(),
                "Rejected staged validation retained an intermediate file");
        const auto oldCodec = dir.filePath("legacy-codec.json");
        require(original.save_to_file(oldCodec.toStdString()) && read(oldCodec) == expected,
                "Legacy codec wrapper changed bytes");
        chat::ChatStore loaded;
        loaded.set_account_scope(scope.toStdString());
        require(storage::load_chat_cache(loaded, locations.path, &error) && encoded(loaded) == expected,
                "Unicode snapshot roundtrip changed facts/tombstones/pending state");
        const auto retained = encoded(loaded);
        write(dir.filePath("broken.json"), "broken JSON");
        require(!storage::load_chat_cache(loaded, dir.filePath("broken.json")) && encoded(loaded) == retained,
                "Corrupt read partially changed model");
        auto foreign = fixture("foreign scope");
        write(dir.filePath("foreign.json"), encoded(foreign));
        require(!storage::load_chat_cache(loaded, dir.filePath("foreign.json")) && encoded(loaded) == retained,
                "Foreign scope changed model");
        require(!storage::load_chat_cache(loaded, dir.filePath("missing.json")) && encoded(loaded) == retained,
                "Failed IO changed model");
        auto replacement = fixture(scope, "replacement");
        require(storage::save_chat_cache(replacement, locations.path) && read(locations.path) == encoded(replacement),
                "Atomic replacement failed");
#ifdef Q_OS_WIN
        {
            const auto handle = CreateFileW(reinterpret_cast<LPCWSTR>(locations.path.utf16()), GENERIC_READ,
                                            FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            require(handle != INVALID_HANDLE_VALUE, "Owned cache lock fixture failed");
            const auto release = qScopeGuard([&] { CloseHandle(handle); });
            require(!storage::save_chat_cache(original, locations.path) && read(locations.path) == encoded(replacement),
                    "Failed atomic replacement lost existing cache");
        }
#endif
        const auto blocked = dir.filePath("blocked");
        write(blocked, "parent blocker");
        require(!storage::save_chat_cache(original, QDir(blocked).filePath("cache.json")) &&
                    read(blocked) == "parent blocker",
                "Failed parent creation damaged unrelated file");
        const auto migration = storage::cache_locations(scope, dir.filePath("migrated"), cwd);
        const auto raw = QByteArray(" \n") + expected + " \n";
        write(migration.legacy, raw);
        auto result = storage::import_legacy_cache(migration, scope);
        require(result.state == storage::LegacyCacheState::Imported && read(migration.path) == raw &&
                    read(migration.legacy) == raw,
                "Legacy import changed bytes/deleted source or temporary destructor removed destination");
        require(storage::save_chat_cache(replacement, migration.path) &&
                    storage::import_legacy_cache(migration, scope).state == storage::LegacyCacheState::NotNeeded &&
                    read(migration.path) == encoded(replacement) && read(migration.legacy) == raw,
                "Import overwrote newer canonical cache");
        require(storage::clear_chat_cache(scope, migration.path) && read(migration.legacy) == raw &&
                    storage::import_legacy_cache(migration, scope).state == storage::LegacyCacheState::NotNeeded,
                "Explicit clear removed old backup or allowed import again");
        chat::ChatStore cleared;
        cleared.set_account_scope(scope.toStdString());
        require(storage::load_chat_cache(cleared, migration.path) && cleared.current_user_id().empty() &&
                    cleared.conversation_view().empty(),
                "Explicit clear restored old messages/identity");
#ifdef Q_OS_WIN
        {
            const auto retainedClear = read(migration.path);
            const auto handle = CreateFileW(reinterpret_cast<LPCWSTR>(migration.path.utf16()), GENERIC_READ,
                                            FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            require(handle != INVALID_HANDLE_VALUE, "Owned clear lock failed");
            const bool ok = storage::clear_chat_cache(scope, migration.path);
            CloseHandle(handle);
            require(!ok && read(migration.path) == retainedClear && read(migration.legacy) == raw,
                    "Failed clear damaged canonical/backup");
        }
#endif
        const auto bad = storage::cache_locations(scope, dir.filePath("bad-import"), dir.filePath("bad-source"));
        write(bad.legacy, encoded(foreign));
        require(storage::import_legacy_cache(bad, scope).state == storage::LegacyCacheState::Failed &&
                    !QFileInfo::exists(bad.path) && read(bad.legacy) == encoded(foreign),
                "Foreign legacy snapshot adopted/damaged");
        write(bad.legacy, "malformed");
        require(storage::import_legacy_cache(bad, scope).state == storage::LegacyCacheState::Failed &&
                    !QFileInfo::exists(bad.path) && read(bad.legacy) == "malformed",
                "Invalid legacy snapshot adopted/damaged");
        auto unscoped = fixture({});
        write(bad.legacy, encoded(unscoped));
        require(storage::import_legacy_cache(bad, scope).state == storage::LegacyCacheState::Failed &&
                    !QFileInfo::exists(bad.path),
                "Unscoped legacy snapshot adopted");
        const auto failImport =
            storage::cache_locations(scope, QDir(blocked).filePath("data"), dir.filePath("fail-import"));
        write(failImport.legacy, raw);
        require(storage::import_legacy_cache(failImport, scope).state == storage::LegacyCacheState::Failed &&
                    read(failImport.legacy) == raw,
                "Failed import damaged legacy source");
        QProcess child;
        child.start(QCoreApplication::applicationFilePath(), {"--read-helper", locations.path, scope});
        require(child.waitForFinished(15000) && child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
                "Own process Unicode cache reopen failed");
        struct RefuseOutput final : std::streambuf {
            std::streamsize xsputn(const char*, std::streamsize) override { return 0; }
            int_type overflow(int_type) override { return traits_type::eof(); }
        } refuse;
        std::ostream failed(&refuse);
        std::string reason;
        require(!original.save_to_stream(failed, &reason) && reason == "write_failed",
                "Stream write failure reported success");
        std::istringstream failedInput(expected.toStdString());
        failedInput.setstate(std::ios::badbit);
        require(!loaded.load_from_stream(failedInput, &reason) && encoded(loaded) == retained,
                "Bad input stream changed model");
        std::cout << "[ok] shared QtCore cache platform/explicit-empty/preview/account paths/native Unicode/exact "
                     "codec/atomic replace failure/model atomicity/pre-auth exact scope/non-destructive raw legacy "
                     "import/no overwrite/explicit clear no resurrection/failed clear retains bytes/invalid-parent/own "
                     "process reopen; artifact files only\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
}
