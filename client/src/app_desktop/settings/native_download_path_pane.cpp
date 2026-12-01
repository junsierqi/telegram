#include "app_desktop/settings/native_download_path_pane.h"

#include "app_desktop/desktop_widgets.h"

#include <QButtonGroup>
#include <QDir>
#include <QFont>
#include <QLabel>
#include <QPointer>
#include <QVBoxLayout>

#include <algorithm>
#include <array>

namespace telegram_like::client::app_desktop {

struct NativeDownloadPathPane::Impl {
    using Mode = downloads::DirectoryMode;

    Impl(NativeDownloadPathPane* widget, downloads::DownloadPreferences preferences, bool system_available)
        : owner(widget), draft(std::move(preferences)), initial_custom(draft.custom_directory) {
        if (draft.directory == Mode::System && !system_available) {
            draft.directory = Mode::Temporary;
        }

        auto* layout = new QVBoxLayout(owner);
        layout->setContentsMargins(22, 8, 22, 12);
        layout->setSpacing(10);
        group = new QButtonGroup(owner);

        const std::array labels = {
            QObject::tr("Application folder in system Downloads"),
            QObject::tr("Temporary folder, cleared on sign out"),
            QObject::tr("Custom folder"),
        };
        for (int index = 0; index < static_cast<int>(labels.size()); ++index) {
            if (index == static_cast<int>(Mode::System) && !system_available) {
                continue;
            }
            auto* radio = new NativeRadioButton(labels[index], owner);
            radios[index] = radio;
            radio->setObjectName("downloadDirectory_" + QString::number(index));
            radio->setProperty("directoryMode", index);
            radio->setMinimumHeight(30);
            layout->addWidget(radio);
            group->addButton(radio, index);
        }

        path = new QLabel(owner);
        path->setObjectName("downloadDirectoryLink");
        path->setContentsMargins(30, 0, 0, 0);
        path->setTextFormat(Qt::RichText);
        path->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
        path->setOpenExternalLinks(false);
        path->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        QFont link_font("Open Sans");
        link_font.setPixelSize(14);
        path->setFont(link_font);
        layout->addWidget(path);

        error = new QLabel(owner);
        error->setObjectName("downloadDirectoryError");
        error->setTextFormat(Qt::PlainText);
        error->setWordWrap(true);
        error->hide();
        layout->addWidget(error);

        QObject::connect(path, &QLabel::linkActivated, owner, [this] { choose(); });
        QObject::connect(group, &QButtonGroup::idClicked, owner, [this](int index) {
            if (!current() || waiting) {
                refresh();
                return;
            }
            const auto mode = static_cast<Mode>(index);
            if (mode == Mode::Custom) {
                if (draft.directory != Mode::Custom || draft.custom_directory.isEmpty()) {
                    choose();
                }
                return;
            }
            draft.directory = mode;
            draft.custom_directory.clear();
            error->hide();
            refresh();
            notify();
        });
        refresh();
    }

    bool current() const {
        return owner->isVisible() && (!owner->valid || owner->valid());
    }

    void notify() {
        if (owner->changed) {
            owner->changed();
        }
    }

    void refresh() {
        for (int index = 0; index < static_cast<int>(radios.size()); ++index) {
            if (auto* radio = radios[index]) {
                radio->setChecked(static_cast<int>(draft.directory) == index);
                radio->setEnabled(!waiting);
            }
        }
        path->setVisible(draft.directory == Mode::Custom);
        path->setEnabled(!waiting);
        const auto text = QDir::toNativeSeparators(draft.custom_directory);
        path->setToolTip(text);
        const auto elided = path->fontMetrics().elidedText(text, Qt::ElideRight, std::max(1, owner->width() - 74));
        const auto color = native_theme_color("windowActiveTextFg", QColor("#168acd")).name();
        path->setText(QStringLiteral("<a href=\"choose\" style=\"color:%1;text-decoration:none\">%2</a>")
            .arg(color, elided.toHtmlEscaped()));
        owner->updateGeometry();
    }

    void choose() {
        if (!current() || waiting) {
            return;
        }
        const auto callback = owner->chooseDirectory;
        if (!callback) {
            error->setText(QObject::tr("Folder selection is unavailable."));
            error->show();
            refresh();
            return;
        }

        const auto initial = draft.custom_directory.isEmpty() ? initial_custom : draft.custom_directory;
        waiting = true;
        error->hide();
        refresh();
        const auto serial = ++request;
        const QPointer<NativeDownloadPathPane> life(owner);
        notify();
        if (!life || !life->impl_->current()) {
            return;
        }
        callback(initial, [life, serial](QString selected) {
            if (!life) {
                return;
            }
            auto& state = *life->impl_;
            if (serial != state.request || !state.current()) {
                return;
            }
            state.waiting = false;
            if (!selected.isEmpty()) {
                const auto normalized = downloads::normalized_custom_directory(std::move(selected));
                if (normalized.isEmpty()) {
                    state.error->setText(QObject::tr("Choose a valid folder."));
                    state.error->show();
                } else {
                    state.draft.directory = Mode::Custom;
                    state.draft.custom_directory = normalized;
                    state.error->hide();
                }
            }
            state.refresh();
            state.notify();
        });
    }

    NativeDownloadPathPane* owner;
    downloads::DownloadPreferences draft;
    QString initial_custom;
    std::array<NativeRadioButton*, 3> radios{};
    QButtonGroup* group;
    QLabel* path;
    QLabel* error;
    bool waiting = false;
    unsigned long long request = 0;
};

NativeDownloadPathPane::NativeDownloadPathPane(downloads::DownloadPreferences preferences,
                                               bool system_available, QWidget* parent)
    : QWidget(parent), impl_(std::make_unique<Impl>(this, std::move(preferences), system_available)) {}

NativeDownloadPathPane::~NativeDownloadPathPane() = default;

downloads::DownloadPreferences NativeDownloadPathPane::preferences() const {
    return impl_->draft;
}

bool NativeDownloadPathPane::pending() const {
    return impl_->waiting;
}

void NativeDownloadPathPane::setError(QString message) {
    impl_->error->setText(std::move(message));
    impl_->error->setVisible(!impl_->error->text().isEmpty());
    impl_->refresh();
}

void NativeDownloadPathPane::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    impl_->refresh();
}

} // namespace telegram_like::client::app_desktop
