#pragma once

#include <array>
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

struct LanguagePackDifference {
    LanguageDescriptor language;
    std::uint32_t from_version {0};
    bool full {false};
    std::map<std::string, std::string> strings;
    std::vector<std::string> deleted;
};

[[nodiscard]] bool valid_language_code(std::string_view code);
[[nodiscard]] bool valid_language_descriptor(const LanguageDescriptor& language);
[[nodiscard]] bool valid_language_directory(const std::vector<LanguageDescriptor>& languages);
[[nodiscard]] bool valid_language_pack(const LanguagePack& pack);
[[nodiscard]] bool valid_language_difference(const LanguagePackDifference& difference);
[[nodiscard]] std::optional<LanguagePack> apply_language_difference(
    const LanguagePack& previous, const LanguagePackDifference& difference);
// The original source template defines allowed tags. Inserted owned values are never reparsed.
[[nodiscard]] std::optional<std::string> format_language_text(std::string_view value,
    std::string_view original, const std::map<std::string, std::string>& arguments);
// Telegram Desktop 7.4.4 integer rules. Decimal presentation belongs to the caller.
[[nodiscard]] std::string_view integer_plural_category(std::string_view code, std::uint64_t count);

// Resource data only. The caller owns publisher scope, presentation and disk I/O.
class LanguagePackSet {
public:
    [[nodiscard]] bool apply_full(const std::vector<LanguagePack>& packs, const std::string& selected);
    void reset() noexcept;
    [[nodiscard]] std::string language_code() const;
    // A present empty value is intentional; absence asks the caller for original English.
    [[nodiscard]] std::optional<std::string> lookup(std::string_view key) const;
    // Canonical variants are ordered zero, one, two, few, many, other.
    [[nodiscard]] std::optional<std::string> format_plural(std::string_view key, std::uint64_t count,
        const std::array<std::string_view, 6>& originals,
        const std::map<std::string, std::string>& arguments) const;

private:
    std::map<std::string, LanguagePack> packs_;
    std::string selected_;
};

} // namespace telegram_like::client::localization
