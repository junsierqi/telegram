#include "exports/export_preferences.h"
#include "downloads/download_preferences.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMetaType>
#include <QSettings>
#include <QVariantMap>
#include <limits>
namespace telegram_like::client::exports {
namespace {
bool integer(const QVariant& value) {
    switch (value.metaType().id()) {
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
        return true;
    default:
        return false;
    }
}
ExportOptions decode(const QVariantMap& saved) {
    ExportOptions value;
    bool parsed = true;
    const auto mask = [&](const char* name, Mask fallback) {
        const auto raw = saved.value(name, qulonglong(fallback));
        bool ok = false;
        const auto number = raw.toULongLong(&ok);
        if (!integer(raw) || !ok || number > std::numeric_limits<Mask>::max()) {
            parsed = false;
            return fallback;
        }
        return Mask(number);
    };
    value.types = mask("types", value.types);
    value.full_chats = mask("full_chats", value.full_chats);
    value.media_types = mask("media_types", value.media_types);
    const auto size = saved.value("media_size_limit", qlonglong(value.media_size_limit));
    bool ok = false;
    value.media_size_limit = size.toLongLong(&ok);
    parsed = parsed && integer(size) && ok;
    const auto raw_format = saved.value("format", int(value.format));
    const auto format = raw_format.toInt(&ok);
    parsed = parsed && integer(raw_format) && ok && format >= 0 && format <= 2;
    if (parsed) value.format = static_cast<Format>(format);
    return parsed && valid_options(value) ? value : ExportOptions{};
}
QVariantMap encode(const ExportPreferences& value, const QString& directory) {
    const auto& options = value.options;
    return {{"types", qulonglong(options.types)},
            {"full_chats", qulonglong(options.full_chats)},
            {"media_types", qulonglong(options.media_types)},
            {"media_size_limit", qlonglong(options.media_size_limit)},
            {"format", int(options.format)}, {"directory", directory}};
}
} // namespace
QString preference_key(const PreferenceOwner& owner) {
    if (owner.actor.isEmpty()) return {};
    const auto canonical = QJsonDocument(QJsonArray{owner.account_scope, owner.actor})
                               .toJson(QJsonDocument::Compact);
    return "exports/" + QString::fromLatin1(
        QCryptographicHash::hash(canonical, QCryptographicHash::Sha256).toHex())
        + "/settings";
}
ExportPreferences read_preferences(QSettings& settings, const PreferenceOwner& owner,
                                   const QString& default_directory) {
    ExportPreferences result;
    result.directory = downloads::normalized_custom_directory(default_directory);
    const auto key = preference_key(owner);
    if (key.isEmpty()) return result;
    const auto saved = settings.value(key).toMap();
    result.options = decode(saved);
    const auto path = saved.value("directory");
    if (path.metaType().id() == QMetaType::QString) {
        const auto normalized = downloads::normalized_custom_directory(path.toString());
        if (!normalized.isEmpty()) result.directory = normalized;
    }
    return result;
}
bool write_preferences(QSettings& settings, const PreferenceOwner& owner,
                       const ExportPreferences& value) {
    const auto key = preference_key(owner);
    const auto directory = downloads::normalized_custom_directory(value.directory);
    if (key.isEmpty() || !valid_options(value.options) || directory.isEmpty()
        || settings.status() != QSettings::NoError) return false;
    const auto had_value = settings.contains(key);
    const auto previous = settings.value(key);
    settings.setValue(key, encode(value, directory));
    settings.sync();
    if (settings.status() == QSettings::NoError) return true;
    // Keep the original file and the shared in-memory QSettings view on failure.
    // QSettings uses atomic sync; do not enable direct/non-atomic writes here.
    if (had_value) settings.setValue(key, previous);
    else settings.remove(key);
    settings.sync();
    return false;
}
} // namespace telegram_like::client::exports
