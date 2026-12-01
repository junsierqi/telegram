#include "animation/sticker_playback.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QPointer>
#include <QThread>
#include <QThreadPool>

#include <iostream>
#include <stdexcept>

namespace {
using namespace telegram_like::client;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::vector<animation::StickerPlaybackItem> items() {
    const media::DocumentMedia document{
        media::DocumentMediaKind::Sticker, 64, 64, 0,
        media::StickerDocument{media::StickerFormat::Webp, media::StickerSetKind::Regular, "square", "set"}};
    return {{"first", "first-attachment", "image/webp", document},
            {"second", "second-attachment", "image/webp", document}};
}
}

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    try {
        animation::StickerPlaybackScope scope{backend::make_backend("project"), "account", "actor", "peer", 1};
        require(bool(scope.backend), "the project provider is unavailable");
        {
            QPointer<animation::StickerPlayback> owner;
            int checks = 0;
            owner = new animation::StickerPlayback({
                [&](const auto&, const auto&) {
                    ++checks;
                    delete owner.data();
                    return true;
                }, {}});
            owner->synchronize(scope, items(), true, false);
            require(!owner && checks == 1, "destroying a validation owner continued checking entries");
        }
        for (const int action : {0, 1, 2}) {
            QPointer<animation::StickerPlayback> owner;
            int clears = 0;
            owner = new animation::StickerPlayback({{}, [&](const auto&, QImage, QString) {
                ++clears;
                delete owner.data();
            }});
            owner->synchronize(scope, items(), true, false);
            if (action == 0) {
                owner->clear();
            } else if (action == 1) {
                auto changed = scope;
                ++changed.generation;
                owner->synchronize(changed, items(), true, false);
            } else {
                owner->synchronize(scope, {}, true, false);
            }
            require(!owner && clears == 1, "a retirement callback continued after destroying its owner");
        }
        {
            QPointer<animation::StickerPlayback> owner;
            int clears = 0;
            owner = new animation::StickerPlayback({{}, [&](const auto&, QImage, QString) {
                ++clears;
                owner->synchronize(scope, {}, false, false);
            }});
            owner->synchronize(scope, items(), true, false);
            owner->clear();
            require(owner && clears == 1, "a retirement callback continued after reentrant synchronization");
            delete owner.data();
        }
        for (const bool destroy_on_validation : {false, true}) {
            QPointer<animation::StickerPlayback> owner;
            bool workers_started = false;
            owner = new animation::StickerPlayback({[&](const auto&, const auto&) {
                if (workers_started && destroy_on_validation) {
                    delete owner.data();
                }
                return true;
            }, [&](const auto&, QImage, QString) {
                delete owner.data();
            }});
            owner->synchronize(scope, items(), true, false);
            workers_started = true;
            QElapsedTimer elapsed;
            elapsed.start();
            while (owner && elapsed.elapsed() < 5000) {
                QCoreApplication::processEvents();
                QThread::msleep(1);
            }
            require(!owner, "a worker callback did not safely destroy the playback owner");
        }
        {
            QPointer<animation::StickerPlayback> owner;
            int checks = 0;
            owner = new animation::StickerPlayback({[&](const auto&, const auto&) {
                ++checks;
                owner->synchronize(scope, {}, false, false);
                return true;
            }, {}});
            owner->synchronize(scope, items(), true, false);
            require(owner && checks == 1, "a validation callback continued after reentrant synchronization");
            delete owner.data();
        }
        QThreadPool::globalInstance()->waitForDone();
        QCoreApplication::processEvents();
        std::cout << "[ok] sticker callbacks safely destroy or resynchronize their owner; retired workers drained\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
