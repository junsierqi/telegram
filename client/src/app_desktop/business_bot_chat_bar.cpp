#include "app_desktop/business_bot_chat_bar.h"

#include "app_desktop/design_tokens.h"
#include "app_desktop/desktop_assets.h"

#include <QApplication>
#include <QAction>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QStyle>
#include <QStyleOption>
#include <QPushButton>
#include <QStringList>
#include <QToolButton>
#include <QVBoxLayout>
#include <thread>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {

class BotNameLabel final : public QLabel {
public:
    using QLabel::QLabel;

protected:
    void paintEvent(QPaintEvent*) override {
        QStyleOption option;
        option.initFrom(this);
        QPainter painter(this);
        style()->drawPrimitive(QStyle::PE_Widget, &option, &painter, this);
        painter.setPen(palette().color(QPalette::WindowText));
        painter.drawText(contentsRect(), Qt::AlignLeading | Qt::AlignVCenter,
            fontMetrics().elidedText(text(), Qt::ElideRight, contentsRect().width()));
    }
};

bool matches(const backend::BusinessBotChat& state, const backend::BusinessBotChatUpdate& intent) {
    if (!state.ok) {
        return false;
    }
    switch (intent.action) {
    case backend::BusinessBotChatAction::Pause: return state.eligible && state.paused;
    case backend::BusinessBotChatAction::Resume: return state.eligible && !state.paused;
    case backend::BusinessBotChatAction::Remove: return !state.eligible;
    }
    return false;
}

} // namespace

BusinessBotChatBar::BusinessBotChatBar(QWidget* parent, std::function<void()> manage)
    : QWidget(parent), manage_(std::move(manage)) {
    setObjectName("businessBotChatBar");
    setAttribute(Qt::WA_StyledBackground);
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(16, 7, 8, 7);
    row->setSpacing(10);
    auto* labels = new QVBoxLayout();
    labels->setContentsMargins(0, 0, 0, 0);
    labels->setSpacing(2);
    name_ = new BotNameLabel(this);
    name_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    name_->setMinimumWidth(0);
    name_->setObjectName("businessBotChatName");
    name_->setTextFormat(Qt::PlainText);
    status_ = new QLabel(this);
    status_->setObjectName("businessBotChatStatus");
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    labels->addWidget(name_);
    labels->addWidget(status_);
    row->addLayout(labels, 1);
    toggle_ = new QPushButton(this);
    toggle_->setObjectName("businessBotChatToggle");
    toggle_->setFixedHeight(30);
    toggle_->setToolTip("Pause or resume this bot's access to this chat.");
    retry_ = new QPushButton("Retry", this);
    retry_->setObjectName("businessBotChatRetry");
    retry_->setFixedHeight(30);
    settings_ = new QToolButton(this);
    settings_->setObjectName("businessBotChatSettings");
    settings_->setFixedSize(36, 36);
    settings_->setIconSize(QSize(24, 24));
    settings_->setAccessibleName("Bot settings");
    row->addWidget(toggle_);
    row->addWidget(retry_);
    row->addWidget(settings_);
    QObject::connect(toggle_, &QPushButton::clicked, this, [this] {
        mutate(snapshot_.paused ? backend::BusinessBotChatAction::Resume : backend::BusinessBotChatAction::Pause);
    });
    QObject::connect(retry_, &QPushButton::clicked, this, [this] {
        setProperty("businessBotChatWriteFailure", false);
        refresh();
    });
    QObject::connect(settings_, &QToolButton::clicked, this, [this] { show_menu(); });
    hide();
}

BusinessBotChatBar::~BusinessBotChatBar() {
    alive_->store(false);
    subscription_.reset();
}

bool BusinessBotChatBar::current(std::uint64_t binding) const {
    return binding == binding_ && provider_ && !conversation_id_.empty()
        && provider_->session_id() == session_ && provider_->user_id() == actor_
        && context_current_ && context_current_();
}

void BusinessBotChatBar::bind(std::shared_ptr<backend::ChatBackend> provider, std::string actor,
    std::string scope, std::string conversation_id, std::uint64_t generation, std::function<bool()> context) {
    const auto session = provider ? provider->session_id() : std::string();
    if (provider_ == provider && actor_ == actor && scope_ == scope && conversation_id_ == conversation_id
        && generation_ == generation && session_ == session) {
        context_current_ = std::move(context);
        render();
        return;
    }
    ++binding_;
    subscription_.reset();
    if (menu_) {
        menu_->close();
    }
    provider_ = std::move(provider);
    actor_ = std::move(actor);
    scope_ = std::move(scope);
    session_ = session;
    conversation_id_ = std::move(conversation_id);
    generation_ = generation;
    context_current_ = std::move(context);
    snapshot_ = {};
    setProperty("businessBotChatWriteFailure", false);
    error_.clear();
    pending_ = false;
    refresh_pending_ = false;
    uncertain_ = false;
    hide();
    if (!current(binding_)) {
        return;
    }
    const QPointer<BusinessBotChatBar> owner(this);
    const auto binding = binding_;
    subscription_ = provider_->subscribe_push([owner, binding](const std::string& type, const std::string&) {
        if (type != "business_bots_changed" && type != "business_bot_chat_changed" && type != "message_deliver") {
            return;
        }
        QMetaObject::invokeMethod(qApp, [owner, binding, type] {
            if (owner && owner->current(binding)
                && (type != "message_deliver" || owner->snapshot_.execution_available)) {
                owner->refresh();
            }
        }, Qt::QueuedConnection);
    });
    refresh();
}

