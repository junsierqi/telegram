#include "app_desktop/media/video_details_probe.h"

#include "files/prepared_file_content.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QThread>
#include <QTimer>
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
#include <QMediaFormat>
#include <QMediaMetaData>
#include <QMediaPlayer>
#include <QUrl>
#include <QVideoFrame>
#include <QVideoSink>
#endif

#include <memory>
#include <utility>

namespace telegram_like::client::app_desktop {
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
QImage native_video_frame_image(const QVideoFrame& frame) {
    auto image = frame.toImage();
    if (frame.rotation() != QtVideo::Rotation::None) {
        image = image.transformed(QTransform().rotate(int(frame.rotation())));
    }
    if (frame.mirrored()) {
        image = image.flipped(Qt::Horizontal);
    }
    return image;
}

namespace {
std::optional<VideoDetails> decode_video_details(const files::PreparedFileContent& content, const QString& filename) {
    auto device = content.open();
    if (!device) {
        return std::nullopt;
    }
    std::optional<VideoDetails> result;
    QEventLoop loop;
    QVideoSink sink;
    QMediaPlayer player;
    QTimer timeout;
    timeout.setSingleShot(true);
    timeout.setInterval(5000);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&player, &QMediaPlayer::errorOccurred, &loop, [&](auto, const QString&) { loop.quit(); });
    QObject::connect(&sink, &QVideoSink::videoFrameChanged, &loop, [&](const QVideoFrame& frame) {
        auto image = native_video_frame_image(frame);
        if (image.isNull()) {
            return;
        }
        const auto codec = player.metaData().value(QMediaMetaData::VideoCodec);
        VideoDetails details;
        details.duration_ms = player.duration();
        details.has_audio = player.hasAudio();
        details.gifv = !details.has_audio && content.size() <= 10 * 1024 * 1024 && codec.isValid() &&
                       codec.value<QMediaFormat::VideoCodec>() == QMediaFormat::VideoCodec::H264;
        details.dimensions = image.size();
        details.thumbnail = image.width() > 1024 || image.height() > 1024
                                ? image.scaled(1024, 1024, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                                : std::move(image);
        result = std::move(details);
        loop.quit();
    });
    player.setAudioOutput(nullptr);
    player.setVideoSink(&sink);
    player.setSourceDevice(device.get(), QUrl::fromLocalFile(filename));
    player.play();
    timeout.start();
    loop.exec();
    player.stop();
    player.setSource({});
    return result;
}
} // namespace
#endif

std::optional<VideoDetails> probe_video_details(const files::PreparedFileContent& content, const QString& filename) {
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    if (!QCoreApplication::instance() || QCoreApplication::closingDown()) {
        return std::nullopt;
    }
    std::optional<VideoDetails> result;
    QEventLoop waiter;
    // A foreign std::thread can stall Windows media frame conversion/teardown.
    // Keep Qt multimedia and its platform resources on a Qt-owned thread.
    auto worker = std::unique_ptr<QThread>(
        QThread::create([&result, content, filename] { result = decode_video_details(content, filename); }));
    QObject::connect(worker.get(), &QThread::finished, &waiter, &QEventLoop::quit, Qt::QueuedConnection);
    worker->start();
    if (!worker->isRunning() && !worker->isFinished()) {
        return std::nullopt;
    }
    if (!worker->isFinished()) {
        waiter.exec();
    }
    worker->wait();
    return result;
#else
    Q_UNUSED(content);
    Q_UNUSED(filename);
    return std::nullopt;
#endif
}
} // namespace telegram_like::client::app_desktop
