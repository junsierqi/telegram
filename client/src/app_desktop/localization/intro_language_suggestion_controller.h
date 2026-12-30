#pragma once

#include "app_desktop/localization/language_resources.h"
#include "async/qt_request_context.h"

#include <QObject>
#include <QPointer>
#include <atomic>
#include <functional>
#include <memory>

class QPushButton;
class QTimer;
class QWidget;

namespace telegram_like::client::app_desktop {

struct IntroLanguageSuggestionOptions {
    std::function<bool()> owner_current;
    std::function<bool()> active;
    std::function<AccountConnection()> connection;
    std::function<void(const LanguageResourceSnapshot&, const std::function<bool()>&)> activate;
    std::function<void(const QString&)> show_error;
    std::shared_ptr<async::QtRequestContext> requests;
    std::shared_ptr<std::atomic<bool>> cancelled;
};

class IntroLanguageSuggestionController final : public QObject {
public:
    IntroLanguageSuggestionController(QPushButton* button, QWidget* owner,
        IntroLanguageSuggestionOptions options);
    ~IntroLanguageSuggestionController() override;
    void refresh();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void load_directory();
    void activate_suggestion();
    [[nodiscard]] bool current(const LanguageResourceSnapshot& previous,
        const std::string& publisher) const;
    void clear_suggestion();

    QPointer<QPushButton> button_;
    QPointer<QWidget> owner_;
    IntroLanguageSuggestionOptions options_;
    QTimer* refresh_timer_ = nullptr;
    std::shared_ptr<std::atomic<std::uint64_t>> epoch_;
    std::shared_ptr<backend::ChatBackend> provider_;
    LanguageResourceSnapshot previous_;
    std::string publisher_;
    std::vector<localization::LanguageDescriptor> directory_;
    std::optional<backend::LanguageSuggestion> suggestion_;
    bool busy_ = false;
    bool confirming_ = false;
};

} // namespace telegram_like::client::app_desktop
