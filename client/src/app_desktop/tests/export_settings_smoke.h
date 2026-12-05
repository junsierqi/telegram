#pragma once
#include <QString>
#include <QVariant>
#include <functional>
class QDialog;
namespace telegram_like::client::app_desktop {
class NativeExportPanel;
struct ExportSettingsSmokeActions {
    QString output;
    std::function<QDialog*()> advanced;
    std::function<NativeExportPanel*()> panel;
    std::function<void()> reactivate, close, invalidate, restoreOwner;
    using Picker = std::function<void(QString, std::function<void(QString)>)>;
    std::function<void(Picker)> setPicker;
    std::function<QVariant()> preference;
    std::function<void(QVariant)> restorePreference;
    std::function<int()> messageCount;
    std::function<QString()> actor, composer;
    std::function<bool()> layered;
};
void run_export_settings_smoke(const ExportSettingsSmokeActions&);
} // namespace telegram_like::client::app_desktop
