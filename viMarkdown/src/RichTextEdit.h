#pragma once

#include <QAbstractScrollArea>
#include <QColor>
#include <QImage>
#include <QInputMethodEvent>
#include <QMap>
#include <QMarginsF>
#include <QPixmap>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QTextLayout>
#include <QUrl>
#include <QVector>
#include <functional>
#include <memory>
#include <vector>

class QDragEnterEvent;
class QDragLeaveEvent;
class QDragMoveEvent;
class QDropEvent;
class QEvent;
class QFocusEvent;
class QKeyEvent;
class QMouseEvent;
class QPaintEvent;
class QResizeEvent;
class QTimer;
class QWheelEvent;

struct RichCharStyle {
	bool bold = false;
	bool italic = false;
	bool strikeOut = false;
	bool underline = false;
	bool monospace = false;
	qreal fontPointSize = 0.0;	//	0 = 継承（ブロックまたは基本フォントサイズ）
	QString fontFamily;
	QColor foreground;
	QColor background;
	int verticalAlign = 0;		//	0=Normal, +1=SuperScript, -1=SubScript
	qreal letterSpacingPct = 0.0;	//	0 = デフォルト (100%), >0 = PercentageSpacing
	QString linkHref;
};

struct RichInlineSpan {
	int start = 0;
	int length = 0;
	RichCharStyle style;
};

struct RichInlineObject {
	int charIndex = 0;
	QImage image;
	qreal logicalWidth = 0.0;
	qreal logicalHeight = 0.0;
	qreal depthPx = 0.0;
	QRectF drawRect;
};

struct RichFootnoteRef {
	int charIndex = 0;
	int number = 0;
};

struct RichRubySpan {
	int start = 0;
	int length = 0;
	QString rubyText;

	//	レイアウト結果キャッシュ
	QRectF drawRect;
	QFont font;
	QColor color;
};

struct RichSyncSpan {
	int srcPos = 0;
	int dispPos = 0;
	int len = 0;
	int depth = 0;
};

enum class RichListMarker : uint8_t {
	None = 0,
	Disc,
	Circle,
	Square,
	Ordered,
	CheckboxUnchecked,
	CheckboxChecked,
};

struct RichBlockStyle {
	Qt::Alignment alignment = Qt::AlignLeft;
	qreal topMargin = 0.0;
	qreal bottomMargin = 4.0;
	qreal leftMargin = 0.0;
	qreal rightMargin = 0.0;
	int headingLevel = 0;
	int headingBarWidth = 0;
	QColor headingBarColor;
	bool headingSeparator = false;
	bool horizontalRule = false;
	bool forcePageBreak = false;
	bool keepWithNext = false;
	bool spanAllColumns = false;
	qreal widthRatio = 0.0;			//	0 = 全幅(100%), (0, 1) = コンテナ幅に対する割合で中央配置（例: 0.75）
	int columnCountOverride = 0;	//	0 = デフォルト段数, 1..4 = このブロック以降の段数上書き（ページレイアウト時のみ有効）
	int lineSpacingPercentOverride = -1;	//	-1 = 設定値に従う, 0..200 = このブロックの行間(%)上書き
	RichListMarker listMarker = RichListMarker::None;
	int listIndent = 0;
	QString listMarkerText;
	QColor bgColor;
	QColor borderColor;
	QColor leftBarColor;
	qreal leftBarWidth = 0.0;
	qreal padTop = 0.0;
	qreal padBottom = 0.0;
};

struct RichTableCell {
	int row = 0;
	int col = 0;
	int rowSpan = 1;
	int colSpan = 1;
	bool isHeader = false;
	Qt::Alignment alignment = Qt::AlignLeft;
	QColor background;
	QString displayText;
	std::vector<RichInlineSpan> spans;
	std::vector<RichInlineObject> inlineObjects;
	std::vector<RichFootnoteRef> footnoteRefs;
	std::vector<RichRubySpan> rubySpans;
	std::vector<RichSyncSpan> syncSpans;
	int srcStartPos = -1;
	RichCharStyle baseCharStyle;

	//	レイアウト結果キャッシュ
	std::unique_ptr<QTextLayout> layout;
	QRectF cellRect;
	QPointF textPos;
};

enum class RichTableStyle : uint8_t {
	Grid = 0,
	Booktabs,
	AcademicJp,
};

