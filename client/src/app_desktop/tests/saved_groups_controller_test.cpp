#include "app_desktop/saved_messages/saved_groups_controller.h"
#include "transport/control_plane_client.h"
#include "transport/json_value.h"

#include <QCoreApplication>
#include <QElapsedTimer>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <fstream>
#include <iostream>
#include <iterator>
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
    QElapsedTimer elapsed;
    elapsed.start();
    while (!ready() && elapsed.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    require(ready(), "Saved groups asynchronous fixture timed out");
}

class DelayedBackend final : public telegram_like::client::transport::ControlPlaneClient {
public:
    struct Call {
        std::string group;
        std::string before;
    };
    std::atomic<int> calls{0};
    std::atomic<int> finished{0};
    std::mutex mutex;
    std::condition_variable changed;
    backend::SavedMessageGroupsResult groups;
    backend::SavedMessageGroupHistoryResult history;
    std::vector<Call> requests;
    int released = 0;
    bool throwing = false;

    backend::SavedMessageGroupsResult saved_message_groups(const std::string& before, int limit) override {
        std::unique_lock lock(mutex);
        require(limit == 50, "Unbounded group request");
        const auto result = groups;
        enter(lock, {{}, before});
        return result;
    }

    backend::SavedMessageGroupHistoryResult saved_message_group_history(
            const std::string& group, const std::string& before, int limit) override {
        std::unique_lock lock(mutex);
        require(limit == 50, "Unbounded history request");
        const auto result = history;
        enter(lock, {group, before});
        return result;
    }

    void enter(std::unique_lock<std::mutex>& lock, Call request) {
        requests.push_back(std::move(request));
        const auto index = ++calls;
        const auto fail = throwing;
        changed.wait(lock, [&] { return released >= index; });
        ++finished;
        if (fail) {
            throw std::runtime_error("Owned backend exception fixture");
        }
    }

    void release(int count) {
        std::lock_guard lock(mutex);
        released = count;
        changed.notify_all();
    }

    void set_groups(std::vector<std::string> ids, std::string next = {}, int version = 1) {
        std::lock_guard lock(mutex);
        groups = {};
        groups.ok = true;
        groups.conversation_id = "saved";
        groups.version = version;
        groups.next_before = std::move(next);
        for (const auto& id : ids) {
            backend::SavedMessageGroup group;
            group.group_id = id;
            group.title = id;
            groups.groups.push_back(std::move(group));
        }
    }

    void set_history(std::string group, std::vector<std::string> ids,
                     std::string next = {}, int version = 1) {
        std::lock_guard lock(mutex);
        history = {};
        history.ok = true;
        history.group.group_id = std::move(group);
        history.conversation.conversation_id = "saved";
        history.conversation.participant_user_ids = {"alice"};
        history.conversation.version = version;
        history.conversation.next_before_message_id = std::move(next);
        history.conversation.has_more = !history.conversation.next_before_message_id.empty();
        for (const auto& id : ids) {
            backend::SyncedMessage message;
            message.message_id = id;
            history.conversation.messages.push_back(std::move(message));
        }
    }
};

