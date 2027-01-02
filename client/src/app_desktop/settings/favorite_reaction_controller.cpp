#include "app_desktop/settings/favorite_reaction_controller.h"

#include "transport/control_plane_client.h"
#include <QAbstractButton>
#include <QButtonGroup>
#include <QLabel>
#include <QLayout>
#include <QPushButton>
#include <QTimer>
#include <QVariant>
#include <algorithm>
#include <exception>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {
void resize_editor(QDialog* dialog) {
    auto* layout = dialog->layout();
    if (!layout) {
        return;
    }
    const auto width = dialog->property("favoriteReactionNaturalWidth").toInt();
    layout->invalidate();
    auto height = layout->totalHeightForWidth(std::min(width, dialog->width()));
    if (height < 0) {
        height = layout->totalSizeHint().height();
    }
    // DesktopModalHost retains explicit dialog resizes as the new preference,
    // including covered sheets, without changing their stack order or focus.
    dialog->resize(width, std::max(1, height));
    layout->activate();
}

QString failure_message(const backend::FavoriteReactionSettings& result) {
    return result.error_message.empty()
        ? QStringLiteral("Quick Reaction preferences are unavailable. Please try again.")
        : QString::fromStdString(result.error_message);
}
} // namespace

FavoriteReactionController::FavoriteReactionController(QObject* parent)
    : QObject(parent), requests_(this) {}

FavoriteReactionController::~FavoriteReactionController() {
    requests_.invalidate();
}

void FavoriteReactionController::set_account(FavoriteReactionAccount account) {
    const bool changed = account_.provider != account.provider || account_.actor != account.actor
        || account_.session != account.session || account_.scope != account.scope
        || account_.generation != account.generation;
    account_ = std::move(account);
    if (changed) {
        reset();
    }
}

void FavoriteReactionController::reset() {
    requests_.next_generation();
    ++epoch_;
    settings_ = {};
    attempted_ = false;
    refreshing_ = false;
    saving_ = false;
    error_.clear();
    publish();
}

bool FavoriteReactionController::current(std::uint64_t epoch) const {
    return epoch == epoch_ && account_.provider && !account_.actor.empty() && !account_.session.empty()
        && account_.provider->user_id() == account_.actor
        && account_.provider->session_id() == account_.session
        && account_.current && account_.current();
}

const backend::FavoriteReactionSettings* FavoriteReactionController::settings() const {
    return current(epoch_) && settings_.ok ? &settings_ : nullptr;
}

unsigned FavoriteReactionController::pending() const {
    return requests_.pending() + (current(epoch_) && (refreshing_ || saving_) ? 1U : 0U);
}

void FavoriteReactionController::apply(const backend::FavoriteReactionSettings& settings) {
    if (!settings.ok || (settings_.ok && settings.revision < settings_.revision)) {
        return;
    }
    const bool changed = !settings_.ok || settings.revision != settings_.revision || settings.emoji != settings_.emoji;
    settings_ = settings;
    settings_.error_code.clear();
    settings_.error_message.clear();
    // An unset server record must retain the legacy local preference without uploading it.
    if (changed && settings_.emoji && account_.confirmed) {
        account_.confirmed(*settings_.emoji);
    }
}

void FavoriteReactionController::publish() {
    std::erase_if(views_, [](const auto& view) { return !view->dialog; });
    for (const auto& view : views_) {
        const bool valid = current(view->epoch);
        const bool loaded = valid && settings_.ok;
        const bool busy = refreshing_ || saving_;
        if (view->save) {
            view->save->setEnabled(loaded && !busy);
        }
        if (view->choices) {
            for (auto* button : view->choices->buttons()) {
                button->setEnabled(valid && !saving_);
            }
        }
        if (loaded && settings_.emoji && !view->dirty && view->select) {
            view->select(QString::fromStdString(*settings_.emoji));
        }
        if (view->status) {
            const auto text = !valid ? QStringLiteral("This account is no longer active.")
                : !error_.isEmpty() ? error_
                : saving_ ? QStringLiteral("Saving Quick Reaction…")
                : !loaded ? QStringLiteral("Loading Quick Reaction…") : QString();
            view->status->setText(text);
            view->status->setVisible(!text.isEmpty());
        }
        if (view->retry) {
            view->retry->setVisible(valid && !error_.isEmpty());
            view->retry->setEnabled(valid && !busy);
        }
        resize_editor(view->dialog);
    }
}

