#include "app_desktop/history/pinned_messages_widgets.h"

#include "app_desktop/design_tokens.h"
#include "app_desktop/desktop_assets.h"

#include <QAction>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLinearGradient>
#include <QPainter>
#include <QResizeEvent>
#include <QScrollBar>
#include <QTimer>
#include <QTransform>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace telegram_like::client::app_desktop {

PinnedMessagesBar::PinnedMessagesBar(QWidget* parent) : QPushButton(parent) {
    setFixedHeight(49);
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
    action_ = new QToolButton(this);
    action_->setObjectName("pinnedMessagesAction");
    action_->setFixedSize(49, 49);
    action_->setIconSize(QSize(24, 24));
    action_->setCursor(Qt::PointingHandCursor);
    action_->setStyleSheet("QToolButton {border:none;background:transparent;padding:0;min-width:49px;min-height:49px;}");
    connect(action_, &QToolButton::clicked, this, [this] {
        if (action_requested) {
            action_requested();
        }
    });
    set_position(0, 1);
}

void PinnedMessagesBar::set_position(int index, int count) {
    count_ = std::max(1, count);
    index_ = std::clamp(index, 0, count_ - 1);
    const auto title = count_ > 1 ? QStringLiteral("Show all pinned messages") : QStringLiteral("Unpin or hide pinned message");
    action_->setAccessibleName(title);
    action_->setToolTip(title);
    action_->setIcon(desktop_assets::native_icon(count_ > 1 ? "pinned_show_all" : "close", 24,
        QColor(design::active_theme().text_secondary)));
    setProperty("pinIndex", index_);
    setProperty("pinCount", count_);
    update();
}

void PinnedMessagesBar::resizeEvent(QResizeEvent* event) {
    QPushButton::resizeEvent(event);
    action_->move(width() - 49, 0);
}

void PinnedMessagesBar::paintEvent(QPaintEvent*) {
    const auto& theme = design::active_theme();
    const QColor background(underMouse() ? theme.hover : theme.surface);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.fillRect(rect(), background);
    const int shown = std::min(count_, 4);
    const qreal segment = (36.0 - (shown - 1) * 2.0) / shown;
    const qreal stride = segment + 2;
    const qreal total = count_ * segment + (count_ - 1) * 2;
    const qreal scroll = count_ < 5 || index_ < 2 ? 0
        : index_ >= count_ - 2 ? total - 36 : index_ * stride - (36 - segment) / 2;
    const int begin = std::max(0, int(std::floor((scroll - 6) / stride)));
    const int end = std::min(count_, int(std::floor((scroll + 42) / stride)) + 1);
    painter.save();
    painter.setClipRect(QRect(10, 0, 2, 48));
    painter.setPen(Qt::NoPen);
    const QColor active(theme.primary);
    QColor inactive(active);
    inactive.setAlpha(active.alpha() / 3);
    for (int index = begin; index < end; ++index) {
        painter.setBrush(index == index_ ? active : inactive);
        painter.drawRoundedRect(QRectF(10, 6 + index * stride - scroll, 2, segment), 1, 1);
    }
    if (count_ > 4) {
        const qreal gradient_size = std::ceil(segment * 2.5);
        const qreal first_scroll = 2 * stride - (36 - segment) / 2;
        const qreal last_scroll = (count_ - 3) * stride - (36 - segment) / 2;
        const qreal top = scroll >= first_scroll ? 0 : -gradient_size + gradient_size * scroll / first_scroll;
        const qreal bottom = scroll <= last_scroll ? 48
            : 48 + gradient_size * (scroll - last_scroll) / (total - 36 - last_scroll);
        QLinearGradient fade_top(0, top, 0, top + gradient_size);
        QColor transparent(background);
        transparent.setAlpha(0);
        fade_top.setColorAt(0, background);
        fade_top.setColorAt(1, transparent);
        painter.fillRect(QRectF(10, top, 2, gradient_size), fade_top);
        QLinearGradient fade_bottom(0, bottom - gradient_size, 0, bottom);
        fade_bottom.setColorAt(0, transparent);
        fade_bottom.setColorAt(1, background);
        painter.fillRect(QRectF(10, bottom - gradient_size, 2, gradient_size), fade_bottom);
    }
    painter.restore();
    QFont font("Open Sans");
    font.setPixelSize(13);
    font.setWeight(QFont::DemiBold);
    painter.setFont(font);
    painter.setPen(active);
    const int available = std::max(0, width() - 69);
    painter.drawText(QRect(20, 6, available, 19), Qt::AlignLeft | Qt::AlignTop,
        painter.fontMetrics().elidedText(text().section('\n', 0, 0), Qt::ElideRight, available));
    font.setWeight(QFont::Normal);
    painter.setFont(font);
    painter.setPen(QColor(theme.text_primary));
    painter.drawText(QRect(20, 25, available, 19), Qt::AlignLeft | Qt::AlignTop,
        painter.fontMetrics().elidedText(text().section('\n', 1), Qt::ElideRight, available));
}

