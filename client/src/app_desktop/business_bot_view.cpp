#include "app_desktop/business_bot_view.h"

#include <algorithm>
#include <array>

namespace telegram_like::client::app_desktop {
namespace {

constexpr std::array<std::string_view, 4> recipient_types = {
    "new_chats", "existing_chats", "contacts", "non_contacts",
};

PreviewBusinessBot bot_view(const backend::BusinessBotIdentity& value) {
    return {value.id, QString::fromStdString(value.username), QString::fromStdString(value.name),
        value.is_bot, value.supports_business, value.own_result};
}

QStringList user_view(const std::vector<std::string>& users) {
    QStringList result;
    for (const auto& user : users) {
        result.push_back(QString::fromStdString(user));
    }
    return result;
}

int type_view(const std::vector<std::string>& types) {
    int result = 0;
    for (std::size_t index = 0; index < recipient_types.size(); ++index) {
        if (std::find(types.begin(), types.end(), recipient_types[index]) != types.end()) {
            result |= 1 << index;
        }
    }
    return result;
}

std::vector<std::string> user_configuration(const QStringList& users) {
    std::vector<std::string> result;
    for (const auto& user : users) {
        result.push_back(user.toStdString());
    }
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}

std::vector<std::string> type_configuration(int types) {
    std::vector<std::string> result;
    for (std::size_t index = 0; index < recipient_types.size(); ++index) {
        if (types & (1 << index)) {
            result.emplace_back(recipient_types[index]);
        }
    }
    std::sort(result.begin(), result.end());
    return result;
}

} // namespace

PreviewBusinessBotsSnapshot business_bots_view(const backend::BusinessBots& value,
    const std::string& account_scope, const std::vector<backend::BusinessBotIdentity>& catalogue) {
    PreviewBusinessBotsSnapshot result;
    result.actor = value.user_id;
    result.account_scope = account_scope;
    result.revision = value.revision;
    result.can_edit = value.can_edit;
    result.catalog_available = value.configuration_available;
    result.configuration.bot_id = value.configuration.bot_id;
    result.configuration.permissions = value.configuration.permissions;
    const auto& recipients = value.configuration.recipients;
    auto& view = result.configuration.recipients;
    view.all_except = recipients.all_except;
    view.included_types = type_view(recipients.include_types);
    view.excluded_types = type_view(recipients.exclude_types);
    view.included_users = user_view(recipients.include_users);
    view.excluded_users = user_view(recipients.exclude_users);
    if (value.current_bot) {
        result.current_bot = bot_view(*value.current_bot);
    }
    for (const auto& bot : catalogue) {
        result.catalog.push_back(bot_view(bot));
    }
    return result;
}

PreviewBusinessBotLookup business_bot_lookup_view(const backend::BusinessBotLookup& value,
    const std::string& account_scope, unsigned long long revision) {
    PreviewBusinessBotLookup result;
    result.actor = value.user_id;
    result.account_scope = account_scope;
    result.revision = revision;
    result.query = QString::fromStdString(value.query);
    if (!value.ok) {
        result.error = QString::fromStdString(value.error_message.empty() ? value.error_code : value.error_message);
        return result;
    }
    result.state = value.state == backend::BusinessBotLookupState::Empty ? PreviewBusinessBotLookupState::Empty
        : value.state == backend::BusinessBotLookupState::Unsupported ? PreviewBusinessBotLookupState::Unsupported
        : PreviewBusinessBotLookupState::Ready;
    for (const auto& bot : value.bots) {
        result.bots.push_back(bot_view(bot));
    }
    return result;
}

backend::BusinessBotConfiguration business_bot_configuration(const PreviewBusinessBotConfiguration& value) {
    backend::BusinessBotConfiguration result;
    result.bot_id = value.bot_id;
    result.permissions = value.permissions;
    const auto& recipients = value.recipients;
    result.recipients.all_except = recipients.all_except;
    result.recipients.include_types = type_configuration(recipients.included_types);
    result.recipients.exclude_types = type_configuration(recipients.excluded_types);
    result.recipients.include_users = user_configuration(recipients.included_users);
    result.recipients.exclude_users = user_configuration(recipients.excluded_users);
    return result;
}

} // namespace telegram_like::client::app_desktop
