#pragma once

#include "app_desktop/accounts/account_runtime.h"

#include <QString>
#include <QStringList>
#include <cstddef>
#include <functional>
#include <optional>

class QWidget;
class QDialog;
namespace telegram_like::client::app_desktop {
class BubbleListView;
struct PeerMuteMenuState {
    QString root_text;
    QStringList labels;
    bool can_select_tone = false;
    bool can_toggle_sound = false;
};

struct FolderMembershipMenuState {
    bool present = false;
    bool checked = false;
    bool enabled = false;
};

struct AccountWindowSmokeActions {
    QWidget* host = nullptr;
    std::function<std::shared_ptr<backend::ChatBackend>()> client;
    std::function<std::string()> user;
    std::function<bool()> registered;
    std::function<bool()> canonical_shared;
    std::function<bool()> locked;
    std::function<bool()> content_visible;
    std::function<bool()> has_local_key;
    std::function<bool()> call_confirmed;
    std::function<void()> close_call;
    std::function<const chat::ChatStore&()> store;
    std::function<QWidget*()> open_drawer;
    std::function<QWidget*(QString)> open_archive_peer;
    std::function<QWidget*()> open_archive_list;
    std::function<void(std::string, QString)> navigate_anchor;
    std::function<void(QString)> select_peer;
    std::function<void(QString)> set_text;
    std::function<QString()> text;
    std::function<void()> send;
    std::function<void()> call;
    std::function<QWidget*()> new_call;
    std::function<QWidget*()> conference;
    std::function<void()> focus;
    std::function<void(QString)> reply;
    std::function<void(QString)> edit;
    std::function<void(QString)> retry_outbox;
    std::function<QString()> composer_mode;
    std::function<void(const backend::DraftListResult&)> restore_drafts_fixture;
    std::function<QString()> reply_target;
    std::function<bool()> reply_actions_enabled;
    std::function<bool()> text_draft_policy_supported;
    std::function<bool()> media_draft_policy_supported;
    std::function<QDialog*()> prepare_media_fixture;
};

struct RetainedAccountsSmokeActions {
    QWidget* host = nullptr;
    QString evidence;
    std::function<void()> primary_sign_in;
    std::function<void()> prepare_quit_tray_fixture;
    std::function<QWidget*(const std::string&)> primary_window;
    std::function<std::size_t()> primary_count;
    std::function<AccountWindowSmokeActions(QWidget*)> window_actions;
    std::function<std::function<void()>(QWidget*)> reserve_call_fixture;
    std::function<bool()> call_idle;
    std::function<void()> restore;
    std::function<void()> open_add_account;
    std::function<void()> open_settings;
    std::function<std::function<void()>()> saturate_runtime_fixture;
    std::function<AccountConnection()> connection;
    std::function<void(AccountActivation)> activate_account_fixture;
    std::function<bool()> sign_in_cleanup_idle;
    std::function<void()> lock_fixture;
    std::function<void()> unlock_fixture;
    std::function<void()> focus;
    std::function<void()> leave_scheduled;
    std::function<QWidget*(QString)> open_archive_peer;
    std::function<QWidget*()> open_drawer;
    std::function<QDialog*()> login;
    std::function<QDialog*()> active_dialog;
    std::function<std::shared_ptr<backend::ChatBackend>()> client;
    std::function<std::string()> user;
    std::function<bool()> locked;
    std::function<bool()> logged_in;
    std::function<bool()> canonical_shared;
    std::function<std::uint64_t()> unread_count;
    std::function<bool()> unread_muted;
    std::function<void()> refresh_unread;
    std::function<void(QString, QString)> mark_read;
    std::function<void(QWidget*, QString, QString)> flag_menu;
    std::function<PeerMuteMenuState(QWidget*, QString, QString)> mute_menu;
    std::function<QDialog*(QWidget*, const QString&)> notification_category;
    std::function<std::optional<bool>(QString)> list_muted;
    std::function<std::optional<bool>(QWidget*, QString)> list_unread_mark;
    std::function<std::optional<bool>(QString)> list_mention;
    std::function<int()> unread_folder_count;
    std::function<void(QWidget*, QString)> open_peer;
    std::function<void(QWidget*)> read_archive;
    std::function<std::optional<backend::ChatFoldersResult>()> folder_state;
    std::function<std::optional<backend::NotificationRules>()> notification_rules;
    std::function<FolderMembershipMenuState(QWidget*, QString, QString, bool)> folder_menu;
    std::function<void(QString)> select_folder;
    std::function<std::shared_ptr<AccountRuntime>(const std::string&)> runtime;
    std::function<const chat::ChatStore&()> store;
    std::function<void(QString)> select_peer;
    std::function<void(QString)> set_text;
    std::function<QString()> text;
    std::function<void()> send;
    std::function<void(QString, QString)> send_from_archive;
    std::function<BubbleListView*()> timeline;
    std::function<std::optional<chat::ChatStore>(const std::string&)> cached;
};
std::function<void()> install_runtime_admission_fixture(AccountRuntimes& registry,
    const std::shared_ptr<backend::ChatBackend>& active);
void verify_retained_accounts(const RetainedAccountsSmokeActions& actions);
std::function<void()> make_retained_reply_completion_barrier(const QString& evidence);
} // namespace telegram_like::client::app_desktop
