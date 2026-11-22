#include "native_typing.h"

#include <QElapsedTimer>
#include <QPainter>
#include <algorithm>
#include <cmath>
#include <limits>

namespace telegram_like::client::app_desktop {

bool NativeTypingState::setScope(const NativeTypingScope& scope) {
    if (scoped_ && scope_ == scope) return false;
    scoped_ = true;
    scope_ = scope;
    peers_.clear();
    return true;
}

bool NativeTypingState::applyPulse(const NativeTypingScope& scope, const QString& peer,
                                  const QString& sender, bool typing, qint64 now) {
    if (!scoped_ || scope != scope_ || peer.isEmpty() || sender.isEmpty()
        || sender == scope_.user || now < 0) return false;
    const bool expired = removeExpired(now);
    auto found = peers_.find(peer);
    if (!typing) {
        if (found == peers_.end()) return expired;
        const auto count = found->users.size();
        found->users.removeIf([&](const User& value) { return value.id == sender; });
        const bool changed = found->users.size() != count;
        if (found->users.isEmpty()) peers_.erase(found);
        return expired || changed;
    }
    if (found == peers_.end()) found = peers_.insert(peer, Peer{now, {}});
    const auto until = now > std::numeric_limits<qint64>::max() - kNativeTypingLifetime
        ? std::numeric_limits<qint64>::max() : now + kNativeTypingLifetime;
    for (auto& user : found->users) {
        if (user.id == sender) { user.until = until; return true; }
    }
    found->users.push_back({sender, until});
    return true;
}

bool NativeTypingState::removeExpired(qint64 now) {
    bool changed = false;
    for (auto peer = peers_.begin(); peer != peers_.end();) {
        const auto count = peer->users.size();
        peer->users.removeIf([&](const User& user) { return now >= user.until; });
        changed |= peer->users.size() != count;
        if (peer->users.isEmpty()) peer = peers_.erase(peer);
        else ++peer;
    }
    return changed;
}

QStringList NativeTypingState::users(const QString& peer) const {
    QStringList result;
    const auto found = peers_.constFind(peer);
    if (found != peers_.cend()) for (const auto& user : found->users) result.push_back(user.id);
    return result;
}

qint64 NativeTypingState::startedAt(const QString& peer) const {
    const auto found = peers_.constFind(peer);
    return found == peers_.cend() ? 0 : found->started;
}

qint64 NativeTypingState::nextExpiry() const {
    qint64 result = 0;
    for (const auto& peer : peers_) for (const auto& user : peer.users)
        if (!result || user.until < result) result = user.until;
    return result;
}

qint64 native_typing_now() {
    QElapsedTimer clock;
    clock.start();
    return clock.msecsSinceReference();
}

int native_typing_frame_time(qint64 now, qint64 started, bool disabled) {
    return disabled ? 0 : int(std::max<qint64>(now - started, 0) % kNativeTypingDuration);
}

std::array<NativeTypingDot, 3> native_typing_dots(QPointF origin, int frame) {
    // TypingAnimation::paint and historySendActionTyping* in pinned lib_ui.
    frame = std::max(frame, 0) % kNativeTypingDuration;
    auto position = origin + QPointF(.5, -.5) + QPoint(4, -4);
    std::array<NativeTypingDot, 3> result;
    for (auto& dot : result) {
        auto radius = qreal(16) / 12.;
        if (frame < 640) {
            const auto dt = qreal(frame < 320 ? frame : frame - 320) / 320.;
            const auto t = dt - 1.;
            const auto eased = std::sqrt(1. - t * t);
            radius += frame < 320 ? eased : 1. - eased;
        }
        dot = {position, radius};
        position.rx() += 6;
        frame = (frame + kNativeTypingDuration - 150) % kNativeTypingDuration;
    }
    return result;
}

void paint_native_typing_dots(QPainter& painter, QPoint origin, int frame, QColor ink) {
    painter.save();
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform | QPainter::TextAntialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(ink);
    for (const auto& dot : native_typing_dots(origin, frame))
        painter.drawEllipse(dot.center, dot.radius, dot.radius);
    painter.restore();
}

QString native_typing_label(bool direct, const QStringList& names) {
    if (names.isEmpty()) return {};
    if (direct) return QStringLiteral("typing");
    if (names.size() == 1) return names.front().trimmed().isEmpty()
        ? QStringLiteral("typing") : QStringLiteral("%1 is typing").arg(names.front());
    if (names.size() == 2 && !names[0].trimmed().isEmpty() && !names[1].trimmed().isEmpty())
        return QStringLiteral("%1 and %2 are typing").arg(names[0], names[1]);
    return QStringLiteral("%1 people are typing").arg(names.size());
}

} // namespace telegram_like::client::app_desktop
