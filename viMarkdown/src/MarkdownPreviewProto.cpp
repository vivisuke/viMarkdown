#include "MarkdownPreviewProto.h"
#include "TextDocument.h"

#include <QPainter>
#include <QPaintEvent>

MarkdownPreviewProto::MarkdownPreviewProto(QWidget *parent)
	: RichTextEdit(parent)
{
}

MarkdownPreviewProto::~MarkdownPreviewProto() = default;

void MarkdownPreviewProto::setMarkdown(const QString &markdown)
{
	setPlainText(markdown);
}

void MarkdownPreviewProto::setMarkdown(TextDocument *srcDoc)
{
	if( !srcDoc ) {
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
