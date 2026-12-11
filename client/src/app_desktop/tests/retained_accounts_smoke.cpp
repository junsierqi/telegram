#include "app_desktop/tests/retained_accounts_smoke.h"

#include "app_desktop/accounts/account_registry.h"
#include "app_desktop/accounts/account_cache.h"
#include "app_desktop/bubble_list_view.h"
#include "app_desktop/desktop_assets.h"
#include "app_desktop/desktop_local_passcode.h"
#include "app_desktop/history/message_mentions_controller.h"
#include "transport/control_plane_client.h"

#include <QAction>
#include <QAbstractButton>
#include <QApplication>
#include <QClipboard>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QMessageBox>
#include <QTimer>
#include <QToolButton>
#include <QDialog>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QCryptographicHash>
#include <QListWidget>
#include <QDir>
#include <QDateTime>
#include <QEvent>
#include <QEventLoop>
#include <QSettings>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsOpacityEffect>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QLabel>
#include <QLayout>
#include <QKeyEvent>
#include <QPushButton>
#include <QPointer>
#include <QSaveFile>
#include <QScrollBar>
#include <QStatusBar>
#include <QScopeGuard>
#include <QSystemTrayIcon>
#include <QThread>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTextEdit>
#include <QRegion>
#include <QWidget>
#include <algorithm>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace telegram_like::client::app_desktop {
namespace {
class CapacityIdentityFixture final : public transport::ControlPlaneClient {
public:
    explicit CapacityIdentityFixture(int index)
        : actor_("capacity-fixture-actor-" + std::to_string(index)),
          credential_("capacity-fixture-session-" + std::to_string(index)) {}

    const std::string& user_id() const noexcept override { return actor_; }
    const std::string& session_id() const noexcept override { return credential_; }
    bool is_connected() const noexcept override { return connected_; }
    void disconnect() override { connected_ = false; }
    void set_push_handler(PushHandler) override {}

private:
    std::string actor_;
    std::string credential_;
    bool connected_ = true;
};

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}
bool wait_for(const std::function<bool()>& ready, int timeout_ms = 15000) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < timeout_ms) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return ready();
}
class AdoptionDisconnectFixture final : public QObject {
public:
    AdoptionDisconnectFixture() { qApp->installEventFilter(this); }
    ~AdoptionDisconnectFixture() override { qApp->removeEventFilter(this); }
    std::shared_ptr<backend::ChatBackend> disconnected;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        auto* runtime = dynamic_cast<AccountRuntime*>(watched);
        if (!disconnected && runtime && event->type() == QEvent::DynamicPropertyChange
                && static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName() == "cacheWritePending"
                && runtime->property("cacheWritePending").toBool()
                && runtime->session()->authentication().user_id == "u_alice") {
            // Fixture-only timing: a real buffered incoming push has reached the
            // newly adopted runtime. Close only its actual SDK socket, without
            // ending the still-valid service credential.
            disconnected = runtime->session()->provider();
            disconnected->disconnect();
        }
        return QObject::eventFilter(watched, event);
    }
};

void click_saved_account(const RetainedAccountsSmokeActions& actions, const QString& key) {
    auto* drawer = actions.open_drawer();
    require(drawer, "Actual account drawer missing");
    QPushButton* target = nullptr;
    require(wait_for([&] {
        for (auto* button : drawer->findChildren<QPushButton*>()) {
            if (button->property("savedAccountKey").toString() == key && button->isVisible()
                    && actions.host->rect().contains(button->mapTo(actions.host, button->rect().center()))) {
                target = button;
                return true;
            }
        }
        return false;
    }), "Actual retained account row is not visible");
    target->click();
}

void click_window_account(const AccountWindowSmokeActions& actions, const QString& key,
        Qt::MouseButton button = Qt::LeftButton, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    auto* drawer = actions.open_drawer();
    require(drawer && wait_for([&] { return drawer->x() == 0; }), "Owned primary account drawer missing");
    QPointer<QPushButton> row;
    for (auto* candidate : drawer->findChildren<QPushButton*>("drawerAccountRow")) {
        if (candidate->property("savedAccountKey").toString() == key) {
            require(!row, "Owned primary contains duplicate rows for one account");
            row = candidate;
        }
    }
    require(row && row->isVisible() && row->isEnabled(), "Owned primary target account row is unavailable");
    const auto local = QPointF(row->rect().center());
    const auto global = QPointF(row->mapToGlobal(local.toPoint()));
    QMouseEvent press(QEvent::MouseButtonPress, local, global, button, button, modifiers);
    QApplication::sendEvent(row, &press);
    require(bool(row), "Owned account row disappeared before release");
    QMouseEvent release(QEvent::MouseButtonRelease, local, global, button, Qt::NoButton, modifiers);
    QApplication::sendEvent(row, &release);
}

void click_chat_row(const AccountWindowSmokeActions& actions, const std::string& peer) {
    auto* list = actions.host->findChild<QListWidget*>("chatList");
    require(list && list->isVisible() && list->isEnabled(), "Actual chat list is unavailable");
    QListWidgetItem* target = nullptr;
    for (int row = 0; row < list->count(); ++row) {
        if (list->item(row)->data(Qt::UserRole).toString().toStdString() == peer) {
            require(!target, "Actual chat list has duplicate peer rows");
            target = list->item(row);
        }
    }
    require(target, "Actual chat list does not contain the requested peer");
    list->scrollToItem(target);
    const auto local = QPointF(list->visualItemRect(target).center());
    const auto global = QPointF(list->viewport()->mapToGlobal(local.toPoint()));
    const QPointer<QListWidget> guard(list);
    QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(list->viewport(), &press);
    require(bool(guard), "Actual chat list disappeared before mouse release");
    QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(list->viewport(), &release);
}

QStringList choose_account_context_action(const RetainedAccountsSmokeActions& actions,
        const std::shared_ptr<AccountRuntime>& runtime, const QString& object_name,
        const QString& frame = {}, const std::function<void()>& before_trigger = {}) {
    const QDir folder(actions.evidence);
    auto* drawer = actions.open_drawer();
    require(drawer && wait_for([&] { return drawer->x() == 0; }), "Actual account context drawer missing");
    QPushButton* row = nullptr;
    if (runtime->session()->provider() == actions.client()) {
        row = drawer->findChild<QPushButton*>("drawerAccountCurrent");
    } else {
        for (auto* candidate : drawer->findChildren<QPushButton*>("drawerAccountRow")) {
            if (candidate->property("savedAccountKey").toString()
                    == QString::fromStdString(runtime->session()->key())) {
                row = candidate;
            }
        }
    }
    require(row && row->isVisible(), "Actual target account row missing");
    bool selected = false;
    QStringList names;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, actions.host, [&actions] {
        if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
            menu->close();
        } else if (auto* dialog = actions.active_dialog()) {
            dialog->reject();
        }
    });
    QTimer::singleShot(0, actions.host, [&] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (!menu || menu->objectName() != "accountReadContextMenu") {
            return;
        }
        for (auto* action : menu->actions()) {
            names.push_back(action->objectName());
        }
        if (!frame.isEmpty()) {
            require(menu->grab().save(folder.filePath(frame + ".png")), "Actual account menu capture failed");
        }
        for (auto* action : menu->actions()) {
            if (action->objectName() == object_name && action->isEnabled()) {
                selected = true;
                menu->close();
                if (before_trigger) {
                    before_trigger();
                }
                action->trigger();
                return;
            }
        }
        menu->close();
    });
    timeout.start(1500);
    QContextMenuEvent event(QContextMenuEvent::Mouse, QPoint(20, 20), row->mapToGlobal(QPoint(20, 20)));
    QApplication::sendEvent(row, &event);
    timeout.stop();
    require(selected, "Actual account context action could not be selected");
    return names;
}

void add_account(const RetainedAccountsSmokeActions& actions, const QString& email, const QString& secret) {
    actions.open_add_account();
    require(wait_for([&] { return actions.login() != nullptr; }), "Actual Add Account did not open sign-in");
    auto* login = actions.login();
    auto* start = login->findChild<QPushButton*>("primary");
    auto* identifier = login->findChild<QLineEdit*>("loginAccountUsername");
    auto* password = login->findChild<QLineEdit*>("loginAccountPassword");
    auto* next = login->findChild<QPushButton*>("loginAccountNext");
    require(start && identifier && password && next, "Actual secondary sign-in controls missing");
    start->click();
    require(wait_for([&] { return identifier->isVisible() && next->isVisible(); }),
            "Actual secondary account form did not become visible");
    identifier->setText(email);
    password->setText(secret);
    next->click();
}

void add_bob(const RetainedAccountsSmokeActions& actions) {
    add_account(actions, "runtime-bob@example.test", "bob_pw");
}

const chat::Conversation* conversation(const chat::ChatStore& store, const std::string& id) {
    for (const auto& peer : store.conversation_view()) {
        if (peer.conversation_id == id) {
            return &peer;
        }
    }
    return nullptr;
}

std::string read_marker(const std::shared_ptr<AccountRuntime>& runtime, const std::string& peer_id) {
    if (const auto* peer = conversation(runtime->session()->store(), peer_id)) {
        for (const auto& marker : peer->read_markers) {
            if (marker.user_id == runtime->session()->authentication().user_id) {
                return marker.last_read_message_id;
            }
        }
    }
    return {};
}
} // namespace

std::function<void()> install_runtime_admission_fixture(AccountRuntimes& registry,
        const std::shared_ptr<backend::ChatBackend>& active) {
    std::vector<std::pair<std::shared_ptr<AccountRuntime>, bool>> original;
    std::vector<QString> added;
    for (const auto& runtime : registry.all()) {
        if (runtime->session()->provider() != active) {
            original.emplace_back(runtime, runtime->property("logoutPending").toBool());
            runtime->setProperty("logoutPending", true);
        }
    }
    // Only capacity slots are synthetic; real authentication/end replies below
    // still come from the owned TCP/SQLite service.
    for (int index = 0; registry.all().size() < 16; ++index) {
        auto api = std::make_shared<CapacityIdentityFixture>(index);
        AccountActivation activation;
        activation.provider = api;
        activation.authentication.ok = true;
        activation.authentication.user_id = api->user_id();
        activation.authentication.session_id = api->session_id();
        chat::ChatStore snapshot;
        snapshot.set_account_scope("capacity-identity-fixture");
        snapshot.set_current_user(api->user_id());
        const auto key = QStringLiteral("capacity-fixture-%1").arg(index);
        std::unique_ptr<PreparedAccountSession> prepared;
        const auto runtime = registry.adopt(key, activation, std::move(snapshot), prepared);
        require(bool(runtime), "Capacity fixture could not populate its declared identity slot");
        runtime->setProperty("logoutPending", true);
        added.push_back(key);
    }
    const QPointer<AccountRuntimes> owner(&registry);
    return [owner, original = std::move(original), added = std::move(added)] {
        if (!owner) {
            return;
        }
        for (const auto& key : added) {
            owner->erase(key, AccountRetirement::CapacityEviction);
        }
        for (const auto& [runtime, pending] : original) {
            if (owner->find(QString::fromStdString(runtime->session()->key())) == runtime) {
                runtime->setProperty("logoutPending", pending);
            }
        }
    };
}

std::function<void()> make_retained_reply_completion_barrier(const QString& evidence) {
    const QDir folder(evidence);
    if (evidence.isEmpty() || !QFile::rename(folder.filePath("runtime-reply-completion-arm"),
            folder.filePath("runtime-reply-completion-claimed"))) {
        return {};
    }
    return [folder] {
        const auto mark = [&folder](const QString& name) {
            QSaveFile output(folder.filePath("runtime-reply-completion-" + name));
            return output.open(QIODevice::WriteOnly) && output.write("ready") == 5 && output.commit();
        };
        // The actual backend result has already returned. Never block the GUI
        // or discard the genuine completion if this owned timing fixture fails.
        if (!mark("entered")) {
            return;
        }
        QElapsedTimer timer;
        timer.start();
        while (!QFile::exists(folder.filePath("runtime-reply-completion-release")) && timer.elapsed() < 2500) {
            QThread::msleep(5);
        }
        if (!QFile::exists(folder.filePath("runtime-reply-completion-release"))) {
            static_cast<void>(mark("timeout"));
        }
    };
}

