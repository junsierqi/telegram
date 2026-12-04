#include "app_desktop/tests/cache_storage_smoke.h"
#include "app_desktop/desktop_chat_store.h"
#include "app_desktop/desktop_local_passcode.h"
#include "storage/chat_cache.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}
QByteArray encoded(const DesktopChatStore& store) {
    std::ostringstream out;
    require(store.save_to_stream(out), "Root cache stream failed");
    return QByteArray::fromStdString(out.str());
}
QByteArray read(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Root owned cache missing");
    return file.readAll();
}
void write(const QString& path, const QByteArray& bytes) {
    require(QDir().mkpath(QFileInfo(path).absolutePath()), "Root fixture parent failed");
    QFile file(path);
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "Root fixture write failed");
}
void populate(DesktopChatStore& store, const std::string& scope, const char* text) {
    store = DesktopChatStore{};
    store.set_account_scope(scope);
    store.set_current_user("opaque-cached-user");
    store.set_selected_read_active(false);
    backend::SyncResult sync;
    sync.ok = true;
    backend::SyncedConversation peer;
    peer.conversation_id = "cache-root-peer";
    peer.title = "Offline cache";
    peer.peer_kind = "user";
    peer.participant_user_ids = {"opaque-cached-user", "peer"};
    backend::SyncedMessage message;
    message.message_id = "opaque-cache-message";
    message.sender_user_id = "peer";
    message.text = text;
    message.created_at_ms = 1700000000000;
    peer.messages.push_back(message);
    sync.conversations.push_back(peer);
    store.apply_sync(sync);
    store.set_selected_conversation({});
}
} // namespace
void run_cache_storage_smoke(DesktopChatStore& store, const CacheStorageSmokeActions& a) {
    require(!a.output.isEmpty() && QDir::isAbsolutePath(a.output) && !a.connected(),
            "Cache Root smoke requires isolated output/no connection");
    const auto scope = store.account_scope();
    require(!scope.empty(), "Actual constructor did not configure cache scope");
    const auto locations = storage::cache_locations(QString::fromStdString(scope), a.data_root, a.legacy_directory);
    require(a.active_path() == locations.path &&
                QDir(a.output).relativeFilePath(locations.path).startsWith("cache-app-data/"),
            "Actual Root cache escaped artifact platform root");
    const auto scenario = qEnvironmentVariable("TELEGRAM_CACHE_STORAGE_CASE", "plaintext");
    if (scenario != "plaintext") {
        const auto key = create_local_cache_key();
        require(!key.isEmpty(), "Native protection unavailable");
        a.set_key(key);
        populate(store, scope, "owned protected snapshot");
        const auto pending = store.add_pending_message("cache-root-peer", "owned protected pending", 1700000001000);
        require(!pending.empty(), "Native pending fixture failed");
        const auto plaintext = encoded(store);
        const auto sealed = protect_local_cache(plaintext, key);
        require(!sealed.isEmpty() && sealed != plaintext, "Native snapshot sealing failed");
        if (scenario == "protected-save") {
            const auto nested = QDir(a.output).filePath("uncreated/nested/sealed-cache");
            a.override_base(nested);
            a.load();
            populate(store, scope, "owned protected snapshot");
            require(store.add_pending_message("cache-root-peer", "owned protected pending", 1700000001000) == pending,
                    "Native save fixture pending identity differs");
            a.save();
            const auto saved = read(a.active_path());
            const auto opened = open_local_cache(saved, key);
            require(opened && *opened == plaintext && saved != plaintext,
                    "Protected nested save failed to seal exact snapshot");
        } else if (scenario == "protected-import") {
            write(locations.legacy, sealed);
            for (const auto& invalid_key : {QByteArray(), create_local_cache_key()}) {
                a.set_key(invalid_key);
                store = DesktopChatStore{};
                a.load();
                require(!QFileInfo::exists(locations.path) && store.current_user_id().empty() &&
                            read(locations.legacy) == sealed,
                        "Missing or wrong key published or loaded protected legacy snapshot");
            }
            a.set_key(key);
            a.load();
            require(QFileInfo::exists(locations.path), "Protected legacy snapshot was not imported");
            require(read(locations.path) == sealed && read(locations.legacy) == sealed && encoded(store) == plaintext,
                    "Protected legacy import changed raw bytes, scope, owner or pending state");
            write(locations.legacy, protect_local_cache(QByteArray("invalid JSON"), key));
            a.load();
            require(read(locations.path) == sealed && encoded(store) == plaintext,
                    "Protected import replaced an existing canonical snapshot");
            DesktopChatStore foreign;
            populate(foreign, scope + "foreign", "foreign protected snapshot");
            auto damaged = sealed;
            damaged[damaged.size() - 1] = char(damaged.back() ^ 1);
            const QList<QByteArray> rejected{protect_local_cache(QByteArray("invalid JSON"), key),
                                             protect_local_cache(encoded(foreign), key), damaged};
            for (const auto& invalid : rejected) {
                require(QFile::remove(locations.path), "Owned imported fixture removal failed");
                write(locations.legacy, invalid);
                store = DesktopChatStore{};
                a.load();
                require(!QFileInfo::exists(locations.path) && store.current_user_id().empty() &&
                            store.conversation_view().empty() && read(locations.legacy) == invalid,
                        "Corrupt or foreign protected legacy snapshot was published or damaged");
                require(QDir(QFileInfo(locations.path).absolutePath())
                            .entryList({".cache-import-*"}, QDir::Files | QDir::Hidden)
                            .isEmpty(),
                        "Rejected protected import retained a staging file");
                write(locations.legacy, sealed);
                a.load();
                require(read(locations.path) == sealed && encoded(store) == plaintext,
                        "Valid protected import did not recover after rejected source");
            }
            require(QFile::remove(locations.path), "Owned legacy whitespace fixture removal failed");
            const auto compatible_plaintext = QByteArray(" \n") + plaintext + " \n";
            write(locations.legacy, compatible_plaintext);
            store = DesktopChatStore{};
            a.load();
            const auto converted = open_local_cache(read(locations.path), key);
            require(converted && *converted == plaintext && encoded(store) == plaintext &&
                        read(locations.legacy) == compatible_plaintext,
                    "Plaintext whitespace legacy compatibility failed with an active protection key");
        } else if (scenario == "protected-clear") {
            write(locations.path, sealed);
            write(locations.legacy, sealed);
            a.load();
            require(encoded(store) == plaintext && a.clear() && encoded(store) == plaintext,
                    "Protected clear failed or changed live state");
            const auto cleared = read(locations.path);
            const auto opened = open_local_cache(cleared, key);
            require(opened.has_value(), "Protected clear wrote an unprotected tombstone");
            DesktopChatStore empty;
            empty.set_account_scope(scope);
            require(*opened == encoded(empty), "Protected clear retained cached identity or messages");
            store = DesktopChatStore{};
            a.load();
            require(store.current_user_id().empty() && store.conversation_view().empty() &&
                        read(locations.path) == cleared && read(locations.legacy) == sealed,
                    "Protected clear reopened retained legacy work");
        } else {
            throw std::runtime_error("Unknown native cache scenario");
        }
        store = DesktopChatStore{};
        a.load();
        if (scenario != "protected-clear") {
            require(encoded(store) == plaintext, "Protected native cache reopen changed owned pending state");
        }
        require(!a.connected(), "Filesystem fixture unexpectedly connected to service");
        a.set_key({});
        a.override_base(QString());
        a.load();
        std::cout << "[ok] actual isolated protected cache " << scenario.toStdString() << "\n";
        return;
    }
    populate(store, scope, "root saved snapshot");
    const auto bytes = encoded(store);
    a.save();
    require(read(locations.path) == bytes, "Actual Root atomic save did not use shared codec/path");
    store = DesktopChatStore{};
    a.load();
    require(store.current_user_id() == "opaque-cached-user" && encoded(store) == bytes,
            "Actual Root pre-auth snapshot did not reopen");
    a.override_base(QString());
    a.load();
    require(a.active_path().isEmpty(), "Actual explicit empty cache override became default");
    populate(store, scope, "disabled must not save");
    a.save();
    require(read(locations.path) == bytes, "Actual explicit empty override wrote cache");
    const auto base = QDir(a.output).filePath(QStringLiteral("\u81ea\u5b9a\u4e49\u7f13\u5b58.json"));
    a.override_base(base);
    a.load();
    const auto custom = storage::cache_locations(QString::fromStdString(scope), {}, a.legacy_directory, base);
    require(a.active_path() == custom.path && custom.legacy.isEmpty(),
            "Actual explicit native base/hash semantics changed");
    a.save();
    require(read(custom.path) == encoded(store), "Actual Unicode explicit cache save failed");
    a.override_base({});
    a.load();
    require(a.active_path() == locations.path, "Actual default override restore failed");
    require(QFile::remove(locations.path), "Owned canonical fixture removal failed");
    populate(store, scope, "legacy pre-auth opaque identity");
    const auto raw = QByteArray(" \n") + encoded(store) + " \n";
    write(locations.legacy, raw);
    store = DesktopChatStore{};
    a.load();
    require(store.current_user_id() == "opaque-cached-user" && read(locations.path) == raw &&
                read(locations.legacy) == raw,
            "Actual Root legacy import guessed user/deleted source/lost raw bytes");
    const auto imported = encoded(store);
    populate(store, scope, "newer legacy source");
    write(locations.legacy, encoded(store));
    a.load();
    require(encoded(store) == imported && read(locations.path) == raw,
            "Actual Root imported over canonical destination");
    a.set_host("cache-root-other.invalid");
    a.load();
    const auto secondScope = store.account_scope();
    const auto secondPath = a.active_path();
    require(secondScope != scope && secondPath != locations.path && store.conversation_view().empty(),
            "Actual Root account switch retained cached peer/path");
    populate(store, secondScope, "separate account");
    a.save();
    require(QFileInfo::exists(secondPath) && read(locations.path) == raw,
            "Actual second account overwrote first snapshot");
    QJsonParseError error;
    const auto identity = QJsonDocument::fromJson(QByteArray::fromStdString(scope), &error).array();
    require(error.error == QJsonParseError::NoError && identity.size() == 6, "Root scope identity fixture invalid");
    a.set_host(identity[2].toString());
    a.load();
    require(store.account_scope() == scope && encoded(store) == imported, "Actual account restore merged wrong cache");
    require(a.clear() && encoded(store) == imported, "Actual Clear Local Cache altered live messages or failed");
    const auto cleared = read(locations.path);
    require(cleared != raw, "Actual cache clear retained messages");
    store = DesktopChatStore{};
    a.load();
    require(store.account_scope() == scope && store.current_user_id().empty() && store.conversation_view().empty() &&
                read(locations.path) == cleared && !read(locations.legacy).isEmpty(),
            "Actual clear/reopen resurrected retained legacy cache");
    a.set_preview(true);
    a.load();
    require(a.active_path().isEmpty(), "Existing preview flag selected production cache");
    populate(store, scope, "preview-only memory");
    const auto preview = encoded(store);
    a.save();
    a.load();
    require(encoded(store) == preview && read(locations.path) == cleared && QFileInfo::exists(secondPath) &&
                !a.connected(),
            "Actual preview cache isolation failed");
    a.set_preview(false);
    a.override_base(QString());
    a.load();
    std::cout << "[ok] actual isolated DesktopWindow pre-auth default platform cache/stream save-load/native Unicode "
                 "explicit base/empty disable/non-destructive exact-scope raw legacy import/existing target/account "
                 "switch/clear-reopen no legacy resurrection/live memory preserved/preview IO isolation/no network; "
                 "artifact roots only\n";
}
} // namespace telegram_like::client::app_desktop
