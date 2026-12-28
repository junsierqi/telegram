#include "app_desktop/sharing/link_sharing_controller.h"

#include "backend/story_album_link.h"
#include "backend/business_chat_link.h"
#include "backend/invitation_link.h"

#include <QPointer>
#include <QString>
#include <algorithm>
#include <set>

namespace telegram_like::client::app_desktop {
namespace {

using Recipient = LinkSharingController::Recipient;

struct SourceLink : backend::AckResult {
    std::string url;
};

SourceLink read_source(backend::ChatBackend& provider, const LinkSharingController::Source& source) {
    const auto domain = source.domain;
    const auto& owner = source.owner;
    const auto& id = source.id;
    SourceLink result;
    if (domain == LinkSharingController::Domain::StoryAlbum) {
        const auto link = provider.story_album_link(owner, id);
        static_cast<backend::AckResult&>(result) = {link.ok, link.error_code, link.error_message};
        if (link.ok && (link.owner_user_id != owner || link.album.id != id
                || backend::story_album_id_from_public_link(link.url) != id)) {
            static_cast<backend::AckResult&>(result) = {false, "bad_response", "The server returned a different Story album."};
        }
        result.url = result.ok ? link.url : std::string{};
        return result;
    }
    if (provider.user_id() != owner) {
        static_cast<backend::AckResult&>(result) = {false, "account_changed", "The account changed. Reopen Share."};
        return result;
    }
    if (domain == LinkSharingController::Domain::InvitationLink) {
        const auto link = provider.conversation_invite_source(source.conversation_id, id, source.token);
        static_cast<backend::AckResult&>(result) = {link.ok, link.error_code, link.error_message};
        if (link.ok && (link.conversation_id != source.conversation_id || link.invite.invite_id != id
                || link.token != source.token || backend::invitation_token_from_link(link.url) != source.token)) {
            static_cast<backend::AckResult&>(result) = {false, "bad_response", "The server returned a different invitation."};
        }
        result.url = result.ok ? link.url : std::string{};
        return result;
    }
    if (domain != LinkSharingController::Domain::BusinessChatLink) {
        static_cast<backend::AckResult&>(result) = {false, "unsupported", "This source cannot be shared."};
        return result;
    }
    // Resolving a Business link records a visit. Source checks must remain reads.
    const auto links = provider.business_links();
    static_cast<backend::AckResult&>(result) = {links.ok, links.error_code, links.error_message};
    if (!links.ok) {
        return result;
    }
    const auto found = std::find_if(links.links.begin(), links.links.end(),
        [&](const auto& value) { return value.id == id; });
    if (found == links.links.end()) {
        static_cast<backend::AckResult&>(result) = {false, "business_link_not_found", "This chat link is no longer available."};
    } else if (backend::business_chat_link_id(found->url) != id) {
        static_cast<backend::AckResult&>(result) = {false, "bad_response", "The server returned a different chat link."};
    } else {
        result.url = found->url;
    }
    return result;
}


backend::AckResult check_targets(backend::ChatBackend& provider,
    const std::vector<Recipient>& recipients, const std::string& text,
    const backend::MessageSendOptions& options, const backend::TextFormatting& formatting,
    std::vector<Recipient>* allowed = nullptr,
    const LinkSharingController::PhotoContent* photo = nullptr) {
    for (std::size_t offset = 0; offset < recipients.size(); offset += 100) {
        std::vector<backend::TextSendTarget> batch;
        const auto end = (std::min)(offset + 100, recipients.size());
        for (auto index = offset; index < end; ++index) {
            batch.push_back(recipients[index].target);
        }
        backend::TextSendPreflight result;
        if (photo) {
            backend::PhotoSendPreflightRequest request;
            request.targets = std::move(batch);
            request.filename = photo->filename;
            request.mime_type = photo->mime_type;
            request.size_bytes = photo->size_bytes;
            request.caption = photo->captured_url;
            request.comment = text;
            request.formatting = formatting;
            request.silent = options.silent;
            request.scheduled_at_ms = options.scheduled_at_ms;
            result = provider.preflight_photo_send(request);
            batch = std::move(request.targets);
        } else {
            result = provider.preflight_text_send(batch, text, options, formatting);
        }
        if (!result.ok) {
            return {false, result.error_code, result.error_message};
        }
        if (result.checks.size() != batch.size()) {
            return {false, "bad_response", "The send permissions could not be confirmed."};
        }
        for (std::size_t index = 0; index < batch.size(); ++index) {
            const auto& check = result.checks[index];
            if (check.target != batch[index]) {
                return {false, "bad_response", "The send permissions refer to another chat."};
            }
            if (allowed) {
                if (check.allowed) {
                    allowed->push_back(recipients[offset + index]);
                }
            } else if (!check.allowed) {
                return {false, check.error_code, recipients[offset + index].name + ": " + check.error_message};
            }
        }
    }
    return {true, {}, {}};
}

std::vector<Recipient> collect_recipients(const backend::SyncResult& sync,
    const backend::ContactListResult& contacts, const std::string& actor,
    const std::vector<std::string>& blocked) {
    std::vector<Recipient> result;
    std::set<std::string> users;
    std::set<std::string> conversations;
    const auto add_user = [&](const std::string& user, const std::string& name) {
        if (std::find(blocked.begin(), blocked.end(), user) == blocked.end() && users.insert(user).second) {
            result.push_back({"u:" + user, {{}, user}, user, user == actor ? "Saved Messages" : name, user == actor});
        }
    };
    for (const auto& peer : sync.conversations) {
        if (peer.conversation_id.empty() || peer.peer_kind == "service"
            || !conversations.insert(peer.conversation_id).second) {
            continue;
        }
        const bool direct = peer.peer_kind == "user" || peer.peer_kind == "saved";
        std::string user;
        if (direct) {
            for (const auto& participant : peer.participant_user_ids) {
                if (participant != actor) {
                    user = participant;
                    break;
                }
            }
            if (user.empty()) {
                user = actor;
            }
            if (std::find(blocked.begin(), blocked.end(), user) != blocked.end() || !users.insert(user).second) {
                continue;
            }
        }
        auto name = user == actor ? std::string("Saved Messages") : peer.title;
        if (!user.empty()) {
            const auto contact = std::find_if(contacts.contacts.begin(), contacts.contacts.end(),
                [&](const auto& value) { return value.user_id == user; });
            if (contact != contacts.contacts.end()) {
                name = contact->display_name;
            }
        }
        result.push_back({"c:" + peer.conversation_id, {peer.conversation_id, {}}, user, name, user == actor});
    }
    add_user(actor, "Saved Messages");
    for (const auto& contact : contacts.contacts) {
        add_user(contact.user_id, contact.display_name);
    }
    std::stable_partition(result.begin(), result.end(), [](const auto& value) { return value.saved; });
    return result;
}

} // namespace

LinkSharingController::LinkSharingController(QObject* parent,
    std::shared_ptr<backend::ChatBackend> provider, Domain domain, std::string owner, std::string source_id,
    std::function<bool()> context_valid)
    : LinkSharingController(parent, std::move(provider),
        Source{domain, std::move(owner), std::move(source_id), {}, {}}, std::move(context_valid)) {
}

LinkSharingController::LinkSharingController(QObject* parent,
    std::shared_ptr<backend::ChatBackend> provider, Source source, std::function<bool()> context_valid)
    : QObject(parent), provider_(std::move(provider)), source_(std::move(source)), actor_(provider_->user_id()),
      session_(provider_->session_id()), context_valid_(std::move(context_valid)), requests_(this),
      cancelled_(std::make_shared<std::atomic<bool>>(false)) {
    setObjectName(source_.domain == Domain::StoryAlbum ? "projectStoryAlbumSharingController"
        : source_.domain == Domain::BusinessChatLink ? "projectBusinessLinkSharingController"
        : "projectInvitationLinkSharingController");
}

LinkSharingController::LinkSharingController(QObject* parent,
    std::shared_ptr<backend::ChatBackend> provider, Source source, std::function<bool()> context_valid,
    PhotoContent photo)
    : LinkSharingController(parent, std::move(provider), std::move(source), std::move(context_valid)) {
    photo_ = std::move(photo);
}

LinkSharingController::~LinkSharingController() {
    requests_.invalidate();
    cancelled_->store(true);
}

bool LinkSharingController::valid() const {
    return !cancelled_->load() && context_valid_() && provider_->user_id() == actor_
        && provider_->session_id() == session_;
}

void LinkSharingController::cancel() {
    cancelled_->store(true);
    requests_.next_generation();
}

void LinkSharingController::set_busy(bool value) {
    busy_ = value;
    if (busy_changed) {
        busy_changed(value);
    }
}

void LinkSharingController::load() {
    if (busy_ || search_pending_ || !valid()) {
        return;
    }
    set_busy(true);
    const auto token = requests_.capture();
    requests_.run([this, token, provider = provider_, source = source_, actor = actor_, photo = photo_] {
        const auto link = read_source(*provider, source);
        backend::AckResult status{link.ok, link.error_code, link.error_message};
        std::vector<Recipient> recipients;
        std::vector<std::string> blocked;
        if (link.ok && photo && (source.domain != Domain::BusinessChatLink
                || photo->captured_url != link.url)) {
            status = {false, "business_link_changed", "This QR link changed. Reopen QR Code to render it again."};
        }
        if (status.ok) {
            const auto contacts = provider->list_contacts();
            const auto blocked_users = provider->list_blocked_users();
            const auto sync = provider->conversation_sync();
            if (!contacts.ok || !blocked_users.ok || !sync.ok) {
                status = {false, "recipient_load_failed", "The recipient list could not be loaded. Retry to reload."};
            } else {
                for (const auto& user : blocked_users.users) {
                    blocked.push_back(user.user_id);
                }
                const auto all = collect_recipients(sync, contacts, actor, blocked);
                backend::MessageSendOptions options;
                options.clear_draft = false;
                status = check_targets(*provider, all, photo ? std::string{} : link.url, options, {},
                    &recipients, photo ? &*photo : nullptr);
            }
        }
        async::QtRequestContext::post(token, [this, status, link, recipients = std::move(recipients),
                                               blocked = std::move(blocked)]() mutable {
            if (!valid()) {
                return;
            }
            url_ = status.ok ? link.url : std::string{};
            recipients_ = status.ok ? std::move(recipients) : std::vector<Recipient>{};
            blocked_ = std::move(blocked);
            set_busy(false);
            const QPointer<LinkSharingController> guard(this);
            if (loaded) {
                auto message = status.error_message;
                if (!status.ok && message.empty()) {
                    message = source_.domain == Domain::StoryAlbum
                        ? "This Story album is not available. Retry to reload."
                        : source_.domain == Domain::BusinessChatLink
                            ? "This chat link is not available. Retry to reload."
                            : "This invitation is not available. Retry to reload.";
                }
                loaded(recipients_, status.ok ? std::string{} : message);
            }
            if (guard && valid() && !query_.empty()) {
                begin_search();
            }
        });
    });
}

void LinkSharingController::confirm_copy(std::function<void(backend::AckResult)> complete) {
    if (!valid() || busy_ || url_.empty()) {
        return;
    }
    set_busy(true);
    const auto token = requests_.capture();
    requests_.run([this, token, provider = provider_, source = source_, expected = url_, complete = std::move(complete)]() mutable {
        backend::AckResult status;
        if (source.domain == Domain::StoryAlbum) {
            const auto resolved = provider->resolve_story_album_link(expected);
            status = {resolved.ok && resolved.url == expected, resolved.error_code, resolved.error_message};
        } else {
            const auto link = read_source(*provider, source);
            status = {link.ok && link.url == expected, link.error_code, link.error_message};
        }
        if (!status.ok && status.error_message.empty()) {
            status.error_message = "This link is no longer available. Reopen Share to reload it.";
        }
        async::QtRequestContext::post(token, [this, status, complete = std::move(complete)]() mutable {
            if (!valid()) {
                return;
            }
            set_busy(false);
            if (complete) {
                complete(std::move(status));
            }
        });
    });
}

void LinkSharingController::search(std::string query) {
    query_ = std::move(query);
    ++query_revision_;
    if (!busy_ && !search_pending_ && valid() && !url_.empty()) {
        begin_search();
    }
}

void LinkSharingController::begin_search() {
    if (!valid()) {
        return;
    }
    if (query_.empty()) {
        if (loaded) {
            loaded(recipients_, {});
        }
        return;
    }
    search_pending_ = true;
    const auto token = requests_.capture();
    requests_.run([this, token, provider = provider_, query = query_, revision = query_revision_,
                     existing = recipients_, blocked = blocked_, url = url_, photo = photo_] {
        const auto result = provider->search_users(query, 100);
        std::vector<Recipient> matches;
        std::set<std::string> seen;
        const auto needle = QString::fromStdString(query);
        for (const auto& value : existing) {
            if (QString::fromStdString(value.name).contains(needle, Qt::CaseInsensitive)) {
                matches.push_back(value);
                if (!value.user_id.empty()) {
                    seen.insert(value.user_id);
                }
            }
        }
        if (result.ok) {
            for (const auto& user : result.results) {
                if (!seen.insert(user.user_id).second
                    || std::find(blocked.begin(), blocked.end(), user.user_id) != blocked.end()) {
                    continue;
                }
                const auto found = std::find_if(existing.begin(), existing.end(),
                    [&](const auto& value) { return value.user_id == user.user_id; });
                matches.push_back(found != existing.end() ? *found
                    : Recipient{"u:" + user.user_id, {{}, user.user_id}, user.user_id, user.display_name, false});
            }
        }
        backend::MessageSendOptions options;
        options.clear_draft = false;
        std::vector<Recipient> allowed;
        const auto status = result.ok ? check_targets(*provider, matches, photo ? std::string{} : url,
            options, {}, &allowed, photo ? &*photo : nullptr)
            : backend::AckResult{false, result.error_code, result.error_message};
        async::QtRequestContext::post(token, [this, revision, allowed = std::move(allowed), status]() mutable {
            if (!valid()) {
                return;
            }
            search_pending_ = false;
            if (revision != query_revision_) {
                if (!busy_) {
                    begin_search();
                }
                return;
            }
            if (loaded) {
                loaded(status.ok ? std::move(allowed) : std::vector<Recipient>{},
                    status.ok ? std::string{} : "Search could not be completed. Try again.");
            }
        });
    });
}

void LinkSharingController::prepare(std::vector<Recipient> recipients, std::string comment,
    backend::TextFormatting formatting, backend::MessageSendOptions options,
    std::function<void(Prepared)> complete) {
    if (!valid() || busy_ || recipients.empty() || url_.empty()) {
        return;
    }
    if (std::any_of(formatting.spans.begin(), formatting.spans.end(), [](const auto& span) {
            return span.offset < 0 || span.offset > 4096;
        }) || std::any_of(formatting.blocks.begin(), formatting.blocks.end(), [](const auto& block) {
            return block.position < 0 || block.position > 4096;
        })) {
        Prepared error;
        error.error_code = "invalid_input_payload";
        error.error_message = "The comment formatting could not be prepared.";
        if (complete) {
            complete(std::move(error));
        }
        return;
    }
    set_busy(true);
    const auto token = requests_.capture();
    requests_.run([this, token, provider = provider_, source = source_, url = url_,
                     revision = query_revision_, photo = photo_,
                     recipients = std::move(recipients), comment = std::move(comment), formatting = std::move(formatting),
                     options, complete = std::move(complete)]() mutable {
        Prepared result;
        result.options = options;
        result.options.clear_draft = false;
        result.photo = photo.has_value();
        result.caption = photo ? url : std::string{};
        result.text = photo ? comment : url + (comment.empty() ? std::string{} : "\n" + comment);
        const auto shift = photo ? 0 : static_cast<int>(url.size() + (comment.empty() ? 0 : 1));
        for (auto& span : formatting.spans) {
            span.offset += shift;
        }
        for (auto& block : formatting.blocks) {
            block.position += shift;
        }
        result.formatting = std::move(formatting);
        const auto link = read_source(*provider, source);
        backend::AckResult status{link.ok, link.error_code, link.error_message};
        if (link.ok && link.url != url) {
            status = {false, source.domain == Domain::StoryAlbum ? "story_album_link_changed"
                    : source.domain == Domain::BusinessChatLink ? "business_link_changed" : "invitation_link_changed",
                source.domain == Domain::StoryAlbum
                    ? "This album link changed. Reopen Share to reload it. Your comment is kept."
                    : source.domain == Domain::BusinessChatLink
                        ? "This chat link changed. Reopen Share to reload it. Your comment is kept."
                        : "This invitation changed. Reopen Share to reload it. Your comment is kept."};
        }
        if (status.ok) {
            const auto blocked = provider->list_blocked_users();
            if (!blocked.ok) {
                status = {false, blocked.error_code, "The blocked users could not be checked. Try again."};
            } else {
                for (const auto& recipient : recipients) {
                    if (!recipient.user_id.empty() && std::any_of(blocked.users.begin(), blocked.users.end(),
                            [&](const auto& user) { return user.user_id == recipient.user_id; })) {
                        status = {false, "recipient_blocked", recipient.name + ": Unblock this user before sharing."};
                        break;
                    }
                }
            }
        }
        if (status.ok) {
            status = check_targets(*provider, recipients, result.text, result.options, result.formatting,
                nullptr, photo ? &*photo : nullptr);
        }
        static_cast<backend::AckResult&>(result) = status;
        result.recipients = std::move(recipients);
        async::QtRequestContext::post(token, [this, revision, result = std::move(result), complete = std::move(complete)]() mutable {
            if (!valid()) {
                return;
            }
            set_busy(false);
            const QPointer<LinkSharingController> guard(this);
            if (complete) {
                complete(std::move(result));
            }
            if (guard && valid() && !busy_ && !search_pending_ && revision != query_revision_) {
                begin_search();
            }
        });
    });
}

} // namespace telegram_like::client::app_desktop