struct RichTableData {
	int rowCount = 0;
	int colCount = 0;
	int headerRows = 1;
	RichTableStyle style = RichTableStyle::Grid;
	QString widthSpec;
	qreal cellPadding = 5.0;
	QColor borderColor = QColor(0xB8, 0xC4, 0xD0);
	std::vector<RichTableCell> cells;

	//	レイアウト結果キャッシュ
	QVector<qreal> colWidths;
	QVector<qreal> rowHeights;
	QRectF tableRect;
};

struct RichBoxData;

struct RichKeisenData {
	QStringList rawLines;				//	各行の生テキスト
	QVector<int> lineStartSrcPos;		//	各行のソース開始位置
	QVector<QVector<int>> lineCharX;	//	各行の raw 文字インデックス [0..len] → 画像内 X 座標
	int imgWidth = 0;
	int imgHeight = 0;
	int lineHeight = 16;
};

struct RichLayoutCheckpoint {
	int pageIdx = 0;
	int colIdx = 0;
	int activeColumnCount = 1;
	int rectIdx = 0;
	qreal curY = 0.0;
	qreal sectionTopY = 0.0;
	qreal sectionMaxY = 0.0;
	bool hasColumnContentInSection = false;
	bool prevWasSpanAll = false;
	int guideSpanCount = 0;
	qreal maxRight = 0.0;
	qreal maxBottom = 0.0;
};

struct RichBlock {
	QString displayText;
	std::vector<RichInlineSpan> spans;
	std::vector<RichInlineObject> inlineObjects;
	std::vector<RichFootnoteRef> footnoteRefs;
	std::vector<RichRubySpan> rubySpans;
	std::vector<RichSyncSpan> syncSpans;
	RichBlockStyle blockStyle;
	RichCharStyle baseCharStyle;
	int srcStartLine = -1;
	int srcEndLine = -1;

	//	画像ブロック用（!image.isNull() のとき画像ブロックとしてレイアウト・描画）
	QImage image;
	QString imageWidthSpec;
	QString imageHeightSpec;
	QString equationNumber;		//	ブロック数式の右端式番号（例: "(1)"）
	mutable QPixmap cachedPixmap;
	mutable QSize cachedPixmapSize;

	//	テーブルブロック用（table != nullptr のときテーブルとしてレイアウト・描画）
	std::shared_ptr<RichTableData> table;

	//	BOX ブロック用（box != nullptr のときネイティブ枠＋子ブロック群としてレイアウト・描画）
	std::shared_ptr<RichBoxData> box;

	//	Keisen ブロック用（keisen != nullptr のとき画像内グリッド座標でカーソル表示・選択・編集）
	std::shared_ptr<RichKeisenData> keisen;

	//	レイアウト結果キャッシュ（RichTextEdit::relayout() が設定）
	std::unique_ptr<QTextLayout> layout;
	std::vector<std::unique_ptr<QTextLayout>> lineLayouts;	//	均等ジャスティファイ時など行単位レイアウトを使用する場合
	QVector<int> lineLayoutStarts;	//	lineLayouts[i] の displayText 上の開始オフセット（LineSeparator 除去によるズレ防止）
	qreal effectiveLeftMargin = 0.0;	//	番号付きリスト等で拡張された有効左マージン（blockStyle.leftMargin は不変）
	struct LineHyphen {
		QPointF baselinePos;
		QRectF bgRect;
		QFont font;
		QColor color;
		QColor bgColor;
	};
	QVector<LineHyphen> lineHyphens;
	QVector<QRectF> bgRects;
	qreal minY = 0.0;
	qreal maxY = 0.0;
	qreal firstLineY = 0.0;
	qreal firstLineH = 0.0;
	QRectF startColumnRect;
	QRectF markerRect;
	QRectF imageRect;
	RichLayoutCheckpoint startCheckpoint;
	bool hasStartCheckpoint = false;
};

struct RichBoxData {
	bool horizontal = false;
	bool arrow = false;
	bool biArrow = false;
	bool rounded = false;
	Qt::Alignment alignment = Qt::AlignLeft;
	QColor bgColor;
	QColor textColor;
	QColor borderColor = QColor(0x66, 0x77, 0x88);
	qreal padding = 8.0;
	qreal borderWidth = 1.5;
	qreal cornerRadius = 8.0;

	std::vector<RichBlock> headerBlocks;
	std::vector<std::vector<RichBlock>> children;

	//	レイアウト結果キャッシュ
	QRectF boxRect;
	struct ArrowDraw {
		QRectF rect;
		QString text;
		QColor color;
	};
	QVector<ArrowDraw> arrows;
};

