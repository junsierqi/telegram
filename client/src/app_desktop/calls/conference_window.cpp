#include "app_desktop/calls/conference_window.h"
#include "app_desktop/platform/global_shortcut.h"
#include "calls/push_to_talk.h"

#include "app_desktop/native_conference_media.h"
#include "app_desktop/desktop_icon_mask.h"
#include "app_desktop/calls/conference_settings_box.h"
#include "calls/call_transition.h"

#include <QCloseEvent>
#include <QCoreApplication>
#include <QDateTime>
#include <QDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace telegram_like::client::app_desktop {
namespace {

QString text(const std::string& value) {
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

QByteArray preferred_device(const QString& key, const QString& inherited = {}) {
    const QSettings settings;
    const auto id = settings.value(key).toByteArray();
    return id.isEmpty() && !inherited.isEmpty() ? settings.value(inherited).toByteArray() : id;
}

QIcon settings_icon(const QColor& color) {
    QIcon result;
    for (int scale = 1; scale <= 3; ++scale) {
        const auto suffix = scale == 1 ? QString() : QStringLiteral("@%1x").arg(scale);
        auto mask = desktop_assets::grayscale_icon_coverage(
            QImage(QStringLiteral(":/conference/calls_settings%1.png").arg(suffix)));
        if (mask.isNull()) {
            continue;
        }
        QPainter painter(&mask);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(mask.rect(), color);
        painter.end();
        mask.setDevicePixelRatio(scale);
        result.addPixmap(QPixmap::fromImage(mask));
    }
    return result;
}

QLabel* plain_label(const QString& value, QWidget* parent = nullptr) {
    auto* label = new QLabel(value, parent);
    label->setTextFormat(Qt::PlainText);
    return label;
}

} // namespace

struct ConferenceWindow::State {
    State(ConferenceWindow* owner, ConferenceWindowOptions options)
        : owner(owner), options(std::move(options)) {
        session_id = this->options.provider ? this->options.provider->session_id() : std::string();
    }

    bool valid() const {
        return !closing && options.provider && options.provider->user_id() == options.actor_user_id
            && options.provider->session_id() == session_id
            && (!options.account_valid || options.account_valid());
    }

    QString name(const std::string& user_id) const {
        if (user_id == options.actor_user_id) {
            return QStringLiteral("You");
        }
        const auto value = options.display_name ? options.display_name(user_id) : QString();
        return value.isEmpty() ? text(user_id) : value;
    }

    void show_error(const QString& error) {
        error_label->setText(error);
        error_label->setVisible(!error.isEmpty());
    }

