#include "app_desktop/tests/download_storage_smoke.h"
#include "app_desktop/preview_backend.h"
#include "app_desktop/desktop_chat_store.h"
#include "downloads/download_preferences.h"
#include "downloads/download_storage.h"
#include <QApplication>
#include <QProgressBar>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>
#include <array>
#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool ok, const char* text) {
    if (!ok) {
        throw std::runtime_error(text);
    }
}
bool wait(const std::function<bool()>& test) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 4000) {
        qApp->processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        if (test()) {
            return true;
        }
        QThread::msleep(5);
    }
    return test();
}
QByteArray read(QString path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Actual downloaded file missing");
    return file.readAll();
}
} // namespace
void run_download_storage_smoke(const std::shared_ptr<backend::ChatBackend>& backend, const DesktopChatStore& store,
                                const DownloadStorageSmokeActions& a) {
    namespace policy = downloads;
    require(backend && is_preview_backend(*backend) && store.selected_conversation() && !a.output.isEmpty(),
            "Actual downloads require isolated preview/output");
    QTemporaryDir root(QDir(a.output).filePath("download-transfer-XXXXXX"));
    require(root.isValid(), "Download smoke root missing");
    QDir dir(root.path());
    QSettings settings;
    struct Value {
        QString key;
        bool present;
        QVariant value;
    };
    std::array<Value, 3> original;
    int index = 0;
    for (auto key : {policy::ask_path_key, policy::directory_mode_key, policy::custom_directory_key}) {
        original[index++] = {key, settings.contains(key), settings.value(key)};
    }
    const auto restore = qScopeGuard([&] {
        a.restoreOwner();
        a.retireTemporary();
        a.setPicker({});
        a.setLocations({}, {});
        for (const auto& v : original) {
            if (v.present) {
                settings.setValue(v.key, v.value);
            } else {
                settings.remove(v.key);
            }
        }
        settings.sync();
    });
    require(policy::set_ask_path(settings, false) && policy::set_directory(settings, policy::DirectoryMode::System),
            "Download defaults fixture failed");
    const QByteArray bytes("native download\0original", 24);
    const auto sent =
        backend->send_attachment(store.selected_conversation_id(), "download fixture", "report.txt",
                                 "application/octet-stream", std::string(bytes.constData(), bytes.size()));
    require(sent.ok && !sent.attachment_id.empty(), "Native download seed failed");
    a.refresh();
    // Exercise each storage destination and duplicate writer independently;
    // completed-file reuse is checked by the separate actual bubble suite.
    int prompts = 0;
    QString chosen;
    a.setLocations(dir.filePath("default"), dir.filePath("owned-temp"));
    a.setPicker([&](QString recommended) {
        ++prompts;
        require(recommended == "report.txt" || recommended.endsWith(".bin"),
                "Save recommendation lost document filename");
        return chosen;
    });
    const auto path = dir.filePath("default/report.txt");
    a.forgetLocal();
    a.ordinary(QString::fromStdString(sent.message_id));
    require(a.progress && a.progress->minimum() == 0 && a.progress->maximum() == 0,
            "Unknown download fabricated a determinate percentage");
    require(wait([&] { return QFileInfo::exists(path); }) && read(path) == bytes && prompts == 0,
            "Actual ordinary bubble download ignored source default path");
    require(a.progress->maximum() == 100 && a.progress->value() == 100,
            "Committed download did not reset busy to completed");
    a.forgetLocal();
    a.ordinary(QString::fromStdString(sent.message_id));
    const auto duplicate = dir.filePath("default/report (2).txt");
    require(wait([&] { return QFileInfo::exists(duplicate); }) && read(path) == bytes && read(duplicate) == bytes,
            "Ordinary download overwrote duplicate");
    const auto custom = dir.filePath("custom");
    require(policy::set_directory(settings, policy::DirectoryMode::Custom, custom), "Custom preference failed");
    a.forgetLocal();
    a.ordinary(QString::fromStdString(sent.message_id));
    require(wait([&] { return QFileInfo::exists(QDir(custom).filePath("report.txt")); }),
            "Actual custom destination not used");
    require(policy::set_directory(settings, policy::DirectoryMode::Temporary), "Temp preference failed");
    a.forgetLocal();
    a.ordinary(QString::fromStdString(sent.message_id));
    const auto temporary = a.temporary();
    require(!temporary.isEmpty() && wait([&] { return QFileInfo::exists(QDir(temporary).filePath("report.txt")); }),
            "Actual account temp destination not used");
    {
        policy::TemporaryDownloads reopened;
        require(reopened.directory(a.owner(), QFileInfo(temporary).dir().absolutePath()) == temporary &&
                    read(QDir(temporary).filePath("report.txt")) == bytes,
                "Actual Temp download did not survive fresh helper reopen");
    }
    require(QFileInfo::exists(QDir(temporary).filePath("report.txt")), "Fresh helper destruction removed account temp");
    require(policy::set_ask_path(settings, true), "Ask preference failed");
    chosen = dir.filePath("asked.txt");
    a.forgetLocal();
    a.ordinary(QString::fromStdString(sent.message_id));
    require(wait([&] { return QFileInfo::exists(chosen); }) && read(chosen) == bytes && prompts == 1,
            "Ask did not use selected target");
    chosen.clear();
    const auto before = a.status();
    a.forgetLocal();
    a.ordinary(QString::fromStdString(sent.message_id));
    qApp->processEvents();
    require(prompts == 2 && a.status() == before, "Cancelled Ask started a transfer");
    require(policy::set_ask_path(settings, false), "Ask restore failed");
    chosen = dir.filePath("save-as.txt");
    {
        QFile target(chosen);
        require(target.open(QIODevice::WriteOnly), "Selected target fixture failed");
        target.write("previous chosen bytes");
    }
    a.saveAs(QString::fromStdString(sent.attachment_id));
    require(wait([&] { return read(chosen) == bytes; }) && prompts == 3,
            "Explicit SaveAs suppressed picker or failed selected-file replacement");
    chosen.clear();
    a.saveAs(QString::fromStdString(sent.attachment_id));
    qApp->processEvents();
    require(prompts == 4, "Explicit SaveAs Cancel did not prompt");
    // A native picker may run a nested event loop while the account changes.
    const auto stale = dir.filePath("stale-picker.txt");
    a.setPicker([&](QString) {
        a.invalidate();
        return stale;
    });
    a.saveAs(QString::fromStdString(sent.attachment_id));
    qApp->processEvents();
    require(!QFileInfo::exists(stale), "Stale native picker wrote a file");
    a.restoreOwner();
    a.setPicker([&](QString) { return dir.filePath("stale-fetch.txt"); });
    a.saveAs(QString::fromStdString(sent.attachment_id));
    a.invalidate();
    // Drain the actual worker callback before restoring its owner generation.
    require(wait([&] { return !a.pending(); }) && !QFileInfo::exists(dir.filePath("stale-fetch.txt")),
            "Old-account fetch wrote after invalidation");
    a.restoreOwner();
    const auto failed = dir.filePath("unknown.txt");
    a.setPicker([&](QString) { return failed; });
    a.saveAs("unknown-download-id");
    require(wait([&] { return a.status().contains("Download failed"); }) && !QFileInfo::exists(failed),
            "Failed fetch wrote a file or failed to report error");
    require(a.progress->minimum() == 0 && a.progress->maximum() == 100 && a.progress->value() == 0,
            "Failed fetch retained busy or success percentage");
    a.setPicker([&](QString) { return dir.path(); });
    a.saveAs(QString::fromStdString(sent.attachment_id));
    require(a.progress->maximum() == 0, "Unknown SaveAs fetch fabricated a percentage");
    require(wait([&] { return !a.pending() && a.status().contains("Save failed"); }) && a.progress->maximum() == 100 &&
                a.progress->value() == 0,
            "Failed write retained busy or success percentage");
    std::cout << "[ok] actual internal transfer unknown-busy/committed100/fetch-write-failure0/reset; hidden internal "
                 "control, native streaming queue and cancel pending\n";
    std::cout << "[ok] actual ordinary document bubble download/default-custom-owned-temp/Ask prompt-cancel/explicit "
                 "SaveAs prompt-replace-cancel/duplicate no-overwrite/original bytes/stale picker-fetch/fetch failure; "
                 "fixture-only, viewer-manager-streaming and physical/service/mobile pending\n";
}
} // namespace telegram_like::client::app_desktop
