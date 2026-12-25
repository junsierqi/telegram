#include "app_desktop/localization/language_resources.h"
#include "app_desktop/accounts/authentication_controller.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QTemporaryDir>
#include <QtGlobal>
#include <iostream>
#include <stdexcept>

namespace {
namespace ui = telegram_like::client::app_desktop;
namespace language = telegram_like::client::localization;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

QByteArray read(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Cannot read owned cache");
    return file.readAll();
}

void write(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "Cannot write owned cache fixture");
}

ui::LanguageResourceSnapshot resources() {
    const language::LanguagePack english{{"en", "", "en", "English", "English", 7},
        {{"lng_close", "Close"}, {"lng_fixture_base", "Base"}, {"lng_fixture_empty", ""},
         {"lng_fixture_base_tag", "Base {name}"}, {"lng_fixture_bad_tag", "Base {name}"},
         {"lng_fixture_base_empty_tag", ""}, {"lng_fixture_selected_empty_tag", "Base {name}"}}};
    const language::LanguagePack chinese{{"zh-CN", "en", "zh", "Chinese", "Chinese", 3},
        {{"lng_close", "\xe5\x85\xb3\xe9\x97\xad"}, {"lng_fixture_tag", "{name} / Translated"},
         {"lng_fixture_bad_tag", "Bad {unexpected}"}, {"lng_fixture_repeated_tag", "{name}{name}"},
         {"lng_fixture_omitted_tag", "Fixed"}, {"lng_fixture_base_empty_tag", "Bad {unexpected}"},
         {"lng_fixture_selected_empty_tag", ""}}};
    return {std::string(64, 'a'), "zh-CN", {english, chinese}};
}

void verify_picker_caption() {
    const auto resolve = [](const ui::LanguageResourceSnapshot& snapshot) {
        ui::NativeLanguageResources active;
        QString error;
        require(active.apply(snapshot, error), "Owned language caption fixture was invalid");
        ui::native_language_resources() = active;
        return ui::native_language_picker_title();
    };
    auto legacy = resources();
    legacy.packs[1].strings["lng_settings_language"] = "Legacy settings caption";
    require(resolve(legacy) == "Legacy settings caption", "Legacy-only language caption was lost");
    auto canonical = legacy;
    canonical.packs[1].strings["lng_languages"] = "Canonical picker caption";
    require(resolve(canonical) == "Canonical picker caption", "Picker reused the Settings key over its canonical key");
    canonical.packs[1].strings["lng_languages"] = "";
    require(resolve(canonical).isEmpty(), "Explicit empty canonical caption was replaced by the legacy key");
    auto base = legacy;
    base.packs[0].strings["lng_languages"] = "Canonical base caption";
    require(resolve(base) == "Canonical base caption", "Canonical base lookup lost precedence over legacy fallback");
    require(resolve(resources()) == "Language", "Original English caption fallback changed");
    ui::native_language_resources() = {};
}

void verify_public_fetch() {
    const auto provider = telegram_like::client::backend::make_backend("project");
    require(provider && provider->user_id().empty() && provider->session_id().empty(),
        "Public resource control acquired an account identity");
    const auto cached = resources();
    const std::vector<language::LanguageDescriptor> directory{
        cached.packs[0].language, cached.packs[1].language};
    require(ui::fetch_language_resources(*provider, directory, "zh-CN", cached.publisher).error_code
            == "invalid_session",
        "Existing private resource fetch admitted an unauthenticated provider");
    const auto english = ui::fetch_public_language_resources(*provider, directory, "en", cached.publisher);
    require(english.ok && english.resources.language_code == "en" && english.resources.packs.empty(),
        "Public original English required an account or invented a resource pack");
    const auto loaded = ui::fetch_public_language_resources(
        *provider, directory, "zh-CN", cached.publisher, {}, cached);
    require(loaded.ok && loaded.resources.publisher == cached.publisher
        && loaded.resources.language_code == "zh-CN"
        && loaded.resources.packs == std::vector<language::LanguagePack>{cached.packs[1], cached.packs[0]},
        "Public cached selected/base chain lost admission or metadata");
    require(!ui::fetch_public_language_resources(*provider, directory, "zh-CN", "invalid", {}, cached).ok
        && !ui::fetch_public_language_resources(*provider, {directory[1]}, "zh-CN", cached.publisher, {}, cached).ok
        && ui::fetch_public_language_resources(*provider, directory, "de", cached.publisher, {}, cached).error_code
            == "support_unavailable",
        "Public malformed publisher, missing base or unknown language was admitted");
    for (const auto index : {0, 1}) {
        auto future = cached;
        ++future.packs[index].language.version;
        require(!ui::fetch_public_language_resources(*provider, directory, "zh-CN", cached.publisher, {}, future).ok,
            "Public cache rolled a future selected/base version back");
    }
    require(!ui::fetch_public_language_resources(*provider, directory, "zh-CN", cached.publisher,
        [] { return true; }, cached).ok && provider->user_id().empty() && provider->session_id().empty(),
        "Canceled public resource admission succeeded or changed identity");
}

