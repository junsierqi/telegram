#include "app_desktop/tests/user_names_ui_smoke.h"

#include "app_desktop/bubble_list_view.h"
#include "app_desktop/desktop_widgets.h"

#include <QDialog>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QPointer>
#include <QPushButton>

#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QScopeGuard>
#include <QThread>
#include <QWidget>

#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
void wait(const std::function<bool()>& ready, const char* message) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 10000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(3);
    }
    require(ready(), message);
}
} // namespace

void verify_user_names_ui(const UserNamesUiSmokeActions& a) {
    require(a.main_window && a.archive_window && a.prepare && a.restore && a.request_rename && a.add_alias &&
                a.remove_alias && a.rendered && a.verify_direct,
            "The real user-name adapter is incomplete");
    const auto restore = qScopeGuard(a.restore);
    a.prepare();
    const auto capture = [&](const QString& suffix) {
        require(
            a.main_window->grab().save(QDir(a.evidence).filePath("real-user-names-primary-" + suffix + ".png")) &&
                a.archive_window->grab().save(QDir(a.evidence).filePath("real-user-names-archive-" + suffix + ".png")),
            "Could not capture the actual rendered author names");
    };
    const auto capture_failure = [&](const QString& suffix) {
        capture(suffix);
        for (auto* owner : {a.main_window, a.archive_window}) {
            for (auto* list : owner->findChildren<QListView*>()) {
                if (!dynamic_cast<BubbleListView*>(list) || list->window() != owner) {
                    continue;
                }
                qWarning() << "[names-ui-view]" << owner->objectName() << list->model()->rowCount()
                           << list->currentIndex() << list->viewport()->rect();
                for (int row = 0; row < list->model()->rowCount(); ++row) {
                    const auto index = list->model()->index(row, 0);
                    const auto message = index.data(BubbleMessageModel::MessageIdRole).toString();
                    if (message != "archive_ui_000" && message != "outside_000") {
                        continue;
                    }
                    qWarning() << "[names-ui]" << owner->objectName() << index.data(BubbleMessageModel::SenderRole)
                               << list->visualRect(index) << list->viewport()->rect();
                }
            }
        }
    };
    try {
        wait([&] { return a.rendered("Bob"); }, "Expected public author is missing or outside an actual view");
    } catch (...) {
        capture_failure("failed-initial");
        throw;
    }
    capture("initial");
    a.verify_direct("Bob", "initial");
    QElapsedTimer settle_timer;
    settle_timer.start();
    while (settle_timer.elapsed() < 2000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(3);
    }
    require(a.rendered("Bob"), "The initial message navigation did not retain its reading position before rename");
    a.request_rename();
    try {
        wait([&] { return a.rendered("Renamed Bob"); }, "A real profile rename did not update both existing views");
    } catch (...) {
        capture_failure("failed-rename");
        throw;
    }
    capture("renamed");
    a.verify_direct("Renamed Bob", "renamed");
    a.add_alias();
    wait([&] { return a.rendered("Work Bob"); }, "An archive contact mutation did not update the shared-session owner");
    capture("alias");
    a.verify_direct("Work Bob", "alias");
    a.remove_alias();
    wait([&] { return a.rendered("Renamed Bob"); }, "Contact removal left a retired alias or erased the public name");
    capture("restored");
    a.verify_direct("Renamed Bob", "restored");
}
void verify_profile_names_ui(const ProfileNamesUiSmokeActions& a) {
    require(a.main_window && a.open && a.retire_context, "Incomplete actual profile-name adapter");
    QFile config(QDir(a.evidence).filePath("profile-name-case.json"));
    require(config.open(QIODevice::ReadOnly), "Missing owned profile-name case");
    const auto input = QJsonDocument::fromJson(config.readAll()).object();
    const auto scenario = input.value("case").toString();
    bool load_failure_checked = false;
    const auto open = [&] {
        QFile ready(QDir(a.evidence).filePath("profile-name-dialog-ready"));
        require(ready.open(QIODevice::WriteOnly), "Could not signal the actual name dialog");
        ready.write("ready");
        ready.close();
        auto* dialog = a.open();
        if ((scenario == "load-failure" || scenario == "wrong-owner") && !load_failure_checked) {
            const auto expected_error = scenario == "wrong-owner" ? QString("Could not load your name")
                : QString("Owned profile load failure");
            wait([&] { return dialog->accessibleDescription().contains(expected_error); },
                 "Actual profile load error was not surfaced");
            require(!dialog->property("profileNameLoaded").toBool(), "Failed name load enabled editing");
            for (auto* action : dialog->findChildren<QPushButton*>()) {
                if (action->text() == "Save") {
                    require(!action->isEnabled(), "Failed profile load enabled Save");
                }
            }
            require(dialog->grab().save(QDir(a.evidence).filePath("profile-name-load-failure.png")),
                    "Could not capture actual load failure");
            static_cast<QDialog*>(dialog)->reject();
            dialog = a.open();
            load_failure_checked = true;
        }
        require(dialog && dialog->size() == QSize(320, 245), "Profile name source box changed");
        wait([&] { return dialog->property("profileNameLoaded").toBool(); }, "Actual self name did not load");
        require(dialog->property("profileNamePartsSupported").toBool() == (scenario != "legacy"),
                "Actual service name capability mismatch");
        return dialog;
    };
    const auto editor = [](QWidget* dialog, const char* name) {
        auto* result = dialog->findChild<NativeTaggedTextEdit*>(name);
        require(result && result->isEnabled(), "Actual name editor is disabled/missing");
        return result;
    };
    const auto button = [](QWidget* dialog, const QString& text) {
        for (auto* value : dialog->findChildren<QPushButton*>()) {
            if (value->text() == text) {
                return value;
            }
        }
        throw std::runtime_error("Name action missing");
    };
    const auto capture = [&](QWidget* dialog, const QString& name) {
        QElapsedTimer settled;
        settled.start();
        while (settled.elapsed() < 220) {
            qApp->processEvents(QEventLoop::AllEvents, 20);
            QThread::msleep(3);
        }
        require(dialog->grab().save(QDir(a.evidence).filePath(name + ".png")), "Profile name capture failed");
    };
    auto* dialog = open();
    if (input.contains("initial_first_name")) {
        require(
            editor(dialog, "profileEditFirstName")->toPlainText() == input.value("initial_first_name").toString()
                && editor(dialog, "profileEditLastName")->toPlainText() == input.value("initial_last_name").toString(),
            "Initial desktop name fields differ from the persisted profile");
    }
    if (scenario == "legacy") {
        require(editor(dialog, "profileEditFirstName")->toPlainText() == "Alice",
                "Legacy profile did not retain existing editor behavior");
        editor(dialog, "profileEditFirstName")->setPlainText("Legacy");
        editor(dialog, "profileEditLastName")->setPlainText("Provider");
        capture(dialog, "profile-name-legacy-draft");
        QPointer<QWidget> pending(dialog);
        button(dialog, "Save")->click();
        wait([&] { return !pending || !pending->isVisible(); }, "Legacy profile Save failed");
        dialog = open();
        require(editor(dialog, "profileEditFirstName")->toPlainText() == "Legacy"
                && editor(dialog, "profileEditLastName")->toPlainText() == "Provider",
                "Legacy profile no longer uses its existing display-name route");
        capture(dialog, "profile-name-legacy-reopened");
        button(dialog, "Cancel")->click();
        return;
    }
    auto* first = editor(dialog, "profileEditFirstName");
    auto* last = editor(dialog, "profileEditLastName");
    first->setPlainText("Mary Jane");
    last->setPlainText("Watson Parker");
    capture(dialog, "profile-name-multiword-draft");
    const auto save = [&] {
        auto* action = button(dialog, "Save");
        QPointer<QWidget> pending(dialog);
        action->click();
        require(!action->isEnabled(), "Name duplicate Save not fenced");
        wait([&] { return !pending || !pending->isVisible()
            || (action->isEnabled() && !dialog->accessibleDescription().isEmpty()); },
            "Actual profile-name Save did not settle");
        if (pending && pending->isVisible()) {
            require(scenario == "save-failure"
                && editor(dialog, "profileEditFirstName")->toPlainText() == "Mary Jane"
                && editor(dialog, "profileEditLastName")->toPlainText() == "Watson Parker",
                "Failed actual Save discarded the draft or unexpected service error");
            capture(dialog, "profile-name-save-failure");
            action->click();
            wait([&] { return !pending || !pending->isVisible(); }, "Failed actual Save cannot retry");
        }
    };
    save();
    dialog = open();
    first = editor(dialog, "profileEditFirstName");
    last = editor(dialog, "profileEditLastName");
    require(first->toPlainText() == "Mary Jane" && last->toPlainText() == "Watson Parker",
            "Actual reopened name guessed the first-space split");
    capture(dialog, "profile-name-multiword-reopened");
    first->setPlainText(QString(64, QChar(0x4e2d)));
    last->setPlainText(QString(64, QChar(0x6587)));
    save();
    dialog = open();
    first = editor(dialog, "profileEditFirstName");
    last = editor(dialog, "profileEditLastName");
    require(first->toPlainText() == QString(64, QChar(0x4e2d))
            && last->toPlainText() == QString(64, QChar(0x6587)), "Actual64+64 names lost/truncated");
    capture(dialog, "profile-name-64-each-reopened");
    const auto emoji_first = QString::fromUcs4(U"\U0001f600").repeated(64);
    const auto emoji_last = QString::fromUcs4(U"\U0001f680").repeated(64);
    first->setPlainText({});
    first->insertPlainText(emoji_first + QString::fromUcs4(U"\U0001f600"));
    require(first->toPlainText() == emoji_first, "Supplementary name paste did not enforce64 characters");
    first->undo();
    require(first->toPlainText().isEmpty(), "Name paste limit broke grouped undo");
    first->redo();
    require(first->toPlainText() == emoji_first, "Name paste limit broke redo");
    last->setPlainText(emoji_last);
    require(first->toPlainText() == emoji_first && last->toPlainText() == emoji_last,
            "Actual name fields truncated supplementary Unicode characters");
    save();
    dialog = open();
    first = editor(dialog, "profileEditFirstName");
    last = editor(dialog, "profileEditLastName");
    require(first->toPlainText() == emoji_first && last->toPlainText() == emoji_last,
            "Actual reopened supplementary Unicode name was truncated");
    capture(dialog, "profile-name-64-emoji-reopened");
    first->setPlainText("Only First");
    last->setPlainText({});
    last->setFocus();
    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(last, &enter);
    require(dialog->isVisible(), "Pinned empty-last Enter must not submit");
    save();
    dialog = open();
    first = editor(dialog, "profileEditFirstName");
    last = editor(dialog, "profileEditLastName");
    require(first->toPlainText() == "Only First" && last->toPlainText().isEmpty(), "First-only Save failed");
    first->setPlainText({});
    last->setPlainText("Last Only");
    save();
    dialog = open();
    require(editor(dialog, "profileEditFirstName")->toPlainText() == "Last Only"
            && editor(dialog, "profileEditLastName")->toPlainText().isEmpty(), "Last-only Save not promoted");
    capture(dialog, "profile-name-last-only-promoted");
    button(dialog, "Cancel")->click();
    // A held profile load is supplied by the real TCP driver for these final dialogs.
    dialog = a.open();
    QPointer<QWidget> closed(dialog);
    button(dialog, "Cancel")->click();
    dialog = a.open();
    a.retire_context();
    QElapsedTimer delay;
    delay.start();
    while (delay.elapsed() < 600) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(3);
    }
    require(!closed || !closed->isVisible(), "Closed async name form reopened");
    require(!button(dialog, "Save")->isEnabled() && !dialog->property("profileNameLoaded").toBool(),
            "Retired account accepted an async name response");
    capture(dialog, "profile-name-stale-load");
    button(dialog, "Cancel")->click();
}
} // namespace telegram_like::client::app_desktop
