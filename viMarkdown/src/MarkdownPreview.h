#pragma once

#include "RichTextEdit.h"

#include <QColor>
#include <QString>
#include <functional>

class QContextMenuEvent;
class QPagedPaintDevice;
class TextDocument;

class MarkdownPreview : public RichTextEdit
{
	Q_OBJECT
public:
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

	void setTableColors(const QColor &header, const QColor &zebra1, const QColor &zebra2);
	void setBlockBgColors(const QColor &codeBg, const QColor &quoteBg);
	void setHeadingStyle(const HeadingStyle &style, bool darkMode);
	const HeadingStyle &headingStyle() const { return m_headingStyle; }

	void setPageLayoutMode(bool enabled);
	bool isPageLayoutMode() const { return m_pageLayoutMode; }
	bool effectivePageLayoutMode() const { return (m_docPageLayoutOverride >= 0) ? (m_docPageLayoutOverride != 0) : m_pageLayoutMode; }

	void setJustifyBody(bool enabled);
	bool isJustifyBody() const { return m_justifyBody; }

	void setPrintMarginsMm(int leftMm, int rightMm, int topMm, int bottomMm);
	void setPrintPageFormat(int pageSizeId, bool landscape);
	void setPrintColumns(int columns);
	int printColumns() const { return m_printColumns; }
	void setPrintHeaderFooter(const PrintHeaderFooter &hf);
	const PrintHeaderFooter &printHeaderFooter() const { return m_printHF; }

	void scrollToSourceLine(int srcLine, qreal subLineFrac = 0.0);
	bool jumpToHeadingAnchor(const QString &anchor);
	bool topSourceLine(int &outLine, qreal &outFrac) const;
	void setCursorFromSrcPos(int srcPos, int srcAnchor = -1);
	int currentSrcPos() const;
	int currentSrcAnchor() const;
	int richCursorToSrcPos(const RichCursorPos &pos, bool preferInner = true) const;
	RichCursorPos srcPosToRichCursor(int srcPos) const;

	void setEditCallback(std::function<void(int, int, const QString &)> cb) { m_onEdit = std::move(cb); }
	void setUndoRedoCallback(std::function<void(bool)> cb) { m_onUndoRedo = std::move(cb); }
	void setIndentCallback(std::function<void(bool)> cb) { m_onIndent = std::move(cb); }
	void setAnchorJumpedCallback(std::function<void(int, int)> cb) { m_onAnchorJumped = std::move(cb); }

	void cutToSource();
	void pasteToSource();

	void print(QPagedPaintDevice *printer, qreal baseFontPt = -1.0, const QString &docFileName = QString()) const;
	QString toHtml(const QString &docTitle = QString()) const;
	QString toLaTeX(const QString &docTitle = QString()) const;
	bool exportOdt(const QString &fileName) const;

protected:
	void paintEvent(QPaintEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;
	bool focusNextPrevChild(bool next) override;
	void contextMenuEvent(QContextMenuEvent *event) override;
	void onLinkClicked(const QString &href) override;
	bool canDropText() const override;
	void onTextDropped(const RichCursorPos &dropPos, const QString &text, bool isMoveFromSelf,
	                   const RichCursorPos &dragStart, const RichCursorPos &dragEnd) override;
	void onDraggedOutMove(const RichCursorPos &dragStart, const RichCursorPos &dragEnd) override;
	void onImeCommit(const QString &commit, int replacementStart, int replacementLength) override;

private:
	void applyPageLayout();
	const QString &currentMarkdown() const;

	mutable QString m_lastMarkdown;
	mutable bool m_lastMarkdownDirty = false;
	QStringList m_srcLines;
	QVector<int> m_srcLineStarts;
	int m_srcTotalChars = 0;
	bool m_hasCssRules = false;
	bool m_hasDivBlocks = false;
	bool m_hasToc = false;
	bool m_hasFootnotes = false;
	bool m_hasHeadingAutoNum = false;
	bool m_hasHtmlComments = false;
	bool m_hasLayoutDirectives = false;
	bool m_hasAozoraBlocks = false;
	QColor m_tableHeaderColor = QColor(0xE6, 0xF0, 0xFF);
	QColor m_tableZebraColor1 = QColor(0xFF, 0xFF, 0xFF);
	QColor m_tableZebraColor2 = QColor(0xFF, 0xFF, 0xE0);
	QColor m_codeBlockBgColor = QColor(0xF8, 0xF8, 0xF8);
	QColor m_quoteBgColor = QColor(0xF0, 0xF8, 0xFF);
	HeadingStyle m_headingStyle = HeadingStyle::defaults();
	bool m_headingDarkMode = false;
	bool m_pageLayoutMode = false;
	int m_docPageLayoutOverride = -1;	//	-1=指定なし(設定に従う), 0=OFF, 1=ON (<!-- pagelayout: ON/OFF -->)
	bool m_ignoreDocPageLayoutOverride = false;
	bool m_justifyBody = true;
	int m_printMarginLeftMm = 10;
	int m_printMarginRightMm = 10;
	int m_printMarginTopMm = 10;
	int m_printMarginBottomMm = 10;
	int m_printPageSizeId = -1;
	bool m_printLandscape = false;
	int m_printColumns = 1;
	PrintHeaderFooter m_printHF;

	std::function<void(int, int, const QString &)> m_onEdit;
	std::function<void(bool)> m_onUndoRedo;
	std::function<void(bool)> m_onIndent;
	std::function<void(int, int)> m_onAnchorJumped;
};
