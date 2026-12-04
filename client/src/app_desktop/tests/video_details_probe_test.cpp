#include "app_desktop/media/video_details_probe.h"
#include "app_desktop/tests/fixtures/animation_mp4.h"
#include "files/prepared_file_content.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QThreadPool>
#include <QTimer>
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}
void await(const std::atomic_bool& done) {
    QElapsedTimer timer;
    timer.start();
    while (!done.load(std::memory_order_acquire)) {
        if (timer.elapsed() > 12000) {
            std::cerr << "[FAIL] owned video probe exceeded its liveness deadline" << std::endl;
            std::_Exit(2);
        }
        QEventLoop loop;
        QTimer::singleShot(10, &loop, &QEventLoop::quit);
        loop.exec();
    }
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    try {
        namespace ui = telegram_like::client::app_desktop;
        namespace files = telegram_like::client::files;
        const auto content =
            files::PreparedFileContent::fromBytes(QByteArray::fromBase64(ui::test_fixtures::animation_mp4_base64));
        const auto verify = [](const std::optional<ui::VideoDetails>& details) {
            require(details.has_value(), "Video metadata probe failed");
            require(details->dimensions == QSize(64, 48) && details->thumbnail.size() == QSize(64, 48),
                    "Video dimensions/thumbnail changed");
            require(details->duration_ms == 1000 && !details->has_audio && details->gifv,
                    "Video duration/audio/GIF classification changed");
        };
        verify(ui::probe_video_details(content, "owned-thread-metadata.mp4"));
        for (bool use_pool : {false, true}) {
            std::atomic_bool done = false;
            std::optional<ui::VideoDetails> result;
            const auto run = [&] {
                result = ui::probe_video_details(content, "owned-thread-metadata.mp4");
                done.store(true, std::memory_order_release);
            };
            std::thread foreign;
            if (use_pool) {
                QThreadPool::globalInstance()->start(run);
            } else {
                foreign = std::thread(run);
            }
            await(done);
            if (foreign.joinable()) {
                foreign.join();
            }
            verify(result);
        }
        const auto invalid = files::PreparedFileContent::fromBytes("not a video");
        require(!ui::probe_video_details(invalid, "invalid.mp4"), "Invalid content produced video metadata");
        std::cout << "[ok] Qt-owned video metadata from GUI/std/pool, invalid input and clean teardown; Qt="
                  << qVersion() << " platform=" << QApplication::platformName().toStdString() << std::endl;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
