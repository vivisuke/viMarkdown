#include "MarkdownPreviewInternal.h"
#include "MathRenderer.h"
#include "TextDocument.h"

#include <QAbstractTextDocumentLayout>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QImage>
#include <QPainter>
#include <QPen>
#include <QRegularExpression>
#include <QSet>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextFrame>
#include <QTextImageFormat>
#include <QTextLayout>
#include <QTextList>
#include <QTextListFormat>
#include <QTextTable>
#include <QTextTableCell>
#include <QTextTableCellFormat>
#include <QTextTableFormat>
#include <QUrl>
#include <QXmlStreamReader>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include "lunasvg.h"

extern ushort getKeisenConnectionBits(QChar ch);

namespace mdpreview {

static QString resolveLocalImagePath(const QString &src, const QTextDocument *doc)
{
	const QUrl rawUrl(src);
	if( rawUrl.isLocalFile() )
		return rawUrl.toLocalFile();
	//	スキームなし（相対パス・Windows ドライブ絶対パス等）は QUrl パースによる # / ? 切り捨てを避けて直接解決
	const bool isWinDrive = (src.size() >= 2 && src[1] == QChar(':') && src[0].isLetter());
	if( rawUrl.scheme().isEmpty() || isWinDrive ) {
		const QFileInfo fi(src);
		if( fi.isAbsolute() )
			return src;
		if( doc && doc->baseUrl().isLocalFile() ) {
			const QString baseLocal = doc->baseUrl().toLocalFile();
			const QFileInfo baseFi(baseLocal);
			const QDir baseDir = baseFi.isDir() ? QDir(baseLocal) : baseFi.dir();
			return baseDir.filePath(src);
		}
		return src;
	}
	QUrl url = rawUrl;
	if( url.isRelative() && doc && doc->baseUrl().isValid() )
		url = doc->baseUrl().resolved(url);
	return url.isLocalFile() ? url.toLocalFile() : src;
}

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
		int depth = 1;
		qsizetype closeB = openB + 1;
		while( closeB < len && depth > 0 ) {
			if( cleaned[closeB] == QChar('{') )
				++depth;
			else if( cleaned[closeB] == QChar('}') )
				--depth;
			if( depth > 0 )
				++closeB;
		}
		if( depth != 0 || closeB >= len ) break;
		const QString selGroup = cleaned.mid(p, openB - p).trimmed();
		const QString decls = cleaned.mid(openB + 1, closeB - (openB + 1)).trimmed();
		//	@media 等のネスト規則ブロックはバランス良くスキップし、後続ルールを壊さない
		if( !selGroup.isEmpty() && !selGroup.startsWith(QChar('@')) && !decls.isEmpty() ) {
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
			if( a == QStringLiteral("center") )       { ds.hasAlign = true; ds.align = Qt::AlignCenter; }
			else if( a == QStringLiteral("right") )   { ds.hasAlign = true; ds.align = Qt::AlignRight; }
			else if( a == QStringLiteral("left") )    { ds.hasAlign = true; ds.align = Qt::AlignLeft; }
			else if( a == QStringLiteral("justify") ) { ds.hasAlign = true; ds.align = Qt::AlignJustify; }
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
			bool numOk = false;
			const int numW = w.toInt(&numOk);
			if( w == QStringLiteral("bold") || (numOk && numW >= 600) ) {
				ds.hasBold = true;
				ds.bold = true;
			} else if( w == QStringLiteral("normal") || (numOk && numW > 0 && numW < 600) ) {
				ds.hasBold = true;
				ds.bold = false;
			}
		} else if( prop == QStringLiteral("font-style") ) {
			const QString st = pval.toLower();
			if( st == QStringLiteral("italic") || st == QStringLiteral("oblique") ) {
				ds.hasItalic = true;
				ds.italic = true;
			} else if( st == QStringLiteral("normal") ) {
				ds.hasItalic = true;
				ds.italic = false;
			}
		} else if( prop == QStringLiteral("text-decoration") ) {
			const QString td = pval.toLower();
			if( td.contains(QStringLiteral("none")) ) {
				ds.hasUnderline = true;
				ds.underline = false;
				ds.hasStrikeOut = true;
				ds.strikeOut = false;
			}
			if( td.contains(QStringLiteral("underline")) ) {
				ds.hasUnderline = true;
				ds.underline = true;
			}
			if( td.contains(QStringLiteral("line-through")) ) {
				ds.hasStrikeOut = true;
				ds.strikeOut = true;
			}
		} else if( prop == QStringLiteral("margin-left") || prop == QStringLiteral("padding-left") ) {
			QString s = pval.toLower();
			bool ok = false;
			bool isPt = false;
			if( s.endsWith(QStringLiteral("px")) ) s.chop(2);
			else if( s.endsWith(QStringLiteral("pt")) ) { s.chop(2); isPt = true; }
			qreal v = s.trimmed().toDouble(&ok);
			if( ok && v >= 0.0 ) {
				if( isPt ) v = v * 96.0 / 72.0;
				ds.marginLeft = qBound(0.0, v, 400.0);
			}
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
				static const QRegularExpression wsRe(QStringLiteral("\\s+"));
				ds.classes = val.split(wsRe, Qt::SkipEmptyParts);
			} else if( key == QStringLiteral("align") ) {
				const QString a = val.trimmed().toLower();
				if( a == QStringLiteral("center") )       { ds.hasAlign = true; ds.align = Qt::AlignCenter; }
				else if( a == QStringLiteral("right") )   { ds.hasAlign = true; ds.align = Qt::AlignRight; }
				else if( a == QStringLiteral("left") )    { ds.hasAlign = true; ds.align = Qt::AlignLeft; }
				else if( a == QStringLiteral("justify") ) { ds.hasAlign = true; ds.align = Qt::AlignJustify; }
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
		if( d.hasBold ) { out.hasBold = true; out.bold = d.bold; }
		if( d.hasItalic ) { out.hasItalic = true; out.italic = d.italic; }
		if( d.hasUnderline ) { out.hasUnderline = true; out.underline = d.underline; }
		if( d.hasStrikeOut ) { out.hasStrikeOut = true; out.strikeOut = d.strikeOut; }
		if( d.marginLeft >= 0.0 ) out.marginLeft = (out.marginLeft >= 0.0 ? out.marginLeft : 0.0) + d.marginLeft;
	}
	return out;
}

