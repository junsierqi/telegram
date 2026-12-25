#include "app_desktop/localization/language_resources.h"

#include "app_desktop/accounts/authentication_controller.h"
#include "backend/chat_backend.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QSaveFile>
#include <QThread>
#include <algorithm>
#include <cmath>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {
constexpr qint64 max_cache_bytes = localization::max_language_catalog_bytes + 4096;

bool valid_publisher(const std::string& publisher) {
    return publisher.size() == 64 && std::all_of(publisher.begin(), publisher.end(), [](char value) {
        return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f');
    });
}

QString qtext(const std::string& value) {
    return QString::fromUtf8(value.data(), qsizetype(value.size()));
}

bool string_field(const QJsonObject& fields, const char* name, std::string& result) {
    const auto field = fields.value(QLatin1String(name));
    if (!field.isString()) {
        return false;
    }
    const auto value = field.toString();
    if (!value.isValidUtf16()) {
        return false;
    }
    result = value.toUtf8().toStdString();
    return true;
}

bool parse_pack(const QJsonValue& value, localization::LanguagePack& result) {
    if (!value.isObject()) {
        return false;
    }
    const auto fields = value.toObject();
    const auto version = fields.value("version");
    if (!version.isDouble() || version.toDouble() < 1
        || version.toDouble() > localization::max_language_version
        || std::floor(version.toDouble()) != version.toDouble()
        || !string_field(fields, "language_code", result.language.language_code)
        || !string_field(fields, "base_language_code", result.language.base_language_code)
        || !string_field(fields, "plural_code", result.language.plural_code)
        || !string_field(fields, "name", result.language.name)
        || !string_field(fields, "native_name", result.language.native_name)
        || !fields.value("strings").isObject()) {
        return false;
    }
    result.language.version = static_cast<std::uint32_t>(version.toDouble());
    const auto strings = fields.value("strings").toObject();
    if (strings.size() > qsizetype(localization::max_language_strings)) {
        return false;
    }
    for (auto item = strings.begin(); item != strings.end(); ++item) {
        if (!item.key().isValidUtf16() || !item.value().isString() || !item.value().toString().isValidUtf16()) {
            return false;
        }
        result.strings.emplace(item.key().toUtf8().toStdString(), item.value().toString().toUtf8().toStdString());
    }
    return localization::valid_language_pack(result);
}

QByteArray serialize(const LanguageResourceSnapshot& snapshot) {
    QJsonArray packs;
    for (const auto& pack : snapshot.packs) {
        const auto& language = pack.language;
        QJsonObject strings;
        for (const auto& [key, value] : pack.strings) {
            strings.insert(qtext(key), qtext(value));
        }
        packs.append(QJsonObject{{"language_code", qtext(language.language_code)},
            {"base_language_code", qtext(language.base_language_code)}, {"plural_code", qtext(language.plural_code)},
            {"name", qtext(language.name)}, {"native_name", qtext(language.native_name)},
            {"version", int(language.version)}, {"strings", strings}});
    }
    return QJsonDocument(QJsonObject{{"version", 1}, {"publisher", qtext(snapshot.publisher)},
        {"language_code", qtext(snapshot.language_code)}, {"packs", packs}}).toJson(QJsonDocument::Compact);
}

bool write_cache(const QString& path, const QByteArray& bytes, QString& error) {
    if (path.isEmpty() || bytes.size() > max_cache_bytes
        || !QDir().mkpath(QFileInfo(path).absolutePath())) {
        error = QStringLiteral("Could not prepare the local language cache.");
        return false;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        error = QStringLiteral("Could not save the language. Your previous choice was kept.");
        return false;
    }
    return true;
}
} // namespace

bool NativeLanguageResources::apply(const LanguageResourceSnapshot& snapshot, QString& error) {
    error.clear();
    auto next_model = snapshot.publisher == snapshot_.publisher ? model_ : localization::LanguagePackSet();
    if (snapshot.language_code == "en") {
        if (!snapshot.publisher.empty() || !snapshot.packs.empty()) {
            error = QStringLiteral("Original English must not contain published resources.");
            return false;
        }
        next_model.reset();
    } else if (!valid_publisher(snapshot.publisher) || !next_model.apply_full(snapshot.packs, snapshot.language_code)) {
        error = QStringLiteral("The language resources are invalid, inconsistent or older than the current version.");
        return false;
    }
    auto next_snapshot = snapshot;
    model_ = std::move(next_model);
    snapshot_ = std::move(next_snapshot);
    return true;
}

bool NativeLanguageResources::save(const QString& path, const LanguageResourceSnapshot& snapshot, QString& error) {
    auto next = *this;
    if (!next.apply(snapshot, error) || !write_cache(path, serialize(snapshot), error)) {
        return false;
    }
    *this = std::move(next);
    return true;
}

const LanguageResourceSnapshot& NativeLanguageResources::snapshot() const {
    return snapshot_;
}

QString NativeLanguageResources::text(const char* key, const QString& original) const {
    const auto value = model_.lookup(key);
    return value ? qtext(*value) : original;
}

