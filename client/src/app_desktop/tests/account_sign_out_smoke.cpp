#include "app_desktop/tests/account_sign_out_smoke.h"
#include "app_desktop/accounts/authentication_controller.h"

#include <QApplication>
#include <QAction>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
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
} // namespace

void verify_account_sign_out(const AccountSignOutSmokeActions& actions) {
    const QDir folder(actions.evidence);
    QFile input(folder.filePath("account-sign-out-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned logout case input missing");
    const auto config = QJsonDocument::fromJson(input.readAll()).object();
    const auto scenario = config["case"].toString();
    const auto owner = actions.client();
    require(owner && actions.logged_in(), "Actual logout owner is not authenticated");
    actions.open_settings();
    QPointer<QDialog> settings = actions.active_dialog();
    auto* more = settings ? settings->findChild<QToolButton*>("settingsMore") : nullptr;
    require(more && more->isVisible(), "Actual settings More control missing");
    const auto mark = [&](const QString& name) {
        QFile file(folder.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Logout coordination marker failed");
    };
    const auto wait_marker = [&](const QString& name) {
        require(wait_for([&] { return QFile::exists(folder.filePath(name)); }, 25000),
                "Owned logout coordination timed out");
    };
    const auto activate = [&](bool yes) {
        bool selected = false;
        bool answered = false;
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
                question->grab().save(folder.filePath("account-sign-out-confirmation.png"));
                const auto expected = yes ? QStringLiteral("Log out") : QStringLiteral("Cancel");
                for (auto* button : question->findChildren<QPushButton*>()) {
                    if (button->text().remove('&').compare(expected, Qt::CaseInsensitive) == 0) {
                        answered = true;
                        button->click();
                        return;
                    }
                }
                question->reject();
            });
            logout->trigger();
        });
        more->click();
        require(selected && answered, "Actual settings logout/confirmation was not activated");
    };
    if (scenario == "controller-closed") {
        auto late_callbacks = std::make_shared<unsigned>(0);
        auto controller = std::make_unique<AccountSignOutController>(actions.host);
        AccountConnection endpoint;
        endpoint.host = config["service_host"].toString().toStdString();
        endpoint.port = static_cast<unsigned short>(config["service_port"].toInt());
        AccountSignOutUi ui;
        ui.current = [owner] { return owner->is_connected(); };
        ui.changed = [late_callbacks](const AccountSignOutProgress& progress) {
            if (!progress.working) {
                ++*late_callbacks;
            }
        };
        ui.ended = [late_callbacks] { ++*late_callbacks; };
        ui.settled = [late_callbacks] { ++*late_callbacks; };
        controller->sign_out(owner, endpoint, std::move(ui));
        wait_marker("account-sign-out-request-held");
        require(controller->progress().working, "Actual component request did not remain pending");
        controller.reset();
        owner->disconnect();
        mark("account-sign-out-held-observed");
        wait_marker("account-sign-out-request-released");
        wait_marker("account-sign-out-old-request-processed");
        QElapsedTimer drain;
        drain.start();
        wait_for([&] { return drain.elapsed() >= 150; }, 300);
        require(*late_callbacks == 0 && !owner->is_connected(),
                "Destroyed logout component delivered late UI work or reconnected its cancelled provider");
    } else {
        activate(scenario != "cancel");
    }
    if (scenario == "closed-settings" || scenario == "duplicate" || scenario == "revoked-then-sign-in") {
        wait_marker("account-sign-out-request-held");
        require(actions.logged_in() && actions.client() == owner &&
                    actions.host->property("accountSignOutWorking").toBool(),
                "Pending logout retired its owner before server confirmation");
        if (scenario == "closed-settings") {
            settings->reject();
        } else if (scenario == "duplicate") {
            require(!more->isEnabled(), "Pending logout kept its submit menu enabled");
            more->click();
        }
        mark("account-sign-out-held-observed");
        if (scenario == "revoked-then-sign-in") {
            require(wait_for([&] { return !actions.logged_in(); }),
                    "Actual device revocation did not retire the old account");
            require(wait_for([&] {
                        auto* page = actions.active_dialog();
                        return page && page->findChild<QPushButton*>("primary");
                    }),
                    "Actual primary sign-in did not open after device revocation");
            QPointer<QDialog> login = actions.active_dialog();
            auto* start = login->findChild<QPushButton*>("primary");
            auto* identifier = login->findChild<QLineEdit*>("loginAccountUsername");
            auto* password = login->findChild<QLineEdit*>("loginAccountPassword");
            auto* next = login->findChild<QPushButton*>("loginAccountNext");
            require(start && identifier && password && next, "Actual replacement sign-in controls missing");
            start->click();
            require(wait_for([&] { return identifier->isVisible() && next->isVisible(); }),
                    "Replacement account form did not become visible");
            identifier->setText(config["replacement_identifier"].toString());
            password->setText(config["replacement_password"].toString());
            next->click();
            require(wait_for([&] {
                        const auto api = actions.client();
                        return actions.logged_in() && api && api != owner && api->user_id() == "u_bob";
                    }),
                    "Actual replacement account did not authenticate");
            const auto replacement = actions.client();
            mark("account-sign-out-replacement-ready");
            wait_marker("account-sign-out-request-released");
            wait_marker("account-sign-out-old-request-processed");
            QElapsedTimer drain;
            drain.start();
            wait_for([&] { return drain.elapsed() >= 150; }, 300);
            require(actions.logged_in() && actions.client() == replacement && replacement->profile_get().ok,
                    "Late old-account logout changed or disconnected the replacement account");
        } else {
            wait_marker("account-sign-out-request-released");
        }
    }
    if (scenario == "failed-write-retry" || scenario == "persistent-write-failure") {
        require(wait_for([&] {
                    return !actions.host->property("accountSignOutError").toString().isEmpty() &&
                           !actions.host->property("accountSignOutWorking").toBool();
                }),
                "Failed authoritative logout did not expose a retryable error");
        require(actions.logged_in() && actions.client() == owner && owner->profile_get().ok && settings &&
                    more->isEnabled(),
                "Failed persistence retired or disabled the live original account");
        require(actions.host->grab().save(folder.filePath("account-sign-out-error.png")),
                "Actual logout failure capture failed");
        mark("account-sign-out-error-observed");
        wait_marker("account-sign-out-error-checked");
        if (scenario == "failed-write-retry") {
            activate(true);
        }
    }
    const bool expected_ended = scenario != "cancel" && scenario != "persistent-write-failure";
    if (scenario == "revoked-then-sign-in") {
        require(actions.logged_in() && actions.client()->user_id() == "u_bob", "Replacement identity was lost");
    } else if (scenario == "controller-closed") {
        require(actions.client() == owner, "Component-only fixture changed its host's provider");
    } else if (expected_ended) {
        require(wait_for([&] { return !actions.logged_in(); }), "Confirmed logout did not retire local account");
        require(!actions.client(), "Logout retained the active desktop provider");
    } else {
        require(actions.logged_in() && actions.client() == owner && owner->profile_get().ok,
                "Cancelled or failed logout lost the original usable account");
    }
    QSaveFile finished(folder.filePath("account-sign-out-native-finished.json"));
    const auto state =
        QJsonDocument(QJsonObject{{"local_retired", !actions.logged_in()}}).toJson(QJsonDocument::Compact);
    require(finished.open(QIODevice::WriteOnly) && finished.write(state) == state.size() && finished.commit(),
            "Atomic logout outcome publication failed");
    const auto result_path = folder.filePath("account-sign-out-authority.json");
    wait_marker("account-sign-out-authority.json");
    QFile result(result_path);
    require(result.open(QIODevice::ReadOnly), "Could not read owned logout authority result");
    QJsonParseError parse_error;
    const auto document = QJsonDocument::fromJson(result.readAll(), &parse_error);
    require(parse_error.error == QJsonParseError::NoError && document.isObject() &&
                document.object().value("ended").isBool(),
            "Owned logout authority result is malformed");
    require(document.object().value("ended").toBool() == expected_ended,
            "Actual native logout differs from authoritative server credential state");
    require(actions.host->grab().save(folder.filePath("account-sign-out-completed.png")),
            "Actual native logout outcome capture failed");
}

} // namespace telegram_like::client::app_desktop
