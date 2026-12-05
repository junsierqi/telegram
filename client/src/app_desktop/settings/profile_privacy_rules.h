#pragma once
#include <QString>
#include <array>
namespace telegram_like::client::app_desktop {
// Desktop English presentation, not a server permission policy or mobile UI.
struct ProfilePrivacyRuleText {
    QString id, title, question, always_label, never_label;
    QString always_picker_title, never_picker_title, explanation, keywords;
};
inline const std::array<ProfilePrivacyRuleText, 2>& profile_privacy_rules() {
    static const std::array<ProfilePrivacyRuleText, 2> rules = {
        {{"bio", "Bio", "Who can see my bio", "Always share with", "Never share with", "Always Share With",
          "Never Share With",
          "These users will or will not be able to see your profile bio regardless of the settings above.",
          "bio about"},
         {"saved_music", "Saved Music", "Who can see my saved music in profile", "Always allow", "Never allow",
          "Always allow", "Never allow",
          "These users will or will not be able to see your saved music regardless of the settings above.",
          "music saved"}}};
    return rules;
}
inline const ProfilePrivacyRuleText* profile_privacy_rule(const QString& id) {
    static const ProfilePrivacyRuleText voices = {"voices",
                                                  "Voice Messages",
                                                  "Who can send me voice messages",
                                                  "Always allow",
                                                  "Never allow",
                                                  "Always allow",
                                                  "Never Allow",
                                                  "These users will or will not be able to send voice and video "
                                                  "messages to you regardless of the settings above.",
                                                  "voice messages video"};
    if (id == voices.id) {
        return &voices;
    }
    for (const auto& rule : profile_privacy_rules()) {
        if (rule.id == id) {
            return &rule;
        }
    }
    return nullptr;
}
} // namespace telegram_like::client::app_desktop
