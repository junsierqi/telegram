#include "downloads/download_tasks.h"
#include <iostream>
#include <stdexcept>
using namespace telegram_like::client::downloads;
void require(bool value, const char* text) {
    if (!value) {
        throw std::runtime_error(text);
    }
}
int main() {
    try {
        DownloadTasks tasks;
        const auto original = tasks.begin("actor-one", "peer-one", "payload", "original.txt", 10);
        require(!original.isEmpty() && tasks.mayCommit(original, "actor-one"), "Original task missing");
        require(!tasks.cancel(original, "actor-two") && !tasks.finish(original, "actor-two") &&
                    !tasks.task(original, "actor-two") && tasks.active("actor-two").isEmpty(),
                "Other owner can inspect or retire task");
        require(tasks.cancel(original, "actor-one") && !tasks.mayCommit(original, "actor-one") &&
                    tasks.active("actor-one").isEmpty() && tasks.task(original, "actor-one").has_value(),
                "Canceled in-flight response can still publish or cancellation tombstone lost");
        const auto retry = tasks.begin("actor-one", "peer-one", "payload", "original.txt", 10);
        require(retry != original && tasks.active("actor-one").size() == 1, "New request aliases canceled request");
        require(tasks.finish(original, "actor-one") && !tasks.mayCommit(original, "actor-one") &&
                    tasks.mayCommit(retry, "actor-one"),
                "Late canceled response retired replacement");
        const auto other = tasks.begin("actor-two", "peer-two", "payload", "other.txt", 11);
        require(tasks.active("actor-one").size() == 1 && tasks.active("actor-two").size() == 1,
                "Owner list leaks tasks");
        require(!tasks.cancel("0" + retry, "actor-one") && tasks.mayCommit(retry, "actor-one"),
                "Noncanonical identity aliases live request");
        require(tasks.finish(retry, "actor-one") && !tasks.finish(retry, "actor-one") &&
                    !tasks.cancel(retry, "actor-one") && tasks.mayCommit(other, "actor-two"),
                "Late duplicate completion affects another request");
        require(tasks.begin({}, "peer", "payload", "file", 1).isEmpty() &&
                    tasks.begin("owner", "peer", {}, "file", 1).isEmpty() &&
                    tasks.begin("owner", "peer", "payload", {}, 1).isEmpty(),
                "Invalid task accepted");
        const auto progress = tasks.begin("owner", "peer", "bytes", "stream.bin", 12);
        const auto stop = tasks.stop_source(progress, "owner");
        require(!stop.stop_requested() && !tasks.stop_source(progress, "other").stop_possible(),
                "Cancellation source owner leak");
        require(!tasks.update_progress(progress, "other", 1, 3) && !tasks.update_progress(progress, "owner", -1, 3) &&
                    !tasks.update_progress(progress, "owner", 4, 3),
                "Invalid progress accepted");
        require(tasks.update_progress(progress, "owner", 1, 3) && !tasks.update_progress(progress, "owner", 0, 3) &&
                    !tasks.update_progress(progress, "owner", 2, 4),
                "Regressing or changed total accepted");
        require(tasks.task(progress, "owner")->received_bytes == 1 && tasks.task(progress, "owner")->total_bytes == 3,
                "Byte progress was not retained");
        require(tasks.cancel(progress, "owner") && stop.stop_requested() &&
                    !tasks.update_progress(progress, "owner", 3, 3),
                "Cancelled transfer accepts progress or keeps requesting");
        const auto all = tasks.begin("other", "peer", "all", "all.bin", 13);
        const auto all_stop = tasks.stop_source(all, "other");
        tasks.cancel_all();
        require(all_stop.stop_requested() && tasks.active("other").isEmpty(), "Owner retirement did not stop transfer");
        const auto ordinary = tasks.begin("shared", "peer", "document", "shared.bin", 20, true);
        const auto selected = tasks.begin("shared", "peer", "document", "selected.bin", 21);
        const auto fresh = tasks.begin("fresh-owner", "peer", "document", "fresh.bin", 22, true);
        const auto ordinary_lookup = tasks.ordinary_task("shared", "peer", "document");
        require(ordinary_lookup && ordinary_lookup->id == ordinary &&
                    !tasks.ordinary_task("shared", "other-peer", "document") &&
                    !tasks.ordinary_task("other-owner", "peer", "document"),
                "Ordinary lookup crosses owner or peer");
        const auto ordinary_stop = tasks.stop_source(ordinary, "shared");
        const auto selected_stop = tasks.stop_source(selected, "shared");
        const auto fresh_stop = tasks.stop_source(fresh, "fresh-owner");
        tasks.cancel_owner("shared");
        require(ordinary_stop.stop_requested() && selected_stop.stop_requested() && !fresh_stop.stop_requested() &&
                    !tasks.ordinary_task("shared", "peer", "document") && tasks.mayCommit(fresh, "fresh-owner"),
                "Owner retirement stopped a new account or kept old requests/coalescing alive");
        const auto replacement = tasks.begin("shared", "peer", "document", "replacement.bin", 23, true);
        const auto replacement_lookup = tasks.ordinary_task("shared", "peer", "document");
        require(replacement_lookup && replacement_lookup->id == replacement && tasks.finish(ordinary, "shared") &&
                    tasks.mayCommit(replacement, "shared"),
                "Late retired view completion consumed a replacement ordinary task");
        std::cout << "download tasks owner isolation/cancel publication tombstone/new request identity/late "
                     "response/noncanonical ID/duplicate completion passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