    void render_roster() {
        title->setText(snapshot.title.empty() ? QStringLiteral("Group Call") : text(snapshot.title));
        owner->setWindowTitle(title->text());
        subtitle->setText(QStringLiteral("%1 participants").arg(snapshot.participants.size()));
        end->setVisible(snapshot.conversation_id.empty()
            ? snapshot.owner_user_id == options.actor_user_id : options.conversation_can_manage);
        rows->clear();
        row_status.clear();
        std::set<std::string> joined;
        for (const auto& member : snapshot.participants) {
            joined.insert(member.user_id);
        }
        auto participants = joined;
        participants.insert(snapshot.pending_invited_user_ids.begin(), snapshot.pending_invited_user_ids.end());
        for (const auto& user_id : participants) {
            auto* item = new QListWidgetItem(rows);
            item->setData(Qt::UserRole, text(user_id));
            item->setSizeHint(QSize(0, 56));
            auto* row = new QWidget(rows);
            row->setStyleSheet("background:transparent;");
            auto* layout = new QHBoxLayout(row);
            layout->setContentsMargins(16, 6, 20, 6);
            layout->setSpacing(12);
            auto* avatar = new QLabel(row);
            avatar->setFixedSize(40, 40);
            const auto display = name(user_id);
            auto pixmap = options.avatar ? options.avatar(user_id, display, 40) : QPixmap();
            if (pixmap.isNull()) {
                pixmap = QPixmap(40, 40);
                pixmap.fill(Qt::transparent);
                QPainter painter(&pixmap);
                painter.setRenderHint(QPainter::Antialiasing);
                painter.setPen(Qt::NoPen);
                painter.setBrush(options.button_background);
                painter.drawEllipse(pixmap.rect());
                painter.setPen(options.text);
                painter.drawText(pixmap.rect(), Qt::AlignCenter, display.left(2).toUpper());
            }
            avatar->setPixmap(pixmap);
            layout->addWidget(avatar);
            auto* labels = new QVBoxLayout();
            labels->setContentsMargins(0, 0, 0, 0);
            labels->setSpacing(2);
            auto* label = plain_label(display, row);
            label->setStyleSheet("font-size:14px;font-weight:600;");
            labels->addWidget(label);
            const auto member =
                std::find_if(snapshot.participants.begin(), snapshot.participants.end(), [&](const auto& participant) {
                    return participant.user_id == user_id;
                });
            const bool remote_muted =
                member != snapshot.participants.end() && member->media_state_known && member->muted;
            row->setObjectName("conferenceParticipant");
            row->setProperty("conferenceParticipantId", text(user_id));
            row->setProperty("conferenceMediaStateKnown",
                             member != snapshot.participants.end() && member->media_state_known);
            row->setProperty("conferenceParticipantMuted", remote_muted);
            row->setProperty("conferenceParticipantCamera", member != snapshot.participants.end() &&
                                                                member->media_state_known && member->camera_enabled);
            const auto status = !joined.contains(user_id) ? QStringLiteral("Invited")
                                : user_id == options.actor_user_id
                                    ? (muted ? QStringLiteral("Muted") : QStringLiteral("Listening"))
                                : remote_muted                ? QStringLiteral("Muted")
                                : connected.contains(user_id) ? QStringLiteral("Listening")
                                                              : QStringLiteral("Connecting...");
            auto* state = plain_label(status, row);
            state->setObjectName("conferenceParticipantStatus");
            state->setStyleSheet(QStringLiteral("font-size:12px;color:%1;").arg(options.muted.name()));
            row_status[user_id] = state;
            labels->addWidget(state);
            layout->addLayout(labels, 1);
            rows->setItemWidget(item, row);
        }
        for (auto iterator = videos.begin(); iterator != videos.end();) {
            if (!joined.contains(iterator->first)) {
                delete iterator->second->parentWidget();
                iterator = videos.erase(iterator);
            } else {
                ++iterator;
            }
        }
        video_area->setVisible(!videos.empty());
        reflow_videos();
    }

    void reflow_videos() {
        int row = 0;
        for (const auto& [user_id, label] : videos) {
            auto* container = label->parentWidget();
            video_grid->removeWidget(container);
            video_grid->addWidget(container, row++, 0);
        }
    }

    void apply_effective_mute() {
        const bool next = push_to_talk.muted();
        if (muted == next) {
            return;
        }
        muted = next;
        if (auto* button = owner->findChild<QToolButton*>("conferenceMute")) {
            const QSignalBlocker blocker(button);
            button->setChecked(muted);
            button->setText(muted ? "Unmute" : "Mute");
            button->setAccessibleName(button->text());
            button->setToolTip(button->text());
        }
        if (media) {
            media->set_muted(muted);
        }
        render_roster();
        owner->refresh();
    }

    bool apply_shortcut_preferences() {
        if (!shortcuts) {
            return true;
        }
        const QSettings settings;
        const bool enabled = settings.value("media/group_call_push_to_talk", false).toBool();
        const QPointer guard(owner);
        if (!shortcuts->set_shortcut(settings.value("media/group_call_push_to_talk_shortcut").toByteArray()) ||
            !guard || !shortcuts->set_enabled(enabled)) {
            if (guard) {
                push_to_talk.set_enabled(false);
                apply_effective_mute();
                show_error(
                    QStringLiteral("Could not enable the global shortcut. Record a new shortcut and try again."));
            }
            return false;
        }
        if (!guard) {
            return false;
        }
        push_to_talk.set_enabled(enabled);
        apply_effective_mute();
        return true;
    }

    bool apply_device_preferences() {
        if (!apply_shortcut_preferences()) {
            return false;
        }
        if (!media) {
            return true;
        }
        if (!media->set_devices(preferred_device("media/call_capture_device", "media/capture_device"),
                                preferred_device("media/call_playback_device", "media/playback_device"))) {
            show_error(QStringLiteral("Could not switch audio devices. Check your microphone and speaker."));
            return false;
        }
        if (!media->set_noise_suppression(QSettings().value("media/group_call_noise_suppression", false).toBool())) {
            show_error(QStringLiteral("Could not enable noise suppression."));
            return false;
        }
        media->set_camera(camera_enabled, preferred_device("media/camera_device"));
        return true;
    }

