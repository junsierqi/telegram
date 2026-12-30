#include "localization/language_pack.h"
#include "transport/control_plane_client.h"

#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace language = telegram_like::client::localization;
namespace backend = telegram_like::client::backend;
namespace transport = telegram_like::client::transport;
using backend::ChatBackend;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

void plural_units() {
    const auto category = language::integer_plural_category;
    require(category("ar", 0) == "zero" && category("ar", 1) == "one"
        && category("ar", 2) == "two" && category("ar", 3) == "few"
        && category("ar", 11) == "many" && category("ar", 100) == "other",
        "Six integer plural categories changed");
    require(category("RU_latn_RU", 22) == "few" && category("ru", 11) == "many"
        && category("pt_PT", 0) == "other" && category("pt_BR", 0) == "one"
        && category("sr_Latn", 21) == "one" && category("unknown", 1) == "other"
        && category("", 1) == "one" && category("zh-CN", 1) == "other"
        && category(std::string(65, 'a'), 1) == "other",
        "Plural exact/first-parent/unknown or normalization changed");
    require(category("ru", (std::numeric_limits<std::uint64_t>::max)()) == "many"
        && category("br", 1000000000000000000ULL) == "many"
        && category("ru", 1000000000000000001ULL) == "one",
        "Large integer plural count narrowed or overflowed");
    const std::array<std::string_view, 6> originals{
        "{count} members", "{count} member", "{count} members",
        "{count} members", "{count} members", "{count} members"};
    language::LanguagePack base{{"en", "", "en", "English", "English", 7},
        {{"lng_members#few", "Base few {count}"}}};
    language::LanguagePack selected{{"zh-CN", "en", "ru", "Chinese", "Chinese", 3},
        {{"lng_members#one", "One {count}"}, {"lng_members#many", "Many {count}"}}};
    const auto render = [&](std::uint64_t count) {
        language::LanguagePackSet model;
        require(model.apply_full({base, selected}, "zh-CN"), "Plural fixture rejected");
        return model.format_plural("lng_members", count, originals, {{"count", std::to_string(count)}});
    };
    require(render(1) == "One 1" && render(2) == "Base few 2" && render(5) == "Many 5",
        "Selected plural_code or same-category base fallback changed");
    selected.strings["lng_members#few"] = "";
    require(render(2) == "", "Explicit empty plural override was lost");
    for (const auto* invalid : {"{unknown}", "{count}{count}", "{count", "{}", "{{count}}"}) {
        selected.strings["lng_members#few"] = invalid;
        require(render(2) == "Base few 2", "Invalid selected plural did not fall through to base");
    }
    base.strings["lng_members#few"] = "Bad {unexpected}";
    require(render(2) == "2 members", "Invalid selected/base plural did not use canonical English");
    selected.strings.clear();
    base.strings = {{"lng_members#few", "Base selected-rule {count}"}};
    require(render(2) == "Base selected-rule 2", "Base family incorrectly selected base plural rules");
    selected.language.plural_code = "unknown";
    selected.strings = {{"lng_members#other", "Other {count}"}};
    require(render(1) == "Other 1", "Unknown plural rule did not use Other");
    selected.strings.clear();
    base.strings.clear();
    require(render(1) == "1 member" && render(2) == "2 members", "Untranslated family lost English rules");
    language::LanguagePackSet model;
    selected.language.plural_code = "ru";
    selected.strings = {{"lng_members#few", "{person}: {count}"}};
    require(model.apply_full({base, selected}, "zh-CN"), "Canonical union fixture rejected");
    auto canonical = originals;
    canonical[1] = "{person}";
    require(model.format_plural("lng_members", 2, canonical,
        {{"person", "Owned {count}"}, {"count", "2"}}) == "Owned {count}: 2",
        "Canonical family tag union or one-pass owned replacement changed");
    require(!model.format_plural("lng_members", 2, canonical, {{"count", "2"}})
        && !model.format_plural("lng_members", 2, originals, {{"count", "2"}, {"extra", "x"}})
        && !model.format_plural("lng_members#few", 2, originals, {{"count", "2"}}),
        "Plural missing/extra arguments or non-family key admitted");
    canonical[0] = "{count}{count}";
    require(!model.format_plural("lng_members", 2, canonical, {{"count", "2"}}),
        "Malformed original plural variant admitted");
    require(!model.format_plural("lng_members", 2, originals,
        {{"count", std::string("bad\0text", 8)}})
        && !model.format_plural("lng_members", 2, originals,
            {{"count", std::string("\xed\xa0\x80", 3)}})
        && !model.format_plural("lng_members", 2, originals,
            {{"count", std::string(language::max_language_string_bytes, 'x')}}),
        "Plural argument UTF8/NUL or formatted output bound was ignored");
    std::cout << "[ok] integer plural categories, family tags and selected/base/original controls\n";
}

