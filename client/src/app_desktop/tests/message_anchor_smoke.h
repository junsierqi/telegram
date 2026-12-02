#pragma once

#include <QString>

#include <functional>

class QWidget;

namespace telegram_like::client::app_desktop {
class BubbleListView;

struct MessageAnchorSmokeActions {
    QWidget* host = nullptr;
    BubbleListView* timeline = nullptr;
    QString evidence;
    std::function<bool()> prepare_viewer;
    std::function<bool()> viewer_ready;
    std::function<bool()> trim_history;
    std::function<bool()> navigation_active;
    std::function<bool()> history_idle;
    std::function<void(bool)> change_context;
    std::function<bool(bool)> context_preserved;
};

void verify_message_anchor_navigation(const MessageAnchorSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
