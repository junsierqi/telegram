#include "app_desktop/tests/message_anchor_smoke.h"

#include "app_desktop/bubble_list_view.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGraphicsOpacityEffect>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QThread>

#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
constexpr auto target = "anchor_message_0000";

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& ready) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 10000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(3);
    }
    return ready();
}

QModelIndex target_index(BubbleListView* view) {
    for (int row = 0; row < view->model()->rowCount(); ++row) {
        const auto index = view->model()->index(row, 0);
        if (index.data(BubbleMessageModel::MessageIdRole).toString() == target) {
            return index;
        }
    }
    return {};
}

bool toast_contains(const QString& text) {
    for (auto* widget : QApplication::allWidgets()) {
        const auto* label = qobject_cast<QLabel*>(widget);
        if (label && label->objectName() == "nativeToast" && label->isVisible()
            && label->text().contains(text)) {
            const auto* opacity = qobject_cast<QGraphicsOpacityEffect*>(label->graphicsEffect());
            if (!opacity || opacity->opacity() > .9) return true;
        }
    }
    return false;
}

void show_in_chat() {
    QWidget* viewer = nullptr;
    for (auto* widget : QApplication::allWidgets()) {
        if (widget->objectName() == "nativePhotoViewer" && widget->isVisible()) {
            viewer = widget;
        }
    }
    auto* more = viewer ? viewer->findChild<QAbstractButton*>("viewerMore") : nullptr;
    require(more, "The actual viewer has no More control");
    std::cerr << "[anchor] opening actual viewer menu\n";
    more->click();
    require(wait_for([] { return qobject_cast<QMenu*>(QApplication::activePopupWidget()) != nullptr; }),
            "The actual viewer More menu did not open");
    auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    QAction* locate = nullptr;
    for (auto* action : menu->actions()) {
        if (action->text() == "Show in Chat") {
            locate = action;
        }
    }
    require(locate && locate->isEnabled(), "The actual viewer menu has no Show in Chat action");
    const QPointer<QAction> guarded_action(locate);
    menu->close();
    require(guarded_action, "The viewer action was destroyed when its popup closed");
    std::cerr << "[anchor] triggering actual Show in Chat\n";
    guarded_action->trigger();
    std::cerr << "[anchor] Show in Chat returned\n";
}

void release_page(const QString& evidence, const char* name) {
    QFile file(QDir(evidence).filePath(name));
    require(file.open(QIODevice::WriteOnly) && file.write("released\n") == 9,
            "The owned late-reply barrier could not be released");
    file.close();
}
} // namespace

void verify_message_anchor_navigation(const MessageAnchorSmokeActions& actions) {
    require(actions.host && actions.timeline, "The anchor fixture has no actual timeline");
    const auto prepare = [&] {
        require(actions.prepare_viewer() && wait_for(actions.viewer_ready),
                "The owned image did not open in the actual viewer");
        std::cerr << "[anchor] viewer ready, evicting history\n";
        require(actions.trim_history() && !target_index(actions.timeline).isValid(),
                "The anchor fixture did not evict the older target");
    };
    const auto focused = [&] {
        const auto index = target_index(actions.timeline);
        return index.isValid() && index.data(BubbleMessageModel::FocusedRole).toBool() &&
               actions.timeline->visualRect(index).intersects(actions.timeline->viewport()->rect());
    };
    prepare();
    show_in_chat();
    require(wait_for(focused) && !actions.navigation_active(),
            "Show in Chat did not load and highlight the evicted image message");
    if (!actions.evidence.isEmpty()) {
        actions.host->grab().save(QDir(actions.evidence).filePath("message-anchor-loaded.png"));
    }

    prepare();
    show_in_chat();
    require(wait_for([&] { return !actions.navigation_active() && actions.history_idle()
                && toast_contains("Could not load this message"); }),
            "A failed anchor page did not stop and report its error");
    actions.host->grab().save(QDir(actions.evidence).filePath("message-anchor-failed-read.png"));
    prepare();
    show_in_chat();
    require(wait_for(focused), "Show in Chat could not recover after a failed page");

    for (bool account : {false, true}) {
        prepare();
        show_in_chat();
        require(actions.navigation_active(), "The late-reply fixture did not start loading history");
        actions.change_context(account);
        require(actions.context_preserved(account), "The fixture did not enter its replacement context");
        release_page(actions.evidence, account ? "anchor-account-changed" : "anchor-route-changed");
        require(wait_for(actions.history_idle) && !actions.navigation_active() && actions.context_preserved(account),
                "A late anchor page focused another route or populated another account");
    }

    prepare();
    release_page(actions.evidence, "anchor-remove-target");
    show_in_chat();
    require(wait_for([&] { return !actions.navigation_active() && actions.history_idle()
                && toast_contains("This message is no longer available"); }),
            "A deleted anchor was focused or treated as a successful navigation");
    actions.host->grab().save(QDir(actions.evidence).filePath("message-anchor-deleted.png"));
}
} // namespace telegram_like::client::app_desktop
