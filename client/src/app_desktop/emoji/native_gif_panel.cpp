#include "app_desktop/emoji/native_gif_panel.h"
#include "app_desktop/desktop_widgets.h"
#include "files/prepared_file_content.h"
#include "backend/chat_backend.h"
#include <QApplication>
#include <QGridLayout>
#include <QHideEvent>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QThreadPool>
#include <QTimer>
#include <QVBoxLayout>

namespace telegram_like::client::app_desktop {
namespace {
constexpr auto maximum_preview_bytes = 64LL * 1024 * 1024; // Local decoding budget, not a Telegram upload limit.
class GifCell final : public QPushButton {
public:
    QImage frame;
    std::unique_ptr<NativeCachedVideoPlayer> player;
    bool requested = false;
    explicit GifCell(QWidget *parent) : QPushButton(parent) {
        setMinimumSize(80, 92);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setFixedHeight(100);
        setProperty("gifPreviewState", "idle");
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), palette().alternateBase());
        if (!frame.isNull()) {
            auto size = frame.size();
            size.scale(this->size(), Qt::KeepAspectRatio);
            p.drawImage(QRect(QPoint((width() - size.width()) / 2, (height() - size.height()) / 2), size), frame);
        } else {
            p.setPen(palette().color(QPalette::Text));
            p.drawText(rect(), Qt::AlignCenter, QStringLiteral("GIF"));
        }
        if (underMouse() || hasFocus()) {
            p.setPen(QPen(palette().highlight(), 2));
            p.drawRect(rect().adjusted(1, 1, -1, -1));
        }
    }
};
} // namespace
struct NativeGifPanel::Impl {
    NativeGifPanel *owner;
    NativeGifProvider provider;
    std::unique_ptr<media::GifCatalog> catalog;
    QString query;
    QTimer delay, context_watch;
    QScrollArea *scroll;
    QWidget *body;
    QGridLayout *grid;
    QLabel *state;
    std::vector<QPointer<GifCell>> cells;
    std::uint64_t generation = 0;
    std::uint64_t observed_change_sequence = 0;
    bool busy = false, context_active = false;
    explicit Impl(NativeGifPanel *o) : owner(o) {
        auto *layout = new QVBoxLayout(o);
        layout->setContentsMargins(4, 0, 4, 4);
        state = new QLabel(o);
        state->setObjectName("gifCatalogState");
        state->setWordWrap(true);
        state->setAlignment(Qt::AlignCenter);
        scroll = new QScrollArea(o);
        scroll->setObjectName("gifCatalogScroll");
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        body = new QWidget(scroll);
        grid = new QGridLayout(body);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setSpacing(3);
        grid->setAlignment(Qt::AlignTop);
        grid->setSizeConstraint(QLayout::SetMinimumSize);
        scroll->setWidget(body);
        layout->addWidget(state);
        layout->addWidget(scroll, 1);
        delay.setSingleShot(true);
        delay.setInterval(400);
        context_watch.setInterval(200);
        QObject::connect(&context_watch, &QTimer::timeout, o, [this] {
            QPointer<NativeGifPanel> life(owner);
            const bool now = valid();
            if (!life) {
                return;
            }
            if (!now && context_active) {
                stop();
                context_active = false;
            } else if (now && !context_active) {
                load(false);
            } else if (now && !busy && !delay.isActive() &&
                       observed_change_sequence != provider.backend->gif_catalog_change_sequence()) {
                load(false);
            }
        });
        QObject::connect(&delay, &QTimer::timeout, o, [this] { load(false); });
        QObject::connect(scroll->verticalScrollBar(), &QScrollBar::valueChanged, o, [this] {
            sync_players();
            check_load_more();
        });
        state->setText(QObject::tr("GIF search is unavailable for this account service."));
    }
    bool valid() const {
        QPointer<NativeGifPanel> life(owner);
        const auto check = provider.valid;
        const bool ok = owner->isVisible() && provider.backend && catalog && (!check || check());
        return life && ok;
    }
    void clear_cells() {
        for (auto &c : cells) {
            if (c) {
                delete c;
            }
        }
        cells.clear();
    }
    void stop() {
        ++generation;
        delay.stop();
        busy = false;
        if (catalog) {
            catalog->invalidate();
        }
        clear_cells();
    }
    void load(bool append) {
        if (!valid()) {
            return;
        }
        observed_change_sequence = provider.backend->gif_catalog_change_sequence();
        const auto request = append ? catalog->more() : std::optional(catalog->begin(query.toStdString()));
        if (!request) {
            return;
        }
        context_active = true;
        busy = true;
        state->setText(QObject::tr("Loading..."));
        state->show();
        if (!append) {
            clear_cells();
        }
        const auto gen = ++generation;
        const auto backend = provider.backend;
        QPointer<NativeGifPanel> life(owner);
        QThreadPool::globalInstance()->start([life, backend, request = *request, gen] {
            auto result = backend->gif_catalog_query(request);
            QMetaObject::invokeMethod(
                qApp,
                [life, result = std::move(result), gen] {
                    if (!life) {
                        return;
                    }
                    auto &s = *life->impl_;
                    if (gen != s.generation) {
                        return;
                    }
                    if (!s.valid()) {
                        if (life) {
                            s.busy = false;
                            s.context_active = false;
                        }
                        return;
                    }
                    s.busy = false;
                    if (!s.catalog->accept(result)) {
                        s.catalog->invalidate();
                        s.clear_cells();
                        s.state->setText(QObject::tr("GIF results changed. Search again."));
                        s.state->show();
                        return;
                    }
                    s.render();
                },
                Qt::QueuedConnection);
        });
    }
    void render() {
        clear_cells();
        const auto &page = catalog->page();
        const bool ready = page.state == media::GifState::Ready;
        state->setVisible(!ready || page.items.empty());
        state->setText(!ready            ? QObject::tr("GIF search is unavailable for this account service.")
                       : query.isEmpty() ? QStringLiteral("You have no saved GIFs yet.")
                                         : QStringLiteral("No results."));
        for (const auto &item : page.items) {
            auto *cell = new GifCell(body);
            cell->setObjectName("gifCatalogItem");
            cell->setProperty("gifId", QString::fromStdString(item.id));
            cell->setAccessibleName(QString::fromStdString(item.filename));
            cell->setToolTip(cell->accessibleName());
            const int n = int(cells.size());
            grid->addWidget(cell, n / 2, n % 2);
            cells.push_back(cell);
            QObject::connect(cell, &QPushButton::clicked, owner, [this, id = item.id] { activate(id, false); });
            cell->setContextMenuPolicy(Qt::CustomContextMenu);
            QObject::connect(
                cell, &QWidget::customContextMenuRequested, owner,
                [this, cell = QPointer<GifCell>(cell), id = item.id](QPoint position) {
                    if (!cell || !valid() || !catalog->find(id)) {
                        return;
                    }
                    const auto item = *catalog->find(id);
                    auto *menu = new QMenu(cell);
                    menu->setAttribute(Qt::WA_DeleteOnClose);
                    menu->setObjectName("gifCatalogMenu");
                    auto *caption = menu->addAction(QStringLiteral("Send GIF with caption"));
                    caption->setObjectName("gifCatalogCaption");
                    QObject::connect(caption, &QAction::triggered, owner, [this, id] { activate(id, true); });
                if (media::is_animation(item.document, item.mime_type)) {
                        auto *save =
                            menu->addAction(item.saved ? QStringLiteral("Delete") : QStringLiteral("Add to GIFs"));
                        save->setObjectName("gifCatalogSave");
                        QObject::connect(save, &QAction::triggered, owner, [this, id] { toggle(id); });
                    }
                    menu->popup(cell->mapToGlobal(position));
                });
        }
        QTimer::singleShot(0, owner, [this] {
            sync_players();
            check_load_more();
        });
    }
    void check_load_more() {
        if (!valid() || busy || delay.isActive() || catalog->page().state != media::GifState::Ready ||
            catalog->page().next_offset.empty()) {
            return;
        }
        grid->activate();
        // Source GifsListWidget: visibleBottom + visibleHeight > content height.
        if (scroll->verticalScrollBar()->value() + 2 * scroll->viewport()->height() > body->height()) {
            load(true);
        }
    }
    void sync_players() {
        if (!valid()) {
            return;
        }
        const auto gen = generation;
        const auto page = catalog->page();
        for (auto &cell : cells) {
            if (!cell) {
                continue;
            }
            const auto rect = QRect(cell->mapTo(scroll->viewport(), QPoint()), cell->size());
            const bool visible = rect.intersects(scroll->viewport()->rect());
            if (!visible) {
                cell->player.reset();
                cell->requested = false;
                cell->setProperty("gifPreviewState", "idle");
                continue;
            }
            if (cell->requested) {
                continue;
            }
            const auto *current = catalog->find(cell->property("gifId").toString().toStdString());
            if (!current) {
                continue;
            }
            cell->requested = true;
            cell->setProperty("gifPreviewState", "loading");
            cell->setProperty("gifPreviewError", QString());
            auto item = *current;
            auto backend = provider.backend;
            QPointer<NativeGifPanel> life(owner);
            QPointer<GifCell> target(cell);
            QThreadPool::globalInstance()->start([life, target, backend, item, page, gen] {
                const auto fresh = backend->gif_catalog_item(page.request.actor, page.scope, page.revision, item.id);
                backend::AttachmentFetchResult result;
                if (fresh && *fresh == item) {
                    result = backend->fetch_attachment(item.attachment_id);
                }
                QMetaObject::invokeMethod(
                    qApp,
                    [life, target, item, result = std::move(result), gen] {
                        if (!life || !target) {
                            return;
                        }
                        auto &s = *life->impl_;
                        QString discarded;
                        if (gen != s.generation) {
                            discarded = "generation";
                        } else if (!s.valid()) {
                            discarded = "context";
                        } else if (!s.catalog->find(item.id)) {
                            discarded = "catalog";
                        } else if (!QRect(target->mapTo(s.scroll->viewport(), QPoint()), target->size())
                                        .intersects(s.scroll->viewport()->rect())) {
                            discarded = "viewport";
                        }
                        if (!discarded.isEmpty()) {
                            if (target) {
                                target->setProperty("gifPreviewState", "discarded");
                                target->setProperty("gifPreviewError", discarded);
                            }
                            return;
                        }
                        if (!result.ok || result.attachment_id != item.attachment_id || result.content.empty() ||
                            result.content.size() > maximum_preview_bytes || result.mime_type != item.mime_type) {
                            target->setProperty("gifPreviewState", "failed");
                            target->setProperty("gifPreviewError", QString::fromStdString(result.error_code));
                            return;
                        }
                        target->setProperty("gifPreviewState", "decoding");
                        NativeCachedVideoPlayer::Callbacks callbacks;
                        callbacks.ready = [target] {
                            if (target) {
                                target->setProperty("gifPreviewReady", true);
                            }
                        };
                        callbacks.position = [target](qint64 value) {
                            if (target) {
                                target->setProperty("gifPreviewPosition", value);
                            }
                        };
                        callbacks.duration = [target](qint64 value) {
                            if (target) {
                                target->setProperty("gifPreviewDuration", value);
                            }
                        };
                        callbacks.waiting = [target](bool value) {
                            if (target) {
                                target->setProperty("gifPreviewWaiting", value);
                            }
                        };
                        callbacks.error = [target](QString error) {
                            if (target) {
                                target->setProperty("gifPreviewState", "failed");
                                target->setProperty("gifPreviewError", std::move(error));
                            }
                        };
                        callbacks.frame = [target](QImage image, qint64, qint64) {
                            if (target) {
                                target->frame = std::move(image);
                                target->setProperty("gifPreviewState", "playing");
                                target->setProperty("gifFrameNumber", target->property("gifFrameNumber").toInt() + 1);
                                target->update();
                            }
                        };
                        target->player = std::make_unique<NativeCachedVideoPlayer>(
                            ::telegram_like::client::files::PreparedFileContent::fromBytes(
                                QByteArray(result.content.data(), qsizetype(result.content.size()))),
                            QString::fromStdString(item.filename), target, std::move(callbacks), true, false);
                    },
                    Qt::QueuedConnection);
            });
        }
    }
    void activate(const std::string &id, bool caption) {
        if (!valid() || busy) {
            return;
        }
        const auto *current = catalog->find(id);
        if (!current) {
            return;
        }
        const auto item = *current;
        const auto page = catalog->page();
        const auto gen = generation;
        auto backend = provider.backend;
        QPointer<NativeGifPanel> life(owner);
        busy = true;
        QThreadPool::globalInstance()->start([life, backend, item, page, gen, caption] {
            const auto fresh = backend->gif_catalog_item(page.request.actor, page.scope, page.revision, item.id);
            backend::AttachmentFetchResult result;
            if (fresh && *fresh == item) {
                result = backend->fetch_attachment(item.attachment_id);
            }
            QMetaObject::invokeMethod(
                qApp,
                [life, item, result = std::move(result), gen, caption] {
                    if (!life) {
                        return;
                    }
                    auto &s = *life->impl_;
                    if (gen != s.generation) {
                        return;
                    }
                    if (!s.valid()) {
                        if (life) {
                            s.busy = false;
                            s.context_active = false;
                        }
                        return;
                    }
                    s.busy = false;
                    const auto *current = s.catalog->find(item.id);
                    if (!current || *current != item || !result.ok || result.attachment_id != item.attachment_id ||
                        result.content.empty() || result.content.size() > maximum_preview_bytes ||
                        result.mime_type != item.mime_type) {
                        s.state->setText(QObject::tr("This GIF is no longer available. Search again."));
                        s.state->show();
                        return;
                    }
                    QImage poster;
                    for (const auto &cell : s.cells) {
                        if (cell && cell->property("gifId").toString().toStdString() == item.id) {
                            poster = cell->frame;
                            break;
                        }
                    }
                    const auto selected = s.provider.selected;
                    if (selected) {
                        selected(item, QByteArray(result.content.data(), qsizetype(result.content.size())),
                                 std::move(poster), caption);
                    }
                },
                Qt::QueuedConnection);
        });
    }
    void toggle(const std::string &id) {
        if (!valid() || busy) {
            return;
        }
        const auto *item = catalog->find(id);
        if (!item) {
            return;
        }
        const auto expected = *item;
        const auto page = catalog->page();
        const auto gen = generation;
        auto backend = provider.backend;
        QPointer<NativeGifPanel> life(owner);
        busy = true;
        QThreadPool::globalInstance()->start([life, backend, expected, page, gen] {
            const bool ok = backend->gif_catalog_set_saved(page.request.actor, page.scope, page.revision, expected,
                                                           !expected.saved);
            QMetaObject::invokeMethod(
                qApp,
                [life, ok, gen] {
                    if (!life) {
                        return;
                    }
                    auto &s = *life->impl_;
                    if (gen != s.generation) {
                        return;
                    }
                    if (!s.valid()) {
                        if (life) {
                            s.busy = false;
                            s.context_active = false;
                        }
                        return;
                    }
                    s.busy = false;
                    if (ok) {
                        s.load(false);
                    } else {
                        s.state->setText(QObject::tr("GIF list changed. Search again."));
                        s.state->show();
                    }
                },
                Qt::QueuedConnection);
        });
    }
};
NativeGifPanel::NativeGifPanel(QWidget *p) : QWidget(p), impl_(std::make_unique<Impl>(this)) {
    setObjectName("nativeGifCatalog");
}
NativeGifPanel::~NativeGifPanel() = default;
void NativeGifPanel::configure(NativeGifProvider p) {
    impl_->stop();
    impl_->provider = std::move(p);
    impl_->catalog = std::make_unique<media::GifCatalog>(impl_->provider.actor);
    if (isVisible()) {
        impl_->load(false);
    }
}
void NativeGifPanel::setQuery(QString q) {
    if (impl_->query == q) {
        return;
    }
    impl_->query = std::move(q);
    impl_->stop();
    impl_->state->setText(tr("Loading..."));
    impl_->state->show();
    if (impl_->valid()) {
        impl_->delay.start();
    }
}
void NativeGifPanel::reload() {
    impl_->delay.stop();
    impl_->load(false);
}
void NativeGifPanel::showEvent(QShowEvent *e) {
    QWidget::showEvent(e);
    impl_->context_watch.start();
    impl_->load(false);
}
void NativeGifPanel::hideEvent(QHideEvent *e) {
    impl_->context_watch.stop();
    impl_->context_active = false;
    impl_->stop();
    QWidget::hideEvent(e);
}
void NativeGifPanel::resizeEvent(QResizeEvent *e) {
    QWidget::resizeEvent(e);
    QTimer::singleShot(0, this, [this] {
        impl_->sync_players();
        impl_->check_load_more();
    });
}
} // namespace telegram_like::client::app_desktop
