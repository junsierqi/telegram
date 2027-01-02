#include "app_desktop/tests/language_packs_smoke.h"

#include "app_desktop/desktop_widgets.h"
#include "app_desktop/desktop_business.h"
#include "app_desktop/localization/language_resources.h"
#include "app_desktop/platform/media_devices.h"
#include "app_desktop/notifications/notification_sound_player.h"

#include <QApplication>
#include <QAbstractAnimation>
#include <QCheckBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QGlyphRun>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QLocale>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSettings>
#include <QSpinBox>
#include <QRadioButton>
#include <QRegion>
#include <QRawFont>
#include <QTextLayout>
#include <QThread>
#include <QTimer>
#include <QtGlobal>
#include <algorithm>
#include <exception>
#include <optional>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& ready) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!ready() && elapsed.elapsed() < 15000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return ready();
}

QByteArray read(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Cannot read owned language evidence");
    return file.readAll();
}

void write(const QString& path, const QByteArray& bytes) {
    QSaveFile file(path);
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit(),
        "Cannot write owned language evidence");
}

bool renderable_glyphs(const QString& text, const QFont& font, const QDir& folder, const QString& name,
    const QString& prefix = QStringLiteral("language-glyphs-")) {
    QTextLayout layout(text, font);
    layout.beginLayout();
    for (auto line = layout.createLine(); line.isValid(); line = layout.createLine()) {
        line.setLineWidth(4096);
    }
    layout.endLayout();
    int glyph_count = 0;
    int missing_count = 0;
    QStringList families;
    for (const auto& run : layout.glyphRuns()) {
        const auto raw = run.rawFont();
        if (!raw.isValid()) {
            ++missing_count;
        }
        if (!families.contains(raw.familyName())) {
            families.push_back(raw.familyName());
        }
        for (const auto glyph : run.glyphIndexes()) {
            ++glyph_count;
            if (glyph == 0) {
                ++missing_count;
            }
        }
    }
    const bool renderable = glyph_count > 0 && missing_count == 0;
    write(folder.filePath(prefix + name + ".json"), QJsonDocument(QJsonObject{
        {"text", text}, {"requested_font", font.toString()},
        {"families", QJsonArray::fromStringList(families)},
        {"glyph_count", glyph_count}, {"missing_count", missing_count},
        {"renderable", renderable}}).toJson());
    return renderable;
}

QFont value_font(const NativeSettingsRow* row) {
    QFont font(row->font());
    font.setPixelSize(row->property("nativeSettingsTextFontSize").isValid()
        ? std::max(1, row->property("nativeSettingsTextFontSize").toInt()) : 14);
    font.setWeight(QFont::Normal);
    if (row->property("nativeSettingsValueFontSize").isValid()) {
        font.setPixelSize(row->property("nativeSettingsValueFontSize").toInt());
    }
    font.setItalic(row->property("nativeSettingsValueItalic").toBool());
    font.setStrikeOut(row->property("nativeSettingsValueStrikeout").toBool());
    return font;
}

std::optional<QByteArray> cache_bytes(const QString& path) {
    return QFileInfo::exists(path) ? std::optional(read(path)) : std::nullopt;
}

NativeRadioButton* choice(QDialog* page, const QString& code) {
    for (auto* row : page->findChildren<NativeRadioButton*>("languageChoice")) {
        if (row->property("languageCode").toString() == code) {
            return row;
        }
    }
    return nullptr;
}

void capture(QWidget* widget, const QDir& folder, const QString& name) {
    require(widget && widget->grab().save(folder.filePath(name+".png")), "Native language capture failed");
    const QJsonObject geometry{{"width", widget->width()}, {"height", widget->height()},
        {"device_pixel_ratio", widget->devicePixelRatioF()}};
    write(folder.filePath(name+".geometry.json"), QJsonDocument(geometry).toJson());
}

void verify_intro(const LanguagePacksSmokeActions& actions, const QDir& folder, const QString& phase) {
    auto* intro = actions.host->findChild<QDialog*>("loginModal");
    auto* description = intro ? intro->findChild<QLabel*>("loginWelcomeCopy") : nullptr;
    auto* action = intro ? intro->findChild<QPushButton*>("primary") : nullptr;
    const auto expected = QJsonDocument::fromJson(read(folder.filePath("language-intro-expected.json")))
        .object().value(phase).toObject();
    require(description && action && expected.value("description").isString()
        && expected.value("action").isString(), "Actual welcome language consumers or expectations missing");
    require(description->text() == expected.value("description").toString()
        && action->text() == expected.value("action").toString(),
        "Actual welcome description/action lost their published resource or English fallback");
    require(renderable_glyphs(description->text(), description->font(), folder, phase + "-description",
        "language-intro-glyphs-")
        && renderable_glyphs(action->text(), action->font(), folder, phase + "-action",
            "language-intro-glyphs-"), "Actual welcome language glyphs are unavailable");
    write(folder.filePath("language-intro-" + phase + ".json"), QJsonDocument(QJsonObject{
        {"passed", true}, {"phase", phase}, {"description_key", "lng_intro_backend_about"},
        {"action_key", "lng_start_msgs"}, {"description", description->text()},
        {"action", action->text()}}).toJson());
    capture(intro, folder, "language-intro-" + phase);
}

void result(const LanguagePacksSmokeActions& actions, const QDir& folder, const QString& scenario,
    const QString& phase, const QJsonObject& lineage = {}) {
    QJsonObject proof = lineage;
    const auto path = folder.filePath("language-resources.json");
    proof.insert("passed", true);
    proof.insert("phase", phase);
    proof.insert("scenario", scenario);
    if (scenario.startsWith("public-")) {
        require(actions.unauthenticated && actions.unauthenticated(), "Public workflow acquired an account identity");
        require(actions.host->property("languageGuestEntryExercised").toBool(), "Actual guest entry was not exercised");
        proof.insert("authenticated", false);
        proof.insert("actor_user_id", "");
        proof.insert("session_id", "");
        proof.insert("guest_entry_exercised", true);
    }
    proof.insert("pid", double(QCoreApplication::applicationPid()));
    proof.insert("language_code", QString::fromStdString(native_language_resources().snapshot().language_code));
    proof.insert("publisher", QString::fromStdString(native_language_resources().snapshot().publisher));
    proof.insert("compiled_qt", QT_VERSION_STR);
    proof.insert("runtime_qt", qVersion());
    proof.insert("pending_requests", int(actions.pending()));
    proof.insert("cache_exists", QFileInfo::exists(path));
    if (QFileInfo::exists(path)) {
        proof.insert("cache_sha256", QString::fromLatin1(QCryptographicHash::hash(read(path), QCryptographicHash::Sha256).toHex()));
    }
    write(folder.filePath("language-"+phase+"-result.json"), QJsonDocument(proof).toJson());
}

