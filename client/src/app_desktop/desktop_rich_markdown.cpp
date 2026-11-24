#include "app_desktop/desktop_rich_text.h"

#include <QRegularExpression>
#include <QUrl>
#include <QScopeGuard>
#include <QSet>
#include <QStack>
#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <vector>

namespace telegram_like::client::app_desktop {

// Source: Desktop App Toolkit; legal/copyright: https://github.com/desktop-app/legal/blob/master/LEGAL
// Adapted from pinned lib_ui caaa3f1 / lib_base 42a0e5d native input_field,
// text_entity,text and qthelp_url. Native defaults parse typed Markdown only at
// submission. This adapter has no emoji/collapsed objects,so UTF-16 positions
// already equal adjusted positions. Keep raw editing state separate.
namespace native_typed_markdown {
const QString kTagBold="**",kTagItalic="__",kTagStrikeOut="~~",kTagCode(1,QChar(96)),kTagPre(3,QChar(96)),kTagSpoiler="||";
struct MarkdownTag {int internalStart,internalLength,adjustedStart,adjustedLength;bool closed;QString tag;};
bool IsNewline(QChar ch);
bool IsSpace(QChar ch);
QString Quotes() {
	// UTF8 quotes and ellipsis
	return QString::fromUtf8("\xC2\xAB\xC2\xBB\xE2\x80\x9C\xE2\x80\x9D\xE2\x80\x98\xE2\x80\x99\xE2\x80\xA6");
}

QString Separators(const QString &additional) {
	static const auto quotes = Quotes();
	return QString::fromUtf8(" \x10\n\r\t.,:;<>|'\"[]{}!?%^()-+=")
		+ QChar(0xfdd0) // QTextBeginningOfFrame
		+ QChar(0xfdd1) // QTextEndOfFrame
		+ QChar(QChar::ParagraphSeparator)
		+ QChar(QChar::LineSeparator)
		+ quotes
		+ additional;
}

QString SeparatorsBold() {
	return Separators(QString::fromUtf8("`~/"));
}

QString SeparatorsItalic() {
	return Separators(QString::fromUtf8("`*~/"));
}

QString SeparatorsStrikeOut() {
	return Separators(QString::fromUtf8("`*~/"));
}

QString SeparatorsMono() {
	return Separators(QString::fromUtf8("*~/"));
}

QString SeparatorsSpoiler() {
	return Separators(QString::fromUtf8("|*~/"));
}

QString MarkdownBoldGoodBefore() {
	return SeparatorsBold();
}

QString MarkdownBoldBadAfter() {
	return QString::fromLatin1("*");
}

QString MarkdownItalicGoodBefore() {
	return SeparatorsItalic();
}

QString MarkdownItalicBadAfter() {
	return QString::fromLatin1("_");
}

QString MarkdownStrikeOutGoodBefore() {
	return SeparatorsStrikeOut();
}

QString MarkdownStrikeOutBadAfter() {
	return QString::fromLatin1("~");
}

QString MarkdownCodeGoodBefore() {
	return SeparatorsMono();
}

QString MarkdownCodeBadAfter() {
	return QString::fromLatin1("`\n\r");
}

QString MarkdownPreGoodBefore() {
	return SeparatorsMono();
}

QString MarkdownPreBadAfter() {
	return QString::fromLatin1("`");
}

QString MarkdownSpoilerGoodBefore() {
	return SeparatorsSpoiler();
}

QString MarkdownSpoilerBadAfter() {
	return QString::fromLatin1("|");
}

QString ExpressionDomain() {
	// Matches any domain name, containing at least one '.', including "file.txt".
	return QString::fromUtf8("(?<![\\w\\$\\-\\_%=\\.])(?:([a-zA-Z]+)://)?((?:[A-Za-z" "\xD0\x90-\xD0\xAF\xD0\x81" "\xD0\xB0-\xD1\x8F\xD1\x91" "0-9\\-\\_]+\\.){1,10}([A-Za-z" "\xD1\x80\xD1\x84" "\\-\\d]{2,22})(\\:\\d+)?)");
}

QString ExpressionDomainExplicit() {
	// Matches any domain name, containing a protocol, including "test://localhost".
	return QString::fromUtf8("(?<![\\w\\$\\-\\_%=\\.])(?:([a-zA-Z]+)://)((?:[A-Za-z" "\xD0\x90-\xD0\xAF\xD0\x81" "\xD0\xB0-\xD1\x8F\xD1\x91" "0-9\\-\\_]+\\.){0,10}([A-Za-z" "\xD1\x80\xD1\x84" "\\-\\d]{2,22})(\\:\\d+)?)");
}

QSet<QString> CreateValidTopDomains() {
	auto result = QSet<QString>();
	auto addOne = [&result](const QString &string) {
		result.insert(string);
	};
	addOne(QString::fromLatin1("ac"));
	addOne(QString::fromLatin1("ad"));
	addOne(QString::fromLatin1("ae"));
	addOne(QString::fromLatin1("af"));
	addOne(QString::fromLatin1("ag"));
	addOne(QString::fromLatin1("ai"));
	addOne(QString::fromLatin1("al"));
	addOne(QString::fromLatin1("am"));
	addOne(QString::fromLatin1("an"));
	addOne(QString::fromLatin1("ao"));
	addOne(QString::fromLatin1("aq"));
	addOne(QString::fromLatin1("ar"));
	addOne(QString::fromLatin1("as"));
	addOne(QString::fromLatin1("at"));
	addOne(QString::fromLatin1("au"));
	addOne(QString::fromLatin1("aw"));
	addOne(QString::fromLatin1("ax"));
	addOne(QString::fromLatin1("az"));
	addOne(QString::fromLatin1("ba"));
	addOne(QString::fromLatin1("bb"));
	addOne(QString::fromLatin1("bd"));
	addOne(QString::fromLatin1("be"));
	addOne(QString::fromLatin1("bf"));
	addOne(QString::fromLatin1("bg"));
	addOne(QString::fromLatin1("bh"));
	addOne(QString::fromLatin1("bi"));
	addOne(QString::fromLatin1("bj"));
	addOne(QString::fromLatin1("bm"));
	addOne(QString::fromLatin1("bn"));
	addOne(QString::fromLatin1("bo"));
	addOne(QString::fromLatin1("br"));
	addOne(QString::fromLatin1("bs"));
	addOne(QString::fromLatin1("bt"));
	addOne(QString::fromLatin1("bv"));
	addOne(QString::fromLatin1("bw"));
	addOne(QString::fromLatin1("by"));
	addOne(QString::fromLatin1("bz"));
	addOne(QString::fromLatin1("ca"));
	addOne(QString::fromLatin1("cc"));
	addOne(QString::fromLatin1("cd"));
	addOne(QString::fromLatin1("cf"));
	addOne(QString::fromLatin1("cg"));
	addOne(QString::fromLatin1("ch"));
	addOne(QString::fromLatin1("ci"));
	addOne(QString::fromLatin1("ck"));
	addOne(QString::fromLatin1("cl"));
	addOne(QString::fromLatin1("cm"));
	addOne(QString::fromLatin1("cn"));
	addOne(QString::fromLatin1("co"));
	addOne(QString::fromLatin1("cr"));
	addOne(QString::fromLatin1("cu"));
	addOne(QString::fromLatin1("cv"));
	addOne(QString::fromLatin1("cx"));
	addOne(QString::fromLatin1("cy"));
	addOne(QString::fromLatin1("cz"));
	addOne(QString::fromLatin1("de"));
	addOne(QString::fromLatin1("dj"));
	addOne(QString::fromLatin1("dk"));
	addOne(QString::fromLatin1("dm"));
	addOne(QString::fromLatin1("do"));
	addOne(QString::fromLatin1("dz"));
	addOne(QString::fromLatin1("ec"));
	addOne(QString::fromLatin1("ee"));
	addOne(QString::fromLatin1("eg"));
	addOne(QString::fromLatin1("eh"));
	addOne(QString::fromLatin1("er"));
	addOne(QString::fromLatin1("es"));
	addOne(QString::fromLatin1("et"));
	addOne(QString::fromLatin1("eu"));
	addOne(QString::fromLatin1("fi"));
	addOne(QString::fromLatin1("fj"));
	addOne(QString::fromLatin1("fk"));
	addOne(QString::fromLatin1("fm"));
	addOne(QString::fromLatin1("fo"));
	addOne(QString::fromLatin1("fr"));
	addOne(QString::fromLatin1("ga"));
	addOne(QString::fromLatin1("gd"));
	addOne(QString::fromLatin1("ge"));
	addOne(QString::fromLatin1("gf"));
	addOne(QString::fromLatin1("gg"));
	addOne(QString::fromLatin1("gh"));
	addOne(QString::fromLatin1("gi"));
	addOne(QString::fromLatin1("gl"));
	addOne(QString::fromLatin1("gm"));
	addOne(QString::fromLatin1("gn"));
	addOne(QString::fromLatin1("gp"));
	addOne(QString::fromLatin1("gq"));
	addOne(QString::fromLatin1("gr"));
	addOne(QString::fromLatin1("gs"));
	addOne(QString::fromLatin1("gt"));
	addOne(QString::fromLatin1("gu"));
	addOne(QString::fromLatin1("gw"));
	addOne(QString::fromLatin1("gy"));
	addOne(QString::fromLatin1("hk"));
	addOne(QString::fromLatin1("hm"));
	addOne(QString::fromLatin1("hn"));
	addOne(QString::fromLatin1("hr"));
	addOne(QString::fromLatin1("ht"));
	addOne(QString::fromLatin1("hu"));
	addOne(QString::fromLatin1("id"));
	addOne(QString::fromLatin1("ie"));
	addOne(QString::fromLatin1("il"));
	addOne(QString::fromLatin1("im"));
	addOne(QString::fromLatin1("in"));
	addOne(QString::fromLatin1("io"));
	addOne(QString::fromLatin1("iq"));
	addOne(QString::fromLatin1("ir"));
	addOne(QString::fromLatin1("is"));
	addOne(QString::fromLatin1("it"));
	addOne(QString::fromLatin1("je"));
	addOne(QString::fromLatin1("jm"));
	addOne(QString::fromLatin1("jo"));
	addOne(QString::fromLatin1("jp"));
	addOne(QString::fromLatin1("ke"));
	addOne(QString::fromLatin1("kg"));
	addOne(QString::fromLatin1("kh"));
	addOne(QString::fromLatin1("ki"));
	addOne(QString::fromLatin1("km"));
	addOne(QString::fromLatin1("kn"));
	addOne(QString::fromLatin1("kp"));
	addOne(QString::fromLatin1("kr"));
	addOne(QString::fromLatin1("kw"));
	addOne(QString::fromLatin1("ky"));
	addOne(QString::fromLatin1("kz"));
	addOne(QString::fromLatin1("la"));
	addOne(QString::fromLatin1("lb"));
	addOne(QString::fromLatin1("lc"));
	addOne(QString::fromLatin1("li"));
	addOne(QString::fromLatin1("lk"));
	addOne(QString::fromLatin1("lr"));
	addOne(QString::fromLatin1("ls"));
	addOne(QString::fromLatin1("lt"));
	addOne(QString::fromLatin1("lu"));
	addOne(QString::fromLatin1("lv"));
	addOne(QString::fromLatin1("ly"));
	addOne(QString::fromLatin1("ma"));
	addOne(QString::fromLatin1("mc"));
	addOne(QString::fromLatin1("md"));
	addOne(QString::fromLatin1("me"));
	addOne(QString::fromLatin1("mg"));
	addOne(QString::fromLatin1("mh"));
	addOne(QString::fromLatin1("mk"));
	addOne(QString::fromLatin1("ml"));
	addOne(QString::fromLatin1("mm"));
	addOne(QString::fromLatin1("mn"));
	addOne(QString::fromLatin1("mo"));
	addOne(QString::fromLatin1("mp"));
	addOne(QString::fromLatin1("mq"));
	addOne(QString::fromLatin1("mr"));
	addOne(QString::fromLatin1("ms"));
	addOne(QString::fromLatin1("mt"));
	addOne(QString::fromLatin1("mu"));
	addOne(QString::fromLatin1("mv"));
	addOne(QString::fromLatin1("mw"));
	addOne(QString::fromLatin1("mx"));
	addOne(QString::fromLatin1("my"));
	addOne(QString::fromLatin1("mz"));
	addOne(QString::fromLatin1("na"));
	addOne(QString::fromLatin1("nc"));
	addOne(QString::fromLatin1("ne"));
	addOne(QString::fromLatin1("nf"));
	addOne(QString::fromLatin1("ng"));
	addOne(QString::fromLatin1("ni"));
	addOne(QString::fromLatin1("nl"));
	addOne(QString::fromLatin1("no"));
	addOne(QString::fromLatin1("np"));
	addOne(QString::fromLatin1("nr"));
	addOne(QString::fromLatin1("nu"));
	addOne(QString::fromLatin1("nz"));
	addOne(QString::fromLatin1("om"));
	addOne(QString::fromLatin1("pa"));
	addOne(QString::fromLatin1("pe"));
	addOne(QString::fromLatin1("pf"));
	addOne(QString::fromLatin1("pg"));
	addOne(QString::fromLatin1("ph"));
	addOne(QString::fromLatin1("pk"));
	addOne(QString::fromLatin1("pl"));
	addOne(QString::fromLatin1("pm"));
	addOne(QString::fromLatin1("pn"));
	addOne(QString::fromLatin1("pr"));
	addOne(QString::fromLatin1("ps"));
	addOne(QString::fromLatin1("pt"));
	addOne(QString::fromLatin1("pw"));
	addOne(QString::fromLatin1("py"));
	addOne(QString::fromLatin1("qa"));
	addOne(QString::fromLatin1("re"));
	addOne(QString::fromLatin1("ro"));
	addOne(QString::fromLatin1("ru"));
	addOne(QString::fromLatin1("rs"));
	addOne(QString::fromLatin1("rw"));
	addOne(QString::fromLatin1("sa"));
	addOne(QString::fromLatin1("sb"));
	addOne(QString::fromLatin1("sc"));
	addOne(QString::fromLatin1("sd"));
	addOne(QString::fromLatin1("se"));
	addOne(QString::fromLatin1("sg"));
	addOne(QString::fromLatin1("sh"));
	addOne(QString::fromLatin1("si"));
	addOne(QString::fromLatin1("sj"));
	addOne(QString::fromLatin1("sk"));
	addOne(QString::fromLatin1("sl"));
	addOne(QString::fromLatin1("sm"));
	addOne(QString::fromLatin1("sn"));
	addOne(QString::fromLatin1("so"));
	addOne(QString::fromLatin1("sr"));
	addOne(QString::fromLatin1("ss"));
	addOne(QString::fromLatin1("st"));
	addOne(QString::fromLatin1("su"));
	addOne(QString::fromLatin1("sv"));
	addOne(QString::fromLatin1("sx"));
	addOne(QString::fromLatin1("sy"));
	addOne(QString::fromLatin1("sz"));
	addOne(QString::fromLatin1("tc"));
	addOne(QString::fromLatin1("td"));
	addOne(QString::fromLatin1("tf"));
	addOne(QString::fromLatin1("tg"));
	addOne(QString::fromLatin1("th"));
	addOne(QString::fromLatin1("tj"));
	addOne(QString::fromLatin1("tk"));
	addOne(QString::fromLatin1("tl"));
	addOne(QString::fromLatin1("tm"));
	addOne(QString::fromLatin1("tn"));
	addOne(QString::fromLatin1("to"));
	addOne(QString::fromLatin1("tp"));
	addOne(QString::fromLatin1("tr"));
	addOne(QString::fromLatin1("tt"));
	addOne(QString::fromLatin1("tv"));
	addOne(QString::fromLatin1("tw"));
	addOne(QString::fromLatin1("tz"));
	addOne(QString::fromLatin1("ua"));
	addOne(QString::fromLatin1("ug"));
	addOne(QString::fromLatin1("uk"));
	addOne(QString::fromLatin1("um"));
	addOne(QString::fromLatin1("us"));
	addOne(QString::fromLatin1("uy"));
	addOne(QString::fromLatin1("uz"));
	addOne(QString::fromLatin1("va"));
	addOne(QString::fromLatin1("vc"));
	addOne(QString::fromLatin1("ve"));
	addOne(QString::fromLatin1("vg"));
	addOne(QString::fromLatin1("vi"));
	addOne(QString::fromLatin1("vn"));
	addOne(QString::fromLatin1("vu"));
	addOne(QString::fromLatin1("wf"));
	addOne(QString::fromLatin1("ws"));
	addOne(QString::fromLatin1("ye"));
	addOne(QString::fromLatin1("yt"));
	addOne(QString::fromLatin1("yu"));
	addOne(QString::fromLatin1("za"));
	addOne(QString::fromLatin1("zm"));
	addOne(QString::fromLatin1("zw"));
	addOne(QString::fromLatin1("arpa"));
	addOne(QString::fromLatin1("aero"));
	addOne(QString::fromLatin1("asia"));
	addOne(QString::fromLatin1("biz"));
	addOne(QString::fromLatin1("cat"));
	addOne(QString::fromLatin1("com"));
	addOne(QString::fromLatin1("coop"));
	addOne(QString::fromLatin1("info"));
	addOne(QString::fromLatin1("int"));
	addOne(QString::fromLatin1("jobs"));
	addOne(QString::fromLatin1("mobi"));
	addOne(QString::fromLatin1("museum"));
	addOne(QString::fromLatin1("name"));
	addOne(QString::fromLatin1("net"));
	addOne(QString::fromLatin1("org"));
	addOne(QString::fromLatin1("post"));
	addOne(QString::fromLatin1("pro"));
	addOne(QString::fromLatin1("tel"));
	addOne(QString::fromLatin1("travel"));
	addOne(QString::fromLatin1("xxx"));
	addOne(QString::fromLatin1("edu"));
	addOne(QString::fromLatin1("gov"));
	addOne(QString::fromLatin1("mil"));
	addOne(QString::fromLatin1("local"));
	addOne(QString::fromLatin1("xn--lgbbat1ad8j"));
	addOne(QString::fromLatin1("xn--54b7fta0cc"));
	addOne(QString::fromLatin1("xn--fiqs8s"));
	addOne(QString::fromLatin1("xn--fiqz9s"));
	addOne(QString::fromLatin1("xn--wgbh1c"));
	addOne(QString::fromLatin1("xn--node"));
	addOne(QString::fromLatin1("xn--j6w193g"));
	addOne(QString::fromLatin1("xn--h2brj9c"));
	addOne(QString::fromLatin1("xn--mgbbh1a71e"));
	addOne(QString::fromLatin1("xn--fpcrj9c3d"));
	addOne(QString::fromLatin1("xn--gecrj9c"));
	addOne(QString::fromLatin1("xn--s9brj9c"));
	addOne(QString::fromLatin1("xn--xkc2dl3a5ee0h"));
	addOne(QString::fromLatin1("xn--45brj9c"));
	addOne(QString::fromLatin1("xn--mgba3a4f16a"));
	addOne(QString::fromLatin1("xn--mgbayh7gpa"));
	addOne(QString::fromLatin1("xn--80ao21a"));
	addOne(QString::fromLatin1("xn--mgbx4cd0ab"));
	addOne(QString::fromLatin1("xn--l1acc"));
	addOne(QString::fromLatin1("xn--mgbc0a9azcg"));
	addOne(QString::fromLatin1("xn--mgb9awbf"));
	addOne(QString::fromLatin1("xn--mgbai9azgqp6j"));
	addOne(QString::fromLatin1("xn--ygbi2ammx"));
	addOne(QString::fromLatin1("xn--wgbl6a"));
	addOne(QString::fromLatin1("xn--p1ai"));
	addOne(QString::fromLatin1("xn--mgberp4a5d4ar"));
	addOne(QString::fromLatin1("xn--90a3ac"));
	addOne(QString::fromLatin1("xn--yfro4i67o"));
	addOne(QString::fromLatin1("xn--clchc0ea0b2g2a9gcd"));
	addOne(QString::fromLatin1("xn--3e0b707e"));
	addOne(QString::fromLatin1("xn--fzc2c9e2c"));
	addOne(QString::fromLatin1("xn--xkc2al3hye2a"));
	addOne(QString::fromLatin1("xn--mgbtf8fl"));
	addOne(QString::fromLatin1("xn--kprw13d"));
	addOne(QString::fromLatin1("xn--kpry57d"));
	addOne(QString::fromLatin1("xn--o3cw4h"));
	addOne(QString::fromLatin1("xn--pgbs0dh"));
	addOne(QString::fromLatin1("xn--j1amh"));
	addOne(QString::fromLatin1("xn--mgbaam7a8h"));
	addOne(QString::fromLatin1("xn--mgb2ddes"));
	addOne(QString::fromLatin1("xn--ogbpf8fl"));
	addOne(QString::fromUtf8("\xd1\x80\xd1\x84"));
	return result;
}

bool IsBad(QChar ch) {
	return (ch.unicode() == 0)
		|| (ch.unicode() >= 8232 && ch.unicode() < 8237)
		|| (ch.unicode() >= 65024 && ch.unicode() < 65040 && ch.unicode() != 65039)
		|| (ch.unicode() >= 127 && ch.unicode() < 160 && ch.unicode() != 156)

		// qt harfbuzz crash see https://github.com/telegramdesktop/tdesktop/issues/4551
		|| (false && ch.unicode() == 6158);
}

bool IsAlmostLinkEnd(QChar ch) {
	switch (ch.unicode()) {
	case '?':
	case ',':
	case '.':
	case '"':
	case ':':
	case '!':
	case '\'':
		return true;
	default:
		break;
	}
	return false;
}

bool IsLinkEnd(QChar ch) {
	return IsBad(ch)
		|| IsSpace(ch)
		|| IsNewline(ch)
		|| ch.isLowSurrogate()
		|| ch.isHighSurrogate();
}

bool IsNewline(QChar ch) {
	return (ch == QChar::LineFeed)
		|| (ch.unicode() == 156);
}

bool IsSpace(QChar ch) {
	return ch.isSpace()
		|| (ch.unicode() < 32)
		|| (ch == QChar::ParagraphSeparator)
		|| (ch == QChar::LineSeparator)
		|| (ch == QChar::ObjectReplacementCharacter)
		|| (ch == QChar::CarriageReturn)
		|| (ch == QChar::Tabulation);
}
struct TagStartExpression {
	QString tag;
	QString goodBefore;
	QString badAfter;
	QString badBefore;
	QString goodAfter;
};

constexpr auto kTagBoldIndex = 0;
constexpr auto kTagItalicIndex = 1;
//constexpr auto kTagUnderlineIndex = 2;
constexpr auto kTagStrikeOutIndex = 2;
constexpr auto kTagCodeIndex = 3;
constexpr auto kTagPreIndex = 4;
constexpr auto kTagSpoilerIndex = 5;
constexpr auto kInvalidPosition = std::numeric_limits<int>::max() / 2;

class TagSearchItem {
public:
	enum class Edge {
		Open,
		Close,
	};

