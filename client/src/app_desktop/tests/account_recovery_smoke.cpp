#include "app_desktop/tests/account_recovery_smoke.h"

#include "app_desktop/accounts/account_registry.h"
#include "app_desktop/desktop_local_passcode.h"
#include "chat/chat_store.h"
#include "storage/chat_cache.h"
#include <QCryptographicHash>

#include <QApplication>
#include <QAbstractAnimation>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFontMetrics>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QLabel>
#include <QMessageBox>
#include <QSettings>
#include <QStatusBar>
#include <QGraphicsOpacityEffect>
#include <QTimer>
#include <QPushButton>
#include <QThread>
#include <algorithm>
#include <memory>
#include <stdexcept>
#include <sstream>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& predicate) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < 20000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return predicate();
}

void submit_account_form(QDialog* page, const QString& account, const QString& secret) {
    require(page && page->isVisible(), "Actual account sign-in page missing");
    auto* start = page->findChild<QPushButton*>("primary");
    auto* identifier = page->findChild<QLineEdit*>("loginAccountUsername");
    auto* password = page->findChild<QLineEdit*>("loginAccountPassword");
    auto* next = page->findChild<QPushButton*>("loginAccountNext");
    require(start && identifier && password && next, "Actual account sign-in controls missing");
    start->click();
    require(wait_for([&] { return identifier->isVisible() && next->isVisible(); }),
            "Actual account sign-in step did not become visible");
    identifier->setText(account);
    password->setText(secret);
    next->click();
}

class DeletionBlocker final {
public:
    explicit DeletionBlocker(const QString& path) {
#ifdef Q_OS_WIN
        handle_ = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, 0, nullptr);
        require(handle_ != INVALID_HANDLE_VALUE, "Owned account deletion-blocking handle failed");
#else
        Q_UNUSED(path);
        throw std::runtime_error("Account deletion-blocking fixture requires Windows");
#endif
    }
    ~DeletionBlocker() { release(); }
    DeletionBlocker(const DeletionBlocker&) = delete;
    DeletionBlocker& operator=(const DeletionBlocker&) = delete;
    void release() {
#ifdef Q_OS_WIN
        if (handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
            handle_ = INVALID_HANDLE_VALUE;
        }
#endif
    }

private:
#ifdef Q_OS_WIN
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#endif
};

constexpr auto cached_pending_text = "Owned cached pending text";

bool cached_recovery(const QString& value) {
    return value == "cached-pending" || value == "cached-pending-locked" || value == "cached-pending-email" ||
           value == "cached-pending-email-locked" || value == "cached-pending-legacy";
}

bool locked_cached_recovery(const QString& value) {
    return value == "cached-pending-locked" || value == "cached-pending-email-locked";
}

QByteArray fixture_cache_key() {
    const auto record = QSettings().value("security/localCacheKeyRecord").toByteArray();
    auto key = restore_local_cache_key(record);
    if (key.isEmpty()) {
        key = unlock_local_passcode(record, QStringLiteral("Owned-passcode-112"));
    }
    require(key.size() == 32, "Owned account cache key unavailable");
    return key;
}

SavedAccount fixture_account(const QDir& folder, const std::string& actor) {
    auto key = fixture_cache_key();
    QString error;
    const auto catalogue = AccountRegistry(folder.filePath("accounts.dat")).load(key, error);
    clear_local_passcode_key(key);
    require(catalogue.has_value(), "Owned account catalogue could not be opened");
    const auto found = std::find_if(catalogue->accounts.begin(), catalogue->accounts.end(),
                                    [&](const auto& account) { return account.user_id == actor; });
    require(found != catalogue->accounts.end(), "Owned actor missing from account catalogue");
    return *found;
}

QString namespace_preference_key(const std::string& actor, const QString& scope) {
    const auto identity =
        QJsonDocument(QJsonArray{QString::fromStdString(actor), scope}).toJson(QJsonDocument::Compact);
    return "window/archive/" +
           QString::fromLatin1(QCryptographicHash::hash(identity, QCryptographicHash::Sha256).toHex()) +
           "/in_main_menu";
}

void write_fixture_json(const QDir& folder, const QString& name, const QJsonObject& object) {
    QFile file(folder.filePath(name));
    const auto bytes = QJsonDocument(object).toJson();
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "Owned cache metadata write failed");
}

std::string cached_pending_id(const AccountRecoverySmokeActions& actions) {
    require(bool(actions.cached_store), "Native cached store adapter missing");
    for (const auto& peer : actions.cached_store().conversation_view()) {
        if (peer.conversation_id != "conv_alice_bob") {
            continue;
        }
        for (const auto& message : peer.messages) {
            if (message.text == cached_pending_text && message.sender_user_id == "u_bob" &&
                (message.delivery_state == "pending" || message.delivery_state == "failed")) {
                return message.message_id;
            }
        }
    }
    return {};
}

