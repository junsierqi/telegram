#include "app_desktop/calls/conference_invitation_summary.h"

#include <QEvent>
#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QStringList>
#include <QVariant>

namespace telegram_like::client::app_desktop {

ConferenceInvitationSummary::ConferenceInvitationSummary(
        const backend::ConferenceCallInvitation& invitation, AvatarProvider avatar, QWidget* parent)
    : QWidget(parent) {
    setObjectName("conferenceInvitationSummary");
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_TranslucentBackground);
    setAutoFillBackground(false);
    setStyleSheet("QWidget#conferenceInvitationSummary { background: transparent; }");
    const auto count = invitation.other_participants.size();
    setProperty("participantCount", static_cast<int>(count));
    if (count < 2) {
        hide();
        return;
    }
    label_ = QStringLiteral("%1 participants").arg(count);
    setAccessibleName(label_);
    QFont text_font("Open Sans");
    text_font.setPixelSize(14);
    setFont(text_font);
    QStringList visible_ids;
    for (const auto& participant : invitation.other_participants) {
        if (count > 3 && participant.user_id == invitation.caller_user_id) {
            continue;
        }
        visible_ids.push_back(QString::fromStdString(participant.user_id));
        avatars_.push_back(avatar(participant.user_id, QString::fromStdString(participant.display_name), 24));
        if (avatars_.size() == 3) {
            break;
        }
    }
    setProperty("visibleParticipantIds", visible_ids);
    const int row_width = 24 + (static_cast<int>(avatars_.size()) - 1) * 10;
    setFixedSize(2 + row_width + 8 + QFontMetrics(font()).horizontalAdvance(label_) + 12, 28);
    parent->installEventFilter(this);
    position();
    show();
}

void ConferenceInvitationSummary::position() {
    // calls_panel.cpp initConferenceInvite and calls.style callBodyLayout.
    const int body_top = -8 + (parentWidget()->height() - 87 + 8 - 284) / 2;
    move((parentWidget()->width() - width()) / 2, body_top + 294);
    raise();
}

bool ConferenceInvitationSummary::eventFilter(QObject* watched, QEvent* event) {
    if (watched == parentWidget() && event->type() == QEvent::Resize) {
        position();
    }
    return QWidget::eventFilter(watched, event);
}

void ConferenceInvitationSummary::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.setPen(Qt::NoPen);
    const QColor background("#2c333d");
    painter.setBrush(background);
    painter.drawRoundedRect(rect(), height() / 2., height() / 2.);
    // The pinned userpics row paints in reverse so the first peer is in front.
    for (int index = static_cast<int>(avatars_.size()) - 1; index >= 0; --index) {
        const QRect bounds(2 + index * 10, 2, 24, 24);
        painter.setPen(QPen(background, 2));
        painter.drawEllipse(bounds.adjusted(-1, -1, 1, 1));
        painter.save();
        QPainterPath clip;
        clip.addEllipse(bounds);
        painter.setClipPath(clip);
        painter.drawPixmap(bounds, avatars_[index]);
        painter.restore();
    }
    const int row_width = 24 + (static_cast<int>(avatars_.size()) - 1) * 10;
    painter.setPen(Qt::white);
    painter.setFont(font());
    painter.drawText(QRect(2 + row_width + 8, 3, width() - row_width - 22, 23),
                     Qt::AlignLeft | Qt::AlignVCenter, label_);
}

} // namespace telegram_like::client::app_desktop
