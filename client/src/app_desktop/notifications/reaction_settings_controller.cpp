#include "app_desktop/notifications/reaction_settings_controller.h"

#include "transport/control_plane_client.h"
#include <QAbstractButton>
#include <QButtonGroup>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <exception>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {
using Source = backend::ReactionNotificationSource;

QString source_label(Source source) {
    switch (source) {
    case Source::Nobody:
        return QStringLiteral("Off");
    case Source::Contacts:
        return QStringLiteral("From my contacts");
    case Source::Everyone:
        return QStringLiteral("From everyone");
    }
    return {};
}

QString failure_message(const backend::ReactionNotificationSettings& result) {
    return result.error_message.empty() ? QStringLiteral("Notification preferences are unavailable. Please try again.")
                                        : QString::fromStdString(result.error_message);
}
} // namespace

ReactionSettingsController::ReactionSettingsController(ReactionSettingsUi ui, QObject* parent)
    : QObject(parent), ui_(std::move(ui)), requests_(this) {}

ReactionSettingsController::~ReactionSettingsController() { requests_.invalidate(); }

void ReactionSettingsController::set_account(ReactionSettingsAccount account) {
    const bool changed = account_.provider != account.provider || account_.actor != account.actor ||
                         account_.generation != account.generation;
    account_ = std::move(account);
    if (changed) {
        reset();
    }
}

void ReactionSettingsController::reset() {
    requests_.next_generation();
    ++epoch_;
    settings_ = {};
    refreshing_ = false;
    saving_ = false;
    error_.clear();
    publish();
}

bool ReactionSettingsController::current(std::uint64_t epoch) const {
    return epoch == epoch_ && account_.provider && !account_.actor.empty() && account_.current && account_.current();
}

const backend::ReactionNotificationSettings* ReactionSettingsController::settings() const {
    return current(epoch_) && settings_.ok ? &settings_ : nullptr;
}

unsigned ReactionSettingsController::pending() const {
    // A worker can finish before its queued GUI callback publishes the ACK.
    // Old account callbacks are discarded, so only their workers need draining.
    const bool awaiting_callback = current(epoch_) && (refreshing_ || saving_);
    return requests_.pending() + (awaiting_callback ? 1U : 0U);
}

int ReactionSettingsController::completed_requests() const { return completed_; }

void ReactionSettingsController::apply(const backend::ReactionNotificationSettings& settings) {
    if (settings.ok && (!settings_.ok || settings.revision >= settings_.revision)) {
        settings_ = settings;
        settings_.error_code.clear();
        settings_.error_message.clear();
    }
}

void ReactionSettingsController::publish() {
    std::erase_if(parents_, [](const auto& view) { return !view.page || !view.row; });
    std::erase_if(pages_, [](const auto& view) { return !view.page; });
    for (const auto& view : parents_) {
        const bool valid = current(view.epoch);
        const bool loaded = valid && settings_.ok;
        view.row->toggleArea()->setEnabled(loaded && !saving_);
        view.row->detailsButton()->setEnabled(valid);
        const QSignalBlocker block(view.row->toggleButton());
        view.row->toggleButton()->setChecked(loaded && settings_.enabled());
        QStringList summary;
        if (loaded && settings_.messages_from != Source::Nobody) {
            summary << QStringLiteral("Messages");
        }
        if (loaded && settings_.poll_votes_from != Source::Nobody) {
            summary << QStringLiteral("Poll votes");
        }
        view.row->setDetails(!loaded
                                 ? error_.isEmpty() ? QStringLiteral("Loading…") : QStringLiteral("Click here to retry")
                             : summary.isEmpty() ? QStringLiteral("Click here to change")
                                                 : summary.join(", "));
        view.row->setToolTip(error_);
    }
    for (const auto& view : pages_) {
        const bool loaded = current(view.epoch) && settings_.ok;
        for (auto* row : {view.messages.data(), view.polls.data()}) {
            row->setEnabled(loaded && !saving_);
        }
        view.sender_row->setEnabled(loaded && !saving_);
        const QSignalBlocker messages(view.messages->toggleButton());
        const QSignalBlocker polls(view.polls->toggleButton());
        const QSignalBlocker sender(view.sender);
        view.messages->toggleButton()->setChecked(loaded && settings_.messages_from != Source::Nobody);
        view.polls->toggleButton()->setChecked(loaded && settings_.poll_votes_from != Source::Nobody);
        view.sender->setChecked(loaded && settings_.show_previews);
        view.sender_row->setAccessibleDescription(loaded && settings_.show_previews ? QStringLiteral("On")
                                                                                    : QStringLiteral("Off"));
        view.messages->setDetails(loaded ? source_label(settings_.messages_from) : QStringLiteral("Loading…"));
        view.polls->setDetails(loaded ? source_label(settings_.poll_votes_from) : QStringLiteral("Loading…"));
        view.status->setText(!error_.isEmpty() ? error_
                             : loaded          ? QString()
                                               : QStringLiteral("Loading notification preferences…"));
        view.status->setVisible(!view.status->text().isEmpty());
        view.retry->setVisible(!error_.isEmpty());
        view.retry->setEnabled(current(view.epoch) && !refreshing_ && !saving_);
    }
}

