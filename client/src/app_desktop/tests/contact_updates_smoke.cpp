#include "app_desktop/tests/contact_updates_smoke.h"
#include "app_desktop/contacts/contact_sections.h"
#include "app_desktop/tests/contact_selection_smoke.h"
#include "transport/control_plane_client.h"

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>

#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
bool wait(const std::function<bool()>& ready) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 8000) {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    return ready();
}
void click(QListWidget* list, QListWidgetItem* item) {
    require(item, "Owned contact row missing");
    list->scrollToItem(item);
    const auto point = list->visualItemRect(item).center();
    const QPointF global = list->viewport()->mapToGlobal(point);
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), global, Qt::LeftButton, Qt::LeftButton,
                      Qt::ControlModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), global, Qt::LeftButton, Qt::NoButton,
                        Qt::ControlModifier);
    QApplication::sendEvent(list->viewport(), &press);
    QApplication::sendEvent(list->viewport(), &release);
}
} // namespace

void verify_contact_updates(const ContactSelectionSmokeActions& actions, QDialog* dialog, const QJsonObject& config) {
    QPointer<QDialog> page(dialog);
    auto* list = page->findChild<QListWidget*>("contactsModalList");
    auto* title = page->findChild<QLabel*>("contactsTitle");
    auto* search = page->findChild<QLineEdit*>("contactsSearchInput");
    QLabel* header = nullptr;
    for (auto* widget : QApplication::allWidgets()) {
        if (widget->objectName() == "chatHeaderTitle") {
            header = qobject_cast<QLabel*>(widget);
            break;
        }
    }
    require(list && title && search && header, "Actual contact page/header controls missing");
    const auto first = config["bob"].toString();
    const auto second = config["carol"].toString();
    const auto keep = config["dana"].toString();
    const auto conversation = actions.selected_conversation();
    const auto row = [&](const QString& id) -> QListWidgetItem* {
        for (int index = 0; index < list->count(); ++index) {
            if (list->item(index)->data(Qt::UserRole).toString() == id) {
                return list->item(index);
            }
        }
        return nullptr;
    };
    const auto user_order = [&] {
        QStringList result;
        for (int index = 0; index < list->count(); ++index) {
            const auto id = list->item(index)->data(Qt::UserRole).toString();
            if (!id.isEmpty()) {
                result.push_back(id);
            }
        }
        return result;
    };
    const auto sections = [&] {
        QStringList result;
        for (int index = 0; index < list->count(); ++index) {
            const auto* item = list->item(index);
            if (item->data(contact_section_role).toBool()) {
                require(item->data(Qt::UserRole).toString().isEmpty() && item->flags() == Qt::NoItemFlags,
                        "Live Contacts header became a user identity");
                result.push_back(item->text());
            }
        }
        return result;
    };
    if (config["presence_checks"].toBool()) {
        require(wait([&] {
            return row(first) && row(second) && row(keep) &&
                row(first)->text().contains("minutes ago") && row(second)->text().contains("hours ago") &&
                row(keep)->text().endsWith("last seen within a week");
        }), "Actual precise/private Presence did not reach Contacts rows");
        require(list->property("sortOnline").toBool() && list->item(0) == row(first) &&
                list->item(1) == row(second) && list->item(2) == row(keep),
                "Actual Contacts did not sort exact last-seen before hidden timestamp");
        require(!row(keep)->data(Qt::UserRole + 2).toBool() &&
                row(keep)->data(Qt::UserRole + 50).toLongLong() == 0,
                "Hidden Presence exposed online/recency precision");
        QElapsedTimer settled;
        settled.start();
        require(wait([&] { return settled.elapsed() >= 240; }), "Presence screenshot did not settle");
        require(page->grab().save(QDir(actions.evidence).filePath("contacts-presence-online-sort.png")),
                "Actual Presence frame failed");
        auto* sort = page->findChild<QToolButton*>("contactsSortButton");
        require(sort, "Actual Contacts sort control missing");
        sort->click();
        require(!list->property("sortOnline").toBool() && user_order() == QStringList{second, keep, first}
                && sections() == QStringList{"A", "K", "Z"},
                "Name sorting was overridden by presence recency");
        require(page->grab().save(QDir(actions.evidence).filePath("contacts-presence-name-sort.png")),
                "Actual name-sort frame failed");
        search->setText("Zulu");
        require(!row(first)->isHidden() && row(second)->isHidden() && row(keep)->isHidden(),
                "Actual name filter failed with Presence projection");
        search->clear();
        sort->click();
    }
    auto* sort = page->findChild<QToolButton*>("contactsSortButton");
    require(sort, "Actual Contacts sort control missing for live section updates");
    if (list->property("sortOnline").toBool()) {
        sort->click();
    }
    require(!sections().empty(), "Alphabet mode has no headers before remote update");
    transport::ControlPlaneClient remote;
    require(
        remote.connect(config["host"].toString().toStdString(), static_cast<unsigned short>(config["port"].toInt())) &&
            remote.login("alice", "alice_pw", "contact-update-remote-device").ok,
        "Real second owner device failed to connect");
    click(list, row(first));
    click(list, row(second));
    require(title->text() == "2 contacts selected", "Actual multi-selection failed");
    search->setText("Kept Dana");
    backend::ContactNote note;
    note.text = "Remote private note";
    require(remote.save_contact_with_note(first.toStdString(), "Remote Bob", note, true).ok,
            "Real second-device contact edit failed");
    if (config["read_failure"].toBool()) {
        const auto* status = page->findChild<QLabel*>("pageSubtitle");
        require(
            wait([&] { return status && status->isVisible() && status->text().startsWith("Could not load contacts"); }),
            "Directory error did not reach the actual Contacts page");
        require(row(first) && row(first)->isSelected() && row(second) && row(second)->isSelected() &&
                    title->text() == "2 contacts selected" && header->text() != "Remote Bob",
                "Failed directory read discarded last-good page/selection/header state");
        require(page->grab().save(QDir(actions.evidence).filePath("contacts-remote-read-retry.png")),
                "Actual directory retry frame failed");
    }
    require(wait([&] {
                return row(first) && row(first)->data(Qt::UserRole + 1).toString() == "Remote Bob" &&
                       header->text() == "Remote Bob";
            }),
            "Owner notification did not refresh the real page and chat header");
    require(row(first)->isSelected() && row(second)->isSelected() && row(first)->isHidden() &&
                title->text() == "2 contacts selected" && search->text() == "Kept Dana",
            "Remote rename discarded stable selection/filter state");
    require(sections() == QStringList{"K"}, "Remote filtered rename left orphan or stale sections");
    search->clear();
    require(sections().contains("R") && row(first)->isSelected() && row(second)->isSelected(),
            "Real remote alias did not rebuild alphabetical section or preserve user selection");
    require(page->grab().save(QDir(actions.evidence).filePath("contacts-remote-alphabet-sections.png")),
            "Actual live alphabet-section frame failed");
    search->setText("Kept Dana");
    require(remote.remove_contacts({second.toStdString()}).ok, "Real remote selected removal failed");
    require(wait([&] { return !row(second) && row(first) && title->text() == "1 contact selected"; }),
            "Removed selected row did not reconcile with its stable identifier");
    require(row(first)->isSelected() && row(first)->isHidden() && actions.selected_conversation() == conversation,
            "Remote removal selected or navigated to a different chat");
    require(page->grab().save(QDir(actions.evidence).filePath("contacts-remote-selection.png")),
            "Remote contact selection frame failed");

    bool deferred = false;
    bool changed = false;
    QTimer::singleShot(60, page, [&] {
        changed = remote.edit_contact(first.toStdString(), "During confirmation").ok;
        QTimer::singleShot(650, page, [&] {
            deferred = row(first) && row(first)->data(Qt::UserRole + 1).toString() == "Remote Bob";
            for (auto* widget : QApplication::allWidgets()) {
                auto* button = qobject_cast<QPushButton*>(widget);
                if (button && button->isVisible() && button->text() == "Cancel" &&
                    button->objectName() != "contactsCancelAction") {
                    button->click();
                    return;
                }
            }
        });
    });
    page->findChild<QPushButton*>("contactsDeleteAction")->click();
    require(changed && deferred, "Remote refresh overwrote a live delete confirmation");
    require(wait([&] { return row(first) && row(first)->data(Qt::UserRole + 1).toString() == "During confirmation"; }),
            "Deferred remote directory refresh was lost after Cancel");
    require(row(first)->isSelected() && title->text() == "1 contact selected", "Cancel lost stable selection");

    require(remote.remove_contact(first.toStdString()).ok, "Real remote last-selected removal failed");
    require(wait([&] { return !row(first) && title->text() == "Contacts"; }),
            "Last-selected removal did not reconcile");
    require(row(keep) && search->text() == "Kept Dana" && actions.selected_conversation() == conversation &&
                header->text() != "During confirmation",
            "Removal left a private alias or changed navigation/filter");
    require(page->grab().save(QDir(actions.evidence).filePath("contacts-remote-after-delete.png")),
            "Remote removal frame failed");
    require(remote.heartbeat_ping().ok, "Real pre-Close wire marker failed");
    page->reject();
    QElapsedTimer quiet;
    quiet.start();
    require(wait([&] { return quiet.elapsed() >= 650; }), "Close boundary did not settle");
    require(remote.heartbeat_ping().ok, "Real post-Close wire marker failed");
    require(remote.add_contact_with_alias(first.toStdString(), "After page close").ok, "Real post-close add failed");
    require(wait([&] { return header->text() == "After page close"; }),
            "Closed page suppressed global directory refresh");
    require(!page || !page->isVisible(), "Owner update reopened a closed page");
    actions.close_all();
}
} // namespace telegram_like::client::app_desktop