void verify_protected_pending_cache(const AccountRecoverySmokeActions& actions, const std::string& id) {
    require(bool(actions.cache_path) && !actions.cache_path().isEmpty(), "Native cache I/O remained disabled");
    QFile file(actions.cache_path());
    require(file.open(QIODevice::ReadOnly), "Actual pending cache was not written");
    const auto bytes = file.readAll();
    require(!bytes.contains(cached_pending_text) && !bytes.startsWith('{'),
            "Actual pending cache was written without protection");
    const auto key_record = QSettings().value("security/localCacheKeyRecord").toByteArray();
    auto key = restore_local_cache_key(key_record);
    if (key.isEmpty()) {
        key = unlock_local_passcode(key_record, QStringLiteral("Owned-passcode-112"));
    }
    require(key.size() == 32, "Actual pending cache key was unavailable");
    auto plaintext = open_local_cache(bytes, key);
    clear_local_passcode_key(key);
    require(plaintext.has_value(), "Actual pending cache could not be opened with its owned key");
    const auto cache = QJsonDocument::fromJson(*plaintext).object();
    clear_local_passcode_key(*plaintext);
    require(cache.value("current_user_id").toString() == "u_bob", "Pending cache belongs to a different actor");
    bool found = false;
    for (const auto& peer : cache.value("conversations").toArray()) {
        if (peer.toObject().value("conversation_id").toString() != "conv_alice_bob") {
            continue;
        }
        for (const auto& item : peer.toObject().value("messages").toArray()) {
            const auto message = item.toObject();
            found = found || (message.value("message_id").toString().toStdString() == id &&
                              message.value("text").toString() == QString::fromLatin1(cached_pending_text));
        }
    }
    require(found, "Actual protected cache lost the exact pending ID/body");
}

void verify_first_authenticated_cache(const AccountRecoverySmokeActions& actions, const QDir& folder) {
    require(bool(actions.cache_path) && bool(actions.cached_store) && !actions.cache_path().isEmpty(),
            "First authenticated cache adapter was unavailable");
    QFile file(actions.cache_path());
    require(file.open(QIODevice::ReadOnly), "First authenticated cache was not written");
    const auto bytes = file.readAll();
    const auto record = QSettings().value("security/localCacheKeyRecord").toByteArray();
    auto key = restore_local_cache_key(record);
    require(key.size() == 32, "First authenticated cache protection key was unavailable");
    auto plaintext = open_local_cache(bytes, key);
    clear_local_passcode_key(key);
    require(plaintext.has_value(), "First authenticated cache was persisted without its owned protection");
    telegram_like::client::chat::ChatStore snapshot;
    snapshot.set_account_scope(actions.cached_store().account_scope());
    std::istringstream input(plaintext->toStdString());
    clear_local_passcode_key(*plaintext);
    require(snapshot.load_from_stream(input) && snapshot.current_user_id() == "u_alice" &&
                actions.current_user() == "u_alice" && !snapshot.conversation_view().empty() &&
                snapshot.conversation_view().size() == actions.cached_store().conversation_view().size(),
            "First authenticated protected cache did not match the current actor/scope/model");
    QFile evidence(folder.filePath("account-cache-first-authenticated.protected"));
    require(evidence.open(QIODevice::WriteOnly) && evidence.write(bytes) == bytes.size(),
            "First authenticated protected cache evidence failed");
}