void verify_bundled_han_font(const QDir& folder) {
    const auto metadata = QJsonDocument::fromJson(read(
        QStringLiteral(":/localization/fonts/SOURCE.json"))).object();
    const auto family = QStringLiteral("Noto Sans CJK SC");
    const auto font = read(QStringLiteral(":/localization/fonts/NotoSansCJKsc-Regular.otf"));
    const auto license = read(QStringLiteral(":/localization/fonts/OFL.txt"));
    const auto font_hash = QCryptographicHash::hash(font, QCryptographicHash::Sha256).toHex();
    const auto license_hash = QCryptographicHash::hash(license, QCryptographicHash::Sha256).toHex();
    require(metadata.value("schema").toInt() == 1 && metadata.value("modified").isBool()
        && !metadata.value("modified").toBool() && metadata.value("font_family").toString() == family
        && metadata.value("upstream_commit").toString() == "523d033d6cb47f4a80c58a35753646f5c3608a78"
        && metadata.value("copyright").toString().contains("Adobe"),
        "Bundled Han font provenance or original copyright notice missing");
    require(font.size() == 16437364 && font.startsWith("OTTO")
        && font_hash == "2c76254f6fc379fddfce0a7e84fb5385bb135d3e399294f6eeb6680d0365b74b"
        && QString::fromLatin1(font_hash) == metadata.value("sha256").toString()
        && license_hash == "6a73f9541c2de74158c0e7cf6b0a58ef774f5a780bf191f2d7ec9cc53efe2bf2"
        && QString::fromLatin1(license_hash) == metadata.value("license_sha256").toString()
        && license.contains("SIL OPEN FONT LICENSE Version 1.1"),
        "Bundled Han font or original license bytes differ from the pinned source");
    QFont requested(family);
    requested.setPixelSize(14);
    requested.setStyleStrategy(QFont::NoFontMerging);
    const auto raw = QRawFont::fromFont(requested);
    const auto sample = QString::fromUtf8("语言简体中文设置时间日期次位成员订阅者");
    const auto glyphs = raw.glyphIndexesForString(sample);
    require(raw.isValid() && raw.familyName() == family && glyphs.size() == sample.size()
        && std::all_of(glyphs.begin(), glyphs.end(), [](quint32 glyph) { return glyph != 0; }),
        "Actual registered bundled Han font cannot render the required Chinese characters");
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    const auto fallback_registered = QFontDatabase::applicationFallbackFontFamilies(QChar::Script_Han).contains(family);
    require(fallback_registered, "Bundled Han family is not registered as an application script fallback");
#else
    const auto fallback_registered = false;
#endif
    require(QApplication::font().family() == "Open Sans", "Han fallback changed the primary Latin family");
    QJsonArray glyph_ids;
    for (const auto glyph : glyphs) {
        glyph_ids.push_back(int(glyph));
    }
    write(folder.filePath("language-bundled-font.json"), QJsonDocument(QJsonObject{
        {"font_sha256", QString::fromLatin1(font_hash)}, {"license_sha256", QString::fromLatin1(license_hash)},
        {"source_commit", metadata.value("upstream_commit")}, {"copyright", metadata.value("copyright")},
        {"family", raw.familyName()}, {"sample", sample}, {"glyph_ids", glyph_ids}, {"missing_glyphs", 0},
        {"primary_family", QApplication::font().family()}, {"han_fallback_registered", fallback_registered}}).toJson());
}

void verify_notification_language(const LanguagePacksSmokeActions& actions, const QDir& folder) {
    require(bool(actions.open_notifications), "Notification language action missing");
    const auto expected = QJsonDocument::fromJson(
        read(folder.filePath("language-notifications-expected.json"))).object();
    require(expected.size() == 15, "Notification source-key expectations missing");
    const auto cache = read(folder.filePath("language-resources.json"));
    QPointer<QDialog> page = actions.open_notifications(false);
    require(page && page->isVisible() && !page->findChild<QWidget*>("notificationFolderCounterRow"),
        "Notification language initial page or empty-folder guard incorrect");
    actions.close_all();
    page = actions.open_notifications(true);
    require(page && page->isVisible(), "Real-folder notification page missing");
    QJsonArray checked;
    const auto caption = [&](const char* key, const QString& text, const QFont& font) {
        require(expected.contains(key) && text == expected.value(key).toString(),
            "Actual notification caption differs from the admitted source key");
        const auto visible = text.isEmpty() || renderable_glyphs(text, font, folder,
            QString::fromLatin1(key), "language-notifications-glyphs-");
        require(visible, "Notification source caption has unavailable glyphs");
        checked.push_back(QJsonObject{{"key", QString::fromLatin1(key)}, {"text", text},
            {"explicit_empty", text.isEmpty()}, {"glyphs_renderable", visible}});
    };
    auto* heading = page->findChild<QLabel*>("nativeSettingsHeaderTitle");
    require(heading, "Actual notification page title missing");
    caption("lng_settings_section_notify", heading->text(), heading->font());
    for (const auto* key : {"lng_settings_notify_global", "lng_settings_notify_title",
            "lng_settings_badge_title", "lng_settings_events_title",
            "lng_settings_notifications_calls_title", "lng_settings_master_volume_notifications"}) {
        auto* label = page->findChild<QLabel*>(QString::fromLatin1(key));
        if (!label && QString::fromLatin1(key) == "lng_settings_master_volume_notifications"
                && !NotificationSoundPlayer::volume_supported()) {
            continue;
        }
        require(label, "Actual notification source section missing");
        caption(key, label->text(), label->font());
    }
    const std::pair<const char*, const char*> rows[] = {
        {"lng_settings_desktop_notify", "notificationRow_Desktop notifications"},
        {"lng_settings_sound_allowed", "notificationRow_Play a sound"},
        {"lng_settings_alert_windows", "notificationRow_Flash the taskbar icon"},
        {"lng_settings_include_muted", "notificationRow_Include muted chats in unread count"},
        {"lng_settings_include_muted_folders", "notificationFolderCounterRow"},
        {"lng_settings_count_unread", "notificationRow_Count unread messages"},
        {"lng_settings_events_joined", "notificationRow_Contact joined Telegram"},
        {"lng_settings_events_pinned", "notificationRow_Pinned messages"},
    };
    for (const auto& [key, name] : rows) {
        auto* row = page->findChild<NativeSettingsRow*>(QString::fromLatin1(name));
        require(row, "Stable notification preference control missing");
        caption(key, row->label(), row->font());
        auto* toggle = row->findChild<QPushButton*>();
        require(toggle && toggle->accessibleName() == expected.value(key).toString(),
            "Notification toggle accessibility differs from its source caption");
        if (QString::fromLatin1(key) == "lng_settings_events_joined") {
            require(!row->isEnabled(), "Language changed the production preview-only capability guard");
        }
    }
    capture(page, folder, "language-notifications-settings");
    QSettings preferences;
    const QString preference = "notifications/Count unread messages";
    const auto previous = preferences.value(preference, true).toBool();
    auto* counter = page->findChild<NativeSettingsRow*>("notificationRow_Count unread messages");
    require(counter && counter->isEnabled(), "Actual unread counter control missing");
    counter->click();
    require(preferences.value(preference, true).toBool() == !previous,
        "Translated counter changed its persistent preference identity");
    actions.close_all();
    page = actions.open_notifications(false);
    counter = page ? page->findChild<NativeSettingsRow*>("notificationRow_Count unread messages") : nullptr;
    auto* toggle = counter ? counter->findChild<QPushButton*>() : nullptr;
    require(counter && toggle && toggle->isChecked() == !previous,
        "Translated notification preference did not survive reopening");
    counter->click();
    require(preferences.value(preference, true).toBool() == previous,
        "Notification language preference restore failed");
    require(read(folder.filePath("language-resources.json")) == cache,
        "Notification operations modified the admitted language cache");
    write(folder.filePath("language-notifications-witness.json"), QJsonDocument(QJsonObject{
        {"passed", true}, {"captions", checked}, {"source_key_count", checked.size()},
        {"volume_supported", NotificationSoundPlayer::volume_supported()},
        {"real_service_folder", true}, {"preference_identity_preserved", true},
        {"cache_unchanged", true}, {"system_volume_changed", false},
        {"preview_capability_still_disabled", true}}).toJson());
    actions.close_all();
}


