#pragma once

#include <QString>
#include <functional>

class QDialog;
class QWidget;

namespace telegram_like::client::app_desktop {
struct InterfaceScaleSmokeActions {
    QWidget* host = nullptr;
    QString evidence;
    std::function<QDialog*(bool)> open_page;
    std::function<QDialog*()> confirmation;
    std::function<void(QDialog*, bool)> choose;
    std::function<void()> close_all;
    std::function<QDialog*()> cover;
    std::function<void()> invalidate;
};

void verify_interface_scale(const InterfaceScaleSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
