#include "app_desktop/tests/phone_sign_in_smoke.h"
#include "app_desktop/accounts/phone_sign_in_controller.h"
#include "app_desktop/desktop_widgets.h"

#include <QApplication>
#include <QAbstractButton>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGraphicsOpacityEffect>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QThread>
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
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QThread::msleep(5);
    }
    return ready();
}

QString read_text(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Owned phone test input is unavailable");
    return QString::fromUtf8(file.readAll());
}

} // namespace

void verify_phone_sign_in(const PhoneSignInSmokeActions& actions) {
    const QDir folder(actions.evidence);
    const auto config =
        QJsonDocument::fromJson(read_text(folder.filePath("phone-sign-in-input.json")).toUtf8()).object();
    const auto scenario = config["case"].toString("primary");
    const auto expected_user = config["expected_user"].toString().toStdString();
    const auto capture = [&](QWidget* widget, const QString& name) {
        require(widget && widget->isVisible(), "Actual phone capture target is unavailable");
        for (auto* label : widget->findChildren<QLabel*>("projectPhoneError")) {
            auto* opacity = qobject_cast<QGraphicsOpacityEffect*>(label->graphicsEffect());
            if (label->isVisible() && opacity) {
                require(wait_for([&] { return opacity->opacity() >= 0.99; }),
                        "Native phone error animation did not settle");
            }
        }
        require(widget && widget->isVisible() && widget->grab().save(folder.filePath(name + ".png")),
                "Actual phone page frame could not be saved");
    };
    const auto marker = [&](const QString& name) {
        QFile file(folder.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Owned phone marker failed");
    };
    const auto wait_marker = [&](const QString& name) {
        require(wait_for([&] { return QFile::exists(folder.filePath(name)); }, 25000),
                "Owned phone service marker was not observed");
    };
    if (scenario == "restart") {
        actions.restore_saved();
        require(wait_for([&] { return actions.current_user() == expected_user && actions.client()->is_connected(); }),
                "Saved phone account did not resume through the actual account runtime");
        require(actions.client()->conversation_sync().ok, "Restored phone account did not authorize sync");
        marker("phone-restart-complete");
        return;
    }
    const bool secondary = config["add_account"].toBool(false);
    if (secondary && scenario != "already-active-second") {
        actions.connect_primary();
    }
    const auto original = actions.client();
    const auto original_user = actions.current_user();
    const auto unchanged = [&] {
        return actions.client() == original && actions.current_user() == original_user &&
               (!secondary || (original->is_connected() && original->conversation_sync().ok));
    };
    QPointer<QDialog> page = secondary ? actions.open_secondary() : actions.open_primary();
    require(page && page->isVisible(), "Actual phone sign-in surface is missing");
    auto* tabs = page->findChild<QTabWidget*>("loginModeTabs");
    auto* entry = page->findChild<QPushButton*>("projectPhoneSignInEntry");
    require(tabs && entry, "Actual account form did not offer dedicated phone sign-in");
    auto* start = page->findChild<QPushButton*>("primary");
    require(start, "Actual welcome Start action is missing");
    start->click();
    require(wait_for([&] { return entry->isVisible(); }), "Actual phone entry action is not visible");
    entry->click();
    auto* number = page->findChild<QLineEdit*>("projectPhoneNumber");
    auto* calling_code = page->findChild<QLineEdit*>("projectPhoneCallingCode");
    auto* request = page->findChild<QPushButton*>("projectPhoneRequest");
    auto* code = page->findChild<NativeCodeInput*>("projectPhoneCode");
    auto* factor = page->findChild<QLineEdit*>("projectPhoneSecondFactor");
    require(number && calling_code && request && code && factor, "Dedicated phone controls are incomplete");
    calling_code->setText(config["calling_code"].toString("+1"));
    number->setText(config["number"].toString("5550000101"));
    require(wait_for([&] { return number->isVisible() && request->isEnabled(); }), "Native phone route is not ready");
    auto* country = page->findChild<QPushButton*>("projectPhoneCountry");
    require(country && country->height() == 61 && number->height() == 61 &&
                number->y() == country->y() + country->height() + 6,
            "Native country/phone fields overlap or differ from source geometry");
    if (scenario == "invalid-number") {
        require(bool(actions.native_phone_error), "Native phone error inspector is missing");
        auto* error = number->parentWidget()->findChild<QLabel*>("projectPhoneError");
        require(error, "Actual phone error label is missing");
        number->setText("123");
        request->click();
        require(wait_for([&] { return error->isVisible() && actions.native_phone_error(number); }),
                "Invalid phone entry did not show its actual native field error");
        capture(page, "phone-invalid-number");
        number->setText(config["number"].toString("5550000101"));
        require(wait_for([&] { return !error->isVisible() && !actions.native_phone_error(number); }),
                "Correcting the phone number left its old field error visible");
        require(unchanged(), "Invalid local phone entry changed the current account");
    }
    capture(page, "phone-entry");
    request->click();
    if (scenario == "close-request" || scenario == "phone-change") {
        wait_marker("phone-request-held");
        if (scenario == "close-request") {
            page->reject();
        } else {
            number->setText("5550000102");
        }
        marker("phone-release");
        require(wait_for([&] { return !page || !page->property("phoneSignInWorking").toBool(); }),
                "Canceled phone request remained busy");
        if (scenario == "phone-change") {
            require(number->isEnabled() && request->isEnabled(), "Canceled request left phone entry disabled");
        }
        require(unchanged(), "Canceled request replaced the current account");
        if (page) {
            page->reject();
        }
        marker("phone-ui-complete");
        return;
    }
    if (scenario == "unavailable" || scenario == "delivery-failed") {
        const auto error = scenario == "unavailable" ? "phone_otp_unavailable" : "phone_otp_delivery_failed";
        require(wait_for([&] { return page && page->property("phoneSignInError").toString() == error; }),
                "Phone delivery error was not presented");
        capture(page, "phone-delivery-error");
        require(unchanged(), "Delivery failure changed the current account");
        page->reject();
        marker("phone-ui-complete");
        return;
    }
    require(wait_for([&] { return code->isVisible() && code->isEnabled() && code->digitsCountMax() == 6; }),
            "Code page did not use the real challenge digit count");
    capture(page, "phone-code");
    require(unchanged(), "Challenge request signed in before verification");
    if (scenario == "cancel") {
        auto* back = page->findChild<QAbstractButton*>("loginBackButton");
        require(back && back->isVisible(), "Actual phone Back action is missing");
        back->click();
        require(wait_for([&] { return number->isVisible() && code->code().isEmpty(); }),
                "Back did not clear the issued code and return to phone entry");
        require(unchanged(), "Back from code changed the current account");
        if (page) {
            page->reject();
        }
        marker("phone-ui-complete");
        return;
    }
    if (scenario == "resend") {
        auto* resend = page->findChild<QPushButton*>("projectPhoneResend");
        require(resend && resend->isEnabled(), "Native resend action is missing");
        resend->click();
        require(wait_for([&] { return page->property("phoneSignInError").toString() == "phone_otp_rate_limited"; }),
                "Server resend cooldown was not preserved");
        capture(page, "phone-resend-error");
        resend->click();
        require(wait_for([&] {
                    return code->isVisible() && code->isEnabled() && !page->property("phoneSignInWorking").toBool() &&
                           page->property("phoneSignInError").toString().isEmpty();
                }),
                "Resend after the owned server cooldown did not recover");
    }
    const auto issued = read_text(config["code_path"].toString()).trimmed();
    require(issued.size() == 6, "Owned phone delivery receipt is missing");
    if (scenario == "expired") {
        auto* expiry = page->findChild<QLabel*>("projectPhoneExpiry");
        require(expiry && wait_for([&] { return expiry->text() == "You can request a new code."; }, 5000),
                "Phone expiry display did not use returned server metadata");
        wait_marker("phone-code-expired");
    }
    if (scenario == "persistence-failure") {
        code->setCode(issued);
        code->requestCode();
        require(wait_for([&] { return page->property("phoneSignInError").toString() == "unknown"; }),
                "Phone persistence failure did not display the authoritative error");
        capture(page, "phone-persistence-error");
        require(unchanged(), "Failed phone persistence replaced the current account");
    }
    if (scenario == "wrong-code") {
        auto wrong = issued;
        wrong[0] = wrong[0] == QLatin1Char('9') ? QLatin1Char('0') : QChar(wrong[0].unicode() + 1);
        code->setCode(wrong);
        code->requestCode();
        require(wait_for([&] { return page->property("phoneSignInError").toString() == "invalid_otp_code"; }),
                "Wrong phone code did not display the authoritative error");
        capture(page, "phone-code-error");
        require(unchanged(), "Wrong code changed the current account");
    }
    code->setCode(issued);
    code->requestCode();
    const bool interrupted = scenario == "close-verify" || scenario == "stale" || scenario == "covered" ||
                             scenario == "endpoint-change" || scenario == "lock" || scenario == "controller-closed";
    if (interrupted) {
        wait_marker("phone-verify-held");
        QPointer<QDialog> cover;
        if (scenario == "close-verify") {
            page->reject();
        } else if (scenario == "stale") {
            actions.invalidate();
        } else if (scenario == "covered") {
            cover = actions.cover();
        } else if (scenario == "endpoint-change") {
            auto* port = page->findChild<QSpinBox*>("loginPort");
            require(port, "Phone connection port is missing");
            port->setValue(port->value() == 65535 ? 65534 : port->value() + 1);
        } else if (scenario == "lock") {
            actions.set_locked(true);
        } else {
            auto* controller = page->findChild<QObject*>("projectPhoneSignInController");
            require(controller, "Owned phone controller is missing");
            delete controller;
        }
        marker("phone-release");
        wait_marker("phone-credential-revoked");
        require(unchanged(), "Stale phone credential replaced the current account");
        actions.set_locked(false);
        if (cover) {
            cover->reject();
        }
        if (page) {
            page->reject();
        }
        marker("phone-ui-complete");
        return;
    }
    if (scenario == "already-active-second") {
        require(
            wait_for([&] { return page && page->property("phoneSignInError").toString() == "account_already_active"; }),
            "An already active phone account was adopted twice");
        wait_marker("phone-credential-revoked");
        require(unchanged(), "Duplicate phone sign-in replaced its active owner");
        page->reject();
        marker("phone-ui-complete");
        return;
    }
    if (scenario == "expired" || scenario == "sync-failure") {
        const auto error = scenario == "expired" ? "otp_expired" : "unknown";
        require(wait_for([&] { return page && page->property("phoneSignInError").toString() == error; }),
                "Phone expiry or sync error was not presented");
        require(unchanged(), "Failed phone sign-in changed the current account");
        if (scenario == "sync-failure") {
            wait_marker("phone-credential-revoked");
        }
        page->reject();
        marker("phone-ui-complete");
        return;
    }
    if (scenario == "two-factor") {
        require(wait_for([&] { return factor->isVisible() && factor->isEnabled(); }),
                "Actual phone sign-in omitted the authenticator route");
        auto* factor_error = factor->parentWidget()->findChild<QLabel*>("projectPhoneError");
        require(factor_error && !factor_error->isVisible(),
                "Normal authenticator entry was presented as a protocol error");
        capture(page, "phone-second-factor");
        auto* next = page->findChild<QPushButton*>("projectPhoneFactorVerify");
        require(next, "Authenticator Next action is missing");
        const auto correct = read_text(config["factor_path"].toString()).trimmed();
        const auto wrong = read_text(config["wrong_factor_path"].toString()).trimmed();
        require(wrong.size() == 6 && wrong != correct, "Owned wrong-factor fixture is invalid");
        factor->setText(wrong);
        next->click();
        require(wait_for([&] { return page->property("phoneSignInError").toString() == "invalid_two_fa_code"; }),
                "Wrong authenticator code was accepted");
        capture(page, "phone-second-factor-error");
        require(unchanged(), "Wrong second factor changed the current account");
        require(code->code() == issued, "Rejected second factor discarded the still-valid phone code");
        const auto record_factor_state = [&](const QString& name) {
            auto* controller =
                static_cast<PhoneSignInController*>(page->findChild<QObject*>("projectPhoneSignInController"));
            require(controller, "Actual phone controller disappeared before factor retry");
            QFile state(folder.filePath(name));
            require(state.open(QIODevice::WriteOnly), "Factor retry state cannot be recorded");
            state.write(QJsonDocument(QJsonObject{{"factor_visible", factor->isVisible()},
                                                  {"factor_enabled", factor->isEnabled()},
                                                  {"next_enabled", next->isEnabled()},
                                                  {"acceptable", factor->hasAcceptableInput()},
                                                  {"code_length", code->code().size()},
                                                  {"step", static_cast<int>(controller->progress().step)},
                                                  {"working", controller->progress().working},
                                                  {"error", QString::fromStdString(controller->progress().error_code)}})
                            .toJson());
        };
        factor->setText(correct);
        record_factor_state("factor-before-retry.json");
        next->click();
        record_factor_state("factor-after-retry.json");
    }
    require(wait_for(
                [&] {
                    return !actions.current_user().empty() && actions.current_user() != original_user &&
                           (expected_user.empty() || actions.current_user() == expected_user) &&
                           actions.client()->is_connected() && (!page || !page->isVisible());
                },
                25000),
            "Real phone account did not reach the authenticated desktop");
    require(wait_for([&] { return !page; }), "Completed phone surface was not released");
    require(actions.client()->conversation_sync().ok, "Admitted phone account did not authorize sync");
    QFile summary(folder.filePath("phone-ui-result.json"));
    require(summary.open(QIODevice::WriteOnly), "Phone UI result cannot be saved");
    summary.write(QJsonDocument(QJsonObject{{"case", scenario},
                                            {"active_user", QString::fromStdString(actions.current_user())},
                                            {"authenticated", true}})
                      .toJson());
    if (scenario == "already-active") {
        auto second = config;
        second["case"] = "already-active-second";
        second["add_account"] = true;
        second["expected_user"] = QString::fromStdString(actions.current_user());
        QFile input(folder.filePath("phone-sign-in-input.json"));
        require(input.open(QIODevice::WriteOnly), "Duplicate phone configuration cannot be saved");
        input.write(QJsonDocument(second).toJson());
        input.close();
        verify_phone_sign_in(actions);
        return;
    }
    marker("phone-ui-complete");
}

} // namespace telegram_like::client::app_desktop
