#pragma once
#include "exports/export_options.h"
#include <QString>
class QSettings;
namespace telegram_like::client::exports {
// Device-local settings identity, never service authorization.
struct PreferenceOwner {
    QString account_scope;
    QString actor;
};
struct ExportPreferences {
    ExportOptions options;
    QString directory;
    bool operator==(const ExportPreferences&) const = default;
};
QString preference_key(const PreferenceOwner& owner);
ExportPreferences read_preferences(QSettings& settings, const PreferenceOwner& owner,
                                   const QString& default_directory);
bool write_preferences(QSettings& settings, const PreferenceOwner& owner,
                       const ExportPreferences& value);
} // namespace telegram_like::client::exports