    void apply_media(const backend::ConferenceMediaResult& routes) {
        if (!routes.ok) {
            show_error(text(routes.error_message.empty() ? routes.error_code : routes.error_message));
            return;
        }
        const auto input = preferred_device("media/call_capture_device", "media/capture_device");
        const auto output = preferred_device("media/call_playback_device", "media/playback_device");
        std::set<std::string> expected;
        std::map<std::string, std::string> next_routes;
        bool removed_video = false;
        for (const auto& peer : routes.peers) {
            expected.insert(peer.peer_user_id);
            next_routes[peer.peer_user_id] = peer.route.call_id;
            if (!peer_routes.contains(peer.peer_user_id) || peer_routes.at(peer.peer_user_id) != peer.route.call_id) {
                connected.erase(peer.peer_user_id);
                if (const auto video = videos.find(peer.peer_user_id); video != videos.end()) {
                    delete video->second->parentWidget();
                    videos.erase(video);
                    removed_video = true;
                }
            }
        }
        if (removed_video) {
            video_area->setVisible(!videos.empty());
            reflow_videos();
        }
        std::erase_if(connected, [&](const auto& user_id) { return !expected.contains(user_id); });
        peer_routes = std::move(next_routes);
        owner->setProperty("conferenceConnectedPeers", static_cast<int>(connected.size()));
        if (!media) {
            if (options.prepare_media_capture) {
                const auto prepare = options.prepare_media_capture;
                const QPointer guard(owner);
                prepare();
                if (!guard || !guard->state_->valid()) {
                    return;
                }
            }
            media = new NativeConferenceMedia(owner);
            const QPointer guard(owner);
            media->peer_status_changed = [guard](std::string user_id, const QString& status) {
                if (!guard) {
                    return;
                }
                auto& state = *guard->state_;
                if (status == "Connected") {
                    state.connected.insert(user_id);
                } else {
                    state.connected.erase(user_id);
                }
                if (const auto found = state.row_status.find(user_id); found != state.row_status.end()) {
                    found->second->setText(status == "Connected" ? QStringLiteral("Listening") : status);
                }
                guard->setProperty("conferenceConnectedPeers", static_cast<int>(state.connected.size()));
            };
            media->device_error = [guard](const QString& error) {
                if (guard) {
                    guard->state_->show_error(error);
                }
            };
            media->video_received = [guard](std::string user_id, const QImage& image) {
                if (!guard) {
                    return;
                }
                auto& state = *guard->state_;
                const auto found = state.videos.find(user_id);
                if (image.isNull()) {
                    if (found != state.videos.end()) {
                        delete found->second->parentWidget();
                        state.videos.erase(found);
                    }
                } else {
                    QLabel* tile = found == state.videos.end() ? nullptr : found->second;
                    if (!tile) {
                        auto* container = new QWidget();
                        auto* layout = new QVBoxLayout(container);
                        layout->setContentsMargins(0, 0, 0, 0);
                        tile = new QLabel(container);
                        tile->setObjectName("conferenceVideo");
                        tile->setProperty("peer", text(user_id));
                        tile->setAlignment(Qt::AlignCenter);
                        layout->addWidget(tile);
                        layout->addWidget(plain_label(state.name(user_id), container));
                        state.video_grid->addWidget(container, static_cast<int>(state.videos.size()), 0);
                        state.videos[user_id] = tile;
                    }
                    tile->setPixmap(QPixmap::fromImage(image).scaled(320, 240, Qt::KeepAspectRatio, Qt::SmoothTransformation));
                }
                state.video_area->setVisible(!state.videos.empty());
                state.reflow_videos();
            };
            if (!media->start(routes, input, output, options.synthetic_media)) {
                delete media;
                media = nullptr;
                show_error(QStringLiteral("Audio devices are unavailable. Check your microphone and speaker."));
                return;
            }
            media->set_muted(muted);
        } else if (!media->update_peers(routes)) {
            show_error(QStringLiteral("Could not update the call connection."));
            return;
        }
        if (!apply_device_preferences()) {
            return;
        }
        show_error({});
    }