PinnedMessagesView::PinnedMessagesView(QWidget* parent) : QWidget(parent) {
    setObjectName("pinnedMessagesView");
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    header_ = new QWidget(this);
    header_->setFixedHeight(54);
    auto* row = new QHBoxLayout(header_);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);
    back_ = new QToolButton(header_);
    back_->setObjectName("pinnedMessagesBack");
    back_->setAccessibleName("Back");
    back_->setFixedSize(54, 54);
    back_->setIconSize(QSize(24, 24));
    row->addWidget(back_);
    title_ = new QLabel(header_);
    title_->setObjectName("pinnedMessagesTitle");
    row->addWidget(title_, 1);
    search_ = new QLineEdit(header_);
    search_->setObjectName("pinnedMessagesSearch");
    search_->setPlaceholderText("Search");
    search_->setFrame(false);
    search_->hide();
    row->addWidget(search_, 1);
    search_button_ = new QToolButton(header_);
    search_button_->setObjectName("pinnedMessagesSearchButton");
    search_button_->setAccessibleName("Search pinned messages");
    search_button_->setFixedSize(48, 54);
    search_button_->setIconSize(QSize(24, 24));
    row->addWidget(search_button_);
    root->addWidget(header_);
    status_ = new QLabel(this);
    status_->setObjectName("pinnedMessagesStatus");
    status_->setAlignment(Qt::AlignCenter);
    status_->setMargin(16);
    root->addWidget(status_);
    retry_ = new QPushButton("Retry", this);
    retry_->setObjectName("pinnedMessagesRetry");
    root->addWidget(retry_);
    messages_ = new BubbleListView(this);
    messages_->setObjectName("pinnedMessagesHistory");
    root->addWidget(messages_, 1);
    results_ = new QListWidget(this);
    results_->setObjectName("pinnedMessagesSearchResults");
    results_->setFrameShape(QFrame::NoFrame);
    results_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    results_->setMouseTracking(true);
    results_->hide();
    root->addWidget(results_, 1);
    footer_ = new QPushButton(this);
    footer_->setObjectName("pinnedMessagesFooter");
    footer_->setFixedHeight(48);
    root->addWidget(footer_);
    search_footer_ = new QWidget(this);
    search_footer_->setObjectName("pinnedMessagesSearchFooter");
    search_footer_->setFixedHeight(48);
    auto* navigation = new QHBoxLayout(search_footer_);
    navigation->setContentsMargins(0, 0, 0, 0);
    navigation->setSpacing(0);
    const auto button = [&](const char* name, const char* label) {
        auto* control = new QToolButton(search_footer_);
        control->setObjectName(QString::fromLatin1(name));
        control->setAccessibleName(QString::fromUtf8(label));
        control->setToolTip(QString::fromUtf8(label));
        control->setFixedSize(48, 48);
        control->setIconSize(QSize(24, 24));
        navigation->addWidget(control);
        return control;
    };
    date_ = button("pinnedSearchDate", "Jump to date");
    sender_ = button("pinnedSearchSender", "Search by sender");
    search_count_ = new QPushButton(search_footer_);
    search_count_->setObjectName("pinnedSearchCount");
    search_count_->setAccessibleName("Show search results");
    navigation->addWidget(search_count_, 1);
    previous_ = button("pinnedSearchPrevious", "Previous result");
    next_ = button("pinnedSearchNext", "Next result");
    root->addWidget(search_footer_);
    search_footer_->hide();
    connect(back_, &QToolButton::clicked, this, [this] {
        if (searching_) {
            set_searching(false);
        } else if (back_requested) {
            back_requested();
        }
    });
    connect(retry_, &QPushButton::clicked, this, [this] { if (retry_requested) { retry_requested(); } });
    connect(messages_, &BubbleListView::userReadingPositionChanged, this, [this] {
        if (messages_->verticalScrollBar()->value() < 80 && older_requested) {
            older_requested();
        } else if (messages_->verticalScrollBar()->value() > messages_->verticalScrollBar()->maximum() - 80 && newer_requested) {
            newer_requested();
        }
    });
    connect(messages_, &BubbleListView::olderHistoryRequested, this, [this] {
        if (older_requested) {
            older_requested();
        }
    });
    connect(footer_, &QPushButton::clicked, this, [this] { if (footer_requested) { footer_requested(); } });
    connect(search_button_, &QToolButton::clicked, this, [this] { set_searching(true); });
    connect(date_, &QToolButton::clicked, this, [this] { if (date_requested) { date_requested(); } });
    connect(sender_, &QToolButton::clicked, this, [this] { if (sender_requested) { sender_requested(); } });
    connect(previous_, &QToolButton::clicked, this, [this] { step_search(1); });
    connect(next_, &QToolButton::clicked, this, [this] { step_search(-1); });
    connect(search_count_, &QPushButton::clicked, this, [this] {
        const bool show = !results_->isVisible();
        results_->setVisible(show);
        messages_->setVisible(!show);
    });
    connect(results_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (item) {
            focus_search(item->data(Qt::UserRole).toString().toStdString());
            results_->hide();
            messages_->show();
        }
    });
    connect(results_->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
        if (searching_ && results_->isVisible() && value >= results_->verticalScrollBar()->maximum() - 80
                && search_older_requested) {
            search_older_requested();
        }
    });
    auto* debounce = new QTimer(this);
    debounce->setSingleShot(true);
    debounce->setInterval(250);
    connect(search_, &QLineEdit::textChanged, debounce, [debounce] { debounce->start(); });
    connect(debounce, &QTimer::timeout, this, [this] {
        if (searching_ && search_requested) {
            search_requested(search_->text());
        }
    });
    connect(search_, &QLineEdit::returnPressed, this, [this] {
        if (search_requested) {
            search_requested(search_->text());
        }
    });
    auto* escape = new QAction(this);
    escape->setShortcut(QKeySequence(Qt::Key_Escape));
    escape->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    addAction(escape);
    connect(escape, &QAction::triggered, back_, &QToolButton::click);
}

