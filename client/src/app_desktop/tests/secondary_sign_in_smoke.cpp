#include "app_desktop/tests/secondary_sign_in_smoke.h"
#include "app_desktop/bubble_list_view.h"

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QRawFont>
#include <QThread>
#include <QSpinBox>
#include <QEvent>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& predicate, int timeout_ms = 15000) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < timeout_ms) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return predicate();
}
} // namespace

void verify_secondary_sign_in(const SecondarySignInSmokeActions& actions) {
    const QDir folder(actions.evidence);
    QFile input(folder.filePath("secondary-sign-in-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned secondary sign-in configuration missing");
    const auto config = QJsonDocument::fromJson(input.readAll()).object();
    const auto scenario = config["case"].toString("success");
    const auto original = actions.client();
    const auto original_user = actions.current_user();
    const auto original_size = actions.host->size();
    const auto mark = [&](const QString& name) {
        QFile file(folder.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Secondary sign-in marker failed");
    };
    const auto wait_marker = [&](const QString& name) {
        require(wait_for([&] { return QFile::exists(folder.filePath(name)); }, 25000),
                "Owned secondary sign-in coordination marker missing");
    };
    const auto capture = [&](QWidget* widget, const QString& name) {
        require(widget && widget->isVisible() && widget->grab().save(folder.filePath(name + ".png")),
                "Actual secondary sign-in capture failed");
    };
    struct Form {
        QPointer<QDialog> page;
        QLineEdit* identifier;
        QLineEdit* password;
        QPushButton* next;
        QLabel* status;
    };
    const auto open = [&](const QString& identifier, const QString& password) {
        Form form;
        form.page = actions.open_secondary();
        require(form.page && form.page->isVisible() && actions.current_unchanged(),
                "Actual Add Account did not preserve its owner");
        auto* start = form.page->findChild<QPushButton*>("primary");
        form.identifier = form.page->findChild<QLineEdit*>("loginAccountUsername");
        form.password = form.page->findChild<QLineEdit*>("loginAccountPassword");
        form.next = form.page->findChild<QPushButton*>("loginAccountNext");
        form.status = form.page->findChild<QLabel*>("loginStatus");
        require(start && form.identifier && form.password && form.next && form.status,
                "Actual secondary sign-in fields missing");
        start->click();
        require(wait_for([&] { return form.identifier->isVisible() && form.next->isVisible(); }),
                "Account step did not open");
        form.identifier->setText(identifier);
        form.password->setText(password);
        form.password->ensurePolished();
        require(!form.password->displayText().isEmpty() && form.password->displayText().at(0).unicode() == 0x2022 &&
                    QRawFont::fromFont(form.password->font()).supportsCharacter(uint(0x2022)),
                "Actual account password mask is missing from the native font");
        require(actions.current_unchanged(), "Editing secondary inputs contaminated the active account");
        return form;
    };
    if (scenario == "old-send") {
        actions.send_text("Owned message before account activation");
        wait_marker("secondary-old-send-held");
    }
    auto form = open(config["identifier"].toString(), config["password"].toString());
    const auto set_port = [&](int value) {
        auto* settings = form.page->findChild<QPushButton*>("loginSettingsButton");
        auto* port = form.page->findChild<QSpinBox*>("loginPort");
        require(settings && port, "Actual account connection settings missing");
        settings->click();
        require(wait_for([&] { return port->isVisible(); }), "Connection settings did not open");
        port->setValue(value);
        settings->click();
    };
    if (scenario == "connect-failure") {
        set_port(config["closed_port"].toInt());
    }
    form.next->click();
    require(!form.status->text().contains("unavailable", Qt::CaseInsensitive),
            "Actual secondary sign-in remains explicitly unavailable; old account was not disconnected");
    const bool failing = scenario == "wrong-password" || scenario == "sync-failure" || scenario == "cleanup-retry" ||
                         scenario == "two-factor" || scenario == "connect-failure" || scenario == "already-active";
    if (failing) {
        require(
            wait_for([&] { return form.page && !form.page->property("secondarySignInError").toString().isEmpty(); }),
            "Actual secondary sign-in failure was not exposed");
        require(wait_for([&] { return actions.pending() == 0; }), "Failed candidate cleanup did not settle");
        require(actions.current_unchanged() && original->profile_get().ok,
                "Failed sign-in changed or disconnected the original account");
        capture(form.page, "secondary-error");
        mark("secondary-error-observed");
        wait_marker("secondary-error-checked");
        if (scenario == "already-active") {
            require(actions.cleanup_errors() == 0, "Duplicate-account cleanup failed");
            form.page->reject();
            require(actions.current_unchanged(), "Duplicate account changed original identity");
            mark("secondary-sign-in-passed");
            return;
        }
        if (scenario == "two-factor") {
            require(form.page->property("secondarySignInError").toString() == "two_fa_required",
                    "Required factor changed the machine error code");
            require(form.status->text() == "Enter the code from your authenticator.",
                    "Secondary sign-in exposed an API factor instruction");
            auto* factor = form.page->findChild<QLineEdit*>("loginTwoFactorCode");
            require(factor && factor->isVisible(), "Actual two-factor input did not open");
            factor->setText(config["invalid_factor"].toString());
            form.next->click();
            require(wait_for([&] {
                        return form.page->property("secondarySignInError").toString() == "invalid_two_fa_code";
                    }),
                    "Invalid authenticator code was not rejected");
            require(actions.current_unchanged(), "Wrong second factor changed the active account");
            require(form.status->text() == "The authenticator code was rejected. Try a new code.",
                    "Rejected factor did not show the native instruction");
            capture(form.page, "secondary-invalid-factor");
            factor->setText(config["factor"].toString());
        }
        if (scenario == "connect-failure") {
            set_port(config["service_port"].toInt());
        }
        form.password->setText(config["correct_password"].toString());
        form.next->click();
    }
    const bool held = scenario == "cancel" || scenario == "closed" || scenario == "stale" || scenario == "covered" ||
                      scenario == "controller-closed" || scenario == "late";
    if (held) {
        wait_marker("secondary-request-held");
        require(actions.current_unchanged() && original->profile_get().ok,
                "Pending secondary sign-in disrupted the original live account");
        mark("secondary-owner-push-ready");
        wait_marker("secondary-owner-push.json");
        QFile delivered(folder.filePath("secondary-owner-push.json"));
        require(delivered.open(QIODevice::ReadOnly), "Owned live message record missing");
        const auto message_id = QJsonDocument::fromJson(delivered.readAll()).object()["message_id"].toString();
        require(!message_id.isEmpty(), "Owned live message ID missing");
        require(wait_for([&] {
                    for (auto* view : actions.host->findChildren<BubbleListView*>()) {
                        for (int row = 0; row < view->model()->rowCount(); ++row) {
                            if (view->messageIdAtRow(row) == message_id) {
                                return true;
                            }
                        }
                    }
                    return false;
                }),
                "Original actual message view stopped receiving during secondary sign-in");
        QPointer<QDialog> cover;
        if (scenario == "covered") {
            cover = actions.cover();
            require(cover && cover->isVisible(), "Actual covering modal missing");
        } else if (scenario == "stale") {
            actions.invalidate();
        } else {
            form.page->reject();
            if (scenario == "controller-closed") {
                actions.destroy_controller();
            }
        }
        if (scenario == "late") {
            require(wait_for([&] {
                        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                        return !form.page;
                    }),
                    "Cancelled account form was not released");
            form = open(config["alternate_identifier"].toString(), config["alternate_password"].toString());
            form.next->click();
            require(
                wait_for([&] { return actions.current_user() == config["expected_user"].toString().toStdString(); }),
                "Newer account attempt did not activate");
        }
        mark("secondary-held-observed");
        wait_marker("secondary-request-released");
        wait_marker("secondary-cleanup-checked");
        require(wait_for([&] { return actions.pending() == 0; }), "Abandoned candidate work did not settle");
        if (scenario == "late") {
            require(actions.current_user() == config["expected_user"].toString().toStdString(),
                    "Older sign-in reply replaced the newer account");
        } else {
            require(actions.current_user() == original_user && actions.client() == original &&
                        original->profile_get().ok,
                    "Cancelled, covered, stale or closed attempt replaced its original account");
            if (scenario != "stale") {
                require(actions.current_unchanged(), "Abandoned attempt changed original fields");
            }
        }
        if (cover) {
            require(cover->isVisible() && actions.active_dialog() == cover,
                    "Late sign-in dismissed or replaced a different modal");
            cover->reject();
            require(wait_for([&] { return form.page && form.page->isVisible() && form.next->isEnabled(); }),
                    "Covered account form did not become retryable");
            capture(form.page, "secondary-covered-return");
        }
        require(actions.cleanup_errors() == 0, "Abandoned session cleanup failed");
        mark("secondary-sign-in-passed");
        return;
    }
    require(wait_for([&] { return actions.current_user() == config["expected_user"].toString().toStdString(); }),
            "Actual successful secondary sign-in did not activate its authoritative account");
    require(actions.client() != original && actions.client()->is_connected(), "New account provider was not installed");
    require(actions.client()->profile_get().ok, "Activated account cannot query the actual service");
    require(actions.host->size() == original_size, "Successful sign-in left the main window at login size");
    if (scenario == "old-send") {
        mark("secondary-new-account-ready");
        wait_marker("secondary-old-send-released");
        require(wait_for([&] { return actions.send_completions() > 0; }), "Old send completion was not observed");
        require(!actions.has_conversation(config["private_conversation"].toString().toStdString()),
                "Old private conversation leaked into the new account after a stale completion");
    }
    require(actions.cleanup_errors() == 0, "Candidate retry cleanup failed");
    capture(actions.host, "secondary-active-account");
    mark("secondary-sign-in-passed");
}
} // namespace telegram_like::client::app_desktop