void applyDivStyleToCharFormat(const DivStyle &ds, QTextCharFormat &cf)
{
	if( ds.color.isValid() ) cf.setForeground(ds.color);
	if( !ds.fontFamily.isEmpty() ) cf.setFontFamilies({ds.fontFamily});
	if( ds.fontSizePt > 0.0 ) cf.setFontPointSize(ds.fontSizePt);
	if( ds.hasBold ) cf.setFontWeight(ds.bold ? QFont::Bold : QFont::Normal);
	if( ds.hasItalic ) cf.setFontItalic(ds.italic);
	if( ds.hasUnderline ) cf.setFontUnderline(ds.underline);
	if( ds.hasStrikeOut ) cf.setFontStrikeOut(ds.strikeOut);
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

//	インライン装飾（**太字** / *斜体* / ***太字斜体*** / ~~打消し~~ / `コード` / $数式$ / ![alt](src) / ^[脚注] / [text](url)）をパースして挿入
void insertInlineFormatted(
	QTextCursor &cursor,
	const QString &text,
	const QTextCharFormat &baseFmt,
	qreal basePt,
	qreal maxImgWidth,
	bool *outHasImages,
	int srcBasePos,
	QVector<MarkdownPreviewQ::SyncSpan> *spans,
	int depth,
	QVector<FootnoteEntry> *footnotes,
	int *footnoteCounter,
	const QVector<CssRule> *cssRules,
	qreal devicePixelRatio,
	QSet<QUrl> *dynamicResources,
	const QColor &defaultTextColor)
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

		//	インライン数式（$...$）※ $$ 開始・開始直後空白・終了直前空白・終了直後数字（$100 ... $200）は除外
		if( ch == QChar('$') && i + 2 < len && text[i + 1] != QChar('$') && !text[i + 1].isSpace() ) {
			qsizetype closePos = -1;
			for( qsizetype pos = i + 1; pos < len; ++pos ) {
				if( text[pos] == QChar('\\') && pos + 1 < len ) {
					++pos;
					continue;
				}
				if( text[pos] == QChar('$') ) {
					if( pos + 1 < len && text[pos + 1] == QChar('$') ) {
						++pos;
						continue;
					}
					if( pos > i + 1 && !text[pos - 1].isSpace()
						&& !(pos + 1 < len && text[pos + 1].isDigit()) )
					{
						closePos = pos;
						break;
					}
				}
			}
			if( closePos > i + 1 ) {
				flushPlain();
				const QString expr = text.mid(i + 1, closePos - (i + 1));
				const qreal curPt = (baseFmt.fontPointSize() > 0.0) ? baseFmt.fontPointSize() : basePt;
				const QColor fg = (baseFmt.foreground().style() != Qt::NoBrush && baseFmt.foreground().color().isValid())
					? baseFmt.foreground().color()
					: (defaultTextColor.isValid() ? defaultTextColor : QColor(Qt::black));
				const MathRenderResult mr = MathRenderer::render(expr, false, curPt, fg, devicePixelRatio, maxImgWidth);
				QTextDocument *doc = cursor.document();
				const int prvPos = cursor.position();
				if( mr.ok && !mr.image.isNull() && doc ) {
					static std::atomic<quint64> s_inlineMathSeq{0};
					const QUrl resUrl(QStringLiteral("math://inline_%1").arg(++s_inlineMathSeq));
					doc->addResource(QTextDocument::ImageResource, resUrl, mr.image);
					if( dynamicResources )
						dynamicResources->insert(resUrl);
					QTextImageFormat imgFmt;
					imgFmt.setName(resUrl.toString());
					imgFmt.setVerticalAlignment(QTextCharFormat::AlignMiddle);
					qreal w = mr.logicalWidth;
					qreal h = mr.logicalHeight;
					if( maxImgWidth > 0.0 && w > maxImgWidth && w > 0.0 ) {
						h = h * maxImgWidth / w;
						w = maxImgWidth;
					}
					imgFmt.setWidth(w);
					imgFmt.setHeight(h);
					cursor.insertImage(imgFmt);
					if( outHasImages )
						*outHasImages = true;
				} else {
					QTextCharFormat cf = baseFmt;
					cf.setFont(codeBlockFont(curPt));
					cf.setForeground(QColor(0xA0, 0x40, 0x40));
					cursor.insertText(text.mid(i, closePos - i + 1), cf);
				}
				if( spans && srcBasePos >= 0 ) {
					spans->push_back({srcBasePos + static_cast<int>(i), prvPos, 0, depth});
					spans->push_back({srcBasePos + static_cast<int>(closePos + 1), cursor.position(), 0, depth});
				}
				i = closePos + 1;
				continue;
			}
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
					QString widthSpec, heightSpec, trimSpec;
					qsizetype nextIdx = closeParen + 1;
					//	![alt](src) 直後の {width=... height=... trim="x, y, w, h"} 属性ブロックをパース
					qsizetype braceStart = nextIdx;
					while( braceStart < len && (text[braceStart] == QChar(' ') || text[braceStart] == QChar('\t')) )
						++braceStart;
					if( braceStart < len && text[braceStart] == QChar('{') ) {
						const qsizetype closeBrace = text.indexOf(QChar('}'), braceStart + 1);
						if( closeBrace > braceStart + 1 ) {
							QString candW, candH, candTrim;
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
									else if( key == QStringLiteral("trim") ) candTrim = val.trimmed();
								}
							}
							if( !candW.isEmpty() || !candH.isEmpty() || !candTrim.isEmpty() ) {
								widthSpec = candW;
								heightSpec = candH;
								trimSpec = candTrim;
								nextIdx = closeBrace + 1;
							}
						}
					}
					QTextDocument *doc = cursor.document();
					const QString localPath = resolveLocalImagePath(src, doc);
					QImage img(localPath);
					const int prvPos = cursor.position();
					if( !img.isNull() && doc ) {
						QUrl resUrl = QUrl::fromLocalFile(QFileInfo(localPath).absoluteFilePath());
						if( !trimSpec.isEmpty() ) {
							static const QRegularExpression reTrimSep(QStringLiteral(R"([\s,]+)"));
							const QStringList tParts = trimSpec.split(reTrimSep, Qt::SkipEmptyParts);
							if( tParts.size() == 4 ) {
								int tv[4] = {0, 0, 0, 0};
								bool allOk = true;
								for( int k = 0; k < 4; ++k ) {
									QString tok = tParts[k];
									if( tok.endsWith(QStringLiteral("px"), Qt::CaseInsensitive) )
										tok.chop(2);
									bool ok = false;
									const double d = tok.toDouble(&ok);
									if( !ok ) { allOk = false; break; }
									tv[k] = qRound(d);
								}
								if( allOk && tv[2] > 0 && tv[3] > 0 ) {
									const QRect clipped = img.rect().intersected(QRect(tv[0], tv[1], tv[2], tv[3]));
									if( !clipped.isEmpty() ) {
										img = img.copy(clipped);
										resUrl.setQuery(QStringLiteral("trim=%1,%2,%3,%4")
											.arg(clipped.x()).arg(clipped.y()).arg(clipped.width()).arg(clipped.height()));
									}
								}
							}
						}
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
							spans->push_back({srcBasePos + static_cast<int>(i), prvPos, 0, depth});
							spans->push_back({srcBasePos + static_cast<int>(nextIdx), cursor.position(), 0, depth});
						}
					} else {
						QTextCharFormat cf = baseFmt;
						cf.setForeground(QColor(0x88, 0x88, 0x88));
						cursor.insertText(alt.isEmpty() ? src : QStringLiteral("[%1]").arg(alt), cf);
						if( spans && srcBasePos >= 0 ) {
							spans->push_back({srcBasePos + static_cast<int>(i), prvPos, 0, depth});
							spans->push_back({srcBasePos + static_cast<int>(nextIdx), cursor.position(), 0, depth});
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
					insertInlineFormatted(cursor, label.isEmpty() ? url : label, cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter, cssRules, devicePixelRatio, dynamicResources, defaultTextColor);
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
								static const QRegularExpression wsRe(QStringLiteral("\\s+"));
								ds.classes.append(val.split(wsRe, Qt::SkipEmptyParts));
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
						insertInlineFormatted(cursor, text.mid(i + 1, closeBracket - (i + 1)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter, cssRules, devicePixelRatio, dynamicResources, defaultTextColor);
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
				insertInlineFormatted(cursor, text.mid(i + 3, closePos - (i + 3)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter, cssRules, devicePixelRatio, dynamicResources, defaultTextColor);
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
				insertInlineFormatted(cursor, text.mid(i + 2, closePos - (i + 2)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter, cssRules, devicePixelRatio, dynamicResources, defaultTextColor);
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
				insertInlineFormatted(cursor, text.mid(i + 2, closePos - (i + 2)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter, cssRules, devicePixelRatio, dynamicResources, defaultTextColor);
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
					qsizetype runLen = 1;
					while( pos + runLen < len && text[pos + runLen] == QChar('*') )
						++runLen;
					if( runLen == 2 ) {
						pos += 1;	//	内部の "**" をスキップ
						continue;
					}
					if( text[pos - 1] != QChar(' ') ) {
						//	単一 '*' または "*foo **bar***" のような同時閉じ（末尾の '*' で斜体を閉じる）
						closePos = pos + runLen - 1;
						break;
					}
					pos += runLen - 1;
				}
			}
			if( closePos > i + 1 ) {
				flushPlain();
				QTextCharFormat cf = baseFmt;
				cf.setFontItalic(true);
				const int subSrcBase = (srcBasePos >= 0) ? (srcBasePos + static_cast<int>(i + 1)) : -1;
				insertInlineFormatted(cursor, text.mid(i + 1, closePos - (i + 1)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter, cssRules, devicePixelRatio, dynamicResources, defaultTextColor);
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
					insertInlineFormatted(cursor, text.mid(i + 2, closeBrace - (i + 2)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter, cssRules, devicePixelRatio, dynamicResources, defaultTextColor);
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
				insertInlineFormatted(cursor, text.mid(i + 2, closeBrace - (i + 2)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter, cssRules, devicePixelRatio, dynamicResources, defaultTextColor);
				i = closeBrace + 1;
				continue;
			}
		}

		//	ソフト改行ショートコード（:br:）
		if( ch == QChar(':') && i + 4 <= len && QStringView(text).mid(i, 4) == u":br:" ) {
			flushPlain();
			const int prvStart = cursor.position();
			cursor.insertText(QString(QChar::LineSeparator), baseFmt);
			if( spans && srcBasePos >= 0 ) {
				spans->push_back({srcBasePos + static_cast<int>(i), prvStart, 0, depth});
				spans->push_back({srcBasePos + static_cast<int>(i + 4), cursor.position(), 0, depth});
			}
			i += 4;
			continue;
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
						static const QRegularExpression wsRe(QStringLiteral("\\s+"));
						const QStringList clsList = imgClass.split(wsRe, Qt::SkipEmptyParts);
						applyMatchingCssRules(cssRules, QStringLiteral("img"), imgId, clsList, imgCss, basePt);
						if( widthSpec.isEmpty() && !imgCss.widthSpec.isEmpty() )
							widthSpec = imgCss.widthSpec;
						if( heightSpec.isEmpty() && !imgCss.heightSpec.isEmpty() )
							heightSpec = imgCss.heightSpec;
					}
					if( !src.isEmpty() ) {
						flushPlain();
						QTextDocument *doc = cursor.document();
						const QString localPath = resolveLocalImagePath(src, doc);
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
					insertInlineFormatted(cursor, text.mid(i + 5, closeIdx - (i + 5)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter, cssRules, devicePixelRatio, dynamicResources, defaultTextColor);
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
							static const QRegularExpression wsRe(QStringLiteral("\\s+"));
							const QStringList clsList = fontClass.split(wsRe, Qt::SkipEmptyParts);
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
						insertInlineFormatted(cursor, text.mid(openGt + 1, closeIdx - (openGt + 1)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter, cssRules, devicePixelRatio, dynamicResources, defaultTextColor);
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
						insertInlineFormatted(cursor, text.mid(openGt + 1, closeIdx - (openGt + 1)), cf, basePt, maxImgWidth, outHasImages, subSrcBase, spans, depth + 1, footnotes, footnoteCounter, cssRules, devicePixelRatio, dynamicResources, defaultTextColor);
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

//	TOC ディレクティブ行（先頭 0〜3 個の空白 + "::toc" [+ 空白区切り任意オプション depth=N]、大文字小文字不問）を判定
bool parseTocDirective(const QString &line, int *outDepth = nullptr)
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
		if( p >= blen )
			break;
		const qsizetype kStart = p;
		while( p < blen && !body[p].isSpace() && body[p] != QChar('=') && body[p] != QChar(',') && body[p] != QChar(';') )
			++p;
		const QString key = body.mid(kStart, p - kStart).toString().toLower();
		while( p < blen && body[p].isSpace() )
			++p;
		if( p >= blen || body[p] != QChar('=') )
			return false;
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
		if( key == QStringLiteral("depth") ) {
			bool ok = false;
			const int n = val.trimmed().toInt(&ok);
			if( !ok || n < 1 )
				return false;
			depth = qBound(1, n, 6);
		} else {
			return false;
		}
	}
	if( outDepth )
		*outDepth = depth;
	return true;
}

//	::subtitle text / ::author name 行（先頭 0〜3 個の空白 + "::subtitle" / "::author" + 空白 + テキスト、大文字小文字不問）を判定
//	戻り値: 0=非該当, 1=subtitle, 2=author
int parseTitleMetaDirective(const QString &line, QString &outText, int *outTextCol = nullptr)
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
		if( outTextCol ) *outTextCol = static_cast<int>(i + kwLen);
		return kind;
	}
	if( rest[kwLen] != QChar(' ') && rest[kwLen] != QChar('\t') )
		return 0;
	qsizetype textStart = i + kwLen;
	while( textStart < line.size() && (line[textStart] == QChar(' ') || line[textStart] == QChar('\t')) )
		++textStart;
	outText = line.mid(textStart);
	if( outTextCol ) *outTextCol = static_cast<int>(textStart);
	return kind;
}

//	数式ブロック開始行（先頭 0〜3 個の空白 + "$$"）を判定（単一行 $$ ... $$ も検出）
bool isMathFenceStart(const QString &line, QString *outFirstFormula = nullptr, bool *outSingleLine = nullptr)
{
	if( outFirstFormula ) outFirstFormula->clear();
	if( outSingleLine ) *outSingleLine = false;
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') )
		++i;
	const QStringView rest = QStringView(line).mid(i);
	if( !rest.startsWith(u"$$") )
		return false;
	const QString after = rest.mid(2).trimmed().toString();
	if( after.isEmpty() )
		return true;
	if( after.size() >= 2 && after.endsWith(u"$$") && !(after.size() >= 3 && after[after.size() - 3] == QChar('\\')) ) {
		if( outFirstFormula ) *outFirstFormula = after.left(after.size() - 2).trimmed();
		if( outSingleLine ) *outSingleLine = true;
		return true;
	}
	if( outFirstFormula ) *outFirstFormula = after;
	return true;
}

//	数式ブロック終了行（末尾または全体が "$$"）を判定
bool isMathFenceEnd(const QString &line, QString *outBeforeClose = nullptr)
{
	if( outBeforeClose ) outBeforeClose->clear();
	const QString t = line.trimmed();
	if( t == QStringLiteral("$$") )
		return true;
	if( t.size() > 2 && t.endsWith(QStringLiteral("$$")) && t[t.size() - 3] != QChar('\\') ) {
		if( outBeforeClose ) *outBeforeClose = t.left(t.size() - 2).trimmed();
		return true;
	}
	return false;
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
bool parseCsvLine(const QString &line, bool &inQuotes, QStringList &curFields, QString &curField, QVector<int> *curFieldCols = nullptr, int lineOffset = 0, QVector<int> *curFieldRawEnds = nullptr, qsizetype *ioFieldStartCol = nullptr, bool *ioRecordedCol = nullptr)
{
	qsizetype fieldStartCol = lineOffset;
	bool recordedCol = false;
	if( !inQuotes ) {
		curFields.clear();
		curField.clear();
		if( curFieldCols ) curFieldCols->clear();
		if( curFieldRawEnds ) curFieldRawEnds->clear();
	} else {
		if( ioFieldStartCol ) fieldStartCol = *ioFieldStartCol;
		if( ioRecordedCol ) recordedCol = *ioRecordedCol;
	}
	const qsizetype len = line.size();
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
		if( ioFieldStartCol ) *ioFieldStartCol = fieldStartCol;
		if( ioRecordedCol ) *ioRecordedCol = recordedCol;
		return false;
	}
	curFields.append(curField.trimmed());
	if( curFieldCols )
		curFieldCols->append(static_cast<int>(recordedCol ? fieldStartCol : (lineOffset + len)));
	if( curFieldRawEnds )
		curFieldRawEnds->append(static_cast<int>(lineOffset + len));
	if( ioFieldStartCol ) *ioFieldStartCol = 0;
	if( ioRecordedCol ) *ioRecordedCol = false;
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

//	見出し本文が自動連番トリガー（"1. " / "1.\t" / 単独の "1."）で始まるかを判定
bool stripAutoHeadingPrefix(const QString &headingText, QString &outRest, int *outPrefixLen)
{
	if( headingText.size() < 2 || headingText[0] != QChar('1') || headingText[1] != QChar('.') )
		return false;
	if( headingText.size() == 2 ) {
		outRest.clear();
		if( outPrefixLen ) *outPrefixLen = 2;
		return true;
	}
	if( headingText[2] != QChar(' ') && headingText[2] != QChar('\t') )
		return false;
	qsizetype p = 2;
	while( p < headingText.size() && (headingText[p] == QChar(' ') || headingText[p] == QChar('\t')) )
		++p;
	outRest = headingText.mid(p);
	if( outPrefixLen ) *outPrefixLen = static_cast<int>(p);
	return true;
}

//	自動連番見出しの番号文字列（第1階層: "1. "、第2階層以降: "1.1 " / "1.1.1 "）を生成してカウンタを進める
static QString advanceHeadingNumber(int level, int &baseLevel, int (&nums)[6])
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

//	枠ブロック行（[空白]* "[]{オプション...} テキスト" / "[] テキスト" または単独の "[]" / "[]{オプション...}"）を判定
//	※ "]{ " のように ] と { の間に空白は不可、"] テキスト" / "]{opt} テキスト" 間は半角空白必須
//	オプションは空白区切り: > (横並び), -> (→付き横並び), <-> (←→付き横並び), round (角丸), left, center, right, bg=色, color=色
bool parseBoxLine(const QString &line, int &outIndent, BoxOptions &outOpt, QString &outText, int *outTextCol)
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
	if( i + 1 >= line.size() || line[i] != QChar('[') || line[i + 1] != QChar(']') )
		return false;

	qsizetype afterPos = i + 2;
	BoxOptions opt;
	if( afterPos < line.size() && line[afterPos] == QChar('{') ) {
		const qsizetype closeBrace = line.indexOf(QChar('}'), afterPos + 1);
		if( closeBrace < 0 )
			return false;
		const QStringView inner = QStringView(line).mid(afterPos + 1, closeBrace - (afterPos + 1));
		qsizetype p = 0;
		auto parseBoxColor = [](QStringView raw) -> QColor {
			QString val = raw.toString();
			if( val.size() >= 2 && ((val.startsWith(QChar('"')) && val.endsWith(QChar('"')))
				|| (val.startsWith(QChar('\'')) && val.endsWith(QChar('\'')))) )
				val = val.mid(1, val.size() - 2);
			return QColor::fromString(val);
		};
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
				if( !c.isValid() )
					return false;
				opt.bgColor = c;
			} else if( tok.startsWith(u"color=", Qt::CaseInsensitive) ) {
				const QColor c = parseBoxColor(tok.mid(6));
				if( !c.isValid() )
					return false;
				opt.textColor = c;
			} else {
				return false;	//	未知のオプションを含む場合は BOX として扱わない
			}
		}
		afterPos = closeBrace + 1;
	}

	if( afterPos < line.size() && line[afterPos] != QChar(' ') )
		return false;

	outIndent = spaces;
	outOpt = opt;
	if( afterPos == line.size() ) {
		outText.clear();
		if( outTextCol ) *outTextCol = static_cast<int>(afterPos);
		return true;
	}
	outText = line.mid(afterPos + 1);
	if( outTextCol ) *outTextCol = static_cast<int>(afterPos + 1);
	return true;
}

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

		//	C++14 数値桁区切り（1'000 / 0x10'FF 等。u8'a' は文字リテラルとして除外）
		if( ch == QChar('\'') && lang == CodeLang::Cpp && i > 0 && i + 1 < len
			&& rawLine[i - 1].isDigit()
			&& (rawLine[i + 1].isDigit()
				|| (rawLine[i + 1] >= QChar('a') && rawLine[i + 1] <= QChar('f'))
				|| (rawLine[i + 1] >= QChar('A') && rawLine[i + 1] <= QChar('F')))
			&& !(i >= 2 && rawLine[i - 1] == QChar('8') && rawLine[i - 2] == QChar('u')
				&& (i == 2 || !isIdentCont(rawLine[i - 3]))) )
		{
			++i;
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

//	HTML コメント（<!-- ... -->、複数行またぎ対応）を除去する。インラインコード内の `<!--` は保持する。
QString stripHtmlComments(const QString &line, bool &inComment, bool &outCommentOnly, qsizetype *outLeadStrip = nullptr, QVector<int> *outSrcMap = nullptr)
{
	outCommentOnly = false;
	if( outLeadStrip ) *outLeadStrip = 0;
	if( outSrcMap ) {
		outSrcMap->clear();
		outSrcMap->reserve(line.size());
	}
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
			if( outSrcMap ) {
				for( qsizetype k = i; k < spanEnd; ++k )
					outSrcMap->append(static_cast<int>(k));
			}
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
		if( outSrcMap )
			outSrcMap->append(static_cast<int>(i));
		++i;
	}
	if( hadComment && out.trimmed().isEmpty() )
		outCommentOnly = true;
	return out;
}

//	行頭の <!-- align:left|center|right|justify --> を判定して配置を返す（空白・大小文字許容）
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
	if( val.compare(u"justify", Qt::CaseInsensitive) == 0 ) {
		outAlign = Qt::AlignJustify;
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
		insertInlineFormatted(cursor, (*fns)[idx].text, fnCf, fnPt, st.maxImgWidth, &st.hasImages, -1, nullptr, 0, nullptr, nullptr, &st.cssRules, st.devicePixelRatio, st.dynamicResources, st.textColor);
	}
	fns->clear();
}

LineMgr::LineType parseAndAppendLine(
	QTextCursor &cursor,
	const QString &rawLine,
	ParseState &st,
	int srcLine,
	int lineStartPos,
	QVector<MarkdownPreviewQ::SyncSpan> *spans)
{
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
		insertInlineFormatted(cursor, txt, fmt, st.basePt, st.maxImgWidth, &st.hasImages, srcBase, spans, 0, fns, st.footnoteCounter(), &st.cssRules, st.devicePixelRatio, st.dynamicResources, st.textColor);
		if( fns && fns->size() > fnBefore && st.footnoteSrcLines && srcLine >= 0 )
			st.footnoteSrcLines->insert(srcLine);
		if( spans && srcBase >= 0 && spans->size() == before )
			spans->push_back({srcBase, prvStart, 0});
	};

	//	:::style ... ::: ブロック内は他の行判定（コードフェンスや HTML コメント等）より先に消費する
	if( st.inStyleBlock && st.styleIsFence ) {
		st.sawStyle = true;
		const QString trimmed = rawLine.trimmed();
		bool isClose = (trimmed.size() >= 3);
		for( qsizetype k = 0; isClose && k < trimmed.size(); ++k ) {
			if( trimmed[k] != QChar(':') )
				isClose = false;
		}
		if( isClose ) {
			parseCssRules(st.styleBuf, st.cssRules);
			st.styleBuf.clear();
			st.inStyleBlock = false;
			st.styleIsFence = false;
		} else {
			st.styleBuf.append(rawLine);
			st.styleBuf.append(QChar('\n'));
		}
		return LineMgr::LT_BODY;
	}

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
	QVector<int> commentSrcMap;
	const bool wasInComment = st.inHtmlComment;
	QString line = stripHtmlComments(rawLine, st.inHtmlComment, commentOnly, &leadStrip, (spans && lineStartPos >= 0) ? &commentSrcMap : nullptr);
	if( wasInComment || st.inHtmlComment || commentOnly || line.size() != rawLine.size() )
		st.sawHtmlComment = true;
	if( commentOnly )
		return LineMgr::LT_BODY;
	int strippedLineStart = (lineStartPos >= 0) ? (lineStartPos + static_cast<int>(leadStrip)) : -1;
	//	行途中に HTML コメントが含まれる場合、終了時に新規追加 SyncSpan の srcPos を rawLine 基準へ再マッピング
	const bool hasMidLineComment = (spans && lineStartPos >= 0 && !commentSrcMap.isEmpty()
		&& (static_cast<qsizetype>(commentSrcMap.size()) + leadStrip != rawLine.size()
			|| (commentSrcMap.back() - commentSrcMap.front() + 1 != commentSrcMap.size())));
	struct MidCommentSpanRemapper {
		QVector<MarkdownPreviewQ::SyncSpan> *spans = nullptr;
		qsizetype startIdx = 0;
		int lineStartPos = -1;
		int strippedLineStart = -1;
		int rawLineLen = 0;
		const QVector<int> *srcMap = nullptr;
		bool active = false;
		~MidCommentSpanRemapper() {
			if( !active || !spans || !srcMap || lineStartPos < 0 || strippedLineStart < 0 || startIdx >= spans->size() )
				return;
			const int mapSz = static_cast<int>(srcMap->size());
			QVector<MarkdownPreviewQ::SyncSpan> remapped;
			remapped.reserve(spans->size() - startIdx + 4);
			for( qsizetype idx = startIdx; idx < spans->size(); ++idx ) {
				const MarkdownPreviewQ::SyncSpan &sp = (*spans)[idx];
				const int rel = sp.srcPos - strippedLineStart;
				if( rel < 0 || rel > mapSz ) {
					remapped.push_back(sp);
					continue;
				}
				if( sp.len <= 0 ) {
					const int rawCol = (rel < mapSz) ? (*srcMap)[rel] : rawLineLen;
					remapped.push_back({lineStartPos + rawCol, sp.prvPos, sp.len, sp.depth});
				} else {
					int k = 0;
					while( k < sp.len && rel + k < mapSz ) {
						const int runRawStart = (*srcMap)[rel + k];
						const int runPrvStart = sp.prvPos + k;
						int runLen = 1;
						while( k + runLen < sp.len && rel + k + runLen < mapSz
							&& (*srcMap)[rel + k + runLen] == runRawStart + runLen )
						{
							++runLen;
						}
						remapped.push_back({lineStartPos + runRawStart, runPrvStart, runLen, sp.depth});
						k += runLen;
					}
					if( k < sp.len ) {
						const int rawCol = (rel + k < mapSz) ? (*srcMap)[rel + k] : rawLineLen;
						remapped.push_back({lineStartPos + rawCol, sp.prvPos + k, sp.len - k, sp.depth});
					}
				}
			}
			spans->resize(startIdx);
			for( const auto &r : remapped )
				spans->push_back(r);
		}
	} midCommentRemapper{spans, spans ? spans->size() : 0, lineStartPos, strippedLineStart, static_cast<int>(rawLine.size()), &commentSrcMap, hasMidLineComment};

	//	HTML <style> ... </style> または :::style ... ::: ブロック（非表示にし、中身を CSS ルールとして登録）
	if( st.inStyleBlock ) {
		st.sawStyle = true;
		const qsizetype closeIdx = line.indexOf(QStringLiteral("</style>"), 0, Qt::CaseInsensitive);
		if( closeIdx >= 0 ) {
			st.styleBuf.append(line.left(closeIdx));
			parseCssRules(st.styleBuf, st.cssRules);
			st.styleBuf.clear();
			st.inStyleBlock = false;
			st.styleIsFence = false;
		} else {
			st.styleBuf.append(line);
			st.styleBuf.append(QChar('\n'));
		}
		return LineMgr::LT_BODY;
	}
	{
		const QString trimmedStyle = line.trimmed();
		//	::pagelayout=ON/OFF および ::columns=0..4 は RichTextEdit 用レイアウト指示行として非表示にする
		if( trimmedStyle.startsWith(QStringLiteral("::")) && !trimmedStyle.startsWith(QStringLiteral(":::")) ) {
			static const QRegularExpression reColonLayout(
				QStringLiteral(R"(^::(?:(?:pagelayout|page[-_]layout)\s*=\s*(?:on|off|true|false|1|0|default|reset|auto)|columns\s*=\s*(?:[0-4]|default|reset|auto))$)"),
				QRegularExpression::CaseInsensitiveOption);
			if( reColonLayout.match(trimmedStyle).hasMatch() )
				return LineMgr::LT_BODY;
		}
		//	:::style 開始行（3個以上の ':' + 任意空白 + "style"、大文字小文字不問）
		if( trimmedStyle.startsWith(QStringLiteral(":::")) ) {
			qsizetype c = 0;
			while( c < trimmedStyle.size() && trimmedStyle[c] == QChar(':') )
				++c;
			const QStringView afterColons = QStringView(trimmedStyle).mid(c).trimmed();
			if( afterColons.compare(u"style", Qt::CaseInsensitive) == 0 ) {
				st.sawStyle = true;
				st.inStyleBlock = true;
				st.styleIsFence = true;
				st.styleBuf.clear();
				return LineMgr::LT_BODY;
			}
		}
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
					st.styleIsFence = false;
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
				const QString restAfterOpen = line.mid(openGt + 1, wsEnd - (openGt + 1));
				const bool hasCloseInRest = restAfterOpen.contains(QStringLiteral("</div>"), Qt::CaseInsensitive);
				const bool closeOnlyAtEnd = restAfterOpen.endsWith(QStringLiteral("</div>"), Qt::CaseInsensitive)
					&& !restAfterOpen.left(restAfterOpen.size() - 6).contains(QStringLiteral("</div>"), Qt::CaseInsensitive);
				//	<div>foo</div> bar のように行途中に </div> がある場合はブロック扱いせずインライン処理へ流す
				if( !hasCloseInRest || closeOnlyAtEnd ) {
					const DivStyle ds = parseDivAttributes(line.mid(wsLead + 4, openGt - (wsLead + 4)), st.basePt, &st.cssRules, QStringLiteral("div"));
					st.divStack.push_back(ds);
					st.sawDiv = true;
					finishQuoteIfNeeded();
					st.activeListIndent = 0;
					st.listNum = 0;
					if( restAfterOpen.trimmed().isEmpty() )
						return LineMgr::LT_BODY;
					if( closeOnlyAtEnd ) {
						line = restAfterOpen.left(restAfterOpen.size() - 6);
						if( strippedLineStart >= 0 )
							strippedLineStart += static_cast<int>(openGt + 1);
						++popDivAfterLine;
					} else {
						line = restAfterOpen;
						if( strippedLineStart >= 0 )
							strippedLineStart += static_cast<int>(openGt + 1);
					}
				} else {
					st.sawDiv = true;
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
		QTextCharFormat cf;
		cf.setFontWeight(QFont::Bold);
		if( level == 1 ) {
			if( st.headingStyle.h1Center )
				bf.setAlignment(Qt::AlignCenter);
			bf.setTopMargin(static_cast<qreal>(st.headingStyle.h1TopMarginPx));
			bf.setBottomMargin(static_cast<qreal>(st.headingStyle.h1BottomMarginPx));
			cf.setFontPointSize(st.basePt * (st.headingStyle.h1ScalePct / 100.0));
		} else {
			const int idx = qBound(0, level - 2, 4);
			const MarkdownPreview::HeadingLevelStyle &ls = st.headingStyle.levels[idx];
			bf.setTopMargin(static_cast<qreal>(ls.topMarginPx));
			bf.setBottomMargin(static_cast<qreal>(ls.bottomMarginPx));
			if( ls.barWidthPx > 0 ) {
				bf.setLeftMargin(static_cast<qreal>(ls.barWidthPx) + kHeadingBarGap);
				bf.setProperty(kPropHeadingBarWidth, ls.barWidthPx);
				const QColor &barCol = st.isDarkTheme ? ls.darkBarColor : ls.lightBarColor;
				if( barCol.isValid() )
					bf.setProperty(kPropHeadingBarColor, barCol);
			}
			if( ls.separator )
				bf.setProperty(kPropHeadingSeparator, true);
			cf.setFontPointSize(st.basePt * (ls.scalePct / 100.0));
		}
		if( hasActiveDiv )
			applyDivStyleToCharFormat(activeDivStyle, cf);
		cursor.setBlockFormat(bf);
		applyAlignIfNeeded();
		cursor.block().setUserState(kBlockNormal);
		const int srcBase = (strippedLineStart >= 0) ? (strippedLineStart + static_cast<int>(line.size() - parsedText.size())) : -1;
		QString numRest;
		int numPrefLen = 0;
		if( stripAutoHeadingPrefix(parsedText, numRest, &numPrefLen) ) {
			st.sawHeadingNum = true;
			const QString numStr = advanceHeadingNumber(level, st.headingNumBaseLevel, st.headingNums);
			const int prvBeforeNum = cursor.position();
			cursor.insertText(numStr, cf);
			if( spans && srcBase >= 0 ) {
				spans->push_back({srcBase, prvBeforeNum, 0});
				spans->push_back({srcBase + numPrefLen, cursor.position(), 0});
			}
			emitInlineWithAnchor(numRest, cf, (srcBase >= 0) ? (srcBase + numPrefLen) : -1);
		} else {
			emitInlineWithAnchor(parsedText, cf, srcBase);
		}
		return LineMgr::LT_HEADING;
	}

	int metaTextCol = 0;
	if( const int metaKind = parseTitleMetaDirective(line, parsedText, &metaTextCol); metaKind > 0 ) {
		finishQuoteIfNeeded();
		st.activeListIndent = 0;
		st.listNum = 0;
		beginEmittedBlock();
		if( QTextList *curList = cursor.currentList() )
			curList->remove(cursor.block());
		QTextBlockFormat bf;
		bf.setMarker(QTextBlockFormat::MarkerType::NoMarker);
		bf.setAlignment(Qt::AlignCenter);
		QTextCharFormat cf;
		if( metaKind == 1 ) {
			const qreal subPt = st.basePt * (st.headingStyle.levels[1].scalePct / 100.0);
			cf.setFontPointSize(subPt);
			bf.setTopMargin(2.0);
			bf.setBottomMargin(8.0);
		} else {
			const qreal authPt = st.basePt * (st.headingStyle.levels[2].scalePct / 100.0);
			cf.setFontPointSize(authPt);
			bf.setTopMargin(2.0);
			bf.setBottomMargin(10.0);
		}
		if( hasActiveDiv )
			applyDivStyleToCharFormat(activeDivStyle, cf);
		cursor.setBlockFormat(bf);
		cursor.setBlockCharFormat(cf);
		applyAlignIfNeeded();
		cursor.block().setUserState(kBlockNormal);
		const int srcBase = (strippedLineStart >= 0) ? (strippedLineStart + metaTextCol) : -1;
		if( metaKind == 2 && parsedText.contains(QStringLiteral("@[")) ) {
			QStringList affiliations;
			const qsizetype plen = parsedText.size();
			qsizetype segStart = 0;
			bool prevWasAff = false;
			QTextCharFormat supCf = cf;
			supCf.setVerticalAlignment(QTextCharFormat::AlignSuperScript);
			QTextCharFormat tightSupCf = supCf;
			{
				QFont supFont = cursor.document() ? cursor.document()->defaultFont() : QFont();
				if( cf.fontPointSize() > 0.0 )
					supFont.setPointSizeF(cf.fontPointSize() * 0.67);
				const QFontMetricsF supFm(supFont);
				const qreal dagAdv = supFm.horizontalAdvance(QChar(0x2020));
				const qreal pct = (dagAdv > supFm.height() * 0.65) ? 55.0 : 80.0;
				tightSupCf.setFontLetterSpacingType(QFont::PercentageSpacing);
				tightSupCf.setFontLetterSpacing(pct);
			}
			auto insertDaggers = [&](int count) {
				if( count <= 0 )
					return;
				if( count > 1 )
					cursor.insertText(QString(count - 1, QChar(0x2020)), tightSupCf);
				cursor.insertText(QString(QChar(0x2020)), supCf);
			};
			for( qsizetype pos = 0; pos < plen; ) {
				if( parsedText[pos] == QChar('\\') && pos + 1 < plen ) {
					pos += 2;
					continue;
				}
				if( parsedText[pos] == QChar('@') && pos + 1 < plen && parsedText[pos + 1] == QChar('[') ) {
					const qsizetype closeB = parsedText.indexOf(QChar(']'), pos + 2);
					if( closeB > pos + 2 ) {
						const QString aff = parsedText.mid(pos + 2, closeB - (pos + 2)).trimmed();
						if( !aff.isEmpty() ) {
							if( pos > segStart ) {
								const int segSrc = (srcBase >= 0) ? (srcBase + static_cast<int>(segStart)) : -1;
								emitInlineWithAnchor(parsedText.mid(segStart, pos - segStart), cf, segSrc);
								prevWasAff = false;
							}
							int affIdx = static_cast<int>(affiliations.indexOf(aff));
							if( affIdx < 0 ) {
								affIdx = static_cast<int>(affiliations.size());
								affiliations.append(aff);
							}
							const int prvMarkStart = cursor.position();
							if( prevWasAff )
								cursor.insertText(QStringLiteral(","), supCf);
							insertDaggers(affIdx + 1);
							if( spans && srcBase >= 0 ) {
								spans->push_back({srcBase + static_cast<int>(pos), prvMarkStart, 0});
								spans->push_back({srcBase + static_cast<int>(closeB + 1), cursor.position(), 0});
							}
							pos = closeB + 1;
							segStart = pos;
							prevWasAff = true;
							continue;
						}
					}
				}
				++pos;
			}
			if( segStart < plen ) {
				const int segSrc = (srcBase >= 0) ? (srcBase + static_cast<int>(segStart)) : -1;
				emitInlineWithAnchor(parsedText.mid(segStart), cf, segSrc);
			} else if( spans && srcBase >= 0 && affiliations.isEmpty() ) {
				spans->push_back({srcBase, cursor.position(), 0});
			}
			if( !affiliations.isEmpty() ) {
				const QString sep = QStringLiteral("   ");
				bool oneLine = true;
				if( affiliations.size() > 1 && st.maxImgWidth > 0.0 ) {
					QFont affFont = cursor.document() ? cursor.document()->defaultFont() : QFont();
					if( cf.fontPointSize() > 0.0 )
						affFont.setPointSizeF(cf.fontPointSize());
					const QFontMetricsF fm(affFont);
					qreal totalW = 0.0;
					for( int ai = 0; ai < affiliations.size(); ++ai ) {
						if( ai > 0 )
							totalW += fm.horizontalAdvance(sep);
						const QString label = QString(ai + 1, QChar(0x2020)) + QChar(' ') + affiliations[ai];
						totalW += fm.horizontalAdvance(label);
					}
					if( totalW > st.maxImgWidth )
						oneLine = false;
				}
				cursor.insertText(QString(QChar::LineSeparator), cf);
				for( int ai = 0; ai < affiliations.size(); ++ai ) {
					if( ai > 0 )
						cursor.insertText(oneLine ? sep : QString(QChar::LineSeparator), cf);
					insertDaggers(ai + 1);
					cursor.insertText(QString(QChar(0x00A0)), cf);
					insertInlineFormatted(cursor, affiliations[ai], cf, cf.fontPointSize(), st.maxImgWidth, &st.hasImages, -1, nullptr, 0, nullptr, nullptr, &st.cssRules, st.devicePixelRatio, st.dynamicResources, st.textColor);
				}
			}
		} else {
			emitInlineWithAnchor(parsedText, cf, srcBase);
		}
		return LineMgr::LT_BODY;
	}

	int indent = 0;
	bool checked = false;
	if( parseCheckbox(line, indent, checked, parsedText) ) {
		finishQuoteIfNeeded();
		st.listNum = 0;
		beginEmittedBlock();
		const int listIndent = indent + 1;
		st.activeListIndent = listIndent;
		cursor.setBlockCharFormat(effectiveBodyCharFmt);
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
		if( srcLine >= 0 )
			bf.setProperty(kPropBoxSrcLine, srcLine);
		cursor.setBlockFormat(bf);
		applyAlignIfNeeded();
		cursor.block().setUserState(kBlockCheckbox);
		const int srcBase = (strippedLineStart >= 0) ? (strippedLineStart + static_cast<int>(line.size() - parsedText.size())) : -1;
		emitInlineWithAnchor(parsedText, effectiveBodyCharFmt, srcBase);
		return LineMgr::LT_CHECKBOX;
	}

	if( parseList(line, indent, parsedText) ) {
		finishQuoteIfNeeded();
		st.listNum = 0;
		beginEmittedBlock();
		const QTextListFormat::Style style = kListStyles[indent % 3];
		const int listIndent = indent + 1;
		st.activeListIndent = listIndent;
		cursor.setBlockCharFormat(effectiveBodyCharFmt);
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
		emitInlineWithAnchor(parsedText, effectiveBodyCharFmt, srcBase);
		return LineMgr::LT_LIST;
	}

	int listNum = 1;
	if( parseNumList(line, indent, listNum, parsedText) ) {
		finishQuoteIfNeeded();
		beginEmittedBlock();
		const int listIndent = indent + 1;
		const int prevListIndent = st.activeListIndent;
		st.activeListIndent = listIndent;
		cursor.setBlockCharFormat(effectiveBodyCharFmt);
		QTextList *curList = cursor.currentList();
		const bool sameList = curList
			&& curList->format().indent() == listIndent
			&& curList->format().style() == QTextListFormat::ListDecimal;
		const bool indentChanged = (prevListIndent > 0 && prevListIndent != listIndent);
		const bool canContinue = (st.listNum > 0 && !indentChanged);
		const int expectedNext = canContinue ? (st.listNum + 1) : 1;
		const bool explicitJump = (listNum != 1 && listNum != expectedNext);
		if( !canContinue ) {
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
		emitInlineWithAnchor(parsedText, effectiveBodyCharFmt, srcBase);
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
		cursor.setBlockCharFormat(effectiveBodyCharFmt);
		cursor.block().setUserState(kBlockQuote);
		const int srcBase = (strippedLineStart >= 0) ? (strippedLineStart + static_cast<int>(line.size() - parsedText.size())) : -1;
		emitInlineWithAnchor(parsedText, effectiveBodyCharFmt, srcBase);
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
		if( hasActiveDiv )
			cursor.setBlockCharFormat(effectiveBodyCharFmt);
		const int srcBase = (strippedLineStart >= 0) ? (strippedLineStart + static_cast<int>(textStart)) : -1;
		emitInlineWithAnchor(line.mid(textStart), effectiveBodyCharFmt, srcBase);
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
	QVector<MarkdownPreviewQ::SyncSpan> *spans = nullptr)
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

//	$$ ... $$ ディスプレイ数式ブロックを MicroTeX で QImage に描画して画像として挿入する
void insertMathBlock(
	QTextCursor &cursor,
	const QString &formulaSource,
	ParseState &st,
	int startLn,
	int endLn,
	QVector<int> &srcLineToBlock,
	QVector<int> &blockToSrcLine,
	int startSrcPos = -1,
	int endSrcPos = -1,
	QVector<MarkdownPreviewQ::SyncSpan> *spans = nullptr)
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
	bf.setTopMargin(8.0);
	bf.setBottomMargin(8.0);
	cursor.setBlockFormat(bf);
	cursor.setBlockCharFormat(QTextCharFormat());
	cursor.block().setUserState(kBlockNormal);
	const int prvBefore = cursor.position();

	const QString trimmed = formulaSource.trimmed();
	QTextDocument *doc = cursor.document();
	const QColor fg = st.textColor.isValid() ? st.textColor : QColor(Qt::black);
	const qreal mathPt = (st.basePt > 0.0 ? st.basePt : 10.0);
	const MathRenderResult mr = !trimmed.isEmpty()
		? MathRenderer::render(trimmed, true, mathPt, fg, st.devicePixelRatio, st.maxImgWidth)
		: MathRenderResult{};
	if( mr.ok && !mr.image.isNull() && doc ) {
		const QUrl resUrl(QStringLiteral("math://block_%1").arg(startLn));
		doc->addResource(QTextDocument::ImageResource, resUrl, mr.image);
		if( st.dynamicResources )
			st.dynamicResources->insert(resUrl);
		QTextImageFormat imgFmt;
		imgFmt.setName(resUrl.toString());
		qreal w = mr.logicalWidth;
		qreal h = mr.logicalHeight;
		if( st.maxImgWidth > 0.0 && w > st.maxImgWidth && w > 0.0 ) {
			h = h * st.maxImgWidth / w;
			w = st.maxImgWidth;
		}
		imgFmt.setWidth(w);
		imgFmt.setHeight(h);
		cursor.insertImage(imgFmt);
		st.hasImages = true;
	} else {
		QTextCharFormat cf;
		cf.setFont(codeBlockFont(st.basePt));
		cf.setForeground(QColor(0xA0, 0x40, 0x40));
		cursor.insertText(trimmed.isEmpty() ? QStringLiteral("$$ $$") : QStringLiteral("$$ %1 $$").arg(trimmed), cf);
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

//	見出しテキストから簡易的にインライン記法を剥がしてアンカー照合用プレーン文字列を作る
static QString plainHeadingTextForAnchor(const QString &raw)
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
	s.remove(QStringLiteral("***"));
	s.remove(QStringLiteral("**"));
	s.remove(QStringLiteral("~~"));
	s.remove(QChar('`'));
	return s.trimmed();
}

//	::toc / ::toc{depth=N} 行以降の見出しを抽出し、クリック可能なリンク付き目次を挿入する
void insertTocBlock(
	QTextCursor &cursor,
	const QStringList &lines,
	int tocLn,
	int maxDepth,
	ParseState &st,
	QVector<int> &srcLineToBlock,
	QVector<int> &blockToSrcLine,
	int startSrcPos,
	int endSrcPos,
	QVector<MarkdownPreviewQ::SyncSpan> *spans)
{
	if( st.inQuote ) {
		st.inQuote = false;
		finishBlockMarginIfNeeded(cursor, kBlockQuote);
	}
	st.activeListIndent = 0;
	st.listNum = 0;

	struct TocItem {
		int level = 2;
		QString rawText;
		QString anchorText;
	};
	QVector<TocItem> items;
	const int nLines = static_cast<int>(lines.size());
	const int minLevel = (maxDepth <= 1) ? 1 : 2;
	bool inCode = false;
	bool inComment = false;
	bool inStyle = false;
	bool styleIsFence = false;
	bool inMath = false;
	int tocHeadingBase = 0;
	int tocHeadingNums[6] = {0, 0, 0, 0, 0, 0};
	for( int k = 0; k < nLines; ++k ) {
		const QString &l = lines[k];
		if( inStyle ) {
			if( styleIsFence ) {
				const QString trimmed = l.trimmed();
				bool isClose = (trimmed.size() >= 3);
				for( qsizetype ci = 0; isClose && ci < trimmed.size(); ++ci ) {
					if( trimmed[ci] != QChar(':') )
						isClose = false;
				}
				if( isClose ) {
					inStyle = false;
					styleIsFence = false;
				}
			} else if( l.contains(QStringLiteral("</style>"), Qt::CaseInsensitive) ) {
				inStyle = false;
			}
			continue;
		}
		if( !inCode && !inMath && !inComment ) {
			const QString ts = l.trimmed();
			if( ts.startsWith(QStringLiteral(":::")) ) {
				qsizetype c = 0;
				while( c < ts.size() && ts[c] == QChar(':') )
					++c;
				if( QStringView(ts).mid(c).trimmed().compare(u"style", Qt::CaseInsensitive) == 0 ) {
					inStyle = true;
					styleIsFence = true;
					continue;
				}
			}
			if( ts.startsWith(QStringLiteral("<style"), Qt::CaseInsensitive)
				&& ts.size() >= 7 && (ts[6] == QChar('>') || ts[6].isSpace()) )
			{
				if( !ts.contains(QStringLiteral("</style>"), Qt::CaseInsensitive) ) {
					inStyle = true;
					styleIsFence = false;
				}
				continue;
			}
		}
		if( !inComment && !inMath && isCodeFence(l) ) {
			inCode = !inCode;
			continue;
		}
		if( inCode )
			continue;
		if( !inComment ) {
			if( inMath ) {
				if( isMathFenceEnd(l) )
					inMath = false;
				continue;
			}
			bool singleMath = false;
			if( isMathFenceStart(l, nullptr, &singleMath) ) {
				if( !singleMath )
					inMath = true;
				continue;
			}
		}
		bool commentOnly = false;
		const QString cleaned = stripHtmlComments(l, inComment, commentOnly);
		if( commentOnly || cleaned.trimmed().isEmpty() )
			continue;
		QString hText;
		const int lv = parseHeading(cleaned, hText);
		if( lv > 0 ) {
			QString numRest;
			QString displayText = hText.trimmed();
			if( stripAutoHeadingPrefix(hText, numRest) ) {
				const QString numStr = advanceHeadingNumber(lv, tocHeadingBase, tocHeadingNums);
				displayText = (numStr + numRest).trimmed();
			}
			if( k > tocLn && lv >= minLevel && lv <= maxDepth ) {
				const QString anchor = plainHeadingTextForAnchor(displayText);
				items.append({lv, displayText, anchor.isEmpty() ? displayText : anchor});
			}
		}
	}

	static const QTextListFormat::Style kListStyles[3] = {
		QTextListFormat::ListDisc,
		QTextListFormat::ListCircle,
		QTextListFormat::ListSquare,
	};

	const int firstPrvPos = cursor.position();
	int firstBn = -1;
	if( items.isEmpty() ) {
		if( st.hasEmittedBlock )
			cursor.insertBlock();
		st.hasEmittedBlock = true;
		st.lastLineEmitted = true;
		if( QTextList *curList = cursor.currentList() )
			curList->remove(cursor.block());
		QTextBlockFormat bf;
		bf.setTopMargin(4.0);
		bf.setBottomMargin(4.0);
		QTextCharFormat cf;
		cf.setForeground(QColor(0x88, 0x88, 0x88));
		cursor.setBlockFormat(bf);
		cursor.setBlockCharFormat(cf);
		cursor.block().setUserState(kBlockNormal);
		cursor.insertText(QStringLiteral("(TOC)"), cf);
		firstBn = cursor.block().blockNumber();
		if( blockToSrcLine.size() <= firstBn )
			blockToSrcLine.resize(firstBn + 1, tocLn);
		blockToSrcLine[firstBn] = tocLn;
	} else {
		for( qsizetype idx = 0; idx < items.size(); ++idx ) {
			const TocItem &it = items[idx];
			if( st.hasEmittedBlock )
				cursor.insertBlock();
			st.hasEmittedBlock = true;
			st.lastLineEmitted = true;
			const int relIndent = qMax(0, it.level - minLevel);
			const int targetIndent = relIndent + 1;
			QTextBlockFormat bf;
			bf.setTopMargin(idx == 0 ? 4.0 : 1.0);
			bf.setBottomMargin(idx + 1 == items.size() ? 6.0 : 1.0);
			cursor.setBlockFormat(bf);
			cursor.block().setUserState(kBlockNormal);

			QTextList *curList = cursor.currentList();
			if( !curList || curList->format().indent() != targetIndent ) {
				QTextListFormat lf;
				lf.setStyle(kListStyles[relIndent % 3]);
				lf.setIndent(targetIndent);
				cursor.createList(lf);
			}

			QTextCharFormat linkCf;
			linkCf.setAnchor(true);
			linkCf.setAnchorHref(QStringLiteral("#") + QString::fromUtf8(QUrl::toPercentEncoding(it.anchorText)));
			linkCf.setForeground(QColor(0x00, 0x55, 0xCC));
			linkCf.setFontUnderline(true);
			cursor.setBlockCharFormat(linkCf);
			//	目次内は脚注を増やさないよう footnotes = nullptr、同期スパンはブロック単位で管理
			insertInlineFormatted(cursor, it.rawText, linkCf, st.basePt, st.maxImgWidth, &st.hasImages, -1, nullptr, 0, nullptr, nullptr, &st.cssRules, st.devicePixelRatio, st.dynamicResources, st.textColor);

			const int bn = cursor.block().blockNumber();
			if( firstBn < 0 )
				firstBn = bn;
			if( blockToSrcLine.size() <= bn )
				blockToSrcLine.resize(bn + 1, tocLn);
			blockToSrcLine[bn] = tocLn;
		}
		st.activeListIndent = 0;
		st.listNum = 0;
	}

	if( firstBn >= 0 && tocLn >= 0 && tocLn < srcLineToBlock.size() )
		srcLineToBlock[tocLn] = firstBn;
	if( spans && startSrcPos >= 0 ) {
		spans->push_back({startSrcPos, firstPrvPos, 0});
		if( endSrcPos >= startSrcPos )
			spans->push_back({endSrcPos, cursor.position(), 0});
	}
}

//	```keisen ... ``` フェンスブロックを QImage に描画して返す（MarkdownPreview / RichTextEdit 共通）
QImage renderKeisenBlockImage(const QString &fenceLine, const QStringList &lines, qreal basePt, int *outLineHeight, QVector<QVector<int>> *outLineCharX)
{
	if( outLineCharX )
		outLineCharX->clear();
	const int nLines = static_cast<int>(lines.size());
	if( nLines <= 0 )
		return QImage();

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
	font.setPointSizeF(basePt > 0.0 ? basePt * 1.2 : 12.0);
	QFontMetrics fm(font);

	QStringList expandedLines;
	expandedLines.reserve(nLines);
	if( outLineCharX )
		outLineCharX->reserve(nLines);
	for( const QString &rawLine : lines ) {
		QString exp;
		exp.reserve(rawLine.size());
		QVector<int> charX;
		if( outLineCharX )
			charX.reserve(rawLine.size() + 1);
		int col = 0;
		int adv = 0;
		for( qsizetype k = 0; k < rawLine.size(); ++k ) {
			if( outLineCharX )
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
					if( outLineCharX )
						charX.append(5 + adv);
					adv += fm.horizontalAdvance(QString(pair, 2));
					col += 2;
				} else {
					adv += fm.horizontalAdvance(rawLine[k]);
					col += (rawLine[k].unicode() >= 0x80) ? 2 : 1;
				}
			}
		}
		if( outLineCharX ) {
			charX.append(5 + adv);
			outLineCharX->append(std::move(charX));
		}
		expandedLines.append(std::move(exp));
	}

	int width = 100;
	for( const QString &lineText : expandedLines )
		width = qMax(width, fm.horizontalAdvance(lineText) + 10);
	const int lineHeight = qMax(1, fm.lineSpacing());
	if( outLineHeight )
		*outLineHeight = lineHeight;
	width = qBound(1, width, 4096);
	const int height = qBound(1, lineHeight * nLines, 4096);
	const int halfW = qMax(1, fm.horizontalAdvance(u'A'));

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
		return QImage();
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
	return img;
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
	QVector<MarkdownPreviewQ::SyncSpan> *spans = nullptr,
	const QVector<int> &keisenLineStarts = {},
	QVector<MarkdownPreviewQ::KeisenBlockInfo> *keisenBlocks = nullptr)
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

	int lineHeight = 1;
	QVector<QVector<int>> lineCharX;
	const QImage img = renderKeisenBlockImage(fenceLine, lines, st.basePt, &lineHeight, keisenBlocks ? &lineCharX : nullptr);
	if( img.isNull() )
		return;
	const int width = img.width();
	const int height = img.height();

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
		MarkdownPreviewQ::KeisenBlockInfo info;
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

struct BoxDrawEntry {
	QRectF drawRect;
	qreal radius = 0.0;
	bool drawBorder = false;
	QColor bgColor;
};

QRectF collectBoxFrames(
	QTextFrame *frame,
	QAbstractTextDocumentLayout *layout,
	const QPointF &offset,
	QVector<BoxDrawEntry> &entries)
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
			uniteRect(collectBoxFrames(child, layout, offset, entries));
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
		const QColor bgColor = tf.hasProperty(kPropBoxBgColor) ? tf.colorProperty(kPropBoxBgColor) : QColor();
		const QRectF tblRect = layout->frameBoundingRect(table);
		if( outerRect.isValid() ) {
			if( isRoundedBox ) {
				const qreal halfPen = kBoxBorderWidth * 0.5;
				QRectF drawRect = outerRect.adjusted(-pad - halfPen, -pad - halfPen, pad + halfPen, pad + halfPen);
				if( tblRect.isValid() && tblRect.width() > 1.0 )
					drawRect.setRight(drawRect.left() + tblRect.width() - kBoxBorderWidth);
				drawRect.translate(offset);
				const qreal radius = qMin(kBoxRoundRadius, qMin(drawRect.width(), drawRect.height()) * 0.5);
				entries.append({drawRect, radius, true, bgColor});
				outerRect = outerRect.adjusted(-pad - kBoxBorderWidth, -pad - kBoxBorderWidth, pad + kBoxBorderWidth, pad + kBoxBorderWidth);
				if( tblRect.isValid() && tblRect.width() > 1.0 )
					outerRect.setRight(outerRect.left() + tblRect.width());
			} else if( pad > 0.0 || border > 0.0 ) {
				if( bgColor.isValid() ) {
					const qreal halfPen = border * 0.5;
					QRectF drawRect = outerRect.adjusted(-pad - halfPen, -pad - halfPen, pad + halfPen, pad + halfPen);
					if( tblRect.isValid() && tblRect.width() > 1.0 )
						drawRect.setRight(drawRect.left() + tblRect.width() - border);
					drawRect.translate(offset);
					entries.append({drawRect, 0.0, false, bgColor});
				}
				outerRect = outerRect.adjusted(-pad - border, -pad - border, pad + border, pad + border);
				if( tblRect.isValid() && tblRect.width() > 1.0 )
					outerRect.setRight(outerRect.left() + tblRect.width());
			} else if( tblRect.isValid() && tblRect.width() > 1.0 ) {
				outerRect.setRight(outerRect.left() + tblRect.width());
			}
		}
	}
	return outerRect;
}

