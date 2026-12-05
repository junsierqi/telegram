#pragma once

#include "app_desktop/desktop_assets.h"

#include <QPointer>
#include <QWidget>

#include <functional>

class QLineEdit;
class QToolButton;

namespace telegram_like::client::app_desktop {
struct NativeArchiveHeaderControls {
    QToolButton* back = nullptr;
    QToolButton* menu = nullptr;
    QToolButton* cancel = nullptr;
};

class NativeArchiveHeader final : public QWidget {
public:
    NativeArchiveHeader(NativeArchiveHeaderControls controls, bool separate, QWidget* parent = nullptr);
    void set_search_field(QLineEdit* field);
    void set_searching(bool searching);
    void cancel_search();
    void set_unread(desktop_assets::UnreadBadgeState unread);
    [[nodiscard]] bool searching() const noexcept { return searching_; }
    [[nodiscard]] bool separate() const noexcept { return separate_; }
    std::function<void()> back_requested;
    std::function<void()> menu_requested;
    std::function<void()> mode_changed;
    std::function<void(int)> selection_requested;

protected:
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void update_controls();
    NativeArchiveHeaderControls controls_;
    QPointer<QLineEdit> search_field_;
    desktop_assets::UnreadBadgeState unread_;
    bool separate_ = false;
    bool searching_ = false;
    bool original_clear_button_ = true;
};
} // namespace telegram_like::client::app_desktop
