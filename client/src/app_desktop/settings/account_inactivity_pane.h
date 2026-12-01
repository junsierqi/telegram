#pragma once

#include <QWidget>

class QButtonGroup;
class QLabel;

namespace telegram_like::client::app_desktop {

QString account_inactivity_days_label(int days);

class NativeAccountInactivityPane final : public QWidget {
public:
    explicit NativeAccountInactivityPane(QWidget* parent = nullptr);

    void setCurrentDays(int days);
    void setBusy(bool busy);
    void setError(const QString& error);
    [[nodiscard]] int selectedDays() const;
    [[nodiscard]] bool hasCurrent() const { return known_; }

private:
    void refreshEnabled(bool busy);

    QButtonGroup* options_;
    QLabel* status_;
    bool known_ = false;
};

} // namespace telegram_like::client::app_desktop
