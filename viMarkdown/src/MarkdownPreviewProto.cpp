#include "MarkdownPreviewProto.h"
#include "TextDocument.h"

#include <QFileInfo>
#include <QFontMetricsF>
#include <QImage>
#include <QPainter>
#include <QPaintEvent>
#include <QRegularExpression>
#include <QUrl>

namespace {
constexpr qreal kHeadingBarGap = 8.0;
constexpr int kMaxInlineDepth = 32;

struct ProtoCssRule {
	QString selector;
	QString declarations;
};

void parseProtoCssRules(const QString &cssText, QVector<ProtoCssRule> &outRules)
{
	QString s = cssText;
	static const QRegularExpression reComment(QStringLiteral(R"(/\*.*?\*/)"), QRegularExpression::DotMatchesEverythingOption);
	s.remove(reComment);
	qsizetype pos = 0;
	const qsizetype len = s.size();
	while( pos < len ) {
		const qsizetype openB = s.indexOf(QChar('{'), pos);
		if( openB < 0 ) break;
		const qsizetype closeB = s.indexOf(QChar('}'), openB + 1);
		if( closeB < 0 ) break;
		const QString selGroup = s.mid(pos, openB - pos).trimmed();
		const QString decls = s.mid(openB + 1, closeB - openB - 1).trimmed();
		if( !selGroup.isEmpty() && !decls.isEmpty() ) {
			for( const QString &sel : selGroup.split(QChar(','), Qt::SkipEmptyParts) ) {
				const QString t = sel.trimmed();
				if( !t.isEmpty() )
					outRules.append({t, decls});
			}
		}
		pos = closeB + 1;
	}
}

void applyProtoCssDeclarations(const QString &decls, RichCharStyle &st, qreal basePt)
{
	const QStringList parts = decls.split(QChar(';'), Qt::SkipEmptyParts);
	for( const QString &part : parts ) {
		const qsizetype colon = part.indexOf(QChar(':'));
		if( colon <= 0 ) continue;
		const QString key = part.left(colon).trimmed().toLower();
		const QString val = part.mid(colon + 1).trimmed();
		if( val.isEmpty() ) continue;

		if( key == QStringLiteral("color") ) {
			const QColor c = QColor::fromString(val);
			if( c.isValid() ) st.foreground = c;
		} else if( key == QStringLiteral("background-color") || key == QStringLiteral("background") ) {
			const QColor c = QColor::fromString(val);
			if( c.isValid() ) st.background = c;
		} else if( key == QStringLiteral("font-weight") ) {
			const QString lv = val.toLower();
			if( lv == QStringLiteral("bold") || lv == QStringLiteral("bolder") || lv.toInt() >= 600 )
				st.bold = true;
			else if( lv == QStringLiteral("normal") || lv == QStringLiteral("lighter") )
				st.bold = false;
		} else if( key == QStringLiteral("font-style") ) {
			const QString lv = val.toLower();
			if( lv == QStringLiteral("italic") || lv == QStringLiteral("oblique") )
				st.italic = true;
			else if( lv == QStringLiteral("normal") )
				st.italic = false;
		} else if( key == QStringLiteral("text-decoration") ) {
			const QString lv = val.toLower();
			if( lv.contains(QStringLiteral("underline")) ) st.underline = true;
			if( lv.contains(QStringLiteral("line-through")) ) st.strikeOut = true;
			if( lv == QStringLiteral("none") ) { st.underline = false; st.strikeOut = false; }
		} else if( key == QStringLiteral("font-family") ) {
			QString fam = val.split(QChar(','), Qt::SkipEmptyParts).value(0).trimmed();
			if( fam.size() >= 2 && ((fam.front() == QChar('"') && fam.back() == QChar('"'))
				|| (fam.front() == QChar('\'') && fam.back() == QChar('\''))) )
				fam = fam.mid(1, fam.size() - 2);
			if( !fam.isEmpty() ) st.fontFamily = fam;
		} else if( key == QStringLiteral("font-size") ) {
			const QString lv = val.toLower();
			bool ok = false;
			qreal pt = 0.0;
			if( lv.endsWith(QStringLiteral("pt")) ) {
				pt = lv.left(lv.size() - 2).trimmed().toDouble(&ok);
			} else if( lv.endsWith(QStringLiteral("px")) ) {
				const qreal px = lv.left(lv.size() - 2).trimmed().toDouble(&ok);
				if( ok ) pt = px * 0.75;
			} else if( lv.endsWith(QChar('%')) ) {
				const qreal pct = lv.left(lv.size() - 1).trimmed().toDouble(&ok);
				if( ok ) pt = basePt * (pct / 100.0);
			} else if( lv.endsWith(QStringLiteral("rem")) ) {
				const qreal em = lv.left(lv.size() - 3).trimmed().toDouble(&ok);
				if( ok ) pt = basePt * em;
			} else if( lv.endsWith(QStringLiteral("em")) ) {
				const qreal em = lv.left(lv.size() - 2).trimmed().toDouble(&ok);
				if( ok ) pt = basePt * em;
			}
			if( ok && pt > 0.0 )
				st.fontPointSize = qBound(4.0, pt, 128.0);
		}
	}
}

bool protoSelectorMatches(const QString &selector, const QString &tag, const QString &id, const QStringList &classes)
{
	QString s = selector.trimmed();
	if( s.isEmpty() ) return false;
	if( s == QStringLiteral("*") ) return true;

	QString reqTag, reqId;
	QStringList reqClasses;
	qsizetype i = 0;
	const qsizetype len = s.size();
	if( i < len && s[i] != QChar('#') && s[i] != QChar('.') ) {
		const qsizetype start = i;
		while( i < len && s[i] != QChar('#') && s[i] != QChar('.') ) ++i;
		reqTag = s.mid(start, i - start).toLower();
	}
	while( i < len ) {
		const QChar kind = s[i++];
		const qsizetype start = i;
		while( i < len && s[i] != QChar('#') && s[i] != QChar('.') ) ++i;
		const QString name = s.mid(start, i - start);
		if( name.isEmpty() ) return false;
		if( kind == QChar('#') ) reqId = name;
		else if( kind == QChar('.') ) reqClasses.append(name);
	}
	if( !reqTag.isEmpty() && reqTag != tag.toLower() ) return false;
	if( !reqId.isEmpty() && reqId != id ) return false;
	for( const QString &c : reqClasses ) {
		if( !classes.contains(c) ) return false;
	}
	return !reqTag.isEmpty() || !reqId.isEmpty() || !reqClasses.isEmpty();
}

void applyMatchingProtoCssRules(const QVector<ProtoCssRule> *rules, const QString &tag, const QString &id, const QStringList &classes, RichCharStyle &st, qreal basePt)
{
	if( !rules || rules->isEmpty() ) return;
	for( const ProtoCssRule &r : *rules ) {
		if( protoSelectorMatches(r.selector, tag, id, classes) )
			applyProtoCssDeclarations(r.declarations, st, basePt);
	}
}

bool parseTocDirectiveLine(const QString &line, int *outDepth = nullptr)
{
	if( outDepth )
		*outDepth = 2;
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') )
		++i;
	const QStringView rest = QStringView(line).mid(i).trimmed();
	if( !rest.startsWith(u"::toc", Qt::CaseInsensitive) )
		return false;
	const QStringView rawAfter = rest.mid(5);
	if( rawAfter.isEmpty() )
		return true;
	if( !rawAfter[0].isSpace() )
		return false;
	const QStringView body = rawAfter.trimmed();
	int depth = 2;
	qsizetype p = 0;
	const qsizetype blen = body.size();
	while( p < blen ) {
		while( p < blen && (body[p].isSpace() || body[p] == QChar(',') || body[p] == QChar(';')) )
			++p;
		if( p >= blen ) break;
		const qsizetype kStart = p;
		while( p < blen && !body[p].isSpace() && body[p] != QChar('=') && body[p] != QChar(',') && body[p] != QChar(';') )
			++p;
		const QString key = body.mid(kStart, p - kStart).toString().toLower();
		while( p < blen && body[p].isSpace() ) ++p;
		if( p >= blen || body[p] != QChar('=') )
			return false;
		++p;
		while( p < blen && body[p].isSpace() ) ++p;
		QString val;
		if( p < blen && (body[p] == QChar('"') || body[p] == QChar('\'')) ) {
			const QChar q = body[p++];
			const qsizetype vStart = p;
			while( p < blen && body[p] != q ) ++p;
			val = body.mid(vStart, p - vStart).toString();
			if( p < blen && body[p] == q ) ++p;
		} else {
			const qsizetype vStart = p;
			while( p < blen && !body[p].isSpace() && body[p] != QChar(',') && body[p] != QChar(';') ) ++p;
			val = body.mid(vStart, p - vStart).toString();
		}
		if( key == QStringLiteral("depth") ) {
			bool ok = false;
			const int n = val.trimmed().toInt(&ok);
			if( !ok || n < 1 ) return false;
			depth = qBound(1, n, 6);
		} else {
			return false;
		}
	}
	if( outDepth )
		*outDepth = depth;
	return true;
}

bool isStyleFenceOpen(const QString &line)
{
	const QString t = line.trimmed();
	if( !t.startsWith(QStringLiteral(":::")) )
		return false;
	qsizetype c = 0;
	while( c < t.size() && t[c] == QChar(':') ) ++c;
	return QStringView(t).mid(c).trimmed().compare(u"style", Qt::CaseInsensitive) == 0;
}

bool isStyleFenceClose(const QString &line)
{
	const QString t = line.trimmed();
	if( t.size() < 3 ) return false;
	for( QChar ch : t ) {
		if( ch != QChar(':') ) return false;
	}
	return true;
}

QString plainHeadingTextForAnchor(const QString &raw)
{
	QString s = raw;
	static const QRegularExpression reFootnote(QStringLiteral(R"(\^\[[^\]]*\])"));
	s.remove(reFootnote);
	static const QRegularExpression reLink(QStringLiteral(R"(\[([^\]]+)\]\([^\)]*\))"));
	s.replace(reLink, QStringLiteral("\\1"));
	static const QRegularExpression reSpan(QStringLiteral(R"(\[([^\]]+)\]\{[^\}]*\})"));
	s.replace(reSpan, QStringLiteral("\\1"));
	static const QRegularExpression reTag(QStringLiteral(R"(<[^>]+>)"));
	s.remove(reTag);
	s.remove(QStringLiteral(":br:"));
	s.remove(QStringLiteral("***"));
	s.remove(QStringLiteral("**"));
	s.remove(QStringLiteral("~~"));
	s.remove(QChar('`'));
	return s.trimmed();
}

bool isEscapablePunct(QChar ch)
{
	switch( ch.unicode() ) {
	case '\\': case '`': case '*': case '_': case '~':
	case '^': case '[': case ']': case '(': case ')':
	case '{': case '}': case '#': case '-': case '+': case '<': case '>': case '$': case ':':
		return true;
	default:
		return false;
	}
}

qsizetype findClosingDelim(const QString &text, qsizetype from, const QString &delim)
{
	const qsizetype dlen = delim.size();
	const qsizetype len = text.size();
	for( qsizetype pos = from; pos + dlen <= len; ++pos ) {
		if( text[pos] == QChar('\\') ) {
			++pos;
			continue;
		}
		if( QStringView(text).mid(pos, dlen) == delim ) {
			if( pos > from && text[pos - 1] != QChar(' ') )
				return pos;
		}
	}
	return -1;
}

bool isCodeFenceLine(const QString &line)
{
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') )
		++i;
	const QStringView rest = QStringView(line).mid(i);
	return rest.startsWith(u"```") || rest.startsWith(u"~~~");
}

int parseHeadingLine(const QString &line, QString &outText)
{
	qsizetype lead = 0;
	while( lead < line.size() && lead < 3 && line[lead] == QChar(' ') )
		++lead;
	qsizetype i = lead;
	while( i < line.size() && (i - lead) < 6 && line[i] == QChar('#') )
		++i;
	const qsizetype level = i - lead;
	if( level == 0 )
		return 0;
	if( i < line.size() && line[i] != QChar(' ') && line[i] != QChar('\t') )
		return 0;
	qsizetype textStart = i;
	while( textStart < line.size() && (line[textStart] == QChar(' ') || line[textStart] == QChar('\t')) )
		++textStart;
	outText = line.mid(textStart);
	return static_cast<int>(level);
}

bool parseCheckboxLine(const QString &line, int &outIndent, bool &outChecked, QString &outText)
{
	qsizetype i = 0;
	int spaces = 0;
	while( i < line.size() ) {
		if( line[i] == QChar(' ') ) { ++spaces; ++i; }
		else if( line[i] == QChar('\t') ) { spaces += 2; ++i; }
		else break;
	}
	if( i + 6 > line.size() )
		return false;
	const QChar marker = line[i];
	if( marker != QChar('-') && marker != QChar('*') && marker != QChar('+') )
		return false;
	if( line[i + 1] != QChar(' ') && line[i + 1] != QChar('\t') )
		return false;
	if( line[i + 2] != QChar('[') || line[i + 4] != QChar(']') )
		return false;
	const QChar chk = line[i + 3];
	if( chk != QChar(' ') && chk != QChar('x') && chk != QChar('X') )
		return false;
	if( line[i + 5] != QChar(' ') && line[i + 5] != QChar('\t') )
		return false;
	outIndent = spaces / 2;
	outChecked = (chk == QChar('x') || chk == QChar('X'));
	outText = line.mid(i + 6);
	return true;
}

bool parseListLine(const QString &line, int &outIndent, QString &outText)
{
	qsizetype i = 0;
	int spaces = 0;
	while( i < line.size() ) {
		if( line[i] == QChar(' ') ) { ++spaces; ++i; }
		else if( line[i] == QChar('\t') ) { spaces += 2; ++i; }
		else break;
	}
	if( i + 1 >= line.size() )
		return false;
	const QChar marker = line[i];
	if( marker != QChar('-') && marker != QChar('*') && marker != QChar('+') )
		return false;
	if( line[i + 1] != QChar(' ') && line[i + 1] != QChar('\t') )
		return false;
	outIndent = spaces / 2;
	outText = line.mid(i + 2);
	return true;
}

bool parseNumListLine(const QString &line, int &outIndent, int &outNum, QString &outText)
{
	qsizetype i = 0;
	int spaces = 0;
	while( i < line.size() ) {
		if( line[i] == QChar(' ') ) { ++spaces; ++i; }
		else if( line[i] == QChar('\t') ) { spaces += 2; ++i; }
		else break;
	}
	qsizetype d = i;
	while( d < line.size() && line[d] >= QChar('0') && line[d] <= QChar('9') )
		++d;
	if( d == i || d + 1 >= line.size() )
		return false;
	if( line[d] != QChar('.') )
		return false;
	if( line[d + 1] != QChar(' ') && line[d + 1] != QChar('\t') )
		return false;
	outIndent = spaces / 2;
	outNum = line.mid(i, d - i).toInt();
	outText = line.mid(d + 2);
	return true;
}

bool stripAutoHeadingPrefix(const QString &headingText, QString &outRest)
{
	if( headingText.size() < 2 || headingText[0] != QChar('1') || headingText[1] != QChar('.') )
		return false;
	if( headingText.size() == 2 ) {
		outRest.clear();
		return true;
	}
	if( headingText[2] != QChar(' ') && headingText[2] != QChar('\t') )
		return false;
	qsizetype p = 2;
	while( p < headingText.size() && (headingText[p] == QChar(' ') || headingText[p] == QChar('\t')) )
		++p;
	outRest = headingText.mid(p);
	return true;
}

QString advanceHeadingNumber(int level, int &baseLevel, int (&nums)[6])
{
	if( baseLevel == 0 )
		baseLevel = level;
	const int rel = qBound(0, level - baseLevel, 5);
	++nums[rel];
	for( int k = rel + 1; k < 6; ++k )
		nums[k] = 0;
	if( rel == 0 )
		return QStringLiteral("%1. ").arg(nums[0]);
	QString s = QString::number(nums[0]);
	for( int k = 1; k <= rel; ++k ) {
		s.append(QChar('.'));
		s.append(QString::number(nums[k]));
	}
	s.append(QChar(' '));
	return s;
}

int parseTitleMetaDirective(const QString &line, QString &outText)
{
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') )
		++i;
	const QStringView rest = QStringView(line).mid(i);
	int kind = 0;
	qsizetype kwLen = 0;
	if( rest.startsWith(u"::subtitle", Qt::CaseInsensitive) ) {
		kind = 1;
		kwLen = 10;
	} else if( rest.startsWith(u"::author", Qt::CaseInsensitive) ) {
		kind = 2;
		kwLen = 8;
	} else {
		return 0;
	}
	if( rest.size() == kwLen ) {
		outText.clear();
		return kind;
	}
	if( rest[kwLen] != QChar(' ') && rest[kwLen] != QChar('\t') )
		return 0;
	qsizetype textStart = i + kwLen;
	while( textStart < line.size() && (line[textStart] == QChar(' ') || line[textStart] == QChar('\t')) )
		++textStart;
	outText = line.mid(textStart);
	return kind;
}

void appendStyledText(QString &outText, std::vector<RichInlineSpan> &outSpans, const QString &s, const RichCharStyle &st, bool hasCustomStyle)
{
	if( s.isEmpty() )
		return;
	const int start = static_cast<int>(outText.size());
	outText.append(s);
	if( hasCustomStyle ) {
		RichInlineSpan sp;
		sp.start = start;
		sp.length = static_cast<int>(s.size());
		sp.style = st;
		outSpans.push_back(std::move(sp));
	}
}

void parseInlineFormatted(
	const QString &text,
	const RichCharStyle &curStyle,
	bool hasCustomStyle,
	QString &outText,
	std::vector<RichInlineSpan> &outSpans,
	qreal basePt = 10.0,
	const QVector<ProtoCssRule> *cssRules = nullptr,
	int depth = 0)
{
	if( depth >= kMaxInlineDepth ) {
		appendStyledText(outText, outSpans, text, curStyle, hasCustomStyle);
		return;
	}

	const qsizetype len = text.size();
	QString plainBuf;
	auto flushPlain = [&]() {
		if( !plainBuf.isEmpty() ) {
			appendStyledText(outText, outSpans, plainBuf, curStyle, hasCustomStyle);
			plainBuf.clear();
		}
	};

	qsizetype i = 0;
	bool prevWasSuper = false;
	while( i < len ) {
		const bool afterSuper = prevWasSuper;
		prevWasSuper = false;
		const QChar ch = text[i];

		//	バックスラッシュエスケープ
		if( ch == QChar('\\') && i + 1 < len && isEscapablePunct(text[i + 1]) ) {
			plainBuf.append(text[i + 1]);
			i += 2;
			continue;
		}

		//	HTML 文字実体参照
		if( ch == QChar('&') ) {
			const QStringView rest = QStringView(text).mid(i);
			qsizetype entLen = 0;
			QChar entChar;
			if( rest.startsWith(u"&nbsp;", Qt::CaseInsensitive) )      { entLen = 6; entChar = QChar(0x00A0); }
			else if( rest.startsWith(u"&amp;", Qt::CaseInsensitive) )  { entLen = 5; entChar = QChar('&'); }
			else if( rest.startsWith(u"&lt;", Qt::CaseInsensitive) )   { entLen = 4; entChar = QChar('<'); }
			else if( rest.startsWith(u"&gt;", Qt::CaseInsensitive) )   { entLen = 4; entChar = QChar('>'); }
			else if( rest.startsWith(u"&quot;", Qt::CaseInsensitive) ) { entLen = 6; entChar = QChar('"'); }
			else if( rest.startsWith(u"&apos;", Qt::CaseInsensitive) ) { entLen = 6; entChar = QChar('\''); }
			if( entLen > 0 ) {
				plainBuf.append(entChar);
				i += entLen;
				continue;
			}
		}

		//	インラインコード（`...` / ``...``）
		if( ch == QChar('`') ) {
			qsizetype tickCount = 0;
			while( i + tickCount < len && text[i + tickCount] == QChar('`') )
				++tickCount;
			qsizetype closePos = -1;
			for( qsizetype pos = i + tickCount; pos < len; ) {
				if( text[pos] == QChar('`') ) {
					qsizetype run = 0;
					while( pos + run < len && text[pos + run] == QChar('`') )
						++run;
					if( run == tickCount ) {
						closePos = pos;
						break;
					}
					pos += run;
				} else {
					++pos;
				}
			}
			if( closePos >= 0 ) {
				flushPlain();
				QString code = text.mid(i + tickCount, closePos - (i + tickCount));
				if( code.size() >= 2 && code.front() == QChar(' ') && code.back() == QChar(' ') && !code.trimmed().isEmpty() )
					code = code.mid(1, code.size() - 2);
				RichCharStyle st = curStyle;
				st.monospace = true;
				appendStyledText(outText, outSpans, code, st, true);
				i = closePos + tickCount;
				continue;
			}
			plainBuf.append(text.mid(i, tickCount));
			i += tickCount;
			continue;
		}

		//	インライン画像（![alt](src){width=... height=...}）
		if( ch == QChar('!') && i + 1 < len && text[i + 1] == QChar('[') ) {
			int bdepth = 1;
			qsizetype closeBracket = -1;
			for( qsizetype pos = i + 2; pos < len; ++pos ) {
				if( text[pos] == QChar('\\') ) { ++pos; continue; }
				if( text[pos] == QChar('[') ) ++bdepth;
				else if( text[pos] == QChar(']') ) {
					if( --bdepth == 0 ) { closeBracket = pos; break; }
				}
			}
			if( closeBracket >= 0 && closeBracket + 1 < len && text[closeBracket + 1] == QChar('(') ) {
				int pdepth = 1;
				qsizetype closeParen = -1;
				for( qsizetype pos = closeBracket + 2; pos < len; ++pos ) {
					if( text[pos] == QChar('\\') ) { ++pos; continue; }
					if( text[pos] == QChar('(') ) ++pdepth;
					else if( text[pos] == QChar(')') ) {
						if( --pdepth == 0 ) { closeParen = pos; break; }
					}
				}
				if( closeParen >= 0 ) {
					flushPlain();
					const QString alt = text.mid(i + 2, closeBracket - (i + 2));
					QString src = text.mid(closeBracket + 2, closeParen - (closeBracket + 2)).trimmed();
					if( src.startsWith(QChar('<')) && src.endsWith(QChar('>')) && src.size() >= 2 )
						src = src.mid(1, src.size() - 2);
					qsizetype nextIdx = closeParen + 1;
					qsizetype braceStart = nextIdx;
					while( braceStart < len && (text[braceStart] == QChar(' ') || text[braceStart] == QChar('\t')) )
						++braceStart;
					if( braceStart < len && text[braceStart] == QChar('{') ) {
						const qsizetype closeBrace = text.indexOf(QChar('}'), braceStart + 1);
						if( closeBrace > braceStart + 1 )
							nextIdx = closeBrace + 1;
					}
					RichCharStyle st = curStyle;
					st.foreground = QColor(0x88, 0x88, 0x88);
					appendStyledText(outText, outSpans, alt.isEmpty() ? src : QStringLiteral("[%1]").arg(alt), st, true);
					i = nextIdx;
					continue;
				}
			}
		}

		//	リンク（[text](url)）および Pandoc ブラケットスパン（[text]{style="..." .class #id}）
		if( ch == QChar('[') ) {
			int bdepth = 1;
			qsizetype closeBracket = -1;
			for( qsizetype pos = i + 1; pos < len; ++pos ) {
				if( text[pos] == QChar('\\') ) { ++pos; continue; }
				if( text[pos] == QChar('[') ) ++bdepth;
				else if( text[pos] == QChar(']') ) {
					if( --bdepth == 0 ) { closeBracket = pos; break; }
				}
			}
			if( closeBracket > i + 1 && closeBracket + 1 < len && text[closeBracket + 1] == QChar('(') ) {
				int pdepth = 1;
				qsizetype closeParen = -1;
				for( qsizetype pos = closeBracket + 2; pos < len; ++pos ) {
					if( text[pos] == QChar('\\') ) { ++pos; continue; }
					if( text[pos] == QChar('(') ) ++pdepth;
					else if( text[pos] == QChar(')') ) {
						if( --pdepth == 0 ) { closeParen = pos; break; }
					}
				}
				if( closeParen >= 0 ) {
					flushPlain();
					RichCharStyle st = curStyle;
					st.underline = true;
					st.linkHref = text.mid(closeBracket + 2, closeParen - (closeBracket + 2)).trimmed();
					parseInlineFormatted(text.mid(i + 1, closeBracket - (i + 1)), st, true, outText, outSpans, basePt, cssRules, depth + 1);
					i = closeParen + 1;
					continue;
				}
			}
			if( closeBracket > i + 1 && closeBracket + 1 < len && text[closeBracket + 1] == QChar('{') ) {
				qsizetype closeBrace = -1;
				QChar inQuote = QChar();
				for( qsizetype pos = closeBracket + 2; pos < len; ++pos ) {
					const QChar qc = text[pos];
					if( !inQuote.isNull() ) {
						if( qc == inQuote ) inQuote = QChar();
					} else if( qc == QChar('"') || qc == QChar('\'') ) {
						inQuote = qc;
					} else if( qc == QChar('}') ) {
						closeBrace = pos;
						break;
					}
				}
				if( closeBrace > closeBracket + 2 ) {
					const QString attrStr = text.mid(closeBracket + 2, closeBrace - (closeBracket + 2));
					QString spanId, inlineStyle;
					QStringList spanClasses;
					qsizetype p = 0;
					const qsizetype alen = attrStr.size();
					while( p < alen ) {
						while( p < alen && attrStr[p].isSpace() ) ++p;
						if( p >= alen ) break;
						if( attrStr[p] == QChar('#') || attrStr[p] == QChar('.') ) {
							const QChar kind = attrStr[p++];
							const qsizetype s = p;
							while( p < alen && !attrStr[p].isSpace() && attrStr[p] != QChar('#') && attrStr[p] != QChar('.') ) ++p;
							const QString nm = attrStr.mid(s, p - s);
							if( !nm.isEmpty() ) {
								if( kind == QChar('#') ) spanId = nm;
								else spanClasses.append(nm);
							}
							continue;
						}
						const qsizetype kStart = p;
						while( p < alen && !attrStr[p].isSpace() && attrStr[p] != QChar('=') ) ++p;
						const QString key = attrStr.mid(kStart, p - kStart).toLower();
						while( p < alen && attrStr[p].isSpace() ) ++p;
						if( p < alen && attrStr[p] == QChar('=') ) {
							++p;
							while( p < alen && attrStr[p].isSpace() ) ++p;
							QString val;
							if( p < alen && (attrStr[p] == QChar('"') || attrStr[p] == QChar('\'')) ) {
								const QChar q = attrStr[p++];
								const qsizetype vStart = p;
								while( p < alen && attrStr[p] != q ) ++p;
								val = attrStr.mid(vStart, p - vStart);
								if( p < alen && attrStr[p] == q ) ++p;
							} else {
								const qsizetype vStart = p;
								while( p < alen && !attrStr[p].isSpace() ) ++p;
								val = attrStr.mid(vStart, p - vStart);
							}
							if( key == QStringLiteral("style") ) inlineStyle = val;
							else if( key == QStringLiteral("id") ) spanId = val.trimmed();
							else if( key == QStringLiteral("class") ) {
								for( const QString &c : val.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts) )
									spanClasses.append(c);
							}
						}
					}
					if( !spanId.isEmpty() || !spanClasses.isEmpty() || !inlineStyle.isEmpty() ) {
						flushPlain();
						RichCharStyle st = curStyle;
						applyMatchingProtoCssRules(cssRules, QStringLiteral("span"), spanId, spanClasses, st, basePt);
						if( !inlineStyle.isEmpty() )
							applyProtoCssDeclarations(inlineStyle, st, basePt);
						parseInlineFormatted(text.mid(i + 1, closeBracket - (i + 1)), st, true, outText, outSpans, basePt, cssRules, depth + 1);
						i = closeBrace + 1;
						continue;
					}
				}
			}
		}

		//	太字斜体（***...***）
		if( ch == QChar('*') && i + 2 < len && text[i + 1] == QChar('*') && text[i + 2] == QChar('*')
			&& i + 3 < len && text[i + 3] != QChar(' ') && text[i + 3] != QChar('*') )
		{
			const qsizetype closePos = findClosingDelim(text, i + 3, QStringLiteral("***"));
			if( closePos > i + 3 ) {
				flushPlain();
				RichCharStyle st = curStyle;
				st.bold = true;
				st.italic = true;
				parseInlineFormatted(text.mid(i + 3, closePos - (i + 3)), st, true, outText, outSpans, basePt, cssRules, depth + 1);
				i = closePos + 3;
				continue;
			}
		}

		//	太字（**...**）
		if( ch == QChar('*') && i + 1 < len && text[i + 1] == QChar('*')
			&& i + 2 < len && text[i + 2] != QChar(' ') && text[i + 2] != QChar('*') )
		{
			const qsizetype closePos = findClosingDelim(text, i + 2, QStringLiteral("**"));
			if( closePos > i + 2 ) {
				flushPlain();
				RichCharStyle st = curStyle;
				st.bold = true;
				parseInlineFormatted(text.mid(i + 2, closePos - (i + 2)), st, true, outText, outSpans, basePt, cssRules, depth + 1);
				i = closePos + 2;
				continue;
			}
		}

		//	打ち消し線（~~...~~）
		if( ch == QChar('~') && i + 1 < len && text[i + 1] == QChar('~')
			&& i + 2 < len && text[i + 2] != QChar(' ') && text[i + 2] != QChar('~') )
		{
			const qsizetype closePos = findClosingDelim(text, i + 2, QStringLiteral("~~"));
			if( closePos > i + 2 ) {
				flushPlain();
				RichCharStyle st = curStyle;
				st.strikeOut = true;
				parseInlineFormatted(text.mid(i + 2, closePos - (i + 2)), st, true, outText, outSpans, basePt, cssRules, depth + 1);
				i = closePos + 2;
				continue;
			}
		}

		//	斜体（*...*）
		if( ch == QChar('*') && i + 1 < len && text[i + 1] != QChar(' ') && text[i + 1] != QChar('*') ) {
			qsizetype closePos = -1;
			for( qsizetype pos = i + 1; pos < len; ++pos ) {
				if( text[pos] == QChar('\\') ) { ++pos; continue; }
				if( text[pos] == QChar('*') ) {
					if( pos + 1 < len && text[pos + 1] == QChar('*') && text[pos - 1] != QChar('*') ) {
						++pos;
						continue;
					}
					if( text[pos - 1] != QChar(' ') ) {
						closePos = pos;
						break;
					}
				}
			}
			if( closePos > i + 1 ) {
				flushPlain();
				RichCharStyle st = curStyle;
				st.italic = true;
				parseInlineFormatted(text.mid(i + 1, closePos - (i + 1)), st, true, outText, outSpans, basePt, cssRules, depth + 1);
				i = closePos + 1;
				continue;
			}
		}

		//	上付き文字（^{...} / ^[+-]?[0-9]+）
		if( !afterSuper && ch == QChar('^') && i + 1 < len ) {
			if( text[i + 1] == QChar('{') ) {
				int bdepth = 1;
				qsizetype closeBrace = -1;
				for( qsizetype pos = i + 2; pos < len; ++pos ) {
					if( text[pos] == QChar('\\') ) { ++pos; continue; }
					if( text[pos] == QChar('{') ) ++bdepth;
					else if( text[pos] == QChar('}') ) {
						if( --bdepth == 0 ) { closeBrace = pos; break; }
					}
				}
				if( closeBrace > i + 2 ) {
					flushPlain();
					RichCharStyle st = curStyle;
					st.verticalAlign = +1;
					parseInlineFormatted(text.mid(i + 2, closeBrace - (i + 2)), st, true, outText, outSpans, basePt, cssRules, depth + 1);
					i = closeBrace + 1;
					prevWasSuper = true;
					continue;
				}
			}
			if( i > 0 && !text[i - 1].isSpace() && text[i - 1] != QChar('[') ) {
				qsizetype numStart = i + 1;
				if( (text[numStart] == QChar('-') || text[numStart] == QChar('+')) && numStart + 1 < len && text[numStart + 1].isDigit() )
					++numStart;
				if( numStart < len && text[numStart].isDigit() ) {
					qsizetype numEnd = numStart;
					while( numEnd < len && text[numEnd].isDigit() )
						++numEnd;
					flushPlain();
					RichCharStyle st = curStyle;
					st.verticalAlign = +1;
					appendStyledText(outText, outSpans, text.mid(i + 1, numEnd - (i + 1)), st, true);
					i = numEnd;
					prevWasSuper = true;
					continue;
				}
			}
		}

		//	下付き文字（_{...}）
		if( ch == QChar('_') && i + 1 < len && text[i + 1] == QChar('{') ) {
			int bdepth = 1;
			qsizetype closeBrace = -1;
			for( qsizetype pos = i + 2; pos < len; ++pos ) {
				if( text[pos] == QChar('\\') ) { ++pos; continue; }
				if( text[pos] == QChar('{') ) ++bdepth;
				else if( text[pos] == QChar('}') ) {
					if( --bdepth == 0 ) { closeBrace = pos; break; }
				}
			}
			if( closeBrace > i + 2 ) {
				flushPlain();
				RichCharStyle st = curStyle;
				st.verticalAlign = -1;
				parseInlineFormatted(text.mid(i + 2, closeBrace - (i + 2)), st, true, outText, outSpans, basePt, cssRules, depth + 1);
				i = closeBrace + 1;
				continue;
			}
		}

		//	ソフト改行ショートコード（:br:）
		if( ch == QChar(':') && i + 4 <= len && QStringView(text).mid(i, 4) == u":br:" ) {
			flushPlain();
			appendStyledText(outText, outSpans, QString(QChar::LineSeparator), curStyle, hasCustomStyle);
			i += 4;
			continue;
		}

		//	HTML 改行タグ（<br> / <br/> / <br />）および <sup> / <sub>
		if( ch == QChar('<') && i + 4 <= len ) {
			const QStringView rest = QStringView(text).mid(i);
			if( rest.startsWith(u"<br", Qt::CaseInsensitive) ) {
				qsizetype p = i + 3;
				while( p < len && (text[p] == QChar(' ') || text[p] == QChar('\t')) ) ++p;
				if( p < len && text[p] == QChar('/') ) {
					++p;
					while( p < len && (text[p] == QChar(' ') || text[p] == QChar('\t')) ) ++p;
				}
				if( p < len && text[p] == QChar('>') ) {
					flushPlain();
					appendStyledText(outText, outSpans, QString(QChar::LineSeparator), curStyle, hasCustomStyle);
					i = p + 1;
					continue;
				}
			}
			if( i + 5 <= len && (rest.startsWith(u"<sup>", Qt::CaseInsensitive) || rest.startsWith(u"<sub>", Qt::CaseInsensitive)) ) {
				const bool isSup = rest.startsWith(u"<sup>", Qt::CaseInsensitive);
				const QString closeTag = isSup ? QStringLiteral("</sup>") : QStringLiteral("</sub>");
				const qsizetype closeIdx = text.indexOf(closeTag, i + 5, Qt::CaseInsensitive);
				if( closeIdx > i + 5 ) {
					flushPlain();
					RichCharStyle st = curStyle;
					st.verticalAlign = isSup ? +1 : -1;
					parseInlineFormatted(text.mid(i + 5, closeIdx - (i + 5)), st, true, outText, outSpans, basePt, cssRules, depth + 1);
					i = closeIdx + closeTag.size();
					continue;
				}
			}
		}

		plainBuf.append(ch);
		++i;
	}
	flushPlain();
}

