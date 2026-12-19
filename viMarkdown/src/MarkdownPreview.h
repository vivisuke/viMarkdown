#pragma once

#include <QColor>
#include <QMap>
#include <QSet>
#include <QTextEdit>
#include <QUrl>
#include <QVector>
#include <functional>
#include <memory>

class QContextMenuEvent;
class QDragEnterEvent;
class QDropEvent;
class QMimeData;
class QPagedPaintDevice;
class QTimer;
class TextDocument;

class MarkdownPreview : public QTextEdit
{
public:
	struct SyncSpan {
		int srcPos = 0;	//	TextDocument 側の文字位置
		int prvPos = 0;	//	MarkdownPreview 側の文字位置
		int len = 0;	//	1対1対応する文字数（空行・空項目アンカーは 0）
		int depth = 0;	//	インライン装飾のネスト深さ（境界の PtoE 解決で装飾内側を優先）
		int srcTrailing = 0;	//	表セル末尾のトリム済み空白など、srcToPrvPos で現セル末尾に吸着させる文字数
	};

	struct KeisenBlockInfo {
		int blockNumber = -1;
		int prvPos = -1;
		int imgWidth = 0;
		int imgHeight = 0;
		int lineHeight = 1;
		QVector<int> lineStartSrcPos;	//	各行のソース開始位置
		QVector<QVector<int>> lineCharX;	//	各行の raw 文字インデックス [0..len] → 画像内 X 座標
	};

	struct BoxBlockInfo {
		int blockNumber = -1;
		int prvPos = -1;
		int startSrcPos = -1;
		int endSrcPos = -1;
		qreal logW = 1.0;
		qreal logH = 1.0;
		std::shared_ptr<QTextDocument> boxDoc;
		QVector<SyncSpan> syncSpans;	//	srcPos <-> boxDoc prvPos
	};

	struct PageFootnoteLayout {
		qreal areaHeight = 0.0;
		qreal sepOffsetY = 0.0;
		qreal docOffsetY = 0.0;
		std::shared_ptr<QTextDocument> fnDoc;
	};

	struct PrintHeaderFooter {
		bool showHeader = false;
		bool headerLine = true;
		QString headerLeft = QStringLiteral("{title}");
		QString headerCenter;
		QString headerRight = QStringLiteral("{date}");
		bool showFooter = true;
		bool footerLine = false;
		QString footerLeft;
		QString footerCenter = QStringLiteral("- {page} / {pages} -");
		QString footerRight;
		bool skipFirstPage = false;
	};

	struct HeadingLevelStyle {
		int scalePct = 100;
		int barWidthPx = 0;
		QColor lightBarColor = QColor(0x3B, 0x82, 0xF6);
		QColor darkBarColor = QColor(0x60, 0xA5, 0xFA);
		int topMarginPx = 8;
		int bottomMarginPx = 4;
		bool separator = false;
	};

	struct HeadingStyle {
		bool h1Center = true;
		int h1ScalePct = 200;
		int h1TopMarginPx = 24;
		int h1BottomMarginPx = 16;
		HeadingLevelStyle levels[5];	//	[0]=H2 .. [4]=H6
		static HeadingStyle defaults();
	};

	explicit MarkdownPreview(QWidget *parent = nullptr);
	~MarkdownPreview() override;