void verify_chat_settings_language(const LanguagePacksSmokeActions& actions, const QDir& folder) {
    const auto expected = QJsonDocument::fromJson(
        read(folder.filePath("language-chat-settings-expected.json"))).object();
    require(expected.size() == 13, "Chat Settings source-key expectations missing");
    const auto cache = read(folder.filePath("language-resources.json"));
    const auto open = [&]() -> QPointer<QDialog> {
        QPointer<QDialog> settings = actions.open_settings();
        require(settings && settings->isVisible(), "Actual Settings page missing");
        NativeSettingsRow* selected = nullptr;
        const auto caption = native_language_text("lng_settings_section_chat_settings", "Chat Settings");
        for (auto* row : settings->findChildren<NativeSettingsRow*>("settingsHubRow")) {
            if (row->label() == caption) {
                require(!selected, "Chat Settings source row is ambiguous");
                selected = row;
            }
        }
        require(selected, "Actual admitted-language Chat Settings row missing");
        selected->click();
        require(wait_for([&] {
            const auto page = actions.active();
            return page && page->isVisible() && page->objectName() == "chatSettingsModal";
        }), "Actual Chat Settings page did not open");
        return actions.active();
    };
    QPointer<QDialog> page = open();
    QJsonArray checked;
    const auto caption = [&](const char* key, const QString& text, const QFont& font) {
        require(expected.contains(key) && text == expected.value(key).toString(),
            "Actual Chat Settings caption differs from the admitted source key");
        const auto renderable = text.isEmpty() || renderable_glyphs(text, font, folder,
            QString::fromLatin1(key), "language-chat-settings-glyphs-");
        require(renderable, "Chat Settings source caption has unavailable glyphs");
        checked.push_back(QJsonObject{{"key", QString::fromLatin1(key)}, {"text", text},
            {"explicit_empty", text.isEmpty()}, {"glyphs_renderable", renderable}});
    };
    auto* title = page->findChild<QLabel*>("nativeSettingsHeaderTitle");
    require(title, "Actual Chat Settings title missing");
    caption("lng_settings_section_chat_settings", title->text(), title->font());
    QList<QLabel*> sections;
    for (auto* label : page->findChildren<QLabel*>()) {
        if (label->property("nativeSettingsSection").toBool()) {
            sections.push_back(label);
        }
    }
    require(sections.size() == 4, "Original Chat Settings section structure changed");
    const char* section_keys[] = {"lng_settings_themes", "lng_settings_section_background",
        "lng_settings_stickers_emoji", "lng_settings_messages"};
    for (int index = 0; index != 4; ++index) {
        caption(section_keys[index], sections[index]->text(), sections[index]->font());
    }
    auto* file = page->findChild<QPushButton*>("chooseChatBackground");
    require(file && file->isEnabled(), "Original background file action missing");
    const auto links = file->parentWidget()->findChildren<QPushButton*>(
        QString(), Qt::FindDirectChildrenOnly);
    require(links.size() == 2, "Original background link structure changed");
    auto* gallery = links.front() == file ? links.back() : links.front();
    require(gallery != file && !gallery->isEnabled(), "Unavailable Gallery capability changed");
    caption("lng_settings_bg_from_gallery", gallery->text(), gallery->font());
    caption("lng_settings_bg_from_file", file->text(), file->font());
    auto* tile = page->findChild<QCheckBox*>("tileChatBackground");
    require(tile && !tile->isEnabled(), "Owned no-background tile capability changed");
    caption("lng_settings_bg_tile", tile->text(), tile->font());
    const std::pair<const char*, const char*> radio_keys[] = {
        {"lng_settings_send_enter", "sendWithEnter"},
        {"lng_settings_send_ctrlenter", "sendWithCtrlEnter"},
        {"lng_settings_chat_quick_action_reply", "doubleClickReply"},
        {"lng_settings_chat_quick_action_react", "doubleClickReact"},
    };
    for (const auto& [key, name] : radio_keys) {
        auto* radio = page->findChild<QRadioButton*>(QString::fromLatin1(name));
        require(radio, "Original Chat Settings radio identity missing");
        caption(key, radio->text(), radio->font());
    }
    auto* shortcuts = page->findChild<NativeSettingsRow*>("chatKeyboardShortcuts");
    require(shortcuts, "Original keyboard shortcuts action missing");
    caption("lng_settings_shortcuts", shortcuts->label(), value_font(shortcuts));
    require(checked.size() == 13, "Chat Settings source-key coverage incomplete");
    capture(page, folder, "language-chat-settings-top");
    auto* scroll = page->findChild<QScrollArea*>();
    require(scroll, "Original Chat Settings scroll area missing");
    scroll->ensureWidgetVisible(shortcuts, 0, 24);
    qApp->processEvents(QEventLoop::AllEvents, 20);
    capture(page, folder, "language-chat-settings-messages");
    QSettings preferences;
    const bool previous_send = preferences.value("chat/send_on_enter", true).toBool();
    const auto previous_action = preferences.value("chat/double_click_action", "reply").toString();
    require(previous_action == "reply" || previous_action == "react", "Unexpected owned action fixture");
    auto* send = page->findChild<QRadioButton*>(previous_send ? "sendWithCtrlEnter" : "sendWithEnter");
    auto* action = page->findChild<QRadioButton*>(
        previous_action == "reply" ? "doubleClickReact" : "doubleClickReply");
    require(send && action, "Original preference controls missing");
    scroll->ensureWidgetVisible(send, 0, 24);
    send->click();
    action->click();
    const auto changed_action = previous_action == "reply" ? QStringLiteral("react") : QStringLiteral("reply");
    require(preferences.value("chat/send_on_enter", true).toBool() == !previous_send
        && preferences.value("chat/double_click_action", "reply").toString() == changed_action,
        "Translated controls changed the wrong preference identity");
    actions.close_all();
    page = open();
    send = page->findChild<QRadioButton*>(previous_send ? "sendWithCtrlEnter" : "sendWithEnter");
    action = page->findChild<QRadioButton*>(
        previous_action == "reply" ? "doubleClickReact" : "doubleClickReply");
    require(send && send->isChecked() && action && action->isChecked(),
        "Translated preferences did not survive reopening");
    send = page->findChild<QRadioButton*>(previous_send ? "sendWithEnter" : "sendWithCtrlEnter");
    action = page->findChild<QRadioButton*>(
        previous_action == "reply" ? "doubleClickReply" : "doubleClickReact");
    require(send && action, "Original preference restore controls missing");
    send->click();
    action->click();
    require(preferences.value("chat/send_on_enter", true).toBool() == previous_send
        && preferences.value("chat/double_click_action", "reply").toString() == previous_action,
        "Translated preference restore failed");
    require(read(folder.filePath("language-resources.json")) == cache,
        "Chat Settings operations modified the admitted language cache");
    write(folder.filePath("language-chat-settings-witness.json"), QJsonDocument(QJsonObject{
        {"passed", true}, {"captions", checked}, {"source_key_count", checked.size()},
        {"preference_identity_preserved", true}, {"cache_unchanged", true},
        {"gallery_still_disabled", true}, {"owned_background_tile_disabled", true}}).toJson());
    actions.close_all();
}

