#include "app_desktop/downloads/native_downloads_pane.h"
#include "app_desktop/desktop_assets.h"
#include "text/search_words.h"
#include <QAbstractButton>
#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QCache>
#include <QFileInfo>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QImageReader>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMouseEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QSet>
#include <QStackedLayout>
#include <QStyledItemDelegate>
#include <QTextDocument>
#include <QVBoxLayout>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
constexpr int row_height = 77;
QString download_progress_text(const downloads::DownloadTask& task) {
    if (task.total_bytes < 0) {
        return "Downloading...";
    }
    if (task.total_bytes >= 1024 * 1024) {
        const auto tenths = [](qint64 value) {
            constexpr qint64 unit = 1024 * 1024;
            return QString::number(value / unit) + '.' + QString::number((value % unit) * 10 / unit);
        };
        return tenths(task.received_bytes) + " / " + tenths(task.total_bytes) + " MB";
    }
    if (task.total_bytes >= 1024) {
        return QString::number(task.received_bytes / 1024) + " / "
            + QString::number(task.total_bytes / 1024) + " KB";
    }
    return QString::number(task.received_bytes) + " / " + QString::number(task.total_bytes) + " B";
}
class EmptyDownloads final : public QWidget {
public:
    NativeDownloadsPane::ColorResolver color;
    bool search = false;
    explicit EmptyDownloads(QWidget* parent) : QWidget(parent) {
        setObjectName("downloadHistoryEmpty");
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        const auto ink = color("windowSubTextFg", QColor("#999999"));
        const int scale = std::clamp(int(std::ceil(devicePixelRatioF())), 1, 3);
        const auto suffix = scale == 1 ? QString() : QString("@%1x").arg(scale);
        const auto mask =
            desktop_assets::native_grayscale_mask(QImage(":/downloads/icons/info_empty" + suffix + ".png"), ink);
        if (!mask.isNull()) {
            const QSize size = mask.size() / scale;
            p.drawImage(
                QRect(QPoint((width() - size.width()) / 2, std::max(8, height() / 3 - size.height() / 2)), size), mask);
        }
        QFont font("Open Sans");
        font.setPixelSize(14);
        p.setFont(font);
        p.setPen(ink);
        p.drawText(QRect(20, std::max(90, height() / 3 + 80), std::max(1, width() - 40), 60),
                   Qt::AlignHCenter | Qt::TextWordWrap, search ? "No files found" : "No files here yet");
    }
};
} // namespace
struct NativeDownloadsPane::Impl {
    NativeDownloadsPane* owner = nullptr;
    ColorResolver color;
    QVector<NativeDownloadRow> rows;
    QVector<downloads::DownloadTask> tasks;
    QTimer* busyTimer = nullptr;
    int busyPhase = 0;
    QSet<QString> selected;
    QListWidget* list = nullptr;
    QLabel *title = nullptr, *error = nullptr;
    QLineEdit* search = nullptr;
    EmptyDownloads* empty = nullptr;
    QStackedLayout* stack = nullptr;
    QAbstractButton *close = nullptr, *searchButton = nullptr, *more = nullptr, *clear = nullptr, *remove = nullptr,
                    *forward = nullptr;
    QString anchor;
    bool styling = false, searching = false;
    QPoint mouse_point;
    Qt::KeyboardModifiers mouse_modifiers = Qt::NoModifier;
    QCache<QString, QImage> thumbnails{4096};
    bool valid() const {
        return !owner->contextValid || owner->contextValid();
    }
    std::optional<NativeDownloadRow> row(const QString& id) const {
        for (const auto& value : rows) {
            if (value.file.id == id) {
                return value;
            }
        }
        return {};
    }
    std::optional<downloads::DownloadTask> task(const QString& id) const {
        for (const auto& value : tasks) {
            if (value.id == id && !value.cancelled) {
                return value;
            }
        }
        return {};
    }
    QStringList selection() const {
        QStringList result;
        for (const auto& value : rows) {
            if (selected.contains(value.file.id)) {
                result << value.file.id;
            }
        }
        return result;
    }
    void header() {
        const bool selecting = !selected.isEmpty();
        clear->setVisible(selecting);
        remove->setVisible(selecting);
        close->setVisible(!selecting);
        searchButton->setVisible(!selecting && !searching);
        more->setVisible(!selecting);
        search->setVisible(!selecting && searching);
        title->setVisible(selecting || !searching);
        title->setText(selecting ? QString("%1 selected").arg(selected.size()) : QStringLiteral("Downloads"));
        forward->setVisible(selecting && std::all_of(rows.begin(), rows.end(), [&](const auto& value) {
                                return !selected.contains(value.file.id) || value.can_forward;
                            }));
        list->viewport()->update();
    }
    void rebuild() {
        const auto previous = list->currentItem() ? list->currentItem()->data(Qt::UserRole).toString() : QString();
        const auto scroll = list->verticalScrollBar()->value();
        list->clear();
        const auto words = text::search_words(search->text());
        int visibleTasks = 0;
        for (const auto& value : tasks) {
            if (!value.cancelled && text::matches_word_prefixes(text::search_words(value.name), words)) {
                auto* item = new QListWidgetItem(list);
                item->setData(Qt::UserRole, value.id);
                item->setData(Qt::UserRole + 1, true);
                item->setData(Qt::AccessibleTextRole, value.name + " Downloading");
                item->setSizeHint(QSize(1, row_height));
                const auto progress = download_progress_text(value);
                item->setToolTip(value.name + "\n" + progress);
                item->setData(Qt::AccessibleDescriptionRole, progress);
                if (value.id == previous) {
                    list->setCurrentItem(item);
                }
                ++visibleTasks;
            }
        }
        for (const auto& value : rows) {
            if (text::matches_word_prefixes(value.file.search_terms, words)) {
                auto* item = new QListWidgetItem(list);
                item->setData(Qt::UserRole, value.file.id);
                item->setSizeHint(QSize(1, row_height));
                item->setToolTip(Qt::convertFromPlainText(value.file.name + '\n' +
                                                          QDir::toNativeSeparators(value.file.latest.path)));
                if (value.file.id == previous) {
                    list->setCurrentItem(item);
                }
            }
        }
        if (!list->currentItem() && list->count()) {
            list->setCurrentRow(0);
        }
        list->verticalScrollBar()->setValue(scroll);
        empty->search = !words.isEmpty();
        empty->update();
        stack->setCurrentWidget(list->count() ? static_cast<QWidget*>(list) : empty);
        header();
        owner->setProperty("downloadTaskVisibleCount", visibleTasks);
        owner->setProperty("downloadHistoryVisibleCount", list->count() - visibleTasks);
        owner->setProperty("downloadHistorySelectionCount", selected.size());
    }
    void toggle(const QString& id, bool ranged = false) {
        if (!row(id)) {
            return;
        }
        if (ranged && !anchor.isEmpty()) {
            int a = -1, b = -1;
            for (int i = 0; i < list->count(); ++i) {
                const auto current = list->item(i)->data(Qt::UserRole).toString();
                if (current == anchor) {
                    a = i;
                }
                if (current == id) {
                    b = i;
                }
            }
            if (a >= 0 && b >= 0) {
                for (int i = std::min(a, b); i <= std::max(a, b) && selected.size() < 100; ++i) {
                    const auto id = list->item(i)->data(Qt::UserRole).toString();
                    if (!list->item(i)->data(Qt::UserRole + 1).toBool() && row(id)) {
                        selected.insert(id);
                    }
                }
            }
        } else if (selected.contains(id)) {
            selected.remove(id);
        } else if (selected.size() < 100) {
            selected.insert(id);
        }
        anchor = id;
        header();
        owner->setProperty("downloadHistorySelectionCount", selected.size());
    }
    void style() {
        if (styling || !title || !list || !empty) {
            return;
        }
        styling = true;
        const auto css =
            QString("QWidget#downloadsManagerPane {background:%1;} QListWidget#downloadHistoryList "
                    "{border:0;background:transparent;outline:0;} QLineEdit#downloadHistorySearch "
                    "{border:0;background:transparent;color:%2;font-family:'Open Sans';font-size:14px;padding:0 12px;} "
                    "QLabel#downloadHistoryError {color:%3;font-size:13px;padding:8px 16px;}")
                .arg(color("windowBg", Qt::white).name(), color("windowFg", QColor("#222222")).name(),
                     color("windowActiveTextFg", QColor("#168acd")).name());
        if (owner->styleSheet() != css) {
            owner->setStyleSheet(css);
        }
        QPalette palette = title->palette();
        palette.setColor(QPalette::WindowText, color("windowFg", QColor("#222222")));
        title->setPalette(palette);
        styling = false;
        list->viewport()->update();
        empty->update();
    }
    QImage thumbnail(const downloads::DownloadHistoryRow& value) {
        if (!value.available || !value.usable || !value.latest.details.mime_type.startsWith("image/")) {
            return {};
        }
        const auto key = value.usable->path + '|' + QString::number(value.usable->modified_ms) + '|' +
                         QString::number(value.usable->size);
        if (const auto cached = thumbnails.object(key)) {
            return *cached;
        }
        QImageReader reader(value.usable->path);
        const auto size = reader.size();
        QImage image;
        if (size.isValid() && qint64(size.width()) * size.height() <= 2560LL * 2560) {
            reader.setAutoTransform(true);
            reader.setScaledSize(size.scaled(70, 70, Qt::KeepAspectRatioByExpanding));
            image = reader.read();
        }
        const auto cost = std::max(1, int(image.sizeInBytes() / 1024));
        thumbnails.insert(key, new QImage(image), cost);
        return image;
    }
    void paintTask(QPainter* painter, const QStyleOptionViewItem& option, const downloads::DownloadTask& task) const {
        auto& p = *painter;
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        p.setClipRect(option.rect);
        p.translate(option.rect.topLeft());
        if (option.state & QStyle::State_MouseOver) {
            p.fillRect(QRect(0, 0, option.rect.width(), row_height), color("windowBgOver", QColor("#f1f1f1")));
        }
        const QRect thumb(16, 4, 70, 70);
        p.setPen(Qt::NoPen);
        p.setBrush(color("filesBlue", QColor("#5b9bcb")));
        p.drawRoundedRect(thumb, 4, 4);
        p.setBrush(QColor(0, 0, 0, 35));
        p.drawEllipse(QRect(31, 19, 40, 40));
        desktop_assets::application_grayscale_icon(":/downloads/icons/file_cancel", Qt::white)
            .paint(&p, QRect(35, 23, 32, 32));
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(Qt::white, 1.6, Qt::SolidLine, Qt::RoundCap));
        if (task.total_bytes >= 0) {
            const auto fraction = task.total_bytes > 0
                ? double(task.received_bytes) / double(task.total_bytes) : 1.0;
            p.drawArc(QRect(32, 20, 38, 38), 90 * 16, -int(360 * 16 * std::clamp(fraction, 0.0, 1.0)));
        } else {
            p.drawArc(QRect(32, 20, 38, 38), busyPhase * 16, 100 * 16);
        }
        const int x = 102, w = std::max(1, option.rect.width() - x - 16);
        p.setPen(color("linksBorderFg", QColor("#eeeeee")));
        p.drawLine(x, 0, option.rect.width(), 0);
        QFont font("Open Sans");
        font.setPixelSize(13);
        font.setWeight(QFont::DemiBold);
        p.setFont(font);
        p.setPen(color("windowFg", QColor("#222222")));
        p.drawText(QRect(x, 7, w, 20), Qt::AlignLeft | Qt::AlignVCenter,
                   QFontMetrics(font).elidedText(task.name, Qt::ElideMiddle, w));
        font.setWeight(QFont::Normal);
        p.setFont(font);
        p.setPen(color("mediaInFg", QColor("#999999")));
        const auto progress = download_progress_text(task);
        p.drawText(QRect(x, 25, w, 20), Qt::AlignLeft | Qt::AlignVCenter, progress);
        if (task.started_ms > 0) {
            p.drawText(QRect(x, 49, w, 20), Qt::AlignLeft | Qt::AlignVCenter,
                       QLocale(QLocale::English)
                           .toString(QDateTime::fromMSecsSinceEpoch(task.started_ms), "d MMM yyyy, HH:mm"));
        }
        p.restore();
    }
    class Delegate final : public QStyledItemDelegate {
        Impl* state;

    public:
        explicit Delegate(Impl* value) : QStyledItemDelegate(value->list), state(value) {}
        QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override {
            return {1, row_height};
        }
        void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
            if (index.data(Qt::UserRole + 1).toBool()) {
                if (const auto task = state->task(index.data(Qt::UserRole).toString())) {
                    state->paintTask(painter, option, *task);
                }
                return;
            }
            const auto row = state->row(index.data(Qt::UserRole).toString());
            if (!row) {
                return;
            }
            auto& p = *painter;
            p.save();
            p.setRenderHint(QPainter::Antialiasing);
            p.setClipRect(option.rect);
            p.translate(option.rect.topLeft());
            const auto& value = row->file;
            const bool selected = state->selected.contains(value.id);
            const auto ink = state->color("windowFg", QColor("#222222"));
            const auto muted = state->color("mediaInFg", QColor("#999999"));
            if (option.state & QStyle::State_MouseOver) {
                p.fillRect(QRect(0, 0, option.rect.width(), row_height),
                           state->color("windowBgOver", QColor("#f1f1f1")));
            }
            const QRect thumb(16, 4, 70, 70);
            const auto image = state->thumbnail(value);
            QPainterPath clip;
            clip.addRoundedRect(thumb, 4, 4);
            p.save();
            p.setClipPath(clip);
            if (!image.isNull()) {
                const auto scaled =
                    image.scaled(thumb.size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
                p.drawImage(QPoint(thumb.x() + (70 - scaled.width()) / 2, thumb.y() + (70 - scaled.height()) / 2),
                            scaled);
            } else {
                p.fillRect(thumb, state->color("filesBlue", QColor("#5b9bcb")));
                p.setPen(Qt::white);
                QFont ext("Open Sans");
                ext.setPixelSize(16);
                p.setFont(ext);
                const auto suffix = QFileInfo(value.latest.path).suffix().toLower();
                p.drawText(thumb, Qt::AlignCenter, suffix.isEmpty() ? QStringLiteral("FILE") : suffix.left(8));
            }
            if (!value.available) {
                p.setBrush(QColor(0, 0, 0, 90));
                p.setPen(Qt::NoPen);
                p.drawEllipse(QRect(33, 21, 36, 36));
                desktop_assets::native_icon("menu_download", 24, Qt::white).paint(&p, QRect(39, 27, 24, 24));
            }
            p.restore();
            if (selected) {
                p.fillPath(clip, QColor(0, 0, 0, 40));
                p.setPen(Qt::NoPen);
                p.setBrush(state->color("windowBgActive", QColor("#168acd")));
                p.drawEllipse(QRect(68, 56, 20, 20));
                p.setPen(QPen(Qt::white, 2));
                p.drawLine(73, 66, 77, 70);
                p.drawLine(77, 70, 84, 62);
            }
            const int x = 102, w = std::max(1, option.rect.width() - x - 16);
            p.setPen(state->color("linksBorderFg", QColor("#eeeeee")));
            p.drawLine(x, 0, option.rect.width(), 0);
            QFont name("Open Sans");
            name.setPixelSize(13);
            name.setWeight(QFont::DemiBold);
            p.setFont(name);
            p.setPen(ink);
            p.drawText(QRect(x, 7, w, 20), Qt::AlignLeft | Qt::AlignVCenter,
                       QFontMetrics(name).elidedText(value.name, Qt::ElideMiddle, w));
            QFont font("Open Sans");
            font.setPixelSize(13);
            p.setFont(font);
            p.setPen(muted);
            p.drawText(QRect(x, 25, w, 20), Qt::AlignLeft | Qt::AlignVCenter,
                       QLocale(QLocale::English).formattedDataSize(value.latest.size));
            if (value.latest.details.started_ms > 0) {
                const auto date = QDateTime::fromMSecsSinceEpoch(value.latest.details.started_ms);
                if (date.isValid()) {
                    p.drawText(QRect(x, 49, w, 20), Qt::AlignLeft | Qt::AlignVCenter,
                               QLocale(QLocale::English).toString(date, "d MMM yyyy, HH:mm"));
                }
            }
            p.restore();
        }
    };
};