	void setMarkdown(const QString &markdown);
	void setMarkdown(TextDocument *srcDoc);
	void updateMarkdown(TextDocument *srcDoc, int hintSrcLine, bool *outHeadingsChanged = nullptr);
	bool isAsyncBuilding() const { return static_cast<bool>(m_async); }
	void resetConvertStats() { m_fullConvertCount = m_diffLineCount = m_diffSplitCount = m_diffMergeCount = 0; }
	int fullConvertCount() const { return m_fullConvertCount; }
	int diffUpdateCount() const { return m_diffLineCount + m_diffSplitCount + m_diffMergeCount; }
	int diffLineCount() const { return m_diffLineCount; }
	int diffSplitCount() const { return m_diffSplitCount; }
	int diffMergeCount() const { return m_diffMergeCount; }
	void setTableColors(const QColor &header, const QColor &zebra1, const QColor &zebra2);
	void setBlockBgColors(const QColor &codeBg, const QColor &quoteBg);
	void setHeadingStyle(const HeadingStyle &style, bool darkMode);
	const HeadingStyle &headingStyle() const { return m_headingStyle; }
	void setPageLayoutMode(bool enabled);
	bool isPageLayoutMode() const { return m_pageLayoutMode; }
	void setZoomPercent(int percent);
	int zoomPercent() const { return m_zoomPercent; }
	qreal zoomScale() const { return m_zoomPercent / 100.0; }
	bool hasFootnotes() const { return !m_footnoteSrcLines.isEmpty(); }
	void setPrintMarginsMm(int leftMm, int rightMm, int topMm, int bottomMm);
	void setPrintPageFormat(int pageSizeId, bool landscape);
	void setPrintFontSize(int pointSize);
	int printFontSize() const { return m_printFontSize; }
	void setPrintHeaderFooter(const PrintHeaderFooter &hf);
	const PrintHeaderFooter &printHeaderFooter() const { return m_printHF; }
	void scrollToSourceLine(int srcLine, qreal subLineFrac = 0.0);
	bool jumpToHeadingAnchor(const QString &anchor);
	bool topSourceLine(int &outLine, qreal &outFrac) const;
	int srcToPrvPos(int srcPos) const;
	int prvToSrcPos(int prvPos, bool preferInner = true) const;
	int currentSrcPos() const;
	void setCursorFromSrcPos(int srcPos, int srcAnchor = -1);
	void setFontSizeChangeCallback(std::function<void(int)> cb) { m_onFontSizeChange = std::move(cb); }
	void setZoomChangeCallback(std::function<void(int)> cb) { m_onZoomChange = std::move(cb); }
	void setCheckboxToggledCallback(std::function<void(int, bool)> cb) { m_onCheckboxToggled = std::move(cb); }
	void setEditCallback(std::function<void(int, int, const QString &)> cb) { m_onEdit = std::move(cb); }
	void setUndoRedoCallback(std::function<void(bool)> cb) { m_onUndoRedo = std::move(cb); }
	void setLinkHoveredCallback(std::function<void(const QString &)> cb) { m_onLinkHovered = std::move(cb); }
	void setAnchorJumpedCallback(std::function<void(int, int)> cb) { m_onAnchorJumped = std::move(cb); }

