#pragma once

#include <QMainWindow>

#include <functional>

namespace telegram_like::client::app_desktop {

class CallPanelWindow final : public QMainWindow {
public:
    explicit CallPanelWindow(QWidget* parent = nullptr, Qt::WindowFlags flags = Qt::Window);
    std::function<void()> closing;

protected:
    void closeEvent(QCloseEvent* event) override;
};

} // namespace telegram_like::client::app_desktop
