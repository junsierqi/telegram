#pragma once

#include "backend/backend_models.h"

#include <algorithm>
#include <string_view>

namespace telegram_like::client::backend {

[[nodiscard]] inline bool valid_forward_poll(const PollSnapshot& poll, std::string_view question) noexcept {
    // Option byte ceilings cover creation limits; historical questions can contain earlier message edits.
    if (question.empty()
            || poll.options.size() < 2 || poll.options.size() > 12 || poll.total_voters < 0 || poll.revision < 0
            || !poll.description.empty() || poll.close_at_ms || poll.results_hidden || poll.public_votes || poll.open_answers
            || poll.shuffle_options || !poll.option_order.empty() || !poll.explanation_photo_id.empty()
            || (poll.closed && poll.can_close.value_or(false))) {
        return false;
    }
    for (const auto& option : poll.options) {
        if (option.text.empty() || option.text.size() > 400
                || option.vote_count < 0 || option.vote_count > poll.total_voters || !option.photo_attachment_id.empty()) {
            return false;
        }
    }
    const auto valid_choices = [&](const std::vector<int>& choices) {
        if (choices.size() > (poll.multiple_choice ? poll.options.size() : 1)) {
            return false;
        }
        for (auto current = choices.begin(); current != choices.end(); ++current) {
            if (*current < 0 || static_cast<std::size_t>(*current) >= poll.options.size()
                    || std::find(choices.begin(), current, *current) != current) {
                return false;
            }
        }
        return true;
    };
    if (poll.my_choices && !valid_choices(*poll.my_choices)) {
        return false;
    }
    if (poll.quiz) {
        if (poll.revoting || poll.explanation.size() > 800 || !valid_choices(poll.correct_options)
                || (poll.correct_options.empty() && !poll.explanation.empty())) {
            return false;
        }
    } else if (!poll.revoting || !poll.correct_options.empty() || !poll.explanation.empty()) {
        return false;
    }
    return true;
}

[[nodiscard]] inline bool same_forward_poll_definition(const PollSnapshot& left, const PollSnapshot& right) noexcept {
    // Feedback already visible to this viewer is immutable; an answer/close may reveal previously hidden feedback.
    const bool feedback = !left.correct_options.empty()
        ? left.correct_options == right.correct_options && left.explanation == right.explanation
        : right.correct_options.empty() || right.closed || (right.my_choices && !right.my_choices->empty());
    return feedback && left.quiz == right.quiz && left.revoting == right.revoting
        && left.multiple_choice == right.multiple_choice && left.options.size() == right.options.size()
        && std::equal(left.options.begin(), left.options.end(), right.options.begin(), [](const auto& a, const auto& b) {
            return a.text == b.text;
        });
}

} // namespace telegram_like::client::backend