void verify_media_language(const LanguagePacksSmokeActions& actions, const QDir& folder) {
    require(bool(actions.open_media), "Media language action missing");
    const auto expected = QJsonDocument::fromJson(read(folder.filePath("language-media-expected.json"))).object();
    require(expected.size() == 14, "Owned media language expectations missing");
    const auto value = [&](const char* key) {
        require(expected.contains(key) && expected.value(key).isString(), "Media source-key expectation missing");
        return expected.value(key).toString();
    };
    const auto cache = read(folder.filePath("language-resources.json"));
    QPointer<QDialog> page = actions.open_media();
    require(page && page->isVisible() && page->accessibleDescription().startsWith("Explicit fixture"),
        "Media localization must use explicit no-hardware controls");
    auto* devices = actions.host->findChild<NativeMediaDevices*>("nativeMediaDevices");
    require(devices && devices->setPreviewDevices(NativeMediaDeviceKind::Playback,
        devices->devices(NativeMediaDeviceKind::Playback)), "Media device model is not isolated from hardware");
    const auto title = [](QDialog* dialog) -> QLabel* {
        if (auto* header = dialog->findChild<QLabel*>("nativeSettingsHeaderTitle")) {
            return header;
        }
        return dialog->findChild<QLabel*>("mediaDevicePickerTitle");
    };
    auto* heading = title(page);
    require(heading && heading->text() == value("lng_settings_section_devices"),
        "Published media title did not reach the actual page");
    QJsonArray checked;
    const auto glyphs = [&](const char* key, const QString& text, const QFont& font) {
        require(text == value(key), "Actual media caption differs from admitted source key");
        const auto visible = text.isEmpty() || renderable_glyphs(text, font, folder,
            QString::fromLatin1(key), "language-media-glyphs-");
        require(visible, "Actual media caption has unavailable glyphs");
        checked.push_back(QJsonObject{{"key", QString::fromLatin1(key)}, {"text", text},
            {"explicit_empty", text.isEmpty()}, {"glyphs_renderable", visible}});
    };
    glyphs("lng_settings_section_devices", heading->text(), heading->font());
    for (const auto* key : {"lng_settings_call_section_output", "lng_settings_call_section_input",
            "lng_settings_devices_calls", "lng_settings_call_camera", "lng_settings_call_section_other"}) {
        auto* section = page->findChild<QLabel*>(QString::fromLatin1(key));
        require(section, "Actual media source section missing");
        glyphs(key, section->text(), section->font());
    }
    NativeSettingsRow* playback = nullptr;
    int device_rows = 0;
    for (auto* row : page->findChildren<NativeSettingsRow*>()) {
        const auto setting = row->property("mediaDeviceKey").toString();
        if (setting.isEmpty()) {
            continue;
        }
        ++device_rows;
        const auto* key = setting.contains("playback")
            ? "lng_settings_call_output_device" : "lng_settings_call_input_device";
        glyphs(key, row->label(), row->font());
        require(row->value() == value("lng_settings_call_device_default"),
            "Actual media Default value ignored current language or empty-ID semantics");
        if (setting == "media/playback_device") {
            playback = row;
        }
    }
    require(device_rows == 5 && playback, "Actual media device rows missing");
    auto* same = page->findChild<QPushButton*>("mediaSameDevicesToggle");
    auto* same_row = page->findChild<NativeSettingsRow*>("mediaSameDevicesRow");
    require(same && same_row && same->accessibleName() == value("lng_settings_devices_calls_same"),
        "Media same-device accessibility caption did not use its source key");
    glyphs("lng_settings_devices_calls_same", same_row->label(), same_row->font());
    auto* accept = page->findChild<NativeSettingsRow*>("mediaAcceptCalls");
    auto* system = page->findChild<NativeSettingsRow*>("mediaSystemSoundPreferences");
    require(accept && system, "Actual media call/system rows missing");
    glyphs("lng_settings_call_accept_calls", accept->text(), accept->font());
    require(accept->accessibleName() == value("lng_settings_call_accept_calls"),
        "Media call authorization row kept an old explicit accessible name");
    auto* accept_toggle = accept->findChild<QPushButton*>();
    require(accept_toggle && accept_toggle->accessibleName() == value("lng_settings_call_accept_calls"),
        "Media authorization accessible caption differs from displayed text");
    glyphs("lng_settings_call_open_system_prefs", system->label(), system->font());
    capture(page, folder, "language-media-settings");
    const auto open_picker = [&]() -> QDialog* {
        playback->click();
        auto* picker = actions.active();
        require(picker && picker->objectName() == "mediaDevicePickerModal", "Actual media picker missing");
        auto* picker_title = title(picker);
        require(picker_title && picker_title->text() == value("lng_settings_call_output_device"),
            "Device picker title did not retain the displayed source key");
        auto* ok = picker->findChild<QPushButton*>("ghost");
        require(ok, "Actual device picker completion missing");
        glyphs("lng_box_ok", ok->text(), ok->font());
        return picker;
    };
    const auto option = [](QDialog* picker, const QByteArray& id) -> NativeRadioButton* {
        for (auto* radio : picker->findChildren<NativeRadioButton*>("mediaDeviceOption")) {
            if (radio->property("mediaDeviceId").toByteArray() == id) {
                return radio;
            }
        }
        return nullptr;
    };
    auto* picker = open_picker();
    auto* system_default = option(picker, {});
    require(system_default && system_default->isChecked()
        && system_default->accessibleName() == value("lng_settings_call_device_default"),
        "Actual device picker Default or selection changed");
    glyphs("lng_settings_call_device_default", system_default->accessibleName(), system_default->font());
    auto* headphone = option(picker, "preview-headphones");
    require(headphone && headphone->accessibleName() == "USB Headphones", "Device metadata was translated");
    capture(picker, folder, "language-media-device-picker");
    headphone->click();
    QSettings preferences;
    require(preferences.value("media/playback_device").toByteArray() == "preview-headphones"
        && playback->value() == "USB Headphones", "Translated device choice lost its original persistent ID");
    picker = open_picker();
    require(devices->setPreviewDevices(NativeMediaDeviceKind::Playback,
        {{"preview-speakers", "Built-in Speakers"}}), "Owned device removal failed");
    qApp->processEvents();
    auto* unavailable = picker->findChild<QLabel*>("mediaDeviceUnavailable");
    require(unavailable, "Disconnected selected device lost its source section");
    glyphs("lng_settings_devices_inactive", unavailable->text(), unavailable->font());
    headphone = option(picker, "preview-headphones");
    require(headphone && !headphone->isEnabled() && headphone->isChecked()
        && headphone->accessibleName() == "USB Headphones"
        && preferences.value("media/playback_device").toByteArray() == "preview-headphones",
        "Translated inactive presentation changed original device identity");
    capture(picker, folder, "language-media-device-unavailable");
    require(devices->setPreviewDevices(NativeMediaDeviceKind::Playback,
        {{"preview-speakers", "Built-in Speakers"}, {"preview-headphones", "USB & DAC"}}),
        "Owned device reconnect failed");
    qApp->processEvents();
    headphone = option(picker, "preview-headphones");
    require(headphone && headphone->isEnabled() && headphone->isChecked()
        && headphone->text() == "USB && DAC" && headphone->accessibleName() == "USB & DAC"
        && playback->value() == "USB & DAC" && !picker->findChild<QLabel*>("mediaDeviceUnavailable"),
        "Translated picker changed live original names, mnemonic escaping or stable IDs");
    capture(picker, folder, "language-media-device-reconnected");
    picker->findChild<QPushButton*>("ghost")->click();
    same->click();
    auto* overrides = page->findChild<QWidget*>("mediaCallOverrides");
    require(overrides && wait_for([&] { return overrides->height() == 76; }),
        "Localized same-device action did not reveal real override controls");
    capture(page, folder, "language-media-call-overrides");
    require(read(folder.filePath("language-resources.json")) == cache,
        "Device-local actions modified the selected language cache");
    actions.close_all();
    page = actions.open_media();
    auto* reopened = page ? page->findChild<NativeSettingsRow*>("mediaPlaybackDevice") : nullptr;
    require(reopened && reopened->value() == "USB & DAC"
        && preferences.value("media/playback_device").toByteArray() == "preview-headphones",
        "Localized device page did not retain actual local selection on reopen");
    actions.close_all();
    write(folder.filePath("language-media-witness.json"), QJsonDocument(QJsonObject{
        {"passed", true}, {"captions", checked}, {"source_key_count", 14},
        {"device_id", "preview-headphones"}, {"device_name", "USB & DAC"},
        {"explicit_hardware_fixture", true}, {"hardware_acceptance", false},
        {"cache_unchanged", true}, {"reopened_selection", true}}).toJson());
}