void FavoriteReactionController::ensure_loaded() {
    if (!attempted_) {
        refresh();
    }
}

void FavoriteReactionController::refresh() {
    if (!current(epoch_) || refreshing_ || saving_) {
        return;
    }
    attempted_ = true;
    refreshing_ = true;
    error_.clear();
    publish();
    const auto token = requests_.capture();
    const auto epoch = epoch_;
    const auto provider = account_.provider;
    requests_.run([this, token, epoch, provider] {
        backend::FavoriteReactionSettings result;
        try {
            result = provider->favorite_reaction_settings();
        } catch (const std::exception&) {
            result.error_code = "transport_error";
        }
        async::QtRequestContext::post(token, [this, epoch, result = std::move(result)] {
            if (!current(epoch)) {
                return;
            }
            refreshing_ = false;
            if (result.ok) {
                apply(result);
            } else {
                error_ = failure_message(result);
            }
            publish();
        });
    });
}

void FavoriteReactionController::handle_push(const std::string& envelope) {
    if (!current(epoch_)) {
        return;
    }
    if (const auto result = transport::parse_favorite_reaction_settings_event(
            envelope, account_.session, account_.actor)) {
        apply(*result);
        publish();
    }
}

void FavoriteReactionController::bind(FavoriteReactionEditor editor) {
    editor.dialog->setProperty("favoriteReactionNaturalWidth", editor.dialog->width());
    editor.retry->setProperty("nativeCallFooter", true);
    editor.retry->setFixedHeight(editor.save->height());
    auto view = std::make_shared<View>();
    view->dialog = editor.dialog;
    view->choices = editor.choices;
    view->save = editor.save;
    view->retry = editor.retry;
    view->status = editor.status;
    view->draft = std::move(editor.draft);
    view->select = std::move(editor.select);
    view->active = std::move(editor.active);
    view->epoch = epoch_;
    views_.push_back(view);
    connect(editor.choices, &QButtonGroup::idClicked, this, [view](int) { view->dirty = true; });
    connect(editor.save, &QPushButton::clicked, this, [this, view] { submit(view); });
    connect(editor.retry, &QPushButton::clicked, this, [this, view] {
        if (view->dialog && current(view->epoch) && view->active && view->active()) {
            refresh();
        }
    });
    publish();
    ensure_loaded();
    const auto epoch = epoch_;
    QTimer::singleShot(0, this, [this, epoch] {
        if (current(epoch)) {
            publish();
        }
    });
}

void FavoriteReactionController::submit(const std::shared_ptr<View>& view) {
    if (!view->dialog || !current(view->epoch) || !view->active || !view->active()
            || !settings_.ok || refreshing_ || saving_ || !view->draft) {
        return;
    }
    const auto emoji = view->draft->toStdString();
    if (!backend::valid_favorite_reaction(emoji)) {
        return;
    }
    const backend::FavoriteReactionSettingsUpdate update{settings_.revision, emoji};
    saving_ = true;
    error_.clear();
    publish();
    const auto token = requests_.capture();
    const auto epoch = epoch_;
    const auto provider = account_.provider;
    requests_.run([this, token, epoch, provider, update, view] {
        backend::FavoriteReactionSettings result;
        try {
            result = provider->favorite_reaction_settings(update);
            if (result.error_code == "favorite_reaction_settings_conflict") {
                auto latest = provider->favorite_reaction_settings();
                if (latest.ok) {
                    latest.error_code = result.error_code;
                    latest.error_message = result.error_message;
                    result = std::move(latest);
                }
            }
        } catch (const std::exception&) {
            result.error_code = "transport_error";
        }
        async::QtRequestContext::post(token, [this, epoch, result = std::move(result), view] {
            if (!current(epoch)) {
                return;
            }
            saving_ = false;
            const bool success = result.ok && result.error_code.empty();
            apply(result);
            error_ = success ? QString() : failure_message(result);
            publish();
            if (success && view->dialog && view->active && view->active()) {
                view->dialog->accept();
            }
        });
    });
}

} // namespace telegram_like::client::app_desktop
