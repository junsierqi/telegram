#include "app_desktop/notifications/activity_notifications.h"

#include "app_desktop/desktop_assets.h"
#include "app_desktop/design_tokens.h"
#include "transport/control_plane_client.h"
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QEnterEvent>
#include <QFont>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextImageFormat>
#include <algorithm>
#include <exception>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {
using Activity = backend::NotificationActivity;
using Kind = backend::NotificationActivityKind;
constexpr long long kNotificationEachMs = 60LL * 60 * 1000;

QString activity_text(const Activity& activity, bool show_content) {
    if (activity.kind == Kind::PollVote) {
        if (!show_content) {
            return QStringLiteral("voted in your poll");
        }
        return !activity.poll_option.empty()
                   ? QStringLiteral("voted for \"%1\" in your poll").arg(QString::fromStdString(activity.poll_option))
                   : QStringLiteral("voted in your poll \"%1\"").arg(QString::fromStdString(activity.poll_question));
    }
    const auto emoji = QString::fromStdString(activity.emoji);
    const auto simple = [&](const QString& object) { return emoji + QStringLiteral(" to your ") + object; };
    if (!show_content) {
        return simple(QStringLiteral("message"));
    }
    if (activity.target_contact_card) {
        return simple(QStringLiteral("contact ") + QString::fromStdString(activity.target_contact_card->display_name));
    }
    if (!activity.poll_question.empty()) {
        return simple(activity.poll_quiz
                          ? QStringLiteral("quiz \"%1\"").arg(QString::fromStdString(activity.poll_question))
                          : QStringLiteral("poll \"%1\"").arg(QString::fromStdString(activity.poll_question)));
    }
    if (activity.target_document_media) {
        using DocumentKind = media::DocumentMediaKind;
        switch (activity.target_document_media->kind) {
        case DocumentKind::Voice:
            return simple(QStringLiteral("voice message"));
        case DocumentKind::File:
        case DocumentKind::Music:
            return simple(QStringLiteral("file"));
        case DocumentKind::Animation:
            return simple(QStringLiteral("GIF"));
        case DocumentKind::VideoNote:
            return simple(QStringLiteral("video message"));
        case DocumentKind::Sticker:
            return simple(
                activity.target_document_media->sticker && !activity.target_document_media->sticker->alt.empty()
                    ? QString::fromStdString(activity.target_document_media->sticker->alt) + QStringLiteral(" sticker")
                    : QStringLiteral("sticker"));
        default:
            break;
        }
    }
    if (activity.target_mime_type.rfind("image/", 0) == 0) {
        return simple(activity.target_mime_type == "image/gif" ? QStringLiteral("GIF") : QStringLiteral("photo"));
    }
    if (activity.target_mime_type.rfind("video/", 0) == 0) {
        return simple(QStringLiteral("video"));
    }
    if (!activity.target_filename.empty() || !activity.target_mime_type.empty()) {
        return simple(QStringLiteral("file"));
    }
    const auto text = activity.target_formatting.has_spoilers() ? QStringLiteral("Spoiler")
                                                                : QString::fromStdString(activity.target_text);
    if (text.isEmpty()) {
        return simple(QStringLiteral("message"));
    }
    return simple(QStringLiteral("\"%1\"").arg(text));
}

