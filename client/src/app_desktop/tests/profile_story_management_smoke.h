#pragma once

#include "app_desktop/tests/profile_stories_smoke.h"

namespace telegram_like::client::app_desktop {
void verify_profile_story_management(const ProfileStoriesSmokeActions& actions);
void verify_story_archive(const ProfileStoriesSmokeActions& actions);
void verify_story_recent(const ProfileStoriesSmokeActions& actions);
void verify_story_albums(const ProfileStoriesSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