void verify_retained_accounts(const RetainedAccountsSmokeActions& actions) {
    QObject::connect(qApp, &QCoreApplication::aboutToQuit, [] {
        std::cout << "[shutdown] retained about_to_quit\n";
    });
    QObject::connect(actions.host, &QObject::destroyed, [] {
        std::cout << "[shutdown] retained host_destroyed\n";
    });
    QObject::connect(qApp, &QObject::destroyed, [] {
        std::cout << "[shutdown] retained application_destroyed\n";
    });
    std::cout << "[qt-platform] " << QApplication::platformName().toStdString() << '\n';
    const QDir folder(actions.evidence);
    QFile input(folder.filePath("account-runtime-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned runtime scenario input missing");
    const auto config = QJsonDocument::fromJson(input.readAll()).object();
    const auto scenario = config["case"].toString("switch");
    const auto quit_variant = config["quit_drafts_variant"].toString("ordinary");
    const auto quit_entry = config["quit_entry"].toString("shortcut");
    const bool quit_reply = quit_variant == "reply-empty" || quit_variant == "reply-blank";
    const bool quit_archive = config["quit_archive_draft"].toBool();
    const bool archive_before_probe = config["archive_before_probe"].toBool();
    const auto archive_send_case = config["archive_send_case"].toString("none");
    const bool archive_send = archive_send_case != "none";
    const bool archive_policy_supported = archive_send_case == "preserve-supported"
        || archive_send_case == "preserve-downgrade";
    const bool archive_preserve = archive_send_case == "preserve-cold" || archive_policy_supported
        || archive_send_case == "preserve-upgrade";
    const bool archive_send_cold = archive_send_case == "cold-retry" || archive_send_case == "cold-committed"
        || archive_send_case == "cache-failure" || archive_preserve;
    const QString archive_reply_text = "Runtime Archive bound Reply";
    const QString archive_newer_text = "Runtime Archive newer ordinary draft";
    const QString archive_primary_text = "Alice primary retained beside Archive";
    const std::string draft_seed_text = quit_archive ? "Runtime Archive draft seed" : "Runtime empty Reply seed";
    if (scenario == "quit-drafts" && quit_entry == "tray") {
        actions.prepare_quit_tray_fixture();
    }
    const QString quit_alice_text = archive_send
        ? (archive_send_cold ? archive_reply_text : archive_send_case == "superseded" ? archive_newer_text
            : archive_send_case == "aba" ? archive_reply_text : QString())
        : quit_variant == "clear" || quit_variant == "reply-empty"
        ? QString() : quit_variant == "reply-blank" ? QStringLiteral(" \n ")
        : QStringLiteral("Alice immediate application Quit draft");
    const auto reply_seed_target = [&](const chat::ChatStore& store) {
        const auto* peer = conversation(store, "runtime_private_alice");
        if (peer) {
            for (const auto& message : peer->messages) {
                if (message.text == draft_seed_text
                        && message.delivery_state != "pending" && message.delivery_state != "failed") {
                    return QString::fromStdString(message.message_id);
                }
            }
        }
        return QString();
    };
    const auto resolve_quit = [&](QWidget* host) -> std::function<void()> {
        const auto timed = [&](std::function<void()> invoke) {
            const auto elapsed = std::make_shared<QElapsedTimer>();
            QObject::connect(qApp, &QCoreApplication::aboutToQuit, actions.host,
                [elapsed, folder, phase = config["phase"].toString()] {
                    QSaveFile file(folder.filePath("quit-timing-" + phase + ".json"));
                    const auto bytes = QJsonDocument(QJsonObject{
                        {"coordinator_to_about_to_quit_ms", double(elapsed->elapsed())},
                    }).toJson();
                    if (file.open(QIODevice::WriteOnly)) {
                        (void)file.write(bytes);
                        (void)file.commit();
                    }
                });
            return [elapsed, invoke = std::move(invoke)] {
                elapsed->start();
                invoke();
            };
        };
        if (quit_entry == "qt") {
            return timed([] { qApp->quit(); });
        }
        if (quit_entry == "last-window") {
            return timed([host] { host->close(); });
        }
        QAction* selected = nullptr;
        if (quit_entry == "tray") {
            for (auto* tray : actions.host->findChildren<QSystemTrayIcon*>()) {
                if (auto* menu = tray->contextMenu()) {
                    for (auto* action : menu->actions()) {
                        if (action->text().remove('&') == "Quit") {
                            require(!selected, "Actual tray Quit is ambiguous");
                            selected = action;
                        }
                    }
                }
            }
        } else {
            for (auto* action : host->findChildren<QAction*>("nativeWindowShortcut")) {
                if (action->property("shortcutCommands").toStringList().contains("Quit")) {
                    require(!selected, "Actual Quit shortcut is ambiguous");
                    selected = action;
                }
            }
        }
        require(selected && selected->isEnabled(), "Actual Quit entry is unavailable");
        return timed([selected] { selected->trigger(); });
    };
    const bool abrupt_locked_restart = scenario == "account-logout-locked-restart";
    const bool account_windows = scenario == "account-windows" || scenario == "account-logout-windows"
        || scenario == "inactive-revoke-windows" || scenario == "inactive-delete-windows"
        || scenario == "reset-windows" || scenario == "reply-close-windows"
        || scenario == "quit-drafts";
    QPointer<QWidget> separate_account;
    QPointer<QWidget> separate_archive;
    const auto capture_window = [&](QWidget* window, const QString& name) {
        require(window && window->isVisible(), "Owned account window was not visible for its frame");
        require(window->grab().save(folder.filePath(name + ".png")), "Owned account-window frame failed");
    };
    const auto window_report = [&](const QString& phase) {
        QSaveFile report(folder.filePath("account-windows-" + phase + ".json"));
        const auto bytes = QJsonDocument(QJsonObject{
            {"phase", phase}, {"registered_primary_windows", int(actions.primary_count())},
            {"retained_alice", bool(actions.runtime("u_alice"))},
            {"retained_bob", bool(actions.runtime("u_bob"))},
            {"automatic_window_restoration_verified", false},
            {"call_reservation_fixture", phase == "prepare" && scenario == "account-windows"},
        }).toJson();
        require(report.open(QIODevice::WriteOnly) && report.write(bytes) == bytes.size() && report.commit(),
                "Owned account-window result could not be committed");
    };
    const bool old_send = scenario == "old-send" || scenario == "old-send-newer-draft"
        || scenario == "archive-old-send" || scenario == "archive-old-send-same-text";
    const QString old_send_text = scenario == "archive-old-send-same-text"
        ? QStringLiteral("Alice private retained draft") : QStringLiteral("Runtime pending Alice private message");
    const auto mark = [&](const QString& name) {
        QSaveFile file(folder.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5 && file.commit(),
                "Account runtime coordination marker failed");
    };
    const auto capture = [&](const QString& name) {
        // Account/header transitions must finish before a full-page evidence capture.
        // Every held response is released before reaching this helper.
        QElapsedTimer settle;
        settle.start();
        wait_for([&] { return settle.elapsed() >= 350; }, 600);
        require(actions.host->grab().save(folder.filePath(name + ".png")), "Runtime screenshot failed");
    };
    // Fixture-only numeric boundaries; account values below always come from the
    // actual service and retained canonical sessions, never these test inputs.
    for (const auto& [count, text] : std::vector<std::pair<quint64, QString>>{
            {0, "0"}, {9999, "9999"}, {10000, "10K"}, {10999, "10.9K"},
            {999999, "999.9K"}, {1000000, "1M"}, {1234567, "1.2M"},
            {1000000000, "1B"}, {std::numeric_limits<quint64>::max(), "18446744073.7B"}}) {
        require(desktop_assets::short_unread_count(count) == text, "Source short unread count boundary changed");
    }
    QPointer<QWidget> badge_drawer;
    bool name_elision_checked = false;
    const auto verify_drawer_badges = [&](quint64 expected_other, bool muted, const QString& frame) {
        if (!badge_drawer) {
            badge_drawer = actions.open_drawer();
        }
        require(badge_drawer && badge_drawer->isVisible(), "Actual unread account drawer disappeared");
        auto* toggle = badge_drawer->findChild<QPushButton*>("drawerAccountSwitchRow");
        auto* accounts = badge_drawer->findChild<QWidget*>("drawerAccountSwitcher");
        auto* name = badge_drawer->findChild<QLabel*>("drawerName");
        auto* status = badge_drawer->findChild<QLabel*>("drawerStatus");
        require(toggle && accounts && name && status, "Actual unread drawer header controls missing");
        if (accounts->isVisible()) {
            toggle->click();
        }
        require(wait_for([&] {
            return toggle->property("nativeUnreadCount").toULongLong() == expected_other
                && toggle->property("nativeUnreadMuted").toBool() == (expected_other && muted)
                && toggle->property("nativeUnreadVisible").toBool() == (expected_other && !muted);
        }), "Collapsed drawer did not reflect real other-account unread and mute state");
        const auto skip = toggle->property("nativeUnreadRightSkip").toInt();
        require(skip >= 42 && (expected_other && !muted ? skip > 54 : skip == 42)
            && name->geometry().right() < toggle->width() - skip
            && status->geometry().right() < toggle->width() - skip,
            "Account header name/status overlap the source unread badge reserve");
        require(!badge_drawer->isWindow() && badge_drawer->window() == actions.host->window(),
            "Unread drawer unexpectedly created a top-level popup");
        if (!name_elision_checked) {
            // Fixture-only long-name presentation, restored before any frame.
            // Counts, rules and owning sessions still use the real service.
            const auto original = name->property("drawerFullName").toString();
            const QString long_name(80, QLatin1Char('W'));
            name->setText(long_name);
            actions.refresh_unread();
            require(name->text().contains(QChar(0x2026)) && name->accessibleName() == long_name
                && name->toolTip() == long_name,
                "Elided account name lost its full accessible name or tooltip");
            name->setText(original);
            actions.refresh_unread();
            require(name->accessibleName() == original, "Restored account name kept stale accessibility text");
            name_elision_checked = true;
        }
        capture(frame + "-collapsed");
        toggle->click();
        require(accounts->isVisible() && !toggle->property("nativeUnreadVisible").toBool()
            && toggle->property("nativeUnreadRightSkip").toInt() == 42,
            "Expanded account switcher retained its collapsed unread badge");
        const auto alice = actions.runtime("u_alice");
        require(alice && actions.user() == "u_bob", "Unread drawer probe lost its actual account owners");
        QPushButton* other = nullptr;
        for (auto* row : badge_drawer->findChildren<QPushButton*>("drawerAccountRow")) {
            if (row->property("savedAccountKey").toString() == QString::fromStdString(alice->session()->key())) {
                require(!other, "The same retained account has duplicate unread drawer rows");
                other = row;
            }
        }
        require(other && other->property("nativeUnreadCount").toULongLong() == expected_other
            && other->property("nativeUnreadMuted").toBool() == (expected_other && muted)
            && other->property("nativeUnreadVisible").toBool() == (expected_other > 0),
            "Expanded account row did not retain its own authoritative unread/muted state");
        auto* add = badge_drawer->findChild<QPushButton*>("drawerAddAccountButton");
        require(add && !add->property("nativeUnreadVisible").toBool(), "Add Account received another owner's unread");
        auto* current = badge_drawer->findChild<QPushButton*>("drawerAccountCurrent");
        require(current && !current->property("nativeUnreadVisible").toBool()
            && current->property("nativeUnreadCount").toULongLong() == 0,
            "The active account row must not show an unread badge");
        capture(frame + "-expanded");
    };
    const auto close_badge_drawer = [&] {
        if (badge_drawer) {
            badge_drawer->parentWidget()->close();
            require(wait_for([&] { return !badge_drawer || !badge_drawer->isVisible(); }),
                "Actual unread drawer did not close");
            badge_drawer.clear();
        }
    };
    if (config["phase"].toString() == "restart") {
        std::unique_ptr<AdoptionDisconnectFixture> disconnect_fixture;
        if (scenario == "startup-adopt-disconnect") {
            disconnect_fixture = std::make_unique<AdoptionDisconnectFixture>();
        }
        if ((scenario == "folder-locked" || scenario == "account-windows" || scenario == "quit-drafts"
                || scenario.startsWith("account-logout")) && actions.locked()) {
            actions.unlock_fixture();
        } else {
            actions.restore();
        }
        require(wait_for([&] {
            return actions.logged_in() && (scenario == "quit-drafts" || actions.user() == "u_bob");
        }),
                "Restart did not recover the last accepted account");
        require(actions.canonical_shared() && actions.runtime(actions.user()),
                "Recovered active account did not own the canonical model");
        if (scenario == "quit-drafts") {
            require(wait_for([&] {
                const auto alice = actions.runtime("u_alice");
                const auto bob = actions.runtime("u_bob");
                return alice && bob && alice->session()->valid() && bob->session()->valid()
                    && actions.host->property("savedAccountRecoveryPending").toUInt() == 0;
            }), "Cold Quit draft check did not settle both original accounts");
            auto beta = actions.window_actions(actions.host);
            if (beta.user() != "u_bob") {
                click_window_account(beta, QString::fromStdString(actions.runtime("u_bob")->session()->key()),
                    Qt::LeftButton, Qt::NoModifier);
                require(wait_for([&] { return beta.user() == "u_bob"; }),
                        "Cold Quit draft check could not select its original Bob account");
            }
            beta.select_peer("conv_alice_bob");
            capture_window(beta.host, "runtime-quit-restarted-bob");
            require(beta.text() == "Bob immediate application Quit draft",
                    "Cold Quit recovery lost Bob's latest ordinary draft");
            const auto alice = actions.runtime("u_alice");
            click_window_account(beta, QString::fromStdString(alice->session()->key()),
                Qt::LeftButton, Qt::ControlModifier);
            require(wait_for([&] { return actions.primary_window("u_alice") != nullptr; }),
                    "Cold Quit draft account could not reopen its own primary");
            auto alpha = actions.window_actions(actions.primary_window("u_alice"));
            auto draft_view = alpha;
            if (quit_archive) {
                alpha.select_peer("conv_alice_bob");
                require(alpha.text() == archive_primary_text, "Cold Archive recovery lost the distinct primary input");
                capture_window(alpha.host, "runtime-archive-primary-retained");
                draft_view = actions.window_actions(alpha.open_archive_list());
                if (!archive_before_probe) {
                    require(draft_view.store().selected_conversation_id().empty() && draft_view.text().isEmpty(),
                            "Cold Archive copied the primary active composer");
                }
                click_chat_row(draft_view, "runtime_private_alice");
                capture_window(draft_view.host, "runtime-archive-draft-restored");
            } else {
                alpha.select_peer("runtime_private_alice");
            }
            capture_window(draft_view.host, "runtime-quit-restarted-alice");
            require(draft_view.text() == quit_alice_text,
                    "Cold Quit recovery lost Alice's latest ordinary draft");
            if (quit_reply) {
                const auto target = reply_seed_target(alpha.store());
                require(!target.isEmpty() && draft_view.composer_mode() == "Reply" && draft_view.reply_target() == target,
                        "Cold empty Reply lost its actual message target or mode");
            }
            if (archive_send) {
                require(draft_view.reply_target() == (archive_send_case == "aba" || (archive_send_cold && !archive_preserve)
                            ? reply_seed_target(alpha.store()) : QString()),
                        "Cold Archive completion changed the retained Reply target");
                require(!archive_preserve || draft_view.composer_mode().isEmpty(),
                        "Cold preservation changed primary ordinary input into another compose mode");
            }
            for (const auto& [user, peer, text] : std::vector<std::tuple<std::string, std::string, std::string>>{
                    {"u_alice", "runtime_private_alice", quit_alice_text.toStdString()},
                    {"u_bob", "conv_alice_bob", "Bob immediate application Quit draft"}}) {
                if (config["quit_reply_cloud_only"].toBool()) {
                    continue;
                }
                const auto cached = actions.cached(user);
                const auto* local = cached ? cached->local_draft(peer) : nullptr;
                require(local && local->draft.text == text
                            && (!config["quit_drafts_refused"].toBool() || local->dirty)
                            && (quit_variant != "list-failure" || !local->dirty),
                        "Cold restored ordinary input did not match its owned protected cache");
                if (quit_reply && user == "u_alice") {
                    require(local->draft.reply_to_message_id == reply_seed_target(alpha.store()).toStdString(),
                            "Protected empty Reply snapshot lost the real target");
                }
            }
            if (archive_send_cold) {
                QFile intent_file(folder.filePath("archive-outbox-intent.json"));
                require(intent_file.open(QIODevice::ReadOnly), "Original Archive intent evidence is unavailable");
                const auto original = QJsonDocument::fromJson(intent_file.readAll()).object();
                intent_file.close();
                const auto* local = alice->session()->store().local_draft("runtime_private_alice");
                require(local && local->submitted_request_id == original["request_id"].toString().toStdString()
                            && local->submitted_preserves_draft == archive_preserve,
                        "Cold Archive cache lost its explicit submitted request binding");
                const auto submitted_revision = local->revision;
                const bool submitted_dirty = local->dirty;
                QString pending_id;
                const auto* peer = conversation(alice->session()->store(), "runtime_private_alice");
                if (peer) {
                    for (const auto& message : peer->messages) {
                        const auto pending = alice->session()->store().pending_text_send("runtime_private_alice", message.message_id);
                        if (pending && pending->request_id == local->submitted_request_id) {
                            require(pending->options.clear_draft == !archive_policy_supported,
                                    "Cold Archive Retry recomputed its original draft policy");
                            pending_id = QString::fromStdString(pending->local_message_id);
                        }
                    }
                }
                require(!pending_id.isEmpty(), "Cold Archive cache lost the original pending outbox operation");
                capture_window(draft_view.host, "runtime-archive-before-cold-retry");
                draft_view.retry_outbox(pending_id);
                if (archive_send_case == "preserve-downgrade") {
                    require(wait_for([&] {
                        const auto* peer = conversation(alice->session()->store(), "runtime_private_alice");
                        return peer && std::any_of(peer->messages.begin(), peer->messages.end(), [&](const auto& message) {
                            return message.message_id == pending_id.toStdString()
                                && message.delivery_state == "failed" && message.delivery_error.starts_with("unsupported_provider");
                        });
                    }), "Downgraded provider did not refuse the original false policy");
                    const auto* unchanged = alice->session()->store().local_draft("runtime_private_alice");
                    require(unchanged && unchanged->revision == submitted_revision
                                && unchanged->dirty == submitted_dirty
                                && unchanged->submitted_request_id == original["request_id"].toString().toStdString(),
                            "Capability refusal changed the preserved input or original binding");
                    require(wait_for([&] {
                        const auto* toast = draft_view.host->findChild<QLabel*>("nativeToast");
                        const auto* opacity = toast ? qobject_cast<QGraphicsOpacityEffect*>(toast->graphicsEffect()) : nullptr;
                        return toast && toast->isVisible() && toast->text().contains("cannot keep your draft")
                            && opacity && opacity->opacity() >= 0.95;
                    }), "Capability refusal was hidden instead of explaining why the draft was kept");
                    capture_window(draft_view.host, "runtime-archive-policy-refused");
                    mark("runtime-archive-policy-release");
                    draft_view.retry_outbox(pending_id);
                }
                require(wait_for([&] {
                    const auto* current = alice->session()->store().local_draft("runtime_private_alice");
                    return current && current->draft.text == (archive_preserve ? archive_reply_text.toStdString() : "")
                        && current->draft.reply_to_message_id.empty()
                        && (archive_policy_supported ? current->revision == submitted_revision
                            && current->dirty == submitted_dirty : current->revision > submitted_revision)
                        && current->submitted_request_id.empty() && !current->dirty && alice->drafts_idle()
                        && !alice->session()->store().pending_text_send("runtime_private_alice", pending_id.toStdString())
                        && draft_view.text() == (archive_preserve ? archive_reply_text : QString())
                        && draft_view.reply_target().isEmpty() && draft_view.composer_mode().isEmpty();
                }), "Actual cold Archive Retry did not settle its consuming or preserving draft effect");
                if (archive_send_case == "preserve-downgrade") {
                    const auto* toast = draft_view.host->findChild<QLabel*>("nativeToast");
                    require(!toast || !toast->isVisible() || !toast->text().contains("cannot keep your draft"),
                            "Successful Retry left its old capability refusal visible");
                }
                capture_window(draft_view.host, "runtime-archive-send-settled");
                mark("runtime-archive-send-settled");
            }
            if (quit_entry == "last-window") {
                alpha.host->close();
            }
            mark("runtime-quit-drafts-restored");
            if (config["quit_reply_cancel"].toBool()) {
                require(quit_reply, "Cancel probe requires an actual Reply draft");
                draft_view.focus();
                auto* cancel = draft_view.host->findChild<QToolButton*>("composerReplyCancel");
                require(cancel && cancel->isVisible() && cancel->isEnabled(), "Actual Cancel Reply is unavailable");
                cancel->click();
                require(draft_view.composer_mode().isEmpty() && draft_view.reply_target().isEmpty()
                            && draft_view.text() == quit_alice_text,
                        "Cancel Reply changed the input or retained its target");
                require(wait_for([&] {
                    const auto* local = alice->session()->store().local_draft("runtime_private_alice");
                    return local && !local->dirty && local->draft.reply_to_message_id.empty() && alice->drafts_idle();
                }), "Actual Cancel Reply did not settle its clear intent");
                const auto cloud = draft_view.client()->list_drafts();
                require(cloud.ok && std::none_of(cloud.drafts.begin(), cloud.drafts.end(), [](const auto& draft) {
                    return draft.conversation_id == "runtime_private_alice";
                }), "Actual Cancel Reply kept a blank server draft");
                capture_window(draft_view.host, "runtime-empty-reply-cancelled");
                mark("runtime-empty-reply-cancelled");
            }
            const auto quit = resolve_quit(beta.host);
            actions.host->setProperty("retainedWorkflowOwnsQuit", true);
            quit();
            return;
        }
        if (scenario == "account-windows") {
            require(wait_for([&] {
                const auto alice = actions.runtime("u_alice");
                return alice && alice->session()->valid()
                    && actions.host->property("savedAccountRecoveryPending").toUInt() == 0;
            }), "Cold account-window check did not settle both original credentials");
            require(actions.primary_count() == 1, "Unimplemented automatic window restoration was mistaken for reuse");
            auto beta = actions.window_actions(actions.host);
            beta.select_peer("conv_alice_bob");
            require(beta.text() == "Bob newer window draft", "Cold primary lost its latest durable Bob draft");
            const auto alice = actions.runtime("u_alice");
            click_window_account(beta, QString::fromStdString(alice->session()->key()),
                Qt::LeftButton, Qt::ControlModifier);
            require(wait_for([&] { return actions.primary_window("u_alice") != nullptr; }),
                    "Cold retained account could not be manually reopened in its own primary");
            auto alpha = actions.window_actions(actions.primary_window("u_alice"));
            alpha.select_peer("runtime_private_alice");
            require(alpha.user() == "u_alice" && beta.user() == "u_bob"
                        && alpha.canonical_shared() && beta.canonical_shared()
                        && alpha.text() == "Alice newest handoff draft" && actions.primary_count() == 2,
                    "Cold account primaries lost independent ownership, latest draft or canonical bindings");
            require(!conversation(beta.store(), "runtime_private_alice"), "Cold private Alice history leaked to Bob");
            capture_window(alpha.host, "runtime-windows-restarted-alice");
            capture_window(beta.host, "runtime-windows-restarted-bob");
            window_report("restart");
            return;
        }
        if (scenario.startsWith("account-logout")) {
            if (abrupt_locked_restart) {
                require(wait_for([&] {
                    return actions.host->property("savedAccountRecoveryPending").toUInt() == 0;
                }), "Abrupt locked restart did not settle expired saved credential recovery");
                require(!actions.locked(), "Abrupt restart catalogue inspected before actual UI unlock");
                auto key = unlock_local_passcode(
                    QSettings().value("security/localCacheKeyRecord").toByteArray(), QStringLiteral("Owned-runtime-154"));
                require(!key.isEmpty(), "Declared passcode fixture could not open its protected catalogue key");
                QString error;
                const auto saved = AccountRegistry(folder.filePath("accounts.dat")).load(key, error);
                clear_local_passcode_key(key);
                require(saved && saved->accounts.size() == 1 && saved->accounts.front().user_id == "u_bob"
                            && saved->accounts.front().session_id == actions.client()->session_id(),
                        "Abrupt locked restart did not durably prune only the expired saved credential");
            }
            require(!actions.runtime("u_alice"), "Cold restart restored a logged-out account");
            auto* drawer = actions.open_drawer();
            require(drawer && wait_for([&] { return drawer->x() == 0; }), "Cold logout drawer missing");
            require(drawer->findChildren<QPushButton*>("drawerAccountRow").empty(),
                    "Cold logout retained another saved account row");
            drawer->parentWidget()->close();
            actions.select_peer("conv_alice_bob");
            require(actions.text() == "Bob current draft before inactive logout",
                    "Cold inactive logout lost the remaining account's durable draft");
            capture("runtime-inactive-logout-restarted");
            if (account_windows) {
                window_report("restart");
            }
            return;
        }
        if (disconnect_fixture) {
            const auto bob = actions.client();
            require(wait_for([&] { return QFile::exists(folder.filePath("runtime-adoption-drafts-held")); }),
                    "Saved account draft response did not reach the owned adoption barrier");
            actions.select_peer("conv_alice_bob");
            actions.set_text("Runtime buffered adoption disconnect");
            actions.send();
            require(wait_for([&] { return QFile::exists(folder.filePath("runtime-adoption-message-persisted")); }),
                    "Actual UI send did not persist or enqueue the buffered inactive push");
            mark("runtime-adoption-drafts-release");
            require(wait_for([&] {
                return disconnect_fixture->disconnected
                    && actions.host->property("savedAccountRecoveryPending").toUInt() == 0;
            }), "Owned socket loss did not reach saved account adoption completion");
            require(actions.user() == "u_bob" && actions.client() == bob && actions.canonical_shared(),
                    "Inactive adoption socket loss changed the current desktop account");
            auto key = restore_local_cache_key(QSettings().value("security/localCacheKeyRecord").toByteArray());
            QString error;
            const auto saved = AccountRegistry(folder.filePath("accounts.dat")).load(key, error);
            clear_local_passcode_key(key);
            require(saved && saved->accounts.size() == 2,
                    "Transient adoption socket loss removed a valid saved credential");
            const auto alice = std::find_if(saved->accounts.begin(), saved->accounts.end(), [](const auto& account) {
                return account.user_id == "u_alice";
            });
            require(alice != saved->accounts.end(), "Saved Alice credential disappeared after transport loss");
            click_saved_account(actions, saved_account_key(*alice));
            require(wait_for([&] { return actions.logged_in() && actions.user() == "u_alice"; }),
                    "Valid saved credential could not recover after adoption socket loss");
            require(actions.client() != disconnect_fixture->disconnected
                        && actions.client()->session_id() == alice->session_id && actions.canonical_shared(),
                    "Adoption retry replaced the saved credential or reused its disconnected provider");
            capture("runtime-adoption-recovered-alice");
            const auto bob_runtime = actions.runtime("u_bob");
            require(bool(bob_runtime), "Unrelated Bob runtime disappeared during adoption retry");
            click_saved_account(actions, QString::fromStdString(bob_runtime->session()->key()));
            require(wait_for([&] { return actions.user() == "u_bob" && actions.client() == bob; }),
                    "Returning after transport recovery did not reuse the original Bob provider");
            capture("runtime-restarted-bob");
            return;
        }
        require(wait_for([&] { return QFile::exists(folder.filePath("runtime-startup-resume-held")); }),
                "Actual inactive saved resume did not reach the owned response barrier");
        auto* drawer = actions.open_drawer();
        require(drawer && wait_for([&] { return drawer->x() == 0; }), "Startup drawer did not open");
        QPushButton* inactive = nullptr;
        QPushButton* current = drawer->findChild<QPushButton*>("drawerAccountCurrent");
        for (auto* row : drawer->findChildren<QPushButton*>("drawerAccountRow")) {
            if (!row->property("savedAccountKey").toString().isEmpty()) inactive = row;
        }
        require(inactive && current, "Startup saved/current account rows are missing");
        inactive->click();
        require(actions.host->property("accountRecoveryWorking").toBool() && actions.user() == "u_bob",
                "Selecting a pending recovery did not retain the original account");
        // Return to the actual current-account row while the saved resume is held.
        drawer = actions.open_drawer();
        require(drawer && wait_for([&] { return drawer->x() == 0; }), "Current-account drawer did not reopen");
        current = drawer->findChild<QPushButton*>("drawerAccountCurrent");
        require(current, "Current-account cancel row missing");
        current->click();
        mark("runtime-startup-resume-release");
        require(!actions.host->property("accountRecoveryWorking").toBool(),
                "Current-account selection did not cancel pending foreground activation");
        require(wait_for([&] {
            const auto alice = actions.runtime("u_alice");
            return alice && alice->session()->valid()
                && actions.host->property("savedAccountRecoveryPending").toUInt() == 0;
        }), "Unvisited saved account was not restored in the background");
        const auto alice = actions.runtime("u_alice");
        const auto bob = actions.client();
        const auto* before = conversation(alice->session()->store(), "conv_alice_bob");
        require(before, "Unvisited account did not receive its own authorized synchronization");
        if (scenario.startsWith("preferences")) {
            const auto expected = config["preference_versions"].toObject();
            for (const auto& user : {std::string("u_alice"), std::string("u_bob")}) {
                const auto runtime = actions.runtime(user);
                const auto* peer = runtime ? conversation(runtime->session()->store(), "conv_alice_bob") : nullptr;
                require(peer && peer->preference_version == expected[QString::fromStdString(user)].toInt(),
                        "Restarted accepted account lost its durable preference watermark");
            }
        }
        if (scenario.startsWith("unread-mark")) {
            for (const auto& value : config["unread_mark_states"].toArray()) {
                const auto expected = value.toObject();
                const auto runtime = actions.runtime(expected["user_id"].toString().toStdString());
                const auto* peer = runtime ? conversation(runtime->session()->store(),
                    expected["conversation_id"].toString().toStdString()) : nullptr;
                require(peer && peer->unread_mark == expected["unread_mark"].toBool()
                            && peer->preference_version == expected["preference_version"].toInt(),
                        "Cold recovery lost an accepted account's durable manual unread state");
            }
        }
        if (scenario == "badge-policy") {
            require(wait_for([&] {
                const auto* rules = alice->session()->notification_rules();
                return rules && !rules->categories.at("private") && actions.unread_muted();
            }), "Cold unvisited account did not reload its durable category policy for Root badge");
            QSettings().setValue("notifications/Include muted chats in unread count", false);
            actions.refresh_unread();
            require(actions.unread_count() == 0, "Cold recovered muted category survived Root exclusion");
            QSettings().setValue("notifications/Include muted chats in unread count", true);
            actions.refresh_unread();
            capture("runtime-policy-restarted-bob");
        }
        const auto unread = before->unread_count;
        actions.select_peer("conv_alice_bob");
        const auto badge_before = actions.unread_count();
        actions.set_text("Runtime startup unseen Alice message");
        actions.send();
        require(wait_for([&] {
            const auto* peer = conversation(alice->session()->store(), "conv_alice_bob");
            return peer && peer->unread_count == unread + 1
                && std::any_of(peer->messages.begin(), peer->messages.end(), [](const auto& message) {
                    return message.text == "Runtime startup unseen Alice message" && message.sender_user_id == "u_bob";
                });
        }), "Unvisited saved account missed its actual incoming push or unread increment");
        require(actions.unread_count() == badge_before + 1,
                "Recovered inactive unread did not contribute once to the account badge");
        require(actions.user() == "u_bob" && actions.client() == bob && actions.canonical_shared()
                    && !alice->session()->store().selected_read_active(),
                "Background recovery or incoming push changed the selected desktop account");
        if (scenario.startsWith("mute-")) {
            const auto expected = config["mute_state"].toObject();
            const auto* peer = conversation(alice->session()->store(), "runtime_private_alice");
            require(peer && peer->muted_until_ms == expected["muted_until_ms"].toVariant().toLongLong()
                && peer->preference_version == expected["preference_version"].toInt(),
                "Cold saved account lost its durable clicked-peer mute state");
            const auto rules = alice->session()->provider()->notification_rules();
            require(rules.ok && rules.revision == expected["notification_revision"].toInt()
                && rules.conversation_sound_enabled("runtime_private_alice", "groups") == expected["sound_enabled"].toBool(),
                "Cold saved account lost its durable clicked-peer sound rule");
            require(actions.user() == "u_bob" && actions.client() == bob,
                "Private mute/sound reload changed the active unrelated account");
        }
        if (scenario.startsWith("folder-")) {
            const auto expected = config["folder_state"].toObject();
            const auto rows = expected["folders"].toArray();
            require(rows.size() == 1, "Owned cold folder expectation is missing");
            const auto saved = rows[0].toObject();
            click_saved_account(actions, QString::fromStdString(alice->session()->key()));
            require(wait_for([&] {
                const auto state = actions.folder_state();
                return actions.user() == "u_alice" && state && state->revision == expected["revision"].toInt()
                    && state->folders.size() == 1;
            }), "Cold saved account did not reload its authoritative folder revision");
            const auto value = actions.folder_state()->folders.front();
            const auto strings = [](const std::vector<std::string>& values) {
                QJsonArray result;
                for (const auto& item : values) {
                    result.push_back(QString::fromStdString(item));
                }
                return result;
            };
            require(QString::fromStdString(value.id) == saved["folder_id"].toString()
                && QString::fromStdString(value.name) == saved["name"].toString()
                && strings(value.included) == saved["included_conversation_ids"].toArray()
                && strings(value.excluded) == saved["excluded_conversation_ids"].toArray(),
                "Cold saved account lost durable folder members or reused stale metadata");
            capture("runtime-folder-restarted-alice");
            const auto bob_runtime = actions.runtime("u_bob");
            require(bool(bob_runtime), "Cold folder check lost the unrelated account");
            click_saved_account(actions, QString::fromStdString(bob_runtime->session()->key()));
            require(wait_for([&] { return actions.user() == "u_bob" && actions.client() == bob; }),
                    "Cold folder check did not return the same unrelated provider");
        }
        capture("runtime-restarted-bob");
        return;
    }
    actions.primary_sign_in();
    require(wait_for([&] { return actions.logged_in() && actions.user() == "u_alice"; }),
            "Primary runtime did not authenticate");
    auto alice = actions.runtime("u_alice");
    require(alice && actions.canonical_shared(), "Primary canonical account runtime missing");
    const auto alice_provider = actions.client();
    const auto alice_session = alice_provider->session_id();
    actions.select_peer("runtime_private_alice");
    actions.set_text("Alice private retained draft");
    if (config["legacy_archive_clean"].toBool()) {
        require(wait_for([&] {
            const auto* local = alice->session()->store().local_draft("runtime_private_alice");
            return local && !local->dirty && local->draft.text == "Alice private retained draft"
                && local->submitted_request_id.empty() && alice->drafts_idle();
        }), "Real primary draft acknowledgement did not precede the legacy Archive send");
        const auto* local = alice->session()->store().local_draft("runtime_private_alice");
        QSaveFile proof(folder.filePath("legacy-archive-primary-before-send.json"));
        const auto bytes = QJsonDocument(QJsonObject{
            {"text", QString::fromStdString(local->draft.text)}, {"dirty", local->dirty},
            {"revision", static_cast<qint64>(local->revision)},
            {"submitted_request_id", QString::fromStdString(local->submitted_request_id)}}).toJson();
        require(proof.open(QIODevice::WriteOnly) && proof.write(bytes) == bytes.size() && proof.commit(),
                "Legacy primary draft acknowledgement evidence could not commit");
    }
    capture("runtime-alice-draft");
    if (old_send) {
        mark("runtime-old-send-arm");
        if (scenario.startsWith("archive-old-send")) {
            actions.send_from_archive("runtime_private_alice", old_send_text);
        } else {
            actions.set_text(old_send_text);
            actions.send();
        }
        require(wait_for([&] { return QFile::exists(folder.filePath("runtime-old-send-entered")); }),
                "Actual private send did not reach the real persisted response barrier");
        if (scenario == "old-send-newer-draft") {
            actions.set_text("Alice newer draft during in-flight send");
        }
    }

    add_bob(actions);
    require(wait_for([&] { return actions.logged_in() && actions.user() == "u_bob"; }),
            "Secondary account did not activate");
    if (old_send) {
        // Release before screenshot encoding, keeping the SDK deadline unchanged.
        mark("runtime-old-send-release");
    }
    auto bob = actions.runtime("u_bob");
    const auto bob_provider = actions.client();
    const auto bob_session = bob_provider->session_id();
    require(bob && actions.runtime("u_alice") == alice && alice->session()->valid()
                && alice_provider != bob_provider && actions.canonical_shared(),
            "Adding an account retired the previous live provider or canonical model");
    require(!conversation(actions.store(), "runtime_private_alice"), "Private Alice peer leaked into Bob");
    if (scenario == "media-draft-policy" || scenario == "media-draft-policy-legacy"
            || scenario == "media-draft-policy-cache-failure"
            || scenario == "media-draft-policy-legacy-cache-failure") {
        const bool supported = !scenario.contains("legacy");
        actions.select_peer("conv_alice_bob");
        actions.set_text("Bob media isolation draft");
        require(wait_for([&] { return bob->drafts_idle(); }), "Bob media draft did not settle");
        click_saved_account(actions, QString::fromStdString(alice->session()->key()));
        require(wait_for([&] { return actions.user() == "u_alice"; }), "Media owner did not activate");
        actions.select_peer("runtime_private_alice");
        auto view = actions.window_actions(actions.host);
        if (supported) {
            require(wait_for([&] { return view.media_draft_policy_supported(); }),
                    "Media policy capability did not reach the exact active owner");
        } else {
            require(!view.media_draft_policy_supported(), "Legacy account advertised media policy");
        }
        actions.set_text("Native media Reply seed");
        actions.send();
        std::string target;
        require(wait_for([&] {
            const auto* peer = conversation(alice->session()->store(), "runtime_private_alice");
            for (const auto& message : peer->messages) {
                if (message.text == "Native media Reply seed" && !message.message_id.starts_with("local_")) {
                    target = message.message_id;
                }
            }
            return !target.empty();
        }), "Media Reply seed did not reach the real service");
        view.reply(QString::fromStdString(target));
        actions.set_text("Native media caption");
        QPointer<QDialog> page = view.prepare_media_fixture();
        require(page && page->isVisible(), "Real file confirmation did not open");
        actions.set_text("Native media retained draft");
        const auto confirmed = [&](const std::string& text) {
            const auto* local = alice->session()->store().local_draft("runtime_private_alice");
            return local && !local->dirty && local->draft.text == text
                && local->draft.reply_to_message_id == target && alice->drafts_idle();
        };
        require(wait_for([&] { return confirmed("Native media retained draft"); }),
                "Independent retained Reply draft was not confirmed before media Send");
        const QPointer<QTextEdit> caption = page->findChild<QTextEdit*>("sendFileCaption");
        require(caption, "Actual file confirmation caption editor is missing");
        const auto caption_visible = [&] {
            if (!caption || !caption->isVisible()) {
                return false;
            }
            const auto caret = caption->cursorRect();
            return caption->viewport()->rect().contains(caret)
                && QRegion(caret).subtracted(caption->viewport()->visibleRegion()).isEmpty()
                && caption->fontMetrics().height() <= caption->viewport()->height();
        };
        const bool initially_visible = caption_visible();
        QElapsedTimer caption_timer;
        caption_timer.start();
        const bool caption_ready = wait_for(caption_visible);
        require(caption, "Actual file confirmation caption disappeared before inspection");
        QSaveFile caption_proof(folder.filePath("runtime-media-caption-geometry.json"));
        const auto caption_bytes = QJsonDocument(QJsonObject{
            {"initially_visible", initially_visible}, {"fully_visible", caption_ready},
            {"wait_ms", caption_timer.elapsed()}, {"field_height", caption->parentWidget()->height()},
            {"field_parent_height", caption->parentWidget()->parentWidget()->height()},
            {"field_parent_hint", caption->parentWidget()->parentWidget()->sizeHint().height()},
            {"field_parent_minimum", caption->parentWidget()->parentWidget()->minimumHeight()},
            {"field_parent_minimum_hint", caption->parentWidget()->parentWidget()->minimumSizeHint().height()},
            {"dialog_height", page->height()}, {"dialog_hint", page->sizeHint().height()},
            {"dialog_minimum", page->minimumHeight()}, {"dialog_maximum", page->maximumHeight()},
            {"dialog_layout_hint", page->layout()->sizeHint().height()},
            {"editor_height", caption->height()}, {"viewport_height", caption->viewport()->height()},
            {"viewport_y", caption->viewport()->y()},
            {"visible_height", caption->viewport()->visibleRegion().boundingRect().height()},
            {"document_height", caption->document()->size().height()},
            {"font_height", caption->fontMetrics().height()},
            {"caret_y", caption->cursorRect().y()}, {"caret_height", caption->cursorRect().height()},
            {"vertical_scroll_maximum", caption->verticalScrollBar()->maximum()},
            {"device_pixel_ratio", caption->devicePixelRatioF()}}).toJson();
        require(caption_proof.open(QIODevice::WriteOnly)
                    && caption_proof.write(caption_bytes) == caption_bytes.size() && caption_proof.commit(),
                "Actual caption geometry proof could not commit");
        capture_window(page, "runtime-media-file-confirmation");
        require(caption_ready && caption->toPlainText() == "Native media caption",
                "Actual file confirmation clips the caption text or caret");
        auto* send = page->findChild<QAbstractButton*>("sendFilesSend");
        require(send && send->isEnabled(), "File confirmation has no enabled actual Send button");
        if (scenario.endsWith("cache-failure")) {
            const auto cache = QString::fromStdString(alice->view.cache_file);
            const auto backup = cache + ".media-admission-fixture-backup";
            const auto owned_root = QDir::cleanPath(folder.absolutePath()) + '/';
            require(QDir::cleanPath(QFileInfo(cache).absoluteFilePath()).startsWith(owned_root, Qt::CaseInsensitive)
                        && QFileInfo(cache).isFile() && !QFileInfo::exists(backup),
                    "Media cache denial is outside fresh owned evidence");
            require(QFile::rename(cache, backup), "Media admission cache backup failed");
            const auto restore = [&] {
                if (QFileInfo(cache).isDir()) {
                    (void)QDir().rmdir(cache);
                }
                if (QFileInfo::exists(backup)) {
                    (void)QFile::rename(backup, cache);
                }
            };
            const auto restore_guard = qScopeGuard(restore);
            QFile saved(backup);
            require(saved.open(QIODevice::ReadOnly), "Media cache backup could not be read");
            const auto protected_bytes = saved.readAll();
            saved.close();
            require(QDir().mkdir(cache), "Media cache denial directory could not be created");
            send->click();
            require(page && page->isVisible() && send->isEnabled(),
                    "Failed media cache save closed the actual file sheet or disabled Send");
            require(caption && caption->toPlainText() == "Native media caption"
                        && view.text() == "Native media retained draft"
                        && view.reply_target() == QString::fromStdString(target) && view.canonical_shared(),
                    "Media cache refusal lost caption/Reply/input or detached the shared account");
            const auto* unchanged_peer = conversation(alice->session()->store(), "runtime_private_alice");
            require(unchanged_peer && std::none_of(unchanged_peer->messages.begin(), unchanged_peer->messages.end(),
                [](const auto& message) { return !message.deleted && message.filename == "draft-policy.txt"; }),
                "Refused media admission left an active local attachment row");
            auto* history = actions.host->findChild<BubbleListView*>("chatMessages");
            require(history && history->isVisible() && history->model(),
                    "Actual media refusal history is unavailable");
            int retired = 0;
            for (const auto& message : unchanged_peer->messages) {
                if (message.filename != "draft-policy.txt" || !message.deleted) {
                    continue;
                }
                ++retired;
                require(message.message_id.starts_with("local_") && !message.send_media_clear_draft.has_value(),
                        "Refused local media retained active policy metadata");
                for (int row = 0; row < history->model()->rowCount(); ++row) {
                    require(history->model()->index(row, 0).data(BubbleMessageModel::MessageIdRole).toString()
                                != QString::fromStdString(message.message_id),
                            "Refused media left a visible attachment row");
                }
            }
            require(retired == 1, "Media cache refusal did not retire exactly its new local row");
            require(saved.open(QIODevice::ReadOnly) && saved.readAll() == protected_bytes,
                    "Media refusal changed the protected cache backup");
            saved.close();
            auto* toast = actions.host->findChild<QLabel*>("nativeToast");
            QElapsedTimer feedback_timer;
            feedback_timer.start();
            require(wait_for([&] {
                return feedback_timer.elapsed() >= 240 && toast && toast->isVisible()
                    && toast->text().contains("local storage");
            }), "Media cache refusal has no visible local-storage feedback");
            capture_window(actions.host, "runtime-media-cache-refused");
            require(!QFile::exists(folder.filePath("runtime-media-init-entered")),
                    "Media cache refusal started a transport upload");
            mark("runtime-media-cache-refused");
            restore();
            require(QFileInfo(cache).isFile() && !QFileInfo::exists(backup),
                    "Media cache fault did not restore original owned storage");
        }
        send->click();
        require(wait_for([&] { return QFile::exists(folder.filePath("runtime-media-init-entered")); }),
                "Actual media Send did not reach the declared upload-init timing barrier");
        const auto* peer = conversation(alice->session()->store(), "runtime_private_alice");
        const chat::Message* pending = nullptr;
        for (const auto& message : peer->messages) {
            if (!message.deleted && message.filename == "draft-policy.txt" && message.delivery_state == "pending") {
                require(!pending, "Media Send created duplicate pending rows");
                pending = &message;
            }
        }
        require(pending && pending->send_media_clear_draft == (supported ? std::optional<bool>{false} : std::nullopt)
                    && pending->reply_to_message_id == target,
                "Actual pending media lost frozen policy or Reply intent");
        const auto media_intent = alice->session()->store().pending_attachment_send(
            "runtime_private_alice", pending->message_id);
        require(media_intent.has_value() == supported, "Accepted media capability did not select its recovery contract");
        if (media_intent) {
            auto key = restore_local_cache_key(QSettings().value("security/localCacheKeyRecord").toByteArray());
            const auto body = read_prepared_attachment_body(QString::fromStdString(alice->view.cache_file),
                alice->session()->store().account_scope(), *media_intent, key);
            clear_local_passcode_key(key);
            require(body && *body == "Owned media draft policy bytes", "Actual pending media body was not sealed durably");
        }
        const auto cached_store = [&] {
            QFile cache(QString::fromStdString(alice->view.cache_file));
            require(cache.open(QIODevice::ReadOnly), "Actual protected media cache is missing");
            auto key = restore_local_cache_key(QSettings().value("security/localCacheKeyRecord").toByteArray());
            require(!key.isEmpty(), "Owned media cache key is unavailable");
            const auto plaintext = open_local_cache(cache.readAll(), key);
            clear_local_passcode_key(key);
            require(plaintext.has_value(), "Actual media cache was not protected with its owner key");
            chat::ChatStore cached;
            cached.set_account_scope(alice->session()->store().account_scope());
            cached.set_current_user("u_alice");
            std::istringstream input(plaintext->toStdString());
            require(cached.load_from_stream(input), "Actual protected media cache failed its strict Core decoder");
            return cached;
        };
        const auto before_cache = cached_store();
        const auto* cached_peer = conversation(before_cache, "runtime_private_alice");
        require(cached_peer && std::any_of(cached_peer->messages.begin(), cached_peer->messages.end(), [&](const auto& message) {
            return message.message_id == pending->message_id && message.send_media_clear_draft == pending->send_media_clear_draft
                && message.reply_to_message_id == target;
        }), "Actual protected pending cache lost the original media policy or Reply");
        actions.set_text("Native newer draft during media upload");
        if (media_intent) {
            click_saved_account(actions, QString::fromStdString(bob->session()->key()));
            require(wait_for([&] { return actions.user() == "u_bob"; }), "Pending media could not retain its inactive owner");
            require(actions.text() == "Bob media isolation draft", "Pending media changed the other account input");
        }
        mark("runtime-media-init-release");
        require(wait_for([&] {
            const auto* current = conversation(alice->session()->store(), "runtime_private_alice");
            return std::any_of(current->messages.begin(), current->messages.end(), [&](const auto& message) {
                return !message.deleted && message.filename == "draft-policy.txt" && !message.message_id.starts_with("local_")
                    && message.attachment_id != "pending" && !message.send_media_clear_draft.has_value()
                    && message.reply_to_message_id == target;
            }) && confirmed("Native newer draft during media upload");
        }), "Media did not settle its original Reply while preserving the newer composer draft");
        if (media_intent) {
            click_saved_account(actions, QString::fromStdString(alice->session()->key()));
            require(wait_for([&] { return actions.user() == "u_alice"; }), "Settled media owner could not reactivate");
            auto key = restore_local_cache_key(QSettings().value("security/localCacheKeyRecord").toByteArray());
            const auto body = read_prepared_attachment_body(QString::fromStdString(alice->view.cache_file),
                alice->session()->store().account_scope(), *media_intent, key);
            clear_local_passcode_key(key);
            require(!body, "Durable inactive media settlement retained its prepared body");
        }
        require(actions.text() == "Native newer draft during media upload" && view.reply_target().toStdString() == target,
                "Media completion changed newer Reply input");
        const auto after_cache = cached_store();
        const auto* settled_peer = conversation(after_cache, "runtime_private_alice");
        require(settled_peer && std::count_if(settled_peer->messages.begin(), settled_peer->messages.end(), [](const auto& message) {
            return !message.deleted && message.filename == "draft-policy.txt";
        }) == 1 && std::any_of(settled_peer->messages.begin(), settled_peer->messages.end(), [&](const auto& message) {
            return !message.deleted && message.filename == "draft-policy.txt" && !message.message_id.starts_with("local_")
                && !message.send_media_clear_draft.has_value() && message.reply_to_message_id == target;
        }), "Protected media settlement retained stale local intent or duplicate attachment rows");
        capture("runtime-media-settled");
        click_saved_account(actions, QString::fromStdString(bob->session()->key()));
        require(wait_for([&] { return actions.user() == "u_bob"; }), "Media isolation could not reopen Bob");
        actions.select_peer("conv_alice_bob");
        require(actions.text() == "Bob media isolation draft", "Media completion changed another account draft");
        capture("runtime-media-bob-retained");
        mark("runtime-media-complete");
        return;
    }
    const auto* before = conversation(alice->session()->store(), "conv_alice_bob");
    require(before, "Inactive Alice shared conversation missing");
    const auto unread = before->unread_count;
    actions.select_peer("conv_alice_bob");
    if (scenario.startsWith("auto-read")) {
        std::string seed;
        for (const auto& message : conversation(bob->session()->store(), "conv_alice_bob")->messages) {
            if (!message.scheduled && !message.deleted && message.sender_user_id == "u_alice") {
                seed = message.message_id;
            }
        }
        require(!seed.empty(), "The automatic-read baseline has no incoming Bob message");
        actions.focus();
        actions.select_peer("conv_alice_bob");
        require(wait_for([&] {
            return actions.host->isActiveWindow() && bob->reads_idle()
                && read_marker(bob, "conv_alice_bob") == seed;
        }), "Actually visible Bob history did not reach its real automatic read acknowledgement");
    }
    if (scenario == "badge" || scenario == "badge-policy") {
        const auto* selected = conversation(actions.store(), "conv_alice_bob");
        require(selected && !selected->last_message_id.empty(), "Badge setup has no canonical Bob read target");
        const auto target = selected->last_message_id;
        actions.mark_read("conv_alice_bob", QString::fromStdString(target));
        require(wait_for([&] {
            const auto* current = conversation(actions.store(), "conv_alice_bob");
            return current && current->unread_count == 0
                && std::any_of(current->read_markers.begin(), current->read_markers.end(), [&](const auto& marker) {
                    return marker.user_id == "u_bob" && marker.last_read_message_id == target;
                });
        }), "Actual desktop command did not establish the service-backed Bob badge baseline");
    }
    const auto badge_before = actions.unread_count();
    if (scenario == "badge" || scenario == "badge-policy") {
        verify_drawer_badges(unread, scenario == "badge-policy", "runtime-drawer-before-push");
    }
    actions.set_text("Runtime native Bob message");
    actions.send();
    require(wait_for([&] {
        const auto* peer = conversation(alice->session()->store(), "conv_alice_bob");
        if (!peer || peer->unread_count != unread + 1) {
            return false;
        }
        for (const auto& message : peer->messages) {
            if (message.text == "Runtime native Bob message" && message.sender_user_id == "u_bob") {
                return true;
            }
        }
        return false;
    }), "Inactive canonical account did not receive the real push and unread increment");
    require(actions.unread_count() == badge_before + 1,
            "Inactive incoming message did not contribute exactly once to the real account badge");
    if (account_windows) {
        auto beta = actions.window_actions(actions.host);
        const auto alice_key = QString::fromStdString(alice->session()->key());
        const auto bob_key = QString::fromStdString(bob->session()->key());
        click_window_account(beta, alice_key, Qt::LeftButton, Qt::ControlModifier);
        require(wait_for([&] { return actions.primary_window("u_alice") != nullptr; }),
                "Actual Ctrl account selection did not open a separate primary");
        separate_account = actions.primary_window("u_alice");
        auto alpha = actions.window_actions(separate_account);
        require(actions.primary_count() == 2 && alpha.host != beta.host && beta.registered() && alpha.registered()
                    && beta.client() == bob_provider && alpha.client() == alice_provider
                    && beta.user() == "u_bob" && alpha.user() == "u_alice"
                    && alpha.canonical_shared() && beta.canonical_shared(),
                "Separate primary duplicated, rebound or replaced an accepted account owner");
        require(!conversation(beta.store(), "runtime_private_alice")
                    && !alpha.has_local_key() && beta.has_local_key(),
                "Separate account inherited foreign private data or a copied protection key");
        actions.flag_menu(alpha.host, "runtime_private_alice", "Archive chat");
        require(wait_for([&] {
            const auto* peer = conversation(alice->session()->store(), "runtime_private_alice");
            return peer && peer->archived;
        }), "Separate primary did not archive its own authorized private peer");
        if (quit_archive) {
            alpha.select_peer("conv_alice_bob");
            alpha.set_text(archive_primary_text);
            actions.flag_menu(alpha.host, "conv_alice_bob", "Archive chat");
            require(wait_for([&] {
                const auto* peer = conversation(alice->session()->store(), "conv_alice_bob");
                return peer && peer->archived;
            }), "Primary peer did not enter the real Archive list before the route probe");
            separate_archive = alpha.open_archive_list();
        } else {
            separate_archive = alpha.open_archive_peer("runtime_private_alice");
        }
        auto archive = actions.window_actions(separate_archive);
        require(archive.user() == "u_alice" && archive.client() == alice_provider && archive.canonical_shared()
                    && !archive.has_local_key() && !archive.registered() && actions.primary_count() == 2,
                "Separate primary's archive borrowed another account or became a primary");
        if (quit_archive) {
            capture_window(archive.host, "runtime-archive-initial");
            if (!archive_before_probe) {
                require(archive.store().selected_conversation_id().empty() && archive.text().isEmpty(),
                        "New Archive copied the primary active composer");
            }
            click_chat_row(archive, "runtime_private_alice");
            require(archive.store().selected_conversation_id() == "runtime_private_alice",
                    "Actual Archive row did not open its unique peer");
        }
        capture_window(alpha.host, "runtime-windows-alice");
        capture_window(archive.host, "runtime-windows-alice-archive");
        capture_window(beta.host, "runtime-windows-bob");
        beta.focus();
        if (scenario == "quit-drafts") {
            auto draft_view = quit_archive ? archive : alpha;
            if (quit_reply || quit_archive) {
                draft_view.focus();
                draft_view.set_text(QString::fromStdString(draft_seed_text));
                draft_view.send();
                require(wait_for([&] { return !reply_seed_target(alpha.store()).isEmpty(); }),
                        "Real empty Reply seed message did not settle");
                if (quit_reply) {
                    draft_view.set_text("Temporary input before empty Reply");
                    draft_view.reply(reply_seed_target(alpha.store()));
                    require(draft_view.composer_mode() == "Reply"
                                && draft_view.reply_target() == reply_seed_target(alpha.store()),
                            "Actual message menu did not select the empty Reply target");
                }
            }
            if (quit_archive && !archive_before_probe) {
                draft_view.set_text("Archive routing retained input");
                const auto* local = alice->session()->store().local_draft("runtime_private_alice");
                require(local, "Unique Archive input did not enter canonical local data");
                const auto revision = local->revision;
                const auto bob_text = beta.text();
                click_chat_row(draft_view, "conv_alice_bob");
                require(wait_for([&] { return alpha.host->isActiveWindow(); })
                            && draft_view.store().selected_conversation_id() == "runtime_private_alice"
                            && draft_view.text() == "Archive routing retained input"
                            && alpha.text() == archive_primary_text && beta.text() == bob_text
                            && alice->session()->store().local_draft("runtime_private_alice")->revision == revision,
                        "Archive same-peer row did not reuse its exact primary without changing source input");
                alpha.navigate_anchor("runtime_private_alice", reply_seed_target(alpha.store()));
                require(wait_for([&] { return draft_view.host->isActiveWindow(); })
                            && alpha.store().selected_conversation_id() == "conv_alice_bob"
                            && alpha.text() == archive_primary_text && draft_view.text() == "Archive routing retained input"
                            && alice->session()->store().local_draft("runtime_private_alice")->revision == revision,
                        "Primary message anchor did not route to the existing Archive presenter");
                capture_window(alpha.host, "runtime-archive-routing-primary");
                capture_window(draft_view.host, "runtime-archive-routing-source");
                mark("runtime-archive-routing-verified");
            }
            if (archive_send) {
                const auto target = reply_seed_target(alpha.store());
                draft_view.reply(target);
                draft_view.set_text(archive_reply_text);
                require(draft_view.composer_mode() == "Reply" && draft_view.reply_target() == target
                            && draft_view.reply_actions_enabled(),
                        "Actual Archive Reply controls were not ready before Send");
                if (archive_preserve) {
                    if (archive_policy_supported) {
                        require(wait_for([&] { return alpha.text_draft_policy_supported(); }),
                                "Real account draft policy capability did not reach the exact primary cache");
                    } else {
                        require(!alpha.text_draft_policy_supported(),
                                "Legacy preserving fixture unexpectedly advertised new draft policy");
                    }
                    // Declared legacy overlap only. Normal navigation must
                    // continue to reuse the existing presenter instead.
                    alpha.select_peer("runtime_private_alice");
                    if (!alpha.reply_target().isEmpty()) {
                        auto* cancel = alpha.host->findChild<QAbstractButton*>("composerReplyCancel");
                        require(cancel && cancel->isVisible(), "Legacy primary Reply has no actual Cancel control");
                        cancel->click();
                    }
                    require(alpha.composer_mode().isEmpty(), "Legacy primary ordinary input has another compose mode");
                    alpha.set_text(archive_newer_text);
                    alpha.set_text(archive_reply_text);
                    require(wait_for([&] {
                        const auto* local = alice->session()->store().local_draft("runtime_private_alice");
                        return local && !local->dirty && local->draft.text == archive_reply_text.toStdString()
                            && local->draft.reply_to_message_id.empty() && alice->drafts_idle();
                    }), "Legacy primary ordinary input did not confirm before the independent Archive Reply");
                    draft_view.focus();
                    draft_view.reply(target);
                    draft_view.set_text(archive_reply_text);
                    require(draft_view.reply_target() == target && alpha.reply_target().isEmpty(),
                            "Legacy fixture did not keep primary ordinary input distinct from the Archive Reply");
                }
                if (archive_send_case == "cold-committed" || archive_preserve) {
                    require(wait_for([&] {
                        const auto* local = alice->session()->store().local_draft("runtime_private_alice");
                        return local && !local->dirty && local->draft.text == archive_reply_text.toStdString()
                            && local->draft.reply_to_message_id == (archive_preserve ? "" : target.toStdString())
                            && alice->drafts_idle();
                    }), "Real Archive Reply draft was not acknowledged before the committed cold-send probe");
                    mark("runtime-archive-before-send-draft-confirmed");
                }
                const auto* submitted = alice->session()->store().local_draft("runtime_private_alice");
                require(submitted && submitted->draft.text == archive_reply_text.toStdString()
                            && submitted->draft.reply_to_message_id == (archive_preserve ? "" : target.toStdString()),
                        "Archive send did not retain its declared canonical input");
                const auto submitted_revision = submitted->revision;
                capture_window(draft_view.host, "runtime-archive-before-bound-send");
                if (archive_send_case == "cold-retry") {
                    alice_provider->disconnect();
                    require(alice->session()->owns_identity(), "Cold Retry fixture lost the accepted Alice identity");
                } else if (archive_send_case != "cache-failure") {
                    mark("runtime-reply-completion-arm");
                }
                if (archive_send_case == "cache-failure") {
                    const auto cache = QString::fromStdString(alice->view.cache_file);
                    const auto backup = cache + ".archive-send-fixture-backup";
                    const auto owned_root = QDir::cleanPath(folder.absolutePath()) + '/';
                    require(QDir::cleanPath(QFileInfo(cache).absoluteFilePath()).startsWith(owned_root, Qt::CaseInsensitive)
                                && QFileInfo(cache).isFile() && !QFileInfo::exists(backup),
                            "Archive cache denial is outside fresh owned evidence");
                    require(QFile::rename(cache, backup), "Archive cache backup failed");
                    const auto restore = [&] {
                        if (QFileInfo(cache).isDir()) {
                            (void)QDir().rmdir(cache);
                        }
                        if (QFileInfo::exists(backup)) {
                            (void)QFile::rename(backup, cache);
                        }
                    };
                    const auto restore_guard = qScopeGuard(restore);
                    QFile saved(backup);
                    require(saved.open(QIODevice::ReadOnly), "Archive backup could not be read");
                    const auto protected_bytes = saved.readAll();
                    saved.close();
                    require(QDir().mkdir(cache), "Archive cache blocker could not be created");
                    mark("runtime-archive-cache-blocked");
                    draft_view.send();
                    require(draft_view.text() == archive_reply_text && draft_view.reply_actions_enabled(),
                            "Cache refusal lost the Archive input or left Reply controls pending");
                    require(saved.open(QIODevice::ReadOnly) && saved.readAll() == protected_bytes,
                            "Cache refusal changed the protected backup");
                    saved.close();
                    restore();
                    require(QFileInfo(cache).isFile() && !QFileInfo::exists(backup),
                            "Archive cache fixture could not restore its owned file");
                    mark("runtime-archive-cache-recovered");
                } else {
                    draft_view.send();
                }
                const auto* after_send = alice->session()->store().local_draft("runtime_private_alice");
                if (!after_send || after_send->submitted_request_id.empty()) {
                    capture_window(draft_view.host, "runtime-archive-submit-failed");
                    if (const auto* status = draft_view.host->findChild<QStatusBar*>()) {
                        std::cerr << "Archive submit status: " << status->currentMessage().toStdString() << '\n';
                    }
                    if (const auto* peer = conversation(alice->session()->store(), "runtime_private_alice")) {
                        for (const auto& message : peer->messages) {
                            if (message.text == archive_reply_text.toStdString()) {
                                std::cerr << "Archive submitted row: " << message.delivery_state << ' '
                                    << message.delivery_error << '\n';
                            }
                        }
                    }
                }
                require(after_send && !after_send->submitted_request_id.empty(),
                        "Actual Archive Send did not retain its explicit original-request binding");
                if (archive_send_case == "cold-retry" || archive_send_case == "cache-failure") {
                    require(wait_for([&] {
                        const auto* peer = conversation(alice->session()->store(), "runtime_private_alice");
                        return peer && std::any_of(peer->messages.begin(), peer->messages.end(), [&](const auto& message) {
                            return message.text == archive_reply_text.toStdString() && message.delivery_state == "failed";
                        });
                    }), "Refused Archive Send did not retain a failed outbox operation");
                    require(wait_for([&] { return draft_view.reply_actions_enabled(); }),
                            "Refused Archive Send did not release its action gate");
                    const auto* peer = conversation(alice->session()->store(), "runtime_private_alice");
                    require(peer, "Refused Archive Send lost its conversation");
                    const auto count = peer->messages.size();
                    const auto original = *alice->session()->store().local_draft("runtime_private_alice");
                    draft_view.send();
                    const auto* unchanged = alice->session()->store().local_draft("runtime_private_alice");
                    peer = conversation(alice->session()->store(), "runtime_private_alice");
                    const auto* status = draft_view.host->findChild<QStatusBar*>();
                    require(peer && peer->messages.size() == count && unchanged
                                && unchanged->revision == original.revision
                                && unchanged->submitted_request_id == original.submitted_request_id
                                && unchanged->submitted_preserves_draft == original.submitted_preserves_draft
                                && draft_view.text() == archive_reply_text && draft_view.reply_actions_enabled()
                                && status && status->currentMessage().contains("Use Retry"),
                            "Repeated Send changed the original operation or hid the required Retry action");
                    mark("runtime-archive-resend-rejected");
                } else {
                    require(wait_for([&] { return QFile::exists(folder.filePath("runtime-reply-completion-entered")); }),
                            "Real Archive Reply result did not enter the completion barrier");
                }
                const auto* bound = alice->session()->store().local_draft("runtime_private_alice");
                require(bound && bound->revision == submitted_revision && !bound->submitted_request_id.empty()
                            && bound->submitted_preserves_draft == archive_preserve,
                        "Archive Reply was not bound to its original local revision");
                const auto* pending_peer = conversation(alice->session()->store(), "runtime_private_alice");
                std::optional<chat::PendingTextSend> original_pending;
                if (pending_peer) {
                    for (const auto& message : pending_peer->messages) {
                        auto pending = alice->session()->store().pending_text_send("runtime_private_alice", message.message_id);
                        if (pending && pending->request_id == bound->submitted_request_id) {
                            original_pending = std::move(pending);
                        }
                    }
                }
                require(original_pending && original_pending->options.clear_draft == !archive_policy_supported,
                        "New Archive operation did not persist its selected draft policy");
                QSaveFile intent_file(folder.filePath("archive-outbox-intent.json"));
                require(intent_file.open(QIODevice::WriteOnly), "Archive intent evidence could not open");
                const auto intent_bytes = QJsonDocument(QJsonObject{
                    {"request_id", QString::fromStdString(bound->submitted_request_id)},
                    {"revision", static_cast<qint64>(submitted_revision)}, {"reply_target", target},
                    {"text", archive_reply_text}, {"case", archive_send_case},
                    {"preserves_draft", bound->submitted_preserves_draft},
                    {"clear_draft", original_pending->options.clear_draft}}).toJson();
                require(intent_file.write(intent_bytes) == intent_bytes.size() && intent_file.commit(),
                        "Archive intent evidence could not commit");
                if (archive_send_cold) {
                    require(draft_view.text() == archive_reply_text && draft_view.reply_target() == target,
                            "Unsettled Archive send lost the original input before Quit");
                    mark("runtime-archive-cold-send-armed");
                } else {
                    require(draft_view.host->close() && !draft_view.host->isVisible() && alpha.registered() && beta.registered(),
                            "Closing Archive retired an unrelated primary");
                    const auto pending_view = actions.window_actions(alpha.open_archive_list());
                    require(!pending_view.reply_actions_enabled() && pending_view.host->close(),
                            "Reopening Archive bypassed its own pending Reply gate");
                    std::uint64_t retained_revision = 0;
                    if (archive_send_case != "close") {
                        alpha.navigate_anchor("runtime_private_alice", target);
                        require(alpha.store().selected_conversation_id() == "runtime_private_alice"
                                    && alpha.text() == archive_reply_text && alpha.reply_target() == target,
                                "Primary did not adopt the closed Archive's canonical input");
                        auto* cancel = alpha.host->findChild<QAbstractButton*>("composerReplyCancel");
                        require(cancel && cancel->isVisible(), "Adopted Archive Reply has no real Cancel control");
                        cancel->click();
                        alpha.set_text(archive_newer_text);
                        if (archive_send_case == "aba") {
                            alpha.reply(target);
                            alpha.set_text(archive_reply_text);
                        }
                        require(wait_for([&] {
                            const auto* local = alice->session()->store().local_draft("runtime_private_alice");
                            return local && local->draft.text == quit_alice_text.toStdString()
                                && local->revision > submitted_revision && local->submitted_request_id.empty()
                                && !local->dirty && alice->drafts_idle();
                        }), "Newer Archive handoff was not acknowledged before the original completion");
                        retained_revision = alice->session()->store().local_draft("runtime_private_alice")->revision;
                    }
                    require(!QFile::exists(folder.filePath("runtime-reply-completion-timeout")),
                            "Archive completion barrier expired before the handoff");
                    mark("runtime-reply-completion-release");
                    require(wait_for([&] {
                        const auto* local = alice->session()->store().local_draft("runtime_private_alice");
                        const auto* peer = conversation(alice->session()->store(), "runtime_private_alice");
                        const bool delivered = peer && std::any_of(peer->messages.begin(), peer->messages.end(),
                            [&](const auto& message) {
                                return message.text == archive_reply_text.toStdString()
                                    && message.reply_to_message_id == target.toStdString()
                                    && message.delivery_state != "pending" && message.delivery_state != "failed";
                            });
                        return delivered && draft_view.reply_actions_enabled() && local && !local->dirty
                            && local->draft.text == quit_alice_text.toStdString() && local->submitted_request_id.empty()
                            && (archive_send_case == "close" ? local->revision > submitted_revision
                                : local->revision == retained_revision) && alice->drafts_idle();
                    }), "Closed Archive completion lost its result or consumed a newer draft");
                    require(!QFile::exists(folder.filePath("runtime-reply-completion-timeout")),
                            "Archive completion timed out; this is not accepted product evidence");
                    if (archive_send_case != "close") {
                        require(alpha.text() == quit_alice_text,
                                "Old Archive completion replaced the primary's newer RAM composer");
                        QString primary_anchor;
                        if (const auto* peer = conversation(alpha.store(), "conv_alice_bob")) {
                            for (const auto& message : peer->messages) {
                                if (message.text == "Runtime native Bob message") {
                                    primary_anchor = QString::fromStdString(message.message_id);
                                }
                            }
                        }
                        require(!primary_anchor.isEmpty(), "Real primary return anchor is unavailable");
                        alpha.navigate_anchor("conv_alice_bob", primary_anchor);
                    }
                    require(alpha.text() == archive_primary_text, "Archive handoff lost the distinct primary input");
                    draft_view = actions.window_actions(alpha.open_archive_list());
                    click_chat_row(draft_view, "runtime_private_alice");
                    require(draft_view.text() == quit_alice_text
                                && draft_view.reply_target() == (archive_send_case == "aba" ? target : QString()),
                            "Reopened Archive restored stale RAM instead of the current canonical input");
                    capture_window(draft_view.host, "runtime-archive-send-settled");
                    mark("runtime-archive-send-settled");
                }
            }
            if (config["presentation_checks"].toBool()) {
                const QString peer = "runtime_private_alice";
                alpha.focus();
                alpha.select_peer(peer);
                alpha.set_text("Runtime draft presentation seed");
                alpha.send();
                QString target;
                require(wait_for([&] {
                    const auto* chat = conversation(alpha.store(), peer.toStdString());
                    if (chat) {
                        for (const auto& message : chat->messages) {
                            if (message.text == "Runtime draft presentation seed"
                                    && message.delivery_state != "pending" && message.delivery_state != "failed") {
                                target = QString::fromStdString(message.message_id);
                                return true;
                            }
                        }
                    }
                    return false;
                }), "Actual draft presentation seed did not settle");
                const QString ordinary = "Runtime dirty ordinary presentation draft";
                alpha.set_text(ordinary);
                require(wait_for([&] {
                    return QFile::exists(folder.filePath("runtime-presentation-save-refused"))
                        && alice->drafts_idle();
                }), "Declared ordinary draft refusal did not settle before Edit checks");
                const auto cancel_edit = [&] {
                    auto* cancel = alpha.host->findChild<QToolButton*>("composerReplyCancel");
                    require(cancel && cancel->isVisible() && cancel->isEnabled(), "Actual Edit Cancel is unavailable");
                    cancel->click();
                    require(alpha.composer_mode().isEmpty() && alpha.text() == ordinary,
                            "Edit Cancel lost the unconfirmed ordinary draft");
                };
                alpha.edit(target);
                alpha.set_text("Runtime active unsaved edit");
                alpha.restore_drafts_fixture(alpha.client()->list_drafts());
                require(alpha.composer_mode() == "Edit" && alpha.text() == "Runtime active unsaved edit",
                        "Ordinary reconciliation replaced the active unsaved Edit");
                capture_window(alpha.host, "runtime-drafts-active-edit");
                cancel_edit();
                alpha.edit(target);
                alpha.set_text("Runtime inactive peer unsaved edit");
                alpha.select_peer("conv_alice_bob");
                alpha.restore_drafts_fixture(alpha.client()->list_drafts());
                alpha.select_peer(peer);
                require(alpha.composer_mode() == "Edit" && alpha.text() == "Runtime inactive peer unsaved edit",
                        "Ordinary reconciliation replaced the inactive peer Edit");
                capture_window(alpha.host, "runtime-drafts-inactive-edit");
                cancel_edit();
                const auto confirmed = [&](const QString& text) {
                    alpha.set_text(text);
                    require(wait_for([&] {
                        const auto* local = alice->session()->store().local_draft(peer.toStdString());
                        return local && local->draft.text == text.toStdString() && !local->dirty && alice->drafts_idle();
                    }), "Actual ordinary draft was not confirmed by the service");
                };
                confirmed("Runtime confirmed ordinary before clear");
                require(alpha.client()->save_draft(peer.toStdString(), "").ok, "Owned remote cloud clear failed");
                alpha.restore_drafts_fixture(alpha.client()->list_drafts());
                require(alpha.text().isEmpty() && alpha.composer_mode().isEmpty(),
                        "Confirmed cloud absence retained an obsolete ordinary composer");
                capture_window(alpha.host, "runtime-drafts-cloud-clear");
                confirmed("Runtime confirmed ordinary fallback");
                // Declared UI failure fixture only. Successful snapshots above
                // and cloud writes use the original real service/provider.
                const backend::DraftListResult failed_list{false, {}, "owned_list_failure"};
                alpha.restore_drafts_fixture(failed_list);
                require(alpha.text() == "Runtime confirmed ordinary fallback"
                            && !alice->session()->store().has_dirty_local_drafts(),
                        "Failed cloud list discarded or re-dirtied the clean local fallback");
                alpha.select_peer("conv_alice_bob");
                alpha.restore_drafts_fixture(failed_list);
                alpha.select_peer(peer);
                require(alpha.text() == "Runtime confirmed ordinary fallback",
                        "Failed cloud list discarded the noncurrent peer fallback");
                require(alpha.client()->save_draft(peer.toStdString(), "Runtime subsequent cloud draft").ok,
                        "Owned subsequent cloud change failed");
                alpha.restore_drafts_fixture(alpha.client()->list_drafts());
                require(alpha.text() == "Runtime subsequent cloud draft"
                            && !alice->session()->store().has_dirty_local_drafts(),
                        "Clean local fallback overrode a subsequent accepted cloud snapshot");
                capture_window(alpha.host, "runtime-drafts-cloud-fallback");
                mark("runtime-draft-presentation-complete");
            }
            if (!quit_archive) {
                alpha.select_peer("runtime_private_alice");
            }
            beta.select_peer("conv_alice_bob");
            beta.focus();
            if (quit_variant == "clear") {
                draft_view.set_text("Alice immediate application Quit draft");
                require(wait_for([&] {
                    const auto* local = alice->session()->store().local_draft("runtime_private_alice");
                    return local && !local->dirty && local->draft.text == "Alice immediate application Quit draft"
                        && alice->drafts_idle();
                }), "Real cloud draft seed did not settle before the immediate clear");
            }
            const auto quit = resolve_quit(beta.host);
            window_report("prepare");
            mark("runtime-quit-drafts-armed");
            if (quit_variant == "offline") {
                alice_provider->disconnect();
                bob_provider->disconnect();
                require(alice->session()->owns_identity() && bob->session()->owns_identity(),
                        "Offline fixture lost accepted account identity");
            }
            actions.host->setProperty("retainedWorkflowOwnsQuit", true);
            // No event pumping, capture or draft flush between the final input
            // and the genuine application action. Quit must own persistence.
            if (!archive_send) {
                draft_view.set_text(quit_alice_text);
            }
            if (quit_entry == "last-window") {
                separate_archive->close();
                alpha.host->close();
            }
            beta.set_text("Bob immediate application Quit draft");
            if (quit_variant == "locked") {
                actions.lock_fixture();
                require(actions.locked(), "Real local lock did not precede locked Quit");
                capture_window(beta.host, "runtime-quit-locked");
            }
            if (quit_variant == "cache-failure") {
                const auto cache = QString::fromStdString(bob->view.cache_file);
                const auto backup = cache + ".quit-fixture-backup";
                const auto owned_root = QDir::cleanPath(folder.absolutePath()) + '/';
                const auto absolute = QDir::cleanPath(QFileInfo(cache).absoluteFilePath());
                require(absolute.startsWith(owned_root, Qt::CaseInsensitive)
                            && QFileInfo(cache).isFile() && !QFileInfo::exists(backup),
                        "Cache denial target is outside fresh owned evidence or lacks its snapshot");
                require(QFile::rename(cache, backup), "Owned cache denial backup failed");
                const auto restore = [&] {
                    if (QFileInfo(cache).isDir()) {
                        (void)QDir().rmdir(cache);
                    }
                    if (QFileInfo::exists(backup)) {
                        (void)QFile::rename(backup, cache);
                    }
                };
                const auto restore_guard = qScopeGuard(restore);
                require(QDir().mkdir(cache), "Owned reversible cache replacement denial failed");
                bool error_seen = false;
                mark("runtime-quit-cache-blocked");
                QTimer::singleShot(250, actions.host, [&] {
                    for (auto* widget : QApplication::topLevelWidgets()) {
                        auto* message = qobject_cast<QMessageBox*>(widget);
                        if (message && message->isVisible() && message->windowTitle() == "Could not save draft") {
                            error_seen = message->grab().save(folder.filePath("runtime-quit-cache-error.png"));
                            restore();
                            mark("runtime-quit-cache-recovered");
                            if (auto* ok = message->button(QMessageBox::Ok)) {
                                ok->click();
                            }
                            return;
                        }
                    }
                });
                quit();
                require(error_seen && beta.host->isVisible()
                            && beta.text() == "Bob immediate application Quit draft"
                            && QFileInfo(cache).isFile() && !QFileInfo::exists(backup),
                        "Actual local write failure exited, lost input or failed reversible recovery");
                mark("runtime-quit-cache-cancelled");
            }
            quit();
            return;
        }
        if (scenario == "reply-close-windows") {
            const QString private_peer = "runtime_private_alice";
            const QString newer_draft = "Alice newer closed Reply handoff draft";
            const auto sent_id = [&](const std::string& text) {
                const auto* peer = conversation(alice->session()->store(), "runtime_private_alice");
                if (peer) {
                    for (const auto& message : peer->messages) {
                        if (message.text == text && message.sender_user_id == "u_alice"
                                && message.delivery_state != "pending" && message.delivery_state != "failed") {
                            return QString::fromStdString(message.message_id);
                        }
                    }
                }
                return QString();
            };
            const auto newest_acknowledged = [&] {
                const auto draft = alice->desired_drafts().constFind(private_peer);
                return draft != alice->desired_drafts().cend() && draft->text == newer_draft.toStdString()
                    && draft->reply_to_message_id.empty() && alice->drafts_idle();
            };
            alpha.focus();
            alpha.select_peer(private_peer);
            alpha.set_text("Runtime closed Reply seed");
            alpha.send();
            require(wait_for([&] { return !sent_id("Runtime closed Reply seed").isEmpty(); }),
                    "Real private group Reply seed did not settle");
            const auto target = sent_id("Runtime closed Reply seed");
            alpha.reply(target);
            alpha.set_text("Runtime closed Reply held message");
            require(alpha.reply_target() == target && alpha.reply_actions_enabled(),
                    "Actual message menu did not establish the original group Reply");
            capture_window(alpha.host, "runtime-reply-before-send");
            const auto settled = actions.host->property("retainedWindowSendSettled").toUInt();
            mark("runtime-reply-completion-arm");
            alpha.send();
            require(wait_for([&] { return QFile::exists(folder.filePath("runtime-reply-completion-entered")); }),
                    "Genuine Reply result did not enter its client-completion fixture");
            require(!alpha.reply_actions_enabled(), "Pending group Reply did not guard duplicate submission");
            auto* repeated_send = alpha.host->findChild<QPushButton*>("composerSend");
            require(repeated_send && repeated_send->isVisible(), "Pending Reply lost its actual Send control");
            repeated_send->click();
            require(alpha.host->close() && !alpha.registered() && beta.registered(),
                    "Closing the Reply presenter retired the unrelated primary");
            click_window_account(beta, alice_key);
            require(wait_for([&] { return beta.user() == "u_alice" && beta.client() == alice_provider; }),
                    "Other primary did not genuinely adopt Alice while its old completion was held");
            beta.select_peer(private_peer);
            if (!beta.reply_target().isEmpty()) {
                auto* cancel = beta.host->findChild<QAbstractButton*>("composerReplyCancel");
                require(cancel && cancel->isVisible(), "Adopted Reply draft has no real Cancel control");
                cancel->click();
            }
            beta.set_text(newer_draft);
            require(beta.reply_target().isEmpty() && wait_for(newest_acknowledged),
                    "Other presenter did not receive its newer ordinary draft acknowledgement");
            click_window_account(beta, bob_key);
            require(wait_for([&] { return beta.user() == "u_bob" && beta.client() == bob_provider; }),
                    "Newer draft handoff did not return the other primary to Bob");
            require(!alpha.reply_actions_enabled()
                        && !QFile::exists(folder.filePath("runtime-reply-completion-timeout")),
                    "Client-completion fixture expired before genuine handoff and draft acknowledgement");
            mark("runtime-reply-handoff-acknowledged");
            mark("runtime-reply-completion-release");
            require(wait_for([&] {
                return alpha.reply_actions_enabled() && newest_acknowledged()
                    && actions.host->property("retainedWindowSendSettled").toUInt() > settled
                    && !sent_id("Runtime closed Reply held message").isEmpty();
            }), "Closed Reply completion lost its result, controls or the other presenter's newer draft");
            require(!QFile::exists(folder.filePath("runtime-reply-completion-timeout")),
                    "Client-completion fixture timed out; this is not accepted product evidence");
            mark("runtime-reply-settled");
            require(wait_for([&] { return QFile::exists(folder.filePath("runtime-reply-newer-durable")); }),
                    "Real persisted newer draft was not verified before continuing");
            click_window_account(beta, alice_key, Qt::MiddleButton);
            require(wait_for([&] { return alpha.registered() && alpha.host->isVisible(); })
                        && alpha.client() == alice_provider && alpha.text() == newer_draft
                        && alpha.reply_target().isEmpty() && alpha.reply_actions_enabled()
                        && alice_provider->session_id() == alice_session && bob_provider->session_id() == bob_session,
                    "Reopened Reply presenter changed credentials or resurrected the submitted draft");
            capture_window(alpha.host, "runtime-reply-reopened-alice");
            alpha.reply(target);
            alpha.set_text("Runtime closed Reply follow-up message");
            alpha.send();
            require(wait_for([&] {
                return alpha.reply_actions_enabled() && !sent_id("Runtime closed Reply follow-up message").isEmpty();
            }), "Reopened primary's actual Reply controls remained stuck");
            alpha.set_text(newer_draft);
            mark("runtime-reply-final-close");
            require(alpha.reply_target().isEmpty() && alpha.host->close()
                        && !alpha.registered() && beta.registered(),
                    "Final ordinary draft did not flush through an actual primary close");
            require(wait_for(newest_acknowledged), "Final closed primary draft did not receive its real acknowledgement");
            click_window_account(beta, alice_key, Qt::MiddleButton);
            require(wait_for([&] { return alpha.registered() && alpha.host->isVisible(); })
                        && alpha.text() == newer_draft && alpha.reply_target().isEmpty()
                        && alpha.canonical_shared() && beta.canonical_shared() && actions.primary_count() == 2,
                    "Follow-up Reply changed canonical ownership or failed to restore the verified newer draft");
            capture_window(alpha.host, "runtime-reply-final-alice");
            capture_window(beta.host, "runtime-reply-final-bob");
            window_report("prepare");
            return;
        }
        if (scenario == "account-windows") {
            click_window_account(beta, alice_key);
            require(wait_for([&] { return alpha.host->isActiveWindow(); })
                        && beta.user() == "u_bob" && beta.client() == bob_provider && actions.primary_count() == 2,
                    "Ordinary account selection rebound the caller instead of focusing the existing primary");
            click_window_account(beta, alice_key, Qt::MiddleButton);
            choose_account_context_action(actions, alice, "accountNewWindow", "runtime-windows-reuse-menu");
            require(actions.primary_window("u_alice") == separate_account && actions.primary_count() == 2,
                    "Middle/context opening duplicated an already open primary");
            beta.select_peer("conv_alice_bob");
            beta.set_text("Bob window retained draft");
            alpha.select_peer("runtime_private_alice");
            alpha.focus();
            const auto settled = actions.host->property("retainedWindowSendSettled").toUInt();
            alpha.set_text("Runtime window delayed Alice message");
            alpha.send();
            require(wait_for([&] { return QFile::exists(folder.filePath("runtime-window-send-entered")); }),
                    "Separate primary send did not reach the real committed reply barrier");
            alpha.set_text("Alice window newer draft");
            require(alpha.host->close() && !alpha.host->isVisible() && !alpha.registered()
                        && actions.primary_count() == 1 && beta.client() == bob_provider,
                    "Closing a separate presentation destroyed the domain or retained its window pin");
            mark("runtime-window-send-release");
            require(wait_for([&] {
                const auto* peer = conversation(alice->session()->store(), "runtime_private_alice");
                const auto draft = alice->desired_drafts().constFind("runtime_private_alice");
                return peer && std::count_if(peer->messages.begin(), peer->messages.end(), [](const auto& message) {
                    return message.text == "Runtime window delayed Alice message" && message.sender_user_id == "u_alice";
                }) == 1 && actions.host->property("retainedWindowSendSettled").toUInt() > settled
                    && draft != alice->desired_drafts().cend() && draft->text == "Alice window newer draft"
                    && alice->drafts_idle() && bob->drafts_idle();
            }), "Closed presentation lost its real send result or replaced the newer durable draft");
            click_window_account(beta, alice_key, Qt::MiddleButton);
            require(wait_for([&] { return actions.primary_window("u_alice") == separate_account; })
                        && alpha.client() == alice_provider && alpha.text() == "Alice window newer draft",
                    "Reopening a closed primary created a transport or lost its newer input");
            capture_window(alpha.host, "runtime-windows-reopened-alice");
            auto release_call = actions.reserve_call_fixture(alpha.host);
            beta.select_peer("conv_alice_bob");
            beta.call();
            require(!beta.call_confirmed() && !actions.call_idle() && beta.client() == bob_provider,
                    "A foreign pending-call fixture acquired a second account's call panel");
            release_call();
            require(actions.call_idle(), "Released pending-call fixture retained the global reservation");
            alpha.select_peer("conv_alice_bob");
            alpha.call();
            require(wait_for([&] {
                return alpha.call_confirmed() && QFile::exists(folder.filePath("runtime-windows-busy-declined"));
            }), "Real cross-account call did not retain its caller and receive the owning callee's busy response");
            alpha.close_call();
            require(wait_for(actions.call_idle), "Real call control work released neither its panel nor reservation");
            const auto create_conference = [&](AccountWindowSmokeActions& owner) {
                auto* picker = owner.new_call();
                auto* create = picker ? picker->findChild<QPushButton*>("newCallSubmit") : nullptr;
                require(create && create->isEnabled(), "Actual New Call selector has no enabled creation control");
                create->click();
                require(wait_for([&] { return owner.conference() != nullptr; }),
                        "Actual New Call creation did not open its owned conference");
            };
            create_conference(alpha);
            const QPointer<QWidget> closing_conference(alpha.conference());
            capture_window(closing_conference, "runtime-windows-conference-alice");
            mark("runtime-conference-release-arm");
            require(closing_conference->close(), "Actual conference did not accept close");
            require(wait_for([&] {
                if (closing_conference) {
                    QCoreApplication::sendPostedEvents(closing_conference.data(), QEvent::DeferredDelete);
                }
                return !closing_conference && QFile::exists(folder.filePath("runtime-conference-release-entered"));
            }), "Conference destruction did not reach the actual membership cleanup barrier");
            require(alpha.host->close() && !alpha.registered() && beta.registered(),
                    "Closing the conference owner retired another primary");
            require(!actions.call_idle(), "Conference cleanup lost its account Call lease before the real release settled");
            beta.call();
            require(!beta.call_confirmed() && !actions.call_idle() && beta.client() == bob_provider,
                    "Foreign account bypassed a pending real conference cleanup");
            mark("runtime-conference-release-checked");
            mark("runtime-conference-release-continue");
            require(wait_for(actions.call_idle), "Settled conference cleanup retained its Call lease");
            require(wait_for([&] { return QFile::exists(folder.filePath("runtime-conference-release-done")); }),
                    "Actual service membership cleanup did not finish");
            create_conference(beta);
            const QPointer<QWidget> next_conference(beta.conference());
            capture_window(next_conference, "runtime-windows-conference-bob-after-release");
            require(next_conference->close() && wait_for([&] {
                if (next_conference) {
                    QCoreApplication::sendPostedEvents(next_conference.data(), QEvent::DeferredDelete);
                }
                return !next_conference && actions.call_idle();
            }),
                    "Other account could not finish its conference after the original cleanup");
            click_window_account(beta, alice_key, Qt::MiddleButton);
            require(wait_for([&] { return alpha.registered() && alpha.host->isVisible(); })
                        && alpha.client() == alice_provider && beta.client() == bob_provider
                        && alice_provider->session_id() == alice_session && bob_provider->session_id() == bob_session,
                    "Conference cleanup changed the accepted account credentials or primary binding");
            const auto* before_bob = conversation(bob->session()->store(), "conv_alice_bob");
            require(before_bob, "Bob background boundary missing");
            const auto before_unread = before_bob->unread_count;
            require(beta.host->close() && !beta.host->isVisible() && !beta.registered()
                        && alpha.registered() && alpha.host->isVisible() && !alpha.host->isMinimized()
                        && actions.primary_count() == 1,
                    "Closing the initial primary terminated or hid the other account");
            capture_window(alpha.host, "runtime-windows-surviving-alice");
            alpha.focus();
            alpha.set_text("Runtime windows background Alice message");
            alpha.send();
            require(wait_for([&] {
                const auto* peer = conversation(bob->session()->store(), "conv_alice_bob");
                return peer && peer->unread_count == before_unread + 1
                    && std::count_if(peer->messages.begin(), peer->messages.end(), [](const auto& message) {
                        return message.text == "Runtime windows background Alice message"
                            && message.sender_user_id == "u_alice";
                    }) == 1;
            }), "Hidden domain host lost its original provider or read an invisible account's incoming push");
            require(wait_for([&] {
                const auto cached = actions.cached("u_bob");
                const auto* peer = cached ? conversation(*cached, "conv_alice_bob") : nullptr;
                return peer && peer->unread_count == before_unread + 1
                    && std::count_if(peer->messages.begin(), peer->messages.end(), [](const auto& message) {
                        return message.text == "Runtime windows background Alice message"
                            && message.sender_user_id == "u_alice";
                    }) == 1;
            }), "Closed initial primary skipped its background push's actual encrypted cache write");
            click_window_account(alpha, bob_key);
            require(wait_for([&] { return alpha.user() == "u_bob" && alpha.client() == bob_provider; })
                        && actions.primary_count() == 1,
                    "Ordinary selection failed to rebind the requester after the target primary closed");
            alpha.set_text("Bob newer window draft");
            click_window_account(alpha, alice_key, Qt::LeftButton, Qt::ControlModifier);
            require(wait_for([&] { return actions.primary_window("u_alice") == actions.host; }),
                    "Closed initial presentation was not safely reused for the other account");
            auto alice_window = actions.window_actions(actions.primary_window("u_alice"));
            auto bob_window = actions.window_actions(actions.primary_window("u_bob"));
            alice_window.select_peer("runtime_private_alice");
            bob_window.select_peer("conv_alice_bob");
            require(alice_window.client() == alice_provider && bob_window.client() == bob_provider
                        && alice_provider->session_id() == alice_session && bob_provider->session_id() == bob_session
                        && alice_window.text() == "Alice window newer draft"
                        && bob_window.text() == "Bob newer window draft" && actions.primary_count() == 2,
                    "Pooled primary reuse published an old draft or changed a retained credential");
            require(alice_window.host->close() && !alice_window.registered() && bob_window.registered(),
                    "Account draft handoff did not close only its source presenter");
            click_window_account(bob_window, alice_key);
            require(wait_for([&] { return bob_window.user() == "u_alice"; })
                        && bob_window.client() == alice_provider,
                    "Ordinary selection did not reuse the requesting primary for the hidden account");
            bob_window.select_peer("runtime_private_alice");
            bob_window.set_text("Alice newest handoff draft");
            click_window_account(bob_window, bob_key);
            require(wait_for([&] { return bob_window.user() == "u_bob"; }),
                    "Draft handoff could not return its requesting primary to Bob");
            click_window_account(bob_window, alice_key, Qt::MiddleButton);
            require(wait_for([&] {
                return alice_window.registered() && alice_window.host->isVisible()
                    && alice_window.text() == "Alice newest handoff draft";
            }) && alice_window.client() == alice_provider && bob_window.client() == bob_provider,
                    "Reopening a closed presenter resurrected a draft replaced by another primary");
            capture_window(alice_window.host, "runtime-windows-handoff-alice");
            const auto final_archive = alice_window.open_archive_peer("runtime_private_alice");
            auto archive_window = actions.window_actions(final_archive);
            actions.lock_fixture();
            require(alice_window.locked() && bob_window.locked() && archive_window.locked()
                        && !alice_window.content_visible() && !bob_window.content_visible() && !archive_window.content_visible()
                        && !alice_window.has_local_key() && !bob_window.has_local_key() && !archive_window.has_local_key(),
                    "Global lock exposed a secondary primary/archive or retained a copied key");
            capture_window(alice_window.host, "runtime-windows-locked-alice");
            capture_window(bob_window.host, "runtime-windows-locked-bob");
            capture_window(archive_window.host, "runtime-windows-locked-archive");
            actions.unlock_fixture();
            require(wait_for([&] { return !alice_window.locked() && !bob_window.locked() && !archive_window.locked(); })
                        && alice_window.has_local_key() && !bob_window.has_local_key() && !archive_window.has_local_key()
                        && alice_window.canonical_shared() && bob_window.canonical_shared(),
                    "Global unlock lost account bindings or copied the domain key into a secondary view");
            bob_window.focus();
            require(wait_for([&] {
                const auto draft = bob->desired_drafts().constFind("conv_alice_bob");
                const auto alice_draft = alice->desired_drafts().constFind("runtime_private_alice");
                return bob_window.host->isActiveWindow() && bob->drafts_idle() && alice->drafts_idle()
                    && draft != bob->desired_drafts().cend() && draft->text == "Bob newer window draft"
                    && alice_draft != alice->desired_drafts().cend()
                    && alice_draft->text == "Alice newest handoff draft";
            }), "Final focused Bob account did not preserve its latest acknowledged draft");
            capture_window(alice_window.host, "runtime-windows-final-alice");
            capture_window(bob_window.host, "runtime-windows-final-bob");
            window_report("prepare");
            return;
        }
        if (scenario == "inactive-revoke-windows" || scenario == "inactive-delete-windows") {
            mark("runtime-remote-ready");
            require(wait_for([&] {
                return !actions.runtime("u_alice") && (!separate_account || !separate_account->isVisible())
                    && (!separate_archive || !separate_archive->isVisible());
            }), "Authoritative removal left a primary/archive of the retired account visible");
            require(beta.user() == "u_bob" && beta.client() == bob_provider && beta.canonical_shared()
                        && bob_provider->session_id() == bob_session && bob_provider->is_connected()
                        && !alice_provider->is_connected() && actions.primary_count() == 1,
                    "Authoritative removal changed the surviving account's provider or view");
            if (scenario == "inactive-delete-windows") {
                require(!QFile::exists(QString::fromStdString(alice->view.cache_file)),
                        "Account deletion republished a retired secondary cache");
            }
            capture_window(beta.host, "runtime-windows-terminal-bob");
            window_report("prepare");
            return;
        }
        if (scenario == "reset-windows") {
            actions.lock_fixture();
            require(alpha.locked() && beta.locked() && archive.locked()
                        && !alpha.content_visible() && !beta.content_visible() && !archive.content_visible(),
                    "Secondary reset started without protecting all account views");
            capture_window(alpha.host, "runtime-windows-reset-locked-alice");
            auto* reset = separate_account->findChild<QPushButton*>("resetLocalPasscode");
            require(reset && reset->isVisible(), "Secondary lock view has no actual local reset control");
            bool confirmed = false;
            QTimer::singleShot(0, actions.host, [&] {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if (!dialog) {
                    return;
                }
                for (auto* button : dialog->findChildren<QPushButton*>()) {
                    if (button->text().remove('&').compare("Reset", Qt::CaseInsensitive) == 0) {
                        confirmed = true;
                        button->click();
                        return;
                    }
                }
                dialog->reject();
            });
            reset->click();
            require(confirmed && wait_for([&] { return !actions.locked() && actions.login() != nullptr; })
                        && !actions.logged_in() && !actions.runtime("u_alice") && !actions.runtime("u_bob")
                        && !alice_provider->is_connected() && !bob_provider->is_connected()
                        && !QFile::exists(folder.filePath("accounts.dat")) && actions.primary_count() == 0,
                    "Secondary local reset retained private presenters, credentials or a hidden domain login");
            require(!separate_account || !separate_account->isVisible(),
                    "Reset unmasked a retired secondary before cleaning its private model");
            capture_window(actions.host, "runtime-windows-reset");
            window_report("prepare");
            return;
        }
    }
    if (scenario == "admission-secondary" || scenario == "admission-primary") {
        const auto preserved_draft = QStringLiteral("Bob draft before refused account admission");
        actions.set_text(preserved_draft);
        require(wait_for([&] {
            const auto draft = bob->desired_drafts().constFind("conv_alice_bob");
            return draft != bob->desired_drafts().cend() && draft->text == preserved_draft.toStdString()
                && bob->drafts_idle();
        }), "Admission fixture draft was not acknowledged before refusal");
        const QPointer<QWidget> archive = actions.open_archive_peer("conv_alice_bob");
        require(archive && archive->isVisible(), "Admission fixture archive did not open");
        const auto catalogue = [&] {
            auto key = restore_local_cache_key(QSettings().value("security/localCacheKeyRecord").toByteArray());
            QString error;
            auto saved = AccountRegistry(folder.filePath("accounts.dat")).load(key, error);
            clear_local_passcode_key(key);
            require(saved.has_value(), "Admission fixture encrypted catalogue could not be read");
            return *saved;
        };
        const auto before_catalogue = catalogue();
        require(before_catalogue.accounts.size() == 2, "Admission baseline did not contain two real accounts");
        const auto release_capacity = actions.saturate_runtime_fixture();
        AccountActivation registered;
        registered.provider = alice_provider;
        registered.authentication = alice->session()->authentication();
        registered.connection = actions.connection();
        registered.retained_session = alice->session();
        actions.activate_account_fixture(std::move(registered));
        require(actions.host->property("accountAdmissionError").toString() == "account_capacity_busy"
                    && alice->session()->valid() && alice_provider->profile_get().ok,
                "Defensive rejection ended or refreshed an already registered pending owner");
        std::shared_ptr<transport::ControlPlaneClient> raw_candidate;
        if (scenario == "admission-primary") {
            // Explicit direct-entry fixture; authentication/sync/end are genuine SDK calls.
            const auto connection = actions.connection();
            raw_candidate = std::make_shared<transport::ControlPlaneClient>();
            require(raw_candidate->connect(connection.host, connection.port), "Raw candidate connection failed");
            AccountActivation candidate;
            candidate.provider = raw_candidate;
            candidate.authentication = raw_candidate->login_with_two_factor(
                "runtime-capacity@example.test", "capacity_pw", "owned-capacity-primary", {});
            candidate.synchronization = raw_candidate->conversation_sync();
            candidate.connection = connection;
            candidate.identifier = "runtime-capacity@example.test";
            require(candidate.authentication.ok && candidate.synchronization.ok,
                    "Actual raw candidate authentication/synchronization failed");
            actions.activate_account_fixture(std::move(candidate));
        } else {
            add_account(actions, "runtime-capacity@example.test", "capacity_pw");
            require(wait_for([&] {
                return actions.login() && actions.login()->property("secondarySignInError").toString()
                    == "account_capacity_busy";
            }), "Actual secondary sign-in did not report admission refusal");
            auto* status = actions.login()->findChild<QLabel*>("loginStatus");
            require(status && status->text().contains("Wait for a logout"),
                    "Admission refusal did not retain its actual inline retry message");
        }
        require(wait_for([&] {
            return QFile::exists(folder.filePath("runtime-capacity-candidate-ended"))
                && actions.sign_in_cleanup_idle();
        }), "Rejected new credential cleanup was not authoritatively confirmed");
        require(!raw_candidate || !raw_candidate->is_connected(), "Rejected raw candidate remained connected");
        require(actions.logged_in() && actions.user() == "u_bob" && actions.client() == bob_provider
                    && bob_provider->session_id() == bob_session && actions.canonical_shared()
                    && actions.text() == preserved_draft && archive && archive->isVisible()
                    && actions.runtime("u_alice") == alice && alice->session()->valid()
                    && alice_provider->profile_get().ok,
                "Admission refusal changed the old provider, draft, archive or another registered owner");
        const auto after_catalogue = catalogue();
        require(after_catalogue.active == before_catalogue.active && after_catalogue.accounts.size() == 2,
                "Refused admission persisted a new account or changed the active saved identity");
        for (const auto& original : before_catalogue.accounts) {
            require(std::any_of(after_catalogue.accounts.begin(), after_catalogue.accounts.end(), [&](const auto& saved) {
                return saved_account_key(saved) == saved_account_key(original) && saved.session_id == original.session_id;
            }), "Refused admission changed a saved credential");
        }
        capture("runtime-capacity-refused");
        require(archive->grab().save(folder.filePath("runtime-capacity-archive-preserved.png")),
                "Preserved archive capture failed");
        release_capacity();
        if (scenario == "admission-primary") {
            add_account(actions, "runtime-capacity@example.test", "capacity_pw");
        } else {
            auto* next = actions.login()->findChild<QPushButton*>("loginAccountNext");
            require(next && next->isEnabled(), "Refused sign-in disabled its actual Retry control");
            next->click();
        }
        require(wait_for([&] {
            return actions.logged_in() && actions.user() == "u_capacity" && actions.runtime("u_capacity")
                && actions.canonical_shared();
        }), "Actual sign-in retry did not activate after capacity was released");
        require(alice->session()->valid() && bob->session()->valid() && bob_provider->session_id() == bob_session,
                "Successful retry retired another registered account");
        const auto drafts = bob_provider->list_drafts();
        require(drafts.ok && std::any_of(drafts.drafts.begin(), drafts.drafts.end(), [&](const auto& draft) {
            return draft.conversation_id == "conv_alice_bob" && draft.text == preserved_draft.toStdString();
        }), "Successful admission retry lost the previous account's durable draft");
        require(catalogue().accounts.size() == 3, "Successful retry did not persist the accepted third account");
        capture("runtime-capacity-retry");
        mark("runtime-capacity-complete");
        return;
    }
    if (scenario.startsWith("account-logout")) {
        const bool locked_logout = scenario == "account-logout-lock" || abrupt_locked_restart;
        QByteArray locked_catalogue_hash;
        int prelock_saved_count = 0;
        const auto catalogue_hash = [&] {
            QFile file(folder.filePath("accounts.dat"));
            require(file.open(QIODevice::ReadOnly), "Locked catalogue bytes could not be opened");
            const auto bytes = file.readAll();
            require(!bytes.isEmpty(), "Locked catalogue unexpectedly empty");
            return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
        };
        if (abrupt_locked_restart) {
            auto key = restore_local_cache_key(QSettings().value("security/localCacheKeyRecord").toByteArray());
            QString error;
            const auto saved = AccountRegistry(folder.filePath("accounts.dat")).load(key, error);
            clear_local_passcode_key(key);
            require(saved && saved->accounts.size() == 2, "Pre-lock catalogue did not contain both real accounts");
            prelock_saved_count = int(saved->accounts.size());
            for (const auto& runtime : {alice, bob}) {
                require(std::any_of(saved->accounts.begin(), saved->accounts.end(), [&](const auto& account) {
                    return account.user_id == runtime->session()->authentication().user_id
                        && account.session_id == runtime->session()->authentication().session_id;
                }), "Pre-lock catalogue did not retain an original authenticated credential");
            }
        }
        const auto alice_key = QString::fromStdString(alice->session()->key());
        const auto alice_cache = QString::fromStdString(alice->view.cache_file);
        QPointer<QWidget> live_drawer;
        QPointer<QPushButton> live_row;
        const auto observe_pending_drawer = [&] {
            require(wait_for([&] { return QFile::exists(folder.filePath("runtime-inactive-logout-held")); }),
                    "Real inactive logout did not reach the owned reply barrier");
            live_drawer = actions.open_drawer();
            require(live_drawer && wait_for([&] { return live_drawer->x() == 0; }),
                    "Pending logout drawer missing");
            for (auto* candidate : live_drawer->findChildren<QPushButton*>("drawerAccountRow")) {
                if (candidate->property("savedAccountKey").toString() == alice_key) {
                    live_row = candidate;
                }
            }
            require(live_row && !live_row->isEnabled() && alice->property("logoutPending").toBool(),
                    "Pending target remained available for transport replacement");
            live_row->click();
            require(actions.user() == "u_bob" && actions.client() == bob_provider,
                    "Pending target activation changed the current account");
        };
        const auto choose_logout = [&](bool confirm, const QString& frame) {
            bool answered = false;
            bool valid = false;
            const auto names = choose_account_context_action(actions, alice, "accountLogOut",
                frame + "-menu", [&] {
                    QTimer::singleShot(0, actions.host, [&] {
                        auto* dialog = actions.active_dialog();
                        auto* text = dialog ? dialog->findChild<QTextBrowser*>("nativeMessageText") : nullptr;
                        if (!dialog || !text || !text->toPlainText().contains("Alice")) {
                            if (dialog) {
                                dialog->reject();
                            }
                            return;
                        }
                        valid = dialog->grab().save(folder.filePath(frame + ".png"));
                        for (auto* button : dialog->findChildren<QPushButton*>()) {
                            const auto expected = confirm ? QMessageBox::Yes : QMessageBox::No;
                            if (button->property("nativeStandardButton").toInt() == int(expected)) {
                                valid = valid && (!confirm || button->property("nativeMessageAttention").toBool());
                                answered = true;
                                button->click();
                                return;
                            }
                        }
                        dialog->reject();
                    });
                });
            require(names == QStringList {
                        "accountNewWindow", "accountWindowSeparator", "accountCopyEmail",
                        "accountActivate", "accountMarkAllRead", "accountLogOut"
                    } && answered && valid, "Actual named inactive logout menu/confirmation was not used");
        };
        choose_logout(false, "runtime-inactive-logout-cancel");
        mark("runtime-inactive-logout-cancelled");
        require(actions.runtime("u_alice") == alice && alice->session()->valid()
                    && !alice->property("logoutPending").toBool() && actions.user() == "u_bob"
                    && alice_provider->profile_get().ok,
                "Cancel retired the target or ended its actual service credential");
        if (scenario == "account-logout-failure") {
            mark("runtime-inactive-logout-reject-arm");
            const auto finished = actions.host->property("retainedLogoutFinished").toInt();
            choose_logout(true, "runtime-inactive-logout-refused-confirm");
            observe_pending_drawer();
            mark("runtime-inactive-logout-release");
            require(wait_for([&] {
                return actions.host->property("retainedLogoutFinished").toInt() > finished;
            }), "Refused inactive logout did not settle");
            require(!actions.host->property("retainedLogoutError").toString().isEmpty()
                        && actions.runtime("u_alice") == alice && alice->session()->valid()
                        && !alice->property("logoutPending").toBool() && alice_provider->profile_get().ok
                        && actions.user() == "u_bob" && actions.client() == bob_provider,
                    "Unconfirmed inactive logout removed data or changed the active account");
            require(live_drawer && live_drawer->isVisible() && live_row && live_row->isEnabled(),
                    "Failed logout left the same visible account row disabled");
            capture("runtime-inactive-logout-failed");
            click_saved_account(actions, alice_key);
            require(wait_for([&] { return actions.user() == "u_alice" && actions.client() == alice_provider; }),
                    "Failed logout left the preserved target unable to activate");
            actions.select_peer("runtime_private_alice");
            require(actions.text() == "Alice private retained draft", "Failed logout lost its private draft");
            click_saved_account(actions, QString::fromStdString(bob->session()->key()));
            require(wait_for([&] { return actions.user() == "u_bob" && actions.client() == bob_provider; }),
                    "Failed logout retry did not restore the original current account");
            mark("runtime-inactive-logout-allow");
        }
        actions.select_peer("conv_alice_bob");
        actions.set_text("Bob current draft before inactive logout");
        require(wait_for([&] {
            const auto draft = bob->desired_drafts().find("conv_alice_bob");
            return draft != bob->desired_drafts().end()
                && draft->text == "Bob current draft before inactive logout" && bob->drafts_idle();
        }), "Remaining account draft did not reach its real service acknowledgement");
        if (scenario == "account-logout-reconnect") {
            alice_provider->disconnect();
            require(alice->session()->owns_identity() && !alice->session()->valid(),
                    "Owned target disconnect changed its retained identity");
        }
        live_drawer.clear();
        live_row.clear();
        const auto finished = actions.host->property("retainedLogoutFinished").toInt();
        choose_logout(true, "runtime-inactive-logout-confirm");
        if (scenario == "account-logout" || locked_logout) {
            observe_pending_drawer();
            if (locked_logout) {
                actions.lock_fixture();
                require(actions.locked(), "Actual inactive logout desktop did not lock");
                if (abrupt_locked_restart) {
                    locked_catalogue_hash = catalogue_hash();
                }
            }
            mark("runtime-inactive-logout-release");
        }
        require(wait_for([&] {
            return actions.host->property("retainedLogoutFinished").toInt() > finished
                && !actions.runtime("u_alice");
        }), "Authoritative inactive logout failed to retire its original target");
        require(actions.host->property("retainedLogoutError").toString().isEmpty()
                    && !alice_provider->is_connected() && bob->session()->valid()
                    && actions.runtime("u_bob") == bob && actions.client() == bob_provider
                    && bob_provider->session_id() == bob_session,
                "Inactive logout failed or terminated/replaced an unrelated account");
        if (locked_logout) {
            require(actions.locked(), "Completed inactive logout unlocked the desktop");
            auto* toast = actions.host->findChild<QLabel*>("nativeToast");
            require(toast && !toast->isVisible(), "Late logout feedback appeared over the locked desktop");
            capture("runtime-inactive-logout-locked");
            if (abrupt_locked_restart) {
                const auto after_hash = catalogue_hash();
                require(!locked_catalogue_hash.isEmpty() && after_hash == locked_catalogue_hash,
                        "Locked authoritative logout changed the encrypted catalogue before unlock");
                const auto draft = bob->desired_drafts().constFind("conv_alice_bob");
                require(draft != bob->desired_drafts().cend()
                            && draft->text == "Bob current draft before inactive logout" && bob->drafts_idle(),
                        "Locked logout lost the remaining acknowledged draft before termination");
                const QJsonObject proof{
                    {"phase", "prepare"},
                    {"case", scenario},
                    {"pid", QCoreApplication::applicationPid()},
                    {"application_path", QFileInfo(QCoreApplication::applicationFilePath()).canonicalFilePath()},
                    {"evidence_directory", QFileInfo(folder.absolutePath()).canonicalFilePath()},
                    {"compiled_qt", QString::fromLatin1(QT_VERSION_STR)},
                    {"runtime_qt", QString::fromLatin1(qVersion())},
                    {"platform", QGuiApplication::platformName()},
                    {"prelock_saved_count", prelock_saved_count},
                    {"catalogue_before", QString::fromLatin1(locked_catalogue_hash)},
                    {"catalogue_after", QString::fromLatin1(after_hash)},
                    {"locked", actions.locked()},
                    {"alice_retired", !actions.runtime("u_alice")},
                    {"bob_original_binding", actions.client() == bob_provider
                        && bob_provider->session_id() == bob_session && bob->session()->valid()},
                    {"bob_canonical_owner", actions.canonical_shared()},
                    {"toast_hidden", !toast->isVisible()},
                };
                std::cout << "[fixture] locked authoritative logout ready for owned termination\n" << std::flush;
                QSaveFile ready(folder.filePath("runtime-locked-kill-ready.json"));
                const auto encoded = QJsonDocument(proof).toJson();
                require(ready.open(QIODevice::WriteOnly) && ready.write(encoded) == encoded.size() && ready.commit(),
                        "Owned locked termination proof could not be committed");
                QEventLoop hold;
                QTimer::singleShot(15000, &hold, &QEventLoop::quit);
                hold.exec();
                throw std::runtime_error("Owned driver did not terminate the locked client after its proof");
            }
            actions.unlock_fixture();
            require(wait_for([&] { return !actions.locked() && actions.user() == "u_bob"; }),
                    "Actual unlock did not flush the confirmed target forget");
        }
        require(actions.text() == "Bob current draft before inactive logout" && QFile::exists(alice_cache),
                "Inactive logout lost current draft or changed the existing encrypted-cache policy");
        if (scenario == "account-logout") {
            require(live_drawer && live_drawer->isVisible() && (!live_row || !live_row->isVisible()),
                    "Successful logout retained its target in the same visible drawer");
        }
        auto* drawer = actions.open_drawer();
        require(drawer && wait_for([&] { return drawer->x() == 0; }), "Completed logout drawer missing");
        const auto rows = drawer->findChildren<QPushButton*>("drawerAccountRow");
        require(std::none_of(rows.begin(), rows.end(), [](auto* row) { return row->isVisible(); }),
                "Confirmed inactive logout retained its saved row");
        capture("runtime-inactive-logout-complete");
        mark("runtime-inactive-logout-complete");
        if (account_windows) {
            require(wait_for([&] {
                return (!separate_account || !separate_account->isVisible())
                    && (!separate_archive || !separate_archive->isVisible());
            }) && actions.primary_count() == 1 && actions.primary_window("u_bob") == actions.host,
                    "Inactive logout left the target primary/archive alive or unregistered Bob");
            capture_window(actions.host, "runtime-windows-terminal-bob");
            window_report("prepare");
        }
        std::cout << "[ok] actual inactive account logout preserves current owner and durable remaining session\n";
        return;
    }
    if (scenario == "account-menu") {
        struct RestoreClipboard {
            std::unique_ptr<QMimeData> mime = std::make_unique<QMimeData>();
            ~RestoreClipboard() { QApplication::clipboard()->setMimeData(mime.release()); }
        } restore_clipboard;
        if (const auto* original = QApplication::clipboard()->mimeData()) {
            for (const auto& format : original->formats()) {
                restore_clipboard.mime->setData(format, original->data(format));
            }
        }
        const auto profile = alice_provider->profile_get();
        require(profile.ok && profile.user_id == "u_alice" && !profile.email.empty(),
                "Actual owning email fixture missing");
        const auto choose_action = [&](const std::shared_ptr<AccountRuntime>& runtime,
                const QString& object_name, const QString& frame) {
            return choose_account_context_action(actions, runtime, object_name, frame);
        };
        const auto copy_finished = [&] { return actions.host->property("accountEmailCopyFinished").toInt(); };
        const QString sentinel = "Owned clipboard must survive a rejected account response";
        QApplication::clipboard()->setText(sentinel);
        mark("runtime-account-copy-invalid-arm");
        auto finished = copy_finished();
        const auto names = choose_action(alice, "accountCopyEmail", "runtime-inactive-account-menu");
        require(names == QStringList {"accountNewWindow", "accountWindowSeparator", "accountCopyEmail",
                    "accountActivate", "accountMarkAllRead", "accountLogOut"},
                "Inactive account context action order differs from the reference subset");
        require(wait_for([&] { return copy_finished() > finished; })
                    && QFile::exists(folder.filePath("runtime-account-copy-invalid-replied"))
                    && QApplication::clipboard()->text() == sentinel,
                "Foreign owning profile changed the clipboard");
        mark("runtime-account-copy-empty-arm");
        finished = copy_finished();
        choose_action(alice, "accountCopyEmail", {});
        require(wait_for([&] { return copy_finished() > finished; })
                    && QFile::exists(folder.filePath("runtime-account-copy-empty-replied"))
                    && QApplication::clipboard()->text() == sentinel,
                "Missing email was copied from a stale alias or cleared the clipboard");
        finished = copy_finished();
        choose_action(alice, "accountCopyEmail", {});
        require(wait_for([&] { return copy_finished() > finished; })
                    && QApplication::clipboard()->text() == QString::fromStdString(profile.email)
                    && actions.user() == "u_bob" && actions.client() == bob_provider,
                "Inactive email copy failed its explicit retry or changed the active account");
        QApplication::clipboard()->setText(sentinel);
        mark("runtime-account-copy-lock-arm");
        finished = copy_finished();
        choose_action(alice, "accountCopyEmail", {});
        require(wait_for([&] { return QFile::exists(folder.filePath("runtime-account-copy-held")); }),
                "Actual email response did not reach the owned lock barrier");
        actions.lock_fixture();
        require(actions.locked(), "Actual desktop did not lock before the email reply");
        mark("runtime-account-copy-release");
        require(wait_for([&] { return copy_finished() > finished; })
                    && QApplication::clipboard()->text() == sentinel && actions.locked(),
                "Locked desktop accepted a late email copy or unlocked itself");
        capture("runtime-account-copy-locked");
        actions.unlock_fixture();
        require(wait_for([&] { return !actions.locked() && actions.user() == "u_bob"; }),
                "Actual email-copy lock fixture did not restore the owning desktop");
        choose_action(alice, "accountActivate", {});
        require(wait_for([&] { return actions.user() == "u_alice" && actions.client() == alice_provider; }),
                "Inactive account Activate did not reuse its retained provider");
        actions.select_peer("runtime_private_alice");
        require(actions.text() == "Alice private retained draft" && actions.canonical_shared()
                    && bob->session()->valid() && bob_provider->session_id() == bob_session,
                "Account activation lost its draft or changed the other retained account");
        capture("runtime-account-context-activated");
        const auto read_finished = actions.host->property("accountAllReadFinished").toInt();
        choose_action(alice, "accountMarkAllRead", {});
        require(wait_for([&] { return actions.host->property("accountAllReadFinished").toInt() > read_finished; })
                    && actions.host->property("accountAllReadFailures").toInt() == 0,
                "Actual current account read-all did not establish the zero-unread menu boundary");
        finished = copy_finished();
        const auto empty_names = choose_action(alice, "accountCopyEmail", "runtime-current-account-empty-menu");
        require(empty_names == QStringList {"accountCopyEmail"},
                "Current zero-unread account hid Copy or retained Activate/read-all");
        require(wait_for([&] { return copy_finished() > finished; })
                    && QApplication::clipboard()->text() == QString::fromStdString(profile.email),
                "Current zero-unread account could not copy its authenticated email");
        capture("runtime-account-context-complete");
        mark("runtime-account-context-complete");
        std::cout << "[ok] actual account context identity/retry/lock/activation/zero-unread paths\n";
        return;
    }
    if (scenario == "read-all") {
        // Deliberately opposite settings detect accidental wiring to the folder counter.
        QSettings().setValue("notifications/Include muted chats in unread count", false);
        QSettings().setValue("notifications/include_muted_folder_chats", true);
        require(wait_for([&] { return alice->session()->notification_rules() && bob->session()->notification_rules(); }),
                "Owning notification rules did not load for read-all");
        const auto plain = bob_provider->send_message("runtime_read_all_muted", "Read-all excluded muted message");
        const auto mentioned = bob_provider->send_message("runtime_read_all_mention", "Read-all @alice exception");
        require(plain.ok && mentioned.ok, "Actual muted read-all setup send failed");
        require(wait_for([&] {
            const auto* muted = conversation(alice->session()->store(), "runtime_read_all_muted");
            const auto* mention = conversation(alice->session()->store(), "runtime_read_all_mention");
            return muted && muted->unread_count == 1 && mention && mention->unread_count == 1
                && mention->mention_state && mention->mention_state->unread_count == 1;
        }), "Actual muted ordinary and mention unread states missing");
        const auto scope = alice->session()->store().account_scope();
        const auto archived = alice_provider->set_conversation_archived("conv_alice_bob", true);
        require(alice->session()->settle_preferences(scope, "conv_alice_bob", archived),
                "Actual read-all archive setup failed");
        const auto reminder = alice_provider->set_conversation_unread_mark("runtime_private_alice", true);
        require(alice->session()->settle_preferences(scope, "runtime_private_alice", reminder),
                "Actual read-all empty reminder setup failed");
        auto* drawer = actions.open_drawer();
        require(drawer && wait_for([&] { return drawer->x() == 0; }), "Read-all drawer missing");
        QPushButton* row = nullptr;
        for (auto* candidate : drawer->findChildren<QPushButton*>("drawerAccountRow")) {
            if (candidate->property("savedAccountKey").toString() == QString::fromStdString(alice->session()->key())) {
                row = candidate;
            }
        }
        require(row, "Inactive read-all account row missing");
        const auto choose_read_all = [&](QPushButton* row, const QString& capture_name) {
            require(row && row->isVisible(), "Actual read-all row is not visible");
            bool selected = false;
            QTimer timeout;
            timeout.setSingleShot(true);
            QObject::connect(&timeout, &QTimer::timeout, actions.host, [] {
                if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
                    menu->close();
                }
            });
            QTimer::singleShot(0, actions.host, [&] {
                auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                if (!menu || menu->objectName() != "accountReadContextMenu") {
                    return;
                }
                for (auto* action : menu->actions()) {
                    if (action->objectName() == "accountMarkAllRead" && action->isEnabled()) {
                        selected = menu->grab().save(folder.filePath(capture_name + ".png"));
                        menu->close();
                        action->trigger();
                        break;
                    }
                }
            });
            const auto finished = actions.host->property("accountAllReadFinished").toInt();
            timeout.start(1500);
            QContextMenuEvent event(QContextMenuEvent::Mouse, QPoint(20, 20), row->mapToGlobal(QPoint(20, 20)));
            QApplication::sendEvent(row, &event);
            timeout.stop();
            require(selected, "Actual inactive-account context action was not selected");
            require(wait_for([&] { return actions.host->property("accountAllReadFinished").toInt() > finished; }),
                    "Actual account read-all completion missing");
            require(actions.host->property("accountAllReadFailures").toInt() == 0,
                    "Actual account read-all reported failed receipts");
        };
        choose_read_all(row, "runtime-account-read-menu");
        require(actions.user() == "u_bob" && actions.client() == bob_provider,
                "Inactive account read-all activated or replaced Bob");
        const auto* archive = conversation(alice->session()->store(), "conv_alice_bob");
        const auto* empty = conversation(alice->session()->store(), "runtime_private_alice");
        require(archive && archive->archived && archive->unread_count == 0 && !archive->unread_mark
                    && empty && empty->messages.empty() && !empty->unread_mark,
                "Real archive/empty reminder receipts did not settle in inactive owner");
        const auto* muted = conversation(alice->session()->store(), "runtime_read_all_muted");
        const auto* mention = conversation(alice->session()->store(), "runtime_read_all_mention");
        require(muted && muted->unread_count == 1 && mention && mention->unread_count == 0
                    && mention->mention_state && mention->mention_state->unread_count == 1,
                "Global counter mute preference or independent mention state was ignored");
        capture("runtime-after-account-read-all");
        mark("runtime-account-read-all-complete");
        const auto bob_scope = bob->session()->store().account_scope();
        const auto current_reminder = bob_provider->set_conversation_unread_mark("runtime_private_bob", true);
        require(bob->session()->settle_preferences(bob_scope, "runtime_private_bob", current_reminder),
                "Actual current account reminder setup failed");
        choose_read_all(drawer->findChild<QPushButton*>("drawerAccountCurrent"), "runtime-current-account-read-menu");
        const auto* current_empty = conversation(bob->session()->store(), "runtime_private_bob");
        require(current_empty && !current_empty->unread_mark && current_empty->messages.empty(),
                "Current account read-all failed to clear its own empty reminder");
        require(actions.user() == "u_bob" && actions.client() == bob_provider,
                "Current account read-all replaced the active provider");
        capture("runtime-after-current-account-read-all");
        click_saved_account(actions, QString::fromStdString(alice->session()->key()));
        require(wait_for([&] { return actions.user() == "u_alice" && actions.client() == alice_provider; }),
                "Archive read-all owner did not activate");
        actions.select_peer("runtime_private_alice");
        const auto archive_muted = alice_provider->set_conversation_archived("runtime_read_all_muted", true);
        require(alice->session()->settle_preferences(scope, "runtime_read_all_muted", archive_muted),
                "Actual muted archive setup failed");
        actions.refresh_unread();
        capture("runtime-before-archive-read-all");
        const auto archive_finished = actions.host->property("archiveReadFinished").toInt();
        actions.read_archive(nullptr);
        require(wait_for([&] { return actions.host->property("archiveReadFinished").toInt() > archive_finished; }),
                "Actual archive context read completion missing");
        require(actions.host->property("accountAllReadFailures").toInt() == 0,
                "Actual archive read-all reported failed receipts");
        const auto* archived_muted = conversation(alice->session()->store(), "runtime_read_all_muted");
        require(archived_muted && archived_muted->archived && archived_muted->unread_count == 0,
                "Archive action failed to include muted unread chats as in the reference");
        capture("runtime-after-archive-read-all");
        std::cout << "[ok] actual inactive-account context read-all includes archive and empty manual mark\n";
        return;
    }
    if (scenario == "mentions") {
        const std::string group = "runtime_mentions";
        QSettings().setValue("notifications/Include muted chats in unread count", false);
        QSettings().setValue("notifications/Count unread messages", true);
        actions.select_peer(QString::fromStdString(group));
        actions.set_text("Native group @alice");
        actions.send();
        const auto group_state = [&]() -> const chat::Conversation* {
            return conversation(alice->session()->store(), group);
        };
        require(wait_for([&] {
            const auto* peer = group_state();
            return peer && peer->mention_state && peer->mention_state->user_id == "u_alice"
                && peer->mention_state->unread_count == 1 && peer->muted_until_ms == -1;
        }), "Inactive muted group mention did not reach its owning canonical state");
        const auto* ordinary = conversation(alice->session()->store(), "conv_alice_bob");
        require(ordinary && !ordinary->last_message_id.empty(), "Ordinary read baseline missing");
        const auto ordinary_read = alice_provider->mark_read_with_state(
            "conv_alice_bob", ordinary->last_message_id);
        require(alice->session()->settle_read(alice->session()->store().account_scope(),
                    "conv_alice_bob", ordinary_read), "Real inactive ordinary read did not settle");
        actions.refresh_unread();
        require(actions.unread_count() == 0,
                "Ordinary tray counter did not exclude the actually muted group");
        // Isolate a mention-only account. The source subtracts aggregate mentions
        // before muted messages; it is not ordinary badge + mention count.
        verify_drawer_badges(1, false, "runtime-mentions-drawer");
        close_badge_drawer();
        click_saved_account(actions, QString::fromStdString(alice->session()->key()));
        require(wait_for([&] { return actions.user() == "u_alice" && actions.canonical_shared(); }),
                "Mention recipient account did not activate");
        actions.select_peer("runtime_private_alice");
        actions.focus();
        require(wait_for([&] { return actions.list_mention(QString::fromStdString(group)).value_or(false); }),
                "Actual sidebar did not show the authoritative mention role");
        capture("runtime-mentions-unread");
        actions.open_peer(actions.host, QString::fromStdString(group));
        require(wait_for([&] {
            const auto* peer = group_state();
            return peer && peer->mention_state && peer->mention_state->unread_count == 0
                && alice->mention_reads->idle();
        }), "Actual visible text did not send and settle its own mention receipt");
        capture("runtime-mentions-text-read");
        const auto wav = QByteArray::fromBase64(config["mention_voice_wav"].toString().toLatin1());
        require(!wav.isEmpty(), "Owned playable voice fixture missing");
        media::DocumentMedia attributes;
        attributes.kind = media::DocumentMediaKind::Voice;
        attributes.duration_ms = 200;
        const auto voice = bob_provider->send_attachment_with_document_media(
            group, "Voice @alice", "mention.wav", "audio/wav",
            std::string(wav.constData(), static_cast<std::size_t>(wav.size())), attributes);
        require(voice.ok, "Actual other-account SDK voice mention delivery failed");
        const auto voice_row = [&]() -> const chat::Message* {
            const auto* peer = group_state();
            if (!peer) {
                return nullptr;
            }
            const auto found = std::find_if(peer->messages.begin(), peer->messages.end(), [&](const auto& row) {
                return row.message_id == voice.message_id;
            });
            return found == peer->messages.end() ? nullptr : &*found;
        };
        require(wait_for([&] {
            const auto* row = voice_row();
            return row && row->mention_status && row->mention_status->unread
                && row->media_unread == std::optional<bool>(true);
        }), "Incoming voice mention did not preserve unheard state");
        QElapsedTimer visible;
        visible.start();
        require(wait_for([&] { return visible.elapsed() >= 400; }, 1000), "Voice visibility interval missing");
        require(voice_row() && voice_row()->mention_status->unread
                    && voice_row()->media_unread == std::optional<bool>(true),
                "Visibility incorrectly consumed an unheard voice mention");
        capture("runtime-mentions-voice-unheard");
        QSaveFile intent(folder.filePath("runtime-mention-voice.json"));
        const auto payload = QJsonDocument(QJsonObject{
            {"conversation_id", QString::fromStdString(group)},
            {"message_id", QString::fromStdString(voice.message_id)},
            {"attachment_id", QString::fromStdString(voice.attachment_id)},
        }).toJson();
        require(intent.open(QIODevice::WriteOnly) && intent.write(payload) == payload.size() && intent.commit(),
                "Remote-device media receipt coordination failed");
        require(wait_for([&] {
            const auto* row = voice_row();
            return QFile::exists(folder.filePath("runtime-mention-media-read-done"))
                && row && row->mention_status && !row->mention_status->unread
                && row->media_unread == std::optional<bool>(false)
                && group_state()->mention_state->unread_count == 0;
        }), "Actual other-session media receipt did not clear the owning voice mention");
        const auto own_voice = bob_provider->send_attachment_with_document_media(
            group, "Own voice @alice", "own-mention.wav", "audio/wav",
            std::string(wav.constData(), static_cast<std::size_t>(wav.size())), attributes);
        require(own_voice.ok && wait_for([&] {
            const auto* peer = group_state();
            return peer && peer->mention_state && peer->mention_state->unread_count == 1;
        }), "Current-session media receipt baseline did not reach its owning view");
        capture("runtime-mentions-own-unheard");
        const auto own_receipt = alice_provider->mark_message_media_read(
            {group, own_voice.message_id, own_voice.attachment_id});
        require(own_receipt.ok && alice->session()->store().apply_media_read(own_receipt),
                "Current-session SDK media receipt did not confirm the actual body");
        require(wait_for([&] {
            const auto* peer = group_state();
            return peer && peer->mention_state && peer->mention_state->unread_count == 0;
        }), "The actual media-reader SID did not receive its own private mention count");
        capture("runtime-after-mentions");
        std::cout << "[ok] real muted-group inactive badge/sidebar/text visibility and current/other-SID media mentions\n";
        return;
    }
    if (scenario == "badge-policy") {
        require(wait_for([&] {
            const auto* rules = alice->session()->notification_rules();
            return rules && !rules->categories.at("private") && actions.unread_muted();
        }), "Inactive account category policy did not classify the actual Root badge as muted");
        const auto total = actions.unread_count();
        require(total > 0 && actions.user() == "u_bob", "Badge policy has no real inactive unread baseline");
        verify_drawer_badges(total, true, "runtime-drawer-muted-push");
        QSettings prefs;
        const auto include_key = "notifications/Include muted chats in unread count";
        prefs.setValue(include_key, false);
        actions.refresh_unread();
        require(actions.unread_count() == 0, "Category-muted inactive unread survived badge exclusion");
        verify_drawer_badges(0, false, "runtime-drawer-muted-excluded");
        prefs.setValue(include_key, true);
        actions.refresh_unread();
        const auto controller = backend::make_backend("project");
        require(controller && controller->connect(alice->connection().host, alice->connection().port),
                "Owned other-device badge policy connection failed");
        const auto controller_auth = controller->login("alice", "alice_pw", "connection-fixture-alice");
        require(controller_auth.ok && controller_auth.session_id != alice_session
            && controller_auth.session_id != bob_session, "Policy controller reused a desktop credential");
        const auto stale = *alice->session()->notification_rules();
        const auto change = [&](backend::NotificationRulesUpdate request) {
            request.revision = controller->notification_rules().revision;
            const auto result = controller->notification_rules(request);
            require(result.ok, "Actual retained-account notification update failed");
            require(wait_for([&] {
                const auto* accepted = alice->session()->notification_rules();
                return accepted && accepted->revision == result.revision;
            }), "Private rules push did not update its inactive account owner");
            require(actions.user() == "u_bob" && actions.client() == bob_provider,
                    "Background policy data changed the active desktop actor/provider");
        };
        backend::NotificationRulesUpdate request;
        backend::NotificationException exception;
        exception.conversation_id = "conv_alice_bob";
        exception.category = "private";
        exception.muted_until_ms = 0;
        exception.inherit_sound = true;
        request.exceptions.push_back(exception);
        change(request);
        require(actions.unread_count() == total && !actions.unread_muted(),
                "An explicit unmute did not override the muted account category in Root badge");
        verify_drawer_badges(total, false, "runtime-drawer-rules-unmuted");
        prefs.setValue(include_key, false);
        actions.refresh_unread();
        require(actions.unread_count() == total, "Explicitly unmuted inactive unread was excluded");
        prefs.setValue(include_key, true);
        request = {};
        request.category = "private";
        request.clear_exceptions = true;
        request.category_muted_until_ms = QDateTime::currentMSecsSinceEpoch() + 2500;
        change(request);
        require(actions.unread_muted(), "A timed category mute did not classify the inactive badge");
        verify_drawer_badges(total, true, "runtime-drawer-timed-mute");
        require(!alice->session()->settle_notification_rules(alice->session()->store().account_scope(), stale),
                "An old captured GET overwrote a newer accepted private push");
        require(wait_for([&] {
            actions.refresh_unread();
            return !actions.unread_muted() && actions.unread_count() == total;
        }, 6000), "Timed category mute did not expire locally without another rules fetch");
        verify_drawer_badges(total, false, "runtime-drawer-expired-mute");
        request = {};
        request.category = "private";
        request.enabled = false;
        change(request);
        require(actions.unread_muted(), "Restored durable category mute did not reach Root badge");
        verify_drawer_badges(total, true, "runtime-drawer-restored-mute");
        close_badge_drawer();
        require(controller->end_current_session().ok, "Owned policy controller credential cleanup failed");
        controller->disconnect();
        capture("runtime-after-badge-policy");
    }
    if (scenario.startsWith("auto-read")) {
        const auto wait_ack = [&](const std::shared_ptr<AccountRuntime>& runtime, const std::string& target) {
            require(wait_for([&] {
                return runtime->reads_idle() && read_marker(runtime, "conv_alice_bob") == target;
            }), "Automatic visible read did not settle its owning canonical session");
        };
        if (scenario == "auto-read-visibility") {
            const auto unseen = [&](const std::string& target) {
                require(wait_for([&] {
                    const auto* peer = conversation(bob->session()->store(), "conv_alice_bob");
                    return peer && std::any_of(peer->messages.begin(), peer->messages.end(), [&](const auto& message) {
                        return message.message_id == target;
                    });
                }), "The actual unseen ordinary message did not arrive");
                QElapsedTimer settle;
                settle.start();
                wait_for([&] { return settle.elapsed() >= 350; }, 700);
                require(bob->reads_idle() && read_marker(bob, "conv_alice_bob") != target,
                        "A hidden, scrolled, minimized, locked or scheduled view acknowledged unseen history");
            };
            const auto send = [&](const std::string& text) {
                const auto result = alice_provider->send_message("conv_alice_bob", text);
                require(result.ok, "The owned visibility sender could not deliver an actual message");
                return result.message_id;
            };
            mark("runtime-auto-hidden-arm");
            actions.host->hide();
            qApp->processEvents();
            std::string hidden;
            for (int index = 0; index < 45; ++index) {
                hidden = send("Runtime hidden ordinary " + std::to_string(index));
                // Exercise the real limiter at its supported sustained rate.
                QThread::msleep(220);
                qApp->processEvents();
            }
            unseen(hidden);
            mark("runtime-auto-hidden-release");
            actions.focus();
            actions.select_peer("conv_alice_bob");
            actions.timeline()->scrollToBottom();
            wait_ack(bob, hidden);

            auto* scroll = actions.timeline()->verticalScrollBar();
            require(wait_for([&] { return scroll->maximum() > 0; }), "The old-history fixture did not overflow");
            scroll->setValue(0);
            qApp->processEvents();
            mark("runtime-auto-scroll-arm");
            const auto scrolled = send("Runtime scrolled ordinary unread");
            unseen(scrolled);
            require(scroll->value() < scroll->maximum() - 2, "Incoming data unexpectedly moved old-history scrolling");
            mark("runtime-auto-scroll-release");
            actions.timeline()->scrollToBottom();
            wait_ack(bob, scrolled);

            mark("runtime-auto-minimized-arm");
            actions.host->showMinimized();
            require(wait_for([&] { return actions.host->isMinimized(); }), "The actual window did not minimize");
            const auto minimized = send("Runtime minimized ordinary unread");
            unseen(minimized);
            mark("runtime-auto-minimized-release");
            actions.focus();
            actions.select_peer("conv_alice_bob");
            actions.timeline()->scrollToBottom();
            wait_ack(bob, minimized);

            actions.lock_fixture();
            require(wait_for([&] { return actions.locked(); }), "The actual local lock did not activate");
            mark("runtime-auto-locked-arm");
            const auto locked = send("Runtime locked ordinary unread");
            unseen(locked);
            auto* password = actions.host->findChild<QLineEdit*>("localUnlockPasscode");
            auto* submit = actions.host->findChild<QPushButton*>("localUnlockSubmit");
            require(password && submit && password->isVisible(), "The actual local unlock form is unavailable");
            mark("runtime-auto-locked-release");
            password->setText("Owned-runtime-154");
            submit->click();
            require(wait_for([&] { return !actions.locked(); }), "The actual local passcode did not unlock");
            actions.focus();
            actions.select_peer("conv_alice_bob");
            actions.timeline()->scrollToBottom();
            wait_ack(bob, locked);

            const auto scheduled_id = config["scheduled_message_id"].toString();
            auto* scheduled = actions.host->findChild<QToolButton*>("composerScheduled");
            require(!scheduled_id.isEmpty() && scheduled
                        && wait_for([&] { return scheduled->isVisible(); }),
                    "The owned scheduled-history entry is unavailable");
            scheduled->click();
            require(wait_for([&] {
                auto* model = actions.timeline()->model();
                return !model->match(model->index(0, 0), BubbleMessageModel::MessageIdRole,
                                     scheduled_id, 1, Qt::MatchExactly).isEmpty();
            }), "The actual scheduled pane did not show its owned entry");
            mark("runtime-auto-scheduled-arm");
            const auto queued = send("Runtime scheduled-view ordinary unread");
            unseen(queued);
            mark("runtime-auto-scheduled-release");
            actions.leave_scheduled();
            actions.focus();
            actions.timeline()->scrollToBottom();
            wait_ack(bob, queued);
            capture("runtime-after-auto-read-visibility");
        } else {
            click_saved_account(actions, QString::fromStdString(alice->session()->key()));
            require(wait_for([&] { return actions.user() == "u_alice" && actions.client() == alice_provider; }),
                    "The actual automatic-read account did not activate");
            actions.focus();
            const auto* target = conversation(alice->session()->store(), "conv_alice_bob");
            require(target && target->unread_count == unread + 1, "The unseen automatic-read target was cleared early");
            const auto target_id = target->last_message_id;
            mark("runtime-auto-read-arm");
            QPointer<QWidget> archive;
            if (scenario == "auto-read-archive") {
                archive = actions.open_archive_peer("conv_alice_bob");
                require(archive && wait_for([&] { return archive->isVisible() && archive->isActiveWindow(); }),
                        "The actual Archive window did not become readable");
            } else {
                actions.select_peer("conv_alice_bob");
                actions.timeline()->scrollToBottom();
            }
            if (scenario == "auto-read-switch") {
                require(wait_for([&] { return QFile::exists(folder.filePath("runtime-auto-reply-held")); }),
                        "The automatic read did not reach its actual persisted reply");
                actions.select_peer("runtime_private_alice");
                click_saved_account(actions, QString::fromStdString(bob->session()->key()));
                require(wait_for([&] { return actions.user() == "u_bob" && actions.client() == bob_provider; }),
                        "The actual account did not switch while a visible read was pending");
                actions.focus();
                actions.select_peer("conv_alice_bob");
                actions.set_text("Runtime unread after automatic read");
                actions.send();
                require(wait_for([&] {
                    const auto* peer = conversation(alice->session()->store(), "conv_alice_bob");
                    return peer && peer->unread_count == 1 && std::any_of(peer->messages.begin(), peer->messages.end(),
                        [](const auto& message) { return message.text == "Runtime unread after automatic read"; });
                }), "The inactive account did not receive the actual newer unread before the old reply");
                mark("runtime-auto-reply-release");
                wait_ack(alice, target_id);
                require(conversation(alice->session()->store(), "conv_alice_bob")->unread_count == 1
                            && actions.user() == "u_bob" && actions.client() == bob_provider,
                        "Old automatic read completion erased newer unread or changed the visible account");
                capture("runtime-after-auto-read-switch");
            } else {
                wait_ack(alice, target_id);
                require(conversation(alice->session()->store(), "conv_alice_bob")->unread_count == 0,
                        "Actual visible automatic read did not clear the acknowledged ordinary inbox");
                if (scenario == "auto-read-retry") {
                    require(QFile::exists(folder.filePath("runtime-auto-read-failed")),
                            "The actual durable write failure was not exercised");
                }
                if (scenario == "auto-read-archive") {
                    require(archive && archive->isVisible(), "Archive closed before read acceptance");
                    require(archive->grab().save(folder.filePath("runtime-after-auto-read-archive.png")),
                            "The actual Archive read image could not be retained");
                    archive->close();
                    require(wait_for([&] { return !archive || !archive->isVisible(); }), "Archive did not close");
                    actions.focus();
                } else {
                    capture(QStringLiteral("runtime-after-") + scenario);
                }
                actions.select_peer("runtime_private_alice");
                click_saved_account(actions, QString::fromStdString(bob->session()->key()));
                require(wait_for([&] { return actions.user() == "u_bob" && actions.client() == bob_provider; }),
                        "The automatic read replaced the retained Bob provider on return");
            }
        }
    }
    if (scenario.startsWith("mute-")) {
        const bool failure = scenario == "mute-failure";
        const bool legacy = scenario == "mute-legacy";
        const bool intent_case = scenario == "mute-controls";
        const bool closed_archive = scenario == "mute-archive-closed";
        const bool archive_case = scenario == "mute-archive" || closed_archive;
        const bool inherited_case = scenario == "mute-inherited";
        const QString target("runtime_private_alice");
        click_saved_account(actions, QString::fromStdString(alice->session()->key()));
        require(wait_for([&] { return actions.user() == "u_alice" && actions.client() == alice_provider; }),
            "Mute workflow did not activate its retained owning account");
        actions.select_peer("conv_alice_bob");
        actions.focus();
        const auto current = [&] { return conversation(alice->session()->store(), target.toStdString()); };
        require(current(), "Owned private mute target is unavailable");
        const auto initial_version = current()->preference_version;
        const auto read_before = read_marker(alice, target.toStdString());
        QPointer<QWidget> archive;
        QWidget* source = nullptr;
        if (archive_case) {
            actions.flag_menu(nullptr, target, "Archive chat");
            require(wait_for([&] { return current()->archived; }), "Mute target did not reach real Archive");
            archive = actions.open_archive_peer(target);
            source = archive;
        }
        const auto select = [&](const QString& label) { return actions.mute_menu(source, target, label); };
        if (inherited_case) {
            const auto list_muted = [&] {
                return actions.list_muted(target).value_or(false);
            };
            require(wait_for(list_muted) && select({}).root_text == "Unmute",
                "Disabled group category did not reach the actual clicked-peer mute menu/list");
            require(current()->muted_until_ms == 0 && current()->preference_version == initial_version,
                "Inherited mute invented an explicit preference mutation");
            require(wait_for([&] { return actions.folder_state().has_value(); }),
                "Inherited mute folder metadata did not load");
            const auto muted_folder = actions.folder_menu(nullptr, target, "runtime-unmuted", false);
            require(muted_folder.present && !muted_folder.checked,
                "Actual folder menu included an inherited-muted group despite exclude-muted");
            select("Unmute");
            require(wait_for([&] { return !list_muted(); }) && current()->preference_version == initial_version,
                "Actual inherited Unmute did not override category or changed scalar version");
            const auto unmuted_folder = actions.folder_menu(nullptr, target, "runtime-unmuted", false);
            require(unmuted_folder.present && unmuted_folder.checked,
                "Actual folder menu did not include the explicitly unmuted group");
            QPointer<QDialog> page = actions.notification_category(nullptr, "Groups");
            auto* rows = page ? page->findChild<QListWidget*>("projectNotificationExceptions") : nullptr;
            require(rows, "Actual category exception list is missing");
            const auto row = [&]() -> QListWidgetItem* {
                for (int index = 0; index < rows->count(); ++index) {
                    auto* item = rows->item(index);
                    if (item->data(Qt::UserRole).toString() == target) {
                        return item;
                    }
                }
                return nullptr;
            };
            require(wait_for([&] { return row() && row()->text().endsWith("\nUnmuted"); }),
                "Actual settings row did not show its explicit unmute");
            require(page->grab().save(folder.filePath("runtime-mute-category-unmuted.png")),
                "Actual inherited exception page could not be retained");
            const auto dialog = [&](const QString& object_name) -> QDialog* {
                for (auto* candidate : actions.host->findChildren<QDialog*>(object_name)) {
                    if (candidate->isVisible()) {
                        return candidate;
                    }
                }
                return nullptr;
            };
            const auto change_mode = [&](const QString& mode_name, bool expected_muted) {
                require(row() && QMetaObject::invokeMethod(rows, "itemActivated", Qt::DirectConnection,
                    Q_ARG(QListWidgetItem*, row())), "Actual exception row activation failed");
                require(wait_for([&] { return dialog("projectNotificationException"); }),
                    "Actual exception editor did not open");
                const QPointer<QDialog> editor = dialog("projectNotificationException");
                auto* mode = editor->findChild<QComboBox*>("notificationExceptionMode");
                auto* save = editor->findChild<QPushButton*>("saveNotificationException");
                require(mode && save && mode->findData(mode_name) >= 0,
                    "Actual exception mode/save controls are missing");
                mode->setCurrentIndex(mode->findData(mode_name));
                save->click();
                require(wait_for([&] {
                    return (!editor || !editor->isVisible()) && list_muted() == expected_muted
                        && row() && row()->text().endsWith(expected_muted ? "\nMuted" : "\nUnmuted");
                }), "Actual settings mute/unmute did not settle rules, scalar and list status together");
            };
            change_mode("muted", true);
            require(current()->muted_until_ms == -1 && current()->preference_version == initial_version + 1,
                "Actual settings mute did not update the private preference snapshot");
            require(page->grab().save(folder.filePath("runtime-mute-category-muted.png")),
                "Actual muted exception page could not be retained");
            change_mode("always", false);
            require(current()->muted_until_ms == 0 && current()->preference_version == initial_version + 2,
                "Actual settings unmute did not clear the old scalar mute");
            auto* clear = page->findChild<QPushButton*>("projectCategoryClearExceptions");
            require(clear && clear->isEnabled(), "Actual category reset action is unavailable");
            clear->click();
            require(wait_for([&] { return dialog("projectCategoryClearConfirm"); }),
                "Actual delete-all-exceptions confirmation did not open");
            auto* confirm = dialog("projectCategoryClearConfirm");
            bool confirmed = false;
            for (auto* button : confirm->findChildren<QAbstractButton*>()) {
                if (button->text().remove('&') == "Delete") {
                    button->click();
                    confirmed = true;
                    break;
                }
            }
            require(confirmed && wait_for([&] { return rows->count() == 0 && list_muted(); }),
                "Actual settings reset did not restore inherited category mute");
            require(page->grab().save(folder.filePath("runtime-mute-category-inherited.png")),
                "Actual reset category page could not be retained");
            page->reject();
            require(wait_for([&] { return !page || !page->isVisible(); }),
                "Actual category page did not close");
            require(select({}).root_text == "Unmute", "Settings reset did not reach the actual Main menu");
            select("Unmute");
            require(wait_for([&] { return !list_muted(); }), "Post-reset inherited Unmute did not persist");
        }
        if (legacy) {
            require(current()->muted_until_ms == -2 && select({}).root_text == "Unmute",
                "Accepted legacy indefinite mute was misrepresented as unmuted or timed");
            select("Unmute");
            require(wait_for([&] { return current()->muted_until_ms == 0; }),
                "Actual legacy indefinite unmute did not persist");
        }
        PeerMuteMenuState menu;
        require(wait_for([&] {
            menu = select({});
            return menu.can_select_tone && menu.can_toggle_sound;
        }), "Actual target mute menu did not load its private sound controls");
        require(menu.root_text == "Mute notifications"
            && menu.labels == QStringList{"Select tone", "Disable sound", "Mute for...", "Mute forever"},
            "Actual row mute submenu differs from source conditional labels/order");
        const int ready_menu_capture = actions.host->property("muteMenuCaptureCount").toInt();
        if (intent_case) {
            const int finished = actions.host->property("accountFlagFinished").toInt();
            actions.host->setProperty("runtimeMuteBeforeTrigger", true);
            actions.host->setProperty("runtimeMuteIntentPeer", target);
            select("Mute forever");
            require(wait_for([&] {
                return actions.host->property("accountFlagFinished").toInt() == finished + 2;
            }), "Actual displayed-intent preference actions did not complete");
            require(current()->muted_until_ms == -1 && current()->preference_version == initial_version + 1,
                "Visible Mute forever reversed an accepted background mute instead of preserving its displayed intent");
            select("Unmute");
            require(wait_for([&] { return current()->muted_until_ms == 0; }),
                "Displayed-intent fixture did not cleanly unmute through the actual menu");
        }
        const auto version_before_controls = current()->preference_version;
        if (failure) {
            const auto finished = actions.host->property("accountFlagFinished").toInt();
            mark("runtime-mute-arm");
            select("Mute forever");
            require(wait_for([&] {
                return actions.host->property("accountFlagFinished").toInt() == finished + 1
                    && QFile::exists(folder.filePath("runtime-mute-failed"));
            }), "Refused actual mute save did not complete its real error path");
            require(!actions.host->property("accountFlagAccepted").toBool()
                && current()->muted_until_ms == 0 && current()->preference_version == initial_version
                && select({}).root_text == "Mute notifications",
                "Refused mute save changed accepted state or its actual menu");
            capture("runtime-mute-failed");
            select("Mute forever");
            require(wait_for([&] { return current()->muted_until_ms == -1; }), "Actual mute retry did not persist");
            select("Unmute");
            require(wait_for([&] { return current()->muted_until_ms == 0; }), "Actual retry cleanup did not unmute");
        }
        const auto sound_enabled = [&] {
            const auto rules = alice_provider->notification_rules();
            require(rules.ok, "Real clicked-peer notification policy read failed");
            return rules.conversation_sound_enabled(target.toStdString(), "groups");
        };
        const auto notification_revision = alice_provider->notification_rules().revision;
        if (closed_archive) {
            mark("runtime-mute-reply-arm");
        }
        select("Disable sound");
        if (closed_archive) {
            require(wait_for([&] { return QFile::exists(folder.filePath("runtime-mute-reply-held")); }),
                "Actual Archive rule save did not reach its held real reply");
            archive->close();
            if (archive) {
                archive->deleteLater();
            }
            require(wait_for([&] {
                if (archive) {
                    QCoreApplication::sendPostedEvents(archive.data(), QEvent::DeferredDelete);
                }
                return archive.isNull();
            }), "Owned Archive source was not destroyed");
            source = nullptr;
            mark("runtime-mute-reply-release");
            require(wait_for([&] {
                const auto rules = actions.notification_rules();
                return rules && !rules->conversation_sound_enabled(target.toStdString(), "groups");
            }), "Accepted closed-source rule result did not settle the matching Root account cache");
            capture("runtime-mute-closed-accepted");
            archive = actions.open_archive_peer(target);
            source = archive;
            require(wait_for([&] { return select({}).labels.contains("Enable sound"); }),
                "Reopened Archive did not use accepted Root notification state");
        }
        require(wait_for([&] { return !sound_enabled(); }), "Actual clicked-peer sound action did not persist");
        require(current()->muted_until_ms == 0 && current()->preference_version == version_before_controls + (failure ? 2 : 0),
            "Sound disabling also muted the conversation or altered its private preference version");
        require(wait_for([&] { return select({}).labels.contains("Enable sound"); }),
            "Accepted peer sound state did not reach the actual mute submenu");
        const auto dialog = [&](const QString& object_name) -> QDialog* {
            auto* owner = source ? source : actions.host;
            for (auto* page : owner->findChildren<QDialog*>(object_name)) {
                if (page->isVisible()) {
                    return page;
                }
            }
            return nullptr;
        };
        const auto press = [](QDialog* page, const QString& label) {
            require(page, "Owned mute/tone dialog is unavailable");
            for (auto* button : page->findChildren<QAbstractButton*>()) {
                if (button->isVisible() && button->text().remove('&') == label) {
                    button->click();
                    return;
                }
            }
            throw std::runtime_error("Actual dialog button is unavailable");
        };
        select("Select tone");
        require(wait_for([&] { return dialog("notificationToneModal"); }), "Actual peer tone dialog did not open");
        QPointer<QDialog> tone = dialog("notificationToneModal");
        auto* default_tone = tone->findChild<QAbstractButton*>("notificationToneDefault");
        require(default_tone, "Actual Default tone option is unavailable");
        default_tone->click();
        press(tone, "Cancel");
        require(wait_for([&] { return !tone || !tone->isVisible(); }), "Actual tone Cancel did not close its card");
        require(!sound_enabled() && alice_provider->notification_rules().revision == notification_revision + 1,
            "Actual tone Cancel saved its draft or changed the private revision");
        select("Select tone");
        require(wait_for([&] { return dialog("notificationToneModal"); }), "Actual peer tone dialog did not reopen");
        tone = dialog("notificationToneModal");
        default_tone = tone->findChild<QAbstractButton*>("notificationToneDefault");
        require(default_tone, "Actual reopened Default option is unavailable");
        default_tone->click();
        press(tone, "Save");
        require(wait_for([&] { return sound_enabled() && (!tone || !tone->isVisible()); }),
            "Actual tone Save did not persist and close its owning card");
        require(alice_provider->notification_rules().revision == notification_revision + 2,
            "Actual peer tone Save advanced an unexpected private revision");
        select("Mute for...");
        require(wait_for([&] { return dialog("notificationMutePickerModal"); }), "Actual mute picker did not open");
        QPointer<QDialog> picker = dialog("notificationMutePickerModal");
        press(picker, "Cancel");
        require(wait_for([&] { return !picker || !picker->isVisible(); }), "Actual mute picker Cancel did not close");
        require(current()->muted_until_ms == 0, "Actual mute picker Cancel saved a duration");
        select("Mute for...");
        require(wait_for([&] { return dialog("notificationMutePickerModal"); }), "Actual mute picker did not reopen");
        picker = dialog("notificationMutePickerModal");
        auto* drum = picker->findChild<QWidget*>("notificationMuteDrum");
        require(drum, "Actual mute duration drum is unavailable");
        drum->setFocus();
        QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
        QApplication::sendEvent(drum, &down);
        require(wait_for([&] { return drum->accessibleDescription() == "30 minutes"; }, 1500),
            "Actual keyboard duration selection did not reach the centered30-minute value");
        require(picker->grab().save(folder.filePath("runtime-mute-picker.png")), "Actual mute picker capture failed");
        const auto duration_started = QDateTime::currentMSecsSinceEpoch();
        press(picker, "Mute");
        require(wait_for([&] { return current()->muted_until_ms >= duration_started + 1800000; }),
            "Actual30-minute picker choice did not reach its durable absolute deadline");
        require(current()->muted_until_ms <= QDateTime::currentMSecsSinceEpoch() + 1800000
            && select({}).root_text.startsWith("Unmute\t"),
            "Actual timed mute lost remaining-time presentation or used an unexpected deadline");
        select("Unmute");
        require(wait_for([&] { return current()->muted_until_ms == 0; }), "Actual timed unmute did not persist");
        menu = select({});
        require(menu.labels.contains("Mute for 30 minutes"),
            "Actual remembered duration is absent from the mute submenu");
        const auto remembered_started = QDateTime::currentMSecsSinceEpoch();
        select("Mute for 30 minutes");
        require(wait_for([&] { return current()->muted_until_ms >= remembered_started + 1800000; }),
            "Actual remembered-duration action did not persist its deadline");
        select("Unmute");
        require(wait_for([&] { return current()->muted_until_ms == 0; }), "Actual remembered mute did not unmute");
        select("Mute forever");
        require(wait_for([&] { return current()->muted_until_ms == -1; }), "Actual permanent mute did not persist");
        require(select({}).root_text == "Unmute", "Actual indefinite mute retained a misleading time suffix");
        if (archive_case) {
            actions.flag_menu(archive, target, "Unarchive chat");
            require(wait_for([&] { return !current()->archived; }), "Actual mute Archive cleanup did not persist");
            archive->close();
            actions.focus();
        }
        const auto expected_version = initial_version + 5 + (failure || archive_case || intent_case || inherited_case ? 2 : 0) + (legacy ? 1 : 0);
        require(current()->preference_version == expected_version && read_marker(alice, target.toStdString()) == read_before
            && actions.store().selected_conversation_id() == "conv_alice_bob"
            && !conversation(bob->session()->store(), target.toStdString()),
            "Clicked-peer mute changed selected chat, draft/read state, ownership or private revision");
        capture("runtime-after-" + scenario);
        QSaveFile proof(folder.filePath("runtime-mute-native.json"));
        const auto bytes = QJsonDocument(QJsonObject{{"actor", "u_alice"}, {"target", target},
            {"initial_version", initial_version}, {"final_version", current()->preference_version},
            {"muted_until_ms", double(current()->muted_until_ms)},
            {"notification_revision", alice_provider->notification_rules().revision},
            {"ready_menu_capture", ready_menu_capture}, {"sound_enabled", sound_enabled()}}).toJson();
        require(proof.open(QIODevice::WriteOnly) && proof.write(bytes) == bytes.size() && proof.commit(),
            "Actual private mute proof was not published");
        click_saved_account(actions, QString::fromStdString(bob->session()->key()));
        require(wait_for([&] { return actions.user() == "u_bob" && actions.client() == bob_provider; }),
            "Actual mute flow replaced the unrelated retained provider");
    }
    if (scenario.startsWith("folder-")) {
        const bool switched = scenario == "folder-race";
        const bool race = switched || scenario == "folder-old-ack";
        const bool conflict = scenario == "folder-conflict";
        const bool locked = scenario == "folder-locked";
        const int offset = conflict ? 1 : 0;
        const bool failure = scenario == "folder-failure";
        const bool closed = scenario == "folder-closed";
        const bool archive_case = scenario == "folder-archive" || closed;
        const QString folder_id("runtime-folder");
        const QString target("runtime_private_alice");
        const auto activate = [&](const std::shared_ptr<AccountRuntime>& runtime, const std::string& user) {
            click_saved_account(actions, QString::fromStdString(runtime->session()->key()));
            require(wait_for([&] { return actions.user() == user && actions.canonical_shared(); }),
                    "Folder workflow did not activate its existing account row");
        };
        const auto current = [&]() -> std::optional<backend::ChatFolder> {
            const auto state = actions.folder_state();
            if (state) {
                for (const auto& value : state->folders) {
                    if (value.id == folder_id.toStdString()) {
                        return value;
                    }
                }
            }
            return std::nullopt;
        };
        const auto includes_target = [&] {
            const auto value = current();
            return value && std::find(value->included.begin(), value->included.end(), target.toStdString())
                != value->included.end();
        };
        const auto strings = [](const std::vector<std::string>& values) {
            QJsonArray result;
            for (const auto& value : values) {
                result.push_back(QString::fromStdString(value));
            }
            return result;
        };
        activate(alice, "u_alice");
        require(wait_for([&] { return current().has_value(); }), "Actual account did not load its durable folder");
        actions.select_folder({});
        actions.select_peer("conv_alice_bob");
        const auto initial_revision = actions.folder_state()->revision;
        require(!includes_target(), "Folder membership baseline already includes the unselected target");
        const auto sole = actions.folder_menu(nullptr, "conv_alice_bob", folder_id, false);
        require(sole.present && sole.checked && !sole.enabled,
                "Actual menu could remove a folder's final sole explicit chat");
        QWidget* archive = nullptr;
        if (archive_case) {
            actions.flag_menu(nullptr, target, "Archive chat");
            require(wait_for([&] {
                return conversation(alice->session()->store(), target.toStdString())->archived;
            }), "Actual folder Archive baseline did not persist");
            archive = actions.open_archive_peer(target);
            require(archive && archive->isVisible(), "Actual folder Archive window is unavailable");
        }
        auto finished = actions.host->property("folderMembershipFinished").toInt();
        mark("runtime-folder-arm");
        const auto before = actions.folder_menu(archive, target, folder_id, true);
        require(before.present && !before.checked && before.enabled,
                "Actual folder submenu did not expose the unselected membership action");
        if (closed) {
            require(wait_for([&] { return QFile::exists(folder.filePath("runtime-folder-reply-held")); }),
                    "Closed Archive fixture did not reach its real persisted ACK");
            archive->close();
            archive = nullptr;
            actions.focus();
            mark("runtime-folder-reply-release");
            require(wait_for([&] {
                const auto state = actions.folder_state();
                return state && state->revision == initial_revision + 1 && includes_target()
                    && actions.host->property("folderMembershipFinished").toInt() == finished + 1;
            }) && actions.host->property("folderMembershipAccepted").toBool(),
                "Closing the source Archive discarded accepted owner folder metadata");
            actions.select_folder(folder_id);
            require(wait_for([&] { return actions.list_unread_mark(nullptr, target).has_value(); }),
                    "Live owner did not render the closed Archive's accepted explicit member");
            actions.flag_menu(nullptr, target, "Unarchive chat");
            require(wait_for([&] {
                return !conversation(alice->session()->store(), target.toStdString())->archived;
            }), "Closed Archive fixture did not restore its private conversation");
            capture("runtime-folder-closed-archive");
        }
        if (locked) {
            require(wait_for([&] { return QFile::exists(folder.filePath("runtime-folder-reply-held")); }),
                    "Locked folder fixture did not reach its real persisted ACK");
            actions.select_folder(folder_id);
            require(!actions.list_unread_mark(nullptr, target).has_value(), "Pending folder intent was painted before acceptance");
            actions.lock_fixture();
            require(actions.locked(), "Actual local folder lock did not cover the desktop");
            mark("runtime-folder-reply-release");
            require(wait_for([&] {
                const auto state = actions.folder_state();
                return actions.host->property("folderMembershipFinished").toInt() == finished + 1
                    && state && state->revision == initial_revision + 1 && includes_target();
            }) && actions.host->property("folderMembershipAccepted").toBool()
                && !actions.host->property("folderMembershipPresented").toBool()
                && !actions.list_unread_mark(nullptr, target).has_value(),
                "Accepted locked folder state was lost or repainted the protected view");
            capture("runtime-folder-locked");
            actions.unlock_fixture();
            require(wait_for([&] { return !actions.locked(); }), "Actual folder passcode did not unlock");
            require(wait_for([&] { return actions.list_unread_mark(nullptr, target).has_value(); }),
                    "Unlock did not render the already accepted folder metadata");
        }
        if (race) {
            require(wait_for([&] { return QFile::exists(folder.filePath("runtime-folder-reply-held")); }),
                    "Actual persisted folder ACK did not reach the owned barrier");
            require(wait_for([&] {
                const auto state = actions.folder_state();
                const auto value = current();
                return QFile::exists(folder.filePath("runtime-folder-done")) && state && value
                    && state->revision == initial_revision + 2 && value->name == "Remote pals" && !includes_target();
            }), "Newer private folder update did not arrive before the held menu ACK");
            if (switched) {
                activate(bob, "u_bob");
                require(wait_for([&] {
                    const auto state = actions.folder_state();
                    return state && state->folders.empty();
                }), "Foreign account did not load its own empty folders");
            }
            mark("runtime-folder-reply-release");
            require(wait_for([&] {
                return actions.host->property("folderMembershipFinished").toInt() == finished + 1;
            }) && actions.host->property("folderMembershipAccepted").toBool()
                && !actions.host->property("folderMembershipPresented").toBool(),
                "Old folder ACK replaced newer state or was not settled");
            if (switched) {
                require(actions.folder_state()->folders.empty() && actions.user() == "u_bob",
                        "Old folder ACK published another account's private folder state");
                capture("runtime-folder-inactive-ack");
                activate(alice, "u_alice");
            }
            require(wait_for([&] {
                const auto state = actions.folder_state();
                const auto value = current();
                return state && value && state->revision == initial_revision + 2
                    && value->name == "Remote pals" && !includes_target();
            }), "Returning account did not recover the newer durable folder state");
        } else {
            if (failure || conflict) {
                require(wait_for([&] {
                    return actions.host->property("folderMembershipFinished").toInt() == finished + 1;
                }) && !actions.host->property("folderMembershipAccepted").toBool()
                    && actions.host->property("folderMembershipError").toString() == (conflict ? "chat_folders_conflict" : "unknown")
                    && actions.folder_state()->revision == initial_revision + offset && !includes_target(),
                    "Refused folder update changed accepted membership or hid its error");
                require(QFile::exists(folder.filePath(conflict ? "runtime-folder-conflicted" : "runtime-folder-failed")), "Actual failed folder save was not observed");
                ++finished;
                const auto retry = actions.folder_menu(nullptr, target, folder_id, true);
                require(retry.present && !retry.checked && retry.enabled,
                        "Failed folder menu could not retry the same actual operation");
            }
            require(wait_for([&] {
                const auto state = actions.folder_state();
                return state && state->revision == initial_revision + offset + 1 && includes_target()
                    && actions.host->property("folderMembershipFinished").toInt() == finished + 1;
            }) && actions.host->property("folderMembershipAccepted").toBool(),
                "Actual folder action did not durably include the unselected chat");
            require(actions.store().selected_conversation_id() == "conv_alice_bob",
                    "Folder membership action opened the unselected conversation");
            const auto checked = actions.folder_menu(archive, target, folder_id, false);
            require(checked.present && checked.checked && checked.enabled,
                    "Accepted membership did not produce a checked removable actual menu row");
            actions.select_folder(folder_id);
            require(wait_for([&] { return actions.list_unread_mark(nullptr, target).has_value(); }),
                    "Actual custom-folder tab did not include its accepted explicit member");
            capture("runtime-folder-filtered");
            if (archive) {
                require(archive->grab().save(folder.filePath("runtime-folder-archive.png")),
                        "Actual Archive folder membership frame capture failed");
            }
            actions.folder_menu(archive, target, folder_id, true);
            require(wait_for([&] {
                const auto state = actions.folder_state();
                return state && state->revision == initial_revision + offset + 2 && !includes_target();
            }), "Actual checked folder action did not remove its explicit member");
            require(wait_for([&] { return !actions.list_unread_mark(nullptr, target).has_value(); }),
                    "Actual folder view retained an excluded membership row");
            actions.select_folder({});
            actions.folder_menu(archive, target, folder_id, true);
            require(wait_for([&] {
                const auto state = actions.folder_state();
                return state && state->revision == initial_revision + offset + 3 && includes_target();
            }), "Actual folder menu did not preserve the final positive recovery fixture");
            if (archive) {
                actions.flag_menu(archive, target, "Unarchive chat");
                require(wait_for([&] {
                    return !conversation(alice->session()->store(), target.toStdString())->archived;
                }), "Folder Archive cleanup did not restore its private conversation");
                archive->close();
                actions.focus();
            }
        }
        const auto state = actions.folder_state();
        const auto value = current();
        require(state && value && read_marker(alice, target.toStdString()).empty()
            && conversation(alice->session()->store(), target.toStdString())->messages.empty(),
            "Folder-only operation fabricated private history or a read receipt");
        QSaveFile proof(folder.filePath("runtime-folder-native.json"));
        const auto bytes = QJsonDocument(QJsonObject{{"actor", "u_alice"}, {"folder_id", folder_id},
            {"initial_revision", initial_revision}, {"final_revision", state->revision},
            {"name", QString::fromStdString(value->name)}, {"included", strings(value->included)},
            {"excluded", strings(value->excluded)}, {"private_read_marker", ""}}).toJson();
        require(proof.open(QIODevice::WriteOnly) && proof.write(bytes) == bytes.size() && proof.commit(),
                "Actual native folder proof was not saved");
        activate(bob, "u_bob");
        actions.select_peer("conv_alice_bob");
        capture("runtime-after-" + scenario);
    }
    if (scenario.startsWith("unread-mark")) {
        const bool race = scenario == "unread-mark-race";
        const bool archive_case = scenario == "unread-mark-archive";
        const bool empty = scenario == "unread-mark-empty";
        const auto activate = [&](const std::shared_ptr<AccountRuntime>& runtime, const std::string& user) {
            click_saved_account(actions, QString::fromStdString(runtime->session()->key()));
            require(wait_for([&] { return actions.user() == user && actions.canonical_shared(); }),
                    "Manual unread workflow did not activate its existing account row");
        };
        const auto baseline_finished = actions.host->property("accountReadFinished").toInt();
        const auto last = bob->session()->store().last_history_message_id("conv_alice_bob");
        require(!last.empty(), "Manual unread fixture has no actual Bob read baseline");
        actions.mark_read("conv_alice_bob", QString::fromStdString(last));
        require(wait_for([&] {
            return actions.host->property("accountReadFinished").toInt() == baseline_finished + 1;
        }) && actions.host->property("accountReadAccepted").toBool()
            && conversation(bob->session()->store(), "conv_alice_bob")->unread_count == 0,
            "Actual manual unread baseline did not reach a successful real read");
        const auto target = empty ? alice : bob;
        const auto uid = empty ? std::string("u_alice") : std::string("u_bob");
        const auto peer_id = empty ? std::string("runtime_private_alice") : std::string("conv_alice_bob");
        if (empty) {
            activate(alice, "u_alice");
            actions.select_peer(QString::fromStdString(peer_id));
        }
        const auto current = [&] { return conversation(target->session()->store(), peer_id); };
        require(current() && current()->unread_count == 0 && !current()->unread_mark,
                "Manual reminder baseline is not an actual read or empty conversation");
        const auto version = current()->preference_version;
        const auto marker = read_marker(target, peer_id);
        const auto badge = actions.unread_count();
        const auto folder_count = actions.unread_folder_count();
        const auto finished = actions.host->property("accountFlagFinished").toInt();
        QWidget* archive = nullptr;
        if (archive_case) {
            actions.flag_menu(nullptr, QString::fromStdString(peer_id), "Archive chat");
            require(wait_for([&] { return current()->archived && current()->preference_version == version + 1; }),
                    "Manual reminder Archive baseline failed");
            archive = actions.open_archive_peer(QString::fromStdString(peer_id));
            require(archive && archive->isVisible(), "Actual manual reminder Archive target is unavailable");
        }
        if (race) mark("runtime-unread-arm");
        actions.flag_menu(archive, QString::fromStdString(peer_id), "Mark as unread");
        if (!race) {
            require(wait_for([&] {
                return current()->unread_mark && current()->unread_count == 0
                    && current()->preference_version == version + (archive_case ? 2 : 1);
            }), "Actual mark-as-unread menu failed or invented an unread message");
        }
        if (race) {
            require(wait_for([&] { return QFile::exists(folder.filePath("runtime-unread-reply-held")); }),
                    "Actual manual mark ACK did not reach its persisted barrier");
            require(wait_for([&] {
                return QFile::exists(folder.filePath("runtime-unread-done"))
                    && !current()->unread_mark && current()->preference_version == version + 2;
            }), "Newer real manual clear did not arrive before the old mark ACK");
            activate(alice, "u_alice");
            mark("runtime-unread-reply-release");
            require(wait_for([&] {
                return actions.host->property("accountFlagFinished").toInt() == finished + 1;
            }) && actions.host->property("accountFlagAccepted").toBool()
                && !current()->unread_mark && current()->preference_version == version + 2
                && actions.user() == "u_alice" && actions.client() == alice_provider,
                "Old manual mark ACK changed newer state or the selected account");
        } else {
            require(actions.unread_count() == badge + 1 && read_marker(target, peer_id) == marker,
                    "Manual reminder badge doubled count or rewound a read receipt");
            require(wait_for([&] {
                const auto shown = actions.list_unread_mark(archive, QString::fromStdString(peer_id));
                return shown && *shown;
            }), "Actual row model omitted the manual unread dot");
            if (!archive_case) {
                require(actions.unread_folder_count() == folder_count + 1,
                        "Actual Unread filter count omitted a marked-only conversation");
            }
            if (archive_case) {
                require(archive->grab().save(folder.filePath("runtime-unread-marked-archive.png")),
                        "Actual manual Archive frame capture failed");
                mark("runtime-unread-bulk-arm");
                actions.read_archive(archive);
                require(wait_for([&] {
                    return !current()->unread_mark && current()->preference_version == version + 3;
                }), "Actual Archive bulk read did not clear a marked-only conversation");
                mark("runtime-unread-bulk-done");
                require(current()->unread_count == 0 && read_marker(target, peer_id) == marker,
                        "Archive marked-only clear invented a message or read receipt");
                actions.flag_menu(archive, QString::fromStdString(peer_id), "Unarchive chat");
                require(wait_for([&] { return !current()->archived && current()->preference_version == version + 4; }),
                        "Manual reminder Archive cleanup failed");
                archive->close();
                actions.focus();
                actions.select_peer(QString::fromStdString(peer_id));
            } else {
                capture("runtime-unread-marked-row");
                actions.flag_menu(nullptr, QString::fromStdString(peer_id), "Mark as read");
                require(wait_for([&] {
                    return !current()->unread_mark && current()->preference_version == version + 2;
                }), "Actual mark-as-read menu did not clear the independent reminder");
            }
            if (empty) {
                actions.flag_menu(nullptr, QString::fromStdString(peer_id), "Mark as unread");
                require(wait_for([&] { return current()->unread_mark && current()->preference_version == version + 3; }),
                        "Empty reminder could not be set again");
                actions.focus();
                require(wait_for([&] { return actions.host->isActiveWindow(); }), "Empty reminder window did not activate");
                actions.open_peer(nullptr, QString::fromStdString(peer_id));
                require(wait_for([&] { return !current()->unread_mark && current()->preference_version == version + 4; }),
                        "Actual visible empty chat activation did not clear its reminder");
                require(current()->messages.empty() && read_marker(target, peer_id).empty(),
                        "Opening a marked empty chat fabricated message history or a receipt");
            } else if (!archive_case) {
                mark("runtime-unread-arm");
                require(wait_for([&] {
                    const auto* remote = conversation(alice->session()->store(), "conv_alice_bob");
                    return QFile::exists(folder.filePath("runtime-unread-done")) && remote
                        && remote->unread_mark && remote->unread_count == 0;
                }), "Actual other-device mark did not update the inactive canonical account");
                require(actions.user() == "u_bob" && actions.client() == bob_provider,
                        "Inactive manual mark switched the selected account");
                require(wait_for([&] {
                    const auto cached = actions.cached("u_alice");
                    const auto* remote = cached ? conversation(*cached, "conv_alice_bob") : nullptr;
                    return remote && remote->unread_mark && remote->unread_count == 0;
                }), "Inactive manual reminder did not reach its private cache");
                activate(alice, "u_alice");
                actions.focus();
                require(wait_for([&] { return actions.host->isActiveWindow(); }), "Manual reminder window did not activate");
                const auto remote_marker = read_marker(alice, "conv_alice_bob");
                actions.open_peer(nullptr, "conv_alice_bob");
                require(wait_for([&] {
                    return !conversation(alice->session()->store(), "conv_alice_bob")->unread_mark;
                }) && read_marker(alice, "conv_alice_bob") == remote_marker,
                    "Actual chat-row activation rewound receipts or retained the manual reminder");
                activate(bob, "u_bob");
                actions.select_peer(QString::fromStdString(peer_id));
            }
            actions.flag_menu(nullptr, QString::fromStdString(peer_id), "Mark as unread");
            require(wait_for([&] {
                return current()->unread_mark && current()->preference_version == version
                    + (empty || archive_case ? 5 : 3);
            }), "Final manual reminder did not settle for cold recovery");
        }
        require(current()->unread_count == 0 && read_marker(target, peer_id) == marker,
                "Manual reminder workflow changed actual unread messages or read receipt");
        require(wait_for([&] {
            const auto cached = actions.cached(uid);
            const auto* peer = cached ? conversation(*cached, peer_id) : nullptr;
            return peer && peer->unread_mark == !race && peer->preference_version == current()->preference_version;
        }), "Final manual reminder was not saved under its owning account");
        QSaveFile proof(folder.filePath("runtime-unread-native.json"));
        const auto bytes = QJsonDocument(QJsonObject{{"actor", QString::fromStdString(uid)},
            {"conversation_id", QString::fromStdString(peer_id)}, {"initial_version", version},
            {"final_version", current()->preference_version}, {"unread_count", int(current()->unread_count)},
            {"unread_mark", current()->unread_mark}, {"read_marker", QString::fromStdString(marker)}}).toJson();
        require(proof.open(QIODevice::WriteOnly) && proof.write(bytes) == bytes.size() && proof.commit(),
                "Actual manual unread proof was not published");
        if (actions.user() != "u_bob") activate(bob, "u_bob");
        actions.select_peer("conv_alice_bob");
        capture("runtime-after-" + scenario);
    }
    if (scenario.startsWith("preferences")) {
        const bool race = scenario == "preferences-race";
        const bool archive_case = scenario == "preferences-archive";
        const bool expiry = scenario == "preferences-expiry";
        const int local_offset = expiry ? 1 : 0;
        const auto target = race || archive_case ? bob : alice;
        const auto uid = race || archive_case ? std::string("u_bob") : std::string("u_alice");
        const auto activate = [&](const std::shared_ptr<AccountRuntime>& runtime, const std::string& user) {
            click_saved_account(actions, QString::fromStdString(runtime->session()->key()));
            require(wait_for([&] { return actions.user() == user && actions.canonical_shared(); }),
                    "Preference workflow did not activate its existing account row");
        };
        const auto current = [&]() -> const chat::Conversation* {
            return conversation(target->session()->store(), "conv_alice_bob");
        };
        const auto initial_version = current()->preference_version;
        QWidget* archive = nullptr;
        if (archive_case) {
            actions.flag_menu(nullptr, "conv_alice_bob", "Archive chat");
            require(wait_for([&] { return current()->archived && current()->preference_version == initial_version + 1; }),
                    "Actual main menu archive did not settle canonical state");
            archive = actions.open_archive_peer("conv_alice_bob");
            require(archive && archive->isVisible(), "Preference workflow archive is not visible");
        }
        const auto finished = actions.host->property("accountFlagFinished").toInt();
        mark("runtime-preferences-arm");
        if (race) {
            actions.flag_menu(nullptr, "conv_alice_bob", "Pin chat");
            require(wait_for([&] { return QFile::exists(folder.filePath("runtime-preferences-reply-held")); }),
                    "Actual menu pin did not reach its persisted reply barrier");
        }
        const auto remote_version = initial_version + (archive_case ? 3 : 2);
        require(wait_for([&] {
            const auto* peer = current();
            return QFile::exists(folder.filePath("runtime-preferences-done")) && peer
                && peer->preference_version == remote_version
                && peer->pinned == !race && (race || (expiry ? peer->muted_until_ms > 0 : peer->muted_until_ms == -1));
        }), "Actual remote preference event did not update its owning canonical account");
        if (race) {
            activate(alice, "u_alice");
            mark("runtime-preferences-reply-release");
            require(wait_for([&] {
                return actions.host->property("accountFlagFinished").toInt() == finished + 1;
            }), "Old menu acknowledgement did not complete after actual account switch");
            require(actions.host->property("accountFlagAccepted").toBool()
                        && !current()->pinned && current()->preference_version == remote_version
                        && actions.user() == "u_alice" && actions.client() == alice_provider,
                    "Late menu ACK was lost, reversed newer state or changed the active account");
        } else if (!archive_case) {
            require(actions.user() == "u_bob" && actions.client() == bob_provider
                        && conversation(alice->session()->store(), "conv_alice_bob")->unread_count == unread + 1
                        && !conversation(actions.store(), "conv_alice_bob")->pinned,
                    "Inactive preference update switched accounts, marked unseen history read or changed Bob");
        }
        require(wait_for([&] {
            const auto cached = actions.cached(uid);
            const auto* peer = cached ? conversation(*cached, "conv_alice_bob") : nullptr;
            return peer && peer->preference_version == remote_version && peer->pinned == !race;
        }), "Real remote preferences did not reach the owning private cache");
        const auto remote_mute = current()->muted_until_ms;
        capture("runtime-remote-" + scenario);
        if (!race) {
            if (!archive_case) {
                activate(alice, "u_alice");
                actions.select_peer("conv_alice_bob");
                if (expiry) {
                    require(remote_mute > 0 && wait_for([&] {
                        return QDateTime::currentMSecsSinceEpoch() > remote_mute;
                    }, 5000), "Actual absolute mute deadline did not expire");
                    require(wait_for([&] {
                        const auto muted = actions.list_muted("conv_alice_bob");
                        return muted && !*muted;
                    }, 3000), "Actual chat list retained muted presentation after its absolute deadline");
                    capture("runtime-preferences-expired-list");
                    actions.mute_menu(nullptr, "conv_alice_bob", "Mute forever");
                    require(wait_for([&] {
                        return current()->muted_until_ms == -1
                            && current()->preference_version == initial_version + 3;
                    }), "Expired mute menu did not offer the real mute action");
                }
                actions.flag_menu(nullptr, "conv_alice_bob", "Archive chat");
                require(wait_for([&] { return current()->archived; }), "Actual local archive action failed");
                archive = actions.open_archive_peer("conv_alice_bob");
            }
            require(archive && archive->isVisible(), "Actual archive preference target disappeared");
            actions.flag_menu(archive, "conv_alice_bob", "Unarchive chat");
            require(wait_for([&] { return !current()->archived && current()->preference_version == initial_version + 4 + local_offset; }),
                    "Actual archive menu did not preserve pin/mute while unarchiving");
            require(archive->grab().save(folder.filePath("runtime-preferences-archive.png")),
                    "Archive preference evidence failed");
            archive->close();
            actions.focus();
            actions.select_peer("conv_alice_bob");
            actions.flag_menu(nullptr, "conv_alice_bob", "Unpin chat");
            require(wait_for([&] { return !current()->pinned; }), "Actual unpin menu action failed");
            actions.mute_menu(nullptr, "conv_alice_bob", "Unmute");
            require(wait_for([&] {
                return current()->muted_until_ms == 0 && current()->preference_version == initial_version + 6 + local_offset;
            }), "Actual unmute menu action did not preserve canonical flags");
        }
        QSaveFile proof(folder.filePath("runtime-preferences-native.json"));
        const auto bytes = QJsonDocument(QJsonObject{{"actor", QString::fromStdString(uid)},
            {"initial_version", initial_version}, {"remote_version", remote_version},
            {"final_version", current()->preference_version}, {"pinned", current()->pinned},
            {"archived", current()->archived}, {"muted_until_ms", double(current()->muted_until_ms)}}).toJson();
        require(proof.open(QIODevice::WriteOnly) && proof.write(bytes) == bytes.size() && proof.commit(),
                "Native canonical preference proof was not published");
        if (actions.user() != "u_bob") {
            activate(bob, "u_bob");
        }
        actions.select_peer("conv_alice_bob");
        capture("runtime-after-" + scenario);
    }
    if (scenario == "remote-read") {
        verify_drawer_badges(unread + 1, false, "runtime-drawer-before-remote-read");
        mark("runtime-other-read-arm");
        require(wait_for([&] {
            const auto* current = conversation(alice->session()->store(), "conv_alice_bob");
            return QFile::exists(folder.filePath("runtime-other-read-done")) && current
                && current->unread_count == 0 && actions.unread_count() == 0;
        }), "Other-device authoritative read did not clear the actual inactive account badge");
        require(actions.user() == "u_bob" && actions.client() == bob_provider,
                "Other-device read changed the visible account or its provider");
        verify_drawer_badges(0, false, "runtime-drawer-after-remote-read");
        close_badge_drawer();
        capture("runtime-after-remote-read");
    } else if (scenario == "read-race") {
        click_saved_account(actions, QString::fromStdString(alice->session()->key()));
        require(wait_for([&] { return actions.user() == "u_alice" && actions.client() == alice_provider; }),
                "Actual account row did not activate the read-race account");
        const auto* target = conversation(alice->session()->store(), "conv_alice_bob");
        require(target && target->unread_count == unread + 1, "Read race lost its unread target");
        const auto target_id = target->last_message_id;
        mark("runtime-read-arm");
        actions.mark_read("conv_alice_bob", QString::fromStdString(target_id));
        require(wait_for([&] { return QFile::exists(folder.filePath("runtime-read-reply-held")); }),
                "Desktop read did not reach its real persisted response barrier");
        require(wait_for([&] {
            const auto* current = conversation(alice->session()->store(), "conv_alice_bob");
            return current && current->unread_count == 1
                && std::any_of(current->messages.begin(), current->messages.end(), [](const auto& message) {
                    return message.text == "Runtime unread after read request" && message.sender_user_id == "u_bob";
                });
        }), "New real unread did not arrive before the older read reply");
        mark("runtime-read-newer-checked");
        require(wait_for([&] {
            const auto* status = actions.host->findChild<QStatusBar*>();
            return QFile::exists(folder.filePath("runtime-other-read-done")) && status
                && status->currentMessage() == "Marked as read";
        }), "Actual desktop read acknowledgement did not finish after newer delivery");
        require(conversation(alice->session()->store(), "conv_alice_bob")->unread_count == 1
                    && actions.unread_count() == 1 && actions.user() == "u_alice"
                    && actions.client() == alice_provider,
                "Older desktop read reply erased a newer actual unread or switched accounts");
        capture("runtime-after-read-race");
        click_saved_account(actions, QString::fromStdString(bob->session()->key()));
        require(wait_for([&] { return actions.user() == "u_bob" && actions.client() == bob_provider; }),
                "Read-race return replaced the original Bob provider");
    }
    if (scenario == "badge") {
        require(badge_before == unread, "Owned badge fixture contains unrelated unread data");
        actions.set_text("Runtime second badge message");
        actions.send();
        require(wait_for([&] {
            const auto* peer = conversation(alice->session()->store(), "conv_alice_bob");
            return peer && peer->unread_count == unread + 2;
        }), "Second real inactive message did not reach the canonical unread model");
        require(actions.unread_count() == badge_before + 2
                    && actions.host->windowTitle().endsWith(QString("(%1)").arg(badge_before + 2)),
                "Account badge/title lost a real unread message or counted the active model twice");
        verify_drawer_badges(unread + 2, false, "runtime-drawer-second-push");
        QSettings prefs;
        prefs.setValue("notifications/Count unread messages", false);
        actions.refresh_unread();
        require(actions.unread_count() == 1 && actions.host->windowTitle().endsWith("(1)"),
                "Unread-chat preference counted messages instead of distinct chats");
        verify_drawer_badges(1, false, "runtime-drawer-chat-count");
        prefs.setValue("notifications/Count unread messages", true);
        actions.refresh_unread();
        require(actions.user() == "u_bob" && actions.client() == bob_provider,
                "Computing a background badge switched the visible account");
        close_badge_drawer();
        click_saved_account(actions, QString::fromStdString(alice->session()->key()));
        require(wait_for([&] { return actions.user() == "u_alice" && actions.client() == alice_provider; }),
                "Actual account row did not activate Alice for the read command");
        const auto* peer = conversation(alice->session()->store(), "conv_alice_bob");
        require(peer && peer->unread_count == unread + 2,
                "Account activation cleared an unselected chat before the read command");
        const auto read_target = peer->last_message_id;
        auto* current_drawer = actions.open_drawer();
        const QPointer<QPushButton> current_row = current_drawer
            ? current_drawer->findChild<QPushButton*>("drawerAccountCurrent") : nullptr;
        require(current_row && !current_row->property("nativeUnreadVisible").toBool()
            && current_row->property("nativeUnreadCount").toULongLong() == 0,
            "Actual unread chats in the active account produced a forbidden account-row badge");
        capture("runtime-drawer-active-account-unread");
        current_drawer->parentWidget()->close();
        require(wait_for([&] { return !current_row || !current_row->isVisible(); }),
            "Active unread drawer did not close");
        actions.mark_read("conv_alice_bob", QString::fromStdString(read_target));
        require(wait_for([&] {
            const auto* updated = conversation(alice->session()->store(), "conv_alice_bob");
            return updated && updated->unread_count == 0 && actions.unread_count() == 0
                && std::any_of(updated->read_markers.begin(), updated->read_markers.end(), [&](const auto& marker) {
                    return marker.user_id == "u_alice" && marker.last_read_message_id == read_target;
                }) && !actions.host->windowTitle().contains('(');
        }), "Actual desktop read command did not confirm and clear the aggregate badge");
        click_saved_account(actions, QString::fromStdString(bob->session()->key()));
        require(wait_for([&] { return actions.user() == "u_bob" && actions.client() == bob_provider; }),
                "Returning after the read command replaced Bob's accepted provider");
        verify_drawer_badges(0, false, "runtime-drawer-after-read-switch");
        close_badge_drawer();
        capture("runtime-after-badge");
    }
    actions.set_text("Bob isolated retained draft");
    capture("runtime-bob-background-unread");

    const auto click_account = [&](const std::shared_ptr<AccountRuntime>& runtime) {
        click_saved_account(actions, QString::fromStdString(runtime->session()->key()));
    };
    const auto switch_to = [&](const std::shared_ptr<AccountRuntime>& runtime, const std::string& uid) {
        click_account(runtime);
        require(wait_for([&] { return actions.logged_in() && actions.user() == uid; }),
                "Actual retained drawer row did not activate its account");
        require(actions.canonical_shared(), "Returning account detached from its canonical model");
    };
    switch_to(alice, "u_alice");
    require(actions.client() == alice_provider && alice_provider->session_id() == alice_session,
            "Returning to Alice created another provider or credential");
    actions.select_peer("runtime_private_alice");
    if (old_send) {
        const auto* peer = conversation(actions.store(), "runtime_private_alice");
        require(peer, "Returning private conversation was lost");
        std::size_t matching = 0;
        for (const auto& message : peer->messages) {
            if (message.text == old_send_text.toStdString()) {
                ++matching;
                require(!message.message_id.starts_with("local_") && message.sender_user_id == "u_alice",
                        "Returning account kept a stale pending local send after authoritative refresh");
            }
        }
        const auto expected = scenario == "old-send-newer-draft"
            ? QStringLiteral("Alice newer draft during in-flight send")
            : scenario.startsWith("archive-old-send") ? QStringLiteral("Alice private retained draft") : QString();
        QSaveFile proof(folder.filePath("runtime-old-send-returned-state.json"));
        const auto* local = actions.store().local_draft("runtime_private_alice");
        const auto bytes = QJsonDocument(QJsonObject{
            {"matching_messages", static_cast<qint64>(matching)}, {"actual_text", actions.text()},
            {"expected_text", expected}, {"canonical_text", local ? QString::fromStdString(local->draft.text) : QString()},
            {"canonical_revision", local ? static_cast<qint64>(local->revision) : 0},
            {"canonical_dirty", local && local->dirty}}).toJson();
        require(proof.open(QIODevice::WriteOnly) && proof.write(bytes) == bytes.size() && proof.commit(),
                "Old send returned-state evidence could not commit");
        require(matching == 1 && actions.text() == expected,
                "Returning account duplicated its old send, restored submitted text or cleared a newer draft");
        if (config["legacy_archive_clean"].toBool()) {
            QFile original(folder.filePath("legacy-archive-primary-before-send.json"));
            require(original.open(QIODevice::ReadOnly), "Confirmed primary evidence is unavailable");
            const auto original_state = QJsonDocument::fromJson(original.readAll()).object();
            original.close();
            const auto original_revision = static_cast<std::uint64_t>(original_state["revision"].toInteger());
            require(wait_for([&] {
                const auto* current = alice->session()->store().local_draft("runtime_private_alice");
                return current && current->revision > original_revision && !current->dirty
                    && current->draft.text == expected.toStdString() && current->submitted_request_id.empty()
                    && !current->submitted_preserves_draft && alice->drafts_idle();
            }), "Legacy send did not reassert and confirm the unchanged primary revision");
            mark("runtime-legacy-primary-reasserted");
        }
    } else {
        require(actions.text() == "Alice private retained draft", "Alice text draft was not retained");
    }
    require(!alice->view.cache_file.empty() && !bob->view.cache_file.empty()
                && alice->view.cache_file != bob->view.cache_file,
            "Accepted accounts did not use separate cache paths");
    const auto saved_alice = actions.cached("u_alice");
    const auto saved_bob = actions.cached("u_bob");
    require(saved_alice && saved_bob && conversation(*saved_alice, "runtime_private_alice")
                && !conversation(*saved_bob, "runtime_private_alice"),
            "Durable account caches crossed owners or failed to load");
    capture("runtime-alice-returned");
    actions.set_text("");
    switch_to(bob, "u_bob");
    actions.select_peer("conv_alice_bob");
    require(actions.text() == "Bob isolated retained draft", "Bob text draft was replaced by Alice's");
    switch_to(alice, "u_alice");
    actions.select_peer("runtime_private_alice");
    require(actions.text().isEmpty(), "Cleared draft resurrected after queued server synchronization");
    switch_to(bob, "u_bob");
    require(actions.client() == bob_provider && bob_provider->session_id() == bob_session
                && alice->session()->valid() && bob->session()->valid(),
            "Ordinary switching replaced or disconnected an accepted provider");
    capture("runtime-bob-returned");
    const auto assert_alice_row_removed = [&] {
        auto* drawer = actions.open_drawer();
        const auto key = QString::fromStdString(alice->session()->key());
        for (auto* row : drawer->findChildren<QPushButton*>()) {
            require(row->property("savedAccountKey").toString() != key,
                    "Retired inactive account is still present in the actual drawer");
        }
    };
    if (scenario == "duplicate-inactive") {
        switch_to(alice, "u_alice");
        add_bob(actions);
        require(wait_for([&] {
            auto* page = actions.login();
            return page && page->property("secondarySignInError").toString() == "account_already_active";
        }), "An already live inactive account was not rejected by the actual sign-in form");
        require(actions.user() == "u_alice" && actions.client() == alice_provider
                    && actions.runtime("u_bob") == bob && bob->session()->valid()
                    && bob_provider->session_id() == bob_session,
                "Rejected duplicate sign-in replaced an accepted provider or current account");
        require(wait_for([&] { return QFile::exists(folder.filePath("runtime-duplicate-cleaned")); }),
                "Rejected new duplicate credential was not ended by the actual cleanup path");
        capture("runtime-after-duplicate-inactive");
        actions.login()->reject();
    } else if (scenario == "cancel-switch" || scenario == "cancel-switch-queued") {
        mark("runtime-cancel-arm");
        click_account(alice);
        require(wait_for([&] { return QFile::exists(folder.filePath("runtime-cancel-entered")); }),
                "Retained activation did not reach the real response barrier");
        require(actions.host->property("accountRecoveryWorking").toBool()
                    && actions.user() == "u_bob", "Pending activation changed the visible account");
        auto* drawer = actions.open_drawer();
        auto* current = drawer->findChild<QPushButton*>("drawerAccountCurrent");
        require(current && wait_for([&] { return current->isVisible(); }),
                "Actual current account cancellation row missing");
        current->click();
        if (scenario == "cancel-switch-queued") {
            click_account(alice);
            require(actions.host->property("accountRecoveryWorking").toBool() && actions.user() == "u_bob",
                    "Latest retained selection did not wait for the canceled profile worker");
        }
        mark("runtime-cancel-release");
        if (scenario == "cancel-switch-queued") {
            require(wait_for([&] { return actions.logged_in() && actions.user() == "u_alice"; }),
                    "Latest retained selection was lost while canceled work finished");
            require(actions.client() == alice_provider && alice_provider->session_id() == alice_session,
                    "Queued retained activation replaced its accepted provider or credential");
            switch_to(bob, "u_bob");
            capture("runtime-after-cancel-switch-queued");
        } else {
            QElapsedTimer drain;
            drain.start();
            wait_for([&] { return drain.elapsed() >= 300; }, 500);
            require(!actions.host->property("accountRecoveryWorking").toBool()
                        && actions.logged_in() && actions.user() == "u_bob"
                        && actions.client() == bob_provider && alice->session()->valid(),
                    "Cancelled old activation changed the current account or retired its target");
            switch_to(alice, "u_alice");
            switch_to(bob, "u_bob");
            capture("runtime-after-cancel-switch");
        }
    } else if (scenario == "logout") {
        actions.open_settings();
        auto* settings = actions.active_dialog();
        auto* more = settings ? settings->findChild<QToolButton*>("settingsMore") : nullptr;
        require(more, "Actual settings More control missing");
        bool selected = false;
        bool confirmed = false;
        QTimer::singleShot(0, actions.host, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu) {
                return;
            }
            QAction* logout = nullptr;
            for (auto* action : menu->actions()) {
                if (action->text().remove('&').compare("Log out", Qt::CaseInsensitive) == 0) {
                    logout = action;
                }
            }
            menu->close();
            if (!logout) {
                return;
            }
            selected = true;
            QTimer::singleShot(0, actions.host, [&] {
                auto* question = actions.active_dialog();
                if (!question || question == settings) {
                    return;
                }
                for (auto* button : question->findChildren<QPushButton*>()) {
                    if (button->text().remove('&').compare("Log out", Qt::CaseInsensitive) == 0) {
                        confirmed = true;
                        button->click();
                        return;
                    }
                }
                question->reject();
            });
            logout->trigger();
        });
        more->click();
        require(selected && confirmed, "Actual logout action/confirmation was not used");
        require(wait_for([&] { return actions.logged_in() && actions.user() == "u_alice"; }),
                "Logging out Bob did not return to the live Alice account");
        require(actions.client() == alice_provider && alice_provider->session_id() == alice_session
                    && !actions.runtime("u_bob") && !bob_provider->is_connected(),
                "Logging out Bob retired or replaced Alice's authorization");
        capture("runtime-after-bob-logout");
    } else if (scenario == "inactive-revoke" || scenario == "inactive-delete" || scenario == "locked-revoke") {
        if (scenario == "locked-revoke") {
            actions.lock_fixture();
            require(actions.locked(), "Actual local passcode lock did not activate");
        }
        mark("runtime-remote-ready");
        require(wait_for([&] { return !actions.runtime("u_alice"); }),
                "Remote inactive account termination did not retire its runtime");
        require(actions.logged_in() && actions.user() == "u_bob" && actions.client() == bob_provider
                    && bob->session()->valid() && !alice_provider->is_connected(),
                "Remote Alice termination changed the active Bob account");
        if (scenario == "locked-revoke") {
            require(actions.locked(), "Inactive termination unexpectedly unlocked the desktop");
            auto* passcode_input = actions.host->findChild<QLineEdit*>("localUnlockPasscode");
            auto* submit = actions.host->findChild<QPushButton*>("localUnlockSubmit");
            require(passcode_input && submit && passcode_input->isVisible(), "Actual unlock controls missing");
            passcode_input->setText("Owned-runtime-154");
            submit->click();
            require(wait_for([&] { return !actions.locked(); }), "Actual passcode unlock failed");
        }
        assert_alice_row_removed();
        require(actions.unread_count() == 0,
                "Retired inactive account retained a stale aggregate unread badge");
        if (scenario == "inactive-delete") {
            require(!QFile::exists(QString::fromStdString(alice->view.cache_file)),
                    "Deleted inactive account cache was not removed");
            require(actions.cached("u_bob").has_value(), "Inactive deletion removed Bob's cache");
        }
        capture("runtime-after-" + scenario);
    } else if (scenario == "reset") {
        actions.lock_fixture();
        require(actions.locked(), "Reset test did not open the actual lock page");
        auto* reset = actions.host->findChild<QPushButton*>("resetLocalPasscode");
        require(reset && reset->isVisible(), "Actual forgotten-passcode reset control missing");
        bool confirmed = false;
        QTimer::singleShot(0, actions.host, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) {
                dialog = actions.active_dialog();
            }
            if (!dialog) {
                return;
            }
            for (auto* button : dialog->findChildren<QPushButton*>()) {
                if (button->text().remove('&').compare("Reset", Qt::CaseInsensitive) == 0) {
                    confirmed = true;
                    button->click();
                    return;
                }
            }
            dialog->reject();
        });
        reset->click();
        require(confirmed && wait_for([&] { return !actions.locked() && !actions.logged_in(); }),
                "Actual forgotten-passcode reset was not confirmed");
        require(!actions.runtime("u_alice") && !actions.runtime("u_bob")
                    && !alice_provider->is_connected() && !bob_provider->is_connected()
                    && !QFile::exists(folder.filePath("accounts.dat")),
                "Local reset kept an account runtime, connection or unreadable saved catalogue");
        capture("runtime-after-local-reset");
    }
    QSaveFile result(folder.filePath("account-runtime-result.json"));
    const int retained_count = int(bool(actions.runtime("u_alice"))) + int(bool(actions.runtime("u_bob")));
    const auto bytes = QJsonDocument(QJsonObject{{"retained_accounts", retained_count}, {"background_unread_delta", 1},
        {"provider_preservation_boundary", "Before the scenario's terminal logout/removal/reset"},
        {"provider_identity_preserved", true}, {"draft_clear_preserved", true},
        {"canonical_models_shared", true}, {"private_cache_isolated", true}}).toJson();
    require(result.open(QIODevice::WriteOnly) && result.write(bytes) == bytes.size() && result.commit(),
            "Owned account runtime result could not be written");
}
} // namespace telegram_like::client::app_desktop
