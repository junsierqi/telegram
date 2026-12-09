#include "app_desktop/tests/download_history_smoke.h"
#include "app_desktop/downloads/native_downloads_pane.h"
#include "app_desktop/preview_backend.h"
#include "app_desktop/desktop_chat_store.h"
#include "app_desktop/bubble_list_view.h"
#include "downloads/download_preferences.h"
#include "downloads/download_storage.h"
#include <QAbstractButton>
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPointer>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <array>
#include <algorithm>
#include <QAction>
#include <QCheckBox>
#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}
void settle() {
    qApp->processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}
bool wait(const std::function<bool()>& condition) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 7000) {
        settle();
        if (condition()) {
            return true;
        }
        QThread::msleep(5);
    }
    return condition();
}
QByteArray read(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "History file missing");
    return file.readAll();
}
void key(QWidget* target, int value, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    QKeyEvent press(QEvent::KeyPress, value, modifiers);
    QApplication::sendEvent(target, &press);
}
void click(QWidget* target, QPoint point, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    const QPointF local(point), global(target->mapToGlobal(point));
    QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, modifiers),
        release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton, modifiers);
    QApplication::sendEvent(target, &press);
    QApplication::sendEvent(target, &release);
}
QAbstractButton* button(QWidget* page, const char* name) {
    auto* result = page ? page->findChild<QAbstractButton*>(name) : nullptr;
    require(result, "Actual download history button missing");
    return result;
}
QAbstractButton* labelled(QDialog* page, const QString& label) {
    require(page, "Actual download confirmation missing");
    for (auto* result : page->findChildren<QAbstractButton*>()) {
        if (result->text() == label) {
            return result;
        }
    }
    throw std::runtime_error("Download confirmation label missing");
}
QMenu* menu() {
    auto* result = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    require(result, "Actual download history native menu missing");
    return result;
}
void choose(const QString& label) {
    auto* popup = menu();
    QPointer<QAction> selected;
    for (auto* action : popup->actions()) {
        if (action->text() == label) {
            selected = action;
        }
    }
    require(selected, "Source download menu action missing");
    popup->hide();
    selected->trigger();
    settle();
}
} // namespace
void run_download_history_smoke(const std::shared_ptr<backend::ChatBackend>& backend, const DesktopChatStore& store,
                                const DownloadHistorySmokeActions& a) {
    namespace policy = downloads;
    require(backend && is_preview_backend(*backend) && store.selected_conversation() && !a.output.isEmpty(),
            "History native smoke needs isolated preview/output");
    QTemporaryDir root(QDir(a.output).filePath("history-native-XXXXXX"));
    require(root.isValid(), "History native artifact root missing");
    const QDir dir(root.path());
    const auto indexPath = dir.filePath("meta/index.json");
    QSettings settings;
    struct Value {
        QString key;
        bool exists;
        QVariant value;
    };
    std::array<Value, 5> values;
    int cursor = 0;
    for (auto name : {policy::ask_path_key, policy::directory_mode_key, policy::custom_directory_key,
                      policy::trusted_extensions_key, policy::ip_reveal_warning_key}) {
        values[cursor++] = {name, settings.contains(name), settings.value(name)};
    }
    const auto cleanup = qScopeGuard([&] {
        a.restoreOwner();
        a.close();
        a.setPicker({});
        a.setOpen({});
        a.setFolder({});
        a.setLocations({}, {});
        for (const auto& value : values) {
            if (value.exists) {
                settings.setValue(value.key, value.value);
            } else {
                settings.remove(value.key);
            }
        }
        settings.sync();
    });
    require(policy::set_ask_path(settings, false) && policy::set_directory(settings, policy::DirectoryMode::System) &&
                policy::set_file_open_preferences(settings, {}),
            "History preference fixture failed");
    a.setIndex(indexPath);
    a.setLocations(dir.filePath("downloads"), dir.filePath("temp"));
    int opens = 0, folders = 0, pickers = 0;
    QString chosen, opened, folder;
    a.setPicker([&](QString) {
        ++pickers;
        return chosen;
    });
    a.setOpen([&](auto, QString path) {
        ++opens;
        opened = path;
        return true;
    });
    a.setFolder([&](QString path) {
        ++folders;
        folder = path;
        return true;
    });
    const auto pane = [&] {
        auto* result = a.pane();
        require(result && a.active() && a.active()->objectName() == "downloadsManagerModal",
                "Actual Downloads page missing");
        return result;
    };
    const auto open = [&] {
        a.manager();
        settle();
        return pane();
    };
    const auto capture = [&](const char* name) {
        require(pane()->grab().save(QDir(a.output).filePath(name)), "Downloads page screenshot failed");
    };
    a.advanced();
    auto* entry = a.active()->findChild<QAbstractButton*>("advancedDownloads");
    require(entry, "Source Advanced Downloads entry missing");
    entry->click();
    settle();
    require(pane()->rows().isEmpty() && pane()->property("downloadHistoryVisibleCount").toInt() == 0,
            "Initial completed history not empty");
    capture("download-history-empty-runtime.png");
    button(pane(), "downloadHistoryMore")->click();
    choose("Delete All Files");
    labelled(a.active(), "Cancel")->click();
    settle();
    a.close();
    a.search();
    auto* searchInput = a.active()->findChild<QLineEdit*>("settingsSearchInput");
    require(searchInput, "Actual settings search input missing");
    searchInput->setText("downloads");
    settle();
    auto* results = a.active()->findChild<QListWidget*>("settingsSearchResults");
    QListWidgetItem* route = nullptr;
    for (int i = 0; i < results->count(); ++i) {
        if (results->item(i)->data(Qt::UserRole).toString() == "advanced/downloads") {
            route = results->item(i);
        }
    }
    require(route, "Source downloads search route missing");
    results->itemActivated(route);
    settle();
    pane();
    const auto peer = store.selected_conversation_id();
    const QByteArray bytes("history original\0payload", 24);
    const auto seed = [&](QString name) {
        const auto sent =
            backend->send_attachment(peer, "download history fixture", name.toStdString(), "application/octet-stream",
                                     std::string(bytes.constData(), bytes.size()));
        require(sent.ok, "History attachment fixture failed");
        a.refresh();
        return sent;
    };
    const auto document = seed(QStringLiteral("r\u00e9sum\u00e9 report.txt"));
    a.ordinary(QString::fromStdString(document.message_id));
    require(wait([&] { return !a.pending() && pane()->rows().size() == 1; }),
            "Real bubble download did not reach manager");
    auto row = pane()->rows().front();
    const auto original = row.file.latest.path;
    const auto id = row.file.id;
    require(row.file.latest.key.origin == policy::LocalDownloadOrigin::Attachment &&
                row.file.latest.details.message_id == QString::fromStdString(document.message_id) &&
                row.file.latest.details.started_ms > 0 && row.can_show_chat && row.can_forward &&
                read(original) == bytes,
            "History source metadata or bytes incorrect");
    chosen = dir.filePath("renamed-copy.txt");
    a.saveAs(QString::fromStdString(document.attachment_id), QString::fromStdString(document.message_id));
    require(wait([&] { return !a.pending() && pane()->rows().front().file.copies.size() == 2; }),
            "Explicit second copy did not group by source message");
    row = pane()->rows().front();
    require(pane()->rows().size() == 1 && pickers == 1 && read(chosen) == bytes,
            "History duplicated row or changed selected bytes");
    auto* list = pane()->findChild<QListWidget*>("downloadHistoryList");
    require(list && list->count() == 1, "Actual Downloads list missing");
    click(list->viewport(), QPoint(120, 20));
    require(wait([&] { return opens == 1; }) && opened == chosen, "Actual history row did not open latest local copy");
    pane()->contextRequested(id, list->viewport()->mapToGlobal(QPoint(120, 20)));
    auto* popup = menu();
    const auto menuActions = popup->actions();
    require(std::none_of(menuActions.begin(), menuActions.end(),
                         [](const auto* action) { return action->text().contains("Save As"); }),
            "Invented SaveAs leaked into source Downloads menu");
    choose("Show in Folder");
    require(wait([&] { return folders == 1; }) && folder == chosen, "Source Show in Folder did not use recorded path");
    a.setOpen({});
    click(list->viewport(), QPoint(120, 20));
    settle();
    require(opens == 1 && a.toast() == "File opening is unavailable in this preview.",
            "Downloads preview default executed a file");
    a.setOpen([&](auto, QString path) {
        ++opens;
        opened = path;
        return true;
    });
    a.setFolder({});
    pane()->contextRequested(id, list->viewport()->mapToGlobal(QPoint(120, 20)));
    choose("Show in Folder");
    settle();
    require(folders == 1 && a.toast() == "Folder opening is unavailable in this preview.",
            "Downloads preview default launched folder");
    a.setFolder([&](QString path) {
        ++folders;
        folder = path;
        return false;
    });
    pane()->contextRequested(id, list->viewport()->mapToGlobal(QPoint(120, 20)));
    choose("Show in Folder");
    settle();
    require(folders == 2 && a.toast() == "Could not open this folder.", "Native folder failure not reported");
    a.setFolder([&](QString path) {
        ++folders;
        folder = path;
        return true;
    });
    QWidget* top = pane();
    while (top->parentWidget()) {
        top = top->parentWidget();
    }
    QPointer<BubbleListView> messages = top->findChild<BubbleListView*>("chatMessages");
    require(messages, "Main chat view missing from history navigation fixture");
    pane()->contextRequested(id, list->viewport()->mapToGlobal(QPoint(120, 20)));
    choose("Show in Chat");
    require(!a.pane() && store.selected_conversation_id() == peer,
            "Source Show in Chat did not close manager/navigate source");
    bool focused = false;
    for (int i = 0; i < messages->model()->rowCount(); ++i) {
        const auto index = messages->model()->index(i, 0);
        if (index.data(BubbleMessageModel::MessageIdRole).toString() == QString::fromStdString(document.message_id)) {
            focused = index.data(BubbleMessageModel::FocusedRole).toBool();
        }
    }
    QJsonArray view_diagnostics;
    for (auto* view : top->findChildren<BubbleListView*>()) {
        QJsonArray focused_rows;
        int target_row = -1;
        for (int row = 0; row < view->model()->rowCount(); ++row) {
            const auto index = view->model()->index(row, 0);
            const auto message = index.data(BubbleMessageModel::MessageIdRole).toString();
            if (message == QString::fromStdString(document.message_id)) {
                target_row = row;
            }
            if (index.data(BubbleMessageModel::FocusedRole).toBool()) {
                focused_rows.push_back(message);
            }
        }
        view_diagnostics.push_back(QJsonObject{{"chosen", view == messages}, {"visible", view->isVisible()},
            {"name", view->objectName()}, {"row_count", view->model()->rowCount()},
            {"target_row", target_row}, {"focused_rows", focused_rows}});
    }
    QJsonArray searches;
    for (auto* field : top->findChildren<QLineEdit*>()) {
        if (field->placeholderText() == "Search in this chat") {
            searches.push_back(QJsonObject{{"visible", field->isVisible()}, {"query", field->text()}});
        }
    }
    QFile focus_diagnostic(QDir(a.output).filePath("download-source-focus-diagnostic.json"));
    require(focus_diagnostic.open(QIODevice::WriteOnly), "Source focus diagnostic file unavailable");
    focus_diagnostic.write(QJsonDocument(QJsonObject{{"target", QString::fromStdString(document.message_id)},
        {"views", view_diagnostics}, {"searches", searches}}).toJson());
    focus_diagnostic.close();
    if (!focused) {
        top->grab().save(QDir(a.output).filePath("download-source-focus-failure.png"));
    }
    require(focused, "Show in Chat did not focus exact source message");
    const auto target = QString::fromStdString(document.message_id);
    const auto has_focus = [](BubbleListView* view, const QString& message) {
        for (int row = 0; row < view->model()->rowCount(); ++row) {
            const auto index = view->model()->index(row, 0);
            if (index.data(BubbleMessageModel::MessageIdRole).toString() == message) {
                return index.data(BubbleMessageModel::FocusedRole).toBool();
            }
        }
        return false;
    };
    a.refresh();
    settle();
    require(messages && has_focus(messages, target), "Ordinary Root sync/render erased navigation focus");
    require(messages->grab().save(QDir(a.output).filePath("download-source-focus-runtime.png")),
            "Actual download source focus capture failed");
    require(wait([&] { return !messages || !has_focus(messages, target); }),
            "Navigation highlight outlived its original timer");
    require(messages, "Source view retired during owned navigation check");

    // Additional component-only lifecycle inputs do not impersonate Root account switching.
    auto focus_store = store;
    BubbleListView focus_view;
    focus_view.setStore(&focus_store, focus_store.current_user_id());
    require(focus_view.focusMessage(target), "Scoped navigation lifecycle target missing");
    focus_view.setSearchHighlight({}, {});
    focus_view.setStore(&focus_store, focus_store.current_user_id());
    focus_view.setSearchHighlight({}, {});
    require(has_focus(&focus_view, target), "Empty current-owner projection cleared temporary focus");
    focus_view.setSearchHighlight("resume", target);
    bool old_timer_elapsed = false;
    QTimer::singleShot(1650, &focus_view, [&] { old_timer_elapsed = true; });
    require(wait([&] { return old_timer_elapsed; }) && has_focus(&focus_view, target),
            "Superseded navigation timer cleared an explicit search target");
    focus_view.setSearchHighlight({}, {});
    require(!has_focus(&focus_view, target), "Explicit search could not clear after navigation retirement");
    require(focus_view.focusMessage(target), "Scope retirement fixture target missing");
    focus_store.set_account_scope(focus_store.account_scope() + "-retired");
    focus_store.set_current_user(store.current_user_id());
    focus_store.apply_sync(backend->conversation_sync());
    focus_store.set_selected_conversation(peer);
    focus_view.setStore(&focus_store, focus_store.current_user_id());
    bool target_present = false;
    for (int row = 0; row < focus_view.model()->rowCount(); ++row) {
        target_present |= focus_view.messageIdAtRow(row) == target;
    }
    require(target_present && !has_focus(&focus_view, target),
            "Account scope change retained old navigation target or lost fixture row");
    std::string other_peer;
    for (const auto& conversation : focus_store.conversations()) {
        if (conversation.conversation_id != peer) {
            other_peer = conversation.conversation_id;
            break;
        }
    }
    require(!other_peer.empty() && focus_view.focusMessage(target), "Peer retirement fixture incomplete");
    focus_store.set_selected_conversation(other_peer);
    focus_view.setStore(&focus_store, focus_store.current_user_id());
    focus_store.set_selected_conversation(peer);
    focus_view.setStore(&focus_store, focus_store.current_user_id());
    require(!has_focus(&focus_view, target), "Returning to a peer resurrected its retired navigation target");
    std::cout << "[ok] actual download source focus survives Root sync/render and expires; "
                 "component-only empty projection/search precedence/old timer/scope retirement\n";
    open();
    list = pane()->findChild<QListWidget*>("downloadHistoryList");
    button(pane(), "downloadHistorySearchButton")->click();
    auto* query = pane()->findChild<QLineEdit*>("downloadHistorySearch");
    query->setText("resume re");
    settle();
    require(pane()->property("downloadHistoryVisibleCount").toInt() == 1, "Source accent-prefix manager search failed");
    query->setText("port");
    settle();
    require(pane()->property("downloadHistoryVisibleCount").toInt() == 0,
            "Downloads incorrectly uses substring search");
    query->setText("rename");
    settle();
    require(pane()->property("downloadHistoryVisibleCount").toInt() == 1, "Actual saved filename not searchable");
    key(query, Qt::Key_Escape);
    settle();
    capture("download-history-list-runtime.png");
    pane()->contextRequested(id, list->viewport()->mapToGlobal(QPoint(120, 20)));
    choose("Forward");
    require(a.active() && a.active()->objectName() == "forwardRecipientModal",
            "Downloads Forward did not reuse actual recipient chooser");
    a.active()->reject();
    settle();
    pane();
    pane()->contextRequested(id, list->viewport()->mapToGlobal(QPoint(120, 20)));
    choose("Select");
    require(pane()->selectedIds() == QStringList{id} && button(pane(), "downloadHistoryDelete")->isVisible(),
            "Source context Select did not update header");
    capture("download-history-selection-runtime.png");
    key(list, Qt::Key_Escape);
    require(pane()->selectedIds().isEmpty(), "Selection Escape closed page or retained selection");
    QImage image(48, 32, QImage::Format_ARGB32_Premultiplied);
    image.fill(QColor(80, 120, 200, 130));
    auto* viewer = a.profile(image);
    require(viewer, "Actual local profile viewer missing");
    button(viewer, "viewerSave")->click();
    viewer->close();
    settle();
    require(pane()->rows().size() == 2, "Actual loaded profile export not recorded");
    // Keep a stable copied list while inspecting iterators.
    const auto withProfile = pane()->rows();
    const auto local = std::find_if(withProfile.begin(), withProfile.end(), [](const auto& value) {
        return value.file.latest.key.origin == policy::LocalDownloadOrigin::GeneratedFile;
    });
    require(local != withProfile.end(), "Generated profile origin missing");
    require(!local->can_show_chat && !local->can_forward && local->file.latest.details.message_id.isEmpty(),
            "Generated profile navigation/provenance incorrect"); // Compare every stored 8-bit ARGB pixel; QColor
                                                                  // equality also compares
    // higher-precision unpremultiplication values that PNG does not encode.
    require(QImage(local->file.latest.path).convertToFormat(QImage::Format_ARGB32) ==
                image.convertToFormat(QImage::Format_ARGB32),
            "Generated profile saved pixels changed");
    pane()->contextRequested(local->file.id, list->viewport()->mapToGlobal(QPoint(120, 20)));
    popup = menu();
    for (auto* action : popup->actions()) {
        require(action->text() != "Forward" && action->text() != "Show in Chat",
                "Generated file acquired fake server navigation");
    }
    popup->hide();
    settle();
    const auto messagesBefore = backend->conversation_sync().conversations;
    pane()->select(id);
    button(pane(), "downloadHistoryDelete")->click();
    require(a.active()->objectName() == "downloadHistoryDeleteModal", "Selected disk deletion did not confirm");
    labelled(a.active(), "Cancel")->click();
    settle();
    require(QFileInfo::exists(original) && QFileInfo::exists(chosen), "Cancel deleted local copies");
    button(pane(), "downloadHistoryDelete")->click();
    a.invalidate();
    labelled(a.active(), "Delete")->click();
    settle();
    require(QFileInfo::exists(original) && QFileInfo::exists(chosen), "Stale disk confirmation deleted files");
    a.restoreOwner();
    // Failed atomic metadata commit must precede and prevent every file unlink.
    const auto backup = dir.filePath("index-backup.json");
    require(QFile::rename(indexPath, backup) && QDir().rmdir(dir.filePath("meta")),
            "Native metadata failure fixture failed");
    {
        QFile block(dir.filePath("meta"));
        require(block.open(QIODevice::WriteOnly), "Native index blocker failed");
        block.write("owned blocker");
    }
    button(pane(), "downloadHistoryDelete")->click();
    labelled(a.active(), "Delete")->click();
    settle();
    require(a.active()->objectName() == "downloadHistoryDeleteModal" && QFileInfo::exists(original) &&
                QFileInfo::exists(chosen),
            "Metadata failure deleted payload or closed confirmation");
    require(a.active()->grab().save(QDir(a.output).filePath("download-history-metadata-error-runtime.png")),
            "Metadata error capture failed");
    labelled(a.active(), "Cancel")->click();
    settle();
    require(QFile::remove(dir.filePath("meta")) && QDir().mkpath(dir.filePath("meta")) &&
                QFile::rename(backup, indexPath),
            "Native index restoration failed");
    button(pane(), "downloadHistoryDelete")->click();
    labelled(a.active(), "Delete")->click();
    require(wait([&] { return !a.pending() && !QFileInfo::exists(original) && !QFileInfo::exists(chosen); }),
            "Selected item did not delete all saved copies");
    require(pane()->rows().size() == 1 &&
                pane()->rows().front().file.latest.key.origin == policy::LocalDownloadOrigin::GeneratedFile,
            "Disk deletion removed unrelated generated file");
    const auto after = backend->conversation_sync().conversations;
    require(after.size() == messagesBefore.size(), "Disk deletion changed chats");
    for (std::size_t i = 0; i < after.size(); ++i) {
        require(after[i].messages.size() == messagesBefore[i].messages.size(),
                "Delete from Disk changed message count");
        for (std::size_t j = 0; j < after[i].messages.size(); ++j) {
            require(after[i].messages[j].message_id == messagesBefore[i].messages[j].message_id &&
                        after[i].messages[j].deleted == messagesBefore[i].messages[j].deleted,
                    "Delete from Disk deleted a message");
        }
    }
    a.close();
    a.reload();
    open();
    require(pane()->rows().size() == 1, "Reopen restored deleted local copies");
    // Actual completed-file model and filesystem stress fixture, with explicit
    // local-generated provenance instead of fake backend attachment IDs.
    for (int i = 0; i < 105; ++i) {
        const auto name = QString("bulk-%1.bin").arg(i);
        const auto path = dir.filePath(name);
        require(policy::write_selected(path, QByteArray("bulk-") + QByteArray::number(i)).ok() &&
                    a.generated(path, name),
                "Local selection fixture failed");
    }
    a.refresh();
    open();
    list = pane()->findChild<QListWidget*>("downloadHistoryList");
    key(list, Qt::Key_A, Qt::ControlModifier);
    require(pane()->selectedIds().size() == 100, "Source selection100 bound not enforced");
    key(list, Qt::Key_Escape);
    require(pane()->selectedIds().isEmpty(), "Bulk selection Escape failed");
    const auto foreign = dir.filePath("foreign.bin");
    require(policy::write_selected(foreign, "other account").ok() && a.foreign(foreign),
            "Foreign account cache fixture failed");
    button(pane(), "downloadHistoryMore")->click();
    choose("Delete All Files");
    labelled(a.active(), "Cancel")->click();
    settle();
    require(pane()->rows().size() == 106, "DeleteAll Cancel changed rows");
    button(pane(), "downloadHistoryMore")->click();
    choose("Delete All Files");
    const auto late = dir.filePath("saved-during-confirmation.bin");
    require(policy::write_selected(late, "new local download").ok() && a.generated(late, "late-download"),
            "A download completing during confirmation was not recorded");
    labelled(a.active(), "Delete")->click();
    require(wait([&] { return !a.pending() && pane()->rows().size() == 1; }) && QFileInfo::exists(foreign) &&
                QFileInfo::exists(late) && pane()->rows().front().file.latest.path == late,
            "Delete All did not preserve files outside the confirmation");
    button(pane(), "downloadHistoryMore")->click();
    choose("Delete All Files");
    labelled(a.active(), "Delete")->click();
    require(wait([&] { return !a.pending() && pane()->rows().isEmpty(); }) && !QFileInfo::exists(late),
            "A later confirmation did not remove the remaining fixture");
    for (int i = 0; i < 105; ++i) {
        require(!QFileInfo::exists(dir.filePath(QString("bulk-%1.bin").arg(i))),
                "DeleteAll left a selected file on disk");
    }
    const auto executable = seed("never-run.exe");
    a.ordinary(QString::fromStdString(executable.message_id));
    require(wait([&] { return !a.pending() && pane()->rows().size() == 1; }), "Executable download fixture failed");
    list = pane()->findChild<QListWidget*>("downloadHistoryList");
    click(list->viewport(), QPoint(120, 20));
    require(a.active()->objectName() == "fileOpenWarningModal", "Manager executable bypassed source warning");
    labelled(a.active(), "Cancel")->click();
    settle();
    require(opens == 1, "Cancelled manager warning executed a file");
    click(list->viewport(), QPoint(120, 20));
    auto* remember = a.active()->findChild<QCheckBox*>("fileOpenRemember");
    require(remember, "Manager source remember checkbox missing");
    remember->setChecked(true);
    a.invalidate();
    labelled(a.active(), "Run")->click();
    settle();
    require(opens == 1 && policy::read_file_open_preferences(settings) == policy::FileOpenPreferences{},
            "Stale manager warning opened or remembered");
    a.restoreOwner();
    click(list->viewport(), QPoint(120, 20));
    remember = a.active()->findChild<QCheckBox*>("fileOpenRemember");
    remember->setChecked(true);
    QPointer<QAbstractButton> retainedRun = labelled(a.active(), "Run");
    a.close();
    if (retainedRun) {
        retainedRun->click();
    }
    settle();
    require(opens == 1 && policy::read_file_open_preferences(settings) == policy::FileOpenPreferences{},
            "Closed manager warning opened or remembered");
    open();
    button(pane(), "downloadHistoryMore")->click();
    choose("Delete All Files");
    labelled(a.active(), "Delete")->click();
    require(wait([&] { return !a.pending() && pane()->rows().isEmpty(); }), "Executable fixture cleanup incomplete");
    const auto closedOpen = pane()->openRequested;
    const auto closedDelete = pane()->deleteRequested;
    a.close();
    closedOpen(id);
    closedDelete({id});
    settle();
    require(!a.pending() && opens == 1, "Closed page callback performed a file operation");
    const auto corrupt = dir.filePath("bad-index.json");
    require(policy::write_selected(corrupt, "broken JSON").ok(), "Corrupt history fixture failed");
    a.setIndex(corrupt);
    open();
    auto* error = pane()->findChild<QLabel*>("downloadHistoryError");
    require(error && error->isVisible() && !error->text().isEmpty() && pane()->rows().isEmpty() &&
                QFileInfo::exists(foreign),
            "Unreadable history pretended to be a successful empty load");
    a.close();
    a.setIndex(indexPath);
    require(pickers == 1, "Manager context invented an additional SaveAs picker");
    std::cout << "[ok] actual Advanced Downloads/search/native completed list/empty/source "
                 "prefix/name/search/selection100/keyboard/context no SaveAs/forward chooser Cancel/real "
                 "message-provenance and generated profile pixels/open-folder intents/all-copy disk deletion "
                 "Cancel-stale-failed-metadata/DeleteAll/account/reopen/closed guards/no chat deletion; intercepted "
                 "OS, in-flight/mixed-peer/narrow-layout/service/mobile pending\n";
}
} // namespace telegram_like::client::app_desktop
