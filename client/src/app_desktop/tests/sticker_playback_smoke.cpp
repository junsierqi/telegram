#include "app_desktop/tests/sticker_playback_smoke.h"
#include "animation/sticker_playback.h"
#include "app_desktop/bubble_list_view.h"
#include "app_desktop/preview_backend.h"
#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDialog>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QPainter>
#include <QPointer>
#include <QSet>
#include <QThreadPool>
#include <QTimer>
#include <QVBoxLayout>
#include <iostream>
#include <algorithm>
#include <array>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool ok, const char* message) {
    if (!ok) {
        throw std::runtime_error(message);
    }
}
void settle(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}
bool wait(const std::function<bool()>& predicate) {
    QElapsedTimer clock;
    clock.start();
    while (!predicate() && clock.elapsed() < 5000) {
        settle(10);
    }
    return predicate();
}
QByteArray read(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Sticker fixture missing");
    return file.readAll();
}
QByteArray sha(const QImage& image) {
    return QCryptographicHash::hash(QByteArray(reinterpret_cast<const char*>(image.constBits()), image.sizeInBytes()),
                                    QCryptographicHash::Sha256)
        .toHex();
}
} // namespace
void run_native_sticker_playback_smoke() {
    const auto arguments = QCoreApplication::arguments();
    const auto directory = arguments.indexOf("--smoke-save-dir");
    require(directory >= 0 && directory + 1 < arguments.size(), "Sticker smoke needs an isolated capture directory");
    const QDir output(arguments[directory + 1]);
    backend::SyncResult initial;
    initial.ok = true;
    backend::SyncedConversation room;
    room.conversation_id = "sticker-room";
    room.title = "Sticker fixtures";
    room.peer_kind = "user";
    room.participant_user_ids = {"alice", "bob"};
    initial.conversations.push_back(room);
    const auto provider = make_preview_backend(initial, "alice");
    require(provider->capabilities().document_media_upload, "Preview typed upload unavailable");
    const QDir fixtures(QString::fromUtf8(STICKER_TEST_FIXTURES));
    const std::array<std::pair<const char*, media::StickerFormat>, 3> sources{
        {{"square.webp", media::StickerFormat::Webp},
         {"moving_square.tgs", media::StickerFormat::Tgs},
         {"transparent.webm", media::StickerFormat::Webm}}};
    std::vector<animation::StickerPlaybackItem> items;
    for (const auto& [file, format] : sources) {
        const auto bytes = read(fixtures.filePath(file));
        const auto mime = std::string(media::sticker_mime(format));
        media::DocumentMedia document{
            media::DocumentMediaKind::Sticker, 64, 64, format == media::StickerFormat::Webp ? 0 : 1000,
            media::StickerDocument{format, media::StickerSetKind::Regular, "square", "opaque-sticker-set"}};
        const auto sent = provider->send_attachment_with_document_media(
            room.conversation_id, "", file, mime, std::string(bytes.constData(), bytes.size()), document);
        require(sent.ok && sent.document_media == document, "Actual typed sticker upload lost attributes");
        items.push_back({sent.message_id, sent.attachment_id, mime, document});
    }
    const auto before = provider->conversation_sync().conversations[0].messages.size();
    const auto badMime = provider->send_attachment_with_document_media(room.conversation_id, "", "bad.mp4", "video/mp4",
                                                                       "x", items[0].document);
    require(!badMime.ok && badMime.error_code == "invalid_document_media", "Preview mismatched sticker MIME accepted");
    int progress = 0;
    const auto oversized = provider->send_attachment_chunked_with_document_media(
        room.conversation_id, "", "too-large.webp", "image/webp", std::string(media::maximum_sticker_bytes + 1, 'x'),
        items[0].document, [&](auto, auto) { ++progress; });
    require(!oversized.ok && progress == 0 && provider->conversation_sync().conversations[0].messages.size() == before,
            "Invalid preview upload wrote state/progress");
    const auto forwarded = provider->forward_message(room.conversation_id, items[0].message, room.conversation_id);
    require(forwarded.ok && forwarded.document_media == items[0].document, "Forward lost sticker attributes");
    items.push_back({forwarded.message_id, forwarded.attachment_id, items[0].mime, items[0].document});

    DesktopChatStore store;
    QWidget host;
    host.setWindowTitle("Isolated sticker regression");
    host.resize(680, 540);
    auto* layout = new QVBoxLayout(&host);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* view = new BubbleListView(&host);
    layout->addWidget(view);
    store.set_account_scope("sticker-fixture-provider");
    store.set_current_user("alice");
    store.apply_sync(provider->conversation_sync());
    store.set_selected_conversation(room.conversation_id);
    auto* model = dynamic_cast<BubbleMessageModel*>(view->model());
    require(model, "Sticker model missing");
    model->setDateSeparatorsEnabled(false);
    view->setStore(&store, "alice");
    host.show();
    view->scrollToBottom();
    qApp->processEvents();
    animation::StickerPlaybackScope scope{provider, store.account_scope(), "alice", room.conversation_id, 1};
    QHash<QString, QSet<QByteArray>> seen;
    QHash<QString, QByteArray> firstFrame, lastFrame;
    int published = 0, errors = 0;
    bool alphaPreserved = true;
    QString timingId;
    QElapsedTimer timingClock;
    qint64 timingStart = -1;
    std::array<qint64, 4> timing{-1, -1, -1, -1};
    const std::array<QRect, 4> timingBounds{QRect(10, 10, 21, 21), QRect(15, 10, 21, 21), QRect(20, 10, 21, 21),
                                            QRect(25, 10, 21, 21)};
    const QPointer<BubbleListView> life(view);
    animation::StickerPlayback::Callbacks callbacks{
        [&](const animation::StickerPlaybackScope& expected, const animation::StickerPlaybackItem& item) {
            return expected == scope && std::find(items.begin(), items.end(), item) != items.end();
        },
        [&](const animation::StickerPlaybackItem& item, QImage image, QString error) {
            if (!image.isNull()) {
                ++published;
                const auto key = QString::fromStdString(item.message);
                const auto hash = sha(image);
                seen[key].insert(hash);
                if (!firstFrame.contains(key)) {
                    firstFrame.insert(key, hash);
                }
                lastFrame[key] = hash;
                alphaPreserved &= qAlpha(image.pixel(0, 0)) == 0;
            }
            if (!image.isNull() && QString::fromStdString(item.message) == timingId) {
                QRect bounds;
                for (int y = 0; y < image.height(); ++y) {
                    for (int x = 0; x < image.width(); ++x) {
                        if (qAlpha(image.pixel(x, y))) {
                            bounds |= QRect(x, y, 1, 1);
                        }
                    }
                }
                for (int i = 0; i < 4; ++i) {
                    if (bounds == timingBounds[i] && timing[i] < 0) {
                        if (i == 0) {
                            timingStart = timingClock.elapsed();
                        }
                        if (timingStart >= 0) {
                            timing[i] = timingClock.elapsed() - timingStart;
                        }
                    }
                }
            }
            if (!error.isEmpty()) {
                ++errors;
            }
            if (life) {
                life->set_sticker_frame(QString::fromStdString(item.message), QString::fromStdString(item.attachment),
                                        item.document, QPixmap::fromImage(image), std::move(error));
            }
        }};
    animation::StickerPlayback playback(callbacks, &host);
    const auto row = [&](const std::string& id) {
        for (int i = 0; i < view->model()->rowCount(); ++i) {
            auto index = view->model()->index(i, 0);
            if (index.data(BubbleMessageModel::MessageIdRole).toString() == QString::fromStdString(id)) {
                return index;
            }
        }
        return QModelIndex{};
    };
    playback.synchronize(scope, items, true, true);
    require(wait([&] {
                return seen[QString::fromStdString(items[0].message)].size() == 1 &&
                       seen[QString::fromStdString(items[1].message)].size() > 1 &&
                       seen[QString::fromStdString(items[2].message)].size() > 1;
            }),
            "Actual native sticker decoders did not animate");
    for (const auto& item : items) {
        const auto index = row(item.message);
        require(index.isValid() && index.data(BubbleMessageModel::StickerDocumentRole).toBool() &&
                    index.data(BubbleMessageModel::StickerLoadedRole).toBool() &&
                    !index.data(BubbleMessageModel::AnimatedDocumentRole).toBool() &&
                    index.data(BubbleMessageModel::GifKindRole).toInt() == -1,
                "Native sticker roles/ordinary GIF route differ");
    }
    require(errors == 0 && alphaPreserved, "Valid native sticker decode/alpha failed");
    playback.synchronize(scope, items, true, false);
    settle(100);
    const int frozen = published;
    settle(180);
    require(published == frozen, "Power-paused stickers continued rendering");
    playback.synchronize(scope, items, true, true);
    require(wait([&] { return published > frozen; }), "Power recovery did not resume");
    host.hide();
    playback.synchronize(scope, items, false, true);
    settle(100);
    const int hidden = published;
    settle(160);
    require(published == hidden, "Hidden/modal-covered stickers published frames");
    host.show();
    playback.synchronize(scope, items, true, true);
    require(wait([&] {
                return published > hidden && row(items[0].message).data(BubbleMessageModel::StickerLoadedRole).toBool();
            }),
            "Static/animated visibility recovery failed");
    QDialog cover(&host);
    cover.setWindowModality(Qt::WindowModal);
    cover.show();
    playback.synchronize(scope, items, false, true);
    settle(100);
    const int covered = published;
    settle(150);
    require(published == covered, "Modal-covered stickers published frames");
    cover.close();
    playback.synchronize(scope, items, true, true);
    require(wait([&] { return published > covered; }), "Modal recovery failed");
    playback.synchronize(scope, items, true, true, false);
    settle(2300);
    const int once = published;
    settle(200);
    require(published == once &&
                lastFrame[QString::fromStdString(items[1].message)] ==
                    firstFrame[QString::fromStdString(items[1].message)] &&
                lastFrame[QString::fromStdString(items[2].message)] ==
                    firstFrame[QString::fromStdString(items[2].message)],
            "Once policy did not stop on initial frame");
    playback.synchronize(scope, items, true, true, true);
    require(wait([&] { return published > once; }), "Loop policy recovery failed");
    // Actual delegate paint: transparent corner beside the fixed red square
    // must expose the caller background, not a photo/video/message fill.
    playback.synchronize(scope, items, true, false);
    settle(100);
    auto* delegate = dynamic_cast<BubbleDelegate*>(view->itemDelegate());
    require(delegate, "Actual bubble delegate missing");
    QStyleOptionViewItem option;
    option.rect = QRect(0, 0, 600, 180);
    const auto index = row(items[0].message);
    QImage canvas(600, 180, QImage::Format_ARGB32_Premultiplied);
    const QColor background(27, 39, 51);
    canvas.fill(background);
    {
        QPainter painter(&canvas);
        delegate->paint(&painter, option, index);
    }
    QRect colored;
    for (int y = 0; y < 150; ++y) {
        for (int x = 0; x < 600; ++x) {
            const auto color = canvas.pixelColor(x, y);
            if (color.red() > 210 && color.green() < 60 && color.blue() > 60 && color.blue() < 100) {
                colored |= QRect(x, y, 1, 1);
            }
        }
    }
    require(canvas.save(output.filePath("native-sticker-transparent.png")) &&
                view->grab().save(output.filePath("native-sticker-timeline.png")),
            "Native sticker capture failed");
    std::cout << "[sticker-paint] colored=" << colored.x() << ',' << colored.y() << ',' << colored.width() << ','
              << colored.height()
              << " thumbnail=" << index.data(BubbleMessageModel::ThumbnailRole).value<QPixmap>().width() << 'x'
              << index.data(BubbleMessageModel::ThumbnailRole).value<QPixmap>().height() << " alphaCorner="
              << (colored.isEmpty() ? QString("empty")
                                    : canvas.pixelColor(colored.left() - 4, colored.top() - 4).name())
                     .toStdString()
              << std::endl;
    require(colored.width() == 32 && colored.height() == 32 &&
                canvas.pixelColor(colored.left() - 4, colored.top() - 4) == background,
            "Sticker delegate cropped, expanded or filled alpha");
    require(delegate->photoRect(option, index).isEmpty() && delegate->attachmentCardRect(option, index).isEmpty(),
            "Sticker retained photo/file click surface");
    NativeGifPreviewInfo stale;
    stale.kind = 1;
    stale.dimensions = {900, 400};
    stale.loaded = true;
    const auto attachment = QString::fromStdString(items[0].attachment);
    QPixmap unrelated(32, 32);
    unrelated.fill(Qt::blue);
    view->setThumbnailCache({{attachment, unrelated}}, {{attachment, 9999}}, {{attachment, stale}});
    require(index.data(BubbleMessageModel::MediaDimensionsRole).toSize() == QSize(64, 64) &&
                index.data(BubbleMessageModel::VideoDurationRole).toLongLong() == -1 &&
                index.data(BubbleMessageModel::GifKindRole).toInt() == -1 &&
                !index.data(BubbleMessageModel::GifLoadedRole).toBool() &&
                index.data(BubbleMessageModel::ThumbnailRole).value<QPixmap>().size() == QSize(64, 64),
            "Old GIF/video cache contaminated sticker roles");
    playback.synchronize(scope, {}, true, true);
    require(!row(items[0].message).data(BubbleMessageModel::StickerLoadedRole).toBool(),
            "Offscreen sticker frame retained");

    // Queue actual old-owner fetch/decode, change owner before dispatching GUI
    // results, then drain work to prove a late result cannot become a new frame.
    const auto originalScope = scope;
    for (int boundary = 0; boundary < 5; ++boundary) {
        playback.clear();
        scope = originalScope;
        scope.generation += 10 * boundary;
        playback.synchronize(scope, items, true, true);
        const int beforeLate = published;
        if (boundary == 0) {
            scope.actor = "other";
        }
        if (boundary == 1) {
            scope.account = "other-provider";
        }
        if (boundary == 2) {
            scope.peer = "other-room";
        }
        if (boundary == 3) {
            scope.backend = make_preview_backend(initial, "alice");
        }
        if (boundary == 4) {
            ++scope.generation;
        }
        // Deliberately do not synchronize yet: the dynamic owner guard must
        // reject the old result during the gap before the next view scan.
        require(QThreadPool::globalInstance()->waitForDone(5000), "Old sticker tasks failed to finish");
        qApp->processEvents();
        require(published == beforeLate && !row(items[0].message).data(BubbleMessageModel::StickerLoadedRole).toBool(),
                "Late old actor/provider/account/peer/session fetch restored frame");
    }
    playback.clear();
    scope = originalScope;
    scope.generation += 100;
    const int beforeClose = published;
    auto* doomed = new animation::StickerPlayback(callbacks, &host);
    doomed->synchronize(scope, items, true, true);
    delete doomed;
    require(QThreadPool::globalInstance()->waitForDone(5000), "Closed sticker tasks failed to finish");
    qApp->processEvents();
    require(published == beforeClose, "Closed player published a late frame");
    playback.synchronize(scope, items, true, false);
    require(wait([&] { return row(items[0].message).data(BubbleMessageModel::StickerLoadedRole).toBool(); }),
            "Fresh owner failed to recover");
    auto changed = provider->conversation_sync();
    for (auto& message : changed.conversations[0].messages) {
        if (message.message_id == items[0].message) {
            message.document_media = media::DocumentMedia{media::DocumentMediaKind::Regular, 64, 64, 0};
        }
    }
    store.apply_sync(changed);
    view->setStore(&store, "alice");
    require(!row(items[0].message).data(BubbleMessageModel::StickerDocumentRole).toBool() &&
                !row(items[0].message).data(BubbleMessageModel::StickerLoadedRole).toBool(),
            "Type change retained sticker state");
    life->set_sticker_frame(QString::fromStdString(items[0].message), QString::fromStdString(items[0].attachment),
                            items[0].document, QPixmap::fromImage(canvas));
    require(!row(items[0].message).data(BubbleMessageModel::StickerLoadedRole).toBool(),
            "Old metadata frame was accepted");
    store.apply_message_deleted(room.conversation_id, items[1].message);
    view->setStore(&store, "alice");
    require(!row(items[1].message).data(BubbleMessageModel::StickerDocumentRole).toBool() &&
                !row(items[1].message).data(BubbleMessageModel::StickerLoadedRole).toBool(),
            "Deleted sticker retained frame");
    playback.clear();
    const auto malformed = provider->send_attachment_with_document_media(room.conversation_id, "", "broken.webp",
                                                                         "image/webp", "broken", items[0].document);
    require(malformed.ok, "Malformed decoder fixture upload missing");
    store.apply_sync(provider->conversation_sync());
    view->setStore(&store, "alice");
    items = {{malformed.message_id, malformed.attachment_id, "image/webp", items[0].document}};
    ++scope.generation;
    playback.synchronize(scope, items, true, true);
    require(wait([&] {
                return !row(malformed.message_id).data(BubbleMessageModel::StickerErrorRole).toString().isEmpty();
            }),
            "Malformed sticker did not expose decode error");
    require(!row(malformed.message_id).data(BubbleMessageModel::StickerLoadedRole).toBool(),
            "Malformed metadata faked loaded frame");
    playback.clear();
    // Independent ffprobe reference: PTS0/100/600/900ms, duration1000ms,
    // despite packet DefaultDuration250ms. Only timestamp bytes are patched;
    // alpha bounds come from the pre-adapter libvpx raw reference, not this UI.
    auto irregular = read(fixtures.filePath("transparent.webm"));
    require(QCryptographicHash::hash(irregular, QCryptographicHash::Sha256).toHex() ==
                "01ac69ecd60e878918d55bb7cd06a65d9e023f75d2fb9c798e5dc16cca91861a",
            "Timing input changed");
    const std::array<std::array<int, 3>, 5> patches{
        {{639, 250, 100}, {690, 1, 2}, {691, 244, 88}, {740, 2, 3}, {741, 238, 132}}};
    for (const auto& patch : patches) {
        require(quint8(irregular.at(patch[0])) == patch[1], "Timing patch baseline differs");
        irregular[patch[0]] = char(patch[2]);
    }
    require(QCryptographicHash::hash(irregular, QCryptographicHash::Sha256).toHex() ==
                "6977207cde187badce0d87c19539905287f55cedbd281113cff80a7ae5db5221",
            "Independent irregular clip changed");
    auto irregularDocument = items[0].document;
    irregularDocument.sticker->format = media::StickerFormat::Webm;
    irregularDocument.duration_ms = 1000;
    const auto irregularUpload = provider->send_attachment_with_document_media(
        room.conversation_id, "", "irregular.webm", "video/webm", std::string(irregular.constData(), irregular.size()),
        irregularDocument);
    require(irregularUpload.ok, "Irregular timing fixture upload failed");
    store.apply_sync(provider->conversation_sync());
    view->setStore(&store, "alice");
    view->scrollToBottom();
    items = {{irregularUpload.message_id, irregularUpload.attachment_id, "video/webm", irregularDocument}};
    ++scope.generation;
    timingId = QString::fromStdString(irregularUpload.message_id);
    timingClock.start();
    playback.synchronize(scope, items, true, true, false);
    require(wait([&] { return std::all_of(timing.begin(), timing.end(), [](auto value) { return value >= 0; }); }),
            "Irregular sticker frames did not arrive");
    std::cout << "[sticker-clock] actual_ms=" << timing[0] << ',' << timing[1] << ',' << timing[2] << ',' << timing[3]
              << std::endl;
    const std::array<qint64, 4> expected{0, 100, 600, 900};
    for (int i = 0; i < 4; ++i) {
        require(qAbs(timing[i] - expected[i]) <= 60, "Sticker presentation ignored source timestamps");
    }
    playback.clear();
    host.close();
    std::cout << "[ok] actual native sticker WebP/TGS/WebM transparent "
                 "delegate/motion/upload-forward-sync/invalid-before-write/power-hidden-recovery/offscreen/type-delete/"
                 "stale-owner/error cleanup\n";
}
} // namespace telegram_like::client::app_desktop
