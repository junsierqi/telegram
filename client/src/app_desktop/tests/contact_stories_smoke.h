#pragma once

class QDialog;
class QJsonObject;

namespace telegram_like::client::app_desktop {
struct ContactSelectionSmokeActions;
void verify_contact_stories(const ContactSelectionSmokeActions& actions, QDialog* page, const QJsonObject& config);
}  // namespace telegram_like::client::app_desktop
