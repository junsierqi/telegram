#include "app_desktop/saved_messages/saved_groups_widgets.h"

#include "app_desktop/design_tokens.h"
#include "app_desktop/desktop_assets.h"

#include <QAction>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

namespace telegram_like::client::app_desktop {
namespace {
QToolButton* header_button(const QString& name, const QString& title, QWidget* parent) {
    auto* button = new QToolButton(parent);
    button->setObjectName(name);
    button->setAccessibleName(title);
    button->setToolTip(title);
    button->setAutoRaise(true);
    button->setFixedSize(48, 54);
    button->setIconSize(QSize(24, 24));
    button->setCursor(Qt::PointingHandCursor);
    button->setFocusPolicy(Qt::StrongFocus);
    return button;
}

void apply_surface(QWidget* widget) {
    const auto& theme = design::active_theme();
    auto palette = widget->palette();
    palette.setColor(QPalette::Window, QColor(theme.surface));
    palette.setColor(QPalette::WindowText, QColor(theme.text_primary));
    palette.setColor(QPalette::Text, QColor(theme.text_primary));
    palette.setColor(QPalette::Base, QColor(theme.surface));
    widget->setPalette(palette);
    widget->setAutoFillBackground(true);
}
} // namespace

QString saved_group_title(const backend::SavedMessageGroup& group) {
    if (group.kind == backend::SavedMessageGroupKind::HiddenAuthor) {
        return QStringLiteral("Author Hidden");
    }
    return QString::fromStdString(group.title);
}

SavedGroupsPanel::SavedGroupsPanel(QListWidget* list, QWidget* parent)
    : QWidget(parent), rows(list) {
    setObjectName("savedGroupsPanel");
    setMinimumWidth(0);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    auto* header = new QHBoxLayout();
    header->setContentsMargins(20, 0, 0, 0);
    auto* titles = new QVBoxLayout();
    titles->setSpacing(1);
    auto* title = new QLabel("Saved Messages", this);
    title->setObjectName("savedGroupsTitle");
    auto font = title->font();
    font.setPixelSize(14);
    font.setWeight(QFont::DemiBold);
    title->setFont(font);
    subtitle_ = new QLabel(this);
    subtitle_->setObjectName("savedGroupsSubtitle");
    titles->addWidget(title);
    titles->addWidget(subtitle_);
    header->addLayout(titles, 1);
    close_ = header_button("savedGroupsClose", "Close panel", this);
    header->addWidget(close_);
    root->addLayout(header);
    status_ = new QLabel(this);
    status_->setObjectName("savedGroupsStatus");
    status_->setWordWrap(true);
    status_->setAlignment(Qt::AlignCenter);
    status_->setMargin(20);
    root->addWidget(status_);
    retry_ = new QPushButton("Retry", this);
    retry_->setObjectName("savedGroupsRetry");
    root->addWidget(retry_);
    rows->setObjectName("savedGroupsList");
    rows->setFrameShape(QFrame::NoFrame);
    rows->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    rows->setMouseTracking(true);
    root->addWidget(rows, 1);
    connect(close_, &QToolButton::clicked, this, [this] {
        if (close_requested) {
            close_requested();
        }
    });
    auto* escape = new QAction(this);
    escape->setShortcut(QKeySequence(Qt::Key_Escape));
    escape->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    addAction(escape);
    connect(escape, &QAction::triggered, close_, &QToolButton::click);
    connect(retry_, &QPushButton::clicked, this, [this] {
        if (retry_requested) {
            retry_requested();
        }
    });
}

void SavedGroupsPanel::render(const SavedGroupsController& controller) {
    apply_surface(this);
    close_->setIcon(desktop_assets::native_icon("close", 24, QColor(design::active_theme().text_secondary)));
    const auto& result = controller.groups();
    const bool complete = result.ok && result.next_before.empty();
    subtitle_->setText(!complete ? QStringLiteral("Loading…") : result.groups.size() == 1
        ? QStringLiteral("1 chat") : QString("%1 chats").arg(result.groups.size()));
    subtitle_->setStyleSheet(QString("color:%1;font-size:12px;").arg(design::active_theme().text_muted));
    const bool failed = !controller.groups_error().empty();
    status_->setText(failed ? QStringLiteral("Couldn't load saved messages.")
        : controller.groups_loading() ? QStringLiteral("Loading…")
        : QStringLiteral("You can save messages from other chats here."));
    status_->setVisible(failed || result.groups.empty());
    retry_->setVisible(failed && !controller.groups_loading());
}

SavedGroupHistoryWidget::SavedGroupHistoryWidget(QWidget* parent) : QWidget(parent) {
    setObjectName("savedGroupHistory");
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    auto* header = new QWidget(this);
    header_ = header;
    header->setObjectName("savedGroupHeader");
    header->setFixedHeight(54);
    auto* bar = new QHBoxLayout(header);
    bar->setContentsMargins(0, 0, 16, 0);
    back_ = header_button("savedGroupBack", "Back", header);
    bar->addWidget(back_);
    title_ = new QLabel(header);
    title_->setObjectName("savedGroupTitle");
    title_->setTextFormat(Qt::PlainText);
    auto font = title_->font();
    font.setPixelSize(14);
    font.setWeight(QFont::DemiBold);
    title_->setFont(font);
    bar->addWidget(title_, 1);
    root->addWidget(header);
    status_ = new QLabel(this);
    status_->setObjectName("savedGroupHistoryStatus");
    status_->setWordWrap(true);
    status_->setAlignment(Qt::AlignCenter);
    status_->setMargin(12);
    root->addWidget(status_);
    retry_ = new QPushButton("Retry", this);
    retry_->setObjectName("savedGroupHistoryRetry");
    root->addWidget(retry_);
    messages_ = new BubbleListView();
    messages_->setObjectName("savedGroupMessages");
    root->addWidget(messages_, 1);
    explanation_ = new QLabel("Senders of these messages restricted to link their name when forwarding.", this);
    explanation_->setObjectName("savedGroupHiddenAuthor");
    explanation_->setAlignment(Qt::AlignCenter);
    explanation_->setWordWrap(true);
    explanation_->setMargin(16);
    root->addWidget(explanation_);
    open_source_ = new QPushButton("Open Chat", this);
    open_source_->setObjectName("savedGroupOpenSource");
    open_source_->setMinimumHeight(48);
    root->addWidget(open_source_);
    connect(back_, &QToolButton::clicked, this, [this] {
        if (back_requested) {
            back_requested();
        }
    });
    auto* escape = new QAction(this);
    escape->setShortcut(QKeySequence(Qt::Key_Escape));
    escape->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    addAction(escape);
    connect(escape, &QAction::triggered, this, [this] {
        if (!messages_->selectedMessageIds().isEmpty()) {
            messages_->clearMessageSelection();
        } else {
            back_->click();
        }
    });
    connect(retry_, &QPushButton::clicked, this, [this] {
        if (retry_requested) {
            retry_requested();
        }
    });
    connect(open_source_, &QPushButton::clicked, this, [this] {
        if (open_source_->property("savedNotes").toBool()) {
            if (back_requested) {
                back_requested();
            }
            return;
        }
        if (!source_.empty() && source_requested) {
            const auto source = source_;
            source_requested(source);
        }
    });
    connect(messages_->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int position) {
        if (!rendering_ && position < 24 && older_requested) {
            older_requested();
        }
    });
}