	int matchPosition(Edge edge) const {
		return (_position >= 0) ? _position : kInvalidPosition;
	}

	void applyOffset(int offset) {
		if (_position < offset) {
			_position = -1;
		}
		_offset = std::max(_offset, offset);
	}

	void fill(
			const QString &text,
			Edge edge,
			const TagStartExpression &expression) {
		const auto length = text.size();
		const auto &tag = expression.tag;
		const auto tagLength = tag.size();
		const auto isGoodBefore = [&](QChar ch) {
			return expression.goodBefore.isEmpty()
				|| (expression.goodBefore.indexOf(ch) >= 0);
		};
		const auto isBadAfter = [&](QChar ch) {
			return !expression.badAfter.isEmpty()
				&& (expression.badAfter.indexOf(ch) >= 0);
		};
		const auto isBadBefore = [&](QChar ch) {
			return !expression.badBefore.isEmpty()
				&& (expression.badBefore.indexOf(ch) >= 0);
		};
		const auto isGoodAfter = [&](QChar ch) {
			return expression.goodAfter.isEmpty()
				|| (expression.goodAfter.indexOf(ch) >= 0);
		};
		const auto check = [&](Edge edge) {
			if (_position > 0) {
				const auto before = text[_position - 1];
				if (tag == kTagPre && before != '\n' && before != '\r') {
					return false;
				}
				if ((edge == Edge::Open && !isGoodBefore(before))
					|| (edge == Edge::Close && isBadBefore(before))) {
					return false;
				}
			}
			if (_position + tagLength < length) {
				const auto after = text[_position + tagLength];
				if ((edge == Edge::Open && isBadAfter(after))
					|| (edge == Edge::Close && !isGoodAfter(after))) {
					return false;
				}
			}
			return true;
		};
		const auto edgeIndex = static_cast<int>(edge);
		if (_position >= 0) {
			if (_checked[edgeIndex]) {
				return;
			} else if (check(edge)) {
				_checked[edgeIndex] = true;
				return;
			} else {
				_checked = { { false, false } };
			}
		}
		while (true) {
			_position = text.indexOf(tag, _offset);
			if (_position < 0) {
				_offset = _position = kInvalidPosition;
				break;
			}
			_offset = _position + tagLength;
			if (check(edge)) {
				break;
			} else {
				continue;
			}
		}
		if (_position == kInvalidPosition) {
			_checked = { { true, true } };
		} else {
			_checked = { { false, false } };
			_checked[edgeIndex] = true;
		}
	}

private:
	int _offset = 0;
	int _position = -1;
	std::array<bool, 2> _checked = { { false, false } };

};

const std::vector<TagStartExpression> &TagStartExpressions() {
	static auto cached = std::vector<TagStartExpression> {
		{
			kTagBold,
			MarkdownBoldGoodBefore(),
			MarkdownBoldBadAfter(),
			MarkdownBoldBadAfter(),
			MarkdownBoldGoodBefore()
		},
		{
			kTagItalic,
			MarkdownItalicGoodBefore(),
			MarkdownItalicBadAfter(),
			MarkdownItalicBadAfter(),
			MarkdownItalicGoodBefore()
		},
		//{
		//	kTagUnderline,
		//	MarkdownUnderlineGoodBefore(),
		//	MarkdownUnderlineBadAfter(),
		//	MarkdownUnderlineBadAfter(),
		//	MarkdownUnderlineGoodBefore()
		//},
		{
			kTagStrikeOut,
			MarkdownStrikeOutGoodBefore(),
			MarkdownStrikeOutBadAfter(),
			MarkdownStrikeOutBadAfter(),
			QString(),
		},
		{
			kTagCode,
			MarkdownCodeGoodBefore(),
			MarkdownCodeBadAfter(),
			MarkdownCodeBadAfter(),
			MarkdownCodeGoodBefore()
		},
		{
			kTagPre,
			MarkdownPreGoodBefore(),
			MarkdownPreBadAfter(),
			MarkdownPreBadAfter(),
			MarkdownPreGoodBefore()
		},
		{
			kTagSpoiler,
			MarkdownSpoilerGoodBefore(),
			MarkdownSpoilerBadAfter(),
			MarkdownSpoilerBadAfter(),
			MarkdownSpoilerGoodBefore()
		},
	};
	return cached;
}

const std::map<QString, int> &TagIndices() {
	static auto cached = std::map<QString, int> {
		{ kTagBold, kTagBoldIndex },
		{ kTagItalic, kTagItalicIndex },
		//{ kTagUnderline, kTagUnderlineIndex },
		{ kTagStrikeOut, kTagStrikeOutIndex },
		{ kTagCode, kTagCodeIndex },
		{ kTagPre, kTagPreIndex },
		{ kTagSpoiler, kTagSpoilerIndex },
	};
	return cached;
}

bool DoesTagFinishByNewline(const QString &tag) {
	return (tag == kTagCode);
}

class MarkdownTagAccumulator {
public:
	using Edge = TagSearchItem::Edge;

