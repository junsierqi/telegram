#include "app_desktop/contacts/contact_selection.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QListWidget>
#include <QItemSelectionModel>
#include <QMouseEvent>

#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "[assert] " << message << std::endl;
        throw std::runtime_error(message);
    }
}

void settle() {
    QElapsedTimer timer;
    timer.start();
    do {
        qApp->processEvents();
    } while (timer.elapsed() < 25);
}

void click(QListWidget& list, int row, Qt::KeyboardModifiers modifiers = Qt::NoModifier,
           Qt::MouseButton button = Qt::LeftButton) {
    const auto point = list.visualItemRect(list.item(row)).center();
    const QPointF global = list.viewport()->mapToGlobal(point);
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), global, button, button, modifiers);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), global, button, Qt::NoButton, modifiers);
    QApplication::sendEvent(list.viewport(), &press);
    QApplication::sendEvent(list.viewport(), &release);
    settle();
}

void key(QListWidget& list, int code, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    QKeyEvent press(QEvent::KeyPress, code, modifiers);
    QKeyEvent release(QEvent::KeyRelease, code, modifiers);
    QApplication::sendEvent(&list, &press);
    QApplication::sendEvent(&list, &release);
    settle();
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    try {
        QListWidget list;
        list.resize(380, 360);
        for (const auto* id : {"u_bob", "u_carol", "u_dana"}) {
            auto* item = new QListWidgetItem(QString::fromUtf8(id), &list);
            item->setData(Qt::UserRole, QString::fromUtf8(id));
            item->setSizeHint(QSize(300, 56));
        }
        auto* empty = new QListWidgetItem("Not a contact", &list);
        auto* selection = new telegram_like::client::app_desktop::ContactSelectionController(&list);
        int opened = 0;
        const auto open = [&](QListWidgetItem*) {
            if (!selection->blocks_navigation()) {
                ++opened;
            }
        };
        QObject::connect(&list, &QListWidget::itemClicked, &list, open);
        QObject::connect(&list, &QListWidget::itemActivated, &list, open);
        list.show();
        settle();
        selection->begin(empty);
        require(!selection->selecting(), "Empty placeholder entered contact selection");
        click(list, 0, Qt::ControlModifier);
        require(selection->selecting() && selection->selected_count() == 1 && opened == 0,
                "Ctrl contact click did not select without navigation");
        click(list, 1);
        require(selection->selected_count() == 2 && opened == 0, "Active contact click did not extend selection");
        click(list, 0);
        click(list, 1);
        require(!selection->selecting() && selection->selected_count() == 0 && opened == 0,
                "Last contact deselection opened a private chat");
        const auto from = list.visualItemRect(list.item(0)).center();
        const auto to = list.visualItemRect(list.item(2)).center();
        QMouseEvent drag_press(QEvent::MouseButtonPress, QPointF(from), QPointF(list.viewport()->mapToGlobal(from)),
                               Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
        QMouseEvent drag_move(QEvent::MouseMove, QPointF(to), QPointF(list.viewport()->mapToGlobal(to)), Qt::NoButton,
                              Qt::LeftButton, Qt::ControlModifier);
        QMouseEvent drag_release(QEvent::MouseButtonRelease, QPointF(to), QPointF(list.viewport()->mapToGlobal(to)),
                                 Qt::LeftButton, Qt::NoButton, Qt::ControlModifier);
        QApplication::sendEvent(list.viewport(), &drag_press);
        QApplication::sendEvent(list.viewport(), &drag_move);
        QApplication::sendEvent(list.viewport(), &drag_release);
        settle();
        require(selection->selected_count() >= 2 && opened == 0, "Ctrl drag did not select a contact range");
        selection->clear();
        click(list, 2);
        require(opened == 1 && !selection->selecting(), "Normal contact navigation did not recover");
        click(list, 0, Qt::NoModifier, Qt::RightButton);
        require(opened == 1, "Right click navigated before contact context menu");
        selection->begin(list.item(0));
        require(selection->selected_count() == 1 && list.item(0)->data(Qt::UserRole + 3).toBool(),
                "Context Select did not expose native checkbox role");
        list.setCurrentItem(list.item(1), QItemSelectionModel::NoUpdate);
        key(list, Qt::Key_Space);
        require(selection->selected_count() == 2 && opened == 1, "Contact selection keyboard toggle failed");
        key(list, Qt::Key_Escape);
        require(!selection->selecting() && !list.item(0)->data(Qt::UserRole + 3).toBool(),
                "Cancel left selection marks");
        list.setCurrentItem(list.item(0));
        key(list, Qt::Key_Space, Qt::ControlModifier);
        require(selection->selected_count() == 1, "Ctrl Space did not enter selection");
        selection->set_busy(true);
        click(list, 1);
        key(list, Qt::Key_Escape);
        require(selection->selected_count() == 1 && selection->busy(), "Pending contact operation changed selection");
        selection->set_busy(false);
        selection->clear();
        selection->begin(list.item(0));
        list.item(0)->setHidden(true);
        require(selection->selected_ids() == std::optional<std::vector<std::string>>{{"u_bob"}},
                "Filtered contact selection silently dropped a hidden ID");
        list.item(0)->setData(Qt::UserRole, 17);
        require(!selection->selected_ids(), "Invalid selected contact ID was silently dropped");
        list.item(0)->setData(Qt::UserRole, QString(QChar(0xd800)));
        require(!selection->selected_ids(), "Ill-formed UTF16 contact ID was replaced during UTF8 encoding");
        list.item(0)->setData(Qt::UserRole, "u_bob");
        list.item(0)->setHidden(false);
        delete list.takeItem(0);
        require(!selection->selecting(), "Removing the last selected contact left stale selection mode");
        selection->restore_selection({"u_carol", "u_dana"});
        require(selection->selected_count() == 2 && opened == 1, "Remote restore changed selection/navigation");
        list.item(0)->setHidden(true);
        selection->restore_selection({"u_carol", "missing"});
        require(selection->selected_count() == 1 && list.item(0)->isSelected() && list.item(0)->isHidden(),
                "Remote restore dropped a filtered ID or selected an absent contact");
        selection->restore_selection({"missing"});
        settle();
        require(!selection->selecting() && !selection->blocks_navigation() && opened == 1,
                "Last selected remote removal navigated or blocked the next interaction");
        list.item(0)->setHidden(false);
        click(list, 1);
        require(opened == 2, "Normal navigation did not recover after remote selected removal");
        std::cout << "Contact selection Qt input/navigation/busy/hidden/malformed/removal boundaries passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
