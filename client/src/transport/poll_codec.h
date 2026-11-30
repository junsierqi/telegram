#pragma once

#include "backend/backend_models.h"
#include "transport/json_value.h"

#include <cmath>
#include <limits>
#include <ostream>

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
    const auto flag = [&](std::string_view key) {
        const auto* item = find_member(*object, key);
        const auto* boolean = item ? std::get_if<bool>(&item->storage) : nullptr;
        return boolean && *boolean;
    };
    backend::PollSnapshot result;
    result.multiple_choice = flag("multiple_choice");
    result.closed = flag("closed");
    result.revision = integer(find_member(*object, "revision"));
    result.total_voters = integer(find_member(*object, "total_voters"));
    for (const auto& choice : *options->as_array()) {
        const auto* entry = choice.as_object();
        if (!entry) return {};
        auto text = string_or_empty(*entry, "text");
        if (text.empty()) return {};
        result.options.push_back({std::move(text), integer(find_member(*entry, "vote_count"))});
    }
    if (const auto* picks = find_member(*object, "my_choices"); picks && picks->is_array() && picks->as_array()->size() <= 12) {
        result.my_choices.emplace();
        for (const auto& pick : *picks->as_array()) {
            const auto* number = std::get_if<double>(&pick.storage);
            if (number && *number >= 0 && *number < double(result.options.size()) && std::floor(*number) == *number)
                result.my_choices->push_back(int(*number));
        }
    }
    return result;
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
    if (poll.my_choices) {
        out << ",\"my_choices\":[";
        for (std::size_t i = 0; i < poll.my_choices->size(); ++i) {
            if (i) out << ',';
            out << (*poll.my_choices)[i];
        }
        out << ']';
    }
    out << '}';
}

} // namespace telegram_like::client::transport
