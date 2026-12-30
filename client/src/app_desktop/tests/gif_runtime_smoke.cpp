#include "app_desktop/tests/gif_runtime_smoke.h"

#include "app_desktop/desktop_widgets.h"
#include "app_desktop/bubble_list_view.h"
#include "app_desktop/media/native_gif_playback.h"
#include "app_desktop/tests/fixtures/animation_mp4.h"
#include "backend/chat_backend.h"

#include <QApplication>
#include <QAction>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QPointer>
#include <QScrollArea>
#include <QScopeGuard>
#include <QTabBar>
#include <QThread>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
class InlineGeometryProbeView final : public BubbleListView {
public:
    QRect visualRect(const QModelIndex& index) const override {
        if (recording_) {
            queries_.push_back(index.data(BubbleMessageModel::MessageIdRole).toString());
        }
        return BubbleListView::visualRect(index);
    }

    QJsonArray observe(const std::function<void()>& synchronize) {
        queries_ = {};
        recording_ = true;
        const auto restore = qScopeGuard([this] { recording_ = false; });
        synchronize();
        return queries_;
    }

private:
    bool recording_ = false;
    mutable QJsonArray queries_;
};

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
QJsonArray geometry(const QWidget* widget) {
    const auto rect = widget ? widget->geometry() : QRect();
    return {rect.x(), rect.y(), rect.width(), rect.height()};
}
} // namespace

BubbleListView* make_inline_geometry_probe() {
    return new InlineGeometryProbeView();
}

QJsonArray observe_inline_geometry(BubbleListView* view, const std::function<void()>& synchronize) {
    auto* probe = dynamic_cast<InlineGeometryProbeView*>(view);
    require(probe && synchronize, "the actual inline playback geometry probe is unavailable");
    return probe->observe(synchronize);
}

