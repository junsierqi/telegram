#include "app_desktop/tests/real_media_workflow.h"

#include "app_desktop/bubble_list_view.h"
#include "app_desktop/desktop_assets.h"
#include "app_desktop/desktop_chat_export.h"
#include "backend/chat_backend.h"
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QTabWidget>
#include <QThread>
#include <algorithm>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <vector>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& ready) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 8000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return ready();
}

std::vector<backend::SyncedMessage> history(const RealMediaWorkflow& actions) {
    const auto page = actions.service->conversation_history_page(actions.peer, {}, 50);
    require(page.ok, "the normalized media history is unavailable");
    for (const auto& conversation : page.conversations) {
        if (conversation.conversation_id == actions.peer) {
            return conversation.messages;
        }
    }
    throw std::runtime_error("the normalized media conversation is missing");
}

QModelIndex visible_message(const std::string& id, QPointer<BubbleListView>& timeline) {
    for (auto* widget : QApplication::allWidgets()) {
        auto* view = qobject_cast<BubbleListView*>(widget);
        if (!view || !view->isVisible()) {
            continue;
        }
        for (int row = 0; row < view->model()->rowCount(); ++row) {
            const auto index = view->model()->index(row, 0);
            if (index.data(BubbleMessageModel::MessageIdRole).toString().toStdString() == id) {
                timeline = view;
                view->scrollTo(index);
                return index;
            }
        }
    }
    return {};
}
}

