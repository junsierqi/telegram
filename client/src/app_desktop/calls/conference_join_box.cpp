#include "app_desktop/calls/conference_join_box.h"
#include "app_desktop/desktop_icon_mask.h"

#include <QApplication>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QStringList>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtMath>

#include <algorithm>
#include <thread>

namespace telegram_like::client::app_desktop {
namespace {

QString text(const std::string& value) {
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

QLabel* label(const QString& value, QWidget* parent) {
    auto* result = new QLabel(value, parent);
    result->setTextFormat(Qt::PlainText);
    result->setAlignment(Qt::AlignCenter);
    result->setWordWrap(true);
    return result;
}

QString failure_text(const std::string& code, const std::string& message) {
    if (!message.empty()) {
        return text(message);
    }
    if (code == "call_already_terminal") {
        return QStringLiteral("This call has ended.");
    }
    if (code == "call_participant_denied" || code == "unknown_call") {
        return QStringLiteral("This call link is no longer available.");
    }
    return QStringLiteral("Could not load this call. Try again.");
}

void resize_confirmation(QDialog* dialog) {
    auto* layout = dialog->layout();
    if (!layout) {
        return;
    }
    int width = 364;
    if (!dialog->isWindow() && dialog->parentWidget()) {
        width = std::min(width, std::max(1, dialog->parentWidget()->width() - 20));
    }
    layout->activate();
    const int height = layout->hasHeightForWidth()
        ? layout->totalHeightForWidth(width) : layout->sizeHint().height();
    if (auto* close = dialog->findChild<QToolButton*>("conferenceJoinClose")) {
        close->move(std::max(0, width - 36), 6);
    }
    dialog->resize(width, std::max(1, height));
}

} // namespace

struct ConferenceJoinBox::State {
    bool valid() const {
        return !cancelled && options.provider && options.provider->user_id() == options.actor_user_id
            && options.provider->session_id() == session_id
            && (!options.account_valid || options.account_valid());
    }

    void render() {
        join->setEnabled(!busy && preview.ok && preview.media_available);
        retry->setEnabled(!busy);
        retry->setVisible(!busy && !preview.ok);
        if (!preview.ok) {
            participants->hide();
            faces->hide();
            return;
        }
        auto names = QStringList();
        for (const auto& participant : preview.participants) {
            names.push_back(text(participant.display_name.empty() ? participant.user_id : participant.display_name));
        }
        QString description;
        if (preview.participant_count == 1 && names.size() >= 1) {
            description = QStringLiteral("%1 has already joined.").arg(names[0]);
        } else if (preview.participant_count == 2 && names.size() >= 2) {
            description = QStringLiteral("%1 and %2 have already joined.").arg(names[0], names[1]);
        } else if (preview.participant_count == 3 && names.size() >= 3) {
            description = QStringLiteral("%1, %2 and %3 have already joined.").arg(names[0], names[1], names[2]);
        } else if (preview.participant_count > 3 && names.size() >= 2) {
            description = QStringLiteral("%1, %2 and %3 others have already joined.")
                .arg(names[0], names[1]).arg(preview.participant_count - 2);
        } else if (preview.participant_count > 0) {
            description = QStringLiteral("%1 participants have already joined.").arg(preview.participant_count);
        }
        participants->setText(description);
        participants->setVisible(!description.isEmpty());
        faces->setVisible(!names.empty());
        if (!names.empty()) {
            const int count = static_cast<int>(preview.participants.size());
            const int scale = std::clamp(qCeil(faces->devicePixelRatioF()), 1, 3);
            QPixmap row((36 + (count - 1) * 16) * scale, 36 * scale);
            row.setDevicePixelRatio(scale);
            row.fill(Qt::transparent);
            QPainter painter(&row);
            painter.setRenderHint(QPainter::Antialiasing);
            for (int index = count - 1; index >= 0; --index) {
                const auto& participant = preview.participants[index];
                const auto name = names[index];
                auto avatar = options.avatar ? options.avatar(participant.user_id, name, 36) : QPixmap();
                if (avatar.isNull()) {
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(QColor("#4a9bd5"));
                    painter.drawEllipse(QRect(index * 16, 0, 36, 36));
                    painter.setPen(Qt::white);
                    painter.drawText(QRect(index * 16, 0, 36, 36), Qt::AlignCenter, name.left(1).toUpper());
                } else {
                    painter.drawPixmap(QRect(index * 16, 0, 36, 36), avatar);
                }
                painter.setPen(QPen(options.background, 2));
                painter.setBrush(Qt::NoBrush);
                painter.drawEllipse(QRect(index * 16 + 1, 1, 34, 34));
            }
            painter.end();
            faces->setPixmap(row);
        }
    }