NativeDownloadsPane::NativeDownloadsPane(HeaderFactory factory, ColorResolver color, QWidget* parent)
    : QWidget(parent), impl_(std::make_unique<Impl>()) {
    if (!factory || !color) {
        throw std::invalid_argument("Downloads pane requires native header/color adapters");
    }
    auto& s = *impl_;
    s.owner = this;
    s.color = std::move(color);
    setObjectName("downloadsManagerPane");
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    auto* header = new QWidget(this);
    header->setFixedHeight(56);
    auto* bar = new QHBoxLayout(header);
    bar->setContentsMargins(0, 0, 0, 0);
    bar->setSpacing(0);
    const auto button = [&](DownloadHeaderAction action, const char* name, const char* label, int width) {
        auto* result = factory(action, header);
        if (!result) {
            throw std::invalid_argument("Native download header factory returned null");
        }
        result->setObjectName(name);
        result->setAccessibleName(label);
        result->setToolTip(label);
        result->setFixedSize(width, 56);
        result->installEventFilter(this);
        return result;
    };
    s.clear = button(DownloadHeaderAction::ClearSelection, "downloadHistoryClearSelection", "Clear Selection", 48);
    bar->addWidget(s.clear);
    s.title = new QLabel("Downloads", header);
    s.title->setObjectName("downloadHistoryTitle");
    s.title->setTextFormat(Qt::PlainText);
    s.title->setContentsMargins(24, 0, 0, 0);
    QFont title("Open Sans");
    title.setPixelSize(16);
    title.setWeight(QFont::DemiBold);
    s.title->setFont(title);
    bar->addWidget(s.title, 1);
    s.search = new QLineEdit(header);
    s.search->setObjectName("downloadHistorySearch");
    s.search->setPlaceholderText("Search");
    s.search->setClearButtonEnabled(true);
    s.search->hide();
    s.search->installEventFilter(this);
    bar->addWidget(s.search, 1);
    s.forward = button(DownloadHeaderAction::Forward, "downloadHistoryForward", "Forward Selected", 45);
    bar->addWidget(s.forward);
    s.remove = button(DownloadHeaderAction::Delete, "downloadHistoryDelete", "Delete from Disk", 45);
    bar->addWidget(s.remove);
    s.searchButton = button(DownloadHeaderAction::Search, "downloadHistorySearchButton", "Search", 48);
    bar->addWidget(s.searchButton);
    s.more = button(DownloadHeaderAction::More, "downloadHistoryMore", "More", 40);
    bar->addWidget(s.more);
    s.close = button(DownloadHeaderAction::Close, "downloadHistoryClose", "Close", 48);
    bar->addWidget(s.close);
    root->addWidget(header);
    s.error = new QLabel(this);
    s.error->setObjectName("downloadHistoryError");
    s.error->setWordWrap(true);
    s.error->setTextFormat(Qt::PlainText);
    s.error->hide();
    root->addWidget(s.error);
    auto* body = new QWidget(this);
    s.stack = new QStackedLayout(body);
    s.stack->setContentsMargins(0, 0, 0, 0);
    s.list = new QListWidget(body);
    s.list->setObjectName("downloadHistoryList");
    s.list->setFrameShape(QFrame::NoFrame);
    s.list->setSelectionMode(QAbstractItemView::NoSelection);
    s.list->setMouseTracking(true);
    s.list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    s.list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    s.list->setItemDelegate(new Impl::Delegate(&s));
    s.list->setContextMenuPolicy(Qt::CustomContextMenu);
    s.list->installEventFilter(this);
    s.stack->addWidget(s.list);
    s.list->viewport()->installEventFilter(this);
    s.empty = new EmptyDownloads(body);
    s.empty->color = s.color;
    s.stack->addWidget(s.empty);
    root->addWidget(body, 1);
    installEventFilter(this);
    connect(s.search, &QLineEdit::textChanged, this, [this] {
        if (impl_->valid()) {
            impl_->rebuild();
        }
    });
    connect(s.searchButton, &QAbstractButton::clicked, this, [this] {
        auto& s = *impl_;
        if (!s.valid()) {
            return;
        }
        s.searching = true;
        s.header();
        s.search->setFocus();
    });
    connect(s.close, &QAbstractButton::clicked, this, [this] {
        if (impl_->valid() && closeRequested) {
            closeRequested();
        }
    });
    connect(s.clear, &QAbstractButton::clicked, this, [this] {
        if (impl_->valid()) {
            clearSelection();
        }
    });
    connect(s.remove, &QAbstractButton::clicked, this, [this] {
        if (impl_->valid() && deleteRequested) {
            deleteRequested(selectedIds());
        }
    });
    connect(s.forward, &QAbstractButton::clicked, this, [this] {
        if (impl_->valid() && forwardRequested) {
            forwardRequested(selectedIds());
        }
    });
    connect(s.more, &QAbstractButton::clicked, this, [this] {
        if (impl_->valid() && moreRequested) {
            moreRequested(impl_->more->mapToGlobal(QPoint(0, impl_->more->height())));
        }
    });
    connect(s.list, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        auto& s = *impl_;
        if (!s.valid()) {
            return;
        }
        const auto id = item->data(Qt::UserRole).toString();
        const auto modifiers = s.mouse_modifiers;
        if (item->data(Qt::UserRole + 1).toBool()) {
            if (s.selected.isEmpty() && !(modifiers & (Qt::ControlModifier | Qt::ShiftModifier)) &&
                taskCancelRequested) {
                taskCancelRequested(id);
            }
            return;
        }
        if (!s.selected.isEmpty() || (modifiers & Qt::ControlModifier)) {
            s.toggle(id, modifiers & Qt::ShiftModifier);
            return;
        }
        const auto value = s.row(id);
        const auto point = s.mouse_point - s.list->visualItemRect(item).topLeft();
        if (value && value->can_show_chat && point.x() >= 102 && point.y() >= 49) {
            if (showChatRequested) {
                showChatRequested(id);
            }
        } else if (openRequested) {
            openRequested(id);
        }
    });
    connect(s.list, &QListWidget::customContextMenuRequested, this, [this](QPoint point) {
        auto& s = *impl_;
        if (!s.valid()) {
            return;
        }
        auto* item = s.list->itemAt(point);
        if (item && item->data(Qt::UserRole + 1).toBool()) {
            if (taskContextRequested) {
                taskContextRequested(item->data(Qt::UserRole).toString(), s.list->viewport()->mapToGlobal(point));
            }
            return;
        }
        if (item && contextRequested) {
            contextRequested(item->data(Qt::UserRole).toString(), s.list->viewport()->mapToGlobal(point));
        }
    });
    s.busyTimer = new QTimer(this);
    s.busyTimer->setInterval(80);
    connect(s.busyTimer, &QTimer::timeout, this, [this] {
        auto& s = *impl_;
        if (!isVisible() || !s.valid()) {
            return;
        }
        s.busyPhase = (s.busyPhase + 24) % 360;
        setProperty("downloadTaskBusyPhase", s.busyPhase);
        s.list->viewport()->update();
    });
    s.rebuild();
    s.style();
}
NativeDownloadsPane::~NativeDownloadsPane() = default;
void NativeDownloadsPane::setRows(QVector<NativeDownloadRow> rows) {
    impl_->rows = std::move(rows);
    for (auto it = impl_->selected.begin(); it != impl_->selected.end();) {
        if (!impl_->row(*it)) {
            it = impl_->selected.erase(it);
        } else {
            ++it;
        }
    }
    impl_->rebuild();
}
void NativeDownloadsPane::setTasks(QVector<downloads::DownloadTask> tasks) {
    auto& s = *impl_;
    s.tasks = std::move(tasks);
    if (s.tasks.isEmpty()) {
        s.busyTimer->stop();
    } else if (!s.busyTimer->isActive()) {
        s.busyTimer->start();
    }
    s.rebuild();
}
QVector<downloads::DownloadTask> NativeDownloadsPane::tasks() const {
    return impl_->tasks;
}
QVector<NativeDownloadRow> NativeDownloadsPane::rows() const {
    return impl_->rows;
}
std::optional<NativeDownloadRow> NativeDownloadsPane::row(const QString& id) const {
    return impl_->row(id);
}
QStringList NativeDownloadsPane::selectedIds() const {
    return impl_->selection();
}
void NativeDownloadsPane::select(const QString& id, bool selected) {
    if (!impl_->row(id)) {
        return;
    }
    if (selected) {
        if (impl_->selected.size() < 100) {
            impl_->selected.insert(id);
        }
    } else {
        impl_->selected.remove(id);
    }
    impl_->header();
    setProperty("downloadHistorySelectionCount", impl_->selected.size());
}
void NativeDownloadsPane::clearSelection() {
    impl_->selected.clear();
    impl_->header();
    setProperty("downloadHistorySelectionCount", 0);
}
QString NativeDownloadsPane::query() const {
    return impl_->search->text();
}
void NativeDownloadsPane::setError(const QString& text) {
    impl_->error->setText(text);
    impl_->error->setVisible(!text.isEmpty());
}
bool NativeDownloadsPane::eventFilter(QObject* object, QEvent* event) {
    if (impl_->list && object == impl_->list->viewport() && event->type() == QEvent::MouseButtonRelease) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        impl_->mouse_point = mouse->position().toPoint();
        impl_->mouse_modifiers = mouse->modifiers();
    }
    if (event->type() == QEvent::ShortcutOverride) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Escape || key->matches(QKeySequence::Find) ||
            (object == impl_->list &&
             (key->matches(QKeySequence::SelectAll) || key->key() == Qt::Key_Space || key->key() == Qt::Key_Delete))) {
            key->accept();
            return true;
        }
    }
    if (event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        auto& s = *impl_;
        if (!s.valid()) {
            return true;
        }
        if (key->key() == Qt::Key_Escape) {
            if (!s.selected.isEmpty()) {
                clearSelection();
            } else if (s.searching) {
                s.search->clear();
                s.searching = false;
                s.header();
                s.list->setFocus();
            } else if (closeRequested) {
                closeRequested();
            }
            return true;
        }
        if (key->matches(QKeySequence::Find)) {
            s.searching = true;
            s.header();
            s.search->setFocus();
            return true;
        }
        if (object == s.list) {
            if (key->matches(QKeySequence::SelectAll)) {
                for (int i = 0; i < s.list->count() && s.selected.size() < 100; ++i) {
                    auto* item = s.list->item(i);
                    const auto id = item->data(Qt::UserRole).toString();
                    if (!item->data(Qt::UserRole + 1).toBool() && s.row(id)) {
                        s.selected.insert(id);
                    }
                }
                s.header();
                setProperty("downloadHistorySelectionCount", s.selected.size());
                return true;
            }
            if (key->key() == Qt::Key_Space && s.list->currentItem()) {
                s.toggle(s.list->currentItem()->data(Qt::UserRole).toString());
                return true;
            }
            if (key->key() == Qt::Key_Delete && !s.selected.isEmpty()) {
                if (deleteRequested) {
                    deleteRequested(selectedIds());
                }
                return true;
            }
            if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) && s.list->currentItem()) {
                if (s.list->currentItem()->data(Qt::UserRole + 1).toBool()) {
                    if (s.selected.isEmpty() && taskCancelRequested) {
                        taskCancelRequested(s.list->currentItem()->data(Qt::UserRole).toString());
                    }
                    return true;
                }
                if (s.selected.isEmpty() && openRequested) {
                    openRequested(s.list->currentItem()->data(Qt::UserRole).toString());
                }
                return true;
            }
        }
    }
    return QWidget::eventFilter(object, event);
}
bool NativeDownloadsPane::event(QEvent* event) {
    const bool result = QWidget::event(event);
    if (impl_ && impl_->title && (event->type() == QEvent::StyleChange || event->type() == QEvent::PaletteChange)) {
        impl_->style();
    }
    return result;
}
} // namespace telegram_like::client::app_desktop