class ActivityBodyLabel final : public QLabel {
public:
    explicit ActivityBodyLabel(QWidget* parent) : QLabel(parent) {}

protected:
    void paintEvent(QPaintEvent*) override {
        QTextDocument document;
        document.setDocumentMargin(0);
        document.setDefaultFont(font());
        document.setPlainText(text());
        const auto original = text();
        for (int position = original.size(); position > 0;) {
            int start = 0;
            int length = 0;
            for (int offset = 0; offset < position;) {
                const int count = desktop_assets::native_emoji_length(QStringView(original).mid(offset));
                if (count && offset + count <= position) {
                    start = offset;
                    length = count;
                }
                offset += count ? count : 1;
            }
            if (!length) {
                break;
            }
            const auto token = original.mid(start, length);
            const auto sprite = desktop_assets::native_emoji_pixmap(token, 18, devicePixelRatioF());
            if (!sprite.isNull()) {
                const QUrl resource(QStringLiteral("activity-emoji:%1").arg(start));
                document.addResource(QTextDocument::ImageResource, resource, sprite);
                QTextCursor cursor(&document);
                cursor.setPosition(start);
                cursor.setPosition(start + length, QTextCursor::KeepAnchor);
                QTextImageFormat image;
                image.setName(resource.toString());
                image.setWidth(18);
                image.setHeight(18);
                cursor.insertImage(image);
            }
            position = start;
        }
        document.setTextWidth(width());
        QPainter painter(this);
        auto palette = this->palette();
        palette.setColor(QPalette::Text, QColor(design::active_theme().text_muted));
        QAbstractTextDocumentLayout::PaintContext context;
        context.palette = palette;
        document.documentLayout()->draw(&painter, context);
    }
};

class ActivityToast final : public QPushButton {
public:
    explicit ActivityToast(QWidget* parent) : QPushButton(parent) {
        setObjectName("desktopActivityNotification");
        setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::NoDropShadowWindowHint);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_DeleteOnClose);
        setAttribute(Qt::WA_QuitOnClose, false);
        setFocusPolicy(Qt::NoFocus);
        setCursor(Qt::PointingHandCursor);
        setFixedSize(320, 80);
        photo_ = new QLabel(this);
        photo_->setObjectName("notificationActivityPhoto");
        photo_->setGeometry(9, 9, 62, 62);
        title_ = new QLabel(this);
        title_->setObjectName("notificationActivityTitle");
        sender_ = new QLabel(this);
        sender_->setObjectName("notificationActivitySender");
        body_ = new ActivityBodyLabel(this);
        body_->setObjectName("notificationActivityBody");
        type_ = new QLabel(this);
        for (auto* label : {photo_, title_, sender_, body_, type_}) {
            label->setAttribute(Qt::WA_TransparentForMouseEvents);
            label->setTextFormat(Qt::PlainText);
        }
        close_ = new QToolButton(this);
        close_->setObjectName("notificationActivityClose");
        close_->setAccessibleName("Close");
        close_->setGeometry(289, 2, 30, 30);
        close_->setIconSize(QSize(10, 10));
        close_->setCursor(Qt::PointingHandCursor);
        connect(close_, &QToolButton::clicked, this, &QWidget::close);
        hide_timer_ = new QTimer(this);
        hide_timer_->setObjectName("notificationHideTimer");
        hide_timer_->setInterval(5000);
        hide_timer_->setSingleShot(true);
        connect(hide_timer_, &QTimer::timeout, this, &QWidget::close);
        hide_timer_->start();
    }

    void render(const Activity& activity, const ActivityNotificationPeer& peer, bool names, bool content) {
        redacted_ = false;
        const auto& theme = design::active_theme();
        const auto variant = design::active_theme_variant();
        const char* borders[] = {"#f1f1f1", "#f1f1f1", "#17212b", "#282e33"};
        const auto border = design::colorize_theme_color(QColor(borders[int(variant)]), variant);
        setStyleSheet(QString("QPushButton#desktopActivityNotification {background:%1;border:1px solid "
                              "%2;border-radius:0;padding:0;}")
                          .arg(QString::fromUtf8(theme.surface), border.name()));
        const auto primary = QString("background:transparent;color:%1;").arg(QString::fromUtf8(theme.text_primary));
        const auto secondary = QString("background:transparent;color:%1;").arg(QString::fromUtf8(theme.text_muted));
        close_->setIcon(desktop_assets::native_icon("notification_close", 10, QColor(theme.text_primary)));
        close_->setStyleSheet("QToolButton {border:none;background:transparent;padding:0;}");
        auto title_font = QFont("Open Sans");
        title_font.setPixelSize(13);
        title_font.setWeight(QFont::DemiBold);
        auto body_font = QFont("Open Sans");
        body_font.setPixelSize(13);
        title_->setFont(title_font);
        sender_->setFont(title_font);
        body_->setFont(body_font);
        title_->setStyleSheet(primary);
        sender_->setStyleSheet(primary);
        body_->setStyleSheet(secondary);
        int title_left = 83;
        const bool grouped = names && (peer.kind == "group" || peer.kind == "supergroup" || peer.kind == "channel");
        type_->setVisible(grouped);
        if (grouped) {
            const bool channel = peer.kind == "channel";
            type_->setGeometry(title_left + (channel ? 3 : 1), 11, channel ? 12 : 16, channel ? 11 : 10);
            type_->setPixmap(QPixmap::fromImage(desktop_assets::native_mask_image(
                channel ? "notify_channel_type" : "notify_group_type", std::clamp(qCeil(devicePixelRatioF()), 1, 3),
                QColor(theme.text_primary))));
            title_left += (channel ? 15 : 17) + 3;
        }
        title_->setGeometry(title_left, 7, 289 - title_left, 18);
        title_->setText(title_->fontMetrics().elidedText(names ? peer.title : QStringLiteral("Telegram Desktop"),
                                                         Qt::ElideRight, title_->width()));
        photo_->setPixmap(
            names && !peer.avatar.isNull()
                ? peer.avatar
                : QIcon(":/native/art/logo_256_no_margin.png").pixmap(QSize(62, 62), devicePixelRatioF()));
        const bool sender = names && grouped && activity.show_sender;
        sender_->setVisible(sender);
        sender_->setGeometry(83, 29, 206, 17);
        sender_->setText(sender_->fontMetrics().elidedText(QString::fromStdString(activity.actor_display_name),
                                                           Qt::ElideRight, 206));
        body_->setGeometry(83, sender ? 46 : 30, 206, sender ? 18 : 36);
        body_->setWordWrap(!sender);
        const auto text = activity_text(activity, names && content && activity.show_preview);
        body_->setText(body_->fontMetrics().elidedText(text, Qt::ElideRight, sender ? 206 : 400));
        setAccessibleName(title_->text());
        setAccessibleDescription((sender ? sender_->text() + ": " : QString()) + body_->text());
        close_->raise();
    }

    void redact() {
        redacted_ = true;
        sender_->hide();
        title_->setText("Telegram Desktop");
        body_->setText("New activity");
        photo_->setPixmap(QIcon(":/native/art/logo_256_no_margin.png").pixmap(QSize(62, 62), devicePixelRatioF()));
        setAccessibleName(title_->text());
        setAccessibleDescription(body_->text());
    }

    bool redacted() const { return redacted_; }