void units() {
    plural_units();
    const std::string source = "{date} at {time}";
    std::map<std::string, std::string> arguments{{"date", "May {time}"}, {"time", "12:34"}};
    const auto owned = language::format_language_text("{time} / {date}", source, arguments);
    require(owned == "12:34 / May {time}", "Inserted tag-like data was reparsed or reordered incorrectly");
    arguments["time"] = "changed";
    require(owned == "12:34 / May {time}", "Formatted output retained borrowed argument storage");
    require(language::format_language_text("Fixed", source, arguments) == "Fixed"
        && language::format_language_text("", source, arguments) == "",
        "Omitted tags or explicit empty translation were rejected");
    require(language::format_language_text("{_1}", "{_1}", {{"_1", "value"}}) == "value"
        && language::format_language_text("literal }", "Original", {}) == "literal }",
        "Source ASCII tag names or literal closing braces changed");
    for (const auto* invalid : {"{unknown}", "{date}{date}", "{date", "{}", "{{date}}", "{da-te}"}) {
        require(!language::format_language_text(invalid, source, arguments), "Invalid translated tags admitted");
    }
    require(!language::format_language_text("", "{date}{date}", {{"date", "x"}})
        && !language::format_language_text("", source, {{"date", "x"}})
        && !language::format_language_text("", "{date}", arguments),
        "Invalid original, missing or unexpected arguments admitted");
    require(!language::format_language_text(std::string("bad\0text", 8), "Original", {})
        && !language::format_language_text("{date}", "{date}", {{"date", std::string("\xed\xa0\x80", 3)}})
        && !language::format_language_text("", std::string("\xc0\xaf", 2), {}),
        "Invalid UTF8 or NUL template/argument admitted");
    const std::string limit(language::max_language_string_bytes, 'x');
    require(language::format_language_text("{date}", "{date}", {{"date", limit}}) == limit
        && !language::format_language_text("x{date}", "{date}", {{"date", limit}})
        && !language::format_language_text(limit + "x", "Original", {})
        && !language::format_language_text("", "{date}", {{"date", limit + "x"}}),
        "Bounded formatter accepted oversized input/output or rejected exact limit");
    transport::ControlPlaneClient api;
    const auto unavailable = api.ChatBackend::available_languages();
    const auto unavailable_pack = api.ChatBackend::language_pack("en");
    require(!unavailable.ok && unavailable.languages.empty()
            && unavailable.error_code == "unsupported_provider"
            && !unavailable_pack.ok && unavailable_pack.pack.strings.empty()
            && unavailable_pack.error_code == "unsupported_provider", "Optional provider granted resources");
    require(api.available_languages().error_code == "transport_error"
            && api.language_pack("en").error_code == "transport_error", "Disconnected SDK did not fail");
    require(api.ChatBackend::language_pack_difference("en", 1).error_code == "unsupported_provider"
            && api.language_pack_difference("en", 1).error_code == "transport_error"
            && api.language_pack_difference("en", 0).error_code == "invalid_input_payload",
            "Optional or disconnected difference SDK granted resources");

    const language::LanguagePack english{{"en", "", "en", "English", "English", 7},
        {{"lng_close", "Close"}, {"lng_empty", ""}, {"lng_base", "Base"}}};
    const language::LanguagePack chinese{{"zh-CN", "en", "zh", "Chinese", "Chinese", 3},
        {{"lng_close", "Translated"}}};
    const std::vector<language::LanguagePack> original{english, chinese};
    language::LanguagePackSet model;
    require(model.language_code() == "en" && !model.lookup("lng_close"), "Default original fallback changed");
    require(model.apply_full(original, "zh-CN") && model.language_code() == "zh-CN", "Initial full set rejected");
    require(model.lookup("lng_close") == "Translated" && model.lookup("lng_base") == "Base"
            && model.lookup("lng_empty").has_value() && model.lookup("lng_empty")->empty()
            && !model.lookup("lng_missing"), "Selected/base/original/empty lookup changed");
    require(model.apply_full(original, "zh-CN"), "Exact version replay rejected");
    for (int fault = 0; fault != 10; ++fault) {
        auto bad = original;
        if (fault == 0) {
            bad[0].language.base_language_code = "zh-CN";
        } else if (fault == 1) {
            bad.erase(bad.begin());
        } else if (fault == 2) {
            bad.push_back(bad.front());
        } else if (fault == 3) {
            bad[1].language.version = 0;
        } else if (fault == 4) {
            bad[1].strings["lng_close"] = "Same-version conflict";
        } else if (fault == 5) {
            bad[1].language.native_name = "\xc2\xa0" "Name";
        } else if (fault == 6) {
            bad[1].language.version = 4;
            bad[1].strings["bad key"] = "Bad";
        } else if (fault == 7) {
            bad[1].language.version = 4;
            bad[1].strings["lng_close"] = std::string("bad\0text", 8);
        } else if (fault == 8) {
            bad[1].language.version = 4;
            bad[1].strings["lng_close"] = std::string("\xed\xa0\x80", 3);
        } else {
            bad[1].language.version = 4;
            bad[1].strings["lng_close"] = std::string(language::max_language_string_bytes + 1, 'x');
        }
        require(!model.apply_full(bad, "zh-CN") && model.language_code() == "zh-CN"
                && model.lookup("lng_close") == "Translated" && model.lookup("lng_base") == "Base",
                "Invalid full set changed prior state");
    }
    auto next = original;
    next[0].language.version = 8;
    next[0].strings["lng_base"] = "New base";
    next[1].language.version = 4;
    next[1].strings.clear();
    next[1].strings["lng_multiline"] = " \n\t\xf0\x9f\x99\x82 ";
    require(model.apply_full(next, "zh-CN") && model.lookup("lng_close") == "Close"
            && model.lookup("lng_base") == "New base", "Full replacement or base update failed");
    require(!model.apply_full(original, "zh-CN") && model.lookup("lng_base") == "New base",
            "Stale full version replaced current data");
    const auto retained = model.lookup("lng_base");
    language::LanguagePackDifference update{chinese.language, 3, false,
        {{"lng_empty", ""}, {"lng_new", "Added"}}, {"lng_close"}};
    update.language.version = 4;
    const auto updated = language::apply_language_difference(chinese, update);
    require(updated && updated->language.version == 4 && !updated->strings.contains("lng_close")
            && updated->strings.at("lng_empty").empty() && updated->strings.at("lng_new") == "Added",
            "Sparse deletion/addition/explicit empty update failed");
    language::LanguagePackSet delta_model;
    require(delta_model.apply_full({english, chinese}, "zh-CN")
            && delta_model.apply_full({english, *updated}, "zh-CN")
            && delta_model.lookup("lng_close") == "Close" && delta_model.lookup("lng_empty")->empty(),
            "Deleted override did not restore base fallback atomically");
    const auto previous = chinese;
    for (int fault = 0; fault != 16; ++fault) {
        auto invalid = update;
        if (fault == 0) {
            invalid.from_version = 2;
        } else if (fault == 1) {
            invalid.from_version = 0;
        } else if (fault == 2) {
            invalid.language.version = 2;
        } else if (fault == 3) {
            invalid.language.version = 3;
        } else if (fault == 4) {
            invalid.language.language_code = "de";
        } else if (fault == 5) {
            invalid.language.base_language_code = "de";
        } else if (fault == 6) {
            invalid.language.native_name = "Changed metadata";
        } else if (fault == 7) {
            invalid.deleted.push_back("lng_close");
        } else if (fault == 8) {
            invalid.deleted.push_back("lng_missing");
        } else if (fault == 9) {
            invalid.deleted.push_back("bad key");
        } else if (fault == 10) {
            invalid.deleted.push_back("lng_new");
        } else if (fault == 11) {
            invalid.full = true;
        } else if (fault == 12) {
            invalid.strings["lng_new"] = std::string("bad\0text", 8);
        } else if (fault == 13) {
            invalid.strings["lng_new"] = std::string("\xed\xa0\x80", 3);
        } else if (fault == 14) {
            invalid.strings["lng_new"] = std::string(language::max_language_string_bytes+1, 'x');
        } else {
            invalid.strings["bad key"] = "Bad";
        }
        require(!language::apply_language_difference(chinese, invalid) && chinese == previous,
                "Invalid difference changed or admitted prior resources");
    }
    auto unchanged = update;
    unchanged.language = chinese.language;
    unchanged.strings.clear();
    unchanged.deleted.clear();
    require(language::apply_language_difference(chinese, unchanged) == chinese, "Current empty delta changed data");
    auto replacement = update;
    replacement.full = true;
    replacement.deleted.clear();
    replacement.language.native_name = "Updated metadata";
    const auto replaced = language::apply_language_difference(chinese, replacement);
    require(replaced && replaced->strings == replacement.strings,
            "Explicit full fallback did not replace all strings");
    model.reset();
    require(retained == "New base" && model.language_code() == "en" && !model.lookup("lng_base"),
            "Lookup borrowed replaced storage or reset lost original fallback");
    require(language::valid_language_directory({}), "Empty published directory rejected");
    std::cout << "[ok] Qt-free language defaults, UTF-8, base/full/version/atomic/owned-value controls\n";
}