void exercise() {
    auto provider = std::make_shared<DelayedBackend>();
    desktop::SavedGroupsContext context{provider, "alice", "account-alice", 1};
    int paints = 0;
    desktop::SavedGroupsController view(nullptr, [&] { return context; }, [&] { ++paints; });
    const auto complete = [&](int count) {
        provider->release(count);
        wait([&] { return provider->finished >= count && !view.groups_loading() && !view.history_loading(); });
    };
    provider->set_groups({"A", "B"}, "page-2");
    view.open();
    wait([&] { return provider->calls == 1; });
    view.load_more_groups();
    require(provider->calls == 1, "Concurrent list request escaped single flight");
    complete(1);
    require(view.groups().groups.size() == 2 && view.groups().next_before == "page-2", "Initial groups missing");

    provider->set_groups({"B", "C"});
    view.load_more_groups();
    wait([&] { return provider->calls == 2; });
    complete(2);
    require(view.groups().groups.size() == 3 && provider->requests[1].before == "page-2", "List paging/dedup wrong");

    provider->set_history("A", {"a2"});
    view.select_group("A");
    wait([&] { return provider->calls == 3; });
    provider->set_history("B", {"b2"}, "b2");
    view.select_group("B");
    require(!view.history().ok && view.selected_group_id() == "B", "A data retained under B selection");
    provider->release(3);
    wait([&] { return provider->calls == 4; });
    require(!view.history().ok, "Late A response appeared in B");
    complete(4);
    require(view.history().group.group_id == "B", "Latest selection not loaded");

    provider->set_history("B", {"b1", "b2"});
    view.load_older();
    wait([&] { return provider->calls == 5; });
    complete(5);
    require(view.history().conversation.messages.size() == 2
        && view.history().conversation.messages.front().message_id == "b1", "History order/dedup wrong");

    provider->set_history("B", {"b3"}, "b3", 2);
    view.refresh_history();
    wait([&] { return provider->calls == 6; });
    complete(6);
    provider->set_history("B", {"old"}, {}, 3);
    view.load_older();
    wait([&] { return provider->calls == 7; });
    provider->set_history("B", {"new"}, {}, 3);
    provider->release(7);
    wait([&] { return provider->calls == 8; });
    require(view.history().conversation.messages.front().message_id == "b3", "Mixed revision history appended");
    complete(8);
    require(view.history().conversation.messages.size() == 1
        && view.history().conversation.messages.front().message_id == "new", "Revision head did not replace old data");

    provider->set_history("B", {"b4"}, "b4", 4);
    view.refresh_history();
    wait([&] { return provider->calls == 9; });
    complete(9);
    view.refresh_history();
    wait([&] { return provider->calls == 10; });
    complete(10);
    require(view.history_error().empty(), "Valid head refresh rejected repeated first cursor");
    provider->set_history("B", {"b1"}, "b4", 4);
    view.load_older();
    wait([&] { return provider->calls == 11; });
    complete(11);
    require(view.history_error() == "invalid_response"
        && view.history().conversation.messages.size() == 1, "Looping history page accepted");

    {
        std::lock_guard lock(provider->mutex);
        provider->history = {};
        provider->history.error_code = "timeout";
    }
    view.load_older();
    wait([&] { return provider->calls == 12; });
    complete(12);
    require(view.history_error() == "timeout" && view.history().ok, "Paging failure lost retry data");
    provider->set_history("B", {"b1"}, {}, 4);
    view.load_older();
    wait([&] { return provider->calls == 13; });
    complete(13);
    require(view.history_error().empty() && view.history().conversation.messages.size() == 2,
            "History retry did not recover");

    provider->set_history("B", {"late"});
    view.refresh_history();
    wait([&] { return provider->calls == 14; });
    context.actor = "bob";
    context.scope = "account-bob";
    ++context.generation;
    provider->set_groups({"bob-only"});
    view.synchronize();
    require(view.selected_group_id().empty() && !view.history().ok && view.groups().groups.empty(),
            "Old account data retained after scope switch");
    provider->release(14);
    wait([&] { return provider->calls == 15; });
    complete(15);
    require(view.groups().groups.front().group_id == "bob-only" && !view.history().ok,
            "Old account completion leaked across context");

    provider->set_groups({"bob-new"});
    view.refresh_groups();
    wait([&] { return provider->calls == 16; });
    view.close();
    provider->release(16);
    wait([&] { return provider->finished == 16; });
    QCoreApplication::processEvents();
    require(!view.is_open() && view.groups().groups.empty(), "Closed page repopulated");

    context.actor = "alice";
    context.scope = "account-alice";
    ++context.generation;
    provider->set_groups({"A"}, "same-head", 5);
    view.open();
    wait([&] { return provider->calls == 17; });
    complete(17);
    view.refresh_groups();
    wait([&] { return provider->calls == 18; });
    complete(18);
    require(view.groups_error().empty(), "Valid list head refresh rejected repeated cursor");
    provider->set_groups({"B"}, "same-head", 5);
    view.load_more_groups();
    wait([&] { return provider->calls == 19; });
    complete(19);
    require(view.groups_error() == "invalid_response" && view.groups().groups.size() == 1,
            "Looping list cursor accepted");

    provider->set_groups({"old-page"}, {}, 6);
    view.load_more_groups();
    wait([&] { return provider->calls == 20; });
    provider->set_groups({"new-head"}, {}, 6);
    provider->release(20);
    wait([&] { return provider->calls == 21; });
    complete(21);
    require(view.groups().groups.size() == 1 && view.groups().groups.front().group_id == "new-head",
            "List revision change appended stale page");

    {
        std::lock_guard lock(provider->mutex);
        provider->throwing = true;
    }
    view.refresh_groups();
    wait([&] { return provider->calls == 22; });
    complete(22);
    require(view.groups_error() == "request_failed", "Backend exception terminated worker or became success");
    {
        std::lock_guard lock(provider->mutex);
        provider->throwing = false;
    }
    auto* destroyed = new desktop::SavedGroupsController(nullptr, [&] { return context; }, [&] { ++paints; });
    destroyed->open();
    wait([&] { return provider->calls == 23; });
    delete destroyed;
    const auto before_destroyed_completion = paints;
    provider->release(23);
    wait([&] { return provider->finished == 23; });
    QCoreApplication::processEvents();
    require(paints == before_destroyed_completion, "Destroyed controller callback applied");

    provider->set_groups({"B"});
    view.refresh_groups();
    wait([&] { return provider->calls == 24; });
    complete(24);
    provider->set_history("B", {"kept"});
    view.select_group("B");
    wait([&] { return provider->calls == 25; });
    complete(25);
    provider->set_groups({"not-B"}, "later-page");
    view.refresh_groups();
    wait([&] { return provider->calls == 26; });
    provider->release(26);
    wait([&] { return provider->calls == 27; });
    complete(27);
    require(view.selected_group_id() == "B" && view.history().ok,
            "Selected group outside first list page treated as deleted");
    {
        std::lock_guard lock(provider->mutex);
        provider->history = {};
        provider->history.error_code = "unknown_message";
    }
    view.refresh_history();
    wait([&] { return provider->calls == 28; });
    complete(28);
    require(!view.history().ok && view.history_error() == "unknown_message",
            "Deleted group retained old history");
    provider->set_history("other-group", {"foreign"});
    view.refresh_history();
    wait([&] { return provider->calls == 29; });
    complete(29);
    require(!view.history().ok && view.history_error() == "invalid_response",
            "Different group accepted as selected history");

    auto replacement = std::make_shared<DelayedBackend>();
    replacement->set_groups({"replacement-provider"});
    context.provider = replacement;
    view.synchronize();
    wait([&] { return replacement->calls == 1; });
    require(view.groups().groups.empty() && !view.history().ok,
            "Provider replacement retained previous data");
    replacement->release(1);
    wait([&] { return !view.groups_loading(); });
    require(view.groups().groups.front().group_id == "replacement-provider",
            "Replacement provider result missing");
    context = {};
    view.synchronize();
    require(!view.groups_loading() && !view.history_loading() && view.groups().groups.empty()
            && view.groups_error() == "not_authenticated", "Missing account left indefinite loading state");
}

