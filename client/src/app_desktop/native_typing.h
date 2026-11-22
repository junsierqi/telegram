#pragma once

#include <QColor>
#include <QMap>
#include <QPointF>
#include <QStringList>
#include <array>

class QPainter;

namespace telegram_like::client::app_desktop {

inline constexpr int kNativeTypingLifetime = 6000;
inline constexpr int kNativeTypingDuration = 800;
inline constexpr int kNativeTypingWidth = 22;

struct NativeTypingScope {
    quintptr provider = 0;
    quint64 generation = 0;
    QString account;
    QString user;
    bool operator==(const NativeTypingScope&) const = default;
};

// A frontend action cache. Message history, delivery and peer ordering remain
// owned by the chat store; an action only temporarily replaces status text.
class NativeTypingState {
public:
    bool setScope(const NativeTypingScope& scope);
    bool applyPulse(const NativeTypingScope& scope, const QString& peer,
                    const QString& sender, bool typing, qint64 now);
    bool removeExpired(qint64 now);
    [[nodiscard]] QStringList users(const QString& peer) const;
    [[nodiscard]] qint64 startedAt(const QString& peer) const;
    [[nodiscard]] qint64 nextExpiry() const;
    [[nodiscard]] bool empty() const { return peers_.isEmpty(); }

private:
    struct User { QString id; qint64 until; };
    struct Peer { qint64 started = 0; QList<User> users; };
    bool scoped_ = false;
    NativeTypingScope scope_;
    QMap<QString, Peer> peers_;
};

struct NativeTypingDot { QPointF center; qreal radius; };
[[nodiscard]] qint64 native_typing_now();
[[nodiscard]] int native_typing_frame_time(qint64 now, qint64 started, bool disabled);
[[nodiscard]] std::array<NativeTypingDot, 3> native_typing_dots(QPointF origin, int frame);
void paint_native_typing_dots(QPainter& painter, QPoint origin, int frame, QColor ink);
// Each list entry belongs to one active user; an empty name means unavailable
// display metadata, never an instruction to expose the protocol identity.
[[nodiscard]] QString native_typing_label(bool direct, const QStringList& names);

} // namespace telegram_like::client::app_desktop