bool parseStandaloneImageLine(const QString &line, QString &outAlt, QString &outSrc, QString &outWidthSpec, QString &outHeightSpec)
{
	const QString t = line.trimmed();
	const qsizetype len = t.size();
	if( len < 5 || t[0] != QChar('!') || t[1] != QChar('[') )
		return false;
	int bdepth = 1;
	qsizetype closeBracket = -1;
	for( qsizetype pos = 2; pos < len; ++pos ) {
		if( t[pos] == QChar('\\') ) { ++pos; continue; }
		if( t[pos] == QChar('[') ) ++bdepth;
		else if( t[pos] == QChar(']') ) {
			if( --bdepth == 0 ) { closeBracket = pos; break; }
		}
	}
	if( closeBracket < 0 || closeBracket + 1 >= len || t[closeBracket + 1] != QChar('(') )
		return false;
	int pdepth = 1;
	qsizetype closeParen = -1;
	for( qsizetype pos = closeBracket + 2; pos < len; ++pos ) {
		if( t[pos] == QChar('\\') ) { ++pos; continue; }
		if( t[pos] == QChar('(') ) ++pdepth;
		else if( t[pos] == QChar(')') ) {
			if( --pdepth == 0 ) { closeParen = pos; break; }
		}
	}
	if( closeParen < 0 )
		return false;

	QString widthSpec, heightSpec;
	qsizetype nextIdx = closeParen + 1;
	qsizetype braceStart = nextIdx;
	while( braceStart < len && (t[braceStart] == QChar(' ') || t[braceStart] == QChar('\t')) )
		++braceStart;
	if( braceStart < len && t[braceStart] == QChar('{') ) {
		const qsizetype closeBrace = t.indexOf(QChar('}'), braceStart + 1);
		if( closeBrace > braceStart + 1 ) {
			QString candW, candH;
			qsizetype p = braceStart + 1;
			while( p < closeBrace ) {
				while( p < closeBrace && t[p].isSpace() ) ++p;
				if( p >= closeBrace ) break;
				const qsizetype kStart = p;
				while( p < closeBrace && !t[p].isSpace() && t[p] != QChar('=') ) ++p;
				const QString key = t.mid(kStart, p - kStart).toLower();
				while( p < closeBrace && t[p].isSpace() ) ++p;
				if( p < closeBrace && t[p] == QChar('=') ) {
					++p;
					while( p < closeBrace && t[p].isSpace() ) ++p;
					QString val;
					if( p < closeBrace && (t[p] == QChar('"') || t[p] == QChar('\'')) ) {
						const QChar q = t[p++];
						const qsizetype vStart = p;
						while( p < closeBrace && t[p] != q ) ++p;
						val = t.mid(vStart, p - vStart);
						if( p < closeBrace && t[p] == q ) ++p;
					} else {
						const qsizetype vStart = p;
						while( p < closeBrace && !t[p].isSpace() ) ++p;
						val = t.mid(vStart, p - vStart);
					}
					if( key == QStringLiteral("width") ) candW = val.trimmed();
					else if( key == QStringLiteral("height") ) candH = val.trimmed();
				}
			}
			if( !candW.isEmpty() || !candH.isEmpty() ) {
				widthSpec = candW;
				heightSpec = candH;
				nextIdx = closeBrace + 1;
			}
		}
	}
	if( nextIdx != len )
		return false;

	outAlt = t.mid(2, closeBracket - 2);
	QString src = t.mid(closeBracket + 2, closeParen - (closeBracket + 2)).trimmed();
	if( src.startsWith(QChar('<')) && src.endsWith(QChar('>')) && src.size() >= 2 )
		src = src.mid(1, src.size() - 2);
	outSrc = src;
	outWidthSpec = widthSpec;
	outHeightSpec = heightSpec;
	return !outSrc.isEmpty();
}