void verify_protected_registry(const QDir& folder) {
    const auto key = create_local_cache_key();
    const auto wrong_key = create_local_cache_key();
    require(key.size() == 32 && wrong_key != key, "Native cache key generation failed");
    AccountRegistry registry(folder.filePath("owned-registry-test.dat"));
    SavedAccount account{{"project", "127.0.0.1", 1234}, "owned-user",  "owned-secret-credential", "Owned name",
                         "owned@example.test",           "owned-device"};
    SavedAccountCatalogue catalogue{{account}, saved_account_key(account)};
    QString error;
    require(registry.save(catalogue, key, error), "Actual protected registry write failed");
    QFile file(folder.filePath("owned-registry-test.dat"));
    require(file.open(QIODevice::ReadOnly), "Protected registry read failed");
    const auto bytes = file.readAll();
    file.close();
    require(!bytes.contains("owned-secret-credential") && !bytes.contains("owned@example.test"),
            "Saved account was written in plaintext");
    require(!registry.load(wrong_key, error), "Wrong key opened saved credentials");
    const auto restored = registry.load(key, error);
    require(restored && restored->accounts.size() == 1 && restored->accounts.front().session_id == account.session_id,
            "Protected account round trip failed");
    auto other_origin = account;
    other_origin.connection.tls = true;
    require(saved_account_key(other_origin) != saved_account_key(account), "TLS origins share an account identity");
    auto renamed = account;
    renamed.identifier = "renamed@example.test";
    require(saved_account_key(renamed) == saved_account_key(account), "Email change changed account identity");
    auto duplicate = catalogue;
    duplicate.accounts.push_back(account);
    require(!registry.save(duplicate, key, error) && registry.load(key, error)->accounts.size() == 1,
            "Rejected duplicate replaced valid saved accounts");
    auto tampered = bytes;
    tampered[tampered.size() / 2] ^= 1;
    require(file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(tampered) == tampered.size(),
            "Owned corruption fixture failed");
    file.close();
    require(!registry.load(key, error), "Corrupted protected credentials were accepted");
    if (local_passcode_supported()) {
        const auto setup = create_local_passcode(QStringLiteral("Owned-passcode-112"), key);
        require(setup && unlock_local_passcode(setup->record, QStringLiteral("Owned-passcode-112")) == key &&
                    unlock_local_passcode(setup->record, QStringLiteral("wrong")).isEmpty(),
                "Passcode did not protect the same vault key");
    } else {
        require(!create_local_passcode(QStringLiteral("Owned-passcode-112"), key),
                "Unsupported password locking became available during cache acceptance");
    }
    QFile blocker(folder.filePath("owned-registry-blocker"));
    require(blocker.open(QIODevice::WriteOnly) && blocker.write("owned") == 5,
            "Owned registry write-failure fixture failed");
    blocker.close();
    AccountRegistry blocked(blocker.fileName() + "/accounts.dat");
    require(!blocked.save(catalogue, key, error) && !error.isEmpty(),
            "Protected account write failure was silently accepted");
    require(QFile::remove(blocker.fileName()), "Owned write-failure fixture cleanup failed");
    require(QFile::remove(file.fileName()), "Owned registry fixture cleanup failed");
}
} // namespace