void drawRoundedBoxFrames(
	QPainter &p,
	QTextFrame *frame,
	QAbstractTextDocumentLayout *layout,
	const QPointF &offset,
	const QRectF &clipRect)
{
	if( !frame || !p.isActive() )
		return;
	QVector<BoxDrawEntry> entries;
	collectBoxFrames(frame, layout, offset, entries);
	//	外側（親）から内側（子）の順に描画することで、親の背景色が子ボックスを覆い隠さないようにする
	for( qsizetype i = entries.size() - 1; i >= 0; --i ) {
		const BoxDrawEntry &e = entries[i];
		if( !e.drawRect.intersects(clipRect) )
			continue;
		p.save();
		p.setRenderHint(QPainter::Antialiasing, e.drawBorder);
		p.setBrush(e.bgColor.isValid() ? QBrush(e.bgColor) : QBrush(Qt::NoBrush));
		p.setPen(e.drawBorder ? QPen(QColor(0x66, 0x77, 0x88), kBoxBorderWidth) : QPen(Qt::NoPen));
		if( e.drawBorder )
			p.drawRoundedRect(e.drawRect, e.radius, e.radius);
		else
			p.drawRect(e.drawRect);
		p.restore();
	}
}

void drawCustomBlockDecorations(
	QPainter &p,
	QTextDocument *doc,
	const QPointF &offset,
	const QRectF &clipRect,
	const QColor &quoteBg,
	const QColor &codeBg,
	QTextBlock startBlock,
	bool drawRoundedBoxes)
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
	} else if( b.previous().isValid() && b.previous().blockFormat().headingLevel() >= 2 ) {
		b = b.previous();
	}
	while( b.isValid() ) {
		const QRectF bRect = layout->blockBoundingRect(b).translated(offset);
		if( bRect.top() > clipRect.bottom() + 20.0 )
			break;
		const int state = b.userState();
		if( state != kBlockQuote && state != kBlockCode ) {
			const QTextBlockFormat hbf = b.blockFormat();
			if( hbf.headingLevel() >= 2 ) {
				const int barW = hbf.intProperty(kPropHeadingBarWidth);
				const bool hasSep = hbf.boolProperty(kPropHeadingSeparator);
				qreal textTop = bRect.top();
				qreal textBottom = bRect.bottom();
				if( QTextLayout *bl = b.layout(); bl && bl->lineCount() > 0 ) {
					const QTextLine firstLine = bl->lineAt(0);
					const QTextLine lastLine = bl->lineAt(bl->lineCount() - 1);
					textTop = bRect.top() + firstLine.y();
					textBottom = bRect.top() + lastLine.y() + lastLine.height();
				}
				if( barW > 0 ) {
					const QColor barCol = hbf.property(kPropHeadingBarColor).value<QColor>();
					const qreal hLeftMargin = hbf.leftMargin();
					const qreal barX = bRect.left() + hLeftMargin - static_cast<qreal>(barW) - kHeadingBarGap;
					const QRectF barRect(barX, textTop + 1.0, static_cast<qreal>(barW), qMax(2.0, textBottom - textTop - 2.0));
					if( barRect.intersects(clipRect) && barCol.isValid() )
						p.fillRect(barRect, barCol);
				}
				if( hasSep ) {
					const qreal sepY = textBottom + 2.0;
					const QRectF sepBounds(bRect.left(), sepY - 1.0, bRect.width(), 3.0);
					if( sepBounds.intersects(clipRect) ) {
						p.save();
						p.setPen(QPen(QColor(0x88, 0x90, 0x9E, 150), 1.0));
						p.drawLine(QPointF(bRect.left(), sepY), QPointF(bRect.right(), sepY));
						p.restore();
					}
				}
			}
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
	QVector<MarkdownPreviewQ::SyncSpan> *spans)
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
	insertInlineFormatted(cursor, captionText, cf, cf.fontPointSize(), st.maxImgWidth, &st.hasImages, textSrcPos, spans, 0, fns, st.footnoteCounter(), &st.cssRules, st.devicePixelRatio, st.dynamicResources, st.textColor);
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
	QVector<MarkdownPreviewQ::SyncSpan> *spans,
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
			insertInlineFormatted(cellCur, cellText, cf, st.basePt, st.maxImgWidth, &st.hasImages, cellSrcBase, spans, 0, fns, st.footnoteCounter(), &st.cssRules, st.devicePixelRatio, st.dynamicResources, st.textColor);
			if( fns && fns->size() > fnBefore && st.footnoteSrcLines && srcLine >= 0 )
				st.footnoteSrcLines->insert(srcLine);
			if( spans && cellSrcBase >= 0 && spans->size() == spansBefore )
				spans->push_back({cellSrcBase, cellPrvStart, 0});
			if( spans && cellSrcBase >= 0 && r < rowStartPos.size() && rowStartPos[r] >= 0
				&& r < rowCellRawEnds.size() && c < rowCellRawEnds[r].size() && spans->size() > spansBefore )
			{
				const int cellSrcRawEnd = rowStartPos[r] + rowCellRawEnds[r][c];
				MarkdownPreviewQ::SyncSpan &lastSpan = spans->back();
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
	QVector<MarkdownPreviewQ::SyncSpan> *spans,
	int depth = 0)
{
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
	tableFmt.setBorder(kBoxBorderWidth);
	if( node.opt.rounded ) {
		tableFmt.setBorderStyle(QTextFrameFormat::BorderStyle_None);
		tableFmt.setBorderBrush(Qt::transparent);
		tableFmt.setProperty(kPropBoxRounded, true);
	} else {
		tableFmt.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
		tableFmt.setBorderBrush(QColor(0x66, 0x77, 0x88));
	}
	if( node.opt.bgColor.isValid() )
		tableFmt.setProperty(kPropBoxBgColor, node.opt.bgColor);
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
		if( node.opt.textColor.isValid() ) {
			DivStyle colorDs;
			colorDs.color = node.opt.textColor;
			cellSt.divStack.push_back(colorDs);
			cellSt.textColor = node.opt.textColor;
		}
		const QColor activeTitleColor = !cellSt.divStack.isEmpty()
			? mergeDivStack(cellSt.divStack).color : QColor();

		if( !node.title.isEmpty() || node.children.isEmpty() ) {
			parseAndAppendLine(cellCur, node.title, cellSt, node.srcLine, node.srcBasePos, spans);
			if( cellSt.lastLineEmitted && node.opt.align != Qt::AlignLeft && !cellCur.blockFormat().hasProperty(QTextFormat::BlockAlignment) ) {
				QTextBlockFormat bf = cellCur.blockFormat();
				bf.setAlignment(node.opt.align);
				cellCur.setBlockFormat(bf);
			}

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
					const qreal arrowPct = node.opt.biArrow
						? qMin(9.0, 30.0 / nArrows)
						: qMin(5.0, 20.0 / nArrows);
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
								acf.setForeground(activeTitleColor.isValid() ? activeTitleColor : QColor(0x55, 0x66, 0x77));
								arrowCur.insertText(node.opt.biArrow ? QStringLiteral("\u2190\u2192") : QStringLiteral("\u2192"), acf);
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
						if( node.opt.align != Qt::AlignLeft && !cellCur.blockFormat().hasProperty(QTextFormat::BlockAlignment) ) {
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
	QVector<MarkdownPreviewQ::SyncSpan> *spans,
	QVector<MarkdownPreviewQ::BoxBlockInfo> *boxBlocks = nullptr)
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
	const qreal renderWidth = (st.maxImgWidth > 0.0) ? qBound(80.0, st.maxImgWidth, 960.0) : 640.0;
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
	boxSt.maxImgWidth = qMax(48.0, renderWidth - 32.0);
	const qsizetype boxFnBefore = st.footnotes() ? st.footnotes()->size() : 0;
	boxSt.ownedFootnotes.clear();
	boxSt.externalFootnotes = st.footnotes();
	boxSt.externalFootnoteCounter = st.footnoteCounter();
	QVector<int> dummyS2B;
	QVector<int> dummyB2S;
	QVector<MarkdownPreviewQ::SyncSpan> boxSyncSpans;
	renderBoxNode(boxCur, *root, boxSt, dummyS2B, dummyB2S, boxBlocks ? &boxSyncSpans : nullptr, 0);
	{
		//	テーブル直後の末尾空ブロックによる余分な縦余白を極小化
		QTextCharFormat tinyCf;
		tinyCf.setFontPointSize(0.1);
		boxCur.setBlockCharFormat(tinyCf);
	}

	QAbstractTextDocumentLayout *boxLayout = boxDoc->documentLayout();
	const QSizeF docSz = boxLayout ? boxLayout->documentSize() : boxDoc->size();
	qreal cropW = qMax(1.0, docSz.width());
	qreal cropH = qMax(1.0, docSz.height());
	if( boxLayout ) {
		QVector<BoxDrawEntry> probeEntries;
		collectBoxFrames(boxDoc->rootFrame(), boxLayout, QPointF(0.0, 0.0), probeEntries);
		for( const BoxDrawEntry &e : probeEntries ) {
			cropW = qMax(cropW, e.drawRect.right() + kBoxBorderWidth + 2.0);
			cropH = qMax(cropH, e.drawRect.bottom() + kBoxBorderWidth + 2.0);
		}
	}
	const QRectF cropRect(0.0, 0.0, cropW, cropH);
	const qreal logW = qBound(1.0, std::ceil(cropRect.width()), 4096.0);
	const qreal logH = qBound(1.0, std::ceil(cropRect.height()), 4096.0);
	//	QTextEdit は縮小画像に SmoothPixmapTransform を適用しないため、
	//	画面のネイティブ DPR に合わせて 1:1 ピクセル等倍で描画する
	const qreal dpr = (logW <= 2048.0 && logH <= 2048.0) ? qBound(1.0, st.devicePixelRatio, 3.0) : 1.0;
	const int pxW = qMax(1, qRound(logW * dpr));
	const int pxH = qMax(1, qRound(logH * dpr));

	QImage img(pxW, pxH, QImage::Format_ARGB32_Premultiplied);
	if( !img.isNull() ) {
		const QColor baseBg = st.isDarkTheme ? QColor(0x1E, 0x1E, 0x1E) : QColor(Qt::white);
		img.fill(Qt::transparent);
		QPainter p(&img);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::TextAntialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);
		if( dpr != 1.0 )
			p.scale(dpr, dpr);
		drawCustomBlockDecorations(p, boxDoc.get(), QPointF(0.0, 0.0), cropRect, st.quoteBgColor, st.codeBlockBgColor, QTextBlock(), true);
		QAbstractTextDocumentLayout::PaintContext ctx;
		ctx.clip = cropRect;
		ctx.palette.setColor(QPalette::Text, st.textColor);
		ctx.palette.setColor(QPalette::WindowText, st.textColor);
		ctx.palette.setColor(QPalette::Base, baseBg);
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
			MarkdownPreviewQ::BoxBlockInfo info;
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


int appendMarkdownLinesRange(
	QTextCursor &cursor,
	const QStringList &lines,
	const QVector<int> &lineStarts,
	int startLn,
	int stopLn,
	ParseState &st,
	ViewLineMgr *mgr,
	QVector<int> &srcLineToBlock,
	QVector<int> &blockToSrcLine,
	QVector<MarkdownPreviewQ::SyncSpan> &syncSpans,
	QVector<MarkdownPreviewQ::KeisenBlockInfo> *keisenBlocks,
	QVector<MarkdownPreviewQ::BoxBlockInfo> *boxBlocks)
{
	const int nLines = static_cast<int>(lines.size());
	const int limitLn = qMin(stopLn, nLines);
	int ln = startLn;
	for( ; ln < limitLn; ++ln ) {
		const QString &line = lines[ln];
		if( st.inStyleBlock ) {
			const LineMgr::LineType type = parseAndAppendLine(cursor, line, st, ln, lineStarts[ln], &syncSpans);
			if( mgr ) mgr->setLineType(ln, type);
			continue;
		}
		if( !st.inCodeBlock && !st.inHtmlComment ) {
			int tocDepth = 2;
			if( parseTocDirective(line, &tocDepth) ) {
				st.sawToc = true;
				if( mgr ) mgr->setLineType(ln, LineMgr::LT_BODY);
				const int startSrcPos = lineStarts[ln];
				const int endSrcPos = startSrcPos + static_cast<int>(line.size());
				insertTocBlock(cursor, lines, ln, tocDepth, st, srcLineToBlock, blockToSrcLine, startSrcPos, endSrcPos, &syncSpans);
				continue;
			}
			QString capText;
			int capCol = 0;
			if( ln + 1 < nLines && parseTableCaptionLine(line, capText, &capCol) && isTableStartAt(lines, ln + 1) ) {
				if( mgr ) mgr->setLineType(ln, LineMgr::LT_BODY);
				insertTableCaptionBlock(cursor, capText, true, st, ln, lineStarts[ln] + capCol, srcLineToBlock, blockToSrcLine, &syncSpans);
				st.pendingTableCaption = true;
				continue;
			}
		}
		int csvHeaderRows = 1;
		QString csvWidthSpec;
		if( !st.inCodeBlock && !st.inHtmlComment && isCsvFence(line, &csvHeaderRows, &csvWidthSpec) ) {
			const int csvStartFenceLn = ln;
			if( mgr ) mgr->setLineType(ln, LineMgr::LT_CODE_FENCE);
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
			qsizetype csvFieldStartCol = 0;
			bool csvRecordedCol = false;
			int rowStartLine = ln + 1;
			while( ++ln < nLines && !isCodeFence(lines[ln]) ) {
				if( mgr ) mgr->setLineType(ln, LineMgr::LT_TABLE);
				bool commentOnly = false;
				qsizetype leadStrip = 0;
				const QString cleaned = inQuotes ? lines[ln] : stripHtmlComments(lines[ln], csvInComment, commentOnly, &leadStrip);
				if( !inQuotes && (commentOnly || cleaned.trimmed().isEmpty()) ) {
					rowStartLine = ln + 1;
					continue;
				}
				if( !inQuotes )
					rowStartLine = ln;
				const int csvLineOff = (lineStarts[ln] - lineStarts[rowStartLine]) + static_cast<int>(leadStrip);
				if( parseCsvLine(cleaned, inQuotes, curFields, curField, &curCols, csvLineOff, &curRawEnds, &csvFieldStartCol, &csvRecordedCol) ) {
					rows.append(curFields);
					rowSrcLines.append(rowStartLine);
					rowStartPos.append(lineStarts[rowStartLine]);
					rowCellCols.append(curCols);
					rowCellRawEnds.append(curRawEnds);
				}
			}
			const int csvEndFenceLn = (ln < nLines && isCodeFence(lines[ln])) ? ln : -1;
			if( csvEndFenceLn >= 0 )
				if( mgr ) mgr->setLineType(ln, LineMgr::LT_CODE_FENCE);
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
			if( !rowSrcLines.isEmpty() ) {
				const int firstBn = (rowSrcLines.front() >= 0 && rowSrcLines.front() < srcLineToBlock.size()) ? srcLineToBlock[rowSrcLines.front()] : -1;
				const int lastBn = (rowSrcLines.back() >= 0 && rowSrcLines.back() < srcLineToBlock.size()) ? srcLineToBlock[rowSrcLines.back()] : firstBn;
				if( firstBn >= 0 && csvStartFenceLn < srcLineToBlock.size() )
					srcLineToBlock[csvStartFenceLn] = firstBn;
				if( lastBn >= 0 && csvEndFenceLn >= 0 && csvEndFenceLn < srcLineToBlock.size() )
					srcLineToBlock[csvEndFenceLn] = lastBn;
			}
			if( hasFooter ) {
				++ln;
				if( mgr ) mgr->setLineType(ln, LineMgr::LT_BODY);
				insertTableCaptionBlock(cursor, footText, false, st, ln, lineStarts[ln] + footCol, srcLineToBlock, blockToSrcLine, &syncSpans);
			}
			continue;
		}
		if( !st.inCodeBlock && !st.inHtmlComment && isSvgFence(line) ) {
			const int startFenceLn = ln;
			if( mgr ) mgr->setLineType(ln, LineMgr::LT_CODE_FENCE);
			QStringList svgLines;
			while( ++ln < nLines && !isCodeFence(lines[ln]) ) {
				if( mgr ) mgr->setLineType(ln, LineMgr::LT_CODE_BLOCK);
				svgLines.append(lines[ln]);
			}
			if( ln < nLines && isCodeFence(lines[ln]) )
				if( mgr ) mgr->setLineType(ln, LineMgr::LT_CODE_FENCE);
			const int endLn = qMin(ln, nLines - 1);
			const int startSrcPos = lineStarts[startFenceLn];
			const int endSrcPos = lineStarts[endLn] + static_cast<int>(lines[endLn].size());
			insertSvgBlock(cursor, svgLines.join(QChar('\n')), st, startFenceLn, endLn, srcLineToBlock, blockToSrcLine, startSrcPos, endSrcPos, &syncSpans);
			continue;
		}
		if( !st.inCodeBlock && !st.inHtmlComment && isKeisenFence(line) ) {
			const int startFenceLn = ln;
			const QString fenceLine = line;
			if( mgr ) mgr->setLineType(ln, LineMgr::LT_CODE_FENCE);
			QStringList keisenLines;
			QVector<int> keisenLineStarts;
			while( ++ln < nLines && !isCodeFence(lines[ln]) ) {
				if( mgr ) mgr->setLineType(ln, LineMgr::LT_CODE_BLOCK);
				keisenLines.append(lines[ln]);
				keisenLineStarts.append(lineStarts[ln]);
			}
			if( ln < nLines && isCodeFence(lines[ln]) )
				if( mgr ) mgr->setLineType(ln, LineMgr::LT_CODE_FENCE);
			const int endLn = qMin(ln, nLines - 1);
			const int startSrcPos = lineStarts[startFenceLn];
			const int endSrcPos = lineStarts[endLn] + static_cast<int>(lines[endLn].size());
			insertKeisenBlock(cursor, fenceLine, keisenLines, st, startFenceLn, endLn, srcLineToBlock, blockToSrcLine, startSrcPos, endSrcPos, &syncSpans, keisenLineStarts, keisenBlocks);
			continue;
		}
		if( !st.inCodeBlock && !st.inHtmlComment ) {
			QString firstMath;
			bool singleLineMath = false;
			if( isMathFenceStart(line, &firstMath, &singleLineMath) ) {
				st.sawMath = true;
				const int startFenceLn = ln;
				if( mgr ) mgr->setLineType(ln, LineMgr::LT_CODE_FENCE);
				QStringList mathLines;
				if( !firstMath.isEmpty() )
					mathLines.append(firstMath);
				if( !singleLineMath ) {
					while( ++ln < nLines ) {
						QString beforeClose;
						if( isMathFenceEnd(lines[ln], &beforeClose) ) {
							if( !beforeClose.isEmpty() )
								mathLines.append(beforeClose);
							if( mgr ) mgr->setLineType(ln, LineMgr::LT_CODE_FENCE);
							break;
						}
						if( mgr ) mgr->setLineType(ln, LineMgr::LT_CODE_BLOCK);
						mathLines.append(lines[ln]);
					}
				}
				const int endLn = qMin(ln, nLines - 1);
				const int startSrcPos = lineStarts[startFenceLn];
				const int endSrcPos = lineStarts[endLn] + static_cast<int>(lines[endLn].size());
				insertMathBlock(cursor, mathLines.join(QChar('\n')), st, startFenceLn, endLn, srcLineToBlock, blockToSrcLine, startSrcPos, endSrcPos, &syncSpans);
				continue;
			}
		}
		if( !st.inCodeBlock && !st.inHtmlComment ) {
			int boxIndent = 0;
			BoxOptions boxOpt;
			QString boxText;
			if( parseBoxLine(line, boxIndent, boxOpt, boxText) ) {
				const int endLn = parseAndInsertBoxBlock(cursor, lines, lineStarts, ln, st, srcLineToBlock, blockToSrcLine, &syncSpans, boxBlocks);
				for( int k = ln; k <= endLn; ++k )
					if( mgr ) mgr->setLineType(k, LineMgr::LT_TABLE);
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
					if( mgr ) mgr->setLineType(hln, LineMgr::LT_TABLE);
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
				if( mgr ) mgr->setLineType(sepLn, LineMgr::LT_TABLE);
				ln = sepLn;	//	区切り行を消費
				while( ln + 1 < nLines ) {
					//	テーブル直後の単独コメント行（<!-- align:... --> 等）を誤消費しないよう先読みで確認する
					int probe = ln + 1;
					bool probeComment = st.inHtmlComment;
					bool foundRow = false;
					QStringList rowCells;
					QVector<int> rowCols;
					QVector<int> rowRawEnds;
					qsizetype leadStrip = 0;
					while( probe < nLines ) {
						bool commentOnly = false;
						leadStrip = 0;
						const QString cleaned = stripHtmlComments(lines[probe], probeComment, commentOnly, &leadStrip);
						if( commentOnly ) {
							++probe;
							continue;
						}
						if( parseGfmTableRow(cleaned, rowCells, &rowCols, &rowRawEnds) )
							foundRow = true;
						break;
					}
					if( !foundRow )
						break;
					for( int cLn = ln + 1; cLn < probe; ++cLn ) {
						if( mgr ) mgr->setLineType(cLn, LineMgr::LT_TABLE);
						st.sawHtmlComment = true;
					}
					if( leadStrip > 0 ) {
						st.sawHtmlComment = true;
						for( int &col : rowCols ) col += static_cast<int>(leadStrip);
						for( int &re : rowRawEnds ) re += static_cast<int>(leadStrip);
					}
					st.inHtmlComment = probeComment;
					ln = probe;
					if( mgr ) mgr->setLineType(ln, LineMgr::LT_TABLE);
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
				if( sepLn > 0 && sepLn < srcLineToBlock.size() && srcLineToBlock[sepLn - 1] >= 0 )
					srcLineToBlock[sepLn] = srcLineToBlock[sepLn - 1];
				if( hasFooter ) {
					++ln;
					if( mgr ) mgr->setLineType(ln, LineMgr::LT_BODY);
					insertTableCaptionBlock(cursor, footText, false, st, ln, lineStarts[ln] + footCol, srcLineToBlock, blockToSrcLine, &syncSpans);
				}
				continue;
			}
		}

		const LineMgr::LineType type = parseAndAppendLine(cursor, line, st, ln, lineStarts[ln], &syncSpans);
		if( mgr ) mgr->setLineType(ln, type);
		if( st.lastLineEmitted ) {
			const int bn = cursor.block().blockNumber();
			srcLineToBlock[ln] = bn;
			if( blockToSrcLine.size() <= bn )
				blockToSrcLine.resize(bn + 1, ln);
			blockToSrcLine[bn] = ln;
		} else if( type == LineMgr::LT_CODE_FENCE && st.hasEmittedBlock && ln < srcLineToBlock.size() ) {
			srcLineToBlock[ln] = cursor.block().blockNumber();
		}
	}
	return ln;
}


} // namespace mdpreview
