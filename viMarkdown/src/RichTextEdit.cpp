#include "RichTextEdit.h"

#include <QEvent>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QPainter>
#include <QPaintEvent>
#include <QPen>
#include <QResizeEvent>
#include <QScrollBar>
#include <QTextCharFormat>
#include <QTextLayout>
#include <QTextOption>
#include <QWheelEvent>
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
	return cf;
}
} // namespace

RichTextEdit::RichTextEdit(QWidget *parent)
	: QAbstractScrollArea(parent)
{
	setFocusPolicy(Qt::StrongFocus);
	setAttribute(Qt::WA_InputMethodEnabled, true);
	viewport()->setAttribute(Qt::WA_InputMethodEnabled, true);
	viewport()->setMouseTracking(true);
}

RichTextEdit::~RichTextEdit() = default;

void RichTextEdit::setReadOnly(bool ro)
{
	m_readOnly = ro;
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

void RichTextEdit::relayout()
{
	const qreal scale = zoomScale();
	const qreal vpW = viewport() ? static_cast<qreal>(viewport()->width()) : 600.0;
	const bool isDark = palette().color(QPalette::Base).lightness() < 128;

	m_pageRects.clear();
	QVector<QRectF> activeRects;

	qreal pageX = m_margin;
	auto appendPage = [&]() {
		const int pageIdx = static_cast<int>(m_pageRects.size());
		const qreal pageTop = m_pageGap + pageIdx * (m_pageSize.height() + m_pageGap);
		const QRectF pageR(pageX, pageTop, m_pageSize.width(), m_pageSize.height());
		m_pageRects.append(pageR);

		const qreal contentW = qMax(40.0, m_pageSize.width() - m_pageMargins.left() - m_pageMargins.right());
		const qreal contentH = qMax(40.0, m_pageSize.height() - m_pageMargins.top() - m_pageMargins.bottom());
		const qreal colW = qMax(20.0, (contentW - m_columnGap * (m_columnCount - 1)) / m_columnCount);
		for( int c = 0; c < m_columnCount; ++c ) {
			const qreal colX = pageX + m_pageMargins.left() + c * (colW + m_columnGap);
			activeRects.append(QRectF(colX, pageTop + m_pageMargins.top(), colW, contentH));
		}
	};

	if( m_pageColumnsEnabled ) {
		pageX = qMax(m_pageGap, (vpW / scale - m_pageSize.width()) * 0.5);
		appendPage();
	} else if( !m_layoutRects.isEmpty() ) {
		activeRects = m_layoutRects;
	} else {
		const qreal availW = qMax(40.0, vpW / scale - m_margin * 2.0);
		activeRects.append(QRectF(m_margin, m_margin, availW, 0.0));
	}

	const QFont baseFont = font();
	int rectIdx = 0;
	QRectF curRect = activeRects[0];
	qreal curY = curRect.top();
	qreal maxRight = 0.0;
	qreal maxBottom = 0.0;

	auto advanceRectIfNeeded = [&](qreal itemH) -> bool {
		if( curRect.height() > 0.0
			&& curY + itemH > curRect.bottom()
			&& curY > curRect.top() )
		{
			if( rectIdx + 1 >= activeRects.size() && m_pageColumnsEnabled )
				appendPage();
			if( rectIdx + 1 < activeRects.size() ) {
				++rectIdx;
				curRect = activeRects[rectIdx];
				curY = curRect.top();
				return true;
			}
		}
		return false;
	};

	for( RichBlock &blk : m_blocks ) {
		QFont blkFont = baseFont;
		if( blk.baseCharStyle.monospace )
			blkFont = resolveMonospaceFont(blk.baseCharStyle.fontPointSize > 0.0 ? blk.baseCharStyle.fontPointSize : baseFont.pointSizeF());
		else {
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

		if( curY > curRect.top() && blk.blockStyle.topMargin > 0.0 )
			curY += blk.blockStyle.topMargin;

		blk.layout = std::make_unique<QTextLayout>(blk.displayText, blkFont);
		QTextOption opt;
		opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
		opt.setAlignment(blk.blockStyle.alignment);
		blk.layout->setTextOption(opt);

		if( !blk.spans.empty() ) {
			QList<QTextLayout::FormatRange> formats;
			formats.reserve(static_cast<qsizetype>(blk.spans.size()));
			for( const RichInlineSpan &sp : blk.spans ) {
				if( sp.length <= 0 )
					continue;
				QTextLayout::FormatRange fr;
				fr.start = sp.start;
				fr.length = sp.length;
				fr.format = toTextCharFormat(sp.style, blkFont, isDark);
				formats.append(fr);
			}
			if( !formats.isEmpty() )
				blk.layout->setFormats(formats);
		}

		blk.minY = std::numeric_limits<qreal>::max();
		blk.maxY = std::numeric_limits<qreal>::lowest();
		blk.firstLineY = curY;
		blk.firstLineH = emptyLineH;
		blk.startColumnRect = curRect;
		blk.markerRect = QRectF();
		bool recordedStartRect = false;

		qreal leftM = blk.blockStyle.leftMargin;
		if( blk.blockStyle.listMarker == RichListMarker::Ordered && !blk.blockStyle.listMarkerText.isEmpty() ) {
			const qreal numW = fm.horizontalAdvance(blk.blockStyle.listMarkerText) + 10.0;
			leftM = qMax(leftM, blk.blockStyle.listIndent * 20.0 + numW);
			blk.blockStyle.leftMargin = leftM;
		}
		const qreal rightM = blk.blockStyle.rightMargin;
		auto effWidth = [&]() -> qreal {
			return qMax(10.0, curRect.width() - leftM - rightM);
		};

		blk.layout->beginLayout();
		if( blk.displayText.isEmpty() ) {
			advanceRectIfNeeded(emptyLineH);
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
				curY += lh;
			} else {
				blk.minY = curY;
				blk.maxY = curY + emptyLineH;
				blk.firstLineY = curY;
				blk.firstLineH = emptyLineH;
				curY += emptyLineH;
			}
		} else {
			for( ;; ) {
				QTextLine line = blk.layout->createLine();
				if( !line.isValid() )
					break;
				line.setLineWidth(effWidth());
				if( advanceRectIfNeeded(line.height()) )
					line.setLineWidth(effWidth());
				if( !recordedStartRect ) {
					blk.startColumnRect = curRect;
					blk.firstLineY = curY;
					blk.firstLineH = line.height();
					recordedStartRect = true;
				}
				line.setPosition(QPointF(curRect.left() + leftM, curY));
				const qreal lh = line.height();
				blk.minY = qMin(blk.minY, curY);
				blk.maxY = qMax(blk.maxY, curY + lh);
				maxRight = qMax(maxRight, curRect.left() + leftM + line.naturalTextWidth());
				curY += lh;
			}
		}
		blk.layout->endLayout();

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
		curY += blk.blockStyle.bottomMargin;
	}

	if( m_pageColumnsEnabled ) {
		for( const QRectF &pr : m_pageRects ) {
			maxRight = qMax(maxRight, pr.right());
			maxBottom = qMax(maxBottom, pr.bottom());
		}
		m_contentWidth = maxRight + m_pageGap;
		m_contentHeight = maxBottom + m_pageGap;
	} else {
		for( const QRectF &r : activeRects ) {
			maxRight = qMax(maxRight, r.right());
			if( r.height() > 0.0 )
				maxBottom = qMax(maxBottom, r.bottom());
		}
		m_contentWidth = maxRight + m_margin;
		m_contentHeight = maxBottom + m_margin;
	}
	updateScrollBars();
	if( viewport() )
		viewport()->update();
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
	m_plainText.clear();
	m_blocks.clear();
	m_pageRects.clear();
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
}

void RichTextEdit::selectAll()
{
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
	relayout();
	if( QScrollBar *vsb = verticalScrollBar() )
		vsb->setValue(qBound(vsb->minimum(), qRound(oldLogicalY * zoomScale()), vsb->maximum()));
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
		for( int pi = 0; pi < totalPages; ++pi ) {
			const QRectF &pr = m_pageRects[pi];
			if( pr.bottom() < visTop || pr.top() > visBottom )
				continue;
			p.fillRect(pr, palette().base());
			p.setPen(QPen(borderCol, 1.0));
			p.drawRect(pr);

			if( m_columnCount > 1 ) {
				const qreal contentW = qMax(40.0, m_pageSize.width() - m_pageMargins.left() - m_pageMargins.right());
				const qreal colW = qMax(20.0, (contentW - m_columnGap * (m_columnCount - 1)) / m_columnCount);
				p.setPen(QPen(guideCol, 1.0, Qt::DashLine));
				for( int c = 1; c < m_columnCount; ++c ) {
					const qreal midX = pr.left() + m_pageMargins.left() + c * colW + (c - 0.5) * m_columnGap;
					p.drawLine(QPointF(midX, pr.top() + m_pageMargins.top()),
					           QPointF(midX, pr.bottom() - m_pageMargins.bottom()));
				}
			}

			p.setFont(badgeFont);
			p.setPen(isDark ? QColor(0x9A, 0xA0, 0xA8) : QColor(0x66, 0x77, 0x88));
			const QRectF footerR(pr.left() + m_pageMargins.left(),
			                     pr.bottom() - m_pageMargins.bottom() + 4.0,
			                     pr.width() - m_pageMargins.left() - m_pageMargins.right(),
			                     qMax(16.0, m_pageMargins.bottom() - 8.0));
			p.drawText(footerR, Qt::AlignCenter, QStringLiteral("- %1 / %2 -").arg(pi + 1).arg(totalPages));
		}
	}

	if( !m_blocks.empty() ) {
		const QColor textCol = palette().color(QPalette::Text);
		const QColor sepCol = isDark ? QColor(0x4A, 0x4A, 0x52) : QColor(0xCC, 0xCC, 0xCC);
		for( const RichBlock &blk : m_blocks ) {
			if( !blk.layout )
				continue;
			if( blk.maxY + 4.0 < visTop || blk.minY - 4.0 > visBottom )
				continue;

			if( blk.blockStyle.headingBarWidth > 0 && blk.blockStyle.headingBarColor.isValid() && blk.maxY > blk.minY ) {
				const QRectF barR(blk.startColumnRect.left(),
				                  blk.minY + 1.0,
				                  static_cast<qreal>(blk.blockStyle.headingBarWidth),
				                  qMax(4.0, blk.maxY - blk.minY - 2.0));
				p.fillRect(barR, blk.blockStyle.headingBarColor);
			}

			const QColor blkPenCol = blk.baseCharStyle.foreground.isValid() ? blk.baseCharStyle.foreground : textCol;
			if( blk.blockStyle.listMarker != RichListMarker::None ) {
				p.save();
				p.setRenderHint(QPainter::Antialiasing, true);
				const qreal markerRight = blk.startColumnRect.left() + blk.blockStyle.leftMargin - 6.0;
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
					p.setFont(blk.layout->font());
					p.setPen(blkPenCol);
					const QRectF numR(blk.startColumnRect.left(), blk.firstLineY,
					                  qMax(10.0, blk.blockStyle.leftMargin - 6.0), blk.firstLineH);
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
						p.setBrush(palette().base());
						p.drawRoundedRect(box, 2.0, 2.0);
					}
					break;
				}
				case RichListMarker::None:
					break;
				}
				p.restore();
			}

			p.setPen(blkPenCol);
			blk.layout->draw(&p, QPointF(0.0, 0.0));

			if( blk.blockStyle.headingSeparator && blk.maxY > blk.minY ) {
				const qreal sepY = blk.maxY + 2.0;
				p.setPen(QPen(sepCol, 1.0));
				p.drawLine(QPointF(blk.startColumnRect.left(), sepY),
				           QPointF(blk.startColumnRect.right(), sepY));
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
