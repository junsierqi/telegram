#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace telegram_like::client::localization {

inline constexpr std::size_t max_language_catalog_bytes = 8 * 1024 * 1024;
inline constexpr std::size_t max_languages = 1024;
inline constexpr std::size_t max_language_strings = 32768;
inline constexpr std::size_t max_language_string_bytes = 65536;
inline constexpr std::uint32_t max_language_version = 2147483647;

struct LanguageDescriptor {
    std::string language_code;
    std::string base_language_code;
    std::string plural_code;
    std::string name;
    std::string native_name;
    std::uint32_t version {0};
    bool operator==(const LanguageDescriptor&) const = default;
};

struct LanguagePack {
    LanguageDescriptor language;
    std::map<std::string, std::string> strings;
    bool operator==(const LanguagePack&) const = default;
};

[[nodiscard]] bool valid_language_code(std::string_view code);
[[nodiscard]] bool valid_language_descriptor(const LanguageDescriptor& language);
[[nodiscard]] bool valid_language_directory(const std::vector<LanguageDescriptor>& languages);
[[nodiscard]] bool valid_language_pack(const LanguagePack& pack);

// Resource data only. The caller owns publisher scope, presentation and disk I/O.
class LanguagePackSet {
public:
    [[nodiscard]] bool apply_full(const std::vector<LanguagePack>& packs, const std::string& selected);
    void reset() noexcept;
    [[nodiscard]] std::string language_code() const;
    // A present empty value is intentional; absence asks the caller for original English.
    [[nodiscard]] std::optional<std::string> lookup(std::string_view key) const;

private:
    std::map<std::string, LanguagePack> packs_;
    std::string selected_;
};

} // namespace telegram_like::client::localization
