#include "calls/call_history_groups.h"

#include <iostream>
#include <stdexcept>

namespace {
using namespace telegram_like::client::calls;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
} // namespace

int main() {
    try {
        require(group_call_history({})->empty(), "Empty history created a row");
        std::vector<CallHistoryEntryKey> entries{
            {"call-newest", "peer-one", 100, CallHistoryDirection::Outgoing},
            {"call-next", "peer-one", 100, CallHistoryDirection::Outgoing},
            {"call-incoming", "peer-one", 100, CallHistoryDirection::Incoming},
            {"call-missed", "peer-one", 100, CallHistoryDirection::Missed},
            {"call-other", "peer-two", 100, CallHistoryDirection::Missed},
            {"call-later-row", "peer-one", 100, CallHistoryDirection::Outgoing},
            {"call-yesterday", "peer-one", 99, CallHistoryDirection::Outgoing},
        };
        auto groups = group_call_history(entries);
        require(groups && groups->size() == 6, "Grouping ignored direction, peer, day or adjacency");
        require((*groups)[0].call_ids == std::vector<std::string>{"call-newest", "call-next"},
                "A group lost ordered identifiers needed for deletion");
        entries.push_back(entries.back());
        entries.push_back({"call-older-page", "peer-one", 99, CallHistoryDirection::Outgoing});
        groups = group_call_history(entries);
        require(groups && groups->size() == 6 && groups->back().call_ids.size() == 2,
                "Repeated page entries duplicated rows or prevented a boundary merge");
        entries.push_back({"call-newest", "different-peer", 100, CallHistoryDirection::Outgoing});
        require(!group_call_history(entries), "Conflicting opaque identifiers were accepted");
        entries.back().call_id.clear();
        require(!group_call_history(entries), "An empty call identifier was accepted");
        entries.back() = {"new-id", "", 100, CallHistoryDirection::Incoming};
        require(!group_call_history(entries), "An empty peer identifier was accepted");
        std::cout << "[ok] ordered adjacent call groups, calendar/direction boundaries, paging and deletion IDs\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
