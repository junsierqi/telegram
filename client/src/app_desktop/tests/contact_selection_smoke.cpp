#include "app_desktop/tests/contact_selection_smoke.h"
#include "app_desktop/tests/contact_stories_smoke.h"
#include "app_desktop/contacts/contact_sections.h"
#include "app_desktop/tests/contact_updates_smoke.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>

#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
void settle(int duration = 40) {
    QElapsedTimer timer;
    timer.start();
    do {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
    } while (timer.elapsed() < duration);
}
bool wait(const std::function<bool()>& predicate) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < 8000) {
        settle(10);
    }
    return predicate();
}
QDialog* find_dialog(const QString& name) {
    for (auto* widget : QApplication::allWidgets()) {
        if (widget->objectName() == name && widget->isVisible()) {
            return qobject_cast<QDialog*>(widget);
        }
    }
    return nullptr;
}
void click(QWidget* widget, QPoint point, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    require(widget, "Mouse target missing");
    const QPointF global = widget->mapToGlobal(point);
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), global, Qt::LeftButton, Qt::LeftButton, modifiers);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), global, Qt::LeftButton, Qt::NoButton, modifiers);
    QApplication::sendEvent(widget, &press);
    QApplication::sendEvent(widget, &release);
    settle();
}
QPushButton* button(QDialog* page, const QString& name) {
    auto* result = page ? page->findChild<QPushButton*>(name) : nullptr;
    require(result && result->isVisible(), "Contact action missing");
    return result;
}
void answer_confirmation(bool accept) {
    QPushButton* answer = nullptr;
    for (auto* widget : QApplication::allWidgets()) {
        auto* candidate = qobject_cast<QPushButton*>(widget);
        if (candidate && candidate->isVisible() && candidate->text() == (accept ? "Delete" : "Cancel") &&
            candidate->objectName() != "contactsDeleteAction" && candidate->objectName() != "contactsCancelAction") {
            answer = candidate;
            break;
        }
    }
    if (answer) {
        click(answer, answer->rect().center());
    }
}
} // namespace

