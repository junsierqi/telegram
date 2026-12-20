#pragma once

#include "backend/backend_models.h"
#include "transport/json_value.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <ostream>
#include <utility>

namespace telegram_like::client::transport {

inline std::optional<backend::PollSnapshot> read_poll(const JsonObject& parent) {
    const auto* value = find_member(parent, "poll");
    const auto* object = value ? value->as_object() : nullptr;
    if (!object) return {};
    const auto* options = find_member(*object, "options");
    if (!options || !options->is_array() || options->as_array()->size() < 2 || options->as_array()->size() > 12) return {};
    const auto integer = [](const JsonValue* value) {
        const auto* number = value ? std::get_if<double>(&value->storage) : nullptr;
        return number && *number >= 0 && *number <= (std::numeric_limits<int>::max)()
            && std::floor(*number) == *number ? int(*number) : 0;
    };
    const auto flag = [&](std::string_view key, bool fallback = false) {
        const auto* item = find_member(*object, key);
        const auto* boolean = item ? std::get_if<bool>(&item->storage) : nullptr;
        return boolean ? *boolean : fallback;
    };
    backend::PollSnapshot result;
    result.multiple_choice = flag("multiple_choice");
    result.closed = flag("closed");
    for (const auto& [key, target] : {
            std::pair{"can_close", &result.can_close},
            std::pair{"can_add_option", &result.can_add_option}}) {
        if (const auto* capability = find_member(*object, key)) {
            if (const auto* allowed = std::get_if<bool>(&capability->storage)) {
                *target = *allowed;
            }
        }
    }
    result.revision = integer(find_member(*object, "revision"));
    result.total_voters = integer(find_member(*object, "total_voters"));
    result.description = string_or_empty(*object, "description");
    result.explanation = string_or_empty(*object, "explanation");
    auto explanation_photo = string_or_empty(*object, "explanation_photo_id");
    if (explanation_photo.size() <= 128) result.explanation_photo_id = std::move(explanation_photo);
    result.revoting = flag("revoting", true);
    result.results_hidden = flag("results_hidden");
    result.public_votes = flag("public_votes");
    result.open_answers = flag("open_answers");
    result.shuffle_options = flag("shuffle_options");
    result.quiz = flag("quiz");
    const auto* deadline_field = find_member(*object, "close_at_ms");
    const auto* deadline = deadline_field ? std::get_if<double>(&deadline_field->storage) : nullptr;
    if (deadline && *deadline >= 0 && *deadline <= 9007199254740991.0 && std::floor(*deadline) == *deadline)
        result.close_at_ms = static_cast<long long>(*deadline);
    for (const auto& choice : *options->as_array()) {
        const auto* entry = choice.as_object();
        if (!entry) return {};
        auto text = string_or_empty(*entry, "text");
        if (text.empty()) return {};
        result.options.push_back({std::move(text), integer(find_member(*entry, "vote_count")), {}});
    }
    if (const auto* photos = find_member(*object, "option_photo_ids"); photos && photos->is_array()
        && photos->as_array()->size() == result.options.size()) {
        for (std::size_t i = 0; i < result.options.size(); ++i) {
            const auto* id = (*photos->as_array())[i].as_string();
            if (id && id->size() <= 128) result.options[i].photo_attachment_id = *id;
        }
    }
    const auto read_choices = [&](std::string_view key) -> std::optional<std::vector<int>> {
        const auto* picks = find_member(*object, key);
        if (!picks || !picks->is_array() || picks->as_array()->size() > 12) return {};
        std::vector<int> selected;
        for (const auto& pick : *picks->as_array()) {
            const auto* number = std::get_if<double>(&pick.storage);
            if (number && *number >= 0 && *number < double(result.options.size()) && std::floor(*number) == *number)
                selected.push_back(int(*number));
        }
        return selected;
    };
    result.my_choices = read_choices("my_choices");
    if (auto correct = read_choices("correct_options")) result.correct_options = std::move(*correct);
    if (result.shuffle_options) {
        if (auto order = read_choices("option_order"); order && order->size() == result.options.size()) {
            auto sorted = *order;
            std::sort(sorted.begin(), sorted.end());
            if (std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end()) result.option_order = std::move(*order);
        }
    }
    return result;
}

inline bool valid_optional_poll(const JsonObject& parent) {
    const auto* value = find_member(parent, "poll");
    if (!value || std::holds_alternative<std::nullptr_t>(value->storage)) {
        return true;
    }
    const auto* object = value->as_object();
    const auto parsed = read_poll(parent);
    if (!object || !parsed) {
        return false;
    }
    const auto integer = [](const JsonValue* field, double maximum) {
        const auto* number = field ? std::get_if<double>(&field->storage) : nullptr;
        return number && std::isfinite(*number) && *number >= 0 && *number <= maximum
            && std::floor(*number) == *number;
    };
    for (const auto key : {"multiple_choice", "closed"}) {
        const auto* field = find_member(*object, key);
        if (!field || !std::get_if<bool>(&field->storage)) {
            return false;
        }
    }
    for (const auto key : {"revoting", "results_hidden", "quiz", "public_votes", "open_answers", "shuffle_options"}) {
        const auto* field = find_member(*object, key);
        if (field && !std::get_if<bool>(&field->storage)) {
            return false;
        }
    }
    for (const auto key : {"can_close", "can_add_option"}) {
        const auto* capability = find_member(*object, key);
        if (capability && !std::holds_alternative<std::nullptr_t>(capability->storage)
                && !std::get_if<bool>(&capability->storage)) {
            return false;
        }
    }
    for (const auto key : {"revision", "total_voters"}) {
        if (!integer(find_member(*object, key), (std::numeric_limits<int>::max)())) {
            return false;
        }
    }
    if (const auto* deadline = find_member(*object, "close_at_ms");
            deadline && !integer(deadline, 9007199254740991.0)) {
        return false;
    }
    for (const auto& item : *find_member(*object, "options")->as_array()) {
        if (!integer(find_member(*item.as_object(), "vote_count"), (std::numeric_limits<int>::max)())) {
            return false;
        }
    }
    const auto option_count = parsed->options.size();
    for (const auto key : {"my_choices", "correct_options", "option_order"}) {
        const auto* field = find_member(*object, key);
        if (!field || (std::string_view(key) != "correct_options"
                && std::holds_alternative<std::nullptr_t>(field->storage))) {
            continue;
        }
        const auto* choices = field->as_array();
        if (!choices || choices->size() > option_count
                || (std::string_view(key) == "option_order" && choices->size() != option_count)) {
            return false;
        }
        std::vector<int> seen;
        for (const auto& choice : *choices) {
            if (!integer(&choice, double(option_count - 1))) {
                return false;
            }
            const int index = int(std::get<double>(choice.storage));
            if (std::find(seen.begin(), seen.end(), index) != seen.end()) {
                return false;
            }
            seen.push_back(index);
        }
    }
    for (const auto key : {"description", "explanation", "explanation_photo_id"}) {
        const auto* field = find_member(*object, key);
        if (field && !field->is_string()) {
            return false;
        }
    }
    const auto valid_attachment = [](const JsonValue& field) {
        const auto* identifier = field.as_string();
        return identifier && identifier->size() <= 128 && identifier->find('\0') == std::string::npos;
    };
    if (const auto* field = find_member(*object, "explanation_photo_id"); field && !valid_attachment(*field)) {
        return false;
    }
    if (const auto* photos = find_member(*object, "option_photo_ids"); photos
            && !std::holds_alternative<std::nullptr_t>(photos->storage)) {
        const auto* entries = photos->as_array();
        if (!entries || entries->size() != option_count
                || !std::all_of(entries->begin(), entries->end(), valid_attachment)) {
            return false;
        }
    }
    return true;
}

template<typename WriteString>
void write_poll(std::ostream& out, const backend::PollSnapshot& poll, WriteString write_string) {
    out << "{\"multiple_choice\":" << (poll.multiple_choice ? "true" : "false")
        << ",\"closed\":" << (poll.closed ? "true" : "false")
        << ",\"total_voters\":" << poll.total_voters << ",\"revision\":" << poll.revision << ",\"options\":[";
    for (std::size_t i = 0; i < poll.options.size(); ++i) {
        if (i) out << ',';
        out << "{\"text\":";
        write_string(out, poll.options[i].text);
        out << ",\"vote_count\":" << poll.options[i].vote_count << '}';
    }
    out << ']';
    if (poll.can_close) {
        out << ",\"can_close\":" << (*poll.can_close ? "true" : "false");
    }
    if (poll.can_add_option) {
        out << ",\"can_add_option\":" << (*poll.can_add_option ? "true" : "false");
    }
    if (std::any_of(poll.options.begin(), poll.options.end(), [](const auto& option) {
        return !option.photo_attachment_id.empty();
    })) {
        out << ",\"option_photo_ids\":[";
        for (std::size_t i = 0; i < poll.options.size(); ++i) {
            if (i) out << ',';
            write_string(out, poll.options[i].photo_attachment_id);
        }
        out << ']';
    }
    const auto write_choices = [&out](const char* key, const std::vector<int>& choices) {
        out << ",\"" << key << "\":[";
        for (std::size_t i = 0; i < choices.size(); ++i) {
            if (i) out << ',';
            out << choices[i];
        }
        out << ']';
    };
    if (poll.my_choices) write_choices("my_choices", *poll.my_choices);
    if (!poll.correct_options.empty()) write_choices("correct_options", poll.correct_options);
    if (!poll.option_order.empty()) write_choices("option_order", poll.option_order);
    out << ",\"revoting\":" << (poll.revoting ? "true" : "false")
        << ",\"results_hidden\":" << (poll.results_hidden ? "true" : "false")
        << ",\"public_votes\":" << (poll.public_votes ? "true" : "false")
        << ",\"open_answers\":" << (poll.open_answers ? "true" : "false")
        << ",\"shuffle_options\":" << (poll.shuffle_options ? "true" : "false")
        << ",\"quiz\":" << (poll.quiz ? "true" : "false") << ",\"close_at_ms\":" << poll.close_at_ms
        << ",\"description\":";
    write_string(out, poll.description);
    out << ",\"explanation\":";
    write_string(out, poll.explanation);
    if (!poll.explanation_photo_id.empty()) {
        out << ",\"explanation_photo_id\":";
        write_string(out, poll.explanation_photo_id);
    }
    out << '}';
}

} // namespace telegram_like::client::transport
