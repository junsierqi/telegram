#include "app_desktop/desktop_rich_text.h"

#include <QHash>
#include <QRegularExpression>
#include <QTextDocumentFragment>
#include <QUrl>
#include <algorithm>
#include <array>
#include <vector>

namespace telegram_like::client::app_desktop {

// Source: Desktop App Toolkit;legal/copyright: https://github.com/desktop-app/legal/blob/master/LEGAL
// Adapted from pinned lib_ui caaa3f1 / lib_base42a0e5d ordinary input HTML parser.
// Export,table/Instant View UI and external resource loading are not enabled.
namespace native_rich_html {
using namespace Qt::StringLiterals;
struct TextWithTags {struct Tag {int offset=0,length=0;QString id;};using Tags=QVector<Tag>;QString text;Tags tags;};
enum class HtmlTableAlignment : uchar {Default,Left,Center,Right};
struct Tags {
static const QString kTagBold;
static const QString kTagItalic;
static const QString kTagUnderline;
static const QString kTagStrikeOut;
static const QString kTagCode;
static const QString kTagPre;
static const QString kTagSpoiler;
static const QString kTagBlockquote;
static const QString kTagBlockquoteCollapsed;
static const QString kTagIvMarked;
static const QString kTagIvSubscript;
static const QString kTagIvSuperscript;
static const QString kTagIvMath;
static const QString kCustomEmojiTagStart;
static const QString kCustomDateTagStart;
static bool IsValidMarkdownLink(QStringView text) {return (text.contains('.') || text.contains(':')) && !text.startsWith(kCustomEmojiTagStart) && !text.startsWith(kCustomDateTagStart);}
};
const QString Tags::kTagBold = u"**"_s;
const QString Tags::kTagItalic = u"__"_s;
const QString Tags::kTagUnderline = u"^^"_s;
const QString Tags::kTagStrikeOut = u"~~"_s;
const QString Tags::kTagCode = u"`"_s;
const QString Tags::kTagPre = u"```"_s;
const QString Tags::kTagSpoiler = u"||"_s;
const QString Tags::kTagBlockquote = u">"_s;
const QString Tags::kTagBlockquoteCollapsed = u">^"_s;
const QString Tags::kTagIvMarked = u"iv-marked"_s;
const QString Tags::kTagIvSubscript = u"iv-subscript"_s;
const QString Tags::kTagIvSuperscript = u"iv-superscript"_s;
const QString Tags::kTagIvMath = u"iv-math"_s;
const QString Tags::kCustomEmojiTagStart = u"custom-emoji://"_s;
const QString Tags::kCustomDateTagStart = u"custom-date://"_s;

namespace qthelp {
QRegularExpression RegExpProtocol() {return QRegularExpression("^([a-zA-Z]+)://");}
bool IsGoodProtocol(const QString& protocol) {for(const auto& value:{"http","https","tg","ton","tonsite"}) if(!protocol.compare(QLatin1String(value),Qt::CaseInsensitive)) return true;return false;}
}
namespace TextUtilities {
constexpr auto kTagSeparator='\\';
bool IsMentionLink(QStringView tag) {return tag.startsWith(u"mention://");}
bool IsSeparateTag(QStringView tag) {return tag==Tags::kTagCode || tag==Tags::kTagPre;}
QString JoinTag(const QList<QStringView> &list) {
	if (list.isEmpty()) {
		return QString();
	}
	auto length = (list.size() - 1);
	for (const auto &entry : list) {
		length += entry.size();
	}
	const auto quote = [](QStringView tag) {
		return (tag == Tags::kTagBlockquote)
			|| (tag == Tags::kTagBlockquoteCollapsed);
	};
	auto result = QString();
	result.reserve(length);
	result.append(list.front());
	auto onlyQuotes = quote(list.front());
	for (auto i = 1, count = int(list.size()); i != count; ++i) {
		const auto tag = list[i];
		if (!IsSeparateTag(tag)
			|| (onlyQuotes && tag == Tags::kTagCode)) {
			result.append(kTagSeparator).append(tag);
		}
		onlyQuotes = onlyQuotes && quote(tag);
	}
	return result;
}

QList<QStringView> SplitTags(QStringView tag) {
	return tag.split(kTagSeparator);
}

QString TagWithRemoved(const QString &tag, const QString &removed) {
	if (tag == removed) {
		return QString();
	}
	auto list = SplitTags(tag);
	list.erase(std::remove(list.begin(),list.end(),QStringView(removed)), list.end());
	return JoinTag(list);
}

QString TagWithAdded(const QString &tag, const QString &added) {
	if (tag.isEmpty() || tag == added) {
		return added;
	}
	auto list = SplitTags(tag);
	const auto ref = QStringView(added);
	if (list.contains(ref)) {
		return tag;
	}
	list.push_back(ref);
	std::sort(list.begin(), list.end());
	return JoinTag(list);
}

TextWithTags::Tags SimplifyTags(TextWithTags::Tags tags) {
	for (auto i = tags.begin(); i != tags.end();) {
		const auto j = i + 1;
		if (j == tags.end()) {
			break;
		} else if (j->offset > i->offset + i->length) {
			++i;
			continue;
		}
		auto il = SplitTags(i->id);
		std::sort(il.begin(), il.end());
		auto jl = SplitTags(j->id);
		std::sort(jl.begin(), jl.end());
		if (JoinTag(il) == JoinTag(jl)) {
			i->length = j->offset + j->length - i->offset;
			i = tags.erase(j) - 1;
		} else {
			++i;
		}
	}
	return tags;
}


}
struct UrlClickHandler {
static bool IsEmail(const QString& url) {const auto at=url.indexOf('@'),slash=url.indexOf('/');return at>0 && (slash<0 || slash>at);}
static QString EncodeForOpening(const QString& originalUrl);
};
QString UrlClickHandler::EncodeForOpening(const QString &originalUrl) {
	if (IsEmail(originalUrl)) {
		return originalUrl;
	}

	static const auto TonExp = QRegularExpression(u"^[^/@:]+\\.ton($|/)"_s);
	if (TonExp.match(originalUrl.toLower()).hasMatch()) {
		return u"tonsite://"_s + originalUrl;
	}

	const auto u = QUrl(originalUrl);
	const auto good = QUrl(u.isValid() ? u.toEncoded() : QString());
	const auto result = good.isValid()
		? QString::fromUtf8(good.toEncoded())
		: originalUrl;

	static const auto RegExp = QRegularExpression(u"^[a-zA-Z]+:"_s);

	if (!result.isEmpty()
		&& !RegExp.match(result).hasMatch()) {
		// No protocol.
		return u"https://"_s + result;
	}
	return result;
}

const auto& kTagBlockquote=Tags::kTagBlockquote;
const auto& kTagBlockquoteCollapsed=Tags::kTagBlockquoteCollapsed;
constexpr auto kMinimalBoldFontWeight = 600;
constexpr auto kCellSourceLengthFactor = 16;

enum class HtmlTag {
	Pre,
	Code,
	Blockquote,
	Link,
	Bold,
	Italic,
	Underline,
	StrikeOut,
	Spoiler,
	Subscript,
	Superscript,
	Marked,
	IvMath,
};

using NamedEntityCache = QHash<QString, std::optional<QString>>;

struct HtmlAttribute {
	QString name;
	QString value;
	bool hasValue = false;
};

struct ActiveTags {
	int pre = 0;
	int code = 0;
	int blockquote = 0;
	int bold = 0;
	int italic = 0;
	int underline = 0;
	int strikeOut = 0;
	int spoiler = 0;
	int subscript = 0;
	int superscript = 0;
	int marked = 0;
	int ivMath = 0;
	std::vector<QString> links;
};

struct OpenAnchor {
	QString href;
	int visibleOffset = -1;
};

struct StyleDelta {
	bool bold = false;
	bool italic = false;
	bool underline = false;
	bool strikeOut = false;
	bool spoiler = false;
	bool subscript = false;
	bool superscript = false;
	bool marked = false;
	bool notBold = false;
	bool notItalic = false;
	bool notUnderline = false;
	bool notStrikeOut = false;

