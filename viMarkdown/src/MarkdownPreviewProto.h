#pragma once

#include "RichTextEdit.h"
#include "MarkdownPreview.h"

#include <QColor>
#include <QString>
#include <functional>

class QPagedPaintDevice;
class TextDocument;

class MarkdownPreviewProto : public RichTextEdit
{
	Q_OBJECT
public:
	explicit MarkdownPreviewProto(QWidget *parent = nullptr);
	~MarkdownPreviewProto() override;

	void setMarkdown(const QString &markdown);
	void setMarkdown(TextDocument *srcDoc);
	void updateMarkdown(TextDocument *srcDoc, int hintSrcLine, bool *outHeadingsChanged = nullptr);

	void setTableColors(const QColor &header, const QColor &zebra1, const QColor &zebra2);
	void setBlockBgColors(const QColor &codeBg, const QColor &quoteBg);
	void setHeadingStyle(const MarkdownPreview::HeadingStyle &style, bool darkMode);
	const MarkdownPreview::HeadingStyle &headingStyle() const { return m_headingStyle; }

	void setPageLayoutMode(bool enabled);
	bool isPageLayoutMode() const { return m_pageLayoutMode; }

	void setPrintMarginsMm(int leftMm, int rightMm, int topMm, int bottomMm);
	void setPrintPageFormat(int pageSizeId, bool landscape);
	void setPrintHeaderFooter(const MarkdownPreview::PrintHeaderFooter &hf);
	const MarkdownPreview::PrintHeaderFooter &printHeaderFooter() const { return m_printHF; }

	void scrollToSourceLine(int srcLine, qreal subLineFrac = 0.0);
	bool jumpToHeadingAnchor(const QString &anchor);
	bool topSourceLine(int &outLine, qreal &outFrac) const;
	void setCursorFromSrcPos(int srcPos, int srcAnchor = -1);

	void setFontSizeChangeCallback(std::function<void(int)> cb) { m_onFontSizeChange = std::move(cb); }
	void setZoomChangeCallback(std::function<void(int)> cb) { m_onZoomChange = std::move(cb); }
	void setCheckboxToggledCallback(std::function<void(int, bool)> cb) { m_onCheckboxToggled = std::move(cb); }
	void setEditCallback(std::function<void(int, int, const QString &)> cb) { m_onEdit = std::move(cb); }
	void setUndoRedoCallback(std::function<void(bool)> cb) { m_onUndoRedo = std::move(cb); }
	void setLinkHoveredCallback(std::function<void(const QString &)> cb) { m_onLinkHovered = std::move(cb); }
	void setAnchorJumpedCallback(std::function<void(int, int)> cb) { m_onAnchorJumped = std::move(cb); }

	void print(QPagedPaintDevice *printer, qreal baseFontPt = -1.0, const QString &docFileName = QString()) const;

protected:
	void paintEvent(QPaintEvent *event) override;

private:
	QColor m_tableHeaderColor = QColor(0xE6, 0xF0, 0xFF);
	QColor m_tableZebraColor1 = QColor(0xFF, 0xFF, 0xFF);
	QColor m_tableZebraColor2 = QColor(0xFF, 0xFF, 0xE0);
	QColor m_codeBlockBgColor = QColor(0xF8, 0xF8, 0xF8);
	QColor m_quoteBgColor = QColor(0xF0, 0xF8, 0xFF);
	MarkdownPreview::HeadingStyle m_headingStyle = MarkdownPreview::HeadingStyle::defaults();
	bool m_headingDarkMode = false;
	bool m_pageLayoutMode = false;
	int m_printMarginLeftMm = 10;
	int m_printMarginRightMm = 10;
	int m_printMarginTopMm = 10;
	int m_printMarginBottomMm = 10;
	int m_printPageSizeId = -1;
	bool m_printLandscape = false;
	MarkdownPreview::PrintHeaderFooter m_printHF;

	std::function<void(int)> m_onFontSizeChange;
	std::function<void(int)> m_onZoomChange;
	std::function<void(int, bool)> m_onCheckboxToggled;
	std::function<void(int, int, const QString &)> m_onEdit;
	std::function<void(bool)> m_onUndoRedo;
	std::function<void(const QString &)> m_onLinkHovered;
	std::function<void(int, int)> m_onAnchorJumped;
};