void verify_gif_runtime(const GifRuntimeSmokeActions& actions) {
    std::string ordinary_message;
    if (actions.inline_geometry) {
        const auto ordinary = actions.provider->send_message("conv_alice_bob", "Inline geometry ordinary text");
        require(ordinary.ok && !ordinary.message_id.empty(), "real ordinary geometry-control send failed");
        ordinary_message = ordinary.message_id;
    }
    const auto animation = QByteArray::fromBase64(test_fixtures::animation_mp4_base64);
    const media::DocumentMedia attributes{media::DocumentMediaKind::Animation, 64, 48, 1000};
    const auto source = actions.provider->send_attachment_with_document_media(
        "conv_alice_bob", "", "desktop-library-animation.mp4", "video/mp4", animation.toStdString(), attributes);
    require(source.ok, "real GIF library source upload failed");
    actions.prepare();
    if (actions.inline_geometry) {
        const auto observed = actions.inline_geometry();
        const auto ordinary = QString::fromStdString(ordinary_message);
        const auto gifs = observed.value("gifs").toArray();
        const auto stickers = observed.value("stickers").toArray();
        require(!gifs.isEmpty(), "eligible real animation skipped its geometry check");
        for (const auto& query : gifs) {
            require(query.toString() != ordinary, "ordinary text triggered GIF geometry work");
        }
        for (const auto& query : stickers) {
            require(query.toString() != ordinary, "ordinary text triggered sticker geometry work");
        }
        std::cout << "[ok ] actual inline media synchronization filtered ordinary text before geometry checks\n";
    }
    QPointer<NativeEmojiPanel> panel = actions.open_selector();
    require(panel, "real GIF selector did not open");
    panel->setHoverEnabled(false);
    panel->resize(345, 320);
    auto* tabs = panel->findChild<QTabBar*>("emojiPanelTabs");
    require(tabs, "real GIF selector tabs were missing");
    tabs->setCurrentIndex(2);
    QPointer<NativeGifPanel> gifs = dynamic_cast<NativeGifPanel*>(panel->findChild<QWidget*>("nativeGifCatalog"));
    QPointer<NativeTaggedTextEdit> search = panel->findChild<NativeTaggedTextEdit*>("gifPanelSearch");
    require(gifs && search, "real GIF search controls were missing");
    const auto cells = [&] {
        return gifs ? gifs->findChildren<QPushButton*>("gifCatalogItem") : QList<QPushButton*>();
    };
    QJsonArray trace;
    QElapsedTimer elapsed;
    elapsed.start();
    QString previous;
    const auto snapshot = [&](const QString& stage) {
        auto state = actions.context ? actions.context() : QJsonObject();
        state["stage"] = stage;
        state["platform"] = QApplication::platformName();
        state["panel_visible"] = panel && panel->isVisible();
        state["panel_hiding"] = panel && panel->isHiding();
        state["panel_docked"] = panel && panel->isDocked();
        state["selection_valid"] = panel && panel->selectionContextValid();
        state["panel_geometry"] = geometry(panel);
        state["gifs_visible"] = gifs && gifs->isVisible();
        state["gifs_geometry"] = geometry(gifs);
        if (gifs) {
            if (const auto* scroll = gifs->findChild<QScrollArea*>("gifCatalogScroll")) {
                state["viewport_geometry"] = geometry(scroll->viewport());
            }
        }
        const auto current = cells();
        state["cells"] = current.size();
        if (!current.isEmpty()) {
            const auto* cell = current.first();
            state["cell_geometry"] = geometry(cell);
            state["cell_visible"] = cell->isVisible();
            state["cell_region_empty"] = cell->visibleRegion().isEmpty();
            state["frames"] = cell->property("gifFrameNumber").toInt();
            state["preview_state"] = cell->property("gifPreviewState").toString();
            state["preview_error"] = cell->property("gifPreviewError").toString();
            state["preview_ready"] = cell->property("gifPreviewReady").toBool();
            state["preview_position"] = cell->property("gifPreviewPosition").toLongLong();
            state["preview_duration"] = cell->property("gifPreviewDuration").toLongLong();
            state["preview_waiting"] = cell->property("gifPreviewWaiting").toBool();
        }
        return state;
    };
    const auto record = [&](const QString& stage) {
        auto state = snapshot(stage);
        const auto serialized = QString::fromUtf8(QJsonDocument(state).toJson(QJsonDocument::Compact));
        if (serialized != previous && trace.size() < 500) {
            previous = serialized;
            state["elapsed_ms"] = elapsed.elapsed();
            trace.append(state);
        }
    };
    const auto save_trace = [&] {
        if (!actions.evidence.isEmpty()) {
            QFile file(QDir(actions.evidence).filePath("gif-runtime-trace.json"));
            require(file.open(QIODevice::WriteOnly), "GIF runtime trace could not open");
            require(file.write(QJsonDocument(trace).toJson()) > 0, "GIF runtime trace could not save");
        }
    };
    const auto wait = [&](const QString& stage, const std::function<bool()>& predicate) {
        QElapsedTimer timer;
        timer.start();
        while (!predicate() && timer.elapsed() < 8000) {
            QApplication::processEvents(QEventLoop::AllEvents, 10);
            record(stage);
            QThread::msleep(1);
        }
        record(stage);
        if (!predicate()) {
            save_trace();
            if (panel) {
                panel->grab().save(QDir(actions.evidence).filePath("gif-runtime-failure.png"));
            }
            std::cerr << "[gif-runtime-failure] "
                      << QJsonDocument(snapshot(stage)).toJson(QJsonDocument::Compact).constData() << std::endl;
        }
        return predicate();
    };
    {
        const auto catalogue = actions.provider->gif_catalog_query(
            {actions.provider->user_id(), "desktop-library-animation", {}, 1});
        const auto found = std::find_if(catalogue.items.begin(), catalogue.items.end(), [&](const auto& item) {
            return item.attachment_id == source.attachment_id;
        });
        require(catalogue.state == media::GifState::Ready && found != catalogue.items.end(),
            "the shared GIF playback component needs an actual canonical source");
        const auto item = *found;
        QImage frame;
        QString failure;
        int frames = 0;
        NativeGifPlayback::Callbacks callbacks;
        callbacks.frame = [&](QImage image) {
            frame = std::move(image);
            if (!frame.isNull()) {
                ++frames;
            }
        };
        callbacks.error = [&](QString error) { failure = std::move(error); };
        NativeGifPlayback playback(callbacks);
        playback.load(item, [provider = actions.provider, item] {
            return provider->fetch_attachment(item.attachment_id);
        }, [] { return QString(); }, false);
        require(wait("component-poster", [&] { return frames > 0 || !failure.isEmpty(); })
            && failure.isEmpty() && !frame.isNull(), "the paused GIF did not decode its real poster");
        const auto poster = frame.copy();
        QElapsedTimer paused;
        paused.start();
        require(wait("component-paused", [&] { return paused.elapsed() >= 200; })
            && frames == 1 && frame == poster, "a paused GIF advanced beyond its real first poster");
        playback.set_animated(true);
        require(wait("component-resumed", [&] { return frame != poster || !failure.isEmpty(); })
            && failure.isEmpty() && frames >= 2 && frame != poster,
            "resuming the shared GIF player did not advance actual pixels");
        playback.clear();
        struct HeldFetch {
            std::mutex mutex;
            std::condition_variable ready;
            bool started = false, released = false, finished = false, fetched = false;
        };
        for (const bool destroy : {false, true}) {
            auto gate = std::make_shared<HeldFetch>();
            frames = 0;
            failure.clear();
            bool retired = false;
            auto held = std::make_unique<NativeGifPlayback>(callbacks);
            held->load(item, [provider = actions.provider, item, gate] {
                {
                    std::unique_lock lock(gate->mutex);
                    gate->started = true;
                    gate->ready.notify_all();
                    if (!gate->ready.wait_for(lock, std::chrono::seconds(5), [&] { return gate->released; })) {
                        throw std::runtime_error("The owned GIF fetch barrier timed out");
                    }
                }
                auto result = provider->fetch_attachment(item.attachment_id);
                {
                    std::lock_guard lock(gate->mutex);
                    gate->finished = true;
                    gate->fetched = result.ok;
                }
                return result;
            }, [&] { return retired ? QString("context") : QString(); });
            const auto release = [&] {
                std::lock_guard lock(gate->mutex);
                gate->released = true;
                gate->ready.notify_all();
            };
            try {
                require(wait("component-held-fetch", [&] {
                    std::lock_guard lock(gate->mutex);
                    return gate->started;
                }), "the real shared GIF fetch never reached its controlled barrier");
                if (destroy) {
                    held.reset();
                } else {
                    retired = true;
                    held->clear();
                }
                release();
                require(wait("component-retired-fetch", [&] {
                    std::lock_guard lock(gate->mutex);
                    return gate->finished;
                }), "the retired GIF did not complete its real source fetch");
                QElapsedTimer drained;
                drained.start();
                require(wait("component-retired-drain", [&] { return drained.elapsed() >= 100; }),
                    "the retired GIF callback drain timed out");
                {
                    std::lock_guard lock(gate->mutex);
                    require(gate->fetched && frames == 0 && failure.isEmpty(),
                        "a retired GIF applied a late result or used a fabricated successful fetch");
                }
            } catch (...) {
                release();
                throw;
            }
        }
        std::cout << "[ok ] shared GIF playback kept a paused poster, resumed real frames and retired held real fetches\n";
    }
    search->setPlainText("desktop-library-animation");
    require(wait("search", [&] { return cells().size() == 1; }),
            "real GIF search did not return the uploaded document");
    require(wait("search-animation",
                 [&] { return cells().size() == 1 && cells().first()->property("gifFrameNumber").toInt() >= 2; }),
            "real GIF search result did not decode and animate");
    const auto first_image = cells().first()->grab().toImage();
    require(
        wait("search-motion", [&] { return cells().size() == 1 && cells().first()->grab().toImage() != first_image; }),
        "real GIF search pixels did not change");
    const auto toggle = [&] {
        const auto current = cells();
        require(current.size() == 1, "real GIF context target disappeared");
        auto* cell = current.first();
        QMetaObject::invokeMethod(cell, "customContextMenuRequested", Qt::DirectConnection,
                                  Q_ARG(QPoint, QPoint(10, 10)));
        auto* menu = cell->findChild<QMenu*>("gifCatalogMenu");
        auto* action = menu ? menu->findChild<QAction*>("gifCatalogSave") : nullptr;
        require(action, "real GIF context menu omitted its save/remove action");
        action->trigger();
        menu->close();
    };
    toggle();
    search->clear();
    require(wait("save-copy",
                 [&] {
                     return cells().size() == 1 &&
                            cells().first()->property("gifId").toString().startsWith("saved_gif_");
                 }),
            "saving a real GIF did not load its private copy");
    require(wait("saved-animation",
                 [&] { return cells().size() == 1 && cells().first()->property("gifFrameNumber").toInt() >= 2; }),
            "the real saved GIF copy did not decode and animate");
    require(gifs->grab().save(QDir(actions.evidence).filePath("real-gif-library.png")),
            "real GIF library screenshot failed");
    auto observer = actions.second_device();
    require(observer && observer->user_id() == actions.provider->user_id(), "the second GIF device could not sign in");
    const auto actor = actions.provider->user_id();
    const auto saved = observer->gif_catalog_query({actor, "", "", 1});
    require(saved.items.size() == 1 &&
                observer->gif_catalog_set_saved(actor, saved.scope, saved.revision, saved.items.front(), false),
            "the second device could not remove the saved GIF");
    require(wait("remote-removal", [&] { return cells().empty(); }),
            "the open GIF selector did not refresh another device's removal");
    search->setPlainText("desktop-library-animation");
    require(wait("recover-search", [&] { return cells().size() == 1; }),
            "real GIF search did not recover after removal");
    cells().first()->click();
    require(wait("send-animation", [&] { return actions.animation_sent(source.attachment_id); }),
            "clicking a real GIF search result did not send an animation through the upload service");
    observer->disconnect();
    save_trace();
    std::cout << "[ok ] desktop searched, animated, saved, synchronized and sent real service GIFs\n";
}
} // namespace telegram_like::client::app_desktop
