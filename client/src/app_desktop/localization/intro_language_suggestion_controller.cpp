#include "app_desktop/localization/intro_language_suggestion_controller.h"

#include "app_desktop/accounts/authentication_controller.h"
#include "backend/chat_backend.h"

#include <QDialog>
#include <QEvent>
#include <QFontMetrics>
#include <QPushButton>
#include <QTimer>
#include <QWidget>
#include <algorithm>
#include <exception>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {

bool connect_public_provider(backend::ChatBackend& provider, const AccountConnection& connection) {
    return provider.user_id().empty() && provider.session_id().empty()
        && (provider.is_connected() || (connection.tls
            ? provider.connect_tls(connection.host, connection.port,
                connection.insecure_skip_verify, connection.server_name)
            : provider.connect(connection.host, connection.port)));
}

} // namespace

IntroLanguageSuggestionController::IntroLanguageSuggestionController(
        QPushButton* button, QWidget* owner, IntroLanguageSuggestionOptions options)
    : QObject(owner), button_(button), owner_(owner), options_(std::move(options)),
      refresh_timer_(new QTimer(this)), epoch_(std::make_shared<std::atomic<std::uint64_t>>(0)) {
    setObjectName("loginSuggestedLanguageController");
    button_->setFixedHeight(20);
    button_->setMaximumWidth(200);
    button_->hide();
    owner_->installEventFilter(this);
    // reject()/done() can finish a child dialog without QWidget::close().
    if (auto* dialog = qobject_cast<QDialog*>(owner)) {
        QObject::connect(dialog, &QDialog::finished, this, [this] {
            refresh_timer_->stop();
            ++*epoch_;
            options_.requests->next_generation();
        });
    }
    refresh_timer_->setSingleShot(true);
    QObject::connect(refresh_timer_, &QTimer::timeout, this, &IntroLanguageSuggestionController::load_directory);
    QObject::connect(button_, &QPushButton::clicked, this, &IntroLanguageSuggestionController::activate_suggestion);
}

IntroLanguageSuggestionController::~IntroLanguageSuggestionController() {
    options_.cancelled->store(true);
    ++*epoch_;
    options_.requests->invalidate();
}

bool IntroLanguageSuggestionController::current(const LanguageResourceSnapshot& previous,
        const std::string& publisher) const {
    return owner_ && button_ && options_.owner_current() && options_.active()
        && !options_.cancelled->load() && previous.language_code == "en"
        && native_language_resources().snapshot() == previous
        && native_language_publisher(options_.connection()) == publisher;
}

void IntroLanguageSuggestionController::clear_suggestion() {
    provider_.reset();
    directory_.clear();
    suggestion_.reset();
    busy_ = false;
    button_->hide();
    button_->setText({});
    button_->setProperty("languageCode", QString());
    button_->setProperty("languageSuggestionReady", false);
}

void IntroLanguageSuggestionController::refresh() {
    if (!confirming_ && owner_ && options_.owner_current() && options_.active()
        && !options_.cancelled->load()) {
        refresh_timer_->start(0);
    }
}

bool IntroLanguageSuggestionController::eventFilter(QObject* watched, QEvent* event) {
    if (watched == owner_) {
        if (event->type() == QEvent::Show) {
            refresh();
        } else if (event->type() == QEvent::Close) {
            ++*epoch_;
            options_.requests->next_generation();
        }
    }
    return QObject::eventFilter(watched, event);
}