bool isCsvFenceLine(const QString &line, int *outHeaderRows = nullptr, QString *outWidthSpec = nullptr)
{
	if( outHeaderRows ) *outHeaderRows = 1;
	if( outWidthSpec ) outWidthSpec->clear();
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') )
		++i;
	const QStringView rest = QStringView(line).mid(i);
	if( !rest.startsWith(u"```") )
		return false;
	const QStringView lang = rest.mid(3).trimmed();
	if( lang.compare(u"csv", Qt::CaseInsensitive) == 0 )
		return true;
	if( !lang.startsWith(u"csv", Qt::CaseInsensitive) )
		return false;
	const QStringView after = lang.mid(3).trimmed();
	if( after.size() < 2 || after.front() != QChar('{') || after.back() != QChar('}') )
		return false;
	const QStringView body = after.mid(1, after.size() - 2);
	int headerRows = 1;
	QString widthSpec;
	qsizetype p = 0;
	const qsizetype blen = body.size();
	while( p < blen ) {
		while( p < blen && (body[p].isSpace() || body[p] == QChar(',') || body[p] == QChar(';')) )
			++p;
		if( p >= blen ) break;
		const qsizetype kStart = p;
		while( p < blen && !body[p].isSpace() && body[p] != QChar('=') && body[p] != QChar(',') && body[p] != QChar(';') )
			++p;
		const QString key = body.mid(kStart, p - kStart).toString().toLower();
		while( p < blen && body[p].isSpace() ) ++p;
		if( p < blen && body[p] == QChar('=') ) {
			++p;
			while( p < blen && body[p].isSpace() ) ++p;
			QString val;
			if( p < blen && (body[p] == QChar('"') || body[p] == QChar('\'')) ) {
				const QChar q = body[p++];
				const qsizetype vStart = p;
				while( p < blen && body[p] != q ) ++p;
				val = body.mid(vStart, p - vStart).toString();
				if( p < blen && body[p] == q ) ++p;
			} else {
				const qsizetype vStart = p;
				while( p < blen && !body[p].isSpace() && body[p] != QChar(',') && body[p] != QChar(';') ) ++p;
				val = body.mid(vStart, p - vStart).toString();
			}
			if( key == QStringLiteral("header") ) {
				bool ok = false;
				const int n = val.trimmed().toInt(&ok);
				if( ok && n >= 0 ) headerRows = n;
			} else if( key == QStringLiteral("width") ) {
				widthSpec = val.trimmed();
			}
		}
	}
	if( outHeaderRows ) *outHeaderRows = headerRows;
	if( outWidthSpec ) *outWidthSpec = widthSpec;
	return true;
}

