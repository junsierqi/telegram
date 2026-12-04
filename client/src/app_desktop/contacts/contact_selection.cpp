#include "app_desktop/contacts/contact_selection.h"

#include "backend/contact_selection.h"

#include <QApplication>
#include <QAbstractItemModel>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QListWidget>
#include <QMouseEvent>
#include <QSignalBlocker>
#include <QTimer>

#include <algorithm>

namespace telegram_like::client::app_desktop {
ContactSelectionController::ContactSelectionController(QListWidget* list)
    : QObject(list), list_(list), viewport_(list->viewport()) {
    list_->installEventFilter(this);
    list_->viewport()->installEventFilter(this);
    QObject::connect(list_, &QListWidget::itemSelectionChanged, this, [this] { refresh_selection(); });
    QObject::connect(list_->model(), &QAbstractItemModel::rowsRemoved, this, [this] { refresh_selection(); });
    QObject::connect(list_->model(), &QAbstractItemModel::modelReset, this, [this] { refresh_selection(); });

    publish();
}

bool ContactSelectionController::eligible(const QListWidgetItem* item) const {
    if (!list_ || !viewport_ || !item || item->listWidget() != list_) {
        return false;
    }
    const auto id = item->data(Qt::UserRole);
    return id.metaType().id() == QMetaType::QString && !id.toString().isEmpty();
}

int ContactSelectionController::selected_count() const {
    int count = 0;
    if (selecting_ && list_ && viewport_) {
        for (int index = 0; index < list_->count(); ++index) {
            const auto* item = list_->item(index);
            count += item && item->isSelected() ? 1 : 0;
        }
    }
    return count;
}

std::optional<std::vector<std::string>> ContactSelectionController::selected_ids() const {
    if (!selecting_ || !list_ || !viewport_) {
        return std::nullopt;
    }
    std::vector<std::string> ids;
    for (int index = 0; index < list_->count(); ++index) {
        const auto* item = list_->item(index);
        if (!item) {
            return std::nullopt;
        }
        if (!item->isSelected()) {
            continue;
        }
        if (!eligible(item)) {
            return std::nullopt;
        }
        ids.push_back(item->data(Qt::UserRole).toString().toUtf8().toStdString());
    }
    return backend::normalized_contact_selection(ids);
}

void ContactSelectionController::enter_mode() {
    if (!list_ || !viewport_ || selecting_) {
        return;
    }
    updating_ = true;
    {
        const QSignalBlocker blocked(list_);
        list_->clearSelection();
        list_->setSelectionMode(QAbstractItemView::MultiSelection);
        selecting_ = true;
        for (int index = 0; index < list_->count(); ++index) {
            auto* item = list_->item(index);
            item->setData(Qt::UserRole + 3, eligible(item));
        }
    }
    updating_ = false;
}

void ContactSelectionController::begin(QListWidgetItem* item) {
    if (busy_ || !eligible(item)) {
        return;
    }
    enter_mode();
    block_open_ = true;
    list_->setCurrentItem(item, QItemSelectionModel::NoUpdate);
    item->setSelected(true);
    publish();
}

void ContactSelectionController::leave_mode(bool preserve_gesture) {
    if (!list_ || !viewport_) {
        return;
    }
    updating_ = true;
    {
        const QSignalBlocker blocked(list_);
        list_->clearSelection();
        list_->setSelectionMode(QAbstractItemView::SingleSelection);
        selecting_ = false;
        for (int index = 0; index < list_->count(); ++index) {
            list_->item(index)->setData(Qt::UserRole + 3, false);
        }
    }
    if (!preserve_gesture) {
        ++input_generation_;
        block_open_ = false;
        selection_gesture_ = false;
    }
    updating_ = false;
    publish();
}

void ContactSelectionController::restore_selection(const std::vector<std::string>& ids) {
    const auto normalized = backend::normalized_contact_selection(ids);
    if (busy_ || !list_ || !viewport_ || !normalized) {
        return;
    }
    enter_mode();
    updating_ = true;
    {
        const QSignalBlocker blocked(list_);
        list_->clearSelection();
        for (int index = 0; index < list_->count(); ++index) {
            auto* item = list_->item(index);
            if (eligible(item) &&
                std::find(normalized->begin(), normalized->end(),
                          item->data(Qt::UserRole).toString().toUtf8().toStdString()) != normalized->end()) {
                item->setSelected(true);
            }
        }
    }
    updating_ = false;
    block_open_ = true;
    if (selected_count() == 0) {
        leave_mode(true);
        release_gesture();
    } else {
        publish();
    }
}

void ContactSelectionController::clear() { leave_mode(false); }

void ContactSelectionController::set_busy(bool busy) {
    busy_ = busy;
    if (list_ && viewport_) {
        list_->setEnabled(!busy);
    }
    publish();
}

void ContactSelectionController::refresh_selection() {
    if (updating_ || !list_ || !viewport_) {
        return;
    }
    if (selecting_ && selected_count() == 0) {
        leave_mode(true);
    } else {
        publish();
    }
}

void ContactSelectionController::publish() {
    if (!list_ || !viewport_) {
        return;
    }
    list_->setProperty("contactsSelecting", selecting_);
    list_->setProperty("contactsSelectionBusy", busy_);
    list_->setProperty("contactsSelectedCount", selected_count());
    viewport_->update();
    if (changed) {
        changed();
    }
}

void ContactSelectionController::release_gesture() {
    const auto generation = input_generation_;
    QTimer::singleShot(0, this, [this, generation] {
        if (input_generation_ == generation) {
            block_open_ = false;
            selection_gesture_ = false;
        }
    });
}

bool ContactSelectionController::eventFilter(QObject* watched, QEvent* event) {
    if (!list_ || !viewport_ || (watched != list_ && watched != viewport_)) {
        return false;
    }
    const auto type = event->type();
    if (busy_ && (type == QEvent::MouseButtonPress || type == QEvent::MouseButtonRelease ||
                  type == QEvent::MouseButtonDblClick || type == QEvent::MouseMove || type == QEvent::KeyPress ||
                  type == QEvent::KeyRelease)) {
        return true;
    }
    if (type == QEvent::MouseButtonPress) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        ++input_generation_;
        const auto point = watched == list_ ? list_->viewport()->mapFrom(list_, mouse->position().toPoint())
                                            : mouse->position().toPoint();
        auto* item = list_->itemAt(point);
        const bool ctrl = mouse->modifiers().testFlag(Qt::ControlModifier);
        selection_gesture_ = selecting_ || (ctrl && eligible(item));
        block_open_ = selection_gesture_ || mouse->button() != Qt::LeftButton;
        if (!selecting_ && ctrl && mouse->button() == Qt::LeftButton && eligible(item)) {
            enter_mode();
            publish();
        }
    } else if (type == QEvent::MouseButtonDblClick && last_selection_release_.isValid() &&
               last_selection_release_.elapsed() < QApplication::doubleClickInterval()) {
        block_open_ = true;
        selection_gesture_ = true;
        return true;
    } else if (type == QEvent::MouseButtonRelease) {
        if (selection_gesture_) {
            last_selection_release_.start();
        }
        release_gesture();
    } else if (type == QEvent::KeyPress) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if (selection_gesture_ && key->isAutoRepeat()) {
            return true;
        }
        if (selecting_ && key->key() == Qt::Key_Escape) {
            clear();
            return true;
        }
        const bool toggle = key->key() == Qt::Key_Space || key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter;
        if (toggle && (selecting_ || (key->key() == Qt::Key_Space && key->modifiers().testFlag(Qt::ControlModifier))) &&
            eligible(list_->currentItem())) {
            enter_mode();
            ++input_generation_;
            block_open_ = selection_gesture_ = true;
            list_->currentItem()->setSelected(!list_->currentItem()->isSelected());
            publish();
            return true;
        }
    } else if (type == QEvent::KeyRelease && selection_gesture_) {
        release_gesture();
    }
    return false;
}
} // namespace telegram_like::client::app_desktop
