#pragma once

#include "backend/backend_models.h"
#include "transport/json_value.h"

#include <cmath>
#include <limits>
#include <ostream>
#include <unordered_set>

namespace telegram_like::client::transport {

inline std::optional<backend::ChecklistSnapshot> read_checklist(const JsonObject& parent) {
    const auto* value = find_member(parent, "checklist");
    const auto* object = value ? value->as_object() : nullptr;
    if (!object) return {};
    const auto* tasks = find_member(*object, "tasks");
    if (!tasks || !tasks->is_array() || tasks->as_array()->empty() || tasks->as_array()->size() > 30) return {};
    const auto number = [](const JsonObject& parent, std::string_view name, double ceiling) -> long long {
        const auto* field = find_member(parent, name);
        const auto* value = field ? std::get_if<double>(&field->storage) : nullptr;
        return value && *value >= 0 && *value <= ceiling && std::floor(*value) == *value
            ? static_cast<long long>(*value) : 0;
    };
    const auto flag = [&](std::string_view name) {
        const auto* field = find_member(*object, name);
        const auto* value = field ? std::get_if<bool>(&field->storage) : nullptr;
        return value && *value;
    };
    backend::ChecklistSnapshot result;
    result.revision = int(number(*object, "revision", (std::numeric_limits<int>::max)()));
    result.allow_add = flag("allow_add");
    result.allow_mark = flag("allow_mark");
    std::unordered_set<int> ids;
    for (const auto& item : *tasks->as_array()) {
        const auto* task = item.as_object();
        if (!task) return {};
        const auto id = int(number(*task, "task_id", (std::numeric_limits<int>::max)()));
        auto text = string_or_empty(*task, "text");
        if (id < 1 || !ids.insert(id).second || text.empty()) return {};
        result.tasks.push_back({id, std::move(text), string_or_empty(*task, "done_by"),
            number(*task, "done_at_ms", 9007199254740991.0)});
    }
    return result.revision > 0 ? std::optional(std::move(result)) : std::nullopt;
}

template<typename WriteString>
void write_checklist(std::ostream& out, const backend::ChecklistSnapshot& checklist, WriteString write_string) {
    out << "{\"allow_add\":" << (checklist.allow_add ? "true" : "false")
        << ",\"allow_mark\":" << (checklist.allow_mark ? "true" : "false")
        << ",\"revision\":" << checklist.revision << ",\"tasks\":[";
    for (std::size_t index = 0; index < checklist.tasks.size(); ++index) {
        if (index) out << ',';
        const auto& task = checklist.tasks[index];
        out << "{\"task_id\":" << task.id << ",\"text\":";
        write_string(out, task.text);
        out << ",\"done_by\":";
        write_string(out, task.done_by);
        out << ",\"done_at_ms\":" << task.done_at_ms << '}';
    }
    out << "]}";
}

} // namespace telegram_like::client::transport