protected:
    void enterEvent(QEnterEvent* event) override {
        hide_timer_->stop();
        QPushButton::enterEvent(event);
    }
    void leaveEvent(QEvent* event) override {
        hide_timer_->start();
        QPushButton::leaveEvent(event);
    }

private:
    QLabel* photo_ = nullptr;
    QLabel* title_ = nullptr;
    QLabel* sender_ = nullptr;
    QLabel* body_ = nullptr;
    QLabel* type_ = nullptr;
    QToolButton* close_ = nullptr;
    QTimer* hide_timer_ = nullptr;
    bool redacted_ = false;
};
} // namespace

ActivityNotificationController::ActivityNotificationController(ActivityNotificationUi ui, QObject* parent)
    : QObject(parent), ui_(std::move(ui)), requests_(this) {
    uptime_.start();
    timer_ = new QTimer(this);
    timer_->setInterval(100);
    connect(timer_, &QTimer::timeout, this, [this] { pump(); });
    timer_->start();
}

ActivityNotificationController::~ActivityNotificationController() {
    requests_.invalidate();
    close_views();
}

void ActivityNotificationController::set_account(ActivityNotificationAccount account) {
    const auto session = account.provider ? account.provider->session_id() : std::string();
    const bool changed = account_.provider != account.provider || account_.actor != account.actor ||
                         account_.generation != account.generation || session_ != session;
    account_ = std::move(account);
    session_ = session;
    if (changed) {
        reset();
        refresh();
    }
}

