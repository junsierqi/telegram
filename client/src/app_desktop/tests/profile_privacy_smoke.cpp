#include "app_desktop/tests/profile_privacy_smoke.h"
#include <QAbstractButton>
#include <QApplication>
#include <QCoreApplication>
#include <QDialog>
#include <QDir>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMap>
#include <QMouseEvent>
#include <QPointer>
#include <QRadioButton>
#include <QScopeGuard>
#include <QScrollArea>
#include <QTimer>
#include <array>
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
QAbstractButton* row(QWidget* page, const QString& id) {
    require(page, "Profile privacy parent missing");
    for (auto* value : page->findChildren<QAbstractButton*>()) {
        if (value->property("privacyRuleId").toString() == id) {
            return value;
        }
    }
    throw std::runtime_error("Profile privacy source parent row missing");
}
bool label(QWidget* page, const QString& text) {
    for (auto* value : page->findChildren<QLabel*>()) {
        if (value->text() == text) {
            return true;
        }
    }
    return false;
}
QDialog* active(const ProfilePrivacySmokeActions& a, const char* name) {
    auto* page = a.active();
    require(page && page->objectName() == name, "Profile privacy actual dialog route wrong");
    return page;
}
QJsonObject stored(const ProfilePrivacySmokeActions& a, const QString& id) {
    return QJsonDocument::fromJson(a.preference(id).toByteArray()).object();
}
void capture(QWidget* page, const QString& output, const QString& name) {
    QEventLoop animation;
    QTimer::singleShot(250, &animation, &QEventLoop::quit);
    animation.exec();
    require(page->grab().save(QDir(output).filePath(name + ".png")), "Profile privacy screenshot failed");
}
// Independent expected strings from the pinned lang.strings, not implementation metadata.
struct Expected {
    QString id, title, question, always, never, pickerAlways, pickerNever, explanation;
};
const std::array<Expected, 2> cases = {
    {{"bio", "Bio", "Who can see my bio", "Always share with", "Never share with", "Always Share With",
      "Never Share With",
      "These users will or will not be able to see your profile bio regardless of the settings above."},
     {"saved_music", "Saved Music", "Who can see my saved music in profile", "Always allow", "Never allow",
      "Always allow", "Never allow",
      "These users will or will not be able to see your saved music regardless of the settings above."}}};
