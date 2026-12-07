#include "app_desktop/contacts/contact_presence_controller.h"
#include "transport/control_plane_client.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QTimeZone>

#include <atomic>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace {
namespace desktop = telegram_like::client::app_desktop;
namespace backend = telegram_like::client::backend;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void wait(const std::function<bool()>& ready) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!ready() && elapsed.elapsed() < 5000) {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    require(ready(), "Contact presence asynchronous fixture timed out");
}

class DelayedBackend final : public telegram_like::client::transport::ControlPlaneClient {
public:
    std::atomic<int> calls{0};
    std::atomic<int> active{0};
    std::mutex mutex;
    std::condition_variable changed;
    backend::PresenceResult next;
    bool held = false;
    std::vector<std::string> requested;

    backend::PresenceResult presence_query(const std::vector<std::string>& ids) override {
        std::unique_lock lock(mutex);
        const auto result = next;
        requested = ids;
        ++calls;
        ++active;
        changed.wait(lock, [this] { return !held; });
        --active;
        return result;
    }
    void set(backend::PresenceUser status, bool hold = false, bool ok = true) {
        std::lock_guard lock(mutex);
        next = {};
        next.ok = ok;
        next.users = {std::move(status)};
        held = hold;
        if (!held) {
            changed.notify_all();
        }
    }
};

void exercise() {
    const QDateTime now(QDate(2026, 12, 7), QTime(23, 30), QTimeZone::UTC);
    const auto stamp = now.toMSecsSinceEpoch();
    backend::PresenceUser status{"u_bob", false, stamp - 120000};
    require(desktop::contact_presence_text(status, now) == "last seen 2 minutes ago", "Minute text missing");
    status.last_seen_at_ms = stamp - 59000;
    require(desktop::contact_presence_text(status, now) == "last seen just now", "Just-now boundary wrong");
    status.last_seen_at_ms = stamp - 60000;
    require(desktop::contact_presence_text(status, now) == "last seen 1 minute ago", "Singular minute wrong");
    status.last_seen_at_ms = stamp - 3600000;
    require(desktop::contact_presence_text(status, now) == "last seen 1 hour ago", "Singular hour wrong");
    status.last_seen_at_ms = stamp - 7200000;
    require(desktop::contact_presence_text(status, now) == "last seen 2 hours ago", "Hours boundary wrong");
    status.last_seen_at_ms = stamp - 12 * 3600000LL;
    require(desktop::contact_presence_text(status, now).startsWith("last seen today at "), "Today boundary wrong");
    status.last_seen_at_ms = stamp - 24 * 3600000LL;
    require(desktop::contact_presence_text(status, now).startsWith("last seen yesterday at "), "Yesterday wrong");
    status.last_seen_at_ms = stamp - 48 * 3600000LL;
    require(desktop::contact_presence_text(status, now).startsWith("last seen ") &&
            !desktop::contact_presence_text(status, now).contains(" at "), "Date text wrong");
    const std::pair<backend::PresenceApproximation, QString> hidden[] = {
        {backend::PresenceApproximation::Recently, "last seen recently"},
        {backend::PresenceApproximation::Week, "last seen within a week"},
        {backend::PresenceApproximation::Month, "last seen within a month"},
        {backend::PresenceApproximation::LongAgo, "last seen a long time ago"}};
    for (const auto& [approximation, text] : hidden) {
        status.approximation = approximation;
        status.online = true;
        require(desktop::contact_presence_text(status, now) == text &&
                desktop::contact_presence_sort_key(status, stamp) == 0, "Hidden precision/recency fabricated");
    }
    status = {"u_bob", true, stamp};
    require(desktop::contact_presence_text(status, now) == "online" &&
            desktop::contact_presence_sort_key(status, stamp) > stamp, "Online does not sort first");
    status.online = false;
    status.last_seen_at_ms = stamp + 60000;
    require(desktop::contact_presence_sort_key(status, stamp) == stamp, "Future timestamp sorts above online");

    auto provider = std::make_shared<DelayedBackend>();
    desktop::ContactUpdateContext context{provider, "u_alice", "scope-one", 1};
    bool valid = true;
    int renders = 0;
    auto list = std::make_unique<QListWidget>();
    auto* row = new QListWidgetItem("Bob\nprevious", list.get());
    row->setData(Qt::UserRole, "u_bob");
    row->setData(Qt::UserRole + 1, "Bob");
    list->setSelectionMode(QAbstractItemView::MultiSelection);
    row->setSelected(true);
    row->setHidden(true);
    auto* controller = new desktop::ContactPresenceController(
        list.get(), [&] { return context; }, [&] { return valid; }, [&] { ++renders; });
    provider->set({"u_bob", true, stamp}, true);
    controller->request_refresh();
    wait([&] { return provider->calls == 1; });
    for (int index = 0; index < 8; ++index) {
        controller->request_refresh();
    }
    require(provider->active == 1 && provider->calls == 1, "Presence refreshes overlap");
    provider->set({"u_bob", false, 0, backend::PresenceApproximation::Week});
    wait([&] { return renders == 2; });
    require(provider->calls == 2 && row->text() == "Bob\nlast seen within a week" &&
            row->isSelected() && row->isHidden(), "Coalesced update lost status/selection/filter");

    provider->set({"u_bob", true, stamp}, true);
    controller->request_refresh();
    wait([&] { return provider->calls == 3; });
    ++context.generation;
    context.scope = "scope-two";
    context.actor = "u_carol";
    provider->set({"u_bob", false, 0, backend::PresenceApproximation::LongAgo});
    wait([&] { return renders == 3; });
    require(provider->calls == 4 && row->text() == "Bob\nlast seen a long time ago",
            "Old account/context result applied");

    provider->set({"u_bob", true, stamp}, true);
    controller->request_refresh();
    wait([&] { return provider->calls == 5; });
    row->setData(Qt::UserRole, "u_dana");
    row->setData(Qt::UserRole + 1, "Dana");
    provider->set({"u_dana", false, 0, backend::PresenceApproximation::Month});
    wait([&] { return renders == 4; });
    require(provider->calls == 6 && row->text() == "Dana\nlast seen within a month" &&
            provider->requested == std::vector<std::string>{"u_dana"}, "Old roster applied/unrelated peer requested");

    provider->set({}, false, false);
    controller->request_refresh();
    wait([&] { return renders == 5; });
    require(row->text() == "Dana\nlast seen unavailable" && !row->data(Qt::UserRole + 2).toBool() &&
            row->data(desktop::contact_presence_sort_role).toLongLong() == 0,
            "Failed read retained sensitive old precision or invented recently");

    provider->set({"u_dana", true, stamp}, true);
    controller->request_refresh();
    wait([&] { return provider->calls == 8; });
    valid = false;
    provider->set({"u_dana", true, stamp});
    wait([&] { return provider->active == 0; });
    QApplication::processEvents();
    require(renders == 5, "Closed page result applied");
    valid = true;
    provider->set({"u_dana", true, stamp}, true);
    controller->request_refresh();
    wait([&] { return provider->calls == 9; });
    list.reset();
    provider->set({"u_dana", true, stamp});
    wait([&] { return provider->active == 0; });
    QApplication::processEvents();
    require(renders == 5, "Destroyed page/controller result applied");
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    try {
        exercise();
        std::cout << "Contact presence relative/privacy/sort/coalescing/context/roster/failure/close fixtures passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
