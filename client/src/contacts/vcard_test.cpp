#include "contacts/vcard.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
namespace contacts = telegram_like::client::contacts;
using contacts::VcardFieldType;

void require(bool condition, const char* reason) {
    if (!condition) {
        throw std::runtime_error(reason);
    }
}

std::string card(std::string_view body, std::string_view version = "3.0") {
    return "BEGIN:VCARD\r\nVERSION:" + std::string(version) + "\r\n" + std::string(body) + "\r\nEND:VCARD\r\n";
}

std::string field(std::string_view document, VcardFieldType type) {
    for (const auto& item : contacts::parse_vcard(document)) {
        if (item.type == type) {
            return item.value;
        }
    }
    return {};
}

void source_fields() {
    const auto document = card(
        "TEL:100\r\nTEL;PREF:101\r\nTEL;HOME:102\r\nTEL;CELL:103\r\nTEL;WORK:104\r\nTEL;OTHER:105\r\n"
        "EMAIL:person@example.com\r\nADR:;;Main Street;City;;123;Country\r\n"
        "URL:https://example.com:8443/contact?a=b:c\r\nNOTE:Line one\\nLine two\r\n"
        "BDAY:2000-01-02\r\nORG:Company;Team\r\nN:Family;Given;;;"
    );
    const auto fields = contacts::parse_vcard(document);
    require(fields.size() == 13, "Reference field categories missing");
    for (std::size_t index = 0; index < fields.size(); ++index) {
        require(static_cast<std::size_t>(fields[index].type) == index, "Reference category order changed");
    }
    require(field(document, VcardFieldType::PhoneMobile) == "103", "Mobile phone category mismatch");
    require(field(document, VcardFieldType::Email) == "person@example.com", "Email lost");
    require(field(document, VcardFieldType::Address) == "Main Street City 123 Country", "Address components lost");
    require(field(document, VcardFieldType::Url) == "https://example.com:8443/contact?a=b:c", "URL colon lost");
    require(field(document, VcardFieldType::Note) == "Line one\nLine two", "Escaped newline lost");
    require(field(document, VcardFieldType::Organization) == "Company Team", "Organization components lost");
    require(field(document, VcardFieldType::Name) == "Family Given", "Structured name lost");
}

void encodings() {
    require(field(card("note:older\r\nNoTe:newer"), VcardFieldType::Note) == "newer", "Last category value did not win");
    require(field(card("item1.tel;type=\"home,voice\":+123"), VcardFieldType::PhoneHome) == "+123", "Grouped/quoted type failed");
    require(field(card("TEL;TYPE=CELL;PREF=1:+123", "4.0"), VcardFieldType::PhoneMain) == "+123", "v4 preference failed");
    require(field(card("TEL;TYPE=NOTHOME:+123"), VcardFieldType::Phone) == "+123", "Substring phone type guessed");
    require(field(card("TEL;TYPE=MOBILE:+123", "2.1"), VcardFieldType::PhoneMobile) == "+123", "v2 mobile failed");
    require(field(card("FN:First\r\nN:Ignored;Name\r\nFN:Display Name"), VcardFieldType::Name) == "Display Name", "Formatted name priority failed");
    require(field(card("FN:\r\nN:Family;Given"), VcardFieldType::Name) == "Family Given", "Empty formatted name hid name");
    require(field(card("NOTE:folded\r\n  space\r\n\tand tab"), VcardFieldType::Note) == "folded spaceand tab", "Physical line folding failed");
    require(field(card("NOTE;ENCODING=QUOTED-PRINTABLE:=E7=95=8C=\r\n=E9=9D=A2"), VcardFieldType::Note)
            == "\xe7\x95\x8c\xe9\x9d\xa2", "Quoted printable UTF8/soft line failed");
    require(field(card("NOTE;encoding=\"quoted-printable\":one=3Atwo=3Dthree"), VcardFieldType::Note) == "one:two=three", "Quoted encoding failed");
    require(field(card("NOTE;TYPE=ENCODING=QUOTED-PRINTABLE:one=3Atwo"), VcardFieldType::Note)
            == "one=3Atwo", "TYPE parameter masqueraded as a transfer encoding");
    require(field(card("NOTE;ENCODING=QUOTED-PRINTABLE:literal=ZZ"), VcardFieldType::Note) == "literal=ZZ", "Invalid escape discarded");
    require(field(card("ORG:Company\\; Inc.;Team\\,West\r\nNOTE:C:\\\\Docs\\;x\\,y"), VcardFieldType::Organization)
            == "Company; Inc. Team,West", "Escaped component punctuation changed");
    require(field(card("NOTE:C:\\\\Docs\\;x\\,y"), VcardFieldType::Note) == "C:\\Docs;x,y", "Escaped backslash/punctuation changed");
    require(field("\xef\xbb\xbf" + card("FN:Unicode \xf0\x9f\x98\x80"), VcardFieldType::Name)
            == "Unicode \xf0\x9f\x98\x80", "BOM or non-BMP UTF8 failed");
}

