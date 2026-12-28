#pragma once

// M138: Telegram-style message rendering for the Qt Widgets desktop app.
//
// Replaces the previous QTextBrowser + HTML+CSS approach. Qt's rich-text
// engine doesn't support `float`, `max-width`, `border-radius`, or
// gradients; bubbles painted via QPainter on a QListView delegate get all
// of those for free, plus avatars, reply quotes, forwarded headers,
// reaction chips, pinned markers, and a right-click context menu.
//
// Three classes live in one header so the model/delegate/view stay close:
//
//   BubbleMessageModel — wraps the desktop store's selected conversation;
//                        exposes per-message roles to the delegate.
//   BubbleDelegate     — paints each row as a Telegram bubble with
//                        avatar (peer only) + content sections + footer.
//   BubbleListView     — QListView with the model + delegate already
//                        wired; the host (main.cpp) just calls
//                        setStore(...) + refresh() + setPalette(...) and
//                        listens for messageContextMenuRequested().

#include "app_desktop/desktop_chat_store.h"
#include "app_desktop/desktop_animation_policy.h"
#include "transport/control_plane_client.h"

#include <QAbstractListModel>
#include <QHash>
#include <QImage>
#include <QListView>
#include <QPixmap>
#include <QColor>
#include <QPainterPath>
#include <QStyledItemDelegate>
#include <QVariantAnimation>
#include <QString>
#include <QSet>

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace telegram_like::client::app_desktop {

QString native_schedule_repeat_label(int period);

QString native_call_message_title(const calls::CallMessage& action, bool outgoing);
QString native_call_message_status(qint64 created_at_ms, qint64 duration_ms);

struct NativeGifPreviewInfo {
    int kind=-1; // Unknown=-1, static/non-animation=0, decoded animation=1.
    QSize dimensions;
    bool loaded=false;
};

struct NativeDocumentTransfer {
    qint64 received_bytes = 0, total_bytes = -1;
    bool operator==(const NativeDocumentTransfer&) const = default;
};

class BubbleMessageModel : public QAbstractListModel {
    Q_OBJECT
public:
    enum Roles {
        MessageIdRole = Qt::UserRole + 1,
        UnreadBarRole,
        DateChipRole,
        SampleMetadataRole,
        AttachedPreviousRole,
        AttachedNextRole,
        TailRole,
        AvatarVisibleRole,
        AvatarNameRole,
        ColorSeedRole,
        OutgoingRole,
        SenderRole,
        TextRole,
        CreatedAtMsRole,
        TickRole,            // "pending" | "sent" | "read" | "failed" | "received"
        EditedRole,
        DeletedRole,
        ReplyToRole,         // message_id this is a reply to (empty if none)
        StoryReplyToRole,
        ReplyToTextRole,
        ReplyToColorSeedRole,
        ReplyToSenderRole,     // resolved snippet of the replied message
        ForwardedFromRole,   // "<conv>/<msg>" or "<sender>" string for header
        ReactionsRole,       // reaction_summary string ("+1:2,heart:1")
        PinnedRole,
        FailedRole,
        PendingRole,
        AvatarSeedRole,      // sender_user_id used to pick avatar color
        FocusedRole,         // current search-focused message
        MatchRole,           // matches the active in-chat search query
        AttachmentIdRole,    // attachment_id (if any) — drives M148 lookup
        AttachmentMimeRole,  // mime_type so the delegate can detect images
        FilenameRole,        // file display name for non-image attachments
        SizeBytesRole,       // file size for attachment cards
        BottomViewsRole,     // parsed [meta views=...] count for channel-style info
        BottomRepliesRole,   // parsed [meta replies=...] / comments count
        BottomForwardsRole,  // parsed [meta forwards=...] count
        VoicePlayingRole,
        VoicePositionRole,
        VoiceDurationRole,
        ThumbnailRole,       // QPixmap from M148 cache (null when missing)
        VideoDurationRole,   // Actual decoded duration in ms; -1 when unknown.
        GifKindRole,
        GifActiveRole,
        GifLoadedRole,
        GifErrorRole,
        MediaDimensionsRole,
        ContactProfileRole,
        TextFormattingRole,
        PollMessageRole,
        PollBodyRole,
        ChecklistMessageRole,
        DocumentAvailableRole, // Current device/account/peer projection, never server state.
        AnimatedDocumentRole, // Explicit attributes plus the legacy GIF fallback.
        StickerDocumentRole,
        StickerLoadedRole,
        StickerErrorRole,
        StickerAltRole,
        StickerSetIdRole,
        VoiceDocumentRole,
        MusicDocumentRole,
        VideoNoteDocumentRole,
        CallMessageRole,
        CallKindRole,
        CallOutcomeRole,
        CallDurationRole,
        ScheduleRepeatPeriodRole,
        DocumentDownloadingRole,
        DocumentReceivedBytesRole,
        DocumentTotalBytesRole,
        MediaUnreadRole,
        ContactBodyRole,
        ContactAvatarRole,
        PinServiceRole,
        PinServiceHtmlRole,
        PhotoGroupRole,
        PhotoGroupCaptionIdRole,
        BusinessBotAuthorRole,
    };

    explicit BubbleMessageModel(QObject* parent = nullptr);

    // Pull a fresh snapshot from the store. Re-runs delivery_tick() on
    // every row so the ✓/✓✓ promotion lands without an external nudge.
    // Configure before loading: synthetic sample tags never belong to real messages.
    void setSampleMetadataEnabled(bool enabled) { sample_metadata_enabled_=enabled; }
    void setDateSeparatorsEnabled(bool enabled) { if(date_separators_enabled_!=enabled) { date_separators_enabled_=enabled; conversation_id_.clear(); } }
    void setScheduledMode(bool enabled) { if(scheduled_mode_!=enabled) { scheduled_mode_=enabled; conversation_id_.clear(); unread_anchor_.clear(); } }
    void setData(const DesktopChatStore* store,
                 const std::string& current_user_id);
    void setSearchHighlight(const QString& search_query,
                            const QString& focused_message_id);
    void set_document_availability(QSet<QString> attachments);
    void set_document_transfers(QString peer, QHash<QString, NativeDocumentTransfer> transfers);
    // M148: cache of decoded image thumbnails keyed by attachment_id.
    // Replacing the cache emits dataChanged for every row whose attachment
    // appears in the new map so the delegate repaints with the new image.
    void setVoicePlayback(const QString& id,bool playing,qint64 position,qint64 duration);
    void setSenderNames(const QHash<QString,QString>& names);
    void set_contact_state(const std::string& actor, const std::string& scope,
                           const QSet<QString>& contacts, bool known);
    void set_contact_images(const std::string& actor, const std::string& scope,
                            const QHash<QString, QImage>& images);
    void setThumbnailCache(const QHash<QString, QPixmap>& thumbnails,
                           const QHash<QString,qint64>& videoDurations = {},
                           const QHash<QString,NativeGifPreviewInfo>& gifs = {});

    QModelIndex setGifFrame(const QString& message,const QString& attachment,QPixmap frame,bool active,QString error={});
    void clearGifFrames();
    QModelIndex set_sticker_frame(const QString& message,const QString& attachment,const media::DocumentMedia&,QPixmap,QString error={});

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString messageIdAt(int row) const;
    QStringList member_ids_at(int row) const;
    bool contains_message_at(int row, const QString& id) const;

private:
    QString active_voice_id_;
    bool voice_playing_=false;
    qint64 voice_position_=0;
    QHash<QString,qint64> voice_durations_;
    std::string account_scope_;
    QHash<QString,QString> sender_names_;
    QHash<QString,int> message_rows_;
    QHash<QString, std::size_t> cached_message_rows_;
    bool sample_metadata_enabled_=false,scheduled_mode_=false,date_separators_enabled_=true;
    const DesktopChatStore* store_ {nullptr};
    std::string current_user_id_;
    QSet<QString> contact_ids_;
    QHash<QString, QImage> contact_images_;
    struct ContactPresentation {
        std::string vcard;
        QString phone;
        bool has_details = false;
    };
    QHash<QString, ContactPresentation> contact_presentations_;
    bool contacts_known_ = false;
    std::string conversation_id_;
    std::string unread_anchor_;
    int unread_row_ {-1};
    std::vector<DesktopMessage> messages_;
    QHash<QString, std::vector<DesktopMessage>> photo_groups_;
    QString search_query_;
    QString focused_message_id_;
    QSet<QString> available_documents_;
    QString document_transfer_peer_;
    QHash<QString, NativeDocumentTransfer> document_transfers_;
    QHash<QString, QPixmap> thumbnails_;  // M148
    QHash<QString,qint64> video_durations_;
    QHash<QString,NativeGifPreviewInfo> gif_infos_;
    struct GifFrame {QString attachment;QPixmap frame;bool active=false;QString error;};
    QHash<QString,GifFrame> gif_frames_;
    struct StickerFrame {QString attachment;media::DocumentMedia document;QPixmap image;QString error;};
    QHash<QString,StickerFrame> sticker_frames_;
};


struct BubbleLinkPreview {
    QString siteName;
    QString title;
    QString description;
};

struct BubbleSelectionPalette {
    QColor incoming{"#c2dcf2"},outgoing{"#b7dbdb"},overlay{53,140,212,76};
    QColor border{Qt::white},active{"#4ab44a"},check{Qt::white};
};

class BubbleDelegate : public QStyledItemDelegate {
    Q_OBJECT
public:
    explicit BubbleDelegate(QObject* parent = nullptr);
    void setPalette(const DesktopBubblePalette& palette);
    void setMessageSelection(QSet<QString> ids,QHash<QString,qreal> levels,qreal progress) { selected_ids_=std::move(ids); selected_levels_=std::move(levels); selection_progress_=progress; }
    void setSelectionPalette(BubbleSelectionPalette value) { selection_palette_=std::move(value); }
    void setInteractionRows(int hovered_row, int pressed_row);
    bool helpEvent(QHelpEvent* event,QAbstractItemView* view,
                   const QStyleOptionViewItem& option,const QModelIndex& index) override;
    void clearDocumentTooltip();
    void setPreviewPeerColor(QColor color);
    void setPeerColors(QHash<QString,QColor> colors);
    // UI metadata supplied by the host; no network fetch or message-text tags.
    void setLinkPreviews(QHash<QString,BubbleLinkPreview> previews);
    QRect linkPreviewRect(const QStyleOptionViewItem& option,const QModelIndex& index) const;
    QString pin_service_link(const QStyleOptionViewItem& option, const QModelIndex& index, QPoint point) const;
    QRect conference_link_rect(const QStyleOptionViewItem& option, const QModelIndex& index) const;
    QRect replyRect(const QStyleOptionViewItem& option,const QModelIndex& index) const;
    QVector<QPair<QString,QRect>> reactionRects(const QStyleOptionViewItem& option,const QModelIndex& index) const;
    QRect attachmentCardRect(const QStyleOptionViewItem& option,const QModelIndex& index) const;
    QRect contactCardRect(const QStyleOptionViewItem& option,const QModelIndex& index) const;
    QRect contact_action_rect(const QStyleOptionViewItem& option, const QModelIndex& index, bool adding) const;
    QRect call_card_rect(const QStyleOptionViewItem& option, const QModelIndex& index) const;
    bool revealSpoiler(const QStyleOptionViewItem& option,const QModelIndex& index,QPoint point);
    QRect text_body_rect(const QStyleOptionViewItem& option, const QModelIndex& index) const;
    QString project_link_at(const QStyleOptionViewItem& option, const QModelIndex& index, QPoint point) const;
    QString story_album_link_at(const QStyleOptionViewItem& option, const QModelIndex& index, QPoint point) const;
    void clearRevealedSpoilers() { revealed_spoilers_.clear(); }
    QRect photoRect(const QStyleOptionViewItem& option,const QModelIndex& index) const;
    QString photo_member_at(const QStyleOptionViewItem& option, const QModelIndex& index, QPoint point) const;
    QRect actionButtonRect(const QStyleOptionViewItem& option,
                           const QModelIndex& index) const;

    void paint(QPainter* painter,
               const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option,
                   const QModelIndex& index) const override;

private:
    struct LayoutMetrics {
        QSize bubbleSize;
        int senderHeight = 0;
        int forwardedHeight = 0;
        int replyHeight = 0;
        int pinnedHeight = 0;
        int thumbnailHeight = 0;
        int thumbnailWidth = 0;
        int fileCardHeight = 0;
        int pollCardHeight = 0;
        int pollCardWidth = 0;
        int systemHeight = 0;
        int textHeight = 0;
        int linkPreviewHeight = 0;
        int reactionsHeight = 0;
        int footerHeight = 14;
    };
    LayoutMetrics measure(const QModelIndex& index, int viewportWidth) const;
    int maxBubbleContentWidth(int viewportWidth) const;
    int topPadding(const QStyleOptionViewItem& option,const QModelIndex& index) const;
    void paint_selection_marker(QPainter& painter, const QRect& row, const QRect& bubble,
                                const QModelIndex& index) const;
    QString tickGlyph(const QString& tick) const;
    QString formatTime(qint64 ms) const;

    QSet<QString> selected_ids_;
    QSet<QString> revealed_spoilers_;
    QHash<QString,qreal> selected_levels_;
    qreal selection_progress_=0.;
    BubbleSelectionPalette selection_palette_;
    QHash<QString,QColor> peer_colors_;
    QHash<QString,BubbleLinkPreview> link_previews_;
    QColor preview_peer_color_;
    DesktopBubblePalette palette_;
    int hovered_row_ {-1};
    int pressed_row_ {-1};
};


class BubbleListView : public QListView {
    Q_OBJECT
public:
    explicit BubbleListView(QWidget* parent = nullptr);
    ~BubbleListView() override;

    void setStore(const DesktopChatStore* store, const std::string& current_user_id);
    void setScheduledMode(bool enabled) { if(scheduled_mode_!=enabled) { clearMessageSelection(false); reply_returns_.clear(); scheduled_mode_=enabled; conversation_id_.clear(); model_->setScheduledMode(enabled); } }
    void setSampleMetadataEnabled(bool enabled) { model_->setSampleMetadataEnabled(enabled); }
    bool selectMessage(const QString& id,bool toggle=false);
    bool selectRangeToMessage(const QString& id);
    void clearMessageSelection(bool animated=true);
    QStringList selectedMessageIds() const;
    void setSelectionPalette(BubbleSelectionPalette value) { delegate_->setSelectionPalette(std::move(value)); viewport()->update(); }
    void setBubblePalette(const DesktopBubblePalette& palette);
    void setCornerNavigationEnabled(bool enabled);
    void setComposeStashAvailable(bool available,bool enabled=true);
    void setCustomWallpaper(const QImage& image,bool tiled=false);
    bool focusMessage(const QString& id);
    QString project_link_at(QPoint point) const;
    QString story_album_link_at(QPoint point) const;
    QString business_chat_link_at(QPoint point) const;
    void setEmptyStateText(const QString& text);
    void setBusinessIntro(backend::BusinessIntroFields intro);
    void set_document_availability(QSet<QString> attachments) { model_->set_document_availability(std::move(attachments)); }
    void set_document_transfers(QString peer, QHash<QString, NativeDocumentTransfer> transfers) {
        model_->set_document_transfers(std::move(peer), std::move(transfers));
    }
    void refresh();
    [[nodiscard]] std::pair<QString, bool> bottom_visible_message() const;
    void setSearchHighlight(const QString& query,
                            const QString& focused_message_id);
    void setVoicePlayback(const QString& id,bool playing,qint64 position,qint64 duration);
    void setSenderNames(const QHash<QString,QString>& names);
    void set_contact_state(const std::string& actor, const std::string& scope,
                           const QSet<QString>& contacts, bool known);
    void set_contact_images(const std::string& actor, const std::string& scope,
                            const QHash<QString, QImage>& images);
    QSet<QString> visible_contact_users() const;
    std::vector<std::string> visible_message_mentions(
        const telegram_like::client::chat::Conversation& conversation,
        const std::string& actor, bool notify_pinned) const;
    void setThumbnailCache(const QHash<QString, QPixmap>& thumbnails,
                           const QHash<QString,qint64>& videoDurations = {},
                           const QHash<QString,NativeGifPreviewInfo>& gifs = {});  // M148
    void setGifFrame(const QString& message,const QString& attachment,QPixmap frame,bool active,QString error={});
    void clearGifFrames();
    void set_sticker_frame(const QString& message,const QString& attachment,const media::DocumentMedia&,QPixmap,QString error={});
    QString messageIdAtRow(int row) const;
    QString message_id_at_position(QPoint point) const;

signals:
    void composeStashRequested();
    void composeStashMenuRequested(const QPoint& globalPos);
    void readingPositionChanged();
    void userReadingPositionChanged();
    void messageContextMenuRequested(const QString& message_id, const QPoint& globalPos);
    void messageActivated(const QString& message_id);
    void pinActorProfileRequested(const QString& message_id);
    void conferenceInvitationRequested(const QString& message_id);
    void storyAlbumLinkRequested(const QString& message_id, const QString& url);
    void businessChatLinkRequested(const QString& message_id, const QString& url);
    void messageReactionRequested(const QString& message_id,const QString& token);
    void messageSelectionChanged();
    void voicePlaybackRequested(const QString& message_id,qreal progress);
    void attachmentDownloadRequested(const QString& message_id);
    void attachmentDownloadCancelRequested(const QString& message_id);
    void contactProfileRequested(const QString& message_id);
    void contactAddRequested(const QString& message_id);
    void contactDetailsRequested(const QString& message_id);
    void callRequested(const QString& message_id);
    void pollRequested(const QString& message_id);
    void checklistRequested(const QString& message_id);
    void olderHistoryRequested();
    void replyTargetUnavailable(const QString& message_id);

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void updateCornerNavigation(bool animated=true);
    void positionCornerNavigation();
    void activateCornerNavigation();
    void pruneReplyReturns();
    QString pressed_pin_message_, pressed_pin_link_;
    QPoint pressed_pin_position_;
    QString pressed_album_message_, pressed_album_link_;
    QPoint pressed_album_position_;
    QStringList reply_returns_;
    QWidget* jump_down_=nullptr;
    QWidget* compose_stash_=nullptr;
    bool corner_navigation_enabled_=false;
    void paintTelegramDoodleWallpaper(QPainter& painter, const QRect& rect) const;
    void setInteractionRows(int hovered_row, int pressed_row);
    void animateMessageSelection();
    QSet<QString> selected_ids_;
    QHash<QString,qreal> selection_levels_,selection_from_,selection_to_;
    NativeVariantAnimation* selection_animation_=nullptr;
    qreal selection_progress_=0.,selection_start_=0.,selection_end_=0.;
    QString selection_pressed_id_,selection_anchor_;
    QString reaction_pressed_id_,reaction_pressed_token_;
    QString pressed_invitation_id_;
    QPoint pressed_invitation_position_;
    bool selection_press_consumed_=false;
    qint64 selection_click_ms_=0;
    bool scheduled_mode_=false;
    BubbleMessageModel* model_ {nullptr};
    BubbleDelegate* delegate_ {nullptr};
    DesktopBubblePalette palette_;
    QImage custom_wallpaper_;
    bool wallpaper_tiled_=false;
    NativeVariantAnimation* wallpaper_transition_=nullptr;
    int wallpaper_phase_=0,previous_wallpaper_phase_=0;
    std::string wallpaper_account_scope_;
    QString empty_state_text_ {QStringLiteral("Select a chat to start messaging")};
    backend::BusinessIntroFields business_intro_;
    int hovered_row_ {-1};
    int pressed_row_ {-1};
    const DesktopChatStore* store_ {nullptr};
    std::string current_user_id_,conversation_id_;
    std::string previous_last_message_id_;
    bool restoring_viewport_=false;
    bool follow_bottom_=true;
    QString highlight_query_,focused_message_id_;
    QString navigation_focus_id_;
    quint64 navigation_focus_generation_ = 0;
    quint64 focus_generation_=0;
};

}  // namespace telegram_like::client::app_desktop
