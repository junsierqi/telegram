#include "app_desktop/history/message_anchor_navigator.h"

#include <QCoreApplication>
#include <QEventLoop>

#include <functional>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
using namespace telegram_like::client::app_desktop;
using Done = std::function<void(bool)>;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void drain() {
    for (int index = 0; index < 20; ++index) {
        QCoreApplication::processEvents(QEventLoop::AllEvents);
    }
}

struct Fixture {
    bool valid = true;
    bool found = false;
    bool has_more = true;
    std::string cursor = "first";
    std::vector<Done> pending;
    std::optional<MessageAnchorFailure> failure;
    int failures = 0;
    MessageAnchorNavigator navigator{nullptr, 4};

    MessageAnchorActions actions() {
        return {
            [this] { return valid; },
            [this] { return found; },
            [this] { return MessageAnchorCursor{has_more, cursor}; },
            [this](Done done) { pending.push_back(std::move(done)); },
            [this](MessageAnchorFailure value) {
                failure = value;
                ++failures;
            },
        };
    }
};
} // namespace

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    try {
        {
            Fixture fixture;
            fixture.found = true;
            fixture.navigator.navigate(fixture.actions());
            require(!fixture.navigator.active() && fixture.pending.empty(),
                    "An already loaded anchor requested a page");
        }
        {
            Fixture fixture;
            fixture.navigator.navigate(fixture.actions());
            fixture.cursor = "second";
            fixture.pending.at(0)(true);
            drain();
            require(fixture.pending.size() == 2, "Anchor navigation did not request the next page");
            fixture.found = true;
            fixture.pending.at(1)(true);
            drain();
            require(!fixture.navigator.active() && !fixture.failure, "A loaded anchor did not finish navigation");
        }
        {
            Fixture fixture;
            fixture.has_more = false;
            fixture.navigator.navigate(fixture.actions());
            require(fixture.failure == MessageAnchorFailure::Unavailable && fixture.pending.empty(),
                    "Exhausted history did not report the unavailable anchor");
        }
        {
            Fixture fixture;
            fixture.navigator.navigate(fixture.actions());
            fixture.pending.at(0)(false);
            drain();
            require(fixture.failure == MessageAnchorFailure::LoadingFailed && !fixture.navigator.active(),
                    "A failed page left anchor navigation running");
        }
        {
            Fixture fixture;
            fixture.navigator.navigate(fixture.actions());
            fixture.pending.at(0)(true);
            drain();
            require(fixture.failure == MessageAnchorFailure::Stalled && fixture.pending.size() == 1,
                    "A repeating cursor caused an anchor request loop");
        }
        {
            Fixture fixture;
            MessageAnchorNavigator limited(nullptr, 1);
            limited.navigate(fixture.actions());
            fixture.cursor = "second";
            fixture.pending.at(0)(true);
            drain();
            require(fixture.failure == MessageAnchorFailure::BudgetExceeded && fixture.pending.size() == 1,
                    "Anchor navigation exceeded its page budget");
        }
        {
            Fixture fixture;
            fixture.navigator.navigate(fixture.actions());
            fixture.navigator.cancel();
            fixture.pending.at(0)(false);
            drain();
            require(!fixture.navigator.active() && !fixture.failure, "A canceled page showed a stale error");
        }
        {
            Fixture fixture;
            fixture.navigator.navigate(fixture.actions());
            fixture.valid = false;
            fixture.pending.at(0)(true);
            drain();
            require(!fixture.navigator.active() && !fixture.failure && fixture.pending.size() == 1,
                    "An invalid account or route continued anchor navigation");
        }
        {
            Fixture fixture;
            fixture.navigator.navigate(fixture.actions());
            fixture.cursor = "replacement";
            fixture.navigator.navigate(fixture.actions());
            fixture.pending.at(0)(false);
            drain();
            require(fixture.navigator.active() && !fixture.failure,
                    "An old navigation completion canceled its replacement");
            fixture.found = true;
            fixture.pending.at(1)(true);
            drain();
            require(!fixture.navigator.active() && !fixture.failure, "Replacement navigation did not finish");
        }
        {
            Fixture fixture;
            fixture.navigator.navigate(fixture.actions());
            const auto first = fixture.pending.at(0);
            fixture.cursor = "second";
            first(true);
            first(true);
            drain();
            require(fixture.pending.size() == 2 && !fixture.failure, "Duplicate completion requested parallel pages");
            first(false);
            drain();
            require(fixture.navigator.active() && !fixture.failure, "A late page completion canceled a newer page");
            fixture.found = true;
            const auto second = fixture.pending.at(1);
            std::thread worker([second] { second(true); });
            worker.join();
            drain();
            require(!fixture.navigator.active() && !fixture.failure,
                    "Worker completion did not return to the UI thread");
        }
        {
            Fixture fixture;
            auto actions = fixture.actions();
            actions.focus = [&fixture] {
                fixture.found = true;
                fixture.navigator.navigate(fixture.actions());
                return false;
            };
            fixture.navigator.navigate(std::move(actions));
            require(!fixture.navigator.active() && fixture.pending.empty(), "Reentrant focus reused a destroyed job");
        }
        {
            Fixture fixture;
            auto actions = fixture.actions();
            actions.valid = [&fixture] {
                fixture.navigator.cancel();
                return true;
            };
            fixture.navigator.navigate(std::move(actions));
            require(!fixture.navigator.active() && fixture.pending.empty(), "Reentrant cancellation retained a job");
        }
        {
            Done late;
            {
                Fixture fixture;
                fixture.navigator.navigate(fixture.actions());
                late = fixture.pending.at(0);
            }
            late(false);
            drain();
        }
        std::cout << "[ok] anchor paging, failure/budget/stall guards, cancellation and late/reentrant completion\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