    ConferenceWindowOptions options;
    calls::ConferenceInvitation invitation;
    backend::ConferencePreview preview;
    std::string session_id;
    bool busy = false;
    bool cancelled = false;
    QLabel* status = nullptr;
    QLabel* participants = nullptr;
    QLabel* faces = nullptr;
    QPushButton* join = nullptr;
    QPushButton* retry = nullptr;
    QTimer context;
};

ConferenceJoinBox::ConferenceJoinBox(ConferenceWindowOptions options, calls::ConferenceInvitation invitation,
                                     QWidget* parent)
    : QDialog(parent), state_(std::make_unique<State>()) {
    auto& state = *state_;
    state.options = std::move(options);
    state.invitation = std::move(invitation);
    state.session_id = state.options.provider ? state.options.provider->session_id() : std::string();
    setObjectName("conferenceJoinBox");
    setWindowTitle("Group Call");
    setAttribute(Qt::WA_DeleteOnClose);
    setFixedWidth(364);
    setStyleSheet(QStringLiteral(
        "QDialog#conferenceJoinBox{background:%1;}QLabel{color:%2;background:transparent;}"
        "QPushButton{background:#168acd;color:white;border:0;border-radius:6px;min-height:42px;}"
        "QPushButton:disabled{background:%3;color:%4;}QToolButton{border:0;background:transparent;color:%4;}"
    ).arg(state.options.background.name(), state.options.text.name(), state.options.button_background.name(),
          state.options.muted.name()));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(24, 32, 24, 24);
    root->setSpacing(12);
    auto* close = new QToolButton(this);
    close->setObjectName("conferenceJoinClose");
    close->setAccessibleName("Close");
    close->setText(QString::fromUtf8("×"));
    close->setStyleSheet("font-size:24px;");
    close->setFixedSize(28, 28);
    close->move(328, 6);
    auto* logo = label({}, this);
    logo->setObjectName("conferenceJoinLogo");
    const int scale = std::clamp(qCeil(devicePixelRatioF()), 1, 3);
    const auto suffix = scale == 1 ? QString() : QStringLiteral("@%1x").arg(scale);
    const QImage encoded(QStringLiteral(":/controls/group_call_logo%1.png").arg(suffix));
    const auto mask = desktop_assets::grayscale_icon_coverage(encoded);
    QPixmap icon(64 * scale, 64 * scale);
    icon.setDevicePixelRatio(scale);
    icon.fill(Qt::transparent);
    QPainter painter(&icon);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor("#168acd"));
    painter.drawEllipse(QRect(0, 0, 64, 64));
    if (!mask.isNull()) {
        painter.drawImage(QRect(8, 8, 48, 48), mask);
    }
    painter.end();
    logo->setPixmap(icon);
    root->addWidget(logo);
    auto* title = label("Group Call", this);
    title->setStyleSheet("font-size:20px;font-weight:600;");
    root->addWidget(title);
    root->addWidget(label("You are invited to join a Telegram Call.", this));
    state.faces = label({}, this);
    state.faces->setObjectName("conferenceJoinFaces");
    root->addWidget(state.faces);
    state.participants = label({}, this);
    state.participants->setObjectName("conferenceJoinParticipants");
    root->addWidget(state.participants);
    state.status = label("Loading...", this);
    state.status->setObjectName("conferenceJoinStatus");
    root->addWidget(state.status);
    state.retry = new QPushButton("Retry", this);
    state.retry->setObjectName("conferenceJoinRetry");
    root->addWidget(state.retry);
    root->addSpacing(12);
    state.join = new QPushButton("Join Group Call", this);
    state.join->setObjectName("conferenceJoinSubmit");
    root->addWidget(state.join);
    connect(close, &QToolButton::clicked, this, &QDialog::reject);
    connect(state.retry, &QPushButton::clicked, this, &ConferenceJoinBox::refresh);
    connect(state.join, &QPushButton::clicked, this, &ConferenceJoinBox::join_call);
    connect(this, &QDialog::finished, this, [this] {
        state_->cancelled = true;
        state_->context.stop();
    });
    state.context.setInterval(500);
    connect(&state.context, &QTimer::timeout, this, [this] {
        if (!state_->valid()) {
            reject();
        }
    });
    state.context.start();
    state.faces->hide();
    state.participants->hide();
    refresh();
    resize_confirmation(this);
}

ConferenceJoinBox::~ConferenceJoinBox() = default;

void ConferenceJoinBox::refresh() {
    auto& state = *state_;
    if (!state.valid() || state.busy) {
        return;
    }
    state.busy = true;
    state.preview = {};
    state.status->setText("Loading...");
    state.status->show();
    state.render();
    resize_confirmation(this);
    const auto provider = state.options.provider;
    const auto invitation = state.invitation;
    const QPointer guard(this);
    std::thread([provider, invitation, guard] {
        const auto result = provider->preview_conference(invitation.conference_id, invitation.token);
        QMetaObject::invokeMethod(qApp, [guard, result] {
            if (!guard || !guard->state_->valid()) {
                return;
            }
            auto& state = *guard->state_;
            state.busy = false;
            state.preview = result;
            state.status->setVisible(!result.ok || !result.media_available);
            state.status->setText(result.ok ? QStringLiteral("Calling is unavailable on this server.")
                                           : failure_text(result.error_code, result.error_message));
            state.render();
            resize_confirmation(guard);
        }, Qt::QueuedConnection);
    }).detach();
}

void ConferenceJoinBox::join_call() {
    auto& state = *state_;
    if (!state.valid() || state.busy || !state.preview.ok || !state.preview.media_available) {
        return;
    }
    state.busy = true;
    state.status->hide();
    state.render();
    const auto provider = state.options.provider;
    const auto invitation = state.invitation;
    const auto actor = state.options.actor_user_id;
    const auto session = state.session_id;
    const QPointer guard(this);
    const auto replace = state.options.prepare_call_replacement
        ? state.options.prepare_call_replacement() : std::function<backend::AckResult()>{};
    std::thread([provider, invitation, actor, session, guard, replace] {
        backend::ConferenceResult result;
        const auto replaced = replace ? replace() : backend::AckResult{true, {}, {}};
        if (!replaced.ok) {
            result.error_code = replaced.error_code;
            result.error_message = replaced.error_message;
        } else if (provider->user_id() == actor && provider->session_id() == session) {
            result = provider->join_conference(invitation.conference_id, invitation.token);
        } else {
            result.error_code = "invalid_session";
        }
        QMetaObject::invokeMethod(qApp, [guard, result, provider, actor, session, invitation,
                                       replacement_failed = !replaced.ok, replace] {
            static_cast<void>(replace);
            if (!guard || !guard->state_->valid()) {
                if (result.ok) {
                    std::thread([provider, actor, session, id = result.conference_id,
                                 membership = result.local_membership_id] {
                        if (provider->user_id() == actor && provider->session_id() == session) {
                            static_cast<void>(provider->release_conference_membership(id, membership));
                        }
                    }).detach();
                }
                return;
            }
            auto& state = *guard->state_;
            state.busy = false;
            state.render();
            if (!result.ok) {
                if (!replacement_failed && (result.error_code == "call_participant_denied" || result.error_code == "unknown_call"
                        || result.error_code == "call_already_terminal")) {
                    state.preview.ok = false;
                    state.render();
                }
                state.status->setText(failure_text(result.error_code, result.error_message));
                state.status->show();
                resize_confirmation(guard);
                return;
            }
            const auto callback = guard->joined;
            guard->accept();
            if (callback) {
                callback(result, invitation.token);
            }
        }, Qt::QueuedConnection);
    }).detach();
}

} // namespace telegram_like::client::app_desktop