struct RichFootnoteEntry {
	int number = 0;
	RichBlock block;
};

struct RichCursorPos {
	int blockIndex = -1;
	int subIndex = -1;	//	-1: 通常ブロック, >=0: table->cells[subIndex] または BOX 内平坦化葉ブロック[subIndex]
	int charIndex = 0;
	bool isValid() const { return blockIndex >= 0; }
	bool operator==(const RichCursorPos &o) const {
		return blockIndex == o.blockIndex && subIndex == o.subIndex && charIndex == o.charIndex;
	}
	bool operator!=(const RichCursorPos &o) const { return !(*this == o); }
	bool operator<(const RichCursorPos &o) const {
		if( blockIndex != o.blockIndex ) return blockIndex < o.blockIndex;
		if( subIndex != o.subIndex ) return subIndex < o.subIndex;
		return charIndex < o.charIndex;
	}
};

struct RichJaEnFontCache {
	QFont font;
	qreal spaceW = 0.0;
	qreal emW = 0.0;
	qreal nbspW = 0.0;
	bool valid = false;
};

class RichTextEdit : public QAbstractScrollArea
{
	Q_OBJECT
public:
	explicit RichTextEdit(QWidget *parent = nullptr);
	~RichTextEdit() override;

	void setReadOnly(bool ro);
	bool isReadOnly() const { return m_readOnly; }

	void setPlainText(const QString &text);
	QString toPlainText() const { return m_plainText; }

	void setBlocks(std::vector<RichBlock> blocks);
	void replaceBlocksRange(int startIndex, int removeCount, std::vector<RichBlock> replacement,
	                        int lineDeltaAfter = 0, int srcCharDeltaAfter = 0);
	const std::vector<RichBlock> &blocks() const { return m_blocks; }

	void setFootnotes(std::vector<RichFootnoteEntry> footnotes, bool doRelayout = false);
	const std::vector<RichFootnoteEntry> &footnotes() const { return m_footnotes; }

	//	テキストを割り付ける矩形領域（論理座標・複数指定で多段組／複数フレームへ順に流し込む）
	//	各矩形の height() <= 0 の場合は高さ無制限として扱う。空の場合はビューポート幅の単一矩形を使用。
	void setLayoutRects(const QVector<QRectF> &rects);
	const QVector<QRectF> &layoutRects() const { return m_layoutRects; }
	void clearLayoutRects();

	//	ページ単位の多段組レイアウト（1ページあたり columns 段の割付矩形を自動生成し、溢れたら次ページを自動追加）
	void setPageColumnsLayout(const QSizeF &pageSize, const QMarginsF &margins, int columns, qreal columnGap = 24.0, qreal pageGap = 24.0);
	void clearPageColumnsLayout();
	bool isPageColumnsLayout() const { return m_pageColumnsEnabled; }
	int pageCount() const { return static_cast<int>(m_pageRects.size()); }
	int columnCount() const { return m_columnCount; }
	qreal columnGap() const { return m_columnGap; }
	void paintPage(QPainter &painter, int pageIndex, bool forPrint = true, qreal screenDpiY = 96.0) const;

	void relayout();
	void ensureFullLayout();
	void ensureLayoutToBlock(int blockIndex);
	void ensureLayoutToY(qreal targetLogicalY);
	bool isLayoutComplete() const { return m_layoutState.nextIndex >= static_cast<int>(m_blocks.size()); }

	virtual void clear();
	virtual void copy();
	virtual void selectAll();

	RichCursorPos richCursor() const { return m_cursor; }
	RichCursorPos richAnchor() const { return m_anchor; }
	bool hasSelection() const { return m_cursor.isValid() && m_anchor.isValid() && m_cursor != m_anchor; }
	void setRichCursor(RichCursorPos pos, bool keepAnchor = false, bool ensureVisible = true);
	void setRichSelection(RichCursorPos anchor, RichCursorPos pos, bool ensureVisible = true);
	QRectF cursorLogicalRect(const RichCursorPos &pos) const;
	RichCursorPos hitTestLogicalPos(const QPointF &logPt) const;
	void ensureCursorVisible();
	QString selectedText() const;

	void setBaseUrl(const QUrl &url) { m_baseUrl = url; }
	QUrl baseUrl() const { return m_baseUrl; }

	void setPlaceholderText(const QString &text);
	QString placeholderText() const { return m_placeholderText; }

	virtual void setZoomPercent(int percent);
	int zoomPercent() const { return m_zoomPercent; }
	qreal zoomScale() const { return m_zoomPercent / 100.0; }

