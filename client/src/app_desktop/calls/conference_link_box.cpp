#include "app_desktop/calls/conference_link_box.h"

#include "calls/conference_link.h"

#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <thread>

namespace telegram_like::client::app_desktop {
namespace {
QString text(const std::string& value) {
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}
} // namespace

struct ConferenceLinkBox::State {
    bool valid() const {
        return options.provider && options.provider->user_id() == options.actor_user_id
            && options.provider->session_id() == session_id
            && (!options.account_valid || options.account_valid());
    }

    void render() {
        const auto value = calls::conference_invitation_url({invitation.conference_id, invitation.link_token});
        url = value ? text(*value) : QString();
        field->setText(url);
        copy->setEnabled(!busy && !url.isEmpty());
        share->setEnabled(!busy && !url.isEmpty());
        join->setEnabled(!busy && !url.isEmpty());
        rotate->setEnabled(!busy);
        rotate->setText(url.isEmpty() ? QStringLiteral("Create New Link") : QStringLiteral("Revoke Link"));
        rotate->setVisible(invitation.owner_user_id == options.actor_user_id);
    }

    void show_error(const std::string& code, const std::string& message) {
        error->setText(text(message.empty() ? code : message));
        error->show();
    }

    ConferenceWindowOptions options;
    backend::ConferenceResult invitation;
    std::string session_id;
    QString url;
    bool busy = false;
    bool polling = false;
    int context_ticks = 0;
    QLineEdit* field = nullptr;
    QLabel* error = nullptr;
    QPushButton* copy = nullptr;
    QPushButton* share = nullptr;
    QPushButton* join = nullptr;
    QPushButton* rotate = nullptr;
    QTimer context_timer;
};

ConferenceLinkBox::ConferenceLinkBox(ConferenceWindowOptions options, backend::ConferenceResult invitation,
                                     QWidget* parent)
    : QDialog(parent), state_(std::make_unique<State>()) {
    auto& state = *state_;
    state.options = std::move(options);
    state.invitation = std::move(invitation);
    state.session_id = state.options.provider ? state.options.provider->session_id() : std::string();
    setObjectName("conferenceLinkBox");
    setWindowTitle("Call Link");
    setAttribute(Qt::WA_DeleteOnClose);
    setFixedWidth(420);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(24, 32, 24, 24);
    root->setSpacing(12);
    auto* title = new QLabel("Call Link", this);
    title->setAlignment(Qt::AlignCenter);
    title->setStyleSheet("font-size:20px;font-weight:600;");
    root->addWidget(title);
    auto* about = new QLabel("Anyone with an account can join your call by following the link below.", this);
    about->setWordWrap(true);
    about->setAlignment(Qt::AlignCenter);
    root->addWidget(about);
    root->addSpacing(16);
    state.field = new QLineEdit(this);
    state.field->setObjectName("conferenceLinkValue");
    state.field->setReadOnly(true);
    root->addWidget(state.field);
    state.error = new QLabel(this);
    state.error->setObjectName("conferenceLinkError");
    state.error->setTextFormat(Qt::PlainText);
    state.error->setWordWrap(true);
    state.error->hide();
    root->addWidget(state.error);
    auto* actions = new QHBoxLayout();
    state.copy = new QPushButton("Copy Link", this);
    state.copy->setObjectName("conferenceLinkCopy");
    state.share = new QPushButton("Share Link", this);
    state.share->setObjectName("conferenceLinkShare");
    for (auto* button : {state.copy, state.share}) {
        button->setMinimumHeight(42);
        actions->addWidget(button);
    }
    root->addLayout(actions);
    state.rotate = new QPushButton("Revoke Link", this);
    state.rotate->setObjectName("conferenceLinkRotate");
    root->addWidget(state.rotate);
    auto* separator = new QLabel("or", this);
    separator->setAlignment(Qt::AlignCenter);
    root->addWidget(separator);
    state.join = new QPushButton("Open call", this);
    state.join->setObjectName("conferenceLinkJoin");
    root->addWidget(state.join);
    auto* close = new QPushButton("Close", this);
    root->addWidget(close);
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(state.copy, &QPushButton::clicked, this, [this] {
        if (state_->valid() && !state_->url.isEmpty()) {
            QApplication::clipboard()->setText(state_->url);
        }
    });
    connect(state.rotate, &QPushButton::clicked, this, &ConferenceLinkBox::rotate_link);
    connect(state.join, &QPushButton::clicked, this, &ConferenceLinkBox::join_call);
    connect(state.share, &QPushButton::clicked, this, &ConferenceLinkBox::share_link);
    state.context_timer.setInterval(500);
    connect(&state.context_timer, &QTimer::timeout, this, [this] {
        if (!state_->valid()) {
            reject();
            return;
        }
        if (++state_->context_ticks % 4 || state_->polling || state_->busy || !state_->invitation.ok) {
            return;
        }
        state_->polling = true;
        const auto provider = state_->options.provider;
        const auto id = state_->invitation.conference_id;
        const QPointer guard(this);
        std::thread([provider, id, guard] {
            const auto result = provider->get_conference(id);
            QMetaObject::invokeMethod(qApp, [guard, result] {
                if (!guard || !guard->state_->valid()) {
                    return;
                }
                auto& state = *guard->state_;
                state.polling = false;
                if (result.ok && result.revision > state.invitation.revision) {
                    state.invitation = result;
                    state.render();
                }
                if (result.ok && result.ended) {
                    guard->reject();
                }
            }, Qt::QueuedConnection);
        }).detach();
    });
    state.context_timer.start();
    state.render();
}

ConferenceLinkBox::~ConferenceLinkBox() = default;

void ConferenceLinkBox::rotate_link() {
    auto& state = *state_;
    if (!state.valid() || state.busy || state.invitation.owner_user_id != state.options.actor_user_id) {
        return;
    }
    state.busy = true;
    state.render();
    const auto provider = state.options.provider;
    const auto invitation = state.invitation;
    const QPointer guard(this);
    std::thread([provider, invitation, guard] {
        const auto result = provider->rotate_conference_link(invitation.conference_id, invitation.revision);
        QMetaObject::invokeMethod(qApp, [guard, result] {
            if (!guard || !guard->state_->valid()) {
                return;
            }
            auto& state = *guard->state_;
            state.busy = false;
            if (result.ok) {
                state.invitation = result;
                state.error->hide();
            } else {
                state.show_error(result.error_code, result.error_message);
            }
            state.render();
            if (result.ok) {
                const auto callback = guard->invitation_changed;
                if (callback) {
                    callback(result);
                }
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void ConferenceLinkBox::join_call() {
    auto& state = *state_;
    if (!state.valid() || state.busy || state.url.isEmpty()) {
        return;
    }
    state.busy = true;
    state.render();
    const auto provider = state.options.provider;
    const auto invitation = state.invitation;
    const auto actor = state.options.actor_user_id;
    const auto session = state.session_id;
    const QPointer guard(this);
    const auto replace = state.options.prepare_call_replacement
        ? state.options.prepare_call_replacement() : std::function<backend::AckResult()>{};
    std::thread([provider, invitation, guard, actor, session, replace] {
        backend::ConferenceResult result;
        const auto replaced = replace ? replace() : backend::AckResult{true, {}, {}};
        if (!replaced.ok) {
            result.error_code = replaced.error_code;
            result.error_message = replaced.error_message;
        } else if (provider->user_id() == actor && provider->session_id() == session) {
            result = provider->join_conference(invitation.conference_id, invitation.link_token);
        } else {
            result.error_code = "invalid_session";
        }
        QMetaObject::invokeMethod(qApp, [guard, provider, actor, session, result, replace, token = invitation.link_token] {
            static_cast<void>(replace);
            if (!guard || !guard->state_->valid()) {
                if (result.ok && provider->user_id() == actor && provider->session_id() == session) {
                    const auto id = result.conference_id;
                    const auto membership = result.local_membership_id;
                    std::thread([provider, id, actor, session, membership] {
                        if (provider->user_id() == actor && provider->session_id() == session) {
                            static_cast<void>(provider->release_conference_membership(id, membership));
                        }
                    }).detach();
                }
                return;
            }
            guard->state_->busy = false;
            guard->state_->render();
            if (!result.ok) {
                guard->state_->show_error(result.error_code, result.error_message);
                return;
            }
            const auto callback = guard->joined;
            guard->accept();
            if (callback) {
                callback(result, token);
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void ConferenceLinkBox::share_link() {
    auto& state = *state_;
    if (!state.valid() || state.busy || state.url.isEmpty()) {
        return;
    }
    auto* dialog = new QDialog(this);
    dialog->setObjectName("conferenceLinkShareBox");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle("Share to");
    dialog->setWindowModality(Qt::WindowModal);
    dialog->resize(364, 480);
    auto* layout = new QVBoxLayout(dialog);
    auto* list = new QListWidget(dialog);
    list->setObjectName("conferenceShareChats");
    list->setSelectionMode(QAbstractItemView::MultiSelection);
    layout->addWidget(list);
    auto* error = new QLabel("Loading...", dialog);
    error->setTextFormat(Qt::PlainText);
    error->setWordWrap(true);
    layout->addWidget(error);
    auto* send = new QPushButton("Send", dialog);
    send->setObjectName("conferenceShareSend");
    send->setEnabled(false);
    layout->addWidget(send);
    const auto provider = state.options.provider;
    const auto url = state.url.toStdString();
    const QPointer owner(this);
    const QPointer page(dialog);
    std::thread([provider, owner, page, list, error, send] {
        const auto result = provider->conversation_sync();
        QMetaObject::invokeMethod(qApp, [owner, page, list, error, send, result] {
            if (!owner || !page || !owner->state_->valid()) {
                return;
            }
            if (!result.ok) {
                error->setText(text(result.error_message.empty() ? result.error_code : result.error_message));
                return;
            }
            for (const auto& chat : result.conversations) {
                auto* item = new QListWidgetItem(text(chat.title.empty() ? chat.conversation_id : chat.title), list);
                item->setData(Qt::UserRole, text(chat.conversation_id));
            }
            error->hide();
            send->setEnabled(true);
        }, Qt::QueuedConnection);
    }).detach();
    connect(send, &QPushButton::clicked, dialog, [provider, owner, page, list, error, send, url] {
        if (!owner || !page || !owner->state_->valid() || owner->state_->url.toStdString() != url) {
            return;
        }
        std::vector<std::string> targets;
        for (const auto* item : list->selectedItems()) {
            targets.push_back(item->data(Qt::UserRole).toString().toStdString());
        }
        if (targets.empty()) {
            return;
        }
        send->setEnabled(false);
        const auto sent_callback = owner->message_sent;
        const auto account_valid = owner->state_->options.account_valid;
        const auto actor = owner->state_->options.actor_user_id;
        const auto session = owner->state_->session_id;
        std::thread([provider, owner, page, list, error, send, url, targets, sent_callback, account_valid, actor, session] {
            std::vector<std::string> delivered;
            std::vector<std::pair<std::string, backend::MessageResult>> acknowledgements;
            backend::MessageResult result;
            for (const auto& id : targets) {
                result = provider->send_message(id, url);
                if (!result.ok) {
                    break;
                }
                delivered.push_back(id);
                acknowledgements.emplace_back(id, result);
            }
            QMetaObject::invokeMethod(qApp, [provider, owner, page, list, error, send, delivered, targets, result,
                                             acknowledgements, sent_callback, account_valid, actor, session] {
                if (sent_callback && provider->user_id() == actor && provider->session_id() == session
                        && (!account_valid || account_valid())) {
                    for (const auto& [id, acknowledgement] : acknowledgements) {
                        sent_callback(id, acknowledgement);
                    }
                }
                if (!owner || !page || !owner->state_->valid()) {
                    return;
                }
                for (int row = list->count() - 1; row >= 0; --row) {
                    if (std::find(delivered.begin(), delivered.end(),
                            list->item(row)->data(Qt::UserRole).toString().toStdString()) != delivered.end()) {
                        delete list->takeItem(row);
                    }
                }
                if (delivered.size() == targets.size()) {
                    page->accept();
                } else {
                    error->setText(text(result.error_message.empty() ? result.error_code : result.error_message));
                    error->show();
                    send->setEnabled(true);
                }
            }, Qt::QueuedConnection);
        }).detach();
    });
    dialog->show();
}

} // namespace telegram_like::client::app_desktop
