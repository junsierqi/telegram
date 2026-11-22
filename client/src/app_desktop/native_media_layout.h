#pragma once
#include <QRect>
#include <QSize>
#include <vector>
namespace telegram_like::client::app_desktop {
// Telegram Desktop grouped_layout.cpp, pinned v7.4.4; see fixture provenance.
std::vector<QRect> native_media_group_layout(
    const std::vector<QSize>& sizes,int maxWidth,int minWidth,int spacing);
}