bool ActivityNotificationController::current(std::uint64_t epoch) const {
    return epoch == epoch_ && account_.provider && !account_.actor.empty() && !session_.empty() &&
           account_.provider->session_id() == session_ && account_.current && account_.current();
}

long long ActivityNotificationController::now_ms() const {
    return ui_.monotonic_ms ? ui_.monotonic_ms() : uptime_.elapsed();
}

void ActivityNotificationController::reset() {
    requests_.next_generation();
    ++epoch_;
    close_views();
    state_.reset();
    candidates_.clear();
    shown_.clear();
    reads_.clear();
    cursors_.clear();
    refreshing_ = refresh_wanted_ = verifying_ = false;
    retry_refresh_at_ = -1;
    error_.clear();
    publish();
}

void ActivityNotificationController::publish() {
    if (ui_.window) {
        ui_.window->setProperty("notificationActivityUnread", int(unread_count()));
    }
    reconcile_views();
}

void ActivityNotificationController::refresh() {
    if (!current(epoch_)) {
        return;
    }
    if (refreshing_ || verifying_) {
        refresh_wanted_ = true;
        return;
    }
    refresh_wanted_ = false;
    refreshing_ = true;
    retry_refresh_at_ = -1;
    cursors_.clear();
    error_.clear();
    state_.begin_refresh();
    request_page({}, epoch_);
}

void ActivityNotificationController::request_page(const std::string& cursor, std::uint64_t epoch) {
    const auto token = requests_.capture();
    const auto provider = account_.provider;
    requests_.run([this, token, provider, cursor, epoch] {
        backend::NotificationActivityPage page;
        try {
            page = provider->notification_activity(cursor);
        } catch (const std::exception&) {
            page.error_code = "transport_error";
        }
        async::QtRequestContext::post(token, [this, epoch, page = std::move(page)] {
            if (!current(epoch)) {
                return;
            }
            ++completed_;
            if (!page.ok || (!page.next_cursor.empty() && !cursors_.insert(page.next_cursor).second)) {
                state_.fail_refresh();
                refreshing_ = false;
                retry_refresh_at_ =
                    page.error_code == "unsupported_message_type" || page.error_code == "unsupported_provider"
                        ? -1
                        : now_ms() + 1000;
                error_ = QString::fromStdString(
                    page.error_message.empty() ? "Notification activity could not be loaded." : page.error_message);
                publish();
                return;
            }
            state_.append_snapshot(page);
            if (!page.next_cursor.empty()) {
                request_page(page.next_cursor, epoch);
                return;
            }
            state_.finish_refresh();
            refreshing_ = false;
            publish();
            if (refresh_wanted_) {
                refresh();
            }
        });
    });
}

void ActivityNotificationController::handle_push(const std::string& envelope) {
    if (!current(epoch_)) {
        return;
    }
    const auto page = transport::parse_notification_activity_event(envelope, session_, account_.actor);
    if (!page) {
        return;
    }
    for (const auto& activity : state_.apply_live(*page)) {
        if (ui_.enabled()) {
            candidates_[activity.event_id] = {activity, now_ms() + 100};
        }
    }
    publish();
}

void ActivityNotificationController::pump() {
    if (!current(epoch_)) {
        close_views();
        return;
    }
    if (refreshing_ || verifying_) {
        return;
    }
    if (refresh_wanted_ || (retry_refresh_at_ >= 0 && now_ms() >= retry_refresh_at_)) {
        refresh();
        return;
    }
    for (auto it = candidates_.begin(); it != candidates_.end(); ++it) {
        if (it->second.due_ms <= now_ms()) {
            auto candidate = std::move(it->second);
            candidates_.erase(it);
            verify(std::move(candidate));
            return;
        }
    }
    reconcile_views();
}

