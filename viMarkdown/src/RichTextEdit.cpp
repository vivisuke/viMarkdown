#include "RichTextEdit.h"

#include <QPainter>
#include <QPaintEvent>
#include <QResizeEvent>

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

void RichTextEdit::clear()
{
	viewport()->update();
}

void RichTextEdit::copy()
{
}

void RichTextEdit::selectAll()
{
}

void RichTextEdit::setZoomPercent(int percent)
{
	const int clamped = qBound(50, percent, 300);
	if( m_zoomPercent == clamped )
		return;
	m_zoomPercent = clamped;
	viewport()->update();
}

void RichTextEdit::paintEvent(QPaintEvent *event)
{
	QPainter p(viewport());
	p.fillRect(event->rect(), palette().base());
}

void RichTextEdit::resizeEvent(QResizeEvent *event)
{
	QAbstractScrollArea::resizeEvent(event);
	viewport()->update();
}