bool parseCsvRowLine(const QString &line, bool &inQuotes, QStringList &curFields, QString &curField)
{
	if( !inQuotes ) {
		curFields.clear();
		curField.clear();
	}
	const qsizetype len = line.size();
	for( qsizetype i = 0; i < len; ++i ) {
		const QChar ch = line[i];
		if( inQuotes ) {
			if( ch == QChar('"') ) {
				if( i + 1 < len && line[i + 1] == QChar('"') ) {
					curField.append(QChar('"'));
					++i;
				} else {
					inQuotes = false;
				}
			} else {
				curField.append(ch);
			}
		} else {
			if( ch == QChar('"') && curField.trimmed().isEmpty() ) {
				curField.clear();
				inQuotes = true;
			} else if( ch == QChar(',') ) {
				curFields.append(curField.trimmed());
				curField.clear();
			} else {
				curField.append(ch);
			}
		}
	}
	if( inQuotes ) {
		curField.append(QChar('\n'));
		return false;
	}
	curFields.append(curField.trimmed());
	return true;
}

bool parseGfmRow(const QString &line, QStringList &outCells)
{
	outCells.clear();
	qsizetype leadWs = 0;
	while( leadWs < line.size() && line[leadWs].isSpace() ) ++leadWs;
	qsizetype end = line.size();
	while( end > leadWs && line[end - 1].isSpace() ) --end;
	if( leadWs >= end ) return false;

	bool hasPipe = false;
	for( qsizetype i = leadWs; i < end; ++i ) {
		if( line[i] == QChar('\\') ) { ++i; continue; }
		if( line[i] == QChar('|') ) { hasPipe = true; break; }
	}
	if( !hasPipe ) return false;

	qsizetype start = leadWs;
	if( start < end && line[start] == QChar('|') ) ++start;
	if( end > start && line[end - 1] == QChar('|') ) {
		qsizetype bs = 0;
		for( qsizetype k = end - 2; k >= start && line[k] == QChar('\\'); --k ) ++bs;
		if( (bs % 2) == 0 ) --end;
	}
	QString cell;
	for( qsizetype i = start; i < end; ++i ) {
		if( line[i] == QChar('\\') && i + 1 < end && line[i + 1] == QChar('|') ) {
			cell.append(QChar('|'));
			++i;
		} else if( line[i] == QChar('|') ) {
			outCells.append(cell.trimmed());
			cell.clear();
		} else {
			cell.append(line[i]);
		}
	}
	outCells.append(cell.trimmed());
	return !outCells.isEmpty();
}

bool parseGfmSeparator(const QString &line, QVector<Qt::Alignment> &outAligns)
{
	outAligns.clear();
	QStringList cells;
	if( !parseGfmRow(line, cells) )
		return false;
	for( const QString &c : cells ) {
		if( c.isEmpty() ) return false;
		qsizetype s = 0;
		qsizetype e = c.size();
		const bool leftC = (c[s] == QChar(':'));
		if( leftC ) ++s;
		const bool rightC = (e > s && c[e - 1] == QChar(':'));
		if( rightC ) --e;
		if( e <= s ) return false;
		for( qsizetype k = s; k < e; ++k ) {
			if( c[k] != QChar('-') ) return false;
		}
		if( leftC && rightC ) outAligns.append(Qt::AlignCenter);
		else if( rightC ) outAligns.append(Qt::AlignRight);
		else outAligns.append(Qt::AlignLeft);
	}
	return !outAligns.isEmpty();
}

int findGfmSepLine(const QStringList &lines, int startLn, QVector<Qt::Alignment> *outAligns = nullptr)
{
	const int nLines = static_cast<int>(lines.size());
	if( startLn < 0 || startLn + 1 >= nLines ) return -1;
	QStringList dummy;
	if( !parseGfmRow(lines[startLn], dummy) ) return -1;
	QVector<Qt::Alignment> aligns;
	if( parseGfmSeparator(lines[startLn], aligns) ) return -1;
	const int maxScan = qMin(nLines - 1, startLn + 10);
	for( int ln = startLn + 1; ln <= maxScan; ++ln ) {
		if( parseGfmSeparator(lines[ln], aligns) ) {
			if( outAligns ) *outAligns = std::move(aligns);
			return ln;
		}
		if( !parseGfmRow(lines[ln], dummy) ) return -1;
	}
	return -1;
}

bool parseTableCaption(const QString &line, QString &outText)
{
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') ) ++i;
	const QStringView rest = QStringView(line).mid(i);
	if( !rest.startsWith(u"Table:", Qt::CaseInsensitive) )
		return false;
	outText = rest.mid(6).trimmed().toString();
	return !outText.isEmpty();
}