void ActivityNotificationController::verify(Pending candidate) {
    const auto* cached = state_.find(candidate.activity.event_id);
    if (!ui_.enabled() || !cached || !cached->unread || !cached->can_notify) {
        return;
    }
    if (candidate.existing && !notices_.contains(candidate.activity.event_id)) {
        return;
    }
    verifying_ = true;
    const auto token = requests_.capture();
    const auto epoch = epoch_;
    const auto provider = account_.provider;
    requests_.run([this, token, epoch, provider, candidate] {
        backend::NotificationActivityPage page;
        try {
            page = provider->notification_activity_event(candidate.activity.conversation_id,
                                                         candidate.activity.message_id, candidate.activity.event_id);
        } catch (const std::exception&) {
            page.error_code = "transport_error";
        }
        async::QtRequestContext::post(token, [this, epoch, candidate, page = std::move(page)]() mutable {
            if (!current(epoch)) {
                return;
            }
            ++completed_;
            verifying_ = false;
            if (refresh_wanted_) {
                candidate.due_ms = now_ms() + 100;
                candidates_[candidate.activity.event_id] = candidate;
                refresh();
                publish();
                return;
            }
            if (!page.ok) {
                error_ = QString::fromStdString(page.error_message);
                const bool unavailable = page.error_code == "unknown_message" ||
                                         page.error_code == "conversation_permission_denied" ||
                                         page.error_code == "conversation_access_denied";
                const bool unsupported =
                    page.error_code == "unsupported_message_type" || page.error_code == "unsupported_provider";
                if (!unavailable && !unsupported && candidate.attempts < 2) {
                    ++candidate.attempts;
                    candidate.due_ms = now_ms() + candidate.attempts * 250;
                    candidates_[candidate.activity.event_id] = candidate;
                } else if (unavailable) {
                    state_.forget_event(candidate.activity.event_id);
                }
            } else {
                error_.clear();
                if (page.items.empty()) {
                    state_.forget_event(candidate.activity.event_id);
                } else if (state_.apply_verified(page)) {
                    const auto* activity = state_.find(candidate.activity.event_id);
                    if (activity && activity->unread && activity->can_notify && ui_.enabled()) {
                        if (ui_.reading_target(*activity)) {
                            read_event(*activity);
                        } else {
                            show_event(*activity, candidate.existing);
                        }
                    }
                }
            }
            publish();
            if (refresh_wanted_) {
                refresh();
            }
        });
    });
}

void ActivityNotificationController::read_event(Activity activity, int attempt) {
    if (!current(epoch_) || !reads_.insert(activity.event_id).second) {
        return;
    }
    const auto token = requests_.capture();
    const auto epoch = epoch_;
    const auto provider = account_.provider;
    requests_.run([this, token, epoch, provider, activity, attempt] {
        backend::NotificationActivityPage page;
        try {
            page = provider->read_notification_activity(activity.conversation_id, activity.message_id,
                                                        {activity.event_id});
        } catch (const std::exception&) {
            page.error_code = "transport_error";
        }
        async::QtRequestContext::post(token, [this, epoch, activity, attempt, page = std::move(page)] {
            if (!current(epoch)) {
                return;
            }
            ++completed_;
            if (page.ok) {
                reads_.erase(activity.event_id);
                (void)state_.apply_live(page, false);
                state_.forget_event(activity.event_id);
                error_.clear();
            } else {
                error_ = QString::fromStdString(page.error_message);
                if (attempt < 2 && page.error_code != "unknown_message" &&
                    page.error_code != "conversation_permission_denied" &&
                    page.error_code != "conversation_access_denied") {
                    QTimer::singleShot(500, this, [this, epoch, activity, attempt] {
                        if (current(epoch)) {
                            reads_.erase(activity.event_id);
                            read_event(activity, attempt + 1);
                        }
                    });
                } else {
                    reads_.erase(activity.event_id);
                }
            }
            publish();
        });
    });
}

