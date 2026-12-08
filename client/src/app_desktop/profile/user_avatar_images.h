#pragma once

#include "backend/chat_backend.h"

#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QTimer>

#include <cstdint>
#include <memory>
#include <optional>

namespace telegram_like::client::app_desktop {

QImage decode_avatar_image(const backend::AttachmentFetchResult& result);

class UserAvatarImages final : public QObject {
    Q_OBJECT
public:
    explicit UserAvatarImages(QObject* parent = nullptr);
    void set_context(std::shared_ptr<backend::ChatBackend> provider, std::string actor,
                     std::string scope, std::uint64_t generation);
    void set_targets(QSet<QString> targets);
    void invalidate(const QString& user);
    // Untracked users return nullopt; tracked/unconfirmed or retired contexts have no image.
    std::optional<QImage> lookup(const QString& user, const std::shared_ptr<backend::ChatBackend>& provider,
                                 const std::string& actor, const std::string& scope,
                                 std::uint64_t generation) const;
    QHash<QString, QImage> images(const std::shared_ptr<backend::ChatBackend>& provider,
                                const std::string& actor, const std::string& scope,
                                std::uint64_t generation) const;

signals:
    void images_changed();

private:
    struct Entry {
        QString attachment;
        QImage image;
        qint64 checked_ms = -1;
        std::uint64_t revision = 0;
    };
    bool current_context() const;
    bool matches_context(const std::shared_ptr<backend::ChatBackend>& provider, const std::string& actor,
                          const std::string& scope, std::uint64_t generation) const;
    Entry& entry_for(const QString& user);
    void sweep();
    void dispatch_next();
    void prune();

    std::shared_ptr<backend::ChatBackend> provider_;
    std::string actor_, scope_, session_;
    std::uint64_t generation_ = 0, epoch_ = 0, next_revision_ = 0;
    QHash<QString, Entry> entries_;
    QSet<QString> targets_;
    QStringList queue_;
    QElapsedTimer clock_;
    QTimer refresh_;
    bool busy_ = false;
};

} // namespace telegram_like::client::app_desktop
