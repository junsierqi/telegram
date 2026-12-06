#include "sync/read_acknowledgement_queue.h"

#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using telegram_like::client::sync::ReadAcknowledgementQueue;
void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}
} // namespace

int main() {
    try {
        ReadAcknowledgementQueue queue;
        require(!queue.observe("", "message", 0) && !queue.observe("peer", "", 0)
                    && !queue.has_pending(), "An empty target created a read");
        require(queue.observe("first", "opaque-z", 0), "Initial visible target missing");
        const auto first = queue.begin(0);
        require(first && queue.accepts(*first) && !queue.begin(0), "Initial read was not serial");
        for (int paint = 0; paint < 100; ++paint) {
            require(!queue.observe("first", "opaque-z", 1), "Repeated paint duplicated a read");
        }
        require(queue.observe("first", "opaque-a", 2), "Newer observed opaque target was sorted away");
        require(queue.observe("second", "different-peer", 3), "Second peer was lost");
        require(queue.complete(*first, true, false, 4), "Initial completion rejected");
        const auto second = queue.begin(4);
        require(second && second->conversation_id == "second", "Busy peer starved the second peer");
        require(queue.complete(*second, true, false, 4), "Second peer did not complete");
        const auto newer = queue.begin(4);
        require(newer && newer->message_id == "opaque-a" && !queue.complete(*first, true, false, 4)
                    && queue.accepts(*newer), "An old completion swallowed newer work");
        require(queue.complete(*newer, true, false, 4) && !queue.has_pending()
                    && !queue.observe("first", "opaque-a", 5), "Confirmed target was resent");

        require(queue.observe("retry", "target", 10), "Retry target missing");
        const auto failed = queue.begin(10);
        require(failed && queue.complete(*failed, false, true, 10), "Failure did not finish the request");
        for (int paint = 0; paint < 100; ++paint) {
            require(!queue.observe("retry", "target", 20), "Paint bypassed failure backoff");
        }
        require(queue.next_due_ms() == 510 && !queue.begin(509), "Failed read spun before backoff");
        const auto retried = queue.begin(510);
        require(retried && retried->attempt_id != failed->attempt_id
                    && queue.complete(*retried, true, false, 510) && !queue.has_pending(),
                "Retry did not use an independent completed attempt");

        require(queue.observe("removed", "old-membership", 600), "Removed peer target missing");
        const auto removed = queue.begin(600);
        require(removed.has_value(), "Removed peer read did not start");
        queue.forget("removed");
        require(queue.observe("removed", "new-membership", 601) && !queue.accepts(*removed)
                    && !queue.begin(601), "Forgotten request lost its slot or acquired new membership");
        require(queue.complete(*removed, true, false, 602), "Forgotten request did not release its slot");
        const auto rejoined = queue.begin(602);
        require(rejoined && rejoined->message_id == "new-membership"
                    && queue.complete(*rejoined, false, false, 602) && !queue.has_pending()
                    && !queue.observe("removed", "new-membership", 603), "Permanent failure spun");
        queue.forget("removed");
        require(queue.observe("removed", "new-membership", 604), "New membership retained an old failure");
        const auto reopened = queue.begin(604);
        require(reopened && queue.complete(*reopened, true, false, 604), "Reopened target failed");

        const auto maximum = (std::numeric_limits<long long>::max)();
        require(queue.observe("clock", "bounded", maximum), "Maximum clock target missing");
        const auto clock = queue.begin(maximum);
        require(clock && queue.complete(*clock, false, true, maximum)
                    && queue.next_due_ms() == maximum && !queue.begin(maximum - 1),
                "Retry deadline overflowed");
        std::cout << "[ok] opaque visible targets, serial coalescing/fairness, retry, stale attempts and membership epochs\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