void exercise_loaded_range() {
    auto provider = std::make_shared<DelayedBackend>();
    desktop::SavedGroupsContext context{provider, "alice", "range-account", 1};
    desktop::SavedGroupsController view(nullptr, [&] { return context; }, [] {});
    const auto ids = [](int first, int last, int omit = 0) {
        std::vector<std::string> result;
        for (int index = first; index <= last; ++index) {
            if (index != omit) {
                result.push_back("range-" + std::to_string(index));
            }
        }
        return result;
    };
    const auto page = [&](int first, int last, bool more, int total, int version, int omit = 0) {
        provider->set_history("notes", ids(first, last, omit),
                              more ? "range-" + std::to_string(first) : std::string{}, version);
        std::lock_guard lock(provider->mutex);
        provider->history.group.message_count = total;
    };
    const auto entered = [&](int number) { wait([&] { return provider->calls == number; }); };
    const auto finish = [&](int number) {
        provider->release(number);
        wait([&] { return provider->finished >= number && !view.history_loading() && !view.groups_loading(); });
    };
    provider->set_groups({"notes"});
    view.open();
    entered(1);
    finish(1);
    page(51, 100, true, 100, 1);
    view.select_group("notes");
    entered(2);
    finish(2);
    page(1, 50, false, 100, 1);
    view.load_older();
    entered(3);
    finish(3);
    require(view.history().conversation.messages.size() == 100, "Range fixture did not load older page");

    page(52, 101, true, 101, 2);
    view.refresh_history();
    entered(4);
    page(2, 51, true, 101, 2);
    provider->release(4);
    wait([&] { return provider->calls >= 5 || view.history().conversation.version == 2; });
    require(view.history_loading() && view.history().conversation.messages.size() == 100
            && view.history().conversation.messages.front().message_id == "range-1",
            "Head refresh discarded loaded older range instead of staging coherent pages");
    entered(5);
    page(1, 1, false, 101, 2);
    provider->release(5);
    entered(6);
    finish(6);
    require(view.history().conversation.messages.size() == 101
            && view.history().conversation.messages.front().message_id == "range-1"
            && view.history().conversation.messages.back().message_id == "range-101"
            && !view.history().conversation.has_more, "Coherent refresh lost retained range or new head");

    page(52, 101, true, 100, 3);
    view.refresh_history();
    entered(7);
    {
        std::lock_guard lock(provider->mutex);
        provider->history = {};
        provider->history.error_code = "timeout";
    }
    provider->release(7);
    entered(8);
    finish(8);
    require(view.history().conversation.messages.size() == 101 && view.history_error() == "timeout",
            "Partial refresh failure replaced coherent history");
    page(52, 101, true, 100, 3);
    view.refresh_history();
    entered(9);
    page(1, 51, false, 100, 3, 10);
    provider->release(9);
    entered(10);
    finish(10);
    require(view.history_error().empty() && view.history().conversation.messages.size() == 100
            && std::none_of(view.history().conversation.messages.begin(), view.history().conversation.messages.end(),
                [](const auto& message) { return message.message_id == "range-10"; }),
            "Retry retained stale deleted message or failed to restore range");
    page(52, 101, true, 100, 4);
    view.refresh_history();
    entered(11);
    page(1, 51, false, 100, 5, 10);
    provider->release(11);
    entered(12);
    page(52, 101, true, 100, 5);
    provider->release(12);
    entered(13);
    require(view.history().conversation.version == 3,
            "Mixed-version staged history replaced the coherent display");
    page(1, 51, false, 100, 5, 10);
    provider->release(13);
    entered(14);
    finish(14);
    require(view.history().conversation.version == 5 && view.history().conversation.messages.size() == 100,
            "Changed staged revision did not restart from an authoritative head");

    page(52, 101, true, 100, 6);
    view.refresh_history();
    entered(15);
    page(1, 51, true, 100, 6, 10);
    {
        std::lock_guard lock(provider->mutex);
        provider->history.conversation.next_before_message_id = "range-52";
    }
    provider->release(15);
    entered(16);
    finish(16);
    require(view.history_error() == "invalid_response" && view.history().conversation.version == 5,
            "Staged cursor loop replaced coherent history");

    page(52, 101, true, 100, 7);
    view.refresh_history();
    entered(17);
    page(1, 51, false, 100, 7, 10);
    provider->release(17);
    entered(18);
    context.scope = "replacement-account";
    ++context.generation;
    provider->set_groups({"replacement"});
    view.synchronize();
    require(!view.history().ok && view.selected_group_id().empty(), "Context switch retained staged account history");
    provider->release(18);
    entered(19);
    finish(19);
    require(!view.history().ok && view.groups().groups.front().group_id == "replacement",
            "Old staged page escaped its account generation");
    view.close();
    std::cout << "Saved loaded-range staging/head/removal/retry/version/cursor/context passed\n";
}

