#include "app_desktop/settings/native_settings_search_index.h"

#include <QCoreApplication>
#include <iostream>
#include <stdexcept>
#include <utility>

using telegram_like::client::app_desktop::NativeSettingsSearchIndex;

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try {
        const NativeSettingsSearchIndex ranked({{"Zulu", "privacy phone", 2},
                                                {"Alpha", "privacy phone", 1},
                                                {"Beta", "privacy", 1},
                                                {"Alpha", "privacy phone", 1}});
        require(ranked.search("privacy phone").entry_indices == std::vector<std::size_t>({1, 3, 0, 2}),
                "Match count, section depth, title or stable ties changed");
        const NativeSettingsSearchIndex repeated({{"Alpha", "phone", 1}, {"Zulu", "privacy", 1}});
        require(repeated.search("privacy phone").entry_indices == std::vector<std::size_t>({0, 1}) &&
                    repeated.search("privacy privacy phone").entry_indices == std::vector<std::size_t>({1, 0}),
                "Repeated query words did not retain their match weight");
        require(ranked.search("rivacy").entry_indices.empty(), "Interior substring matched");
        require(ranked.search("privacy xyz").entry_indices.empty(), "Missing global initial was ignored");
        const NativeSettingsSearchIndex pool({{"Able", "phone", 1}, {"Baker", "privacy", 1}, {"Pine", "banana", 1}});
        require(pool.search("privacy able").entry_indices == std::vector<std::size_t>({0}),
                "Smallest initial pool or partial match semantics changed");
        const NativeSettingsSearchIndex ties({{"Alpha", "", 1}, {"Beta", "", 1}});
        require(ties.search("alpha beta").entry_indices == std::vector<std::size_t>({0}) &&
                    ties.search("beta alpha").entry_indices == std::vector<std::size_t>({1}),
                "Equal candidate pools did not retain the first query word");
        const NativeSettingsSearchIndex unicode(
            {{QStringLiteral("R\u00e9sum\u00e9"), QStringLiteral("\uff21\uff22\uff23 \u0451 #tag"), 2}});
        require(unicode.search("resume").entry_indices == std::vector<std::size_t>({0}) &&
                    unicode.search("abc").entry_indices == std::vector<std::size_t>({0}) &&
                    unicode.search(QStringLiteral("\u0435")).entry_indices == std::vector<std::size_t>({0}) &&
                    unicode.search("#ta").entry_indices == std::vector<std::size_t>({0}),
                "Existing source tokenizer aliases were lost");
        for (const auto& query : {QString(), QString(" \t"), QString("@_-!!!")}) {
            const auto found = ranked.search(query);
            require(found.empty_query && found.entry_indices.empty(), "Empty normalized query was not recent mode");
        }
        require(!NativeSettingsSearchIndex({}).search("phone").empty_query &&
                    NativeSettingsSearchIndex({}).search("phone").entry_indices.empty(),
                "Empty registry returned a false recent query");
        using telegram_like::client::app_desktop::settings_search_link;
        using telegram_like::client::app_desktop::settings_search_link_entry;
        const std::vector<std::pair<QString, QString>> links = {
            {"main", "tg://settings"}, {"search", "tg://settings/search"},
            {"account", "tg://settings/my-profile"}, {"notifications", "tg://settings/notifications"},
            {"privacy", "tg://settings/privacy"}, {"devices", "tg://settings/devices"},
            {"folders", "tg://settings/folders"}, {"chat", "tg://settings/appearance"},
            {"power", "tg://settings/power-saving"}, {"language", "tg://settings/language"},
            {"premium", "tg://settings/premium"}, {"stars", "tg://settings/stars"},
            {"business", "tg://settings/business"}, {"advanced", "tg://settings/advanced"},
            {"storage", "tg://settings/data/storage"}, {"connection/proxy", "tg://settings/data/proxy"},
            {"chat/shortcuts", "tg://settings/appearance/shortcuts"},
        };
        for (const auto& [id, link] : links) {
            require(settings_search_link(id) == link && settings_search_link_entry(link) == id,
                    "Source canonical settings destination did not round trip");
        }
        for (const auto& id : {QString(), QString("privacy/phone"), QString("account/email"),
                              QString("storage/clear"), QString("main/send-gift"), QString("../privacy")}) {
            require(settings_search_link(id).isEmpty(), "Unimplemented control emitted a guessed link");
        }
        for (const auto& link : {QString(), QString("tg://settings/"), QString("https://settings/privacy"),
                                QString("tg://settings/privacy?"), QString("tg://settings/privacy#"),
                                QString("tg://settings:443/privacy"), QString("tg://user@settings/privacy"),
                                QString("tg://settings.evil/privacy"), QString("tg://settings/pr%69vacy"),
                                QString("tg://settings/privacy/../devices"), QString("tg://settings//privacy"),
                                QString("tg://settings/privacy%2Fblocked"), QString("tg://settings/unknown"),
                                QString("tg://settings/data/storage/clear-cache"),
                                QString("tg://settings/privacy\n"), QString(10000, 'x')}) {
            require(settings_search_link_entry(link).isEmpty(), "Untrusted settings URL reached navigation");
        }
        std::cout << "[ok] settings canonical section links and unknown/control/URI boundary rejection\n";
        std::cout
            << "[ok] settings prefix, candidate pools, partial/repeated words, rank/depth/title, Unicode and recents\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
