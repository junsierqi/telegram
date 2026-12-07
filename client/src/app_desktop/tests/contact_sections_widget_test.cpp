#include "app_desktop/contacts/contact_sections.h"
#include "app_desktop/contacts/contact_selection.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMouseEvent>

#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
namespace desktop = telegram_like::client::app_desktop;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void settle() {
    QElapsedTimer elapsed;
    elapsed.start();
    do {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
    } while (elapsed.elapsed() < 30);
}

QStringList sections(const QListWidget& list) {
    QStringList result;
    for (int index = 0; index < list.count(); ++index) {
        const auto* item = list.item(index);
        if (item->data(desktop::contact_section_role).toBool()) {
            require(item->flags() == Qt::NoItemFlags && item->data(Qt::UserRole).toString().isEmpty(),
                    "Section is selectable or has a user identifier");
            require(item->sizeHint().height() == 29, "Section does not use source74429px height");
            result.push_back(item->text());
        }
    }
    return result;
}

void click(QListWidget& list, QListWidgetItem* item, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    list.scrollToItem(item);
    const auto point = list.visualItemRect(item).center();
    const QPointF global = list.viewport()->mapToGlobal(point);
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), global, Qt::LeftButton, Qt::LeftButton, modifiers);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), global, Qt::LeftButton, Qt::NoButton, modifiers);
    QApplication::sendEvent(list.viewport(), &press);
    QApplication::sendEvent(list.viewport(), &release);
    settle();
}

void exercise() {
    require(desktop::contact_name_sort_key(QString::fromUtf8("Álvaro")) == "alvaro", "Latin accent key differs");
    require(desktop::contact_name_sort_key(QString::fromUtf8("Łukasz")) == "lukasz", "Stroked letter key differs");
    require(desktop::contact_name_sort_key(QString::fromUtf8("Straße")) == "strase", "Source sharp-s key differs");
    require(desktop::contact_name_sort_key(QString::fromUtf8("Ёж")) == QString::fromUtf8("ёж")
            && desktop::contact_name_sort_key(QString::fromUtf8("ёж")) == QString::fromUtf8("еж"),
            "Source Cyrillic case-specific accent keys differ");
    require(desktop::contact_name_sort_key(QStringLiteral("A\u0301lice\ufe0f")) == "alice",
            "Decomposed accent or variation selector retained");
    require(desktop::contact_name_sort_key(QStringLiteral("\u0674\ufc5eAlice")) == "alice",
            "Source special diacritic rules differ");
    require(desktop::contact_section_label(QString::fromUtf8("Émile")) == "E", "Accented section differs");
    require(desktop::contact_section_label(QString::fromUtf8("张三")) == QString::fromUtf8("张"),
            "Non-Latin letter section differs");
    require(desktop::contact_section_label(QString::fromUtf8("🙂 Alice")) == "#"
            && desktop::contact_section_label("2 users") == "#"
            && desktop::contact_section_label(QStringLiteral("\u0301")) == "#", "Nonletter section differs");

    QListWidget list;
    list.resize(364, 460);
    const auto add = [&](const QString& id, const QString& name) {
        auto* item = new QListWidgetItem(name + "\nonline", &list);
        item->setData(Qt::UserRole, id);
        item->setData(Qt::UserRole + 1, name);
        item->setSizeHint(QSize(0, 52));
        return item;
    };
    auto* bob = add("bob", "Bob");
    auto* carol = add("carol", "Carol");
    add("dana", "Kept Dana");
    desktop::ContactSelectionController selection(&list);
    list.setProperty("sortOnline", false);
    desktop::refresh_contact_sections(&list, {});
    list.show();
    settle();
    require(sections(list) == QStringList{"B", "C", "K"} && list.count() == 6, "Initial sections missing");
    click(list, list.item(0));
    require(!selection.selecting(), "Clicking header entered selection mode");
    click(list, bob, Qt::ControlModifier);
    require(selection.selected_ids() == std::vector<std::string>{"bob"}, "Actual user selection failed");

    desktop::refresh_contact_sections(&list, "Carol");
    settle();
    require(sections(list) == QStringList{"C"} && !carol->isHidden() && bob->isHidden() && bob->isSelected(),
            "Search retained orphan headers or lost a hidden selection");
    list.setProperty("sortOnline", true);
    desktop::refresh_contact_sections(&list, "Carol");
    require(sections(list).empty() && bob->isSelected(), "Online mode left headers or lost selection");
    list.setProperty("sortOnline", false);
    desktop::refresh_contact_sections(&list, "No matching user");
    require(sections(list).empty() && bob->isSelected(), "Empty filter left headers or lost selection");
    desktop::refresh_contact_sections(&list, {});
    bob->setData(Qt::UserRole + 1, "Aaron");
    bob->setText("Aaron\nonline");
    desktop::refresh_contact_sections(&list, {});
    require(sections(list) == QStringList{"A", "C", "K"} && bob->isSelected(),
            "Live alias change left stale sections or lost selected identity");

    QKeyEvent all(QEvent::KeyPress, Qt::Key_A, Qt::ControlModifier);
    QApplication::sendEvent(&list, &all);
    settle();
    const auto ids = selection.selected_ids();
    require(ids && ids->size() == 3 && selection.selected_count() == 3,
            "Select All included non-user headers or omitted contacts");
    delete list.takeItem(list.row(bob));
    desktop::refresh_contact_sections(&list, {});
    require(sections(list) == QStringList{"C", "K"} && selection.selected_count() == 2,
            "Selected removal left stale headers or corrupted remaining selection");
    selection.clear();
    list.clear();
    desktop::refresh_contact_sections(&list, {});
    require(list.count() == 0, "Empty Contacts generated phantom sections");
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    try {
        exercise();
        std::cout << "Contacts source key/sections/filter/live rename/selection/header exclusion passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