SavedGroupHistoryWidget::~SavedGroupHistoryWidget() {
    rendering_ = true;
    messages_->setStore(nullptr, {});
}

void SavedGroupHistoryWidget::set_selection_header(QWidget* header) {
    if (!header || selection_header_) {
        return;
    }
    selection_header_ = header;
    static_cast<QVBoxLayout*>(layout())->insertWidget(0, header);
    header->hide();
}

void SavedGroupHistoryWidget::show_selection_header(bool active) {
    if (selection_header_) {
        selection_header_->setVisible(active);
        header_->setVisible(!active);
    }
}

void SavedGroupHistoryWidget::render(const SavedGroupsController& controller, const std::string& actor,
                                    const std::string& scope, const QHash<QString, QString>& names,
                                    const DesktopBubblePalette& palette, const QString& source_label) {
    rendering_ = true;
    apply_surface(this);
    back_->setIcon(desktop_assets::native_icon("settings_back", 24, QColor(design::active_theme().text_secondary)));
    const auto& theme = design::active_theme();
    explanation_->setStyleSheet(QString("color:%1;font-size:13px;").arg(theme.text_muted));
    open_source_->setStyleSheet(QString(
        "QPushButton {border:0;border-radius:0;background:%1;color:%2;font-size:13px;}"
        "QPushButton:hover {background:%3;}").arg(theme.surface, theme.primary, theme.hover));
    messages_->setBubblePalette(palette);
    messages_->setSenderNames(names);
    const auto& result = controller.history();
    const auto& selected = controller.selected_group_id();
    const bool changed_group = group_ != selected || rendered_actor_ != actor || rendered_scope_ != scope;
    if (changed_group) {
        messages_->setStore(nullptr, {});
        store_.clear();
        group_ = selected;
        rendered_actor_ = actor;
        rendered_scope_ = scope;
        rendered_key_.clear();
        if (!selected.empty()) {
            QTimer::singleShot(0, this, [this, selected] {
                if (isVisible() && group_ == selected) {
                    messages_->setFocus(Qt::OtherFocusReason);
                }
            });
        }
    }
    const auto& conversation = result.conversation;
    const auto key = result.ok ? std::to_string(conversation.version) + ":"
        + std::to_string(conversation.messages.size()) + ":"
        + (conversation.messages.empty() ? std::string{} : conversation.messages.front().message_id)
        + ":" + result.group.title + ":" + result.group.source_conversation_id
        + (result.group.can_open_source ? ":open" : ":closed") : std::string{};
    if (key != rendered_key_) {
        store_.clear();
        store_.set_current_user(actor);
        store_.set_account_scope(scope);
        if (result.ok) {
            backend::SyncResult snapshot;
            snapshot.ok = true;
            snapshot.full_snapshot = true;
            snapshot.conversations = {conversation};
            snapshot.conversations.front().full_snapshot = true;
            store_.apply_sync(snapshot);
            store_.set_selected_conversation(conversation.conversation_id);
        }
        messages_->setStore(&store_, actor);
        rendered_key_ = key;
    }
    auto title = result.ok ? saved_group_title(result.group) : QStringLiteral("Saved Messages");
    if (result.ok && !result.group.peer_user_id.empty() && result.group.kind != backend::SavedMessageGroupKind::Notes) {
        title = names.value(QString::fromStdString(result.group.peer_user_id), title);
    }
    title_->setText(title);
    source_ = result.ok && result.group.can_open_source ? result.group.source_conversation_id : std::string{};
    const bool notes = result.ok && result.group.kind == backend::SavedMessageGroupKind::Notes;
    open_source_->setProperty("savedNotes", notes);
    open_source_->setVisible(notes || !source_.empty());
    open_source_->setText(source_label);
    explanation_->setVisible(result.ok && result.group.kind == backend::SavedMessageGroupKind::HiddenAuthor);
    const bool failed = !controller.history_error().empty();
    status_->setText(failed ? QStringLiteral("Couldn't load saved messages.") : QStringLiteral("Loading…"));
    status_->setVisible(failed || (!result.ok && controller.history_loading()));
    retry_->setVisible(failed && !controller.history_loading());
    rendering_ = false;
}
} // namespace telegram_like::client::app_desktop
