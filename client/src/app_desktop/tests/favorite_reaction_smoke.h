#pragma once

#include "app_desktop/settings/favorite_reaction_controller.h"
#include <QString>
#include <functional>

namespace telegram_like::client::app_desktop {
struct FavoriteReactionSmokeActions {
    FavoriteReactionController* controller = nullptr;
    QString evidence;
    std::function<QDialog*()> open;
    std::function<QDialog*()> active;
    std::function<void()> close_all;
    std::function<QDialog*()> cover;
    std::function<void()> invalidate;
    std::function<QString()> cached;
    std::function<void()> react;
};

void verify_favorite_reaction(const FavoriteReactionSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
