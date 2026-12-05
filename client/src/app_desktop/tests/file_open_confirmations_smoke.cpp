#include "app_desktop/tests/file_open_confirmations_smoke.h"
#include <QAbstractButton>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <array>
#include <iostream>
#include <stdexcept>
#include <vector>
namespace telegram_like::client::app_desktop {
namespace {
void require(bool ok, const char* text) {
    if (!ok) {
        throw std::runtime_error(text);
    }
}
void settle() {
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    qApp->processEvents();
}
} // namespace
void run_file_open_confirmations_smoke(const FileOpenConfirmationsSmokeActions& a) {
    namespace policy = downloads;
    require(!a.output.isEmpty(), "File open smoke requires owned output");
    QTemporaryDir temporary(QDir(a.output).filePath("file-open-XXXXXX"));
    require(temporary.isValid(), "File open smoke root failed");
    const QDir dir(temporary.path());
    QSettings settings;
    struct Value {
        QString key;
        bool present;
        QVariant value;
    };
    std::array<Value, 2> old;
    int n = 0;
    for (auto key : {policy::trusted_extensions_key, policy::ip_reveal_warning_key}) {
        old[n++] = {key, settings.contains(key), settings.value(key)};
    }
    const auto cleanup = qScopeGuard([&] {
        a.restoreOwner();
        a.close();
        for (const auto& v : old) {
            if (v.present) {
                settings.setValue(v.key, v.value);
            } else {
                settings.remove(v.key);
            }
        }
        settings.sync();
    });
    const auto values = [] {
        QSettings s;
        return policy::read_file_open_preferences(s);
    };
    const auto savePrefs = [&](policy::FileOpenPreferences prefs) {
        require(policy::set_file_open_preferences(settings, std::move(prefs)), "File open fixture preference failed");
    };
    savePrefs({});
    const auto page = [&](const char* name) {
        auto* p = a.active();
        require(p && p->objectName() == name, "File open native route missing");
        return p;
    };
    const auto button = [&](const char* name) {
        auto* b = a.active()->findChild<QAbstractButton*>(name);
        require(b, "File open native control missing");
        return b;
    };
    const auto click = [&](const char* name) {
        button(name)->click();
        settle();
    };
    const auto standard = [&](bool yes) {
        auto* p = page("fileOpenWarningModal");
        for (auto* b : p->findChildren<QAbstractButton*>()) {
            if (b->property("nativeStandardButton").toInt() == (yes ? int(QMessageBox::Yes) : int(QMessageBox::No))) {
                return b;
            }
        }
        throw std::runtime_error("File open standard button missing");
    };
    const auto editor = [&] {
        auto* e = page("fileOpenSettingsModal")->findChild<QPlainTextEdit*>("fileOpenExtensions");
        require(e, "File open extensions editor missing");
        return e;
    };
    a.close();
    a.privacy();
    settle();
    auto* privacy = page("privacySettingsModal");
    require(privacy->findChild<QWidget*>("privacyFileConfirmationsSection")->isHidden(),
            "Source default-hidden subsection was forced visible");
    a.close();
    a.search();
    settle();
    auto* search = page("settingsSearchModal");
    auto* query = search->findChild<QLineEdit*>("settingsSearchInput");
    auto* results = search->findChild<QListWidget*>("settingsSearchResults");
    require(query && results, "File open search missing");
    query->setText("File open confirmations");
    for (int i = 0; i < results->count(); ++i) {
        require(!results->item(i)->data(Qt::UserRole).toString().startsWith("privacy/file_confirmations"),
                "Default-hidden source search entry leaked");
    }
    a.close();
    a.settings();
    settle();
    require(editor()->toPlainText().isEmpty() && button("fileOpenIpToggle")->isChecked(),
            "Source file open defaults wrong");
    editor()->setPlainText("exe txt exe");
    click("fileOpenIpRow");
    click("fileOpenSettingsCancel");
    require(values() == policy::FileOpenPreferences{}, "Config Cancel wrote trusted types");
    savePrefs({{"exe"}, true});
    a.privacy();
    settle();
    privacy = page("privacySettingsModal");
    require(!privacy->findChild<QWidget*>("privacyFileConfirmationsSection")->isHidden(),
            "Trusted types did not expose source subsection");
    click("privacyFileConfirmationsRow");
    editor()->setPlainText("txt exe exe");
    click("fileOpenIpRow");
    page("fileOpenSettingsModal")->grab().save(QDir(a.output).filePath("file-open-settings-runtime.png"));
    click("fileOpenSettingsSave");
    require(values() == policy::FileOpenPreferences{{"exe", "txt"}, false},
            "Native config Save failed canonical data/IP value");
    click("privacyFileConfirmationsRow");
    require(editor()->toPlainText() == "exe txt" && !button("fileOpenIpToggle")->isChecked(),
            "Config reopen lost values");
    editor()->clear();
    click("fileOpenIpRow");
    click("fileOpenSettingsSave");
    require(page("privacySettingsModal")->findChild<QWidget*>("privacyFileConfirmationsSection")->isHidden() &&
                values() == policy::FileOpenPreferences{},
            "Reset overrides did not hide parent subsection");
    savePrefs({{}, false});
    a.close();
    a.search();
    settle();
    search = page("settingsSearchModal");
    query = search->findChild<QLineEdit*>("settingsSearchInput");
    results = search->findChild<QListWidget*>("settingsSearchResults");
    query->setText("Extensions whitelist");
    QListWidgetItem* match = nullptr;
    for (int i = 0; i < results->count(); ++i) {
        if (results->item(i)->data(Qt::UserRole) == "privacy/file_confirmations_button") {
            match = results->item(i);
        }
    }
    require(match, "Conditional file config search missing");
    results->setCurrentItem(match);
    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(query, &enter);
    settle();
    require(editor()->toPlainText().isEmpty() && !values().ip_reveal_warning, "Search toggled a preference");
    editor()->setPlainText(QString(10300, 'x'));
    click("fileOpenSettingsSave");
    require(values().trusted_extensions.size() == 1 && values().trusted_extensions.front().size() == 10240,
            "Native config failed source char limit");
    a.close();
    a.settings();
    settle();
    editor()->setPlainText("stale");
    const auto before = values();
    a.invalidate();
    click("fileOpenSettingsSave");
    require(values() == before, "Stale config wrote settings");
    a.restoreOwner();
    a.close();
    savePrefs({});
    const auto write = [&](QString name, QByteArray bytes) {
        const auto path = dir.filePath(name);
        QFile f(path);
        require(f.open(QIODevice::WriteOnly), "File open fixture write failed");
        require(f.write(bytes) == bytes.size(), "File open fixture short write");
        return path;
    };
    const auto exe = write("never-run.exe", "not executable, fixture bytes only"),
               unknown = write("never-open.odd", "owned fixture"), text = write("notes.txt", "owned notes"),
               svg = write("reveal.svg", "<svg xmlns=\"http://www.w3.org/2000/svg\"/>"),
               none = write("extensionless", "owned fixture"), space = write("file.odd type", "owned fixture");
    struct Opened {
        policy::FileOpenAction action;
        QString path;
    };
    std::vector<Opened> opened;
    bool success = true;
    const auto operation = [&](policy::FileOpenAction action, QString path) {
        opened.push_back({action, std::move(path)});
        return success;
    };
    const auto request = [&](QString path, bool verified = false) {
        a.close();
        a.request(std::move(path), verified, operation);
        settle();
    };
    request(exe);
    require(standard(true)->text() == "Run" && button("fileOpenRemember")->text() == "Don't ask me again",
            "Executable warning branch wrong");
    auto* hint = page("fileOpenWarningModal")->findChild<QLabel*>("fileOpenRememberHint");
    require(hint && hint->isHidden(), "Remember hint not initially hidden");
    button("fileOpenRemember")->setChecked(true);
    require(!hint->isHidden(), "Remember hint did not expand");
    standard(false)->click();
    settle();
    require(opened.empty() && values() == policy::FileOpenPreferences{}, "Warning Cancel remembered or invoked launch");
    request(exe);
    button("fileOpenRemember")->setChecked(true);
    page("fileOpenWarningModal")->grab().save(QDir(a.output).filePath("file-open-executable-runtime.png"));
    standard(true)->click();
    settle();
    require(opened.size() == 1 && opened.back().action == policy::FileOpenAction::Open && opened.back().path == exe &&
                values().trusted_extensions == QStringList{"exe"} && values().ip_reveal_warning,
            "Confirmed executable remember failed");
    request(exe);
    require(opened.size() == 2 && (!a.active() || a.active()->objectName() != "fileOpenWarningModal"),
            "Trusted executable still asked");
    request(unknown);
    require(standard(true)->text() == "Open" && button("fileOpenRemember")->text() == "Remember for this file type",
            "Unknown warning branch wrong");
    button("fileOpenRemember")->setChecked(true);
    standard(true)->click();
    settle();
    require(opened.size() == 3 && values().trusted_extensions == QStringList({"exe", "odd"}),
            "Unknown extension remember failed");
    const auto extensions = values().trusted_extensions;
    request(svg);
    require(button("fileOpenRemember")->text() == "Don't ask me again", "IP warning checkbox wrong");
    button("fileOpenRemember")->setChecked(true);
    standard(true)->click();
    settle();
    require(opened.size() == 4 && !values().ip_reveal_warning && values().trusted_extensions == extensions,
            "IP remember modified extension whitelist");
    request(svg);
    require(opened.size() == 5, "Disabled IP warning still prompted");
    request(text);
    require(opened.size() == 6, "Known document unexpectedly warned");
    request(none);
    require(opened.size() == 7 && opened.back().action == policy::FileOpenAction::ChooseApplication,
            "Extensionless file did not request OpenWith");
    request(space);
    require(!page("fileOpenWarningModal")->findChild<QWidget*>("fileOpenRemember"),
            "Space extension exposed remember choice");
    standard(false)->click();
    settle();
    require(opened.size() == 7, "Cancelled unknown-space warning invoked callback");
    savePrefs({});
    request(exe, true);
    require(opened.size() == 8, "Explicit verified policy input did not bypass warning");
    request(exe);
    button("fileOpenRemember")->setChecked(true);
    a.invalidate();
    standard(true)->click();
    settle();
    require(opened.size() == 8 && values() == policy::FileOpenPreferences{}, "Stale warning remembered or opened file");
    a.restoreOwner();
    request(unknown);
    button("fileOpenRemember")->setChecked(true);
    {
        QFile f(unknown);
        require(f.open(QIODevice::Append), "Changed file fixture failed");
        f.write("changed");
    }
    standard(true)->click();
    settle();
    require(opened.size() == 8 && values() == policy::FileOpenPreferences{},
            "Changed file warning opened or remembered");
    request(exe);
    QPointer<QAbstractButton> late = standard(true);
    page("fileOpenWarningModal")->reject();
    if (late) {
        late->click();
    }
    settle();
    require(opened.size() == 8 && values() == policy::FileOpenPreferences{},
            "Closed warning accepted retained confirm");
    success = false;
    request(text);
    require(opened.size() == 9 && values() == policy::FileOpenPreferences{},
            "Failed operation callback changed trust settings");
    std::cout << "[ok] actual conditional Privacy file-open section/search/source draft "
                 "Save-Cancel-IP-reopen-limits/remember hint/native "
                 "executable-unknown-IP/OpenWith/verified-input/cancel/closed-stale-changed-file guards/callback "
                 "failure; callback only, no OS execution/index/device/service acceptance\n";
}
} // namespace telegram_like::client::app_desktop