void BusinessBotChatBar::refresh() {
    if (!current(binding_)) {
        hide();
        return;
    }
    if (pending_) {
        refresh_pending_ = true;
        return;
    }
    request();
}

void BusinessBotChatBar::request(const std::optional<backend::BusinessBotChatUpdate>& update) {
    if (!current(binding_) || pending_) {
        return;
    }
    pending_ = true;
    if (update) {
        setProperty("businessBotChatWriteFailure", false);
    }
    render();
    const auto provider = provider_;
    const auto conversation = conversation_id_;
    const auto session = session_;
    const auto actor = actor_;
    const auto binding = binding_;
    const auto bot = snapshot_.bot_id;
    const auto alive = alive_;
    const QPointer<BusinessBotChatBar> owner(this);
    std::thread([owner, provider, conversation, session, actor, binding, bot, alive, update] {
        backend::BusinessBotChat result;
        backend::BusinessBotChat readback;
        if (alive->load() && provider->session_id() == session && provider->user_id() == actor) {
            result = provider->business_bot_chat(conversation, update);
            if (update && !result.ok && alive->load()
                && provider->session_id() == session && provider->user_id() == actor) {
                readback = provider->business_bot_chat(conversation);
            }
        }
        QMetaObject::invokeMethod(qApp, [owner, binding, bot, update,
            result = std::move(result), readback = std::move(readback)] {
            if (!owner || !owner->current(binding)) {
                return;
            }
            owner->pending_ = false;
            if (result.ok) {
                const bool keep_failure = !update && owner->property("businessBotChatWriteFailure").toBool()
                    && owner->snapshot_.bot_id == result.bot_id;
                owner->snapshot_ = result;
                if (!keep_failure) {
                    owner->error_.clear();
                    owner->setProperty("businessBotChatWriteFailure", false);
                }
                owner->uncertain_ = false;
            } else if (update && readback.ok) {
                owner->snapshot_ = readback;
                owner->uncertain_ = false;
                const bool confirmed = readback.bot_id == bot && matches(readback, *update);
                const bool denied = result.error_code == "invalid_input_payload"
                    || result.error_code == "business_bots_conflict"
                    || result.error_code == "conversation_permission_denied"
                    || result.error_code == "conversation_access_denied";
                owner->setProperty("businessBotChatWriteFailure", !confirmed);
                owner->error_ = confirmed ? QString()
                    : readback.bot_id == bot && denied && !result.error_message.empty()
                        ? QString::fromStdString(result.error_message)
                    : "The change could not be confirmed. Current settings were loaded. Please try again.";
            } else {
                owner->uncertain_ = bool(update) || owner->uncertain_;
                if (owner->uncertain_ || owner->error_.isEmpty()
                    || !owner->property("businessBotChatWriteFailure").toBool()) {
                    owner->error_ = owner->uncertain_
                        ? "The change could not be confirmed. Retry to load current settings."
                        : "Bot chat settings could not be loaded. Please retry.";
                }
                const bool unavailable = result.error_code == "unsupported_provider"
                    || result.error_code == "conversation_permission_denied"
                    || result.error_code == "conversation_access_denied";
                if (!update && unavailable && !owner->uncertain_) {
                    owner->error_.clear();
                    owner->snapshot_ = {};
                }
            }
            owner->render();
            if (std::exchange(owner->refresh_pending_, false)) {
                owner->refresh();
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void BusinessBotChatBar::mutate(backend::BusinessBotChatAction action) {
    if (!current(binding_) || pending_ || uncertain_ || !snapshot_.ok
        || (action == backend::BusinessBotChatAction::Remove ? !snapshot_.can_remove : !snapshot_.can_pause)) {
        return;
    }
    request(backend::BusinessBotChatUpdate{snapshot_.configuration_revision, snapshot_.pause_revision, action});
}

void BusinessBotChatBar::render() {
    const auto& theme = design::active_theme();
    const auto& colors = design::native_settings_colors();
    setStyleSheet(QString(
        "QWidget#businessBotChatBar {background:%1;border-bottom:1px solid %2;}"
        "QLabel#businessBotChatName {color:%3;font-size:14px;font-weight:600;}"
        "QLabel#businessBotChatStatus {color:%4;font-size:13px;}"
        "QPushButton {background:%5;color:%1;border:none;border-radius:15px;padding:5px 14px;font-weight:600;}"
        "QPushButton:disabled {background:%2;color:%4;}"
        "QToolButton {background:transparent;border:none;}"
        "QToolButton:hover {background:%6;}")
        .arg(theme.surface, theme.border, colors.body, theme.text_secondary, colors.active_text, theme.hover));
    settings_->setIcon(desktop_assets::native_icon("settings", 24, QColor(colors.header_icon)));
    name_->setText(snapshot_.current_bot ? QString::fromStdString(snapshot_.current_bot->name)
        : snapshot_.bot_id.empty() ? "Chat automation" : "Connected bot");
    name_->setToolTip(name_->text());
    if (!error_.isEmpty()) {
        status_->setText(error_);
    } else if (pending_ && !snapshot_.ok) {
        status_->setText("Loading bot chat settings…");
    } else {
        status_->setText(snapshot_.paused
            ? "Access paused · Bot actions unavailable in this chat"
            : snapshot_.execution_permissions & 2
                ? "Text access and replies · Incoming message required within 24 hours"
            : snapshot_.execution_permissions & 1
                ? "Text access enabled · Replies unavailable in this chat"
            : snapshot_.execution_reconnect_required
                ? "Reconnect this bot in settings to enable text access"
                : "Automated bot actions are not available on this service yet.");
        if (!snapshot_.paused && (snapshot_.execution_permissions & 4)) {
            status_->setText(status_->text() + " · Mark as read enabled");
        }
        if (!snapshot_.paused && (snapshot_.execution_permissions & 8)) {
            status_->setText(status_->text() + " · Can delete this bot's messages");
        }
        if (!snapshot_.paused && (snapshot_.execution_permissions & 16)) {
            status_->setText(status_->text() + " · Can delete received messages");
        }
        QStringList pending_actions;
        if (snapshot_.pending_execution_permissions & 4) {
            pending_actions.push_back("mark as read");
        }
        if (snapshot_.pending_execution_permissions & 8) {
            pending_actions.push_back("deletion of this bot's messages");
        }
        if (snapshot_.pending_execution_permissions & 16) {
            pending_actions.push_back("deletion of received messages");
        }
        if (!pending_actions.isEmpty()) {
            status_->setText(status_->text() + " · Save changed permissions to enable " + pending_actions.join(", "));
        }
    }
    // Pinned history_view_contact_status.cpp: source buttons are Stop / Start.
    toggle_->setText(snapshot_.paused ? "Start" : "Stop");
    toggle_->setVisible(snapshot_.ok && snapshot_.can_pause);
    toggle_->setEnabled(!pending_ && !uncertain_);
    retry_->setVisible(!error_.isEmpty());
    retry_->setEnabled(!pending_);
    settings_->setVisible(snapshot_.ok && !snapshot_.bot_id.empty());
    settings_->setEnabled(!pending_ && !uncertain_);
    setProperty("executionPermissions", snapshot_.execution_permissions);
    setProperty("paused", snapshot_.paused);
    setProperty("requestPending", pending_);
    setProperty("unknownWrite", uncertain_);
    setProperty("conversationId", QString::fromStdString(conversation_id_));
    setProperty("configurationRevision", snapshot_.configuration_revision);
    setProperty("pauseRevision", snapshot_.pause_revision);
    const bool visible = current(binding_) && ((snapshot_.ok && snapshot_.eligible) || !error_.isEmpty());
    setVisible(visible);
}

void BusinessBotChatBar::show_menu() {
    if (!current(binding_) || pending_ || uncertain_ || !snapshot_.ok || menu_) {
        return;
    }
    auto* menu = new QMenu(this);
    menu_ = menu;
    menu->setObjectName("businessBotChatMenu");
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const auto binding = binding_;
    auto* manage = menu->addAction("Manage bot");
    manage->setObjectName("businessBotChatManage");
    QObject::connect(manage, &QAction::triggered, this, [this, binding] {
        if (current(binding) && manage_) {
            manage_();
        }
    });
    auto* remove = menu->addAction(snapshot_.can_pause ? "Remove bot from this chat" : "Revoke access to this chat");
    remove->setObjectName("businessBotChatRemove");
    remove->setEnabled(snapshot_.can_remove);
    QObject::connect(remove, &QAction::triggered, this, [this, binding] {
        if (current(binding)) {
            mutate(backend::BusinessBotChatAction::Remove);
        }
    });
    menu->ensurePolished();
    const auto anchor = settings_->mapToGlobal(QPoint(settings_->width(), settings_->height()));
    menu->popup(anchor - QPoint(menu->sizeHint().width(), 0));
}

} // namespace telegram_like::client::app_desktop
