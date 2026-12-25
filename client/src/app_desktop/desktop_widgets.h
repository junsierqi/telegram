#pragma once
#include "app_desktop/platform/media_devices.h"
#include "app_desktop/emoji/native_gif_panel.h"
#include "app_desktop/emoji/native_sticker_panel.h"
#include <array>
#include <optional>
#include <vector>

#include "app_desktop/desktop_rich_text.h"
#include "emoji/keyword_index.h"
#include "files/prepared_file_content.h"

#include <QPlainTextEdit>
#include <QTextEdit>
#include <QCheckBox>
#include <QRadioButton>
#include <QSlider>
#include <QLineEdit>
#include <QFrame>
#include <QDialog>
#include <QMenu>
#include <QMap>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeySequence>
#include <QVariantMap>
#include <QStringList>
#include <QPointer>
#include <QVector>
#include <QHash>
#include <QByteArray>
#include <QPushButton>
#include <QToolButton>
#include <QIcon>
#include <QColor>
#include <QPixmap>
#include <QImage>
#include <QDate>
#include <QTime>
#include <memory>
#include <atomic>
#include <functional>
#include <optional>

class QPainter;
class QTimer;
class QMimeData;
class QDialog;
class QMainWindow;
class QInputMethodEvent;
class QTabBar;
class QScrollArea;
class QScrollBar;
class QGridLayout;
class QLineEdit;
class QLabel;
class QMenu;
class QVideoFrame;

