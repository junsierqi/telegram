#include "app_desktop/tests/template_voice_smoke.h"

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
    require(result && result->isEnabled() && result->isVisible(), "Actual voice template control missing or disabled");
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

void verify_template_voice(const TemplateVoiceSmokeActions& actions) {
    const QDir directory(actions.evidence);
    QFile input(directory.filePath("template-voice-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned voice parameters missing");
    const auto parameters = QJsonDocument::fromJson(input.readAll()).object();
    const auto scenario = parameters.value("case").toString();
    const auto identifier = parameters.value("id").toString();
    const auto theme = parameters.value("theme").toString();
    const auto scale = parameters.value("scale").toInt();
    require(QStringList{"light", "dark"}.contains(theme) && (scale == 1 || scale == 2),
        "Owned voice theme/scale parameters missing");
    require(design::is_dark_theme() == (theme == "dark"), "Actual voice template theme differs from request");
    require(actions.host && qFuzzyCompare(actions.host->devicePixelRatioF(), qreal(scale)),
        "Actual voice template device scale differs from request");
    std::cout << "[voice-template] theme=" << theme.toStdString() << " scale=" << scale << std::endl;
    require(QStringList{"normal", "retry", "replay", "close", "retired", "nonpremium"}.contains(scenario),
        "Unknown owned voice template scenario");
    const auto capture = [&](const QString& name) {
        require(actions.host && actions.host->grab().save(directory.filePath(name + ".png")),
            "Voice template full-host capture failed");
    };
    QPointer<QDialog> page = actions.open_template(identifier, "voice_native");
    require(page && page->isVisible(), "Actual voice template editor missing");
    const auto editor_for = [](QDialog* owner) {
        return owner ? dynamic_cast<NativeBusinessTemplateEditor*>(owner->findChild<QWidget*>("businessTemplateEditor")) : nullptr;
    };
    QPointer<NativeBusinessTemplateEditor> editor = editor_for(page);
    require(editor && editor->history()->messages().empty(), "Owned native voice draft is not empty");
    button(page, "businessTemplateVoiceRecord")->click();
    QPointer<QWidget> recording = page->findChild<QWidget*>("businessTemplateVoiceRecording");
    if (scenario == "nonpremium") {
        require(recording && !recording->isVisible() && !recording->property("templateVoiceActive").toBool(),
            "NonPremium voice action began capture");
        require(!actions.service->quick_reply(identifier.toStdString()).ok, "NonPremium voice action saved a template");
        capture("voice-premium-required");
        std::cout << "[voice-template] nonpremium capture/write denied\n";
        return;
    }
    require(wait_for([&] { return recording && recording->isVisible() && recording->property("templateVoiceActive").toBool(); }),
        "Native template recording did not start");
    require(recording->property("templateVoiceCaptureFixture").toBool(), "Native fixture unexpectedly accessed microphone hardware");
    capture("voice-recording");
    button(page, "businessTemplateVoiceCancel")->click();
    require(wait_for([&] { return recording && !recording->isVisible(); }), "Native voice cancel did not restore composer");
    require(!actions.service->quick_reply(identifier.toStdString()).ok, "Cancel wrote a voice template");
    capture("voice-cancelled");
    button(page, "businessTemplateVoiceRecord")->click();
    require(wait_for([&] { return recording && recording->property("templateVoiceActive").toBool(); }),
        "Native voice retry recording did not start");
    require(wait_for([&] {
        const auto* time = page ? page->findChild<QLabel*>("businessTemplateVoiceTime") : nullptr;
        return time && time->text() == "0:02";
    }), "Native recording clock did not advance to two seconds");
    require(recording && recording->width() >= editor->width() - 16,
        "Active voice recording did not occupy the actual composer");
    capture("voice-recording-active");
    button(page, "businessTemplateVoiceSave")->click();
    if (scenario == "close" || scenario == "retired") {
        require(wait_for([&] { return QFile::exists(directory.filePath("voice-committed")); }),
            "Held voice operation did not reach durable commit");
        page->reject();
        if (scenario == "retired") {
            actions.retire_context();
        }
        QFile release(directory.filePath("voice-release"));
        require(release.open(QIODevice::WriteOnly) && release.write("release") == 7, "Voice release signal failed");
        release.close();
        const auto saved = actions.service->quick_reply(identifier.toStdString());
        require(saved.ok && saved.messages.size() == 1 && saved.messages.front().voice,
            "Committed voice result was lost when its initiating view closed");
        qApp->processEvents(QEventLoop::AllEvents, 20);
        require(!page || !page->isVisible(), "Late voice response reopened a retired template");
        require(!editor || editor->history()->messages().empty(), "Late voice response changed closed template history");
        capture("voice-retired-result");
        std::cout << "[voice-template] committed result retained; closed/retired UI rejected\n";
        return;
    }
    if (scenario == "retry" || scenario == "replay") {
        require(wait_for([&] {
            auto* retry = page ? page->findChild<QPushButton*>("businessTemplateVoiceSave") : nullptr;
            return retry && retry->isEnabled() && retry->text() == "Retry";
        }, 25000), "Actual voice failure did not retain immutable retry");
        require(editor->history()->messages().empty(), "Failed or unknown voice ACK changed native history");
        require(wait_for([&] {
            const auto* label = page ? page->findChild<QLabel*>("businessTemplateVoiceTime") : nullptr;
            return label && label->contentsRect().width() >= label->fontMetrics().horizontalAdvance(label->text());
        }), "Actual voice failure text did not complete its layout");
        capture("voice-save-error");
        button(page, "businessTemplateVoiceSave")->click();
    }
    require(wait_for([&] { return editor && editor->history()->messages().size() == 1
        && editor->history()->messages().front().voice; }), "Native voice save/retry did not show authoritative voice");
    const auto native = editor->history()->messages().front();
    require(native.voice->duration_ms >= 1000 && native.voice->duration_ms <= 300000,
        "Native voice lost byte-derived duration");
    require(wait_for([&] {
        for (auto* candidate : editor->history()->findChildren<QWidget*>("templateMessageBubble")) {
            if (candidate->property("templateMessageId").toString() == native.id) {
                return candidate->width() == 306 && candidate->height() == 75;
            }
        }
        return false;
    }), "Saved native voice bubble did not complete its actual layout");
    capture("voice-saved");
    std::cerr << "[voice-template] closing saved editor" << std::endl;
    page->reject();
    std::cerr << "[voice-template] reopening saved editor" << std::endl;
    page = actions.open_template(identifier, "voice_native");
    std::cerr << "[voice-template] reopened saved editor" << std::endl;
    editor = editor_for(page);
    require(editor && editor->history()->messages().size() == 1
        && editor->history()->messages().front().voice == native.voice, "Native voice reopen changed identity");
    QPointer<QWidget> bubble;
    for (auto* candidate : editor->history()->findChildren<QWidget*>("templateMessageBubble")) {
        if (candidate->property("templateMessageId").toString() == native.id) {
            bubble = candidate;
        }
    }
    require(bubble && bubble->isVisible(), "Actual voice bubble missing");
    require(wait_for([&] { return bubble && bubble->width() == 306 && bubble->height() == 75; }),
        "Reopened native voice bubble did not complete its actual layout");
    std::cerr << "[voice-template] requesting decoded playback" << std::endl;
    click(bubble, QPoint(33, 30));
    std::cerr << "[voice-template] awaiting decoded playback" << std::endl;
    require(wait_for([&] { return bubble && bubble->property("templateVoicePlaying").toBool(); }),
        "Actual decoded voice playback did not start");
    capture("voice-playing");
    click(bubble, QPoint(33, 30));
    require(wait_for([&] { return bubble && !bubble->property("templateVoicePlaying").toBool(); }),
        "Actual voice pause did not settle");
    require(bubble->property("templateVoicePosition").toLongLong() < native.voice->duration_ms,
        "Voice reached end instead of pausing");
    capture("voice-paused");
    click(bubble, QPoint(190, 20));
    require(wait_for([&] { return bubble && bubble->property("templateVoicePosition").toLongLong() > 100; }),
        "Native waveform seek did not change actual paused playback");
    capture("voice-seeked");
    for (const bool confirmed : {false, true}) {
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(bubble && page, "Voice template disappeared before deletion");
        QContextMenuEvent context(QContextMenuEvent::Mouse, QPoint(33, 30), bubble->mapToGlobal(QPoint(33, 30)));
        QApplication::sendEvent(bubble, &context);
        QPointer<QMenu> menu;
        for (auto* widget : QApplication::allWidgets()) {
            if (widget->objectName() == "businessTemplateMessageMenu" && widget->isVisible()) {
                menu = qobject_cast<QMenu*>(widget);
            }
        }
        require(menu, "Actual voice context menu missing");
        QAction* remove = nullptr;
        for (auto* action : menu->actions()) {
            if (action->text() == nativeBusinessLabel("lng_context_delete_msg")) {
                remove = action;
            }
        }
        require(remove, "Actual voice delete action missing");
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
        }), "Voice deletion confirmation missing");
        capture(confirmed ? "voice-delete-confirm" : "voice-delete-cancel-confirm");
        QPushButton* answer = nullptr;
        for (auto* candidate : confirmation->findChildren<QPushButton*>()) {
            if (candidate->text() == nativeBusinessLabel(confirmed ? "lng_box_delete" : "lng_cancel")) {
                answer = candidate;
            }
        }
        require(answer, "Voice deletion confirmation control missing");
        answer->click();
        require(wait_for([&] { return !confirmation || !confirmation->isVisible(); }), "Voice deletion did not settle");
        const auto state = actions.service->quick_reply(identifier.toStdString());
        require(confirmed ? !state.ok : state.ok && state.messages.size() == 1 && state.messages.front().voice == native.voice,
            "Voice deletion or cancellation changed the wrong durable state");
        capture(confirmed ? "voice-deleted" : "voice-delete-cancelled");
    }
    if (page) {
        page->reject();
    }
    require(wait_for([&] { return !bubble || !bubble->property("templateVoicePlaying").toBool(); }),
        "Closed voice template retained active playback");
    std::cout << "[voice-template] fixture capture/cancel/real save/reopen/decoded play/pause/seek/closed passed\n";
}

} // namespace telegram_like::client::app_desktop
