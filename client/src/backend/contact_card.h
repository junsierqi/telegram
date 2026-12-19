#pragma once

#include "backend/backend_models.h"
#include "backend/contact_selection.h"
#include "contacts/vcard.h"

namespace telegram_like::client::backend {

namespace detail {
inline bool valid_contact_card_text(std::string_view text, std::size_t limit, bool required) noexcept {
    std::size_t offset = 0;
    std::size_t count = 0;
    bool nonblank = false;
    while (offset < text.size()) {
        std::uint32_t scalar = 0;
        if (!read_contact_scalar(text, offset, scalar) || ++count > limit || scalar < 32 || scalar == 127) {
            return false;
        }
        nonblank = nonblank || (!contact_id_space(scalar) && scalar != 0x85);
    }
    return !required || nonblank;
}
} // namespace detail

[[nodiscard]] inline bool valid_message_contact_card(const ContactCard& card) noexcept {
    if ((!card.user_id.empty() && !valid_contact_user_id(card.user_id))
            || !detail::valid_contact_card_text(card.display_name, 256, true)
            || !detail::valid_contact_card_text(card.username, 128, false)
            || (card.user_id.empty() && !card.username.empty())
            || card.vcard.size() > contacts::MAX_VCARD_BYTES) {
        return false;
    }
    // Canonical legacy snapshots can redact both identity and details. Creation validates its own intent.
    // The service validates vCard grammar. Preserve opaque data without deriving an account identity.
    std::size_t offset = 0;
    while (offset < card.vcard.size()) {
        std::uint32_t scalar = 0;
        if (!detail::read_contact_scalar(card.vcard, offset, scalar) || scalar == 127
                || (scalar < 32 && scalar != '\r' && scalar != '\n' && scalar != '\t')) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline bool equal_contact_card(
        const std::optional<ContactCard>& left, const std::optional<ContactCard>& right) noexcept {
    return left.has_value() == right.has_value()
        && (!left || (left->user_id == right->user_id && left->display_name == right->display_name
            && left->username == right->username && left->vcard == right->vcard));
}

} // namespace telegram_like::client::backend