void verify_tags(const LanguagePacksSmokeActions& actions, const QDir& folder) {
    verify_bundled_han_font(folder);
    const QDate date(2026, 5, 9);
    const QTime time(12, 34);
    const auto clock = QLocale().toString(time, QLocale::ShortFormat);
    const auto prefix = QString::fromUtf8("时间:") + clock + QString::fromUtf8(" 日期:");
    require(nativeBusinessDateTime(QDateTime(date, time), date) == prefix + "9/May"
        && nativeBusinessDateTime(QDateTime(QDate(2020, 5, 9), time), date) == prefix + "9/May/2020"
        && nativeBusinessTime(1500, true) == QString::fromUtf8("次日 01:00"),
        "Published Business date/time tags, reordered values or invalid month fallback changed");
    const std::map<std::string, std::string> arguments{{"name", "Owned {name}"}};
    require(native_language_format("lng_fixture_tag_bad", "Original {name}", arguments) == "Base Owned {name}"
        && native_language_format("lng_fixture_tag_base_empty", "Original {name}", arguments).isEmpty()
        && native_language_format("lng_fixture_tag_selected_empty", "Original {name}", arguments).isEmpty()
        && native_language_format("lng_fixture_tag_repeat", "Original {name}", arguments) == "Original Owned {name}"
        && native_language_format("lng_fixture_tag_omit", "Original {name}", arguments) == "Fixed"
        && native_language_format("lng_fixture_tag_data", "Original {name}", arguments) == "Owned {name} / Value"
        && native_language_format("lng_fixture_empty", "Original {name}", arguments).isEmpty(),
        "Published malformed/omitted/owned/empty tag behavior changed after actual restart");
    QFont latin_only("Open Sans");
    latin_only.setPixelSize(14);
    latin_only.setStyleStrategy(QFont::NoFontMerging);
    require(!renderable_glyphs(QString::fromUtf8("时间 日期"), latin_only, folder, "open-sans-control"),
        "Owned Latin-only font control did not detect missing Chinese glyphs");
    QPointer<QDialog> page = actions.open_away();
    require(page && !page->property("businessConfigurationLocalOnly").toBool(),
        "Actual entitled Away service path unavailable; fixture is not a local preview");
    auto* enabled = page->findChild<NativeSettingsRow*>("businessAutomationEnabled");
    auto* toggle = enabled ? enabled->findChild<QPushButton*>() : nullptr;
    auto* custom = page->findChild<NativeRadioButton*>("businessAwaySchedule_2");
    auto* always = page->findChild<NativeRadioButton*>("businessAwaySchedule_0");
    auto* start = page->findChild<NativeSettingsRow*>("businessAwayStart");
    auto* end = page->findChild<NativeSettingsRow*>("businessAwayEnd");
    require(enabled && toggle && custom && always && always->isChecked() && start && end && !toggle->isChecked(),
        "Actual initial Away/date controls missing");
    enabled->click();
    require(wait_for([&] { return custom->isVisible(); }), "Enabled Away schedule did not become visible");
    custom->click();
    require(wait_for([&] { return start->isVisible() && end->isVisible(); }), "Actual custom date rows hidden");
    const auto fully_visible = [](QWidget* row) {
        const auto interior = row->rect().adjusted(1, 1, -1, -1);
        return !interior.isEmpty() && QRegion(interior).subtracted(row->visibleRegion()).isEmpty();
    };
    require(wait_for([&] {
        for (auto* parent = end->parentWidget(); parent; parent = parent->parentWidget()) {
            if (auto* scroll = qobject_cast<QScrollArea*>(parent)) {
                scroll->ensureWidgetVisible(end, 0, 12);
                break;
            }
        }
        const auto animations = page->findChildren<QAbstractAnimation*>();
        return toggle->isChecked() && fully_visible(start) && fully_visible(end)
            && std::all_of(animations.begin(), animations.end(), [](const auto* animation) {
                return animation->loopCount() < 0 || animation->state() != QAbstractAnimation::Running;
            });
    }), "Actual date rows did not finish revealing inside the viewport");
    for (auto* row : {start, end}) {
        require(row->value().startsWith(QString::fromUtf8("时间:"))
            && row->value().contains(QString::fromUtf8(" 日期:")) && !row->value().contains('{'),
            "Published tags did not reach the actual visible Away date rows");
        require(renderable_glyphs(row->value(), value_font(row), folder,
                    row == start ? "away-start" : "away-end"),
            "Actual Chinese Away date glyphs are unavailable");
    }
    capture(page, folder, "language-business-date-tags");
    write(folder.filePath("language-tags-witness.json"), QJsonDocument(QJsonObject{
        {"passed", true}, {"start", start->value()}, {"end", end->value()},
        {"fixed", prefix + "9/May"}, {"service_available", true},
        {"glyphs_renderable", true}, {"missing_glyph_control_rejected", true},
        {"fixture", "Trusted language catalogue and entitled owned test account; no production privilege grant"}}).toJson());
    always->click();
    enabled->click();
    actions.close_all();
}
void verify_plurals(const LanguagePacksSmokeActions& actions, const QDir& folder) {
    require(bool(actions.select_conversation), "Real plural peer selection missing");
    const auto& resources = native_language_resources().snapshot();
    const auto selected = std::find_if(resources.packs.begin(), resources.packs.end(), [](const auto& pack) {
        return pack.language.language_code == "zh-CN";
    });
    require(selected != resources.packs.end() && selected->language.plural_code == "ru",
        "Plural fixture did not retain the service descriptor independently from display language");
    const auto peers = QJsonDocument::fromJson(read(folder.filePath("language-plural-peers.json"))).array();
    require(peers.size() == 2, "Actual service plural peers missing");
    QJsonArray rows;
    for (const auto& value : peers) {
        const auto peer = value.toObject();
        const auto id = peer.value("conversation_id").toString();
        const auto kind = peer.value("peer_kind").toString();
        const auto count = peer.value("participant_user_ids").toArray().size();
        const auto expected = kind == "group" ? QString::fromUtf8("2 位成员") : QString::fromUtf8("1 位订阅者");
        require(!id.isEmpty() && ((kind == "group" && count == 2) || (kind == "channel" && count == 1)),
            "Plural peers did not originate from the expected real memberships");
        actions.select_conversation(id);
        auto* title = actions.host->findChild<QLabel*>("chatHeaderTitle");
        auto* subtitle = actions.host->findChild<QLabel*>("chatHeaderSubtitle");
        require(wait_for([&] {
            return title && subtitle && title->isVisible() && subtitle->isVisible()
                && title->text() == peer.value("title").toString() && subtitle->text() == expected;
        }), "Actual chat header did not render the published selected plural category");
        require(renderable_glyphs(subtitle->text(), subtitle->font(), folder, "plural-" + kind),
            "Actual member/subscriber header glyphs are unavailable");
        const auto capture_name = "language-plural-" + kind;
        capture(actions.host, folder, capture_name);
        rows.append(QJsonObject{{"conversation_id", id}, {"peer_kind", kind}, {"count", count},
            {"text", subtitle->text()}, {"glyphs_renderable", true}, {"capture", capture_name + ".png"}});
    }
    write(folder.filePath("language-plural-witness.json"), QJsonDocument(QJsonObject{
        {"passed", true}, {"language_code", "zh-CN"}, {"plural_code", "ru"}, {"rows", rows},
        {"fixture", "Owned catalogue separates language and plural rules; real service memberships"}}).toJson());
}
} // namespace

