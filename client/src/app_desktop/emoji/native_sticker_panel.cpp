#include "app_desktop/emoji/native_sticker_panel.h"
#include "app_desktop/emoji/native_emoji_status_media.h"
#include "animation/sticker_playback.h"
#include "app_desktop/desktop_assets.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/desktop_animation_policy.h"
#include <QApplication>
#include <QDialog>
#include <QDateTime>
#include <QGridLayout>
#include <QHideEvent>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScrollArea>
#include <QScrollBar>
#include <QResizeEvent>
#include <QWheelEvent>
#include <QThreadPool>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <set>
#include <exception>
#include <map>

namespace telegram_like::client::app_desktop {
namespace {
void record_recent_selection(std::shared_ptr<backend::ChatBackend> backend, std::string actor,
                             std::string identifier, media::StickerSetKind set_kind) {
    QThreadPool::globalInstance()->start(
        [backend = std::move(backend), actor = std::move(actor), identifier = std::move(identifier), set_kind] {
            try {
                for (int attempt = 0; attempt < 2; ++attempt) {
                    const auto page = backend->sticker_catalog_query({actor, {}, {}, {}, 1, set_kind});
                    if (page.state != media::StickerCatalogState::Ready ||
                        !backend->sticker_catalog_item(actor, page.scope, page.revision, identifier)) {
                        return;
                    }
                    const auto result = backend->sticker_catalog_action(
                        {actor, page.scope, identifier, page.revision, media::StickerActionKind::RecordRecent, true});
                    if (result.status != media::StickerActionStatus::Stale) {
                        return;
                    }
                }
            } catch (const std::exception&) {
                // Sending has already been queued; recent-selection metadata is a separate write.
            }
        });
}

// Typed history comes from the shared service; Desktop owns the seven-color grid placement.
std::vector<media::EmojiStatusRecentEntry> compose_status_choices(const backend::EmojiStatusCatalog& status) {
    std::vector<media::EmojiStatusRecentEntry> result;
    std::set<std::pair<bool, std::string>> seen;
    const auto append = [&](media::EmojiStatusRecentEntry entry) {
        const auto key = entry.collectible ? std::pair(true, entry.collectible->id)
            : std::pair(false, entry.document->id);
        if (seen.insert(key).second) {
            result.push_back(std::move(entry));
        }
    };
    for (std::size_t index = 0; index < std::min<std::size_t>(7, status.lists.colored.size()); ++index) {
        append({status.lists.colored[index], std::nullopt});
    }
    if (status.recent_statuses.empty()) {
        for (const auto& item : status.lists.recent) {
            append({item, std::nullopt});
        }
    } else {
        for (const auto& entry : status.recent_statuses) {
            append(entry);
        }
    }
    for (const auto& item : status.lists.defaults) {
        append({item, std::nullopt});
    }
    if (status.status.collectible) {
        append({std::nullopt, status.status.collectible});
    } else if (status.lists.current) {
        append({status.lists.current, std::nullopt});
    }
    return result;
}

class StickerScrollArea final : public QScrollArea {
public:
    std::function<void()> resized;
    explicit StickerScrollArea(QWidget* parent) : QScrollArea(parent) {}

protected:
    void resizeEvent(QResizeEvent* e) override {
        QScrollArea::resizeEvent(e);
        if (resized) {
            resized();
        }
    }
    bool viewportEvent(QEvent* e) override {
        const bool handled = QScrollArea::viewportEvent(e);
        if (e->type() == QEvent::Resize && resized) {
            resized();
        }
        return handled;
    }
};
class StickerFooterScroll final : public QScrollArea {
public:
    explicit StickerFooterScroll(QWidget* parent) : QScrollArea(parent) {}

protected:
    void wheelEvent(QWheelEvent* e) override {
        const auto pixels = e->pixelDelta(), angle = e->angleDelta();
        const int delta = !pixels.isNull() ? (pixels.x() ? pixels.x() : pixels.y())
                                           : (angle.x() ? angle.x() : angle.y()) * horizontalScrollBar()->singleStep() *
                                                 QApplication::wheelScrollLines() / 120;
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta);
        e->accept();
    }
};
class StickerFooterButton final : public QPushButton {
public:
    using QPushButton::QPushButton;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        icon().paint(&p, QRect((width() - 24) / 2, (height() - 24) / 2, 24, 24));
        if (hasFocus()) {
            p.setPen(palette().color(QPalette::Highlight));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(rect().adjusted(1, 1, -2, -2), 3, 3);
        }
    }
};
class StickerCell final : public QPushButton {
public:
    media::StickerItem item;
    QImage frame;
    std::optional<media::OwnedEmojiStatusCollectible> collectible;
    QString error;
    int maximum_frame_side = 0;
    explicit StickerCell(QWidget* parent) : QPushButton(parent) {
        setFocusPolicy(Qt::StrongFocus);
    }
    QSize logical_frame_size() const {
        auto target = size() - QSize(6, 6);
        if (maximum_frame_side > 0) {
            target = target.boundedTo(QSize(maximum_frame_side, maximum_frame_side));
        }
        auto result = QSize(item.document.width, item.document.height);
        result.scale(target.expandedTo(QSize(1, 1)), Qt::KeepAspectRatio);
        return result.expandedTo(QSize(1, 1));
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (underMouse() || hasFocus()) {
            auto color = palette().color(QPalette::Highlight);
            color.setAlpha(28);
            p.setPen(Qt::NoPen);
            p.setBrush(color);
            p.drawRoundedRect(rect().adjusted(3, 3, -3, -3), 3, 3);
        }
        if (!frame.isNull()) {
            const auto size = logical_frame_size();
            p.drawImage(QRect(QPoint((width() - size.width()) / 2, (height() - size.height()) / 2), size),
                collectible ? collectible_emoji_frame(frame, *collectible, palette().color(QPalette::WindowText),
                    native_animation_allowed(NativeAnimationCategory::EmojiStatus)
                        ? QDateTime::currentMSecsSinceEpoch() : 0)
                    : color_custom_emoji_frame(frame, item.document, palette().color(QPalette::WindowText)));
        } else {
            p.setPen(palette().color(QPalette::PlaceholderText));
            const auto pending = item.document.sticker->set_kind == media::StickerSetKind::CustomEmoji
                ? QStringLiteral("…") : QString::fromStdString(item.document.sticker->alt);
            p.drawText(rect().adjusted(4, 4, -4, -4), Qt::AlignCenter | Qt::TextWordWrap,
                       error.isEmpty() ? pending : QStringLiteral("!"));
        }
    }
};
} // namespace
struct NativeStickerPanel::Impl {
    NativeStickerPanel* owner;
    NativeStickerProvider provider;
    std::unique_ptr<media::StickerCatalog> catalog;
    animation::StickerPlayback* playback;
    QScrollArea *scroll, *footer_scroll;
    QWidget *body, *footer;
    QGridLayout* grid;
    QHBoxLayout* footer_layout;
    QLabel* state;
    QTimer delay, watch;
    QString query;
    QString status_message;
    std::string set_id;
    std::vector<QPointer<StickerCell>> cells;
    std::map<std::string, QPointer<StickerFooterButton>> covers;
    std::vector<std::pair<QWidget*, std::vector<QWidget*>>> sections;
    std::set<std::string> status_recent_ids;
    std::uint64_t generation = 0;
    std::uint64_t observed_change_sequence = 0;
    bool busy = false, active = false, action_busy = false;
    bool status_pending = false;
    std::vector<media::StickerItem> generic_effects;
    std::map<std::string, QImage> generic_frames;
    std::string requested_generic_effect;
    std::vector<media::OwnedEmojiStatusCollectible> owned_collectibles;
    std::vector<media::EmojiStatusRecentEntry> status_choices;
    explicit Impl(NativeStickerPanel* o) : owner(o) {
        auto* layout = new QVBoxLayout(o);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        state = new QLabel(o);
        state->setObjectName("stickerCatalogState");
        state->setWordWrap(true);
        state->setAlignment(Qt::AlignCenter);
        auto* area = new StickerScrollArea(o);
        scroll = area;
        scroll->setObjectName("stickerCatalogScroll");
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        body = new QWidget(scroll);
        grid = new QGridLayout(body);
        grid->setContentsMargins(11, 0, 11, 0);
        grid->setSpacing(0);
        grid->setAlignment(Qt::AlignTop);
        grid->setSizeConstraint(QLayout::SetMinimumSize);
        scroll->setWidget(body);
        footer_scroll = new StickerFooterScroll(o);
        footer_scroll->setObjectName("stickerCatalogFooterScroll");
        footer_scroll->setFixedHeight(36);
        footer_scroll->setFrameShape(QFrame::NoFrame);
        footer_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        footer_scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        footer_scroll->setWidgetResizable(true);
        footer = new QWidget(footer_scroll);
        footer->setObjectName("stickerCatalogFooter");
        footer->setFixedHeight(36);
        footer_layout = new QHBoxLayout(footer);
        footer_layout->setContentsMargins(7, 4, 7, 4);
        footer_layout->setSpacing(2);
        footer_scroll->setWidget(footer);
        layout->addWidget(state);
        layout->addWidget(scroll, 1);
        layout->addWidget(footer_scroll);
        playback = new animation::StickerPlayback(
            {[this](const auto& scope, const auto& item) {
                 if (!valid() || scope.generation != generation) {
                     return false;
                 }
                 if (!generic_effects.empty()
                         && (item.message == generic_effects.front().id || item.message == requested_generic_effect)) {
                     return std::any_of(generic_effects.begin(), generic_effects.end(), [&](const auto& effect) {
                         return effect.id == item.message && effect.attachment_id == item.attachment
                             && effect.document == item.document && generic_render_size() == item.render_size;
                     });
                 }
                 return std::any_of(cells.begin(), cells.end(), [&](const auto& c) {
                     return c && playback_key(c) == item.message && c->item.attachment_id == item.attachment &&
                            c->item.document == item.document && render_size(c) == item.render_size;
                 });
             },
             [this](const auto& item, QImage image, QString error) {
                 present_frame(item, std::move(image), std::move(error));
             }},
            o, 96);
        delay.setSingleShot(true);
        delay.setInterval(400);
        QObject::connect(&delay, &QTimer::timeout, o, [this] { load(false); });
        watch.setInterval(100);
        QObject::connect(&watch, &QTimer::timeout, o, [this] {
            const QPointer<NativeStickerPanel> life(owner);
            const bool now = valid();
            if (!life) {
                return;
            }
            if (!now && active) {
                suspend();
            } else if (now && !active) {
                load(false);
            } else if (now && !busy && !action_busy && !delay.isActive() &&
                       observed_change_sequence != change_sequence()) {
                load(false);
            } else if (now) {
                for (const auto& cell : cells) {
                    if (cell && cell->collectible) {
                        cell->update();
                    }
                }
                sync();
                paginate();
            }
        });
        QObject::connect(scroll->verticalScrollBar(), &QScrollBar::valueChanged, o, [this] {
            sync();
            paginate();
        });
        QObject::connect(footer_scroll->horizontalScrollBar(), &QScrollBar::valueChanged, o, [this] { sync(); });
        area->resized = [this] {
            QTimer::singleShot(0, owner, [this] {
                relayout();
                sync();
            });
        };
        state->setText(QObject::tr("Stickers are unavailable for this account service."));
    }
    void present_frame(const animation::StickerPlaybackItem& item, QImage image, QString error) {
        if (image.isNull() && error.isEmpty()) {
            return; // Retired offscreen posters remain owned by cells.
        }
        if (std::any_of(generic_effects.begin(), generic_effects.end(), [&](const auto& effect) {
                return effect.id == item.message && effect.attachment_id == item.attachment
                    && effect.document == item.document && generic_render_size() == item.render_size;
            })) {
            if (image.isNull()) {
                generic_frames.erase(item.message);
            } else {
                generic_frames[item.message] = std::move(image);
            }
            owner->setProperty("emojiStatusGenericEffectLoaded", !generic_frames.empty());
            return;
        }
        for (const auto& c : cells) {
            if (c && playback_key(c) == item.message && c->item.attachment_id == item.attachment &&
                c->item.document == item.document && render_size(c) == item.render_size) {
                c->frame = image;
                c->error = error;
                c->setProperty("stickerLoaded", !image.isNull());
                c->setToolTip(error.isEmpty() ? c->accessibleName() : error);
                c->update();
            }
        }
        const auto found = covers.find(item.message);
        if (found != covers.end() && found->second) {
            found->second->setIcon(QIcon(QPixmap::fromImage(image)));
            found->second->setIconSize(QSize(24, 24));
            found->second->setText({});
        }
    }
    bool owner_valid() const {
        return provider.backend && catalog && (!provider.owner_valid || provider.owner_valid());
    }
    bool valid() const {
        return owner->isVisible() && owner_valid() && (!provider.valid || provider.valid());
    }
    std::uint64_t change_sequence() const {
        return provider.status_catalog_mode ? provider.backend->emoji_status_catalog_change_sequence()
                                            : provider.backend->sticker_catalog_change_sequence();
    }
    QSize render_size(StickerCell* c) const {
        const auto size = c->logical_frame_size();
        return QSize(std::max(1, qRound(size.width() * owner->devicePixelRatioF())),
                     std::max(1, qRound(size.height() * owner->devicePixelRatioF())));
    }
    void clear() {
        playback->clear();
        covers.clear();
        cells.clear();
        sections.clear();
        while (auto* i = grid->takeAt(0)) {
            delete i->widget();
            delete i;
        }
        while (auto* i = footer_layout->takeAt(0)) {
            delete i->widget();
            delete i;
        }
    }
    void stop() {
        ++generation;
        delay.stop();
        busy = action_busy = false;
        status_pending = false;
        status_message.clear();
        body->setEnabled(true);
        footer->setEnabled(true);
        if (catalog) {
            catalog->invalidate();
        }
        clear();
        status_recent_ids.clear();
        clear_status_metadata();
        owner->setProperty("emojiStatusCatalogRevision", QVariant());
    }
    QSize generic_render_size() const {
        const int side = std::clamp(qRound(64 * owner->devicePixelRatioF()), 1, 512);
        return QSize(side, side);
    }
    std::string playback_key(const StickerCell* cell) const {
        return cell->property("emojiStatusCollectibleId").isValid()
            ? "collectible-preview:" + cell->item.id : cell->item.id;
    }
    void clear_status_metadata() {
        generic_effects.clear();
        generic_frames.clear();
        requested_generic_effect.clear();
        owned_collectibles.clear();
        status_choices.clear();
        owner->setProperty("emojiStatusGenericEffectCount", 0);
        owner->setProperty("emojiStatusGenericEffectLoaded", false);
        owner->setProperty("emojiStatusCollectibleCount", 0);
        owner->setProperty("emojiStatusCollectibleChoiceCount", 0);
        owner->setProperty("emojiStatusCollectibleRevision", QVariant());
    }
    // Retire covered work too: a dropped debounce/reply must be reloadable
    // when selection becomes valid again, without weakening actor ownership.
    void suspend() {
        stop();
        active = false;
    }
    void load(bool append) {
        const QPointer<NativeStickerPanel> current_owner(owner);
        const bool current = valid();
        if (!current_owner) {
            return;
        }
        if (!current) {
            suspend();
            return;
        }
        if (action_busy || status_pending) {
            return;
        }
        observed_change_sequence = change_sequence();
        auto request = append ? catalog->more() : std::optional(catalog->begin(query.toStdString(), set_id));
        if (!request) {
            return;
        }
        active = true;
        busy = true;
        state->setText(QObject::tr("Loading..."));
        state->show();
        if (!append) {
            ++generation;
            clear();
            clear_status_metadata();
        }
        const auto gen = generation;
        const auto backend = provider.backend;
        const bool status_feed = provider.status_catalog_mode && set_id.empty() && !append;
        const bool status_mode = provider.status_catalog_mode && set_id.empty();
        const auto inherited_effects = provider.status_context ? provider.status_generic_effects
            : std::vector<media::StickerItem>();
        const QPointer<NativeStickerPanel> life(owner);
        QThreadPool::globalInstance()->start([life, backend, request = *request, gen, status_feed, status_mode,
                                                inherited_effects, append] {
            media::StickerPage result;
            result.request = request;
            std::set<std::string> owned_recent;
            int status_revision = -1;
            media::EmojiStatusLists effects;
            effects.generic_effects = inherited_effects;
            std::vector<media::OwnedEmojiStatusCollectible> owned;
            std::vector<media::EmojiStatusRecentEntry> recent_entries;
            std::uint64_t owned_revision = 0;
            try {
                const auto statuses = status_feed ? backend->emoji_status_catalog(request.actor)
                    : telegram_like::client::backend::EmojiStatusCatalog{};
                result = backend->sticker_catalog_query(request);
                if (status_mode && result.state == media::StickerCatalogState::Ready) {
                    std::erase_if(result.groups, [](const auto& group) {
                        return group.kind != media::StickerGroupKind::Pack;
                    });
                }
                if (status_feed) {
                    const auto composed = statuses.ok ? media::compose_emoji_status_items(statuses.lists) : std::nullopt;
                    if (!composed || !media::valid_emoji_status_recent(statuses.recent_statuses, statuses.collectibles, statuses.lists)
                            || (statuses.status.collectible && !media::valid_emoji_status_recent(
                                {{std::nullopt, statuses.status.collectible}}, statuses.collectibles, statuses.lists))
                            || (!statuses.collectibles.empty() && !statuses.collectibles_revision)
                            || statuses.collectibles_revision > 9007199254740991ULL
                            || result.state != media::StickerCatalogState::Ready
                            || statuses.scope != result.scope || statuses.revision != result.revision) {
                        result.state = media::StickerCatalogState::Unavailable;
                        result.groups.clear();
                        result.next_offset.clear();
                        result.error = "The emoji status catalogue could not be loaded. Open the panel again.";
                    } else {
                        effects.generic_effects = statuses.lists.generic_effects;
                        owned = statuses.collectibles;
                        recent_entries = compose_status_choices(statuses);
                        owned_revision = statuses.collectibles_revision;
                        status_revision = statuses.status.revision;
                        for (const auto& item : statuses.lists.recent) {
                            owned_recent.insert(item.id);
                        }
                        auto featured = *composed;
                        const auto query = QString::fromStdString(request.query).trimmed();
                        if (!query.isEmpty()) {
                            std::erase_if(recent_entries, [&](const auto& entry) {
                                const auto text = entry.collectible
                                    ? entry.collectible->title + " " + entry.collectible->slug
                                    : entry.document->filename + " " + entry.document->document.sticker->alt;
                                return !QString::fromStdString(text).contains(query, Qt::CaseInsensitive);
                            });
                            std::erase_if(owned, [&](const auto& item) {
                                const auto text = QString::fromStdString(item.title + " " + item.slug
                                    + " " + item.model.document.sticker->alt);
                                return !text.contains(query, Qt::CaseInsensitive);
                            });
                            std::erase_if(featured, [&](const auto& item) {
                                const auto text = QString::fromStdString(item.filename + " " + item.document.sticker->alt);
                                return !text.contains(query, Qt::CaseInsensitive);
                            });
                        }
                        if (query.isEmpty() || !recent_entries.empty()) {
                            result.groups.insert(result.groups.begin(), {media::StickerGroupKind::Recent, {},
                                "Recent emoji", false, std::move(featured)});
                        }
                    }
                }
                if (!media::valid_emoji_status_lists(effects)) {
                    result.state = media::StickerCatalogState::Unavailable;
                    result.groups.clear();
                    result.next_offset.clear();
                    result.error = "The status effect catalogue could not be loaded.";
                }
            } catch (const std::exception&) {
                result.state = media::StickerCatalogState::Unavailable;
                result.groups.clear();
                result.next_offset.clear();
                result.error = "Stickers could not be loaded.";
            }
            QMetaObject::invokeMethod(
                qApp,
                [life, gen, status_feed, status_revision, append, effects = std::move(effects.generic_effects),
                    owned_recent = std::move(owned_recent), owned = std::move(owned), owned_revision,
                    recent_entries = std::move(recent_entries),
                    result = std::move(result)] {
                    if (!life) {
                        return;
                    }
                    auto& s = *life->impl_;
                    if (gen != s.generation) {
                        return;
                    }
                    if (!s.valid()) {
                        s.suspend();
                        return;
                    }
                    s.busy = false;
                    if (!s.catalog->accept(result)) {
                        s.catalog->invalidate();
                        s.clear_status_metadata();
                        s.clear();
                        s.state->setText(QObject::tr("Sticker results changed. Search again."));
                        s.state->show();
                        return;
                    }
                    if (status_feed) {
                        s.status_recent_ids = std::move(owned_recent);
                        s.owner->setProperty("emojiStatusCatalogRevision", status_revision);
                    }
                    if (!append) {
                        s.clear_status_metadata();
                        if (s.catalog->page().state == media::StickerCatalogState::Ready) {
                            s.generic_effects = std::move(effects);
                            s.owned_collectibles = std::move(owned);
                            s.status_choices = std::move(recent_entries);
                            s.owner->setProperty("emojiStatusCollectibleChoiceCount", int(std::count_if(
                                s.status_choices.begin(), s.status_choices.end(), [](const auto& entry) {
                                    return entry.collectible.has_value();
                                })));
                            s.owner->setProperty("emojiStatusGenericEffectCount", int(s.generic_effects.size()));
                            s.owner->setProperty("emojiStatusCollectibleCount", int(s.owned_collectibles.size()));
                            s.owner->setProperty("emojiStatusCollectibleRevision", QVariant::fromValue<qulonglong>(owned_revision));
                        }
                    }
                    s.render();
                },
                Qt::QueuedConnection);
        });
    }
    StickerCell* make_collectible_cell(QWidget* section, const media::OwnedEmojiStatusCollectible& item) {
        auto* cell = new StickerCell(section);
        cell->item = item.model;
        cell->collectible = item;
        cell->maximum_frame_side = 28;
        cell->setObjectName("emojiStatusCollectibleItem");
        cell->setProperty("stickerId", QString::fromStdString(item.model.id));
        cell->setProperty("emojiStatusCollectibleId", QString::fromStdString(item.id));
        cell->setProperty("emojiStatusCollectiblePreview", !bool(provider.collectible_selected));
        cell->setAccessibleName(QString::fromStdString(item.title));
        cell->setToolTip(cell->accessibleName());
        cell->setEnabled(bool(provider.collectible_selected));
        const auto gen = generation;
        const auto select_owned = [this, gen, cell = QPointer<StickerCell>(cell), item](std::optional<int> duration) {
            if (!cell || gen != generation || !valid() || busy || action_busy || status_pending
                    || cell->frame.isNull() || !provider.collectible_selected) {
                return;
            }
            auto intent = provider.prepare_send ? provider.prepare_send(NativeStickerSendMode::Normal)
                : std::optional<NativeStickerSendIntent>(NativeStickerSendIntent{});
            if (!intent) {
                return;
            }
            const auto size = cell->logical_frame_size();
            intent->status_origin_global = QRect(cell->mapToGlobal(
                QPoint((cell->width() - size.width()) / 2, (cell->height() - size.height()) / 2)), size);
            intent->status_duration_seconds = duration;
            provider.collectible_selected(item, cell->frame, std::move(*intent));
        };
        QObject::connect(cell, &QPushButton::clicked, owner, [select_owned] { select_owned(std::nullopt); });
        if (provider.status_context && provider.collectible_selected) {
            cell->setContextMenuPolicy(Qt::CustomContextMenu);
            QObject::connect(cell, &QWidget::customContextMenuRequested, owner,
                    [this, cell = QPointer<StickerCell>(cell), gen, select_owned](QPoint position) {
                if (!cell || gen != generation || !valid() || busy || action_busy || status_pending) {
                    return;
                }
                auto* menu = new QMenu(cell);
                menu->setObjectName("stickerCatalogMenu");
                menu->setAttribute(Qt::WA_DeleteOnClose);
                for (const auto& [seconds, label] : {
                        std::pair{3600, "Set Status for 1 hour"}, {28800, "Set Status for 8 hours"},
                        {86400, "Set Status for 1 day"}, {604800, "Set Status for 1 week"}, {-1, "Custom"}}) {
                    auto* action = menu->addAction(QObject::tr(label));
                    action->setObjectName("stickerStatusDuration" + QString::number(seconds));
                    QObject::connect(action, &QAction::triggered, owner,
                        [select_owned, seconds] { select_owned(seconds); });
                }
                menu->popup(cell->mapToGlobal(position));
            });
        }
        return cell;
    }
    void render() {
        clear();
        const auto& page = catalog->page();
        const bool ready = page.state == media::StickerCatalogState::Ready;
        state->setVisible(!ready || (page.groups.empty() && owned_collectibles.empty()) || !status_message.isEmpty());
        state->setText(!status_message.isEmpty() ? status_message
                       : !ready         ? QObject::tr("Stickers are unavailable for this account service.")
                       : !set_id.empty() ? QObject::tr("Sticker set not found.")
                                         : QObject::tr("No stickers found"));
        int row = 0;
        bool recent = false;
        for (const auto& group : page.groups) {
            auto* header = new QLabel(QString::fromStdString(group.title), body);
            header->setFixedHeight(33);
            header->setContentsMargins(3, 0, 0, 0);
            header->setObjectName("stickerCatalogHeader");
            grid->addWidget(header, row++, 0, 1, 1);
            auto* section = new QWidget(body);
            auto* local = new QGridLayout(section);
            local->setContentsMargins(0, 0, 0, 0);
            local->setSpacing(0);
            grid->addWidget(section, row++, 0);
            std::vector<QWidget*> members;
            const bool featured = provider.status_catalog_mode && set_id.empty()
                && group.kind == media::StickerGroupKind::Recent;
            if (featured && query.trimmed().isEmpty()) {
                auto* clear = new QPushButton(section);
                clear->setObjectName("emojiStatusCatalogClear");
                clear->setAccessibleName(QObject::tr("Remove Status"));
                clear->setToolTip(clear->accessibleName());
                clear->setFlat(true);
                clear->setIcon(desktop_assets::native_icon("settings_premium", 28,
                    owner->palette().color(QPalette::WindowText)));
                clear->setIconSize(QSize(28, 28));
                members.push_back(clear);
                QObject::connect(clear, &QPushButton::clicked, owner, [this] {
                    if (valid() && !busy && !action_busy && !status_pending && provider.clear_status) {
                        for (auto* flight : owner->window()->findChildren<QWidget*>("nativeEmojiStatusFlight")) {
                            flight->close();
                        }
                        provider.clear_status();
                    }
                });
            }
            std::vector<media::EmojiStatusRecentEntry> choices;
            if (featured) {
                choices = status_choices;
            } else {
                for (const auto& item : group.items) {
                    choices.push_back({item, std::nullopt});
                }
            }
            for (const auto& choice : choices) {
                if (choice.collectible) {
                    auto* c = make_collectible_cell(section, *choice.collectible);
                    c->setObjectName("emojiStatusTypedRecentItem");
                    c->setProperty("statusFeatured", true);
                    c->setProperty("emojiStatusTypedRecent", true);
                    cells.push_back(c);
                    members.push_back(c);
                    continue;
                }
                const auto& item = *choice.document;
                auto* c = new StickerCell(section);
                c->item = item;
                c->setObjectName("stickerCatalogItem");
                c->setProperty("stickerId", QString::fromStdString(item.id));
                c->setProperty("stickerGroup", int(group.kind));
                c->setProperty("statusFeatured", featured);
                c->setProperty("statusRecent", featured && status_recent_ids.contains(item.id));
                c->maximum_frame_side = provider.status_catalog_mode ? 28 : 0;
                c->setAccessibleName(QString::fromStdString(
                    item.document.sticker->alt.empty() ? item.filename : item.document.sticker->alt));
                c->setToolTip(c->accessibleName());
                cells.push_back(c);
                members.push_back(c);
                QObject::connect(c, &QPushButton::clicked, owner, [this, c = QPointer<StickerCell>(c)] {
                    if (c) {
                        select(c->item.id, NativeStickerSendMode::Normal, std::nullopt, c);
                    }
                });
                c->setContextMenuPolicy(Qt::CustomContextMenu);
                QObject::connect(
                    c, &QWidget::customContextMenuRequested, owner,
                    [this, c = QPointer<StickerCell>(c), kind = group.kind](QPoint position) {
                        if (!c || !valid() || busy || action_busy || status_pending || !catalog->find(c->item.id)) {
                            return;
                        }
                        auto* menu = new QMenu(c);
                        menu->setObjectName("stickerCatalogMenu");
                        menu->setAttribute(Qt::WA_DeleteOnClose);
                        const auto item = c->item;
                        menu->ensurePolished();
                        const auto ink = menu->palette().color(QPalette::Text);
                        if (provider.status_context
                                && provider.set_kind == media::StickerSetKind::CustomEmoji) {
                            for (const auto& [seconds, label] : {
                                    std::pair{3600, "Set Status for 1 hour"}, {28800, "Set Status for 8 hours"},
                                    {86400, "Set Status for 1 day"}, {604800, "Set Status for 1 week"}, {-1, "Custom"}}) {
                                auto* action = menu->addAction(QObject::tr(label));
                                action->setObjectName("stickerStatusDuration" + QString::number(seconds));
                                QObject::connect(action, &QAction::triggered, owner,
                                    [this, c, id = item.id, seconds] {
                                        select(id, NativeStickerSendMode::Normal, seconds, c);
                                    });
                            }
                            menu->addSeparator();
                        }
                        if (provider.prepare_send && provider.selected) {
                            if (provider.silent_allowed) {
                                auto* quiet = menu->addAction(desktop_assets::native_icon("mute", 24, ink),
                                                              QObject::tr("Send without sound"));
                                quiet->setObjectName("stickerCatalogSilent");
                                QObject::connect(quiet, &QAction::triggered, owner, [this, item] {
                                    const auto* current = catalog->find(item.id);
                                    if (current && *current == item) {
                                        select(item.id, NativeStickerSendMode::Silent);
                                    }
                                });
                            }
                            if (provider.schedule_allowed) {
                                auto* schedule = menu->addAction(
                                    desktop_assets::native_icon("send_schedule", 24, ink),
                                    QObject::tr(provider.reminder ? "Set a reminder" : "Schedule message"));
                                schedule->setObjectName("stickerCatalogSchedule");
                                QObject::connect(schedule, &QAction::triggered, owner, [this, item] {
                                    const auto* current = catalog->find(item.id);
                                    if (current && *current == item) {
                                        select(item.id, NativeStickerSendMode::Schedule);
                                    }
                                });
                            }
                        }
                        auto* fave = menu->addAction(
                            desktop_assets::application_grayscale_icon(
                                item.favorite ? ":/application/stickers/unfavorite" : ":/application/stickers/favorite",
                                ink),
                            item.favorite ? QObject::tr("Remove from Favorites") : QObject::tr("Add to Favorites"));
                        fave->setObjectName("stickerCatalogFavorite");
                        QObject::connect(fave, &QAction::triggered, owner, [this, item] {
                            act(media::StickerActionKind::SetFavorite, item.id, !item.favorite);
                        });
                        if (!item.document.sticker->set_id.empty()) {
                            auto* pack = menu->addAction(desktop_assets::native_icon("power_stickers", 24, ink),
                                provider.set_kind == media::StickerSetKind::CustomEmoji
                                    ? QObject::tr("View Emoji Set") : QObject::tr("View Sticker Set"));
                            pack->setObjectName("stickerCatalogSet");
                            QObject::connect(pack, &QAction::triggered, owner,
                                             [this, id = item.document.sticker->set_id] { open_set(id); });
                        }
                        if (kind == media::StickerGroupKind::Recent
                                && (!provider.status_catalog_mode || status_recent_ids.contains(item.id))) {
                            auto* remove = menu->addAction(desktop_assets::native_icon("delete", 24, ink),
                                                           QObject::tr("Remove from Recent"));
                            remove->setObjectName("stickerCatalogRemoveRecent");
                            QObject::connect(remove, &QAction::triggered, owner, [this, id = item.id] {
                                act(media::StickerActionKind::RemoveRecent, id, false);
                            });
                        }
                        menu->popup(c->mapToGlobal(position));
                    });
            }
            sections.push_back({section, std::move(members)});
            if (group.kind != media::StickerGroupKind::Pack && recent) {
                continue;
            }
            auto* button = new StickerFooterButton(footer);
            button->setObjectName("stickerCatalogSection");
            button->setFixedSize(30, 28);
            button->setFlat(true);
            button->setToolTip(QString::fromStdString(group.title));
            if (group.kind != media::StickerGroupKind::Pack) {
                recent = true;
                button->setIcon(
                    desktop_assets::native_icon("emoji_recent", 24, owner->palette().color(QPalette::Text)));
            } else if (!group.items.empty()) {
                button->setText(QString::fromStdString(group.items.front().document.sticker->alt));
                button->setProperty("stickerCover", QString::fromStdString(group.items.front().id));
                covers[group.items.front().id] = button;
            }
            footer_layout->addWidget(button);
            QObject::connect(button, &QPushButton::clicked, owner, [this, header = QPointer<QWidget>(header)] {
                if (header) {
                    scroll->ensureWidgetVisible(header, 0, 0);
                }
            });
        }
        if (provider.status_catalog_mode && set_id.empty() && !owned_collectibles.empty()) {
            auto* header = new QLabel(QObject::tr("Collectibles"), body);
            header->setObjectName("emojiStatusCollectiblesHeader");
            header->setFixedHeight(33);
            header->setContentsMargins(3, 0, 0, 0);
            grid->addWidget(header, row++, 0);
            auto* section = new QWidget(body);
            auto* local = new QGridLayout(section);
            local->setContentsMargins(0, 0, 0, 0);
            local->setSpacing(0);
            local->setAlignment(Qt::AlignTop | Qt::AlignLeft);
            grid->addWidget(section, row++, 0);
            std::vector<QWidget*> members;
            for (const auto& item : owned_collectibles) {
                auto* cell = make_collectible_cell(section, item);
                cells.push_back(cell);
                members.push_back(cell);
            }
            sections.push_back({section, std::move(members)});
            auto* button = new StickerFooterButton(footer);
            button->setObjectName("emojiStatusCollectiblesTab");
            button->setFixedSize(30, 28);
            button->setFlat(true);
            button->setAccessibleName(QObject::tr("Collectibles"));
            button->setToolTip(button->accessibleName());
            button->setProperty("stickerCover", QString::fromStdString(owned_collectibles.front().model.id));
            covers["collectible-preview:" + owned_collectibles.front().model.id] = button;
            footer_layout->addWidget(button);
            QObject::connect(button, &QPushButton::clicked, owner, [this, header = QPointer<QWidget>(header)] {
                if (header) {
                    scroll->ensureWidgetVisible(header, 0, 0);
                }
            });
        }
        footer_layout->addStretch();
        relayout();
        QTimer::singleShot(0, owner, [this] {
            sync();
            paginate();
        });
    }
    void relayout() {
        const int columns = provider.status_catalog_mode
            ? std::clamp((scroll->viewport()->width() - 22) / 37, 1, 8)
            : std::max(1, (scroll->viewport()->width() - 11) / 64);
        const int size = std::max(1, (scroll->viewport()->width() - 22) / columns);
        for (const auto& [section, members] : sections) {
            auto* layout = qobject_cast<QGridLayout*>(section->layout());
            for (int i = 0; i < int(members.size()); ++i) {
                members[i]->setFixedSize(size, size);
                layout->addWidget(members[i], i / columns, i % columns);
            }
        }
    }
    void sync() {
        std::vector<animation::StickerPlaybackItem> visible;
        if (valid()) {
            for (const auto& c : cells) {
                if (c &&
                    QRect(c->mapTo(scroll->viewport(), QPoint()), c->size()).intersects(scroll->viewport()->rect())) {
                    visible.push_back(
                        {playback_key(c), c->item.attachment_id, c->item.mime_type, c->item.document, render_size(c)});
                }
            }
        }
        // Footer covers are visible media too, even when their pack is far
        // below the viewport. Reuse the same owned frame and bounded player.
        if (valid() && footer_scroll->isVisible()) {
            for (auto* button : footer->findChildren<QPushButton*>()) {
                const auto id = button->property("stickerCover").toString();
                if (id.isEmpty() || !QRect(button->mapTo(footer_scroll->viewport(), QPoint()), button->size())
                                         .intersects(footer_scroll->viewport()->rect())) {
                    continue;
                }
                for (const auto& c : cells) {
                    if (c && c->item.id == id.toStdString()
                            && c->property("emojiStatusCollectibleId").isValid()
                                == (button->objectName() == "emojiStatusCollectiblesTab")) {
                        visible.push_back(
                            {playback_key(c), c->item.attachment_id, c->item.mime_type, c->item.document, render_size(c)});
                        break;
                    }
                }
            }
        }
        const bool modal = QApplication::activeModalWidget() && QApplication::activeModalWidget() != owner->window();
        if (valid() && !generic_effects.empty()) {
            for (const auto& effect : generic_effects) {
                if (effect.id == generic_effects.front().id || effect.id == requested_generic_effect) {
                    visible.push_back({effect.id, effect.attachment_id, effect.mime_type,
                        effect.document, generic_render_size()});
                }
            }
        }
        playback->synchronize({provider.backend, "sticker-selector", provider.actor, set_id, generation},
                              std::move(visible), valid() && !modal,
                              native_animation_allowed(provider.set_kind == media::StickerSetKind::CustomEmoji
                                  ? NativeAnimationCategory::EmojiPanel : NativeAnimationCategory::StickersPanel), true);
    }
    void paginate() {
        if (!valid() || busy || delay.isActive() || catalog->page().next_offset.empty()) {
            return;
        }
        const int height = scroll->viewport()->height();
        if (height > 0 && scroll->verticalScrollBar()->value() + height > body->height() - height * 4) {
            load(true);
        }
    }
    void act(media::StickerActionKind kind, const std::string& id, bool enabled) {
        if (!valid() || action_busy || status_pending) {
            return;
        }
        const auto& p = catalog->page();
        if (p.state != media::StickerCatalogState::Ready) {
            return;
        }
        // A background page read must not discard a deliberate user action.
        // Its already known scope/revision is revalidated atomically by provider.
        if (busy) {
            ++generation;
            busy = false;
        }
        const media::StickerAction action{provider.actor, p.scope, id, p.revision, kind, enabled};
        action_busy = true;
        const auto gen = generation;
        const auto backend = provider.backend;
        const QPointer<NativeStickerPanel> life(owner);
        QThreadPool::globalInstance()->start([life, backend, action, gen] {
            media::StickerActionResult result;
            try {
                result = backend->sticker_catalog_action(action);
            } catch (const std::exception&) {
                result.error = "Sticker action failed.";
            }
            QMetaObject::invokeMethod(
                qApp,
                [life, gen, result] {
                    if (!life) {
                        return;
                    }
                    auto& s = *life->impl_;
                    if (gen != s.generation) {
                        return;
                    }
                    if (!s.valid()) {
                        s.suspend();
                        return;
                    }
                    s.action_busy = false;
                    if (result.status == media::StickerActionStatus::Applied) {
                        s.load(false);
                    } else {
                        s.state->setText(QString::fromStdString(result.error.empty() ? "Sticker action is unavailable."
                                                                                     : result.error));
                        s.state->show();
                    }
                },
                Qt::QueuedConnection);
        });
    }
    void select(const std::string& id, NativeStickerSendMode mode = NativeStickerSendMode::Normal,
            std::optional<int> status_duration_seconds = std::nullopt, StickerCell* source = nullptr) {
        if (!valid() || busy || action_busy || status_pending || !catalog->find(id)) {
            return;
        }
        auto intent = provider.prepare_send ? provider.prepare_send(mode)
                                            : std::optional<NativeStickerSendIntent>(NativeStickerSendIntent{});
        if (!intent) {
            return;
        }
        intent->status_duration_seconds = status_duration_seconds;
        if (provider.status_context && !generic_effects.empty()) {
            const auto index = QRandomGenerator::global()->bounded(quint32(generic_effects.size()));
            requested_generic_effect = generic_effects[index].id;
            auto selected = index;
            for (std::size_t offset = 0; offset < generic_effects.size(); ++offset) {
                const auto candidate = (index + offset) % generic_effects.size();
                if (generic_frames.contains(generic_effects[candidate].id)) {
                    selected = quint32(candidate);
                    break;
                }
            }
            intent->status_generic_effect = generic_effects[selected];
            std::erase_if(generic_frames, [&](const auto& entry) {
                return entry.first != generic_effects.front().id && entry.first != requested_generic_effect;
            });
            sync();
        }
        const auto queued = std::move(intent->queued);
        intent->queued = [queued, backend = provider.backend, actor = provider.actor, id,
                            set_kind = provider.set_kind] {
            if (queued) {
                queued();
            }
            record_recent_selection(backend, actor, id, set_kind);
        };
        const auto item = *catalog->find(id);
        const auto& p = catalog->page();
        const auto scope = p.scope, actor = provider.actor;
        const auto revision = p.revision, gen = generation;
        const auto backend = provider.backend;
        QImage poster;
        if (source && source->item.id == id && source->isVisible() && !source->frame.isNull()) {
            poster = source->frame;
            if (provider.status_context) {
                const auto size = source->logical_frame_size();
                const auto offset = QPoint((source->width() - size.width()) / 2,
                    (source->height() - size.height()) / 2);
                intent->status_origin_global = QRect(source->mapToGlobal(offset), size);
            }
        } else {
            for (const auto& c : cells) {
                if (c && c->item.id == id) {
                    poster = c->frame;
                    break;
                }
            }
        }
        if (poster.isNull()) {
            return;
        }
        action_busy = true;
        const QPointer<NativeStickerPanel> life(owner);
        QThreadPool::globalInstance()->start([life, backend, item, scope, actor, revision, gen, poster,
                                              intent = *intent] {
            QByteArray bytes;
            try {
                const auto fresh = backend->sticker_catalog_item(actor, scope, revision, item.id);
                if (fresh && *fresh == item) {
                    auto data = backend->fetch_attachment(item.attachment_id);
                    if (data.ok && data.attachment_id == item.attachment_id && data.mime_type == item.mime_type &&
                        data.content.size() == item.size_bytes && data.content.size() <= media::maximum_sticker_bytes) {
                        bytes = QByteArray(data.content.data(), qsizetype(data.content.size()));
                    }
                }
            } catch (const std::exception&) {
            }
            QMetaObject::invokeMethod(
                qApp,
                [life, item, gen, poster, intent, bytes = std::move(bytes)] {
                    if (!life) {
                        return;
                    }
                    auto& s = *life->impl_;
                    if (gen != s.generation) {
                        return;
                    }
                    if (!s.valid()) {
                        s.suspend();
                        return;
                    }
                    s.action_busy = false;
                    const auto* current = s.catalog->find(item.id);
                    if (bytes.isEmpty() || !current || *current != item) {
                        s.state->setText(QObject::tr("Sticker results changed. Open the panel again."));
                        s.state->show();
                        return;
                    }
                    const auto callback = s.provider.selected;
                    if (callback) {
                        callback(item, bytes, poster, intent);
                    }
                },
                Qt::QueuedConnection);
        });
    }
    void open_set(const std::string& id) {
        if (!valid() || busy || action_busy || status_pending || id.empty()) {
            return;
        }
        auto nested = provider;
        nested.status_generic_effects = generic_effects;
        auto* dialog = NativeStickerPanel::make_set_dialog(owner, id, std::move(nested));
        if (!dialog) {
            return;
        }
        QObject::connect(dialog, &QDialog::finished, owner, [this] {
            QTimer::singleShot(0, owner, [this] {
                if (valid()) {
                    load(false);
                }
            });
        });
        if (provider.present_dialog) {
            provider.present_dialog(dialog);
        } else {
            dialog->show();
        }
    }
};
QDialog* NativeStickerPanel::make_set_dialog(QWidget* owner, const std::string& id, NativeStickerProvider provider) {
    if (!owner || id.empty()) {
        return nullptr;
    }
    auto* dialog = new QDialog(owner->window());
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setObjectName("stickerSetModal");
    const bool custom = provider.set_kind == media::StickerSetKind::CustomEmoji;
    dialog->setWindowTitle(custom ? QObject::tr("Emoji Set") : QObject::tr("Sticker Set"));
    auto* layout = new QVBoxLayout(dialog);
    auto* panel = new NativeStickerPanel(dialog);
    panel->impl_->set_id = id;
    panel->impl_->footer_scroll->hide();
    layout->addWidget(panel, 1);
    const QPointer<QWidget> parent(owner);
    const QPointer<NativeStickerPanel> child(panel);
    const QPointer<QDialog> page(dialog);
    const auto owner_check = provider.owner_valid ? provider.owner_valid : provider.valid;
    auto nested = provider;
    nested.valid = [parent, page, owner_check] {
        return parent && page && page->isVisible() && (!owner_check || owner_check());
    };
    nested.owner_valid = nested.valid;
    auto selected = nested.selected;
    nested.selected = [page, selected, keep_open = nested.keep_status_set_open](
            auto item, auto bytes, auto image, auto intent) {
        if (page && !keep_open) {
            page->accept();
        }
        if (selected) {
            selected(std::move(item), std::move(bytes), std::move(image), std::move(intent));
        }
    };
    panel->configure(std::move(nested));
    auto* toggle = new QPushButton(custom ? QObject::tr("Add emoji") : QObject::tr("Add stickers"));
    toggle->setObjectName("stickerSetInstall");
    toggle->setEnabled(false);
    layout->addWidget(toggle);
    auto* close = new QPushButton(QObject::tr("Close"));
    layout->addWidget(close);
    QObject::connect(close, &QPushButton::clicked, dialog, &QDialog::reject);
    auto* guard = new QTimer(dialog);
    guard->setInterval(100);
    QObject::connect(guard, &QTimer::timeout, dialog, [parent, child, page, toggle, owner_check, custom] {
        if (!parent || (owner_check && !owner_check())) {
            if (page) {
                page->reject();
            }
            return;
        }
        if (!child) {
            return;
        }
        const auto& p = child->impl_->catalog->page();
        toggle->setEnabled(p.state == media::StickerCatalogState::Ready && !p.groups.empty() &&
                           !child->impl_->action_busy && !child->impl_->busy && !child->impl_->status_pending);
        if (!p.groups.empty()) {
            toggle->setText(p.groups.front().installed
                ? (custom ? QObject::tr("Remove emoji") : QObject::tr("Remove Stickers"))
                : (custom ? QObject::tr("Add emoji") : QObject::tr("Add stickers")));
        }
    });
    guard->start();
    QObject::connect(toggle, &QPushButton::clicked, panel, [child, id] {
        if (!child || child->impl_->catalog->page().groups.empty()) {
            return;
        }
        const bool installed = child->impl_->catalog->page().groups.front().installed;
        child->impl_->act(media::StickerActionKind::SetInstalled, id, !installed);
    });
    dialog->resize(360, 420);
    return dialog;
}
NativeStickerPanel::NativeStickerPanel(QWidget* parent) : QWidget(parent), impl_(std::make_unique<Impl>(this)) {}
NativeStickerPanel::~NativeStickerPanel() {
    impl_->playback->clear();
}
void NativeStickerPanel::configure(NativeStickerProvider p) {
    impl_->stop();
    impl_->provider = std::move(p);
    impl_->catalog = std::make_unique<media::StickerCatalog>(impl_->provider.actor, impl_->provider.set_kind);
    impl_->active = false;
    if (isVisible()) {
        impl_->load(false);
    }
}
void NativeStickerPanel::setQuery(QString q) {
    if (impl_->status_pending || q == impl_->query) {
        return;
    }
    impl_->stop();
    impl_->query = std::move(q);
    impl_->active = true;
    impl_->state->setText(tr("Loading..."));
    impl_->state->show();
    if (isVisible()) {
        impl_->delay.start();
    }
}
void NativeStickerPanel::reload() {
    impl_->load(false);
}
void NativeStickerPanel::set_status_feedback(QString message, bool pending) {
    if (!impl_->provider.status_context) {
        return;
    }
    impl_->status_message = std::move(message);
    impl_->status_pending = pending;
    impl_->body->setEnabled(!pending);
    impl_->footer->setEnabled(!pending);
    impl_->state->setText(impl_->status_message);
    impl_->state->setVisible(!impl_->status_message.isEmpty());
}
void NativeStickerPanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    impl_->watch.start();
    impl_->load(false);
}
void NativeStickerPanel::hideEvent(QHideEvent* e) {
    impl_->watch.stop();
    impl_->stop();
    impl_->active = false;
    QWidget::hideEvent(e);
}
void NativeStickerPanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    impl_->relayout();
    impl_->sync();
}
} // namespace telegram_like::client::app_desktop
