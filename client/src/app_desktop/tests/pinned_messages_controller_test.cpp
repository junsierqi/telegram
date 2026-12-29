#include "app_desktop/history/pinned_messages_controller.h"
#include "transport/control_plane_client.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>

#include <atomic>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <stdexcept>

namespace {
namespace ui = telegram_like::client::app_desktop;
namespace backend = telegram_like::client::backend;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

void await(const std::function<bool()>& ready) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 10000) {
        QCoreApplication::processEvents();
        QThread::msleep(2);
    }
    require(ready(), "Pinned controller fixture did not settle");
}

class DelayedProvider final : public telegram_like::client::transport::ControlPlaneClient {
public:
    std::atomic<int> calls {0};
    std::atomic<int> finished {0};
    std::mutex mutex;
    std::condition_variable changed;
    int released {0};

    backend::MessagePinsResult message_pins(const backend::MessagePinsQuery& query) override {
        std::unique_lock lock(mutex);
        const int call = ++calls;
        changed.wait(lock, [&] { return released >= call; });
        backend::MessagePinsResult result;
        result.ok = true;
        result.query = query;
        result.conversation.conversation_id = query.conversation_id;
        result.state_token.assign(64, 'a');
        result.page_token.assign(64, 'b');
        ++finished;
        return result;
    }

    void release(int count) {
        std::lock_guard lock(mutex);
        released = count;
        changed.notify_all();
    }
};

void verify_background_refresh_intent() {
    auto provider = std::make_shared<DelayedProvider>();
    ui::PinnedMessagesContext context {provider, "actor", "session", "account", "peer", 1, 1, 0};
    ui::PinnedMessagesController controller(nullptr, [&] { return context; }, [] {});
    controller.synchronize();
    await([&] { return provider->calls == 1; });
    provider->release(1);
    await([&] { return !controller.loading(); });
    require(controller.state().metadata(), "Initial pin metadata absent");
    controller.refresh("owned-anchor", false);
    await([&] { return provider->calls == 2; });
    controller.refresh_current();
    provider->release(2);
    await([&] { return provider->calls == 3; });
    provider->release(3);
    await([&] { return !controller.loading(); });
    const auto* metadata = controller.state().metadata();
    require(metadata && metadata->query.around_message_id == "owned-anchor"
        && !metadata->query.include_anchor,
        "Background version refresh lost the pending pin-cycle intent");
    controller.refresh({}, false, "owned filter", "owned sender", 123);
    await([&] { return provider->calls == 4; });
    provider->release(4);
    await([&] { return !controller.loading(); });
    controller.refresh_current();
    await([&] { return provider->calls == 5; });
    provider->release(5);
    await([&] { return !controller.loading(); });
    const auto* filtered = controller.state().metadata();
    require(filtered && filtered->query.around_message_id.empty()
        && filtered->query.around_created_at_ms == 123 && !filtered->query.include_anchor
        && filtered->query.text_query == "owned filter"
        && filtered->query.sender_user_id == "owned sender",
        "Current refresh dropped query filters or date intent");
    ++context.generation;
    context.session = "replacement-session";
    controller.refresh_current();
    await([&] { return provider->calls == 6; });
    require(!controller.state().metadata(), "Current refresh retained old context metadata");
    provider->release(6);
    await([&] { return !controller.loading(); });
    const auto* reset = controller.state().metadata();
    require(reset && reset->query.around_message_id.empty() && reset->query.include_anchor
        && reset->query.around_created_at_ms == 0 && reset->query.text_query.empty()
        && reset->query.sender_user_id.empty(),
        "Current refresh carried old intent across account generation");
    auto preview = *reset;
    preview.query.around_message_id = "owned-preview-anchor";
    preview.query.include_anchor = false;
    controller.set_preview(preview);
    controller.refresh_current();
    await([&] { return provider->calls == 7; });
    provider->release(7);
    await([&] { return !controller.loading(); });
    require(controller.state().metadata()
        && controller.state().metadata()->query.around_message_id == "owned-preview-anchor"
        && !controller.state().metadata()->query.include_anchor,
        "Current refresh lost an accepted preview query");
}

void run() {
    auto provider = std::make_shared<DelayedProvider>();
    ui::PinnedMessagesContext context {provider, "actor", "session", "account", "peer", 1, 1, 0};
    int changes = 0;
    ui::PinnedMessagesController controller(nullptr, [&] { return context; }, [&] { ++changes; });
    controller.synchronize();
    await([&] { return provider->calls == 1; });
    controller.refresh({}, true, "first");
    controller.refresh({}, true, "latest");
    require(provider->calls == 1, "Refresh spawned concurrent physical requests");
    provider->release(1);
    await([&] { return provider->calls == 2; });
    require(!controller.state().metadata(), "Superseded response entered the view");
    provider->release(2);
    await([&] { return !controller.loading(); });
    require(controller.state().metadata() && controller.state().metadata()->query.text_query == "latest",
            "Refresh coalescing lost the latest intent");
    controller.refresh();
    await([&] { return provider->calls == 3; });
    ++context.clear_epoch;
    controller.synchronize();
    require(!controller.state().metadata(), "History clear retained old metadata");
    provider->release(3);
    await([&] { return provider->calls == 4; });
    require(!controller.state().metadata(), "Pre-clear response crossed the epoch");
    provider->release(4);
    await([&] { return !controller.loading(); });
    ++context.generation;
    context.session = "replacement-session";
    context.scope = "replacement-account";
    controller.synchronize();
    require(!controller.state().metadata(), "Account replacement retained metadata");
    provider->release(5);
    await([&] { return !controller.loading(); });
    require(controller.state().metadata() && changes > 0, "Replacement context did not recover");
    ++context.route;
    controller.synchronize();
    require(!controller.state().metadata(), "Route replacement retained metadata");
    provider->release(6);
    await([&] { return !controller.loading(); });
    {
        auto destroyed = std::make_unique<ui::PinnedMessagesController>(nullptr, [&] { return context; }, [] {});
        destroyed->synchronize();
        await([&] { return provider->calls == 7; });
    }
    provider->release(7);
    await([&] { return provider->finished == 7; });
    QCoreApplication::processEvents();
    std::cout << "[ok] pinned controller coalescing, account/session/route/clear ownership and destroyed receiver\n";
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    try {
        verify_background_refresh_intent();
        run();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
