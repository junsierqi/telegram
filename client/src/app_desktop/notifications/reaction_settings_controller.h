#pragma once

#include "app_desktop/desktop_widgets.h"
#include "async/qt_request_context.h"
#include "backend/chat_backend.h"
#include <QDialog>
#include <QPointer>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

class QAbstractButton;
class QButtonGroup;
class QLabel;
class QPushButton;
class QVBoxLayout;

namespace telegram_like::client::app_desktop {

struct ReactionSettingsAccount {
    std::shared_ptr<backend::ChatBackend> provider;
    std::string actor;
    std::uint64_t generation = 0;
    std::function<bool()> current;
};

struct ReactionSettingsPage {
    QDialog* dialog = nullptr;
    QVBoxLayout* body = nullptr;
};

struct ReactionSettingsToggle {
    QWidget* row = nullptr;
    QAbstractButton* button = nullptr;
};

struct ReactionSettingsPicker {
    QDialog* dialog = nullptr;
    QVBoxLayout* body = nullptr;
    QButtonGroup* choices = nullptr;
    QPushButton* save = nullptr;
};

// Native chrome remains owned by the host; this module owns account data,
// asynchronous requests, draft selection and view lifetime behavior.
struct ReactionSettingsUi {
    QWidget* window = nullptr;
    std::function<ReactionSettingsPage()> create_page;
    std::function<void(QVBoxLayout*, const QString&)> add_section;
    std::function<NativeNotificationTypeRow*(QVBoxLayout*, const QString&, const QString&)> add_source_row;
    std::function<ReactionSettingsToggle(QVBoxLayout*)> add_sender_row;
    std::function<ReactionSettingsPicker(backend::ReactionNotificationSource)> create_picker;
    std::function<void(QDialog*)> present;
    std::function<bool(QDialog*)> active;
};

class ReactionSettingsController final : public QObject {
public:
    explicit ReactionSettingsController(ReactionSettingsUi ui, QObject* parent = nullptr);
    ~ReactionSettingsController() override;

    void set_account(ReactionSettingsAccount account);
    void reset();
    void bind_parent(QDialog* page, NativeNotificationTypeRow* row);
    QDialog* open();
    void refresh();
    void handle_push(const std::string& envelope);
    [[nodiscard]] const backend::ReactionNotificationSettings* settings() const;
    [[nodiscard]] unsigned pending() const;
    [[nodiscard]] int completed_requests() const;

private:
    struct ParentView {
        QPointer<QDialog> page;
        QPointer<NativeNotificationTypeRow> row;
        std::uint64_t epoch = 0;
    };
    struct PageView {
        QPointer<QDialog> page;
        QPointer<NativeNotificationTypeRow> messages;
        QPointer<NativeNotificationTypeRow> polls;
        QPointer<QWidget> sender_row;
        QPointer<QAbstractButton> sender;
        QPointer<QLabel> status;
        QPointer<NativeSettingsRow> retry;
        std::uint64_t epoch = 0;
    };

    bool current(std::uint64_t epoch) const;
    void apply(const backend::ReactionNotificationSettings& settings);
    void publish();
    void submit(backend::ReactionNotificationSettingsUpdate update,
                std::function<void(bool, const QString&)> done = {});
    void choose_source(QDialog* owner, bool polls);

    ReactionSettingsUi ui_;
    ReactionSettingsAccount account_;
    async::QtRequestContext requests_;
    backend::ReactionNotificationSettings settings_;
    std::vector<ParentView> parents_;
    std::vector<PageView> pages_;
    QString error_;
    std::uint64_t epoch_ = 0;
    bool refreshing_ = false;
    bool saving_ = false;
    int completed_ = 0;
};

} // namespace telegram_like::client::app_desktop
