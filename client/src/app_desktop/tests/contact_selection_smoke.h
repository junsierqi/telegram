#pragma once

#include <QString>
#include <functional>

class QWidget;
namespace telegram_like::client::app_desktop {
struct ContactSelectionSmokeActions {
    QString evidence;
    std::function<QWidget*()> open_drawer;
    std::function<void()> close_all;
    std::function<void()> invalidate_context;
    std::function<QString()> selected_conversation;
};
void verify_contact_selection(const ContactSelectionSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