template <typename Result>
void failure(const Result& result, const std::string& mode) {
    const auto expected = mode.ends_with("-error") ? "unknown" : "bad_response";
    require(!result.ok && result.error_code == expected, "Malformed language reply was confirmed");
}

void public_service(ChatBackend& provider, const std::string& mode) {
    require(provider.user_id().empty() && provider.session_id().empty(), "Public SDK invented an account");
    const auto first = provider.public_languages();
    if (mode.starts_with("public-directory-")) {
        failure(first, mode);
        require(first.languages.empty(), "Failed public directory exposed partial data");
    } else {
        require(first.ok, "Actual public directory failed");
    }
    const auto directory = provider.public_languages();
    if (mode == "public-empty") {
        require(directory.ok && directory.languages.empty()
            && provider.public_language_pack("en").error_code == "support_unavailable",
            "Default public catalogue exposed private resources");
        return;
    }
    require(directory.ok && directory.languages.size() == 2, "Public directory retry failed");
    const auto initial = provider.public_language_pack("zh-CN");
    if (mode.starts_with("public-pack-")) {
        failure(initial, mode);
        require(initial.pack.strings.empty() && initial.pack.language.version == 0,
            "Failed public pack exposed partial data");
    } else {
        require(initial.ok, "Actual public pack failed");
        if (mode == "public-extra") {
            require(initial.pack.strings.at("cloud_future") == "future", "Public future key was lost");
        }
    }
    const auto chinese = provider.public_language_pack("zh-CN");
    const auto english = provider.public_language_pack("en");
    language::LanguagePackSet model;
    require(chinese.ok && english.ok && chinese.pack.language.version == 3
        && english.pack.language.version == 7 && model.apply_full({english.pack, chinese.pack}, "zh-CN")
        && model.lookup("lng_settings_language") == "\xe8\xaf\xad\xe8\xa8\x80"
        && model.lookup("lng_fixture_empty").has_value() && model.lookup("lng_fixture_empty")->empty(),
        "Public full/base resources failed to drive Qt-free model");
    require(provider.public_language_pack("de").error_code == "support_unavailable"
        && provider.public_language_pack("../invalid").error_code == "invalid_input_payload"
        && provider.available_languages().error_code == "invalid_session"
        && provider.language_pack("en").error_code == "invalid_session"
        && provider.language_pack_difference("en", 6).error_code == "invalid_session"
        && provider.user_id().empty() && provider.session_id().empty(),
        "Public bootstrap weakened private authorization or created an account");
    std::cout << "[ok] real prelogin public SDK and unchanged private authorization: " << mode << '\n';
}