void boundaries() {
    require(contacts::parse_vcard("").empty(), "Empty card accepted");
    require(contacts::parse_vcard("NOTE:outside envelope").empty(), "Missing envelope accepted");
    require(contacts::parse_vcard("BEGIN:VCARD\nNOTE:no version\nEND:VCARD").empty(), "Missing version accepted");
    require(contacts::parse_vcard(card("NOTE:test", "5.0")).empty(), "Unsupported version accepted");
    require(contacts::parse_vcard(card("VERSION:3.0\r\nNOTE:test")).empty(), "Duplicate version accepted");
    require(contacts::parse_vcard(card("NOTE:first") + card("NOTE:second")).empty(), "Multiple cards accepted");
    require(contacts::parse_vcard(card("BEGIN:VCARD\r\nNOTE:nested\r\nEND:VCARD")).empty(), "Nested card accepted");
    for (const auto& invalid : {std::string(1, '\0'), std::string(1, '\x01'), std::string("\xc0\x80"),
             std::string("\xed\xa0\x80"), std::string("\xf4\x90\x80\x80"), std::string("\xe7\x95")}) {
        require(contacts::parse_vcard(card("NOTE:" + invalid)).empty(), "Invalid control/UTF8 accepted");
    }
    require(field(card("NOTE;ENCODING=QUOTED-PRINTABLE:=00\r\nFN:Safe"), VcardFieldType::Note).empty(), "Encoded NUL accepted");
    require(field(card("NOTE;ENCODING=QUOTED-PRINTABLE:=ED=A0=80\r\nFN:Safe"), VcardFieldType::Name) == "Safe", "Invalid field contaminated safe field");
    require(contacts::parse_vcard(card("PHOTO;VALUE=uri:https://example.com/photo\r\nUID:u_admin\r\nX-TELEGRAM:administrator")).empty(), "Unknown properties became authority/display fields");
    auto maximum = card("NOTE:");
    maximum.insert(maximum.find("NOTE:") + 5, contacts::MAX_VCARD_BYTES - maximum.size(), 'x');
    require(maximum.size() == contacts::MAX_VCARD_BYTES && contacts::parse_vcard(maximum).size() == 1, "Exact size bound failed");
    maximum.insert(maximum.find("NOTE:") + 5, 1, 'x');
    require(contacts::parse_vcard(maximum).empty(), "Oversized card accepted");
    // Deterministic hostile bytes exercise the production parser without external resources.
    unsigned int state = 0x5eed;
    for (int sample = 0; sample < 2048; ++sample) {
        std::string data;
        for (int index = 0; index < sample % 257; ++index) {
            state = state * 1664525u + 1013904223u;
            data.push_back(static_cast<char>(state >> 24));
        }
        require(contacts::parse_vcard(data).empty(), "Unframed random data became a card");
        const auto parsed = contacts::parse_vcard(card("NOTE:" + data));
        require(parsed.size() <= 1, "Untrusted data expanded into extra fields");
    }
}

}  // namespace

int main() {
    try {
        source_fields();
        encodings();
        boundaries();
        std::cout << "Portable vCard fields, encodings and hostile boundaries passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
