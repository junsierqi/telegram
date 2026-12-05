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
    QLineEdit* input = nullptr;
    std::function<void(const QString&)> input_error;
};

// Presentation only. The account owner verifies credentials and owns the key.
class LocalPasscodeView final : public QWidget {
public:
    LocalPasscodeView(LocalPasscodeControls controls, QWidget* parent);
    void set_busy(bool busy);
    void show_error(const QString& text);
    void focus_input();
    void refresh_theme();
    std::function<void(QString)> submitted;
    std::function<void()> reset_requested;

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void position_controls();
    QLabel* title_ = nullptr;
    std::function<void(const QString&)> input_error_;
    QLineEdit* input_ = nullptr;
    QLabel* error_ = nullptr;
    QPushButton* unlock_ = nullptr;
    QPushButton* reset_ = nullptr;
};
} // namespace telegram_like::client::app_desktop
