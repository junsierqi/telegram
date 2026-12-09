#include "app_desktop/history/message_mentions_controller.h"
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
namespace backend = telegram_like::client::backend;
namespace accounts = telegram_like::client::accounts;
namespace chat = telegram_like::client::chat;
namespace ui = telegram_like::client::app_desktop;

void require(bool condition, const char* reason) {
    if (!condition) {
        throw std::runtime_error(reason);
    }
}

void await(const std::function<bool()>& ready) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 10000) {
        QCoreApplication::processEvents();
        QThread::msleep(2);
    }
    require(ready(), "Mention controller fixture did not settle");
}

class DelayedProvider final : public telegram_like::client::transport::ControlPlaneClient {
public:
    std::atomic<int> calls {0};
    std::mutex mutex;
    std::condition_variable changed;
    int released {0};
    std::string actor {"owner"};
    std::string sid {"session"};
    bool is_connected() const noexcept override { return true; }
    const std::string& user_id() const noexcept override { return actor; }
    const std::string& session_id() const noexcept override { return sid; }

    backend::MessageMentionsResult mark_message_mentions_read(
            const std::string& cid, const std::vector<std::string>& ids) override {
        std::unique_lock lock(mutex);
        const int call = ++calls;
        changed.wait(lock, [&] { return released >= call; });
        backend::MessageMentionsResult result;
        result.ok = true;
        result.state = {cid, "owner", call == 1 ? 1 : 0, 0, call + 1};
        for (const auto& id : ids) {
            result.messages.push_back({id, {"owner", true, false, false, call + 1}});
        }
        return result;
    }

    void release(int call) {
        std::lock_guard lock(mutex);
        released = call;
        changed.notify_all();
    }
};

void run() {
    auto provider = std::make_shared<DelayedProvider>();
    try {
        chat::ChatStore store;
        store.set_account_scope("scope");
        store.set_current_user("owner");
        backend::SyncResult sync;
        sync.ok = true;
        backend::SyncedConversation peer;
        peer.conversation_id = "group";
        peer.peer_kind = "group";
        peer.mention_state = backend::ConversationMentionState {"group", "owner", 2, 0, 1};
        for (const auto* id : {"first", "second"}) {
            backend::SyncedMessage row;
            row.message_id = id;
            row.sender_user_id = "sender";
            row.mention_status = backend::MessageMentionStatus {"owner", true, true, false, 1};
            peer.messages.push_back(row);
        }
        sync.conversations.push_back(peer);
        store.apply_sync(sync);
        backend::LoginResult auth;
        auth.ok = true;
        auth.user_id = "owner";
        auth.session_id = "session";
        auto session = accounts::AccountSession::adopt("fixture", provider, auth, std::move(store));
        require(bool(session), "Owned fixture session rejected");
        backend::MessageMentionsResult foreign;
        foreign.ok = true;
        foreign.state = {"group", "owner", 0, 0, 2};
        require(!session->settle_mentions("other-scope", foreign),
                "Foreign scope settled an account mention state");
        foreign.state.user_id = "other-owner";
        require(!session->settle_mentions("scope", foreign),
                "Foreign actor settled an account mention state");
        int settled = 0;
        ui::MessageMentionsController controller(nullptr, session, [&] { ++settled; });
        require(controller.observe("group", {"first"}), "First visible receipt rejected");
        await([&] { return provider->calls == 1; });
        require(!controller.observe("group", {"first"}), "In-flight duplicate requeued");
        require(controller.observe("group", {"first", "second"}), "Distinct visible row lost");
        require(provider->calls == 1, "Concurrent physical request started");
        provider->release(1);
        await([&] { return provider->calls == 2 && settled == 1; });
        require(!session->store().conversation_view().front().messages.front().mention_status->unread,
                "Owning canonical row did not settle");
        provider->release(2);
        await([&] { return controller.idle() && settled == 2; });
        require(session->store().conversation_view().front().mention_state->unread_count == 0,
                "Owning count did not settle");
        controller.observe("group", {"first"});
        await([&] { return provider->calls == 3; });
        session->retire();
        provider->release(3);
        await([&] { return controller.idle(); });
        require(settled == 2, "Retired session accepted queued completion");
    } catch (...) {
        provider->release(1000);
        throw;
    }
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    try {
        run();
        std::cout << "mention controller single-flight/coalescing/owning-store/retirement ok\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
