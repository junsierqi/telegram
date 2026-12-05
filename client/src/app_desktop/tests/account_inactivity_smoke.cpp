#include "app_desktop/tests/account_inactivity_smoke.h"
#include <QApplication>
#include <QAbstractButton>
#include <QDialog>
#include <QDir>
#include <QEventLoop>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPointer>
#include <QRadioButton>
#include <QScopeGuard>
#include <QScrollArea>
#include <QTimer>
#include <iostream>
#include <stdexcept>
namespace telegram_like::client::app_desktop {
namespace {
void require(bool ok, const char* text) {
    if (!ok) {
        throw std::runtime_error(text);
    }
}
bool wait(const std::function<bool()>& check) {
    if (check()) {
        return true;
    }
    QEventLoop loop;
    QTimer poll, deadline;
    poll.setInterval(10);
    deadline.setSingleShot(true);
    deadline.setTimerType(Qt::PreciseTimer);
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        if (check()) {
            loop.quit();
        }
    });
    QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
    poll.start();
    deadline.start(8000);
    loop.exec();
    return check();
}
void reveal(QWidget* page, QWidget* target) {
    for (int i = 0; i < 2; ++i) {
        qApp->processEvents();
        for (auto* scroll : page->findChildren<QScrollArea*>()) {
            if (scroll->widget() && scroll->widget()->isAncestorOf(target)) {
                scroll->ensureWidgetVisible(target, 0, 8);
            }
        }
    }
}
void mouse(QWidget* widget, QPoint point) {
    require(widget && widget->isVisible() && widget->isEnabled(), "Profile privacy mouse target unavailable");
    const QPointF global(widget->mapToGlobal(point));
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), global, Qt::LeftButton, Qt::NoButton,
                        Qt::NoModifier);
    QApplication::sendEvent(widget, &press);
    QApplication::sendEvent(widget, &release);
}
void click(QWidget* page, QWidget* widget) {
    require(page && widget, "Profile privacy control missing");
    const QPointer<QWidget> life(widget);
    reveal(page, widget);
    require(wait([&] { return life && life->isVisible() && life->isEnabled(); }),
            "Profile privacy control closed or unavailable before click");
    mouse(life, life->rect().center());
}
void key(QWidget* widget, int value) {
    require(widget, "Profile privacy keyboard target missing");
    widget->setFocus();
    QKeyEvent press(QEvent::KeyPress, value, Qt::NoModifier), release(QEvent::KeyRelease, value, Qt::NoModifier);
    QApplication::sendEvent(widget, &press);
    QApplication::sendEvent(widget, &release);
}
QAbstractButton* named(QWidget* page, const char* name) {
    auto* value = page ? page->findChild<QAbstractButton*>(name) : nullptr;
    require(value, "Profile privacy named control missing");
    return value;
}
QAbstractButton* titled(QWidget* page, const QString& title) {
    require(page, "Profile privacy button page missing");
    for (auto* value : page->findChildren<QAbstractButton*>()) {
        if (value->text() == title) {
            return value;
        }
    }
    throw std::runtime_error("Profile privacy titled control missing");
}
bool label(QWidget* page, const QString& text) {
    for (auto* value : page->findChildren<QLabel*>()) {
        if (value->text() == text) {
            return true;
        }
    }
    return false;
}
void capture(QWidget* page, const QString& output, const QString& name) {
    QEventLoop animation;
    QTimer::singleShot(250, &animation, &QEventLoop::quit);
    animation.exec();
    require(page->grab().save(QDir(output).filePath(name + ".png")), "Profile privacy screenshot failed");
}