	[[nodiscard]] bool empty() const {
		return !bold
			&& !italic
			&& !underline
			&& !strikeOut
			&& !spoiler
			&& !subscript
			&& !superscript
			&& !marked
			&& !notBold
			&& !notItalic
			&& !notUnderline
			&& !notStrikeOut;
	}
};

struct StyleRule {
	StyleDelta delta;
	HtmlTableAlignment alignment = HtmlTableAlignment::Default;

	[[nodiscard]] bool empty() const {
		return delta.empty()
			&& (alignment == HtmlTableAlignment::Default);
	}
};

using StyleClasses = QHash<QString, StyleRule>;

struct OpenElement {
	QString name;
	StyleDelta delta;
};

struct OpenElements {
	std::vector<OpenElement> list;
	QHash<QString, int> counts;

	[[nodiscard]] bool empty() const {
		return list.empty();
	}
	[[nodiscard]] int lastIndexOf(const QString &name) const {
		if (counts.value(name) <= 0) {
			return -1;
		}
		for (auto i = int(list.size()); i != 0; --i) {
			if (list[i - 1].name == name) {
				return i - 1;
			}
		}
		return -1;
	}
	void push(const QString &name, const StyleDelta &delta = StyleDelta()) {
		++counts[name];
		list.push_back({ name, delta });
	}
	void eraseFrom(int index) {
		for (auto i = int(list.size()); i != index; --i) {
			const auto j = counts.find(list[i - 1].name);
			if ((j != counts.end()) && (--j.value() <= 0)) {
				counts.erase(j);
			}
		}
		list.erase(list.begin() + index, list.end());
	}
};

struct ParseState {
	TextWithTags result;
	TextWithTags::Tags tags;
	ActiveTags active;
	std::vector<OpenAnchor> openAnchors;
	OpenElements styledElements;
	const StyleClasses *classes = nullptr;
	NamedEntityCache entityCache;
	OpenElements hidden;
	int trailingStructuralNewlines = 0;
	bool pendingWhitespace = false;
	QString pendingWhitespaceTagId;
	bool removedRedundantLinks = false;
	bool richFormatting = false;
};

[[nodiscard]] bool IsTagNameStartChar(QChar ch) {
	return ch.isLetter();
}

[[nodiscard]] bool IsTagNameChar(QChar ch) {
	return ch.isLetterOrNumber() || (ch == '-');
}

[[nodiscard]] bool IsAttributeNameStartChar(QChar ch) {
	return (ch.isLetterOrNumber()
		|| ch == '-'
		|| ch == '_'
		|| ch == ':');
}

[[nodiscard]] bool IsAttributeNameChar(QChar ch) {
	return IsAttributeNameStartChar(ch);
}

[[nodiscard]] int FindSequence(
		QStringView text,
		int from,
		const QString &needle) {
	const auto size = text.size();
	const auto needleSize = needle.size();
	if (!needleSize || needleSize > size) {
		return -1;
	}
	for (auto i = from; i + needleSize <= size; ++i) {
		auto matches = true;
		for (auto j = 0; j != needleSize; ++j) {
			if (text[i + j] != needle[j]) {
				matches = false;
				break;
			}
		}
		if (matches) {
			return i;
		}
	}
	return -1;
}

[[nodiscard]] bool HasSequence(
		QStringView text,
		int from,
		const QString &needle) {
	const auto size = text.size();
	const auto needleSize = needle.size();
	if (from < 0 || needleSize > size - from) {
		return false;
	}
	for (auto i = 0; i != needleSize; ++i) {
		if (text[from + i] != needle[i]) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] int FindTagEnd(QStringView html, int from) {
	auto quote = QChar();
	for (auto i = from, size = int(html.size()); i != size; ++i) {
		const auto ch = html[i];
		if (!quote.isNull()) {
			if (ch == quote) {
				quote = QChar();
			}
		} else if (ch == '\'' || ch == '"') {
			quote = ch;
		} else if (ch == '>') {
			return i;
		}
	}
	return -1;
}

[[nodiscard]] bool IsSelfClosing(QStringView html, int from, int till) {
	for (auto i = till - 1; i > from; --i) {
		const auto ch = html[i];
		if (ch.isSpace()) {
			continue;
		}
		return (ch == '/');
	}
	return false;
}

[[nodiscard]] QString ReadTagName(
		QStringView html,
		int from,
		int till,
		int *nameEnd) {
	while (from != till && html[from].isSpace()) {
		++from;
	}
	if (from == till || !IsTagNameStartChar(html[from])) {
		*nameEnd = from;
		return QString();
	}
	const auto start = from;
	while (from != till && IsTagNameChar(html[from])) {
		++from;
	}
	*nameEnd = from;
	return html.mid(start, from - start).toString().toLower();
}

[[nodiscard]] std::optional<QString> DecodeNumericEntity(QStringView entity) {
	if (entity.isEmpty() || entity[0] != '#') {
		return std::nullopt;
	}
	auto number = entity.mid(1);
	auto base = 10;
	if (!number.isEmpty() && (number[0] == 'x' || number[0] == 'X')) {
		number = number.mid(1);
		base = 16;
	}
	auto ok = false;
	const auto code = number.toString().toUInt(&ok, base);
	if (!ok
		|| !code
		|| code > 0x10FFFF
		|| (code >= 0xD800 && code <= 0xDFFF)) {
		return std::nullopt;
	}
	const auto codepoint = char32_t(code);
	return QString::fromUcs4(&codepoint, 1);
}

[[nodiscard]] std::optional<QString> DecodeCommonNamedEntity(
		QStringView entity) {
	if (entity == u"amp"_s) {
		return u"&"_s;
	} else if (entity == u"lt"_s) {
		return u"<"_s;
	} else if (entity == u"gt"_s) {
		return u">"_s;
	} else if (entity == u"quot"_s) {
		return u"\""_s;
	} else if (entity == u"apos"_s) {
		return u"'"_s;
	} else if (entity == u"nbsp"_s) {
		return QString(QChar(0x00A0));
	} else if (entity == u"ndash"_s) {
		return u"\u2013"_s;
	} else if (entity == u"mdash"_s) {
		return u"\u2014"_s;
	} else if (entity == u"hellip"_s) {
		return u"\u2026"_s;
	} else if (entity == u"lsquo"_s) {
		return u"\u2018"_s;
	} else if (entity == u"rsquo"_s) {
		return u"\u2019"_s;
	} else if (entity == u"ldquo"_s) {
		return u"\u201C"_s;
	} else if (entity == u"rdquo"_s) {
		return u"\u201D"_s;
	} else if (entity == u"copy"_s) {
		return u"\u00A9"_s;
	} else if (entity == u"reg"_s) {
		return u"\u00AE"_s;
	} else if (entity == u"trade"_s) {
		return u"\u2122"_s;
	} else if (entity == u"bull"_s) {
		return u"\u2022"_s;
	}
	return std::nullopt;
}

[[nodiscard]] std::optional<QString> DecodeNamedEntity(
		QStringView entity,
		NamedEntityCache &cache) {
	if (const auto common = DecodeCommonNamedEntity(entity)) {
		return common;
	}
	const auto key = entity.toString();
	const auto cached = cache.constFind(key);
	if (cached != cache.cend()) {
		return cached.value();
	}
	const auto source = u"&"_s
		+ key
		+ u";"_s;
	const auto decoded
		= QTextDocumentFragment::fromHtml(source).toPlainText();
	const auto result = (decoded.isEmpty() || decoded == source)
		? std::optional<QString>()
		: std::make_optional(decoded);
	cache.insert(key, result);
	return result;
}

[[nodiscard]] QString DecodeEntities(
		QStringView text,
		NamedEntityCache &cache) {
	auto result = QString();
	result.reserve(text.size());
	for (auto i = 0, size = int(text.size()); i != size;) {
		if (text[i] != '&') {
			result.append(text[i++]);
			continue;
		}
		auto semicolon = i + 1;
		while (semicolon != size
			&& semicolon - i <= 32
			&& text[semicolon] != ';') {
			++semicolon;
		}
		if (semicolon == size || text[semicolon] != ';') {
			result.append(text[i++]);
			continue;
		}
		const auto entity = text.mid(i + 1, semicolon - i - 1);
		const auto decoded = DecodeNumericEntity(entity);
		auto named = std::optional<QString>();
		if (!decoded) {
			named = DecodeNamedEntity(entity, cache);
		}
		if (decoded) {
			result.append(*decoded);
			i = semicolon + 1;
		} else if (named) {
			result.append(*named);
			i = semicolon + 1;
		} else {
			result.append(text.mid(i, semicolon - i + 1).toString());
			i = semicolon + 1;
		}
	}
	return result;
}

[[nodiscard]] std::vector<HtmlAttribute> ReadAttributes(
		QStringView html,
		int from,
		int till,
		NamedEntityCache &cache) {
	while (from != till && html[till - 1].isSpace()) {
		--till;
	}
	if (from != till && html[till - 1] == '/') {
		--till;
	}
	auto result = std::vector<HtmlAttribute>();
	while (from != till) {
		while (from != till && html[from].isSpace()) {
			++from;
		}
		if (from == till) {
			break;
		}
		if (!IsAttributeNameStartChar(html[from])) {
			++from;
			continue;
		}
		const auto nameStart = from;
		do {
			++from;
		} while (from != till && IsAttributeNameChar(html[from]));

		auto attribute = HtmlAttribute();
		attribute.name
			= html.mid(nameStart, from - nameStart).toString().toLower();
		while (from != till && html[from].isSpace()) {
			++from;
		}
		if (from == till || html[from] != '=') {
			result.push_back(std::move(attribute));
			continue;
		}
		attribute.hasValue = true;
		++from;
		while (from != till && html[from].isSpace()) {
			++from;
		}
		if (from != till && (html[from] == '"' || html[from] == '\'')) {
			const auto quote = html[from++];
			const auto valueStart = from;
			while (from != till && html[from] != quote) {
				++from;
			}
			attribute.value = DecodeEntities(
				html.mid(valueStart, from - valueStart),
				cache);
			if (from != till) {
				++from;
			}
		} else {
			const auto valueStart = from;
			while (from != till && !html[from].isSpace()) {
				++from;
			}
			attribute.value = DecodeEntities(
				html.mid(valueStart, from - valueStart),
				cache);
		}
		result.push_back(std::move(attribute));
	}
	return result;
}

[[nodiscard]] std::optional<QString> AttributeValue(
		const std::vector<HtmlAttribute> &attributes,
		QStringView name) {
	for (const auto &attribute : attributes) {
		if (attribute.name == name && attribute.hasValue) {
			return attribute.value;
		}
	}
	return std::nullopt;
}

[[nodiscard]] bool HasAttribute(
		const std::vector<HtmlAttribute> &attributes,
		QStringView name) {
	return std::any_of(
		attributes.begin(),
		attributes.end(),
		[=](const auto &attribute) {
			return attribute.name == name;
		});
}

[[nodiscard]] bool HasClass(
		const std::vector<HtmlAttribute> &attributes,
		const QString &name) {
	const auto value = AttributeValue(attributes, u"class"_s);
	if (!value) {
		return false;
	}
	const auto list = value->split(QChar(' '), Qt::SkipEmptyParts);
	for (const auto &entry : list) {
		if (entry == name) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] QString NormalizedStyleValue(QStringView value) {
	auto result = QString();
	result.reserve(value.size());
	for (const auto ch : value) {
		if (!ch.isSpace()) {
			result.append(ch.toLower());
		}
	}
	return result;
}

[[nodiscard]] bool IsHiddenByAttributes(
		const std::vector<HtmlAttribute> &attributes) {
	if (HasAttribute(attributes, u"hidden"_s)) {
		return true;
	}
	if (const auto value = AttributeValue(attributes, u"aria-hidden"_s)) {
		if (value->trimmed().toLower() == u"true"_s) {
			return true;
		}
	}
	if (const auto value = AttributeValue(attributes, u"style"_s)) {
		const auto normalized = NormalizedStyleValue(*value);
		return (normalized.contains(u"display:none"_s)
			|| normalized.contains(u"visibility:hidden"_s));
	}
	return false;
}

[[nodiscard]] QString ValidatedHref(
		const std::vector<HtmlAttribute> &attributes,
		bool allowAnchorLinks) {
	const auto value = AttributeValue(attributes, u"href"_s);
	if (!value) {
		return QString();
	}
	const auto href = value->trimmed();
	if (allowAnchorLinks && href.size() > 1 && href[0] == '#') {
		return href;
	}
	if (!Tags::IsValidMarkdownLink(href)
		|| TextUtilities::IsMentionLink(href)) {
		return QString();
	}
	const auto protocolMatch = qthelp::RegExpProtocol().match(href);
	if (!protocolMatch.hasMatch()
		|| !qthelp::IsGoodProtocol(protocolMatch.captured(1))) {
		return QString();
	}
	return href;
}

[[nodiscard]] QString NormalizeNewlines(QString text) {
	text.replace(u"\r\n"_s, u"\n"_s);
	text.replace('\r', '\n');
	return text;
}

[[nodiscard]] bool IsPreActive(const ActiveTags &active) {
	return (active.pre > 0);
}

[[nodiscard]] bool IsCollapsibleSpace(QChar ch) {
	return (ch == ' '
		|| ch == '\t'
		|| ch == '\n'
		|| ch == '\r'
		|| ch == '\f');
}

[[nodiscard]] QString ActiveTagId(const ActiveTags &active) {
	if (active.pre > 0) {
		return Tags::kTagPre;
	}
	if (active.code > 0) {
		return (active.blockquote > 0)
			? TextUtilities::TagWithAdded(
				Tags::kTagBlockquote,
				Tags::kTagCode)
			: Tags::kTagCode;
	}
	auto tags = QList<QStringView>();
	if (active.blockquote > 0) {
		tags.push_back(Tags::kTagBlockquote);
	}
	for (auto i = active.links.crbegin(); i != active.links.crend(); ++i) {
		if (!i->isEmpty()) {
			tags.push_back(QStringView(*i));
			break;
		}
	}
	if (active.bold > 0) {
		tags.push_back(Tags::kTagBold);
	}
	if (active.italic > 0) {
		tags.push_back(Tags::kTagItalic);
	}
	if (active.underline > 0) {
		tags.push_back(Tags::kTagUnderline);
	}
	if (active.strikeOut > 0) {
		tags.push_back(Tags::kTagStrikeOut);
	}
	if (active.spoiler > 0) {
		tags.push_back(Tags::kTagSpoiler);
	}
	if (active.subscript > 0) {
		tags.push_back(Tags::kTagIvSubscript);
	}
	if (active.superscript > 0) {
		tags.push_back(Tags::kTagIvSuperscript);
	}
	if (active.marked > 0) {
		tags.push_back(Tags::kTagIvMarked);
	}
	if (active.ivMath > 0) {
		tags.push_back(Tags::kTagIvMath);
	}
	return TextUtilities::JoinTag(tags);
}

[[nodiscard]] TextWithTags::Tags SimplifyParserTags(TextWithTags::Tags tags) {
	auto result = TextWithTags::Tags();
	result.reserve(tags.size());
	for (const auto &tag : tags) {
		if (!result.isEmpty()
			&& result.back().offset + result.back().length == tag.offset
			&& result.back().id == tag.id) {
			result.back().length += tag.length;
		} else {
			result.push_back(tag);
		}
	}
	return result;
}

[[nodiscard]] bool TagIdContains(QStringView tagId, QStringView value) {
	return !value.isEmpty()
		&& TextUtilities::SplitTags(tagId).contains(value);
}

void RememberAnchorVisibleOffset(ParseState &state, const QString &tagId) {
	if (state.openAnchors.empty()) {
		return;
	}
	auto &anchor = state.openAnchors.back();
	if (anchor.visibleOffset < 0 && TagIdContains(tagId, anchor.href)) {
		anchor.visibleOffset = state.result.text.size();
	}
}

void RemoveRedundantAnchorLink(ParseState &state, const OpenAnchor &anchor) {
	if (anchor.href.isEmpty() || anchor.visibleOffset < 0) {
		return;
	}
	const auto offset = anchor.visibleOffset;
	const auto till = state.result.text.size();
	if (till <= offset) {
		return;
	}
	const auto visible
		= QStringView(state.result.text).mid(offset, till - offset);
	if (anchor.href
		!= UrlClickHandler::EncodeForOpening(visible.toString())) {
		return;
	}
	auto removed = false;
	for (auto i = state.tags.begin(); i != state.tags.end();) {
		const auto tagTill = i->offset + i->length;
		if (i->offset < offset || tagTill > till) {
			++i;
			continue;
		}
		const auto updated
			= TextUtilities::TagWithRemoved(i->id, anchor.href);
		if (updated == i->id) {
			++i;
			continue;
		}
		removed = true;
		if (updated.isEmpty()) {
			i = state.tags.erase(i);
		} else {
			i->id = updated;
			++i;
		}
	}
	if (state.pendingWhitespace
		&& TagIdContains(state.pendingWhitespaceTagId, anchor.href)) {
		const auto updated = TextUtilities::TagWithRemoved(
			state.pendingWhitespaceTagId,
			anchor.href);
		if (updated != state.pendingWhitespaceTagId) {
			state.pendingWhitespaceTagId = updated;
			removed = true;
		}
	}
	if (removed) {
		state.removedRedundantLinks = true;
	}
}

void AppendTaggedText(
		ParseState &state,
		QStringView text,
		const QString &tagId) {
	if (text.isEmpty()) {
		return;
	}
	RememberAnchorVisibleOffset(state, tagId);
	const auto offset = int(state.result.text.size());
	state.result.text.append(text);
	if (!tagId.isEmpty()) {
		state.tags.push_back({ offset, int(text.size()), tagId });
	}
	state.trailingStructuralNewlines = 0;
}

void ClearPendingWhitespace(ParseState &state) {
	state.pendingWhitespace = false;
	state.pendingWhitespaceTagId.clear();
}

void AddPendingWhitespace(ParseState &state, const QString &tagId) {
	if (state.result.text.isEmpty()
		|| state.result.text.back() == '\n') {
		return;
	}
	state.pendingWhitespace = true;
	state.pendingWhitespaceTagId = tagId;
}

void FlushPendingWhitespace(ParseState &state) {
	if (!state.pendingWhitespace) {
		return;
	}
	if (!state.result.text.isEmpty()
		&& state.result.text.back() != '\n') {
		const auto space = QString(QChar(' '));
		AppendTaggedText(
			state,
			space,
			state.pendingWhitespaceTagId);
	}
	ClearPendingWhitespace(state);
}

void AppendText(ParseState &state, QString text) {
	text = NormalizeNewlines(std::move(text));
	if (text.isEmpty()) {
		return;
	}
	const auto tagId = ActiveTagId(state.active);
	if (IsPreActive(state.active)) {
		ClearPendingWhitespace(state);
		AppendTaggedText(state, text, tagId);
		return;
	}
	auto start = 0;
	for (auto i = 0, size = int(text.size()); i != size;) {
		if (!IsCollapsibleSpace(text[i])) {
			++i;
			continue;
		}
		if (start != i) {
			FlushPendingWhitespace(state);
			AppendTaggedText(
				state,
				QStringView(text).mid(start, i - start),
				tagId);
		}
		while (i != size && IsCollapsibleSpace(text[i])) {
			++i;
		}
		AddPendingWhitespace(state, tagId);
		start = i;
	}
	if (start != text.size()) {
		FlushPendingWhitespace(state);
		AppendTaggedText(
			state,
			QStringView(text).mid(start),
			tagId);
	}
}

void AppendText(ParseState &state, QStringView text) {
	AppendText(state, DecodeEntities(text, state.entityCache));
}

enum class LineBreakKind {
	Visible,
	Structural,
};

[[nodiscard]] QString BlockLineTagId(const ActiveTags &active) {
	return (active.pre > 0)
		? Tags::kTagPre
		: (active.blockquote > 0)
		? Tags::kTagBlockquote
		: QString();
}

void AppendLine(ParseState &state, bool repeat, LineBreakKind kind) {
	ClearPendingWhitespace(state);
	if (!repeat
		&& (state.result.text.isEmpty()
			|| state.result.text.back() == '\n')) {
		return;
	}
	const auto newline = QString(QChar('\n'));
	if (kind == LineBreakKind::Visible) {
		AppendTaggedText(
			state,
			newline,
			ActiveTagId(state.active));
		return;
	}
	const auto blockTagId = BlockLineTagId(state.active);
	if (blockTagId.isEmpty()) {
		state.result.text.append(QChar('\n'));
		++state.trailingStructuralNewlines;
		return;
	}
	// Untagged newline would end the quote and start another one.
	const auto structural = state.trailingStructuralNewlines;
	AppendTaggedText(state, newline, blockTagId);
	state.trailingStructuralNewlines = structural + 1;
}

void DropTrailingBlockLineTag(ParseState &state, const QString &blockTagId) {
	if (blockTagId.isEmpty()
		|| state.tags.empty()
		|| state.result.text.isEmpty()
		|| state.result.text.back() != '\n') {
		return;
	}
	auto &last = state.tags.back();
	if (last.id != blockTagId
		|| last.offset + last.length != int(state.result.text.size())) {
		return;
	}
	--last.length;
	if (!last.length) {
		state.tags.pop_back();
	}
}

[[nodiscard]] bool IsHiddenElement(const QString &name) {
	static const auto kElements = std::array{
		u"button"_s,
		u"head"_s,
		u"link"_s,
		u"meta"_s,
		u"noscript"_s,
		u"script"_s,
		u"select"_s,
		u"style"_s,
		u"svg"_s,
		u"template"_s,
		u"textarea"_s,
		u"title"_s,
	};
	for (const auto &element : kElements) {
		if (name == element) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] bool IsBlockBoundary(const QString &name) {
	static const auto kElements = std::array{
		u"address"_s,
		u"article"_s,
		u"aside"_s,
		u"blockquote"_s,
		u"dd"_s,
		u"div"_s,
		u"dl"_s,
		u"dt"_s,
		u"footer"_s,
		u"h1"_s,
		u"h2"_s,
		u"h3"_s,
		u"h4"_s,
		u"h5"_s,
		u"h6"_s,
		u"header"_s,
		u"li"_s,
		u"main"_s,
		u"ol"_s,
		u"p"_s,
		u"pre"_s,
		u"section"_s,
		u"table"_s,
		u"tbody"_s,
		u"td"_s,
		u"tfoot"_s,
		u"th"_s,
		u"thead"_s,
		u"tr"_s,
		u"ul"_s,
	};
	for (const auto &element : kElements) {
		if (name == element) {
			return true;
		}
	}
	return false;
}

template <std::size_t Size>
[[nodiscard]] bool NameIsOneOf(
		const QString &name,
		const std::array<QString, Size> &names) {
	for (const auto &entry : names) {
		if (name == entry) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] std::optional<HtmlTag> SupportedInputTag(const QString &name) {
	static const auto kBold = std::array{
		u"b"_s,
		u"strong"_s,
	};
	static const auto kItalic = std::array{
		u"i"_s,
		u"em"_s,
	};
	static const auto kStrikeOut = std::array{
		u"s"_s,
		u"strike"_s,
		u"del"_s,
	};
	if (NameIsOneOf(name, kBold)) {
		return HtmlTag::Bold;
	} else if (NameIsOneOf(name, kItalic)) {
		return HtmlTag::Italic;
	} else if (name == u"u"_s) {
		return HtmlTag::Underline;
	} else if (NameIsOneOf(name, kStrikeOut)) {
		return HtmlTag::StrikeOut;
	} else if (name == u"tg-spoiler"_s) {
		return HtmlTag::Spoiler;
	} else if (name == u"sub"_s) {
		return HtmlTag::Subscript;
	} else if (name == u"sup"_s) {
		return HtmlTag::Superscript;
	} else if (name == u"mark"_s) {
		return HtmlTag::Marked;
	} else if (name == u"code"_s) {
		return HtmlTag::Code;
	} else if (name == u"pre"_s) {
		return HtmlTag::Pre;
	} else if (name == u"blockquote"_s) {
		return HtmlTag::Blockquote;
	}
	return std::nullopt;
}

[[nodiscard]] QStringView CssValueWithoutImportant(QStringView value) {
	static const auto kImportant = u"!important"_s;
	auto result = value.trimmed();
	if (result.endsWith(kImportant, Qt::CaseInsensitive)) {
		result = result.chopped(kImportant.size()).trimmed();
	}
	return result;
}

[[nodiscard]] QStringView CssDeclarationValue(
		QStringView style,
		QStringView name) {
	auto quote = QChar();
	auto start = 0;
	auto result = QStringView();
	const auto size = int(style.size());
	for (auto i = 0; i <= size; ++i) {
		if (i != size) {
			const auto ch = style[i];
			if (!quote.isNull()) {
				if (ch == quote) {
					quote = QChar();
				}
				continue;
			} else if (ch == '\'' || ch == '"') {
				quote = ch;
				continue;
			} else if (ch != ';') {
				continue;
			}
		}
		const auto declaration = style.mid(start, i - start);
		const auto colon = declaration.indexOf(QChar(':'));
		if (colon > 0) {
			const auto key = declaration.left(colon).trimmed();
			if (!key.compare(name, Qt::CaseInsensitive)) {
				result = CssValueWithoutImportant(declaration.mid(colon + 1));
			}
		}
		start = i + 1;
	}
	return result;
}

[[nodiscard]] std::optional<bool> CssWeightIsBold(QStringView value) {
	if (!value.compare(u"bold"_s, Qt::CaseInsensitive)
		|| !value.compare(u"bolder"_s, Qt::CaseInsensitive)) {
		return true;
	} else if (!value.compare(u"normal"_s, Qt::CaseInsensitive)
		|| !value.compare(u"lighter"_s, Qt::CaseInsensitive)) {
		return false;
	}
	auto ok = false;
	const auto weight = value.toInt(&ok);
	if (!ok) {
		return std::nullopt;
	}
	return (weight >= kMinimalBoldFontWeight);
}

[[nodiscard]] StyleDelta StyleDeltaFromDeclarations(QStringView style) {
	auto result = StyleDelta();
	if (const auto bold = CssWeightIsBold(
			CssDeclarationValue(style, u"font-weight"_s))) {
		result.bold = *bold;
		result.notBold = !*bold;
	}
	const auto fontStyle = CssDeclarationValue(style, u"font-style"_s);
	if (!fontStyle.compare(u"italic"_s, Qt::CaseInsensitive)
		|| !fontStyle.compare(u"oblique"_s, Qt::CaseInsensitive)) {
		result.italic = true;
	} else if (!fontStyle.compare(u"normal"_s, Qt::CaseInsensitive)) {
		result.notItalic = true;
	}
	static const auto kDecorations = std::array{
		u"text-decoration"_s,
		u"text-decoration-line"_s,
	};
	for (const auto &name : kDecorations) {
		const auto value = CssDeclarationValue(style, name);
		if (value.contains(u"underline"_s, Qt::CaseInsensitive)) {
			result.underline = true;
		}
		if (value.contains(u"line-through"_s, Qt::CaseInsensitive)) {
			result.strikeOut = true;
		}
		if (!value.compare(u"none"_s, Qt::CaseInsensitive)) {
			result.notUnderline = true;
			result.notStrikeOut = true;
		}
	}
	const auto verticalAlign = CssDeclarationValue(
		style,
		u"vertical-align"_s);
	if (!verticalAlign.compare(u"sub"_s, Qt::CaseInsensitive)) {
		result.subscript = true;
	} else if (!verticalAlign.compare(u"super"_s, Qt::CaseInsensitive)) {
		result.superscript = true;
	}
	return result;
}

void MergeStyleDelta(StyleDelta &result, const StyleDelta &delta) {
	result.bold = result.bold || delta.bold;
	result.italic = result.italic || delta.italic;
	result.underline = result.underline || delta.underline;
	result.strikeOut = result.strikeOut || delta.strikeOut;
	result.spoiler = result.spoiler || delta.spoiler;
	result.subscript = result.subscript || delta.subscript;
	result.superscript = result.superscript || delta.superscript;
	result.marked = result.marked || delta.marked;
	result.notBold = result.notBold || delta.notBold;
	result.notItalic = result.notItalic || delta.notItalic;
	result.notUnderline = result.notUnderline || delta.notUnderline;
	result.notStrikeOut = result.notStrikeOut || delta.notStrikeOut;
}

[[nodiscard]] HtmlTableAlignment ParseAlignment(QStringView value) {
	if (value.contains(u"right"_s, Qt::CaseInsensitive)) {
		return HtmlTableAlignment::Right;
	} else if (value.contains(u"center"_s, Qt::CaseInsensitive)) {
		return HtmlTableAlignment::Center;
	} else if (value.contains(u"left"_s, Qt::CaseInsensitive)) {
		return HtmlTableAlignment::Left;
	}
	return HtmlTableAlignment::Default;
}

[[nodiscard]] StyleRule StyleRuleFromDeclarations(QStringView style) {
	return {
		.delta = StyleDeltaFromDeclarations(style),
		.alignment = ParseAlignment(
			CssDeclarationValue(style, u"text-align"_s)),
	};
}

[[nodiscard]] StyleRule StyleRuleFromClasses(
		QStringView value,
		const StyleClasses &classes) {
	auto result = StyleRule();
	const auto size = int(value.size());
	for (auto from = 0; from < size;) {
		while (from < size && value[from].isSpace()) {
			++from;
		}
		auto till = from;
		while (till < size && !value[till].isSpace()) {
			++till;
		}
		if (till > from) {
			const auto name = value.mid(from, till - from).toString();
			if (const auto i = classes.find(name); i != classes.end()) {
				MergeStyleDelta(result.delta, i->delta);
				if (i->alignment != HtmlTableAlignment::Default) {
					result.alignment = i->alignment;
				}
			}
		}
		from = till;
	}
	return result;
}

[[nodiscard]] bool ClassListContains(QStringView value, QStringView name) {
	const auto size = int(value.size());
	for (auto from = 0; from < size;) {
		while (from < size && value[from].isSpace()) {
			++from;
		}
		auto till = from;
		while (till < size && !value[till].isSpace()) {
			++till;
		}
		if (till > from && value.mid(from, till - from) == name) {
			return true;
		}
		from = till;
	}
	return false;
}

[[nodiscard]] StyleRule StyleRuleFromAttributes(
		const std::vector<HtmlAttribute> &attributes,
		const StyleClasses *classes) {
	auto fromClasses = StyleRule();
	auto inlined = StyleRule();
	auto align = HtmlTableAlignment::Default;
	auto spoiler = false;
	for (const auto &attribute : attributes) {
		if (!attribute.hasValue) {
			continue;
		} else if (attribute.name == u"style"_s) {
			inlined = StyleRuleFromDeclarations(attribute.value);
		} else if (attribute.name == u"align"_s) {
			align = ParseAlignment(attribute.value);
		} else if (attribute.name == u"class"_s) {
			if (ClassListContains(attribute.value, u"tg-spoiler"_s)) {
				spoiler = true;
			}
			if (classes) {
				fromClasses = StyleRuleFromClasses(
					attribute.value,
					*classes);
			}
		} else if (attribute.name == u"data-entity-type"_s) {
			if (attribute.value == u"MessageEntitySpoiler"_s) {
				spoiler = true;
			}
		}
	}
	auto result = StyleRule();
	MergeStyleDelta(result.delta, fromClasses.delta);
	MergeStyleDelta(result.delta, inlined.delta);
	result.delta.spoiler = result.delta.spoiler || spoiler;
	result.alignment = (inlined.alignment != HtmlTableAlignment::Default)
		? inlined.alignment
		: (fromClasses.alignment != HtmlTableAlignment::Default)
		? fromClasses.alignment
		: align;
	return result;
}

[[nodiscard]] StyleDelta StyleDeltaFromAttributes(
		const std::vector<HtmlAttribute> &attributes,
		const StyleClasses *classes) {
	return StyleRuleFromAttributes(attributes, classes).delta;
}

[[nodiscard]] bool IsStyleInputTag(HtmlTag tag) {
	return (tag == HtmlTag::Bold)
		|| (tag == HtmlTag::Italic)
		|| (tag == HtmlTag::Underline)
		|| (tag == HtmlTag::StrikeOut)
		|| (tag == HtmlTag::Spoiler)
		|| (tag == HtmlTag::Subscript)
		|| (tag == HtmlTag::Superscript)
		|| (tag == HtmlTag::Marked);
}

void ApplyImpliedStyleTag(StyleDelta &delta, HtmlTag tag) {
	switch (tag) {
	case HtmlTag::Bold: delta.bold = true; break;
	case HtmlTag::Italic: delta.italic = true; break;
	case HtmlTag::Underline: delta.underline = true; break;
	case HtmlTag::StrikeOut: delta.strikeOut = true; break;
	case HtmlTag::Spoiler: delta.spoiler = true; break;
	case HtmlTag::Subscript: delta.subscript = true; break;
	case HtmlTag::Superscript: delta.superscript = true; break;
	case HtmlTag::Marked: delta.marked = true; break;
	default: break;
	}
}

void ResolveStyleDelta(StyleDelta &delta) {
	delta.bold = delta.bold && !delta.notBold;
	delta.italic = delta.italic && !delta.notItalic;
	delta.underline = delta.underline && !delta.notUnderline;
	delta.strikeOut = delta.strikeOut && !delta.notStrikeOut;
}

void ApplyStyleDelta(
		ActiveTags &active,
		const StyleDelta &delta,
		bool closing) {
	const auto update = [&](bool set, int &value) {
		if (!set) {
			return;
		} else if (!closing) {
			++value;
		} else if (value > 0) {
			--value;
		}
	};
	update(delta.bold, active.bold);
	update(delta.italic, active.italic);
	update(delta.underline, active.underline);
	update(delta.strikeOut, active.strikeOut);
	update(delta.spoiler, active.spoiler);
	update(delta.subscript, active.subscript);
	update(delta.superscript, active.superscript);
	update(delta.marked, active.marked);
}

void UpdateActive(ActiveTags &active, HtmlTag tag, bool closing) {
	auto update = [&](int &value) {
		if (closing) {
			if (value > 0) {
				--value;
			}
		} else {
			++value;
		}
	};
	switch (tag) {
	case HtmlTag::Pre: update(active.pre); break;
	case HtmlTag::Code: update(active.code); break;
	case HtmlTag::Blockquote: update(active.blockquote); break;
	case HtmlTag::Bold: update(active.bold); break;
	case HtmlTag::Italic: update(active.italic); break;
	case HtmlTag::Underline: update(active.underline); break;
	case HtmlTag::StrikeOut: update(active.strikeOut); break;
	case HtmlTag::Spoiler: update(active.spoiler); break;
	case HtmlTag::Subscript: update(active.subscript); break;
	case HtmlTag::Superscript: update(active.superscript); break;
	case HtmlTag::Marked: update(active.marked); break;
	case HtmlTag::IvMath: update(active.ivMath); break;
	case HtmlTag::Link: break;
	}
}

void CloseHiddenElement(ParseState &state, const QString &name) {
	const auto index = state.hidden.lastIndexOf(name);
	if (index >= 0) {
		state.hidden.eraseFrom(index);
	}
}

[[nodiscard]] bool IsVoidElement(const QString &name) {
	static const auto kElements = std::array{
		u"area"_s,
		u"base"_s,
		u"br"_s,
		u"col"_s,
		u"embed"_s,
		u"hr"_s,
		u"img"_s,
		u"input"_s,
		u"link"_s,
		u"meta"_s,
		u"param"_s,
		u"source"_s,
		u"track"_s,
		u"wbr"_s,
	};
	for (const auto &element : kElements) {
		if (name == element) {
			return true;
		}
	}
	return false;
}

void CloseStyledElement(ParseState &state, const QString &name) {
	const auto index = state.styledElements.lastIndexOf(name);
	if (index < 0) {
		return;
	}
	auto &list = state.styledElements.list;
	for (auto i = int(list.size()); i != index; --i) {
		ApplyStyleDelta(state.active, list[i - 1].delta, true);
	}
	state.styledElements.eraseFrom(index);
}

[[nodiscard]] bool IsInterchangeNewline(
		const std::vector<HtmlAttribute> &attributes) {
	return HasClass(attributes, u"Apple-interchange-newline"_s);
}

void ProcessTag(
		ParseState &state,
		const QString &name,
		const std::vector<HtmlAttribute> &attributes,
		bool closing,
		bool selfClosing) {
	if (!state.hidden.empty()) {
		if (closing) {
			CloseHiddenElement(state, name);
		} else if (!selfClosing && !IsVoidElement(name)) {
			state.hidden.push(name);
		}
		return;
	}
	if (!closing
		&& !selfClosing
		&& !IsVoidElement(name)
		&& (IsHiddenElement(name) || IsHiddenByAttributes(attributes))) {
		state.hidden.push(name);
		return;
	}
	if (!closing && name == u"br"_s) {
		if (IsInterchangeNewline(attributes)) {
			AppendLine(state, false, LineBreakKind::Structural);
		} else {
			AppendLine(state, true, LineBreakKind::Visible);
		}
		return;
	}
	if (name == u"a"_s && !selfClosing) {
		if (closing) {
			if (!state.openAnchors.empty()) {
				RemoveRedundantAnchorLink(state, state.openAnchors.back());
				state.openAnchors.pop_back();
			}
			if (!state.active.links.empty()) {
				state.active.links.pop_back();
			}
		} else {
			const auto href = ValidatedHref(
				attributes,
				state.richFormatting);
			state.active.links.push_back(href);
			state.openAnchors.push_back({ href });
		}
		return;
	}
	const auto blockBoundary = IsBlockBoundary(name);
	if (!closing && blockBoundary) {
		AppendLine(state, false, LineBreakKind::Structural);
	}
	const auto inputTag = SupportedInputTag(name);
	const auto styleInputTag = inputTag && IsStyleInputTag(*inputTag);
	if (inputTag && !styleInputTag && !selfClosing) {
		const auto wasBlockTagId = BlockLineTagId(state.active);
		UpdateActive(state.active, *inputTag, closing);
		if (closing && BlockLineTagId(state.active) != wasBlockTagId) {
			DropTrailingBlockLineTag(state, wasBlockTagId);
		}
	}
	if (!IsVoidElement(name)) {
		if (closing) {
			CloseStyledElement(state, name);
		} else if (!selfClosing) {
			auto delta = StyleDeltaFromAttributes(
				attributes,
				state.classes);
			if (styleInputTag) {
				ApplyImpliedStyleTag(delta, *inputTag);
			}
			if (!state.richFormatting) {
				delta.subscript = false;
				delta.superscript = false;
				delta.marked = false;
			}
			ResolveStyleDelta(delta);
			ApplyStyleDelta(state.active, delta, false);
			state.styledElements.push(name, delta);
		}
	}
	if (closing && blockBoundary) {
		AppendLine(state, false, LineBreakKind::Structural);
	}
}

void TruncateTextWithTags(TextWithTags &text, int limit) {
	auto length = std::max(limit, 0);
	if (length >= int(text.text.size())) {
		return;
	} else if ((length > 0) && text.text.at(length - 1).isHighSurrogate()) {
		--length;
	}
	text.text.truncate(length);
	for (auto i = text.tags.begin(); i != text.tags.end();) {
		if (i->offset >= length) {
			i = text.tags.erase(i);
		} else {
			if (i->offset + i->length > length) {
				i->length = length - i->offset;
			}
			++i;
		}
	}
}

void TrimTrailingStructuralNewlines(ParseState &state) {
	if (state.trailingStructuralNewlines <= 0) {
		return;
	}
	TruncateTextWithTags(
		state.result,
		int(state.result.text.size()) - state.trailingStructuralNewlines);
	state.trailingStructuralNewlines = 0;
}

struct ParsedFragment {
	TextWithTags text;
	bool removedRedundantLinks = false;
};

template <typename Text, typename Tag>
void ScanHtml(QStringView html, Text &&text, Tag &&tag) {
	for (auto i = 0, size = int(html.size()); i != size;) {
		const auto nextTag = html.indexOf(QChar('<'), i);
		if (nextTag < 0) {
			text(i, size);
			break;
		}
		if (nextTag > i) {
			text(i, nextTag);
		}
		i = nextTag;
		if (i + 4 <= size
			&& HasSequence(html, i, u"<!--"_s)) {
			const auto end = FindSequence(html, i + 4, u"-->"_s);
			i = (end < 0) ? size : end + 3;
			continue;
		} else if (i + 2 <= size
			&& (html[i + 1] == '!'
				|| html[i + 1] == '?')) {
			const auto end = FindTagEnd(html, i + 2);
			i = (end < 0) ? size : end + 1;
			continue;
		}
		auto tagStart = i + 1;
		auto closing = false;
		if (tagStart != size && html[tagStart] == '/') {
			closing = true;
			++tagStart;
		}
		const auto tagEnd = FindTagEnd(html, tagStart);
		if (tagEnd < 0) {
			text(i, size);
			break;
		}
		auto nameEnd = tagStart;
		const auto name = ReadTagName(html, tagStart, tagEnd, &nameEnd);
		if (name.isEmpty()) {
			text(i, i + 1);
			++i;
			continue;
		}
		const auto skipTo = tag(
			name,
			i,
			nameEnd,
			tagEnd,
			closing,
			IsSelfClosing(html, tagStart, tagEnd));
		i = (skipTo > tagEnd) ? skipTo : (tagEnd + 1);
	}
}

[[nodiscard]] ParsedFragment ParseFragment(
		QStringView html,
		const StyleDelta &outer = {},
		const StyleClasses *classes = nullptr,
		bool richFormatting = false) {
	auto state = ParseState();
	state.classes = classes;
	state.richFormatting = richFormatting;
	auto resolvedOuter = outer;
	ResolveStyleDelta(resolvedOuter);
	ApplyStyleDelta(state.active, resolvedOuter, false);
	ScanHtml(html, [&](int from, int till) {
		if (state.hidden.empty()) {
			AppendText(state, html.mid(from, till - from));
		}
	}, [&](
			const QString &name,
			int tagFrom,
			int nameEnd,
			int tagEnd,
			bool closing,
			bool selfClosing) {
		auto attributes = std::vector<HtmlAttribute>();
		if (!closing) {
			attributes = ReadAttributes(
				html,
				nameEnd,
				tagEnd,
				state.entityCache);
		}
		ProcessTag(state, name, attributes, closing, selfClosing);
		return -1;
	});
	state.result.tags = SimplifyParserTags(std::move(state.tags));
	TrimTrailingStructuralNewlines(state);
	return {
		.text = std::move(state.result),
		.removedRedundantLinks = state.removedRedundantLinks,
	};
}

[[nodiscard]] int FindTagStart(QStringView html, QStringView name, int from) {
	for (auto i = from;;) {
		const auto index = html.indexOf(name, i, Qt::CaseInsensitive);
		if (index < 0) {
			return -1;
		}
		const auto after = index + int(name.size());
		if (after >= int(html.size())) {
			return -1;
		}
		const auto next = html[after];
		if (next.isSpace() || (next == '>') || (next == '/')) {
			return index;
		}
		i = index + 1;
	}
}

[[nodiscard]] QString StyleClassName(QStringView selector) {
	const auto trimmed = selector.trimmed();
	const auto dot = trimmed.lastIndexOf(QChar('.'));
	if (dot < 0) {
		return QString();
	}
	const auto name = trimmed.mid(dot + 1);
	if (name.isEmpty()) {
		return QString();
	}
	for (const auto ch : name) {
		if (!ch.isLetterOrNumber() && (ch != '-') && (ch != '_')) {
			return QString();
		}
	}
	return name.toString();
}

void ParseStyleRules(QStringView css, StyleClasses* classes) {
	const auto size = int(css.size());
	for (auto from = 0; from < size;) {
		const auto open = css.indexOf(QChar('{'), from);
		if (open < 0) {
			return;
		}
		const auto close = css.indexOf(QChar('}'), open + 1);
		const auto till = (close < 0) ? size : close;
		const auto rule = StyleRuleFromDeclarations(
			css.mid(open + 1, till - open - 1));
		if (!rule.empty()) {
			const auto selectors = css.mid(from, open - from);
			const auto count = int(selectors.size());
			for (auto start = 0; start <= count;) {
				auto end = selectors.indexOf(QChar(','), start);
				if (end < 0) {
					end = count;
				}
				const auto name = StyleClassName(
					selectors.mid(start, end - start));
				if (!name.isEmpty()) {
					auto &entry = (*classes)[name];
					MergeStyleDelta(entry.delta, rule.delta);
					if (rule.alignment != HtmlTableAlignment::Default) {
						entry.alignment = rule.alignment;
					}
				}
				start = end + 1;
			}
		}
		if (close < 0) {
			return;
		}
		from = close + 1;
	}
}

[[nodiscard]] StyleClasses ParseStyleClasses(QStringView html) {
	auto result = StyleClasses();
	for (auto i = 0;;) {
		const auto open = FindTagStart(html, u"<style"_s, i);
		if (open < 0) {
			return result;
		}
		const auto contentFrom = FindTagEnd(html, open + 6);
		if (contentFrom < 0) {
			return result;
		}
		const auto close = html.indexOf(
			u"</style"_s,
			contentFrom,
			Qt::CaseInsensitive);
		const auto contentTill = (close < 0) ? int(html.size()) : close;
		ParseStyleRules(
			html.mid(contentFrom + 1, contentTill - contentFrom - 1),
			&result);
		if (close < 0) {
			return result;
		}
		i = close + 7;
	}
}

[[nodiscard]] bool IsUsernameChar(QChar ch) {
	const auto code = ch.unicode();
	return (code >= 'a' && code <= 'z')
		|| (code >= 'A' && code <= 'Z')
		|| (code >= '0' && code <= '9')
		|| (ch == '_');
}

[[nodiscard]] QStringView TrimmedView(QStringView text) {
	auto from = 0;
	auto till = text.size();
	while (from != till && text[from].isSpace()) {
		++from;
	}
	while (till != from && text[till - 1].isSpace()) {
		--till;
	}
	return text.mid(from, till - from);
}

[[nodiscard]] QString StartingMention(QStringView text) {
	const auto trimmed = TrimmedView(text);
	if (trimmed.size() < 3 || trimmed[0] != '@') {
		return QString();
	}
	auto till = 1;
	while (till != trimmed.size() && IsUsernameChar(trimmed[till])) {
		++till;
	}
	return (till > 1 && till != trimmed.size())
		? trimmed.mid(0, till).toString()
		: QString();
}

[[nodiscard]] bool HtmlTextMatchesPlainTextStart(
		const QString &htmlText,
		const QString &plainText) {
	const auto htmlMention = StartingMention(QStringView(htmlText));
	return htmlMention.isEmpty()
		|| StartingMention(QStringView(plainText)) == htmlMention;
}

// Drops every formatting tag-part whose occurrences across all tags together
// cover the entire parsed text. Coverage is judged per formatting-part, not
// per individual tag: a part is whole-spanning when the union of the ranges
// of every tag containing it equals [0, text.size()) with no gaps, even when
// inner formatting fragmented that part across several adjacent tags. Such a
// part is removed from the id of every tag that contains it; tags whose id
// becomes empty are erased and the remainder is re-simplified.
void TrimFullCoverageTags(TextWithTags &parsed) {
	const auto full = int(parsed.text.size());
	if (!full || parsed.tags.isEmpty()) {
		return;
	}
	auto parts = std::vector<QString>();
	for (const auto &tag : parsed.tags) {
		for (const auto &part : TextUtilities::SplitTags(tag.id)) {
			auto already = false;
			for (const auto &existing : parts) {
				if (QStringView(existing) == part) {
					already = true;
					break;
				}
			}
			if (!already) {
				parts.push_back(part.toString());
			}
		}
	}
	const auto coversFull = [&](const QString &part) {
		auto spans = std::vector<std::pair<int, int>>();
		for (const auto &tag : parsed.tags) {
			if (TextUtilities::SplitTags(tag.id).contains(QStringView(part))) {
				spans.emplace_back(tag.offset, tag.offset + tag.length);
			}
		}
		if (spans.empty()) {
			return false;
		}
		std::sort(spans.begin(), spans.end());
		if (spans.front().first != 0) {
			return false;
		}
		auto covered = 0;
		for (const auto &[from, till] : spans) {
			if (from > covered) {
				return false;
			}
			covered = std::max(covered, till);
		}
		return (covered >= full);
	};
	auto wholeSpan = std::vector<QString>();
	for (const auto &part : parts) {
		// Quote over whole text was selected, not added by source.
		if ((part == kTagBlockquote) || (part == kTagBlockquoteCollapsed)) {
			continue;
		} else if (coversFull(part)) {
			wholeSpan.push_back(part);
		}
	}
	if (wholeSpan.empty()) {
		return;
	}
	for (auto i = parsed.tags.begin(); i != parsed.tags.end();) {
		auto id = i->id;
		for (const auto &part : wholeSpan) {
			id = TextUtilities::TagWithRemoved(id, part);
		}
		if (id.isEmpty()) {
			i = parsed.tags.erase(i);
		} else {
			i->id = id;
			++i;
		}
	}
	parsed.tags = TextUtilities::SimplifyTags(std::move(parsed.tags));
}


std::optional<TextWithTags> ParseClipboard(QStringView html,const QString& plain) {
 const auto classes=ParseStyleClasses(html);auto parsed=ParseFragment(html,{},&classes,false);
 if((parsed.text.tags.empty() && !parsed.removedRedundantLinks) || !HtmlTextMatchesPlainTextStart(parsed.text.text,plain)) return std::nullopt;
 TrimFullCoverageTags(parsed.text);if(parsed.text.tags.empty()) return std::nullopt;
 return parsed.text;
}
} // namespace native_rich_html


std::optional<NativeRichTextState> native_parse_clipboard_html(const QString& html,const QString& plainText) {
    auto parsed=native_rich_html::ParseClipboard(html,plainText);
    if(!parsed) return std::nullopt;
    NativeRichTextState result;result.text=std::move(parsed->text);
    for(auto& span:parsed->tags) result.spans.push_back({span.offset,span.length,std::move(span.id)});
    return result;
}

} // namespace telegram_like::client::app_desktop