RichBlock buildRichTableBlock(
	const QList<QStringList> &rows,
	const QVector<Qt::Alignment> &aligns,
	int headerRows,
	const QString &widthSpec,
	int srcStartLine,
	int srcEndLine,
	qreal basePt,
	const QColor &headerBg,
	const QColor &zebraBg1,
	const QColor &zebraBg2,
	const QVector<ProtoCssRule> *cssRules,
	bool hasTopCaption,
	bool hasBottomFooter)
{
	RichBlock blk;
	blk.srcStartLine = srcStartLine;
	blk.srcEndLine = srcEndLine;
	blk.blockStyle.topMargin = hasTopCaption ? 2.0 : 6.0;
	blk.blockStyle.bottomMargin = hasBottomFooter ? 2.0 : 6.0;
	if( rows.isEmpty() )
		return blk;
	int maxCols = 0;
	for( const QStringList &r : rows )
		maxCols = qMax(maxCols, static_cast<int>(r.size()));
	if( maxCols <= 0 )
		return blk;

	const int nRows = static_cast<int>(rows.size());
	auto cellTextAt = [&](int r, int c) -> QString {
		return (r >= 0 && r < nRows && c >= 0 && c < rows[r].size()) ? rows[r][c] : QString();
	};

	auto tbl = std::make_shared<RichTableData>();
	tbl->rowCount = nRows;
	tbl->colCount = maxCols;
	tbl->headerRows = headerRows;
	tbl->widthSpec = widthSpec;

	static const QRegularExpression kNumberRe(QStringLiteral(R"(^[+-]?(\d+\.\d*|\d+|\.\d+)%?$)"));
	QVector<QVector<bool>> consumed(nRows, QVector<bool>(maxCols, false));
	for( int r = 0; r < nRows; ++r ) {
		for( int c = 0; c < maxCols; ++c ) {
			if( consumed[r][c] )
				continue;
			int colSpan = 1;
			while( c + colSpan < maxCols
				&& !consumed[r][c + colSpan]
				&& cellTextAt(r, c + colSpan) == QStringLiteral("<") )
				++colSpan;
			int rowSpan = 1;
			while( r + rowSpan < nRows ) {
				const int r2 = r + rowSpan;
				if( consumed[r2][c] || cellTextAt(r2, c) != QStringLiteral("^") )
					break;
				bool rowOk = true;
				for( int k = 1; k < colSpan; ++k ) {
					const QString t = cellTextAt(r2, c + k);
					if( consumed[r2][c + k] || (t != QStringLiteral("^") && t != QStringLiteral("<")) ) {
						rowOk = false;
						break;
					}
				}
				if( !rowOk ) break;
				++rowSpan;
			}
			for( int dr = 0; dr < rowSpan; ++dr ) {
				for( int dc = 0; dc < colSpan; ++dc )
					consumed[r + dr][c + dc] = true;
			}

			RichTableCell cell;
			cell.row = r;
			cell.col = c;
			cell.rowSpan = rowSpan;
			cell.colSpan = colSpan;
			cell.isHeader = (r < headerRows);
			const int bodyRowIdx = r - headerRows;
			if( cell.isHeader ) {
				cell.background = headerBg;
				cell.baseCharStyle.bold = true;
				cell.alignment = (c < aligns.size()) ? aligns[c] : Qt::AlignCenter;
			} else {
				cell.background = ((bodyRowIdx % 2) == 0) ? zebraBg1 : zebraBg2;
				const QString rawText = cellTextAt(r, c);
				if( c < aligns.size() )
					cell.alignment = aligns[c];
				else if( kNumberRe.match(rawText).hasMatch() )
					cell.alignment = Qt::AlignRight;
				else
					cell.alignment = Qt::AlignLeft;
			}
			QString rawText = cellTextAt(r, c);
			rawText.replace(QChar('\n'), QStringLiteral(":br:"));
			parseInlineFormatted(rawText, cell.baseCharStyle, false, cell.displayText, cell.spans, basePt, cssRules);
			tbl->cells.push_back(std::move(cell));
		}
	}
	blk.table = std::move(tbl);
	return blk;
}

int measureBoxIndent(const QString &line)
{
	int spaces = 0;
	for( qsizetype i = 0; i < line.size(); ++i ) {
		if( line[i] == QChar(' ') ) ++spaces;
		else if( line[i] == QChar('\t') ) spaces += 2;
		else break;
	}
	return spaces;
}

QString stripBoxIndent(const QString &line, int maxIndent)
{
	int acc = 0;
	qsizetype i = 0;
	while( i < line.size() && acc < maxIndent ) {
		if( line[i] == QChar(' ') ) { ++acc; ++i; }
		else if( line[i] == QChar('\t') ) { acc += 2; ++i; }
		else break;
	}
	return line.mid(i);
}

struct ProtoBoxOptions {
	bool horizontal = false;
	bool arrow = false;
	bool biArrow = false;
	bool rounded = false;
	Qt::Alignment align = Qt::AlignLeft;
	QColor bgColor;
	QColor textColor;
};

bool parseProtoBoxLine(const QString &line, int &outIndent, ProtoBoxOptions &outOpt, QString &outText)
{
	qsizetype i = 0;
	int spaces = 0;
	while( i < line.size() ) {
		if( line[i] == QChar(' ') ) { ++spaces; ++i; }
		else if( line[i] == QChar('\t') ) { spaces += 2; ++i; }
		else break;
	}
	if( i + 1 >= line.size() || line[i] != QChar('[') || line[i + 1] != QChar(']') )
		return false;

	qsizetype afterPos = i + 2;
	ProtoBoxOptions opt;
	if( afterPos < line.size() && line[afterPos] == QChar('{') ) {
		const qsizetype closeBrace = line.indexOf(QChar('}'), afterPos + 1);
		if( closeBrace < 0 )
			return false;
		const QStringView inner = QStringView(line).mid(afterPos + 1, closeBrace - (afterPos + 1));
		auto parseBoxColor = [](QStringView raw) -> QColor {
			QString val = raw.toString();
			if( val.size() >= 2 && ((val.startsWith(QChar('"')) && val.endsWith(QChar('"')))
				|| (val.startsWith(QChar('\'')) && val.endsWith(QChar('\'')))) )
				val = val.mid(1, val.size() - 2);
			return QColor::fromString(val);
		};
		qsizetype p = 0;
		while( p < inner.size() ) {
			while( p < inner.size() && (inner[p] == QChar(' ') || inner[p] == QChar('\t')) ) ++p;
			if( p >= inner.size() ) break;
			const qsizetype tokStart = p;
			while( p < inner.size() && inner[p] != QChar(' ') && inner[p] != QChar('\t') ) ++p;
			const QStringView tok = inner.mid(tokStart, p - tokStart);
			if( tok == u">" ) {
				opt.horizontal = true;
			} else if( tok == u"->" ) {
				opt.horizontal = true;
				opt.arrow = true;
				opt.biArrow = false;
			} else if( tok == u"<->" ) {
				opt.horizontal = true;
				opt.arrow = true;
				opt.biArrow = true;
			} else if( tok.compare(u"round", Qt::CaseInsensitive) == 0 ) {
				opt.rounded = true;
			} else if( tok.compare(u"left", Qt::CaseInsensitive) == 0 ) {
				opt.align = Qt::AlignLeft;
			} else if( tok.compare(u"center", Qt::CaseInsensitive) == 0 ) {
				opt.align = Qt::AlignCenter;
			} else if( tok.compare(u"right", Qt::CaseInsensitive) == 0 ) {
				opt.align = Qt::AlignRight;
			} else if( tok.startsWith(u"bg=", Qt::CaseInsensitive) ) {
				const QColor c = parseBoxColor(tok.mid(3));
				if( !c.isValid() ) return false;
				opt.bgColor = c;
			} else if( tok.startsWith(u"color=", Qt::CaseInsensitive) ) {
				const QColor c = parseBoxColor(tok.mid(6));
				if( !c.isValid() ) return false;
				opt.textColor = c;
			} else {
				return false;
			}
		}
		afterPos = closeBrace + 1;
	}
	if( afterPos < line.size() && line[afterPos] != QChar(' ') )
		return false;

	outIndent = spaces;
	outOpt = opt;
	outText = (afterPos == line.size()) ? QString() : line.mid(afterPos + 1);
	return true;
}

struct ProtoBoxNode;
struct ProtoBoxChild {
	bool isBox = false;
	std::shared_ptr<ProtoBoxNode> box;
	QString rawLine;
	int srcLine = -1;
};
struct ProtoBoxNode {
	int indent = 0;
	int contentBaseIndent = -1;
	ProtoBoxOptions opt;
	QString title;
	int srcLine = -1;
	QVector<ProtoBoxChild> children;
};

RichBlock parseBoxInnerLine(
	const QString &line,
	int srcLine,
	qreal basePt,
	const QColor &inheritedColor,
	Qt::Alignment defaultAlign,
	const QUrl &baseUrl,
	const QVector<ProtoCssRule> *cssRules,
	int (&orderedNums)[8],
	int &activeListIndent,
	qreal &activeListLeftMargin)
{
	constexpr qreal kListIndentStep = 20.0;
	auto resetOrdered = [&]() {
		for( int &n : orderedNums ) n = 0;
	};

	RichBlock blk;
	blk.srcStartLine = srcLine;
	blk.srcEndLine = srcLine;
	if( inheritedColor.isValid() )
		blk.baseCharStyle.foreground = inheritedColor;

	QString parsedText;
	int indent = 0;
	bool checked = false;
	if( parseCheckboxLine(line, indent, checked, parsedText) ) {
		resetOrdered();
		blk.blockStyle.listMarker = checked ? RichListMarker::CheckboxChecked : RichListMarker::CheckboxUnchecked;
		blk.blockStyle.listIndent = indent;
		blk.blockStyle.leftMargin = (indent + 1) * kListIndentStep + 4.0;
		blk.blockStyle.bottomMargin = 2.0;
		activeListIndent = indent;
		activeListLeftMargin = blk.blockStyle.leftMargin;
		parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, cssRules);
		return blk;
	}
	if( parseListLine(line, indent, parsedText) ) {
		resetOrdered();
		static const RichListMarker kBullets[3] = {
			RichListMarker::Disc,
			RichListMarker::Circle,
			RichListMarker::Square,
		};
		blk.blockStyle.listMarker = kBullets[indent % 3];
		blk.blockStyle.listIndent = indent;
		blk.blockStyle.leftMargin = (indent + 1) * kListIndentStep;
		blk.blockStyle.bottomMargin = 2.0;
		activeListIndent = indent;
		activeListLeftMargin = blk.blockStyle.leftMargin;
		parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, cssRules);
		return blk;
	}
	int parsedNum = 1;
	if( parseNumListLine(line, indent, parsedNum, parsedText) ) {
		const int lv = qBound(0, indent, 7);
		if( orderedNums[lv] == 0 )
			orderedNums[lv] = qMax(1, parsedNum);
		else
			++orderedNums[lv];
		for( int k = lv + 1; k < 8; ++k )
			orderedNums[k] = 0;
		blk.blockStyle.listMarker = RichListMarker::Ordered;
		blk.blockStyle.listIndent = indent;
		blk.blockStyle.listMarkerText = QStringLiteral("%1.").arg(orderedNums[lv]);
		blk.blockStyle.leftMargin = (indent + 1) * kListIndentStep + 6.0;
		blk.blockStyle.bottomMargin = 2.0;
		activeListIndent = indent;
		activeListLeftMargin = blk.blockStyle.leftMargin;
		parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, cssRules);
		return blk;
	}

	QString imgAlt, imgSrc, imgWSpec, imgHSpec;
	if( parseStandaloneImageLine(line, imgAlt, imgSrc, imgWSpec, imgHSpec) ) {
		activeListIndent = -1;
		blk.blockStyle.alignment = defaultAlign;
		blk.blockStyle.topMargin = 2.0;
		blk.blockStyle.bottomMargin = 4.0;
		QUrl url(imgSrc);
		if( url.isRelative() && baseUrl.isValid() )
			url = baseUrl.resolved(url);
		const QString localPath = url.isLocalFile() ? url.toLocalFile() : imgSrc;
		QImage img(localPath);
		if( !img.isNull() ) {
			blk.image = std::move(img);
			blk.imageWidthSpec = imgWSpec;
			blk.imageHeightSpec = imgHSpec;
		} else {
			blk.displayText = imgAlt.isEmpty() ? imgSrc : QStringLiteral("[%1]").arg(imgAlt);
			blk.baseCharStyle.foreground = QColor(0x88, 0x88, 0x88);
		}
		return blk;
	}

	const QString trimmed = line.trimmed();
	blk.blockStyle.bottomMargin = 2.0;
	if( trimmed.isEmpty() ) {
		activeListIndent = -1;
		resetOrdered();
	} else if( activeListIndent >= 0 && !line.isEmpty() && (line[0] == QChar(' ') || line[0] == QChar('\t')) ) {
		blk.blockStyle.leftMargin = activeListLeftMargin;
		parseInlineFormatted(trimmed, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, cssRules);
		return blk;
	} else {
		activeListIndent = -1;
		blk.blockStyle.alignment = defaultAlign;
	}
	parseInlineFormatted(line, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, cssRules);
	return blk;
}

