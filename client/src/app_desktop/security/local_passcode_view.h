#pragma once

#include <QWidget>
#include <QString>

#include <functional>

class QLabel;
class QLineEdit;
class QPushButton;

namespace telegram_like::client::app_desktop {
struct LocalPasscodeControls {
    QLabel* title = nullptr;
    QPushButton* unlock = nullptr;
    QPushButton* reset = nullptr;
};

// Presentation only. The account owner verifies credentials and owns the key.
class LocalPasscodeView final : public QWidget {
public:
    LocalPasscodeView(LocalPasscodeControls controls, QWidget* parent);
    void set_busy(bool busy);
    void show_error(const QString& text);
    void focus_input();
    std::function<void(QString)> submitted;
    std::function<void()> reset_requested;

private:
    QLineEdit* input_ = nullptr;
    QLabel* error_ = nullptr;
    QPushButton* unlock_ = nullptr;
    QPushButton* reset_ = nullptr;
};
} // namespace telegram_like::client::app_desktop
