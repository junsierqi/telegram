#pragma once
#include <QString>
#include <QByteArray>
#include <functional>
#include <optional>
namespace telegram_like::client::app_desktop {
class DesktopChatStore;
struct CacheStorageSmokeActions {
    QString output, data_root, legacy_directory;
    std::function<QString()> active_path;
    std::function<void(QByteArray)> set_key;
    std::function<void()> load, save;
    std::function<void(std::optional<QString>)> override_base;
    std::function<void(QString)> set_host;
    std::function<void(bool)> set_preview;
    std::function<bool()> connected, clear;
};
void run_cache_storage_smoke(DesktopChatStore&, const CacheStorageSmokeActions&);
} // namespace telegram_like::client::app_desktop
