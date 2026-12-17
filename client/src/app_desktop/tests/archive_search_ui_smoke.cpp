#include "app_desktop/tests/archive_search_ui_smoke.h"

#include "app_desktop/archive/archive_search_controller.h"
#include "app_desktop/archive/native_archive_header.h"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QDebug>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLineEdit>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QScrollBar>
#include <QThread>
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
void wait(const std::function<bool()>& ready, const char* message) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 10000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(3);
    }
    require(ready(), message);
}
void key(QWidget* widget, int code) {
    QKeyEvent override(QEvent::ShortcutOverride, code, Qt::NoModifier);
    QApplication::sendEvent(widget, &override);
    QKeyEvent event(QEvent::KeyPress, code, Qt::NoModifier);
    QApplication::sendEvent(widget, &event);
}
void action(QWidget* owner, const std::function<void()>& open, const QString& menu_name, const QString& action_name,
            bool header) {
    bool observed = false, valid = false;
    QTimer::singleShot(0, owner, [&] {
        for (auto* window : QApplication::topLevelWidgets()) {
            auto* menu = qobject_cast<QMenu*>(window);
            if (!menu || menu->objectName() != menu_name) {
                continue;
            }
            observed = true;
            QAction* selected = nullptr;
            QStringList labels;
            for (auto* item : menu->actions()) {
                if (item->objectName() == action_name) {
                    selected = item;
                }
                if (!item->isSeparator()) {
                    labels.push_back(item->text());
                }
            }
            valid = selected && (header ? labels == QStringList{"Search", "Archive Settings", "How does it work?"}
                                        : !selected->icon().isNull());
            if (valid) {
                selected->trigger();
            }
            menu->close();
            break;
        }
    });
    open();
    require(observed && valid, "The real archive menu role/actions/icon did not match the source context");
}
} // namespace