void verify_account_recovery(const AccountRecoverySmokeActions& actions) {
    const QDir folder(actions.evidence);
    QFile configuration(folder.filePath("account-recovery-input.json"));
    require(configuration.open(QIODevice::ReadOnly), "Account recovery input missing");
    const auto config = QJsonDocument::fromJson(configuration.readAll()).object();
    const auto phase = config.value("phase").toString();
    auto* status = actions.host->findChild<QStatusBar*>();
    require(status, "Actual account status bridge missing");
    QStringList lifecycle_statuses;
    QStringList diagnostic_toasts;
    QObject feedback_observer;
    QObject::connect(status, &QStatusBar::messageChanged, &feedback_observer, [&](const QString& message) {
        const bool lifecycle = message == "Connecting..." || message == "Registering...";
        if (lifecycle) {
            lifecycle_statuses.push_back(message);
        }
        auto* toast = actions.host->findChild<QLabel*>("nativeToast");
        if (toast && !toast->isHidden() && toast->text() == message && (lifecycle || message.startsWith("[system]"))) {
            diagnostic_toasts.push_back(message);
        }
    });
    const bool registering_status_probe = phase == "seed";
    if (registering_status_probe) {
        // Status-adapter fixture only; this does not exercise registration UI.
        status->showMessage("Registering...");
    }
    const auto mark_passed = [&] {
        require(wait_for([&] {
            return actions.host->property("savedAccountRecoveryPending").toUInt() == 0;
        }), "Saved background recovery did not settle before process exit");
        write_fixture_json(folder, "account-feedback-observation.json",
                           {{"phase", phase},
                            {"iteration", config.value("recovery_iteration")},
                            {"registering_status_probe", registering_status_probe},
                            {"lifecycle_statuses", QJsonArray::fromStringList(lifecycle_statuses)},
                            {"diagnostic_toasts", QJsonArray::fromStringList(diagnostic_toasts)}});
        if (!diagnostic_toasts.isEmpty()) {
            require(actions.host->grab().save(folder.filePath("account-feedback-diagnostic-failure.png")),
                    "Diagnostic feedback failure capture failed");
        }
        require(diagnostic_toasts.isEmpty(), "Authentication lifecycle diagnostics reached the native toast");
        if (phase == "seed") {
            require(lifecycle_statuses.contains("Connecting...") && lifecycle_statuses.contains("Registering..."),
                    "Actual primary login or declared status probe was not observed");
        }
        QFile passed(folder.filePath("account-recovery-passed-" + phase));
        require(passed.open(QIODevice::WriteOnly) && passed.write("ready") == 5, "Recovery evidence marker failed");
    };
    const auto capture = [&](const QString& name) {
        require(actions.host->grab().save(folder.filePath(name + ".png")), "Account recovery capture failed");
    };
    const auto assert_user = [&](const std::string& user) {
        require(wait_for([&] { return actions.logged_in() && actions.current_user() == user; }),
                "Actual desktop did not activate the expected saved account");
    };
    if (phase == "seed") {
        verify_protected_registry(folder);
        try {
            actions.primary_sign_in();
        } catch (...) {
            capture("account-recovery-primary-sign-in-failure");
            throw;
        }
        assert_user("u_alice");
        const auto scenario = config.value("case").toString();
        if (cached_recovery(scenario)) {
            verify_first_authenticated_cache(actions, folder);
        }
        actions.open_add_account();
        submit_account_form(actions.login(), "recovery-bob@example.test", "bob_pw");
        assert_user("u_bob");
        capture("account-recovery-added");
        if (cached_recovery(scenario)) {
            require(bool(actions.send_cached_text), "Native cache Send adapter missing");
            actions.send_cached_text(QStringLiteral("conv_alice_bob"), QString::fromLatin1(cached_pending_text));
            require(wait_for([&] { return QFile::exists(folder.filePath("account-cache-send-held")); }),
                    "Actual pending send never reached the owned service barrier");
            const auto id = cached_pending_id(actions);
            require(!id.empty(), "Native Send did not create a pending bubble");
            verify_protected_pending_cache(actions, id);
            const auto account = fixture_account(folder, "u_bob");
            const auto owner = saved_account_key(account);
            const auto canonical = storage::cache_locations(account_cache_namespace(account), {}, folder.absolutePath(),
                                                            folder.filePath("owned-chat-cache"))
                                       .path;
            require(actions.cache_path() == canonical &&
                        actions.host->property("accountRecoveryCacheOwnerKey").toString() == owner,
                    "Authenticated cache filename did not use the accepted full origin/UID");
            auto scope = QString::fromStdString(actions.cached_store().account_scope());
            QJsonObject metadata{{"pending_id", QString::fromStdString(id)},
                                 {"cache_file", actions.cache_path()},
                                 {"cache_scope", scope},
                                 {"cache_owner", owner}};
            if (scenario == "cached-pending-legacy") {
                // Explicit old-client version2 file fixture; do not rebind the
                // active Core model or claim an old executable produced it.
                scope = legacy_account_cache_scope(account.connection, account.identifier);
                std::ostringstream output;
                require(actions.cached_store().save_to_stream(output), "Legacy fixture serialization failed");
                auto legacy = QJsonDocument::fromJson(QByteArray::fromStdString(output.str())).object();
                legacy["account_scope"] = scope;
                const auto plain = QJsonDocument(legacy).toJson(QJsonDocument::Compact);
                chat::ChatStore checked;
                checked.set_account_scope(scope.toStdString());
                std::istringstream input(plain.toStdString());
                require(checked.load_from_stream(input) && checked.current_user_id() == "u_bob",
                        "Declared legacy fixture changed actor or codec");
                auto key = fixture_cache_key();
                const auto sealed = protect_local_cache(plain, key);
                clear_local_passcode_key(key);
                QFile fixture(folder.filePath("account-cache-legacy-fixture.protected"));
                require(!sealed.isEmpty() && fixture.open(QIODevice::WriteOnly) &&
                            fixture.write(sealed) == sealed.size(),
                        "Declared legacy fixture could not be protected");
                metadata["cache_scope"] = scope;
                metadata["legacy_file"] =
                    storage::cache_locations(scope, {}, folder.absolutePath(), folder.filePath("owned-chat-cache"))
                        .path;
            }
            const auto preference = namespace_preference_key("u_bob", scope);
            QSettings settings;
            settings.setValue(preference, true);
            settings.sync();
            require(settings.status() == QSettings::NoError, "Owned namespace preference fixture failed");
            metadata["preference_key"] = preference;
            write_fixture_json(folder, "account-cache-seed.json", metadata);
            capture("account-cache-pending-before-restart");
        }
        if (scenario == "locked" || scenario == "reset" || scenario == "reset-write-failure" ||
            locked_cached_recovery(scenario)) {
            actions.lock_fixture();
            require(actions.host->findChild<QWidget*>("localPasscodeLockPage"), "Actual lock page missing");
            capture("account-recovery-lock-installed");
        }
    } else {
        actions.restore();
        if (phase == "startup-coalesced") {
            require(wait_for([&] { return QFile::exists(folder.filePath("account-startup-resume-held")); }),
                    "Initial saved resume did not reach its real response barrier");
            actions.restore();
            actions.restore();
            write_fixture_json(folder, "account-startup-repeated.json", {{"restore_requests", 3}});
        }
        if (phase == "startup-revoked-during-refresh") {
            require(wait_for([&] { return QFile::exists(folder.filePath("account-startup-refresh-held")); }),
                    "Initial retained refresh did not reach its real response barrier");
            require(!actions.logged_in(), "Initial account became visible before fresh validation completed");
            write_fixture_json(folder, "account-startup-refresh-unactivated.json", {{"logged_in", false}});
            require(wait_for([&] { return QFile::exists(folder.filePath("account-startup-revocation-done")); }),
                    "Owned controller did not revoke the initial desktop session");
        }
        if (phase == "reset" || phase == "reset-write-failure") {
            auto* page = actions.host->findChild<QWidget*>("localPasscodeLockPage");
            require(page && page->isVisible() && !actions.logged_in(), "Passcode reset startup was not locked");
            const auto old_record = QSettings().value("security/localCacheKeyRecord").toByteArray();
            QFile vault(folder.filePath("accounts.dat"));
            require(vault.open(QIODevice::ReadOnly), "Original protected accounts missing before reset");
            const auto old_ciphertext = vault.readAll();
            vault.close();
            std::unique_ptr<DeletionBlocker> blocker;
            if (phase == "reset-write-failure") {
                blocker = std::make_unique<DeletionBlocker>(vault.fileName());
            }
            auto* reset = page->findChild<QPushButton*>("resetLocalPasscode");
            require(reset, "Actual forgotten-passcode action missing");
            bool confirmed = false;
            QTimer confirmation;
            QObject::connect(&confirmation, &QTimer::timeout, actions.host, [&] {
                for (auto* widget : qApp->allWidgets()) {
                    if (widget->objectName() != "nativeMessageModal" || !widget->isVisible()) {
                        continue;
                    }
                    for (auto* button : widget->findChildren<QPushButton*>()) {
                        if (button->property("nativeStandardButton").toInt() == int(QMessageBox::Yes)) {
                            confirmed = true;
                            confirmation.stop();
                            button->click();
                            return;
                        }
                    }
                }
            });
            confirmation.start(5);
            reset->click();
            confirmation.stop();
            require(confirmed, "Actual forgotten-passcode confirmation was not accepted");
            if (blocker) {
                auto* error = page->findChild<QLabel*>("localUnlockError");
                require(page->isVisible() && error && !error->text().isEmpty(),
                        "Failed account-file removal dismissed the lock or hid its failure");
                require(QSettings().value("security/localCacheKeyRecord").toByteArray() == old_record,
                        "Failed local reset did not restore the original passcode key record");
                require(vault.open(QIODevice::ReadOnly) && vault.readAll() == old_ciphertext,
                        "Failed local reset changed the original encrypted account catalogue");
                vault.close();
                capture("account-recovery-reset-write-failure");
                blocker->release();
                auto* passcode = page->findChild<QLineEdit*>("localUnlockPasscode");
                auto* unlock = page->findChild<QPushButton*>("localUnlockSubmit");
                require(passcode && unlock, "Original passcode controls missing after failed reset");
                passcode->setText("Owned-passcode-112");
                unlock->click();
            } else {
                require(!QFile::exists(vault.fileName()) &&
                            QSettings().value("security/localCacheKeyRecord").toByteArray().isEmpty(),
                        "Confirmed local reset retained unusable saved accounts or the old key record");
                submit_account_form(actions.login(), "alice", "alice_pw");
                assert_user("u_alice");
                auto key = restore_local_cache_key(QSettings().value("security/localCacheKeyRecord").toByteArray());
                QString error;
                const auto fresh = AccountRegistry(vault.fileName()).load(key, error);
                clear_local_passcode_key(key);
                require(fresh && fresh->accounts.size() == 1 && fresh->accounts.front().user_id == "u_alice",
                        "Actual post-reset sign-in did not persist a fresh usable account catalogue");
                capture("account-recovery-reset-signed-in");
                mark_passed();
                return;
            }
        }
        if (phase == "locked" || locked_cached_recovery(phase)) {
            auto* page = actions.host->findChild<QWidget*>("localPasscodeLockPage");
            require(page && page->isVisible() && !actions.logged_in(), "Startup bypassed the local lock");
            QFile locked(folder.filePath("account-recovery-locked"));
            require(locked.open(QIODevice::WriteOnly) && locked.write("ready") == 5, "Locked-state marker failed");
            locked.close();
            require(wait_for([&] { return QFile::exists(folder.filePath("account-recovery-lock-checked")); }),
                    "Owned service did not check the locked state");
            capture("account-recovery-startup-locked");
            auto* input = page->findChild<QLineEdit*>("localUnlockPasscode");
            auto* unlock = page->findChild<QPushButton*>("localUnlockSubmit");
            auto* reset = page->findChild<QPushButton*>("resetLocalPasscode");
            require(input && unlock && reset, "Actual unlock controls missing");
            unlock->ensurePolished();
            reset->ensurePolished();
            const QFontMetrics submit_metrics(unlock->font());
            const QFontMetrics footer_metrics(reset->font());
            require(input->width() == 225 && input->height() == 61
                        && unlock->width() == 225 && unlock->height() == 42
                        && unlock->height() >= submit_metrics.height()
                        && reset->height() == footer_metrics.height()
                        && reset->width() >= footer_metrics.horizontalAdvance(reset->text()),
                    "Native passcode geometry or font-sized action text differs from the accepted lock page");
            input->setText("Owned-passcode-112");
            unlock->click();
        }
        if (phase == "revoked" || phase == "startup-revoked-during-refresh") {
            assert_user("u_alice");
            require(!actions.login() || !actions.login()->isVisible(),
                    "A valid alternate saved account was hidden behind sign-in");
            const auto saved = fixture_account(folder, "u_alice");
            auto key = fixture_cache_key();
            QString error;
            const auto catalogue = AccountRegistry(folder.filePath("accounts.dat")).load(key, error);
            clear_local_passcode_key(key);
            require(catalogue && catalogue->accounts.size() == 1 && catalogue->active == saved_account_key(saved),
                    "Initial invalid credential fallback kept the retired account or wrong active key");
            capture("account-recovery-revoked");
        } else if (phase == "revoked-all") {
            require(wait_for([&] {
                return actions.login() && actions.login()->isVisible()
                    && actions.host->property("accountRecoveryError").toString() == "invalid_session";
            }), "All invalid saved credentials did not return to actual sign-in");
            require(!actions.logged_in(), "An invalid saved account became active");
            auto key = fixture_cache_key();
            QString error;
            const auto catalogue = AccountRegistry(folder.filePath("accounts.dat")).load(key, error);
            clear_local_passcode_key(key);
            require(catalogue && catalogue->accounts.empty() && catalogue->active.isEmpty(),
                    "Invalid credentials remained in the protected saved catalogue");
            capture("account-recovery-all-revoked");
        } else {
            assert_user("u_bob");
            capture("account-recovery-restarted");
            if (cached_recovery(phase)) {
                QFile metadata(folder.filePath("account-cache-seed.json"));
                require(metadata.open(QIODevice::ReadOnly), "Original pending identity evidence missing");
                const auto seed = QJsonDocument::fromJson(metadata.readAll()).object();
                const auto original_id = seed.value("pending_id").toString().toStdString();
                require(!original_id.empty(), "Original pending ID was empty");
                require(actions.host->property("accountRecoveryCacheLoadedOwner").toString() == "u_bob" &&
                            actions.host->property("accountRecoveryCacheLoadedPending")
                                .toStringList()
                                .contains(QString::fromStdString(original_id)) &&
                            actions.host->property("accountRecoveryCacheReplacesSnapshot").toBool(),
                        "Initial cache/full-snapshot pipeline did not preserve the owned pending ID");
                actions.open_cached_conversation(QStringLiteral("conv_alice_bob"));
                capture("account-cache-pending-after-restart");
                require(cached_pending_id(actions) == original_id,
                        "Verified full synchronization dropped the cached pending message");
                verify_protected_pending_cache(actions, original_id);
                const auto scope = QString::fromStdString(actions.cached_store().account_scope());
                const auto account = fixture_account(folder, "u_bob");
                require(scope == seed.value("cache_scope").toString() && account.cache_scope == scope.toStdString() &&
                            actions.cache_path() == seed.value("cache_file").toString() &&
                            saved_account_key(account) == seed.value("cache_owner").toString(),
                        "Email/legacy recovery changed cache path, namespace or authenticated owner");
                require(namespace_preference_key("u_bob", scope) == seed.value("preference_key").toString() &&
                            QSettings().value(seed.value("preference_key").toString()).toBool(),
                        "Cache identity migration orphaned the existing account preference");
                if (phase == "cached-pending-email" || phase == "cached-pending-email-locked") {
                    require(account.identifier == "cache-renamed-bob@example.test",
                            "Verified recovery did not retain the current email in its account row");
                }
                if (phase == "cached-pending-legacy") {
                    require(actions.host->property("accountRecoveryCacheMigrated").toBool() ==
                                (config.value("recovery_iteration").toInt() == 1),
                            "Legacy source was not migrated once or canonical data was replaced on repeat");
                }
                write_fixture_json(folder, "account-cache-resumed.json",
                                   QJsonObject{{"cache_file", actions.cache_path()},
                                               {"cache_scope", scope},
                                               {"cache_owner", saved_account_key(account)},
                                               {"identifier", QString::fromStdString(account.identifier)},
                                               {"pending_id", QString::fromStdString(original_id)},
                                               {"preference_retained", true},
                                               {"iteration", config.value("recovery_iteration")}});
                mark_passed();
                return;
            }
            if (phase == "failed-switch" || phase == "retry-after-failure") {
                require(wait_for([&] {
                    const auto pending = actions.host->property("savedAccountRecoveryPending");
                    return pending.isValid() && pending.toUInt() == 0;
                }), "Background failure did not settle before explicit retry");
                write_fixture_json(folder, "account-recovery-background-settled.json", {{"pending", 0}});
            }
            auto* drawer = actions.open_drawer();
            require(drawer, "Actual saved-account drawer missing");
            QPushButton* saved = nullptr;
            for (auto* row : drawer->findChildren<QPushButton*>("drawerAccountRow")) {
                if (!row->property("savedAccountKey").toString().isEmpty()) {
                    require(saved == nullptr, "Unexpected duplicate saved-account row");
                    saved = row;
                }
            }
            require(saved && wait_for([&] { return saved->isVisible() && drawer->x() == 0; }),
                    "Saved account is not reachable in drawer");
            capture("account-recovery-drawer");
            saved->click();
            if (phase == "cancel-switch") {
                require(wait_for([&] { return QFile::exists(folder.filePath("account-recovery-request-held")); }),
                        "Owned existing-session request was not held");
                actions.lock_fixture();
                QFile cancelled(folder.filePath("account-recovery-cancelled"));
                require(cancelled.open(QIODevice::WriteOnly) && cancelled.write("ready") == 5,
                        "Owned recovery cancellation marker failed");
                cancelled.close();
                require(wait_for([&] { return QFile::exists(folder.filePath("account-recovery-cancel-checked")); }),
                        "Service did not confirm actual cancelled-candidate disconnect and retained credential");
                auto* lock_page = actions.host->findChild<QWidget*>("localPasscodeLockPage");
                require(lock_page && lock_page->isVisible() && actions.current_user() == "u_bob",
                        "Cancelled restore replaced the locked original account");
                capture("account-recovery-cancelled-locked");
                auto* passcode = lock_page->findChild<QLineEdit*>("localUnlockPasscode");
                auto* unlock = lock_page->findChild<QPushButton*>("localUnlockSubmit");
                require(passcode && unlock, "Cancelled-recovery unlock controls missing");
                passcode->setText("Owned-passcode-112");
                unlock->click();
                require(wait_for([&] {
                            const auto* page = actions.host->findChild<QWidget*>("localPasscodeLockPage");
                            return !page || !page->isVisible();
                        }),
                        "Original account did not unlock after cancelling restore");
                assert_user("u_bob");
                capture("account-recovery-cancelled-preserved");
            } else if (phase == "failed-switch") {
                require(wait_for([&] {
                            return !actions.host->property("accountRecoveryWorking").toBool() &&
                                   actions.host->property("accountRecoveryError").toString() == "unknown";
                        }),
                        "Owned saved-account failure was not presented");
                require(actions.logged_in() && actions.current_user() == "u_bob",
                        "Failed saved-account switch cleared the current account");
                capture("account-recovery-preserved");
            } else {
                assert_user("u_alice");
                capture("account-recovery-switched");
                if (phase == "credential-save-failure") {
                    require(wait_for([&] {
                                for (auto* animation :
                                     actions.host->findChildren<QAbstractAnimation*>("drawerSlideAnimation")) {
                                    if (animation->state() == QAbstractAnimation::Running) {
                                        return false;
                                    }
                                }
                                return true;
                            }),
                            "Account drawer did not finish closing before replacement sign-in");
                    QFile vault(folder.filePath("accounts.dat"));
                    require(vault.open(QIODevice::ReadOnly), "Remembered accounts missing before replacement");
                    const auto retained = vault.readAll();
                    vault.close();
                    auto old_key =
                        restore_local_cache_key(QSettings().value("security/localCacheKeyRecord").toByteArray());
                    QString old_error;
                    const auto previous = AccountRegistry(vault.fileName()).load(old_key, old_error);
                    clear_local_passcode_key(old_key);
                    require(previous.has_value(), "Could not inspect the remembered credential before replacement");
                    const auto old_bob = std::find_if(previous->accounts.begin(), previous->accounts.end(),
                                                      [](const auto& account) { return account.user_id == "u_bob"; });
                    require(old_bob != previous->accounts.end(), "Original remembered Bob credential was missing");
                    const auto old_bob_session = old_bob->session_id;
                    QFile disconnect_ready(folder.filePath("credential-replacement-disconnect-ready"));
                    require(disconnect_ready.open(QIODevice::WriteOnly) && disconnect_ready.write("ready") == 5,
                            "Owned inactive transport-loss fixture could not be requested");
                    disconnect_ready.close();
                    require(wait_for([&] {
                        return QFile::exists(folder.filePath("credential-replacement-disconnected"));
                    }), "Owned inactive transport-loss fixture did not finish");
                    // Let the real SDK socket reader observe the completed FIN.
                    // A still-live provider would reject the duplicate sign-in below.
                    QElapsedTimer transport_settle;
                    transport_settle.start();
                    wait_for([&] { return transport_settle.elapsed() >= 150; });
                    DeletionBlocker blocker(vault.fileName());
                    actions.open_add_account();
                    submit_account_form(actions.login(), "recovery-bob@example.test", "bob_pw");
                    assert_user("u_bob");
                    auto* feedback = actions.host->findChild<QLabel*>("nativeToast");
                    const bool error_visible = wait_for([&] {
                        if (!feedback || !feedback->isVisible() ||
                            feedback->text() != "Could not save the accounts. The existing file was kept.") {
                            return false;
                        }
                        const auto* opacity = qobject_cast<QGraphicsOpacityEffect*>(feedback->graphicsEffect());
                        return opacity && opacity->opacity() >= .99;
                    });
                    if (!error_visible) {
                        capture("account-recovery-replacement-feedback-failure");
                        throw std::runtime_error("Account write failure was not visible in its native feedback");
                    }
                    require(vault.open(QIODevice::ReadOnly) && vault.readAll() == retained,
                            "Owned deny-delete handle did not preserve the original catalogue");
                    vault.close();
                    capture("account-recovery-replacement-write-failed");
                    blocker.release();
                    actions.sign_out();
                    assert_user("u_alice");
                    auto key = restore_local_cache_key(QSettings().value("security/localCacheKeyRecord").toByteArray());
                    QString error;
                    const auto catalogue = AccountRegistry(vault.fileName()).load(key, error);
                    clear_local_passcode_key(key);
                    capture("account-recovery-replacement-logout");
                    require(catalogue.has_value(),
                            "Could not inspect the protected catalogue after replacement logout");
                    const bool old_bob_retained =
                        std::any_of(catalogue->accounts.begin(), catalogue->accounts.end(), [&](const auto& account) {
                            return account.user_id == "u_bob" && account.session_id == old_bob_session;
                        });
                    QJsonArray actors;
                    for (const auto& account : catalogue->accounts) {
                        actors.append(QString::fromStdString(account.user_id));
                    }
                    QFile observation(folder.filePath("credential-retirement-observation.json"));
                    const auto bytes = QJsonDocument(QJsonObject{{"account_count", int(catalogue->accounts.size())},
                                                                 {"actors", actors},
                                                                 {"older_bob_credential_retained", old_bob_retained}})
                                           .toJson();
                    require(observation.open(QIODevice::WriteOnly) && observation.write(bytes) == bytes.size(),
                            "Could not record redacted native credential-retirement evidence");
                    observation.close();
                    require(!old_bob_retained,
                            "Older remembered Bob credential survived logout after failed replacement write");
                    require(catalogue->accounts.size() == 1 && catalogue->accounts.front().user_id == "u_alice",
                            "Local retirement changed an unrelated remembered account");
                    auto* retired_drawer = actions.open_drawer();
                    require(retired_drawer &&
                                wait_for([&] { return retired_drawer->isVisible() && retired_drawer->x() == 0; }),
                            "Account drawer did not open after replacement logout");
                    require(retired_drawer->findChildren<QPushButton*>("drawerAccountRow").isEmpty(),
                            "Retired Bob remained selectable in the actual account drawer");
                    capture("account-recovery-replacement-retired-drawer");
                } else {
                    actions.sign_out();
                    assert_user("u_bob");
                    capture("account-recovery-logout-fallback");
                }
            }
        }
    }
    mark_passed();
}
} // namespace telegram_like::client::app_desktop