namespace telegram_like::client::app_desktop {

[[nodiscard]] QImage native_media_spoiler_blur(QImage image);
[[nodiscard]] QImage native_media_spoiler_preview(const QImage& image,QSize preview,qreal dpr);
// 0 while loading,1 ready,-1 failed; PNG decode owns bytes in a pool worker.
[[nodiscard]] int native_media_spoiler_frame_status(qreal dpr);
void paint_native_media_spoiler(QPainter& painter,QRect preview,int frame,qreal dpr);
void paint_native_media_badges(QPainter& painter,QRect preview,bool high_quality,int video_quality,qint64 ttl_seconds);

#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
[[nodiscard]] QImage native_video_frame_image(const QVideoFrame& frame);
#endif

// intro_step.cpp / CrossFadeAnimation: immutable source-scale animation caches.
struct NativeIntroCoverArtwork {
    QPixmap gradient, left, right;
    std::array<QPixmap,4> plane;
};
struct NativeIntroCrossFadePart { QPixmap snapshot; QPoint position; };
struct NativeIntroCrossFadeData {
    QImage full; QVector<int> line_widths; QPoint position; QMargins margin;
    Qt::Alignment alignment=Qt::AlignLeft;
    int line_height=0,line_add_top=0,font_height=0,pixel_ratio=1;
};
NativeIntroCrossFadePart prepare_native_intro_crossfade_part(
    const NativeIntroCrossFadeData& data,int index,int other_line_width);
void paint_native_intro_cover(QPainter& painter,const NativeIntroCoverArtwork& artwork,
    int width,int top,bool arriving_cover);
void paint_native_intro_crossfade(QPainter& painter,const NativeIntroCrossFadePart& was,
    const NativeIntroCrossFadePart& now,QColor background,int pixel_ratio,
    qreal position_ready,qreal alpha_was,qreal alpha_now);
void paint_native_intro_content(QPainter& painter,const QPixmap& snapshot,
    int content_left,int height,qreal alpha,qreal hidden);

// lib_ui SlideAnimation: non-overflow intro snapshots and source easing.
bool paint_native_intro_slide(QPainter& painter,const QPixmap& departing,
    const QPixmap& arriving,QPoint origin,bool back,qreal progress);

// intro_code_input.cpp: source digit geometry, input semantics and animations.
class NativeCodeInput final : public QWidget {
    Q_OBJECT
public:
    explicit NativeCodeInput(QWidget* parent=nullptr);
    ~NativeCodeInput() override;
    void setDigitsCountMax(int count);
    int digitsCountMax() const;
    QString code() const;
    void setCode(QString code);
    void requestCode();
    void clear();
    void showError();
    void refreshNativePalette();
signals:
    void codeCollected(const QString& code);
    void menuCreated(QMenu* menu);
protected:
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void inputMethodEvent(QInputMethodEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void paintEvent(QPaintEvent*) override;
    void hideEvent(QHideEvent* event) override;
private:
    struct Impl;
    std::unique_ptr<Impl> code_;
};

class DesktopModalHost;

// Wallet-specific capability states; the legacy account balance is not a
// cryptocurrency balance and must never be mapped into this window.
enum class NativeWalletState { Unsupported, Unavailable, Unreachable };

class NativeWalletPanel final : public QDialog {
public:
    explicit NativeWalletPanel(QWidget* parent=nullptr);
    ~NativeWalletPanel() override;
    void setState(NativeWalletState state);
    // Explicit isolated sample view. Never supplied by the account balance RPC.
    void setPreviewOverview(const QString& name);
    void setPreviewCurrency(const QString& currency);
    std::function<void(const QString&)> previewCurrencyChanged;
    [[nodiscard]] NativeWalletState state() const { return state_; }
    void refreshNativePalette();
    void showCurrencyPicker();
    void showHowItWorks();
    [[nodiscard]] DesktopModalHost* modalHost() const { return layers_; }
    [[nodiscard]] QString currency() const { return currency_; }
protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
private:
    NativeWalletState state_=NativeWalletState::Unsupported;
    QLabel* statement_=nullptr;
    QWidget* body_=nullptr;
    QPushButton* close_=nullptr;
    QScrollArea* overview_=nullptr;
    std::function<void()> refreshOverview_;
    QPushButton* menu_=nullptr;
    QPointer<QMenu> overflow_;
    DesktopModalHost* layers_=nullptr;
    QString preview_name_,currency_;
    QVector<QPair<QString,QString>> currencies_;
    void showOverflowMenu();
};

struct NativeBoostCounters {
    int level=0,boosts=0,thisLevelBoosts=0,nextLevelBoosts=1,mine=0;
};
struct NativeBoostFeatures {
    QMap<int,int> nameColorsByLevel,linkStylesByLevel,profileColorsByLevel;
    int linkLogoLevel=4,profileIconLevel=7,autotranslateLevel=3,transcribeLevel=0,emojiPackLevel=0,emojiStatusLevel=8,wallpaperLevel=9,wallpapersCount=8,customWallpaperLevel=10,sponsoredLevel=20;
};
struct NativeBoostData {
    QString name;
    NativeBoostCounters counters;
    NativeBoostFeatures features;
    bool group=false,allowMulti=false;
};
// A view model/callback boundary; callers supply service data or isolated samples.
class NativeBoostDialog final : public QDialog {
public:
    explicit NativeBoostDialog(NativeBoostData data,QWidget* parent=nullptr);
    ~NativeBoostDialog() override;
    void setData(NativeBoostData data);
    [[nodiscard]] NativeBoostData data() const;
    void setSubmitHandler(std::function<void()> handler);
    void setBusy(bool busy);
    [[nodiscard]] QPushButton* submitButton() const;
    void refreshNativePalette();
    std::function<bool()> contextValid;
protected:
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};



class VoicePlayback final : public QObject {
    Q_OBJECT
public:
    explicit VoicePlayback(QObject* parent = nullptr);
    ~VoicePlayback() override;
    bool start(QByteArray data, bool preview = false);
    void togglePause();
    void seek(qint64 milliseconds);
    void stop();
    [[nodiscard]] bool playing() const;
    [[nodiscard]] qint64 position() const;
    [[nodiscard]] qint64 duration() const;
    [[nodiscard]] QString error() const;
signals:
    void progressChanged(qint64 position, qint64 duration);
    void stateChanged(bool playing);
    void failed(QString error);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Source SlideWrap: full-size child clipped by a150ms linear height.
class NativeSlideWrap final : public QWidget {
    Q_OBJECT
public:
    explicit NativeSlideWrap(QWidget* content,QWidget* parent=nullptr);
    ~NativeSlideWrap() override;
    void setShown(bool shown,bool animated=true);
    void refreshContentHeight();
    QSize sizeHint() const override;
    std::function<void()> heightChanged;
protected:
    void resizeEvent(QResizeEvent* event) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Shared source650ms grow/200ms fade, preserving overlapping presses.
class NativeRippleAnimation final {
public:
    explicit NativeRippleAnimation(QWidget* owner);
    ~NativeRippleAnimation();
    void start(QPointF origin,const QRectF& mask);
    void stop();
    void clear();
    void paint(QPainter& painter,const QColor& ink) const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct NativeGiftCardData {
    QString title,price;
    QImage artwork;
    bool premium=false,soldOut=false;
};
class NativeGiftCard final : public QAbstractButton {
public:
    explicit NativeGiftCard(NativeGiftCardData data,QWidget* parent=nullptr);
    ~NativeGiftCard() override;
    void setArtwork(QImage image);
    void refreshPalette();
    std::function<void(int)> navigate;
protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void keyReleaseEvent(QKeyEvent*) override;
    void hideEvent(QHideEvent*) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class NativeSettingsRow : public QPushButton {
    Q_OBJECT
    Q_PROPERTY(QString value READ value WRITE setValue)
    Q_PROPERTY(QString label READ label)
    Q_PROPERTY(bool trailingChevron READ trailingChevron WRITE setTrailingChevron)
public:
    explicit NativeSettingsRow(QString label, QString value = {}, QIcon icon = {},
                               QWidget* parent = nullptr);
    [[nodiscard]] QString label() const { return text(); }
    [[nodiscard]] QString value() const { return value_; }
    void setValue(QString value);
    [[nodiscard]] bool trailingChevron() const { return trailing_chevron_; }
    void setTrailingChevron(bool enabled);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void changeEvent(QEvent* event) override;
private:
    QString value_;
    bool trailing_chevron_ = false;
    NativeRippleAnimation ripple_;
};

// Pinned settings_notifications.cpp preview; no notification or capture starts.
class NativeNotificationPreview final : public QWidget {
    Q_OBJECT
public:
    explicit NativeNotificationPreview(bool nameShown=true,bool textShown=true,QWidget* parent=nullptr);
    ~NativeNotificationPreview() override;
    QAbstractButton* nameButton() const;
    QAbstractButton* textButton() const;
    bool nameShown() const;
    bool textShown() const;
    bool artworkValid() const;
    void setView(bool nameShown,bool textShown);
    void setPreviewColors(QColor card,QColor text,QColor wallpaper,bool dark);
    QSize sizeHint() const override;
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override;
signals:
    void viewChanged(bool nameShown,bool textShown);
protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Source48px split row: open details on the left; toggle in the right70px.
class NativeNotificationTypeRow final : public QWidget {
    Q_OBJECT
public:
    NativeNotificationTypeRow(QString title,QIcon icon,QAbstractButton* toggle,QWidget* parent=nullptr);
    ~NativeNotificationTypeRow() override;
    void setDetails(const QString& text);
    QPushButton* detailsButton() const;
    QPushButton* toggleArea() const;
    QAbstractButton* toggleButton() const;
signals:
    void detailsRequested();
    void enabledChanged(bool enabled);
protected:
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class NativeNotificationPosition final : public QWidget {
    Q_OBJECT
public:
    explicit NativeNotificationPosition(QWidget* parent=nullptr);
    ~NativeNotificationPosition() override;
    void setCorner(const QString& corner);
    QString corner() const;
    void setCount(int count,bool animated=true);
    int count() const;
    QRect screenRect() const;
    void setDisplayGeometry(QRect available);
    bool artworkValid() const;
signals:
    void cornerChanged(QString corner);
protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// settingsSlider: five sections,39px,3px bars at5, labels at17,150ms.
class NativeNotificationCountSlider final : public QSlider {
    Q_OBJECT
public:
    explicit NativeNotificationCountSlider(QWidget* parent=nullptr);
    ~NativeNotificationCountSlider() override;
protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
private:
    class Motion;
    std::unique_ptr<Motion> motion_;
};

// ChooseTimeWidget's bounded days/hours/minutes field, including linked edits.
class NativeTimePartInput final : public QLineEdit {
    Q_OBJECT
public:
    NativeTimePartInput(QString singular,QString plural,int maximum,int wheelStep,QWidget* parent=nullptr);
    ~NativeTimePartInput() override;
    int value() const;
    void setAdjacentParts(NativeTimePartInput* previous,NativeTimePartInput* next);
signals:
    void valueChanged(int value);
protected:
    void keyPressEvent(QKeyEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
private:
    void normalizeText();
    void updateMargins();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Source palette values use #rrggbbaa, including transparent ripple colors.
QColor native_theme_color(const QString& key,QColor fallback);

// CalendarBox's single-date view: original364px/48x40cells/34px highlight,
// continuous weeks, source month navigation and bounded month/year jump.
class NativeCalendarView final : public QWidget {
    Q_OBJECT
public:
    NativeCalendarView(QDate month,QDate highlighted,QDate minimum,QDate maximum,QWidget* parent=nullptr,bool exportStyle=false);
    ~NativeCalendarView() override;
    QDate month() const;
    QDate minimum() const;
    QDate maximum() const;
    void showMonth(QDate month);
    QScrollBar* scrollBar() const;
    QWidget* daysWidget() const;
signals:
    void dateChosen(QDate date);
    void monthYearRequested(QDate month);
protected:
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void changeEvent(QEvent* event) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Source TimeInput: bounded linked hour/minute fields, shared underline,
// hour Enter advances, minute Enter submits, minute wheel step10.
class NativeClockInput final : public QWidget {
    Q_OBJECT
public:
    explicit NativeClockInput(QTime initial,QWidget* parent=nullptr);
    ~NativeClockInput() override;
    QTime value() const;
    NativeTimePartInput* hours() const;
    NativeTimePartInput* minutes() const;
    void focusFast();
    void showError();
    bool errorShown() const;
    void refreshNativePalette();
signals:
    void valueChanged(QTime time);
    void submitted();
protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    bool eventFilter(QObject* watched,QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Source color ids and rendering stay independent of backend transport.
struct NativePeerColorChoice {
    QString id;
    QVector<QColor> palette;
    QColor name;
    QColor background;
    QVector<QColor> profileBackground;
    QString label;
};
[[nodiscard]] QVector<NativePeerColorChoice> native_peer_name_colors();

class NativePeerColorRow final : public NativeSettingsRow {
    Q_OBJECT
public:
    explicit NativePeerColorRow(QIcon icon,QWidget* parent=nullptr);
    void setSample(QString name,NativePeerColorChoice nameColor,NativePeerColorChoice profileColor={});
protected:
    void paintEvent(QPaintEvent* event) override;
private:
    QString peer_name_;
    NativePeerColorChoice name_color_,profile_color_;
};

// Interactive profile hero: shared gradient, host-owned avatar/actions/labels.
class NativePeerColorBackground final : public QWidget {
    Q_OBJECT
public:
    explicit NativePeerColorBackground(QWidget* parent=nullptr);
    void setProfileColor(NativePeerColorChoice color);
    void setProfileHeightLimit(int height);
protected:
    void paintEvent(QPaintEvent* event) override;
private:
    NativePeerColorChoice color_;
    int profile_height_limit_=0;
};

class NativePeerColorCover final : public QWidget {
    Q_OBJECT
public:
    explicit NativePeerColorCover(QWidget* parent=nullptr);
    void setIdentity(QPixmap avatar,QString name,QString status);
    void setProfileColor(NativePeerColorChoice color);
protected:
    void paintEvent(QPaintEvent* event) override;
private:
    QPixmap avatar_;
    QString name_,status_;
    NativePeerColorChoice color_;
};

class NativePeerColorTabs final : public QWidget {
    Q_OBJECT
public:
    explicit NativePeerColorTabs(QWidget* parent=nullptr);
    ~NativePeerColorTabs() override;
    [[nodiscard]] int currentIndex() const;
    void setCurrentIndex(int index,bool animated=true);
signals:
    void currentChanged(int index);
protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class NativePeerColorSwatches final : public QWidget {
    Q_OBJECT
public:
    explicit NativePeerColorSwatches(bool profile=false,QWidget* parent=nullptr);
    ~NativePeerColorSwatches() override;
    void setChoices(QVector<NativePeerColorChoice> choices);
    void setCurrentId(QString id);
    [[nodiscard]] QString currentId() const;
signals:
    void chosen(QString id);
protected:
    void resizeEvent(QResizeEvent* event) override;
private:
    void relayout();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class VoiceCapture final : public QObject {
    Q_OBJECT
  public:
    explicit VoiceCapture(QObject* parent = nullptr);
    ~VoiceCapture() override;
    bool start(bool preview = false);
    bool start_level_monitor(bool preview = false);
    bool setPreviewLevel(float level);
    bool failPreviewMonitor(QString error);
    [[nodiscard]] bool active() const;
    [[nodiscard]] QString error() const;
    float takeLevel();
    [[nodiscard]] int elapsedSeconds() const;
    [[nodiscard]] qint64 recorded_duration_ms() const;
    QByteArray stop(bool discard = false);
  signals:
    void errorOccurred(QString error);
    void activeChanged(bool active);

  private:
    bool start_impl(bool preview, bool level_only);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Camera objects never exist in fixture mode. Frames/errors are explicit inputs.
class VideoNoteCapture final : public QObject {
    Q_OBJECT
public:
    explicit VideoNoteCapture(QObject* parent = nullptr);
    ~VideoNoteCapture() override;
    static bool available();
    bool start(bool synthetic);
    void finish(bool send);
    bool active() const;

signals:
    void frameReady(const QImage& frame, int milliseconds, bool canSend);
    void finished(const QByteArray& mp4);
    void errorOccurred(const QString& error);

private:
    void captureFrame();
    void completeRecording();
    struct Recording;
    std::unique_ptr<Recording> recording_;
    QTimer* frames_;
    quint64 revision_ = 0;
};

class NativeCameraPreview final : public QWidget {
    Q_OBJECT
  public:
    explicit NativeCameraPreview(bool preview, QWidget* parent = nullptr);
    ~NativeCameraPreview() override;
    bool start(QByteArray deviceId = {});
    void stop();
    bool active() const;
    QString error() const;
    QByteArray deviceId() const;
    QImage frame() const;
    bool setPreviewFrame(QImage frame);
    bool failPreview(QString error);
    QSize sizeHint() const override;
    bool hasHeightForWidth() const override;
    int heightForWidth(int width) const override;
  signals:
    void activeChanged(bool active);
    void errorOccurred(QString error);
    void frameChanged();

  protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void hideEvent(QHideEvent*) override;

  private:
    void acceptFrame(QImage frame);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class NativeEmojiVariantPicker;
class NativeEmojiSearchBar;

// AddEmojiToggleToField:120ms focus fade, original five-wide cached painting.
bool paint_native_emoji_toggle_fade(QPainter& painter,const QPixmap& cache,QSize size,qreal opacity);
class NativeFieldEmojiToggle final : public QToolButton {
public:
    explicit NativeFieldEmojiToggle(QWidget* parent=nullptr);
    ~NativeFieldEmojiToggle() override;
    void setFocusFadeEnabled(bool enabled);
    void setFieldFocused(bool focused);
protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
private:
    struct Impl;
    std::unique_ptr<Impl> fade_;
    void captureFade();
};

struct NativeQrReactionItem {
    QString key,label,group;
    QImage image;
    bool selectable=true;
};
struct NativeEmojiKeywordResults {
    enum class State {Ready,Loading,Unavailable};
    State state=State::Unavailable;
    QString scope,error;
    unsigned long long revision=0;
    QVector<emoji::KeywordMatch> matches;
    bool operator==(const NativeEmojiKeywordResults&)const=default;
};

class NativeEmojiPanel final : public QFrame {
    Q_OBJECT
public:
    enum class Mode { Full, EmojiOnly, PeerTitle, QrReactions, EmojiStatus };
    enum class FieldPlacement { Automatic, Above };
    explicit NativeEmojiPanel(QWidget* parent = nullptr,Mode mode=Mode::Full);
    ~NativeEmojiPanel() override;
    void setEmbedded(bool embedded);
    // Per-instance source descriptor for embedded Full selectors. Defaults
    // stay0.75/278/640; invalid values or other modes leave state unchanged.
    [[nodiscard]] bool setDesiredHeightValues(qreal ratio,int minimum,int maximum);
    void setDocked(bool docked);
    [[nodiscard]] bool isDocked() const;
    void setPresentationGuard(std::function<bool()> guard);
    void setHoverEnabled(bool enabled);
    void setFieldAnchor(QWidget* anchor,FieldPlacement placement=FieldPlacement::Automatic,bool anchorFades=false);
    [[nodiscard]] bool belongsToFieldOwner(const QWidget* owner) const;
    void hoverAnchorEntered(QPoint globalPosition);
    void hoverAnchorLeft(QPoint globalPosition);
    void hideAnimated();
    [[nodiscard]] bool isHiding() const;
    void setSelectionGuard(std::function<bool()> guard);
    [[nodiscard]] bool selectionContextValid() const;
    void setRecentTokens(QStringList tokens);
    void setRecentTokensProvider(std::function<QStringList()> provider);
    using KeywordSearchProvider=std::function<NativeEmojiKeywordResults(const QString&)>;
    void setKeywordSearchProvider(KeywordSearchProvider);
    void setGifProvider(NativeGifProvider);
    void setStickerProvider(NativeStickerProvider);
    void showAt(const QRect& globalAnchor);
    void showAt(QWidget* anchor);
    void setQrReactions(std::vector<NativeQrReactionItem> items,bool loaded=true,QString error={});
    void setQrPicks(QStringList keys,bool animated=true);
    void setQrColors(QColor foreground);
    std::function<void()> qrEscape;
    std::function<void(QString)> qrReactionChosen;
signals:
    void tokenSelected(QString token);
protected:
    bool eventFilter(QObject* watched,QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void moveEvent(QMoveEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
private:
    struct Embedded;
    struct QrReactions;
    std::unique_ptr<QrReactions> qr_;
    std::unique_ptr<Embedded> embedded_;
    std::function<bool()> selection_guard_;
    std::function<bool()> presentation_guard_;
    [[nodiscard]] bool presentationContextValid() const;
    QWidget* makeEmojiCell(const QString& token,int section,int index,const QVariantMap& preferences);
    void finishSelection(QString token,QString variantBase={});
    void refreshVariantPreferences();
    void updateEmbeddedShadow();
    void startPresentation();
    void finishPresentation();
    void startOpacity(bool hiding);
    void showAtImpl(const QRect& globalAnchor,std::optional<QRect> localAnchor);
    void updateHoverPosition(QPoint globalPosition);
    void scheduleHoverLeave(bool fromAnchor);
    void syncHoverTracking();
    void rebuildGrid();
    void updateTab();
    void layoutEmojiGrid();
    void updateCategoryFromScroll();
    void scrollToCategory(int category);
    const Mode mode_;
    NativeEmojiVariantPicker* variant_picker_=nullptr;
    QPointer<QWidget> tracked_anchor_,tracked_window_;
    bool anchor_update_pending_=false;
    QStringList recent_;
    std::function<QStringList()> recent_provider_;
    int category_ = 1;
    QTabBar* tabs_ = nullptr;
    QScrollArea* scroll_ = nullptr;
    QVector<QWidget*> emoji_cells_,emoji_headers_;
    std::array<int,8> emoji_section_top_{},emoji_section_end_{};
    int emoji_columns_=0;
    bool emoji_layout_active_=false;
    std::array<NativeEmojiSearchBar*,3> searches_{};
    QString emoji_search_query_;
    QVector<QWidget*> emoji_search_cells_;
    KeywordSearchProvider keyword_provider_;
    NativeEmojiKeywordResults keyword_results_;
    QTimer* keyword_timer_=nullptr;
    int emoji_search_selected_=-1;
    void refreshKeywordSearch(bool force=false);
    NativeGifPanel* gifs_ = nullptr;
    NativeStickerPanel* stickers_ = nullptr;
    QLabel* empty_ = nullptr;
    QWidget* categories_ = nullptr;
};

class DesktopCaption final : public QWidget {
    Q_OBJECT
public:
    explicit DesktopCaption(QMainWindow* window, QWidget* parent = nullptr);
    ~DesktopCaption() override;
    QSize sizeHint() const override;
protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
private:
    void toggleMaximized();
    QPointer<QMainWindow> window_;
    QWidget* minimize_ = nullptr;
    QWidget* maximize_ = nullptr;
    QWidget* close_ = nullptr;
    QPoint drag_origin_;
    bool dragging_ = false;
    bool resize_cursor_ = false;
};

class NativeIndicatorMotion;

// Rendering specializations retain Qt's native button state, keyboard,
// accessibility, tristate and radio-group behavior.
class NativeCheckBox final : public QCheckBox {
    Q_OBJECT
public:
    explicit NativeCheckBox(QWidget* parent=nullptr);
    explicit NativeCheckBox(const QString& text,QWidget* parent=nullptr);
    ~NativeCheckBox() override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
protected:
    void paintEvent(QPaintEvent* event) override;
    bool hitButton(const QPoint& position) const override;
private:
    std::unique_ptr<NativeIndicatorMotion> motion_;
};

class NativeRadioButton final : public QRadioButton {
    Q_OBJECT
public:
    explicit NativeRadioButton(QWidget* parent=nullptr);
    explicit NativeRadioButton(const QString& text,QWidget* parent=nullptr);
    ~NativeRadioButton() override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
protected:
    void paintEvent(QPaintEvent* event) override;
    bool hitButton(const QPoint& position) const override;
    void nextCheckState() override;
private:
    std::unique_ptr<NativeIndicatorMotion> motion_;
};

// Source profile-photo preparation and ellipse crop, independent of upload API.
class NativePhotoMenu final : public QMenu {
public:
    explicit NativePhotoMenu(QWidget* parent=nullptr);
    QSize sizeHint() const override;
protected:
    void paintEvent(QPaintEvent*) override;
};

class NativePhotoEditor final : public QWidget {
    Q_OBJECT
public:
    explicit NativePhotoEditor(QImage image,QImage background,QString about={},
        QString confirmText={},bool canApply=true,QWidget* parent=nullptr,bool rectangular=false);
    ~NativePhotoEditor() override;
    [[nodiscard]] static QImage prepareImage(QImage image);
    [[nodiscard]] static QImage prepareMediaImage(QImage image);
    void setRectangularPhotoMode();
    void setCoverCropSize(QSize exactSize);
    void setCropAspectRatio(qreal ratio);
    [[nodiscard]] qreal cropAspectRatio() const;
    void setVideoCropMode(QImage frame,QRectF normalizedCrop={},int rotation=0,bool flipped=false);
    void setVideoPreviewFrame(QImage frame);
    [[nodiscard]] QRectF normalizedVideoCrop() const;
    [[nodiscard]] int videoRotation() const;
    [[nodiscard]] bool videoFlipped() const;
    [[nodiscard]] QImage videoCoverImage() const;
    [[nodiscard]] QImage editedImage() const;
    [[nodiscard]] QRectF visualCrop() const;
    [[nodiscard]] QRectF sourceCrop() const;
    [[nodiscard]] QRectF selectedTextBounds() const;
    [[nodiscard]] QColor brushColor() const;
    [[nodiscard]] int selectedTextStyle() const;
public slots:
    void rotateCounterclockwise();
    void flipHorizontal();
    void setBrushColor(QColor color);
    void setSelectedTextStyle(int style);
    void duplicateSelectedText();
    void deleteSelectedText();
signals:
    void applyRequested(QImage image);
    void cancelRequested();
    void colorEditorRequested(QColor color);
    void textMenuRequested(QPoint globalPosition);
    void geometryChanged();
protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};


// Cached QImage playback. Decoder creation and teardown stay off the UI thread.
class NativeCachedVideoPlayer final {
public:
    struct Callbacks {
        std::function<void(QImage,qint64,qint64)> frame;
        std::function<void(qint64)> position;
        std::function<void(QString)> error;
        std::function<void()> ready;
        std::function<void(qint64)> duration;
        std::function<void()> finished;
        std::function<void(bool)> waiting;
        std::function<void(qreal)> playbackRate;
        std::function<void(qreal)> frameRate;
        std::function<void(bool)> playing;
    };
    NativeCachedVideoPlayer(::telegram_like::client::files::PreparedFileContent content,QString filename,
        QObject* context,Callbacks callbacks,bool loop=true,bool paused=false,
        std::shared_ptr<std::atomic_bool> preview_start_gate={},
        bool enable_audio=false,qreal volume=1.);
    ~NativeCachedVideoPlayer();
    NativeCachedVideoPlayer(const NativeCachedVideoPlayer&)=delete;
    NativeCachedVideoPlayer& operator=(const NativeCachedVideoPlayer&)=delete;
    void setPaused(bool paused);
    void seek(qint64 position);
    void setVolume(qreal volume);
    void setPlaybackRate(qreal rate);
private:
    void start();
    struct State;
    std::shared_ptr<State> state_;
    friend struct NativeCachedVideoRegistry;
};

// Frontend modification description. Encoding/upload consumes it separately.
struct NativeVideoModifications {
    QRectF crop;
    int rotation=0;
    bool flipped=false;
    qint64 from=0,till=0,cover=0;
    int quality=0;
    bool gif=false;
    [[nodiscard]] bool geometryChanged() const;
    [[nodiscard]] bool modified(qint64 duration,bool hasAudio) const;
};

class NativeVideoEditor final : public QWidget {
    Q_OBJECT
public:
    NativeVideoEditor(::telegram_like::client::files::PreparedFileContent content,QString filename,QSize dimensions,
        qint64 duration,bool hasAudio,QImage poster,QImage background,
        NativeVideoModifications initial,QWidget* parent=nullptr);
    ~NativeVideoEditor() override;
    [[nodiscard]] NativeVideoModifications modifications() const;
    [[nodiscard]] QImage coverImage() const;
    [[nodiscard]] bool paused() const;
    [[nodiscard]] qint64 position() const;
    [[nodiscard]] QRectF cropRect() const;
    void setTrim(qint64 from,qint64 till);
    void setCover(qint64 position);
    // Optional deterministic cold-start barrier used only by the local preview.
    void setPreviewCoverStartGate(std::shared_ptr<std::atomic_bool> gate);
    void setQuality(int shorterSide);
    void setGif(bool gif);
    void togglePause();
signals:
    void applyRequested();
    void cancelRequested();
    void coverLoadFailed(QString reason);
protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    bool eventFilter(QObject*,QEvent*) override;
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

enum class NativeFormattingAction { Bold,Italic,Underline,Strikeout,Blockquote,Monospace,Spoiler,Link,Date,Clear,CodeLanguage };

// InputField uses QTextEdit with rich HTML acceptance disabled. Formatting is
// enabled per instance; unrelated editors retain their ordinary plain behavior.
class NativeTaggedTextEdit : public QTextEdit {
    Q_OBJECT
public:
    explicit NativeTaggedTextEdit(QWidget* parent=nullptr);
    ~NativeTaggedTextEdit() override;
    void setFormattingEnabled(bool enabled,bool notes=false);
    void setFormattingTagsSubset(QStringList tags);
    bool formattingEnabled() const;
    void setPrivateMimeFormattingEnabled(bool enabled);
    bool privateMimeFormattingEnabled() const;
    void setPrivateMimeReceptionEnabled(bool enabled);
    NativeRichTextState richState() const;
    // Logical Unicode, including owned emoji and collapsed payloads.
    // document()->toPlainText() remains the physical Qt cursor representation.
    QString toPlainText() const;
    NativeRichTextState selectedRichState() const;
    NativeRichTextState richStateForDocumentRange(int from,int till) const;
    qreal measuredRichTextHeight(qreal textWidth) const;
    void setQuoteObjectsEnabled(bool enabled);
    void setNoNewlines(bool enabled);
    // Negative means unlimited; zero forbids committed input.
    void setMaximumLength(int maximum);
    void setMaximumUnicodeLength(int maximum);
    bool quoteObjectsEnabled() const;
    void toggleQuoteCollapsed(int documentPosition);
    NativeRichTextState appliedRichState() const;
    bool requiresRichSubmission() const;
    void setRichState(const NativeRichTextState& state);
    void setPlainText(const QString& text);
    bool hasFormatting() const;
    quint64 richRevision() const;
    void applyFormatting(NativeFormattingAction action);
    void commitRichLink(int from,int till,NativeRichTextState replacement,const QString& link);
    void commitCodeLanguage(int position,const QString& language);
    void refreshRichPalette();
    // Invalid colors retain the ordinary editor palette; overlays never edit the document.
    void setRichPaletteColors(QColor link,QColor mono);
    void setRichQuoteColor(const QColor& color);
    std::function<bool(const QMimeData*,bool insert)> mimeDataHook;
    std::function<void(QMenu*)> configureFormattingMenu;
    std::function<bool()> formattingContextValid;
    std::function<void(NativeFormattingAction,int from,int till)> formattingEditRequested;
signals:
    void formattingChanged();
public slots:
    void undo();
    void redo();
    void insertPlainText(const QString& text);
protected:
    void contextMenuEvent(QContextMenuEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void changeEvent(QEvent* event) override;
    void inputMethodEvent(QInputMethodEvent* event) override;
    bool canInsertFromMimeData(const QMimeData* source) const override;
    void insertFromMimeData(const QMimeData* source) override;
    QMimeData* createMimeDataFromSelection() const override;
private:
    struct Impl;
    std::unique_ptr<Impl> rich_;
};

// Shared native typography and text-spoiler sheets for read-only previews.
QTextCharFormat native_rich_character_format(const QFont& font,const QString& tags);
int native_text_spoiler_frame_status(qreal dpr);
void paint_native_text_spoiler(QPainter& painter,QRect rect,int frame,qreal dpr,const QColor& color,QPoint origin);

// Compatibility surface used by the desktop controller. Programmatic updates
// do not announce typing activity.
class ComposerField final : public NativeTaggedTextEdit {
    Q_OBJECT
    Q_PROPERTY(bool sendOnEnter READ sendOnEnter WRITE setSendOnEnter)
public:
    explicit ComposerField(QWidget* parent = nullptr);
    [[nodiscard]] QString text() const;
    void setHeightRange(int minimum, int maximum);
    [[nodiscard]] bool sendOnEnter() const { return send_on_enter_; }
    void setSendOnEnter(bool enabled);
    void setSubmitBoth(bool enabled) { submit_both_ = enabled; }
    void setRichState(const NativeRichTextState& state);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

public slots:
    void setText(const QString& text);
    void insert(const QString& text);
    void clear();

signals:
    void textChanged(const QString& text);
    void textEdited(const QString& text);
    void returnPressed();
    void escapePressed();
    void editLastRequested();
    void heightChanged(int height);

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;
    void inputMethodEvent(QInputMethodEvent* event) override;
    bool canInsertFromMimeData(const QMimeData* source) const override;
    void insertFromMimeData(const QMimeData* source) override;

private:
    void updateHeight();
    int minimum_height_ = 36;
    int maximum_height_ = 224;
    int programmatic_depth_ = 0;
    bool preedit_active_ = false;
    bool sizing_ = false;
    bool send_on_enter_ = true;
    bool submit_both_ = false;
};

// A real client-area layer: dialogs remain children, never native modal
// windows. Keeping the central widget enabled preserves controller .click()
// paths while the overlay and focus guard isolate user interaction.
// A dialog with property "layerBackdrop" = true fills the client, stays
// visible behind pushed sheets, and is undimmed when it is the active layer.
// Sheets with a source-defined responsive layout can derive their preferred
// size from the host without changing the geometry policy of ordinary boxes.
class NativeResponsiveDialog : public QDialog {
public:
    using QDialog::QDialog;
    virtual QSize nativeSizeForParent(QSize parentSize) = 0;
};

class DesktopModalHost final : public QWidget {
    Q_OBJECT
public:
    explicit DesktopModalHost(QWidget* window,QWidget* body=nullptr);
    ~DesktopModalHost() override;
    void present(QDialog* dialog, int topMargin = -1, bool allowOverflow = false);
    void present(QDialog* dialog, QSize preferredSize, int topMargin = -1,
                 bool allowOverflow = false);
    int exec(QDialog* dialog, int topMargin = -1, bool allowOverflow = false);
    void syncGeometry();
    // Call before the owning window enters base-class destruction.
    // Idempotently removes global hooks without deleting caller-owned sheets.
    void shutdown();
    [[nodiscard]] QDialog* activeDialog() const;
    [[nodiscard]] bool containsDialog(const QDialog* dialog) const;
    [[nodiscard]] int depth() const;

public slots:
    void dismissTop();
    void dismissAll();

signals:
    void depthChanged(int depth);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    struct Sheet {
        QDialog* identity = nullptr;
        QPointer<QDialog> dialog;
        QPointer<QWidget> focus;
        QSize preferred;
        int top_margin = -1;
        bool allow_overflow = false;
        bool delete_on_close = false;
    };
    void removeDialog(QDialog* dialog);
    void layoutActive();
    void focusActive(bool backward = false);
    void advanceFocus(bool backward);
    bool belongsToActive(const QWidget* widget) const;
    QPointer<QWidget> window_;
    QPointer<QWidget> body_;
    QPointer<QWidget> body_override_;
    QWidget* dimmer_ = nullptr;
    QPointer<QWidget> original_focus_;
    QVector<Sheet> sheets_;
    bool changing_ = false;
    bool laying_out_ = false;
    bool syncing_geometry_ = false;
    bool shutting_down_ = false;
};

void install_native_settings_key_navigation(QScrollArea* scroll,QWidget* content);

struct NativeShortcutEntry {
    QString command,label;
    int section=0;
    QStringList defaults;
};
enum class NativeStoryFeedbackKind {Pin,Unpin,PostProfile,Archive};
class NativeStoryFeedbackToast final : public QWidget {
public:
    NativeStoryFeedbackToast(NativeStoryFeedbackKind,int count,QWidget* parent,QWidget* bounds=nullptr);
    ~NativeStoryFeedbackToast() override;
    void dismissAnimated();
    QString plainText()const;
    QString titleText()const;
    QRect textRect()const;
    QRect iconRect()const;
    int holdDuration()const;
    int iconFrame()const;
    qreal shownLevel()const;
    bool isFadingOut()const;
protected:
    void paintEvent(QPaintEvent*) override;
    void changeEvent(QEvent*) override;
    bool eventFilter(QObject*,QEvent*) override;
private:
    struct Impl;std::unique_ptr<Impl> impl_;
};

enum class NativeStorySelectionAction {Clear,Forward,Delete,PostProfile,Archive,Pin,Unpin};
struct NativeStorySelectionState {
    int count=0;
    bool can_forward=false,can_delete=false,can_manage=false,all_in_profile=false,any_pinned=false;
    bool can_toggle_pin=true;
};
// My Profile uses infoTopBar metrics inside its 56px overlay; standalone layers
// use infoLayerTopBar metrics. Neither changes the cover's height or scroll.
class NativeStorySelectionBar final : public QWidget {
public:
    NativeStorySelectionBar(bool layerStyle,QWidget* parent);
    ~NativeStorySelectionBar() override;
    void setState(NativeStorySelectionState,bool animated=true);
    NativeStorySelectionState state()const;
    QRect actionRect(NativeStorySelectionAction)const;
    std::function<void(NativeStorySelectionAction)> actionTriggered;
protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void changeEvent(QEvent*) override;
    bool eventFilter(QObject*,QEvent*) override;
private:
    struct Impl;std::unique_ptr<Impl> impl_;
};

struct NativeStoryAlbumTab {QString id,title;bool pinned=false;bool operator==(const NativeStoryAlbumTab&)const=default;};
class NativeStoryAlbumTabs final : public QWidget {
public:
    explicit NativeStoryAlbumTabs(QWidget* parent=nullptr);
    ~NativeStoryAlbumTabs() override;
    void setTabs(std::vector<NativeStoryAlbumTab> tabs,QString active={});
    const std::vector<NativeStoryAlbumTab>& tabs()const;
    QRect tabRect(const QString& id)const;
    void setReorderEnabled(bool enabled);
    bool reorderEnabled()const;
    std::function<void(QString)> activated;
    std::function<void(QString,QPoint)> contextMenuRequested;
    std::function<void(QStringList)> reordered;
    std::function<void()> reorderFinished;
protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void contextMenuEvent(QContextMenuEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void hideEvent(QHideEvent*) override;
    void changeEvent(QEvent*) override;
private:
    struct Impl;std::unique_ptr<Impl> impl_;
};
// Source overviewCheck, including inactive border, fill/check wipe and pressed scale.
void paint_native_story_overview_check(QPainter&,QPoint,double progress,bool selecting,double pressed=0.);

// Compact all-read photo strip used by the self Profile Recent Stories row.
class NativeStoryRecentThumbnails final : public QWidget {
public:
    explicit NativeStoryRecentThumbnails(QWidget* parent);
    void setPhotos(std::vector<QImage> photos);
    int count() const { return int(photos_.size()); }
protected:
    bool eventFilter(QObject*,QEvent*) override;
    void paintEvent(QPaintEvent*) override;
private:
    std::vector<QImage> photos_;
    void refreshGeometry();
};

// Device-local shortcut preferences. Shared defaults may deliberately belong to
// several commands; an explicit reassignment temporarily owns that sequence.
class NativeShortcutBindings {
public:
    explicit NativeShortcutBindings(const QJsonArray& entries,const QVariantMap& saved={});
    const QVector<NativeShortcutEntry>& entries() const { return entries_; }
    QStringList keys(const QString& command) const;
    QStringList activeCommands(const QKeySequence& key) const;
    bool overridden(const QString& command,const QString& key) const;
    bool modified() const;
    bool assign(const QString& command,int index,const QKeySequence& key);
    void addEmpty(const QString& command);
    void remove(const QString& command,int index);
    void restore(const QString& command);
    void restoreBinding(const QString& command,int index);
    void reset();
    QVariantMap save() const;
    std::function<void()> changed;
    static QString canonical(const QKeySequence& key);
    static QStringList words(QString text);
    static bool matches(const QStringList& terms,const QStringList& query);
private:
    const NativeShortcutEntry* entry(const QString& command) const;
    QVector<NativeShortcutEntry> entries_;
    QMap<QString,QStringList> values_;
    QMap<QString,QString> owners_;
    void notify();
};

class NativeShortcutsPane final : public QWidget {
public:
    NativeShortcutsPane(std::shared_ptr<NativeShortcutBindings> bindings,const QJsonObject& strings,QWidget* parent=nullptr);
    ~NativeShortcutsPane() override;
    QWidget* searchRow() const;
    QLineEdit* searchField() const;
    void refresh();
    void refreshNativePalette();
    bool recording() const;
    void beginRecording(const QString& command,int index);
    void cancelRecording();
    std::function<void()> resetRequested;
    std::function<void(QWidget*)> scrollTo;
    std::function<void(QMenu*)> configureMenu;
    std::function<QWidget*(QWidget*)> createDivider;
    std::function<void(QMenu*,const QString&,const QString&,std::function<void()>)> addMenuAction;
    // Production uses actual window activation; isolated Qt fixtures supply a
    // deterministic activation predicate without touching the Windows desktop.
    std::function<bool()> recordingAllowed;
protected:
    bool eventFilter(QObject* object,QEvent* event) override;
    void hideEvent(QHideEvent* event) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    void applyFilter();
    void finishRecording(const std::optional<QKeySequence>& key={});
};

} // namespace telegram_like::client::app_desktop
