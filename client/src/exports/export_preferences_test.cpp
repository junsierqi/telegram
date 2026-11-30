#include "exports/export_preferences.h"
#include <QCoreApplication>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIODevice>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSettings>
#include <QTemporaryDir>
#include <QVariantMap>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>
namespace ex = telegram_like::client::exports;
namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
QByteArray bytes(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Fixture settings file not readable");
    return file.readAll();
}
bool allow_write = true;
bool read_fixture(QIODevice& device, QSettings::SettingsMap& map) {
    QDataStream stream(&device);
    stream >> map;
    return stream.status() == QDataStream::Ok;
}
bool write_fixture(QIODevice& device, const QSettings::SettingsMap& map) {
    if (!allow_write) return false;
    QDataStream stream(&device);
    stream << map;
    return stream.status() == QDataStream::Ok;
}
}
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try {
        QTemporaryDir temp;
        require(temp.isValid(), "Isolated preferences directory failed");
        const auto path = temp.filePath("exports.ini");
        const auto destination = temp.filePath("not-created & export folder");
        const auto normalized = QDir::cleanPath(destination) + '/';
        const ex::PreferenceOwner a{"fixture/a//b", "alice"}, b{"fixture/a/b", "alice"},
                                  c{"fixture/a//b", "bob"};
        const auto ka = ex::preference_key(a), kb = ex::preference_key(b),
                   kc = ex::preference_key(c);
        require(ka != kb && ka != kc && kb != kc, "Exact scope/actor keys collided");
        require(ka == ex::preference_key(a)
                && QRegularExpression("^exports/[0-9a-f]{64}/settings$").match(ka).hasMatch(),
                "Preference key is unstable, partial or contains raw owner path");
        require(ex::preference_key({"", "alice"}) != ka
                && ex::preference_key({"x", ""}).isEmpty(), "Empty owner semantics wrong");
        ex::ExportPreferences first{{}, destination};
        first.options.format = ex::Format::Both;
        first.options.media_size_limit = 12 * ex::mebibyte;
        ex::ExportPreferences second{{}, destination};
        second.options.types = 0;
        second.options.media_types = 0;
        second.options.format = ex::Format::Json;
        {
            QSettings settings(path, QSettings::IniFormat);
            const auto defaults = ex::read_preferences(settings, a, destination);
            require(defaults.options == ex::ExportOptions{} && defaults.directory == normalized,
                    "Missing preferences did not preserve source defaults/normalized path");
            require(!QFileInfo::exists(destination), "Reading defaults created export directory");
            const auto legacy = "exports/" + QString::fromUtf8(QJsonDocument(
                QJsonArray{a.account_scope, a.actor}).toJson(QJsonDocument::Compact)) + "/settings";
            settings.setValue(legacy, QVariantMap{{"types", 0}});
            require(ex::read_preferences(settings, a, destination).options == ex::ExportOptions{},
                    "Unverifiable ambiguous legacy key was imported");
            require(ex::write_preferences(settings, a, first)
                    && ex::write_preferences(settings, b, second)
                    && ex::write_preferences(settings, c, {{}, destination}),
                    "Valid preferences could not be saved");
            require(settings.contains(legacy), "Legacy value was destructively cleaned");
            require(settings.value(ka) != settings.value(kb), "QSettings still aliases exact owners");
        }
        first.directory = normalized;
        second.directory = normalized;
        {
            QSettings settings(path, QSettings::IniFormat);
            require(ex::read_preferences(settings, a, destination) == first
                    && ex::read_preferences(settings, b, destination) == second
                    && ex::read_preferences(settings, c, destination).options == ex::ExportOptions{},
                    "Actual settings reopen lost independent owner/default-zero values");
            const auto original = settings.value(ka);
            const auto file_before = bytes(path);
            auto invalid = first;
            invalid.options.full_chats |= ex::data::public_groups;
            require(!ex::write_preferences(settings, a, invalid), "Forbidden public full chat saved");
            invalid = first; invalid.directory = "relative/output";
            require(!ex::write_preferences(settings, a, invalid), "Relative path saved");
            invalid.directory = destination + QChar(0) + "tail";
            require(!ex::write_preferences(settings, a, invalid), "NUL path saved");
            require(!ex::write_preferences(settings, {"x", ""}, first), "Empty actor saved");
            require(settings.value(ka) == original && bytes(path) == file_before,
                    "Invalid save changed in-memory or disk state");
            const auto raw = original.toMap();
            const std::vector<std::pair<QString, QVariant>> malformed = {
                {"types", -1}, {"types", qulonglong(0x100000000ULL)},
                {"types", true}, {"types", QString("32")},
                {"types", 1.25}, {"full_chats", qulonglong(ex::data::public_groups)},
                {"media_types", 128}, {"media_size_limit", -1},
                {"media_size_limit", qlonglong(ex::max_media_size + 1)},
                {"format", 3}, {"format", QString("JSON")}, {"format", false}
            };
            for (const auto& [field, value] : malformed) {
                auto bad = raw; bad[field] = value; settings.setValue(ka, bad);
                const auto read = ex::read_preferences(settings, a, destination);
                require(read.options == ex::ExportOptions{} && read.directory == normalized,
                        "Malformed persisted selection was accepted or lost independent valid path");
            }
            for (const auto& bad_path : {QString("relative"), QString(":/resource"),
                                        destination + QChar(0)}) {
                auto bad = raw; bad["directory"] = bad_path; settings.setValue(ka, bad);
                require(ex::read_preferences(settings, a, destination).directory == normalized,
                        "Invalid persisted path did not fall back to local default");
            }
            settings.setValue(ka, "not-a-map");
            require(ex::read_preferences(settings, a, destination).options == ex::ExportOptions{},
                    "Non-map settings did not recover defaults");
            require(ex::write_preferences(settings, a, first), "Valid retry after malformed input failed");
        }
        const auto format = QSettings::registerFormat("exports_failure_fixture", read_fixture,
                                                       write_fixture, Qt::CaseSensitive);
        for (const bool initially_present : {false, true}) {
            const auto failure_path = temp.filePath(initially_present ? "existing.fail" : "absent.fail");
            QSettings settings(failure_path, format);
            settings.setValue("sentinel", "keep");
            settings.sync();
            if (initially_present) require(ex::write_preferences(settings, a, first),
                                           "Failure fixture initial save failed");
            const auto previous = settings.value(ka);
            const auto disk = bytes(failure_path);
            allow_write = false;
            const auto accepted = ex::write_preferences(settings, a, second);
            require(!accepted && settings.status() != QSettings::NoError,
                    "Refused actual QSettings writer was reported successful");
            require(settings.contains(ka) == initially_present && settings.value(ka) == previous
                    && settings.value("sentinel").toString() == "keep"
                    && bytes(failure_path) == disk,
                    "Failed atomic sync lost previous/absent in-memory value or disk bytes");
            allow_write = true;
        }
        require(!QFileInfo::exists(destination), "Preferences created a fake export folder");
        std::cout << "export preferences: exact owner keys/real QSettings reopen/default-zero/strict malformed input/normalized local path/no legacy import/no output/failed writer existing-absent rollback ok\n";
        return 0;
    } catch (const std::exception& error) {
        allow_write = true;
        std::cerr << error.what() << '\n';
        return 1;
    }
}