	void cutToSource();
	void pasteToSource();
	void print(QPagedPaintDevice *printer, qreal baseFontPt = -1.0, const QString &docFileName = QString()) const;

protected:
	bool event(QEvent *event) override;
	void paintEvent(QPaintEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;
	void inputMethodEvent(QInputMethodEvent *event) override;
	QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
	void contextMenuEvent(QContextMenuEvent *event) override;
	void insertFromMimeData(const QMimeData *source) override;
	void dragEnterEvent(QDragEnterEvent *event) override;
	void dropEvent(QDropEvent *event) override;
	void mousePressEvent(QMouseEvent *event) override;
	void mouseDoubleClickEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void leaveEvent(QEvent *event) override;
	void wheelEvent(QWheelEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	void changeEvent(QEvent *event) override;
	void focusInEvent(QFocusEvent *event) override;
	void focusOutEvent(QFocusEvent *event) override;

private:
	struct AsyncBuildState;
	void cancelAsyncBuild();
	void processAsyncChunk();
	void updateImageSizes();
	void clearDynamicResources();
	void applyPageLayout();
	void updatePageCenterMargins();
	void syncPageScrollBar();
	void syncZoomScrollBars(bool force = false);
	void scheduleSyncPageScrollBar();
	QPointF viewportToDocPos(const QPointF &vpPos) const;
	QPointF docToViewportPos(const QPointF &docPt) const;
	QMouseEvent makeDocMappedMouseEvent(const QMouseEvent *event) const;
	QString zoomedAnchorAt(const QPoint &vpPos) const;
	QTextCursor zoomedCursorForPosition(const QPoint &vpPos) const;
	QRect zoomedCursorRect(const QTextCursor &cur) const;
	int effectiveMaxImageWidth() const;
	int srcToPrvPosInternal(int srcPos, bool *outInTrailing = nullptr) const;
	int cursorSrcPos(const QTextCursor &pc) const;
	bool hasKeisenCursor() const;
	void clearKeisenCursor();
	QRectF keisenImageViewportRect(const KeisenBlockInfo &kb) const;
	QRect keisenCaretViewportRect() const;
	void shiftKeisenBlocks(int afterPrvPos, int deltaPrv, int deltaSrc, int deltaBlocks);
	bool hasBoxCursor() const;
	void clearBoxCursor();
	QRectF boxImageViewportRect(const BoxBlockInfo &bb) const;
	QRect boxCaretViewportRect() const;
	void shiftBoxBlocks(int afterPrvPos, int deltaPrv, int deltaSrc, int deltaBlocks);

	QVector<int> m_srcLineToBlock;
	QVector<int> m_blockToSrcLine;
	QVector<SyncSpan> m_syncSpans;
	QVector<KeisenBlockInfo> m_keisenBlocks;
	int m_keisenCursorBlockIdx = -1;
	int m_keisenCursorRow = -1;
	int m_keisenCursorCol = -1;
	int m_keisenCursorSrcPos = -1;
	bool m_pressedKeisen = false;
	QVector<BoxBlockInfo> m_boxBlocks;
	int m_boxCursorBlockIdx = -1;
	int m_boxCursorDocPos = -1;
	int m_boxCursorSrcPos = -1;
	bool m_pressedBox = false;
	int m_clampedPrvPos = -1;
	int m_clampedSrcPos = -1;
	QSet<int> m_footnoteSrcLines;
	QSet<QUrl> m_dynamicResources;
	std::unique_ptr<AsyncBuildState> m_async;
	QTimer *m_asyncTimer = nullptr;
	int m_prevSrcLineCount = 0;
	int m_prevSrcCharCount = 0;
	bool m_prevHasMultiLineState = false;
	int m_fullConvertCount = 0;
	int m_diffLineCount = 0;
	int m_diffSplitCount = 0;
	int m_diffMergeCount = 0;
	bool m_hasImages = false;
	bool m_hasToc = false;
	int m_lastImageMaxWidth = -1;
	QColor m_tableHeaderColor = QColor(0xE6, 0xF0, 0xFF);
	QColor m_tableZebraColor1 = QColor(0xFF, 0xFF, 0xFF);
	QColor m_tableZebraColor2 = QColor(0xFF, 0xFF, 0xE0);
	QColor m_codeBlockBgColor = QColor(0xF8, 0xF8, 0xF8);
	QColor m_quoteBgColor = QColor(0xF0, 0xF8, 0xFF);
	HeadingStyle m_headingStyle = HeadingStyle::defaults();
	bool m_headingDarkMode = false;
	bool m_pageLayoutMode = false;
	int m_zoomPercent = 100;
	int m_printMarginLeftMm = 10;
	int m_printMarginRightMm = 10;
	int m_printMarginTopMm = 10;
	int m_printMarginBottomMm = 10;
	int m_printPageSizeId = -1;
	bool m_printLandscape = false;
	int m_printFontSize = 10;
	PrintHeaderFooter m_printHF;
	qreal m_pageWidthPx = 0.0;
	qreal m_pageHeightPx = 0.0;
	int m_pageSideMarginLeft = 0;
	int m_pageSideMarginRight = 0;
	QMap<int, PageFootnoteLayout> m_pageFootnotes;
	bool m_inSyncPageScrollBar = false;
	bool m_inAdjustPageRange = false;
	bool m_pageSyncScheduled = false;
	QTimer *m_blinkTimer = nullptr;
	bool m_caretVisible = true;
	QString m_pressedAnchor;
	QString m_hoveredAnchor;
	QPoint m_pressPos;
	bool m_pressedCheckbox = false;
	std::function<void(int)> m_onFontSizeChange;
	std::function<void(int)> m_onZoomChange;
	std::function<void(int, bool)> m_onCheckboxToggled;
	std::function<void(int, int, const QString &)> m_onEdit;
	std::function<void(bool)> m_onUndoRedo;
	std::function<void(const QString &)> m_onLinkHovered;
	std::function<void(int, int)> m_onAnchorJumped;
};
