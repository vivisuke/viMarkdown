#include "MarkdownPreviewProto.h"
#include "TextDocument.h"

#include <QFontMetricsF>
#include <QPainter>
#include <QPaintEvent>

namespace {
constexpr qreal kHeadingBarGap = 8.0;
constexpr int kMaxInlineDepth = 32;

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

		//	リンク（[text](url)）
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
					parseInlineFormatted(text.mid(i + 1, closeBracket - (i + 1)), st, true, outText, outSpans, depth + 1);
					i = closeParen + 1;
					continue;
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
				parseInlineFormatted(text.mid(i + 3, closePos - (i + 3)), st, true, outText, outSpans, depth + 1);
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
				parseInlineFormatted(text.mid(i + 2, closePos - (i + 2)), st, true, outText, outSpans, depth + 1);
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
				parseInlineFormatted(text.mid(i + 2, closePos - (i + 2)), st, true, outText, outSpans, depth + 1);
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
				parseInlineFormatted(text.mid(i + 1, closePos - (i + 1)), st, true, outText, outSpans, depth + 1);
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
					parseInlineFormatted(text.mid(i + 2, closeBrace - (i + 2)), st, true, outText, outSpans, depth + 1);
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
				parseInlineFormatted(text.mid(i + 2, closeBrace - (i + 2)), st, true, outText, outSpans, depth + 1);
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
					parseInlineFormatted(text.mid(i + 5, closeIdx - (i + 5)), st, true, outText, outSpans, depth + 1);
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
	int headingNumBase = 0;
	int headingNums[6] = {0, 0, 0, 0, 0, 0};
	int orderedNums[8] = {0, 0, 0, 0, 0, 0, 0, 0};
	int activeListIndent = -1;
	qreal activeListLeftMargin = 0.0;
	auto resetOrderedNums = [&]() {
		for( int &n : orderedNums ) n = 0;
	};
	constexpr qreal kListIndentStep = 20.0;

	for( qsizetype ln = 0; ln < lines.size(); ++ln ) {
		const QString &line = lines[ln];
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
				parseInlineFormatted(numRest, blk.baseCharStyle, false, blk.displayText, blk.spans);
			} else {
				parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans);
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
			if( metaKind == 1 ) {
				blk.baseCharStyle.fontPointSize = basePt * (m_headingStyle.levels[1].scalePct / 100.0);
				blk.blockStyle.topMargin = 2.0;
				blk.blockStyle.bottomMargin = 8.0;
				parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans);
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
										parseInlineFormatted(parsedText.mid(segStart, pos - segStart), blk.baseCharStyle, false, blk.displayText, blk.spans);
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
						parseInlineFormatted(parsedText.mid(segStart), blk.baseCharStyle, false, blk.displayText, blk.spans);
					if( !affiliations.isEmpty() ) {
						blk.displayText.append(QChar::LineSeparator);
						for( int ai = 0; ai < affiliations.size(); ++ai ) {
							if( ai > 0 )
								blk.displayText.append(QStringLiteral("   "));
							appendStyledText(blk.displayText, blk.spans, QString(ai + 1, QChar(0x2020)), supSt, true);
							blk.displayText.append(QChar(0x00A0));
							parseInlineFormatted(affiliations[ai], blk.baseCharStyle, false, blk.displayText, blk.spans);
						}
					}
				} else {
					parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans);
				}
			}
			blocks.push_back(std::move(blk));
			continue;
		}

		int indent = 0;
		bool checked = false;
		if( parseCheckboxLine(line, indent, checked, parsedText) ) {
			resetOrderedNums();
			RichBlock blk;
			blk.srcStartLine = static_cast<int>(ln);
			blk.srcEndLine = static_cast<int>(ln);
			blk.blockStyle.listMarker = checked ? RichListMarker::CheckboxChecked : RichListMarker::CheckboxUnchecked;
			blk.blockStyle.listIndent = indent;
			blk.blockStyle.leftMargin = (indent + 1) * kListIndentStep + 4.0;
			blk.blockStyle.bottomMargin = 2.0;
			activeListIndent = indent;
			activeListLeftMargin = blk.blockStyle.leftMargin;
			parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans);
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
			blk.blockStyle.listMarker = kBullets[indent % 3];
			blk.blockStyle.listIndent = indent;
			blk.blockStyle.leftMargin = (indent + 1) * kListIndentStep;
			blk.blockStyle.bottomMargin = 2.0;
			activeListIndent = indent;
			activeListLeftMargin = blk.blockStyle.leftMargin;
			parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans);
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
			blk.blockStyle.listMarker = RichListMarker::Ordered;
			blk.blockStyle.listIndent = indent;
			blk.blockStyle.listMarkerText = QStringLiteral("%1.").arg(orderedNums[lv]);
			blk.blockStyle.leftMargin = (indent + 1) * kListIndentStep + 6.0;
			blk.blockStyle.bottomMargin = 2.0;
			activeListIndent = indent;
			activeListLeftMargin = blk.blockStyle.leftMargin;
			parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans);
			blocks.push_back(std::move(blk));
			continue;
		}

		//	通常段落（リスト直後のインデント継続行は左余白を引き継ぐ）
		RichBlock blk;
		blk.srcStartLine = static_cast<int>(ln);
		blk.srcEndLine = static_cast<int>(ln);
		blk.blockStyle.bottomMargin = 4.0;
		const QString trimmed = line.trimmed();
		if( trimmed.isEmpty() ) {
			activeListIndent = -1;
			resetOrderedNums();
		} else if( activeListIndent >= 0 && !line.isEmpty() && (line[0] == QChar(' ') || line[0] == QChar('\t')) ) {
			blk.blockStyle.leftMargin = activeListLeftMargin;
			blk.blockStyle.bottomMargin = 2.0;
			parseInlineFormatted(trimmed, blk.baseCharStyle, false, blk.displayText, blk.spans);
			blocks.push_back(std::move(blk));
			continue;
		} else {
			activeListIndent = -1;
			resetOrderedNums();
		}
		parseInlineFormatted(line, blk.baseCharStyle, false, blk.displayText, blk.spans);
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