void IntroLanguageSuggestionController::load_directory() {
    if (confirming_ || !owner_ || !options_.owner_current() || !options_.active()
        || options_.cancelled->load()) {
        return;
    }
    ++*epoch_;
    options_.requests->next_generation();
    clear_suggestion();
    previous_ = native_language_resources().snapshot();
    const auto connection = options_.connection();
    publisher_ = native_language_publisher(connection);
    if (previous_.language_code != "en" || publisher_.empty()) {
        return;
    }
    provider_ = backend::make_backend(connection.provider);
    if (!provider_) {
        return;
    }
    const auto provider = provider_;
    const auto previous = previous_;
    const auto publisher = publisher_;
    const auto token = options_.requests->capture();
    const auto cancelled = options_.cancelled;
    const auto epoch = epoch_;
    const auto request = epoch->load();
    const QPointer guard(this);
    options_.requests->run([provider, connection, previous, publisher, token, cancelled, epoch, request, guard] {
        backend::LanguageDirectoryResult result;
        try {
            if (!cancelled->load() && epoch->load() == request && connect_public_provider(*provider, connection)) {
                result = provider->public_language_suggestion();
            }
        } catch (const std::exception&) {
            result.error_code = "transport_error";
        }
        async::QtRequestContext::post(token, [guard, previous, publisher, result = std::move(result)]() mutable {
            if (!guard || !guard->current(previous, publisher)) {
                return;
            }
            guard->button_->setProperty("languageSuggestionReady", true);
            if (!result.ok || !result.suggestion || result.suggestion->language_code == "en"
                || result.suggestion->switch_text.empty()) {
                return;
            }
            const auto language = std::find_if(result.languages.begin(), result.languages.end(), [&](const auto& item) {
                return item.language_code == result.suggestion->language_code;
            });
            if (!localization::valid_language_directory(result.languages) || language == result.languages.end()
                || !localization::valid_language_pack(
                    {*language, {{"lng_switch_to_this", result.suggestion->switch_text}}})) {
                return;
            }
            guard->directory_ = std::move(result.languages);
            guard->suggestion_ = std::move(result.suggestion);
            const auto caption = QString::fromStdString(guard->suggestion_->switch_text);
            guard->button_->setText(QFontMetrics(guard->button_->font()).elidedText(
                caption, Qt::ElideRight, guard->button_->maximumWidth(), Qt::TextSingleLine));
            guard->button_->setAccessibleName(caption);
            guard->button_->setToolTip(caption);
            guard->button_->setProperty("languageCode", QString::fromStdString(guard->suggestion_->language_code));
            guard->button_->setEnabled(true);
            guard->button_->show();
        });
    });
}

void IntroLanguageSuggestionController::activate_suggestion() {
    if (busy_ || confirming_ || !suggestion_ || !provider_ || !current(previous_, publisher_)) {
        return;
    }
    busy_ = true;
    button_->setEnabled(false);
    const auto provider = provider_;
    const auto connection = options_.connection();
    const auto previous = previous_;
    const auto publisher = publisher_;
    const auto directory = directory_;
    const auto code = suggestion_->language_code;
    const auto token = options_.requests->capture();
    const auto cancelled = options_.cancelled;
    const auto epoch = epoch_;
    const auto request = epoch->load();
    const QPointer guard(this);
    options_.requests->run([provider, connection, previous, publisher, directory, code, token,
                            cancelled, epoch, request, guard] {
        LanguageResourceLoadResult result;
        try {
            const auto stopped = [cancelled, epoch, request] {
                return cancelled->load() || epoch->load() != request;
            };
            if (!stopped() && connect_public_provider(*provider, connection)) {
                result = fetch_public_language_resources(*provider, directory, code, publisher, stopped, previous);
            } else {
                result.error_code = "transport_error";
            }
        } catch (const std::exception&) {
            result.error_code = "transport_error";
        }
        async::QtRequestContext::post(token, [guard, previous, publisher, request, result = std::move(result)] {
            if (!guard || !guard->current(previous, publisher)) {
                return;
            }
            guard->busy_ = false;
            guard->button_->setEnabled(true);
            if (!result.ok) {
                const auto show_error = guard->options_.show_error;
                show_error(result.error_message.empty()
                    ? QStringLiteral("Could not load this language. Please try again.")
                    : QString::fromStdString(result.error_message));
                return;
            }
            const auto eligible = [guard, previous, publisher, request] {
                return guard && guard->epoch_->load() == request && guard->current(previous, publisher);
            };
            const auto activate = guard->options_.activate;
            guard->confirming_ = true;
            activate(result.resources, eligible);
            if (guard) {
                guard->confirming_ = false;
                if (!eligible()) {
                    guard->refresh();
                }
            }
        });
    });
}

} // namespace telegram_like::client::app_desktop