	MarkdownTagAccumulator(std::vector<MarkdownTag> *tags)
	: _tags(tags)
	, _expressions(TagStartExpressions())
	, _tagIndices(TagIndices())
	, _items(_expressions.size()) {
	}

	// Here we use the fact that text either contains only emoji
	// { adjustedTextLength = text.size() * (emojiLength - 1) }
	// or contains no emoji at all and can have tag edges in the middle
	// { adjustedTextLength = 0 }.
	//
	// Otherwise we would have to pass emoji positions inside text.
	void feed(
			const QString &text,
			int adjustedTextLength,
			const QString &textTag) {
		if (!_tags) {
			return;
		}
		const auto guard = qScopeGuard([&] {
			_currentInternalLength += text.size();
			_currentAdjustedLength += adjustedTextLength;
		});
		if (!textTag.isEmpty()) {
			finishTags();
			return;
		}
		for (auto &item : _items) {
			item = TagSearchItem();
		}
		auto tryFinishTag = _currentTag;
		while (true) {
			for (; tryFinishTag != _currentFreeTag; ++tryFinishTag) {
				auto &tag = (*_tags)[tryFinishTag];
				if (tag.internalLength >= 0) {
					continue;
				}

				const auto i = _tagIndices.find(tag.tag);
				Q_ASSERT(i != end(_tagIndices));
				const auto tagIndex = i->second;

				const auto atLeastOffset =
					tag.internalStart
					+ tag.tag.size()
					+ 1
					- _currentInternalLength;
				_items[tagIndex].applyOffset(atLeastOffset);

				fillItem(
					tagIndex,
					text,
					Edge::Close);
				if (finishByNewline(tryFinishTag, text, tagIndex)) {
					continue;
				}
				const auto position = matchPosition(tagIndex, Edge::Close);
				if (position < kInvalidPosition) {
					const auto till = position + tag.tag.size();
					finishTag(tryFinishTag, till, true);
					_items[tagIndex].applyOffset(till);
				}
			}
			for (auto i = 0, count = int(_items.size()); i != count; ++i) {
				fillItem(i, text, Edge::Open);
			}
			const auto min = minIndex(Edge::Open);
			if (min < 0) {
				return;
			}
			startTag(matchPosition(min, Edge::Open), _expressions[min].tag);
		}
	}

