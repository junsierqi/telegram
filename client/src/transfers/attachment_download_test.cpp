#include "transfers/attachment_download.h"
#include "transport/control_plane_client.h"

#include <fstream>
#include <chrono>
#include <thread>
#include <iostream>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <vector>

namespace {
using telegram_like::client::transfers::download_attachment;
using telegram_like::client::transport::ControlPlaneClient;
constexpr long long block = telegram_like::client::backend::attachment_chunk_max_bytes;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
std::string bytes() {
    std::string result(static_cast<std::size_t>(2 * block + 19), '\0');
    for (std::size_t i = 0; i < result.size(); ++i) {
        result[i] = static_cast<char>((i * 37 + 11) % 256);
    }
    return result;
}
void run(const std::string& host, unsigned short port, const std::string& path, const std::string& mode) {
    ControlPlaneClient alice;
    require(alice.connect(host, port) && alice.login("alice", "alice_pw", "range-cpp-alice").ok,
            "The real range actor could not log in");
    const auto expected = bytes();
    if (mode == "resume") {
        std::ifstream input(path);
        std::string id;
        std::getline(input, id);
        require(!id.empty(), "The persisted attachment identity is missing");
        std::string body;
        const auto result = download_attachment(alice, id, [&](std::string_view part) {
            body.append(part);
            return true;
        });
        const auto legacy = alice.fetch_attachment(id);
        require(result.ok && body == expected && legacy.ok && legacy.content == expected &&
                    result.filename == "range-portable.bin",
                "The real blob did not survive a service-process restart");
        return;
    }
    const auto sent = alice.send_attachment("conv_alice_bob", "Range portable", "range-portable.bin",
                                            "application/octet-stream", expected);
    require(sent.ok && !sent.attachment_id.empty(), "The real SDK could not upload the test bytes");
    const auto id = sent.attachment_id;
    const auto legacy = alice.fetch_attachment(id);
    require(legacy.ok && legacy.content == expected, "The established full fetch changed");
    if (mode == "legacy") {
        const auto result = download_attachment(alice, id, [](std::string_view) { return true; });
        require(!result.ok && !result.cancelled && result.error_code == "unsupported_message_type" &&
                    alice.profile_get().ok,
                "An older service fabricated chunk support or lost its connection");
        return;
    }
    const auto part = alice.fetch_attachment_chunk(id, 5, 7);
    require(part.ok && part.offset_bytes == 5 && part.content == expected.substr(5, 7) && !part.complete,
            "The SDK range offset or bytes are incorrect");
    require(!alice.fetch_attachment_chunk(id, -1, 1).ok && !alice.fetch_attachment_chunk(id, 0, 0).ok &&
                !alice.fetch_attachment_chunk(id, 0, static_cast<std::size_t>(block + 1)).ok,
            "The SDK sent an invalid range");
    std::string body;
    int progress_calls = 0;
    const auto complete = download_attachment(
        alice, id,
        [&](std::string_view chunk) {
            require(chunk.size() <= static_cast<std::size_t>(block), "Unbounded sink body");
            body.append(chunk);
            return true;
        },
        {},
        [&](long long received, long long total) {
            require(total == static_cast<long long>(expected.size()) && received <= total, "Invalid byte progress");
            if (++progress_calls == 1) {
                require(alice.send_message("conv_alice_bob", "Message between ranges").ok,
                        "Chunk transfer blocked ordinary account messaging");
            }
        });
    require(complete.ok && !complete.cancelled && body == expected && progress_calls == 3 &&
                complete.received_bytes == static_cast<long long>(expected.size()),
            "The real Core sink transfer failed");
    std::stop_source before;
    before.request_stop();
    int sink_calls = 0;
    const auto pre_cancel = download_attachment(
        alice, id,
        [&](std::string_view) {
            ++sink_calls;
            return true;
        },
        before.get_token());
    require(pre_cancel.cancelled && !pre_cancel.ok && sink_calls == 0, "Pre-cancel fetched or published data");
    std::stop_source mid;
    const auto cancelled = download_attachment(
        alice, id,
        [&](std::string_view) {
            ++sink_calls;
            return true;
        },
        mid.get_token(), [&](long long, long long) { mid.request_stop(); });
    require(cancelled.cancelled && !cancelled.ok && cancelled.received_bytes == block && sink_calls == 1 &&
                alice.profile_get().ok,
            "Mid-transfer cancellation continued or disconnected the shared account");
    const auto failed = download_attachment(alice, id, [](std::string_view) { return false; });
    require(!failed.ok && !failed.cancelled && failed.error_code == "attachment_sink_failed" &&
                failed.received_bytes == 0,
            "A rejected sink continued the transfer");
    const auto thrown =
        download_attachment(alice, id, [](std::string_view) -> bool { throw std::runtime_error("owned sink fault"); });
    require(!thrown.ok && thrown.error_code == "attachment_download_failed", "A sink exception escaped Core");
    std::stop_source last;
    const auto last_cancel = download_attachment(
        alice, id, [](std::string_view) { return true; }, last.get_token(),
        [&](long long received, long long total) {
            if (received == total) {
                last.request_stop();
            }
        });
    require(last_cancel.cancelled && !last_cancel.ok &&
                last_cancel.received_bytes == static_cast<long long>(expected.size()),
            "Cancellation at the final sink/progress boundary fabricated success");
    const auto invalid = download_attachment(alice, id, {}, {}, {}, 0);
    require(!invalid.ok && invalid.error_code == "invalid_attachment_chunk",
            "Invalid sink/range arguments were accepted");
    for (const auto* fault : {"offset", "id", "size_bool", "size_fraction", "complete", "encoding", "short", "early",
                              "missing", "metadata", "server"}) {
        // Respect the production attachment bucket (2/s, burst 4).
        std::this_thread::sleep_for(std::chrono::milliseconds(550));
        const auto fixture =
            alice.send_attachment("conv_alice_bob", "Negative range fixture", std::string("fixture-") + fault + ".bin",
                                  "application/octet-stream", expected);
        if (!fixture.ok) {
            throw std::runtime_error("Negative input upload failed for " + std::string(fault) + ": " +
                                     fixture.error_code + " " + fixture.error_message);
        }
        int writes = 0;
        const auto result = download_attachment(alice, fixture.attachment_id, [&](std::string_view) {
            ++writes;
            return true;
        });
        const bool second = std::string(fault) == "metadata" || std::string(fault) == "server";
        require(!result.ok && !result.cancelled && writes == (second ? 1 : 0) &&
                    result.error_code ==
                        (std::string(fault) == "server" ? "fixture_chunk_failure" : "bad_attachment_chunk"),
                "A malformed/stale chunk response reached the sink or continued requests");
    }
    const auto group = alice.create_conversation({"u_bob"}, "Range revocation");
    require(group.ok, "The real range membership fixture could not be created");
    const auto guarded = alice.send_attachment(group.conversation.conversation_id, "Range permission",
                                               "range-revocation.bin", "application/octet-stream", expected);
    require(guarded.ok, "The real restricted attachment upload failed");
    ControlPlaneClient bob;
    require(bob.connect(host, port) && bob.login("bob", "bob_pw", "range-cpp-bob").ok,
            "The second real actor login failed");
    const auto revoked = download_attachment(
        bob, guarded.attachment_id, [](std::string_view) { return true; }, {},
        [&](long long received, long long) {
            if (received == block) {
                require(alice.remove_conversation_participant(group.conversation.conversation_id, "u_bob").ok,
                        "The actual membership revocation failed");
            }
        });
    require(!revoked.ok && !revoked.cancelled && revoked.received_bytes == block &&
                revoked.error_code == "attachment_access_denied",
            "Access was not rechecked for the next bounded chunk");
    bob.disconnect();
    std::ofstream output(path);
    output << id << '\n';
    require(output.good() && alice.profile_get().ok, "The restart identity or remaining connection was lost");
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 5, "Usage: attachment_download_test host port identity prepare|resume|legacy");
        run(argv[1], static_cast<unsigned short>(std::stoi(argv[2])), argv[3], argv[4]);
        std::cout << "[ok] portable attachment ranges " << argv[4] << ": real SDK, bounded sink, stop and authority\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