void run_real_media_workflow(const RealMediaWorkflow& actions) {
    const auto initial = history(actions);
    const char* names[] = {"fixture-recording.wav", "voice-message.music.wav", "round-recording.mp4"};
    std::vector<backend::SyncedMessage> fixtures;
    QPointer<BubbleListView> timeline;
    for (int type = 0; type < 3; ++type) {
        const auto found = std::find_if(initial.begin(), initial.end(), [&](const auto& message) {
            return message.filename == names[type] && message.sender_user_id != actions.actor;
        });
        require(found != initial.end() && found->document_media, "a normalized real media fixture is absent");
        fixtures.push_back(*found);
        require(wait_for([&] {
            const auto index = visible_message(found->message_id, timeline);
            return index.isValid()
                && index.data(BubbleMessageModel::VoiceDocumentRole).toBool() == (type == 0)
                && index.data(BubbleMessageModel::MusicDocumentRole).toBool() == (type == 1)
                && index.data(BubbleMessageModel::VideoNoteDocumentRole).toBool() == (type == 2)
                && (type == 2 || index.data(BubbleMessageModel::VoiceDurationRole).toLongLong() == 1000);
        }), "the actual chat timeline guessed a normalized media type from its filename");
    }
    require(timeline && timeline->grab().save(QDir(actions.output_directory).filePath("real-normalized-media.png")),
        "the normalized media chat screenshot failed");

    const auto before_capture = history(actions);
    require(actions.send_voice_capture(true), "the stale voice capture fixture could not start");
    qApp->processEvents();
    require(history(actions).size() == before_capture.size(), "a stale voice capture created a service message");
    require(actions.send_voice_capture(false), "the real voice capture fixture could not start");
    std::optional<backend::SyncedMessage> captured_voice;
    require(wait_for([&] {
        const auto messages = history(actions);
        for (const auto& message : messages) {
            if (message.sender_user_id == actions.actor && message.document_media
                && message.document_media->kind == media::DocumentMediaKind::Voice) {
                captured_voice = message;
                return true;
            }
        }
        return false;
    }), "the desktop voice recorder did not send normalized voice attributes");
    const auto recording = actions.service->fetch_attachment(captured_voice->attachment_id);
    require(recording.ok && recording.content.size() >= 44 && recording.content.substr(0, 4) == "RIFF"
        && recording.content.substr(36, 4) == "data", "the real recorder did not retain its WAV data");
    const auto little32 = [&](std::size_t offset) {
        unsigned long long value = 0;
        for (unsigned int byte = 0; byte < 4; ++byte) {
            value |= static_cast<unsigned long long>(static_cast<unsigned char>(recording.content[offset + byte]))
                << (8 * byte);
        }
        return value;
    };
    const auto byte_rate = little32(28);
    require(byte_rate > 0 && captured_voice->document_media->duration_ms > 0
        && static_cast<unsigned long long>(captured_voice->document_media->duration_ms)
            == little32(40) * 1000 / byte_rate,
        "the recorded voice duration does not describe its actual WAV samples");
    std::cout << "[ok ] desktop rendered normalized voice music and round video and guarded stale voice capture\n";

    for (const int selected : {0, 1, 2}) {
        ChatExportOptions options;
        options.destination = actions.output_directory;
        options.title = "Normalized media export";
        options.html = false;
        options.json = true;
        options.media_mask = selected == 0 ? exports::media::voice
            : selected == 1 ? exports::media::file : exports::media::video_message;
        options.max_attachment_size = 8 * exports::mebibyte;
        const auto exported = export_chat_history(*actions.service, actions.peer, options, std::atomic_bool(false));
        require(exported.error.isEmpty() && !exported.directory.isEmpty(), "normalized media export failed");
        QFile manifest(QDir(exported.directory).filePath("result.json"));
        require(manifest.open(QIODevice::ReadOnly), "the normalized export manifest is missing");
        const auto messages = QJsonDocument::fromJson(manifest.readAll()).object()["messages"].toArray();
        for (int type = 0; type < 3; ++type) {
            bool found = false;
            for (const auto& value : messages) {
                const auto row = value.toObject();
                if (row["id"].toString().toStdString() != fixtures[type].message_id) {
                    continue;
                }
                found = true;
                const auto attachment = row["attachment"].toObject();
                const auto attributes = attachment["document_media"].toObject();
                require(attributes["kind"].toString().toStdString()
                    == media::document_media_kind_name(fixtures[type].document_media->kind),
                    "the archive omitted or changed normalized media attributes");
                require(type == selected ? attachment["file"].isString() : attachment["file"].isNull(),
                    "the export media selection followed a filename instead of normalized attributes");
                if (type == selected) {
                    QFile file(QDir(exported.directory).filePath(attachment["file"].toString()));
                    const auto original = actions.service->fetch_attachment(fixtures[type].attachment_id);
                    require(original.ok && file.open(QIODevice::ReadOnly)
                        && file.readAll().toStdString() == original.content,
                        "the exported normalized media differs from its original service bytes");
                }
            }
            require(found, "a normalized media fixture is absent from the archive");
        }
    }
    std::cout << "[ok ] desktop exported normalized voice music and round video with matching filters and attributes\n";

    QPointer<QDialog> sender = actions.open_music_sender(QDir(actions.output_directory).filePath("workflow-song.wav"));
    require(sender, "the audio attachment did not open the real send dialog");
    auto* send = sender->findChild<QPushButton*>("sendFilesSend");
    require(send && wait_for([&] { return send->isEnabled(); }), "the audio attachment send control is unavailable");
    send->click();
    require(wait_for([&] {
        if (!actions.uploads_idle()) {
            return false;
        }
        const auto messages = history(actions);
        return std::any_of(messages.begin(), messages.end(), [&](const auto& message) {
            return message.sender_user_id == actions.actor && message.filename == "workflow-song.wav"
                && message.document_media && message.document_media->kind == media::DocumentMediaKind::Music;
        });
    }), "the real desktop audio attachment was not uploaded as normalized music");
    std::cout << "[ok ] desktop uploaded an audio file as normalized music through the real send dialog\n";

    require(!desktop_assets::native_icon("music", 32, Qt::black).isNull()
        && !desktop_assets::native_icon("gifs", 32, Qt::black).isNull(), "native music/GIF masks were not packaged");
    const char* categories[] = {"music", "voice", "gifs"};
    const char* labels[] = {"music file", "voice message", "GIF"};
    const char* list_names[] = {"detailMusicRows", "detailVoiceRows", "detailGifRows"};
    for (int category = 0; category < 3; ++category) {
        QPointer<QWidget> profile(actions.open_profile());
        require(profile && profile->isVisible(), "the real media profile did not open");
        auto* tabs = profile->findChild<QTabWidget*>("detailMediaTabs");
        auto* summary = profile->findChild<QListWidget*>("detailMediaRows");
        require(tabs && summary, "the real profile media summary is missing");
        QListWidgetItem* entry = nullptr;
        for (int row = 0; row < summary->count(); ++row) {
            if (summary->item(row)->text().contains(labels[category], Qt::CaseInsensitive)) {
                entry = summary->item(row);
                break;
            }
        }
        require(entry, "the profile omitted a populated music/voice/GIF entry");
        summary->itemClicked(entry);
        auto* list = profile->findChild<QListWidget*>(list_names[category]);
        require(list && wait_for([&] {
            return tabs->currentWidget() == list && list->isVisible()
                && list->property("mediaKind").toString() == categories[category]
                && list->property("mediaConversation").toString().toStdString() == actions.peer;
        }), "the profile media entry opened the wrong list or omitted its real service request");
        if (category == 0) {
            bool found_music = false;
            for (int row = 0; row < list->count(); ++row) {
                found_music = found_music || list->item(row)->text().contains(names[1]);
            }
            require(found_music, "normalized music was absent from the Music surface");
        }
        if (category == 1) {
            for (int row = 0; row < list->count(); ++row) {
                require(!list->item(row)->text().contains(names[1]), "normalized music leaked into Voice Messages");
            }
        }
        require(profile->grab().save(QDir(actions.output_directory).filePath(
            QString("real-profile-%1.png").arg(categories[category]))), "a real profile media screenshot failed");
        actions.close_profile();
    }
    std::cout << "[ok ] desktop profile routed Music Voice and GIF entries to real service categories\n";
}
}
