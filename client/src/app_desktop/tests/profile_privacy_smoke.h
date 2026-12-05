#pragma once
#include <QString>
#include <QVariant>
#include <functional>
class QDialog;
namespace telegram_like::client::app_desktop {
struct ProfilePrivacySmokeActions {
    QString output, person;
    std::function<QDialog*()> privacy, active;
    std::function<void()> search, close, invalidate, restoreOwner;
    std::function<void(bool)> setScope, setAvailable, setPremium;
    std::function<QVariant(QString)> preference;
    std::function<void(QString, QVariant)> restorePreference;
    std::function<int()> messageCount;
    std::function<QString()> actor, composer;
};
void run_profile_privacy_smoke(const ProfilePrivacySmokeActions&);
void run_voice_privacy_smoke(const ProfilePrivacySmokeActions&);
} // namespace telegram_like::client::app_desktop
