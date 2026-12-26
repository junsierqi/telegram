#pragma once

#include <QImage>
#include <string>

namespace telegram_like::client::app_desktop {

// Placeholders use the current GUI theme; decode_thumbnail may run off-thread.
QImage story_placeholder(bool video);
QImage decode_thumbnail(const std::string& contents);

} // namespace telegram_like::client::app_desktop
