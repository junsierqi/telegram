#include "app_desktop/profile/user_avatar_images.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QImageReader>
#include <QPointer>

#include <algorithm>
#include <thread>

namespace telegram_like::client::app_desktop {
namespace {
// A one-second sweep starts active revalidation within five seconds.
constexpr qint64 kRefreshAfterMs = 4000;
constexpr qsizetype kMaximumTargets = 64;
constexpr qsizetype kMaximumEntries = 256;
} // namespace

QImage decode_avatar_image(const backend::AttachmentFetchResult& result) {
    if (!result.ok || !result.mime_type.starts_with("image/") || result.content.empty()
            || result.content.size() > 8 * 1024 * 1024) {
        return {};
    }
    QByteArray bytes(result.content.data(), qsizetype(result.content.size()));
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::ReadOnly)) {
        return {};
    }
    QImageReader reader(&buffer);
    reader.setAutoTransform(true);
    const auto dimensions = reader.size();
    if (!dimensions.isValid() || dimensions.width() > 8192 || dimensions.height() > 8192) {
        return {};
    }
    if (dimensions.width() > 512 || dimensions.height() > 512) {
        reader.setScaledSize(dimensions.scaled(512, 512, Qt::KeepAspectRatio));
    }
    return reader.read();
}

UserAvatarImages::UserAvatarImages(QObject* parent) : QObject(parent) {
    clock_.start();
    refresh_.setInterval(1000);
    connect(&refresh_, &QTimer::timeout, this, &UserAvatarImages::sweep);
}

bool UserAvatarImages::current_context() const {
    return provider_ && !actor_.empty() && !scope_.empty() && !session_.empty()
        && provider_->is_connected() && provider_->user_id() == actor_ && provider_->session_id() == session_;
}

bool UserAvatarImages::matches_context(const std::shared_ptr<backend::ChatBackend>& provider,
                                       const std::string& actor, const std::string& scope,
                                       std::uint64_t generation) const {
    return provider_ == provider && actor_ == actor && scope_ == scope
        && generation_ == generation && current_context();
}

void UserAvatarImages::set_context(std::shared_ptr<backend::ChatBackend> provider, std::string actor,
                                  std::string scope, std::uint64_t generation) {
    const auto session = provider ? provider->session_id() : std::string{};
    if (provider_ == provider && actor_ == actor && scope_ == scope
            && session_ == session && generation_ == generation) {
        return;
    }
    provider_ = std::move(provider);
    actor_ = std::move(actor);
    scope_ = std::move(scope);
    session_ = session;
    generation_ = generation;
    ++epoch_;
    entries_.clear();
    targets_.clear();
    queue_.clear();
    refresh_.stop();
    // An old worker still owns the single physical flight until it completes.
    emit images_changed();
}

UserAvatarImages::Entry& UserAvatarImages::entry_for(const QString& user) {
    auto found = entries_.find(user);
    if (found == entries_.end()) {
        Entry entry;
        entry.revision = ++next_revision_;
        found = entries_.insert(user, std::move(entry));
    }
    return found.value();
}

void UserAvatarImages::set_targets(QSet<QString> targets) {
    targets.remove(QString{});
    if (targets.size() > kMaximumTargets) {
        auto ordered = targets.values();
        std::sort(ordered.begin(), ordered.end());
        targets.clear();
        for (qsizetype index = 0; index < kMaximumTargets; ++index) {
            targets.insert(ordered[index]);
        }
    }
    const bool changed = targets_ != targets;
    const auto previous = targets_;
    targets_ = std::move(targets);
    for (const auto& user : targets_) {
        auto& entry = entry_for(user);
        if (!previous.contains(user) && entry.checked_ms >= 0
                && clock_.elapsed() - entry.checked_ms >= kRefreshAfterMs) {
            entry = Entry{};
            entry.revision = ++next_revision_;
        }
    }
    if (targets_.isEmpty()) {
        refresh_.stop();
        queue_.clear();
    } else if (!refresh_.isActive()) {
        refresh_.start();
    }
    prune();
    if (changed) {
        emit images_changed();
    }
    sweep();
}

std::optional<QImage> UserAvatarImages::lookup(const QString& user,
                                              const std::shared_ptr<backend::ChatBackend>& provider,
                                              const std::string& actor, const std::string& scope,
                                              std::uint64_t generation) const {
    if (!matches_context(provider, actor, scope, generation)) {
        // A retired context must not permit fallback to another component's old pixels.
        return QImage{};
    }
    if (!targets_.contains(user)) {
        return std::nullopt;
    }
    const auto entry = entries_.constFind(user);
    return entry == entries_.cend() ? QImage{} : entry->image;
}