QDialog* active(const AccountInactivitySmokeActions& a, const char* name) {
    auto* page = a.active();
    require(page && page->objectName() == name, "Account inactivity actual dialog missing");
    return page;
}
void select(QDialog* page, int days, bool keyboard = false) {
    for (auto* radio : page->findChildren<QRadioButton*>("accountInactivityOption")) {
        if (radio->property("inactivityDays") == days) {
            if (keyboard) {
                reveal(page, radio);
                key(radio, Qt::Key_Space);
            } else {
                click(page, radio);
            }
            require(radio->isChecked(), "Actual account inactivity selection failed");
            return;
        }
    }
    throw std::runtime_error("Source account period missing");
}
int selected(QDialog* page) {
    for (auto* radio : page->findChildren<QRadioButton*>("accountInactivityOption")) {
        if (radio->isChecked()) {
            return radio->property("inactivityDays").toInt();
        }
    }
    return 0;
}
} // namespace
void run_account_inactivity_smoke(const AccountInactivitySmokeActions& a) {
    const auto cleanup = qScopeGuard([&] {
        a.close();
        a.restoreOwner();
        a.setAvailable(true);
        a.useOther(false);
    });
    const auto actor = a.actor(), composer = a.composer();
    const auto count = a.messageCount();
    const auto snapshot = [&] {
        const auto result = a.read();
        require(result.ok && result.snapshot.has_value(), "Actual account inactivity snapshot missing");
        return *result.snapshot;
    };
    auto current = snapshot();
    require(current.days == 365 && current.revision == 1, "Explicit account inactivity fixture changed");
    for (int mode = 0; mode < 4; ++mode) {
        auto forged = current;
        if (mode == 0) {
            forged.actor = "another-user";
        }
        if (mode == 1) {
            forged.account_scope = "another-provider";
        }
        if (mode == 2) {
            ++forged.revision;
        }
        const auto result = a.write(forged, mode == 3 ? 7 : 30);
        require(!result.ok && snapshot() == current, "Invalid account inactivity update partially mutated state");
        if (mode < 2) {
            require(!result.snapshot, "Foreign account inactivity update disclosed snapshot");
        }
    }
    const auto open = [&]() -> QDialog* {
        auto* parent = a.privacy();
        require(label(parent, "Delete my account"), "Account inactivity parent section missing");
        auto* row = named(parent, "privacyAccountInactivity");
        require(row->text() == "If away for...", "Source account inactivity parent caption wrong");
        click(parent, row);
        return active(a, "accountInactivityModal");
    };
    auto* form = open();
    require(label(form, "Account self-destruction") &&
                label(form, "Saving enables automatic account deletion after the selected period without account "
                            "activity. Other people can retain their conversation history."),
            "Account inactivity did not explain the service's deletion and retention rules");
    const QList<int> periods = {30, 90, 180, 365, 548, 720};
    const QStringList captions = {"1 month", "3 months", "6 months", "12 months", "18 months", "24 months"};
    auto radios = form->findChildren<QRadioButton*>("accountInactivityOption");
    require(radios.size() == 6, "Account editor reused session or message TTL choices");
    for (int i = 0; i < 6; ++i) {
        require(radios[i]->property("inactivityDays") == periods[i] && radios[i]->text() == captions[i],
                "Source account inactivity period/label order changed");
    }
    require(selected(form) == 365, "Preloaded account period not selected");
    select(form, 548, true);
    capture(form, a.output, "account-inactivity-draft-runtime");
    const QPointer<QAbstractButton> closedSave(named(form, "accountInactivitySave"));
    click(form, named(form, "accountInactivityCancel"));
    if (closedSave) {
        closedSave->click();
    }
    require(snapshot() == current, "Cancelled account inactivity draft committed");
    form = open();
    select(form, 548);
    const QPointer<QDialog> owner(form);
    const QPointer<QAbstractButton> coveredSave(named(form, "accountInactivitySave"));
    auto* cover = a.privacy();
    coveredSave->click();
    require(a.active() == cover && snapshot() == current, "Covered account inactivity Save committed");
    cover->reject();
    require(wait([&] { return a.active() == owner; }), "Cover dismissal lost account editor");
    click(form, named(form, "accountInactivitySave"));
    require(snapshot().days == 548 && snapshot().revision == current.revision + 1,
            "Account inactivity Save did not persist canonical result");
    a.close();
    auto* parent = a.privacy();
    require(named(parent, "privacyAccountInactivity")->property("value") == "18 months",
            "Account inactivity parent summary lost result");
    click(parent, named(parent, "privacyAccountInactivity"));
    form = active(a, "accountInactivityModal");
    require(selected(form) == 548, "Account inactivity reopen lost saved choice");
    capture(form, a.output, "account-inactivity-saved-runtime");
    current = snapshot();
    select(form, 180);
    require(a.write(current, 90).ok, "Concurrent account inactivity fixture failed");
    const auto concurrent = snapshot();
    click(form, named(form, "accountInactivitySave"));
    require(a.active() == form && snapshot() == concurrent && selected(form) == 180 &&
                !form->findChild<QLabel*>("accountInactivityStatus")->text().isEmpty(),
            "Account inactivity conflict overwrote the current period or lost the draft");
    a.close();
    form = open();
    require(selected(form) == 90, "Reopening the account inactivity editor did not load the current period");
    select(form, 180);
    click(form, named(form, "accountInactivitySave"));
    require(snapshot().days == 180 && snapshot().revision == concurrent.revision + 1,
            "Account inactivity retry after reloading failed");
    form = open();
    select(form, 720);
    current = snapshot();
    a.setAvailable(false);
    click(form, named(form, "accountInactivitySave"));
    require(a.active() == form && selected(form) == 720 &&
                !form->findChild<QLabel*>("accountInactivityStatus")->text().isEmpty(),
            "Account inactivity service error closed/lost draft");
    a.setAvailable(true);
    require(snapshot() == current, "Failed account inactivity save mutated provider");
    click(form, named(form, "accountInactivitySave"));
    require(snapshot().days == 720, "Account inactivity error retry failed");
    form = open();
    select(form, 30);
    current = snapshot();
    a.invalidate();
    named(form, "accountInactivitySave")->click();
    require(snapshot() == current, "Stale account inactivity editor committed");
    a.close();
    a.restoreOwner();
    form = open();
    select(form, 90);
    const QPointer<QAbstractButton> staleSave(named(form, "accountInactivitySave"));
    const auto first = snapshot();
    a.useOther(true);
    const auto second = snapshot();
    if (staleSave) {
        staleSave->click();
    }
    require(snapshot() == second && second.days == 365 && second.account_scope != first.account_scope,
            "Old account editor changed another provider");
    a.close();
    form = open();
    select(form, 30);
    click(form, named(form, "accountInactivitySave"));
    require(snapshot().days == 30, "Second account inactivity provider failed");
    a.close();
    a.useOther(false);
    require(snapshot() == first, "Provider switch lost first account policy");
    a.search();
    auto* search = active(a, "settingsSearchModal");
    auto* input = search->findChild<QLineEdit*>("settingsSearchInput");
    auto* list = search->findChild<QListWidget*>("settingsSearchResults");
    require(input && list, "Inactivity settings search missing");
    input->setText("inactive account");
    QListWidgetItem* match = nullptr;
    for (int i = 0; i < list->count(); ++i) {
        if (list->item(i)->data(Qt::UserRole) == "privacy/self_destruct_button") {
            match = list->item(i);
        }
    }
    require(match, "Account inactivity search locator missing");
    list->setCurrentItem(match);
    key(input, Qt::Key_Return);
    require(wait([&] { return a.active() && a.active()->objectName() == "privacySettingsModal"; }),
            "Inactivity search did not open parent");
    require(named(a.active(), "privacyAccountInactivity")->property("settingsSearchHighlighted").toBool() &&
                snapshot() == first,
            "Inactivity search changed setting rather than locate");
    click(a.active(), named(a.active(), "nativeSettingsBack"));
    require(wait([&] { return a.active() == search; }) && input->text() == "inactive account",
            "Inactivity search Back lost query");
    a.close();
    a.setAvailable(false);
    form = open();
    require(!named(form, "accountInactivitySave")->isEnabled() && selected(form) == 0,
            "Unsupported account inactivity invented default or enabled Save");
    capture(form, a.output, "account-inactivity-unavailable-runtime");
    named(form, "accountInactivitySave")->click();
    a.close();
    a.setAvailable(true);
    require(snapshot() == first, "Unsupported account inactivity mutated provider");
    require(a.actor() == actor && a.composer() == composer && a.messageCount() == count,
            "Account inactivity changed actor/messages/composer");
    std::cout << "[ok] actual Account inactivity source periods-months/parent/search/native "
                 "mouse-Space/Save-Cancel/reopen/covered-stale/actor-scope-revision-invalid atomicity/conflict-error "
                 "retry/provider isolation/unavailable/no message-account deletion; fixture only, real Python "
                 "retention persistence and enforcement pending\n";
}
} // namespace telegram_like::client::app_desktop
