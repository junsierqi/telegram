#include "localization/language_pack.h"
#include "transport/control_plane_client.h"

#include <iostream>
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

void units() {
    transport::ControlPlaneClient api;
    const auto unavailable = api.ChatBackend::available_languages();
    const auto unavailable_pack = api.ChatBackend::language_pack("en");
    require(!unavailable.ok && unavailable.languages.empty()
            && unavailable.error_code == "unsupported_provider"
            && !unavailable_pack.ok && unavailable_pack.pack.strings.empty()
            && unavailable_pack.error_code == "unsupported_provider", "Optional provider granted resources");
    require(api.available_languages().error_code == "transport_error"
            && api.language_pack("en").error_code == "transport_error", "Disconnected SDK did not fail");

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

void service(int argc, char** argv) {
    require(argc == 3, "Expected owned service port and mode");
    transport::ControlPlaneClient api;
    api.set_timeout_ms(5000);
    require(api.connect("127.0.0.1", static_cast<std::uint16_t>(std::stoi(argv[1])))
            && api.login("alice", "alice_pw", "language-packs-sdk").ok, "Owned SDK login failed");
    backend::ChatBackend& provider = api;
    const std::string mode = argv[2];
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
    std::cout << "[ok] actual optional language SDK, typed scope and portable resources: " << mode << '\n';
}
} // namespace

int main(int argc, char** argv) {
    try {
        units();
        if (argc > 1) {
            service(argc, argv);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
