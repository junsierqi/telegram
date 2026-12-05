#include "app_desktop/tests/local_download_smoke.h"
#include "app_desktop/bubble_list_view.h"
#include <QMouseEvent>
#include <QPainter>
#include <QStyleOptionViewItem>
#include "app_desktop/preview_backend.h"
#include "app_desktop/desktop_chat_store.h"
#include "downloads/download_preferences.h"
#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>
#include <array>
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
bool wait(const std::function<bool()>& test) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 6000) {
        settle();
        if (test()) {
            return true;
        }
        QThread::msleep(5);
    }
    return test();
}
QByteArray read(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Local downloaded file missing");
    return file.readAll();
}
QAbstractButton* action(QDialog* page, const QString& text) {
    require(page && page->objectName() == "fileOpenWarningModal", "Actual downloaded-file warning missing");
    for (auto* button : page->findChildren<QAbstractButton*>()) {
        if (button->text() == text) {
            return button;
        }
    }
    throw std::runtime_error("Actual file warning button missing");
}
} // namespace
void run_local_download_smoke(const std::shared_ptr<backend::ChatBackend>& backend, const DesktopChatStore& store,
                              const LocalDownloadSmokeActions& a) {
    namespace policy = downloads;
    require(backend && is_preview_backend(*backend) && store.selected_conversation() && !a.output.isEmpty(),
            "Local reuse needs explicit isolated preview/output");
    QTemporaryDir root(QDir(a.output).filePath("local-reuse-XXXXXX"));
    require(root.isValid(), "Local reuse artifact root failed");
    const QDir dir(root.path());
    QSettings settings;
    struct Value {
        QString key;
        bool exists;
        QVariant value;
    };
    std::array<Value, 5> before;
    int i = 0;
    for (auto key : {policy::ask_path_key, policy::directory_mode_key, policy::custom_directory_key,
                     policy::trusted_extensions_key, policy::ip_reveal_warning_key}) {
        before[i++] = {key, settings.contains(key), settings.value(key)};
    }
    const auto peer = store.selected_conversation_id();
    const auto restore = qScopeGuard([&] {
        a.restoreOwner();
        a.close();
        (void)preview_set_sharing_disabled(*backend, peer, false);
        a.setPicker({});
        a.setOpen({});
        a.setLocations({}, {});
        for (const auto& value : before) {
            if (value.exists) {
                settings.setValue(value.key, value.value);
            } else {
                settings.remove(value.key);
            }
        }
        settings.sync();
    });
    a.setIndex(dir.filePath("index.json"));
    a.setLocations(dir.filePath("downloads"), dir.filePath("temp"));
    require(policy::set_ask_path(settings, false) && policy::set_directory(settings, policy::DirectoryMode::System) &&
                policy::set_file_open_preferences(settings, {}),
            "Local reuse preferences failed");
    int prompts = 0, opens = 0;
    QString chosen, opened;
    policy::FileOpenAction intent{};
    bool openSuccess = true;
    a.setPicker([&](QString) {
        ++prompts;
        return chosen;
    });
    a.setOpen([&](auto operation, QString path) {
        ++opens;
        intent = operation;
        opened = path;
        return openSuccess;
    });
    const QByteArray bytes("local original\0bytes", 20);
    const auto seed = [&](QString name) {
        const auto result =
            backend->send_attachment(peer, "local reuse fixture", name.toStdString(), "application/octet-stream",
                                     std::string(bytes.constData(), bytes.size()));
        require(result.ok, "Local download seed failed");
        a.refresh();
        return result;
    };
    const auto click = [&](const auto& value) { a.click(QString::fromStdString(value.message_id)); };
    const auto local = [&](const auto& value) { return a.lookup(QString::fromStdString(value.attachment_id)); };
    const auto download = [&](const auto& value) {
        click(value);
        require(wait([&] { return !a.pending() && local(value).has_value(); }),
                "Actual bubble fetch/write/index did not finish");
        require(read(local(value)->path) == bytes, "Local index points to altered payload");
    };
    const auto document = seed("reusable.txt");
    download(document);
    const auto original = local(document)->path;
    require(prompts == 0 && opens == 0 && QFileInfo::exists(dir.filePath("index.json")),
            "First download launched or did not persist");
    a.reload();
    click(document);
    require(wait([&] { return opens == 1; }) && opened == original && intent == policy::FileOpenAction::Open &&
                !a.pending(),
            "Persisted ordinary bubble did not reuse file");
    require(!QFileInfo::exists(dir.filePath("downloads/reusable (2).txt")), "Cached open created duplicate download");
    require(policy::set_ask_path(settings, true), "Ask reuse preference failed");
    click(document);
    require(wait([&] { return opens == 2; }) && prompts == 0, "Valid local open incorrectly asks for save path");
    chosen = dir.filePath("explicit.txt");
    a.saveAs(QString::fromStdString(document.attachment_id));
    require(wait([&] { return !a.pending() && local(document) && local(document)->path == chosen; }) && prompts == 1 &&
                read(chosen) == bytes,
            "Explicit SaveAs failed to write/index another copy");
    require(QFile::remove(chosen), "Latest-copy deletion fixture failed");
    click(document);
    require(wait([&] { return opens == 3; }) && opened == original,
            "Missing latest copy did not fall back to older valid copy");
    require(QFile::remove(original) && policy::set_ask_path(settings, false), "Missing-copy fixture failed");
    download(document);
    require(opens == 3 && local(document)->path == original, "Missing all copies did not download again");
    const auto old = *local(document);
    {
        QFile file(original);
        require(file.open(QIODevice::ReadWrite) &&
                    file.setFileTime(QFileInfo(original).lastModified().addSecs(4), QFileDevice::FileModificationTime),
                "Modified-file fixture failed");
    }
    require(!policy::LocalDownloadIndex::valid(old), "Modified-file fixture did not invalidate source fingerprint");
    download(document);
    const auto replacement = local(document)->path;
    require(replacement != original && opens == 3 && read(original) == bytes,
            "Changed local file was opened or overwritten");
    // Cached opens are queued. Session, file and content protection are checked
    // again immediately before crossing the native execution boundary.
    click(document);
    a.invalidate();
    settle();
    require(opens == 3, "Queued old-account file was opened");
    a.restoreOwner();
    click(document);
    require(preview_set_sharing_disabled(*backend, peer, true).ok, "Queued protection fixture failed");
    settle();
    require(opens == 3, "Queued file ignored content protection");
    require(preview_set_sharing_disabled(*backend, peer, false).ok, "Protection restore failed");
    click(document);
    {
        QFile file(replacement);
        require(file.open(QIODevice::Append), "Queued file mutation fixture failed");
        file.write("changed");
    }
    settle();
    require(opens == 3, "Queued changed file was opened");
    download(document);
    openSuccess = false;
    click(document);
    require(wait([&] { return opens == 4; }) && a.toast() == "Could not open this file.",
            "Native operation failure not reported");
    openSuccess = true;
    const auto executable = seed("never-run.exe");
    download(executable);
    click(executable);
    auto* warning = a.active();
    action(warning, "Cancel")->click();
    settle();
    require(opens == 4, "Cancelled executable warning ran file");
    click(executable);
    warning = a.active();
    auto* remember = warning->findChild<QCheckBox*>("fileOpenRemember");
    require(remember, "Executable remember checkbox missing");
    remember->setChecked(true);
    a.invalidate();
    action(warning, "Run")->click();
    settle();
    require(opens == 4 && policy::read_file_open_preferences(settings) == policy::FileOpenPreferences{},
            "Stale executable warning ran or remembered");
    a.restoreOwner();
    click(executable);
    warning = a.active();
    remember = warning->findChild<QCheckBox*>("fileOpenRemember");
    remember->setChecked(true);
    require(preview_set_sharing_disabled(*backend, peer, true).ok, "Warning protection fixture failed");
    action(warning, "Run")->click();
    settle();
    require(opens == 4 && policy::read_file_open_preferences(settings) == policy::FileOpenPreferences{},
            "Protected warning remembered or opened");
    require(preview_set_sharing_disabled(*backend, peer, false).ok, "Warning protection restore failed");
    click(executable);
    warning = a.active();
    require(warning && warning->grab().save(QDir(a.output).filePath("downloaded-file-warning-runtime.png")),
            "Actual downloaded executable warning capture failed");
    action(warning, "Run")->click();
    require(wait([&] { return opens == 5; }) && intent == policy::FileOpenAction::Open &&
                opened.endsWith("never-run.exe"),
            "Actual confirmed executable intent not dispatched");
    const auto extensionless = seed("extensionless");
    download(extensionless);
    click(extensionless);
    require(wait([&] { return opens == 6; }) && intent == policy::FileOpenAction::ChooseApplication,
            "Actual extensionless document did not choose application");
    a.setOpen({});
    click(extensionless);
    settle();
    require(opens == 6 && a.toast() == "File opening is unavailable in this preview.",
            "Preview default did not suppress native execution");
    require(prompts == 1, "Local reuse unexpectedly opened a save picker");
    // Exercise the real viewport and painter; the earlier compatibility cases remain unchanged.
    require(a.view && a.view->isVisible(), "Actual document availability view missing");
    const auto card = seed("loaded-card.txt");
    const auto row = [&](BubbleMessageModel* model, const QString& id) {
        for (int i = 0; i < model->rowCount(); ++i) {
            if (model->index(i, 0).data(BubbleMessageModel::MessageIdRole).toString() == id) {
                return model->index(i, 0);
            }
        }
        return QModelIndex();
    };
    const auto id = QString::fromStdString(card.message_id);
    auto* model = dynamic_cast<BubbleMessageModel*>(a.view->model());
    require(model, "Actual document availability model missing");
    const auto loaded = [&] {
        const auto index = row(model, id);
        return index.isValid() && index.data(BubbleMessageModel::DocumentAvailableRole).toBool();
    };
    const auto clickCard = [&] {
        auto index = row(model, id);
        require(index.isValid(), "Actual document card row missing");
        a.view->scrollTo(index, QAbstractItemView::PositionAtCenter);
        settle();
        index = row(model, id);
        QStyleOptionViewItem option;
        option.widget = a.view;
        option.rect = a.view->visualRect(index);
        auto* delegate = dynamic_cast<BubbleDelegate*>(a.view->itemDelegate());
        require(delegate, "Actual document card delegate missing");
        const auto rect = delegate->attachmentCardRect(option, index);
        const auto point = rect.center();
        require(!rect.isEmpty() && a.view->viewport()->rect().contains(point),
                "Actual document card hit outside viewport");
        const QPointF global(a.view->viewport()->mapToGlobal(point));
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), global, Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier);
        QApplication::sendEvent(a.view->viewport(), &press);
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), global, Qt::LeftButton, Qt::NoButton,
                            Qt::NoModifier);
        QApplication::sendEvent(a.view->viewport(), &release);
    };
    const auto raster = [&] {
        const auto index = row(model, id);
        require(index.isValid(), "Document raster row missing");
        QStyleOptionViewItem option;
        option.widget = a.view;
        option.rect = QRect(0, 0, a.view->viewport()->width(), a.view->sizeHintForRow(index.row()));
        QImage image(option.rect.size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        a.view->itemDelegate()->paint(&painter, option, index);
        painter.end();
        return image;
    };
    require(!loaded(), "Undownloaded document falsely available");
    const auto beforeIcon = raster();
    require(beforeIcon.save(QDir(a.output).filePath("document-card-download-runtime.png")),
            "Document before capture failed");
    int realOpens = 0;
    QString realPath;
    a.setOpen([&](auto operation, QString path) {
        require(operation == policy::FileOpenAction::Open, "Real document click changed open intent");
        ++realOpens;
        realPath = path;
        return true;
    });
    clickCard();
    require(wait([&] { return !a.pending() && local(card).has_value() && loaded(); }),
            "Actual viewport download did not publish available state");
    require(realOpens == 0 && read(local(card)->path) == bytes, "First viewport download launched or altered file");
    const auto afterIcon = raster();
    require(beforeIcon != afterIcon, "Loaded document retained download glyph");
    require(afterIcon.save(QDir(a.output).filePath("document-card-loaded-runtime.png")),
            "Document loaded capture failed");
    a.reload();
    require(loaded(), "Persisted valid document lost loaded state");
    clickCard();
    require(wait([&] { return realOpens == 1; }) && realPath == local(card)->path && !a.pending(),
            "Actual loaded viewport did not open original file");
    const auto saved = local(card)->path;
    require(QFile::remove(saved), "Owned missing-file fixture failed");
    a.refresh();
    require(!loaded(), "Missing document retained loaded state");
    clickCard();
    require(wait([&] { return !a.pending() && local(card).has_value() && loaded(); }) && realOpens == 1,
            "Missing document did not redownload through viewport");
    {
        QFile changed(local(card)->path);
        require(changed.open(QIODevice::Append) && changed.write("changed") == 7, "Owned modified-file fixture failed");
    }
    a.refresh();
    require(!loaded(), "Modified document retained loaded state");
    clickCard();
    require(wait([&] { return !a.pending() && local(card).has_value() && loaded(); }) && realOpens == 1,
            "Modified document did not redownload through viewport");
    require(read(local(card)->path) == bytes, "Redownloaded document payload changed");
    // Projection is local to this model identity/peer and never saved in ChatStore.
    auto copied = store;
    BubbleMessageModel isolated;
    isolated.setData(&copied, store.current_user_id());
    isolated.set_document_availability({QString::fromStdString(card.attachment_id)});
    require(row(&isolated, id).data(BubbleMessageModel::DocumentAvailableRole).toBool(),
            "Independent document projection fixture failed");
    isolated.setData(&copied, "another-actor");
    require(!row(&isolated, id).data(BubbleMessageModel::DocumentAvailableRole).toBool(),
            "Document projection leaked across actors");
    isolated.setData(&copied, store.current_user_id());
    isolated.set_document_availability({QString::fromStdString(card.attachment_id)});
    copied.set_account_scope("other-local-scope");
    copied.set_current_user(store.current_user_id());
    copied.apply_sync(backend->conversation_sync());
    copied.set_selected_conversation(peer);
    isolated.setData(&copied, store.current_user_id());
    require(row(&isolated, id).isValid(), "Same attachment missing in new-scope fixture");
    require(!row(&isolated, id).data(BubbleMessageModel::DocumentAvailableRole).toBool(),
            "Document projection leaked across account scopes");
    copied = store;
    isolated.setData(&copied, store.current_user_id());
    isolated.set_document_availability({QString::fromStdString(card.attachment_id)});
    copied.set_selected_conversation("missing-local-peer");
    isolated.setData(&copied, store.current_user_id());
    copied.set_selected_conversation(peer);
    isolated.setData(&copied, store.current_user_id());
    require(!row(&isolated, id).data(BubbleMessageModel::DocumentAvailableRole).toBool(),
            "Document projection leaked across peers");
    // Both worker completions remain queued until these two requests return.
    const auto overlap = seed("overlap.txt");
    click(overlap);
    click(overlap);
    require(wait([&] { return !a.pending() && local(overlap).has_value(); }),
            "Overlapping ordinary download did not finish");
    const auto overlapPath = local(overlap)->path;
    require(QFileInfo(overlapPath).fileName() == "overlap.txt" &&
                !QFileInfo::exists(QDir(QFileInfo(overlapPath).absolutePath()).filePath("overlap (2).txt")),
            "Overlapping ordinary requests wrote duplicate files");
    require(read(overlapPath) == bytes, "Coalesced download altered original payload");
    require(QFile::remove(overlapPath), "Completed retry owned file removal failed");
    a.refresh();
    click(overlap);
    require(wait([&] { return !a.pending() && local(overlap).has_value(); }) && read(local(overlap)->path) == bytes,
            "Completed request suppressed later redownload");
    const auto one = seed("independent-one.txt"), two = seed("independent-two.txt");
    click(one);
    click(two);
    require(wait([&] { return !a.pending() && local(one).has_value() && local(two).has_value(); }) &&
                read(local(one)->path) == bytes && read(local(two)->path) == bytes,
            "Different attachments were coalesced");
    const auto retry = seed("retry-after-write-error.txt");
    const auto blocker = dir.filePath("blocked-download-root");
    {
        QFile file(blocker);
        require(file.open(QIODevice::WriteOnly) && file.write("owned blocker") == 13,
                "Write-error blocker fixture failed");
    }
    a.setLocations(blocker, dir.filePath("temp"));
    click(retry);
    require(wait([&] { return !a.pending(); }) && !local(retry), "Failed ordinary write became completed");
    a.setLocations(dir.filePath("downloads"), dir.filePath("temp"));
    click(retry);
    require(wait([&] { return !a.pending() && local(retry).has_value(); }) && read(local(retry)->path) == bytes,
            "Failed request blocked later successful retry");
    const auto explicitOne = dir.filePath("explicit-overlap-one.txt"),
               explicitTwo = dir.filePath("explicit-overlap-two.txt");
    int explicitPicks = 0;
    a.setPicker([&](QString) { return explicitPicks++ == 0 ? explicitOne : explicitTwo; });
    a.saveAs(QString::fromStdString(overlap.attachment_id));
    a.saveAs(QString::fromStdString(overlap.attachment_id));
    require(wait([&] { return !a.pending() && QFileInfo::exists(explicitOne) && QFileInfo::exists(explicitTwo); }) &&
                explicitPicks == 2 && read(explicitOne) == bytes && read(explicitTwo) == bytes,
            "Explicit concurrent SaveAs outputs were coalesced");
    std::cout << "[ok] actual ordinary download overlap coalesced/original bytes/completed-failed retry/different "
                 "attachment independent/explicit concurrent SaveAs distinct; native queue-cancel-stream pending\n";
    a.setOpen({});
    std::cout << "[ok] actual viewport ordinary-document download/loaded glyph/index reopen/missing-modified "
                 "redownload/original bytes/account-actor-peer isolation; device-local projection, no transfer "
                 "progress claim\n";
    std::cout << "[ok] actual document bubble persistent local index/reopen/reuse/no duplicate/multiple-copy "
                 "fallback/missing-modified redownload/explicit SaveAs/queued file-owner-CSP guards/native warning "
                 "Cancel-stale-protected/no remember/confirmed intent/extensionless OpenWith/failure; nonlaunching "
                 "artifact fixture, manager-durable-temp-physical-service-mobile pending\n";
}
} // namespace telegram_like::client::app_desktop
