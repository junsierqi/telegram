#pragma once

#include "backend/backend_models.h"

#include <QByteArray>
#include <QString>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace telegram_like::client::backend {
class ChatBackend;
}

namespace telegram_like::client::app_desktop {
struct AccountConnection;

struct LanguageResourceSnapshot {
    std::string publisher;
    std::string language_code {"en"};
    std::vector<localization::LanguagePack> packs;
    bool operator==(const LanguageResourceSnapshot&) const = default;
};

struct LanguageResourceLoadResult : backend::AckResult {
    LanguageResourceSnapshot resources;
};

struct LanguageCacheBackup {
    bool exists {false};
    QByteArray bytes;
};

// Local interface resources carry no account credentials or service authority.
class NativeLanguageResources {
public:
    [[nodiscard]] bool load(const QString& path, QString& error);
    [[nodiscard]] bool apply(const LanguageResourceSnapshot& snapshot, QString& error);
    [[nodiscard]] bool save(const QString& path, const LanguageResourceSnapshot& snapshot, QString& error);
    [[nodiscard]] const LanguageResourceSnapshot& snapshot() const;
    [[nodiscard]] QString text(const char* key, const QString& original) const;
    [[nodiscard]] QString format(const char* key, const QString& original,
        const std::map<std::string, std::string>& arguments) const;
    [[nodiscard]] QString plural(const char* key, std::uint64_t count,
        const QString& one, const QString& other) const;
    [[nodiscard]] static std::optional<LanguageCacheBackup> backup(const QString& path, QString& error);
    [[nodiscard]] static bool restore_file(const QString& path, const LanguageCacheBackup& backup, QString& error);

private:
    LanguageResourceSnapshot snapshot_;
    localization::LanguagePackSet model_;
};

[[nodiscard]] std::string native_language_publisher(const AccountConnection& connection);
[[nodiscard]] bool language_resources_current(const LanguageResourceSnapshot& snapshot,
    const std::vector<localization::LanguageDescriptor>& directory, const std::string& publisher);
[[nodiscard]] LanguageResourceLoadResult fetch_language_resources(
    backend::ChatBackend& provider,
    const std::vector<localization::LanguageDescriptor>& directory,
    const std::string& language_code,
    const std::string& publisher,
    const std::function<bool()>& cancelled = {},
    const LanguageResourceSnapshot& cached = {});
[[nodiscard]] LanguageResourceLoadResult fetch_public_language_resources(
    backend::ChatBackend& provider,
    const std::vector<localization::LanguageDescriptor>& directory,
    const std::string& language_code,
    const std::string& publisher,
    const std::function<bool()>& cancelled = {},
    const LanguageResourceSnapshot& cached = {});

// Accessed on the Qt application thread. The active choice is local to the device.
[[nodiscard]] NativeLanguageResources& native_language_resources();
[[nodiscard]] QString native_language_text(const char* key, const QString& original);
[[nodiscard]] QString native_language_picker_title();
[[nodiscard]] QString native_language_format(const char* key, const QString& original,
    const std::map<std::string, std::string>& arguments);
[[nodiscard]] QString native_language_plural(const char* key, std::uint64_t count,
    const QString& one, const QString& other);

} // namespace telegram_like::client::app_desktop
