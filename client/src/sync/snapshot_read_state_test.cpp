#include "sync/snapshot_read_state.h"

#include <iostream>
#include <stdexcept>

namespace {
using telegram_like::client::sync::SnapshotReadState;
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
} // namespace

int main() {
    try {
        SnapshotReadState state;
        require(state.begin_read(false) && state.read_pending(), "Initial read did not start");
        const auto first = state.attempt_id();
        require(!state.begin_read(false), "Ordinary concurrent read duplicated a request");
        for (int event = 0; event < 20; ++event) {
            require(!state.begin_read(true), "Forced burst spawned parallel reads");
        }
        require(state.complete_read(true) && !state.has_snapshot(), "Old response swallowed the queued invalidation");
        require(state.begin_read(true) && state.attempt_id() == first + 1, "Followup did not start once");
        require(!state.complete_read(true) && state.has_snapshot(), "Latest response was not accepted");
        require(!state.begin_read(false), "Cached snapshot caused a normal duplicate read");
        require(state.begin_read(true), "Explicit refresh was ignored");
        require(!state.complete_read(false) && state.retry_needed() && state.has_snapshot(),
                "Failed refresh erased good data or suppressed retry");
        const auto failed = state.attempt_id();
        require(!state.begin_read(false), "Header repaint bypassed retry backoff");
        require(state.begin_read(true) && state.attempt_id() != failed && !state.retry_needed(),
                "Retry attempt was not distinguishable from an older timer");
        require(!state.complete_read(false) && state.retry_needed(), "Second failure lost retry intent");
        state.mark_snapshot();
        require(state.has_snapshot() && !state.retry_needed(), "Authoritative push did not supersede failed read");
        state = {};
        require(!state.has_snapshot() && !state.read_pending() && state.attempt_id() == 0,
                "Scope reset retained old state");
        require(state.begin_read(false) && !state.complete_read(false) && state.retry_needed() && !state.has_snapshot(),
                "Initial failure was confused with an empty successful snapshot");
        require(state.begin_read(true), "Initial error did not allow an explicit retry");
        require(!state.begin_read(true) && state.complete_read(false),
                "Pending force was lost when the old read failed");
        std::cout << "Pure snapshot pending-force/burst/cached/error/attempt/reset scenarios passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