void verify_archive_search_ui(const ArchiveSearchUiSmokeActions& a) {
    require(a.main_window && a.archive_window && a.main_header && a.archive_header && a.controller && a.input &&
                a.list && a.message_role && a.primary_unchanged && a.cold_loaded && a.cold_visible,
            "Archive UI adapter is incomplete");
    a.show_main_archive();
    auto* main_back = a.main_header->findChild<QToolButton*>("archiveBack");
    auto* separate_back = a.archive_header->findChild<QToolButton*>("archiveBack");
    require(a.main_header->isVisible() && main_back && main_back->isVisible() && a.archive_header->isVisible() &&
                separate_back && separate_back->isHidden(),
            "Main and separate archive Back roles were conflated");
    action(
        a.archive_window, [&] { a.archive_header->findChild<QToolButton*>("archiveMenu")->click(); },
        "archiveHeaderMenu", "archiveHeaderSearch", true);
    require(a.archive_header->searching() && a.input->isVisible() && !a.input->isClearButtonEnabled(),
            "Folder Search did not reuse the input or exposed two clear buttons");
    const auto complete = [&] { return !a.controller->state().loading; };
    const auto query = [&](const QString& text) { a.input->setText(text); };
    query("archive-ui-token");
    QElapsedTimer pagination_timer;
    pagination_timer.start();
    const auto pagination_snapshot = [&](const char* phase) {
        const auto* scroll_bar = a.list->verticalScrollBar();
        const auto& state = a.controller->state();
        const QJsonObject snapshot{
            {"phase", phase},
            {"elapsed_ms", pagination_timer.elapsed()},
            {"rows", a.list->count()},
            {"results", static_cast<int>(state.results.size())},
            {"loading", state.loading},
            {"has_more", state.has_more},
            {"visible", a.list->isVisible()},
            {"minimum", scroll_bar->minimum()},
            {"maximum", scroll_bar->maximum()},
            {"value", scroll_bar->value()},
            {"page_step", scroll_bar->pageStep()},
            {"viewport_height", a.list->viewport()->height()},
        };
        qInfo().noquote() << "[archive-pagination]" << QJsonDocument(snapshot).toJson(QJsonDocument::Compact);
    };
    bool first_data_seen = false;
    try {
        wait(
            [&] {
                if (!complete() || a.controller->state().results.size() != 20 || a.list->count() != 20) {
                    return false;
                }
                if (!first_data_seen) {
                    pagination_snapshot("first-data");
                    first_data_seen = true;
                }
                const auto* scroll_bar = a.list->verticalScrollBar();
                return a.list->isVisible() && a.list->viewport()->height() > 0 &&
                       scroll_bar->maximum() > scroll_bar->minimum() &&
                       scroll_bar->value() == scroll_bar->minimum();
            },
            "Real inline archive first page did not render with a usable scrollbar");
    } catch (...) {
        pagination_snapshot("first-failure");
        qWarning() << "Archive first page diagnostic" << a.controller->state().query << a.controller->state().error
                   << a.controller->state().loading << a.controller->state().results.size() << a.list->count();
        for (int row = 0; row < a.list->count(); ++row) {
            qWarning() << "Archive row" << a.list->item(row)->data(Qt::UserRole)
                       << a.list->item(row)->data(a.message_role);
        }
        a.archive_window->grab().save(QDir(a.evidence).filePath("archive-search-first-failure.png"));
        throw;
    }
    pagination_snapshot("first-ready");
    require(a.controller->state().has_more, "The actual archive page lost its continuation");
    for (int row = 0; row < a.list->count(); ++row) {
        require(a.list->item(row)->data(Qt::UserRole).toString() == "archive_ui_peer" &&
                    !a.list->item(row)->data(a.message_role).toString().isEmpty(),
                "An unarchived/local-user result leaked into archived message results");
    }
    require(a.primary_unchanged() && !a.cold_loaded(),
            "Search loaded the cold target prematurely or stole primary selection");
    const int scroll = a.list->verticalScrollBar()->maximum();
    a.list->verticalScrollBar()->setValue(scroll);
    pagination_snapshot("scrolled");
    try {
        wait([&] { return complete() && a.controller->state().results.size() == 25 && a.list->count() == 25; },
             "Native bottom scrolling did not load the real second archive page");
    } catch (...) {
        pagination_snapshot("second-failure");
        a.archive_window->grab().save(QDir(a.evidence).filePath("archive-search-second-failure.png"));
        throw;
    }
    pagination_snapshot("second-ready");
    require(!a.controller->state().has_more && a.list->verticalScrollBar()->value() == scroll,
            "Appending archive results reset the scroll or repeated the final page");
    auto* first = a.list->item(0);
    a.list->setCurrentRow(0);
    a.list->itemActivated(first);
    wait(a.cold_visible, "Selecting a remote archive result did not fetch and position the cold message");
    require(a.primary_unchanged(), "Cold archive navigation changed the primary view selection");
    if (a.set_dark) {
        a.set_dark(false);
    }
    a.archive_window->grab().save(QDir(a.evidence).filePath("archive-search-cold-light.png"));
    if (a.set_dark) {
        a.set_dark(true);
        wait([&] { return a.archive_header->isVisible(); }, "Dark archive header disappeared");
        a.archive_window->grab().save(QDir(a.evidence).filePath("archive-search-cold-dark.png"));
        a.set_dark(false);
    }
    query("archive-ui-slow");
    wait([&] { return a.controller->pending() > 0; }, "The delayed real archive query never started");
    query("archive-ui-empty");
    wait(
        [&] {
            return complete() && a.controller->state().query == "archive-ui-empty" &&
                   a.controller->state().results.empty() && a.list->count() == 0;
        },
        "A delayed old query replaced the newer empty result");
    require(a.list->count() == 0, "A stale query remained visible in the inline list");
    a.archive_window->grab().save(QDir(a.evidence).filePath("archive-search-empty.png"));
    query("archive-ui-retry");
    wait([&] { return complete() && !a.controller->state().error.isEmpty(); },
         "The real query failure state was not surfaced");
    require(a.input->text() == "archive-ui-retry", "Search failure destroyed the query");
    auto* retry_status = a.list->findChild<QLabel*>("conversationListStatus");
    wait([&] { return retry_status && retry_status->isVisible() && retry_status->text().contains("Enter"); },
         "The actual retry instruction did not render after the error callback");
    require(retry_status && retry_status->isVisible() && retry_status->text().contains("Enter") &&
                !retry_status->text().contains('\n') &&
                retry_status->fontMetrics().height() <= retry_status->contentsRect().height() &&
                retry_status->fontMetrics().horizontalAdvance(retry_status->text()) <=
                    retry_status->contentsRect().width(),
            "The real search retry instruction is clipped or unavailable");
    a.archive_window->grab().save(QDir(a.evidence).filePath("archive-search-error.png"));
    key(a.input, Qt::Key_Return);
    wait([&] { return complete() && a.controller->state().error.isEmpty() && a.list->count() == 20; },
         "Enter did not retry the actual failed archive request");
    query("archive-ui-unconfirmed");
    wait([&] { return complete() && !a.controller->state().error.isEmpty() && a.list->count() == 0; },
         "Unsupported scope was shown as success");
    require(a.list->count() == 0 && a.controller->state().results.empty(),
            "An unconfirmed page leaked visible results");
    key(a.input, Qt::Key_Escape);
    require(a.input->text().isEmpty() && a.archive_header->searching(),
            "First archive Escape did not clear only the query");
    key(a.input, Qt::Key_Escape);
    require(!a.archive_header->searching() && a.input->isHidden(), "Second archive Escape did not restore the title");
    main_back->click();
    require(a.main_header->isHidden() && a.main_window->findChild<QToolButton*>("hamburgerButton")->isVisible(),
            "Main archive Back did not restore the ordinary header");
    action(a.main_window, a.open_archive_row_menu, "archiveListContextMenu", "archiveOpenNewWindow", false);
    require(a.archive_window->isVisible() && a.primary_unchanged(),
            "Context Open in New Window did not reuse the independent view");
    a.archive_window->grab().save(QDir(a.evidence).filePath("archive-header-restored.png"));
}
} // namespace telegram_like::client::app_desktop
