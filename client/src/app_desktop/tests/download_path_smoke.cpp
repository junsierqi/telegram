#include "app_desktop/tests/download_path_smoke.h"
#include "app_desktop/desktop_widgets.h"
#include <QAbstractButton>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QSettings>
#include <QTemporaryDir>
#include <array>
#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool ok, const char* message) {
    if (!ok) {
        throw std::runtime_error(message);
    }
}
void settle() {
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    qApp->processEvents();
}
struct Restore {
    const DownloadPathSmokeActions& actions;
    struct Value {
        QString key;
        bool present;
        QVariant value;
    };
    std::array<Value, 3> saved;
    explicit Restore(const DownloadPathSmokeActions& a) : actions(a) {
        QSettings settings;
        int i = 0;
        for (auto key : {downloads::ask_path_key, downloads::directory_mode_key, downloads::custom_directory_key}) {
            saved[i++] = {key, settings.contains(key), settings.value(key)};
            settings.remove(key);
        }
        settings.sync();
    }
    ~Restore() {
        actions.setPicker({});
        actions.close();
        QSettings settings;
        for (const auto& v : saved) {
            if (v.present) {
                settings.setValue(v.key, v.value);
            } else {
                settings.remove(v.key);
            }
        }
        settings.sync();
    }
};
} // namespace
void run_download_path_smoke(const DownloadPathSmokeActions& a) {
    namespace policy = downloads;
    using Mode = policy::DirectoryMode;
    require(a.window && !a.output.isEmpty(), "Download smoke requires owned output");
    QTemporaryDir temporary(QDir(a.output).filePath("download-path-XXXXXX"));
    require(temporary.isValid(), "Download smoke temporary root failed");
    Restore restore(a);
    a.close();
    settle();
    const auto values = [] {
        QSettings s;
        return policy::read_preferences(s);
    };
    const auto page = [&](const char* name) {
        auto* p = a.active();
        require(p && p->objectName() == name, "Download settings route missing");
        return p;
    };
    const auto button = [&](const char* name) {
        auto* b = a.active()->findChild<QAbstractButton*>(name);
        require(b, "Download control missing");
        return b;
    };
    const auto click = [&](const char* name) {
        button(name)->click();
        settle();
    };
    const auto pane = [&] {
        auto* p =
            dynamic_cast<NativeDownloadPathPane*>(page("downloadPathModal")->findChild<QWidget*>("downloadPathPane"));
        require(p, "Actual download pane missing");
        return p;
    };
    NativeDownloadPathPane::FolderResult completion;
    QString initial;
    a.setPicker([&](QString path, NativeDownloadPathPane::FolderResult done) {
        initial = path;
        completion = std::move(done);
    });
    a.openAdvanced();
    settle();
    auto* advanced = page("nativeAdvancedModal");
    auto* row = advanced->findChild<QAbstractButton*>("advancedDownloadPath");
    require(row && !row->isHidden() && !values().ask_path, "Source download defaults incorrect");
    click("advancedDownloadPath");
    require(pane()->preferences().directory == Mode::System, "Default directory missing");
    click("downloadDirectory_2");
    require(completion && pane()->pending() && !button("downloadPathSave")->isEnabled(),
            "Custom selection did not wait/disable Save");
    completion({});
    completion = {};
    settle();
    require(!pane()->pending() && pane()->preferences().directory == Mode::System &&
                button("downloadDirectory_0")->isChecked(),
            "Cancelled picker changed directory");
    click("downloadDirectory_2");
    completion("relative");
    completion = {};
    settle();
    require(pane()->preferences().directory == Mode::System &&
                !pane()->findChild<QLabel*>("downloadDirectoryError")->isHidden(),
            "Invalid picker result accepted");
    const auto custom = QDir(temporary.path()).filePath("custom & <folder>");
    click("downloadDirectory_2");
    completion(custom);
    completion = {};
    settle();
    require(pane()->preferences().custom_directory == policy::normalized_custom_directory(custom) &&
                values().directory == Mode::System,
            "Custom draft wrote before Save");
    auto* link = pane()->findChild<QLabel*>("downloadDirectoryLink");
    require(link && !link->isHidden() &&
                link->toolTip() == QDir::toNativeSeparators(policy::normalized_custom_directory(custom)) &&
                !link->text().contains("<folder>") && !link->openExternalLinks(),
            "Custom path link lost its full path or is not local");
    // The real artifact path is long and correctly elides its final characters.
    // Use a short path value (no filesystem operations) to inspect HTML escaping
    // in the actual same modal, then restore the artifact-owned draft.
    const auto editLink = [&] {
        require(
            QMetaObject::invokeMethod(link, "linkActivated", Qt::DirectConnection, Q_ARG(QString, QString("choose"))),
            "Custom link failed");
        require(bool(completion), "Custom link did not open picker");
    };
    editLink();
    completion(QDir::rootPath() + "a & <folder>");
    completion = {};
    settle();
    require(link->text().contains("&amp;") && link->text().contains("&lt;"), "Custom path markup was not escaped");
    editLink();
    completion(custom);
    completion = {};
    settle();
    page("downloadPathModal")->grab().save(QDir(a.output).filePath("download-path-custom-runtime.png"));
    click("downloadPathCancel");
    require(values().directory == Mode::System, "Cancel persisted directory");
    click("advancedDownloadPath");
    click("downloadDirectory_2");
    completion(custom);
    completion = {};
    settle();
    {
        QSettings settings;
        require(policy::set_ask_path(settings, true), "Concurrent Ask fixture write failed");
    }
    click("downloadPathSave");
    require(values().directory == Mode::Custom && values().ask_path,
            "Saving directory overwrote independent Ask preference");
    a.close();
    a.openAdvanced();
    settle();
    require(page("nativeAdvancedModal")->findChild<QWidget*>("advancedDownloadPath")->isHidden(),
            "Ask did not hide download path");
    click("advancedAskDownloadPath");
    require(!values().ask_path && values().custom_directory == policy::normalized_custom_directory(custom) &&
                !page("nativeAdvancedModal")->findChild<QWidget*>("advancedDownloadPath")->isHidden(),
            "Ask toggle changed directory or failed to show path");
    click("advancedDownloadPath");
    require(pane()->preferences() == values(), "Reopen lost saved custom directory");
    link = pane()->findChild<QLabel*>("downloadDirectoryLink");
    require(QMetaObject::invokeMethod(link, "linkActivated", Qt::DirectConnection, Q_ARG(QString, QString("choose"))),
            "Path link activation failed");
    require(completion && initial == policy::normalized_custom_directory(custom), "Path link lost initial directory");
    completion({});
    completion = {};
    settle();
    require(pane()->preferences().directory == Mode::Custom, "Link cancel lost custom selection");
    click("downloadDirectory_1");
    click("downloadPathSave");
    require(values().directory == Mode::Temporary, "Temp choice was not saved");
    click("advancedDownloadPath");
    click("downloadDirectory_0");
    click("downloadPathSave");
    require(values().directory == Mode::System, "Default choice was not saved");
    // A closed or account-invalid owner must ignore a delayed platform result.
    click("advancedDownloadPath");
    click("downloadDirectory_2");
    auto closed = std::move(completion);
    click("downloadPathCancel");
    closed(custom);
    settle();
    require(values().directory == Mode::System, "Closed picker committed a directory");
    click("advancedDownloadPath");
    click("downloadDirectory_2");
    auto stale = std::move(completion);
    a.invalidate();
    stale(custom);
    settle();
    require(values().directory == Mode::System, "Stale owner accepted picker result");
    click("downloadPathSave");
    require(values().directory == Mode::System, "Stale Save changed preferences");
    a.close();
    a.openSearch();
    settle();
    auto* search = page("settingsSearchModal");
    auto* input = search->findChild<QLineEdit*>("settingsSearchInput");
    auto* list = search->findChild<QListWidget*>("settingsSearchResults");
    require(input && list, "Settings search missing");
    const auto activate = [&](QString query, QString id) {
        input->setText(query);
        QListWidgetItem* match = nullptr;
        for (int i = 0; i < list->count(); ++i) {
            if (list->item(i)->data(Qt::UserRole) == id) {
                match = list->item(i);
            }
        }
        require(match, "Download search entry missing");
        list->setCurrentItem(match);
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QCoreApplication::sendEvent(input, &enter);
        settle();
    };
    activate("Ask download path", "advanced/ask_download");
    require(!values().ask_path && page("nativeAdvancedModal")
                                      ->findChild<QWidget*>("advancedAskDownloadPath")
                                      ->property("settingsSearchHighlighted")
                                      .toBool(),
            "Search toggled preference or did not locate Ask");
    a.close();
    a.openSearch();
    settle();
    search = page("settingsSearchModal");
    input = search->findChild<QLineEdit*>("settingsSearchInput");
    list = search->findChild<QListWidget*>("settingsSearchResults");
    activate("Download path", "advanced/download_path");
    require(pane()->preferences().directory == Mode::System, "Download search did not open chooser");
    std::cout << "[ok] actual Advanced download defaults/three modes/custom escaped link/Save-Cancel/independent "
                 "preference writes/reopen/Ask visibility/pending-invalid-closed-stale picker/search "
                 "locate-not-toggle; settings only, transfer integration and physical folder permissions pending\n";
}
} // namespace telegram_like::client::app_desktop
