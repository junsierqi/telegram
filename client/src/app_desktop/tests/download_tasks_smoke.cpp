#include "app_desktop/tests/download_tasks_smoke.h"
#include "backend/chat_backend.h"
#include "app_desktop/downloads/native_downloads_pane.h"
#include "app_desktop/preview_backend.h"
#include "downloads/download_preferences.h"
#include <QFile>
#include <QListWidget>
#include <QLineEdit>
#include <QKeyEvent>
#include <QAbstractButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QApplication>
#include <QAction>
#include <QEvent>
#include <QDialog>
#include <QDir>
#include <QEventLoop>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QScopeGuard>
#include <QTimer>
#include <QWidget>
#include <iostream>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <array>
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
QAction* action(QMenu* menu, const QString& text) {
    require(menu, "Actual download task menu missing");
    for (auto* item : menu->actions()) {
        if (item->text() == text) {
            return item;
        }
    }
    throw std::runtime_error("Actual download task action missing");
}
void choose(QMenu* menu, const QString& text) {
    auto* item = action(menu, text);
    require(menu->isVisible() && item->isEnabled(), "Actual download task action not visible/enabled");
    const auto point = menu->actionGeometry(item).center();
    const QPointF global(menu->mapToGlobal(point));
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(menu, &press);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), global, Qt::LeftButton, Qt::NoButton,
                        Qt::NoModifier);
    QApplication::sendEvent(menu, &release);
}
} // namespace
namespace {
struct FetchGate {
    std::mutex mutex;
    std::condition_variable changed;
    std::atomic<int> entered{0};
    bool released = false;
    void wait() {
        ++entered;
        std::unique_lock lock(mutex);
        changed.wait(lock, [&] { return released; });
    }
    void release() {
        std::lock_guard lock(mutex);
        released = true;
        changed.notify_all();
    }
};
QByteArray read(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Download task result missing");
    return file.readAll();
}
void click(QWidget* widget, QPoint point) {
    const QPointF global(widget->mapToGlobal(point));
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier),
        release(QEvent::MouseButtonRelease, QPointF(point), global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(widget, &press);
    QApplication::sendEvent(widget, &release);
}
} // namespace
void run_download_tasks_smoke(const std::shared_ptr<backend::ChatBackend>& provider,
                              const DownloadTasksSmokeActions& a) {
    require(provider && a.window && !a.output.isEmpty(), "Download task fixture missing");
    QTemporaryDir temporary(QDir(a.output).filePath("pending-downloads-XXXXXX"));
    require(temporary.isValid(), "Download task temporary root missing");
    const QDir root(temporary.path());
    QSettings settings;
    struct Value {
        QString key;
        bool exists;
        QVariant value;
    };
    std::array<Value, 3> saved;
    int n = 0;
    for (const auto* key : {downloads::ask_path_key, downloads::directory_mode_key, downloads::custom_directory_key}) {
        saved[n++] = {key, settings.contains(key), settings.value(key)};
    }
    std::shared_ptr<FetchGate> gate;
    const auto cleanup = qScopeGuard([&] {
        if (gate) {
            gate->release();
        }
        (void)preview_set_attachment_fetch_hook(*provider, {});
        a.restoreOwner();
        a.close();
        a.setLocations({}, {});
        for (const auto& value : saved) {
            if (value.exists) {
                settings.setValue(value.key, value.value);
            } else {
                settings.remove(value.key);
            }
        }
        settings.sync();
    });
    require(downloads::set_ask_path(settings, false) &&
                downloads::set_directory(settings, downloads::DirectoryMode::System),
            "Download task fixture settings failed");
    a.setIndex(root.filePath("index/meta.json"));
    a.setLocations(root.filePath("downloads"), root.filePath("temporary"));
    const QByteArray bytes("owned pending original\0bytes", 28);
    const auto original = provider->send_attachment(a.peer.toStdString(), "Pending file", "pending-original.bin",
                                                    "application/octet-stream",
                                                    std::string(bytes.constData(), std::size_t(bytes.size())));
    const auto stale = provider->send_attachment(a.peer.toStdString(), "Stale pending file", "stale-pending.bin",
                                                 "application/octet-stream",
                                                 std::string(bytes.constData(), std::size_t(bytes.size())));
    require(original.ok && stale.ok, "Pending attachment seed failed");
    a.refresh();
    const auto hold = [&](const std::string& attachment) {
        if (gate) {
            gate->release();
        }
        gate = std::make_shared<FetchGate>();
        require(preview_set_attachment_fetch_hook(*provider,
                                                  [target = attachment, gate](const std::string& id) {
                                                      if (id == target) {
                                                          gate->wait();
                                                      }
                                                  }),
                "Preview-only fetch gate missing");
    };
    const auto list = [&]() {
        auto* pane = a.pane();
        require(pane, "Actual pending download pane missing");
        auto* result = pane->findChild<QListWidget*>("downloadHistoryList");
        require(result, "Actual pending list missing");
        return result;
    };
    const auto item = [&](const QString& id) {
        auto* view = list();
        for (int i = 0; i < view->count(); ++i) {
            if (view->item(i)->data(Qt::UserRole + 1).toBool() && view->item(i)->data(Qt::UserRole).toString() == id) {
                return view->item(i);
            }
        }
        throw std::runtime_error("Actual pending task row missing");
    };
    const auto cancel = [&](const QString& id, bool context) {
        auto* view = list();
        const auto point = view->visualItemRect(item(id)).center();
        if (context) {
            QMetaObject::invokeMethod(view, "customContextMenuRequested", Qt::DirectConnection, Q_ARG(QPoint, point));
            QMenu* popup = nullptr;
            for (auto* value : a.window->findChildren<QMenu*>("downloadTaskContextMenu")) {
                if (value->isVisible()) {
                    popup = value;
                }
            }
            require(popup && popup->actions().size() == 1 && !popup->actions()[0]->icon().isNull(),
                    "Native pending Cancel menu/icon missing");
            choose(popup, "Cancel download");
        } else {
            click(view->viewport(), point);
        }
    };
    hold(original.attachment_id);
    const auto first =
        a.start(QString::fromStdString(original.attachment_id), QString::fromStdString(original.message_id), {});
    require(!first.isEmpty() && wait([&] { return gate->entered.load() == 1; }), "Actual held fetch did not start");
    const auto duplicate =
        a.start(QString::fromStdString(original.attachment_id), QString::fromStdString(original.message_id), {});
    require(first == duplicate && gate->entered.load() == 1, "Duplicate ordinary task bypassed coalescing");
    auto* page = a.open();
    require(page && a.pane()->tasks().size() == 1 && a.historyCount() == 0 && a.savedCount() == 0,
            "Pending file invented completed history/callback");
    const auto phase = a.pane()->property("downloadTaskBusyPhase").toInt();
    require(wait([&] { return a.pane()->property("downloadTaskBusyPhase").toInt() != phase; }),
            "Unknown pending activity did not animate");
    require(a.window->grab().save(QDir(a.output).filePath("downloads-pending-runtime.png")),
            "Pending download composition capture failed");
    auto* searchButton = a.pane()->findChild<QAbstractButton*>("downloadHistorySearchButton");
    require(searchButton && searchButton->isVisible(), "Pending search button missing");
    click(searchButton, searchButton->rect().center());
    auto* search = a.pane()->findChild<QLineEdit*>("downloadHistorySearch");
    require(search && search->isVisible(), "Pending search missing");
    search->setText("missing pending query");
    require(a.pane()->property("downloadTaskVisibleCount").toInt() == 0, "Pending search does not filter");
    search->setText("pending-original");
    require(a.pane()->property("downloadTaskVisibleCount").toInt() == 1, "Pending search lost original file name");
    search->clear();
    a.close();
    require(a.pending() && a.historyCount() == 0, "Closing Downloads canceled request or invented history");
    require(a.open() && a.pane()->tasks().size() == 1 && a.pane()->tasks()[0].id == first,
            "Pending request lost on Downloads reopen");
    cancel(first, true);
    require(a.pane()->tasks().isEmpty() && a.historyCount() == 0 && a.savedCount() == 0,
            "Canceled pending task became completed or invoked callback");
    const auto replacement =
        a.start(QString::fromStdString(original.attachment_id), QString::fromStdString(original.message_id), {});
    require(replacement != first && wait([&] { return gate->entered.load() == 2; }) && a.pane()->tasks().size() == 1,
            "Canceled request coalescing key blocked new request");
    gate->release();
    require(wait([&] { return !a.pending(); }) && a.savedCount() == 1 && a.historyCount() == 1 &&
                a.pane()->tasks().isEmpty(),
            "Late canceled response consumed replacement or wrote duplicate");
    require(QDir(root.filePath("downloads")).entryList(QDir::Files) == QStringList{"pending-original.bin"} &&
                read(root.filePath("downloads/pending-original.bin")) == bytes,
            "Canceled/replacement request wrote duplicate or changed bytes");
    const auto existing = root.filePath("keep-existing.bin");
    {
        QFile file(existing);
        require(file.open(QIODevice::WriteOnly), "Existing output fixture failed");
        file.write("keep existing output");
    }
    hold(original.attachment_id);
    const auto selected =
        a.start(QString::fromStdString(original.attachment_id), QString::fromStdString(original.message_id), existing);
    require(wait([&] { return gate->entered.load() == 1; }), "Selected output gate missing");
    cancel(selected, false);
    gate->release();
    require(wait([&] { return !a.pending(); }) && read(existing) == "keep existing output" && a.savedCount() == 1 &&
                a.historyCount() == 1,
            "Cancel modified pre-existing SaveAs output/index/callback");
    hold(stale.attachment_id);
    const auto pathA = root.filePath("selected-a.bin"), pathB = root.filePath("selected-b.bin");
    const auto taskA = a.start(QString::fromStdString(stale.attachment_id), QString::fromStdString(stale.message_id),
                               pathA),
               taskB = a.start(QString::fromStdString(stale.attachment_id), QString::fromStdString(stale.message_id),
                               pathB);
    require(taskA != taskB && wait([&] { return gate->entered.load() == 2; }) && a.pane()->tasks().size() == 2,
            "Explicit SaveAs requests coalesced");
    QKeyEvent selectAll(QEvent::KeyPress, Qt::Key_A, Qt::ControlModifier);
    QApplication::sendEvent(list(), &selectAll);
    require(a.pane()->selectedIds().size() == 1 && !a.pane()->selectedIds().contains(taskA) &&
                !a.pane()->selectedIds().contains(taskB),
            "Pending rows masqueraded as completed batch selection");
    a.pane()->clearSelection();
    cancel(taskA, true);
    gate->release();
    require(wait([&] { return !a.pending(); }) && !QFile::exists(pathA) && read(pathB) == bytes &&
                a.savedCount() == 2 && a.historyCount() == 2,
            "Cancel affected independent SaveAs or lost original bytes");
    hold(stale.attachment_id);
    a.start(QString::fromStdString(stale.attachment_id), QString::fromStdString(stale.message_id), {});
    require(wait([&] { return gate->entered.load() == 1; }), "Stale owner gate missing");
    a.invalidate();
    gate->release();
    require(wait([&] { return !a.pending(); }) && !QFile::exists(root.filePath("downloads/stale-pending.bin")) &&
                a.savedCount() == 2,
            "Old owner late response wrote or invoked callback");
    a.restoreOwner();
    a.start("missing-download-task", {}, {});
    require(wait([&] { return !a.pending(); }) && a.pane()->tasks().isEmpty() && a.savedCount() == 2 &&
                a.historyCount() == 2 && a.toast() == "Download failed",
            "Failed pending fetch fabricated history/callback or lost native failure feedback");
    std::cout << "[ok] actual Downloads pending separate rows/unknown busy/search/native menu mouse Cancel/ordinary "
                 "coalescing/canceled late body-new request identity/original bytes/no duplicate/no false "
                 "history-callback/selected existing output preserved/independent SaveAs/stale owner; transport "
                 "abort-stream-full queue pending\n";
}
} // namespace telegram_like::client::app_desktop
