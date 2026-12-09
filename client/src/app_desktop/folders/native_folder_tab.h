#pragma once

#include "app_desktop/desktop_assets.h"
#include <QPushButton>

namespace telegram_like::client::app_desktop {

// Device-global desktop preference; this is not an account permission or API field.
inline constexpr auto include_muted_folder_chats_key = "notifications/include_muted_folder_chats";

class NativeFolderTab final : public QPushButton {
public:
    explicit NativeFolderTab(const QString& title, QWidget* parent = nullptr);

    void set_unread(desktop_assets::UnreadBadgeState state);
    desktop_assets::UnreadBadgeState unread_state() const noexcept;
    QString badge_text() const;
    QRect badge_rect() const;
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    QFont badge_font() const;
    int badge_width() const;

    desktop_assets::UnreadBadgeState unread_;
};

} // namespace telegram_like::client::app_desktop