QHash<QString, QImage> UserAvatarImages::images(const std::shared_ptr<backend::ChatBackend>& provider,
                                               const std::string& actor, const std::string& scope,
                                               std::uint64_t generation) const {
    QHash<QString, QImage> result;
    if (matches_context(provider, actor, scope, generation)) {
        for (const auto& user : targets_) {
            const auto entry = entries_.constFind(user);
            if (entry != entries_.cend() && !entry->image.isNull()) {
                result.insert(user, entry->image);
            }
        }
    }
    return result;
}

void UserAvatarImages::invalidate(const QString& user) {
    if (!entries_.contains(user)) {
        return;
    }
    auto& entry = entries_[user];
    const bool had_image = !entry.image.isNull();
    entry = Entry{};
    entry.revision = ++next_revision_;
    if (had_image) {
        emit images_changed();
    }
    sweep();
}

void UserAvatarImages::sweep() {
    if (!current_context()) {
        if (!entries_.isEmpty()) {
            ++epoch_;
            entries_.clear();
            emit images_changed();
        }
        queue_.clear();
        return;
    }
    for (const auto& user : targets_) {
        const auto& entry = entry_for(user);
        if ((entry.checked_ms < 0 || clock_.elapsed() - entry.checked_ms >= kRefreshAfterMs)
                && !queue_.contains(user)) {
            queue_.push_back(user);
        }
    }
    dispatch_next();
}

void UserAvatarImages::prune() {
    while (entries_.size() > kMaximumEntries) {
        auto oldest = entries_.end();
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (!targets_.contains(it.key())
                    && (oldest == entries_.end() || it->checked_ms < oldest->checked_ms)) {
                oldest = it;
            }
        }
        if (oldest == entries_.end()) {
            break;
        }
        entries_.erase(oldest);
    }
}

void UserAvatarImages::dispatch_next() {
    if (busy_ || !current_context()) {
        return;
    }
    while (!queue_.isEmpty()) {
        const auto user = queue_.takeFirst();
        if (!targets_.contains(user)) {
            continue;
        }
        const auto cached = entry_for(user);
        if (cached.checked_ms >= 0 && clock_.elapsed() - cached.checked_ms < kRefreshAfterMs) {
            continue;
        }
        busy_ = true;
        const auto provider = provider_;
        const auto actor = actor_, session = session_;
        const auto epoch = epoch_;
        std::thread([owner = QPointer<UserAvatarImages>(this), provider, actor, session, epoch, user, cached] {
            QString attachment;
            QImage image;
            const auto same_owner = [&] {
                return provider->is_connected() && provider->user_id() == actor && provider->session_id() == session;
            };
            if (same_owner()) {
                const auto metadata = provider->user_avatar(user.toStdString());
                if (metadata.ok && metadata.user_id == user.toStdString() && same_owner()) {
                    attachment = QString::fromStdString(metadata.avatar_attachment_id);
                    if (!attachment.isEmpty()) {
                        if (attachment == cached.attachment && !cached.image.isNull()) {
                            image = cached.image;
                        } else {
                            const auto bytes = provider->fetch_attachment(metadata.avatar_attachment_id);
                            if (bytes.attachment_id == metadata.avatar_attachment_id && same_owner()) {
                                image = decode_avatar_image(bytes);
                            }
                        }
                    }
                }
            }
            QMetaObject::invokeMethod(QCoreApplication::instance(),
                [owner, provider, epoch, user, cached, attachment, image] {
                    if (!owner) {
                        return;
                    }
                    owner->busy_ = false;
                    auto entry = owner->entries_.find(user);
                    if (owner->provider_ == provider && owner->epoch_ == epoch && owner->current_context()
                            && owner->targets_.contains(user) && entry != owner->entries_.end()
                            && entry->revision == cached.revision) {
                        const bool changed = entry->image.cacheKey() != image.cacheKey();
                        entry->attachment = image.isNull() ? QString{} : attachment;
                        entry->image = image;
                        entry->checked_ms = owner->clock_.elapsed();
                        if (changed) {
                            emit owner->images_changed();
                        }
                    }
                    owner->sweep();
                }, Qt::QueuedConnection);
        }).detach();
        return;
    }
}

} // namespace telegram_like::client::app_desktop