QString NativeLanguageResources::format(const char* key, const QString& original,
        const std::map<std::string, std::string>& arguments) const {
    const auto source = original.toUtf8().toStdString();
    for (auto code = snapshot_.language_code; !code.empty();) {
        const auto pack = std::find_if(snapshot_.packs.begin(), snapshot_.packs.end(), [&code](const auto& item) {
            return item.language.language_code == code;
        });
        if (pack == snapshot_.packs.end()) {
            break;
        }
        if (const auto value = pack->strings.find(key); value != pack->strings.end()) {
            if (const auto formatted = localization::format_language_text(value->second, source, arguments)) {
                return qtext(*formatted);
            }
        }
        code = pack->language.base_language_code;
    }
    const auto fallback = localization::format_language_text(source, source, arguments);
    return fallback ? qtext(*fallback) : original;
}

QString NativeLanguageResources::plural(const char* key, std::uint64_t count,
        const QString& one, const QString& other) const {
    const auto singular = one.toUtf8().toStdString();
    const auto plural = other.toUtf8().toStdString();
    const std::array<std::string_view, 6> originals{plural, singular, plural, plural, plural, plural};
    const auto formatted = model_.format_plural(key, count, originals,
        {{"count", QLocale().toString(static_cast<qulonglong>(count)).toUtf8().toStdString()}});
    return formatted ? qtext(*formatted) : count == 1 ? one : other;
}

std::optional<LanguageCacheBackup> NativeLanguageResources::backup(const QString& path, QString& error) {
    error.clear();
    if (!QFileInfo::exists(path)) {
        return LanguageCacheBackup{};
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > max_cache_bytes) {
        error = QStringLiteral("Could not read the existing language cache.");
        return {};
    }
    const auto bytes = file.read(max_cache_bytes + 1);
    if (file.error() != QFileDevice::NoError || bytes.size() > max_cache_bytes || !file.atEnd()) {
        error = QStringLiteral("Could not read the existing language cache.");
        return {};
    }
    return LanguageCacheBackup{true, bytes};
}

bool NativeLanguageResources::restore_file(const QString& path, const LanguageCacheBackup& backup, QString& error) {
    error.clear();
    if (backup.exists) {
        return write_cache(path, backup.bytes, error);
    }
    if (QFileInfo::exists(path) && !QFile::remove(path)) {
        error = QStringLiteral("Could not restore the previous language cache.");
        return false;
    }
    return true;
}

bool NativeLanguageResources::load(const QString& path, QString& error) {
    const auto contents = backup(path, error);
    if (!contents) {
        return false;
    }
    NativeLanguageResources next;
    if (contents->exists) {
        QJsonParseError parse_error;
        const auto document = QJsonDocument::fromJson(contents->bytes, &parse_error);
        const auto fields = document.object();
        LanguageResourceSnapshot snapshot;
        const auto version = fields.value("version");
        if (parse_error.error != QJsonParseError::NoError || !document.isObject()
            || !version.isDouble() || version.toDouble() != 1
            || !string_field(fields, "publisher", snapshot.publisher)
            || !string_field(fields, "language_code", snapshot.language_code)
            || !fields.value("packs").isArray()
            || fields.value("packs").toArray().size() > qsizetype(localization::max_languages)) {
            error = QStringLiteral("The local language cache is invalid.");
            return false;
        }
        for (const auto& value : fields.value("packs").toArray()) {
            localization::LanguagePack pack;
            if (!parse_pack(value, pack)) {
                error = QStringLiteral("The local language cache contains invalid resources.");
                return false;
            }
            snapshot.packs.push_back(std::move(pack));
        }
        if (!next.apply(snapshot, error)) {
            return false;
        }
    }
    *this = std::move(next);
    return true;
}

std::string native_language_publisher(const AccountConnection& connection) {
    const auto host = qtext(connection.host).trimmed().toLower();
    if (connection.provider.empty() || host.isEmpty() || !connection.port) {
        return {};
    }
    const auto fields = QJsonArray{qtext(connection.provider), host,
        int(connection.port), connection.tls, connection.insecure_skip_verify,
        connection.tls ? qtext(connection.server_name).toLower() : QString()};
    return QCryptographicHash::hash(QJsonDocument(fields).toJson(QJsonDocument::Compact),
        QCryptographicHash::Sha256).toHex().toStdString();
}

bool language_resources_current(const LanguageResourceSnapshot& snapshot,
        const std::vector<localization::LanguageDescriptor>& directory, const std::string& publisher) {
    if (snapshot.language_code == "en") {
        return true;
    }
    if (snapshot.publisher != publisher || !localization::valid_language_directory(directory)) {
        return false;
    }
    auto code = snapshot.language_code;
    while (!code.empty()) {
        const auto expected = std::find_if(directory.begin(), directory.end(), [&code](const auto& item) {
            return item.language_code == code;
        });
        const auto saved = std::find_if(snapshot.packs.begin(), snapshot.packs.end(), [&code](const auto& item) {
            return item.language.language_code == code;
        });
        if (expected == directory.end() || saved == snapshot.packs.end() || saved->language != *expected) {
            return false;
        }
        code = expected->base_language_code;
    }
    return true;
}

