#include "localization/language_pack.h"

#include <set>
#include <utility>

namespace telegram_like::client::localization {
namespace {
bool ascii_letter(unsigned char value) {
    return (value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z');
}

bool ascii_alnum(unsigned char value) {
    return ascii_letter(value) || (value >= '0' && value <= '9');
}

bool whitespace(std::uint32_t value) {
    return value == 0x20 || (value >= 9 && value <= 13) || (value >= 0x1c && value <= 0x1f)
        || value == 0x85 || value == 0xa0 || value == 0x1680 || (value >= 0x2000 && value <= 0x200a)
        || value == 0x2028 || value == 0x2029 || value == 0x202f || value == 0x205f || value == 0x3000;
}

struct TextEdges {
    std::uint32_t first {0};
    std::uint32_t last {0};
    bool controls {false};
};

// Translation values may be empty/multiline, unlike identity or message text.
std::optional<TextEdges> text_edges(std::string_view text) {
    TextEdges result;
    for (std::size_t index = 0; index < text.size();) {
        const auto lead = static_cast<unsigned char>(text[index++]);
        std::uint32_t point = lead, minimum = 0;
        int following = 0;
        if (lead >= 0xc2 && lead <= 0xdf) {
            point = lead & 0x1f;
            minimum = 0x80;
            following = 1;
        } else if (lead >= 0xe0 && lead <= 0xef) {
            point = lead & 0x0f;
            minimum = 0x800;
            following = 2;
        } else if (lead >= 0xf0 && lead <= 0xf4) {
            point = lead & 7;
            minimum = 0x10000;
            following = 3;
        } else if (lead >= 0x80) {
            return {};
        }
        for (int part = 0; part < following; ++part) {
            if (index == text.size()) {
                return {};
            }
            const auto next = static_cast<unsigned char>(text[index++]);
            if ((next & 0xc0) != 0x80) {
                return {};
            }
            point = (point << 6) | (next & 0x3f);
        }
        if (!point || point < minimum || point > 0x10ffff || (point >= 0xd800 && point <= 0xdfff)) {
            return {};
        }
        if (!result.first) {
            result.first = point;
        }
        result.last = point;
        result.controls = result.controls || point < 32;
    }
    return result;
}

bool valid_name(std::string_view value) {
    if (value.empty() || value.size() > 1024) {
        return false;
    }
    const auto edges = text_edges(value);
    return edges && !edges->controls && !whitespace(edges->first) && !whitespace(edges->last);
}

bool valid_key(std::string_view key) {
    if (key.empty() || key.size() > 128 || (!ascii_letter(key.front()) && key.front() != '_')) {
        return false;
    }
    for (const unsigned char value : key) {
        if (!ascii_alnum(value) && value != '_' && value != '#') {
            return false;
        }
    }
    return true;
}

std::optional<std::size_t> pack_size(const LanguagePack& pack) {
    if (!valid_language_descriptor(pack.language) || pack.strings.size() > max_language_strings) {
        return {};
    }
    std::size_t total = 0;
    for (const auto& [key, value] : pack.strings) {
        if (!valid_key(key) || value.size() > max_language_string_bytes || !text_edges(value)) {
            return {};
        }
        const auto size = key.size() + value.size();
        if (size > max_language_catalog_bytes - total) {
            return {};
        }
        total += size;
    }
    return total;
}

bool read_tags(std::string_view text, std::set<std::string>& tags) {
    if (text.size() > max_language_string_bytes || !text_edges(text)) {
        return false;
    }
    for (auto start = text.find('{'); start != std::string_view::npos; start = text.find('{', start)) {
        const auto end = text.find('}', start + 1);
        if (end == std::string_view::npos || end == start + 1) {
            return false;
        }
        const auto name = text.substr(start + 1, end - start - 1);
        for (const unsigned char part : name) {
            if (!ascii_alnum(part) && part != '_') {
                return false;
            }
        }
        if (!tags.emplace(name).second) {
            return false;
        }
        start = end + 1;
    }
    return true;
}
std::optional<std::string> format_allowed(std::string_view value,
        const std::set<std::string>& allowed, const std::map<std::string, std::string>& arguments) {
    std::set<std::string> used;
    if (!read_tags(value, used) || allowed.size() != arguments.size()) {
        return {};
    }
    for (const auto& [name, argument] : arguments) {
        if (!allowed.contains(name) || argument.size() > max_language_string_bytes || !text_edges(argument)) {
            return {};
        }
    }
    for (const auto& name : used) {
        if (!allowed.contains(name)) {
            return {};
        }
    }
    std::string result;
    const auto append = [&result](std::string_view part) {
        if (part.size() > max_language_string_bytes - result.size()) {
            return false;
        }
        result.append(part);
        return true;
    };
    std::size_t start = 0;
    while (true) {
        const auto tag = value.find('{', start);
        if (tag == std::string_view::npos) {
            return append(value.substr(start)) ? std::optional(std::move(result)) : std::nullopt;
        }
        const auto end = value.find('}', tag + 1);
        const auto name = std::string(value.substr(tag + 1, end - tag - 1));
        if (!append(value.substr(start, tag - start)) || !append(arguments.at(name))) {
            return {};
        }
        start = end + 1;
    }
}

enum class IntegerRule {
    other, filipino, tamazight, icelandic, zero_one, one, latvian, colognian,
    dual, serbian, shilha, romanian, russian, polish, lithuanian, czech, gaelic,
    sorbian, hebrew, maltese, manx, breton, irish, arabic, welsh,
};

bool has_code(std::string_view aliases, std::string_view code) {
    while (!aliases.empty()) {
        const auto end = aliases.find(' ');
        if (aliases.substr(0, end) == code) {
            return true;
        }
        if (end == std::string_view::npos) {
            break;
        }
        aliases.remove_prefix(end + 1);
    }
    return false;
}

IntegerRule integer_rule(std::string_view code) {
    if (code.empty()) {
        return IntegerRule::one;
    }
    // Integer-equivalent groups from the pinned lang/lang_tag.cpp rule table.
    static constexpr std::pair<std::string_view, IntegerRule> rules[] = {
        {"fil tl", IntegerRule::filipino},
        {"tzm", IntegerRule::tamazight},
        {"is mk", IntegerRule::icelandic},
        {"ak guw ln mg nso pa ti wa am as bn gu hi kn mr fa zu hy fr ff kab pt si bh bho", IntegerRule::zero_one},
        {"af sq asa az eu bem bez brx bg ckb ce chr cgg dv eo ee fo fur ka el ha haw hu kaj kkj kl ks kk ku ky "
            "lb jmc ml mas mgo mn nah ne nnh jgo nd no nb nn ny nyn or om os pap ps rm rof rwk ssy saq seh "
            "ksb sn sd xog so nr sdh st es ss gsw syr ta te teo tig ts tn tr tk kcg ug uz ve vo vun wae xh "
            "ast ca nl en et pt-pt fi gl lg de io ia it sc scn sw sv ur fy ji yi da", IntegerRule::one},
        {"lv prg", IntegerRule::latvian},
        {"ksh lag", IntegerRule::colognian},
        {"kw smn iu smj naq se smi sms sma", IntegerRule::dual},
        {"bs hr sr sh sr-latn", IntegerRule::serbian},
        {"shi", IntegerRule::shilha},
        {"mo ro-md ro", IntegerRule::romanian},
        {"be ru uk", IntegerRule::russian},
        {"pl", IntegerRule::polish},
        {"lt", IntegerRule::lithuanian},
        {"cs sk", IntegerRule::czech},
        {"gd", IntegerRule::gaelic},
        {"dsb hsb sl", IntegerRule::sorbian},
        {"he iw", IntegerRule::hebrew},
        {"mt", IntegerRule::maltese},
        {"gv", IntegerRule::manx},
        {"br", IntegerRule::breton},
        {"ga", IntegerRule::irish},
        {"ar ars", IntegerRule::arabic},
        {"cy", IntegerRule::welsh},
    };
    std::string normalized(code);
    for (auto& part : normalized) {
        if (part == '_') {
            part = '-';
        } else if (part >= 'A' && part <= 'Z') {
            part += 'a' - 'A';
        }
    }
    const auto find = [](std::string_view value) {
        for (const auto& [aliases, rule] : rules) {
            if (has_code(aliases, value)) {
                return rule;
            }
        }
        return IntegerRule::other;
    };
    auto rule = find(normalized);
    const auto parent = normalized.find('-');
    if (rule == IntegerRule::other && parent != std::string::npos) {
        rule = find(std::string_view(normalized).substr(0, parent));
    }
    return rule;
}
} // namespace

std::optional<std::string> format_language_text(std::string_view value,
        std::string_view original, const std::map<std::string, std::string>& arguments) {
    std::set<std::string> allowed;
    return read_tags(original, allowed) ? format_allowed(value, allowed, arguments) : std::nullopt;
}

std::string_view integer_plural_category(std::string_view code, std::uint64_t count) {
    if (code.size() > 64) {
        return "other";
    }
    const auto mod10 = count % 10;
    const auto mod100 = count % 100;
    const bool slavic_few = mod10 >= 2 && mod10 <= 4 && (mod100 < 12 || mod100 > 14);
    const bool slavic_one = mod10 == 1 && mod100 != 11;
    switch (integer_rule(code)) {
    case IntegerRule::filipino:
        return count == 1 || count == 2 || count == 3 || (mod10 != 4 && mod10 != 6 && mod10 != 9) ? "one" : "other";
    case IntegerRule::tamazight:
        return count <= 1 || (count >= 11 && count <= 99) ? "one" : "other";
    case IntegerRule::icelandic:
        return slavic_one ? "one" : "other";
    case IntegerRule::zero_one:
        return count <= 1 ? "one" : "other";
    case IntegerRule::one:
        return count == 1 ? "one" : "other";
    case IntegerRule::latvian:
        return mod10 == 0 || (mod100 >= 11 && mod100 <= 19) ? "zero" : slavic_one ? "one" : "other";
    case IntegerRule::colognian:
        return count == 0 ? "zero" : count == 1 ? "one" : "other";
    case IntegerRule::dual:
        return count == 1 ? "one" : count == 2 ? "two" : "other";
    case IntegerRule::serbian:
        return slavic_few ? "few" : slavic_one ? "one" : "other";
    case IntegerRule::shilha:
        return count <= 1 ? "one" : count <= 10 ? "few" : "other";
    case IntegerRule::romanian:
        return count == 1 ? "one" : count == 0 || (mod100 >= 1 && mod100 <= 19) ? "few" : "other";
    case IntegerRule::russian:
        return slavic_few ? "few" : slavic_one ? "one" : "many";
    case IntegerRule::polish:
        return count == 1 ? "one" : slavic_few ? "few" : "many";
    case IntegerRule::lithuanian:
        return mod10 >= 2 && mod10 <= 9 && (mod100 < 11 || mod100 > 19) ? "few" : slavic_one ? "one" : "other";
    case IntegerRule::czech:
        return count == 1 ? "one" : count >= 2 && count <= 4 ? "few" : "other";
    case IntegerRule::gaelic:
        return count == 1 || count == 11 ? "one" : count == 2 || count == 12 ? "two"
            : (count >= 3 && count <= 10) || (count >= 13 && count <= 19) ? "few" : "other";
    case IntegerRule::sorbian:
        return mod100 == 1 ? "one" : mod100 == 2 ? "two" : mod100 == 3 || mod100 == 4 ? "few" : "other";
    case IntegerRule::hebrew:
        return count == 1 ? "one" : count == 2 ? "two" : count != 0 && count != 10 && mod10 == 0 ? "many" : "other";
    case IntegerRule::maltese:
        return count == 1 ? "one" : count == 0 || (mod100 >= 2 && mod100 <= 10) ? "few"
            : mod100 >= 11 && mod100 <= 19 ? "many" : "other";
    case IntegerRule::manx:
        return mod10 == 1 ? "one" : mod10 == 2 ? "two" : count % 20 == 0 ? "few" : "other";
    case IntegerRule::breton:
        return mod10 == 1 && mod100 != 11 && mod100 != 71 && mod100 != 91 ? "one"
            : mod10 == 2 && mod100 != 12 && mod100 != 72 && mod100 != 92 ? "two"
            : (mod10 == 3 || mod10 == 4 || mod10 == 9) && (mod100 < 10 || mod100 > 19)
                && (mod100 < 70 || mod100 > 79) && (mod100 < 90 || mod100 > 99) ? "few"
            : count != 0 && count % 1000000 == 0 ? "many" : "other";
    case IntegerRule::irish:
        return count == 1 ? "one" : count == 2 ? "two" : count >= 3 && count <= 6 ? "few"
            : count >= 7 && count <= 10 ? "many" : "other";
    case IntegerRule::arabic:
        return count == 0 ? "zero" : count == 1 ? "one" : count == 2 ? "two"
            : mod100 >= 3 && mod100 <= 10 ? "few" : mod100 >= 11 ? "many" : "other";
    case IntegerRule::welsh:
        return count == 0 ? "zero" : count == 1 ? "one" : count == 2 ? "two"
            : count == 3 ? "few" : count == 6 ? "many" : "other";
    default:
        return "other";
    }
}

bool valid_language_code(std::string_view code) {
    if (code.empty() || code.size() > 64 || !ascii_alnum(code.front())) {
        return false;
    }
    for (const unsigned char value : code) {
        if (!ascii_alnum(value) && value != '_' && value != '-') {
            return false;
        }
    }
    return true;
}

bool valid_language_descriptor(const LanguageDescriptor& language) {
    return valid_language_code(language.language_code) && valid_language_code(language.plural_code)
        && (language.base_language_code.empty() || valid_language_code(language.base_language_code))
        && language.base_language_code != language.language_code
        && language.version > 0 && language.version <= max_language_version
        && valid_name(language.name) && valid_name(language.native_name);
}

bool valid_language_directory(const std::vector<LanguageDescriptor>& languages) {
    if (languages.size() > max_languages) {
        return false;
    }
    std::map<std::string, const LanguageDescriptor*> codes;
    for (const auto& language : languages) {
        if (!valid_language_descriptor(language) || !codes.emplace(language.language_code, &language).second) {
            return false;
        }
    }
    for (const auto& language : languages) {
        std::set<std::string> visited;
        auto code = language.language_code;
        while (!code.empty()) {
            const auto item = codes.find(code);
            if (item == codes.end() || !visited.insert(code).second) {
                return false;
            }
            code = item->second->base_language_code;
        }
    }
    return true;
}

bool valid_language_pack(const LanguagePack& pack) {
    return pack_size(pack).has_value();
}

bool valid_language_difference(const LanguagePackDifference& difference) {
    const auto size = pack_size({difference.language, difference.strings});
    if (!size || !difference.from_version || difference.from_version > difference.language.version
            || difference.deleted.size() > max_language_strings
            || (difference.full && !difference.deleted.empty())
            || (!difference.full && difference.from_version == difference.language.version
                && (!difference.strings.empty() || !difference.deleted.empty()))) {
        return false;
    }
    auto total = *size;
    std::set<std::string> deleted;
    for (const auto& key : difference.deleted) {
        if (!valid_key(key) || difference.strings.contains(key) || !deleted.insert(key).second
                || key.size() > max_language_catalog_bytes - total) {
            return false;
        }
        total += key.size();
    }
    return true;
}

std::optional<LanguagePack> apply_language_difference(
        const LanguagePack& previous, const LanguagePackDifference& difference) {
    if (!valid_language_pack(previous) || !valid_language_difference(difference)
            || previous.language.language_code != difference.language.language_code
            || previous.language.version != difference.from_version) {
        return {};
    }
    LanguagePack next{difference.language, difference.full ? difference.strings : previous.strings};
    if (!difference.full) {
        auto expected = previous.language;
        expected.version = difference.language.version;
        if (expected != difference.language) {
            return {};
        }
        for (const auto& key : difference.deleted) {
            if (!next.strings.erase(key)) {
                return {};
            }
        }
        for (const auto& [key, value] : difference.strings) {
            next.strings.insert_or_assign(key, value);
        }
    }
    if (!valid_language_pack(next)
            || (next.language.version == previous.language.version && next != previous)) {
        return {};
    }
    return next;
}

bool LanguagePackSet::apply_full(const std::vector<LanguagePack>& packs, const std::string& selected) {
    if (packs.size() > max_languages || !valid_language_code(selected)) {
        return false;
    }
    std::map<std::string, LanguagePack> next;
    std::vector<LanguageDescriptor> languages;
    std::size_t total = 0;
    for (const auto& pack : packs) {
        const auto size = pack_size(pack);
        if (!size || *size > max_language_catalog_bytes - total) {
            return false;
        }
        total += *size;
        const auto old = packs_.find(pack.language.language_code);
        if (old != packs_.end() && (pack.language.version < old->second.language.version
                || (pack.language.version == old->second.language.version && pack != old->second))) {
            return false;
        }
        if (!next.emplace(pack.language.language_code, pack).second) {
            return false;
        }
        languages.push_back(pack.language);
    }
    if (!next.contains(selected) || !valid_language_directory(languages)) {
        return false;
    }
    auto next_selected = selected;
    packs_.swap(next);
    selected_.swap(next_selected);
    return true;
}

void LanguagePackSet::reset() noexcept {
    packs_.clear();
    selected_.clear();
}

std::string LanguagePackSet::language_code() const {
    return selected_.empty() ? "en" : selected_;
}

std::optional<std::string> LanguagePackSet::lookup(std::string_view key) const {
    const std::string name(key);
    const auto* code = &selected_;
    while (!code->empty()) {
        const auto pack = packs_.find(*code);
        if (pack == packs_.end()) {
            return {};
        }
        const auto value = pack->second.strings.find(name);
        if (value != pack->second.strings.end()) {
            return value->second;
        }
        code = &pack->second.language.base_language_code;
    }
    return {};
}

std::optional<std::string> LanguagePackSet::format_plural(std::string_view key, std::uint64_t count,
        const std::array<std::string_view, 6>& originals,
        const std::map<std::string, std::string>& arguments) const {
    if (!valid_key(key) || key.find('#') != std::string_view::npos) {
        return {};
    }
    std::set<std::string> allowed;
    for (const auto original : originals) {
        std::set<std::string> tags;
        if (!read_tags(original, tags)) {
            return {};
        }
        allowed.insert(tags.begin(), tags.end());
    }
    static constexpr std::array<std::string_view, 6> categories{"zero", "one", "two", "few", "many", "other"};
    const auto name = [&key](std::string_view category) { return std::string(key) + '#' + std::string(category); };
    bool translated = false;
    for (auto code = selected_; !code.empty() && !translated;) {
        const auto& pack = packs_.at(code);
        for (const auto category : categories) {
            const auto value = pack.strings.find(name(category));
            if (value != pack.strings.end() && format_allowed(value->second, allowed, arguments)) {
                translated = true;
                break;
            }
        }
        code = pack.language.base_language_code;
    }
    const auto category = integer_plural_category(translated ? packs_.at(selected_).language.plural_code : "en", count);
    for (auto code = selected_; !code.empty();) {
        const auto& pack = packs_.at(code);
        const auto value = pack.strings.find(name(category));
        if (value != pack.strings.end()) {
            if (auto formatted = format_allowed(value->second, allowed, arguments)) {
                return formatted;
            }
        }
        code = pack.language.base_language_code;
    }
    // Flat service packs retain per-form fallback; they are not MTProto grouped plural records.
    return format_allowed(originals[count == 1 ? 1 : 5], allowed, arguments);
}

} // namespace telegram_like::client::localization