RichBlock buildRichBoxBlock(
	const ProtoBoxNode &node,
	qreal basePt,
	const QColor &inheritedColor,
	const QUrl &baseUrl,
	const QVector<ProtoCssRule> *cssRules,
	int (&orderedNums)[8],
	int depth)
{
	RichBlock blk;
	blk.srcStartLine = node.srcLine;
	blk.srcEndLine = node.srcLine;
	blk.blockStyle.topMargin = (depth == 0) ? 6.0 : 4.0;
	blk.blockStyle.bottomMargin = (depth == 0) ? 6.0 : 4.0;

	auto box = std::make_shared<RichBoxData>();
	box->horizontal = node.opt.horizontal;
	box->arrow = node.opt.arrow;
	box->biArrow = node.opt.biArrow;
	box->rounded = node.opt.rounded;
	box->alignment = node.opt.align;
	box->bgColor = node.opt.bgColor;
	const QColor activeColor = node.opt.textColor.isValid() ? node.opt.textColor : inheritedColor;
	box->textColor = activeColor;

	int localListIndent = -1;
	qreal localListLeftM = 0.0;
	if( !node.title.isEmpty() || node.children.isEmpty() ) {
		box->headerBlocks.push_back(parseBoxInnerLine(
			node.title, node.srcLine, basePt, activeColor, node.opt.align, baseUrl, cssRules,
			orderedNums, localListIndent, localListLeftM));
	}

	const int stripBase = (node.contentBaseIndent >= 0) ? node.contentBaseIndent : (node.indent + 2);
	if( node.opt.horizontal && !node.children.isEmpty() ) {
		for( const ProtoBoxChild &ch : node.children ) {
			if( ch.isBox && ch.box ) {
				std::vector<RichBlock> col;
				col.push_back(buildRichBoxBlock(*ch.box, basePt, activeColor, baseUrl, cssRules, orderedNums, depth + 1));
				box->children.push_back(std::move(col));
			} else if( ch.rawLine.trimmed().isEmpty() ) {
				continue;
			} else {
				if( box->children.empty() || (!box->children.back().empty() && box->children.back().front().box != nullptr) )
					box->children.emplace_back();
				const QString innerLine = stripBoxIndent(ch.rawLine, stripBase);
				box->children.back().push_back(parseBoxInnerLine(
					innerLine, ch.srcLine, basePt, activeColor, node.opt.align, baseUrl, cssRules,
					orderedNums, localListIndent, localListLeftM));
			}
		}
	} else {
		for( const ProtoBoxChild &ch : node.children ) {
			if( ch.isBox && ch.box ) {
				std::vector<RichBlock> item;
				item.push_back(buildRichBoxBlock(*ch.box, basePt, activeColor, baseUrl, cssRules, orderedNums, depth + 1));
				box->children.push_back(std::move(item));
			} else {
				const QString innerLine = ch.rawLine.trimmed().isEmpty() ? QString() : stripBoxIndent(ch.rawLine, stripBase);
				std::vector<RichBlock> item;
				item.push_back(parseBoxInnerLine(
					innerLine, ch.srcLine, basePt, activeColor, node.opt.align, baseUrl, cssRules,
					orderedNums, localListIndent, localListLeftM));
				box->children.push_back(std::move(item));
			}
		}
	}

	blk.box = std::move(box);
	return blk;
}
} // namespace

MarkdownPreviewProto::MarkdownPreviewProto(QWidget *parent)
	: RichTextEdit(parent)
{
}

MarkdownPreviewProto::~MarkdownPreviewProto() = default;

