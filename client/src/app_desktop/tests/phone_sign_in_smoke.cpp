#include "app_desktop/tests/phone_sign_in_smoke.h"
#include "app_desktop/accounts/phone_sign_in_controller.h"
#include "app_desktop/accounts/signup_photo_button.h"
#include "app_desktop/desktop_widgets.h"

#include <QApplication>
#include <QClipboard>
#include <QKeyEvent>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QScopeGuard>
#include <QTimer>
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
#include <QVariantAnimation>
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
        const QPointer<QWidget> target(widget);
        require(target && target->isVisible(), "Actual phone capture target is unavailable");
        require(wait_for([&] {
                    if (!target) {
                        return true;
                    }
                    for (auto* animation : target->findChildren<QVariantAnimation*>()) {
                        const auto name = animation->objectName();
                        if ((name == "nativePlaceholderAnimation" || name == "nativeFieldFocusAnimation" ||
                             name == "nativeFieldBorderAnimation" || name == "nativeFieldErrorAnimation" ||
                             name == "phoneSignupPhotoMotion") &&
                            animation->state() != QAbstractAnimation::Stopped) {
                            return false;
                        }
                    }
                    return true;
                }),
                "Native phone field animations did not settle before capture");
        require(target && target->isVisible(), "Actual phone capture target disappeared");
        for (auto* label : target->findChildren<QLabel*>("projectPhoneError")) {
            const QPointer<QGraphicsOpacityEffect> opacity =
                qobject_cast<QGraphicsOpacityEffect*>(label->graphicsEffect());
            if (label->isVisible() && opacity) {
                require(wait_for([&] { return !target || !opacity || opacity->opacity() >= 0.99; }) && target &&
                            opacity,
                        "Native phone error animation did not settle");
            }
        }
        require(target && target->isVisible() && target->grab().save(folder.filePath(name + ".png")),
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
    const auto verify_photo = [&] {
        const auto profile = actions.client()->profile_get();
        require(profile.ok && profile.user_id == actions.current_user(), "Photo profile has the wrong owner");
        if (!config["photo_expected"].toBool()) {
            require(profile.avatar_attachment_id.empty(), "Canceled or failed signup photo was saved");
            return;
        }
        require(!profile.avatar_attachment_id.empty(), "Chosen signup photo was not saved");
        const auto fetched = actions.client()->fetch_attachment(profile.avatar_attachment_id);
        require(fetched.ok, "Authenticated new owner could not fetch the signup photo");
        const auto image = QImage::fromData(QByteArray::fromStdString(fetched.content), "PNG");
        require(image.size() == QSize(512, 512) && image.pixelColor(256, 256) == QColor("#15a392"),
                "Saved signup photo differs from the actual edited image");
    };
    if (scenario == "restart") {
        actions.restore_saved();
        require(wait_for([&] { return actions.current_user() == expected_user && actions.client()->is_connected(); }),
                "Saved phone account did not resume through the actual account runtime");
        require(actions.client()->conversation_sync().ok, "Restored phone account did not authorize sync");
        if (config["choose_photo"].toBool()) {
            verify_photo();
        }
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
    const auto submit_issued = [&] {
        auto* first = page->findChild<QLineEdit*>("projectPhoneFirstName");
        auto* last = page->findChild<QLineEdit*>("projectPhoneLastName");
        auto* finish = page->findChild<QPushButton*>("projectPhoneFinish");
        require(first && last && finish, "Native phone signup controls are missing");
        if (first->isVisible()) {
            finish->click();
            return true;
        }
        code->setCode(issued);
        code->requestCode();
        const bool settled = wait_for(
            [&] {
                if (!page || !page->isVisible() || QFile::exists(folder.filePath("phone-verify-held"))) {
                    return true;
                }
                const auto error = page->property("phoneSignInError").toString();
                // The actual intro transition hides arriving controls for its slide.
                // A completed RPC alone does not mean the name/factor page is ready.
                return (first->isVisible() && finish->isVisible() && finish->isEnabled()) ||
                       (factor->isVisible() && factor->isEnabled()) ||
                       (!page->property("phoneSignInWorking").toBool() && !error.isEmpty() &&
                        error != "phone_signup_required" && error != "two_fa_required");
            },
            25000);
        if (!settled && page) {
            capture(page, "phone-signup-readiness-failure");
            QFile diagnosis(folder.filePath("phone-signup-readiness.json"));
            require(diagnosis.open(QIODevice::WriteOnly), "Signup readiness state cannot be saved");
            diagnosis.write(QJsonDocument(QJsonObject{{"step", page->property("phoneSignInStep").toInt()},
                                                      {"working", page->property("phoneSignInWorking").toBool()},
                                                      {"error", page->property("phoneSignInError").toString()},
                                                      {"first_visible", first->isVisible()},
                                                      {"finish_visible", finish->isVisible()},
                                                      {"factor_visible", factor->isVisible()},
                                                      {"code_length", code->code().size()}})
                                .toJson());
        }
        require(settled, "Phone verification did not settle or show actual signup/factor controls");
        if (!page || !first->isVisible()) {
            return true;
        }
        require(config["signup_expected"].toBool(), "Existing phone owner unexpectedly entered signup");
        require(unchanged() && first->height() == 61 && last->height() == 61 && last->y() == first->y() + 67,
                "Signup adopted an owner early or broke native name geometry");
        capture(page, "phone-signup");
        marker("phone-signup-ready");
        auto* photo = dynamic_cast<SignupPhotoButton*>(page->findChild<QAbstractButton*>("projectPhoneSignupPhoto"));
        require(photo && photo->size() == QSize(72, 72) && photo->x() == finish->x() + 228 &&
                    photo->y() + 86 == first->y() && !photo->accessibleName().isEmpty(),
                "Signup photo does not use source geometry or accessibility");
        const auto empty_photo = photo->grab().toImage();
        const auto ratio = empty_photo.devicePixelRatio();
        int camera_pixels = 0;
        // The camera lies wholly inside this circle-interior rectangle;
        // the surrounding page cannot satisfy the foreground witness.
        for (int y = int(23 * ratio); y < int(49 * ratio); ++y) {
            for (int x = int(21 * ratio); x < int(51 * ratio); ++x) {
                const auto pixel = empty_photo.pixelColor(x, y);
                camera_pixels += pixel.red() > 230 && pixel.green() > 230 && pixel.blue() > 230;
            }
        }
        require(camera_pixels > 12, "Native signup photo camera glyph is missing");
        if (config["choose_photo"].toBool()) {
            bool menu_seen = false;
            bool paste_seen = false;
            {
                auto* clipboard = QApplication::clipboard();
                auto saved = std::make_unique<QMimeData>();
                if (const auto* original_mime = clipboard->mimeData()) {
                    for (const auto& format : original_mime->formats()) {
                        saved->setData(format, original_mime->data(format));
                    }
                    if (original_mime->hasImage()) {
                        saved->setImageData(original_mime->imageData());
                    }
                }
                const auto restore = qScopeGuard([clipboard, saved = saved.release()] { clipboard->setMimeData(saved); });
                QImage fixture(160, 120, QImage::Format_ARGB32);
                fixture.fill(QColor("#15a392"));
                QPainter painter(&fixture);
                painter.fillRect(0, 0, 20, 120, QColor("#bc2941"));
                painter.end();
                clipboard->setImage(fixture);
                QTimer::singleShot(0, page, [&] {
                    auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                    if (!menu) {
                        return;
                    }
                    QAction* paste = nullptr;
                    for (auto* action : menu->actions()) {
                        menu_seen |= action->text() == "Choose Photo" && !action->icon().isNull();
                        if (action->text() == "Paste from Clipboard") {
                            paste = action;
                            paste_seen = !action->icon().isNull();
                        }
                    }
                    capture(menu, "phone-signup-photo-source");
                    menu->close();
                    if (paste && scenario != "signup-photo-source-cancel") {
                        paste->trigger();
                    }
                });
                if (scenario == "signup-photo") {
                    photo->setFocus();
                    QKeyEvent key(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                    QCoreApplication::sendEvent(photo, &key);
                } else {
                    photo->click();
                }
            }
            require(menu_seen && paste_seen, "Real native photo source menu was not offered");
            if (scenario == "signup-photo-source-cancel") {
                require(actions.active_dialog() == page && photo->photo().isNull() && finish->isEnabled(),
                        "Canceled source menu changed the signup photo or disabled Finish");
            } else {
                QPointer<QDialog> editor;
                require(wait_for([&] {
                            editor = actions.active_dialog();
                            return editor && editor->objectName() == "photoEditorModal" && editor->isVisible();
                        }), "Actual signup photo editor is missing");
                require(!finish->isEnabled() && !photo->isEnabled() && unchanged(),
                        "Photo editor allowed premature Finish or changed account");
                auto* apply = editor->findChild<QAbstractButton*>("photoEditorApply");
                auto* cancel = editor->findChild<QAbstractButton*>("photoEditorCancel");
                auto* rotate = editor->findChild<QAbstractButton*>("photoEditorRotate");
                auto* flip = editor->findChild<QAbstractButton*>("photoEditorFlip");
                require(apply && cancel && rotate && flip, "Native crop actions are missing");
                rotate->click();
                flip->click();
                capture(editor, "phone-signup-photo-crop");
                if (scenario == "signup-photo-color") {
                    auto* paint = editor->findChild<QAbstractButton*>("photoEditorPaint");
                    auto* color = editor->findChild<QAbstractButton*>("photoEditorColor");
                    auto* plus = editor->findChild<QAbstractButton*>("photoEditorPalettePlus");
                    require(paint && color && plus, "Owned photo color controls are missing");
                    paint->click();
                    require(wait_for([&] { return color->isVisible(); }), "Photo paint tools did not arrive");
                    color->click();
                    require(wait_for([&] { return plus->isVisible(); }), "Photo palette did not arrive");
                    plus->click();
                    QPointer<QDialog> child;
                    require(wait_for([&] {
                                child = actions.active_dialog();
                                return child && child->objectName() == "photoColorModal";
                            }), "Actual owned photo color editor did not open");
                    require(!finish->isEnabled() && unchanged(), "Color child enabled signup or changed owner");
                    capture(child, "phone-signup-photo-color");
                    auto* cancel_color = child->findChild<QAbstractButton*>("photoColorCancel");
                    require(cancel_color, "Photo color Cancel is missing");
                    cancel_color->click();
                    require(wait_for([&] { return actions.active_dialog() == editor; }),
                            "Color child did not restore its editor");
                    auto* done_paint = editor->findChild<QAbstractButton*>("photoEditorPaintDone");
                    require(done_paint, "Photo paint Done is missing");
                    done_paint->click();
                    require(wait_for([&] { return apply->isVisible(); }), "Photo crop controls did not return");
                }
                if (scenario == "signup-photo-editor-stale" || scenario == "signup-photo-covered") {
                    QPointer<QDialog> cover;
                    if (scenario == "signup-photo-editor-stale") {
                        actions.invalidate();
                    } else {
                        cover = actions.cover();
                    }
                    apply->click();
                    require(photo->photo().isNull() && unchanged(), "Stale or covered editor applied a signup draft");
                    if (cover) {
                        cover->reject();
                    }
                    if (editor) {
                        editor->reject();
                    }
                    page->reject();
                    marker("phone-ui-complete");
                    return false;
                }
                if (scenario == "signup-photo-editor-cancel") {
                    cancel->click();
                } else {
                    apply->click();
                }
                require(wait_for([&] { return actions.active_dialog() == page && finish->isEnabled(); }),
                        "Photo editor did not restore the same live signup");
                require(photo->photo().isNull() == (scenario == "signup-photo-editor-cancel"),
                        "Photo Apply/Cancel did not preserve its local draft semantics");
                capture(page, "phone-signup-photo-selected");
                if (scenario == "signup-photo-close") {
                    page->reject();
                    require(unchanged(), "Closing selected photo signup changed the current account");
                    marker("phone-ui-complete");
                    return false;
                }
            }
        }

        if (scenario == "signup-close" || scenario == "signup-back" || scenario == "signup-stale" ||
            scenario == "signup-endpoint" || scenario == "signup-covered" || scenario == "signup-lock" ||
            scenario == "signup-controller-closed") {
            QPointer<QDialog> cover;
            if (scenario == "signup-close") {
                page->reject();
            } else if (scenario == "signup-back") {
                auto* back = page->findChild<QAbstractButton*>("loginBackButton");
                require(back && back->isVisible(), "Signup Back action is missing");
                back->click();
                require(
                    wait_for([&] { return number->isVisible() && first->text().isEmpty() && code->code().isEmpty(); }),
                    "Signup Back did not clear credentials and restore phone entry");
                require(photo->photo().isNull(), "Signup Back retained the selected photo draft");
            } else {
                if (scenario == "signup-stale") {
                    actions.invalidate();
                } else if (scenario == "signup-endpoint") {
                    auto* port = page->findChild<QSpinBox*>("loginPort");
                    require(port, "Signup endpoint control is missing");
                    port->setValue(port->value() == 65535 ? 65534 : port->value() + 1);
                } else if (scenario == "signup-covered") {
                    cover = actions.cover();
                } else if (scenario == "signup-lock") {
                    actions.set_locked(true);
                } else {
                    delete page->findChild<QObject*>("projectPhoneSignInController");
                }
                first->setText("Must not");
                last->setText("Create");
                finish->click();
            }
            require(unchanged(), "Canceled signup replaced the original account");
            actions.set_locked(false);
            if (cover) {
                cover->reject();
            }
            if (page) {
                page->reject();
            }
            marker("phone-ui-complete");
            return false;
        }
        if (scenario == "signup-invalid") {
            finish->click();
            auto* error = first->parentWidget()->findChild<QLabel*>("projectPhoneError");
            require(error && wait_for([&] { return error->isVisible(); }) && unchanged(),
                    "Empty first name was not rejected before account creation");
            capture(page, "phone-signup-empty-name");
            first->setText(QString(65, QLatin1Char('A')));
            finish->click();
            require(!first->hasAcceptableInput() && unchanged(), "Over-limit first name was accepted");
            capture(page, "phone-signup-name-limit");
        }
        if (scenario == "signup-expired") {
            wait_marker("phone-signup-expired");
        }
        first->setText(config["signup_first"].toString("  Phone  "));
        last->setText(config["signup_last"].toString("  Owner  "));
        require(first->hasAcceptableInput() && last->hasAcceptableInput(),
                "Valid canonical signup names were rejected");
        capture(page, "phone-signup-filled");
        finish->click();
        return true;
    };
    if (scenario == "persistence-failure") {
        if (!submit_issued()) {
            return;
        }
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
    if (!submit_issued()) {
        return;
    }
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
    if (scenario == "expired" || scenario == "signup-expired" || scenario == "sync-failure") {
        const auto error = scenario == "sync-failure" ? "unknown" : "otp_expired";
        require(wait_for([&] { return page && page->property("phoneSignInError").toString() == error; }),
                "Phone expiry or sync error was not presented");
        require(unchanged(), "Failed phone sign-in changed the current account");
        if (scenario == "signup-expired") {
            require(wait_for([&] {
                        return code->isVisible() && !page->findChild<QLineEdit*>("projectPhoneFirstName")->isVisible();
                    }),
                    "Expired signup did not return to the source code step");
            auto* expiry = page->findChild<QLabel*>("projectPhoneExpiry");
            require(expiry && wait_for([&] { return expiry->text() == "You can request a new code."; }),
                    "Authoritative signup expiry left a misleading local countdown");
            capture(page, "phone-signup-expired-code");
        }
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
    if (config["choose_photo"].toBool()) {
        if (scenario == "signup-photo-upload-stale") {
            wait_marker("phone-photo-held");
            actions.invalidate();
            marker("phone-release");
            wait_marker("phone-photo-replied");
            require(actions.client()->profile_get().ok, "Held signup photo lost its authenticated owner");
            qApp->processEvents();
            require(actions.host->property("signupPhotoUploadState").toString() != "saved",
                    "Late signup photo result updated a stale generation");
        } else if (scenario == "signup-photo-upload-failure") {
            require(wait_for([&] {
                        return actions.host->property("signupPhotoUploadState").toString() == "failed";
                    }), "Signup photo upload failure was not reported");
            require(wait_for([&] {
                        auto* toast = actions.host->findChild<QLabel*>("nativeToast");
                        const auto* opacity = toast
                            ? qobject_cast<QGraphicsOpacityEffect*>(toast->graphicsEffect()) : nullptr;
                        return toast && toast->isVisible() && opacity && opacity->opacity() >= 0.99 &&
                               toast->text() == "Could not save your profile photo. You can retry from Settings.";
                    }), "Signup photo failure did not show the actual readable native toast");
            capture(actions.host, "phone-signup-photo-upload-error");
        } else if (config["photo_expected"].toBool()) {
            require(wait_for([&] {
                        return actions.host->property("signupPhotoUploadState").toString() == "saved";
                    }), "Real signup photo upload did not complete");
        }
        verify_photo();
    }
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
        second["signup_expected"] = false;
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