void actual_service(char** argv) {
    namespace transport = telegram_like::client::transport;
    std::ifstream stream(argv[5]);
    const std::string encoded((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    transport::JsonValue document;
    require(transport::JsonParser(encoded).parse(document) && document.is_object(),
            "Owned actual service manifest invalid");
    const auto& manifest = *document.as_object();
    const auto* expected = transport::find_member(manifest, "groups");
    const auto* conversation = transport::find_member(manifest, "conversation_id");
    require(expected && expected->is_array() && conversation && conversation->is_string(),
            "Owned actual service expectations missing");
    auto provider = std::make_shared<transport::ControlPlaneClient>();
    require(provider->connect(argv[1], static_cast<unsigned short>(std::stoi(argv[2])))
            && provider->login(argv[3], argv[4], "saved-groups-desktop-controller").ok,
            "Actual desktop controller login failed");
    desktop::SavedGroupsContext context{provider, provider->user_id(), "actual-service-account", 1};
    desktop::SavedGroupsController view(nullptr, [&] { return context; }, [] {});
    view.open();
    wait([&] { return !view.groups_loading(); });
    while (view.groups().ok && !view.groups().next_before.empty() && view.groups_error().empty()) {
        view.load_more_groups();
        wait([&] { return !view.groups_loading(); });
    }
    require(view.groups().ok && view.groups_error().empty()
            && view.groups().conversation_id == *conversation->as_string()
            && view.groups().groups.size() == expected->as_array()->size(),
            "Actual desktop controller group list differs from independent fixture");
    std::map<std::string, std::set<std::string>> messages;
    for (const auto& row : *expected->as_array()) {
        require(row.is_object(), "Owned expected group invalid");
        const auto* id = transport::find_member(*row.as_object(), "group_id");
        const auto* ids = transport::find_member(*row.as_object(), "message_ids");
        require(id && id->is_string() && ids && ids->is_array(), "Owned expected group IDs invalid");
        for (const auto& message : *ids->as_array()) {
            require(message.is_string(), "Owned expected message ID invalid");
            messages[*id->as_string()].insert(*message.as_string());
        }
    }
    const auto groups = view.groups().groups;
    for (const auto& group : groups) {
        view.select_group(group.group_id);
        wait([&] { return !view.history_loading(); });
        while (view.history().ok && view.history().conversation.has_more && view.history_error().empty()) {
            view.load_older();
            wait([&] { return !view.history_loading(); });
        }
        require(view.history().ok && view.history_error().empty(), "Actual desktop controller history failed");
        std::set<std::string> found;
        for (const auto& message : view.history().conversation.messages) {
            require(found.insert(message.message_id).second, "Actual controller duplicated message");
        }
        require(messages.contains(group.group_id) && found == messages.at(group.group_id),
                "Actual desktop controller mixed or lost group history");
    }
    view.close();
    require(view.groups().groups.empty() && !view.history().ok, "Actual controller close retained account data");
    std::cout << "Actual desktop Saved groups controller TCP list/selection/history/close passed\n";
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try {
        if (argc != 1) {
            require(argc == 6, "Expected host port user password manifest");
            actual_service(argv);
            return 0;
        }
        exercise();
        exercise_loaded_range();
        std::cout << "Saved groups single-flight/selection/scope/paging/revision/retry/close/destruction fixtures passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
