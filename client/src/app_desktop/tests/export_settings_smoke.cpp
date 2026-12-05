#include "app_desktop/tests/export_settings_smoke.h"
#include "backend/chat_backend.h"
#include "app_desktop/exports/native_export_panel.h"
#include <QAbstractButton>
#include <QCheckBox>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QRadioButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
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
    require(menu, "Actual export settings menu missing");
    for (auto* item : menu->actions()) {
        if (item->text() == text) {
            return item;
        }
    }
    throw std::runtime_error("Actual export settings action missing");
}
void choose(QMenu* menu, const QString& text) {
    auto* item = action(menu, text);
    require(menu->isVisible() && item->isEnabled(), "Actual export settings action not visible/enabled");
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
void reveal(QWidget* window, QWidget* target) {
    for (auto* scroll : window->findChildren<QScrollArea*>()) {
        if (scroll->widget() && (scroll->widget() == target || scroll->widget()->isAncestorOf(target))) {
            scroll->ensureWidgetVisible(target, 0, 8);
        }
    }
    qApp->processEvents();
    for (auto* scroll : window->findChildren<QScrollArea*>()) {
        if (scroll->widget() && (scroll->widget() == target || scroll->widget()->isAncestorOf(target))) {
            scroll->ensureWidgetVisible(target, 0, 8);
        }
    }
    qApp->processEvents();
}
void click(QWidget* window, QWidget* target) {
    require(window && target, "Actual export target missing");
    reveal(window, target);
    require(target->isVisible() && target->isEnabled(), "Export target not visible/enabled");
    const auto point = target->rect().center();
    const QPointF global(target->mapToGlobal(point));
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier),
        release(QEvent::MouseButtonRelease, QPointF(point), global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(target, &press);
    QApplication::sendEvent(target, &release);
}
QCheckBox* check(NativeExportPanel* page, const char* role, unsigned mask) {
    for (auto* button : page->findChildren<QCheckBox*>()) {
        if (button->property(role).toUInt() == mask) {
            return button;
        }
    }
    throw std::runtime_error("Source export checkbox missing");
}
QAbstractButton* button(QWidget* page, const char* name) {
    auto* result = page->findChild<QAbstractButton*>(name);
    require(result, "Actual export button missing");
    return result;
}
void key(QWidget* widget, int value) {
    widget->setFocus();
    QKeyEvent press(QEvent::KeyPress, value, Qt::NoModifier), release(QEvent::KeyRelease, value, Qt::NoModifier);
    QApplication::sendEvent(widget, &press);
    QApplication::sendEvent(widget, &release);
}
} // namespace
void run_export_settings_smoke(const ExportSettingsSmokeActions& a) {
    namespace model = telegram_like::client::exports;
    require(!a.output.isEmpty(), "Export settings output missing");
    const auto saved = a.preference();
    const auto actor = a.actor(), composer = a.composer();
    const auto messages = a.messageCount();
    const auto cleanup = qScopeGuard([&] {
        a.restoreOwner();
        a.close();
        a.setPicker({});
        a.restorePreference(saved);
    });
    a.restorePreference({});
    QPointer<QDialog> advanced = a.advanced();
    require(advanced, "Real Advanced page missing");
    QAbstractButton* entry = nullptr;
    for (auto* value : advanced->findChildren<QAbstractButton*>()) {
        if (value->text() == "Export Data") {
            entry = value;
        }
    }
    require(entry, "Advanced Export Data entry missing");
    const auto open = [&]() {
        click(advanced, entry);
        require(wait([&] { return a.panel() && a.panel()->isVisible(); }),
                "Native export panel did not open from real Advanced entry");
        return a.panel();
    };
    const auto capture = [&](NativeExportPanel* page, const char* name) {
        QEventLoop animation;
        QTimer::singleShot(250, &animation, &QEventLoop::quit);
        animation.exec();
        require(page->grab().save(QDir(a.output).filePath(QString::fromLatin1(name) + ".png")),
                "Actual export panel screenshot failed");
    };
    auto* page = open();
    require(page->isWindow() && !page->isModal() && (page->windowFlags() & Qt::WindowType_Mask) == Qt::Window &&
                !a.layered() && page->width() == 364 && page->height() == 528,
            "Export panel is a fake layer/popup or source inner size lost");
    require(page->options() == model::ExportOptions{}, "Source full-account defaults changed");
    int data = 0, media = 0, only = 0;
    for (auto* value : page->findChildren<QCheckBox*>()) {
        data += value->property("exportDataMask").isValid();
        media += value->property("exportMediaMask").isValid();
        only += value->property("exportOnlyMyMask").isValid();
    }
    require(data == 12 && media == 7 && only == 4, "Full source export controls missing");
    require(button(page, "exportSettingsStart")->isVisible(), "Valid source default hides Export");
    capture(page, "export-settings-top-runtime");
    a.reactivate();
    require(a.panel() == page, "Export singleton opening created another window");
    auto* privateOnly = check(page, "exportOnlyMyMask", model::data::private_groups);
    require(privateOnly->isChecked() && privateOnly->parentWidget()->isVisible(),
            "Private groups default Only my messages wrong");
    click(page, privateOnly);
    require(page->options().full_chats & model::data::private_groups,
            "Only-my off did not request full private history");
    auto* privateGroup = check(page, "exportDataMask", model::data::private_groups);
    click(page, privateGroup);
    require(!privateOnly->parentWidget()->isVisible(), "Only-my child did not follow group selection");
    click(page, privateGroup);
    require(privateOnly->parentWidget()->isVisible() && !privateOnly->isChecked(),
            "Hidden private full-history draft lost");
    auto* publicGroup = check(page, "exportDataMask", model::data::public_groups);
    click(page, publicGroup);
    auto* publicOnly = check(page, "exportOnlyMyMask", model::data::public_groups);
    require(publicOnly->isChecked() && !publicOnly->isEnabled() && publicOnly->parentWidget()->isVisible(),
            "Public group Only-my is editable/missing");
    publicOnly->click();
    require(!(page->options().full_chats & model::data::never_full), "Public full-history guard lost");
    reveal(page, publicGroup);
    capture(page, "export-settings-chat-runtime");
    for (auto* value : page->findChildren<QCheckBox*>()) {
        if (value->property("exportDataMask").isValid() &&
            value->property("exportDataMask").toUInt() != model::data::stories && value->isChecked()) {
            click(page, value);
        }
    }
    require(page->options().types == model::data::stories && !page->property("exportMediaVisible").toBool(),
            "Stories-only incorrectly exposes chat media");
    auto* music = check(page, "exportDataMask", model::data::profile_music);
    click(page, music);
    require(page->property("exportMediaVisible").toBool(), "Profile music lost source media visibility");
    auto* slider = page->findChild<QSlider*>("exportSizeSlider");
    require(slider && slider->minimum() == 0 && slider->maximum() == 99, "Source100-value media slider missing");
    reveal(page, slider);
    key(slider, Qt::Key_Home);
    require(page->options().media_size_limit == model::mebibyte, "Slider Home not1 MiB");
    key(slider, Qt::Key_End);
    require(page->options().media_size_limit == 4000 * model::mebibyte, "Slider End not4000 MiB");
    key(slider, Qt::Key_Home);
    for (int i = 0; i < 10; ++i) {
        key(slider, Qt::Key_Right);
    }
    require(page->options().media_size_limit == 12 * model::mebibyte &&
                page->findChild<QLabel*>("exportSizeLabel")->text() == "Size limit: 12 MB" &&
                !check(page, "exportMediaMask", model::media::file)->isChecked(),
            "Nonlinear size policy or Files-independent limit wrong");
    reveal(page, slider);
    capture(page, "export-settings-media-runtime");
    auto* both = page->findChild<QRadioButton*>("exportFormat_2");
    require(both, "Source Both format missing");
    click(page, both);
    require(page->options().format == model::Format::Both, "Both format selection lost");
    auto* location = page->findChild<QLabel*>("exportLocationLink");
    require(location, "Export folder link missing");
    const auto initial = page->directory();
    std::function<void(QString)> completion;
    int picked = 0;
    a.setPicker([&](QString path, std::function<void(QString)> done) {
        require(path == page->directory(), "Picker initial directory not retained");
        ++picked;
        completion = std::move(done);
    });
    click(page, location);
    require(picked == 1 && completion && page->property("exportFolderWaiting").toBool() &&
                !button(page, "exportSettingsStart")->isEnabled(),
            "Owned folder picker did not enter waiting");
    completion({});
    completion = {};
    require(!page->property("exportFolderWaiting").toBool() && page->directory() == initial,
            "Folder Cancel changed draft");
    const auto chosen = QDir(a.output).absoluteFilePath("not-created & export folder");
    require(!QFileInfo::exists(chosen), "Export folder fixture already exists");
    click(page, location);
    require(picked == 2 && completion, "Export folder picker retry missing");
    completion(chosen);
    completion = {};
    std::cout << "[export-path] stored=" << page->directory().toStdString() << " expected=" << chosen.toStdString()
              << " exists=" << QFileInfo::exists(chosen) << " label=" << location->text().toStdString() << "\n";
    require(QDir::cleanPath(page->directory()) == QDir::cleanPath(chosen) && !QFileInfo::exists(chosen) &&
                location->text().contains("&amp;"),
            "Folder choose created output or failed escaped path");
    capture(page, "export-settings-format-runtime");
    const auto retained = page->options();
    const auto prefs = a.preference();
    click(page, button(page, "exportSettingsStart"));
    require(page->isVisible() && page->options() == retained &&
                QDir::cleanPath(page->directory()) == QDir::cleanPath(chosen) &&
                page->findChild<QLabel*>("exportSettingsError")->text().contains("unavailable") &&
                a.preference() == prefs && !QFileInfo::exists(chosen),
            "Unavailable export discarded draft or fabricated output/job");
    click(page, button(page, "exportSettingsCancel"));
    require(wait([&] { return !a.panel() || !a.panel()->isVisible(); }), "Export Cancel did not close separate window");
    page = open();
    require(page->options() == retained && QDir::cleanPath(page->directory()) == QDir::cleanPath(chosen),
            "Export choices lost on Cancel/reopen");
    click(page, location = page->findChild<QLabel*>("exportLocationLink"));
    require(bool(completion), "Stale export picker callback missing");
    const auto beforeStale = a.preference();
    a.invalidate();
    require(wait([&] { return !a.panel() || !a.panel()->isVisible(); }), "Stale actor export window stayed active");
    completion(QDir(a.output).absoluteFilePath("stale-not-created-folder"));
    completion = {};
    require(a.preference() == beforeStale, "Old actor picker overwrote preferences");
    a.restoreOwner();
    page = open();
    require(page->options() == retained && QDir::cleanPath(page->directory()) == QDir::cleanPath(chosen),
            "Old picker changed reopened actor draft");
    for (auto* value : page->findChildren<QCheckBox*>()) {
        if (value->property("exportDataMask").isValid() && value->isChecked()) {
            click(page, value);
        }
    }
    require(page->options().types == 0 && model::valid_options(page->options()) &&
                !button(page, "exportSettingsStart")->isVisible() &&
                button(page, "exportSettingsCancel")->isVisible() && !page->property("exportMediaVisible").toBool(),
            "Empty source form did not retain Cancel-only footer");
    const auto error = page->findChild<QLabel*>("exportSettingsError")->text();
    button(page, "exportSettingsStart")->click();
    require(page->findChild<QLabel*>("exportSettingsError")->text() == error, "Hidden empty Export submitted");
    capture(page, "export-settings-empty-runtime");
    require(a.actor() == actor && a.composer() == composer && a.messageCount() == messages &&
                !QFileInfo::exists(chosen),
            "Export settings mutated account/messages/composer or created archive directory");
    std::cout << "[ok] actual Advanced entry/native separate Export full-account defaults/23 "
                 "checks/OnlyMy-private-public/media-music visibility/100-size UI endpoints/three formats/owned folder "
                 "Cancel-stale/escaped path/no directory/empty footer/Cancel-reopen/actor/unavailable retained "
                 "intent/no summary archive or account mutation; actual archive/progress/single "
                 "peer-topic/date/service/mobile pending\n";
}
} // namespace telegram_like::client::app_desktop
