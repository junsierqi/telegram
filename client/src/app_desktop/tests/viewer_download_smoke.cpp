#include "app_desktop/tests/viewer_download_smoke.h"
#include "app_desktop/media/native_image_saved_toast.h"
#include <QLabel>
#include <QMouseEvent>
#include <QGraphicsOpacityEffect>
#include <QFontMetrics>
#include <QtMath>
#include <QStringList>
#include "app_desktop/preview_backend.h"
#include "app_desktop/desktop_chat_store.h"
#include "app_desktop/tests/fixtures/animation_mp4.h"
#include "downloads/download_preferences.h"
#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QKeyEvent>
#include <QMenu>
#include <QPointer>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <array>
#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool ok, const char* text) {
    if (!ok) {
        throw std::runtime_error(text);
    }
}
bool wait(const std::function<bool()>& test) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 6000) {
        qApp->processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        if (test()) {
            return true;
        }
        QThread::msleep(5);
    }
    return test();
}
QByteArray read(QString path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Viewer download file missing");
    return file.readAll();
}
void key(QWidget* viewer, Qt::KeyboardModifiers modifiers) {
    QKeyEvent press(QEvent::KeyPress, Qt::Key_S, modifiers);
    QApplication::sendEvent(viewer, &press);
}
} // namespace
void run_viewer_download_smoke(const std::shared_ptr<backend::ChatBackend>& backend, const DesktopChatStore& store,
                               const ViewerDownloadSmokeActions& a) {
    namespace policy = downloads;
    require(backend && is_preview_backend(*backend) && store.selected_conversation() && !a.output.isEmpty(),
            "Viewer download requires isolated preview/output");
    QTemporaryDir root(QDir(a.output).filePath("viewer-download-XXXXXX"));
    require(root.isValid(), "Viewer download root failed");
    const QDir dir(root.path());
    QSettings settings;
    struct Value {
        QString key;
        bool present;
        QVariant value;
    };
    std::array<Value, 3> original;
    int index = 0;
    for (auto name : {policy::ask_path_key, policy::directory_mode_key, policy::custom_directory_key}) {
        original[index++] = {name, settings.contains(name), settings.value(name)};
    }
    QPointer<QWidget> viewer;
    const auto close = [&] {
        if (viewer) {
            viewer->close();
        }
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        qApp->processEvents();
        viewer = nullptr;
    };
    const auto cleanup = qScopeGuard([&] {
        close();
        a.restoreOwner();
        a.retireTemporary();
        a.setFolder({});
        a.setPicker({});
        a.setLocations({}, {});
        for (const auto& v : original) {
            if (v.present) {
                settings.setValue(v.key, v.value);
            } else {
                settings.remove(v.key);
            }
        }
        settings.sync();
    });
    require(policy::set_ask_path(settings, false) && policy::set_directory(settings, policy::DirectoryMode::System),
            "Viewer preferences fixture failed");
    a.setLocations(dir.filePath("default"), dir.filePath("owned-temp"));
    QStringList reveals;
    require(bool(a.setFolder), "Viewer folder interception missing");
    a.setFolder([&](const QString& path) {
        reveals.push_back(path);
        return true;
    });
    QString chosen;
    int prompts = 0;
    a.setPicker([&](QString name) {
        ++prompts;
        require(!name.isEmpty(), "Viewer SaveAs lost recommended name");
        return chosen;
    });
    QImage originalImage(48, 32, QImage::Format_ARGB32);
    originalImage.fill(Qt::transparent);
    for (int y = 0; y < 32; ++y) {
        for (int x = 24; x < 48; ++x) {
            originalImage.setPixelColor(x, y, QColor(30, 100, 220, 190));
        }
    }
    QByteArray png;
    QBuffer imageBuffer(&png);
    imageBuffer.open(QIODevice::WriteOnly);
    require(originalImage.save(&imageBuffer, "PNG"), "Viewer source PNG fixture failed");
    const auto peer = store.selected_conversation_id();
    const auto photo = backend->send_attachment(peer, "viewer download fixture", "viewer-original.png", "image/png",
                                                std::string(png.constData(), png.size()));
    require(photo.ok, "Viewer image seed failed");
    a.refresh();
    require(backend
                ->send_attachment(peer, "next viewer fixture", "viewer-next.png", "image/png",
                                  std::string(png.constData(), png.size()))
                .ok,
            "Second viewer item seed failed");
    a.refresh();
    const auto button = [&](const char* name) {
        require(viewer, "Actual viewer missing");
        auto* b = viewer->findChild<QToolButton*>(name);
        require(b, "Actual viewer control missing");
        return b;
    };
    const auto ready = [&] {
        return wait([&] { return viewer && !a.image(viewer).isNull() && button("viewerSave")->isEnabled(); });
    };
    const auto click = [&] {
        require(button("viewerSave")->accessibleName() == "Download" && button("viewerSave")->toolTip() == "Download",
                "Viewer toolbar still describes SaveAs");
        button("viewerSave")->click();
    };
    const auto feedback = [&]() -> NativeImageSavedToast* {
        return viewer ? dynamic_cast<NativeImageSavedToast*>(
                            viewer->findChild<QWidget*>("nativeImageSavedToast", Qt::FindDirectChildrenOnly))
                      : nullptr;
    };
    const auto reveal = [&](const QString& expected, bool keyboard = false) {
        require(wait([&] {
                    auto* value = feedback();
                    auto* effect = value ? qobject_cast<QGraphicsOpacityEffect*>(value->graphicsEffect()) : nullptr;
                    return value && value->isVisible() && effect && effect->opacity() > .99;
                }),
                "Actual image saved feedback missing");
        auto* value = feedback();
        require(value->savedPath() == expected && !value->isWindow() && value->parentWidget() == viewer &&
                    value->window() == viewer,
                "Saved feedback path/owner became a native popup");
        auto* label = value->findChild<QLabel*>("imageSavedText");
        require(label && label->font().pixelSize() == 16 &&
                    label->accessibleName() == "Image was saved to your Downloads folder" &&
                    !label->openExternalLinks(),
                "Source saved text/font/link differs");
        const QFontMetricsF label_metrics(label->font());
        require(label->width() >= qCeil(label_metrics.horizontalAdvance(label->accessibleName()))
                    && label->heightForWidth(label->width()) <= qCeil(label_metrics.height()),
                "Saved image feedback unexpectedly wraps in a wide viewer");
        require(viewer->grab().copy(value->geometry()).save(
                    QDir(a.output).filePath("image-saved-before-link-runtime.png")),
                "Could not capture actual saved-image feedback before activation");
        const auto before = reveals.size();
        if (keyboard) {
            label->setFocus(Qt::TabFocusReason);
            QKeyEvent tab(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
            QApplication::sendEvent(label, &tab);
            require(label->selectedText() == "Downloads", "Keyboard did not select the Downloads anchor");
            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QApplication::sendEvent(label, &enter);
        } else {
            const QFontMetrics metrics(label->font());
            const QPointF position(metrics.horizontalAdvance("Image was saved to your ") +
                                       metrics.horizontalAdvance("Downloads") / 2.,
                                   label->height() / 2.);
            const QPointF global(label->mapToGlobal(position.toPoint()));
            QMouseEvent press(QEvent::MouseButtonPress, position, global, Qt::LeftButton, Qt::LeftButton,
                              Qt::NoModifier);
            QApplication::sendEvent(label, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, position, global, Qt::LeftButton, Qt::NoButton,
                                Qt::NoModifier);
            QApplication::sendEvent(label, &release);
        }
        require(wait([&] { return reveals.size() == before + 1; }) && reveals.back() == expected,
                "Actual saved Downloads link did not reveal committed filename");
    };
    viewer = a.openAttachment(QString::fromStdString(photo.message_id));
    require(ready(), "Photo viewer did not load original image");
    viewer->grab().save(QDir(a.output).filePath("viewer-download-toolbar-runtime.png"));
    const QPointer<QWidget> savedFocus(QApplication::focusWidget());
    click();
    const auto originalPath = dir.filePath("default/viewer-original.png");
    require(wait([&] { return QFileInfo::exists(originalPath); }) && read(originalPath) == png && prompts == 0,
            "Photo toolbar did not download original bytes without picker");
    require(QApplication::focusWidget() == savedFocus, "Saved feedback stole keyboard focus");
    reveal(originalPath);
    viewer->grab().copy(feedback()->geometry()).save(QDir(a.output).filePath("image-saved-toast-runtime.png"));
    viewer->grab().save(QDir(a.output).filePath("viewer-image-saved-runtime.png"));
    const auto previousSize = viewer->size();
    viewer->resize(620, 480);
    qApp->processEvents();
    require(feedback() && qAbs(feedback()->geometry().center().x() - viewer->rect().center().x()) <= 1 &&
                qAbs(feedback()->geometry().center().y() - viewer->rect().center().y()) <= 1,
            "Saved feedback did not follow viewer resize");
    viewer->resize(previousSize);
    qApp->processEvents();
    const auto beforeDefaultFolder = reveals.size();
    a.setFolder({});
    QMetaObject::invokeMethod(feedback()->findChild<QLabel*>("imageSavedText"), "linkActivated", Qt::DirectConnection,
                              Q_ARG(QString, QString("local:show-saved-image")));
    require(reveals.size() == beforeDefaultFolder && feedback() &&
                feedback()->findChild<QLabel*>("imageSavedText")->text().contains("Could not open this folder."),
            "Preview default folder action bypassed guard or hid failure");
    a.setFolder([&](const QString& path) {
        reveals.push_back(path);
        return true;
    });
    click();
    const auto duplicate = dir.filePath("default/viewer-original (2).png");
    require(wait([&] { return QFileInfo::exists(duplicate); }) && read(duplicate) == png,
            "Repeated quick image download changed bytes");
    reveal(duplicate, true);
    require(viewer->findChildren<QWidget*>("nativeImageSavedToast", Qt::FindDirectChildrenOnly).size() == 1,
            "Repeated save stacked feedback widgets");
    require(wait([&] { return !feedback(); }), "Source saved feedback did not expire/retire");
    chosen = dir.filePath("photo-save-as.png");
    key(viewer, Qt::ControlModifier);
    require(wait([&] { return QFileInfo::exists(chosen); }) && read(chosen) == png && prompts == 1,
            "Photo CtrlS changed to ordinary download");
    require(!feedback(), "Explicit image SaveAs invented quick-save feedback");
    chosen = dir.filePath("photo-shift-save-as.png");
    key(viewer, Qt::ControlModifier | Qt::ShiftModifier);
    require(wait([&] { return QFileInfo::exists(chosen); }) && read(chosen) == png && prompts == 2,
            "Photo CtrlShiftS did not use explicit SaveAs");
    chosen = dir.filePath("photo-menu.png");
    bool menuSeen = false;
    QTimer::singleShot(0, viewer, [&] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (!menu) {
            return;
        }
        for (auto* action : menu->actions()) {
            if (action->text() == "Save As...") {
                menuSeen = true;
                menu->grab().save(QDir(a.output).filePath("viewer-download-menu-runtime.png"));
                action->trigger();
                menu->close();
                return;
            }
        }
        menu->close();
    });
    button("viewerMore")->click();
    require(wait([&] { return QFileInfo::exists(chosen); }) && menuSeen && read(chosen) == png && prompts == 3,
            "Actual viewer menu SaveAs changed to ordinary download");
    require(policy::set_ask_path(settings, true), "Viewer Ask fixture failed");
    chosen.clear();
    click();
    require(prompts == 4 && !a.pending(), "Viewer Ask Cancel started a download");
    chosen = dir.filePath("photo-asked.png");
    click();
    require(wait([&] { return QFileInfo::exists(chosen); }) && read(chosen) == png && prompts == 5,
            "Viewer Ask did not use SaveAs");
    require(!feedback(), "Ask image save invented quick-save feedback");
    require(policy::set_ask_path(settings, false) &&
                policy::set_directory(settings, policy::DirectoryMode::Custom, dir.filePath("custom")),
            "Viewer custom preference failed");
    click();
    require(wait([&] { return QFileInfo::exists(dir.filePath("custom/viewer-original.png")); }) && prompts == 5,
            "Viewer custom directory ignored");
    reveal(dir.filePath("custom/viewer-original.png"));
    require(policy::set_directory(settings, policy::DirectoryMode::Temporary), "Viewer Temp fixture failed");
    click();
    const auto temporary = a.temporary();
    require(wait([&] { return QFileInfo::exists(QDir(temporary).filePath("viewer-original.png")); }) && prompts == 5,
            "Viewer owned temp ignored");
    reveal(QDir(temporary).filePath("viewer-original.png"));
    const auto revealedBeforeStale = reveals.size();
    a.invalidate();
    if (auto* value = feedback()) {
        auto* label = value->findChild<QLabel*>("imageSavedText");
        QMetaObject::invokeMethod(label, "linkActivated", Qt::DirectConnection,
                                  Q_ARG(QString, QString("local:show-saved-image")));
    }
    require(reveals.size() == revealedBeforeStale, "Saved feedback revealed another-account file");
    a.restoreOwner();
    require(wait([&] { return !feedback(); }), "Stale owner feedback remained visible");
    const auto blocker = dir.filePath("blocked-download-directory");
    {
        QFile file(blocker);
        require(file.open(QIODevice::WriteOnly) && file.write("owned blocker") == 13,
                "Owned save failure fixture failed");
    }
    a.setLocations(blocker, dir.filePath("owned-temp"));
    require(policy::set_directory(settings, policy::DirectoryMode::System), "Failure directory mode failed");
    click();
    require(wait([&] { return !a.pending(); }) && !feedback() && read(blocker) == "owned blocker",
            "Failed image write reported saved or damaged blocker");
    a.setLocations(dir.filePath("default"), dir.filePath("owned-temp"));
    const auto changedItemPath = dir.filePath("changed-item.png");
    a.setPicker([&](QString) {
        const auto before = a.itemId(viewer);
        QKeyEvent right(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
        QApplication::sendEvent(viewer, &right);
        if (a.itemId(viewer) == before) {
            QKeyEvent left(QEvent::KeyPress, Qt::Key_Left, Qt::NoModifier);
            QApplication::sendEvent(viewer, &left);
        }
        require(a.itemId(viewer) != before, "Picker fixture did not change current media");
        return changedItemPath;
    });
    key(viewer, Qt::ControlModifier);
    require(!QFileInfo::exists(changedItemPath) && !a.pending(), "SaveAs accepted a changed current media item");
    const auto lateDownload = a.command(viewer, false), lateSaveAs = a.command(viewer, true);
    close();
    const auto closedPrompts = prompts;
    lateDownload();
    lateSaveAs();
    require(prompts == closedPrompts && !a.pending(), "Closed viewer accepted a retained save command");
    a.setPicker([&](QString) {
        ++prompts;
        return chosen;
    });
    // Source static and streamed Save shortcuts stay explicit. MP4 animation
    // and regular MP4 reuse independent original fixture bytes, not a screenshot.
    const auto mp4 = QByteArray::fromBase64(test_fixtures::animation_mp4_base64);
    for (bool animated : {false, true}) {
        const auto name = animated ? std::string("viewer-animation.mp4") : std::string("viewer-video.mp4");
        const media::DocumentMedia attrs{
            animated ? media::DocumentMediaKind::Animation : media::DocumentMediaKind::Regular, 64, 48, 1000};
        const auto sent = backend->send_attachment_with_document_media(peer, "", name, "video/mp4",
                                                                       std::string(mp4.constData(), mp4.size()), attrs);
        require(sent.ok, "Viewer video fixture seed failed");
        a.refresh();
        require(policy::set_directory(settings, policy::DirectoryMode::System), "Viewer video default failed");
        viewer = a.openAttachment(QString::fromStdString(sent.message_id));
        require(wait([&] {
                    return viewer && button("viewerSave")->isEnabled() &&
                           (animated ? !a.image(viewer).isNull() : a.streaming(viewer));
                }),
                "Viewer video/animation not ready");
        const auto before = prompts;
        click();
        const auto target = dir.filePath("default/" + QString::fromStdString(name));
        require(wait([&] { return QFileInfo::exists(target); }) && read(target) == mp4 && prompts == before,
                "Viewer video/GIF toolbar lost original bytes");
        require(!feedback(), "Video/GIF invented an image quick-save notification");
        chosen = dir.filePath(animated ? "gif-shortcut.mp4" : "video-shortcut.mp4");
        key(viewer, Qt::ControlModifier | Qt::ShiftModifier);
        require(wait([&] { return QFileInfo::exists(chosen); }) && read(chosen) == mp4 && prompts == before + 1,
                "Streamed SaveAs shortcut used ordinary download");
#ifdef Q_OS_WIN
        if (!animated) {
            chosen = dir.filePath("cached-video.LNK");
            key(viewer, Qt::ControlModifier);
            require(wait([&] { return QFileInfo::exists(chosen + ".download"); }) && !QFileInfo::exists(chosen) &&
                        read(chosen + ".download") == mp4,
                    "Cached video SaveAs bypassed final shortcut masking");
        }
#endif
        close();
    }
    require(preview_set_sharing_disabled(*backend, peer, true).ok, "Viewer protection fixture failed");
    viewer = a.openAttachment(QString::fromStdString(photo.message_id));
    require(wait([&] { return viewer && !a.image(viewer).isNull(); }), "Protected viewer did not load");
    const auto protectedPrompts = prompts;
    button("viewerSave")->click();
    key(viewer, Qt::ControlModifier);
    require(prompts == protectedPrompts && !a.pending(), "Protected viewer exposed a save action");
    close();
    require(preview_set_sharing_disabled(*backend, peer, false).ok, "Viewer protection cleanup failed");
    for (bool history : {true, false}) {
        PreviewOwnPhotosMetadata metadata;
        metadata.account_scope = store.account_scope();
        metadata.current_id = history ? "download-own-photo" : "";
        metadata.full_count = history ? 1 : 0;
        metadata.skipped_before = 0;
        metadata.revision = 1;
        if (history) {
            metadata.photos.push_back({metadata.current_id, originalImage, originalImage, 1700000000000LL, 0, {}});
        }
        require(preview_seed_own_photos(*backend, store.current_user_id(), metadata),
                "Own profile download metadata failed");
        const auto destination = dir.filePath(history ? "profile-history" : "profile-local");
        a.setLocations(destination, dir.filePath("owned-temp"));
        require(policy::set_directory(settings, policy::DirectoryMode::System), "Profile download default failed");
        viewer = a.openProfile(history, originalImage);
        require(ready(), "Own profile viewer not ready");
        const auto before = prompts;
        click();
        const auto target = QDir(destination).filePath("photo.png");
        require(wait([&] { return QFileInfo::exists(target); }) &&
                    QImage::fromData(read(target)).convertToFormat(QImage::Format_ARGB32) == originalImage &&
                    prompts == before,
                "Own profile toolbar failed lossless loaded-image export");
        reveal(target);
        const QPointer<NativeImageSavedToast> closedFeedback(feedback());
        const auto beforeQueued = reveals.size();
        auto* queuedLabel = feedback()->findChild<QLabel*>("imageSavedText");
        QTimer::singleShot(0, queuedLabel, [queuedLabel] {
            QMetaObject::invokeMethod(queuedLabel, "linkActivated", Qt::DirectConnection,
                                      Q_ARG(QString, QString("local:show-saved-image")));
        });
        close();
        require(!closedFeedback && reveals.size() == beforeQueued,
                "Closed profile feedback delivered a queued folder action");
        viewer = a.openProfile(history, originalImage);
        require(ready(), "Profile feedback close/reopen failed");
        chosen = dir.filePath(history ? "profile-history-save.png" : "profile-local-save.png");
        key(viewer, Qt::ControlModifier);
        require(QFileInfo::exists(chosen) &&
                    QImage::fromData(read(chosen)).convertToFormat(QImage::Format_ARGB32) == originalImage &&
                    prompts == before + 1,
                "Own profile explicit shortcut failed");
        require(!feedback(), "Profile explicit SaveAs invented quick-save feedback");
        chosen.clear();
        require(policy::set_ask_path(settings, true), "Own profile Ask failed");
        click();
        require(prompts == before + 2 && !QFileInfo::exists(QDir(destination).filePath("photo (2).png")),
                "Own profile Ask Cancel wrote a file");
        require(policy::set_ask_path(settings, false), "Own profile Ask restore failed");
        const auto stalePath = dir.filePath(history ? "history-stale-image.png" : "local-stale-image.png");
        a.setPicker([&](QString) {
            QImage replacement(20, 20, QImage::Format_RGB32);
            replacement.fill(Qt::green);
            a.replaceImage(viewer, replacement);
            return stalePath;
        });
        key(viewer, Qt::ControlModifier);
        require(!QFileInfo::exists(stalePath), "Own profile picker saved a replaced image");
        a.setPicker([&](QString) {
            ++prompts;
            return chosen;
        });
        const auto profileLateDownload = a.command(viewer, false), profileLateSaveAs = a.command(viewer, true);
        close();
        const auto afterClose = prompts;
        profileLateDownload();
        profileLateSaveAs();
        require(prompts == afterClose && !a.pending(), "Closed profile accepted retained save command");
    }
    a.setLocations(dir.filePath("default"), dir.filePath("owned-temp"));
    viewer = a.openAttachment(QString::fromStdString(photo.message_id));
    require(ready(), "Viewer stale-account fixture not ready");
    const auto stalePath = dir.filePath("viewer-stale-account.png");
    a.setPicker([&](QString) {
        a.invalidate();
        return stalePath;
    });
    key(viewer, Qt::ControlModifier);
    require(!QFileInfo::exists(stalePath), "Stale viewer SaveAs wrote a file");
    a.restoreOwner();
    close();
    require(wait([&] { return !a.pending(); }), "Viewer download request remained pending");
    std::cout << "[ok] actual three-owner image Quick Download committed-only native saved toast/original22x18 "
                 "check/source text16/link actual mouse-keyboard/exact duplicate-custom-temp file/no native "
                 "popup/resize/repeated/expiry/stale-account/failed-write/Ask-SaveAs-video-GIF distinction; folder "
                 "intent intercepted, no physical OS acceptance\n";
    std::cout << "[ok] actual three-owner viewer toolbar Download/menu-and-Save-SaveAs-key "
                 "distinction/Ask-Cancel/default-custom-owned-temp/original PNG-video-GIF bytes/profile lossless "
                 "loaded pixels/replaced-image/account/CSP guards; fixture-only, "
                 "originals-profile-encoding/cache-manager/Stories/physical/service/mobile pending\n";
}
} // namespace telegram_like::client::app_desktop