namespace {
LanguageResourceLoadResult fetch_language_resources_impl(backend::ChatBackend& provider,
    const std::vector<localization::LanguageDescriptor>& directory,
    const std::string& language_code, const std::string& publisher, const std::function<bool()>& cancelled,
    const LanguageResourceSnapshot& cached, bool public_access) {
    LanguageResourceLoadResult result;
    result.error_code = "bad_response";
    if (public_access && (!provider.user_id().empty() || !provider.session_id().empty())) {
        result.error_code = "invalid_session";
        return result;
    }
    if (language_code == "en") {
        result.ok = true;
        result.error_code.clear();
        return result;
    }
    if (!valid_publisher(publisher) || !localization::valid_language_directory(directory)) {
        return result;
    }
    const auto actor = provider.user_id();
    const auto session = provider.session_id();
    if (!public_access && (actor.empty() || session.empty())) {
        result.error_code = "invalid_session";
        return result;
    }
    const auto current = [&] {
        return (!cancelled || !cancelled()) && provider.user_id() == actor && provider.session_id() == session;
    };
    NativeLanguageResources admitted;
    QString error;
    const auto use_cache = cached.publisher == publisher;
    if (use_cache && !admitted.apply(cached, error)) {
        return result;
    }
    LanguageResourceSnapshot snapshot{publisher, language_code, {}};
    auto code = language_code;
    while (!code.empty()) {
        const auto expected = std::find_if(directory.begin(), directory.end(), [&code](const auto& item) {
            return item.language_code == code;
        });
        if (expected == directory.end()) {
            result.error_code = "support_unavailable";
            return result;
        }
        if (!current()) {
            return result;
        }
        backend::LanguagePackResult response;
        const auto saved = use_cache ? std::find_if(cached.packs.begin(), cached.packs.end(), [&code](const auto& item) {
            return item.language.language_code == code;
        }) : cached.packs.end();
        if (saved != cached.packs.end()) {
            if (saved->language == *expected) {
                response.ok = true;
                response.pack = *saved;
            } else if (saved->language.version >= expected->version) {
                return result;
            } else if (!public_access) {
                const auto update = provider.language_pack_difference(code, saved->language.version);
                if (!current()) {
                    return result;
                }
                if (update.ok) {
                    const auto next = localization::apply_language_difference(*saved, update.difference);
                    if (!next) {
                        return result;
                    }
                    response.ok = true;
                    response.pack = *next;
                } else if (update.error_code != "unsupported_provider") {
                    result.error_code = update.error_code.empty() ? "bad_response" : update.error_code;
                    result.error_message = update.error_message;
                    return result;
                }
            }
        }
        if (!response.ok) {
            response = public_access ? provider.public_language_pack(code) : provider.language_pack(code);
        }
        if (!current()) {
            return result;
        }
        if (!response.ok) {
            result.error_code = response.error_code.empty() ? "bad_response" : response.error_code;
            result.error_message = response.error_message;
            return result;
        }
        if (response.pack.language != *expected) {
            return result;
        }
        code = expected->base_language_code;
        snapshot.packs.push_back(std::move(response.pack));
    }
    if (!admitted.apply(snapshot, error)) {
        return result;
    }
    result.resources = std::move(snapshot);
    result.error_code.clear();
    result.ok = true;
    return result;
}
} // namespace

LanguageResourceLoadResult fetch_language_resources(backend::ChatBackend& provider,
    const std::vector<localization::LanguageDescriptor>& directory,
    const std::string& language_code, const std::string& publisher, const std::function<bool()>& cancelled,
    const LanguageResourceSnapshot& cached) {
    return fetch_language_resources_impl(provider, directory, language_code, publisher, cancelled, cached, false);
}

LanguageResourceLoadResult fetch_public_language_resources(backend::ChatBackend& provider,
    const std::vector<localization::LanguageDescriptor>& directory,
    const std::string& language_code, const std::string& publisher, const std::function<bool()>& cancelled,
    const LanguageResourceSnapshot& cached) {
    return fetch_language_resources_impl(provider, directory, language_code, publisher, cancelled, cached, true);
}

NativeLanguageResources& native_language_resources() {
    Q_ASSERT(!QCoreApplication::instance()
        || QThread::currentThread() == QCoreApplication::instance()->thread());
    static NativeLanguageResources resources;
    return resources;
}

QString native_language_text(const char* key, const QString& original) {
    return native_language_resources().text(key, original);
}

QString native_language_picker_title() {
    return native_language_text("lng_languages", native_language_text("lng_settings_language", "Language"));
}

QString native_language_format(const char* key, const QString& original,
        const std::map<std::string, std::string>& arguments) {
    return native_language_resources().format(key, original, arguments);
}

QString native_language_plural(const char* key, std::uint64_t count,
        const QString& one, const QString& other) {
    return native_language_resources().plural(key, count, one, other);
}

} // namespace telegram_like::client::app_desktop
