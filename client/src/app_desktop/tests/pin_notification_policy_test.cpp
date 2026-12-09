#include "app_desktop/history/pin_service_text.h"
#include "app_desktop/notifications/actor_policy_cache.h"
#include "transport/control_plane_client.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QThread>
#include <iostream>
#include <stdexcept>

namespace {
namespace ui = telegram_like::client::app_desktop;
namespace backend = telegram_like::client::backend;
namespace transport = telegram_like::client::transport;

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
        QThread::msleep(5);
    }
    require(ready(), "Actual actor policy cache did not settle");
}

void presentation() {
    telegram_like::client::chat::Message target;
    target.text = "short text";
    const auto plain = ui::pin_service_text("Alice", &target);
    require(plain.text == "Alice pinned \"short text\"" && plain.html.contains("href=\"actor\"")
            && plain.html.contains("href=\"target\""), "Source quote/links changed");
    require(ui::pin_service_text("Alice", nullptr).text == "Alice pinned Loading...", "Missing target guessed deletion");
    target.deleted = true;
    require(!ui::pin_service_text("Alice", &target).html.contains("href=\"target\""), "Deleted target retained link");
    target.deleted = false;
    target.text = QString::fromUcs4(U"😀").repeated(24).toStdString();
    const auto unicode = ui::pin_service_text("Alice", &target).text;
    require(unicode.count(QString::fromUcs4(U"😀")) == 16 && unicode.contains(QChar(0x2026))
            && !unicode.contains(QChar::ReplacementCharacter), "Pinned truncation split Unicode");
    target.text = "secret <img>";
    target.formatting.spans = {{0, 6, "||"}};
    const auto protected_value = ui::pin_service_text("<actor>", &target);
    require(!protected_value.text.contains("secret") && protected_value.html.contains("&lt;actor&gt;")
            && protected_value.html.contains("&lt;img&gt;") && !protected_value.html.contains("<img>"),
            "Pin snippet exposed spoiler or interpreted user HTML");
    target.attachment_id = "photo";
    target.mime_type = "image/jpeg";
    require(ui::pin_service_text("Alice", &target).text == "Alice pinned a photo", "Native media label changed");
    ui::ActorPolicyCache unsupported({});
    require(!unsupported.lookup("u_bob", 0), "Missing provider fabricated sender policy");
}

void real_policy(unsigned short port) {
    auto api = std::make_shared<transport::ControlPlaneClient>();
    require(api->connect("127.0.0.1", port) && api->login("alice", "alice_pw", "pin-policy-component").ok,
            "Owned actor policy Qt probe login failed");
    bool valid = true;
    ui::ActorPolicyCache cache({api, [&] { return valid; }});
    auto rules = api->notification_rules();
    require(rules.ok, "Actual policy rules missing");
    require(!cache.lookup("u_bob", rules.revision), "Unknown actor policy did not defer");
    require(!cache.lookup("u_bob", rules.revision), "Pending actor policy fabricated success");
    await([&] { return cache.lookup("u_bob", rules.revision).has_value(); });
    require(cache.lookup("u_bob", rules.revision)->enabled, "Actual default sender policy missing");
    backend::NotificationRulesUpdate update;
    update.revision = rules.revision;
    update.category = "private";
    update.enabled = false;
    rules = api->notification_rules(update);
    require(rules.ok && !cache.lookup("u_bob", rules.revision), "Changed rules reused stale actor policy");
    await([&] { return cache.lookup("u_bob", rules.revision).has_value(); });
    require(!cache.lookup("u_bob", rules.revision)->enabled, "Actual disabled sender policy ignored");
    update.revision = rules.revision;
    update.enabled = true;
    rules = api->notification_rules(update);
    require(rules.ok, "Actual private category restoration failed");
    const auto until = QDateTime::currentMSecsSinceEpoch() + 1500;
    require(api->set_conversation_mute("conv_alice_bob", until).ok, "Actual timed sender mute failed");
    rules = api->notification_rules();
    await([&] { return cache.lookup("u_bob", rules.revision).has_value(); });
    require(!cache.lookup("u_bob", rules.revision)->enabled, "Actual timed sender mute bypassed");
    await([&] {
        const auto value = cache.lookup("u_bob", rules.revision);
        return value && value->enabled && value->next_change_ms == 0;
    });
    valid = false;
    require(!cache.lookup("u_bob", rules.revision) && !cache.owns(api), "Invalid account exposed cached permission");
    valid = true;
    require(api->set_conversation_mute("conv_alice_bob", 0).ok && api->profile_get().ok,
            "Actual Qt policy probe damaged authenticated stream");
    std::cout << "[ok] actual scoped Qt actor policy cache defer/dedup/revision/expiry/owner\n";
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    try {
        presentation();
        if (argc == 2) {
            real_policy(static_cast<unsigned short>(std::stoi(argv[1])));
        } else {
            require(argc == 1, "Expected owned actor policy port");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