void MarkdownPreviewProto::setMarkdown(const QString &markdown)
{
	QString normalized = markdown;
	normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	normalized.replace(QChar('\r'), QChar('\n'));
	m_lastMarkdown = normalized;

	const qreal basePt = (font().pointSizeF() > 0.0) ? font().pointSizeF() : 10.0;
	const QStringList lines = normalized.split(QChar('\n'));
	std::vector<RichBlock> blocks;
	blocks.reserve(static_cast<size_t>(lines.size()));

	bool inCodeBlock = false;
	bool inStyleBlock = false;
	bool styleIsFence = false;
	QString styleBuf;
	QVector<ProtoCssRule> cssRules;
	int headingNumBase = 0;
	int headingNums[6] = {0, 0, 0, 0, 0, 0};
	int orderedNums[8] = {0, 0, 0, 0, 0, 0, 0, 0};
	int activeListIndent = -1;
	qreal activeListLeftMargin = 0.0;
	bool pendingTableCaption = false;
	auto resetOrderedNums = [&]() {
		for( int &n : orderedNums ) n = 0;
	};
	constexpr qreal kListIndentStep = 20.0;

	for( qsizetype ln = 0; ln < lines.size(); ++ln ) {
		const QString &line = lines[ln];
		if( inStyleBlock ) {
			if( styleIsFence ) {
				if( isStyleFenceClose(line) ) {
					parseProtoCssRules(styleBuf, cssRules);
					styleBuf.clear();
					inStyleBlock = false;
					styleIsFence = false;
				} else {
					styleBuf.append(line);
					styleBuf.append(QChar('\n'));
				}
			} else {
				const qsizetype closeIdx = line.indexOf(QStringLiteral("</style>"), 0, Qt::CaseInsensitive);
				if( closeIdx >= 0 ) {
					styleBuf.append(line.left(closeIdx));
					parseProtoCssRules(styleBuf, cssRules);
					styleBuf.clear();
					inStyleBlock = false;
				} else {
					styleBuf.append(line);
					styleBuf.append(QChar('\n'));
				}
			}
			continue;
		}
		//	表キャプション（Table: ...）が直後の表（CSV / GFM）に先行する場合
		if( !inCodeBlock && ln + 1 < lines.size() ) {
			QString capText;
			if( parseTableCaption(line, capText)
				&& (isCsvFenceLine(lines[ln + 1]) || findGfmSepLine(lines, static_cast<int>(ln + 1)) > static_cast<int>(ln + 1)) )
			{
				activeListIndent = -1;
				resetOrderedNums();
				RichBlock capBlk;
				capBlk.srcStartLine = static_cast<int>(ln);
				capBlk.srcEndLine = static_cast<int>(ln);
				capBlk.blockStyle.topMargin = 6.0;
				capBlk.blockStyle.bottomMargin = 2.0;
				capBlk.blockStyle.keepWithNext = true;
				capBlk.baseCharStyle.bold = true;
				capBlk.baseCharStyle.fontPointSize = qMax(7.5, basePt * 0.92);
				parseInlineFormatted(capText, capBlk.baseCharStyle, false, capBlk.displayText, capBlk.spans, capBlk.baseCharStyle.fontPointSize, &cssRules);
				blocks.push_back(std::move(capBlk));
				pendingTableCaption = true;
				continue;
			}
		}
		//	CSV フェンス表（```csv / ```csv{header=N width=...}）
		int csvHeaderRows = 1;
		QString csvWidthSpec;
		if( !inCodeBlock && isCsvFenceLine(line, &csvHeaderRows, &csvWidthSpec) ) {
			activeListIndent = -1;
			resetOrderedNums();
			const int startLn = static_cast<int>(ln);
			QList<QStringList> rows;
			bool inQuotes = false;
			QStringList curFields;
			QString curField;
			while( ++ln < lines.size() && !isCodeFenceLine(lines[ln]) ) {
				if( !inQuotes && lines[ln].trimmed().isEmpty() )
					continue;
				if( parseCsvRowLine(lines[ln], inQuotes, curFields, curField) )
					rows.append(curFields);
			}
			if( inQuotes && (!curFields.isEmpty() || !curField.isEmpty()) ) {
				curFields.append(curField.trimmed());
				rows.append(curFields);
			}
			const int endLn = static_cast<int>(qMin(ln, lines.size() - 1));
			const bool hasTopCap = pendingTableCaption;
			pendingTableCaption = false;
			QString footText;
			const bool hasFooter = (ln + 1 < lines.size() && parseTableCaption(lines[ln + 1], footText));
			if( !rows.isEmpty() ) {
				blocks.push_back(buildRichTableBlock(
					rows, {}, csvHeaderRows, csvWidthSpec, startLn, endLn, basePt,
					m_tableHeaderColor, m_tableZebraColor1, m_tableZebraColor2, &cssRules,
					hasTopCap, hasFooter));
			}
			if( hasFooter ) {
				++ln;
				RichBlock fBlk;
				fBlk.srcStartLine = static_cast<int>(ln);
				fBlk.srcEndLine = static_cast<int>(ln);
				fBlk.blockStyle.topMargin = 2.0;
				fBlk.blockStyle.bottomMargin = 6.0;
				fBlk.baseCharStyle.fontPointSize = qMax(7.5, basePt * 0.88);
				fBlk.baseCharStyle.foreground = QColor(0x70, 0x70, 0x70);
				parseInlineFormatted(footText, fBlk.baseCharStyle, false, fBlk.displayText, fBlk.spans, fBlk.baseCharStyle.fontPointSize, &cssRules);
				blocks.push_back(std::move(fBlk));
			}
			continue;
		}
		if( isCodeFenceLine(line) ) {
			inCodeBlock = !inCodeBlock;
			activeListIndent = -1;
			resetOrderedNums();
			continue;
		}
		if( inCodeBlock ) {
			RichBlock blk;
			blk.displayText = line;
			blk.baseCharStyle.monospace = true;
			blk.blockStyle.leftMargin = 12.0;
			blk.blockStyle.bottomMargin = 1.0;
			blk.srcStartLine = static_cast<int>(ln);
			blk.srcEndLine = static_cast<int>(ln);
			blocks.push_back(std::move(blk));
			continue;
		}

		//	:::style ... ::: / <style> ... </style> ブロック
		if( isStyleFenceOpen(line) ) {
			inStyleBlock = true;
			styleIsFence = true;
			styleBuf.clear();
			activeListIndent = -1;
			resetOrderedNums();
			continue;
		}
		{
			const QString ts = line.trimmed();
			if( ts.startsWith(QStringLiteral("<style"), Qt::CaseInsensitive)
				&& ts.size() >= 7 && (ts[6] == QChar('>') || ts[6].isSpace()) )
			{
				const qsizetype openGt = ts.indexOf(QChar('>'), 6);
				if( openGt >= 6 ) {
					const QString afterOpen = ts.mid(openGt + 1);
					const qsizetype closeIdx = afterOpen.indexOf(QStringLiteral("</style>"), 0, Qt::CaseInsensitive);
					if( closeIdx >= 0 ) {
						parseProtoCssRules(afterOpen.left(closeIdx), cssRules);
					} else {
						inStyleBlock = true;
						styleIsFence = false;
						styleBuf = afterOpen + QChar('\n');
					}
					activeListIndent = -1;
					resetOrderedNums();
					continue;
				}
			}
		}

		//	::toc / ::toc depth=N
		int tocDepth = 2;
		if( parseTocDirectiveLine(line, &tocDepth) ) {
			activeListIndent = -1;
			resetOrderedNums();
			const int minLevel = (tocDepth <= 1) ? 1 : 2;
			bool scanCode = false;
			bool scanStyle = false;
			bool scanStyleFence = false;
			int tocHBase = 0;
			int tocHNums[6] = {0, 0, 0, 0, 0, 0};
			struct TocItem {
				int level = 2;
				QString display;
				QString anchor;
			};
			QVector<TocItem> tocItems;
			for( qsizetype k = 0; k < lines.size(); ++k ) {
				const QString &sl = lines[k];
				if( scanStyle ) {
					if( scanStyleFence ) {
						if( isStyleFenceClose(sl) ) { scanStyle = false; scanStyleFence = false; }
					} else if( sl.contains(QStringLiteral("</style>"), Qt::CaseInsensitive) ) {
						scanStyle = false;
					}
					continue;
				}
				if( !scanCode ) {
					if( isStyleFenceOpen(sl) ) { scanStyle = true; scanStyleFence = true; continue; }
					const QString sts = sl.trimmed();
					if( sts.startsWith(QStringLiteral("<style"), Qt::CaseInsensitive)
						&& sts.size() >= 7 && (sts[6] == QChar('>') || sts[6].isSpace()) )
					{
						if( !sts.contains(QStringLiteral("</style>"), Qt::CaseInsensitive) ) {
							scanStyle = true;
							scanStyleFence = false;
						}
						continue;
					}
				}
				if( isCodeFenceLine(sl) ) {
					scanCode = !scanCode;
					continue;
				}
				if( scanCode ) continue;
				QString hText;
				const int lv = parseHeadingLine(sl, hText);
				if( lv > 0 ) {
					QString numRest;
					QString disp = hText.trimmed();
					if( stripAutoHeadingPrefix(hText, numRest) ) {
						const QString numStr = advanceHeadingNumber(lv, tocHBase, tocHNums);
						disp = (numStr + numRest).trimmed();
					}
					if( k > ln && lv >= minLevel && lv <= tocDepth ) {
						const QString anc = plainHeadingTextForAnchor(disp);
						tocItems.append({lv, disp, anc.isEmpty() ? disp : anc});
					}
				}
			}
			if( tocItems.isEmpty() ) {
				RichBlock blk;
				blk.srcStartLine = static_cast<int>(ln);
				blk.srcEndLine = static_cast<int>(ln);
				blk.displayText = QStringLiteral("(TOC)");
				blk.baseCharStyle.foreground = QColor(0x88, 0x88, 0x88);
				blk.blockStyle.topMargin = 4.0;
				blk.blockStyle.bottomMargin = 4.0;
				blocks.push_back(std::move(blk));
			} else {
				static const RichListMarker kTocBullets[3] = {
					RichListMarker::Disc,
					RichListMarker::Circle,
					RichListMarker::Square,
				};
				for( qsizetype ti = 0; ti < tocItems.size(); ++ti ) {
					const TocItem &it = tocItems[ti];
					const int relIndent = qMax(0, it.level - minLevel);
					RichBlock blk;
					blk.srcStartLine = static_cast<int>(ln);
					blk.srcEndLine = static_cast<int>(ln);
					blk.blockStyle.listMarker = kTocBullets[relIndent % 3];
					blk.blockStyle.listIndent = relIndent;
					blk.blockStyle.leftMargin = (relIndent + 1) * kListIndentStep;
					blk.blockStyle.topMargin = (ti == 0) ? 4.0 : 1.0;
					blk.blockStyle.bottomMargin = (ti + 1 == tocItems.size()) ? 6.0 : 1.0;
					RichCharStyle linkSt = blk.baseCharStyle;
					linkSt.underline = true;
					linkSt.linkHref = QStringLiteral("#") + QString::fromUtf8(QUrl::toPercentEncoding(it.anchor));
					parseInlineFormatted(it.display, linkSt, true, blk.displayText, blk.spans, basePt, &cssRules);
					blocks.push_back(std::move(blk));
				}
			}
			continue;
		}

		QString parsedText;
		if( const int level = parseHeadingLine(line, parsedText); level > 0 ) {
			activeListIndent = -1;
			resetOrderedNums();
			RichBlock blk;
			blk.srcStartLine = static_cast<int>(ln);
			blk.srcEndLine = static_cast<int>(ln);
			blk.blockStyle.headingLevel = level;
			blk.blockStyle.keepWithNext = true;
			blk.baseCharStyle.bold = true;

			if( level == 1 ) {
				if( m_headingStyle.h1Center )
					blk.blockStyle.alignment = Qt::AlignCenter;
				blk.blockStyle.spanAllColumns = true;
				blk.blockStyle.topMargin = static_cast<qreal>(m_headingStyle.h1TopMarginPx);
				blk.blockStyle.bottomMargin = static_cast<qreal>(m_headingStyle.h1BottomMarginPx);
				blk.baseCharStyle.fontPointSize = basePt * (m_headingStyle.h1ScalePct / 100.0);
			} else {
				const int idx = qBound(0, level - 2, 4);
				const MarkdownPreview::HeadingLevelStyle &ls = m_headingStyle.levels[idx];
				blk.blockStyle.topMargin = static_cast<qreal>(ls.topMarginPx);
				blk.blockStyle.bottomMargin = static_cast<qreal>(ls.bottomMarginPx);
				blk.baseCharStyle.fontPointSize = basePt * (ls.scalePct / 100.0);
				if( ls.barWidthPx > 0 ) {
					blk.blockStyle.leftMargin = static_cast<qreal>(ls.barWidthPx) + kHeadingBarGap;
					blk.blockStyle.headingBarWidth = ls.barWidthPx;
					blk.blockStyle.headingBarColor = m_headingDarkMode ? ls.darkBarColor : ls.lightBarColor;
				}
				blk.blockStyle.headingSeparator = ls.separator;
			}

			QString numRest;
			if( stripAutoHeadingPrefix(parsedText, numRest) ) {
				const QString numStr = advanceHeadingNumber(level, headingNumBase, headingNums);
				blk.displayText.append(numStr);
				parseInlineFormatted(numRest, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules);
			} else {
				parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules);
			}
			blocks.push_back(std::move(blk));
			continue;
		}

		if( const int metaKind = parseTitleMetaDirective(line, parsedText); metaKind > 0 ) {
			activeListIndent = -1;
			resetOrderedNums();
			RichBlock blk;
			blk.srcStartLine = static_cast<int>(ln);
			blk.srcEndLine = static_cast<int>(ln);
			blk.blockStyle.alignment = Qt::AlignCenter;
			blk.blockStyle.spanAllColumns = true;
			if( metaKind == 1 ) {
				blk.baseCharStyle.fontPointSize = basePt * (m_headingStyle.levels[1].scalePct / 100.0);
				blk.blockStyle.topMargin = 2.0;
				blk.blockStyle.bottomMargin = 8.0;
				parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules);
			} else {
				blk.baseCharStyle.fontPointSize = basePt * (m_headingStyle.levels[2].scalePct / 100.0);
				blk.blockStyle.topMargin = 2.0;
				blk.blockStyle.bottomMargin = 10.0;
				if( parsedText.contains(QStringLiteral("@[")) ) {
					QStringList affiliations;
					const qsizetype plen = parsedText.size();
					qsizetype segStart = 0;
					bool prevWasAff = false;
					RichCharStyle supSt = blk.baseCharStyle;
					supSt.verticalAlign = +1;
					for( qsizetype pos = 0; pos < plen; ) {
						if( parsedText[pos] == QChar('\\') && pos + 1 < plen ) { pos += 2; continue; }
						if( parsedText[pos] == QChar('@') && pos + 1 < plen && parsedText[pos + 1] == QChar('[') ) {
							const qsizetype closeB = parsedText.indexOf(QChar(']'), pos + 2);
							if( closeB > pos + 2 ) {
								const QString aff = parsedText.mid(pos + 2, closeB - (pos + 2)).trimmed();
								if( !aff.isEmpty() ) {
									if( pos > segStart ) {
										parseInlineFormatted(parsedText.mid(segStart, pos - segStart), blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules);
										prevWasAff = false;
									}
									int affIdx = static_cast<int>(affiliations.indexOf(aff));
									if( affIdx < 0 ) {
										affIdx = static_cast<int>(affiliations.size());
										affiliations.append(aff);
									}
									const QString mark = (prevWasAff ? QStringLiteral(",") : QString()) + QString(affIdx + 1, QChar(0x2020));
									appendStyledText(blk.displayText, blk.spans, mark, supSt, true);
									pos = closeB + 1;
									segStart = pos;
									prevWasAff = true;
									continue;
								}
							}
						}
						++pos;
					}
					if( segStart < plen )
						parseInlineFormatted(parsedText.mid(segStart), blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules);
					if( !affiliations.isEmpty() ) {
						blk.displayText.append(QChar::LineSeparator);
						for( int ai = 0; ai < affiliations.size(); ++ai ) {
							if( ai > 0 )
								blk.displayText.append(QStringLiteral("   "));
							appendStyledText(blk.displayText, blk.spans, QString(ai + 1, QChar(0x2020)), supSt, true);
							blk.displayText.append(QChar(0x00A0));
							parseInlineFormatted(affiliations[ai], blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules);
						}
					}
				} else {
					parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules);
				}
			}
			blocks.push_back(std::move(blk));
			continue;
		}

		const Qt::Alignment bodyAlign = m_justifyBody ? Qt::AlignJustify : Qt::AlignLeft;
		int indent = 0;
		bool checked = false;
		if( parseCheckboxLine(line, indent, checked, parsedText) ) {
			resetOrderedNums();
			RichBlock blk;
			blk.srcStartLine = static_cast<int>(ln);
			blk.srcEndLine = static_cast<int>(ln);
			blk.blockStyle.alignment = bodyAlign;
			blk.blockStyle.listMarker = checked ? RichListMarker::CheckboxChecked : RichListMarker::CheckboxUnchecked;
			blk.blockStyle.listIndent = indent;
			blk.blockStyle.leftMargin = (indent + 1) * kListIndentStep + 4.0;
			blk.blockStyle.bottomMargin = 2.0;
			activeListIndent = indent;
			activeListLeftMargin = blk.blockStyle.leftMargin;
			parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules);
			blocks.push_back(std::move(blk));
			continue;
		}

		if( parseListLine(line, indent, parsedText) ) {
			resetOrderedNums();
			static const RichListMarker kBullets[3] = {
				RichListMarker::Disc,
				RichListMarker::Circle,
				RichListMarker::Square,
			};
			RichBlock blk;
			blk.srcStartLine = static_cast<int>(ln);
			blk.srcEndLine = static_cast<int>(ln);
			blk.blockStyle.alignment = bodyAlign;
			blk.blockStyle.listMarker = kBullets[indent % 3];
			blk.blockStyle.listIndent = indent;
			blk.blockStyle.leftMargin = (indent + 1) * kListIndentStep;
			blk.blockStyle.bottomMargin = 2.0;
			activeListIndent = indent;
			activeListLeftMargin = blk.blockStyle.leftMargin;
			parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules);
			blocks.push_back(std::move(blk));
			continue;
		}

		int parsedNum = 1;
		if( parseNumListLine(line, indent, parsedNum, parsedText) ) {
			const int lv = qBound(0, indent, 7);
			if( orderedNums[lv] == 0 )
				orderedNums[lv] = qMax(1, parsedNum);
			else
				++orderedNums[lv];
			for( int k = lv + 1; k < 8; ++k )
				orderedNums[k] = 0;
			RichBlock blk;
			blk.srcStartLine = static_cast<int>(ln);
			blk.srcEndLine = static_cast<int>(ln);
			blk.blockStyle.alignment = bodyAlign;
			blk.blockStyle.listMarker = RichListMarker::Ordered;
			blk.blockStyle.listIndent = indent;
			blk.blockStyle.listMarkerText = QStringLiteral("%1.").arg(orderedNums[lv]);
			blk.blockStyle.leftMargin = (indent + 1) * kListIndentStep + 6.0;
			blk.blockStyle.bottomMargin = 2.0;
			activeListIndent = indent;
			activeListLeftMargin = blk.blockStyle.leftMargin;
			parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules);
			blocks.push_back(std::move(blk));
			continue;
		}

		//	BOX 記法（[]{options} text / [] text とインデントされた子要素・入れ子 BOX）
		int rootBoxIndent = 0;
		ProtoBoxOptions rootBoxOpt;
		QString rootBoxTitle;
		if( parseProtoBoxLine(line, rootBoxIndent, rootBoxOpt, rootBoxTitle) ) {
			activeListIndent = -1;
			auto root = std::make_shared<ProtoBoxNode>();
			root->indent = rootBoxIndent;
			root->opt = rootBoxOpt;
			root->title = rootBoxTitle;
			root->srcLine = static_cast<int>(ln);

			QVector<ProtoBoxNode *> stack;
			stack.append(root.get());
			qsizetype lastConsumedLn = ln;
			qsizetype probeLn = ln + 1;
			bool afterBlank = false;
			while( probeLn < lines.size() ) {
				if( lines[probeLn].trimmed().isEmpty() ) {
					qsizetype nextNonBlank = probeLn + 1;
					while( nextNonBlank < lines.size() && lines[nextNonBlank].trimmed().isEmpty() )
						++nextNonBlank;
					if( nextNonBlank >= lines.size() || measureBoxIndent(lines[nextNonBlank]) <= rootBoxIndent )
						break;
					for( qsizetype k = probeLn; k < nextNonBlank; ++k ) {
						ProtoBoxChild c;
						c.isBox = false;
						c.rawLine.clear();
						c.srcLine = static_cast<int>(k);
						stack.back()->children.append(c);
						lastConsumedLn = k;
					}
					probeLn = nextNonBlank;
					afterBlank = true;
					continue;
				}
				const int ind = measureBoxIndent(lines[probeLn]);
				int childInd = 0;
				ProtoBoxOptions childOpt;
				QString childTitle;
				const bool isBox = parseProtoBoxLine(lines[probeLn], childInd, childOpt, childTitle);
				if( isBox ) {
					if( ind <= rootBoxIndent )
						break;
					while( stack.size() > 1 && ind <= stack.back()->indent )
						stack.pop_back();
					auto childBox = std::make_shared<ProtoBoxNode>();
					childBox->indent = childInd;
					childBox->opt = childOpt;
					childBox->title = childTitle;
					childBox->srcLine = static_cast<int>(probeLn);
					ProtoBoxChild c;
					c.isBox = true;
					c.box = childBox;
					stack.back()->children.append(c);
					stack.append(childBox.get());
				} else {
					if( afterBlank ) {
						if( ind <= rootBoxIndent )
							break;
						while( stack.size() > 1 && ind <= stack.back()->indent )
							stack.pop_back();
					}
					if( stack.back()->contentBaseIndent < 0 && ind > stack.back()->indent )
						stack.back()->contentBaseIndent = ind;
					ProtoBoxChild c;
					c.isBox = false;
					c.rawLine = lines[probeLn];
					c.srcLine = static_cast<int>(probeLn);
					stack.back()->children.append(c);
				}
				afterBlank = false;
				lastConsumedLn = probeLn;
				++probeLn;
			}
			RichBlock boxBlk = buildRichBoxBlock(*root, basePt, QColor(), baseUrl(), &cssRules, orderedNums, 0);
			boxBlk.srcEndLine = static_cast<int>(lastConsumedLn);
			blocks.push_back(std::move(boxBlk));
			ln = lastConsumedLn;
			continue;
		}

		//	GFM 表（複数行ヘッダ・列揃え・< / ^ 結合対応）
		if( ln + 1 < lines.size() ) {
			QVector<Qt::Alignment> aligns;
			const int sepLn = findGfmSepLine(lines, static_cast<int>(ln), &aligns);
			if( sepLn > static_cast<int>(ln) ) {
				activeListIndent = -1;
				resetOrderedNums();
				const int startLn = static_cast<int>(ln);
				const int gfmHeaderRows = sepLn - startLn;
				QList<QStringList> rows;
				for( int hln = startLn; hln < sepLn; ++hln ) {
					QStringList hCells;
					parseGfmRow(lines[hln], hCells);
					rows.append(hCells);
				}
				ln = sepLn;
				while( ln + 1 < lines.size() ) {
					QStringList rowCells;
					if( !parseGfmRow(lines[ln + 1], rowCells) )
						break;
					++ln;
					rows.append(rowCells);
				}
				const int endLn = static_cast<int>(ln);
				const bool hasTopCap = pendingTableCaption;
				pendingTableCaption = false;
				QString footText;
				const bool hasFooter = (ln + 1 < lines.size() && parseTableCaption(lines[ln + 1], footText));
				blocks.push_back(buildRichTableBlock(
					rows, aligns, gfmHeaderRows, QString(), startLn, endLn, basePt,
					m_tableHeaderColor, m_tableZebraColor1, m_tableZebraColor2, &cssRules,
					hasTopCap, hasFooter));
				if( hasFooter ) {
					++ln;
					RichBlock fBlk;
					fBlk.srcStartLine = static_cast<int>(ln);
					fBlk.srcEndLine = static_cast<int>(ln);
					fBlk.blockStyle.topMargin = 2.0;
					fBlk.blockStyle.bottomMargin = 6.0;
					fBlk.baseCharStyle.fontPointSize = qMax(7.5, basePt * 0.88);
					fBlk.baseCharStyle.foreground = QColor(0x70, 0x70, 0x70);
					parseInlineFormatted(footText, fBlk.baseCharStyle, false, fBlk.displayText, fBlk.spans, fBlk.baseCharStyle.fontPointSize, &cssRules);
					blocks.push_back(std::move(fBlk));
				}
				continue;
			}
		}

		//	単独画像行（![alt](src){width=... height=...}）
		QString imgAlt, imgSrc, imgWSpec, imgHSpec;
		if( parseStandaloneImageLine(line, imgAlt, imgSrc, imgWSpec, imgHSpec) ) {
			activeListIndent = -1;
			resetOrderedNums();
			RichBlock blk;
			blk.srcStartLine = static_cast<int>(ln);
			blk.srcEndLine = static_cast<int>(ln);
			blk.blockStyle.topMargin = 4.0;
			blk.blockStyle.bottomMargin = 6.0;
			QUrl url(imgSrc);
			if( url.isRelative() && baseUrl().isValid() )
				url = baseUrl().resolved(url);
			const QString localPath = url.isLocalFile() ? url.toLocalFile() : imgSrc;
			QImage img(localPath);
			if( !img.isNull() ) {
				blk.image = std::move(img);
				blk.imageWidthSpec = imgWSpec;
				blk.imageHeightSpec = imgHSpec;
			} else {
				blk.displayText = imgAlt.isEmpty() ? imgSrc : QStringLiteral("[%1]").arg(imgAlt);
				blk.baseCharStyle.foreground = QColor(0x88, 0x88, 0x88);
			}
			blocks.push_back(std::move(blk));
			continue;
		}

		//	通常段落（リスト直後のインデント継続行は左余白を引き継ぐ）
		RichBlock blk;
		blk.srcStartLine = static_cast<int>(ln);
		blk.srcEndLine = static_cast<int>(ln);
		blk.blockStyle.alignment = bodyAlign;
		blk.blockStyle.bottomMargin = 4.0;
		const QString trimmed = line.trimmed();
		if( trimmed.isEmpty() ) {
			activeListIndent = -1;
			resetOrderedNums();
		} else if( activeListIndent >= 0 && !line.isEmpty() && (line[0] == QChar(' ') || line[0] == QChar('\t')) ) {
			blk.blockStyle.leftMargin = activeListLeftMargin;
			blk.blockStyle.bottomMargin = 2.0;
			parseInlineFormatted(trimmed, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules);
			blocks.push_back(std::move(blk));
			continue;
		} else {
			activeListIndent = -1;
			resetOrderedNums();
		}
		parseInlineFormatted(line, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules);
		blocks.push_back(std::move(blk));
	}

	setBlocks(std::move(blocks));
}

