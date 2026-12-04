#pragma once

#include <QImage>
#include <QSize>
#include <QString>
#include <optional>

class QVideoFrame;
namespace telegram_like::client::files {
class PreparedFileContent;
}
namespace telegram_like::client::app_desktop {
struct VideoDetails {
    qint64 duration_ms = 0;
    bool has_audio = false;
    bool gifv = false;
    QSize dimensions;
    QImage thumbnail;
};

[[nodiscard]] std::optional<VideoDetails> probe_video_details(const files::PreparedFileContent& content,
                                                              const QString& filename);
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
[[nodiscard]] QImage native_video_frame_image(const QVideoFrame& frame);
#endif
} // namespace telegram_like::client::app_desktop
