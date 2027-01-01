#include "MarkdownPreview.h"
#include "MathRenderer.h"
#include "TextDocument.h"

#include <QApplication>
#include <QBuffer>
#include <QCache>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFontMetricsF>
#include <QHash>
#include <QImage>
#include <QKeyEvent>
#include <QLocale>
#include <QMarginsF>
#include <QMenu>
#include <QPageLayout>
#include <QPageSize>
#include <QPagedPaintDevice>
#include <QPainter>
#include <QPaintEvent>
#include <QPalette>
#include <QPointer>
#include <QPrinter>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QSignalBlocker>
#include <QTextDocument>
#include <QTextDocumentWriter>
#include <QUrl>
#include <QXmlStreamReader>
#include <algorithm>
#include <limits>
#include "lunasvg.h"
#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

extern ushort getKeisenConnectionBits(QChar ch);

namespace {
constexpr qreal kHeadingBarGap = 8.0;
constexpr int kMaxInlineDepth = 32;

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

//	```keisen ... ``` フェンスブロックを QImage に描画して返す
QImage renderKeisenBlockImage(const QString &fenceLine, const QStringList &lines, qreal basePt,
                              int *outLineHeight = nullptr, QVector<QVector<int>> *outLineCharX = nullptr,
                              bool isDark = false, int tabWidth = 4)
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
	QColor bgcolor = isDark ? QColor(0x23, 0x26, 0x2C) : QColor(0xF5, 0xF5, 0xF5);
	QColor color = isDark ? QColor(0xE6, 0xE6, 0xE6) : QColor(Qt::black);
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
	const int tw = qMax(1, tabWidth);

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
				const int sp = tw - (col % tw);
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
				const int vc = (adv + halfW / 2) / halfW;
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
			const int vc = (adv0 + halfW / 2) / halfW;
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

struct ProtoCssRule {
	QString selector;
	QString declarations;
};

struct ProtoCssAncestor {
	QString tag;
	QString id;
	QStringList classes;
};

struct ProtoDivStyle {
	QString id;
	QStringList classes;
	RichCharStyle charStyle;
	bool hasBold = false;
	bool hasItalic = false;
	bool hasUnderline = false;
	bool hasStrikeOut = false;
	bool hasAlign = false;
	Qt::Alignment align = Qt::AlignLeft;
	QColor blockBgColor;
	QColor blockBorderColor;
	qreal marginLeft = 0.0;
	qreal padding = 0.0;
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

void applyProtoCssDeclarations(const QString &decls, RichCharStyle &st, qreal basePt, qreal parentPt = 0.0)
{
	const qreal relPt = (parentPt > 0.0) ? parentPt : ((st.fontPointSize > 0.0) ? st.fontPointSize : basePt);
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
				if( ok ) pt = relPt * (pct / 100.0);
			} else if( lv.endsWith(QStringLiteral("rem")) ) {
				const qreal em = lv.left(lv.size() - 3).trimmed().toDouble(&ok);
				if( ok ) pt = basePt * em;
			} else if( lv.endsWith(QStringLiteral("em")) ) {
				const qreal em = lv.left(lv.size() - 2).trimmed().toDouble(&ok);
				if( ok ) pt = relPt * em;
			}
			if( ok && pt > 0.0 )
				st.fontPointSize = qBound(4.0, pt, 128.0);
		}
	}
}

int parseAozoraIndentCount(const QString &s)
{
	const QString t = s.trimmed();
	if( t.isEmpty() )
		return 0;
	int val = 0;
	bool allDigits = true;
	for( const QChar ch : t ) {
		const ushort u = ch.unicode();
		if( u >= '0' && u <= '9' ) {
			val = val * 10 + (u - '0');
		} else if( u >= 0xFF10 && u <= 0xFF19 ) {
			val = val * 10 + (u - 0xFF10);
		} else {
			allDigits = false;
			break;
		}
	}
	if( allDigits )
		return qBound(0, val, 40);
	auto kanjiDigit = [](QChar ch) -> int {
		switch( ch.unicode() ) {
		case 0x4E00: return 1;	//	一
		case 0x4E8C: return 2;	//	二
		case 0x4E09: return 3;	//	三
		case 0x56DB: return 4;	//	四
		case 0x4E94: return 5;	//	五
		case 0x516D: return 6;	//	六
		case 0x4E03: return 7;	//	七
		case 0x516B: return 8;	//	八
		case 0x4E5D: return 9;	//	九
		default: return 0;
		}
	};
	int kVal = 0;
	int cur = 0;
	for( const QChar ch : t ) {
		if( ch.unicode() == 0x5341 ) {	//	十
			kVal += (cur > 0 ? cur : 1) * 10;
			cur = 0;
		} else {
			const int d = kanjiDigit(ch);
			if( d <= 0 )
				return 0;
			cur = cur * 10 + d;
		}
	}
	kVal += cur;
	return qBound(0, kVal, 40);
}

bool parseAozoraIndentBlockDirective(const QString &line, QVector<int> &indentStack)
{
	const QString t = line.trimmed();
	if( !t.startsWith(QStringLiteral("［＃")) || !t.endsWith(QChar(0xFF3D)) )
		return false;
	const QString inner = t.mid(2, t.size() - 3).trimmed();
	if( inner == QStringLiteral("ここで字下げ終わり") || inner == QStringLiteral("ここで字下げ終り") ) {
		if( !indentStack.isEmpty() )
			indentStack.pop_back();
		return true;
	}
	if( inner.startsWith(QStringLiteral("ここから")) ) {
		QString body = inner.mid(4).trimmed();
		if( body.startsWith(QStringLiteral("天から")) )
			body = body.mid(3).trimmed();
		const qsizetype zi = body.indexOf(QStringLiteral("字下げ"));
		if( zi > 0 ) {
			int n = parseAozoraIndentCount(body.left(zi));
			if( n <= 0 ) {
				const qsizetype wrapIdx = body.indexOf(QStringLiteral("折り返して"));
				if( wrapIdx >= 0 && wrapIdx + 5 < zi )
					n = parseAozoraIndentCount(body.mid(wrapIdx + 5, zi - (wrapIdx + 5)));
			}
			if( n > 0 ) {
				indentStack.push_back(n);
				return true;
			}
		}
	}
	return false;
}

bool parseAozoraIndentPrefix(const QString &line, int &outChars, QString &outRest, int &outSrcSkip)
{
	qsizetype pos = 0;
	while( pos < line.size() && (line[pos] == QChar(' ') || line[pos] == QChar('\t')) )
		++pos;
	if( pos + 5 >= line.size() || line[pos] != QChar(0xFF3B) || line[pos + 1] != QChar(0xFF03) )
		return false;
	const qsizetype closePos = line.indexOf(QChar(0xFF3D), pos + 2);
	if( closePos < 0 )
		return false;
	QString inner = line.mid(pos + 2, closePos - (pos + 2)).trimmed();
	if( inner.startsWith(QStringLiteral("ここから")) || inner.startsWith(QStringLiteral("ここで")) )
		return false;
	if( inner.startsWith(QStringLiteral("天から")) )
		inner = inner.mid(3).trimmed();
	if( !inner.endsWith(QStringLiteral("字下げ")) )
		return false;
	const int n = parseAozoraIndentCount(inner.left(inner.size() - 3));
	if( n <= 0 )
		return false;
	outChars = n;
	outSrcSkip = static_cast<int>(closePos + 1);
	outRest = line.mid(closePos + 1);
	return true;
}

bool parseAozoraBottomAlignBlockDirective(const QString &line, QVector<int> &rightAlignStack)
{
	const QString t = line.trimmed();
	if( !t.startsWith(QStringLiteral("［＃")) || !t.endsWith(QChar(0xFF3D)) )
		return false;
	const QString inner = t.mid(2, t.size() - 3).trimmed();
	if( inner == QStringLiteral("ここで地付き終わり") || inner == QStringLiteral("ここで地付き終り")
		|| inner == QStringLiteral("ここで地つき終わり") || inner == QStringLiteral("ここで地つき終り")
		|| inner == QStringLiteral("ここで字上げ終わり") || inner == QStringLiteral("ここで字上げ終り")
		|| inner == QStringLiteral("ここで地上げ終わり") || inner == QStringLiteral("ここで地上げ終り") )
	{
		if( !rightAlignStack.isEmpty() )
			rightAlignStack.pop_back();
		return true;
	}
	if( inner.startsWith(QStringLiteral("ここから")) ) {
		QString body = inner.mid(4).trimmed();
		if( body == QStringLiteral("地付き") || body == QStringLiteral("地つき") ) {
			rightAlignStack.push_back(0);
			return true;
		}
		if( body.startsWith(QStringLiteral("地から")) )
			body = body.mid(3).trimmed();
		if( body.endsWith(QStringLiteral("字上げ")) ) {
			const int n = parseAozoraIndentCount(body.left(body.size() - 3));
			rightAlignStack.push_back(qMax(0, n));
			return true;
		}
	}
	return false;
}

bool parseAozoraBottomAlignPrefix(const QString &line, int &outRightChars, QString &outRest, int &outSrcSkip)
{
	qsizetype pos = 0;
	while( pos < line.size() && (line[pos] == QChar(' ') || line[pos] == QChar('\t')) )
		++pos;
	if( pos + 4 >= line.size() || line[pos] != QChar(0xFF3B) || line[pos + 1] != QChar(0xFF03) )
		return false;
	const qsizetype closePos = line.indexOf(QChar(0xFF3D), pos + 2);
	if( closePos < 0 )
		return false;
	QString inner = line.mid(pos + 2, closePos - (pos + 2)).trimmed();
	if( inner.startsWith(QStringLiteral("ここから")) || inner.startsWith(QStringLiteral("ここで")) )
		return false;
	int rightChars = -1;
	if( inner == QStringLiteral("地付き") || inner == QStringLiteral("地つき") ) {
		rightChars = 0;
	} else {
		if( inner.startsWith(QStringLiteral("地から")) )
			inner = inner.mid(3).trimmed();
		if( inner.endsWith(QStringLiteral("字上げ")) ) {
			const int n = parseAozoraIndentCount(inner.left(inner.size() - 3));
			if( n >= 0 )
				rightChars = n;
		}
	}
	if( rightChars < 0 )
		return false;
	outRightChars = rightChars;
	outSrcSkip = static_cast<int>(closePos + 1);
	outRest = line.mid(closePos + 1);
	return true;
}

bool parseAozoraBottomAlignSuffix(const QString &line, int &outRightChars, QString &outText)
{
	qsizetype endPos = line.size();
	while( endPos > 0 && (line[endPos - 1] == QChar(' ') || line[endPos - 1] == QChar('\t')) )
		--endPos;
	if( endPos < 5 || line[endPos - 1] != QChar(0xFF3D) )
		return false;
	const qsizetype openPos = line.lastIndexOf(QStringLiteral("［＃"), endPos - 2);
	if( openPos <= 0 )
		return false;
	QString inner = line.mid(openPos + 2, (endPos - 1) - (openPos + 2)).trimmed();
	if( const qsizetype wa = inner.indexOf(QStringLiteral("」は")); wa >= 0 )
		inner = inner.mid(wa + 2).trimmed();
	int rightChars = -1;
	if( inner == QStringLiteral("地付き") || inner == QStringLiteral("地つき") ) {
		rightChars = 0;
	} else {
		if( inner.startsWith(QStringLiteral("地から")) )
			inner = inner.mid(3).trimmed();
		if( inner.endsWith(QStringLiteral("字上げ")) ) {
			const int n = parseAozoraIndentCount(inner.left(inner.size() - 3));
			if( n >= 0 )
				rightChars = n;
		}
	}
	if( rightChars < 0 )
		return false;
	qsizetype textEnd = openPos;
	while( textEnd > 0 && (line[textEnd - 1] == QChar(' ') || line[textEnd - 1] == QChar('\t')) )
		--textEnd;
	if( textEnd <= 0 )
		return false;
	outRightChars = rightChars;
	outText = line.left(textEnd);
	return true;
}

bool parseAozoraCenterAlignBlockDirective(const QString &line, int &centerAlignDepth)
{
	const QString t = line.trimmed();
	if( !t.startsWith(QStringLiteral("［＃")) || !t.endsWith(QChar(0xFF3D)) )
		return false;
	const QString inner = t.mid(2, t.size() - 3).trimmed();
	if( inner == QStringLiteral("ここで中央揃え終わり") || inner == QStringLiteral("ここで中央揃え終り")
		|| inner == QStringLiteral("ここで中央ぞろえ終わり") || inner == QStringLiteral("ここで中央ぞろえ終り")
		|| inner == QStringLiteral("ここで左右中央終わり") || inner == QStringLiteral("ここで左右中央終り")
		|| inner == QStringLiteral("中央揃え終わり") || inner == QStringLiteral("中央揃え終り") )
	{
		if( centerAlignDepth > 0 )
			--centerAlignDepth;
		return true;
	}
	if( inner == QStringLiteral("ここから中央揃え") || inner == QStringLiteral("ここから中央ぞろえ")
		|| inner == QStringLiteral("ここから左右中央") )
	{
		++centerAlignDepth;
		return true;
	}
	return false;
}

bool parseAozoraCenterAlignPrefix(const QString &line, QString &outRest, int &outSrcSkip)
{
	qsizetype pos = 0;
	while( pos < line.size() && (line[pos] == QChar(' ') || line[pos] == QChar('\t')) )
		++pos;
	if( pos + 4 >= line.size() || line[pos] != QChar(0xFF3B) || line[pos + 1] != QChar(0xFF03) )
		return false;
	const qsizetype closePos = line.indexOf(QChar(0xFF3D), pos + 2);
	if( closePos < 0 )
		return false;
	const QString inner = line.mid(pos + 2, closePos - (pos + 2)).trimmed();
	if( inner != QStringLiteral("中央揃え") && inner != QStringLiteral("中央ぞろえ")
		&& inner != QStringLiteral("左右中央") && inner != QStringLiteral("ページの左右中央") )
	{
		return false;
	}
	outSrcSkip = static_cast<int>(closePos + 1);
	outRest = line.mid(closePos + 1);
	return true;
}

bool parseAozoraCenterAlignSuffix(const QString &line, QString &outText)
{
	qsizetype endPos = line.size();
	while( endPos > 0 && (line[endPos - 1] == QChar(' ') || line[endPos - 1] == QChar('\t')) )
		--endPos;
	if( endPos < 5 || line[endPos - 1] != QChar(0xFF3D) )
		return false;
	const qsizetype openPos = line.lastIndexOf(QStringLiteral("［＃"), endPos - 2);
	if( openPos <= 0 )
		return false;
	QString inner = line.mid(openPos + 2, (endPos - 1) - (openPos + 2)).trimmed();
	if( const qsizetype wa = inner.indexOf(QStringLiteral("」は")); wa >= 0 )
		inner = inner.mid(wa + 2).trimmed();
	if( inner != QStringLiteral("中央揃え") && inner != QStringLiteral("中央ぞろえ")
		&& inner != QStringLiteral("左右中央") )
	{
		return false;
	}
	qsizetype textEnd = openPos;
	while( textEnd > 0 && (line[textEnd - 1] == QChar(' ') || line[textEnd - 1] == QChar('\t')) )
		--textEnd;
	if( textEnd <= 0 )
		return false;
	outText = line.left(textEnd);
	return true;
}

bool parseAozoraFontStyleBlockDirective(const QString &line, int &boldDepth, int &italicDepth)
{
	const QString t = line.trimmed();
	if( !t.startsWith(QStringLiteral("［＃")) || !t.endsWith(QChar(0xFF3D)) )
		return false;
	const QString inner = t.mid(2, t.size() - 3).trimmed();
	if( inner == QStringLiteral("ここから太字") ) { ++boldDepth; return true; }
	if( inner == QStringLiteral("ここで太字終わり") || inner == QStringLiteral("ここで太字終り") ) {
		if( boldDepth > 0 ) --boldDepth;
		return true;
	}
	if( inner == QStringLiteral("ここから斜体") ) { ++italicDepth; return true; }
	if( inner == QStringLiteral("ここで斜体終わり") || inner == QStringLiteral("ここで斜体終り") ) {
		if( italicDepth > 0 ) --italicDepth;
		return true;
	}
	return false;
}

bool parseAozoraPageBreakDirective(const QString &line, bool &outForcePage)
{
	const QString t = line.trimmed();
	if( !t.startsWith(QStringLiteral("［＃")) || !t.endsWith(QChar(0xFF3D)) )
		return false;
	const QString inner = t.mid(2, t.size() - 3).trimmed();
	if( inner == QStringLiteral("改ページ") || inner == QStringLiteral("改頁")
		|| inner == QStringLiteral("改丁") || inner == QStringLiteral("改見開き") )
	{
		outForcePage = true;
		return true;
	}
	if( inner == QStringLiteral("改段") ) {
		outForcePage = false;
		return true;
	}
	return false;
}

int aozoraHeadingLevelFromTag(const QString &tag)
{
	if( tag.endsWith(QStringLiteral("大見出し")) ) return 2;
	if( tag.endsWith(QStringLiteral("中見出し")) ) return 3;
	if( tag.endsWith(QStringLiteral("小見出し")) ) return 4;
	return 0;
}

bool parseAozoraHeadingBlockDirective(const QString &line, int &activeLevel)
{
	const QString t = line.trimmed();
	if( !t.startsWith(QStringLiteral("［＃")) || !t.endsWith(QChar(0xFF3D)) )
		return false;
	const QString inner = t.mid(2, t.size() - 3).trimmed();
	if( inner == QStringLiteral("大見出し終わり") || inner == QStringLiteral("大見出し終り")
		|| inner == QStringLiteral("中見出し終わり") || inner == QStringLiteral("中見出し終り")
		|| inner == QStringLiteral("小見出し終わり") || inner == QStringLiteral("小見出し終り")
		|| inner == QStringLiteral("ここで見出し終わり") || inner == QStringLiteral("ここで見出し終り") )
	{
		activeLevel = 0;
		return true;
	}
	if( inner == QStringLiteral("大見出し") || inner == QStringLiteral("同行大見出し") || inner == QStringLiteral("窓大見出し") ) {
		activeLevel = 2;
		return true;
	}
	if( inner == QStringLiteral("中見出し") || inner == QStringLiteral("同行中見出し") || inner == QStringLiteral("窓中見出し") ) {
		activeLevel = 3;
		return true;
	}
	if( inner == QStringLiteral("小見出し") || inner == QStringLiteral("同行小見出し") || inner == QStringLiteral("窓小見出し") ) {
		activeLevel = 4;
		return true;
	}
	return false;
}

int parseAozoraHeadingLine(const QString &line, QString &outText, int *outSrcOff = nullptr)
{
	//	末尾空白を除外して「...［＃「...」は大/中/小見出し］」を検出
	qsizetype endPos = line.size();
	while( endPos > 0 && (line[endPos - 1] == QChar(' ') || line[endPos - 1] == QChar('\t')) )
		--endPos;
	if( endPos < 8 || line[endPos - 1] != QChar(0xFF3D) )
		return 0;
	const qsizetype openPos = line.lastIndexOf(QStringLiteral("［＃"), endPos - 2);
	if( openPos <= 0 )
		return 0;
	const QString inner = line.mid(openPos + 2, (endPos - 1) - (openPos + 2)).trimmed();
	if( !inner.contains(QStringLiteral("」は")) )
		return 0;
	const int lv = aozoraHeadingLevelFromTag(inner);
	if( lv <= 0 )
		return 0;
	qsizetype startPos = 0;
	while( startPos < openPos && (line[startPos] == QChar(' ') || line[startPos] == QChar('\t')) )
		++startPos;
	qsizetype textEnd = openPos;
	while( textEnd > startPos && (line[textEnd - 1] == QChar(' ') || line[textEnd - 1] == QChar('\t')) )
		--textEnd;
	if( textEnd <= startPos )
		return 0;
	outText = line.mid(startPos, textEnd - startPos);
	if( outSrcOff )
		*outSrcOff = static_cast<int>(startPos);
	return lv;
}

void applyProtoDivCssDeclarations(const QString &decls, ProtoDivStyle &ds, qreal basePt, qreal parentPt = 0.0)
{
	applyProtoCssDeclarations(decls, ds.charStyle, basePt, parentPt);
	const QStringList parts = decls.split(QChar(';'), Qt::SkipEmptyParts);
	for( const QString &part : parts ) {
		const qsizetype colon = part.indexOf(QChar(':'));
		if( colon <= 0 ) continue;
		const QString key = part.left(colon).trimmed().toLower();
		const QString val = part.mid(colon + 1).trimmed();
		if( val.isEmpty() ) continue;
		if( key == QStringLiteral("font-weight") ) {
			ds.hasBold = true;
		} else if( key == QStringLiteral("font-style") ) {
			ds.hasItalic = true;
		} else if( key == QStringLiteral("text-decoration") ) {
			const QString lv = val.toLower();
			if( lv.contains(QStringLiteral("underline")) || lv == QStringLiteral("none") ) ds.hasUnderline = true;
			if( lv.contains(QStringLiteral("line-through")) || lv == QStringLiteral("none") ) ds.hasStrikeOut = true;
		} else if( key == QStringLiteral("text-align") ) {
			const QString lv = val.toLower();
			if( lv == QStringLiteral("center") ) { ds.hasAlign = true; ds.align = Qt::AlignHCenter; }
			else if( lv == QStringLiteral("right") ) { ds.hasAlign = true; ds.align = Qt::AlignRight; }
			else if( lv == QStringLiteral("left") ) { ds.hasAlign = true; ds.align = Qt::AlignLeft; }
			else if( lv == QStringLiteral("justify") ) { ds.hasAlign = true; ds.align = Qt::AlignJustify; }
		} else if( key == QStringLiteral("background-color") || key == QStringLiteral("background") ) {
			const QColor c = QColor::fromString(val);
			if( c.isValid() ) {
				ds.blockBgColor = c;
				ds.charStyle.background = QColor();
			}
		} else if( key == QStringLiteral("border-color") ) {
			const QColor c = QColor::fromString(val);
			if( c.isValid() ) ds.blockBorderColor = c;
		} else if( key == QStringLiteral("border") ) {
			for( const QString &tok : val.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts) ) {
				const QColor c = QColor::fromString(tok);
				if( c.isValid() ) { ds.blockBorderColor = c; break; }
			}
		} else if( key == QStringLiteral("margin-left") || key == QStringLiteral("padding-left") ) {
			QString lv = val.toLower();
			if( lv.endsWith(QStringLiteral("px")) ) lv.chop(2);
			bool ok = false;
			const qreal px = lv.trimmed().toDouble(&ok);
			if( ok && px >= 0.0 ) ds.marginLeft = qMax(ds.marginLeft, qBound(0.0, px, 200.0));
		} else if( key == QStringLiteral("padding") ) {
			QString lv = val.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts).value(0).toLower();
			if( lv.endsWith(QStringLiteral("px")) ) lv.chop(2);
			bool ok = false;
			const qreal px = lv.trimmed().toDouble(&ok);
			if( ok && px >= 0.0 ) ds.padding = qBound(0.0, px, 40.0);
		}
	}
}

bool protoSimpleSelectorMatches(const QString &selector, const QString &tag, const QString &id, const QStringList &classes)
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

bool protoSelectorMatches(
	const QString &selector,
	const QString &tag,
	const QString &id,
	const QStringList &classes,
	const QVector<ProtoCssAncestor> *ancestors = nullptr)
{
	QString norm = selector;
	norm.replace(QChar('>'), QChar(' '));
	const QStringList parts = norm.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
	if( parts.isEmpty() )
		return false;
	if( !protoSimpleSelectorMatches(parts.last(), tag, id, classes) )
		return false;
	if( parts.size() == 1 )
		return true;
	if( !ancestors || ancestors->isEmpty() )
		return false;
	qsizetype ai = ancestors->size() - 1;
	for( qsizetype pi = parts.size() - 2; pi >= 0; --pi ) {
		bool matched = false;
		while( ai >= 0 ) {
			const ProtoCssAncestor &anc = (*ancestors)[ai];
			--ai;
			if( protoSimpleSelectorMatches(parts[pi], anc.tag, anc.id, anc.classes) ) {
				matched = true;
				break;
			}
		}
		if( !matched )
			return false;
	}
	return true;
}

void applyMatchingProtoCssRules(
	const QVector<ProtoCssRule> *rules,
	const QString &tag,
	const QString &id,
	const QStringList &classes,
	RichCharStyle &st,
	qreal basePt,
	const QVector<ProtoCssAncestor> *ancestors = nullptr,
	qreal parentPt = 0.0)
{
	if( !rules || rules->isEmpty() ) return;
	for( const ProtoCssRule &r : *rules ) {
		if( protoSelectorMatches(r.selector, tag, id, classes, ancestors) )
			applyProtoCssDeclarations(r.declarations, st, basePt, parentPt);
	}
}

ProtoDivStyle parseProtoDivAttributes(
	const QString &attrStr,
	qreal basePt,
	qreal parentPt,
	const QVector<ProtoCssRule> *cssRules,
	const QVector<ProtoCssAncestor> *ancestors)
{
	ProtoDivStyle ds;
	QString inlineStyle;
	qsizetype p = 0;
	const qsizetype len = attrStr.size();
	while( p < len ) {
		while( p < len && attrStr[p].isSpace() ) ++p;
		if( p >= len ) break;
		const qsizetype kStart = p;
		while( p < len && !attrStr[p].isSpace() && attrStr[p] != QChar('=') ) ++p;
		const QString key = attrStr.mid(kStart, p - kStart).toLower();
		while( p < len && attrStr[p].isSpace() ) ++p;
		if( p < len && attrStr[p] == QChar('=') ) {
			++p;
			while( p < len && attrStr[p].isSpace() ) ++p;
			QString val;
			if( p < len && (attrStr[p] == QChar('"') || attrStr[p] == QChar('\'')) ) {
				const QChar q = attrStr[p++];
				const qsizetype vStart = p;
				while( p < len && attrStr[p] != q ) ++p;
				val = attrStr.mid(vStart, p - vStart);
				if( p < len && attrStr[p] == q ) ++p;
			} else {
				const qsizetype vStart = p;
				while( p < len && !attrStr[p].isSpace() ) ++p;
				val = attrStr.mid(vStart, p - vStart);
			}
			if( key == QStringLiteral("id") ) ds.id = val.trimmed();
			else if( key == QStringLiteral("class") ) {
				for( const QString &c : val.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts) )
					ds.classes.append(c);
			} else if( key == QStringLiteral("style") ) {
				inlineStyle = val;
			} else if( key == QStringLiteral("align") ) {
				const QString lv = val.trimmed().toLower();
				if( lv == QStringLiteral("center") ) { ds.hasAlign = true; ds.align = Qt::AlignHCenter; }
				else if( lv == QStringLiteral("right") ) { ds.hasAlign = true; ds.align = Qt::AlignRight; }
				else if( lv == QStringLiteral("left") ) { ds.hasAlign = true; ds.align = Qt::AlignLeft; }
			}
		}
	}
	if( cssRules ) {
		for( const ProtoCssRule &r : *cssRules ) {
			if( protoSelectorMatches(r.selector, QStringLiteral("div"), ds.id, ds.classes, ancestors) )
				applyProtoDivCssDeclarations(r.declarations, ds, basePt, parentPt);
		}
	}
	if( !inlineStyle.isEmpty() )
		applyProtoDivCssDeclarations(inlineStyle, ds, basePt, parentPt);
	return ds;
}

void applyDivStackToBlock(RichBlock &blk, const QVector<ProtoDivStyle> &divStack)
{
	if( divStack.isEmpty() )
		return;
	for( const ProtoDivStyle &ds : divStack ) {
		if( ds.charStyle.foreground.isValid() && !blk.baseCharStyle.foreground.isValid() )
			blk.baseCharStyle.foreground = ds.charStyle.foreground;
		if( !ds.charStyle.fontFamily.isEmpty() && blk.baseCharStyle.fontFamily.isEmpty() )
			blk.baseCharStyle.fontFamily = ds.charStyle.fontFamily;
		if( ds.charStyle.fontPointSize > 0.0 && blk.baseCharStyle.fontPointSize <= 0.0 )
			blk.baseCharStyle.fontPointSize = ds.charStyle.fontPointSize;
		if( ds.hasBold ) blk.baseCharStyle.bold = ds.charStyle.bold;
		if( ds.hasItalic ) blk.baseCharStyle.italic = ds.charStyle.italic;
		if( ds.hasUnderline ) blk.baseCharStyle.underline = ds.charStyle.underline;
		if( ds.hasStrikeOut ) blk.baseCharStyle.strikeOut = ds.charStyle.strikeOut;
		if( ds.hasAlign && blk.blockStyle.headingLevel == 0 )
			blk.blockStyle.alignment = ds.align;
		if( ds.marginLeft > 0.0 )
			blk.blockStyle.leftMargin += ds.marginLeft;
		if( ds.blockBgColor.isValid() && !blk.blockStyle.bgColor.isValid() ) {
			blk.blockStyle.bgColor = ds.blockBgColor;
			const qreal pad = ds.padding > 0.0 ? ds.padding : 4.0;
			blk.blockStyle.padTop = qMax(blk.blockStyle.padTop, pad);
			blk.blockStyle.padBottom = qMax(blk.blockStyle.padBottom, pad);
		}
		if( ds.blockBorderColor.isValid() && !blk.blockStyle.borderColor.isValid() )
			blk.blockStyle.borderColor = ds.blockBorderColor;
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

bool isAbstractFenceOpen(const QString &line)
{
	const QString t = line.trimmed();
	if( !t.startsWith(QStringLiteral(":::")) )
		return false;
	qsizetype c = 0;
	while( c < t.size() && t[c] == QChar(':') ) ++c;
	const QStringView name = QStringView(t).mid(c).trimmed();
	return name.compare(u"abstract", Qt::CaseInsensitive) == 0
		|| name.compare(u"abstruct", Qt::CaseInsensitive) == 0;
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

bool parseCodeFenceOpen(const QString &line, QChar &outChar, int &outLen)
{
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') )
		++i;
	if( i >= line.size() )
		return false;
	const QChar ch = line[i];
	if( ch != QChar('`') && ch != QChar('~') )
		return false;
	qsizetype j = i;
	while( j < line.size() && line[j] == ch )
		++j;
	const int len = static_cast<int>(j - i);
	if( len < 3 )
		return false;
	//	バッククォートフェンスの info string に '`' が含まれる場合はインラインコード行とみなす
	if( ch == QChar('`') ) {
		for( qsizetype k = j; k < line.size(); ++k ) {
			if( line[k] == QChar('`') )
				return false;
		}
	}
	outChar = ch;
	outLen = len;
	return true;
}

bool isMatchingCodeFenceClose(const QString &line, QChar fenceChar, int fenceLen)
{
	if( fenceChar.isNull() || fenceLen < 3 )
		return false;
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') )
		++i;
	qsizetype j = i;
	while( j < line.size() && line[j] == fenceChar )
		++j;
	if( static_cast<int>(j - i) < fenceLen )
		return false;
	while( j < line.size() ) {
		if( line[j] != QChar(' ') && line[j] != QChar('\t') )
			return false;
		++j;
	}
	return true;
}

bool isCodeFenceLine(const QString &line)
{
	QChar ch;
	int len = 0;
	return parseCodeFenceOpen(line, ch, len);
}

//	HTML コメント（<!-- ... -->、複数行またぎ対応）を除去する。インラインコード内の `<!--` は保持する。
void parseHtmlCommentDirectives(const QString &line, int &inOutColumns, int &inOutPageLayout)
{
	const qsizetype len = line.size();
	qsizetype i = 0;
	while( i < len ) {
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
			i = (closePos >= 0) ? closePos : (i + ticks);
			continue;
		}
		if( i + 4 <= len && QStringView(line).mid(i, 4) == u"<!--" ) {
			const qsizetype endPos = line.indexOf(QStringLiteral("-->"), i + 4);
			if( endPos < 0 )
				break;
			const QString body = line.mid(i + 4, endPos - (i + 4)).trimmed();
			static const QRegularExpression reCols(
				QStringLiteral(R"(^columns\s*:\s*([0-4]|default|reset|auto)$)"),
				QRegularExpression::CaseInsensitiveOption);
			static const QRegularExpression rePageLayout(
				QStringLiteral(R"(^(?:pagelayout|page[-_]layout)\s*:\s*(on|off|true|false|1|0|default|reset|auto)$)"),
				QRegularExpression::CaseInsensitiveOption);
			if( const auto m = reCols.match(body); m.hasMatch() ) {
				const QString val = m.captured(1).toLower();
				if( val == QStringLiteral("0") || val == QStringLiteral("default") || val == QStringLiteral("reset") || val == QStringLiteral("auto") )
					inOutColumns = 0;
				else
					inOutColumns = qBound(1, val.toInt(), 4);
			} else if( const auto m = rePageLayout.match(body); m.hasMatch() ) {
				const QString val = m.captured(1).toLower();
				if( val == QStringLiteral("on") || val == QStringLiteral("true") || val == QStringLiteral("1") )
					inOutPageLayout = 1;
				else if( val == QStringLiteral("off") || val == QStringLiteral("false") || val == QStringLiteral("0") )
					inOutPageLayout = 0;
				else
					inOutPageLayout = -1;
			}
			i = endPos + 3;
			continue;
		}
		++i;
	}
}

//	行頭の ::pagelayout=ON/OFF, ::columns=0..4, ::justify=ON/OFF, ::fontsize=N[pt], ::linespacing=N[%], ::table-style=..., ::table-align=..., ::lang=en/jp ディレクティブを判定・適用する
bool parseColonLayoutDirective(
	const QString &line,
	int &inOutColumns,
	int &inOutPageLayout,
	int *inOutJustify = nullptr,
	qreal *inOutFontSizePt = nullptr,
	int *inOutLineSpacingPct = nullptr,
	RichTableStyle *inOutTableStyle = nullptr,
	Qt::Alignment *inOutTableAlign = nullptr,
	int *inOutLang = nullptr)
{
	const QString t = line.trimmed();
	if( !t.startsWith(QStringLiteral("::")) || t.startsWith(QStringLiteral(":::")) )
		return false;
	static const QRegularExpression rePageLayout(
		QStringLiteral(R"(^::(?:pagelayout|page[-_]layout)\s*=\s*(on|off|true|false|1|0|default|reset|auto)$)"),
		QRegularExpression::CaseInsensitiveOption);
	if( const auto m = rePageLayout.match(t); m.hasMatch() ) {
		const QString val = m.captured(1).toLower();
		if( val == QStringLiteral("on") || val == QStringLiteral("true") || val == QStringLiteral("1") )
			inOutPageLayout = 1;
		else if( val == QStringLiteral("off") || val == QStringLiteral("false") || val == QStringLiteral("0") )
			inOutPageLayout = 0;
		else
			inOutPageLayout = -1;
		return true;
	}
	static const QRegularExpression reCols(
		QStringLiteral(R"(^::columns\s*=\s*([0-4]|default|reset|auto)$)"),
		QRegularExpression::CaseInsensitiveOption);
	if( const auto m = reCols.match(t); m.hasMatch() ) {
		const QString val = m.captured(1).toLower();
		if( val == QStringLiteral("0") || val == QStringLiteral("default") || val == QStringLiteral("reset") || val == QStringLiteral("auto") )
			inOutColumns = 0;
		else
			inOutColumns = qBound(1, val.toInt(), 4);
		return true;
	}
	static const QRegularExpression reJustify(
		QStringLiteral(R"(^::justify\s*=\s*(on|off|true|false|1|0|default|reset|auto)$)"),
		QRegularExpression::CaseInsensitiveOption);
	if( const auto m = reJustify.match(t); m.hasMatch() ) {
		if( inOutJustify ) {
			const QString val = m.captured(1).toLower();
			if( val == QStringLiteral("on") || val == QStringLiteral("true") || val == QStringLiteral("1") )
				*inOutJustify = 1;
			else if( val == QStringLiteral("off") || val == QStringLiteral("false") || val == QStringLiteral("0") )
				*inOutJustify = 0;
			else
				*inOutJustify = -1;
		}
		return true;
	}
	static const QRegularExpression reFontSize(
		QStringLiteral(R"(^::(?:fontsize|font[-_]size)\s*=\s*(default|reset|auto|(?:(?:\d+(?:\.\d+)?|\.\d+)\s*(?:pt)?))$)"),
		QRegularExpression::CaseInsensitiveOption);
	if( const auto m = reFontSize.match(t); m.hasMatch() ) {
		QString val = m.captured(1).trimmed().toLower();
		if( val == QStringLiteral("default") || val == QStringLiteral("reset") || val == QStringLiteral("auto") ) {
			if( inOutFontSizePt )
				*inOutFontSizePt = 0.0;
			return true;
		}
		if( val.endsWith(QStringLiteral("pt")) )
			val = val.left(val.size() - 2).trimmed();
		bool ok = false;
		const qreal pt = val.toDouble(&ok);
		if( !ok || pt < 0.0 )
			return false;
		if( inOutFontSizePt )
			*inOutFontSizePt = (pt == 0.0) ? 0.0 : qBound(4.0, pt, 72.0);
		return true;
	}
	static const QRegularExpression reLineSpacing(
		QStringLiteral(R"(^::(?:linespacing|line[-_]spacing)\s*=\s*(default|reset|auto|(?:(?:\d+(?:\.\d+)?|\.\d+)\s*%?))$)"),
		QRegularExpression::CaseInsensitiveOption);
	if( const auto m = reLineSpacing.match(t); m.hasMatch() ) {
		QString val = m.captured(1).trimmed().toLower();
		if( val == QStringLiteral("default") || val == QStringLiteral("reset") || val == QStringLiteral("auto") ) {
			if( inOutLineSpacingPct )
				*inOutLineSpacingPct = -1;
			return true;
		}
		if( val.endsWith(QChar('%')) )
			val = val.left(val.size() - 1).trimmed();
		bool ok = false;
		const qreal pct = val.toDouble(&ok);
		if( !ok || pct < 0.0 )
			return false;
		if( inOutLineSpacingPct )
			*inOutLineSpacingPct = qBound(0, qRound(pct), 200);
		return true;
	}
	static const QRegularExpression reTableStyle(
		QStringLiteral(R"(^::table[-_]?style\s*=\s*(grid|default|reset|auto|booktabs|academic[-_]?jp|double)$)"),
		QRegularExpression::CaseInsensitiveOption);
	if( const auto m = reTableStyle.match(t); m.hasMatch() ) {
		if( inOutTableStyle ) {
			const QString val = m.captured(1).toLower();
			if( val == QStringLiteral("booktabs") )
				*inOutTableStyle = RichTableStyle::Booktabs;
			else if( val == QStringLiteral("double") || val.startsWith(QStringLiteral("academic")) )
				*inOutTableStyle = RichTableStyle::AcademicJp;
			else
				*inOutTableStyle = RichTableStyle::Grid;
		}
		return true;
	}
	static const QRegularExpression reTableAlign(
		QStringLiteral(R"(^::table[-_]?align\s*=\s*(left|center|right|default|reset|auto)$)"),
		QRegularExpression::CaseInsensitiveOption);
	if( const auto m = reTableAlign.match(t); m.hasMatch() ) {
		if( inOutTableAlign ) {
			const QString val = m.captured(1).toLower();
			if( val == QStringLiteral("center") )
				*inOutTableAlign = Qt::AlignHCenter;
			else if( val == QStringLiteral("right") )
				*inOutTableAlign = Qt::AlignRight;
			else
				*inOutTableAlign = Qt::AlignLeft;
		}
		return true;
	}
	static const QRegularExpression reLang(
		QStringLiteral(R"(^::lang\s*=\s*(en|jp|ja|default|reset|auto)$)"),
		QRegularExpression::CaseInsensitiveOption);
	if( const auto m = reLang.match(t); m.hasMatch() ) {
		if( inOutLang ) {
			const QString val = m.captured(1).toLower();
			if( val == QStringLiteral("en") )
				*inOutLang = 0;
			else if( val == QStringLiteral("jp") || val == QStringLiteral("ja") )
				*inOutLang = 1;
			else
				*inOutLang = -1;
		}
		return true;
	}
	return false;
}

QString stripHtmlComments(const QString &line, bool &inComment, bool &outCommentOnly)
{
	outCommentOnly = false;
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
			continue;
		}
		out.append(line[i]);
		++i;
	}
	if( hadComment && out.trimmed().isEmpty() )
		outCommentOnly = true;
	return out;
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

struct ProtoFootnoteCollector {
	int counter = 0;
	QVector<QPair<int, QString>> entries;
};

thread_local const QHash<QString, QString> *s_activeRefLabels = nullptr;

struct ScopedRefLabels {
	const QHash<QString, QString> *prev = nullptr;
	explicit ScopedRefLabels(const QHash<QString, QString> *labels) : prev(s_activeRefLabels) {
		s_activeRefLabels = labels;
	}
	~ScopedRefLabels() {
		s_activeRefLabels = prev;
	}
};

QString extractCaptionLabel(const QString &capText, QString *outLabelKey = nullptr)
{
	if( outLabelKey )
		outLabelKey->clear();
	static const QRegularExpression kLabelRe(
		QStringLiteral(R"(\s*\{\s*#((?:tbl|fig):[^\s\}]+)\s*\})"),
		QRegularExpression::CaseInsensitiveOption);
	const QRegularExpressionMatch m = kLabelRe.match(capText);
	if( !m.hasMatch() )
		return capText;
	if( outLabelKey )
		*outLabelKey = m.captured(1).toLower();
	QString cleaned = capText;
	cleaned.remove(m.capturedStart(0), m.capturedLength(0));
	return cleaned.trimmed();
}

QString extractEquationLabel(const QString &text, QString *outLabelKey = nullptr)
{
	if( outLabelKey )
		outLabelKey->clear();
	static const QRegularExpression kEqLabelRe(
		QStringLiteral(R"(\s*\{\s*#(eq:[^\s\}]+)\s*\})"),
		QRegularExpression::CaseInsensitiveOption);
	const QRegularExpressionMatch m = kEqLabelRe.match(text);
	if( !m.hasMatch() )
		return text;
	if( outLabelKey )
		*outLabelKey = m.captured(1).toLower();
	QString cleaned = text;
	cleaned.remove(m.capturedStart(0), m.capturedLength(0));
	return cleaned.trimmed();
}

bool isRubyKanjiChar(QChar c)
{
	const ushort u = c.unicode();
	return (u >= 0x4E00 && u <= 0x9FFF)
		|| (u >= 0x3400 && u <= 0x4DBF)
		|| (u >= 0xF900 && u <= 0xFAFF)
		|| u == 0x3005	//	々
		|| u == 0x3006	//	〆
		|| u == 0x30F6;	//	ヶ
}

const QHash<quint32, QString> &jisX0213ExternalTable()
{
	static bool s_loaded = false;
	static QHash<quint32, QString> s_table;
	if( !s_loaded ) {
		s_loaded = true;
		const QString appDir = QCoreApplication::applicationDirPath();
		const QStringList candidates = {
			appDir + QStringLiteral("/res/jisx0213-2004-std.txt"),
			appDir + QStringLiteral("/jisx0213-2004-std.txt"),
		};
		for( const QString &path : candidates ) {
			QFile f(path);
			if( !f.open(QIODevice::ReadOnly | QIODevice::Text) )
				continue;
			while( !f.atEnd() ) {
				const QByteArray raw = f.readLine().trimmed();
				if( raw.isEmpty() || raw.startsWith('#') )
					continue;
				const QList<QByteArray> cols = raw.split('\t');
				if( cols.size() < 2 )
					continue;
				const QByteArray jisCol = cols[0].trimmed();
				const QByteArray uniCol = cols[1].trimmed();
				if( jisCol.size() < 6 || jisCol[1] != '-' || !uniCol.startsWith("U+") )
					continue;
				const int plane = (jisCol[0] == '3') ? 1 : ((jisCol[0] == '4') ? 2 : 0);
				if( plane == 0 )
					continue;
				bool okHex = false;
				const uint jisCode = jisCol.mid(2, 4).toUInt(&okHex, 16);
				if( !okHex )
					continue;
				const int ku = static_cast<int>((jisCode >> 8) & 0xFF) - 0x20;
				const int ten = static_cast<int>(jisCode & 0xFF) - 0x20;
				if( ku < 1 || ku > 94 || ten < 1 || ten > 94 )
					continue;
				const QList<QByteArray> cps = uniCol.mid(2).split('+');
				QVector<char32_t> u32;
				bool allOk = !cps.isEmpty();
				for( const QByteArray &cpHex : cps ) {
					bool okCp = false;
					const uint cp = cpHex.toUInt(&okCp, 16);
					if( !okCp || cp == 0 || cp > 0x10FFFF ) { allOk = false; break; }
					u32.append(static_cast<char32_t>(cp));
				}
				if( allOk ) {
					const quint32 key = (static_cast<quint32>(plane) << 16) | (static_cast<quint32>(ku) << 8) | static_cast<quint32>(ten);
					s_table.insert(key, QString::fromUcs4(u32.constData(), u32.size()));
				}
			}
			break;
		}
	}
	return s_table;
}

QString decodeJisX0213MenKuTen(int plane, int ku, int ten)
{
	if( (plane != 1 && plane != 2) || ku < 1 || ku > 94 || ten < 1 || ten > 94 )
		return QString();
	const quint32 key = (static_cast<quint32>(plane) << 16) | (static_cast<quint32>(ku) << 8) | static_cast<quint32>(ten);

	//	1. 外部公式マッピング表（res/jisx0213-2004-std.txt）があれば全第3・第4水準を完全解決
	const auto &ext = jisX0213ExternalTable();
	if( auto it = ext.constFind(key); it != ext.constEnd() )
		return it.value();

	//	2. 青空文庫頻出の JIS X 0213 記号・第3水準ビルトイン表
	switch( key ) {
	case (1u << 16) | (1u << 8) | 25u:  return QString(QChar(0x3005));	//	々
	case (1u << 16) | (2u << 8) | 22u:  return QString(QChar(0x303B));	//	〻 (二の字点)
	case (1u << 16) | (2u << 8) | 23u:  return QString(QChar(0x303C));	//	〼
	case (1u << 16) | (2u << 8) | 24u:  return QString(QChar(0x303E));	//	〾
	case (1u << 16) | (88u << 8) | 85u: return QString(QChar(0x775C));	//	睜 (目＋爭)
	default: break;
	}

	//	3. 1面 1〜84区（JIS X 0208 領域）を Shift_JIS (CP932) 経由で変換
#ifdef Q_OS_WIN
	if( plane == 1 && ku >= 1 && ku <= 84 ) {
		const int j1 = ku + 0x20;
		const int j2 = ten + 0x20;
		char sjis[2];
		sjis[0] = static_cast<char>(((j1 - 0x21) >> 1) + ((j1 <= 0x5E) ? 0x81 : 0xC1));
		sjis[1] = static_cast<char>((j1 & 1)
			? (j2 + ((j2 <= 0x5F) ? 0x1F : 0x20))
			: (j2 + 0x7E));
		wchar_t wbuf[4] = {};
		const int wn = MultiByteToWideChar(932, MB_ERR_INVALID_CHARS, sjis, 2, wbuf, 4);
		if( wn > 0 )
			return QString::fromWCharArray(wbuf, wn);
	}
#endif
	return QString();
}

//	青空文庫外字注記（例: ※［＃「目＋爭」、第3水準1-88-85］ / ※［＃「...」、U+775C、...］）を実文字へ解決
bool tryParseAozoraGaiji(const QString &text, qsizetype pos, qsizetype &outNextPos, QString &outResolved)
{
	const qsizetype len = text.size();
	if( pos + 4 >= len || text[pos] != QChar(0x203B) || text[pos + 1] != QChar(0xFF3B) || text[pos + 2] != QChar(0xFF03) )
		return false;
	const qsizetype closeIdx = text.indexOf(QChar(0xFF3D), pos + 3);
	if( closeIdx <= pos + 3 )
		return false;
	const QString inner = text.mid(pos + 3, closeIdx - (pos + 3));
	if( inner.contains(QChar('\n')) )
		return false;

	//	1) Unicode コードポイント指定（U+XXXX / U+XXXXX）
	static const QRegularExpression reUni(QStringLiteral(R"(U\+([0-9A-Fa-f]{4,6}))"), QRegularExpression::CaseInsensitiveOption);
	const QRegularExpressionMatch um = reUni.match(inner);
	if( um.hasMatch() ) {
		bool ok = false;
		const uint cp = um.captured(1).toUInt(&ok, 16);
		if( ok && cp > 0 && cp <= 0x10FFFF ) {
			const char32_t u32 = static_cast<char32_t>(cp);
			outResolved = QString::fromUcs4(&u32, 1);
			outNextPos = closeIdx + 1;
			return true;
		}
	}

	//	2) JIS X 0213 面-区-点指定（1-88-85 / 2-12-34）
	static const QRegularExpression reMkt(QStringLiteral(R"(([12])-([0-9]{1,2})-([0-9]{1,2}))"));
	const QRegularExpressionMatch mm = reMkt.match(inner);
	if( mm.hasMatch() ) {
		const int plane = mm.captured(1).toInt();
		const int ku = mm.captured(2).toInt();
		const int ten = mm.captured(3).toInt();
		const QString decoded = decodeJisX0213MenKuTen(plane, ku, ten);
		if( !decoded.isEmpty() ) {
			outResolved = decoded;
			outNextPos = closeIdx + 1;
			return true;
		}
	}
	return false;
}

QString resolveAozoraGaijiInString(const QString &s)
{
	if( !s.contains(QChar(0x203B)) )
		return s;
	QString out;
	out.reserve(s.size());
	const qsizetype len = s.size();
	for( qsizetype i = 0; i < len; ) {
		qsizetype nextPos = i;
		QString resolved;
		if( tryParseAozoraGaiji(s, i, nextPos, resolved) ) {
			out.append(resolved);
			i = nextPos;
		} else {
			out.append(s[i]);
			++i;
		}
	}
	return out;
}

QString resolveAozoraBoutenChar(const QString &rawTag)
{
	QString tag = rawTag.trimmed();
	if( tag.startsWith(QStringLiteral("左に")) )
		tag = tag.mid(2).trimmed();
	if( !tag.endsWith(QStringLiteral("傍点")) )
		return QString();
	if( tag == QStringLiteral("白ゴマ傍点") || tag == QStringLiteral("白胡麻傍点") )
		return QString(QChar(0x25E6));	//	◦
	if( tag == QStringLiteral("白丸傍点") )
		return QString(QChar(0x25CB));	//	○
	if( tag == QStringLiteral("丸傍点") )
		return QString(QChar(0x25CF));	//	●
	if( tag == QStringLiteral("白三角傍点") )
		return QString(QChar(0x25B3));	//	△
	if( tag == QStringLiteral("黒三角傍点") || tag == QStringLiteral("三角傍点") )
		return QString(QChar(0x25B2));	//	▲
	if( tag == QStringLiteral("二重丸傍点") )
		return QString(QChar(0x25CE));	//	◎
	if( tag == QStringLiteral("蛇の目傍点") )
		return QString(QChar(0x25C9));	//	◉
	if( tag == QStringLiteral("ばつ傍点") || tag == QStringLiteral("バツ傍点") )
		return QString(QChar(0x00D7));	//	×
	return QString(QChar(0x2022));	//	• (標準傍点・ゴマ傍点)
}

bool isAozoraBousenTag(const QString &rawTag)
{
	QString tag = rawTag.trimmed();
	if( tag.startsWith(QStringLiteral("左に")) )
		tag = tag.mid(2).trimmed();
	return tag.endsWith(QStringLiteral("傍線"))
		|| tag == QStringLiteral("鎖線")
		|| tag == QStringLiteral("破線")
		|| tag == QStringLiteral("波線");
}

bool parseAozoraInlineFontStyleTag(const QString &rawTag, bool &outBold, bool &outItalic)
{
	outBold = false;
	outItalic = false;
	const QString tag = rawTag.trimmed();
	if( tag == QStringLiteral("太字") || tag == QStringLiteral("ボールド") ) {
		outBold = true;
		return true;
	}
	if( tag == QStringLiteral("斜体") || tag == QStringLiteral("イタリック") ) {
		outItalic = true;
		return true;
	}
	if( tag == QStringLiteral("太字斜体") || tag == QStringLiteral("斜体太字")
		|| tag == QStringLiteral("ボールドイタリック") || tag == QStringLiteral("イタリックボールド") )
	{
		outBold = true;
		outItalic = true;
		return true;
	}
	return false;
}

void parseInlineFormatted(
	const QString &text,
	const RichCharStyle &curStyle,
	bool hasCustomStyle,
	QString &outText,
	std::vector<RichInlineSpan> &outSpans,
	qreal basePt = 10.0,
	const QVector<ProtoCssRule> *cssRules = nullptr,
	int depth = 0,
	std::vector<RichInlineObject> *outObjects = nullptr,
	qreal dpr = 1.0,
	const QColor &defaultFg = QColor(Qt::black),
	std::vector<RichFootnoteRef> *outFnRefs = nullptr,
	ProtoFootnoteCollector *fnCollector = nullptr,
	const QVector<ProtoCssAncestor> *cssAncestors = nullptr,
	int srcBasePos = -1,
	std::vector<RichSyncSpan> *outSyncSpans = nullptr,
	std::vector<RichRubySpan> *outRubySpans = nullptr)
{
	if( depth >= kMaxInlineDepth ) {
		const int dispStart = static_cast<int>(outText.size());
		appendStyledText(outText, outSpans, text, curStyle, hasCustomStyle);
		if( outSyncSpans && srcBasePos >= 0 && !text.isEmpty() )
			outSyncSpans->push_back({srcBasePos, dispStart, static_cast<int>(text.size()), depth});
		return;
	}

	const qsizetype len = text.size();
	if( len == 0 )
		return;
	//	プレーンテキスト高速パス：インライン記法トリガー文字が無ければ一括追加
	const bool checkRefLabels = (s_activeRefLabels && !s_activeRefLabels->isEmpty());
	bool hasSpecial = false;
	const QChar *rawData = text.constData();
	for( qsizetype k = 0; k < len; ++k ) {
		const ushort u = rawData[k].unicode();
		if( u < 0x80 ) {
			switch( u ) {
			case '\\': case '&': case '`': case '$':
			case '!':  case '^': case '[': case '<':
			case '*':  case '~': case '_': case ':':
				hasSpecial = true;
				break;
			case '{':
			case '|':
				if( checkRefLabels || outRubySpans != nullptr )
					hasSpecial = true;
				break;
			default:
				break;
			}
			if( hasSpecial )
				break;
		} else if( u == 0x203B || u == 0xFF3B || ((u == 0xFF5C || u == 0x300A) && outRubySpans != nullptr) ) {
			hasSpecial = true;
			break;
		}
	}
	if( !hasSpecial ) {
		const int dispStart = static_cast<int>(outText.size());
		appendStyledText(outText, outSpans, text, curStyle, hasCustomStyle);
		if( outSyncSpans && srcBasePos >= 0 )
			outSyncSpans->push_back({srcBasePos, dispStart, static_cast<int>(len), depth});
		return;
	}

	QString plainBuf;
	qsizetype plainSrcStart = -1;
	auto flushPlain = [&]() {
		if( !plainBuf.isEmpty() ) {
			const int dispStart = static_cast<int>(outText.size());
			appendStyledText(outText, outSpans, plainBuf, curStyle, hasCustomStyle);
			if( outSyncSpans && srcBasePos >= 0 && plainSrcStart >= 0 )
				outSyncSpans->push_back({srcBasePos + static_cast<int>(plainSrcStart), dispStart, static_cast<int>(plainBuf.size()), depth});
			plainBuf.clear();
			plainSrcStart = -1;
		}
	};
	auto subSrc = [&](qsizetype off) -> int {
		return (srcBasePos >= 0) ? (srcBasePos + static_cast<int>(off)) : -1;
	};

	qsizetype i = 0;
	bool prevWasSuper = false;
	while( i < len ) {
		const bool afterSuper = prevWasSuper;
		prevWasSuper = false;
		const QChar ch = text[i];

		//	バックスラッシュエスケープ
		if( ch == QChar('\\') && i + 1 < len && isEscapablePunct(text[i + 1]) ) {
			flushPlain();
			const int dispStart = static_cast<int>(outText.size());
			appendStyledText(outText, outSpans, QString(text[i + 1]), curStyle, hasCustomStyle);
			if( outSyncSpans && srcBasePos >= 0 )
				outSyncSpans->push_back({srcBasePos + static_cast<int>(i + 1), dispStart, 1, depth});
			i += 2;
			continue;
		}

		//	図表・参考文献相互参照（{@tbl:name} / {@fig:name} / {@ref:name}）および参考文献定義（{#ref:name}）
		if( checkRefLabels && ch == QChar('{') && i + 4 < len && (text[i + 1] == QChar('@') || text[i + 1] == QChar('#')) ) {
			const bool isDef = (text[i + 1] == QChar('#'));
			qsizetype closeBrace = -1;
			for( qsizetype pos = i + 2; pos < len; ++pos ) {
				if( text[pos] == QChar('}') ) { closeBrace = pos; break; }
				if( text[pos].isSpace() || text[pos] == QChar('{') ) break;
			}
			if( closeBrace > i + 2 ) {
				const QString key = text.mid(i + 2, closeBrace - (i + 2)).toLower();
				if( !isDef || key.startsWith(QStringLiteral("ref:")) ) {
					const auto it = s_activeRefLabels->constFind(key);
					if( it != s_activeRefLabels->constEnd() ) {
						flushPlain();
						const QString &resolved = it.value();
						const int dispStart = static_cast<int>(outText.size());
						if( !isDef && key.startsWith(QStringLiteral("ref:")) ) {
							RichCharStyle refSt = curStyle;
							refSt.verticalAlign = +1;
							appendStyledText(outText, outSpans, resolved, refSt, true);
						} else {
							appendStyledText(outText, outSpans, resolved, curStyle, hasCustomStyle);
						}
						if( outSyncSpans && srcBasePos >= 0 ) {
							outSyncSpans->push_back({srcBasePos + static_cast<int>(i), dispStart, 0, depth});
							outSyncSpans->push_back({srcBasePos + static_cast<int>(closeBrace + 1), dispStart + static_cast<int>(resolved.size()), 0, depth});
						}
						i = closeBrace + 1;
						continue;
					}
				}
			}
		}

		//	ルビ（{漢字|ルビ}）
		if( outRubySpans && ch == QChar('{') && i + 4 < len ) {
			qsizetype barPos = -1;
			qsizetype closeBrace = -1;
			for( qsizetype pos = i + 1; pos < len; ++pos ) {
				const QChar c = text[pos];
				if( c == QChar('{') || c == QChar('\n') )
					break;
				if( c == QChar('|') ) {
					if( barPos >= 0 ) { barPos = -1; break; }
					barPos = pos;
				} else if( c == QChar('}') ) {
					closeBrace = pos;
					break;
				}
			}
			if( barPos > i + 1 && closeBrace > barPos + 1 ) {
				const QString rawBase = text.mid(i + 1, barPos - (i + 1));
				const QString baseStr = resolveAozoraGaijiInString(rawBase);
				const QString rubyStr = text.mid(barPos + 1, closeBrace - (barPos + 1)).trimmed();
				if( !baseStr.isEmpty() && !rubyStr.isEmpty() ) {
					flushPlain();
					const int dispStart = static_cast<int>(outText.size());
					appendStyledText(outText, outSpans, baseStr, curStyle, hasCustomStyle);
					RichRubySpan rs;
					rs.start = dispStart;
					rs.length = static_cast<int>(baseStr.size());
					rs.rubyText = rubyStr;
					outRubySpans->push_back(std::move(rs));
					if( outSyncSpans && srcBasePos >= 0 ) {
						if( baseStr.size() == rawBase.size() ) {
							outSyncSpans->push_back({srcBasePos + static_cast<int>(i + 1), dispStart, static_cast<int>(baseStr.size()), depth});
						} else {
							outSyncSpans->push_back({srcBasePos + static_cast<int>(i), dispStart, 0, depth});
						}
						outSyncSpans->push_back({srcBasePos + static_cast<int>(closeBrace + 1), dispStart + static_cast<int>(baseStr.size()), 0, depth});
					}
					i = closeBrace + 1;
					continue;
				}
			}
		}

		//	ルビ（|漢字《ルビ》 / ｜漢字《ルビ》）
		if( outRubySpans && (ch == QChar('|') || ch == QChar(0xFF5C)) && i + 4 < len ) {
			qsizetype openAng = -1;
			qsizetype closeAng = -1;
			for( qsizetype pos = i + 1; pos < len; ++pos ) {
				const QChar c = text[pos];
				if( c == QChar('\n') || c == QChar('|') || c == QChar(0xFF5C) || c == QChar(0x300B) )
					break;
				if( c == QChar(0x300A) ) {
					openAng = pos;
					break;
				}
			}
			if( openAng > i + 1 ) {
				for( qsizetype pos = openAng + 1; pos < len; ++pos ) {
					const QChar c = text[pos];
					if( c == QChar('\n') || c == QChar(0x300A) )
						break;
					if( c == QChar(0x300B) ) {
						closeAng = pos;
						break;
					}
				}
			}
			if( openAng > i + 1 && closeAng > openAng + 1 ) {
				const QString rawBase = text.mid(i + 1, openAng - (i + 1));
				const QString baseStr = resolveAozoraGaijiInString(rawBase);
				const QString rubyStr = text.mid(openAng + 1, closeAng - (openAng + 1)).trimmed();
				if( !baseStr.isEmpty() && !rubyStr.isEmpty() ) {
					flushPlain();
					const int dispStart = static_cast<int>(outText.size());
					appendStyledText(outText, outSpans, baseStr, curStyle, hasCustomStyle);
					RichRubySpan rs;
					rs.start = dispStart;
					rs.length = static_cast<int>(baseStr.size());
					rs.rubyText = rubyStr;
					outRubySpans->push_back(std::move(rs));
					if( outSyncSpans && srcBasePos >= 0 ) {
						if( baseStr.size() == rawBase.size() ) {
							outSyncSpans->push_back({srcBasePos + static_cast<int>(i + 1), dispStart, static_cast<int>(baseStr.size()), depth});
						} else {
							outSyncSpans->push_back({srcBasePos + static_cast<int>(i), dispStart, 0, depth});
						}
						outSyncSpans->push_back({srcBasePos + static_cast<int>(closeAng + 1), dispStart + static_cast<int>(baseStr.size()), 0, depth});
					}
					i = closeAng + 1;
					continue;
				}
			}
		}

		//	ルビ（漢字《ルビ》：親文字漢字列の直前が非漢字なら | / ｜ 省略可）
		if( outRubySpans && ch == QChar(0x300A) && !plainBuf.isEmpty() && i + 2 < len ) {
			qsizetype kanjiCount = 0;
			const qsizetype plen = plainBuf.size();
			while( kanjiCount < plen && isRubyKanjiChar(plainBuf[plen - 1 - kanjiCount]) )
				++kanjiCount;
			if( kanjiCount > 0 ) {
				qsizetype closeAng = -1;
				for( qsizetype pos = i + 1; pos < len; ++pos ) {
					const QChar c = text[pos];
					if( c == QChar('\n') || c == QChar(0x300A) )
						break;
					if( c == QChar(0x300B) ) {
						closeAng = pos;
						break;
					}
				}
				if( closeAng > i + 1 ) {
					const QString rubyStr = text.mid(i + 1, closeAng - (i + 1)).trimmed();
					if( !rubyStr.isEmpty() ) {
						const QString baseStr = plainBuf.right(kanjiCount);
						plainBuf.chop(kanjiCount);
						if( !plainBuf.isEmpty() )
							flushPlain();
						else
							plainSrcStart = -1;
						const int dispStart = static_cast<int>(outText.size());
						appendStyledText(outText, outSpans, baseStr, curStyle, hasCustomStyle);
						RichRubySpan rs;
						rs.start = dispStart;
						rs.length = static_cast<int>(baseStr.size());
						rs.rubyText = rubyStr;
						outRubySpans->push_back(std::move(rs));
						if( outSyncSpans && srcBasePos >= 0 ) {
							outSyncSpans->push_back({srcBasePos + static_cast<int>(i - kanjiCount), dispStart, static_cast<int>(baseStr.size()), depth});
							outSyncSpans->push_back({srcBasePos + static_cast<int>(closeAng + 1), dispStart + static_cast<int>(baseStr.size()), 0, depth});
						}
						i = closeAng + 1;
						continue;
					}
				}
			}
		}

		//	青空文庫外字注記（※［＃「目＋爭」、第3水準1-88-85］ / ※［＃...、U+XXXX］）
		if( ch == QChar(0x203B) ) {
			qsizetype nextPos = i;
			QString resolved;
			if( tryParseAozoraGaiji(text, i, nextPos, resolved) ) {
				//	直後に《ルビ》が続く場合は直前の漢字列＋外字文字をまとめてルビ親文字にする
				if( outRubySpans && nextPos + 2 < len && text[nextPos] == QChar(0x300A) ) {
					qsizetype closeAng = -1;
					for( qsizetype pos = nextPos + 1; pos < len; ++pos ) {
						const QChar c = text[pos];
						if( c == QChar('\n') || c == QChar(0x300A) )
							break;
						if( c == QChar(0x300B) ) {
							closeAng = pos;
							break;
						}
					}
					if( closeAng > nextPos + 1 ) {
						const QString rubyStr = text.mid(nextPos + 1, closeAng - (nextPos + 1)).trimmed();
						if( !rubyStr.isEmpty() ) {
							qsizetype kanjiCount = 0;
							const qsizetype plen = plainBuf.size();
							while( kanjiCount < plen && isRubyKanjiChar(plainBuf[plen - 1 - kanjiCount]) )
								++kanjiCount;
							const QString prefixKanji = (kanjiCount > 0) ? plainBuf.right(kanjiCount) : QString();
							if( kanjiCount > 0 )
								plainBuf.chop(kanjiCount);
							if( !plainBuf.isEmpty() )
								flushPlain();
							else
								plainSrcStart = -1;
							const QString baseStr = prefixKanji + resolved;
							const int dispStart = static_cast<int>(outText.size());
							appendStyledText(outText, outSpans, baseStr, curStyle, hasCustomStyle);
							RichRubySpan rs;
							rs.start = dispStart;
							rs.length = static_cast<int>(baseStr.size());
							rs.rubyText = rubyStr;
							outRubySpans->push_back(std::move(rs));
							if( outSyncSpans && srcBasePos >= 0 ) {
								outSyncSpans->push_back({srcBasePos + static_cast<int>(i - kanjiCount), dispStart, 0, depth});
								outSyncSpans->push_back({srcBasePos + static_cast<int>(closeAng + 1), dispStart + static_cast<int>(baseStr.size()), 0, depth});
							}
							i = closeAng + 1;
							continue;
						}
					}
				}
				flushPlain();
				const int dispStart = static_cast<int>(outText.size());
				appendStyledText(outText, outSpans, resolved, curStyle, hasCustomStyle);
				if( outSyncSpans && srcBasePos >= 0 ) {
					outSyncSpans->push_back({srcBasePos + static_cast<int>(i), dispStart, 0, depth});
					outSyncSpans->push_back({srcBasePos + static_cast<int>(nextPos), dispStart + static_cast<int>(resolved.size()), 0, depth});
				}
				i = nextPos;
				continue;
			}
		}

		//	青空文庫 傍点・傍線・太字・斜体（［＃「…」に傍点/傍線］、［＃「…」は太字/斜体］、および範囲注記）
		if( ch == QChar(0xFF3B) && i + 3 < len && text[i + 1] == QChar(0xFF03) ) {
			const qsizetype closeIdx = text.indexOf(QChar(0xFF3D), i + 2);
			if( closeIdx > i + 2 ) {
				const QString inner = text.mid(i + 2, closeIdx - (i + 2)).trimmed();
				auto addBoutenRange = [&](int startPos, int endPos, const QString &dot) {
					if( !outRubySpans || dot.isEmpty() )
						return;
					for( int p = startPos; p < endPos; ) {
						const int clen = (p + 1 < endPos && outText[p].isHighSurrogate() && outText[p + 1].isLowSurrogate()) ? 2 : 1;
						if( !outText[p].isSpace() ) {
							RichRubySpan rs;
							rs.start = p;
							rs.length = clen;
							rs.rubyText = dot;
							outRubySpans->push_back(std::move(rs));
						}
						p += clen;
					}
				};
				auto applyStyleFlagRange = [&](int startPos, int endPos, auto &&applyFn) {
					if( endPos <= startPos )
						return;
					std::vector<RichInlineSpan> updated;
					updated.reserve(outSpans.size() + 3);
					RichInlineSpan baseSp;
					baseSp.start = startPos;
					baseSp.length = endPos - startPos;
					baseSp.style = curStyle;
					applyFn(baseSp.style);
					updated.push_back(baseSp);
					for( const RichInlineSpan &sp : outSpans ) {
						const int spEnd = sp.start + sp.length;
						if( spEnd <= startPos || sp.start >= endPos ) {
							updated.push_back(sp);
							continue;
						}
						if( sp.start < startPos ) {
							RichInlineSpan left = sp;
							left.length = startPos - sp.start;
							updated.push_back(left);
						}
						{
							RichInlineSpan mid = sp;
							mid.start = qMax(sp.start, startPos);
							mid.length = qMin(spEnd, endPos) - mid.start;
							applyFn(mid.style);
							updated.push_back(mid);
						}
						if( spEnd > endPos ) {
							RichInlineSpan right = sp;
							right.start = endPos;
							right.length = spEnd - endPos;
							updated.push_back(right);
						}
					}
					outSpans = std::move(updated);
				};

				//	1) 後置注記：［＃「対象文字列」に傍点 / 傍線］ / ［＃「対象文字列」は太字 / 斜体］
				if( inner.startsWith(QChar(0x300C)) ) {
					const qsizetype sepNi = inner.indexOf(QStringLiteral("」に"), 1);
					if( sepNi > 1 ) {
						const QString target = resolveAozoraGaijiInString(inner.mid(1, sepNi - 1));
						const QString tag = inner.mid(sepNi + 2).trimmed();
						const QString dot = resolveAozoraBoutenChar(tag);
						const bool isBousen = dot.isEmpty() && isAozoraBousenTag(tag);
						if( !target.isEmpty() && (!dot.isEmpty() || isBousen) ) {
							flushPlain();
							const qsizetype matchPos = outText.lastIndexOf(target);
							if( matchPos >= 0 ) {
								const int sPos = static_cast<int>(matchPos);
								const int ePos = sPos + static_cast<int>(target.size());
								if( !dot.isEmpty() )
									addBoutenRange(sPos, ePos, dot);
								else
									applyStyleFlagRange(sPos, ePos, [](RichCharStyle &st) { st.underline = true; });
							}
							if( outSyncSpans && srcBasePos >= 0 )
								outSyncSpans->push_back({srcBasePos + static_cast<int>(closeIdx + 1), static_cast<int>(outText.size()), 0, depth});
							i = closeIdx + 1;
							continue;
						}
					}
					const qsizetype sepWa = inner.indexOf(QStringLiteral("」は"), 1);
					if( sepWa > 1 ) {
						const QString target = resolveAozoraGaijiInString(inner.mid(1, sepWa - 1));
						const QString tag = inner.mid(sepWa + 2).trimmed();
						bool stBold = false;
						bool stItalic = false;
						if( !target.isEmpty() && parseAozoraInlineFontStyleTag(tag, stBold, stItalic) ) {
							flushPlain();
							const qsizetype matchPos = outText.lastIndexOf(target);
							if( matchPos >= 0 ) {
								const int sPos = static_cast<int>(matchPos);
								const int ePos = sPos + static_cast<int>(target.size());
								applyStyleFlagRange(sPos, ePos, [stBold, stItalic](RichCharStyle &st) {
									if( stBold ) st.bold = true;
									if( stItalic ) st.italic = true;
								});
							}
							if( outSyncSpans && srcBasePos >= 0 )
								outSyncSpans->push_back({srcBasePos + static_cast<int>(closeIdx + 1), static_cast<int>(outText.size()), 0, depth});
							i = closeIdx + 1;
							continue;
						}
					}
				}

				//	2) 範囲注記：［＃傍点/傍線/太字/斜体］…［＃…終わり］
				const QString rangeDot = resolveAozoraBoutenChar(inner);
				const bool rangeBousen = rangeDot.isEmpty() && isAozoraBousenTag(inner);
				bool rangeBold = false;
				bool rangeItalic = false;
				const bool rangeFontStyle = rangeDot.isEmpty() && !rangeBousen
					&& parseAozoraInlineFontStyleTag(inner, rangeBold, rangeItalic);
				if( !rangeDot.isEmpty() || rangeBousen || rangeFontStyle ) {
					const QString endMark1 = QStringLiteral("［＃%1終わり］").arg(inner);
					const QString endMark2 = QStringLiteral("［＃%1終り］").arg(inner);
					const QString endMark3 = rangeBousen ? QStringLiteral("［＃傍線終わり］")
						: (!rangeDot.isEmpty() ? QStringLiteral("［＃傍点終わり］") : QString());
					const QString endMark4 = rangeBousen ? QStringLiteral("［＃傍線終り］")
						: (!rangeDot.isEmpty() ? QStringLiteral("［＃傍点終り］") : QString());
					qsizetype endPos = -1;
					qsizetype endLen = 0;
					auto tryFindEnd = [&](const QString &mark) {
						if( mark.isEmpty() )
							return;
						const qsizetype p = text.indexOf(mark, closeIdx + 1);
						if( p >= 0 && (endPos < 0 || p < endPos) ) {
							endPos = p;
							endLen = mark.size();
						}
					};
					tryFindEnd(endMark1);
					tryFindEnd(endMark2);
					tryFindEnd(endMark3);
					tryFindEnd(endMark4);
					if( endPos >= closeIdx + 1 ) {
						flushPlain();
						const QString body = text.mid(closeIdx + 1, endPos - (closeIdx + 1));
						if( !rangeDot.isEmpty() ) {
							const int sPos = static_cast<int>(outText.size());
							parseInlineFormatted(body, curStyle, hasCustomStyle, outText, outSpans, basePt, cssRules, depth + 1, outObjects, dpr, defaultFg, outFnRefs, fnCollector, cssAncestors, subSrc(closeIdx + 1), outSyncSpans, outRubySpans);
							const int ePos = static_cast<int>(outText.size());
							addBoutenRange(sPos, ePos, rangeDot);
						} else {
							RichCharStyle st = curStyle;
							if( rangeBousen ) st.underline = true;
							if( rangeBold ) st.bold = true;
							if( rangeItalic ) st.italic = true;
							parseInlineFormatted(body, st, true, outText, outSpans, basePt, cssRules, depth + 1, outObjects, dpr, defaultFg, outFnRefs, fnCollector, cssAncestors, subSrc(closeIdx + 1), outSyncSpans, outRubySpans);
						}
						if( outSyncSpans && srcBasePos >= 0 )
							outSyncSpans->push_back({srcBasePos + static_cast<int>(endPos + endLen), static_cast<int>(outText.size()), 0, depth});
						i = endPos + endLen;
						continue;
					}
				}
			}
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
				flushPlain();
				const int dispStart = static_cast<int>(outText.size());
				appendStyledText(outText, outSpans, QString(entChar), curStyle, hasCustomStyle);
				if( outSyncSpans && srcBasePos >= 0 ) {
					outSyncSpans->push_back({srcBasePos + static_cast<int>(i), dispStart, 0, depth});
					outSyncSpans->push_back({srcBasePos + static_cast<int>(i + entLen), dispStart + 1, 0, depth});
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
				qsizetype codeSrcOff = i + tickCount;
				QString code = text.mid(codeSrcOff, closePos - codeSrcOff);
				if( code.size() >= 2 && code.front() == QChar(' ') && code.back() == QChar(' ') && !code.trimmed().isEmpty() ) {
					code = code.mid(1, code.size() - 2);
					++codeSrcOff;
				}
				RichCharStyle st = curStyle;
				st.monospace = true;
				const int dispStart = static_cast<int>(outText.size());
				appendStyledText(outText, outSpans, code, st, true);
				if( outSyncSpans && srcBasePos >= 0 )
					outSyncSpans->push_back({srcBasePos + static_cast<int>(codeSrcOff), dispStart, static_cast<int>(code.size()), depth + 1});
				i = closePos + tickCount;
				continue;
			}
			if( plainSrcStart < 0 ) plainSrcStart = i;
			plainBuf.append(text.mid(i, tickCount));
			i += tickCount;
			continue;
		}

		//	インライン数式（$...$）※ $$ 開始・開始直後空白・終了直前空白・終了直後数字（$100 ... $200）は除外
		if( ch == QChar('$') && i + 2 < len && text[i + 1] != QChar('$') && !text[i + 1].isSpace() ) {
			qsizetype closePos = -1;
			for( qsizetype pos = i + 1; pos < len; ++pos ) {
				if( text[pos] == QChar('\\') && pos + 1 < len ) { ++pos; continue; }
				if( text[pos] == QChar('$') ) {
					if( pos + 1 < len && text[pos + 1] == QChar('$') ) { ++pos; continue; }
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
				const qreal curPt = (curStyle.fontPointSize > 0.0) ? curStyle.fontPointSize : basePt;
				const QColor fg = curStyle.foreground.isValid() ? curStyle.foreground
					: (defaultFg.isValid() ? defaultFg : QColor(Qt::black));
				const MathRenderResult mr = outObjects
					? MathRenderer::render(expr, false, curPt, fg, dpr, 0.0)
					: MathRenderResult{};
				if( outObjects && mr.ok && !mr.image.isNull() ) {
					const int dispStart = static_cast<int>(outText.size());
					RichInlineObject obj;
					obj.charIndex = dispStart;
					obj.image = mr.image;
					obj.logicalWidth = mr.logicalWidth;
					obj.logicalHeight = mr.logicalHeight;
					obj.depthPx = mr.depthPx;
					outObjects->push_back(std::move(obj));
					//	不可視 NBSP をプレースホルダとして配置（幅は letterSpacing で logicalWidth ちょうどに調整）
					outText.append(QChar(0x00A0));
					if( outSyncSpans && srcBasePos >= 0 ) {
						outSyncSpans->push_back({srcBasePos + static_cast<int>(i), dispStart, 0, depth});
						outSyncSpans->push_back({srcBasePos + static_cast<int>(closePos + 1), dispStart + 1, 0, depth});
					}
				} else {
					RichCharStyle st = curStyle;
					st.monospace = true;
					st.foreground = QColor(0xA0, 0x40, 0x40);
					const int dispStart = static_cast<int>(outText.size());
					const QString rawMath = text.mid(i, closePos - i + 1);
					appendStyledText(outText, outSpans, rawMath, st, true);
					if( outSyncSpans && srcBasePos >= 0 )
						outSyncSpans->push_back({srcBasePos + static_cast<int>(i), dispStart, static_cast<int>(rawMath.size()), depth});
				}
				i = closePos + 1;
				continue;
			}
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

		//	インライン脚注（^[脚注テキスト]）※リンク・上付きより優先評価、中身空・脚注内ネスト時は無視
		if( fnCollector && ch == QChar('^') && i + 1 < len && text[i + 1] == QChar('[') ) {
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
			if( closeBracket > i + 2 ) {
				flushPlain();
				const QString fnText = text.mid(i + 2, closeBracket - (i + 2));
				const int num = ++fnCollector->counter;
				fnCollector->entries.append({num, fnText});
				RichCharStyle st = curStyle;
				st.verticalAlign = +1;
				const int refPos = static_cast<int>(outText.size());
				const QString fnMark = QStringLiteral("*%1").arg(num);
				appendStyledText(outText, outSpans, fnMark, st, true);
				if( outFnRefs )
					outFnRefs->push_back({refPos, num});
				if( outSyncSpans && srcBasePos >= 0 ) {
					outSyncSpans->push_back({srcBasePos + static_cast<int>(i), refPos, 0, depth});
					outSyncSpans->push_back({srcBasePos + static_cast<int>(closeBracket + 1), refPos + static_cast<int>(fnMark.size()), 0, depth});
				}
				i = closeBracket + 1;
				continue;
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
					parseInlineFormatted(text.mid(i + 1, closeBracket - (i + 1)), st, true, outText, outSpans, basePt, cssRules, depth + 1, outObjects, dpr, defaultFg, outFnRefs, fnCollector, cssAncestors, subSrc(i + 1), outSyncSpans, outRubySpans);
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
							} else if( key == QStringLiteral("color") || key == QStringLiteral("background") || key == QStringLiteral("background-color") ) {
								if( !inlineStyle.isEmpty() && !inlineStyle.endsWith(QChar(';')) )
									inlineStyle += QChar(';');
								inlineStyle += key + QChar(':') + val + QChar(';');
							}
						}
					}
					if( !spanId.isEmpty() || !spanClasses.isEmpty() || !inlineStyle.isEmpty() ) {
						flushPlain();
						RichCharStyle st = curStyle;
						const qreal parentPt = (curStyle.fontPointSize > 0.0) ? curStyle.fontPointSize : basePt;
						applyMatchingProtoCssRules(cssRules, QStringLiteral("span"), spanId, spanClasses, st, basePt, cssAncestors, parentPt);
						if( !inlineStyle.isEmpty() )
							applyProtoCssDeclarations(inlineStyle, st, basePt, parentPt);
						QVector<ProtoCssAncestor> nextAnc = cssAncestors ? *cssAncestors : QVector<ProtoCssAncestor>();
						nextAnc.append({QStringLiteral("span"), spanId, spanClasses});
						parseInlineFormatted(text.mid(i + 1, closeBracket - (i + 1)), st, true, outText, outSpans, basePt, cssRules, depth + 1, outObjects, dpr, defaultFg, outFnRefs, fnCollector, &nextAnc, subSrc(i + 1), outSyncSpans, outRubySpans);
						i = closeBrace + 1;
						continue;
					}
				}
			}
		}

		//	HTML <span ...>...</span> インライン CSS 継承
		if( ch == QChar('<') && QStringView(text).mid(i).startsWith(u"<span", Qt::CaseInsensitive)
			&& i + 5 < len && (text[i + 5] == QChar('>') || text[i + 5].isSpace()) )
		{
			qsizetype openGt = -1;
			QChar inQuote = QChar();
			for( qsizetype pos = i + 5; pos < len; ++pos ) {
				const QChar qc = text[pos];
				if( !inQuote.isNull() ) {
					if( qc == inQuote ) inQuote = QChar();
				} else if( qc == QChar('"') || qc == QChar('\'') ) {
					inQuote = qc;
				} else if( qc == QChar('>') ) {
					openGt = pos;
					break;
				}
			}
			if( openGt >= i + 5 ) {
				int sdepth = 1;
				qsizetype closeTag = -1;
				for( qsizetype pos = openGt + 1; pos < len; ++pos ) {
					if( text[pos] == QChar('<') ) {
						const QStringView sv = QStringView(text).mid(pos);
						if( sv.startsWith(u"<span", Qt::CaseInsensitive) && pos + 5 < len && (text[pos + 5] == QChar('>') || text[pos + 5].isSpace()) ) {
							++sdepth;
							pos += 4;
						} else if( sv.startsWith(u"</span>", Qt::CaseInsensitive) ) {
							if( --sdepth == 0 ) {
								closeTag = pos;
								break;
							}
							pos += 6;
						}
					}
				}
				if( closeTag >= openGt + 1 ) {
					const QString attrStr = text.mid(i + 5, openGt - (i + 5));
					QString spanId, inlineStyle;
					QStringList spanClasses;
					qsizetype p = 0;
					const qsizetype alen = attrStr.size();
					while( p < alen ) {
						while( p < alen && attrStr[p].isSpace() ) ++p;
						if( p >= alen ) break;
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
					flushPlain();
					RichCharStyle st = curStyle;
					const qreal parentPt = (curStyle.fontPointSize > 0.0) ? curStyle.fontPointSize : basePt;
					applyMatchingProtoCssRules(cssRules, QStringLiteral("span"), spanId, spanClasses, st, basePt, cssAncestors, parentPt);
					if( !inlineStyle.isEmpty() )
						applyProtoCssDeclarations(inlineStyle, st, basePt, parentPt);
					QVector<ProtoCssAncestor> nextAnc = cssAncestors ? *cssAncestors : QVector<ProtoCssAncestor>();
					nextAnc.append({QStringLiteral("span"), spanId, spanClasses});
					parseInlineFormatted(text.mid(openGt + 1, closeTag - (openGt + 1)), st, true, outText, outSpans, basePt, cssRules, depth + 1, outObjects, dpr, defaultFg, outFnRefs, fnCollector, &nextAnc, subSrc(openGt + 1), outSyncSpans, outRubySpans);
					i = closeTag + 7;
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
				parseInlineFormatted(text.mid(i + 3, closePos - (i + 3)), st, true, outText, outSpans, basePt, cssRules, depth + 1, outObjects, dpr, defaultFg, outFnRefs, fnCollector, cssAncestors, subSrc(i + 3), outSyncSpans, outRubySpans);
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
				parseInlineFormatted(text.mid(i + 2, closePos - (i + 2)), st, true, outText, outSpans, basePt, cssRules, depth + 1, outObjects, dpr, defaultFg, outFnRefs, fnCollector, cssAncestors, subSrc(i + 2), outSyncSpans, outRubySpans);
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
				parseInlineFormatted(text.mid(i + 2, closePos - (i + 2)), st, true, outText, outSpans, basePt, cssRules, depth + 1, outObjects, dpr, defaultFg, outFnRefs, fnCollector, cssAncestors, subSrc(i + 2), outSyncSpans, outRubySpans);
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
				parseInlineFormatted(text.mid(i + 1, closePos - (i + 1)), st, true, outText, outSpans, basePt, cssRules, depth + 1, outObjects, dpr, defaultFg, outFnRefs, fnCollector, cssAncestors, subSrc(i + 1), outSyncSpans, outRubySpans);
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
					parseInlineFormatted(text.mid(i + 2, closeBrace - (i + 2)), st, true, outText, outSpans, basePt, cssRules, depth + 1, outObjects, dpr, defaultFg, outFnRefs, fnCollector, cssAncestors, subSrc(i + 2), outSyncSpans, outRubySpans);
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
					const int dispStart = static_cast<int>(outText.size());
					const QString numStr = text.mid(i + 1, numEnd - (i + 1));
					appendStyledText(outText, outSpans, numStr, st, true);
					if( outSyncSpans && srcBasePos >= 0 )
						outSyncSpans->push_back({srcBasePos + static_cast<int>(i + 1), dispStart, static_cast<int>(numStr.size()), depth + 1});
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
				parseInlineFormatted(text.mid(i + 2, closeBrace - (i + 2)), st, true, outText, outSpans, basePt, cssRules, depth + 1, outObjects, dpr, defaultFg, outFnRefs, fnCollector, cssAncestors, subSrc(i + 2), outSyncSpans, outRubySpans);
				i = closeBrace + 1;
				continue;
			}
		}

		//	ソフト改行ショートコード（:br:）
		if( ch == QChar(':') && i + 4 <= len && QStringView(text).mid(i, 4) == u":br:" ) {
			flushPlain();
			const int dispStart = static_cast<int>(outText.size());
			appendStyledText(outText, outSpans, QString(QChar::LineSeparator), curStyle, hasCustomStyle);
			if( outSyncSpans && srcBasePos >= 0 ) {
				outSyncSpans->push_back({srcBasePos + static_cast<int>(i), dispStart, 0, depth});
				outSyncSpans->push_back({srcBasePos + static_cast<int>(i + 4), dispStart + 1, 0, depth});
			}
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
					const int dispStart = static_cast<int>(outText.size());
					appendStyledText(outText, outSpans, QString(QChar::LineSeparator), curStyle, hasCustomStyle);
					if( outSyncSpans && srcBasePos >= 0 ) {
						outSyncSpans->push_back({srcBasePos + static_cast<int>(i), dispStart, 0, depth});
						outSyncSpans->push_back({srcBasePos + static_cast<int>(p + 1), dispStart + 1, 0, depth});
					}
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
					parseInlineFormatted(text.mid(i + 5, closeIdx - (i + 5)), st, true, outText, outSpans, basePt, cssRules, depth + 1, outObjects, dpr, defaultFg, outFnRefs, fnCollector, cssAncestors, subSrc(i + 5), outSyncSpans, outRubySpans);
					i = closeIdx + closeTag.size();
					continue;
				}
			}
		}

		//	裸の URL 自動リンク（http://... / https://...）
		if( (ch == QChar('h') || ch == QChar('H')) && curStyle.linkHref.isEmpty() ) {
			const QStringView rest = QStringView(text).mid(i);
			const qsizetype schemeLen = rest.startsWith(u"https://", Qt::CaseInsensitive) ? 8
				: (rest.startsWith(u"http://", Qt::CaseInsensitive) ? 7 : 0);
			if( schemeLen > 0 && i + schemeLen < len ) {
				qsizetype urlEnd = i + schemeLen;
				int parenDepth = 0;
				while( urlEnd < len ) {
					const QChar uc = text[urlEnd];
					if( uc.isSpace() || uc.unicode() >= 0x80 || uc == QChar('<') || uc == QChar('>')
						|| uc == QChar('"') || uc == QChar('\'') || uc == QChar('`') )
						break;
					if( uc == QChar('(') ) {
						++parenDepth;
					} else if( uc == QChar(')') ) {
						if( parenDepth == 0 ) break;
						--parenDepth;
					}
					++urlEnd;
				}
				while( urlEnd > i + schemeLen ) {
					const QChar last = text[urlEnd - 1];
					if( last == QChar('.') || last == QChar(',') || last == QChar(';')
						|| last == QChar(':') || last == QChar('!') || last == QChar('?')
						|| last == QChar(']') || last == QChar('}') )
					{
						--urlEnd;
					} else {
						break;
					}
				}
				if( urlEnd > i + schemeLen ) {
					flushPlain();
					const QString urlStr = text.mid(i, urlEnd - i);
					RichCharStyle st = curStyle;
					st.underline = true;
					st.linkHref = urlStr;
					const int dispStart = static_cast<int>(outText.size());
					appendStyledText(outText, outSpans, urlStr, st, true);
					if( outSyncSpans && srcBasePos >= 0 )
						outSyncSpans->push_back({srcBasePos + static_cast<int>(i), dispStart, static_cast<int>(urlStr.size()), depth});
					i = urlEnd;
					continue;
				}
			}
		}

		if( plainSrcStart < 0 ) plainSrcStart = i;
		plainBuf.append(ch);
		++i;
	}
	flushPlain();
}

bool parseFenceImageAttrs(const QString &opt, QString *outWidthSpec, QString *outHeightSpec, QString *outTrimSpec)
{
	if( opt.size() < 2 || opt.front() != QChar('{') || opt.back() != QChar('}') )
		return false;
	const QString body = opt.mid(1, opt.size() - 2);
	QString wSpec, hSpec, trimSpec;
	qsizetype bp = 0;
	const qsizetype blen = body.size();
	while( bp < blen ) {
		while( bp < blen && (body[bp].isSpace() || body[bp] == QChar(',') || body[bp] == QChar(';')) )
			++bp;
		if( bp >= blen ) break;
		const qsizetype kStart = bp;
		while( bp < blen && !body[bp].isSpace() && body[bp] != QChar('=') && body[bp] != QChar(',') && body[bp] != QChar(';') )
			++bp;
		const QString key = body.mid(kStart, bp - kStart).toLower();
		while( bp < blen && body[bp].isSpace() ) ++bp;
		if( bp < blen && body[bp] == QChar('=') ) {
			++bp;
			while( bp < blen && body[bp].isSpace() ) ++bp;
			QString val;
			if( bp < blen && (body[bp] == QChar('"') || body[bp] == QChar('\'')) ) {
				const QChar q = body[bp++];
				const qsizetype vStart = bp;
				while( bp < blen && body[bp] != q ) ++bp;
				val = body.mid(vStart, bp - vStart);
				if( bp < blen && body[bp] == q ) ++bp;
			} else {
				const qsizetype vStart = bp;
				while( bp < blen && !body[bp].isSpace() && body[bp] != QChar(',') && body[bp] != QChar(';') ) ++bp;
				val = body.mid(vStart, bp - vStart);
			}
			if( key == QStringLiteral("width") ) wSpec = val.trimmed();
			else if( key == QStringLiteral("height") ) hSpec = val.trimmed();
			else if( key == QStringLiteral("trim") ) trimSpec = val.trimmed();
		}
	}
	if( outWidthSpec ) *outWidthSpec = wSpec;
	if( outHeightSpec ) *outHeightSpec = hSpec;
	if( outTrimSpec ) *outTrimSpec = trimSpec;
	return true;
}

bool isSvgFenceLine(
	const QString &line,
	QString *outWidthSpec = nullptr,
	QString *outHeightSpec = nullptr,
	QString *outTrimSpec = nullptr)
{
	if( outWidthSpec ) outWidthSpec->clear();
	if( outHeightSpec ) outHeightSpec->clear();
	if( outTrimSpec ) outTrimSpec->clear();
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') ) ++i;
	const QStringView rest = QStringView(line).mid(i);
	if( !rest.startsWith(u"```") )
		return false;
	const QString after = rest.mid(3).trimmed().toString();
	if( after.compare(QStringLiteral("svg"), Qt::CaseInsensitive) == 0 )
		return true;
	if( !after.startsWith(QStringLiteral("svg"), Qt::CaseInsensitive) )
		return false;
	const QString opt = after.mid(3).trimmed();
	if( opt.isEmpty() )
		return true;
	if( opt.front() != QChar('{') )
		return false;
	return parseFenceImageAttrs(opt, outWidthSpec, outHeightSpec, outTrimSpec);
}

bool parseQuoteLine(const QString &line, QString &outText)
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

enum class ProtoCodeLang {
	None = 0,
	Cpp,
	Java,
	JavaScript,
	TypeScript,
	Python,
};

ProtoCodeLang parseProtoCodeLang(const QString &rawLine)
{
	qsizetype i = 0;
	while( i < rawLine.size() && (rawLine[i] == QChar(' ') || rawLine[i] == QChar('\t')) ) ++i;
	if( i + 3 > rawLine.size() || QStringView(rawLine).mid(i, 3) != u"```" )
		return ProtoCodeLang::None;
	i += 3;
	while( i < rawLine.size() && (rawLine[i] == QChar(' ') || rawLine[i] == QChar('\t')) ) ++i;
	qsizetype end = i;
	while( end < rawLine.size() && !rawLine[end].isSpace() ) ++end;
	if( end <= i ) return ProtoCodeLang::None;
	const QString lang = rawLine.mid(i, end - i).toLower();
	if( lang == QStringLiteral("c++") || lang == QStringLiteral("cpp")
		|| lang == QStringLiteral("cxx") || lang == QStringLiteral("cc") )
		return ProtoCodeLang::Cpp;
	if( lang == QStringLiteral("java") ) return ProtoCodeLang::Java;
	if( lang == QStringLiteral("javascript") || lang == QStringLiteral("js") ) return ProtoCodeLang::JavaScript;
	if( lang == QStringLiteral("typescript") || lang == QStringLiteral("ts") ) return ProtoCodeLang::TypeScript;
	if( lang == QStringLiteral("python") || lang == QStringLiteral("py") ) return ProtoCodeLang::Python;
	return ProtoCodeLang::None;
}

const QSet<QString> &protoCodeKeywordsFor(ProtoCodeLang lang)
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
	case ProtoCodeLang::Cpp:        return kCpp;
	case ProtoCodeLang::Java:       return kJava;
	case ProtoCodeLang::JavaScript: return kJs;
	case ProtoCodeLang::TypeScript: return kTs;
	case ProtoCodeLang::Python:     return kPython;
	default:                        return kEmpty;
	}
}

void appendHighlightedCodeLine(
	const QString &rawLine,
	ProtoCodeLang lang,
	bool &inBlockComment,
	bool isDark,
	QString &outText,
	std::vector<RichInlineSpan> &outSpans)
{
	const int baseOffset = static_cast<int>(outText.size());
	outText.append(rawLine);
	if( lang == ProtoCodeLang::None || rawLine.isEmpty() )
		return;

	const QSet<QString> &keywords = protoCodeKeywordsFor(lang);
	const bool isPy = (lang == ProtoCodeLang::Python);
	const bool hasTemplateStr = (lang == ProtoCodeLang::JavaScript || lang == ProtoCodeLang::TypeScript);

	RichCharStyle kwSt;
	kwSt.bold = true;
	kwSt.foreground = isDark ? QColor(0x6C, 0xB6, 0xFF) : QColor(0x00, 0x00, 0xCC);
	RichCharStyle cmtSt;
	cmtSt.foreground = isDark ? QColor(0x73, 0xC9, 0x91) : QColor(0x4A, 0x9A, 0x4A);

	auto addSpan = [&](qsizetype s, qsizetype n, const RichCharStyle &st) {
		if( n <= 0 ) return;
		RichInlineSpan sp;
		sp.start = baseOffset + static_cast<int>(s);
		sp.length = static_cast<int>(n);
		sp.style = st;
		outSpans.push_back(std::move(sp));
	};
	auto isIdentStart = [](QChar c) {
		const ushort u = c.unicode();
		return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || u == '_';
	};
	auto isIdentCont = [](QChar c) {
		const ushort u = c.unicode();
		return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '_';
	};

	const qsizetype len = rawLine.size();
	qsizetype i = 0;
	while( i < len ) {
		if( inBlockComment ) {
			const qsizetype closePos = rawLine.indexOf(QStringLiteral("*/"), i);
			if( closePos < 0 ) {
				addSpan(i, len - i, cmtSt);
				return;
			}
			const qsizetype endPos = closePos + 2;
			addSpan(i, endPos - i, cmtSt);
			inBlockComment = false;
			i = endPos;
			continue;
		}
		const QChar ch = rawLine[i];
		if( isPy && ch == QChar('#') ) {
			addSpan(i, len - i, cmtSt);
			return;
		}
		if( !isPy && ch == QChar('/') && i + 1 < len && rawLine[i + 1] == QChar('/') ) {
			addSpan(i, len - i, cmtSt);
			return;
		}
		if( !isPy && ch == QChar('/') && i + 1 < len && rawLine[i + 1] == QChar('*') ) {
			const qsizetype closePos = rawLine.indexOf(QStringLiteral("*/"), i + 2);
			if( closePos < 0 ) {
				addSpan(i, len - i, cmtSt);
				inBlockComment = true;
				return;
			}
			const qsizetype endPos = closePos + 2;
			addSpan(i, endPos - i, cmtSt);
			i = endPos;
			continue;
		}
		if( ch == QChar('"') || ch == QChar('\'') || (hasTemplateStr && ch == QChar('`')) ) {
			const QChar quote = ch;
			++i;
			while( i < len ) {
				if( rawLine[i] == QChar('\\') && i + 1 < len ) { i += 2; continue; }
				if( rawLine[i] == quote ) { ++i; break; }
				++i;
			}
			continue;
		}
		if( isIdentStart(ch) ) {
			qsizetype end = i + 1;
			while( end < len && isIdentCont(rawLine[end]) ) ++end;
			if( keywords.contains(rawLine.mid(i, end - i)) )
				addSpan(i, end - i, kwSt);
			i = end;
			continue;
		}
		++i;
	}
}

QImage renderSvgToImage(const QString &svgSource);

QString resolvePreviewImagePath(const QString &src, const QUrl &baseUrl)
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
		if( baseUrl.isLocalFile() ) {
			const QString baseLocal = baseUrl.toLocalFile();
			const QFileInfo baseFi(baseLocal);
			const QDir baseDir = baseFi.isDir() ? QDir(baseLocal) : baseFi.dir();
			return baseDir.filePath(src);
		}
		return src;
	}
	QUrl url = rawUrl;
	if( url.isRelative() && baseUrl.isValid() )
		url = baseUrl.resolved(url);
	return url.isLocalFile() ? url.toLocalFile() : src;
}

QImage loadCachedImage(const QString &localPath)
{
	if( localPath.isEmpty() )
		return QImage();
	const QFileInfo fi(localPath);
	if( !fi.exists() || !fi.isFile() )
		return QImage();
	const QString key = QStringLiteral("%1|%2|%3")
		.arg(fi.canonicalFilePath())
		.arg(fi.lastModified().toMSecsSinceEpoch())
		.arg(fi.size());
	static QCache<QString, QImage> s_imgCache(64 * 1024);	//	上限 64MB（KB 単位）
	if( const QImage *cached = s_imgCache.object(key) )
		return *cached;
	QImage img;
	if( fi.suffix().compare(QStringLiteral("svg"), Qt::CaseInsensitive) == 0 ) {
		QFile f(localPath);
		if( f.open(QIODevice::ReadOnly) )
			img = renderSvgToImage(QString::fromUtf8(f.readAll()));
	} else {
		img = QImage(localPath);
	}
	if( !img.isNull() ) {
		const int costKb = qMax(1, static_cast<int>(img.sizeInBytes() / 1024));
		s_imgCache.insert(key, new QImage(img), costKb);
	}
	return img;
}

QImage renderSvgToImage(const QString &svgSource)
{
	const QString trimmed = svgSource.trimmed();
	const QByteArray utf8 = trimmed.toUtf8();
	if( utf8.isEmpty() )
		return QImage();
	const QByteArray cacheKey = QCryptographicHash::hash(utf8, QCryptographicHash::Sha256);
	static QCache<QByteArray, QImage> s_svgCache(64 * 1024);	//	上限 64MB（KB 単位）
	if( const QImage *cached = s_svgCache.object(cacheKey) )
		return *cached;
	auto svgDoc = lunasvg::Document::loadFromData(utf8.constData(), static_cast<size_t>(utf8.size()));
	if( !svgDoc )
		return QImage();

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
	if( img.isNull() )
		return QImage();
	img.fill(Qt::white);
	img.setDevicePixelRatio(dpr);
	const float docW = svgDoc->width();
	const float docH = svgDoc->height();
	const float sx = (docW > 0.0f) ? (static_cast<float>(pxW) / docW) : static_cast<float>(dpr);
	const float sy = (docH > 0.0f) ? (static_cast<float>(pxH) / docH) : static_cast<float>(dpr);
	lunasvg::Bitmap bitmap(img.bits(), img.width(), img.height(), img.bytesPerLine());
	svgDoc->render(bitmap, lunasvg::Matrix::scaled(sx, sy));
	const int costKb = qMax(1, static_cast<int>(img.sizeInBytes() / 1024));
	s_svgCache.insert(cacheKey, new QImage(img), costKb);
	return img;
}

bool isMathFenceStartLine(const QString &line, QString *outFirstFormula = nullptr, bool *outSingleLine = nullptr, QString *outEqLabel = nullptr)
{
	if( outFirstFormula ) outFirstFormula->clear();
	if( outSingleLine ) *outSingleLine = false;
	if( outEqLabel ) outEqLabel->clear();
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') ) ++i;
	const QStringView rest = QStringView(line).mid(i);
	if( !rest.startsWith(u"$$") )
		return false;
	QString eqLbl;
	const QString after = extractEquationLabel(rest.mid(2).trimmed().toString(), &eqLbl);
	if( outEqLabel && !eqLbl.isEmpty() )
		*outEqLabel = eqLbl;
	if( after.isEmpty() )
		return true;
	if( after.size() >= 2 && after.endsWith(u"$$") && !(after.size() >= 3 && after[after.size() - 3] == QChar('\\')) ) {
		QString innerLbl;
		const QString inner = extractEquationLabel(after.left(after.size() - 2).trimmed(), &innerLbl);
		if( outEqLabel && outEqLabel->isEmpty() && !innerLbl.isEmpty() )
			*outEqLabel = innerLbl;
		if( outFirstFormula ) *outFirstFormula = inner;
		if( outSingleLine ) *outSingleLine = true;
		return true;
	}
	if( outFirstFormula ) *outFirstFormula = after;
	return true;
}

bool isMathFenceEndLine(const QString &line, QString *outBeforeClose = nullptr, QString *outEqLabel = nullptr)
{
	if( outBeforeClose ) outBeforeClose->clear();
	if( outEqLabel ) outEqLabel->clear();
	QString eqLbl;
	const QString t = extractEquationLabel(line.trimmed(), &eqLbl);
	if( t == QStringLiteral("$$") ) {
		if( outEqLabel && !eqLbl.isEmpty() )
			*outEqLabel = eqLbl;
		return true;
	}
	if( t.size() > 2 && t.endsWith(QStringLiteral("$$")) && t[t.size() - 3] != QChar('\\') ) {
		if( outBeforeClose ) *outBeforeClose = t.left(t.size() - 2).trimmed();
		if( outEqLabel && !eqLbl.isEmpty() )
			*outEqLabel = eqLbl;
		return true;
	}
	return false;
}

bool parseImageTrimRect(const QString &trimSpec, QRect &outRect)
{
	outRect = QRect();
	const QString s = trimSpec.trimmed();
	if( s.isEmpty() )
		return false;
	static const QRegularExpression reSep(QStringLiteral(R"([\s,]+)"));
	const QStringList parts = s.split(reSep, Qt::SkipEmptyParts);
	if( parts.size() != 4 )
		return false;
	int v[4] = {0, 0, 0, 0};
	for( int k = 0; k < 4; ++k ) {
		QString tok = parts[k];
		if( tok.endsWith(QStringLiteral("px"), Qt::CaseInsensitive) )
			tok.chop(2);
		bool ok = false;
		const double d = tok.toDouble(&ok);
		if( !ok )
			return false;
		v[k] = qRound(d);
	}
	if( v[2] <= 0 || v[3] <= 0 )
		return false;
	outRect = QRect(v[0], v[1], v[2], v[3]);
	return true;
}

QImage applyImageTrim(const QImage &img, const QString &trimSpec)
{
	if( img.isNull() || trimSpec.isEmpty() )
		return img;
	QRect r;
	if( !parseImageTrimRect(trimSpec, r) )
		return img;
	const qreal dpr = (img.devicePixelRatio() > 0.0) ? img.devicePixelRatio() : 1.0;
	const QRect devRect = (qAbs(dpr - 1.0) > 0.001)
		? QRect(qRound(r.x() * dpr), qRound(r.y() * dpr), qRound(r.width() * dpr), qRound(r.height() * dpr))
		: r;
	const QRect clipped = img.rect().intersected(devRect);
	if( clipped.isEmpty() )
		return img;
	QImage out = img.copy(clipped);
	out.setDevicePixelRatio(dpr);
	return out;
}

bool parseStandaloneImageLine(const QString &line, QString &outAlt, QString &outSrc, QString &outWidthSpec, QString &outHeightSpec, QString *outTrimSpec = nullptr)
{
	if( outTrimSpec )
		outTrimSpec->clear();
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

	QString widthSpec, heightSpec, trimSpec;
	qsizetype nextIdx = closeParen + 1;
	qsizetype braceStart = nextIdx;
	while( braceStart < len && (t[braceStart] == QChar(' ') || t[braceStart] == QChar('\t')) )
		++braceStart;
	if( braceStart < len && t[braceStart] == QChar('{') ) {
		const qsizetype closeBrace = t.indexOf(QChar('}'), braceStart + 1);
		if( closeBrace > braceStart + 1 ) {
			QString candW, candH, candTrim;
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
	if( nextIdx != len )
		return false;

	outAlt = t.mid(2, closeBracket - 2);
	QString src = t.mid(closeBracket + 2, closeParen - (closeBracket + 2)).trimmed();
	if( src.startsWith(QChar('<')) && src.endsWith(QChar('>')) && src.size() >= 2 )
		src = src.mid(1, src.size() - 2);
	outSrc = src;
	outWidthSpec = widthSpec;
	outHeightSpec = heightSpec;
	if( outTrimSpec )
		*outTrimSpec = trimSpec;
	return !outSrc.isEmpty();
}

bool isBase64ImageFenceLine(
	const QString &line,
	QString *outFormat = nullptr,
	QString *outWidthSpec = nullptr,
	QString *outHeightSpec = nullptr,
	QString *outTrimSpec = nullptr)
{
	if( outFormat ) outFormat->clear();
	if( outWidthSpec ) outWidthSpec->clear();
	if( outHeightSpec ) outHeightSpec->clear();
	if( outTrimSpec ) outTrimSpec->clear();
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') )
		++i;
	const QStringView rest = QStringView(line).mid(i);
	if( !rest.startsWith(u"```") )
		return false;
	const QString after = rest.mid(3).trimmed().toString();
	if( after.isEmpty() )
		return false;
	qsizetype p = 0;
	const qsizetype len = after.size();
	while( p < len && !after[p].isSpace() && after[p] != QChar('{') ) ++p;
	const QString fmt = after.left(p).toLower();
	if( fmt != QStringLiteral("png") && fmt != QStringLiteral("jpg") && fmt != QStringLiteral("jpeg")
		&& fmt != QStringLiteral("gif") && fmt != QStringLiteral("webp") && fmt != QStringLiteral("bmp")
		&& fmt != QStringLiteral("svg") )
	{
		return false;
	}
	while( p < len && after[p].isSpace() ) ++p;
	const QString tail = after.mid(p);
	QString opt;
	if( tail.startsWith(QStringLiteral("base64"), Qt::CaseInsensitive) ) {
		opt = tail.mid(6).trimmed();
	} else {
		//	svg は生 SVG フェンスと衝突するため base64 指定必須。それ以外の画像形式は省略を許容
		if( fmt == QStringLiteral("svg") )
			return false;
		opt = tail.trimmed();
	}
	QString wSpec, hSpec, trimSpec;
	if( !opt.isEmpty() ) {
		if( !parseFenceImageAttrs(opt, &wSpec, &hSpec, &trimSpec) )
			return false;
	}
	if( outFormat ) *outFormat = fmt;
	if( outWidthSpec ) *outWidthSpec = wSpec;
	if( outHeightSpec ) *outHeightSpec = hSpec;
	if( outTrimSpec ) *outTrimSpec = trimSpec;
	return true;
}

QImage decodeBase64Image(const QString &fmt, const QString &b64Text)
{
	QByteArray compact;
	compact.reserve(b64Text.size());
	for( const QChar ch : b64Text ) {
		if( !ch.isSpace() && ch.unicode() < 0x80 )
			compact.append(static_cast<char>(ch.unicode()));
	}
	if( compact.isEmpty() )
		return QImage();
	const QByteArray cacheKey = QCryptographicHash::hash(fmt.toUtf8() + QByteArrayLiteral("|") + compact, QCryptographicHash::Sha256);
	static QCache<QByteArray, QImage> s_b64ImgCache(64 * 1024);
	if( const QImage *cached = s_b64ImgCache.object(cacheKey) )
		return *cached;
	const QByteArray raw = QByteArray::fromBase64(compact);
	if( raw.isEmpty() )
		return QImage();
	QImage img = (fmt == QStringLiteral("svg"))
		? renderSvgToImage(QString::fromUtf8(raw))
		: QImage::fromData(raw);
	if( !img.isNull() ) {
		const int costKb = qMax(1, static_cast<int>(img.sizeInBytes() / 1024));
		s_b64ImgCache.insert(cacheKey, new QImage(img), costKb);
	}
	return img;
}

bool isCsvFenceLine(const QString &line, int *outHeaderRows = nullptr, QString *outWidthSpec = nullptr, Qt::Alignment *outAlign = nullptr, bool *outHasAlign = nullptr)
{
	if( outHeaderRows ) *outHeaderRows = 1;
	if( outWidthSpec ) outWidthSpec->clear();
	if( outAlign ) *outAlign = Qt::AlignLeft;
	if( outHasAlign ) *outHasAlign = false;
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
	Qt::Alignment tblAlign = Qt::AlignLeft;
	bool hasAlign = false;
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
			} else if( key == QStringLiteral("align") ) {
				const QString av = val.trimmed().toLower();
				if( av == QStringLiteral("center") ) { tblAlign = Qt::AlignHCenter; hasAlign = true; }
				else if( av == QStringLiteral("right") ) { tblAlign = Qt::AlignRight; hasAlign = true; }
				else if( av == QStringLiteral("left") ) { tblAlign = Qt::AlignLeft; hasAlign = true; }
			}
		} else {
			if( key == QStringLiteral("center") ) { tblAlign = Qt::AlignHCenter; hasAlign = true; }
			else if( key == QStringLiteral("right") ) { tblAlign = Qt::AlignRight; hasAlign = true; }
			else if( key == QStringLiteral("left") ) { tblAlign = Qt::AlignLeft; hasAlign = true; }
		}
	}
	if( outHeaderRows ) *outHeaderRows = headerRows;
	if( outWidthSpec ) *outWidthSpec = widthSpec;
	if( outAlign ) *outAlign = tblAlign;
	if( outHasAlign ) *outHasAlign = hasAlign;
	return true;
}

bool parseCsvRowLine(const QString &line, bool &inQuotes, QStringList &curFields, QString &curField,
                     int lineSrcStart = -1, QVector<int> *outFieldSrcStarts = nullptr, int *curFieldStart = nullptr)
{
	if( !inQuotes ) {
		curFields.clear();
		curField.clear();
		if( outFieldSrcStarts ) outFieldSrcStarts->clear();
		if( curFieldStart ) *curFieldStart = (lineSrcStart >= 0) ? lineSrcStart : -1;
	}
	int localStart = curFieldStart ? *curFieldStart : ((lineSrcStart >= 0) ? lineSrcStart : -1);
	auto finishField = [&]() {
		const QString trimmed = curField.trimmed();
		int srcPos = localStart;
		if( srcPos >= 0 ) {
			qsizetype leadWs = 0;
			while( leadWs < curField.size() && curField[leadWs].isSpace() ) ++leadWs;
			srcPos += static_cast<int>(leadWs);
		}
		curFields.append(trimmed);
		if( outFieldSrcStarts ) outFieldSrcStarts->append(srcPos);
		curField.clear();
	};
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
				localStart = (lineSrcStart >= 0) ? (lineSrcStart + static_cast<int>(i + 1)) : -1;
			} else if( ch == QChar(',') ) {
				finishField();
				localStart = (lineSrcStart >= 0) ? (lineSrcStart + static_cast<int>(i + 1)) : -1;
			} else {
				curField.append(ch);
			}
		}
	}
	if( curFieldStart ) *curFieldStart = localStart;
	if( inQuotes ) {
		curField.append(QChar('\n'));
		return false;
	}
	finishField();
	return true;
}

bool parseGfmRow(const QString &line, QStringList &outCells, int lineSrcStart = -1, QVector<int> *outCellSrcStarts = nullptr)
{
	outCells.clear();
	if( outCellSrcStarts ) outCellSrcStarts->clear();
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
	qsizetype cellRawStart = start;
	auto flushCell = [&]() {
		qsizetype ws = 0;
		while( ws < cell.size() && cell[ws].isSpace() ) ++ws;
		outCells.append(cell.trimmed());
		if( outCellSrcStarts ) {
			const int sp = (lineSrcStart >= 0) ? (lineSrcStart + static_cast<int>(cellRawStart + ws)) : -1;
			outCellSrcStarts->append(sp);
		}
		cell.clear();
	};
	for( qsizetype i = start; i < end; ++i ) {
		if( line[i] == QChar('\\') && i + 1 < end && line[i + 1] == QChar('|') ) {
			cell.append(QChar('|'));
			++i;
		} else if( line[i] == QChar('|') ) {
			flushCell();
			cellRawStart = i + 1;
		} else {
			cell.append(line[i]);
		}
	}
	flushCell();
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

bool parseFigureCaption(const QString &line, QString &outText)
{
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') ) ++i;
	const QStringView rest = QStringView(line).mid(i);
	if( !rest.startsWith(u"Figure:", Qt::CaseInsensitive) )
		return false;
	outText = rest.mid(7).trimmed().toString();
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
	bool hasBottomFooter,
	qreal dpr,
	const QColor &defaultFg,
	ProtoFootnoteCollector *fnCollector = nullptr,
	const QList<QVector<int>> *cellSrcStarts = nullptr,
	RichTableStyle tableStyle = RichTableStyle::Grid,
	Qt::Alignment tableAlign = Qt::AlignLeft)
{
	RichBlock blk;
	blk.srcStartLine = srcStartLine;
	blk.srcEndLine = srcEndLine;
	blk.blockStyle.alignment = tableAlign;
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
	tbl->style = tableStyle;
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
				if( tableStyle == RichTableStyle::Grid )
					cell.background = headerBg;
				cell.baseCharStyle.bold = true;
				cell.alignment = (c < aligns.size()) ? aligns[c] : Qt::AlignCenter;
			} else {
				if( tableStyle == RichTableStyle::Grid )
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
			const bool hasNewlineInCell = rawText.contains(QChar('\n'));
			const int cellSrcPos = (cellSrcStarts && r >= 0 && r < cellSrcStarts->size() && c >= 0 && c < (*cellSrcStarts)[r].size())
				? (*cellSrcStarts)[r][c]
				: -1;
			cell.srcStartPos = cellSrcPos;
			if( hasNewlineInCell )
				rawText.replace(QChar('\n'), QStringLiteral(":br:"));
			parseInlineFormatted(rawText, cell.baseCharStyle, false, cell.displayText, cell.spans, basePt, cssRules, 0, &cell.inlineObjects, dpr, defaultFg, &cell.footnoteRefs, fnCollector, nullptr, hasNewlineInCell ? -1 : cellSrcPos, hasNewlineInCell ? nullptr : &cell.syncSpans);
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
	int lineSrcStart = -1;
};
struct ProtoBoxNode {
	int indent = 0;
	int contentBaseIndent = -1;
	ProtoBoxOptions opt;
	QString title;
	int srcLine = -1;
	int titleSrcPos = -1;
	QVector<ProtoBoxChild> children;
};

RichBlock parseBoxInnerLine(
	const QString &line,
	int srcLine,
	int lineSrcStart,
	qreal basePt,
	const QColor &inheritedColor,
	Qt::Alignment defaultAlign,
	const QUrl &baseUrl,
	const QVector<ProtoCssRule> *cssRules,
	int (&orderedNums)[8],
	int &activeListIndent,
	qreal &activeListLeftMargin,
	qreal dpr,
	const QColor &defaultFg)
{
	constexpr qreal kListIndentStep = 20.0;
	auto resetOrdered = [&]() {
		for( int &n : orderedNums ) n = 0;
	};
	auto srcPosForTail = [&](const QString &tail) -> int {
		return (lineSrcStart >= 0) ? (lineSrcStart + static_cast<int>(line.size() - tail.size())) : -1;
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
		parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, cssRules, 0, &blk.inlineObjects, dpr, defaultFg, nullptr, nullptr, nullptr, srcPosForTail(parsedText), &blk.syncSpans, &blk.rubySpans);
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
		parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, cssRules, 0, &blk.inlineObjects, dpr, defaultFg, nullptr, nullptr, nullptr, srcPosForTail(parsedText), &blk.syncSpans, &blk.rubySpans);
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
		parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, cssRules, 0, &blk.inlineObjects, dpr, defaultFg, nullptr, nullptr, nullptr, srcPosForTail(parsedText), &blk.syncSpans, &blk.rubySpans);
		return blk;
	}

	QString imgAlt, imgSrc, imgWSpec, imgHSpec, imgTrimSpec;
	if( parseStandaloneImageLine(line, imgAlt, imgSrc, imgWSpec, imgHSpec, &imgTrimSpec) ) {
		activeListIndent = -1;
		blk.blockStyle.alignment = defaultAlign;
		blk.blockStyle.topMargin = 2.0;
		blk.blockStyle.bottomMargin = 4.0;
		const QString localPath = resolvePreviewImagePath(imgSrc, baseUrl);
		QImage img = applyImageTrim(loadCachedImage(localPath), imgTrimSpec);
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
		qsizetype leadWs = 0;
		while( leadWs < line.size() && (line[leadWs] == QChar(' ') || line[leadWs] == QChar('\t')) ) ++leadWs;
		const int trimSrcPos = (lineSrcStart >= 0) ? (lineSrcStart + static_cast<int>(leadWs)) : -1;
		parseInlineFormatted(trimmed, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, cssRules, 0, &blk.inlineObjects, dpr, defaultFg, nullptr, nullptr, nullptr, trimSrcPos, &blk.syncSpans, &blk.rubySpans);
		return blk;
	} else {
		activeListIndent = -1;
		blk.blockStyle.alignment = defaultAlign;
	}
	parseInlineFormatted(line, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, cssRules, 0, &blk.inlineObjects, dpr, defaultFg, nullptr, nullptr, nullptr, lineSrcStart, &blk.syncSpans, &blk.rubySpans);
	return blk;
}

RichBlock buildRichBoxBlock(
	const ProtoBoxNode &node,
	qreal basePt,
	const QColor &inheritedColor,
	const QUrl &baseUrl,
	const QVector<ProtoCssRule> *cssRules,
	int (&orderedNums)[8],
	int depth,
	qreal dpr,
	const QColor &defaultFg)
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
			node.title, node.srcLine, node.titleSrcPos, basePt, activeColor, node.opt.align, baseUrl, cssRules,
			orderedNums, localListIndent, localListLeftM, dpr, defaultFg));
	}

	const int stripBase = (node.contentBaseIndent >= 0) ? node.contentBaseIndent : (node.indent + 2);
	auto childInnerSrcPos = [&](const ProtoBoxChild &ch, const QString &innerLine) -> int {
		if( ch.lineSrcStart < 0 )
			return -1;
		return ch.lineSrcStart + static_cast<int>(ch.rawLine.size() - innerLine.size());
	};
	if( node.opt.horizontal && !node.children.isEmpty() ) {
		for( const ProtoBoxChild &ch : node.children ) {
			if( ch.isBox && ch.box ) {
				std::vector<RichBlock> col;
				col.push_back(buildRichBoxBlock(*ch.box, basePt, activeColor, baseUrl, cssRules, orderedNums, depth + 1, dpr, defaultFg));
				box->children.push_back(std::move(col));
			} else if( ch.rawLine.trimmed().isEmpty() ) {
				continue;
			} else {
				if( box->children.empty() || (!box->children.back().empty() && box->children.back().front().box != nullptr) )
					box->children.emplace_back();
				const QString innerLine = stripBoxIndent(ch.rawLine, stripBase);
				box->children.back().push_back(parseBoxInnerLine(
					innerLine, ch.srcLine, childInnerSrcPos(ch, innerLine), basePt, activeColor, node.opt.align, baseUrl, cssRules,
					orderedNums, localListIndent, localListLeftM, dpr, defaultFg));
			}
		}
	} else {
		for( const ProtoBoxChild &ch : node.children ) {
			if( ch.isBox && ch.box ) {
				std::vector<RichBlock> item;
				item.push_back(buildRichBoxBlock(*ch.box, basePt, activeColor, baseUrl, cssRules, orderedNums, depth + 1, dpr, defaultFg));
				box->children.push_back(std::move(item));
			} else {
				const QString innerLine = ch.rawLine.trimmed().isEmpty() ? QString() : stripBoxIndent(ch.rawLine, stripBase);
				std::vector<RichBlock> item;
				item.push_back(parseBoxInnerLine(
					innerLine, ch.srcLine, childInnerSrcPos(ch, innerLine), basePt, activeColor, node.opt.align, baseUrl, cssRules,
					orderedNums, localListIndent, localListLeftM, dpr, defaultFg));
				box->children.push_back(std::move(item));
			}
		}
	}

	blk.box = std::move(box);
	return blk;
}
} // namespace

MarkdownPreview::HeadingStyle MarkdownPreview::HeadingStyle::defaults()
{
	HeadingStyle s;
	s.h1Center = true;
	s.h1ScalePct = 200;
	s.h1TopMarginPx = 24;
	s.h1BottomMarginPx = 16;
	s.levels[0] = { 150, 32, QColor(0x3B, 0x82, 0xF6), QColor(0x60, 0xA5, 0xFA), 20, 8, true  };
	s.levels[1] = { 130,  8, QColor(0x3B, 0x82, 0xF6), QColor(0x60, 0xA5, 0xFA), 16, 6, false };
	s.levels[2] = { 115,  0, QColor(0x3B, 0x82, 0xF6), QColor(0x60, 0xA5, 0xFA), 12, 4, false };
	s.levels[3] = { 105,  0, QColor(0x3B, 0x82, 0xF6), QColor(0x60, 0xA5, 0xFA),  8, 4, false };
	s.levels[4] = { 100,  0, QColor(0x3B, 0x82, 0xF6), QColor(0x60, 0xA5, 0xFA),  6, 2, false };
	return s;
}

MarkdownPreview::MarkdownPreview(QWidget *parent)
	: RichTextEdit(parent)
{
}

MarkdownPreview::~MarkdownPreview() = default;

void MarkdownPreview::setMarkdown(const QString &markdown)
{
	const QSignalBlocker sbV(verticalScrollBar());
	const QSignalBlocker sbH(horizontalScrollBar());
	QString normalized = markdown;
	normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	normalized.replace(QChar('\r'), QChar('\n'));
	m_lastMarkdown = normalized;
	m_lastMarkdownDirty = false;
	m_hasCssRules = false;
	m_hasDivBlocks = false;
	m_hasToc = false;
	m_hasFootnotes = false;
	m_hasHeadingAutoNum = false;
	m_hasHtmlComments = false;
	m_hasLayoutDirectives = false;
	m_hasAozoraBlocks = false;

	const qreal defaultBasePt = (font().pointSizeF() > 0.0) ? font().pointSizeF() : 10.0;
	qreal basePt = defaultBasePt;
	const qreal dpr = qBound(2.0, devicePixelRatioF() * 2.0, 4.0);
	const QColor defaultFg = palette().color(QPalette::Text);
	const QStringList lines = normalized.split(QChar('\n'));
	m_srcLines = lines;
	m_srcLineStarts.clear();
	m_srcLineStarts.reserve(lines.size());
	{
		int acc = 0;
		for( qsizetype i = 0; i < lines.size(); ++i ) {
			m_srcLineStarts.append(acc);
			acc += static_cast<int>(lines[i].size()) + 1;
		}
		m_srcTotalChars = static_cast<int>(normalized.size());
	}
	std::vector<RichBlock> blocks;
	blocks.reserve(static_cast<size_t>(lines.size()));

	bool inCodeBlock = false;
	bool inHtmlComment = false;
	bool inStyleBlock = false;
	bool styleIsFence = false;
	int activeColumnsOverride = 0;
	int docPageLayoutOverride = -1;
	int activeJustifyOverride = -1;
	qreal activeFontSizePt = 0.0;
	int activeLineSpacingOverride = -1;
	RichTableStyle activeTableStyle = RichTableStyle::Grid;
	Qt::Alignment activeTableAlign = Qt::AlignLeft;
	int activeLangOverride = -1;	//	-1=既定(UI言語), 0=en, 1=jp
	QString styleBuf;
	QVector<ProtoCssRule> cssRules;
	QVector<ProtoDivStyle> divStack;
	QVector<ProtoCssAncestor> divAncestors;
	ProtoFootnoteCollector fnCollector;
	int headingNumBase = 0;
	int headingNums[6] = {0, 0, 0, 0, 0, 0};
	int orderedNums[8] = {0, 0, 0, 0, 0, 0, 0, 0};
	int activeListIndent = -1;
	qreal activeListLeftMargin = 0.0;
	bool pendingTableCaption = false;
	bool pendingFigureCaption = false;
	const bool isJapaneseUi = []() {
		const int lang = QSettings().value(QStringLiteral("language"), 0).toInt();
		return (lang == 2) || (lang == 0 && QLocale::system().language() == QLocale::Japanese);
	}();
	auto isJapaneseActive = [&]() -> bool {
		return (activeLangOverride < 0) ? isJapaneseUi : (activeLangOverride != 0);
	};
	int tableAutoNum = 0;
	int figureAutoNum = 0;
	int eqAutoNum = 0;
	auto nextTableCaptionPrefix = [&](const QString &capText) -> QString {
		++tableAutoNum;
		static const QRegularExpression kAlreadyNumberedTbl(
			QStringLiteral(R"(^\s*(?:表|Table)\s*[0-9０-９])"),
			QRegularExpression::CaseInsensitiveOption);
		if( kAlreadyNumberedTbl.match(capText).hasMatch() )
			return QString();
		return isJapaneseActive()
			? QStringLiteral("表%1. ").arg(tableAutoNum)
			: QStringLiteral("Table %1. ").arg(tableAutoNum);
	};
	auto nextFigureCaptionPrefix = [&](const QString &capText) -> QString {
		++figureAutoNum;
		static const QRegularExpression kAlreadyNumberedFig(
			QStringLiteral(R"(^\s*(?:図|Figure|Fig\.?)\s*[0-9０-９])"),
			QRegularExpression::CaseInsensitiveOption);
		if( kAlreadyNumberedFig.match(capText).hasMatch() )
			return QString();
		return isJapaneseActive()
			? QStringLiteral("図%1. ").arg(figureAutoNum)
			: QStringLiteral("Figure %1. ").arg(figureAutoNum);
	};
	auto isFigureStartLine = [](const QString &l) -> bool {
		if( isSvgFenceLine(l) || isBase64ImageFenceLine(l) || isKeisenFence(l) )
			return true;
		QString a, s, w, h;
		if( parseStandaloneImageLine(l, a, s, w, h) )
			return true;
		int bi = 0;
		ProtoBoxOptions bo;
		QString bt;
		return parseProtoBoxLine(l, bi, bo, bt);
	};
	auto makeFigureCaptionBlock = [&](int srcLn, const QString &rawL, const QString &capText, bool isTop, Qt::Alignment align, bool autoNumber = true) -> RichBlock {
		RichBlock capBlk;
		capBlk.srcStartLine = srcLn;
		capBlk.srcEndLine = srcLn;
		capBlk.blockStyle.alignment = align;
		capBlk.blockStyle.topMargin = isTop ? 6.0 : 2.0;
		capBlk.blockStyle.bottomMargin = isTop ? 2.0 : 6.0;
		capBlk.blockStyle.keepWithNext = isTop;
		capBlk.baseCharStyle.bold = true;
		capBlk.baseCharStyle.fontPointSize = qMax(7.5, basePt * 0.92);
		applyDivStackToBlock(capBlk, divStack);
		const QString cleanCap = extractCaptionLabel(capText);
		if( autoNumber ) {
			const QString figPrefix = nextFigureCaptionPrefix(cleanCap);
			if( !figPrefix.isEmpty() )
				capBlk.displayText.append(figPrefix);
		}
		int srcOff = -1;
		if( srcLn >= 0 && srcLn < m_srcLineStarts.size() && rawL == lines[srcLn] ) {
			const qsizetype capIdx = rawL.indexOf(cleanCap);
			if( capIdx >= 0 )
				srcOff = m_srcLineStarts[srcLn] + static_cast<int>(capIdx);
		}
		parseInlineFormatted(cleanCap, capBlk.baseCharStyle, false, capBlk.displayText, capBlk.spans,
		                     capBlk.baseCharStyle.fontPointSize, &cssRules, 0, &capBlk.inlineObjects,
		                     dpr, defaultFg, &capBlk.footnoteRefs, &fnCollector,
		                     divAncestors.isEmpty() ? nullptr : &divAncestors, srcOff, &capBlk.syncSpans);
		return capBlk;
	};
	auto makeTableFooterBlock = [&](int srcLn, const QString &rawL, const QString &footText, bool hasTopCap) -> RichBlock {
		RichBlock fBlk;
		fBlk.srcStartLine = srcLn;
		fBlk.srcEndLine = srcLn;
		fBlk.blockStyle.topMargin = 2.0;
		fBlk.blockStyle.bottomMargin = 6.0;
		const QString cleanFoot = extractCaptionLabel(footText);
		if( !hasTopCap ) {
			fBlk.baseCharStyle.bold = true;
			fBlk.baseCharStyle.fontPointSize = qMax(7.5, basePt * 0.92);
			const QString tblPrefix = nextTableCaptionPrefix(cleanFoot);
			if( !tblPrefix.isEmpty() )
				fBlk.displayText.append(tblPrefix);
		} else {
			fBlk.baseCharStyle.fontPointSize = qMax(7.5, basePt * 0.88);
			fBlk.baseCharStyle.foreground = QColor(0x70, 0x70, 0x70);
		}
		int fSrcOff = -1;
		if( srcLn >= 0 && srcLn < m_srcLineStarts.size() && rawL == lines[srcLn] ) {
			const qsizetype fIdx = rawL.indexOf(cleanFoot);
			if( fIdx >= 0 )
				fSrcOff = m_srcLineStarts[srcLn] + static_cast<int>(fIdx);
		}
		parseInlineFormatted(cleanFoot, fBlk.baseCharStyle, false, fBlk.displayText, fBlk.spans,
		                     fBlk.baseCharStyle.fontPointSize, &cssRules, 0, &fBlk.inlineObjects,
		                     dpr, defaultFg, &fBlk.footnoteRefs, &fnCollector,
		                     divAncestors.isEmpty() ? nullptr : &divAncestors, fSrcOff, &fBlk.syncSpans, &fBlk.rubySpans);
		return fBlk;
	};
	//	相互参照ラベル（{#tbl:name} / {#fig:name} / {#ref:name}）を事前収集（前方参照対応）
	QHash<QString, QString> refLabels;
	{
		bool preInStyle = false;
		bool preStyleFence = false;
		bool preInHtmlCmt = false;
		int preTblNum = 0;
		int preFigNum = 0;
		int preRefNum = 0;
		int preEqNum = 0;
		int preLangOverride = -1;
		auto isPreJapanese = [&]() -> bool {
			return (preLangOverride < 0) ? isJapaneseUi : (preLangOverride != 0);
		};
		bool prePendingTblCap = false;
		bool prePendingFigCap = false;
		auto scanRefDefsInLine = [&](const QString &srcLine) {
			const qsizetype slen = srcLine.size();
			for( qsizetype p = 0; p < slen; ++p ) {
				const QChar c = srcLine[p];
				if( c == QChar('\\') && p + 1 < slen ) {
					++p;
					continue;
				}
				if( c == QChar('`') ) {
					qsizetype ticks = 0;
					while( p + ticks < slen && srcLine[p + ticks] == QChar('`') )
						++ticks;
					qsizetype closeTick = -1;
					for( qsizetype q = p + ticks; q < slen; ) {
						if( srcLine[q] == QChar('`') ) {
							qsizetype run = 0;
							while( q + run < slen && srcLine[q + run] == QChar('`') )
								++run;
							if( run == ticks ) { closeTick = q; break; }
							q += run;
						} else {
							++q;
						}
					}
					if( closeTick >= 0 )
						p = closeTick + ticks - 1;
					else
						p += ticks - 1;
					continue;
				}
				if( c == QChar('{') && p + 6 < slen && srcLine[p + 1] == QChar('#') ) {
					qsizetype closeB = -1;
					for( qsizetype q = p + 2; q < slen; ++q ) {
						if( srcLine[q] == QChar('}') ) { closeB = q; break; }
						if( srcLine[q].isSpace() || srcLine[q] == QChar('{') ) break;
					}
					if( closeB > p + 6 ) {
						const QString key = srcLine.mid(p + 2, closeB - (p + 2)).toLower();
						if( key.startsWith(QStringLiteral("ref:")) && key.size() > 4 ) {
							if( !refLabels.contains(key) ) {
								++preRefNum;
								refLabels.insert(key, QStringLiteral("[%1]").arg(preRefNum));
							}
							p = closeB;
						}
					}
				}
			}
		};
		auto regTblLabel = [&](const QString &cap) {
			++preTblNum;
			QString key;
			extractCaptionLabel(cap, &key);
			if( !key.isEmpty() ) {
				refLabels.insert(key, isPreJapanese()
					? QStringLiteral("表%1").arg(preTblNum)
					: QStringLiteral("Table %1").arg(preTblNum));
			}
		};
		auto regFigLabel = [&](const QString &cap) {
			++preFigNum;
			QString key;
			extractCaptionLabel(cap, &key);
			if( !key.isEmpty() ) {
				refLabels.insert(key, isPreJapanese()
					? QStringLiteral("図%1").arg(preFigNum)
					: QStringLiteral("Figure %1").arg(preFigNum));
			}
		};
		for( qsizetype pln = 0; pln < lines.size(); ++pln ) {
			const QString &rawL = lines[pln];
			if( preInStyle ) {
				if( preStyleFence ) {
					if( isStyleFenceClose(rawL) ) { preInStyle = false; preStyleFence = false; }
				} else if( rawL.contains(QStringLiteral("</style>"), Qt::CaseInsensitive) ) {
					preInStyle = false;
				}
				continue;
			}
			bool cmtOnly = false;
			const QString pl = stripHtmlComments(rawL, preInHtmlCmt, cmtOnly);
			if( cmtOnly ) continue;
			{
				int dummyCols = 0, dummyPl = -1;
				if( parseColonLayoutDirective(pl, dummyCols, dummyPl, nullptr, nullptr, nullptr, nullptr, nullptr, &preLangOverride) )
					continue;
			}
			if( isStyleFenceOpen(pl) ) { preInStyle = true; preStyleFence = true; continue; }
			const QString pts = pl.trimmed();
			if( pts.startsWith(QStringLiteral("<style"), Qt::CaseInsensitive)
				&& pts.size() >= 7 && (pts[6] == QChar('>') || pts[6].isSpace()) ) {
				if( !pts.contains(QStringLiteral("</style>"), Qt::CaseInsensitive) ) {
					preInStyle = true;
					preStyleFence = false;
				}
				continue;
			}
			if( isAbstractFenceOpen(pl) ) {
				while( ++pln < lines.size() && !isStyleFenceClose(lines[pln]) ) {}
				continue;
			}
			QString figCap;
			if( parseFigureCaption(pl, figCap) ) {
				regFigLabel(figCap);
				prePendingFigCap = (pln + 1 < lines.size()) && isFigureStartLine(lines[pln + 1]);
				continue;
			}
			QString tblCap;
			if( pln + 1 < lines.size() && parseTableCaption(pl, tblCap)
				&& (isCsvFenceLine(lines[pln + 1]) || findGfmSepLine(lines, static_cast<int>(pln + 1)) > static_cast<int>(pln + 1)) )
			{
				regTblLabel(tblCap);
				prePendingTblCap = true;
				continue;
			}
			if( isCsvFenceLine(pl) ) {
				QChar fCh; int fLen = 0;
				parseCodeFenceOpen(pl, fCh, fLen);
				while( ++pln < lines.size() && !isMatchingCodeFenceClose(lines[pln], fCh, fLen) ) {}
				const bool hadTop = prePendingTblCap;
				prePendingTblCap = false;
				QString footCap;
				if( pln + 1 < lines.size() && parseTableCaption(lines[pln + 1], footCap) ) {
					++pln;
					if( !hadTop )
						regTblLabel(footCap);
				}
				continue;
			}
			if( isSvgFenceLine(pl) || isBase64ImageFenceLine(pl) || isKeisenFence(pl) ) {
				QChar fCh; int fLen = 0;
				parseCodeFenceOpen(pl, fCh, fLen);
				while( ++pln < lines.size() && !isMatchingCodeFenceClose(lines[pln], fCh, fLen) ) {}
				const bool hadTop = prePendingFigCap;
				prePendingFigCap = false;
				QString botFig;
				if( pln + 1 < lines.size() && parseFigureCaption(lines[pln + 1], botFig) ) {
					++pln;
					if( !hadTop )
						regFigLabel(botFig);
				}
				continue;
			}
			{
				QChar fCh; int fLen = 0;
				if( parseCodeFenceOpen(pl, fCh, fLen) ) {
					while( ++pln < lines.size() && !isMatchingCodeFenceClose(lines[pln], fCh, fLen) ) {}
					continue;
				}
			}
			{
				QString preFirstMath, preEqLabel;
				bool preSingleMath = false;
				if( isMathFenceStartLine(pl, &preFirstMath, &preSingleMath, &preEqLabel) ) {
					if( !preSingleMath ) {
						while( ++pln < lines.size() ) {
							QString preBefore, preEndLbl;
							if( isMathFenceEndLine(lines[pln], &preBefore, &preEndLbl) ) {
								if( preEqLabel.isEmpty() && !preEndLbl.isEmpty() )
									preEqLabel = preEndLbl;
								if( preEqLabel.isEmpty() && !preBefore.isEmpty() )
									extractEquationLabel(preBefore, &preEqLabel);
								break;
							}
							if( preEqLabel.isEmpty() )
								extractEquationLabel(lines[pln], &preEqLabel);
						}
					}
					if( !preEqLabel.isEmpty() ) {
						++preEqNum;
						refLabels.insert(preEqLabel, isPreJapanese()
							? QStringLiteral("式(%1)").arg(preEqNum)
							: QStringLiteral("Eq. (%1)").arg(preEqNum));
					}
					continue;
				}
			}
			if( pln + 1 < lines.size() ) {
				const int sepLn = findGfmSepLine(lines, static_cast<int>(pln));
				if( sepLn > static_cast<int>(pln) ) {
					pln = sepLn;
					bool tc = false;
					while( pln + 1 < lines.size() ) {
						bool tco = false;
						const QString cl = stripHtmlComments(lines[pln + 1], tc, tco);
						if( tco ) { ++pln; continue; }
						QStringList dummyC;
						if( !parseGfmRow(cl, dummyC) ) break;
						++pln;
					}
					const bool hadTop = prePendingTblCap;
					prePendingTblCap = false;
					QString footCap;
					if( pln + 1 < lines.size() && parseTableCaption(lines[pln + 1], footCap) ) {
						++pln;
						if( !hadTop )
							regTblLabel(footCap);
					}
					continue;
				}
			}
			QString ia, is, iw, ih;
			if( parseStandaloneImageLine(pl, ia, is, iw, ih) ) {
				const bool hadTop = prePendingFigCap;
				prePendingFigCap = false;
				QString botFig;
				if( pln + 1 < lines.size() && parseFigureCaption(lines[pln + 1], botFig) ) {
					++pln;
					if( !hadTop )
						regFigLabel(botFig);
				}
				continue;
			}
			prePendingTblCap = false;
			prePendingFigCap = false;
			scanRefDefsInLine(pl);
		}
	}
	ScopedRefLabels refLabelsGuard(&refLabels);
	auto resetOrderedNums = [&]() {
		for( int &n : orderedNums ) n = 0;
	};
	constexpr qreal kListIndentStep = 20.0;
	const qreal aozoraEmPx = qMax(8.0, QFontMetricsF(font()).horizontalAdvance(QChar(0x3000)));
	QVector<int> aozoraIndentStack;
	QVector<int> aozoraRightAlignStack;
	int aozoraCenterAlignDepth = 0;
	int aozoraBoldDepth = 0;
	int aozoraItalicDepth = 0;
	int activeAozoraHeadingLevel = 0;

	for( qsizetype ln = 0; ln < lines.size(); ++ln ) {
		const QString &rawLine = lines[ln];
		if( inStyleBlock ) {
			if( styleIsFence ) {
				if( isStyleFenceClose(rawLine) ) {
					parseProtoCssRules(styleBuf, cssRules);
					styleBuf.clear();
					inStyleBlock = false;
					styleIsFence = false;
				} else {
					styleBuf.append(rawLine);
					styleBuf.append(QChar('\n'));
				}
			} else {
				const qsizetype closeIdx = rawLine.indexOf(QStringLiteral("</style>"), 0, Qt::CaseInsensitive);
				if( closeIdx >= 0 ) {
					styleBuf.append(rawLine.left(closeIdx));
					parseProtoCssRules(styleBuf, cssRules);
					styleBuf.clear();
					inStyleBlock = false;
				} else {
					styleBuf.append(rawLine);
					styleBuf.append(QChar('\n'));
				}
			}
			continue;
		}
		if( !inCodeBlock && !inHtmlComment )
			parseHtmlCommentDirectives(rawLine, activeColumnsOverride, docPageLayoutOverride);
		bool commentOnly = false;
		QString line = stripHtmlComments(rawLine, inHtmlComment, commentOnly);
		if( commentOnly )
			continue;
		if( !inCodeBlock && parseColonLayoutDirective(line, activeColumnsOverride, docPageLayoutOverride, &activeJustifyOverride, &activeFontSizePt, &activeLineSpacingOverride, &activeTableStyle, &activeTableAlign, &activeLangOverride) ) {
			m_hasLayoutDirectives = true;
			basePt = (activeFontSizePt > 0.0) ? activeFontSizePt : defaultBasePt;
			activeListIndent = -1;
			continue;
		}
		if( !inCodeBlock && parseAozoraIndentBlockDirective(line, aozoraIndentStack) ) {
			m_hasAozoraBlocks = true;
			activeListIndent = -1;
			continue;
		}
		if( !inCodeBlock && parseAozoraBottomAlignBlockDirective(line, aozoraRightAlignStack) ) {
			m_hasAozoraBlocks = true;
			activeListIndent = -1;
			continue;
		}
		if( !inCodeBlock && parseAozoraCenterAlignBlockDirective(line, aozoraCenterAlignDepth) ) {
			m_hasAozoraBlocks = true;
			activeListIndent = -1;
			continue;
		}
		if( !inCodeBlock && parseAozoraFontStyleBlockDirective(line, aozoraBoldDepth, aozoraItalicDepth) ) {
			m_hasAozoraBlocks = true;
			activeListIndent = -1;
			continue;
		}
		if( !inCodeBlock ) {
			bool forcePage = false;
			if( parseAozoraPageBreakDirective(line, forcePage) ) {
				m_hasAozoraBlocks = true;
				activeListIndent = -1;
				RichBlock blk;
				blk.srcStartLine = static_cast<int>(ln);
				blk.srcEndLine = static_cast<int>(ln);
				blk.blockStyle.horizontalRule = true;
				blk.blockStyle.forcePageBreak = forcePage;
				blk.blockStyle.topMargin = 8.0;
				blk.blockStyle.bottomMargin = 8.0;
				blocks.push_back(std::move(blk));
				continue;
			}
		}
		if( !inCodeBlock && parseAozoraHeadingBlockDirective(line, activeAozoraHeadingLevel) ) {
			m_hasAozoraBlocks = true;
			activeListIndent = -1;
			continue;
		}
		int lineAozoraIndent = 0;
		int lineAozoraSrcSkip = 0;
		bool lineAozoraRightAlign = false;
		int lineAozoraRightChars = 0;
		bool lineAozoraCenterAlign = false;
		if( !inCodeBlock ) {
			QString strippedAozora;
			if( parseAozoraIndentPrefix(line, lineAozoraIndent, strippedAozora, lineAozoraSrcSkip) )
				line = strippedAozora;
			int rightSkip = 0;
			int centerSkip = 0;
			if( parseAozoraBottomAlignPrefix(line, lineAozoraRightChars, strippedAozora, rightSkip) ) {
				lineAozoraRightAlign = true;
				lineAozoraSrcSkip += rightSkip;
				line = strippedAozora;
			} else if( parseAozoraBottomAlignSuffix(line, lineAozoraRightChars, strippedAozora) ) {
				lineAozoraRightAlign = true;
				line = strippedAozora;
			} else if( parseAozoraCenterAlignPrefix(line, strippedAozora, centerSkip) ) {
				lineAozoraCenterAlign = true;
				lineAozoraSrcSkip += centerSkip;
				line = strippedAozora;
			} else if( parseAozoraCenterAlignSuffix(line, strippedAozora) ) {
				lineAozoraCenterAlign = true;
				line = strippedAozora;
			}
		}
		const int totalAozoraIndent = (aozoraIndentStack.isEmpty() ? 0 : aozoraIndentStack.back()) + lineAozoraIndent;
		const qreal scaledAozoraEm = aozoraEmPx * (basePt / defaultBasePt);
		const qreal aozoraIndentPx = totalAozoraIndent * scaledAozoraEm;
		const bool aozoraRightAlign = lineAozoraRightAlign || !aozoraRightAlignStack.isEmpty();
		const int totalAozoraRightChars = (aozoraRightAlignStack.isEmpty() ? 0 : aozoraRightAlignStack.back()) + lineAozoraRightChars;
		const qreal aozoraRightMarginPx = totalAozoraRightChars * scaledAozoraEm;
		const bool aozoraCenterAlign = lineAozoraCenterAlign || (aozoraCenterAlignDepth > 0);
		const bool aozoraBold = (aozoraBoldDepth > 0);
		const bool aozoraItalic = (aozoraItalicDepth > 0);
		const size_t blocksBeforeLine = blocks.size();
		struct ColOverrideGuard {
			std::vector<RichBlock> &blks;
			size_t startIdx;
			int colOverride;
			qreal aozoraIndentPx;
			bool aozoraRightAlign;
			qreal aozoraRightMarginPx;
			bool aozoraCenterAlign;
			bool aozoraBold;
			bool aozoraItalic;
			qreal fontSizePt;
			int lineSpacingOverride;
			~ColOverrideGuard() {
				for( size_t bi = startIdx; bi < blks.size(); ++bi ) {
					RichBlock &b = blks[bi];
					if( colOverride > 0 )
						b.blockStyle.columnCountOverride = colOverride;
					if( lineSpacingOverride >= 0 )
						b.blockStyle.lineSpacingPercentOverride = lineSpacingOverride;
					if( fontSizePt > 0.0 ) {
						if( b.baseCharStyle.fontPointSize <= 0.0 )
							b.baseCharStyle.fontPointSize = fontSizePt;
						if( b.table ) {
							for( RichTableCell &cell : b.table->cells ) {
								if( cell.baseCharStyle.fontPointSize <= 0.0 )
									cell.baseCharStyle.fontPointSize = fontSizePt;
							}
						}
					}
					if( b.box && (fontSizePt > 0.0 || lineSpacingOverride >= 0) ) {
						auto applyBoxOverrides = [&](auto &&self, RichBoxData &bx) -> void {
							for( RichBlock &hb : bx.headerBlocks ) {
								if( fontSizePt > 0.0 && hb.baseCharStyle.fontPointSize <= 0.0 )
									hb.baseCharStyle.fontPointSize = fontSizePt;
								if( lineSpacingOverride >= 0 )
									hb.blockStyle.lineSpacingPercentOverride = lineSpacingOverride;
							}
							for( auto &col : bx.children ) {
								for( RichBlock &cb : col ) {
									if( fontSizePt > 0.0 && cb.baseCharStyle.fontPointSize <= 0.0 )
										cb.baseCharStyle.fontPointSize = fontSizePt;
									if( lineSpacingOverride >= 0 )
										cb.blockStyle.lineSpacingPercentOverride = lineSpacingOverride;
									if( cb.box )
										self(self, *cb.box);
								}
							}
						};
						applyBoxOverrides(applyBoxOverrides, *b.box);
					}
					if( aozoraIndentPx > 0.0 )
						b.blockStyle.leftMargin += aozoraIndentPx;
					if( aozoraRightAlign ) {
						b.blockStyle.alignment = Qt::AlignRight;
						if( aozoraRightMarginPx > 0.0 )
							b.blockStyle.rightMargin += aozoraRightMarginPx;
					} else if( aozoraCenterAlign ) {
						b.blockStyle.alignment = Qt::AlignHCenter;
					}
					if( aozoraBold ) {
						b.baseCharStyle.bold = true;
						for( RichInlineSpan &sp : b.spans )
							sp.style.bold = true;
					}
					if( aozoraItalic ) {
						b.baseCharStyle.italic = true;
						for( RichInlineSpan &sp : b.spans )
							sp.style.italic = true;
					}
				}
			}
		} colOverrideGuard{ blocks, blocksBeforeLine, activeColumnsOverride, aozoraIndentPx, aozoraRightAlign, aozoraRightMarginPx, aozoraCenterAlign, aozoraBold, aozoraItalic, activeFontSizePt, activeLineSpacingOverride };
		//	図キャプション（Figure: ...）が直後の図（SVG / Keisen / 画像 / BOX）に先行、または単独配置される場合
		if( !inCodeBlock ) {
			QString figCapText;
			if( parseFigureCaption(line, figCapText) ) {
				activeListIndent = -1;
				const bool nextIsFig = (ln + 1 < lines.size()) && isFigureStartLine(lines[ln + 1]);
				const bool nextIsSvg = (ln + 1 < lines.size()) && isSvgFenceLine(lines[ln + 1]);
				const Qt::Alignment figAlign = nextIsSvg
					? Qt::AlignCenter
					: ((!blocks.empty() && !blocks.back().image.isNull()) ? blocks.back().blockStyle.alignment : Qt::AlignCenter);
				blocks.push_back(makeFigureCaptionBlock(static_cast<int>(ln), line, figCapText, nextIsFig, figAlign));
				pendingFigureCaption = nextIsFig;
				continue;
			}
		}
		//	表キャプション（Table: ...）が直後の表（CSV / GFM）に先行する場合
		if( !inCodeBlock && ln + 1 < lines.size() ) {
			QString capText;
			if( parseTableCaption(line, capText)
				&& (isCsvFenceLine(lines[ln + 1]) || findGfmSepLine(lines, static_cast<int>(ln + 1)) > static_cast<int>(ln + 1)) )
			{
				activeListIndent = -1;
				RichBlock capBlk;
				capBlk.srcStartLine = static_cast<int>(ln);
				capBlk.srcEndLine = static_cast<int>(ln);
				capBlk.blockStyle.topMargin = 6.0;
				capBlk.blockStyle.bottomMargin = 2.0;
				capBlk.blockStyle.keepWithNext = true;
				capBlk.baseCharStyle.bold = true;
				capBlk.baseCharStyle.fontPointSize = qMax(7.5, basePt * 0.92);
				const QString cleanCap = extractCaptionLabel(capText);
				const QString tblPrefix = nextTableCaptionPrefix(cleanCap);
				if( !tblPrefix.isEmpty() )
					capBlk.displayText.append(tblPrefix);
				int capSrcOff = -1;
				if( line == lines[ln] ) {
					const qsizetype capIdx = line.indexOf(cleanCap);
					if( capIdx >= 0 )
						capSrcOff = m_srcLineStarts[ln] + static_cast<int>(capIdx);
				}
				parseInlineFormatted(cleanCap, capBlk.baseCharStyle, false, capBlk.displayText, capBlk.spans, capBlk.baseCharStyle.fontPointSize, &cssRules, 0, &capBlk.inlineObjects, dpr, defaultFg, &capBlk.footnoteRefs, &fnCollector, divAncestors.isEmpty() ? nullptr : &divAncestors, capSrcOff, &capBlk.syncSpans);
				blocks.push_back(std::move(capBlk));
				pendingTableCaption = true;
				continue;
			}
		}
		//	CSV フェンス表（```csv / ```csv{header=N width=... align=center}）
		int csvHeaderRows = 1;
		QString csvWidthSpec;
		Qt::Alignment csvAlign = Qt::AlignLeft;
		bool csvHasAlign = false;
		if( !inCodeBlock && isCsvFenceLine(line, &csvHeaderRows, &csvWidthSpec, &csvAlign, &csvHasAlign) ) {
			activeListIndent = -1;
			const int startLn = static_cast<int>(ln);
			QList<QStringList> rows;
			QList<QVector<int>> rowCellStarts;
			bool inQuotes = false;
			bool csvInComment = false;
			QStringList curFields;
			QVector<int> curFieldStarts;
			QString curField;
			int curFieldStart = -1;
			QChar csvFenceCh; int csvFenceLen = 0;
			parseCodeFenceOpen(line, csvFenceCh, csvFenceLen);
			while( ++ln < lines.size() && !isMatchingCodeFenceClose(lines[ln], csvFenceCh, csvFenceLen) ) {
				bool csvCommentOnly = false;
				const QString cleaned = inQuotes ? lines[ln] : stripHtmlComments(lines[ln], csvInComment, csvCommentOnly);
				if( !inQuotes && (csvCommentOnly || cleaned.trimmed().isEmpty()) )
					continue;
				const int rowSrcStart = (!inQuotes && cleaned == lines[ln]) ? m_srcLineStarts[ln] : -1;
				if( parseCsvRowLine(cleaned, inQuotes, curFields, curField, rowSrcStart, &curFieldStarts, &curFieldStart) ) {
					rows.append(curFields);
					rowCellStarts.append(curFieldStarts);
				}
			}
			if( inQuotes && (!curFields.isEmpty() || !curField.isEmpty()) ) {
				curFields.append(curField.trimmed());
				curFieldStarts.append(curFieldStart);
				rows.append(curFields);
				rowCellStarts.append(curFieldStarts);
			}
			const int endLn = static_cast<int>(qMin(ln, lines.size() - 1));
			const bool hasTopCap = pendingTableCaption;
			pendingTableCaption = false;
			QString footText;
			const bool hasFooter = (ln + 1 < lines.size() && parseTableCaption(lines[ln + 1], footText));
			const Qt::Alignment effCsvAlign = csvHasAlign ? csvAlign : activeTableAlign;
			if( !rows.isEmpty() ) {
				if( hasTopCap && !blocks.empty() && effCsvAlign != Qt::AlignLeft )
					blocks.back().blockStyle.alignment = effCsvAlign;
				blocks.push_back(buildRichTableBlock(
					rows, {}, csvHeaderRows, csvWidthSpec, startLn, endLn, basePt,
					m_tableHeaderColor, m_tableZebraColor1, m_tableZebraColor2, &cssRules,
					hasTopCap, hasFooter, dpr, defaultFg, &fnCollector, &rowCellStarts, activeTableStyle, effCsvAlign));
			}
			if( hasFooter ) {
				++ln;
				RichBlock fBlk = makeTableFooterBlock(static_cast<int>(ln), lines[ln], footText, hasTopCap);
				if( effCsvAlign != Qt::AlignLeft )
					fBlk.blockStyle.alignment = effCsvAlign;
				blocks.push_back(std::move(fBlk));
			}
			continue;
		}
		//	SVG フェンスブロック（```svg / ```svg{width=... height=... trim="..."} ... ```）
		QString svgWSpec, svgHSpec, svgTrimSpec;
		if( !inCodeBlock && isSvgFenceLine(line, &svgWSpec, &svgHSpec, &svgTrimSpec) ) {
			activeListIndent = -1;
			const int startLn = static_cast<int>(ln);
			QChar svgFenceCh; int svgFenceLen = 0;
			parseCodeFenceOpen(line, svgFenceCh, svgFenceLen);
			QStringList svgLines;
			while( ++ln < lines.size() && !isMatchingCodeFenceClose(lines[ln], svgFenceCh, svgFenceLen) )
				svgLines.append(lines[ln]);
			const int endLn = static_cast<int>(qMin(ln, lines.size() - 1));
			const bool hasTopFigCap = pendingFigureCaption;
			pendingFigureCaption = false;
			QString figBotCap;
			const bool hasBotFigCap = (ln + 1 < lines.size() && parseFigureCaption(lines[ln + 1], figBotCap));
			RichBlock blk;
			blk.srcStartLine = startLn;
			blk.srcEndLine = endLn;
			blk.blockStyle.alignment = Qt::AlignCenter;
			blk.blockStyle.topMargin = hasTopFigCap ? 2.0 : 6.0;
			blk.blockStyle.bottomMargin = hasBotFigCap ? 2.0 : 6.0;
			blk.blockStyle.keepWithNext = hasBotFigCap;
			const QString svgSrc = svgLines.join(QChar('\n'));
			QImage img = applyImageTrim(renderSvgToImage(svgSrc), svgTrimSpec);
			if( !img.isNull() ) {
				blk.image = std::move(img);
				blk.imageWidthSpec = svgWSpec;
				blk.imageHeightSpec = svgHSpec;
			} else {
				blk.baseCharStyle.monospace = true;
				blk.baseCharStyle.foreground = QColor(0x88, 0x88, 0x88);
				blk.displayText = svgSrc.trimmed().isEmpty()
					? QStringLiteral("[SVG]")
					: QStringLiteral("[SVG: invalid markup]");
			}
			blocks.push_back(std::move(blk));
			if( hasBotFigCap ) {
				++ln;
				blocks.push_back(makeFigureCaptionBlock(static_cast<int>(ln), lines[ln], figBotCap, false, Qt::AlignCenter, !hasTopFigCap));
			}
			continue;
		}
		//	Base64 埋め込み画像フェンスブロック（```png [base64]{width=... height=... trim="..."} ... ```）
		QString b64Fmt, b64WSpec, b64HSpec, b64TrimSpec;
		if( !inCodeBlock && isBase64ImageFenceLine(line, &b64Fmt, &b64WSpec, &b64HSpec, &b64TrimSpec) ) {
			activeListIndent = -1;
			const int startLn = static_cast<int>(ln);
			QChar b64FenceCh; int b64FenceLen = 0;
			parseCodeFenceOpen(line, b64FenceCh, b64FenceLen);
			QString b64Buf;
			while( ++ln < lines.size() && !isMatchingCodeFenceClose(lines[ln], b64FenceCh, b64FenceLen) )
				b64Buf.append(lines[ln]);
			const int endLn = static_cast<int>(qMin(ln, lines.size() - 1));
			const bool hasTopFigCap = pendingFigureCaption;
			pendingFigureCaption = false;
			QString figBotCap;
			const bool hasBotFigCap = (ln + 1 < lines.size() && parseFigureCaption(lines[ln + 1], figBotCap));
			RichBlock blk;
			blk.srcStartLine = startLn;
			blk.srcEndLine = endLn;
			blk.blockStyle.alignment = Qt::AlignCenter;
			blk.blockStyle.topMargin = hasTopFigCap ? 2.0 : 6.0;
			blk.blockStyle.bottomMargin = hasBotFigCap ? 2.0 : 6.0;
			blk.blockStyle.keepWithNext = hasBotFigCap;
			applyDivStackToBlock(blk, divStack);
			QImage img = applyImageTrim(decodeBase64Image(b64Fmt, b64Buf), b64TrimSpec);
			if( !img.isNull() ) {
				blk.image = std::move(img);
				blk.imageWidthSpec = b64WSpec;
				blk.imageHeightSpec = b64HSpec;
			} else {
				blk.baseCharStyle.monospace = true;
				blk.baseCharStyle.foreground = QColor(0x88, 0x88, 0x88);
				blk.displayText = QStringLiteral("[%1 base64: invalid image]").arg(b64Fmt);
			}
			const Qt::Alignment imgAlign = blk.blockStyle.alignment;
			blocks.push_back(std::move(blk));
			if( hasBotFigCap ) {
				++ln;
				blocks.push_back(makeFigureCaptionBlock(static_cast<int>(ln), lines[ln], figBotCap, false, imgAlign, !hasTopFigCap));
			}
			continue;
		}
		//	罫線フェンスブロック（```keisen ... ```）
		if( !inCodeBlock && isKeisenFence(line) ) {
			activeListIndent = -1;
			const int startLn = static_cast<int>(ln);
			const QString fenceLine = line;
			QChar keisenFenceCh; int keisenFenceLen = 0;
			parseCodeFenceOpen(line, keisenFenceCh, keisenFenceLen);
			QStringList keisenLines;
			QVector<int> keisenLineStarts;
			while( ++ln < lines.size() && !isMatchingCodeFenceClose(lines[ln], keisenFenceCh, keisenFenceLen) ) {
				keisenLines.append(lines[ln]);
				keisenLineStarts.append(m_srcLineStarts[ln]);
			}
			const int endLn = static_cast<int>(qMin(ln, lines.size() - 1));
			const bool hasTopFigCap = pendingFigureCaption;
			pendingFigureCaption = false;
			QString figBotCap;
			const bool hasBotFigCap = (ln + 1 < lines.size() && parseFigureCaption(lines[ln + 1], figBotCap));
			int lineH = 16;
			QVector<QVector<int>> lineCharX;
			const bool isDarkKeisen = palette().color(QPalette::Base).lightness() < 128;
			QImage img = renderKeisenBlockImage(fenceLine, keisenLines, basePt, &lineH, &lineCharX, isDarkKeisen);
			if( !img.isNull() ) {
				RichBlock blk;
				blk.srcStartLine = startLn;
				blk.srcEndLine = endLn;
				blk.blockStyle.leftMargin = 8.0;
				blk.blockStyle.topMargin = hasTopFigCap ? 2.0 : (lineH * 0.5);
				blk.blockStyle.bottomMargin = hasBotFigCap ? 2.0 : 6.0;
				blk.blockStyle.keepWithNext = hasBotFigCap;
				auto kd = std::make_shared<RichKeisenData>();
				kd->rawLines = std::move(keisenLines);
				kd->lineStartSrcPos = std::move(keisenLineStarts);
				kd->lineCharX = std::move(lineCharX);
				kd->imgWidth = img.width();
				kd->imgHeight = img.height();
				kd->lineHeight = lineH;
				blk.keisen = std::move(kd);
				blk.image = std::move(img);
				blocks.push_back(std::move(blk));
				if( hasBotFigCap ) {
					++ln;
					blocks.push_back(makeFigureCaptionBlock(static_cast<int>(ln), lines[ln], figBotCap, false, Qt::AlignLeft, !hasTopFigCap));
				}
			}
			continue;
		}
		//	コードフェンスブロック（```[lang] ... ``` / ~~~[lang] ... ~~~：シンタックスハイライト・背景色・枠線）
		{
			QChar codeFenceCh; int codeFenceLen = 0;
			if( parseCodeFenceOpen(line, codeFenceCh, codeFenceLen) ) {
				activeListIndent = -1;
				const int startLn = static_cast<int>(ln);
				const ProtoCodeLang lang = parseProtoCodeLang(line);
				const bool isDark = palette().color(QPalette::Base).lightness() < 128;
				RichBlock blk;
				blk.srcStartLine = startLn;
				blk.baseCharStyle.monospace = true;
				blk.blockStyle.leftMargin = 10.0;
				blk.blockStyle.rightMargin = 10.0;
				blk.blockStyle.topMargin = 6.0;
				blk.blockStyle.bottomMargin = 6.0;
				blk.blockStyle.padTop = 5.0;
				blk.blockStyle.padBottom = 5.0;
				blk.blockStyle.bgColor = m_codeBlockBgColor;
				blk.blockStyle.borderColor = QColor(0xDC, 0xDC, 0xDC);
				bool inBlockCmt = false;
				bool firstCodeLine = true;
				while( ++ln < lines.size() && !isMatchingCodeFenceClose(lines[ln], codeFenceCh, codeFenceLen) ) {
					if( !firstCodeLine )
						blk.displayText.append(QChar::LineSeparator);
					firstCodeLine = false;
					appendHighlightedCodeLine(lines[ln], lang, inBlockCmt, isDark, blk.displayText, blk.spans);
				}
				blk.srcEndLine = static_cast<int>(qMin(ln, lines.size() - 1));
				blocks.push_back(std::move(blk));
				continue;
			}
		}

		//	ディスプレイ数式ブロック（$$ ... $$ {#eq:name}）
		{
			QString firstMath;
			bool singleLineMath = false;
			QString eqLabel;
			if( isMathFenceStartLine(line, &firstMath, &singleLineMath, &eqLabel) ) {
				activeListIndent = -1;
				const int startLn = static_cast<int>(ln);
				QStringList mathLines;
				if( !firstMath.isEmpty() )
					mathLines.append(firstMath);
				if( !singleLineMath ) {
					while( ++ln < lines.size() ) {
						QString beforeClose;
						QString endEqLbl;
						if( isMathFenceEndLine(lines[ln], &beforeClose, &endEqLbl) ) {
							if( eqLabel.isEmpty() && !endEqLbl.isEmpty() )
								eqLabel = endEqLbl;
							if( !beforeClose.isEmpty() )
								mathLines.append(beforeClose);
							break;
						}
						mathLines.append(lines[ln]);
					}
				}
				const int endLn = static_cast<int>(qMin(ln, lines.size() - 1));
				QString innerEqLbl;
				const QString formula = extractEquationLabel(mathLines.join(QChar('\n')).trimmed(), &innerEqLbl);
				if( eqLabel.isEmpty() && !innerEqLbl.isEmpty() )
					eqLabel = innerEqLbl;
				QString eqNumText;
				if( !eqLabel.isEmpty() ) {
					++eqAutoNum;
					eqNumText = QStringLiteral("(%1)").arg(eqAutoNum);
				}
				RichBlock blk;
				blk.srcStartLine = startLn;
				blk.srcEndLine = endLn;
				blk.blockStyle.alignment = Qt::AlignCenter;
				blk.blockStyle.topMargin = 8.0;
				blk.blockStyle.bottomMargin = 8.0;
				const MathRenderResult mr = !formula.isEmpty()
					? MathRenderer::render(formula, true, basePt, defaultFg, dpr, 0.0)
					: MathRenderResult{};
				if( mr.ok && !mr.image.isNull() ) {
					blk.image = mr.image;
					blk.equationNumber = eqNumText;
				} else {
					blk.baseCharStyle.monospace = true;
					blk.baseCharStyle.foreground = QColor(0xA0, 0x40, 0x40);
					blk.displayText = formula.isEmpty()
						? QStringLiteral("$$ $$")
						: QStringLiteral("$$ %1 $$").arg(formula);
					if( !eqNumText.isEmpty() )
						blk.displayText += QStringLiteral("  ") + eqNumText;
				}
				blocks.push_back(std::move(blk));
				continue;
			}
		}

		//	:::abstract / :::abstruct ... ::: ブロック（本文フォント・ページエリア 85% 幅・中央配置）
		if( isAbstractFenceOpen(line) ) {
			activeListIndent = -1;
			const bool effJustify = (activeJustifyOverride < 0) ? m_justifyBody : (activeJustifyOverride != 0);
			const Qt::Alignment absAlign = effJustify ? Qt::AlignJustify : Qt::AlignLeft;
			const QVector<ProtoCssAncestor> *absAnc = divAncestors.isEmpty() ? nullptr : &divAncestors;
			bool firstAbsLine = true;
			const size_t absStartBlock = blocks.size();
			while( ++ln < lines.size() ) {
				if( isStyleFenceClose(lines[ln]) )
					break;
				bool absCmtOnly = false;
				const QString innerClean = stripHtmlComments(lines[ln], inHtmlComment, absCmtOnly);
				if( absCmtOnly )
					continue;
				RichBlock blk;
				blk.srcStartLine = static_cast<int>(ln);
				blk.srcEndLine = static_cast<int>(ln);
				blk.blockStyle.alignment = absAlign;
				blk.blockStyle.spanAllColumns = true;
				blk.blockStyle.widthRatio = 0.85;
				blk.blockStyle.topMargin = firstAbsLine ? 8.0 : 0.0;
				blk.blockStyle.bottomMargin = 4.0;
				applyDivStackToBlock(blk, divStack);
				const int srcOff = (innerClean == lines[ln]) ? m_srcLineStarts[ln] : -1;
				parseInlineFormatted(innerClean, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules, 0, &blk.inlineObjects, dpr, defaultFg, &blk.footnoteRefs, &fnCollector, absAnc, srcOff, &blk.syncSpans, &blk.rubySpans);
				blocks.push_back(std::move(blk));
				firstAbsLine = false;
			}
			if( blocks.size() > absStartBlock )
				blocks.back().blockStyle.bottomMargin = 10.0;
			continue;
		}

		//	:::style ... ::: / <style> ... </style> ブロック
		if( isStyleFenceOpen(line) ) {
			inStyleBlock = true;
			styleIsFence = true;
			styleBuf.clear();
			activeListIndent = -1;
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
					continue;
				}
			}
		}

		//	HTML <div ...> ... </div> ブロック（単一行・複数行・入れ子対応、CSS 継承）
		int popDivAfterLine = 0;
		{
			const QString tv = line.trimmed();
			if( tv.compare(QStringLiteral("</div>"), Qt::CaseInsensitive) == 0 ) {
				activeListIndent = -1;
				if( !divStack.isEmpty() ) divStack.pop_back();
				if( !divAncestors.isEmpty() ) divAncestors.pop_back();
				continue;
			}
			if( tv.startsWith(QStringLiteral("<div"), Qt::CaseInsensitive)
				&& tv.size() >= 5 && (tv[4] == QChar(' ') || tv[4] == QChar('\t') || tv[4] == QChar('>')) )
			{
				qsizetype openGt = -1;
				QChar inQuote = QChar();
				for( qsizetype p = 4; p < tv.size(); ++p ) {
					const QChar qc = tv[p];
					if( !inQuote.isNull() ) {
						if( qc == inQuote ) inQuote = QChar();
					} else if( qc == QChar('"') || qc == QChar('\'') ) {
						inQuote = qc;
					} else if( qc == QChar('>') ) {
						openGt = p;
						break;
					}
				}
				if( openGt >= 4 ) {
					const QString restAfterOpen = tv.mid(openGt + 1);
					const bool hasCloseInRest = restAfterOpen.contains(QStringLiteral("</div>"), Qt::CaseInsensitive);
					const bool closeOnlyAtEnd = restAfterOpen.endsWith(QStringLiteral("</div>"), Qt::CaseInsensitive)
						&& !restAfterOpen.left(restAfterOpen.size() - 6).contains(QStringLiteral("</div>"), Qt::CaseInsensitive);
					if( !hasCloseInRest || closeOnlyAtEnd ) {
						qreal parentPt = basePt;
						for( const ProtoDivStyle &pds : divStack ) {
							if( pds.charStyle.fontPointSize > 0.0 )
								parentPt = pds.charStyle.fontPointSize;
						}
						ProtoDivStyle ds = parseProtoDivAttributes(
							tv.mid(4, openGt - 4), basePt, parentPt, &cssRules,
							divAncestors.isEmpty() ? nullptr : &divAncestors);
						divStack.push_back(ds);
						divAncestors.push_back({QStringLiteral("div"), ds.id, ds.classes});
						activeListIndent = -1;
						if( restAfterOpen.trimmed().isEmpty() )
							continue;
						if( closeOnlyAtEnd ) {
							line = restAfterOpen.left(restAfterOpen.size() - 6);
							++popDivAfterLine;
						} else {
							line = restAfterOpen;
						}
					}
				}
			} else if( !divStack.isEmpty() && tv.endsWith(QStringLiteral("</div>"), Qt::CaseInsensitive) ) {
				const QString inner = tv.left(tv.size() - 6);
				if( !inner.contains(QStringLiteral("<div"), Qt::CaseInsensitive) ) {
					line = inner;
					++popDivAfterLine;
				}
			}
		}
		struct ProtoDivPopGuard {
			QVector<ProtoDivStyle> &ds;
			QVector<ProtoCssAncestor> &anc;
			int count;
			~ProtoDivPopGuard() {
				for( int k = 0; k < count; ++k ) {
					if( !ds.isEmpty() ) ds.pop_back();
					if( !anc.isEmpty() ) anc.pop_back();
				}
			}
		} divPopGuard{ divStack, divAncestors, popDivAfterLine };
		const QVector<ProtoCssAncestor> *curAnc = divAncestors.isEmpty() ? nullptr : &divAncestors;

		//	水平線（--- / *** / ___）※ページレイアウト ON 時は改段／改ページ、OFF 時は水平線描画
		{
			qsizetype hrPos = 0;
			while( hrPos < line.size() && hrPos < 3 && line[hrPos] == QChar(' ') )
				++hrPos;
			if( hrPos < line.size() && (line[hrPos] == QChar('-') || line[hrPos] == QChar('*') || line[hrPos] == QChar('_')) ) {
				const QChar ruleCh = line[hrPos];
				int ruleCnt = 0;
				bool ruleOk = true;
				for( qsizetype k = hrPos; k < line.size(); ++k ) {
					if( line[k] == ruleCh )
						++ruleCnt;
					else if( line[k] != QChar(' ') && line[k] != QChar('\t') ) {
						ruleOk = false;
						break;
					}
				}
				if( ruleOk && ruleCnt >= 3 ) {
					activeListIndent = -1;
					RichBlock blk;
					blk.srcStartLine = static_cast<int>(ln);
					blk.srcEndLine = static_cast<int>(ln);
					blk.blockStyle.horizontalRule = true;
					blk.blockStyle.topMargin = 8.0;
					blk.blockStyle.bottomMargin = 8.0;
					blocks.push_back(std::move(blk));
					continue;
				}
			}
		}

		//	::toc / ::toc depth=N
		int tocDepth = 2;
		if( parseTocDirectiveLine(line, &tocDepth) ) {
			activeListIndent = -1;
			const int minLevel = (tocDepth <= 1) ? 1 : 2;
			bool scanCode = false;
			QChar scanCodeCh;
			int scanCodeLen = 0;
			bool scanComment = false;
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
				const QString &rawSl = lines[k];
				if( scanStyle ) {
					if( scanStyleFence ) {
						if( isStyleFenceClose(rawSl) ) { scanStyle = false; scanStyleFence = false; }
					} else if( rawSl.contains(QStringLiteral("</style>"), Qt::CaseInsensitive) ) {
						scanStyle = false;
					}
					continue;
				}
				if( scanCode ) {
					if( isMatchingCodeFenceClose(rawSl, scanCodeCh, scanCodeLen) )
						scanCode = false;
					continue;
				}
				bool tocCommentOnly = false;
				const QString sl = stripHtmlComments(rawSl, scanComment, tocCommentOnly);
				if( tocCommentOnly )
					continue;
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
				if( parseCodeFenceOpen(sl, scanCodeCh, scanCodeLen) ) {
					scanCode = true;
					continue;
				}
				QString hText;
				int lv = parseHeadingLine(sl, hText);
				if( lv == 0 ) {
					QString slStripped = sl;
					int dummyCh = 0, dummySkip = 0;
					QString dummyRest;
					if( parseAozoraIndentPrefix(slStripped, dummyCh, dummyRest, dummySkip) )
						slStripped = dummyRest;
					lv = parseAozoraHeadingLine(slStripped, hText);
				}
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
		int headingLevel = parseHeadingLine(line, parsedText);
		bool isAozoraHeading = false;
		int aozoraHeadingSrcOff = 0;
		if( headingLevel == 0 ) {
			headingLevel = parseAozoraHeadingLine(line, parsedText, &aozoraHeadingSrcOff);
			if( headingLevel > 0 ) {
				isAozoraHeading = true;
			} else if( activeAozoraHeadingLevel > 0 && !line.trimmed().isEmpty() ) {
				headingLevel = activeAozoraHeadingLevel;
				parsedText = line.trimmed();
				isAozoraHeading = true;
				qsizetype sp = 0;
				while( sp < line.size() && (line[sp] == QChar(' ') || line[sp] == QChar('\t')) )
					++sp;
				aozoraHeadingSrcOff = static_cast<int>(sp);
			}
		}
		if( headingLevel > 0 ) {
			const int level = headingLevel;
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
				const HeadingLevelStyle &ls = m_headingStyle.levels[idx];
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

			applyDivStackToBlock(blk, divStack);
			const bool lineSyncSafe = (line.size() + lineAozoraSrcSkip == rawLine.size() && rawLine.endsWith(line));
			const int lineBase = lineSyncSafe ? (m_srcLineStarts[ln] + lineAozoraSrcSkip) : -1;
			QString numRest;
			if( !isAozoraHeading && stripAutoHeadingPrefix(parsedText, numRest) ) {
				const QString numStr = advanceHeadingNumber(level, headingNumBase, headingNums);
				blk.displayText.append(numStr);
				const int srcOff = (lineBase >= 0) ? (lineBase + static_cast<int>(line.size() - numRest.size())) : -1;
				parseInlineFormatted(numRest, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules, 0, &blk.inlineObjects, dpr, defaultFg, &blk.footnoteRefs, &fnCollector, curAnc, srcOff, &blk.syncSpans, &blk.rubySpans);
			} else {
				const int srcOff = (lineBase >= 0)
					? (isAozoraHeading
						? (lineBase + aozoraHeadingSrcOff)
						: (lineBase + static_cast<int>(line.size() - parsedText.size())))
					: -1;
				parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules, 0, &blk.inlineObjects, dpr, defaultFg, &blk.footnoteRefs, &fnCollector, curAnc, srcOff, &blk.syncSpans, &blk.rubySpans);
			}
			blocks.push_back(std::move(blk));
			continue;
		}

		if( const int metaKind = parseTitleMetaDirective(line, parsedText); metaKind > 0 ) {
			activeListIndent = -1;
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
					RichCharStyle tightSupSt = supSt;
					RichCharStyle affLastSupSt = supSt;
					bool fullWidthDag = false;
					{
						QFont supFont = font();
						supFont.setPointSizeF(blk.baseCharStyle.fontPointSize * 0.67);
						const QFontMetricsF supFm(supFont);
						const qreal dagAdv = supFm.horizontalAdvance(QChar(0x2020));
						fullWidthDag = (dagAdv > supFm.height() * 0.65);
						tightSupSt.letterSpacingPct = fullWidthDag ? 50.0 : 80.0;
						if( fullWidthDag )
							affLastSupSt.letterSpacingPct = 75.0;
					}
					auto appendDaggers = [&](int count, bool forAff = false) {
						if( count <= 0 )
							return;
						if( count > 1 )
							appendStyledText(blk.displayText, blk.spans, QString(count - 1, QChar(0x2020)), tightSupSt, true);
						appendStyledText(blk.displayText, blk.spans, QString(QChar(0x2020)), forAff ? affLastSupSt : supSt, true);
					};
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
									if( prevWasAff )
										appendStyledText(blk.displayText, blk.spans, QStringLiteral(","), supSt, true);
									appendDaggers(affIdx + 1);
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
							appendDaggers(ai + 1, true);
							if( !fullWidthDag )
								blk.displayText.append(QChar(0x2009));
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

		const bool effJustify = (activeJustifyOverride < 0) ? m_justifyBody : (activeJustifyOverride != 0);
		const Qt::Alignment bodyAlign = effJustify ? Qt::AlignJustify : Qt::AlignLeft;
		const bool lineSyncSafe = (line.size() + lineAozoraSrcSkip == rawLine.size() && rawLine.endsWith(line));
		const int safeLineStart = lineSyncSafe ? (m_srcLineStarts[ln] + lineAozoraSrcSkip) : -1;
		int indent = 0;
		bool checked = false;
		if( parseCheckboxLine(line, indent, checked, parsedText) ) {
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
			applyDivStackToBlock(blk, divStack);
			const int srcOff = (safeLineStart >= 0) ? (safeLineStart + static_cast<int>(line.size() - parsedText.size())) : -1;
			parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules, 0, &blk.inlineObjects, dpr, defaultFg, &blk.footnoteRefs, &fnCollector, curAnc, srcOff, &blk.syncSpans, &blk.rubySpans);
			blocks.push_back(std::move(blk));
			continue;
		}

		if( parseListLine(line, indent, parsedText) ) {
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
			applyDivStackToBlock(blk, divStack);
			const int srcOff = (safeLineStart >= 0) ? (safeLineStart + static_cast<int>(line.size() - parsedText.size())) : -1;
			parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules, 0, &blk.inlineObjects, dpr, defaultFg, &blk.footnoteRefs, &fnCollector, curAnc, srcOff, &blk.syncSpans, &blk.rubySpans);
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
			applyDivStackToBlock(blk, divStack);
			const int srcOff = (safeLineStart >= 0) ? (safeLineStart + static_cast<int>(line.size() - parsedText.size())) : -1;
			parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules, 0, &blk.inlineObjects, dpr, defaultFg, &blk.footnoteRefs, &fnCollector, curAnc, srcOff, &blk.syncSpans, &blk.rubySpans);
			blocks.push_back(std::move(blk));
			continue;
		}

		//	引用ブロック（> ... の連続行を 1 つの引用コンテナとして構築）
		QString quoteText;
		if( parseQuoteLine(line, quoteText) ) {
			activeListIndent = -1;
			const int startLn = static_cast<int>(ln);
			RichBlock blk;
			blk.srcStartLine = startLn;
			blk.blockStyle.alignment = bodyAlign;
			blk.blockStyle.leftMargin = 14.0;
			blk.blockStyle.rightMargin = 10.0;
			blk.blockStyle.topMargin = 6.0;
			blk.blockStyle.bottomMargin = 6.0;
			blk.blockStyle.padTop = 5.0;
			blk.blockStyle.padBottom = 5.0;
			blk.blockStyle.bgColor = m_quoteBgColor;
			blk.blockStyle.leftBarColor = QColor(0x90, 0xB8, 0xDC);
			blk.blockStyle.leftBarWidth = 3.0;
			applyDivStackToBlock(blk, divStack);
			const int firstQOff = (safeLineStart >= 0) ? (safeLineStart + static_cast<int>(line.size() - quoteText.size())) : -1;
			parseInlineFormatted(quoteText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules, 0, &blk.inlineObjects, dpr, defaultFg, &blk.footnoteRefs, &fnCollector, curAnc, firstQOff, &blk.syncSpans, &blk.rubySpans);
			while( ln + 1 < lines.size() ) {
				bool qInCmt = inHtmlComment;
				bool qCmtOnly = false;
				const QString nextClean = stripHtmlComments(lines[ln + 1], qInCmt, qCmtOnly);
				if( qCmtOnly ) {
					inHtmlComment = qInCmt;
					++ln;
					continue;
				}
				if( !parseQuoteLine(nextClean, quoteText) )
					break;
				inHtmlComment = qInCmt;
				++ln;
				blk.displayText.append(QChar::LineSeparator);
				const int qOff = (nextClean == lines[ln]) ? (m_srcLineStarts[ln] + static_cast<int>(nextClean.size() - quoteText.size())) : -1;
				parseInlineFormatted(quoteText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules, 0, &blk.inlineObjects, dpr, defaultFg, &blk.footnoteRefs, &fnCollector, curAnc, qOff, &blk.syncSpans, &blk.rubySpans);
			}
			blk.srcEndLine = static_cast<int>(ln);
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
			root->titleSrcPos = m_srcLineStarts[ln] + static_cast<int>(line.size() - rootBoxTitle.size());

			QVector<ProtoBoxNode *> stack;
			stack.append(root.get());
			qsizetype lastConsumedLn = ln;
			qsizetype probeLn = ln + 1;
			bool afterBlank = false;
			bool boxInComment = false;
			while( probeLn < lines.size() ) {
				bool boxCmtOnly = false;
				const QString probeClean = stripHtmlComments(lines[probeLn], boxInComment, boxCmtOnly);
				if( boxCmtOnly ) {
					lastConsumedLn = probeLn;
					++probeLn;
					continue;
				}
				if( probeClean.trimmed().isEmpty() ) {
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
				const int ind = measureBoxIndent(probeClean);
				int childInd = 0;
				ProtoBoxOptions childOpt;
				QString childTitle;
				const bool isBox = parseProtoBoxLine(probeClean, childInd, childOpt, childTitle);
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
					childBox->titleSrcPos = m_srcLineStarts[probeLn] + static_cast<int>(probeClean.size() - childTitle.size());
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
					c.rawLine = probeClean;
					c.srcLine = static_cast<int>(probeLn);
					c.lineSrcStart = (probeClean == lines[probeLn]) ? m_srcLineStarts[probeLn] : -1;
					stack.back()->children.append(c);
				}
				afterBlank = false;
				lastConsumedLn = probeLn;
				++probeLn;
			}
			int boxOrderedNums[8] = {0, 0, 0, 0, 0, 0, 0, 0};
			RichBlock boxBlk = buildRichBoxBlock(*root, basePt, QColor(), baseUrl(), &cssRules, boxOrderedNums, 0, dpr, defaultFg);
			boxBlk.srcEndLine = static_cast<int>(lastConsumedLn);
			const bool hasTopFigCap = pendingFigureCaption;
			pendingFigureCaption = false;
			QString figBotCap;
			const bool hasBotFigCap = (lastConsumedLn + 1 < lines.size() && parseFigureCaption(lines[lastConsumedLn + 1], figBotCap));
			if( hasTopFigCap ) boxBlk.blockStyle.topMargin = 2.0;
			if( hasBotFigCap ) {
				boxBlk.blockStyle.bottomMargin = 2.0;
				boxBlk.blockStyle.keepWithNext = true;
			}
			blocks.push_back(std::move(boxBlk));
			ln = lastConsumedLn;
			if( hasBotFigCap ) {
				++ln;
				blocks.push_back(makeFigureCaptionBlock(static_cast<int>(ln), lines[ln], figBotCap, false, Qt::AlignCenter, !hasTopFigCap));
			}
			continue;
		}

		//	GFM 表（複数行ヘッダ・列揃え・< / ^ 結合対応）
		if( ln + 1 < lines.size() ) {
			QVector<Qt::Alignment> aligns;
			const int sepLn = findGfmSepLine(lines, static_cast<int>(ln), &aligns);
			if( sepLn > static_cast<int>(ln) ) {
				activeListIndent = -1;
				const int startLn = static_cast<int>(ln);
				const int gfmHeaderRows = sepLn - startLn;
				QList<QStringList> rows;
				QList<QVector<int>> rowCellStarts;
				for( int hln = startLn; hln < sepLn; ++hln ) {
					QStringList hCells;
					QVector<int> hStarts;
					parseGfmRow(lines[hln], hCells, m_srcLineStarts[hln], &hStarts);
					rows.append(hCells);
					rowCellStarts.append(hStarts);
				}
				ln = sepLn;
				bool tblComment = false;
				while( ln + 1 < lines.size() ) {
					bool tblCmtOnly = false;
					const QString cleaned = stripHtmlComments(lines[ln + 1], tblComment, tblCmtOnly);
					if( tblCmtOnly ) {
						++ln;
						continue;
					}
					QStringList rowCells;
					QVector<int> rowStarts;
					const int rowSrcStart = (cleaned == lines[ln + 1]) ? m_srcLineStarts[ln + 1] : -1;
					if( !parseGfmRow(cleaned, rowCells, rowSrcStart, &rowStarts) )
						break;
					++ln;
					rows.append(rowCells);
					rowCellStarts.append(rowStarts);
				}
				const int endLn = static_cast<int>(ln);
				const bool hasTopCap = pendingTableCaption;
				pendingTableCaption = false;
				QString footText;
				const bool hasFooter = (ln + 1 < lines.size() && parseTableCaption(lines[ln + 1], footText));
				if( hasTopCap && !blocks.empty() && activeTableAlign != Qt::AlignLeft )
					blocks.back().blockStyle.alignment = activeTableAlign;
				blocks.push_back(buildRichTableBlock(
					rows, aligns, gfmHeaderRows, QString(), startLn, endLn, basePt,
					m_tableHeaderColor, m_tableZebraColor1, m_tableZebraColor2, &cssRules,
					hasTopCap, hasFooter, dpr, defaultFg, &fnCollector, &rowCellStarts, activeTableStyle, activeTableAlign));
				if( hasFooter ) {
					++ln;
					RichBlock fBlk = makeTableFooterBlock(static_cast<int>(ln), lines[ln], footText, hasTopCap);
					if( activeTableAlign != Qt::AlignLeft )
						fBlk.blockStyle.alignment = activeTableAlign;
					blocks.push_back(std::move(fBlk));
				}
				continue;
			}
		}

		//	単独画像行（![alt](src){width=... height=... trim="x, y, w, h"}）
		QString imgAlt, imgSrc, imgWSpec, imgHSpec, imgTrimSpec;
		if( parseStandaloneImageLine(line, imgAlt, imgSrc, imgWSpec, imgHSpec, &imgTrimSpec) ) {
			activeListIndent = -1;
			const bool hasTopFigCap = pendingFigureCaption;
			pendingFigureCaption = false;
			QString figBotCap;
			const bool hasBotFigCap = (ln + 1 < lines.size() && parseFigureCaption(lines[ln + 1], figBotCap));
			RichBlock blk;
			blk.srcStartLine = static_cast<int>(ln);
			blk.srcEndLine = static_cast<int>(ln);
			blk.blockStyle.topMargin = hasTopFigCap ? 2.0 : 4.0;
			blk.blockStyle.bottomMargin = hasBotFigCap ? 2.0 : 6.0;
			blk.blockStyle.keepWithNext = hasBotFigCap;
			applyDivStackToBlock(blk, divStack);
			const QString localPath = resolvePreviewImagePath(imgSrc, baseUrl());
			QImage img = applyImageTrim(loadCachedImage(localPath), imgTrimSpec);
			if( !img.isNull() ) {
				blk.image = std::move(img);
				blk.imageWidthSpec = imgWSpec;
				blk.imageHeightSpec = imgHSpec;
			} else {
				blk.displayText = imgAlt.isEmpty() ? imgSrc : QStringLiteral("[%1]").arg(imgAlt);
				blk.baseCharStyle.foreground = QColor(0x88, 0x88, 0x88);
			}
			const Qt::Alignment imgAlign = blk.blockStyle.alignment;
			blocks.push_back(std::move(blk));
			if( hasBotFigCap ) {
				++ln;
				blocks.push_back(makeFigureCaptionBlock(static_cast<int>(ln), lines[ln], figBotCap, false, imgAlign, !hasTopFigCap));
			}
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
		} else if( activeListIndent >= 0 && !line.isEmpty() && (line[0] == QChar(' ') || line[0] == QChar('\t')) ) {
			blk.blockStyle.leftMargin = activeListLeftMargin;
			blk.blockStyle.bottomMargin = 2.0;
			applyDivStackToBlock(blk, divStack);
			qsizetype leadWs = 0;
			while( leadWs < line.size() && (line[leadWs] == QChar(' ') || line[leadWs] == QChar('\t')) )
				++leadWs;
			const int contSrcOff = (safeLineStart >= 0) ? (safeLineStart + static_cast<int>(leadWs)) : -1;
			parseInlineFormatted(trimmed, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules, 0, &blk.inlineObjects, dpr, defaultFg, &blk.footnoteRefs, &fnCollector, curAnc, contSrcOff, &blk.syncSpans, &blk.rubySpans);
			blocks.push_back(std::move(blk));
			continue;
		} else {
			activeListIndent = -1;
		}
		applyDivStackToBlock(blk, divStack);
		parseInlineFormatted(line, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, &cssRules, 0, &blk.inlineObjects, dpr, defaultFg, &blk.footnoteRefs, &fnCollector, curAnc, safeLineStart, &blk.syncSpans, &blk.rubySpans);
		blocks.push_back(std::move(blk));
	}

	//	収集した脚注（^[...]）から脚注ブロック列を構築して RichTextEdit へ設定
	std::vector<RichFootnoteEntry> fnEntries;
	if( !fnCollector.entries.isEmpty() ) {
		const bool isDark = palette().color(QPalette::Base).lightness() < 128;
		const qreal fnPt = qMax(7.5, basePt * 0.85);
		const QColor fnFg = isDark ? QColor(0xB8, 0xC0, 0xCC) : QColor(0x44, 0x44, 0x44);
		fnEntries.reserve(static_cast<size_t>(fnCollector.entries.size()));
		for( const auto &pair : fnCollector.entries ) {
			RichFootnoteEntry entry;
			entry.number = pair.first;
			RichBlock &fb = entry.block;
			fb.blockStyle.leftMargin = 6.0;
			fb.blockStyle.bottomMargin = 1.0;
			fb.baseCharStyle.fontPointSize = fnPt;
			fb.baseCharStyle.foreground = fnFg;
			RichCharStyle numSt = fb.baseCharStyle;
			numSt.bold = true;
			appendStyledText(fb.displayText, fb.spans, QStringLiteral("*%1 ").arg(pair.first), numSt, true);
			parseInlineFormatted(pair.second, fb.baseCharStyle, false, fb.displayText, fb.spans, fnPt, &cssRules, 0, &fb.inlineObjects, dpr, fnFg, nullptr, nullptr, nullptr, -1, nullptr, &fb.rubySpans);
			fnEntries.push_back(std::move(entry));
		}
	}
	m_hasCssRules = !cssRules.isEmpty();
	m_hasFootnotes = !fnCollector.entries.isEmpty();
	m_hasHeadingAutoNum = (headingNumBase > 0);
	for( const QString &sl : lines ) {
		const QString st = sl.trimmed();
		if( st.startsWith(QStringLiteral("::toc"), Qt::CaseInsensitive) )
			m_hasToc = true;
		if( sl.contains(QStringLiteral("<div"), Qt::CaseInsensitive) || sl.contains(QStringLiteral("</div"), Qt::CaseInsensitive) )
			m_hasDivBlocks = true;
		if( sl.contains(QStringLiteral("<!--")) || sl.contains(QStringLiteral("-->")) )
			m_hasHtmlComments = true;
	}
	m_docPageLayoutOverride = docPageLayoutOverride;
	const bool newEffPageLayout = effectivePageLayoutMode();
	setFootnotes(std::move(fnEntries), false);
	setBlocks(std::move(blocks));
	if( !m_ignoreDocPageLayoutOverride && newEffPageLayout != isPageColumnsLayout() )
		applyPageLayout();
}

const QString &MarkdownPreview::currentMarkdown() const
{
	if( m_lastMarkdownDirty ) {
		m_lastMarkdown = m_srcLines.join(QChar('\n'));
		m_lastMarkdownDirty = false;
	}
	return m_lastMarkdown;
}

void MarkdownPreview::setMarkdown(TextDocument *srcDoc)
{
	if( !srcDoc ) {
		m_lastMarkdown.clear();
		clear();
		return;
	}
	setMarkdown(srcDoc->toPlainText());

	//	エディタ側（LineMgr）の各行へ Markdown 行種別を反映（折り畳み・リスト自動継続等で使用）
	ViewLineMgr &mgr = srcDoc->lineMgr();
	const int nLines = mgr.lineCount();
	for( int ln = 0; ln < nLines; ++ln )
		mgr.setLineType(ln, LineMgr::LT_BODY);

	for( const RichBlock &blk : blocks() ) {
		if( blk.srcStartLine < 0 )
			continue;
		const int sLn = qBound(0, blk.srcStartLine, nLines - 1);
		const int eLn = qBound(sLn, (blk.srcEndLine >= blk.srcStartLine) ? blk.srcEndLine : blk.srcStartLine, nLines - 1);
		const RichBlockStyle &bs = blk.blockStyle;

		const QString firstRaw = srcDoc->findBlockByNumber(sLn).text().trimmed();
		const bool startsWithFence = firstRaw.startsWith(QStringLiteral("```")) || firstRaw.startsWith(QStringLiteral("~~~"));
		if( bs.headingLevel >= 1 ) {
			for( int ln = sLn; ln <= eLn; ++ln )
				mgr.setLineType(ln, LineMgr::LT_HEADING);
		} else if( startsWithFence ) {
			mgr.setLineType(sLn, LineMgr::LT_CODE_FENCE);
			for( int ln = sLn + 1; ln <= eLn; ++ln ) {
				const QString raw = srcDoc->findBlockByNumber(ln).text().trimmed();
				const bool isCloseFence = (ln == eLn) && (raw.startsWith(QStringLiteral("```")) || raw.startsWith(QStringLiteral("~~~")));
				mgr.setLineType(ln, isCloseFence ? LineMgr::LT_CODE_FENCE : LineMgr::LT_CODE_BLOCK);
			}
		} else if( bs.listMarker == RichListMarker::CheckboxUnchecked || bs.listMarker == RichListMarker::CheckboxChecked ) {
			for( int ln = sLn; ln <= eLn; ++ln )
				mgr.setLineType(ln, LineMgr::LT_CHECKBOX);
		} else if( bs.listMarker == RichListMarker::Ordered ) {
			for( int ln = sLn; ln <= eLn; ++ln )
				mgr.setLineType(ln, LineMgr::LT_NUM_LIST);
		} else if( bs.listMarker == RichListMarker::Disc || bs.listMarker == RichListMarker::Circle || bs.listMarker == RichListMarker::Square ) {
			for( int ln = sLn; ln <= eLn; ++ln )
				mgr.setLineType(ln, LineMgr::LT_LIST);
		} else if( bs.leftBarWidth > 0.0 ) {
			for( int ln = sLn; ln <= eLn; ++ln )
				mgr.setLineType(ln, LineMgr::LT_QUOTE);
		} else if( blk.table ) {
			for( int ln = sLn; ln <= eLn; ++ln )
				mgr.setLineType(ln, LineMgr::LT_TABLE);
		} else if( blk.baseCharStyle.monospace && bs.bgColor.isValid() ) {
			for( int ln = sLn; ln <= eLn; ++ln ) {
				const QString raw = srcDoc->findBlockByNumber(ln).text().trimmed();
				const bool isFence = raw.startsWith(QStringLiteral("```")) || raw.startsWith(QStringLiteral("~~~"));
				mgr.setLineType(ln, isFence ? LineMgr::LT_CODE_FENCE : LineMgr::LT_CODE_BLOCK);
			}
		}
	}
}

void MarkdownPreview::updateMarkdown(TextDocument *srcDoc, int hintSrcLine, bool *outHeadingsChanged)
{
	if( outHeadingsChanged )
		*outHeadingsChanged = false;
	if( !srcDoc ) {
		m_lastMarkdown.clear();
		m_lastMarkdownDirty = false;
		clear();
		return;
	}

	ViewLineMgr &mgr = srcDoc->lineMgr();
	const int nLines = mgr.lineCount();
	const int prevLines = static_cast<int>(m_srcLines.size());
	const int newTotalChars = static_cast<int>(srcDoc->characterCount());
	const auto &curBlocks = blocks();

	auto fallbackFull = [&]() {
		if( outHeadingsChanged )
			*outHeadingsChanged = true;
		setMarkdown(srcDoc);
	};

	if( m_hasCssRules || m_hasDivBlocks || m_hasHtmlComments || m_hasLayoutDirectives || m_hasAozoraBlocks
		|| prevLines <= 0 || curBlocks.empty()
		|| hintSrcLine < 0 || hintSrcLine >= nLines )
	{
		fallbackFull();
		return;
	}

	auto getRawLine = [srcDoc](int ln) -> QString {
		QString s = srcDoc->findBlockByNumber(ln).text();
		if( s.endsWith(QChar('\n')) ) s.chop(1);
		if( s.endsWith(QChar('\r')) ) s.chop(1);
		return s;
	};

	auto isSafeSimpleLine = [&](const QString &line) -> bool {
		const QString trimmed = line.trimmed();
		if( trimmed.isEmpty() )
			return true;
		if( isCodeFenceLine(line) || isStyleFenceOpen(line) || isStyleFenceClose(line) )
			return false;
		if( trimmed.startsWith(QStringLiteral("$$"))
			|| trimmed.startsWith(QStringLiteral("::"))
			|| trimmed.startsWith(QStringLiteral(">"))
			|| trimmed.startsWith(QStringLiteral("Table:"), Qt::CaseInsensitive)
			|| trimmed.startsWith(QStringLiteral("Figure:"), Qt::CaseInsensitive)
			|| trimmed.startsWith(QStringLiteral("|")) )
			return false;
		if( line.contains(QStringLiteral("^["))
			|| line.contains(QStringLiteral("<!--"))
			|| line.contains(QStringLiteral("-->"))
			|| line.contains(QStringLiteral("<style"), Qt::CaseInsensitive)
			|| line.contains(QStringLiteral("</style"), Qt::CaseInsensitive)
			|| line.contains(QStringLiteral("<div"), Qt::CaseInsensitive)
			|| line.contains(QStringLiteral("</div"), Qt::CaseInsensitive)
			|| line.contains(QStringLiteral("<img"), Qt::CaseInsensitive)
			|| line.contains(QStringLiteral("!["))
			|| line.contains(QChar('|'))
			|| line.contains(QStringLiteral("{@"))
			|| line.contains(QStringLiteral("{#"))
			|| line.contains(QStringLiteral("［＃"))
			|| line.contains(QStringLiteral(":br:"), Qt::CaseInsensitive) )
			return false;
		if( trimmed.size() >= 3 && (trimmed[0] == QChar('-') || trimmed[0] == QChar('*') || trimmed[0] == QChar('_')) ) {
			int cnt = 0;
			bool hrOk = true;
			for( const QChar ch : trimmed ) {
				if( ch == trimmed[0] ) ++cnt;
				else if( ch != QChar(' ') && ch != QChar('\t') ) { hrOk = false; break; }
			}
			if( hrOk && cnt >= 3 )
				return false;
		}
		int dummyIndent = 0, dummyNum = 0;
		QString dummyRest;
		ProtoBoxOptions dummyBox;
		if( parseNumListLine(line, dummyIndent, dummyNum, dummyRest) )
			return false;
		if( parseProtoBoxLine(line, dummyIndent, dummyBox, dummyRest) )
			return false;
		//	リスト継続行（先頭空白ありの通常行）は前行に依存するためフォールバック
		if( !line.isEmpty() && (line[0] == QChar(' ') || line[0] == QChar('\t')) ) {
			bool dummyChk = false;
			if( !parseCheckboxLine(line, dummyIndent, dummyChk, dummyRest)
				&& !parseListLine(line, dummyIndent, dummyRest) )
				return false;
		}
		QString hText;
		if( parseHeadingLine(line, hText) > 0 ) {
			if( m_hasToc || m_hasHeadingAutoNum )
				return false;
			QString numRest;
			if( stripAutoHeadingPrefix(hText, numRest) )
				return false;
		}
		return true;
	};

	auto isSimpleBlock = [](const RichBlock &b, int expectedLine) -> bool {
		if( b.srcStartLine != expectedLine || b.srcEndLine != expectedLine )
			return false;
		if( b.table || b.box || !b.image.isNull()
			|| b.blockStyle.horizontalRule
			|| b.blockStyle.spanAllColumns
			|| b.blockStyle.widthRatio > 0.0
			|| b.blockStyle.leftBarWidth > 0.0
			|| b.blockStyle.bgColor.isValid()
			|| b.blockStyle.listMarker == RichListMarker::Ordered
			|| !b.footnoteRefs.empty() )
			return false;
		return true;
	};

	auto findUniqueBlockForLine = [&](int srcLn) -> int {
		int found = -1;
		int lo = 0;
		int hi = static_cast<int>(curBlocks.size()) - 1;
		while( lo <= hi ) {
			const int mid = (lo + hi) / 2;
			const int s = curBlocks[static_cast<size_t>(mid)].srcStartLine;
			if( s < srcLn )
				lo = mid + 1;
			else if( s > srcLn )
				hi = mid - 1;
			else {
				found = mid;
				break;
			}
		}
		if( found < 0 )
			return -1;
		if( found > 0 && curBlocks[static_cast<size_t>(found - 1)].srcStartLine == srcLn )
			return -1;
		if( found + 1 < static_cast<int>(curBlocks.size()) && curBlocks[static_cast<size_t>(found + 1)].srcStartLine == srcLn )
			return -1;
		return found;
	};

	const qreal defaultBasePt = (font().pointSizeF() > 0.0) ? font().pointSizeF() : 10.0;
	qreal basePt = defaultBasePt;
	const qreal dpr = qBound(2.0, devicePixelRatioF() * 2.0, 4.0);
	const QColor defaultFg = palette().color(QPalette::Text);
	const Qt::Alignment bodyAlign = m_justifyBody ? Qt::AlignJustify : Qt::AlignLeft;
	constexpr qreal kListIndentStep = 20.0;

	auto buildSingleLineBlock = [&](int srcLn, const QString &line, int lineStartPos, LineMgr::LineType &outType) -> RichBlock {
		RichBlock blk;
		blk.srcStartLine = srcLn;
		blk.srcEndLine = srcLn;
		QString parsedText;
		int indent = 0;
		bool checked = false;

		if( const int level = parseHeadingLine(line, parsedText); level > 0 ) {
			outType = LineMgr::LT_HEADING;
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
				const HeadingLevelStyle &ls = m_headingStyle.levels[idx];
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
			const int srcOff = lineStartPos + static_cast<int>(line.size() - parsedText.size());
			parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, nullptr, 0, &blk.inlineObjects, dpr, defaultFg, nullptr, nullptr, nullptr, srcOff, &blk.syncSpans, &blk.rubySpans);
			return blk;
		}
		if( parseCheckboxLine(line, indent, checked, parsedText) ) {
			outType = LineMgr::LT_CHECKBOX;
			blk.blockStyle.alignment = bodyAlign;
			blk.blockStyle.listMarker = checked ? RichListMarker::CheckboxChecked : RichListMarker::CheckboxUnchecked;
			blk.blockStyle.listIndent = indent;
			blk.blockStyle.leftMargin = (indent + 1) * kListIndentStep + 4.0;
			blk.blockStyle.bottomMargin = 2.0;
			const int srcOff = lineStartPos + static_cast<int>(line.size() - parsedText.size());
			parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, nullptr, 0, &blk.inlineObjects, dpr, defaultFg, nullptr, nullptr, nullptr, srcOff, &blk.syncSpans, &blk.rubySpans);
			return blk;
		}
		if( parseListLine(line, indent, parsedText) ) {
			outType = LineMgr::LT_LIST;
			static const RichListMarker kBullets[3] = {
				RichListMarker::Disc,
				RichListMarker::Circle,
				RichListMarker::Square,
			};
			blk.blockStyle.alignment = bodyAlign;
			blk.blockStyle.listMarker = kBullets[indent % 3];
			blk.blockStyle.listIndent = indent;
			blk.blockStyle.leftMargin = (indent + 1) * kListIndentStep;
			blk.blockStyle.bottomMargin = 2.0;
			const int srcOff = lineStartPos + static_cast<int>(line.size() - parsedText.size());
			parseInlineFormatted(parsedText, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, nullptr, 0, &blk.inlineObjects, dpr, defaultFg, nullptr, nullptr, nullptr, srcOff, &blk.syncSpans, &blk.rubySpans);
			return blk;
		}
		outType = LineMgr::LT_BODY;
		blk.blockStyle.alignment = bodyAlign;
		blk.blockStyle.bottomMargin = 4.0;
		parseInlineFormatted(line, blk.baseCharStyle, false, blk.displayText, blk.spans, basePt, nullptr, 0, &blk.inlineObjects, dpr, defaultFg, nullptr, nullptr, nullptr, lineStartPos, &blk.syncSpans, &blk.rubySpans);
		return blk;
	};

	auto hasIndentedContinuationAfter = [&](int nextLine) -> bool {
		if( nextLine < 0 || nextLine >= nLines )
			return false;
		const QString nl = getRawLine(nextLine);
		if( nl.isEmpty() || (nl[0] != QChar(' ') && nl[0] != QChar('\t')) || nl.trimmed().isEmpty() )
			return false;
		int di = 0;
		bool dc = false;
		QString dr;
		return !parseCheckboxLine(nl, di, dc, dr) && !parseListLine(nl, di, dr);
	};

	//	Fast Path A: 単一行インプレース更新（行数変化なし）
	if( nLines == prevLines ) {
		const int bi = findUniqueBlockForLine(hintSrcLine);
		if( bi >= 0 && isSimpleBlock(curBlocks[static_cast<size_t>(bi)], hintSrcLine)
			&& !hasIndentedContinuationAfter(hintSrcLine + 1) )
		{
			const QString newLine = getRawLine(hintSrcLine);
			if( isSafeSimpleLine(newLine) && isSafeSimpleLine(m_srcLines[hintSrcLine]) ) {
				const bool oldWasHeading = (curBlocks[static_cast<size_t>(bi)].blockStyle.headingLevel > 0);
				if( !(oldWasHeading && (m_hasToc || m_hasHeadingAutoNum)) ) {
					const int deltaChars = newTotalChars - m_srcTotalChars;
					const int expectedDelta = static_cast<int>(newLine.size()) - static_cast<int>(m_srcLines[hintSrcLine].size());
					//	複数行が同時に変わった場合（全置換など）は文字数差分が一致しないため安全にフォールバック
					if( deltaChars == expectedDelta ) {
						LineMgr::LineType newType = LineMgr::LT_BODY;
						RichBlock newBlk = buildSingleLineBlock(hintSrcLine, newLine, m_srcLineStarts[hintSrcLine], newType);
						if( newBlk.blockStyle.headingLevel != 1 ) {
							m_srcLines[hintSrcLine] = newLine;
							if( deltaChars != 0 ) {
								for( int k = hintSrcLine + 1; k < nLines; ++k )
									m_srcLineStarts[k] += deltaChars;
								m_srcTotalChars = newTotalChars;
							}
							m_lastMarkdownDirty = true;
							mgr.setLineType(hintSrcLine, newType);
							if( outHeadingsChanged )
								*outHeadingsChanged = (oldWasHeading || newType == LineMgr::LT_HEADING);
							std::vector<RichBlock> rep;
							rep.push_back(std::move(newBlk));
							replaceBlocksRange(bi, 1, std::move(rep), 0, deltaChars);
							return;
						}
					}
				}
			}
		}
	}

	//	Fast Path B: 1行分割（Enter による改行：行数 +1）
	if( nLines == prevLines + 1 && hintSrcLine + 1 < nLines ) {
		const int bi = findUniqueBlockForLine(hintSrcLine);
		if( bi >= 0 && isSimpleBlock(curBlocks[static_cast<size_t>(bi)], hintSrcLine)
			&& !hasIndentedContinuationAfter(hintSrcLine + 2) )
		{
			const QString line0 = getRawLine(hintSrcLine);
			const QString line1 = getRawLine(hintSrcLine + 1);
			if( isSafeSimpleLine(m_srcLines[hintSrcLine]) && isSafeSimpleLine(line0) && isSafeSimpleLine(line1) ) {
				const bool oldWasHeading = (curBlocks[static_cast<size_t>(bi)].blockStyle.headingLevel > 0);
				if( !(oldWasHeading && (m_hasToc || m_hasHeadingAutoNum)) ) {
					const int deltaChars = newTotalChars - m_srcTotalChars;
					const int expectedDelta = static_cast<int>(line0.size()) + 1 + static_cast<int>(line1.size()) - static_cast<int>(m_srcLines[hintSrcLine].size());
					if( deltaChars == expectedDelta ) {
						const int start0 = m_srcLineStarts[hintSrcLine];
						const int start1 = start0 + static_cast<int>(line0.size()) + 1;
						LineMgr::LineType type0 = LineMgr::LT_BODY, type1 = LineMgr::LT_BODY;
						RichBlock blk0 = buildSingleLineBlock(hintSrcLine, line0, start0, type0);
						RichBlock blk1 = buildSingleLineBlock(hintSrcLine + 1, line1, start1, type1);
						if( blk0.blockStyle.headingLevel != 1 && blk1.blockStyle.headingLevel != 1 ) {
							m_srcLines[hintSrcLine] = line0;
							m_srcLines.insert(hintSrcLine + 1, line1);
							m_srcLineStarts.insert(hintSrcLine + 1, start1);
							for( int k = hintSrcLine + 2; k < nLines; ++k )
								m_srcLineStarts[k] += deltaChars;
							m_srcTotalChars = newTotalChars;
							m_lastMarkdownDirty = true;
							mgr.setLineType(hintSrcLine, type0);
							mgr.setLineType(hintSrcLine + 1, type1);
							if( outHeadingsChanged )
								*outHeadingsChanged = (oldWasHeading || type0 == LineMgr::LT_HEADING || type1 == LineMgr::LT_HEADING);
							std::vector<RichBlock> rep;
							rep.reserve(2);
							rep.push_back(std::move(blk0));
							rep.push_back(std::move(blk1));
							replaceBlocksRange(bi, 1, std::move(rep), +1, deltaChars);
							return;
						}
					}
				}
			}
		}
	}

	//	Fast Path C: 2行統合（Backspace / Delete による改行削除：行数 -1）
	if( nLines == prevLines - 1 && hintSrcLine + 1 < prevLines ) {
		const int bi0 = findUniqueBlockForLine(hintSrcLine);
		const int bi1 = (bi0 >= 0 && bi0 + 1 < static_cast<int>(curBlocks.size())) ? (bi0 + 1) : -1;
		if( bi0 >= 0 && bi1 >= 0
			&& isSimpleBlock(curBlocks[static_cast<size_t>(bi0)], hintSrcLine)
			&& isSimpleBlock(curBlocks[static_cast<size_t>(bi1)], hintSrcLine + 1)
			&& !hasIndentedContinuationAfter(hintSrcLine + 1) )
		{
			const QString mergedLine = getRawLine(hintSrcLine);
			if( isSafeSimpleLine(m_srcLines[hintSrcLine])
				&& isSafeSimpleLine(m_srcLines[hintSrcLine + 1])
				&& isSafeSimpleLine(mergedLine) )
			{
				const bool oldWasHeading = (curBlocks[static_cast<size_t>(bi0)].blockStyle.headingLevel > 0)
					|| (curBlocks[static_cast<size_t>(bi1)].blockStyle.headingLevel > 0);
				if( !(oldWasHeading && (m_hasToc || m_hasHeadingAutoNum)) ) {
					const int deltaChars = newTotalChars - m_srcTotalChars;
					const int expectedDelta = static_cast<int>(mergedLine.size())
						- (static_cast<int>(m_srcLines[hintSrcLine].size()) + 1 + static_cast<int>(m_srcLines[hintSrcLine + 1].size()));
					if( deltaChars == expectedDelta ) {
						LineMgr::LineType newType = LineMgr::LT_BODY;
						RichBlock blk0 = buildSingleLineBlock(hintSrcLine, mergedLine, m_srcLineStarts[hintSrcLine], newType);
						if( blk0.blockStyle.headingLevel != 1 ) {
							m_srcLines[hintSrcLine] = mergedLine;
							m_srcLines.removeAt(hintSrcLine + 1);
							m_srcLineStarts.removeAt(hintSrcLine + 1);
							for( int k = hintSrcLine + 1; k < nLines; ++k )
								m_srcLineStarts[k] += deltaChars;
							m_srcTotalChars = newTotalChars;
							m_lastMarkdownDirty = true;
							mgr.setLineType(hintSrcLine, newType);
							if( outHeadingsChanged )
								*outHeadingsChanged = (oldWasHeading || newType == LineMgr::LT_HEADING);
							std::vector<RichBlock> rep;
							rep.push_back(std::move(blk0));
							replaceBlocksRange(bi0, 2, std::move(rep), -1, deltaChars);
							return;
						}
					}
				}
			}
		}
	}

	//	Fast Path D: 複数行挿入（複数行ペースト等：行数 +added）
	if( nLines > prevLines + 1 ) {
		const int added = nLines - prevLines;
		const int bi = findUniqueBlockForLine(hintSrcLine);
		if( bi >= 0 && hintSrcLine + added < nLines
			&& isSimpleBlock(curBlocks[static_cast<size_t>(bi)], hintSrcLine)
			&& isSafeSimpleLine(m_srcLines[hintSrcLine])
			&& !hasIndentedContinuationAfter(hintSrcLine + added + 1) )
		{
			const bool oldWasHeading = (curBlocks[static_cast<size_t>(bi)].blockStyle.headingLevel > 0);
			if( !(oldWasHeading && (m_hasToc || m_hasHeadingAutoNum)) ) {
				QStringList newSeg;
				newSeg.reserve(added + 1);
				int newSegChars = 0;
				bool allSafe = true;
				for( int k = 0; k <= added; ++k ) {
					QString s = getRawLine(hintSrcLine + k);
					if( !isSafeSimpleLine(s) ) {
						allSafe = false;
						break;
					}
					newSegChars += static_cast<int>(s.size());
					newSeg.append(std::move(s));
				}
				if( allSafe ) {
					const int deltaChars = newTotalChars - m_srcTotalChars;
					const int expectedDelta = newSegChars + added - static_cast<int>(m_srcLines[hintSrcLine].size());
					if( deltaChars == expectedDelta ) {
						std::vector<RichBlock> rep;
						rep.reserve(static_cast<size_t>(added + 1));
						QVector<LineMgr::LineType> newTypes;
						newTypes.reserve(added + 1);
						QVector<int> segStarts;
						segStarts.reserve(added + 1);
						int curStart = m_srcLineStarts[hintSrcLine];
						bool anyH1 = false;
						bool anyHeading = oldWasHeading;
						for( int k = 0; k <= added; ++k ) {
							LineMgr::LineType lt = LineMgr::LT_BODY;
							RichBlock b = buildSingleLineBlock(hintSrcLine + k, newSeg[k], curStart, lt);
							if( b.blockStyle.headingLevel == 1 ) {
								anyH1 = true;
								break;
							}
							if( lt == LineMgr::LT_HEADING )
								anyHeading = true;
							segStarts.append(curStart);
							newTypes.append(lt);
							curStart += static_cast<int>(newSeg[k].size()) + 1;
							rep.push_back(std::move(b));
						}
						if( !anyH1 ) {
							QStringList updatedLines;
							updatedLines.reserve(nLines);
							for( int k = 0; k < hintSrcLine; ++k )
								updatedLines.append(m_srcLines[k]);
							for( int k = 0; k <= added; ++k )
								updatedLines.append(newSeg[k]);
							for( int k = hintSrcLine + 1; k < prevLines; ++k )
								updatedLines.append(m_srcLines[k]);
							m_srcLines = std::move(updatedLines);

							QVector<int> updatedStarts;
							updatedStarts.reserve(nLines);
							for( int k = 0; k < hintSrcLine; ++k )
								updatedStarts.append(m_srcLineStarts[k]);
							for( int k = 0; k <= added; ++k )
								updatedStarts.append(segStarts[k]);
							for( int k = hintSrcLine + 1; k < prevLines; ++k )
								updatedStarts.append(m_srcLineStarts[k] + deltaChars);
							m_srcLineStarts = std::move(updatedStarts);

							m_srcTotalChars = newTotalChars;
							m_lastMarkdownDirty = true;
							for( int k = 0; k <= added; ++k )
								mgr.setLineType(hintSrcLine + k, newTypes[k]);
							if( outHeadingsChanged )
								*outHeadingsChanged = anyHeading;
							replaceBlocksRange(bi, 1, std::move(rep), +added, deltaChars);
							return;
						}
					}
				}
			}
		}
	}

	//	Fast Path E: 複数行削除（範囲選択削除・カット等：行数 -removed）
	if( nLines < prevLines - 1 ) {
		const int removed = prevLines - nLines;
		const int bi0 = findUniqueBlockForLine(hintSrcLine);
		if( bi0 >= 0 && hintSrcLine + removed < prevLines
			&& bi0 + removed < static_cast<int>(curBlocks.size()) )
		{
			bool allSimple = !hasIndentedContinuationAfter(hintSrcLine + 1);
			bool oldWasHeading = false;
			int oldSegChars = 0;
			for( int k = 0; allSimple && k <= removed; ++k ) {
				const RichBlock &b = curBlocks[static_cast<size_t>(bi0 + k)];
				if( !isSimpleBlock(b, hintSrcLine + k) || !isSafeSimpleLine(m_srcLines[hintSrcLine + k]) ) {
					allSimple = false;
					break;
				}
				if( b.blockStyle.headingLevel > 0 )
					oldWasHeading = true;
				oldSegChars += static_cast<int>(m_srcLines[hintSrcLine + k].size());
			}
			if( allSimple && !(oldWasHeading && (m_hasToc || m_hasHeadingAutoNum)) ) {
				const QString mergedLine = getRawLine(hintSrcLine);
				if( isSafeSimpleLine(mergedLine) ) {
					const int deltaChars = newTotalChars - m_srcTotalChars;
					const int expectedDelta = static_cast<int>(mergedLine.size()) - (oldSegChars + removed);
					if( deltaChars == expectedDelta ) {
						LineMgr::LineType newType = LineMgr::LT_BODY;
						RichBlock blk0 = buildSingleLineBlock(hintSrcLine, mergedLine, m_srcLineStarts[hintSrcLine], newType);
						if( blk0.blockStyle.headingLevel != 1 ) {
							QStringList updatedLines;
							updatedLines.reserve(nLines);
							for( int k = 0; k < hintSrcLine; ++k )
								updatedLines.append(m_srcLines[k]);
							updatedLines.append(mergedLine);
							for( int k = hintSrcLine + removed + 1; k < prevLines; ++k )
								updatedLines.append(m_srcLines[k]);
							m_srcLines = std::move(updatedLines);

							QVector<int> updatedStarts;
							updatedStarts.reserve(nLines);
							for( int k = 0; k <= hintSrcLine; ++k )
								updatedStarts.append(m_srcLineStarts[k]);
							for( int k = hintSrcLine + removed + 1; k < prevLines; ++k )
								updatedStarts.append(m_srcLineStarts[k] + deltaChars);
							m_srcLineStarts = std::move(updatedStarts);

							m_srcTotalChars = newTotalChars;
							m_lastMarkdownDirty = true;
							mgr.setLineType(hintSrcLine, newType);
							if( outHeadingsChanged )
								*outHeadingsChanged = (oldWasHeading || newType == LineMgr::LT_HEADING);
							std::vector<RichBlock> rep;
							rep.push_back(std::move(blk0));
							replaceBlocksRange(bi0, removed + 1, std::move(rep), -removed, deltaChars);
							return;
						}
					}
				}
			}
		}
	}

	fallbackFull();
}

void MarkdownPreview::setTableColors(const QColor &header, const QColor &zebra1, const QColor &zebra2)
{
	m_tableHeaderColor = header;
	m_tableZebraColor1 = zebra1;
	m_tableZebraColor2 = zebra2;
	if( !currentMarkdown().isEmpty() )
		setMarkdown(currentMarkdown());
	else if( viewport() )
		viewport()->update();
}

void MarkdownPreview::setBlockBgColors(const QColor &codeBg, const QColor &quoteBg)
{
	m_codeBlockBgColor = codeBg;
	m_quoteBgColor = quoteBg;
	if( !currentMarkdown().isEmpty() )
		setMarkdown(currentMarkdown());
	else if( viewport() )
		viewport()->update();
}

void MarkdownPreview::setHeadingStyle(const HeadingStyle &style, bool darkMode)
{
	m_headingStyle = style;
	m_headingDarkMode = darkMode;
	if( !currentMarkdown().isEmpty() )
		setMarkdown(currentMarkdown());
	else
		viewport()->update();
}

void MarkdownPreview::applyPageLayout()
{
	if( !effectivePageLayoutMode() ) {
		clearPageColumnsLayout();
		return;
	}
	const qreal dpiX = logicalDpiX() > 0 ? logicalDpiX() : 96.0;
	const qreal dpiY = logicalDpiY() > 0 ? logicalDpiY() : 96.0;

	QPageSize::PageSizeId psId;
	if( m_printPageSizeId >= 0 ) {
		psId = static_cast<QPageSize::PageSizeId>(m_printPageSizeId);
	} else {
		const int lang = QSettings().value(QStringLiteral("language"), 0).toInt();
		const bool isJapanese = (lang == 2)
			|| (lang == 0 && QLocale::system().language() == QLocale::Japanese);
		psId = isJapanese ? QPageSize::A4 : QPageSize::Letter;
	}
	const QSizeF mmSize = QPageSize::size(psId, QPageSize::Millimeter);
	const qreal paperWMm = m_printLandscape ? mmSize.height() : mmSize.width();
	const qreal paperHMm = m_printLandscape ? mmSize.width() : mmSize.height();
	const qreal pageW = paperWMm * dpiX / 25.4;
	const qreal pageH = paperHMm * dpiY / 25.4;
	const QMarginsF marginsPx(
		m_printMarginLeftMm * dpiX / 25.4,
		m_printMarginTopMm * dpiY / 25.4,
		m_printMarginRightMm * dpiX / 25.4,
		m_printMarginBottomMm * dpiY / 25.4);
	setPageColumnsLayout(QSizeF(pageW, pageH), marginsPx, qBound(1, m_printColumns, 4), 28.0, 24.0);
}

void MarkdownPreview::setPageLayoutMode(bool enabled)
{
	if( m_pageLayoutMode == enabled )
		return;
	m_pageLayoutMode = enabled;
	applyPageLayout();
}

void MarkdownPreview::setJustifyBody(bool enabled)
{
	if( m_justifyBody == enabled )
		return;
	m_justifyBody = enabled;
	if( !currentMarkdown().isEmpty() )
		setMarkdown(currentMarkdown());
}

void MarkdownPreview::setPrintMarginsMm(int leftMm, int rightMm, int topMm, int bottomMm)
{
	m_printMarginLeftMm = leftMm;
	m_printMarginRightMm = rightMm;
	m_printMarginTopMm = topMm;
	m_printMarginBottomMm = bottomMm;
	if( effectivePageLayoutMode() )
		applyPageLayout();
}

void MarkdownPreview::setPrintPageFormat(int pageSizeId, bool landscape)
{
	m_printPageSizeId = pageSizeId;
	m_printLandscape = landscape;
	if( effectivePageLayoutMode() )
		applyPageLayout();
}

void MarkdownPreview::setPrintColumns(int columns)
{
	const int clamped = qBound(1, columns, 4);
	if( m_printColumns == clamped )
		return;
	m_printColumns = clamped;
	if( effectivePageLayoutMode() )
		applyPageLayout();
}

void MarkdownPreview::setPrintHeaderFooter(const PrintHeaderFooter &hf)
{
	m_printHF = hf;
}

void MarkdownPreview::scrollToSourceLine(int srcLine, qreal subLineFrac)
{
	QScrollBar *sb = verticalScrollBar();
	if( !sb )
		return;
	const auto &blks = blocks();
	if( blks.empty() )
		return;
	const qreal frac = qBound(0.0, subLineFrac, 1.0);

	int prevIdx = -1;
	int nextIdx = -1;
	int hitIdx = -1;

	for( int bi = 0; bi < static_cast<int>(blks.size()); ++bi ) {
		const RichBlock &blk = blks[static_cast<size_t>(bi)];
		if( blk.srcStartLine < 0 )
			continue;
		const int sLn = blk.srcStartLine;
		const int eLn = (blk.srcEndLine >= sLn) ? blk.srcEndLine : sLn;
		if( srcLine >= sLn && srcLine <= eLn ) {
			hitIdx = bi;
			break;
		}
		if( eLn < srcLine ) {
			prevIdx = bi;
		} else if( sLn > srcLine ) {
			nextIdx = bi;
			break;
		}
	}

	const int needIdx = (hitIdx >= 0) ? hitIdx : ((nextIdx >= 0) ? nextIdx : prevIdx);
	if( needIdx >= 0 )
		ensureLayoutToBlock(needIdx + 8);

	const RichBlock *prevBlk = (prevIdx >= 0) ? &blks[static_cast<size_t>(prevIdx)] : nullptr;
	const RichBlock *nextBlk = (nextIdx >= 0) ? &blks[static_cast<size_t>(nextIdx)] : nullptr;
	const RichBlock *hitBlk = (hitIdx >= 0) ? &blks[static_cast<size_t>(hitIdx)] : nullptr;

	qreal targetY = 0.0;
	if( hitBlk ) {
		const int sLn = hitBlk->srcStartLine;
		const int eLn = (hitBlk->srcEndLine >= sLn) ? hitBlk->srcEndLine : sLn;
		const qreal h = qMax(0.0, hitBlk->maxY - hitBlk->minY);
		if( eLn > sLn ) {
			const qreal t = qBound(0.0, (static_cast<qreal>(srcLine - sLn) + frac) / static_cast<qreal>(eLn - sLn + 1), 1.0);
			targetY = hitBlk->minY + h * t;
		} else {
			targetY = hitBlk->minY + h * frac;
		}
	} else if( prevBlk && nextBlk ) {
		const int pLn = (prevBlk->srcEndLine >= prevBlk->srcStartLine) ? prevBlk->srcEndLine : prevBlk->srcStartLine;
		const int nLn = nextBlk->srcStartLine;
		const qreal t = (nLn > pLn) ? qBound(0.0, static_cast<qreal>(srcLine - pLn) / static_cast<qreal>(nLn - pLn), 1.0) : 0.0;
		//	2段組で次ブロックが同ページの別段（Y が戻る）の場合は補間せず直前ブロック位置を使う
		if( nextBlk->minY >= prevBlk->minY )
			targetY = prevBlk->minY + (nextBlk->minY - prevBlk->minY) * t;
		else
			targetY = prevBlk->minY;
	} else if( prevBlk ) {
		targetY = prevBlk->maxY;
	} else if( nextBlk ) {
		targetY = nextBlk->minY;
	}

	const int val = qRound(targetY * zoomScale());
	sb->setValue(qBound(sb->minimum(), val, sb->maximum()));
}

bool MarkdownPreview::jumpToHeadingAnchor(const QString &anchor)
{
	QString target = anchor.trimmed();
	if( target.startsWith(QChar('#')) )
		target = target.mid(1);
	target = QUrl::fromPercentEncoding(target.toUtf8()).trimmed();
	if( target.isEmpty() )
		return false;

	auto normalizeAnchor = [](QString s) -> QString {
		s.replace(QChar::LineSeparator, QChar(' '));
		return s.simplified().toLower();
	};
	const QString normTarget = normalizeAnchor(target);
	const auto &blks = blocks();
	int matchBi = -1;
	for( int bi = 0; bi < static_cast<int>(blks.size()); ++bi ) {
		const RichBlock &blk = blks[static_cast<size_t>(bi)];
		if( blk.blockStyle.headingLevel < 1 )
			continue;
		if( normalizeAnchor(blk.displayText) == normTarget ) {
			matchBi = bi;
			break;
		}
	}
	if( matchBi < 0 )
		return false;

	const int fromPos = currentSrcPos();
	const RichBlock &dstBlk = blks[static_cast<size_t>(matchBi)];
	if( dstBlk.srcStartLine >= 0 )
		scrollToSourceLine(dstBlk.srcStartLine, 0.0);
	setRichCursor(firstCursorInBlock(matchBi), false, true);
	const int toPos = currentSrcPos();
	if( m_onAnchorJumped )
		m_onAnchorJumped(fromPos, toPos);
	return true;
}

void MarkdownPreview::onLinkClicked(const QString &href)
{
	const QString trimmed = href.trimmed();
	if( trimmed.isEmpty() )
		return;
	if( trimmed.startsWith(QChar('#')) ) {
		jumpToHeadingAnchor(trimmed);
		return;
	}
	QUrl url(trimmed);
	if( url.isRelative() && baseUrl().isValid() )
		url = baseUrl().resolved(url);
	if( url.isValid() )
		QDesktopServices::openUrl(url);
}

bool MarkdownPreview::canDropText() const
{
	return !isReadOnly() && static_cast<bool>(m_onEdit);
}

void MarkdownPreview::onTextDropped(const RichCursorPos &dropPos, const QString &text, bool isMoveFromSelf,
                                    const RichCursorPos &dragStart, const RichCursorPos &dragEnd)
{
	if( isReadOnly() || !m_onEdit || text.isEmpty() )
		return;
	const int dropSrc = dropPos.isValid() ? richCursorToSrcPos(dropPos, true) : 0;
	if( isMoveFromSelf ) {
		int selS = richCursorToSrcPos(dragStart, false);
		int selE = richCursorToSrcPos(dragEnd, true);
		if( selE < selS )
			std::swap(selS, selE);
		if( dropSrc >= selS && dropSrc <= selE )
			return;
		//	移動ドロップを 1 回の置換にまとめて Undo が 2 手に分裂しないようにする
		const QString &md = currentMarkdown();
		const int mdLen = static_cast<int>(md.size());
		const int cSelS = qBound(0, selS, mdLen);
		const int cSelE = qBound(cSelS, selE, mdLen);
		const int cDrop = qBound(0, dropSrc, mdLen);
		if( cDrop > cSelE ) {
			const QString combined = md.mid(cSelE, cDrop - cSelE) + text;
			m_onEdit(cSelS, cDrop, combined);
		} else {
			const QString combined = text + md.mid(cDrop, cSelS - cDrop);
			m_onEdit(cDrop, cSelE, combined);
		}
		return;
	}
	m_onEdit(dropSrc, dropSrc, text);
}

void MarkdownPreview::onDraggedOutMove(const RichCursorPos &dragStart, const RichCursorPos &dragEnd)
{
	if( isReadOnly() || !m_onEdit )
		return;
	int selS = richCursorToSrcPos(dragStart, false);
	int selE = richCursorToSrcPos(dragEnd, true);
	if( selE < selS )
		std::swap(selS, selE);
	if( selS < selE )
		m_onEdit(selS, selE, QString());
}

void MarkdownPreview::onImeCommit(const QString &commit, int replacementStart, int replacementLength)
{
	if( isReadOnly() || !m_onEdit )
		return;
	const auto &blks = blocks();
	int srcStart = 0;
	int srcEnd = 0;
	if( replacementLength > 0 && !blks.empty() && richCursor().isValid() ) {
		const RichCursorPos cur = richCursor();
		const QString *dispPtr = cursorTextAt(cur);
		const int dispLen = dispPtr ? static_cast<int>(dispPtr->size()) : 0;
		const int pStart = qBound(0, cur.charIndex + replacementStart, dispLen);
		const int pEnd = qBound(pStart, pStart + replacementLength, dispLen);
		srcStart = richCursorToSrcPos({cur.blockIndex, cur.subIndex, pStart}, false);
		srcEnd = richCursorToSrcPos({cur.blockIndex, cur.subIndex, pEnd}, true);
		if( srcEnd < srcStart )
			std::swap(srcStart, srcEnd);
	} else if( hasSelection() ) {
		RichCursorPos a = richAnchor();
		RichCursorPos b = richCursor();
		if( b < a )
			std::swap(a, b);
		srcStart = richCursorToSrcPos(a, false);
		srcEnd = richCursorToSrcPos(b, true);
		if( srcEnd < srcStart )
			std::swap(srcStart, srcEnd);
	} else {
		srcStart = richCursor().isValid() ? richCursorToSrcPos(richCursor(), true) : 0;
		srcEnd = srcStart;
	}
	if( !commit.isEmpty() || srcEnd > srcStart )
		m_onEdit(srcStart, srcEnd, commit);
}

bool MarkdownPreview::topSourceLine(int &outLine, qreal &outFrac) const
{
	outLine = 0;
	outFrac = 0.0;
	const auto &blks = blocks();
	if( blks.empty() )
		return false;

	const QScrollBar *sb = verticalScrollBar();
	const qreal scale = zoomScale();
	const qreal topY = (sb && scale > 0.0) ? (static_cast<qreal>(sb->value()) / scale) : 0.0;

	const RichBlock *hitBlk = nullptr;
	const RichBlock *lastValid = nullptr;
	for( const RichBlock &blk : blks ) {
		if( blk.srcStartLine < 0 || blk.maxY < blk.minY )
			continue;
		lastValid = &blk;
		if( blk.maxY >= topY ) {
			hitBlk = &blk;
			break;
		}
	}
	if( !hitBlk )
		hitBlk = lastValid;
	if( !hitBlk )
		return false;

	const int sLn = hitBlk->srcStartLine;
	const int eLn = (hitBlk->srcEndLine >= sLn) ? hitBlk->srcEndLine : sLn;
	const qreal h = hitBlk->maxY - hitBlk->minY;
	if( topY <= hitBlk->minY || h <= 0.5 ) {
		outLine = sLn;
		outFrac = 0.0;
		return true;
	}
	const qreal t = qBound(0.0, (topY - hitBlk->minY) / h, 0.999);
	if( eLn > sLn ) {
		const qreal pos = static_cast<qreal>(sLn) + t * static_cast<qreal>(eLn - sLn + 1);
		outLine = qBound(sLn, static_cast<int>(pos), eLn);
		outFrac = qBound(0.0, pos - static_cast<qreal>(outLine), 0.999);
	} else {
		outLine = sLn;
		outFrac = t;
	}
	return true;
}

namespace {
int computeMarkdownLinePrefixLen(const QString &rawLine, const RichBlock &blk)
{
	const qsizetype len = rawLine.size();
	qsizetype p = 0;
	if( blk.blockStyle.headingLevel >= 1 ) {
		while( p < len && p < 3 && rawLine[p] == QChar(' ') ) ++p;
		while( p < len && rawLine[p] == QChar('#') ) ++p;
		while( p < len && (rawLine[p] == QChar(' ') || rawLine[p] == QChar('\t')) ) ++p;
		return static_cast<int>(p);
	}
	if( blk.blockStyle.listMarker == RichListMarker::CheckboxUnchecked
		|| blk.blockStyle.listMarker == RichListMarker::CheckboxChecked )
	{
		while( p < len && (rawLine[p] == QChar(' ') || rawLine[p] == QChar('\t')) ) ++p;
		if( p + 6 <= len ) p += 6;
		return static_cast<int>(p);
	}
	if( blk.blockStyle.listMarker == RichListMarker::Disc
		|| blk.blockStyle.listMarker == RichListMarker::Circle
		|| blk.blockStyle.listMarker == RichListMarker::Square )
	{
		while( p < len && (rawLine[p] == QChar(' ') || rawLine[p] == QChar('\t')) ) ++p;
		if( p < len && (rawLine[p] == QChar('-') || rawLine[p] == QChar('*') || rawLine[p] == QChar('+')) ) {
			++p;
			while( p < len && (rawLine[p] == QChar(' ') || rawLine[p] == QChar('\t')) ) ++p;
		}
		return static_cast<int>(p);
	}
	if( blk.blockStyle.listMarker == RichListMarker::Ordered ) {
		while( p < len && (rawLine[p] == QChar(' ') || rawLine[p] == QChar('\t')) ) ++p;
		while( p < len && rawLine[p].isDigit() ) ++p;
		if( p < len && (rawLine[p] == QChar('.') || rawLine[p] == QChar(')')) ) ++p;
		while( p < len && (rawLine[p] == QChar(' ') || rawLine[p] == QChar('\t')) ) ++p;
		return static_cast<int>(p);
	}
	if( blk.blockStyle.leftBarWidth > 0.0 ) {
		while( p < len && p < 3 && rawLine[p] == QChar(' ') ) ++p;
		if( p < len && rawLine[p] == QChar('>') ) {
			++p;
			if( p < len && rawLine[p] == QChar(' ') ) ++p;
		}
		return static_cast<int>(p);
	}
	const QStringView rest = QStringView(rawLine).trimmed();
	if( rest.startsWith(u"::subtitle", Qt::CaseInsensitive) ) {
		const qsizetype ix = rawLine.indexOf(QStringLiteral("::subtitle"), 0, Qt::CaseInsensitive);
		if( ix >= 0 ) {
			p = ix + 10;
			while( p < len && (rawLine[p] == QChar(' ') || rawLine[p] == QChar('\t')) ) ++p;
			return static_cast<int>(p);
		}
	}
	if( rest.startsWith(u"::author", Qt::CaseInsensitive) ) {
		const qsizetype ix = rawLine.indexOf(QStringLiteral("::author"), 0, Qt::CaseInsensitive);
		if( ix >= 0 ) {
			p = ix + 8;
			while( p < len && (rawLine[p] == QChar(' ') || rawLine[p] == QChar('\t')) ) ++p;
			return static_cast<int>(p);
		}
	}
	return 0;
}
} // namespace

RichCursorPos MarkdownPreview::srcPosToRichCursor(int srcPos) const
{
	const auto &blks = blocks();
	if( blks.empty() || m_srcLineStarts.isEmpty() )
		return {};

	const int clampedPos = qBound(0, srcPos, m_srcTotalChars);
	auto it = std::upper_bound(m_srcLineStarts.begin(), m_srcLineStarts.end(), clampedPos);
	const int srcLine = qBound(0, static_cast<int>(it - m_srcLineStarts.begin()) - 1, static_cast<int>(m_srcLines.size()) - 1);
	const int srcCol = qMax(0, clampedPos - m_srcLineStarts[srcLine]);

	int bestBi = -1;
	int prevBi = -1;
	int nextBi = -1;
	//	srcStartLine は昇順なので二分探索で O(log N) 特定
	{
		int lo = 0;
		int hi = static_cast<int>(blks.size()) - 1;
		int cand = -1;
		while( lo <= hi ) {
			const int mid = (lo + hi) / 2;
			const int sLn = blks[static_cast<size_t>(mid)].srcStartLine;
			if( sLn < 0 ) {
				//	srcStartLine 未設定ブロックがある場合は近傍線形探索へフォールバック
				cand = -2;
				break;
			}
			if( sLn <= srcLine ) {
				cand = mid;
				lo = mid + 1;
			} else {
				hi = mid - 1;
			}
		}
		if( cand == -2 ) {
			for( int bi = 0; bi < static_cast<int>(blks.size()); ++bi ) {
				const RichBlock &blk = blks[static_cast<size_t>(bi)];
				if( blk.srcStartLine < 0 )
					continue;
				const int sLn = blk.srcStartLine;
				const int eLn = (blk.srcEndLine >= sLn) ? blk.srcEndLine : sLn;
				if( srcLine >= sLn && srcLine <= eLn ) {
					bestBi = bi;
					break;
				}
				if( eLn < srcLine )
					prevBi = bi;
				else if( sLn > srcLine && nextBi < 0 )
					nextBi = bi;
			}
		} else {
			if( cand >= 0 ) {
				const RichBlock &cb = blks[static_cast<size_t>(cand)];
				const int eLn = (cb.srcEndLine >= cb.srcStartLine) ? cb.srcEndLine : cb.srcStartLine;
				if( srcLine <= eLn )
					bestBi = cand;
				else
					prevBi = cand;
			}
			if( bestBi < 0 && cand + 1 < static_cast<int>(blks.size()) )
				nextBi = cand + 1;
		}
	}

	if( bestBi < 0 ) {
		if( prevBi >= 0 )
			return lastCursorInBlock(prevBi);
		if( nextBi >= 0 )
			return firstCursorInBlock(nextBi);
		return firstCursorInBlock(0);
	}

	auto mapSyncSpansToDisp = [](const std::vector<RichSyncSpan> &sp, int clamped, int dispLen) -> int {
		if( sp.empty() )
			return 0;
		if( clamped <= sp.front().srcPos )
			return qBound(0, sp.front().dispPos, dispLen);
		for( size_t i = 0; i < sp.size(); ++i ) {
			const RichSyncSpan &cur = sp[i];
			if( clamped >= cur.srcPos && clamped <= cur.srcPos + cur.len )
				return qBound(0, cur.dispPos + (clamped - cur.srcPos), dispLen);
			if( i + 1 < sp.size() && clamped > cur.srcPos + cur.len && clamped < sp[i + 1].srcPos )
				return qBound(0, cur.dispPos + cur.len, dispLen);
		}
		return qBound(0, sp.back().dispPos + sp.back().len, dispLen);
	};

	const RichBlock &blk = blks[static_cast<size_t>(bestBi)];

	//	テーブルブロック：最も近いセルを syncSpans / srcStartPos から特定
	if( blk.table && !blk.table->cells.empty() ) {
		int bestCell = 0;
		int bestDist = std::numeric_limits<int>::max();
		int bestDisp = 0;
		for( int ci = 0; ci < static_cast<int>(blk.table->cells.size()); ++ci ) {
			const RichTableCell &cell = blk.table->cells[static_cast<size_t>(ci)];
			const int cDispLen = static_cast<int>(cell.displayText.size());
			if( !cell.syncSpans.empty() ) {
				const int sMin = cell.syncSpans.front().srcPos;
				const int sMax = cell.syncSpans.back().srcPos + cell.syncSpans.back().len;
				const int dist = (clampedPos < sMin) ? (sMin - clampedPos) : ((clampedPos > sMax) ? (clampedPos - sMax) : 0);
				if( dist < bestDist ) {
					bestDist = dist;
					bestCell = ci;
					bestDisp = mapSyncSpansToDisp(cell.syncSpans, clampedPos, cDispLen);
					if( dist == 0 )
						break;
				}
			} else if( cell.srcStartPos >= 0 ) {
				const int dist = qAbs(clampedPos - cell.srcStartPos);
				if( dist < bestDist ) {
					bestDist = dist;
					bestCell = ci;
					bestDisp = 0;
				}
			}
		}
		return {bestBi, bestCell, bestDisp};
	}

	//	BOX ブロック：全葉ブロックから最も近いブロックを syncSpans / srcStartLine で特定
	if( blk.box ) {
		std::vector<const RichBlock *> leaves;
		std::function<void(const RichBoxData &)> collectLeaves = [&](const RichBoxData &b) {
			for( const RichBlock &hb : b.headerBlocks ) {
				if( hb.box ) collectLeaves(*hb.box);
				else leaves.push_back(&hb);
			}
			for( const auto &col : b.children ) {
				for( const RichBlock &cb : col ) {
					if( cb.box ) collectLeaves(*cb.box);
					else leaves.push_back(&cb);
				}
			}
		};
		collectLeaves(*blk.box);
		if( !leaves.empty() ) {
			int bestSub = 0;
			int bestDist = std::numeric_limits<int>::max();
			int bestDisp = 0;
			for( int si = 0; si < static_cast<int>(leaves.size()); ++si ) {
				const RichBlock &leaf = *leaves[static_cast<size_t>(si)];
				const int lDispLen = static_cast<int>(leaf.displayText.size());
				if( !leaf.syncSpans.empty() ) {
					const int sMin = leaf.syncSpans.front().srcPos;
					const int sMax = leaf.syncSpans.back().srcPos + leaf.syncSpans.back().len;
					const int dist = (clampedPos < sMin) ? (sMin - clampedPos) : ((clampedPos > sMax) ? (clampedPos - sMax) : 0);
					if( dist < bestDist ) {
						bestDist = dist;
						bestSub = si;
						bestDisp = mapSyncSpansToDisp(leaf.syncSpans, clampedPos, lDispLen);
						if( dist == 0 )
							break;
					}
				} else if( leaf.srcStartLine >= 0 && leaf.srcStartLine < m_srcLineStarts.size() ) {
					const int sStart = m_srcLineStarts[leaf.srcStartLine];
					const int sEnd = sStart + static_cast<int>(m_srcLines[leaf.srcStartLine].size());
					const int dist = (clampedPos < sStart) ? (sStart - clampedPos) : ((clampedPos > sEnd) ? (clampedPos - sEnd) : 0);
					if( dist < bestDist ) {
						bestDist = dist;
						bestSub = si;
						bestDisp = 0;
					}
				}
			}
			return {bestBi, bestSub, bestDisp};
		}
		return {bestBi, -1, 0};
	}

	//	Keisen ブロック：各行のソース開始位置から行・文字インデックスを特定
	if( blk.keisen && !blk.keisen->rawLines.isEmpty() ) {
		const RichKeisenData &kd = *blk.keisen;
		const int nRows = static_cast<int>(kd.rawLines.size());
		int bestRow = 0;
		int bestDist = std::numeric_limits<int>::max();
		int bestCol = 0;
		for( int r = 0; r < nRows && r < kd.lineStartSrcPos.size(); ++r ) {
			const int sStart = kd.lineStartSrcPos[r];
			const int rLen = static_cast<int>(kd.rawLines[r].size());
			const int sEnd = sStart + rLen;
			const int dist = (clampedPos < sStart) ? (sStart - clampedPos) : ((clampedPos > sEnd) ? (clampedPos - sEnd) : 0);
			if( dist < bestDist ) {
				bestDist = dist;
				bestRow = r;
				bestCol = qBound(0, clampedPos - sStart, rLen);
				if( dist == 0 )
					break;
			}
		}
		return {bestBi, bestRow, bestCol};
	}

	const int dispLen = static_cast<int>(blk.displayText.size());
	if( dispLen == 0 )
		return {bestBi, -1, 0};

	//	文字単位 SourceMap（syncSpans）がある場合は 1 文字単位で精密マッピング
	if( !blk.syncSpans.empty() )
		return {bestBi, -1, mapSyncSpansToDisp(blk.syncSpans, clampedPos, dispLen)};

	//	複数行ブロック（コードブロック・引用ブロック）
	const bool isCodeBlk = blk.baseCharStyle.monospace && blk.blockStyle.bgColor.isValid();
	const int sLn = blk.srcStartLine;
	const int eLn = (blk.srcEndLine >= sLn) ? blk.srcEndLine : sLn;
	if( eLn > sLn && (isCodeBlk || blk.blockStyle.leftBarWidth > 0.0) ) {
		const int targetSubLine = isCodeBlk ? (srcLine - (sLn + 1)) : (srcLine - sLn);
		if( targetSubLine < 0 )
			return {bestBi, -1, 0};
		int curSub = 0;
		int segStart = 0;
		for( int i = 0; i < dispLen && curSub < targetSubLine; ++i ) {
			if( blk.displayText[i] == QChar::LineSeparator ) {
				++curSub;
				segStart = i + 1;
			}
		}
		if( curSub < targetSubLine )
			return {bestBi, -1, dispLen};
		int segEnd = segStart;
		while( segEnd < dispLen && blk.displayText[segEnd] != QChar::LineSeparator )
			++segEnd;
		const int prefixLen = isCodeBlk ? 0 : computeMarkdownLinePrefixLen(m_srcLines[srcLine], blk);
		const int localCol = qMax(0, srcCol - prefixLen);
		return {bestBi, -1, qBound(segStart, segStart + localCol, segEnd)};
	}

	const QString &rawLine = m_srcLines[srcLine];
	const int prefixLen = computeMarkdownLinePrefixLen(rawLine, blk);
	const int bodyRawLen = qMax(0, static_cast<int>(rawLine.size()) - prefixLen);
	const int relCol = qMax(0, srcCol - prefixLen);
	int charIdx = relCol;
	if( bodyRawLen > 0 && dispLen != bodyRawLen )
		charIdx = qRound(static_cast<qreal>(relCol) * static_cast<qreal>(dispLen) / static_cast<qreal>(bodyRawLen));
	return {bestBi, -1, qBound(0, charIdx, dispLen)};
}

int MarkdownPreview::richCursorToSrcPos(const RichCursorPos &pos, bool preferInner) const
{
	const auto &blks = blocks();
	if( !pos.isValid() || blks.empty() || m_srcLineStarts.isEmpty() )
		return 0;
	const int bi = qBound(0, pos.blockIndex, static_cast<int>(blks.size()) - 1);
	const RichBlock &blk = blks[static_cast<size_t>(bi)];
	if( blk.srcStartLine < 0 || blk.srcStartLine >= m_srcLines.size() )
		return 0;

	auto mapDispToSrc = [&](const std::vector<RichSyncSpan> &sp, int ci) -> int {
		bool found = false;
		int bestDepth = 0;
		int bestSrc = 0;
		for( const RichSyncSpan &cur : sp ) {
			if( ci >= cur.dispPos && ci <= cur.dispPos + cur.len ) {
				const int candSrc = cur.srcPos + (ci - cur.dispPos);
				if( !found
					|| (preferInner ? (cur.depth > bestDepth) : (cur.depth < bestDepth)) )
				{
					found = true;
					bestDepth = cur.depth;
					bestSrc = candSrc;
				}
			}
		}
		if( found )
			return qBound(0, bestSrc, m_srcTotalChars);
		if( ci < sp.front().dispPos )
			return qBound(0, sp.front().srcPos, m_srcTotalChars);
		return qBound(0, sp.back().srcPos + sp.back().len, m_srcTotalChars);
	};

	//	テーブルセル内の逆変換
	if( blk.table && !blk.table->cells.empty() ) {
		const int si = qBound(0, (pos.subIndex >= 0) ? pos.subIndex : 0, static_cast<int>(blk.table->cells.size()) - 1);
		const RichTableCell &cell = blk.table->cells[static_cast<size_t>(si)];
		const int ci = qBound(0, pos.charIndex, static_cast<int>(cell.displayText.size()));
		if( !cell.syncSpans.empty() )
			return mapDispToSrc(cell.syncSpans, ci);
		if( cell.srcStartPos >= 0 )
			return qBound(0, cell.srcStartPos + ci, m_srcTotalChars);
		return qBound(0, m_srcLineStarts[blk.srcStartLine], m_srcTotalChars);
	}

	//	BOX 内葉ブロックの逆変換
	if( blk.box ) {
		const int si = (pos.subIndex >= 0) ? pos.subIndex : 0;
		if( const RichBlock *leaf = boxLeafBlockAt(blk, si) ) {
			const int ci = qBound(0, pos.charIndex, static_cast<int>(leaf->displayText.size()));
			if( !leaf->syncSpans.empty() )
				return mapDispToSrc(leaf->syncSpans, ci);
			if( leaf->srcStartLine >= 0 && leaf->srcStartLine < m_srcLineStarts.size() )
				return qBound(0, m_srcLineStarts[leaf->srcStartLine] + static_cast<int>(m_srcLines[leaf->srcStartLine].size()), m_srcTotalChars);
		}
		return qBound(0, m_srcLineStarts[blk.srcStartLine], m_srcTotalChars);
	}

	//	Keisen ブロック内の逆変換
	if( blk.keisen && !blk.keisen->rawLines.isEmpty() ) {
		const RichKeisenData &kd = *blk.keisen;
		const int row = qBound(0, (pos.subIndex >= 0) ? pos.subIndex : 0, static_cast<int>(kd.rawLines.size()) - 1);
		if( row < kd.lineStartSrcPos.size() && kd.lineStartSrcPos[row] >= 0 ) {
			const int ci = qBound(0, pos.charIndex, static_cast<int>(kd.rawLines[row].size()));
			return qBound(0, kd.lineStartSrcPos[row] + ci, m_srcTotalChars);
		}
		return qBound(0, m_srcLineStarts[blk.srcStartLine], m_srcTotalChars);
	}

	const int dispLen = static_cast<int>(blk.displayText.size());
	const int ci = qBound(0, pos.charIndex, dispLen);

	//	文字単位 SourceMap（syncSpans）がある場合は preferInner に応じて depth 最大/最小で逆変換
	if( !blk.syncSpans.empty() )
		return mapDispToSrc(blk.syncSpans, ci);
	const int sLn = blk.srcStartLine;
	const int eLn = qMin(static_cast<int>(m_srcLines.size()) - 1, (blk.srcEndLine >= sLn) ? blk.srcEndLine : sLn);
	const bool isCodeBlk = blk.baseCharStyle.monospace && blk.blockStyle.bgColor.isValid();

	if( eLn > sLn && (isCodeBlk || blk.blockStyle.leftBarWidth > 0.0) ) {
		int subLine = 0;
		int segStart = 0;
		for( int i = 0; i < ci; ++i ) {
			if( blk.displayText[i] == QChar::LineSeparator ) {
				++subLine;
				segStart = i + 1;
			}
		}
		const int srcLine = qBound(sLn, isCodeBlk ? (sLn + 1 + subLine) : (sLn + subLine), eLn);
		const int prefixLen = isCodeBlk ? 0 : computeMarkdownLinePrefixLen(m_srcLines[srcLine], blk);
		const int col = qBound(0, prefixLen + (ci - segStart), static_cast<int>(m_srcLines[srcLine].size()));
		return qBound(0, m_srcLineStarts[srcLine] + col, m_srcTotalChars);
	}

	const QString &rawLine = m_srcLines[sLn];
	const int prefixLen = computeMarkdownLinePrefixLen(rawLine, blk);
	const int bodyRawLen = qMax(0, static_cast<int>(rawLine.size()) - prefixLen);
	int relCol = ci;
	if( dispLen > 0 && dispLen != bodyRawLen )
		relCol = qRound(static_cast<qreal>(ci) * static_cast<qreal>(bodyRawLen) / static_cast<qreal>(dispLen));
	const int col = qBound(0, prefixLen + relCol, static_cast<int>(rawLine.size()));
	return qBound(0, m_srcLineStarts[sLn] + col, m_srcTotalChars);
}

void MarkdownPreview::setCursorFromSrcPos(int srcPos, int srcAnchor)
{
	const RichCursorPos cur = srcPosToRichCursor(srcPos);
	if( !cur.isValid() )
		return;
	if( srcAnchor >= 0 && srcAnchor != srcPos ) {
		const RichCursorPos anc = srcPosToRichCursor(srcAnchor);
		setRichSelection(anc, cur, true);
	} else {
		setRichCursor(cur, false, true);
	}
}

int MarkdownPreview::currentSrcPos() const
{
	return richCursorToSrcPos(richCursor());
}

int MarkdownPreview::currentSrcAnchor() const
{
	return hasSelection() ? richCursorToSrcPos(richAnchor()) : -1;
}

void MarkdownPreview::cutToSource()
{
	if( isReadOnly() || !m_onEdit || !hasSelection() )
		return;
	const QString sel = selectedText();
	if( !sel.isEmpty() ) {
		if( QClipboard *cb = QApplication::clipboard() )
			cb->setText(sel);
	}
	RichCursorPos a = richAnchor();
	RichCursorPos b = richCursor();
	if( b < a )
		std::swap(a, b);
	int srcStart = richCursorToSrcPos(a, false);
	int srcEnd = richCursorToSrcPos(b, true);
	if( srcEnd < srcStart )
		std::swap(srcStart, srcEnd);
	if( srcStart < srcEnd )
		m_onEdit(srcStart, srcEnd, QString());
}

void MarkdownPreview::pasteToSource()
{
	if( isReadOnly() || !m_onEdit )
		return;
	QClipboard *cb = QApplication::clipboard();
	QString text = cb ? cb->text() : QString();
	if( text.isEmpty() )
		return;
	text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	text.replace(QChar('\r'), QChar('\n'));
	int srcStart = 0;
	int srcEnd = 0;
	if( hasSelection() ) {
		RichCursorPos a = richAnchor();
		RichCursorPos b = richCursor();
		if( b < a )
			std::swap(a, b);
		srcStart = richCursorToSrcPos(a, false);
		srcEnd = richCursorToSrcPos(b, true);
		if( srcEnd < srcStart )
			std::swap(srcStart, srcEnd);
	} else {
		srcStart = richCursor().isValid() ? richCursorToSrcPos(richCursor(), true) : 0;
		srcEnd = srcStart;
	}
	m_onEdit(srcStart, srcEnd, text);
}

void MarkdownPreview::contextMenuEvent(QContextMenuEvent *event)
{
	const QPoint vpPos = viewport() ? viewport()->mapFromGlobal(event->globalPos()) : event->pos();
	const QPointF logPt = viewportToLogical(QPointF(vpPos));
	const QString linkHref = linkHrefAtLogicalPos(logPt);

	QPointer<MarkdownPreview> self(this);
	QPointer<QMenu> menu(new QMenu(this));

	QAction *actOpenLink = nullptr;
	QAction *actCopyLink = nullptr;
	if( !linkHref.isEmpty() ) {
		actOpenLink = menu->addAction(tr("Open &Link"));
		actCopyLink = menu->addAction(tr("Copy Link &Address"));
		menu->addSeparator();
	}

	QAction *actUndo = menu->addAction(tr("&Undo"));
	actUndo->setShortcut(QKeySequence::Undo);
	actUndo->setEnabled(!isReadOnly() && static_cast<bool>(m_onUndoRedo));

	QAction *actRedo = menu->addAction(tr("&Redo"));
	actRedo->setShortcut(QKeySequence::Redo);
	actRedo->setEnabled(!isReadOnly() && static_cast<bool>(m_onUndoRedo));

	menu->addSeparator();

	const bool canEdit = !isReadOnly() && static_cast<bool>(m_onEdit);
	const bool hasSel = hasSelection();
	const bool canPaste = canEdit && QApplication::clipboard() && !QApplication::clipboard()->text().isEmpty();

	QAction *actCut = menu->addAction(tr("Cu&t"));
	actCut->setShortcut(QKeySequence::Cut);
	actCut->setEnabled(canEdit && hasSel);

	QAction *actCopy = menu->addAction(tr("&Copy"));
	actCopy->setShortcut(QKeySequence::Copy);
	actCopy->setEnabled(hasSel);

	QAction *actPaste = menu->addAction(tr("&Paste"));
	actPaste->setShortcut(QKeySequence::Paste);
	actPaste->setEnabled(canPaste);

	QAction *actDelete = menu->addAction(tr("&Delete"));
	actDelete->setEnabled(canEdit && hasSel);

	menu->addSeparator();

	QAction *actSelectAll = menu->addAction(tr("Select &All"));
	actSelectAll->setShortcut(QKeySequence::SelectAll);
	actSelectAll->setEnabled(!blocks().empty());

	QAction *chosen = menu->exec(event->globalPos());
	if( menu )
		delete menu;
	if( !self || !chosen )
		return;

	if( chosen == actOpenLink ) {
		self->onLinkClicked(linkHref);
	} else if( chosen == actCopyLink ) {
		if( QClipboard *cb = QApplication::clipboard() )
			cb->setText(linkHref);
	} else if( chosen == actUndo ) {
		if( self->m_onUndoRedo )
			self->m_onUndoRedo(false);
	} else if( chosen == actRedo ) {
		if( self->m_onUndoRedo )
			self->m_onUndoRedo(true);
	} else if( chosen == actCut ) {
		self->cutToSource();
	} else if( chosen == actCopy ) {
		self->copy();
	} else if( chosen == actPaste ) {
		self->pasteToSource();
	} else if( chosen == actDelete ) {
		if( self->hasSelection() && self->m_onEdit ) {
			RichCursorPos a = self->richAnchor();
			RichCursorPos b = self->richCursor();
			if( b < a )
				std::swap(a, b);
			int s = self->richCursorToSrcPos(a, false);
			int e = self->richCursorToSrcPos(b, true);
			if( e < s )
				std::swap(s, e);
			if( s < e )
				self->m_onEdit(s, e, QString());
		}
	} else if( chosen == actSelectAll ) {
		self->selectAll();
	}
}

bool MarkdownPreview::focusNextPrevChild(bool next)
{
	if( !isReadOnly() && m_onIndent )
		return false;
	return RichTextEdit::focusNextPrevChild(next);
}

void MarkdownPreview::keyPressEvent(QKeyEvent *event)
{
	const Qt::KeyboardModifiers mods = event->modifiers();
	const bool ctrl = (mods & Qt::ControlModifier) != 0;
	const bool alt = (mods & Qt::AltModifier) != 0;
	const bool shift = (mods & Qt::ShiftModifier) != 0;

	if( ctrl && !alt && !shift && event->key() == Qt::Key_0 && m_onZoomChange ) {
		m_onZoomChange(0);
		event->accept();
		return;
	}

	if( !isReadOnly() && m_onIndent && !ctrl && !alt ) {
		if( event->key() == Qt::Key_Tab ) {
			m_onIndent(shift);
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Backtab ) {
			m_onIndent(true);
			event->accept();
			return;
		}
	}

	if( !isReadOnly() && m_onUndoRedo ) {
		if( event->matches(QKeySequence::Undo) ) {
			m_onUndoRedo(false);
			event->accept();
			return;
		}
		if( event->matches(QKeySequence::Redo) ) {
			m_onUndoRedo(true);
			event->accept();
			return;
		}
	}

	if( !isReadOnly() && m_onEdit ) {
		if( event->matches(QKeySequence::Cut)
			|| (ctrl && !alt && event->key() == Qt::Key_X)
			|| (shift && !ctrl && !alt && event->key() == Qt::Key_Delete) )
		{
			cutToSource();
			event->accept();
			return;
		}
		if( event->matches(QKeySequence::Paste)
			|| (ctrl && !alt && event->key() == Qt::Key_V)
			|| (shift && !ctrl && !alt && event->key() == Qt::Key_Insert) )
		{
			pasteToSource();
			event->accept();
			return;
		}
		const auto &blks = blocks();

		auto prevCharInBlock = [](const QString &s, int pos) -> int {
			if( pos <= 0 )
				return 0;
			--pos;
			if( pos > 0 && s.at(pos).isLowSurrogate() && s.at(pos - 1).isHighSurrogate() )
				--pos;
			return pos;
		};
		auto nextCharInBlock = [](const QString &s, int pos) -> int {
			const int len = static_cast<int>(s.size());
			if( pos >= len )
				return len;
			if( pos + 1 < len && s.at(pos).isHighSurrogate() && s.at(pos + 1).isLowSurrogate() )
				return pos + 2;
			return pos + 1;
		};
		auto expectedEntityLen = [](QChar ch) -> int {
			switch( ch.unicode() ) {
			case 0x00A0: return 6;	//	&nbsp;
			case '&':    return 5;	//	&amp;
			case '"':    return 6;	//	&quot;
			case '\'':   return 6;	//	&apos;
			case '<':    return 4;	//	&lt;
			case '>':    return 4;	//	&gt;
			default:     return 0;
			}
		};
		auto isHtmlBrSpan = [&](QChar ch, int sStart, int sEnd) -> bool {
			if( ch != QChar::LineSeparator || sStart < 0 || sEnd <= sStart || (sEnd - sStart) > 12 )
				return false;
			const QString &md = currentMarkdown();
			if( sEnd > static_cast<int>(md.size()) )
				return false;
			const QString sub = md.mid(sStart, sEnd - sStart).trimmed();
			return sub.startsWith(QStringLiteral("<br"), Qt::CaseInsensitive) && sub.endsWith(QChar('>'));
		};
		auto selectionSrcRange = [&](int &outStart, int &outEnd) -> bool {
			if( !hasSelection() )
				return false;
			RichCursorPos a = richAnchor();
			RichCursorPos b = richCursor();
			if( b < a )
				std::swap(a, b);
			outStart = richCursorToSrcPos(a, false);
			outEnd = richCursorToSrcPos(b, true);
			if( outEnd < outStart )
				std::swap(outStart, outEnd);
			return true;
		};

		if( event->key() == Qt::Key_Backspace ) {
			int selStart = 0, selEnd = 0;
			if( selectionSrcRange(selStart, selEnd) ) {
				if( selStart < selEnd )
					m_onEdit(selStart, selEnd, QString());
			} else if( !blks.empty() && richCursor().isValid() ) {
				const RichCursorPos cur = richCursor();
				const QString *dispPtr = cursorTextAt(cur);
				if( dispPtr && cur.charIndex > 0 ) {
					const QString &disp = *dispPtr;
					const int prevCi = prevCharInBlock(disp, cur.charIndex);
					const RichCursorPos prevPos{cur.blockIndex, cur.subIndex, prevCi};
					const int srcEnd = richCursorToSrcPos(cur, true);
					const int prevSrc = richCursorToSrcPos(prevPos, false);
					const QChar prevCh = (prevCi < disp.size()) ? disp.at(prevCi) : QChar();
					const int entLen = expectedEntityLen(prevCh);
					const bool isEntity = (entLen > 0 && srcEnd >= entLen && (srcEnd - prevSrc) >= entLen);
					int srcStart = isEntity ? (srcEnd - entLen) : prevSrc;
					if( srcStart >= srcEnd && srcEnd > 0 )
						srcStart = srcEnd - (cur.charIndex - prevCi);
					if( srcStart < 0 )
						srcStart = 0;
					//	1文字削除でリンクURLや画像記法等の構文を広範囲に跨ぐ誤削除を防止（HTML実体参照・<br/>タグは許可）
					if( srcStart < srcEnd && ((srcEnd - srcStart) <= 4 || isEntity || isHtmlBrSpan(prevCh, srcStart, srcEnd)) )
						m_onEdit(srcStart, srcEnd, QString());
				} else if( cur.subIndex > 0 && blks[static_cast<size_t>(cur.blockIndex)].keisen ) {
					const RichCursorPos prevPos{cur.blockIndex, cur.subIndex - 1, static_cast<int>(blks[static_cast<size_t>(cur.blockIndex)].keisen->rawLines[cur.subIndex - 1].size())};
					const int srcEnd = richCursorToSrcPos(cur, true);
					int srcStart = richCursorToSrcPos(prevPos, false);
					if( srcStart >= srcEnd && srcEnd > 0 )
						srcStart = srcEnd - 1;
					if( srcStart < srcEnd && (srcEnd - srcStart) <= 4 )
						m_onEdit(srcStart, srcEnd, QString());
				} else if( cur.subIndex < 0 && cur.blockIndex > 0 ) {
					const RichCursorPos prevPos = lastCursorInBlock(cur.blockIndex - 1);
					const int srcEnd = richCursorToSrcPos(cur, true);
					int srcStart = richCursorToSrcPos(prevPos, false);
					if( srcStart >= srcEnd && srcEnd > 0 )
						srcStart = srcEnd - 1;
					if( srcStart < srcEnd && (srcEnd - srcStart) <= 4 )
						m_onEdit(srcStart, srcEnd, QString());
				}
			}
			event->accept();
			return;
		}

		if( event->key() == Qt::Key_Delete ) {
			int selStart = 0, selEnd = 0;
			if( selectionSrcRange(selStart, selEnd) ) {
				if( selStart < selEnd )
					m_onEdit(selStart, selEnd, QString());
			} else if( !blks.empty() && richCursor().isValid() ) {
				const RichCursorPos cur = richCursor();
				const QString *dispPtr = cursorTextAt(cur);
				const int dispLen = dispPtr ? static_cast<int>(dispPtr->size()) : 0;
				if( dispPtr && cur.charIndex < dispLen ) {
					const QString &disp = *dispPtr;
					const int nextCi = nextCharInBlock(disp, cur.charIndex);
					const RichCursorPos nextPos{cur.blockIndex, cur.subIndex, nextCi};
					const int srcStart = richCursorToSrcPos(cur, false);
					int srcEnd = richCursorToSrcPos(nextPos, true);
					const QChar curCh = disp.at(cur.charIndex);
					const int entLen = expectedEntityLen(curCh);
					const bool isEntity = (entLen > 0 && (srcEnd - srcStart) >= entLen);
					if( isEntity )
						srcEnd = srcStart + entLen;
					if( srcEnd <= srcStart && srcStart < m_srcTotalChars )
						srcEnd = qMin(m_srcTotalChars, srcStart + (nextCi - cur.charIndex));
					if( srcStart < srcEnd && ((srcEnd - srcStart) <= 4 || isEntity || isHtmlBrSpan(curCh, srcStart, srcEnd)) )
						m_onEdit(srcStart, srcEnd, QString());
				} else if( cur.subIndex >= 0 && blks[static_cast<size_t>(cur.blockIndex)].keisen
					&& cur.subIndex + 1 < blks[static_cast<size_t>(cur.blockIndex)].keisen->rawLines.size() )
				{
					const RichCursorPos nextPos{cur.blockIndex, cur.subIndex + 1, 0};
					const int srcStart = richCursorToSrcPos(cur, false);
					int srcEnd = richCursorToSrcPos(nextPos, true);
					if( srcEnd <= srcStart && srcStart < m_srcTotalChars )
						srcEnd = srcStart + 1;
					if( srcStart < srcEnd && (srcEnd - srcStart) <= 4 )
						m_onEdit(srcStart, srcEnd, QString());
				} else if( cur.subIndex < 0 && cur.blockIndex + 1 < static_cast<int>(blks.size()) ) {
					const RichCursorPos nextPos = firstCursorInBlock(cur.blockIndex + 1);
					const int srcStart = richCursorToSrcPos(cur, false);
					int srcEnd = richCursorToSrcPos(nextPos, true);
					if( srcEnd <= srcStart && srcStart < m_srcTotalChars )
						srcEnd = srcStart + 1;
					if( srcStart < srcEnd && (srcEnd - srcStart) <= 4 )
						m_onEdit(srcStart, srcEnd, QString());
				}
			}
			event->accept();
			return;
		}

		if( !ctrl && !alt && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) ) {
			int srcStart = 0, srcEnd = 0;
			if( !selectionSrcRange(srcStart, srcEnd) ) {
				srcStart = richCursor().isValid() ? richCursorToSrcPos(richCursor(), true) : 0;
				srcEnd = srcStart;
			}
			const bool inTableCell = !blks.empty() && richCursor().isValid()
				&& richCursor().blockIndex >= 0 && richCursor().blockIndex < static_cast<int>(blks.size())
				&& blks[static_cast<size_t>(richCursor().blockIndex)].table != nullptr;
			m_onEdit(srcStart, srcEnd, inTableCell ? QStringLiteral(":br:") : QStringLiteral("\n"));
			event->accept();
			return;
		}

		const QString txt = event->text();
		if( !ctrl && !alt && !txt.isEmpty() && txt[0] >= QChar(0x20) && txt[0] != QChar(0x7f) ) {
			int srcStart = 0, srcEnd = 0;
			if( !selectionSrcRange(srcStart, srcEnd) ) {
				srcStart = richCursor().isValid() ? richCursorToSrcPos(richCursor(), true) : 0;
				srcEnd = srcStart;
			}
			m_onEdit(srcStart, srcEnd, txt);
			event->accept();
			return;
		}
	}

	RichTextEdit::keyPressEvent(event);
}

bool MarkdownPreview::print(QPagedPaintDevice *printer, qreal baseFontPt, const QString &docFileName) const
{
	if( !printer )
		return false;
	QPainter p(printer);
	if( !p.isActive() )
		return false;

	const qreal devDpiX = printer->logicalDpiX() > 0 ? printer->logicalDpiX() : 96.0;
	const qreal devDpiY = printer->logicalDpiY() > 0 ? printer->logicalDpiY() : 96.0;
	const qreal screenDpiX = logicalDpiX() > 0 ? logicalDpiX() : 96.0;
	const qreal screenDpiY = logicalDpiY() > 0 ? logicalDpiY() : 96.0;
	const qreal scaleX = devDpiX / screenDpiX;
	const qreal scaleY = devDpiY / screenDpiY;

	const qreal fullW = p.viewport().width() / scaleX;
	const qreal fullH = p.viewport().height() / scaleY;
	if( fullW <= 1.0 || fullH <= 1.0 )
		return false;

	QMarginsF logMargins(0.0, 0.0, 0.0, 0.0);
	if( auto *qp = dynamic_cast<QPrinter *>(printer); qp && qp->fullPage() ) {
		const QMargins mPx = qp->pageLayout().marginsPixels(qp->resolution());
		const qreal bodyW = (p.viewport().width() - mPx.left() - mPx.right()) / scaleX;
		const qreal bodyH = (p.viewport().height() - mPx.top() - mPx.bottom()) / scaleY;
		if( bodyW > 1.0 && bodyH > 1.0 ) {
			logMargins = QMarginsF(
				mPx.left() / scaleX,
				mPx.top() / scaleY,
				mPx.right() / scaleX,
				mPx.bottom() / scaleY);
		}
	}

	const qreal pageOriginX = logMargins.left();
	const qreal pageOriginY = logMargins.top();
	const qreal bodyW = qMax(1.0, fullW - logMargins.left() - logMargins.right());
	const qreal bodyH = qMax(1.0, fullH - logMargins.top() - logMargins.bottom());

	const qreal srcBasePt = font().pointSizeF() > 0.0 ? font().pointSizeF() : 10.0;
	const qreal targetBasePt = (baseFontPt > 0.0) ? baseFontPt : srcBasePt;

	//	印刷専用オフスクリーン MarkdownPreview を構築（白紙・ライト配色・印刷フォントサイズで組版）
	MarkdownPreview printView;
	QPalette lightPal = printView.palette();
	lightPal.setColor(QPalette::Base, Qt::white);
	lightPal.setColor(QPalette::Window, Qt::white);
	lightPal.setColor(QPalette::Text, Qt::black);
	lightPal.setColor(QPalette::WindowText, Qt::black);
	printView.setPalette(lightPal);
	if( printView.viewport() )
		printView.viewport()->setPalette(lightPal);

	QFont printFont = font();
	printFont.setPointSizeF(targetBasePt);
	printView.setFont(printFont);
	printView.setBaseUrl(baseUrl());

	const QColor tblHdr = (m_tableHeaderColor.lightness() < 128) ? QColor(0xE6, 0xF0, 0xFF) : m_tableHeaderColor;
	const QColor tblZ1 = (m_tableZebraColor1.lightness() < 128) ? QColor(0xFF, 0xFF, 0xFF) : m_tableZebraColor1;
	const QColor tblZ2 = (m_tableZebraColor2.lightness() < 128) ? QColor(0xFF, 0xFF, 0xE0) : m_tableZebraColor2;
	const QColor codeBg = (m_codeBlockBgColor.lightness() < 128) ? QColor(0xF8, 0xF8, 0xF8) : m_codeBlockBgColor;
	const QColor quoteBg = (m_quoteBgColor.lightness() < 128) ? QColor(0xF0, 0xF8, 0xFF) : m_quoteBgColor;
	printView.setTableColors(tblHdr, tblZ1, tblZ2);
	printView.setBlockBgColors(codeBg, quoteBg);
	printView.setHeadingStyle(m_headingStyle, false);
	printView.setJustifyBody(m_justifyBody);
	printView.setJaEnSpacingDiv(jaEnSpacingDiv());
	printView.setHangingPunctuation(hangingPunctuation());
	printView.setLineEndHalfWidth(lineEndHalfWidth());
	printView.setLineSpacingPercent(lineSpacingPercent());
	printView.setKnuthPlassEnabled(knuthPlassEnabled());
	printView.setPrintHeaderFooter(m_printHF);

	const int printCols = qBound(1, m_printColumns, 4);
	const qreal printColGap = (columnCount() > 1) ? columnGap() : 28.0;
	printView.m_ignoreDocPageLayoutOverride = true;
	printView.setPageColumnsLayout(QSizeF(fullW, fullH), logMargins, printCols, printColGap, 0.0);
	printView.setMarkdown(currentMarkdown());
	printView.ensureFullLayout();

	const int totalPages = qMax(1, printView.pageCount());
	int fromPage = 1;
	int toPage = totalPages;
	if( auto *qp = dynamic_cast<QPrinter *>(printer) ) {
		if( qp->fromPage() > 0 )
			fromPage = qBound(1, qp->fromPage(), totalPages);
		if( qp->toPage() > 0 )
			toPage = qBound(fromPage, qp->toPage(), totalPages);
	}

	//	ヘッダ・フッタ用フォント（p.scale 内側で drawText するため pixelSize 指定で二重DPI拡大を防止）
	const qreal hfPt = qMax(7.0, targetBasePt * 0.85);
	QFont hfFont = printFont;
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
	const qreal botMarginPx = qMax(0.0, fullH - (pageOriginY + bodyH));

	//	{title} は最初の H1 見出し、なければ拡張子なしファイル名
	QString resolvedTitle;
	for( const RichBlock &blk : printView.blocks() ) {
		if( blk.blockStyle.headingLevel == 1 ) {
			QString t = blk.displayText;
			t.replace(QChar::LineSeparator, QChar(' '));
			t = t.trimmed();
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
		s.replace(QStringLiteral("{pages}"), QString::number(totalPages));
		s.replace(QStringLiteral("{title}"), resolvedTitle);
		s.replace(QStringLiteral("{filename}"), resolvedFileName);
		s.replace(QStringLiteral("{date}"), dateStr);
		s.replace(QStringLiteral("{time}"), timeStr);
		return s;
	};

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
			const QRectF hRect(pageOriginX, textTop, bodyW, hfTextH);
			const QString hl = expandHf(m_printHF.headerLeft, page);
			const QString hc = expandHf(m_printHF.headerCenter, page);
			const QString hr = expandHf(m_printHF.headerRight, page);
			if( !hl.isEmpty() ) p.drawText(hRect, Qt::AlignLeft | Qt::AlignVCenter, hl);
			if( !hc.isEmpty() ) p.drawText(hRect, Qt::AlignHCenter | Qt::AlignVCenter, hc);
			if( !hr.isEmpty() ) p.drawText(hRect, Qt::AlignRight | Qt::AlignVCenter, hr);
			if( m_printHF.headerLine ) {
				const qreal ly = textTop + hfTextH + 2.0;
				p.setPen(QPen(QColor(0xCC, 0xCC, 0xCC), 0.75));
				p.drawLine(QPointF(pageOriginX, ly), QPointF(pageOriginX + bodyW, ly));
			}
			p.restore();
		}

		if( drawFooter && showHfThisPage && botMarginPx > 2.0 ) {
			p.save();
			p.setFont(hfFont);
			p.setPen(QColor(0x55, 0x55, 0x55));
			const qreal bodyBottom = pageOriginY + bodyH;
			const qreal lineGap = m_printHF.footerLine ? 6.0 : 4.0;
			const qreal textTop = qMin(fullH - hfTextH - 2.0, bodyBottom + lineGap);
			if( m_printHF.footerLine ) {
				const qreal ly = textTop - 2.0;
				p.setPen(QPen(QColor(0xCC, 0xCC, 0xCC), 0.75));
				p.drawLine(QPointF(pageOriginX, ly), QPointF(pageOriginX + bodyW, ly));
				p.setPen(QColor(0x55, 0x55, 0x55));
			}
			const QRectF fRect(pageOriginX, textTop, bodyW, hfTextH);
			const QString fl = expandHf(m_printHF.footerLeft, page);
			const QString fc = expandHf(m_printHF.footerCenter, page);
			const QString fr = expandHf(m_printHF.footerRight, page);
			if( !fl.isEmpty() ) p.drawText(fRect, Qt::AlignLeft | Qt::AlignVCenter, fl);
			if( !fc.isEmpty() ) p.drawText(fRect, Qt::AlignHCenter | Qt::AlignVCenter, fc);
			if( !fr.isEmpty() ) p.drawText(fRect, Qt::AlignRight | Qt::AlignVCenter, fr);
			p.restore();
		}

		printView.paintPage(p, page - 1, true, screenDpiY);
		p.restore();
	}
	return p.end();
}

namespace {

QString cssAlignStr(Qt::Alignment align)
{
	if( align & Qt::AlignHCenter ) return QStringLiteral("center");
	if( align & Qt::AlignRight ) return QStringLiteral("right");
	if( align & Qt::AlignJustify ) return QStringLiteral("justify");
	return QStringLiteral("left");
}

QString cssColorStr(const QColor &c)
{
	if( !c.isValid() ) return QString();
	if( c.alpha() < 255 )
		return QStringLiteral("rgba(%1,%2,%3,%4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alphaF(), 0, 'f', 2);
	return c.name();
}

bool charStyleEqual(const RichCharStyle &a, const RichCharStyle &b)
{
	return a.bold == b.bold
		&& a.italic == b.italic
		&& a.strikeOut == b.strikeOut
		&& a.underline == b.underline
		&& a.monospace == b.monospace
		&& qAbs(a.fontPointSize - b.fontPointSize) < 0.01
		&& a.fontFamily == b.fontFamily
		&& a.foreground == b.foreground
		&& a.background == b.background
		&& a.verticalAlign == b.verticalAlign
		&& a.linkHref == b.linkHref;
}

void mergeCharStyle(RichCharStyle &dst, const RichCharStyle &src)
{
	if( src.bold ) dst.bold = true;
	if( src.italic ) dst.italic = true;
	if( src.strikeOut ) dst.strikeOut = true;
	if( src.underline ) dst.underline = true;
	if( src.monospace ) dst.monospace = true;
	if( src.fontPointSize > 0.0 ) dst.fontPointSize = src.fontPointSize;
	if( !src.fontFamily.isEmpty() ) dst.fontFamily = src.fontFamily;
	if( src.foreground.isValid() ) dst.foreground = src.foreground;
	if( src.background.isValid() ) dst.background = src.background;
	if( src.verticalAlign != 0 ) dst.verticalAlign = src.verticalAlign;
	if( !src.linkHref.isEmpty() ) dst.linkHref = src.linkHref;
}

using HtmlImageResolver = std::function<QString(const QImage &)>;

QString renderInlineRunToHtml(const QString &text, const RichCharStyle &st, const RichCharStyle &baseSt)
{
	if( text.isEmpty() )
		return QString();

	QString escaped;
	escaped.reserve(text.size() + 16);
	for( const QChar ch : text ) {
		if( ch == QChar::LineSeparator || ch == QChar('\n') ) {
			escaped += QStringLiteral("<br/>");
		} else if( ch == QChar('&') ) {
			escaped += QStringLiteral("&amp;");
		} else if( ch == QChar('<') ) {
			escaped += QStringLiteral("&lt;");
		} else if( ch == QChar('>') ) {
			escaped += QStringLiteral("&gt;");
		} else if( ch == QChar('"') ) {
			escaped += QStringLiteral("&quot;");
		} else {
			escaped += ch;
		}
	}

	QStringList css;
	if( st.fontPointSize > 0.0 && qAbs(st.fontPointSize - baseSt.fontPointSize) >= 0.05 )
		css << QStringLiteral("font-size:%1pt").arg(st.fontPointSize, 0, 'f', 1);
	if( !st.fontFamily.isEmpty() && st.fontFamily != baseSt.fontFamily )
		css << QStringLiteral("font-family:'%1'").arg(st.fontFamily.toHtmlEscaped());
	if( st.foreground.isValid() && st.foreground != baseSt.foreground )
		css << QStringLiteral("color:%1").arg(cssColorStr(st.foreground));
	if( st.background.isValid() && st.background != baseSt.background )
		css << QStringLiteral("background-color:%1").arg(cssColorStr(st.background));

	QString out = escaped;
	if( st.monospace && !baseSt.monospace ) {
		QString codeStyle = QStringLiteral("font-family:Consolas,'Courier New',monospace;padding:1px 3px;border-radius:3px;");
		if( !st.background.isValid() )
			codeStyle += QStringLiteral("background-color:#f0f2f5;");
		if( !css.isEmpty() ) {
			codeStyle += css.join(QLatin1Char(';')) + QLatin1Char(';');
			css.clear();
		}
		out = QStringLiteral("<code style=\"%1\">%2</code>").arg(codeStyle, out);
	}
	if( !css.isEmpty() )
		out = QStringLiteral("<span style=\"%1\">%2</span>").arg(css.join(QLatin1Char(';')), out);
	if( st.verticalAlign > 0 )
		out = QStringLiteral("<sup>%1</sup>").arg(out);
	else if( st.verticalAlign < 0 )
		out = QStringLiteral("<sub>%1</sub>").arg(out);
	if( st.bold && !baseSt.bold )
		out = QStringLiteral("<b>%1</b>").arg(out);
	if( st.italic && !baseSt.italic )
		out = QStringLiteral("<i>%1</i>").arg(out);
	if( st.strikeOut && !baseSt.strikeOut )
		out = QStringLiteral("<s>%1</s>").arg(out);
	if( st.underline && !baseSt.underline && st.linkHref.isEmpty() )
		out = QStringLiteral("<u>%1</u>").arg(out);
	if( !st.linkHref.isEmpty() )
		out = QStringLiteral("<a href=\"%1\">%2</a>").arg(st.linkHref.toHtmlEscaped(), out);
	return out;
}

QString renderInlineToHtml(
	const QString &displayText,
	const std::vector<RichInlineSpan> &spans,
	const std::vector<RichInlineObject> &inlineObjects,
	const RichCharStyle &baseSt,
	const HtmlImageResolver &resolveImg,
	const std::vector<RichRubySpan> *rubySpans = nullptr)
{
	const int n = static_cast<int>(displayText.size());
	if( n <= 0 )
		return QString();

	QMap<int, const RichInlineObject *> objMap;
	for( const RichInlineObject &obj : inlineObjects )
		objMap.insert(obj.charIndex, &obj);

	QMap<int, const RichRubySpan *> rubyMap;
	if( rubySpans ) {
		for( const RichRubySpan &rs : *rubySpans ) {
			if( rs.length > 0 && !rs.rubyText.isEmpty() )
				rubyMap.insert(rs.start, &rs);
		}
	}

	QString out;
	QString runBuf;
	RichCharStyle runStyle = baseSt;
	bool hasRun = false;

	auto flushRun = [&]() {
		if( hasRun && !runBuf.isEmpty() )
			out += renderInlineRunToHtml(runBuf, runStyle, baseSt);
		runBuf.clear();
		hasRun = false;
	};

	for( int i = 0; i < n; ++i ) {
		if( auto rit = rubyMap.constFind(i); rit != rubyMap.constEnd() ) {
			flushRun();
			const RichRubySpan *rs = rit.value();
			const int endIdx = qMin(n, rs->start + rs->length);
			RichCharStyle st = baseSt;
			for( const RichInlineSpan &sp : spans ) {
				if( i >= sp.start && i < sp.start + sp.length )
					mergeCharStyle(st, sp.style);
			}
			const QString baseHtml = renderInlineRunToHtml(displayText.mid(i, endIdx - i), st, baseSt);
			out += QStringLiteral("<ruby>%1<rt>%2</rt></ruby>").arg(baseHtml, rs->rubyText.toHtmlEscaped());
			i = endIdx - 1;
			continue;
		}
		if( auto it = objMap.constFind(i); it != objMap.constEnd() ) {
			flushRun();
			const RichInlineObject *obj = it.value();
			if( obj && !obj->image.isNull() ) {
				const QString src = resolveImg(obj->image);
				if( !src.isEmpty() ) {
					const int w = qMax(1, qRound(obj->logicalWidth > 0.0 ? obj->logicalWidth : obj->image.deviceIndependentSize().width()));
					const int h = qMax(1, qRound(obj->logicalHeight > 0.0 ? obj->logicalHeight : obj->image.deviceIndependentSize().height()));
					const int vOff = qRound(-obj->depthPx);
					out += QStringLiteral("<img src=\"%1\" width=\"%2\" height=\"%3\" style=\"vertical-align:%4px;\"/>")
						.arg(src, QString::number(w), QString::number(h), QString::number(vOff));
				}
			}
			continue;
		}
		if( displayText[i] == QChar::ObjectReplacementCharacter )
			continue;

		RichCharStyle st = baseSt;
		for( const RichInlineSpan &sp : spans ) {
			if( i >= sp.start && i < sp.start + sp.length )
				mergeCharStyle(st, sp.style);
		}
		if( !hasRun ) {
			runStyle = st;
			hasRun = true;
		} else if( !charStyleEqual(runStyle, st) ) {
			flushRun();
			runStyle = st;
			hasRun = true;
		}
		runBuf.append(displayText[i]);
	}
	flushRun();
	return out;
}

QString renderRichBlockListToHtml(
	const std::vector<RichBlock> &blocks,
	qreal basePt,
	const HtmlImageResolver &resolveImg,
	bool forOdt);

QString renderBoxToHtml(
	const RichBoxData &box,
	qreal basePt,
	const HtmlImageResolver &resolveImg,
	bool forOdt)
{
	const QString bgCss = box.bgColor.isValid() ? cssColorStr(box.bgColor) : QStringLiteral("#ffffff");
	const QString bdCss = box.borderColor.isValid() ? cssColorStr(box.borderColor) : QStringLiteral("#667788");
	const QString fgCss = box.textColor.isValid() ? QStringLiteral("color:%1;").arg(cssColorStr(box.textColor)) : QString();
	const QString radCss = box.rounded ? QStringLiteral("border-radius:%1px;").arg(box.cornerRadius, 0, 'f', 0) : QString();
	const qreal pad = qMax(4.0, box.padding);
	const QString arrowText = box.biArrow
		? (box.horizontal ? QStringLiteral("↔") : QStringLiteral("↕"))
		: (box.horizontal ? QStringLiteral("→") : QStringLiteral("↓"));

	if( forOdt ) {
		QString out = QStringLiteral("<table style=\"border:%1px solid %2;background-color:%3;%4border-collapse:separate;margin:6px 0;width:100%;\">")
			.arg(box.borderWidth, 0, 'f', 1).arg(bdCss, bgCss, fgCss);
		if( !box.headerBlocks.empty() ) {
			const int colSpan = box.horizontal
				? qMax(1, static_cast<int>(box.children.size()) * (box.arrow || box.biArrow ? 2 : 1) - (box.arrow || box.biArrow ? 1 : 0))
				: 1;
			out += QStringLiteral("<tr><td colspan=\"%1\" style=\"padding:%2px;text-align:%3;\">%4</td></tr>")
				.arg(colSpan)
				.arg(pad, 0, 'f', 0)
				.arg(cssAlignStr(box.alignment), renderRichBlockListToHtml(box.headerBlocks, basePt, resolveImg, true));
		}
		if( !box.children.empty() ) {
			if( box.horizontal ) {
				out += QStringLiteral("<tr>");
				for( size_t i = 0; i < box.children.size(); ++i ) {
					if( i > 0 && (box.arrow || box.biArrow) ) {
						out += QStringLiteral("<td style=\"vertical-align:middle;text-align:center;padding:0 4px;color:%1;\">%2</td>")
							.arg(bdCss, arrowText);
					}
					out += QStringLiteral("<td style=\"vertical-align:top;padding:%1px;\">%2</td>")
						.arg(pad, 0, 'f', 0)
						.arg(renderRichBlockListToHtml(box.children[i], basePt, resolveImg, true));
				}
				out += QStringLiteral("</tr>");
			} else {
				for( size_t i = 0; i < box.children.size(); ++i ) {
					if( i > 0 && (box.arrow || box.biArrow) ) {
						out += QStringLiteral("<tr><td style=\"text-align:center;padding:2px 0;color:%1;\">%2</td></tr>")
							.arg(bdCss, arrowText);
					}
					out += QStringLiteral("<tr><td style=\"padding:%1px;\">%2</td></tr>")
						.arg(pad, 0, 'f', 0)
						.arg(renderRichBlockListToHtml(box.children[i], basePt, resolveImg, true));
				}
			}
		}
		out += QStringLiteral("</table>\n");
		return out;
	}

	QString out = QStringLiteral("<div style=\"border:%1px solid %2;%3background-color:%4;%5padding:%6px;margin:8px 0;\">")
		.arg(box.borderWidth, 0, 'f', 1).arg(bdCss, radCss, bgCss, fgCss).arg(pad, 0, 'f', 0);
	if( !box.headerBlocks.empty() ) {
		out += QStringLiteral("<div style=\"text-align:%1;margin-bottom:%2px;\">%3</div>")
			.arg(cssAlignStr(box.alignment))
			.arg(box.children.empty() ? 0 : 6)
			.arg(renderRichBlockListToHtml(box.headerBlocks, basePt, resolveImg, false));
	}
	if( !box.children.empty() ) {
		if( box.horizontal ) {
			out += QStringLiteral("<div style=\"display:flex;align-items:stretch;gap:8px;\">");
			for( size_t i = 0; i < box.children.size(); ++i ) {
				if( i > 0 && (box.arrow || box.biArrow) ) {
					out += QStringLiteral("<div style=\"display:flex;align-items:center;justify-content:center;color:%1;font-size:1.1em;\">%2</div>")
						.arg(bdCss, arrowText);
				}
				out += QStringLiteral("<div style=\"flex:1;\">%1</div>")
					.arg(renderRichBlockListToHtml(box.children[i], basePt, resolveImg, false));
			}
			out += QStringLiteral("</div>");
		} else {
			for( size_t i = 0; i < box.children.size(); ++i ) {
				if( i > 0 && (box.arrow || box.biArrow) ) {
					out += QStringLiteral("<div style=\"text-align:center;color:%1;margin:2px 0;\">%2</div>")
						.arg(bdCss, arrowText);
				}
				out += QStringLiteral("<div>%1</div>")
					.arg(renderRichBlockListToHtml(box.children[i], basePt, resolveImg, false));
			}
		}
	}
	out += QStringLiteral("</div>\n");
	return out;
}

QString renderRichBlockListToHtml(
	const std::vector<RichBlock> &blocks,
	qreal basePt,
	const HtmlImageResolver &resolveImg,
	bool forOdt)
{
	QString out;
	for( const RichBlock &blk : blocks ) {
		const RichBlockStyle &bs = blk.blockStyle;

		//	水平線
		if( bs.horizontalRule ) {
			out += QStringLiteral("<hr style=\"border:none;border-top:1px solid #cccccc;margin:10px 0;\"/>\n");
			continue;
		}

		//	BOX ブロック
		if( blk.box ) {
			out += renderBoxToHtml(*blk.box, basePt, resolveImg, forOdt);
			continue;
		}

		//	テーブルブロック
		if( blk.table ) {
			const RichTableData &td = *blk.table;
			const bool isGrid = (td.style == RichTableStyle::Grid);
			const QString marginCss = ((bs.alignment & Qt::AlignHCenter) != 0)
				? QStringLiteral("margin:%1px auto %2px auto;")
				: (((bs.alignment & Qt::AlignRight) != 0)
					? QStringLiteral("margin:%1px 0 %2px auto;")
					: QStringLiteral("margin:%1px 0 %2px 0;"));
			QString tblStyle = QStringLiteral("border-collapse:collapse;")
				+ marginCss.arg(bs.topMargin, 0, 'f', 0).arg(bs.bottomMargin, 0, 'f', 0);
			if( td.style == RichTableStyle::Booktabs )
				tblStyle += QStringLiteral("border-top:2px solid #222222;border-bottom:2px solid #222222;");
			else if( td.style == RichTableStyle::AcademicJp )
				tblStyle += QStringLiteral("border-top:3px double #222222;border-bottom:1px solid #222222;");
			if( !td.widthSpec.trimmed().isEmpty() )
				tblStyle += QStringLiteral("width:%1;").arg(td.widthSpec.trimmed().toHtmlEscaped());
			out += QStringLiteral("<table style=\"%1\">\n").arg(tblStyle);
			const QString bdCol = cssColorStr(td.borderColor.isValid() ? td.borderColor : QColor(0xB8, 0xC4, 0xD0));
			const qreal pad = qMax(2.0, td.cellPadding);
			for( int r = 0; r < td.rowCount; ++r ) {
				out += QStringLiteral("<tr>");
				for( const RichTableCell &cell : td.cells ) {
					if( cell.row != r )
						continue;
					const QString tag = cell.isHeader ? QStringLiteral("th") : QStringLiteral("td");
					QString attrs;
					if( cell.colSpan > 1 ) attrs += QStringLiteral(" colspan=\"%1\"").arg(cell.colSpan);
					if( cell.rowSpan > 1 ) attrs += QStringLiteral(" rowspan=\"%1\"").arg(cell.rowSpan);
					QString cellCss;
					if( isGrid ) {
						cellCss = QStringLiteral("border:1px solid %1;padding:%2px;text-align:%3;")
							.arg(bdCol).arg(pad, 0, 'f', 0).arg(cssAlignStr(cell.alignment));
					} else {
						cellCss = QStringLiteral("border:none;padding:%1px;text-align:%2;")
							.arg(pad, 0, 'f', 0).arg(cssAlignStr(cell.alignment));
						if( td.headerRows > 0 && td.headerRows < td.rowCount
							&& cell.row + cell.rowSpan == td.headerRows )
						{
							cellCss += QStringLiteral("border-bottom:1px solid #222222;");
						}
					}
					if( cell.background.isValid() )
						cellCss += QStringLiteral("background-color:%1;").arg(cssColorStr(cell.background));
					if( cell.isHeader )
						cellCss += QStringLiteral("font-weight:bold;");
					const QString inner = renderInlineToHtml(cell.displayText, cell.spans, cell.inlineObjects, cell.baseCharStyle, resolveImg);
					out += QStringLiteral("<%1%2 style=\"%3\">%4</%1>")
						.arg(tag, attrs, cellCss, inner.isEmpty() ? QStringLiteral("&nbsp;") : inner);
				}
				out += QStringLiteral("</tr>\n");
			}
			out += QStringLiteral("</table>\n");
			continue;
		}

		//	画像ブロック
		if( !blk.image.isNull() ) {
			const QString src = resolveImg(blk.image);
			if( !src.isEmpty() ) {
				QString imgStyle;
				QString sizeAttrs;
				if( !blk.imageWidthSpec.trimmed().isEmpty() )
					imgStyle += QStringLiteral("width:%1;").arg(blk.imageWidthSpec.trimmed().toHtmlEscaped());
				if( !blk.imageHeightSpec.trimmed().isEmpty() )
					imgStyle += QStringLiteral("height:%1;").arg(blk.imageHeightSpec.trimmed().toHtmlEscaped());
				if( imgStyle.isEmpty() ) {
					const QSizeF dip = blk.image.deviceIndependentSize();
					if( dip.width() > 0.0 && dip.height() > 0.0 ) {
						sizeAttrs = QStringLiteral(" width=\"%1\" height=\"%2\"")
							.arg(qRound(dip.width())).arg(qRound(dip.height()));
					}
				}
				if( !blk.equationNumber.isEmpty() ) {
					const QString eqEsc = blk.equationNumber.toHtmlEscaped();
					if( forOdt ) {
						out += QStringLiteral("<table width=\"100%\" style=\"border:none;margin:%1px 0 %2px 0;\"><tr>"
							"<td style=\"border:none;width:15%;\"></td>"
							"<td style=\"border:none;text-align:center;\"><img src=\"%3\"%4 style=\"max-width:100%;%5\"/></td>"
							"<td style=\"border:none;width:15%;text-align:right;vertical-align:middle;\">%6</td>"
							"</tr></table>\n")
							.arg(bs.topMargin, 0, 'f', 0)
							.arg(bs.bottomMargin, 0, 'f', 0)
							.arg(src, sizeAttrs, imgStyle, eqEsc);
					} else {
						out += QStringLiteral("<div style=\"display:flex;align-items:center;margin:%1px 0 %2px 0;\">"
							"<span style=\"flex:1;\"></span>"
							"<img src=\"%3\"%4 style=\"max-width:100%;%5\"/>"
							"<span style=\"flex:1;text-align:right;\">%6</span>"
							"</div>\n")
							.arg(bs.topMargin, 0, 'f', 0)
							.arg(bs.bottomMargin, 0, 'f', 0)
							.arg(src, sizeAttrs, imgStyle, eqEsc);
					}
				} else {
					out += QStringLiteral("<p style=\"margin:%1px 0 %2px 0;text-align:%3;\"><img src=\"%4\"%5 style=\"max-width:100%;%6\"/></p>\n")
						.arg(bs.topMargin, 0, 'f', 0)
						.arg(bs.bottomMargin, 0, 'f', 0)
						.arg(cssAlignStr(bs.alignment), src, sizeAttrs, imgStyle);
				}
			}
			continue;
		}

		//	水平線（空ブロック＋セパレータ）
		if( bs.headingSeparator && blk.displayText.isEmpty() && bs.headingLevel == 0 ) {
			out += QStringLiteral("<hr style=\"border:none;border-top:1px solid #cccccc;margin:10px 0;\"/>\n");
			continue;
		}

		//	空行
		if( blk.displayText.isEmpty() && blk.inlineObjects.empty() && bs.listMarker == RichListMarker::None )
			continue;

		const QString inner = renderInlineToHtml(blk.displayText, blk.spans, blk.inlineObjects, blk.baseCharStyle, resolveImg, &blk.rubySpans);

		//	見出し
		if( bs.headingLevel >= 1 && bs.headingLevel <= 6 ) {
			QStringList css;
			css << QStringLiteral("margin:%1px 0 %2px 0").arg(bs.topMargin, 0, 'f', 0).arg(bs.bottomMargin, 0, 'f', 0);
			css << QStringLiteral("text-align:%1").arg(cssAlignStr(bs.alignment));
			if( blk.baseCharStyle.fontPointSize > 0.0 )
				css << QStringLiteral("font-size:%1pt").arg(blk.baseCharStyle.fontPointSize, 0, 'f', 1);
			if( blk.baseCharStyle.foreground.isValid() )
				css << QStringLiteral("color:%1").arg(cssColorStr(blk.baseCharStyle.foreground));
			if( bs.headingBarWidth > 0 && bs.headingBarColor.isValid() )
				css << QStringLiteral("border-left:%1px solid %2;padding-left:8px").arg(bs.headingBarWidth).arg(cssColorStr(bs.headingBarColor));
			if( bs.headingSeparator )
				css << QStringLiteral("border-bottom:1px solid #cccccc;padding-bottom:4px");
			out += QStringLiteral("<h%1 style=\"%2\">%3</h%1>\n").arg(bs.headingLevel).arg(css.join(QLatin1Char(';')), inner);
			continue;
		}

		//	コードブロック
		if( blk.baseCharStyle.monospace && bs.bgColor.isValid() ) {
			QStringList css;
			css << QStringLiteral("font-family:Consolas,'Courier New',monospace");
			css << QStringLiteral("background-color:%1").arg(cssColorStr(bs.bgColor));
			if( bs.borderColor.isValid() )
				css << QStringLiteral("border:1px solid %1").arg(cssColorStr(bs.borderColor));
			css << QStringLiteral("padding:%1px 10px %2px 10px").arg(qMax(6.0, bs.padTop), 0, 'f', 0).arg(qMax(6.0, bs.padBottom), 0, 'f', 0);
			css << QStringLiteral("margin:%1px 0 %2px 0").arg(bs.topMargin, 0, 'f', 0).arg(bs.bottomMargin, 0, 'f', 0);
			css << QStringLiteral("white-space:pre-wrap");
			if( blk.baseCharStyle.fontPointSize > 0.0 )
				css << QStringLiteral("font-size:%1pt").arg(blk.baseCharStyle.fontPointSize, 0, 'f', 1);
			out += QStringLiteral("<pre style=\"%1\">%2</pre>\n").arg(css.join(QLatin1Char(';')), inner);
			continue;
		}

		//	引用ブロック
		if( bs.leftBarWidth > 0.0 && bs.leftBarColor.isValid() ) {
			QStringList css;
			css << QStringLiteral("border-left:%1px solid %2").arg(bs.leftBarWidth, 0, 'f', 0).arg(cssColorStr(bs.leftBarColor));
			if( bs.bgColor.isValid() )
				css << QStringLiteral("background-color:%1").arg(cssColorStr(bs.bgColor));
			css << QStringLiteral("padding:%1px 10px %2px 10px").arg(qMax(4.0, bs.padTop), 0, 'f', 0).arg(qMax(4.0, bs.padBottom), 0, 'f', 0);
			css << QStringLiteral("margin:%1px 0 %2px %3px").arg(bs.topMargin, 0, 'f', 0).arg(bs.bottomMargin, 0, 'f', 0).arg(qMax(0.0, bs.leftMargin - 14.0), 0, 'f', 0);
			if( blk.baseCharStyle.foreground.isValid() )
				css << QStringLiteral("color:%1").arg(cssColorStr(blk.baseCharStyle.foreground));
			out += QStringLiteral("<blockquote style=\"%1\">%2</blockquote>\n").arg(css.join(QLatin1Char(';')), inner);
			continue;
		}

		//	リスト項目
		if( bs.listMarker != RichListMarker::None ) {
			QString markerHtml;
			switch( bs.listMarker ) {
			case RichListMarker::Disc: markerHtml = QStringLiteral("• "); break;
			case RichListMarker::Circle: markerHtml = QStringLiteral("◦ "); break;
			case RichListMarker::Square: markerHtml = QStringLiteral("▪ "); break;
			case RichListMarker::Ordered: markerHtml = bs.listMarkerText.toHtmlEscaped() + QLatin1Char(' '); break;
			case RichListMarker::CheckboxUnchecked: markerHtml = QStringLiteral("☐ "); break;
			case RichListMarker::CheckboxChecked: markerHtml = QStringLiteral("☑ "); break;
			default: break;
			}
			const qreal indentPx = qMax(16.0, bs.leftMargin);
			QStringList css;
			css << QStringLiteral("margin:%1px 0 %2px %3px").arg(bs.topMargin, 0, 'f', 0).arg(bs.bottomMargin, 0, 'f', 0).arg(indentPx, 0, 'f', 0);
			css << QStringLiteral("text-indent:-14px");
			if( blk.baseCharStyle.fontPointSize > 0.0 && qAbs(blk.baseCharStyle.fontPointSize - basePt) >= 0.05 )
				css << QStringLiteral("font-size:%1pt").arg(blk.baseCharStyle.fontPointSize, 0, 'f', 1);
			if( blk.baseCharStyle.foreground.isValid() )
				css << QStringLiteral("color:%1").arg(cssColorStr(blk.baseCharStyle.foreground));
			out += QStringLiteral("<p style=\"%1\">%2%3</p>\n").arg(css.join(QLatin1Char(';')), markerHtml, inner);
			continue;
		}

		//	通常段落
		QStringList css;
		css << QStringLiteral("margin:%1px %2px %3px %4px")
			.arg(bs.topMargin, 0, 'f', 0)
			.arg(bs.rightMargin, 0, 'f', 0)
			.arg(bs.bottomMargin, 0, 'f', 0)
			.arg(bs.leftMargin, 0, 'f', 0);
		css << QStringLiteral("text-align:%1").arg(cssAlignStr(bs.alignment));
		if( blk.baseCharStyle.fontPointSize > 0.0 && qAbs(blk.baseCharStyle.fontPointSize - basePt) >= 0.05 )
			css << QStringLiteral("font-size:%1pt").arg(blk.baseCharStyle.fontPointSize, 0, 'f', 1);
		if( blk.baseCharStyle.bold )
			css << QStringLiteral("font-weight:bold");
		if( blk.baseCharStyle.italic )
			css << QStringLiteral("font-style:italic");
		if( blk.baseCharStyle.foreground.isValid() )
			css << QStringLiteral("color:%1").arg(cssColorStr(blk.baseCharStyle.foreground));
		if( bs.bgColor.isValid() )
			css << QStringLiteral("background-color:%1;padding:4px 8px").arg(cssColorStr(bs.bgColor));
		out += QStringLiteral("<p style=\"%1\">%2</p>\n").arg(css.join(QLatin1Char(';')), inner);
	}
	return out;
}

} // namespace

QString MarkdownPreview::toHtml(const QString &docTitle) const
{
	const qreal basePt = font().pointSizeF() > 0.0 ? font().pointSizeF() : 10.0;

	//	ライト配色でオフスクリーン再構築（ダークモード時でも読みやすい白背景 HTML を出力）
	MarkdownPreview exportView;
	QPalette lightPal = exportView.palette();
	lightPal.setColor(QPalette::Base, Qt::white);
	lightPal.setColor(QPalette::Window, Qt::white);
	lightPal.setColor(QPalette::Text, Qt::black);
	lightPal.setColor(QPalette::WindowText, Qt::black);
	exportView.setPalette(lightPal);
	if( exportView.viewport() )
		exportView.viewport()->setPalette(lightPal);
	exportView.setFont(font());
	exportView.setBaseUrl(baseUrl());

	const QColor tblHdr = (m_tableHeaderColor.lightness() < 128) ? QColor(0xE6, 0xF0, 0xFF) : m_tableHeaderColor;
	const QColor tblZ1 = (m_tableZebraColor1.lightness() < 128) ? QColor(0xFF, 0xFF, 0xFF) : m_tableZebraColor1;
	const QColor tblZ2 = (m_tableZebraColor2.lightness() < 128) ? QColor(0xFF, 0xFF, 0xE0) : m_tableZebraColor2;
	const QColor codeBg = (m_codeBlockBgColor.lightness() < 128) ? QColor(0xF8, 0xF8, 0xF8) : m_codeBlockBgColor;
	const QColor quoteBg = (m_quoteBgColor.lightness() < 128) ? QColor(0xF0, 0xF8, 0xFF) : m_quoteBgColor;
	exportView.setTableColors(tblHdr, tblZ1, tblZ2);
	exportView.setBlockBgColors(codeBg, quoteBg);
	exportView.setHeadingStyle(m_headingStyle, false);
	exportView.setJustifyBody(m_justifyBody);
	exportView.setMarkdown(currentMarkdown());

	auto resolveBase64Img = [](const QImage &img) -> QString {
		if( img.isNull() )
			return QString();
		QByteArray pngBytes;
		QBuffer buf(&pngBytes);
		buf.open(QIODevice::WriteOnly);
		if( !img.save(&buf, "PNG") )
			return QString();
		return QStringLiteral("data:image/png;base64,") + QString::fromLatin1(pngBytes.toBase64());
	};

	QString title = docTitle;
	if( title.isEmpty() ) {
		for( const RichBlock &blk : exportView.blocks() ) {
			if( blk.blockStyle.headingLevel == 1 ) {
				QString t = blk.displayText;
				t.replace(QChar::LineSeparator, QChar(' '));
				t = t.trimmed();
				if( !t.isEmpty() ) {
					title = t;
					break;
				}
			}
		}
	}

	QString bodyHtml = renderRichBlockListToHtml(exportView.blocks(), basePt, resolveBase64Img, false);
	if( !exportView.footnotes().empty() ) {
		bodyHtml += QStringLiteral("<hr style=\"border:none;border-top:1px solid #999999;width:35%;margin:16px 0 8px 0;text-align:left;\"/>\n");
		std::vector<RichBlock> fnCopy;
		fnCopy.reserve(exportView.footnotes().size());
		for( const RichFootnoteEntry &fe : exportView.footnotes() ) {
			RichBlock b;
			b.displayText = fe.block.displayText;
			b.spans = fe.block.spans;
			b.inlineObjects = fe.block.inlineObjects;
			b.rubySpans = fe.block.rubySpans;
			b.blockStyle = fe.block.blockStyle;
			b.baseCharStyle = fe.block.baseCharStyle;
			fnCopy.push_back(std::move(b));
		}
		bodyHtml += renderRichBlockListToHtml(fnCopy, basePt, resolveBase64Img, false);
	}
	const QString fontFam = font().family().isEmpty() ? QStringLiteral("sans-serif") : font().family().toHtmlEscaped();

	QString html;
	html += QStringLiteral("<!DOCTYPE html>\n<html>\n<head>\n<meta charset=\"utf-8\"/>\n");
	if( !title.isEmpty() )
		html += QStringLiteral("<title>%1</title>\n").arg(title.toHtmlEscaped());
	const qreal cssLineHeight = 1.6 + lineSpacingPercent() / 100.0;
	html += QStringLiteral(
		"<style>\n"
		"body { max-width: 960px; margin: 24px auto; padding: 0 16px; color: #111; background: #fff; font-family: '%1', sans-serif; font-size: %2pt; line-height: %3; }\n"
		"img { max-width: 100%; height: auto; }\n"
		"a { color: #0969da; }\n"
		"</style>\n"
		"</head>\n<body>\n").arg(fontFam).arg(basePt, 0, 'f', 1).arg(cssLineHeight, 0, 'f', 2);
	html += bodyHtml;
	html += QStringLiteral("</body>\n</html>\n");
	return html;
}

bool MarkdownPreview::exportOdt(const QString &fileName) const
{
	if( fileName.isEmpty() )
		return false;

	const qreal basePt = font().pointSizeF() > 0.0 ? font().pointSizeF() : 10.0;

	MarkdownPreview exportView;
	QPalette lightPal = exportView.palette();
	lightPal.setColor(QPalette::Base, Qt::white);
	lightPal.setColor(QPalette::Window, Qt::white);
	lightPal.setColor(QPalette::Text, Qt::black);
	lightPal.setColor(QPalette::WindowText, Qt::black);
	exportView.setPalette(lightPal);
	if( exportView.viewport() )
		exportView.viewport()->setPalette(lightPal);
	exportView.setFont(font());
	exportView.setBaseUrl(baseUrl());

	const QColor tblHdr = (m_tableHeaderColor.lightness() < 128) ? QColor(0xE6, 0xF0, 0xFF) : m_tableHeaderColor;
	const QColor tblZ1 = (m_tableZebraColor1.lightness() < 128) ? QColor(0xFF, 0xFF, 0xFF) : m_tableZebraColor1;
	const QColor tblZ2 = (m_tableZebraColor2.lightness() < 128) ? QColor(0xFF, 0xFF, 0xE0) : m_tableZebraColor2;
	const QColor codeBg = (m_codeBlockBgColor.lightness() < 128) ? QColor(0xF8, 0xF8, 0xF8) : m_codeBlockBgColor;
	const QColor quoteBg = (m_quoteBgColor.lightness() < 128) ? QColor(0xF0, 0xF8, 0xFF) : m_quoteBgColor;
	exportView.setTableColors(tblHdr, tblZ1, tblZ2);
	exportView.setBlockBgColors(codeBg, quoteBg);
	exportView.setHeadingStyle(m_headingStyle, false);
	exportView.setJustifyBody(m_justifyBody);
	exportView.setMarkdown(currentMarkdown());

	QTextDocument doc;
	doc.setDefaultFont(font());
	int imgIdx = 0;
	auto resolveOdtImg = [&](const QImage &img) -> QString {
		if( img.isNull() )
			return QString();
		const QString key = QStringLiteral("richimg://%1.png").arg(imgIdx++);
		doc.addResource(QTextDocument::ImageResource, QUrl(key), img);
		return key;
	};

	QString bodyHtml = renderRichBlockListToHtml(exportView.blocks(), basePt, resolveOdtImg, true);
	if( !exportView.footnotes().empty() ) {
		bodyHtml += QStringLiteral("<hr/>\n");
		std::vector<RichBlock> fnCopy;
		fnCopy.reserve(exportView.footnotes().size());
		for( const RichFootnoteEntry &fe : exportView.footnotes() ) {
			RichBlock b;
			b.displayText = fe.block.displayText;
			b.spans = fe.block.spans;
			b.inlineObjects = fe.block.inlineObjects;
			b.rubySpans = fe.block.rubySpans;
			b.blockStyle = fe.block.blockStyle;
			b.baseCharStyle = fe.block.baseCharStyle;
			fnCopy.push_back(std::move(b));
		}
		bodyHtml += renderRichBlockListToHtml(fnCopy, basePt, resolveOdtImg, true);
	}
	doc.setHtml(QStringLiteral("<html><body>") + bodyHtml + QStringLiteral("</body></html>"));

	QTextDocumentWriter writer(fileName, "ODF");
	return writer.write(&doc);
}

namespace {

thread_local int s_activeLaTeXLang = -1;	//	-1=既定(UI言語), 0=en, 1=jp

struct ScopedLaTeXLang {
	int prev = -1;
	explicit ScopedLaTeXLang(int lang) : prev(s_activeLaTeXLang) { s_activeLaTeXLang = lang; }
	~ScopedLaTeXLang() { s_activeLaTeXLang = prev; }
};

QString escapeLaTeXText(const QString &s)
{
	QString out;
	out.reserve(s.size() + s.size() / 8);
	for( const QChar ch : s ) {
		switch( ch.unicode() ) {
		case '\\': out += QStringLiteral(R"(\textbackslash{})"); break;
		case '{':  out += QStringLiteral(R"(\{)"); break;
		case '}':  out += QStringLiteral(R"(\})"); break;
		case '$':  out += QStringLiteral("\\$"); break;
		case '&':  out += QStringLiteral(R"(\&)"); break;
		case '%':  out += QStringLiteral(R"(\%)"); break;
		case '#':  out += QStringLiteral(R"(\#)"); break;
		case '_':  out += QStringLiteral(R"(\_)"); break;
		case '~':  out += QStringLiteral(R"(\textasciitilde{})"); break;
		case '^':  out += QStringLiteral(R"(\textasciicircum{})"); break;
		case '<':  out += QStringLiteral(R"(\textless{})"); break;
		case '>':  out += QStringLiteral(R"(\textgreater{})"); break;
		default:   out.append(ch); break;
		}
	}
	return out;
}

QString escapeLaTeXUrl(const QString &url)
{
	QString out;
	out.reserve(url.size() + 8);
	for( const QChar ch : url ) {
		if( ch == QChar('%') || ch == QChar('#') || ch == QChar('{') || ch == QChar('}') ) {
			out.append(QChar('\\'));
		}
		out.append(ch);
	}
	return out;
}

QString latexWidthOptFromSpec(const QString &widthSpec)
{
	const QString w = widthSpec.trimmed().toLower();
	if( w.isEmpty() )
		return QStringLiteral(R"(width=\linewidth)");
	if( w.endsWith(QChar('%')) ) {
		bool ok = false;
		const double pct = w.left(w.size() - 1).trimmed().toDouble(&ok);
		if( ok && pct > 0.0 ) {
			const double frac = qBound(0.05, pct / 100.0, 1.0);
			return QStringLiteral(R"(width=%1\linewidth)").arg(frac, 0, 'f', 2);
		}
	}
	if( w.endsWith(QStringLiteral("px")) ) {
		bool ok = false;
		const double px = w.left(w.size() - 2).trimmed().toDouble(&ok);
		if( ok && px > 0.0 )
			return QStringLiteral("width=%1pt").arg(px * 0.75, 0, 'f', 1);
	}
	if( w.endsWith(QStringLiteral("mm")) || w.endsWith(QStringLiteral("cm"))
		|| w.endsWith(QStringLiteral("pt")) || w.endsWith(QStringLiteral("in")) )
	{
		return QStringLiteral("width=") + w;
	}
	return QStringLiteral(R"(width=\linewidth)");
}

QString convertInlineToLaTeX(const QString &text, int depth = 0, bool inMovingArg = false)
{
	if( depth >= 24 )
		return escapeLaTeXText(text);
	const qsizetype len = text.size();
	QString out;
	out.reserve(len + len / 4);
	qsizetype i = 0;
	bool prevWasSuper = false;

	while( i < len ) {
		const bool afterSuper = prevWasSuper;
		prevWasSuper = false;
		const QChar ch = text[i];

		//	バックスラッシュエスケープ
		if( ch == QChar('\\') && i + 1 < len && isEscapablePunct(text[i + 1]) ) {
			out += escapeLaTeXText(QString(text[i + 1]));
			i += 2;
			continue;
		}

		//	参考文献定義・参照（{#ref:name} / {@ref:name}）
		if( s_activeRefLabels && ch == QChar('{') && i + 6 < len && (text[i + 1] == QChar('#') || text[i + 1] == QChar('@')) ) {
			const bool isRefCite = (text[i + 1] == QChar('@'));
			qsizetype closeBrace = -1;
			for( qsizetype pos = i + 2; pos < len; ++pos ) {
				if( text[pos] == QChar('}') ) { closeBrace = pos; break; }
				if( text[pos].isSpace() || text[pos] == QChar('{') ) break;
			}
			if( closeBrace > i + 6 ) {
				const QString key = text.mid(i + 2, closeBrace - (i + 2)).toLower();
				if( key.startsWith(QStringLiteral("ref:")) ) {
					const auto it = s_activeRefLabels->constFind(key);
					if( it != s_activeRefLabels->constEnd() ) {
						out += isRefCite
							? QStringLiteral("\\textsuperscript{%1}").arg(it.value())
							: it.value();
						i = closeBrace + 1;
						continue;
					}
				}
			}
		}

		//	ルビ（{漢字|ルビ}）
		if( ch == QChar('{') && i + 4 < len ) {
			qsizetype barPos = -1;
			qsizetype closeBrace = -1;
			for( qsizetype pos = i + 1; pos < len; ++pos ) {
				const QChar c = text[pos];
				if( c == QChar('{') || c == QChar('\n') )
					break;
				if( c == QChar('|') ) {
					if( barPos >= 0 ) { barPos = -1; break; }
					barPos = pos;
				} else if( c == QChar('}') ) {
					closeBrace = pos;
					break;
				}
			}
			if( barPos > i + 1 && closeBrace > barPos + 1 ) {
				const QString baseStr = resolveAozoraGaijiInString(text.mid(i + 1, barPos - (i + 1)));
				const QString rubyStr = text.mid(barPos + 1, closeBrace - (barPos + 1)).trimmed();
				if( !baseStr.isEmpty() && !rubyStr.isEmpty() ) {
					out += QStringLiteral("\\ruby{%1}{%2}").arg(escapeLaTeXText(baseStr), escapeLaTeXText(rubyStr));
					i = closeBrace + 1;
					continue;
				}
			}
		}

		//	ルビ（|漢字《ルビ》 / ｜漢字《ルビ》）
		if( (ch == QChar('|') || ch == QChar(0xFF5C)) && i + 4 < len ) {
			qsizetype openAng = -1;
			qsizetype closeAng = -1;
			for( qsizetype pos = i + 1; pos < len; ++pos ) {
				const QChar c = text[pos];
				if( c == QChar('\n') || c == QChar('|') || c == QChar(0xFF5C) || c == QChar(0x300B) )
					break;
				if( c == QChar(0x300A) ) {
					openAng = pos;
					break;
				}
			}
			if( openAng > i + 1 ) {
				for( qsizetype pos = openAng + 1; pos < len; ++pos ) {
					const QChar c = text[pos];
					if( c == QChar('\n') || c == QChar(0x300A) )
						break;
					if( c == QChar(0x300B) ) {
						closeAng = pos;
						break;
					}
				}
			}
			if( openAng > i + 1 && closeAng > openAng + 1 ) {
				const QString baseStr = resolveAozoraGaijiInString(text.mid(i + 1, openAng - (i + 1)));
				const QString rubyStr = text.mid(openAng + 1, closeAng - (openAng + 1)).trimmed();
				if( !baseStr.isEmpty() && !rubyStr.isEmpty() ) {
					out += QStringLiteral("\\ruby{%1}{%2}").arg(escapeLaTeXText(baseStr), escapeLaTeXText(rubyStr));
					i = closeAng + 1;
					continue;
				}
			}
		}

		//	ルビ（漢字《ルビ》：| / ｜ 省略形式）
		if( ch == QChar(0x300A) && !out.isEmpty() && i + 2 < len ) {
			qsizetype kanjiCount = 0;
			const qsizetype olen = out.size();
			while( kanjiCount < olen && isRubyKanjiChar(out[olen - 1 - kanjiCount]) )
				++kanjiCount;
			if( kanjiCount > 0 ) {
				qsizetype closeAng = -1;
				for( qsizetype pos = i + 1; pos < len; ++pos ) {
					const QChar c = text[pos];
					if( c == QChar('\n') || c == QChar(0x300A) )
						break;
					if( c == QChar(0x300B) ) {
						closeAng = pos;
						break;
					}
				}
				if( closeAng > i + 1 ) {
					const QString rubyStr = text.mid(i + 1, closeAng - (i + 1)).trimmed();
					if( !rubyStr.isEmpty() ) {
						const QString baseStr = out.right(kanjiCount);
						out.chop(kanjiCount);
						out += QStringLiteral("\\ruby{%1}{%2}").arg(baseStr, escapeLaTeXText(rubyStr));
						i = closeAng + 1;
						continue;
					}
				}
			}
		}

		//	青空文庫外字注記（※［＃「目＋爭」、第3水準1-88-85］ / ※［＃...、U+XXXX］）
		if( ch == QChar(0x203B) ) {
			qsizetype nextPos = i;
			QString resolved;
			if( tryParseAozoraGaiji(text, i, nextPos, resolved) ) {
				if( nextPos + 2 < len && text[nextPos] == QChar(0x300A) ) {
					qsizetype closeAng = -1;
					for( qsizetype pos = nextPos + 1; pos < len; ++pos ) {
						const QChar c = text[pos];
						if( c == QChar('\n') || c == QChar(0x300A) )
							break;
						if( c == QChar(0x300B) ) {
							closeAng = pos;
							break;
						}
					}
					if( closeAng > nextPos + 1 ) {
						const QString rubyStr = text.mid(nextPos + 1, closeAng - (nextPos + 1)).trimmed();
						if( !rubyStr.isEmpty() ) {
							qsizetype kanjiCount = 0;
							const qsizetype olen = out.size();
							while( kanjiCount < olen && isRubyKanjiChar(out[olen - 1 - kanjiCount]) )
								++kanjiCount;
							const QString prefixKanji = (kanjiCount > 0) ? out.right(kanjiCount) : QString();
							if( kanjiCount > 0 )
								out.chop(kanjiCount);
							out += QStringLiteral("\\ruby{%1}{%2}").arg(prefixKanji + escapeLaTeXText(resolved), escapeLaTeXText(rubyStr));
							i = closeAng + 1;
							continue;
						}
					}
				}
				out += escapeLaTeXText(resolved);
				i = nextPos;
				continue;
			}
		}

		//	HTML 文字実体参照
		if( ch == QChar('&') ) {
			const QStringView rest = QStringView(text).mid(i);
			if( rest.startsWith(u"&nbsp;", Qt::CaseInsensitive) )      { out += QChar('~'); i += 6; continue; }
			if( rest.startsWith(u"&amp;", Qt::CaseInsensitive) )       { out += QStringLiteral(R"(\&)"); i += 5; continue; }
			if( rest.startsWith(u"&lt;", Qt::CaseInsensitive) )        { out += QStringLiteral(R"(\textless{})"); i += 4; continue; }
			if( rest.startsWith(u"&gt;", Qt::CaseInsensitive) )        { out += QStringLiteral(R"(\textgreater{})"); i += 4; continue; }
			if( rest.startsWith(u"&quot;", Qt::CaseInsensitive) )      { out += QChar('"'); i += 6; continue; }
			if( rest.startsWith(u"&apos;", Qt::CaseInsensitive) )      { out += QChar('\''); i += 6; continue; }
		}

		//	インラインコード（`...` / ``...``）
		if( ch == QChar('`') ) {
			qsizetype ticks = 0;
			while( i + ticks < len && text[i + ticks] == QChar('`') )
				++ticks;
			qsizetype closePos = -1;
			for( qsizetype pos = i + ticks; pos < len; ) {
				if( text[pos] == QChar('`') ) {
					qsizetype run = 0;
					while( pos + run < len && text[pos + run] == QChar('`') )
						++run;
					if( run == ticks ) {
						closePos = pos;
						break;
					}
					pos += run;
				} else {
					++pos;
				}
			}
			if( closePos > i + ticks ) {
				QString code = text.mid(i + ticks, closePos - (i + ticks));
				if( code.size() >= 2 && code.startsWith(QChar(' ')) && code.endsWith(QChar(' ')) )
					code = code.mid(1, code.size() - 2);
				out += QStringLiteral(R"(\texttt{)") + escapeLaTeXText(code) + QChar('}');
				i = closePos + ticks;
				continue;
			}
		}

		//	インライン数式（$...$）※元の TeX ソースをそのまま出力
		if( ch == QChar('$') && i + 1 < len && text[i + 1] != QChar('$') && text[i + 1] != QChar(' ') ) {
			qsizetype closePos = -1;
			for( qsizetype pos = i + 1; pos < len; ++pos ) {
				if( text[pos] == QChar('\\') && pos + 1 < len ) { ++pos; continue; }
				if( text[pos] == QChar('$') ) {
					if( pos > i + 1 && text[pos - 1] != QChar(' ') && (pos + 1 >= len || text[pos + 1] != QChar('$')) ) {
						closePos = pos;
						break;
					}
				}
			}
			if( closePos > i + 1 ) {
				out += QChar('$') + text.mid(i + 1, closePos - (i + 1)).trimmed() + QChar('$');
				i = closePos + 1;
				continue;
			}
		}

		//	インライン画像（![alt](src){width=...}）
		if( ch == QChar('!') && i + 1 < len && text[i + 1] == QChar('[') ) {
			const qsizetype closeB = text.indexOf(QChar(']'), i + 2);
			if( closeB > i + 1 && closeB + 1 < len && text[closeB + 1] == QChar('(') ) {
				const qsizetype closeP = text.indexOf(QChar(')'), closeB + 2);
				if( closeP > closeB + 2 ) {
					const QString src = text.mid(closeB + 2, closeP - (closeB + 2)).trimmed();
					QString widthSpec;
					qsizetype nextIdx = closeP + 1;
					if( nextIdx < len && text[nextIdx] == QChar('{') ) {
						const qsizetype closeBrace = text.indexOf(QChar('}'), nextIdx + 1);
						if( closeBrace > nextIdx ) {
							static const QRegularExpression reW(QStringLiteral(R"(width\s*=\s*["']?([^\s"'\}]+))"), QRegularExpression::CaseInsensitiveOption);
							if( const auto m = reW.match(text.mid(nextIdx + 1, closeBrace - nextIdx - 1)); m.hasMatch() )
								widthSpec = m.captured(1);
							nextIdx = closeBrace + 1;
						}
					}
					out += QStringLiteral(R"(\includegraphics[%1]{%2})").arg(latexWidthOptFromSpec(widthSpec), src);
					i = nextIdx;
					continue;
				}
			}
		}

		//	図表・数式相互参照（{@tbl:name} / {@fig:name} / {@eq:name}）
		if( ch == QChar('{') && i + 4 < len && text[i + 1] == QChar('@') ) {
			qsizetype closeBrace = -1;
			for( qsizetype pos = i + 2; pos < len; ++pos ) {
				if( text[pos] == QChar('}') ) { closeBrace = pos; break; }
				if( text[pos].isSpace() || text[pos] == QChar('{') ) break;
			}
			if( closeBrace > i + 2 ) {
				const QString key = text.mid(i + 2, closeBrace - (i + 2));
				const QString lowerKey = key.toLower();
				if( lowerKey.startsWith(QStringLiteral("tbl:")) || lowerKey.startsWith(QStringLiteral("fig:")) ) {
					const bool isTbl = lowerKey.startsWith(QStringLiteral("tbl:"));
					const bool isJa = (s_activeLaTeXLang >= 0)
						? (s_activeLaTeXLang != 0)
						: ([]() {
							const int lang = QSettings().value(QStringLiteral("language"), 0).toInt();
							return (lang == 2) || (lang == 0 && QLocale::system().language() == QLocale::Japanese);
						}());
					const QString pref = isTbl
						? (isJa ? QStringLiteral("表") : QStringLiteral("Table~"))
						: (isJa ? QStringLiteral("図") : QStringLiteral("Figure~"));
					out += pref + QStringLiteral("\\ref{%1}").arg(lowerKey);
					i = closeBrace + 1;
					continue;
				}
				if( lowerKey.startsWith(QStringLiteral("eq:")) && lowerKey.size() > 3 ) {
					const bool isJa = (s_activeLaTeXLang >= 0)
						? (s_activeLaTeXLang != 0)
						: ([]() {
							const int lang = QSettings().value(QStringLiteral("language"), 0).toInt();
							return (lang == 2) || (lang == 0 && QLocale::system().language() == QLocale::Japanese);
						}());
					const QString pref = isJa ? QStringLiteral("式") : QStringLiteral("Eq.~");
					out += pref + QStringLiteral("\\eqref{%1}").arg(lowerKey);
					i = closeBrace + 1;
					continue;
				}
			}
		}

		//	インライン脚注（^[脚注テキスト]）
		if( ch == QChar('^') && i + 1 < len && text[i + 1] == QChar('[') ) {
			int bdepth = 1;
			qsizetype closeB = -1;
			for( qsizetype pos = i + 2; pos < len; ++pos ) {
				if( text[pos] == QChar('\\') && pos + 1 < len ) { ++pos; continue; }
				if( text[pos] == QChar('[') ) ++bdepth;
				else if( text[pos] == QChar(']') ) {
					if( --bdepth == 0 ) { closeB = pos; break; }
				}
			}
			if( closeB > i + 2 ) {
				const QString fnBody = text.mid(i + 2, closeB - (i + 2)).trimmed();
				if( !fnBody.isEmpty() ) {
					out += (inMovingArg ? QStringLiteral(R"(\protect\footnote{)") : QStringLiteral(R"(\footnote{)"))
						+ convertInlineToLaTeX(fnBody, depth + 1, false) + QChar('}');
					i = closeB + 1;
					continue;
				}
			}
		}

		//	リンク（[text](url)）および Pandoc スパン（[text]{...}）
		if( ch == QChar('[') ) {
			int bdepth = 1;
			qsizetype closeB = -1;
			for( qsizetype pos = i + 1; pos < len; ++pos ) {
				if( text[pos] == QChar('\\') && pos + 1 < len ) { ++pos; continue; }
				if( text[pos] == QChar('[') ) ++bdepth;
				else if( text[pos] == QChar(']') ) {
					if( --bdepth == 0 ) { closeB = pos; break; }
				}
			}
			if( closeB > i + 1 && closeB + 1 < len ) {
				if( text[closeB + 1] == QChar('(') ) {
					const qsizetype closeP = text.indexOf(QChar(')'), closeB + 2);
					if( closeP > closeB + 2 ) {
						const QString label = text.mid(i + 1, closeB - (i + 1));
						const QString href = text.mid(closeB + 2, closeP - (closeB + 2)).trimmed();
						out += QStringLiteral(R"(\href{%1}{%2})").arg(escapeLaTeXUrl(href), convertInlineToLaTeX(label, depth + 1));
						i = closeP + 1;
						continue;
					}
				} else if( text[closeB + 1] == QChar('{') ) {
					const qsizetype closeBrace = text.indexOf(QChar('}'), closeB + 2);
					if( closeBrace > closeB + 2 ) {
						const QString label = text.mid(i + 1, closeB - (i + 1));
						const QString attrs = text.mid(closeB + 2, closeBrace - (closeB + 2));
						QString inner = convertInlineToLaTeX(label, depth + 1);
						if( attrs.contains(QStringLiteral("font-weight"), Qt::CaseInsensitive) && attrs.contains(QStringLiteral("bold"), Qt::CaseInsensitive) )
							inner = QStringLiteral(R"(\textbf{)") + inner + QChar('}');
						if( attrs.contains(QStringLiteral("font-style"), Qt::CaseInsensitive) && attrs.contains(QStringLiteral("italic"), Qt::CaseInsensitive) )
							inner = QStringLiteral(R"(\textit{)") + inner + QChar('}');
						out += inner;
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
				out += QStringLiteral(R"(\textbf{\textit{)") + convertInlineToLaTeX(text.mid(i + 3, closePos - (i + 3)), depth + 1) + QStringLiteral("}}");
				i = closePos + 3;
				continue;
			}
		}

		//	太字（**...**）
		if( ch == QChar('*') && i + 2 < len && text[i + 1] == QChar('*') && text[i + 2] != QChar(' ') ) {
			const qsizetype closePos = findClosingDelim(text, i + 2, QStringLiteral("**"));
			if( closePos > i + 2 ) {
				out += QStringLiteral(R"(\textbf{)") + convertInlineToLaTeX(text.mid(i + 2, closePos - (i + 2)), depth + 1) + QChar('}');
				i = closePos + 2;
				continue;
			}
		}

		//	打ち消し線（~~...~~）
		if( ch == QChar('~') && i + 2 < len && text[i + 1] == QChar('~') && text[i + 2] != QChar(' ') ) {
			const qsizetype closePos = findClosingDelim(text, i + 2, QStringLiteral("~~"));
			if( closePos > i + 2 ) {
				out += QStringLiteral(R"(\sout{)") + convertInlineToLaTeX(text.mid(i + 2, closePos - (i + 2)), depth + 1) + QChar('}');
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
					qsizetype run = 1;
					while( pos + run < len && text[pos + run] == QChar('*') ) ++run;
					if( run == 2 ) { pos += 1; continue; }
					if( text[pos - 1] != QChar(' ') ) {
						closePos = pos + run - 1;
						break;
					}
					pos += run - 1;
				}
			}
			if( closePos > i + 1 ) {
				out += QStringLiteral(R"(\textit{)") + convertInlineToLaTeX(text.mid(i + 1, closePos - (i + 1)), depth + 1) + QChar('}');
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
					out += QStringLiteral(R"(\textsuperscript{)") + convertInlineToLaTeX(text.mid(i + 2, closeBrace - (i + 2)), depth + 1) + QChar('}');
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
					while( numEnd < len && text[numEnd].isDigit() ) ++numEnd;
					out += QStringLiteral(R"(\textsuperscript{)") + escapeLaTeXText(text.mid(i + 1, numEnd - (i + 1))) + QChar('}');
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
				out += QStringLiteral(R"(\textsubscript{)") + convertInlineToLaTeX(text.mid(i + 2, closeBrace - (i + 2)), depth + 1) + QChar('}');
				i = closeBrace + 1;
				continue;
			}
		}

		//	ソフト改行（:br:）※行頭・連続改行時は \mbox{}\\ として "There's no line here to end." を防止
		if( ch == QChar(':') && i + 4 <= len && QStringView(text).mid(i, 4) == u":br:" ) {
			const QString trimmedOut = out.trimmed();
			if( trimmedOut.isEmpty() || trimmedOut.endsWith(QStringLiteral(R"(\\)")) )
				out += QStringLiteral(R"(\mbox{}\\)");
			else
				out += QStringLiteral(R"(\\)");
			i += 4;
			continue;
		}

		//	HTML <br> / <sup> / <sub>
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
					const QString trimmedOut = out.trimmed();
					if( trimmedOut.isEmpty() || trimmedOut.endsWith(QStringLiteral(R"(\\)")) )
						out += QStringLiteral(R"(\mbox{}\\)");
					else
						out += QStringLiteral(R"(\\)");
					i = p + 1;
					continue;
				}
			}
			if( i + 5 <= len && (rest.startsWith(u"<sup>", Qt::CaseInsensitive) || rest.startsWith(u"<sub>", Qt::CaseInsensitive)) ) {
				const bool isSup = rest.startsWith(u"<sup>", Qt::CaseInsensitive);
				const QString closeTag = isSup ? QStringLiteral("</sup>") : QStringLiteral("</sub>");
				const qsizetype closeIdx = text.indexOf(closeTag, i + 5, Qt::CaseInsensitive);
				if( closeIdx > i + 5 ) {
					out += (isSup ? QStringLiteral(R"(\textsuperscript{)") : QStringLiteral(R"(\textsubscript{)"))
						+ convertInlineToLaTeX(text.mid(i + 5, closeIdx - (i + 5)), depth + 1) + QChar('}');
					i = closeIdx + closeTag.size();
					continue;
				}
			}
		}

		//	裸の URL（http:// / https://）
		if( ch == QChar('h') || ch == QChar('H') ) {
			const QStringView rest = QStringView(text).mid(i);
			const qsizetype schemeLen = rest.startsWith(u"https://", Qt::CaseInsensitive) ? 8
				: (rest.startsWith(u"http://", Qt::CaseInsensitive) ? 7 : 0);
			if( schemeLen > 0 && i + schemeLen < len ) {
				qsizetype urlEnd = i + schemeLen;
				int parenDepth = 0;
				while( urlEnd < len ) {
					const QChar uc = text[urlEnd];
					if( uc.isSpace() || uc.unicode() >= 0x80 || uc == QChar('<') || uc == QChar('>')
						|| uc == QChar('"') || uc == QChar('\'') || uc == QChar('`') )
						break;
					if( uc == QChar('(') ) ++parenDepth;
					else if( uc == QChar(')') ) { if( parenDepth == 0 ) break; --parenDepth; }
					++urlEnd;
				}
				while( urlEnd > i + schemeLen ) {
					const QChar last = text[urlEnd - 1];
					if( last == QChar('.') || last == QChar(',') || last == QChar(';')
						|| last == QChar(':') || last == QChar('!') || last == QChar('?')
						|| last == QChar(']') || last == QChar('}') )
						--urlEnd;
					else
						break;
				}
				if( urlEnd > i + schemeLen ) {
					out += QStringLiteral(R"(\url{)") + escapeLaTeXUrl(text.mid(i, urlEnd - i)) + QChar('}');
					i = urlEnd;
					continue;
				}
			}
		}

		out += escapeLaTeXText(QString(ch));
		++i;
	}
	return out;
}

QString formatLaTeXAuthor(const QString &rawAuthor)
{
	if( !rawAuthor.contains(QStringLiteral("@[")) )
		return convertInlineToLaTeX(rawAuthor);

	QStringList affiliations;
	QString authorsPart;
	const qsizetype plen = rawAuthor.size();
	qsizetype segStart = 0;
	bool prevWasAff = false;
	auto daggersTex = [](int count) -> QString {
		QString d;
		for( int k = 0; k < count; ++k )
			d += QStringLiteral(R"(\dag)");
		return QStringLiteral(R"(\textsuperscript{)") + d + QChar('}');
	};
	for( qsizetype pos = 0; pos < plen; ) {
		if( rawAuthor[pos] == QChar('\\') && pos + 1 < plen ) { pos += 2; continue; }
		if( rawAuthor[pos] == QChar('@') && pos + 1 < plen && rawAuthor[pos + 1] == QChar('[') ) {
			const qsizetype closeB = rawAuthor.indexOf(QChar(']'), pos + 2);
			if( closeB > pos + 2 ) {
				const QString aff = rawAuthor.mid(pos + 2, closeB - (pos + 2)).trimmed();
				if( !aff.isEmpty() ) {
					if( pos > segStart ) {
						authorsPart += convertInlineToLaTeX(rawAuthor.mid(segStart, pos - segStart));
						prevWasAff = false;
					}
					int affIdx = static_cast<int>(affiliations.indexOf(aff));
					if( affIdx < 0 ) {
						affIdx = static_cast<int>(affiliations.size());
						affiliations.append(aff);
					}
					if( prevWasAff )
						authorsPart += QStringLiteral(R"(\textsuperscript{,})");
					authorsPart += daggersTex(affIdx + 1);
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
		authorsPart += convertInlineToLaTeX(rawAuthor.mid(segStart));
	if( affiliations.isEmpty() )
		return authorsPart;

	QString affLine;
	for( int ai = 0; ai < affiliations.size(); ++ai ) {
		if( ai > 0 )
			affLine += QStringLiteral(R"( \quad )");
		affLine += daggersTex(ai + 1) + QStringLiteral(R"(\,)") + convertInlineToLaTeX(affiliations[ai]);
	}
	return authorsPart + QStringLiteral(R"( \\[0.5em] \small )") + affLine;
}

QString renderTableToLaTeX(
	const QList<QStringList> &rows,
	const QVector<Qt::Alignment> &aligns,
	int headerRows,
	const QString &topCaption,
	const QString &bottomCaption,
	bool inMulticols = false,
	RichTableStyle tableStyle = RichTableStyle::Grid)
{
	if( rows.isEmpty() )
		return QString();
	int nCols = 0;
	for( const QStringList &r : rows )
		nCols = qMax(nCols, static_cast<int>(r.size()));
	if( nCols <= 0 )
		return QString();

	const int nRows = static_cast<int>(rows.size());
	const bool isGrid = (tableStyle == RichTableStyle::Grid);
	QVector<QVector<QString>> grid(nRows, QVector<QString>(nCols));
	for( int r = 0; r < nRows; ++r ) {
		for( int c = 0; c < rows[r].size() && c < nCols; ++c )
			grid[r][c] = rows[r][c].trimmed();
	}

	QString colSpec = isGrid ? QStringLiteral("|") : QString();
	for( int c = 0; c < nCols; ++c ) {
		const Qt::Alignment al = (c < aligns.size()) ? aligns[c] : Qt::AlignLeft;
		const QString ch = ((al & Qt::AlignHCenter) != 0) ? QStringLiteral("c")
			: (((al & Qt::AlignRight) != 0) ? QStringLiteral("r") : QStringLiteral("l"));
		colSpec += isGrid ? (ch + QStringLiteral("|")) : ch;
	}

	auto formatTableCaption = [](const QString &cap) -> QString {
		QString lblKey;
		QString cleanCap = extractCaptionLabel(cap, &lblKey);
		static const QRegularExpression kNumberedCap(
			QStringLiteral(R"(^\s*(?:表|Table)\s*[0-9０-９]+(?:\.[0-9０-９]+)*\.?\s*)"),
			QRegularExpression::CaseInsensitiveOption);
		const QRegularExpressionMatch m = kNumberedCap.match(cleanCap);
		const bool alreadyNumbered = m.hasMatch();
		//	\label がある場合は \captionof* だとカウンタが進まず \ref がズレるため、手動番号を剥がして \captionof を使う
		const bool useStarred = alreadyNumbered && lblKey.isEmpty();
		if( alreadyNumbered && !lblKey.isEmpty() )
			cleanCap = cleanCap.mid(m.capturedLength()).trimmed();
		QString res = QStringLiteral("%1{table}{%2}\n")
			.arg(useStarred ? QStringLiteral("\\captionof*") : QStringLiteral("\\captionof"),
				 convertInlineToLaTeX(cleanCap, 0, true));
		if( !lblKey.isEmpty() )
			res += QStringLiteral("\\label{%1}\n").arg(lblKey);
		return res;
	};

	QString out;
	out += QStringLiteral("\\begin{center}\n");
	if( inMulticols )
		out += QStringLiteral("\\small\n");
	if( !topCaption.isEmpty() )
		out += formatTableCaption(topCaption);
	if( inMulticols )
		out += QStringLiteral("\\resizebox{\\ifdim\\width>\\linewidth\\linewidth\\else\\width\\fi}{!}{%\n");
	const QString topRule = (tableStyle == RichTableStyle::Booktabs)
		? QStringLiteral("\\toprule\n")
		: ((tableStyle == RichTableStyle::AcademicJp) ? QStringLiteral("\\hline\\hline\n") : QStringLiteral("\\hline\n"));
	out += QStringLiteral("\\begin{tabular}{%1}\n%2").arg(colSpec, topRule);

	auto makeMcSpec = [isGrid](int c, const QString &alCh) -> QString {
		if( !isGrid )
			return alCh;
		return (c == 0) ? (QStringLiteral("|") + alCh + QStringLiteral("|")) : (alCh + QStringLiteral("|"));
	};

	QVector<QVector<int>> coveredColSpan(nRows, QVector<int>(nCols, 0));
	for( int r = 0; r < nRows; ++r ) {
		const bool isHdr = (r < headerRows);
		QStringList cellStrs;
		for( int c = 0; c < nCols; ) {
			if( coveredColSpan[r][c] > 0 ) {
				const int span = coveredColSpan[r][c];
				if( span > 1 ) {
					const QString mcSpec = makeMcSpec(c, QStringLiteral("c"));
					cellStrs.append(QStringLiteral(R"(\multicolumn{%1}{%2}{})").arg(span).arg(mcSpec));
				} else {
					cellStrs.append(QString());
				}
				c += span;
				continue;
			}
			if( grid[r][c] == QStringLiteral("^") && r > 0 ) {
				int span = 1;
				while( c + span < nCols && grid[r][c + span] == QStringLiteral("<") )
					++span;
				if( span > 1 ) {
					const QString mcSpec = makeMcSpec(c, QStringLiteral("c"));
					cellStrs.append(QStringLiteral(R"(\multicolumn{%1}{%2}{})").arg(span).arg(mcSpec));
				} else {
					cellStrs.append(QString());
				}
				c += span;
				continue;
			}
			int colSpan = 1;
			while( c + colSpan < nCols && grid[r][c + colSpan] == QStringLiteral("<") )
				++colSpan;
			int rowSpan = 1;
			while( r + rowSpan < nRows && grid[r + rowSpan][c] == QStringLiteral("^") )
				++rowSpan;
			if( rowSpan > 1 ) {
				for( int dr = 1; dr < rowSpan; ++dr )
					coveredColSpan[r + dr][c] = colSpan;
			}
			QString content = convertInlineToLaTeX(grid[r][c]);
			if( isHdr && !content.isEmpty() )
				content = QStringLiteral(R"(\textbf{)") + content + QChar('}');
			if( rowSpan > 1 )
				content = QStringLiteral(R"(\multirow{%1}{*}{%2})").arg(rowSpan).arg(content);
			if( colSpan > 1 ) {
				const Qt::Alignment al = (c < aligns.size()) ? aligns[c] : Qt::AlignLeft;
				const QString alCh = ((al & Qt::AlignHCenter) != 0) ? QStringLiteral("c")
					: (((al & Qt::AlignRight) != 0) ? QStringLiteral("r") : QStringLiteral("l"));
				const QString mcSpec = makeMcSpec(c, alCh);
				content = QStringLiteral(R"(\multicolumn{%1}{%2}{%3})").arg(colSpan).arg(mcSpec, content);
			}
			cellStrs.append(content);
			c += colSpan;
		}
		out += cellStrs.join(QStringLiteral(" & ")) + QStringLiteral(" \\\\\n");
		if( isGrid ) {
			out += QStringLiteral("\\hline\n");
		} else if( r == headerRows - 1 && headerRows > 0 && headerRows < nRows ) {
			out += (tableStyle == RichTableStyle::Booktabs)
				? QStringLiteral("\\midrule\n")
				: QStringLiteral("\\hline\n");
		} else if( r == nRows - 1 ) {
			out += (tableStyle == RichTableStyle::Booktabs)
				? QStringLiteral("\\bottomrule\n")
				: QStringLiteral("\\hline\n");
		}
	}
	if( inMulticols )
		out += QStringLiteral("\\end{tabular}%\n}\n");
	else
		out += QStringLiteral("\\end{tabular}\n");
	if( !bottomCaption.isEmpty() )
		out += formatTableCaption(bottomCaption);
	out += QStringLiteral("\\end{center}\n\n");
	return out;
}

} // namespace

QString MarkdownPreview::toLaTeX(const QString &docTitle) const
{
	QString normalized = currentMarkdown();
	normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	normalized.replace(QChar('\r'), QChar('\n'));
	const QStringList lines = normalized.split(QChar('\n'));

	//	参考文献定義（{#ref:name}）を事前収集（前方参照対応）
	QHash<QString, QString> latexRefLabels;
	{
		bool inFence = false;
		QChar fenceCh;
		int fenceLen = 0;
		int refNum = 0;
		for( const QString &l : lines ) {
			if( inFence ) {
				if( isMatchingCodeFenceClose(l, fenceCh, fenceLen) )
					inFence = false;
				continue;
			}
			if( parseCodeFenceOpen(l, fenceCh, fenceLen) ) {
				inFence = true;
				continue;
			}
			const qsizetype slen = l.size();
			for( qsizetype p = 0; p < slen; ++p ) {
				if( l[p] == QChar('\\') && p + 1 < slen ) { ++p; continue; }
				if( l[p] == QChar('{') && p + 6 < slen && l[p + 1] == QChar('#') ) {
					qsizetype closeB = -1;
					for( qsizetype q = p + 2; q < slen; ++q ) {
						if( l[q] == QChar('}') ) { closeB = q; break; }
						if( l[q].isSpace() || l[q] == QChar('{') ) break;
					}
					if( closeB > p + 6 ) {
						const QString key = l.mid(p + 2, closeB - (p + 2)).toLower();
						if( key.startsWith(QStringLiteral("ref:")) && key.size() > 4 ) {
							if( !latexRefLabels.contains(key) ) {
								++refNum;
								latexRefLabels.insert(key, QStringLiteral("[%1]").arg(refNum));
							}
							p = closeB;
						}
					}
				}
			}
		}
	}
	ScopedRefLabels latexRefGuard(&latexRefLabels);

	//	用紙サイズ・余白・フォントサイズ
	QString paperOpt = QStringLiteral("a4paper");
	if( m_printPageSizeId == static_cast<int>(QPageSize::A3) ) paperOpt = QStringLiteral("a3paper");
	else if( m_printPageSizeId == static_cast<int>(QPageSize::A5) ) paperOpt = QStringLiteral("a5paper");
	else if( m_printPageSizeId == static_cast<int>(QPageSize::B4) ) paperOpt = QStringLiteral("b4paper");
	else if( m_printPageSizeId == static_cast<int>(QPageSize::B5) ) paperOpt = QStringLiteral("b5paper");
	else if( m_printPageSizeId == static_cast<int>(QPageSize::Letter) ) paperOpt = QStringLiteral("letterpaper");
	const int basePt = qBound(8, qRound(font().pointSizeF() > 0.0 ? font().pointSizeF() : 10.0), 12);
	QStringList clsOpts;
	clsOpts << paperOpt << QStringLiteral("%1pt").arg(basePt);
	if( m_printLandscape )
		clsOpts << QStringLiteral("landscape");

	QString docTitleTex;
	QString docSubtitleTex;
	QString docAuthorTex;
	bool hasTitleMeta = false;
	bool emittedMaketitle = false;

	int desiredCols = qBound(1, m_printColumns, 4);
	int docPageLayoutOverride = -1;
	int activeMulticols = 0;
	bool usedMulticols = false;
	RichTableStyle activeTableStyle = RichTableStyle::Grid;
	Qt::Alignment activeTableAlign = Qt::AlignLeft;
	int activeLangOverride = -1;
	bool usedEnglishLang = false;
	ScopedLaTeXLang latexLangGuard(-1);
	bool usedBooktabs = false;

	QString body;
	QVector<QString> listStack;	//	"itemize" / "enumerate"
	QVector<int> listIndentStack;
	bool inParagraph = false;

	auto endParagraph = [&]() {
		if( inParagraph ) {
			body += QStringLiteral("\n\n");
			inParagraph = false;
		}
	};
	auto closeListsTo = [&](int targetIndent) {
		while( !listStack.isEmpty() && listIndentStack.back() >= targetIndent ) {
			body += QStringLiteral("\\end{%1}\n").arg(listStack.back());
			listStack.pop_back();
			listIndentStack.pop_back();
		}
	};
	auto closeAllLists = [&]() {
		if( !listStack.isEmpty() ) {
			closeListsTo(0);
			body += QChar('\n');
		}
	};
	auto flushMaketitleIfNeeded = [&]() {
		if( hasTitleMeta && !emittedMaketitle ) {
			body += QStringLiteral("\\maketitle\n\n");
			emittedMaketitle = true;
		}
	};
	auto syncColumnsForBody = [&]() {
		const int target = (desiredCols >= 2) ? desiredCols : 0;
		if( target == activeMulticols )
			return;
		endParagraph();
		closeAllLists();
		if( activeMulticols >= 2 )
			body += QStringLiteral("\\end{multicols}\n\n");
		activeMulticols = target;
		if( activeMulticols >= 2 ) {
			body += QStringLiteral("\\begin{multicols}{%1}\n").arg(activeMulticols);
			usedMulticols = true;
		}
	};

	bool inHtmlComment = false;
	bool inStyleBlock = false;
	bool styleIsFence = false;
	int latexCenterDepth = 0;
	QString pendingTopCaption;
	QString pendingFigureCaption;
	auto formatFigureCaptionLaTeX = [](const QString &cap) -> QString {
		QString lblKey;
		QString cleanCap = extractCaptionLabel(cap, &lblKey);
		static const QRegularExpression kNumberedFigCap(
			QStringLiteral(R"(^\s*(?:図|Fig\.?|Figure)\s*[0-9０-９]+(?:\.[0-9０-９]+)*\.?\s*)"),
			QRegularExpression::CaseInsensitiveOption);
		const QRegularExpressionMatch m = kNumberedFigCap.match(cleanCap);
		const bool alreadyNumbered = m.hasMatch();
		const bool useStarred = alreadyNumbered && lblKey.isEmpty();
		if( alreadyNumbered && !lblKey.isEmpty() )
			cleanCap = cleanCap.mid(m.capturedLength()).trimmed();
		QString res = QStringLiteral("%1{figure}{%2}\n")
			.arg(useStarred ? QStringLiteral("\\captionof*") : QStringLiteral("\\captionof"),
				 convertInlineToLaTeX(cleanCap, 0, true));
		if( !lblKey.isEmpty() )
			res += QStringLiteral("\\label{%1}\n").arg(lblKey);
		return res;
	};

	for( qsizetype ln = 0; ln < lines.size(); ++ln ) {
		const QString &rawLine = lines[ln];
		if( inStyleBlock ) {
			if( styleIsFence ) {
				if( isStyleFenceClose(rawLine) ) { inStyleBlock = false; styleIsFence = false; }
			} else if( rawLine.contains(QStringLiteral("</style>"), Qt::CaseInsensitive) ) {
				inStyleBlock = false;
			}
			continue;
		}
		if( !inHtmlComment ) {
			int colTmp = (desiredCols == m_printColumns) ? 0 : desiredCols;
			parseHtmlCommentDirectives(rawLine, colTmp, docPageLayoutOverride);
			desiredCols = (colTmp > 0) ? qBound(1, colTmp, 4) : qBound(1, m_printColumns, 4);
		}
		bool commentOnly = false;
		const QString line = stripHtmlComments(rawLine, inHtmlComment, commentOnly);
		if( commentOnly )
			continue;
		{
			int colTmp = (desiredCols == m_printColumns) ? 0 : desiredCols;
			if( parseColonLayoutDirective(line, colTmp, docPageLayoutOverride, nullptr, nullptr, nullptr, &activeTableStyle, &activeTableAlign, &activeLangOverride) ) {
				desiredCols = (colTmp > 0) ? qBound(1, colTmp, 4) : qBound(1, m_printColumns, 4);
				s_activeLaTeXLang = activeLangOverride;
				if( activeLangOverride == 0 )
					usedEnglishLang = true;
				continue;
			}
		}
		{
			bool forcePage = false;
			if( parseAozoraPageBreakDirective(line, forcePage) ) {
				endParagraph();
				closeAllLists();
				flushMaketitleIfNeeded();
				body += forcePage ? QStringLiteral("\\clearpage\n\n") : QStringLiteral("\\columnbreak\n\n");
				continue;
			}
		}
		{
			const int prevCenter = latexCenterDepth;
			if( parseAozoraCenterAlignBlockDirective(line, latexCenterDepth) ) {
				endParagraph();
				closeAllLists();
				flushMaketitleIfNeeded();
				syncColumnsForBody();
				if( prevCenter == 0 && latexCenterDepth > 0 )
					body += QStringLiteral("\\begin{center}\n");
				else if( prevCenter > 0 && latexCenterDepth == 0 )
					body += QStringLiteral("\\end{center}\n\n");
				continue;
			}
		}

		//	:::style / <style> スキップ
		if( isStyleFenceOpen(line) ) {
			inStyleBlock = true;
			styleIsFence = true;
			continue;
		}
		{
			const QString ts = line.trimmed();
			if( ts.startsWith(QStringLiteral("<style"), Qt::CaseInsensitive)
				&& ts.size() >= 7 && (ts[6] == QChar('>') || ts[6].isSpace()) )
			{
				if( !ts.contains(QStringLiteral("</style>"), Qt::CaseInsensitive) ) {
					inStyleBlock = true;
					styleIsFence = false;
				}
				continue;
			}
		}

		//	:::abstract / :::abstruct ... :::
		if( isAbstractFenceOpen(line) ) {
			endParagraph();
			closeAllLists();
			flushMaketitleIfNeeded();
			if( activeMulticols >= 2 ) {
				body += QStringLiteral("\\end{multicols}\n\n");
				activeMulticols = 0;
			}
			body += QStringLiteral("\\begin{abstract}\n");
			while( ++ln < lines.size() ) {
				if( isStyleFenceClose(lines[ln]) )
					break;
				bool absCmt = false;
				const QString inner = stripHtmlComments(lines[ln], inHtmlComment, absCmt);
				if( absCmt ) continue;
				if( inner.trimmed().isEmpty() )
					body += QChar('\n');
				else
					body += convertInlineToLaTeX(inner) + QChar('\n');
			}
			body += QStringLiteral("\\end{abstract}\n\n");
			continue;
		}

		//	::subtitle / ::author
		QString parsedText;
		if( const int metaKind = parseTitleMetaDirective(line, parsedText); metaKind > 0 ) {
			if( !emittedMaketitle ) {
				hasTitleMeta = true;
				if( metaKind == 1 )
					docSubtitleTex = convertInlineToLaTeX(parsedText);
				else
					docAuthorTex = formatLaTeXAuthor(parsedText);
			} else {
				endParagraph();
				syncColumnsForBody();
				body += QStringLiteral("\\begin{center}%1\\end{center}\n\n").arg(convertInlineToLaTeX(parsedText));
			}
			continue;
		}

		//	::toc
		if( parseTocDirectiveLine(line) ) {
			endParagraph();
			closeAllLists();
			flushMaketitleIfNeeded();
			body += QStringLiteral("\\tableofcontents\n\n");
			continue;
		}

		//	Figure: キャプション
		{
			QString figCap;
			if( parseFigureCaption(line, figCap) ) {
				endParagraph();
				closeAllLists();
				QString a, s, w, h;
				const bool nextIsImg = (ln + 1 < lines.size())
					&& (isSvgFenceLine(lines[ln + 1]) || isBase64ImageFenceLine(lines[ln + 1]) || parseStandaloneImageLine(lines[ln + 1], a, s, w, h));
				if( nextIsImg ) {
					pendingFigureCaption = figCap;
				} else {
					flushMaketitleIfNeeded();
					syncColumnsForBody();
					body += QStringLiteral("\\begin{center}\n") + formatFigureCaptionLaTeX(figCap) + QStringLiteral("\\end{center}\n\n");
				}
				continue;
			}
		}

		//	Table: キャプション（直後が表の場合）
		{
			QString capText;
			if( ln + 1 < lines.size() && parseTableCaption(line, capText)
				&& (isCsvFenceLine(lines[ln + 1]) || findGfmSepLine(lines, static_cast<int>(ln + 1)) > static_cast<int>(ln + 1)) )
			{
				endParagraph();
				pendingTopCaption = capText;
				continue;
			}
		}

		//	CSV テーブル
		int csvHeaderRows = 1;
		QString csvWidthSpec;
		if( isCsvFenceLine(line, &csvHeaderRows, &csvWidthSpec) ) {
			endParagraph();
			closeAllLists();
			flushMaketitleIfNeeded();
			syncColumnsForBody();
			QList<QStringList> rows;
			bool inQuotes = false;
			bool csvInCmt = false;
			QStringList curFields;
			QString curField;
			QChar csvFCh; int csvFLen = 0;
			parseCodeFenceOpen(line, csvFCh, csvFLen);
			while( ++ln < lines.size() && !isMatchingCodeFenceClose(lines[ln], csvFCh, csvFLen) ) {
				bool cmtOnly = false;
				const QString cleaned = inQuotes ? lines[ln] : stripHtmlComments(lines[ln], csvInCmt, cmtOnly);
				if( !inQuotes && (cmtOnly || cleaned.trimmed().isEmpty()) )
					continue;
				if( parseCsvRowLine(cleaned, inQuotes, curFields, curField) )
					rows.append(curFields);
			}
			if( inQuotes && (!curFields.isEmpty() || !curField.isEmpty()) ) {
				curFields.append(curField.trimmed());
				rows.append(curFields);
			}
			QString footCap;
			if( ln + 1 < lines.size() && parseTableCaption(lines[ln + 1], footCap) )
				++ln;
			body += renderTableToLaTeX(rows, {}, csvHeaderRows, pendingTopCaption, footCap, activeMulticols >= 2, activeTableStyle);
			if( activeTableStyle == RichTableStyle::Booktabs )
				usedBooktabs = true;
			pendingTopCaption.clear();
			continue;
		}

		//	SVG / Base64 画像 / Keisen / コードブロック
		if( isSvgFenceLine(line) || isBase64ImageFenceLine(line) ) {
			const bool isSvg = isSvgFenceLine(line);
			endParagraph();
			closeAllLists();
			QChar fCh; int fLen = 0;
			parseCodeFenceOpen(line, fCh, fLen);
			while( ++ln < lines.size() && !isMatchingCodeFenceClose(lines[ln], fCh, fLen) ) {}
			QString botFigCap;
			if( ln + 1 < lines.size() && parseFigureCaption(lines[ln + 1], botFigCap) )
				++ln;
			body += isSvg
				? QStringLiteral("% [SVG block omitted in LaTeX export]\n")
				: QStringLiteral("% [Base64 embedded image omitted in LaTeX export]\n");
			if( !pendingFigureCaption.isEmpty() || !botFigCap.isEmpty() ) {
				flushMaketitleIfNeeded();
				syncColumnsForBody();
				body += QStringLiteral("\\begin{center}\n");
				if( !pendingFigureCaption.isEmpty() )
					body += formatFigureCaptionLaTeX(pendingFigureCaption);
				if( !botFigCap.isEmpty() )
					body += formatFigureCaptionLaTeX(botFigCap);
				body += QStringLiteral("\\end{center}\n");
				pendingFigureCaption.clear();
			}
			body += QChar('\n');
			continue;
		}
		{
			QChar codeFCh; int codeFLen = 0;
			if( isKeisenFence(line) || parseCodeFenceOpen(line, codeFCh, codeFLen) ) {
				if( codeFCh.isNull() )
					parseCodeFenceOpen(line, codeFCh, codeFLen);
				endParagraph();
				closeAllLists();
				flushMaketitleIfNeeded();
				syncColumnsForBody();
				body += QStringLiteral("\\begin{verbatim}\n");
				while( ++ln < lines.size() && !isMatchingCodeFenceClose(lines[ln], codeFCh, codeFLen) )
					body += lines[ln] + QChar('\n');
				body += QStringLiteral("\\end{verbatim}\n\n");
				continue;
			}
		}

		//	ディスプレイ数式（$$ ... $$ {#eq:name}）
		{
			QString firstMath;
			bool singleLineMath = false;
			QString eqLabel;
			if( isMathFenceStartLine(line, &firstMath, &singleLineMath, &eqLabel) ) {
				endParagraph();
				closeAllLists();
				flushMaketitleIfNeeded();
				syncColumnsForBody();
				QStringList mathLines;
				if( !firstMath.isEmpty() )
					mathLines.append(firstMath);
				if( !singleLineMath ) {
					while( ++ln < lines.size() ) {
						QString beforeClose;
						QString endEqLbl;
						if( isMathFenceEndLine(lines[ln], &beforeClose, &endEqLbl) ) {
							if( eqLabel.isEmpty() && !endEqLbl.isEmpty() )
								eqLabel = endEqLbl;
							if( !beforeClose.isEmpty() )
								mathLines.append(beforeClose);
							break;
						}
						mathLines.append(lines[ln]);
					}
				}
				QString innerEqLbl;
				const QString formula = extractEquationLabel(mathLines.join(QChar('\n')).trimmed(), &innerEqLbl);
				if( eqLabel.isEmpty() && !innerEqLbl.isEmpty() )
					eqLabel = innerEqLbl;
				if( !eqLabel.isEmpty() ) {
					body += QStringLiteral("\\begin{equation}\n\\label{%1}\n%2\n\\end{equation}\n\n").arg(eqLabel, formula);
				} else {
					body += QStringLiteral("\\[\n") + formula + QStringLiteral("\n\\]\n\n");
				}
				continue;
			}
		}

		//	水平線（--- / *** / ___）
		{
			const QString tr = line.trimmed();
			if( tr.size() >= 3 && (tr[0] == QChar('-') || tr[0] == QChar('*') || tr[0] == QChar('_')) ) {
				int cnt = 0;
				bool hrOk = true;
				for( const QChar c : tr ) {
					if( c == tr[0] ) ++cnt;
					else if( c != QChar(' ') && c != QChar('\t') ) { hrOk = false; break; }
				}
				if( hrOk && cnt >= 3 ) {
					endParagraph();
					closeAllLists();
					flushMaketitleIfNeeded();
					if( activeMulticols >= 2 )
						body += QStringLiteral("\\columnbreak\n\n");
					else
						body += QStringLiteral("\\noindent\\hrulefill\n\n");
					continue;
				}
			}
		}

		//	GFM テーブル
		if( ln + 1 < lines.size() ) {
			QVector<Qt::Alignment> aligns;
			const int sepLn = findGfmSepLine(lines, static_cast<int>(ln), &aligns);
			if( sepLn > static_cast<int>(ln) ) {
				endParagraph();
				closeAllLists();
				flushMaketitleIfNeeded();
				syncColumnsForBody();
				const int gfmHeaderRows = sepLn - static_cast<int>(ln);
				QList<QStringList> rows;
				for( int hln = static_cast<int>(ln); hln < sepLn; ++hln ) {
					QStringList hCells;
					parseGfmRow(lines[hln], hCells);
					rows.append(hCells);
				}
				ln = sepLn;
				bool tblCmt = false;
				while( ln + 1 < lines.size() ) {
					bool cmtOnly = false;
					const QString cleaned = stripHtmlComments(lines[ln + 1], tblCmt, cmtOnly);
					if( cmtOnly ) { ++ln; continue; }
					QStringList rowCells;
					if( !parseGfmRow(cleaned, rowCells) )
						break;
					++ln;
					rows.append(rowCells);
				}
				QString footCap;
				if( ln + 1 < lines.size() && parseTableCaption(lines[ln + 1], footCap) )
					++ln;
				body += renderTableToLaTeX(rows, aligns, gfmHeaderRows, pendingTopCaption, footCap, activeMulticols >= 2, activeTableStyle);
				if( activeTableStyle == RichTableStyle::Booktabs )
					usedBooktabs = true;
				pendingTopCaption.clear();
				continue;
			}
		}

		//	見出し（# .. ######）
		if( const int lv = parseHeadingLine(line, parsedText); lv > 0 ) {
			endParagraph();
			closeAllLists();
			if( lv == 1 && !emittedMaketitle && docTitleTex.isEmpty() ) {
				docTitleTex = convertInlineToLaTeX(parsedText.trimmed(), 0, true);
				hasTitleMeta = true;
				continue;
			}
			flushMaketitleIfNeeded();
			syncColumnsForBody();
			QString numRest;
			const bool numbered = stripAutoHeadingPrefix(parsedText, numRest);
			const QString titleTex = convertInlineToLaTeX((numbered ? numRest : parsedText).trimmed(), 0, true);
			QString cmd;
			if( lv <= 2 ) cmd = numbered ? QStringLiteral("\\section") : QStringLiteral("\\section*");
			else if( lv == 3 ) cmd = numbered ? QStringLiteral("\\subsection") : QStringLiteral("\\subsection*");
			else if( lv == 4 ) cmd = numbered ? QStringLiteral("\\subsubsection") : QStringLiteral("\\subsubsection*");
			else cmd = numbered ? QStringLiteral("\\paragraph") : QStringLiteral("\\paragraph*");
			body += QStringLiteral("%1{%2}\n\n").arg(cmd, titleTex);
			continue;
		}

		//	引用（> ...）
		QString quoteText;
		if( parseQuoteLine(line, quoteText) ) {
			endParagraph();
			closeAllLists();
			flushMaketitleIfNeeded();
			syncColumnsForBody();
			body += QStringLiteral("\\begin{quote}\n");
			body += convertInlineToLaTeX(quoteText) + QChar('\n');
			while( ln + 1 < lines.size() ) {
				bool qCmt = inHtmlComment;
				bool qCmtOnly = false;
				const QString nextClean = stripHtmlComments(lines[ln + 1], qCmt, qCmtOnly);
				if( qCmtOnly ) { inHtmlComment = qCmt; ++ln; continue; }
				if( !parseQuoteLine(nextClean, quoteText) ) break;
				inHtmlComment = qCmt;
				++ln;
				body += convertInlineToLaTeX(quoteText) + QChar('\n');
			}
			body += QStringLiteral("\\end{quote}\n\n");
			continue;
		}

		//	チェックボックス・箇条書き・番号付きリスト
		int indent = 0;
		bool checked = false;
		int parsedNum = 1;
		if( parseCheckboxLine(line, indent, checked, parsedText) ) {
			endParagraph();
			flushMaketitleIfNeeded();
			syncColumnsForBody();
			while( !listStack.isEmpty() && listIndentStack.back() > indent ) {
				body += QStringLiteral("\\end{%1}\n").arg(listStack.back());
				listStack.pop_back();
				listIndentStack.pop_back();
			}
			if( listStack.isEmpty() || listIndentStack.back() < indent || listStack.back() != QStringLiteral("itemize") ) {
				if( !listStack.isEmpty() && listIndentStack.back() == indent ) {
					body += QStringLiteral("\\end{%1}\n").arg(listStack.back());
					listStack.pop_back();
					listIndentStack.pop_back();
				}
				body += QStringLiteral("\\begin{itemize}\n");
				listStack.append(QStringLiteral("itemize"));
				listIndentStack.append(indent);
			}
			body += QStringLiteral("  \\item[%1] %2\n").arg(checked ? QStringLiteral("$\\boxtimes$") : QStringLiteral("$\\square$"), convertInlineToLaTeX(parsedText));
			continue;
		}
		if( parseListLine(line, indent, parsedText) ) {
			endParagraph();
			flushMaketitleIfNeeded();
			syncColumnsForBody();
			while( !listStack.isEmpty() && listIndentStack.back() > indent ) {
				body += QStringLiteral("\\end{%1}\n").arg(listStack.back());
				listStack.pop_back();
				listIndentStack.pop_back();
			}
			if( listStack.isEmpty() || listIndentStack.back() < indent || listStack.back() != QStringLiteral("itemize") ) {
				if( !listStack.isEmpty() && listIndentStack.back() == indent ) {
					body += QStringLiteral("\\end{%1}\n").arg(listStack.back());
					listStack.pop_back();
					listIndentStack.pop_back();
				}
				body += QStringLiteral("\\begin{itemize}\n");
				listStack.append(QStringLiteral("itemize"));
				listIndentStack.append(indent);
			}
			body += QStringLiteral("  \\item %1\n").arg(convertInlineToLaTeX(parsedText));
			continue;
		}
		if( parseNumListLine(line, indent, parsedNum, parsedText) ) {
			endParagraph();
			flushMaketitleIfNeeded();
			syncColumnsForBody();
			while( !listStack.isEmpty() && listIndentStack.back() > indent ) {
				body += QStringLiteral("\\end{%1}\n").arg(listStack.back());
				listStack.pop_back();
				listIndentStack.pop_back();
			}
			if( listStack.isEmpty() || listIndentStack.back() < indent || listStack.back() != QStringLiteral("enumerate") ) {
				if( !listStack.isEmpty() && listIndentStack.back() == indent ) {
					body += QStringLiteral("\\end{%1}\n").arg(listStack.back());
					listStack.pop_back();
					listIndentStack.pop_back();
				}
				body += QStringLiteral("\\begin{enumerate}\n");
				listStack.append(QStringLiteral("enumerate"));
				listIndentStack.append(indent);
			}
			body += QStringLiteral("  \\item %1\n").arg(convertInlineToLaTeX(parsedText));
			continue;
		}

		//	単独画像行
		QString imgAlt, imgSrc, imgWSpec, imgHSpec, imgTrimSpec;
		if( parseStandaloneImageLine(line, imgAlt, imgSrc, imgWSpec, imgHSpec, &imgTrimSpec) ) {
			endParagraph();
			closeAllLists();
			flushMaketitleIfNeeded();
			syncColumnsForBody();
			QString botFigCap;
			if( ln + 1 < lines.size() && parseFigureCaption(lines[ln + 1], botFigCap) )
				++ln;
			body += QStringLiteral("\\begin{center}\n");
			if( !pendingFigureCaption.isEmpty() ) {
				body += formatFigureCaptionLaTeX(pendingFigureCaption);
				pendingFigureCaption.clear();
			}
			QString igOpts = latexWidthOptFromSpec(imgWSpec);
			QRect trimR;
			if( parseImageTrimRect(imgTrimSpec, trimR) ) {
				const QString localPath = resolvePreviewImagePath(imgSrc, baseUrl());
				const QImage srcImg = loadCachedImage(localPath);
				if( !srcImg.isNull() ) {
					const QSizeF logSz = srcImg.deviceIndependentSize();
					const QRect logRect(0, 0, qMax(1, qRound(logSz.width())), qMax(1, qRound(logSz.height())));
					const QRect clipped = logRect.intersected(trimR);
					if( !clipped.isEmpty() ) {
						//	96dpi 論理ピクセル → PDF/LaTeX 標準 bp (1/72 inch) へ換算
						constexpr double kPxToBp = 72.0 / 96.0;
						const double trimL = clipped.left() * kPxToBp;
						const double trimT = clipped.top() * kPxToBp;
						const double trimRbp = (logRect.width() - (clipped.left() + clipped.width())) * kPxToBp;
						const double trimB = (logRect.height() - (clipped.top() + clipped.height())) * kPxToBp;
						igOpts += QStringLiteral(",trim=%1bp %2bp %3bp %4bp,clip")
							.arg(trimL, 0, 'f', 1).arg(trimB, 0, 'f', 1).arg(trimRbp, 0, 'f', 1).arg(trimT, 0, 'f', 1);
					}
				}
			}
			body += QStringLiteral("\\includegraphics[%1]{%2}\n").arg(igOpts, imgSrc);
			if( !botFigCap.isEmpty() )
				body += formatFigureCaptionLaTeX(botFigCap);
			body += QStringLiteral("\\end{center}\n\n");
			continue;
		}

		//	空行
		const QString trimmed = line.trimmed();
		if( trimmed.isEmpty() ) {
			endParagraph();
			closeAllLists();
			continue;
		}

		//	<div> / </div> タグのみの行はスキップ
		if( trimmed.compare(QStringLiteral("</div>"), Qt::CaseInsensitive) == 0
			|| (trimmed.startsWith(QStringLiteral("<div"), Qt::CaseInsensitive) && trimmed.endsWith(QChar('>'))) )
		{
			continue;
		}

		//	通常段落（空行なしのインデント／URL 継続行は同一段落内改行 \\ とする）
		closeAllLists();
		flushMaketitleIfNeeded();
		syncColumnsForBody();
		const bool isIndentedCont = !line.isEmpty() && (line[0] == QChar(' ') || line[0] == QChar('\t'));
		const bool isUrlCont = trimmed.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)
			|| trimmed.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive);
		if( inParagraph ) {
			if( isIndentedCont || isUrlCont ) {
				body += QStringLiteral(" \\\\\n") + convertInlineToLaTeX(trimmed);
			} else {
				body += QStringLiteral("\n\n") + convertInlineToLaTeX(line);
			}
		} else {
			body += convertInlineToLaTeX(line);
			inParagraph = true;
		}
	}

	endParagraph();
	closeAllLists();
	if( latexCenterDepth > 0 ) {
		body += QStringLiteral("\\end{center}\n\n");
		latexCenterDepth = 0;
	}
	flushMaketitleIfNeeded();
	if( activeMulticols >= 2 )
		body += QStringLiteral("\\end{multicols}\n");

	//	プリアンブル構築（LuaLaTeX / ltjsarticle 準拠）
	QString tex;
	tex += QStringLiteral("% Generated by viMarkdown (compile with lualatex)\n");
	tex += QStringLiteral("\\documentclass[%1]{ltjsarticle}\n").arg(clsOpts.join(QChar(',')));
	tex += QStringLiteral("\\usepackage[top=%1mm,bottom=%2mm,left=%3mm,right=%4mm]{geometry}\n")
		.arg(m_printMarginTopMm).arg(m_printMarginBottomMm).arg(m_printMarginLeftMm).arg(m_printMarginRightMm);
	tex += QStringLiteral("\\usepackage{amsmath,amssymb}\n");
	tex += QStringLiteral("\\usepackage{graphicx}\n");
	tex += QStringLiteral("\\usepackage{array,multirow}\n");
	if( usedBooktabs )
		tex += QStringLiteral("\\usepackage{booktabs}\n");
	tex += QStringLiteral("\\usepackage{caption}\n");
	if( usedEnglishLang ) {
		tex += QStringLiteral("\\renewcommand{\\tablename}{Table}\n");
		tex += QStringLiteral("\\renewcommand{\\figurename}{Figure}\n");
	}
	if( usedMulticols )
		tex += QStringLiteral("\\usepackage{multicol}\n");
	if( body.contains(QStringLiteral("\\ruby{")) )
		tex += QStringLiteral("\\usepackage{luatexja-ruby}\n");
	tex += QStringLiteral("\\usepackage[normalem]{ulem}\n");
	tex += QStringLiteral("\\usepackage[colorlinks=true,urlcolor=blue,linkcolor=black]{hyperref}\n");
	tex += QStringLiteral("\\setlength{\\parindent}{0pt}\n\n");

	if( hasTitleMeta ) {
		QString fullTitle = !docTitleTex.isEmpty() ? docTitleTex : escapeLaTeXText(docTitle);
		if( !docSubtitleTex.isEmpty() )
			fullTitle += QStringLiteral(R"( \\[0.4em] \large )") + docSubtitleTex;
		tex += QStringLiteral("\\title{%1}\n").arg(fullTitle);
		if( !docAuthorTex.isEmpty() )
			tex += QStringLiteral("\\author{%1}\n").arg(docAuthorTex);
		tex += QStringLiteral("\\date{}\n\n");
	}

	tex += QStringLiteral("\\begin{document}\n\n");
	tex += body;
	tex += QStringLiteral("\\end{document}\n");
	return tex;
}

void MarkdownPreview::paintEvent(QPaintEvent *event)
{
	RichTextEdit::paintEvent(event);
}