	void finish() {
		if (!_tags) {
			return;
		}
		finishTags();
		if (_currentTag < _tags->size()) {
			_tags->resize(_currentTag);
		}
	}

private:
	void finishTag(int index, int offsetFromAccumulated, bool closed) {
		Q_ASSERT(_tags != nullptr);
		Q_ASSERT(index >= 0 && index < _tags->size());

		auto &tag = (*_tags)[index];
		if (tag.internalLength < 0) {
			tag.internalLength = _currentInternalLength
				+ offsetFromAccumulated
				- tag.internalStart;
			tag.adjustedLength = _currentAdjustedLength
				+ offsetFromAccumulated
				- tag.adjustedStart;
			tag.closed = closed;
		}
		if (index == _currentTag) {
			++_currentTag;
		}
	}
	bool finishByNewline(
			int index,
			const QString &text,
			int tagIndex) {
		Q_ASSERT(_tags != nullptr);
		Q_ASSERT(index >= 0 && index < _tags->size());

		auto &tag = (*_tags)[index];

		if (!DoesTagFinishByNewline(tag.tag)) {
			return false;
		}
		const auto endPosition = newlinePosition(
			text,
			std::max(0, tag.internalStart + 1 - _currentInternalLength));
		if (matchPosition(tagIndex, Edge::Close) <= endPosition) {
			return false;
		}
		finishTag(index, endPosition, false);
		return true;
	}
	void finishTags() {
		while (_currentTag != _currentFreeTag) {
			finishTag(_currentTag, 0, false);
		}
	}
	void startTag(int offsetFromAccumulated, const QString &tag) {
		Q_ASSERT(_tags != nullptr);

		const auto newTag = MarkdownTag{
			_currentInternalLength + offsetFromAccumulated,
			-1,
			_currentAdjustedLength + offsetFromAccumulated,
			-1,
			false,
			tag
		};
		if (_currentFreeTag < _tags->size()) {
			(*_tags)[_currentFreeTag] = newTag;
		} else {
			_tags->push_back(newTag);
		}
		++_currentFreeTag;
	}
	void fillItem(int index, const QString &text, Edge edge) {
		Q_ASSERT(index >= 0 && index < _items.size());

		_items[index].fill(text, edge, _expressions[index]);
	}
	int matchPosition(int index, Edge edge) const {
		Q_ASSERT(index >= 0 && index < _items.size());

		return _items[index].matchPosition(edge);
	}
	int newlinePosition(const QString &text, int offset) const {
		const auto length = text.size();
		if (offset < length) {
			const auto begin = text.data();
			const auto end = begin + length;
			for (auto ch = begin + offset; ch != end; ++ch) {
				if (IsNewline(*ch)) {
					return (ch - begin);
				}
			}
		}
		return kInvalidPosition;
	}
	int minIndex(Edge edge) const {
		auto result = -1;
		auto minPosition = kInvalidPosition;
		for (auto i = 0, count = int(_items.size()); i != count; ++i) {
			const auto position = matchPosition(i, edge);
			if (position < minPosition) {
				minPosition = position;
				result = i;
			}
		}
		return result;
	}
	int minIndexForFinish(const std::vector<int> &indices) const {
		const auto tagIndex = indices[0];
		auto result = -1;
		auto minPosition = kInvalidPosition;
		for (auto i : indices) {
			const auto edge = (i == tagIndex) ? Edge::Close : Edge::Open;
			const auto position = matchPosition(i, edge);
			if (position < minPosition) {
				minPosition = position;
				result = i;
			}
		}
		return result;
	}

