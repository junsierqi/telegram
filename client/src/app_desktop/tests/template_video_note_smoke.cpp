#include "app_desktop/tests/template_video_note_smoke.h"

#include "app_desktop/desktop_business.h"
#include "app_desktop/desktop_template_history.h"
#include "app_desktop/design_tokens.h"
#include "backend/chat_backend.h"

#include <QApplication>
#include <QAction>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMouseEvent>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QStringList>
#include <QThread>

#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& ready, int limit = 8000) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < limit) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return ready();
}

QPushButton* button(QWidget* parent, const char* name) {
    auto* result = parent ? parent->findChild<QPushButton*>(name) : nullptr;
    require(result && result->isEnabled() && result->isVisible(), "Actual round video template control missing or disabled");
    if (!result->text().isEmpty()) {
        require(result->height() >= result->fontMetrics().height() + 7
            && result->visibleRegion().boundingRect().contains(result->rect()),
            "Actual recorder control clips its native glyphs or bounds");
    }
    return result;
}

void click(QWidget* widget, QPoint point) {
    const auto global = widget->mapToGlobal(point);
    QMouseEvent down(QEvent::MouseButtonPress, point, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(widget, &down);
    QMouseEvent up(QEvent::MouseButtonRelease, point, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(widget, &up);
}

} // namespace

void verify_template_video_note(const TemplateVideoNoteSmokeActions& actions) {
    const QDir directory(actions.evidence);
    QFile input(directory.filePath("template-video-note-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned round video parameters missing");
    const auto parameters = QJsonDocument::fromJson(input.readAll()).object();
    const auto scenario = parameters.value("case").toString();
    const auto identifier = parameters.value("id").toString();
    const auto theme = parameters.value("theme").toString();
    const auto scale = parameters.value("scale").toInt();
    require(QStringList{"light", "dark"}.contains(theme) && (scale == 1 || scale == 2),
        "Owned round video theme/scale parameters missing");
    require(design::is_dark_theme() == (theme == "dark"), "Actual round video template theme differs from request");
    require(actions.host && qFuzzyCompare(actions.host->devicePixelRatioF(), qreal(scale)),
        "Actual round video template device scale differs from request");
    std::cout << "[video-note-template] theme=" << theme.toStdString() << " scale=" << scale << std::endl;
    require(QStringList{"normal", "retry", "replay", "close", "retired", "nonpremium"}.contains(scenario),
        "Unknown owned round video template scenario");
    const auto capture = [&](const QString& name) {
        require(actions.host && actions.host->grab().save(directory.filePath(name + ".png")),
            "Round video template full-host capture failed");
    };
    QPointer<QDialog> page = actions.open_template(identifier, "video_note_native");
    require(page && page->isVisible(), "Actual round video template editor missing");
    const auto editor_for = [](QDialog* owner) {
        return owner ? dynamic_cast<NativeBusinessTemplateEditor*>(owner->findChild<QWidget*>("businessTemplateEditor")) : nullptr;
    };
    QPointer<NativeBusinessTemplateEditor> editor = editor_for(page);
    require(editor && editor->history()->messages().empty(), "Owned native round video draft is not empty");
    const auto open_recorder = [&]() -> QDialog* {
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        auto* record = button(page, "businessTemplateVoiceRecord");
        require(QMetaObject::invokeMethod(record, "customContextMenuRequested", Qt::DirectConnection,
            Q_ARG(QPoint, record->rect().center())), "Recording menu signal failed");
        auto* menu = page->findChild<QMenu*>("businessTemplateRecordingMenu");
        require(menu && menu->isVisible(), "Actual template recording menu missing");
        auto* action = menu->findChild<QAction*>("businessTemplateVideoNoteRecord");
        require(action, "Actual video recording action missing");
        action->trigger();
        menu->close();
        for (auto* widget : QApplication::allWidgets()) {
            if (widget->objectName() == "videoNoteRecorderModal" && widget->isVisible()) {
                return qobject_cast<QDialog*>(widget);
            }
        }
        return nullptr;
    };
    QPointer<QDialog> recording = open_recorder();
    if (scenario == "nonpremium") {
        require(!recording, "NonPremium video action began capture");
        require(!actions.service->quick_reply(identifier.toStdString()).ok, "NonPremium video action saved a template");
        capture("video-note-premium-required");
        std::cout << "[video-note-template] nonpremium capture/write denied\n";
        return;
    }
    require(recording && recording->property("videoNoteCaptureFixture").toBool(),
        "Round template fixture unexpectedly accessed camera/microphone hardware");
    const auto recorder_ready_result = wait_for([&] {
        auto* send = recording ? recording->findChild<QPushButton*>("videoNoteSend") : nullptr;
        return send && send->isEnabled();
    });
    if (!recorder_ready_result) {
        const auto* status = recording ? recording->findChild<QLabel*>("videoNoteRecorderStatus") : nullptr;
        const auto* send = recording ? recording->findChild<QPushButton*>("videoNoteSend") : nullptr;
        const auto* preview = recording ? recording->findChild<QLabel*>("videoNotePreview") : nullptr;
        const auto image_name = QString("video-note-recording-not-ready.png");
        const auto image_saved = recording && recording->grab().save(directory.filePath(image_name));
        const QJsonObject diagnostic{
            {"diagnostic_only", true}, {"ready", recorder_ready_result},
            {"recorder_present", bool(recording)}, {"recorder_visible", recording && recording->isVisible()},
            {"fixture", recording && recording->property("videoNoteCaptureFixture").toBool()},
            {"send_present", send != nullptr}, {"send_enabled", send && send->isEnabled()},
            {"preview_present", preview != nullptr}, {"preview_has_image", preview && !preview->pixmap().isNull()},
            {"status", status ? status->text() : QString()},
            {"image", image_name}, {"image_saved", image_saved}, {"pixel_parity_accepted", false}};
        const auto diagnostic_bytes = QJsonDocument(diagnostic).toJson(QJsonDocument::Compact);
        std::cerr << "[video-note-readiness] " << diagnostic_bytes.constData() << std::endl;
        QFile output(directory.filePath(image_name + ".json"));
        if (output.open(QIODevice::WriteOnly)) {
            output.write(diagnostic_bytes);
        }
    }
    require(recorder_ready_result, "Native camera fixture did not produce sendable frames");
    capture("video-note-recording");
    button(recording, "videoNoteCancel")->click();
    require(wait_for([&] { return !recording || !recording->isVisible(); }), "Native video cancel did not close recorder");
    require(!actions.service->quick_reply(identifier.toStdString()).ok, "Cancel wrote a video template");
    capture("video-note-cancelled");
    recording = open_recorder();
    require(recording, "Second actual video recorder missing");
    require(wait_for([&] {
        const auto* time = recording ? recording->findChild<QLabel*>("videoNoteRecorderStatus") : nullptr;
        return time && time->text() == "0:02";
    }), "Native recording clock did not advance to two seconds");
    capture("video-note-recording-active");
    button(recording, "videoNoteSend")->click();
    if (scenario == "close" || scenario == "retired") {
        require(wait_for([&] { return QFile::exists(directory.filePath("video-note-committed")); }),
            "Held round video operation did not reach durable commit");
        recording->reject();
        page->reject();
        if (scenario == "retired") {
            actions.retire_context();
        }
        QFile release(directory.filePath("video-note-release"));
        require(release.open(QIODevice::WriteOnly) && release.write("release") == 7, "Voice release signal failed");
        release.close();
        const auto saved = actions.service->quick_reply(identifier.toStdString());
        require(saved.ok && saved.messages.size() == 1 && saved.messages.front().video_note,
            "Committed round video result was lost when its initiating view closed");
        qApp->processEvents(QEventLoop::AllEvents, 20);
        require(!page || !page->isVisible(), "Late round video response reopened a retired template");
        require(!editor || editor->history()->messages().empty(), "Late round video response changed closed template history");
        capture("video-note-retired-result");
        std::cout << "[video-note-template] committed result retained; closed/retired UI rejected\n";
        return;
    }
    if (scenario == "retry" || scenario == "replay") {
        require(wait_for([&] {
            auto* retry = recording ? recording->findChild<QPushButton*>("videoNoteSend") : nullptr;
            return retry && retry->isEnabled() && retry->text() == "Retry";
        }, 25000), "Actual round video failure did not retain immutable retry");
        require(editor->history()->messages().empty(), "Failed or unknown round video ACK changed native history");
        require(wait_for([&] {
            const auto* label = recording ? recording->findChild<QLabel*>("videoNoteRecorderStatus") : nullptr;
            return label && label->contentsRect().width() >= label->fontMetrics().horizontalAdvance(label->text());
        }), "Actual round video failure text did not complete its layout");
        capture("video-note-save-error");
        button(recording, "videoNoteSend")->click();
    }
    require(wait_for([&] { return editor && editor->history()->messages().size() == 1
        && editor->history()->messages().front().video_note; }), "Native round video save/retry did not show authoritative round video");
    const auto native = editor->history()->messages().front();
    require(native.video_note->duration_ms >= 1000 && native.video_note->duration_ms <= 60000,
        "Native round video lost byte-derived duration");
    require(wait_for([&] {
        for (auto* candidate : editor->history()->findChildren<QWidget*>("templateMessageBubble")) {
            if (candidate->property("templateMessageId").toString() == native.id) {
                return candidate->width() == 242 && candidate->height() == 247;
            }
        }
        return false;
    }), "Saved native round video bubble did not complete its actual layout");
    require(wait_for([&] { return !editor->history()->media_frame(native.id).isNull(); }),
        "Saved round video did not decode its poster");
    require(editor->history()->media_frame(native.id).size() == QSize(native.video_note->width, native.video_note->height),
        "Actual decoded frame differs from canonical byte dimensions");
    capture("video-note-saved");
    std::cerr << "[video-note-template] closing saved editor" << std::endl;
    page->reject();
    std::cerr << "[video-note-template] reopening saved editor" << std::endl;
    page = actions.open_template(identifier, "video_note_native");
    std::cerr << "[video-note-template] reopened saved editor" << std::endl;
    editor = editor_for(page);
    require(editor && editor->history()->messages().size() == 1
        && editor->history()->messages().front().video_note == native.video_note, "Native round video reopen changed identity");
    QPointer<QWidget> bubble;
    for (auto* candidate : editor->history()->findChildren<QWidget*>("templateMessageBubble")) {
        if (candidate->property("templateMessageId").toString() == native.id) {
            bubble = candidate;
        }
    }
    require(editor->history()->video_note_playback_requested && actions.media_command,
        "Actual round playback/shortcut handlers missing");
    editor->history()->video_note_playback_requested(native.id, 0.5);
    if (parameters.value("fail_media_fetch").toBool()) {
        require(wait_for([&] { return bubble
            && bubble->property("templateVideoNoteState").toString() == "failed"; }),
            "Owned private-video fetch did not show its actual error");
        capture("video-note-playback-error");
        click(bubble, QPoint(112, 112));
        require(wait_for([&] { return bubble && bubble->property("templateVideoNotePlaying").toBool()
            && bubble->property("templateVideoNoteFrames").toInt() > 0; }),
            "One click did not retry failed private-video playback");
        click(bubble, QPoint(112, 214));
    }
    require(wait_for([&] { return bubble && bubble->property("templateVideoNotePosition").toLongLong()
        >= native.video_note->duration_ms / 3 && bubble->property("templateVideoNoteFrames").toInt() > 0; }),
        "Seeking before the initial private fetch lost the requested position");
    capture("video-note-loading-seeked");
    require(actions.media_command("MediaStop"), "Pending-seek playback stop was not handled");
    require(wait_for([&] { return bubble && !bubble->property("templateVideoNotePlaying").toBool()
        && bubble->property("templateVideoNotePosition").toLongLong() == 0; }),
        "Pending-seek stop did not return actual playback to zero");
    require(bubble && bubble->isVisible(), "Actual round video bubble missing");
    require(wait_for([&] { return bubble && bubble->width() == 242 && bubble->height() == 247; }),
        "Reopened native round video bubble did not complete its actual layout");
    const auto settle_playback = [] {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 250) {
            qApp->processEvents(QEventLoop::AllEvents, 20);
            QThread::msleep(5);
        }
    };
    click(bubble, QPoint(112, 112));
    click(bubble, QPoint(112, 112));
    settle_playback();
    require(bubble && !bubble->property("templateVideoNotePlaying").toBool()
        && bubble->property("templateVideoNotePosition").toLongLong() < native.video_note->duration_ms / 3,
        "Immediate second click did not cancel pending playback");
    std::cerr << "[video-note-template] requesting decoded playback" << std::endl;
    click(bubble, QPoint(112, 112));
    std::cerr << "[video-note-template] awaiting decoded playback" << std::endl;
    require(wait_for([&] { return bubble && bubble->property("templateVideoNotePlaying").toBool(); }),
        "Actual decoded round video playback did not start");
    require(wait_for([&] { return bubble && bubble->property("templateVideoNoteFrames").toInt() >= 3
        && bubble->property("templateVideoNotePosition").toLongLong() > 0; }),
        "Actual decoded moving video frames or position missing");
    capture("video-note-playing");
    click(bubble, QPoint(112, 112));
    require(wait_for([&] { return bubble && !bubble->property("templateVideoNotePlaying").toBool(); }),
        "Actual round video pause did not settle");
    require(bubble->property("templateVideoNotePosition").toLongLong() < native.video_note->duration_ms,
        "Video reached end instead of pausing");
    capture("video-note-paused");
    require(actions.media_command && actions.media_command("MediaPlay") && actions.media_command("MediaPause"),
        "Actual media shortcuts did not accept pending round playback/pause");
    settle_playback();
    require(bubble && !bubble->property("templateVideoNotePlaying").toBool(),
        "MediaPause did not cancel pending round playback");
    const auto before_seek = bubble->property("templateVideoNoteFrames").toInt();
    click(bubble, QPoint(112, 214));
    require(wait_for([&] { return bubble && bubble->property("templateVideoNotePosition").toLongLong() >= native.video_note->duration_ms / 3
        && bubble->property("templateVideoNoteFrames").toInt() > before_seek; }),
        "Native circle seek did not change actual paused playback");
    capture("video-note-seeked");
    require(actions.media_command("MediaStop"), "Actual round media stop was not handled");
    require(wait_for([&] { return bubble && !bubble->property("templateVideoNotePlaying").toBool()
        && bubble->property("templateVideoNotePosition").toLongLong() == 0; }),
        "Actual account playback stop did not pause and rewind the round video");
    capture("video-note-stopped");
    for (const bool confirmed : {false, true}) {
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(bubble && page, "Round video template disappeared before deletion");
        QContextMenuEvent context(QContextMenuEvent::Mouse, QPoint(33, 30), bubble->mapToGlobal(QPoint(33, 30)));
        QApplication::sendEvent(bubble, &context);
        QPointer<QMenu> menu;
        for (auto* widget : QApplication::allWidgets()) {
            if (widget->objectName() == "businessTemplateMessageMenu" && widget->isVisible()) {
                menu = qobject_cast<QMenu*>(widget);
            }
        }
        require(menu, "Actual round video context menu missing");
        QAction* remove = nullptr;
        for (auto* action : menu->actions()) {
            if (action->text() == nativeBusinessLabel("lng_context_delete_msg")) {
                remove = action;
            }
        }
        require(remove, "Actual round video delete action missing");
        remove->trigger();
        if (menu) {
            menu->close();
        }
        QPointer<QDialog> confirmation;
        require(wait_for([&] {
            for (auto* widget : QApplication::allWidgets()) {
                if (widget->objectName() == "businessTemplateDeleteMessage" && widget->isVisible()) {
                    confirmation = qobject_cast<QDialog*>(widget);
                }
            }
            return bool(confirmation);
        }), "Round video deletion confirmation missing");
        capture(confirmed ? "video-note-delete-confirm" : "video-note-delete-cancel-confirm");
        QPushButton* answer = nullptr;
        for (auto* candidate : confirmation->findChildren<QPushButton*>()) {
            if (candidate->text() == nativeBusinessLabel(confirmed ? "lng_box_delete" : "lng_cancel")) {
                answer = candidate;
            }
        }
        require(answer, "Round video deletion confirmation control missing");
        answer->click();
        require(wait_for([&] { return !confirmation || !confirmation->isVisible(); }), "Round video deletion did not settle");
        const auto state = actions.service->quick_reply(identifier.toStdString());
        require(confirmed ? !state.ok : state.ok && state.messages.size() == 1 && state.messages.front().video_note == native.video_note,
            "Round video deletion or cancellation changed the wrong durable state");
        capture(confirmed ? "video-note-deleted" : "video-note-delete-cancelled");
    }
    if (page) {
        page->reject();
    }
    require(wait_for([&] { return !bubble || !bubble->property("templateVideoNotePlaying").toBool(); }),
        "Closed round video template retained active playback");
    std::cout << "[video-note-template] fixture capture/cancel/real save/reopen/decoded play/pause/seek/closed passed\n";
}

} // namespace telegram_like::client::app_desktop