void PinnedMessagesView::set_searching(bool active) {
    searching_ = active;
    title_->setVisible(!active);
    search_button_->setVisible(!active);
    search_->setVisible(active);
    search_footer_->setVisible(active);
    footer_->setVisible(!active);
    if (active) {
        messages_->clearMessageSelection();
        search_->setFocus();
        if (search_requested) {
            search_requested(search_->text());
        }
    } else {
        results_->hide();
        messages_->show();
        search_->clear();
        sender_id_.clear();
        search_->setPlaceholderText("Search");
        search_key_.clear();
        search_rows_.clear();
        search_message_.clear();
        messages_->setFocus();
    }
}

void PinnedMessagesView::set_sender(std::string sender, const QString& label) {
    sender_id_ = std::move(sender);
    search_->setPlaceholderText(sender_id_.empty() ? QStringLiteral("Search") : "Search from " + label);
    if (searching_ && search_requested) {
        search_requested(search_->text());
    }
}

void PinnedMessagesView::focus_search(const std::string& message) {
    search_message_ = message;
    update_search_navigation();
    if (!messages_->focusMessage(QString::fromStdString(message)) && search_focus_requested) {
        search_focus_requested(QString::fromStdString(message));
    }
}

void PinnedMessagesView::step_search(int direction) {
    const auto current = std::find_if(search_rows_.begin(), search_rows_.end(), [&](const auto& row) {
        return row.message_id == search_message_;
    });
    if (current == search_rows_.end()) {
        return;
    }
    const int index = static_cast<int>(current - search_rows_.begin()) + direction;
    if (index >= 0 && index < static_cast<int>(search_rows_.size())) {
        focus_search(search_rows_[index].message_id);
    } else if (index < 0 && search_first_index_ > 0 && search_older_requested) {
        search_pending_direction_ = -1;
        search_older_requested();
    } else if (index >= static_cast<int>(search_rows_.size())
            && search_first_index_ + static_cast<int>(search_rows_.size()) < search_total_ && search_newer_requested) {
        search_pending_direction_ = 1;
        search_newer_requested();
    }
}

