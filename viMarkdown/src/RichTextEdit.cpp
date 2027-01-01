#include "RichTextEdit.h"

#include <QApplication>
#include <QClipboard>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QEvent>
#include <QFocusEvent>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QInputMethod>
#include <QKeyEvent>
#include <QMap>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QPen>
#include <QPointer>
#include <QResizeEvent>
#include <QScrollBar>
#include <QSet>
#include <QTextCharFormat>
#include <QTextLayout>
#include <QTextOption>
#include <QTimer>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
QFont resolveMonospaceFont(qreal pt)
{
	static const QStringList kCandidates = {
		QStringLiteral("BIZ UDGothic"),
		QStringLiteral("Consolas"),
		QStringLiteral("MS Gothic"),
	};
	for( const QString &name : kCandidates ) {
		if( QFontDatabase::hasFamily(name) ) {
			QFont f(name);
			if( pt > 0.0 )
				f.setPointSizeF(pt);
			return f;
		}
	}
	QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
	if( pt > 0.0 )
		f.setPointSizeF(pt);
	return f;
}

QTextCharFormat toTextCharFormat(const RichCharStyle &st, const QFont &baseFont, bool isDark)
{
	QTextCharFormat cf;
	const qreal basePt = (baseFont.pointSizeF() > 0.0) ? baseFont.pointSizeF() : 10.0;
	const qreal pt = (st.fontPointSize > 0.0) ? st.fontPointSize : basePt;
	if( st.monospace ) {
		QFont mf = resolveMonospaceFont(pt);
		if( st.bold ) mf.setBold(true);
		if( st.italic ) mf.setItalic(true);
		cf.setFont(mf);
		cf.setBackground(st.background.isValid() ? st.background : (isDark ? QColor(0x33, 0x38, 0x42) : QColor(0xEA, 0xEC, 0xEF)));
	} else {
		if( !st.fontFamily.isEmpty() )
			cf.setFontFamilies({st.fontFamily});
		if( st.fontPointSize > 0.0 )
			cf.setFontPointSize(st.fontPointSize);
		if( st.bold )
			cf.setFontWeight(QFont::Bold);
		if( st.italic )
			cf.setFontItalic(true);
		if( st.background.isValid() )
			cf.setBackground(st.background);
	}
	if( st.strikeOut )
		cf.setFontStrikeOut(true);
	if( st.underline || !st.linkHref.isEmpty() )
		cf.setFontUnderline(true);
	if( st.foreground.isValid() )
		cf.setForeground(st.foreground);
	else if( !st.linkHref.isEmpty() )
		cf.setForeground(isDark ? QColor(0x6C, 0xB6, 0xFF) : QColor(0x00, 0x55, 0xCC));
	if( st.verticalAlign > 0 )
		cf.setVerticalAlignment(QTextCharFormat::AlignSuperScript);
	else if( st.verticalAlign < 0 )
		cf.setVerticalAlignment(QTextCharFormat::AlignSubScript);
	if( st.letterSpacingPct > 0.0 ) {
		cf.setFontLetterSpacingType(QFont::PercentageSpacing);
		cf.setFontLetterSpacing(st.letterSpacingPct);
	}
	return cf;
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

bool isCjkJustifyChar(QChar c)
{
	const ushort u = c.unicode();
	return (u >= 0x3000 && u <= 0x303F)
		|| (u >= 0x3040 && u <= 0x309F)
		|| (u >= 0x30A0 && u <= 0x30FF)
		|| (u >= 0x31F0 && u <= 0x31FF)
		|| (u >= 0x3400 && u <= 0x4DBF)
		|| (u >= 0x4E00 && u <= 0x9FFF)
		|| (u >= 0xF900 && u <= 0xFAFF)
		|| (u >= 0xFF01 && u <= 0xFF60)
		|| (u >= 0xFFE0 && u <= 0xFFE6);
}

bool isHangingPunctuation(QChar c)
{
	const ushort u = c.unicode();
	return u == 0x3001	//	、
		|| u == 0x3002	//	。
		|| u == 0xFF0C	//	，
		|| u == 0xFF0E;	//	．
}

bool isFullwidthOpeningBracket(QChar c)
{
	const ushort u = c.unicode();
	return u == 0x3008	//	〈
		|| u == 0x300A	//	《
		|| u == 0x300C	//	「
		|| u == 0x300E	//	『
		|| u == 0x3010	//	【
		|| u == 0x3014	//	〔
		|| u == 0x3016	//	〖
		|| u == 0x3018	//	〘
		|| u == 0x301A	//	〚
		|| u == 0xFF08	//	（
		|| u == 0xFF3B	//	［
		|| u == 0xFF5B;	//	｛
}

bool isFullwidthClosingBracket(QChar c)
{
	const ushort u = c.unicode();
	return u == 0x3009	//	〉
		|| u == 0x300B	//	》
		|| u == 0x300D	//	」
		|| u == 0x300F	//	』
		|| u == 0x3011	//	】
		|| u == 0x3015	//	〕
		|| u == 0x3017	//	〗
		|| u == 0x3019	//	〙
		|| u == 0x301B	//	〛
		|| u == 0xFF09	//	）
		|| u == 0xFF3D	//	］
		|| u == 0xFF5D;	//	｝
}

bool isJapaneseScriptChar(QChar c)
{
	const ushort u = c.unicode();
	return (u >= 0x3040 && u <= 0x309F)	//	ひらがな
		|| (u >= 0x30A0 && u <= 0x30FF)	//	カタカナ
		|| (u >= 0x31F0 && u <= 0x31FF)	//	カタカナ拡張
		|| (u >= 0x3400 && u <= 0x4DBF)	//	CJK 統合漢字拡張 A
		|| (u >= 0x4E00 && u <= 0x9FFF)	//	CJK 統合漢字
		|| (u >= 0xF900 && u <= 0xFAFF);	//	CJK 互換漢字
}

bool isWesternScriptChar(QChar c)
{
	const ushort u = c.unicode();
	return (u >= 'A' && u <= 'Z')
		|| (u >= 'a' && u <= 'z')
		|| (u >= '0' && u <= '9')
		|| (u >= 0x00C0 && u <= 0x024F);
}

//	和文・欧文間のアキ（0=OFF, 2=二分(1/2em), 3=三分(1/3em), 4=四分(1/4em)）および
//	連続約物の半角詰め（例: ）。 / ）、 / ）（ / 、「）を各文字の letterSpacing 配列へ算出
bool computeJaEnQuarterSpacing(
	const QString &text,
	const std::vector<RichInlineSpan> &spans,
	const std::vector<RichInlineObject> &inlineObjects,
	const QFont &blkFont,
	QVector<qreal> &outSpacing,
	int jaEnSpacingDiv = 4,
	bool compressConsecutivePunct = true,
	RichJaEnFontCache *fontCache = nullptr)
{
	const int len = static_cast<int>(text.size());
	if( len == 0 || (len < 2 && inlineObjects.empty()) ) {
		outSpacing.clear();
		return false;
	}

	//	同一フォントの連続ブロックではインスタンス単位キャッシュで QFontMetricsF 構築コストを削減
	qreal spaceW = 0.0;
	qreal emW = 0.0;
	qreal nbspW = 0.0;
	if( fontCache && fontCache->valid && fontCache->font == blkFont ) {
		spaceW = fontCache->spaceW;
		emW = fontCache->emW;
		nbspW = fontCache->nbspW;
	} else {
		const QFontMetricsF fm(blkFont);
		spaceW = fm.horizontalAdvance(QChar(' '));
		emW = fm.horizontalAdvance(QChar(0x3042));
		if( emW <= 0.5 )
			emW = spaceW * 2.0;
		nbspW = fm.horizontalAdvance(QChar(0x00A0));
		if( fontCache ) {
			fontCache->font = blkFont;
			fontCache->spaceW = spaceW;
			fontCache->emW = emW;
			fontCache->nbspW = nbspW;
			fontCache->valid = true;
		}
	}

	bool any = false;
	auto ensureOut = [&]() {
		if( !any ) {
			outSpacing.assign(len, 0.0);
			any = true;
		}
	};

	const bool hasInlineObj = !inlineObjects.empty();
	QVector<bool> isInlineObj;
	if( hasInlineObj ) {
		isInlineObj.assign(len, false);
		for( const RichInlineObject &obj : inlineObjects ) {
			if( obj.charIndex >= 0 && obj.charIndex < len && obj.logicalWidth > 0.0 ) {
				isInlineObj[obj.charIndex] = true;
				ensureOut();
				outSpacing[obj.charIndex] = obj.logicalWidth - nbspW;
			}
		}
	}

	if( len < 2 )
		return any;

	bool hasMonoSpan = false;
	for( const RichInlineSpan &sp : spans ) {
		if( sp.style.monospace && sp.length > 0 ) {
			hasMonoSpan = true;
			break;
		}
	}
	QVector<bool> isMono;
	if( hasMonoSpan ) {
		isMono.assign(len, false);
		for( const RichInlineSpan &sp : spans ) {
			if( !sp.style.monospace || sp.length <= 0 )
				continue;
			const int s = qBound(0, sp.start, len);
			const int e = qBound(s, sp.start + sp.length, len);
			for( int k = s; k < e; ++k )
				isMono[k] = true;
		}
	}

	const QChar *raw = text.constData();

	//	連続約物の半角詰め（閉じ括弧＋句読点/括弧、句読点＋括弧）
	if( compressConsecutivePunct ) {
		const qreal halfEmW = emW * 0.5;
		for( int k = 0; k < len - 1; ++k ) {
			if( (hasInlineObj && (isInlineObj[k] || isInlineObj[k + 1]))
				|| (hasMonoSpan && (isMono[k] || isMono[k + 1])) )
				continue;
			const QChar a = raw[k];
			if( a.unicode() < 0x3000 )
				continue;
			const QChar b = raw[k + 1];
			if( b.unicode() < 0x3000 )
				continue;
			const bool compress =
				(isFullwidthClosingBracket(a)
					&& (isHangingPunctuation(b) || isFullwidthClosingBracket(b) || isFullwidthOpeningBracket(b)))
				|| (isHangingPunctuation(a)
					&& (isFullwidthOpeningBracket(b) || isFullwidthClosingBracket(b)));
			if( compress && halfEmW > 0.5 ) {
				ensureOut();
				outSpacing[k] -= halfEmW;
			}
		}
	}

	if( jaEnSpacingDiv <= 0 || spaceW <= 0.5 )
		return any;

	const int div = qBound(2, jaEnSpacingDiv, 4);
	const qreal targetGap = emW / static_cast<qreal>(div);

	for( int k = 0; k < len - 1; ++k ) {
		const QChar a = raw[k];
		const QChar b = raw[k + 1];
		if( hasInlineObj && isInlineObj[k] ) {
			if( isJapaneseScriptChar(b) ) {
				ensureOut();
				outSpacing[k] += targetGap;
			}
			continue;
		}
		//	パターン B: 和文 + 半角空白 + 欧文 / 欧文 + 半角空白 + 和文
		if( b == QChar(' ') && k + 2 < len && !(hasInlineObj && (isInlineObj[k + 1] || isInlineObj[k + 2])) ) {
			const QChar c = raw[k + 2];
			if( !(hasMonoSpan && isMono[k] && isMono[k + 1] && isMono[k + 2])
				&& ((isJapaneseScriptChar(a) && isWesternScriptChar(c))
					|| (isWesternScriptChar(a) && isJapaneseScriptChar(c))) )
			{
				const qreal delta = targetGap - spaceW;
				if( qAbs(delta) >= 1e-4 ) {
					ensureOut();
					outSpacing[k + 1] += delta;
				}
				++k;
				continue;
			}
		}
		if( hasInlineObj && isInlineObj[k + 1] ) {
			if( isJapaneseScriptChar(a) ) {
				ensureOut();
				outSpacing[k] += targetGap;
			}
			continue;
		}
		//	パターン A: 和文 + 欧文 / 欧文 + 和文（直接隣接）
		if( hasMonoSpan && isMono[k] && isMono[k + 1] )
			continue;
		if( (isJapaneseScriptChar(a) && isWesternScriptChar(b))
			|| (isWesternScriptChar(a) && isJapaneseScriptChar(b)) )
		{
			ensureOut();
			outSpacing[k] += targetGap;
		}
	}
	return any;
}

void appendSpacingFormatRanges(const QVector<qreal> &spacings, QList<QTextLayout::FormatRange> &outFormats)
{
	const int len = static_cast<int>(spacings.size());
	int k = 0;
	while( k < len ) {
		const qreal val = spacings[k];
		if( qAbs(val) < 1e-4 ) {
			++k;
			continue;
		}
		int end = k + 1;
		while( end < len && qAbs(spacings[end] - val) < 1e-4 )
			++end;
		QTextCharFormat fmt;
		fmt.setFontLetterSpacingType(QFont::AbsoluteSpacing);
		fmt.setFontLetterSpacing(val);
		QTextLayout::FormatRange fr;
		fr.start = k;
		fr.length = end - k;
		fr.format = fmt;
		outFormats.append(fr);
		k = end;
	}
}

struct JustifyLineSnapshot {
	int start = 0;
	int length = 0;
	QPointF pos;
	qreal width = 0.0;
	qreal naturalWidth = 0.0;
	qreal ascent = 0.0;
	qreal height = 0.0;
	int hungChars = 0;
	bool hasHyphen = false;
	qreal hyphenWidth = 0.0;
	QFont hyphenFont;
	QColor hyphenColor;
	QColor hyphenBgColor;
};

bool setExactLineLength(QTextLine &line, int targetLen, int totalTextLen = -1, QTextLayout *layout = nullptr)
{
	if( targetLen <= 0 )
		return false;
	if( totalTextLen > 0 && line.textStart() + targetLen >= totalTextLen ) {
		line.setLineWidth(1.0e7);
		if( line.textLength() == targetLen )
			return true;
	}
	line.setNumColumns(targetLen);
	if( line.textLength() == targetLen )
		return true;
	int arg = targetLen;
	for( int tries = 0; tries < 8; ++tries ) {
		const int diff = targetLen - line.textLength();
		if( diff == 0 )
			return true;
		arg += diff;
		if( arg <= 0 )
			break;
		line.setNumColumns(arg);
	}
	if( line.textLength() == targetLen )
		return true;
	//	WrapAtWordBoundaryOrAnywhere で単語途中切りが収束しない場合、一時的に WrapAnywhere で確定する
	if( layout ) {
		const QTextOption savedOpt = layout->textOption();
		if( savedOpt.wrapMode() != QTextOption::WrapAnywhere ) {
			QTextOption anyOpt = savedOpt;
			anyOpt.setWrapMode(QTextOption::WrapAnywhere);
			layout->setTextOption(anyOpt);
			line.setNumColumns(targetLen);
			if( line.textLength() != targetLen ) {
				int anyArg = targetLen;
				for( int tries = 0; tries < 8; ++tries ) {
					const int diff = targetLen - line.textLength();
					if( diff == 0 )
						break;
					anyArg += diff;
					if( anyArg <= 0 )
						break;
					line.setNumColumns(anyArg);
				}
			}
			layout->setTextOption(savedOpt);
		}
	}
	return line.textLength() == targetLen;
}

bool isLineStartProhibited(QChar c)
{
	if( isHangingPunctuation(c) || isFullwidthClosingBracket(c) )
		return true;
	const ushort u = c.unicode();
	switch( u ) {
	case ',': case '.': case '!': case '?': case ':': case ';':
	case ')': case ']': case '}':
	case 0x30FB: // ・
	case 0x30FC: // ー
	case 0x3005: // 々
	case 0x309D: case 0x309E: case 0x30FD: case 0x30FE: // ゝゞヽヾ
	case 0x3041: case 0x3043: case 0x3045: case 0x3047: case 0x3049: // ぁぃぅぇぉ
	case 0x3063: case 0x3083: case 0x3085: case 0x3087: case 0x308E: // っゃゅょゎ
	case 0x30A1: case 0x30A3: case 0x30A5: case 0x30A7: case 0x30A9: // ァィゥェォ
	case 0x30C3: case 0x30E3: case 0x30E5: case 0x30E7: case 0x30EE: // ッャュョヮ
	case 0x30F5: case 0x30F6: // ヵヶ
	case 0xFF01: case 0xFF1F: case 0xFF1A: case 0xFF1B: // ！？：；
		return true;
	default:
		return false;
	}
}

bool isLineEndProhibited(QChar c)
{
	if( isFullwidthOpeningBracket(c) )
		return true;
	const ushort u = c.unicode();
	return u == '(' || u == '[' || u == '{';
}

bool isIdentChar(QChar c)
{
	const ushort u = c.unicode();
	return (u >= 'A' && u <= 'Z')
		|| (u >= 'a' && u <= 'z')
		|| (u >= '0' && u <= '9')
		|| u == '_';
}

struct WordSplitCandidate {
	int offset = 0;
	bool addHyphen = false;
};

//	CamelCase（大文字の手前、ハイフンあり）および snake_case（'_' の直後、ハイフンなし）の分割候補を返す
//	※前後ともに最低 2 文字以上残る位置のみ候補とする
QVector<WordSplitCandidate> findIdentifierSplitCandidates(const QString &text, int wordStart, int wordEnd)
{
	QVector<WordSplitCandidate> out;
	const int wordLen = wordEnd - wordStart;
	if( wordLen < 4 )
		return out;
	for( int k = 2; k <= wordLen - 2; ++k ) {
		const QChar prev = text[wordStart + k - 1];
		const QChar cur = text[wordStart + k];
		if( prev == QChar('_') && cur != QChar('_') ) {
			out.append({k, false});
		} else if( prev.isLower() && cur.isUpper() ) {
			out.append({k, true});
		} else if( prev.isUpper() && cur.isUpper()
			&& (k + 1 < wordLen) && text[wordStart + k + 1].isLower() )
		{
			out.append({k, true});
		}
	}
	return out;
}

struct KnuthPlassLineSpec {
	int start = 0;
	int length = 0;
	int hungChars = 0;
	bool hasHyphen = false;
};

//	Knuth-Plass 段落最適行分割（純粋計算モジュール：異常入力・候補過多・解なし時は空配列を返し Greedy へフォールバック）
QVector<KnuthPlassLineSpec> computeKnuthPlassBreaks(
	const QString &text,
	const QFont &blkFont,
	const QList<QTextLayout::FormatRange> &initFormats,
	const std::vector<RichInlineObject> &inlineObjects,
	const std::vector<RichRubySpan> &rubySpans,
	qreal lineWidth,
	bool hangingPunctuation,
	bool lineEndHalfWidth)
{
	const int textLen = static_cast<int>(text.size());
	if( textLen < 4 || textLen > 12000 || lineWidth < 40.0 )
		return {};

	//	Step 2: 1行シェーピングで各文字位置 X 座標を前計算（書式・和欧間・ルビ余白・\uFFFC 幅すべて一致）
	QTextLayout measureLayout(text, blkFont);
	QTextOption mopt;
	mopt.setWrapMode(QTextOption::NoWrap);
	mopt.setAlignment(Qt::AlignLeft);
	measureLayout.setTextOption(mopt);
	if( !initFormats.isEmpty() )
		measureLayout.setFormats(initFormats);

	QVector<qreal> posX(textLen + 1, 0.0);
	QVector<qreal> charW(textLen, 0.0);
	struct SubPara {
		int start = 0;
		int end = 0;		//	LineSeparator を除いた終端
		bool hasSep = false;
	};
	QVector<SubPara> subParas;
	measureLayout.beginLayout();
	for( ;; ) {
		QTextLine fl = measureLayout.createLine();
		if( !fl.isValid() )
			break;
		fl.setLineWidth(1.0e9);
		const int ls = fl.textStart();
		const int le = qMin(textLen, ls + fl.textLength());
		if( le <= ls )
			break;
		const bool hasSep = (text[le - 1] == QChar::LineSeparator);
		const int contentEnd = hasSep ? (le - 1) : le;
		for( int p = ls; p <= contentEnd; ++p )
			posX[p] = fl.cursorToX(p);
		for( int p = ls; p < contentEnd; ++p )
			charW[p] = qMax(0.0, posX[p + 1] - posX[p]);
		subParas.append({ls, contentEnd, hasSep});
	}
	measureLayout.endLayout();
	if( subParas.isEmpty() )
		return {};

	QVector<bool> isInlineObj(textLen, false);
	for( const RichInlineObject &obj : inlineObjects ) {
		if( obj.charIndex >= 0 && obj.charIndex < textLen )
			isInlineObj[obj.charIndex] = true;
	}
	QVector<bool> isRubyInterior(textLen, false);
	for( const RichRubySpan &rs : rubySpans ) {
		if( rs.length > 1 ) {
			const int s = qMax(0, rs.start + 1);
			const int e = qMin(textLen, rs.start + rs.length);
			for( int p = s; p < e; ++p )
				isRubyInterior[p] = true;
		}
	}

	const QFontMetricsF fm(blkFont);
	const qreal spaceW = qMax(2.0, fm.horizontalAdvance(QChar(' ')));
	const qreal emW = qMax(6.0, fm.horizontalAdvance(QChar(0x3000)));
	const qreal hyphenW = qMax(2.0, fm.horizontalAdvance(QChar('-')));
	const qreal minStretchDenom = qMax(1.0, emW * 0.5);

	struct BpCand {
		int pos = 0;
		bool addHyphen = false;
		bool isIdentSplit = false;
	};

	QVector<KnuthPlassLineSpec> result;
	bool anyMultiLine = false;

	for( const SubPara &sp : subParas ) {
		const int subStart = sp.start;
		const int subEnd = sp.end;
		const int subLen = subEnd - subStart;
		const int sepExtra = sp.hasSep ? 1 : 0;

		if( subLen <= 1 || (posX[subEnd] - posX[subStart]) <= lineWidth + 0.5 ) {
			result.append({subStart, subLen + sepExtra, 0, false});
			continue;
		}
		anyMultiLine = true;

		//	Step 3: 改行候補点列挙（禁則・ルビ分離禁止・サロゲート保護・CamelCase/snake_case 自動分割統合）
		QVector<uint8_t> identSplitFlag(subLen + 1, 0);	//	1=snake_case(ハイフンなし), 2=CamelCase(ハイフンあり)
		for( int wi = subStart; wi < subEnd; ) {
			if( !isIdentChar(text[wi]) || isInlineObj[wi] ) {
				++wi;
				continue;
			}
			int wEnd = wi + 1;
			while( wEnd < subEnd && isIdentChar(text[wEnd]) && !isInlineObj[wEnd] )
				++wEnd;
			if( wEnd - wi >= 4 ) {
				const QVector<WordSplitCandidate> cands = findIdentifierSplitCandidates(text, wi, wEnd);
				for( const WordSplitCandidate &c : cands ) {
					const int pos = wi + c.offset;
					if( pos > subStart && pos < subEnd && !isRubyInterior[pos] )
						identSplitFlag[pos - subStart] = c.addHyphen ? 2 : 1;
				}
			}
			wi = wEnd;
		}

		QVector<BpCand> bp;
		bp.reserve(qMin(subLen + 2, 4096));
		bp.append({subStart, false, false});
		for( int p = subStart + 1; p < subEnd; ++p ) {
			const QChar prev = text[p - 1];
			const QChar cur = text[p];
			if( prev.isHighSurrogate() )
				continue;
			const auto curCat = cur.category();
			if( curCat == QChar::Mark_NonSpacing || curCat == QChar::Mark_SpacingCombining )
				continue;
			if( isRubyInterior[p] )
				continue;
			if( isLineStartProhibited(cur) )
				continue;
			if( isLineEndProhibited(prev) )
				continue;
			const bool canBreak =
				(prev.isSpace() && !isInlineObj[p - 1])
				|| (prev == QChar('-') && p - 2 >= subStart && !text[p - 2].isSpace())
				|| isCjkJustifyChar(prev) || isCjkJustifyChar(cur)
				|| isInlineObj[p - 1] || isInlineObj[p];
			if( canBreak ) {
				bp.append({p, false, false});
			} else if( identSplitFlag[p - subStart] != 0 ) {
				bp.append({p, identSplitFlag[p - subStart] == 2, true});
			}
		}
		bp.append({subEnd, false, false});
		if( bp.size() > 4000 )
			return {};

		//	Step 4: 累積伸縮テーブル（buildUniformJustifiedLineLayouts の配分位置に整合）
		QVector<qreal> stretchPrefix(subLen + 1, 0.0);
		for( int k = subStart; k < subEnd - 1; ++k ) {
			qreal st = 0.0;
			const QChar a = text[k];
			const QChar b = text[k + 1];
			if( !a.isHighSurrogate() ) {
				const auto bCat = b.category();
				if( bCat != QChar::Mark_NonSpacing && bCat != QChar::Mark_SpacingCombining ) {
					if( a.isSpace() && !isInlineObj[k] )
						st = spaceW * 0.6;
					else if( !b.isSpace() && (isCjkJustifyChar(a) || isCjkJustifyChar(b)) )
						st = emW * 0.15;
				}
			}
			stretchPrefix[k - subStart + 1] = stretchPrefix[k - subStart] + st;
		}
		stretchPrefix[subLen] = stretchPrefix[subLen - 1];

		//	Step 5: DP による最小ペナルティ改行探索
		const int M = static_cast<int>(bp.size()) - 1;
		constexpr qreal kInf = 1.0e30;
		QVector<qreal> dp(M + 1, kInf);
		QVector<int> prev(M + 1, -1);
		QVector<int> hungAt(M + 1, 0);
		dp[0] = 0.0;

		for( int j = 1; j <= M; ++j ) {
			const int lineEnd = bp[j].pos;
			const bool breakAddsHyphen = (j < M) && bp[j].addHyphen;
			const bool breakIsIdent = (j < M) && bp[j].isIdentSplit;
			int trimEnd = lineEnd;
			while( trimEnd > subStart && text[trimEnd - 1].isSpace() && !isInlineObj[trimEnd - 1] )
				--trimEnd;

			for( int i = j - 1; i >= 0; --i ) {
				if( dp[i] >= kInf * 0.5 )
					continue;
				const int lineStart = bp[i].pos;
				const int effTrimEnd = qMax(lineStart, trimEnd);
				const qreal rawW = (posX[effTrimEnd] - posX[lineStart]) + (breakAddsHyphen ? hyphenW : 0.0);
				qreal W = rawW;
				int lineHung = 0;

				if( j < M && !breakAddsHyphen && effTrimEnd > lineStart ) {
					const QChar lastCh = text[effTrimEnd - 1];
					const qreal lastW = charW[effTrimEnd - 1];
					if( hangingPunctuation && isHangingPunctuation(lastCh)
						&& rawW > lineWidth + 0.5 && (rawW - lastW) <= lineWidth + 0.5 )
					{
						W = rawW - lastW;
						lineHung = 1;
					} else if( lineEndHalfWidth && (isFullwidthClosingBracket(lastCh) || isHangingPunctuation(lastCh)) ) {
						W = qMax(0.0, rawW - lastW * 0.5);
					}
				}

				if( W > lineWidth + 0.5 ) {
					if( i == j - 1 ) {
						//	単一トークンが幅超過する異常行でも到達不能にしない
						const qreal cand = dp[i] + 1.0e8;
						if( cand < dp[j] ) {
							dp[j] = cand;
							prev[j] = i;
							hungAt[j] = 0;
						}
					}
					break;
				}

				qreal demerits = 0.0;
				if( j == M ) {
					demerits = (W < emW * 2.0) ? 5.0 : 0.0;
				} else {
					const int stretchEnd = qMax(lineStart, effTrimEnd - lineHung - 1);
					const qreal stretch = qMax(0.0, stretchPrefix[stretchEnd - subStart] - stretchPrefix[lineStart - subStart]);
					const qreal gap = qMax(0.0, lineWidth - W);
					const qreal r = qMin(gap / qMax(stretch, minStretchDenom), 10.0);
					const qreal badness = 100.0 * r * r * r;
					demerits = (1.0 + badness) * (1.0 + badness);
					if( breakAddsHyphen )
						demerits += 5000.0;
					else if( breakIsIdent )
						demerits += 1500.0;
				}

				const qreal cand = dp[i] + demerits;
				if( cand < dp[j] ) {
					dp[j] = cand;
					prev[j] = i;
					hungAt[j] = lineHung;
				}
			}
		}

		if( prev[M] < 0 || dp[M] >= kInf * 0.5 )
			return {};

		QVector<KnuthPlassLineSpec> subLines;
		for( int cur = M; cur > 0; cur = prev[cur] ) {
			const int p = prev[cur];
			if( p < 0 || p >= cur )
				return {};
			const int len = (bp[cur].pos - bp[p].pos) + ((cur == M) ? sepExtra : 0);
			const bool lineHyphen = (cur < M) && bp[cur].addHyphen;
			subLines.append({bp[p].pos, len, hungAt[cur], lineHyphen});
		}
		std::reverse(subLines.begin(), subLines.end());
		for( const KnuthPlassLineSpec &s : subLines )
			result.append(s);
	}

	return anyMultiLine ? result : QVector<KnuthPlassLineSpec>();
}

QFont makeRubyFont(const QFont &baseFont)
{
	QFont f = baseFont;
	const qreal basePt = (f.pointSizeF() > 0.0) ? f.pointSizeF() : 10.0;
	f.setPointSizeF(qMax(5.5, basePt * 0.50));
	f.setBold(false);
	f.setItalic(false);
	f.setUnderline(false);
	f.setStrikeOut(false);
	return f;
}

void resolveRubyBaseStyle(
	int charIdx,
	const std::vector<RichInlineSpan> &spans,
	const QFont &blkFont,
	const QColor &blkFg,
	bool isDark,
	QFont &outFont,
	QColor &outColor)
{
	outFont = blkFont;
	outColor = blkFg;
	for( const RichInlineSpan &sp : spans ) {
		if( charIdx >= sp.start && charIdx < sp.start + sp.length ) {
			const QTextCharFormat cf = toTextCharFormat(sp.style, blkFont, isDark);
			if( sp.style.monospace )
				outFont = resolveMonospaceFont(sp.style.fontPointSize > 0.0 ? sp.style.fontPointSize : blkFont.pointSizeF());
			else {
				if( !sp.style.fontFamily.isEmpty() ) outFont.setFamily(sp.style.fontFamily);
				if( sp.style.fontPointSize > 0.0 ) outFont.setPointSizeF(sp.style.fontPointSize);
			}
			if( sp.style.bold ) outFont.setBold(true);
			if( sp.style.italic ) outFont.setItalic(true);
			if( cf.foreground().style() != Qt::NoBrush )
				outColor = cf.foreground().color();
		}
	}
}

bool computeRubyExtraSpacing(
	const QString &text,
	const std::vector<RichInlineSpan> &spans,
	const std::vector<RichRubySpan> &rubySpans,
	const QFont &blkFont,
	const QColor &blkFg,
	bool isDark,
	QVector<qreal> &inOutSpacing)
{
	if( rubySpans.empty() || text.isEmpty() )
		return false;
	const int textLen = static_cast<int>(text.size());
	bool any = false;
	for( const RichRubySpan &rs : rubySpans ) {
		if( rs.start < 0 || rs.length <= 0 || rs.start + rs.length > textLen || rs.rubyText.isEmpty() )
			continue;
		QFont baseCharFont;
		QColor baseCharColor;
		resolveRubyBaseStyle(rs.start, spans, blkFont, blkFg, isDark, baseCharFont, baseCharColor);
		const qreal baseW = QFontMetricsF(baseCharFont).horizontalAdvance(text.mid(rs.start, rs.length));
		const QFont rubyFont = makeRubyFont(baseCharFont);
		const qreal rubyW = QFontMetricsF(rubyFont).horizontalAdvance(rs.rubyText);
		if( rubyW > baseW + 0.5 ) {
			const qreal halfPad = (rubyW - baseW) * 0.5 + 1.0;
			if( inOutSpacing.size() != textLen )
				inOutSpacing.fill(0.0, textLen);
			inOutSpacing[rs.start + rs.length - 1] += halfPad;
			if( rs.start > 0 && text[rs.start - 1] != QChar::LineSeparator )
				inOutSpacing[rs.start - 1] += halfPad;
			any = true;
		}
	}
	return any;
}

bool preventRubyLineSplit(QTextLine &line, const std::vector<RichRubySpan> &rubySpans, int textLen)
{
	if( rubySpans.empty() || !line.isValid() )
		return false;
	const int ls = line.textStart();
	const int le = ls + line.textLength();
	for( const RichRubySpan &rs : rubySpans ) {
		if( rs.length > 1 && rs.start < le && le < rs.start + rs.length ) {
			if( rs.start > ls )
				return setExactLineLength(line, rs.start - ls, textLen);
			break;
		}
	}
	return false;
}

bool isMultiCharRubyStartAt(int charIdx, const std::vector<RichRubySpan> &rubySpans)
{
	for( const RichRubySpan &rs : rubySpans ) {
		if( rs.length > 1 && rs.start == charIdx )
			return true;
	}
	return false;
}

qreal rubyExtraTopForLine(
	int ls,
	int le,
	const std::vector<RichRubySpan> &rubySpans,
	const std::vector<RichInlineSpan> &spans,
	const QFont &blkFont,
	const QColor &blkFg,
	bool isDark)
{
	if( rubySpans.empty() || le <= ls )
		return 0.0;
	qreal extra = 0.0;
	for( const RichRubySpan &rs : rubySpans ) {
		if( rs.length <= 0 || rs.rubyText.isEmpty() )
			continue;
		if( rs.start < le && rs.start + rs.length > ls ) {
			QFont baseCharFont;
			QColor baseCharColor;
			resolveRubyBaseStyle(rs.start, spans, blkFont, blkFg, isDark, baseCharFont, baseCharColor);
			const QFontMetricsF baseFm(baseCharFont);
			const QFont rubyFont = makeRubyFont(baseCharFont);
			const QFontMetricsF rubyFm(rubyFont);
			const qreal rubyDrop = (rubyFm.descent() + qMax(0.0, (baseFm.ascent() - baseFm.capHeight()) * 0.45)) * 0.5;
			const qreal needTop = qMax(2.0, rubyFm.height() - rubyDrop + 1.0);
			extra = qMax(extra, needTop);
		}
	}
	return extra;
}

void finalizeBlockRubyRects(
	RichBlock &blk,
	const QFont &blkFont,
	bool isDark,
	const QVector<JustifyLineSnapshot> *justifySnapshots = nullptr)
{
	if( blk.rubySpans.empty() )
		return;
	const int textLen = static_cast<int>(blk.displayText.size());
	for( RichRubySpan &rs : blk.rubySpans ) {
		rs.drawRect = QRectF();
		if( rs.start < 0 || rs.length <= 0 || rs.start + rs.length > textLen || rs.rubyText.isEmpty() )
			continue;
		QFont baseCharFont;
		QColor baseCharColor;
		resolveRubyBaseStyle(rs.start, blk.spans, blkFont, blk.baseCharStyle.foreground, isDark, baseCharFont, baseCharColor);
		rs.font = makeRubyFont(baseCharFont);
		rs.color = baseCharColor;
		const QFontMetricsF baseFm(baseCharFont);
		const QFontMetricsF rubyFm(rs.font);
		const qreal rubyW = rubyFm.horizontalAdvance(rs.rubyText);
		const qreal rubyH = rubyFm.height();
		const qreal rubyDrop = (rubyFm.descent() + qMax(0.0, (baseFm.ascent() - baseFm.capHeight()) * 0.45)) * 0.5;
		const int lastIdx = rs.start + rs.length - 1;
		const int lastCharLen = (lastIdx > rs.start
			&& blk.displayText[lastIdx].isLowSurrogate()
			&& blk.displayText[lastIdx - 1].isHighSurrogate()) ? 2 : 1;
		const qreal lastCharW = baseFm.horizontalAdvance(blk.displayText.mid(lastIdx - lastCharLen + 1, lastCharLen));

		auto placeOnLine = [&](const QTextLine &ln, int localStart, int localEnd, qreal lineRight) {
			if( !ln.isValid() || localEnd <= localStart )
				return;
			const qreal x0 = ln.cursorToX(localStart);
			const int lastLocalPos = qMax(localStart, localEnd - lastCharLen);
			const qreal lastX = ln.cursorToX(lastLocalPos);
			const qreal x1 = qMax(x0, lastX + lastCharW);
			const qreal cx = (x0 + x1) * 0.5;
			qreal rx = cx - rubyW * 0.5;
			const qreal lineLeft = ln.position().x();
			if( rx < lineLeft )
				rx = lineLeft;
			if( lineRight > lineLeft + rubyW && rx + rubyW > lineRight )
				rx = lineRight - rubyW;
			const qreal ry = ln.position().y() - rubyH + rubyDrop;
			rs.drawRect = QRectF(rx, ry, rubyW + 1.0, rubyH);
		};

		if( !blk.lineLayouts.empty() && justifySnapshots && blk.lineLayouts.size() == static_cast<size_t>(justifySnapshots->size()) ) {
			for( size_t li = 0; li < blk.lineLayouts.size(); ++li ) {
				const JustifyLineSnapshot &sn = (*justifySnapshots)[static_cast<qsizetype>(li)];
				if( rs.start >= sn.start && rs.start < sn.start + sn.length && blk.lineLayouts[li] && blk.lineLayouts[li]->lineCount() > 0 ) {
					const QTextLine ln = blk.lineLayouts[li]->lineAt(0);
					const int localStart = rs.start - sn.start;
					const int localEnd = qMin(static_cast<int>(blk.lineLayouts[li]->text().size()), localStart + rs.length);
					placeOnLine(ln, localStart, localEnd, sn.pos.x() + sn.width);
					break;
				}
			}
		} else if( blk.layout ) {
			const QTextLine ln = blk.layout->lineForTextPosition(rs.start);
			if( ln.isValid() ) {
				const int lineEnd = ln.textStart() + ln.textLength();
				const int clampedEnd = qMin(lineEnd, rs.start + rs.length);
				placeOnLine(ln, rs.start, clampedEnd, ln.position().x() + ln.width());
			}
		}
	}
}

//	スペース文字を特別扱いせず、スペースと日本語文字間（CJK間・和欧境界）に余白を均等配分する
//	各行を独立した QTextLayout に切り出して構築するため、次行文字の吸い込みや折り返しズレが構造上起きない
void buildUniformJustifiedLineLayouts(
	RichBlock &blk,
	const QFont &blkFont,
	const QList<QTextLayout::FormatRange> &spanFormats,
	const QVector<qreal> &baseSpacing,
	const QVector<JustifyLineSnapshot> &lines)
{
	const int nLines = static_cast<int>(lines.size());
	const QString &text = blk.displayText;
	const int textLen = static_cast<int>(text.size());

	blk.lineLayouts.clear();
	blk.lineHyphens.clear();
	if( nLines == 0 )
		return;

	QVector<bool> isInlineObj(textLen, false);
	for( const RichInlineObject &obj : blk.inlineObjects ) {
		if( obj.charIndex >= 0 && obj.charIndex < textLen )
			isInlineObj[obj.charIndex] = true;
	}

	QVector<qreal> totalSpacing = (baseSpacing.size() == textLen) ? baseSpacing : QVector<qreal>(textLen, 0.0);
	bool anyJustified = false;
	for( int li = 0; li + 1 < nLines; ++li ) {
		const JustifyLineSnapshot &sn = lines[li];
		if( sn.length <= 1 || sn.width <= 0.0 )
			continue;
		const int lineStart = sn.start;
		const int lineEnd = qMin(textLen, sn.start + sn.length);
		if( lineEnd <= lineStart )
			continue;
		if( text[lineEnd - 1] == QChar::LineSeparator )
			continue;
		const qreal extra = sn.width - sn.naturalWidth;
		if( extra <= 0.5 || extra >= sn.width * 0.45 )
			continue;

		int trimmedEnd = lineEnd - sn.hungChars;
		while( trimmedEnd > lineStart && text[trimmedEnd - 1].isSpace() && !isInlineObj[trimmedEnd - 1] )
			--trimmedEnd;
		if( trimmedEnd - lineStart <= 1 )
			continue;

		QVector<int> gapPositions;
		gapPositions.reserve(trimmedEnd - lineStart);
		for( int k = lineStart; k < trimmedEnd - 1; ++k ) {
			const QChar a = text[k];
			const QChar b = text[k + 1];
			if( a.isHighSurrogate() )
				continue;
			const auto bCat = b.category();
			if( bCat == QChar::Mark_NonSpacing || bCat == QChar::Mark_SpacingCombining )
				continue;
			if( isInlineObj[k] ) {
				if( isCjkJustifyChar(b) )
					gapPositions.append(k);
				continue;
			}
			if( isInlineObj[k + 1] ) {
				if( isCjkJustifyChar(a) || a.isSpace() )
					gapPositions.append(k);
				continue;
			}
			if( a.isSpace() ) {
				gapPositions.append(k);
			} else if( b.isSpace() ) {
				continue;
			} else if( isCjkJustifyChar(a) || isCjkJustifyChar(b) ) {
				gapPositions.append(k);
			}
		}
		if( gapPositions.isEmpty() )
			continue;

		const qreal delta = extra / static_cast<qreal>(gapPositions.size());
		for( int idx : gapPositions )
			totalSpacing[idx] += delta;
		anyJustified = true;
	}

	if( !anyJustified ) {
		//	均等配分が不要な場合は既存 layout をそのまま使い、ハイフン位置だけ確定する
		for( const JustifyLineSnapshot &sn : lines ) {
			if( !sn.hasHyphen )
				continue;
			const qreal textEndX = sn.pos.x() + (sn.naturalWidth - sn.hyphenWidth);
			RichBlock::LineHyphen lh;
			lh.baselinePos = QPointF(textEndX, sn.pos.y() + sn.ascent);
			lh.bgRect = QRectF(textEndX, sn.pos.y(), sn.hyphenWidth + 1.0, sn.height);
			lh.font = sn.hyphenFont;
			lh.color = sn.hyphenColor;
			lh.bgColor = sn.hyphenBgColor;
			blk.lineHyphens.append(lh);
		}
		return;
	}

	blk.lineLayouts.clear();
	blk.lineLayoutStarts.clear();
	blk.lineLayouts.reserve(static_cast<size_t>(nLines));
	blk.lineLayoutStarts.reserve(nLines);
	for( int li = 0; li < nLines; ++li ) {
		const JustifyLineSnapshot &sn = lines[li];
		const int lineStart = sn.start;
		int lineEnd = qMin(textLen, sn.start + sn.length);
		if( lineEnd > lineStart && text[lineEnd - 1] == QChar::LineSeparator )
			--lineEnd;
		const int lineLen = qMax(0, lineEnd - lineStart);
		const QString lineText = text.mid(lineStart, lineLen);

		auto ll = std::make_unique<QTextLayout>(lineText, blkFont);
		QTextOption lopt;
		lopt.setWrapMode(QTextOption::NoWrap);
		lopt.setAlignment(Qt::AlignLeft);
		ll->setTextOption(lopt);

		QList<QTextLayout::FormatRange> lineFmts;
		for( const QTextLayout::FormatRange &fr : spanFormats ) {
			const int s = qMax(lineStart, fr.start);
			const int e = qMin(lineEnd, fr.start + fr.length);
			if( e <= s )
				continue;
			QTextLayout::FormatRange lfr;
			lfr.start = s - lineStart;
			lfr.length = e - s;
			lfr.format = fr.format;
			lineFmts.append(lfr);
		}
		QVector<qreal> lineSpacings(lineLen, 0.0);
		for( int k = 0; k < lineLen; ++k )
			lineSpacings[k] = totalSpacing[lineStart + k];
		appendSpacingFormatRanges(lineSpacings, lineFmts);
		if( !lineFmts.isEmpty() )
			ll->setFormats(lineFmts);

		ll->beginLayout();
		QTextLine ln = ll->createLine();
		qreal drawnW = 0.0;
		qreal lnAscent = sn.ascent;
		qreal lnHeight = sn.height;
		if( ln.isValid() ) {
			ln.setLineWidth(1e6);
			ln.setPosition(sn.pos);
			drawnW = ln.naturalTextWidth();
			if( ln.ascent() > 0.0 ) lnAscent = ln.ascent();
			if( ln.height() > 0.0 ) lnHeight = ln.height();
		}
		ll->endLayout();

		if( sn.hasHyphen ) {
			const qreal textEndX = sn.pos.x() + drawnW;
			RichBlock::LineHyphen lh;
			lh.baselinePos = QPointF(textEndX, sn.pos.y() + lnAscent);
			lh.bgRect = QRectF(textEndX, sn.pos.y(), sn.hyphenWidth + 1.0, lnHeight);
			lh.font = sn.hyphenFont;
			lh.color = sn.hyphenColor;
			lh.bgColor = sn.hyphenBgColor;
			blk.lineHyphens.append(lh);
		}
		blk.lineLayouts.push_back(std::move(ll));
		blk.lineLayoutStarts.append(lineStart);
	}
}

QFont makeBlockFont(const RichCharStyle &cs, const QFont &baseFont)
{
	QFont f = baseFont;
	if( cs.monospace ) {
		f = resolveMonospaceFont(cs.fontPointSize > 0.0 ? cs.fontPointSize : baseFont.pointSizeF());
	} else {
		if( !cs.fontFamily.isEmpty() )
			f.setFamily(cs.fontFamily);
		if( cs.fontPointSize > 0.0 )
			f.setPointSizeF(cs.fontPointSize);
	}
	if( cs.bold ) f.setBold(true);
	if( cs.italic ) f.setItalic(true);
	if( cs.strikeOut ) f.setStrikeOut(true);
	if( cs.underline ) f.setUnderline(true);
	return f;
}

void shiftRichBlockY(RichBlock &blk, qreal dy)
{
	if( qAbs(dy) < 1e-6 )
		return;
	if( blk.minY <= blk.maxY ) {
		blk.minY += dy;
		blk.maxY += dy;
	}
	if( blk.hasStartCheckpoint ) {
		blk.startCheckpoint.curY += dy;
		blk.startCheckpoint.maxBottom += dy;
	}
	blk.firstLineY += dy;
	if( blk.startColumnRect.isValid() )
		blk.startColumnRect.translate(0.0, dy);
	if( blk.markerRect.isValid() )
		blk.markerRect.translate(0.0, dy);
	if( blk.imageRect.isValid() )
		blk.imageRect.translate(0.0, dy);
	if( blk.layout ) {
		for( int i = 0; i < blk.layout->lineCount(); ++i ) {
			QTextLine ln = blk.layout->lineAt(i);
			ln.setPosition(ln.position() + QPointF(0.0, dy));
		}
	}
	for( auto &ll : blk.lineLayouts ) {
		if( !ll ) continue;
		for( int i = 0; i < ll->lineCount(); ++i ) {
			QTextLine ln = ll->lineAt(i);
			ln.setPosition(ln.position() + QPointF(0.0, dy));
		}
	}
	for( auto &lh : blk.lineHyphens ) {
		lh.baselinePos += QPointF(0.0, dy);
		if( lh.bgRect.isValid() )
			lh.bgRect.translate(0.0, dy);
	}
	for( QRectF &br : blk.bgRects ) {
		if( br.isValid() )
			br.translate(0.0, dy);
	}
	for( RichInlineObject &obj : blk.inlineObjects ) {
		if( obj.drawRect.isValid() )
			obj.drawRect.translate(0.0, dy);
	}
	for( RichRubySpan &rs : blk.rubySpans ) {
		if( rs.drawRect.isValid() )
			rs.drawRect.translate(0.0, dy);
	}
	if( blk.table ) {
		blk.table->tableRect.translate(0.0, dy);
		for( RichTableCell &cell : blk.table->cells ) {
			if( cell.cellRect.isValid() )
				cell.cellRect.translate(0.0, dy);
			cell.textPos += QPointF(0.0, dy);
			for( RichInlineObject &obj : cell.inlineObjects ) {
				if( obj.drawRect.isValid() )
					obj.drawRect.translate(0.0, dy);
			}
		}
	}
	if( blk.box ) {
		if( blk.box->boxRect.isValid() )
			blk.box->boxRect.translate(0.0, dy);
		for( auto &a : blk.box->arrows )
			a.rect.translate(0.0, dy);
		for( RichBlock &hb : blk.box->headerBlocks )
			shiftRichBlockY(hb, dy);
		for( auto &col : blk.box->children ) {
			for( RichBlock &cb : col )
				shiftRichBlockY(cb, dy);
		}
	}
}

qreal layoutBlockInsideBox(
	RichBlock &blk, qreal x, qreal y, qreal availW, const QFont &baseFont, bool isDark,
	int jaEnSpacingDiv = 4, bool lineEndHalfWidth = true, RichJaEnFontCache *fontCache = nullptr,
	int lineSpacingPercent = 0)
{
	const QRectF colRect(x, y, qMax(10.0, availW), 0.0);
	blk.startColumnRect = colRect;
	blk.markerRect = QRectF();
	blk.imageRect = QRectF();

	if( blk.box ) {
		blk.layout.reset();
		RichBoxData &box = *blk.box;
		box.arrows.clear();
		const qreal pad = box.padding;
		const qreal bw = box.borderWidth;
		const qreal inset = pad + bw;
		const qreal innerX = x + inset;
		const qreal innerW = qMax(16.0, availW - inset * 2.0);
		qreal curY = y + inset;
		bool hasContent = false;

		for( size_t i = 0; i < box.headerBlocks.size(); ++i ) {
			RichBlock &hb = box.headerBlocks[i];
			if( hasContent && hb.blockStyle.topMargin > 0.0 )
				curY += hb.blockStyle.topMargin;
			const qreal h = layoutBlockInsideBox(hb, innerX, curY, innerW, baseFont, isDark, jaEnSpacingDiv, lineEndHalfWidth, fontCache, lineSpacingPercent);
			curY += h;
			if( i + 1 < box.headerBlocks.size() || !box.children.empty() )
				curY += hb.blockStyle.bottomMargin;
			hasContent = true;
		}

		if( !box.children.empty() ) {
			if( hasContent )
				curY += 4.0;
			if( box.horizontal ) {
				const int nCols = static_cast<int>(box.children.size());
				const bool withArrows = box.arrow && nCols >= 2;
				qreal gap = withArrows ? 4.0 : 8.0;
				qreal arrowW = withArrows ? (box.biArrow ? 32.0 : 22.0) : 0.0;
				const qreal totalArrowSpace = withArrows ? (nCols - 1) * (arrowW + gap * 2.0) : (nCols - 1) * gap;
				if( withArrows && totalArrowSpace > innerW * 0.45 && nCols > 1 ) {
					const qreal scaleA = (innerW * 0.45) / totalArrowSpace;
					arrowW = qMax(12.0, arrowW * scaleA);
					gap = qMax(2.0, gap * scaleA);
				}
				const qreal sepStep = withArrows ? (arrowW + gap * 2.0) : gap;
				const qreal colW = qMax(16.0, (innerW - (nCols - 1) * sepStep) / qMax(1, nCols));
				const qreal rowTopY = curY;
				QVector<qreal> colH(nCols, 0.0);
				qreal maxColH = 0.0;

				for( int c = 0; c < nCols; ++c ) {
					const qreal colX = innerX + c * (colW + sepStep);
					qreal cy = rowTopY;
					auto &colBlocks = box.children[static_cast<size_t>(c)];
					for( size_t bi = 0; bi < colBlocks.size(); ++bi ) {
						RichBlock &cb = colBlocks[bi];
						if( bi > 0 && cb.blockStyle.topMargin > 0.0 )
							cy += cb.blockStyle.topMargin;
						const qreal h = layoutBlockInsideBox(cb, colX, cy, colW, baseFont, isDark, jaEnSpacingDiv, lineEndHalfWidth, fontCache, lineSpacingPercent);
						cy += h;
						if( bi + 1 < colBlocks.size() )
							cy += cb.blockStyle.bottomMargin;
					}
					colH[c] = cy - rowTopY;
					maxColH = qMax(maxColH, colH[c]);
				}

				if( withArrows ) {
					const QColor arrowCol = box.textColor.isValid()
						? box.textColor
						: (isDark ? QColor(0x9A, 0xB0, 0xC8) : QColor(0x55, 0x66, 0x77));
					const QString arrowText = box.biArrow ? QStringLiteral("\u2190\u2192") : QStringLiteral("\u2192");
					for( int c = 0; c < nCols; ++c ) {
						if( colH[c] < maxColH ) {
							const qreal dy = (maxColH - colH[c]) * 0.5;
							for( RichBlock &cb : box.children[static_cast<size_t>(c)] )
								shiftRichBlockY(cb, dy);
						}
						if( c + 1 < nCols ) {
							const qreal ax = innerX + c * (colW + sepStep) + colW + gap;
							box.arrows.append({QRectF(ax, rowTopY, arrowW, qMax(16.0, maxColH)), arrowText, arrowCol});
						}
					}
				}
				curY = rowTopY + maxColH;
				hasContent = true;
			} else {
				for( size_t gi = 0; gi < box.children.size(); ++gi ) {
					auto &group = box.children[gi];
					for( size_t bi = 0; bi < group.size(); ++bi ) {
						RichBlock &cb = group[bi];
						if( (gi > 0 || bi > 0) && cb.blockStyle.topMargin > 0.0 )
							curY += cb.blockStyle.topMargin;
						const qreal h = layoutBlockInsideBox(cb, innerX, curY, innerW, baseFont, isDark, jaEnSpacingDiv, lineEndHalfWidth, fontCache, lineSpacingPercent);
						curY += h;
						const bool isLast = (gi + 1 == box.children.size() && bi + 1 == group.size());
						if( !isLast )
							curY += cb.blockStyle.bottomMargin;
					}
				}
				hasContent = true;
			}
		}

		if( !hasContent )
			curY += qMax(12.0, QFontMetricsF(baseFont).lineSpacing());

		const qreal totalH = (curY + inset) - y;
		box.boxRect = QRectF(x + bw * 0.5, y + bw * 0.5, qMax(4.0, availW - bw), qMax(4.0, totalH - bw));
		blk.minY = y;
		blk.maxY = y + totalH;
		blk.firstLineY = y;
		blk.firstLineH = totalH;
		return totalH;
	}

	if( !blk.image.isNull() ) {
		blk.layout.reset();
		const qreal leftM = blk.blockStyle.leftMargin;
		blk.effectiveLeftMargin = leftM;
		const qreal rightM = blk.blockStyle.rightMargin;
		const qreal effW = qMax(10.0, availW - leftM - rightM);
		const QSizeF targetSz = computeImageTargetSize(blk.image.deviceIndependentSize(), effW, blk.imageWidthSpec, blk.imageHeightSpec);
		qreal imgX = x + leftM;
		if( (blk.blockStyle.alignment & Qt::AlignHCenter) != 0 )
			imgX += qMax(0.0, (effW - targetSz.width()) * 0.5);
		else if( (blk.blockStyle.alignment & Qt::AlignRight) != 0 )
			imgX += qMax(0.0, effW - targetSz.width());
		blk.imageRect = QRectF(imgX, y, targetSz.width(), targetSz.height());
		blk.minY = y;
		blk.maxY = y + targetSz.height();
		blk.firstLineY = y;
		blk.firstLineH = targetSz.height();
		return targetSz.height();
	}

	const QFont blkFont = makeBlockFont(blk.baseCharStyle, baseFont);
	const QFontMetricsF fm(blkFont);
	const qreal emptyLineH = qMax(1.0, fm.lineSpacing());

	qreal leftM = blk.blockStyle.leftMargin;
	if( blk.blockStyle.listMarker == RichListMarker::Ordered && !blk.blockStyle.listMarkerText.isEmpty() ) {
		const qreal numW = fm.horizontalAdvance(blk.blockStyle.listMarkerText) + 10.0;
		leftM = qMax(leftM, blk.blockStyle.listIndent * 20.0 + numW);
	}
	blk.effectiveLeftMargin = leftM;
	const qreal rightM = blk.blockStyle.rightMargin;
	const qreal effW = qMax(10.0, availW - leftM - rightM);

	blk.layout = std::make_unique<QTextLayout>(blk.displayText, blkFont);
	blk.lineLayouts.clear();
	blk.lineLayoutStarts.clear();
	QTextOption opt;
	opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
	opt.setAlignment(blk.blockStyle.alignment);
	blk.layout->setTextOption(opt);
	if( !blk.spans.empty() || !blk.inlineObjects.empty() || !blk.rubySpans.empty() || jaEnSpacingDiv > 0 || lineEndHalfWidth ) {
		QList<QTextLayout::FormatRange> formats;
		formats.reserve(static_cast<qsizetype>(blk.spans.size() + blk.inlineObjects.size()));
		for( const RichInlineSpan &sp : blk.spans ) {
			if( sp.length <= 0 ) continue;
			QTextLayout::FormatRange fr;
			fr.start = sp.start;
			fr.length = sp.length;
			fr.format = toTextCharFormat(sp.style, blkFont, isDark);
			formats.append(fr);
		}
		QVector<qreal> boxSpacing;
		bool hasBoxSpacing = !blk.baseCharStyle.monospace
			&& computeJaEnQuarterSpacing(blk.displayText, blk.spans, blk.inlineObjects, blkFont, boxSpacing, jaEnSpacingDiv, lineEndHalfWidth, fontCache);
		if( computeRubyExtraSpacing(blk.displayText, blk.spans, blk.rubySpans, blkFont, blk.baseCharStyle.foreground, isDark, boxSpacing) )
			hasBoxSpacing = true;
		if( hasBoxSpacing )
			appendSpacingFormatRanges(boxSpacing, formats);
		if( !formats.isEmpty() )
			blk.layout->setFormats(formats);
	}

	qreal curY = y;
	blk.firstLineY = y;
	blk.firstLineH = emptyLineH;
	blk.layout->beginLayout();
	if( blk.displayText.isEmpty() ) {
		QTextLine line = blk.layout->createLine();
		if( line.isValid() ) {
			line.setLineWidth(effW);
			line.setPosition(QPointF(x + leftM, curY));
			const qreal lh = qMax(emptyLineH, line.height());
			blk.firstLineH = lh;
			curY += lh;
		} else {
			curY += emptyLineH;
		}
	} else {
		bool first = true;
		qreal prevLineGap = 0.0;
		for( ;; ) {
			QTextLine line = blk.layout->createLine();
			if( !line.isValid() ) break;
			line.setLineWidth(effW);
			preventRubyLineSplit(line, blk.rubySpans, static_cast<int>(blk.displayText.size()));
			const qreal lh = line.height();
			const qreal rubyNeed = rubyExtraTopForLine(line.textStart(), line.textStart() + line.textLength(), blk.rubySpans, blk.spans, blkFont, blk.baseCharStyle.foreground, isDark);
			qreal extraTop = qMax(0.0, rubyNeed - prevLineGap);
			qreal extraBot = 0.0;
			if( !blk.inlineObjects.empty() ) {
				const int ls = line.textStart();
				const int le = ls + line.textLength();
				for( const RichInlineObject &obj : blk.inlineObjects ) {
					if( obj.charIndex >= ls && obj.charIndex < le && obj.logicalHeight > lh ) {
						const qreal halfEx = (obj.logicalHeight - lh) * 0.5 + 1.0;
						extraTop = qMax(extraTop, halfEx);
						extraBot = qMax(extraBot, halfEx);
					}
				}
			}
			const qreal lineGap = (lineSpacingPercent > 0) ? (lh * lineSpacingPercent / 100.0) : 0.0;
			extraBot += lineGap;
			curY += extraTop;
			line.setPosition(QPointF(x + leftM, curY));
			if( first ) {
				blk.firstLineY = curY;
				blk.firstLineH = lh;
				first = false;
			}
			curY += lh + extraBot;
			prevLineGap = lineGap;
		}
	}
	blk.layout->endLayout();

	for( RichInlineObject &obj : blk.inlineObjects ) {
		obj.drawRect = QRectF();
		if( obj.image.isNull() || obj.logicalWidth <= 0.0 || obj.logicalHeight <= 0.0 )
			continue;
		const QTextLine ln = blk.layout->lineForTextPosition(obj.charIndex);
		if( !ln.isValid() )
			continue;
		const qreal ox = ln.cursorToX(obj.charIndex);
		const qreal oy = ln.position().y() + (ln.height() - obj.logicalHeight) * 0.5;
		obj.drawRect = QRectF(ox, oy, obj.logicalWidth, obj.logicalHeight);
	}
	finalizeBlockRubyRects(blk, blkFont, isDark);

	if( blk.blockStyle.listMarker == RichListMarker::CheckboxUnchecked
		|| blk.blockStyle.listMarker == RichListMarker::CheckboxChecked )
	{
		const qreal boxSz = qBound(10.0, blk.firstLineH * 0.65, 16.0);
		const qreal bx = x + leftM - boxSz - 6.0;
		const qreal by = blk.firstLineY + (blk.firstLineH - boxSz) * 0.5;
		blk.markerRect = QRectF(bx, by, boxSz, boxSz);
	}
	blk.minY = y;
	blk.maxY = curY;
	return curY - y;
}

QFont toLogicalPixelFont(const QFont &src, qreal screenDpiY)
{
	QFont f = src;
	if( f.pointSizeF() > 0.0 ) {
		const qreal dpi = (screenDpiY > 0.0) ? screenDpiY : 96.0;
		f.setPixelSize(qMax(1, qRound(f.pointSizeF() * dpi / 72.0)));
	}
	return f;
}

void drawRichBlock(
	QPainter &p,
	const RichBlock &blk,
	const QColor &textCol,
	const QColor &sepCol,
	const QColor &baseBg,
	bool isDark,
	qreal visTop,
	qreal visBottom,
	const QFont &baseFont,
	bool forPrint = false,
	qreal screenDpiY = 96.0)
{
	if( !blk.layout && blk.image.isNull() && !blk.table && !blk.box && !blk.blockStyle.horizontalRule )
		return;
	const qreal rubyCullPad = blk.rubySpans.empty() ? 4.0 : 24.0;
	if( blk.maxY + 4.0 < visTop || blk.minY - rubyCullPad > visBottom )
		return;

	if( blk.blockStyle.horizontalRule ) {
		if( blk.maxY > blk.minY ) {
			const qreal hrY = (blk.minY + blk.maxY) * 0.5;
			p.save();
			p.setPen(QPen(sepCol, 1.0));
			p.drawLine(QPointF(blk.startColumnRect.left(), hrY),
			           QPointF(blk.startColumnRect.right(), hrY));
			p.restore();
		}
		return;
	}

	if( blk.box ) {
		const RichBoxData &box = *blk.box;
		if( box.boxRect.isValid() ) {
			p.save();
			p.setRenderHint(QPainter::Antialiasing, box.rounded);
			const QColor borderCol = isDark ? QColor(0x7A, 0x8A, 0x9C) : box.borderColor;
			p.setPen(QPen(borderCol, box.borderWidth));
			p.setBrush(box.bgColor.isValid() ? QBrush(box.bgColor) : QBrush(Qt::NoBrush));
			if( box.rounded ) {
				const qreal rad = qMin(box.cornerRadius, qMin(box.boxRect.width(), box.boxRect.height()) * 0.5);
				p.drawRoundedRect(box.boxRect, rad, rad);
			} else {
				p.drawRect(box.boxRect);
			}
			p.restore();
		}
		for( const RichBlock &hb : box.headerBlocks )
			drawRichBlock(p, hb, textCol, sepCol, baseBg, isDark, visTop, visBottom, baseFont, forPrint, screenDpiY);
		for( const auto &col : box.children ) {
			for( const RichBlock &cb : col )
				drawRichBlock(p, cb, textCol, sepCol, baseBg, isDark, visTop, visBottom, baseFont, forPrint, screenDpiY);
		}
		if( !box.arrows.isEmpty() ) {
			p.save();
			QFont af = baseFont;
			af.setBold(true);
			if( af.pointSizeF() > 0.0 )
				af.setPointSizeF(af.pointSizeF() * 1.15);
			p.setFont(forPrint ? toLogicalPixelFont(af, screenDpiY) : af);
			for( const auto &a : box.arrows ) {
				p.setPen(a.color);
				p.drawText(a.rect, Qt::AlignCenter, a.text);
			}
			p.restore();
		}
		return;
	}

	if( !blk.image.isNull() && blk.imageRect.isValid() ) {
		p.save();
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);
		if( forPrint ) {
			p.drawImage(blk.imageRect, blk.image);
		} else {
			const QTransform tx = p.worldTransform();
			const qreal dpr = p.device() ? p.device()->devicePixelRatioF() : 1.0;
			const qreal scaleX = qAbs(tx.m11()) * dpr;
			const qreal scaleY = qAbs(tx.m22()) * dpr;
			const int devW = qMax(1, qRound(blk.imageRect.width() * scaleX));
			const int devH = qMax(1, qRound(blk.imageRect.height() * scaleY));
			const QSize targetDevSize(devW, devH);
			if( blk.cachedPixmap.isNull() || blk.cachedPixmapSize != targetDevSize ) {
				QImage scaled = (blk.image.size() == targetDevSize)
					? blk.image
					: blk.image.scaled(targetDevSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
				scaled.setDevicePixelRatio(dpr);
				blk.cachedPixmap = QPixmap::fromImage(scaled);
				blk.cachedPixmapSize = targetDevSize;
			}
			QRectF drawR = blk.imageRect;
			if( scaleX > 0.0 && scaleY > 0.0 ) {
				drawR = QRectF(
					std::round(blk.imageRect.left() * scaleX) / scaleX,
					std::round(blk.imageRect.top() * scaleY) / scaleY,
					static_cast<qreal>(devW) / scaleX,
					static_cast<qreal>(devH) / scaleY);
			}
			p.drawPixmap(drawR, blk.cachedPixmap, QRectF(blk.cachedPixmap.rect()));
		}
		if( !blk.equationNumber.isEmpty() && blk.startColumnRect.isValid() ) {
			QFont eqFont = baseFont;
			if( blk.baseCharStyle.fontPointSize > 0.0 )
				eqFont.setPointSizeF(blk.baseCharStyle.fontPointSize);
			p.setFont(forPrint ? toLogicalPixelFont(eqFont, screenDpiY) : eqFont);
			const QColor eqCol = blk.baseCharStyle.foreground.isValid() ? blk.baseCharStyle.foreground : textCol;
			p.setPen(eqCol);
			const qreal eqRight = blk.startColumnRect.right() - blk.blockStyle.rightMargin;
			const QRectF numR(blk.startColumnRect.left(), blk.imageRect.top(),
			                  qMax(10.0, eqRight - blk.startColumnRect.left()), blk.imageRect.height());
			p.drawText(numR, Qt::AlignRight | Qt::AlignVCenter, blk.equationNumber);
		}
		p.restore();
		return;
	}

	if( blk.table ) {
		const RichTableData &tbl = *blk.table;
		const bool isGrid = (tbl.style == RichTableStyle::Grid);
		const QColor bCol = isDark ? QColor(0x52, 0x58, 0x66) : tbl.borderColor;
		const QColor ruleCol = isDark ? QColor(0xD8, 0xDC, 0xE4) : QColor(0x1A, 0x1A, 0x1A);
		for( const RichTableCell &cell : tbl.cells ) {
			if( !cell.cellRect.isValid() )
				continue;
			if( cell.cellRect.bottom() + 2.0 < visTop || cell.cellRect.top() - 2.0 > visBottom )
				continue;
			if( cell.background.isValid() )
				p.fillRect(cell.cellRect, cell.background);
			if( isGrid ) {
				p.setPen(QPen(bCol, 1.0));
				p.setBrush(Qt::NoBrush);
				p.drawRect(cell.cellRect);
			}
			if( cell.layout ) {
				p.save();
				p.setClipRect(cell.cellRect, Qt::IntersectClip);
				const QColor cPen = cell.baseCharStyle.foreground.isValid() ? cell.baseCharStyle.foreground : textCol;
				p.setPen(cPen);
				cell.layout->draw(&p, cell.textPos);
				if( !cell.inlineObjects.empty() ) {
					p.setRenderHint(QPainter::SmoothPixmapTransform, true);
					const QTransform tx = p.worldTransform();
					const qreal dpr = (!forPrint && p.device()) ? p.device()->devicePixelRatioF() : 1.0;
					const qreal scaleX = qAbs(tx.m11()) * dpr;
					const qreal scaleY = qAbs(tx.m22()) * dpr;
					for( const RichInlineObject &obj : cell.inlineObjects ) {
						if( !obj.image.isNull() && obj.drawRect.isValid() ) {
							QRectF drawR = obj.drawRect;
							if( !forPrint && scaleX > 0.0 && scaleY > 0.0 ) {
								drawR = QRectF(
									std::round(obj.drawRect.left() * scaleX) / scaleX,
									std::round(obj.drawRect.top() * scaleY) / scaleY,
									qMax(1.0, std::round(obj.drawRect.width() * scaleX)) / scaleX,
									qMax(1.0, std::round(obj.drawRect.height() * scaleY)) / scaleY);
							}
							p.drawImage(drawR, obj.image);
						}
					}
				}
				p.restore();
			}
		}
		if( !isGrid && tbl.tableRect.isValid() ) {
			const qreal xL = tbl.tableRect.left();
			const qreal xR = tbl.tableRect.right();
			const qreal yT = tbl.tableRect.top();
			const qreal yB = tbl.tableRect.bottom();
			p.save();
			if( tbl.style == RichTableStyle::Booktabs ) {
				//	TeX booktabs: 上下太線（\toprule / \bottomrule）＋ヘッダ下細線（\midrule）
				p.setPen(QPen(ruleCol, 1.6, Qt::SolidLine, Qt::FlatCap));
				p.drawLine(QPointF(xL, yT), QPointF(xR, yT));
				p.drawLine(QPointF(xL, yB), QPointF(xR, yB));
			} else {
				//	academic-jp: 上端二重線（\hline\hline）＋ヘッダ下細線＋下端細線
				p.setPen(QPen(ruleCol, 0.9, Qt::SolidLine, Qt::FlatCap));
				p.drawLine(QPointF(xL, yT), QPointF(xR, yT));
				p.drawLine(QPointF(xL, yT + 2.4), QPointF(xR, yT + 2.4));
				p.setPen(QPen(ruleCol, 1.0, Qt::SolidLine, Qt::FlatCap));
				p.drawLine(QPointF(xL, yB), QPointF(xR, yB));
			}
			if( tbl.headerRows > 0 && tbl.headerRows < tbl.rowCount
				&& tbl.headerRows <= static_cast<int>(tbl.rowHeights.size()) )
			{
				qreal midY = yT;
				for( int hr = 0; hr < tbl.headerRows; ++hr )
					midY += tbl.rowHeights[hr];
				p.setPen(QPen(ruleCol, 0.8, Qt::SolidLine, Qt::FlatCap));
				p.drawLine(QPointF(xL, midY), QPointF(xR, midY));
			}
			p.restore();
		}
		return;
	}

	if( !blk.bgRects.isEmpty() ) {
		p.save();
		const QColor borderCol = blk.blockStyle.borderColor.isValid()
			? (isDark ? QColor(0x4A, 0x4E, 0x5A) : blk.blockStyle.borderColor)
			: QColor();
		for( const QRectF &br : blk.bgRects ) {
			if( !br.isValid() || br.bottom() < visTop || br.top() > visBottom )
				continue;
			if( blk.blockStyle.bgColor.isValid() )
				p.fillRect(br, blk.blockStyle.bgColor);
			if( borderCol.isValid() ) {
				p.setPen(QPen(borderCol, 1.0));
				p.setBrush(Qt::NoBrush);
				p.drawRect(br);
			}
			if( blk.blockStyle.leftBarWidth > 0.0 && blk.blockStyle.leftBarColor.isValid() ) {
				p.fillRect(QRectF(br.left(), br.top(), blk.blockStyle.leftBarWidth, br.height()), blk.blockStyle.leftBarColor);
			}
		}
		p.restore();
	}

	if( blk.blockStyle.headingBarWidth > 0 && blk.blockStyle.headingBarColor.isValid() && blk.maxY > blk.minY ) {
		const QRectF barR(blk.startColumnRect.left(),
		                  blk.minY + 1.0,
		                  static_cast<qreal>(blk.blockStyle.headingBarWidth),
		                  qMax(4.0, blk.maxY - blk.minY - 2.0));
		p.fillRect(barR, blk.blockStyle.headingBarColor);
	}

	const QColor blkPenCol = blk.baseCharStyle.foreground.isValid() ? blk.baseCharStyle.foreground : textCol;
	const qreal effLeftM = (blk.effectiveLeftMargin > 0.0) ? blk.effectiveLeftMargin : blk.blockStyle.leftMargin;
	if( blk.blockStyle.listMarker != RichListMarker::None ) {
		p.save();
		p.setRenderHint(QPainter::Antialiasing, true);
		const qreal markerRight = blk.startColumnRect.left() + effLeftM - 6.0;
		const qreal cy = blk.firstLineY + blk.firstLineH * 0.5;
		switch( blk.blockStyle.listMarker ) {
		case RichListMarker::Disc: {
			const qreal r = qBound(2.2, blk.firstLineH * 0.14, 3.6);
			p.setPen(Qt::NoPen);
			p.setBrush(blkPenCol);
			p.drawEllipse(QPointF(markerRight - r - 2.0, cy), r, r);
			break;
		}
		case RichListMarker::Circle: {
			const qreal r = qBound(2.2, blk.firstLineH * 0.14, 3.6);
			p.setPen(QPen(blkPenCol, 1.2));
			p.setBrush(Qt::NoBrush);
			p.drawEllipse(QPointF(markerRight - r - 2.0, cy), r, r);
			break;
		}
		case RichListMarker::Square: {
			const qreal s = qBound(4.2, blk.firstLineH * 0.26, 6.4);
			p.setPen(Qt::NoPen);
			p.setBrush(blkPenCol);
			p.drawRect(QRectF(markerRight - s - 2.0, cy - s * 0.5, s, s));
			break;
		}
		case RichListMarker::Ordered: {
			const QFont ordF = blk.layout ? blk.layout->font() : baseFont;
			p.setFont(forPrint ? toLogicalPixelFont(ordF, screenDpiY) : ordF);
			p.setPen(blkPenCol);
			const QRectF numR(blk.startColumnRect.left(), blk.firstLineY,
			                  qMax(10.0, effLeftM - 6.0), blk.firstLineH);
			p.drawText(numR, Qt::AlignRight | Qt::AlignVCenter, blk.blockStyle.listMarkerText);
			break;
		}
		case RichListMarker::CheckboxUnchecked:
		case RichListMarker::CheckboxChecked: {
			const QRectF box = blk.markerRect.isValid()
				? blk.markerRect
				: QRectF(markerRight - 12.0, cy - 6.0, 12.0, 12.0);
			const bool checked = (blk.blockStyle.listMarker == RichListMarker::CheckboxChecked);
			if( checked ) {
				const QColor accent = isDark ? QColor(0x60, 0xA5, 0xFA) : QColor(0x25, 0x63, 0xEB);
				p.setPen(QPen(accent, 1.2));
				p.setBrush(accent);
				p.drawRoundedRect(box, 2.0, 2.0);
				QPen chkPen(Qt::white, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
				p.setPen(chkPen);
				p.drawLine(QPointF(box.left() + box.width() * 0.22, box.top() + box.height() * 0.52),
				           QPointF(box.left() + box.width() * 0.44, box.top() + box.height() * 0.74));
				p.drawLine(QPointF(box.left() + box.width() * 0.44, box.top() + box.height() * 0.74),
				           QPointF(box.left() + box.width() * 0.80, box.top() + box.height() * 0.28));
			} else {
				p.setPen(QPen(isDark ? QColor(0x9A, 0xA0, 0xA8) : QColor(0x66, 0x70, 0x80), 1.2));
				p.setBrush(baseBg);
				p.drawRoundedRect(box, 2.0, 2.0);
			}
			break;
		}
		case RichListMarker::None:
			break;
		}
		p.restore();
	}

	if( !blk.lineLayouts.empty() ) {
		p.setPen(blkPenCol);
		for( const auto &ll : blk.lineLayouts ) {
			if( ll )
				ll->draw(&p, QPointF(0.0, 0.0));
		}
	} else if( blk.layout ) {
		p.setPen(blkPenCol);
		blk.layout->draw(&p, QPointF(0.0, 0.0));
	}

	if( !blk.inlineObjects.empty() ) {
		p.save();
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);
		const QTransform tx = p.worldTransform();
		const qreal dpr = (!forPrint && p.device()) ? p.device()->devicePixelRatioF() : 1.0;
		const qreal scaleX = qAbs(tx.m11()) * dpr;
		const qreal scaleY = qAbs(tx.m22()) * dpr;
		for( const RichInlineObject &obj : blk.inlineObjects ) {
			if( !obj.image.isNull() && obj.drawRect.isValid() ) {
				QRectF drawR = obj.drawRect;
				if( !forPrint && scaleX > 0.0 && scaleY > 0.0 ) {
					drawR = QRectF(
						std::round(obj.drawRect.left() * scaleX) / scaleX,
						std::round(obj.drawRect.top() * scaleY) / scaleY,
						qMax(1.0, std::round(obj.drawRect.width() * scaleX)) / scaleX,
						qMax(1.0, std::round(obj.drawRect.height() * scaleY)) / scaleY);
				}
				p.drawImage(drawR, obj.image);
			}
		}
		p.restore();
	}

	if( !blk.rubySpans.empty() ) {
		p.save();
		for( const RichRubySpan &rs : blk.rubySpans ) {
			if( !rs.drawRect.isValid() || rs.rubyText.isEmpty() )
				continue;
			p.setFont(forPrint ? toLogicalPixelFont(rs.font, screenDpiY) : rs.font);
			p.setPen(rs.color.isValid() ? rs.color : blkPenCol);
			p.drawText(rs.drawRect, Qt::AlignHCenter | Qt::AlignBottom, rs.rubyText);
		}
		p.restore();
	}

	if( !blk.lineHyphens.isEmpty() ) {
		p.save();
		for( const auto &lh : blk.lineHyphens ) {
			if( lh.bgColor.isValid() && lh.bgRect.isValid() )
				p.fillRect(lh.bgRect, lh.bgColor);
			p.setFont(forPrint ? toLogicalPixelFont(lh.font, screenDpiY) : lh.font);
			p.setPen(lh.color.isValid() ? lh.color : blkPenCol);
			p.drawText(lh.baselinePos, QStringLiteral("-"));
		}
		p.restore();
	}

	if( blk.blockStyle.headingSeparator && blk.maxY > blk.minY ) {
		const qreal sepY = blk.maxY + 2.0;
		p.setPen(QPen(sepCol, 1.0));
		p.drawLine(QPointF(blk.startColumnRect.left(), sepY),
		           QPointF(blk.startColumnRect.right(), sepY));
	}
}

RichBlock cloneRichBlockForFootnote(const RichBlock &src)
{
	RichBlock dst;
	dst.displayText = src.displayText;
	dst.spans = src.spans;
	dst.inlineObjects = src.inlineObjects;
	dst.rubySpans = src.rubySpans;
	dst.blockStyle = src.blockStyle;
	dst.baseCharStyle = src.baseCharStyle;
	dst.srcStartLine = src.srcStartLine;
	dst.srcEndLine = src.srcEndLine;
	return dst;
}

int findPageIndexForY(const QVector<QRectF> &pageRects, qreal y)
{
	if( pageRects.isEmpty() )
		return -1;
	for( int i = 0; i < pageRects.size(); ++i ) {
		if( y <= pageRects[i].bottom() )
			return i;
	}
	return static_cast<int>(pageRects.size()) - 1;
}

void collectFootnoteRefsInBlock(
	const RichBlock &blk,
	const QVector<QRectF> &pageRects,
	const QMarginsF &pageMargins,
	qreal pageContentW,
	qreal columnGap,
	int defaultCols,
	QMap<QPair<int, int>, QVector<int>> &perColNums,
	QMap<QPair<int, int>, QPair<qreal, qreal>> &perColGeom)
{
	const int blkCols = (blk.blockStyle.columnCountOverride > 0)
		? qBound(1, blk.blockStyle.columnCountOverride, 8)
		: qBound(1, defaultCols, 8);
	auto addNum = [&](qreal probeX, qreal probeY, int num) {
		const int pg = findPageIndexForY(pageRects, probeY);
		if( pg < 0 || num <= 0 )
			return;
		const qreal contentLeft = pageRects[pg].left() + pageMargins.left();
		const qreal colW = qMax(20.0, (pageContentW - columnGap * (blkCols - 1)) / blkCols);
		int colIdx = 0;
		if( blkCols > 1 )
			colIdx = qBound(0, static_cast<int>((probeX - contentLeft + columnGap * 0.5) / (colW + columnGap)), blkCols - 1);
		const QPair<int, int> key(pg, colIdx);
		auto &vec = perColNums[key];
		if( !vec.contains(num) )
			vec.append(num);
		if( !perColGeom.contains(key) )
			perColGeom.insert(key, {contentLeft + colIdx * (colW + columnGap), colW});
	};

	if( blk.box ) {
		for( const RichBlock &hb : blk.box->headerBlocks )
			collectFootnoteRefsInBlock(hb, pageRects, pageMargins, pageContentW, columnGap, blkCols, perColNums, perColGeom);
		for( const auto &col : blk.box->children ) {
			for( const RichBlock &cb : col )
				collectFootnoteRefsInBlock(cb, pageRects, pageMargins, pageContentW, columnGap, blkCols, perColNums, perColGeom);
		}
		return;
	}

	if( blk.table ) {
		for( const RichTableCell &cell : blk.table->cells ) {
			if( cell.footnoteRefs.empty() )
				continue;
			const qreal baseY = cell.cellRect.isValid() ? cell.cellRect.top() : blk.minY;
			const qreal baseX = cell.cellRect.isValid() ? cell.cellRect.center().x() : (blk.startColumnRect.left() + 4.0);
			for( const RichFootnoteRef &ref : cell.footnoteRefs ) {
				qreal probeY = baseY + 4.0;
				qreal probeX = baseX;
				if( cell.layout ) {
					const QTextLine ln = cell.layout->lineForTextPosition(ref.charIndex);
					if( ln.isValid() ) {
						probeY = cell.textPos.y() + ln.y() + ln.height() * 0.5;
						probeX = cell.textPos.x() + ln.cursorToX(qBound(0, ref.charIndex, static_cast<int>(cell.displayText.size())));
					}
				}
				addNum(probeX, probeY, ref.number);
			}
		}
		return;
	}

	if( blk.footnoteRefs.empty() )
		return;

	for( const RichFootnoteRef &ref : blk.footnoteRefs ) {
		qreal probeY = blk.minY + qMin(12.0, (blk.maxY - blk.minY) * 0.5);
		qreal probeX = blk.startColumnRect.left() + 4.0;
		if( !blk.lineLayouts.empty() ) {
			int fallbackOff = 0;
			for( size_t li = 0; li < blk.lineLayouts.size(); ++li ) {
				const auto &ll = blk.lineLayouts[li];
				if( !ll || ll->lineCount() <= 0 )
					continue;
				const int charOffset = (static_cast<qsizetype>(li) < blk.lineLayoutStarts.size())
					? blk.lineLayoutStarts[static_cast<qsizetype>(li)]
					: fallbackOff;
				const int lineLen = static_cast<int>(ll->text().size());
				if( ref.charIndex <= charOffset + lineLen ) {
					const QTextLine ln = ll->lineAt(0);
					probeY = ln.position().y() + ln.height() * 0.5;
					probeX = ln.position().x() + ln.cursorToX(qBound(0, ref.charIndex - charOffset, lineLen));
					break;
				}
				fallbackOff = charOffset + lineLen;
			}
		} else if( blk.layout ) {
			const QTextLine ln = blk.layout->lineForTextPosition(ref.charIndex);
			if( ln.isValid() ) {
				probeY = ln.position().y() + ln.height() * 0.5;
				probeX = ln.position().x() + ln.cursorToX(qBound(0, ref.charIndex, static_cast<int>(blk.displayText.size())));
			}
		}
		addNum(probeX, probeY, ref.number);
	}
}

QFont makeTableCellFont(const RichCharStyle &cs, const QFont &baseFont, qreal fontScale)
{
	QFont cf = baseFont;
	if( cs.monospace ) {
		cf = resolveMonospaceFont(cs.fontPointSize > 0.0 ? cs.fontPointSize : baseFont.pointSizeF());
	} else {
		if( !cs.fontFamily.isEmpty() )
			cf.setFamily(cs.fontFamily);
		if( cs.fontPointSize > 0.0 )
			cf.setPointSizeF(cs.fontPointSize);
	}
	if( fontScale > 0.0 && qAbs(fontScale - 1.0) > 1e-3 ) {
		const qreal pt = cf.pointSizeF() > 0.0 ? cf.pointSizeF() : 10.0;
		cf.setPointSizeF(qMax(6.5, pt * fontScale));
	}
	if( cs.bold ) cf.setBold(true);
	if( cs.italic ) cf.setItalic(true);
	if( cs.strikeOut ) cf.setStrikeOut(true);
	if( cs.underline ) cf.setUnderline(true);
	return cf;
}

qreal measureTableCellMinTokenWidth(const RichTableCell &cell, const QFont &cf, qreal maxTokenW)
{
	const QFontMetricsF fm(cf);
	qreal minW = 0.0;
	for( const RichInlineObject &obj : cell.inlineObjects ) {
		if( obj.logicalWidth > 0.0 )
			minW = qMax(minW, obj.logicalWidth);
	}
	const QString &txt = cell.displayText;
	const qsizetype len = txt.size();
	qsizetype i = 0;
	while( i < len ) {
		const QChar ch = txt[i];
		if( ch.isSpace() || ch == QChar::LineSeparator || ch == QChar::ObjectReplacementCharacter ) {
			++i;
			continue;
		}
		if( isCjkJustifyChar(ch) ) {
			//	日本語（CJK）は文字単位で折り返せるため、最大2文字幅を最小幅の目安とする
			const qreal cw = fm.horizontalAdvance(ch);
			qsizetype cjkEnd = i + 1;
			while( cjkEnd < len && isCjkJustifyChar(txt[cjkEnd]) )
				++cjkEnd;
			const qsizetype runLen = cjkEnd - i;
			minW = qMax(minW, cw * qMin<qreal>(static_cast<qreal>(runLen), 2.0));
			i = cjkEnd;
			continue;
		}
		//	ASCII / ラテン / 数字等は空白・改行・CJK境界までを 1 トークンとして測る
		qsizetype tokEnd = i + 1;
		while( tokEnd < len ) {
			const QChar nc = txt[tokEnd];
			if( nc.isSpace() || nc == QChar::LineSeparator || nc == QChar::ObjectReplacementCharacter || isCjkJustifyChar(nc) )
				break;
			++tokEnd;
		}
		const qreal tw = fm.horizontalAdvance(txt.mid(i, tokEnd - i));
		minW = qMax(minW, tw);
		i = tokEnd;
	}
	return qMin(minW, maxTokenW);
}

void computeTableColumnWidths(
	const RichTableData &tbl, qreal availW, qreal pad, qreal fontScale,
	const QFont &baseFont, bool isDark,
	int jaEnSpacingDiv, bool lineEndHalfWidth, RichJaEnFontCache *fontCache,
	QVector<qreal> &outColWidths, qreal &outSumMinW, qreal &outSumPrefW)
{
	const int nCols = tbl.colCount;
	const qreal baseMinCol = qMax(18.0, pad * 2.0 + 10.0);
	QVector<qreal> colMinW(nCols, baseMinCol);
	QVector<qreal> colPrefW(nCols, baseMinCol);
	const qreal maxTokenW = qMax(36.0, availW * 0.38);

	QVector<qreal> cellPrefW(static_cast<qsizetype>(tbl.cells.size()), 0.0);
	QVector<qreal> cellMinW(static_cast<qsizetype>(tbl.cells.size()), 0.0);
	for( size_t ci = 0; ci < tbl.cells.size(); ++ci ) {
		const RichTableCell &cell = tbl.cells[ci];
		const QFont cf = makeTableCellFont(cell.baseCharStyle, baseFont, fontScale);
		QTextLayout probe(cell.displayText, cf);
		if( !cell.spans.empty() || !cell.inlineObjects.empty() ) {
			QList<QTextLayout::FormatRange> fmts;
			fmts.reserve(static_cast<qsizetype>(cell.spans.size() + cell.inlineObjects.size()));
			for( const RichInlineSpan &sp : cell.spans ) {
				if( sp.length <= 0 ) continue;
				QTextLayout::FormatRange fr;
				fr.start = sp.start;
				fr.length = sp.length;
				fr.format = toTextCharFormat(sp.style, cf, isDark);
				fmts.append(fr);
			}
			QVector<qreal> cellSp;
			if( !cell.baseCharStyle.monospace
				&& computeJaEnQuarterSpacing(cell.displayText, cell.spans, cell.inlineObjects, cf, cellSp, jaEnSpacingDiv, lineEndHalfWidth, fontCache) )
			{
				appendSpacingFormatRanges(cellSp, fmts);
			}
			if( !fmts.isEmpty() )
				probe.setFormats(fmts);
		}
		qreal maxLineW = 0.0;
		probe.beginLayout();
		for( ;; ) {
			QTextLine ln = probe.createLine();
			if( !ln.isValid() ) break;
			ln.setLineWidth(1e6);
			maxLineW = qMax(maxLineW, ln.naturalTextWidth());
		}
		probe.endLayout();
		const qreal prefW = maxLineW + pad * 2.0 + 4.0;
		const qreal tokW = measureTableCellMinTokenWidth(cell, cf, maxTokenW);
		const qreal minW = qMin(prefW, tokW + pad * 2.0 + 4.0);
		cellPrefW[static_cast<qsizetype>(ci)] = prefW;
		cellMinW[static_cast<qsizetype>(ci)] = minW;
		if( cell.colSpan == 1 && cell.col >= 0 && cell.col < nCols ) {
			colPrefW[cell.col] = qMax(colPrefW[cell.col], prefW);
			colMinW[cell.col] = qMax(colMinW[cell.col], minW);
		}
	}
	//	colSpan > 1 のセルが収まるよう担当列へ不足分を配分
	for( size_t ci = 0; ci < tbl.cells.size(); ++ci ) {
		const RichTableCell &cell = tbl.cells[ci];
		if( cell.colSpan <= 1 || cell.col < 0 ) continue;
		const int cEnd = qMin(nCols, cell.col + cell.colSpan);
		const int spanCnt = cEnd - cell.col;
		if( spanCnt <= 0 ) continue;
		qreal sumP = 0.0, sumM = 0.0;
		for( int c = cell.col; c < cEnd; ++c ) {
			sumP += colPrefW[c];
			sumM += colMinW[c];
		}
		const qreal needP = cellPrefW[static_cast<qsizetype>(ci)];
		if( needP > sumP ) {
			const qreal extra = (needP - sumP) / spanCnt;
			for( int c = cell.col; c < cEnd; ++c ) colPrefW[c] += extra;
		}
		const qreal needM = cellMinW[static_cast<qsizetype>(ci)];
		if( needM > sumM ) {
			const qreal extra = (needM - sumM) / spanCnt;
			for( int c = cell.col; c < cEnd; ++c ) colMinW[c] += extra;
		}
	}
	for( int c = 0; c < nCols; ++c )
		colPrefW[c] = qMax(colPrefW[c], colMinW[c]);

	outSumMinW = 0.0;
	outSumPrefW = 0.0;
	for( int c = 0; c < nCols; ++c ) {
		outSumMinW += colMinW[c];
		outSumPrefW += colPrefW[c];
	}

	//	widthSpec（% / px / pt / 単位なし）指定があれば目標幅へスケーリング
	qreal targetW = 0.0;
	if( !tbl.widthSpec.isEmpty() ) {
		qreal parsedW = 0.0;
		if( parseImgDimSpec(tbl.widthSpec, availW, availW, parsedW) )
			targetW = qBound(24.0 * nCols, qMin(availW, parsedW), availW);
	}
	const qreal limitW = (targetW > 0.0) ? targetW : availW;

	outColWidths.resize(nCols);
	if( outSumPrefW <= limitW ) {
		outColWidths = colPrefW;
		if( targetW > 0.0 && outSumPrefW > 0.0 && outSumPrefW < targetW ) {
			const qreal sc = targetW / outSumPrefW;
			for( qreal &w : outColWidths ) w *= sc;
		}
	} else if( outSumMinW <= limitW ) {
		//	2軸方式：全列に最小幅を確保し、余剰幅を希望幅との差分比で配分
		const qreal rem = limitW - outSumMinW;
		QVector<qreal> grow(nCols, 0.0);
		qreal sumGrow = 0.0;
		for( int c = 0; c < nCols; ++c ) {
			grow[c] = qMax(0.0, qMin(colPrefW[c], limitW) - colMinW[c]);
			sumGrow += grow[c];
		}
		for( int c = 0; c < nCols; ++c ) {
			const qreal add = (sumGrow > 0.0) ? (rem * (grow[c] / sumGrow)) : (rem / qMax(1, nCols));
			outColWidths[c] = colMinW[c] + add;
		}
	} else {
		//	最小幅合計すら limitW を超える場合は colMinW 比率で縮小
		const qreal minColW = qMin(18.0, limitW / qMax(1, nCols));
		const qreal sc = (outSumMinW > 0.0) ? (limitW / outSumMinW) : 1.0;
		for( int c = 0; c < nCols; ++c )
			outColWidths[c] = qMax(minColW, colMinW[c] * sc);
		qreal newSum = 0.0;
		for( qreal w : outColWidths ) newSum += w;
		if( newSum > limitW && newSum > 0.0 ) {
			const qreal sc2 = limitW / newSum;
			for( qreal &w : outColWidths ) w *= sc2;
		}
	}
}

bool shouldAutoSpanTableBlock(
	const RichBlock &blk, qreal pageColW, const QFont &baseFont, bool isDark,
	int jaEnSpacingDiv, bool lineEndHalfWidth, RichJaEnFontCache *fontCache)
{
	if( !blk.table || blk.table->rowCount <= 0 || blk.table->colCount <= 1 )
		return false;
	const RichTableData &tbl = *blk.table;
	const qreal colAvailW = qMax(40.0, pageColW - blk.blockStyle.leftMargin - blk.blockStyle.rightMargin);
	const qreal compactPad = qMin(tbl.cellPadding, 3.5);
	QVector<qreal> tmpCols;
	qreal sumMinW = 0.0;
	qreal sumPrefW = 0.0;
	computeTableColumnWidths(
		tbl, colAvailW, compactPad, 0.88, baseFont, isDark,
		jaEnSpacingDiv, lineEndHalfWidth, fontCache, tmpCols, sumMinW, sumPrefW);
	if( sumMinW > colAvailW )
		return true;
	if( sumPrefW > colAvailW * 1.65 && sumMinW > colAvailW * 0.78 )
		return true;
	return false;
}

qreal estimateTableTotalHeight(
	const RichBlock &blk, qreal availW, qreal pad, qreal fontScale,
	const QFont &baseFont, bool isDark,
	int jaEnSpacingDiv, bool lineEndHalfWidth, RichJaEnFontCache *fontCache)
{
	if( !blk.table || blk.table->rowCount <= 0 || blk.table->colCount <= 0 )
		return 24.0;
	const RichTableData &tbl = *blk.table;
	const int nRows = tbl.rowCount;
	const int nCols = tbl.colCount;
	QVector<qreal> colW;
	qreal sumMinW = 0.0, sumPrefW = 0.0;
	computeTableColumnWidths(
		tbl, qMax(40.0, availW - blk.blockStyle.leftMargin - blk.blockStyle.rightMargin),
		pad, fontScale, baseFont, isDark, jaEnSpacingDiv, lineEndHalfWidth, fontCache,
		colW, sumMinW, sumPrefW);
	const qreal baseLs = qMax(1.0, QFontMetricsF(baseFont).lineSpacing() * fontScale);
	QVector<qreal> rowH(nRows, baseLs + pad * 2.0);
	QVector<qreal> cellNeedH(static_cast<qsizetype>(tbl.cells.size()), 0.0);
	for( size_t ci = 0; ci < tbl.cells.size(); ++ci ) {
		const RichTableCell &cell = tbl.cells[ci];
		if( cell.row < 0 || cell.row >= nRows || cell.col < 0 || cell.col >= nCols )
			continue;
		const int cEnd = qMin(nCols, cell.col + cell.colSpan);
		qreal spanW = 0.0;
		for( int c = cell.col; c < cEnd; ++c ) spanW += colW[c];
		const qreal textW = qMax(6.0, spanW - pad * 2.0);
		const QFont cf = makeTableCellFont(cell.baseCharStyle, baseFont, fontScale);
		const qreal ls = qMax(1.0, QFontMetricsF(cf).lineSpacing());
		qreal h = ls;
		if( !cell.displayText.isEmpty() ) {
			QTextLayout tmp(cell.displayText, cf);
			QTextOption opt;
			opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
			tmp.setTextOption(opt);
			tmp.beginLayout();
			qreal y = 0.0;
			for( ;; ) {
				QTextLine ln = tmp.createLine();
				if( !ln.isValid() ) break;
				ln.setLineWidth(textW);
				y += ln.height();
			}
			tmp.endLayout();
			if( y > 0.0 ) h = y;
		}
		cellNeedH[static_cast<qsizetype>(ci)] = h + pad * 2.0;
		if( cell.rowSpan == 1 )
			rowH[cell.row] = qMax(rowH[cell.row], cellNeedH[static_cast<qsizetype>(ci)]);
	}
	for( size_t ci = 0; ci < tbl.cells.size(); ++ci ) {
		const RichTableCell &cell = tbl.cells[ci];
		if( cell.row < 0 || cell.row >= nRows || cell.col < 0 || cell.col >= nCols || cell.rowSpan <= 1 )
			continue;
		const int rEnd = qMin(nRows, cell.row + cell.rowSpan);
		qreal spanH = 0.0;
		for( int r = cell.row; r < rEnd; ++r ) spanH += rowH[r];
		const qreal needH = cellNeedH[static_cast<qsizetype>(ci)];
		if( needH > spanH )
			rowH[rEnd - 1] += (needH - spanH);
	}
	qreal totalH = 0.0;
	for( qreal h : rowH ) totalH += h;
	return totalH;
}
} // namespace

RichTextEdit::RichTextEdit(QWidget *parent)
	: QAbstractScrollArea(parent)
{
	setFocusPolicy(Qt::StrongFocus);
	setAttribute(Qt::WA_InputMethodEnabled, true);
	setAcceptDrops(true);
	viewport()->setAttribute(Qt::WA_InputMethodEnabled, true);
	viewport()->setAcceptDrops(true);
	viewport()->setMouseTracking(true);
	viewport()->setCursor(Qt::IBeamCursor);

	m_caretTimer = new QTimer(this);
	m_caretTimer->setInterval(530);
	connect(m_caretTimer, &QTimer::timeout, this, [this]() {
		m_caretVisible = !m_caretVisible;
		updateCaretViewportRect();
	});
	m_bgLayoutTimer = new QTimer(this);
	m_bgLayoutTimer->setSingleShot(true);
	m_bgLayoutTimer->setInterval(0);
	connect(m_bgLayoutTimer, &QTimer::timeout, this, [this]() {
		processBackgroundLayoutChunk();
	});
	if( QScrollBar *vsb = verticalScrollBar() ) {
		connect(vsb, &QScrollBar::valueChanged, this, [this](int) {
			if( !isLayoutComplete() && viewport() ) {
				const qreal scale = zoomScale();
				const qreal vpH = static_cast<qreal>(viewport()->height()) / scale;
				const qreal visBot = static_cast<qreal>(verticalScrollBar()->value()) / scale + vpH;
				ensureLayoutToY(visBot + vpH * 0.5);
			}
			if( hasFocus() )
				updateImeCursor();
		});
	}
	if( QScrollBar *hsb = horizontalScrollBar() ) {
		connect(hsb, &QScrollBar::valueChanged, this, [this](int) {
			if( hasFocus() )
				updateImeCursor();
		});
	}
}

RichTextEdit::~RichTextEdit() = default;

void RichTextEdit::setReadOnly(bool ro)
{
	if( m_readOnly == ro )
		return;
	m_readOnly = ro;
	setAttribute(Qt::WA_InputMethodEnabled, !ro);
	if( viewport() )
		viewport()->setAttribute(Qt::WA_InputMethodEnabled, !ro);
	if( QInputMethod *im = QGuiApplication::inputMethod() )
		im->update(Qt::ImEnabled);
}

void RichTextEdit::setPlaceholderText(const QString &text)
{
	if( m_placeholderText == text )
		return;
	m_placeholderText = text;
	if( viewport() )
		viewport()->update();
}

void RichTextEdit::setJaEnSpacingDiv(int div)
{
	const int normalized = (div <= 0) ? 0 : qBound(2, div, 4);
	if( m_jaEnSpacingDiv == normalized )
		return;
	m_jaEnSpacingDiv = normalized;
	relayout();
}

void RichTextEdit::setHangingPunctuation(bool enabled)
{
	if( m_hangingPunctuation == enabled )
		return;
	m_hangingPunctuation = enabled;
	relayout();
}

void RichTextEdit::setLineEndHalfWidth(bool enabled)
{
	if( m_lineEndHalfWidth == enabled )
		return;
	m_lineEndHalfWidth = enabled;
	relayout();
}

void RichTextEdit::setLineSpacingPercent(int percent)
{
	const int normalized = qBound(0, percent, 100);
	if( m_lineSpacingPercent == normalized )
		return;
	m_lineSpacingPercent = normalized;
	relayout();
}

void RichTextEdit::setKnuthPlassEnabled(bool enabled)
{
	if( m_knuthPlassEnabled == enabled )
		return;
	m_knuthPlassEnabled = enabled;
	relayout();
}

void RichTextEdit::setPlainText(const QString &text)
{
	QString normalized = text;
	normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	normalized.replace(QChar('\r'), QChar('\n'));
	m_plainText = std::move(normalized);

	std::vector<RichBlock> blocks;
	const QStringList lines = m_plainText.split(QChar('\n'));
	blocks.reserve(static_cast<size_t>(lines.size()));
	for( qsizetype i = 0; i < lines.size(); ++i ) {
		RichBlock blk;
		blk.displayText = lines[i];
		blk.srcStartLine = static_cast<int>(i);
		blk.srcEndLine = static_cast<int>(i);
		blocks.push_back(std::move(blk));
	}
	setBlocks(std::move(blocks));
}

void RichTextEdit::setBlocks(std::vector<RichBlock> blocks)
{
	m_blocks = std::move(blocks);
	if( m_cursor.isValid() )
		m_cursor = clampCursorPos(m_cursor);
	if( m_anchor.isValid() )
		m_anchor = clampCursorPos(m_anchor);
	relayout();
}

namespace {
void shiftBlockSourcePos(RichBlock &blk, int lineDelta, int charDelta)
{
	if( lineDelta != 0 ) {
		if( blk.srcStartLine >= 0 )
			blk.srcStartLine += lineDelta;
		if( blk.srcEndLine >= 0 )
			blk.srcEndLine += lineDelta;
	}
	if( charDelta != 0 ) {
		for( RichSyncSpan &sp : blk.syncSpans )
			sp.srcPos += charDelta;
		if( blk.table ) {
			for( RichTableCell &cell : blk.table->cells ) {
				if( cell.srcStartPos >= 0 )
					cell.srcStartPos += charDelta;
				for( RichSyncSpan &sp : cell.syncSpans )
					sp.srcPos += charDelta;
			}
		}
		if( blk.keisen ) {
			for( int &sp : blk.keisen->lineStartSrcPos ) {
				if( sp >= 0 )
					sp += charDelta;
			}
		}
	}
	if( blk.box ) {
		for( RichBlock &hb : blk.box->headerBlocks )
			shiftBlockSourcePos(hb, lineDelta, charDelta);
		for( auto &col : blk.box->children ) {
			for( RichBlock &cb : col )
				shiftBlockSourcePos(cb, lineDelta, charDelta);
		}
	}
}
}	//	namespace

void RichTextEdit::replaceBlocksRange(int startIndex, int removeCount, std::vector<RichBlock> replacement,
                                      int lineDeltaAfter, int srcCharDeltaAfter)
{
	const int origCount = static_cast<int>(m_blocks.size());
	if( startIndex < 0 || removeCount < 0 || startIndex + removeCount > origCount ) {
		relayout();
		return;
	}
	if( removeCount == 0 && replacement.empty() )
		return;

	const int insertCount = static_cast<int>(replacement.size());
	const int oldNextIndex = m_layoutState.nextIndex;
	const bool afterLaidOut = m_layoutState.initialized && (startIndex >= oldNextIndex);

	bool canInPlace = !afterLaidOut && !m_pageColumnsEnabled && m_layoutRects.isEmpty()
		&& viewport() != nullptr && removeCount > 0 && insertCount > 0
		&& (startIndex + removeCount <= oldNextIndex);
	for( const RichBlock &rb : replacement ) {
		if( rb.table || rb.box || !rb.image.isNull() || rb.blockStyle.horizontalRule ) {
			canInPlace = false;
			break;
		}
	}
	qreal oldStartY = m_margin;
	qreal oldEndY = m_margin;
	if( canInPlace ) {
		if( startIndex > 0 ) {
			const RichBlock &prev = m_blocks[static_cast<size_t>(startIndex - 1)];
			if( prev.maxY < prev.minY ) {
				canInPlace = false;
			} else {
				oldStartY = prev.maxY + prev.blockStyle.bottomMargin;
			}
		}
		const RichBlock &lastRem = m_blocks[static_cast<size_t>(startIndex + removeCount - 1)];
		if( lastRem.maxY < lastRem.minY ) {
			canInPlace = false;
		} else {
			oldEndY = lastRem.maxY + lastRem.blockStyle.bottomMargin;
		}
	}

	//	チェックポイント保存（ページレイアウト ON 等で部分再開・O(1) 判定に利用）
	const bool hasStartCp = !afterLaidOut && m_layoutState.initialized
		&& (startIndex < oldNextIndex) && m_blocks[static_cast<size_t>(startIndex)].hasStartCheckpoint;
	const RichLayoutCheckpoint startCp = hasStartCp ? m_blocks[static_cast<size_t>(startIndex)].startCheckpoint : RichLayoutCheckpoint{};
	const bool hasAfterCp = hasStartCp && (startIndex + removeCount < oldNextIndex)
		&& m_blocks[static_cast<size_t>(startIndex + removeCount)].hasStartCheckpoint;
	const RichLayoutCheckpoint afterCp = hasAfterCp ? m_blocks[static_cast<size_t>(startIndex + removeCount)].startCheckpoint : RichLayoutCheckpoint{};

	const bool hadSel = hasSelection();
	const RichCursorPos prevCur = m_cursor;
	const RichCursorPos prevAnc = m_anchor;

	auto eraseIt = m_blocks.begin() + startIndex;
	if( removeCount > 0 )
		m_blocks.erase(eraseIt, eraseIt + removeCount);
	if( !replacement.empty() ) {
		m_blocks.insert(
			m_blocks.begin() + startIndex,
			std::make_move_iterator(replacement.begin()),
			std::make_move_iterator(replacement.end()));
	}

	if( lineDeltaAfter != 0 || srcCharDeltaAfter != 0 ) {
		for( size_t i = static_cast<size_t>(startIndex + insertCount); i < m_blocks.size(); ++i )
			shiftBlockSourcePos(m_blocks[i], lineDeltaAfter, srcCharDeltaAfter);
	}

	const int blockDelta = insertCount - removeCount;
	if( blockDelta != 0 ) {
		if( m_cursor.isValid() && m_cursor.blockIndex >= startIndex + removeCount )
			m_cursor.blockIndex += blockDelta;
		if( m_anchor.isValid() && m_anchor.blockIndex >= startIndex + removeCount )
			m_anchor.blockIndex += blockDelta;
	}
	if( m_cursor.isValid() )
		m_cursor = clampCursorPos(m_cursor);
	if( m_anchor.isValid() )
		m_anchor = clampCursorPos(m_anchor);

	auto notifyCursorIfChanged = [&]() {
		if( m_cursor != prevCur || m_anchor != prevAnc ) {
			emit cursorPositionChanged();
			const bool nowSel = hasSelection();
			if( hadSel || nowSel )
				emit selectionChanged();
			if( hadSel != nowSel )
				emit copyAvailable(nowSel);
			if( hasFocus() )
				updateImeCursor();
		}
	};

	//	未レイアウト領域の編集：レイアウト済み領域に一切影響しないため即時終了
	if( afterLaidOut ) {
		updateEstimatedContentHeight();
		if( m_bgLayoutTimer && !m_bgLayoutTimer->isActive() && !isLayoutComplete() )
			m_bgLayoutTimer->start(0);
		notifyCursorIfChanged();
		return;
	}

	if( canInPlace ) {
		m_layoutState.nextIndex = oldNextIndex - removeCount + insertCount;
		if( relayoutBlocksRangeInPlace(startIndex, insertCount, oldStartY, oldEndY) ) {
			notifyCursorIfChanged();
			return;
		}
	}

	//	ページレイアウト ON（多段組含む）でのチェックポイント部分再開＋O(1) 不変判定
	if( hasStartCp && m_footnotes.empty() ) {
		if( m_bgLayoutTimer )
			m_bgLayoutTimer->stop();
		const IncrementalLayoutState savedState = m_layoutState;
		const QVector<QRectF> savedPages = m_pageRects;
		const QVector<PageGuideSpan> savedGuides = m_pageGuideSpans;

		restoreLayoutCheckpoint(startCp, startIndex);

		const QFont baseFont = font();
		const qreal bodyLineSpacing = qMax(1.0, QFontMetricsF(baseFont).lineSpacing());
		const bool isDark = palette().color(QPalette::Base).lightness() < 128;
		const qreal pageContentW = qMax(40.0, m_pageSize.width() - m_pageMargins.left() - m_pageMargins.right());
		const qreal pageContentH = qMax(40.0, m_pageSize.height() - m_pageMargins.top() - m_pageMargins.bottom());
		const qreal pageColW = qMax(20.0, (pageContentW - m_columnGap * (m_columnCount - 1)) / m_columnCount);

		for( int k = 0; k < insertCount; ++k ) {
			layoutOneBlock(static_cast<size_t>(startIndex + k), baseFont, bodyLineSpacing, isDark,
			               pageContentW, pageContentH, pageColW);
			m_layoutState.nextIndex = startIndex + k + 1;
		}

		//	置換ブロック直後のレイアウト状態が変更前と一致していれば、後続ブロックは全て不変（O(1)）
		if( hasAfterCp
			&& m_layoutState.curPageIdx == afterCp.pageIdx
			&& m_layoutState.curColIdx == afterCp.colIdx
			&& m_layoutState.activeColumnCount == afterCp.activeColumnCount
			&& m_layoutState.rectIdx == afterCp.rectIdx
			&& qAbs(m_layoutState.curY - afterCp.curY) < 0.01
			&& qAbs(m_layoutState.sectionTopY - afterCp.sectionTopY) < 0.01
			&& qAbs(m_layoutState.sectionMaxY - afterCp.sectionMaxY) < 0.01
			&& m_layoutState.hasColumnContentInSection == afterCp.hasColumnContentInSection
			&& m_layoutState.prevWasSpanAll == afterCp.prevWasSpanAll
			&& static_cast<int>(m_pageGuideSpans.size()) == afterCp.guideSpanCount )
		{
			m_layoutState = savedState;
			m_layoutState.nextIndex = oldNextIndex - removeCount + insertCount;
			m_pageRects = savedPages;
			m_pageGuideSpans = savedGuides;
			if( viewport() )
				viewport()->update();
			if( !isLayoutComplete() && m_bgLayoutTimer )
				m_bgLayoutTimer->start(0);
			notifyCursorIfChanged();
			return;
		}

		//	高さや段送りが変化した場合は可視領域＋余裕まで同期レイアウトし、残りをバックグラウンドへ
		const qreal scale = zoomScale();
		const qreal vpH = viewport() ? (static_cast<qreal>(viewport()->height()) / scale) : 600.0;
		const qreal targetY = currentViewportBottomLogical() + vpH * 0.5;
		stepLayoutBlocks(targetY, -1, 0);
		if( isLayoutComplete() ) {
			finalizeLayout();
		} else {
			updateEstimatedContentHeight();
			if( viewport() )
				viewport()->update();
			if( m_bgLayoutTimer )
				m_bgLayoutTimer->start(0);
		}
		notifyCursorIfChanged();
		return;
	}

	relayout();
	notifyCursorIfChanged();
}

bool RichTextEdit::relayoutBlocksRangeInPlace(int startIndex, int insertCount, qreal oldStartY, qreal oldEndY)
{
	if( m_pageColumnsEnabled || !m_layoutRects.isEmpty() || !viewport() )
		return false;
	const qreal scale = zoomScale();
	const qreal vpW = qMax(80.0, static_cast<qreal>(viewport()->width()));
	const qreal availW = qMax(40.0, vpW / scale - m_margin * 2.0);
	const QRectF curRect(m_margin, m_margin, availW, 0.0);
	const QFont baseFont = font();
	const bool isDark = palette().color(QPalette::Base).lightness() < 128;

	qreal curY = oldStartY;
	for( int bi = startIndex; bi < startIndex + insertCount; ++bi ) {
		RichBlock &blk = m_blocks[static_cast<size_t>(bi)];
		blk.hasStartCheckpoint = true;
		blk.startCheckpoint = {};
		blk.startCheckpoint.curY = curY;
		blk.startCheckpoint.maxBottom = curY;
		QFont blkFont = baseFont;
		if( blk.baseCharStyle.monospace ) {
			blkFont = resolveMonospaceFont(blk.baseCharStyle.fontPointSize > 0.0 ? blk.baseCharStyle.fontPointSize : baseFont.pointSizeF());
		} else {
			if( !blk.baseCharStyle.fontFamily.isEmpty() )
				blkFont.setFamily(blk.baseCharStyle.fontFamily);
			if( blk.baseCharStyle.fontPointSize > 0.0 )
				blkFont.setPointSizeF(blk.baseCharStyle.fontPointSize);
		}
		if( blk.baseCharStyle.bold )
			blkFont.setBold(true);
		if( blk.baseCharStyle.italic )
			blkFont.setItalic(true);
		if( blk.baseCharStyle.strikeOut )
			blkFont.setStrikeOut(true);
		if( blk.baseCharStyle.underline )
			blkFont.setUnderline(true);

		const QFontMetricsF fm(blkFont);
		const qreal emptyLineH = qMax(1.0, fm.lineSpacing());
		if( curY > m_margin && blk.blockStyle.topMargin > 0.0 )
			curY += blk.blockStyle.topMargin;

		blk.minY = std::numeric_limits<qreal>::max();
		blk.maxY = std::numeric_limits<qreal>::lowest();
		blk.firstLineY = curY;
		blk.firstLineH = emptyLineH;
		blk.startColumnRect = curRect;
		blk.markerRect = QRectF();
		blk.imageRect = QRectF();
		blk.lineLayouts.clear();
		blk.lineLayoutStarts.clear();
		blk.lineHyphens.clear();
		blk.bgRects.clear();

		const bool wantUniformJustify = ((blk.blockStyle.alignment & Qt::AlignJustify) != 0);
		blk.layout = std::make_unique<QTextLayout>(blk.displayText, blkFont);
		const bool hasBgBox = blk.blockStyle.bgColor.isValid()
			|| blk.blockStyle.borderColor.isValid()
			|| blk.blockStyle.leftBarWidth > 0.0;
		if( hasBgBox && blk.blockStyle.padTop > 0.0 )
			curY += blk.blockStyle.padTop;

		QTextOption opt;
		opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
		opt.setAlignment(wantUniformJustify ? Qt::AlignLeft : blk.blockStyle.alignment);
		blk.layout->setTextOption(opt);

		QList<QTextLayout::FormatRange> spanFormats;
		if( !blk.spans.empty() ) {
			spanFormats.reserve(static_cast<qsizetype>(blk.spans.size()));
			for( const RichInlineSpan &sp : blk.spans ) {
				if( sp.length <= 0 )
					continue;
				QTextLayout::FormatRange fr;
				fr.start = sp.start;
				fr.length = sp.length;
				fr.format = toTextCharFormat(sp.style, blkFont, isDark);
				spanFormats.append(fr);
			}
		}
		QVector<qreal> baseSpacing;
		bool hasJaEnSpacing = !blk.baseCharStyle.monospace
			&& computeJaEnQuarterSpacing(blk.displayText, blk.spans, blk.inlineObjects, blkFont, baseSpacing, m_jaEnSpacingDiv, m_lineEndHalfWidth, &m_jaEnFontCache);
		if( computeRubyExtraSpacing(blk.displayText, blk.spans, blk.rubySpans, blkFont, blk.baseCharStyle.foreground, isDark, baseSpacing) )
			hasJaEnSpacing = true;
		QList<QTextLayout::FormatRange> initFormats;
		if( !spanFormats.isEmpty() || hasJaEnSpacing ) {
			initFormats = spanFormats;
			if( hasJaEnSpacing )
				appendSpacingFormatRanges(baseSpacing, initFormats);
			blk.layout->setFormats(initFormats);
		}

		qreal leftM = blk.blockStyle.leftMargin;
		if( blk.blockStyle.listMarker == RichListMarker::Ordered && !blk.blockStyle.listMarkerText.isEmpty() ) {
			const qreal numW = QFontMetricsF(blkFont).horizontalAdvance(blk.blockStyle.listMarkerText) + 10.0;
			leftM = qMax(leftM, blk.blockStyle.listIndent * 20.0 + numW);
		}
		qreal rightM = blk.blockStyle.rightMargin;
		if( blk.blockStyle.widthRatio > 0.0 && blk.blockStyle.widthRatio < 1.0 ) {
			const qreal sidePad = curRect.width() * (1.0 - blk.blockStyle.widthRatio) * 0.5;
			leftM += sidePad;
			rightM += sidePad;
		}
		blk.effectiveLeftMargin = leftM;
		const qreal lineW = qMax(10.0, curRect.width() - leftM - rightM);

		QVector<JustifyLineSnapshot> justifySnapshots;
		auto recordBgSegment = [&](qreal lineTop, qreal lineBot) {
			if( !hasBgBox )
				return;
			const qreal segTop = lineTop - blk.blockStyle.padTop;
			const qreal segBot = lineBot + blk.blockStyle.padBottom;
			if( !blk.bgRects.isEmpty() )
				blk.bgRects.back().setBottom(qMax(blk.bgRects.back().bottom(), segBot));
			else
				blk.bgRects.append(QRectF(curRect.left(), segTop, curRect.width(), qMax(1.0, segBot - segTop)));
			blk.minY = qMin(blk.minY, segTop);
			blk.maxY = qMax(blk.maxY, segBot);
		};

		blk.layout->beginLayout();
		if( blk.displayText.isEmpty() ) {
			QTextLine line = blk.layout->createLine();
			if( line.isValid() ) {
				line.setLineWidth(lineW);
				line.setPosition(QPointF(curRect.left() + leftM, curY));
				const qreal lh = qMax(emptyLineH, line.height());
				blk.minY = curY;
				blk.maxY = curY + lh;
				blk.firstLineY = curY;
				blk.firstLineH = lh;
				recordBgSegment(curY, curY + lh);
				curY += lh;
			} else {
				blk.minY = curY;
				blk.maxY = curY + emptyLineH;
				blk.firstLineY = curY;
				blk.firstLineH = emptyLineH;
				recordBgSegment(curY, curY + emptyLineH);
				curY += emptyLineH;
			}
		} else {
			const bool allowHangingPunct = (blk.blockStyle.headingLevel == 0 && !blk.baseCharStyle.monospace);
			const int textLen = static_cast<int>(blk.displayText.size());
			auto resolveCharStyleAt = [&](int charIdx, QFont &outF, QColor &outFg, QColor &outBg) {
				outF = blkFont;
				outFg = blk.baseCharStyle.foreground;
				outBg = QColor();
				for( const RichInlineSpan &sp : blk.spans ) {
					if( charIdx >= sp.start && charIdx < sp.start + sp.length ) {
						const QTextCharFormat cf = toTextCharFormat(sp.style, blkFont, isDark);
						if( sp.style.monospace )
							outF = resolveMonospaceFont(sp.style.fontPointSize > 0.0 ? sp.style.fontPointSize : blkFont.pointSizeF());
						else {
							if( !sp.style.fontFamily.isEmpty() ) outF.setFamily(sp.style.fontFamily);
							if( sp.style.fontPointSize > 0.0 ) outF.setPointSizeF(sp.style.fontPointSize);
						}
						if( sp.style.bold ) outF.setBold(true);
						if( sp.style.italic ) outF.setItalic(true);
						if( cf.foreground().style() != Qt::NoBrush ) outFg = cf.foreground().color();
						if( cf.background().style() != Qt::NoBrush ) outBg = cf.background().color();
					}
				}
			};
			bool recordedStartRect = false;
			const int effLineSpacingPct = (blk.blockStyle.lineSpacingPercentOverride >= 0) ? blk.blockStyle.lineSpacingPercentOverride : m_lineSpacingPercent;
			qreal prevLineGap = (effLineSpacingPct > 0 && !hasBgBox && curY > m_margin + 0.5)
				? (emptyLineH * effLineSpacingPct / 100.0) : 0.0;
			QVector<KnuthPlassLineSpec> kpLines;
			int kpIdx = 0;
			if( m_knuthPlassEnabled && wantUniformJustify && allowHangingPunct ) {
				kpLines = computeKnuthPlassBreaks(
					blk.displayText, blkFont, initFormats, blk.inlineObjects, blk.rubySpans,
					lineW, m_hangingPunctuation, m_lineEndHalfWidth);
			}
			for( ;; ) {
				QTextLine line = blk.layout->createLine();
				if( !line.isValid() )
					break;

				int hungChars = 0;
				qreal bodyNatW = 0.0;
				bool hasHyphen = false;
				qreal hyphenW = 0.0;
				QFont hyphenFont = blkFont;
				QColor hyphenColor = blk.baseCharStyle.foreground;
				QColor hyphenBg;

				bool usedKp = false;
				if( kpIdx < kpLines.size() && line.textStart() == kpLines[kpIdx].start ) {
					const KnuthPlassLineSpec &kp = kpLines[kpIdx];
					if( setExactLineLength(line, kp.length, textLen, blk.layout.get()) ) {
						const qreal natW = line.naturalTextWidth();
						QFont kpHyphenFont = blkFont;
						QColor kpHyphenCol = blk.baseCharStyle.foreground;
						QColor kpHyphenBg;
						qreal kpHyphenW = 0.0;
						if( kp.hasHyphen && line.textLength() > 0 ) {
							resolveCharStyleAt(line.textStart() + line.textLength() - 1, kpHyphenFont, kpHyphenCol, kpHyphenBg);
							kpHyphenW = QFontMetricsF(kpHyphenFont).horizontalAdvance(QChar('-'));
						}
						const bool fitsWidth = (kp.hungChars > 0) || (natW + kpHyphenW <= lineW + 1.0)
							|| (!kp.hasHyphen && m_lineEndHalfWidth && natW <= lineW + QFontMetricsF(blkFont).horizontalAdvance(QChar(0x3000)) * 0.6 + 1.0);
						if( fitsWidth ) {
							usedKp = true;
							hungChars = kp.hungChars;
							if( kp.hasHyphen ) {
								hasHyphen = true;
								hyphenW = kpHyphenW;
								hyphenFont = kpHyphenFont;
								hyphenColor = kpHyphenCol;
								hyphenBg = kpHyphenBg;
								bodyNatW = natW + kpHyphenW;
							} else if( hungChars > 0 && line.textLength() > hungChars ) {
								bodyNatW = line.cursorToX(line.textStart() + line.textLength() - hungChars);
							} else {
								bodyNatW = natW;
								const int le = line.textStart() + line.textLength();
								if( m_lineEndHalfWidth && le > line.textStart() && le < textLen ) {
									const QChar lastCh = blk.displayText[le - 1];
									if( isFullwidthClosingBracket(lastCh) || isHangingPunctuation(lastCh) ) {
										QFont cf; QColor fg, bg;
										resolveCharStyleAt(le - 1, cf, fg, bg);
										bodyNatW = qMax(0.0, bodyNatW - QFontMetricsF(cf).horizontalAdvance(lastCh) * 0.5);
									}
								}
							}
							++kpIdx;
						}
					}
					if( !usedKp )
						kpLines.clear();
				}

				if( !usedKp ) {
					line.setLineWidth(lineW);
					preventRubyLineSplit(line, blk.rubySpans, textLen);
					bodyNatW = line.naturalTextWidth();
				}

				if( !usedKp && allowHangingPunct && !isMultiCharRubyStartAt(line.textStart() + line.textLength(), blk.rubySpans) ) {
					const int origLen = line.textLength();
					const int nextIdx = line.textStart() + origLen;
					auto closingHalfWidth = [&](int charIdx) -> qreal {
						QFont cf;
						QColor fg, bg;
						resolveCharStyleAt(charIdx, cf, fg, bg);
						return QFontMetricsF(cf).horizontalAdvance(blk.displayText[charIdx]) * 0.5;
					};
					auto isLineEndHalfWidthChar = [](QChar c) -> bool {
						return isFullwidthClosingBracket(c) || isHangingPunctuation(c);
					};
					if( origLen > 0 && nextIdx < textLen && blk.displayText[nextIdx - 1] != QChar::LineSeparator ) {
						if( m_hangingPunctuation && isHangingPunctuation(blk.displayText[nextIdx]) ) {
							if( setExactLineLength(line, origLen + 1, textLen) )
								hungChars = 1;
							else
								line.setLineWidth(lineW);
						} else if( m_hangingPunctuation && nextIdx + 1 < textLen
							&& !blk.displayText[nextIdx].isHighSurrogate()
							&& blk.displayText[nextIdx] != QChar::LineSeparator
							&& isHangingPunctuation(blk.displayText[nextIdx + 1]) )
						{
							if( setExactLineLength(line, origLen + 2, textLen) ) {
								const qreal withPrevW = line.cursorToX(line.textStart() + origLen + 1);
								if( withPrevW <= lineW + 0.5 ) {
									bodyNatW = withPrevW;
									hungChars = 1;
								} else {
									line.setLineWidth(lineW);
								}
							} else {
								line.setLineWidth(lineW);
							}
						} else if( m_hangingPunctuation && nextIdx + 2 < textLen
							&& !blk.displayText[nextIdx].isHighSurrogate()
							&& blk.displayText[nextIdx] != QChar::LineSeparator
							&& isFullwidthClosingBracket(blk.displayText[nextIdx + 1])
							&& isHangingPunctuation(blk.displayText[nextIdx + 2]) )
						{
							if( setExactLineLength(line, origLen + 3, textLen) ) {
								const qreal withCloseW = line.cursorToX(line.textStart() + origLen + 2);
								if( withCloseW <= lineW + 0.5 ) {
									bodyNatW = withCloseW;
									hungChars = 1;
								} else {
									line.setLineWidth(lineW);
								}
							} else {
								line.setLineWidth(lineW);
							}
						} else if( m_lineEndHalfWidth && isLineEndHalfWidthChar(blk.displayText[nextIdx]) ) {
							const qreal halfW = closingHalfWidth(nextIdx);
							if( setExactLineLength(line, origLen + 1, textLen) ) {
								const qreal withCloseW = line.naturalTextWidth();
								if( withCloseW <= lineW + halfW + 0.5 )
									bodyNatW = qMax(0.0, withCloseW - halfW);
								else
									line.setLineWidth(lineW);
							} else {
								line.setLineWidth(lineW);
							}
						} else if( m_lineEndHalfWidth && nextIdx + 1 < textLen
							&& !blk.displayText[nextIdx].isHighSurrogate()
							&& blk.displayText[nextIdx] != QChar::LineSeparator
							&& isLineEndHalfWidthChar(blk.displayText[nextIdx + 1]) )
						{
							const qreal halfW = closingHalfWidth(nextIdx + 1);
							if( setExactLineLength(line, origLen + 2, textLen) ) {
								const qreal with2W = line.naturalTextWidth();
								if( with2W <= lineW + halfW + 0.5 )
									bodyNatW = qMax(0.0, with2W - halfW);
								else
									line.setLineWidth(lineW);
							} else {
								line.setLineWidth(lineW);
							}
						} else if( isIdentChar(blk.displayText[nextIdx]) ) {
							int wordEnd = nextIdx;
							while( wordEnd < textLen && isIdentChar(blk.displayText[wordEnd]) )
								++wordEnd;
							const QVector<WordSplitCandidate> cands = findIdentifierSplitCandidates(blk.displayText, nextIdx, wordEnd);
							if( !cands.isEmpty() ) {
								bool splitApplied = false;
								for( int ci = static_cast<int>(cands.size()) - 1; ci >= 0; --ci ) {
									const WordSplitCandidate &cand = cands[ci];
									QFont wf;
									QColor wfg, wbg;
									resolveCharStyleAt(nextIdx + cand.offset - 1, wf, wfg, wbg);
									const qreal hw = cand.addHyphen ? QFontMetricsF(wf).horizontalAdvance(QChar('-')) : 0.0;
									if( setExactLineLength(line, origLen + cand.offset) ) {
										const qreal candW = line.naturalTextWidth();
										if( candW + hw <= lineW + 0.5 ) {
											bodyNatW = candW + hw;
											hasHyphen = cand.addHyphen;
											hyphenW = hw;
											hyphenFont = wf;
											hyphenColor = wfg;
											hyphenBg = wbg;
											splitApplied = true;
											break;
										}
									}
								}
								if( !splitApplied )
									line.setLineWidth(lineW);
							}
						}
						if( m_lineEndHalfWidth && line.textLength() == origLen && isLineEndHalfWidthChar(blk.displayText[nextIdx - 1]) ) {
							const qreal halfW = closingHalfWidth(nextIdx - 1);
							bodyNatW = qMax(0.0, bodyNatW - halfW);
						}
					}
				}

				if( !recordedStartRect ) {
					blk.firstLineY = curY;
					blk.firstLineH = line.height();
					recordedStartRect = true;
				}
				const QPointF linePos(curRect.left() + leftM, curY);
				line.setPosition(linePos);
				if( wantUniformJustify || hasHyphen ) {
					justifySnapshots.append({
						line.textStart(), line.textLength(), linePos, lineW, bodyNatW,
						line.ascent(), line.height(), hungChars,
						hasHyphen, hyphenW, hyphenFont, hyphenColor, hyphenBg
					});
				}
				const qreal lh = line.height();
				const qreal rubyNeed = rubyExtraTopForLine(line.textStart(), line.textStart() + line.textLength(), blk.rubySpans, blk.spans, blkFont, blk.baseCharStyle.foreground, isDark);
				qreal extraTop = qMax(0.0, rubyNeed - prevLineGap);
				qreal extraBot = 0.0;
				if( !blk.inlineObjects.empty() ) {
					const int ls = line.textStart();
					const int le = ls + line.textLength();
					for( const RichInlineObject &obj : blk.inlineObjects ) {
						if( obj.charIndex >= ls && obj.charIndex < le && obj.logicalHeight > lh ) {
							const qreal halfExtra = (obj.logicalHeight - lh) * 0.5 + 1.0;
							extraTop = qMax(extraTop, halfExtra);
							extraBot = qMax(extraBot, halfExtra);
						}
					}
				}
				const qreal lineGap = (effLineSpacingPct > 0) ? (lh * effLineSpacingPct / 100.0) : 0.0;
				extraBot += lineGap;
				if( extraTop > 0.0 ) {
					curY += extraTop;
					line.setPosition(QPointF(curRect.left() + leftM, curY));
				}
				const QPointF finalLinePos(curRect.left() + leftM, curY);
				if( !justifySnapshots.isEmpty() && justifySnapshots.back().start == line.textStart() )
					justifySnapshots.back().pos = finalLinePos;
				blk.minY = qMin(blk.minY, curY - extraTop);
				blk.maxY = qMax(blk.maxY, curY + lh + extraBot);
				recordBgSegment(curY - extraTop, curY + lh + extraBot);
				curY += lh + extraBot;
				prevLineGap = lineGap;
			}
		}
		blk.layout->endLayout();

		if( wantUniformJustify && justifySnapshots.size() > 1 ) {
			buildUniformJustifiedLineLayouts(blk, blkFont, spanFormats, baseSpacing, justifySnapshots);
		} else if( !justifySnapshots.isEmpty() ) {
			for( const JustifyLineSnapshot &sn : justifySnapshots ) {
				if( !sn.hasHyphen )
					continue;
				const qreal textEndX = sn.pos.x() + (sn.naturalWidth - sn.hyphenWidth);
				RichBlock::LineHyphen lh;
				lh.baselinePos = QPointF(textEndX, sn.pos.y() + sn.ascent);
				lh.bgRect = QRectF(textEndX, sn.pos.y(), sn.hyphenWidth + 1.0, sn.height);
				lh.font = sn.hyphenFont;
				lh.color = sn.hyphenColor;
				lh.bgColor = sn.hyphenBgColor;
				blk.lineHyphens.append(lh);
			}
		}

		if( !blk.inlineObjects.empty() ) {
			for( RichInlineObject &obj : blk.inlineObjects ) {
				obj.drawRect = QRectF();
				if( obj.image.isNull() || obj.logicalWidth <= 0.0 || obj.logicalHeight <= 0.0 )
					continue;
				if( !blk.lineLayouts.empty() && blk.lineLayouts.size() == static_cast<size_t>(justifySnapshots.size()) ) {
					for( size_t li = 0; li < blk.lineLayouts.size(); ++li ) {
						const JustifyLineSnapshot &sn = justifySnapshots[static_cast<qsizetype>(li)];
						if( obj.charIndex >= sn.start && obj.charIndex < sn.start + sn.length && blk.lineLayouts[li] && blk.lineLayouts[li]->lineCount() > 0 ) {
							const QTextLine ln = blk.lineLayouts[li]->lineAt(0);
							const qreal ox = ln.cursorToX(obj.charIndex - sn.start);
							const qreal oy = ln.position().y() + (ln.height() - obj.logicalHeight) * 0.5;
							obj.drawRect = QRectF(ox, oy, obj.logicalWidth, obj.logicalHeight);
							break;
						}
					}
				} else if( blk.layout ) {
					const QTextLine ln = blk.layout->lineForTextPosition(obj.charIndex);
					if( ln.isValid() ) {
						const qreal ox = ln.cursorToX(obj.charIndex);
						const qreal oy = ln.position().y() + (ln.height() - obj.logicalHeight) * 0.5;
						obj.drawRect = QRectF(ox, oy, obj.logicalWidth, obj.logicalHeight);
					}
				}
			}
		}

		finalizeBlockRubyRects(blk, blkFont, isDark, &justifySnapshots);

		if( blk.blockStyle.listMarker == RichListMarker::CheckboxUnchecked
			|| blk.blockStyle.listMarker == RichListMarker::CheckboxChecked )
		{
			const qreal boxSz = qBound(10.0, blk.firstLineH * 0.65, 16.0);
			const qreal bx = blk.startColumnRect.left() + leftM - boxSz - 6.0;
			const qreal by = blk.firstLineY + (blk.firstLineH - boxSz) * 0.5;
			blk.markerRect = QRectF(bx, by, boxSz, boxSz);
		}
		if( hasBgBox && blk.blockStyle.padBottom > 0.0 )
			curY += blk.blockStyle.padBottom;
		if( blk.blockStyle.bottomMargin > 0.0 )
			curY += blk.blockStyle.bottomMargin;
	}

	const qreal deltaY = curY - oldEndY;
	bool scrollChanged = false;
	const qreal localRight = curRect.right();
	if( localRight > m_layoutState.maxRight ) {
		m_layoutState.maxRight = localRight;
		const qreal newContentW = m_layoutState.maxRight + m_margin;
		if( newContentW > m_contentWidth ) {
			m_contentWidth = newContentW;
			scrollChanged = true;
		}
	}
	if( qAbs(deltaY) > 1e-4 ) {
		const size_t laidEnd = static_cast<size_t>(qMin(m_layoutState.nextIndex, static_cast<int>(m_blocks.size())));
		for( size_t i = static_cast<size_t>(startIndex + insertCount); i < laidEnd; ++i )
			shiftRichBlockY(m_blocks[i], deltaY);
		for( PageFootnoteArea &fa : m_pageFootnotes ) {
			fa.areaRect.translate(0.0, deltaY);
			fa.sepLineY += deltaY;
			for( RichBlock &fb : fa.blocks )
				shiftRichBlockY(fb, deltaY);
		}
		m_layoutState.curY += deltaY;
		m_layoutState.maxBottom = qMax(0.0, m_layoutState.maxBottom + deltaY);
		m_contentHeight = qMax(0.0, m_contentHeight + deltaY);
		scrollChanged = true;
	}
	if( scrollChanged )
		updateScrollBars();
	if( viewport() )
		viewport()->update();
	return true;
}

void RichTextEdit::setFootnotes(std::vector<RichFootnoteEntry> footnotes, bool doRelayout)
{
	m_footnotes = std::move(footnotes);
	if( doRelayout )
		relayout();
}

void RichTextEdit::setLayoutRects(const QVector<QRectF> &rects)
{
	m_pageColumnsEnabled = false;
	m_pageRects.clear();
	m_layoutRects = rects;
	relayout();
}

void RichTextEdit::clearLayoutRects()
{
	if( m_layoutRects.isEmpty() )
		return;
	m_layoutRects.clear();
	relayout();
}

void RichTextEdit::setPageColumnsLayout(const QSizeF &pageSize, const QMarginsF &margins, int columns, qreal columnGap, qreal pageGap)
{
	m_pageColumnsEnabled = true;
	m_pageSize = QSizeF(qMax(120.0, pageSize.width()), qMax(120.0, pageSize.height()));
	m_pageMargins = margins;
	m_columnCount = qBound(1, columns, 8);
	m_columnGap = qMax(0.0, columnGap);
	m_pageGap = qMax(8.0, pageGap);
	m_layoutRects.clear();
	relayout();
}

void RichTextEdit::clearPageColumnsLayout()
{
	if( !m_pageColumnsEnabled )
		return;
	m_pageColumnsEnabled = false;
	m_pageRects.clear();
	relayout();
}

qreal RichTextEdit::currentViewportBottomLogical() const
{
	const qreal scale = zoomScale();
	const qreal scrollY = verticalScrollBar() ? static_cast<qreal>(verticalScrollBar()->value()) : 0.0;
	const qreal vpH = viewport() ? static_cast<qreal>(viewport()->height()) : 600.0;
	return (scrollY + vpH) / scale;
}

RichLayoutCheckpoint RichTextEdit::captureLayoutCheckpoint() const
{
	RichLayoutCheckpoint cp;
	cp.pageIdx = m_layoutState.curPageIdx;
	cp.colIdx = m_layoutState.curColIdx;
	cp.activeColumnCount = m_layoutState.activeColumnCount;
	cp.rectIdx = m_layoutState.rectIdx;
	cp.curY = m_layoutState.curY;
	cp.sectionTopY = m_layoutState.sectionTopY;
	cp.sectionMaxY = m_layoutState.sectionMaxY;
	cp.hasColumnContentInSection = m_layoutState.hasColumnContentInSection;
	cp.prevWasSpanAll = m_layoutState.prevWasSpanAll;
	cp.guideSpanCount = static_cast<int>(m_pageGuideSpans.size());
	cp.maxRight = m_layoutState.maxRight;
	cp.maxBottom = m_layoutState.maxBottom;
	return cp;
}

void RichTextEdit::restoreLayoutCheckpoint(const RichLayoutCheckpoint &cp, int blockIndex)
{
	m_layoutState.nextIndex = blockIndex;
	m_layoutState.curPageIdx = cp.pageIdx;
	m_layoutState.curColIdx = cp.colIdx;
	m_layoutState.activeColumnCount = qBound(1, cp.activeColumnCount, 8);
	m_layoutState.rectIdx = cp.rectIdx;
	m_layoutState.curY = cp.curY;
	m_layoutState.sectionTopY = cp.sectionTopY;
	m_layoutState.sectionMaxY = cp.sectionMaxY;
	m_layoutState.hasColumnContentInSection = cp.hasColumnContentInSection;
	m_layoutState.prevWasSpanAll = cp.prevWasSpanAll;
	m_layoutState.maxRight = cp.maxRight;
	m_layoutState.maxBottom = cp.maxBottom;
	m_layoutState.finalized = false;

	if( m_pageColumnsEnabled ) {
		const int keepPages = qBound(1, cp.pageIdx + 1, static_cast<int>(m_pageRects.size()));
		m_pageRects.resize(keepPages);
		const int keepGuides = qBound(0, cp.guideSpanCount, static_cast<int>(m_pageGuideSpans.size()));
		m_pageGuideSpans.resize(keepGuides);

		const int cols = m_layoutState.activeColumnCount;
		const qreal pageContentW = qMax(40.0, m_pageSize.width() - m_pageMargins.left() - m_pageMargins.right());
		const qreal pageColW = qMax(20.0, (pageContentW - m_columnGap * (cols - 1)) / cols);
		const int pg = qBound(0, m_layoutState.curPageIdx, static_cast<int>(m_pageRects.size()) - 1);
		const qreal rawBot = m_pageRects[pg].bottom() - m_pageMargins.bottom();
		const qreal fnRes = m_layoutState.pageFnReserve.value({pg, m_layoutState.curColIdx}, 0.0);
		const qreal bot = qMax(m_pageRects[pg].top() + m_pageMargins.top() + 40.0, rawBot - fnRes);
		const qreal colX = m_layoutState.pageX + m_pageMargins.left() + m_layoutState.curColIdx * (pageColW + m_columnGap);
		m_layoutState.curRect = QRectF(colX, m_layoutState.sectionTopY, pageColW, qMax(1.0, bot - m_layoutState.sectionTopY));
	} else if( !m_layoutState.activeRects.isEmpty() ) {
		const int ri = qBound(0, m_layoutState.rectIdx, static_cast<int>(m_layoutState.activeRects.size()) - 1);
		m_layoutState.curRect = m_layoutState.activeRects[ri];
	}
}

void RichTextEdit::resetLayoutState(const QMap<QPair<int, int>, qreal> &pageFnReserve)
{
	const qreal scale = zoomScale();
	const qreal vpW = viewport() ? static_cast<qreal>(viewport()->width()) : 600.0;
	const qreal pageContentW = qMax(40.0, m_pageSize.width() - m_pageMargins.left() - m_pageMargins.right());
	const int initCols = (!m_blocks.empty() && m_blocks[0].blockStyle.columnCountOverride > 0)
		? qBound(1, m_blocks[0].blockStyle.columnCountOverride, 8)
		: m_columnCount;
	const qreal pageColW = qMax(20.0, (pageContentW - m_columnGap * (initCols - 1)) / initCols);

	m_layoutState = {};
	m_layoutState.activeColumnCount = initCols;
	m_layoutState.pageFnReserve = pageFnReserve;
	m_layoutState.pageX = m_margin;
	m_pageRects.clear();
	m_pageGuideSpans.clear();
	m_pageFootnotes.clear();

	if( m_pageColumnsEnabled ) {
		m_layoutState.pageX = qMax(m_pageGap, (vpW / scale - m_pageSize.width()) * 0.5);
		const QRectF pageR(m_layoutState.pageX, m_pageGap, m_pageSize.width(), m_pageSize.height());
		m_pageRects.append(pageR);
		m_layoutState.curPageIdx = 0;
		m_layoutState.curColIdx = 0;
		m_layoutState.sectionTopY = pageR.top() + m_pageMargins.top();
		m_layoutState.sectionMaxY = m_layoutState.sectionTopY;
		const qreal rawBot = pageR.bottom() - m_pageMargins.bottom();
		const qreal fnRes = m_layoutState.pageFnReserve.value({0, 0}, 0.0);
		const qreal bot = qMax(m_layoutState.sectionTopY + 40.0, rawBot - fnRes);
		m_layoutState.curRect = QRectF(m_layoutState.pageX + m_pageMargins.left(), m_layoutState.sectionTopY, pageColW, qMax(1.0, bot - m_layoutState.sectionTopY));
		m_layoutState.curY = m_layoutState.sectionTopY;
	} else {
		if( !m_layoutRects.isEmpty() ) {
			m_layoutState.activeRects = m_layoutRects;
		} else {
			const qreal availW = qMax(40.0, vpW / scale - m_margin * 2.0);
			m_layoutState.activeRects.append(QRectF(m_margin, m_margin, availW, 0.0));
		}
		m_layoutState.curRect = m_layoutState.activeRects[0];
		m_layoutState.curY = m_layoutState.curRect.top();
	}
	m_layoutState.initialized = true;
	m_layoutState.finalized = false;
}

void RichTextEdit::layoutOneBlock(size_t blkIdx, const QFont &baseFont, qreal bodyLineSpacing, bool isDark,
                                  qreal pageContentW, qreal pageContentH, qreal /*defaultPageColW*/)
{
	auto &curPageIdx = m_layoutState.curPageIdx;
	auto &curColIdx = m_layoutState.curColIdx;
	auto &activeColCount = m_layoutState.activeColumnCount;
	auto &rectIdx = m_layoutState.rectIdx;
	auto &curY = m_layoutState.curY;
	auto &sectionTopY = m_layoutState.sectionTopY;
	auto &sectionMaxY = m_layoutState.sectionMaxY;
	auto &hasColumnContentInSection = m_layoutState.hasColumnContentInSection;
	auto &prevWasSpanAll = m_layoutState.prevWasSpanAll;
	auto &pageX = m_layoutState.pageX;
	auto &maxRight = m_layoutState.maxRight;
	auto &maxBottom = m_layoutState.maxBottom;
	auto &curRect = m_layoutState.curRect;
	auto &activeRects = m_layoutState.activeRects;
	const auto &pageFnReserve = m_layoutState.pageFnReserve;

	auto calcColW = [&](int cols) -> qreal {
		const int c = qBound(1, cols, 8);
		return qMax(20.0, (pageContentW - m_columnGap * (c - 1)) / c);
	};
	auto appendPage = [&]() -> int {
		const int pageIdx = static_cast<int>(m_pageRects.size());
		const qreal pageTop = m_pageGap + pageIdx * (m_pageSize.height() + m_pageGap);
		const QRectF pageR(pageX, pageTop, m_pageSize.width(), m_pageSize.height());
		m_pageRects.append(pageR);
		return pageIdx;
	};
	auto pageContentTop = [&](int pageIdx) -> qreal {
		return m_pageRects[pageIdx].top() + m_pageMargins.top();
	};
	auto maxPageFnReserve = [&](int pageIdx) -> qreal {
		qreal res = 0.0;
		for( auto it = pageFnReserve.constBegin(); it != pageFnReserve.constEnd(); ++it ) {
			if( it.key().first == pageIdx )
				res = qMax(res, it.value());
		}
		return res;
	};
	auto pageContentBottom = [&](int pageIdx, int colIdx = -1) -> qreal {
		const qreal rawBot = m_pageRects[pageIdx].bottom() - m_pageMargins.bottom();
		const qreal fnRes = (colIdx >= 0) ? pageFnReserve.value({pageIdx, colIdx}, 0.0) : maxPageFnReserve(pageIdx);
		qreal bot = qMax(pageContentTop(pageIdx) + 40.0, rawBot - fnRes);
		if( m_layoutState.balancePageIdx == pageIdx && m_layoutState.balancePageBotY > 0.0 )
			bot = qMin(bot, m_layoutState.balancePageBotY);
		return bot;
	};
	auto pageFullRect = [&](int pageIdx, qreal topY) -> QRectF {
		const qreal bot = pageContentBottom(pageIdx, -1);
		return QRectF(pageX + m_pageMargins.left(), topY, pageContentW, qMax(1.0, bot - topY));
	};
	auto pageColRect = [&](int pageIdx, int colIdx, qreal topY) -> QRectF {
		const qreal bot = pageContentBottom(pageIdx, colIdx);
		const qreal colW = calcColW(activeColCount);
		const qreal colX = pageX + m_pageMargins.left() + colIdx * (colW + m_columnGap);
		return QRectF(colX, topY, colW, qMax(1.0, bot - topY));
	};
	auto flushGuideSpan = [&](qreal endY) {
		if( !m_pageColumnsEnabled || activeColCount <= 1 || !hasColumnContentInSection )
			return;
		const qreal rawBot = m_pageRects[curPageIdx].bottom() - m_pageMargins.bottom();
		const qreal clampedTop = qMax(pageContentTop(curPageIdx), sectionTopY);
		const qreal clampedBot = qMin(rawBot, endY);
		if( clampedBot > clampedTop + 4.0 )
			m_pageGuideSpans.append({curPageIdx, clampedTop, clampedBot, activeColCount});
	};

	RichBlock &blk = m_blocks[blkIdx];
	blk.startCheckpoint = captureLayoutCheckpoint();
	blk.hasStartCheckpoint = true;

	//	文書途中での <!-- columns: N --> による段数切替（ページレイアウト ON 時のみ有効）
	if( m_pageColumnsEnabled ) {
		const int targetCols = (blk.blockStyle.columnCountOverride > 0)
			? qBound(1, blk.blockStyle.columnCountOverride, 8)
			: m_columnCount;
		if( targetCols != activeColCount ) {
			if( hasColumnContentInSection ) {
				if( activeColCount > 1 && blkIdx > 0 ) {
					balanceCurrentMultiColumnSection(static_cast<int>(blkIdx) - 1, baseFont, bodyLineSpacing, isDark,
					                                 pageContentW, pageContentH, calcColW(m_columnCount));
					blk.startCheckpoint = captureLayoutCheckpoint();
				}
				curY = qMax(curY, sectionMaxY);
				flushGuideSpan(curY);
				sectionTopY = curY;
				sectionMaxY = curY;
				curColIdx = 0;
				hasColumnContentInSection = false;
			} else if( curY > sectionTopY ) {
				sectionTopY = curY;
				sectionMaxY = curY;
				curColIdx = 0;
			}
			activeColCount = targetCols;
			curRect = pageColRect(curPageIdx, curColIdx, sectionTopY);
		}
	}
	const qreal pageColW = calcColW(activeColCount);

	if( blk.blockStyle.horizontalRule ) {
			blk.layout.reset();
			blk.lineLayouts.clear();
			blk.lineLayoutStarts.clear();
			blk.lineHyphens.clear();
			blk.bgRects.clear();
			if( m_pageColumnsEnabled ) {
				blk.startColumnRect = curRect;
				blk.minY = blk.maxY = curY;
				blk.firstLineY = curY;
				blk.firstLineH = 0.0;
				const qreal pageTop = pageContentTop(curPageIdx);
				const qreal pageBot = pageContentBottom(curPageIdx);
				if( (blk.blockStyle.forcePageBreak || prevWasSpanAll) && (curY > pageTop || curColIdx > 0) ) {
					//	青空文庫［＃改ページ］/［＃改丁］または段抜きタイトル・著者直後の --- は次ページ先頭へ送る
					flushGuideSpan(pageBot);
					curPageIdx = appendPage();
					curColIdx = 0;
					sectionTopY = pageContentTop(curPageIdx);
					sectionMaxY = sectionTopY;
					hasColumnContentInSection = false;
					prevWasSpanAll = false;
					curRect = pageColRect(curPageIdx, 0, sectionTopY);
					curY = sectionTopY;
				} else if( activeColCount > 1 && curY > sectionTopY ) {
					//	多段組：左段なら右段先頭へ（改段）、最終段なら次ページ先頭へ（改ページ）
					sectionMaxY = qMax(sectionMaxY, curY);
					if( curColIdx + 1 < activeColCount ) {
						++curColIdx;
						curRect = pageColRect(curPageIdx, curColIdx, sectionTopY);
						curY = sectionTopY;
					} else {
						flushGuideSpan(pageBot);
						curPageIdx = appendPage();
						curColIdx = 0;
						sectionTopY = pageContentTop(curPageIdx);
						sectionMaxY = sectionTopY;
						hasColumnContentInSection = false;
						curRect = pageColRect(curPageIdx, 0, sectionTopY);
						curY = sectionTopY;
					}
				} else if( activeColCount <= 1 && curY > pageTop ) {
					//	1 段組：次ページ先頭へ（改ページ）
					curPageIdx = appendPage();
					curColIdx = 0;
					sectionTopY = pageContentTop(curPageIdx);
					sectionMaxY = sectionTopY;
					hasColumnContentInSection = false;
					curRect = pageColRect(curPageIdx, 0, sectionTopY);
					curY = sectionTopY;
				}
			} else {
				curY += blk.blockStyle.topMargin;
				blk.startColumnRect = curRect;
				blk.minY = curY;
				blk.maxY = curY + 2.0;
				blk.firstLineY = curY;
				blk.firstLineH = 2.0;
				maxRight = qMax(maxRight, curRect.right());
				maxBottom = qMax(maxBottom, blk.maxY);
				curY += 2.0 + blk.blockStyle.bottomMargin;
			}
			return;
		}

		const bool isImageBlock = !blk.image.isNull();
		const bool isTableBlock = (blk.table != nullptr && blk.table->rowCount > 0 && blk.table->colCount > 0);
		const bool isBoxBlock = (blk.box != nullptr);
		bool isSpanAll = (m_pageColumnsEnabled && activeColCount > 1 && blk.blockStyle.spanAllColumns);
		if( isTableBlock && m_pageColumnsEnabled && activeColCount > 1 && !isSpanAll ) {
			if( shouldAutoSpanTableBlock(blk, pageColW, baseFont, isDark, m_jaEnSpacingDiv, m_lineEndHalfWidth, &m_jaEnFontCache) )
				isSpanAll = true;
		}
		const bool hasVisibleContent = isImageBlock || isTableBlock || isBoxBlock || !blk.displayText.isEmpty() || blk.blockStyle.listMarker != RichListMarker::None;

		if( m_pageColumnsEnabled ) {
			if( isSpanAll ) {
				if( hasColumnContentInSection ) {
					if( activeColCount > 1 && blkIdx > 0 ) {
						balanceCurrentMultiColumnSection(static_cast<int>(blkIdx) - 1, baseFont, bodyLineSpacing, isDark,
						                                 pageContentW, pageContentH, calcColW(m_columnCount));
						blk.startCheckpoint = captureLayoutCheckpoint();
					}
					curY = qMax(curY, sectionMaxY);
					flushGuideSpan(curY);
					sectionTopY = curY;
					sectionMaxY = curY;
					curColIdx = 0;
					hasColumnContentInSection = false;
				} else if( curY > sectionTopY ) {
					sectionTopY = curY;
					sectionMaxY = curY;
				}
				curRect = pageFullRect(curPageIdx, sectionTopY);
			} else {
				if( prevWasSpanAll && curY > pageContentTop(curPageIdx) ) {
					curY += bodyLineSpacing;
					sectionTopY = curY;
					sectionMaxY = curY;
				}
				prevWasSpanAll = false;
				curRect = pageColRect(curPageIdx, curColIdx, sectionTopY);
			}
		}

		auto advanceRectIfNeeded = [&](qreal itemH) -> bool {
			if( m_pageColumnsEnabled ) {
				const qreal pageBot = isSpanAll ? pageContentBottom(curPageIdx, -1) : pageContentBottom(curPageIdx, curColIdx);
				const qreal rawPageBot = m_pageRects[curPageIdx].bottom() - m_pageMargins.bottom();
				const qreal minTop = isSpanAll ? pageContentTop(curPageIdx) : sectionTopY;
				if( curY + itemH > pageBot && curY > minTop ) {
					if( isSpanAll ) {
						flushGuideSpan(rawPageBot);
						curPageIdx = appendPage();
						curColIdx = 0;
						sectionTopY = pageContentTop(curPageIdx);
						sectionMaxY = sectionTopY;
						hasColumnContentInSection = false;
						curRect = pageFullRect(curPageIdx, sectionTopY);
						curY = sectionTopY;
						return true;
					}
					sectionMaxY = qMax(sectionMaxY, curY);
					if( curColIdx + 1 < activeColCount ) {
						++curColIdx;
						curRect = pageColRect(curPageIdx, curColIdx, sectionTopY);
						curY = sectionTopY;
						return true;
					}
					flushGuideSpan(rawPageBot);
					curPageIdx = appendPage();
					curColIdx = 0;
					sectionTopY = pageContentTop(curPageIdx);
					sectionMaxY = sectionTopY;
					hasColumnContentInSection = false;
					curRect = pageColRect(curPageIdx, 0, sectionTopY);
					curY = sectionTopY;
					return true;
				}
				return false;
			}
			if( curRect.height() > 0.0
				&& curY + itemH > curRect.bottom()
				&& curY > curRect.top()
				&& rectIdx + 1 < activeRects.size() )
			{
				++rectIdx;
				curRect = activeRects[rectIdx];
				curY = curRect.top();
				return true;
			}
			return false;
		};

		QFont blkFont = baseFont;
		bool fontModified = false;
		if( blk.baseCharStyle.monospace ) {
			blkFont = resolveMonospaceFont(blk.baseCharStyle.fontPointSize > 0.0 ? blk.baseCharStyle.fontPointSize : baseFont.pointSizeF());
			fontModified = true;
		} else {
			if( !blk.baseCharStyle.fontFamily.isEmpty() ) {
				blkFont.setFamily(blk.baseCharStyle.fontFamily);
				fontModified = true;
			}
			if( blk.baseCharStyle.fontPointSize > 0.0 ) {
				blkFont.setPointSizeF(blk.baseCharStyle.fontPointSize);
				fontModified = true;
			}
		}
		if( blk.baseCharStyle.bold ) {
			blkFont.setBold(true);
			fontModified = true;
		}
		if( blk.baseCharStyle.italic ) {
			blkFont.setItalic(true);
			fontModified = true;
		}
		if( blk.baseCharStyle.strikeOut ) {
			blkFont.setStrikeOut(true);
			fontModified = true;
		}
		if( blk.baseCharStyle.underline ) {
			blkFont.setUnderline(true);
			fontModified = true;
		}

		const qreal emptyLineH = fontModified ? qMax(1.0, QFontMetricsF(blkFont).lineSpacing()) : bodyLineSpacing;

		qreal topAnchor = m_pageColumnsEnabled ? (isSpanAll ? pageContentTop(curPageIdx) : sectionTopY) : curRect.top();
		if( m_pageColumnsEnabled && blk.blockStyle.keepWithNext && curY > topAnchor ) {
			auto resolveBlkFont = [&](const RichBlock &b) -> QFont {
				QFont f = baseFont;
				if( b.baseCharStyle.monospace )
					f = resolveMonospaceFont(b.baseCharStyle.fontPointSize > 0.0 ? b.baseCharStyle.fontPointSize : baseFont.pointSizeF());
				else {
					if( !b.baseCharStyle.fontFamily.isEmpty() )
						f.setFamily(b.baseCharStyle.fontFamily);
					if( b.baseCharStyle.fontPointSize > 0.0 )
						f.setPointSizeF(b.baseCharStyle.fontPointSize);
				}
				if( b.baseCharStyle.bold ) f.setBold(true);
				if( b.baseCharStyle.italic ) f.setItalic(true);
				return f;
			};
			auto estimateBlkH = [&](const RichBlock &b, qreal availW, bool fullBlock) -> qreal {
				if( !b.image.isNull() ) {
					const qreal ew = qMax(10.0, availW - b.blockStyle.leftMargin - b.blockStyle.rightMargin);
					const QSizeF sz = computeImageTargetSize(b.image.deviceIndependentSize(), ew, b.imageWidthSpec, b.imageHeightSpec);
					return qMin(sz.height(), fullBlock ? pageContentH : (pageContentH * 0.5));
				}
				const QFont f = resolveBlkFont(b);
				const qreal ls = qMax(1.0, QFontMetricsF(f).lineSpacing());
				if( b.table && b.table->rowCount > 0 && b.table->colCount > 0 ) {
					const int bCols = (b.blockStyle.columnCountOverride > 0) ? qBound(1, b.blockStyle.columnCountOverride, 8) : m_columnCount;
					const qreal bColW = calcColW(bCols);
					const bool bSpanAll = (bCols > 1)
						&& (b.blockStyle.spanAllColumns
							|| shouldAutoSpanTableBlock(b, bColW, baseFont, isDark, m_jaEnSpacingDiv, m_lineEndHalfWidth, &m_jaEnFontCache));
					const bool bCompact = (bCols > 1 && !bSpanAll);
					const qreal bScale = bCompact ? 0.88 : 1.0;
					const qreal bPad = bCompact ? qMin(b.table->cellPadding, 3.5) : b.table->cellPadding;
					const qreal estH = estimateTableTotalHeight(
						b, availW, bPad, bScale, baseFont, isDark,
						m_jaEnSpacingDiv, m_lineEndHalfWidth, &m_jaEnFontCache);
					//	テーブル全体がページに収まる場合は丸ごと段送りされるため全体高さで見積もる
					if( estH <= pageContentH )
						return estH;
					return qMax(24.0, (ls + bPad * 2.0) * qMin(2, b.table->rowCount));
				}
				if( b.box )
					return qMax(32.0, ls + 16.0);
				if( !fullBlock )
					return ls + b.blockStyle.padTop;
				if( b.displayText.isEmpty() )
					return ls;
				QTextLayout tmpLayout(b.displayText, f);
				QTextOption tmpOpt;
				tmpOpt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
				tmpLayout.setTextOption(tmpOpt);
				const qreal ew = qMax(20.0, availW - b.blockStyle.leftMargin - b.blockStyle.rightMargin);
				tmpLayout.beginLayout();
				qreal h = 0.0;
				for( ;; ) {
					QTextLine tl = tmpLayout.createLine();
					if( !tl.isValid() )
						break;
					tl.setLineWidth(ew);
					h += tl.height();
				}
				tmpLayout.endLayout();
				return (h > 0.0 ? h : ls) + b.blockStyle.padTop + b.blockStyle.padBottom;
			};

			qreal needH = blk.blockStyle.topMargin
				+ estimateBlkH(blk, curRect.width(), true)
				+ blk.blockStyle.bottomMargin;
			bool nextIsSpanAll = false;
			int chained = 0;
			for( size_t ni = blkIdx + 1; ni < m_blocks.size() && chained < 3; ++ni ) {
				const RichBlock &nb = m_blocks[ni];
				if( nb.blockStyle.horizontalRule )
					break;
				const bool nbHasContent = !nb.image.isNull()
					|| (nb.table != nullptr && nb.table->rowCount > 0 && nb.table->colCount > 0)
					|| (nb.box != nullptr)
					|| !nb.displayText.trimmed().isEmpty()
					|| nb.blockStyle.listMarker != RichListMarker::None;
				if( !nbHasContent )
					continue;
				const int nbCols = (nb.blockStyle.columnCountOverride > 0) ? qBound(1, nb.blockStyle.columnCountOverride, 8) : m_columnCount;
				const qreal nbColW = calcColW(nbCols);
				const bool nbSpanAll = (nbCols > 1)
					&& (nb.blockStyle.spanAllColumns
						|| (nb.table != nullptr && shouldAutoSpanTableBlock(nb, nbColW, baseFont, isDark, m_jaEnSpacingDiv, m_lineEndHalfWidth, &m_jaEnFontCache)));
				if( nbSpanAll || nbCols != activeColCount )
					nextIsSpanAll = true;
				const qreal nbAvailW = nbSpanAll ? pageContentW : nbColW;
				needH += nb.blockStyle.topMargin;
				if( nb.blockStyle.keepWithNext ) {
					needH += estimateBlkH(nb, nbAvailW, true) + nb.blockStyle.bottomMargin;
					++chained;
				} else {
					needH += estimateBlkH(nb, nbAvailW, false);
					//	直後が段抜きブロックで現在位置より sectionMaxY が下にある場合、その分も見込む
					if( (nbSpanAll || nbCols != activeColCount) && !isSpanAll && hasColumnContentInSection && sectionMaxY > curY )
						needH = qMax(needH, (sectionMaxY - curY) + nb.blockStyle.topMargin + estimateBlkH(nb, nbAvailW, false));
					break;
				}
			}
			if( curY + needH > pageContentBottom(curPageIdx) ) {
				//	直後が段抜きブロックの場合は右段へ送ってもテーブルが次ページへ飛ぶため、直接次ページへ送る
				if( nextIsSpanAll && !isSpanAll && curColIdx + 1 < activeColCount ) {
					sectionMaxY = qMax(sectionMaxY, curY);
					curColIdx = activeColCount - 1;
				}
				if( advanceRectIfNeeded(needH) )
					topAnchor = isSpanAll ? pageContentTop(curPageIdx) : sectionTopY;
			}
		}
		if( curY > topAnchor && blk.blockStyle.topMargin > 0.0 )
			curY += blk.blockStyle.topMargin;

		blk.minY = std::numeric_limits<qreal>::max();
		blk.maxY = std::numeric_limits<qreal>::lowest();
		blk.firstLineY = curY;
		blk.firstLineH = emptyLineH;
		blk.startColumnRect = curRect;
		blk.markerRect = QRectF();
		blk.imageRect = QRectF();

		if( isImageBlock ) {
			blk.layout.reset();
			const qreal leftM = blk.blockStyle.leftMargin;
			const qreal rightM = blk.blockStyle.rightMargin;
			const qreal eqNumReserve = blk.equationNumber.isEmpty()
				? 0.0
				: (QFontMetricsF(blkFont).horizontalAdvance(blk.equationNumber) + 12.0);
			auto calcImgSize = [&]() -> QSizeF {
				const qreal rawAvailW = qMax(10.0, curRect.width() - leftM - rightM);
				const qreal availW = (eqNumReserve > 0.0 && rawAvailW > eqNumReserve + 20.0)
					? (rawAvailW - eqNumReserve) : rawAvailW;
				QSizeF sz = computeImageTargetSize(blk.image.deviceIndependentSize(), availW, blk.imageWidthSpec, blk.imageHeightSpec);
				if( m_pageColumnsEnabled && pageContentH > 10.0 && sz.height() > pageContentH ) {
					const qreal scaleDown = pageContentH / sz.height();
					sz = QSizeF(qMax(1.0, sz.width() * scaleDown), pageContentH);
				}
				return sz;
			};
			QSizeF targetSz = calcImgSize();
			if( advanceRectIfNeeded(targetSz.height()) )
				targetSz = calcImgSize();

			const qreal availW = qMax(10.0, curRect.width() - leftM - rightM);
			qreal imgX = curRect.left() + leftM;
			if( (blk.blockStyle.alignment & Qt::AlignHCenter) != 0 ) {
				imgX += qMax(0.0, (availW - targetSz.width()) * 0.5);
				if( eqNumReserve > 0.0 ) {
					const qreal maxImgRight = curRect.right() - rightM - eqNumReserve;
					if( imgX + targetSz.width() > maxImgRight )
						imgX = qMax(curRect.left() + leftM, maxImgRight - targetSz.width());
				}
			} else if( (blk.blockStyle.alignment & Qt::AlignRight) != 0 ) {
				imgX += qMax(0.0, availW - eqNumReserve - targetSz.width());
			}

			blk.startColumnRect = curRect;
			blk.imageRect = QRectF(imgX, curY, targetSz.width(), targetSz.height());
			blk.minY = curY;
			blk.maxY = curY + targetSz.height();
			blk.firstLineY = curY;
			blk.firstLineH = targetSz.height();
			maxRight = qMax(maxRight, blk.equationNumber.isEmpty() ? blk.imageRect.right() : (curRect.right() - rightM));
			maxBottom = qMax(maxBottom, blk.maxY);
			curY += targetSz.height() + blk.blockStyle.bottomMargin;

			if( m_pageColumnsEnabled ) {
				if( isSpanAll ) {
					sectionTopY = curY;
					sectionMaxY = curY;
					curColIdx = 0;
					hasColumnContentInSection = false;
				} else {
					hasColumnContentInSection = true;
					sectionMaxY = qMax(sectionMaxY, curY);
				}
			}
			return;
		}

		if( isBoxBlock ) {
			const qreal leftM = blk.blockStyle.leftMargin;
			const qreal rightM = blk.blockStyle.rightMargin;
			qreal availW = qMax(20.0, curRect.width() - leftM - rightM);
			qreal boxH = layoutBlockInsideBox(blk, curRect.left() + leftM, curY, availW, baseFont, isDark, m_jaEnSpacingDiv, m_lineEndHalfWidth, &m_jaEnFontCache, m_lineSpacingPercent);
			if( advanceRectIfNeeded(boxH) ) {
				availW = qMax(20.0, curRect.width() - leftM - rightM);
				boxH = layoutBlockInsideBox(blk, curRect.left() + leftM, curY, availW, baseFont, isDark, m_jaEnSpacingDiv, m_lineEndHalfWidth, &m_jaEnFontCache, m_lineSpacingPercent);
			}
			blk.startColumnRect = curRect;
			maxRight = qMax(maxRight, curRect.left() + leftM + availW);
			maxBottom = qMax(maxBottom, blk.maxY);
			curY += boxH + blk.blockStyle.bottomMargin;
			if( m_pageColumnsEnabled ) {
				if( isSpanAll ) {
					sectionTopY = curY;
					sectionMaxY = curY;
					curColIdx = 0;
					hasColumnContentInSection = false;
				} else {
					hasColumnContentInSection = true;
					sectionMaxY = qMax(sectionMaxY, curY);
				}
			}
			return;
		}

		if( isTableBlock ) {
			blk.layout.reset();
			RichTableData &tbl = *blk.table;
			const int nRows = tbl.rowCount;
			const int nCols = tbl.colCount;
			const bool compactInColumn = (m_pageColumnsEnabled && activeColCount > 1 && !isSpanAll);
			const qreal tableFontScale = compactInColumn ? 0.88 : 1.0;
			const qreal pad = compactInColumn ? qMin(tbl.cellPadding, 3.5) : tbl.cellPadding;
			const qreal leftM = blk.blockStyle.leftMargin;
			const qreal rightM = blk.blockStyle.rightMargin;

			auto layoutTableCellsForWidth = [&](qreal availW, QVector<qreal> &colWidths, QVector<qreal> &rowHeights) -> qreal {
				qreal sumMinW = 0.0;
				qreal sumPrefW = 0.0;
				computeTableColumnWidths(
					tbl, availW, pad, tableFontScale, baseFont, isDark,
					m_jaEnSpacingDiv, m_lineEndHalfWidth, &m_jaEnFontCache,
					colWidths, sumMinW, sumPrefW);

				//	2) 確定した列幅で各セルの QTextLayout を折り返し、行高さを算出
				rowHeights.assign(nRows, emptyLineH * tableFontScale + pad * 2.0);
				for( RichTableCell &cell : tbl.cells ) {
					const int cEnd = qMin(nCols, cell.col + cell.colSpan);
					qreal spanW = 0.0;
					for( int c = cell.col; c < cEnd; ++c ) spanW += colWidths[c];
					const qreal textW = qMax(6.0, spanW - pad * 2.0);
					const QFont cf = makeTableCellFont(cell.baseCharStyle, baseFont, tableFontScale);
					const QFontMetricsF cfm(cf);
					const qreal cellMinH = qMax(1.0, cfm.lineSpacing());

					cell.layout = std::make_unique<QTextLayout>(cell.displayText, cf);
					QTextOption copt;
					copt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
					copt.setAlignment(cell.alignment);
					cell.layout->setTextOption(copt);
					if( !cell.spans.empty() || !cell.inlineObjects.empty() ) {
						QList<QTextLayout::FormatRange> fmts;
						fmts.reserve(static_cast<qsizetype>(cell.spans.size() + cell.inlineObjects.size()));
						for( const RichInlineSpan &sp : cell.spans ) {
							if( sp.length <= 0 ) continue;
							QTextLayout::FormatRange fr;
							fr.start = sp.start;
							fr.length = sp.length;
							fr.format = toTextCharFormat(sp.style, cf, isDark);
							fmts.append(fr);
						}
						QVector<qreal> cellSp;
						if( !cell.baseCharStyle.monospace
							&& computeJaEnQuarterSpacing(cell.displayText, cell.spans, cell.inlineObjects, cf, cellSp, m_jaEnSpacingDiv, m_lineEndHalfWidth, &m_jaEnFontCache) )
						{
							appendSpacingFormatRanges(cellSp, fmts);
						}
						if( !fmts.isEmpty() )
							cell.layout->setFormats(fmts);
					}
					qreal yOff = 0.0;
					cell.layout->beginLayout();
					if( cell.displayText.isEmpty() ) {
						yOff = cellMinH;
					} else {
						for( ;; ) {
							QTextLine ln = cell.layout->createLine();
							if( !ln.isValid() ) break;
							ln.setLineWidth(textW);
							const qreal lh = ln.height();
							qreal extraTop = 0.0;
							qreal extraBot = 0.0;
							if( !cell.inlineObjects.empty() ) {
								const int ls = ln.textStart();
								const int le = ls + ln.textLength();
								for( const RichInlineObject &obj : cell.inlineObjects ) {
									if( obj.charIndex >= ls && obj.charIndex < le && obj.logicalHeight > lh ) {
										const qreal halfExtra = (obj.logicalHeight - lh) * 0.5 + 1.0;
										extraTop = qMax(extraTop, halfExtra);
										extraBot = qMax(extraBot, halfExtra);
									}
								}
							}
							yOff += extraTop;
							ln.setPosition(QPointF(0.0, yOff));
							yOff += lh + extraBot;
						}
						if( yOff <= 0.0 ) yOff = cellMinH;
					}
					cell.layout->endLayout();
					const qreal needH = yOff + pad * 2.0;
					if( cell.rowSpan == 1 && cell.row >= 0 && cell.row < nRows )
						rowHeights[cell.row] = qMax(rowHeights[cell.row], needH);
				}
				//	rowSpan > 1 のセルの高さ不足を最下行に加算
				for( const RichTableCell &cell : tbl.cells ) {
					if( cell.rowSpan <= 1 || cell.row < 0 || !cell.layout ) continue;
					const int rEnd = qMin(nRows, cell.row + cell.rowSpan);
					if( rEnd <= cell.row ) continue;
					qreal sumH = 0.0;
					for( int r = cell.row; r < rEnd; ++r ) sumH += rowHeights[r];
					const qreal needH = cell.layout->boundingRect().height() + pad * 2.0;
					if( needH > sumH )
						rowHeights[rEnd - 1] += (needH - sumH);
				}
				qreal totalH = 0.0;
				for( qreal h : rowHeights ) totalH += h;
				return totalH;
			};

			const qreal initAvailW = qMax(40.0, curRect.width() - leftM - rightM);
			qreal totalTableH = layoutTableCellsForWidth(initAvailW, tbl.colWidths, tbl.rowHeights);

			//	テーブル全体が次段／次ページに丸ごと収まるなら先に送る
			if( m_pageColumnsEnabled && totalTableH <= pageContentH ) {
				if( advanceRectIfNeeded(totalTableH) ) {
					const qreal newAvailW = qMax(40.0, curRect.width() - leftM - rightM);
					if( qAbs(newAvailW - initAvailW) > 1.0 )
						totalTableH = layoutTableCellsForWidth(newAvailW, tbl.colWidths, tbl.rowHeights);
				}
			}

			//	行ごとに Y 座標と割付矩形を割り当てる（巨大テーブルは行単位で段送り・改ページ）
			QVector<qreal> rowY(nRows, curY);
			QVector<QRectF> rowColRect(nRows, curRect);
			QVector<bool> rowCoveredBySpan(nRows, false);
			QVector<int> rowSpanEnd(nRows, 0);
			for( int r = 0; r < nRows; ++r )
				rowSpanEnd[r] = r + 1;
			for( const RichTableCell &cell : tbl.cells ) {
				if( cell.rowSpan > 1 && cell.row >= 0 && cell.row < nRows ) {
					const int rEnd = qMin(nRows, cell.row + cell.rowSpan);
					rowSpanEnd[cell.row] = qMax(rowSpanEnd[cell.row], rEnd);
					for( int r = cell.row + 1; r < rEnd; ++r )
						rowCoveredBySpan[r] = true;
				}
			}
			for( int r = 0; r < nRows; ++r ) {
				if( !rowCoveredBySpan[r] ) {
					int groupEnd = rowSpanEnd[r];
					for( int rr = r; rr < groupEnd; ++rr )
						groupEnd = qMax(groupEnd, rowSpanEnd[rr]);
					qreal groupH = 0.0;
					for( int rr = r; rr < groupEnd; ++rr )
						groupH += tbl.rowHeights[rr];
					if( m_pageColumnsEnabled && pageContentH > 10.0 && groupH > pageContentH )
						groupH = tbl.rowHeights[r];
					advanceRectIfNeeded(groupH);
				}
				rowY[r] = curY;
				rowColRect[r] = curRect;
				curY += tbl.rowHeights[r];
				if( m_pageColumnsEnabled && !isSpanAll ) {
					hasColumnContentInSection = true;
					sectionMaxY = qMax(sectionMaxY, curY);
				}
			}

			//	各列の X オフセットを算出し、全セルの cellRect / textPos を確定
			QVector<qreal> colX(nCols, 0.0);
			qreal accX = 0.0;
			for( int c = 0; c < nCols; ++c ) {
				colX[c] = accX;
				accX += tbl.colWidths[c];
			}
			const qreal totalTableW = accX;
			auto calcTableBaseX = [&](const QRectF &rRect) -> qreal {
				const qreal avail = qMax(0.0, rRect.width() - leftM - rightM);
				qreal bx = rRect.left() + leftM;
				if( (blk.blockStyle.alignment & Qt::AlignHCenter) != 0 )
					bx += qMax(0.0, (avail - totalTableW) * 0.5);
				else if( (blk.blockStyle.alignment & Qt::AlignRight) != 0 )
					bx += qMax(0.0, avail - totalTableW);
				return bx;
			};

			blk.startColumnRect = rowColRect[0];
			blk.firstLineY = rowY[0];
			blk.firstLineH = tbl.rowHeights[0];
			for( RichTableCell &cell : tbl.cells ) {
				if( cell.row < 0 || cell.row >= nRows || cell.col < 0 || cell.col >= nCols )
					continue;
				const QRectF &rRect = rowColRect[cell.row];
				const qreal baseX = calcTableBaseX(rRect);
				const qreal cx = baseX + colX[cell.col];
				const qreal cy = rowY[cell.row];
				qreal cw = 0.0;
				for( int c = cell.col; c < qMin(nCols, cell.col + cell.colSpan); ++c )
					cw += tbl.colWidths[c];
				qreal ch = 0.0;
				for( int r = cell.row; r < qMin(nRows, cell.row + cell.rowSpan); ++r )
					ch += tbl.rowHeights[r];
				cell.cellRect = QRectF(cx, cy, cw, ch);
				const qreal textH = cell.layout ? cell.layout->boundingRect().height() : emptyLineH;
				const qreal ty = cy + qMax(pad, (ch - textH) * 0.5);
				cell.textPos = QPointF(cx + pad, ty);
				if( cell.layout && !cell.inlineObjects.empty() ) {
					for( RichInlineObject &obj : cell.inlineObjects ) {
						obj.drawRect = QRectF();
						if( obj.image.isNull() || obj.logicalWidth <= 0.0 || obj.logicalHeight <= 0.0 )
							continue;
						const QTextLine ln = cell.layout->lineForTextPosition(obj.charIndex);
						if( !ln.isValid() )
							continue;
						const qreal ox = cell.textPos.x() + ln.cursorToX(obj.charIndex);
						const qreal oy = cell.textPos.y() + ln.position().y() + (ln.height() - obj.logicalHeight) * 0.5;
						obj.drawRect = QRectF(ox, oy, obj.logicalWidth, obj.logicalHeight);
					}
				}
				blk.minY = qMin(blk.minY, cy);
				blk.maxY = qMax(blk.maxY, cy + ch);
				maxRight = qMax(maxRight, cx + cw);
			}
			tbl.tableRect = QRectF(calcTableBaseX(rowColRect[0]), rowY[0], totalTableW,
			                       (blk.maxY > blk.minY) ? (blk.maxY - blk.minY) : totalTableH);
			if( blk.maxY > blk.minY )
				maxBottom = qMax(maxBottom, blk.maxY);
			else
				blk.minY = blk.maxY = curY;
			curY += blk.blockStyle.bottomMargin;

			if( m_pageColumnsEnabled ) {
				if( isSpanAll ) {
					sectionTopY = curY;
					sectionMaxY = curY;
					curColIdx = 0;
					hasColumnContentInSection = false;
				} else {
					hasColumnContentInSection = true;
					sectionMaxY = qMax(sectionMaxY, curY);
				}
			}
			return;
		}

		const bool wantUniformJustify = ((blk.blockStyle.alignment & Qt::AlignJustify) != 0);
		blk.layout = std::make_unique<QTextLayout>(blk.displayText, blkFont);
		blk.lineLayouts.clear();
		blk.lineLayoutStarts.clear();
		blk.lineHyphens.clear();
		blk.bgRects.clear();
		const bool hasBgBox = blk.blockStyle.bgColor.isValid()
			|| blk.blockStyle.borderColor.isValid()
			|| blk.blockStyle.leftBarWidth > 0.0;
		if( hasBgBox && blk.blockStyle.padTop > 0.0 )
			curY += blk.blockStyle.padTop;
		QTextOption opt;
		opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
		opt.setAlignment(wantUniformJustify ? Qt::AlignLeft : blk.blockStyle.alignment);
		blk.layout->setTextOption(opt);

		QList<QTextLayout::FormatRange> spanFormats;
		if( !blk.spans.empty() ) {
			spanFormats.reserve(static_cast<qsizetype>(blk.spans.size()));
			for( const RichInlineSpan &sp : blk.spans ) {
				if( sp.length <= 0 )
					continue;
				QTextLayout::FormatRange fr;
				fr.start = sp.start;
				fr.length = sp.length;
				fr.format = toTextCharFormat(sp.style, blkFont, isDark);
				spanFormats.append(fr);
			}
		}
		QVector<qreal> baseSpacing;
		bool hasJaEnSpacing = !blk.baseCharStyle.monospace
			&& computeJaEnQuarterSpacing(blk.displayText, blk.spans, blk.inlineObjects, blkFont, baseSpacing, m_jaEnSpacingDiv, m_lineEndHalfWidth, &m_jaEnFontCache);
		if( computeRubyExtraSpacing(blk.displayText, blk.spans, blk.rubySpans, blkFont, blk.baseCharStyle.foreground, isDark, baseSpacing) )
			hasJaEnSpacing = true;
		QList<QTextLayout::FormatRange> initFormats;
		if( !spanFormats.isEmpty() || hasJaEnSpacing ) {
			initFormats = spanFormats;
			if( hasJaEnSpacing )
				appendSpacingFormatRanges(baseSpacing, initFormats);
			blk.layout->setFormats(initFormats);
		}

		bool recordedStartRect = false;

		qreal leftM = blk.blockStyle.leftMargin;
		if( blk.blockStyle.listMarker == RichListMarker::Ordered && !blk.blockStyle.listMarkerText.isEmpty() ) {
			const qreal numW = QFontMetricsF(blkFont).horizontalAdvance(blk.blockStyle.listMarkerText) + 10.0;
			leftM = qMax(leftM, blk.blockStyle.listIndent * 20.0 + numW);
		}
		qreal rightM = blk.blockStyle.rightMargin;
		if( blk.blockStyle.widthRatio > 0.0 && blk.blockStyle.widthRatio < 1.0 ) {
			const qreal sidePad = curRect.width() * (1.0 - blk.blockStyle.widthRatio) * 0.5;
			leftM += sidePad;
			rightM += sidePad;
		}
		blk.effectiveLeftMargin = leftM;
		auto effWidth = [&]() -> qreal {
			return qMax(10.0, curRect.width() - leftM - rightM);
		};

		QVector<JustifyLineSnapshot> justifySnapshots;
		int lastBgPageIdx = -1;
		int lastBgColIdx = -1;
		int lastBgRectIdx = -1;
		auto recordBgSegment = [&](const QRectF &colR, qreal lineTop, qreal lineBot) {
			if( !hasBgBox )
				return;
			qreal segTop = lineTop - blk.blockStyle.padTop;
			qreal segBot = lineBot + blk.blockStyle.padBottom;
			if( m_pageColumnsEnabled ) {
				const qreal pTop = pageContentTop(curPageIdx);
				const qreal pBot = pageContentBottom(curPageIdx);
				segTop = qMax(segTop, pTop);
				segBot = qMin(segBot, pBot);
			} else if( colR.height() > 0.0 ) {
				segTop = qMax(segTop, colR.top());
				segBot = qMin(segBot, colR.bottom());
			}
			const bool sameContainer = !blk.bgRects.isEmpty()
				&& lastBgPageIdx == curPageIdx
				&& lastBgColIdx == curColIdx
				&& lastBgRectIdx == rectIdx
				&& qAbs(blk.bgRects.back().left() - colR.left()) < 1.0
				&& qAbs(blk.bgRects.back().width() - colR.width()) < 1.0
				&& lineTop >= blk.bgRects.back().top() - 1.0;
			if( sameContainer ) {
				blk.bgRects.back().setBottom(qMax(blk.bgRects.back().bottom(), segBot));
			} else {
				blk.bgRects.append(QRectF(colR.left(), segTop, colR.width(), qMax(1.0, segBot - segTop)));
				lastBgPageIdx = curPageIdx;
				lastBgColIdx = curColIdx;
				lastBgRectIdx = rectIdx;
			}
			blk.minY = qMin(blk.minY, segTop);
			blk.maxY = qMax(blk.maxY, segBot);
		};
		blk.layout->beginLayout();
		if( blk.displayText.isEmpty() ) {
			if( advanceRectIfNeeded(emptyLineH + (hasBgBox ? blk.blockStyle.padBottom : 0.0)) ) {
				if( hasBgBox && blk.blockStyle.padTop > 0.0 )
					curY += blk.blockStyle.padTop;
			}
			blk.startColumnRect = curRect;
			QTextLine line = blk.layout->createLine();
			if( line.isValid() ) {
				line.setLineWidth(effWidth());
				line.setPosition(QPointF(curRect.left() + leftM, curY));
				const qreal lh = qMax(emptyLineH, line.height());
				blk.minY = curY;
				blk.maxY = curY + lh;
				blk.firstLineY = curY;
				blk.firstLineH = lh;
				recordBgSegment(curRect, curY, curY + lh);
				curY += lh;
			} else {
				blk.minY = curY;
				blk.maxY = curY + emptyLineH;
				blk.firstLineY = curY;
				blk.firstLineH = emptyLineH;
				recordBgSegment(curRect, curY, curY + emptyLineH);
				curY += emptyLineH;
			}
		} else {
			const bool allowHangingPunct = (blk.blockStyle.headingLevel == 0 && !blk.baseCharStyle.monospace);
			const int textLen = static_cast<int>(blk.displayText.size());
			auto resolveCharStyleAt = [&](int charIdx, QFont &outF, QColor &outFg, QColor &outBg) {
				outF = blkFont;
				outFg = blk.baseCharStyle.foreground;
				outBg = QColor();
				for( const RichInlineSpan &sp : blk.spans ) {
					if( charIdx >= sp.start && charIdx < sp.start + sp.length ) {
						const QTextCharFormat cf = toTextCharFormat(sp.style, blkFont, isDark);
						if( sp.style.monospace )
							outF = resolveMonospaceFont(sp.style.fontPointSize > 0.0 ? sp.style.fontPointSize : blkFont.pointSizeF());
						else {
							if( !sp.style.fontFamily.isEmpty() ) outF.setFamily(sp.style.fontFamily);
							if( sp.style.fontPointSize > 0.0 ) outF.setPointSizeF(sp.style.fontPointSize);
						}
						if( sp.style.bold ) outF.setBold(true);
						if( sp.style.italic ) outF.setItalic(true);
						if( cf.foreground().style() != Qt::NoBrush )
							outFg = cf.foreground().color();
						if( cf.background().style() != Qt::NoBrush )
							outBg = cf.background().color();
					}
				}
			};
			const int effLineSpacingPct = (blk.blockStyle.lineSpacingPercentOverride >= 0) ? blk.blockStyle.lineSpacingPercentOverride : m_lineSpacingPercent;
			qreal prevLineGap = (effLineSpacingPct > 0 && !hasBgBox && curY > curRect.top() + 0.5)
				? (emptyLineH * effLineSpacingPct / 100.0) : 0.0;
			QVector<KnuthPlassLineSpec> kpLines;
			int kpIdx = 0;
			const qreal kpInitLineW = effWidth();
			if( m_knuthPlassEnabled && wantUniformJustify && allowHangingPunct ) {
				kpLines = computeKnuthPlassBreaks(
					blk.displayText, blkFont, initFormats, blk.inlineObjects, blk.rubySpans,
					kpInitLineW, m_hangingPunctuation, m_lineEndHalfWidth);
			}
			for( ;; ) {
				QTextLine line = blk.layout->createLine();
				if( !line.isValid() )
					break;
				qreal lineW = effWidth();
				if( !kpLines.isEmpty() && qAbs(lineW - kpInitLineW) > 0.5 )
					kpLines.clear();

				bool usedKp = false;
				int hungChars = 0;
				bool kpHasHyphen = false;
				qreal kpHyphenW = 0.0;
				QFont kpHyphenFont = blkFont;
				QColor kpHyphenCol = blk.baseCharStyle.foreground;
				QColor kpHyphenBg;
				if( kpIdx < kpLines.size() && line.textStart() == kpLines[kpIdx].start ) {
					const KnuthPlassLineSpec &kp = kpLines[kpIdx];
					if( setExactLineLength(line, kp.length, textLen, blk.layout.get()) ) {
						const qreal natW = line.naturalTextWidth();
						if( kp.hasHyphen && line.textLength() > 0 ) {
							resolveCharStyleAt(line.textStart() + line.textLength() - 1, kpHyphenFont, kpHyphenCol, kpHyphenBg);
							kpHyphenW = QFontMetricsF(kpHyphenFont).horizontalAdvance(QChar('-'));
						}
						const bool fitsWidth = (kp.hungChars > 0) || (natW + kpHyphenW <= lineW + 1.0)
							|| (!kp.hasHyphen && m_lineEndHalfWidth && natW <= lineW + QFontMetricsF(blkFont).horizontalAdvance(QChar(0x3000)) * 0.6 + 1.0);
						if( fitsWidth ) {
							usedKp = true;
							hungChars = kp.hungChars;
							kpHasHyphen = kp.hasHyphen;
						}
					}
					if( !usedKp )
						kpLines.clear();
				}
				if( !usedKp ) {
					line.setLineWidth(lineW);
					preventRubyLineSplit(line, blk.rubySpans, textLen);
				}

				const qreal preRubyNeed = rubyExtraTopForLine(line.textStart(), line.textStart() + line.textLength(), blk.rubySpans, blk.spans, blkFont, blk.baseCharStyle.foreground, isDark);
				const qreal preRubyTop = qMax(0.0, preRubyNeed - prevLineGap);
				const qreal preLineGap = (m_lineSpacingPercent > 0) ? (line.height() * m_lineSpacingPercent / 100.0) : 0.0;
				if( advanceRectIfNeeded(line.height() + preRubyTop + preLineGap + (hasBgBox ? blk.blockStyle.padBottom : 0.0)) ) {
					prevLineGap = 0.0;
					if( hasBgBox && blk.blockStyle.padTop > 0.0 )
						curY += blk.blockStyle.padTop;
					lineW = effWidth();
					if( !usedKp || qAbs(lineW - kpInitLineW) > 0.5 ) {
						usedKp = false;
						hungChars = 0;
						kpHasHyphen = false;
						kpHyphenW = 0.0;
						kpLines.clear();
						line.setLineWidth(lineW);
						preventRubyLineSplit(line, blk.rubySpans, textLen);
					}
				}

				qreal bodyNatW = line.naturalTextWidth();
				bool hasHyphen = false;
				qreal hyphenW = 0.0;
				QFont hyphenFont = blkFont;
				QColor hyphenColor = blk.baseCharStyle.foreground;
				QColor hyphenBg;

				if( usedKp ) {
					if( kpHasHyphen ) {
						hasHyphen = true;
						hyphenW = kpHyphenW;
						hyphenFont = kpHyphenFont;
						hyphenColor = kpHyphenCol;
						hyphenBg = kpHyphenBg;
						bodyNatW += kpHyphenW;
					} else if( hungChars > 0 && line.textLength() > hungChars ) {
						bodyNatW = line.cursorToX(line.textStart() + line.textLength() - hungChars);
					} else {
						const int le = line.textStart() + line.textLength();
						if( m_lineEndHalfWidth && le > line.textStart() && le < textLen ) {
							const QChar lastCh = blk.displayText[le - 1];
							if( isFullwidthClosingBracket(lastCh) || isHangingPunctuation(lastCh) ) {
								QFont cf; QColor fg, bg;
								resolveCharStyleAt(le - 1, cf, fg, bg);
								bodyNatW = qMax(0.0, bodyNatW - QFontMetricsF(cf).horizontalAdvance(lastCh) * 0.5);
							}
						}
					}
					++kpIdx;
				}

				if( !usedKp && allowHangingPunct && !isMultiCharRubyStartAt(line.textStart() + line.textLength(), blk.rubySpans) ) {
					const int origLen = line.textLength();
					const int nextIdx = line.textStart() + origLen;
					auto closingHalfWidth = [&](int charIdx) -> qreal {
						QFont cf;
						QColor fg, bg;
						resolveCharStyleAt(charIdx, cf, fg, bg);
						return QFontMetricsF(cf).horizontalAdvance(blk.displayText[charIdx]) * 0.5;
					};
					auto isLineEndHalfWidthChar = [](QChar c) -> bool {
						return isFullwidthClosingBracket(c) || isHangingPunctuation(c);
					};
					if( origLen > 0 && nextIdx < textLen && blk.displayText[nextIdx - 1] != QChar::LineSeparator ) {
						//	1) 句読点ぶら下げ（、。，．）
						if( m_hangingPunctuation && isHangingPunctuation(blk.displayText[nextIdx]) ) {
							if( setExactLineLength(line, origLen + 1, textLen) ) {
								hungChars = 1;
							} else {
								line.setLineWidth(lineW);
							}
						} else if( m_hangingPunctuation && nextIdx + 1 < textLen
							&& !blk.displayText[nextIdx].isHighSurrogate()
							&& blk.displayText[nextIdx] != QChar::LineSeparator
							&& isHangingPunctuation(blk.displayText[nextIdx + 1]) )
						{
							//	直前文字（閉じ括弧含む）と句読点の間は UAX#14 禁則で setNumColumns(origLen+1) が失敗するため、
							//	先に origLen+2（句読点込み）をセットしてから cursorToX で句読点手前の幅を計測する
							//	※連続約物半角詰めが有効な場合は閉じ括弧が既に半角送りになっているため二重引きしない
							if( setExactLineLength(line, origLen + 2, textLen) ) {
								const qreal withPrevW = line.cursorToX(line.textStart() + origLen + 1);
								if( withPrevW <= lineW + 0.5 ) {
									bodyNatW = withPrevW;
									hungChars = 1;
								} else {
									line.setLineWidth(lineW);
								}
							} else {
								line.setLineWidth(lineW);
							}
						} else if( m_hangingPunctuation && nextIdx + 2 < textLen
							&& !blk.displayText[nextIdx].isHighSurrogate()
							&& blk.displayText[nextIdx] != QChar::LineSeparator
							&& isFullwidthClosingBracket(blk.displayText[nextIdx + 1])
							&& isHangingPunctuation(blk.displayText[nextIdx + 2]) )
						{
							//	UAX#14 禁則で「直前文字＋閉じ括弧＋句読点（例: 元）。）」の 3 文字がまとめて次行送りされた場合
							if( setExactLineLength(line, origLen + 3, textLen) ) {
								const qreal withCloseW = line.cursorToX(line.textStart() + origLen + 2);
								if( withCloseW <= lineW + 0.5 ) {
									bodyNatW = withCloseW;
									hungChars = 1;
								} else {
									line.setLineWidth(lineW);
								}
							} else {
								line.setLineWidth(lineW);
							}
						} else if( m_lineEndHalfWidth && isLineEndHalfWidthChar(blk.displayText[nextIdx]) ) {
							//	2) 行末約物半角：全角閉じ括弧（】」』）等）および全角句読点（、。，．）の二分（半分はみ出し）
							const qreal halfW = closingHalfWidth(nextIdx);
							if( setExactLineLength(line, origLen + 1, textLen) ) {
								const qreal withCloseW = line.naturalTextWidth();
								if( withCloseW <= lineW + halfW + 0.5 ) {
									bodyNatW = qMax(0.0, withCloseW - halfW);
								} else {
									line.setLineWidth(lineW);
								}
							} else {
								line.setLineWidth(lineW);
							}
						} else if( m_lineEndHalfWidth && nextIdx + 1 < textLen
							&& !blk.displayText[nextIdx].isHighSurrogate()
							&& blk.displayText[nextIdx] != QChar::LineSeparator
							&& isLineEndHalfWidthChar(blk.displayText[nextIdx + 1]) )
						{
							//	禁則で直前文字＋行末約物がセットで次行送りされた場合も、半分はみ出しで収まるなら引き戻す
							const qreal halfW = closingHalfWidth(nextIdx + 1);
							if( setExactLineLength(line, origLen + 2, textLen) ) {
								const qreal with2W = line.naturalTextWidth();
								if( with2W <= lineW + halfW + 0.5 ) {
									bodyNatW = qMax(0.0, with2W - halfW);
								} else {
									line.setLineWidth(lineW);
								}
							} else {
								line.setLineWidth(lineW);
							}
						} else if( isIdentChar(blk.displayText[nextIdx]) ) {
							//	3) CamelCase（大文字手前＋'-'）および snake_case（'_' 直後、ハイフンなし）の自動分割
							int wordEnd = nextIdx;
							while( wordEnd < textLen && isIdentChar(blk.displayText[wordEnd]) )
								++wordEnd;
							const QVector<WordSplitCandidate> cands = findIdentifierSplitCandidates(blk.displayText, nextIdx, wordEnd);
							if( !cands.isEmpty() ) {
								bool splitApplied = false;
								for( int ci = static_cast<int>(cands.size()) - 1; ci >= 0; --ci ) {
									const WordSplitCandidate &cand = cands[ci];
									QFont wf;
									QColor wfg, wbg;
									resolveCharStyleAt(nextIdx + cand.offset - 1, wf, wfg, wbg);
									const qreal hw = cand.addHyphen ? QFontMetricsF(wf).horizontalAdvance(QChar('-')) : 0.0;
									if( setExactLineLength(line, origLen + cand.offset) ) {
										const qreal candW = line.naturalTextWidth();
										if( candW + hw <= lineW + 0.5 ) {
											bodyNatW = candW + hw;
											hasHyphen = cand.addHyphen;
											hyphenW = hw;
											hyphenFont = wf;
											hyphenColor = wfg;
											hyphenBg = wbg;
											splitApplied = true;
											break;
										}
									}
								}
								if( !splitApplied )
									line.setLineWidth(lineW);
							}
						}
						//	既に折り返し行末に全角閉じ括弧・全角句読点が置かれている場合も、右半分のアキをはみ出し扱いにしてインク右端を揃える
						if( m_lineEndHalfWidth && line.textLength() == origLen && isLineEndHalfWidthChar(blk.displayText[nextIdx - 1]) ) {
							const qreal halfW = closingHalfWidth(nextIdx - 1);
							bodyNatW = qMax(0.0, bodyNatW - halfW);
						}
					}
				}

				if( !recordedStartRect ) {
					blk.startColumnRect = curRect;
					blk.firstLineY = curY;
					blk.firstLineH = line.height();
					recordedStartRect = true;
				}
				const QPointF linePos(curRect.left() + leftM, curY);
				line.setPosition(linePos);
				if( wantUniformJustify || hasHyphen ) {
					justifySnapshots.append({
						line.textStart(), line.textLength(), linePos, lineW, bodyNatW,
						line.ascent(), line.height(), hungChars,
						hasHyphen, hyphenW, hyphenFont, hyphenColor, hyphenBg
					});
				}
				const qreal lh = line.height();
				const qreal rubyNeed = rubyExtraTopForLine(line.textStart(), line.textStart() + line.textLength(), blk.rubySpans, blk.spans, blkFont, blk.baseCharStyle.foreground, isDark);
				qreal extraTop = qMax(0.0, rubyNeed - prevLineGap);
				qreal extraBot = 0.0;
				if( !blk.inlineObjects.empty() ) {
					const int ls = line.textStart();
					const int le = ls + line.textLength();
					for( const RichInlineObject &obj : blk.inlineObjects ) {
						if( obj.charIndex >= ls && obj.charIndex < le && obj.logicalHeight > lh ) {
							const qreal halfExtra = (obj.logicalHeight - lh) * 0.5 + 1.0;
							extraTop = qMax(extraTop, halfExtra);
							extraBot = qMax(extraBot, halfExtra);
						}
					}
				}
				const qreal lineGap = (effLineSpacingPct > 0) ? (lh * effLineSpacingPct / 100.0) : 0.0;
				extraBot += lineGap;
				if( extraTop > 0.0 ) {
					curY += extraTop;
					line.setPosition(QPointF(curRect.left() + leftM, curY));
				}
				const QPointF finalLinePos(curRect.left() + leftM, curY);
				if( !justifySnapshots.isEmpty() && justifySnapshots.back().start == line.textStart() )
					justifySnapshots.back().pos = finalLinePos;
				blk.minY = qMin(blk.minY, curY - extraTop);
				blk.maxY = qMax(blk.maxY, curY + lh + extraBot);
				recordBgSegment(curRect, curY - extraTop, curY + lh + extraBot);
				maxRight = qMax(maxRight, curRect.left() + leftM + qMin(lineW, bodyNatW));
				curY += lh + extraBot;
				prevLineGap = lineGap;
				if( m_pageColumnsEnabled && !isSpanAll && hasVisibleContent ) {
					hasColumnContentInSection = true;
					sectionMaxY = qMax(sectionMaxY, curY);
				}
			}
		}
		blk.layout->endLayout();
		if( wantUniformJustify && justifySnapshots.size() > 1 ) {
			buildUniformJustifiedLineLayouts(blk, blkFont, spanFormats, baseSpacing, justifySnapshots);
		} else if( !justifySnapshots.isEmpty() ) {
			for( const JustifyLineSnapshot &sn : justifySnapshots ) {
				if( !sn.hasHyphen )
					continue;
				const qreal textEndX = sn.pos.x() + (sn.naturalWidth - sn.hyphenWidth);
				RichBlock::LineHyphen lh;
				lh.baselinePos = QPointF(textEndX, sn.pos.y() + sn.ascent);
				lh.bgRect = QRectF(textEndX, sn.pos.y(), sn.hyphenWidth + 1.0, sn.height);
				lh.font = sn.hyphenFont;
				lh.color = sn.hyphenColor;
				lh.bgColor = sn.hyphenBgColor;
				blk.lineHyphens.append(lh);
			}
		}

		//	インラインオブジェクト（インライン数式等）の描画矩形を確定
		if( !blk.inlineObjects.empty() ) {
			for( RichInlineObject &obj : blk.inlineObjects ) {
				obj.drawRect = QRectF();
				if( obj.image.isNull() || obj.logicalWidth <= 0.0 || obj.logicalHeight <= 0.0 )
					continue;
				if( !blk.lineLayouts.empty() && blk.lineLayouts.size() == static_cast<size_t>(justifySnapshots.size()) ) {
					for( size_t li = 0; li < blk.lineLayouts.size(); ++li ) {
						const JustifyLineSnapshot &sn = justifySnapshots[static_cast<qsizetype>(li)];
						if( obj.charIndex >= sn.start && obj.charIndex < sn.start + sn.length && blk.lineLayouts[li] && blk.lineLayouts[li]->lineCount() > 0 ) {
							const QTextLine ln = blk.lineLayouts[li]->lineAt(0);
							const int localIdx = obj.charIndex - sn.start;
							const qreal ox = ln.cursorToX(localIdx);
							const qreal oy = ln.position().y() + (ln.height() - obj.logicalHeight) * 0.5;
							obj.drawRect = QRectF(ox, oy, obj.logicalWidth, obj.logicalHeight);
							break;
						}
					}
				} else if( blk.layout ) {
					const QTextLine ln = blk.layout->lineForTextPosition(obj.charIndex);
					if( ln.isValid() ) {
						const qreal ox = ln.cursorToX(obj.charIndex);
						const qreal oy = ln.position().y() + (ln.height() - obj.logicalHeight) * 0.5;
						obj.drawRect = QRectF(ox, oy, obj.logicalWidth, obj.logicalHeight);
					}
				}
			}
		}

		finalizeBlockRubyRects(blk, blkFont, isDark, &justifySnapshots);

		if( blk.blockStyle.listMarker == RichListMarker::CheckboxUnchecked
			|| blk.blockStyle.listMarker == RichListMarker::CheckboxChecked )
		{
			const qreal boxSz = qBound(10.0, blk.firstLineH * 0.65, 16.0);
			const qreal bx = blk.startColumnRect.left() + leftM - boxSz - 6.0;
			const qreal by = blk.firstLineY + (blk.firstLineH - boxSz) * 0.5;
			blk.markerRect = QRectF(bx, by, boxSz, boxSz);
		}

		if( blk.maxY > blk.minY )
			maxBottom = qMax(maxBottom, blk.maxY);
		else
			blk.minY = blk.maxY = curY;
		if( hasBgBox && blk.blockStyle.padBottom > 0.0 )
			curY += blk.blockStyle.padBottom;
		curY += blk.blockStyle.bottomMargin;

		if( m_pageColumnsEnabled ) {
			if( isSpanAll ) {
				sectionTopY = curY;
				sectionMaxY = curY;
				curColIdx = 0;
				hasColumnContentInSection = false;
				prevWasSpanAll = true;
			} else if( hasVisibleContent ) {
				hasColumnContentInSection = true;
				sectionMaxY = qMax(sectionMaxY, curY);
			}
		}
}

void RichTextEdit::balanceCurrentMultiColumnSection(int lastIncludedBlkIdx, const QFont &baseFont, qreal bodyLineSpacing, bool isDark,
                                                    qreal pageContentW, qreal pageContentH, qreal pageColW)
{
	if( !m_pageColumnsEnabled || m_blocks.empty() || m_pageRects.isEmpty()
		|| m_layoutState.balancePageIdx >= 0
		|| m_layoutState.activeColumnCount <= 1
		|| !m_layoutState.hasColumnContentInSection
		|| lastIncludedBlkIdx < 0 || lastIncludedBlkIdx >= static_cast<int>(m_blocks.size()) )
	{
		return;
	}
	const int lastPg = m_layoutState.curPageIdx;
	const int cols = m_layoutState.activeColumnCount;
	const qreal secTopY = m_layoutState.sectionTopY;
	if( lastPg < 0 || lastPg >= m_pageRects.size() )
		return;
	const qreal pageTop = m_pageRects[lastPg].top() + m_pageMargins.top();
	const qreal rawBot = m_pageRects[lastPg].bottom() - m_pageMargins.bottom();
	qreal fnRes = 0.0;
	for( auto it = m_layoutState.pageFnReserve.constBegin(); it != m_layoutState.pageFnReserve.constEnd(); ++it ) {
		if( it.key().first == lastPg )
			fnRes = qMax(fnRes, it.value());
	}
	const qreal naturalPageBot = qMax(pageTop + 40.0, rawBot - fnRes);
	const bool hasRoomToBalance = (m_layoutState.curColIdx < cols - 1)
		|| (m_layoutState.curY < m_layoutState.sectionMaxY - bodyLineSpacing * 1.5);
	if( !hasRoomToBalance || m_layoutState.sectionMaxY <= secTopY + bodyLineSpacing * 1.5 )
		return;

	const qreal activeColW = qMax(20.0, (pageContentW - m_columnGap * (cols - 1)) / cols);
	int secStartIdx = -1;
	bool hasManualBreak = false;
	for( int i = lastIncludedBlkIdx; i >= 0; --i ) {
		const RichBlock &b = m_blocks[static_cast<size_t>(i)];
		if( !b.hasStartCheckpoint ) {
			secStartIdx = -1;
			break;
		}
		if( b.startColumnRect.width() > activeColW + 4.0 )
			break;
		if( b.blockStyle.horizontalRule ) {
			hasManualBreak = true;
			break;
		}
		const RichLayoutCheckpoint &cp = b.startCheckpoint;
		if( cp.pageIdx < lastPg )
			break;
		secStartIdx = i;
		if( !cp.hasColumnContentInSection && cp.colIdx == 0 )
			break;
		if( cp.activeColumnCount != cols )
			break;
	}
	if( hasManualBreak || secStartIdx < 0 )
		return;

	const RichLayoutCheckpoint startCp = m_blocks[static_cast<size_t>(secStartIdx)].startCheckpoint;
	auto runBalanceTrial = [&](qreal limitBotY) -> bool {
		restoreLayoutCheckpoint(startCp, secStartIdx);
		m_layoutState.balancePageIdx = lastPg;
		m_layoutState.balancePageBotY = limitBotY;
		for( int bi = secStartIdx; bi <= lastIncludedBlkIdx; ++bi ) {
			layoutOneBlock(static_cast<size_t>(bi), baseFont, bodyLineSpacing, isDark, pageContentW, pageContentH, pageColW);
			m_layoutState.nextIndex = bi + 1;
			if( m_layoutState.curPageIdx > lastPg )
				return false;
		}
		return (m_layoutState.curPageIdx <= lastPg);
	};

	qreal lo = secTopY + bodyLineSpacing;
	qreal hi = qMin(naturalPageBot, m_layoutState.sectionMaxY);
	if( hi <= lo + bodyLineSpacing * 0.5 )
		return;
	qreal bestBot = naturalPageBot;
	bool foundBetter = false;
	bool lastTrialWasBest = false;
	for( int iter = 0; iter < 8; ++iter ) {
		const qreal mid = (lo + hi) * 0.5;
		if( runBalanceTrial(mid) ) {
			bestBot = mid;
			foundBetter = true;
			lastTrialWasBest = true;
			hi = mid;
		} else {
			lastTrialWasBest = false;
			lo = mid;
		}
		if( hi - lo < qMax(2.0, bodyLineSpacing * 0.25) )
			break;
	}
	if( !lastTrialWasBest )
		runBalanceTrial(foundBetter ? bestBot : naturalPageBot);
	m_layoutState.balancePageIdx = -1;
	m_layoutState.balancePageBotY = 0.0;
}

void RichTextEdit::stepLayoutBlocks(qreal targetLogicalY, int targetBlockIndex, int maxDurationMs)
{
	if( !m_layoutState.initialized )
		resetLayoutState();
	const int total = static_cast<int>(m_blocks.size());
	if( m_layoutState.nextIndex >= total )
		return;

	const QFont baseFont = font();
	const qreal bodyLineSpacing = qMax(1.0, QFontMetricsF(baseFont).lineSpacing());
	const bool isDark = palette().color(QPalette::Base).lightness() < 128;
	const qreal pageContentW = qMax(40.0, m_pageSize.width() - m_pageMargins.left() - m_pageMargins.right());
	const qreal pageContentH = qMax(40.0, m_pageSize.height() - m_pageMargins.top() - m_pageMargins.bottom());
	const qreal pageColW = qMax(20.0, (pageContentW - m_columnGap * (m_columnCount - 1)) / m_columnCount);

	QElapsedTimer timer;
	if( maxDurationMs > 0 )
		timer.start();

	int processed = 0;
	while( m_layoutState.nextIndex < total ) {
		layoutOneBlock(static_cast<size_t>(m_layoutState.nextIndex), baseFont, bodyLineSpacing, isDark,
		               pageContentW, pageContentH, pageColW);
		++m_layoutState.nextIndex;
		++processed;

		if( maxDurationMs > 0 ) {
			if( (processed & 7) == 0 && timer.elapsed() >= maxDurationMs )
				break;
		} else if( targetLogicalY >= 0.0 || targetBlockIndex >= 0 ) {
			const bool reachedBlock = (targetBlockIndex < 0) || (m_layoutState.nextIndex > targetBlockIndex);
			bool reachedY = (targetLogicalY < 0.0);
			if( !reachedY ) {
				if( m_pageColumnsEnabled && (m_columnCount > 1 || m_layoutState.activeColumnCount > 1) ) {
					//	多段組では対象Yを含むページの全段が埋まって次ページへ移るまで進める
					const int pg = qBound(0, m_layoutState.curPageIdx, static_cast<int>(m_pageRects.size()) - 1);
					reachedY = (m_pageRects[pg].top() > targetLogicalY);
				} else {
					reachedY = (m_layoutState.maxBottom >= targetLogicalY);
				}
			}
			if( reachedBlock && reachedY )
				break;
		}
	}
}

void RichTextEdit::updateEstimatedContentHeight()
{
	const int total = static_cast<int>(m_blocks.size());
	const int done = qBound(0, m_layoutState.nextIndex, total);
	const int remain = total - done;

	qreal maxRight = m_layoutState.maxRight;
	qreal maxBottom = m_layoutState.maxBottom;

	if( m_pageColumnsEnabled ) {
		for( const QRectF &pr : m_pageRects ) {
			maxRight = qMax(maxRight, pr.right());
			maxBottom = qMax(maxBottom, pr.bottom());
		}
		if( remain > 0 ) {
			const qreal blksPerPage = (done > 0 && !m_pageRects.isEmpty())
				? qMax(4.0, static_cast<qreal>(done) / static_cast<qreal>(m_pageRects.size()))
				: 32.0;
			const qreal estRemainPages = std::ceil(static_cast<qreal>(remain) / blksPerPage);
			maxBottom += estRemainPages * (m_pageSize.height() + m_pageGap);
		}
		m_contentWidth = maxRight + m_pageGap;
		m_contentHeight = maxBottom + m_pageGap;
	} else {
		for( const QRectF &r : m_layoutState.activeRects ) {
			maxRight = qMax(maxRight, r.right());
			if( r.height() > 0.0 )
				maxBottom = qMax(maxBottom, r.bottom());
		}
		if( remain > 0 ) {
			const qreal lineH = qMax(14.0, QFontMetricsF(font()).lineSpacing() + 2.0);
			const qreal avgH = (done > 0)
				? qMax(lineH * 0.5, (maxBottom - m_margin) / static_cast<qreal>(done))
				: lineH;
			maxBottom += static_cast<qreal>(remain) * avgH;
		}
		m_contentWidth = maxRight + m_margin;
		m_contentHeight = maxBottom + m_margin;
	}
	updateScrollBars();
}

void RichTextEdit::finalizeLayout()
{
	if( m_layoutState.finalized )
		return;

	const qreal scale = zoomScale();
	const qreal vpW = viewport() ? static_cast<qreal>(viewport()->width()) : 600.0;
	const bool isDark = palette().color(QPalette::Base).lightness() < 128;
	const qreal pageContentW = qMax(40.0, m_pageSize.width() - m_pageMargins.left() - m_pageMargins.right());
	const qreal pageContentH = qMax(40.0, m_pageSize.height() - m_pageMargins.top() - m_pageMargins.bottom());
	const qreal pageColW = qMax(20.0, (pageContentW - m_columnGap * (m_columnCount - 1)) / m_columnCount);
	const QFont baseFont = font();
	const qreal bodyLineSpacing = qMax(1.0, QFontMetricsF(baseFont).lineSpacing());

	auto flushCurrentGuideSpan = [&]() {
		if( !m_pageColumnsEnabled || m_layoutState.activeColumnCount <= 1 || !m_layoutState.hasColumnContentInSection || m_pageRects.isEmpty() )
			return;
		const int pg = qBound(0, m_layoutState.curPageIdx, static_cast<int>(m_pageRects.size()) - 1);
		const qreal rawBot = m_pageRects[pg].bottom() - m_pageMargins.bottom();
		const qreal pageTop = m_pageRects[pg].top() + m_pageMargins.top();
		const qreal clampedTop = qMax(pageTop, m_layoutState.sectionTopY);
		const qreal clampedBot = qMin(rawBot, m_layoutState.sectionMaxY);
		if( clampedBot > clampedTop + 4.0 )
			m_pageGuideSpans.append({pg, clampedTop, clampedBot, m_layoutState.activeColumnCount});
	};

	QMap<int, const RichBlock *> fnByNum;
	for( const RichFootnoteEntry &fe : m_footnotes )
		fnByNum.insert(fe.number, &fe.block);

	QMap<QPair<int, int>, QVector<int>> finalPerColNums;
	QMap<QPair<int, int>, QPair<qreal, qreal>> finalPerColGeom;
	if( m_pageColumnsEnabled && !m_footnotes.empty() && !m_layoutState.inFootnotePass ) {
		m_layoutState.inFootnotePass = true;
		QMap<QPair<int, int>, qreal> pageFnReserve = m_layoutState.pageFnReserve;
		for( int pass = 0; pass < 6; ++pass ) {
			if( pass > 0 ) {
				resetLayoutState(pageFnReserve);
				m_layoutState.inFootnotePass = true;
				for( size_t bi = 0; bi < m_blocks.size(); ++bi ) {
					layoutOneBlock(bi, baseFont, bodyLineSpacing, isDark, pageContentW, pageContentH, pageColW);
					m_layoutState.nextIndex = static_cast<int>(bi) + 1;
				}
			}
			QMap<QPair<int, int>, QVector<int>> perColNums;
			QMap<QPair<int, int>, QPair<qreal, qreal>> perColGeom;
			for( const RichBlock &blk : m_blocks )
				collectFootnoteRefsInBlock(blk, m_pageRects, m_pageMargins, pageContentW, m_columnGap, m_columnCount, perColNums, perColGeom);
			finalPerColNums = perColNums;
			finalPerColGeom = perColGeom;

			const qreal maxFnReserve = pageContentH * 0.55;
			QMap<QPair<int, int>, qreal> nextReserve;
			for( auto it = perColNums.constBegin(); it != perColNums.constEnd(); ++it ) {
				const qreal colW = perColGeom.value(it.key(), {0.0, pageContentW}).second;
				const qreal fnTextW = qMax(40.0, colW - 8.0);
				qreal sumH = 12.0;
				for( int num : it.value() ) {
					const RichBlock *srcBlk = fnByNum.value(num, nullptr);
					if( !srcBlk )
						continue;
					RichBlock tmp = cloneRichBlockForFootnote(*srcBlk);
					sumH += layoutBlockInsideBox(tmp, 0.0, 0.0, fnTextW, baseFont, isDark, m_jaEnSpacingDiv, m_lineEndHalfWidth, &m_jaEnFontCache) + 2.0;
				}
				sumH += 4.0;
				nextReserve[it.key()] = qMin(maxFnReserve, sumH + 6.0);
			}
			bool converged = true;
			QSet<QPair<int, int>> allKeys;
			for( auto it = pageFnReserve.constBegin(); it != pageFnReserve.constEnd(); ++it )
				allKeys.insert(it.key());
			for( auto it = nextReserve.constBegin(); it != nextReserve.constEnd(); ++it )
				allKeys.insert(it.key());
			for( const auto &k : allKeys ) {
				if( qAbs(nextReserve.value(k, 0.0) - pageFnReserve.value(k, 0.0)) >= 1.0 ) {
					converged = false;
					break;
				}
			}
			if( converged )
				break;
			if( pass >= 3 ) {
				for( const auto &k : allKeys )
					nextReserve[k] = qMax(pageFnReserve.value(k, 0.0), nextReserve.value(k, 0.0));
			}
			pageFnReserve = std::move(nextReserve);
		}
		m_layoutState.inFootnotePass = false;
	}

	//	最終ページの多段組カラムバランシング（余白がある場合に各段の高さを均等化）
	if( !m_blocks.empty() ) {
		balanceCurrentMultiColumnSection(static_cast<int>(m_blocks.size()) - 1, baseFont, bodyLineSpacing, isDark,
		                                 pageContentW, pageContentH, pageColW);
	}

	flushCurrentGuideSpan();

	//	脚注エリアの最終配置（ページレイアウト ON：各段最下部、OFF：文書末尾）
	qreal maxRight = m_layoutState.maxRight;
	qreal maxBottom = m_layoutState.maxBottom;
	m_pageFootnotes.clear();
	if( !m_footnotes.empty() ) {
		if( m_pageColumnsEnabled ) {
			for( auto it = finalPerColNums.constBegin(); it != finalPerColNums.constEnd(); ++it ) {
				const int pg = it.key().first;
				if( pg < 0 || pg >= m_pageRects.size() )
					continue;
				const QRectF &pr = m_pageRects[pg];
				const auto geom = finalPerColGeom.value(it.key(), {pr.left() + m_pageMargins.left(), pageContentW});
				const qreal colLeft = geom.first;
				const qreal colW = geom.second;
				const qreal fnTextW = qMax(40.0, colW - 8.0);
				const qreal rawBottom = pr.bottom() - m_pageMargins.bottom();

				std::vector<RichBlock> fnBlocks;
				qreal totalTextH = 0.0;
				for( int num : it.value() ) {
					const RichBlock *srcBlk = fnByNum.value(num, nullptr);
					if( !srcBlk )
						continue;
					RichBlock nb = cloneRichBlockForFootnote(*srcBlk);
					totalTextH += layoutBlockInsideBox(nb, colLeft + 4.0, 0.0, fnTextW, baseFont, isDark, m_jaEnSpacingDiv, m_lineEndHalfWidth, &m_jaEnFontCache) + 2.0;
					fnBlocks.push_back(std::move(nb));
				}
				if( fnBlocks.empty() )
					continue;

				const qreal areaH = 12.0 + totalTextH + 4.0;
				const qreal fnTop = qMax(pr.top() + m_pageMargins.top() + 40.0, rawBottom - areaH);
				qreal fy = fnTop + 12.0;
				for( RichBlock &nb : fnBlocks ) {
					const qreal h = layoutBlockInsideBox(nb, colLeft + 4.0, fy, fnTextW, baseFont, isDark, m_jaEnSpacingDiv, m_lineEndHalfWidth, &m_jaEnFontCache);
					fy += h + 2.0;
				}
				PageFootnoteArea area;
				area.pageIndex = pg;
				area.areaRect = QRectF(colLeft, fnTop, colW, rawBottom - fnTop);
				area.sepLineY = fnTop + 6.0;
				area.sepLineX1 = colLeft + 4.0;
				area.sepLineX2 = colLeft + 4.0 + qMin(colW * 0.35, 160.0);
				area.blocks = std::move(fnBlocks);
				m_pageFootnotes.push_back(std::move(area));
			}
		} else {
			const auto &activeRects = m_layoutState.activeRects;
			const qreal baseLeft = activeRects.isEmpty() ? m_margin : activeRects[0].left();
			const qreal availW = activeRects.isEmpty() ? qMax(40.0, vpW / scale - m_margin * 2.0) : activeRects[0].width();
			const qreal fnTextW = qMax(40.0, availW - 8.0);
			const qreal fnTop = maxBottom + 10.0;
			qreal fy = fnTop + 12.0;
			PageFootnoteArea area;
			area.pageIndex = -1;
			area.sepLineY = fnTop + 6.0;
			area.sepLineX1 = baseLeft + 4.0;
			area.sepLineX2 = baseLeft + 4.0 + qMin(availW * 0.35, 160.0);
			for( const RichFootnoteEntry &fe : m_footnotes ) {
				RichBlock nb = cloneRichBlockForFootnote(fe.block);
				const qreal h = layoutBlockInsideBox(nb, baseLeft + 4.0, fy, fnTextW, baseFont, isDark, m_jaEnSpacingDiv, m_lineEndHalfWidth, &m_jaEnFontCache);
				fy += h + 2.0;
				area.blocks.push_back(std::move(nb));
			}
			if( !area.blocks.empty() ) {
				area.areaRect = QRectF(baseLeft, fnTop, availW, (fy + 4.0) - fnTop);
				maxBottom = qMax(maxBottom, fy + 4.0);
				m_pageFootnotes.push_back(std::move(area));
			}
		}
	}

	if( m_pageColumnsEnabled ) {
		for( const QRectF &pr : m_pageRects ) {
			maxRight = qMax(maxRight, pr.right());
			maxBottom = qMax(maxBottom, pr.bottom());
		}
		m_contentWidth = maxRight + m_pageGap;
		m_contentHeight = maxBottom + m_pageGap;
	} else {
		for( const QRectF &r : m_layoutState.activeRects ) {
			maxRight = qMax(maxRight, r.right());
			if( r.height() > 0.0 )
				maxBottom = qMax(maxBottom, r.bottom());
		}
		m_contentWidth = maxRight + m_margin;
		m_contentHeight = maxBottom + m_margin;
	}
	m_layoutState.maxRight = maxRight;
	m_layoutState.maxBottom = maxBottom;
	m_layoutState.finalized = true;
	updateScrollBars();
	if( viewport() )
		viewport()->update();
}

void RichTextEdit::processBackgroundLayoutChunk()
{
	if( isLayoutComplete() ) {
		if( !m_layoutState.finalized )
			finalizeLayout();
		return;
	}
	//	1 チャンクあたり最大 8ms ずつバックグラウンドでレイアウトを進める（UI 応答性を維持）
	stepLayoutBlocks(-1.0, -1, 8);
	if( isLayoutComplete() ) {
		finalizeLayout();
	} else {
		updateEstimatedContentHeight();
		if( viewport() )
			viewport()->update();
		if( m_bgLayoutTimer )
			m_bgLayoutTimer->start(0);
	}
}

void RichTextEdit::relayout()
{
	if( m_bgLayoutTimer )
		m_bgLayoutTimer->stop();
	resetLayoutState();
	if( m_blocks.empty() ) {
		finalizeLayout();
		return;
	}
	const qreal scale = zoomScale();
	const qreal vpH = viewport() ? (static_cast<qreal>(viewport()->height()) / scale) : 600.0;
	const qreal targetY = currentViewportBottomLogical() + vpH * 0.5;
	stepLayoutBlocks(targetY, -1, 0);
	if( isLayoutComplete() ) {
		finalizeLayout();
	} else {
		updateEstimatedContentHeight();
		if( viewport() )
			viewport()->update();
		if( m_bgLayoutTimer )
			m_bgLayoutTimer->start(0);
	}
}

void RichTextEdit::ensureFullLayout()
{
	if( m_bgLayoutTimer )
		m_bgLayoutTimer->stop();
	if( !m_layoutState.initialized )
		resetLayoutState();
	if( !isLayoutComplete() )
		stepLayoutBlocks(-1.0, -1, 0);
	if( !m_layoutState.finalized )
		finalizeLayout();
}

void RichTextEdit::ensureLayoutToBlock(int blockIndex)
{
	if( m_blocks.empty() )
		return;
	const int clamped = qBound(0, blockIndex, static_cast<int>(m_blocks.size()) - 1);
	if( !m_layoutState.initialized )
		resetLayoutState();
	if( m_layoutState.nextIndex > clamped )
		return;
	stepLayoutBlocks(-1.0, clamped, 0);
	if( isLayoutComplete() ) {
		if( m_bgLayoutTimer )
			m_bgLayoutTimer->stop();
		finalizeLayout();
	} else {
		updateEstimatedContentHeight();
		if( viewport() )
			viewport()->update();
		if( m_bgLayoutTimer && !m_bgLayoutTimer->isActive() )
			m_bgLayoutTimer->start(0);
	}
}

void RichTextEdit::ensureLayoutToY(qreal targetLogicalY)
{
	if( m_blocks.empty() || isLayoutComplete() )
		return;
	if( !m_layoutState.initialized )
		resetLayoutState();
	if( m_pageColumnsEnabled && (m_columnCount > 1 || m_layoutState.activeColumnCount > 1) ) {
		const int pg = qBound(0, m_layoutState.curPageIdx, static_cast<int>(m_pageRects.size()) - 1);
		if( m_pageRects[pg].top() > targetLogicalY )
			return;
	} else if( m_layoutState.maxBottom >= targetLogicalY ) {
		return;
	}
	stepLayoutBlocks(targetLogicalY, -1, 0);
	if( isLayoutComplete() ) {
		if( m_bgLayoutTimer )
			m_bgLayoutTimer->stop();
		finalizeLayout();
	} else {
		updateEstimatedContentHeight();
		if( viewport() )
			viewport()->update();
		if( m_bgLayoutTimer && !m_bgLayoutTimer->isActive() )
			m_bgLayoutTimer->start(0);
	}
}

void RichTextEdit::updateScrollBars()
{
	if( !viewport() )
		return;
	const qreal scale = zoomScale();
	const int vpH = qMax(1, viewport()->height());
	const int vpW = qMax(1, viewport()->width());
	const int totalH = static_cast<int>(std::ceil(m_contentHeight * scale));
	const int totalW = static_cast<int>(std::ceil(m_contentWidth * scale));

	if( QScrollBar *vsb = verticalScrollBar() ) {
		const int maxV = qMax(0, totalH - vpH);
		vsb->setRange(0, maxV);
		vsb->setPageStep(vpH);
		vsb->setSingleStep(qMax(16, static_cast<int>(std::ceil(QFontMetricsF(font()).lineSpacing() * scale))));
	}
	if( QScrollBar *hsb = horizontalScrollBar() ) {
		const bool allowHoriz = m_pageColumnsEnabled || !m_layoutRects.isEmpty();
		const int maxH = allowHoriz ? qMax(0, totalW - vpW) : 0;
		hsb->setRange(0, maxH);
		hsb->setPageStep(vpW);
		hsb->setSingleStep(20);
	}
}

void RichTextEdit::clear()
{
	if( m_bgLayoutTimer )
		m_bgLayoutTimer->stop();
	m_layoutState = {};
	m_plainText.clear();
	m_blocks.clear();
	m_footnotes.clear();
	m_pageFootnotes.clear();
	m_pageRects.clear();
	m_pageGuideSpans.clear();
	m_cursor = {};
	m_anchor = {};
	m_contentWidth = 0.0;
	m_contentHeight = 0.0;
	if( m_pageColumnsEnabled )
		relayout();
	else {
		updateScrollBars();
		if( viewport() )
			viewport()->update();
	}
}

void RichTextEdit::copy()
{
	const QString sel = selectedText();
	if( !sel.isEmpty() ) {
		if( QClipboard *cb = QApplication::clipboard() )
			cb->setText(sel);
	}
}

namespace {
int countBoxLeafBlocks(const RichBoxData &box)
{
	int cnt = 0;
	for( const RichBlock &hb : box.headerBlocks )
		cnt += hb.box ? countBoxLeafBlocks(*hb.box) : 1;
	for( const auto &col : box.children ) {
		for( const RichBlock &cb : col )
			cnt += cb.box ? countBoxLeafBlocks(*cb.box) : 1;
	}
	return cnt;
}

const RichBlock *findBoxLeafBlockAt(const RichBoxData &box, int targetIdx, int &curIdx)
{
	for( const RichBlock &hb : box.headerBlocks ) {
		if( hb.box ) {
			if( const RichBlock *r = findBoxLeafBlockAt(*hb.box, targetIdx, curIdx) )
				return r;
		} else {
			if( curIdx == targetIdx )
				return &hb;
			++curIdx;
		}
	}
	for( const auto &col : box.children ) {
		for( const RichBlock &cb : col ) {
			if( cb.box ) {
				if( const RichBlock *r = findBoxLeafBlockAt(*cb.box, targetIdx, curIdx) )
					return r;
			} else {
				if( curIdx == targetIdx )
					return &cb;
				++curIdx;
			}
		}
	}
	return nullptr;
}

void collectBoxLeafBlocks(const RichBoxData &box, std::vector<const RichBlock *> &out)
{
	for( const RichBlock &hb : box.headerBlocks ) {
		if( hb.box ) collectBoxLeafBlocks(*hb.box, out);
		else out.push_back(&hb);
	}
	for( const auto &col : box.children ) {
		for( const RichBlock &cb : col ) {
			if( cb.box ) collectBoxLeafBlocks(*cb.box, out);
			else out.push_back(&cb);
		}
	}
}

QRectF blockCursorLogicalRect(const RichBlock &blk, int charIndex, const QFont &fallbackFont)
{
	const int ci = qBound(0, charIndex, static_cast<int>(blk.displayText.size()));
	if( !blk.lineLayouts.empty() ) {
		int fallbackOff = 0;
		const QTextLayout *lastLl = nullptr;
		for( size_t li = 0; li < blk.lineLayouts.size(); ++li ) {
			const auto &ll = blk.lineLayouts[li];
			if( !ll || ll->lineCount() <= 0 )
				continue;
			lastLl = ll.get();
			const int charOff = (li < static_cast<size_t>(blk.lineLayoutStarts.size()))
				? blk.lineLayoutStarts[static_cast<qsizetype>(li)]
				: fallbackOff;
			const int len = static_cast<int>(ll->text().size());
			const bool isLast = (li + 1 == blk.lineLayouts.size());
			const int nextStart = (!isLast && (li + 1) < static_cast<size_t>(blk.lineLayoutStarts.size()))
				? blk.lineLayoutStarts[static_cast<qsizetype>(li + 1)]
				: (charOff + len);
			if( ci < nextStart || (ci <= charOff + len && isLast) ) {
				const QTextLine tl = ll->lineAt(0);
				const int localCi = qBound(0, ci - charOff, len);
				const qreal x = tl.cursorToX(localCi);
				const qreal y = tl.position().y();
				const qreal h = qMax(12.0, tl.height());
				return QRectF(x, y, 2.0, h);
			}
			fallbackOff = charOff + len;
		}
		if( lastLl && lastLl->lineCount() > 0 ) {
			const QTextLine tl = lastLl->lineAt(0);
			const qreal x = tl.cursorToX(static_cast<int>(lastLl->text().size()));
			return QRectF(x, tl.position().y(), 2.0, qMax(12.0, tl.height()));
		}
	}
	if( blk.layout && blk.layout->lineCount() > 0 ) {
		const QTextLine tl = blk.layout->lineForTextPosition(ci);
		if( tl.isValid() ) {
			const qreal x = tl.cursorToX(ci);
			const qreal y = tl.position().y();
			const qreal h = qMax(12.0, tl.height());
			return QRectF(x, y, 2.0, h);
		}
	}
	const qreal effLeftM = (blk.effectiveLeftMargin > 0.0) ? blk.effectiveLeftMargin : blk.blockStyle.leftMargin;
	const qreal x = blk.startColumnRect.left() + effLeftM;
	const qreal y = (blk.firstLineH > 0.0) ? blk.firstLineY : blk.minY;
	const qreal h = (blk.firstLineH > 0.0) ? qMin(blk.firstLineH, 24.0) : qMax(14.0, QFontMetricsF(fallbackFont).lineSpacing());
	return QRectF(x, y, 2.0, h);
}

void drawTextBlockSelection(QPainter &p, const RichBlock &blk, int from, int to, const QColor &selCol)
{
	if( from >= to )
		return;
	if( !blk.lineLayouts.empty() ) {
		int fallbackOff = 0;
		for( size_t li = 0; li < blk.lineLayouts.size(); ++li ) {
			const auto &ll = blk.lineLayouts[li];
			if( !ll || ll->lineCount() <= 0 )
				continue;
			const int charOff = (li < static_cast<size_t>(blk.lineLayoutStarts.size()))
				? blk.lineLayoutStarts[static_cast<qsizetype>(li)]
				: fallbackOff;
			const int lineLen = static_cast<int>(ll->text().size());
			const int sf = qMax(from, charOff) - charOff;
			const int st = qMin(to, charOff + lineLen) - charOff;
			if( sf < st ) {
				const QTextLine tl = ll->lineAt(0);
				const qreal x1 = tl.cursorToX(sf);
				const qreal x2 = tl.cursorToX(st);
				p.fillRect(QRectF(qMin(x1, x2), tl.position().y(), qAbs(x2 - x1), tl.height()), selCol);
			}
			fallbackOff = charOff + lineLen;
		}
	} else if( blk.layout ) {
		const int lc = blk.layout->lineCount();
		for( int li = 0; li < lc; ++li ) {
			const QTextLine tl = blk.layout->lineAt(li);
			const int ls = tl.textStart();
			const int le = ls + tl.textLength();
			const int sf = qMax(from, ls);
			const int st = qMin(to, le);
			if( sf < st ) {
				const qreal x1 = tl.cursorToX(sf);
				const qreal x2 = tl.cursorToX(st);
				p.fillRect(QRectF(qMin(x1, x2), tl.position().y(), qAbs(x2 - x1), tl.height()), selCol);
			}
		}
	}
}
}	//	namespace

int RichTextEdit::subBlockCount(const RichBlock &blk) const
{
	if( blk.table )
		return static_cast<int>(blk.table->cells.size());
	if( blk.box )
		return countBoxLeafBlocks(*blk.box);
	if( blk.keisen )
		return static_cast<int>(blk.keisen->rawLines.size());
	return 0;
}

const RichBlock *RichTextEdit::boxLeafBlockAt(const RichBlock &blk, int subIndex) const
{
	if( !blk.box || subIndex < 0 )
		return nullptr;
	int curIdx = 0;
	return findBoxLeafBlockAt(*blk.box, subIndex, curIdx);
}

const QString *RichTextEdit::cursorTextAt(const RichCursorPos &pos) const
{
	if( !pos.isValid() || pos.blockIndex < 0 || pos.blockIndex >= static_cast<int>(m_blocks.size()) )
		return nullptr;
	const RichBlock &blk = m_blocks[static_cast<size_t>(pos.blockIndex)];
	if( blk.table && pos.subIndex >= 0 && pos.subIndex < static_cast<int>(blk.table->cells.size()) )
		return &blk.table->cells[static_cast<size_t>(pos.subIndex)].displayText;
	if( blk.box && pos.subIndex >= 0 ) {
		if( const RichBlock *leaf = boxLeafBlockAt(blk, pos.subIndex) )
			return &leaf->displayText;
	}
	if( blk.keisen && pos.subIndex >= 0 && pos.subIndex < blk.keisen->rawLines.size() )
		return &blk.keisen->rawLines[pos.subIndex];
	return &blk.displayText;
}

RichCursorPos RichTextEdit::firstCursorInBlock(int blockIndex) const
{
	if( m_blocks.empty() )
		return {};
	const int bi = qBound(0, blockIndex, static_cast<int>(m_blocks.size()) - 1);
	const int subCnt = subBlockCount(m_blocks[static_cast<size_t>(bi)]);
	return {bi, (subCnt > 0) ? 0 : -1, 0};
}

RichCursorPos RichTextEdit::lastCursorInBlock(int blockIndex) const
{
	if( m_blocks.empty() )
		return {};
	const int bi = qBound(0, blockIndex, static_cast<int>(m_blocks.size()) - 1);
	const RichBlock &blk = m_blocks[static_cast<size_t>(bi)];
	const int subCnt = subBlockCount(blk);
	if( subCnt > 0 ) {
		const RichCursorPos p{bi, subCnt - 1, 0};
		const QString *t = cursorTextAt(p);
		return {bi, subCnt - 1, t ? static_cast<int>(t->size()) : 0};
	}
	return {bi, -1, static_cast<int>(blk.displayText.size())};
}

void RichTextEdit::selectAll()
{
	if( m_blocks.empty() )
		return;
	const int lastIdx = static_cast<int>(m_blocks.size()) - 1;
	setRichSelection(firstCursorInBlock(0), lastCursorInBlock(lastIdx), false);
}

QPointF RichTextEdit::viewportToLogical(const QPointF &vpPos) const
{
	const qreal scale = zoomScale();
	const qreal scrollX = horizontalScrollBar() ? static_cast<qreal>(horizontalScrollBar()->value()) : 0.0;
	const qreal scrollY = verticalScrollBar() ? static_cast<qreal>(verticalScrollBar()->value()) : 0.0;
	return QPointF((vpPos.x() + scrollX) / scale, (vpPos.y() + scrollY) / scale);
}

RichCursorPos RichTextEdit::clampCursorPos(RichCursorPos pos) const
{
	if( m_blocks.empty() )
		return {};
	const int bi = qBound(0, pos.blockIndex, static_cast<int>(m_blocks.size()) - 1);
	const RichBlock &blk = m_blocks[static_cast<size_t>(bi)];
	const int subCnt = subBlockCount(blk);
	if( subCnt > 0 ) {
		const int si = qBound(0, (pos.subIndex >= 0) ? pos.subIndex : 0, subCnt - 1);
		const RichCursorPos tmp{bi, si, 0};
		const QString *t = cursorTextAt(tmp);
		const int maxCh = t ? static_cast<int>(t->size()) : 0;
		return {bi, si, qBound(0, pos.charIndex, maxCh)};
	}
	const int maxCh = static_cast<int>(blk.displayText.size());
	return {bi, -1, qBound(0, pos.charIndex, maxCh)};
}

void RichTextEdit::setRichCursor(RichCursorPos pos, bool keepAnchor, bool ensureVis)
{
	const bool hadSel = hasSelection();
	const RichCursorPos prevCur = m_cursor;
	const RichCursorPos prevAnc = m_anchor;

	if( pos.isValid() && !m_blocks.empty() ) {
		m_cursor = clampCursorPos(pos);
		if( !keepAnchor || !m_anchor.isValid() )
			m_anchor = m_cursor;
		else
			m_anchor = clampCursorPos(m_anchor);
	} else {
		m_cursor = {};
		m_anchor = {};
	}

	m_caretVisible = true;
	if( hasFocus() && m_caretTimer )
		m_caretTimer->start();
	if( ensureVis && m_cursor.isValid() )
		ensureCursorVisible();
	if( viewport() )
		viewport()->update();

	if( m_cursor != prevCur || m_anchor != prevAnc ) {
		emit cursorPositionChanged();
		const bool nowSel = hasSelection();
		if( hadSel || nowSel )
			emit selectionChanged();
		if( hadSel != nowSel )
			emit copyAvailable(nowSel);
		if( hasFocus() )
			updateImeCursor();
	}
}

void RichTextEdit::setRichSelection(RichCursorPos anchor, RichCursorPos pos, bool ensureVis)
{
	const bool hadSel = hasSelection();
	const RichCursorPos prevCur = m_cursor;
	const RichCursorPos prevAnc = m_anchor;

	if( pos.isValid() && !m_blocks.empty() ) {
		m_cursor = clampCursorPos(pos);
		m_anchor = anchor.isValid() ? clampCursorPos(anchor) : m_cursor;
	} else {
		m_cursor = {};
		m_anchor = {};
	}

	m_caretVisible = true;
	if( hasFocus() && m_caretTimer )
		m_caretTimer->start();
	if( ensureVis && m_cursor.isValid() )
		ensureCursorVisible();
	if( viewport() )
		viewport()->update();

	if( m_cursor != prevCur || m_anchor != prevAnc ) {
		emit cursorPositionChanged();
		const bool nowSel = hasSelection();
		if( hadSel || nowSel )
			emit selectionChanged();
		if( hadSel != nowSel )
			emit copyAvailable(nowSel);
		if( hasFocus() )
			updateImeCursor();
	}
}

QRectF RichTextEdit::cursorLogicalRect(const RichCursorPos &pos) const
{
	if( m_blocks.empty() ) {
		const qreal h = qMax(12.0, QFontMetricsF(font()).height());
		if( m_pageColumnsEnabled && !m_pageRects.isEmpty() ) {
			const QRectF &pr = m_pageRects.first();
			return QRectF(pr.left() + m_pageMargins.left(), pr.top() + m_pageMargins.top(), 2.0, h);
		}
		return QRectF(m_margin, m_margin, 2.0, h);
	}
	if( !pos.isValid() || pos.blockIndex < 0 || pos.blockIndex >= static_cast<int>(m_blocks.size())
		|| pos.blockIndex >= m_layoutState.nextIndex )
		return QRectF();
	const RichBlock &blk = m_blocks[static_cast<size_t>(pos.blockIndex)];
	if( blk.table && !blk.table->cells.empty() ) {
		const int si = qBound(0, (pos.subIndex >= 0) ? pos.subIndex : 0, static_cast<int>(blk.table->cells.size()) - 1);
		const RichTableCell &cell = blk.table->cells[static_cast<size_t>(si)];
		const int ci = qBound(0, pos.charIndex, static_cast<int>(cell.displayText.size()));
		if( cell.layout && cell.layout->lineCount() > 0 ) {
			const QTextLine tl = cell.layout->lineForTextPosition(ci);
			if( tl.isValid() ) {
				const qreal x = cell.textPos.x() + tl.cursorToX(ci);
				const qreal y = cell.textPos.y() + tl.position().y();
				const qreal h = qMax(12.0, tl.height());
				return QRectF(x, y, 2.0, h);
			}
		}
		const qreal h = qMax(12.0, QFontMetricsF(font()).lineSpacing());
		return QRectF(cell.textPos.x(), cell.textPos.y(), 2.0, h);
	}
	if( blk.box ) {
		const int si = (pos.subIndex >= 0) ? pos.subIndex : 0;
		if( const RichBlock *leaf = boxLeafBlockAt(blk, si) )
			return blockCursorLogicalRect(*leaf, pos.charIndex, font());
	}
	if( blk.keisen && !blk.keisen->rawLines.isEmpty() && blk.imageRect.isValid() && blk.keisen->imgWidth > 0 && blk.keisen->imgHeight > 0 ) {
		const RichKeisenData &kd = *blk.keisen;
		const int row = qBound(0, (pos.subIndex >= 0) ? pos.subIndex : 0, static_cast<int>(kd.rawLines.size()) - 1);
		const qreal sx = blk.imageRect.width() / static_cast<qreal>(kd.imgWidth);
		const qreal sy = blk.imageRect.height() / static_cast<qreal>(kd.imgHeight);
		int imgX = 5;
		if( row < kd.lineCharX.size() && !kd.lineCharX[row].isEmpty() ) {
			const int ci = qBound(0, pos.charIndex, static_cast<int>(kd.lineCharX[row].size()) - 1);
			imgX = kd.lineCharX[row][ci];
		}
		const qreal x = blk.imageRect.left() + imgX * sx;
		const qreal y = blk.imageRect.top() + row * kd.lineHeight * sy;
		const qreal h = qMax(10.0, kd.lineHeight * sy);
		return QRectF(x, y, 2.0, h);
	}
	return blockCursorLogicalRect(blk, pos.charIndex, font());
}

RichCursorPos RichTextEdit::hitTestLogicalPos(const QPointF &logPt) const
{
	if( m_blocks.empty() )
		return {};

	int bestBlock = -1;
	int bestSub = -1;
	int bestChar = 0;
	qreal bestScore = std::numeric_limits<qreal>::max();

	auto testBlockLayout = [&](const RichBlock &blk, int bi, int si) {
		if( !blk.lineLayouts.empty() ) {
			const qreal effLeftM = (blk.effectiveLeftMargin > 0.0) ? blk.effectiveLeftMargin : blk.blockStyle.leftMargin;
			const qreal colAvailW = (blk.startColumnRect.isValid() && blk.startColumnRect.width() > 0.0)
				? qMax(1.0, blk.startColumnRect.width() - effLeftM - blk.blockStyle.rightMargin)
				: 0.0;
			int fallbackOff = 0;
			for( size_t li = 0; li < blk.lineLayouts.size(); ++li ) {
				const auto &ll = blk.lineLayouts[li];
				if( !ll || ll->lineCount() <= 0 )
					continue;
				const int charOff = (li < static_cast<size_t>(blk.lineLayoutStarts.size()))
					? blk.lineLayoutStarts[static_cast<qsizetype>(li)]
					: fallbackOff;
				const QTextLine tl = ll->lineAt(0);
				const qreal ly = tl.position().y();
				const qreal lh = qMax(1.0, tl.height());
				const qreal lx = tl.position().x();
				//	lineLayouts は NoWrap 用に setLineWidth(1e6) しているため tl.width() ではなく段幅／自然幅を使う
				const qreal lw = (colAvailW > 0.0) ? colAvailW : qMax(1.0, tl.naturalTextWidth());
				const qreal dy = (logPt.y() < ly) ? (ly - logPt.y()) : (logPt.y() > ly + lh ? (logPt.y() - (ly + lh)) : 0.0);
				const qreal dx = (logPt.x() < lx) ? (lx - logPt.x()) : (logPt.x() > lx + lw ? (logPt.x() - (lx + lw)) : 0.0);
				const qreal score = dy * dy + dx * dx * 16.0;
				if( score < bestScore ) {
					bestScore = score;
					bestBlock = bi;
					bestSub = si;
					const int localCh = tl.xToCursor(logPt.x(), QTextLine::CursorBetweenCharacters);
					bestChar = qBound(0, charOff + localCh, static_cast<int>(blk.displayText.size()));
				}
				fallbackOff = charOff + static_cast<int>(ll->text().size());
			}
			return;
		}
		if( blk.layout && blk.layout->lineCount() > 0 ) {
			const int lc = blk.layout->lineCount();
			for( int li = 0; li < lc; ++li ) {
				const QTextLine tl = blk.layout->lineAt(li);
				const qreal ly = tl.position().y();
				const qreal lh = qMax(1.0, tl.height());
				const qreal lx = tl.position().x();
				const qreal lw = qMax(1.0, tl.width());
				const qreal dy = (logPt.y() < ly) ? (ly - logPt.y()) : (logPt.y() > ly + lh ? (logPt.y() - (ly + lh)) : 0.0);
				const qreal dx = (logPt.x() < lx) ? (lx - logPt.x()) : (logPt.x() > lx + lw ? (logPt.x() - (lx + lw)) : 0.0);
				const qreal score = dy * dy + dx * dx * 16.0;
				if( score < bestScore ) {
					bestScore = score;
					bestBlock = bi;
					bestSub = si;
					const int ch = tl.xToCursor(logPt.x(), QTextLine::CursorBetweenCharacters);
					bestChar = qBound(0, ch, static_cast<int>(blk.displayText.size()));
				}
			}
			return;
		}
		const qreal lx = blk.startColumnRect.left();
		const qreal rx = blk.startColumnRect.right();
		const qreal dy = (logPt.y() < blk.minY) ? (blk.minY - logPt.y()) : (logPt.y() > blk.maxY ? (logPt.y() - blk.maxY) : 0.0);
		const qreal dx = (logPt.x() < lx) ? (lx - logPt.x()) : (logPt.x() > rx ? (logPt.x() - rx) : 0.0);
		const qreal score = dy * dy + dx * dx * 16.0;
		if( score < bestScore ) {
			bestScore = score;
			bestBlock = bi;
			bestSub = si;
			bestChar = 0;
		}
	};

	const bool monotonicY = !m_pageColumnsEnabled && m_layoutRects.isEmpty();
	const int laidEnd = qMin(m_layoutState.nextIndex, static_cast<int>(m_blocks.size()));
	const int startBi = monotonicY ? static_cast<int>(firstBlockIndexNearY(logPt.y(), 64.0)) : 0;
	auto scanBlock = [&](int bi) -> bool {
		const RichBlock &blk = m_blocks[static_cast<size_t>(bi)];
		if( blk.blockStyle.horizontalRule || blk.maxY < blk.minY )
			return true;
		const qreal blkDy = (logPt.y() < blk.minY) ? (blk.minY - logPt.y())
			: (logPt.y() > blk.maxY ? (logPt.y() - blk.maxY) : 0.0);
		if( blkDy * blkDy >= bestScore ) {
			if( monotonicY && bestBlock >= 0 && logPt.y() < blk.minY )
				return false;
			return true;
		}

		//	テーブルブロック：各セルの QTextLayout / cellRect をヒットテスト
		if( blk.table && !blk.table->cells.empty() ) {
			for( int ci = 0; ci < static_cast<int>(blk.table->cells.size()); ++ci ) {
				const RichTableCell &cell = blk.table->cells[static_cast<size_t>(ci)];
				const QRectF &cr = cell.cellRect;
				if( !cr.isValid() )
					continue;
				if( cell.layout && cell.layout->lineCount() > 0 ) {
					const QPointF localPt = logPt - cell.textPos;
					const int lc = cell.layout->lineCount();
					for( int li = 0; li < lc; ++li ) {
						const QTextLine tl = cell.layout->lineAt(li);
						const qreal ly = cell.textPos.y() + tl.position().y();
						const qreal lh = qMax(1.0, tl.height());
						const qreal lx = cr.left();
						const qreal lw = qMax(1.0, cr.width());
						const qreal dy = (logPt.y() < ly) ? (ly - logPt.y()) : (logPt.y() > ly + lh ? (logPt.y() - (ly + lh)) : 0.0);
						const qreal dx = (logPt.x() < lx) ? (lx - logPt.x()) : (logPt.x() > lx + lw ? (logPt.x() - (lx + lw)) : 0.0);
						const qreal score = dy * dy + dx * dx * 16.0;
						if( score < bestScore ) {
							bestScore = score;
							bestBlock = bi;
							bestSub = ci;
							const int ch = tl.xToCursor(localPt.x(), QTextLine::CursorBetweenCharacters);
							bestChar = qBound(0, ch, static_cast<int>(cell.displayText.size()));
						}
					}
				} else {
					const qreal dy = (logPt.y() < cr.top()) ? (cr.top() - logPt.y()) : (logPt.y() > cr.bottom() ? (logPt.y() - cr.bottom()) : 0.0);
					const qreal dx = (logPt.x() < cr.left()) ? (cr.left() - logPt.x()) : (logPt.x() > cr.right() ? (logPt.x() - cr.right()) : 0.0);
					const qreal score = dy * dy + dx * dx * 16.0;
					if( score < bestScore ) {
						bestScore = score;
						bestBlock = bi;
						bestSub = ci;
						bestChar = 0;
					}
				}
			}
			return true;
		}

		//	BOX ブロック：全葉ブロックを深さ優先でヒットテスト
		if( blk.box ) {
			std::vector<const RichBlock *> leaves;
			collectBoxLeafBlocks(*blk.box, leaves);
			for( int si = 0; si < static_cast<int>(leaves.size()); ++si )
				testBlockLayout(*leaves[static_cast<size_t>(si)], bi, si);
			return true;
		}

		//	Keisen ブロック：画像内行・文字 X 座標から直接ヒットテスト
		if( blk.keisen && !blk.keisen->rawLines.isEmpty() && blk.imageRect.isValid() && blk.keisen->imgWidth > 0 && blk.keisen->imgHeight > 0 ) {
			const RichKeisenData &kd = *blk.keisen;
			const QRectF &ir = blk.imageRect;
			const qreal dy = (logPt.y() < ir.top()) ? (ir.top() - logPt.y()) : (logPt.y() > ir.bottom() ? (logPt.y() - ir.bottom()) : 0.0);
			const qreal dx = (logPt.x() < ir.left()) ? (ir.left() - logPt.x()) : (logPt.x() > ir.right() ? (logPt.x() - ir.right()) : 0.0);
			const qreal score = dy * dy + dx * dx * 16.0;
			if( score < bestScore ) {
				bestScore = score;
				bestBlock = bi;
				const qreal sx = ir.width() / static_cast<qreal>(kd.imgWidth);
				const qreal sy = ir.height() / static_cast<qreal>(kd.imgHeight);
				const int nRows = static_cast<int>(kd.rawLines.size());
				const qreal localImgY = (sy > 0.0) ? ((logPt.y() - ir.top()) / sy) : 0.0;
				const int row = qBound(0, static_cast<int>(std::floor(localImgY / qMax(1, kd.lineHeight))), nRows - 1);
				bestSub = row;
				bestChar = 0;
				if( row < kd.lineCharX.size() && !kd.lineCharX[row].isEmpty() ) {
					const qreal localImgX = (sx > 0.0) ? ((logPt.x() - ir.left()) / sx) : 0.0;
					const QVector<int> &cx = kd.lineCharX[row];
					qreal minDist = std::numeric_limits<qreal>::max();
					for( int ci = 0; ci < cx.size(); ++ci ) {
						const qreal d = qAbs(static_cast<qreal>(cx[ci]) - localImgX);
						if( d < minDist ) {
							minDist = d;
							bestChar = ci;
						}
					}
				}
			}
			return true;
		}

		testBlockLayout(blk, bi, -1);
		return true;
	};
	for( int bi = startBi; bi < laidEnd; ++bi ) {
		if( !scanBlock(bi) )
			break;
	}
	if( monotonicY && startBi > 0 && bestBlock < 0 ) {
		for( int bi = startBi - 1; bi >= 0; --bi ) {
			scanBlock(bi);
			if( bestBlock >= 0 )
				break;
		}
	}

	if( bestBlock < 0 )
		return firstCursorInBlock(0);
	return {bestBlock, bestSub, bestChar};
}

void RichTextEdit::ensureCursorVisible()
{
	if( !m_cursor.isValid() || !viewport() )
		return;
	if( m_cursor.blockIndex >= m_layoutState.nextIndex )
		ensureLayoutToBlock(m_cursor.blockIndex + 4);
	const QRectF cr = cursorLogicalRect(m_cursor);
	if( !cr.isValid() )
		return;
	const qreal scale = zoomScale();
	const int vpW = viewport()->width();
	const int vpH = viewport()->height();
	const int cLeft = qRound(cr.left() * scale);
	const int cRight = qRound(cr.right() * scale);
	const int cTop = qRound(cr.top() * scale);
	const int cBot = qRound(cr.bottom() * scale);
	const int marginPx = 24;
	if( QScrollBar *vsb = verticalScrollBar() ) {
		const int curVal = vsb->value();
		if( cTop < curVal + marginPx )
			vsb->setValue(qMax(vsb->minimum(), cTop - marginPx));
		else if( cBot > curVal + vpH - marginPx )
			vsb->setValue(qMin(vsb->maximum(), cBot - vpH + marginPx));
	}
	if( QScrollBar *hsb = horizontalScrollBar(); hsb && hsb->maximum() > 0 ) {
		const int curVal = hsb->value();
		if( cLeft < curVal + marginPx )
			hsb->setValue(qMax(hsb->minimum(), cLeft - marginPx));
		else if( cRight > curVal + vpW - marginPx )
			hsb->setValue(qMin(hsb->maximum(), cRight - vpW + marginPx));
	}
}

QString RichTextEdit::selectedText() const
{
	if( !hasSelection() )
		return QString();
	const RichCursorPos s = (m_cursor < m_anchor) ? m_cursor : m_anchor;
	const RichCursorPos e = (m_cursor < m_anchor) ? m_anchor : m_cursor;
	QString out;
	auto appendCleanSeg = [&](const QString &t, int from, int to) {
		const int f = qBound(0, from, static_cast<int>(t.size()));
		const int tt = qBound(f, to, static_cast<int>(t.size()));
		if( f >= tt )
			return;
		QString seg = t.mid(f, tt - f);
		seg.replace(QChar::LineSeparator, QChar('\n'));
		seg.remove(QChar::ObjectReplacementCharacter);
		out.append(seg);
	};
	for( int bi = s.blockIndex; bi <= e.blockIndex && bi < static_cast<int>(m_blocks.size()); ++bi ) {
		if( bi > s.blockIndex )
			out.append(QChar('\n'));
		const RichBlock &blk = m_blocks[static_cast<size_t>(bi)];
		if( blk.table && !blk.table->cells.empty() ) {
			const int nCells = static_cast<int>(blk.table->cells.size());
			const int subS = (bi == s.blockIndex && s.subIndex >= 0) ? qBound(0, s.subIndex, nCells - 1) : 0;
			const int subE = (bi == e.blockIndex && e.subIndex >= 0) ? qBound(subS, e.subIndex, nCells - 1) : (nCells - 1);
			for( int ci = subS; ci <= subE; ++ci ) {
				const RichTableCell &cell = blk.table->cells[static_cast<size_t>(ci)];
				if( ci > subS ) {
					const RichTableCell &prevCell = blk.table->cells[static_cast<size_t>(ci - 1)];
					out.append((cell.row == prevCell.row) ? QChar('\t') : QChar('\n'));
				}
				const int len = static_cast<int>(cell.displayText.size());
				const int from = (bi == s.blockIndex && ci == subS) ? s.charIndex : 0;
				const int to = (bi == e.blockIndex && ci == subE) ? e.charIndex : len;
				appendCleanSeg(cell.displayText, from, to);
			}
			continue;
		}
		if( blk.box ) {
			std::vector<const RichBlock *> leaves;
			collectBoxLeafBlocks(*blk.box, leaves);
			const int nLeaves = static_cast<int>(leaves.size());
			if( nLeaves > 0 ) {
				const int subS = (bi == s.blockIndex && s.subIndex >= 0) ? qBound(0, s.subIndex, nLeaves - 1) : 0;
				const int subE = (bi == e.blockIndex && e.subIndex >= 0) ? qBound(subS, e.subIndex, nLeaves - 1) : (nLeaves - 1);
				for( int si = subS; si <= subE; ++si ) {
					if( si > subS )
						out.append(QChar('\n'));
					const QString &t = leaves[static_cast<size_t>(si)]->displayText;
					const int from = (bi == s.blockIndex && si == subS) ? s.charIndex : 0;
					const int to = (bi == e.blockIndex && si == subE) ? e.charIndex : static_cast<int>(t.size());
					appendCleanSeg(t, from, to);
				}
			}
			continue;
		}
		if( blk.keisen && !blk.keisen->rawLines.isEmpty() ) {
			const int nRows = static_cast<int>(blk.keisen->rawLines.size());
			const int subS = (bi == s.blockIndex && s.subIndex >= 0) ? qBound(0, s.subIndex, nRows - 1) : 0;
			const int subE = (bi == e.blockIndex && e.subIndex >= 0) ? qBound(subS, e.subIndex, nRows - 1) : (nRows - 1);
			for( int row = subS; row <= subE; ++row ) {
				if( row > subS )
					out.append(QChar('\n'));
				const QString &t = blk.keisen->rawLines[row];
				const int from = (bi == s.blockIndex && row == subS) ? s.charIndex : 0;
				const int to = (bi == e.blockIndex && row == subE) ? e.charIndex : static_cast<int>(t.size());
				appendCleanSeg(t, from, to);
			}
			continue;
		}
		const QString &t = blk.displayText;
		const int from = (bi == s.blockIndex) ? s.charIndex : 0;
		const int to = (bi == e.blockIndex) ? e.charIndex : static_cast<int>(t.size());
		appendCleanSeg(t, from, to);
	}
	return out;
}

void RichTextEdit::setZoomPercent(int percent)
{
	const int clamped = qBound(10, percent, 300);
	if( m_zoomPercent == clamped )
		return;
	const qreal oldScale = zoomScale();
	const qreal oldLogicalY = (verticalScrollBar() && oldScale > 0.0)
		? (static_cast<qreal>(verticalScrollBar()->value()) / oldScale)
		: 0.0;
	m_zoomPercent = clamped;
	for( RichBlock &blk : m_blocks ) {
		if( !blk.cachedPixmap.isNull() ) {
			blk.cachedPixmap = QPixmap();
			blk.cachedPixmapSize = QSize();
		}
	}
	relayout();
	if( QScrollBar *vsb = verticalScrollBar() )
		vsb->setValue(qBound(vsb->minimum(), qRound(oldLogicalY * zoomScale()), vsb->maximum()));
}

void RichTextEdit::paintPage(QPainter &painter, int pageIndex, bool forPrint, qreal screenDpiY) const
{
	if( !m_pageColumnsEnabled || pageIndex < 0 || pageIndex >= m_pageRects.size() )
		return;
	const QRectF &pr = m_pageRects[pageIndex];
	//	句読点ぶら下げ・行末約物半角で右余白へはみ出す文字、およびページ最上行ルビの上端が切れないよう余裕を持たせる
	const qreal topPad = qMin(m_pageMargins.top(), 16.0);
	const QRectF contentClip(
		m_pageMargins.left(),
		m_pageMargins.top() - topPad,
		qMax(1.0, m_pageSize.width() - m_pageMargins.left()),
		qMax(1.0, m_pageSize.height() - (m_pageMargins.top() - topPad) - m_pageMargins.bottom()));

	painter.save();
	painter.setClipRect(contentClip);
	painter.translate(-pr.left(), -pr.top());

	const bool isDark = forPrint ? false : (palette().color(QPalette::Base).lightness() < 128);
	const QColor textCol = forPrint ? QColor(Qt::black) : palette().color(QPalette::Text);
	const QColor sepCol = isDark ? QColor(0x4A, 0x4A, 0x52) : QColor(0xCC, 0xCC, 0xCC);
	const QColor baseBg = forPrint ? QColor(Qt::white) : palette().color(QPalette::Base);
	const QFont baseFont = font();
	const qreal visTop = pr.top() + m_pageMargins.top();
	const qreal visBottom = pr.bottom() - m_pageMargins.bottom();

	for( const RichBlock &blk : m_blocks )
		drawRichBlock(painter, blk, textCol, sepCol, baseBg, isDark, visTop, visBottom, baseFont, forPrint, screenDpiY);

	for( const PageFootnoteArea &fa : m_pageFootnotes ) {
		if( fa.pageIndex != pageIndex )
			continue;
		painter.save();
		painter.setPen(QPen(QColor(0x99, 0x99, 0x99), 1.0));
		painter.drawLine(QPointF(fa.sepLineX1, fa.sepLineY), QPointF(fa.sepLineX2, fa.sepLineY));
		painter.restore();
		for( const RichBlock &fb : fa.blocks )
			drawRichBlock(painter, fb, textCol, sepCol, baseBg, isDark, visTop, visBottom, baseFont, forPrint, screenDpiY);
	}

	painter.restore();
}

void RichTextEdit::paintEvent(QPaintEvent *event)
{
	QPainter p(viewport());
	const bool isDark = palette().color(QPalette::Base).lightness() < 128;
	if( m_pageColumnsEnabled ) {
		p.fillRect(event->rect(), isDark ? QColor(0x1E, 0x1E, 0x22) : QColor(0xE8, 0xEC, 0xEF));
	} else {
		p.fillRect(event->rect(), palette().base());
	}

	const qreal scale = zoomScale();
	const qreal scrollX = horizontalScrollBar() ? static_cast<qreal>(horizontalScrollBar()->value()) : 0.0;
	const qreal scrollY = verticalScrollBar() ? static_cast<qreal>(verticalScrollBar()->value()) : 0.0;
	const qreal visTop = (scrollY + event->rect().top()) / scale;
	const qreal visBottom = (scrollY + event->rect().bottom()) / scale;

	p.save();
	p.translate(-scrollX, -scrollY);
	if( scale != 1.0 )
		p.scale(scale, scale);

	if( m_pageColumnsEnabled ) {
		const QColor borderCol = isDark ? QColor(0x4A, 0x4A, 0x52) : QColor(0xC0, 0xC8, 0xD0);
		const QColor guideCol = isDark ? QColor(0x3A, 0x3A, 0x42) : QColor(0xDC, 0xE2, 0xE8);
		const int totalPages = static_cast<int>(m_pageRects.size());
		QFont badgeFont = font();
		badgeFont.setPointSizeF(9.0);
		auto drawPageGaussianShadow = [&](const QRectF &pageR) {
			constexpr qreal r = 12.0;
			const QRectF sr = pageR.translated(1.5, 3.5);
			const QColor baseCol = isDark ? QColor(0, 0, 0) : QColor(15, 23, 42);
			const qreal maxAlpha = isDark ? 120.0 : 48.0;
			static constexpr qreal kStops[6][2] = {
				{ 0.00, 1.00 },
				{ 0.20, 0.78 },
				{ 0.42, 0.44 },
				{ 0.65, 0.17 },
				{ 0.85, 0.04 },
				{ 1.00, 0.00 },
			};
			auto applyStops = [&](QGradient &g) {
				for( const auto &st : kStops ) {
					QColor c = baseCol;
					c.setAlpha(qRound(maxAlpha * st[1]));
					g.setColorAt(st[0], c);
				}
			};
			p.save();
			p.setPen(Qt::NoPen);
			//	中央（ページ矩形の下敷き＋オフセット露出部）
			{
				QColor c = baseCol;
				c.setAlpha(qRound(maxAlpha));
				p.fillRect(sr, c);
			}
			//	上下左右の 4 辺（リニアグラデーション）
			{
				QLinearGradient gTop(0.0, sr.top(), 0.0, sr.top() - r);
				applyStops(gTop);
				p.fillRect(QRectF(sr.left(), sr.top() - r, sr.width(), r), gTop);

				QLinearGradient gBot(0.0, sr.bottom(), 0.0, sr.bottom() + r);
				applyStops(gBot);
				p.fillRect(QRectF(sr.left(), sr.bottom(), sr.width(), r), gBot);

				QLinearGradient gLeft(sr.left(), 0.0, sr.left() - r, 0.0);
				applyStops(gLeft);
				p.fillRect(QRectF(sr.left() - r, sr.top(), r, sr.height()), gLeft);

				QLinearGradient gRight(sr.right(), 0.0, sr.right() + r, 0.0);
				applyStops(gRight);
				p.fillRect(QRectF(sr.right(), sr.top(), r, sr.height()), gRight);
			}
			//	4 隅（ラジアルグラデーション）
			{
				QRadialGradient gTL(QPointF(sr.left(), sr.top()), r);
				applyStops(gTL);
				p.fillRect(QRectF(sr.left() - r, sr.top() - r, r, r), gTL);

				QRadialGradient gTR(QPointF(sr.right(), sr.top()), r);
				applyStops(gTR);
				p.fillRect(QRectF(sr.right(), sr.top() - r, r, r), gTR);

				QRadialGradient gBL(QPointF(sr.left(), sr.bottom()), r);
				applyStops(gBL);
				p.fillRect(QRectF(sr.left() - r, sr.bottom(), r, r), gBL);

				QRadialGradient gBR(QPointF(sr.right(), sr.bottom()), r);
				applyStops(gBR);
				p.fillRect(QRectF(sr.right(), sr.bottom(), r, r), gBR);
			}
			p.restore();
		};
		for( int pi = 0; pi < totalPages; ++pi ) {
			const QRectF &pr = m_pageRects[pi];
			if( pr.bottom() + 18.0 < visTop || pr.top() - 18.0 > visBottom )
				continue;
			drawPageGaussianShadow(pr);
			p.fillRect(pr, palette().base());
			p.setPen(QPen(borderCol, 1.0));
			p.drawRect(pr);

			if( !m_pageGuideSpans.isEmpty() ) {
				const qreal contentW = qMax(40.0, m_pageSize.width() - m_pageMargins.left() - m_pageMargins.right());
				p.setPen(QPen(guideCol, 1.0, Qt::DashLine));
				for( const PageGuideSpan &sp : m_pageGuideSpans ) {
					if( sp.pageIndex != pi || sp.columnCount <= 1 )
						continue;
					const qreal guideTop = qMax(pr.top() + m_pageMargins.top(), sp.topY);
					const qreal guideBot = qMin(pr.bottom() - m_pageMargins.bottom(), sp.bottomY);
					if( guideBot <= guideTop + 4.0 )
						continue;
					const qreal colW = qMax(20.0, (contentW - m_columnGap * (sp.columnCount - 1)) / sp.columnCount);
					for( int c = 1; c < sp.columnCount; ++c ) {
						const qreal midX = pr.left() + m_pageMargins.left() + c * colW + (c - 0.5) * m_columnGap;
						p.drawLine(QPointF(midX, guideTop), QPointF(midX, guideBot));
					}
				}
			}

			p.setFont(badgeFont);
			p.setPen(isDark ? QColor(0x9A, 0xA0, 0xA8) : QColor(0x66, 0x77, 0x88));
			const QRectF footerR(pr.left() + m_pageMargins.left(),
			                     pr.bottom() - m_pageMargins.bottom() + 4.0,
			                     pr.width() - m_pageMargins.left() - m_pageMargins.right(),
			                     qMax(16.0, m_pageMargins.bottom() - 8.0));
			const QString pageLabel = isLayoutComplete()
				? QStringLiteral("- %1 / %2 -").arg(pi + 1).arg(totalPages)
				: QStringLiteral("- %1 / %2... -").arg(pi + 1).arg(totalPages);
			p.drawText(footerR, Qt::AlignCenter, pageLabel);
		}
	}

	if( !m_placeholderText.isEmpty() && m_preedit.isEmpty() ) {
		bool isDocEmpty = true;
		for( const RichBlock &blk : m_blocks ) {
			if( !blk.displayText.isEmpty() || !blk.image.isNull() || blk.table || blk.box
				|| blk.blockStyle.horizontalRule || blk.blockStyle.listMarker != RichListMarker::None )
			{
				isDocEmpty = false;
				break;
			}
		}
		if( isDocEmpty ) {
			const QColor textCol = palette().color(QPalette::Text);
			QRectF phRect;
			if( m_pageColumnsEnabled && !m_pageRects.isEmpty() ) {
				const QRectF &pr = m_pageRects.first();
				phRect = QRectF(
					pr.left() + m_pageMargins.left(),
					pr.top() + m_pageMargins.top(),
					qMax(40.0, pr.width() - m_pageMargins.left() - m_pageMargins.right()),
					qMax(40.0, pr.height() - m_pageMargins.top() - m_pageMargins.bottom()));
			} else {
				const qreal availW = qMax(40.0, static_cast<qreal>(viewport()->width()) / scale - m_margin * 2.0);
				const qreal availH = qMax(40.0, static_cast<qreal>(viewport()->height()) / scale - m_margin * 2.0);
				phRect = QRectF(m_margin, m_margin, availW, availH);
			}
			QColor phCol = palette().color(QPalette::PlaceholderText);
			if( !phCol.isValid() || phCol == textCol ) {
				phCol = textCol;
				phCol.setAlpha(128);
			}
			p.save();
			p.setFont(font());
			p.setPen(phCol);
			p.drawText(phRect, Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, m_placeholderText);
			p.restore();
		}
	}

	if( !m_blocks.empty() ) {
		//	選択範囲ハイライト描画（通常ブロックはテキストの背面に描画）
		if( hasSelection() ) {
			const RichCursorPos s = (m_cursor < m_anchor) ? m_cursor : m_anchor;
			const RichCursorPos e = (m_cursor < m_anchor) ? m_anchor : m_cursor;
			QColor selCol = palette().color(hasFocus() ? QPalette::Active : QPalette::Inactive, QPalette::Highlight);
			selCol.setAlpha(hasFocus() ? 90 : 55);
			const int laidEnd = qMin(m_layoutState.nextIndex, static_cast<int>(m_blocks.size()));
			for( int bi = s.blockIndex; bi <= e.blockIndex && bi < laidEnd; ++bi ) {
				const RichBlock &blk = m_blocks[static_cast<size_t>(bi)];
				if( blk.table || blk.box || blk.keisen || blk.maxY < visTop || blk.minY > visBottom )
					continue;
				const int totalLen = static_cast<int>(blk.displayText.size());
				const int from = (bi == s.blockIndex) ? qBound(0, s.charIndex, totalLen) : 0;
				const int to = (bi == e.blockIndex) ? qBound(from, e.charIndex, totalLen) : totalLen;
				drawTextBlockSelection(p, blk, from, to, selCol);
			}
		}

		const QColor textCol = palette().color(QPalette::Text);
		const QColor sepCol = isDark ? QColor(0x4A, 0x4A, 0x52) : QColor(0xCC, 0xCC, 0xCC);
		const QColor baseBg = palette().color(QPalette::Base);
		const QFont baseFont = font();
		const size_t laidEnd = static_cast<size_t>(qMin(m_layoutState.nextIndex, static_cast<int>(m_blocks.size())));
		const bool monotonicY = !m_pageColumnsEnabled && m_layoutRects.isEmpty();
		const size_t drawStart = monotonicY ? firstBlockIndexNearY(visTop, 64.0) : 0;
		for( size_t bi = drawStart; bi < laidEnd; ++bi ) {
			const RichBlock &blk = m_blocks[bi];
			if( monotonicY && blk.maxY >= blk.minY && blk.minY > visBottom + 64.0 )
				break;
			drawRichBlock(p, blk, textCol, sepCol, baseBg, isDark, visTop, visBottom, baseFont);
		}
		//	画面外の大きな画像キャッシュを解放し、ズーム反復時のメモリ増加を抑制する（キャレット点滅の小矩形再描画時はスキップ）
		if( event->rect().height() > 64 ) {
			for( size_t bi = 0; bi < laidEnd; ++bi ) {
				const RichBlock &blk = m_blocks[bi];
				if( !blk.cachedPixmap.isNull()
					&& (blk.cachedPixmap.width() * blk.cachedPixmap.height() > 256 * 256)
					&& (blk.maxY < visTop - 2000.0 || blk.minY > visBottom + 2000.0) )
				{
					blk.cachedPixmap = QPixmap();
					blk.cachedPixmapSize = QSize();
				}
			}
		}

		//	テーブルセル内・BOX 内の選択範囲ハイライト（セル背景・BOX 背景に隠れないよう半透明で前面描画）
		if( hasSelection() ) {
			const RichCursorPos s = (m_cursor < m_anchor) ? m_cursor : m_anchor;
			const RichCursorPos e = (m_cursor < m_anchor) ? m_anchor : m_cursor;
			QColor selCol = palette().color(hasFocus() ? QPalette::Active : QPalette::Inactive, QPalette::Highlight);
			selCol.setAlpha(hasFocus() ? 90 : 55);
			const int laidEndInt = static_cast<int>(laidEnd);
			for( int bi = s.blockIndex; bi <= e.blockIndex && bi < laidEndInt; ++bi ) {
				const RichBlock &blk = m_blocks[static_cast<size_t>(bi)];
				if( blk.maxY < visTop || blk.minY > visBottom )
					continue;
				if( blk.table && !blk.table->cells.empty() ) {
					const int nCells = static_cast<int>(blk.table->cells.size());
					const int subS = (bi == s.blockIndex && s.subIndex >= 0) ? qBound(0, s.subIndex, nCells - 1) : 0;
					const int subE = (bi == e.blockIndex && e.subIndex >= 0) ? qBound(subS, e.subIndex, nCells - 1) : (nCells - 1);
					for( int ci = subS; ci <= subE; ++ci ) {
						const RichTableCell &cell = blk.table->cells[static_cast<size_t>(ci)];
						if( !cell.layout )
							continue;
						const int totalLen = static_cast<int>(cell.displayText.size());
						const int from = (bi == s.blockIndex && ci == subS) ? qBound(0, s.charIndex, totalLen) : 0;
						const int to = (bi == e.blockIndex && ci == subE) ? qBound(from, e.charIndex, totalLen) : totalLen;
						if( from >= to )
							continue;
						const int lc = cell.layout->lineCount();
						for( int li = 0; li < lc; ++li ) {
							const QTextLine tl = cell.layout->lineAt(li);
							const int ls = tl.textStart();
							const int le = ls + tl.textLength();
							const int sf = qMax(from, ls);
							const int st = qMin(to, le);
							if( sf < st ) {
								const qreal x1 = cell.textPos.x() + tl.cursorToX(sf);
								const qreal x2 = cell.textPos.x() + tl.cursorToX(st);
								p.fillRect(QRectF(qMin(x1, x2), cell.textPos.y() + tl.position().y(), qAbs(x2 - x1), tl.height()), selCol);
							}
						}
					}
				} else if( blk.box ) {
					std::vector<const RichBlock *> leaves;
					collectBoxLeafBlocks(*blk.box, leaves);
					const int nLeaves = static_cast<int>(leaves.size());
					if( nLeaves > 0 ) {
						const int subS = (bi == s.blockIndex && s.subIndex >= 0) ? qBound(0, s.subIndex, nLeaves - 1) : 0;
						const int subE = (bi == e.blockIndex && e.subIndex >= 0) ? qBound(subS, e.subIndex, nLeaves - 1) : (nLeaves - 1);
						for( int si = subS; si <= subE; ++si ) {
							const RichBlock &leaf = *leaves[static_cast<size_t>(si)];
							const int totalLen = static_cast<int>(leaf.displayText.size());
							const int from = (bi == s.blockIndex && si == subS) ? qBound(0, s.charIndex, totalLen) : 0;
							const int to = (bi == e.blockIndex && si == subE) ? qBound(from, e.charIndex, totalLen) : totalLen;
							drawTextBlockSelection(p, leaf, from, to, selCol);
						}
					}
				} else if( blk.keisen && !blk.keisen->rawLines.isEmpty() && blk.imageRect.isValid() && blk.keisen->imgWidth > 0 && blk.keisen->imgHeight > 0 ) {
					const RichKeisenData &kd = *blk.keisen;
					const int nRows = static_cast<int>(kd.rawLines.size());
					const qreal sx = blk.imageRect.width() / static_cast<qreal>(kd.imgWidth);
					const qreal sy = blk.imageRect.height() / static_cast<qreal>(kd.imgHeight);
					const int subS = (bi == s.blockIndex && s.subIndex >= 0) ? qBound(0, s.subIndex, nRows - 1) : 0;
					const int subE = (bi == e.blockIndex && e.subIndex >= 0) ? qBound(subS, e.subIndex, nRows - 1) : (nRows - 1);
					for( int row = subS; row <= subE; ++row ) {
						if( row >= kd.lineCharX.size() || kd.lineCharX[row].isEmpty() )
							continue;
						const QVector<int> &cx = kd.lineCharX[row];
						const int maxIdx = static_cast<int>(cx.size()) - 1;
						const int from = (bi == s.blockIndex && row == subS) ? qBound(0, s.charIndex, maxIdx) : 0;
						const int to = (bi == e.blockIndex && row == subE) ? qBound(from, e.charIndex, maxIdx) : maxIdx;
						if( from >= to )
							continue;
						const qreal x1 = blk.imageRect.left() + cx[from] * sx;
						const qreal x2 = blk.imageRect.left() + cx[to] * sx;
						const qreal y = blk.imageRect.top() + row * kd.lineHeight * sy;
						const qreal h = qMax(8.0, kd.lineHeight * sy);
						p.fillRect(QRectF(qMin(x1, x2), y, qAbs(x2 - x1), h), selCol);
					}
				}
			}
		}

		const QColor fnSepCol = isDark ? QColor(0x66, 0x6A, 0x74) : QColor(0x99, 0x99, 0x99);
		for( const PageFootnoteArea &fa : m_pageFootnotes ) {
			if( fa.areaRect.bottom() < visTop || fa.areaRect.top() > visBottom )
				continue;
			p.save();
			p.setPen(QPen(fnSepCol, 1.0));
			p.drawLine(QPointF(fa.sepLineX1, fa.sepLineY), QPointF(fa.sepLineX2, fa.sepLineY));
			p.restore();
			for( const RichBlock &fb : fa.blocks )
				drawRichBlock(p, fb, textCol, sepCol, baseBg, isDark, visTop, visBottom, baseFont);
		}

		//	ドロップ位置インジケータ描画
		if( m_dropIndicatorVisible && m_dropIndicatorPos.isValid() ) {
			const QRectF dr = cursorLogicalRect(m_dropIndicatorPos);
			if( dr.isValid() && dr.bottom() >= visTop && dr.top() <= visBottom ) {
				const QColor dc = isDark ? QColor(0x60, 0xA5, 0xFA) : QColor(0x25, 0x63, 0xEB);
				p.fillRect(QRectF(dr.left(), dr.top(), 2.0, qMax(8.0, dr.height())), dc);
			}
		}
	}

	//	IME プリエディット描画 & テキストカーソル（キャレット）描画
	if( m_cursor.isValid() || m_blocks.empty() ) {
		const RichCursorPos caretPos = m_cursor.isValid() ? m_cursor : RichCursorPos{0, -1, 0};
		const QRectF cr = cursorLogicalRect(caretPos);
		if( cr.isValid() && cr.bottom() >= visTop && cr.top() <= visBottom ) {
			const qreal cx = cr.left();
			const qreal cy = cr.top();
			const qreal ch = qMax(8.0, cr.height());
			if( !m_preedit.isEmpty() && hasFocus() ) {
				const QFont preFont = cursorFontAt(caretPos);
				const QFontMetricsF pfm(preFont);
				const qreal preW = qMax(4.0, pfm.horizontalAdvance(m_preedit));
				const qreal preH = qMax(ch, pfm.height());
				const qreal baselineY = cy + pfm.ascent();
				p.save();
				p.setFont(preFont);
				p.fillRect(QRectF(cx, cy, preW + 2.0, preH), palette().base());

				//	まず全体をベース描画し、TextFormat 属性のある文節を上から強調描画（属性が部分的な IME でも文字欠けしない）
				const QColor textCol = palette().color(QPalette::Text);
				const QColor hlBg = palette().color(QPalette::Highlight);
				const QColor hlFg = palette().color(QPalette::HighlightedText);
				const qreal uly = cy + preH - 1.5;
				p.setPen(textCol);
				p.drawText(QPointF(cx, baselineY), m_preedit);
				p.setPen(QPen(textCol, 1.0, Qt::DashLine));
				p.drawLine(QPointF(cx, uly), QPointF(cx + preW, uly));

				for( const QInputMethodEvent::Attribute &attr : m_preeditAttrs ) {
					if( attr.type != QInputMethodEvent::TextFormat || attr.length <= 0 )
						continue;
					const int s = qBound(0, attr.start, static_cast<int>(m_preedit.size()));
					const int e = qBound(s, attr.start + attr.length, static_cast<int>(m_preedit.size()));
					if( e <= s )
						continue;
					const QTextCharFormat tf = attr.value.value<QTextCharFormat>();
					const qreal sx = cx + pfm.horizontalAdvance(m_preedit.left(s));
					const qreal sw = pfm.horizontalAdvance(m_preedit.mid(s, e - s));
					const bool hasBg = (tf.background().style() != Qt::NoBrush);
					if( hasBg ) {
						p.fillRect(QRectF(sx, cy, sw, preH), tf.background());
						p.setPen(tf.foreground().style() != Qt::NoBrush ? tf.foreground().color() : hlFg);
						p.drawText(QPointF(sx, baselineY), m_preedit.mid(s, e - s));
						p.setPen(QPen(hlBg, 2.0));
						p.drawLine(QPointF(sx, uly), QPointF(sx + sw, uly));
					} else if( tf.underlineStyle() != QTextCharFormat::NoUnderline ) {
						p.fillRect(QRectF(sx, cy, sw, preH), palette().base());
						p.setPen(tf.foreground().style() != Qt::NoBrush ? tf.foreground().color() : textCol);
						p.drawText(QPointF(sx, baselineY), m_preedit.mid(s, e - s));
						const bool thickUl = (tf.underlineStyle() == QTextCharFormat::SingleUnderline);
						p.setPen(QPen(textCol, thickUl ? 1.5 : 1.0, thickUl ? Qt::SolidLine : Qt::DashLine));
						p.drawLine(QPointF(sx, uly), QPointF(sx + sw, uly));
					}
				}

				//	プリエディット内キャレット
				if( m_caretVisible ) {
					const qreal pcx = cx + pfm.horizontalAdvance(m_preedit.left(qBound(0, m_preeditCursor, static_cast<int>(m_preedit.size()))));
					p.fillRect(QRectF(pcx, cy, 2.0, preH), QColor(0xE0, 0x20, 0x20));
				}
				p.restore();
			} else if( hasFocus() ) {
				if( m_caretVisible )
					p.fillRect(QRectF(cx, cy, 2.0, ch), QColor(0xE0, 0x20, 0x20));
			} else {
				const qreal w = qMax(4.0, QFontMetricsF(cursorFontAt(caretPos)).horizontalAdvance(QChar(' ')));
				const QColor ic = isDark ? QColor(0xFF, 0x60, 0x60, 110) : QColor(0xE8, 0x40, 0x40, 100);
				p.fillRect(QRectF(cx, cy, w, ch), ic);
			}
		}
	}
	p.restore();
}

void RichTextEdit::resizeEvent(QResizeEvent *event)
{
	QAbstractScrollArea::resizeEvent(event);
	if( m_layoutRects.isEmpty() || m_pageColumnsEnabled )
		relayout();
	else
		updateScrollBars();
}

void RichTextEdit::wheelEvent(QWheelEvent *event)
{
	const Qt::KeyboardModifiers mods = event->modifiers();
	if( (mods & Qt::ControlModifier) != 0 ) {
		const int delta = (event->angleDelta().y() != 0) ? event->angleDelta().y() : event->angleDelta().x();
		if( delta != 0 ) {
			if( (mods & Qt::ShiftModifier) != 0 ) {
				if( m_onFontSizeChange )
					m_onFontSizeChange(delta > 0 ? 1 : -1);
			} else {
				const int step = delta > 0 ? 10 : -10;
				if( m_onZoomChange )
					m_onZoomChange(step);
				else
					setZoomPercent(m_zoomPercent + step);
			}
		}
		event->accept();
		return;
	}
	QAbstractScrollArea::wheelEvent(event);
}

void RichTextEdit::changeEvent(QEvent *event)
{
	QAbstractScrollArea::changeEvent(event);
	if( event->type() == QEvent::FontChange )
		relayout();
}

namespace {
bool hitTestCheckboxInBlock(const RichBlock &blk, const QPointF &logPt, int &outSrcLine, bool &outChecked)
{
	if( blk.box ) {
		for( const RichBlock &hb : blk.box->headerBlocks ) {
			if( hitTestCheckboxInBlock(hb, logPt, outSrcLine, outChecked) )
				return true;
		}
		for( const auto &col : blk.box->children ) {
			for( const RichBlock &cb : col ) {
				if( hitTestCheckboxInBlock(cb, logPt, outSrcLine, outChecked) )
					return true;
			}
		}
		return false;
	}
	if( blk.blockStyle.listMarker == RichListMarker::CheckboxUnchecked
		|| blk.blockStyle.listMarker == RichListMarker::CheckboxChecked )
	{
		if( blk.srcStartLine >= 0 && blk.markerRect.isValid()
			&& blk.markerRect.adjusted(-4.0, -4.0, 4.0, 4.0).contains(logPt) )
		{
			outSrcLine = blk.srcStartLine;
			outChecked = (blk.blockStyle.listMarker == RichListMarker::CheckboxChecked);
			return true;
		}
	}
	return false;
}

QString findLinkInSpans(const std::vector<RichInlineSpan> &spans, int charIdx)
{
	for( const RichInlineSpan &sp : spans ) {
		if( !sp.style.linkHref.isEmpty() && charIdx >= sp.start && charIdx < sp.start + sp.length )
			return sp.style.linkHref;
	}
	return QString();
}

QString hitTestLinkInBlock(const RichBlock &blk, const QPointF &logPt)
{
	if( blk.box ) {
		for( const RichBlock &hb : blk.box->headerBlocks ) {
			const QString href = hitTestLinkInBlock(hb, logPt);
			if( !href.isEmpty() )
				return href;
		}
		for( const auto &col : blk.box->children ) {
			for( const RichBlock &cb : col ) {
				const QString href = hitTestLinkInBlock(cb, logPt);
				if( !href.isEmpty() )
					return href;
			}
		}
		return QString();
	}

	if( blk.table ) {
		for( const RichTableCell &cell : blk.table->cells ) {
			if( cell.spans.empty() || !cell.layout || !cell.cellRect.contains(logPt) )
				continue;
			const QPointF localPt = logPt - cell.textPos;
			for( int li = 0; li < cell.layout->lineCount(); ++li ) {
				const QTextLine tl = cell.layout->lineAt(li);
				if( !tl.naturalTextRect().contains(localPt) )
					continue;
				const int ci = tl.xToCursor(localPt.x(), QTextLine::CursorOnCharacter);
				const QString href = findLinkInSpans(cell.spans, ci);
				if( !href.isEmpty() )
					return href;
			}
		}
		return QString();
	}

	if( blk.spans.empty() || blk.maxY < blk.minY || logPt.y() < blk.minY - 2.0 || logPt.y() > blk.maxY + 2.0 )
		return QString();

	if( !blk.lineLayouts.empty() ) {
		int fallbackOff = 0;
		for( size_t li = 0; li < blk.lineLayouts.size(); ++li ) {
			const auto &ll = blk.lineLayouts[li];
			if( !ll || ll->lineCount() <= 0 )
				continue;
			const int charOff = (li < static_cast<size_t>(blk.lineLayoutStarts.size()))
				? blk.lineLayoutStarts[static_cast<qsizetype>(li)]
				: fallbackOff;
			const QTextLine tl = ll->lineAt(0);
			if( tl.naturalTextRect().contains(logPt) ) {
				const int localCh = tl.xToCursor(logPt.x(), QTextLine::CursorOnCharacter);
				const QString href = findLinkInSpans(blk.spans, charOff + localCh);
				if( !href.isEmpty() )
					return href;
			}
			fallbackOff = charOff + static_cast<int>(ll->text().size());
		}
		return QString();
	}

	if( blk.layout ) {
		for( int li = 0; li < blk.layout->lineCount(); ++li ) {
			const QTextLine tl = blk.layout->lineAt(li);
			if( !tl.naturalTextRect().contains(logPt) )
				continue;
			const int ci = tl.xToCursor(logPt.x(), QTextLine::CursorOnCharacter);
			const QString href = findLinkInSpans(blk.spans, ci);
			if( !href.isEmpty() )
				return href;
		}
	}
	return QString();
}
} // namespace

size_t RichTextEdit::firstBlockIndexNearY(qreal y, qreal pad) const
{
	const size_t laidEnd = static_cast<size_t>(qMin(m_layoutState.nextIndex, static_cast<int>(m_blocks.size())));
	if( laidEnd == 0 || m_pageColumnsEnabled || !m_layoutRects.isEmpty() )
		return 0;
	const qreal target = y - pad;
	auto it = std::lower_bound(
		m_blocks.begin(),
		m_blocks.begin() + static_cast<std::ptrdiff_t>(laidEnd),
		target,
		[](const RichBlock &blk, qreal val) {
			return blk.maxY < val;
		});
	size_t idx = static_cast<size_t>(it - m_blocks.begin());
	return (idx > 2) ? (idx - 2) : 0;
}

bool RichTextEdit::hitTestCheckboxAt(const QPointF &logPt, int &outSrcLine, bool &outChecked) const
{
	const size_t laidEnd = static_cast<size_t>(qMin(m_layoutState.nextIndex, static_cast<int>(m_blocks.size())));
	const bool monotonicY = !m_pageColumnsEnabled && m_layoutRects.isEmpty();
	const size_t startBi = monotonicY ? firstBlockIndexNearY(logPt.y(), 12.0) : 0;
	for( size_t bi = startBi; bi < laidEnd; ++bi ) {
		const RichBlock &blk = m_blocks[bi];
		if( monotonicY && blk.maxY >= blk.minY && blk.minY > logPt.y() + 12.0 )
			break;
		if( blk.maxY < blk.minY || logPt.y() < blk.minY - 6.0 || logPt.y() > blk.maxY + 6.0 )
			continue;
		if( hitTestCheckboxInBlock(blk, logPt, outSrcLine, outChecked) )
			return true;
	}
	return false;
}

QString RichTextEdit::linkHrefAtLogicalPos(const QPointF &logPt) const
{
	const size_t laidEnd = static_cast<size_t>(qMin(m_layoutState.nextIndex, static_cast<int>(m_blocks.size())));
	const bool monotonicY = !m_pageColumnsEnabled && m_layoutRects.isEmpty();
	const size_t startBi = monotonicY ? firstBlockIndexNearY(logPt.y(), 12.0) : 0;
	for( size_t bi = startBi; bi < laidEnd; ++bi ) {
		const RichBlock &blk = m_blocks[bi];
		if( monotonicY && blk.maxY >= blk.minY && blk.minY > logPt.y() + 12.0 )
			break;
		if( blk.maxY < blk.minY || logPt.y() < blk.minY - 4.0 || logPt.y() > blk.maxY + 4.0 )
			continue;
		const QString href = hitTestLinkInBlock(blk, logPt);
		if( !href.isEmpty() )
			return href;
	}
	for( const PageFootnoteArea &fa : m_pageFootnotes ) {
		if( !fa.areaRect.contains(logPt) )
			continue;
		for( const RichBlock &fb : fa.blocks ) {
			const QString href = hitTestLinkInBlock(fb, logPt);
			if( !href.isEmpty() )
				return href;
		}
	}
	return QString();
}

void RichTextEdit::onLinkClicked(const QString &href)
{
	Q_UNUSED(href);
}

void RichTextEdit::onTextDropped(const RichCursorPos &dropPos, const QString &text, bool isMoveFromSelf,
                                 const RichCursorPos &dragStart, const RichCursorPos &dragEnd)
{
	Q_UNUSED(dropPos);
	Q_UNUSED(text);
	Q_UNUSED(isMoveFromSelf);
	Q_UNUSED(dragStart);
	Q_UNUSED(dragEnd);
}

void RichTextEdit::onDraggedOutMove(const RichCursorPos &dragStart, const RichCursorPos &dragEnd)
{
	Q_UNUSED(dragStart);
	Q_UNUSED(dragEnd);
}

void RichTextEdit::onImeCommit(const QString &commit, int replacementStart, int replacementLength)
{
	Q_UNUSED(commit);
	Q_UNUSED(replacementStart);
	Q_UNUSED(replacementLength);
}

QFont RichTextEdit::cursorFontAt(const RichCursorPos &pos) const
{
	QFont f = font();
	if( pos.isValid() && pos.blockIndex >= 0 && pos.blockIndex < static_cast<int>(m_blocks.size()) ) {
		const RichBlock &blk = m_blocks[static_cast<size_t>(pos.blockIndex)];
		if( blk.table && pos.subIndex >= 0 && pos.subIndex < static_cast<int>(blk.table->cells.size()) ) {
			const RichTableCell &cell = blk.table->cells[static_cast<size_t>(pos.subIndex)];
			if( cell.layout )
				return cell.layout->font();
			if( cell.baseCharStyle.fontPointSize > 0.0 )
				f.setPointSizeF(cell.baseCharStyle.fontPointSize);
			if( cell.baseCharStyle.bold )
				f.setBold(true);
			return f;
		}
		if( blk.box && pos.subIndex >= 0 ) {
			if( const RichBlock *leaf = boxLeafBlockAt(blk, pos.subIndex) ) {
				if( leaf->layout )
					return leaf->layout->font();
				if( leaf->baseCharStyle.fontPointSize > 0.0 )
					f.setPointSizeF(leaf->baseCharStyle.fontPointSize);
				return f;
			}
		}
		if( blk.keisen ) {
			QFont kf = resolveMonospaceFont(f.pointSizeF() > 0.0 ? f.pointSizeF() * 1.2 : 12.0);
			return kf;
		}
		if( blk.layout )
			f = blk.layout->font();
		else if( blk.baseCharStyle.fontPointSize > 0.0 )
			f.setPointSizeF(blk.baseCharStyle.fontPointSize);
	}
	return f;
}

void RichTextEdit::updateImeCursor() const
{
	if( QInputMethod *im = QGuiApplication::inputMethod() )
		im->update(Qt::ImCursorRectangle | Qt::ImAnchorRectangle | Qt::ImCursorPosition | Qt::ImSurroundingText);
}

void RichTextEdit::updateCaretViewportRect() const
{
	if( !viewport() )
		return;
	const RichCursorPos caretPos = m_cursor.isValid() ? m_cursor : RichCursorPos{0, -1, 0};
	const QRectF cr = cursorLogicalRect(caretPos);
	if( !cr.isValid() ) {
		viewport()->update();
		return;
	}
	const qreal scale = zoomScale();
	const qreal scrollX = horizontalScrollBar() ? static_cast<qreal>(horizontalScrollBar()->value()) : 0.0;
	const qreal scrollY = verticalScrollBar() ? static_cast<qreal>(verticalScrollBar()->value()) : 0.0;
	qreal lw = 4.0;
	qreal lh = qMax(8.0, cr.height());
	if( !m_preedit.isEmpty() ) {
		const QFontMetricsF pfm(cursorFontAt(caretPos));
		lw = qMax(lw, pfm.horizontalAdvance(m_preedit) + 6.0);
		lh = qMax(lh, pfm.height());
	} else if( !hasFocus() ) {
		lw = qMax(6.0, QFontMetricsF(cursorFontAt(caretPos)).horizontalAdvance(QChar(' ')) + 4.0);
	}
	const QRect vpRect(
		static_cast<int>(std::floor(cr.left() * scale - scrollX)) - 4,
		static_cast<int>(std::floor(cr.top() * scale - scrollY)) - 4,
		static_cast<int>(std::ceil(lw * scale)) + 8,
		static_cast<int>(std::ceil(lh * scale)) + 8);
	const QRect clipped = vpRect.intersected(viewport()->rect());
	if( !clipped.isEmpty() )
		viewport()->update(clipped);
}

bool RichTextEdit::isLogicalPosInSelection(const QPointF &logPt) const
{
	if( !hasSelection() || m_blocks.empty() )
		return false;
	RichCursorPos a = m_anchor;
	RichCursorPos b = m_cursor;
	if( b < a )
		std::swap(a, b);
	const RichCursorPos hit = hitTestLogicalPos(logPt);
	if( !hit.isValid() || hit < a || !(hit < b) )
		return false;
	if( hit.blockIndex < 0 || hit.blockIndex >= static_cast<int>(m_blocks.size())
		|| hit.blockIndex >= m_layoutState.nextIndex )
		return false;

	auto pointInTextBlockSel = [&](const RichBlock &blk, int from, int to) -> bool {
		if( from >= to )
			return false;
		if( !blk.lineLayouts.empty() ) {
			int fallbackOff = 0;
			for( size_t li = 0; li < blk.lineLayouts.size(); ++li ) {
				const auto &ll = blk.lineLayouts[li];
				if( !ll || ll->lineCount() <= 0 )
					continue;
				const int charOff = (li < static_cast<size_t>(blk.lineLayoutStarts.size()))
					? blk.lineLayoutStarts[static_cast<qsizetype>(li)]
					: fallbackOff;
				const int lineLen = static_cast<int>(ll->text().size());
				const int sf = qMax(from, charOff) - charOff;
				const int st = qMin(to, charOff + lineLen) - charOff;
				if( sf < st ) {
					const QTextLine tl = ll->lineAt(0);
					const qreal x1 = tl.cursorToX(sf);
					const qreal x2 = tl.cursorToX(st);
					const QRectF r(qMin(x1, x2), tl.position().y(), qAbs(x2 - x1), tl.height());
					if( r.adjusted(-2.0, -2.0, 2.0, 2.0).contains(logPt) )
						return true;
				}
				fallbackOff = charOff + lineLen;
			}
			return false;
		}
		if( blk.layout ) {
			const int lc = blk.layout->lineCount();
			for( int li = 0; li < lc; ++li ) {
				const QTextLine tl = blk.layout->lineAt(li);
				const int ls = tl.textStart();
				const int le = ls + tl.textLength();
				const int sf = qMax(from, ls);
				const int st = qMin(to, le);
				if( sf < st ) {
					const qreal x1 = tl.cursorToX(sf);
					const qreal x2 = tl.cursorToX(st);
					const QRectF r(qMin(x1, x2), tl.position().y(), qAbs(x2 - x1), tl.height());
					if( r.adjusted(-2.0, -2.0, 2.0, 2.0).contains(logPt) )
						return true;
				}
			}
		}
		return false;
	};

	const RichBlock &blk = m_blocks[static_cast<size_t>(hit.blockIndex)];
	if( blk.table && hit.subIndex >= 0 && hit.subIndex < static_cast<int>(blk.table->cells.size()) ) {
		const RichTableCell &cell = blk.table->cells[static_cast<size_t>(hit.subIndex)];
		if( !cell.cellRect.contains(logPt) || !cell.layout )
			return false;
		const int len = static_cast<int>(cell.displayText.size());
		const int from = (hit.blockIndex == a.blockIndex && hit.subIndex == a.subIndex) ? a.charIndex : 0;
		const int to = (hit.blockIndex == b.blockIndex && hit.subIndex == b.subIndex) ? b.charIndex : len;
		if( from >= to )
			return false;
		const QPointF localPt = logPt - cell.textPos;
		const int lc = cell.layout->lineCount();
		for( int li = 0; li < lc; ++li ) {
			const QTextLine tl = cell.layout->lineAt(li);
			const int ls = tl.textStart();
			const int le = ls + tl.textLength();
			const int sf = qMax(from, ls);
			const int st = qMin(to, le);
			if( sf < st ) {
				const qreal x1 = tl.cursorToX(sf);
				const qreal x2 = tl.cursorToX(st);
				const QRectF r(qMin(x1, x2), tl.position().y(), qAbs(x2 - x1), tl.height());
				if( r.adjusted(-2.0, -2.0, 2.0, 2.0).contains(localPt) )
					return true;
			}
		}
		return false;
	}
	if( blk.box && hit.subIndex >= 0 ) {
		if( const RichBlock *leaf = boxLeafBlockAt(blk, hit.subIndex) ) {
			const int len = static_cast<int>(leaf->displayText.size());
			const int from = (hit.blockIndex == a.blockIndex && hit.subIndex == a.subIndex) ? a.charIndex : 0;
			const int to = (hit.blockIndex == b.blockIndex && hit.subIndex == b.subIndex) ? b.charIndex : len;
			return pointInTextBlockSel(*leaf, from, to);
		}
		return false;
	}
	if( blk.keisen && !blk.keisen->rawLines.isEmpty() && blk.imageRect.isValid()
		&& blk.keisen->imgWidth > 0 && blk.keisen->imgHeight > 0
		&& hit.subIndex >= 0 && hit.subIndex < blk.keisen->rawLines.size() )
	{
		const RichKeisenData &kd = *blk.keisen;
		const int row = hit.subIndex;
		const int len = static_cast<int>(kd.rawLines[row].size());
		const int from = (hit.blockIndex == a.blockIndex && row == a.subIndex) ? a.charIndex : 0;
		const int to = (hit.blockIndex == b.blockIndex && row == b.subIndex) ? b.charIndex : len;
		if( from >= to || row >= kd.lineCharX.size() || kd.lineCharX[row].isEmpty() )
			return false;
		const qreal sx = blk.imageRect.width() / static_cast<qreal>(kd.imgWidth);
		const qreal sy = blk.imageRect.height() / static_cast<qreal>(kd.imgHeight);
		const int maxIdx = static_cast<int>(kd.lineCharX[row].size()) - 1;
		const qreal x1 = blk.imageRect.left() + kd.lineCharX[row][qBound(0, from, maxIdx)] * sx;
		const qreal x2 = blk.imageRect.left() + kd.lineCharX[row][qBound(0, to, maxIdx)] * sx;
		const qreal y1 = blk.imageRect.top() + row * kd.lineHeight * sy;
		const QRectF r(qMin(x1, x2), y1, qAbs(x2 - x1), qMax(10.0, kd.lineHeight * sy));
		return r.adjusted(-2.0, -2.0, 2.0, 2.0).contains(logPt);
	}
	const int len = static_cast<int>(blk.displayText.size());
	const int from = (hit.blockIndex == a.blockIndex) ? a.charIndex : 0;
	const int to = (hit.blockIndex == b.blockIndex) ? b.charIndex : len;
	return pointInTextBlockSel(blk, from, to);
}

bool RichTextEdit::isPointOverContent(const QPointF &logPt) const
{
	const size_t laidEnd = static_cast<size_t>(qMin(m_layoutState.nextIndex, static_cast<int>(m_blocks.size())));
	const bool monotonicY = !m_pageColumnsEnabled && m_layoutRects.isEmpty();
	const size_t startBi = monotonicY ? firstBlockIndexNearY(logPt.y(), 12.0) : 0;
	for( size_t bi = startBi; bi < laidEnd; ++bi ) {
		const RichBlock &blk = m_blocks[bi];
		if( monotonicY && blk.maxY >= blk.minY && blk.minY > logPt.y() + 12.0 )
			break;
		if( blk.maxY < blk.minY || logPt.y() < blk.minY - 3.0 || logPt.y() > blk.maxY + 3.0 )
			continue;
		if( !blk.image.isNull() && blk.imageRect.isValid() && blk.imageRect.contains(logPt) )
			return true;
		if( blk.box && blk.box->boxRect.isValid() && blk.box->boxRect.contains(logPt) )
			return true;
		if( blk.table && blk.table->tableRect.isValid() && blk.table->tableRect.contains(logPt) )
			return true;
		if( blk.displayText.isEmpty() )
			continue;
		if( !blk.lineLayouts.empty() ) {
			for( const auto &ll : blk.lineLayouts ) {
				if( !ll || ll->lineCount() <= 0 )
					continue;
				const QTextLine tl = ll->lineAt(0);
				const QRectF lr(tl.position().x(), tl.position().y(), qMax(8.0, tl.naturalTextWidth()), tl.height());
				if( lr.adjusted(-4.0, -2.0, 4.0, 2.0).contains(logPt) )
					return true;
			}
		} else if( blk.layout ) {
			const int lc = blk.layout->lineCount();
			for( int li = 0; li < lc; ++li ) {
				const QTextLine tl = blk.layout->lineAt(li);
				const QRectF lr(tl.position().x(), tl.position().y(), qMax(8.0, tl.naturalTextWidth()), tl.height());
				if( lr.adjusted(-4.0, -2.0, 4.0, 2.0).contains(logPt) )
					return true;
			}
		}
	}
	for( const PageFootnoteArea &fa : m_pageFootnotes ) {
		if( fa.areaRect.isValid() && fa.areaRect.contains(logPt) )
			return true;
	}
	return false;
}

namespace {
bool richHasLocalFileUrls(const QMimeData *md)
{
	if( !md || !md->hasUrls() )
		return false;
	for( const QUrl &u : md->urls() ) {
		if( u.isLocalFile() )
			return true;
	}
	return false;
}
}	//	namespace

namespace {
int prevCodePointPos(const QString &s, int pos)
{
	if( pos <= 0 )
		return 0;
	--pos;
	if( pos > 0 && s.at(pos).isLowSurrogate() && s.at(pos - 1).isHighSurrogate() )
		--pos;
	return pos;
}

int nextCodePointPos(const QString &s, int pos)
{
	const int len = static_cast<int>(s.size());
	if( pos >= len )
		return len;
	if( pos + 1 < len && s.at(pos).isHighSurrogate() && s.at(pos + 1).isLowSurrogate() )
		return pos + 2;
	return pos + 1;
}

uint codePointAt(const QString &s, int pos)
{
	const int len = static_cast<int>(s.size());
	if( pos < 0 || pos >= len )
		return 0;
	const QChar ch = s.at(pos);
	if( ch.isHighSurrogate() && pos + 1 < len && s.at(pos + 1).isLowSurrogate() )
		return QChar::surrogateToUcs4(ch, s.at(pos + 1));
	return ch.unicode();
}

int richWordClass(uint cp)
{
	if( cp == 0x3000 || QChar::isSpace(cp) )
		return 0;	//	Whitespace
	if( (cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || cp == '_'
		|| (cp >= 0xFF10 && cp <= 0xFF19) || (cp >= 0xFF21 && cp <= 0xFF3A) || (cp >= 0xFF41 && cp <= 0xFF5A) )
		return 1;	//	Alphanumeric / underscore
	if( cp >= 0x3041 && cp <= 0x309F )
		return 2;	//	Hiragana
	if( (cp >= 0x30A0 && cp <= 0x30FF) || (cp >= 0x31F0 && cp <= 0x31FF) || (cp >= 0xFF66 && cp <= 0xFF9F) )
		return 3;	//	Katakana
	if( (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0x3400 && cp <= 0x4DBF)
		|| (cp >= 0xF900 && cp <= 0xFAFF) || cp == 0x3005 )
		return 4;	//	Kanji
	if( QChar::isLetterOrNumber(cp) )
		return 1;
	return 5;		//	Symbols / punctuation
}

int findWordLeftPos(const QString &s, int pos)
{
	int i = qBound(0, pos, static_cast<int>(s.size()));
	//	直前の空白をスキップ
	while( i > 0 ) {
		const int p = prevCodePointPos(s, i);
		if( richWordClass(codePointAt(s, p)) != 0 )
			break;
		i = p;
	}
	if( i <= 0 )
		return 0;
	const int cls = richWordClass(codePointAt(s, prevCodePointPos(s, i)));
	while( i > 0 ) {
		const int p = prevCodePointPos(s, i);
		if( richWordClass(codePointAt(s, p)) != cls )
			break;
		i = p;
	}
	return i;
}

int findWordRightPos(const QString &s, int pos)
{
	const int len = static_cast<int>(s.size());
	int i = qBound(0, pos, len);
	if( i >= len )
		return len;
	const int cls = richWordClass(codePointAt(s, i));
	if( cls != 0 ) {
		while( i < len && richWordClass(codePointAt(s, i)) == cls )
			i = nextCodePointPos(s, i);
	}
	//	後続の空白をスキップして次の単語先頭へ
	while( i < len && richWordClass(codePointAt(s, i)) == 0 )
		i = nextCodePointPos(s, i);
	return i;
}

void findWordBoundsAt(const QString &s, int pos, int &outStart, int &outEnd)
{
	const int len = static_cast<int>(s.size());
	if( len <= 0 ) {
		outStart = 0;
		outEnd = 0;
		return;
	}
	int i = qBound(0, pos, len);
	if( i >= len )
		i = prevCodePointPos(s, len);
	const int cls = richWordClass(codePointAt(s, i));
	int st = i;
	while( st > 0 ) {
		const int p = prevCodePointPos(s, st);
		if( richWordClass(codePointAt(s, p)) != cls )
			break;
		st = p;
	}
	int ed = nextCodePointPos(s, i);
	while( ed < len ) {
		if( richWordClass(codePointAt(s, ed)) != cls )
			break;
		ed = nextCodePointPos(s, ed);
	}
	outStart = st;
	outEnd = ed;
}
}	//	namespace

void RichTextEdit::mousePressEvent(QMouseEvent *event)
{
	m_pressedCheckboxLine = -1;
	m_pressedLinkHref.clear();
	m_wordDragging = false;
	m_dragPending = false;
	m_panning = false;
	m_panMoved = false;
	if( event->button() == Qt::LeftButton ) {
		setFocus(Qt::MouseFocusReason);
		if( m_blocks.empty() ) {
			m_draggingSelection = false;
			m_caretVisible = true;
			if( m_caretTimer )
				m_caretTimer->start();
			if( viewport() )
				viewport()->update();
			event->accept();
			return;
		}
		const QPointF logPt = viewportToLogical(event->position());
		int cbLine = -1;
		bool cbChecked = false;
		if( hitTestCheckboxAt(logPt, cbLine, cbChecked) ) {
			m_pressedCheckboxLine = cbLine;
			m_pressedCheckboxChecked = cbChecked;
			m_draggingSelection = false;
			event->accept();
			return;
		}
		const QString href = linkHrefAtLogicalPos(logPt);
		const bool keepAnc = (event->modifiers() & Qt::ShiftModifier) != 0 && m_anchor.isValid();
		const RichCursorPos hit = hitTestLogicalPos(logPt);
		if( !keepAnc && href.isEmpty() && isLogicalPosInSelection(logPt) ) {
			m_dragPending = true;
			m_dragStartVpPos = event->position();
			m_dragClickPos = hit;
			m_draggingSelection = false;
			event->accept();
			return;
		}
		if( !keepAnc && href.isEmpty() && !isPointOverContent(logPt) ) {
			m_panning = true;
			m_panMoved = false;
			m_panStartVpPos = event->position();
			m_panStartScrollX = horizontalScrollBar() ? horizontalScrollBar()->value() : 0;
			m_panStartScrollY = verticalScrollBar() ? verticalScrollBar()->value() : 0;
			m_draggingSelection = false;
			if( viewport() )
				viewport()->setCursor(Qt::ClosedHandCursor);
			event->accept();
			return;
		}
		if( !href.isEmpty() ) {
			m_pressedLinkHref = href;
			m_pressedLinkVpPos = event->position();
		}
		setRichCursor(hit, keepAnc, false);
		m_draggingSelection = true;
		event->accept();
		return;
	}
	QAbstractScrollArea::mousePressEvent(event);
}

void RichTextEdit::mouseDoubleClickEvent(QMouseEvent *event)
{
	m_pressedCheckboxLine = -1;
	m_pressedLinkHref.clear();
	m_wordDragging = false;
	if( event->button() == Qt::LeftButton ) {
		setFocus(Qt::MouseFocusReason);
		if( m_blocks.empty() ) {
			m_draggingSelection = false;
			m_caretVisible = true;
			if( m_caretTimer )
				m_caretTimer->start();
			if( viewport() )
				viewport()->update();
			event->accept();
			return;
		}
		const QPointF logPt = viewportToLogical(event->position());
		int cbLine = -1;
		bool cbChecked = false;
		if( hitTestCheckboxAt(logPt, cbLine, cbChecked) ) {
			event->accept();
			return;
		}
		const RichCursorPos hit = hitTestLogicalPos(logPt);
		if( const QString *txtPtr = cursorTextAt(hit) ) {
			int wStart = hit.charIndex;
			int wEnd = hit.charIndex;
			findWordBoundsAt(*txtPtr, hit.charIndex, wStart, wEnd);
			m_wordAnchorStart = RichCursorPos{hit.blockIndex, hit.subIndex, wStart};
			m_wordAnchorEnd = RichCursorPos{hit.blockIndex, hit.subIndex, wEnd};
			setRichSelection(m_wordAnchorStart, m_wordAnchorEnd, false);
			m_draggingSelection = true;
			m_wordDragging = true;
		}
		event->accept();
		return;
	}
	QAbstractScrollArea::mouseDoubleClickEvent(event);
}

void RichTextEdit::mouseMoveEvent(QMouseEvent *event)
{
	if( m_panning && (event->buttons() & Qt::LeftButton) != 0 ) {
		const QPointF delta = event->position() - m_panStartVpPos;
		if( delta.manhattanLength() >= 3.0 )
			m_panMoved = true;
		if( QScrollBar *hsb = horizontalScrollBar() )
			hsb->setValue(qBound(hsb->minimum(), m_panStartScrollX - qRound(delta.x()), hsb->maximum()));
		if( QScrollBar *vsb = verticalScrollBar() )
			vsb->setValue(qBound(vsb->minimum(), m_panStartScrollY - qRound(delta.y()), vsb->maximum()));
		event->accept();
		return;
	}
	if( m_dragPending && (event->buttons() & Qt::LeftButton) != 0 ) {
		if( (event->position() - m_dragStartVpPos).manhattanLength() >= QApplication::startDragDistance() ) {
			m_dragPending = false;
			const QString draggedText = selectedText();
			if( !draggedText.isEmpty() ) {
				RichCursorPos selS = m_anchor;
				RichCursorPos selE = m_cursor;
				if( selE < selS )
					std::swap(selS, selE);
				QPointer<RichTextEdit> guard(this);
				auto *drag = new QDrag(this);
				auto *mime = new QMimeData();
				mime->setText(draggedText);
				drag->setMimeData(mime);
				m_dragOriginSelf = true;
				m_dragHandledInSelf = false;
				m_dragSrcStart = selS;
				m_dragSrcEnd = selE;
				const Qt::DropActions allowed = canDropText()
					? (Qt::CopyAction | Qt::MoveAction)
					: Qt::CopyAction;
				const Qt::DropAction defaultAct = canDropText() ? Qt::MoveAction : Qt::CopyAction;
				const Qt::DropAction action = drag->exec(allowed, defaultAct);
				if( !guard )
					return;
				const bool handledInSelf = m_dragHandledInSelf;
				m_dragOriginSelf = false;
				m_dragHandledInSelf = false;
				m_dropIndicatorVisible = false;
				if( action == Qt::MoveAction && !handledInSelf )
					onDraggedOutMove(selS, selE);
				if( viewport() ) {
					viewport()->setCursor(Qt::IBeamCursor);
					viewport()->update();
				}
			}
		}
		event->accept();
		return;
	}
	if( m_draggingSelection && (event->buttons() & Qt::LeftButton) != 0 && !m_blocks.empty() ) {
		const QPointF logPt = viewportToLogical(event->position());
		const RichCursorPos hit = hitTestLogicalPos(logPt);
		if( m_wordDragging ) {
			if( const QString *txtPtr = cursorTextAt(hit) ) {
				int wStart = hit.charIndex;
				int wEnd = hit.charIndex;
				findWordBoundsAt(*txtPtr, hit.charIndex, wStart, wEnd);
				const RichCursorPos hitStart{hit.blockIndex, hit.subIndex, wStart};
				const RichCursorPos hitEnd{hit.blockIndex, hit.subIndex, wEnd};
				if( hitStart < m_wordAnchorStart )
					setRichSelection(m_wordAnchorEnd, hitStart, true);
				else
					setRichSelection(m_wordAnchorStart, hitEnd, true);
			}
		} else {
			setRichCursor(hit, true, true);
		}
		event->accept();
		return;
	}
	if( !m_blocks.empty() && viewport() ) {
		const QPointF logPt = viewportToLogical(event->position());
		int cbLine = -1;
		bool cbChecked = false;
		const bool onCb = hitTestCheckboxAt(logPt, cbLine, cbChecked);
		const QString href = onCb ? QString() : linkHrefAtLogicalPos(logPt);
		if( onCb || !href.isEmpty() )
			viewport()->setCursor(Qt::PointingHandCursor);
		else if( isLogicalPosInSelection(logPt) )
			viewport()->setCursor(Qt::ArrowCursor);
		else if( isPointOverContent(logPt) )
			viewport()->setCursor(Qt::IBeamCursor);
		else
			viewport()->setCursor(Qt::OpenHandCursor);
		if( href != m_hoveredLinkHref ) {
			m_hoveredLinkHref = href;
			if( m_onLinkHovered )
				m_onLinkHovered(m_hoveredLinkHref);
		}
	}
	QAbstractScrollArea::mouseMoveEvent(event);
}

void RichTextEdit::mouseReleaseEvent(QMouseEvent *event)
{
	if( event->button() == Qt::LeftButton && m_panning ) {
		const bool moved = m_panMoved;
		m_panning = false;
		m_panMoved = false;
		const QPointF logPt = viewportToLogical(event->position());
		if( !moved && !m_blocks.empty() )
			setRichCursor(hitTestLogicalPos(logPt), false, false);
		if( viewport() )
			viewport()->setCursor(isPointOverContent(logPt) ? Qt::IBeamCursor : Qt::OpenHandCursor);
		event->accept();
		return;
	}
	if( event->button() == Qt::LeftButton && m_dragPending ) {
		m_dragPending = false;
		setRichCursor(m_dragClickPos, false, false);
		event->accept();
		return;
	}
	if( event->button() == Qt::LeftButton && m_pressedCheckboxLine >= 0 ) {
		const int pressedLine = m_pressedCheckboxLine;
		const bool pressedChecked = m_pressedCheckboxChecked;
		m_pressedCheckboxLine = -1;
		const QPointF logPt = viewportToLogical(event->position());
		int relLine = -1;
		bool relChecked = false;
		if( hitTestCheckboxAt(logPt, relLine, relChecked) && relLine == pressedLine ) {
			if( m_onCheckboxToggled )
				m_onCheckboxToggled(pressedLine, !pressedChecked);
		}
		event->accept();
		return;
	}
	if( event->button() == Qt::LeftButton && m_draggingSelection ) {
		m_draggingSelection = false;
		m_wordDragging = false;
		const QString pressedHref = m_pressedLinkHref;
		m_pressedLinkHref.clear();
		if( !pressedHref.isEmpty() ) {
			const QPointF delta = event->position() - m_pressedLinkVpPos;
			if( delta.manhattanLength() < 6.0 ) {
				const QPointF logPt = viewportToLogical(event->position());
				if( linkHrefAtLogicalPos(logPt) == pressedHref )
					onLinkClicked(pressedHref);
			}
		}
		event->accept();
		return;
	}
	m_wordDragging = false;
	m_pressedLinkHref.clear();
	QAbstractScrollArea::mouseReleaseEvent(event);
}

void RichTextEdit::dragEnterEvent(QDragEnterEvent *event)
{
	if( richHasLocalFileUrls(event->mimeData()) ) {
		event->ignore();
		return;
	}
	if( canDropText() && event->mimeData() && event->mimeData()->hasText() ) {
		const bool wantCopy = (event->modifiers() & Qt::ControlModifier) != 0
			|| (event->possibleActions() & Qt::MoveAction) == 0;
		event->setDropAction(wantCopy ? Qt::CopyAction : Qt::MoveAction);
		event->accept();
		m_dropIndicatorVisible = true;
		m_dropIndicatorPos = hitTestLogicalPos(viewportToLogical(event->position()));
		if( viewport() )
			viewport()->update();
		return;
	}
	event->ignore();
}

void RichTextEdit::dragMoveEvent(QDragMoveEvent *event)
{
	if( richHasLocalFileUrls(event->mimeData()) ) {
		event->ignore();
		return;
	}
	if( canDropText() && event->mimeData() && event->mimeData()->hasText() ) {
		const QPointF vpPt = event->position();
		const int margin = 20;
		if( QScrollBar *vbar = verticalScrollBar(); vbar && viewport() ) {
			const int step = qMax(12, vbar->singleStep());
			if( vpPt.y() < margin && vbar->value() > vbar->minimum() )
				vbar->setValue(qMax(vbar->minimum(), vbar->value() - step));
			else if( vpPt.y() > viewport()->height() - margin && vbar->value() < vbar->maximum() )
				vbar->setValue(qMin(vbar->maximum(), vbar->value() + step));
		}
		m_dropIndicatorVisible = true;
		m_dropIndicatorPos = hitTestLogicalPos(viewportToLogical(vpPt));
		const bool wantCopy = (event->modifiers() & Qt::ControlModifier) != 0
			|| (event->possibleActions() & Qt::MoveAction) == 0;
		event->setDropAction(wantCopy ? Qt::CopyAction : Qt::MoveAction);
		event->accept();
		if( viewport() )
			viewport()->update();
		return;
	}
	event->ignore();
}

void RichTextEdit::dragLeaveEvent(QDragLeaveEvent *event)
{
	m_dropIndicatorVisible = false;
	if( viewport() )
		viewport()->update();
	event->accept();
}

void RichTextEdit::dropEvent(QDropEvent *event)
{
	m_dropIndicatorVisible = false;
	if( richHasLocalFileUrls(event->mimeData()) || !canDropText() || !event->mimeData() || !event->mimeData()->hasText() ) {
		event->ignore();
		if( viewport() )
			viewport()->update();
		return;
	}
	QString text = event->mimeData()->text();
	text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	text.replace(QChar('\r'), QChar('\n'));
	if( text.isEmpty() ) {
		event->ignore();
		if( viewport() )
			viewport()->update();
		return;
	}

	const RichCursorPos dropPos = hitTestLogicalPos(viewportToLogical(event->position()));
	const bool wantCopy = (event->modifiers() & Qt::ControlModifier) != 0
		|| (event->possibleActions() & Qt::MoveAction) == 0;
	const bool isMoveFromSelf = m_dragOriginSelf && !wantCopy;
	if( isMoveFromSelf ) {
		RichCursorPos srcS = m_dragSrcStart;
		RichCursorPos srcE = m_dragSrcEnd;
		if( srcE < srcS )
			std::swap(srcS, srcE);
		if( !(dropPos < srcS) && !(srcE < dropPos) ) {
			m_dragHandledInSelf = true;
			event->setDropAction(Qt::IgnoreAction);
			event->ignore();
			if( viewport() )
				viewport()->update();
			return;
		}
	}
	if( m_dragOriginSelf )
		m_dragHandledInSelf = true;

	event->setDropAction(wantCopy ? Qt::CopyAction : Qt::MoveAction);
	event->accept();
	if( viewport() )
		viewport()->update();

	onTextDropped(dropPos, text, isMoveFromSelf, m_dragSrcStart, m_dragSrcEnd);
}

void RichTextEdit::leaveEvent(QEvent *event)
{
	if( !m_hoveredLinkHref.isEmpty() ) {
		m_hoveredLinkHref.clear();
		if( m_onLinkHovered )
			m_onLinkHovered(QString());
	}
	QAbstractScrollArea::leaveEvent(event);
}

void RichTextEdit::keyPressEvent(QKeyEvent *event)
{
	if( event->matches(QKeySequence::Copy) ) {
		copy();
		event->accept();
		return;
	}
	if( event->matches(QKeySequence::SelectAll) ) {
		selectAll();
		event->accept();
		return;
	}
	if( m_blocks.empty() ) {
		QAbstractScrollArea::keyPressEvent(event);
		return;
	}

	const bool shift = (event->modifiers() & Qt::ShiftModifier) != 0;
	const bool ctrl = (event->modifiers() & Qt::ControlModifier) != 0;
	RichCursorPos cur = m_cursor.isValid() ? clampCursorPos(m_cursor) : firstCursorInBlock(0);

	switch( event->key() ) {
	case Qt::Key_Escape: {
		if( hasSelection() ) {
			setRichCursor(m_cursor, false, false);
			event->accept();
			return;
		}
		break;
	}
	case Qt::Key_Left: {
		const QString *txtPtr = cursorTextAt(cur);
		if( txtPtr && cur.charIndex > 0 ) {
			cur.charIndex = ctrl ? findWordLeftPos(*txtPtr, cur.charIndex) : prevCodePointPos(*txtPtr, cur.charIndex);
		} else if( cur.subIndex > 0 ) {
			--cur.subIndex;
			const QString *pt = cursorTextAt(cur);
			cur.charIndex = pt ? static_cast<int>(pt->size()) : 0;
		} else if( cur.blockIndex > 0 ) {
			cur = lastCursorInBlock(cur.blockIndex - 1);
		}
		setRichCursor(cur, shift, true);
		event->accept();
		return;
	}
	case Qt::Key_Right: {
		const QString *txtPtr = cursorTextAt(cur);
		const int len = txtPtr ? static_cast<int>(txtPtr->size()) : 0;
		const int subCnt = subBlockCount(m_blocks[static_cast<size_t>(cur.blockIndex)]);
		if( txtPtr && cur.charIndex < len ) {
			cur.charIndex = ctrl ? findWordRightPos(*txtPtr, cur.charIndex) : nextCodePointPos(*txtPtr, cur.charIndex);
		} else if( subCnt > 0 && cur.subIndex + 1 < subCnt ) {
			++cur.subIndex;
			cur.charIndex = 0;
		} else if( cur.blockIndex + 1 < static_cast<int>(m_blocks.size()) ) {
			cur = firstCursorInBlock(cur.blockIndex + 1);
		}
		setRichCursor(cur, shift, true);
		event->accept();
		return;
	}
	case Qt::Key_Up:
	case Qt::Key_Down: {
		const bool goingDown = (event->key() == Qt::Key_Down);
		const QRectF cr = cursorLogicalRect(cur);
		auto pageOfY = [&](qreal y) -> int {
			for( int pi = 0; pi < m_pageRects.size(); ++pi ) {
				if( y >= m_pageRects[pi].top() - 1.0 && y <= m_pageRects[pi].bottom() + 1.0 )
					return pi;
			}
			return -1;
		};
		auto sameColumnForVerticalMove = [&](const RichCursorPos &a, const QRectF &ar, const RichCursorPos &b, const QRectF &br) -> bool {
			if( !m_pageColumnsEnabled || m_pageRects.isEmpty() )
				return true;
			const int pa = pageOfY(ar.center().y());
			const int pb = pageOfY(br.center().y());
			if( pa != pb )
				return false;
			if( pa < 0 || a.blockIndex < 0 || b.blockIndex < 0
				|| a.blockIndex >= static_cast<int>(m_blocks.size())
				|| b.blockIndex >= static_cast<int>(m_blocks.size()) )
				return true;
			const RichBlock &ba = m_blocks[static_cast<size_t>(a.blockIndex)];
			const RichBlock &bb = m_blocks[static_cast<size_t>(b.blockIndex)];
			const int colsA = (ba.blockStyle.columnCountOverride > 0) ? qBound(1, ba.blockStyle.columnCountOverride, 8) : m_columnCount;
			const int colsB = (bb.blockStyle.columnCountOverride > 0) ? qBound(1, bb.blockStyle.columnCountOverride, 8) : m_columnCount;
			const qreal pageContentW = qMax(40.0, m_pageSize.width() - m_pageMargins.left() - m_pageMargins.right());
			const bool spanA = (colsA <= 1) || ba.blockStyle.spanAllColumns || (ba.startColumnRect.width() > pageContentW - 8.0);
			const bool spanB = (colsB <= 1) || bb.blockStyle.spanAllColumns || (bb.startColumnRect.width() > pageContentW - 8.0);
			if( spanA || spanB )
				return true;
			const int cols = qMax(colsA, colsB);
			const qreal leftBase = m_pageRects[pa].left() + m_pageMargins.left();
			const qreal colStep = (pageContentW + m_columnGap) / cols;
			const int colA = qBound(0, static_cast<int>(std::floor((ar.left() - leftBase) / qMax(1.0, colStep))), cols - 1);
			const int colB = qBound(0, static_cast<int>(std::floor((br.left() - leftBase) / qMax(1.0, colStep))), cols - 1);
			return colA == colB;
		};
		if( cr.isValid() ) {
			const qreal probeY = goingDown
				? (cr.bottom() + qMax(6.0, cr.height() * 0.5))
				: (cr.top() - qMax(6.0, cr.height() * 0.5));
			if( goingDown )
				ensureLayoutToY(probeY + qMax(64.0, cr.height() * 4.0));
			const RichCursorPos cand = hitTestLogicalPos(QPointF(cr.left() + 1.0, probeY));
			const QRectF candR = cursorLogicalRect(cand);
			const bool ordered = goingDown ? (cur < cand) : (cand < cur);
			const bool movedVert = candR.isValid() && (goingDown
				? (candR.center().y() > cr.center().y() + 1.0)
				: (candR.center().y() < cr.center().y() - 1.0));
			if( ordered && movedVert && sameColumnForVerticalMove(cur, cr, cand, candR) ) {
				setRichCursor(cand, shift, true);
				event->accept();
				return;
			}
		}
		//	同一ブロック内で段またぎ（1段目末→2段目頭など）している場合は、ブロック内の前後視覚行へ移動
		if( cur.subIndex < 0 && cur.blockIndex >= 0 && cur.blockIndex < static_cast<int>(m_blocks.size()) ) {
			const RichBlock &blk = m_blocks[static_cast<size_t>(cur.blockIndex)];
			if( !blk.lineLayouts.empty() ) {
				int curLi = -1;
				int curCharOff = 0;
				int fallbackOff = 0;
				for( int li = 0; li < static_cast<int>(blk.lineLayouts.size()); ++li ) {
					const auto &ll = blk.lineLayouts[static_cast<size_t>(li)];
					if( !ll || ll->lineCount() <= 0 )
						continue;
					const int charOff = (li < blk.lineLayoutStarts.size()) ? blk.lineLayoutStarts[li] : fallbackOff;
					const int lineLen = static_cast<int>(ll->text().size());
					if( cur.charIndex >= charOff && (cur.charIndex < charOff + lineLen || li + 1 == static_cast<int>(blk.lineLayouts.size())) ) {
						curLi = li;
						curCharOff = charOff;
						break;
					}
					fallbackOff = charOff + lineLen;
				}
				const int nextLi = goingDown ? (curLi + 1) : (curLi - 1);
				if( curLi >= 0 && nextLi >= 0 && nextLi < static_cast<int>(blk.lineLayouts.size())
					&& blk.lineLayouts[static_cast<size_t>(nextLi)] && blk.lineLayouts[static_cast<size_t>(nextLi)]->lineCount() > 0 )
				{
					const QTextLine curTl = blk.lineLayouts[static_cast<size_t>(curLi)]->lineAt(0);
					const QTextLine nextTl = blk.lineLayouts[static_cast<size_t>(nextLi)]->lineAt(0);
					const qreal relX = curTl.cursorToX(qBound(0, cur.charIndex - curCharOff, static_cast<int>(blk.lineLayouts[static_cast<size_t>(curLi)]->text().size()))) - curTl.position().x();
					const int nextOff = (nextLi < blk.lineLayoutStarts.size()) ? blk.lineLayoutStarts[nextLi] : 0;
					const int localCh = nextTl.xToCursor(nextTl.position().x() + relX, QTextLine::CursorBetweenCharacters);
					cur.charIndex = qBound(0, nextOff + localCh, static_cast<int>(blk.displayText.size()));
					setRichCursor(cur, shift, true);
					event->accept();
					return;
				}
			} else if( blk.layout && blk.layout->lineCount() > 1 ) {
				const QTextLine curTl = blk.layout->lineForTextPosition(qBound(0, cur.charIndex, static_cast<int>(blk.displayText.size())));
				if( curTl.isValid() ) {
					const int nextLi = goingDown ? (curTl.lineNumber() + 1) : (curTl.lineNumber() - 1);
					if( nextLi >= 0 && nextLi < blk.layout->lineCount() ) {
						const QTextLine nextTl = blk.layout->lineAt(nextLi);
						const qreal relX = curTl.cursorToX(cur.charIndex) - curTl.position().x();
						cur.charIndex = qBound(0, nextTl.xToCursor(nextTl.position().x() + relX, QTextLine::CursorBetweenCharacters), static_cast<int>(blk.displayText.size()));
						setRichCursor(cur, shift, true);
						event->accept();
						return;
					}
				}
			}
		}
		if( !goingDown ) {
			if( cur.subIndex > 0 ) {
				--cur.subIndex;
				const QString *pt = cursorTextAt(cur);
				cur.charIndex = qMin(cur.charIndex, pt ? static_cast<int>(pt->size()) : 0);
				setRichCursor(cur, shift, true);
			} else if( cur.blockIndex > 0 ) {
				RichCursorPos prev = lastCursorInBlock(cur.blockIndex - 1);
				const QString *pt = cursorTextAt(prev);
				prev.charIndex = qMin(cur.charIndex, pt ? static_cast<int>(pt->size()) : 0);
				setRichCursor(prev, shift, true);
			}
		} else {
			const int subCnt = subBlockCount(m_blocks[static_cast<size_t>(cur.blockIndex)]);
			if( subCnt > 0 && cur.subIndex + 1 < subCnt ) {
				++cur.subIndex;
				const QString *nt = cursorTextAt(cur);
				cur.charIndex = qMin(cur.charIndex, nt ? static_cast<int>(nt->size()) : 0);
				setRichCursor(cur, shift, true);
			} else if( cur.blockIndex + 1 < static_cast<int>(m_blocks.size()) ) {
				ensureLayoutToBlock(cur.blockIndex + 1);
				RichCursorPos next = firstCursorInBlock(cur.blockIndex + 1);
				const QString *nt = cursorTextAt(next);
				next.charIndex = qMin(cur.charIndex, nt ? static_cast<int>(nt->size()) : 0);
				setRichCursor(next, shift, true);
			}
		}
		event->accept();
		return;
	}
	case Qt::Key_Home: {
		if( ctrl )
			cur = firstCursorInBlock(0);
		else
			cur.charIndex = 0;
		setRichCursor(cur, shift, true);
		event->accept();
		return;
	}
	case Qt::Key_End: {
		if( ctrl ) {
			cur = lastCursorInBlock(static_cast<int>(m_blocks.size()) - 1);
		} else {
			const QString *txtPtr = cursorTextAt(cur);
			cur.charIndex = txtPtr ? static_cast<int>(txtPtr->size()) : 0;
		}
		setRichCursor(cur, shift, true);
		event->accept();
		return;
	}
	case Qt::Key_PageUp:
	case Qt::Key_PageDown: {
		const QRectF cr = cursorLogicalRect(cur);
		const qreal stepY = viewport() ? (static_cast<qreal>(viewport()->height()) / zoomScale() * 0.85) : 300.0;
		const qreal dir = (event->key() == Qt::Key_PageDown) ? 1.0 : -1.0;
		const QPointF targetPt = cr.isValid()
			? QPointF(cr.left() + 1.0, cr.center().y() + dir * stepY)
			: QPointF(m_margin, (dir > 0.0) ? m_contentHeight : 0.0);
		if( dir > 0.0 )
			ensureLayoutToY(targetPt.y() + stepY * 0.5);
		const RichCursorPos next = hitTestLogicalPos(targetPt);
		setRichCursor(next, shift, true);
		event->accept();
		return;
	}
	default:
		break;
	}
	QAbstractScrollArea::keyPressEvent(event);
}

void RichTextEdit::inputMethodEvent(QInputMethodEvent *event)
{
	if( m_readOnly ) {
		event->ignore();
		return;
	}
	const QString commit = event->commitString();
	const int repLen = event->replacementLength();
	const int repStart = event->replacementStart();
	if( !commit.isEmpty() || repLen > 0 ) {
		m_preedit.clear();
		m_preeditCursor = 0;
		m_preeditAttrs.clear();
		onImeCommit(commit, repStart, repLen);
	}

	m_preedit = event->preeditString();
	m_preeditCursor = static_cast<int>(m_preedit.size());
	m_preeditAttrs = event->attributes();
	for( const QInputMethodEvent::Attribute &attr : m_preeditAttrs ) {
		if( attr.type == QInputMethodEvent::Cursor ) {
			m_preeditCursor = qBound(0, attr.start, static_cast<int>(m_preedit.size()));
			break;
		}
	}
	m_caretVisible = true;
	if( hasFocus() && m_caretTimer )
		m_caretTimer->start();
	if( viewport() )
		viewport()->update();
	updateImeCursor();
	event->accept();
}

QVariant RichTextEdit::inputMethodQuery(Qt::InputMethodQuery query) const
{
	const RichCursorPos cur = m_cursor.isValid() ? m_cursor : RichCursorPos{0, -1, 0};
	switch( query ) {
	case Qt::ImEnabled:
		return !m_readOnly;
	case Qt::ImCursorRectangle:
	case Qt::ImAnchorRectangle: {
		if( cur.blockIndex >= m_layoutState.nextIndex && cur.blockIndex < static_cast<int>(m_blocks.size()) )
			const_cast<RichTextEdit *>(this)->ensureLayoutToBlock(cur.blockIndex);
		const QRectF cr = cursorLogicalRect(cur);
		if( !cr.isValid() || !viewport() )
			return QRect();
		qreal lx = cr.left();
		if( query == Qt::ImCursorRectangle && !m_preedit.isEmpty() ) {
			const QFontMetricsF pfm(cursorFontAt(cur));
			lx += pfm.horizontalAdvance(m_preedit.left(qBound(0, m_preeditCursor, static_cast<int>(m_preedit.size()))));
		}
		const qreal scale = zoomScale();
		const qreal scrollX = horizontalScrollBar() ? static_cast<qreal>(horizontalScrollBar()->value()) : 0.0;
		const qreal scrollY = verticalScrollBar() ? static_cast<qreal>(verticalScrollBar()->value()) : 0.0;
		const int vx = qRound(lx * scale - scrollX);
		const int vy = qRound(cr.top() * scale - scrollY);
		const int vh = qMax(8, qRound(cr.height() * scale));
		const QPoint pt = viewport()->mapTo(const_cast<RichTextEdit *>(this), QPoint(vx, vy));
		return QRect(pt.x(), pt.y(), 2, vh);
	}
	case Qt::ImFont:
		return cursorFontAt(cur);
	case Qt::ImCursorPosition:
		return (!m_blocks.empty() && m_cursor.isValid()) ? m_cursor.charIndex : 0;
	case Qt::ImAnchorPosition:
		if( !m_blocks.empty() && m_cursor.isValid() && m_anchor.isValid() ) {
			if( m_anchor.blockIndex == m_cursor.blockIndex && m_anchor.subIndex == m_cursor.subIndex )
				return m_anchor.charIndex;
			const QString *t = cursorTextAt(m_cursor);
			return (m_anchor < m_cursor) ? 0 : (t ? static_cast<int>(t->size()) : 0);
		}
		return 0;
	case Qt::ImSurroundingText:
		if( const QString *t = cursorTextAt(m_cursor) )
			return *t;
		return QString();
	case Qt::ImCurrentSelection:
		return selectedText();
	default:
		return QAbstractScrollArea::inputMethodQuery(query);
	}
}

void RichTextEdit::focusInEvent(QFocusEvent *event)
{
	QAbstractScrollArea::focusInEvent(event);
	m_caretVisible = true;
	if( m_caretTimer )
		m_caretTimer->start();
	updateImeCursor();
	if( viewport() )
		viewport()->update();
}

void RichTextEdit::focusOutEvent(QFocusEvent *event)
{
	QAbstractScrollArea::focusOutEvent(event);
	if( m_caretTimer )
		m_caretTimer->stop();
	m_preedit.clear();
	m_preeditCursor = 0;
	m_preeditAttrs.clear();
	m_caretVisible = true;
	if( viewport() )
		viewport()->update();
}
