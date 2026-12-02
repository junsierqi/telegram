#include "transport/mutation_request_cache.h"

#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
using telegram_like::client::transport::MutationRequestCache;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
} // namespace

int main() {
    try {
        int sequence = 0;
        MutationRequestCache cache(2, 128, [&] { return "fixture-" + std::to_string(++sequence); });
        const auto first = cache.acquire("account-a/selection-one");
        require(first && cache.acquire("account-a/selection-one") == first, "An uncertain retry changed its identifier");
        const auto other = cache.acquire("account-b/selection-one");
        require(other && other != first, "Two accounts shared an operation identifier");
        require(!cache.acquire("third"), "Pending operation count exceeded its bound");
        cache.complete("account-a/selection-one", *first);
        const auto fresh = cache.acquire("account-a/selection-one");
        require(fresh && fresh != first, "A confirmed operation reused its old identifier");
        cache.complete("account-a/selection-one", *first);
        require(cache.acquire("account-a/selection-one") == fresh, "A late completion erased a newer request");
        cache.clear();
        require(cache.acquire("third").has_value(), "Account cleanup retained pending operations");
        MutationRequestCache bytes(10, 4, [] { return "id"; });
        require(bytes.acquire("ab").has_value() && !bytes.acquire("x"), "Pending bytes exceeded their bound");
        require(!bytes.acquire(""), "An empty operation key was accepted");
        MutationRequestCache broken(1, 100, []() -> std::string { throw std::runtime_error("owned token failure"); });
        require(!broken.acquire("key"), "Token failure created a pending operation");
        MutationRequestCache concurrent;
        std::vector<std::string> tokens(16);
        std::vector<std::thread> threads;
        for (std::size_t index = 0; index < tokens.size(); ++index) {
            threads.emplace_back([&, index] { tokens[index] = concurrent.acquire("same-selection").value(); });
        }
        for (auto& thread : threads) {
            thread.join();
        }
        for (const auto& token : tokens) {
            require(token == tokens.front() && token.size() == 32, "Concurrent retries split one pending operation");
        }
        std::cout << "[ok] stable mutation identifiers, account scope, count/byte bounds and late/concurrent completion\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