void MarkdownPreviewProto::setMarkdown(TextDocument *srcDoc)
{
	if( !srcDoc ) {
		m_lastMarkdown.clear();
		clear();
		return;
	}
	setMarkdown(srcDoc->toPlainText());
}

void MarkdownPreviewProto::updateMarkdown(TextDocument *srcDoc, int hintSrcLine, bool *outHeadingsChanged)
{
	Q_UNUSED(hintSrcLine);
	if( outHeadingsChanged )
		*outHeadingsChanged = false;
	setMarkdown(srcDoc);
}

void MarkdownPreviewProto::setTableColors(const QColor &header, const QColor &zebra1, const QColor &zebra2)
{
	m_tableHeaderColor = header;
	m_tableZebraColor1 = zebra1;
	m_tableZebraColor2 = zebra2;
	if( !m_lastMarkdown.isEmpty() )
		setMarkdown(m_lastMarkdown);
	else if( viewport() )
		viewport()->update();
}

void MarkdownPreviewProto::setBlockBgColors(const QColor &codeBg, const QColor &quoteBg)
{
	m_codeBlockBgColor = codeBg;
	m_quoteBgColor = quoteBg;
	viewport()->update();
}

void MarkdownPreviewProto::setHeadingStyle(const MarkdownPreview::HeadingStyle &style, bool darkMode)
{
	m_headingStyle = style;
	m_headingDarkMode = darkMode;
	if( !m_lastMarkdown.isEmpty() )
		setMarkdown(m_lastMarkdown);
	else
		viewport()->update();
}

void MarkdownPreviewProto::setPageLayoutMode(bool enabled)
{
	if( m_pageLayoutMode == enabled )
		return;
	m_pageLayoutMode = enabled;
	if( m_pageLayoutMode ) {
		//	多段組テスト用：A4 相当（96dpi: 794x1123）の 2 段組ページレイアウト
		setPageColumnsLayout(QSizeF(794.0, 1123.0), QMarginsF(48.0, 48.0, 48.0, 48.0), 2, 28.0, 24.0);
	} else {
		clearPageColumnsLayout();
	}
}

void MarkdownPreviewProto::setJustifyBody(bool enabled)
{
	if( m_justifyBody == enabled )
		return;
	m_justifyBody = enabled;
	if( !m_lastMarkdown.isEmpty() )
		setMarkdown(m_lastMarkdown);
}

void MarkdownPreviewProto::setPrintMarginsMm(int leftMm, int rightMm, int topMm, int bottomMm)
{
	m_printMarginLeftMm = leftMm;
	m_printMarginRightMm = rightMm;
	m_printMarginTopMm = topMm;
	m_printMarginBottomMm = bottomMm;
}

void MarkdownPreviewProto::setPrintPageFormat(int pageSizeId, bool landscape)
{
	m_printPageSizeId = pageSizeId;
	m_printLandscape = landscape;
}

void MarkdownPreviewProto::setPrintHeaderFooter(const MarkdownPreview::PrintHeaderFooter &hf)
{
	m_printHF = hf;
}

void MarkdownPreviewProto::scrollToSourceLine(int srcLine, qreal subLineFrac)
{
	Q_UNUSED(srcLine);
	Q_UNUSED(subLineFrac);
}

bool MarkdownPreviewProto::jumpToHeadingAnchor(const QString &anchor)
{
	Q_UNUSED(anchor);
	return false;
}

bool MarkdownPreviewProto::topSourceLine(int &outLine, qreal &outFrac) const
{
	outLine = 0;
	outFrac = 0.0;
	return false;
}

void MarkdownPreviewProto::setCursorFromSrcPos(int srcPos, int srcAnchor)
{
	Q_UNUSED(srcPos);
	Q_UNUSED(srcAnchor);
}

void MarkdownPreviewProto::print(QPagedPaintDevice *printer, qreal baseFontPt, const QString &docFileName) const
{
	Q_UNUSED(printer);
	Q_UNUSED(baseFontPt);
	Q_UNUSED(docFileName);
}

void MarkdownPreviewProto::paintEvent(QPaintEvent *event)
{
	RichTextEdit::paintEvent(event);
}
