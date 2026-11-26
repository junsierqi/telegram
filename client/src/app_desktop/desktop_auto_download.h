#pragma once

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <array>

class QSettings;

namespace telegram_like::client::app_desktop {

enum class NativeAutoDownloadSource { User, Group, Channel };
enum class NativeAutoDownloadType { Photo, Video, Voice, RoundVideo, Music, Gif, File };
enum class NativeAutoDownloadOverride { Default, Always, Never };

// Matches data_auto_download.h's seven stored types. Voice/music are hidden
// in AutoDownloadBox, but their enabled state survives edits to size limits.
struct NativeAutoDownloadRule {
    std::array<qint64,7> limits{};
    qint64 limit(NativeAutoDownloadType type) const;
    void setLimit(NativeAutoDownloadType type,qint64 bytes);
    bool enabled() const;
    qint64 downloadLimit() const;
    qint64 autoplayLimit() const;
};

class NativeAutoDownloadSettings {
public:
    static constexpr qint64 Megabyte=1024*1024;
    static constexpr qint64 MaxLimit=4000*Megabyte;
    NativeAutoDownloadSettings();
    NativeAutoDownloadRule& rule(NativeAutoDownloadSource source);
    const NativeAutoDownloadRule& rule(NativeAutoDownloadSource source) const;
    void setEnabled(NativeAutoDownloadSource source,bool enabled);
    NativeAutoDownloadOverride peerOverride(const QString& peer) const;
    void setPeerOverride(const QString& peer,NativeAutoDownloadOverride value);
    const QHash<QString,NativeAutoDownloadOverride>& overrides() const { return overrides_; }
    bool allows(NativeAutoDownloadSource source,NativeAutoDownloadType type,
                qint64 size,const QString& peer={}) const;
    QJsonObject toJson() const;
    static NativeAutoDownloadSettings fromJson(const QJsonObject& object,bool* valid=nullptr);
    static QString settingsKey(const QString& accountScope);
    static NativeAutoDownloadSettings load(QSettings& settings,const QString& accountScope);
    void save(QSettings& settings,const QString& accountScope) const;
private:
    std::array<NativeAutoDownloadRule,3> rules_;
    QHash<QString,NativeAutoDownloadOverride> overrides_;
};

// export_view_settings::SizeLimitByIndex: 100 source steps, 1..4000 MiB.
qint64 native_auto_download_size_limit(int index);
int native_auto_download_limit_index(qint64 bytes);
NativeAutoDownloadSource native_auto_download_source(const QString& peerKind);

} // namespace telegram_like::client::app_desktop