namespace {
void verify_default_language_return(const LanguagePacksSmokeActions& actions,
        const QDir& folder, const QString& scenario) {
    require(actions.open_login && actions.unauthenticated && actions.unauthenticated(),
        "Default return requires the actual guest login");
    const auto phase_path = folder.filePath("language-restart-phase.json");
    QPointer<QDialog> login = actions.open_login();
    require(login && login->isVisible(), "Actual guest intro missing");
    const auto phase = QFileInfo::exists(phase_path) ? QStringLiteral("restart") : QStringLiteral("initial");
    verify_intro(actions, folder, phase);
    auto* link = login->findChild<QPushButton*>("loginDefaultLanguageLink");
    if (phase == "restart") {
        const auto lineage = QJsonDocument::fromJson(read(phase_path)).object();
        const auto& saved = native_language_resources().snapshot();
        require(lineage.value("language_code").toString() == "en"
            && !lineage.value("nonce").toString().isEmpty()
            && lineage.value("parent_pid").toDouble() != double(QCoreApplication::applicationPid()),
            "Default return did not replace the actual process");
        require(saved.language_code == "en" && saved.publisher.empty() && saved.packs.empty() && !link,
            "English startup retained a translated pack or unnecessary return link");
        auto* manual = login->findChild<QPushButton*>("loginLanguageLink");
        require(manual && manual->isVisible() && manual->isEnabled(),
            "Visible replacement login lost its manual Language entry");
        manual->click();
        actions.host->setProperty("languageGuestEntryExercised", true);
        QPointer<QDialog> page = actions.active();
        require(wait_for([&] { return page && page->property("languageDirectoryReady").toBool(); }),
            "Manual public Language entry did not remain usable after default return");
        auto* english = choice(page, "en");
        auto* title = page->findChild<QLabel*>("nativeLanguageTitle");
        require(english && english->isChecked() && title && title->text() == "Language",
            "Real English picker did not restore its default choice");
        capture(page, folder, "language-default-cached-restart");
        actions.close_all();
        require(actions.pending() == 0, "Default restart retained a language worker");
        result(actions, folder, scenario, "restart", lineage);
        return;
    }
    const auto original = native_language_resources().snapshot();
    const auto original_bytes = cache_bytes(folder.filePath("language-resources.json"));
    require(original.language_code == "zh-CN" && !original.packs.empty()
        && original_bytes && !original_bytes->isEmpty(),
        "Default return did not begin with the verified non-English cache");
    auto* manual = login->findChild<QPushButton*>("loginLanguageLink");
    require(manual && manual->isVisible() && manual->isEnabled(), "Existing manual guest Language entry was removed");
    require(link && link->isVisible() && link->isEnabled() && link->text() == "Continue in English"
        && link->height() == 20 && manual->height() == 20,
        "Pinned original-English caption/action geometry missing");
    require(renderable_glyphs(link->text(), link->font(), folder, "default-return"),
        "Default-return caption has missing glyphs");
    capture(login, folder, "language-guest-entry");
    capture(login, folder, "language-default-return");
    const auto unchanged = [&] {
        require(native_language_resources().snapshot() == original
            && cache_bytes(folder.filePath("language-resources.json")) == original_bytes
            && !actions.host->property("languageRestartRequested").toBool(),
            "Unconfirmed, failed or stale default return changed the prior language");
    };
    if (scenario == "public-default-return-covered") {
        QPointer<QDialog> cover = actions.cover();
        require(cover && actions.active() == cover, "Actual guest login was not covered");
        link->click();
        actions.host->setProperty("languageGuestEntryExercised", true);
        qApp->processEvents();
        require(!login->property("languageDefaultReturnPending").toBool(), "Hidden owner opened a confirmation");
        unchanged();
        capture(cover, folder, "language-default-covered");
        actions.close_all();
        result(actions, folder, scenario, "parent");
        return;
    }
    bool confirmed = false;
    std::exception_ptr failure;
    QTimer prompt;
    QObject::connect(&prompt, &QTimer::timeout, [&] {
        if (confirmed || failure || !login || !login->property("languageDefaultReturnPending").toBool()) {
            return;
        }
        const QPointer<QDialog> confirmation = actions.active();
        if (!confirmation || confirmation == login) {
            return;
        }
        confirmed = true;
        try {
            capture(confirmation, folder, "language-default-confirm");
            if (scenario == "public-default-return-closed") {
                login->reject();
            } else if (scenario == "public-default-return-stale") {
                actions.invalidate();
            }
            if (confirmation && confirmation->isVisible()) {
                actions.choose(confirmation, scenario != "public-default-return-cancel");
            }
        } catch (...) {
            failure = std::current_exception();
            if (confirmation) {
                confirmation->reject();
            }
        }
    });
    prompt.start(5);
    link->click();
    actions.host->setProperty("languageGuestEntryExercised", true);
    prompt.stop();
    if (failure) {
        std::rethrow_exception(failure);
    }
    require(confirmed, "Actual source English action did not show its restart confirmation");
    if (scenario == "public-default-return") {
        require(actions.host->property("languageRestartRequested").toBool()
            && native_language_resources().snapshot().language_code == "en",
            "Confirmed default return did not launch the real replacement");
    } else {
        unchanged();
        if (scenario.endsWith("-failure")) {
            require(login && !login->property("languageDefaultReturnError").toString().isEmpty(),
                "Default-return save/launch failure was not reported");
            capture(login, folder, "language-default-error");
        }
        actions.close_all();
    }
    require(actions.pending() == 0, "Local default action started a language worker");
    result(actions, folder, scenario, "parent");
}
void verify_language_suggestion(const LanguagePacksSmokeActions& actions,
        const QDir& folder, const QString& scenario) {
    require(actions.unauthenticated && actions.unauthenticated(), "Suggestion requires the actual guest login");
    QPointer<QDialog> login = actions.active();
    if (!login || login->objectName() != "loginModal") {
        login = actions.open_login();
    }
    require(login && login->isVisible(), "Actual suggestion intro is missing");
    auto* manual = login->findChild<QPushButton*>("loginLanguageLink");
    require(manual && manual->isVisible() && manual->isEnabled() && manual->height() == 20,
        "Suggestion removed the existing manual Language entry");
    actions.host->setProperty("languageGuestEntryExercised", true);
    const auto phase_path = folder.filePath("language-restart-phase.json");
    const bool restarted = QFileInfo::exists(phase_path);
    verify_intro(actions, folder, restarted ? "restart" : "initial");
    if (restarted) {
        const auto lineage = QJsonDocument::fromJson(read(phase_path)).object();
        require(scenario == "public-suggestion" && lineage.value("language_code").toString() == "zh-CN"
            && !lineage.value("nonce").toString().isEmpty()
            && lineage.value("parent_pid").toDouble() != double(QCoreApplication::applicationPid()),
            "Suggestion did not replace the actual process");
        const auto& saved = native_language_resources().snapshot();
        require(saved.language_code == "zh-CN" && saved.packs.size() == 2,
            "Suggested selected/base cache did not restore");
        auto* english = login->findChild<QPushButton*>("loginDefaultLanguageLink");
        require(english && english->isVisible() && english->text() == "Continue in English"
            && !login->findChild<QPushButton*>("loginSuggestedLanguageLink"),
            "Non-English replacement lost original-English precedence");
        capture(login, folder, "language-suggestion-cached-restart");
        actions.close_all();
        require(wait_for([&] { return actions.pending() == 0; }), "Suggested replacement workers did not drain");
        result(actions, folder, scenario, "restart", lineage);
        return;
    }
    const auto previous = native_language_resources().snapshot();
    const auto previous_bytes = cache_bytes(folder.filePath("language-resources.json"));
    const auto unchanged = [&] {
        require(native_language_resources().snapshot() == previous
            && cache_bytes(folder.filePath("language-resources.json")) == previous_bytes
            && !actions.host->property("languageRestartRequested").toBool(),
            "Unconfirmed, failed or stale suggestion changed the previous language");
    };
    auto* link = login->findChild<QPushButton*>("loginSuggestedLanguageLink");
    if (scenario == "public-suggestion-priority") {
        auto* english = login->findChild<QPushButton*>("loginDefaultLanguageLink");
        require(previous.language_code == "zh-CN" && !link && english && english->isVisible()
            && english->text() == "Continue in English", "A provider hint displaced original English");
        capture(login, folder, "language-suggestion-english-priority");
        manual->click();
        const QPointer page(actions.active());
        require(wait_for([&] { return page && page->property("languageDirectoryReady").toBool(); }),
            "Manual language selection stopped working with a configured suggestion");
        actions.close_all();
        require(wait_for([&] { return actions.pending() == 0; }), "Priority workers did not drain");
        unchanged();
        result(actions, folder, scenario, "parent");
        return;
    }
    require(previous.language_code == "en" && link, "Primary English suggestion control is missing");
    if (scenario == "public-suggestion-directory-closed") {
        require(wait_for([&] { return QFileInfo::exists(folder.filePath("language-suggestion-held")); }),
            "The actual suggestion response was not held");
        login->reject();
        write(folder.filePath("language-suggestion-release"), "release");
        actions.close_all();
        require(wait_for([&] { return actions.pending() == 0; }), "Closed suggestion discovery did not drain");
        unchanged();
        result(actions, folder, scenario, "parent");
        return;
    }
    require(wait_for([&] { return link->property("languageSuggestionReady").toBool(); }),
        "Actual optional suggestion discovery did not finish");
    if (scenario == "public-suggestion-empty" || scenario == "public-suggestion-private"
        || scenario == "public-suggestion-legacy") {
        require(!link->isVisible() && !login->findChild<QPushButton*>("loginDefaultLanguageLink"),
            "Absent/private/unsupported suggestion became a fabricated link");
        capture(login, folder, "language-suggestion-unavailable");
        manual->click();
        const QPointer page(actions.active());
        require(wait_for([&] { return page && page->property("languageDirectoryReady").toBool(); }),
            "Optional suggestion failure blocked manual language selection");
        actions.close_all();
        require(wait_for([&] { return actions.pending() == 0; }), "Optional suggestion workers did not drain");
        unchanged();
        result(actions, folder, scenario, "parent");
        return;
    }
    const auto caption = QString::fromUtf8(read(folder.filePath("language-suggestion-caption")));
    require(link->isVisible() && link->isEnabled() && link->height() == 20
        && link->property("languageCode").toString() == "zh-CN" && link->text() == caption
        && link->accessibleName() == caption, "Suggested link lost the actual source caption or geometry");
    require(renderable_glyphs(caption, link->font(), folder, "suggestion"), "Suggested caption has missing glyphs");
    capture(login, folder, "language-suggestion-entry");
    if (scenario == "public-suggestion-covered") {
        const QPointer cover(actions.cover());
        require(cover && actions.active() == cover, "The actual suggestion owner was not covered");
        link->click();
        qApp->processEvents();
        require(!login->property("languageSuggestionConfirmationPending").toBool(),
            "A covered suggestion owner opened a confirmation");
        unchanged();
        actions.close_all();
    } else if (scenario == "public-suggestion-pack-closed") {
        link->click();
        require(wait_for([&] { return QFileInfo::exists(folder.filePath("language-suggestion-held")); }),
            "The actual suggested pack response was not held");
        login->reject();
        write(folder.filePath("language-suggestion-release"), "release");
        actions.close_all();
        require(wait_for([&] { return actions.pending() == 0; }), "Closed suggested pack load did not drain");
        unchanged();
    } else {
        bool confirmed = false;
        std::exception_ptr failure;
        QTimer prompt;
        QObject::connect(&prompt, &QTimer::timeout, [&] {
            if (confirmed || failure || !login || !login->property("languageSuggestionConfirmationPending").toBool()) {
                return;
            }
            const QPointer<QDialog> confirmation(actions.active());
            if (!confirmation || confirmation == login) {
                return;
            }
            confirmed = true;
            try {
                capture(confirmation, folder, "language-suggestion-confirm");
                if (scenario == "public-suggestion-closed") {
                    login->reject();
                } else if (scenario == "public-suggestion-stale") {
                    actions.invalidate();
                } else if (scenario == "public-suggestion-config-changed") {
                    auto* port = login->findChild<QSpinBox*>("loginPort");
                    require(port, "Actual suggestion connection control is missing");
                    port->setValue(port->value() == 65535 ? 1 : port->value() + 1);
                }
                if (confirmation && confirmation->isVisible()) {
                    actions.choose(confirmation, scenario != "public-suggestion-cancel");
                }
            } catch (...) {
                failure = std::current_exception();
                if (confirmation) {
                    confirmation->reject();
                }
            }
        });
        prompt.start(5);
        link->click();
        require(wait_for([&] { return confirmed || failure; }), "Suggested resources did not reach explicit confirmation");
        prompt.stop();
        if (failure) {
            std::rethrow_exception(failure);
        }
        if (scenario == "public-suggestion") {
            require(actions.host->property("languageRestartRequested").toBool()
                && native_language_resources().snapshot().language_code == "zh-CN",
                "Confirmed suggestion did not launch the real replacement");
        } else {
            unchanged();
            if (scenario.endsWith("-failure")) {
                require(login && !login->property("languageSuggestionError").toString().isEmpty(),
                    "Suggested save/launch failure was not visible");
                capture(login, folder, "language-suggestion-error");
            }
            actions.close_all();
        }
    }
    require(wait_for([&] { return actions.pending() == 0; }), "Suggested language workers did not drain");
    if (scenario != "public-suggestion") {
        unchanged();
    }
    result(actions, folder, scenario, "parent");
}

} // namespace

