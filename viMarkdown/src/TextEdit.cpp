#include "TextEdit.h"

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFontMetricsF>
#include <QImage>
#include <QInputMethod>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMap>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QPointer>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScreen>
#include <QScrollBar>
#include <QSet>
#include <QStyle>
#include <QStyleOptionSlider>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextEdit>
#include <QTimer>
#include <QUrl>
#include <QWheelEvent>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <imm.h>
#pragma comment(lib, "imm32.lib")
#endif

namespace {
const int LEFT_MARGIN = 2;

class SearchMarkerScrollBar : public QScrollBar
{
public:
	explicit SearchMarkerScrollBar(QWidget *parent = nullptr)
		: QScrollBar(Qt::Vertical, parent) {}

	void setMarkers(QVector<int> headingViewLines, const QColor &headingColor,
	                QVector<int> searchViewLines, const QColor &searchColor, int totalViewLines) {
		m_headingViewLines = std::move(headingViewLines);
		m_headingColor = headingColor;
		m_viewLines = std::move(searchViewLines);
		m_searchColor = searchColor;
		m_totalViewLines = totalViewLines;
		update();
	}
	void clearMarkers() {
		if( m_headingViewLines.isEmpty() && m_viewLines.isEmpty() ) return;
		m_headingViewLines.clear();
		m_viewLines.clear();
		m_totalViewLines = 0;
		update();
	}

protected:
	void paintEvent(QPaintEvent *event) override {
		QScrollBar::paintEvent(event);
		if( (m_headingViewLines.isEmpty() && m_viewLines.isEmpty()) || m_totalViewLines <= 0 )
			return;
		QStyleOptionSlider opt;
		initStyleOption(&opt);
		const QRect groove = style()->subControlRect(QStyle::CC_ScrollBar, &opt, QStyle::SC_ScrollBarGroove, this);
		if( groove.height() <= 0 || groove.width() <= 4 )
			return;
		QPainter p(this);
		const int x = groove.left() + 2;
		const int w = groove.width() - 4;
		if( !m_headingViewLines.isEmpty() ) {
			QColor hCol = m_headingColor.isValid() ? m_headingColor : QColor(0x80, 0x00, 0x00);
			hCol.setAlpha(0xC0);
			int lastY = -100;
			for( int vl : m_headingViewLines ) {
				const int y = groove.top() + static_cast<int>((static_cast<qint64>(vl) * groove.height()) / m_totalViewLines);
				if( y <= lastY + 1 ) continue;
				lastY = y;
				p.fillRect(x, qBound(groove.top(), y, groove.bottom() - 1), w, 2, hCol);
			}
		}
		if( !m_viewLines.isEmpty() ) {
			QColor base = m_searchColor.isValid() ? m_searchColor : QColor(0xFF, 0xF5, 0x9D);
			int h = 0, s = 0, v = 0, a = 255;
			base.getHsv(&h, &s, &v, &a);
			const QColor markerColor = (h >= 0)
				? QColor::fromHsv(h, qMin(255, s + 130), qMax(0, v - 25), 0xF0)
				: base.darker(130);
			int lastY = -100;
			for( int vl : m_viewLines ) {
				const int y = groove.top() + static_cast<int>((static_cast<qint64>(vl) * groove.height()) / m_totalViewLines);
				if( y <= lastY + 1 ) continue;
				lastY = y;
				p.fillRect(x, qBound(groove.top(), y, groove.bottom() - 2), w, 3, markerColor);
			}
		}
	}

private:
	QVector<int> m_headingViewLines;
	QColor m_headingColor = QColor(0x80, 0x00, 0x00);
	QVector<int> m_viewLines;
	QColor m_searchColor = QColor(0xFF, 0xF5, 0x9D);
	int m_totalViewLines = 0;
};

void forceImeOff(QWidget *w)
{
#ifdef Q_OS_WIN
	HWND hwnd = w ? reinterpret_cast<HWND>(w->effectiveWinId()) : nullptr;
	if( !hwnd )
		hwnd = GetFocus();
	if( !hwnd )
		return;
	if( HIMC himc = ImmGetContext(hwnd) ) {
		ImmSetOpenStatus(himc, FALSE);
		ImmReleaseContext(hwnd, himc);
	}
#else
	Q_UNUSED(w);
#endif
}

bool isImeOpen(QWidget *w)
{
#ifdef Q_OS_WIN
	HWND hwnd = w ? reinterpret_cast<HWND>(w->effectiveWinId()) : nullptr;
	if( !hwnd )
		hwnd = GetFocus();
	if( !hwnd )
		return false;
	if( HIMC himc = ImmGetContext(hwnd) ) {
		const BOOL open = ImmGetOpenStatus(himc);
		ImmReleaseContext(hwnd, himc);
		return open != FALSE;
	}
	return false;
#else
	Q_UNUSED(w);
	return false;
#endif
}

enum WordCharClass {
	WCC_NEWLINE = 0,
	WCC_SPACE,
	WCC_ALNUM,
	WCC_HIRAGANA,
	WCC_KATAKANA,
	WCC_KANJI,
	WCC_SYMBOL,
};

WordCharClass wordCharClass(QChar ch)
{
	const ushort u = ch.unicode();
	if( u == '\n' || u == '\r' ) return WCC_NEWLINE;
	if( u == ' ' || u == '\t' || u == 0x3000 ) return WCC_SPACE;
	if( u < 0x80 ) {
		if( ch.isLetterOrNumber() || u == '_' ) return WCC_ALNUM;
		return WCC_SYMBOL;
	}
	if( u >= 0x3040 && u <= 0x309F ) return WCC_HIRAGANA;
	if( (u >= 0x30A0 && u <= 0x30FF) || (u >= 0xFF65 && u <= 0xFF9F) ) return WCC_KATAKANA;
	if( (u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF) ) return WCC_KANJI;
	if( ch.isLetterOrNumber() ) return WCC_ALNUM;
	return WCC_SYMBOL;
}

struct HighlightSpan {
	qsizetype start;
	qsizetype length;
	QColor color;
};

//	論理行 1 行を解析して Markdown の強調スパンを返す（オンデマンド解析）
QVector<HighlightSpan> highlightMarkdownLine(const QString &lineText, LineMgr::LineType lineType,
                                             const QColor &headingColor, const QColor &emphColor,
                                             const QColor &controlMarkColor)
{
	QVector<HighlightSpan> spans;
	if( lineText.isEmpty() )
		return spans;

	if( lineType == LineMgr::LT_CODE_BLOCK )
		return spans;	//	コードブロック内は Markdown 強調しない

	if( lineType == LineMgr::LT_CODE_FENCE ) {
		spans.push_back({0, lineText.size(), QColor(0x66, 0x66, 0x66)});
		return spans;
	}

	const QColor &kBrColor = controlMarkColor;	//	改行マーク・EOF と同色
	//	インラインコード（`...` / ``...``）範囲を収集し、強調ハイライト対象から除外する
	auto collectCodeRanges = [&](qsizetype from) {
		QVector<QPair<qsizetype, qsizetype>> ranges;
		for( qsizetype i = from; i < lineText.size(); ) {
			if( lineText[i] == QChar('`') ) {
				qsizetype ticks = 0;
				while( i + ticks < lineText.size() && lineText[i + ticks] == QChar('`') )
					++ticks;
				qsizetype closePos = -1;
				for( qsizetype pos = i + ticks; pos < lineText.size(); ) {
					if( lineText[pos] == QChar('`') ) {
						qsizetype run = 0;
						while( pos + run < lineText.size() && lineText[pos + run] == QChar('`') )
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
				if( closePos > i ) {
					ranges.push_back({i, closePos});
					i = closePos;
					continue;
				}
				i += ticks;
				continue;
			}
			++i;
		}
		return ranges;
	};
	auto overlapsAny = [](const QVector<QPair<qsizetype, qsizetype>> &ranges, qsizetype s, qsizetype len) -> bool {
		const qsizetype e = s + len;
		for( const auto &cr : ranges ) {
			if( s < cr.second && e > cr.first )
				return true;
		}
		return false;
	};
	auto collectBrSpans = [&](qsizetype from, const QVector<QPair<qsizetype, qsizetype>> &codeRanges) {
		qsizetype pos = from;
		while( (pos = lineText.indexOf(QStringLiteral(":br:"), pos)) >= 0 ) {
			if( !overlapsAny(codeRanges, pos, 4) )
				spans.push_back({pos, 4, kBrColor});
			pos += 4;
		}
	};

	if( lineType == LineMgr::LT_HEADING ) {
		if( lineText.contains(QStringLiteral(":br:")) )
			collectBrSpans(0, collectCodeRanges(0));
		spans.push_back({0, lineText.size(), headingColor});
		return spans;
	}

	qsizetype inlineStart = 0;
	if( lineType == LineMgr::LT_CHECKBOX ) {
		while( inlineStart < lineText.size()
			&& (lineText[inlineStart] == QChar(' ') || lineText[inlineStart] == QChar('\t')) )
			++inlineStart;
		if( inlineStart + 6 <= lineText.size() )
			inlineStart += 6;	//	チェックボックスマーカー（"- [ ] " 等）をスキップ
	} else if( lineType == LineMgr::LT_LIST ) {
		while( inlineStart < lineText.size()
			&& (lineText[inlineStart] == QChar(' ') || lineText[inlineStart] == QChar('\t')) )
			++inlineStart;
		if( inlineStart + 2 <= lineText.size() )
			inlineStart += 2;	//	リストマーカー（"- " / "* " / "+ "）をスキップ
	} else if( lineType == LineMgr::LT_NUM_LIST ) {
		while( inlineStart < lineText.size()
			&& (lineText[inlineStart] == QChar(' ') || lineText[inlineStart] == QChar('\t')) )
			++inlineStart;
		while( inlineStart < lineText.size() && lineText[inlineStart] >= QChar('0') && lineText[inlineStart] <= QChar('9') )
			++inlineStart;
		if( inlineStart + 2 <= lineText.size() && lineText[inlineStart] == QChar('.') )
			inlineStart += 2;	//	番号付きリストマーカー（"1. " 等）をスキップ
	}

	const QVector<QPair<qsizetype, qsizetype>> codeRanges = collectCodeRanges(inlineStart);
	if( lineText.contains(QStringLiteral(":br:")) )
		collectBrSpans(inlineStart, codeRanges);

	static const QRegularExpression reBoldItalic(QStringLiteral(R"((?<![\*\\])\*\*\*([^\*]+?)(?<!\\)\*\*\*)"));
	static const QRegularExpression reBold(QStringLiteral(R"((?<![\*\\])\*\*([^\*]+?)(?<!\\)\*\*)"));
	static const QRegularExpression reItalic(QStringLiteral(R"((?<![\*\\])\*([^\*]+?)(?<!\\)\*)"));
	static const QRegularExpression reStrike(QStringLiteral(R"((?<![~\\])~~([^~]+?)(?<!\\)~~)"));

	auto collect = [&](const QRegularExpression &re) {
		auto it = re.globalMatch(lineText, inlineStart);
		while( it.hasNext() ) {
			auto m = it.next();
			if( !overlapsAny(codeRanges, m.capturedStart(), m.capturedLength()) )
				spans.push_back({m.capturedStart(), m.capturedLength(), emphColor});
		}
	};
	collect(reBoldItalic);
	collect(reBold);
	collect(reItalic);
	collect(reStrike);
	return spans;
}

QFont defaultEditorFont()
{
	const QStringList candidates = {
		QStringLiteral("BIZ UDGothic"),
		QStringLiteral("MS Gothic"),
	};
	for( const QString &name : candidates ) {
		if( QFontDatabase::hasFamily(name) ) {
			QFont f(name, 10);
			f.setStyleHint(QFont::Monospace);
			return f;
		}
	}
	return QFontDatabase::systemFont(QFontDatabase::FixedFont);
}

//----------------------------------------------------------------------
//	罫線テーブル・連結ビット計算（v0.3 MarkdownEditor.cpp より移植）
//----------------------------------------------------------------------
const int KEISEN_CODE_BEGIN = 0x2500;
const int KEISEN_CODE_END = 0x2580;

enum KeisenDir {
	KDir_None  = 0x00,
	KDir_Up    = 0x01,
	KDir_Down  = 0x02,
	KDir_Left  = 0x04,
	KDir_Right = 0x08,
	KDir_Thick = 4,
	KDir_ThickUp    = KDir_Up << KDir_Thick,
	KDir_ThickDown  = KDir_Down << KDir_Thick,
	KDir_ThickLeft  = KDir_Left << KDir_Thick,
	KDir_ThickRight = KDir_Right << KDir_Thick,
	KDir_DblLine = 8,
	KDir_DblUp    = KDir_Up << KDir_DblLine,
	KDir_DblDown  = KDir_Down << KDir_DblLine,
	KDir_DblLeft  = KDir_Left << KDir_DblLine,
	KDir_DblRight = KDir_Right << KDir_DblLine,
};

static const unsigned short keisenTable[KEISEN_CODE_END - KEISEN_CODE_BEGIN] = {
	/* 2500-2507 ─ ━ │ ┃ ┄ ┅ ┆ ┇ */
	KDir_Left|KDir_Right, KDir_ThickLeft|KDir_ThickRight, KDir_Up|KDir_Down, KDir_ThickUp|KDir_ThickDown,
	KDir_Left|KDir_Right, KDir_ThickLeft|KDir_ThickRight, KDir_Up|KDir_Down, KDir_ThickUp|KDir_ThickDown,
	/* 2508-250F ┈ ┉ ┊ ┋ ┌ ┍ ┎ ┏ */
	KDir_Left|KDir_Right, KDir_ThickLeft|KDir_ThickRight, KDir_Up|KDir_Down, KDir_ThickUp|KDir_ThickDown,
	KDir_Down|KDir_Right, KDir_Down|KDir_ThickRight, KDir_ThickDown|KDir_Right, KDir_ThickDown|KDir_ThickRight,
	/* 2510-2517 ┐ ┑ ┒ ┓ └ ┕ ┖ ┗ */
	KDir_Down|KDir_Left, KDir_Down|KDir_ThickLeft, KDir_ThickDown|KDir_Left, KDir_ThickDown|KDir_ThickLeft,
	KDir_Up|KDir_Right, KDir_Up|KDir_ThickRight, KDir_ThickUp|KDir_Right, KDir_ThickUp|KDir_ThickRight,
	/* 2518-251F ┘ ┙ ┚ ┛ ├ ┝ ┞ ┟ */
	KDir_Up|KDir_Left, KDir_Up|KDir_ThickLeft, KDir_ThickUp|KDir_Left, KDir_ThickUp|KDir_ThickLeft,
	KDir_Up|KDir_Down|KDir_Right, KDir_Up|KDir_Down|KDir_ThickRight, KDir_ThickUp|KDir_Down|KDir_Right, KDir_Up|KDir_ThickDown|KDir_Right,
	/* 2520-2527 ┠ ┡ ┢ ┣ ┤ ┥ ┦ ┧ */
	KDir_ThickUp|KDir_ThickDown|KDir_Right, KDir_ThickUp|KDir_Down|KDir_ThickRight,
	KDir_Up|KDir_ThickDown|KDir_ThickRight, KDir_ThickUp|KDir_ThickDown|KDir_ThickRight,
	KDir_Up|KDir_Down|KDir_Left, KDir_Up|KDir_Down|KDir_ThickLeft,
	KDir_ThickUp|KDir_Down|KDir_Left, KDir_Up|KDir_ThickDown|KDir_Left,
	/* 2528-252F ┨ ┩ ┪ ┫ ┬ ┭ ┮ ┯ */
	KDir_ThickUp|KDir_ThickDown|KDir_Left, KDir_ThickUp|KDir_Down|KDir_ThickLeft,
	KDir_Up|KDir_ThickDown|KDir_ThickLeft, KDir_ThickUp|KDir_ThickDown|KDir_ThickLeft,
	KDir_Down|KDir_Left|KDir_Right, KDir_Down|KDir_ThickLeft|KDir_Right,
	KDir_Down|KDir_Left|KDir_ThickRight, KDir_Down|KDir_ThickLeft|KDir_ThickRight,
	/* 2530-2537 ┰ ┱ ┲ ┳ ┴ ┵ ┶ ┷ */
	KDir_ThickDown|KDir_Left|KDir_Right, KDir_ThickDown|KDir_ThickLeft|KDir_Right,
	KDir_ThickDown|KDir_Left|KDir_ThickRight, KDir_ThickDown|KDir_ThickLeft|KDir_ThickRight,
	KDir_Up|KDir_Left|KDir_Right, KDir_Up|KDir_ThickLeft|KDir_Right,
	KDir_Up|KDir_Left|KDir_ThickRight, KDir_Up|KDir_ThickLeft|KDir_ThickRight,
	/* 2538-253F ┸ ┹ ┺ ┻ ┼ ┽ ┾ ┿ */
	KDir_ThickUp|KDir_Left|KDir_Right, KDir_ThickUp|KDir_ThickLeft|KDir_Right,
	KDir_ThickUp|KDir_Left|KDir_ThickRight, KDir_ThickUp|KDir_ThickLeft|KDir_ThickRight,
	KDir_Up|KDir_Down|KDir_Left|KDir_Right, KDir_Up|KDir_Down|KDir_ThickLeft|KDir_Right,
	KDir_Up|KDir_Down|KDir_Left|KDir_ThickRight, KDir_Up|KDir_Down|KDir_ThickLeft|KDir_ThickRight,
	/* 2540-2547 ╀ ╁ ╂ ╃ ╄ ╅ ╆ ╇ */
	KDir_ThickUp|KDir_Down|KDir_Left|KDir_Right, KDir_Up|KDir_ThickDown|KDir_Left|KDir_Right,
	KDir_ThickUp|KDir_ThickDown|KDir_Left|KDir_Right, KDir_ThickUp|KDir_Down|KDir_ThickLeft|KDir_Right,
	KDir_ThickUp|KDir_Down|KDir_Left|KDir_ThickRight, KDir_Up|KDir_ThickDown|KDir_ThickLeft|KDir_Right,
	KDir_Up|KDir_ThickDown|KDir_Left|KDir_ThickRight, KDir_ThickUp|KDir_Down|KDir_ThickLeft|KDir_ThickRight,
	/* 2548-254F ╈ ╉ ╊ ╋ ╌ ╍ ╎ ╏ */
	KDir_Up|KDir_ThickDown|KDir_ThickLeft|KDir_ThickRight, KDir_ThickUp|KDir_ThickDown|KDir_ThickLeft|KDir_Right,
	KDir_ThickUp|KDir_ThickDown|KDir_Left|KDir_ThickRight, KDir_ThickUp|KDir_ThickDown|KDir_ThickLeft|KDir_ThickRight,
	KDir_Left|KDir_Right, KDir_ThickLeft|KDir_ThickRight, KDir_Up|KDir_Down, KDir_ThickUp|KDir_ThickDown,
	/* 2550-2557 ═ ║ ╒ ╓ ╔ ╕ ╖ ╗ */
	KDir_DblLeft|KDir_DblRight, KDir_DblUp|KDir_DblDown, KDir_Down|KDir_DblRight, KDir_DblDown|KDir_Right,
	KDir_DblDown|KDir_DblRight, KDir_Down|KDir_DblLeft, KDir_DblDown|KDir_Left, KDir_DblDown|KDir_DblLeft,
	/* 2558-255F ╘ ╙ ╚ ╛ ╜ ╝ ╞ ╟ */
	KDir_Up|KDir_DblRight, KDir_DblUp|KDir_Right, KDir_DblUp|KDir_DblRight, KDir_Up|KDir_DblLeft,
	KDir_DblUp|KDir_Left, KDir_DblUp|KDir_DblLeft, KDir_Up|KDir_Down|KDir_DblRight, KDir_DblUp|KDir_DblDown|KDir_Right,
	/* 2560-2567 ╠ ╡ ╢ ╣ ╤ ╥ ╦ ╧ */
	KDir_DblUp|KDir_DblDown|KDir_DblRight, KDir_Up|KDir_Down|KDir_DblLeft, KDir_DblUp|KDir_DblDown|KDir_Left, KDir_DblUp|KDir_DblDown|KDir_DblLeft,
	KDir_Down|KDir_DblLeft|KDir_DblRight, KDir_DblDown|KDir_Left|KDir_Right, KDir_DblDown|KDir_DblLeft|KDir_DblRight, KDir_Up|KDir_DblLeft|KDir_DblRight,
	/* 2568-256F ╨ ╩ ╪ ╫ ╬ ╭ ╮ ╯ */
	KDir_DblUp|KDir_Left|KDir_Right, KDir_DblUp|KDir_DblLeft|KDir_DblRight, KDir_Up|KDir_Down|KDir_DblLeft|KDir_DblRight, KDir_DblUp|KDir_DblDown|KDir_Left|KDir_Right,
	KDir_DblUp|KDir_DblDown|KDir_DblLeft|KDir_DblRight, KDir_Down|KDir_Right, KDir_Down|KDir_Left, KDir_Up|KDir_Left,
	/* 2570-2577 ╰ ╱ ╲ ╳ ╴ ╵ ╶ ╷ */
	KDir_Up|KDir_Right, KDir_None, KDir_None, KDir_None,
	KDir_Left, KDir_Up, KDir_Right, KDir_Down,
	/* 2578-257F ╸ ╹ ╺ ╻ ╼ ╽ ╾ ╿ */
	KDir_ThickLeft, KDir_ThickUp, KDir_ThickRight, KDir_ThickDown,
	KDir_Left|KDir_ThickRight, KDir_Up|KDir_ThickDown, KDir_ThickLeft|KDir_Right, KDir_ThickUp|KDir_Down
};

static const ushort revKeisenTable[256] = {
	// 0x00 - 0x0F: 全て細線
	u' ',  u'╵',  u'╷',  u'│',	u'╴',  u'┘',  u'┐',  u'┤',
	u'╶',  u'└',  u'┌',  u'├',	u'─',  u'┴',  u'┬',  u'┼',
	// 0x10 - 0x1F: 太線 上
	u'╹',  u'╹',  u'╿',  u'╿',	u'┚',  u'┚',  u'┦',  u'┦',
	u'┖',  u'┖',  u'┞',  u'┞',	u'┸',  u'┸',  u'╀',  u'╀',
	// 0x20 - 0x2F: 太線 下
	u'╻',  u'╽',  u'╻',  u'╽',	u'┒',  u'┧',  u'┒',  u'┧',
	u'┎',  u'┟',  u'┎',  u'┟',	u'┰',  u'╁',  u'┰',  u'╁',
	// 0x30 - 0x3F: 太線 上下
	u'┃',  u'┃',  u'┃',  u'┃',	u'┨',  u'┨',  u'┨',  u'┨',
	u'┠',  u'┠',  u'┠',  u'┠',	u'╂',  u'╂',  u'╂',  u'╂',
	// 0x40 - 0x4F: 太線 左
	u'╸',  u'┙',  u'┑',  u'┥',	u'╸',  u'┙',  u'┑',  u'┥',
	u'╾',  u'┵',  u'┭',  u'┽',	u'╾',  u'┵',  u'┭',  u'┽',
	// 0x50 - 0x5F: 太線 上左
	u'┛',  u'┛',  u'┩',  u'┩',	u'┛',  u'┛',  u'┩',  u'┩',
	u'┹',  u'┹',  u'╃',  u'╃',	u'┹',  u'┹',  u'╃',  u'╃',
	// 0x60 - 0x6F: 太線 下左
	u'┓',  u'┪',  u'┓',  u'┪',	u'┓',  u'┪',  u'┓',  u'┪',
	u'┱',  u'╅',  u'┱',  u'╅',	u'┱',  u'╅',  u'┱',  u'╅',
	// 0x70 - 0x7F: 太線 上下左
	u'┫',  u'┫',  u'┫',  u'┫',	u'┫',  u'┫',  u'┫',  u'┫',
	u'╉',  u'╉',  u'╉',  u'╉',	u'╉',  u'╉',  u'╉',  u'╉',
	// 0x80 - 0x8F: 太線 右
	u'╺',  u'┕',  u'┍',  u'┝',	u'╼',  u'┶',  u'┮',  u'┾',
	u'╺',  u'┕',  u'┍',  u'┝',	u'╼',  u'┶',  u'┮',  u'┾',
	// 0x90 - 0x9F: 太線 上右
	u'┗',  u'┗',  u'┡',  u'┡',	u'┺',  u'┺',  u'╄',  u'╄',
	u'┗',  u'┗',  u'┡',  u'┡',	u'┺',  u'┺',  u'╄',  u'╄',
	// 0xA0 - 0xAF: 太線 下右
	u'┏',  u'┢',  u'┏',  u'┢',	u'┲',  u'╆',  u'┲',  u'╆',
	u'┏',  u'┢',  u'┏',  u'┢',	u'┲',  u'╆',  u'┲',  u'╆',
	// 0xB0 - 0xBF: 太線 上下右
	u'┣',  u'┣',  u'┣',  u'┣',	u'╊',  u'╊',  u'╊',  u'╊',
	u'┣',  u'┣',  u'┣',  u'┣',	u'╊',  u'╊',  u'╊',  u'╊',
	// 0xC0 - 0xCF: 太線 左右
	u'━',  u'┷',  u'┯',  u'┿',	u'━',  u'┷',  u'┯',  u'┿',
	u'━',  u'┷',  u'┯',  u'┿',	u'━',  u'┷',  u'┯',  u'┿',
	// 0xD0 - 0xDF: 太線 上左右
	u'┻',  u'┻',  u'╇',  u'╇',	u'┻',  u'┻',  u'╇',  u'╇',
	u'┻',  u'┻',  u'╇',  u'╇',	u'┻',  u'┻',  u'╇',  u'╇',
	// 0xE0 - 0xEF: 太線 下左右
	u'┳',  u'╈',  u'┳',  u'╈',	u'┳',  u'╈',  u'┳',  u'╈',
	u'┳',  u'╈',  u'┳',  u'╈',	u'┳',  u'╈',  u'┳',  u'╈',
	// 0xF0 - 0xFF: 太線 全方向
	u'╋',  u'╋',  u'╋',  u'╋',	u'╋',  u'╋',  u'╋',  u'╋',
	u'╋',  u'╋',  u'╋',  u'╋',	u'╋',  u'╋',  u'╋',  u'╋'
};

ushort getKeisenBits(QChar ch)
{
	const ushort uc = ch.unicode();
	if( uc < KEISEN_CODE_BEGIN || uc >= KEISEN_CODE_END ) return 0;
	return keisenTable[uc - KEISEN_CODE_BEGIN];
}

int visualColOfText(const QString &text, const QFontMetrics &fm, int tabWidth = 4)
{
	const int hw = qMax(1, fm.horizontalAdvance(QChar('A')));
	const int tw = qMax(1, tabWidth);
	int vc = 0;
	for( int i = 0; i < text.size(); ++i ) {
		const QChar ch = text[i];
		if( ch == QChar('\t') )
			vc += tw - (vc % tw);
		else
			vc += qMax(1, (fm.horizontalAdvance(ch) + hw / 2) / hw);
	}
	return vc;
}

QChar charAtVisualCol(const QString &line, int targetVc, const QFontMetrics &fm, int tabWidth = 4)
{
	if( line.isEmpty() || targetVc < 0 ) return QChar(u' ');
	const int hw = qMax(1, fm.horizontalAdvance(QChar('A')));
	const int tw = qMax(1, tabWidth);
	int vc = 0;
	for( int i = 0; i < line.size(); ++i ) {
		if( vc == targetVc ) return line[i];
		if( vc > targetVc ) break;
		const QChar ch = line[i];
		if( ch == QChar('\t') )
			vc += tw - (vc % tw);
		else
			vc += qMax(1, (fm.horizontalAdvance(ch) + hw / 2) / hw);
	}
	return QChar(u' ');
}

ushort normalizeToJisKeisenBits(ushort bits, int overrideAxis = 0, bool overrideThick = false)
{
	const bool u = (bits & (KDir_Up | KDir_ThickUp)) != 0;
	const bool d = (bits & (KDir_Down | KDir_ThickDown)) != 0;
	const bool l = (bits & (KDir_Left | KDir_ThickLeft)) != 0;
	const bool r = (bits & (KDir_Right | KDir_ThickRight)) != 0;
	const int cnt = (u ? 1 : 0) + (d ? 1 : 0) + (l ? 1 : 0) + (r ? 1 : 0);
	if( cnt < 2 ) return bits;
	bool vThick = (bits & (KDir_ThickUp | KDir_ThickDown)) != 0;
	bool hThick = (bits & (KDir_ThickLeft | KDir_ThickRight)) != 0;
	if( overrideAxis == 1 )
		vThick = overrideThick;
	else if( overrideAxis == 2 )
		hThick = overrideThick;
	if( cnt == 2 && (u || d) && (l || r) ) {
		if( overrideAxis != 0 )
			vThick = hThick = overrideThick;
		else if( vThick || hThick )
			vThick = hThick = true;
	}
	ushort res = 0;
	if( u ) res |= vThick ? KDir_ThickUp : KDir_Up;
	if( d ) res |= vThick ? KDir_ThickDown : KDir_Down;
	if( l ) res |= hThick ? KDir_ThickLeft : KDir_Left;
	if( r ) res |= hThick ? KDir_ThickRight : KDir_Right;
	return res;
}

QString calcKeisenChar(bool erase, bool thickKeisen, KeisenDir dir, bool isDst,
                       const QString &txt, int ix, const QFontMetrics &fm,
                       const QString &prev = QString(), const QString &next = QString(),
                       int tabWidth = 4)
{
	auto oppDir = [](KeisenDir d) -> KeisenDir {
		switch( d ) {
		case KDir_Up:    return KDir_Down;
		case KDir_Down:  return KDir_Up;
		case KDir_Left:  return KDir_Right;
		default:         return KDir_Left;
		}
	};
	auto dirMask = [](KeisenDir d) -> ushort {
		return static_cast<ushort>(d | (d << KDir_Thick));
	};
	auto dirBit = [&](KeisenDir d) -> ushort {
		return static_cast<ushort>(thickKeisen ? (d << KDir_Thick) : d);
	};
	auto lineStr = [](ushort bits, bool vertical) -> QString {
		if( vertical )
			return (bits & (KDir_ThickUp | KDir_ThickDown)) ? QStringLiteral("┃") : QStringLiteral("│");
		else
			return (bits & (KDir_ThickLeft | KDir_ThickRight)) ? QStringLiteral("━") : QStringLiteral("─");
	};
	auto arrowStr = [](KeisenDir d) -> QString {
		switch( d ) {
		case KDir_Down:  return QStringLiteral("↑");
		case KDir_Up:    return QStringLiteral("↓");
		case KDir_Right: return QStringLiteral("←");
		default:         return QStringLiteral("→");
		}
	};

	const QChar ch = (ix >= 0 && ix < txt.size()) ? txt[ix] : QChar(u' ');
	const int vc = (ix >= 0) ? visualColOfText(txt.left(qMin(ix, (int)txt.size())), fm, tabWidth) : 0;
	ushort bits = static_cast<ushort>(getKeisenBits(ch) & 0xFF);
	bool fromArrow = false;

	if( bits == 0 ) {
		if( ch == u'→' ) {
			bool th = (ix > 0 && (getKeisenBits(txt[ix - 1]) & KDir_ThickRight) != 0);
			bits = th ? KDir_ThickLeft : KDir_Left;
			fromArrow = true;
		} else if( ch == u'←' ) {
			bool th = (ix + 1 < txt.size() && (getKeisenBits(txt[ix + 1]) & KDir_ThickLeft) != 0);
			bits = th ? KDir_ThickRight : KDir_Right;
			fromArrow = true;
		} else if( ch == u'↓' ) {
			QChar pCh = charAtVisualCol(prev, vc, fm, tabWidth);
			bool th = !prev.isEmpty() ? ((getKeisenBits(pCh) & KDir_ThickDown) != 0) : thickKeisen;
			bits = th ? KDir_ThickUp : KDir_Up;
			fromArrow = true;
		} else if( ch == u'↑' ) {
			QChar nCh = charAtVisualCol(next, vc, fm, tabWidth);
			bool th = !next.isEmpty() ? ((getKeisenBits(nCh) & KDir_ThickUp) != 0) : thickKeisen;
			bits = th ? KDir_ThickDown : KDir_Down;
			fromArrow = true;
		}
	}

	const bool isVertDir = (dir == KDir_Up || dir == KDir_Down);
	if( !erase ) {
		if( bits == 0 ) {
			if( isDst ) return arrowStr(dir);
			return lineStr(dirBit(dir), isVertDir);
		}
		if( !fromArrow ) {
			if( isVertDir && (bits & (KDir_Up | KDir_Down | KDir_ThickUp | KDir_ThickDown)) == 0 ) {
				bool hasL = (ix > 0 && ((getKeisenBits(txt[ix - 1]) & (KDir_Right | KDir_ThickRight)) != 0 || txt[ix - 1] == u'←'));
				bool hasR = (ix + 1 < txt.size() && ((getKeisenBits(txt[ix + 1]) & (KDir_Left | KDir_ThickLeft)) != 0 || txt[ix + 1] == u'→'));
				if( !hasL && hasR )      bits &= ~dirMask(KDir_Left);
				else if( hasL && !hasR ) bits &= ~dirMask(KDir_Right);
			} else if( !isVertDir && (!prev.isEmpty() || !next.isEmpty()) && (bits & (KDir_Left | KDir_Right | KDir_ThickLeft | KDir_ThickRight)) == 0 ) {
				QChar pCh = charAtVisualCol(prev, vc, fm, tabWidth);
				QChar nCh = charAtVisualCol(next, vc, fm, tabWidth);
				bool hasU = ((getKeisenBits(pCh) & (KDir_Down | KDir_ThickDown)) != 0);
				bool hasD = ((getKeisenBits(nCh) & (KDir_Up | KDir_ThickUp)) != 0);
				if( !hasU ) bits &= ~dirMask(KDir_Up);
				if( !hasD ) bits &= ~dirMask(KDir_Down);
			}
		}
		bits = static_cast<ushort>((bits & ~dirMask(dir)) | dirBit(dir));
		const int cnt = ((bits & dirMask(KDir_Up)) ? 1 : 0) + ((bits & dirMask(KDir_Down)) ? 1 : 0)
		              + ((bits & dirMask(KDir_Left)) ? 1 : 0) + ((bits & dirMask(KDir_Right)) ? 1 : 0);
		if( cnt <= 1 )
			return lineStr(bits, (bits & (dirMask(KDir_Up) | dirMask(KDir_Down))) != 0);
		return QString(QChar(revKeisenTable[normalizeToJisKeisenBits(bits, isVertDir ? 1 : 2, thickKeisen)]));
	} else {
		if( bits == 0 ) return QStringLiteral("  ");
		if( (bits & dirMask(dir)) == 0 ) return QString(ch);
		bits &= ~dirMask(dir);
		const int cnt = ((bits & dirMask(KDir_Up)) ? 1 : 0) + ((bits & dirMask(KDir_Down)) ? 1 : 0)
		              + ((bits & dirMask(KDir_Left)) ? 1 : 0) + ((bits & dirMask(KDir_Right)) ? 1 : 0);
		if( cnt == 0 ) return QStringLiteral("  ");
		if( cnt == 1 ) {
			if( (bits & dirMask(oppDir(dir))) != 0 )
				return QStringLiteral("  ");
			return lineStr(bits, (bits & (dirMask(KDir_Up) | dirMask(KDir_Down))) != 0);
		}
		return QString(QChar(revKeisenTable[normalizeToJisKeisenBits(bits)]));
	}
}
}

//----------------------------------------------------------------------
//	SvgCompleter: ```SVG ブロック内の補完ポップアップ（v0.3 から移植）
//----------------------------------------------------------------------
enum class CompleterMode {
	SvgTag,
	SvgElem,
	HtmlTag,
	HtmlEntity,
	FontFamily,
	CssStyle,
	PandocSpan,
	BoxOption,
	ColonDirective,
	ColonInline,
	CodeFence,
	CodeFenceLang,
	Word,
	ViCommand,
};

class SvgCompleter : public QTextEdit
{
public:
	SvgCompleter(QWidget *parent, CompleterMode mode,
	             std::function<void()> onConfirm, std::function<void()> onCancel,
	             const QStringList &customList = {}, int customReplaceBefore = 0,
	             const QString &wordPrefix = QString(), int initialCurIx = 0,
	             const QStringList &customDispList = {})
		: QTextEdit(parent), m_mode(mode), m_onConfirm(std::move(onConfirm)), m_onCancel(std::move(onCancel))
		, m_customReplaceBefore(customReplaceBefore), m_wordPrefix(wordPrefix), m_initialCurIx(initialCurIx)
	{
		static const QStringList kSvgTagList = {
			QStringLiteral(R"(<svg width="" height="">\n  |\n</svg>\n```\n)"),
			QStringLiteral(R"(<svg width="320" height="200">\n  |\n</svg>\n```\n)"),
			QStringLiteral(R"(<svg width="640" height="400">\n  |\n</svg>\n```\n)"),
			QStringLiteral(R"(<svg width="100%" height="100%" viewBox="0 0 320 200">\n  |\n</svg>\n```\n)"),
		};
		static const QStringList kSvgElemList = {
			QStringLiteral(R"(<line x1="" y1="" x2="" y2="" stroke="" stroke-width=""/>\n)"),
			QStringLiteral(R"(<line x1="10" y1="10" x2="200" y2="100" stroke="black" stroke-width="1"/>\n)"),
			QStringLiteral(R"(<rect x="20" y="10" width="100" height="80" rx="10" fill="white" stroke="black" stroke-width="1"/>\n)"),
			QStringLiteral(R"(<circle cx="100" cy="50" r="40" fill="white" stroke="blue" stroke-width="2"/>\n)"),
			QStringLiteral(R"(<ellipse cx="100" cy="50" rx="60" ry="30" fill="yellow" stroke="green" stroke-width="2"/>\n)"),
			QStringLiteral(R"(<polyline points="50 50 100 0 150 50 100 100" fill="white" stroke="orange" stroke-width="2"/>\n)"),
			QStringLiteral(R"(<polygon points="50 50 100 0 150 50 100 100" fill="yellow" stroke="orange" stroke-width="2"/>\n)"),
			QStringLiteral(R"(<text x="20" y="40" font-family="Arial" font-size="24" text-anchor="middle" dominant-baseline="central" dy="" fill="blue">\nHello SVG!\n</text>\n)"),
			QStringLiteral(R"(<path d="" />\n)"),
			QStringLiteral(R"(<path d="\n M 20,100\n L 50,100\n H 100\n V 50\n C 120,20 180,20 200,50\n S 280,80 250,100\n Q 300,150 250,180\n T 150,180\n A 50,50 0 0 1 100,150\n Z\n " \n fill="lightgreen" \n stroke="darkgreen" \n stroke-width="3" \n />)"),
			QStringLiteral(R"SVG(<g fill="yellow" stroke="black" transform="translate(10,20) rotate(30)">\n  \n</g>\n)SVG"),
		};
		static const QStringList kHtmlTagList = {
			QStringLiteral(R"(<br/>)"),
			QStringLiteral(R"(<div id="" class="">|</div>)"),
			QStringLiteral(R"(<font size="5" face="Meiryo" color="#0066cc" id="" class="">|</font>)"),
			QStringLiteral(R"(<img src="|" width="" height="" id="" class=""/>)"),
			QStringLiteral(R"(<style>|</style>)"),
			QStringLiteral(R"(<sub>|</sub>)"),
			QStringLiteral(R"(<sup>|</sup>)"),
			QStringLiteral(R"(<!-- | -->)"),
			QStringLiteral(R"(<!-- align:left -->)"),
			QStringLiteral(R"(<!-- align:center -->)"),
			QStringLiteral(R"(<!-- align:right -->)"),
		};
		static const QStringList kHtmlEntityList = {
			QStringLiteral("&nbsp;"),
			QStringLiteral("&amp;"),
			QStringLiteral("&lt;"),
			QStringLiteral("&gt;"),
			QStringLiteral("&quot;"),
			QStringLiteral("&apos;"),
		};
		static const QStringList kHtmlEntityDispList = {
			QStringLiteral("' ': &nbsp;"),
			QStringLiteral("'&': &amp;"),
			QStringLiteral("'<': &lt;"),
			QStringLiteral("'>': &gt;"),
			QStringLiteral("'\"': &quot;"),
			QStringLiteral("\"'\"" ": &apos;"),
		};
		static const QStringList kCssStyleList = {
			QStringLiteral("background-color: |;"),
			QStringLiteral("color: |;"),
			QStringLiteral("font-family: |;"),
			QStringLiteral("font-size: |;"),
			QStringLiteral("font-style: italic;"),
			QStringLiteral("font-weight: bold;"),
			QStringLiteral("height: |;"),
			QStringLiteral("margin-left: |px;"),
			QStringLiteral("padding-left: |px;"),
			QStringLiteral("text-align: center;"),
			QStringLiteral("text-align: left;"),
			QStringLiteral("text-align: right;"),
			QStringLiteral("text-decoration: line-through;"),
			QStringLiteral("text-decoration: underline;"),
			QStringLiteral("width: |;"),
		};
		static const QStringList kPandocSpanList = {
			QStringLiteral(R"(style="|"})"),
			QStringLiteral(R"(style="color: |;"})"),
			QStringLiteral(R"(style="background-color: |;"})"),
			QStringLiteral(R"(style="color: |; background-color: ;"})"),
			QStringLiteral(R"(style="font-weight: bold;"})"),
			QStringLiteral(R"(style="font-style: italic;"})"),
			QStringLiteral(R"(style="font-size: |;"})"),
			QStringLiteral(R"(style="font-family: |;"})"),
			QStringLiteral(R"(style="text-decoration: underline;"})"),
			QStringLiteral(R"(style="text-decoration: line-through;"})"),
			QStringLiteral(R"(.|})"),
			QStringLiteral(R"(#|})"),
			QStringLiteral(R"(id="" class="|"})"),
		};
		static const QStringList kBoxOptionList = {
			QStringLiteral(">"),
			QStringLiteral("->"),
			QStringLiteral("<->"),
			QStringLiteral("round"),
			QStringLiteral("left"),
			QStringLiteral("center"),
			QStringLiteral("right"),
			QStringLiteral("bg=|"),
			QStringLiteral("color=|"),
		};
		static const QStringList kBoxOptionDispList = {
			QStringLiteral(">       : horizontal layout"),
			QStringLiteral("->      : horizontal with arrow (→)"),
			QStringLiteral("<->     : horizontal with bi-arrow (←→)"),
			QStringLiteral("round   : rounded border"),
			QStringLiteral("left    : align left"),
			QStringLiteral("center  : align center"),
			QStringLiteral("right   : align right"),
			QStringLiteral("bg=     : background color (#RRGGBB / name)"),
			QStringLiteral("color=  : text color (#RRGGBB / name)"),
		};
		static const QStringList kColonDirectiveList = {
			QStringLiteral(":br:"),
			QStringLiteral("::toc"),
			QStringLiteral("::toc depth=|"),
			QStringLiteral("::subtitle |"),
			QStringLiteral("::author |"),
			QStringLiteral("::pagelayout=ON"),
			QStringLiteral("::pagelayout=OFF"),
			QStringLiteral("::columns=|"),
			QStringLiteral("::justify=ON"),
			QStringLiteral("::justify=OFF"),
			QStringLiteral("::fontsize=|"),
			QStringLiteral("::linespacing=|"),
			QStringLiteral("::table-style=grid"),
			QStringLiteral("::table-style=booktabs"),
			QStringLiteral("::table-style=academic-jp"),
			QStringLiteral("::table-align=left"),
			QStringLiteral("::table-align=center"),
			QStringLiteral("::table-align=right"),
			QStringLiteral("::lang=en"),
			QStringLiteral("::lang=jp"),
			QStringLiteral(R"(:::abstract\n|\n:::\n)"),
			QStringLiteral(R"(:::style\n  |\n:::\n)"),
		};
		static const QStringList kColonDirectiveDispList = {
			QStringLiteral(":br:                 : soft line break"),
			QStringLiteral("::toc                : table of contents (depth=2)"),
			QStringLiteral("::toc depth=         : table of contents (custom depth)"),
			QStringLiteral("::subtitle           : centered subtitle"),
			QStringLiteral("::author             : centered author name"),
			QStringLiteral("::pagelayout=ON      : enable page layout mode"),
			QStringLiteral("::pagelayout=OFF     : disable page layout mode"),
			QStringLiteral("::columns=           : column count (0=default, 1-4)"),
			QStringLiteral("::justify=ON         : enable body text justification"),
			QStringLiteral("::justify=OFF        : disable body text justification"),
			QStringLiteral("::fontsize=          : preview font size (e.g. 12pt, 0=default)"),
			QStringLiteral("::linespacing=       : preview line spacing (e.g. 20%, default)"),
			QStringLiteral("::table-style=grid        : standard grid table"),
			QStringLiteral("::table-style=booktabs    : TeX booktabs 3-rule table"),
			QStringLiteral("::table-style=academic-jp : Japanese academic double-top-rule table"),
			QStringLiteral("::table-align=left        : align tables left (default)"),
			QStringLiteral("::table-align=center      : center-align tables"),
			QStringLiteral("::table-align=right       : right-align tables"),
			QStringLiteral("::lang=en                 : English labels (Table / Figure / Eq.)"),
			QStringLiteral("::lang=jp                 : Japanese labels (表 / 図 / 式)"),
			QStringLiteral(":::abstract ... :::  : abstract block (85% width)"),
			QStringLiteral(":::style ... :::     : CSS style block"),
		};
		static const QStringList kColonInlineList = {
			QStringLiteral(":br:"),
		};
		static const QStringList kColonInlineDispList = {
			QStringLiteral(":br:              : soft line break"),
		};
		struct CodeFenceItem {
			const char *lang;
			const char *desc;
		};
		static const CodeFenceItem kCodeFenceItems[] = {
			{ "csv",        "csv         : CSV table block" },
			{ "keisen",     "keisen      : Keisen (box-drawing) block" },
			{ "svg",        "svg         : SVG diagram block" },
			{ "c++",        "c++         : C++ (syntax highlight)" },
			{ "java",       "java        : Java (syntax highlight)" },
			{ "javascript", "javascript  : JavaScript (syntax highlight)" },
			{ "python",     "python      : Python (syntax highlight)" },
			{ "typescript", "typescript  : TypeScript (syntax highlight)" },
			{ "",           "(plain)     : Plain code block" },
		};
		QStringList dispList;
		if( mode == CompleterMode::SvgTag ) {
			m_cmplList = kSvgTagList;
			dispList = kSvgTagList;
		} else if( mode == CompleterMode::HtmlTag ) {
			m_cmplList = kHtmlTagList;
			dispList = kHtmlTagList;
		} else if( mode == CompleterMode::HtmlEntity ) {
			m_cmplList = kHtmlEntityList;
			dispList = kHtmlEntityDispList;
		} else if( mode == CompleterMode::FontFamily ) {
			m_cmplList = QFontDatabase::families();
			dispList = m_cmplList;
		} else if( mode == CompleterMode::CssStyle ) {
			m_cmplList = kCssStyleList;
			dispList = kCssStyleList;
		} else if( mode == CompleterMode::PandocSpan ) {
			m_cmplList = kPandocSpanList;
			dispList = kPandocSpanList;
		} else if( mode == CompleterMode::BoxOption ) {
			m_cmplList = kBoxOptionList;
			dispList = kBoxOptionDispList;
		} else if( mode == CompleterMode::ColonDirective ) {
			m_cmplList = kColonDirectiveList;
			dispList = kColonDirectiveDispList;
		} else if( mode == CompleterMode::ColonInline ) {
			m_cmplList = kColonInlineList;
			dispList = kColonInlineDispList;
		} else if( mode == CompleterMode::CodeFence || mode == CompleterMode::CodeFenceLang ) {
			const bool withClosing = (mode == CompleterMode::CodeFence);
			for( const CodeFenceItem &it : kCodeFenceItems ) {
				const QString lang = QString::fromLatin1(it.lang);
				if( !withClosing && lang.isEmpty() )
					continue;
				m_cmplList.append(withClosing ? (lang + QStringLiteral(R"(\n|\n```\n)")) : lang);
				dispList.append(QString::fromLatin1(it.desc));
			}
		} else if( mode == CompleterMode::Word ) {
			m_cmplList = customList;
			dispList = customList;
		} else if( mode == CompleterMode::ViCommand ) {
			m_cmplList = customList;
			dispList = customDispList.isEmpty() ? customList : customDispList;
		} else {
			m_cmplList = kSvgElemList;
			dispList = kSvgElemList;
		}
		m_allCmplList = m_cmplList;
		m_allDispList = dispList;
		QTextCursor cur = textCursor();
		for( const QString &txt : dispList )
			cur.insertText(txt + QLatin1Char('\n'));
		if( !m_cmplList.isEmpty() )
			m_curIx = qBound(0, initialCurIx, static_cast<int>(m_cmplList.size()) - 1);
		highlightCurLine();
	}

	CompleterMode mode() const { return m_mode; }
	bool isEmpty() const { return m_cmplList.isEmpty(); }
	const QString &completerText() const {
		if( m_cmplList.isEmpty() || m_curIx < 0 || m_curIx >= m_cmplList.size() ) {
			static const QString kEmpty;
			return kEmpty;
		}
		return m_cmplList[m_curIx];
	}
	int replaceCharsBefore() const {
		if( m_mode == CompleterMode::Word || m_mode == CompleterMode::ColonDirective || m_mode == CompleterMode::ColonInline )
			return m_customReplaceBefore;
		return (m_mode == CompleterMode::HtmlTag || m_mode == CompleterMode::HtmlEntity) ? 1 : 0;
	}
	void setLiveEditCallbacks(std::function<void(const QString &)> onTypeChar, std::function<void()> onBackspace) {
		m_onTypeChar = std::move(onTypeChar);
		m_onBackspace = std::move(onBackspace);
	}
	void setInitialFilter(const QString &filter) {
		if( m_mode == CompleterMode::ColonDirective && !filter.isEmpty() ) {
			m_filterText = filter;
			applyColonFilter();
		}
	}

protected:
	void keyPressEvent(QKeyEvent *e) override {
		if( e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter ) {
			if( !m_cmplList.isEmpty() && m_onConfirm ) m_onConfirm();
			return;
		}
		if( e->key() == Qt::Key_Escape ) {
			if( m_onCancel ) m_onCancel();
			return;
		}
		const bool ctrl = (e->modifiers() & Qt::ControlModifier) != 0;
		const bool alt = (e->modifiers() & Qt::AltModifier) != 0;
		if( m_mode == CompleterMode::ViCommand ) {
			if( e->key() == Qt::Key_Backspace ) {
				if( !m_filterText.isEmpty() ) {
					m_filterText.chop(1);
					applyViCommandFilter();
				} else {
					if( m_onCancel ) m_onCancel();
				}
				return;
			}
			const QString txt = e->text();
			if( !ctrl && !alt && !txt.isEmpty() && txt[0] >= QChar(0x20) && txt[0] != QChar(0x7f) ) {
				const QString nextFilter = m_filterText + txt;
				int exactIx = -1;
				int prefixMatches = 0;
				bool hasLongerMatch = false;
				for( int i = 0; i < m_allCmplList.size(); ++i ) {
					const QString &cand = m_allCmplList[i];
					if( cand == nextFilter ) {
						exactIx = i;
						++prefixMatches;
					} else if( cand.startsWith(nextFilter, Qt::CaseSensitive) ) {
						++prefixMatches;
						hasLongerMatch = true;
					}
				}
				if( exactIx >= 0 && !hasLongerMatch ) {
					m_cmplList = { m_allCmplList[exactIx] };
					m_curIx = 0;
					if( m_onConfirm ) m_onConfirm();
					return;
				}
				if( prefixMatches > 0 ) {
					m_filterText = nextFilter;
					applyViCommandFilter();
				}
				return;
			}
		}
		if( m_mode == CompleterMode::ColonDirective ) {
			if( e->key() == Qt::Key_Backspace ) {
				if( !m_filterText.isEmpty() ) {
					m_filterText.chop(1);
					if( m_customReplaceBefore > 0 )
						--m_customReplaceBefore;
					if( m_onBackspace ) m_onBackspace();
					applyColonFilter();
				} else {
					if( m_onBackspace ) m_onBackspace();
					if( m_onCancel ) m_onCancel();
				}
				return;
			}
			const QString txt = e->text();
			if( !ctrl && !alt && !txt.isEmpty() && txt[0] >= QChar(0x20) && txt[0] != QChar(0x7f) ) {
				m_filterText.append(txt);
				m_customReplaceBefore += static_cast<int>(txt.size());
				if( m_onTypeChar ) m_onTypeChar(txt);
				applyColonFilter();
				return;
			}
		}
		if( m_cmplList.isEmpty() ) {
			QTextEdit::keyPressEvent(e);
			return;
		}
		if( e->key() == Qt::Key_Home ) {
			m_curIx = 0;
			highlightCurLine();
			return;
		}
		if( e->key() == Qt::Key_End ) {
			m_curIx = static_cast<int>(m_cmplList.size()) - 1;
			highlightCurLine();
			return;
		}
		if( e->key() == Qt::Key_Up || (ctrl && e->key() == Qt::Key_K) ) {
			if( m_curIx > 0 ) {
				--m_curIx;
				highlightCurLine();
			}
			return;
		}
		if( e->key() == Qt::Key_Down || (ctrl && e->key() == Qt::Key_J) ) {
			if( m_curIx + 1 < m_cmplList.size() ) {
				++m_curIx;
				highlightCurLine();
			}
			return;
		}
		if( e->key() == Qt::Key_PageUp ) {
			m_curIx = qMax(0, m_curIx - 10);
			highlightCurLine();
			return;
		}
		if( e->key() == Qt::Key_PageDown ) {
			m_curIx = qMin(static_cast<int>(m_cmplList.size()) - 1, m_curIx + 10);
			highlightCurLine();
			return;
		}
		const QString txt = e->text();
		if( !txt.isEmpty() ) {
			if( m_mode == CompleterMode::HtmlEntity ) {
				static const QString kEntityChars = QStringLiteral(" &<>\"'");
				const QChar ch = txt[0];
				const qsizetype found = kEntityChars.indexOf(ch);
				if( found >= 0 && found < m_cmplList.size() ) {
					m_curIx = static_cast<int>(found);
					highlightCurLine();
					viewport()->update();
					return;
				}
			}
			const QString lead = (m_mode == CompleterMode::HtmlEntity)
				? QStringLiteral("&")
				: (m_mode == CompleterMode::Word
					? m_wordPrefix
					: ((m_mode == CompleterMode::FontFamily || m_mode == CompleterMode::CssStyle || m_mode == CompleterMode::PandocSpan || m_mode == CompleterMode::BoxOption || m_mode == CompleterMode::ColonDirective || m_mode == CompleterMode::ColonInline || m_mode == CompleterMode::CodeFence || m_mode == CompleterMode::CodeFenceLang || m_mode == CompleterMode::ViCommand) ? QString() : QStringLiteral("<")));
			int ix = m_curIx;
			for( ;; ) {
				if( ++ix >= m_cmplList.size() ) ix = 0;
				if( ix == m_curIx ) break;
				QStringView target = m_cmplList[ix];
				if( m_mode == CompleterMode::ColonDirective || m_mode == CompleterMode::ColonInline ) {
					qsizetype k = 0;
					while( k < target.size() && target[k] == QChar(':') )
						++k;
					target = target.mid(k);
				}
				if( target.startsWith(lead + txt, Qt::CaseInsensitive) ) {
					m_curIx = ix;
					highlightCurLine();
					viewport()->update();
					return;
				}
			}
			return;
		}
		QTextEdit::keyPressEvent(e);
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		QTextEdit::mouseReleaseEvent(e);
		if( e->button() == Qt::LeftButton && !m_cmplList.isEmpty() ) {
			const int bn = textCursor().block().blockNumber();
			m_curIx = qBound(0, bn, static_cast<int>(m_cmplList.size()) - 1);
			highlightCurLine();
		}
	}

	void mouseDoubleClickEvent(QMouseEvent *e) override {
		QTextEdit::mouseDoubleClickEvent(e);
		if( e->button() == Qt::LeftButton && !m_cmplList.isEmpty() ) {
			const int bn = textCursor().block().blockNumber();
			m_curIx = qBound(0, bn, static_cast<int>(m_cmplList.size()) - 1);
			highlightCurLine();
			if( m_onConfirm ) m_onConfirm();
		}
	}

private:
	void applyViCommandFilter() {
		QStringList newCmpl;
		QStringList newDisp;
		if( m_filterText.isEmpty() ) {
			newCmpl = m_allCmplList;
			newDisp = m_allDispList;
		} else {
			for( qsizetype i = 0; i < m_allCmplList.size() && i < m_allDispList.size(); ++i ) {
				if( m_allCmplList[i].startsWith(m_filterText, Qt::CaseSensitive) ) {
					newCmpl.append(m_allCmplList[i]);
					newDisp.append(m_allDispList[i]);
				}
			}
		}
		m_cmplList = std::move(newCmpl);
		clear();
		QTextCursor cur = textCursor();
		if( m_cmplList.isEmpty() ) {
			cur.insertText(QStringLiteral("(no match)\n"));
			m_curIx = 0;
		} else {
			for( const QString &txt : newDisp )
				cur.insertText(txt + QLatin1Char('\n'));
			m_curIx = 0;
			highlightCurLine();
		}
		viewport()->update();
	}

	void applyColonFilter() {
		QStringList newCmpl;
		QStringList newDisp;
		if( m_filterText.isEmpty() ) {
			newCmpl = m_allCmplList;
			newDisp = m_allDispList;
		} else {
			for( qsizetype i = 0; i < m_allCmplList.size() && i < m_allDispList.size(); ++i ) {
				QString cmdPart = m_allCmplList[i];
				const qsizetype nlPos = cmdPart.indexOf(QStringLiteral("\\n"));
				if( nlPos >= 0 ) cmdPart = cmdPart.left(nlPos);
				cmdPart.remove(QChar('|'));
				qsizetype k = 0;
				while( k < cmdPart.size() && cmdPart[k] == QChar(':') ) ++k;
				const QStringView stripped = QStringView(cmdPart).mid(k);
				if( stripped.startsWith(m_filterText, Qt::CaseInsensitive)
					|| cmdPart.startsWith(m_filterText, Qt::CaseInsensitive) ) {
					newCmpl.append(m_allCmplList[i]);
					newDisp.append(m_allDispList[i]);
				}
			}
		}
		m_cmplList = std::move(newCmpl);
		clear();
		QTextCursor cur = textCursor();
		if( m_cmplList.isEmpty() ) {
			cur.insertText(QStringLiteral("(no match)\n"));
			m_curIx = 0;
		} else {
			for( const QString &txt : newDisp )
				cur.insertText(txt + QLatin1Char('\n'));
			m_curIx = m_filterText.isEmpty()
				? qBound(0, m_initialCurIx, static_cast<int>(m_cmplList.size()) - 1)
				: 0;
			highlightCurLine();
		}
		viewport()->update();
	}

	void highlightCurLine() {
		if( m_cmplList.isEmpty() )
			return;
		QTextCursor cursor = textCursor();
		QTextBlock block = document()->begin();
		int ln = 0;
		QTextCharFormat fmtSel, fmtDef;
		const bool isDark = palette().color(QPalette::Base).lightness() < 128;
		fmtSel.setBackground(isDark ? QColor(55, 85, 130) : QColor(220, 220, 220));
		fmtDef.setBackground(Qt::transparent);
		while( block.isValid() ) {
			cursor.setPosition(block.position());
			cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
			cursor.mergeCharFormat(ln == m_curIx ? fmtSel : fmtDef);
			block = block.next();
			++ln;
		}
		block = document()->findBlockByNumber(m_curIx);
		if( m_curIx == m_cmplList.size() - 1 )
			cursor.movePosition(QTextCursor::End);
		else if( block.isValid() )
			cursor.setPosition(block.position());
		setTextCursor(cursor);
		ensureCursorVisible();
	}

	CompleterMode m_mode = CompleterMode::SvgElem;
	int m_curIx = 0;
	int m_initialCurIx = 0;
	QStringList m_cmplList;
	QStringList m_allCmplList;
	QStringList m_allDispList;
	QString m_filterText;
	std::function<void()> m_onConfirm;
	std::function<void()> m_onCancel;
	std::function<void(const QString &)> m_onTypeChar;
	std::function<void()> m_onBackspace;
	int m_customReplaceBefore = 0;
	QString m_wordPrefix;
};

TextEdit::TextEdit(QWidget *parent)
	: QAbstractScrollArea(parent), m_cursor(&m_doc), m_placeholderText(tr("Enter Markdown here..."))
{
	setFont(defaultEditorFont());
	setFocusPolicy(Qt::StrongFocus);
	setAttribute(Qt::WA_InputMethodEnabled, true);
	setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
	setAcceptDrops(true);
	viewport()->setAcceptDrops(true);
	viewport()->setMouseTracking(true);
	viewport()->setCursor(Qt::IBeamCursor);
	setVerticalScrollBar(new SearchMarkerScrollBar(this));
	m_lineNumberArea = new LineNumberArea(this);
	setViewportMargins(lineNumberAreaWidth(), 0, 0, 0);
	updateLineNumberAreaGeometry();
	connect(verticalScrollBar(), &QScrollBar::valueChanged, this,
			[this](int) {
				viewport()->update();
				m_lineNumberArea->update();
				if( hasFocus() )
					updateImeCursorPos();
			});
	m_blinkTimer = new QTimer(this);
	m_blinkTimer->setInterval(500);
	connect(m_blinkTimer, &QTimer::timeout, this, [this]() {
		if( m_cursor.hasSelection() )
			return;
		m_caretVisible = !m_caretVisible;
		const int lh = lineHeight();
		const int top = verticalScrollBar()->value();
		const bool isViBlock = (m_vi.isEnabled() && m_vi.mode() == ViMode::VisualBlock && !(m_diffMode && !m_diffRows.isEmpty()));
		const int cv = isViBlock
			? m_vi.blockCursorVL()
			: displayRowForViewLine(m_doc.lineMgr().viewLineAtPos(m_cursor.position()));
		if( cv >= top && cv < top + pageLines() + 2 ) {
			viewport()->update(QRect(0, (cv - top) * lh, viewport()->width(), lh));
		}
	});
	m_searchMarkerTimer = new QTimer(this);
	m_searchMarkerTimer->setSingleShot(true);
	m_searchMarkerTimer->setInterval(120);
	connect(m_searchMarkerTimer, &QTimer::timeout, this, &TextEdit::updateSearchMarkers);
}

void TextEdit::setPlainText(const QString &text)
{
	m_preedit.clear();
	m_preeditCursor = 0;
	m_dragging = false;
	m_dragPending = false;
	m_wordDragging = false;
	m_lineDragging = false;
	m_lineAnchor = -1;
	m_hoverFoldLine = -1;
	m_hintEditedLine = -1;
	m_dropIndicatorVisible = false;
	m_bracketCacheValid = false;
	closeSvgCompleter();
	m_doc.setPlainText(text);
	m_cursor.setPosition(0);
	verticalScrollBar()->setValue(0);
	updateWrapWidth();
	updateScrollBars();
	updateSearchMarkers();
	viewport()->update();
	m_lineNumberArea->update();
}

void TextEdit::setTextCursor(const TextCursor &cursor)
{
	if( cursor.document() == &m_doc )
		m_cursor = cursor;
	else
		m_cursor.setPosition(cursor.position());
	afterChange();
}

void TextEdit::setLineSpacing(int extraPx)
{
	m_lineSpacing = extraPx < 0 ? 0 : extraPx;
	updateScrollBars();
	viewport()->update();
	m_lineNumberArea->update();
}

void TextEdit::setEditorFont(const QFont &f)
{
	QFont font = f;
	font.setStyleHint(QFont::Monospace);
	setFont(font);
	setViewportMargins(lineNumberAreaWidth(), 0, 0, 0);
	updateLineNumberAreaGeometry();
	updateWrapWidth();
	updateScrollBars();
	updateSearchMarkers();
	viewport()->update();
	m_lineNumberArea->update();
}

void TextEdit::setMarkdownHighlight(bool enabled)
{
	if( m_markdownHighlight == enabled ) return;
	m_markdownHighlight = enabled;
	updateSearchMarkers();
	viewport()->update();
}

void TextEdit::setHeadingColor(const QColor &color)
{
	if( !color.isValid() || m_headingColor == color ) return;
	m_headingColor = color;
	updateSearchMarkers();
	viewport()->update();
}

void TextEdit::setEmphasisColor(const QColor &color)
{
	if( !color.isValid() || m_emphasisColor == color ) return;
	m_emphasisColor = color;
	viewport()->update();
}

void TextEdit::setControlMarkColor(const QColor &color)
{
	if( !color.isValid() || m_controlMarkColor == color ) return;
	m_controlMarkColor = color;
	viewport()->update();
}

void TextEdit::setSelectionColor(const QColor &color)
{
	if( !color.isValid() || m_selectionColor == color ) return;
	m_selectionColor = color;
	viewport()->update();
}

void TextEdit::setSearchMatchColor(const QColor &color)
{
	if( !color.isValid() || m_searchMatchColor == color ) return;
	m_searchMatchColor = color;
	updateSearchMarkers();
	viewport()->update();
}

void TextEdit::setLineNumBgColor(const QColor &color)
{
	if( !color.isValid() || m_lineNumBgColor == color ) return;
	m_lineNumBgColor = color;
	if( m_lineNumberArea ) m_lineNumberArea->update();
}

void TextEdit::setSavedLineColor(const QColor &color)
{
	if( !color.isValid() || m_savedLineColor == color ) return;
	m_savedLineColor = color;
	if( m_lineNumberArea ) m_lineNumberArea->update();
}

void TextEdit::setModifiedLineColor(const QColor &color)
{
	if( !color.isValid() || m_modifiedLineColor == color ) return;
	m_modifiedLineColor = color;
	if( m_lineNumberArea ) m_lineNumberArea->update();
}

void TextEdit::setSearchHighlight(const QString &pattern, bool ignoreCase, bool useRegExp)
{
	m_searchHighlightPat = pattern;
	if( pattern.isEmpty() ) {
		m_searchHighlightRe = QRegularExpression();
	} else {
		const QString eff = useRegExp ? pattern : QRegularExpression::escape(pattern);
		const QRegularExpression::PatternOptions opts = ignoreCase
			? QRegularExpression::CaseInsensitiveOption : QRegularExpression::NoPatternOption;
		QRegularExpression re(eff, opts);
		if( !re.isValid() )
			re = QRegularExpression(QRegularExpression::escape(pattern), opts);
		m_searchHighlightRe = re;
	}
	updateSearchMarkers();
	viewport()->update();
}

void TextEdit::clearSearchHighlight()
{
	if( m_searchHighlightPat.isEmpty() ) return;
	m_searchHighlightPat.clear();
	m_searchHighlightRe = QRegularExpression();
	updateSearchMarkers();
	viewport()->update();
}

void TextEdit::updateSearchMarkers()
{
	auto *sb = dynamic_cast<SearchMarkerScrollBar *>(verticalScrollBar());
	if( !sb ) return;
	const bool hasSearch = !m_searchHighlightPat.isEmpty() && m_searchHighlightRe.isValid();
	if( !m_markdownHighlight && !hasSearch ) {
		sb->clearMarkers();
		return;
	}
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const int totalRows = totalDisplayRows();
	if( totalRows <= 0 ) {
		sb->clearMarkers();
		return;
	}
	QVector<int> headingVLines;
	QVector<int> matchVLines;
	const int nLines = mgr.lineCount();
	for( int ln = 0; ln < nLines; ++ln ) {
		if( mgr.isLineHidden(ln) ) continue;
		const bool isH = m_markdownHighlight && mgr.lineType(ln) == LineMgr::LT_HEADING;
		bool isM = false;
		if( hasSearch ) {
			QString text = m_doc.findBlockByNumber(ln).text();
			if( text.endsWith(QChar('\n')) ) text.chop(1);
			if( !text.isEmpty() && m_searchHighlightRe.match(text).hasMatch() )
				isM = true;
		}
		if( isH || isM ) {
			const int dispRow = displayRowForViewLine(mgr.lineToViewLine(ln));
			if( isH ) headingVLines.push_back(dispRow);
			if( isM ) matchVLines.push_back(dispRow);
		}
	}
	sb->setMarkers(std::move(headingVLines), m_headingColor, std::move(matchVLines), m_searchMatchColor, totalRows);
}

QString TextEdit::wordAtCursor() const
{
	TextDocument::pos_t s = 0, e = 0;
	wordBoundsAt(m_cursor.position(), s, e);
	if( e <= s ) return QString();
	QString res;
	res.reserve(static_cast<qsizetype>(e - s));
	for( TextDocument::pos_t i = s; i < e; ++i )
		res.append(m_doc.characterAt(i));
	return res;
}

void TextEdit::setTabWidth(int width)
{
	m_doc.lineMgr().setTabWidth(width);
	updateScrollBars();
	viewport()->update();
	m_lineNumberArea->update();
}

void TextEdit::undo()
{
	if( !m_doc.canUndo() ) return;
	m_preedit.clear();
	m_preeditCursor = 0;
	const bool reopenBlock = m_doc.undoMgr().isBlockOpened();
	if( reopenBlock )
		m_doc.undoMgr().closeBlock();
	int pos = m_doc.undo();
	if( reopenBlock )
		m_doc.undoMgr().openBlock();
	m_cursor.setPosition(pos);
	afterChange(true);
}

void TextEdit::redo()
{
	if( !m_doc.canRedo() ) return;
	m_preedit.clear();
	m_preeditCursor = 0;
	const bool reopenBlock = m_doc.undoMgr().isBlockOpened();
	if( reopenBlock )
		m_doc.undoMgr().closeBlock();
	int pos = m_doc.redo();
	if( reopenBlock )
		m_doc.undoMgr().openBlock();
	m_cursor.setPosition(pos);
	afterChange(true);
}

namespace {
bool isSupportedImageExt(const QString &ext)
{
	return ext == QStringLiteral("png")
		|| ext == QStringLiteral("jpg")
		|| ext == QStringLiteral("jpeg")
		|| ext == QStringLiteral("gif")
		|| ext == QStringLiteral("webp")
		|| ext == QStringLiteral("bmp")
		|| ext == QStringLiteral("svg");
}

bool hasOnlyLocalImageUrls(const QMimeData *md)
{
	if( !md || !md->hasUrls() )
		return false;
	bool anyImage = false;
	for( const QUrl &url : md->urls() ) {
		if( !url.isLocalFile() )
			return false;
		const QFileInfo fi(url.toLocalFile());
		if( !fi.exists() || !fi.isFile() || !isSupportedImageExt(fi.suffix().toLower()) )
			return false;
		anyImage = true;
	}
	return anyImage;
}

constexpr qint64 kMaxEmbeddedImageBytes = 10 * 1024 * 1024;	//	10MB 上限

QString wrapBase64Lines(const QByteArray &raw, int lineLen = 76)
{
	const QByteArray b64 = raw.toBase64();
	if( b64.isEmpty() )
		return QString();
	QString out;
	out.reserve(b64.size() + b64.size() / qMax(1, lineLen) + 2);
	for( qsizetype i = 0; i < b64.size(); i += lineLen ) {
		if( i > 0 )
			out.append(QChar('\n'));
		out.append(QString::fromLatin1(b64.constData() + i, static_cast<qsizetype>(qMin<qsizetype>(lineLen, b64.size() - i))));
	}
	return out;
}

bool isClipboardTextOnlyImageUrl(const QString &text)
{
	const QString t = text.trimmed();
	if( t.isEmpty() )
		return true;
	if( t.contains(QChar('\n')) || t.contains(QChar('\r')) )
		return false;
	return t.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)
		|| t.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)
		|| t.startsWith(QStringLiteral("file://"), Qt::CaseInsensitive)
		|| t.startsWith(QStringLiteral("data:image/"), Qt::CaseInsensitive);
}

QString buildBase64ImageFencesFromUrls(const QMimeData *md, QWidget *parentForWarn = nullptr)
{
	QString out;
	if( !md || !md->hasUrls() )
		return out;
	for( const QUrl &url : md->urls() ) {
		if( !url.isLocalFile() )
			continue;
		const QString localPath = url.toLocalFile();
		const QFileInfo fi(localPath);
		if( !fi.exists() || !fi.isFile() )
			continue;
		const QString ext = fi.suffix().toLower();
		if( !isSupportedImageExt(ext) )
			continue;
		if( fi.size() > kMaxEmbeddedImageBytes ) {
			if( parentForWarn ) {
				QMessageBox::warning(
					parentForWarn,
					QObject::tr("Image Too Large"),
					QObject::tr("The image file '%1' exceeds the 10 MB limit for embedded images.")
						.arg(fi.fileName()));
			}
			continue;
		}
		QFile f(localPath);
		if( f.open(QIODevice::ReadOnly) ) {
			const QByteArray raw = f.readAll();
			if( raw.isEmpty() )
				continue;
			if( ext == QStringLiteral("svg") ) {
				QString svgTxt = QString::fromUtf8(raw);
				svgTxt.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
				svgTxt.replace(QChar('\r'), QChar('\n'));
				while( svgTxt.endsWith(QChar('\n')) )
					svgTxt.chop(1);
				out += QStringLiteral("```svg\n%1\n```\n").arg(svgTxt);
			} else {
				out += QStringLiteral("```%1 base64\n%2\n```\n")
					.arg(ext, wrapBase64Lines(raw));
			}
		}
	}
	return out;
}

void setClipboardWithBoxFlag(const QString &text, bool isBox)
{
	if( isBox ) {
		auto *mime = new QMimeData();
		mime->setText(text);
		mime->setData(QString::fromLatin1(TextCursor::kBoxMimeType), QByteArrayLiteral("1"));
		QApplication::clipboard()->setMimeData(mime);
	} else {
		QApplication::clipboard()->setText(text);
	}
}
}

void TextEdit::cut()
{
	if( !m_cursor.hasSelection() ) return;
	const bool isBox = m_cursor.isBoxSelection();
	setClipboardWithBoxFlag(m_cursor.selectedText(), isBox);
	if( isBox )
		m_cursor.replaceBoxSelectionWithSpaces();
	else
		replaceRangeKeepingKeisen(m_cursor.selectionStart(), m_cursor.selectionEnd(), QString());
	afterChange(true);
}

void TextEdit::copy()
{
	if( !m_cursor.hasSelection() ) return;
	setClipboardWithBoxFlag(m_cursor.selectedText(), m_cursor.isBoxSelection());
}

void TextEdit::paste()
{
	const QMimeData *md = QApplication::clipboard()->mimeData();
	if( md && md->hasFormat(QString::fromLatin1(TextCursor::kBoxMimeType)) ) {
		const QString t = md->text();
		if( t.isEmpty() ) return;
		m_cursor.pasteBoxOverwrite(t);
		afterChange(true);
		return;
	}
	QString imageFenceText = buildBase64ImageFencesFromUrls(md, this);
	if( imageFenceText.isEmpty() && md && md->hasImage() && isClipboardTextOnlyImageUrl(md->text()) ) {
		const QImage img = qvariant_cast<QImage>(md->imageData());
		if( !img.isNull() ) {
			QByteArray pngBytes;
			QBuffer buf(&pngBytes);
			if( buf.open(QIODevice::WriteOnly) && img.save(&buf, "PNG") && !pngBytes.isEmpty() ) {
				if( pngBytes.size() > kMaxEmbeddedImageBytes ) {
					QMessageBox::warning(
						this,
						tr("Image Too Large"),
						tr("The clipboard image exceeds the 10 MB limit for embedded images."));
					return;
				}
				imageFenceText = QStringLiteral("```png base64\n%1\n```\n")
					.arg(wrapBase64Lines(pngBytes));
			}
		}
	}
	if( !imageFenceText.isEmpty() ) {
		if( m_cursor.isBoxSelection() )
			m_cursor.removeSelectedText();
		const TextDocument::pos_t s = m_cursor.hasSelection() ? m_cursor.selectionStart() : m_cursor.position();
		const TextDocument::pos_t e = m_cursor.hasSelection() ? m_cursor.selectionEnd() : m_cursor.position();
		const ViewLineMgr &mgr = m_doc.lineMgr();
		if( s > mgr.lineStartPos(mgr.lineAtPos(s)) )
			imageFenceText.prepend(QChar('\n'));
		replaceRangeKeepingKeisen(s, e, imageFenceText);
		afterChange(true);
		return;
	}
	QString t = QApplication::clipboard()->text();
	if( t.isEmpty() ) return;
	t.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	t.replace(QChar('\r'), QChar('\n'));
	if( m_cursor.isBoxSelection() )
		m_cursor.removeSelectedText();
	const TextDocument::pos_t s = m_cursor.hasSelection() ? m_cursor.selectionStart() : m_cursor.position();
	const TextDocument::pos_t e = m_cursor.hasSelection() ? m_cursor.selectionEnd() : m_cursor.position();
	replaceRangeKeepingKeisen(s, e, t);
	afterChange(true);
}

void TextEdit::selectAll()
{
	m_cursor.setPosition(0);
	m_cursor.setPosition(m_doc.characterCount(), TextCursor::KeepAnchor);
	afterChange(false);
}

namespace {
TextDocument::pos_t findCheckboxMarkPos(const TextDocument &doc, int line)
{
	const ViewLineMgr &mgr = doc.lineMgr();
	if( line < 0 || line >= mgr.lineCount() )
		return -1;
	const LineMgr::LineType lt = mgr.lineType(line);
	if( lt != LineMgr::LT_CHECKBOX && lt != LineMgr::LT_TABLE )
		return -1;
	const TextDocument::pos_t lineStart = mgr.lineStartPos(line);
	const TextDocument::pos_t lineLen = mgr.lineLength(line);
	TextDocument::pos_t i = 0;
	while( i < lineLen && (doc.characterAt(lineStart + i) == QChar(' ') || doc.characterAt(lineStart + i) == QChar('\t')) )
		++i;
	//	BOX 先頭行（"[] - [ ] ..." / "[]{opt} - [ ] ..."）のプレフィックスをスキップ
	if( lt == LineMgr::LT_TABLE && i + 2 < lineLen
		&& doc.characterAt(lineStart + i) == QChar('[') && doc.characterAt(lineStart + i + 1) == QChar(']') )
	{
		TextDocument::pos_t after = i + 2;
		if( after < lineLen && doc.characterAt(lineStart + after) == QChar('{') ) {
			++after;
			while( after < lineLen && doc.characterAt(lineStart + after) != QChar('}') )
				++after;
			if( after < lineLen && doc.characterAt(lineStart + after) == QChar('}') )
				++after;
			else
				after = i;
		}
		if( after > i && after < lineLen && doc.characterAt(lineStart + after) == QChar(' ') ) {
			i = after + 1;
			while( i < lineLen && (doc.characterAt(lineStart + i) == QChar(' ') || doc.characterAt(lineStart + i) == QChar('\t')) )
				++i;
		}
	}
	if( i + 6 > lineLen )
		return -1;
	const QChar marker = doc.characterAt(lineStart + i);
	if( marker != QChar('-') && marker != QChar('*') && marker != QChar('+') )
		return -1;
	const QChar sp1 = doc.characterAt(lineStart + i + 1);
	if( sp1 != QChar(' ') && sp1 != QChar('\t') )
		return -1;
	if( doc.characterAt(lineStart + i + 2) != QChar('[') || doc.characterAt(lineStart + i + 4) != QChar(']') )
		return -1;
	const QChar chk = doc.characterAt(lineStart + i + 3);
	if( chk != QChar(' ') && chk != QChar('x') && chk != QChar('X') )
		return -1;
	const QChar sp2 = doc.characterAt(lineStart + i + 5);
	if( sp2 != QChar(' ') && sp2 != QChar('\t') )
		return -1;
	return lineStart + i + 3;
}
}

void TextEdit::toggleCheckboxAtLine(int line, bool checked)
{
	const TextDocument::pos_t chkPos = findCheckboxMarkPos(m_doc, line);
	if( chkPos < 0 )
		return;
	const QChar target = checked ? QChar('x') : QChar(' ');
	if( m_doc.characterAt(chkPos) == target )
		return;
	m_doc.replace(chkPos, chkPos + 1, QString(target));
	m_doc.undoMgr().prohibitMergeUndo();
	m_hintEditedLine = line;
	afterChange(true);
}

bool TextEdit::toggleCheckboxAtLine(int line)
{
	const TextDocument::pos_t chkPos = findCheckboxMarkPos(m_doc, line);
	if( chkPos < 0 )
		return false;
	const bool nowChecked = (m_doc.characterAt(chkPos) != QChar(' '));
	toggleCheckboxAtLine(line, !nowChecked);
	return true;
}

bool TextEdit::toggleCheckboxAtCursor()
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const int ln = mgr.lineAtPos(m_cursor.position());
	return toggleCheckboxAtLine(ln);
}

namespace {
bool isCsvFenceLine(const QString &line)
{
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
	return after.size() >= 2 && after.front() == QChar('{') && after.back() == QChar('}');
}

bool isAnyFenceLine(const QString &line)
{
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') )
		++i;
	return QStringView(line).mid(i).startsWith(u"```");
}

bool isClosingFenceLine(const QString &line)
{
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') )
		++i;
	qsizetype ticks = 0;
	while( i + ticks < line.size() && line[i + ticks] == QChar('`') )
		++ticks;
	if( ticks < 3 )
		return false;
	for( qsizetype k = i + ticks; k < line.size(); ++k ) {
		if( !line[k].isSpace() )
			return false;
	}
	return true;
}

bool parseCsvRow(const QString &line, bool &inQuotes, QStringList &curFields, QString &curField)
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
		curField.append(QStringLiteral(":br:"));
		return false;
	}
	curFields.append(curField.trimmed());
	return true;
}

bool splitGfmRow(const QString &line, QStringList &outCells)
{
	outCells.clear();
	const QString trimmed = line.trimmed();
	if( trimmed.isEmpty() )
		return false;
	bool hasPipe = false;
	for( qsizetype i = 0; i < trimmed.size(); ++i ) {
		if( trimmed[i] == QChar('\\') ) { ++i; continue; }
		if( trimmed[i] == QChar('|') ) { hasPipe = true; break; }
	}
	if( !hasPipe )
		return false;
	qsizetype start = 0;
	qsizetype end = trimmed.size();
	if( start < end && trimmed[start] == QChar('|') )
		++start;
	if( end > start && trimmed[end - 1] == QChar('|') ) {
		qsizetype bs = 0;
		for( qsizetype k = end - 2; k >= start && trimmed[k] == QChar('\\'); --k )
			++bs;
		if( (bs % 2) == 0 )
			--end;
	}
	QString cell;
	for( qsizetype i = start; i < end; ++i ) {
		if( trimmed[i] == QChar('\\') && i + 1 < end && trimmed[i + 1] == QChar('|') ) {
			cell.append(QChar('|'));
			++i;
		} else if( trimmed[i] == QChar('|') ) {
			outCells.append(cell.trimmed());
			cell.clear();
		} else {
			cell.append(trimmed[i]);
		}
	}
	outCells.append(cell.trimmed());
	return !outCells.isEmpty();
}

bool isGfmSepRow(const QString &line)
{
	QStringList cells;
	if( !splitGfmRow(line, cells) )
		return false;
	for( const QString &c : cells ) {
		if( c.isEmpty() ) return false;
		qsizetype s = 0, e = c.size();
		if( c[s] == QChar(':') ) ++s;
		if( e > s && c[e - 1] == QChar(':') ) --e;
		if( e <= s ) return false;
		for( qsizetype k = s; k < e; ++k ) {
			if( c[k] != QChar('-') ) return false;
		}
	}
	return true;
}

QString escapeCsvCell(const QString &cell)
{
	if( cell.contains(QChar(',')) || cell.contains(QChar('"')) || cell.contains(QChar('\n')) ) {
		QString escaped = cell;
		escaped.replace(QStringLiteral("\""), QStringLiteral("\"\""));
		return QChar('"') + escaped + QChar('"');
	}
	return cell;
}

QString escapeGfmCell(QString cell)
{
	cell.replace(QStringLiteral("|"), QStringLiteral("\\|"));
	return cell;
}
}

bool TextEdit::convertCsvToGfmTable()
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const int nLines = mgr.lineCount();
	auto lineStr = [&](int ln) {
		QString s = m_doc.findBlockByNumber(ln).text();
		if( s.endsWith(QChar('\n')) ) s.chop(1);
		if( s.endsWith(QChar('\r')) ) s.chop(1);
		return s;
	};

	int startLine = -1;
	int endLine = -1;
	int dataStart = -1;
	int dataEnd = -1;

	//	1) カーソル位置（または選択先頭）を含む ```csv ... ``` ブロックを探索
	const int curLine = mgr.lineAtPos(m_cursor.hasSelection() ? m_cursor.selectionStart() : m_cursor.position());
	int openFence = -1;
	for( int ln = curLine; ln >= 0; --ln ) {
		const QString s = lineStr(ln);
		if( isCsvFenceLine(s) ) {
			openFence = ln;
			break;
		}
		if( ln < curLine && isAnyFenceLine(s) )
			break;
	}
	if( openFence >= 0 ) {
		int closeFence = -1;
		for( int ln = openFence + 1; ln < nLines; ++ln ) {
			const QString s = lineStr(ln);
			if( isClosingFenceLine(s) ) {
				closeFence = ln;
				break;
			}
			if( isAnyFenceLine(s) )
				break;
		}
		if( closeFence >= curLine ) {
			startLine = openFence;
			endLine = closeFence;
			dataStart = openFence + 1;
			dataEnd = closeFence - 1;
		}
	}

	//	2) フェンス外で選択範囲がある場合は選択行をそのまま CSV として変換
	if( startLine < 0 && m_cursor.hasSelection() ) {
		startLine = mgr.lineAtPos(m_cursor.selectionStart());
		TextDocument::pos_t selEnd = m_cursor.selectionEnd();
		endLine = mgr.lineAtPos(selEnd);
		if( endLine > startLine && selEnd == mgr.lineStartPos(endLine) )
			--endLine;
		dataStart = startLine;
		dataEnd = endLine;
	}

	if( startLine < 0 || dataStart > dataEnd )
		return false;

	QList<QStringList> rows;
	bool inQuotes = false;
	QStringList curFields;
	QString curField;
	for( int ln = dataStart; ln <= dataEnd; ++ln ) {
		const QString s = lineStr(ln);
		if( !inQuotes && s.trimmed().isEmpty() )
			continue;
		if( parseCsvRow(s, inQuotes, curFields, curField) )
			rows.append(curFields);
	}
	if( inQuotes && (!curFields.isEmpty() || !curField.isEmpty()) ) {
		curFields.append(curField.trimmed());
		rows.append(curFields);
	}
	if( rows.isEmpty() )
		return false;

	int maxCols = 0;
	for( const QStringList &r : rows )
		maxCols = qMax(maxCols, static_cast<int>(r.size()));
	if( maxCols <= 0 )
		return false;

	static const QRegularExpression kNumberRe(QStringLiteral(R"(^[+-]?(\d+\.\d*|\d+|\.\d+)%?$)"));
	QStringList outLines;
	auto buildRow = [&](const QStringList &r) {
		QString line = QStringLiteral("|");
		for( int c = 0; c < maxCols; ++c ) {
			const QString cell = (c < r.size()) ? escapeGfmCell(r[c]) : QString();
			line += QStringLiteral(" ") + cell + QStringLiteral(" |");
		}
		return line;
	};
	int headerRows = 1;
	if( openFence >= 0 ) {
		static const QRegularExpression reHdr(QStringLiteral(R"(\bheader\s*=\s*["']?(\d+)["']?)"), QRegularExpression::CaseInsensitiveOption);
		const QRegularExpressionMatch hm = reHdr.match(lineStr(openFence));
		if( hm.hasMatch() )
			headerRows = qBound(1, hm.captured(1).toInt(), static_cast<int>(rows.size()));
	}
	for( int r = 0; r < headerRows; ++r )
		outLines.append(buildRow(rows[r]));

	QString sepLine = QStringLiteral("|");
	for( int c = 0; c < maxCols; ++c ) {
		bool anyData = false;
		bool allNumeric = true;
		for( int r = headerRows; r < rows.size(); ++r ) {
			if( c < rows[r].size() && !rows[r][c].isEmpty() ) {
				anyData = true;
				if( !kNumberRe.match(rows[r][c]).hasMatch() ) {
					allNumeric = false;
					break;
				}
			}
		}
		sepLine += (anyData && allNumeric) ? QStringLiteral(" ---: |") : QStringLiteral(" --- |");
	}
	outLines.append(sepLine);

	for( int r = headerRows; r < rows.size(); ++r )
		outLines.append(buildRow(rows[r]));

	const TextDocument::pos_t repStart = mgr.lineStartPos(startLine);
	const TextDocument::pos_t endLineStart = mgr.lineStartPos(endLine);
	TextDocument::pos_t repEnd = endLineStart + mgr.lineLength(endLine);
	if( repEnd > endLineStart && m_doc.characterAt(repEnd - 1) == QChar('\n') )
		--repEnd;

	m_doc.replace(repStart, repEnd, outLines.join(QChar('\n')));
	m_doc.undoMgr().prohibitMergeUndo();
	m_cursor.setPosition(repStart);
	afterChange(true);
	return true;
}

bool TextEdit::convertGfmTableToCsv()
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const int nLines = mgr.lineCount();
	auto lineStr = [&](int ln) {
		QString s = m_doc.findBlockByNumber(ln).text();
		if( s.endsWith(QChar('\n')) ) s.chop(1);
		if( s.endsWith(QChar('\r')) ) s.chop(1);
		return s;
	};

	int startLine = -1;
	int endLine = -1;

	if( m_cursor.hasSelection() ) {
		startLine = mgr.lineAtPos(m_cursor.selectionStart());
		TextDocument::pos_t selEnd = m_cursor.selectionEnd();
		endLine = mgr.lineAtPos(selEnd);
		if( endLine > startLine && selEnd == mgr.lineStartPos(endLine) )
			--endLine;
	} else {
		const int curLine = mgr.lineAtPos(m_cursor.position());
		QStringList tmp;
		if( !splitGfmRow(lineStr(curLine), tmp) )
			return false;
		startLine = curLine;
		while( startLine > 0 && splitGfmRow(lineStr(startLine - 1), tmp) )
			--startLine;
		endLine = curLine;
		while( endLine + 1 < nLines && splitGfmRow(lineStr(endLine + 1), tmp) )
			++endLine;
	}

	if( startLine < 0 || endLine <= startLine )
		return false;
	int sepLine = -1;
	for( int ln = startLine + 1; ln <= endLine; ++ln ) {
		if( isGfmSepRow(lineStr(ln)) ) {
			sepLine = ln;
			break;
		}
	}
	if( sepLine < 0 )
		return false;

	const int headerRows = sepLine - startLine;
	QStringList outLines;
	outLines.append(headerRows > 1 ? QStringLiteral("```csv{header=%1}").arg(headerRows) : QStringLiteral("```csv"));
	for( int ln = startLine; ln <= endLine; ++ln ) {
		const QString rowLine = lineStr(ln);
		if( ln == sepLine || isGfmSepRow(rowLine) )
			continue;	//	GFM 区切り行をスキップ
		QStringList cells;
		if( !splitGfmRow(rowLine, cells) )
			continue;
		QStringList csvCells;
		csvCells.reserve(cells.size());
		for( const QString &c : cells )
			csvCells.append(escapeCsvCell(c));
		outLines.append(csvCells.join(QChar(',')));
	}
	outLines.append(QStringLiteral("```"));

	const TextDocument::pos_t repStart = mgr.lineStartPos(startLine);
	const TextDocument::pos_t endLineStart = mgr.lineStartPos(endLine);
	TextDocument::pos_t repEnd = endLineStart + mgr.lineLength(endLine);
	if( repEnd > endLineStart && m_doc.characterAt(repEnd - 1) == QChar('\n') )
		--repEnd;

	m_doc.replace(repStart, repEnd, outLines.join(QChar('\n')));
	m_doc.undoMgr().prohibitMergeUndo();
	m_cursor.setPosition(repStart);
	afterChange(true);
	return true;
}

bool TextEdit::convertSelection(TextConvertMode mode)
{
	if( !m_cursor.hasSelection() )
		return false;

	static constexpr ushort kHalfToFullKata[63] = {
		0x3002, 0x300C, 0x300D, 0x3001, 0x30FB,	//	｡｢｣､･
		0x30F2,									//	ｦ
		0x30A1, 0x30A3, 0x30A5, 0x30A7, 0x30A9,	//	ｧｨｩｪｫ
		0x30E3, 0x30E5, 0x30E7, 0x30C3, 0x30FC,	//	ｬｭｮｯｰ
		0x30A2, 0x30A4, 0x30A6, 0x30A8, 0x30AA,	//	ｱｲｳｴｵ
		0x30AB, 0x30AD, 0x30AF, 0x30B1, 0x30B3,	//	ｶｷｸｹｺ
		0x30B5, 0x30B7, 0x30B9, 0x30BB, 0x30BD,	//	ｻｼｽｾｿ
		0x30BF, 0x30C1, 0x30C4, 0x30C6, 0x30C8,	//	ﾀﾁﾂﾃﾄ
		0x30CA, 0x30CB, 0x30CC, 0x30CD, 0x30CE,	//	ﾅﾆﾇﾈﾉ
		0x30CF, 0x30D2, 0x30D5, 0x30D8, 0x30DB,	//	ﾊﾋﾌﾍﾎ
		0x30DE, 0x30DF, 0x30E0, 0x30E1, 0x30E2,	//	ﾏﾐﾑﾒﾓ
		0x30E4, 0x30E6, 0x30E8,					//	ﾔﾕﾖ
		0x30E9, 0x30EA, 0x30EB, 0x30EC, 0x30ED,	//	ﾗﾘﾙﾚﾛ
		0x30EF, 0x30F3, 0x309B, 0x309C,			//	ﾜﾝﾞﾟ
	};

	auto isAsciiSymbol = [](ushort u) -> bool {
		return (u >= 0x0021 && u <= 0x002F)
			|| (u >= 0x003A && u <= 0x0040)
			|| (u >= 0x005B && u <= 0x0060)
			|| (u >= 0x007B && u <= 0x007E);
	};
	auto isFullSymbol = [](ushort u) -> bool {
		return (u >= 0xFF01 && u <= 0xFF0F)
			|| (u >= 0xFF1A && u <= 0xFF20)
			|| (u >= 0xFF3B && u <= 0xFF40)
			|| (u >= 0xFF5B && u <= 0xFF5E);
	};

	auto convertString = [&](const QString &src) -> QString {
		QString out;
		out.reserve(src.size());
		const qsizetype n = src.size();
		for( qsizetype i = 0; i < n; ++i ) {
			const QChar ch = src[i];
			const ushort u = ch.unicode();
			switch( mode ) {
			case TextConvertMode::LettersHalfToFull:
				if( (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') )
					out.append(QChar(static_cast<ushort>(u + 0xFEE0)));
				else
					out.append(ch);
				break;
			case TextConvertMode::LettersFullToHalf:
				if( (u >= 0xFF21 && u <= 0xFF3A) || (u >= 0xFF41 && u <= 0xFF5A) )
					out.append(QChar(static_cast<ushort>(u - 0xFEE0)));
				else
					out.append(ch);
				break;
			case TextConvertMode::AlnumHalfToFull:
				if( (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9') )
					out.append(QChar(static_cast<ushort>(u + 0xFEE0)));
				else
					out.append(ch);
				break;
			case TextConvertMode::AlnumFullToHalf:
				if( (u >= 0xFF21 && u <= 0xFF3A) || (u >= 0xFF41 && u <= 0xFF5A) || (u >= 0xFF10 && u <= 0xFF19) )
					out.append(QChar(static_cast<ushort>(u - 0xFEE0)));
				else
					out.append(ch);
				break;
			case TextConvertMode::DigitsHalfToFull:
				if( u >= '0' && u <= '9' )
					out.append(QChar(static_cast<ushort>(u + 0xFEE0)));
				else
					out.append(ch);
				break;
			case TextConvertMode::DigitsFullToHalf:
				if( u >= 0xFF10 && u <= 0xFF19 )
					out.append(QChar(static_cast<ushort>(u - 0xFEE0)));
				else
					out.append(ch);
				break;
			case TextConvertMode::KatakanaHalfToFull:
				if( u >= 0xFF61 && u <= 0xFF9F ) {
					const ushort nxt = (i + 1 < n) ? src[i + 1].unicode() : 0;
					if( nxt == 0xFF9E ) {	//	濁点 ﾞ
						if( u == 0xFF73 ) { out.append(QChar(0x30F4)); ++i; break; }	//	ｳﾞ -> ヴ
						if( u == 0xFF9C ) { out.append(QChar(0x30F7)); ++i; break; }	//	ﾜﾞ -> ヷ
						if( u == 0xFF66 ) { out.append(QChar(0x30FA)); ++i; break; }	//	ｦﾞ -> ヺ
						if( (u >= 0xFF76 && u <= 0xFF84) || (u >= 0xFF8A && u <= 0xFF8E) ) {
							out.append(QChar(static_cast<ushort>(kHalfToFullKata[u - 0xFF61] + 1)));
							++i;
							break;
						}
					} else if( nxt == 0xFF9F ) {	//	半濁点 ﾟ
						if( u >= 0xFF8A && u <= 0xFF8E ) {
							out.append(QChar(static_cast<ushort>(kHalfToFullKata[u - 0xFF61] + 2)));
							++i;
							break;
						}
					}
					out.append(QChar(kHalfToFullKata[u - 0xFF61]));
				} else {
					out.append(ch);
				}
				break;
			case TextConvertMode::KatakanaFullToHalf: {
				if( u == 0x30F4 ) { out.append(QChar(0xFF73)); out.append(QChar(0xFF9E)); break; }	//	ヴ -> ｳﾞ
				if( u == 0x30F7 ) { out.append(QChar(0xFF9C)); out.append(QChar(0xFF9E)); break; }	//	ヷ -> ﾜﾞ
				if( u == 0x30FA ) { out.append(QChar(0xFF66)); out.append(QChar(0xFF9E)); break; }	//	ヺ -> ｦﾞ
				bool matched = false;
				for( int k = 0; k < 63; ++k ) {
					const ushort base = kHalfToFullKata[k];
					const ushort half = static_cast<ushort>(0xFF61 + k);
					if( u == base ) {
						out.append(QChar(half));
						matched = true;
						break;
					}
					const bool canDakuten = (half >= 0xFF76 && half <= 0xFF84) || (half >= 0xFF8A && half <= 0xFF8E);
					if( canDakuten && u == static_cast<ushort>(base + 1) ) {
						out.append(QChar(half));
						out.append(QChar(0xFF9E));
						matched = true;
						break;
					}
					const bool canHandakuten = (half >= 0xFF8A && half <= 0xFF8E);
					if( canHandakuten && u == static_cast<ushort>(base + 2) ) {
						out.append(QChar(half));
						out.append(QChar(0xFF9F));
						matched = true;
						break;
					}
				}
				if( !matched )
					out.append(ch);
				break;
			}
			case TextConvertMode::SymbolsHalfToFull:
				if( u == 0x0020 )
					out.append(QChar(0x3000));
				else if( isAsciiSymbol(u) )
					out.append(QChar(static_cast<ushort>(u + 0xFEE0)));
				else
					out.append(ch);
				break;
			case TextConvertMode::SymbolsFullToHalf:
				if( u == 0x3000 )
					out.append(QChar(0x0020));
				else if( u == 0xFFE5 )	//	￥
					out.append(QChar('\\'));
				else if( u == 0x2018 || u == 0x2019 )	//	‘ ’
					out.append(QChar('\''));
				else if( u == 0x201C || u == 0x201D )	//	“ ”
					out.append(QChar('"'));
				else if( u == 0x301C )	//	〜
					out.append(QChar('~'));
				else if( isFullSymbol(u) )
					out.append(QChar(static_cast<ushort>(u - 0xFEE0)));
				else
					out.append(ch);
				break;
			case TextConvertMode::KatakanaToHiragana:
				if( (u >= 0x30A1 && u <= 0x30F6) || u == 0x30FD || u == 0x30FE )
					out.append(QChar(static_cast<ushort>(u - 0x0060)));
				else
					out.append(ch);
				break;
			case TextConvertMode::HiraganaToKatakana:
				if( (u >= 0x3041 && u <= 0x3096) || u == 0x309D || u == 0x309E )
					out.append(QChar(static_cast<ushort>(u + 0x0060)));
				else
					out.append(ch);
				break;
			}
		}
		return out;
	};

	if( m_cursor.isBoxSelection() ) {
		int topVL = 0, botVL = 0, leftCol = 0, rightCol = 0;
		if( !m_cursor.boxSelectionViewBounds(topVL, botVL, leftCol, rightCol) )
			return false;
		bool changed = false;
		m_doc.undoMgr().openBlock();
		for( int vl = botVL; vl >= topVL; --vl ) {
			TextDocument::pos_t s = 0, e = 0;
			int w = 0;
			if( m_cursor.boxSelectionLineSpan(vl, leftCol, rightCol, s, e, w) && e > s ) {
				QString orig;
				orig.reserve(static_cast<qsizetype>(e - s));
				for( TextDocument::pos_t p = s; p < e; ++p )
					orig.append(m_doc.characterAt(p));
				const QString repl = convertString(orig);
				if( repl != orig ) {
					m_doc.replace(s, e, repl);
					changed = true;
				}
			}
		}
		m_doc.undoMgr().closeBlock();
		if( !changed )
			return false;
		m_doc.undoMgr().prohibitMergeUndo();
		const ViewLineMgr &mgr = m_doc.lineMgr();
		const int clampedVL = qBound(0, topVL, qMax(0, mgr.viewLineCount() - 1));
		m_cursor.setPosition(mgr.viewLineStartPos(clampedVL), TextCursor::MoveAnchor);
		afterChange(true);
		return true;
	}

	const TextDocument::pos_t s = m_cursor.selectionStart();
	const TextDocument::pos_t e = m_cursor.selectionEnd();
	QString orig;
	orig.reserve(static_cast<qsizetype>(e - s));
	for( TextDocument::pos_t p = s; p < e; ++p )
		orig.append(m_doc.characterAt(p));
	const QString repl = convertString(orig);
	if( repl == orig )
		return false;

	m_doc.replace(s, e, repl);
	m_doc.undoMgr().prohibitMergeUndo();
	m_cursor.setPosition(s, TextCursor::MoveAnchor);
	m_cursor.setPosition(s + static_cast<TextDocument::pos_t>(repl.size()), TextCursor::KeepAnchor);
	afterChange(true);
	return true;
}

void TextEdit::setLineAlignment(Qt::Alignment align)
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	int startLine = 0;
	int endLine = 0;
	if( m_cursor.hasSelection() ) {
		startLine = mgr.lineAtPos(m_cursor.selectionStart());
		const TextDocument::pos_t selEnd = m_cursor.selectionEnd();
		endLine = mgr.lineAtPos(selEnd);
		if( endLine > startLine && selEnd == mgr.lineStartPos(endLine) )
			--endLine;
	} else {
		startLine = endLine = mgr.lineAtPos(m_cursor.position());
	}

	auto findAlignCommentRange = [](const QString &line, qsizetype &outStart, qsizetype &outEnd) -> bool {
		qsizetype i = 0;
		while( i < line.size() && (line[i] == QChar(' ') || line[i] == QChar('\t')) )
			++i;
		if( i + 4 > line.size() || QStringView(line).mid(i, 4) != u"<!--" )
			return false;
		const qsizetype endPos = line.indexOf(QStringLiteral("-->"), i + 4);
		if( endPos < 0 )
			return false;
		const QStringView body = QStringView(line).mid(i + 4, endPos - (i + 4)).trimmed();
		const qsizetype colon = body.indexOf(QChar(':'));
		if( colon < 0 )
			return false;
		if( body.left(colon).trimmed().compare(u"align", Qt::CaseInsensitive) != 0 )
			return false;
		const QStringView val = body.mid(colon + 1).trimmed();
		if( val.compare(u"left", Qt::CaseInsensitive) != 0
			&& val.compare(u"center", Qt::CaseInsensitive) != 0
			&& val.compare(u"right", Qt::CaseInsensitive) != 0 )
			return false;
		outStart = i;
		outEnd = endPos + 3;
		return true;
	};

	auto isH1Text = [](const QString &s) -> bool {
		qsizetype i = 0;
		while( i < s.size() && (s[i] == QChar(' ') || s[i] == QChar('\t')) )
			++i;
		return i < s.size() && s[i] == QChar('#')
			&& (i + 1 == s.size() || s[i + 1] == QChar(' ') || s[i + 1] == QChar('\t'));
	};

	const bool multiLine = (endLine > startLine);
	const QFontMetrics fm = fontMetrics();
	const int tw = qMax(1, mgr.tabWidth());
	const int curLn = mgr.lineAtPos(m_cursor.position());
	int refVisualCol = 0;
	{
		QString curLineText = m_doc.findBlockByNumber(curLn).text();
		if( curLineText.endsWith(QChar('\n')) ) curLineText.chop(1);
		if( curLineText.endsWith(QChar('\r')) ) curLineText.chop(1);
		const int curIdx = qBound(0, static_cast<int>(m_cursor.position() - mgr.lineStartPos(curLn)), static_cast<int>(curLineText.size()));
		refVisualCol = visualColOfText(curLineText.left(curIdx), fm, tw);
	}
	bool changed = false;
	m_doc.undoMgr().openBlock();
	for( int ln = endLine; ln >= startLine; --ln ) {
		QString line = m_doc.findBlockByNumber(ln).text();
		if( line.endsWith(QChar('\n')) ) line.chop(1);
		if( line.endsWith(QChar('\r')) ) line.chop(1);
		if( multiLine && line.trimmed().isEmpty() )
			continue;

		const TextDocument::pos_t lineStart = mgr.lineStartPos(ln);

		//	罫線に囲まれたセル内にいる場合は、罫線内で半角空白による左・中央・右寄せを行う
		int refIdx = 0;
		if( ln == curLn && !multiLine ) {
			refIdx = qBound(0, static_cast<int>(m_cursor.position() - lineStart), static_cast<int>(line.size()));
		} else {
			while( refIdx < line.size() && visualColOfText(line.left(refIdx), fm, tw) < refVisualCol )
				++refIdx;
		}
		int leftK = -1;
		for( int i = refIdx - 1; i >= 0; --i ) {
			if( getKeisenBits(line[i]) != 0 ) { leftK = i; break; }
		}
		int rightK = -1;
		for( int i = refIdx; i < line.size(); ++i ) {
			if( getKeisenBits(line[i]) != 0 ) { rightK = i; break; }
		}
		if( leftK >= 0 && rightK > leftK ) {
			if( rightK > leftK + 1 ) {
				const QString inner = line.mid(leftK + 1, rightK - (leftK + 1));
				const int cellLeftCol = visualColOfText(line.left(leftK + 1), fm, tw);
				QString expandedInner;
				if( inner.contains(QChar('\t')) ) {
					expandedInner.reserve(inner.size() + 8);
					int vc = cellLeftCol;
					const int hw = qMax(1, fm.horizontalAdvance(QChar('A')));
					for( const QChar ch : inner ) {
						if( ch == QChar('\t') ) {
							const int sp = tw - (vc % tw);
							expandedInner.append(QString(sp, QChar(' ')));
							vc += sp;
						} else {
							expandedInner.append(ch);
							vc += qMax(1, (fm.horizontalAdvance(ch) + hw / 2) / hw);
						}
					}
				} else {
					expandedInner = inner;
				}
				const QString trimmed = expandedInner.trimmed();
				if( !trimmed.isEmpty() ) {
					const int cellCols = visualColOfText(line.left(rightK), fm, tw) - cellLeftCol;
					const int textCols = visualColOfText(trimmed, fm, tw);
					const int freeCols = cellCols - textCols;
					if( freeCols > 0 ) {
						int leftPad = 0;
						if( align == Qt::AlignCenter )
							leftPad = freeCols / 2;
						else if( align == Qt::AlignRight )
							leftPad = freeCols;
						const int rightPad = freeCols - leftPad;
						const QString newInner = QString(leftPad, QChar(' ')) + trimmed + QString(rightPad, QChar(' '));
						if( newInner != inner ) {
							m_doc.replace(lineStart + leftK + 1, lineStart + rightK, newInner);
							changed = true;
						}
					}
				}
			}
			continue;
		}

		qsizetype cStart = 0, cEnd = 0;
		const bool hadComment = findAlignCommentRange(line, cStart, cEnd);
		const QString stripped = hadComment ? (line.left(cStart) + line.mid(cEnd)) : line;

		QString tag;
		if( align == Qt::AlignCenter )
			tag = QStringLiteral("<!-- align:center -->");
		else if( align == Qt::AlignRight )
			tag = QStringLiteral("<!-- align:right -->");
		else if( align == Qt::AlignLeft && isH1Text(stripped) )
			tag = QStringLiteral("<!-- align:left -->");

		if( hadComment ) {
			if( line.mid(cStart, cEnd - cStart) == tag )
				continue;
			m_doc.erase(lineStart + cStart, lineStart + cEnd);
			if( !tag.isEmpty() )
				m_doc.insert(lineStart + cStart, tag);
			changed = true;
		} else if( !tag.isEmpty() ) {
			m_doc.insert(lineStart, tag);
			changed = true;
		}
	}
	m_doc.undoMgr().closeBlock();
	if( changed ) {
		const TextDocument::pos_t maxPos = m_doc.characterCount();
		if( m_cursor.hasSelection() ) {
			const TextDocument::pos_t newStart = mgr.lineStartPos(startLine);
			const TextDocument::pos_t newEnd = (endLine + 1 < mgr.lineCount())
				? mgr.lineStartPos(endLine + 1)
				: mgr.lineEndPos(endLine);
			m_cursor.setPosition(qBound(static_cast<TextDocument::pos_t>(0), newStart, maxPos));
			m_cursor.setPosition(qBound(static_cast<TextDocument::pos_t>(0), newEnd, maxPos), TextCursor::KeepAnchor);
		} else {
			m_cursor.setPosition(qBound(static_cast<TextDocument::pos_t>(0), m_cursor.position(), maxPos));
		}
		afterChange(true);
	}
}

void TextEdit::indent()
{
	const bool reopenBlock = m_doc.undoMgr().isBlockOpened();
	if( reopenBlock )
		m_doc.undoMgr().closeBlock();
	const bool changed = indentSelection(false);
	if( reopenBlock )
		m_doc.undoMgr().openBlock();
	if( changed )
		afterChange(true);
}

void TextEdit::unindent()
{
	const bool reopenBlock = m_doc.undoMgr().isBlockOpened();
	if( reopenBlock )
		m_doc.undoMgr().closeBlock();
	const bool changed = indentSelection(true);
	if( reopenBlock )
		m_doc.undoMgr().openBlock();
	if( changed )
		afterChange(true);
}

namespace {
int leadingSpacesOf(const QString &txt)
{
	int i = 0;
	while( i < txt.size() && (txt[i] == QChar(' ') || txt[i] == QChar('\t')) ) ++i;
	return i;
}
int checkboxPrefixLen(const QString &txt)
{
	const int i = leadingSpacesOf(txt);
	if( txt.size() < i + 6 )
		return 0;
	const QChar marker = txt[i];
	if( (marker != QChar('-') && marker != QChar('*') && marker != QChar('+')) || txt[i + 1] != QChar(' ') )
		return 0;
	const QChar c = txt[i + 3];
	if( txt[i + 2] == QChar('[') && (c == QChar(' ') || c == QChar('x') || c == QChar('X')) &&
		txt[i + 4] == QChar(']') && txt[i + 5] == QChar(' ') )
		return i + 6;
	return 0;
}
int listPrefixLen(const QString &txt)
{
	const int i = leadingSpacesOf(txt);
	if( txt.size() >= i + 2 && (txt[i] == QChar('-') || txt[i] == QChar('*') || txt[i] == QChar('+')) && txt[i + 1] == QChar(' ') )
		return i + 2;
	return 0;
}
int numListPrefixLen(const QString &txt)
{
	const int i = leadingSpacesOf(txt);
	int j = i;
	while( j < txt.size() && txt[j] >= QChar('0') && txt[j] <= QChar('9') ) ++j;
	if( j == i ) return 0;
	if( txt.size() >= j + 2 && txt[j] == QChar('.') && txt[j + 1] == QChar(' ') )
		return j + 2;
	return 0;
}
}

void TextEdit::toggleHeading()
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	if( mgr.lineCount() <= 0 ) return;
	const int ln = mgr.lineAtPos(m_cursor.position());
	const TextDocument::pos_t lineStart = mgr.lineStartPos(ln);
	QString buf = m_doc.findBlockByNumber(ln).text();
	if( buf.endsWith(QChar('\n')) ) buf.chop(1);
	if( buf.endsWith(QChar('\r')) ) buf.chop(1);

	//	行頭の空白および <!-- align:... --> コメントがある場合はその直後を見出し開始位置として扱う
	int contentOff = 0;
	{
		qsizetype p = 0;
		while( p < buf.size() && (buf[p] == QChar(' ') || buf[p] == QChar('\t')) )
			++p;
		contentOff = static_cast<int>(p);
		if( p + 4 <= buf.size() && QStringView(buf).mid(p, 4) == u"<!--" ) {
			const qsizetype endPos = buf.indexOf(QStringLiteral("-->"), p + 4);
			if( endPos >= 0 ) {
				const QStringView body = QStringView(buf).mid(p + 4, endPos - (p + 4)).trimmed();
				const qsizetype colon = body.indexOf(QChar(':'));
				if( colon >= 0 && body.left(colon).trimmed().compare(u"align", Qt::CaseInsensitive) == 0 ) {
					qsizetype after = endPos + 3;
					while( after < buf.size() && (buf[after] == QChar(' ') || buf[after] == QChar('\t')) )
						++after;
					contentOff = static_cast<int>(after);
				}
			}
		}
	}
	const TextDocument::pos_t basePos = lineStart + contentOff;
	const QStringView restBuf = QStringView(buf).mid(contentOff);

	TextDocument::pos_t newPos = basePos;
	m_doc.undoMgr().openBlock();
	if( !restBuf.startsWith(QChar('#')) ) {
		m_doc.insert(basePos, QStringLiteral("# "));
		newPos = basePos + 2;
	} else {
		int h = 0;
		while( h < restBuf.size() && restBuf[h] == QChar('#') ) ++h;
		if( h < 6 ) {
			m_doc.insert(basePos + h, QStringLiteral("#"));
			newPos = basePos + h + 1;
		} else {
			while( h < restBuf.size() && restBuf[h] == QChar(' ') ) ++h;
			m_doc.erase(basePos, basePos + h);
			newPos = basePos;
		}
	}
	m_doc.undoMgr().closeBlock();
	m_doc.undoMgr().prohibitMergeUndo();
	m_cursor.setPosition(newPos);
	afterChange(true);
}

void TextEdit::toggleList()
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	if( mgr.lineCount() <= 0 ) return;
	const bool hadSelection = m_cursor.hasSelection();
	int startLine = mgr.lineAtPos(m_cursor.selectionStart());
	int endLine = mgr.lineAtPos(m_cursor.selectionEnd());
	if( hadSelection && endLine > startLine && m_cursor.selectionEnd() == mgr.lineStartPos(endLine) )
		--endLine;

	auto lineTextAt = [&](int ln) {
		QString s = m_doc.findBlockByNumber(ln).text();
		if( s.endsWith(QChar('\n')) ) s.chop(1);
		if( s.endsWith(QChar('\r')) ) s.chop(1);
		return s;
	};
	const bool removeList = (checkboxPrefixLen(lineTextAt(startLine)) == 0 && listPrefixLen(lineTextAt(startLine)) != 0);
	bool changed = false;
	m_doc.undoMgr().openBlock();
	for( int ln = startLine; ln <= endLine; ++ln ) {
		const QString txt = lineTextAt(ln);
		const TextDocument::pos_t lineStart = mgr.lineStartPos(ln);
		const int cbLen = checkboxPrefixLen(txt);
		const int lstLen = (cbLen == 0) ? listPrefixLen(txt) : 0;
		if( removeList ) {
			if( lstLen != 0 ) {
				m_doc.erase(lineStart + lstLen - 2, lineStart + lstLen);
				changed = true;
			}
		} else if( lstLen == 0 ) {
			const int sp = leadingSpacesOf(txt);
			if( cbLen > 0 ) {
				m_doc.erase(lineStart + sp, lineStart + cbLen);
			} else {
				const int n = numListPrefixLen(txt);
				if( n > 0 )
					m_doc.erase(lineStart + sp, lineStart + n);
			}
			m_doc.insert(lineStart + sp, QStringLiteral("- "));
			changed = true;
		}
	}
	m_doc.undoMgr().closeBlock();
	m_doc.undoMgr().prohibitMergeUndo();

	if( !hadSelection ) {
		TextDocument::pos_t eol = mgr.lineEndPos(startLine);
		if( eol > mgr.lineStartPos(startLine) && m_doc.characterAt(eol - 1) == QChar('\n') )
			--eol;
		m_cursor.setPosition(eol);
	} else {
		m_cursor.setPosition(mgr.lineStartPos(startLine));
		if( endLine + 1 < mgr.lineCount() ) {
			m_cursor.setPosition(mgr.lineStartPos(endLine + 1), TextCursor::KeepAnchor);
		} else {
			TextDocument::pos_t eol = mgr.lineEndPos(endLine);
			if( eol > mgr.lineStartPos(endLine) && m_doc.characterAt(eol - 1) == QChar('\n') )
				--eol;
			m_cursor.setPosition(eol, TextCursor::KeepAnchor);
		}
	}
	afterChange(changed);
}

void TextEdit::toggleCheckbox()
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	if( mgr.lineCount() <= 0 ) return;
	const bool hadSelection = m_cursor.hasSelection();
	int startLine = mgr.lineAtPos(m_cursor.selectionStart());
	int endLine = mgr.lineAtPos(m_cursor.selectionEnd());
	if( hadSelection && endLine > startLine && m_cursor.selectionEnd() == mgr.lineStartPos(endLine) )
		--endLine;

	auto lineTextAt = [&](int ln) {
		QString s = m_doc.findBlockByNumber(ln).text();
		if( s.endsWith(QChar('\n')) ) s.chop(1);
		if( s.endsWith(QChar('\r')) ) s.chop(1);
		return s;
	};
	const bool removeCb = (checkboxPrefixLen(lineTextAt(startLine)) != 0);
	bool changed = false;
	m_doc.undoMgr().openBlock();
	for( int ln = startLine; ln <= endLine; ++ln ) {
		const QString txt = lineTextAt(ln);
		const TextDocument::pos_t lineStart = mgr.lineStartPos(ln);
		if( removeCb ) {
			const int n = checkboxPrefixLen(txt);
			if( n != 0 ) {
				m_doc.erase(lineStart + n - 6, lineStart + n);
				changed = true;
			}
		} else if( checkboxPrefixLen(txt) == 0 ) {
			const int sp = leadingSpacesOf(txt);
			const int listLen = listPrefixLen(txt);
			if( listLen > 0 ) {
				m_doc.insert(lineStart + listLen, QStringLiteral("[ ] "));
			} else {
				const int numLen = numListPrefixLen(txt);
				if( numLen > 0 )
					m_doc.erase(lineStart + sp, lineStart + numLen);
				m_doc.insert(lineStart + sp, QStringLiteral("- [ ] "));
			}
			changed = true;
		}
	}
	m_doc.undoMgr().closeBlock();
	m_doc.undoMgr().prohibitMergeUndo();

	if( !hadSelection ) {
		TextDocument::pos_t eol = mgr.lineEndPos(startLine);
		if( eol > mgr.lineStartPos(startLine) && m_doc.characterAt(eol - 1) == QChar('\n') )
			--eol;
		m_cursor.setPosition(eol);
	} else {
		m_cursor.setPosition(mgr.lineStartPos(startLine));
		if( endLine + 1 < mgr.lineCount() ) {
			m_cursor.setPosition(mgr.lineStartPos(endLine + 1), TextCursor::KeepAnchor);
		} else {
			TextDocument::pos_t eol = mgr.lineEndPos(endLine);
			if( eol > mgr.lineStartPos(endLine) && m_doc.characterAt(eol - 1) == QChar('\n') )
				--eol;
			m_cursor.setPosition(eol, TextCursor::KeepAnchor);
		}
	}
	afterChange(changed);
}

void TextEdit::toggleSeqNum()
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	if( mgr.lineCount() <= 0 ) return;
	const bool hadSelection = m_cursor.hasSelection();
	int startLine = mgr.lineAtPos(m_cursor.selectionStart());
	int endLine = mgr.lineAtPos(m_cursor.selectionEnd());
	if( hadSelection && endLine > startLine && m_cursor.selectionEnd() == mgr.lineStartPos(endLine) )
		--endLine;

	auto lineTextAt = [&](int ln) {
		QString s = m_doc.findBlockByNumber(ln).text();
		if( s.endsWith(QChar('\n')) ) s.chop(1);
		if( s.endsWith(QChar('\r')) ) s.chop(1);
		return s;
	};
	const bool removeNum = (numListPrefixLen(lineTextAt(startLine)) != 0);
	bool changed = false;
	m_doc.undoMgr().openBlock();
	for( int ln = startLine; ln <= endLine; ++ln ) {
		const QString txt = lineTextAt(ln);
		const TextDocument::pos_t lineStart = mgr.lineStartPos(ln);
		if( removeNum ) {
			const int n = numListPrefixLen(txt);
			if( n != 0 ) {
				const int sp = leadingSpacesOf(txt);
				m_doc.erase(lineStart + sp, lineStart + n);
				changed = true;
			}
		} else if( numListPrefixLen(txt) == 0 ) {
			const int sp = leadingSpacesOf(txt);
			const int cbLen = checkboxPrefixLen(txt);
			if( cbLen > 0 ) {
				m_doc.erase(lineStart + sp, lineStart + cbLen);
				m_doc.insert(lineStart + sp, QStringLiteral("1. "));
			} else {
				const int listLen = listPrefixLen(txt);
				if( listLen > 0 ) {
					m_doc.erase(lineStart + listLen - 2, lineStart + listLen);
					m_doc.insert(lineStart + listLen - 2, QStringLiteral("1. "));
				} else {
					m_doc.insert(lineStart + sp, QStringLiteral("1. "));
				}
			}
			changed = true;
		}
	}
	m_doc.undoMgr().closeBlock();
	m_doc.undoMgr().prohibitMergeUndo();

	if( !hadSelection ) {
		TextDocument::pos_t eol = mgr.lineEndPos(startLine);
		if( eol > mgr.lineStartPos(startLine) && m_doc.characterAt(eol - 1) == QChar('\n') )
			--eol;
		m_cursor.setPosition(eol);
	} else {
		m_cursor.setPosition(mgr.lineStartPos(startLine));
		if( endLine + 1 < mgr.lineCount() ) {
			m_cursor.setPosition(mgr.lineStartPos(endLine + 1), TextCursor::KeepAnchor);
		} else {
			TextDocument::pos_t eol = mgr.lineEndPos(endLine);
			if( eol > mgr.lineStartPos(endLine) && m_doc.characterAt(eol - 1) == QChar('\n') )
				--eol;
			m_cursor.setPosition(eol, TextCursor::KeepAnchor);
		}
	}
	afterChange(changed);
}

void TextEdit::toggleInline(const QString &delimiter)
{
	if( delimiter.isEmpty() ) return;
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const int dlen = static_cast<int>(delimiter.size());

	if( m_cursor.hasSelection() ) {
		const TextDocument::pos_t selStart = m_cursor.selectionStart();
		const TextDocument::pos_t selEnd = m_cursor.selectionEnd();
		if( mgr.lineAtPos(selStart) != mgr.lineAtPos(selEnd) )
			return;	//	複数行選択時は無視（v0.3 互換）
		bool wrapped = false;
		if( selStart >= dlen && selEnd + dlen <= m_doc.characterCount() ) {
			wrapped = true;
			for( int i = 0; i < dlen; ++i ) {
				if( m_doc.characterAt(selStart - dlen + i) != delimiter[i]
					|| m_doc.characterAt(selEnd + i) != delimiter[i] ) {
					wrapped = false;
					break;
				}
			}
		}
		m_doc.undoMgr().openBlock();
		if( wrapped ) {
			m_doc.erase(selEnd, selEnd + dlen);
			m_doc.erase(selStart - dlen, selStart);
			m_cursor.setPosition(selStart - dlen);
			m_cursor.setPosition(selEnd - dlen, TextCursor::KeepAnchor);
		} else {
			m_doc.insert(selEnd, delimiter);
			m_doc.insert(selStart, delimiter);
			m_cursor.setPosition(selStart + dlen);
			m_cursor.setPosition(selEnd + dlen, TextCursor::KeepAnchor);
		}
		m_doc.undoMgr().closeBlock();
		m_doc.undoMgr().prohibitMergeUndo();
		afterChange(true);
	} else {
		const TextDocument::pos_t pos = m_cursor.position();
		m_doc.undoMgr().openBlock();
		m_doc.insert(pos, delimiter + delimiter);
		m_doc.undoMgr().closeBlock();
		m_doc.undoMgr().prohibitMergeUndo();
		m_cursor.setPosition(pos + dlen);
		afterChange(true);
	}
}

void TextEdit::makeLink()
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	if( mgr.lineCount() <= 0 ) return;

	TextDocument::pos_t repStart = m_cursor.position();
	TextDocument::pos_t repEnd = repStart;
	QString selText;

	if( m_cursor.hasSelection() ) {
		repStart = m_cursor.selectionStart();
		repEnd = m_cursor.selectionEnd();
		if( mgr.lineAtPos(repStart) != mgr.lineAtPos(repEnd) )
			return;	//	複数行選択時は無視（v0.3 互換）
		selText = m_cursor.selectedText();
	} else {
		const int ln = mgr.lineAtPos(repStart);
		TextDocument::pos_t lineEnd = mgr.lineEndPos(ln);
		if( lineEnd > mgr.lineStartPos(ln) && lineEnd <= m_doc.characterCount() && m_doc.characterAt(lineEnd - 1) == QChar('\n') )
			--lineEnd;
		if( repStart < lineEnd ) {
			TextDocument::pos_t ws = 0, we = 0;
			wordBoundsAt(repStart, ws, we);
			if( we > ws ) {
				repStart = ws;
				repEnd = we;
				TextCursor tmp(&m_doc);
				tmp.setPosition(ws);
				tmp.setPosition(we, TextCursor::KeepAnchor);
				selText = tmp.selectedText();
			} else {
				return;
			}
		}
	}

	const QString replacement = QChar('[') + selText + QStringLiteral("](url)");
	m_doc.undoMgr().openBlock();
	if( repEnd > repStart )
		m_doc.erase(repStart, repEnd);
	m_doc.insert(repStart, replacement);
	m_doc.undoMgr().closeBlock();
	m_doc.undoMgr().prohibitMergeUndo();

	const TextDocument::pos_t urlStart = repStart + 1 + static_cast<TextDocument::pos_t>(selText.size()) + 2;
	m_cursor.setPosition(urlStart);
	m_cursor.setPosition(urlStart + 3, TextCursor::KeepAnchor);
	afterChange(true);
}

void TextEdit::makeNote()
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	TextDocument::pos_t repStart = m_cursor.position();
	TextDocument::pos_t repEnd = repStart;
	QString innerText = QStringLiteral("text");

	if( m_cursor.hasSelection() ) {
		repStart = m_cursor.selectionStart();
		repEnd = m_cursor.selectionEnd();
		if( mgr.lineAtPos(repStart) != mgr.lineAtPos(repEnd) )
			return;
		innerText = m_cursor.selectedText();
	}

	const QString replacement = QStringLiteral("^[") + innerText + QChar(']');
	m_doc.undoMgr().openBlock();
	if( repEnd > repStart )
		m_doc.erase(repStart, repEnd);
	m_doc.insert(repStart, replacement);
	m_doc.undoMgr().closeBlock();
	m_doc.undoMgr().prohibitMergeUndo();

	const TextDocument::pos_t textStart = repStart + 2;
	m_cursor.setPosition(textStart);
	m_cursor.setPosition(textStart + static_cast<TextDocument::pos_t>(innerText.size()), TextCursor::KeepAnchor);
	afterChange(true);
}

void TextEdit::setCursorPosition(int pos, int anchor)
{
	const int maxPos = m_doc.characterCount();
	pos = qBound(0, pos, maxPos);
	if( anchor >= 0 && anchor != pos ) {
		anchor = qBound(0, anchor, maxPos);
		m_cursor.setPosition(anchor);
		m_cursor.setPosition(pos, TextCursor::KeepAnchor);
	} else {
		m_cursor.setPosition(pos);
	}
	viewport()->update();
	if( hasFocus() )
		updateImeCursorPos();
}

void TextEdit::applyPreviewEdit(int srcStart, int srcEnd, const QString &text)
{
	const int maxPos = m_doc.characterCount();
	srcStart = qBound(0, srcStart, maxPos);
	srcEnd = qBound(srcStart, srcEnd, maxPos);
	if( text == QStringLiteral("\n") ) {
		if( srcEnd > srcStart ) {
			m_cursor.setPosition(srcStart);
			m_cursor.setPosition(srcEnd, TextCursor::KeepAnchor);
		} else {
			m_cursor.setPosition(srcStart);
		}
		handleReturnKey();
		afterChange(true);
		return;
	}
	if( srcEnd == srcStart && text.isEmpty() )
		return;
	replaceRangeKeepingKeisen(srcStart, srcEnd, text);
	afterChange(true);
}

void TextEdit::applyRawEdit(int srcStart, int srcEnd, const QString &text)
{
	const int maxPos = m_doc.characterCount();
	srcStart = qBound(0, srcStart, maxPos);
	srcEnd = qBound(srcStart, srcEnd, maxPos);
	if( srcEnd == srcStart && text.isEmpty() )
		return;
	replaceRangeKeepingKeisen(srcStart, srcEnd, text);
	afterChange(true);
}

void TextEdit::notifyTextChanged()
{
	afterChange(true);
}

void TextEdit::refreshAfterFold()
{
	updateScrollBars();
	updateSearchMarkers();
	ensureCursorVisible();
	viewport()->update();
	m_lineNumberArea->update();
}

void TextEdit::setViEnabled(bool enabled)
{
	m_vi.setEnabled(enabled, this);
	viewport()->update();
}

void TextEdit::closeSvgCompleter()
{
	if( m_svgCompleter ) {
		auto *p = m_svgCompleter.data();
		m_svgCompleter = nullptr;
		p->close();
	}
}

void TextEdit::onSvgCompleterConfirm()
{
	if( !m_svgCompleter )
		return;
	const CompleterMode cMode = m_svgCompleter->mode();
	QString txt = m_svgCompleter->completerText();
	const int replaceBefore = m_svgCompleter->replaceCharsBefore();
	if( txt.isEmpty() ) {
		closeSvgCompleter();
		setFocus();
		return;
	}
	if( cMode == CompleterMode::ViCommand ) {
		closeSvgCompleter();
		setFocus();
		QPointer<TextEdit> selfGuard(this);
		for( const QChar ch : txt ) {
			if( !selfGuard )
				return;
			const int qtKey = ch.toUpper().unicode();
			const Qt::KeyboardModifiers mods = ch.isUpper() ? Qt::ShiftModifier : Qt::NoModifier;
			QKeyEvent ev(QEvent::KeyPress, qtKey, mods, QString(ch));
			m_vi.handleKeyPress(this, &ev);
		}
		return;
	}
	txt.replace(QStringLiteral("\\n"), QStringLiteral("\n"));
	const qsizetype cix = txt.indexOf(QChar('|'));
	if( cix >= 0 )
		txt.remove(cix, 1);
	closeSvgCompleter();

	TextDocument::pos_t pos = m_cursor.hasSelection() ? m_cursor.selectionStart() : m_cursor.position();
	const TextDocument::pos_t endPos = m_cursor.hasSelection() ? m_cursor.selectionEnd() : m_cursor.position();
	if( replaceBefore > 0 && !m_cursor.hasSelection() && pos >= replaceBefore )
		pos -= replaceBefore;
	if( txt.endsWith(QChar('}')) && endPos < m_doc.characterCount() && m_doc.characterAt(endPos) == QChar('}') )
		txt.chop(1);
	replaceRangeKeepingKeisen(pos, endPos, txt);
	if( cix >= 0 ) {
		const TextDocument::pos_t tailLen = static_cast<TextDocument::pos_t>(qMax<qsizetype>(0, txt.size() - cix));
		m_cursor.setPosition(qMax(static_cast<TextDocument::pos_t>(0), m_cursor.position() - tailLen));
	}
	afterChange(true);
	setFocus();
}

void TextEdit::checkSvgCompleter(bool force)
{
	if( force && m_vi.isEnabled() && m_vi.mode() == ViMode::Normal ) {
		const QVector<ViEngine::PendingCmdCandidate> cands = m_vi.pendingCommandCandidates(m_diffMode);
		if( !cands.isEmpty() ) {
			QStringList sendList;
			QStringList dispList;
			sendList.reserve(cands.size());
			dispList.reserve(cands.size());
			for( const auto &c : cands ) {
				sendList.append(c.sendKeys);
				dispList.append(c.display);
			}
			const int popupW = 460;
			const int popupH = qBound(70, static_cast<int>(cands.size()) * (lineHeight() + 2) + 18, 300);
			closeSvgCompleter();
			m_svgCompleter = new SvgCompleter(
				this,
				CompleterMode::ViCommand,
				[this]() { onSvgCompleterConfirm(); },
				[this]() { closeSvgCompleter(); setFocus(); },
				sendList,
				0,
				QString(),
				0,
				dispList);
			m_svgCompleter->setWindowFlags(Qt::Popup);
			m_svgCompleter->setAttribute(Qt::WA_DeleteOnClose, true);
			m_svgCompleter->setReadOnly(true);
			m_svgCompleter->setFont(font());
			m_svgCompleter->resize(popupW, popupH);

			const QRect cr = inputMethodQuery(Qt::ImCursorRectangle).toRect();
			const QPoint belowLeft = mapToGlobal(cr.bottomLeft());
			const QPoint aboveLeft = mapToGlobal(cr.topLeft());
			QPoint popupPos(belowLeft.x(), belowLeft.y() + 4);
			if( QScreen *scr = QGuiApplication::screenAt(belowLeft) ? QGuiApplication::screenAt(belowLeft) : QGuiApplication::primaryScreen() ) {
				const QRect avail = scr->availableGeometry();
				if( popupPos.x() + popupW > avail.right() )
					popupPos.setX(qMax(avail.left(), avail.right() - popupW));
				if( popupPos.y() + popupH > avail.bottom() ) {
					const int aboveY = aboveLeft.y() - popupH - 4;
					popupPos.setY(aboveY >= avail.top() ? aboveY : qMax(avail.top(), avail.bottom() - popupH));
				}
			}
			m_svgCompleter->move(popupPos);
			m_svgCompleter->show();
			m_svgCompleter->setFocus();
			return;
		}
	}
	if( m_diffMode || m_cursor.hasSelection() ) {
		closeSvgCompleter();
		return;
	}
	if( !force && (!m_markdownHighlight || !m_autoSvgCompleter || !hasFocus() || (m_vi.isEnabled() && m_vi.mode() != ViMode::Insert)) ) {
		closeSvgCompleter();
		return;
	}
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const int curLine = mgr.lineAtPos(m_cursor.position());
	auto rawLineText = [&](int ln) -> QString {
		QString s = m_doc.findBlockByNumber(ln).text();
		if( s.endsWith(QChar('\n')) ) s.chop(1);
		if( s.endsWith(QChar('\r')) ) s.chop(1);
		return s;
	};

	CompleterMode mode = CompleterMode::SvgElem;
	int popupW = 600;
	int popupH = 300;
	QStringList customWordList;
	int customReplaceBefore = 0;
	QString wordPrefix;
	int initialCurIx = 0;
	const bool inNonCodeForce = force && m_markdownHighlight && m_cursor.position() > 0 && mgr.lineType(curLine) != LineMgr::LT_CODE_BLOCK;
	const QChar prevCh = inNonCodeForce ? m_doc.characterAt(m_cursor.position() - 1) : QChar();
	bool isAfterFaceQuote = false;
	bool isAfterStyleAttr = false;
	bool isAfterPandocSpanBrace = false;
	bool isAfterBoxOption = false;
	bool isAfterCodeFence = false;
	bool codeFenceHasClosing = false;
	bool isAfterColonDirectivePrefix = false;
	int colonPrefixCount = 0;
	QString colonInitialFilter;
	if( inNonCodeForce ) {
		const TextDocument::pos_t lineStart = mgr.lineStartPos(curLine);
		const qsizetype col = static_cast<qsizetype>(m_cursor.position() - lineStart);
		const QString fullLine = rawLineText(curLine);
		const QString before = fullLine.left(col);
		if( prevCh == QChar('`') && before.trimmed() == QStringLiteral("```") ) {
			//	直前行がコードブロック内なら閉じフェンスなので除外し、開始フェンスの ``` 直後のみ補完
			const bool isClosingFence = (curLine > 0 && mgr.lineType(curLine - 1) == LineMgr::LT_CODE_BLOCK);
			if( !isClosingFence ) {
				isAfterCodeFence = true;
				//	後続行に閉じフェンス（```）が既にあるか確認（あれば言語名のみ挿入、無ければ閉じフェンスも補完）
				const int totalLines = mgr.lineCount();
				for( int ln = curLine + 1; ln < totalLines; ++ln ) {
					const QString t = rawLineText(ln).trimmed();
					if( t == QStringLiteral("```") ) {
						codeFenceHasClosing = true;
						break;
					}
					if( t.startsWith(QStringLiteral("```")) && t.size() > 3 )
						break;
				}
			}
		} else if( prevCh == QChar('"') || prevCh == QChar('\'') ) {
			static const QRegularExpression reFaceAttr(QStringLiteral(R"((?:^|[^A-Za-z0-9_])face\s*=\s*["']$)"), QRegularExpression::CaseInsensitiveOption);
			isAfterFaceQuote = reFaceAttr.match(before).hasMatch();
			if( !isAfterFaceQuote ) {
				static const QRegularExpression reStyleAttr(QStringLiteral(R"((?:^|[^A-Za-z0-9_])style\s*=\s*["']$)"), QRegularExpression::CaseInsensitiveOption);
				isAfterStyleAttr = reStyleAttr.match(before).hasMatch();
			}
		} else if( prevCh == QChar('{') && before.endsWith(QStringLiteral("]{")) ) {
			if( before.trimmed() == QStringLiteral("[]{") )
				isAfterBoxOption = true;
			else
				isAfterPandocSpanBrace = true;
		} else if( prevCh == QChar(';') || prevCh == QChar(' ') || prevCh == QChar('\t') ) {
			static const QRegularExpression reStyleSemiD(QStringLiteral(R"((?:^|[^A-Za-z0-9_])style\s*=\s*"[^"]*;\s*$)"), QRegularExpression::CaseInsensitiveOption);
			static const QRegularExpression reStyleSemiS(QStringLiteral(R"((?:^|[^A-Za-z0-9_])style\s*=\s*'[^']*;\s*$)"), QRegularExpression::CaseInsensitiveOption);
			isAfterStyleAttr = reStyleSemiD.match(before).hasMatch() || reStyleSemiS.match(before).hasMatch();
			if( !isAfterStyleAttr && (prevCh == QChar(' ') || prevCh == QChar('\t')) ) {
				static const QRegularExpression reBoxOptSpace(QStringLiteral(R"(^[ \t]*\[\]\{[^}]*[ \t]+$)"));
				isAfterBoxOption = reBoxOptSpace.match(before).hasMatch();
			}
		} else if( prevCh != QChar(':') && !prevCh.isSpace() ) {
			qsizetype s = 0;
			while( s < before.size() && (before[s] == QChar(' ') || before[s] == QChar('\t')) )
				++s;
			if( s < before.size() && before[s] == QChar(':') ) {
				qsizetype c = s;
				while( c < before.size() && (c - s) < 3 && before[c] == QChar(':') )
					++c;
				const QStringView tail = QStringView(before).mid(c);
				bool hasSpace = false;
				for( const QChar ch : tail ) {
					if( ch.isSpace() ) { hasSpace = true; break; }
				}
				if( !tail.isEmpty() && !hasSpace ) {
					isAfterColonDirectivePrefix = true;
					colonPrefixCount = static_cast<int>(c - s);
					colonInitialFilter = tail.toString();
				}
			}
		}
	}
	if( isAfterCodeFence ) {
		mode = codeFenceHasClosing ? CompleterMode::CodeFenceLang : CompleterMode::CodeFence;
		popupW = 420;
		popupH = 220;
	} else if( isAfterFaceQuote ) {
		mode = CompleterMode::FontFamily;
		popupW = 360;
		popupH = 280;
	} else if( isAfterStyleAttr ) {
		mode = CompleterMode::CssStyle;
		popupW = 340;
		popupH = 280;
	} else if( isAfterBoxOption ) {
		mode = CompleterMode::BoxOption;
		popupW = 440;
		popupH = 220;
	} else if( isAfterPandocSpanBrace ) {
		mode = CompleterMode::PandocSpan;
		popupW = 420;
		popupH = 280;
	} else if( prevCh == QChar('<') ) {
		mode = CompleterMode::HtmlTag;
		popupW = 560;
		popupH = 250;
	} else if( prevCh == QChar('&') ) {
		mode = CompleterMode::HtmlEntity;
		popupW = 360;
		popupH = 160;
	} else if( isAfterColonDirectivePrefix ) {
		mode = CompleterMode::ColonDirective;
		customReplaceBefore = colonPrefixCount + static_cast<int>(colonInitialFilter.size());
		if( colonPrefixCount == 2 )
			initialCurIx = 1;	//	::toc
		else if( colonPrefixCount >= 3 )
			initialCurIx = 12;	//	:::abstract
		popupW = 520;
		popupH = 280;
	} else if( prevCh == QChar(':') ) {
		int colonCount = 0;
		const TextDocument::pos_t lineStart = mgr.lineStartPos(curLine);
		TextDocument::pos_t p = m_cursor.position();
		while( p > lineStart && colonCount < 3 && m_doc.characterAt(p - 1) == QChar(':') ) {
			--p;
			++colonCount;
		}
		bool atLineHead = true;
		for( TextDocument::pos_t q = lineStart; q < p; ++q ) {
			const QChar qc = m_doc.characterAt(q);
			if( qc != QChar(' ') && qc != QChar('\t') ) {
				atLineHead = false;
				break;
			}
		}
		if( atLineHead ) {
			mode = CompleterMode::ColonDirective;
			customReplaceBefore = qMax(1, colonCount);
			if( colonCount == 2 )
				initialCurIx = 1;	//	::toc
			else if( colonCount >= 3 )
				initialCurIx = 12;	//	:::abstract
			popupW = 520;
			popupH = 280;
		} else {
			mode = CompleterMode::ColonInline;
			customReplaceBefore = 1;
			popupW = 360;
			popupH = 60;
		}
	} else {
		bool handledSvg = false;
		if( m_markdownHighlight && rawLineText(curLine).trimmed().isEmpty() && mgr.lineType(curLine) == LineMgr::LT_CODE_BLOCK ) {
			int fenceStartLine = -1;
			bool isSvgFence = false;
			for( int ln = curLine - 1; ln >= 0; --ln ) {
				if( mgr.lineType(ln) == LineMgr::LT_CODE_FENCE ) {
					const QString t = rawLineText(ln).trimmed();
					fenceStartLine = ln;
					isSvgFence = t.startsWith(QStringLiteral("```"))
						&& (t.mid(3).trimmed().compare(QStringLiteral("svg"), Qt::CaseInsensitive) == 0);
					break;
				}
				if( mgr.lineType(ln) != LineMgr::LT_CODE_BLOCK )
					break;
			}
			if( fenceStartLine >= 0 && isSvgFence ) {
				mode = (curLine == fenceStartLine + 1) ? CompleterMode::SvgTag : CompleterMode::SvgElem;
				handledSvg = true;
			}
		}
		if( !handledSvg ) {
			if( !force || m_cursor.position() <= 0 ) {
				closeSvgCompleter();
				return;
			}
			//	単語直後で Ctrl+Space：文書内から直前単語で始まる単語を検索して補完候補を提示
			auto wordGroupOf = [](QChar ch) -> int {
				const ushort u = ch.unicode();
				if( u < 0x80 )
					return (ch.isLetterOrNumber() || u == '_') ? 1 : 0;
				if( u == 0x30FC ) return 2;	//	長音符（ひらがな・カタカナと結合）
				if( u >= 0x3040 && u <= 0x309F ) return 3;	//	ひらがな
				if( (u >= 0x30A0 && u <= 0x30FF) || (u >= 0xFF65 && u <= 0xFF9F) ) return 4;	//	カタカナ（全角・半角）
				if( (u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF) ) return 5;	//	漢字
				return ch.isLetterOrNumber() ? 6 : 0;
			};
			auto sameWordGroup = [](int g1, int g2) -> bool {
				if( g1 == 0 || g2 == 0 ) return false;
				if( g1 == g2 ) return true;
				return (g1 == 2 && (g2 == 3 || g2 == 4)) || (g2 == 2 && (g1 == 3 || g1 == 4));
			};
			const TextDocument::pos_t lineStart = mgr.lineStartPos(curLine);
			const qsizetype col = static_cast<qsizetype>(m_cursor.position() - lineStart);
			const QString curText = rawLineText(curLine);
			if( col <= 0 || col > curText.size() ) {
				closeSvgCompleter();
				return;
			}
			const int gEnd = wordGroupOf(curText[col - 1]);
			if( gEnd == 0 ) {
				closeSvgCompleter();
				return;
			}
			qsizetype wStart = col - 1;
			while( wStart > 0 && sameWordGroup(wordGroupOf(curText[wStart - 1]), gEnd) )
				--wStart;
			const QString prefix = curText.mid(wStart, col - wStart);
			if( prefix.isEmpty() ) {
				closeSvgCompleter();
				return;
			}
			auto isMatchingCand = [&](const QString &w) -> bool {
				return (w.size() > prefix.size() || (w.size() == prefix.size() && w != prefix))
					&& w.startsWith(prefix, Qt::CaseInsensitive);
			};
			constexpr int kMaxPerSide = 100;
			constexpr int kMaxScanLines = 3000;
			const int totalLineCount = mgr.lineCount();
			int cachedB64Start = -1;
			int cachedB64End = -1;
			bool cachedB64Val = false;
			auto isBase64ImageCodeLine = [&](int ln) -> bool {
				if( mgr.lineType(ln) != LineMgr::LT_CODE_BLOCK )
					return false;
				if( ln >= cachedB64Start && ln <= cachedB64End )
					return cachedB64Val;
				int startLn = ln;
				while( startLn > 0 && mgr.lineType(startLn - 1) == LineMgr::LT_CODE_BLOCK )
					--startLn;
				int endLn = ln;
				while( endLn + 1 < totalLineCount && mgr.lineType(endLn + 1) == LineMgr::LT_CODE_BLOCK )
					++endLn;
				bool isB64 = false;
				if( startLn > 0 && mgr.lineType(startLn - 1) == LineMgr::LT_CODE_FENCE ) {
					const QString fence = rawLineText(startLn - 1).trimmed().toLower();
					if( fence.contains(QStringLiteral("base64")) ) {
						isB64 = true;
					} else if( fence.startsWith(QStringLiteral("```")) || fence.startsWith(QStringLiteral("~~~")) ) {
						qsizetype k = 0;
						const QChar fc = fence[0];
						while( k < fence.size() && fence[k] == fc ) ++k;
						const QString lang = fence.mid(k).trimmed();
						if( lang.startsWith(QStringLiteral("png")) || lang.startsWith(QStringLiteral("jpg"))
							|| lang.startsWith(QStringLiteral("jpeg")) || lang.startsWith(QStringLiteral("gif"))
							|| lang.startsWith(QStringLiteral("webp")) || lang.startsWith(QStringLiteral("bmp")) )
							isB64 = true;
					}
				}
				cachedB64Start = startLn;
				cachedB64End = endLn;
				cachedB64Val = isB64;
				return isB64;
			};
			//	上側（カーソル位置から上方向へ最大 kMaxScanLines 行）：カーソルに近い順で重複除去し、表示用に逆順にする
			QSet<QString> seenAbove;
			QStringList aboveList;
			const int minScanLn = qMax(0, curLine - kMaxScanLines);
			for( int ln = curLine; ln >= minScanLn && aboveList.size() < kMaxPerSide; --ln ) {
				if( ln != curLine && isBase64ImageCodeLine(ln) )
					continue;
				const QString s = rawLineText(ln);
				const qsizetype limit = (ln == curLine) ? wStart : s.size();
				QStringList lineWords;
				for( qsizetype i = 0; i < limit; ) {
					const int g = wordGroupOf(s[i]);
					if( g == 0 ) { ++i; continue; }
					qsizetype j = i + 1;
					while( j < limit && sameWordGroup(wordGroupOf(s[j]), g) )
						++j;
					lineWords.append(s.mid(i, j - i));
					i = j;
				}
				for( qsizetype k = lineWords.size(); k-- > 0 && aboveList.size() < kMaxPerSide; ) {
					const QString &w = lineWords[k];
					if( isMatchingCand(w) && !seenAbove.contains(w) ) {
						seenAbove.insert(w);
						aboveList.append(w);
					}
				}
			}
			std::reverse(aboveList.begin(), aboveList.end());

			//	下側（カーソル位置から下方向へ最大 kMaxScanLines 行）：カーソルに近い順で重複除去
			QSet<QString> seenBelow;
			QStringList belowList;
			const int nLines = totalLineCount;
			const int maxScanLn = qMin(nLines, curLine + kMaxScanLines + 1);
			for( int ln = curLine; ln < maxScanLn && belowList.size() < kMaxPerSide; ++ln ) {
				if( ln != curLine && isBase64ImageCodeLine(ln) )
					continue;
				const QString s = rawLineText(ln);
				const qsizetype slen = s.size();
				qsizetype i = (ln == curLine) ? col : 0;
				while( i < slen && belowList.size() < kMaxPerSide ) {
					const int g = wordGroupOf(s[i]);
					if( g == 0 ) { ++i; continue; }
					qsizetype j = i + 1;
					while( j < slen && sameWordGroup(wordGroupOf(s[j]), g) )
						++j;
					const QString w = s.mid(i, j - i);
					if( isMatchingCand(w) && !seenBelow.contains(w) ) {
						seenBelow.insert(w);
						belowList.append(w);
					}
					i = j;
				}
			}

			if( aboveList.isEmpty() && belowList.isEmpty() ) {
				closeSvgCompleter();
				return;
			}
			customWordList.reserve(aboveList.size() + 1 + belowList.size());
			customWordList.append(aboveList);
			initialCurIx = static_cast<int>(aboveList.size());
			customWordList.append(prefix);
			customWordList.append(belowList);

			mode = CompleterMode::Word;
			customReplaceBefore = static_cast<int>(prefix.size());
			wordPrefix = prefix;
			popupW = 320;
			popupH = qBound(70, static_cast<int>(customWordList.size()) * (lineHeight() + 2) + 18, 280);
		}
	}

	closeSvgCompleter();
	m_svgCompleter = new SvgCompleter(
		this,
		mode,
		[this]() { onSvgCompleterConfirm(); },
		[this]() { closeSvgCompleter(); setFocus(); },
		customWordList,
		customReplaceBefore,
		wordPrefix,
		initialCurIx);
	if( mode == CompleterMode::ColonDirective && !colonInitialFilter.isEmpty() )
		m_svgCompleter->setInitialFilter(colonInitialFilter);
	if( m_svgCompleter->isEmpty() ) {
		closeSvgCompleter();
		return;
	}
	if( mode == CompleterMode::ColonDirective ) {
		m_svgCompleter->setLiveEditCallbacks(
			[this](const QString &t) {
				const TextDocument::pos_t p = m_cursor.position();
				replaceRangeKeepingKeisen(p, p, t);
				afterChange(true);
			},
			[this]() {
				const TextDocument::pos_t p = m_cursor.position();
				if( p > 0 ) {
					replaceRangeKeepingKeisen(p - 1, p, QString());
					afterChange(true);
				}
			});
	}
	m_svgCompleter->setWindowFlags(Qt::Popup);
	m_svgCompleter->setAttribute(Qt::WA_DeleteOnClose, true);
	m_svgCompleter->setReadOnly(true);
	m_svgCompleter->setFont(font());
	m_svgCompleter->resize(popupW, popupH);

	const QRect cr = inputMethodQuery(Qt::ImCursorRectangle).toRect();
	const QPoint belowLeft = mapToGlobal(cr.bottomLeft());
	const QPoint aboveLeft = mapToGlobal(cr.topLeft());
	QPoint popupPos(belowLeft.x(), belowLeft.y() + 4);
	if( QScreen *scr = QGuiApplication::screenAt(belowLeft) ? QGuiApplication::screenAt(belowLeft) : QGuiApplication::primaryScreen() ) {
		const QRect avail = scr->availableGeometry();
		if( popupPos.x() + popupW > avail.right() )
			popupPos.setX(qMax(avail.left(), avail.right() - popupW));
		if( popupPos.y() + popupH > avail.bottom() ) {
			const int aboveY = aboveLeft.y() - popupH - 4;
			popupPos.setY(aboveY >= avail.top() ? aboveY : qMax(avail.top(), avail.bottom() - popupH));
		}
	}
	m_svgCompleter->move(popupPos);
	m_svgCompleter->show();
	if( initialCurIx > 0 ) {
		if( QScrollBar *vsb = m_svgCompleter->verticalScrollBar() ) {
			const QRect curR = m_svgCompleter->cursorRect();
			const int target = vsb->value() + curR.center().y() - m_svgCompleter->viewport()->height() / 2;
			vsb->setValue(qBound(vsb->minimum(), target, vsb->maximum()));
		}
	}
	m_svgCompleter->setFocus();
}

void TextEdit::onSaved()
{
	m_doc.onSaved();
	m_lineNumberArea->update();
}

int TextEdit::lineHeight() const
{
	return fontMetrics().height() + m_lineSpacing;
}

int TextEdit::pageLines() const
{
	int n = viewport()->height() / lineHeight();
	return n < 1 ? 1 : n;
}

int TextEdit::tabStopPixels(const QFontMetrics &fm) const
{
	int sp = fm.horizontalAdvance(QChar(' '));
	if( sp <= 0 ) sp = 1;
	int tw = m_doc.lineMgr().tabWidth();
	if( tw < 1 ) tw = 1;
	return sp * tw;
}

int TextEdit::drawLineText(QPainter &painter, int x, int yBaseline, const QString &text, const QFontMetrics &fm, int tabPx) const
{
	qsizetype pos = 0;
	while( pos < text.size() ) {
		qsizetype tab = text.indexOf(QChar('\t'), pos);
		if( tab < 0 ) {
			QString chunk = text.mid(pos);
			painter.drawText(x, yBaseline, chunk);
			x += fm.horizontalAdvance(chunk);
			break;
		}
		if( tab > pos ) {
			QString chunk = text.mid(pos, tab - pos);
			painter.drawText(x, yBaseline, chunk);
			x += fm.horizontalAdvance(chunk);
		}
		int rel = x - LEFT_MARGIN;
		x += tabPx - (rel % tabPx);
		pos = tab + 1;
	}
	return x;
}

int TextEdit::xOfPosInViewLine(int viewLine, TextDocument::pos_t pos, bool afterPadAtPos) const
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	TextDocument::pos_t s = mgr.viewLineStartPos(viewLine);
	const QFontMetrics fm = fontMetrics();
	const int tabPx = tabStopPixels(fm);
	const int ln = mgr.viewLineToLine(viewLine);
	const int seg = viewLine - mgr.lineToViewLine(ln);
	const TextDocument::pos_t lineStart = mgr.lineStartPos(ln);
	const QVector<DiffInlinePad> *pads = (m_diffMode && !m_diffRows.isEmpty() && ln >= 0 && ln < m_diffLineInfos.size() && !m_diffLineInfos[ln].inlinePads.isEmpty())
		? &m_diffLineInfos[ln].inlinePads
		: nullptr;
	int padIdx = 0;
	int x = LEFT_MARGIN;
	if( pads ) {
		const int startOff = static_cast<int>(s - lineStart);
		while( padIdx < pads->size() && ((*pads)[padIdx].offset < startOff || ((*pads)[padIdx].seg >= 0 && (*pads)[padIdx].seg < seg)) )
			++padIdx;
	}
	for( TextDocument::pos_t i = s; i < pos; ++i ) {
		if( pads ) {
			const int curOff = static_cast<int>(i - lineStart);
			while( padIdx < pads->size() && (*pads)[padIdx].offset == curOff ) {
				if( (*pads)[padIdx].seg < 0 || (*pads)[padIdx].seg == seg )
					x += (*pads)[padIdx].widthPx;
				++padIdx;
			}
		}
		const QChar ch = m_doc.characterAt(i);
		if( ch == QChar('\t') ) {
			int rel = x - LEFT_MARGIN;
			x += tabPx - (rel % tabPx);
		} else if( ch.isHighSurrogate() && i + 1 < pos && m_doc.characterAt(i + 1).isLowSurrogate() ) {
			const QChar pair[2] = { ch, m_doc.characterAt(i + 1) };
			x += fm.horizontalAdvance(QString(pair, 2));
			++i;
		} else {
			x += fm.horizontalAdvance(ch);
		}
	}
	if( pads && afterPadAtPos ) {
		const int endOff = static_cast<int>(pos - lineStart);
		while( padIdx < pads->size() && (*pads)[padIdx].offset == endOff ) {
			if( (*pads)[padIdx].seg < 0 || (*pads)[padIdx].seg == seg )
				x += (*pads)[padIdx].widthPx;
			++padIdx;
		}
	}
	return x;
}

int TextEdit::xOfPos(TextDocument::pos_t pos) const
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	return xOfPosInViewLine(mgr.viewLineAtPos(pos), pos);
}

void TextEdit::setDiffMode(bool enabled, bool isRightPane)
{
	m_diffMode = enabled;
	m_diffRightPane = isRightPane;
	if( enabled ) {
		m_doc.lineMgr().unfoldAll();
	} else {
		m_doc.lineMgr().clearInlineColPads();
		m_diffRows.clear();
		m_diffLineInfos.clear();
		m_viewLineToDisplayRow.clear();
	}
	updateScrollBars();
	viewport()->update();
	m_lineNumberArea->update();
}

void TextEdit::setDiffData(QVector<DiffDisplayRow> rows, QVector<DiffLineInfo> lineInfos)
{
	m_diffRows = std::move(rows);
	m_diffLineInfos = std::move(lineInfos);
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const int nVl = mgr.viewLineCount();
	m_viewLineToDisplayRow.fill(-1, nVl);
	for( int r = 0; r < m_diffRows.size(); ++r ) {
		const DiffDisplayRow &row = m_diffRows[r];
		if( row.line >= 0 && row.line < mgr.lineCount() && row.seg >= 0 && row.seg < mgr.viewLineCountIn(row.line) ) {
			const int vl = mgr.lineToViewLine(row.line) + row.seg;
			if( vl >= 0 && vl < nVl )
				m_viewLineToDisplayRow[vl] = r;
		}
	}
	updateScrollBars();
	viewport()->update();
	m_lineNumberArea->update();
}

void TextEdit::clearDiffData()
{
	m_doc.lineMgr().clearInlineColPads();
	m_diffRows.clear();
	m_diffLineInfos.clear();
	m_viewLineToDisplayRow.clear();
	updateScrollBars();
	viewport()->update();
	m_lineNumberArea->update();
}

int TextEdit::totalDisplayRows() const
{
	if( m_diffMode && !m_diffRows.isEmpty() )
		return static_cast<int>(m_diffRows.size());
	return m_doc.lineMgr().viewLineCount();
}

int TextEdit::displayRowForViewLine(int viewLine) const
{
	if( m_diffMode && !m_diffRows.isEmpty() ) {
		if( viewLine >= 0 && viewLine < m_viewLineToDisplayRow.size() && m_viewLineToDisplayRow[viewLine] >= 0 )
			return m_viewLineToDisplayRow[viewLine];
		return qBound(0, viewLine, static_cast<int>(m_diffRows.size()) - 1);
	}
	return viewLine;
}

int TextEdit::diffDisplayRowForLine(int line) const
{
	if( !m_diffMode || m_diffRows.isEmpty() )
		return -1;
	const ViewLineMgr &mgr = m_doc.lineMgr();
	if( line < 0 || line >= mgr.lineCount() )
		return -1;
	const int vl = mgr.lineToViewLine(line);
	if( vl < 0 || vl >= m_viewLineToDisplayRow.size() )
		return -1;
	const int r = m_viewLineToDisplayRow[vl];
	if( r >= 0 && r < m_diffRows.size() && m_diffRows[r].line == line && m_diffRows[r].seg == 0 )
		return r;
	return -1;
}

int TextEdit::viewLineForDisplayRow(int displayRow) const
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	if( !m_diffMode || m_diffRows.isEmpty() )
		return qBound(0, displayRow, qMax(0, mgr.viewLineCount() - 1));
	const int nRows = static_cast<int>(m_diffRows.size());
	const int r0 = qBound(0, displayRow, nRows - 1);
	auto rowToVl = [&](int r) -> int {
		if( r < 0 || r >= nRows ) return -1;
		const DiffDisplayRow &row = m_diffRows[r];
		if( row.line >= 0 && row.line < mgr.lineCount() && row.seg >= 0 && row.seg < mgr.viewLineCountIn(row.line) )
			return mgr.lineToViewLine(row.line) + row.seg;
		return -1;
	};
	if( int vl = rowToVl(r0); vl >= 0 ) return vl;
	for( int d = 1; d < nRows; ++d ) {
		if( int vl = rowToVl(r0 - d); vl >= 0 ) return vl;
		if( int vl = rowToVl(r0 + d); vl >= 0 ) return vl;
	}
	return 0;
}

TextDocument::pos_t TextEdit::posFromPoint(const QPoint &pt) const
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	if( mgr.viewLineCount() == 0 ) return 0;
	const int total = totalDisplayRows();
	int dispRow = verticalScrollBar()->value() + pt.y() / lineHeight();
	if( dispRow < 0 ) dispRow = 0;
	if( dispRow >= total ) dispRow = total - 1;
	int viewLine = viewLineForDisplayRow(dispRow);
	if( viewLine < 0 ) viewLine = 0;
	if( viewLine >= mgr.viewLineCount() ) viewLine = mgr.viewLineCount() - 1;
	TextDocument::pos_t s = mgr.viewLineStartPos(viewLine);
	TextDocument::pos_t len = mgr.viewLineLength(viewLine);
	const QFontMetrics fm = fontMetrics();
	const int tabPx = tabStopPixels(fm);
	const int ln = mgr.viewLineToLine(viewLine);
	const int seg = viewLine - mgr.lineToViewLine(ln);
	const TextDocument::pos_t lineStart = mgr.lineStartPos(ln);
	const QVector<DiffInlinePad> *pads = (m_diffMode && !m_diffRows.isEmpty() && ln >= 0 && ln < m_diffLineInfos.size() && !m_diffLineInfos[ln].inlinePads.isEmpty())
		? &m_diffLineInfos[ln].inlinePads
		: nullptr;
	int padIdx = 0;
	if( pads ) {
		const int startOff = static_cast<int>(s - lineStart);
		while( padIdx < pads->size() && ((*pads)[padIdx].offset < startOff || ((*pads)[padIdx].seg >= 0 && (*pads)[padIdx].seg < seg)) )
			++padIdx;
	}
	int x = LEFT_MARGIN;
	for( TextDocument::pos_t i = 0; i < len; ) {
		if( pads ) {
			const int curOff = static_cast<int>((s + i) - lineStart);
			while( padIdx < pads->size() && (*pads)[padIdx].offset == curOff ) {
				if( (*pads)[padIdx].seg < 0 || (*pads)[padIdx].seg == seg ) {
					const int pw = (*pads)[padIdx].widthPx;
					if( pt.x() < x + pw ) return s + i;
					x += pw;
				}
				++padIdx;
			}
		}
		const QChar ch = m_doc.characterAt(s + i);
		int step = 1;
		int w = 0;
		if( ch == QChar('\t') ) {
			int rel = x - LEFT_MARGIN;
			w = tabPx - (rel % tabPx);
		} else if( ch.isHighSurrogate() && i + 1 < len && m_doc.characterAt(s + i + 1).isLowSurrogate() ) {
			const QChar pair[2] = { ch, m_doc.characterAt(s + i + 1) };
			w = fm.horizontalAdvance(QString(pair, 2));
			step = 2;
		} else {
			w = fm.horizontalAdvance(ch);
		}
		if( pt.x() < x + w / 2 ) return s + i;
		x += w;
		i += step;
	}
	return s + len;
}

void TextEdit::virtualLineColFromPoint(const QPoint &pt, int &outLine, int &outCol) const
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const QFontMetrics fm = fontMetrics();
	const int halfW = qMax(1, fm.horizontalAdvance(QChar(' ')));
	const int lh = qMax(1, lineHeight());
	const int dispRow = qMax(0, verticalScrollBar()->value() + (pt.y() >= 0 ? pt.y() / lh : 0));
	const int total = totalDisplayRows();
	if( mgr.lineCount() <= 0 || total <= 0 ) {
		outLine = dispRow;
		outCol = qMax(0, (pt.x() - LEFT_MARGIN + halfW / 2) / halfW);
		return;
	}
	if( dispRow >= total ) {
		const int lastLn = qMax(0, mgr.lineCount() - 1);
		outLine = lastLn + (dispRow - (total - 1));
		outCol = qMax(0, (pt.x() - LEFT_MARGIN + halfW / 2) / halfW);
		return;
	}
	const int vl = qBound(0, viewLineForDisplayRow(dispRow), qMax(0, mgr.viewLineCount() - 1));
	outLine = mgr.viewLineToLine(vl);
	const TextDocument::pos_t ls = mgr.lineStartPos(outLine);
	const TextDocument::pos_t le = mgr.lineEndPos(outLine);
	const int tabPx = tabStopPixels(fm);
	int x = LEFT_MARGIN;
	int col = 0;
	for( TextDocument::pos_t p = ls; p < le; ) {
		const QChar ch = m_doc.characterAt(p);
		int step = 1;
		int wPx = 0;
		int cw = 0;
		if( ch == QChar('\t') ) {
			const int rel = x - LEFT_MARGIN;
			wPx = tabPx - (rel % tabPx);
			cw = mgr.charWidth(ch, col);
		} else if( ch.isHighSurrogate() && p + 1 < le && m_doc.characterAt(p + 1).isLowSurrogate() ) {
			const QChar pair[2] = { ch, m_doc.characterAt(p + 1) };
			wPx = fm.horizontalAdvance(QString(pair, 2));
			cw = 2;
			step = 2;
		} else {
			wPx = fm.horizontalAdvance(ch);
			cw = mgr.charWidth(ch, col);
		}
		if( pt.x() < x + wPx ) {
			if( cw == 2 ) {
				const int relX = pt.x() - x;
				if( relX < wPx / 4 ) outCol = col;
				else if( relX < (wPx * 3) / 4 ) outCol = col + 1;
				else outCol = col + 2;
			} else {
				outCol = (pt.x() < x + wPx / 2) ? col : (col + cw);
			}
			return;
		}
		x += wPx;
		col += cw;
		p += step;
	}
	outCol = col + qMax(0, (pt.x() - x + halfW / 2) / halfW);
}

int TextEdit::xOfVirtualLineCol(int ln, int targetCol) const
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const QFontMetrics fm = fontMetrics();
	const int halfW = qMax(1, fm.horizontalAdvance(QChar(' ')));
	if( targetCol <= 0 )
		return LEFT_MARGIN;
	if( ln < 0 || ln >= mgr.lineCount() )
		return LEFT_MARGIN + targetCol * halfW;
	const TextDocument::pos_t ls = mgr.lineStartPos(ln);
	const TextDocument::pos_t le = mgr.lineEndPos(ln);
	const int tabPx = tabStopPixels(fm);
	int x = LEFT_MARGIN;
	int col = 0;
	for( TextDocument::pos_t p = ls; p < le && col < targetCol; ) {
		const QChar ch = m_doc.characterAt(p);
		int step = 1;
		int wPx = 0;
		int cw = 0;
		if( ch == QChar('\t') ) {
			const int rel = x - LEFT_MARGIN;
			wPx = tabPx - (rel % tabPx);
			cw = mgr.charWidth(ch, col);
		} else if( ch.isHighSurrogate() && p + 1 < le && m_doc.characterAt(p + 1).isLowSurrogate() ) {
			const QChar pair[2] = { ch, m_doc.characterAt(p + 1) };
			wPx = fm.horizontalAdvance(QString(pair, 2));
			cw = 2;
			step = 2;
		} else {
			wPx = fm.horizontalAdvance(ch);
			cw = mgr.charWidth(ch, col);
		}
		if( col + cw > targetCol ) {
			const int part = targetCol - col;
			return x + (cw > 0 ? (wPx * part) / cw : 0);
		}
		x += wPx;
		col += cw;
		p += step;
	}
	return x + (targetCol - col) * halfW;
}

void TextEdit::updateScrollBars()
{
	int rowsCount = totalDisplayRows();
	if( m_cursor.hasVirtualBoxBounds() ) {
		int topVL = 0, botVL = 0, lc = 0, rc = 0;
		if( m_cursor.boxSelectionViewBounds(topVL, botVL, lc, rc) )
			rowsCount = qMax(rowsCount, botVL + 1);
	}
	int maxTop = rowsCount - pageLines();
	if( maxTop < 0 ) maxTop = 0;
	QScrollBar *bar = verticalScrollBar();
	bar->setRange(0, maxTop);
	bar->setPageStep(pageLines());
	bar->setSingleStep(1);
}

void TextEdit::updateWrapWidth()
{
	const QFontMetricsF fmF(font());
	qreal unit = fmF.horizontalAdvance(QChar(' '));
	if( unit <= 0.0 ) unit = 1.0;
	int avail = viewport()->width() - LEFT_MARGIN * 2;
	int units = (int)(avail / unit);
	if( units < 1 ) units = 1;
	if( m_doc.lineMgr().lineWidth() != units ) {
		m_doc.lineMgr().setLineWidth(units);
		updateScrollBars();
		if( m_onLayoutChanged )
			m_onLayoutChanged();
	}
}

void TextEdit::ensureCursorVisible()
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	int cv = (m_vi.isEnabled() && m_vi.mode() == ViMode::VisualBlock && !(m_diffMode && !m_diffRows.isEmpty()))
		? m_vi.blockCursorVL()
		: displayRowForViewLine(mgr.viewLineAtPos(m_cursor.position()));
	QScrollBar *bar = verticalScrollBar();
	int top = bar->value();
	if( cv < top )
		bar->setValue(cv);
	else if( cv >= top + pageLines() )
		bar->setValue(cv - pageLines() + 1);
}

void TextEdit::updateImeCursorPos() const
{
	QGuiApplication::inputMethod()->update(Qt::ImCursorRectangle);
#ifdef Q_OS_WIN
	if( !hasFocus() )
		return;
	QWidget *nativeW = nativeParentWidget();
	if( !nativeW )
		nativeW = window();
	if( !nativeW )
		return;
	HWND hwnd = reinterpret_cast<HWND>(effectiveWinId());
	if( !hwnd )
		return;
	HIMC himc = ImmGetContext(hwnd);
	if( !himc )
		return;

	const QRect r = inputMethodQuery(Qt::ImCursorRectangle).toRect();
	const QPoint topLeft = mapTo(nativeW, r.topLeft());
	const qreal dpr = nativeW->devicePixelRatioF();
	const LONG px = qRound(topLeft.x() * dpr);
	const LONG pyTop = qRound(topLeft.y() * dpr);
	const LONG pyBot = qRound((topLeft.y() + r.height()) * dpr);

	CANDIDATEFORM cf = {};
	cf.dwIndex = 0;
	cf.dwStyle = CFS_CANDIDATEPOS;
	cf.ptCurrentPos = { px, pyBot };
	ImmSetCandidateWindow(himc, &cf);

	COMPOSITIONFORM compForm = {};
	compForm.dwStyle = CFS_POINT;
	compForm.ptCurrentPos = { px, pyTop };
	ImmSetCompositionWindow(himc, &compForm);

	ImmReleaseContext(hwnd, himc);
#endif
}

void TextEdit::afterChange(bool textChanged)
{
	if( textChanged )
		m_bracketCacheValid = false;
	if( textChanged && m_onTextChanged )
		m_onTextChanged();
	m_hintEditedLine = -1;
	if( textChanged ) {
		if( m_searchMarkerTimer )
			m_searchMarkerTimer->start();
		else
			updateSearchMarkers();
	}
	if( hasFocus() && m_blinkTimer ) {
		m_caretVisible = true;
		m_blinkTimer->start();
	}
	updateScrollBars();
	ensureCursorVisible();
	viewport()->update();
	m_lineNumberArea->update();
	updateImeCursorPos();
	if( m_onCursorChanged )
		m_onCursorChanged();
}

int TextEdit::lineNumberAreaWidth() const
{
	return fontMetrics().horizontalAdvance(QChar(' ')) * 8;	//	半角8文字分
}

void TextEdit::updateLineNumberAreaGeometry()
{
	QRect cr = contentsRect();
	m_lineNumberArea->setGeometry(QRect(cr.left(), cr.top(), lineNumberAreaWidth(), cr.height()));
}

bool TextEdit::isDiffHunkStartRow(int r) const
{
	if( !m_diffMode || r < 0 || r >= m_diffRows.size() )
		return false;
	auto isHunkFlag = [](uchar f) {
		return f == DIFF_ADDED || f == DIFF_MODIFIED || f == DIFF_DELETED;
	};
	if( !isHunkFlag(m_diffRows[r].flag) )
		return false;
	int prev = r - 1;
	while( prev >= 0 && m_diffRows[prev].flag == DIFF_PADDING )
		--prev;
	return prev < 0 || !isHunkFlag(m_diffRows[prev].flag);
}

void TextEdit::lineNumberAreaPaintEvent(QPaintEvent *event)
{
	QPainter painter(m_lineNumberArea);
	painter.fillRect(event->rect(), m_lineNumBgColor);
	const QFontMetrics fm = fontMetrics();
	const int lh = lineHeight();
	const int top = verticalScrollBar()->value();
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const int rows = m_lineNumberArea->height() / lh + 1;
	const int areaW = m_lineNumberArea->width();
	const int charW = fm.horizontalAdvance(QChar('9'));
	const int right = areaW - charW * 2;	//	右端に半角2文字分の折り畳みアイコン余白を空ける
	auto drawFoldArrow = [&](int x, int y, int w, int h, bool rightward) {
		const int cx = x + w / 2;
		const int cy = y + h / 2;
		const int half = qMax(3, qMin(w, h) / 2 - 1);
		painter.save();
		painter.setRenderHint(QPainter::Antialiasing, true);
		painter.setPen(Qt::NoPen);
		painter.setBrush(QColor(0x80, 0x80, 0x80));
		QPolygon poly;
		if( rightward ) {
			//	▶（折り畳み済み）
			poly << QPoint(cx - half, cy - half)
			     << QPoint(cx + half, cy)
			     << QPoint(cx - half, cy + half);
		} else {
			//	▼（折り畳み可能・展開中）
			poly << QPoint(cx - half, cy - half)
			     << QPoint(cx + half, cy - half)
			     << QPoint(cx,        cy + half);
		}
		painter.drawPolygon(poly);
		painter.restore();
	};
	painter.setPen(palette().color(QPalette::Text));
	if( m_diffMode && !m_diffRows.isEmpty() ) {
		const int nRows = static_cast<int>(m_diffRows.size());
		const QString mark = m_diffRightPane ? QStringLiteral("≪") : QStringLiteral("≫");
		for( int i = 0; i < rows; ++i ) {
			const int r = top + i;
			if( r >= nRows ) break;
			const DiffDisplayRow &row = m_diffRows[r];
			if( row.line >= 0 && row.line < mgr.lineCount() ) {
				const LineMgr::LineState st = mgr.lineState(row.line);
				if( st != LineMgr::LS_UNMODIFIED ) {
					const QColor &bg = (st == LineMgr::LS_SAVED) ? m_savedLineColor : m_modifiedLineColor;
					painter.fillRect(0, i * lh, areaW, lh, bg);
				}
				if( row.seg == 0 ) {
					const QString num = QString::number(row.line + 1);
					painter.drawText(right - fm.horizontalAdvance(num), i * lh + fm.ascent() + m_lineSpacing / 2, num);
				}
			}
			if( isDiffHunkStartRow(r) )
				painter.drawText(2, i * lh + fm.ascent() + m_lineSpacing / 2, mark);
		}
		return;
	}
	const int yOff = m_lineSpacing / 2;
	for( int i = 0; i < rows; ++i ) {
		int viewLine = top + i;
		if( viewLine >= mgr.viewLineCount() ) break;
		int ln = mgr.viewLineToLine(viewLine);
		const LineMgr::LineState st = mgr.lineState(ln);
		if( st != LineMgr::LS_UNMODIFIED ) {
			const QColor &bg = (st == LineMgr::LS_SAVED) ? m_savedLineColor : m_modifiedLineColor;
			painter.fillRect(0, i * lh, areaW, lh, bg);
		}
		if( viewLine != mgr.lineToViewLine(ln) ) continue;	//	折り返しの継続行には番号を付けない
		QString num = QString::number(ln + 1);
		painter.drawText(right - fm.horizontalAdvance(num), i * lh + fm.ascent() + yOff, num);
		if( m_markdownHighlight ) {
			const int ax = areaW - (charW + charW / 2) + 1;
			if( mgr.isFolded(ln) ) {
				drawFoldArrow(ax, i * lh + yOff, charW + 2, fm.height(), true);
			} else if( mgr.isFoldable(ln) ) {
				drawFoldArrow(ax, i * lh + yOff, charW + 2, fm.height(), false);
			}
		}
	}
	//	折り畳み範囲の青線（▼ホバー中、または展開中の見出し行頭カーソル時）
	if( m_markdownHighlight ) {
		int foldHead = -1;
		if( m_hoverFoldLine >= 0 && mgr.isFoldable(m_hoverFoldLine) && !mgr.isFolded(m_hoverFoldLine) ) {
			foldHead = m_hoverFoldLine;
		} else {
			const int curLn = mgr.lineAtPos(m_cursor.position());
			if( m_cursor.position() == mgr.lineStartPos(curLn) && mgr.isFoldable(curLn) && !mgr.isFolded(curLn) )
				foldHead = curLn;
		}
		if( foldHead >= 0 ) {
			int endLn = mgr.foldableEndLine(foldHead);
			while( endLn > foldHead && mgr.isLineHidden(endLn) ) --endLn;
			if( endLn > foldHead ) {
				const int startVL = mgr.lineToViewLine(foldHead) + mgr.viewLineCountIn(foldHead) - 1;
				const int endVL = mgr.lineToViewLine(endLn) + mgr.viewLineCountIn(endLn) - 1;
				const int y1 = (startVL - top + 1) * lh;
				const int y2 = (endVL - top + 1) * lh - 1;
				const int x = areaW - charW + 1;
				painter.setPen(Qt::blue);
				painter.drawLine(x, y1, x, y2);
				painter.drawLine(x, y2, areaW, y2);
			}
		}
	}
}

int TextEdit::logicalLineFromY(int y) const
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	if( mgr.viewLineCount() == 0 ) return 0;
	const int lh = lineHeight();
	const int total = totalDisplayRows();
	int dispRow = verticalScrollBar()->value() + (y >= 0 ? y / lh : (y - lh + 1) / lh);
	dispRow = qBound(0, dispRow, qMax(0, total - 1));
	const int viewLine = viewLineForDisplayRow(dispRow);
	return mgr.viewLineToLine(viewLine);
}

void TextEdit::selectLogicalLineRange(int anchorLine, int curLine)
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	if( mgr.lineCount() == 0 ) return;
	const int lo = qBound(0, qMin(anchorLine, curLine), mgr.lineCount() - 1);
	const int hi = qBound(0, qMax(anchorLine, curLine), mgr.lineCount() - 1);
	const TextDocument::pos_t startPos = mgr.lineStartPos(lo);
	const TextDocument::pos_t endPos = (hi + 1 < mgr.lineCount()) ? mgr.lineStartPos(hi + 1) : mgr.lineEndPos(hi);
	if( curLine < anchorLine ) {
		m_cursor.setPosition(endPos);
		m_cursor.setPosition(startPos, TextCursor::KeepAnchor);
	} else {
		m_cursor.setPosition(startPos);
		m_cursor.setPosition(endPos, TextCursor::KeepAnchor);
	}
}

void TextEdit::lineNumberAreaMousePressEvent(QMouseEvent *event)
{
	if( event->button() == Qt::LeftButton ) {
		setFocus();
		if( m_diffMode && !m_diffRows.isEmpty() ) {
			const int lh = lineHeight();
			const int r = verticalScrollBar()->value() + (event->pos().y() >= 0 ? event->pos().y() / lh : -1);
			const QString mark = m_diffRightPane ? QStringLiteral("≪") : QStringLiteral("≫");
			const int markEndX = 2 + fontMetrics().horizontalAdvance(mark) + 4;
			if( event->pos().x() <= markEndX && isDiffHunkStartRow(r) ) {
				if( m_onApplyDiffHunk )
					m_onApplyDiffHunk(m_diffRightPane, r);
				return;
			}
		}
		const int ln = logicalLineFromY(event->pos().y());
		const int foldColX = m_lineNumberArea->width() - fontMetrics().horizontalAdvance(QChar('9')) * 2;
		ViewLineMgr &mgr = m_doc.lineMgr();
		if( !m_diffMode && m_markdownHighlight && event->pos().x() >= foldColX && (mgr.isFoldable(ln) || mgr.isFolded(ln)) ) {
			mgr.toggleFold(ln);
			const int curLn = mgr.lineAtPos(m_cursor.position());
			if( mgr.isLineHidden(curLn) )
				m_cursor.setPosition(mgr.lineStartPos(ln));
			updateScrollBars();
			updateSearchMarkers();
			ensureCursorVisible();
			viewport()->update();
			m_lineNumberArea->update();
			if( m_onCursorChanged )
				m_onCursorChanged();
			return;
		}
		if( m_vi.isEnabled() && (m_vi.mode() == ViMode::Visual || m_vi.mode() == ViMode::VisualLine || m_vi.mode() == ViMode::VisualBlock) )
			m_vi.setMode(ViMode::Normal, this);
		if( (event->modifiers() & Qt::ShiftModifier) != 0 && m_lineAnchor >= 0 ) {
			selectLogicalLineRange(m_lineAnchor, ln);
		} else {
			m_lineAnchor = ln;
			selectLogicalLineRange(ln, ln);
		}
		m_lineDragging = true;
		viewport()->update();
		if( m_onCursorChanged )
			m_onCursorChanged();
	}
}

void TextEdit::lineNumberAreaMouseMoveEvent(QMouseEvent *event)
{
	if( !m_lineDragging || m_lineAnchor < 0 ) {
		if( m_diffMode && !m_diffRows.isEmpty() ) {
			const int lh = lineHeight();
			const int r = verticalScrollBar()->value() + (event->pos().y() >= 0 ? event->pos().y() / lh : -1);
			const QString mark = m_diffRightPane ? QStringLiteral("≪") : QStringLiteral("≫");
			const int markEndX = 2 + fontMetrics().horizontalAdvance(mark) + 4;
			if( event->pos().x() <= markEndX && isDiffHunkStartRow(r) )
				m_lineNumberArea->setCursor(Qt::PointingHandCursor);
			else
				m_lineNumberArea->unsetCursor();
			return;
		}
		int hoverLn = -1;
		const int foldColX = m_lineNumberArea->width() - fontMetrics().horizontalAdvance(QChar('9')) * 2;
		if( !m_diffMode && m_markdownHighlight && event->pos().x() >= foldColX ) {
			const int ln = logicalLineFromY(event->pos().y());
			const ViewLineMgr &mgr = m_doc.lineMgr();
			if( mgr.isFoldable(ln) && !mgr.isFolded(ln) )
				hoverLn = ln;
		}
		if( hoverLn != m_hoverFoldLine ) {
			m_hoverFoldLine = hoverLn;
			m_lineNumberArea->update();
		}
		return;
	}
	int y = event->pos().y();
	const int vh = viewport()->height();
	QScrollBar *vbar = verticalScrollBar();
	if( y < 0 ) {
		vbar->setValue(vbar->value() + qMin(-1, y / lineHeight()));
		y = 0;
	} else if( y > vh ) {
		vbar->setValue(vbar->value() + qMax(1, (y - vh) / lineHeight()));
		y = vh;
	}
	const int ln = logicalLineFromY(y);
	selectLogicalLineRange(m_lineAnchor, ln);
	ensureCursorVisible();
	viewport()->update();
	m_lineNumberArea->update();
	if( m_onCursorChanged )
		m_onCursorChanged();
}

void TextEdit::lineNumberAreaMouseReleaseEvent(QMouseEvent *event)
{
	if( event->button() == Qt::LeftButton )
		m_lineDragging = false;
}

void TextEdit::lineNumberAreaLeaveEvent(QEvent *event)
{
	Q_UNUSED(event);
	if( m_lineNumberArea )
		m_lineNumberArea->unsetCursor();
	if( m_hoverFoldLine != -1 ) {
		m_hoverFoldLine = -1;
		m_lineNumberArea->update();
	}
}

static bool findMatchingBracketPos(const TextDocument &doc, TextDocument::pos_t cursorPos,
	TextDocument::pos_t &outSrcPos, TextDocument::pos_t &outMatchPos)
{
	struct BracketPair { QChar open; QChar close; };
	static const BracketPair kPairs[] = {
		{ u'(', u')' }, { u'[', u']' }, { u'{', u'}' }, { u'<', u'>' },
		{ QChar(0xFF08), QChar(0xFF09) },	//	（）
		{ QChar(0x300C), QChar(0x300D) },	//	「」
		{ QChar(0x300E), QChar(0x300F) },	//	『』
		{ QChar(0x3010), QChar(0x3011) },	//	【】
		{ QChar(0x3014), QChar(0x3015) },	//	〔〕
		{ QChar(0xFF3B), QChar(0xFF3D) },	//	［］
		{ QChar(0xFF5B), QChar(0xFF5D) },	//	｛｝
		{ QChar(0xFF1C), QChar(0xFF1E) },	//	＜＞
		{ QChar(0x3008), QChar(0x3009) },	//	〈〉
		{ QChar(0x300A), QChar(0x300B) },	//	《》
		{ QChar(0x3016), QChar(0x3017) },	//	〖〗
		{ QChar(0x3018), QChar(0x3019) },	//	〘〙
		{ QChar(0x301A), QChar(0x301B) },	//	〚〛
		{ QChar(0x201C), QChar(0x201D) },	//	“”
		{ QChar(0x2018), QChar(0x2019) },	//	‘’
	};
	const TextDocument::pos_t total = doc.characterCount();
	if( total <= 1 ) return false;
	constexpr TextDocument::pos_t kMaxScan = 10000;

	auto tryAt = [&](TextDocument::pos_t pos) -> bool {
		if( pos < 0 || pos >= total ) return false;
		const QChar ch = doc.characterAt(pos);
		for( const BracketPair &bp : kPairs ) {
			const bool isAngle = (bp.open == u'<' && bp.close == u'>');
			if( ch == bp.open ) {
				if( isAngle ) {
					//	不等号（a < b, <=）を避け、HTMLタグ開始らしい '<' のみ同一行内で対応検索
					if( pos + 1 >= total ) return false;
					const QChar nxt = doc.characterAt(pos + 1);
					if( nxt.isSpace() || nxt == QChar('=') || nxt == QChar('<') || nxt == QChar('-') )
						return false;
				}
				int depth = 1;
				const TextDocument::pos_t limit = qMin(total, pos + 1 + kMaxScan);
				for( TextDocument::pos_t i = pos + 1; i < limit; ++i ) {
					const QChar c = doc.characterAt(i);
					if( isAngle && c == QChar('\n') )
						return false;
					if( c == bp.open ) ++depth;
					else if( c == bp.close && --depth == 0 ) {
						outSrcPos = pos;
						outMatchPos = i;
						return true;
					}
				}
				return false;
			}
			if( ch == bp.close ) {
				if( isAngle ) {
					//	引用（行頭 '>'）や矢印（->, =>）を除外し、同一行内のみ対応検索
					if( pos == 0 || doc.characterAt(pos - 1) == QChar('\n') )
						return false;
					const QChar prv = doc.characterAt(pos - 1);
					if( prv == QChar('-') || prv == QChar('=') || prv.isSpace() )
						return false;
				}
				int depth = 1;
				const TextDocument::pos_t limit = qMax(static_cast<TextDocument::pos_t>(0), pos - kMaxScan);
				for( TextDocument::pos_t i = pos - 1; i >= limit; --i ) {
					const QChar c = doc.characterAt(i);
					if( isAngle && c == QChar('\n') )
						return false;
					if( c == bp.close ) ++depth;
					else if( c == bp.open && --depth == 0 ) {
						outSrcPos = pos;
						outMatchPos = i;
						return true;
					}
				}
				return false;
			}
		}
		return false;
	};
	return tryAt(cursorPos) || tryAt(cursorPos - 1);
}

void TextEdit::paintEvent(QPaintEvent *event)
{
	Q_UNUSED(event);
	QPainter painter(viewport());
	const QFontMetrics fm = fontMetrics();
	const int tabPx = tabStopPixels(fm);
	const int lh = lineHeight();
	const int top = verticalScrollBar()->value();
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const int rows = viewport()->height() / lh + 1;
	const TextDocument::pos_t selS = m_cursor.selectionStart();
	const TextDocument::pos_t selE = m_cursor.selectionEnd();
	const bool hasSel = m_cursor.hasSelection();
	const bool isBoxSel = m_cursor.isBoxSelection();
	int boxTopVL = 0, boxBotVL = -1;
	int boxX1 = 0, boxX2 = 0;
	if( isBoxSel ) {
		if( m_cursor.hasVirtualBoxBounds() ) {
			int leftCol = 0, rightCol = 0;
			m_cursor.boxSelectionViewBounds(boxTopVL, boxBotVL, leftCol, rightCol);
			const int halfW = qMax(1, fm.horizontalAdvance(QChar(' ')));
			boxX1 = LEFT_MARGIN + leftCol * halfW;
			boxX2 = LEFT_MARGIN + rightCol * halfW;
		} else {
			const int vlA = mgr.viewLineAtPos(m_cursor.anchor());
			const int vlP = mgr.viewLineAtPos(m_cursor.position());
			boxTopVL = qMin(vlA, vlP);
			boxBotVL = qMax(vlA, vlP);
			const int xA = xOfPosInViewLine(vlA, m_cursor.anchor());
			const int xP = xOfPosInViewLine(vlP, m_cursor.position());
			boxX1 = qMin(xA, xP);
			boxX2 = qMax(xA, xP);
		}
	}

	const QColor defaultTextColor = palette().color(QPalette::Text);
	const bool isDarkBg = palette().color(QPalette::Base).lightness() < 128;
	const QColor bracketBg = isDarkBg ? QColor(0x2A, 0x5A, 0x8A, 0xD0) : QColor(0xB8, 0xDC, 0xFF, 0xC0);
	const QColor bracketBorder = isDarkBg ? QColor(0x66, 0xAA, 0xEE, 0xD0) : QColor(0x4A, 0x90, 0xD9, 0xC0);
	TextDocument::pos_t bracketSrcPos = -1;
	TextDocument::pos_t bracketMatchPos = -1;
	bool hasBracketMatch = false;
	if( !hasSel ) {
		const TextDocument::pos_t curPos = m_cursor.position();
		if( !m_bracketCacheValid || m_bracketCacheCursorPos != curPos ) {
			m_bracketCacheCursorPos = curPos;
			m_bracketCacheMatched = findMatchingBracketPos(m_doc, curPos, m_bracketCacheSrcPos, m_bracketCacheMatchPos);
			m_bracketCacheValid = true;
		}
		hasBracketMatch = m_bracketCacheMatched;
		bracketSrcPos = m_bracketCacheSrcPos;
		bracketMatchPos = m_bracketCacheMatchPos;
	}
	int cachedLine = -1;
	QVector<HighlightSpan> cachedSpans;
	QVector<QPair<qsizetype, qsizetype>> cachedSearchMatches;
	const bool hasSearchHL = !m_searchHighlightPat.isEmpty() && m_searchHighlightRe.isValid();

	//	表示行の一部 [subOff, subOff + subText.size()) をスパン色で塗り分けながら描画する
	auto drawColoredSegment = [&](int x, int yBaseline, const QString &subText, qsizetype segOffInLine) -> int {
		if( subText.isEmpty() ) return x;
		if( cachedSpans.isEmpty() && !subText.contains(QChar(0x3000)) ) {
			painter.setPen(defaultTextColor);
			return drawLineText(painter, x, yBaseline, subText, fm, tabPx);
		}
		auto colorAt = [&](qsizetype logicalPos) -> QColor {
			for( const HighlightSpan &sp : cachedSpans ) {
				if( logicalPos >= sp.start && logicalPos < sp.start + sp.length )
					return sp.color;
			}
			return defaultTextColor;
		};
		qsizetype pos = 0;
		const qsizetype n = subText.size();
		const QColor &wsColor = m_controlMarkColor;
		while( pos < n ) {
			if( subText[pos] == QChar(0x3000) ) {
				const int zw = fm.horizontalAdvance(QChar(0x3000));
				const int boxH = fm.ascent();
				const int boxY = yBaseline - boxH + 1;
				painter.setPen(wsColor);
				painter.setBrush(Qt::NoBrush);
				painter.drawRect(x + 1, boxY + 1, qMax(4, zw - 3), qMax(4, boxH - 2));
				x += zw;
				++pos;
				continue;
			}
			QColor col = colorAt(segOffInLine + pos);
			qsizetype end = pos + 1;
			while( end < n && subText[end] != QChar(0x3000) && colorAt(segOffInLine + end) == col )
				++end;
			painter.setPen(col);
			x = drawLineText(painter, x, yBaseline, subText.mid(pos, end - pos), fm, tabPx);
			pos = end;
		}
		return x;
	};

	const int yOff = m_lineSpacing / 2;
	const QRect clipRect = event ? event->rect() : viewport()->rect();
	painter.fillRect(clipRect, palette().base());
	if( !m_diffMode && !m_placeholderText.isEmpty() && m_doc.characterCount() == 0 && m_preedit.isEmpty() ) {
		painter.setPen(QColor(0x99, 0x99, 0x99));
		painter.drawText(LEFT_MARGIN, fm.ascent() + yOff, m_placeholderText);
	}
	static const QColor kDiffBgDeleted(0xE8, 0xE8, 0xE8);	//	ダミー行・パディング行（明るいグレー）
	static const QColor kDiffBgAdded(0xFF, 0xEC, 0xEC);		//	片側のみ存在する行（明るい赤）
	static const QColor kDiffBgModified(0xFF, 0xFF, 0xEC);	//	変更行（明るい黄）
	static const QColor kDiffBgWord(0xFF, 0xC0, 0xC0);		//	単語差分強調（濃い目の赤）
	static const QColor kDiffGapColor(0xE0, 0x30, 0x30);	//	相手側のみ単語の欠落線
	const bool useDiffRows = m_diffMode && !m_diffRows.isEmpty();
	const int totalRows = totalDisplayRows();
	const bool mdHL = m_markdownHighlight && !m_diffMode;
	const int firstRow = qMax(0, clipRect.top() / lh);
	const int lastRow = qMin(rows - 1, clipRect.bottom() / lh);
	for( int i = firstRow; i <= lastRow; ++i ) {
		const int dispRow = top + i;
		if( dispRow >= totalRows ) break;
		const int y = i * lh;
		int viewLine = dispRow;
		uchar diffFlag = DIFF_NONE;
		if( useDiffRows ) {
			const DiffDisplayRow &row = m_diffRows[dispRow];
			diffFlag = row.flag;
			if( row.line < 0 || row.line >= mgr.lineCount() || row.seg < 0 || row.seg >= mgr.viewLineCountIn(row.line) ) {
				painter.fillRect(0, y, viewport()->width(), lh, kDiffBgDeleted);
				continue;
			}
			viewLine = mgr.lineToViewLine(row.line) + row.seg;
			if( diffFlag == DIFF_ADDED )
				painter.fillRect(0, y, viewport()->width(), lh, kDiffBgAdded);
			else if( diffFlag == DIFF_MODIFIED )
				painter.fillRect(0, y, viewport()->width(), lh, kDiffBgModified);
		}
		if( viewLine >= mgr.viewLineCount() ) break;
		ViewLineBlock vb = m_doc.findViewLineByNumber(viewLine);
		TextDocument::pos_t linePos = vb.position();
		const int ln = mgr.viewLineToLine(viewLine);
		const qsizetype segOff = static_cast<qsizetype>(linePos - mgr.lineStartPos(ln));
		if( useDiffRows && ln < m_diffLineInfos.size() && !m_diffLineInfos[ln].ranges.isEmpty() ) {
			const TextDocument::pos_t lineStart = mgr.lineStartPos(ln);
			const TextDocument::pos_t visEnd = linePos + mgr.viewLineLength(viewLine);
			const auto &wr = m_diffLineInfos[ln].ranges;
			for( int ri = 0; ri < wr.size(); ++ri ) {
				const TextDocument::pos_t rs = lineStart + wr[ri].start;
				const TextDocument::pos_t re = rs + wr[ri].length;
				if( re <= linePos || rs >= visEnd ) continue;
				const TextDocument::pos_t s = rs > linePos ? rs : linePos;
				const TextDocument::pos_t e = re < visEnd ? re : visEnd;
				int xs = xOfPosInViewLine(viewLine, s, true);
				int xe = xOfPosInViewLine(viewLine, e, false);
				//	隣接する差分単語の境界に 1px 隙間を空けて区別する（v0.3 #1359）
				if( ri + 1 < wr.size() && wr[ri].start + wr[ri].length == wr[ri + 1].start && re <= visEnd && xe - xs > 2 )
					xe -= 1;
				if( xe > xs )
					painter.fillRect(xs, y, xe - xs, lh, kDiffBgWord);
			}
		}
		if( ln != cachedLine ) {
			cachedLine = ln;
			cachedSpans.clear();
			cachedSearchMatches.clear();
			if( mdHL || hasSearchHL ) {
				QString logicalText = m_doc.findBlockByNumber(ln).text();
				if( logicalText.endsWith(QChar('\n')) ) logicalText.chop(1);
				if( mdHL )
					cachedSpans = highlightMarkdownLine(logicalText, mgr.lineType(ln), m_headingColor, m_emphasisColor, m_controlMarkColor);
				if( hasSearchHL && !logicalText.isEmpty() ) {
					auto it = m_searchHighlightRe.globalMatch(logicalText);
					while( it.hasNext() ) {
						const QRegularExpressionMatch m = it.next();
						if( m.capturedLength() > 0 )
							cachedSearchMatches.push_back({m.capturedStart(), m.capturedLength()});
					}
				}
			}
		}
		if( !cachedSearchMatches.isEmpty() ) {
			const TextDocument::pos_t lineStart = mgr.lineStartPos(ln);
			const TextDocument::pos_t visEnd = linePos + mgr.viewLineLength(viewLine);
			for( const auto &m : cachedSearchMatches ) {
				const TextDocument::pos_t ms = lineStart + m.first;
				const TextDocument::pos_t me = ms + m.second;
				if( me <= linePos || ms >= visEnd ) continue;
				const TextDocument::pos_t s = ms > linePos ? ms : linePos;
				const TextDocument::pos_t e = me < visEnd ? me : visEnd;
				int xs = xOfPosInViewLine(viewLine, s, true);
				int xe = xOfPosInViewLine(viewLine, e, false);
				if( xe > xs )
					painter.fillRect(xs, y, xe - xs, lh, m_searchMatchColor);
			}
		}
		QString text = vb.text();
		const bool hasNewline = text.endsWith(QChar('\n'));
		if( hasNewline ) text.chop(1);

		if( isBoxSel ) {
			if( viewLine >= boxTopVL && viewLine <= boxBotVL ) {
				const QColor boxFill = isDarkBg ? QColor(0x2A, 0x7A, 0x5E, 0xC8) : QColor(0x98, 0xE2, 0xC6, 0xB8);
				const QColor boxBorder = isDarkBg ? QColor(0x58, 0xC8, 0x9E, 0xE0) : QColor(0x20, 0x90, 0x68, 0xD0);
				const int w = boxX2 > boxX1 ? (boxX2 - boxX1) : 2;
				painter.fillRect(boxX1, y, w, lh, boxFill);
				painter.setPen(boxBorder);
				painter.drawLine(boxX1, y, boxX1, y + lh - 1);
				painter.drawLine(boxX1 + w - 1, y, boxX1 + w - 1, y + lh - 1);
				if( viewLine == boxTopVL )
					painter.drawLine(boxX1, y, boxX1 + w - 1, y);
				if( viewLine == boxBotVL )
					painter.drawLine(boxX1, y + lh - 1, boxX1 + w - 1, y + lh - 1);
			}
		} else if( hasSel && linePos + vb.length() > selS && linePos < selE ) {
			const TextDocument::pos_t visEnd = linePos + mgr.viewLineLength(viewLine);
			const TextDocument::pos_t s = selS > linePos ? selS : linePos;
			const TextDocument::pos_t e = selE < visEnd ? selE : visEnd;
			int xs = xOfPosInViewLine(viewLine, s);
			int xe = xOfPosInViewLine(viewLine, e);
			if( hasNewline && selE > visEnd )
				xe += fm.horizontalAdvance(QChar(' '));
			if( xe > xs )
				painter.fillRect(xs, y, xe - xs, lh, m_selectionColor);
		}
		if( hasBracketMatch ) {
			const TextDocument::pos_t visEnd = linePos + mgr.viewLineLength(viewLine);
			auto drawBracketHL = [&](TextDocument::pos_t bp) {
				if( bp < linePos || bp >= visEnd ) return;
				const int xs = xOfPosInViewLine(viewLine, bp);
				const int xe = xOfPosInViewLine(viewLine, bp + 1);
				if( xe > xs ) {
					painter.fillRect(xs, y, xe - xs, lh, bracketBg);
					painter.setPen(bracketBorder);
					painter.drawRect(xs, y, xe - xs - 1, lh - 1);
				}
			};
			drawBracketHL(bracketSrcPos);
			drawBracketHL(bracketMatchPos);
		}

		const int yBase = y + fm.ascent() + yOff;
		auto drawReturnMark = [&](int xLeft) -> int {
			const int w = qMax(12, fm.horizontalAdvance(QChar(u'□')));
			const int h = fm.ascent() + 2;
			const int yTop = y + yOff;
			const int xStart = xLeft + 3;
			const int xRight = xLeft + w - 3;
			const int head = qMax(3, h / 5);
			const int yMid = yTop + (h * 2) / 3;
			const int yStart = yMid - head;
			painter.setPen(m_controlMarkColor);
			painter.drawLine(xRight, yStart, xRight, yMid);
			painter.drawLine(xStart, yMid, xRight, yMid);
			painter.drawLine(xStart, yMid, xStart + head, yMid - head);
			painter.drawLine(xStart, yMid, xStart + head, yMid + head);
			return xLeft + w;
		};
		if( !m_preedit.isEmpty() && viewLine == mgr.viewLineAtPos(m_cursor.position()) ) {
			int curOff = (int)(m_cursor.position() - linePos);
			if( curOff < 0 ) curOff = 0;
			if( curOff > text.size() ) curOff = (int)text.size();
			QString before = text.left(curOff);
			QString after = text.mid(curOff);
			int xPre = drawColoredSegment(LEFT_MARGIN, yBase, before, segOff);
			int wPre = fm.horizontalAdvance(m_preedit);
			painter.setPen(defaultTextColor);
			painter.drawText(xPre, yBase, m_preedit);
			painter.drawLine(xPre, yBase + 1, xPre + wPre, yBase + 1);
			int xEnd = drawColoredSegment(xPre + wPre, yBase, after, segOff + curOff);
			if( hasNewline ) {
				drawReturnMark(xEnd + 1);
			} else if( viewLine == mgr.viewLineCount() - 1 ) {
				painter.setPen(m_controlMarkColor);
				painter.drawText(xEnd + 2, yBase, QStringLiteral("EOF"));
			}
		} else {
			int xEnd = LEFT_MARGIN;
			const bool hasInlinePads = useDiffRows && ln < m_diffLineInfos.size() && !m_diffLineInfos[ln].inlinePads.isEmpty();
			if( hasInlinePads ) {
				const int seg = viewLine - mgr.lineToViewLine(ln);
				qsizetype chunkStart = 0;
				for( const DiffInlinePad &pad : m_diffLineInfos[ln].inlinePads ) {
					if( pad.widthPx <= 0 ) continue;
					if( pad.seg >= 0 && pad.seg != seg ) continue;
					const qsizetype localOff = pad.offset - segOff;
					if( localOff < chunkStart || localOff > text.size() ) continue;
					if( localOff > chunkStart )
						xEnd = drawColoredSegment(xEnd, yBase, text.mid(chunkStart, localOff - chunkStart), segOff + chunkStart);
					painter.fillRect(xEnd, y, pad.widthPx, lh, kDiffBgDeleted);
					xEnd += pad.widthPx;
					chunkStart = localOff;
				}
				if( chunkStart < text.size() )
					xEnd = drawColoredSegment(xEnd, yBase, text.mid(chunkStart), segOff + chunkStart);
			} else {
				xEnd = drawColoredSegment(LEFT_MARGIN, yBase, text, segOff);
			}
			if( hasNewline )
				xEnd = drawReturnMark(xEnd + 1);
			if( mdHL && mgr.isFolded(ln)
				&& viewLine == mgr.lineToViewLine(ln) + mgr.viewLineCountIn(ln) - 1 ) {
				const int hiddenCnt = mgr.foldedHiddenCount(ln);
				if( hiddenCnt > 0 ) {
					painter.setPen(Qt::blue);
					const QString foldTag = QStringLiteral("[+%1 lines]").arg(hiddenCnt);
					const int xTag = xEnd + fm.horizontalAdvance(QChar(' ')) * 2;
					painter.drawText(xTag, yBase, foldTag);
					xEnd = xTag + fm.horizontalAdvance(foldTag);
				}
			}
			if( !hasNewline && viewLine == mgr.viewLineCount() - 1 && m_doc.characterCount() > 0 ) {
				painter.setPen(m_controlMarkColor);
				painter.drawText(xEnd + 2, yBase, QStringLiteral("EOF"));
			}
		}
		if( useDiffRows && ln < m_diffLineInfos.size() && !m_diffLineInfos[ln].gaps.isEmpty() ) {
			const TextDocument::pos_t lineStart = mgr.lineStartPos(ln);
			const TextDocument::pos_t visEnd = linePos + mgr.viewLineLength(viewLine);
			const bool isLastSeg = (viewLine == mgr.lineToViewLine(ln) + mgr.viewLineCountIn(ln) - 1);
			const auto &pads = m_diffLineInfos[ln].inlinePads;
			for( int gapOff : m_diffLineInfos[ln].gaps ) {
				bool coveredByPad = false;
				for( const DiffInlinePad &pad : pads ) {
					if( pad.offset == gapOff && pad.widthPx > 0 ) {
						coveredByPad = true;
						break;
					}
				}
				if( coveredByPad ) continue;
				const TextDocument::pos_t gp = lineStart + gapOff;
				if( gp < linePos ) continue;
				if( gp > visEnd || (!isLastSeg && gp == visEnd) ) continue;
				const int gx = xOfPosInViewLine(viewLine, gp);
				painter.fillRect(gx - 1, y + 2, 2, qMax(4, lh - 4), kDiffGapColor);
			}
		}
	}
	//	EOF を超えて拡張された仮想 BOX 選択領域の描画
	if( isBoxSel && m_cursor.hasVirtualBoxBounds() && !useDiffRows && boxBotVL >= mgr.viewLineCount() ) {
		const QColor boxFill = isDarkBg ? QColor(0x2A, 0x7A, 0x5E, 0xC8) : QColor(0x98, 0xE2, 0xC6, 0xB8);
		const QColor boxBorder = isDarkBg ? QColor(0x58, 0xC8, 0x9E, 0xE0) : QColor(0x20, 0x90, 0x68, 0xD0);
		const int w = boxX2 > boxX1 ? (boxX2 - boxX1) : 2;
		const int startVL = qMax(mgr.viewLineCount(), qMax(boxTopVL, top + firstRow));
		const int endVL = qMin(boxBotVL, top + lastRow);
		for( int vl = startVL; vl <= endVL; ++vl ) {
			const int y = (vl - top) * lh;
			painter.fillRect(boxX1, y, w, lh, boxFill);
			painter.setPen(boxBorder);
			painter.drawLine(boxX1, y, boxX1, y + lh - 1);
			painter.drawLine(boxX1 + w - 1, y, boxX1 + w - 1, y + lh - 1);
			if( vl == boxTopVL )
				painter.drawLine(boxX1, y, boxX1 + w - 1, y);
			if( vl == boxBotVL )
				painter.drawLine(boxX1, y + lh - 1, boxX1 + w - 1, y + lh - 1);
		}
	}
	//	カーソル（フォーカス時は赤 2px 縦棒、非フォーカス時は淡い赤の矩形）
	if( !hasSel ) {
		const bool isViBlockCaret = (m_vi.isEnabled() && m_vi.mode() == ViMode::VisualBlock && !useDiffRows);
		const int cv = isViBlockCaret
			? m_vi.blockCursorVL()
			: displayRowForViewLine(mgr.viewLineAtPos(m_cursor.position()));
		if( cv >= top && cv < top + rows ) {
			int x = isViBlockCaret
				? (LEFT_MARGIN + m_vi.blockCursorCol() * qMax(1, fm.horizontalAdvance(QChar(' '))))
				: xOfPos(m_cursor.position());
			if( !m_preedit.isEmpty() )
				x += fm.horizontalAdvance(m_preedit.left(m_preeditCursor));
			const int y0 = (cv - top) * lh + yOff;
			const int caretH = qMin(fm.ascent() + 2, lh - yOff);
			if( hasFocus() ) {
				if( m_caretVisible ) {
					const bool blockCaret = m_vi.isEnabled() && m_vi.mode() != ViMode::Insert;
					if( blockCaret ) {
						const TextDocument::pos_t cpos = m_cursor.position();
						const TextDocument::pos_t total = m_doc.characterCount();
						const QChar chAt = (isViBlockCaret && cv >= mgr.viewLineCount())
							? QChar(' ')
							: ((cpos < total) ? m_doc.characterAt(cpos) : QChar(' '));
						int w = 6;
						if( chAt == QChar('\n') || chAt == QChar('\t') || chAt.isNull() ) {
							w = qMax(6, fm.horizontalAdvance(QChar(' ')));
						} else if( chAt.isHighSurrogate() && cpos + 1 < total && m_doc.characterAt(cpos + 1).isLowSurrogate() ) {
							const QChar pair[2] = { chAt, m_doc.characterAt(cpos + 1) };
							w = qMax(6, fm.horizontalAdvance(QString(pair, 2)));
						} else {
							w = qMax(6, fm.horizontalAdvance(chAt));
						}
						if( m_vi.mode() == ViMode::Replace ) {
							painter.fillRect(x, y0, w, caretH, QColor(255, 0, 0, 120));
						} else if( m_vi.mode() == ViMode::Keisen ) {
							const int halfH = qMax(2, caretH / 2);
							const QColor keisenCol = m_vi.isKeisenThick()
								? QColor(0, 60, 200, 190)
								: QColor(0, 120, 220, 140);
							painter.fillRect(x, y0 + caretH - halfH, w, halfH, keisenCol);
						} else {
							const int halfH = qMax(2, caretH / 2);
							painter.fillRect(x, y0 + caretH - halfH, w, halfH, QColor(255, 0, 0, 120));
						}
					} else {
						painter.fillRect(x, y0, 2, caretH, Qt::red);
					}
				}
			} else {
				const int w = qMax(4, fm.horizontalAdvance(QChar(' ')));
				const QColor ic = isDarkBg ? QColor(0xFF, 0x60, 0x60, 110) : QColor(0xE8, 0x40, 0x40, 100);
				painter.fillRect(x, y0, w, caretH, ic);
			}
		}
	}
	//	ドラッグ＆ドロップ中の挿入先インジケータ
	if( m_dropIndicatorVisible ) {
		if( m_dropBoxActive && m_dropBoxRows > 0 ) {
			const int dispTop = (m_dropBoxLine < mgr.lineCount())
				? displayRowForViewLine(mgr.lineToViewLine(m_dropBoxLine))
				: (qMax(0, totalDisplayRows() - 1) + (m_dropBoxLine - qMax(0, mgr.lineCount() - 1)));
			const int rx = xOfVirtualLineCol(m_dropBoxLine, m_dropBoxCol);
			const int ry = (dispTop - top) * lh;
			const int rw = qMax(4, m_dropBoxPixelW);
			const int rh = m_dropBoxRows * lh;
			const QColor boxDropFill = isDarkBg ? QColor(0x40, 0xB0, 0xFF, 0x45) : QColor(0x00, 0x78, 0xD7, 0x38);
			const QColor boxDropBorder = isDarkBg ? QColor(0x60, 0xC8, 0xFF, 0xE0) : QColor(0x00, 0x78, 0xD7, 0xE0);
			painter.fillRect(rx, ry, rw, rh, boxDropFill);
			QPen dropPen(boxDropBorder, 2, Qt::DashLine);
			painter.setPen(dropPen);
			painter.setBrush(Qt::NoBrush);
			painter.drawRect(rx, ry, rw - 1, rh - 1);
		} else {
			const int cv = displayRowForViewLine(mgr.viewLineAtPos(m_dropIndicatorPos));
			if( cv >= top && cv < top + rows ) {
				const int x = xOfPos(m_dropIndicatorPos);
				const int y0 = (cv - top) * lh + yOff;
				const int caretH = qMin(fm.ascent() + 2, lh - yOff);
				painter.fillRect(x, y0, 2, caretH, QColor(0, 120, 215));
			}
		}
	}
}

void TextEdit::enterInsertModeFromIme()
{
	updateImeCursorPos();
	if( !m_vi.isEnabled() || m_vi.mode() == ViMode::Insert )
		return;
	m_vi.enterInsertFromIme(this);
	m_caretVisible = true;
	if( hasFocus() && m_blinkTimer )
		m_blinkTimer->start();
	viewport()->update();
}

void TextEdit::syncImeToViMode()
{
	updateImeCursorPos();
	if( !m_vi.isEnabled() || m_vi.mode() == ViMode::Insert )
		return;
	if( isImeOpen(this) )
		enterInsertModeFromIme();
}

void TextEdit::doKeisenRight(bool erase, bool thick)
{
	const QFontMetrics fm = fontMetrics();
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const int ln = mgr.lineAtPos(m_cursor.position());
	auto lineStr = [&](int row) {
		if( row < 0 || row >= mgr.lineCount() ) return QString();
		QString s = m_doc.findBlockByNumber(row).text();
		if( s.endsWith(QChar('\n')) ) s.chop(1);
		if( s.endsWith(QChar('\r')) ) s.chop(1);
		return s;
	};
	const int tw = mgr.tabWidth();
	const QString line = lineStr(ln);
	const QString prev = lineStr(ln - 1);
	const QString next = lineStr(ln + 1);
	const TextDocument::pos_t lineStart = mgr.lineStartPos(ln);
	const int ix0 = qBound(0, static_cast<int>(m_cursor.position() - lineStart), (int)line.size());
	const int vc0 = visualColOfText(line.left(ix0), fm, tw);

	int ix1 = ix0;
	QString str = erase ? QStringLiteral("  ") : (thick ? QStringLiteral("━") : QStringLiteral("─"));
	if( ix0 < line.size() ) {
		do { ++ix1; } while( ix1 < line.size() && visualColOfText(line.left(ix1), fm, tw) < vc0 + 2 );
		str = calcKeisenChar(erase, thick, KDir_Right, false, line, ix0, fm, prev, next, tw);
	}
	int ix2 = ix1;
	QString str2 = erase ? QStringLiteral("  ") : QStringLiteral("→");
	if( ix1 < line.size() ) {
		do { ++ix2; } while( ix2 < line.size() && visualColOfText(line.left(ix2), fm, tw) < vc0 + 4 );
		str2 = calcKeisenChar(erase, thick, KDir_Left, true, line, ix1, fm, prev, next, tw);
	}
	const int rightCol = visualColOfText(line.left(ix2), fm, tw);
	const QString pdRight = (rightCol > vc0 + 4) ? QString(rightCol - (vc0 + 4), u' ') : QString();

	m_doc.undoMgr().openBlock();
	m_doc.replace(lineStart + ix0, lineStart + ix2, str + str2 + pdRight);
	m_doc.undoMgr().closeBlock();
	m_doc.undoMgr().prohibitMergeUndo();
	m_cursor.setPosition(lineStart + ix0 + static_cast<TextDocument::pos_t>(str.size()));
	afterChange(true);
}

void TextEdit::doKeisenLeft(bool erase, bool thick)
{
	const QFontMetrics fm = fontMetrics();
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const int ln = mgr.lineAtPos(m_cursor.position());
	const TextDocument::pos_t lineStart = mgr.lineStartPos(ln);
	const int ix0 = static_cast<int>(m_cursor.position() - lineStart);
	if( ix0 <= 0 ) return;

	auto lineStr = [&](int row) {
		if( row < 0 || row >= mgr.lineCount() ) return QString();
		QString s = m_doc.findBlockByNumber(row).text();
		if( s.endsWith(QChar('\n')) ) s.chop(1);
		if( s.endsWith(QChar('\r')) ) s.chop(1);
		return s;
	};
	const int tw = mgr.tabWidth();
	const QString line = lineStr(ln);
	const QString prev = lineStr(ln - 1);
	const QString next = lineStr(ln + 1);
	const int vc0 = visualColOfText(line.left(ix0), fm, tw);
	if( vc0 < 2 ) return;

	int ix1 = ix0;
	QString src = erase ? QStringLiteral("  ") : (thick ? QStringLiteral("━") : QStringLiteral("─"));
	if( ix0 < line.size() ) {
		do { ++ix1; } while( ix1 < line.size() && visualColOfText(line.left(ix1), fm, tw) < vc0 + 2 );
		src = calcKeisenChar(erase, thick, KDir_Left, false, line, ix0, fm, prev, next, tw);
	}
	const int rightCol = visualColOfText(line.left(ix1), fm, tw);
	const QString pdRight = (rightCol > vc0 + 2) ? QString(rightCol - (vc0 + 2), u' ') : QString();
	int ixL = ix0;
	while( ixL > 0 && visualColOfText(line.left(ixL), fm, tw) > vc0 - 2 )
		--ixL;
	const int vcL = visualColOfText(line.left(ixL), fm, tw);
	const QString pdLeft = (vcL < vc0 - 2) ? QString((vc0 - 2) - vcL, u' ') : QString();
	const QString dst = pdLeft.isEmpty()
		? calcKeisenChar(erase, thick, KDir_Right, true, line, ixL, fm, prev, next, tw)
		: calcKeisenChar(erase, thick, KDir_Right, true, QString(), 0, fm, prev, next, tw);

	m_doc.undoMgr().openBlock();
	m_doc.replace(lineStart + ixL, lineStart + ix1, pdLeft + dst + src + pdRight);
	m_doc.undoMgr().closeBlock();
	m_doc.undoMgr().prohibitMergeUndo();
	m_cursor.setPosition(lineStart + ixL + static_cast<TextDocument::pos_t>(pdLeft.size()));
	afterChange(true);
}

void TextEdit::doKeisenUp(bool erase, bool thick)
{
	const QFontMetrics fm = fontMetrics();
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const int ln = mgr.lineAtPos(m_cursor.position());
	if( ln <= 0 ) return;

	auto lineStr = [&](int row) {
		if( row < 0 || row >= mgr.lineCount() ) return QString();
		QString s = m_doc.findBlockByNumber(row).text();
		if( s.endsWith(QChar('\n')) ) s.chop(1);
		if( s.endsWith(QChar('\r')) ) s.chop(1);
		return s;
	};
	const int tw = mgr.tabWidth();
	const QString curLine = lineStr(ln);
	const QString prevOfCur = lineStr(ln - 1);
	const QString nextOfCur = lineStr(ln + 1);
	const TextDocument::pos_t curStart = mgr.lineStartPos(ln);
	const int ix0 = qBound(0, static_cast<int>(m_cursor.position() - curStart), (int)curLine.size());
	const int vc0 = visualColOfText(curLine.left(ix0), fm, tw);

	int ix1 = ix0;
	while( ix1 < curLine.size() && visualColOfText(curLine.left(ix1), fm, tw) < vc0 + 2 )
		++ix1;
	const int curRightCol = visualColOfText(curLine.left(ix1), fm, tw);
	const QString curPdRight = (curRightCol > vc0 + 2) ? QString(curRightCol - (vc0 + 2), u' ') : QString();
	const QString srcStr = calcKeisenChar(erase, thick, KDir_Up, false, curLine, ix0, fm, prevOfCur, nextOfCur, tw);

	m_doc.undoMgr().openBlock();
	m_doc.replace(curStart + ix0, curStart + ix1, srcStr + curPdRight);

	//	上行（ln - 1）の vc0 位置を準備して置換
	QString upLine = lineStr(ln - 1);
	const QString prevOfUp = lineStr(ln - 2);
	const QString updatedCurLine = lineStr(ln);
	const TextDocument::pos_t upStart = mgr.lineStartPos(ln - 1);
	int uix = 0;
	while( uix < upLine.size() && visualColOfText(upLine.left(uix), fm, tw) < vc0 )
		++uix;
	const int uvc = visualColOfText(upLine.left(uix), fm, tw);
	if( uvc < vc0 ) {
		const QString pad(vc0 - uvc, u' ');
		m_doc.insert(upStart + uix, pad);
		upLine.insert(uix, pad);
		uix += static_cast<int>(pad.size());
	}
	QString pdLeft, pdRight;
	while( uix > 0 && visualColOfText(upLine.left(uix), fm, tw) > vc0 )
		--uix;
	const int leftCol = visualColOfText(upLine.left(uix), fm, tw);
	if( leftCol < vc0 )
		pdLeft = QString(vc0 - leftCol, u' ');
	int uix2 = uix;
	while( uix2 < upLine.size() && visualColOfText(upLine.left(uix2), fm, tw) < vc0 + 2 )
		++uix2;
	const int rightCol = visualColOfText(upLine.left(uix2), fm, tw);
	if( rightCol > vc0 + 2 )
		pdRight = QString(rightCol - (vc0 + 2), u' ');
	const QString dstStr = pdLeft.isEmpty()
		? calcKeisenChar(erase, thick, KDir_Down, true, upLine, uix, fm, prevOfUp, updatedCurLine, tw)
		: calcKeisenChar(erase, thick, KDir_Down, true, QString(), 0, fm, prevOfUp, updatedCurLine, tw);
	m_doc.replace(upStart + uix, upStart + uix2, pdLeft + dstStr + pdRight);

	m_doc.undoMgr().closeBlock();
	m_doc.undoMgr().prohibitMergeUndo();
	m_cursor.setPosition(upStart + uix + static_cast<TextDocument::pos_t>(pdLeft.size()));
	afterChange(true);
}

void TextEdit::doKeisenDown(bool erase, bool thick)
{
	const QFontMetrics fm = fontMetrics();
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const int ln = mgr.lineAtPos(m_cursor.position());

	auto lineStr = [&](int row) {
		if( row < 0 || row >= mgr.lineCount() ) return QString();
		QString s = m_doc.findBlockByNumber(row).text();
		if( s.endsWith(QChar('\n')) ) s.chop(1);
		if( s.endsWith(QChar('\r')) ) s.chop(1);
		return s;
	};
	const int tw = mgr.tabWidth();
	const QString curLine = lineStr(ln);
	const QString prevOfCur = lineStr(ln - 1);
	const QString nextOfCur = lineStr(ln + 1);
	const TextDocument::pos_t curStart = mgr.lineStartPos(ln);
	const int ix0 = qBound(0, static_cast<int>(m_cursor.position() - curStart), (int)curLine.size());
	const int vc0 = visualColOfText(curLine.left(ix0), fm, tw);

	int ix1 = ix0;
	while( ix1 < curLine.size() && visualColOfText(curLine.left(ix1), fm, tw) < vc0 + 2 )
		++ix1;
	const int curRightCol = visualColOfText(curLine.left(ix1), fm, tw);
	const QString curPdRight = (curRightCol > vc0 + 2) ? QString(curRightCol - (vc0 + 2), u' ') : QString();
	const QString srcStr = calcKeisenChar(erase, thick, KDir_Down, false, curLine, ix0, fm, prevOfCur, nextOfCur, tw);

	m_doc.undoMgr().openBlock();
	m_doc.replace(curStart + ix0, curStart + ix1, srcStr + curPdRight);

	if( ln + 1 >= mgr.lineCount() ) {
		m_doc.insert(mgr.lineEndPos(ln), QStringLiteral("\n"));
	}

	//	下行（ln + 1）の vc0 位置を準備して置換
	QString dnLine = lineStr(ln + 1);
	const QString updatedCurLine = lineStr(ln);
	const QString nextOfDn = lineStr(ln + 2);
	const TextDocument::pos_t dnStart = mgr.lineStartPos(ln + 1);
	int dix = 0;
	while( dix < dnLine.size() && visualColOfText(dnLine.left(dix), fm, tw) < vc0 )
		++dix;
	const int dvc = visualColOfText(dnLine.left(dix), fm, tw);
	if( dvc < vc0 ) {
		const QString pad(vc0 - dvc, u' ');
		m_doc.insert(dnStart + dix, pad);
		dnLine.insert(dix, pad);
		dix += static_cast<int>(pad.size());
	}
	QString pdLeft, pdRight;
	while( dix > 0 && visualColOfText(dnLine.left(dix), fm, tw) > vc0 )
		--dix;
	const int leftCol = visualColOfText(dnLine.left(dix), fm, tw);
	if( leftCol < vc0 )
		pdLeft = QString(vc0 - leftCol, u' ');
	int dix2 = dix;
	while( dix2 < dnLine.size() && visualColOfText(dnLine.left(dix2), fm, tw) < vc0 + 2 )
		++dix2;
	const int rightCol = visualColOfText(dnLine.left(dix2), fm, tw);
	if( rightCol > vc0 + 2 )
		pdRight = QString(rightCol - (vc0 + 2), u' ');
	const QString dstStr = pdLeft.isEmpty()
		? calcKeisenChar(erase, thick, KDir_Up, true, dnLine, dix, fm, updatedCurLine, nextOfDn, tw)
		: calcKeisenChar(erase, thick, KDir_Up, true, QString(), 0, fm, updatedCurLine, nextOfDn, tw);
	m_doc.replace(dnStart + dix, dnStart + dix2, pdLeft + dstStr + pdRight);

	m_doc.undoMgr().closeBlock();
	m_doc.undoMgr().prohibitMergeUndo();
	m_cursor.setPosition(dnStart + dix + static_cast<TextDocument::pos_t>(pdLeft.size()));
	afterChange(true);
}

void TextEdit::openLineWithKeisen(bool nextLine)
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const int nLines = mgr.lineCount();
	if( nLines <= 0 )
		return;

	//	BOX 選択状態：F7 は選択領域の左、Shift+F7 は選択領域の右に半角空白 2 つ（横罫線が連続する場合は横罫線）を挿入
	if( m_cursor.isBoxSelection() ) {
		int topVL = 0, botVL = 0, leftCol = 0, rightCol = 0;
		if( !m_cursor.boxSelectionViewBounds(topVL, botVL, leftCol, rightCol) )
			return;
		const int maxVL = qMax(0, mgr.viewLineCount() - 1);
		const int topLn = qBound(0, mgr.viewLineToLine(qBound(0, topVL, maxVL)), nLines - 1);
		const int botLn = qBound(topLn, mgr.viewLineToLine(qBound(0, botVL, maxVL)), nLines - 1);
		const int targetCol = nextLine ? leftCol : rightCol;

		enum HLineKind { HL_None = 0, HL_Thin, HL_Thick, HL_Double };
		auto rightConnKind = [](QChar ch) -> HLineKind {
			const ushort bits = getKeisenBits(ch);
			if( bits & KDir_DblRight )   return HL_Double;
			if( bits & KDir_ThickRight ) return HL_Thick;
			if( bits & KDir_Right )      return HL_Thin;
			return HL_None;
		};
		auto leftConnKind = [](QChar ch) -> HLineKind {
			const ushort bits = getKeisenBits(ch);
			if( bits & KDir_DblLeft )   return HL_Double;
			if( bits & KDir_ThickLeft ) return HL_Thick;
			if( bits & KDir_Left )      return HL_Thin;
			return HL_None;
		};

		bool changed = false;
		m_doc.undoMgr().openBlock();
		for( int ln = botLn; ln >= topLn; --ln ) {
			const TextDocument::pos_t lineStart = mgr.lineStartPos(ln);
			const TextDocument::pos_t lineEnd = mgr.lineEndPos(ln);
			int col = 0;
			TextDocument::pos_t insPos = lineStart;
			while( insPos < lineEnd && col < targetCol ) {
				col += mgr.charWidth(m_doc.characterAt(insPos), col);
				++insPos;
			}
			if( col < targetCol )
				continue;

			const QChar leftCh = (insPos > lineStart) ? m_doc.characterAt(insPos - 1) : QChar();
			const QChar rightCh = (insPos < lineEnd) ? m_doc.characterAt(insPos) : QChar();
			const HLineKind lKind = rightConnKind(leftCh);
			const HLineKind rKind = leftConnKind(rightCh);

			QString insText = QStringLiteral("  ");
			if( lKind != HL_None && rKind != HL_None ) {
				if( lKind == HL_Double || rKind == HL_Double )
					insText = QStringLiteral("═");
				else if( lKind == HL_Thick && rKind == HL_Thick )
					insText = QStringLiteral("━");
				else if( lKind == HL_Thin && rKind == HL_Thin )
					insText = QStringLiteral("─");
				else if( lKind == HL_Thick && rKind == HL_Thin )
					insText = QStringLiteral("╾");
				else
					insText = QStringLiteral("╼");
			} else if( lKind != HL_None && rightCh == QChar(u'→') ) {
				insText = (lKind == HL_Double) ? QStringLiteral("═")
					: (lKind == HL_Thick ? QStringLiteral("━") : QStringLiteral("─"));
			} else if( rKind != HL_None && leftCh == QChar(u'←') ) {
				insText = (rKind == HL_Double) ? QStringLiteral("═")
					: (rKind == HL_Thick ? QStringLiteral("━") : QStringLiteral("─"));
			}

			m_doc.insert(insPos, insText);
			changed = true;
		}
		m_doc.undoMgr().closeBlock();
		if( changed )
			m_doc.undoMgr().prohibitMergeUndo();

		const int shift = (changed && nextLine) ? 2 : 0;
		const int newLeftCol = leftCol + shift;
		const int newRightCol = rightCol + shift;
		auto posAtLineCol = [&](int ln, int goalCol) -> TextDocument::pos_t {
			const TextDocument::pos_t ls = mgr.lineStartPos(ln);
			const TextDocument::pos_t le = mgr.lineEndPos(ln);
			int c = 0;
			TextDocument::pos_t p = ls;
			while( p < le && c < goalCol ) {
				c += mgr.charWidth(m_doc.characterAt(p), c);
				++p;
			}
			return p;
		};
		m_cursor.setPosition(posAtLineCol(topLn, newLeftCol), TextCursor::MoveAnchor);
		m_cursor.setPosition(posAtLineCol(botLn, newRightCol), TextCursor::KeepAnchor);
		m_cursor.setBoxSelection(true);
		afterChange(changed);
		return;
	}

	if( m_vi.isEnabled() && (m_vi.mode() == ViMode::Visual || m_vi.mode() == ViMode::VisualLine) )
		m_vi.setMode(ViMode::Normal, this);

	const int curLn = mgr.lineAtPos(m_cursor.position());
	const int aboveLn = nextLine ? curLn : (curLn > 0 ? curLn - 1 : -1);
	const int belowLn = nextLine ? (curLn + 1 < nLines ? curLn + 1 : -1) : curLn;

	auto lineStr = [&](int row) -> QString {
		if( row < 0 || row >= nLines ) return QString();
		QString s = m_doc.findBlockByNumber(row).text();
		if( s.endsWith(QChar('\n')) ) s.chop(1);
		if( s.endsWith(QChar('\r')) ) s.chop(1);
		return s;
	};

	const QString aboveText = lineStr(aboveLn);
	const QString belowText = lineStr(belowLn);

	const QFontMetrics fm = fontMetrics();
	const int hw = qMax(1, fm.horizontalAdvance(QChar('A')));
	const int tw = qMax(1, mgr.tabWidth());
	auto charVisualWidth = [&](QChar ch, int vc) -> int {
		if( ch == QChar('\t') )
			return tw - (vc % tw);
		return qMax(1, (fm.horizontalAdvance(ch) + hw / 2) / hw);
	};

	enum VLineKind { VL_None = 0, VL_Thin, VL_Thick, VL_Double };
	QMap<int, VLineKind> aboveDown;
	QMap<int, VLineKind> belowUp;

	{
		int vc = 0;
		for( int i = 0; i < aboveText.size(); ++i ) {
			const QChar ch = aboveText[i];
			const ushort bits = getKeisenBits(ch);
			VLineKind kind = VL_None;
			if( bits & KDir_DblDown )
				kind = VL_Double;
			else if( bits & KDir_ThickDown )
				kind = VL_Thick;
			else if( bits & KDir_Down )
				kind = VL_Thin;
			if( kind != VL_None )
				aboveDown.insert(vc, kind);
			vc += charVisualWidth(ch, vc);
		}
	}
	{
		int vc = 0;
		for( int i = 0; i < belowText.size(); ++i ) {
			const QChar ch = belowText[i];
			const ushort bits = getKeisenBits(ch);
			VLineKind kind = VL_None;
			if( bits & KDir_DblUp )
				kind = VL_Double;
			else if( bits & KDir_ThickUp )
				kind = VL_Thick;
			else if( bits & KDir_Up )
				kind = VL_Thin;
			if( kind != VL_None )
				belowUp.insert(vc, kind);
			vc += charVisualWidth(ch, vc);
		}
	}

	QMap<int, QChar> placements;
	auto addKeisenCol = [&](int vc) {
		if( placements.contains(vc) )
			return;
		const VLineKind up = aboveDown.value(vc, VL_None);
		const VLineKind dn = belowUp.value(vc, VL_None);
		if( up == VL_None && dn == VL_None )
			return;
		QChar ch(u'│');
		if( up != VL_None && dn != VL_None ) {
			if( up == VL_Double || dn == VL_Double )
				ch = QChar(u'║');
			else if( up == VL_Thick && dn == VL_Thick )
				ch = QChar(u'┃');
			else if( up == VL_Thin && dn == VL_Thin )
				ch = QChar(u'│');
			else if( up == VL_Thick && dn == VL_Thin )
				ch = QChar(u'╿');
			else
				ch = QChar(u'╽');
		} else {
			const VLineKind k = (up != VL_None) ? up : dn;
			if( k == VL_Double )
				ch = QChar(u'║');
			else if( k == VL_Thick )
				ch = QChar(u'┃');
			else
				ch = QChar(u'│');
		}
		placements.insert(vc, ch);
	};
	for( auto it = aboveDown.constBegin(); it != aboveDown.constEnd(); ++it )
		addKeisenCol(it.key());
	for( auto it = belowUp.constBegin(); it != belowUp.constEnd(); ++it )
		addKeisenCol(it.key());

	//	縦罫線が無い場合、前後の行が GFM 表なら '|' を視覚カラム位置に揃えて補完
	bool isGfmCompletion = false;
	if( placements.isEmpty() ) {
		auto isUnescapedPipeIn = [](const QString &s, int idx) -> bool {
			if( idx < 0 || idx >= s.size() || s[idx] != QChar('|') )
				return false;
			int bs = 0;
			for( int k = idx - 1; k >= 0 && s[k] == QChar('\\'); --k )
				++bs;
			return (bs % 2) == 0;
		};
		auto isGfmTableRow = [&](int ln, const QString &text) -> bool {
			if( ln < 0 || text.isEmpty() )
				return false;
			int pipeCount = 0;
			for( int i = 0; i < text.size(); ++i ) {
				if( isUnescapedPipeIn(text, i) )
					++pipeCount;
			}
			if( pipeCount == 0 )
				return false;
			const LineMgr::LineType lt = mgr.lineType(ln);
			if( lt == LineMgr::LT_TABLE )
				return true;
			if( lt == LineMgr::LT_CODE_BLOCK || lt == LineMgr::LT_CODE_FENCE )
				return false;
			//	区切り行入力前の 1 行目 GFM 表（"| ... |" 形式）にも対応
			const QString trimmed = text.trimmed();
			return pipeCount >= 2 && trimmed.startsWith(QChar('|')) && isUnescapedPipeIn(trimmed, static_cast<int>(trimmed.size()) - 1);
		};

		const bool aboveIsGfm = isGfmTableRow(aboveLn, aboveText);
		const bool belowIsGfm = isGfmTableRow(belowLn, belowText);
		QString refGfmText;
		if( nextLine ) {
			if( aboveIsGfm ) refGfmText = aboveText;
			else if( belowIsGfm ) refGfmText = belowText;
		} else {
			if( belowIsGfm ) refGfmText = belowText;
			else if( aboveIsGfm ) refGfmText = aboveText;
		}
		if( !refGfmText.isEmpty() ) {
			isGfmCompletion = true;
			int vc = 0;
			for( int i = 0; i < refGfmText.size(); ++i ) {
				const QChar ch = refGfmText[i];
				if( isUnescapedPipeIn(refGfmText, i) )
					placements.insert(vc, QChar('|'));
				vc += charVisualWidth(ch, vc);
			}
		}
	}

	QString newLineText;
	int curVc = 0;
	int firstMarkerIdx = -1;
	int secondMarkerIdx = -1;
	for( auto it = placements.constBegin(); it != placements.constEnd(); ++it ) {
		const int targetVc = it.key();
		const QChar ch = it.value();
		if( targetVc < curVc )
			continue;
		if( targetVc > curVc ) {
			newLineText.append(QString(targetVc - curVc, QChar(' ')));
			curVc = targetVc;
		}
		if( firstMarkerIdx < 0 )
			firstMarkerIdx = static_cast<int>(newLineText.size());
		else if( secondMarkerIdx < 0 )
			secondMarkerIdx = static_cast<int>(newLineText.size());
		newLineText.append(ch);
		curVc += charVisualWidth(ch, curVc);
	}

	const TextDocument::pos_t insPos = nextLine ? mgr.lineEndPos(curLn) : mgr.lineStartPos(curLn);
	const TextDocument::pos_t newLineStart = nextLine ? (insPos + 1) : insPos;
	const QString insertStr = nextLine
		? (QStringLiteral("\n") + newLineText)
		: (newLineText + QStringLiteral("\n"));

	m_doc.undoMgr().openBlock();
	m_doc.insert(insPos, insertStr);
	m_doc.undoMgr().closeBlock();
	m_doc.undoMgr().prohibitMergeUndo();

	TextDocument::pos_t newCursorPos = newLineStart;
	if( firstMarkerIdx >= 0 ) {
		int offset = firstMarkerIdx + 1;
		if( isGfmCompletion && secondMarkerIdx > firstMarkerIdx + 2 )
			offset = firstMarkerIdx + 2;
		newCursorPos = newLineStart + offset;
	}
	m_cursor.setPosition(newCursorPos);
	afterChange(true);
}

void TextEdit::replaceRangeKeepingKeisen(TextDocument::pos_t delStart, TextDocument::pos_t delEnd, const QString &insText)
{
	const TextDocument::pos_t maxPos = m_doc.characterCount();
	delStart = qBound(static_cast<TextDocument::pos_t>(0), delStart, maxPos);
	delEnd = qBound(delStart, delEnd, maxPos);
	const bool hasErase = (delEnd > delStart);
	const bool hasInsert = !insText.isEmpty();
	if( !hasErase && !hasInsert )
		return;
	m_hintEditedLine = m_doc.lineMgr().lineAtPos(delStart);

	//	単一行編集かつ右側に罫線文字（または GFM 表の '|'）がある場合、表示カラム位置を半角空白で保つ
	//	ただし、罫線／'|' 直前の半角空白を直接削除する場合は単一行保護を行わない
	//	また、GFM 表の全行で対象 '|' の表示カラム位置が揃っている場合、'|' の左右移動に他行も追従させる（案A）
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const QFontMetrics fm = fontMetrics();
	const int tw = qMax(1, mgr.tabWidth());
	auto stripEol = [](QString s) -> QString {
		if( s.endsWith(QChar('\n')) ) s.chop(1);
		if( s.endsWith(QChar('\r')) ) s.chop(1);
		return s;
	};
	auto isUnescapedPipeIn = [](const QString &s, int idx) -> bool {
		if( idx < 0 || idx >= s.size() || s[idx] != QChar('|') )
			return false;
		int bs = 0;
		for( int k = idx - 1; k >= 0 && s[k] == QChar('\\'); --k )
			++bs;
		return (bs % 2) == 0;
	};
	auto findNthUnescapedPipe = [&](const QString &s, int ordinal, int *prevPipeOut = nullptr) -> int {
		int cnt = 0;
		int prevIdx = -1;
		for( int i = 0; i < s.size(); ++i ) {
			if( isUnescapedPipeIn(s, i) ) {
				if( cnt == ordinal ) {
					if( prevPipeOut ) *prevPipeOut = prevIdx;
					return i;
				}
				prevIdx = i;
				++cnt;
			}
		}
		if( prevPipeOut ) *prevPipeOut = prevIdx;
		return -1;
	};
	auto countUnescapedPipes = [&](const QString &s) -> int {
		int cnt = 0;
		for( int i = 0; i < s.size(); ++i ) {
			if( isUnescapedPipeIn(s, i) )
				++cnt;
		}
		return cnt;
	};
	struct AlignedRowInfo {
		int ln = -1;
		int pipeIdx = -1;
		int prevPipeIdx = -1;
		bool isSep = false;
	};
	int keisenLn = -1;
	int keisenIdxBefore = -1;
	int keisenColBefore = 0;
	bool barrierIsPipe = false;
	int gfmEditLn = -1;
	int gfmPipeOrdinal = -1;
	int gfmPipeColBefore = 0;
	int gfmPipeCountBefore = -1;
	QVector<AlignedRowInfo> alignedRows;
	if( !insText.contains(QChar('\n')) && !insText.contains(QChar('\r')) ) {
		const int ln0 = mgr.lineAtPos(delStart);
		const int ln1 = mgr.lineAtPos(delEnd);
		if( ln0 == ln1 ) {
			const TextDocument::pos_t lineStart = mgr.lineStartPos(ln0);
			const QString lineText = stripEol(m_doc.findBlockByNumber(ln0).text());
			const bool isAnyGfmTableLine = m_markdownHighlight
				&& mgr.lineType(ln0) == LineMgr::LT_TABLE
				&& lineText.contains(QChar('|'));
			const bool isSepLine = isAnyGfmTableLine && isGfmSepRow(lineText);
			const bool isGfmTableLine = isAnyGfmTableLine && !isSepLine;
			auto isUnescapedPipe = [&](int idx) -> bool {
				return isUnescapedPipeIn(lineText, idx);
			};
			bool erasingPipe = false;
			if( isAnyGfmTableLine && hasErase ) {
				const int ds = qBound(0, static_cast<int>(delStart - lineStart), static_cast<int>(lineText.size()));
				const int de = qBound(ds, static_cast<int>(delEnd - lineStart), static_cast<int>(lineText.size()));
				for( int k = ds; k < de; ++k ) {
					if( isUnescapedPipe(k) ) {
						erasingPipe = true;
						break;
					}
				}
			}
			const int nextIdx = qBound(0, static_cast<int>(delEnd - lineStart), static_cast<int>(lineText.size()));
			const bool nextIsKeisen = (nextIdx < lineText.size() && getKeisenBits(lineText[nextIdx]) != 0);
			const bool nextIsPipe = (isGfmTableLine && isUnescapedPipe(nextIdx));
			bool allDeletedAreSpaces = hasErase && !hasInsert;
			if( allDeletedAreSpaces ) {
				for( TextDocument::pos_t p = delStart; p < delEnd; ++p ) {
					const QChar ch = m_doc.characterAt(p);
					if( ch != QChar(' ') && ch != QChar(0x3000) ) {
						allDeletedAreSpaces = false;
						break;
					}
				}
			}
			const bool deletingSpaceRightBeforeBarrier = allDeletedAreSpaces && (nextIsKeisen || nextIsPipe);
			if( !deletingSpaceRightBeforeBarrier && !erasingPipe ) {
				for( int i = nextIdx; i < lineText.size(); ++i ) {
					if( getKeisenBits(lineText[i]) != 0 ) {
						keisenLn = ln0;
						keisenIdxBefore = i;
						keisenColBefore = visualColOfText(lineText.left(i), fm, tw);
						barrierIsPipe = false;
						break;
					}
					if( isGfmTableLine && isUnescapedPipe(i) ) {
						keisenLn = ln0;
						keisenIdxBefore = i;
						keisenColBefore = visualColOfText(lineText.left(i), fm, tw);
						barrierIsPipe = true;
						break;
					}
				}
			}
			//	GFM 表の他行追従対象（編集前の時点で全行の同じ列 '|' が同一カラムに揃っているか確認）
			if( isAnyGfmTableLine && !erasingPipe && !insText.contains(QChar('|'))
				&& !(keisenIdxBefore >= 0 && !barrierIsPipe) )
			{
				int targetPipeIdx = -1;
				for( int i = nextIdx; i < lineText.size(); ++i ) {
					if( getKeisenBits(lineText[i]) != 0 )
						break;
					if( isUnescapedPipe(i) ) {
						targetPipeIdx = i;
						break;
					}
				}
				if( targetPipeIdx > 0 ) {
					int ord = 0;
					for( int i = 0; i < targetPipeIdx; ++i ) {
						if( isUnescapedPipe(i) )
							++ord;
					}
					const int colBefore = visualColOfText(lineText.left(targetPipeIdx), fm, tw);
					if( colBefore > 0 ) {
						int tblTop = ln0;
						while( tblTop > 0 && mgr.lineType(tblTop - 1) == LineMgr::LT_TABLE ) {
							if( !stripEol(m_doc.findBlockByNumber(tblTop - 1).text()).contains(QChar('|')) )
								break;
							--tblTop;
						}
						int tblBot = ln0;
						const int totalLines = mgr.lineCount();
						while( tblBot + 1 < totalLines && mgr.lineType(tblBot + 1) == LineMgr::LT_TABLE ) {
							if( !stripEol(m_doc.findBlockByNumber(tblBot + 1).text()).contains(QChar('|')) )
								break;
							++tblBot;
						}
						if( tblBot > tblTop ) {
							bool allAligned = true;
							for( int ln = tblTop; ln <= tblBot; ++ln ) {
								if( ln == ln0 ) continue;
								const QString rowText = stripEol(m_doc.findBlockByNumber(ln).text());
								int prevP = -1;
								const int pIdx = findNthUnescapedPipe(rowText, ord, &prevP);
								if( pIdx < 0 || visualColOfText(rowText.left(pIdx), fm, tw) != colBefore ) {
									allAligned = false;
									break;
								}
								const bool rowIsSep = isGfmSepRow(rowText);
								if( rowIsSep ) {
									bool hasDash = false;
									for( int k = prevP + 1; k < pIdx; ++k ) {
										if( rowText[k] == QChar('-') ) {
											hasDash = true;
											break;
										}
									}
									if( !hasDash ) {
										allAligned = false;
										break;
									}
								}
								alignedRows.append({ ln, pIdx, prevP, rowIsSep });
							}
							if( allAligned && !alignedRows.isEmpty() ) {
								gfmEditLn = ln0;
								gfmPipeOrdinal = ord;
								gfmPipeColBefore = colBefore;
								gfmPipeCountBefore = countUnescapedPipes(lineText);
							} else {
								alignedRows.clear();
							}
						}
					}
				}
			}
		}
	}

	const bool useUndoBlock = (hasErase && hasInsert) || (keisenIdxBefore >= 0) || !alignedRows.isEmpty();
	if( useUndoBlock )
		m_doc.undoMgr().openBlock();
	if( hasErase )
		m_doc.erase(delStart, delEnd);
	if( hasInsert )
		m_doc.insert(delStart, insText);

	TextDocument::pos_t afterEditPos = delStart + static_cast<TextDocument::pos_t>(insText.size());
	if( keisenIdxBefore >= 0 ) {
		const int keisenIdxAfter = keisenIdxBefore + static_cast<int>(insText.size()) - static_cast<int>(delEnd - delStart);
		const TextDocument::pos_t lineStart = mgr.lineStartPos(keisenLn);
		const QString newLine = stripEol(m_doc.findBlockByNumber(keisenLn).text());
		const bool barrierIntact = (keisenIdxAfter >= 0 && keisenIdxAfter < newLine.size())
			&& (barrierIsPipe ? isUnescapedPipeIn(newLine, keisenIdxAfter) : (getKeisenBits(newLine[keisenIdxAfter]) != 0));
		if( barrierIntact ) {
			const int keisenColAfter = visualColOfText(newLine.left(keisenIdxAfter), fm, tw);
			int diffCols = keisenColAfter - keisenColBefore;
			const TextDocument::pos_t keisenPos = lineStart + keisenIdxAfter;
			if( diffCols > 0 ) {
				//	右へずれた分、罫線直前の空白（半角/全角）を削って位置を戻す
				TextDocument::pos_t scanPos = keisenPos;
				bool splitFullSpace = false;
				while( diffCols > 0 && scanPos > afterEditPos ) {
					const QChar prevCh = m_doc.characterAt(scanPos - 1);
					if( prevCh == QChar(' ') ) {
						--scanPos;
						--diffCols;
					} else if( prevCh == QChar(0x3000) ) {
						if( diffCols >= 2 ) {
							--scanPos;
							diffCols -= 2;
						} else {
							--scanPos;
							splitFullSpace = true;
							diffCols = 0;
						}
					} else {
						break;
					}
				}
				if( scanPos < keisenPos ) {
					m_doc.erase(scanPos, keisenPos);
					if( splitFullSpace )
						m_doc.insert(scanPos, QStringLiteral(" "));
				}
			} else if( diffCols < 0 ) {
				//	左へずれた分、罫線直前に半角空白を挿入して位置を戻す
				m_doc.insert(keisenPos, QString(-diffCols, QChar(' ')));
			}
		}
	}

	//	GFM 表の他行 '|' 位置追従（編集行の '|' が実際に左右に動いた場合のみ）
	if( !alignedRows.isEmpty() && gfmEditLn >= 0 ) {
		const QString curRowAfter = stripEol(m_doc.findBlockByNumber(gfmEditLn).text());
		const int pipeIdxAfter = (countUnescapedPipes(curRowAfter) == gfmPipeCountBefore)
			? findNthUnescapedPipe(curRowAfter, gfmPipeOrdinal)
			: -1;
		if( pipeIdxAfter >= 0 ) {
			const int actualShift = visualColOfText(curRowAfter.left(pipeIdxAfter), fm, tw) - gfmPipeColBefore;
			if( actualShift > 0 ) {
				for( int ri = static_cast<int>(alignedRows.size()) - 1; ri >= 0; --ri ) {
					const AlignedRowInfo &r = alignedRows[ri];
					const TextDocument::pos_t rowStart = mgr.lineStartPos(r.ln);
					if( r.isSep ) {
						const QString rowText = stripEol(m_doc.findBlockByNumber(r.ln).text());
						int insIdx = r.pipeIdx;
						while( insIdx > r.prevPipeIdx + 1 && rowText[insIdx - 1] == QChar(' ') )
							--insIdx;
						if( insIdx > r.prevPipeIdx + 1 && rowText[insIdx - 1] == QChar(':') )
							--insIdx;
						m_doc.insert(rowStart + insIdx, QString(actualShift, QChar('-')));
					} else {
						m_doc.insert(rowStart + r.pipeIdx, QString(actualShift, QChar(' ')));
					}
					if( r.ln < gfmEditLn )
						afterEditPos += actualShift;
				}
			} else if( actualShift < 0 ) {
				//	案A：全行が同じ幅だけ詰められる場合のみ他行も左に追従
				struct ShrinkPlan {
					int delFrom = 0;
					int delTo = 0;
					bool insertSpace = false;
				};
				const int need = -actualShift;
				QVector<ShrinkPlan> plans(alignedRows.size());
				bool canShrinkAll = true;
				for( int ri = 0; ri < alignedRows.size(); ++ri ) {
					const AlignedRowInfo &r = alignedRows[ri];
					const QString rowText = stripEol(m_doc.findBlockByNumber(r.ln).text());
					if( r.isSep ) {
						int dashEnd = r.pipeIdx;
						while( dashEnd > r.prevPipeIdx + 1 && rowText[dashEnd - 1] == QChar(' ') )
							--dashEnd;
						if( dashEnd > r.prevPipeIdx + 1 && rowText[dashEnd - 1] == QChar(':') )
							--dashEnd;
						int dashStart = dashEnd;
						while( dashStart > r.prevPipeIdx + 1 && rowText[dashStart - 1] == QChar('-') )
							--dashStart;
						if( (dashEnd - dashStart) - 1 < need ) {
							canShrinkAll = false;
							break;
						}
						plans[ri] = { dashEnd - need, dashEnd, false };
					} else {
						int scanIdx = r.pipeIdx;
						int rem = need;
						bool splitFull = false;
						while( rem > 0 && scanIdx > r.prevPipeIdx + 1 ) {
							const QChar ch = rowText[scanIdx - 1];
							if( ch == QChar(' ') ) {
								--scanIdx;
								--rem;
							} else if( ch == QChar(0x3000) ) {
								if( rem >= 2 ) {
									--scanIdx;
									rem -= 2;
								} else {
									--scanIdx;
									splitFull = true;
									rem = 0;
								}
							} else {
								break;
							}
						}
						if( rem != 0 ) {
							canShrinkAll = false;
							break;
						}
						plans[ri] = { scanIdx, r.pipeIdx, splitFull };
					}
				}
				if( canShrinkAll ) {
					for( int ri = static_cast<int>(alignedRows.size()) - 1; ri >= 0; --ri ) {
						const AlignedRowInfo &r = alignedRows[ri];
						const ShrinkPlan &pl = plans[ri];
						const TextDocument::pos_t rowStart = mgr.lineStartPos(r.ln);
						m_doc.erase(rowStart + pl.delFrom, rowStart + pl.delTo);
						if( pl.insertSpace )
							m_doc.insert(rowStart + pl.delFrom, QStringLiteral(" "));
						if( r.ln < gfmEditLn ) {
							const int deltaChars = (pl.insertSpace ? 1 : 0) - (pl.delTo - pl.delFrom);
							afterEditPos += deltaChars;
						}
					}
				}
			}
		}
	}

	if( useUndoBlock )
		m_doc.undoMgr().closeBlock();
	m_cursor.setPosition(afterEditPos);
}

void TextEdit::keyPressEvent(QKeyEvent *event)
{
	if( m_keisenMode && !(m_vi.isEnabled() && m_vi.mode() == ViMode::Keisen)
		&& (event->modifiers() & Qt::ControlModifier) != 0 ) {
		const bool erase = (event->modifiers() & Qt::ShiftModifier) != 0;
		switch( event->key() ) {
		case Qt::Key_Right: doKeisenRight(erase, m_thickKeisen); event->accept(); return;
		case Qt::Key_Left:  doKeisenLeft(erase, m_thickKeisen);  event->accept(); return;
		case Qt::Key_Up:    doKeisenUp(erase, m_thickKeisen);    event->accept(); return;
		case Qt::Key_Down:  doKeisenDown(erase, m_thickKeisen);  event->accept(); return;
		default: break;
		}
	}
	if( event->key() == Qt::Key_Escape
		|| (m_vi.isEnabled() && (event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_BracketLeft) ) {
		closeSvgCompleter();
		forceImeOff(this);
	} else if( m_vi.isEnabled() && m_vi.mode() != ViMode::Insert ) {
		const int k = event->key();
		if( k == Qt::Key_Zenkaku_Hankaku || k == Qt::Key_Kanji
			|| k == Qt::Key_Hiragana || k == Qt::Key_Katakana
			|| k == Qt::Key_Hiragana_Katakana || k == Qt::Key_Henkan
			|| k == Qt::Key_Eisu_toggle ) {
			QTimer::singleShot(0, this, [this]() { syncImeToViMode(); });
		}
	}
	if( m_vi.handleKeyPress(this, event) ) {
		event->accept();
		return;
	}
	const bool shift = (event->modifiers() & Qt::ShiftModifier) != 0;
	const bool ctrl = (event->modifiers() & Qt::ControlModifier) != 0;
	const bool alt = (event->modifiers() & Qt::AltModifier) != 0;
	const TextCursor::MoveMode mode = shift ? TextCursor::KeepAnchor : TextCursor::MoveAnchor;
	bool handled = true;
	bool textChanged = false;
	switch( event->key() ) {
	case Qt::Key_Left:	m_cursor.movePosition(ctrl ? TextCursor::PreviousWord : TextCursor::Left, mode); break;
	case Qt::Key_Right:	m_cursor.movePosition(ctrl ? TextCursor::NextWord : TextCursor::Right, mode); break;
	case Qt::Key_Up:	m_cursor.movePosition(TextCursor::Up, mode); break;
	case Qt::Key_Down:	m_cursor.movePosition(TextCursor::Down, mode); break;
	case Qt::Key_Home:
		m_cursor.movePosition(ctrl ? TextCursor::Start : TextCursor::StartOfLine, mode);
		break;
	case Qt::Key_End:
		m_cursor.movePosition(ctrl ? TextCursor::End : TextCursor::EndOfLine, mode);
		break;
	case Qt::Key_PageUp:
	case Qt::Key_PageDown: {
		const ViewLineMgr &mgr = m_doc.lineMgr();
		if( mgr.viewLineCount() <= 0 ) break;
		const int step = (event->key() == Qt::Key_PageDown ? pageLines() : -pageLines());
		if( QScrollBar *vbar = verticalScrollBar() )
			vbar->setValue(qBound(vbar->minimum(), vbar->value() + step, vbar->maximum()));
		const int cv = mgr.viewLineAtPos(m_cursor.position());
		const int curDispRow = displayRowForViewLine(cv);
		const int maxDispRow = qMax(0, totalDisplayRows() - 1);
		const int targetDispRow = qBound(0, curDispRow + step, maxDispRow);
		const int target = qBound(0, viewLineForDisplayRow(targetDispRow), mgr.viewLineCount() - 1);
		//	表示カラムを保って目標表示行へ
		TextDocument::pos_t s = mgr.viewLineStartPos(cv);
		int col = 0;
		for( TextDocument::pos_t i = s; i < m_cursor.position(); ++i )
			col += mgr.charWidth(m_doc.characterAt(i), col);
		TextDocument::pos_t ts = mgr.viewLineStartPos(target);
		TextDocument::pos_t tlen = mgr.viewLineLength(target);
		int acc = 0;
		TextDocument::pos_t ti = 0;
		while( ti < tlen && acc < col ) {
			acc += mgr.charWidth(m_doc.characterAt(ts + ti), acc);
			++ti;
		}
		m_cursor.setPosition(ts + ti, mode);
		break;
	}
	case Qt::Key_Backspace:
		if( m_cursor.hasSelection() ) {
			if( m_cursor.isBoxSelection() ) {
				if( ctrl )
					m_cursor.removeSelectedText();
				else
					m_cursor.replaceBoxSelectionWithSpaces();
			} else {
				replaceRangeKeepingKeisen(m_cursor.selectionStart(), m_cursor.selectionEnd(), QString());
			}
			textChanged = true;
		} else if( m_cursor.position() > 0 ) {
			const TextDocument::pos_t pos = m_cursor.position();
			TextDocument::pos_t delStart = pos - 1;
			if( ctrl && !alt ) {
				if( m_doc.characterAt(pos - 1) != QChar('\n') ) {
					TextDocument::pos_t ws = 0, we = 0;
					wordBoundsAt(pos - 1, ws, we);
					if( ws < pos )
						delStart = ws;
				}
			} else if( m_doc.characterAt(delStart).isLowSurrogate() && delStart > 0 && m_doc.characterAt(delStart - 1).isHighSurrogate() ) {
				--delStart;
			}
			replaceRangeKeepingKeisen(delStart, pos, QString());
			textChanged = true;
		}
		break;
	case Qt::Key_Delete:
		if( ctrl && !alt && !m_cursor.hasSelection() ) {
			const ViewLineMgr &mgr = m_doc.lineMgr();
			const TextDocument::pos_t pos = m_cursor.position();
			const int ln = mgr.lineAtPos(pos);
			const TextDocument::pos_t lineEnd = mgr.lineEndPos(ln);
			TextDocument::pos_t p = pos;
			while( p < lineEnd && m_doc.characterAt(p) == QChar(' ') )
				++p;
			const bool hitKeisenOrTablePipe = (p < lineEnd)
				&& (getKeisenBits(m_doc.characterAt(p)) != 0
					|| (m_markdownHighlight && mgr.lineType(ln) == LineMgr::LT_TABLE && m_doc.characterAt(p) == QChar('|')));
			if( p > pos && hitKeisenOrTablePipe ) {
				replaceRangeKeepingKeisen(pos, p, QString());
				textChanged = true;
				break;
			}
		}
		if( m_cursor.hasSelection() ) {
			if( m_cursor.isBoxSelection() ) {
				if( ctrl )
					m_cursor.removeSelectedText();
				else
					m_cursor.replaceBoxSelectionWithSpaces();
			} else {
				replaceRangeKeepingKeisen(m_cursor.selectionStart(), m_cursor.selectionEnd(), QString());
			}
			textChanged = true;
		} else if( m_cursor.position() < m_doc.characterCount() ) {
			const TextDocument::pos_t pos = m_cursor.position();
			TextDocument::pos_t delEnd = pos + 1;
			if( ctrl && !alt ) {
				if( m_doc.characterAt(pos) != QChar('\n') ) {
					TextDocument::pos_t ws = 0, we = 0;
					wordBoundsAt(pos, ws, we);
					if( we > pos )
						delEnd = we;
				}
			} else if( m_doc.characterAt(pos).isHighSurrogate() && delEnd < m_doc.characterCount() && m_doc.characterAt(delEnd).isLowSurrogate() ) {
				++delEnd;
			}
			replaceRangeKeepingKeisen(pos, delEnd, QString());
			textChanged = true;
		}
		break;
	case Qt::Key_Return:
	case Qt::Key_Enter:
		handleReturnKey();
		textChanged = true;
		afterChange(true);
		if( m_autoSvgCompleter )
			checkSvgCompleter(false);
		return;
	case Qt::Key_Tab:		textChanged = indentSelection(shift); break;
	case Qt::Key_Backtab:	textChanged = indentSelection(true); break;
	case Qt::Key_Z:	if( ctrl ) { if( shift ) redo(); else undo(); event->accept(); return; } else handled = false; break;
	case Qt::Key_Y:	if( ctrl ) { redo(); event->accept(); return; } else handled = false; break;
	case Qt::Key_A:
		if( ctrl ) {
			m_cursor.setPosition(0);
			m_cursor.setPosition(m_doc.characterCount(), TextCursor::KeepAnchor);
		} else handled = false;
		break;
	case Qt::Key_C:
		if( ctrl && m_cursor.hasSelection() )
			setClipboardWithBoxFlag(m_cursor.selectedText(), m_cursor.isBoxSelection());
		else handled = false;
		break;
	case Qt::Key_X:
		if( ctrl && m_cursor.hasSelection() ) {
			const bool isBox = m_cursor.isBoxSelection();
			setClipboardWithBoxFlag(m_cursor.selectedText(), isBox);
			if( isBox )
				m_cursor.replaceBoxSelectionWithSpaces();
			else
				replaceRangeKeepingKeisen(m_cursor.selectionStart(), m_cursor.selectionEnd(), QString());
			textChanged = true;
		} else handled = false;
		break;
	case Qt::Key_V:
		if( ctrl ) {
			paste();
			event->accept();
			return;
		} else handled = false;
		break;
	case Qt::Key_Escape:
		m_cursor.clearSelection();
		break;
	default:
		if( !ctrl && !alt && !event->text().isEmpty() && event->text()[0] >= QChar(0x20) && event->text()[0] != QChar(0x7f) ) {
			if( m_cursor.isBoxSelection() )
				m_cursor.removeSelectedText();
			const TextDocument::pos_t s = m_cursor.hasSelection() ? m_cursor.selectionStart() : m_cursor.position();
			const TextDocument::pos_t e = m_cursor.hasSelection() ? m_cursor.selectionEnd() : m_cursor.position();
			replaceRangeKeepingKeisen(s, e, event->text());
			textChanged = true;
		} else
			handled = false;
		break;
	}
	if( handled )
		afterChange(textChanged);
	else if( !ctrl && !alt && !event->text().isEmpty() && event->text()[0] >= QChar(0x20) && event->text()[0] != QChar(0x7f) ) {
		//	専用 case が Ctrl なしで拾った文字キー（A/C/V/X/Y/Z 等）はテキストとして挿入する
		if( m_cursor.isBoxSelection() )
			m_cursor.removeSelectedText();
		const TextDocument::pos_t s = m_cursor.hasSelection() ? m_cursor.selectionStart() : m_cursor.position();
		const TextDocument::pos_t e = m_cursor.hasSelection() ? m_cursor.selectionEnd() : m_cursor.position();
		replaceRangeKeepingKeisen(s, e, event->text());
		afterChange(true);
	} else
		QAbstractScrollArea::keyPressEvent(event);
}

void TextEdit::wordBoundsAt(TextDocument::pos_t pos, TextDocument::pos_t &outStart, TextDocument::pos_t &outEnd) const
{
	const TextDocument::pos_t total = m_doc.characterCount();
	if( total == 0 ) {
		outStart = outEnd = 0;
		return;
	}
	if( pos < 0 ) pos = 0;
	if( pos >= total ) pos = total - 1;
	if( m_doc.characterAt(pos) == QChar('\n') ) {
		if( pos > 0 && m_doc.characterAt(pos - 1) != QChar('\n') ) {
			--pos;
		} else {
			outStart = outEnd = pos;
			return;
		}
	}
	WordCharClass cls = wordCharClass(m_doc.characterAt(pos));
	if( m_doc.characterAt(pos).unicode() == 0x30FC && pos > 0 ) {
		const WordCharClass prevCls = wordCharClass(m_doc.characterAt(pos - 1));
		if( prevCls == WCC_HIRAGANA || prevCls == WCC_KATAKANA )
			cls = prevCls;
	}
	auto matchesClass = [cls](QChar ch) -> bool {
		if( ch.unicode() == 0x30FC && (cls == WCC_HIRAGANA || cls == WCC_KATAKANA) )
			return true;
		return wordCharClass(ch) == cls;
	};
	TextDocument::pos_t s = pos;
	while( s > 0 && matchesClass(m_doc.characterAt(s - 1)) )
		--s;
	TextDocument::pos_t e = pos + 1;
	while( e < total && matchesClass(m_doc.characterAt(e)) )
		++e;
	outStart = s;
	outEnd = e;
}

bool TextEdit::isPointInSelection(const QPoint &pt) const
{
	if( !m_cursor.hasSelection() )
		return false;
	if( m_cursor.isBoxSelection() ) {
		const ViewLineMgr &mgr = m_doc.lineMgr();
		if( mgr.viewLineCount() <= 0 ) return false;
		int topVL = 0, botVL = 0, x1 = 0, x2 = 0;
		if( m_cursor.hasVirtualBoxBounds() ) {
			int leftCol = 0, rightCol = 0;
			m_cursor.boxSelectionViewBounds(topVL, botVL, leftCol, rightCol);
			const int halfW = qMax(1, fontMetrics().horizontalAdvance(QChar(' ')));
			x1 = LEFT_MARGIN + leftCol * halfW;
			x2 = LEFT_MARGIN + rightCol * halfW;
		} else {
			const int vlA = mgr.viewLineAtPos(m_cursor.anchor());
			const int vlP = mgr.viewLineAtPos(m_cursor.position());
			topVL = qMin(vlA, vlP);
			botVL = qMax(vlA, vlP);
			const int xA = xOfPosInViewLine(vlA, m_cursor.anchor());
			const int xP = xOfPosInViewLine(vlP, m_cursor.position());
			x1 = qMin(xA, xP);
			x2 = qMax(xA, xP);
		}
		if( x2 <= x1 ) return false;
		const int lh = qMax(1, lineHeight());
		const int dispRow = verticalScrollBar()->value() + pt.y() / lh;
		const int vl = m_cursor.hasVirtualBoxBounds() && !(m_diffMode && !m_diffRows.isEmpty())
			? dispRow
			: viewLineForDisplayRow(dispRow);
		return vl >= topVL && vl <= botVL && pt.x() >= x1 && pt.x() <= x2;
	}
	const TextDocument::pos_t pos = posFromPoint(pt);
	return pos >= m_cursor.selectionStart() && pos < m_cursor.selectionEnd();
}

void TextEdit::mousePressEvent(QMouseEvent *event)
{
	if( event->button() == Qt::LeftButton ) {
		m_preedit.clear();
		m_preeditCursor = 0;
		const bool keep = (event->modifiers() & Qt::ShiftModifier) != 0;
		const bool boxSel = (event->modifiers() & Qt::ControlModifier) != 0;
		if( !keep && isPointInSelection(event->pos()) ) {
			m_dragPending = true;
			m_dragStartPos = event->pos();
			m_dragClickDocPos = posFromPoint(event->pos());
			m_dragging = false;
			m_wordDragging = false;
			setFocus();
			return;
		}
		if( m_vi.isEnabled() && (m_vi.mode() == ViMode::Visual || m_vi.mode() == ViMode::VisualLine || m_vi.mode() == ViMode::VisualBlock) )
			m_vi.setMode(ViMode::Normal, this);
		m_dragPending = false;
		m_dragging = true;
		m_wordDragging = false;
		TextDocument::pos_t clickPos = posFromPoint(event->pos());
		if( !keep && !boxSel && m_vi.isEnabled() && m_vi.mode() == ViMode::Normal ) {
			const ViewLineMgr &mgr = m_doc.lineMgr();
			const int ln = mgr.lineAtPos(clickPos);
			const TextDocument::pos_t ls = mgr.lineStartPos(ln);
			const TextDocument::pos_t le = mgr.lineEndPos(ln);
			if( clickPos > ls && clickPos >= le ) {
				clickPos = le - 1;
				if( clickPos > ls && m_doc.characterAt(clickPos).isLowSurrogate() && m_doc.characterAt(clickPos - 1).isHighSurrogate() )
					--clickPos;
			}
		}
		m_cursor.setPosition(clickPos, keep ? TextCursor::KeepAnchor : TextCursor::MoveAnchor);
		if( boxSel )
			m_cursor.setBoxSelection(true);
		if( m_blinkTimer ) {
			m_caretVisible = true;
			m_blinkTimer->start();
		}
		viewport()->update();
		if( m_onCursorChanged )
			m_onCursorChanged();
	} else {
		QAbstractScrollArea::mousePressEvent(event);
	}
}

void TextEdit::mouseDoubleClickEvent(QMouseEvent *event)
{
	if( event->button() == Qt::LeftButton ) {
		if( m_vi.isEnabled() && (m_vi.mode() == ViMode::Visual || m_vi.mode() == ViMode::VisualLine || m_vi.mode() == ViMode::VisualBlock) )
			m_vi.setMode(ViMode::Normal, this);
		m_dragPending = false;
		wordBoundsAt(posFromPoint(event->pos()), m_wordAnchorStart, m_wordAnchorEnd);
		m_cursor.setPosition(m_wordAnchorStart);
		m_cursor.setPosition(m_wordAnchorEnd, TextCursor::KeepAnchor);
		m_wordDragging = true;
		m_dragging = false;
		viewport()->update();
		if( m_onCursorChanged )
			m_onCursorChanged();
	} else {
		QAbstractScrollArea::mouseDoubleClickEvent(event);
	}
}

void TextEdit::mouseMoveEvent(QMouseEvent *event)
{
	if( m_dragPending ) {
		if( (event->pos() - m_dragStartPos).manhattanLength() >= QApplication::startDragDistance() ) {
			m_dragPending = false;
			const bool isBox = m_cursor.isBoxSelection();
			const TextDocument::pos_t selS = m_cursor.selectionStart();
			const TextDocument::pos_t selE = m_cursor.selectionEnd();
			const QString draggedText = m_cursor.selectedText();
			if( !draggedText.isEmpty() ) {
				QPointer<TextEdit> guard(this);
				auto *drag = new QDrag(this);
				auto *mime = new QMimeData();
				mime->setText(draggedText);
				if( isBox ) {
					mime->setData(QString::fromLatin1(TextCursor::kBoxMimeType), QByteArrayLiteral("1"));
					int topVL = 0, botVL = 0, leftCol = 0, rightCol = 0;
					if( m_cursor.boxSelectionViewBounds(topVL, botVL, leftCol, rightCol) ) {
						const ViewLineMgr &mgr = m_doc.lineMgr();
						const int srcTopLn = mgr.viewLineToLine(topVL);
						int grabLn = srcTopLn, grabCol = leftCol;
						virtualLineColFromPoint(m_dragStartPos, grabLn, grabCol);
						m_dragBoxGrabRowOff = qMax(0, grabLn - srcTopLn);
						m_dragBoxGrabColOff = qMax(0, grabCol - leftCol);
						m_dropBoxRows = botVL - topVL + 1;
						const int xA = xOfPosInViewLine(mgr.viewLineAtPos(m_cursor.anchor()), m_cursor.anchor());
						const int xP = xOfPosInViewLine(mgr.viewLineAtPos(m_cursor.position()), m_cursor.position());
						m_dropBoxPixelW = qMax(fontMetrics().horizontalAdvance(QChar(' ')), qAbs(xP - xA));
					}
				}
				drag->setMimeData(mime);
				m_dragOriginSelf = true;
				m_dragHandledInSelf = false;
				m_dragSrcBox = isBox;
				m_dragSrcStart = selS;
				m_dragSrcEnd = selE;
				const Qt::DropAction action = drag->exec(Qt::CopyAction | Qt::MoveAction, Qt::MoveAction);
				if( !guard )
					return;
				const bool handledInSelf = m_dragHandledInSelf;
				m_dragOriginSelf = false;
				m_dragHandledInSelf = false;
				m_dragSrcBox = false;
				m_dropIndicatorVisible = false;
				m_dropBoxActive = false;
				if( action == Qt::MoveAction && !handledInSelf ) {
					if( isBox && m_cursor.isBoxSelection() ) {
						const int savedBlockLevel = m_doc.undoMgr().m_blockLevel;
						if( savedBlockLevel > 0 )
							m_doc.undoMgr().closeAllBlock();
						m_doc.undoMgr().prohibitMergeUndo();
						m_cursor.replaceBoxSelectionWithSpaces();
						for( int bi = 0; bi < savedBlockLevel; ++bi )
							m_doc.undoMgr().openBlock();
						afterChange(true);
					} else {
						const TextDocument::pos_t maxPos = m_doc.characterCount();
						const TextDocument::pos_t delS = qBound(static_cast<TextDocument::pos_t>(0), selS, maxPos);
						const TextDocument::pos_t delE = qBound(delS, selE, maxPos);
						if( delE > delS ) {
							const int savedBlockLevel = m_doc.undoMgr().m_blockLevel;
							if( savedBlockLevel > 0 )
								m_doc.undoMgr().closeAllBlock();
							m_doc.undoMgr().prohibitMergeUndo();
							m_doc.undoMgr().openBlock();
							m_doc.erase(delS, delE);
							m_doc.undoMgr().closeBlock();
							m_doc.undoMgr().prohibitMergeUndo();
							for( int bi = 0; bi < savedBlockLevel; ++bi )
								m_doc.undoMgr().openBlock();
							m_cursor.setPosition(delS);
							afterChange(true);
						}
					}
				}
				viewport()->setCursor(Qt::IBeamCursor);
				viewport()->update();
			}
		}
		return;
	}
	if( m_wordDragging ) {
		TextDocument::pos_t s = 0, e = 0;
		wordBoundsAt(posFromPoint(event->pos()), s, e);
		if( s < m_wordAnchorStart ) {
			m_cursor.setPosition(m_wordAnchorEnd);
			m_cursor.setPosition(s, TextCursor::KeepAnchor);
		} else {
			m_cursor.setPosition(m_wordAnchorStart);
			m_cursor.setPosition(e, TextCursor::KeepAnchor);
		}
		ensureCursorVisible();
		viewport()->update();
		if( m_onCursorChanged )
			m_onCursorChanged();
	} else if( m_dragging ) {
		m_cursor.setPosition(posFromPoint(event->pos()), TextCursor::KeepAnchor);
		ensureCursorVisible();
		viewport()->update();
		if( m_onCursorChanged )
			m_onCursorChanged();
	} else {
		viewport()->setCursor(isPointInSelection(event->pos()) ? Qt::ArrowCursor : Qt::IBeamCursor);
		QAbstractScrollArea::mouseMoveEvent(event);
	}
}

void TextEdit::mouseReleaseEvent(QMouseEvent *event)
{
	if( event->button() == Qt::LeftButton ) {
		if( m_dragPending ) {
			m_dragPending = false;
			if( m_vi.isEnabled() && (m_vi.mode() == ViMode::Visual || m_vi.mode() == ViMode::VisualLine || m_vi.mode() == ViMode::VisualBlock) )
				m_vi.setMode(ViMode::Normal, this);
			TextDocument::pos_t clickPos = m_dragClickDocPos;
			if( m_vi.isEnabled() && m_vi.mode() == ViMode::Normal ) {
				const ViewLineMgr &mgr = m_doc.lineMgr();
				const int ln = mgr.lineAtPos(clickPos);
				const TextDocument::pos_t ls = mgr.lineStartPos(ln);
				const TextDocument::pos_t le = mgr.lineEndPos(ln);
				if( clickPos > ls && clickPos >= le ) {
					clickPos = le - 1;
					if( clickPos > ls && m_doc.characterAt(clickPos).isLowSurrogate() && m_doc.characterAt(clickPos - 1).isHighSurrogate() )
						--clickPos;
				}
			}
			m_cursor.setPosition(clickPos, TextCursor::MoveAnchor);
			if( m_blinkTimer ) {
				m_caretVisible = true;
				m_blinkTimer->start();
			}
			viewport()->setCursor(Qt::IBeamCursor);
			viewport()->update();
			if( m_onCursorChanged )
				m_onCursorChanged();
			return;
		}
		m_dragging = false;
		m_wordDragging = false;
	}
	QAbstractScrollArea::mouseReleaseEvent(event);
}

static bool hasLocalFileUrls(const QMimeData *md)
{
	if( !md || !md->hasUrls() )
		return false;
	for( const QUrl &u : md->urls() ) {
		if( u.isLocalFile() )
			return true;
	}
	return false;
}

void TextEdit::dragEnterEvent(QDragEnterEvent *event)
{
	if( hasOnlyLocalImageUrls(event->mimeData()) ) {
		event->setDropAction(Qt::CopyAction);
		event->accept();
		m_dropIndicatorVisible = true;
		m_dropBoxActive = false;
		m_dropIndicatorPos = posFromPoint(event->position().toPoint());
		viewport()->update();
		return;
	}
	if( hasLocalFileUrls(event->mimeData()) ) {
		event->ignore();
		return;
	}
	if( event->mimeData() && event->mimeData()->hasText() ) {
		const bool wantCopy = (event->modifiers() & Qt::ControlModifier) != 0
			|| (event->possibleActions() & Qt::MoveAction) == 0;
		event->setDropAction(wantCopy ? Qt::CopyAction : Qt::MoveAction);
		event->accept();
		m_dropIndicatorVisible = true;
		const QPoint pt = event->position().toPoint();
		if( event->mimeData()->hasFormat(QString::fromLatin1(TextCursor::kBoxMimeType)) ) {
			m_dropBoxActive = true;
			int hoverLn = 0, hoverCol = 0;
			virtualLineColFromPoint(pt, hoverLn, hoverCol);
			if( m_dragOriginSelf && m_dragSrcBox ) {
				m_dropBoxLine = qMax(0, hoverLn - m_dragBoxGrabRowOff);
				m_dropBoxCol = qMax(0, hoverCol - m_dragBoxGrabColOff);
			} else {
				QString t = event->mimeData()->text();
				t.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
				t.replace(QChar('\r'), QChar('\n'));
				const QStringList rows = t.split(QChar('\n'));
				m_dropBoxRows = qMax(1, static_cast<int>(rows.size()));
				int maxW = 1;
				for( const QString &r : rows ) {
					int w = 0;
					for( const QChar &ch : r )
						w += m_doc.lineMgr().charWidth(ch, w);
					if( w > maxW ) maxW = w;
				}
				m_dropBoxPixelW = maxW * qMax(1, fontMetrics().horizontalAdvance(QChar(' ')));
				m_dropBoxLine = hoverLn;
				m_dropBoxCol = hoverCol;
			}
		} else {
			m_dropBoxActive = false;
			m_dropIndicatorPos = posFromPoint(pt);
		}
		viewport()->update();
	} else {
		event->ignore();
	}
}

void TextEdit::dragMoveEvent(QDragMoveEvent *event)
{
	if( hasOnlyLocalImageUrls(event->mimeData()) ) {
		const QPoint pt = event->position().toPoint();
		const int margin = qMax(12, lineHeight());
		if( QScrollBar *vbar = verticalScrollBar() ) {
			if( pt.y() < margin && vbar->value() > vbar->minimum() )
				vbar->setValue(vbar->value() - 1);
			else if( pt.y() > viewport()->height() - margin && vbar->value() < vbar->maximum() )
				vbar->setValue(vbar->value() + 1);
		}
		m_dropIndicatorVisible = true;
		m_dropBoxActive = false;
		m_dropIndicatorPos = posFromPoint(pt);
		event->setDropAction(Qt::CopyAction);
		event->accept();
		viewport()->update();
		return;
	}
	if( hasLocalFileUrls(event->mimeData()) ) {
		event->ignore();
		return;
	}
	if( event->mimeData() && event->mimeData()->hasText() ) {
		const QPoint pt = event->position().toPoint();
		const int margin = qMax(12, lineHeight());
		if( QScrollBar *vbar = verticalScrollBar() ) {
			if( pt.y() < margin && vbar->value() > vbar->minimum() )
				vbar->setValue(vbar->value() - 1);
			else if( pt.y() > viewport()->height() - margin && vbar->value() < vbar->maximum() )
				vbar->setValue(vbar->value() + 1);
		}
		m_dropIndicatorVisible = true;
		if( event->mimeData()->hasFormat(QString::fromLatin1(TextCursor::kBoxMimeType)) ) {
			m_dropBoxActive = true;
			int hoverLn = 0, hoverCol = 0;
			virtualLineColFromPoint(pt, hoverLn, hoverCol);
			if( m_dragOriginSelf && m_dragSrcBox ) {
				m_dropBoxLine = qMax(0, hoverLn - m_dragBoxGrabRowOff);
				m_dropBoxCol = qMax(0, hoverCol - m_dragBoxGrabColOff);
			} else {
				m_dropBoxLine = hoverLn;
				m_dropBoxCol = hoverCol;
			}
		} else {
			m_dropBoxActive = false;
			m_dropIndicatorPos = posFromPoint(pt);
		}
		const bool wantCopy = (event->modifiers() & Qt::ControlModifier) != 0
			|| (event->possibleActions() & Qt::MoveAction) == 0;
		event->setDropAction(wantCopy ? Qt::CopyAction : Qt::MoveAction);
		event->accept();
		viewport()->update();
	} else {
		event->ignore();
	}
}

void TextEdit::dragLeaveEvent(QDragLeaveEvent *event)
{
	m_dropIndicatorVisible = false;
	m_dropBoxActive = false;
	viewport()->update();
	event->accept();
}

void TextEdit::dropEvent(QDropEvent *event)
{
	m_dropIndicatorVisible = false;
	m_dropBoxActive = false;
	if( hasOnlyLocalImageUrls(event->mimeData()) ) {
		QString fences = buildBase64ImageFencesFromUrls(event->mimeData(), this);
		if( fences.isEmpty() ) {
			event->ignore();
			viewport()->update();
			return;
		}
		const TextDocument::pos_t dropPos = posFromPoint(event->position().toPoint());
		const ViewLineMgr &mgr = m_doc.lineMgr();
		m_hintEditedLine = mgr.lineAtPos(dropPos);
		if( dropPos > mgr.lineStartPos(mgr.lineAtPos(dropPos)) )
			fences.prepend(QChar('\n'));
		if( m_vi.isEnabled() && (m_vi.mode() == ViMode::Visual || m_vi.mode() == ViMode::VisualLine || m_vi.mode() == ViMode::VisualBlock) )
			m_vi.setMode(ViMode::Normal, this);
		const int savedBlockLevel = m_doc.undoMgr().m_blockLevel;
		if( savedBlockLevel > 0 )
			m_doc.undoMgr().closeAllBlock();
		m_doc.undoMgr().prohibitMergeUndo();
		m_doc.undoMgr().openBlock();
		m_doc.insert(dropPos, fences);
		m_doc.undoMgr().closeBlock();
		m_doc.undoMgr().prohibitMergeUndo();
		m_cursor.setPosition(dropPos + static_cast<TextDocument::pos_t>(fences.size()));
		for( int bi = 0; bi < savedBlockLevel; ++bi )
			m_doc.undoMgr().openBlock();
		event->setDropAction(Qt::CopyAction);
		event->accept();
		setFocus();
		afterChange(true);
		return;
	}
	if( hasLocalFileUrls(event->mimeData()) || !event->mimeData() || !event->mimeData()->hasText() ) {
		event->ignore();
		viewport()->update();
		return;
	}
	QString text = event->mimeData()->text();
	text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	text.replace(QChar('\r'), QChar('\n'));
	if( text.isEmpty() ) {
		event->ignore();
		viewport()->update();
		return;
	}

	const QPoint dropPt = event->position().toPoint();
	const TextDocument::pos_t dropPos = posFromPoint(dropPt);
	const bool isCopy = (event->modifiers() & Qt::ControlModifier) != 0
		|| (event->possibleActions() & Qt::MoveAction) == 0;
	const bool isBoxDrop = event->mimeData()->hasFormat(QString::fromLatin1(TextCursor::kBoxMimeType));

	if( isBoxDrop ) {
		int hoverLn = 0, hoverCol = 0;
		virtualLineColFromPoint(dropPt, hoverLn, hoverCol);
		const int targetLn = (m_dragOriginSelf && m_dragSrcBox) ? qMax(0, hoverLn - m_dragBoxGrabRowOff) : hoverLn;
		const int targetCol = (m_dragOriginSelf && m_dragSrcBox) ? qMax(0, hoverCol - m_dragBoxGrabColOff) : hoverCol;
		if( m_dragOriginSelf && m_dragSrcBox && !isCopy && m_cursor.isBoxSelection() ) {
			int topVL = 0, botVL = 0, leftCol = 0, rightCol = 0;
			if( m_cursor.boxSelectionViewBounds(topVL, botVL, leftCol, rightCol) ) {
				const int srcTopLn = m_doc.lineMgr().viewLineToLine(topVL);
				if( targetLn == srcTopLn && targetCol == leftCol ) {
					m_dragHandledInSelf = true;
					event->setDropAction(Qt::IgnoreAction);
					event->ignore();
					viewport()->update();
					return;
				}
			}
		}

		if( m_vi.isEnabled() && (m_vi.mode() == ViMode::Visual || m_vi.mode() == ViMode::VisualLine || m_vi.mode() == ViMode::VisualBlock) )
			m_vi.setMode(ViMode::Normal, this);

		const int savedBlockLevel = m_doc.undoMgr().m_blockLevel;
		if( savedBlockLevel > 0 )
			m_doc.undoMgr().closeAllBlock();
		m_doc.undoMgr().prohibitMergeUndo();
		m_doc.undoMgr().openBlock();

		if( m_dragOriginSelf ) {
			m_dragHandledInSelf = true;
			if( m_dragSrcBox && !isCopy && m_cursor.isBoxSelection() )
				m_cursor.replaceBoxSelectionWithSpaces();
		}

		m_cursor.pasteBoxOverwriteAt(targetLn, targetCol, text, true);

		m_doc.undoMgr().closeBlock();
		m_doc.undoMgr().prohibitMergeUndo();
		for( int bi = 0; bi < savedBlockLevel; ++bi )
			m_doc.undoMgr().openBlock();

		event->setDropAction(isCopy ? Qt::CopyAction : Qt::MoveAction);
		event->accept();
		setFocus();
		afterChange(true);
		return;
	}

	if( m_dragOriginSelf && !isCopy && dropPos >= m_dragSrcStart && dropPos <= m_dragSrcEnd ) {
		m_dragHandledInSelf = true;
		event->setDropAction(Qt::IgnoreAction);
		event->ignore();
		viewport()->update();
		return;
	}

	//	vi Visual 選択から D&D した場合は Normal へ戻す（ドロップ後に u で Undo できるように）
	if( m_vi.isEnabled() && (m_vi.mode() == ViMode::Visual || m_vi.mode() == ViMode::VisualLine || m_vi.mode() == ViMode::VisualBlock) )
		m_vi.setMode(ViMode::Normal, this);

	//	vi Insert モード等で外側 Undo ブロックが開いている場合は一旦閉じて、
	//	移動・コピーをそれぞれ独立した 1 Undo 単位として積む
	const int savedBlockLevel = m_doc.undoMgr().m_blockLevel;
	if( savedBlockLevel > 0 )
		m_doc.undoMgr().closeAllBlock();
	m_doc.undoMgr().prohibitMergeUndo();

	if( m_dragOriginSelf ) {
		m_dragHandledInSelf = true;
		const TextDocument::pos_t maxPos = m_doc.characterCount();
		const TextDocument::pos_t srcS = qBound(static_cast<TextDocument::pos_t>(0), m_dragSrcStart, maxPos);
		const TextDocument::pos_t srcE = qBound(srcS, m_dragSrcEnd, maxPos);
		m_hintEditedLine = m_doc.lineMgr().lineAtPos(isCopy ? dropPos : qMin(srcS, dropPos));
		if( !isCopy ) {
			const TextDocument::pos_t insPos = (dropPos > srcE) ? (dropPos - (srcE - srcS)) : dropPos;
			m_doc.undoMgr().openBlock();
			if( srcE > srcS )
				m_doc.erase(srcS, srcE);
			m_doc.insert(insPos, text);
			m_doc.undoMgr().closeBlock();
			m_doc.undoMgr().prohibitMergeUndo();
			m_cursor.setPosition(insPos);
			m_cursor.setPosition(insPos + static_cast<TextDocument::pos_t>(text.size()), TextCursor::KeepAnchor);
		} else {
			m_doc.undoMgr().openBlock();
			m_doc.insert(dropPos, text);
			m_doc.undoMgr().closeBlock();
			m_doc.undoMgr().prohibitMergeUndo();
			m_cursor.setPosition(dropPos);
			m_cursor.setPosition(dropPos + static_cast<TextDocument::pos_t>(text.size()), TextCursor::KeepAnchor);
		}
	} else {
		m_hintEditedLine = m_doc.lineMgr().lineAtPos(dropPos);
		m_doc.undoMgr().openBlock();
		m_doc.insert(dropPos, text);
		m_doc.undoMgr().closeBlock();
		m_doc.undoMgr().prohibitMergeUndo();
		m_cursor.setPosition(dropPos);
		m_cursor.setPosition(dropPos + static_cast<TextDocument::pos_t>(text.size()), TextCursor::KeepAnchor);
	}

	for( int bi = 0; bi < savedBlockLevel; ++bi )
		m_doc.undoMgr().openBlock();

	event->setDropAction(isCopy ? Qt::CopyAction : Qt::MoveAction);
	event->accept();
	setFocus();
	afterChange(true);
}

void TextEdit::contextMenuEvent(QContextMenuEvent *event)
{
	QPointer<TextEdit> self(this);
	QPointer<QMenu> menu(new QMenu(this));

	//	diff 表示中：差分単語の反映メニュー、および差分行（挿入・削除・更新）でのブロックコピーメニューを先頭に追加
	if( m_diffMode ) {
		const QPoint vpPos = viewport()->mapFromGlobal(event->globalPos());
		if( viewport()->rect().contains(vpPos) ) {
			bool addedDiffMenu = false;
			if( m_onReflectDiffWord ) {
				const ViewLineMgr &mgr = m_doc.lineMgr();
				const TextDocument::pos_t docPos = posFromPoint(vpPos);
				const int ln = mgr.lineAtPos(docPos);
				if( ln >= 0 && ln < m_diffLineInfos.size() && m_diffLineInfos[ln].flag == DIFF_MODIFIED ) {
					const int col = static_cast<int>(docPos - mgr.lineStartPos(ln));
					const auto &ranges = m_diffLineInfos[ln].ranges;
					for( int ri = 0; ri < ranges.size(); ++ri ) {
						const DiffWordRange &r = ranges[ri];
						if( r.peerLine >= 0 && col >= r.start && col <= r.start + r.length ) {
							auto ellipsize = [](QString s) -> QString {
								if( s.size() > 30 )
									s = s.left(30) + QStringLiteral("...");
								return s;
							};
							QString lineText = m_doc.findBlockByNumber(ln).text();
							if( lineText.endsWith(QChar('\n')) ) lineText.chop(1);
							if( lineText.endsWith(QChar('\r')) ) lineText.chop(1);
							const QString selfWord = ellipsize(lineText.mid(r.start, r.length));
							const QString peerWord = (r.peerLength > 0 && m_onGetPeerDiffWord)
								? ellipsize(m_onGetPeerDiffWord(r.peerLine, r.peerStart, r.peerLength))
								: QString();

							//	左→右（左ペイン時は自単語を右へ、右ペイン時は左単語を右へ合わせてコピー/削除）
							const bool revLtoR = m_diffRightPane;
							const QString leftWord = m_diffRightPane ? peerWord : selfWord;
							const QString labelLtoR = leftWord.isEmpty()
								? tr("Delete Word '%1' to Match Left (\u226B)").arg(selfWord)
								: tr("Copy Word '%1' to Right (\u226B)").arg(leftWord);
							QAction *actWordLtoR = menu->addAction(labelLtoR);
							connect(actWordLtoR, &QAction::triggered, this, [this, ln, ri, revLtoR]() {
								if( m_onReflectDiffWord )
									m_onReflectDiffWord(ln, ri, revLtoR);
							});

							//	右→左（右ペイン時は自単語を左へ、左ペイン時は右単語を左へ合わせてコピー/削除）
							const bool revRtoL = !m_diffRightPane;
							const QString rightWord = m_diffRightPane ? selfWord : peerWord;
							const QString labelRtoL = rightWord.isEmpty()
								? tr("Delete Word '%1' to Match Right (\u226A)").arg(selfWord)
								: tr("Copy Word '%1' to Left (\u226A)").arg(rightWord);
							QAction *actWordRtoL = menu->addAction(labelRtoL);
							connect(actWordRtoL, &QAction::triggered, this, [this, ln, ri, revRtoL]() {
								if( m_onReflectDiffWord )
									m_onReflectDiffWord(ln, ri, revRtoL);
							});
							addedDiffMenu = true;
							break;
						}
					}
					//	相手側のみに単語がある位置の仮想ダミー幅を右クリックした場合も単語反映メニューを表示
					if( !addedDiffMenu && !m_diffLineInfos[ln].inlinePads.isEmpty() ) {
						const int total = totalDisplayRows();
						int dispRow = verticalScrollBar()->value() + vpPos.y() / lineHeight();
						dispRow = qBound(0, dispRow, qMax(0, total - 1));
						const int vl = viewLineForDisplayRow(dispRow);
						const int seg = (vl >= 0 && mgr.viewLineToLine(vl) == ln) ? (vl - mgr.lineToViewLine(ln)) : -1;
						auto ellipsize = [](QString s) -> QString {
							if( s.size() > 30 )
								s = s.left(30) + QStringLiteral("...");
							return s;
						};
						for( const DiffInlinePad &pad : m_diffLineInfos[ln].inlinePads ) {
							if( pad.widthPx <= 0 || pad.peerLine < 0 || pad.peerLength <= 0 )
								continue;
							if( pad.seg >= 0 && seg >= 0 && pad.seg != seg )
								continue;
							if( pad.offset != col )
								continue;
							const QString peerWord = m_onGetPeerDiffWord
								? ellipsize(m_onGetPeerDiffWord(pad.peerLine, pad.peerStart, pad.peerLength))
								: QString();
							const int gapIdx = -(pad.offset + 1);

							const bool revLtoR = m_diffRightPane;
							const QString labelLtoR = m_diffRightPane
								? tr("Copy Word '%1' to Right (\u226B)").arg(peerWord)
								: tr("Delete Word '%1' to Match Left (\u226B)").arg(peerWord);
							QAction *actWordLtoR = menu->addAction(labelLtoR);
							connect(actWordLtoR, &QAction::triggered, this, [this, ln, gapIdx, revLtoR]() {
								if( m_onReflectDiffWord )
									m_onReflectDiffWord(ln, gapIdx, revLtoR);
							});

							const bool revRtoL = !m_diffRightPane;
							const QString labelRtoL = m_diffRightPane
								? tr("Delete Word '%1' to Match Right (\u226A)").arg(peerWord)
								: tr("Copy Word '%1' to Left (\u226A)").arg(peerWord);
							QAction *actWordRtoL = menu->addAction(labelRtoL);
							connect(actWordRtoL, &QAction::triggered, this, [this, ln, gapIdx, revRtoL]() {
								if( m_onReflectDiffWord )
									m_onReflectDiffWord(ln, gapIdx, revRtoL);
							});
							addedDiffMenu = true;
							break;
						}
					}
				}
			}
			if( m_onApplyDiffHunk && !m_diffRows.isEmpty() ) {
				const int lh = lineHeight();
				const int dispRow = verticalScrollBar()->value() + (vpPos.y() >= 0 ? vpPos.y() / lh : -1);
				if( dispRow >= 0 && dispRow < m_diffRows.size() ) {
					int targetRow = dispRow;
					uchar f = m_diffRows[dispRow].flag;
					if( f == DIFF_PADDING ) {
						int prev = dispRow - 1;
						while( prev >= 0 && m_diffRows[prev].flag == DIFF_PADDING )
							--prev;
						if( prev >= 0 && m_diffRows[prev].flag == DIFF_MODIFIED ) {
							f = DIFF_MODIFIED;
							targetRow = prev;
						}
					}
					if( f == DIFF_ADDED || f == DIFF_DELETED || f == DIFF_MODIFIED ) {
						QAction *actLtoR = menu->addAction(tr("Copy Block Left to Right (\u226B)"));
						connect(actLtoR, &QAction::triggered, this, [this, targetRow]() {
							if( m_onApplyDiffHunk )
								m_onApplyDiffHunk(false, targetRow);
						});
						QAction *actRtoL = menu->addAction(tr("Copy Block Right to Left (\u226A)"));
						connect(actRtoL, &QAction::triggered, this, [this, targetRow]() {
							if( m_onApplyDiffHunk )
								m_onApplyDiffHunk(true, targetRow);
						});
						addedDiffMenu = true;
					}
				}
			}
			if( addedDiffMenu )
				menu->addSeparator();
		}
	}

	QAction *actUndo = menu->addAction(tr("&Undo"), this, &TextEdit::undo);
	actUndo->setEnabled(m_doc.canUndo());
	QAction *actRedo = menu->addAction(tr("&Redo"), this, &TextEdit::redo);
	actRedo->setEnabled(m_doc.canRedo());
	menu->addSeparator();
	QAction *actCut = menu->addAction(tr("Cu&t"), this, &TextEdit::cut);
	actCut->setEnabled(m_cursor.hasSelection());
	QAction *actCopy = menu->addAction(tr("&Copy"), this, &TextEdit::copy);
	actCopy->setEnabled(m_cursor.hasSelection());
	QAction *actPaste = menu->addAction(tr("&Paste"), this, &TextEdit::paste);
	const QMimeData *clipMd = QApplication::clipboard()->mimeData();
	actPaste->setEnabled(clipMd && (!clipMd->text().isEmpty() || clipMd->hasImage() || clipMd->hasUrls()));
	menu->addSeparator();
	menu->addAction(tr("Select &All"), this, &TextEdit::selectAll);

	menu->exec(event->globalPos());
	if( menu )
		delete menu;
	Q_UNUSED(self);
}

void TextEdit::wheelEvent(QWheelEvent *event)
{
	const Qt::KeyboardModifiers mods = event->modifiers();
	if( (mods & Qt::ControlModifier) != 0 && (mods & Qt::ShiftModifier) != 0 ) {
		const int delta = (event->angleDelta().y() != 0) ? event->angleDelta().y() : event->angleDelta().x();
		if( delta != 0 && m_onFontSizeChange )
			m_onFontSizeChange(delta > 0 ? 1 : -1);
		event->accept();
		return;
	}
	QAbstractScrollArea::wheelEvent(event);
}

void TextEdit::resizeEvent(QResizeEvent *event)
{
	QAbstractScrollArea::resizeEvent(event);
	updateLineNumberAreaGeometry();
	updateWrapWidth();
	updateScrollBars();
	viewport()->update();
}

void TextEdit::focusInEvent(QFocusEvent *event)
{
	QAbstractScrollArea::focusInEvent(event);
	m_caretVisible = true;
	if( m_blinkTimer )
		m_blinkTimer->start();
	viewport()->update();
	updateImeCursorPos();
}

void TextEdit::focusOutEvent(QFocusEvent *event)
{
	QAbstractScrollArea::focusOutEvent(event);
	m_preedit.clear();
	m_preeditCursor = 0;
	if( m_blinkTimer )
		m_blinkTimer->stop();
	m_caretVisible = true;
	viewport()->update();
}

bool TextEdit::focusNextPrevChild(bool next)
{
	Q_UNUSED(next);
	return false;	//	Tab / Shift+Tab でフォーカス移動させずインデント操作に使う
}

bool TextEdit::event(QEvent *event)
{
	if( event->type() == QEvent::ShortcutOverride
		&& m_vi.isEnabled()
		&& (m_vi.mode() == ViMode::Normal || m_vi.mode() == ViMode::Visual
			|| m_vi.mode() == ViMode::VisualLine || m_vi.mode() == ViMode::VisualBlock
			|| m_vi.mode() == ViMode::Keisen) ) {
		auto *ke = static_cast<QKeyEvent *>(event);
		const bool ctrlOnly = (ke->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier)) == Qt::ControlModifier;
		if( ctrlOnly && (ke->key() == Qt::Key_F || ke->key() == Qt::Key_B
			|| ke->key() == Qt::Key_D || ke->key() == Qt::Key_U || ke->key() == Qt::Key_R) ) {
			event->accept();
			return true;
		}
	}
	return QAbstractScrollArea::event(event);
}

bool TextEdit::indentSelection(bool unindent)
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const bool hadSelection = m_cursor.hasSelection();
	const TextDocument::pos_t selStart = m_cursor.selectionStart();
	const TextDocument::pos_t selEnd = m_cursor.selectionEnd();
	int startLine = mgr.lineAtPos(selStart);
	int endLine = mgr.lineAtPos(selEnd);
	if( hadSelection && selEnd > selStart && selEnd == mgr.lineStartPos(endLine) )
		--endLine;

	bool changed = false;
	int singleLineDelta = 0;
	m_doc.undoMgr().prohibitMergeUndo();
	m_doc.undoMgr().openBlock();
	for( int ln = startLine; ln <= endLine; ++ln ) {
		const TextDocument::pos_t lineStart = mgr.lineStartPos(ln);
		if( !unindent ) {
			m_doc.insert(lineStart, QStringLiteral("  "));
			if( startLine == endLine )
				singleLineDelta = 2;
			changed = true;
		} else {
			const TextDocument::pos_t len = mgr.lineLength(ln);
			if( len >= 1 && m_doc.characterAt(lineStart) == QChar('\t') ) {
				m_doc.erase(lineStart, lineStart + 1);
				if( startLine == endLine )
					singleLineDelta = -1;
				changed = true;
			} else if( len >= 2 && m_doc.characterAt(lineStart) == QChar(' ') && m_doc.characterAt(lineStart + 1) == QChar(' ') ) {
				m_doc.erase(lineStart, lineStart + 2);
				if( startLine == endLine )
					singleLineDelta = -2;
				changed = true;
			} else if( len >= 1 && m_doc.characterAt(lineStart) == QChar(' ') ) {
				m_doc.erase(lineStart, lineStart + 1);
				if( startLine == endLine )
					singleLineDelta = -1;
				changed = true;
			}
		}
	}
	m_doc.undoMgr().closeBlock();
	m_doc.undoMgr().prohibitMergeUndo();

	if( changed ) {
		const TextDocument::pos_t maxPos = m_doc.characterCount();
		if( !hadSelection ) {
			const TextDocument::pos_t lineStart = mgr.lineStartPos(startLine);
			const TextDocument::pos_t newPos = (singleLineDelta >= 0)
				? (selStart + singleLineDelta)
				: qMax(lineStart, selStart + singleLineDelta);
			m_cursor.setPosition(qBound(static_cast<TextDocument::pos_t>(0), newPos, maxPos));
		} else if( startLine == endLine ) {
			const TextDocument::pos_t lineStart = mgr.lineStartPos(startLine);
			const TextDocument::pos_t newStart = (singleLineDelta >= 0)
				? (selStart + singleLineDelta)
				: qMax(lineStart, selStart + singleLineDelta);
			const TextDocument::pos_t newEnd = (singleLineDelta >= 0)
				? (selEnd + singleLineDelta)
				: qMax(lineStart, selEnd + singleLineDelta);
			m_cursor.setPosition(qBound(static_cast<TextDocument::pos_t>(0), newStart, maxPos));
			m_cursor.setPosition(qBound(static_cast<TextDocument::pos_t>(0), newEnd, maxPos), TextCursor::KeepAnchor);
		} else {
			const TextDocument::pos_t newStart = mgr.lineStartPos(startLine);
			const TextDocument::pos_t newEnd = (endLine + 1 < mgr.lineCount())
				? mgr.lineStartPos(endLine + 1)
				: mgr.lineEndPos(endLine);
			m_cursor.setPosition(newStart);
			m_cursor.setPosition(newEnd, TextCursor::KeepAnchor);
		}
	}
	return changed;
}

void TextEdit::handleReturnKey()
{
	m_hintEditedLine = m_doc.lineMgr().lineAtPos(m_cursor.hasSelection() ? m_cursor.selectionStart() : m_cursor.position());
	if( m_cursor.isBoxSelection() ) {
		m_cursor.removeSelectedText();
		m_cursor.insertText(QStringLiteral("\n"));
		return;
	}
	if( !m_cursor.hasSelection() ) {
		const ViewLineMgr &mgr = m_doc.lineMgr();
		const int ln = mgr.lineAtPos(m_cursor.position());
		const TextDocument::pos_t lineStart = mgr.lineStartPos(ln);
		const TextDocument::pos_t lineEnd = mgr.lineEndPos(ln);
		const LineMgr::LineType lt = mgr.lineType(ln);
		if( m_cursor.position() == lineEnd ) {
			QString lineText = m_doc.findBlockByNumber(ln).text();
			if( lineText.endsWith(QChar('\n')) ) lineText.chop(1);
			if( lineText.endsWith(QChar('\r')) ) lineText.chop(1);
			qsizetype i = 0;
			while( i < lineText.size() && (lineText[i] == QChar(' ') || lineText[i] == QChar('\t')) )
				++i;
			//	枠ブロック行（"[]{オプション...} " / "[] "）の行末 Enter で "[] " を自動継続（マーカーのみ行なら終了）
			const QStringView rest = QStringView(lineText).mid(i);
			if( rest.startsWith(u"[]") ) {
				qsizetype afterPos = 2;
				bool validBox = true;
				if( afterPos < rest.size() && rest[afterPos] == QChar('{') ) {
					const qsizetype closeBrace = rest.indexOf(QChar('}'), afterPos + 1);
					if( closeBrace < 0 ) {
						validBox = false;
					} else {
						const QStringView inner = rest.mid(afterPos + 1, closeBrace - (afterPos + 1));
						qsizetype p = 0;
						while( p < inner.size() ) {
							while( p < inner.size() && (inner[p] == QChar(' ') || inner[p] == QChar('\t')) ) ++p;
							if( p >= inner.size() ) break;
							const qsizetype s = p;
							while( p < inner.size() && inner[p] != QChar(' ') && inner[p] != QChar('\t') ) ++p;
							const QStringView tok = inner.mid(s, p - s);
							if( tok != u">" && tok != u"->" && tok != u"<->"
								&& tok.compare(u"round", Qt::CaseInsensitive) != 0
								&& tok.compare(u"left", Qt::CaseInsensitive) != 0
								&& tok.compare(u"center", Qt::CaseInsensitive) != 0
								&& tok.compare(u"right", Qt::CaseInsensitive) != 0
								&& !tok.startsWith(u"bg=", Qt::CaseInsensitive)
								&& !tok.startsWith(u"color=", Qt::CaseInsensitive) ) {
								validBox = false;
								break;
							}
						}
						afterPos = closeBrace + 1;
					}
				}
				if( validBox && (afterPos == rest.size() || rest[afterPos] == QChar(' ')) ) {
					if( rest.mid(afterPos).trimmed().isEmpty() ) {
						m_doc.erase(lineStart, lineEnd);
						m_cursor.setPosition(lineStart);
						return;
					}
					const QString prefix = lineText.left(i) + QStringLiteral("[] ");
					m_cursor.insertText(QStringLiteral("\n") + prefix);
					return;
				}
			}
		}
		if( (lt == LineMgr::LT_LIST || lt == LineMgr::LT_CHECKBOX || lt == LineMgr::LT_NUM_LIST)
			&& m_cursor.position() == lineEnd ) {
			QString lineText = m_doc.findBlockByNumber(ln).text();
			if( lineText.endsWith(QChar('\n')) ) lineText.chop(1);
			if( lineText.endsWith(QChar('\r')) ) lineText.chop(1);
			qsizetype i = 0;
			while( i < lineText.size() && (lineText[i] == QChar(' ') || lineText[i] == QChar('\t')) )
				++i;
			if( lt == LineMgr::LT_NUM_LIST ) {
				qsizetype d = i;
				while( d < lineText.size() && lineText[d] >= QChar('0') && lineText[d] <= QChar('9') )
					++d;
				if( d > i && d + 2 <= lineText.size() && lineText[d] == QChar('.')
					&& (lineText[d + 1] == QChar(' ') || lineText[d + 1] == QChar('\t')) ) {
					if( d + 2 == lineText.size() ) {
						//	マーカーだけの空行で Enter → リスト終了
						m_doc.erase(lineStart, lineEnd);
						m_cursor.setPosition(lineStart);
						return;
					}
					const QString prefix = lineText.left(i) + QStringLiteral("1. ");
					m_cursor.insertText(QStringLiteral("\n") + prefix);
					return;
				}
			} else {
				const qsizetype markerLen = (lt == LineMgr::LT_CHECKBOX) ? 6 : 2;
				if( i + markerLen <= lineText.size() ) {
					if( i + markerLen == lineText.size() ) {
						//	マーカーだけの空行で Enter → リスト終了
						m_doc.erase(lineStart, lineEnd);
						m_cursor.setPosition(lineStart);
						return;
					}
					const QString prefix = (lt == LineMgr::LT_CHECKBOX)
						? (lineText.left(i + 2) + QStringLiteral("[ ] "))
						: lineText.left(i + 2);
					m_cursor.insertText(QStringLiteral("\n") + prefix);
					return;
				}
			}
		}
	}
	m_cursor.insertText(QStringLiteral("\n"));
}

void TextEdit::inputMethodEvent(QInputMethodEvent *event)
{
	if( m_vi.isEnabled() && m_vi.mode() != ViMode::Insert
		&& (!event->preeditString().isEmpty() || !event->commitString().isEmpty()) ) {
		enterInsertModeFromIme();
	}
	bool textChanged = false;
	const bool hasRep = (event->replacementLength() > 0);
	const bool hasCommit = !event->commitString().isEmpty();
	if( hasRep || hasCommit ) {
		if( !hasRep && m_cursor.isBoxSelection() )
			m_cursor.removeSelectedText();
		TextDocument::pos_t startPos = m_cursor.hasSelection() ? m_cursor.selectionStart() : m_cursor.position();
		TextDocument::pos_t endPos = m_cursor.hasSelection() ? m_cursor.selectionEnd() : m_cursor.position();
		if( hasRep ) {
			const TextDocument::pos_t maxPos = m_doc.characterCount();
			const TextDocument::pos_t rawStart = m_cursor.position() + event->replacementStart();
			const TextDocument::pos_t rawEnd = rawStart + event->replacementLength();
			startPos = qBound(static_cast<TextDocument::pos_t>(0), rawStart, maxPos);
			endPos = qBound(startPos, rawEnd, maxPos);
		}
		if( endPos > startPos || hasCommit ) {
			replaceRangeKeepingKeisen(startPos, endPos, event->commitString());
			if( hasCommit )
				m_vi.recordImeCommit(event->commitString());
			textChanged = true;
		}
	}
	m_preedit = event->preeditString();
	m_preeditCursor = (int)m_preedit.size();
	for( const QInputMethodEvent::Attribute &attr : event->attributes() ) {
		if( attr.type == QInputMethodEvent::Cursor ) {
			m_preeditCursor = qBound(0, attr.start, (int)m_preedit.size());
			break;
		}
	}
	afterChange(textChanged);
	event->accept();
}

QVariant TextEdit::inputMethodQuery(Qt::InputMethodQuery query) const
{
	const ViewLineMgr &mgr = m_doc.lineMgr();
	switch( query ) {
	case Qt::ImEnabled:
		return true;
	case Qt::ImCursorRectangle: {
		const int lh = lineHeight();
		const int top = verticalScrollBar()->value();
		const int cv = displayRowForViewLine(mgr.viewLineAtPos(m_cursor.position()));
		int x = xOfPos(m_cursor.position());
		if( !m_preedit.isEmpty() )
			x += fontMetrics().horizontalAdvance(m_preedit.left(m_preeditCursor));
		int y = (cv - top) * lh;
		QPoint pt = viewport()->mapTo(const_cast<TextEdit*>(this), QPoint(x, y));
		return QRect(pt.x(), pt.y(), 1, fontMetrics().height());
	}
	case Qt::ImFont:
		return font();
	case Qt::ImCursorPosition: {
		int ln = mgr.lineAtPos(m_cursor.position());
		return (int)(m_cursor.position() - mgr.lineStartPos(ln));
	}
	case Qt::ImAnchorPosition: {
		int ln = mgr.lineAtPos(m_cursor.position());
		int anLn = mgr.lineAtPos(m_cursor.anchor());
		if( anLn == ln )
			return (int)(m_cursor.anchor() - mgr.lineStartPos(ln));
		return (anLn < ln) ? 0 : (int)(mgr.lineLength(ln));
	}
	case Qt::ImSurroundingText: {
		int ln = mgr.lineAtPos(m_cursor.position());
		QString s = m_doc.findBlockByNumber(ln).text();
		if( s.endsWith(QChar('\n')) ) s.chop(1);
		if( s.endsWith(QChar('\r')) ) s.chop(1);
		return s;
	}
	case Qt::ImCurrentSelection:
		return m_cursor.selectedText();
	default:
		return QAbstractScrollArea::inputMethodQuery(query);
	}
}

bool TextEdit::applyDiffHunkAtCursor(bool toPeer)
{
	if( !m_diffMode || !m_onApplyDiffHunk || m_diffRows.isEmpty() )
		return false;
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const int curLn = mgr.lineAtPos(m_cursor.position());
	const int curRow = diffDisplayRowForLine(curLn);
	const int nRows = static_cast<int>(m_diffRows.size());
	if( curRow < 0 || curRow >= nRows )
		return false;

	auto isActiveFlag = [](uchar f) {
		return f == DIFF_ADDED || f == DIFF_DELETED || f == DIFF_MODIFIED;
	};
	int targetRow = -1;
	if( isActiveFlag(m_diffRows[curRow].flag) ) {
		targetRow = curRow;
	} else if( curRow > 0 && m_diffRows[curRow - 1].flag == DIFF_PADDING ) {
		targetRow = curRow - 1;
	} else if( curRow + 1 < nRows && m_diffRows[curRow + 1].flag == DIFF_PADDING ) {
		targetRow = curRow + 1;
	}
	if( targetRow < 0 )
		return false;

	const bool fromRight = toPeer ? m_diffRightPane : !m_diffRightPane;
	m_onApplyDiffHunk(fromRight, targetRow);
	return true;
}

bool TextEdit::applyDiffWordAtCursor(bool toPeer)
{
	if( !m_diffMode || !m_onReflectDiffWord || m_diffLineInfos.isEmpty() )
		return false;
	const ViewLineMgr &mgr = m_doc.lineMgr();
	const TextDocument::pos_t pos = m_cursor.position();
	const int curLn = mgr.lineAtPos(pos);
	if( curLn < 0 || curLn >= m_diffLineInfos.size() || m_diffLineInfos[curLn].flag != DIFF_MODIFIED )
		return false;

	const int col = static_cast<int>(pos - mgr.lineStartPos(curLn));
	const auto &ranges = m_diffLineInfos[curLn].ranges;
	int hitIdx = -1;
	int boundaryIdx = -1;
	for( int ri = 0; ri < ranges.size(); ++ri ) {
		const DiffWordRange &r = ranges[ri];
		if( r.peerLine < 0 )
			continue;
		if( col >= r.start && col < r.start + r.length ) {
			hitIdx = ri;
			break;
		}
		if( boundaryIdx < 0 && col == r.start + r.length )
			boundaryIdx = ri;
	}
	if( hitIdx < 0 )
		hitIdx = boundaryIdx;
	if( hitIdx >= 0 ) {
		m_onReflectDiffWord(curLn, hitIdx, !toPeer);
		return true;
	}

	//	相手側のみに単語が存在するギャップ位置（]w / [w で着地した位置）にも対応
	for( int gapCol : m_diffLineInfos[curLn].gaps ) {
		if( col == gapCol ) {
			m_onReflectDiffWord(curLn, -(gapCol + 1), !toPeer);
			return true;
		}
	}
	return false;
}

ushort getKeisenConnectionBits(QChar ch)
{
	return getKeisenBits(ch);
}
