#include "app_desktop/tests/account_recovery_smoke.h"

#include "app_desktop/accounts/account_registry.h"
#include "app_desktop/desktop_local_passcode.h"

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QLabel>
#include <QMessageBox>
#include <QSettings>
#include <QTimer>
#include <QPushButton>
#include <QThread>
#include <memory>
#include <stdexcept>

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

void verify_protected_registry(const QDir& folder) {
    const auto key = create_local_cache_key();
    const auto wrong_key = create_local_cache_key();
    require(key.size() == 32 && wrong_key != key, "Actual Windows key generation failed");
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
    const auto setup = create_local_passcode(QStringLiteral("Owned-passcode-112"), key);
    require(setup && unlock_local_passcode(setup->record, QStringLiteral("Owned-passcode-112")) == key &&
                unlock_local_passcode(setup->record, QStringLiteral("wrong")).isEmpty(),
            "Passcode did not protect the same vault key");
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
    const auto mark_passed = [&] {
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
        actions.primary_sign_in();
        assert_user("u_alice");
        actions.open_add_account();
        auto* page = actions.login();
        require(page, "Actual Add Account did not open");
        auto* start = page->findChild<QPushButton*>("primary");
        auto* identifier = page->findChild<QLineEdit*>("loginAccountUsername");
        auto* password = page->findChild<QLineEdit*>("loginAccountPassword");
        auto* next = page->findChild<QPushButton*>("loginAccountNext");
        require(start && identifier && password && next, "Actual secondary sign-in controls missing");
        start->click();
        require(wait_for([&] { return identifier->isVisible() && next->isVisible(); }),
                "Actual account sign-in step did not become visible");
        identifier->setText("recovery-bob@example.test");
        password->setText("bob_pw");
        next->click();
        assert_user("u_bob");
        capture("account-recovery-added");
        const auto scenario = config.value("case").toString();
        if (scenario == "locked" || scenario == "reset" || scenario == "reset-write-failure") {
            actions.lock_fixture();
            require(actions.host->findChild<QWidget*>("localPasscodeLockPage"), "Actual lock page missing");
            capture("account-recovery-lock-installed");
        }
    } else {
        actions.restore();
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
                auto* login = actions.login();
                require(login && login->isVisible(), "Confirmed local reset did not open sign-in");
                auto* start = login->findChild<QPushButton*>("primary");
                auto* identifier = login->findChild<QLineEdit*>("loginAccountUsername");
                auto* password = login->findChild<QLineEdit*>("loginAccountPassword");
                auto* next = login->findChild<QPushButton*>("loginAccountNext");
                require(start && identifier && password && next, "Actual post-reset sign-in controls missing");
                start->click();
                require(wait_for([&] { return identifier->isVisible() && next->isVisible(); }),
                        "Post-reset account step did not open");
                identifier->setText("alice");
                password->setText("alice_pw");
                next->click();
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
        if (phase == "locked") {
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
            require(unlock->height() == 34 && reset->height() == 34,
                    "Native passcode action text is clipped by undersized button geometry");
            input->setText("Owned-passcode-112");
            unlock->click();
        }
        if (phase == "revoked") {
            require(wait_for([&] {
                        return actions.login() && actions.login()->isVisible() &&
                               actions.host->property("accountRecoveryError").toString() == "invalid_session";
                    }),
                    "Revoked saved credential did not return to sign-in");
            require(!actions.logged_in(), "Revoked credential became an active account");
            capture("account-recovery-revoked");
        } else {
            assert_user("u_bob");
            capture("account-recovery-restarted");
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
                actions.sign_out();
                assert_user("u_bob");
                capture("account-recovery-logout-fallback");
            }
        }
    }
    mark_passed();
}
} // namespace telegram_like::client::app_desktop
