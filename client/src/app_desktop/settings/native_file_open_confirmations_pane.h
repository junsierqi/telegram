#pragma once

#include "downloads/file_launch_policy.h"

#include <QWidget>

#include <memory>

class QAbstractButton;

namespace telegram_like::client::app_desktop {

class NativeFileOpenConfirmationsPane final : public QWidget {
public:
    NativeFileOpenConfirmationsPane(downloads::FileOpenPreferences preferences, QWidget* ip_row,
                                    QAbstractButton* ip_toggle, QWidget* parent = nullptr);
    ~NativeFileOpenConfirmationsPane() override;

    [[nodiscard]] downloads::FileOpenPreferences preferences() const;
    void set_error(QString message);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace telegram_like::client::app_desktop
