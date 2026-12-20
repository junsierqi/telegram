#pragma once

#include "backend/backend_models.h"

#include <algorithm>
#include <string_view>

namespace telegram_like::client::backend {

[[nodiscard]] inline bool valid_forward_poll(const PollSnapshot& poll, std::string_view question) noexcept {
    // Option byte ceilings cover creation limits; historical questions can contain earlier message edits.
    if (question.empty()
            || poll.options.size() < 2 || poll.options.size() > 12 || poll.total_voters < 0 || poll.revision < 0
            || poll.description.size() > 4096 || poll.close_at_ms < 0 || poll.close_at_ms > 9007199254740991LL
            || (poll.results_hidden && (!poll.close_at_ms || poll.closed || poll.total_voters != 0))
            || (poll.open_answers && (!poll.public_votes || poll.quiz))
            || (!poll.shuffle_options && !poll.option_order.empty())
            || poll.explanation_photo_id.size() > 128
            || poll.explanation_photo_id.find('\0') != std::string::npos
            || (poll.closed && poll.can_close.value_or(false))
            || (poll.can_add_option.value_or(false)
                && (!poll.open_answers || poll.closed || poll.options.size() >= 12))) {
        return false;
    }
    for (const auto& option : poll.options) {
        if (option.text.empty() || option.text.size() > 400
                || option.vote_count < 0 || option.vote_count > poll.total_voters
                || option.photo_attachment_id.size() > 128
                || option.photo_attachment_id.find('\0') != std::string::npos) {
            return false;
        }
    }
    if (!poll.option_order.empty()) {
        if (poll.option_order.size() != poll.options.size()) {
            return false;
        }
        for (auto current = poll.option_order.begin(); current != poll.option_order.end(); ++current) {
            if (*current < 0 || static_cast<std::size_t>(*current) >= poll.options.size()
                    || std::find(poll.option_order.begin(), current, *current) != current) {
                return false;
            }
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
        if (poll.explanation.size() > 800 || !valid_choices(poll.correct_options)
                || (poll.correct_options.empty() && (!poll.explanation.empty() || !poll.explanation_photo_id.empty()))) {
            return false;
        }
    } else if (!poll.correct_options.empty() || !poll.explanation.empty() || !poll.explanation_photo_id.empty()) {
        return false;
    }
    return true;
}

[[nodiscard]] inline bool valid_forward_poll_progress(const PollSnapshot& expected, const PollSnapshot& current) noexcept {
    // Feedback already visible to this viewer is immutable; an answer/close may reveal previously hidden feedback.
    const bool feedback = !expected.correct_options.empty()
        ? expected.correct_options == current.correct_options && expected.explanation == current.explanation
            && expected.explanation_photo_id == current.explanation_photo_id
        : current.correct_options.empty() || current.closed || (current.my_choices && !current.my_choices->empty());
    const bool results = expected.results_hidden == current.results_hidden
        || (expected.results_hidden && !current.results_hidden && current.closed);
    const bool growing = current.options.size() > expected.options.size();
    if (current.options.size() < expected.options.size() || current.options.size() > 12
            || (growing && (!expected.open_answers || expected.closed || current.revision <= expected.revision))) {
        return false;
    }
    for (std::size_t index = expected.options.size(); index < current.options.size(); ++index) {
        if (!current.options[index].photo_attachment_id.empty()) {
            return false;
        }
    }
    if (expected.option_order.empty()) {
        if (!current.option_order.empty()) {
            return false;
        }
    } else {
        std::size_t index = 0;
        for (const auto option : current.option_order) {
            if (option >= 0 && static_cast<std::size_t>(option) < expected.options.size()) {
                if (index >= expected.option_order.size() || expected.option_order[index++] != option) {
                    return false;
                }
            }
        }
        if (index != expected.option_order.size()) {
            return false;
        }
    }
    return feedback && results && expected.quiz == current.quiz && expected.revoting == current.revoting
        && expected.description == current.description && expected.close_at_ms == current.close_at_ms
        && expected.public_votes == current.public_votes && expected.shuffle_options == current.shuffle_options
        && expected.open_answers == current.open_answers
        && expected.multiple_choice == current.multiple_choice
        && std::equal(expected.options.begin(), expected.options.end(), current.options.begin(), [](const auto& a, const auto& b) {
            return a.text == b.text && a.photo_attachment_id == b.photo_attachment_id;
        });
}

} // namespace telegram_like::client::backend
