#include "app_desktop/tests/user_names_ui_smoke.h"

#include "app_desktop/bubble_list_view.h"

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
    wait([&] { return a.rendered("Bob"); }, "Noncontact group authors still show an internal ID in an actual view");
    const auto capture = [&](const QString& suffix) {
        require(
            a.main_window->grab().save(QDir(a.evidence).filePath("real-user-names-primary-" + suffix + ".png")) &&
                a.archive_window->grab().save(QDir(a.evidence).filePath("real-user-names-archive-" + suffix + ".png")),
            "Could not capture the actual rendered author names");
    };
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
        capture("failed-rename");
        for (auto* owner : {a.main_window, a.archive_window}) {
            for (auto* list : owner->findChildren<QListView*>()) {
                if (!dynamic_cast<BubbleListView*>(list) || list->window() != owner) {
                    continue;
                }
                for (int row = 0; row < list->model()->rowCount(); ++row) {
                    const auto index = list->model()->index(row, 0);
                    if (index.data(BubbleMessageModel::MessageIdRole).toString() != "archive_ui_000") {
                        continue;
                    }
                    qWarning() << "[names-ui]" << owner->objectName() << index.data(BubbleMessageModel::SenderRole)
                               << list->visualRect(index) << list->viewport()->rect();
                }
            }
        }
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
} // namespace telegram_like::client::app_desktop