void verify_contact_selection(const ContactSelectionSmokeActions& actions) {
    QFile input(QDir(actions.evidence).filePath("contact-selection-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned contact input missing");
    const auto config = QJsonDocument::fromJson(input.readAll()).object();
    const auto first = config["bob"].toString();
    const auto second = config["carol"].toString();
    const auto kept = config["dana"].toString();
    const auto mode = config["case"].toString();
    const auto before = actions.selected_conversation();
    auto* drawer = actions.open_drawer();
    settle(240);
    auto* contacts = drawer ? drawer->findChild<QPushButton*>("drawerContactsButton") : nullptr;
    require(contacts && contacts->isVisible(), "Real Contacts drawer entry missing");
    click(contacts, contacts->rect().center());
    require(wait([] { return find_dialog("contactsModal") != nullptr; }), "Contacts entry did not open page");
    QPointer<QDialog> page = find_dialog("contactsModal");
    auto* list = page->findChild<QListWidget*>("contactsModalList");
    auto* search = page->findChild<QLineEdit*>("contactsSearchInput");
    auto* title = page->findChild<QLabel*>("contactsTitle");
    require(list && search && title, "Contacts controls missing");
    const auto row = [&](const QString& id) -> QListWidgetItem* {
        for (int index = 0; index < list->count(); ++index) {
            if (list->item(index)->data(Qt::UserRole).toString() == id) {
                return list->item(index);
            }
        }
        return nullptr;
    };
    require(wait([&] { return row(first) && row(second) && row(kept); }), "Service contacts did not populate");
    if (mode == "stories") {
        verify_contact_stories(actions, page, config);
        return;
    }
    if (mode == "remote-updates") {
        verify_contact_updates(actions, page, config);
        return;
    }
    auto* sort = page->findChild<QToolButton*>("contactsSortButton");
    require(sort && list->property("sortOnline").toBool(), "Actual Contacts did not start with online sorting");
    const auto sections = [&] {
        QStringList result;
        for (int index = 0; index < list->count(); ++index) {
            const auto* item = list->item(index);
            if (item->data(contact_section_role).toBool()) {
                require(item->data(Qt::UserRole).toString().isEmpty() && item->flags() == Qt::NoItemFlags,
                        "Alphabet header became a selectable user identity");
                require(list->visualItemRect(item).height() == contact_section_height,
                        "Alphabet header height differs from source74429px");
                result.push_back(item->text());
            }
        }
        return result;
    };
    sort->click();
    settle();
    require(sections() == QStringList{"B", "C", "K"}, "Actual Contacts alphabetical sections missing or stale");
    require(page->grab().save(QDir(actions.evidence).filePath("contacts-alphabet-sections.png")),
            "Actual Contacts alphabet frame failed");
    auto* section = list->item(0);
    require(section->data(contact_section_role).toBool(), "Alphabet header is not before its contact");
    click(list->viewport(), list->visualItemRect(section).center());
    require(title->text() == "Contacts" && actions.selected_conversation() == before,
            "Clicking a section selected or opened a user");
    search->setText("Carol");
    settle();
    require(sections() == QStringList{"C"} && !row(second)->isHidden() && row(first)->isHidden(),
            "Search left orphan sections or hid the matching contact");
    search->clear();
    settle();
    click(list->viewport(), list->visualItemRect(row(first)).center(), Qt::ControlModifier);
    require(title->text() == "1 contact selected", "Alphabet sections blocked real user selection");
    search->setText("Carol");
    sort->click();
    settle();
    require(sections().empty() && row(first)->isSelected() && title->text() == "1 contact selected",
            "Online sorting retained headers or discarded hidden user selection");
    sort->click();
    settle();
    require(sections() == QStringList{"C"} && row(first)->isSelected(),
            "Alphabet rebuild discarded the selected hidden contact");
    search->clear();
    button(page, "contactsCancelAction")->click();
    sort->click();
    settle();
    require(sections().empty() && title->text() == "Contacts", "Returning online left section/selection state");

    list->scrollToItem(row(first));
    settle();
    const auto position = list->visualItemRect(row(first)).center();
    QContextMenuEvent context(QContextMenuEvent::Mouse, position, list->viewport()->mapToGlobal(position));
    QApplication::sendEvent(list->viewport(), &context);
    settle();
    auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    require(menu && menu->objectName() == "contactsSelectionMenu" && menu->actions().size() == 1 &&
                menu->actions().front()->text() == "Select",
            "Contacts context menu differs from reference Select");
    auto* select = menu->actions().front();
    const auto menu_point = menu->actionGeometry(select).center();
    click(menu, menu_point);
    require(title->text() == "1 contact selected" && row(first)->isSelected(), "Context Select failed");
    button(page, "contactsCancelAction")->click();
    require(title->text() == "Contacts" && !row(first)->isSelected(), "Selection Cancel changed contact data");
    list->scrollToItem(row(first));
    click(list->viewport(), list->visualItemRect(row(first)).center(), Qt::ControlModifier);
    require(title->text() == "1 contact selected", "Ctrl-click did not select");
    list->scrollToItem(row(second));
    click(list->viewport(), list->visualItemRect(row(second)).center());
    require(title->text() == "2 contacts selected" && row(first)->isSelected() && row(second)->isSelected(),
            "Multi-selection changed selected contacts");
    require(actions.selected_conversation() == before, "Selection also navigated to contact chat");
    auto* cancel_action = button(page, "contactsCancelAction");
    auto* delete_action = button(page, "contactsDeleteAction");
    require(delete_action->x() >= cancel_action->geometry().right() &&
                cancel_action->styleSheet().contains("border:none"),
            "Selection footer order/style differs from native box buttons");
    require(page->grab().save(QDir(actions.evidence).filePath("contacts-selection-visible.png")),
            "Selected row frame failed");
    search->setText(row(kept)->data(Qt::UserRole + 1).toString());
    require(row(first)->isHidden() && row(second)->isHidden() && title->text() == "2 contacts selected",
            "Search discarded hidden selected contacts");
    require(page->grab().save(QDir(actions.evidence).filePath("contacts-selection.png")), "Selection frame failed");
    QTimer::singleShot(60, page, [] { answer_confirmation(false); });
    button(page, "contactsDeleteAction")->click();
    require(title->text() == "2 contacts selected" && button(page, "contactsDeleteAction")->isEnabled(),
            "Confirmation Cancel lost selection or stayed busy");
    const auto submit = [&] {
        QTimer::singleShot(60, page, [] { answer_confirmation(true); });
        button(page, "contactsDeleteAction")->click();
    };
    submit();
    require(!button(page, "contactsDeleteAction")->isEnabled() && !search->isEnabled(), "Pending delete was not busy");
    button(page, "contactsDeleteAction")->click();
    if (mode == "close-pending") {
        page->reject();
        settle(900);
        require(!page || !page->isVisible(), "Closed Contacts page reopened on ACK");
    } else if (mode == "stale-context") {
        actions.invalidate_context();
        settle(900);
        require(page && title->text() == "2 contacts selected" && row(first) && row(second),
                "Stale account callback changed Contacts page");
        page->reject();
    } else {
        if (mode == "save-failure") {
            auto* status = page->findChild<QLabel*>("pageSubtitle");
            require(
                wait([&] { return status && status->isVisible() && status->text().startsWith("Could not delete"); }),
                "Storage failure did not show retry message");
            require(title->text() == "2 contacts selected" && row(first)->isSelected() && row(second)->isSelected(),
                    "Failed delete lost selection");
            require(page->grab().save(QDir(actions.evidence).filePath("contacts-retry.png")), "Retry frame failed");
            submit();
        }
        require(wait([&] { return title->text() == "Contacts" && !row(first) && !row(second) && row(kept); }),
                "Batch ACK did not render authoritative contacts");
        require(!row(kept)->isHidden(), "Authoritative reload discarded active search");
        require(page->grab().save(QDir(actions.evidence).filePath("contacts-after-delete.png")), "Result frame failed");
        button(page, "contactsCloseAction")->click();
    }
    settle();
    require(actions.selected_conversation() == before, "Batch delete changed active chat");
    std::cout << "[ok] native Contacts Select/Ctrl/hidden/cancel/batch/busy/" << mode.toStdString() << '\n';
}
} // namespace telegram_like::client::app_desktop
