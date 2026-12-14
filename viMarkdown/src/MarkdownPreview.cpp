#include "MarkdownPreview.h"
#include "TextDocument.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QDesktopServices>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QHash>
#include <QImage>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLocale>
#include <QMarginsF>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPageLayout>
#include <QPageSize>
#include <QPagedPaintDevice>
#include <QPainter>
#include <QPointer>
#include <QPrinter>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QSignalBlocker>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextFragment>
#include <QTextFrame>
#include <QTextImageFormat>
#include <QTextList>
#include <QTextListFormat>
#include <QTextTable>
#include <QTextTableCell>
#include <QTextTableCellFormat>
#include <QTextTableFormat>
#include <QTimer>
#include <QUrl>
#include <QWheelEvent>
#include <QXmlStreamReader>
#include <algorithm>
#include <cmath>
#include <memory>
#include "lunasvg.h"

extern ushort getKeisenConnectionBits(QChar ch);

namespace {
constexpr int kBlockNormal = 0;
constexpr int kBlockQuote = 1;
constexpr int kBlockCode = 2;
constexpr int kBlockCheckbox = 3;
constexpr int kMaxInlineDepth = 64;
constexpr int kPropBoxRounded = QTextFormat::UserProperty + 101;
constexpr int kPropKeepWithNextBreak = QTextFormat::UserProperty + 102;
constexpr int kPropFootnoteNumber = QTextFormat::UserProperty + 103;
constexpr int kPropFootnoteText = QTextFormat::UserProperty + 104;
constexpr int kPropFootnoteBlock = QTextFormat::UserProperty + 105;
constexpr int kPropFootnotePageBreak = QTextFormat::UserProperty + 106;
constexpr int kPropBoxFootnotes = QTextFormat::UserProperty + 107;
constexpr int kPropHrPageBreak = QTextFormat::UserProperty + 108;
constexpr int kPropHrOrigTopMargin = QTextFormat::UserProperty + 109;
constexpr int kPropHorizontalRule = QTextFormat::UserProperty + 110;
constexpr int kPropLastPageOrigBottomMargin = QTextFormat::UserProperty + 111;
constexpr int kPropImgWidthSpec = QTextFormat::UserProperty + 112;
constexpr int kPropImgHeightSpec = QTextFormat::UserProperty + 113;
constexpr int kPropTableCaption = QTextFormat::UserProperty + 114;
constexpr qreal kBoxBorderWidth = 1.5;
constexpr qreal kBoxRoundRadius = 8.0;

bool parseImgDimSpec(const QString &spec, qreal refPx, qreal origPx, qreal &outPx)
{
	QString s = spec.trimmed().toLower();
	if( s.isEmpty() )
		return false;
	qreal mult = 1.0;
	bool isPercent = false;
	if( s.endsWith(QStringLiteral("px")) ) {
		s.chop(2);
	} else if( s.endsWith(QStringLiteral("pt")) ) {
		s.chop(2);
		mult = 96.0 / 72.0;
	} else if( s.endsWith(QChar('%')) ) {
		s.chop(1);
		isPercent = true;
	}
	bool ok = false;
	const qreal val = s.trimmed().toDouble(&ok);
	if( !ok || val <= 0.0 )
		return false;
	if( isPercent ) {
		const qreal base = (refPx > 0.0) ? refPx : origPx;
		outPx = base * val / 100.0;
	} else {
		outPx = val * mult;
	}
	return outPx > 0.0;
}

QSizeF computeImageTargetSize(const QSizeF &origSz, qreal maxW, const QString &widthSpec, const QString &heightSpec)
{
	if( origSz.width() <= 0.0 || origSz.height() <= 0.0 )
		return origSz;
	qreal reqW = 0.0;
	qreal reqH = 0.0;
	const bool hasW = parseImgDimSpec(widthSpec, maxW, origSz.width(), reqW);
	const bool hasH = parseImgDimSpec(heightSpec, 0.0, origSz.height(), reqH);
	qreal targetW = origSz.width();
	qreal targetH = origSz.height();
	if( hasW && hasH ) {
		targetW = reqW;
		targetH = reqH;
	} else if( hasW ) {
		targetW = reqW;
		targetH = origSz.height() * (targetW / origSz.width());
	} else if( hasH ) {
		targetH = reqH;
		targetW = origSz.width() * (targetH / origSz.height());
	}
	if( maxW > 0.0 && targetW > maxW ) {
		targetH = targetH * (maxW / targetW);
		targetW = maxW;
	}
	return QSizeF(qMax(1.0, targetW), qMax(1.0, targetH));
}

struct FootnoteEntry {
	int number = 0;
	QString text;
};

struct DivStyle {
	QString id;
	QStringList classes;
	bool hasAlign = false;
	Qt::Alignment align = Qt::AlignLeft;
	QColor color;
	QColor bgColor;
	QString fontFamily;
	qreal fontSizePt = 0.0;
	bool bold = false;
	bool italic = false;
	bool underline = false;
	bool strikeOut = false;
	qreal marginLeft = -1.0;
	QString widthSpec;
	QString heightSpec;
};

struct CssRule {
	QString selector;
	QString declarations;
};

void parseCssRules(const QString &cssText, QVector<CssRule> &outRules)
{
	//	/* ... */ コメントを除去
	QString cleaned;
	cleaned.reserve(cssText.size());
	for( qsizetype i = 0; i < cssText.size(); ) {
		if( i + 1 < cssText.size() && cssText[i] == QChar('/') && cssText[i + 1] == QChar('*') ) {
			const qsizetype endC = cssText.indexOf(QStringLiteral("*/"), i + 2);
			if( endC < 0 ) break;
			i = endC + 2;
		} else {
			cleaned.append(cssText[i++]);
		}
	}
	qsizetype p = 0;
	const qsizetype len = cleaned.size();
	while( p < len ) {
		const qsizetype openB = cleaned.indexOf(QChar('{'), p);
		if( openB < 0 ) break;
		const qsizetype closeB = cleaned.indexOf(QChar('}'), openB + 1);
		if( closeB < 0 ) break;
		const QString selGroup = cleaned.mid(p, openB - p).trimmed();
		const QString decls = cleaned.mid(openB + 1, closeB - (openB + 1)).trimmed();
		if( !selGroup.isEmpty() && !decls.isEmpty() ) {
			for( const QString &sel : selGroup.split(QChar(','), Qt::SkipEmptyParts) ) {
				const QString s = sel.trimmed();
				if( !s.isEmpty() )
					outRules.append({s, decls});
			}
		}
		p = closeB + 1;
	}
}

bool matchesCssSelector(const QString &selector, const QString &tagName, const QString &id, const QStringList &classes)
{
	const QString s = selector.trimmed();
	if( s.isEmpty() )
		return false;
	if( s == QStringLiteral("*") )
		return true;
	//	単純・複合セレクタ（tag, #id, .class, tag.class, tag#id, .c1.c2 等）を分解して全条件一致を判定
	QString reqTag;
	QString reqId;
	QStringList reqClasses;
	qsizetype p = 0;
	const qsizetype len = s.size();
	while( p < len ) {
		const QChar ch = s[p];
		if( ch == QChar('#') || ch == QChar('.') ) {
			++p;
			const qsizetype st = p;
			while( p < len && s[p] != QChar('#') && s[p] != QChar('.') && !s[p].isSpace() )
				++p;
			const QString tok = s.mid(st, p - st);
			if( tok.isEmpty() ) return false;
			if( ch == QChar('#') ) reqId = tok;
			else reqClasses.append(tok);
		} else if( ch.isSpace() ) {
			return false;	//	子孫結合子等は未対象
		} else {
			const qsizetype st = p;
			while( p < len && s[p] != QChar('#') && s[p] != QChar('.') && !s[p].isSpace() )
				++p;
			reqTag = s.mid(st, p - st).toLower();
		}
	}
	if( !reqTag.isEmpty() && reqTag != tagName.toLower() )
		return false;
	if( !reqId.isEmpty() && reqId != id )
		return false;
	for( const QString &rc : reqClasses ) {
		if( !classes.contains(rc) )
			return false;
	}
	return !reqTag.isEmpty() || !reqId.isEmpty() || !reqClasses.isEmpty();
}

void applyCssDeclarations(const QString &decls, DivStyle &ds, qreal basePt)
{
	for( const QString &decl : decls.split(QChar(';'), Qt::SkipEmptyParts) ) {
		const qsizetype colon = decl.indexOf(QChar(':'));
		if( colon < 0 ) continue;
		const QString prop = decl.left(colon).trimmed().toLower();
		const QString pval = decl.mid(colon + 1).trimmed();
		if( prop == QStringLiteral("text-align") ) {
			const QString a = pval.toLower();
			if( a == QStringLiteral("center") )      { ds.hasAlign = true; ds.align = Qt::AlignCenter; }
			else if( a == QStringLiteral("right") )  { ds.hasAlign = true; ds.align = Qt::AlignRight; }
			else if( a == QStringLiteral("left") )   { ds.hasAlign = true; ds.align = Qt::AlignLeft; }
		} else if( prop == QStringLiteral("color") ) {
			const QColor c = QColor::fromString(pval);
			if( c.isValid() ) ds.color = c;
		} else if( prop == QStringLiteral("background-color") || prop == QStringLiteral("background") ) {
			const QColor c = QColor::fromString(pval);
			if( c.isValid() ) ds.bgColor = c;
		} else if( prop == QStringLiteral("font-family") ) {
			for( const QString &part : pval.split(QChar(','), Qt::SkipEmptyParts) ) {
				QString fam = part.trimmed();
				if( (fam.startsWith(QChar('"')) && fam.endsWith(QChar('"')))
					|| (fam.startsWith(QChar('\'')) && fam.endsWith(QChar('\''))) )
					fam = fam.mid(1, fam.size() - 2).trimmed();
				if( fam.isEmpty() ) continue;
				if( ds.fontFamily.isEmpty() ) ds.fontFamily = fam;
				if( QFontDatabase::hasFamily(fam) ) { ds.fontFamily = fam; break; }
			}
		} else if( prop == QStringLiteral("font-size") ) {
			QString s = pval.toLower();
			bool ok = false;
			if( s.endsWith(QStringLiteral("pt")) ) {
				const qreal v = s.left(s.size() - 2).trimmed().toDouble(&ok);
				if( ok && v > 0.0 ) ds.fontSizePt = qBound(3.0, v, 144.0);
			} else if( s.endsWith(QStringLiteral("px")) ) {
				const qreal v = s.left(s.size() - 2).trimmed().toDouble(&ok);
				if( ok && v > 0.0 ) ds.fontSizePt = qBound(3.0, v * 72.0 / 96.0, 144.0);
			} else if( s.endsWith(QChar('%')) ) {
				const qreal v = s.left(s.size() - 1).trimmed().toDouble(&ok);
				if( ok && v > 0.0 ) ds.fontSizePt = qBound(3.0, basePt * v / 100.0, 144.0);
			} else if( s.endsWith(QStringLiteral("rem")) ) {
				const qreal v = s.left(s.size() - 3).trimmed().toDouble(&ok);
				if( ok && v > 0.0 ) ds.fontSizePt = qBound(3.0, basePt * v, 144.0);
			} else if( s.endsWith(QStringLiteral("em")) ) {
				const qreal v = s.left(s.size() - 2).trimmed().toDouble(&ok);
				if( ok && v > 0.0 ) ds.fontSizePt = qBound(3.0, basePt * v, 144.0);
			}
		} else if( prop == QStringLiteral("font-weight") ) {
			const QString w = pval.toLower();
			if( w == QStringLiteral("bold") || w.toInt() >= 600 ) ds.bold = true;
			else if( w == QStringLiteral("normal") ) ds.bold = false;
		} else if( prop == QStringLiteral("font-style") ) {
			const QString st = pval.toLower();
			if( st == QStringLiteral("italic") ) ds.italic = true;
			else if( st == QStringLiteral("normal") ) ds.italic = false;
		} else if( prop == QStringLiteral("text-decoration") ) {
			const QString td = pval.toLower();
			if( td.contains(QStringLiteral("none")) ) { ds.underline = false; ds.strikeOut = false; }
			if( td.contains(QStringLiteral("underline")) ) ds.underline = true;
			if( td.contains(QStringLiteral("line-through")) ) ds.strikeOut = true;
		} else if( prop == QStringLiteral("margin-left") || prop == QStringLiteral("padding-left") ) {
			QString s = pval.toLower();
			bool ok = false;
			if( s.endsWith(QStringLiteral("px")) ) s.chop(2);
			else if( s.endsWith(QStringLiteral("pt")) ) s.chop(2);
			const qreal v = s.trimmed().toDouble(&ok);
			if( ok && v >= 0.0 ) ds.marginLeft = qBound(0.0, v, 400.0);
		} else if( prop == QStringLiteral("width") ) {
			ds.widthSpec = pval;
		} else if( prop == QStringLiteral("height") ) {
			ds.heightSpec = pval;
		}
	}
}

void applyMatchingCssRules(const QVector<CssRule> *cssRules, const QString &tagName, const QString &id, const QStringList &classes, DivStyle &ds, qreal basePt)
{
	if( !cssRules || cssRules->isEmpty() )
		return;
	for( const CssRule &rule : *cssRules ) {
		if( matchesCssSelector(rule.selector, tagName, id, classes) )
			applyCssDeclarations(rule.declarations, ds, basePt);
	}
}

DivStyle parseDivAttributes(const QString &attrStr, qreal basePt, const QVector<CssRule> *cssRules = nullptr, const QString &tagName = QStringLiteral("div"))
{
	DivStyle ds;
	QString inlineStyle;
	const qsizetype len = attrStr.size();
	qsizetype p = 0;
	while( p < len ) {
		while( p < len && attrStr[p].isSpace() )
			++p;
		if( p >= len )
			break;
		const qsizetype kStart = p;
		while( p < len && !attrStr[p].isSpace() && attrStr[p] != QChar('=') )
			++p;
		const QString key = attrStr.mid(kStart, p - kStart).toLower();
		while( p < len && attrStr[p].isSpace() )
			++p;
		if( p < len && attrStr[p] == QChar('=') ) {
			++p;
			while( p < len && attrStr[p].isSpace() )
				++p;
			QString val;
			if( p < len && (attrStr[p] == QChar('"') || attrStr[p] == QChar('\'')) ) {
				const QChar q = attrStr[p++];
				const qsizetype vStart = p;
				while( p < len && attrStr[p] != q )
					++p;
				val = attrStr.mid(vStart, p - vStart);
				if( p < len && attrStr[p] == q )
					++p;
			} else {
				const qsizetype vStart = p;
				while( p < len && !attrStr[p].isSpace() )
					++p;
				val = attrStr.mid(vStart, p - vStart);
			}
			if( key == QStringLiteral("id") ) {
				ds.id = val.trimmed();
			} else if( key == QStringLiteral("class") ) {
				ds.classes = val.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
			} else if( key == QStringLiteral("align") ) {
				const QString a = val.trimmed().toLower();
				if( a == QStringLiteral("center") )      { ds.hasAlign = true; ds.align = Qt::AlignCenter; }
				else if( a == QStringLiteral("right") )  { ds.hasAlign = true; ds.align = Qt::AlignRight; }
				else if( a == QStringLiteral("left") )   { ds.hasAlign = true; ds.align = Qt::AlignLeft; }
			} else if( key == QStringLiteral("style") ) {
				inlineStyle = val;
			}
		}
	}
	//	まず <style> 内の該当 CSS ルールを適用し、その後インライン style="..." で上書きする
	applyMatchingCssRules(cssRules, tagName, ds.id, ds.classes, ds, basePt);
	if( !inlineStyle.isEmpty() )
		applyCssDeclarations(inlineStyle, ds, basePt);
	return ds;
}

DivStyle mergeDivStack(const QVector<DivStyle> &stack)
{
	DivStyle out;
	for( const DivStyle &d : stack ) {
		if( d.hasAlign ) { out.hasAlign = true; out.align = d.align; }
		if( d.color.isValid() ) out.color = d.color;
		if( d.bgColor.isValid() ) out.bgColor = d.bgColor;
		if( !d.fontFamily.isEmpty() ) out.fontFamily = d.fontFamily;
		if( d.fontSizePt > 0.0 ) out.fontSizePt = d.fontSizePt;
		if( d.bold ) out.bold = true;
		if( d.italic ) out.italic = true;
		if( d.underline ) out.underline = true;
		if( d.strikeOut ) out.strikeOut = true;
		if( d.marginLeft >= 0.0 ) out.marginLeft = (out.marginLeft >= 0.0 ? out.marginLeft : 0.0) + d.marginLeft;
	}
	return out;
}

void applyDivStyleToCharFormat(const DivStyle &ds, QTextCharFormat &cf)
{
	if( ds.color.isValid() ) cf.setForeground(ds.color);
	if( !ds.fontFamily.isEmpty() ) cf.setFontFamilies({ds.fontFamily});
	if( ds.fontSizePt > 0.0 ) cf.setFontPointSize(ds.fontSizePt);
	if( ds.bold ) cf.setFontWeight(QFont::Bold);
	if( ds.italic ) cf.setFontItalic(true);
	if( ds.underline ) cf.setFontUnderline(true);
	if( ds.strikeOut ) cf.setFontStrikeOut(true);
}

QFont codeBlockFont(qreal basePt)
{
	static const QStringList candidates = {
		QStringLiteral("BIZ UDGothic"),
		QStringLiteral("Consolas"),
		QStringLiteral("MS Gothic"),
	};
	for( const QString &name : candidates ) {
		if( QFontDatabase::hasFamily(name) ) {
			QFont f(name);
			f.setPointSizeF(basePt);
			f.setStyleHint(QFont::Monospace);
			return f;
		}
	}
	QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
	f.setPointSizeF(basePt);
	return f;
}

bool isEscapablePunct(QChar ch)
{
	switch( ch.unicode() ) {
	case '\\': case '`': case '*': case '_': case '~':
	case '^': case '[': case ']': case '(': case ')':
	case '{': case '}': case '#': case '-': case '+': case '<': case '>':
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

//	インライン装飾（**太字** / *斜体* / ***太字斜体*** / ~~打消し~~ / `コード` / ![alt](src) / ^[脚注] / [text](url)）をパースして挿入
void insertInlineFormatted(
	QTextCursor &cursor,
	const QString &text,
	const QTextCharFormat &baseFmt,
	qreal basePt,
	qreal maxImgWidth,
	bool *outHasImages = nullptr,
	int srcBasePos = -1,
	QVector<MarkdownPreview::SyncSpan> *spans = nullptr,
	int depth = 0,
	QVector<FootnoteEntry> *footnotes = nullptr,
	int *footnoteCounter = nullptr,
	const QVector<CssRule> *cssRules = nullptr)
{
	if( depth >= kMaxInlineDepth ) {
		if( !text.isEmpty() ) {
			const int prvPos = cursor.position();
			cursor.insertText(text, baseFmt);
			if( spans && srcBasePos >= 0 )
				spans->push_back({srcBasePos, prvPos, static_cast<int>(text.size()), depth});
		}
		return;
	}
	const qsizetype len = text.size();
	QString plainBuf;
	int plainSrcStart = -1;
	auto flushPlain = [&]() {
		if( !plainBuf.isEmpty() ) {
			const int prvPos = cursor.position();
			cursor.insertText(plainBuf, baseFmt);
			if( spans && srcBasePos >= 0 && plainSrcStart >= 0 )
				spans->push_back({plainSrcStart, prvPos, static_cast<int>(plainBuf.size()), depth});
			plainBuf.clear();
			plainSrcStart = -1;
		}
	};

	qsizetype i = 0;
	bool prevWasSuper = false;
	while( i < len ) {
		const bool afterSuper = prevWasSuper;
		prevWasSuper = false;
		const QChar ch = text[i];

		//	バックスラッシュエスケープ（2文字→1文字なので境界でフラッシュして1:1対応を維持）
		if( ch == QChar('\\') && i + 1 < len && isEscapablePunct(text[i + 1]) ) {
			flushPlain();
			const int prvPos = cursor.position();
			cursor.insertText(QString(text[i + 1]), baseFmt);
			if( spans && srcBasePos >= 0 )
				spans->push_back({srcBasePos + static_cast<int>(i + 1), prvPos, 1, depth});
			i += 2;
			continue;
		}

		//	HTML 文字実体参照（&nbsp; / &amp; / &lt; / &gt; / &quot; / &apos;）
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
				flushPlain();
				const int prvPos = cursor.position();
				cursor.insertText(QString(entChar), baseFmt);
				if( spans && srcBasePos >= 0 ) {
					spans->push_back({srcBasePos + static_cast<int>(i), prvPos, 0, depth});
					spans->push_back({srcBasePos + static_cast<int>(i + entLen), prvPos + 1, 0, depth});
				}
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
				qsizetype codeStart = i + tickCount;
				QString code = text.mid(codeStart, closePos - codeStart);
				if( code.size() >= 2 && code.front() == QChar(' ') && code.back() == QChar(' ') && !code.trimmed().isEmpty() ) {
					code = code.mid(1, code.size() - 2);
					++codeStart;
				}
				QTextCharFormat cf = baseFmt;
				const qreal pt = (baseFmt.fontPointSize() > 0.0) ? baseFmt.fontPointSize() : basePt;
				cf.setFont(codeBlockFont(pt));
				cf.setBackground(QColor(0xEA, 0xEC, 0xEF));
				const int prvPos = cursor.position();
				cursor.insertText(code, cf);
				if( spans && srcBasePos >= 0 )
					spans->push_back({srcBasePos + static_cast<int>(codeStart), prvPos, static_cast<int>(code.size()), depth + 1});
				i = closePos + tickCount;
				continue;
			}
			if( plainBuf.isEmpty() )
				plainSrcStart = (srcBasePos >= 0) ? (srcBasePos + static_cast<int>(i)) : -1;
			plainBuf.append(text.mid(i, tickCount));
			i += tickCount;
			continue;
		}

		//	画像（![alt](src)）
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
					QString widthSpec, heightSpec;
					qsizetype nextIdx = closeParen + 1;
					//	![alt](src) 直後の {width=... height=...} 属性ブロック（px / pt / % / 単位なし）をパース
					qsizetype braceStart = nextIdx;
					while( braceStart < len && (text[braceStart] == QChar(' ') || text[braceStart] == QChar('\t')) )
						++braceStart;
					if( braceStart < len && text[braceStart] == QChar('{') ) {
						const qsizetype closeBrace = text.indexOf(QChar('}'), braceStart + 1);
						if( closeBrace > braceStart + 1 ) {
							QString candW, candH;
							qsizetype p = braceStart + 1;
							while( p < closeBrace ) {
								while( p < closeBrace && text[p].isSpace() )
									++p;
								if( p >= closeBrace )
									break;
								const qsizetype kStart = p;
								while( p < closeBrace && !text[p].isSpace() && text[p] != QChar('=') )
									++p;
								const QString key = text.mid(kStart, p - kStart).toLower();
								while( p < closeBrace && text[p].isSpace() )
									++p;
								if( p < closeBrace && text[p] == QChar('=') ) {
									++p;
									while( p < closeBrace && text[p].isSpace() )
										++p;
									QString val;
									if( p < closeBrace && (text[p] == QChar('"') || text[p] == QChar('\'')) ) {
										const QChar q = text[p++];
										const qsizetype vStart = p;
										while( p < closeBrace && text[p] != q )
											++p;
										val = text.mid(vStart, p - vStart);
										if( p < closeBrace && text[p] == q )
											++p;
									} else {
										const qsizetype vStart = p;
										while( p < closeBrace && !text[p].isSpace() )
											++p;
										val = text.mid(vStart, p - vStart);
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
					QTextDocument *doc = cursor.document();
					QUrl url(src);
					if( url.isRelative() && doc && doc->baseUrl().isValid() )
						url = doc->baseUrl().resolved(url);
					const QString localPath = url.isLocalFile() ? url.toLocalFile() : src;
					QImage img(localPath);
					const int prvPos = cursor.position();
					if( !img.isNull() && doc ) {
						const QUrl resUrl = QUrl::fromLocalFile(QFileInfo(localPath).absoluteFilePath());
						doc->addResource(QTextDocument::ImageResource, resUrl, img);
						QTextImageFormat imgFmt;
						imgFmt.setName(resUrl.toString());
						if( !widthSpec.isEmpty() )
							imgFmt.setProperty(kPropImgWidthSpec, widthSpec);
						if( !heightSpec.isEmpty() )
							imgFmt.setProperty(kPropImgHeightSpec, heightSpec);
						const QSizeF targetSz = computeImageTargetSize(img.deviceIndependentSize(), maxImgWidth, widthSpec, heightSpec);
						imgFmt.setWidth(targetSz.width());
						imgFmt.setHeight(targetSz.height());
						cursor.insertImage(imgFmt);
						if( outHasImages )
							*outHasImages = true;
						if( spans && srcBasePos >= 0 ) {
							spans->push_back({srcBasePos + static_cast<int>(i), prvPos, 0});
							spans->push_back({srcBasePos + static_cast<int>(nextIdx), cursor.position(), 0});
						}
					} else {
						QTextCharFormat cf = baseFmt;
						cf.setForeground(QColor(0x88, 0x88, 0x88));
						cursor.insertText(alt.isEmpty() ? src : QStringLiteral("[%1]").arg(alt), cf);
						if( spans && srcBasePos >= 0 ) {
							spans->push_back({srcBasePos + static_cast<int>(i), prvPos, 0});
							spans->push_back({srcBasePos + static_cast<int>(nextIdx), cursor.position(), 0});
						}
					}
					i = nextIdx;
					continue;
				}
			}
		}

		//	インライン脚注（^[脚注テキスト]）※リンク・上付きより優先評価、中身空・ネスト時は無視
		if( ch == QChar('^') && i + 1 < len && text[i + 1] == QChar('[') ) {
			int bdepth = 1;
			qsizetype closeBracket = -1;
			for( qsizetype pos = i + 2; pos < len; ++pos ) {
				if( text[pos] == QChar('\\') && pos + 1 < len ) { ++pos; continue; }
				if( text[pos] == QChar('`') ) {
					qsizetype ticks = 0;
					while( pos + ticks < len && text[pos + ticks] == QChar('`') )
						++ticks;
					qsizetype closeTick = -1;
					for( qsizetype q = pos + ticks; q < len; ) {
						if( text[q] == QChar('`') ) {
							qsizetype run = 0;
							while( q + run < len && text[q + run] == QChar('`') )
								++run;
							if( run == ticks ) {
								closeTick = q;
								break;
							}
							q += run;
						} else {
							++q;
						}
					}
					if( closeTick >= 0 ) {
						pos = closeTick + ticks - 1;
						continue;
					}
					pos += ticks - 1;
					continue;
				}
				if( text[pos] == QChar('[') ) ++bdepth;
				else if( text[pos] == QChar(']') ) {
					if( --bdepth == 0 ) { closeBracket = pos; break; }
				}
			}
			if( footnotes && closeBracket > i + 2 ) {
				flushPlain();
				const QString fnText = text.mid(i + 2, closeBracket - (i + 2));
				const int num = footnoteCounter ? ++(*footnoteCounter) : static_cast<int>(footnotes->size() + 1);
				footnotes->append({num, fnText});
				QTextCharFormat cf = baseFmt;
				cf.setVerticalAlignment(QTextCharFormat::AlignSuperScript);
				cf.setProperty(kPropFootnoteNumber, num);
				cf.setProperty(kPropFootnoteText, fnText);
				const int prvStart = cursor.position();
				cursor.insertText(QStringLiteral("*%1").arg(num), cf);
				if( spans && srcBasePos >= 0 ) {
					spans->push_back({srcBasePos + static_cast<int>(i), prvStart, 0, depth});
					spans->push_back({srcBasePos + static_cast<int>(closeBracket + 1), cursor.position(), 0, depth});
				}
				i = closeBracket + 1;
				continue;
			}
		}

		//	リンク（[label](url)）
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
					const QString label = text.mid(i + 1, closeBracket - (i + 1));
					const QString url = text.mid(closeBracket + 2, closeParen - (closeBracket + 2)).trimmed();
					QTextCharFormat cf = baseFmt;
					cf.setAnchor(true);
					cf.setAnchorHref(url);
					cf.setForeground(QColor(0x00, 0x55, 0xCC));
					cf.setFontUnderline(true);
					const int subSrcBase = (srcBasePos >= 0)
						? (srcBasePos + static_cast<int>(label.isEmpty() ? (closeBracket + 2) : (i + 1)))
						: -1;
					insertInlineFormatted(cursor, label.isEmpty() ? url : label, cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter, cssRules);
					i = closeParen + 1;
					continue;
				}
			}
			//	Pandoc ブラケットスパン（[text]{style="..." .class #id}）
			if( closeBracket >= 0 && closeBracket + 1 < len && text[closeBracket + 1] == QChar('{') ) {
				qsizetype closeBrace = -1;
				QChar inQuote = QChar();
				for( qsizetype pos = closeBracket + 2; pos < len; ++pos ) {
					const QChar qc = text[pos];
					if( !inQuote.isNull() ) {
						if( qc == QChar('\\') && pos + 1 < len ) { ++pos; continue; }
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
					DivStyle ds;
					QString inlineStyle;
					bool hasValidAttr = false;
					qsizetype p = 0;
					const qsizetype alen = attrStr.size();
					while( p < alen ) {
						while( p < alen && attrStr[p].isSpace() )
							++p;
						if( p >= alen )
							break;
						if( attrStr[p] == QChar('#') || attrStr[p] == QChar('.') ) {
							const QChar prefix = attrStr[p++];
							const qsizetype tStart = p;
							while( p < alen && !attrStr[p].isSpace() )
								++p;
							const QString tok = attrStr.mid(tStart, p - tStart);
							if( !tok.isEmpty() ) {
								if( prefix == QChar('#') ) ds.id = tok;
								else ds.classes.append(tok);
								hasValidAttr = true;
							}
							continue;
						}
						const qsizetype kStart = p;
						while( p < alen && !attrStr[p].isSpace() && attrStr[p] != QChar('=') )
							++p;
						const QString key = attrStr.mid(kStart, p - kStart).toLower();
						while( p < alen && attrStr[p].isSpace() )
							++p;
						if( p < alen && attrStr[p] == QChar('=') ) {
							++p;
							while( p < alen && attrStr[p].isSpace() )
								++p;
							QString val;
							if( p < alen && (attrStr[p] == QChar('"') || attrStr[p] == QChar('\'')) ) {
								const QChar q = attrStr[p++];
								const qsizetype vStart = p;
								while( p < alen && attrStr[p] != q )
									++p;
								val = attrStr.mid(vStart, p - vStart);
								if( p < alen && attrStr[p] == q )
									++p;
							} else {
								const qsizetype vStart = p;
								while( p < alen && !attrStr[p].isSpace() )
									++p;
								val = attrStr.mid(vStart, p - vStart);
							}
							if( key == QStringLiteral("style") ) {
								inlineStyle = val;
								hasValidAttr = true;
							} else if( key == QStringLiteral("id") ) {
								ds.id = val.trimmed();
								hasValidAttr = true;
							} else if( key == QStringLiteral("class") ) {
								ds.classes.append(val.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts));
								hasValidAttr = true;
							}
						}
					}
					if( hasValidAttr ) {
						flushPlain();
						const qreal curPt = (baseFmt.fontPointSize() > 0.0) ? baseFmt.fontPointSize() : basePt;
						applyMatchingCssRules(cssRules, QStringLiteral("span"), ds.id, ds.classes, ds, curPt);
						if( !inlineStyle.isEmpty() )
							applyCssDeclarations(inlineStyle, ds, curPt);
						QTextCharFormat cf = baseFmt;
						applyDivStyleToCharFormat(ds, cf);
						if( ds.bgColor.isValid() )
							cf.setBackground(ds.bgColor);
						const int subSrcBase = (srcBasePos >= 0) ? (srcBasePos + static_cast<int>(i + 1)) : -1;
						insertInlineFormatted(cursor, text.mid(i + 1, closeBracket - (i + 1)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter, cssRules);
						i = closeBrace + 1;
						continue;
					}
				}
			}
		}

		//	太字＋斜体（***...***）
		if( ch == QChar('*') && i + 3 < len && text[i + 1] == QChar('*') && text[i + 2] == QChar('*') && text[i + 3] != QChar(' ') ) {
			const qsizetype closePos = findClosingDelim(text, i + 3, QStringLiteral("***"));
			if( closePos > i + 3 ) {
				flushPlain();
				QTextCharFormat cf = baseFmt;
				cf.setFontWeight(QFont::Bold);
				cf.setFontItalic(true);
				const int subSrcBase = (srcBasePos >= 0) ? (srcBasePos + static_cast<int>(i + 3)) : -1;
				insertInlineFormatted(cursor, text.mid(i + 3, closePos - (i + 3)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter);
				i = closePos + 3;
				continue;
			}
		}

		//	太字（**...**）
		if( ch == QChar('*') && i + 2 < len && text[i + 1] == QChar('*') && text[i + 2] != QChar(' ') ) {
			const qsizetype closePos = findClosingDelim(text, i + 2, QStringLiteral("**"));
			if( closePos > i + 2 ) {
				flushPlain();
				QTextCharFormat cf = baseFmt;
				cf.setFontWeight(QFont::Bold);
				const int subSrcBase = (srcBasePos >= 0) ? (srcBasePos + static_cast<int>(i + 2)) : -1;
				insertInlineFormatted(cursor, text.mid(i + 2, closePos - (i + 2)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter);
				i = closePos + 2;
				continue;
			}
		}

		//	打ち消し線（~~...~~）
		if( ch == QChar('~') && i + 2 < len && text[i + 1] == QChar('~') && text[i + 2] != QChar(' ') ) {
			const qsizetype closePos = findClosingDelim(text, i + 2, QStringLiteral("~~"));
			if( closePos > i + 2 ) {
				flushPlain();
				QTextCharFormat cf = baseFmt;
				cf.setFontStrikeOut(true);
				const int subSrcBase = (srcBasePos >= 0) ? (srcBasePos + static_cast<int>(i + 2)) : -1;
				insertInlineFormatted(cursor, text.mid(i + 2, closePos - (i + 2)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter);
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
						++pos;	//	内部の "**" をスキップ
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
				QTextCharFormat cf = baseFmt;
				cf.setFontItalic(true);
				const int subSrcBase = (srcBasePos >= 0) ? (srcBasePos + static_cast<int>(i + 1)) : -1;
				insertInlineFormatted(cursor, text.mid(i + 1, closePos - (i + 1)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter);
				i = closePos + 1;
				continue;
			}
		}

		//	上付き文字（^{...} / ^[+-]?[0-9]+）※連続上付き禁止・行頭/空白/[ 直後の数値上付きは無効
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
					QTextCharFormat cf = baseFmt;
					cf.setVerticalAlignment(QTextCharFormat::AlignSuperScript);
					const int subSrcBase = (srcBasePos >= 0) ? (srcBasePos + static_cast<int>(i + 2)) : -1;
					insertInlineFormatted(cursor, text.mid(i + 2, closeBrace - (i + 2)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter);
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
					QTextCharFormat cf = baseFmt;
					cf.setVerticalAlignment(QTextCharFormat::AlignSuperScript);
					const int prvPos = cursor.position();
					const QString numStr = text.mid(i + 1, numEnd - (i + 1));
					cursor.insertText(numStr, cf);
					if( spans && srcBasePos >= 0 )
						spans->push_back({srcBasePos + static_cast<int>(i + 1), prvPos, static_cast<int>(numStr.size()), depth + 1});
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
				QTextCharFormat cf = baseFmt;
				cf.setVerticalAlignment(QTextCharFormat::AlignSubScript);
				const int subSrcBase = (srcBasePos >= 0) ? (srcBasePos + static_cast<int>(i + 2)) : -1;
				insertInlineFormatted(cursor, text.mid(i + 2, closeBrace - (i + 2)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter);
				i = closeBrace + 1;
				continue;
			}
		}

		//	HTML 上付き・下付きタグ（<sup>text</sup> / <sub>text</sub>、大文字小文字不問）および改行タグ（<br> / <br/> / <br />）
		if( ch == QChar('<') && i + 4 <= len ) {
			const QStringView rest = QStringView(text).mid(i);
			if( rest.startsWith(u"<br", Qt::CaseInsensitive) ) {
				qsizetype p = i + 3;
				while( p < len && (text[p] == QChar(' ') || text[p] == QChar('\t')) )
					++p;
				if( p < len && text[p] == QChar('/') ) {
					++p;
					while( p < len && (text[p] == QChar(' ') || text[p] == QChar('\t')) )
						++p;
				}
				if( p < len && text[p] == QChar('>') ) {
					flushPlain();
					const int prvStart = cursor.position();
					cursor.insertText(QString(QChar::LineSeparator), baseFmt);
					if( spans && srcBasePos >= 0 ) {
						spans->push_back({srcBasePos + static_cast<int>(i), prvStart, 0, depth});
						spans->push_back({srcBasePos + static_cast<int>(p + 1), cursor.position(), 0, depth});
					}
					i = p + 1;
					continue;
				}
			}
			//	HTML 画像タグ（<img src="..." width="..." height="..." alt="...">）
			if( i + 5 <= len && rest.startsWith(u"<img", Qt::CaseInsensitive)
				&& (text[i + 4] == QChar(' ') || text[i + 4] == QChar('\t')) )
			{
				qsizetype closeGt = -1;
				QChar inQuote = QChar();
				for( qsizetype p = i + 4; p < len; ++p ) {
					const QChar qc = text[p];
					if( !inQuote.isNull() ) {
						if( qc == inQuote )
							inQuote = QChar();
					} else if( qc == QChar('"') || qc == QChar('\'') ) {
						inQuote = qc;
					} else if( qc == QChar('>') ) {
						closeGt = p;
						break;
					}
				}
				if( closeGt > i + 4 ) {
					QString src, alt, widthSpec, heightSpec, imgId, imgClass;
					qsizetype p = i + 4;
					while( p < closeGt ) {
						while( p < closeGt && (text[p].isSpace() || text[p] == QChar('/')) )
							++p;
						if( p >= closeGt )
							break;
						//	src= 省略＋引用符付き（例: <img "screen.png"> / <img 'screen.png'>）
						if( text[p] == QChar('"') || text[p] == QChar('\'') ) {
							const QChar q = text[p++];
							const qsizetype vStart = p;
							while( p < closeGt && text[p] != q )
								++p;
							const QString val = text.mid(vStart, p - vStart).trimmed();
							if( p < closeGt && text[p] == q )
								++p;
							if( src.isEmpty() && !val.isEmpty() )
								src = val;
							continue;
						}
						const qsizetype kStart = p;
						while( p < closeGt && !text[p].isSpace() && text[p] != QChar('=') )
							++p;
						QString rawTok = text.mid(kStart, p - kStart);
						if( p >= closeGt && rawTok.endsWith(QChar('/')) )
							rawTok.chop(1);
						const QString key = rawTok.toLower();
						while( p < closeGt && text[p].isSpace() )
							++p;
						if( p < closeGt && text[p] == QChar('=') ) {
							++p;
							while( p < closeGt && text[p].isSpace() )
								++p;
							QString val;
							if( p < closeGt && (text[p] == QChar('"') || text[p] == QChar('\'')) ) {
								const QChar q = text[p++];
								const qsizetype vStart = p;
								while( p < closeGt && text[p] != q )
									++p;
								val = text.mid(vStart, p - vStart);
								if( p < closeGt && text[p] == q )
									++p;
							} else {
								const qsizetype vStart = p;
								while( p < closeGt && !text[p].isSpace() )
									++p;
								val = text.mid(vStart, p - vStart);
								if( p >= closeGt && val.endsWith(QChar('/')) )
									val.chop(1);
							}
							if( key == QStringLiteral("src") ) src = val.trimmed();
							else if( key == QStringLiteral("alt") ) alt = val;
							else if( key == QStringLiteral("width") ) widthSpec = val.trimmed();
							else if( key == QStringLiteral("height") ) heightSpec = val.trimmed();
							else if( key == QStringLiteral("id") ) imgId = val.trimmed();
							else if( key == QStringLiteral("class") ) imgClass = val.trimmed();
						} else if( src.isEmpty() && !rawTok.isEmpty() ) {
							//	src=・"" ともに省略（例: <img screen.png width=50%>）
							src = rawTok;
						}
					}
					if( cssRules && !cssRules->isEmpty() ) {
						DivStyle imgCss;
						const QStringList clsList = imgClass.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
						applyMatchingCssRules(cssRules, QStringLiteral("img"), imgId, clsList, imgCss, basePt);
						if( widthSpec.isEmpty() && !imgCss.widthSpec.isEmpty() )
							widthSpec = imgCss.widthSpec;
						if( heightSpec.isEmpty() && !imgCss.heightSpec.isEmpty() )
							heightSpec = imgCss.heightSpec;
					}
					if( !src.isEmpty() ) {
						flushPlain();
						QTextDocument *doc = cursor.document();
						QUrl url(src);
						if( url.isRelative() && doc && doc->baseUrl().isValid() )
							url = doc->baseUrl().resolved(url);
						const QString localPath = url.isLocalFile() ? url.toLocalFile() : src;
						QImage img(localPath);
						const int prvPos = cursor.position();
						if( !img.isNull() && doc ) {
							const QUrl resUrl = QUrl::fromLocalFile(QFileInfo(localPath).absoluteFilePath());
							doc->addResource(QTextDocument::ImageResource, resUrl, img);
							QTextImageFormat imgFmt;
							imgFmt.setName(resUrl.toString());
							if( !widthSpec.isEmpty() )
								imgFmt.setProperty(kPropImgWidthSpec, widthSpec);
							if( !heightSpec.isEmpty() )
								imgFmt.setProperty(kPropImgHeightSpec, heightSpec);
							const QSizeF dipSz = img.deviceIndependentSize();
							const QSizeF targetSz = computeImageTargetSize(dipSz, maxImgWidth, widthSpec, heightSpec);
							imgFmt.setWidth(targetSz.width());
							imgFmt.setHeight(targetSz.height());
							cursor.insertImage(imgFmt);
							if( outHasImages )
								*outHasImages = true;
							if( spans && srcBasePos >= 0 ) {
								spans->push_back({srcBasePos + static_cast<int>(i), prvPos, 0, depth});
								spans->push_back({srcBasePos + static_cast<int>(closeGt + 1), cursor.position(), 0, depth});
							}
						} else {
							QTextCharFormat cf = baseFmt;
							cf.setForeground(QColor(0x88, 0x88, 0x88));
							cursor.insertText(alt.isEmpty() ? src : QStringLiteral("[%1]").arg(alt), cf);
							if( spans && srcBasePos >= 0 ) {
								spans->push_back({srcBasePos + static_cast<int>(i), prvPos, 0, depth});
								spans->push_back({srcBasePos + static_cast<int>(closeGt + 1), cursor.position(), 0, depth});
							}
						}
						i = closeGt + 1;
						continue;
					}
				}
			}
			const bool isSup = i + 5 <= len && rest.startsWith(u"<sup>", Qt::CaseInsensitive);
			const bool isSub = !isSup && i + 5 <= len && rest.startsWith(u"<sub>", Qt::CaseInsensitive);
			if( isSup || isSub ) {
				const QStringView closeTag = isSup ? u"</sup>" : u"</sub>";
				const qsizetype closeIdx = text.indexOf(closeTag, i + 5, Qt::CaseInsensitive);
				if( closeIdx > i + 5 ) {
					flushPlain();
					QTextCharFormat cf = baseFmt;
					cf.setVerticalAlignment(isSup ? QTextCharFormat::AlignSuperScript : QTextCharFormat::AlignSubScript);
					const int subSrcBase = (srcBasePos >= 0) ? (srcBasePos + static_cast<int>(i + 5)) : -1;
					insertInlineFormatted(cursor, text.mid(i + 5, closeIdx - (i + 5)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter);
					i = closeIdx + closeTag.size();
					continue;
				}
			}
			//	HTML フォントタグ（<font size="..." face="..." color="...">text</font>）
			if( i + 6 <= len && rest.startsWith(u"<font", Qt::CaseInsensitive)
				&& (text[i + 5] == QChar(' ') || text[i + 5] == QChar('\t') || text[i + 5] == QChar('>')) )
			{
				qsizetype openGt = -1;
				QChar inQuote = QChar();
				for( qsizetype p = i + 5; p < len; ++p ) {
					const QChar qc = text[p];
					if( !inQuote.isNull() ) {
						if( qc == inQuote ) inQuote = QChar();
					} else if( qc == QChar('"') || qc == QChar('\'') ) {
						inQuote = qc;
					} else if( qc == QChar('>') ) {
						openGt = p;
						break;
					}
				}
				if( openGt >= i + 5 ) {
					//	ネストを考慮して対応する </font> を探索
					int fdepth = 1;
					qsizetype closeIdx = -1;
					for( qsizetype p = openGt + 1; p < len; ++p ) {
						if( text[p] != QChar('<') )
							continue;
						const QStringView sub = QStringView(text).mid(p);
						if( sub.startsWith(u"<font", Qt::CaseInsensitive)
							&& p + 5 < len && (text[p + 5] == QChar(' ') || text[p + 5] == QChar('\t') || text[p + 5] == QChar('>')) )
						{
							++fdepth;
							p += 4;
						} else if( sub.startsWith(u"</font>", Qt::CaseInsensitive) ) {
							if( --fdepth == 0 ) {
								closeIdx = p;
								break;
							}
							p += 6;
						}
					}
					if( closeIdx > openGt ) {
						QString sizeSpec, faceSpec, colorSpec, fontId, fontClass, fontInlineStyle;
						qsizetype p = i + 5;
						while( p < openGt ) {
							while( p < openGt && text[p].isSpace() )
								++p;
							if( p >= openGt )
								break;
							const qsizetype kStart = p;
							while( p < openGt && !text[p].isSpace() && text[p] != QChar('=') )
								++p;
							const QString key = text.mid(kStart, p - kStart).toLower();
							while( p < openGt && text[p].isSpace() )
								++p;
							if( p < openGt && text[p] == QChar('=') ) {
								++p;
								while( p < openGt && text[p].isSpace() )
									++p;
								QString val;
								if( p < openGt && (text[p] == QChar('"') || text[p] == QChar('\'')) ) {
									const QChar q = text[p++];
									const qsizetype vStart = p;
									while( p < openGt && text[p] != q )
										++p;
									val = text.mid(vStart, p - vStart);
									if( p < openGt && text[p] == q )
										++p;
								} else {
									const qsizetype vStart = p;
									while( p < openGt && !text[p].isSpace() )
										++p;
									val = text.mid(vStart, p - vStart);
								}
								if( key == QStringLiteral("size") ) sizeSpec = val.trimmed();
								else if( key == QStringLiteral("face") ) faceSpec = val.trimmed();
								else if( key == QStringLiteral("color") ) colorSpec = val.trimmed();
								else if( key == QStringLiteral("id") ) fontId = val.trimmed();
								else if( key == QStringLiteral("class") ) fontClass = val.trimmed();
								else if( key == QStringLiteral("style") ) fontInlineStyle = val.trimmed();
							}
						}
						flushPlain();
						QTextCharFormat cf = baseFmt;
						if( (cssRules && !cssRules->isEmpty()) || !fontInlineStyle.isEmpty() ) {
							DivStyle fds;
							const QStringList clsList = fontClass.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
							applyMatchingCssRules(cssRules, QStringLiteral("font"), fontId, clsList, fds, basePt);
							if( !fontInlineStyle.isEmpty() )
								applyCssDeclarations(fontInlineStyle, fds, basePt);
							applyDivStyleToCharFormat(fds, cf);
							if( fds.bgColor.isValid() )
								cf.setBackground(fds.bgColor);
						}
						if( !colorSpec.isEmpty() ) {
							const QColor col = QColor::fromString(colorSpec);
							if( col.isValid() )
								cf.setForeground(col);
						}
						if( !faceSpec.isEmpty() ) {
							QString chosenFamily;
							for( const QString &part : faceSpec.split(QChar(','), Qt::SkipEmptyParts) ) {
								QString fam = part.trimmed();
								if( (fam.startsWith(QChar('"')) && fam.endsWith(QChar('"')))
									|| (fam.startsWith(QChar('\'')) && fam.endsWith(QChar('\''))) )
									fam = fam.mid(1, fam.size() - 2).trimmed();
								if( fam.isEmpty() )
									continue;
								if( chosenFamily.isEmpty() )
									chosenFamily = fam;
								if( QFontDatabase::hasFamily(fam) ) {
									chosenFamily = fam;
									break;
								}
							}
							if( !chosenFamily.isEmpty() )
								cf.setFontFamilies({chosenFamily});
						}
						if( !sizeSpec.isEmpty() ) {
							const qreal curPt = (baseFmt.fontPointSize() > 0.0) ? baseFmt.fontPointSize() : basePt;
							QString s = sizeSpec.toLower();
							qreal newPt = 0.0;
							if( s.endsWith(QStringLiteral("pt")) ) {
								bool ok = false;
								const qreal v = s.left(s.size() - 2).trimmed().toDouble(&ok);
								if( ok && v > 0.0 ) newPt = v;
							} else if( s.endsWith(QStringLiteral("px")) ) {
								bool ok = false;
								const qreal v = s.left(s.size() - 2).trimmed().toDouble(&ok);
								if( ok && v > 0.0 ) newPt = v * 72.0 / 96.0;
							} else if( s.endsWith(QChar('%')) ) {
								bool ok = false;
								const qreal v = s.left(s.size() - 1).trimmed().toDouble(&ok);
								if( ok && v > 0.0 ) newPt = curPt * v / 100.0;
							} else {
								static const qreal kHtmlFontScale[8] = { 1.0, 0.63, 0.82, 1.0, 1.18, 1.50, 2.00, 3.00 };
								bool ok = false;
								const int n = s.toInt(&ok);
								if( ok ) {
									const int lv = (s.startsWith(QChar('+')) || s.startsWith(QChar('-')))
										? qBound(1, 3 + n, 7)
										: qBound(1, n, 7);
									newPt = curPt * kHtmlFontScale[lv];
								}
							}
							if( newPt > 0.0 )
								cf.setFontPointSize(qBound(3.0, newPt, 144.0));
						}
						const int subSrcBase = (srcBasePos >= 0) ? (srcBasePos + static_cast<int>(openGt + 1)) : -1;
						insertInlineFormatted(cursor, text.mid(openGt + 1, closeIdx - (openGt + 1)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter);
						i = closeIdx + 7;	//	"</font>"
						continue;
					}
				}
			}
			//	行中（インライン）の <div>...</div>：HTML ブロック要素として前後を改行して描画
			if( i + 5 <= len && rest.startsWith(u"<div", Qt::CaseInsensitive)
				&& (text[i + 4] == QChar(' ') || text[i + 4] == QChar('\t') || text[i + 4] == QChar('>')) )
			{
				qsizetype openGt = -1;
				QChar inQuote = QChar();
				for( qsizetype p = i + 4; p < len; ++p ) {
					const QChar qc = text[p];
					if( !inQuote.isNull() ) {
						if( qc == inQuote ) inQuote = QChar();
					} else if( qc == QChar('"') || qc == QChar('\'') ) {
						inQuote = qc;
					} else if( qc == QChar('>') ) {
						openGt = p;
						break;
					}
				}
				if( openGt >= i + 4 ) {
					int ddepth = 1;
					qsizetype closeIdx = -1;
					for( qsizetype p = openGt + 1; p < len; ++p ) {
						if( text[p] != QChar('<') ) continue;
						const QStringView sub = QStringView(text).mid(p);
						if( sub.startsWith(u"<div", Qt::CaseInsensitive)
							&& p + 4 < len && (text[p + 4] == QChar(' ') || text[p + 4] == QChar('\t') || text[p + 4] == QChar('>')) )
						{
							++ddepth;
							p += 3;
						} else if( sub.startsWith(u"</div>", Qt::CaseInsensitive) ) {
							if( --ddepth == 0 ) {
								closeIdx = p;
								break;
							}
							p += 5;
						}
					}
					if( closeIdx > openGt ) {
						flushPlain();
						if( i > 0 )
							cursor.insertText(QString(QChar::LineSeparator), baseFmt);
						const DivStyle ds = parseDivAttributes(text.mid(i + 4, openGt - (i + 4)), basePt, cssRules, QStringLiteral("div"));
						QTextCharFormat cf = baseFmt;
						applyDivStyleToCharFormat(ds, cf);
						if( ds.bgColor.isValid() )
							cf.setBackground(ds.bgColor);
						const int subSrcBase = (srcBasePos >= 0) ? (srcBasePos + static_cast<int>(openGt + 1)) : -1;
						insertInlineFormatted(cursor, text.mid(openGt + 1, closeIdx - (openGt + 1)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter, cssRules);
						const qsizetype afterClose = closeIdx + 6;	//	"</div>"
						if( afterClose < len )
							cursor.insertText(QString(QChar::LineSeparator), baseFmt);
						i = afterClose;
						continue;
					}
				}
			}
		}

		if( plainBuf.isEmpty() )
			plainSrcStart = (srcBasePos >= 0) ? (srcBasePos + static_cast<int>(i)) : -1;
		plainBuf.append(ch);
		++i;
	}
	flushPlain();
}

//	コードフェンス行（先頭 0〜3 個の空白 + "```"）を判定
bool isCodeFence(const QString &line)
{
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') )
		++i;
	return QStringView(line).mid(i).startsWith(u"```");
}

//	CSV フェンス開始行（先頭 0〜3 個の空白 + "```csv" [+ 任意オプション {header=N width=...}]、大文字小文字不問）を判定
bool isCsvFence(const QString &line, int *outHeaderRows = nullptr, QString *outWidthSpec = nullptr)
{
	if( outHeaderRows )
		*outHeaderRows = 1;
	if( outWidthSpec )
		outWidthSpec->clear();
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
		if( p >= blen )
			break;
		const qsizetype kStart = p;
		while( p < blen && !body[p].isSpace() && body[p] != QChar('=') && body[p] != QChar(',') && body[p] != QChar(';') )
			++p;
		const QString key = body.mid(kStart, p - kStart).toString().toLower();
		while( p < blen && body[p].isSpace() )
			++p;
		if( p < blen && body[p] == QChar('=') ) {
			++p;
			while( p < blen && body[p].isSpace() )
				++p;
			QString val;
			if( p < blen && (body[p] == QChar('"') || body[p] == QChar('\'')) ) {
				const QChar q = body[p++];
				const qsizetype vStart = p;
				while( p < blen && body[p] != q )
					++p;
				val = body.mid(vStart, p - vStart).toString();
				if( p < blen && body[p] == q )
					++p;
			} else {
				const qsizetype vStart = p;
				while( p < blen && !body[p].isSpace() && body[p] != QChar(',') && body[p] != QChar(';') )
					++p;
				val = body.mid(vStart, p - vStart).toString();
			}
			if( key == QStringLiteral("header") ) {
				bool ok = false;
				const int n = val.trimmed().toInt(&ok);
				if( ok && n >= 0 )
					headerRows = n;
			} else if( key == QStringLiteral("width") ) {
				widthSpec = val.trimmed();
			}
		}
	}
	if( outHeaderRows )
		*outHeaderRows = headerRows;
	if( outWidthSpec )
		*outWidthSpec = widthSpec;
	return true;
}

//	SVG フェンス開始行（先頭 0〜3 個の空白 + "```svg"、大文字小文字不問）を判定
bool isSvgFence(const QString &line)
{
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') )
		++i;
	const QStringView rest = QStringView(line).mid(i);
	if( !rest.startsWith(u"```") )
		return false;
	const QStringView lang = rest.mid(3).trimmed();
	return lang.compare(u"svg", Qt::CaseInsensitive) == 0;
}

//	Keisen フェンス開始行（先頭 0〜3 個の空白 + "```keisen" + 任意オプション、大文字小文字不問）を判定
bool isKeisenFence(const QString &line)
{
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') )
		++i;
	const QStringView rest = QStringView(line).mid(i);
	if( !rest.startsWith(u"```") )
		return false;
	const QStringView after = rest.mid(3);
	if( !after.startsWith(u"keisen", Qt::CaseInsensitive) )
		return false;
	const qsizetype kLen = 6;	//	"keisen"
	return after.size() == kLen || after[kLen].isSpace();
}

//	GFM テーブルの1行をセル配列に分解（\| はエスケープされたリテラル '|' として扱う）
bool parseGfmTableRow(const QString &line, QStringList &outCells, QVector<int> *outCellCols = nullptr, QVector<int> *outCellRawEnds = nullptr)
{
	outCells.clear();
	if( outCellCols ) outCellCols->clear();
	if( outCellRawEnds ) outCellRawEnds->clear();
	qsizetype leadWs = 0;
	while( leadWs < line.size() && line[leadWs].isSpace() )
		++leadWs;
	qsizetype end = line.size();
	while( end > leadWs && line[end - 1].isSpace() )
		--end;
	if( leadWs >= end )
		return false;

	bool hasUnescapedPipe = false;
	for( qsizetype i = leadWs; i < end; ++i ) {
		if( line[i] == QChar('\\') ) { ++i; continue; }
		if( line[i] == QChar('|') ) { hasUnescapedPipe = true; break; }
	}
	if( !hasUnescapedPipe )
		return false;

	qsizetype start = leadWs;
	if( start < end && line[start] == QChar('|') )
		++start;
	if( end > start && line[end - 1] == QChar('|') ) {
		qsizetype bs = 0;
		for( qsizetype k = end - 2; k >= start && line[k] == QChar('\\'); --k )
			++bs;
		if( (bs % 2) == 0 )
			--end;
	}

	QString cell;
	qsizetype cellRawStart = start;
	auto pushCell = [&](qsizetype rawEnd) {
		qsizetype trimmedStart = cellRawStart;
		while( trimmedStart < rawEnd && line[trimmedStart].isSpace() )
			++trimmedStart;
		outCells.append(cell.trimmed());
		if( outCellCols )
			outCellCols->append(static_cast<int>(trimmedStart));
		if( outCellRawEnds )
			outCellRawEnds->append(static_cast<int>(rawEnd));
		cell.clear();
	};

	for( qsizetype i = start; i < end; ++i ) {
		if( line[i] == QChar('\\') && i + 1 < end && line[i + 1] == QChar('|') ) {
			cell.append(QChar('|'));
			++i;
		} else if( line[i] == QChar('|') ) {
			pushCell(i);
			cellRawStart = i + 1;
		} else {
			cell.append(line[i]);
		}
	}
	pushCell(end);
	return !outCells.isEmpty();
}

//	GFM テーブルの区切り行（| --- | :---: | ---: |）を判定し、列ごとの配置を返す
bool parseGfmTableSeparator(const QString &line, QVector<Qt::Alignment> &outAligns)
{
	outAligns.clear();
	QStringList cells;
	if( !parseGfmTableRow(line, cells) )
		return false;
	for( const QString &c : cells ) {
		if( c.isEmpty() )
			return false;
		qsizetype s = 0;
		qsizetype e = c.size();
		const bool leftColon = (c[s] == QChar(':'));
		if( leftColon ) ++s;
		const bool rightColon = (e > s && c[e - 1] == QChar(':'));
		if( rightColon ) --e;
		if( e <= s )
			return false;
		for( qsizetype k = s; k < e; ++k ) {
			if( c[k] != QChar('-') )
				return false;
		}
		if( leftColon && rightColon )
			outAligns.append(Qt::AlignCenter);
		else if( rightColon )
			outAligns.append(Qt::AlignRight);
		else
			outAligns.append(Qt::AlignLeft);
	}
	return !outAligns.isEmpty();
}

//	RFC 4180 風 CSV 1行パース（ダブルクォート・"" エスケープ・複数行セル対応）。行が完了したら true
bool parseCsvLine(const QString &line, bool &inQuotes, QStringList &curFields, QString &curField, QVector<int> *curFieldCols = nullptr, int lineOffset = 0, QVector<int> *curFieldRawEnds = nullptr)
{
	if( !inQuotes ) {
		curFields.clear();
		curField.clear();
		if( curFieldCols ) curFieldCols->clear();
		if( curFieldRawEnds ) curFieldRawEnds->clear();
	}
	const qsizetype len = line.size();
	qsizetype fieldStartCol = lineOffset;
	bool recordedCol = false;
	auto recordStart = [&](qsizetype col) {
		if( !recordedCol ) {
			fieldStartCol = lineOffset + col;
			recordedCol = true;
		}
	};
	for( qsizetype i = 0; i < len; ++i ) {
		const QChar ch = line[i];
		if( inQuotes ) {
			if( ch == QChar('"') ) {
				if( i + 1 < len && line[i + 1] == QChar('"') ) {
					recordStart(i);
					curField.append(QChar('"'));
					++i;
				} else {
					inQuotes = false;
				}
			} else {
				recordStart(i);
				curField.append(ch);
			}
		} else {
			if( ch == QChar('"') && curField.trimmed().isEmpty() ) {
				curField.clear();
				inQuotes = true;
				fieldStartCol = lineOffset + i + 1;
				recordedCol = true;
			} else if( ch == QChar(',') ) {
				curFields.append(curField.trimmed());
				if( curFieldCols )
					curFieldCols->append(static_cast<int>(recordedCol ? fieldStartCol : (lineOffset + i)));
				if( curFieldRawEnds )
					curFieldRawEnds->append(static_cast<int>(lineOffset + i));
				curField.clear();
				fieldStartCol = lineOffset + i + 1;
				recordedCol = false;
			} else {
				if( !ch.isSpace() )
					recordStart(i);
				curField.append(ch);
			}
		}
	}
	if( inQuotes ) {
		curField.append(QChar('\n'));
		return false;
	}
	curFields.append(curField.trimmed());
	if( curFieldCols )
		curFieldCols->append(static_cast<int>(recordedCol ? fieldStartCol : (lineOffset + len)));
	if( curFieldRawEnds )
		curFieldRawEnds->append(static_cast<int>(lineOffset + len));
	return true;
}
//	見出し行（先頭 0〜3 個の空白 + #〜###### + 空白または行末）を判定し、レベル [1..6] と見出し本文を返す
int parseHeading(const QString &line, QString &outText)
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

//	チェックボックス行（[空白]* (-|*|+ ) \[[ xX]\]  テキスト）を判定し、インデント階層・チェック状態・本文を返す
bool parseCheckbox(const QString &line, int &outIndent, bool &outChecked, QString &outText)
{
	qsizetype i = 0;
	int spaces = 0;
	while( i < line.size() ) {
		if( line[i] == QChar(' ') ) {
			++spaces;
			++i;
		} else if( line[i] == QChar('\t') ) {
			spaces += 2;
			++i;
		} else {
			break;
		}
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

//	箇条書きリスト行（[空白]* (-|*|+ ) テキスト）を判定し、インデント階層 [0..] と本文を返す
bool parseList(const QString &line, int &outIndent, QString &outText)
{
	qsizetype i = 0;
	int spaces = 0;
	while( i < line.size() ) {
		if( line[i] == QChar(' ') ) {
			++spaces;
			++i;
		} else if( line[i] == QChar('\t') ) {
			spaces += 2;
			++i;
		} else {
			break;
		}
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

//	番号付きリスト行（[空白]* [0-9]+ ". " テキスト）を判定し、インデント階層・開始番号・本文を返す
bool parseNumList(const QString &line, int &outIndent, int &outNum, QString &outText)
{
	qsizetype i = 0;
	int spaces = 0;
	while( i < line.size() ) {
		if( line[i] == QChar(' ') ) {
			++spaces;
			++i;
		} else if( line[i] == QChar('\t') ) {
			spaces += 2;
			++i;
		} else {
			break;
		}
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

//	引用行（"> " または単独の ">"）を判定し、引用本文を返す
bool parseQuote(const QString &line, QString &outText)
{
	if( line.startsWith(QStringLiteral("> ")) ) {
		outText = line.mid(2);
		return true;
	}
	if( line == QStringLiteral(">") ) {
		outText.clear();
		return true;
	}
	return false;
}

//	行頭インデント幅を計測（半角スペース=1、タブ=2）
int measureIndent(const QString &line)
{
	int spaces = 0;
	for( qsizetype i = 0; i < line.size(); ++i ) {
		if( line[i] == QChar(' ') )
			++spaces;
		else if( line[i] == QChar('\t') )
			spaces += 2;
		else
			break;
	}
	return spaces;
}

//	行頭から最大 maxIndent 幅分の空白・タブを除去し、除去した文字数を返す
QString stripIndentWidth(const QString &line, int maxIndent, int *outStrippedChars = nullptr)
{
	int acc = 0;
	qsizetype i = 0;
	while( i < line.size() && acc < maxIndent ) {
		if( line[i] == QChar(' ') ) {
			++acc;
			++i;
		} else if( line[i] == QChar('\t') ) {
			acc += 2;
			++i;
		} else {
			break;
		}
	}
	if( outStrippedChars ) *outStrippedChars = static_cast<int>(i);
	return line.mid(i);
}

struct BoxOptions {
	bool horizontal = false;
	bool arrow = false;
	bool rounded = false;
	Qt::Alignment align = Qt::AlignLeft;
};

//	枠ブロック行（[空白]* "[オプション...] テキスト" または単独の "[オプション...]"）を判定
//	オプションは空白区切り: > (横並び), -> (矢印付き横並び), round (角丸), left, center, right
bool parseBoxLine(const QString &line, int &outIndent, BoxOptions &outOpt, QString &outText, int *outTextCol = nullptr)
{
	qsizetype i = 0;
	int spaces = 0;
	while( i < line.size() ) {
		if( line[i] == QChar(' ') ) {
			++spaces;
			++i;
		} else if( line[i] == QChar('\t') ) {
			spaces += 2;
			++i;
		} else {
			break;
		}
	}
	if( i >= line.size() || line[i] != QChar('[') )
		return false;
	const qsizetype closePos = line.indexOf(QChar(']'), i + 1);
	if( closePos < 0 )
		return false;
	if( closePos + 1 < line.size() && line[closePos + 1] != QChar(' ') && line[closePos + 1] != QChar('\t') )
		return false;

	BoxOptions opt;
	const QStringView inner = QStringView(line).mid(i + 1, closePos - (i + 1));
	qsizetype p = 0;
	while( p < inner.size() ) {
		while( p < inner.size() && (inner[p] == QChar(' ') || inner[p] == QChar('\t')) )
			++p;
		if( p >= inner.size() )
			break;
		const qsizetype tokStart = p;
		while( p < inner.size() && inner[p] != QChar(' ') && inner[p] != QChar('\t') )
			++p;
		const QStringView tok = inner.mid(tokStart, p - tokStart);
		if( tok == u">" ) {
			opt.horizontal = true;
		} else if( tok == u"->" ) {
			opt.horizontal = true;
			opt.arrow = true;
		} else if( tok.compare(u"round", Qt::CaseInsensitive) == 0 ) {
			opt.rounded = true;
		} else if( tok.compare(u"left", Qt::CaseInsensitive) == 0 ) {
			opt.align = Qt::AlignLeft;
		} else if( tok.compare(u"center", Qt::CaseInsensitive) == 0 ) {
			opt.align = Qt::AlignCenter;
		} else if( tok.compare(u"right", Qt::CaseInsensitive) == 0 ) {
			opt.align = Qt::AlignRight;
		} else {
			return false;	//	未知の単語を含む [Note] 等は通常のテキストとして扱う
		}
	}

	outIndent = spaces;
	outOpt = opt;
	if( closePos + 1 == line.size() ) {
		outText.clear();
		if( outTextCol ) *outTextCol = static_cast<int>(closePos + 1);
		return true;
	}
	outText = line.mid(closePos + 2);
	if( outTextCol ) *outTextCol = static_cast<int>(closePos + 2);
	return true;
}

enum class CodeLang {
	None = 0,
	Cpp,
	Java,
	JavaScript,
	TypeScript,
	Python,
};

CodeLang parseCodeFenceLang(const QString &rawLine)
{
	qsizetype i = 0;
	while( i < rawLine.size() && (rawLine[i] == QChar(' ') || rawLine[i] == QChar('\t')) )
		++i;
	if( i + 3 > rawLine.size() || QStringView(rawLine).mid(i, 3) != u"```" )
		return CodeLang::None;
	i += 3;
	while( i < rawLine.size() && (rawLine[i] == QChar(' ') || rawLine[i] == QChar('\t')) )
		++i;
	qsizetype end = i;
	while( end < rawLine.size() && !rawLine[end].isSpace() )
		++end;
	if( end <= i )
		return CodeLang::None;
	const QString lang = rawLine.mid(i, end - i).toLower();
	if( lang == QStringLiteral("c++") || lang == QStringLiteral("cpp")
		|| lang == QStringLiteral("cxx") || lang == QStringLiteral("cc") )
		return CodeLang::Cpp;
	if( lang == QStringLiteral("java") )
		return CodeLang::Java;
	if( lang == QStringLiteral("javascript") || lang == QStringLiteral("js") )
		return CodeLang::JavaScript;
	if( lang == QStringLiteral("typescript") || lang == QStringLiteral("ts") )
		return CodeLang::TypeScript;
	if( lang == QStringLiteral("python") || lang == QStringLiteral("py") )
		return CodeLang::Python;
	return CodeLang::None;
}

const QSet<QString> &codeKeywordsFor(CodeLang lang)
{
	static const QSet<QString> kEmpty;
	static const QSet<QString> kCpp = {
		QStringLiteral("alignas"), QStringLiteral("alignof"), QStringLiteral("and"), QStringLiteral("and_eq"),
		QStringLiteral("asm"), QStringLiteral("auto"), QStringLiteral("bitand"), QStringLiteral("bitor"),
		QStringLiteral("bool"), QStringLiteral("break"), QStringLiteral("case"), QStringLiteral("catch"),
		QStringLiteral("char"), QStringLiteral("char8_t"), QStringLiteral("char16_t"), QStringLiteral("char32_t"),
		QStringLiteral("class"), QStringLiteral("compl"), QStringLiteral("concept"), QStringLiteral("const"),
		QStringLiteral("consteval"), QStringLiteral("constexpr"), QStringLiteral("constinit"), QStringLiteral("const_cast"),
		QStringLiteral("continue"), QStringLiteral("co_await"), QStringLiteral("co_return"), QStringLiteral("co_yield"),
		QStringLiteral("decltype"), QStringLiteral("default"), QStringLiteral("delete"), QStringLiteral("do"),
		QStringLiteral("double"), QStringLiteral("dynamic_cast"), QStringLiteral("else"), QStringLiteral("enum"),
		QStringLiteral("explicit"), QStringLiteral("export"), QStringLiteral("extern"), QStringLiteral("false"),
		QStringLiteral("final"), QStringLiteral("float"), QStringLiteral("for"), QStringLiteral("friend"),
		QStringLiteral("goto"), QStringLiteral("if"), QStringLiteral("inline"), QStringLiteral("int"),
		QStringLiteral("long"), QStringLiteral("mutable"), QStringLiteral("namespace"), QStringLiteral("new"),
		QStringLiteral("noexcept"), QStringLiteral("not"), QStringLiteral("not_eq"), QStringLiteral("nullptr"),
		QStringLiteral("operator"), QStringLiteral("or"), QStringLiteral("or_eq"), QStringLiteral("override"),
		QStringLiteral("private"), QStringLiteral("protected"), QStringLiteral("public"), QStringLiteral("register"),
		QStringLiteral("reinterpret_cast"), QStringLiteral("requires"), QStringLiteral("return"), QStringLiteral("short"),
		QStringLiteral("signed"), QStringLiteral("sizeof"), QStringLiteral("static"), QStringLiteral("static_assert"),
		QStringLiteral("static_cast"), QStringLiteral("struct"), QStringLiteral("switch"), QStringLiteral("template"),
		QStringLiteral("this"), QStringLiteral("thread_local"), QStringLiteral("throw"), QStringLiteral("true"),
		QStringLiteral("try"), QStringLiteral("typedef"), QStringLiteral("typeid"), QStringLiteral("typename"),
		QStringLiteral("union"), QStringLiteral("unsigned"), QStringLiteral("using"), QStringLiteral("virtual"),
		QStringLiteral("void"), QStringLiteral("volatile"), QStringLiteral("wchar_t"), QStringLiteral("while"),
		QStringLiteral("xor"), QStringLiteral("xor_eq"),
	};
	static const QSet<QString> kJava = {
		QStringLiteral("abstract"), QStringLiteral("assert"), QStringLiteral("boolean"), QStringLiteral("break"),
		QStringLiteral("byte"), QStringLiteral("case"), QStringLiteral("catch"), QStringLiteral("char"),
		QStringLiteral("class"), QStringLiteral("const"), QStringLiteral("continue"), QStringLiteral("default"),
		QStringLiteral("do"), QStringLiteral("double"), QStringLiteral("else"), QStringLiteral("enum"),
		QStringLiteral("extends"), QStringLiteral("false"), QStringLiteral("final"), QStringLiteral("finally"),
		QStringLiteral("float"), QStringLiteral("for"), QStringLiteral("goto"), QStringLiteral("if"),
		QStringLiteral("implements"), QStringLiteral("import"), QStringLiteral("instanceof"), QStringLiteral("int"),
		QStringLiteral("interface"), QStringLiteral("long"), QStringLiteral("native"), QStringLiteral("new"),
		QStringLiteral("null"), QStringLiteral("package"), QStringLiteral("permits"), QStringLiteral("private"),
		QStringLiteral("protected"), QStringLiteral("public"), QStringLiteral("record"), QStringLiteral("return"),
		QStringLiteral("sealed"), QStringLiteral("short"), QStringLiteral("static"), QStringLiteral("strictfp"),
		QStringLiteral("super"), QStringLiteral("switch"), QStringLiteral("synchronized"), QStringLiteral("this"),
		QStringLiteral("throw"), QStringLiteral("throws"), QStringLiteral("transient"), QStringLiteral("true"),
		QStringLiteral("try"), QStringLiteral("var"), QStringLiteral("void"), QStringLiteral("volatile"),
		QStringLiteral("while"), QStringLiteral("yield"),
	};
	static const QSet<QString> kJs = {
		QStringLiteral("async"), QStringLiteral("await"), QStringLiteral("break"), QStringLiteral("case"),
		QStringLiteral("catch"), QStringLiteral("class"), QStringLiteral("const"), QStringLiteral("continue"),
		QStringLiteral("debugger"), QStringLiteral("default"), QStringLiteral("delete"), QStringLiteral("do"),
		QStringLiteral("else"), QStringLiteral("export"), QStringLiteral("extends"), QStringLiteral("false"),
		QStringLiteral("finally"), QStringLiteral("for"), QStringLiteral("from"), QStringLiteral("function"),
		QStringLiteral("get"), QStringLiteral("if"), QStringLiteral("import"), QStringLiteral("in"),
		QStringLiteral("instanceof"), QStringLiteral("let"), QStringLiteral("new"), QStringLiteral("null"),
		QStringLiteral("of"), QStringLiteral("return"), QStringLiteral("set"), QStringLiteral("static"),
		QStringLiteral("super"), QStringLiteral("switch"), QStringLiteral("this"), QStringLiteral("throw"),
		QStringLiteral("true"), QStringLiteral("try"), QStringLiteral("typeof"), QStringLiteral("undefined"),
		QStringLiteral("var"), QStringLiteral("void"), QStringLiteral("while"), QStringLiteral("with"),
		QStringLiteral("yield"),
	};
	static const QSet<QString> kTs = []() {
		QSet<QString> s = kJs;
		const QStringList extra = {
			QStringLiteral("abstract"), QStringLiteral("any"), QStringLiteral("as"), QStringLiteral("asserts"),
			QStringLiteral("bigint"), QStringLiteral("boolean"), QStringLiteral("declare"), QStringLiteral("enum"),
			QStringLiteral("implements"), QStringLiteral("infer"), QStringLiteral("interface"), QStringLiteral("is"),
			QStringLiteral("keyof"), QStringLiteral("module"), QStringLiteral("namespace"), QStringLiteral("never"),
			QStringLiteral("number"), QStringLiteral("object"), QStringLiteral("override"), QStringLiteral("private"),
			QStringLiteral("protected"), QStringLiteral("public"), QStringLiteral("readonly"), QStringLiteral("require"),
			QStringLiteral("satisfies"), QStringLiteral("string"), QStringLiteral("symbol"), QStringLiteral("type"),
			QStringLiteral("unique"), QStringLiteral("unknown"),
		};
		for( const QString &kw : extra ) s.insert(kw);
		return s;
	}();
	static const QSet<QString> kPython = {
		QStringLiteral("False"), QStringLiteral("None"), QStringLiteral("True"), QStringLiteral("and"),
		QStringLiteral("as"), QStringLiteral("assert"), QStringLiteral("async"), QStringLiteral("await"),
		QStringLiteral("break"), QStringLiteral("case"), QStringLiteral("class"), QStringLiteral("continue"),
		QStringLiteral("def"), QStringLiteral("del"), QStringLiteral("elif"), QStringLiteral("else"),
		QStringLiteral("except"), QStringLiteral("finally"), QStringLiteral("for"), QStringLiteral("from"),
		QStringLiteral("global"), QStringLiteral("if"), QStringLiteral("import"), QStringLiteral("in"),
		QStringLiteral("is"), QStringLiteral("lambda"), QStringLiteral("match"), QStringLiteral("nonlocal"),
		QStringLiteral("not"), QStringLiteral("or"), QStringLiteral("pass"), QStringLiteral("raise"),
		QStringLiteral("return"), QStringLiteral("try"), QStringLiteral("while"), QStringLiteral("with"),
		QStringLiteral("yield"),
	};
	switch( lang ) {
	case CodeLang::Cpp:        return kCpp;
	case CodeLang::Java:       return kJava;
	case CodeLang::JavaScript: return kJs;
	case CodeLang::TypeScript: return kTs;
	case CodeLang::Python:     return kPython;
	default:                   return kEmpty;
	}
}

void insertHighlightedCodeLine(
	QTextCursor &cursor,
	const QString &rawLine,
	const QTextCharFormat &baseFmt,
	CodeLang lang,
	bool &inBlockComment)
{
	if( lang == CodeLang::None || rawLine.isEmpty() ) {
		cursor.insertText(rawLine, baseFmt);
		return;
	}
	const QSet<QString> &keywords = codeKeywordsFor(lang);
	const bool isPy = (lang == CodeLang::Python);
	const bool hasTemplateStr = (lang == CodeLang::JavaScript || lang == CodeLang::TypeScript);

	QTextCharFormat kwFmt = baseFmt;
	kwFmt.setForeground(QColor(0x00, 0x00, 0xCC));	//	キーワード：青＋ボールド
	kwFmt.setFontWeight(QFont::Bold);
	QTextCharFormat cmtFmt = baseFmt;
	cmtFmt.setForeground(QColor(0x4A, 0x9A, 0x4A));	//	コメント：すこし薄い緑

	const qsizetype len = rawLine.size();
	qsizetype i = 0;
	qsizetype plainStart = 0;
	auto flushPlain = [&](qsizetype upTo) {
		if( upTo > plainStart )
			cursor.insertText(rawLine.mid(plainStart, upTo - plainStart), baseFmt);
	};
	auto isIdentStart = [](QChar c) {
		const ushort u = c.unicode();
		return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || u == '_';
	};
	auto isIdentCont = [](QChar c) {
		const ushort u = c.unicode();
		return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '_';
	};

	while( i < len ) {
		if( inBlockComment ) {
			const qsizetype closePos = rawLine.indexOf(QStringLiteral("*/"), i);
			if( closePos < 0 ) {
				flushPlain(i);
				cursor.insertText(rawLine.mid(i), cmtFmt);
				plainStart = len;
				return;
			}
			flushPlain(i);
			const qsizetype endPos = closePos + 2;
			cursor.insertText(rawLine.mid(i, endPos - i), cmtFmt);
			inBlockComment = false;
			i = endPos;
			plainStart = i;
			continue;
		}

		const QChar ch = rawLine[i];

		//	行コメント
		if( isPy && ch == QChar('#') ) {
			flushPlain(i);
			cursor.insertText(rawLine.mid(i), cmtFmt);
			plainStart = len;
			return;
		}
		if( !isPy && ch == QChar('/') && i + 1 < len && rawLine[i + 1] == QChar('/') ) {
			flushPlain(i);
			cursor.insertText(rawLine.mid(i), cmtFmt);
			plainStart = len;
			return;
		}

		//	ブロックコメント（/* ... */）
		if( !isPy && ch == QChar('/') && i + 1 < len && rawLine[i + 1] == QChar('*') ) {
			flushPlain(i);
			const qsizetype closePos = rawLine.indexOf(QStringLiteral("*/"), i + 2);
			if( closePos < 0 ) {
				cursor.insertText(rawLine.mid(i), cmtFmt);
				inBlockComment = true;
				plainStart = len;
				return;
			}
			const qsizetype endPos = closePos + 2;
			cursor.insertText(rawLine.mid(i, endPos - i), cmtFmt);
			i = endPos;
			plainStart = i;
			continue;
		}

		//	文字列・文字リテラル（中のキーワードやコメント記号を誤検出しないようスキップ）
		if( ch == QChar('"') || ch == QChar('\'') || (hasTemplateStr && ch == QChar('`')) ) {
			const QChar quote = ch;
			++i;
			while( i < len ) {
				if( rawLine[i] == QChar('\\') && i + 1 < len ) {
					i += 2;
					continue;
				}
				if( rawLine[i] == quote ) {
					++i;
					break;
				}
				++i;
			}
			continue;
		}

		//	識別子・キーワード判定
		if( isIdentStart(ch) ) {
			qsizetype end = i + 1;
			while( end < len && isIdentCont(rawLine[end]) )
				++end;
			const QString word = rawLine.mid(i, end - i);
			if( keywords.contains(word) ) {
				flushPlain(i);
				cursor.insertText(word, kwFmt);
				plainStart = end;
			}
			i = end;
			continue;
		}

		++i;
	}
	flushPlain(len);
}

struct ParseState {
	int activeListIndent = 0;
	int listNum = 0;
	bool inQuote = false;
	bool inCodeBlock = false;
	bool codeHasLines = false;
	CodeLang codeLang = CodeLang::None;
	bool codeInBlockComment = false;
	bool inHtmlComment = false;
	bool sawHtmlComment = false;
	bool inStyleBlock = false;
	bool sawStyle = false;
	QString styleBuf;
	QVector<CssRule> cssRules;
	QVector<DivStyle> divStack;
	bool sawDiv = false;
	bool hasEmittedBlock = false;
	bool lastLineEmitted = false;
	bool pendingTableCaption = false;
	bool hasImages = false;
	qreal basePt = 10.0;
	qreal maxImgWidth = 0.0;
	qreal devicePixelRatio = 1.0;
	QColor tableHeaderColor = QColor(0xE6, 0xF0, 0xFF);
	QColor tableZebraColor1 = QColor(0xFF, 0xFF, 0xFF);
	QColor tableZebraColor2 = QColor(0xFF, 0xFF, 0xE0);
	QColor codeBlockBgColor = QColor(0xF8, 0xF8, 0xF8);
	QColor quoteBgColor = QColor(0xF0, 0xF8, 0xFF);
	QVector<FootnoteEntry> ownedFootnotes;
	QVector<FootnoteEntry> *externalFootnotes = nullptr;
	int ownedFootnoteCounter = 0;
	int *externalFootnoteCounter = nullptr;
	bool suppressInlineFootnotes = false;
	QSet<int> *footnoteSrcLines = nullptr;
	QSet<QUrl> *dynamicResources = nullptr;
	QVector<FootnoteEntry> *footnotes() { return externalFootnotes ? externalFootnotes : &ownedFootnotes; }
	int *footnoteCounter() { return externalFootnoteCounter ? externalFootnoteCounter : &ownedFootnoteCounter; }
};

//	HTML コメント（<!-- ... -->、複数行またぎ対応）を除去する。インラインコード内の `<!--` は保持する。
QString stripHtmlComments(const QString &line, bool &inComment, bool &outCommentOnly, qsizetype *outLeadStrip = nullptr)
{
	outCommentOnly = false;
	if( outLeadStrip ) *outLeadStrip = 0;
	const qsizetype len = line.size();
	QString out;
	out.reserve(len);
	bool hadComment = false;
	qsizetype i = 0;

	while( i < len ) {
		if( inComment ) {
			hadComment = true;
			const qsizetype endPos = line.indexOf(QStringLiteral("-->"), i);
			if( endPos < 0 ) {
				outCommentOnly = out.trimmed().isEmpty();
				return out;
			}
			inComment = false;
			i = endPos + 3;
			if( out.isEmpty() && outLeadStrip )
				*outLeadStrip = i;
			continue;
		}
		if( line[i] == QChar('`') ) {
			qsizetype ticks = 0;
			while( i + ticks < len && line[i + ticks] == QChar('`') )
				++ticks;
			qsizetype closePos = -1;
			for( qsizetype pos = i + ticks; pos < len; ) {
				if( line[pos] == QChar('`') ) {
					qsizetype run = 0;
					while( pos + run < len && line[pos + run] == QChar('`') )
						++run;
					if( run == ticks ) {
						closePos = pos + ticks;
						break;
					}
					pos += run;
				} else {
					++pos;
				}
			}
			const qsizetype spanEnd = (closePos >= 0) ? closePos : (i + ticks);
			out.append(QStringView(line).mid(i, spanEnd - i));
			i = spanEnd;
			continue;
		}
		if( i + 4 <= len && QStringView(line).mid(i, 4) == u"<!--" ) {
			hadComment = true;
			const qsizetype endPos = line.indexOf(QStringLiteral("-->"), i + 4);
			if( endPos < 0 ) {
				inComment = true;
				break;
			}
			i = endPos + 3;
			if( out.isEmpty() && outLeadStrip )
				*outLeadStrip = i;
			continue;
		}
		out.append(line[i]);
		++i;
	}
	if( hadComment && out.trimmed().isEmpty() )
		outCommentOnly = true;
	return out;
}

//	行頭の <!-- align:left|center|right --> を判定して配置を返す（空白・大小文字許容）
bool parseAlignDirective(const QString &rawLine, Qt::Alignment &outAlign)
{
	qsizetype i = 0;
	while( i < rawLine.size() && (rawLine[i] == QChar(' ') || rawLine[i] == QChar('\t')) )
		++i;
	if( i + 4 > rawLine.size() || QStringView(rawLine).mid(i, 4) != u"<!--" )
		return false;
	const qsizetype endPos = rawLine.indexOf(QStringLiteral("-->"), i + 4);
	if( endPos < 0 )
		return false;
	const QStringView body = QStringView(rawLine).mid(i + 4, endPos - (i + 4)).trimmed();
	const qsizetype colon = body.indexOf(QChar(':'));
	if( colon < 0 )
		return false;
	if( body.left(colon).trimmed().compare(u"align", Qt::CaseInsensitive) != 0 )
		return false;
	const QStringView val = body.mid(colon + 1).trimmed();
	if( val.compare(u"left", Qt::CaseInsensitive) == 0 ) {
		outAlign = Qt::AlignLeft;
		return true;
	}
	if( val.compare(u"center", Qt::CaseInsensitive) == 0 ) {
		outAlign = Qt::AlignCenter;
		return true;
	}
	if( val.compare(u"right", Qt::CaseInsensitive) == 0 ) {
		outAlign = Qt::AlignRight;
		return true;
	}
	return false;
}

//	水平線（--- / *** / ___、先頭空白 0〜3 個・記号間に空白可・3 個以上）を判定
bool isHorizontalRule(const QString &line)
{
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') )
		++i;
	if( i >= line.size() )
		return false;
	const QChar ruleCh = line[i];
	if( ruleCh != QChar('-') && ruleCh != QChar('*') && ruleCh != QChar('_') )
		return false;
	int count = 0;
	for( ; i < line.size(); ++i ) {
		if( line[i] == ruleCh )
			++count;
		else if( line[i] != QChar(' ') && line[i] != QChar('\t') )
			return false;
	}
	return count >= 3;
}

void finishBlockMarginIfNeeded(QTextCursor &cursor, int expectedState)
{
	QTextBlock b = cursor.block();
	if( b.isValid() && b.userState() == expectedState ) {
		QTextCursor bc(b);
		QTextBlockFormat bf = b.blockFormat();
		bf.setBottomMargin(8.0);
		bc.setBlockFormat(bf);
	}
}

//	現在のセクションに溜まった脚注（^[...]）を短い区切り線付きで出力する（採番は継続）
void flushFootnotesIfNeeded(QTextCursor &cursor, ParseState &st)
{
	QVector<FootnoteEntry> *fns = st.footnotes();
	if( !fns || fns->isEmpty() )
		return;
	if( st.suppressInlineFootnotes ) {
		fns->clear();
		return;
	}
	if( st.inQuote ) {
		st.inQuote = false;
		finishBlockMarginIfNeeded(cursor, kBlockQuote);
	}
	if( st.inCodeBlock && st.codeHasLines ) {
		finishBlockMarginIfNeeded(cursor, kBlockCode);
	}
	st.activeListIndent = 0;
	st.listNum = 0;

	const qreal fnPt = qMax(7.5, st.basePt * 0.85);

	if( st.hasEmittedBlock )
		cursor.insertBlock();
	st.hasEmittedBlock = true;
	if( QTextList *curList = cursor.currentList() )
		curList->remove(cursor.block());
	QTextBlockFormat sepBf;
	sepBf.setTopMargin(8.0);
	sepBf.setBottomMargin(2.0);
	sepBf.setProperty(kPropFootnoteBlock, true);
	cursor.setBlockFormat(sepBf);
	QTextCharFormat sepCf;
	sepCf.setFontPointSize(fnPt);
	sepCf.setForeground(QColor(0x99, 0x99, 0x99));
	cursor.setBlockCharFormat(sepCf);
	cursor.block().setUserState(kBlockNormal);
	cursor.insertText(QString(12, QChar(0x2500)), sepCf);

	QTextCharFormat fnCf;
	fnCf.setFontPointSize(fnPt);
	fnCf.setForeground(QColor(0x44, 0x44, 0x44));
	QTextCharFormat numCf = fnCf;
	numCf.setFontWeight(QFont::DemiBold);

	for( qsizetype idx = 0; idx < fns->size(); ++idx ) {
		cursor.insertBlock();
		if( QTextList *curList = cursor.currentList() )
			curList->remove(cursor.block());
		QTextBlockFormat fnBf;
		fnBf.setLeftMargin(8.0);
		fnBf.setTopMargin(1.0);
		fnBf.setBottomMargin(idx + 1 == fns->size() ? 6.0 : 1.0);
		fnBf.setProperty(kPropFootnoteBlock, true);
		cursor.setBlockFormat(fnBf);
		cursor.setBlockCharFormat(fnCf);
		cursor.block().setUserState(kBlockNormal);
		cursor.insertText(QStringLiteral("*%1 ").arg((*fns)[idx].number), numCf);
		//	脚注内は既存インライン装飾を有効にしつつ footnotes = nullptr でネストを禁止
		insertInlineFormatted(cursor, (*fns)[idx].text, fnCf, fnPt, st.maxImgWidth, &st.hasImages, -1, nullptr, 0, nullptr, nullptr);
	}
	fns->clear();
}

LineMgr::LineType parseAndAppendLine(
	QTextCursor &cursor,
	const QString &rawLine,
	ParseState &st,
	int srcLine = -1,
	int lineStartPos = -1,
	QVector<MarkdownPreview::SyncSpan> *spans = nullptr)
{
	static const qreal kHeadingScale[7] = { 1.0, 2.2, 1.8, 1.5, 1.3, 1.1, 1.0 };
	static const QTextListFormat::Style kListStyles[3] = {
		QTextListFormat::ListDisc,
		QTextListFormat::ListCircle,
		QTextListFormat::ListSquare,
	};
	static const QTextBlockFormat bodyBlockFmt;
	static const QTextCharFormat bodyCharFmt;

	st.lastLineEmitted = false;

	auto finishQuoteIfNeeded = [&]() {
		if( !st.inQuote ) return;
		st.inQuote = false;
		finishBlockMarginIfNeeded(cursor, kBlockQuote);
	};
	auto beginEmittedBlock = [&]() {
		if( st.hasEmittedBlock )
			cursor.insertBlock();
		st.hasEmittedBlock = true;
		st.lastLineEmitted = true;
	};
	auto emitInlineWithAnchor = [&](const QString &txt, const QTextCharFormat &fmt, int srcBase) {
		const qsizetype before = spans ? spans->size() : 0;
		const int prvStart = cursor.position();
		QVector<FootnoteEntry> *fns = st.footnotes();
		const qsizetype fnBefore = fns ? fns->size() : 0;
		insertInlineFormatted(cursor, txt, fmt, st.basePt, st.maxImgWidth, &st.hasImages, srcBase, spans, 0, fns, st.footnoteCounter(), &st.cssRules);
		if( fns && fns->size() > fnBefore && st.footnoteSrcLines && srcLine >= 0 )
			st.footnoteSrcLines->insert(srcLine);
		if( spans && srcBase >= 0 && spans->size() == before )
			spans->push_back({srcBase, prvStart, 0});
	};

	if( !st.inHtmlComment && isCodeFence(rawLine) ) {
		finishQuoteIfNeeded();
		st.activeListIndent = 0;
		st.listNum = 0;
		if( !st.inCodeBlock ) {
			st.inCodeBlock = true;
			st.codeHasLines = false;
			st.codeLang = parseCodeFenceLang(rawLine);
			st.codeInBlockComment = false;
		} else {
			st.inCodeBlock = false;
			if( st.codeHasLines )
				finishBlockMarginIfNeeded(cursor, kBlockCode);
			st.codeHasLines = false;
			st.codeLang = CodeLang::None;
			st.codeInBlockComment = false;
		}
		return LineMgr::LT_CODE_FENCE;
	}

	if( st.inCodeBlock ) {
		beginEmittedBlock();
		if( QTextList *curList = cursor.currentList() )
			curList->remove(cursor.block());
		QTextBlockFormat bf;
		bf.setLeftMargin(16.0);
		bf.setRightMargin(14.0);
		bf.setTopMargin(st.codeHasLines ? 0.0 : 8.0);
		bf.setBottomMargin(0.0);
		QTextCharFormat cf;
		cf.setFont(codeBlockFont(st.basePt));
		cursor.setBlockFormat(bf);
		cursor.setBlockCharFormat(cf);
		cursor.block().setUserState(kBlockCode);
		const int prvPos = cursor.position();
		insertHighlightedCodeLine(cursor, rawLine, cf, st.codeLang, st.codeInBlockComment);
		if( spans && lineStartPos >= 0 )
			spans->push_back({lineStartPos, prvPos, static_cast<int>(rawLine.size())});
		st.codeHasLines = true;
		return LineMgr::LT_CODE_BLOCK;
	}

	Qt::Alignment lineAlign = Qt::Alignment();
	const bool hasAlign = (!st.inHtmlComment && parseAlignDirective(rawLine, lineAlign));

	bool commentOnly = false;
	qsizetype leadStrip = 0;
	const bool wasInComment = st.inHtmlComment;
	QString line = stripHtmlComments(rawLine, st.inHtmlComment, commentOnly, &leadStrip);
	if( wasInComment || st.inHtmlComment || commentOnly || line.size() != rawLine.size() )
		st.sawHtmlComment = true;
	if( commentOnly )
		return LineMgr::LT_BODY;
	int strippedLineStart = (lineStartPos >= 0) ? (lineStartPos + static_cast<int>(leadStrip)) : -1;

	//	HTML <style> ... </style> ブロック（非表示にし、中身を CSS ルールとして登録）
	if( st.inStyleBlock ) {
		st.sawStyle = true;
		const qsizetype closeIdx = line.indexOf(QStringLiteral("</style>"), 0, Qt::CaseInsensitive);
		if( closeIdx >= 0 ) {
			st.styleBuf.append(line.left(closeIdx));
			parseCssRules(st.styleBuf, st.cssRules);
			st.styleBuf.clear();
			st.inStyleBlock = false;
		} else {
			st.styleBuf.append(line);
			st.styleBuf.append(QChar('\n'));
		}
		return LineMgr::LT_BODY;
	}
	{
		const QString trimmedStyle = line.trimmed();
		if( trimmedStyle.startsWith(QStringLiteral("<style"), Qt::CaseInsensitive)
			&& trimmedStyle.size() >= 7
			&& (trimmedStyle[6] == QChar('>') || trimmedStyle[6] == QChar(' ') || trimmedStyle[6] == QChar('\t')) )
		{
			const qsizetype openGt = trimmedStyle.indexOf(QChar('>'), 6);
			if( openGt >= 6 ) {
				st.sawStyle = true;
				const QString afterOpen = trimmedStyle.mid(openGt + 1);
				const qsizetype closeIdx = afterOpen.indexOf(QStringLiteral("</style>"), 0, Qt::CaseInsensitive);
				if( closeIdx >= 0 ) {
					parseCssRules(afterOpen.left(closeIdx), st.cssRules);
				} else {
					st.inStyleBlock = true;
					st.styleBuf = afterOpen + QChar('\n');
				}
				return LineMgr::LT_BODY;
			}
		}
	}

	//	HTML <div> ... </div> ブロック判定（単一行・複数行・ネスト対応）
	int popDivAfterLine = 0;
	{
		qsizetype wsLead = 0;
		while( wsLead < line.size() && (line[wsLead] == QChar(' ') || line[wsLead] == QChar('\t')) )
			++wsLead;
		qsizetype wsEnd = line.size();
		while( wsEnd > wsLead && (line[wsEnd - 1] == QChar(' ') || line[wsEnd - 1] == QChar('\t')) )
			--wsEnd;
		const QStringView tv = QStringView(line).mid(wsLead, wsEnd - wsLead);
		if( tv.compare(u"</div>", Qt::CaseInsensitive) == 0 ) {
			finishQuoteIfNeeded();
			st.activeListIndent = 0;
			st.listNum = 0;
			if( !st.divStack.isEmpty() )
				st.divStack.pop_back();
			st.sawDiv = true;
			return LineMgr::LT_BODY;
		}
		if( tv.startsWith(u"<div", Qt::CaseInsensitive)
			&& tv.size() >= 5
			&& (tv[4] == QChar(' ') || tv[4] == QChar('\t') || tv[4] == QChar('>')) )
		{
			qsizetype openGt = -1;
			QChar inQuote = QChar();
			for( qsizetype p = wsLead + 4; p < wsEnd; ++p ) {
				const QChar qc = line[p];
				if( !inQuote.isNull() ) {
					if( qc == inQuote ) inQuote = QChar();
				} else if( qc == QChar('"') || qc == QChar('\'') ) {
					inQuote = qc;
				} else if( qc == QChar('>') ) {
					openGt = p;
					break;
				}
			}
			if( openGt >= wsLead + 4 ) {
				const DivStyle ds = parseDivAttributes(line.mid(wsLead + 4, openGt - (wsLead + 4)), st.basePt, &st.cssRules, QStringLiteral("div"));
				st.divStack.push_back(ds);
				st.sawDiv = true;
				finishQuoteIfNeeded();
				st.activeListIndent = 0;
				st.listNum = 0;
				const QString restAfterOpen = line.mid(openGt + 1, wsEnd - (openGt + 1));
				if( restAfterOpen.trimmed().isEmpty() )
					return LineMgr::LT_BODY;
				//	同一行に </div> が末尾にある場合（例: <div>text</div>）
				if( restAfterOpen.endsWith(QStringLiteral("</div>"), Qt::CaseInsensitive) ) {
					const QString inner = restAfterOpen.left(restAfterOpen.size() - 6);
					if( !inner.contains(QStringLiteral("</div>"), Qt::CaseInsensitive) ) {
						line = inner;
						if( strippedLineStart >= 0 )
							strippedLineStart += static_cast<int>(openGt + 1);
						++popDivAfterLine;
					}
				} else {
					line = restAfterOpen;
					if( strippedLineStart >= 0 )
						strippedLineStart += static_cast<int>(openGt + 1);
				}
			}
		} else if( !st.divStack.isEmpty() && tv.endsWith(u"</div>", Qt::CaseInsensitive) ) {
			const QString inner = line.left(wsEnd - 6);
			if( !inner.contains(QStringLiteral("<div"), Qt::CaseInsensitive) ) {
				line = inner;
				st.sawDiv = true;
				++popDivAfterLine;
			}
		}
	}

	struct DivPopGuard {
		ParseState &st;
		int count;
		~DivPopGuard() {
			for( int k = 0; k < count && !st.divStack.isEmpty(); ++k )
				st.divStack.pop_back();
		}
	} divPopGuard{ st, popDivAfterLine };

	const bool hasActiveDiv = !st.divStack.isEmpty();
	const DivStyle activeDivStyle = hasActiveDiv ? mergeDivStack(st.divStack) : DivStyle();
	QTextCharFormat effectiveBodyCharFmt = bodyCharFmt;
	if( hasActiveDiv )
		applyDivStyleToCharFormat(activeDivStyle, effectiveBodyCharFmt);

	auto applyAlignIfNeeded = [&]() {
		QTextBlockFormat bf = cursor.blockFormat();
		bool changed = false;
		if( hasAlign ) {
			bf.setAlignment(lineAlign);
			changed = true;
		} else if( hasActiveDiv && activeDivStyle.hasAlign ) {
			bf.setAlignment(activeDivStyle.align);
			changed = true;
		}
		if( hasActiveDiv ) {
			if( activeDivStyle.bgColor.isValid() ) {
				bf.setBackground(activeDivStyle.bgColor);
				changed = true;
			}
			if( activeDivStyle.marginLeft >= 0.0 ) {
				bf.setLeftMargin(bf.leftMargin() + activeDivStyle.marginLeft);
				changed = true;
			}
		}
		if( changed )
			cursor.setBlockFormat(bf);
	};

	QString parsedText;
	if( isHorizontalRule(line) ) {
		if( !st.externalFootnotes )
			flushFootnotesIfNeeded(cursor, st);
		finishQuoteIfNeeded();
		st.activeListIndent = 0;
		st.listNum = 0;
		beginEmittedBlock();
		if( QTextList *curList = cursor.currentList() )
			curList->remove(cursor.block());
		QTextBlockFormat bf;
		bf.setProperty(kPropHorizontalRule, true);
		QTextCharFormat cf;
		if( st.suppressInlineFootnotes ) {
			//	ページレイアウトモードでは水平線を描画せず、改ページ用マーカーブロックとして扱う
			bf.setTopMargin(0.0);
			bf.setBottomMargin(0.0);
			cf.setFontPointSize(0.1);
		} else {
			bf.setProperty(QTextFormat::BlockTrailingHorizontalRulerWidth,
				QTextLength(QTextLength::PercentageLength, 100));
			bf.setTopMargin(6.0);
			bf.setBottomMargin(6.0);
			cf.setFontPointSize(1.0);
		}
		cursor.setBlockFormat(bf);
		cursor.setBlockCharFormat(cf);
		cursor.block().setUserState(kBlockNormal);
		if( spans && strippedLineStart >= 0 )
			spans->push_back({strippedLineStart, cursor.position(), 0});
		return LineMgr::LT_BODY;
	}

	if( const int level = parseHeading(line, parsedText); level > 0 ) {
		if( (level == 1 || level == 2) && !st.externalFootnotes )
			flushFootnotesIfNeeded(cursor, st);
		finishQuoteIfNeeded();
		st.activeListIndent = 0;
		st.listNum = 0;
		beginEmittedBlock();
		if( QTextList *curList = cursor.currentList() )
			curList->remove(cursor.block());
		QTextBlockFormat bf;
		bf.setMarker(QTextBlockFormat::MarkerType::NoMarker);
		bf.setHeadingLevel(level);
		if( level == 1 )
			bf.setAlignment(Qt::AlignCenter);
		bf.setTopMargin(level == 1 ? 12.0 : 10.0);
		bf.setBottomMargin(level == 1 ? 10.0 : 6.0);
		QTextCharFormat cf;
		cf.setFontWeight(QFont::Bold);
		cf.setFontPointSize(st.basePt * kHeadingScale[level]);
		cursor.setBlockFormat(bf);
		applyAlignIfNeeded();
		cursor.block().setUserState(kBlockNormal);
		const int srcBase = (strippedLineStart >= 0) ? (strippedLineStart + static_cast<int>(line.size() - parsedText.size())) : -1;
		emitInlineWithAnchor(parsedText, cf, srcBase);
		return LineMgr::LT_HEADING;
	}

	int indent = 0;
	bool checked = false;
	if( parseCheckbox(line, indent, checked, parsedText) ) {
		finishQuoteIfNeeded();
		st.listNum = 0;
		beginEmittedBlock();
		const int listIndent = indent + 1;
		st.activeListIndent = listIndent;
		cursor.setBlockCharFormat(bodyCharFmt);
		QTextList *curList = cursor.currentList();
		if( !curList || curList->format().indent() != listIndent || curList->format().style() != QTextListFormat::ListDisc ) {
			cursor.setBlockFormat(bodyBlockFmt);
			QTextListFormat lf;
			lf.setStyle(QTextListFormat::ListDisc);
			lf.setIndent(listIndent);
			cursor.createList(lf);
		}
		QTextBlockFormat bf = cursor.blockFormat();
		bf.setMarker(checked ? QTextBlockFormat::MarkerType::Checked : QTextBlockFormat::MarkerType::Unchecked);
		cursor.setBlockFormat(bf);
		applyAlignIfNeeded();
		cursor.block().setUserState(kBlockCheckbox);
		const int srcBase = (strippedLineStart >= 0) ? (strippedLineStart + static_cast<int>(line.size() - parsedText.size())) : -1;
		emitInlineWithAnchor(parsedText, bodyCharFmt, srcBase);
		return LineMgr::LT_CHECKBOX;
	}

	if( parseList(line, indent, parsedText) ) {
		finishQuoteIfNeeded();
		st.listNum = 0;
		beginEmittedBlock();
		const QTextListFormat::Style style = kListStyles[indent % 3];
		const int listIndent = indent + 1;
		st.activeListIndent = listIndent;
		cursor.setBlockCharFormat(bodyCharFmt);
		QTextList *curList = cursor.currentList();
		if( !curList || curList->format().indent() != listIndent || curList->format().style() != style ) {
			cursor.setBlockFormat(bodyBlockFmt);
			QTextListFormat lf;
			lf.setStyle(style);
			lf.setIndent(listIndent);
			cursor.createList(lf);
		} else if( cursor.blockFormat().marker() != QTextBlockFormat::MarkerType::NoMarker ) {
			QTextBlockFormat bf = cursor.blockFormat();
			bf.setMarker(QTextBlockFormat::MarkerType::NoMarker);
			cursor.setBlockFormat(bf);
		}
		applyAlignIfNeeded();
		cursor.block().setUserState(kBlockNormal);
		const int srcBase = (strippedLineStart >= 0) ? (strippedLineStart + static_cast<int>(line.size() - parsedText.size())) : -1;
		emitInlineWithAnchor(parsedText, bodyCharFmt, srcBase);
		return LineMgr::LT_LIST;
	}

	int listNum = 1;
	if( parseNumList(line, indent, listNum, parsedText) ) {
		finishQuoteIfNeeded();
		beginEmittedBlock();
		const int listIndent = indent + 1;
		st.activeListIndent = listIndent;
		cursor.setBlockCharFormat(bodyCharFmt);
		QTextList *curList = cursor.currentList();
		const bool sameList = curList
			&& curList->format().indent() == listIndent
			&& curList->format().style() == QTextListFormat::ListDecimal;
		const int expectedNext = sameList ? (st.listNum + 1) : 1;
		const bool explicitJump = (listNum != 1 && listNum != expectedNext);
		if( !sameList ) {
			st.listNum = qMax(1, listNum);
		} else if( explicitJump ) {
			st.listNum = listNum;
		} else {
			++st.listNum;
		}
		const bool needNewList = !sameList || explicitJump;
		if( needNewList ) {
			cursor.setBlockFormat(bodyBlockFmt);
			QTextListFormat lf;
			lf.setStyle(QTextListFormat::ListDecimal);
			lf.setIndent(listIndent);
			lf.setStart(st.listNum);
			cursor.createList(lf);
		} else if( cursor.blockFormat().marker() != QTextBlockFormat::MarkerType::NoMarker ) {
			QTextBlockFormat bf = cursor.blockFormat();
			bf.setMarker(QTextBlockFormat::MarkerType::NoMarker);
			cursor.setBlockFormat(bf);
		}
		applyAlignIfNeeded();
		cursor.block().setUserState(kBlockNormal);
		const int srcBase = (strippedLineStart >= 0) ? (strippedLineStart + static_cast<int>(line.size() - parsedText.size())) : -1;
		emitInlineWithAnchor(parsedText, bodyCharFmt, srcBase);
		return LineMgr::LT_NUM_LIST;
	}

	if( parseQuote(line, parsedText) ) {
		st.activeListIndent = 0;
		st.listNum = 0;
		beginEmittedBlock();
		if( QTextList *curList = cursor.currentList() )
			curList->remove(cursor.block());
		QTextBlockFormat bf;
		bf.setLeftMargin(16.0);
		bf.setRightMargin(14.0);
		bf.setTopMargin(st.inQuote ? 0.0 : 8.0);
		bf.setBottomMargin(0.0);
		cursor.setBlockFormat(bf);
		applyAlignIfNeeded();
		cursor.setBlockCharFormat(bodyCharFmt);
		cursor.block().setUserState(kBlockQuote);
		const int srcBase = (strippedLineStart >= 0) ? (strippedLineStart + static_cast<int>(line.size() - parsedText.size())) : -1;
		emitInlineWithAnchor(parsedText, bodyCharFmt, srcBase);
		st.inQuote = true;
		return LineMgr::LT_QUOTE;
	}

	finishQuoteIfNeeded();
	beginEmittedBlock();
	if( QTextList *curList = cursor.currentList() )
		curList->remove(cursor.block());
	cursor.setBlockCharFormat(bodyCharFmt);
	cursor.block().setUserState(kBlockNormal);

	if( line.trimmed().isEmpty() ) {
		st.activeListIndent = 0;
		st.listNum = 0;
		cursor.setBlockFormat(bodyBlockFmt);
		const int prvPos = cursor.position();
		cursor.insertText(line, bodyCharFmt);
		if( spans && strippedLineStart >= 0 )
			spans->push_back({strippedLineStart, prvPos, static_cast<int>(line.size())});
		return LineMgr::LT_BODY;
	}

	if( st.activeListIndent > 0 ) {
		//	リスト直後の非空行は継続行としてリストと同じインデントにする
		qsizetype textStart = 0;
		while( textStart < line.size() && (line[textStart] == QChar(' ') || line[textStart] == QChar('\t')) )
			++textStart;
		QTextBlockFormat bf;
		bf.setIndent(st.activeListIndent);
		cursor.setBlockFormat(bf);
		applyAlignIfNeeded();
		const int srcBase = (strippedLineStart >= 0) ? (strippedLineStart + static_cast<int>(textStart)) : -1;
		emitInlineWithAnchor(line.mid(textStart), bodyCharFmt, srcBase);
		return LineMgr::LT_BODY;
	}

	st.listNum = 0;
	cursor.setBlockFormat(bodyBlockFmt);
	applyAlignIfNeeded();
	if( hasActiveDiv )
		cursor.setBlockCharFormat(effectiveBodyCharFmt);
	emitInlineWithAnchor(line, effectiveBodyCharFmt, strippedLineStart);
	return LineMgr::LT_BODY;
}

//	```svg ... ``` フェンスブロックを LunaSVG でラスタライズして画像として挿入する
void insertSvgBlock(
	QTextCursor &cursor,
	const QString &svgSource,
	ParseState &st,
	int startLn,
	int endLn,
	QVector<int> &srcLineToBlock,
	QVector<int> &blockToSrcLine,
	int startSrcPos = -1,
	int endSrcPos = -1,
	QVector<MarkdownPreview::SyncSpan> *spans = nullptr)
{
	if( st.inQuote ) {
		st.inQuote = false;
		finishBlockMarginIfNeeded(cursor, kBlockQuote);
	}
	st.activeListIndent = 0;
	st.listNum = 0;

	if( st.hasEmittedBlock )
		cursor.insertBlock();
	st.hasEmittedBlock = true;
	st.lastLineEmitted = true;
	if( QTextList *curList = cursor.currentList() )
		curList->remove(cursor.block());

	QTextBlockFormat bf;
	bf.setAlignment(Qt::AlignCenter);
	bf.setTopMargin(6.0);
	bf.setBottomMargin(6.0);
	cursor.setBlockFormat(bf);
	cursor.setBlockCharFormat(QTextCharFormat());
	cursor.block().setUserState(kBlockNormal);
	const int prvBefore = cursor.position();

	const QString trimmed = svgSource.trimmed();
	const QByteArray utf8 = trimmed.toUtf8();
	auto svgDoc = !utf8.isEmpty() ? lunasvg::Document::loadFromData(utf8.constData(), static_cast<size_t>(utf8.size())) : nullptr;
	QTextDocument *doc = cursor.document();
	if( svgDoc && doc ) {
		int width = 0;
		int height = 0;
		double wdScale = 1.0;
		double htScale = 1.0;
		bool hasWidth = false;
		bool hasHeight = false;
		QXmlStreamReader reader(trimmed);
		while( !reader.atEnd() ) {
			const QXmlStreamReader::TokenType token = reader.readNext();
			if( token == QXmlStreamReader::StartElement && reader.name().compare(u"svg", Qt::CaseInsensitive) == 0 ) {
				const auto attrs = reader.attributes();
				if( attrs.hasAttribute(u"width") ) {
					auto txt = attrs.value(u"width").trimmed();
					if( txt.endsWith(QChar('%')) ) {
						wdScale = txt.left(txt.size() - 1).toDouble() / 100.0;
					} else {
						if( txt.endsWith(u"px", Qt::CaseInsensitive) ) txt.chop(2);
						width = qRound(txt.toDouble());
						hasWidth = (width > 0);
					}
				}
				if( attrs.hasAttribute(u"height") ) {
					auto txt = attrs.value(u"height").trimmed();
					if( txt.endsWith(QChar('%')) ) {
						htScale = txt.left(txt.size() - 1).toDouble() / 100.0;
					} else {
						if( txt.endsWith(u"px", Qt::CaseInsensitive) ) txt.chop(2);
						height = qRound(txt.toDouble());
						hasHeight = (height > 0);
					}
				}
				if( attrs.hasAttribute(u"viewBox") ) {
					static const QRegularExpression reSep(QStringLiteral("[\\s,]+"));
					const auto list = attrs.value(u"viewBox").toString().split(reSep, Qt::SkipEmptyParts);
					if( list.size() >= 4 ) {
						const double vbW = list[2].toDouble();
						const double vbH = list[3].toDouble();
						if( !hasWidth && !hasHeight ) {
							width = qRound(vbW);
							height = qRound(vbH);
						} else if( !hasWidth && vbH > 0.0 ) {
							width = qRound(height * vbW / vbH);
						} else if( !hasHeight && vbW > 0.0 ) {
							height = qRound(width * vbH / vbW);
						}
					}
				}
				break;
			}
		}
		if( width <= 0 ) width = qRound(svgDoc->width());
		if( height <= 0 ) height = qRound(svgDoc->height());
		if( width <= 0 ) width = 320;
		if( height <= 0 ) height = 200;
		const qreal logW = static_cast<qreal>(qBound(1, qRound(width * wdScale), 4096));
		const qreal logH = static_cast<qreal>(qBound(1, qRound(height * htScale), 4096));

		const qreal dpr = (logW <= 2048.0 && logH <= 2048.0) ? 2.0 : 1.0;
		const int pxW = qMax(1, qRound(logW * dpr));
		const int pxH = qMax(1, qRound(logH * dpr));
		QImage img(pxW, pxH, QImage::Format_ARGB32_Premultiplied);
		if( !img.isNull() ) {
			img.fill(Qt::white);
			img.setDevicePixelRatio(dpr);
			lunasvg::Bitmap bitmap(img.bits(), img.width(), img.height(), img.bytesPerLine());
			svgDoc->render(bitmap);

			const QUrl resUrl(QStringLiteral("svg://block_%1").arg(startLn));
			doc->addResource(QTextDocument::ImageResource, resUrl, img);
			if( st.dynamicResources )
				st.dynamicResources->insert(resUrl);
			QTextImageFormat imgFmt;
			imgFmt.setName(resUrl.toString());
			if( st.maxImgWidth > 0.0 && logW > st.maxImgWidth ) {
				imgFmt.setWidth(st.maxImgWidth);
				imgFmt.setHeight(logH * st.maxImgWidth / logW);
			} else {
				imgFmt.setWidth(logW);
				imgFmt.setHeight(logH);
			}
			cursor.insertImage(imgFmt);
			st.hasImages = true;
		}
	} else {
		QTextCharFormat cf;
		cf.setFont(codeBlockFont(st.basePt));
		cf.setForeground(QColor(0x88, 0x88, 0x88));
		cursor.insertText(trimmed.isEmpty() ? QStringLiteral("[SVG]") : QStringLiteral("[SVG: invalid markup]"), cf);
	}

	const int bn = cursor.block().blockNumber();
	if( spans && startSrcPos >= 0 ) {
		spans->push_back({startSrcPos, prvBefore, 0});
		if( endSrcPos >= startSrcPos )
			spans->push_back({endSrcPos, cursor.position(), 0});
	}
	if( blockToSrcLine.size() <= bn )
		blockToSrcLine.resize(bn + 1, startLn);
	blockToSrcLine[bn] = startLn;
	for( int ln = startLn; ln <= endLn && ln < srcLineToBlock.size(); ++ln )
		srcLineToBlock[ln] = bn;
}

//	```keisen ... ``` フェンスブロックを QImage に描画して画像として挿入する（v0.3 do_keisen_block 移植）
void insertKeisenBlock(
	QTextCursor &cursor,
	const QString &fenceLine,
	const QStringList &lines,
	ParseState &st,
	int startLn,
	int endLn,
	QVector<int> &srcLineToBlock,
	QVector<int> &blockToSrcLine,
	int startSrcPos = -1,
	int endSrcPos = -1,
	QVector<MarkdownPreview::SyncSpan> *spans = nullptr,
	const QVector<int> &keisenLineStarts = {},
	QVector<MarkdownPreview::KeisenBlockInfo> *keisenBlocks = nullptr)
{
	if( st.inQuote ) {
		st.inQuote = false;
		finishBlockMarginIfNeeded(cursor, kBlockQuote);
	}
	st.activeListIndent = 0;
	st.listNum = 0;

	const int nLines = static_cast<int>(lines.size());
	if( nLines <= 0 )
		return;

	QTextDocument *doc = cursor.document();
	if( !doc )
		return;

	//	```keisen 以降のオプション（background-color: ...; color: ...;）を解析
	qsizetype fencePos = 0;
	while( fencePos < fenceLine.size() && fencePos < 3 && fenceLine[fencePos] == QChar(' ') )
		++fencePos;
	QStringView buf = QStringView(fenceLine).mid(fencePos + QStringLiteral("```keisen").size());
	QColor bgcolor(0xF5, 0xF5, 0xF5);
	QColor color(Qt::black);
	for( ;; ) {
		while( !buf.isEmpty() && buf[0] == u' ' ) buf = buf.mid(1);
		if( buf.startsWith(u"background-color:", Qt::CaseInsensitive) ) {
			buf = buf.mid(QStringLiteral("background-color:").size());
			while( !buf.isEmpty() && buf[0] == u' ' ) buf = buf.mid(1);
			const qsizetype ix = buf.indexOf(u';');
			if( ix < 0 ) break;
			const QColor c(buf.left(ix).trimmed().toString());
			if( c.isValid() ) bgcolor = c;
			buf = buf.mid(ix + 1);
		} else if( buf.startsWith(u"color:", Qt::CaseInsensitive) ) {
			buf = buf.mid(QStringLiteral("color:").size());
			while( !buf.isEmpty() && buf[0] == u' ' ) buf = buf.mid(1);
			const qsizetype ix = buf.indexOf(u';');
			if( ix < 0 ) break;
			const QColor c(buf.left(ix).trimmed().toString());
			if( c.isValid() ) color = c;
			buf = buf.mid(ix + 1);
		} else {
			break;
		}
	}

	QFont font;
	font.setFamilies({QStringLiteral("MS Gothic"), QStringLiteral("MS UI Gothic"),
	                  QStringLiteral("Osaka-mono"), QStringLiteral("monospace")});
	font.setFixedPitch(true);
	font.setPointSizeF(st.basePt > 0.0 ? st.basePt * 1.2 : 12.0);
	QFontMetrics fm(font);

	//	タブを 4 スペース基準で展開し、横幅・連結ビット・描画座標のズレを防ぐ（同時に raw 文字→X 座標を記録）
	QStringList expandedLines;
	expandedLines.reserve(nLines);
	QVector<QVector<int>> lineCharX;
	if( keisenBlocks )
		lineCharX.reserve(nLines);
	for( const QString &rawLine : lines ) {
		QString exp;
		exp.reserve(rawLine.size());
		QVector<int> charX;
		if( keisenBlocks )
			charX.reserve(rawLine.size() + 1);
		int col = 0;
		int adv = 0;
		for( qsizetype k = 0; k < rawLine.size(); ++k ) {
			if( keisenBlocks )
				charX.append(5 + adv);
			if( rawLine[k] == QChar('\t') ) {
				const int sp = 4 - (col % 4);
				const QString spStr(sp, QChar(' '));
				exp.append(spStr);
				adv += fm.horizontalAdvance(spStr);
				col += sp;
			} else {
				exp.append(rawLine[k]);
				if( rawLine[k].isHighSurrogate() && k + 1 < rawLine.size() && rawLine[k + 1].isLowSurrogate() ) {
					const QChar pair[2] = { rawLine[k], rawLine[k + 1] };
					exp.append(rawLine[++k]);
					if( keisenBlocks )
						charX.append(5 + adv);
					adv += fm.horizontalAdvance(QString(pair, 2));
					col += 2;
				} else {
					adv += fm.horizontalAdvance(rawLine[k]);
					col += (rawLine[k].unicode() >= 0x80) ? 2 : 1;
				}
			}
		}
		if( keisenBlocks ) {
			charX.append(5 + adv);
			lineCharX.append(std::move(charX));
		}
		expandedLines.append(std::move(exp));
	}

	int width = 100;
	for( const QString &lineText : expandedLines )
		width = qMax(width, fm.horizontalAdvance(lineText) + 10);
	const int lineHeight = qMax(1, fm.lineSpacing());
	width = qBound(1, width, 4096);
	const int height = qBound(1, lineHeight * nLines, 4096);
	const int halfW = qMax(1, fm.horizontalAdvance(u'A'));

	//	各行の「表示列(vc) → 連結ビット」マップを構築（隣接セルとの太さ合わせ用・O(M)累積）
	QVector<QHash<int, ushort>> rowBits(nLines);
	for( int i = 0; i < nLines; ++i ) {
		const QString &line = expandedLines[i];
		int adv = 0;
		for( int j = 0; j < line.size(); ++j ) {
			if( line[j].isHighSurrogate() && j + 1 < line.size() && line[j + 1].isLowSurrogate() ) {
				const QChar pair[2] = { line[j], line[j + 1] };
				adv += fm.horizontalAdvance(QString(pair, 2));
				++j;
				continue;
			}
			const ushort b = getKeisenConnectionBits(line[j]);
			if( b != 0 ) {
				const int vc = adv / halfW;
				rowBits[i].insert(vc, b);
			}
			adv += fm.horizontalAdvance(line[j]);
		}
	}

	//	KeisenDir ビット定数（TextEdit.cpp の enum KeisenDir と同一）
	constexpr ushort K_UP = 0x01, K_DN = 0x02, K_LT = 0x04, K_RT = 0x08;
	constexpr int K_THICK = 4, K_DBL = 8;
	auto armStyle = [](ushort b, ushort dir) -> int {
		if( b & (dir << K_DBL) )   return 3;
		if( b & (dir << K_THICK) ) return 2;
		if( b & dir )              return 1;
		return 0;
	};

	QImage img(width, height, QImage::Format_RGB32);
	if( img.isNull() )
		return;
	img.fill(bgcolor);
	QPainter painter(&img);
	painter.setFont(font);
	const QPen textPen(color);
	const QPen thinPen(color, 1, Qt::SolidLine, Qt::FlatCap);
	const QPen thickPen(color, 3, Qt::SolidLine, Qt::FlatCap);

	for( int i = 0; i < nLines; ++i ) {
		const QString &line = expandedLines[i];
		const int yTop = lineHeight * i;
		if( yTop >= height ) break;
		const int yBot = yTop + lineHeight;
		const int cy = yTop + lineHeight / 2;
		const int yBaseline = yTop + (lineHeight + fm.ascent() - fm.descent()) / 2;

		int adv0 = 0;
		for( int j = 0; j < line.size(); ++j ) {
			const QChar ch = line[j];
			if( ch.isHighSurrogate() && j + 1 < line.size() && line[j + 1].isLowSurrogate() ) {
				const QChar pair[2] = { ch, line[j + 1] };
				const QString s(pair, 2);
				const int chW = fm.horizontalAdvance(s);
				const int xL = 5 + adv0;
				adv0 += chW;
				++j;
				painter.setRenderHint(QPainter::Antialiasing, true);
				painter.setPen(textPen);
				painter.drawText(xL, yBaseline, s);
				continue;
			}
			const int chW = fm.horizontalAdvance(ch);
			const int adv1 = adv0 + chW;
			if( ch == u' ' ) {
				adv0 = adv1;
				continue;
			}
			const int xL = 5 + adv0;
			const int xR = 5 + adv1;
			const int cx = (xL + xR) / 2;
			const int vc = adv0 / halfW;
			adv0 = adv1;
			const ushort bits = getKeisenConnectionBits(ch);

			if( bits == 0 ) {
				painter.setRenderHint(QPainter::Antialiasing, true);
				painter.setPen(textPen);
				painter.drawText(xL, yBaseline, QString(ch));
				continue;
			}

			int u = armStyle(bits, K_UP);
			int d = armStyle(bits, K_DN);
			int l = armStyle(bits, K_LT);
			int r = armStyle(bits, K_RT);

			//	隣接セルが細線で接続している場合、太線側の接続半辺を細線に合わせて段差を解消
			if( u == 2 && i > 0 && armStyle(rowBits[i - 1].value(vc, 0), K_DN) == 1 ) u = 1;
			if( d == 2 && i + 1 < nLines && armStyle(rowBits[i + 1].value(vc, 0), K_UP) == 1 ) d = 1;
			if( l == 2 && armStyle(rowBits[i].value(vc - 2, 0), K_RT) == 1 ) l = 1;
			if( r == 2 && armStyle(rowBits[i].value(vc + 2, 0), K_LT) == 1 ) r = 1;

			painter.setRenderHint(QPainter::Antialiasing, false);
			auto drawArm = [&](int style, int x1, int y1, int x2, int y2, bool vert) {
				if( style == 0 ) return;
				if( style == 3 ) {
					painter.setPen(thinPen);
					if( vert ) {
						painter.drawLine(x1 - 1, y1, x2 - 1, y2);
						painter.drawLine(x1 + 1, y1, x2 + 1, y2);
					} else {
						painter.drawLine(x1, y1 - 1, x2, y2 - 1);
						painter.drawLine(x1, y1 + 1, x2, y2 + 1);
					}
					return;
				}
				painter.setPen(style == 2 ? thickPen : thinPen);
				painter.drawLine(x1, y1, x2, y2);
			};
			const int extU = (u == 2) ? 1 : 0;
			const int extD = (d == 2) ? 1 : 0;
			const int extL = (l == 2) ? 1 : 0;
			const int extR = (r == 2) ? 1 : 0;
			drawArm(u, cx, yTop, cx, cy + extU, true);
			drawArm(d, cx, cy - extD, cx, yBot, true);
			drawArm(l, xL, cy, cx + extL, cy, false);
			drawArm(r, cx - extR, cy, xR, cy, false);
		}
	}
	painter.end();

	if( st.hasEmittedBlock )
		cursor.insertBlock();
	st.hasEmittedBlock = true;
	st.lastLineEmitted = true;
	if( QTextList *curList = cursor.currentList() )
		curList->remove(cursor.block());

	QTextBlockFormat bf;
	bf.setLeftMargin(8.0);
	bf.setTopMargin(lineHeight / 2.0);
	bf.setBottomMargin(6.0);
	cursor.setBlockFormat(bf);
	cursor.setBlockCharFormat(QTextCharFormat());
	cursor.block().setUserState(kBlockNormal);
	const int prvBefore = cursor.position();

	const QUrl resUrl(QStringLiteral("keisen://block_%1").arg(startLn));
	doc->addResource(QTextDocument::ImageResource, resUrl, img);
	if( st.dynamicResources )
		st.dynamicResources->insert(resUrl);
	QTextImageFormat imgFmt;
	imgFmt.setName(resUrl.toString());
	const qreal logW = static_cast<qreal>(width);
	const qreal logH = static_cast<qreal>(height);
	if( st.maxImgWidth > 0.0 && logW > st.maxImgWidth ) {
		imgFmt.setWidth(st.maxImgWidth);
		imgFmt.setHeight(logH * st.maxImgWidth / logW);
	} else {
		imgFmt.setWidth(logW);
		imgFmt.setHeight(logH);
	}
	cursor.insertImage(imgFmt);
	st.hasImages = true;
	if( spans && startSrcPos >= 0 ) {
		spans->push_back({startSrcPos, prvBefore, 0});
		if( endSrcPos >= startSrcPos )
			spans->push_back({endSrcPos, cursor.position(), 0});
	}

	const int bn = cursor.block().blockNumber();
	if( keisenBlocks && keisenLineStarts.size() == nLines && lineCharX.size() == nLines ) {
		MarkdownPreview::KeisenBlockInfo info;
		info.blockNumber = bn;
		info.prvPos = prvBefore;
		info.imgWidth = width;
		info.imgHeight = height;
		info.lineHeight = lineHeight;
		info.lineStartSrcPos = keisenLineStarts;
		info.lineCharX = std::move(lineCharX);
		keisenBlocks->append(std::move(info));
	}
	if( blockToSrcLine.size() <= bn )
		blockToSrcLine.resize(bn + 1, startLn);
	blockToSrcLine[bn] = startLn;
	for( int ln = startLn; ln <= endLn && ln < srcLineToBlock.size(); ++ln )
		srcLineToBlock[ln] = bn;
}

//	表直上キャプション（kPropTableCaption）を、直後の表の表示幅内に1行で収まる場合は表幅内でセンタリング・収まらない場合は左揃えに調整
void updateTableCaptionAlignments(QTextDocument *doc)
{
	if( !doc )
		return;
	QAbstractTextDocumentLayout *layout = doc->documentLayout();
	if( !layout )
		return;
	bool anyCaption = false;
	for( QTextBlock b = doc->begin(); b.isValid(); b = b.next() ) {
		if( b.blockFormat().boolProperty(kPropTableCaption) ) {
			anyCaption = true;
			break;
		}
	}
	if( !anyCaption )
		return;

	const qreal docMargin = doc->documentMargin();
	QTextCursor cur(doc);
	bool started = false;
	for( QTextBlock b = doc->begin(); b.isValid(); b = b.next() ) {
		const QTextBlockFormat bf = b.blockFormat();
		if( !bf.boolProperty(kPropTableCaption) )
			continue;

		//	直後のテーブルの表示矩形を取得
		QTextTable *tbl = nullptr;
		if( QTextBlock nxt = b.next(); nxt.isValid() ) {
			QTextCursor tc(nxt);
			tbl = tc.currentTable();
		}
		qreal tblLeft = docMargin;
		qreal tblWidth = 0.0;
		if( tbl ) {
			const QRectF tblRect = layout->frameBoundingRect(tbl);
			if( tblRect.width() > 1.0 ) {
				tblLeft = tblRect.left();
				tblWidth = tblRect.width();
			}
		}

		(void)layout->blockBoundingRect(b);
		const QTextLayout *tl = b.layout();
		const bool hasHardBreak = b.text().contains(QChar::LineSeparator);
		const qreal naturalW = (tl && tl->lineCount() >= 1) ? tl->lineAt(0).naturalTextWidth() : 0.0;
		const bool fitsOneLineInTable = !hasHardBreak
			&& tblWidth > 1.0
			&& tl && tl->lineCount() == 1
			&& (naturalW <= tblWidth + 1.0);

		const qreal baseLeftM = qMax(0.0, tblLeft - docMargin);
		const qreal wantLeftM = fitsOneLineInTable
			? qMax(0.0, baseLeftM + (tblWidth - naturalW) * 0.5)
			: baseLeftM;

		if( bf.alignment() != Qt::AlignLeft
			|| qAbs(bf.leftMargin() - wantLeftM) > 0.5
			|| bf.rightMargin() > 0.5 )
		{
			if( !started ) {
				cur.beginEditBlock();
				started = true;
			}
			QTextBlockFormat nbf = bf;
			nbf.setAlignment(Qt::AlignLeft);
			nbf.setLeftMargin(wantLeftM);
			nbf.setRightMargin(0.0);
			cur.setPosition(b.position());
			cur.setBlockFormat(nbf);
		}
	}
	if( started )
		cur.endEditBlock();
}
}

struct MarkdownPreview::AsyncBuildState {
	TextDocument *srcDoc = nullptr;
	QStringList lines;
	QVector<int> lineStarts;
	ParseState st;
	int nextLine = 0;
	int nLines = 0;
	int totalSrcChars = 0;
	int prevScroll = 0;
	int maxWInt = 0;
	bool hasPendingCursor = false;
	int pendingSrcPos = 0;
	int pendingSrcAnchor = -1;
};

MarkdownPreview::MarkdownPreview(QWidget *parent)
	: QTextEdit(parent)
{
	setReadOnly(false);
	document()->setUndoRedoEnabled(false);
	setCursorWidth(0);	//	自前の赤カーソル／黒 I ビームを描画する
	viewport()->setMouseTracking(true);
	m_blinkTimer = new QTimer(this);
	m_blinkTimer->setInterval(500);
	connect(m_blinkTimer, &QTimer::timeout, this, [this]() {
		m_caretVisible = !m_caretVisible;
		if( !hasKeisenCursor() && !hasBoxCursor() && !textCursor().hasSelection() ) {
			const QRect r = cursorRect();
			if( r.height() > 0 ) {
				viewport()->update(r.adjusted(-4, -2, 4, 2));
				return;
			}
		}
		viewport()->update();
	});
	m_asyncTimer = new QTimer(this);
	m_asyncTimer->setSingleShot(true);
	m_asyncTimer->setInterval(0);
	connect(m_asyncTimer, &QTimer::timeout, this, &MarkdownPreview::processAsyncChunk);
	connect(this, &QTextEdit::cursorPositionChanged, this, [this]() {
		m_caretVisible = true;
		if( hasFocus() && m_blinkTimer )
			m_blinkTimer->start();
		viewport()->update();
	});
	if( QScrollBar *sb = verticalScrollBar() ) {
		connect(sb, &QScrollBar::rangeChanged, this, [this](int /*min*/, int max) {
			if( !m_pageLayoutMode || m_pageHeightPx <= 0.0 || m_inAdjustPageRange )
				return;
			QTextDocument *doc = document();
			if( !doc )
				return;
			const qreal docH = doc->documentLayout() ? doc->documentLayout()->documentSize().height() : 0.0;
			const int byHeight = (docH > 0.0) ? static_cast<int>(std::ceil(docH / m_pageHeightPx)) : 1;
			const int pages = qMax(1, qMax(doc->pageCount(), byHeight));
			const int needMax = qMax(0, static_cast<int>(std::ceil(pages * m_pageHeightPx + 4.0)) - viewport()->height());
			if( max < needMax ) {
				m_inAdjustPageRange = true;
				verticalScrollBar()->setRange(0, needMax);
				m_inAdjustPageRange = false;
			}
		});
	}
}

MarkdownPreview::~MarkdownPreview()
{
	cancelAsyncBuild();
}

void MarkdownPreview::cancelAsyncBuild()
{
	if( m_asyncTimer )
		m_asyncTimer->stop();
	m_async.reset();
}

void MarkdownPreview::clearDynamicResources()
{
	if( m_dynamicResources.isEmpty() )
		return;
	if( QTextDocument *doc = document() ) {
		for( const QUrl &url : m_dynamicResources )
			doc->addResource(QTextDocument::ImageResource, url, QVariant());
	}
	m_dynamicResources.clear();
}

void MarkdownPreview::mouseMoveEvent(QMouseEvent *event)
{
	const QString href = anchorAt(event->pos());
	viewport()->setCursor(href.isEmpty() ? Qt::IBeamCursor : Qt::PointingHandCursor);
	if( href != m_hoveredAnchor ) {
		m_hoveredAnchor = href;
		if( m_onLinkHovered )
			m_onLinkHovered(href);
	}
	QTextEdit::mouseMoveEvent(event);
}

void MarkdownPreview::leaveEvent(QEvent *event)
{
	if( !m_hoveredAnchor.isEmpty() ) {
		m_hoveredAnchor.clear();
		if( m_onLinkHovered )
			m_onLinkHovered(QString());
	}
	QTextEdit::leaveEvent(event);
}

void MarkdownPreview::mousePressEvent(QMouseEvent *event)
{
	m_clampedPrvPos = -1;
	m_clampedSrcPos = -1;
	m_pressedAnchor.clear();
	m_pressedCheckbox = false;
	m_pressedKeisen = false;
	m_pressedBox = false;
	if( event->button() == Qt::LeftButton ) {
		//	罫線ブロック画像内クリック：仮想カーソルを行・列へ設定してエディタと同期
		for( int idx = 0; idx < m_keisenBlocks.size(); ++idx ) {
			const KeisenBlockInfo &kb = m_keisenBlocks[idx];
			const QRectF r = keisenImageViewportRect(kb);
			if( !r.isValid() || !r.contains(event->pos()) )
				continue;
			const qreal scaleX = (kb.imgWidth > 0) ? (r.width() / kb.imgWidth) : 1.0;
			const qreal scaleY = (kb.imgHeight > 0) ? (r.height() / kb.imgHeight) : 1.0;
			const qreal lx = (scaleX > 0.0) ? ((event->pos().x() - r.left()) / scaleX) : 0.0;
			const qreal ly = (scaleY > 0.0) ? ((event->pos().y() - r.top()) / scaleY) : 0.0;
			const int row = qBound(0, static_cast<int>(ly / qMax(1, kb.lineHeight)), static_cast<int>(kb.lineCharX.size()) - 1);
			const QVector<int> &xs = kb.lineCharX[row];
			int bestCol = 0;
			qreal bestDist = 1e18;
			for( int c = 0; c < xs.size(); ++c ) {
				const qreal d = qAbs(lx - xs[c]);
				if( d < bestDist ) {
					bestDist = d;
					bestCol = c;
				}
			}
			clearBoxCursor();
			m_keisenCursorBlockIdx = idx;
			m_keisenCursorRow = row;
			m_keisenCursorCol = bestCol;
			m_keisenCursorSrcPos = kb.lineStartSrcPos[row] + bestCol;
			m_pressedKeisen = true;
			setFocus(Qt::MouseFocusReason);
			{
				const QSignalBlocker blocker(this);
				const QSignalBlocker sbBlocker(verticalScrollBar());
				QTextCursor cur = textCursor();
				cur.setPosition(qBound(0, kb.prvPos, qMax(0, document()->characterCount() - 1)));
				setTextCursor(cur);
			}
			m_caretVisible = true;
			if( m_blinkTimer )
				m_blinkTimer->start();
			viewport()->update();
			emit cursorPositionChanged();
			event->accept();
			return;
		}
		clearKeisenCursor();

		//	BOX 画像内クリック：boxDoc のレイアウトでヒットテストし仮想カーソルを設定してエディタと同期
		for( int idx = 0; idx < m_boxBlocks.size(); ++idx ) {
			const BoxBlockInfo &bb = m_boxBlocks[idx];
			if( !bb.boxDoc || bb.syncSpans.isEmpty() )
				continue;
			const QRectF r = boxImageViewportRect(bb);
			if( !r.isValid() || !r.contains(event->pos()) )
				continue;
			const qreal scaleX = (bb.logW > 0.0) ? (r.width() / bb.logW) : 1.0;
			const qreal scaleY = (bb.logH > 0.0) ? (r.height() / bb.logH) : 1.0;
			const qreal lx = (scaleX > 0.0) ? ((event->pos().x() - r.left()) / scaleX) : 0.0;
			const qreal ly = (scaleY > 0.0) ? ((event->pos().y() - r.top()) / scaleY) : 0.0;
			QAbstractTextDocumentLayout *bl = bb.boxDoc->documentLayout();
			int docPos = bl ? bl->hitTest(QPointF(lx, ly), Qt::FuzzyHit) : 0;
			const int maxValidDocPos = bb.syncSpans.last().prvPos + bb.syncSpans.last().len;
			if( docPos < 0 )
				docPos = 0;
			docPos = qBound(0, docPos, qMin(maxValidDocPos, qMax(0, bb.boxDoc->characterCount() - 1)));

			auto it = std::upper_bound(bb.syncSpans.begin(), bb.syncSpans.end(), docPos,
				[](int pos, const SyncSpan &s) { return pos < s.prvPos; });
			int srcPos = bb.startSrcPos;
			if( it == bb.syncSpans.begin() ) {
				srcPos = bb.syncSpans.front().srcPos;
			} else {
				const SyncSpan &prev = *(it - 1);
				if( docPos <= prev.prvPos + prev.len )
					srcPos = prev.srcPos + (docPos - prev.prvPos);
				else if( it != bb.syncSpans.end() )
					srcPos = it->srcPos;
				else
					srcPos = prev.srcPos + prev.len;
			}

			m_boxCursorBlockIdx = idx;
			m_boxCursorDocPos = docPos;
			m_boxCursorSrcPos = srcPos;
			m_pressedBox = true;
			setFocus(Qt::MouseFocusReason);
			{
				const QSignalBlocker blocker(this);
				const QSignalBlocker sbBlocker(verticalScrollBar());
				QTextCursor cur = textCursor();
				cur.setPosition(qBound(0, bb.prvPos, qMax(0, document()->characterCount() - 1)));
				setTextCursor(cur);
			}
			m_caretVisible = true;
			if( m_blinkTimer )
				m_blinkTimer->start();
			viewport()->update();
			emit cursorPositionChanged();
			event->accept();
			return;
		}
		clearBoxCursor();
		QTextCursor cur = cursorForPosition(event->pos());
		QTextBlock block = cur.block();
		if( block.isValid() && block.userState() == kBlockCheckbox ) {
			QTextCursor startCur(block);
			const QRect startRect = cursorRect(startCur);
			const int x = event->pos().x();
			const int y = event->pos().y();
			if( y >= startRect.top() && y <= startRect.bottom()
				&& x >= startRect.left() - 32 && x <= startRect.left() + 2 ) {
				const int bn = block.blockNumber();
				const int srcLine = (bn >= 0 && bn < m_blockToSrcLine.size()) ? m_blockToSrcLine[bn] : -1;
				const bool newChecked = (block.blockFormat().marker() != QTextBlockFormat::MarkerType::Checked);
				m_pressedCheckbox = true;
				if( srcLine >= 0 && m_onCheckboxToggled )
					m_onCheckboxToggled(srcLine, newChecked);
				event->accept();
				return;
			}
		}
		m_pressedAnchor = anchorAt(event->pos());
		m_pressPos = event->pos();
	}
	QTextEdit::mousePressEvent(event);
}

void MarkdownPreview::mouseReleaseEvent(QMouseEvent *event)
{
	if( m_pressedKeisen && event->button() == Qt::LeftButton ) {
		m_pressedKeisen = false;
		event->accept();
		return;
	}
	if( m_pressedBox && event->button() == Qt::LeftButton ) {
		m_pressedBox = false;
		event->accept();
		return;
	}
	if( m_pressedCheckbox && event->button() == Qt::LeftButton ) {
		m_pressedCheckbox = false;
		event->accept();
		return;
	}
	QTextEdit::mouseReleaseEvent(event);
	if( event->button() == Qt::LeftButton && !m_pressedAnchor.isEmpty() ) {
		const QString href = m_pressedAnchor;
		m_pressedAnchor.clear();
		if( !textCursor().hasSelection()
			&& (event->pos() - m_pressPos).manhattanLength() <= QApplication::startDragDistance()
			&& anchorAt(event->pos()) == href ) {
			if( href.startsWith(QChar('#')) ) {
				jumpToHeadingAnchor(href.mid(1));
			} else {
				QUrl url(href);
				if( url.isRelative() && document() && document()->baseUrl().isValid() )
					url = document()->baseUrl().resolved(url);
				QDesktopServices::openUrl(url);
			}
		}
	}
}

void MarkdownPreview::wheelEvent(QWheelEvent *event)
{
	if( (event->modifiers() & Qt::ControlModifier) != 0 ) {
		const int delta = event->angleDelta().y();
		if( delta != 0 && m_onFontSizeChange )
			m_onFontSizeChange(delta > 0 ? 1 : -1);
		event->accept();
		return;
	}
	QTextEdit::wheelEvent(event);
}

void MarkdownPreview::resizeEvent(QResizeEvent *event)
{
	QTextEdit::resizeEvent(event);
	updatePageCenterMargins();
	if( m_pageLayoutMode && m_pageWidthPx > 0.0 && m_pageHeightPx > 0.0 ) {
		//	QTextEdit::resizeEvent 内の relayoutDocument() が setTextWidth() で pageSize.height を -1 に戻すため即座に復元する
		if( QTextDocument *doc = document() ) {
			if( doc->pageSize() != QSizeF(m_pageWidthPx, m_pageHeightPx) )
				doc->setPageSize(QSizeF(m_pageWidthPx, m_pageHeightPx));
		}
		if( !m_inSyncPageScrollBar )
			scheduleSyncPageScrollBar();
	}
	updateImageSizes();
	if( QTextDocument *doc = document() ) {
		const QSignalBlocker selfBlocker(this);
		updateTableCaptionAlignments(doc);
		doc->setModified(false);
	}
}

void MarkdownPreview::changeEvent(QEvent *event)
{
	QTextEdit::changeEvent(event);
	if( m_pageLayoutMode && m_pageWidthPx > 0.0 && m_pageHeightPx > 0.0
		&& event && (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) )
	{
		if( QTextDocument *doc = document() ) {
			if( doc->pageSize() != QSizeF(m_pageWidthPx, m_pageHeightPx) )
				doc->setPageSize(QSizeF(m_pageWidthPx, m_pageHeightPx));
		}
		if( !m_inSyncPageScrollBar )
			scheduleSyncPageScrollBar();
	}
}

void MarkdownPreview::focusInEvent(QFocusEvent *event)
{
	QTextEdit::focusInEvent(event);
	m_caretVisible = true;
	if( m_blinkTimer )
		m_blinkTimer->start();
	viewport()->update();
}

void MarkdownPreview::focusOutEvent(QFocusEvent *event)
{
	QTextEdit::focusOutEvent(event);
	if( m_blinkTimer )
		m_blinkTimer->stop();
	m_caretVisible = true;
	viewport()->update();
}

void MarkdownPreview::cutToSource()
{
	if( !m_onEdit ) {
		QTextEdit::cut();
		return;
	}
	const QTextCursor pc = textCursor();
	if( !pc.hasSelection() )
		return;
	QString sel = pc.selectedText();
	sel.replace(QChar::ParagraphSeparator, QChar('\n'));
	QApplication::clipboard()->setText(sel);
	const int srcStart = prvToSrcPos(pc.selectionStart());
	const int srcEnd = prvToSrcPos(pc.selectionEnd());
	m_onEdit(srcStart, srcEnd, QString());
}

void MarkdownPreview::pasteToSource()
{
	if( !m_onEdit ) {
		QTextEdit::paste();
		return;
	}
	QString text = QApplication::clipboard()->text();
	if( text.isEmpty() )
		return;
	text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	text.replace(QChar('\r'), QChar('\n'));
	const QTextCursor pc = textCursor();
	const int srcStart = pc.hasSelection() ? prvToSrcPos(pc.selectionStart()) : cursorSrcPos(pc);
	const int srcEnd = pc.hasSelection() ? prvToSrcPos(pc.selectionEnd()) : srcStart;
	m_onEdit(srcStart, srcEnd, text);
}

void MarkdownPreview::keyPressEvent(QKeyEvent *event)
{
	if( !m_onEdit ) {
		QTextEdit::keyPressEvent(event);
		return;
	}

	const bool ctrl = (event->modifiers() & Qt::ControlModifier) != 0;
	const bool alt = (event->modifiers() & Qt::AltModifier) != 0;
	const bool shift = (event->modifiers() & Qt::ShiftModifier) != 0;

	if( ctrl && !alt ) {
		if( event->key() == Qt::Key_Z ) {
			if( m_onUndoRedo ) m_onUndoRedo(shift);
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Y ) {
			if( m_onUndoRedo ) m_onUndoRedo(true);
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_X ) {
			cutToSource();
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_V ) {
			pasteToSource();
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Backspace || event->key() == Qt::Key_Delete
			|| event->key() == Qt::Key_Tab || event->key() == Qt::Key_Backtab ) {
			event->accept();
			return;
		}
		//	Ctrl+C / Ctrl+A / Ctrl+矢印 などは QTextEdit に任せる
		QTextEdit::keyPressEvent(event);
		return;
	}
	if( shift && !ctrl && !alt ) {
		if( event->key() == Qt::Key_Insert ) {
			pasteToSource();
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Delete ) {
			cutToSource();
			event->accept();
			return;
		}
	}
	if( event->key() == Qt::Key_Tab || event->key() == Qt::Key_Backtab ) {
		event->accept();
		return;
	}

	//	罫線ブロック内の仮想カーソル移動・直接編集
	if( hasKeisenCursor() ) {
		const KeisenBlockInfo &kb = m_keisenBlocks[m_keisenCursorBlockIdx];
		const int nRows = static_cast<int>(kb.lineCharX.size());
		const int curRowLen = static_cast<int>(kb.lineCharX[m_keisenCursorRow].size()) - 1;
		auto moveKeisenTo = [&](int newRow, int newCol) {
			m_keisenCursorRow = newRow;
			m_keisenCursorCol = newCol;
			m_keisenCursorSrcPos = kb.lineStartSrcPos[newRow] + newCol;
			m_caretVisible = true;
			if( m_blinkTimer )
				m_blinkTimer->start();
			viewport()->update();
			emit cursorPositionChanged();
		};
		auto findClosestCol = [&](int targetRow, int targetX) -> int {
			const QVector<int> &xs = kb.lineCharX[targetRow];
			int bestCol = 0;
			int bestDist = 1 << 30;
			for( int c = 0; c < xs.size(); ++c ) {
				const int d = qAbs(xs[c] - targetX);
				if( d < bestDist ) {
					bestDist = d;
					bestCol = c;
				}
			}
			return bestCol;
		};
		auto exitKeisenToPrvPos = [&](int targetPrvPos, QTextCursor::MoveOperation stepOp = QTextCursor::NoMove) {
			const int maxPos = document() ? qMax(0, document()->characterCount() - 1) : 0;
			clearKeisenCursor();
			QTextCursor cur = textCursor();
			cur.setPosition(qBound(0, targetPrvPos, maxPos));
			if( stepOp != QTextCursor::NoMove )
				cur.movePosition(stepOp);
			setTextCursor(cur);
			viewport()->update();
		};

		if( event->key() == Qt::Key_Left ) {
			if( m_keisenCursorCol > 0 ) {
				moveKeisenTo(m_keisenCursorRow, m_keisenCursorCol - 1);
			} else if( m_keisenCursorRow > 0 ) {
				const int prevLen = static_cast<int>(kb.lineCharX[m_keisenCursorRow - 1].size()) - 1;
				moveKeisenTo(m_keisenCursorRow - 1, prevLen);
			} else {
				exitKeisenToPrvPos(kb.prvPos, QTextCursor::PreviousCharacter);
			}
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Right ) {
			if( m_keisenCursorCol < curRowLen ) {
				moveKeisenTo(m_keisenCursorRow, m_keisenCursorCol + 1);
			} else if( m_keisenCursorRow + 1 < nRows ) {
				moveKeisenTo(m_keisenCursorRow + 1, 0);
			} else {
				exitKeisenToPrvPos(kb.prvPos + 1);
			}
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Up ) {
			if( m_keisenCursorRow > 0 ) {
				const int curX = kb.lineCharX[m_keisenCursorRow][m_keisenCursorCol];
				moveKeisenTo(m_keisenCursorRow - 1, findClosestCol(m_keisenCursorRow - 1, curX));
			} else {
				exitKeisenToPrvPos(kb.prvPos, QTextCursor::Up);
			}
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Down ) {
			if( m_keisenCursorRow + 1 < nRows ) {
				const int curX = kb.lineCharX[m_keisenCursorRow][m_keisenCursorCol];
				moveKeisenTo(m_keisenCursorRow + 1, findClosestCol(m_keisenCursorRow + 1, curX));
			} else {
				exitKeisenToPrvPos(kb.prvPos + 1, QTextCursor::Down);
			}
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Home ) {
			moveKeisenTo(m_keisenCursorRow, 0);
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_End ) {
			moveKeisenTo(m_keisenCursorRow, curRowLen);
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Backspace ) {
			if( m_keisenCursorCol > 0 || m_keisenCursorRow > 0 ) {
				if( m_keisenCursorSrcPos > 0 )
					m_onEdit(m_keisenCursorSrcPos - 1, m_keisenCursorSrcPos, QString());
			}
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Delete ) {
			if( m_keisenCursorCol < curRowLen || m_keisenCursorRow + 1 < nRows )
				m_onEdit(m_keisenCursorSrcPos, m_keisenCursorSrcPos + 1, QString());
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ) {
			m_onEdit(m_keisenCursorSrcPos, m_keisenCursorSrcPos, QStringLiteral("\n"));
			event->accept();
			return;
		}
		const QString ktxt = event->text();
		if( !ctrl && !alt && !ktxt.isEmpty() && ktxt[0] >= QChar(0x20) && ktxt[0] != QChar(0x7f) ) {
			m_onEdit(m_keisenCursorSrcPos, m_keisenCursorSrcPos, ktxt);
			event->accept();
			return;
		}
		clearKeisenCursor();
	}

	//	BOX ブロック内の仮想カーソル移動・直接編集
	if( hasBoxCursor() ) {
		const BoxBlockInfo &bb = m_boxBlocks[m_boxCursorBlockIdx];
		QTextDocument *bdoc = bb.boxDoc.get();
		const int maxDocPos = qMin(
			bb.syncSpans.isEmpty() ? 0 : (bb.syncSpans.last().prvPos + bb.syncSpans.last().len),
			qMax(0, bdoc->characterCount() - 1));
		auto boxDocPosToSrc = [&](int docPos) -> int {
			if( bb.syncSpans.isEmpty() )
				return bb.startSrcPos;
			auto it = std::upper_bound(bb.syncSpans.begin(), bb.syncSpans.end(), docPos,
				[](int pos, const SyncSpan &s) { return pos < s.prvPos; });
			if( it == bb.syncSpans.begin() )
				return bb.syncSpans.front().srcPos;
			const SyncSpan &prev = *(it - 1);
			if( prev.prvPos == docPos && (it - 1) != bb.syncSpans.begin() ) {
				const SyncSpan &before = *(it - 2);
				if( before.len > 0 && before.prvPos + before.len == docPos && before.depth > prev.depth )
					return before.srcPos + before.len;
			}
			if( docPos <= prev.prvPos + prev.len )
				return prev.srcPos + (docPos - prev.prvPos);
			if( it != bb.syncSpans.end() )
				return it->srcPos;
			return prev.srcPos + prev.len;
		};
		auto isArrowCellBlock = [](const QTextBlock &blk) -> bool {
			return blk.isValid() && blk.text() == QStringLiteral("\u2192");
		};
		auto moveBoxToDocPos = [&](int newDocPos) {
			m_boxCursorDocPos = qBound(0, newDocPos, maxDocPos);
			m_boxCursorSrcPos = boxDocPosToSrc(m_boxCursorDocPos);
			m_caretVisible = true;
			if( m_blinkTimer )
				m_blinkTimer->start();
			viewport()->update();
			emit cursorPositionChanged();
		};
		auto exitBoxToPrvPos = [&](int targetPrvPos, QTextCursor::MoveOperation stepOp = QTextCursor::NoMove) {
			const int maxPos = document() ? qMax(0, document()->characterCount() - 1) : 0;
			clearBoxCursor();
			QTextCursor cur = textCursor();
			cur.setPosition(qBound(0, targetPrvPos, maxPos));
			if( stepOp != QTextCursor::NoMove )
				cur.movePosition(stepOp);
			setTextCursor(cur);
			viewport()->update();
		};

		if( event->key() == Qt::Key_Left ) {
			QTextCursor bc(bdoc);
			bc.setPosition(m_boxCursorDocPos);
			bool moved = false;
			while( bc.movePosition(QTextCursor::PreviousCharacter) ) {
				if( !isArrowCellBlock(bc.block()) ) {
					moved = true;
					break;
				}
			}
			if( moved )
				moveBoxToDocPos(bc.position());
			else
				exitBoxToPrvPos(bb.prvPos, QTextCursor::PreviousCharacter);
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Right ) {
			QTextCursor bc(bdoc);
			bc.setPosition(m_boxCursorDocPos);
			bool moved = false;
			while( bc.movePosition(QTextCursor::NextCharacter) && bc.position() <= maxDocPos ) {
				if( !isArrowCellBlock(bc.block()) ) {
					moved = true;
					break;
				}
			}
			if( moved )
				moveBoxToDocPos(bc.position());
			else
				exitBoxToPrvPos(bb.prvPos + 1);
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Up || event->key() == Qt::Key_Down ) {
			const bool goUp = (event->key() == Qt::Key_Up);
			QAbstractTextDocumentLayout *bl = bdoc->documentLayout();
			const QTextBlock curBlk = bdoc->findBlock(m_boxCursorDocPos);
			if( bl && curBlk.isValid() ) {
				const QRectF br = bl->blockBoundingRect(curBlk);
				const int rel = m_boxCursorDocPos - curBlk.position();
				QTextLayout *tl = curBlk.layout();
				const QTextLine line = tl ? tl->lineForTextPosition(rel) : QTextLine();
				const qreal lx = br.left() + (line.isValid() ? line.cursorToX(rel) : 0.0);
				const qreal ly = br.top() + (line.isValid() ? line.y() : 0.0);
				const qreal lh = (line.isValid() && line.height() > 0.0) ? line.height() : qMax(12.0, br.height());
				const qreal curLineTop = ly;
				const qreal curLineBot = ly + lh;
				const qreal step = qMax(4.0, lh * 0.5);
				int foundPos = -1;
				for( qreal probeY = goUp ? (curLineTop - step) : (curLineBot + step);
					goUp ? (probeY >= 0.0) : (probeY <= bb.logH);
					probeY += goUp ? -step : step )
				{
					const int hit = bl->hitTest(QPointF(lx, probeY), Qt::FuzzyHit);
					if( hit < 0 || hit > maxDocPos )
						continue;
					const QTextBlock hb = bdoc->findBlock(hit);
					if( !hb.isValid() || isArrowCellBlock(hb) )
						continue;
					const QRectF hbr = bl->blockBoundingRect(hb);
					const int hrel = hit - hb.position();
					QTextLayout *htl = hb.layout();
					const QTextLine hline = htl ? htl->lineForTextPosition(hrel) : QTextLine();
					const qreal hTop = hbr.top() + (hline.isValid() ? hline.y() : 0.0);
					if( goUp ? (hTop < curLineTop - 1.0) : (hTop > curLineTop + 1.0) ) {
						foundPos = hit;
						break;
					}
				}
				if( foundPos >= 0 )
					moveBoxToDocPos(foundPos);
				else
					exitBoxToPrvPos(goUp ? bb.prvPos : (bb.prvPos + 1), goUp ? QTextCursor::Up : QTextCursor::Down);
			} else {
				exitBoxToPrvPos(goUp ? bb.prvPos : (bb.prvPos + 1), goUp ? QTextCursor::Up : QTextCursor::Down);
			}
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Home ) {
			QTextCursor bc(bdoc);
			bc.setPosition(m_boxCursorDocPos);
			bc.movePosition(QTextCursor::StartOfLine);
			moveBoxToDocPos(bc.position());
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_End ) {
			QTextCursor bc(bdoc);
			bc.setPosition(m_boxCursorDocPos);
			bc.movePosition(QTextCursor::EndOfLine);
			moveBoxToDocPos(qMin(bc.position(), maxDocPos));
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Backspace ) {
			QTextCursor prev(bdoc);
			prev.setPosition(m_boxCursorDocPos);
			if( prev.movePosition(QTextCursor::PreviousCharacter) ) {
				const int srcEnd = m_boxCursorSrcPos;
				int srcStart = boxDocPosToSrc(prev.position());
				if( srcStart >= srcEnd && srcEnd > bb.startSrcPos )
					srcStart = srcEnd - 1;
				if( srcStart >= bb.startSrcPos && srcStart < srcEnd && (srcEnd - srcStart) <= 4 )
					m_onEdit(srcStart, srcEnd, QString());
			}
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Delete ) {
			QTextCursor next(bdoc);
			next.setPosition(m_boxCursorDocPos);
			if( next.movePosition(QTextCursor::NextCharacter) && next.position() <= maxDocPos ) {
				const int srcStart = m_boxCursorSrcPos;
				int srcEnd = boxDocPosToSrc(next.position());
				if( srcEnd <= srcStart )
					srcEnd = srcStart + 1;
				if( srcEnd <= bb.endSrcPos && srcStart < srcEnd && (srcEnd - srcStart) <= 4 )
					m_onEdit(srcStart, srcEnd, QString());
			}
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ) {
			m_onEdit(m_boxCursorSrcPos, m_boxCursorSrcPos, QStringLiteral("\n"));
			event->accept();
			return;
		}
		const QString ktxt = event->text();
		if( !ctrl && !alt && !ktxt.isEmpty() && ktxt[0] >= QChar(0x20) && ktxt[0] != QChar(0x7f) ) {
			m_onEdit(m_boxCursorSrcPos, m_boxCursorSrcPos, ktxt);
			event->accept();
			return;
		}
		clearBoxCursor();
	}

	const QTextCursor pc = textCursor();
	auto isPastSyncRange = [&](int prvPos) -> bool {
		if( m_syncSpans.isEmpty() )
			return false;
		const SyncSpan &last = m_syncSpans.last();
		return prvPos > last.prvPos + last.len;
	};
	auto deleteRange = [&](int delPrvStart, int delPrvEnd, int srcStart, int srcEnd) {
		if( document() && pc.currentTable() ) {
			QTextCursor endCur(document());
			endCur.setPosition(delPrvEnd);
			if( endCur.atBlockEnd() && endCur.block() == document()->findBlock(delPrvStart) ) {
				const int blkStart = endCur.block().position();
				int nSpaces = 0;
				while( delPrvStart - nSpaces > blkStart
					&& document()->characterAt(delPrvStart - nSpaces - 1) == QChar(' ') )
				{
					++nSpaces;
				}
				if( nSpaces > 0 ) {
					const int spaceSrcStart = prvToSrcPos(delPrvStart - nSpaces);
					if( srcStart - spaceSrcStart == nSpaces ) {
						m_onEdit(spaceSrcStart, srcEnd, QStringLiteral("&nbsp;").repeated(nSpaces));
						return;
					}
				}
			}
		}
		m_onEdit(srcStart, srcEnd, QString());
	};
	if( event->key() == Qt::Key_Backspace ) {
		if( pc.hasSelection() ) {
			if( !isPastSyncRange(pc.selectionStart()) )
				deleteRange(pc.selectionStart(), pc.selectionEnd(), prvToSrcPos(pc.selectionStart()), prvToSrcPos(pc.selectionEnd()));
		} else if( pc.position() > 0 && !isPastSyncRange(pc.position()) ) {
			QTextCursor prevCur = pc;
			prevCur.movePosition(QTextCursor::PreviousCharacter);
			const int prevPrv = prevCur.position();
			const int srcEnd = cursorSrcPos(pc);
			const bool isNbsp = (document() && document()->characterAt(prevPrv) == QChar(0x00A0)
				&& srcEnd >= 6 && (srcEnd - prvToSrcPos(prevPrv)) >= 6);
			int srcStart = isNbsp
				? (srcEnd - 6)
				: ((m_clampedPrvPos >= 0 && pc.position() == m_clampedPrvPos && m_clampedSrcPos > 0)
					? (m_clampedSrcPos - 1)
					: prvToSrcPos(prevPrv));
			if( srcStart >= srcEnd && srcEnd > 0 )
				srcStart = srcEnd - 1;
			//	1文字削除でリンクURLや画像記法等の構文を広範囲に跨ぐ誤削除を防止（&nbsp; 6文字は許可）
			if( srcStart < srcEnd && ((srcEnd - srcStart) <= 4 || isNbsp) )
				deleteRange(prevPrv, pc.position(), srcStart, srcEnd);
		}
		event->accept();
		return;
	}
	if( event->key() == Qt::Key_Delete ) {
		if( pc.hasSelection() ) {
			if( !isPastSyncRange(pc.selectionStart()) )
				deleteRange(pc.selectionStart(), pc.selectionEnd(), prvToSrcPos(pc.selectionStart()), prvToSrcPos(pc.selectionEnd()));
		} else if( document() && pc.position() < document()->characterCount() - 1 && !isPastSyncRange(pc.position()) ) {
			QTextCursor nextCur = pc;
			nextCur.movePosition(QTextCursor::NextCharacter);
			const int nextPrv = nextCur.position();
			const int srcStart = cursorSrcPos(pc);
			int srcEnd = prvToSrcPos(nextPrv);
			const bool isNbsp = (document()->characterAt(pc.position()) == QChar(0x00A0) && (srcEnd - srcStart) >= 6);
			if( isNbsp )
				srcEnd = srcStart + 6;
			if( srcEnd <= srcStart )
				srcEnd = srcStart + 1;
			if( (srcEnd - srcStart) <= 4 || isNbsp )
				deleteRange(pc.position(), nextPrv, srcStart, srcEnd);
		}
		event->accept();
		return;
	}
	if( event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ) {
		const int srcStart = pc.hasSelection() ? prvToSrcPos(pc.selectionStart()) : cursorSrcPos(pc);
		const int srcEnd = pc.hasSelection() ? prvToSrcPos(pc.selectionEnd()) : srcStart;
		m_onEdit(srcStart, srcEnd, QStringLiteral("\n"));
		event->accept();
		return;
	}

	const QString txt = event->text();
	if( !ctrl && !alt && !txt.isEmpty() && txt[0] >= QChar(0x20) && txt[0] != QChar(0x7f) ) {
		if( !pc.hasSelection() && pc.currentTable() && pc.atBlockEnd() ) {
			const int srcPos = cursorSrcPos(pc);
			if( txt == QStringLiteral(" ") ) {
				//	表セル末尾の Space は &nbsp; として挿入し、プレビュー上で空白を可視化する
				m_onEdit(srcPos, srcPos, QStringLiteral("&nbsp;"));
				event->accept();
				return;
			}
			//	直前に末尾 &nbsp; がある場合、別文字の入力時に通常の半角スペースへ戻してから挿入する
			int nNbsp = 0;
			int checkPrv = pc.position();
			int curSrc = srcPos;
			while( document() && checkPrv > 0 && document()->characterAt(checkPrv - 1) == QChar(0x00A0)
				&& curSrc >= 6 && (curSrc - prvToSrcPos(checkPrv - 1)) >= 6 )
			{
				++nNbsp;
				--checkPrv;
				curSrc -= 6;
			}
			if( nNbsp > 0 ) {
				m_onEdit(curSrc, srcPos, QString(nNbsp, QChar(' ')) + txt);
				event->accept();
				return;
			}
		}
		const int srcStart = pc.hasSelection() ? prvToSrcPos(pc.selectionStart()) : cursorSrcPos(pc);
		const int srcEnd = pc.hasSelection() ? prvToSrcPos(pc.selectionEnd()) : srcStart;
		m_onEdit(srcStart, srcEnd, txt);
		event->accept();
		return;
	}

	m_clampedPrvPos = -1;
	m_clampedSrcPos = -1;
	QTextEdit::keyPressEvent(event);
}

void MarkdownPreview::contextMenuEvent(QContextMenuEvent *event)
{
	if( !m_onEdit ) {
		QTextEdit::contextMenuEvent(event);
		return;
	}
	QPointer<QMenu> menu(createStandardContextMenu(event->pos()));
	if( !menu )
		return;
	auto findMenuAction = [&menu](const char *objName, QKeySequence::StandardKey stdKey) -> QAction * {
		if( QAction *a = menu->findChild<QAction *>(QLatin1String(objName)) )
			return a;
		for( QAction *a : menu->actions() ) {
			if( a->shortcut() == QKeySequence(stdKey) || a->shortcuts().contains(QKeySequence(stdKey)) )
				return a;
		}
		return nullptr;
	};
	if( QAction *a = findMenuAction("edit-undo", QKeySequence::Undo) ) {
		a->disconnect();
		a->setEnabled(static_cast<bool>(m_onUndoRedo));
		connect(a, &QAction::triggered, this, [this]() { if( m_onUndoRedo ) m_onUndoRedo(false); });
	}
	if( QAction *a = findMenuAction("edit-redo", QKeySequence::Redo) ) {
		a->disconnect();
		a->setEnabled(static_cast<bool>(m_onUndoRedo));
		connect(a, &QAction::triggered, this, [this]() { if( m_onUndoRedo ) m_onUndoRedo(true); });
	}
	if( QAction *a = findMenuAction("edit-cut", QKeySequence::Cut) ) {
		a->disconnect();
		connect(a, &QAction::triggered, this, &MarkdownPreview::cutToSource);
	}
	if( QAction *a = findMenuAction("edit-paste", QKeySequence::Paste) ) {
		a->disconnect();
		connect(a, &QAction::triggered, this, &MarkdownPreview::pasteToSource);
	}
	if( QAction *a = findMenuAction("edit-delete", QKeySequence::Delete) ) {
		a->disconnect();
		connect(a, &QAction::triggered, this, [this]() {
			const QTextCursor pc = textCursor();
			if( pc.hasSelection() && m_onEdit )
				m_onEdit(prvToSrcPos(pc.selectionStart()), prvToSrcPos(pc.selectionEnd()), QString());
		});
	}
	menu->exec(event->globalPos());
	if( menu )
		delete menu;
}

void MarkdownPreview::insertFromMimeData(const QMimeData *source)
{
	if( !m_onEdit ) {
		QTextEdit::insertFromMimeData(source);
		return;
	}
	if( !source || !source->hasText() )
		return;
	QString text = source->text();
	if( text.isEmpty() )
		return;
	text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	text.replace(QChar('\r'), QChar('\n'));
	const QTextCursor pc = textCursor();
	const int srcStart = pc.hasSelection() ? prvToSrcPos(pc.selectionStart()) : cursorSrcPos(pc);
	const int srcEnd = pc.hasSelection() ? prvToSrcPos(pc.selectionEnd()) : srcStart;
	m_onEdit(srcStart, srcEnd, text);
}

void MarkdownPreview::dragEnterEvent(QDragEnterEvent *event)
{
	if( event->mimeData() && event->mimeData()->hasUrls() ) {
		for( const QUrl &u : event->mimeData()->urls() ) {
			if( u.isLocalFile() ) {
				event->ignore();
				return;
			}
		}
	}
	QTextEdit::dragEnterEvent(event);
}

void MarkdownPreview::dropEvent(QDropEvent *event)
{
	if( m_onEdit ) {
		event->ignore();
		return;
	}
	QTextEdit::dropEvent(event);
}

void MarkdownPreview::inputMethodEvent(QInputMethodEvent *event)
{
	if( !m_onEdit ) {
		QTextEdit::inputMethodEvent(event);
		return;
	}
	const QString commit = event->commitString();
	const QString preedit = event->preeditString();
	const int repLen = event->replacementLength();
	if( !commit.isEmpty() || repLen > 0 ) {
		const QTextCursor pc = textCursor();
		int srcStart = 0;
		int srcEnd = 0;
		if( repLen > 0 ) {
			const int docMax = document() ? qMax(0, document()->characterCount() - 1) : 0;
			const int rawStart = pc.position() + event->replacementStart();
			const int rawEnd = rawStart + repLen;
			const int pStart = qBound(0, rawStart, docMax);
			const int pEnd = qBound(pStart, rawEnd, docMax);
			srcStart = prvToSrcPos(pStart);
			srcEnd = prvToSrcPos(pEnd);
		} else {
			srcStart = pc.hasSelection() ? prvToSrcPos(pc.selectionStart()) : cursorSrcPos(pc);
			srcEnd = pc.hasSelection() ? prvToSrcPos(pc.selectionEnd()) : srcStart;
		}
		QString outCommit = commit;
		if( repLen == 0 && !pc.hasSelection() && !outCommit.isEmpty() && pc.currentTable() && pc.atBlockEnd() ) {
			int nNbsp = 0;
			int checkPrv = pc.position();
			int curSrc = srcStart;
			while( document() && checkPrv > 0 && document()->characterAt(checkPrv - 1) == QChar(0x00A0)
				&& curSrc >= 6 && (curSrc - prvToSrcPos(checkPrv - 1)) >= 6 )
			{
				++nNbsp;
				--checkPrv;
				curSrc -= 6;
			}
			if( nNbsp > 0 ) {
				srcStart = curSrc;
				outCommit = QString(nNbsp, QChar(' ')) + outCommit;
			}
		}
		m_onEdit(srcStart, srcEnd, outCommit);
		if( !preedit.isEmpty() ) {
			QInputMethodEvent preEvent(preedit, event->attributes());
			QTextEdit::inputMethodEvent(&preEvent);
		}
		event->accept();
		return;
	}
	QTextEdit::inputMethodEvent(event);
}

QVariant MarkdownPreview::inputMethodQuery(Qt::InputMethodQuery query) const
{
	if( hasKeisenCursor() && (query & (Qt::ImCursorRectangle | Qt::ImAnchorRectangle)) ) {
		const QRect r = keisenCaretViewportRect();
		if( r.isValid() )
			return r.translated(viewport()->pos());
	}
	if( hasBoxCursor() && (query & (Qt::ImCursorRectangle | Qt::ImAnchorRectangle)) ) {
		const QRect r = boxCaretViewportRect();
		if( r.isValid() )
			return r.translated(viewport()->pos());
	}
	return QTextEdit::inputMethodQuery(query);
}

int MarkdownPreview::effectiveMaxImageWidth() const
{
	if( m_pageLayoutMode && m_pageWidthPx > 0.0 )
		return qMax(32, static_cast<int>(std::floor(m_pageWidthPx - 8.0)));
	return qMax(0, viewport()->width() - 24);
}

void MarkdownPreview::scheduleSyncPageScrollBar()
{
	if( !m_pageLayoutMode || m_pageSyncScheduled )
		return;
	m_pageSyncScheduled = true;
	QTimer::singleShot(0, this, [this]() {
		m_pageSyncScheduled = false;
		syncPageScrollBar();
	});
}

namespace {
void clearAutoPageBreaks(QTextDocument *doc)
{
	if( !doc )
		return;
	QTextCursor cur(doc);
	bool began = false;
	for( QTextBlock b = doc->begin(); b.isValid(); b = b.next() ) {
		const QTextBlockFormat bf = b.blockFormat();
		if( bf.boolProperty(kPropKeepWithNextBreak) || bf.boolProperty(kPropFootnotePageBreak)
			|| bf.boolProperty(kPropHrPageBreak) || bf.hasProperty(kPropHrOrigTopMargin)
			|| bf.hasProperty(kPropLastPageOrigBottomMargin) )
		{
			if( !began ) {
				cur.beginEditBlock();
				began = true;
			}
			QTextBlockFormat nbf = bf;
			if( nbf.hasProperty(kPropHrOrigTopMargin) ) {
				nbf.setTopMargin(nbf.doubleProperty(kPropHrOrigTopMargin));
				nbf.clearProperty(kPropHrOrigTopMargin);
			}
			if( nbf.hasProperty(kPropLastPageOrigBottomMargin) ) {
				nbf.setBottomMargin(nbf.doubleProperty(kPropLastPageOrigBottomMargin));
				nbf.clearProperty(kPropLastPageOrigBottomMargin);
			}
			nbf.clearProperty(kPropKeepWithNextBreak);
			nbf.clearProperty(kPropFootnotePageBreak);
			nbf.clearProperty(kPropHrPageBreak);
			nbf.setPageBreakPolicy(QTextFormat::PageBreak_Auto);
			cur.setPosition(b.position());
			cur.setBlockFormat(nbf);
		}
	}
	if( QTextFrame *root = doc->rootFrame() ) {
		for( QTextFrame *cf : root->childFrames() ) {
			if( auto *tbl = dynamic_cast<QTextTable *>(cf) ) {
				QTextTableFormat tf = tbl->format();
				if( tf.boolProperty(kPropFootnotePageBreak) || tf.boolProperty(kPropHrPageBreak)
					|| tf.hasProperty(kPropHrOrigTopMargin) || tf.hasProperty(kPropLastPageOrigBottomMargin) )
				{
					if( !began ) {
						cur.beginEditBlock();
						began = true;
					}
					if( tf.hasProperty(kPropHrOrigTopMargin) ) {
						tf.setTopMargin(tf.doubleProperty(kPropHrOrigTopMargin));
						tf.clearProperty(kPropHrOrigTopMargin);
					}
					if( tf.hasProperty(kPropLastPageOrigBottomMargin) ) {
						tf.setBottomMargin(tf.doubleProperty(kPropLastPageOrigBottomMargin));
						tf.clearProperty(kPropLastPageOrigBottomMargin);
					}
					tf.clearProperty(kPropFootnotePageBreak);
					tf.clearProperty(kPropHrPageBreak);
					tf.setPageBreakPolicy(QTextFormat::PageBreak_Auto);
					tbl->setFormat(tf);
				}
			}
		}
	}
	if( began ) {
		cur.endEditBlock();
		doc->setModified(false);
	}
}

void removeInlineFootnoteBlocks(QTextDocument *doc)
{
	if( !doc )
		return;
	QTextCursor rc(doc);
	bool began = false;
	for( QTextBlock b = doc->lastBlock(); b.isValid(); ) {
		QTextBlock prev = b.previous();
		if( b.blockFormat().boolProperty(kPropFootnoteBlock) ) {
			if( !began ) {
				rc.beginEditBlock();
				began = true;
			}
			if( prev.isValid() ) {
				rc.setPosition(b.position() - 1);
				rc.setPosition(b.position() + qMax(0, b.length() - 1), QTextCursor::KeepAnchor);
				rc.removeSelectedText();
			} else if( b.next().isValid() ) {
				rc.setPosition(0);
				rc.setPosition(b.next().position(), QTextCursor::KeepAnchor);
				rc.removeSelectedText();
			} else {
				rc.setPosition(0);
				rc.setPosition(qMax(0, b.length() - 1), QTextCursor::KeepAnchor);
				rc.removeSelectedText();
				QTextBlockFormat bf = b.blockFormat();
				bf.clearProperty(kPropFootnoteBlock);
				rc.setBlockFormat(bf);
			}
		}
		b = prev;
	}
	if( began ) {
		rc.endEditBlock();
		doc->setModified(false);
	}
}

QMap<int, MarkdownPreview::PageFootnoteLayout> buildPageFootnoteMap(
	QTextDocument *doc, qreal pageW, qreal pageH, qreal basePt)
{
	QMap<int, MarkdownPreview::PageFootnoteLayout> result;
	if( !doc || pageW <= 1.0 || pageH <= 1.0 )
		return result;
	QAbstractTextDocumentLayout *layout = doc->documentLayout();
	if( !layout )
		return result;

	QMap<int, QVector<FootnoteEntry>> perPage;
	for( QTextBlock b = doc->begin(); b.isValid(); b = b.next() ) {
		const QTextBlockFormat bf = b.blockFormat();
		if( bf.boolProperty(kPropFootnoteBlock) )
			continue;
		const QRectF bRect = layout->blockBoundingRect(b);
		if( !bRect.isValid() )
			continue;

		if( bf.hasProperty(kPropBoxFootnotes) ) {
			const QVariantList boxFns = bf.property(kPropBoxFootnotes).toList();
			if( !boxFns.isEmpty() ) {
				const qreal probeY = bRect.top() + qMin(bRect.height() * 0.5, 16.0);
				const int pg = qMax(0, static_cast<int>(std::floor(probeY / pageH)));
				for( qsizetype k = 0; k + 1 < boxFns.size(); k += 2 )
					perPage[pg].append({boxFns[k].toInt(), boxFns[k + 1].toString()});
			}
		}

		for( QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it ) {
			const QTextFragment frag = it.fragment();
			if( !frag.isValid() || !frag.charFormat().hasProperty(kPropFootnoteNumber) )
				continue;
			const int num = frag.charFormat().intProperty(kPropFootnoteNumber);
			const QString fnText = frag.charFormat().stringProperty(kPropFootnoteText);
			qreal probeY = bRect.top() + qMin(bRect.height() * 0.5, 12.0);
			if( QTextLayout *bl = b.layout() ) {
				const QTextLine line = bl->lineForTextPosition(frag.position() - b.position());
				if( line.isValid() )
					probeY = bRect.top() + line.y() + line.height() * 0.5;
			}
			const int pg = qMax(0, static_cast<int>(std::floor(probeY / pageH)));
			perPage[pg].append({num, fnText});
		}
	}

	if( perPage.isEmpty() )
		return result;

	const qreal fnPt = qMax(7.5, basePt * 0.85);
	const qreal textW = qMax(40.0, pageW - 8.0);
	QTextCharFormat fnCf;
	fnCf.setFontPointSize(fnPt);
	fnCf.setForeground(QColor(0x44, 0x44, 0x44));
	QTextCharFormat numCf = fnCf;
	numCf.setFontWeight(QFont::DemiBold);

	for( auto it = perPage.constBegin(); it != perPage.constEnd(); ++it ) {
		auto fnDoc = std::make_shared<QTextDocument>();
		fnDoc->setDefaultFont(doc->defaultFont());
		fnDoc->setBaseUrl(doc->baseUrl());
		fnDoc->setDocumentMargin(0.0);
		fnDoc->setTextWidth(textW);

		QTextCursor fnCur(fnDoc.get());
		const QVector<FootnoteEntry> &entries = it.value();
		for( qsizetype idx = 0; idx < entries.size(); ++idx ) {
			if( idx > 0 )
				fnCur.insertBlock();
			QTextBlockFormat fnBf;
			fnBf.setLeftMargin(6.0);
			fnBf.setTopMargin(1.0);
			fnBf.setBottomMargin(idx + 1 == entries.size() ? 2.0 : 1.0);
			fnCur.setBlockFormat(fnBf);
			fnCur.setBlockCharFormat(fnCf);
			fnCur.insertText(QStringLiteral("*%1 ").arg(entries[idx].number), numCf);
			insertInlineFormatted(fnCur, entries[idx].text, fnCf, fnPt, qMax(40.0, textW - 16.0), nullptr, -1, nullptr, 0, nullptr, nullptr);
		}

		QAbstractTextDocumentLayout *fl = fnDoc->documentLayout();
		const qreal docH = fl ? fl->documentSize().height() : fnDoc->size().height();
		MarkdownPreview::PageFootnoteLayout pf;
		pf.sepOffsetY = 6.0;
		pf.docOffsetY = 12.0;
		pf.areaHeight = pf.docOffsetY + docH + 4.0;
		pf.fnDoc = std::move(fnDoc);
		result.insert(it.key(), std::move(pf));
	}
	return result;
}

void drawPageFootnotes(
	QPainter &p,
	const QMap<int, MarkdownPreview::PageFootnoteLayout> &pageFootnotes,
	int pg,
	qreal pageW,
	qreal pageH,
	const QPointF &offset)
{
	auto it = pageFootnotes.constFind(pg);
	if( it == pageFootnotes.constEnd() || !it->fnDoc )
		return;
	const qreal pageBottom = (pg + 1) * pageH;
	const qreal fnTop = pageBottom - it->areaHeight;
	p.save();
	p.translate(offset);
	const qreal sepY = fnTop + it->sepOffsetY;
	const qreal sepW = qMin(pageW * 0.35, 160.0);
	p.setPen(QPen(QColor(0x99, 0x99, 0x99), 1.0));
	p.drawLine(QPointF(4.0, sepY), QPointF(4.0 + sepW, sepY));
	p.translate(4.0, fnTop + it->docOffsetY);
	QAbstractTextDocumentLayout::PaintContext ctx;
	if( QAbstractTextDocumentLayout *fl = it->fnDoc->documentLayout() )
		fl->draw(&p, ctx);
	p.restore();
}

bool applyHeadingKeepWithNextPass(QTextDocument *doc, qreal pageHeightPx)
{
	if( !doc || pageHeightPx <= 1.0 )
		return false;
	QAbstractTextDocumentLayout *layout = doc->documentLayout();
	if( !layout )
		return false;

	auto isPureBlankBlock = [](const QTextBlock &blk) -> bool {
		if( !blk.isValid() )
			return false;
		if( blk.blockFormat().hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth)
			|| blk.blockFormat().boolProperty(kPropHorizontalRule) )
			return false;
		if( !blk.text().trimmed().isEmpty() )
			return false;
		QTextCursor tc(blk);
		if( tc.currentTable() || tc.currentList() )
			return false;
		for( QTextBlock::iterator it = blk.begin(); !it.atEnd(); ++it ) {
			if( it.fragment().charFormat().isImageFormat() )
				return false;
		}
		return true;
	};

	QTextCursor cur(doc);
	(void)doc->pageCount();
	bool changed = false;
	for( QTextBlock b = doc->begin(); b.isValid(); b = b.next() ) {
		const QTextBlockFormat bf = b.blockFormat();
		const bool isHeading = (bf.headingLevel() > 0) || bf.boolProperty(kPropTableCaption);
		const bool isListItem = (b.textList() != nullptr);
		if( (!isHeading && !isListItem) || bf.boolProperty(kPropKeepWithNextBreak) )
			continue;
		QTextBlock nxt;
		if( isHeading ) {
			nxt = b.next();
			while( nxt.isValid() && isPureBlankBlock(nxt) )
				nxt = nxt.next();
		} else {
			//	リスト行の直後に継続行（リスト外のインデント付き本文行）がある場合のみ次ページへ同伴
			QTextBlock cand = b.next();
			if( cand.isValid() && !cand.textList() && cand.blockFormat().indent() > 0 && !isPureBlankBlock(cand) )
				nxt = cand;
		}
		if( !nxt.isValid() )
			continue;

		const QRectF hRect = layout->blockBoundingRect(b);
		const QRectF nRect = layout->blockBoundingRect(nxt);
		if( !hRect.isValid() || !nRect.isValid() )
			continue;
		qreal hProbeY = hRect.top() + qMin(hRect.height() * 0.5, 12.0);
		if( QTextLayout *hl = b.layout(); hl && hl->lineCount() > 0 ) {
			const QTextLine line0 = hl->lineAt(0);
			hProbeY = hRect.top() + line0.y() + line0.height() * 0.5;
		}
		qreal nProbeY = nRect.top() + qMin(nRect.height() * 0.5, 16.0);
		if( QTextLayout *nl = nxt.layout(); nl && nl->lineCount() > 0 ) {
			const QTextLine line0 = nl->lineAt(0);
			nProbeY = nRect.top() + line0.y() + line0.height() * 0.5;
		}
		const int hPage = static_cast<int>(std::floor(hProbeY / pageHeightPx));
		const int nPage = static_cast<int>(std::floor(nProbeY / pageHeightPx));
		//	見出し・リスト行がページ先頭付近にある場合は無限送り防止のためそのまま維持
		const qreal yInPage = hProbeY - hPage * pageHeightPx;
		if( nPage > hPage && yInPage > 24.0 ) {
			QTextBlockFormat nbf = bf;
			nbf.setPageBreakPolicy(QTextFormat::PageBreak_AlwaysBefore);
			nbf.setProperty(kPropKeepWithNextBreak, true);
			cur.setPosition(b.position());
			cur.setBlockFormat(nbf);
			changed = true;
		}
	}
	return changed;
}

void layoutPagesWithKeepAndFootnotes(
	QTextDocument *doc,
	qreal pageW,
	qreal pageH,
	qreal basePt,
	QMap<int, MarkdownPreview::PageFootnoteLayout> &outFootnotes)
{
	outFootnotes.clear();
	if( !doc || pageW <= 1.0 || pageH <= 1.0 )
		return;
	QAbstractTextDocumentLayout *layout = doc->documentLayout();
	if( !layout )
		return;

	clearAutoPageBreaks(doc);

	//	水平線（---）の直後ブロックを必ず次ページ先頭へ押し出す
	//	（QTextEdit 上では PageBreak_AlwaysBefore が効かないケースがあるため topMargin で確実に次ページ先頭へ配置する）
	for( QTextBlock b = doc->begin(); b.isValid(); b = b.next() ) {
		const QTextBlockFormat hrBf = b.blockFormat();
		if( !hrBf.boolProperty(kPropHorizontalRule) && !hrBf.hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth) )
			continue;
		QTextBlock nxt = b.next();
		if( !nxt.isValid() )
			continue;
		(void)doc->pageCount();
		const QRectF hrRect = layout->blockBoundingRect(b);
		qreal hrProbeY = hrRect.top() + qMin(hrRect.height() * 0.5, 12.0);
		if( QTextLayout *hl = b.layout(); hl && hl->lineCount() > 0 ) {
			const QTextLine line0 = hl->lineAt(0);
			hrProbeY = hrRect.top() + line0.y() + line0.height() * 0.5;
		}
		const int hrPage = qMax(0, static_cast<int>(std::floor(hrProbeY / pageH)));

		QTextCursor nc(nxt);
		if( QTextTable *tbl = nc.currentTable() ) {
			QTextTableFormat tf = tbl->format();
			const QRectF nRect = layout->blockBoundingRect(nxt);
			const int nxtPage = qMax(0, static_cast<int>(std::floor(nRect.top() / pageH)));
			if( nxtPage <= hrPage ) {
				const qreal origTop = tf.topMargin();
				const qreal targetY = (hrPage + 1) * pageH + origTop;
				const qreal delta = targetY - nRect.top();
				if( delta > 0.5 ) {
					tf.setProperty(kPropHrOrigTopMargin, origTop);
					tf.setTopMargin(origTop + delta);
					tbl->setFormat(tf);
				}
			}
		} else {
			QTextBlockFormat nbf = nxt.blockFormat();
			const QRectF nRect = layout->blockBoundingRect(nxt);
			qreal nxtTopY = nRect.top();
			if( QTextLayout *nl = nxt.layout(); nl && nl->lineCount() > 0 )
				nxtTopY = nRect.top() + nl->lineAt(0).y();
			const int nxtPage = qMax(0, static_cast<int>(std::floor((nxtTopY + 1.0) / pageH)));
			if( nxtPage <= hrPage ) {
				const qreal origTop = nbf.topMargin();
				const qreal targetY = (hrPage + 1) * pageH + origTop;
				const qreal delta = targetY - nxtTopY;
				if( delta > 0.5 ) {
					nbf.setProperty(kPropHrOrigTopMargin, origTop);
					nbf.setTopMargin(origTop + delta);
					nc.setBlockFormat(nbf);
				}
			}
		}
	}

	for( int pass = 0; pass < 6; ++pass ) {
		bool changed = applyHeadingKeepWithNextPass(doc, pageH);
		(void)doc->pageCount();
		outFootnotes = buildPageFootnoteMap(doc, pageW, pageH, basePt);
		if( !outFootnotes.isEmpty() ) {
			QSet<int> pushedPages;
			for( QTextBlock b = doc->begin(); b.isValid(); b = b.next() ) {
				const QTextBlockFormat bf = b.blockFormat();
				if( bf.boolProperty(kPropFootnoteBlock) || bf.boolProperty(kPropFootnotePageBreak) )
					continue;
				const QRectF bRect = layout->blockBoundingRect(b);
				if( !bRect.isValid() )
					continue;
				qreal probeY = bRect.top() + qMin(bRect.height() * 0.5, 12.0);
				qreal bBottom = bRect.bottom();
				if( QTextLayout *bl = b.layout(); bl && bl->lineCount() > 0 ) {
					const QTextLine line0 = bl->lineAt(0);
					probeY = bRect.top() + line0.y() + line0.height() * 0.5;
					const QTextLine lastLine = bl->lineAt(bl->lineCount() - 1);
					bBottom = bRect.top() + lastLine.y() + lastLine.height();
				}
				const int pg = qMax(0, static_cast<int>(std::floor(probeY / pageH)));
				if( pushedPages.contains(pg) )
					continue;
				auto fnIt = outFootnotes.constFind(pg);
				if( fnIt == outFootnotes.constEnd() )
					continue;
				const qreal limitY = (pg + 1) * pageH - (fnIt->areaHeight + 6.0);
				const qreal yInPage = probeY - pg * pageH;
				if( bBottom > limitY && yInPage > 24.0 ) {
					QTextCursor tc(b);
					if( QTextTable *tbl = tc.currentTable() ) {
						QTextTableFormat tf = tbl->format();
						if( !tf.boolProperty(kPropFootnotePageBreak) ) {
							tf.setPageBreakPolicy(QTextFormat::PageBreak_AlwaysBefore);
							tf.setProperty(kPropFootnotePageBreak, true);
							tbl->setFormat(tf);
							pushedPages.insert(pg);
							changed = true;
						}
					} else {
						QTextBlockFormat nbf = bf;
						nbf.setPageBreakPolicy(QTextFormat::PageBreak_AlwaysBefore);
						nbf.setProperty(kPropFootnotePageBreak, true);
						tc.setBlockFormat(nbf);
						pushedPages.insert(pg);
						changed = true;
					}
				}
			}
		}
		if( !changed )
			break;
	}
	(void)doc->pageCount();
	outFootnotes = buildPageFootnoteMap(doc, pageW, pageH, basePt);
	doc->setModified(false);
}
} // namespace

void MarkdownPreview::syncPageScrollBar()
{
	if( m_inSyncPageScrollBar || !m_pageLayoutMode || m_pageWidthPx <= 0.0 || m_pageHeightPx <= 0.0 )
		return;
	QTextDocument *doc = document();
	if( !doc )
		return;
	m_inSyncPageScrollBar = true;
	const QSignalBlocker selfBlocker(this);
	if( doc->pageSize() != QSizeF(m_pageWidthPx, m_pageHeightPx) )
		doc->setPageSize(QSizeF(m_pageWidthPx, m_pageHeightPx));
	updateTableCaptionAlignments(doc);
	const qreal basePt = doc->defaultFont().pointSizeF() > 0.0 ? doc->defaultFont().pointSizeF() : 10.0;
	layoutPagesWithKeepAndFootnotes(doc, m_pageWidthPx, m_pageHeightPx, basePt, m_pageFootnotes);
	const qreal docH = doc->documentLayout() ? doc->documentLayout()->documentSize().height() : 0.0;
	const int byHeight = (docH > 0.0) ? static_cast<int>(std::ceil(docH / m_pageHeightPx)) : 1;
	const int pages = qMax(1, qMax(doc->pageCount(), byHeight));
	const qreal totalH = qMax(docH, pages * m_pageHeightPx + 4.0);
	if( QScrollBar *sb = verticalScrollBar() ) {
		const int needMax = qMax(0, static_cast<int>(std::ceil(totalH)) - viewport()->height());
		if( sb->maximum() < needMax ) {
			m_inAdjustPageRange = true;
			sb->setRange(0, needMax);
			m_inAdjustPageRange = false;
		}
	}
	if( doc->pageSize() != QSizeF(m_pageWidthPx, m_pageHeightPx) )
		doc->setPageSize(QSizeF(m_pageWidthPx, m_pageHeightPx));
	m_inSyncPageScrollBar = false;
	updatePageCenterMargins();
	viewport()->update();
}

void MarkdownPreview::updatePageCenterMargins()
{
	int leftPad = 0;
	if( m_pageLayoutMode && m_pageWidthPx > 0.0 ) {
		const int fw = frameWidth();
		const int sbW = (verticalScrollBar() && verticalScrollBar()->isVisible())
			? verticalScrollBar()->width() : 0;
		const int availW = width() - fw * 2 - sbW;
		const int pageW = qRound(m_pageWidthPx);
		if( availW > pageW )
			leftPad = (availW - pageW) / 2;
	}
	if( leftPad != m_pageSideMarginLeft || m_pageSideMarginRight != 0 ) {
		m_pageSideMarginLeft = leftPad;
		m_pageSideMarginRight = 0;
		setViewportMargins(leftPad, 0, 0, 0);
		update();
	}
}

void MarkdownPreview::applyPageLayout()
{
	QTextDocument *doc = document();
	if( !doc )
		return;
	if( m_pageLayoutMode ) {
		const qreal screenDpiX = (logicalDpiX() > 0) ? static_cast<qreal>(logicalDpiX()) : 96.0;
		const qreal screenDpiY = (logicalDpiY() > 0) ? static_cast<qreal>(logicalDpiY()) : 96.0;
		const qreal fallbackW = qMax(40.0, 210.0 - m_printMarginLeftMm - m_printMarginRightMm) * screenDpiX / 25.4;
		const qreal fallbackH = qMax(40.0, 297.0 - m_printMarginTopMm - m_printMarginBottomMm) * screenDpiY / 25.4;
		m_pageWidthPx = fallbackW;
		m_pageHeightPx = fallbackH;

		//	print() と同一の QPrinter / QPageLayout から印字可能領域を算出
		QPrinter printer(QPrinter::HighResolution);
		const int lang = QSettings().value(QStringLiteral("language"), 0).toInt();
		const bool isJapanese = (lang == 2)
			|| (lang == 0 && QLocale::system().language() == QLocale::Japanese);
		if( isJapanese )
			printer.setPageSize(QPageSize(QPageSize::A4));
		printer.setPageMargins(
			QMarginsF(m_printMarginLeftMm, m_printMarginTopMm, m_printMarginRightMm, m_printMarginBottomMm),
			QPageLayout::Millimeter);
		const QRect paintPx = printer.pageLayout().paintRectPixels(printer.resolution());
		const qreal devDpiX = (printer.logicalDpiX() > 0) ? static_cast<qreal>(printer.logicalDpiX()) : static_cast<qreal>(printer.resolution());
		const qreal devDpiY = (printer.logicalDpiY() > 0) ? static_cast<qreal>(printer.logicalDpiY()) : static_cast<qreal>(printer.resolution());
		if( paintPx.width() > 0 && paintPx.height() > 0 && devDpiX > 0.0 && devDpiY > 0.0 ) {
			m_pageWidthPx = paintPx.width() / (devDpiX / screenDpiX);
			m_pageHeightPx = paintPx.height() / (devDpiY / screenDpiY);
		}

		setLineWrapMode(QTextEdit::FixedPixelWidth);
		setLineWrapColumnOrWidth(qRound(m_pageWidthPx));
		doc->setPageSize(QSizeF(m_pageWidthPx, m_pageHeightPx));
		syncPageScrollBar();
	} else {
		m_pageWidthPx = 0.0;
		m_pageHeightPx = 0.0;
		m_pageFootnotes.clear();
		clearAutoPageBreaks(doc);
		setLineWrapMode(QTextEdit::WidgetWidth);
		doc->setPageSize(QSizeF());
	}
	m_lastImageMaxWidth = -1;
	updateImageSizes();
	updatePageCenterMargins();
	if( m_pageLayoutMode )
		syncPageScrollBar();
	viewport()->update();
	update();
}

void MarkdownPreview::setPageLayoutMode(bool enabled)
{
	if( m_pageLayoutMode == enabled )
		return;
	m_pageLayoutMode = enabled;
	applyPageLayout();
}

void MarkdownPreview::setPrintMarginsMm(int leftMm, int rightMm, int topMm, int bottomMm)
{
	m_printMarginLeftMm = qBound(0, leftMm, 100);
	m_printMarginRightMm = qBound(0, rightMm, 100);
	m_printMarginTopMm = qBound(0, topMm, 100);
	m_printMarginBottomMm = qBound(0, bottomMm, 100);
	if( m_pageLayoutMode )
		applyPageLayout();
}

void MarkdownPreview::setPrintFontSize(int pointSize)
{
	m_printFontSize = qBound(3, pointSize, 64);
}

void MarkdownPreview::setPrintHeaderFooter(const PrintHeaderFooter &hf)
{
	m_printHF = hf;
}

void MarkdownPreview::updateImageSizes()
{
	if( !m_hasImages )
		return;
	QTextDocument *doc = document();
	if( !doc )
		return;
	const int maxWInt = effectiveMaxImageWidth();
	if( maxWInt <= 0 || maxWInt == m_lastImageMaxWidth )
		return;
	m_lastImageMaxWidth = maxWInt;
	const qreal maxW = static_cast<qreal>(maxWInt);

	const QSignalBlocker blocker(verticalScrollBar());
	QTextCursor cur(doc);
	bool began = false;
	for( QTextBlock b = doc->begin(); b.isValid(); b = b.next() ) {
		for( QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it ) {
			const QTextFragment frag = it.fragment();
			if( !frag.isValid() || !frag.charFormat().isImageFormat() )
				continue;
			QTextImageFormat imgFmt = frag.charFormat().toImageFormat();
			const QImage img = doc->resource(QTextDocument::ImageResource, QUrl(imgFmt.name())).value<QImage>();
			const QSizeF dipSize = img.deviceIndependentSize();
			if( img.isNull() || dipSize.width() <= 0.0 )
				continue;
			const QString wSpec = imgFmt.stringProperty(kPropImgWidthSpec);
			const QString hSpec = imgFmt.stringProperty(kPropImgHeightSpec);
			const QSizeF targetSz = computeImageTargetSize(dipSize, maxW, wSpec, hSpec);
			const qreal targetW = targetSz.width();
			const qreal targetH = targetSz.height();
			if( qAbs(imgFmt.width() - targetW) > 0.5 || qAbs(imgFmt.height() - targetH) > 0.5 ) {
				if( !began ) {
					cur.beginEditBlock();
					began = true;
				}
				imgFmt.setWidth(targetW);
				imgFmt.setHeight(targetH);
				cur.setPosition(frag.position());
				cur.setPosition(frag.position() + frag.length(), QTextCursor::KeepAnchor);
				cur.setCharFormat(imgFmt);
			}
		}
	}
	if( began ) {
		cur.endEditBlock();
		doc->setModified(false);
	}
}

namespace {
QRectF drawRoundedBoxFrames(
	QPainter &p,
	QTextFrame *frame,
	QAbstractTextDocumentLayout *layout,
	const QPointF &offset,
	const QRectF &clipRect)
{
	if( !frame )
		return QRectF();

	QRectF contentRect;
	auto uniteRect = [&](const QRectF &r) {
		if( !r.isValid() || r.isNull() )
			return;
		contentRect = contentRect.isValid() ? contentRect.united(r) : r;
	};

	for( QTextFrame::iterator it = frame->begin(); !it.atEnd(); ++it ) {
		if( QTextFrame *child = it.currentFrame() ) {
			uniteRect(drawRoundedBoxFrames(p, child, layout, offset, clipRect));
		} else {
			const QTextBlock blk = it.currentBlock();
			if( blk.isValid() )
				uniteRect(layout->blockBoundingRect(blk));
		}
	}

	QRectF outerRect = contentRect;
	if( auto *table = dynamic_cast<QTextTable *>(frame) ) {
		const QTextTableFormat tf = table->format();
		const qreal pad = tf.cellPadding();
		const qreal border = tf.border();
		const bool isRoundedBox = tf.boolProperty(kPropBoxRounded);
		if( outerRect.isValid() ) {
			if( isRoundedBox ) {
				const qreal halfPen = kBoxBorderWidth * 0.5;
				const QRectF drawRect = outerRect.adjusted(-pad - halfPen, -pad - halfPen, pad + halfPen, pad + halfPen).translated(offset);
				if( p.isActive() && drawRect.intersects(clipRect) ) {
					const qreal radius = qMin(kBoxRoundRadius, qMin(drawRect.width(), drawRect.height()) * 0.5);
					p.save();
					p.setRenderHint(QPainter::Antialiasing, true);
					p.setBrush(Qt::NoBrush);
					p.setPen(QPen(QColor(0x66, 0x77, 0x88), kBoxBorderWidth));
					p.drawRoundedRect(drawRect, radius, radius);
					p.restore();
				}
				outerRect = outerRect.adjusted(-pad - kBoxBorderWidth, -pad - kBoxBorderWidth, pad + kBoxBorderWidth, pad + kBoxBorderWidth);
			} else if( pad > 0.0 || border > 0.0 ) {
				outerRect = outerRect.adjusted(-pad - border, -pad - border, pad + border, pad + border);
			}
		}
	}
	return outerRect;
}

void drawCustomBlockDecorations(
	QPainter &p,
	QTextDocument *doc,
	const QPointF &offset,
	const QRectF &clipRect,
	const QColor &quoteBg,
	const QColor &codeBg,
	QTextBlock startBlock = QTextBlock(),
	bool drawRoundedBoxes = false)
{
	if( !doc )
		return;
	QAbstractTextDocumentLayout *layout = doc->documentLayout();
	if( !layout )
		return;

	constexpr qreal kPadRight = 10.0;
	constexpr qreal kPadY = 5.0;
	constexpr qreal kBarWidth = 3.0;
	constexpr qreal kPadLeft = kPadY + kBarWidth;	//	縦線の内側に上下と同じ余白を確保
	const QColor quoteBar(0x90, 0xB8, 0xDC);
	const QColor codeBorder(0xDC, 0xDC, 0xDC);
	constexpr qreal kCodePadX = 8.0;

	QTextBlock b = startBlock.isValid() ? startBlock : doc->begin();
	const int startState = b.userState();
	if( startState == kBlockQuote || startState == kBlockCode ) {
		while( b.previous().isValid() && b.previous().userState() == startState )
			b = b.previous();
	}
	while( b.isValid() ) {
		const QRectF bRect = layout->blockBoundingRect(b).translated(offset);
		if( bRect.top() > clipRect.bottom() + 20.0 )
			break;
		const int state = b.userState();
		if( state != kBlockQuote && state != kBlockCode ) {
			b = b.next();
			continue;
		}
		const qreal leftMargin = b.blockFormat().leftMargin();
		QRectF groupRect = bRect;
		b = b.next();
		while( b.isValid() && b.userState() == state ) {
			groupRect = groupRect.united(layout->blockBoundingRect(b).translated(offset));
			b = b.next();
		}
		if( state == kBlockQuote ) {
			QRectF bgRect(
				groupRect.left() + leftMargin - kPadLeft,
				groupRect.top() - kPadY,
				groupRect.width() - leftMargin + kPadLeft + kPadRight,
				groupRect.height() + kPadY * 2.0
			);
			if( bgRect.intersects(clipRect) ) {
				p.fillRect(bgRect, quoteBg);
				p.fillRect(QRectF(bgRect.left(), bgRect.top(), kBarWidth, bgRect.height()), quoteBar);
			}
		} else {
			QRectF bgRect(
				groupRect.left() + leftMargin - kCodePadX,
				groupRect.top() - kPadY,
				groupRect.width() - leftMargin + kCodePadX + kPadRight,
				groupRect.height() + kPadY * 2.0
			);
			if( bgRect.intersects(clipRect) ) {
				p.fillRect(bgRect, codeBg);
				p.setPen(codeBorder);
				p.drawRect(bgRect);
			}
		}
	}

	if( drawRoundedBoxes )
		drawRoundedBoxFrames(p, doc->rootFrame(), layout, offset, clipRect);
}
}

bool MarkdownPreview::event(QEvent *event)
{
	if( event && event->type() == QEvent::Paint && m_pageLayoutMode && m_pageWidthPx > 0.0
		&& m_pageSideMarginLeft > 0 )
	{
		const bool ret = QTextEdit::event(event);
		QPainter p(this);
		const QRect vp = viewport()->geometry();
		const int fw = frameWidth();
		const int innerTop = fw;
		const int innerH = qMax(0, height() - fw * 2);
		const QColor outerBg(0xF0, 0xF2, 0xF5);
		const QColor borderCol(0xC8, 0xD0, 0xDC);
		if( vp.left() > fw ) {
			p.fillRect(QRect(fw, innerTop, vp.left() - fw, innerH), outerBg);
			p.setPen(borderCol);
			p.drawLine(vp.left() - 1, innerTop, vp.left() - 1, innerTop + innerH - 1);
		}
		return ret;
	}
	return QTextEdit::event(event);
}

void MarkdownPreview::paintEvent(QPaintEvent *event)
{
	const qreal scrollX = horizontalScrollBar() ? static_cast<qreal>(horizontalScrollBar()->value()) : 0.0;
	const qreal scrollY = verticalScrollBar() ? static_cast<qreal>(verticalScrollBar()->value()) : 0.0;
	//	ページレイアウトモード：印字可能幅の外側を淡いグレーで塗り分け
	if( m_pageLayoutMode && m_pageWidthPx > 0.0 ) {
		QPainter p(viewport());
		const QRect vr = viewport()->rect();
		const int pageRight = qRound(m_pageWidthPx - scrollX);
		if( pageRight < vr.right() ) {
			p.fillRect(QRect(qMax(0, pageRight), vr.top(), vr.right() - qMax(0, pageRight) + 1, vr.height()), QColor(0xF0, 0xF2, 0xF5));
		}
		if( pageRight >= 0 && pageRight <= vr.right() ) {
			p.setPen(QColor(0xC8, 0xD0, 0xDC));
			p.drawLine(pageRight, vr.top(), pageRight, vr.bottom());
		}
	}
	//	引用・コードブロック背景と [round] 角丸BOX枠を先描きする
	if( QTextDocument *doc = document() ) {
		QPainter p(viewport());
		const QPointF offset(-scrollX, -scrollY);
		const QRectF viewRect(viewport()->rect());
		const QTextBlock firstBlock = cursorForPosition(QPoint(0, 0)).block();
		drawCustomBlockDecorations(p, doc, offset, viewRect, m_quoteBgColor, m_codeBlockBgColor, firstBlock);
	}
	QTextEdit::paintEvent(event);
	//	ページレイアウトモード：各ページ下部の脚注・ページ境界線・ページ番号を重ね描き
	if( m_pageLayoutMode && m_pageWidthPx > 0.0 && m_pageHeightPx > 0.0 ) {
		if( QTextDocument *doc = document() ) {
			if( doc->pageSize() != QSizeF(m_pageWidthPx, m_pageHeightPx) )
				scheduleSyncPageScrollBar();
			QPainter p(viewport());
			const QRect vr = viewport()->rect();
			const int pageRight = qRound(m_pageWidthPx - scrollX);
			const int lineLeft = qMax(0, qRound(-scrollX));
			const int lineRight = qMin(vr.right(), pageRight);
			const qreal docH = doc->documentLayout() ? doc->documentLayout()->documentSize().height() : 0.0;
			const int byHeight = (docH > 0.0) ? static_cast<int>(std::ceil(docH / m_pageHeightPx)) : 1;
			const int pageCount = qMax(1, qMax(doc->pageCount(), byHeight));
			if( !m_pageFootnotes.isEmpty() ) {
				const QPointF fnOffset(-scrollX, -scrollY);
				for( int pg = 0; pg < pageCount; ++pg ) {
					if( !m_pageFootnotes.contains(pg) )
						continue;
					const int pgTop = qRound(pg * m_pageHeightPx - scrollY);
					const int pgBot = qRound((pg + 1) * m_pageHeightPx - scrollY);
					if( pgBot < -10 || pgTop > vr.bottom() + 10 )
						continue;
					drawPageFootnotes(p, m_pageFootnotes, pg, m_pageWidthPx, m_pageHeightPx, fnOffset);
				}
			}
			QPen dashPen(QColor(0x5B, 0x82, 0xB8), 1.0, Qt::DashLine);
			QFont badgeFont = font();
			badgeFont.setPointSizeF(qMax(7.5, badgeFont.pointSizeF() * 0.8));
			p.setFont(badgeFont);
			const QFontMetrics fm(badgeFont);
			auto drawPageBadge = [&](int pg, int badgeBottomY) {
				const QString label = QStringLiteral("Page %1 / %2").arg(pg).arg(pageCount);
				const int tw = fm.horizontalAdvance(label) + 10;
				const int th = fm.height() + 2;
				const int bx = qBound(lineLeft + 4, lineRight - tw - 4, qMax(lineLeft + 4, vr.right() - tw - 4));
				const int by = badgeBottomY - th;
				const QRect badgeRect(bx, by, tw, th);
				p.fillRect(badgeRect, QColor(0xEE, 0xF4, 0xFC, 230));
				p.setPen(QColor(0x5B, 0x82, 0xB8));
				p.drawRect(badgeRect.adjusted(0, 0, -1, -1));
				p.setPen(QColor(0x33, 0x55, 0x88));
				p.drawText(badgeRect, Qt::AlignCenter, label);
			};
			for( int pg = 1; pg <= pageCount; ++pg ) {
				int y = qRound(pg * m_pageHeightPx - scrollY);
				if( y < -24 )
					continue;
				if( y > vr.bottom() + 24 )
					break;
				if( pg == pageCount && y > vr.bottom() - 1 && y <= vr.bottom() + 6 )
					y = vr.bottom() - 1;
				if( lineRight > lineLeft ) {
					p.setPen(dashPen);
					p.drawLine(lineLeft, y, lineRight, y);
				}
				drawPageBadge(pg, y - 2);
			}
		}
	}
	//	カーソル（フォーカス時は赤 2px 点滅、非フォーカス時は黒 2px 幅 I ビーム）
	if( hasKeisenCursor() || hasBoxCursor() ) {
		const QRect r = hasKeisenCursor() ? keisenCaretViewportRect() : boxCaretViewportRect();
		const int h = qMax(4, r.height());
		const QRect caretBounds(r.left() - 2, r.top(), 6, h);
		if( r.height() > 0 && viewport()->rect().intersects(caretBounds) ) {
			QPainter p(viewport());
			const int x = r.left();
			const int y0 = r.top();
			if( hasFocus() ) {
				if( m_caretVisible )
					p.fillRect(x, y0, 2, h, Qt::red);
			} else {
				p.fillRect(x, y0, 2, h, Qt::black);
				p.fillRect(x - 2, y0, 6, 2, Qt::black);
				p.fillRect(x - 2, y0 + h - 2, 6, 2, Qt::black);
			}
		}
	} else if( !textCursor().hasSelection() ) {
		const QRect r = cursorRect();
		const int h = qMax(4, r.height());
		const QRect caretBounds(r.left() - 2, r.top(), 6, h);
		if( r.height() > 0 && viewport()->rect().intersects(caretBounds) ) {
			QPainter p(viewport());
			const int x = r.left();
			const int y0 = r.top();
			if( hasFocus() ) {
				if( m_caretVisible )
					p.fillRect(x, y0, 2, h, Qt::red);
			} else {
				p.fillRect(x, y0, 2, h, Qt::black);
				p.fillRect(x - 2, y0, 6, 2, Qt::black);
				p.fillRect(x - 2, y0 + h - 2, 6, 2, Qt::black);
			}
		}
	}
}

void MarkdownPreview::print(QPagedPaintDevice *printer, qreal baseFontPt, const QString &docFileName) const
{
	if( !printer )
		return;
	QTextDocument *srcDoc = document();
	if( !srcDoc )
		return;

	QPainter p(printer);
	if( !p.isActive() )
		return;

	std::unique_ptr<QTextDocument> printDoc(srcDoc->clone());
	if( !printDoc )
		return;

	//	印刷 / PDF 専用のベースフォントサイズを適用（画面プレビューのフォントサイズから独立させる）
	const qreal srcBasePt = printDoc->defaultFont().pointSizeF() > 0.0 ? printDoc->defaultFont().pointSizeF() : 10.0;
	const qreal targetBasePt = (baseFontPt > 0.0) ? baseFontPt : static_cast<qreal>(m_printFontSize);
	if( qAbs(targetBasePt - srcBasePt) > 0.05 ) {
		const qreal fontScale = targetBasePt / srcBasePt;
		QFont df = printDoc->defaultFont();
		df.setPointSizeF(targetBasePt);
		printDoc->setDefaultFont(df);

		QTextCursor sc(printDoc.get());
		sc.beginEditBlock();
		for( QTextBlock blk = printDoc->begin(); blk.isValid(); blk = blk.next() ) {
			const QTextCharFormat bcf = blk.charFormat();
			if( bcf.fontPointSize() > 0.5 ) {
				QTextCharFormat nbcf = bcf;
				nbcf.setFontPointSize(bcf.fontPointSize() * fontScale);
				sc.setPosition(blk.position());
				sc.setBlockCharFormat(nbcf);
			}
			for( QTextBlock::iterator it = blk.begin(); !it.atEnd(); ++it ) {
				const QTextFragment frag = it.fragment();
				if( !frag.isValid() || frag.charFormat().isImageFormat() )
					continue;
				const QTextCharFormat cf = frag.charFormat();
				if( cf.fontPointSize() > 0.5 ) {
					QTextCharFormat ncf = cf;
					ncf.setFontPointSize(cf.fontPointSize() * fontScale);
					sc.setPosition(frag.position());
					sc.setPosition(frag.position() + frag.length(), QTextCursor::KeepAnchor);
					sc.setCharFormat(ncf);
				}
			}
		}
		sc.endEditBlock();
	}

	const qreal devDpiX = (p.device()->logicalDpiX() > 0) ? p.device()->logicalDpiX() : 96.0;
	const qreal devDpiY = (p.device()->logicalDpiY() > 0) ? p.device()->logicalDpiY() : 96.0;
	const qreal screenDpiX = (logicalDpiX() > 0) ? logicalDpiX() : 96.0;
	const qreal screenDpiY = (logicalDpiY() > 0) ? logicalDpiY() : 96.0;
	const qreal scaleX = devDpiX / screenDpiX;
	const qreal scaleY = devDpiY / screenDpiY;

	//	通常モードで挿入されたインライン脚注ブロックおよびページレイアウト用自動余白を除去し、印刷時は各ページ最下部へ配置する
	removeInlineFootnoteBlocks(printDoc.get());
	clearAutoPageBreaks(printDoc.get());

	//	印刷用ドキュメントでは水平線とその直前・直後の空行を除去し、直後のブロック先頭で改ページする
	{
		auto isHrBlock = [](const QTextBlock &blk) -> bool {
			return blk.isValid()
				&& (blk.blockFormat().hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth)
					|| blk.blockFormat().boolProperty(kPropHorizontalRule));
		};
		auto isPureEmptyBlock = [&](const QTextBlock &blk) -> bool {
			if( !blk.isValid() || isHrBlock(blk) )
				return false;
			if( !blk.text().trimmed().isEmpty() )
				return false;
			QTextCursor tc(blk);
			if( tc.currentTable() || tc.currentList() )
				return false;
			for( QTextBlock::iterator it = blk.begin(); !it.atEnd(); ++it ) {
				if( it.fragment().charFormat().isImageFormat() )
					return false;
			}
			return true;
		};

		//	後ろから走査することで、ブロック削除しても前のイテレーションが壊れない
		for( QTextBlock b = printDoc->lastBlock(); b.isValid(); ) {
			if( !isHrBlock(b) ) {
				b = b.previous();
				continue;
			}
			QTextBlock delStart = b;
			while( delStart.previous().isValid() && isPureEmptyBlock(delStart.previous()) )
				delStart = delStart.previous();
			QTextBlock delEnd = b;
			while( delEnd.next().isValid() && isPureEmptyBlock(delEnd.next()) )
				delEnd = delEnd.next();

			QTextBlock prevBlk = delStart.previous();
			QTextBlock nextBlk = delEnd.next();

			if( nextBlk.isValid() ) {
				QTextCursor nc(nextBlk);
				if( QTextTable *tbl = nc.currentTable() ) {
					QTextTableFormat tf = tbl->format();
					tf.setPageBreakPolicy(QTextFormat::PageBreak_AlwaysBefore);
					tbl->setFormat(tf);
				} else {
					QTextBlockFormat nbf = nextBlk.blockFormat();
					nbf.setPageBreakPolicy(QTextFormat::PageBreak_AlwaysBefore);
					nc.setBlockFormat(nbf);
				}
			}

			QTextCursor rc(printDoc.get());
			bool prevInTable = false;
			if( prevBlk.isValid() ) {
				QTextCursor prevCur(prevBlk);
				prevInTable = (prevCur.currentTable() != nullptr);
			}
			if( prevBlk.isValid() && !prevInTable ) {
				const int startPos = delStart.position() - 1;
				const int endPos = delEnd.position() + qMax(0, delEnd.length() - 1);
				rc.setPosition(startPos);
				rc.setPosition(endPos, QTextCursor::KeepAnchor);
				rc.removeSelectedText();
			} else if( prevBlk.isValid() && prevInTable ) {
				//	直前ブロックがテーブル内の場合はテーブル境界を跨がず、水平線＋後続空行のみ除去または無効化
				if( delEnd != delStart ) {
					rc.setPosition(delStart.position());
					rc.setPosition(delEnd.position() + qMax(0, delEnd.length() - 1), QTextCursor::KeepAnchor);
					rc.removeSelectedText();
				}
				QTextBlockFormat bf = delStart.blockFormat();
				bf.clearProperty(QTextFormat::BlockTrailingHorizontalRulerWidth);
				bf.setTopMargin(0.0);
				bf.setBottomMargin(0.0);
				bf.setPageBreakPolicy(QTextFormat::PageBreak_Auto);
				QTextCharFormat tinyCf;
				tinyCf.setFontPointSize(0.1);
				rc.setPosition(delStart.position());
				rc.setBlockFormat(bf);
				rc.setBlockCharFormat(tinyCf);
			} else if( nextBlk.isValid() ) {
				const QTextBlockFormat savedBf = nextBlk.blockFormat();
				const QTextCharFormat savedCf = nextBlk.charFormat();
				rc.setPosition(0);
				rc.setPosition(nextBlk.position(), QTextCursor::KeepAnchor);
				rc.removeSelectedText();
				rc.setBlockFormat(savedBf);
				rc.setBlockCharFormat(savedCf);
			} else {
				//	文書全体が水平線＋空行のみ
				QTextBlockFormat bf = b.blockFormat();
				bf.clearProperty(QTextFormat::BlockTrailingHorizontalRulerWidth);
				bf.setPageBreakPolicy(QTextFormat::PageBreak_Auto);
				rc.setPosition(b.position());
				rc.setBlockFormat(bf);
			}

			b = prevBlk;
		}
	}

	qreal pageOriginX = 0.0;
	qreal pageOriginY = 0.0;
	QSizeF pageSize(p.viewport().width() / scaleX, p.viewport().height() / scaleY);
	const qreal fullPageH = p.viewport().height() / scaleY;
	if( auto *qp = dynamic_cast<QPrinter *>(printer); qp && qp->fullPage() ) {
		const QMargins mPx = qp->pageLayout().marginsPixels(qp->resolution());
		const qreal bodyW = (p.viewport().width() - mPx.left() - mPx.right()) / scaleX;
		const qreal bodyH = (p.viewport().height() - mPx.top() - mPx.bottom()) / scaleY;
		if( bodyW > 1.0 && bodyH > 1.0 ) {
			pageOriginX = mPx.left() / scaleX;
			pageOriginY = mPx.top() / scaleY;
			pageSize = QSizeF(bodyW, bodyH);
		}
	}
	if( pageSize.width() <= 0.0 || pageSize.height() <= 0.0 )
		return;

	//	印刷ページ幅を超える画像・SVG・BOX・Keisen を縦横比維持で縮小調整
	{
		const qreal maxPrintImgW = qMax(32.0, pageSize.width() - 8.0);
		QTextCursor imgCur(printDoc.get());
		for( QTextBlock blk = printDoc->begin(); blk.isValid(); blk = blk.next() ) {
			for( QTextBlock::iterator it = blk.begin(); !it.atEnd(); ++it ) {
				const QTextFragment frag = it.fragment();
				if( !frag.isValid() || !frag.charFormat().isImageFormat() )
					continue;
				QTextImageFormat imgFmt = frag.charFormat().toImageFormat();
				const QString wSpec = imgFmt.stringProperty(kPropImgWidthSpec);
				const QString hSpec = imgFmt.stringProperty(kPropImgHeightSpec);
				if( !wSpec.isEmpty() || !hSpec.isEmpty() ) {
					const QImage img = printDoc->resource(QTextDocument::ImageResource, QUrl(imgFmt.name())).value<QImage>();
					const QSizeF dipSize = img.deviceIndependentSize();
					if( !img.isNull() && dipSize.width() > 0.0 ) {
						const QSizeF targetSz = computeImageTargetSize(dipSize, maxPrintImgW, wSpec, hSpec);
						if( qAbs(imgFmt.width() - targetSz.width()) > 0.5 || qAbs(imgFmt.height() - targetSz.height()) > 0.5 ) {
							imgFmt.setWidth(targetSz.width());
							imgFmt.setHeight(targetSz.height());
							imgCur.setPosition(frag.position());
							imgCur.setPosition(frag.position() + frag.length(), QTextCursor::KeepAnchor);
							imgCur.setCharFormat(imgFmt);
						}
						continue;
					}
				}
				const qreal w = imgFmt.width();
				const qreal h = imgFmt.height();
				if( w > maxPrintImgW && h > 0.0 ) {
					imgFmt.setWidth(maxPrintImgW);
					imgFmt.setHeight(h * maxPrintImgW / w);
					imgCur.setPosition(frag.position());
					imgCur.setPosition(frag.position() + frag.length(), QTextCursor::KeepAnchor);
					imgCur.setCharFormat(imgFmt);
				}
			}
		}
	}

	//	本文＋脚注は Page Layout Mode と完全に同一の pageSize.height() でページ割りし、
	//	ヘッダ・フッタは上下の余白領域へ描画する（ページ数・改ページ位置の完全一致を保証）
	//	※p.scale(scaleX, scaleY) 内側で QPainter::drawText() するため、二重DPI拡大を防ぐよう pixelSize 指定にする
	const qreal printBasePt = targetBasePt;
	const qreal hfPt = qMax(7.0, printBasePt * 0.85);
	QFont hfFont = printDoc->defaultFont();
	hfFont.setPixelSize(qMax(8, qRound(hfPt * screenDpiY / 72.0)));
	hfFont.setBold(false);
	hfFont.setItalic(false);
	const QFontMetricsF hfFm(hfFont);
	const qreal hfTextH = hfFm.height();
	const bool anyHeaderText = !m_printHF.headerLeft.trimmed().isEmpty()
		|| !m_printHF.headerCenter.trimmed().isEmpty()
		|| !m_printHF.headerRight.trimmed().isEmpty();
	const bool anyFooterText = !m_printHF.footerLeft.trimmed().isEmpty()
		|| !m_printHF.footerCenter.trimmed().isEmpty()
		|| !m_printHF.footerRight.trimmed().isEmpty();
	const bool drawHeader = m_printHF.showHeader && (anyHeaderText || m_printHF.headerLine);
	const bool drawFooter = m_printHF.showFooter && (anyFooterText || m_printHF.footerLine);
	const qreal topMarginPx = pageOriginY;
	const qreal botMarginPx = qMax(0.0, fullPageH - (pageOriginY + pageSize.height()));

	printDoc->setPageSize(pageSize);
	updateTableCaptionAlignments(printDoc.get());
	QMap<int, PageFootnoteLayout> printFootnotes;
	layoutPagesWithKeepAndFootnotes(printDoc.get(), pageSize.width(), pageSize.height(), printBasePt, printFootnotes);

	const int pageCount = qMax(1, printDoc->pageCount());
	int fromPage = 1;
	int toPage = pageCount;
	if( auto *qp = dynamic_cast<QPrinter *>(printer) ) {
		if( qp->fromPage() > 0 )
			fromPage = qBound(1, qp->fromPage(), pageCount);
		if( qp->toPage() > 0 )
			toPage = qBound(fromPage, qp->toPage(), pageCount);
	}

	//	{title} は最初の H1 見出し、なければ拡張子なしファイル名
	QString resolvedTitle;
	for( QTextBlock blk = printDoc->begin(); blk.isValid(); blk = blk.next() ) {
		if( blk.blockFormat().headingLevel() == 1 ) {
			const QString t = blk.text().trimmed();
			if( !t.isEmpty() ) {
				resolvedTitle = t;
				break;
			}
		}
	}
	const QString resolvedFileName = docFileName;
	if( resolvedTitle.isEmpty() && !resolvedFileName.isEmpty() )
		resolvedTitle = QFileInfo(resolvedFileName).completeBaseName();
	const QDateTime now = QDateTime::currentDateTime();
	const QString dateStr = now.toString(QStringLiteral("yyyy-MM-dd"));
	const QString timeStr = now.toString(QStringLiteral("HH:mm"));
	auto expandHf = [&](const QString &tmpl, int pageNum) -> QString {
		if( tmpl.isEmpty() )
			return QString();
		QString s = tmpl;
		s.replace(QStringLiteral("{page}"), QString::number(pageNum));
		s.replace(QStringLiteral("{pages}"), QString::number(pageCount));
		s.replace(QStringLiteral("{title}"), resolvedTitle);
		s.replace(QStringLiteral("{filename}"), resolvedFileName);
		s.replace(QStringLiteral("{date}"), dateStr);
		s.replace(QStringLiteral("{time}"), timeStr);
		return s;
	};

	QAbstractTextDocumentLayout *layout = printDoc->documentLayout();
	for( int page = fromPage; page <= toPage; ++page ) {
		if( page > fromPage )
			printer->newPage();
		p.save();
		p.scale(scaleX, scaleY);

		const bool showHfThisPage = !(m_printHF.skipFirstPage && page == 1);
		if( drawHeader && showHfThisPage && topMarginPx > 2.0 ) {
			p.save();
			p.setFont(hfFont);
			p.setPen(QColor(0x55, 0x55, 0x55));
			const qreal lineGap = m_printHF.headerLine ? 6.0 : 4.0;
			const qreal textTop = qMax(2.0, pageOriginY - hfTextH - lineGap);
			const QRectF hRect(pageOriginX, textTop, pageSize.width(), hfTextH);
			const QString hl = expandHf(m_printHF.headerLeft, page);
			const QString hc = expandHf(m_printHF.headerCenter, page);
			const QString hr = expandHf(m_printHF.headerRight, page);
			if( !hl.isEmpty() ) p.drawText(hRect, Qt::AlignLeft | Qt::AlignVCenter, hl);
			if( !hc.isEmpty() ) p.drawText(hRect, Qt::AlignHCenter | Qt::AlignVCenter, hc);
			if( !hr.isEmpty() ) p.drawText(hRect, Qt::AlignRight | Qt::AlignVCenter, hr);
			if( m_printHF.headerLine ) {
				const qreal ly = textTop + hfTextH + 2.0;
				p.setPen(QPen(QColor(0xCC, 0xCC, 0xCC), 0.75));
				p.drawLine(QPointF(pageOriginX, ly), QPointF(pageOriginX + pageSize.width(), ly));
			}
			p.restore();
		}

		if( drawFooter && showHfThisPage && botMarginPx > 2.0 ) {
			p.save();
			p.setFont(hfFont);
			p.setPen(QColor(0x55, 0x55, 0x55));
			const qreal bodyBottom = pageOriginY + pageSize.height();
			const qreal lineGap = m_printHF.footerLine ? 6.0 : 4.0;
			const qreal textTop = qMin(fullPageH - hfTextH - 2.0, bodyBottom + lineGap);
			if( m_printHF.footerLine ) {
				const qreal ly = textTop - 2.0;
				p.setPen(QPen(QColor(0xCC, 0xCC, 0xCC), 0.75));
				p.drawLine(QPointF(pageOriginX, ly), QPointF(pageOriginX + pageSize.width(), ly));
				p.setPen(QColor(0x55, 0x55, 0x55));
			}
			const QRectF fRect(pageOriginX, textTop, pageSize.width(), hfTextH);
			const QString fl = expandHf(m_printHF.footerLeft, page);
			const QString fc = expandHf(m_printHF.footerCenter, page);
			const QString fr = expandHf(m_printHF.footerRight, page);
			if( !fl.isEmpty() ) p.drawText(fRect, Qt::AlignLeft | Qt::AlignVCenter, fl);
			if( !fc.isEmpty() ) p.drawText(fRect, Qt::AlignHCenter | Qt::AlignVCenter, fc);
			if( !fr.isEmpty() ) p.drawText(fRect, Qt::AlignRight | Qt::AlignVCenter, fr);
			p.restore();
		}

		//	本文＋ページ最下部脚注を [pageOriginX..+W, pageOriginY..+H] 内に描画
		p.save();
		const qreal pageTop = (page - 1) * pageSize.height();
		const QRectF pageClip(0.0, pageTop, pageSize.width(), pageSize.height());
		p.translate(pageOriginX, pageOriginY - pageTop);
		p.setClipRect(pageClip);
		drawCustomBlockDecorations(p, printDoc.get(), QPointF(0.0, 0.0), pageClip, m_quoteBgColor, m_codeBlockBgColor);
		QAbstractTextDocumentLayout::PaintContext ctx;
		ctx.clip = pageClip;
		if( layout )
			layout->draw(&p, ctx);
		drawPageFootnotes(p, printFootnotes, page - 1, pageSize.width(), pageSize.height(), QPointF(0.0, 0.0));
		p.restore();

		p.restore();
	}
}

void MarkdownPreview::scrollToSourceLine(int srcLine, qreal subLineFrac)
{
	QScrollBar *sb = verticalScrollBar();
	if( !sb || m_srcLineToBlock.isEmpty() )
		return;
	QTextDocument *doc = document();
	QAbstractTextDocumentLayout *layout = doc ? doc->documentLayout() : nullptr;
	if( !layout )
		return;

	srcLine = qBound(0, srcLine, static_cast<int>(m_srcLineToBlock.size()) - 1);
	int bn = m_srcLineToBlock[srcLine];
	if( bn < 0 ) {
		for( int i = srcLine + 1; i < m_srcLineToBlock.size(); ++i ) {
			if( m_srcLineToBlock[i] >= 0 ) {
				bn = m_srcLineToBlock[i];
				subLineFrac = 0.0;
				break;
			}
		}
	}
	if( bn < 0 ) {
		for( int i = srcLine - 1; i >= 0; --i ) {
			if( m_srcLineToBlock[i] >= 0 ) {
				bn = m_srcLineToBlock[i];
				subLineFrac = 1.0;
				break;
			}
		}
	}
	if( bn < 0 )
		return;

	const QTextBlock b = doc->findBlockByNumber(bn);
	if( !b.isValid() )
		return;
	const QRectF rect = layout->blockBoundingRect(b);
	const int targetY = qRound(rect.top() + rect.height() * qBound(0.0, subLineFrac, 1.0));
	sb->setValue(qBound(sb->minimum(), targetY, sb->maximum()));
}

bool MarkdownPreview::jumpToHeadingAnchor(const QString &anchor)
{
	const QString target = QUrl::fromPercentEncoding(anchor.toUtf8()).trimmed();
	if( target.isEmpty() )
		return false;
	QTextDocument *doc = document();
	if( !doc )
		return false;

	auto normalizeSlug = [](const QString &s) -> QString {
		QString out;
		out.reserve(s.size());
		bool prevDash = false;
		for( const QChar ch : s.trimmed().toLower() ) {
			if( ch.isSpace() || ch == QChar('-') ) {
				if( !out.isEmpty() && !prevDash ) {
					out.append(QChar('-'));
					prevDash = true;
				}
			} else if( ch.isLetterOrNumber() || ch == QChar('_') ) {
				out.append(ch);
				prevDash = false;
			}
		}
		if( out.endsWith(QChar('-')) )
			out.chop(1);
		return out;
	};

	const QString targetSlug = normalizeSlug(target);
	QTextBlock exactBlock;
	QTextBlock slugBlock;
	for( QTextBlock b = doc->begin(); b.isValid(); b = b.next() ) {
		if( b.blockFormat().headingLevel() <= 0 )
			continue;
		const QString headingText = b.text().trimmed();
		if( headingText.compare(target, Qt::CaseInsensitive) == 0 ) {
			exactBlock = b;
			break;
		}
		if( !slugBlock.isValid() && !targetSlug.isEmpty() && normalizeSlug(headingText) == targetSlug )
			slugBlock = b;
	}

	const QTextBlock dest = exactBlock.isValid() ? exactBlock : slugBlock;
	if( !dest.isValid() )
		return false;

	clearKeisenCursor();
	clearBoxCursor();
	QTextCursor cur(dest);
	setTextCursor(cur);
	if( QScrollBar *sb = verticalScrollBar() ) {
		if( QAbstractTextDocumentLayout *layout = doc->documentLayout() ) {
			const QRectF rect = layout->blockBoundingRect(dest);
			const int targetY = qRound(rect.top());
			sb->setValue(qBound(sb->minimum(), targetY, sb->maximum()));
		}
	}
	viewport()->update();
	return true;
}

bool MarkdownPreview::topSourceLine(int &outLine, qreal &outFrac) const
{
	QScrollBar *sb = verticalScrollBar();
	if( !sb || m_blockToSrcLine.isEmpty() )
		return false;
	QTextDocument *doc = document();
	QAbstractTextDocumentLayout *layout = doc ? doc->documentLayout() : nullptr;
	if( !layout )
		return false;

	const qreal scrollY = sb->value();
	const QTextBlock b = cursorForPosition(QPoint(0, 0)).block();
	if( !b.isValid() )
		return false;
	const int bn = b.blockNumber();
	if( bn < 0 || bn >= m_blockToSrcLine.size() )
		return false;

	const QRectF rect = layout->blockBoundingRect(b);
	outLine = m_blockToSrcLine[bn];
	outFrac = (rect.height() > 0.0)
		? qBound(0.0, (scrollY - rect.top()) / rect.height(), 1.0)
		: 0.0;
	return true;
}

int MarkdownPreview::srcToPrvPosInternal(int srcPos, bool *outInTrailing) const
{
	if( outInTrailing )
		*outInTrailing = false;
	if( m_syncSpans.isEmpty() )
		return 0;
	auto it = std::upper_bound(m_syncSpans.begin(), m_syncSpans.end(), srcPos,
		[](int pos, const SyncSpan &s) { return pos < s.srcPos; });
	if( it == m_syncSpans.begin() )
		return m_syncSpans.front().prvPos;
	const SyncSpan &prev = *(it - 1);
	if( srcPos <= prev.srcPos + prev.len )
		return prev.prvPos + (srcPos - prev.srcPos);
	if( prev.srcTrailing > 0 && srcPos <= prev.srcPos + prev.len + prev.srcTrailing ) {
		if( outInTrailing )
			*outInTrailing = true;
		return prev.prvPos + prev.len;
	}
	if( it != m_syncSpans.end() )
		return it->prvPos;
	return prev.prvPos + prev.len;
}

int MarkdownPreview::srcToPrvPos(int srcPos) const
{
	return srcToPrvPosInternal(srcPos);
}

int MarkdownPreview::cursorSrcPos(const QTextCursor &pc) const
{
	if( !pc.hasSelection() && hasKeisenCursor() )
		return m_keisenCursorSrcPos;
	if( !pc.hasSelection() && hasBoxCursor() )
		return m_boxCursorSrcPos;
	if( !pc.hasSelection() && m_clampedPrvPos >= 0 && pc.position() == m_clampedPrvPos && m_clampedSrcPos >= 0 )
		return m_clampedSrcPos;
	return prvToSrcPos(pc.position());
}

int MarkdownPreview::prvToSrcPos(int prvPos) const
{
	if( m_syncSpans.isEmpty() )
		return 0;
	auto it = std::upper_bound(m_syncSpans.begin(), m_syncSpans.end(), prvPos,
		[](int pos, const SyncSpan &s) { return pos < s.prvPos; });
	if( it == m_syncSpans.begin() )
		return m_syncSpans.front().srcPos;
	const SyncSpan &prev = *(it - 1);
	if( prev.prvPos == prvPos && (it - 1) != m_syncSpans.begin() ) {
		const SyncSpan &before = *(it - 2);
		if( before.len > 0 && before.prvPos + before.len == prvPos && before.depth > prev.depth )
			return before.srcPos + before.len;
	}
	if( prvPos <= prev.prvPos + prev.len )
		return prev.srcPos + (prvPos - prev.prvPos);
	if( it != m_syncSpans.end() )
		return it->srcPos;
	return prev.srcPos + prev.len;
}

int MarkdownPreview::currentSrcPos() const
{
	return cursorSrcPos(textCursor());
}

bool MarkdownPreview::hasKeisenCursor() const
{
	return m_keisenCursorBlockIdx >= 0
		&& m_keisenCursorBlockIdx < m_keisenBlocks.size()
		&& m_keisenCursorRow >= 0
		&& m_keisenCursorRow < m_keisenBlocks[m_keisenCursorBlockIdx].lineCharX.size()
		&& m_keisenCursorCol >= 0
		&& m_keisenCursorCol < m_keisenBlocks[m_keisenCursorBlockIdx].lineCharX[m_keisenCursorRow].size();
}

void MarkdownPreview::clearKeisenCursor()
{
	m_keisenCursorBlockIdx = -1;
	m_keisenCursorRow = -1;
	m_keisenCursorCol = -1;
	m_keisenCursorSrcPos = -1;
}

QRectF MarkdownPreview::keisenImageViewportRect(const KeisenBlockInfo &kb) const
{
	QTextDocument *doc = document();
	if( !doc || kb.blockNumber < 0 || kb.blockNumber >= doc->blockCount() || kb.prvPos < 0 )
		return QRectF();
	const QTextBlock blk = doc->findBlockByNumber(kb.blockNumber);
	if( !blk.isValid() )
		return QRectF();
	qreal dispW = static_cast<qreal>(kb.imgWidth);
	qreal dispH = static_cast<qreal>(kb.imgHeight);
	for( QTextBlock::iterator it = blk.begin(); !it.atEnd(); ++it ) {
		const QTextFragment frag = it.fragment();
		if( frag.isValid() && frag.charFormat().isImageFormat() ) {
			const QTextImageFormat fmt = frag.charFormat().toImageFormat();
			if( fmt.width() > 0.0 ) dispW = fmt.width();
			if( fmt.height() > 0.0 ) dispH = fmt.height();
			break;
		}
	}
	QTextCursor c(doc);
	c.setPosition(qBound(0, kb.prvPos, qMax(0, doc->characterCount() - 1)));
	const QRect cr = cursorRect(c);
	return QRectF(cr.left(), cr.top(), dispW, dispH);
}

QRect MarkdownPreview::keisenCaretViewportRect() const
{
	if( !hasKeisenCursor() )
		return QRect();
	const KeisenBlockInfo &kb = m_keisenBlocks[m_keisenCursorBlockIdx];
	const QRectF imgR = keisenImageViewportRect(kb);
	if( !imgR.isValid() || kb.imgWidth <= 0 || kb.imgHeight <= 0 )
		return QRect();
	const qreal scaleX = imgR.width() / kb.imgWidth;
	const qreal scaleY = imgR.height() / kb.imgHeight;
	const int x = qRound(imgR.left() + kb.lineCharX[m_keisenCursorRow][m_keisenCursorCol] * scaleX);
	const int y = qRound(imgR.top() + (m_keisenCursorRow * kb.lineHeight) * scaleY);
	const int h = qMax(4, qRound(kb.lineHeight * scaleY));
	return QRect(x, y, 2, h);
}

void MarkdownPreview::shiftKeisenBlocks(int afterPrvPos, int deltaPrv, int deltaSrc, int deltaBlocks)
{
	if( deltaPrv == 0 && deltaSrc == 0 && deltaBlocks == 0 )
		return;
	for( KeisenBlockInfo &kb : m_keisenBlocks ) {
		if( kb.prvPos > afterPrvPos ) {
			kb.prvPos += deltaPrv;
			kb.blockNumber += deltaBlocks;
			for( int &sp : kb.lineStartSrcPos )
				sp += deltaSrc;
		}
	}
	if( hasKeisenCursor() )
		m_keisenCursorSrcPos = m_keisenBlocks[m_keisenCursorBlockIdx].lineStartSrcPos[m_keisenCursorRow] + m_keisenCursorCol;
}

bool MarkdownPreview::hasBoxCursor() const
{
	return m_boxCursorBlockIdx >= 0
		&& m_boxCursorBlockIdx < m_boxBlocks.size()
		&& m_boxBlocks[m_boxCursorBlockIdx].boxDoc != nullptr
		&& m_boxCursorDocPos >= 0;
}

void MarkdownPreview::clearBoxCursor()
{
	m_boxCursorBlockIdx = -1;
	m_boxCursorDocPos = -1;
	m_boxCursorSrcPos = -1;
}

QRectF MarkdownPreview::boxImageViewportRect(const BoxBlockInfo &bb) const
{
	QTextDocument *doc = document();
	if( !doc || bb.blockNumber < 0 || bb.blockNumber >= doc->blockCount() || bb.prvPos < 0 )
		return QRectF();
	const QTextBlock blk = doc->findBlockByNumber(bb.blockNumber);
	if( !blk.isValid() )
		return QRectF();
	qreal dispW = bb.logW;
	qreal dispH = bb.logH;
	for( QTextBlock::iterator it = blk.begin(); !it.atEnd(); ++it ) {
		const QTextFragment frag = it.fragment();
		if( frag.isValid() && frag.charFormat().isImageFormat() ) {
			const QTextImageFormat fmt = frag.charFormat().toImageFormat();
			if( fmt.width() > 0.0 ) dispW = fmt.width();
			if( fmt.height() > 0.0 ) dispH = fmt.height();
			break;
		}
	}
	QTextCursor c(doc);
	c.setPosition(qBound(0, bb.prvPos, qMax(0, doc->characterCount() - 1)));
	const QRect cr = cursorRect(c);
	return QRectF(cr.left(), cr.top(), dispW, dispH);
}

QRect MarkdownPreview::boxCaretViewportRect() const
{
	if( !hasBoxCursor() )
		return QRect();
	const BoxBlockInfo &bb = m_boxBlocks[m_boxCursorBlockIdx];
	QTextDocument *bdoc = bb.boxDoc.get();
	QAbstractTextDocumentLayout *bl = bdoc ? bdoc->documentLayout() : nullptr;
	if( !bdoc || !bl )
		return QRect();
	const QRectF imgR = boxImageViewportRect(bb);
	if( !imgR.isValid() || bb.logW <= 0.0 || bb.logH <= 0.0 )
		return QRect();
	const int docPos = qBound(0, m_boxCursorDocPos, qMax(0, bdoc->characterCount() - 1));
	const QTextBlock blk = bdoc->findBlock(docPos);
	if( !blk.isValid() )
		return QRect();
	const QRectF br = bl->blockBoundingRect(blk);
	const int rel = docPos - blk.position();
	QTextLayout *tl = blk.layout();
	const QTextLine line = tl ? tl->lineForTextPosition(rel) : QTextLine();
	const qreal lx = br.left() + (line.isValid() ? line.cursorToX(rel) : 0.0);
	const qreal ly = br.top() + (line.isValid() ? line.y() : 0.0);
	const qreal lh = (line.isValid() && line.height() > 0.0) ? line.height() : qMax(12.0, br.height());
	const qreal scaleX = imgR.width() / bb.logW;
	const qreal scaleY = imgR.height() / bb.logH;
	const int x = qRound(imgR.left() + lx * scaleX);
	const int y = qRound(imgR.top() + ly * scaleY);
	const int h = qMax(4, qRound(lh * scaleY));
	return QRect(x, y, 2, h);
}

void MarkdownPreview::shiftBoxBlocks(int afterPrvPos, int deltaPrv, int deltaSrc, int deltaBlocks)
{
	if( deltaPrv == 0 && deltaSrc == 0 && deltaBlocks == 0 )
		return;
	for( BoxBlockInfo &bb : m_boxBlocks ) {
		if( bb.prvPos > afterPrvPos ) {
			bb.prvPos += deltaPrv;
			bb.blockNumber += deltaBlocks;
			bb.startSrcPos += deltaSrc;
			bb.endSrcPos += deltaSrc;
			for( SyncSpan &sp : bb.syncSpans )
				sp.srcPos += deltaSrc;
		}
	}
	if( hasBoxCursor() && m_boxBlocks[m_boxCursorBlockIdx].prvPos > afterPrvPos )
		m_boxCursorSrcPos += deltaSrc;
}

void MarkdownPreview::setCursorFromSrcPos(int srcPos, int srcAnchor)
{
	m_clampedPrvPos = -1;
	m_clampedSrcPos = -1;
	clearKeisenCursor();
	clearBoxCursor();
	if( m_async ) {
		m_async->hasPendingCursor = true;
		m_async->pendingSrcPos = srcPos;
		m_async->pendingSrcAnchor = srcAnchor;
		return;
	}
	QTextDocument *doc = document();
	if( !doc || m_syncSpans.isEmpty() )
		return;
	const int maxPos = qMax(0, doc->characterCount() - 1);
	const bool hasSel = (srcAnchor >= 0 && srcAnchor != srcPos);
	if( !hasSel ) {
		for( int idx = 0; idx < m_keisenBlocks.size(); ++idx ) {
			const KeisenBlockInfo &kb = m_keisenBlocks[idx];
			for( int r = 0; r < kb.lineStartSrcPos.size() && r < kb.lineCharX.size(); ++r ) {
				const int lineStart = kb.lineStartSrcPos[r];
				const int lineLen = static_cast<int>(kb.lineCharX[r].size()) - 1;
				if( srcPos >= lineStart && srcPos <= lineStart + lineLen ) {
					m_keisenCursorBlockIdx = idx;
					m_keisenCursorRow = r;
					m_keisenCursorCol = srcPos - lineStart;
					m_keisenCursorSrcPos = srcPos;
					const QSignalBlocker blocker(this);
					const QSignalBlocker sbBlocker(verticalScrollBar());
					QTextCursor cur = textCursor();
					cur.setPosition(qBound(0, kb.prvPos, maxPos));
					setTextCursor(cur);
					viewport()->update();
					return;
				}
			}
		}
		for( int idx = 0; idx < m_boxBlocks.size(); ++idx ) {
			const BoxBlockInfo &bb = m_boxBlocks[idx];
			if( !bb.boxDoc || bb.syncSpans.isEmpty() )
				continue;
			if( srcPos >= bb.startSrcPos && srcPos <= bb.endSrcPos ) {
				auto it = std::upper_bound(bb.syncSpans.begin(), bb.syncSpans.end(), srcPos,
					[](int pos, const SyncSpan &s) { return pos < s.srcPos; });
				int docPos = 0;
				if( it == bb.syncSpans.begin() ) {
					docPos = bb.syncSpans.front().prvPos;
				} else {
					const SyncSpan &prev = *(it - 1);
					if( srcPos <= prev.srcPos + prev.len )
						docPos = prev.prvPos + (srcPos - prev.srcPos);
					else if( prev.srcTrailing > 0 && srcPos <= prev.srcPos + prev.len + prev.srcTrailing )
						docPos = prev.prvPos + prev.len;
					else if( it != bb.syncSpans.end() )
						docPos = it->prvPos;
					else
						docPos = prev.prvPos + prev.len;
				}
				const int maxDocPos = qMin(
					bb.syncSpans.last().prvPos + bb.syncSpans.last().len,
					qMax(0, bb.boxDoc->characterCount() - 1));
				m_boxCursorBlockIdx = idx;
				m_boxCursorDocPos = qBound(0, docPos, maxDocPos);
				m_boxCursorSrcPos = srcPos;
				const QSignalBlocker blocker(this);
				const QSignalBlocker sbBlocker(verticalScrollBar());
				QTextCursor cur = textCursor();
				cur.setPosition(qBound(0, bb.prvPos, maxPos));
				setTextCursor(cur);
				viewport()->update();
				return;
			}
		}
	}
	bool inTrailing = false;
	const int prvPos = qBound(0, srcToPrvPosInternal(srcPos, &inTrailing), maxPos);
	const QSignalBlocker blocker(this);
	const QSignalBlocker sbBlocker(verticalScrollBar());
	QTextCursor cur = textCursor();
	if( hasSel ) {
		const int prvAnchor = qBound(0, srcToPrvPos(srcAnchor), maxPos);
		cur.setPosition(prvAnchor);
		cur.setPosition(prvPos, QTextCursor::KeepAnchor);
	} else {
		cur.setPosition(prvPos);
		if( inTrailing ) {
			m_clampedPrvPos = prvPos;
			m_clampedSrcPos = srcPos;
		}
	}
	setTextCursor(cur);
	viewport()->update();
}

//	表キャプション／フッタ行（先頭 0〜3 個の空白 + "Table:" + テキスト、大文字小文字不問）を判定
bool parseTableCaptionLine(const QString &line, QString &outText, int *outTextCol = nullptr)
{
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') )
		++i;
	const QStringView rest = QStringView(line).mid(i);
	if( !rest.startsWith(u"Table:", Qt::CaseInsensitive) )
		return false;
	qsizetype p = i + 6;	//	"Table:"
	while( p < line.size() && line[p].isSpace() )
		++p;
	qsizetype end = line.size();
	while( end > p && line[end - 1].isSpace() )
		--end;
	outText = line.mid(p, end - p);
	if( outTextCol )
		*outTextCol = static_cast<int>(p);
	return !outText.isEmpty();
}

//	startLn から始まる連続 GFM 行（複数行ヘッダ対応）の直後にセパレータ行（|---|）があればその行番号を返す
int findGfmTableSepLine(const QStringList &lines, int startLn, QVector<Qt::Alignment> *outAligns = nullptr)
{
	const int nLines = static_cast<int>(lines.size());
	if( startLn < 0 || startLn + 1 >= nLines )
		return -1;
	QStringList dummyCells;
	if( !parseGfmTableRow(lines[startLn], dummyCells) )
		return -1;
	QVector<Qt::Alignment> aligns;
	if( parseGfmTableSeparator(lines[startLn], aligns) )
		return -1;
	const int maxScan = qMin(nLines - 1, startLn + 10);
	for( int ln = startLn + 1; ln <= maxScan; ++ln ) {
		if( parseGfmTableSeparator(lines[ln], aligns) ) {
			if( outAligns )
				*outAligns = std::move(aligns);
			return ln;
		}
		if( !parseGfmTableRow(lines[ln], dummyCells) )
			return -1;
	}
	return -1;
}

bool isTableStartAt(const QStringList &lines, int ln)
{
	const int nLines = static_cast<int>(lines.size());
	if( ln < 0 || ln >= nLines )
		return false;
	if( isCsvFence(lines[ln]) )
		return true;
	return findGfmTableSepLine(lines, ln) > ln;
}

void insertTableCaptionBlock(
	QTextCursor &cursor,
	const QString &captionText,
	bool isTopCaption,
	ParseState &st,
	int srcLine,
	int textSrcPos,
	QVector<int> &srcLineToBlock,
	QVector<int> &blockToSrcLine,
	QVector<MarkdownPreview::SyncSpan> *spans)
{
	if( st.inQuote ) {
		st.inQuote = false;
		finishBlockMarginIfNeeded(cursor, kBlockQuote);
	}
	st.activeListIndent = 0;
	st.listNum = 0;
	if( st.hasEmittedBlock )
		cursor.insertBlock();
	st.hasEmittedBlock = true;
	st.lastLineEmitted = true;
	if( QTextList *curList = cursor.currentList() )
		curList->remove(cursor.block());

	QTextBlockFormat bf;
	if( isTopCaption ) {
		bf.setTopMargin(6.0);
		bf.setBottomMargin(2.0);
		bf.setProperty(kPropTableCaption, true);
	} else {
		bf.setTopMargin(2.0);
		bf.setBottomMargin(6.0);
	}
	QTextCharFormat cf;
	if( isTopCaption ) {
		cf.setFontPointSize(qMax(7.5, st.basePt * 0.92));
		cf.setFontWeight(QFont::DemiBold);
	} else {
		cf.setFontPointSize(qMax(7.5, st.basePt * 0.88));
		cf.setForeground(QColor(0x70, 0x70, 0x70));
	}
	cursor.setBlockFormat(bf);
	cursor.setBlockCharFormat(cf);
	cursor.block().setUserState(kBlockNormal);

	const qsizetype spansBefore = spans ? spans->size() : 0;
	const int prvStart = cursor.position();
	QVector<FootnoteEntry> *fns = st.footnotes();
	const qsizetype fnBefore = fns ? fns->size() : 0;
	insertInlineFormatted(cursor, captionText, cf, cf.fontPointSize(), st.maxImgWidth, &st.hasImages, textSrcPos, spans, 0, fns, st.footnoteCounter(), &st.cssRules);
	if( fns && fns->size() > fnBefore && st.footnoteSrcLines && srcLine >= 0 )
		st.footnoteSrcLines->insert(srcLine);
	if( spans && textSrcPos >= 0 && spans->size() == spansBefore )
		spans->push_back({textSrcPos, prvStart, 0});

	const int bn = cursor.block().blockNumber();
	if( srcLine >= 0 ) {
		if( srcLine < srcLineToBlock.size() )
			srcLineToBlock[srcLine] = bn;
		if( blockToSrcLine.size() <= bn )
			blockToSrcLine.resize(bn + 1, srcLine);
		blockToSrcLine[bn] = srcLine;
	}
}

void insertStyledTable(
	QTextCursor &cursor,
	const QList<QStringList> &rows,
	const QVector<int> &rowSrcLines,
	const QVector<int> &rowStartPos,
	const QList<QVector<int>> &rowCellCols,
	const QList<QVector<int>> &rowCellRawEnds,
	const QVector<Qt::Alignment> &aligns,
	ParseState &st,
	QVector<int> &srcLineToBlock,
	QVector<int> &blockToSrcLine,
	QVector<MarkdownPreview::SyncSpan> *spans,
	int headerRows = 1,
	const QString &widthSpec = QString(),
	bool hasTopCaption = false,
	bool hasBottomFooter = false)
{
	if( rows.isEmpty() )
		return;
	int maxCols = 0;
	for( const QStringList &r : rows )
		maxCols = qMax(maxCols, static_cast<int>(r.size()));
	if( maxCols <= 0 )
		return;

	if( st.inQuote ) {
		st.inQuote = false;
		finishBlockMarginIfNeeded(cursor, kBlockQuote);
	}
	st.activeListIndent = 0;
	if( QTextList *curList = cursor.currentList() ) {
		if( st.hasEmittedBlock )
			cursor.insertBlock();
		curList->remove(cursor.block());
	}

	QTextTableFormat tableFmt;
	tableFmt.setBorder(1.0);
	tableFmt.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
	tableFmt.setBorderBrush(QColor(0xB8, 0xC4, 0xD0));
	tableFmt.setBorderCollapse(true);
	tableFmt.setCellPadding(5.0);
	tableFmt.setCellSpacing(0.0);
	tableFmt.setTopMargin(hasTopCaption ? 2.0 : 6.0);
	tableFmt.setBottomMargin(hasBottomFooter ? 2.0 : 6.0);
	if( !widthSpec.isEmpty() ) {
		const QString ws = widthSpec.trimmed().toLower();
		bool ok = false;
		if( ws.endsWith(QChar('%')) ) {
			const qreal pct = ws.left(ws.size() - 1).trimmed().toDouble(&ok);
			if( ok && pct > 0.0 )
				tableFmt.setWidth(QTextLength(QTextLength::PercentageLength, qBound(1.0, pct, 100.0)));
		} else if( ws.endsWith(QStringLiteral("px")) ) {
			const qreal px = ws.left(ws.size() - 2).trimmed().toDouble(&ok);
			if( ok && px > 0.0 )
				tableFmt.setWidth(QTextLength(QTextLength::FixedLength, qBound(16.0, px, 4096.0)));
		} else if( ws.endsWith(QStringLiteral("pt")) ) {
			const qreal pt = ws.left(ws.size() - 2).trimmed().toDouble(&ok);
			if( ok && pt > 0.0 )
				tableFmt.setWidth(QTextLength(QTextLength::FixedLength, qBound(16.0, pt * 96.0 / 72.0, 4096.0)));
		} else {
			const qreal px = ws.toDouble(&ok);
			if( ok && px > 0.0 )
				tableFmt.setWidth(QTextLength(QTextLength::FixedLength, qBound(16.0, px, 4096.0)));
		}
	}

	QTextTable *table = cursor.insertTable(static_cast<int>(rows.size()), maxCols, tableFmt);
	if( !table )
		return;

	static const QRegularExpression kNumberRe(QStringLiteral(R"(^[+-]?(\d+\.\d*|\d+|\.\d+)%?$)"));
	const QColor &headerBg = st.tableHeaderColor;
	const QColor &zebraBg1 = st.tableZebraColor1;
	const QColor &zebraBg2 = st.tableZebraColor2;

	const int nRows = static_cast<int>(rows.size());
	auto cellTextAt = [&](int r, int c) -> QString {
		return (r >= 0 && r < nRows && c >= 0 && c < rows[r].size()) ? rows[r][c] : QString();
	};

	QVector<QVector<bool>> consumed(nRows, QVector<bool>(maxCols, false));
	for( int r = 0; r < nRows; ++r ) {
		const int srcLine = (r < rowSrcLines.size()) ? rowSrcLines[r] : -1;
		for( int c = 0; c < maxCols; ++c ) {
			if( consumed[r][c] )
				continue;

			//	右方向の "<" セルで横結合スパンを算出
			int colSpan = 1;
			while( c + colSpan < maxCols
				&& !consumed[r][c + colSpan]
				&& cellTextAt(r, c + colSpan) == QStringLiteral("<") ) {
				++colSpan;
			}

			//	下方向の "^" セル（2D 結合時は右隣に "<" または "^"）で縦結合スパンを算出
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
				if( !rowOk )
					break;
				++rowSpan;
			}

			for( int dr = 0; dr < rowSpan; ++dr ) {
				for( int dc = 0; dc < colSpan; ++dc )
					consumed[r + dr][c + dc] = true;
			}
			if( rowSpan > 1 || colSpan > 1 )
				table->mergeCells(r, c, rowSpan, colSpan);

			QTextTableCell cell = table->cellAt(r, c);
			if( !cell.isValid() )
				continue;

			const bool isHeader = (r < headerRows);
			const int bodyRowIdx = r - headerRows;
			QTextTableCellFormat cellFmt = cell.format().toTableCellFormat();
			cellFmt.setBackground(isHeader ? headerBg : ((bodyRowIdx % 2) == 0 ? zebraBg1 : zebraBg2));
			if( rowSpan > 1 )
				cellFmt.setVerticalAlignment(QTextCharFormat::AlignMiddle);
			cell.setFormat(cellFmt);

			const QString cellText = cellTextAt(r, c);
			QTextCursor cellCur = cell.firstCursorPosition();
			QTextBlockFormat bf;
			if( isHeader || colSpan > 1 ) {
				bf.setAlignment(Qt::AlignCenter);
			} else if( !aligns.isEmpty() ) {
				bf.setAlignment(c < aligns.size() ? aligns[c] : Qt::AlignLeft);
			} else if( kNumberRe.match(cellText).hasMatch() ) {
				bf.setAlignment(Qt::AlignRight);
			} else {
				bf.setAlignment(Qt::AlignLeft);
			}
			cellCur.setBlockFormat(bf);

			QTextCharFormat cf;
			if( isHeader )
				cf.setFontWeight(QFont::Bold);
			cellCur.setCharFormat(cf);
			int cellSrcBase = -1;
			if( r < rowStartPos.size() && rowStartPos[r] >= 0
				&& r < rowCellCols.size() && c < rowCellCols[r].size() ) {
				cellSrcBase = rowStartPos[r] + rowCellCols[r][c];
			}
			const qsizetype spansBefore = spans ? spans->size() : 0;
			const int cellPrvStart = cellCur.position();
			QVector<FootnoteEntry> *fns = st.footnotes();
			const qsizetype fnBefore = fns ? fns->size() : 0;
			insertInlineFormatted(cellCur, cellText, cf, st.basePt, st.maxImgWidth, &st.hasImages, cellSrcBase, spans, 0, fns, st.footnoteCounter());
			if( fns && fns->size() > fnBefore && st.footnoteSrcLines && srcLine >= 0 )
				st.footnoteSrcLines->insert(srcLine);
			if( spans && cellSrcBase >= 0 && spans->size() == spansBefore )
				spans->push_back({cellSrcBase, cellPrvStart, 0});
			if( spans && cellSrcBase >= 0 && r < rowStartPos.size() && rowStartPos[r] >= 0
				&& r < rowCellRawEnds.size() && c < rowCellRawEnds[r].size() && spans->size() > spansBefore )
			{
				const int cellSrcRawEnd = rowStartPos[r] + rowCellRawEnds[r][c];
				MarkdownPreview::SyncSpan &lastSpan = spans->back();
				const int spanEnd = lastSpan.srcPos + lastSpan.len;
				if( cellSrcRawEnd > spanEnd )
					lastSpan.srcTrailing = cellSrcRawEnd - spanEnd;
			}

			const int bn = cell.firstCursorPosition().block().blockNumber();
			if( srcLine >= 0 ) {
				if( srcLine < srcLineToBlock.size() && srcLineToBlock[srcLine] < 0 )
					srcLineToBlock[srcLine] = bn;
				if( blockToSrcLine.size() <= bn )
					blockToSrcLine.resize(bn + 1, srcLine);
				blockToSrcLine[bn] = srcLine;
			}
		}
	}

	//	テーブル直後の空ブロックへカーソルを移動（次のブロックで余分な空行が出ないよう hasEmittedBlock をリセット）
	cursor.setPosition(table->lastPosition());
	cursor.movePosition(QTextCursor::NextCharacter);
	cursor.setBlockFormat(QTextBlockFormat());
	cursor.setBlockCharFormat(QTextCharFormat());
	st.hasEmittedBlock = false;
}

struct BoxNode;
struct BoxChild {
	bool isBox = false;
	std::shared_ptr<BoxNode> box;
	QString rawLine;
	int srcLine = -1;
	int lineStartPos = -1;
};

struct BoxNode {
	int indent = 0;
	BoxOptions opt;
	QString title;
	int srcLine = -1;
	int srcBasePos = -1;
	int contentBaseIndent = -1;
	QVector<BoxChild> children;
};

//	枠ブロックノードを再帰的に QTextTable として描画する
void renderBoxNode(
	QTextCursor &cursor,
	const BoxNode &node,
	ParseState &st,
	QVector<int> &srcLineToBlock,
	QVector<int> &blockToSrcLine,
	QVector<MarkdownPreview::SyncSpan> *spans,
	int depth = 0)
{
	if( st.inQuote ) {
		st.inQuote = false;
		finishBlockMarginIfNeeded(cursor, kBlockQuote);
	}
	st.activeListIndent = 0;
	st.listNum = 0;
	if( QTextList *curList = cursor.currentList() ) {
		if( st.hasEmittedBlock )
			cursor.insertBlock();
		curList->remove(cursor.block());
	}

	QTextTableFormat tableFmt;
	tableFmt.setBorder(kBoxBorderWidth);
	if( node.opt.rounded ) {
		tableFmt.setBorderStyle(QTextFrameFormat::BorderStyle_None);
		tableFmt.setBorderBrush(Qt::transparent);
		tableFmt.setProperty(kPropBoxRounded, true);
	} else {
		tableFmt.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
		tableFmt.setBorderBrush(QColor(0x66, 0x77, 0x88));
	}
	tableFmt.setBorderCollapse(true);
	tableFmt.setCellPadding(8.0);
	tableFmt.setCellSpacing(0.0);
	tableFmt.setTopMargin(depth == 0 ? 6.0 : 4.0);
	tableFmt.setBottomMargin(depth == 0 ? 6.0 : 4.0);
	tableFmt.setWidth(QTextLength(QTextLength::PercentageLength, 100));

	QTextTable *table = cursor.insertTable(1, 1, tableFmt);
	if( !table )
		return;

	QTextTableCell cell = table->cellAt(0, 0);
	if( cell.isValid() ) {
		QTextCursor cellCur = cell.firstCursorPosition();
		ParseState cellSt = st;
		cellSt.activeListIndent = 0;
		cellSt.listNum = 0;
		cellSt.inQuote = false;
		cellSt.inCodeBlock = false;
		cellSt.codeHasLines = false;
		cellSt.inHtmlComment = false;
		cellSt.hasEmittedBlock = false;
		cellSt.lastLineEmitted = false;
		cellSt.hasImages = false;

		if( !node.title.isEmpty() || node.children.isEmpty() ) {
			QTextBlockFormat titleBf;
			titleBf.setAlignment(node.opt.align);
			cellCur.setBlockFormat(titleBf);
			QTextCharFormat cf;
			cellCur.setCharFormat(cf);
			const qsizetype spansBefore = spans ? spans->size() : 0;
			const int cellPrvStart = cellCur.position();
			QVector<FootnoteEntry> *fns = cellSt.footnotes();
			const qsizetype fnBefore = fns ? fns->size() : 0;
			insertInlineFormatted(cellCur, node.title, cf, cellSt.basePt, cellSt.maxImgWidth, &cellSt.hasImages, node.srcBasePos, spans, 0, fns, cellSt.footnoteCounter());
			if( fns && fns->size() > fnBefore && cellSt.footnoteSrcLines && node.srcLine >= 0 )
				cellSt.footnoteSrcLines->insert(node.srcLine);
			if( spans && node.srcBasePos >= 0 && spans->size() == spansBefore )
				spans->push_back({node.srcBasePos, cellPrvStart, 0});
			cellSt.hasEmittedBlock = true;

			const int bn = cell.firstCursorPosition().block().blockNumber();
			if( node.srcLine >= 0 ) {
				if( node.srcLine < srcLineToBlock.size() )
					srcLineToBlock[node.srcLine] = bn;
				if( blockToSrcLine.size() <= bn )
					blockToSrcLine.resize(bn + 1, node.srcLine);
				blockToSrcLine[bn] = node.srcLine;
			}
		} else if( node.srcLine >= 0 ) {
			const int bn = cell.firstCursorPosition().block().blockNumber();
			if( node.srcLine < srcLineToBlock.size() )
				srcLineToBlock[node.srcLine] = bn;
			if( blockToSrcLine.size() <= bn )
				blockToSrcLine.resize(bn + 1, node.srcLine);
			blockToSrcLine[bn] = node.srcLine;
		}

		if( node.opt.horizontal && !node.children.isEmpty() ) {
			//	[>] / [->] 横並び：子ボックスおよび連続テキスト群を1行N列のレイアウトテーブルに均等配置
			struct HorizCol {
				bool isBox = false;
				std::shared_ptr<BoxNode> box;
				QVector<BoxChild> lines;
			};
			QVector<HorizCol> cols;
			for( const BoxChild &child : node.children ) {
				if( child.isBox && child.box ) {
					HorizCol hc;
					hc.isBox = true;
					hc.box = child.box;
					cols.append(hc);
				} else if( child.rawLine.trimmed().isEmpty() ) {
					continue;
				} else {
					if( cols.isEmpty() || cols.back().isBox ) {
						HorizCol hc;
						hc.isBox = false;
						cols.append(hc);
					}
					cols.back().lines.append(child);
				}
			}
			if( !cols.isEmpty() ) {
				const int colCount = static_cast<int>(cols.size());
				const bool withArrows = node.opt.arrow && colCount >= 2;
				const int tableCols = withArrows ? (colCount * 2 - 1) : colCount;
				QTextTableFormat rowFmt;
				rowFmt.setBorder(0.0);
				rowFmt.setCellPadding(0.0);
				rowFmt.setCellSpacing(withArrows ? 2.0 : 6.0);
				rowFmt.setTopMargin(node.title.isEmpty() ? 0.0 : 6.0);
				rowFmt.setBottomMargin(0.0);
				rowFmt.setWidth(QTextLength(QTextLength::PercentageLength, 100));
				QVector<QTextLength> colWidths;
				colWidths.reserve(tableCols);
				if( withArrows ) {
					const int nArrows = colCount - 1;
					const qreal arrowPct = qMin(5.0, 20.0 / nArrows);
					const qreal itemPct = (100.0 - arrowPct * nArrows) / colCount;
					for( int tc = 0; tc < tableCols; ++tc ) {
						const qreal pct = ((tc % 2) == 1) ? arrowPct : itemPct;
						colWidths.append(QTextLength(QTextLength::PercentageLength, pct));
					}
				} else {
					colWidths.fill(QTextLength(QTextLength::PercentageLength, 100.0 / colCount), colCount);
				}
				rowFmt.setColumnWidthConstraints(colWidths);

				QTextTable *rowTable = cellCur.insertTable(1, tableCols, rowFmt);
				if( rowTable ) {
					for( int c = 0; c < colCount; ++c ) {
						const int tc = withArrows ? (c * 2) : c;
						QTextTableCell colCell = rowTable->cellAt(0, tc);
						if( colCell.isValid() ) {
							QTextTableCellFormat cfmt = colCell.format().toTableCellFormat();
							cfmt.setVerticalAlignment(withArrows ? QTextCharFormat::AlignMiddle : QTextCharFormat::AlignTop);
							colCell.setFormat(cfmt);

							QTextCursor colCur = colCell.firstCursorPosition();
							ParseState colSt = cellSt;
							colSt.activeListIndent = 0;
							colSt.listNum = 0;
							colSt.inQuote = false;
							colSt.inCodeBlock = false;
							colSt.codeHasLines = false;
							colSt.inHtmlComment = false;
							colSt.hasEmittedBlock = false;
							colSt.lastLineEmitted = false;
							colSt.hasImages = false;
							if( cols[c].isBox && cols[c].box ) {
								renderBoxNode(colCur, *cols[c].box, colSt, srcLineToBlock, blockToSrcLine, spans, depth + 1);
							} else {
								const int stripBase = (node.contentBaseIndent >= 0) ? node.contentBaseIndent : (node.indent + 2);
								for( const BoxChild &lineChild : cols[c].lines ) {
									int strippedChars = 0;
									const QString innerLine = stripIndentWidth(lineChild.rawLine, stripBase, &strippedChars);
									const int linePos = (lineChild.lineStartPos >= 0) ? (lineChild.lineStartPos + strippedChars) : -1;
									parseAndAppendLine(colCur, innerLine, colSt, lineChild.srcLine, linePos, spans);
									if( colSt.lastLineEmitted && lineChild.srcLine >= 0 ) {
										const int bn = colCur.block().blockNumber();
										if( lineChild.srcLine < srcLineToBlock.size() )
											srcLineToBlock[lineChild.srcLine] = bn;
										if( blockToSrcLine.size() <= bn )
											blockToSrcLine.resize(bn + 1, lineChild.srcLine);
										blockToSrcLine[bn] = lineChild.srcLine;
									}
								}
							}
							if( colSt.inQuote )
								finishBlockMarginIfNeeded(colCur, kBlockQuote);
							if( colSt.inCodeBlock && colSt.codeHasLines )
								finishBlockMarginIfNeeded(colCur, kBlockCode);
							if( colSt.hasImages )
								cellSt.hasImages = true;
						}
						if( withArrows && c + 1 < colCount ) {
							QTextTableCell arrowCell = rowTable->cellAt(0, tc + 1);
							if( arrowCell.isValid() ) {
								QTextTableCellFormat afmt = arrowCell.format().toTableCellFormat();
								afmt.setVerticalAlignment(QTextCharFormat::AlignMiddle);
								arrowCell.setFormat(afmt);
								QTextCursor arrowCur = arrowCell.firstCursorPosition();
								QTextBlockFormat abf;
								abf.setAlignment(Qt::AlignCenter);
								arrowCur.setBlockFormat(abf);
								QTextCharFormat acf;
								acf.setFontWeight(QFont::Bold);
								acf.setFontPointSize(cellSt.basePt * 1.2);
								acf.setForeground(QColor(0x55, 0x66, 0x77));
								arrowCur.insertText(QStringLiteral("\u2192"), acf);
							}
						}
					}
					cellCur.setPosition(rowTable->lastPosition());
					cellCur.movePosition(QTextCursor::NextCharacter);
					cellSt.hasEmittedBlock = false;
				}
			}
		} else {
			for( const BoxChild &child : node.children ) {
				if( child.isBox && child.box ) {
					renderBoxNode(cellCur, *child.box, cellSt, srcLineToBlock, blockToSrcLine, spans, depth + 1);
				} else {
					const int stripBase = (node.contentBaseIndent >= 0) ? node.contentBaseIndent : (node.indent + 2);
					int strippedChars = 0;
					const QString innerLine = child.rawLine.trimmed().isEmpty()
						? QString()
						: stripIndentWidth(child.rawLine, stripBase, &strippedChars);
					const int linePos = (child.lineStartPos >= 0) ? (child.lineStartPos + strippedChars) : -1;
					parseAndAppendLine(cellCur, innerLine, cellSt, child.srcLine, linePos, spans);
					if( cellSt.lastLineEmitted ) {
						if( node.opt.align != Qt::AlignLeft && cellCur.blockFormat().alignment() == Qt::Alignment() ) {
							QTextBlockFormat bf = cellCur.blockFormat();
							bf.setAlignment(node.opt.align);
							cellCur.setBlockFormat(bf);
						}
						if( child.srcLine >= 0 ) {
							const int bn = cellCur.block().blockNumber();
							if( child.srcLine < srcLineToBlock.size() )
								srcLineToBlock[child.srcLine] = bn;
							if( blockToSrcLine.size() <= bn )
								blockToSrcLine.resize(bn + 1, child.srcLine);
							blockToSrcLine[bn] = child.srcLine;
						}
					}
				}
			}
		}

		if( cellSt.inQuote )
			finishBlockMarginIfNeeded(cellCur, kBlockQuote);
		if( cellSt.inCodeBlock && cellSt.codeHasLines )
			finishBlockMarginIfNeeded(cellCur, kBlockCode);
		if( cellSt.hasImages )
			st.hasImages = true;
	}

	cursor.setPosition(table->lastPosition());
	cursor.movePosition(QTextCursor::NextCharacter);
	cursor.setBlockFormat(QTextBlockFormat());
	cursor.setBlockCharFormat(QTextCharFormat());
	st.hasEmittedBlock = false;
}

//	行 ln から始まる枠ブロック（インデントされた子アイテム・入れ子枠を含む）を消費して描画する
int parseAndInsertBoxBlock(
	QTextCursor &cursor,
	const QStringList &lines,
	const QVector<int> &lineStarts,
	int startLn,
	ParseState &st,
	QVector<int> &srcLineToBlock,
	QVector<int> &blockToSrcLine,
	QVector<MarkdownPreview::SyncSpan> *spans,
	QVector<MarkdownPreview::BoxBlockInfo> *boxBlocks = nullptr)
{
	const int nLines = static_cast<int>(lines.size());
	int rootIndent = 0;
	BoxOptions rootOpt;
	QString rootTitle;
	int rootCol = 0;
	if( !parseBoxLine(lines[startLn], rootIndent, rootOpt, rootTitle, &rootCol) )
		return startLn;

	auto root = std::make_shared<BoxNode>();
	root->indent = rootIndent;
	root->opt = rootOpt;
	root->title = rootTitle;
	root->srcLine = startLn;
	root->srcBasePos = lineStarts[startLn] + rootCol;

	QVector<BoxNode *> stack;
	stack.append(root.get());

	int lastConsumedLn = startLn;
	int ln = startLn + 1;
	bool afterBlank = false;
	while( ln < nLines ) {
		if( lines[ln].trimmed().isEmpty() ) {
			//	空行の先を覗いて、親枠より深くインデントされた行が続く場合のみ枠内空行として取り込む
			int probe = ln + 1;
			while( probe < nLines && lines[probe].trimmed().isEmpty() )
				++probe;
			if( probe >= nLines || measureIndent(lines[probe]) <= rootIndent )
				break;
			for( int k = ln; k < probe; ++k ) {
				BoxChild c;
				c.isBox = false;
				c.rawLine.clear();
				c.srcLine = k;
				c.lineStartPos = lineStarts[k];
				stack.back()->children.append(c);
				lastConsumedLn = k;
			}
			ln = probe;
			afterBlank = true;
			continue;
		}

		const int ind = measureIndent(lines[ln]);
		int childIndent = 0;
		BoxOptions childOpt;
		QString childTitle;
		int childCol = 0;
		const bool isBox = parseBoxLine(lines[ln], childIndent, childOpt, childTitle, &childCol);

		if( isBox ) {
			if( ind <= rootIndent )
				break;
			while( stack.size() > 1 && ind <= stack.back()->indent )
				stack.pop_back();
			auto childBox = std::make_shared<BoxNode>();
			childBox->indent = childIndent;
			childBox->opt = childOpt;
			childBox->title = childTitle;
			childBox->srcLine = ln;
			childBox->srcBasePos = lineStarts[ln] + childCol;
			BoxChild c;
			c.isBox = true;
			c.box = childBox;
			stack.back()->children.append(c);
			stack.append(childBox.get());
		} else {
			if( afterBlank ) {
				if( ind <= rootIndent )
					break;
				while( stack.size() > 1 && ind <= stack.back()->indent )
					stack.pop_back();
			}
			//	空行なしの非ボックス行は、インデントに関わらず直前ボックス（stack.back()）の枠内改行として取り込む
			if( stack.back()->contentBaseIndent < 0 && ind > stack.back()->indent )
				stack.back()->contentBaseIndent = ind;
			BoxChild c;
			c.isBox = false;
			c.rawLine = lines[ln];
			c.srcLine = ln;
			c.lineStartPos = lineStarts[ln];
			stack.back()->children.append(c);
		}
		afterBlank = false;
		lastConsumedLn = ln;
		++ln;
	}

	//	一時 QTextDocument に BOX ツリーをレンダリングし、高解像度 QImage に焼き込んで埋め込む
	//	（プレビュー・印刷・PDF・HTML・ODT の全媒体で同一の見た目を保証する）
	QTextDocument *doc = cursor.document();
	if( !doc )
		return lastConsumedLn;

	auto boxDoc = std::make_shared<QTextDocument>();
	boxDoc->setDefaultFont(doc->defaultFont());
	boxDoc->setBaseUrl(doc->baseUrl());
	boxDoc->setDocumentMargin(4.0);
	const qreal renderWidth = (st.maxImgWidth > 0.0) ? qBound(320.0, st.maxImgWidth, 960.0) : 640.0;
	boxDoc->setTextWidth(renderWidth);

	QTextCursor boxCur(boxDoc.get());
	ParseState boxSt = st;
	boxSt.activeListIndent = 0;
	boxSt.listNum = 0;
	boxSt.inQuote = false;
	boxSt.inCodeBlock = false;
	boxSt.codeHasLines = false;
	boxSt.inHtmlComment = false;
	boxSt.hasEmittedBlock = false;
	boxSt.lastLineEmitted = false;
	boxSt.hasImages = false;
	boxSt.maxImgWidth = qMax(120.0, renderWidth - 32.0);
	const qsizetype boxFnBefore = st.footnotes() ? st.footnotes()->size() : 0;
	boxSt.ownedFootnotes.clear();
	boxSt.externalFootnotes = st.footnotes();
	boxSt.externalFootnoteCounter = st.footnoteCounter();
	QVector<int> dummyS2B;
	QVector<int> dummyB2S;
	QVector<MarkdownPreview::SyncSpan> boxSyncSpans;
	renderBoxNode(boxCur, *root, boxSt, dummyS2B, dummyB2S, boxBlocks ? &boxSyncSpans : nullptr, 0);
	{
		//	テーブル直後の末尾空ブロックによる余分な縦余白を極小化
		QTextCharFormat tinyCf;
		tinyCf.setFontPointSize(0.1);
		boxCur.setBlockCharFormat(tinyCf);
	}

	QAbstractTextDocumentLayout *boxLayout = boxDoc->documentLayout();
	const QSizeF docSz = boxLayout ? boxLayout->documentSize() : boxDoc->size();
	const QRectF cropRect(0.0, 0.0, qMax(1.0, docSz.width()), qMax(1.0, docSz.height()));
	const qreal logW = qBound(1.0, std::ceil(cropRect.width()), 4096.0);
	const qreal logH = qBound(1.0, std::ceil(cropRect.height()), 4096.0);
	//	QTextEdit は縮小画像に SmoothPixmapTransform を適用しないため、
	//	画面のネイティブ DPR に合わせて 1:1 ピクセル等倍で描画する
	const qreal dpr = (logW <= 2048.0 && logH <= 2048.0) ? qBound(1.0, st.devicePixelRatio, 3.0) : 1.0;
	const int pxW = qMax(1, qRound(logW * dpr));
	const int pxH = qMax(1, qRound(logH * dpr));

	QImage img(pxW, pxH, QImage::Format_ARGB32_Premultiplied);
	if( !img.isNull() ) {
		img.fill(Qt::white);
		QPainter p(&img);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::TextAntialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);
		if( dpr != 1.0 )
			p.scale(dpr, dpr);
		drawCustomBlockDecorations(p, boxDoc.get(), QPointF(0.0, 0.0), cropRect, st.quoteBgColor, st.codeBlockBgColor, QTextBlock(), true);
		QAbstractTextDocumentLayout::PaintContext ctx;
		ctx.clip = cropRect;
		if( boxLayout )
			boxLayout->draw(&p, ctx);
		p.end();
		img.setDevicePixelRatio(dpr);
	}

	if( st.inQuote ) {
		st.inQuote = false;
		finishBlockMarginIfNeeded(cursor, kBlockQuote);
	}
	st.activeListIndent = 0;
	st.listNum = 0;

	if( st.hasEmittedBlock )
		cursor.insertBlock();
	st.hasEmittedBlock = true;
	st.lastLineEmitted = true;
	if( QTextList *curList = cursor.currentList() )
		curList->remove(cursor.block());

	QTextBlockFormat bf;
	bf.setTopMargin(4.0);
	bf.setBottomMargin(4.0);
	if( st.footnotes() && st.footnotes()->size() > boxFnBefore ) {
		QVariantList boxFns;
		for( qsizetype k = boxFnBefore; k < st.footnotes()->size(); ++k ) {
			boxFns.append((*st.footnotes())[k].number);
			boxFns.append((*st.footnotes())[k].text);
		}
		bf.setProperty(kPropBoxFootnotes, boxFns);
	}
	cursor.setBlockFormat(bf);
	cursor.setBlockCharFormat(QTextCharFormat());
	cursor.block().setUserState(kBlockNormal);
	const int prvBefore = cursor.position();

	if( !img.isNull() ) {
		const QUrl resUrl(QStringLiteral("box://block_%1").arg(startLn));
		doc->addResource(QTextDocument::ImageResource, resUrl, img);
		if( st.dynamicResources )
			st.dynamicResources->insert(resUrl);
		QTextImageFormat imgFmt;
		imgFmt.setName(resUrl.toString());
		if( st.maxImgWidth > 0.0 && logW > st.maxImgWidth ) {
			imgFmt.setWidth(st.maxImgWidth);
			imgFmt.setHeight(logH * st.maxImgWidth / logW);
		} else {
			imgFmt.setWidth(logW);
			imgFmt.setHeight(logH);
		}
		cursor.insertImage(imgFmt);
		st.hasImages = true;
	}

	const int bn = cursor.block().blockNumber();
	if( startLn >= 0 && startLn < lineStarts.size() ) {
		const int startSrcPos = lineStarts[startLn];
		const int endSrcPos = (lastConsumedLn >= 0 && lastConsumedLn < lineStarts.size())
			? (lineStarts[lastConsumedLn] + static_cast<int>(lines[lastConsumedLn].size()))
			: startSrcPos;
		if( spans ) {
			spans->push_back({startSrcPos, prvBefore, 0});
			if( endSrcPos >= startSrcPos )
				spans->push_back({endSrcPos, cursor.position(), 0});
		}
		if( boxBlocks && !boxSyncSpans.isEmpty() ) {
			MarkdownPreview::BoxBlockInfo info;
			info.blockNumber = bn;
			info.prvPos = prvBefore;
			info.startSrcPos = startSrcPos;
			info.endSrcPos = endSrcPos;
			info.logW = logW;
			info.logH = logH;
			info.boxDoc = std::move(boxDoc);
			info.syncSpans = std::move(boxSyncSpans);
			boxBlocks->append(std::move(info));
		}
	}
	if( blockToSrcLine.size() <= bn )
		blockToSrcLine.resize(bn + 1, startLn);
	blockToSrcLine[bn] = startLn;
	for( int k = startLn; k <= lastConsumedLn && k < srcLineToBlock.size(); ++k )
		srcLineToBlock[k] = bn;
	return lastConsumedLn;
}

void MarkdownPreview::setTableColors(const QColor &header, const QColor &zebra1, const QColor &zebra2)
{
	if( header.isValid() ) m_tableHeaderColor = header;
	if( zebra1.isValid() ) m_tableZebraColor1 = zebra1;
	if( zebra2.isValid() ) m_tableZebraColor2 = zebra2;
}

void MarkdownPreview::setBlockBgColors(const QColor &codeBg, const QColor &quoteBg)
{
	if( codeBg.isValid() ) m_codeBlockBgColor = codeBg;
	if( quoteBg.isValid() ) m_quoteBgColor = quoteBg;
	viewport()->update();
}

void MarkdownPreview::setMarkdown(const QString &markdown)
{
	cancelAsyncBuild();
	m_clampedPrvPos = -1;
	m_clampedSrcPos = -1;
	++m_fullConvertCount;
	const QSignalBlocker blocker(verticalScrollBar());
	const QSignalBlocker selfBlocker(this);
	QTextDocument *doc = document();
	clearDynamicResources();
	doc->clear();

	QTextCursor cursor(doc);
	cursor.beginEditBlock();

	ParseState st;
	st.basePt = doc->defaultFont().pointSizeF() > 0.0 ? doc->defaultFont().pointSizeF() : 10.0;
	const int maxWInt = effectiveMaxImageWidth();
	st.maxImgWidth = static_cast<qreal>(maxWInt);
	st.devicePixelRatio = qMax(1.0, devicePixelRatioF());
	st.tableHeaderColor = m_tableHeaderColor;
	st.tableZebraColor1 = m_tableZebraColor1;
	st.tableZebraColor2 = m_tableZebraColor2;
	st.codeBlockBgColor = m_codeBlockBgColor;
	st.quoteBgColor = m_quoteBgColor;
	st.suppressInlineFootnotes = m_pageLayoutMode;
	st.dynamicResources = &m_dynamicResources;
	const QStringList rawLines = markdown.split(QChar('\n'));
	const int nLines = static_cast<int>(rawLines.size());
	QStringList lines;
	QVector<int> lineStarts;
	lines.reserve(nLines);
	lineStarts.reserve(nLines);
	int accPos = 0;
	for( int i = 0; i < nLines; ++i ) {
		lineStarts.append(accPos);
		accPos += static_cast<int>(rawLines[i].size()) + 1;
		QString s = rawLines[i];
		if( s.endsWith(QChar('\r')) ) s.chop(1);
		lines.append(s);
	}
	m_srcLineToBlock.fill(-1, nLines);
	m_blockToSrcLine.clear();
	m_syncSpans.clear();
	m_syncSpans.reserve(nLines * 2);
	m_keisenBlocks.clear();
	clearKeisenCursor();
	m_boxBlocks.clear();
	clearBoxCursor();
	m_footnoteSrcLines.clear();
	st.footnoteSrcLines = &m_footnoteSrcLines;

	for( int ln = 0; ln < nLines; ++ln ) {
		const QString &line = lines[ln];
		if( st.inStyleBlock ) {
			parseAndAppendLine(cursor, line, st, ln, lineStarts[ln], &m_syncSpans);
			continue;
		}
		if( !st.inCodeBlock && !st.inHtmlComment ) {
			QString capText;
			int capCol = 0;
			if( ln + 1 < nLines && parseTableCaptionLine(line, capText, &capCol) && isTableStartAt(lines, ln + 1) ) {
				insertTableCaptionBlock(cursor, capText, true, st, ln, lineStarts[ln] + capCol, m_srcLineToBlock, m_blockToSrcLine, &m_syncSpans);
				st.pendingTableCaption = true;
				continue;
			}
		}
		int csvHeaderRows = 1;
		QString csvWidthSpec;
		if( !st.inCodeBlock && !st.inHtmlComment && isCsvFence(line, &csvHeaderRows, &csvWidthSpec) ) {
			QList<QStringList> rows;
			QVector<int> rowSrcLines;
			QVector<int> rowStartPos;
			QList<QVector<int>> rowCellCols;
			QList<QVector<int>> rowCellRawEnds;
			bool inQuotes = false;
			bool csvInComment = false;
			QStringList curFields;
			QVector<int> curCols;
			QVector<int> curRawEnds;
			QString curField;
			int rowStartLine = ln + 1;
			while( ++ln < nLines && !isCodeFence(lines[ln]) ) {
				bool commentOnly = false;
				const QString cleaned = inQuotes ? lines[ln] : stripHtmlComments(lines[ln], csvInComment, commentOnly);
				if( !inQuotes && (commentOnly || cleaned.trimmed().isEmpty()) ) {
					rowStartLine = ln + 1;
					continue;
				}
				if( !inQuotes )
					rowStartLine = ln;
				if( parseCsvLine(cleaned, inQuotes, curFields, curField, &curCols, lineStarts[ln] - lineStarts[rowStartLine], &curRawEnds) ) {
					rows.append(curFields);
					rowSrcLines.append(rowStartLine);
					rowStartPos.append(lineStarts[rowStartLine]);
					rowCellCols.append(curCols);
					rowCellRawEnds.append(curRawEnds);
				}
			}
			if( inQuotes && (!curFields.isEmpty() || !curField.isEmpty()) ) {
				curFields.append(curField.trimmed());
				if( curCols.size() < curFields.size() )
					curCols.append(0);
				if( curRawEnds.size() < curFields.size() )
					curRawEnds.append(0);
				rows.append(curFields);
				rowSrcLines.append(rowStartLine);
				rowStartPos.append(lineStarts[rowStartLine]);
				rowCellCols.append(curCols);
				rowCellRawEnds.append(curRawEnds);
			}
			const bool hasTopCap = st.pendingTableCaption;
			st.pendingTableCaption = false;
			QString footText;
			int footCol = 0;
			const bool hasFooter = (ln + 1 < nLines && parseTableCaptionLine(lines[ln + 1], footText, &footCol));
			insertStyledTable(cursor, rows, rowSrcLines, rowStartPos, rowCellCols, rowCellRawEnds, {}, st, m_srcLineToBlock, m_blockToSrcLine, &m_syncSpans, csvHeaderRows, csvWidthSpec, hasTopCap, hasFooter);
			if( hasFooter ) {
				++ln;
				insertTableCaptionBlock(cursor, footText, false, st, ln, lineStarts[ln] + footCol, m_srcLineToBlock, m_blockToSrcLine, &m_syncSpans);
			}
			continue;
		}
		if( !st.inCodeBlock && !st.inHtmlComment && isSvgFence(line) ) {
			const int startLn = ln;
			QStringList svgLines;
			while( ++ln < nLines && !isCodeFence(lines[ln]) )
				svgLines.append(lines[ln]);
			const int endLn = qMin(ln, nLines - 1);
			const int startSrcPos = lineStarts[startLn];
			const int endSrcPos = lineStarts[endLn] + static_cast<int>(lines[endLn].size());
			insertSvgBlock(cursor, svgLines.join(QChar('\n')), st, startLn, endLn, m_srcLineToBlock, m_blockToSrcLine, startSrcPos, endSrcPos, &m_syncSpans);
			continue;
		}
		if( !st.inCodeBlock && !st.inHtmlComment && isKeisenFence(line) ) {
			const int startLn = ln;
			const QString fenceLine = line;
			QStringList keisenLines;
			QVector<int> keisenLineStarts;
			while( ++ln < nLines && !isCodeFence(lines[ln]) ) {
				keisenLines.append(lines[ln]);
				keisenLineStarts.append(lineStarts[ln]);
			}
			const int endLn = qMin(ln, nLines - 1);
			const int startSrcPos = lineStarts[startLn];
			const int endSrcPos = lineStarts[endLn] + static_cast<int>(lines[endLn].size());
			insertKeisenBlock(cursor, fenceLine, keisenLines, st, startLn, endLn, m_srcLineToBlock, m_blockToSrcLine, startSrcPos, endSrcPos, &m_syncSpans, keisenLineStarts, &m_keisenBlocks);
			continue;
		}
		if( !st.inCodeBlock && !st.inHtmlComment ) {
			int boxIndent = 0;
			BoxOptions boxOpt;
			QString boxText;
			if( parseBoxLine(line, boxIndent, boxOpt, boxText) ) {
				ln = parseAndInsertBoxBlock(cursor, lines, lineStarts, ln, st, m_srcLineToBlock, m_blockToSrcLine, &m_syncSpans, &m_boxBlocks);
				continue;
			}
		}
		if( !st.inCodeBlock && !st.inHtmlComment && ln + 1 < nLines ) {
			QVector<Qt::Alignment> aligns;
			const int sepLn = findGfmTableSepLine(lines, ln, &aligns);
			if( sepLn > ln ) {
				QList<QStringList> rows;
				QVector<int> rowSrcLines;
				QVector<int> rowStartPos;
				QList<QVector<int>> rowCellCols;
				QList<QVector<int>> rowCellRawEnds;
				const int gfmHeaderRows = sepLn - ln;
				for( int hln = ln; hln < sepLn; ++hln ) {
					QStringList hCells;
					QVector<int> hCols;
					QVector<int> hRawEnds;
					parseGfmTableRow(lines[hln], hCells, &hCols, &hRawEnds);
					rows.append(hCells);
					rowSrcLines.append(hln);
					rowStartPos.append(lineStarts[hln]);
					rowCellCols.append(hCols);
					rowCellRawEnds.append(hRawEnds);
				}
				ln = sepLn;	//	区切り行を消費
				bool tblComment = false;
				while( ln + 1 < nLines ) {
					bool commentOnly = false;
					const QString cleaned = stripHtmlComments(lines[ln + 1], tblComment, commentOnly);
					if( commentOnly ) {
						++ln;
						continue;
					}
					QStringList rowCells;
					QVector<int> rowCols;
					QVector<int> rowRawEnds;
					if( !parseGfmTableRow(cleaned, rowCells, &rowCols, &rowRawEnds) )
						break;
					++ln;
					rows.append(rowCells);
					rowSrcLines.append(ln);
					rowStartPos.append(lineStarts[ln]);
					rowCellCols.append(rowCols);
					rowCellRawEnds.append(rowRawEnds);
				}
				const bool hasTopCap = st.pendingTableCaption;
				st.pendingTableCaption = false;
				QString footText;
				int footCol = 0;
				const bool hasFooter = (ln + 1 < nLines && parseTableCaptionLine(lines[ln + 1], footText, &footCol));
				insertStyledTable(cursor, rows, rowSrcLines, rowStartPos, rowCellCols, rowCellRawEnds, aligns, st, m_srcLineToBlock, m_blockToSrcLine, &m_syncSpans, gfmHeaderRows, QString(), hasTopCap, hasFooter);
				if( hasFooter ) {
					++ln;
					insertTableCaptionBlock(cursor, footText, false, st, ln, lineStarts[ln] + footCol, m_srcLineToBlock, m_blockToSrcLine, &m_syncSpans);
				}
				continue;
			}
		}

		parseAndAppendLine(cursor, line, st, ln, lineStarts[ln], &m_syncSpans);
		if( st.lastLineEmitted ) {
			const int bn = cursor.block().blockNumber();
			m_srcLineToBlock[ln] = bn;
			if( m_blockToSrcLine.size() <= bn )
				m_blockToSrcLine.resize(bn + 1, ln);
			m_blockToSrcLine[bn] = ln;
		}
	}
	if( st.inQuote )
		finishBlockMarginIfNeeded(cursor, kBlockQuote);
	if( st.inCodeBlock && st.codeHasLines )
		finishBlockMarginIfNeeded(cursor, kBlockCode);
	flushFootnotesIfNeeded(cursor, st);

	cursor.endEditBlock();
	updateTableCaptionAlignments(doc);
	m_hasImages = st.hasImages;
	m_lastImageMaxWidth = maxWInt;
	syncPageScrollBar();
	if( m_pageLayoutMode )
		scheduleSyncPageScrollBar();
	doc->setModified(false);
	moveCursor(QTextCursor::Start);
}

static int appendMarkdownLinesRange(
	QTextCursor &cursor,
	const QStringList &lines,
	const QVector<int> &lineStarts,
	int startLn,
	int stopLn,
	ParseState &st,
	ViewLineMgr &mgr,
	QVector<int> &srcLineToBlock,
	QVector<int> &blockToSrcLine,
	QVector<MarkdownPreview::SyncSpan> &syncSpans,
	QVector<MarkdownPreview::KeisenBlockInfo> *keisenBlocks = nullptr,
	QVector<MarkdownPreview::BoxBlockInfo> *boxBlocks = nullptr)
{
	const int nLines = static_cast<int>(lines.size());
	const int limitLn = qMin(stopLn, nLines);
	int ln = startLn;
	for( ; ln < limitLn; ++ln ) {
		const QString &line = lines[ln];
		if( st.inStyleBlock ) {
			const LineMgr::LineType type = parseAndAppendLine(cursor, line, st, ln, lineStarts[ln], &syncSpans);
			mgr.setLineType(ln, type);
			continue;
		}
		if( !st.inCodeBlock && !st.inHtmlComment ) {
			QString capText;
			int capCol = 0;
			if( ln + 1 < nLines && parseTableCaptionLine(line, capText, &capCol) && isTableStartAt(lines, ln + 1) ) {
				mgr.setLineType(ln, LineMgr::LT_BODY);
				insertTableCaptionBlock(cursor, capText, true, st, ln, lineStarts[ln] + capCol, srcLineToBlock, blockToSrcLine, &syncSpans);
				st.pendingTableCaption = true;
				continue;
			}
		}
		int csvHeaderRows = 1;
		QString csvWidthSpec;
		if( !st.inCodeBlock && !st.inHtmlComment && isCsvFence(line, &csvHeaderRows, &csvWidthSpec) ) {
			mgr.setLineType(ln, LineMgr::LT_CODE_FENCE);
			QList<QStringList> rows;
			QVector<int> rowSrcLines;
			QVector<int> rowStartPos;
			QList<QVector<int>> rowCellCols;
			QList<QVector<int>> rowCellRawEnds;
			bool inQuotes = false;
			bool csvInComment = false;
			QStringList curFields;
			QVector<int> curCols;
			QVector<int> curRawEnds;
			QString curField;
			int rowStartLine = ln + 1;
			while( ++ln < nLines && !isCodeFence(lines[ln]) ) {
				mgr.setLineType(ln, LineMgr::LT_TABLE);
				bool commentOnly = false;
				const QString cleaned = inQuotes ? lines[ln] : stripHtmlComments(lines[ln], csvInComment, commentOnly);
				if( !inQuotes && (commentOnly || cleaned.trimmed().isEmpty()) ) {
					rowStartLine = ln + 1;
					continue;
				}
				if( !inQuotes )
					rowStartLine = ln;
				if( parseCsvLine(cleaned, inQuotes, curFields, curField, &curCols, lineStarts[ln] - lineStarts[rowStartLine], &curRawEnds) ) {
					rows.append(curFields);
					rowSrcLines.append(rowStartLine);
					rowStartPos.append(lineStarts[rowStartLine]);
					rowCellCols.append(curCols);
					rowCellRawEnds.append(curRawEnds);
				}
			}
			if( ln < nLines && isCodeFence(lines[ln]) )
				mgr.setLineType(ln, LineMgr::LT_CODE_FENCE);
			if( inQuotes && (!curFields.isEmpty() || !curField.isEmpty()) ) {
				curFields.append(curField.trimmed());
				if( curCols.size() < curFields.size() )
					curCols.append(0);
				if( curRawEnds.size() < curFields.size() )
					curRawEnds.append(0);
				rows.append(curFields);
				rowSrcLines.append(rowStartLine);
				rowStartPos.append(lineStarts[rowStartLine]);
				rowCellCols.append(curCols);
				rowCellRawEnds.append(curRawEnds);
			}
			const bool hasTopCap = st.pendingTableCaption;
			st.pendingTableCaption = false;
			QString footText;
			int footCol = 0;
			const bool hasFooter = (ln + 1 < nLines && parseTableCaptionLine(lines[ln + 1], footText, &footCol));
			insertStyledTable(cursor, rows, rowSrcLines, rowStartPos, rowCellCols, rowCellRawEnds, {}, st, srcLineToBlock, blockToSrcLine, &syncSpans, csvHeaderRows, csvWidthSpec, hasTopCap, hasFooter);
			if( hasFooter ) {
				++ln;
				mgr.setLineType(ln, LineMgr::LT_BODY);
				insertTableCaptionBlock(cursor, footText, false, st, ln, lineStarts[ln] + footCol, srcLineToBlock, blockToSrcLine, &syncSpans);
			}
			continue;
		}
		if( !st.inCodeBlock && !st.inHtmlComment && isSvgFence(line) ) {
			const int startFenceLn = ln;
			mgr.setLineType(ln, LineMgr::LT_CODE_FENCE);
			QStringList svgLines;
			while( ++ln < nLines && !isCodeFence(lines[ln]) ) {
				mgr.setLineType(ln, LineMgr::LT_CODE_BLOCK);
				svgLines.append(lines[ln]);
			}
			if( ln < nLines && isCodeFence(lines[ln]) )
				mgr.setLineType(ln, LineMgr::LT_CODE_FENCE);
			const int endLn = qMin(ln, nLines - 1);
			const int startSrcPos = lineStarts[startFenceLn];
			const int endSrcPos = lineStarts[endLn] + static_cast<int>(lines[endLn].size());
			insertSvgBlock(cursor, svgLines.join(QChar('\n')), st, startFenceLn, endLn, srcLineToBlock, blockToSrcLine, startSrcPos, endSrcPos, &syncSpans);
			continue;
		}
		if( !st.inCodeBlock && !st.inHtmlComment && isKeisenFence(line) ) {
			const int startFenceLn = ln;
			const QString fenceLine = line;
			mgr.setLineType(ln, LineMgr::LT_CODE_FENCE);
			QStringList keisenLines;
			QVector<int> keisenLineStarts;
			while( ++ln < nLines && !isCodeFence(lines[ln]) ) {
				mgr.setLineType(ln, LineMgr::LT_CODE_BLOCK);
				keisenLines.append(lines[ln]);
				keisenLineStarts.append(lineStarts[ln]);
			}
			if( ln < nLines && isCodeFence(lines[ln]) )
				mgr.setLineType(ln, LineMgr::LT_CODE_FENCE);
			const int endLn = qMin(ln, nLines - 1);
			const int startSrcPos = lineStarts[startFenceLn];
			const int endSrcPos = lineStarts[endLn] + static_cast<int>(lines[endLn].size());
			insertKeisenBlock(cursor, fenceLine, keisenLines, st, startFenceLn, endLn, srcLineToBlock, blockToSrcLine, startSrcPos, endSrcPos, &syncSpans, keisenLineStarts, keisenBlocks);
			continue;
		}
		if( !st.inCodeBlock && !st.inHtmlComment ) {
			int boxIndent = 0;
			BoxOptions boxOpt;
			QString boxText;
			if( parseBoxLine(line, boxIndent, boxOpt, boxText) ) {
				const int endLn = parseAndInsertBoxBlock(cursor, lines, lineStarts, ln, st, srcLineToBlock, blockToSrcLine, &syncSpans, boxBlocks);
				for( int k = ln; k <= endLn; ++k )
					mgr.setLineType(k, LineMgr::LT_TABLE);
				ln = endLn;
				continue;
			}
		}
		if( !st.inCodeBlock && !st.inHtmlComment && ln + 1 < nLines ) {
			QVector<Qt::Alignment> aligns;
			const int sepLn = findGfmTableSepLine(lines, ln, &aligns);
			if( sepLn > ln ) {
				QList<QStringList> rows;
				QVector<int> rowSrcLines;
				QVector<int> rowStartPos;
				QList<QVector<int>> rowCellCols;
				QList<QVector<int>> rowCellRawEnds;
				const int gfmHeaderRows = sepLn - ln;
				for( int hln = ln; hln < sepLn; ++hln ) {
					mgr.setLineType(hln, LineMgr::LT_TABLE);
					QStringList hCells;
					QVector<int> hCols;
					QVector<int> hRawEnds;
					parseGfmTableRow(lines[hln], hCells, &hCols, &hRawEnds);
					rows.append(hCells);
					rowSrcLines.append(hln);
					rowStartPos.append(lineStarts[hln]);
					rowCellCols.append(hCols);
					rowCellRawEnds.append(hRawEnds);
				}
				mgr.setLineType(sepLn, LineMgr::LT_TABLE);
				ln = sepLn;	//	区切り行を消費
				bool tblComment = false;
				while( ln + 1 < nLines ) {
					bool commentOnly = false;
					const QString cleaned = stripHtmlComments(lines[ln + 1], tblComment, commentOnly);
					if( commentOnly ) {
						++ln;
						mgr.setLineType(ln, LineMgr::LT_TABLE);
						continue;
					}
					QStringList rowCells;
					QVector<int> rowCols;
					QVector<int> rowRawEnds;
					if( !parseGfmTableRow(cleaned, rowCells, &rowCols, &rowRawEnds) )
						break;
					++ln;
					mgr.setLineType(ln, LineMgr::LT_TABLE);
					rows.append(rowCells);
					rowSrcLines.append(ln);
					rowStartPos.append(lineStarts[ln]);
					rowCellCols.append(rowCols);
					rowCellRawEnds.append(rowRawEnds);
				}
				const bool hasTopCap = st.pendingTableCaption;
				st.pendingTableCaption = false;
				QString footText;
				int footCol = 0;
				const bool hasFooter = (ln + 1 < nLines && parseTableCaptionLine(lines[ln + 1], footText, &footCol));
				insertStyledTable(cursor, rows, rowSrcLines, rowStartPos, rowCellCols, rowCellRawEnds, aligns, st, srcLineToBlock, blockToSrcLine, &syncSpans, gfmHeaderRows, QString(), hasTopCap, hasFooter);
				if( hasFooter ) {
					++ln;
					mgr.setLineType(ln, LineMgr::LT_BODY);
					insertTableCaptionBlock(cursor, footText, false, st, ln, lineStarts[ln] + footCol, srcLineToBlock, blockToSrcLine, &syncSpans);
				}
				continue;
			}
		}

		const LineMgr::LineType type = parseAndAppendLine(cursor, line, st, ln, lineStarts[ln], &syncSpans);
		mgr.setLineType(ln, type);
		if( st.lastLineEmitted ) {
			const int bn = cursor.block().blockNumber();
			srcLineToBlock[ln] = bn;
			if( blockToSrcLine.size() <= bn )
				blockToSrcLine.resize(bn + 1, ln);
			blockToSrcLine[bn] = ln;
		}
	}
	return ln;
}

void MarkdownPreview::processAsyncChunk()
{
	if( !m_async || !m_async->srcDoc ) {
		cancelAsyncBuild();
		return;
	}
	constexpr int kChunkLines = 400;
	const QSignalBlocker blocker(verticalScrollBar());
	const QSignalBlocker selfBlocker(this);
	QTextDocument *doc = document();
	QTextCursor cursor(doc);
	cursor.movePosition(QTextCursor::End);
	cursor.beginEditBlock();

	AsyncBuildState &a = *m_async;
	ViewLineMgr &mgr = a.srcDoc->lineMgr();
	if( mgr.lineCount() != a.nLines || static_cast<int>(a.srcDoc->characterCount()) != a.totalSrcChars ) {
		cursor.endEditBlock();
		cancelAsyncBuild();
		return;
	}
	a.nextLine = appendMarkdownLinesRange(
		cursor, a.lines, a.lineStarts, a.nextLine, a.nextLine + kChunkLines,
		a.st, mgr, m_srcLineToBlock, m_blockToSrcLine, m_syncSpans, &m_keisenBlocks, &m_boxBlocks);

	if( a.nextLine < a.nLines ) {
		cursor.endEditBlock();
		doc->setModified(false);
		if( m_asyncTimer )
			m_asyncTimer->start();
		return;
	}

	if( a.st.inQuote )
		finishBlockMarginIfNeeded(cursor, kBlockQuote);
	if( a.st.inCodeBlock && a.st.codeHasLines )
		finishBlockMarginIfNeeded(cursor, kBlockCode);
	flushFootnotesIfNeeded(cursor, a.st);
	cursor.endEditBlock();
	updateTableCaptionAlignments(doc);

	m_prevSrcLineCount = a.nLines;
	m_prevSrcCharCount = a.totalSrcChars;
	m_prevHasMultiLineState = a.st.inCodeBlock || a.st.inHtmlComment || a.st.inQuote || a.st.sawHtmlComment || a.st.inStyleBlock || a.st.sawStyle || a.st.sawDiv || !a.st.divStack.isEmpty();
	m_hasImages = a.st.hasImages;
	m_lastImageMaxWidth = a.maxWInt;
	syncPageScrollBar();
	doc->setModified(false);
	if( QScrollBar *sb = verticalScrollBar() )
		sb->setValue(qMin(a.prevScroll, sb->maximum()));

	const bool applyCursor = a.hasPendingCursor;
	const int pendingPos = a.pendingSrcPos;
	const int pendingAnchor = a.pendingSrcAnchor;
	m_async.reset();
	if( applyCursor )
		setCursorFromSrcPos(pendingPos, pendingAnchor);
}

void MarkdownPreview::setMarkdown(TextDocument *srcDoc)
{
	cancelAsyncBuild();
	m_clampedPrvPos = -1;
	m_clampedSrcPos = -1;
	if( !srcDoc ) {
		m_srcLineToBlock.clear();
		m_blockToSrcLine.clear();
		m_syncSpans.clear();
		m_keisenBlocks.clear();
		clearKeisenCursor();
		m_boxBlocks.clear();
		clearBoxCursor();
		m_footnoteSrcLines.clear();
		m_pageFootnotes.clear();
		clearDynamicResources();
		m_hasImages = false;
		m_lastImageMaxWidth = -1;
		clear();
		return;
	}
	++m_fullConvertCount;

	const QSignalBlocker blocker(verticalScrollBar());
	const QSignalBlocker selfBlocker(this);
	const int prevScroll = verticalScrollBar() ? verticalScrollBar()->value() : 0;

	QTextDocument *doc = document();
	clearDynamicResources();
	doc->clear();

	ParseState st;
	st.basePt = doc->defaultFont().pointSizeF() > 0.0 ? doc->defaultFont().pointSizeF() : 10.0;
	const int maxWInt = effectiveMaxImageWidth();
	st.maxImgWidth = static_cast<qreal>(maxWInt);
	st.devicePixelRatio = qMax(1.0, devicePixelRatioF());
	st.tableHeaderColor = m_tableHeaderColor;
	st.tableZebraColor1 = m_tableZebraColor1;
	st.tableZebraColor2 = m_tableZebraColor2;
	st.codeBlockBgColor = m_codeBlockBgColor;
	st.quoteBgColor = m_quoteBgColor;
	st.suppressInlineFootnotes = m_pageLayoutMode;
	st.dynamicResources = &m_dynamicResources;
	ViewLineMgr &mgr = srcDoc->lineMgr();
	const int nLines = mgr.lineCount();
	QStringList lines;
	QVector<int> lineStarts;
	lines.reserve(nLines);
	lineStarts.reserve(nLines);
	for( int ln = 0; ln < nLines; ++ln ) {
		lineStarts.append(static_cast<int>(mgr.lineStartPos(ln)));
		QString line = srcDoc->findBlockByNumber(ln).text();
		if( line.endsWith(QChar('\n')) ) line.chop(1);
		if( line.endsWith(QChar('\r')) ) line.chop(1);
		lines.append(line);
	}
	m_srcLineToBlock.fill(-1, nLines);
	m_blockToSrcLine.clear();
	m_syncSpans.clear();
	m_syncSpans.reserve(nLines * 2);
	m_keisenBlocks.clear();
	clearKeisenCursor();
	m_boxBlocks.clear();
	clearBoxCursor();
	m_footnoteSrcLines.clear();
	st.footnoteSrcLines = &m_footnoteSrcLines;

	constexpr int kAsyncThresholdLines = 1000;
	if( nLines > kAsyncThresholdLines ) {
		m_prevSrcLineCount = 0;
		m_prevSrcCharCount = 0;
		m_prevHasMultiLineState = false;
		auto state = std::make_unique<AsyncBuildState>();
		state->srcDoc = srcDoc;
		state->lines = std::move(lines);
		state->lineStarts = std::move(lineStarts);
		state->st = st;
		state->nextLine = 0;
		state->nLines = nLines;
		state->totalSrcChars = static_cast<int>(srcDoc->characterCount());
		state->prevScroll = prevScroll;
		state->maxWInt = maxWInt;
		m_async = std::move(state);
		processAsyncChunk();
		return;
	}

	QTextCursor cursor(doc);
	cursor.beginEditBlock();
	appendMarkdownLinesRange(cursor, lines, lineStarts, 0, nLines, st, mgr, m_srcLineToBlock, m_blockToSrcLine, m_syncSpans, &m_keisenBlocks, &m_boxBlocks);
	if( st.inQuote )
		finishBlockMarginIfNeeded(cursor, kBlockQuote);
	if( st.inCodeBlock && st.codeHasLines )
		finishBlockMarginIfNeeded(cursor, kBlockCode);
	flushFootnotesIfNeeded(cursor, st);

	cursor.endEditBlock();
	updateTableCaptionAlignments(doc);
	m_prevSrcLineCount = nLines;
	m_prevSrcCharCount = static_cast<int>(srcDoc->characterCount());
	m_prevHasMultiLineState = st.inCodeBlock || st.inHtmlComment || st.inQuote || st.sawHtmlComment || st.inStyleBlock || st.sawStyle || st.sawDiv || !st.divStack.isEmpty();
	m_hasImages = st.hasImages;
	m_lastImageMaxWidth = maxWInt;
	syncPageScrollBar();
	if( m_pageLayoutMode )
		scheduleSyncPageScrollBar();
	doc->setModified(false);
	if( QScrollBar *sb = verticalScrollBar() )
		sb->setValue(qMin(prevScroll, sb->maximum()));
}

static bool isSimpleLineType(LineMgr::LineType t)
{
	return t == LineMgr::LT_BODY || t == LineMgr::LT_HEADING;
}

static bool isSimpleSingleLine(const QString &line)
{
	if( line.contains(QStringLiteral("<!--")) || line.contains(QStringLiteral("-->")) || line.contains(QChar('|')) || line.contains(QStringLiteral("^["))
		|| line.contains(QStringLiteral("<div"), Qt::CaseInsensitive) || line.contains(QStringLiteral("</div"), Qt::CaseInsensitive)
		|| line.contains(QStringLiteral("<style"), Qt::CaseInsensitive) || line.contains(QStringLiteral("</style"), Qt::CaseInsensitive) )
		return false;
	qsizetype i = 0;
	while( i < line.size() && (line[i] == QChar(' ') || line[i] == QChar('\t')) )
		++i;
	const QStringView rest = QStringView(line).mid(i);
	if( rest.isEmpty() )
		return true;
	const QChar c0 = rest[0];
	if( c0 == QChar('`') && rest.startsWith(u"```") )
		return false;
	if( c0 == QChar('>') )
		return false;
	if( rest.startsWith(u"Table:", Qt::CaseInsensitive) )
		return false;
	if( c0 == QChar('[') ) {
		int dummyIndent = 0;
		BoxOptions dummyOpt;
		QString dummyText;
		if( parseBoxLine(line, dummyIndent, dummyOpt, dummyText) )
			return false;
	}
	if( (c0 == QChar('-') || c0 == QChar('*') || c0 == QChar('+'))
		&& (rest.size() >= 2 && (rest[1] == QChar(' ') || rest[1] == QChar('\t'))) )
		return false;
	if( (c0 == QChar('-') || c0 == QChar('*') || c0 == QChar('_') || c0 == QChar('=')) && rest.size() >= 3 ) {
		bool allSame = true;
		for( qsizetype k = 0; k < rest.size(); ++k ) {
			if( rest[k] != c0 && rest[k] != QChar(' ') && rest[k] != QChar('\t') ) {
				allSame = false;
				break;
			}
		}
		if( allSame )
			return false;
	}
	if( c0 >= QChar('0') && c0 <= QChar('9') ) {
		qsizetype d = 0;
		while( d < rest.size() && rest[d] >= QChar('0') && rest[d] <= QChar('9') )
			++d;
		if( d < rest.size() && (rest[d] == QChar('.') || rest[d] == QChar(')'))
			&& d + 1 < rest.size() && (rest[d + 1] == QChar(' ') || rest[d + 1] == QChar('\t')) )
			return false;
	}
	return true;
}

void MarkdownPreview::updateMarkdown(TextDocument *srcDoc, int hintSrcLine, bool *outHeadingsChanged)
{
	if( outHeadingsChanged )
		*outHeadingsChanged = true;
	if( !srcDoc ) {
		cancelAsyncBuild();
		clearDynamicResources();
		clear();
		m_srcLineToBlock.clear();
		m_blockToSrcLine.clear();
		m_syncSpans.clear();
		m_keisenBlocks.clear();
		clearKeisenCursor();
		m_boxBlocks.clear();
		clearBoxCursor();
		m_footnoteSrcLines.clear();
		m_prevSrcLineCount = 0;
		m_prevSrcCharCount = 0;
		m_prevHasMultiLineState = false;
		return;
	}

	QTextDocument *doc = document();
	ViewLineMgr &mgr = srcDoc->lineMgr();
	const int nLines = mgr.lineCount();
	const int newTotalSrcChars = static_cast<int>(srcDoc->characterCount());

	//	Fast Path (Checkbox): チェックボックスの ON/OFF 切替のみをインプレース更新（全文再構築や他ブロックへの影響を防ぐ）
	if( !m_async
		&& nLines == m_prevSrcLineCount
		&& newTotalSrcChars == m_prevSrcCharCount
		&& hintSrcLine >= 0 && hintSrcLine < nLines
		&& m_srcLineToBlock.size() == nLines
		&& mgr.lineType(hintSrcLine) == LineMgr::LT_CHECKBOX )
	{
		const int bn = m_srcLineToBlock[hintSrcLine];
		QTextBlock block = (bn >= 0 && bn < doc->blockCount()) ? doc->findBlockByNumber(bn) : QTextBlock();
		if( block.isValid() && block.userState() == kBlockCheckbox ) {
			QString line = srcDoc->findBlockByNumber(hintSrcLine).text();
			if( line.endsWith(QChar('\n')) ) line.chop(1);
			if( line.endsWith(QChar('\r')) ) line.chop(1);
			int indent = 0;
			bool checked = false;
			QString parsedText;
			if( parseCheckbox(line, indent, checked, parsedText) ) {
				QTextCursor cur(block);
				QTextList *curList = cur.currentList();
				const auto targetMarker = checked
					? QTextBlockFormat::MarkerType::Checked
					: QTextBlockFormat::MarkerType::Unchecked;
				if( curList && curList->format().indent() == indent + 1 && block.blockFormat().marker() != targetMarker ) {
					const QSignalBlocker blocker(verticalScrollBar());
					const QSignalBlocker selfBlocker(this);
					QTextBlockFormat bf = cur.blockFormat();
					bf.setMarker(targetMarker);
					cur.setBlockFormat(bf);
					doc->setModified(false);
					if( outHeadingsChanged )
						*outHeadingsChanged = false;
					viewport()->update();
					++m_diffLineCount;
					return;
				}
			}
		}
	}

	//	Fast Path A: 単一行インプレース編集（本文・見出しの1文字入力/削除等）
	if( !m_async && !m_prevHasMultiLineState
		&& nLines == m_prevSrcLineCount
		&& hintSrcLine >= 0 && hintSrcLine < nLines
		&& m_srcLineToBlock.size() == nLines
		&& !m_footnoteSrcLines.contains(hintSrcLine)
		&& isSimpleLineType(mgr.lineType(hintSrcLine))
		&& (hintSrcLine == 0 || isSimpleLineType(mgr.lineType(hintSrcLine - 1)))
		&& (hintSrcLine + 1 >= nLines || isSimpleLineType(mgr.lineType(hintSrcLine + 1))) )
	{
		const int bn = m_srcLineToBlock[hintSrcLine];
		QTextBlock block = (bn >= 0 && bn < doc->blockCount()) ? doc->findBlockByNumber(bn) : QTextBlock();
		if( block.isValid() && block.blockFormat().indent() == 0 ) {
			QTextCursor checkCur(block);
			if( !checkCur.currentTable() && !checkCur.currentList() ) {
				QString line = srcDoc->findBlockByNumber(hintSrcLine).text();
				if( line.endsWith(QChar('\n')) ) line.chop(1);
				if( line.endsWith(QChar('\r')) ) line.chop(1);
				QString dummyHeading;
				const bool safeHeadingForFootnotes = m_footnoteSrcLines.isEmpty()
					|| (mgr.lineType(hintSrcLine) != LineMgr::LT_HEADING && parseHeading(line, dummyHeading) == 0);
				if( safeHeadingForFootnotes && isSimpleSingleLine(line) ) {
					const QSignalBlocker blocker(verticalScrollBar());
					const QSignalBlocker selfBlocker(this);
					const int prevScroll = verticalScrollBar() ? verticalScrollBar()->value() : 0;

					const LineMgr::LineType oldType = mgr.lineType(hintSrcLine);
					const int oldBlockPos = block.position();
					const int oldBlockTextLen = qMax(0, block.length() - 1);

					QTextCursor cursor(doc);
					cursor.beginEditBlock();
					cursor.setPosition(oldBlockPos);
					cursor.setPosition(oldBlockPos + oldBlockTextLen, QTextCursor::KeepAnchor);
					cursor.removeSelectedText();

					ParseState st;
					st.basePt = doc->defaultFont().pointSizeF() > 0.0 ? doc->defaultFont().pointSizeF() : 10.0;
					const int maxWInt = qMax(0, viewport()->width() - 24);
					st.maxImgWidth = static_cast<qreal>(maxWInt);
					st.tableHeaderColor = m_tableHeaderColor;
					st.tableZebraColor1 = m_tableZebraColor1;
					st.tableZebraColor2 = m_tableZebraColor2;
					st.hasEmittedBlock = false;

					QVector<SyncSpan> newSpans;
					const int lineStartPos = static_cast<int>(mgr.lineStartPos(hintSrcLine));
					const LineMgr::LineType newType = parseAndAppendLine(cursor, line, st, hintSrcLine, lineStartPos, &newSpans);
					cursor.endEditBlock();

					if( st.lastLineEmitted ) {
						const int newBlockTextLen = qMax(0, cursor.block().length() - 1);
						const int deltaPrv = newBlockTextLen - oldBlockTextLen;
						const int deltaSrc = newTotalSrcChars - m_prevSrcCharCount;

						auto itFirst = std::lower_bound(
							m_syncSpans.begin(), m_syncSpans.end(), oldBlockPos,
							[](const SyncSpan &s, int p) { return s.prvPos < p; });
						const int oldBlockEnd = oldBlockPos + oldBlockTextLen;
						auto itEnd = itFirst;
						while( itEnd != m_syncSpans.end() && itEnd->prvPos <= oldBlockEnd )
							++itEnd;

						const qsizetype firstIdx = itFirst - m_syncSpans.begin();
						const qsizetype oldCnt = itEnd - itFirst;
						const qsizetype newCnt = newSpans.size();
						if( oldCnt == newCnt ) {
							for( qsizetype k = 0; k < newCnt; ++k )
								m_syncSpans[firstIdx + k] = newSpans[k];
						} else {
							m_syncSpans.erase(itFirst, itEnd);
							for( qsizetype k = 0; k < newCnt; ++k )
								m_syncSpans.insert(firstIdx + k, newSpans[k]);
						}
						if( deltaSrc != 0 || deltaPrv != 0 ) {
							for( qsizetype k = firstIdx + newCnt; k < m_syncSpans.size(); ++k ) {
								m_syncSpans[k].srcPos += deltaSrc;
								m_syncSpans[k].prvPos += deltaPrv;
							}
							shiftKeisenBlocks(oldBlockEnd, deltaPrv, deltaSrc, 0);
							shiftBoxBlocks(oldBlockEnd, deltaPrv, deltaSrc, 0);
						}

						mgr.setLineType(hintSrcLine, newType);
						m_prevSrcCharCount = newTotalSrcChars;
						if( st.hasImages ) m_hasImages = true;
						doc->setModified(false);
						if( QScrollBar *sb = verticalScrollBar() )
							sb->setValue(qMin(prevScroll, sb->maximum()));
						if( outHeadingsChanged )
							*outHeadingsChanged = (oldType == LineMgr::LT_HEADING || newType == LineMgr::LT_HEADING);
						++m_diffLineCount;
						if( m_pageLayoutMode )
							scheduleSyncPageScrollBar();
						return;
					}
				}
			}
		}
	}

	//	Fast Path B: 任意位置（先頭・途中・末尾）での改行による1行→2行分割
	if( !m_async && !m_prevHasMultiLineState
		&& nLines == m_prevSrcLineCount + 1
		&& m_prevSrcLineCount > 0
		&& hintSrcLine >= 1 && hintSrcLine < nLines
		&& m_srcLineToBlock.size() == m_prevSrcLineCount )
	{
		const int ln0 = hintSrcLine - 1;
		const int ln1 = hintSrcLine;
		const LineMgr::LineType oldType0 = mgr.lineType(ln0);
		if( !m_footnoteSrcLines.contains(ln0)
			&& isSimpleLineType(oldType0)
			&& (ln0 == 0 || isSimpleLineType(mgr.lineType(ln0 - 1)))
			&& (ln1 + 1 >= nLines || isSimpleLineType(mgr.lineType(ln1 + 1))) )
		{
			const int bn = m_srcLineToBlock[ln0];
			QTextBlock block = (bn >= 0 && bn < doc->blockCount()) ? doc->findBlockByNumber(bn) : QTextBlock();
			if( block.isValid() && block.blockFormat().indent() == 0 ) {
				QTextCursor checkCur(block);
				if( !checkCur.currentTable() && !checkCur.currentList() ) {
					QString line0 = srcDoc->findBlockByNumber(ln0).text();
					if( line0.endsWith(QChar('\n')) ) line0.chop(1);
					if( line0.endsWith(QChar('\r')) ) line0.chop(1);
					QString line1 = srcDoc->findBlockByNumber(ln1).text();
					if( line1.endsWith(QChar('\n')) ) line1.chop(1);
					if( line1.endsWith(QChar('\r')) ) line1.chop(1);
					QString dummyHeading;
					const bool safeHeadingForFootnotes = m_footnoteSrcLines.isEmpty()
						|| (oldType0 != LineMgr::LT_HEADING && parseHeading(line0, dummyHeading) == 0 && parseHeading(line1, dummyHeading) == 0);
					if( safeHeadingForFootnotes && isSimpleSingleLine(line0) && isSimpleSingleLine(line1) ) {
						const QSignalBlocker blocker(verticalScrollBar());
						const QSignalBlocker selfBlocker(this);
						const int prevScroll = verticalScrollBar() ? verticalScrollBar()->value() : 0;

						const int oldBlockPos = block.position();
						const int oldBlockTextLen = qMax(0, block.length() - 1);

						QTextCursor cursor(doc);
						cursor.beginEditBlock();
						cursor.setPosition(oldBlockPos);
						cursor.setPosition(oldBlockPos + oldBlockTextLen, QTextCursor::KeepAnchor);
						cursor.removeSelectedText();

						ParseState st;
						st.basePt = doc->defaultFont().pointSizeF() > 0.0 ? doc->defaultFont().pointSizeF() : 10.0;
						const int maxWInt = qMax(0, viewport()->width() - 24);
						st.maxImgWidth = static_cast<qreal>(maxWInt);
						st.tableHeaderColor = m_tableHeaderColor;
						st.tableZebraColor1 = m_tableZebraColor1;
						st.tableZebraColor2 = m_tableZebraColor2;
						st.hasEmittedBlock = false;

						QVector<SyncSpan> newSpans;
						const LineMgr::LineType newType0 = parseAndAppendLine(
							cursor, line0, st, ln0, static_cast<int>(mgr.lineStartPos(ln0)), &newSpans);
						const bool emitted0 = st.lastLineEmitted;
						const int bn0 = cursor.block().blockNumber();
						const int blk0Len = cursor.block().length();

						const LineMgr::LineType newType1 = parseAndAppendLine(
							cursor, line1, st, ln1, static_cast<int>(mgr.lineStartPos(ln1)), &newSpans);
						const bool emitted1 = st.lastLineEmitted;
						const int bn1 = cursor.block().blockNumber();
						const int blk1Len = cursor.block().length();
						cursor.endEditBlock();

						if( emitted0 && emitted1 && bn0 == bn && bn1 == bn + 1 ) {
							const int deltaPrv = (blk0Len + blk1Len - 1) - oldBlockTextLen;
							const int deltaSrc = newTotalSrcChars - m_prevSrcCharCount;

							auto itFirst = std::lower_bound(
								m_syncSpans.begin(), m_syncSpans.end(), oldBlockPos,
								[](const SyncSpan &s, int p) { return s.prvPos < p; });
							const int oldBlockEnd = oldBlockPos + oldBlockTextLen;
							auto itEnd = itFirst;
							while( itEnd != m_syncSpans.end() && itEnd->prvPos <= oldBlockEnd )
								++itEnd;

							const qsizetype firstIdx = itFirst - m_syncSpans.begin();
							const qsizetype oldCnt = itEnd - itFirst;
							const qsizetype newCnt = newSpans.size();
							if( oldCnt == newCnt ) {
								for( qsizetype k = 0; k < newCnt; ++k )
									m_syncSpans[firstIdx + k] = newSpans[k];
							} else {
								m_syncSpans.erase(itFirst, itEnd);
								for( qsizetype k = 0; k < newCnt; ++k )
									m_syncSpans.insert(firstIdx + k, newSpans[k]);
							}
							if( deltaSrc != 0 || deltaPrv != 0 ) {
								for( qsizetype k = firstIdx + newCnt; k < m_syncSpans.size(); ++k ) {
									m_syncSpans[k].srcPos += deltaSrc;
									m_syncSpans[k].prvPos += deltaPrv;
								}
							}
							shiftKeisenBlocks(oldBlockEnd, deltaPrv, deltaSrc, 1);
							shiftBoxBlocks(oldBlockEnd, deltaPrv, deltaSrc, 1);

							m_srcLineToBlock.insert(ln1, bn1);
							for( int k = ln1 + 1; k < m_srcLineToBlock.size(); ++k ) {
								if( m_srcLineToBlock[k] >= 0 )
									++m_srcLineToBlock[k];
							}
							if( bn1 <= m_blockToSrcLine.size() )
								m_blockToSrcLine.insert(bn1, ln1);
							else {
								m_blockToSrcLine.resize(bn1 + 1, ln1);
								m_blockToSrcLine[bn1] = ln1;
							}
							for( int k = bn1 + 1; k < m_blockToSrcLine.size(); ++k )
								++m_blockToSrcLine[k];
							if( !m_footnoteSrcLines.isEmpty() ) {
								QSet<int> shifted;
								shifted.reserve(m_footnoteSrcLines.size());
								for( int fnLn : m_footnoteSrcLines )
									shifted.insert(fnLn >= ln1 ? (fnLn + 1) : fnLn);
								m_footnoteSrcLines = std::move(shifted);
							}

							mgr.setLineType(ln0, newType0);
							mgr.setLineType(ln1, newType1);
							m_prevSrcLineCount = nLines;
							m_prevSrcCharCount = newTotalSrcChars;
							if( st.hasImages ) m_hasImages = true;
							doc->setModified(false);
							if( QScrollBar *sb = verticalScrollBar() )
								sb->setValue(qMin(prevScroll, sb->maximum()));
							if( outHeadingsChanged )
								*outHeadingsChanged = (oldType0 == LineMgr::LT_HEADING || newType0 == LineMgr::LT_HEADING || newType1 == LineMgr::LT_HEADING);
							++m_diffSplitCount;
							if( m_pageLayoutMode )
								scheduleSyncPageScrollBar();
							return;
						}
					}
				}
			}
		}
	}

	//	Fast Path C: 改行削除・1行削除による2行→1行統合（Backspace / Delete / dd 等）
	if( !m_async && !m_prevHasMultiLineState
		&& nLines == m_prevSrcLineCount - 1
		&& nLines > 0
		&& hintSrcLine >= 0 && hintSrcLine < nLines
		&& m_srcLineToBlock.size() == m_prevSrcLineCount )
	{
		const int ln0 = hintSrcLine;
		const LineMgr::LineType oldType0 = mgr.lineType(ln0);
		if( !m_footnoteSrcLines.contains(ln0) && !m_footnoteSrcLines.contains(ln0 + 1)
			&& isSimpleLineType(oldType0)
			&& (ln0 == 0 || isSimpleLineType(mgr.lineType(ln0 - 1)))
			&& (ln0 + 1 >= nLines || isSimpleLineType(mgr.lineType(ln0 + 1))) )
		{
			const int bn0 = m_srcLineToBlock[ln0];
			const int bn1 = m_srcLineToBlock[ln0 + 1];
			if( bn0 >= 0 && bn1 == bn0 + 1 && bn1 < doc->blockCount() ) {
				QTextBlock block0 = doc->findBlockByNumber(bn0);
				QTextBlock block1 = doc->findBlockByNumber(bn1);
				if( block0.isValid() && block1.isValid()
					&& block0.blockFormat().indent() == 0 && block1.blockFormat().indent() == 0 ) {
					QTextCursor c0(block0), c1(block1);
					if( !c0.currentTable() && !c0.currentList() && !c1.currentTable() && !c1.currentList() ) {
						QString line0 = srcDoc->findBlockByNumber(ln0).text();
						if( line0.endsWith(QChar('\n')) ) line0.chop(1);
						if( line0.endsWith(QChar('\r')) ) line0.chop(1);
						QString dummyHeading;
						const bool safeHeadingForFootnotes = m_footnoteSrcLines.isEmpty()
							|| (oldType0 != LineMgr::LT_HEADING && parseHeading(line0, dummyHeading) == 0);
						if( safeHeadingForFootnotes && isSimpleSingleLine(line0) ) {
							const QSignalBlocker blocker(verticalScrollBar());
							const QSignalBlocker selfBlocker(this);
							const int prevScroll = verticalScrollBar() ? verticalScrollBar()->value() : 0;

							const int oldStart = block0.position();
							const int blk0Len = block0.length();
							const int blk1Len = block1.length();
							const int oldEnd = block1.position() + qMax(0, blk1Len - 1);

							QTextCursor cursor(doc);
							cursor.beginEditBlock();
							cursor.setPosition(oldStart);
							cursor.setPosition(oldEnd, QTextCursor::KeepAnchor);
							cursor.removeSelectedText();

							ParseState st;
							st.basePt = doc->defaultFont().pointSizeF() > 0.0 ? doc->defaultFont().pointSizeF() : 10.0;
							const int maxWInt = qMax(0, viewport()->width() - 24);
							st.maxImgWidth = static_cast<qreal>(maxWInt);
							st.tableHeaderColor = m_tableHeaderColor;
							st.tableZebraColor1 = m_tableZebraColor1;
							st.tableZebraColor2 = m_tableZebraColor2;
							st.hasEmittedBlock = false;

							QVector<SyncSpan> newSpans;
							const LineMgr::LineType newType = parseAndAppendLine(
								cursor, line0, st, ln0, static_cast<int>(mgr.lineStartPos(ln0)), &newSpans);
							const int newBlkLen = cursor.block().length();
							cursor.endEditBlock();

							if( st.lastLineEmitted && cursor.block().blockNumber() == bn0 ) {
								const int deltaPrv = newBlkLen - (blk0Len + blk1Len);
								const int deltaSrc = newTotalSrcChars - m_prevSrcCharCount;

								auto itFirst = std::lower_bound(
									m_syncSpans.begin(), m_syncSpans.end(), oldStart,
									[](const SyncSpan &s, int p) { return s.prvPos < p; });
								auto itEnd = itFirst;
								while( itEnd != m_syncSpans.end() && itEnd->prvPos <= oldEnd )
									++itEnd;

								const qsizetype firstIdx = itFirst - m_syncSpans.begin();
								const qsizetype oldCnt = itEnd - itFirst;
								const qsizetype newCnt = newSpans.size();
								if( oldCnt == newCnt ) {
									for( qsizetype k = 0; k < newCnt; ++k )
										m_syncSpans[firstIdx + k] = newSpans[k];
								} else {
									m_syncSpans.erase(itFirst, itEnd);
									for( qsizetype k = 0; k < newCnt; ++k )
										m_syncSpans.insert(firstIdx + k, newSpans[k]);
								}
								if( deltaSrc != 0 || deltaPrv != 0 ) {
									for( qsizetype k = firstIdx + newCnt; k < m_syncSpans.size(); ++k ) {
										m_syncSpans[k].srcPos += deltaSrc;
										m_syncSpans[k].prvPos += deltaPrv;
									}
								}
								shiftKeisenBlocks(oldEnd, deltaPrv, deltaSrc, -1);
								shiftBoxBlocks(oldEnd, deltaPrv, deltaSrc, -1);

								m_srcLineToBlock.removeAt(ln0 + 1);
								for( int k = ln0 + 1; k < m_srcLineToBlock.size(); ++k ) {
									if( m_srcLineToBlock[k] >= 0 )
										--m_srcLineToBlock[k];
								}
								if( bn1 < m_blockToSrcLine.size() )
									m_blockToSrcLine.removeAt(bn1);
								for( int k = bn1; k < m_blockToSrcLine.size(); ++k )
									--m_blockToSrcLine[k];
								if( !m_footnoteSrcLines.isEmpty() ) {
									QSet<int> shifted;
									shifted.reserve(m_footnoteSrcLines.size());
									for( int fnLn : m_footnoteSrcLines )
										shifted.insert(fnLn > ln0 ? (fnLn - 1) : fnLn);
									m_footnoteSrcLines = std::move(shifted);
								}

								mgr.setLineType(ln0, newType);
								m_prevSrcLineCount = nLines;
								m_prevSrcCharCount = newTotalSrcChars;
								if( st.hasImages ) m_hasImages = true;
								doc->setModified(false);
								if( QScrollBar *sb = verticalScrollBar() )
									sb->setValue(qMin(prevScroll, sb->maximum()));
								if( outHeadingsChanged )
									*outHeadingsChanged = true;
								++m_diffMergeCount;
								if( m_pageLayoutMode )
									scheduleSyncPageScrollBar();
								return;
							}
						}
					}
				}
			}
		}
	}

	//	Fast Path S: 脚注等を含む単一行編集を、該当 # / ## セクション単位で部分再構築
	//	※脚注は文書通し連番のため、脚注が存在する文書または脚注編集時は全文再構築へフォールバック
	if( !m_async && !m_prevHasMultiLineState
		&& m_footnoteSrcLines.isEmpty()
		&& nLines == m_prevSrcLineCount
		&& hintSrcLine >= 0 && hintSrcLine < nLines
		&& !srcDoc->findBlockByNumber(hintSrcLine).text().contains(QStringLiteral("^["))
		&& m_srcLineToBlock.size() == nLines
		&& mgr.lineType(hintSrcLine) != LineMgr::LT_HEADING )
	{
		auto getTrimmedLine = [srcDoc](int ln) {
			QString s = srcDoc->findBlockByNumber(ln).text();
			if( s.endsWith(QChar('\n')) ) s.chop(1);
			if( s.endsWith(QChar('\r')) ) s.chop(1);
			return s;
		};
		auto isSectionHeading = [&getTrimmedLine, &mgr, hintSrcLine](int ln) {
			if( ln != hintSrcLine && mgr.lineType(ln) != LineMgr::LT_HEADING )
				return false;
			QString dummy;
			const int lv = parseHeading(getTrimmedLine(ln), dummy);
			return lv == 1 || lv == 2;
		};
		if( !isSectionHeading(hintSrcLine) ) {
			int secStartLn = 0;
			for( int ln = hintSrcLine - 1; ln >= 0; --ln ) {
				if( isSectionHeading(ln) ) {
					secStartLn = ln;
					break;
				}
			}
			int secEndLn = nLines;
			for( int ln = hintSrcLine + 1; ln < nLines; ++ln ) {
				if( isSectionHeading(ln) ) {
					secEndLn = ln;
					break;
				}
			}
			bool hasTableInSec = false;
			for( int ln = secStartLn; ln < secEndLn; ++ln ) {
				if( mgr.lineType(ln) == LineMgr::LT_TABLE || mgr.lineType(ln) == LineMgr::LT_CODE_FENCE ) {
					hasTableInSec = true;
					break;
				}
			}
			if( !hasTableInSec && !(secStartLn == 0 && secEndLn == nLines) ) {
				int firstBn = -1;
				for( int ln = secStartLn; ln < secEndLn; ++ln ) {
					if( m_srcLineToBlock[ln] >= 0 ) {
						firstBn = m_srcLineToBlock[ln];
						break;
					}
				}
				const int endBn = (secEndLn < nLines) ? m_srcLineToBlock[secEndLn] : doc->blockCount();
				if( firstBn >= 0 && endBn > firstBn && endBn <= doc->blockCount() ) {
					QTextBlock firstBlk = doc->findBlockByNumber(firstBn);
					QTextBlock lastBlk = doc->findBlockByNumber(endBn - 1);
					if( firstBlk.isValid() && lastBlk.isValid() ) {
						QTextCursor cFirst(firstBlk), cLast(lastBlk);
						if( !cFirst.currentTable() && !cFirst.currentList() && !cLast.currentTable() && !cLast.currentList() ) {
							const QSignalBlocker blocker(verticalScrollBar());
							const QSignalBlocker selfBlocker(this);
							const int prevScroll = verticalScrollBar() ? verticalScrollBar()->value() : 0;

							const int oldStart = firstBlk.position();
							const int oldEnd = lastBlk.position() + qMax(0, lastBlk.length() - 1);
							const int oldTotalChars = (lastBlk.position() + lastBlk.length()) - oldStart;

							QStringList secLines(secEndLn);
							QVector<int> secLineStarts(secEndLn, 0);
							for( int ln = secStartLn; ln < secEndLn; ++ln ) {
								secLineStarts[ln] = static_cast<int>(mgr.lineStartPos(ln));
								secLines[ln] = getTrimmedLine(ln);
							}

							QTextCursor cursor(doc);
							cursor.beginEditBlock();
							cursor.setPosition(oldStart);
							cursor.setPosition(oldEnd, QTextCursor::KeepAnchor);
							cursor.removeSelectedText();

							const bool oldIsHeading = (mgr.lineType(hintSrcLine) == LineMgr::LT_HEADING);
							ParseState st;
							st.basePt = doc->defaultFont().pointSizeF() > 0.0 ? doc->defaultFont().pointSizeF() : 10.0;
							const int maxWInt = qMax(0, viewport()->width() - 24);
							st.maxImgWidth = static_cast<qreal>(maxWInt);
							st.devicePixelRatio = qMax(1.0, devicePixelRatioF());
							st.tableHeaderColor = m_tableHeaderColor;
							st.tableZebraColor1 = m_tableZebraColor1;
							st.tableZebraColor2 = m_tableZebraColor2;
							st.codeBlockBgColor = m_codeBlockBgColor;
							st.quoteBgColor = m_quoteBgColor;
							st.hasEmittedBlock = false;
							QSet<int> secFnLines;
							st.footnoteSrcLines = &secFnLines;
							st.dynamicResources = &m_dynamicResources;

							QVector<int> secSrcToBlock(secEndLn, -1);
							QVector<int> secBlockToSrc;
							QVector<SyncSpan> newSpans;
							appendMarkdownLinesRange(cursor, secLines, secLineStarts, secStartLn, secEndLn, st, mgr, secSrcToBlock, secBlockToSrc, newSpans);
							if( st.inQuote )
								finishBlockMarginIfNeeded(cursor, kBlockQuote);
							if( st.inCodeBlock && st.codeHasLines )
								finishBlockMarginIfNeeded(cursor, kBlockCode);
							flushFootnotesIfNeeded(cursor, st);
							const QTextBlock newLastBlk = cursor.block();
							cursor.endEditBlock();

							if( !st.inCodeBlock && !st.inHtmlComment && !st.inQuote && !st.sawHtmlComment && newLastBlk.isValid() ) {
								const int newEndBn = newLastBlk.blockNumber() + 1;
								const int deltaBlocks = newEndBn - endBn;
								const int newTotalChars = (newLastBlk.position() + newLastBlk.length()) - oldStart;
								const int deltaPrv = newTotalChars - oldTotalChars;
								const int deltaSrc = newTotalSrcChars - m_prevSrcCharCount;

								auto itFirst = std::lower_bound(
									m_syncSpans.begin(), m_syncSpans.end(), oldStart,
									[](const SyncSpan &s, int p) { return s.prvPos < p; });
								auto itEnd = itFirst;
								while( itEnd != m_syncSpans.end() && itEnd->prvPos <= oldEnd )
									++itEnd;
								const qsizetype firstIdx = itFirst - m_syncSpans.begin();
								m_syncSpans.erase(itFirst, itEnd);
								for( qsizetype k = 0; k < newSpans.size(); ++k )
									m_syncSpans.insert(firstIdx + k, newSpans[k]);
								if( deltaSrc != 0 || deltaPrv != 0 ) {
									for( qsizetype k = firstIdx + newSpans.size(); k < m_syncSpans.size(); ++k ) {
										m_syncSpans[k].srcPos += deltaSrc;
										m_syncSpans[k].prvPos += deltaPrv;
									}
								}
								shiftKeisenBlocks(oldEnd, deltaPrv, deltaSrc, deltaBlocks);
								shiftBoxBlocks(oldEnd, deltaPrv, deltaSrc, deltaBlocks);

								for( int ln = secStartLn; ln < secEndLn; ++ln )
									m_srcLineToBlock[ln] = secSrcToBlock[ln];
								if( deltaBlocks != 0 ) {
									for( int ln = secEndLn; ln < nLines; ++ln ) {
										if( m_srcLineToBlock[ln] >= 0 )
											m_srcLineToBlock[ln] += deltaBlocks;
									}
								}

								const int newBlockCount = newEndBn - firstBn;
								QVector<int> newB2S;
								newB2S.reserve(m_blockToSrcLine.size() + deltaBlocks);
								for( int b = 0; b < firstBn && b < m_blockToSrcLine.size(); ++b )
									newB2S.append(m_blockToSrcLine[b]);
								for( int b = 0; b < newBlockCount; ++b ) {
									const int absBn = firstBn + b;
									const int absLn = (absBn < secBlockToSrc.size() && secBlockToSrc[absBn] >= 0) ? secBlockToSrc[absBn] : secStartLn;
									newB2S.append(absLn);
								}
								for( int b = endBn; b < m_blockToSrcLine.size(); ++b )
									newB2S.append(m_blockToSrcLine[b]);
								m_blockToSrcLine = std::move(newB2S);

								for( int ln = secStartLn; ln < secEndLn; ++ln )
									m_footnoteSrcLines.remove(ln);
								for( int fnLn : secFnLines )
									m_footnoteSrcLines.insert(fnLn);

								m_prevSrcCharCount = newTotalSrcChars;
								if( st.hasImages ) m_hasImages = true;
								doc->setModified(false);
								if( QScrollBar *sb = verticalScrollBar() )
									sb->setValue(qMin(prevScroll, sb->maximum()));
								if( outHeadingsChanged )
									*outHeadingsChanged = (oldIsHeading || mgr.lineType(hintSrcLine) == LineMgr::LT_HEADING);
								++m_diffLineCount;
								if( m_pageLayoutMode )
									scheduleSyncPageScrollBar();
								return;
							}
							//	セクション内で複数行状態が発生した場合は安全に全文再構築へ
							setMarkdown(srcDoc);
							return;
						}
					}
				}
			}
		}
	}

	//	フォールバック: 複数行要素・複数行削除・構造変化時は全文再構築
	setMarkdown(srcDoc);
}