void verify() {
    verify_picker_caption();
    verify_public_fetch();
    QTemporaryDir temporary;
    require(temporary.isValid(), "Owned cache directory unavailable");
    const auto path = QDir(temporary.path()).filePath("cache/language-resources.json");
    QString error;
    auto plural_snapshot = resources();
    plural_snapshot.packs[1].language.plural_code = "ru";
    plural_snapshot.packs[1].strings.insert({
        {"lng_members#one", "One {count}"}, {"lng_members#few", "Few {count}"},
        {"lng_members#many", "Many {count}"}});
    ui::NativeLanguageResources plural_active;
    const auto plural_path = QDir(temporary.path()).filePath("plural/cache.json");
    require(plural_active.save(plural_path, plural_snapshot, error), "Plural cache save failed");
    ui::NativeLanguageResources plural_restored;
    require(plural_restored.load(plural_path, error)
        && plural_restored.snapshot() == plural_snapshot
        && plural_restored.plural("lng_members", 2, "{count} member", "{count} members") == "Few 2"
        && plural_restored.plural("lng_members", 1001, "{count} member", "{count} members")
            == "One " + QLocale().toString(qulonglong(1001))
        && plural_restored.plural("lng_missing", 1, "{count} member", "{count} members") == "1 member",
        "Durable plural_code, category or local decimal presentation changed");
    ui::native_language_resources() = plural_restored;
    require(ui::native_language_plural("lng_members", 5, "{count} member", "{count} members") == "Many 5",
        "Global native plural wrapper lost actual resources");
    ui::native_language_resources() = {};
    ui::NativeLanguageResources active;
    require(active.load(path, error) && error.isEmpty() && active.snapshot().language_code == "en",
        "Missing cache did not use original English");
    const auto absent = ui::NativeLanguageResources::backup(path, error);
    require(absent && !absent->exists, "Missing cache backup was invented");
    const auto original = resources();
    const std::vector<language::LanguageDescriptor> descriptors{
        original.packs[0].language, original.packs[1].language};
    require(ui::language_resources_current(original, descriptors, original.publisher),
        "Current selected/base metadata was not recognized");
    auto updated_directory = descriptors;
    ++updated_directory[0].version;
    require(!ui::language_resources_current(original, updated_directory, original.publisher),
        "Base-only resource update was incorrectly treated as current");
    updated_directory = descriptors;
    ++updated_directory[1].version;
    require(!ui::language_resources_current(original, updated_directory, original.publisher)
        && !ui::language_resources_current(original, descriptors, std::string(64, 'b'))
        && !ui::language_resources_current(original, {}, original.publisher),
        "Selected/origin/missing-base update was incorrectly treated as current");
    require(active.save(path, original, error) && error.isEmpty(), "Valid complete resources did not save");
    const auto bytes = read(path);
    const auto backup = ui::NativeLanguageResources::backup(path, error);
    require(backup && backup->exists && backup->bytes == bytes, "Exact prior cache bytes not retained");
    ui::NativeLanguageResources restored;
    require(restored.load(path, error) && restored.snapshot() == original, "Reload lost publisher, versions or strings");
    require(restored.text("lng_close", "Fallback") == QString::fromUtf8("\xe5\x85\xb3\xe9\x97\xad")
        && restored.text("lng_fixture_base", "Fallback") == "Base"
        && restored.text("lng_fixture_empty", "Fallback").isEmpty()
        && restored.text("lng_unknown", "Original") == "Original", "Selected/base/empty/original text changed");
    const std::map<std::string, std::string> arguments{{"name", "Owned {name}"}};
    require(restored.format("lng_fixture_tag", "Original {name}", arguments) == "Owned {name} / Translated"
        && restored.format("lng_fixture_base_tag", "Original {name}", arguments) == "Base Owned {name}"
        && restored.format("lng_fixture_bad_tag", "Original {name}", arguments) == "Base Owned {name}"
        && restored.format("lng_fixture_base_empty_tag", "Original {name}", arguments).isEmpty()
        && restored.format("lng_fixture_selected_empty_tag", "Original {name}", arguments).isEmpty()
        && restored.format("lng_fixture_repeated_tag", "Original {name}", arguments) == "Original Owned {name}"
        && restored.format("lng_fixture_omitted_tag", "Original {name}", arguments) == "Fixed"
        && restored.format("lng_fixture_empty", "Original {name}", arguments).isEmpty()
        && restored.format("lng_unknown", "Original {name}", arguments) == "Original Owned {name}",
        "Selected/base/invalid/omitted/empty/original owned tag formatting changed");
    for (int fault = 0; fault != 9; ++fault) {
        auto invalid = original;
        invalid.packs[0].language.version = 8;
        invalid.packs[1].language.version = 4;
        if (fault == 0) {
            invalid.publisher = "not-a-publication-identity";
        } else if (fault == 1) {
            invalid.packs[0].language.base_language_code = "zh-CN";
        } else if (fault == 2) {
            invalid.packs.erase(invalid.packs.begin());
        } else if (fault == 3) {
            invalid.packs.push_back(invalid.packs.front());
        } else if (fault == 4) {
            invalid.packs[1].strings["bad key"] = "Bad";
        } else if (fault == 5) {
            invalid.packs[1].strings["lng_close"] = std::string("bad\0text", 8);
        } else if (fault == 6) {
            invalid.packs[1].strings["lng_close"] = std::string("\xed\xa0\x80", 3);
        } else if (fault == 7) {
            invalid.packs[1].strings["lng_close"] = std::string(language::max_language_string_bytes+1, 'x');
        } else {
            invalid.language_code = "absent";
        }
        require(!active.save(path, invalid, error) && !error.isEmpty()
            && active.snapshot() == original && read(path) == bytes, "Invalid update changed cache or active resources");
    }
    auto conflict = original;
    conflict.packs[1].strings["lng_close"] = "Conflicting version";
    require(!active.save(path, conflict, error) && read(path) == bytes, "Same-origin same-version conflict admitted");
    conflict.publisher = std::string(64, 'b');
    require(active.save(path, conflict, error), "Independent publisher incorrectly inherited another version history");
    require(ui::NativeLanguageResources::restore_file(path, *backup, error), "Exact previous file rollback failed");
    require(active.load(path, error) && active.snapshot() == original && read(path) == bytes, "Rollback changed original state");
    const auto directory = QDir(temporary.path()).filePath("cannot-replace-a-directory");
    require(QDir().mkpath(directory), "Owned failure directory unavailable");
    require(!active.save(directory, {}, error) && active.snapshot() == original && read(path) == bytes,
        "Failed atomic save changed active choice");
    auto malformed = QJsonDocument::fromJson(bytes).object();
    malformed.insert("version", true);
    const QList<QByteArray> invalid_files{QByteArray("{broken"), QByteArray("[]"),
        QJsonDocument(malformed).toJson(), QByteArray("{\"version\":1,\"publisher\":\"\",\"language_code\":\"en\",\"packs\":false}"),
        QByteArray(int(language::max_language_catalog_bytes+4097), 'x')};
    for (const auto& invalid : invalid_files) {
        write(path, invalid);
        require(!active.load(path, error) && active.snapshot() == original, "Malformed cache replaced active state");
    }
    auto invalid_unicode = bytes;
    invalid_unicode.replace("Chinese", "\\ud800");
    write(path, invalid_unicode);
    require(!active.load(path, error) && active.snapshot() == original, "Invalid UTF-16 cache metadata admitted");
    require(ui::NativeLanguageResources::restore_file(path, *backup, error), "Cache restore after malformed files failed");
    require(active.save(path, {}, error) && active.snapshot().language_code == "en"
        && active.text("lng_close", "Close") == "Close", "Original English reset failed");
    require(ui::NativeLanguageResources::restore_file(path, *absent, error) && !QFileInfo::exists(path),
        "Absent-cache rollback left a new preference file");
    ui::AccountConnection connection;
    connection.host = " Example.COM ";
    connection.port = 8787;
    const auto identity = ui::native_language_publisher(connection);
    connection.host = "example.com";
    require(identity.size() == 64 && ui::native_language_publisher(connection) == identity,
        "Canonical publication address changed identity");
    connection.tls = true;
    require(ui::native_language_publisher(connection) != identity, "Different transport shared publication identity");
    const auto secure = ui::native_language_publisher(connection);
    connection.insecure_skip_verify = true;
    require(ui::native_language_publisher(connection) != secure, "Different TLS trust shared publication identity");
    ui::native_language_resources() = restored;
    require(ui::native_language_text("lng_close", "Close") == restored.text("lng_close", "Close"),
        "Explicit global source-key lookup lost the selected resource");
    ui::native_language_resources() = {};
    std::cout << "[ok] atomic language cache/full-base/UTF-8/version/origin/empty/rollback/original controls\n";
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    try {
        verify();
        std::cout << "[qt-version] compile=" << QT_VERSION_STR << " runtime=" << qVersion() << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