void ActivityNotificationController::show_event(const Activity& activity, bool existing) {
    const auto peer = ui_.peer(activity);
    if (!peer.available) {
        return;
    }
    const auto identifier = activity.event_id;
    auto* notice = notices_.contains(identifier) ? dynamic_cast<ActivityToast*>(notices_[identifier].data()) : nullptr;
    if (existing && !notice) {
        return;
    }
    const auto key = std::make_tuple(activity.conversation_id, activity.message_id, activity.kind);
    std::erase_if(shown_, [now = now_ms()](const auto& item) { return now - item.second >= kNotificationEachMs; });
    if (!notice && shown_.contains(key) && now_ms() - shown_[key] < kNotificationEachMs) {
        return;
    }
    if (!notice) {
        notice = new ActivityToast(ui_.window);
        notice->setProperty("notificationActivityId", QString::fromStdString(identifier));
        notices_[identifier] = notice;
        const auto epoch = epoch_;
        connect(notice, &QPushButton::clicked, this, [this, epoch, identifier, view = QPointer<QPushButton>(notice)] {
            if (current(epoch)) {
                if (const auto* current_activity = state_.find(identifier);
                    current_activity && current_activity->unread) {
                    const auto copy = *current_activity;
                    ui_.open_target(copy);
                    read_event(copy);
                }
            }
            if (view) {
                view->close();
            }
        });
        connect(notice, &QObject::destroyed, this, [this, identifier] {
            notices_.erase(identifier);
            ui_.notices_changed();
        });
        shown_[key] = now_ms();
        notice->render(activity, peer, ui_.show_names(), ui_.show_content());
        ui_.show_notice(notice);
    } else {
        notice->render(activity, peer, ui_.show_names(), ui_.show_content());
    }
}

void ActivityNotificationController::reconcile_views() {
    std::vector<QPointer<QPushButton>> close;
    for (const auto& [id, pointer] : notices_) {
        const auto* activity = state_.find(id);
        if (pointer && (!current(epoch_) || !ui_.enabled() || !activity || !activity->unread || !activity->can_notify ||
                        !ui_.peer(*activity).available)) {
            close.push_back(pointer);
        }
    }
    for (const auto& pointer : close) {
        if (pointer) {
            pointer->close();
        }
    }
}

void ActivityNotificationController::close_views() {
    const auto views = notices();
    notices_.clear();
    for (auto* view : views) {
        view->close();
    }
}

void ActivityNotificationController::policy_changed() {
    if (!current(epoch_)) {
        return;
    }
    for (const auto& [id, pointer] : notices_) {
        if (auto* notice = dynamic_cast<ActivityToast*>(pointer.data())) {
            notice->redact();
            if (const auto* activity = state_.find(id)) {
                candidates_[id] = {*activity, now_ms(), 0, true};
            }
        }
    }
    refresh();
}

void ActivityNotificationController::mark_visible() {
    if (!current(epoch_)) {
        return;
    }
    for (const auto& activity : state_.unread()) {
        if (ui_.reading_target(activity)) {
            read_event(activity);
        }
    }
}

void ActivityNotificationController::refresh_presentations() {
    if (!current(epoch_)) {
        return;
    }
    for (const auto& [id, pointer] : notices_) {
        auto* notice = dynamic_cast<ActivityToast*>(pointer.data());
        const auto* activity = state_.find(id);
        if (notice && !notice->redacted() && activity) {
            notice->render(*activity, ui_.peer(*activity), ui_.show_names(), ui_.show_content());
        }
    }
}

void ActivityNotificationController::forget_target(const std::string& conversation_id, const std::string& message_id) {
    state_.forget_target(conversation_id, message_id);
    publish();
}

std::size_t ActivityNotificationController::unread_count() const {
    return current(epoch_) ? state_.unread().size() : 0;
}

unsigned ActivityNotificationController::pending() const {
    return requests_.pending() + (current(epoch_) ? unsigned(refreshing_) + unsigned(verifying_) +
                                                        unsigned(reads_.size()) + unsigned(candidates_.size())
                                                  : 0);
}

int ActivityNotificationController::completed_requests() const { return completed_; }
QString ActivityNotificationController::last_error() const { return error_; }

std::vector<QPushButton*> ActivityNotificationController::notices() const {
    std::vector<QPushButton*> result;
    for (const auto& [id, pointer] : notices_) {
        if (pointer && pointer->isVisible()) {
            result.push_back(pointer.data());
        }
    }
    return result;
}

} // namespace telegram_like::client::app_desktop