	void setJaEnSpacingDiv(int div);
	int jaEnSpacingDiv() const { return m_jaEnSpacingDiv; }

	void setHangingPunctuation(bool enabled);
	bool hangingPunctuation() const { return m_hangingPunctuation; }

	void setLineEndHalfWidth(bool enabled);
	bool lineEndHalfWidth() const { return m_lineEndHalfWidth; }

	void setLineSpacingPercent(int percent);
	int lineSpacingPercent() const { return m_lineSpacingPercent; }

	void setKnuthPlassEnabled(bool enabled);
	bool knuthPlassEnabled() const { return m_knuthPlassEnabled; }

	void setFontSizeChangeCallback(std::function<void(int)> cb) { m_onFontSizeChange = std::move(cb); }
	void setZoomChangeCallback(std::function<void(int)> cb) { m_onZoomChange = std::move(cb); }
	void setCheckboxToggledCallback(std::function<void(int, bool)> cb) { m_onCheckboxToggled = std::move(cb); }
	void setLinkHoveredCallback(std::function<void(const QString &)> cb) { m_onLinkHovered = std::move(cb); }

signals:
	void cursorPositionChanged();
	void selectionChanged();
	void copyAvailable(bool yes);

protected:
	void paintEvent(QPaintEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	void wheelEvent(QWheelEvent *event) override;
	void changeEvent(QEvent *event) override;
	void mousePressEvent(QMouseEvent *event) override;
	void mouseDoubleClickEvent(QMouseEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void dragEnterEvent(QDragEnterEvent *event) override;
	void dragMoveEvent(QDragMoveEvent *event) override;
	void dragLeaveEvent(QDragLeaveEvent *event) override;
	void dropEvent(QDropEvent *event) override;
	void leaveEvent(QEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;
	void inputMethodEvent(QInputMethodEvent *event) override;
	QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
	void focusInEvent(QFocusEvent *event) override;
	void focusOutEvent(QFocusEvent *event) override;
	virtual void onLinkClicked(const QString &href);
	virtual bool canDropText() const { return false; }
	virtual void onTextDropped(const RichCursorPos &dropPos, const QString &text, bool isMoveFromSelf,
	                           const RichCursorPos &dragStart, const RichCursorPos &dragEnd);
	virtual void onDraggedOutMove(const RichCursorPos &dragStart, const RichCursorPos &dragEnd);
	virtual void onImeCommit(const QString &commit, int replacementStart, int replacementLength);

	void updateScrollBars();
	bool relayoutBlocksRangeInPlace(int startIndex, int insertCount, qreal oldStartY, qreal oldEndY);
	void resetLayoutState(const QMap<QPair<int, int>, qreal> &pageFnReserve = {});
	void restoreLayoutCheckpoint(const RichLayoutCheckpoint &cp, int blockIndex);
	RichLayoutCheckpoint captureLayoutCheckpoint() const;
	void layoutOneBlock(size_t blkIdx, const QFont &baseFont, qreal bodyLineSpacing, bool isDark,
	                    qreal pageContentW, qreal pageContentH, qreal pageColW);
	void balanceCurrentMultiColumnSection(int lastIncludedBlkIdx, const QFont &baseFont, qreal bodyLineSpacing, bool isDark,
	                                      qreal pageContentW, qreal pageContentH, qreal pageColW);
	void stepLayoutBlocks(qreal targetLogicalY, int targetBlockIndex, int maxDurationMs);
	void updateEstimatedContentHeight();
	void finalizeLayout();
	void processBackgroundLayoutChunk();
	qreal currentViewportBottomLogical() const;
	void updateImeCursor() const;
	void updateCaretViewportRect() const;
	size_t firstBlockIndexNearY(qreal y, qreal pad = 0.0) const;
	QFont cursorFontAt(const RichCursorPos &pos) const;
	int subBlockCount(const RichBlock &blk) const;
	const RichBlock *boxLeafBlockAt(const RichBlock &blk, int subIndex) const;
	const QString *cursorTextAt(const RichCursorPos &pos) const;
	RichCursorPos firstCursorInBlock(int blockIndex) const;
	RichCursorPos lastCursorInBlock(int blockIndex) const;
	QPointF viewportToLogical(const QPointF &vpPos) const;
	RichCursorPos clampCursorPos(RichCursorPos pos) const;
	bool isLogicalPosInSelection(const QPointF &logPt) const;
	bool isPointOverContent(const QPointF &logPt) const;
	bool hitTestCheckboxAt(const QPointF &logPt, int &outSrcLine, bool &outChecked) const;
	QString linkHrefAtLogicalPos(const QPointF &logPt) const;

	bool m_readOnly = false;
	QUrl m_baseUrl;
	int m_zoomPercent = 100;
	int m_jaEnSpacingDiv = 4;	//	0=OFF, 2=二分(1/2em), 3=三分(1/3em), 4=四分(1/4em)
	bool m_hangingPunctuation = true;
	bool m_lineEndHalfWidth = true;
	int m_lineSpacingPercent = 0;	//	行間（0..100%、10% 刻み）
	bool m_knuthPlassEnabled = true;
	mutable RichJaEnFontCache m_jaEnFontCache;
	RichCursorPos m_cursor;
	RichCursorPos m_anchor;
	bool m_draggingSelection = false;
	bool m_wordDragging = false;
	bool m_panning = false;
	bool m_panMoved = false;
	QPointF m_panStartVpPos;
	int m_panStartScrollX = 0;
	int m_panStartScrollY = 0;
	RichCursorPos m_wordAnchorStart;
	RichCursorPos m_wordAnchorEnd;
	bool m_dragPending = false;
	bool m_dragOriginSelf = false;
	bool m_dragHandledInSelf = false;
	QPointF m_dragStartVpPos;
	RichCursorPos m_dragClickPos;
	RichCursorPos m_dragSrcStart;
	RichCursorPos m_dragSrcEnd;
	bool m_dropIndicatorVisible = false;
	RichCursorPos m_dropIndicatorPos;
	QString m_preedit;
	int m_preeditCursor = 0;
	QList<QInputMethodEvent::Attribute> m_preeditAttrs;
	int m_pressedCheckboxLine = -1;
	bool m_pressedCheckboxChecked = false;
	QString m_pressedLinkHref;
	QPointF m_pressedLinkVpPos;
	QString m_hoveredLinkHref;
	bool m_caretVisible = true;
	QTimer *m_caretTimer = nullptr;
	QTimer *m_bgLayoutTimer = nullptr;
	struct IncrementalLayoutState {
		int nextIndex = 0;
		int curPageIdx = 0;
		int curColIdx = 0;
		int activeColumnCount = 1;
		int rectIdx = 0;
		qreal curY = 0.0;
		qreal sectionTopY = 0.0;
		qreal sectionMaxY = 0.0;
		bool hasColumnContentInSection = false;
		bool prevWasSpanAll = false;
		qreal pageX = 0.0;
		qreal maxRight = 0.0;
		qreal maxBottom = 0.0;
		QRectF curRect;
		QVector<QRectF> activeRects;
		QMap<QPair<int, int>, qreal> pageFnReserve;
		int balancePageIdx = -1;
		qreal balancePageBotY = 0.0;
		bool initialized = false;
		bool finalized = false;
		bool inFootnotePass = false;
	};
	IncrementalLayoutState m_layoutState;
	QString m_plainText;
	QString m_placeholderText;
	QVector<QRectF> m_layoutRects;
	bool m_pageColumnsEnabled = false;
	QSizeF m_pageSize = QSizeF(794.0, 1123.0);
	QMarginsF m_pageMargins = QMarginsF(48.0, 48.0, 48.0, 48.0);
	int m_columnCount = 1;
	qreal m_columnGap = 24.0;
	qreal m_pageGap = 24.0;
	struct PageGuideSpan {
		int pageIndex = 0;
		qreal topY = 0.0;
		qreal bottomY = 0.0;
		int columnCount = 2;
	};
	QVector<QRectF> m_pageRects;
	QVector<PageGuideSpan> m_pageGuideSpans;
	std::vector<RichBlock> m_blocks;
	std::vector<RichFootnoteEntry> m_footnotes;
	struct PageFootnoteArea {
		int pageIndex = -1;
		QRectF areaRect;
		qreal sepLineY = 0.0;
		qreal sepLineX1 = 0.0;
		qreal sepLineX2 = 0.0;
		std::vector<RichBlock> blocks;
	};
	std::vector<PageFootnoteArea> m_pageFootnotes;
	qreal m_contentWidth = 0.0;
	qreal m_contentHeight = 0.0;
	qreal m_margin = 16.0;
	std::function<void(int)> m_onFontSizeChange;
	std::function<void(int)> m_onZoomChange;
	std::function<void(int, bool)> m_onCheckboxToggled;
	std::function<void(const QString &)> m_onLinkHovered;
};