void select(QDialog* page, const QString& value, bool keyboard = false) {
    for (auto* radio : page->findChildren<QRadioButton*>("privacyRuleOption")) {
        if (radio->property("privacyOption") == value) {
            if (keyboard) {
                reveal(page, radio);
                key(radio, Qt::Key_Space);
            } else {
                click(page, radio);
            }
            require(radio->isChecked(), "Actual profile privacy radio did not select");
            return;
        }
    }
    throw std::runtime_error("Profile privacy source option missing");
}
bool shown(QDialog* page, const char* name) {
    auto* value = page->findChild<QWidget*>(name);
    require(value, "Profile privacy exception wrapper missing");
    return value->isVisibleTo(page);
}
} // namespace
void run_profile_privacy_smoke(const ProfilePrivacySmokeActions& a) {
    require(!a.output.isEmpty() && !a.person.isEmpty(), "Profile privacy fixture context missing");
    std::array<QMap<QString, QVariant>, 2> previous;
    std::array<bool, 2> captured{};
    const auto cleanup = qScopeGuard([&] {
        a.restoreOwner();
        a.close();
        a.setAvailable(true);
        for (int i = 0; i < 2; ++i) {
            if (captured[i]) {
                a.setScope(i != 0);
                for (auto it = previous[i].begin(); it != previous[i].end(); ++it) {
                    a.restorePreference(it.key(), it.value());
                }
            }
        }
        a.close();
        a.setScope(false);
    });
    for (int i = 0; i < 2; ++i) {
        a.setScope(i != 0);
        for (const auto& id : {QString("bio"), QString("saved_music"), QString("@recent")}) {
            previous[i][id] = a.preference(id);
        }
        captured[i] = true;
        for (auto it = previous[i].begin(); it != previous[i].end(); ++it) {
            a.restorePreference(it.key(), {});
        }
    }
    a.setScope(false);
    const auto actor = a.actor(), composer = a.composer();
    const auto count = a.messageCount();
    const auto open = [&](QDialog* parent, const Expected& expected) {
        click(parent, row(parent, expected.id));
        require(wait([&] {
                    auto* p = a.active();
                    return p && p->objectName() == "privacyRuleModal" && p->property("privacyRuleId") == expected.id &&
                           p->isVisible();
                }),
                "Profile privacy real parent did not open correct kind");
        return active(a, "privacyRuleModal");
    };
    const auto save = [&](QDialog* page) {
        click(page, named(page, "privacyRuleSave"));
        require(wait([&] { return a.active() && a.active()->objectName() == "privacySettingsModal"; }),
                "Profile Save did not return to parent");
    };
    for (const auto& expected : cases) {
        a.close();
        QPointer<QDialog> parent = a.privacy();
        require(parent, "Profile privacy actual parent missing");
        auto* entry = row(parent, expected.id);
        require(entry->text() == expected.title, "Profile privacy parent caption wrong");
        reveal(parent, entry);
        const auto y = [&](QWidget* value) { return value->mapTo(parent, QPoint()).y(); };
        require(y(row(parent, "calls")) < y(titled(parent, "Date of Birth")) &&
                    y(titled(parent, "Date of Birth")) < y(row(parent, "bio")) &&
                    y(row(parent, "bio")) < y(row(parent, "saved_music")) &&
                    y(row(parent, "saved_music")) < y(row(parent, "groups")),
                "Profile privacy source relative row order wrong");
        const QString other = expected.id == "bio" ? "saved_music" : "bio";
        const auto otherBefore = a.preference(other);
        auto* form = open(parent, expected);
        require(label(form, expected.title) && label(form, expected.question) && label(form, expected.explanation),
                "Profile privacy source title/question/explanation missing");
        require(form->findChildren<QRadioButton*>("privacyRuleOption").size() == 3 &&
                    named(form, "privacyRuleAlways")->text() == expected.always &&
                    named(form, "privacyRuleNever")->text() == expected.never,
                "Profile privacy source choices/exception captions wrong");
        require(!form->findChild<QWidget*>("privacyDiscoveryWrap") &&
                    !form->findChild<QWidget*>("privacyReadTimeWrap") && !form->findChild<QWidget*>("privacyP2p"),
                "Profile form inherited another kind's controls");
        require(shown(form, "privacyRuleAlwaysWrap") && shown(form, "privacyRuleNeverWrap"),
                "Contacts draft exception visibility wrong");
        select(form, "everyone");
        require(!shown(form, "privacyRuleAlwaysWrap") && shown(form, "privacyRuleNeverWrap"),
                "Everyone profile exceptions wrong");
        select(form, "nobody");
        require(shown(form, "privacyRuleAlwaysWrap") && !shown(form, "privacyRuleNeverWrap"),
                "Nobody profile exceptions wrong");
        select(form, "contacts", true);
        require(shown(form, "privacyRuleAlwaysWrap") && shown(form, "privacyRuleNeverWrap"),
                "Keyboard Contacts profile exceptions wrong");
        select(form, "nobody");
        const auto before = a.preference(expected.id);
        const auto pick = [&](bool always, bool cancel) {
            const QPointer<QDialog> owner(form);
            const QPointer<QAbstractButton> ownerSave(named(form, "privacyRuleSave"));
            click(form, named(form, always ? "privacyRuleAlways" : "privacyRuleNever"));
            auto* picker = active(a, "privacyExceptionsModal");
            require(label(picker, always ? expected.pickerAlways : expected.pickerNever),
                    "Profile privacy picker uses another kind's title");
            // A retained signal from a covered form must not commit the parent.
            const auto coveredBefore = a.preference(expected.id);
            ownerSave->click();
            require(a.active() == picker && a.preference(expected.id) == coveredBefore,
                    "Covered profile privacy Save committed or closed exception picker");
            auto* list = picker->findChild<QListWidget*>("birthdayExceptionPeers");
            auto* input = picker->findChild<QLineEdit*>("birthdayExceptionSearch");
            require(list && input, "Actual profile exception directory/search missing");
            input->setText(a.person);
            QListWidgetItem* person = nullptr;
            for (int i = 0; i < list->count(); ++i) {
                if (list->item(i)->data(Qt::UserRole).toString() == a.person) {
                    person = list->item(i);
                }
            }
            require(person && !person->isHidden(), "Loaded profile privacy person not searchable");
            list->scrollToItem(person);
            if (!person->isSelected()) {
                mouse(list->viewport(), list->visualItemRect(person).center());
            }
            require(person->isSelected(), "Actual profile exception mouse did not select person");
            click(picker, titled(picker, cancel ? "Cancel" : "Save"));
            require(wait([&] { return owner && a.active() == owner; }),
                    "Profile exception did not return to owning form");
            require(a.preference(expected.id) == coveredBefore, "Picker Save incorrectly committed parent privacy");
        };
        pick(true, true);
        require(named(form, "privacyRuleAlways")->property("value").toString() == "Add users",
                "Picker Cancel changed parent draft");
        pick(true, false);
        require(named(form, "privacyRuleAlways")->property("value").toString() != "Add users",
                "Picker Save lost parent exception draft");
        capture(form, a.output, expected.id + "-privacy-draft-runtime");
        const QPointer<QAbstractButton> closedSave(named(form, "privacyRuleSave"));
        click(form, named(form, "privacyRuleCancel"));
        if (closedSave) {
            closedSave->click();
        }
        require(a.preference(expected.id) == before, "Closed profile privacy Save committed cancelled draft");
        require(wait([&] { return a.active() == parent; }), "Profile Cancel did not return to parent");
        form = open(parent, expected);
        select(form, "nobody");
        pick(true, false);
        save(form);
        require(stored(a, expected.id).value("option") == "nobody" &&
                    stored(a, expected.id).value("always").toArray().contains(a.person),
                "Profile option/exception Save failed");
        form = open(parent, expected);
        require(shown(form, "privacyRuleAlwaysWrap") && !shown(form, "privacyRuleNeverWrap"),
                "Profile reopen lost option");
        select(form, "everyone");
        pick(false, false);
        save(form);
        require(stored(a, expected.id).value("option") == "everyone" &&
                    stored(a, expected.id).value("always").toArray().isEmpty() &&
                    stored(a, expected.id).value("never").toArray().contains(a.person),
                "Profile exception lists were not exclusive/retained");
        require(a.preference(other) == otherBefore, "Profile privacy Save overwrote another kind");
        form = open(parent, expected);
        capture(form, a.output, expected.id + "-privacy-saved-runtime");
        const auto saved = a.preference(expected.id);
        select(form, "contacts");
        const QPointer<QAbstractButton> escapedSave(named(form, "privacyRuleSave"));
        key(form, Qt::Key_Escape);
        if (escapedSave) {
            escapedSave->click();
        }
        require(a.preference(expected.id) == saved, "Escape-closed profile form accepted retained Save");
        require(wait([&] { return a.active() == parent; }), "Profile Escape lost parent");
    }
    a.close();
    const auto scopeA = a.preference("bio");
    a.setScope(true);
    auto* parent = a.privacy();
    auto* form = open(parent, cases[0]);
    select(form, "contacts");
    save(form);
    const auto scopeB = a.preference("bio");
    require(scopeB != scopeA, "Distinct profile scope fixture did not retain independent rule");
    a.close();
    a.setScope(false);
    require(a.preference("bio") == scopeA, "Profile privacy scope switch lost first owner");
    parent = a.privacy();
    form = open(parent, cases[0]);
    select(form, "contacts");
    const auto staleBefore = a.preference("bio");
    a.invalidate();
    named(form, "privacyRuleSave")->click();
    require(a.preference("bio") == staleBefore, "Stale profile editor committed");
    a.close();
    a.restoreOwner();
    parent = a.privacy();
    form = open(parent, cases[0]);
    select(form, "nobody");
    click(form, named(form, "privacyRuleAlways"));
    const QPointer<QDialog> stalePicker(active(a, "privacyExceptionsModal"));
    const QPointer<QAbstractButton> staleSave(titled(stalePicker, "Save"));
    a.setScope(true);
    const auto beforeStalePicker = a.preference("bio");
    if (staleSave) {
        staleSave->click();
    }
    require(a.preference("bio") == beforeStalePicker, "Old profile picker changed new scope");
    a.close();
    a.setScope(false);
    require(a.preference("bio") == scopeA, "Old profile picker changed original persisted scope");
    for (const auto& expected : cases) {
        a.close();
        const auto before = a.preference(expected.id);
        a.search();
        auto* search = active(a, "settingsSearchModal");
        auto* input = search->findChild<QLineEdit*>("settingsSearchInput");
        auto* list = search->findChild<QListWidget*>("settingsSearchResults");
        require(input && list, "Actual profile settings search missing");
        input->setText(expected.id == "bio" ? "privacy bio" : "privacy saved music");
        QListWidgetItem* found = nullptr;
        for (int i = 0; i < list->count(); ++i) {
            if (list->item(i)->data(Qt::UserRole).toString() == "privacy/" + expected.id) {
                found = list->item(i);
            }
        }
        require(found && list->item(0) == found, "Profile settings search did not rank the matching source entry first");
        list->setCurrentItem(found);
        key(input, Qt::Key_Return);
        require(wait([&] { return a.active() && a.active()->objectName() == "privacySettingsModal"; }),
                "Profile search failed to open parent");
        parent = active(a, "privacySettingsModal");
        require(row(parent, expected.id)->property("settingsSearchHighlighted").toBool() &&
                    a.preference(expected.id) == before,
                "Profile search toggled privacy instead of locating row");
        click(parent, named(parent, "nativeSettingsBack"));
        require(wait([&] { return a.active() == search; }), "Profile search Back lost query page");
        require(input->text() == (expected.id == "bio" ? "privacy bio" : "privacy saved music"),
                "Profile search Back lost query");
    }
    a.close();
    a.setAvailable(false);
    for (const auto& expected : cases) {
        a.close();
        parent = a.privacy();
        require(row(parent, expected.id)->property("value").toString() == "Unavailable",
                "Unavailable profile rule advertised a current value");
        const auto before = a.preference(expected.id);
        form = open(parent, expected);
        auto* saveButton = named(form, "privacyRuleSave");
        require(!saveButton->isEnabled(), "Unsupported profile privacy enabled Save");
        saveButton->click();
        require(a.preference(expected.id) == before && form->isVisible(),
                "Unsupported profile privacy changed account settings");
        click(form, named(form, "privacyRuleCancel"));
    }
    a.close();
    a.setAvailable(true);
    a.setScope(false);
    require(a.actor() == actor && a.composer() == composer && a.messageCount() == count,
            "Profile privacy mutated actor/messages/composer");
    std::cout << "[ok] actual Bio-SavedMusic privacy parent/source captions/questions/three radios/keyboard/dependent "
                 "exceptions/kind-specific picker mouse/search/Cancel-parent-versus-picker-Save/exclusive "
                 "lists/reopen/closed-covered Escape/independent kind-scope/stale owner/search "
                 "locate-not-toggle/unavailable/no actor-message-composer mutation; fixture only, real privacy "
                 "enforcement/full page/mobile pending\n";
}