	std::vector<MarkdownTag> *_tags = nullptr;
	const std::vector<TagStartExpression> &_expressions;
	const std::map<QString, int> &_tagIndices;
	std::vector<TagSearchItem> _items;

	int _currentTag = 0;
	int _currentFreeTag = 0;
	int _currentInternalLength = 0;
	int _currentAdjustedLength = 0;

};


// flags=0 branch of native TextUtilities::ParseEntities. Its domain/protocol/TLD,
// email and balanced path rules are shared here only for Markdown intersections.
QVector<QPair<int,int>> LinkRanges(const QString& text) {
    static const QRegularExpression domain(ExpressionDomain(),QRegularExpression::UseUnicodePropertiesOption);
    static const QRegularExpression explicitDomain(ExpressionDomainExplicit(),QRegularExpression::UseUnicodePropertiesOption);
    static const QRegularExpression mail("[a-zA-Z\\-_\\.0-9]{1,256}$",QRegularExpression::UseUnicodePropertiesOption);
    static const auto topDomains=CreateValidTopDomains();
    static const QSet<QString> protocols={"itmss","http","https","ftp","tg"};
    QVector<QPair<int,int>> result;int offset=0,matchOffset=0;const int length=text.size();
    while(offset<length) {
        auto m=domain.match(text,matchOffset);auto e=explicitDomain.match(text,matchOffset);
        if(!m.hasMatch() && !e.hasMatch()) break;
        if(e.hasMatch() && (!m.hasMatch() || e.capturedStart()<m.capturedStart())) m=e;
        const int from=m.capturedStart(),till=m.capturedEnd();const auto protocol=m.captured(1).toLower();
        int start=from,end=till;bool email=false;
        if(protocol.isEmpty() && from>offset+1 && text[from-1]==QChar('@')) {
            const auto name=mail.match(text.mid(offset,from-offset-1));
            if(name.hasMatch()) {start=offset+name.capturedStart();email=true;}
        }
        if(!email) {
            if((!protocol.isEmpty() && !protocols.contains(protocol)) || (protocol.isEmpty() && !topDomains.contains(m.captured(3).toLower()))) {matchOffset=till;continue;}
            QStack<int> brackets;int p=till;
            for(;p<length;++p) {
                auto ch=text[p];if(IsLinkEnd(ch)) break;
                if(IsAlmostLinkEnd(ch)) {
                    int q=p+1;while(q<length && IsAlmostLinkEnd(text[q])) ++q;
                    if(q>=length || IsLinkEnd(text[q])) break;
                    p=q;ch=text[p];
                }
                if(ch=='(' || ch=='[' || ch=='{' || ch=='<') brackets.push(p);
                else if(ch==')' || ch==']' || ch=='}' || ch=='>') {
                    if(brackets.isEmpty()) break;
                    const int q=brackets.pop();const auto open=text[q];
                    if((ch==')' && open!='(') || (ch==']' && open!='[') || (ch=='}' && open!='{') || (ch=='>' && open!='<')) {p=q;break;}
                }
            }
            if(p>till && text[till]!='/' && text[till]!='?') {matchOffset=till;continue;}
            end=p;
        }
        result.push_back({start,end});offset=matchOffset=end;
    }
    return result;
}

} // namespace native_typed_markdown

namespace native_about_text {
using native_typed_markdown::Quotes;
QString ExpressionSeparators(const QString &additional) {
	static const auto quotes = Quotes();
	return QString::fromUtf8("\\s\\.,:;<>|'\"\\[\\]\\{\\}\\~\\!\\?\\%\\^\\(\\)\\-\\+=\\x10") + quotes + additional;
}

QString ExpressionMention() {
	return QString::fromUtf8("(^|[") + ExpressionSeparators(QString::fromUtf8("`\\*/")) + QString::fromUtf8("])@[A-Za-z_0-9]{1,32}([\\W]|$)");
}

}

QVector<NativeTextLinkRange> native_detect_text_links(const QString& text,bool mentions) {
    using namespace native_typed_markdown;
    // Preserve source domain/email/path matching, and source mention ordering.
    static const QRegularExpression mentionExpression(native_about_text::ExpressionMention(),QRegularExpression::UseUnicodePropertiesOption);
    static const QRegularExpression emailExpression("^[a-zA-Z\\-_\\.0-9]{1,256}@[^/?#]+$",QRegularExpression::UseUnicodePropertiesOption);
    QVector<NativeTextLinkRange> result;int offset=0;
    while(offset<text.size()){
        const auto domains=LinkRanges(text.mid(offset));
        const int domainStart=domains.isEmpty()?std::numeric_limits<int>::max():offset+domains.front().first;
        const int domainEnd=domains.isEmpty()?domainStart:offset+domains.front().second;
        int mentionStart=std::numeric_limits<int>::max(),mentionEnd=mentionStart;
        if(mentions){
            int skip=offset;
            while(skip<text.size()){
                const auto match=mentionExpression.match(text,skip);if(!match.hasMatch())break;
                const int from=match.capturedStart()+(!match.capturedView(1).isEmpty()?1:0),till=match.capturedEnd()-(!match.capturedView(2).isEmpty()?1:0);
                if(till>from+1&&text[from+1].isLetter()&&text[till-1].isLetterOrNumber()){mentionStart=from;mentionEnd=till;break;}
                skip=std::max(skip+1,till);if(skip<text.size()&&text[skip].isLowSurrogate())++skip;
            }
        }
        if(mentionStart<domainStart){result.push_back({mentionStart,mentionEnd-mentionStart,NativeTextLinkKind::Mention});offset=mentionEnd;}
        else if(domainStart!=std::numeric_limits<int>::max()){
            const auto token=text.mid(domainStart,domainEnd-domainStart);
            result.push_back({domainStart,domainEnd-domainStart,emailExpression.match(token).hasMatch()?NativeTextLinkKind::Email:NativeTextLinkKind::Url});offset=domainEnd;
        }else break;
    }
    return result;
}

// UrlClickHandler::EncodeForOpening: explicit entity-kind and QString-literal adapters.
QString native_text_link_target(NativeTextLinkKind kind,const QString& originalUrl) {
    if(kind!=NativeTextLinkKind::Url)return originalUrl;
    const auto at=originalUrl.indexOf('@'),slash=originalUrl.indexOf('/');if(at>0&&(slash<0||slash>at))return originalUrl;
    static const QRegularExpression ton("^[^/@:]+\\.ton($|/)");
    if(ton.match(originalUrl.toLower()).hasMatch())return "tonsite://"+originalUrl;
    const auto url=QUrl(originalUrl);const auto good=QUrl(url.isValid()?url.toEncoded():QString());const auto result=good.isValid()?QString::fromUtf8(good.toEncoded()):originalUrl;
    static const QRegularExpression protocol("^[a-zA-Z]+:");
    return !result.isEmpty()&&!protocol.match(result).hasMatch()?"https://"+result:result;
}

NativeRichTextState native_apply_typed_markdown(const NativeRichTextState& state) {
    using namespace native_typed_markdown;
    const auto& text=state.text;const int size=text.size();
    std::vector<MarkdownTag> markdown;MarkdownTagAccumulator accumulator(&markdown);
    // Native feeds document fragments,with block tags suppressing Markdown and
    // the preceding fragment's tag on hard paragraph separators. A state has
    // no embedded objects;split at the same semantic tag/paragraph boundaries.
    auto tagsAt=[&](int position) {
        QString tags;
        for(const auto& span:state.spans) if(position>=span.offset && position<span.offset+span.length) tags+=span.tags;
        for(const auto& block:state.blocks) if(position>=block.position && position<block.position+block.length) tags+=block.tag;
        return tags;
    };
    QString lastTag;
    for(int from=0;from<size;) {
        if(text[from]=='\n') {accumulator.feed(QString(1,'\n'),1,lastTag);++from;continue;}
        const auto tag=tagsAt(from);int till=from+1;
        while(till<size && text[till]!='\n' && tagsAt(till)==tag) ++till;
        auto fragment=text.mid(from,till-from);fragment.replace(QChar(156),QLatin1Char('\n'));
        accumulator.feed(fragment,fragment.size(),tag);lastTag=tag;from=till;
    }
    accumulator.finish();if(markdown.empty()) return state;
    const auto links=LinkRanges(text);
    struct Replacement {int from,till,inner,length;QString tag;};QVector<Replacement> replacements;
    QString parsed;int from=0;
    for(const auto& tag:markdown) {
        const int delimiter=tag.tag.size(),end=tag.adjustedStart+tag.adjustedLength;
        int inner=tag.adjustedStart+delimiter,length=tag.adjustedLength-2*delimiter;
        if(!tag.closed || tag.adjustedStart<from || length<=0) continue;
        bool overlap=false;
        for(const auto& span:state.spans) overlap|=span.offset<end && span.offset+span.length>tag.adjustedStart;
        for(const auto& block:state.blocks) overlap|=block.position<end && block.position+block.length>tag.adjustedStart;
        for(const auto& link:links) overlap|=link.first<end && link.second>tag.adjustedStart && (link.first<tag.adjustedStart || link.second>end);
        if(overlap) continue;
        parsed+=text.mid(from,tag.adjustedStart-from);auto id=tag.tag;
        if(id==kTagPre) {
            static const QRegularExpression language("^([a-zA-Z0-9\\+\\-]+)[\\r\\n]");
            const auto match=language.match(QStringView(text).mid(inner,length));
            if(match.hasMatch()) {const auto name=match.captured(1);inner+=name.size()+1;length-=name.size()+1;id+=name.toLower();}
            else if(IsNewline(text[inner]) && (parsed.isEmpty() || IsNewline(parsed.back()))) {++inner;--length;}
            const int innerEnd=inner+length;
            if(length>0 && IsNewline(text[innerEnd-1]) && (size<=innerEnd+delimiter || IsNewline(text[innerEnd+delimiter]))) --length;
        }
        replacements.push_back({tag.adjustedStart,end,inner,std::max(0,length),id});
        if(length>0) parsed+=text.mid(inner,length);
        from=end;
    }
    if(replacements.empty()) return state;
    parsed+=text.mid(from);
    NativeRichTextState result;result.text=parsed;
    const auto mapped=[&](int position) {
        int removed=0;
        for(const auto& r:replacements) {
            if(position<=r.from) break;
            if(position<r.till) return r.from-removed+std::clamp(position-r.inner,0,r.length);
            removed+=r.till-r.from-r.length;
        }
        return position-removed;
    };
    auto raw=state.rawText;auto normalized=raw;normalized.replace(QChar::LineSeparator,QLatin1Char('\n'));
    if(raw.isEmpty() || normalized!=state.text) raw=text;
    QString resultRaw;from=0;
    for(const auto& r:replacements) {resultRaw+=raw.mid(from,r.from-from);resultRaw+=raw.mid(r.inner,r.length);from=r.till;}
    resultRaw+=raw.mid(from);if(resultRaw!=result.text) result.rawText=resultRaw;
    for(const auto& span:state.spans) result.spans.push_back({mapped(span.offset),span.length,span.tags});
    for(const auto& block:state.blocks) result.blocks.push_back({mapped(block.position),block.length,block.quoteId,block.tag});
    int nextQuoteId=0;for(const auto& block:result.blocks) nextQuoteId=std::max(nextQuoteId,block.quoteId);
    for(const auto& r:replacements) if(r.length>0) {
        const int offset=mapped(r.from);result.spans.push_back({offset,r.length,r.tag});
        if(r.tag.startsWith(kTagPre)) {
            const int blockLength=r.length-(result.text[offset+r.length-1]=='\n' ? 1 : 0);
            result.blocks.push_back({offset,blockLength,++nextQuoteId,r.tag});
            for(int i=offset;i<offset+blockLength;++i) if(resultRaw[i]=='\n') resultRaw[i]=QChar::LineSeparator;
        }
    }
    result.rawText=resultRaw==result.text ? QString() : resultRaw;
    std::sort(result.spans.begin(),result.spans.end(),[](const auto& a,const auto& b) {return a.offset<b.offset;});
    return result;
}

bool native_requires_rich_submission(const NativeRichTextState& state) {
    const auto applied=native_apply_typed_markdown(state);
    // Even an empty pre block can consume delimiters without leaving an
    // entity. Never leak those raw markers through the plain-only transport.
    return applied.hasFormatting() || applied.text!=state.text;
}

} // namespace telegram_like::client::app_desktop
