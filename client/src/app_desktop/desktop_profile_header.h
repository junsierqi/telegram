#pragma once

#include <QLabel>
#include <QObject>
#include <QRect>
#include <QImage>
#include <vector>
#include <functional>
#include <memory>
#include <optional>

class QScrollArea;

namespace telegram_like::client::app_desktop {

// Story thumbnails; playback and editing use separate routes.
enum class NativeStoryGridRangePhase {Preview,Commit,Cancel};
class NativeStoriesPhotoGrid final : public QWidget {
public:
    explicit NativeStoriesPhotoGrid(QWidget* parent=nullptr);
    ~NativeStoriesPhotoGrid() override;
    void setDecorations(std::vector<bool> hidden,std::vector<bool> pinned={});
    void setVideoDurations(std::vector<std::optional<qint64>> seconds);
    [[nodiscard]] QString videoDurationText(int index)const;
    [[nodiscard]] QRect videoBadgeRect(int index)const;
    void setSelection(std::vector<bool> selected,bool selecting,bool animated=true);
    bool selected(int index)const;
    bool selecting()const;
    void setPhotos(std::vector<QImage> photos,std::vector<bool> openable={});
    void setPhoto(int index, QImage photo);
    void setSelectionInteractionEnabled(bool);
    std::function<void(int)> photoActivated;
    std::function<void(int,QPoint)> contextMenuRequested;
    std::function<void(int,int,bool,NativeStoryGridRangePhase)> selectionRangeChanged;
    std::function<void()> selectionCancelled;
    [[nodiscard]] int photoCount() const {return int(photos_.size());}
    [[nodiscard]] QRect photoRect(int index) const;
    [[nodiscard]] int heightForWidth(int width) const override;
    [[nodiscard]] QSize sizeHint() const override;
protected:
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void hideEvent(QHideEvent*) override;
private:
    struct Geometry {int columns,cell,width,height,left;};
    [[nodiscard]] static Geometry geometryForWidth(int width);
    void refreshHeight();
    [[nodiscard]] int openableAt(QPoint point) const;
    [[nodiscard]] int photoAt(QPoint point)const;
    void cancelRange();
    std::vector<QImage> photos_;
    std::vector<std::optional<qint64>> video_durations_;
    std::vector<bool> openable_,hidden_,pinned_;
    struct SelectionMotion;std::unique_ptr<SelectionMotion> selection_;
    void setPressed(int index,bool pressed);
    int pressed_=-1;
    bool selection_interaction_=false,range_dragging_=false,range_value_=false;
    int range_to_=-1,focused_=-1;
    QPoint press_position_;
};

// Pinned Stories::MakeMyProfile uses Profile::TopBar::Source::Stories.
namespace profile_header {
inline constexpr int minimumHeight=56,maximumHeight=184;
[[nodiscard]] double progress(int height);
[[nodiscard]] QRect userpicGeometry(int width,int height);
[[nodiscard]] int wheelTarget(int current,int maximum,int delta,int single);
}

// Keep the complete selectable/copyable identity; elide only its unselected paint.
class NativeProfileHeaderLabel final : public QLabel {
public:
    using QLabel::QLabel;
protected:
    void paintEvent(QPaintEvent* event) override;
};

class NativeProfileHeader final : public QObject {
public:
    struct Controls {
        QWidget* cover=nullptr;
        QLabel* avatar=nullptr;
        QLabel* title=nullptr;
        QLabel* status=nullptr;
        QWidget* back=nullptr;
        QWidget* edit=nullptr;
        QWidget* close=nullptr;
    };
    NativeProfileHeader(QScrollArea* scroll,Controls controls,
        std::function<void(int)> overlayTop,QObject* parent);
    ~NativeProfileHeader() override;
    void refresh();
protected:
    bool eventFilter(QObject* watched,QEvent* event) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace telegram_like::client::app_desktop