void ReactionSettingsController::refresh() {
    if (!current(epoch_) || refreshing_ || saving_) {
        return;
    }
    refreshing_ = true;
    error_.clear();
    publish();
    const auto token = requests_.capture();
    const auto epoch = epoch_;
    const auto provider = account_.provider;
    requests_.run([this, token, epoch, provider] {
        backend::ReactionNotificationSettings result;
        try {
            result = provider->reaction_notification_settings();
        } catch (const std::exception&) {
            result.error_code = "transport_error";
        }
        async::QtRequestContext::post(token, [this, epoch, result = std::move(result)] {
            if (!current(epoch)) {
                return;
            }
            ++completed_;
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

void ReactionSettingsController::handle_push(const std::string& envelope) {
    if (!current(epoch_)) {
        return;
    }
    if (const auto result = transport::parse_reaction_notification_settings_event(
            envelope, account_.provider->session_id(), account_.actor)) {
        apply(*result);
        publish();
    }
}

void ReactionSettingsController::submit(backend::ReactionNotificationSettingsUpdate update,
                                        std::function<void(bool, const QString&)> done) {
    if (!current(epoch_) || !settings_.ok || saving_) {
        publish();
        return;
    }
    update.revision = settings_.revision;
    saving_ = true;
    error_.clear();
    publish();
    const auto token = requests_.capture();
    const auto epoch = epoch_;
    const auto provider = account_.provider;
    requests_.run([this, token, epoch, provider, update, done = std::move(done)] {
        backend::ReactionNotificationSettings result;
        try {
            result = provider->reaction_notification_settings(update);
            if (result.error_code == "reaction_notification_settings_conflict") {
                auto latest = provider->reaction_notification_settings();
                if (latest.ok) {
                    latest.error_code = result.error_code;
                    latest.error_message = result.error_message;
                    result = std::move(latest);
                }
            }
        } catch (const std::exception&) {
            result.error_code = "transport_error";
        }
        async::QtRequestContext::post(token, [this, epoch, result = std::move(result), done] {
            if (!current(epoch)) {
                return;
            }
            ++completed_;
            saving_ = false;
            const bool success = result.ok && result.error_code.empty();
            apply(result);
            error_ = success ? QString() : failure_message(result);
            publish();
            if (done) {
                done(success, error_);
            }
        });
    });
}

void ReactionSettingsController::bind_parent(QDialog* page, NativeNotificationTypeRow* row) {
    const auto epoch = epoch_;
    parents_.push_back({page, row, epoch});
    connect(row, &NativeNotificationTypeRow::enabledChanged, page, [this, page, epoch](bool enabled) {
        if (!current(epoch) || !ui_.active(page)) {
            publish();
            return;
        }
        backend::ReactionNotificationSettingsUpdate update;
        update.messages_from = enabled ? Source::Everyone : Source::Nobody;
        update.poll_votes_from = update.messages_from;
        submit(update);
    });
    connect(row, &NativeNotificationTypeRow::detailsRequested, page, [this, page, epoch] {
        if (current(epoch) && ui_.active(page)) {
            open();
        }
    });
    publish();
    if (!settings_.ok) {
        refresh();
    }
}

QDialog* ReactionSettingsController::open() {
    if (!current(epoch_)) {
        return nullptr;
    }
    const auto page = ui_.create_page();
    const auto epoch = epoch_;
    ui_.add_section(page.body, QStringLiteral("Notify me about"));
    auto* messages =
        ui_.add_source_row(page.body, QStringLiteral("Reactions to my messages"), QStringLiteral("messages"));
    auto* polls = ui_.add_source_row(page.body, QStringLiteral("Votes in my polls"), QStringLiteral("polls"));
    ui_.add_section(page.body, QStringLiteral("Settings"));
    const auto sender = ui_.add_sender_row(page.body);
    auto* status = new QLabel(page.dialog);
    status->setObjectName("reactionSettingsStatus");
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    status->setContentsMargins(22, 8, 22, 8);
    page.body->addWidget(status);
    auto* retry = new NativeSettingsRow(QStringLiteral("Retry"));
    retry->setObjectName("reactionSettingsRetry");
    page.body->addWidget(retry);
    page.body->addStretch();
    pages_.push_back({page.dialog, messages, polls, sender.row, sender.button, status, retry, epoch});
    for (const auto& [row, is_poll] : {std::pair(messages, false), std::pair(polls, true)}) {
        connect(row, &NativeNotificationTypeRow::enabledChanged, page.dialog,
                [this, page = QPointer<QDialog>(page.dialog), epoch, is_poll](bool enabled) {
                    if (!page || !current(epoch) || !ui_.active(page)) {
                        publish();
                        return;
                    }
                    backend::ReactionNotificationSettingsUpdate update;
                    (is_poll ? update.poll_votes_from : update.messages_from) =
                        enabled ? Source::Everyone : Source::Nobody;
                    submit(update);
                });
        connect(row, &NativeNotificationTypeRow::detailsRequested, page.dialog,
                [this, page = QPointer<QDialog>(page.dialog), epoch, is_poll] {
                    if (page && current(epoch) && ui_.active(page)) {
                        choose_source(page, is_poll);
                    }
                });
    }
    connect(sender.button, &QAbstractButton::toggled, page.dialog,
            [this, page = QPointer<QDialog>(page.dialog), epoch](bool show) {
                if (!page || !current(epoch) || !ui_.active(page)) {
                    publish();
                    return;
                }
                backend::ReactionNotificationSettingsUpdate update;
                update.show_previews = show;
                submit(update);
            });
    connect(retry, &QPushButton::clicked, page.dialog, [this, epoch] {
        if (current(epoch)) {
            refresh();
        }
    });
    publish();
    ui_.present(page.dialog);
    refresh();
    return page.dialog;
}

void ReactionSettingsController::choose_source(QDialog* owner, bool polls) {
    if (!settings_.ok || saving_) {
        return;
    }
    const auto source = polls ? settings_.poll_votes_from : settings_.messages_from;
    if (source == Source::Nobody) {
        backend::ReactionNotificationSettingsUpdate update;
        (polls ? update.poll_votes_from : update.messages_from) = Source::Everyone;
        submit(update);
        return;
    }
    const auto picker = ui_.create_picker(source);
    const auto page = QPointer<QDialog>(picker.dialog);
    const auto epoch = epoch_;
    auto* status = new QLabel(picker.dialog);
    status->setObjectName("reactionSettingsPickerStatus");
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    status->setContentsMargins(24, 6, 24, 0);
    status->hide();
    picker.body->insertWidget(picker.body->count() - 1, status);
    connect(owner, &QDialog::finished, picker.dialog, &QDialog::reject);
    connect(picker.save, &QPushButton::clicked, picker.dialog, [this, picker, page, epoch, polls, status] {
        if (!page || !current(epoch) || !ui_.active(page) || saving_) {
            return;
        }
        const int selected = picker.choices->checkedId();
        if (selected != 1 && selected != 2) {
            return;
        }
        backend::ReactionNotificationSettingsUpdate update;
        (polls ? update.poll_votes_from : update.messages_from) = static_cast<Source>(selected);
        picker.save->setEnabled(false);
        status->hide();
        submit(update, [this, picker, page, epoch, status](bool success, const QString& error) {
            if (!page || !current(epoch)) {
                return;
            }
            picker.save->setEnabled(true);
            if (success) {
                if (ui_.active(page)) {
                    page->accept();
                } else {
                    page->setProperty("reactionSettingsAcceptWhenActive", true);
                }
            } else {
                status->setText(error);
                status->show();
                page->resize(320, picker.body->sizeHint().height());
            }
        });
    });
    auto* timer = new QTimer(picker.dialog);
    connect(timer, &QTimer::timeout, picker.dialog, [this, page, epoch] {
        if (page && current(epoch) && page->property("reactionSettingsAcceptWhenActive").toBool() && ui_.active(page)) {
            page->accept();
        }
    });
    timer->start(100);
    ui_.present(picker.dialog);
}

} // namespace telegram_like::client::app_desktop