    ConferenceWindow* owner;
    ConferenceWindowOptions options;
    QPointer<NativeMediaDevices> device_model;
    QPointer<QDialog> settings_dialog;
    std::string session_id;
    backend::ConferenceResult snapshot;
    std::string invitation_token;
    QTimer poll;
    bool pending = false;
    bool end_requested = false;
    bool refresh_again = false;
    bool restart_media = true;
    bool closing = false;
    bool replacement_pending = false;
    bool ending = false;
    std::uint64_t request_generation = 0;
    bool ended = false;
    bool muted = false;
    bool camera_enabled = false;
    std::shared_ptr<std::mutex> request_lock = std::make_shared<std::mutex>();
    std::shared_ptr<std::atomic_bool> active = std::make_shared<std::atomic_bool>(true);
    std::shared_ptr<std::atomic<std::uint64_t>> local_membership_id
        = std::make_shared<std::atomic<std::uint64_t>>(0);
    telegram_like::client::calls::PushToTalkState push_to_talk;
    NativeGlobalShortcut* shortcuts = nullptr;
    QTimer shortcut_timer;
    NativeConferenceMedia* media = nullptr;
    QLabel* title = nullptr;
    QLabel* subtitle = nullptr;
    QLabel* error_label = nullptr;
    QListWidget* rows = nullptr;
    QScrollArea* video_area = nullptr;
    QGridLayout* video_grid = nullptr;
    QPushButton* end = nullptr;
    std::set<std::string> connected;
    std::map<std::string, std::string> peer_routes;
    std::map<std::string, QLabel*> row_status;
    std::map<std::string, QLabel*> videos;
};

ConferenceWindow::ConferenceWindow(ConferenceWindowOptions options, QWidget* parent)
    : QMainWindow(parent, Qt::Window), state_(std::make_unique<State>(this, std::move(options))) {
    auto& state = *state_;
    state.device_model = new NativeMediaDevices(state.options.synthetic_media, this);
    state.shortcuts = new NativeGlobalShortcut(state.options.synthetic_global_shortcuts, this);
    state.shortcuts->setObjectName("conferenceGlobalShortcut");
    state.shortcuts->pressed_changed = [guard = QPointer(this)](bool pressed) {
        if (!guard || !guard->state_->valid()) {
            return;
        }
        auto& state = *guard->state_;
        if (state.shortcuts->recording()) {
            state.push_to_talk.cancel();
        } else {
            const auto delay = QSettings().value("media/group_call_push_to_talk_delay_ms", 0).toInt();
            state.push_to_talk.set_pressed(pressed, telegram_like::client::calls::PushToTalkState::Clock::now(),
                                           std::chrono::milliseconds(delay));
        }
        state.apply_effective_mute();
    };
    state.shortcuts->recording_changed = [guard = QPointer(this)](bool recording) {
        if (guard && recording) {
            guard->state_->push_to_talk.cancel();
            guard->state_->apply_effective_mute();
        }
    };
    state.shortcut_timer.setInterval(10);
    connect(&state.shortcut_timer, &QTimer::timeout, this, [this] {
        if (!state_->valid()) {
            state_->push_to_talk.cancel();
            if (state_->media) {
                state_->media->set_muted(true);
            }
            close();
            return;
        }
        state_->shortcuts->poll_release();
        state_->push_to_talk.advance(telegram_like::client::calls::PushToTalkState::Clock::now());
        state_->apply_effective_mute();
    });
    state.shortcut_timer.start();
    setObjectName("conferenceWindow");
    setAttribute(Qt::WA_DeleteOnClose);
    resize(380, 520);
    setMinimumSize(380, 520);
    auto* body = new QWidget(this);
    body->setObjectName("conferenceBody");
    setCentralWidget(body);
    body->setStyleSheet(
        QStringLiteral("QWidget#conferenceBody{background:%1;color:%2;}"
                       "QLabel{color:%2;background:transparent;}"
                       "QListWidget{background:%1;border:0;color:%2;}"
                       "QPushButton{background:%3;color:%2;border:0;border-radius:20px;padding:8px;}"
                       "QPushButton:checked{background:#4db8ff;}"
                       "QToolButton{background:%3;color:%2;border:0;border-radius:20px;padding:4px;}"
                       "QToolButton:checked{background:#4db8ff;}")
            .arg(state.options.background.name(), state.options.text.name(), state.options.button_background.name()));
    auto* root = new QVBoxLayout(body);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    auto* heading = new QWidget(body);
    heading->setStyleSheet("background:transparent;");
    heading->setFixedHeight(51);
    auto* heading_layout = new QVBoxLayout(heading);
    heading_layout->setContentsMargins(20, 8, 20, 5);
    heading_layout->setSpacing(0);
    state.title = plain_label({}, heading);
    state.title->setObjectName("conferenceTitle");
    state.title->setStyleSheet("font-size:14px;font-weight:600;");
    state.subtitle = plain_label({}, heading);
    state.subtitle->setStyleSheet(QStringLiteral("font-size:12px;color:%1;").arg(state.options.muted.name()));
    heading_layout->addWidget(state.title);
    heading_layout->addWidget(state.subtitle);
    root->addWidget(heading);
    state.video_area = new QScrollArea(body);
    state.video_area->setObjectName("conferenceVideos");
    state.video_area->setWidgetResizable(true);
    state.video_area->setFrameShape(QFrame::NoFrame);
    auto* videos = new QWidget(state.video_area);
    state.video_grid = new QGridLayout(videos);
    state.video_area->setWidget(videos);
    state.video_area->hide();
    root->addWidget(state.video_area, 1);
    state.rows = new QListWidget(body);
    state.rows->setObjectName("conferenceParticipants");
    state.rows->setSelectionMode(QAbstractItemView::NoSelection);
    root->addWidget(state.rows, 1);
    state.error_label = plain_label({}, body);
    state.error_label->setObjectName("conferenceError");
    state.error_label->setWordWrap(true);
    state.error_label->setContentsMargins(16, 6, 16, 6);
    state.error_label->hide();
    root->addWidget(state.error_label);
    auto* controls = new QHBoxLayout();
    controls->setContentsMargins(16, 12, 16, 12);
    controls->setSpacing(5);
    auto button = [&](const QString& label, const QString& name, const QString& icon) {
        auto* value = new QToolButton(body);
        value->setText(label);
        value->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        value->setObjectName(name);
        value->setAccessibleName(label);
        value->setToolTip(label);
        value->setFixedSize(name == QLatin1String("conferenceCamera") ? 80 : 60, 68);
        value->setStyleSheet("font-size:11px;");
        if (state.options.icon) {
            value->setIcon(state.options.icon(icon, 32, state.options.text));
            value->setIconSize(QSize(32, 32));
        }
        controls->addWidget(value);
        return value;
    };
    auto* settings = button("Settings", "conferenceSettings", {});
    settings->setIcon(settings_icon(state.options.text));
    settings->setIconSize(QSize(24, 24));
    connect(settings, &QToolButton::clicked, this, [this] {
        auto& state = *state_;
        if (!state.valid() || state.replacement_pending) {
            return;
        }
        if (state.settings_dialog) {
            state.settings_dialog->raise();
            state.settings_dialog->activateWindow();
            return;
        }
        ConferenceSettingsOptions options;
        options.devices = state.device_model;
        options.shortcuts = state.shortcuts;
        const QPointer guard(this);
        options.account_valid = [guard] {
            return guard && guard->isVisible() && guard->state_->valid() && !guard->state_->replacement_pending;
        };
        if (state.media) {
            static_cast<void>(state.media->take_input_level());
        }
        options.input_level = [guard] {
            return guard && guard->state_->valid() && guard->state_->media ? guard->state_->media->take_input_level()
                                                                           : 0.f;
        };
        options.apply_preferences = [guard] {
            if (!guard || !guard->state_->valid() || guard->state_->replacement_pending) {
                return QStringLiteral("The current call is no longer active.");
            }
            return guard->state_->apply_device_preferences()
                       ? QString()
                       : QStringLiteral(
                             "Could not activate the selected audio device. Check your microphone and speaker.");
        };
        state.settings_dialog = create_conference_settings_box(this, std::move(options));
        if (state.settings_dialog) {
            state.settings_dialog->setWindowModality(Qt::WindowModal);
            state.settings_dialog->open();
        }
    });
    auto* mute = button("Mute", "conferenceMute", "call_record_active");
    auto* video = button("Video", "conferenceCamera", "call_camera_muted");
    auto* invite = button("Invite", "conferenceInvite", "call_create_link");
    auto* leave = button("Leave", "conferenceLeave", "call_discard");
    leave->setStyleSheet(QStringLiteral("background:%1;").arg(state.options.leave_background.name()));
    mute->setCheckable(true);
    video->setCheckable(true);
    connect(mute, &QToolButton::toggled, this, [this](bool checked) {
        state_->push_to_talk.set_muted(checked);
        state_->apply_effective_mute();
    });
    connect(video, &QToolButton::toggled, this, [this, video](bool checked) {
        state_->camera_enabled = checked;
        video->setText(checked ? "Stop Video" : "Video");
        video->setAccessibleName(video->text());
        video->setToolTip(video->text());
        if (state_->media) {
            state_->media->set_camera(checked, preferred_device("media/camera_device"));
        }
        refresh();
    });
    connect(invite, &QToolButton::clicked, this, [this] {
        if (state_->valid()) {
            const auto callback = invite_requested;
            if (callback) {
                callback(state_->snapshot.conference_id, state_->invitation_token, state_->snapshot.revision);
            }
        }
    });
    connect(leave, &QToolButton::clicked, this, &QWidget::close);
    root->addLayout(controls);
    state.end = new QPushButton("End Call for Everyone", body);
    state.end->setObjectName("conferenceEnd");
    state.end->setMinimumHeight(34);
    root->addWidget(state.end);
    connect(state.end, &QPushButton::clicked, this, [this] {
        auto& state = *state_;
        if (!state.valid()) {
            return;
        }
        if (state.pending) {
            state.end_requested = true;
            return;
        }
        state.end_requested = false;
        state.pending = true;
        state.ending = true;
        const auto provider = state.options.provider;
        const auto snapshot = state.snapshot;
        const auto request_lock = state.request_lock;
        const auto active = state.active;
        const auto resource = state.options.account_resource;
        const QPointer guard(this);
        std::thread([provider, snapshot, guard, request_lock, active, resource] {
            static_cast<void>(resource);
            std::lock_guard lock(*request_lock);
            if (!active->load()) {
                return;
            }
            backend::ConferenceResult result;
            if (snapshot.conversation_id.empty()) {
                result = provider->end_conference(snapshot.conference_id, snapshot.revision);
            } else {
                const auto ended = provider->end_conversation_call(
                    snapshot.conversation_id, snapshot.conference_id, snapshot.revision);
                if (ended.ok && ended.call) {
                    result = *ended.call;
                } else {
                    result.error_code = ended.error_code;
                    result.error_message = ended.error_message;
                }
            }
            QMetaObject::invokeMethod(
                qApp,
                [guard, result, resource] {
                    static_cast<void>(resource);
                    if (!guard || !guard->state_->valid()) {
                        return;
                    }
                    auto& state = *guard->state_;
                    state.pending = false;
                    state.ending = false;
                    if (result.ok && result.ended) {
                        state.ended = true;
                        guard->close();
                    } else {
                        state.show_error(text(result.error_message.empty() ? result.error_code : result.error_message));
                        guard->refresh();
                    }
                },
                Qt::QueuedConnection);
        }).detach();
    });
    state.poll.setInterval(1000);
    connect(&state.poll, &QTimer::timeout, this, &ConferenceWindow::refresh);
}

ConferenceWindow::~ConferenceWindow() {
    QCloseEvent event;
    closeEvent(&event);
}

const std::string& ConferenceWindow::conference_id() const {
    return state_->snapshot.conference_id;
}

ConferenceWindowOptions::CallReplacementOperation ConferenceWindow::prepare_replacement() {
    auto& state = *state_;
    if (!state.valid() || state.replacement_pending || state.ending || state.end_requested) {
        return [] { return backend::AckResult{false, "call_transition_pending", "The current call is still changing."}; };
    }
    state.replacement_pending = true;
    ++state.request_generation;
    state.pending = false;
    state.refresh_again = false;
    state.active->store(false);
    state.poll.stop();
    delete state.media;
    state.media = nullptr;
    state.connected.clear();
    setProperty("conferenceConnectedPeers", 0);
    for (const auto& [user_id, video] : state.videos) {
        static_cast<void>(user_id);
        delete video->parentWidget();
    }
    state.videos.clear();
    state.video_area->hide();
    setEnabled(false);
    state.subtitle->setText("Leaving call...");
    const auto provider = state.options.provider;
    const auto request_lock = state.request_lock;
    const auto membership = state.local_membership_id;
    const auto resource = state.options.account_resource;
    const telegram_like::client::calls::ConferenceReplacement old_call{
        state.snapshot.conference_id, state.invitation_token, state.session_id};
    const QPointer guard(this);
    return [guard, provider, request_lock, membership, old_call, resource] {
        std::lock_guard lock(*request_lock);
        const auto result = telegram_like::client::calls::finish_conference_for_replacement(*provider, old_call);
        membership->store(result.recovered.ok ? result.recovered.local_membership_id : 0);
        QMetaObject::invokeMethod(qApp, [guard, result, resource] {
            static_cast<void>(resource);
            if (!guard) {
                return;
            }
            auto& state = *guard->state_;
            if (!state.valid()) {
                guard->close();
                return;
            }
            if (result.ok) {
                state.ended = true;
                guard->close();
                return;
            }
            ++state.request_generation;
            state.replacement_pending = false;
            state.pending = false;
            state.refresh_again = false;
            state.restart_media = true;
            state.active->store(true);
            if (result.recovered.ok) {
                if (result.recovered.revision > state.snapshot.revision) {
                    state.invitation_token.clear();
                }
                state.snapshot = result.recovered;
            }
            guard->setEnabled(true);
            state.show_error(text(result.error_message));
            state.poll.start();
            guard->refresh();
        }, Qt::QueuedConnection);
        return backend::AckResult{result.ok, result.error_code, result.error_message};
    };
}

void ConferenceWindow::update_invitation(const backend::ConferenceResult& invitation) {
    if (!state_->valid() || !invitation.ok || invitation.conference_id != state_->snapshot.conference_id) {
        return;
    }
    if (invitation.local_membership_id) {
        const auto previous = state_->local_membership_id->exchange(invitation.local_membership_id);
        if (previous && previous != invitation.local_membership_id) {
            const auto provider = state_->options.provider;
            const auto id = invitation.conference_id;
            const auto session = state_->session_id;
            const auto resource = state_->options.account_resource;
            std::thread([provider, id, session, previous, resource] {
                static_cast<void>(resource);
                if (provider->session_id() == session) {
                    static_cast<void>(provider->release_conference_membership(id, previous));
                }
            }).detach();
        }
    }
    if (invitation.revision >= state_->snapshot.revision && !invitation.link_token.empty()) {
        state_->snapshot.revision = invitation.revision;
        state_->invitation_token = invitation.link_token;
    }
}

bool ConferenceWindow::open_conference(backend::ConferenceResult initial, std::string invitation_token) {
    if (!state_->valid() || !initial.ok || initial.ended || initial.conference_id.empty()
            || !state_->snapshot.conference_id.empty()) {
        return false;
    }
    state_->snapshot = std::move(initial);
    state_->local_membership_id->store(state_->snapshot.local_membership_id);
    state_->invitation_token = std::move(invitation_token);
    state_->render_roster();
    findChild<QToolButton*>("conferenceInvite")->setVisible(state_->snapshot.conversation_id.empty());
    findChild<QToolButton*>("conferenceInvite")->setEnabled(bool(invite_requested));
    show();
    state_->poll.start();
    refresh();
    return true;
}

void ConferenceWindow::refresh() {
    auto& state = *state_;
    if (!state.valid()) {
        close();
        return;
    }
    if (state.snapshot.conference_id.empty() || state.replacement_pending) {
        return;
    }
    if (state.pending) {
        state.refresh_again = true;
        return;
    }
    state.pending = true;
    const auto provider = state.options.provider;
    const auto actor = state.options.actor_user_id;
    const auto id = state.snapshot.conference_id;
    const auto conversation = state.snapshot.conversation_id;
    const auto token = state.invitation_token;
    const auto restart = state.restart_media;
    const auto request_lock = state.request_lock;
    const auto active = state.active;
    const auto local_membership_id = state.local_membership_id;
    const auto session = state.session_id;
    const auto generation = state.request_generation;
    const bool muted = state.muted;
    const bool camera_enabled = state.camera_enabled;
    const auto resource = state.options.account_resource;
    const QPointer guard(this);
    std::thread([provider, actor, id, conversation, token, restart, guard, request_lock, active, local_membership_id, session,
                 generation, muted, camera_enabled, resource] {
        static_cast<void>(resource);
        std::lock_guard lock(*request_lock);
        if (!active->load() || provider->session_id() != session || provider->user_id() != actor) {
            return;
        }
        auto snapshot = provider->get_conference(id);
        std::optional<bool> can_manage;
        if (!conversation.empty() && snapshot.ok && !snapshot.ended) {
            const auto current = provider->get_conversation_call(conversation);
            if (!current.ok) {
                snapshot = {};
                snapshot.error_code = current.error_code;
                snapshot.error_message = current.error_message;
            } else if (!current.call || current.call->conference_id != id) {
                snapshot.ended = true;
            } else {
                can_manage = current.can_manage;
            }
        }
        backend::ConferenceMediaResult routes;
        QString media_state_error;
        if (!snapshot.ok && snapshot.error_code == "call_participant_denied" && !token.empty()) {
            snapshot = provider->join_conference(id, token);
        }
        if (snapshot.ok && !snapshot.ended) {
            const auto joined =
                snapshot.membership_known
                    ? snapshot.member_here
                    : std::any_of(snapshot.participants.begin(), snapshot.participants.end(), [&](const auto& member) {
                          return member.user_id == actor;
                      });
            if (!joined || (!local_membership_id->load() && !snapshot.local_membership_id)) {
                snapshot = provider->join_conference(id, token);
            }
            if (snapshot.ok) {
                if (snapshot.local_membership_id) {
                    const auto previous = local_membership_id->exchange(snapshot.local_membership_id);
                    if (previous && previous != snapshot.local_membership_id) {
                        static_cast<void>(provider->release_conference_membership(id, previous));
                    }
                }
                if (snapshot.media_state_supported) {
                    const auto member = std::find_if(snapshot.participants.begin(), snapshot.participants.end(),
                                                     [&](const auto& participant) {
                                                         return participant.user_id == actor;
                                                     });
                    if (member != snapshot.participants.end() &&
                        (!member->media_state_known || member->muted != muted ||
                         member->camera_enabled != camera_enabled)) {
                        const auto updated = provider->update_conference_media_state(id, member->media_sequence + 1,
                                                                                     muted, camera_enabled);
                        if (updated.ok) {
                            snapshot = updated;
                        } else {
                            media_state_error =
                                QStringLiteral("Could not update your microphone and camera status. Retrying...");
                        }
                    }
                }
                routes = provider->conference_media_rendezvous(id, restart);
            }
        }
        QMetaObject::invokeMethod(
            qApp,
            [guard, snapshot = std::move(snapshot), routes = std::move(routes), generation, can_manage, resource,
             media_state_error = std::move(media_state_error)] {
                static_cast<void>(resource);
                if (!guard || !guard->state_->valid() || guard->state_->replacement_pending ||
                    guard->state_->request_generation != generation) {
                    return;
                }
                auto& state = *guard->state_;
                state.pending = false;
                if (snapshot.ok && snapshot.ended) {
                    state.ended = true;
                    guard->close();
                    return;
                }
                if (snapshot.ok) {
                    if (can_manage) {
                        state.options.conversation_can_manage = *can_manage;
                    }
                    if (snapshot.revision < state.snapshot.revision) {
                        state.refresh_again = true;
                    } else {
                        if (snapshot.revision > state.snapshot.revision) {
                            state.invitation_token.clear();
                        }
                        state.snapshot = snapshot;
                    }
                    if (routes.ok) {
                        state.restart_media = false;
                    }
                    state.apply_media(routes);
                    state.render_roster();
                    if (!media_state_error.isEmpty()) {
                        state.show_error(media_state_error);
                    }
                } else {
                    state.show_error(
                        text(snapshot.error_message.empty() ? snapshot.error_code : snapshot.error_message));
                    if (snapshot.error_code == "call_participant_denied" || snapshot.error_code == "unknown_call" ||
                        snapshot.error_code == "call_already_terminal" || snapshot.error_code == "invalid_session" ||
                        snapshot.error_code == "conversation_access_denied") {
                        state.ended = true;
                        guard->close();
                        return;
                    }
                }
                if (state.end_requested) {
                    state.end_requested = false;
                    state.end->click();
                    return;
                }
                if (state.refresh_again) {
                    state.refresh_again = false;
                    QTimer::singleShot(0, guard, &ConferenceWindow::refresh);
                }
            },
            Qt::QueuedConnection);
    }).detach();
}

void ConferenceWindow::closeEvent(QCloseEvent* event) {
    auto& state = *state_;
    if (!state.closing) {
        state.closing = true;
        state.active->store(false);
        state.poll.stop();
        delete state.media;
        state.media = nullptr;
        const auto provider = state.options.provider;
        if (provider && !state.snapshot.conference_id.empty()
                && provider->session_id() == state.session_id && provider->user_id() == state.options.actor_user_id) {
            const auto id = state.snapshot.conference_id;
            const auto request_lock = state.request_lock;
            const auto local_membership_id = state.local_membership_id;
            const auto session = state.session_id;
            const auto resource = state.options.account_resource;
            // Panel destruction must not release the account reservation while
            // this original membership cleanup is still using its provider.
            std::thread([provider, id, request_lock, local_membership_id, session, resource] {
                static_cast<void>(resource);
                std::lock_guard lock(*request_lock);
                if (provider->session_id() == session) {
                    static_cast<void>(provider->release_conference_membership(id, local_membership_id->exchange(0)));
                }
            }).detach();
        }
    }
    QMainWindow::closeEvent(event);
}

} // namespace telegram_like::client::app_desktop