void suggestion_defaults() {
    transport::ControlPlaneClient api;
    require(api.ChatBackend::public_language_suggestion().error_code == "unsupported_provider",
        "The default provider invented a suggested language");
    require(api.public_language_suggestion().error_code == "transport_error",
        "The disconnected suggestion query invented a successful response");
}

void suggestion_service(ChatBackend& provider, const std::string& mode) {
    require(provider.user_id().empty() && provider.session_id().empty(), "Suggestion began with an identity");
    const auto first = provider.public_language_suggestion();
    const bool malformed = mode.starts_with("suggestion-bad-");
    if (malformed || mode == "suggestion-error" || mode == "suggestion-legacy") {
        const auto expected = malformed ? "bad_response"
            : mode == "suggestion-error" ? "unknown" : "unsupported_provider";
        require(!first.ok && first.error_code == expected && first.languages.empty() && !first.suggestion,
            "Failed suggestion exposed partial or unscoped metadata");
    } else {
        require(first.ok, "Actual suggested-language query failed");
    }
    const auto directory = provider.public_language_suggestion();
    require(directory.ok, "Suggested-language retry failed");
    const bool offered = mode != "suggestion-absent" && mode != "suggestion-private"
        && mode != "suggestion-empty";
    require(directory.suggestion.has_value() == offered, "Default/private suggestion was fabricated or lost");
    if (offered) {
        const auto pack = provider.public_language_pack(directory.suggestion->language_code);
        require(directory.suggestion->language_code == "zh-CN" && pack.ok
            && pack.pack.strings.at("lng_switch_to_this") == directory.suggestion->switch_text,
            "The actual suggested caption did not belong to its published pack");
    }
    require(directory.languages.size() == (mode == "suggestion-private" ? 1u
        : mode == "suggestion-empty" ? 0u : 2u), "Suggestion bypassed the public catalogue boundary");
    const auto manual = provider.public_languages();
    require(manual.ok && manual.languages == directory.languages && manual.suggestion == directory.suggestion,
        "The suggestion query damaged the original manual directory API");
    require(provider.available_languages().error_code == "invalid_session"
        && provider.language_pack("en").error_code == "invalid_session"
        && provider.user_id().empty() && provider.session_id().empty(),
        "Suggestion discovery created an account or weakened private authorization");
    std::cout << "[ok] actual optional provider suggestion, caption/allowlist and unchanged manual API: " << mode << '\n';
}