void verify_language_packs(const LanguagePacksSmokeActions& actions) {
    require(actions.host && !actions.evidence.isEmpty(), "Owned language workflow missing");
    const QDir folder(actions.evidence);
    const auto original_scenario = QString::fromUtf8(read(folder.filePath("language-case"))).trimmed();
    if (original_scenario.startsWith("public-suggestion")) {
        verify_language_suggestion(actions, folder, original_scenario);
        return;
    }
    if (original_scenario.startsWith("public-default-return")) {
        verify_default_language_return(actions, folder, original_scenario);
        return;
    }
    const auto public_access = original_scenario.startsWith("public-");
    const auto scenario = original_scenario == "public-default-closed" ? QStringLiteral("empty")
        : original_scenario == "public-legacy" ? QStringLiteral("success")
        : public_access ? original_scenario.mid(7) : original_scenario;
    if (public_access) {
        require(actions.unauthenticated && actions.unauthenticated(), "Public language workflow began with an identity");
    }
    const auto restart_phase = folder.filePath("language-restart-phase.json");
    if (QFileInfo::exists(restart_phase)) {
        const auto lineage = QJsonDocument::fromJson(read(restart_phase)).object();
        const auto code = lineage.value("language_code").toString();
        require(!lineage.value("nonce").toString().isEmpty()
            && lineage.value("parent_pid").toDouble() != double(QCoreApplication::applicationPid()),
            "Restart did not replace the process");
        require(QString::fromStdString(native_language_resources().snapshot().language_code) == code,
            "Startup did not restore the selected language");
        if (scenario.startsWith("update")) {
            const auto& saved = native_language_resources().snapshot();
            require(saved.packs.size() == 2, "Updated base chain missing after restart");
            for (const auto& pack : saved.packs) {
                require(pack.language.version == (pack.language.language_code == "en" ? 7u : 3u),
                    "Restart did not retain the final selected/base versions");
            }
            require(native_language_text("lng_fixture_deleted", "Original") == "Base restored"
                && native_language_text("lng_fixture_base_update", "Original") == "New base"
                && native_language_text("lng_fixture_empty", "Original").isEmpty(),
                "Deleted override, explicit empty or base update was lost after restart");
        }
        QPointer<QDialog> page = actions.open_page();
        if (public_access) {
            require(wait_for([&] { return page && page->property("languageDirectoryReady").toBool(); }),
                "Actual public directory did not reload after replacement");
            verify_intro(actions, folder, "restart");
        }
        auto* title = page ? page->findChild<QLabel*>("nativeLanguageTitle") : nullptr;
        auto* selected = page ? choice(page, code) : nullptr;
        const auto expected = code == "en" ? QStringLiteral("Language") : QString::fromUtf8("\xe8\xaf\xad\xe8\xa8\x80");
        const auto legacy = original_scenario == "public-legacy";
        const auto expected_title = code == "en" || legacy ? expected : QString::fromUtf8("可用语言");
        require(title && title->text() == expected_title && selected && selected->isChecked(),
            "Pre-login cached language did not reach the actual title/current choice");
        require(renderable_glyphs(title->text(), title->font(), folder, "title"),
            "Actual cached language title glyphs are unavailable");
        auto* search = page->findChild<QLineEdit*>("languageSearchInput");
        const auto expected_search = code == "en" || legacy ? QStringLiteral("Search") : QString::fromUtf8("搜索语言");
        require(search && search->placeholderText() == expected_search && search->accessibleName() == expected_search,
            "Actual language search lost its pinned source key, fallback or accessible caption");
        require(renderable_glyphs(search->placeholderText(), search->font(), folder, "search",
            "language-control-glyphs-"), "Actual language search caption glyphs are unavailable");
        write(folder.filePath("language-caption-binding.json"), QJsonDocument(QJsonObject{
            {"language_code", code}, {"title_key", "lng_languages"}, {"title", title->text()},
            {"search_key", "lng_participant_filter"}, {"search", search->placeholderText()},
            {"accessible_name", search->accessibleName()}, {"legacy_catalogue", legacy}}).toJson());
        capture(page, folder, "language-cached-restart");
        actions.close_all();
        if (public_access) {
            require(wait_for([&] { return actions.pending() == 0; }), "Public replacement workers did not drain");
            result(actions, folder, original_scenario, "restart", lineage);
            return;
        }
        actions.connect();
        QPointer<QDialog> settings = actions.open_settings();
        require(settings, "Restart Settings page missing");
        NativeSettingsRow* language = nullptr;
        for (auto* row : settings->findChildren<NativeSettingsRow*>("settingsHubRow")) {
            if (row->property("nativeSettingsIcon").toString() == "language") {
                language = row;
            }
        }
        require(language && language->label() == expected
            && language->value() == (code == "en" ? QStringLiteral("English") : QString::fromUtf8("\xe7\xae\x80\xe4\xbd\x93\xe4\xb8\xad\xe6\x96\x87")),
            "Restart lost the actual Settings source-key label or native language value");
        require(renderable_glyphs(language->value(), value_font(language), folder, "settings-language"),
            "Actual Settings language value glyphs are unavailable");
        capture(settings, folder, "language-settings-restart");
        actions.close_all();
        if (scenario == "tags") {
            verify_tags(actions, folder);
        }
        if (scenario == "media" || scenario == "media-base"
                || scenario == "media-fallback" || scenario == "media-empty") {
            verify_media_language(actions, folder);
        }
        if (scenario == "notifications" || scenario == "notifications-base"
                || scenario == "notifications-fallback" || scenario == "notifications-empty") {
            verify_notification_language(actions, folder);
        }
        if (scenario == "chat-settings" || scenario == "chat-settings-base"
                || scenario == "chat-settings-fallback" || scenario == "chat-settings-empty") {
            verify_chat_settings_language(actions, folder);
        }
        if (scenario == "plurals") {
            verify_plurals(actions, folder);
        }
        require(wait_for([&] { return actions.pending() == 0; }), "Restart language workers did not drain");
        result(actions, folder, original_scenario, "restart", lineage);
        return;
    }

    const auto original = native_language_resources().snapshot();
    const auto old_cache = cache_bytes(folder.filePath("language-resources.json"));
    if (public_access) {
        require(!QFileInfo::exists(folder.filePath("language-resources.json"))
            && original.language_code == "en" && original.packs.empty(),
            "Public first-install workflow used a preexisting language cache");
    }
    const auto unchanged = [&] {
        require(native_language_resources().snapshot() == original
            && cache_bytes(folder.filePath("language-resources.json")) == old_cache,
            "Unconfirmed, failed or stale selection changed resources or durable choice");
    };
    QPointer<QDialog> page = actions.open_page();
    require(page, "Actual native language page missing");
    if (public_access) {
        verify_intro(actions, folder, "initial");
    }
    if (scenario == "directory-closed") {
        require(wait_for([&] { return QFileInfo::exists(folder.filePath("language-directory-held")); }),
            "Actual directory request was not held");
        actions.close_all();
        write(folder.filePath("language-directory-release"), "release");
        require(wait_for([&] { return actions.pending() == 0; }), "Closed directory worker did not drain");
        qApp->processEvents();
        unchanged();
        result(actions, folder, original_scenario, "parent");
        return;
    }
    require(wait_for([&] {
        return page && (page->property("languageDirectoryReady").toBool()
            || !page->property("languageErrorCode").toString().isEmpty());
    }), "Actual language directory did not complete");
    if (scenario == "directory-failure") {
        require(!page->property("languageDirectoryReady").toBool(), "Owned directory failure was confirmed");
        auto* retry = page->findChild<QPushButton*>("languageRetry");
        require(retry && retry->isVisible() && retry->isEnabled(), "Directory retry missing");
        unchanged();
        capture(page, folder, "language-directory-failure");
        retry->click();
        require(wait_for([&] { return page->property("languageDirectoryReady").toBool(); }), "Directory retry did not recover");
    }
    require(page->property("languageDirectoryReady").toBool(), "Actual language directory failed");
    auto* english = choice(page, "en");
    require(english, "Original English choice missing");
    if (scenario == "empty") {
        require(page->findChildren<NativeRadioButton*>("languageChoice").size() == 1 && english->isChecked(),
            "Empty service advertised fictitious published languages");
        capture(page, folder, "language-empty");
        actions.close_all();
        unchanged();
        result(actions, folder, original_scenario, "parent");
        return;
    }
    auto* chinese = choice(page, "zh-CN");
    require(chinese && page->findChildren<NativeRadioButton*>("languageChoice").size() == 2,
        "Actual two-language publication did not replace the static list");
    QFont font("Open Sans");
    font.setPixelSize(13);
    require(chinese->height() == 18+2*QFontMetrics(font).height(), "Pinned two-line language row geometry changed");
    auto* search = page->findChild<QLineEdit*>("languageSearchInput");
    require(search && search->height() == 32, "Actual native language search missing");
    search->setText("chinese");
    require(!chinese->isHidden() && english->isHidden(), "English-name search did not filter actual directory");
    search->setText(QString::fromUtf8("\xe7\xae\x80\xe4\xbd\x93"));
    require(!chinese->isHidden(), "Native-name search lost Unicode");
    search->setText("owned-no-language-match");
    require(page->findChild<QLabel*>("languageEmpty")->isVisible(), "No-result state missing");
    search->clear();
    capture(page, folder, "language-initial");
    const auto code = scenario == "english" ? QStringLiteral("en") : QStringLiteral("zh-CN");
    if (scenario == "update-current") {
        chinese->click();
        qApp->processEvents();
        require(actions.pending() == 0 && !page->property("languageConfirmationPending").toBool()
            && !actions.host->property("languageRestartRequested").toBool(),
            "Current resources unnecessarily requested confirmation or restart");
        unchanged();
        actions.close_all();
        result(actions, folder, original_scenario, "parent");
        return;
    }
    if (scenario == "closed" || scenario == "covered" || scenario == "stale" || scenario == "config-changed") {
        choice(page, code)->click();
        require(wait_for([&] { return QFileInfo::exists(folder.filePath("language-pack-held")); }),
            "Actual full language request was not held");
        QPointer<QDialog> cover;
        if (scenario == "closed") {
            actions.close_all();
        } else if (scenario == "covered") {
            cover = actions.cover();
        } else if (scenario == "config-changed") {
            require(bool(actions.change_connection), "Public endpoint-change action missing");
            actions.change_connection();
        } else {
            actions.invalidate();
        }
        write(folder.filePath("language-pack-release"), "release");
        require(wait_for([&] { return actions.pending() == 0; }), "Held language worker did not drain");
        qApp->processEvents();
        unchanged();
        require(!actions.host->property("languageRestartRequested").toBool(), "Stale selection restarted the application");
        if (cover) {
            require(actions.active() == cover, "Covered language response replaced the active modal");
            capture(cover, folder, "language-covered");
        }
        actions.close_all();
        result(actions, folder, original_scenario, "parent");
        return;
    }
    const auto choose_language = [&](bool accept) {
        bool confirmed = false;
        std::exception_ptr failure;
        QTimer prompt;
        QObject::connect(&prompt, &QTimer::timeout, [&] {
            if (confirmed || failure || !page || !page->property("languageConfirmationPending").toBool()) {
                return;
            }
            auto* confirmation = actions.active();
            if (!confirmation || confirmation == page) {
                return;
            }
            confirmed = true;
            try {
                capture(confirmation, folder, accept ? "language-confirm" : "language-cancel");
                actions.choose(confirmation, accept);
            } catch (...) {
                failure = std::current_exception();
                confirmation->reject();
            }
        });
        prompt.start(5);
        auto* row = choice(page, code);
        require(row && row->isEnabled(), "Actual language activation unavailable");
        row->click();
        const auto completed = wait_for([&] {
            if (confirmed || failure || !page) {
                return true;
            }
            const auto* error = page->findChild<QLabel*>("languageStatus");
            return !page->property("languageRequestPending").toBool() && error && error->isVisible();
        });
        prompt.stop();
        require(completed, "Actual language activation did not complete");
        if (failure) {
            std::rethrow_exception(failure);
        }
        return confirmed;
    };
    if (scenario == "pack-failure" || scenario == "inconsistent"
            || scenario == "update-failure" || scenario == "update-future") {
        require(!choose_language(false), "Failed or inconsistent full language response reached confirmation");
        unchanged();
        require(!page->property("languageErrorCode").toString().isEmpty(), "Full language failure lost its error code");
        capture(page, folder, "language-pack-failure");
        if (scenario != "update-future") {
            require(choose_language(false), "Actual language retry did not recover");
        }
        unchanged();
    } else if (scenario == "directory-failure" || scenario == "cancel") {
        require(choose_language(false), "Source language confirmation missing");
        unchanged();
    } else if (scenario == "save-failure" || scenario == "restart-failure") {
        require(choose_language(true), "Language failure control did not reach the actual confirmation");
        unchanged();
        require(!actions.host->property("languageRestartRequested").toBool(), "Failed language transaction claimed restart");
        auto* error = page->findChild<QLabel*>("languageStatus");
        require(error && error->isVisible() && !error->text().isEmpty(), "Language transaction failure was hidden");
        capture(page, folder, "language-transaction-failure");
    } else {
        require(scenario == "success" || scenario == "english" || scenario == "update"
            || scenario == "update-base" || scenario == "update-full" || scenario == "tags" || scenario == "plurals"
            || scenario == "media" || scenario == "media-base"
            || scenario == "media-fallback" || scenario == "media-empty"
            || scenario == "notifications" || scenario == "notifications-base"
            || scenario == "notifications-fallback" || scenario == "notifications-empty"
            || scenario == "chat-settings" || scenario == "chat-settings-base"
            || scenario == "chat-settings-fallback" || scenario == "chat-settings-empty",
            "Unknown owned language scenario");
        require(choose_language(true) && actions.host->property("languageRestartRequested").toBool()
            && QFileInfo::exists(folder.filePath("language-restart-request.json")),
            "Actual language choice did not launch a replacement process");
        require(QString::fromStdString(native_language_resources().snapshot().language_code) == code,
            "Confirmed choice did not reach the active resources");
        result(actions, folder, original_scenario, "parent");
        return;
    }
    actions.close_all();
    require(wait_for([&] { return actions.pending() == 0; }), "Native language workers did not drain");
    result(actions, folder, original_scenario, "parent");
}

} // namespace telegram_like::client::app_desktop
