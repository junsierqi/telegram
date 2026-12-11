#pragma once

class QDialog;
class QJsonObject;
class QWidget;

namespace telegram_like::client::app_desktop {
struct ContactSelectionSmokeActions;
void activate_story_playback(QWidget* viewer);
void verify_contact_stories(const ContactSelectionSmokeActions& actions, QDialog* page, const QJsonObject& config);
}  // namespace telegram_like::client::app_desktop