void run_voice_privacy_smoke(const ProfilePrivacySmokeActions& a) {
    const auto saved = a.preference("voices"), recent = a.preference("@recent");
    const auto actor = a.actor(), composer = a.composer();
    const auto count = a.messageCount();
    const auto cleanup = qScopeGuard([&] {
        a.close();
        a.restoreOwner();
        a.setAvailable(true);
        a.setScope(false);
        a.restorePreference("voices", saved);
        a.restorePreference("@recent", recent);
    });
    a.restorePreference("voices", {});
    a.setPremium(true);
    const auto open = [&]() -> QDialog* {
        auto* parent = a.privacy();
        auto* entry = row(parent, "voices");
        require(entry->text() == "Voice messages", "Voice parent source caption wrong");
        click(parent, entry);
        return active(a, "privacyRuleModal");
    };
    auto* form = open();
    require(label(form, "Voice Messages") && label(form, "Who can send me voice messages") &&
                label(form, "These users will or will not be able to send voice and video messages to you regardless "
                            "of the settings above."),
            "Voice privacy source texts missing");
    require(!shown(form, "voicePrivacyPremiumWrap"), "Premium voice form shows subscription offer");
    select(form, "nobody", true);
    click(form, named(form, "privacyRuleAlways"));
    auto* picker = active(a, "privacyExceptionsModal");
    require(label(picker, "Always allow"), "Voice Always picker source case wrong");
    click(picker, titled(picker, "Cancel"));
    require(a.active() == form && !a.preference("voices").isValid(), "Voice picker Cancel persisted parent");
    click(form, named(form, "privacyRuleCancel"));
    require(!a.preference("voices").isValid(), "Voice parent Cancel persisted rule");
    form = open();
    select(form, "nobody");
    capture(form, a.output, "voice-privacy-premium-runtime");
    click(form, named(form, "privacyRuleSave"));
    require(stored(a, "voices").value("option") == "nobody", "Premium voice Save failed");
    form = open();
    require(shown(form, "privacyRuleAlwaysWrap") && !shown(form, "privacyRuleNeverWrap"),
            "Voice rule reopen lost selection");
    select(form, "everyone");
    click(form, named(form, "privacyRuleNever"));
    picker = active(a, "privacyExceptionsModal");
    require(label(picker, "Never Allow"), "Voice Never picker case wrong");
    click(picker, titled(picker, "Cancel"));
    const auto premiumSaved = a.preference("voices");
    a.setPremium(false);
    require(wait([&] { return a.active() && a.active()->objectName() == "privacySettingsModal"; }),
            "Voice editor did not close on Premium loss");
    require(a.preference("voices") == premiumSaved, "Premium loss rewrote voice rule");
    a.close();
    a.setPremium(false);
    form = open();
    require(shown(form, "voicePrivacyPremiumWrap"), "Non-Premium voice subscription offer missing");
    QRadioButton* contacts = nullptr;
    QRadioButton* everyone = nullptr;
    for (auto* radio : form->findChildren<QRadioButton*>("privacyRuleOption")) {
        const auto option = radio->property("privacyOption");
        if (option == "contacts") {
            contacts = radio;
        }
        if (option == "everyone") {
            everyone = radio;
        }
    }
    require(contacts && everyone && everyone->isChecked() && contacts->property("privacyPremiumLocked").toBool(),
            "Non-Premium voice choices not source locked/default Everyone");
    click(form, contacts);
    require(everyone->isChecked() && !contacts->isChecked(), "Locked voice mouse changed selected restriction");
    reveal(form, contacts);
    key(contacts, Qt::Key_Space);
    require(everyone->isChecked() && !contacts->isChecked(), "Locked voice keyboard changed restriction");
    QLabel* toast = nullptr;
    for (auto* candidate : form->findChildren<QLabel*>("nativeRichToast")) {
        if (candidate->isVisible()) {
            toast = candidate;
        }
    }
    require(toast && toast->isVisible() && toast->text().contains("local:premium-voice-privacy"),
            "Locked voice toast lacks actionable Premium link");
    capture(form, a.output, "voice-privacy-locked-runtime");
    QMetaObject::invokeMethod(toast, "linkActivated", Qt::DirectConnection,
                              Q_ARG(QString, QString("local:premium-voice-privacy")));
    require(wait([&] { return a.active() && a.active()->objectName() == "premiumModal"; }),
            "Voice Premium toast did not route actual page");
    a.active()->reject();
    require(wait([&] { return a.active() == form; }), "Voice Premium Back lost owning form");
    click(form, named(form, "voicePrivacySubscribe"));
    require(a.active()->objectName() == "premiumModal", "Voice Subscribe action did not open Premium");
    a.active()->reject();
    require(wait([&] { return a.active() == form; }), "Voice Subscribe Back lost owning form");
    require(a.preference("voices") == premiumSaved, "Non-Premium browsing changed saved voice rule");
    a.setPremium(true);
    require(wait([&] { return !contacts->property("privacyPremiumLocked").toBool(); }),
            "Voice Premium upgrade did not unlock options");
    select(form, "contacts", true);
    click(form, named(form, "privacyRuleSave"));
    require(stored(a, "voices").value("option") == "contacts", "Upgraded voice rule Save failed");
    form = open();
    select(form, "nobody");
    click(form, named(form, "privacyRuleAlways"));
    QPointer<QDialog> covered = form, child = active(a, "privacyExceptionsModal");
    const auto coveredSaved = a.preference("voices");
    a.setPremium(false);
    require(wait([&] { return a.active() && a.active()->objectName() == "privacySettingsModal"; }),
            "Premium loss left covered voice picker/editor actionable");
    require((!child || !child->isVisible()) && (!covered || !covered->isVisible()) &&
                a.preference("voices") == coveredSaved,
            "Covered Premium loss persisted or retained voice controls");
    a.close();
    a.setPremium(true);
    form = open();
    select(form, "nobody");
    const auto beforeStale = a.preference("voices");
    a.invalidate();
    named(form, "privacyRuleSave")->click();
    require(a.preference("voices") == beforeStale, "Stale voice owner committed rule");
    a.close();
    a.restoreOwner();
    a.search();
    auto* search = active(a, "settingsSearchModal");
    auto* input = search->findChild<QLineEdit*>("settingsSearchInput");
    auto* list = search->findChild<QListWidget*>("settingsSearchResults");
    require(input && list, "Voice settings search missing");
    input->setText("privacy voice messages");
    QListWidgetItem* found = nullptr;
    for (int i = 0; i < list->count(); ++i) {
        if (list->item(i)->data(Qt::UserRole) == "privacy/voices") {
            found = list->item(i);
        }
    }
    require(found, "Voice search locator missing");
    list->setCurrentItem(found);
    key(input, Qt::Key_Return);
    require(wait([&] { return a.active() && a.active()->objectName() == "privacySettingsModal"; }),
            "Voice search did not open parent");
    require(row(a.active(), "voices")->property("settingsSearchHighlighted").toBool() &&
                a.preference("voices") == beforeStale,
            "Voice search toggled rule instead of locate");
    a.close();
    a.setAvailable(false);
    form = open();
    require(!named(form, "privacyRuleSave")->isEnabled(), "Unsupported voice provider enabled Save");
    named(form, "privacyRuleSave")->click();
    require(a.preference("voices") == beforeStale, "Unsupported voice provider persisted rule");
    a.close();
    a.setAvailable(true);
    a.restoreOwner();
    require(a.actor() == actor && a.composer() == composer && a.messageCount() == count,
            "Voice privacy changed actor/messages/composer");
    std::cout << "[ok] actual Voice privacy parent/source labels/Premium options/exception Cancel/reopen/locked "
                 "mouse-Space/linked toast-subscribe routes/upgrade/loss-covered-picker/stale/search/unavailable/no "
                 "actor-message-composer mutation; fixture only, real voice-video permission enforcement pending\n";
}
} // namespace telegram_like::client::app_desktop