void PinnedMessagesView::update_search_navigation() {
    const auto current = std::find_if(search_rows_.begin(), search_rows_.end(), [&](const auto& row) {
        return row.message_id == search_message_;
    });
    const int index = current == search_rows_.end() ? -1 : search_first_index_ + static_cast<int>(current - search_rows_.begin());
    search_count_->setText(index < 0 ? QStringLiteral("No results") : QString("%1 of %2").arg(search_total_ - index).arg(search_total_));
    search_count_->setEnabled(index >= 0);
    previous_->setEnabled(index >= 0 && index + 1 < search_total_);
    next_->setEnabled(index > 0);
}

void PinnedMessagesView::render(const PinnedMessagesController& controller, const PinnedMessagesContext& context,
                                const QHash<QString, QString>& names, const DesktopBubblePalette& palette,
                                const PinnedMessagesController* search) {
    const auto context_key = context.scope + "\n" + context.actor + "\n" + context.conversation;
    if (context_key != context_key_) {
        context_key_ = context_key;
        set_searching(false);
        results_->clear();
        messages_->clearMessageSelection(false);
        rendered_key_.clear();
    }
    const auto& theme = design::active_theme();
    setStyleSheet(QString("QWidget#pinnedMessagesView, QWidget#pinnedMessagesSearchFooter {background:%1;}"
        "QToolButton {border:none;background:transparent;} QLabel {color:%2;}"
        "QPushButton {color:%3;border:none;background:%1;font-size:13px;} QPushButton:hover {background:%4;}"
        "QLineEdit#pinnedMessagesSearch {border:none;border-radius:0;background:%1;color:%2;padding:0;font-size:13px;}"
        "QListWidget#pinnedMessagesSearchResults {background:%1;color:%2;border:none;font-size:13px;}"
        "QListWidget#pinnedMessagesSearchResults::item {padding:0;}")
        .arg(theme.surface, theme.text_primary, theme.primary, theme.hover));
    const QColor ink(theme.text_secondary);
    back_->setIcon(desktop_assets::native_icon("settings_back", 24, ink));
    search_button_->setIcon(desktop_assets::native_icon("search", 24, ink));
    date_->setIcon(desktop_assets::native_icon("send_schedule", 24, ink));
    sender_->setIcon(desktop_assets::native_icon("account", 24, ink));
    const auto down = desktop_assets::native_icon("calendar_down", 24, ink);
    next_->setIcon(down);
    previous_->setIcon(QIcon(down.pixmap(24, 24).transformed(QTransform().rotate(180))));
    const auto* metadata = controller.state().metadata();
    const auto* search_metadata = search ? search->state().metadata() : nullptr;
    if (search_metadata && (search_metadata->query.text_query != search_->text().toStdString()
            || search_metadata->query.sender_user_id != sender_id_)) {
        search_metadata = nullptr;
    }
    title_->setText(metadata ? QString("%1 pinned message%2").arg(metadata->count).arg(metadata->count == 1 ? "" : "s")
                            : QStringLiteral("Pinned messages"));
    title_->setStyleSheet("font-size:14px;font-weight:600;");
    const bool failed = !controller.error().empty() || (searching_ && search && !search->error().empty());
    status_->setText(failed ? QStringLiteral("Couldn't load pinned messages.")
        : controller.loading() ? QStringLiteral("Loading…") : QStringLiteral("No pinned messages found."));
    status_->setVisible(failed || !metadata || metadata->count == 0);
    retry_->setVisible(failed && !controller.loading() && (!search || !search->loading()));
    footer_->setVisible(!searching_ && metadata && metadata->count > 0);
    footer_->setEnabled(!controller.loading() && !controller.clearing());
    footer_->setText(metadata && metadata->can_manage
        ? QString("UNPIN ALL %1 MESSAGES").arg(metadata->count) : QStringLiteral("HIDE ALL"));
    const auto rows = controller.state().messages();
    std::string key = context.scope + "\n" + context.actor + "\n" + context.conversation + "\n";
    if (metadata) {
        key += metadata->page_token + ":" + std::to_string(metadata->conversation.version);
        key += ":" + metadata->query.around_message_id + ":" + std::to_string(metadata->query.around_created_at_ms);
        for (const auto& message : rows) {
            key += "\n" + message.message_id;
        }
    }
    messages_->setBubblePalette(palette);
    messages_->setSenderNames(names);
    if (key != rendered_key_) {
        store_.clear();
        store_.set_current_user(context.actor);
        store_.set_account_scope(context.scope);
        if (metadata) {
            backend::SyncResult snapshot;
            snapshot.ok = snapshot.full_snapshot = true;
            snapshot.conversations.push_back(metadata->conversation);
            snapshot.conversations.front().messages = rows;
            snapshot.conversations.front().full_snapshot = true;
            store_.apply_sync(snapshot);
            store_.set_selected_conversation(context.conversation);
        }
        messages_->setStore(&store_, context.actor);
        rendered_key_ = std::move(key);
        if (searching_ && !search_message_.empty()) {
            messages_->focusMessage(QString::fromStdString(search_message_));
        } else if (metadata && metadata->selected_message && (!metadata->query.around_message_id.empty()
                || metadata->query.around_created_at_ms)) {
            messages_->focusMessage(QString::fromStdString(metadata->selected_message->message_id));
        }
    }
    if (searching_ && search && search_metadata) {
        const auto found = search->state().messages();
        auto search_key = search_metadata->page_token + ":" + std::to_string(search_metadata->conversation.version);
        for (const auto& message : found) {
            search_key += "\n" + message.message_id;
        }
        if (search_key != search_key_) {
            const bool same_query = search_key_.starts_with(search_metadata->page_token + ":");
            const int scroll = results_->verticalScrollBar()->value();
            search_key_ = std::move(search_key);
            search_rows_ = found;
            search_first_index_ = search->state().first_index();
            search_total_ = search_metadata->matched_count;
            results_->clear();
            for (auto iterator = found.rbegin(); iterator != found.rend(); ++iterator) {
                const auto name = names.value(QString::fromStdString(iterator->sender_user_id), QString::fromStdString(iterator->sender_user_id));
                auto* item = new QListWidgetItem(name + "\n" + QString::fromStdString(iterator->text), results_);
                item->setData(Qt::UserRole, QString::fromStdString(iterator->message_id));
                item->setSizeHint(QSize(0, 62));
                if (decorate_search_result) {
                    decorate_search_result(item, *iterator);
                }
            }
            if (same_query) {
                results_->verticalScrollBar()->setValue(scroll);
            }
            if (!same_query) {
                search_message_.clear();
                search_pending_direction_ = 0;
            }
            if (search_message_.empty() && !found.empty()) {
                focus_search(found.back().message_id);
            } else if (search_pending_direction_) {
                const int direction = search_pending_direction_;
                search_pending_direction_ = 0;
                step_search(direction);
            }
            update_search_navigation();
        }
    } else if (searching_) {
        search_count_->setText(search && search->loading() ? "Loading…" : "No results");
        previous_->setEnabled(false);
        next_->setEnabled(false);
    }
}

void PinnedMessagesView::set_selection_header(QWidget* header) {
    if (!header || selection_header_) {
        return;
    }
    selection_header_ = header;
    header->setParent(this);
    header->setFixedHeight(54);
    static_cast<QVBoxLayout*>(layout())->insertWidget(0, header);
    header->hide();
}

void PinnedMessagesView::show_selection_header(bool active) {
    if (selection_header_) {
        selection_header_->setVisible(active && !searching_);
        header_->setVisible(!active || searching_);
    }
}

} // namespace telegram_like::client::app_desktop