void service(int argc, char** argv) {
    require(argc == 3, "Expected owned service port and mode");
    transport::ControlPlaneClient api;
    api.set_timeout_ms(5000);
    require(api.connect("127.0.0.1", static_cast<std::uint16_t>(std::stoi(argv[1]))), "Owned SDK connect failed");
    backend::ChatBackend& provider = api;
    const std::string mode = argv[2];
    if (mode.starts_with("suggestion-")) {
        suggestion_service(provider, mode);
        return;
    }
    if (mode.starts_with("public-")) {
        public_service(provider, mode);
        return;
    }
    require(api.login("alice", "alice_pw", "language-packs-sdk").ok, "Owned SDK login failed");
    require(provider.public_languages().error_code == "invalid_session"
        && provider.public_language_pack("en").error_code == "invalid_session",
        "Authenticated SDK allowed public identity confusion");
    const auto first = provider.available_languages();
    if (mode.starts_with("directory-")) {
        failure(first, mode);
        require(first.languages.empty(), "Failed directory exposed partial data");
    } else {
        require(first.ok, "Actual directory failed");
    }
    const auto directory = provider.available_languages();
    if (mode == "empty") {
        require(directory.ok && directory.languages.empty()
                && provider.language_pack("en").error_code == "support_unavailable",
                "Unconfigured provider invented language data");
        return;
    }
    require(directory.ok && directory.languages.size() == 2, "Directory retry failed");
    const auto initial = provider.language_pack("zh-CN");
    if (mode.starts_with("pack-")) {
        failure(initial, mode);
        require(initial.pack.strings.empty() && initial.pack.language.version == 0,
                "Failed pack exposed partial data");
    } else {
        require(initial.ok, "Actual full snapshot failed");
        if (mode == "extra") {
            require(initial.pack.strings.at("cloud_future") == "future", "Unknown resource key was lost");
        }
    }
    const auto chinese = provider.language_pack("zh-CN"), english = provider.language_pack("en");
    require(chinese.ok && english.ok && chinese.pack.language.version == 3
            && english.pack.language.version == 7 && chinese.pack.language.base_language_code == "en"
            && chinese.pack.language.plural_code == "zh"
            && chinese.pack.strings.at("lng_settings_language") == "\xe8\xaf\xad\xe8\xa8\x80",
            "Actual typed snapshot metadata/UTF-8 retry failed");
    language::LanguagePackSet model;
    require(model.apply_full({english.pack, chinese.pack}, "zh-CN")
            && model.lookup("lng_close") == "\xe5\x85\xb3\xe9\x97\xad"
            && model.lookup("lng_fixture_count#other") == "{count} items"
            && model.lookup("lng_fixture_empty").has_value() && model.lookup("lng_fixture_empty")->empty(),
            "Actual service snapshots did not drive the portable model");
    const auto unknown = provider.language_pack("de");
    require(!unknown.ok && unknown.pack.strings.empty() && unknown.error_code == "support_unavailable",
            "Unpublished language became an empty successful pack");
    require(provider.language_pack("../invalid").error_code == "invalid_input_payload" && api.profile_get().ok,
            "Invalid code or language parsing damaged authenticated stream");
    const auto first_difference = provider.language_pack_difference("zh-CN", 2);
    if (mode.starts_with("difference-")) {
        failure(first_difference, mode);
        require(first_difference.difference.language.version == 0
                && first_difference.difference.strings.empty(), "Failed difference exposed partial data");
    } else {
        require(first_difference.ok, "Actual language difference failed");
    }
    const auto delta = provider.language_pack_difference("zh-CN", 2);
    require(delta.ok && !delta.difference.full && delta.difference.from_version == 2
            && delta.difference.language.version == 3
            && delta.difference.deleted == std::vector<std::string>{"lng_fixture_deleted"}
            && delta.difference.strings.at("lng_fixture_empty").empty(),
            "Actual trusted sparse difference lost deletion or explicit empty");
    auto baseline = chinese.pack;
    baseline.language.version = 2;
    baseline.strings["lng_settings_language"] = "Old language";
    baseline.strings["lng_close"] = "Old close";
    baseline.strings["lng_fixture_deleted"] = "Obsolete override";
    baseline.strings["lng_fixture_empty"] = "Old nonempty";
    const auto applied = language::apply_language_difference(baseline, delta.difference);
    require(applied && *applied == chinese.pack, "Actual service difference did not produce full current resource");
    const auto full = provider.language_pack_difference("zh-CN", 1);
    require(full.ok && full.difference.full && full.difference.deleted.empty()
            && full.difference.strings == chinese.pack.strings, "Unknown baseline did not return explicit full");
    const auto current = provider.language_pack_difference("zh-CN", 3);
    require(current.ok && !current.difference.full && current.difference.strings.empty()
            && current.difference.deleted.empty(), "Current version invented changes");
    require(provider.language_pack_difference("zh-CN", 4).error_code == "invalid_input_payload"
            && provider.language_pack_difference("de", 1).error_code == "support_unavailable"
            && api.profile_get().ok, "Future version or missing language damaged authenticated stream");
    std::cout << "[ok] actual optional language SDK, typed scope and portable resources: " << mode << '\n';
}
} // namespace

int main(int argc, char** argv) {
    try {
        units();
        suggestion_defaults();
        if (argc > 1) {
            service(argc, argv);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
