#include "app_desktop/contacts/contact_stories.h"
#include "transport/control_plane_client.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QListWidget>

#include <atomic>
#include <condition_variable>
#include <iostream>
#include <map>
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
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 5000) {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    require(ready(), "Story controller asynchronous fixture timed out");
}

backend::StoryItem story(const std::string& id, bool viewed = false,
                          const std::string& owner = "u_bob", long long order = 1) {
    backend::StoryItem result;
    result.id = id;
    result.owner_user_id = owner;
    result.expires_at_ms = 10000;
    result.viewed = viewed;
    result.publication_order = order;
    return result;
}

class DelayedBackend final : public telegram_like::client::transport::ControlPlaneClient {
public:
    std::atomic<std::uint64_t> sequence{1};
    std::atomic<int> calls{0};
    std::atomic<int> active{0};

    std::uint64_t story_feed_change_sequence() const noexcept override { return sequence.load(); }

    backend::StoryListResult list_stories(const std::string& owner, const std::string& section,
                                         const std::string& cursor) override {
        require(owner.empty() && section == "active", "Controller queried a per-owner/profile feed");
        std::unique_lock lock(mutex_);
        const auto result = pages_[cursor];
        ++calls;
        ++active;
        released_.wait(lock, [&] { return !held_ || *held_ != cursor; });
        --active;
        return result;
    }

    void page(const std::string& cursor, std::vector<backend::StoryItem> stories,
              const std::string& next = {}, bool ok = true) {
        std::lock_guard lock(mutex_);
        backend::StoryListResult result;
        result.ok = ok;
        result.error_code = ok ? "" : "transport_error";
        result.stories = std::move(stories);
        result.next_before = next;
        pages_[cursor] = std::move(result);
    }

    void hold(const std::string& cursor) {
        std::lock_guard lock(mutex_);
        held_ = cursor;
    }

    void release() {
        std::lock_guard lock(mutex_);
        held_.reset();
        released_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable released_;
    std::map<std::string, backend::StoryListResult> pages_;
    std::optional<std::string> held_;
};

void coherent_feed() {
    auto provider = std::make_shared<DelayedBackend>();
    provider->page("", {story("read", true)}, "older");
    provider->page("older", {story("unread", false, "u_bob", 2)});
    provider->hold("older");
    desktop::ContactUpdateContext context{provider, "u_alice", "owned", 1};
    qint64 now = 1000;
    desktop::ContactStoriesController controller(nullptr, [&] { return context; }, [&] { return now; });
    controller.request_refresh();
    wait([&] { return provider->calls == 2; });
    require(controller.counts("u_bob").count == 0, "Partial initial page escaped staging");
    provider->release();
    wait([&] { return controller.counts("u_bob").count == 2; });
    require(controller.counts("u_bob").unread == 1 && controller.first_story("u_bob")->id == "unread",
            "Read segments/first unread not derived from real rows");
    QListWidget list;
    auto* item = new QListWidgetItem("Private Bob alias", &list);
    item->setData(Qt::UserRole, "u_bob");
    auto* header = new QListWidgetItem("B", &list);
    controller.apply_to(&list);
    require(item->data(desktop::contact_story_count_role).toInt() == 2 &&
                item->data(desktop::contact_story_unread_role).toInt() == 1 &&
                header->data(desktop::contact_story_count_role).toInt() == 0,
            "Rebuilt contact list lost Story state or assigned Story data to a header");

    provider->page("", {story("new", false, "u_bob", 3), story("read", true)}, "older");
    provider->page("older", {}, {}, false);
    ++provider->sequence;
    controller.poll();
    wait([&] { return provider->calls >= 4 && provider->active == 0; });
    require(controller.counts("u_bob").count == 2, "Failed older page replaced coherent state");
    provider->page("older", {story("unread", false, "u_bob", 2)});
    wait([&] { return controller.counts("u_bob").count == 3; });

    provider->hold("older");
    ++provider->sequence;
    const auto before = provider->calls.load();
    controller.poll();
    wait([&] { return provider->calls >= before + 2 && provider->active == 1; });
    provider->page("", {story("latest", false, "u_bob", 4), story("new", false, "u_bob", 3), story("read", true)}, "older");
    ++provider->sequence;
    provider->release();
    wait([&] { return controller.counts("u_bob").count == 4; });
    const auto refreshed = controller.owner_stories("u_bob");
    require(refreshed.size() == 4 && refreshed.back().id == "latest" &&
                controller.first_story("u_bob")->id == "unread",
            "Stale page won a newer sequence or source selected the newest unread instead of earliest");
    provider->page("older", {story("unread", false, "u_bob", 2)}, "older");
    ++provider->sequence;
    const auto loop_calls = provider->calls.load();
    controller.poll();
    wait([&] { return provider->calls >= loop_calls + 2 && provider->active == 0; });
    require(controller.counts("u_bob").count == 4, "Cyclic feed cursor replaced coherent state");
    provider->page("older", {story("unread", false, "u_bob", 2)});
    wait([&] { return provider->calls >= loop_calls + 4 && provider->active == 0; });

    provider->hold("");
    controller.request_refresh();
    wait([&] { return provider->active == 1; });
    auto next = std::make_shared<DelayedBackend>();
    next->page("", {story("other-owner", false, "u_dana")});
    context = {next, "u_carol", "other-private-scope", 2};
    controller.poll();
    require(controller.counts("u_bob").count == 0, "Previous account Story state was retained");
    wait([&] { return controller.counts("u_dana").count == 1; });
    provider->release();
    wait([&] { return provider->active == 0; });
    QApplication::processEvents();
    require(controller.counts("u_bob").count == 0 && controller.counts("u_dana").count == 1,
            "Late private account data crossed a context switch");
    const auto requests = next->calls.load();
    now = 10001;
    controller.poll();
    require(controller.counts("u_dana").count == 0 && !controller.first_story("u_dana") &&
                next->calls == requests,
            "Expiry retained an active badge or polled unchanged network data");
}

void destruction() {
    auto provider = std::make_shared<DelayedBackend>();
    provider->page("", {story("pending")});
    provider->hold("");
    auto* controller = new desktop::ContactStoriesController(nullptr,
        [provider] { return desktop::ContactUpdateContext{provider, "u_alice", "owned", 1}; });
    controller->request_refresh();
    wait([&] { return provider->active == 1; });
    delete controller;
    provider->release();
    wait([&] { return provider->active == 0; });
    QApplication::processEvents();
}
}  // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    try {
        coherent_feed();
        destruction();
        std::cout << "Contacts Stories paging/retry/sequence/context/expiry/destruction fixtures passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
