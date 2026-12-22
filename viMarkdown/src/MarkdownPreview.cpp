#include "MarkdownPreview.h"
#include "MarkdownPreviewInternal.h"
#include "TextDocument.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QDesktopServices>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QImage>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLocale>
#include <QMarginsF>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPageLayout>
#include <QPageSize>
#include <QPagedPaintDevice>
#include <QPainter>
#include <QPointer>
#include <QPrinter>
#include <QResizeEvent>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QSignalBlocker>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextFragment>
#include <QTextFrame>
#include <QTextImageFormat>
#include <QTextList>
#include <QTextTable>
#include <QTimer>
#include <QUrl>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <memory>

using namespace mdpreview;

struct MarkdownPreview::AsyncBuildState {
	TextDocument *srcDoc = nullptr;
	std::weak_ptr<bool> srcDocAlive;
	QStringList lines;
	QVector<int> lineStarts;
	ParseState st;
	int nextLine = 0;
	int nLines = 0;
	int totalSrcChars = 0;
	int prevScroll = 0;
	int maxWInt = 0;
	bool hasPendingCursor = false;
	int pendingSrcPos = 0;
	int pendingSrcAnchor = -1;
};

MarkdownPreview::MarkdownPreview(QWidget *parent)
	: QTextEdit(parent)
{
	setReadOnly(false);
	document()->setUndoRedoEnabled(false);
	setCursorWidth(0);	//	自前の赤カーソル／黒 I ビームを描画する
	viewport()->setMouseTracking(true);
	m_blinkTimer = new QTimer(this);
	m_blinkTimer->setInterval(500);
	connect(m_blinkTimer, &QTimer::timeout, this, [this]() {
		m_caretVisible = !m_caretVisible;
		if( !hasKeisenCursor() && !hasBoxCursor() && !textCursor().hasSelection() ) {
			const QRect r = zoomedCursorRect(textCursor());
			if( r.height() > 0 ) {
				viewport()->update(r.adjusted(-4, -2, 4, 2));
				return;
			}
		}
		viewport()->update();
	});
	m_asyncTimer = new QTimer(this);
	m_asyncTimer->setSingleShot(true);
	m_asyncTimer->setInterval(0);
	connect(m_asyncTimer, &QTimer::timeout, this, &MarkdownPreview::processAsyncChunk);
	connect(this, &QTextEdit::cursorPositionChanged, this, [this]() {
		m_caretVisible = true;
		if( hasFocus() && m_blinkTimer )
			m_blinkTimer->start();
		viewport()->update();
	});
	if( QScrollBar *sb = verticalScrollBar() ) {
		connect(sb, &QScrollBar::rangeChanged, this, [this](int /*min*/, int /*max*/) {
			if( m_inAdjustPageRange )
				return;
			if( m_zoomPercent != 100 || (m_pageLayoutMode && m_pageHeightPx > 0.0) )
				syncZoomScrollBars();
		});
	}
	if( QScrollBar *hb = horizontalScrollBar() ) {
		connect(hb, &QScrollBar::rangeChanged, this, [this](int /*min*/, int /*max*/) {
			if( m_inAdjustPageRange )
				return;
			if( m_zoomPercent != 100 )
				syncZoomScrollBars();
		});
	}
}

MarkdownPreview::~MarkdownPreview()
{
	cancelAsyncBuild();
}

void MarkdownPreview::cancelAsyncBuild()
{
	if( m_asyncTimer )
		m_asyncTimer->stop();
	m_async.reset();
}

void MarkdownPreview::clearDynamicResources()
{
	if( m_dynamicResources.isEmpty() )
		return;
	if( QTextDocument *doc = document() ) {
		for( const QUrl &url : m_dynamicResources )
			doc->addResource(QTextDocument::ImageResource, url, QVariant());
	}
	m_dynamicResources.clear();
}

QPointF MarkdownPreview::viewportToDocPos(const QPointF &vpPos) const
{
	const qreal scrollX = horizontalScrollBar() ? static_cast<qreal>(horizontalScrollBar()->value()) : 0.0;
	const qreal scrollY = verticalScrollBar() ? static_cast<qreal>(verticalScrollBar()->value()) : 0.0;
	const qreal z = zoomScale();
	return QPointF((vpPos.x() + scrollX) / z, (vpPos.y() + scrollY) / z);
}

QPointF MarkdownPreview::docToViewportPos(const QPointF &docPt) const
{
	const qreal scrollX = horizontalScrollBar() ? static_cast<qreal>(horizontalScrollBar()->value()) : 0.0;
	const qreal scrollY = verticalScrollBar() ? static_cast<qreal>(verticalScrollBar()->value()) : 0.0;
	const qreal z = zoomScale();
	return QPointF(docPt.x() * z - scrollX, docPt.y() * z - scrollY);
}

QMouseEvent MarkdownPreview::makeDocMappedMouseEvent(const QMouseEvent *event) const
{
	const qreal scrollX = horizontalScrollBar() ? static_cast<qreal>(horizontalScrollBar()->value()) : 0.0;
	const qreal scrollY = verticalScrollBar() ? static_cast<qreal>(verticalScrollBar()->value()) : 0.0;
	const QPointF docPt = viewportToDocPos(event->position());
	const QPointF mappedLocal(docPt.x() - scrollX, docPt.y() - scrollY);
	return QMouseEvent(
		event->type(),
		mappedLocal,
		event->scenePosition(),
		event->globalPosition(),
		event->button(),
		event->buttons(),
		event->modifiers(),
		event->pointingDevice());
}

QString MarkdownPreview::zoomedAnchorAt(const QPoint &vpPos) const
{
	if( m_zoomPercent == 100 )
		return anchorAt(vpPos);
	QAbstractTextDocumentLayout *layout = document() ? document()->documentLayout() : nullptr;
	return layout ? layout->anchorAt(viewportToDocPos(vpPos)) : QString();
}

QTextCursor MarkdownPreview::zoomedCursorForPosition(const QPoint &vpPos) const
{
	if( m_zoomPercent == 100 )
		return cursorForPosition(vpPos);
	QTextDocument *doc = document();
	QAbstractTextDocumentLayout *layout = doc ? doc->documentLayout() : nullptr;
	int pos = layout ? layout->hitTest(viewportToDocPos(vpPos), Qt::FuzzyHit) : 0;
	if( pos < 0 )
		pos = 0;
	QTextCursor c(doc);
	if( doc )
		c.setPosition(qBound(0, pos, qMax(0, doc->characterCount() - 1)));
	return c;
}

QRect MarkdownPreview::zoomedCursorRect(const QTextCursor &cur) const
{
	if( m_zoomPercent == 100 )
		return cursorRect(cur);
	QTextDocument *doc = document();
	QAbstractTextDocumentLayout *layout = doc ? doc->documentLayout() : nullptr;
	if( !doc || !layout )
		return QRect();
	const QTextBlock blk = cur.block();
	if( !blk.isValid() )
		return QRect();
	const QRectF br = layout->blockBoundingRect(blk);
	const int rel = cur.position() - blk.position();
	QTextLayout *tl = blk.layout();
	const QTextLine line = tl ? tl->lineForTextPosition(rel) : QTextLine();
	const qreal dx = br.left() + (line.isValid() ? line.cursorToX(rel) : 0.0);
	const qreal dy = br.top() + (line.isValid() ? line.y() : 0.0);
	const qreal dh = (line.isValid() && line.height() > 0.0) ? line.height() : qMax(12.0, br.height());
	const qreal z = zoomScale();
	const QPointF vp = docToViewportPos(QPointF(dx, dy));
	return QRect(qRound(vp.x()), qRound(vp.y()), 1, qMax(4, qRound(dh * z)));
}

void MarkdownPreview::mouseMoveEvent(QMouseEvent *event)
{
	const QString href = zoomedAnchorAt(event->pos());
	viewport()->setCursor(href.isEmpty() ? Qt::IBeamCursor : Qt::PointingHandCursor);
	if( href != m_hoveredAnchor ) {
		m_hoveredAnchor = href;
		if( m_onLinkHovered )
			m_onLinkHovered(href);
	}
	if( m_zoomPercent != 100 ) {
		QMouseEvent mapped = makeDocMappedMouseEvent(event);
		QTextEdit::mouseMoveEvent(&mapped);
		return;
	}
	QTextEdit::mouseMoveEvent(event);
}

void MarkdownPreview::leaveEvent(QEvent *event)
{
	if( !m_hoveredAnchor.isEmpty() ) {
		m_hoveredAnchor.clear();
		if( m_onLinkHovered )
			m_onLinkHovered(QString());
	}
	QTextEdit::leaveEvent(event);
}

void MarkdownPreview::mousePressEvent(QMouseEvent *event)
{
	m_clampedPrvPos = -1;
	m_clampedSrcPos = -1;
	m_pressedAnchor.clear();
	m_pressedCheckbox = false;
	m_pressedKeisen = false;
	m_pressedBox = false;
	if( event->button() == Qt::LeftButton ) {
		//	罫線ブロック画像内クリック：仮想カーソルを行・列へ設定してエディタと同期
		for( int idx = 0; idx < m_keisenBlocks.size(); ++idx ) {
			const KeisenBlockInfo &kb = m_keisenBlocks[idx];
			const QRectF r = keisenImageViewportRect(kb);
			if( !r.isValid() || !r.contains(event->pos()) )
				continue;
			const qreal scaleX = (kb.imgWidth > 0) ? (r.width() / kb.imgWidth) : 1.0;
			const qreal scaleY = (kb.imgHeight > 0) ? (r.height() / kb.imgHeight) : 1.0;
			const qreal lx = (scaleX > 0.0) ? ((event->pos().x() - r.left()) / scaleX) : 0.0;
			const qreal ly = (scaleY > 0.0) ? ((event->pos().y() - r.top()) / scaleY) : 0.0;
			const int row = qBound(0, static_cast<int>(ly / qMax(1, kb.lineHeight)), static_cast<int>(kb.lineCharX.size()) - 1);
			const QVector<int> &xs = kb.lineCharX[row];
			int bestCol = 0;
			qreal bestDist = 1e18;
			for( int c = 0; c < xs.size(); ++c ) {
				const qreal d = qAbs(lx - xs[c]);
				if( d < bestDist ) {
					bestDist = d;
					bestCol = c;
				}
			}
			clearBoxCursor();
			m_keisenCursorBlockIdx = idx;
			m_keisenCursorRow = row;
			m_keisenCursorCol = bestCol;
			m_keisenCursorSrcPos = kb.lineStartSrcPos[row] + bestCol;
			m_pressedKeisen = true;
			setFocus(Qt::MouseFocusReason);
			{
				const QSignalBlocker blocker(this);
				const QSignalBlocker sbBlocker(verticalScrollBar());
				QTextCursor cur = textCursor();
				cur.setPosition(qBound(0, kb.prvPos, qMax(0, document()->characterCount() - 1)));
				setTextCursor(cur);
			}
			m_caretVisible = true;
			if( m_blinkTimer )
				m_blinkTimer->start();
			viewport()->update();
			emit cursorPositionChanged();
			event->accept();
			return;
		}
		clearKeisenCursor();

		//	BOX 画像内クリック：boxDoc のレイアウトでヒットテストし仮想カーソルを設定してエディタと同期
		for( int idx = 0; idx < m_boxBlocks.size(); ++idx ) {
			const BoxBlockInfo &bb = m_boxBlocks[idx];
			if( !bb.boxDoc || bb.syncSpans.isEmpty() )
				continue;
			const QRectF r = boxImageViewportRect(bb);
			if( !r.isValid() || !r.contains(event->pos()) )
				continue;
			const qreal scaleX = (bb.logW > 0.0) ? (r.width() / bb.logW) : 1.0;
			const qreal scaleY = (bb.logH > 0.0) ? (r.height() / bb.logH) : 1.0;
			const qreal lx = (scaleX > 0.0) ? ((event->pos().x() - r.left()) / scaleX) : 0.0;
			const qreal ly = (scaleY > 0.0) ? ((event->pos().y() - r.top()) / scaleY) : 0.0;
			QAbstractTextDocumentLayout *bl = bb.boxDoc->documentLayout();
			//	BOX 内のチェックボックスマーククリック判定
			if( bl ) {
				for( QTextBlock b = bb.boxDoc->begin(); b.isValid(); b = b.next() ) {
					if( b.userState() != kBlockCheckbox )
						continue;
					if( !b.blockFormat().hasProperty(kPropBoxSrcLine) )
						continue;
					const QRectF bRect = bl->blockBoundingRect(b);
					if( !bRect.isValid() )
						continue;
					qreal textLeft = bRect.left();
					qreal lineTop = bRect.top();
					qreal lineBot = bRect.bottom();
					if( QTextLayout *tl = b.layout(); tl && tl->lineCount() > 0 ) {
						const QTextLine line0 = tl->lineAt(0);
						textLeft = bRect.left() + line0.cursorToX(0);
						lineTop = bRect.top() + line0.y();
						lineBot = lineTop + line0.height();
					}
					if( ly >= lineTop && ly <= lineBot && lx >= textLeft - 40.0 && lx <= textLeft + 4.0 ) {
						const int srcLine = b.blockFormat().intProperty(kPropBoxSrcLine);
						const bool newChecked = (b.blockFormat().marker() != QTextBlockFormat::MarkerType::Checked);
						m_pressedCheckbox = true;
						if( srcLine >= 0 && m_onCheckboxToggled )
							m_onCheckboxToggled(srcLine, newChecked);
						event->accept();
						return;
					}
				}
			}
			int docPos = bl ? bl->hitTest(QPointF(lx, ly), Qt::FuzzyHit) : 0;
			const int maxValidDocPos = bb.syncSpans.last().prvPos + bb.syncSpans.last().len;
			if( docPos < 0 )
				docPos = 0;
			docPos = qBound(0, docPos, qMin(maxValidDocPos, qMax(0, bb.boxDoc->characterCount() - 1)));

			auto it = std::upper_bound(bb.syncSpans.begin(), bb.syncSpans.end(), docPos,
				[](int pos, const SyncSpan &s) { return pos < s.prvPos; });
			int srcPos = bb.startSrcPos;
			if( it == bb.syncSpans.begin() ) {
				srcPos = bb.syncSpans.front().srcPos;
			} else {
				const SyncSpan &prev = *(it - 1);
				if( docPos <= prev.prvPos + prev.len )
					srcPos = prev.srcPos + (docPos - prev.prvPos);
				else if( it != bb.syncSpans.end() )
					srcPos = it->srcPos;
				else
					srcPos = prev.srcPos + prev.len;
			}

			m_boxCursorBlockIdx = idx;
			m_boxCursorDocPos = docPos;
			m_boxCursorSrcPos = srcPos;
			m_pressedBox = true;
			setFocus(Qt::MouseFocusReason);
			{
				const QSignalBlocker blocker(this);
				const QSignalBlocker sbBlocker(verticalScrollBar());
				QTextCursor cur = textCursor();
				cur.setPosition(qBound(0, bb.prvPos, qMax(0, document()->characterCount() - 1)));
				setTextCursor(cur);
			}
			m_caretVisible = true;
			if( m_blinkTimer )
				m_blinkTimer->start();
			viewport()->update();
			emit cursorPositionChanged();
			event->accept();
			return;
		}
		clearBoxCursor();
		QTextCursor cur = zoomedCursorForPosition(event->pos());
		QTextBlock block = cur.block();
		if( block.isValid() && block.userState() == kBlockCheckbox ) {
			QTextCursor startCur(block);
			const QRect startRect = zoomedCursorRect(startCur);
			const int x = event->pos().x();
			const int y = event->pos().y();
			const int hitLeft = qRound(32.0 * zoomScale());
			if( y >= startRect.top() && y <= startRect.bottom()
				&& x >= startRect.left() - hitLeft && x <= startRect.left() + 2 ) {
				const int bn = block.blockNumber();
				const int srcLine = (bn >= 0 && bn < m_blockToSrcLine.size()) ? m_blockToSrcLine[bn] : -1;
				const bool newChecked = (block.blockFormat().marker() != QTextBlockFormat::MarkerType::Checked);
				m_pressedCheckbox = true;
				if( srcLine >= 0 && m_onCheckboxToggled )
					m_onCheckboxToggled(srcLine, newChecked);
				event->accept();
				return;
			}
		}
		m_pressedAnchor = zoomedAnchorAt(event->pos());
		m_pressPos = event->pos();
	}
	if( m_zoomPercent != 100 ) {
		QMouseEvent mapped = makeDocMappedMouseEvent(event);
		QTextEdit::mousePressEvent(&mapped);
		return;
	}
	QTextEdit::mousePressEvent(event);
}

void MarkdownPreview::mouseDoubleClickEvent(QMouseEvent *event)
{
	if( m_zoomPercent != 100 ) {
		QMouseEvent mapped = makeDocMappedMouseEvent(event);
		QTextEdit::mouseDoubleClickEvent(&mapped);
		return;
	}
	QTextEdit::mouseDoubleClickEvent(event);
}

void MarkdownPreview::mouseReleaseEvent(QMouseEvent *event)
{
	if( m_pressedKeisen && event->button() == Qt::LeftButton ) {
		m_pressedKeisen = false;
		event->accept();
		return;
	}
	if( m_pressedBox && event->button() == Qt::LeftButton ) {
		m_pressedBox = false;
		event->accept();
		return;
	}
	if( m_pressedCheckbox && event->button() == Qt::LeftButton ) {
		m_pressedCheckbox = false;
		event->accept();
		return;
	}
	if( m_zoomPercent != 100 ) {
		QMouseEvent mapped = makeDocMappedMouseEvent(event);
		QTextEdit::mouseReleaseEvent(&mapped);
	} else {
		QTextEdit::mouseReleaseEvent(event);
	}
	if( event->button() == Qt::LeftButton && !m_pressedAnchor.isEmpty() ) {
		const QString href = m_pressedAnchor;
		m_pressedAnchor.clear();
		if( !textCursor().hasSelection()
			&& (event->pos() - m_pressPos).manhattanLength() <= QApplication::startDragDistance()
			&& zoomedAnchorAt(event->pos()) == href ) {
			if( href.startsWith(QChar('#')) ) {
				jumpToHeadingAnchor(href.mid(1));
			} else {
				QUrl url(href);
				if( url.isRelative() && document() && document()->baseUrl().isValid() )
					url = document()->baseUrl().resolved(url);
				QDesktopServices::openUrl(url);
			}
		}
	}
}

void MarkdownPreview::wheelEvent(QWheelEvent *event)
{
	const Qt::KeyboardModifiers mods = event->modifiers();
	if( (mods & Qt::ControlModifier) != 0 ) {
		const int delta = (event->angleDelta().y() != 0) ? event->angleDelta().y() : event->angleDelta().x();
		if( (mods & Qt::ShiftModifier) != 0 ) {
			if( delta != 0 && m_onFontSizeChange )
				m_onFontSizeChange(delta > 0 ? 1 : -1);
		} else {
			if( delta != 0 && m_onZoomChange )
				m_onZoomChange(delta > 0 ? 10 : -10);
		}
		event->accept();
		return;
	}
	QTextEdit::wheelEvent(event);
}

void MarkdownPreview::resizeEvent(QResizeEvent *event)
{
	QTextEdit::resizeEvent(event);
	updatePageCenterMargins();
	if( m_pageLayoutMode && m_pageWidthPx > 0.0 && m_pageHeightPx > 0.0 ) {
		//	QTextEdit::resizeEvent 内の relayoutDocument() が setTextWidth() で pageSize.height を -1 に戻すため即座に復元する
		if( QTextDocument *doc = document() ) {
			if( doc->pageSize() != QSizeF(m_pageWidthPx, m_pageHeightPx) )
				doc->setPageSize(QSizeF(m_pageWidthPx, m_pageHeightPx));
		}
		if( !m_inSyncPageScrollBar )
			scheduleSyncPageScrollBar();
	}
	updateImageSizes();
	if( m_zoomPercent != 100 )
		syncZoomScrollBars();
	if( QTextDocument *doc = document() ) {
		const QSignalBlocker selfBlocker(this);
		updateTableCaptionAlignments(doc);
		doc->setModified(false);
	}
}

void MarkdownPreview::changeEvent(QEvent *event)
{
	QTextEdit::changeEvent(event);
	if( m_pageLayoutMode && m_pageWidthPx > 0.0 && m_pageHeightPx > 0.0
		&& event && (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) )
	{
		if( QTextDocument *doc = document() ) {
			if( doc->pageSize() != QSizeF(m_pageWidthPx, m_pageHeightPx) )
				doc->setPageSize(QSizeF(m_pageWidthPx, m_pageHeightPx));
		}
		if( !m_inSyncPageScrollBar )
			scheduleSyncPageScrollBar();
	}
}

void MarkdownPreview::focusInEvent(QFocusEvent *event)
{
	QTextEdit::focusInEvent(event);
	m_caretVisible = true;
	if( m_blinkTimer )
		m_blinkTimer->start();
	viewport()->update();
}

void MarkdownPreview::focusOutEvent(QFocusEvent *event)
{
	QTextEdit::focusOutEvent(event);
	if( m_blinkTimer )
		m_blinkTimer->stop();
	m_caretVisible = true;
	viewport()->update();
}

void MarkdownPreview::cutToSource()
{
	if( !m_onEdit ) {
		QTextEdit::cut();
		return;
	}
	const QTextCursor pc = textCursor();
	if( !pc.hasSelection() )
		return;
	QString sel = pc.selectedText();
	sel.replace(QChar::ParagraphSeparator, QChar('\n'));
	QApplication::clipboard()->setText(sel);
	const int srcStart = prvToSrcPos(pc.selectionStart(), false);
	const int srcEnd = prvToSrcPos(pc.selectionEnd(), true);
	m_onEdit(srcStart, srcEnd, QString());
}

void MarkdownPreview::pasteToSource()
{
	if( !m_onEdit ) {
		QTextEdit::paste();
		return;
	}
	QString text = QApplication::clipboard()->text();
	if( text.isEmpty() )
		return;
	text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	text.replace(QChar('\r'), QChar('\n'));
	const QTextCursor pc = textCursor();
	const int srcStart = pc.hasSelection() ? prvToSrcPos(pc.selectionStart(), false) : cursorSrcPos(pc);
	const int srcEnd = pc.hasSelection() ? prvToSrcPos(pc.selectionEnd(), true) : srcStart;
	m_onEdit(srcStart, srcEnd, text);
}

void MarkdownPreview::keyPressEvent(QKeyEvent *event)
{
	if( !m_onEdit ) {
		QTextEdit::keyPressEvent(event);
		return;
	}

	const bool ctrl = (event->modifiers() & Qt::ControlModifier) != 0;
	const bool alt = (event->modifiers() & Qt::AltModifier) != 0;
	const bool shift = (event->modifiers() & Qt::ShiftModifier) != 0;

	if( ctrl && !alt ) {
		if( !shift && event->key() == Qt::Key_0 && m_onZoomChange ) {
			m_onZoomChange(0);
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Z ) {
			if( m_onUndoRedo ) m_onUndoRedo(shift);
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Y ) {
			if( m_onUndoRedo ) m_onUndoRedo(true);
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_X ) {
			cutToSource();
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_V ) {
			pasteToSource();
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Backspace || event->key() == Qt::Key_Delete
			|| event->key() == Qt::Key_Tab || event->key() == Qt::Key_Backtab ) {
			event->accept();
			return;
		}
		//	Ctrl+C / Ctrl+A / Ctrl+矢印 などは QTextEdit に任せる
		QTextEdit::keyPressEvent(event);
		return;
	}
	if( shift && !ctrl && !alt ) {
		if( event->key() == Qt::Key_Insert ) {
			pasteToSource();
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Delete ) {
			cutToSource();
			event->accept();
			return;
		}
	}
	if( event->key() == Qt::Key_Tab || event->key() == Qt::Key_Backtab ) {
		event->accept();
		return;
	}

	//	罫線ブロック内の仮想カーソル移動・直接編集
	if( hasKeisenCursor() ) {
		const KeisenBlockInfo &kb = m_keisenBlocks[m_keisenCursorBlockIdx];
		const int nRows = static_cast<int>(kb.lineCharX.size());
		const int curRowLen = static_cast<int>(kb.lineCharX[m_keisenCursorRow].size()) - 1;
		auto moveKeisenTo = [&](int newRow, int newCol) {
			m_keisenCursorRow = newRow;
			m_keisenCursorCol = newCol;
			m_keisenCursorSrcPos = kb.lineStartSrcPos[newRow] + newCol;
			m_caretVisible = true;
			if( m_blinkTimer )
				m_blinkTimer->start();
			viewport()->update();
			emit cursorPositionChanged();
		};
		auto findClosestCol = [&](int targetRow, int targetX) -> int {
			const QVector<int> &xs = kb.lineCharX[targetRow];
			int bestCol = 0;
			int bestDist = 1 << 30;
			for( int c = 0; c < xs.size(); ++c ) {
				const int d = qAbs(xs[c] - targetX);
				if( d < bestDist ) {
					bestDist = d;
					bestCol = c;
				}
			}
			return bestCol;
		};
		auto exitKeisenToPrvPos = [&](int targetPrvPos, QTextCursor::MoveOperation stepOp = QTextCursor::NoMove) {
			const int maxPos = document() ? qMax(0, document()->characterCount() - 1) : 0;
			clearKeisenCursor();
			QTextCursor cur = textCursor();
			cur.setPosition(qBound(0, targetPrvPos, maxPos));
			if( stepOp != QTextCursor::NoMove )
				cur.movePosition(stepOp);
			setTextCursor(cur);
			viewport()->update();
		};

		if( event->key() == Qt::Key_Left ) {
			if( m_keisenCursorCol > 0 ) {
				moveKeisenTo(m_keisenCursorRow, m_keisenCursorCol - 1);
			} else if( m_keisenCursorRow > 0 ) {
				const int prevLen = static_cast<int>(kb.lineCharX[m_keisenCursorRow - 1].size()) - 1;
				moveKeisenTo(m_keisenCursorRow - 1, prevLen);
			} else {
				exitKeisenToPrvPos(kb.prvPos, QTextCursor::PreviousCharacter);
			}
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Right ) {
			if( m_keisenCursorCol < curRowLen ) {
				moveKeisenTo(m_keisenCursorRow, m_keisenCursorCol + 1);
			} else if( m_keisenCursorRow + 1 < nRows ) {
				moveKeisenTo(m_keisenCursorRow + 1, 0);
			} else {
				exitKeisenToPrvPos(kb.prvPos + 1);
			}
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Up ) {
			if( m_keisenCursorRow > 0 ) {
				const int curX = kb.lineCharX[m_keisenCursorRow][m_keisenCursorCol];
				moveKeisenTo(m_keisenCursorRow - 1, findClosestCol(m_keisenCursorRow - 1, curX));
			} else {
				exitKeisenToPrvPos(kb.prvPos, QTextCursor::Up);
			}
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Down ) {
			if( m_keisenCursorRow + 1 < nRows ) {
				const int curX = kb.lineCharX[m_keisenCursorRow][m_keisenCursorCol];
				moveKeisenTo(m_keisenCursorRow + 1, findClosestCol(m_keisenCursorRow + 1, curX));
			} else {
				exitKeisenToPrvPos(kb.prvPos + 1, QTextCursor::Down);
			}
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Home ) {
			moveKeisenTo(m_keisenCursorRow, 0);
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_End ) {
			moveKeisenTo(m_keisenCursorRow, curRowLen);
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Backspace ) {
			if( m_keisenCursorCol > 0 || m_keisenCursorRow > 0 ) {
				if( m_keisenCursorSrcPos > 0 )
					m_onEdit(m_keisenCursorSrcPos - 1, m_keisenCursorSrcPos, QString());
			}
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Delete ) {
			if( m_keisenCursorCol < curRowLen || m_keisenCursorRow + 1 < nRows )
				m_onEdit(m_keisenCursorSrcPos, m_keisenCursorSrcPos + 1, QString());
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ) {
			m_onEdit(m_keisenCursorSrcPos, m_keisenCursorSrcPos, QStringLiteral("\n"));
			event->accept();
			return;
		}
		const QString ktxt = event->text();
		if( !ctrl && !alt && !ktxt.isEmpty() && ktxt[0] >= QChar(0x20) && ktxt[0] != QChar(0x7f) ) {
			m_onEdit(m_keisenCursorSrcPos, m_keisenCursorSrcPos, ktxt);
			event->accept();
			return;
		}
		clearKeisenCursor();
	}

	//	BOX ブロック内の仮想カーソル移動・直接編集
	if( hasBoxCursor() ) {
		const BoxBlockInfo &bb = m_boxBlocks[m_boxCursorBlockIdx];
		QTextDocument *bdoc = bb.boxDoc.get();
		const int maxDocPos = qMin(
			bb.syncSpans.isEmpty() ? 0 : (bb.syncSpans.last().prvPos + bb.syncSpans.last().len),
			qMax(0, bdoc->characterCount() - 1));
		auto boxDocPosToSrc = [&](int docPos) -> int {
			if( bb.syncSpans.isEmpty() )
				return bb.startSrcPos;
			auto it = std::upper_bound(bb.syncSpans.begin(), bb.syncSpans.end(), docPos,
				[](int pos, const SyncSpan &s) { return pos < s.prvPos; });
			if( it == bb.syncSpans.begin() )
				return bb.syncSpans.front().srcPos;
			const SyncSpan &prev = *(it - 1);
			if( prev.prvPos == docPos && (it - 1) != bb.syncSpans.begin() ) {
				const SyncSpan &before = *(it - 2);
				if( before.len > 0 && before.prvPos + before.len == docPos && before.depth > prev.depth )
					return before.srcPos + before.len;
			}
			if( docPos <= prev.prvPos + prev.len )
				return prev.srcPos + (docPos - prev.prvPos);
			if( it != bb.syncSpans.end() )
				return it->srcPos;
			return prev.srcPos + prev.len;
		};
		auto isArrowCellBlock = [](const QTextBlock &blk) -> bool {
			return blk.isValid() && blk.text() == QStringLiteral("\u2192");
		};
		auto moveBoxToDocPos = [&](int newDocPos) {
			m_boxCursorDocPos = qBound(0, newDocPos, maxDocPos);
			m_boxCursorSrcPos = boxDocPosToSrc(m_boxCursorDocPos);
			m_caretVisible = true;
			if( m_blinkTimer )
				m_blinkTimer->start();
			viewport()->update();
			emit cursorPositionChanged();
		};
		auto exitBoxToPrvPos = [&](int targetPrvPos, QTextCursor::MoveOperation stepOp = QTextCursor::NoMove) {
			const int maxPos = document() ? qMax(0, document()->characterCount() - 1) : 0;
			clearBoxCursor();
			QTextCursor cur = textCursor();
			cur.setPosition(qBound(0, targetPrvPos, maxPos));
			if( stepOp != QTextCursor::NoMove )
				cur.movePosition(stepOp);
			setTextCursor(cur);
			viewport()->update();
		};

		if( event->key() == Qt::Key_Left ) {
			QTextCursor bc(bdoc);
			bc.setPosition(m_boxCursorDocPos);
			bool moved = false;
			while( bc.movePosition(QTextCursor::PreviousCharacter) ) {
				if( !isArrowCellBlock(bc.block()) ) {
					moved = true;
					break;
				}
			}
			if( moved )
				moveBoxToDocPos(bc.position());
			else
				exitBoxToPrvPos(bb.prvPos, QTextCursor::PreviousCharacter);
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Right ) {
			QTextCursor bc(bdoc);
			bc.setPosition(m_boxCursorDocPos);
			bool moved = false;
			while( bc.movePosition(QTextCursor::NextCharacter) && bc.position() <= maxDocPos ) {
				if( !isArrowCellBlock(bc.block()) ) {
					moved = true;
					break;
				}
			}
			if( moved )
				moveBoxToDocPos(bc.position());
			else
				exitBoxToPrvPos(bb.prvPos + 1);
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Up || event->key() == Qt::Key_Down ) {
			const bool goUp = (event->key() == Qt::Key_Up);
			QAbstractTextDocumentLayout *bl = bdoc->documentLayout();
			const QTextBlock curBlk = bdoc->findBlock(m_boxCursorDocPos);
			if( bl && curBlk.isValid() ) {
				const QRectF br = bl->blockBoundingRect(curBlk);
				const int rel = m_boxCursorDocPos - curBlk.position();
				QTextLayout *tl = curBlk.layout();
				const QTextLine line = tl ? tl->lineForTextPosition(rel) : QTextLine();
				const qreal lx = br.left() + (line.isValid() ? line.cursorToX(rel) : 0.0);
				const qreal ly = br.top() + (line.isValid() ? line.y() : 0.0);
				const qreal lh = (line.isValid() && line.height() > 0.0) ? line.height() : qMax(12.0, br.height());
				const qreal curLineTop = ly;
				const qreal curLineBot = ly + lh;
				const qreal step = qMax(4.0, lh * 0.5);
				int foundPos = -1;
				for( qreal probeY = goUp ? (curLineTop - step) : (curLineBot + step);
					goUp ? (probeY >= 0.0) : (probeY <= bb.logH);
					probeY += goUp ? -step : step )
				{
					const int hit = bl->hitTest(QPointF(lx, probeY), Qt::FuzzyHit);
					if( hit < 0 || hit > maxDocPos )
						continue;
					const QTextBlock hb = bdoc->findBlock(hit);
					if( !hb.isValid() || isArrowCellBlock(hb) )
						continue;
					const QRectF hbr = bl->blockBoundingRect(hb);
					const int hrel = hit - hb.position();
					QTextLayout *htl = hb.layout();
					const QTextLine hline = htl ? htl->lineForTextPosition(hrel) : QTextLine();
					const qreal hTop = hbr.top() + (hline.isValid() ? hline.y() : 0.0);
					if( goUp ? (hTop < curLineTop - 1.0) : (hTop > curLineTop + 1.0) ) {
						foundPos = hit;
						break;
					}
				}
				if( foundPos >= 0 )
					moveBoxToDocPos(foundPos);
				else
					exitBoxToPrvPos(goUp ? bb.prvPos : (bb.prvPos + 1), goUp ? QTextCursor::Up : QTextCursor::Down);
			} else {
				exitBoxToPrvPos(goUp ? bb.prvPos : (bb.prvPos + 1), goUp ? QTextCursor::Up : QTextCursor::Down);
			}
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Home ) {
			QTextCursor bc(bdoc);
			bc.setPosition(m_boxCursorDocPos);
			bc.movePosition(QTextCursor::StartOfLine);
			moveBoxToDocPos(bc.position());
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_End ) {
			QTextCursor bc(bdoc);
			bc.setPosition(m_boxCursorDocPos);
			bc.movePosition(QTextCursor::EndOfLine);
			moveBoxToDocPos(qMin(bc.position(), maxDocPos));
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Backspace ) {
			QTextCursor prev(bdoc);
			prev.setPosition(m_boxCursorDocPos);
			if( prev.movePosition(QTextCursor::PreviousCharacter) ) {
				const int srcEnd = m_boxCursorSrcPos;
				int srcStart = boxDocPosToSrc(prev.position());
				if( srcStart >= srcEnd && srcEnd > bb.startSrcPos )
					srcStart = srcEnd - 1;
				if( srcStart >= bb.startSrcPos && srcStart < srcEnd && (srcEnd - srcStart) <= 4 )
					m_onEdit(srcStart, srcEnd, QString());
			}
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Delete ) {
			QTextCursor next(bdoc);
			next.setPosition(m_boxCursorDocPos);
			if( next.movePosition(QTextCursor::NextCharacter) && next.position() <= maxDocPos ) {
				const int srcStart = m_boxCursorSrcPos;
				int srcEnd = boxDocPosToSrc(next.position());
				if( srcEnd <= srcStart )
					srcEnd = srcStart + 1;
				if( srcEnd <= bb.endSrcPos && srcStart < srcEnd && (srcEnd - srcStart) <= 4 )
					m_onEdit(srcStart, srcEnd, QString());
			}
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ) {
			m_onEdit(m_boxCursorSrcPos, m_boxCursorSrcPos, QStringLiteral("\n"));
			event->accept();
			return;
		}
		const QString ktxt = event->text();
		if( !ctrl && !alt && !ktxt.isEmpty() && ktxt[0] >= QChar(0x20) && ktxt[0] != QChar(0x7f) ) {
			m_onEdit(m_boxCursorSrcPos, m_boxCursorSrcPos, ktxt);
			event->accept();
			return;
		}
		clearBoxCursor();
	}

	const QTextCursor pc = textCursor();
	auto isPastSyncRange = [&](int prvPos) -> bool {
		if( m_syncSpans.isEmpty() )
			return false;
		const SyncSpan &last = m_syncSpans.last();
		return prvPos > last.prvPos + last.len;
	};
	auto deleteRange = [&](int delPrvStart, int delPrvEnd, int srcStart, int srcEnd) {
		if( document() && pc.currentTable() ) {
			QTextCursor endCur(document());
			endCur.setPosition(delPrvEnd);
			if( endCur.atBlockEnd() && endCur.block() == document()->findBlock(delPrvStart) ) {
				const int blkStart = endCur.block().position();
				int nSpaces = 0;
				while( delPrvStart - nSpaces > blkStart
					&& document()->characterAt(delPrvStart - nSpaces - 1) == QChar(' ') )
				{
					++nSpaces;
				}
				if( nSpaces > 0 ) {
					const int spaceSrcStart = prvToSrcPos(delPrvStart - nSpaces);
					if( srcStart - spaceSrcStart == nSpaces ) {
						m_onEdit(spaceSrcStart, srcEnd, QStringLiteral("&nbsp;").repeated(nSpaces));
						return;
					}
				}
			}
		}
		m_onEdit(srcStart, srcEnd, QString());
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
	if( event->key() == Qt::Key_Backspace ) {
		if( pc.hasSelection() ) {
			if( !isPastSyncRange(pc.selectionStart()) )
				deleteRange(pc.selectionStart(), pc.selectionEnd(), prvToSrcPos(pc.selectionStart(), false), prvToSrcPos(pc.selectionEnd(), true));
		} else if( pc.position() > 0 && !isPastSyncRange(pc.position()) ) {
			QTextCursor prevCur = pc;
			prevCur.movePosition(QTextCursor::PreviousCharacter);
			const int prevPrv = prevCur.position();
			const int srcEnd = cursorSrcPos(pc);
			const int prevSrc = prvToSrcPos(prevPrv, false);
			const int entLen = document() ? expectedEntityLen(document()->characterAt(prevPrv)) : 0;
			const bool isEntity = (entLen > 0 && srcEnd >= entLen && (srcEnd - prevSrc) >= entLen);
			int srcStart = isEntity
				? (srcEnd - entLen)
				: ((m_clampedPrvPos >= 0 && pc.position() == m_clampedPrvPos && m_clampedSrcPos > 0)
					? (m_clampedSrcPos - 1)
					: prevSrc);
			if( srcStart >= srcEnd && srcEnd > 0 )
				srcStart = srcEnd - 1;
			//	1文字削除でリンクURLや画像記法等の構文を広範囲に跨ぐ誤削除を防止（HTML実体参照は許可）
			if( srcStart < srcEnd && ((srcEnd - srcStart) <= 4 || isEntity) )
				deleteRange(prevPrv, pc.position(), srcStart, srcEnd);
		}
		event->accept();
		return;
	}
	if( event->key() == Qt::Key_Delete ) {
		if( pc.hasSelection() ) {
			if( !isPastSyncRange(pc.selectionStart()) )
				deleteRange(pc.selectionStart(), pc.selectionEnd(), prvToSrcPos(pc.selectionStart(), false), prvToSrcPos(pc.selectionEnd(), true));
		} else if( document() && pc.position() < document()->characterCount() - 1 && !isPastSyncRange(pc.position()) ) {
			QTextCursor nextCur = pc;
			nextCur.movePosition(QTextCursor::NextCharacter);
			const int nextPrv = nextCur.position();
			const int srcStart = (!hasKeisenCursor() && !hasBoxCursor()
				&& !(m_clampedPrvPos >= 0 && pc.position() == m_clampedPrvPos && m_clampedSrcPos >= 0))
				? prvToSrcPos(pc.position(), false)
				: cursorSrcPos(pc);
			int srcEnd = prvToSrcPos(nextPrv, true);
			const int entLen = expectedEntityLen(document()->characterAt(pc.position()));
			const bool isEntity = (entLen > 0 && (srcEnd - srcStart) >= entLen);
			if( isEntity )
				srcEnd = srcStart + entLen;
			if( srcEnd <= srcStart )
				srcEnd = srcStart + 1;
			if( (srcEnd - srcStart) <= 4 || isEntity )
				deleteRange(pc.position(), nextPrv, srcStart, srcEnd);
		}
		event->accept();
		return;
	}
	if( event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ) {
		const int srcStart = pc.hasSelection() ? prvToSrcPos(pc.selectionStart(), false) : cursorSrcPos(pc);
		const int srcEnd = pc.hasSelection() ? prvToSrcPos(pc.selectionEnd(), true) : srcStart;
		m_onEdit(srcStart, srcEnd, QStringLiteral("\n"));
		event->accept();
		return;
	}

	const QString txt = event->text();
	if( !ctrl && !alt && !txt.isEmpty() && txt[0] >= QChar(0x20) && txt[0] != QChar(0x7f) ) {
		if( !pc.hasSelection() && pc.currentTable() && pc.atBlockEnd() ) {
			const int srcPos = cursorSrcPos(pc);
			if( txt == QStringLiteral(" ") ) {
				//	表セル末尾の Space は &nbsp; として挿入し、プレビュー上で空白を可視化する
				m_onEdit(srcPos, srcPos, QStringLiteral("&nbsp;"));
				event->accept();
				return;
			}
			//	直前に末尾 &nbsp; がある場合、別文字の入力時に通常の半角スペースへ戻してから挿入する
			int nNbsp = 0;
			int checkPrv = pc.position();
			int curSrc = srcPos;
			while( document() && checkPrv > 0 && document()->characterAt(checkPrv - 1) == QChar(0x00A0)
				&& curSrc >= 6 && (curSrc - prvToSrcPos(checkPrv - 1)) >= 6 )
			{
				++nNbsp;
				--checkPrv;
				curSrc -= 6;
			}
			if( nNbsp > 0 ) {
				m_onEdit(curSrc, srcPos, QString(nNbsp, QChar(' ')) + txt);
				event->accept();
				return;
			}
		}
		const int srcStart = pc.hasSelection() ? prvToSrcPos(pc.selectionStart(), false) : cursorSrcPos(pc);
		const int srcEnd = pc.hasSelection() ? prvToSrcPos(pc.selectionEnd(), true) : srcStart;
		m_onEdit(srcStart, srcEnd, txt);
		event->accept();
		return;
	}

	m_clampedPrvPos = -1;
	m_clampedSrcPos = -1;
	QTextEdit::keyPressEvent(event);
}

void MarkdownPreview::contextMenuEvent(QContextMenuEvent *event)
{
	if( !m_onEdit ) {
		QTextEdit::contextMenuEvent(event);
		return;
	}
	QPointer<QMenu> menu(createStandardContextMenu(event->pos()));
	if( !menu )
		return;
	auto findMenuAction = [&menu](const char *objName, QKeySequence::StandardKey stdKey) -> QAction * {
		if( QAction *a = menu->findChild<QAction *>(QLatin1String(objName)) )
			return a;
		for( QAction *a : menu->actions() ) {
			if( a->shortcut() == QKeySequence(stdKey) || a->shortcuts().contains(QKeySequence(stdKey)) )
				return a;
		}
		return nullptr;
	};
	if( QAction *a = findMenuAction("edit-undo", QKeySequence::Undo) ) {
		a->disconnect();
		a->setEnabled(static_cast<bool>(m_onUndoRedo));
		connect(a, &QAction::triggered, this, [this]() { if( m_onUndoRedo ) m_onUndoRedo(false); });
	}
	if( QAction *a = findMenuAction("edit-redo", QKeySequence::Redo) ) {
		a->disconnect();
		a->setEnabled(static_cast<bool>(m_onUndoRedo));
		connect(a, &QAction::triggered, this, [this]() { if( m_onUndoRedo ) m_onUndoRedo(true); });
	}
	if( QAction *a = findMenuAction("edit-cut", QKeySequence::Cut) ) {
		a->disconnect();
		connect(a, &QAction::triggered, this, &MarkdownPreview::cutToSource);
	}
	if( QAction *a = findMenuAction("edit-paste", QKeySequence::Paste) ) {
		a->disconnect();
		connect(a, &QAction::triggered, this, &MarkdownPreview::pasteToSource);
	}
	if( QAction *a = findMenuAction("edit-delete", QKeySequence::Delete) ) {
		a->disconnect();
		connect(a, &QAction::triggered, this, [this]() {
			const QTextCursor pc = textCursor();
			if( pc.hasSelection() && m_onEdit )
				m_onEdit(prvToSrcPos(pc.selectionStart(), false), prvToSrcPos(pc.selectionEnd(), true), QString());
		});
	}
	menu->exec(event->globalPos());
	if( menu )
		delete menu;
}

void MarkdownPreview::insertFromMimeData(const QMimeData *source)
{
	if( !m_onEdit ) {
		QTextEdit::insertFromMimeData(source);
		return;
	}
	if( !source || !source->hasText() )
		return;
	QString text = source->text();
	if( text.isEmpty() )
		return;
	text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	text.replace(QChar('\r'), QChar('\n'));
	const QTextCursor pc = textCursor();
	const int srcStart = pc.hasSelection() ? prvToSrcPos(pc.selectionStart(), false) : cursorSrcPos(pc);
	const int srcEnd = pc.hasSelection() ? prvToSrcPos(pc.selectionEnd(), true) : srcStart;
	m_onEdit(srcStart, srcEnd, text);
}

void MarkdownPreview::dragEnterEvent(QDragEnterEvent *event)
{
	if( event->mimeData() && event->mimeData()->hasUrls() ) {
		for( const QUrl &u : event->mimeData()->urls() ) {
			if( u.isLocalFile() ) {
				event->ignore();
				return;
			}
		}
	}
	QTextEdit::dragEnterEvent(event);
}

void MarkdownPreview::dropEvent(QDropEvent *event)
{
	if( m_onEdit ) {
		event->ignore();
		return;
	}
	QTextEdit::dropEvent(event);
}

void MarkdownPreview::inputMethodEvent(QInputMethodEvent *event)
{
	if( !m_onEdit ) {
		QTextEdit::inputMethodEvent(event);
		return;
	}
	const QString commit = event->commitString();
	const QString preedit = event->preeditString();
	const int repLen = event->replacementLength();
	if( !commit.isEmpty() || repLen > 0 ) {
		const QTextCursor pc = textCursor();
		int srcStart = 0;
		int srcEnd = 0;
		if( repLen > 0 ) {
			const int docMax = document() ? qMax(0, document()->characterCount() - 1) : 0;
			const int rawStart = pc.position() + event->replacementStart();
			const int rawEnd = rawStart + repLen;
			const int pStart = qBound(0, rawStart, docMax);
			const int pEnd = qBound(pStart, rawEnd, docMax);
			srcStart = prvToSrcPos(pStart, false);
			srcEnd = prvToSrcPos(pEnd, true);
		} else {
			srcStart = pc.hasSelection() ? prvToSrcPos(pc.selectionStart(), false) : cursorSrcPos(pc);
			srcEnd = pc.hasSelection() ? prvToSrcPos(pc.selectionEnd(), true) : srcStart;
		}
		QString outCommit = commit;
		if( repLen == 0 && !pc.hasSelection() && !outCommit.isEmpty() && pc.currentTable() && pc.atBlockEnd() ) {
			int nNbsp = 0;
			int checkPrv = pc.position();
			int curSrc = srcStart;
			while( document() && checkPrv > 0 && document()->characterAt(checkPrv - 1) == QChar(0x00A0)
				&& curSrc >= 6 && (curSrc - prvToSrcPos(checkPrv - 1)) >= 6 )
			{
				++nNbsp;
				--checkPrv;
				curSrc -= 6;
			}
			if( nNbsp > 0 ) {
				srcStart = curSrc;
				outCommit = QString(nNbsp, QChar(' ')) + outCommit;
			}
		}
		m_onEdit(srcStart, srcEnd, outCommit);
		if( !preedit.isEmpty() ) {
			QInputMethodEvent preEvent(preedit, event->attributes());
			QTextEdit::inputMethodEvent(&preEvent);
		}
		event->accept();
		return;
	}
	QTextEdit::inputMethodEvent(event);
}

QVariant MarkdownPreview::inputMethodQuery(Qt::InputMethodQuery query) const
{
	if( hasKeisenCursor() && (query & (Qt::ImCursorRectangle | Qt::ImAnchorRectangle)) ) {
		const QRect r = keisenCaretViewportRect();
		if( r.isValid() )
			return r.translated(viewport()->pos());
	}
	if( hasBoxCursor() && (query & (Qt::ImCursorRectangle | Qt::ImAnchorRectangle)) ) {
		const QRect r = boxCaretViewportRect();
		if( r.isValid() )
			return r.translated(viewport()->pos());
	}
	return QTextEdit::inputMethodQuery(query);
}

int MarkdownPreview::effectiveMaxImageWidth() const
{
	if( m_pageLayoutMode && m_pageWidthPx > 0.0 )
		return qMax(32, static_cast<int>(std::floor(m_pageWidthPx - 8.0)));
	return qMax(0, viewport()->width() - 24);
}

void MarkdownPreview::scheduleSyncPageScrollBar()
{
	if( !m_pageLayoutMode || m_pageSyncScheduled )
		return;
	m_pageSyncScheduled = true;
	QTimer::singleShot(0, this, [this]() {
		m_pageSyncScheduled = false;
		syncPageScrollBar();
	});
}

namespace {
void clearAutoPageBreaks(QTextDocument *doc)
{
	if( !doc )
		return;
	QTextCursor cur(doc);
	bool began = false;
	for( QTextBlock b = doc->begin(); b.isValid(); b = b.next() ) {
		const QTextBlockFormat bf = b.blockFormat();
		if( bf.boolProperty(kPropKeepWithNextBreak) || bf.boolProperty(kPropFootnotePageBreak)
			|| bf.boolProperty(kPropHrPageBreak) || bf.hasProperty(kPropHrOrigTopMargin)
			|| bf.hasProperty(kPropLastPageOrigBottomMargin) )
		{
			if( !began ) {
				cur.beginEditBlock();
				began = true;
			}
			QTextBlockFormat nbf = bf;
			if( nbf.hasProperty(kPropHrOrigTopMargin) ) {
				nbf.setTopMargin(nbf.doubleProperty(kPropHrOrigTopMargin));
				nbf.clearProperty(kPropHrOrigTopMargin);
			}
			if( nbf.hasProperty(kPropLastPageOrigBottomMargin) ) {
				nbf.setBottomMargin(nbf.doubleProperty(kPropLastPageOrigBottomMargin));
				nbf.clearProperty(kPropLastPageOrigBottomMargin);
			}
			nbf.clearProperty(kPropKeepWithNextBreak);
			nbf.clearProperty(kPropFootnotePageBreak);
			nbf.clearProperty(kPropHrPageBreak);
			nbf.setPageBreakPolicy(QTextFormat::PageBreak_Auto);
			cur.setPosition(b.position());
			cur.setBlockFormat(nbf);
		}
	}
	if( QTextFrame *root = doc->rootFrame() ) {
		for( QTextFrame *cf : root->childFrames() ) {
			if( auto *tbl = dynamic_cast<QTextTable *>(cf) ) {
				QTextTableFormat tf = tbl->format();
				if( tf.boolProperty(kPropFootnotePageBreak) || tf.boolProperty(kPropHrPageBreak)
					|| tf.hasProperty(kPropHrOrigTopMargin) || tf.hasProperty(kPropLastPageOrigBottomMargin) )
				{
					if( !began ) {
						cur.beginEditBlock();
						began = true;
					}
					if( tf.hasProperty(kPropHrOrigTopMargin) ) {
						tf.setTopMargin(tf.doubleProperty(kPropHrOrigTopMargin));
						tf.clearProperty(kPropHrOrigTopMargin);
					}
					if( tf.hasProperty(kPropLastPageOrigBottomMargin) ) {
						tf.setBottomMargin(tf.doubleProperty(kPropLastPageOrigBottomMargin));
						tf.clearProperty(kPropLastPageOrigBottomMargin);
					}
					tf.clearProperty(kPropFootnotePageBreak);
					tf.clearProperty(kPropHrPageBreak);
					tf.setPageBreakPolicy(QTextFormat::PageBreak_Auto);
					tbl->setFormat(tf);
				}
			}
		}
	}
	if( began ) {
		cur.endEditBlock();
		doc->setModified(false);
	}
}

void removeInlineFootnoteBlocks(QTextDocument *doc)
{
	if( !doc )
		return;
	QTextCursor rc(doc);
	bool began = false;
	for( QTextBlock b = doc->lastBlock(); b.isValid(); ) {
		QTextBlock prev = b.previous();
		if( b.blockFormat().boolProperty(kPropFootnoteBlock) ) {
			if( !began ) {
				rc.beginEditBlock();
				began = true;
			}
			if( prev.isValid() ) {
				rc.setPosition(b.position() - 1);
				rc.setPosition(b.position() + qMax(0, b.length() - 1), QTextCursor::KeepAnchor);
				rc.removeSelectedText();
			} else if( b.next().isValid() ) {
				rc.setPosition(0);
				rc.setPosition(b.next().position(), QTextCursor::KeepAnchor);
				rc.removeSelectedText();
			} else {
				rc.setPosition(0);
				rc.setPosition(qMax(0, b.length() - 1), QTextCursor::KeepAnchor);
				rc.removeSelectedText();
				QTextBlockFormat bf = b.blockFormat();
				bf.clearProperty(kPropFootnoteBlock);
				rc.setBlockFormat(bf);
			}
		}
		b = prev;
	}
	if( began ) {
		rc.endEditBlock();
		doc->setModified(false);
	}
}

QMap<int, MarkdownPreview::PageFootnoteLayout> buildPageFootnoteMap(
	QTextDocument *doc, qreal pageW, qreal pageH, qreal basePt)
{
	QMap<int, MarkdownPreview::PageFootnoteLayout> result;
	if( !doc || pageW <= 1.0 || pageH <= 1.0 )
		return result;
	QAbstractTextDocumentLayout *layout = doc->documentLayout();
	if( !layout )
		return result;

	QMap<int, QVector<FootnoteEntry>> perPage;
	for( QTextBlock b = doc->begin(); b.isValid(); b = b.next() ) {
		const QTextBlockFormat bf = b.blockFormat();
		if( bf.boolProperty(kPropFootnoteBlock) )
			continue;
		const QRectF bRect = layout->blockBoundingRect(b);
		if( !bRect.isValid() )
			continue;

		if( bf.hasProperty(kPropBoxFootnotes) ) {
			const QVariantList boxFns = bf.property(kPropBoxFootnotes).toList();
			if( !boxFns.isEmpty() ) {
				const qreal probeY = bRect.top() + qMin(bRect.height() * 0.5, 16.0);
				const int pg = qMax(0, static_cast<int>(std::floor(probeY / pageH)));
				for( qsizetype k = 0; k + 1 < boxFns.size(); k += 2 )
					perPage[pg].append({boxFns[k].toInt(), boxFns[k + 1].toString()});
			}
		}

		for( QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it ) {
			const QTextFragment frag = it.fragment();
			if( !frag.isValid() || !frag.charFormat().hasProperty(kPropFootnoteNumber) )
				continue;
			const int num = frag.charFormat().intProperty(kPropFootnoteNumber);
			const QString fnText = frag.charFormat().stringProperty(kPropFootnoteText);
			qreal probeY = bRect.top() + qMin(bRect.height() * 0.5, 12.0);
			if( QTextLayout *bl = b.layout() ) {
				const QTextLine line = bl->lineForTextPosition(frag.position() - b.position());
				if( line.isValid() )
					probeY = bRect.top() + line.y() + line.height() * 0.5;
			}
			const int pg = qMax(0, static_cast<int>(std::floor(probeY / pageH)));
			perPage[pg].append({num, fnText});
		}
	}

	if( perPage.isEmpty() )
		return result;

	const qreal fnPt = qMax(7.5, basePt * 0.85);
	const qreal textW = qMax(40.0, pageW - 8.0);
	QTextCharFormat fnCf;
	fnCf.setFontPointSize(fnPt);
	fnCf.setForeground(QColor(0x44, 0x44, 0x44));
	QTextCharFormat numCf = fnCf;
	numCf.setFontWeight(QFont::DemiBold);

	for( auto it = perPage.constBegin(); it != perPage.constEnd(); ++it ) {
		auto fnDoc = std::make_shared<QTextDocument>();
		fnDoc->setDefaultFont(doc->defaultFont());
		fnDoc->setBaseUrl(doc->baseUrl());
		fnDoc->setDocumentMargin(0.0);
		fnDoc->setTextWidth(textW);

		QTextCursor fnCur(fnDoc.get());
		const QVector<FootnoteEntry> &entries = it.value();
		for( qsizetype idx = 0; idx < entries.size(); ++idx ) {
			if( idx > 0 )
				fnCur.insertBlock();
			QTextBlockFormat fnBf;
			fnBf.setLeftMargin(6.0);
			fnBf.setTopMargin(1.0);
			fnBf.setBottomMargin(idx + 1 == entries.size() ? 2.0 : 1.0);
			fnCur.setBlockFormat(fnBf);
			fnCur.setBlockCharFormat(fnCf);
			fnCur.insertText(QStringLiteral("*%1 ").arg(entries[idx].number), numCf);
			insertInlineFormatted(fnCur, entries[idx].text, fnCf, fnPt, qMax(40.0, textW - 16.0), nullptr, -1, nullptr, 0, nullptr, nullptr);
		}

		QAbstractTextDocumentLayout *fl = fnDoc->documentLayout();
		const qreal docH = fl ? fl->documentSize().height() : fnDoc->size().height();
		MarkdownPreview::PageFootnoteLayout pf;
		pf.sepOffsetY = 6.0;
		pf.docOffsetY = 12.0;
		pf.areaHeight = pf.docOffsetY + docH + 4.0;
		pf.fnDoc = std::move(fnDoc);
		result.insert(it.key(), std::move(pf));
	}
	return result;
}

void drawPageFootnotes(
	QPainter &p,
	const QMap<int, MarkdownPreview::PageFootnoteLayout> &pageFootnotes,
	int pg,
	qreal pageW,
	qreal pageH,
	const QPointF &offset)
{
	auto it = pageFootnotes.constFind(pg);
	if( it == pageFootnotes.constEnd() || !it->fnDoc )
		return;
	const qreal pageBottom = (pg + 1) * pageH;
	const qreal fnTop = pageBottom - it->areaHeight;
	p.save();
	p.translate(offset);
	const qreal sepY = fnTop + it->sepOffsetY;
	const qreal sepW = qMin(pageW * 0.35, 160.0);
	p.setPen(QPen(QColor(0x99, 0x99, 0x99), 1.0));
	p.drawLine(QPointF(4.0, sepY), QPointF(4.0 + sepW, sepY));
	p.translate(4.0, fnTop + it->docOffsetY);
	QAbstractTextDocumentLayout::PaintContext ctx;
	if( QAbstractTextDocumentLayout *fl = it->fnDoc->documentLayout() )
		fl->draw(&p, ctx);
	p.restore();
}

bool applyHeadingKeepWithNextPass(QTextDocument *doc, qreal pageHeightPx)
{
	if( !doc || pageHeightPx <= 1.0 )
		return false;
	QAbstractTextDocumentLayout *layout = doc->documentLayout();
	if( !layout )
		return false;

	auto isPureBlankBlock = [](const QTextBlock &blk) -> bool {
		if( !blk.isValid() )
			return false;
		if( blk.blockFormat().hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth)
			|| blk.blockFormat().boolProperty(kPropHorizontalRule) )
			return false;
		if( !blk.text().trimmed().isEmpty() )
			return false;
		QTextCursor tc(blk);
		if( tc.currentTable() || tc.currentList() )
			return false;
		for( QTextBlock::iterator it = blk.begin(); !it.atEnd(); ++it ) {
			if( it.fragment().charFormat().isImageFormat() )
				return false;
		}
		return true;
	};

	QTextCursor cur(doc);
	(void)doc->pageCount();
	bool changed = false;
	for( QTextBlock b = doc->begin(); b.isValid(); b = b.next() ) {
		const QTextBlockFormat bf = b.blockFormat();
		const bool isHeading = (bf.headingLevel() > 0) || bf.boolProperty(kPropTableCaption);
		const bool isListItem = (b.textList() != nullptr);
		if( (!isHeading && !isListItem) || bf.boolProperty(kPropKeepWithNextBreak) )
			continue;
		QTextBlock nxt;
		if( isHeading ) {
			nxt = b.next();
			while( nxt.isValid() && isPureBlankBlock(nxt) )
				nxt = nxt.next();
		} else {
			//	リスト行の直後に継続行（リスト外のインデント付き本文行）がある場合のみ次ページへ同伴
			QTextBlock cand = b.next();
			if( cand.isValid() && !cand.textList() && cand.blockFormat().indent() > 0 && !isPureBlankBlock(cand) )
				nxt = cand;
		}
		if( !nxt.isValid() )
			continue;

		const QRectF hRect = layout->blockBoundingRect(b);
		const QRectF nRect = layout->blockBoundingRect(nxt);
		if( !hRect.isValid() || !nRect.isValid() )
			continue;
		qreal hProbeY = hRect.top() + qMin(hRect.height() * 0.5, 12.0);
		if( QTextLayout *hl = b.layout(); hl && hl->lineCount() > 0 ) {
			const QTextLine line0 = hl->lineAt(0);
			hProbeY = hRect.top() + line0.y() + line0.height() * 0.5;
		}
		qreal nProbeY = nRect.top() + qMin(nRect.height() * 0.5, 16.0);
		if( QTextLayout *nl = nxt.layout(); nl && nl->lineCount() > 0 ) {
			const QTextLine line0 = nl->lineAt(0);
			nProbeY = nRect.top() + line0.y() + line0.height() * 0.5;
		}
		const int hPage = static_cast<int>(std::floor(hProbeY / pageHeightPx));
		const int nPage = static_cast<int>(std::floor(nProbeY / pageHeightPx));
		//	見出し・リスト行がページ先頭付近にある場合は無限送り防止のためそのまま維持
		const qreal yInPage = hProbeY - hPage * pageHeightPx;
		if( nPage > hPage && yInPage > 24.0 ) {
			QTextBlockFormat nbf = bf;
			nbf.setPageBreakPolicy(QTextFormat::PageBreak_AlwaysBefore);
			nbf.setProperty(kPropKeepWithNextBreak, true);
			cur.setPosition(b.position());
			cur.setBlockFormat(nbf);
			changed = true;
		}
	}
	return changed;
}

void layoutPagesWithKeepAndFootnotes(
	QTextDocument *doc,
	qreal pageW,
	qreal pageH,
	qreal basePt,
	QMap<int, MarkdownPreview::PageFootnoteLayout> &outFootnotes)
{
	outFootnotes.clear();
	if( !doc || pageW <= 1.0 || pageH <= 1.0 )
		return;
	QAbstractTextDocumentLayout *layout = doc->documentLayout();
	if( !layout )
		return;

	clearAutoPageBreaks(doc);

	//	水平線（---）の直後ブロックを必ず次ページ先頭へ押し出す
	//	（QTextEdit 上では PageBreak_AlwaysBefore が効かないケースがあるため topMargin で確実に次ページ先頭へ配置する）
	for( QTextBlock b = doc->begin(); b.isValid(); b = b.next() ) {
		const QTextBlockFormat hrBf = b.blockFormat();
		if( !hrBf.boolProperty(kPropHorizontalRule) && !hrBf.hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth) )
			continue;
		QTextBlock nxt = b.next();
		if( !nxt.isValid() )
			continue;
		(void)doc->pageCount();
		const QRectF hrRect = layout->blockBoundingRect(b);
		qreal hrProbeY = hrRect.top() + qMin(hrRect.height() * 0.5, 12.0);
		if( QTextLayout *hl = b.layout(); hl && hl->lineCount() > 0 ) {
			const QTextLine line0 = hl->lineAt(0);
			hrProbeY = hrRect.top() + line0.y() + line0.height() * 0.5;
		}
		const int hrPage = qMax(0, static_cast<int>(std::floor(hrProbeY / pageH)));

		QTextCursor nc(nxt);
		if( QTextTable *tbl = nc.currentTable() ) {
			QTextTableFormat tf = tbl->format();
			const QRectF nRect = layout->blockBoundingRect(nxt);
			const int nxtPage = qMax(0, static_cast<int>(std::floor(nRect.top() / pageH)));
			if( nxtPage <= hrPage ) {
				const qreal origTop = tf.topMargin();
				const qreal targetY = (hrPage + 1) * pageH + origTop;
				const qreal delta = targetY - nRect.top();
				if( delta > 0.5 ) {
					tf.setProperty(kPropHrOrigTopMargin, origTop);
					tf.setTopMargin(origTop + delta);
					tbl->setFormat(tf);
				}
			}
		} else {
			QTextBlockFormat nbf = nxt.blockFormat();
			const QRectF nRect = layout->blockBoundingRect(nxt);
			qreal nxtTopY = nRect.top();
			if( QTextLayout *nl = nxt.layout(); nl && nl->lineCount() > 0 )
				nxtTopY = nRect.top() + nl->lineAt(0).y();
			const int nxtPage = qMax(0, static_cast<int>(std::floor((nxtTopY + 1.0) / pageH)));
			if( nxtPage <= hrPage ) {
				const qreal origTop = nbf.topMargin();
				const qreal targetY = (hrPage + 1) * pageH + origTop;
				const qreal delta = targetY - nxtTopY;
				if( delta > 0.5 ) {
					nbf.setProperty(kPropHrOrigTopMargin, origTop);
					nbf.setTopMargin(origTop + delta);
					nc.setBlockFormat(nbf);
				}
			}
		}
	}

	for( int pass = 0; pass < 6; ++pass ) {
		bool changed = applyHeadingKeepWithNextPass(doc, pageH);
		(void)doc->pageCount();
		outFootnotes = buildPageFootnoteMap(doc, pageW, pageH, basePt);
		if( !outFootnotes.isEmpty() ) {
			QSet<int> pushedPages;
			for( QTextBlock b = doc->begin(); b.isValid(); b = b.next() ) {
				const QTextBlockFormat bf = b.blockFormat();
				if( bf.boolProperty(kPropFootnoteBlock) || bf.boolProperty(kPropFootnotePageBreak) )
					continue;
				const QRectF bRect = layout->blockBoundingRect(b);
				if( !bRect.isValid() )
					continue;
				qreal probeY = bRect.top() + qMin(bRect.height() * 0.5, 12.0);
				qreal bBottom = bRect.bottom();
				if( QTextLayout *bl = b.layout(); bl && bl->lineCount() > 0 ) {
					const QTextLine line0 = bl->lineAt(0);
					probeY = bRect.top() + line0.y() + line0.height() * 0.5;
					const QTextLine lastLine = bl->lineAt(bl->lineCount() - 1);
					bBottom = bRect.top() + lastLine.y() + lastLine.height();
				}
				const int pg = qMax(0, static_cast<int>(std::floor(probeY / pageH)));
				if( pushedPages.contains(pg) )
					continue;
				auto fnIt = outFootnotes.constFind(pg);
				if( fnIt == outFootnotes.constEnd() )
					continue;
				const qreal limitY = (pg + 1) * pageH - (fnIt->areaHeight + 6.0);
				const qreal yInPage = probeY - pg * pageH;
				if( bBottom > limitY && yInPage > 24.0 ) {
					QTextCursor tc(b);
					if( QTextTable *tbl = tc.currentTable() ) {
						QTextTableFormat tf = tbl->format();
						if( !tf.boolProperty(kPropFootnotePageBreak) ) {
							tf.setPageBreakPolicy(QTextFormat::PageBreak_AlwaysBefore);
							tf.setProperty(kPropFootnotePageBreak, true);
							tbl->setFormat(tf);
							pushedPages.insert(pg);
							changed = true;
						}
					} else {
						QTextBlockFormat nbf = bf;
						nbf.setPageBreakPolicy(QTextFormat::PageBreak_AlwaysBefore);
						nbf.setProperty(kPropFootnotePageBreak, true);
						tc.setBlockFormat(nbf);
						pushedPages.insert(pg);
						changed = true;
					}
				}
			}
		}
		if( !changed )
			break;
	}
	(void)doc->pageCount();
	outFootnotes = buildPageFootnoteMap(doc, pageW, pageH, basePt);
	doc->setModified(false);
}
} // namespace

void MarkdownPreview::syncZoomScrollBars(bool force)
{
	if( m_inAdjustPageRange )
		return;
	QTextDocument *doc = document();
	if( !doc )
		return;
	const qreal z = zoomScale();
	const QSizeF docSize = doc->documentLayout() ? doc->documentLayout()->documentSize() : doc->size();
	qreal totalH = docSize.height() * z;
	qreal totalW = docSize.width() * z;
	if( m_pageLayoutMode && m_pageWidthPx > 0.0 && m_pageHeightPx > 0.0 ) {
		const int byHeight = (docSize.height() > 0.0) ? static_cast<int>(std::ceil(docSize.height() / m_pageHeightPx)) : 1;
		const int pages = qMax(1, qMax(doc->pageCount(), byHeight));
		totalH = qMax(docSize.height(), pages * m_pageHeightPx + 4.0) * z;
		totalW = qMax(docSize.width(), m_pageWidthPx) * z;
	}
	m_inAdjustPageRange = true;
	if( QScrollBar *sb = verticalScrollBar() ) {
		const int needMax = qMax(0, static_cast<int>(std::ceil(totalH)) - viewport()->height());
		if( force || m_zoomPercent != 100 ) {
			if( sb->maximum() != needMax )
				sb->setRange(0, needMax);
		} else if( sb->maximum() < needMax ) {
			sb->setRange(0, needMax);
		}
	}
	if( QScrollBar *hb = horizontalScrollBar() ) {
		if( force || m_zoomPercent != 100 ) {
			const int needMax = qMax(0, static_cast<int>(std::ceil(totalW)) - viewport()->width());
			if( hb->maximum() != needMax )
				hb->setRange(0, needMax);
		}
	}
	m_inAdjustPageRange = false;
}

void MarkdownPreview::syncPageScrollBar()
{
	if( m_inSyncPageScrollBar || !m_pageLayoutMode || m_pageWidthPx <= 0.0 || m_pageHeightPx <= 0.0 )
		return;
	QTextDocument *doc = document();
	if( !doc )
		return;
	m_inSyncPageScrollBar = true;
	const QSignalBlocker selfBlocker(this);
	if( doc->pageSize() != QSizeF(m_pageWidthPx, m_pageHeightPx) )
		doc->setPageSize(QSizeF(m_pageWidthPx, m_pageHeightPx));
	updateTableCaptionAlignments(doc);
	const qreal basePt = doc->defaultFont().pointSizeF() > 0.0 ? doc->defaultFont().pointSizeF() : 10.0;
	layoutPagesWithKeepAndFootnotes(doc, m_pageWidthPx, m_pageHeightPx, basePt, m_pageFootnotes);
	syncZoomScrollBars();
	if( doc->pageSize() != QSizeF(m_pageWidthPx, m_pageHeightPx) )
		doc->setPageSize(QSizeF(m_pageWidthPx, m_pageHeightPx));
	m_inSyncPageScrollBar = false;
	updatePageCenterMargins();
	viewport()->update();
}

void MarkdownPreview::updatePageCenterMargins()
{
	int leftPad = 0;
	if( m_pageLayoutMode && m_pageWidthPx > 0.0 ) {
		const int fw = frameWidth();
		const int sbW = (verticalScrollBar() && verticalScrollBar()->isVisible())
			? verticalScrollBar()->width() : 0;
		const int availW = width() - fw * 2 - sbW;
		const int pageW = qRound(m_pageWidthPx * zoomScale());
		if( availW > pageW )
			leftPad = (availW - pageW) / 2;
	}
	if( leftPad != m_pageSideMarginLeft || m_pageSideMarginRight != 0 ) {
		m_pageSideMarginLeft = leftPad;
		m_pageSideMarginRight = 0;
		setViewportMargins(leftPad, 0, 0, 0);
		update();
	}
}

void MarkdownPreview::applyPageLayout()
{
	QTextDocument *doc = document();
	if( !doc )
		return;
	if( m_pageLayoutMode ) {
		const qreal screenDpiX = (logicalDpiX() > 0) ? static_cast<qreal>(logicalDpiX()) : 96.0;
		const qreal screenDpiY = (logicalDpiY() > 0) ? static_cast<qreal>(logicalDpiY()) : 96.0;

		QPageSize::PageSizeId psId;
		if( m_printPageSizeId >= 0 ) {
			psId = static_cast<QPageSize::PageSizeId>(m_printPageSizeId);
		} else {
			const int lang = QSettings().value(QStringLiteral("language"), 0).toInt();
			const bool isJapanese = (lang == 2)
				|| (lang == 0 && QLocale::system().language() == QLocale::Japanese);
			psId = isJapanese ? QPageSize::A4 : QPageSize::Letter;
		}
		const QSizeF mmSz = QPageSize(psId).size(QPageSize::Millimeter);
		const qreal paperWMm = m_printLandscape ? mmSz.height() : mmSz.width();
		const qreal paperHMm = m_printLandscape ? mmSz.width() : mmSz.height();
		const qreal fallbackW = qMax(40.0, paperWMm - m_printMarginLeftMm - m_printMarginRightMm) * screenDpiX / 25.4;
		const qreal fallbackH = qMax(40.0, paperHMm - m_printMarginTopMm - m_printMarginBottomMm) * screenDpiY / 25.4;
		m_pageWidthPx = fallbackW;
		m_pageHeightPx = fallbackH;

		//	print() と同一の QPrinter / QPageLayout から印字可能領域を算出
		QPrinter printer(QPrinter::HighResolution);
		printer.setPageSize(QPageSize(psId));
		printer.setPageOrientation(m_printLandscape ? QPageLayout::Landscape : QPageLayout::Portrait);
		printer.setPageMargins(
			QMarginsF(m_printMarginLeftMm, m_printMarginTopMm, m_printMarginRightMm, m_printMarginBottomMm),
			QPageLayout::Millimeter);
		const QRect paintPx = printer.pageLayout().paintRectPixels(printer.resolution());
		const qreal devDpiX = (printer.logicalDpiX() > 0) ? static_cast<qreal>(printer.logicalDpiX()) : static_cast<qreal>(printer.resolution());
		const qreal devDpiY = (printer.logicalDpiY() > 0) ? static_cast<qreal>(printer.logicalDpiY()) : static_cast<qreal>(printer.resolution());
		if( paintPx.width() > 0 && paintPx.height() > 0 && devDpiX > 0.0 && devDpiY > 0.0 ) {
			m_pageWidthPx = paintPx.width() / (devDpiX / screenDpiX);
			m_pageHeightPx = paintPx.height() / (devDpiY / screenDpiY);
		}

		setLineWrapMode(QTextEdit::FixedPixelWidth);
		setLineWrapColumnOrWidth(qRound(m_pageWidthPx));
		doc->setPageSize(QSizeF(m_pageWidthPx, m_pageHeightPx));
		syncPageScrollBar();
	} else {
		m_pageWidthPx = 0.0;
		m_pageHeightPx = 0.0;
		m_pageFootnotes.clear();
		clearAutoPageBreaks(doc);
		setLineWrapMode(QTextEdit::WidgetWidth);
		doc->setPageSize(QSizeF());
	}
	m_lastImageMaxWidth = -1;
	updateImageSizes();
	updatePageCenterMargins();
	if( m_pageLayoutMode )
		syncPageScrollBar();
	viewport()->update();
	update();
}

void MarkdownPreview::setPageLayoutMode(bool enabled)
{
	if( m_pageLayoutMode == enabled )
		return;
	m_pageLayoutMode = enabled;
	applyPageLayout();
}

void MarkdownPreview::setZoomPercent(int percent)
{
	const int clamped = qBound(10, percent, 300);
	if( m_zoomPercent == clamped )
		return;
	const qreal oldZ = zoomScale();
	const qreal docX = horizontalScrollBar() ? (horizontalScrollBar()->value() / oldZ) : 0.0;
	const qreal docY = verticalScrollBar() ? (verticalScrollBar()->value() / oldZ) : 0.0;
	m_zoomPercent = clamped;
	const qreal newZ = zoomScale();
	updatePageCenterMargins();
	syncZoomScrollBars(true);
	if( QScrollBar *hb = horizontalScrollBar() )
		hb->setValue(qBound(hb->minimum(), qRound(docX * newZ), hb->maximum()));
	if( QScrollBar *sb = verticalScrollBar() )
		sb->setValue(qBound(sb->minimum(), qRound(docY * newZ), sb->maximum()));
	viewport()->update();
	update();
}

void MarkdownPreview::setPrintMarginsMm(int leftMm, int rightMm, int topMm, int bottomMm)
{
	m_printMarginLeftMm = qBound(0, leftMm, 100);
	m_printMarginRightMm = qBound(0, rightMm, 100);
	m_printMarginTopMm = qBound(0, topMm, 100);
	m_printMarginBottomMm = qBound(0, bottomMm, 100);
	if( m_pageLayoutMode )
		applyPageLayout();
}

void MarkdownPreview::setPrintPageFormat(int pageSizeId, bool landscape)
{
	if( m_printPageSizeId == pageSizeId && m_printLandscape == landscape )
		return;
	m_printPageSizeId = pageSizeId;
	m_printLandscape = landscape;
	if( m_pageLayoutMode )
		applyPageLayout();
}

void MarkdownPreview::setPrintHeaderFooter(const PrintHeaderFooter &hf)
{
	m_printHF = hf;
}

void MarkdownPreview::updateImageSizes()
{
	if( !m_hasImages )
		return;
	QTextDocument *doc = document();
	if( !doc )
		return;
	const int maxWInt = effectiveMaxImageWidth();
	if( maxWInt <= 0 || maxWInt == m_lastImageMaxWidth )
		return;
	m_lastImageMaxWidth = maxWInt;
	const qreal maxW = static_cast<qreal>(maxWInt);

	const QSignalBlocker blocker(verticalScrollBar());
	QTextCursor cur(doc);
	bool began = false;
	for( QTextBlock b = doc->begin(); b.isValid(); b = b.next() ) {
		for( QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it ) {
			const QTextFragment frag = it.fragment();
			if( !frag.isValid() || !frag.charFormat().isImageFormat() )
				continue;
			QTextImageFormat imgFmt = frag.charFormat().toImageFormat();
			const QImage img = doc->resource(QTextDocument::ImageResource, QUrl(imgFmt.name())).value<QImage>();
			const QSizeF dipSize = img.deviceIndependentSize();
			if( img.isNull() || dipSize.width() <= 0.0 )
				continue;
			const QString wSpec = imgFmt.stringProperty(kPropImgWidthSpec);
			const QString hSpec = imgFmt.stringProperty(kPropImgHeightSpec);
			const QSizeF targetSz = computeImageTargetSize(dipSize, maxW, wSpec, hSpec);
			const qreal targetW = targetSz.width();
			const qreal targetH = targetSz.height();
			if( qAbs(imgFmt.width() - targetW) > 0.5 || qAbs(imgFmt.height() - targetH) > 0.5 ) {
				if( !began ) {
					cur.beginEditBlock();
					began = true;
				}
				imgFmt.setWidth(targetW);
				imgFmt.setHeight(targetH);
				cur.setPosition(frag.position());
				cur.setPosition(frag.position() + frag.length(), QTextCursor::KeepAnchor);
				cur.setCharFormat(imgFmt);
			}
		}
	}
	if( began ) {
		cur.endEditBlock();
		doc->setModified(false);
	}
}

bool MarkdownPreview::event(QEvent *event)
{
	if( event && event->type() == QEvent::Wheel ) {
		wheelEvent(static_cast<QWheelEvent *>(event));
		return event->isAccepted();
	}
	if( event && event->type() == QEvent::Paint && m_pageLayoutMode && m_pageWidthPx > 0.0
		&& m_pageSideMarginLeft > 0 )
	{
		const bool ret = QTextEdit::event(event);
		QPainter p(this);
		const QRect vp = viewport()->geometry();
		const int fw = frameWidth();
		const int innerTop = fw;
		const int innerH = qMax(0, height() - fw * 2);
		const QColor outerBg(0xF0, 0xF2, 0xF5);
		const QColor borderCol(0xC8, 0xD0, 0xDC);
		if( vp.left() > fw ) {
			p.fillRect(QRect(fw, innerTop, vp.left() - fw, innerH), outerBg);
			p.setPen(borderCol);
			p.drawLine(vp.left() - 1, innerTop, vp.left() - 1, innerTop + innerH - 1);
		}
		return ret;
	}
	return QTextEdit::event(event);
}

void MarkdownPreview::paintEvent(QPaintEvent *event)
{
	const qreal scrollX = horizontalScrollBar() ? static_cast<qreal>(horizontalScrollBar()->value()) : 0.0;
	const qreal scrollY = verticalScrollBar() ? static_cast<qreal>(verticalScrollBar()->value()) : 0.0;
	const qreal z = zoomScale();
	//	ページレイアウトモード：印字可能幅の外側を淡いグレーで塗り分け
	if( m_pageLayoutMode && m_pageWidthPx > 0.0 ) {
		QPainter p(viewport());
		const QRect vr = viewport()->rect();
		const int pageRight = qRound(m_pageWidthPx * z - scrollX);
		if( pageRight < vr.right() ) {
			p.fillRect(QRect(qMax(0, pageRight), vr.top(), vr.right() - qMax(0, pageRight) + 1, vr.height()), QColor(0xF0, 0xF2, 0xF5));
		}
		if( pageRight >= 0 && pageRight <= vr.right() ) {
			p.setPen(QColor(0xC8, 0xD0, 0xDC));
			p.drawLine(pageRight, vr.top(), pageRight, vr.bottom());
		}
	}
	if( m_zoomPercent == 100 ) {
		//	引用・コードブロック背景と [round] 角丸BOX枠を先描きする
		if( QTextDocument *doc = document() ) {
			QPainter p(viewport());
			const QPointF offset(-scrollX, -scrollY);
			const QRectF viewRect(viewport()->rect());
			const QTextBlock firstBlock = cursorForPosition(QPoint(0, 0)).block();
			drawCustomBlockDecorations(p, doc, offset, viewRect, m_quoteBgColor, m_codeBlockBgColor, firstBlock);
		}
		QTextEdit::paintEvent(event);
	} else if( QTextDocument *doc = document() ) {
		QPainter p(viewport());
		p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform, true);
		const QRect vr = viewport()->rect();
		const QRectF docClip(scrollX / z, scrollY / z, vr.width() / z + 2.0, vr.height() / z + 2.0);
		p.save();
		p.translate(-scrollX, -scrollY);
		p.scale(z, z);
		const QTextBlock firstBlock = zoomedCursorForPosition(QPoint(0, 0)).block();
		drawCustomBlockDecorations(p, doc, QPointF(0.0, 0.0), docClip, m_quoteBgColor, m_codeBlockBgColor, firstBlock);
		QAbstractTextDocumentLayout::PaintContext ctx;
		ctx.clip = docClip;
		ctx.palette = palette();
		const QTextCursor tc = textCursor();
		if( tc.hasSelection() ) {
			QAbstractTextDocumentLayout::Selection sel;
			sel.cursor = tc;
			const QPalette::ColorGroup cg = hasFocus() ? QPalette::Active : QPalette::Inactive;
			sel.format.setBackground(palette().brush(cg, QPalette::Highlight));
			sel.format.setForeground(palette().brush(cg, QPalette::HighlightedText));
			ctx.selections.append(sel);
		}
		if( QAbstractTextDocumentLayout *layout = doc->documentLayout() )
			layout->draw(&p, ctx);
		p.restore();
	}
	//	ページレイアウトモード：各ページ下部の脚注・ページ境界線・ページ番号を重ね描き
	if( m_pageLayoutMode && m_pageWidthPx > 0.0 && m_pageHeightPx > 0.0 ) {
		if( QTextDocument *doc = document() ) {
			if( doc->pageSize() != QSizeF(m_pageWidthPx, m_pageHeightPx) )
				scheduleSyncPageScrollBar();
			QPainter p(viewport());
			const QRect vr = viewport()->rect();
			const int pageRight = qRound(m_pageWidthPx * z - scrollX);
			const int lineLeft = qMax(0, qRound(-scrollX));
			const int lineRight = qMin(vr.right(), pageRight);
			const qreal docH = doc->documentLayout() ? doc->documentLayout()->documentSize().height() : 0.0;
			const int byHeight = (docH > 0.0) ? static_cast<int>(std::ceil(docH / m_pageHeightPx)) : 1;
			const int pageCount = qMax(1, qMax(doc->pageCount(), byHeight));
			if( !m_pageFootnotes.isEmpty() ) {
				p.save();
				p.translate(-scrollX, -scrollY);
				if( m_zoomPercent != 100 )
					p.scale(z, z);
				for( int pg = 0; pg < pageCount; ++pg ) {
					if( !m_pageFootnotes.contains(pg) )
						continue;
					const int pgTop = qRound(pg * m_pageHeightPx * z - scrollY);
					const int pgBot = qRound((pg + 1) * m_pageHeightPx * z - scrollY);
					if( pgBot < -10 || pgTop > vr.bottom() + 10 )
						continue;
					drawPageFootnotes(p, m_pageFootnotes, pg, m_pageWidthPx, m_pageHeightPx, QPointF(0.0, 0.0));
				}
				p.restore();
			}
			QPen dashPen(QColor(0x5B, 0x82, 0xB8), 1.0, Qt::DashLine);
			QFont badgeFont = font();
			badgeFont.setPointSizeF(qMax(7.5, badgeFont.pointSizeF() * 0.8));
			const QFontMetricsF fm(badgeFont);
			for( int pg = 1; pg <= pageCount; ++pg ) {
				int y = qRound(pg * m_pageHeightPx * z - scrollY);
				if( y < -24 )
					continue;
				if( y > vr.bottom() + 24 )
					break;
				if( pg == pageCount && y > vr.bottom() - 1 && y <= vr.bottom() + 6 )
					y = vr.bottom() - 1;
				if( lineRight > lineLeft ) {
					p.setPen(dashPen);
					p.drawLine(lineLeft, y, lineRight, y);
				}
				p.save();
				p.setRenderHint(QPainter::TextAntialiasing, true);
				p.translate(-scrollX, -scrollY);
				if( m_zoomPercent != 100 )
					p.scale(z, z);
				p.setFont(badgeFont);
				const QString label = QStringLiteral("Page %1 / %2").arg(pg).arg(pageCount);
				const qreal tw = fm.horizontalAdvance(label) + 10.0;
				const qreal th = fm.height() + 2.0;
				const qreal visRightDoc = (scrollX + vr.right()) / z;
				const qreal rightEdge = qMin(m_pageWidthPx, visRightDoc);
				const qreal bx = qMax(4.0, rightEdge - tw - 4.0);
				const qreal docY = (y + scrollY) / z;
				const QRectF badgeRect(bx, docY - 2.0 - th, tw, th);
				p.fillRect(badgeRect, QColor(0xEE, 0xF4, 0xFC, 230));
				p.setPen(QPen(QColor(0x5B, 0x82, 0xB8), 1.0));
				p.drawRect(badgeRect.adjusted(0.0, 0.0, -1.0, -1.0));
				p.setPen(QColor(0x33, 0x55, 0x88));
				p.drawText(badgeRect, Qt::AlignCenter, label);
				p.restore();
			}
		}
	}
	//	カーソル（フォーカス時は赤 2px 点滅、非フォーカス時は黒 2px 幅 I ビーム）
	if( hasKeisenCursor() || hasBoxCursor() ) {
		const QRect r = hasKeisenCursor() ? keisenCaretViewportRect() : boxCaretViewportRect();
		const int h = qMax(4, r.height());
		const QRect caretBounds(r.left() - 2, r.top(), 6, h);
		if( r.height() > 0 && viewport()->rect().intersects(caretBounds) ) {
			QPainter p(viewport());
			const int x = r.left();
			const int y0 = r.top();
			if( hasFocus() ) {
				if( m_caretVisible )
					p.fillRect(x, y0, 2, h, Qt::red);
			} else {
				p.fillRect(x, y0, 2, h, Qt::black);
				p.fillRect(x - 2, y0, 6, 2, Qt::black);
				p.fillRect(x - 2, y0 + h - 2, 6, 2, Qt::black);
			}
		}
	} else if( !textCursor().hasSelection() ) {
		const QRect r = zoomedCursorRect(textCursor());
		const int h = qMax(4, r.height());
		const QRect caretBounds(r.left() - 2, r.top(), 6, h);
		if( r.height() > 0 && viewport()->rect().intersects(caretBounds) ) {
			QPainter p(viewport());
			const int x = r.left();
			const int y0 = r.top();
			if( hasFocus() ) {
				if( m_caretVisible )
					p.fillRect(x, y0, 2, h, Qt::red);
			} else {
				p.fillRect(x, y0, 2, h, Qt::black);
				p.fillRect(x - 2, y0, 6, 2, Qt::black);
				p.fillRect(x - 2, y0 + h - 2, 6, 2, Qt::black);
			}
		}
	}
}

void MarkdownPreview::print(QPagedPaintDevice *printer, qreal baseFontPt, const QString &docFileName) const
{
	if( !printer )
		return;
	QTextDocument *srcDoc = document();
	if( !srcDoc )
		return;

	QPainter p(printer);
	if( !p.isActive() )
		return;

	std::unique_ptr<QTextDocument> printDoc(srcDoc->clone());
	if( !printDoc )
		return;

	//	ベースフォントサイズ指定がある場合は適用（省略時はプレビューの defaultFont をそのまま使用）
	const qreal srcBasePt = printDoc->defaultFont().pointSizeF() > 0.0 ? printDoc->defaultFont().pointSizeF() : 10.0;
	const qreal targetBasePt = (baseFontPt > 0.0) ? baseFontPt : srcBasePt;
	if( qAbs(targetBasePt - srcBasePt) > 0.05 ) {
		const qreal fontScale = targetBasePt / srcBasePt;
		QFont df = printDoc->defaultFont();
		df.setPointSizeF(targetBasePt);
		printDoc->setDefaultFont(df);

		QTextCursor sc(printDoc.get());
		sc.beginEditBlock();
		for( QTextBlock blk = printDoc->begin(); blk.isValid(); blk = blk.next() ) {
			const QTextCharFormat bcf = blk.charFormat();
			if( bcf.fontPointSize() > 0.5 ) {
				QTextCharFormat nbcf = bcf;
				nbcf.setFontPointSize(bcf.fontPointSize() * fontScale);
				sc.setPosition(blk.position());
				sc.setBlockCharFormat(nbcf);
			}
			for( QTextBlock::iterator it = blk.begin(); !it.atEnd(); ++it ) {
				const QTextFragment frag = it.fragment();
				if( !frag.isValid() || frag.charFormat().isImageFormat() )
					continue;
				const QTextCharFormat cf = frag.charFormat();
				if( cf.fontPointSize() > 0.5 ) {
					QTextCharFormat ncf = cf;
					ncf.setFontPointSize(cf.fontPointSize() * fontScale);
					sc.setPosition(frag.position());
					sc.setPosition(frag.position() + frag.length(), QTextCursor::KeepAnchor);
					sc.setCharFormat(ncf);
				}
			}
		}
		sc.endEditBlock();
	}

	const qreal devDpiX = (p.device()->logicalDpiX() > 0) ? p.device()->logicalDpiX() : 96.0;
	const qreal devDpiY = (p.device()->logicalDpiY() > 0) ? p.device()->logicalDpiY() : 96.0;
	const qreal screenDpiX = (logicalDpiX() > 0) ? logicalDpiX() : 96.0;
	const qreal screenDpiY = (logicalDpiY() > 0) ? logicalDpiY() : 96.0;
	const qreal scaleX = devDpiX / screenDpiX;
	const qreal scaleY = devDpiY / screenDpiY;

	//	通常モードで挿入されたインライン脚注ブロックおよびページレイアウト用自動余白を除去し、印刷時は各ページ最下部へ配置する
	removeInlineFootnoteBlocks(printDoc.get());
	clearAutoPageBreaks(printDoc.get());

	//	印刷用ドキュメントでは水平線とその直前・直後の空行を除去し、直後のブロック先頭で改ページする
	{
		auto isHrBlock = [](const QTextBlock &blk) -> bool {
			return blk.isValid()
				&& (blk.blockFormat().hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth)
					|| blk.blockFormat().boolProperty(kPropHorizontalRule));
		};
		auto isPureEmptyBlock = [&](const QTextBlock &blk) -> bool {
			if( !blk.isValid() || isHrBlock(blk) )
				return false;
			if( !blk.text().trimmed().isEmpty() )
				return false;
			QTextCursor tc(blk);
			if( tc.currentTable() || tc.currentList() )
				return false;
			for( QTextBlock::iterator it = blk.begin(); !it.atEnd(); ++it ) {
				if( it.fragment().charFormat().isImageFormat() )
					return false;
			}
			return true;
		};

		//	後ろから走査することで、ブロック削除しても前のイテレーションが壊れない
		for( QTextBlock b = printDoc->lastBlock(); b.isValid(); ) {
			if( !isHrBlock(b) ) {
				b = b.previous();
				continue;
			}
			QTextBlock delStart = b;
			while( delStart.previous().isValid() && isPureEmptyBlock(delStart.previous()) )
				delStart = delStart.previous();
			QTextBlock delEnd = b;
			while( delEnd.next().isValid() && isPureEmptyBlock(delEnd.next()) )
				delEnd = delEnd.next();

			QTextBlock prevBlk = delStart.previous();
			QTextBlock nextBlk = delEnd.next();

			if( nextBlk.isValid() ) {
				QTextCursor nc(nextBlk);
				if( QTextTable *tbl = nc.currentTable() ) {
					QTextTableFormat tf = tbl->format();
					tf.setPageBreakPolicy(QTextFormat::PageBreak_AlwaysBefore);
					tbl->setFormat(tf);
				} else {
					QTextBlockFormat nbf = nextBlk.blockFormat();
					nbf.setPageBreakPolicy(QTextFormat::PageBreak_AlwaysBefore);
					nc.setBlockFormat(nbf);
				}
			}

			QTextCursor rc(printDoc.get());
			bool prevInTable = false;
			if( prevBlk.isValid() ) {
				QTextCursor prevCur(prevBlk);
				prevInTable = (prevCur.currentTable() != nullptr);
			}
			if( prevBlk.isValid() && !prevInTable ) {
				const int startPos = delStart.position() - 1;
				const int endPos = delEnd.position() + qMax(0, delEnd.length() - 1);
				rc.setPosition(startPos);
				rc.setPosition(endPos, QTextCursor::KeepAnchor);
				rc.removeSelectedText();
			} else if( prevBlk.isValid() && prevInTable ) {
				//	直前ブロックがテーブル内の場合はテーブル境界を跨がず、水平線＋後続空行のみ除去または無効化
				if( delEnd != delStart ) {
					rc.setPosition(delStart.position());
					rc.setPosition(delEnd.position() + qMax(0, delEnd.length() - 1), QTextCursor::KeepAnchor);
					rc.removeSelectedText();
				}
				QTextBlockFormat bf = delStart.blockFormat();
				bf.clearProperty(QTextFormat::BlockTrailingHorizontalRulerWidth);
				bf.setTopMargin(0.0);
				bf.setBottomMargin(0.0);
				bf.setPageBreakPolicy(QTextFormat::PageBreak_Auto);
				QTextCharFormat tinyCf;
				tinyCf.setFontPointSize(0.1);
				rc.setPosition(delStart.position());
				rc.setBlockFormat(bf);
				rc.setBlockCharFormat(tinyCf);
			} else if( nextBlk.isValid() ) {
				const QTextBlockFormat savedBf = nextBlk.blockFormat();
				const QTextCharFormat savedCf = nextBlk.charFormat();
				rc.setPosition(0);
				rc.setPosition(nextBlk.position(), QTextCursor::KeepAnchor);
				rc.removeSelectedText();
				rc.setBlockFormat(savedBf);
				rc.setBlockCharFormat(savedCf);
			} else {
				//	文書全体が水平線＋空行のみ
				QTextBlockFormat bf = b.blockFormat();
				bf.clearProperty(QTextFormat::BlockTrailingHorizontalRulerWidth);
				bf.setPageBreakPolicy(QTextFormat::PageBreak_Auto);
				rc.setPosition(b.position());
				rc.setBlockFormat(bf);
			}

			b = prevBlk;
		}
	}

	qreal pageOriginX = 0.0;
	qreal pageOriginY = 0.0;
	QSizeF pageSize(p.viewport().width() / scaleX, p.viewport().height() / scaleY);
	const qreal fullPageH = p.viewport().height() / scaleY;
	if( auto *qp = dynamic_cast<QPrinter *>(printer); qp && qp->fullPage() ) {
		const QMargins mPx = qp->pageLayout().marginsPixels(qp->resolution());
		const qreal bodyW = (p.viewport().width() - mPx.left() - mPx.right()) / scaleX;
		const qreal bodyH = (p.viewport().height() - mPx.top() - mPx.bottom()) / scaleY;
		if( bodyW > 1.0 && bodyH > 1.0 ) {
			pageOriginX = mPx.left() / scaleX;
			pageOriginY = mPx.top() / scaleY;
			pageSize = QSizeF(bodyW, bodyH);
		}
	}
	if( pageSize.width() <= 0.0 || pageSize.height() <= 0.0 )
		return;

	//	印刷ページ幅を超える画像・SVG・BOX・Keisen を縦横比維持で縮小調整
	{
		const qreal maxPrintImgW = qMax(32.0, pageSize.width() - 8.0);
		QTextCursor imgCur(printDoc.get());
		for( QTextBlock blk = printDoc->begin(); blk.isValid(); blk = blk.next() ) {
			for( QTextBlock::iterator it = blk.begin(); !it.atEnd(); ++it ) {
				const QTextFragment frag = it.fragment();
				if( !frag.isValid() || !frag.charFormat().isImageFormat() )
					continue;
				QTextImageFormat imgFmt = frag.charFormat().toImageFormat();
				const QString wSpec = imgFmt.stringProperty(kPropImgWidthSpec);
				const QString hSpec = imgFmt.stringProperty(kPropImgHeightSpec);
				if( !wSpec.isEmpty() || !hSpec.isEmpty() ) {
					const QImage img = printDoc->resource(QTextDocument::ImageResource, QUrl(imgFmt.name())).value<QImage>();
					const QSizeF dipSize = img.deviceIndependentSize();
					if( !img.isNull() && dipSize.width() > 0.0 ) {
						const QSizeF targetSz = computeImageTargetSize(dipSize, maxPrintImgW, wSpec, hSpec);
						if( qAbs(imgFmt.width() - targetSz.width()) > 0.5 || qAbs(imgFmt.height() - targetSz.height()) > 0.5 ) {
							imgFmt.setWidth(targetSz.width());
							imgFmt.setHeight(targetSz.height());
							imgCur.setPosition(frag.position());
							imgCur.setPosition(frag.position() + frag.length(), QTextCursor::KeepAnchor);
							imgCur.setCharFormat(imgFmt);
						}
						continue;
					}
				}
				const qreal w = imgFmt.width();
				const qreal h = imgFmt.height();
				if( w > maxPrintImgW && h > 0.0 ) {
					imgFmt.setWidth(maxPrintImgW);
					imgFmt.setHeight(h * maxPrintImgW / w);
					imgCur.setPosition(frag.position());
					imgCur.setPosition(frag.position() + frag.length(), QTextCursor::KeepAnchor);
					imgCur.setCharFormat(imgFmt);
				}
			}
		}
	}

	//	本文＋脚注は Page Layout Mode と完全に同一の pageSize.height() でページ割りし、
	//	ヘッダ・フッタは上下の余白領域へ描画する（ページ数・改ページ位置の完全一致を保証）
	//	※p.scale(scaleX, scaleY) 内側で QPainter::drawText() するため、二重DPI拡大を防ぐよう pixelSize 指定にする
	const qreal printBasePt = targetBasePt;
	const qreal hfPt = qMax(7.0, printBasePt * 0.85);
	QFont hfFont = printDoc->defaultFont();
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
	const qreal botMarginPx = qMax(0.0, fullPageH - (pageOriginY + pageSize.height()));

	printDoc->setPageSize(pageSize);
	updateTableCaptionAlignments(printDoc.get());
	QMap<int, PageFootnoteLayout> printFootnotes;
	layoutPagesWithKeepAndFootnotes(printDoc.get(), pageSize.width(), pageSize.height(), printBasePt, printFootnotes);

	const int pageCount = qMax(1, printDoc->pageCount());
	int fromPage = 1;
	int toPage = pageCount;
	if( auto *qp = dynamic_cast<QPrinter *>(printer) ) {
		if( qp->fromPage() > 0 )
			fromPage = qBound(1, qp->fromPage(), pageCount);
		if( qp->toPage() > 0 )
			toPage = qBound(fromPage, qp->toPage(), pageCount);
	}

	//	{title} は最初の H1 見出し、なければ拡張子なしファイル名
	QString resolvedTitle;
	for( QTextBlock blk = printDoc->begin(); blk.isValid(); blk = blk.next() ) {
		if( blk.blockFormat().headingLevel() == 1 ) {
			const QString t = blk.text().trimmed();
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
		s.replace(QStringLiteral("{pages}"), QString::number(pageCount));
		s.replace(QStringLiteral("{title}"), resolvedTitle);
		s.replace(QStringLiteral("{filename}"), resolvedFileName);
		s.replace(QStringLiteral("{date}"), dateStr);
		s.replace(QStringLiteral("{time}"), timeStr);
		return s;
	};

	QAbstractTextDocumentLayout *layout = printDoc->documentLayout();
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
			const QRectF hRect(pageOriginX, textTop, pageSize.width(), hfTextH);
			const QString hl = expandHf(m_printHF.headerLeft, page);
			const QString hc = expandHf(m_printHF.headerCenter, page);
			const QString hr = expandHf(m_printHF.headerRight, page);
			if( !hl.isEmpty() ) p.drawText(hRect, Qt::AlignLeft | Qt::AlignVCenter, hl);
			if( !hc.isEmpty() ) p.drawText(hRect, Qt::AlignHCenter | Qt::AlignVCenter, hc);
			if( !hr.isEmpty() ) p.drawText(hRect, Qt::AlignRight | Qt::AlignVCenter, hr);
			if( m_printHF.headerLine ) {
				const qreal ly = textTop + hfTextH + 2.0;
				p.setPen(QPen(QColor(0xCC, 0xCC, 0xCC), 0.75));
				p.drawLine(QPointF(pageOriginX, ly), QPointF(pageOriginX + pageSize.width(), ly));
			}
			p.restore();
		}

		if( drawFooter && showHfThisPage && botMarginPx > 2.0 ) {
			p.save();
			p.setFont(hfFont);
			p.setPen(QColor(0x55, 0x55, 0x55));
			const qreal bodyBottom = pageOriginY + pageSize.height();
			const qreal lineGap = m_printHF.footerLine ? 6.0 : 4.0;
			const qreal textTop = qMin(fullPageH - hfTextH - 2.0, bodyBottom + lineGap);
			if( m_printHF.footerLine ) {
				const qreal ly = textTop - 2.0;
				p.setPen(QPen(QColor(0xCC, 0xCC, 0xCC), 0.75));
				p.drawLine(QPointF(pageOriginX, ly), QPointF(pageOriginX + pageSize.width(), ly));
				p.setPen(QColor(0x55, 0x55, 0x55));
			}
			const QRectF fRect(pageOriginX, textTop, pageSize.width(), hfTextH);
			const QString fl = expandHf(m_printHF.footerLeft, page);
			const QString fc = expandHf(m_printHF.footerCenter, page);
			const QString fr = expandHf(m_printHF.footerRight, page);
			if( !fl.isEmpty() ) p.drawText(fRect, Qt::AlignLeft | Qt::AlignVCenter, fl);
			if( !fc.isEmpty() ) p.drawText(fRect, Qt::AlignHCenter | Qt::AlignVCenter, fc);
			if( !fr.isEmpty() ) p.drawText(fRect, Qt::AlignRight | Qt::AlignVCenter, fr);
			p.restore();
		}

		//	本文＋ページ最下部脚注を [pageOriginX..+W, pageOriginY..+H] 内に描画
		p.save();
		const qreal pageTop = (page - 1) * pageSize.height();
		const QRectF pageClip(0.0, pageTop, pageSize.width(), pageSize.height());
		p.translate(pageOriginX, pageOriginY - pageTop);
		p.setClipRect(pageClip);
		drawCustomBlockDecorations(p, printDoc.get(), QPointF(0.0, 0.0), pageClip, m_quoteBgColor, m_codeBlockBgColor);
		QAbstractTextDocumentLayout::PaintContext ctx;
		ctx.clip = pageClip;
		if( layout )
			layout->draw(&p, ctx);
		drawPageFootnotes(p, printFootnotes, page - 1, pageSize.width(), pageSize.height(), QPointF(0.0, 0.0));
		p.restore();

		p.restore();
	}
}

void MarkdownPreview::scrollToSourceLine(int srcLine, qreal subLineFrac)
{
	QScrollBar *sb = verticalScrollBar();
	if( !sb || m_srcLineToBlock.isEmpty() )
		return;
	QTextDocument *doc = document();
	QAbstractTextDocumentLayout *layout = doc ? doc->documentLayout() : nullptr;
	if( !layout )
		return;

	srcLine = qBound(0, srcLine, static_cast<int>(m_srcLineToBlock.size()) - 1);
	int bn = m_srcLineToBlock[srcLine];
	if( bn < 0 ) {
		for( int i = srcLine + 1; i < m_srcLineToBlock.size(); ++i ) {
			if( m_srcLineToBlock[i] >= 0 ) {
				bn = m_srcLineToBlock[i];
				subLineFrac = 0.0;
				break;
			}
		}
	}
	if( bn < 0 ) {
		for( int i = srcLine - 1; i >= 0; --i ) {
			if( m_srcLineToBlock[i] >= 0 ) {
				bn = m_srcLineToBlock[i];
				subLineFrac = 1.0;
				break;
			}
		}
	}
	if( bn < 0 )
		return;

	const QTextBlock b = doc->findBlockByNumber(bn);
	if( !b.isValid() )
		return;
	const QRectF rect = layout->blockBoundingRect(b);
	const int targetY = qRound((rect.top() + rect.height() * qBound(0.0, subLineFrac, 1.0)) * zoomScale());
	sb->setValue(qBound(sb->minimum(), targetY, sb->maximum()));
}

bool MarkdownPreview::jumpToHeadingAnchor(const QString &anchor)
{
	const QString target = QUrl::fromPercentEncoding(anchor.toUtf8()).trimmed();
	if( target.isEmpty() )
		return false;
	QTextDocument *doc = document();
	if( !doc )
		return false;

	auto normalizeSlug = [](const QString &s) -> QString {
		QString out;
		out.reserve(s.size());
		bool prevDash = false;
		for( const QChar ch : s.trimmed().toLower() ) {
			if( ch.isSpace() || ch == QChar('-') ) {
				if( !out.isEmpty() && !prevDash ) {
					out.append(QChar('-'));
					prevDash = true;
				}
			} else if( ch.isLetterOrNumber() || ch == QChar('_') ) {
				out.append(ch);
				prevDash = false;
			}
		}
		if( out.endsWith(QChar('-')) )
			out.chop(1);
		return out;
	};

	const QString targetSlug = normalizeSlug(target);
	QTextBlock exactBlock;
	QTextBlock slugBlock;
	for( QTextBlock b = doc->begin(); b.isValid(); b = b.next() ) {
		if( b.blockFormat().headingLevel() <= 0 )
			continue;
		const QString headingText = b.text().trimmed();
		if( headingText.compare(target, Qt::CaseInsensitive) == 0 ) {
			exactBlock = b;
			break;
		}
		if( !slugBlock.isValid() && !targetSlug.isEmpty() && normalizeSlug(headingText) == targetSlug )
			slugBlock = b;
	}

	const QTextBlock dest = exactBlock.isValid() ? exactBlock : slugBlock;
	if( !dest.isValid() )
		return false;

	const int fromSrcPos = currentSrcPos();
	clearKeisenCursor();
	clearBoxCursor();
	QTextCursor cur(dest);
	setTextCursor(cur);
	if( QScrollBar *sb = verticalScrollBar() ) {
		if( QAbstractTextDocumentLayout *layout = doc->documentLayout() ) {
			const QRectF rect = layout->blockBoundingRect(dest);
			const int targetY = qRound(rect.top() * zoomScale());
			sb->setValue(qBound(sb->minimum(), targetY, sb->maximum()));
		}
	}
	viewport()->update();
	const int toSrcPos = currentSrcPos();
	if( m_onAnchorJumped && fromSrcPos != toSrcPos )
		m_onAnchorJumped(fromSrcPos, toSrcPos);
	return true;
}

bool MarkdownPreview::topSourceLine(int &outLine, qreal &outFrac) const
{
	QScrollBar *sb = verticalScrollBar();
	if( !sb || m_blockToSrcLine.isEmpty() )
		return false;
	QTextDocument *doc = document();
	QAbstractTextDocumentLayout *layout = doc ? doc->documentLayout() : nullptr;
	if( !layout )
		return false;

	const qreal scrollY = sb->value() / zoomScale();
	const QTextBlock b = zoomedCursorForPosition(QPoint(0, 0)).block();
	if( !b.isValid() )
		return false;
	const int bn = b.blockNumber();
	if( bn < 0 || bn >= m_blockToSrcLine.size() )
		return false;

	const QRectF rect = layout->blockBoundingRect(b);
	outLine = m_blockToSrcLine[bn];
	outFrac = (rect.height() > 0.0)
		? qBound(0.0, (scrollY - rect.top()) / rect.height(), 1.0)
		: 0.0;
	return true;
}

int MarkdownPreview::srcToPrvPosInternal(int srcPos, bool *outInTrailing) const
{
	if( outInTrailing )
		*outInTrailing = false;
	if( m_syncSpans.isEmpty() )
		return 0;
	auto it = std::upper_bound(m_syncSpans.begin(), m_syncSpans.end(), srcPos,
		[](int pos, const SyncSpan &s) { return pos < s.srcPos; });
	if( it == m_syncSpans.begin() )
		return m_syncSpans.front().prvPos;
	const SyncSpan &prev = *(it - 1);
	if( srcPos <= prev.srcPos + prev.len )
		return prev.prvPos + (srcPos - prev.srcPos);
	if( prev.srcTrailing > 0 && srcPos <= prev.srcPos + prev.len + prev.srcTrailing ) {
		if( outInTrailing )
			*outInTrailing = true;
		return prev.prvPos + prev.len;
	}
	if( it != m_syncSpans.end() )
		return it->prvPos;
	return prev.prvPos + prev.len;
}

int MarkdownPreview::srcToPrvPos(int srcPos) const
{
	return srcToPrvPosInternal(srcPos);
}

int MarkdownPreview::cursorSrcPos(const QTextCursor &pc) const
{
	if( !pc.hasSelection() && hasKeisenCursor() )
		return m_keisenCursorSrcPos;
	if( !pc.hasSelection() && hasBoxCursor() )
		return m_boxCursorSrcPos;
	if( !pc.hasSelection() && m_clampedPrvPos >= 0 && pc.position() == m_clampedPrvPos && m_clampedSrcPos >= 0 )
		return m_clampedSrcPos;
	return prvToSrcPos(pc.position(), true);
}

int MarkdownPreview::prvToSrcPos(int prvPos, bool preferInner) const
{
	if( m_syncSpans.isEmpty() )
		return 0;
	auto it = std::upper_bound(m_syncSpans.begin(), m_syncSpans.end(), prvPos,
		[](int pos, const SyncSpan &s) { return pos < s.prvPos; });
	if( it == m_syncSpans.begin() )
		return m_syncSpans.front().srcPos;
	const SyncSpan &prev = *(it - 1);
	if( preferInner && prev.prvPos == prvPos && (it - 1) != m_syncSpans.begin() ) {
		const SyncSpan &before = *(it - 2);
		if( before.len > 0 && before.prvPos + before.len == prvPos && before.depth > prev.depth )
			return before.srcPos + before.len;
	}
	if( prvPos <= prev.prvPos + prev.len )
		return prev.srcPos + (prvPos - prev.prvPos);
	if( it != m_syncSpans.end() )
		return it->srcPos;
	return prev.srcPos + prev.len;
}

int MarkdownPreview::currentSrcPos() const
{
	return cursorSrcPos(textCursor());
}

bool MarkdownPreview::hasKeisenCursor() const
{
	return m_keisenCursorBlockIdx >= 0
		&& m_keisenCursorBlockIdx < m_keisenBlocks.size()
		&& m_keisenCursorRow >= 0
		&& m_keisenCursorRow < m_keisenBlocks[m_keisenCursorBlockIdx].lineCharX.size()
		&& m_keisenCursorCol >= 0
		&& m_keisenCursorCol < m_keisenBlocks[m_keisenCursorBlockIdx].lineCharX[m_keisenCursorRow].size();
}

void MarkdownPreview::clearKeisenCursor()
{
	m_keisenCursorBlockIdx = -1;
	m_keisenCursorRow = -1;
	m_keisenCursorCol = -1;
	m_keisenCursorSrcPos = -1;
}

QRectF MarkdownPreview::keisenImageViewportRect(const KeisenBlockInfo &kb) const
{
	QTextDocument *doc = document();
	if( !doc || kb.blockNumber < 0 || kb.blockNumber >= doc->blockCount() || kb.prvPos < 0 )
		return QRectF();
	const QTextBlock blk = doc->findBlockByNumber(kb.blockNumber);
	if( !blk.isValid() )
		return QRectF();
	qreal dispW = static_cast<qreal>(kb.imgWidth);
	qreal dispH = static_cast<qreal>(kb.imgHeight);
	for( QTextBlock::iterator it = blk.begin(); !it.atEnd(); ++it ) {
		const QTextFragment frag = it.fragment();
		if( frag.isValid() && frag.charFormat().isImageFormat() ) {
			const QTextImageFormat fmt = frag.charFormat().toImageFormat();
			if( fmt.width() > 0.0 ) dispW = fmt.width();
			if( fmt.height() > 0.0 ) dispH = fmt.height();
			break;
		}
	}
	QTextCursor c(doc);
	c.setPosition(qBound(0, kb.prvPos, qMax(0, doc->characterCount() - 1)));
	const QRect cr = zoomedCursorRect(c);
	const qreal z = zoomScale();
	return QRectF(cr.left(), cr.top(), dispW * z, dispH * z);
}

QRect MarkdownPreview::keisenCaretViewportRect() const
{
	if( !hasKeisenCursor() )
		return QRect();
	const KeisenBlockInfo &kb = m_keisenBlocks[m_keisenCursorBlockIdx];
	const QRectF imgR = keisenImageViewportRect(kb);
	if( !imgR.isValid() || kb.imgWidth <= 0 || kb.imgHeight <= 0 )
		return QRect();
	const qreal scaleX = imgR.width() / kb.imgWidth;
	const qreal scaleY = imgR.height() / kb.imgHeight;
	const int x = qRound(imgR.left() + kb.lineCharX[m_keisenCursorRow][m_keisenCursorCol] * scaleX);
	const int y = qRound(imgR.top() + (m_keisenCursorRow * kb.lineHeight) * scaleY);
	const int h = qMax(4, qRound(kb.lineHeight * scaleY));
	return QRect(x, y, 2, h);
}

void MarkdownPreview::shiftKeisenBlocks(int afterPrvPos, int deltaPrv, int deltaSrc, int deltaBlocks)
{
	if( deltaPrv == 0 && deltaSrc == 0 && deltaBlocks == 0 )
		return;
	for( KeisenBlockInfo &kb : m_keisenBlocks ) {
		if( kb.prvPos > afterPrvPos ) {
			kb.prvPos += deltaPrv;
			kb.blockNumber += deltaBlocks;
			for( int &sp : kb.lineStartSrcPos )
				sp += deltaSrc;
		}
	}
	if( hasKeisenCursor() )
		m_keisenCursorSrcPos = m_keisenBlocks[m_keisenCursorBlockIdx].lineStartSrcPos[m_keisenCursorRow] + m_keisenCursorCol;
}

bool MarkdownPreview::hasBoxCursor() const
{
	return m_boxCursorBlockIdx >= 0
		&& m_boxCursorBlockIdx < m_boxBlocks.size()
		&& m_boxBlocks[m_boxCursorBlockIdx].boxDoc != nullptr
		&& m_boxCursorDocPos >= 0;
}

void MarkdownPreview::clearBoxCursor()
{
	m_boxCursorBlockIdx = -1;
	m_boxCursorDocPos = -1;
	m_boxCursorSrcPos = -1;
}

QRectF MarkdownPreview::boxImageViewportRect(const BoxBlockInfo &bb) const
{
	QTextDocument *doc = document();
	if( !doc || bb.blockNumber < 0 || bb.blockNumber >= doc->blockCount() || bb.prvPos < 0 )
		return QRectF();
	const QTextBlock blk = doc->findBlockByNumber(bb.blockNumber);
	if( !blk.isValid() )
		return QRectF();
	qreal dispW = bb.logW;
	qreal dispH = bb.logH;
	for( QTextBlock::iterator it = blk.begin(); !it.atEnd(); ++it ) {
		const QTextFragment frag = it.fragment();
		if( frag.isValid() && frag.charFormat().isImageFormat() ) {
			const QTextImageFormat fmt = frag.charFormat().toImageFormat();
			if( fmt.width() > 0.0 ) dispW = fmt.width();
			if( fmt.height() > 0.0 ) dispH = fmt.height();
			break;
		}
	}
	QTextCursor c(doc);
	c.setPosition(qBound(0, bb.prvPos, qMax(0, doc->characterCount() - 1)));
	const QRect cr = zoomedCursorRect(c);
	const qreal z = zoomScale();
	return QRectF(cr.left(), cr.top(), dispW * z, dispH * z);
}

QRect MarkdownPreview::boxCaretViewportRect() const
{
	if( !hasBoxCursor() )
		return QRect();
	const BoxBlockInfo &bb = m_boxBlocks[m_boxCursorBlockIdx];
	QTextDocument *bdoc = bb.boxDoc.get();
	QAbstractTextDocumentLayout *bl = bdoc ? bdoc->documentLayout() : nullptr;
	if( !bdoc || !bl )
		return QRect();
	const QRectF imgR = boxImageViewportRect(bb);
	if( !imgR.isValid() || bb.logW <= 0.0 || bb.logH <= 0.0 )
		return QRect();
	const int docPos = qBound(0, m_boxCursorDocPos, qMax(0, bdoc->characterCount() - 1));
	const QTextBlock blk = bdoc->findBlock(docPos);
	if( !blk.isValid() )
		return QRect();
	const QRectF br = bl->blockBoundingRect(blk);
	const int rel = docPos - blk.position();
	QTextLayout *tl = blk.layout();
	const QTextLine line = tl ? tl->lineForTextPosition(rel) : QTextLine();
	const qreal lx = br.left() + (line.isValid() ? line.cursorToX(rel) : 0.0);
	const qreal ly = br.top() + (line.isValid() ? line.y() : 0.0);
	const qreal lh = (line.isValid() && line.height() > 0.0) ? line.height() : qMax(12.0, br.height());
	const qreal scaleX = imgR.width() / bb.logW;
	const qreal scaleY = imgR.height() / bb.logH;
	const int x = qRound(imgR.left() + lx * scaleX);
	const int y = qRound(imgR.top() + ly * scaleY);
	const int h = qMax(4, qRound(lh * scaleY));
	return QRect(x, y, 2, h);
}

void MarkdownPreview::shiftBoxBlocks(int afterPrvPos, int deltaPrv, int deltaSrc, int deltaBlocks)
{
	if( deltaPrv == 0 && deltaSrc == 0 && deltaBlocks == 0 )
		return;
	for( BoxBlockInfo &bb : m_boxBlocks ) {
		if( bb.prvPos > afterPrvPos ) {
			bb.prvPos += deltaPrv;
			bb.blockNumber += deltaBlocks;
			bb.startSrcPos += deltaSrc;
			bb.endSrcPos += deltaSrc;
			for( SyncSpan &sp : bb.syncSpans )
				sp.srcPos += deltaSrc;
		}
	}
	if( hasBoxCursor() && m_boxBlocks[m_boxCursorBlockIdx].prvPos > afterPrvPos )
		m_boxCursorSrcPos += deltaSrc;
}

void MarkdownPreview::setCursorFromSrcPos(int srcPos, int srcAnchor)
{
	m_clampedPrvPos = -1;
	m_clampedSrcPos = -1;
	clearKeisenCursor();
	clearBoxCursor();
	if( m_async ) {
		m_async->hasPendingCursor = true;
		m_async->pendingSrcPos = srcPos;
		m_async->pendingSrcAnchor = srcAnchor;
		return;
	}
	QTextDocument *doc = document();
	if( !doc || m_syncSpans.isEmpty() )
		return;
	const int maxPos = qMax(0, doc->characterCount() - 1);
	const bool hasSel = (srcAnchor >= 0 && srcAnchor != srcPos);
	if( !hasSel ) {
		for( int idx = 0; idx < m_keisenBlocks.size(); ++idx ) {
			const KeisenBlockInfo &kb = m_keisenBlocks[idx];
			for( int r = 0; r < kb.lineStartSrcPos.size() && r < kb.lineCharX.size(); ++r ) {
				const int lineStart = kb.lineStartSrcPos[r];
				const int lineLen = static_cast<int>(kb.lineCharX[r].size()) - 1;
				if( srcPos >= lineStart && srcPos <= lineStart + lineLen ) {
					m_keisenCursorBlockIdx = idx;
					m_keisenCursorRow = r;
					m_keisenCursorCol = srcPos - lineStart;
					m_keisenCursorSrcPos = srcPos;
					const QSignalBlocker blocker(this);
					const QSignalBlocker sbBlocker(verticalScrollBar());
					QTextCursor cur = textCursor();
					cur.setPosition(qBound(0, kb.prvPos, maxPos));
					setTextCursor(cur);
					viewport()->update();
					return;
				}
			}
		}
		for( int idx = 0; idx < m_boxBlocks.size(); ++idx ) {
			const BoxBlockInfo &bb = m_boxBlocks[idx];
			if( !bb.boxDoc || bb.syncSpans.isEmpty() )
				continue;
			if( srcPos >= bb.startSrcPos && srcPos <= bb.endSrcPos ) {
				auto it = std::upper_bound(bb.syncSpans.begin(), bb.syncSpans.end(), srcPos,
					[](int pos, const SyncSpan &s) { return pos < s.srcPos; });
				int docPos = 0;
				if( it == bb.syncSpans.begin() ) {
					docPos = bb.syncSpans.front().prvPos;
				} else {
					const SyncSpan &prev = *(it - 1);
					if( srcPos <= prev.srcPos + prev.len )
						docPos = prev.prvPos + (srcPos - prev.srcPos);
					else if( prev.srcTrailing > 0 && srcPos <= prev.srcPos + prev.len + prev.srcTrailing )
						docPos = prev.prvPos + prev.len;
					else if( it != bb.syncSpans.end() )
						docPos = it->prvPos;
					else
						docPos = prev.prvPos + prev.len;
				}
				const int maxDocPos = qMin(
					bb.syncSpans.last().prvPos + bb.syncSpans.last().len,
					qMax(0, bb.boxDoc->characterCount() - 1));
				m_boxCursorBlockIdx = idx;
				m_boxCursorDocPos = qBound(0, docPos, maxDocPos);
				m_boxCursorSrcPos = srcPos;
				const QSignalBlocker blocker(this);
				const QSignalBlocker sbBlocker(verticalScrollBar());
				QTextCursor cur = textCursor();
				cur.setPosition(qBound(0, bb.prvPos, maxPos));
				setTextCursor(cur);
				viewport()->update();
				return;
			}
		}
	}
	bool inTrailing = false;
	const int prvPos = qBound(0, srcToPrvPosInternal(srcPos, &inTrailing), maxPos);
	const QSignalBlocker blocker(this);
	const QSignalBlocker sbBlocker(verticalScrollBar());
	QTextCursor cur = textCursor();
	if( hasSel ) {
		const int prvAnchor = qBound(0, srcToPrvPos(srcAnchor), maxPos);
		cur.setPosition(prvAnchor);
		cur.setPosition(prvPos, QTextCursor::KeepAnchor);
	} else {
		cur.setPosition(prvPos);
		if( inTrailing ) {
			m_clampedPrvPos = prvPos;
			m_clampedSrcPos = srcPos;
		}
	}
	setTextCursor(cur);
	viewport()->update();
}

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

void MarkdownPreview::setTableColors(const QColor &header, const QColor &zebra1, const QColor &zebra2)
{
	if( header.isValid() ) m_tableHeaderColor = header;
	if( zebra1.isValid() ) m_tableZebraColor1 = zebra1;
	if( zebra2.isValid() ) m_tableZebraColor2 = zebra2;
}

void MarkdownPreview::setBlockBgColors(const QColor &codeBg, const QColor &quoteBg)
{
	if( codeBg.isValid() ) m_codeBlockBgColor = codeBg;
	if( quoteBg.isValid() ) m_quoteBgColor = quoteBg;
	viewport()->update();
}

void MarkdownPreview::setHeadingStyle(const HeadingStyle &style, bool darkMode)
{
	m_headingStyle = style;
	m_headingDarkMode = darkMode;
}

void MarkdownPreview::setMarkdown(const QString &markdown)
{
	cancelAsyncBuild();
	m_clampedPrvPos = -1;
	m_clampedSrcPos = -1;
	++m_fullConvertCount;
	const QSignalBlocker blocker(verticalScrollBar());
	const QSignalBlocker selfBlocker(this);
	QTextDocument *doc = document();
	clearDynamicResources();
	doc->clear();

	QTextCursor cursor(doc);
	cursor.beginEditBlock();

	ParseState st;
	st.basePt = doc->defaultFont().pointSizeF() > 0.0 ? doc->defaultFont().pointSizeF() : 10.0;
	const int maxWInt = effectiveMaxImageWidth();
	st.maxImgWidth = static_cast<qreal>(maxWInt);
	st.devicePixelRatio = qMax(1.0, devicePixelRatioF());
	st.textColor = palette().color(QPalette::Text);
	st.tableHeaderColor = m_tableHeaderColor;
	st.tableZebraColor1 = m_tableZebraColor1;
	st.tableZebraColor2 = m_tableZebraColor2;
	st.codeBlockBgColor = m_codeBlockBgColor;
	st.quoteBgColor = m_quoteBgColor;
	st.headingStyle = m_headingStyle;
	st.isDarkTheme = m_headingDarkMode;
	st.suppressInlineFootnotes = m_pageLayoutMode;
	st.dynamicResources = &m_dynamicResources;
	const QStringList rawLines = markdown.split(QChar('\n'));
	const int nLines = static_cast<int>(rawLines.size());
	QStringList lines;
	QVector<int> lineStarts;
	lines.reserve(nLines);
	lineStarts.reserve(nLines);
	int accPos = 0;
	for( int i = 0; i < nLines; ++i ) {
		lineStarts.append(accPos);
		accPos += static_cast<int>(rawLines[i].size()) + 1;
		QString s = rawLines[i];
		if( s.endsWith(QChar('\r')) ) s.chop(1);
		lines.append(s);
	}
	m_srcLineToBlock.fill(-1, nLines);
	m_blockToSrcLine.clear();
	m_syncSpans.clear();
	m_syncSpans.reserve(nLines * 2);
	m_keisenBlocks.clear();
	clearKeisenCursor();
	m_boxBlocks.clear();
	clearBoxCursor();
	m_footnoteSrcLines.clear();
	st.footnoteSrcLines = &m_footnoteSrcLines;

	appendMarkdownLinesRange(cursor, lines, lineStarts, 0, nLines, st, nullptr, m_srcLineToBlock, m_blockToSrcLine, m_syncSpans, &m_keisenBlocks, &m_boxBlocks);
	if( st.inQuote )
		finishBlockMarginIfNeeded(cursor, kBlockQuote);
	if( st.inCodeBlock && st.codeHasLines )
		finishBlockMarginIfNeeded(cursor, kBlockCode);
	flushFootnotesIfNeeded(cursor, st);

	cursor.endEditBlock();
	updateTableCaptionAlignments(doc);
	m_prevSrcLineCount = nLines;
	m_prevSrcCharCount = static_cast<int>(markdown.size());
	m_prevHasMultiLineState = st.inCodeBlock || st.inHtmlComment || st.inQuote || st.sawHtmlComment || st.inStyleBlock || st.sawStyle || st.sawDiv || !st.divStack.isEmpty();
	m_hasImages = st.hasImages;
	m_hasToc = st.sawToc;
	m_hasHeadingNum = st.sawHeadingNum;
	m_lastImageMaxWidth = maxWInt;
	syncPageScrollBar();
	if( m_zoomPercent != 100 )
		syncZoomScrollBars(true);
	if( m_pageLayoutMode )
		scheduleSyncPageScrollBar();
	doc->setModified(false);
	moveCursor(QTextCursor::Start);
}

void MarkdownPreview::processAsyncChunk()
{
	if( !m_async || !m_async->srcDoc || m_async->srcDocAlive.expired() ) {
		cancelAsyncBuild();
		return;
	}
	constexpr int kChunkLines = 400;
	const QSignalBlocker blocker(verticalScrollBar());
	const QSignalBlocker selfBlocker(this);
	QTextDocument *doc = document();
	QTextCursor cursor(doc);
	cursor.movePosition(QTextCursor::End);
	cursor.beginEditBlock();

	AsyncBuildState &a = *m_async;
	ViewLineMgr &mgr = a.srcDoc->lineMgr();
	if( mgr.lineCount() != a.nLines || static_cast<int>(a.srcDoc->characterCount()) != a.totalSrcChars ) {
		cursor.endEditBlock();
		cancelAsyncBuild();
		return;
	}
	a.nextLine = appendMarkdownLinesRange(
		cursor, a.lines, a.lineStarts, a.nextLine, a.nextLine + kChunkLines,
		a.st, &mgr, m_srcLineToBlock, m_blockToSrcLine, m_syncSpans, &m_keisenBlocks, &m_boxBlocks);

	if( a.nextLine < a.nLines ) {
		cursor.endEditBlock();
		doc->setModified(false);
		if( m_asyncTimer )
			m_asyncTimer->start();
		return;
	}

	if( a.st.inQuote )
		finishBlockMarginIfNeeded(cursor, kBlockQuote);
	if( a.st.inCodeBlock && a.st.codeHasLines )
		finishBlockMarginIfNeeded(cursor, kBlockCode);
	flushFootnotesIfNeeded(cursor, a.st);
	cursor.endEditBlock();
	updateTableCaptionAlignments(doc);

	m_prevSrcLineCount = a.nLines;
	m_prevSrcCharCount = a.totalSrcChars;
	m_prevHasMultiLineState = a.st.inCodeBlock || a.st.inHtmlComment || a.st.inQuote || a.st.sawHtmlComment || a.st.inStyleBlock || a.st.sawStyle || a.st.sawDiv || !a.st.divStack.isEmpty();
	m_hasImages = a.st.hasImages;
	m_hasToc = a.st.sawToc;
	m_hasHeadingNum = a.st.sawHeadingNum;
	m_lastImageMaxWidth = a.maxWInt;
	syncPageScrollBar();
	if( m_zoomPercent != 100 )
		syncZoomScrollBars(true);
	doc->setModified(false);
	if( QScrollBar *sb = verticalScrollBar() )
		sb->setValue(qMin(a.prevScroll, sb->maximum()));

	const bool applyCursor = a.hasPendingCursor;
	const int pendingPos = a.pendingSrcPos;
	const int pendingAnchor = a.pendingSrcAnchor;
	m_async.reset();
	if( applyCursor )
		setCursorFromSrcPos(pendingPos, pendingAnchor);
}

void MarkdownPreview::setMarkdown(TextDocument *srcDoc)
{
	cancelAsyncBuild();
	m_clampedPrvPos = -1;
	m_clampedSrcPos = -1;
	if( !srcDoc ) {
		m_srcLineToBlock.clear();
		m_blockToSrcLine.clear();
		m_syncSpans.clear();
		m_keisenBlocks.clear();
		clearKeisenCursor();
		m_boxBlocks.clear();
		clearBoxCursor();
		m_footnoteSrcLines.clear();
		m_pageFootnotes.clear();
		clearDynamicResources();
		m_hasImages = false;
		m_hasToc = false;
		m_hasHeadingNum = false;
		m_lastImageMaxWidth = -1;
		clear();
		return;
	}
	++m_fullConvertCount;

	const QSignalBlocker blocker(verticalScrollBar());
	const QSignalBlocker selfBlocker(this);
	const int prevScroll = verticalScrollBar() ? verticalScrollBar()->value() : 0;

	QTextDocument *doc = document();
	clearDynamicResources();
	doc->clear();

	ParseState st;
	st.basePt = doc->defaultFont().pointSizeF() > 0.0 ? doc->defaultFont().pointSizeF() : 10.0;
	const int maxWInt = effectiveMaxImageWidth();
	st.maxImgWidth = static_cast<qreal>(maxWInt);
	st.devicePixelRatio = qMax(1.0, devicePixelRatioF());
	st.textColor = palette().color(QPalette::Text);
	st.tableHeaderColor = m_tableHeaderColor;
	st.tableZebraColor1 = m_tableZebraColor1;
	st.tableZebraColor2 = m_tableZebraColor2;
	st.codeBlockBgColor = m_codeBlockBgColor;
	st.quoteBgColor = m_quoteBgColor;
	st.headingStyle = m_headingStyle;
	st.isDarkTheme = m_headingDarkMode;
	st.suppressInlineFootnotes = m_pageLayoutMode;
	st.dynamicResources = &m_dynamicResources;
	ViewLineMgr &mgr = srcDoc->lineMgr();
	const int nLines = mgr.lineCount();
	QStringList lines;
	QVector<int> lineStarts;
	lines.reserve(nLines);
	lineStarts.reserve(nLines);
	for( int ln = 0; ln < nLines; ++ln ) {
		lineStarts.append(static_cast<int>(mgr.lineStartPos(ln)));
		QString line = srcDoc->findBlockByNumber(ln).text();
		if( line.endsWith(QChar('\n')) ) line.chop(1);
		if( line.endsWith(QChar('\r')) ) line.chop(1);
		lines.append(line);
	}
	m_srcLineToBlock.fill(-1, nLines);
	m_blockToSrcLine.clear();
	m_syncSpans.clear();
	m_syncSpans.reserve(nLines * 2);
	m_keisenBlocks.clear();
	clearKeisenCursor();
	m_boxBlocks.clear();
	clearBoxCursor();
	m_footnoteSrcLines.clear();
	st.footnoteSrcLines = &m_footnoteSrcLines;

	constexpr int kAsyncThresholdLines = 1000;
	if( nLines > kAsyncThresholdLines ) {
		m_prevSrcLineCount = 0;
		m_prevSrcCharCount = 0;
		m_prevHasMultiLineState = false;
		auto state = std::make_unique<AsyncBuildState>();
		state->srcDoc = srcDoc;
		state->srcDocAlive = srcDoc->aliveToken();
		state->lines = std::move(lines);
		state->lineStarts = std::move(lineStarts);
		state->st = st;
		state->nextLine = 0;
		state->nLines = nLines;
		state->totalSrcChars = static_cast<int>(srcDoc->characterCount());
		state->prevScroll = prevScroll;
		state->maxWInt = maxWInt;
		m_async = std::move(state);
		processAsyncChunk();
		return;
	}

	QTextCursor cursor(doc);
	cursor.beginEditBlock();
	appendMarkdownLinesRange(cursor, lines, lineStarts, 0, nLines, st, &mgr, m_srcLineToBlock, m_blockToSrcLine, m_syncSpans, &m_keisenBlocks, &m_boxBlocks);
	if( st.inQuote )
		finishBlockMarginIfNeeded(cursor, kBlockQuote);
	if( st.inCodeBlock && st.codeHasLines )
		finishBlockMarginIfNeeded(cursor, kBlockCode);
	flushFootnotesIfNeeded(cursor, st);

	cursor.endEditBlock();
	updateTableCaptionAlignments(doc);
	m_prevSrcLineCount = nLines;
	m_prevSrcCharCount = static_cast<int>(srcDoc->characterCount());
	m_prevHasMultiLineState = st.inCodeBlock || st.inHtmlComment || st.inQuote || st.sawHtmlComment || st.inStyleBlock || st.sawStyle || st.sawDiv || !st.divStack.isEmpty();
	m_hasImages = st.hasImages;
	m_hasToc = st.sawToc;
	m_hasHeadingNum = st.sawHeadingNum;
	m_lastImageMaxWidth = maxWInt;
	syncPageScrollBar();
	if( m_zoomPercent != 100 )
		syncZoomScrollBars(true);
	if( m_pageLayoutMode )
		scheduleSyncPageScrollBar();
	doc->setModified(false);
	if( QScrollBar *sb = verticalScrollBar() )
		sb->setValue(qMin(prevScroll, sb->maximum()));
}

static bool isSimpleLineType(LineMgr::LineType t)
{
	return t == LineMgr::LT_BODY || t == LineMgr::LT_HEADING;
}

static bool isSimpleSingleLine(const QString &line)
{
	if( line.contains(QStringLiteral("<!--")) || line.contains(QStringLiteral("-->")) || line.contains(QChar('|')) || line.contains(QStringLiteral("^["))
		|| line.contains(QChar('$'))
		|| line.contains(QStringLiteral("<div"), Qt::CaseInsensitive) || line.contains(QStringLiteral("</div"), Qt::CaseInsensitive)
		|| line.contains(QStringLiteral("<style"), Qt::CaseInsensitive) || line.contains(QStringLiteral("</style"), Qt::CaseInsensitive) )
		return false;
	qsizetype i = 0;
	while( i < line.size() && (line[i] == QChar(' ') || line[i] == QChar('\t')) )
		++i;
	const QStringView rest = QStringView(line).mid(i);
	if( rest.isEmpty() )
		return true;
	const QChar c0 = rest[0];
	if( c0 == QChar('`') && rest.startsWith(u"```") )
		return false;
	if( c0 == QChar('>') )
		return false;
	if( rest.startsWith(u"Table:", Qt::CaseInsensitive) )
		return false;
	if( rest.startsWith(u"::toc", Qt::CaseInsensitive) )
		return false;
	if( rest.startsWith(u":::") )
		return false;
	if( c0 == QChar('[') ) {
		int dummyIndent = 0;
		BoxOptions dummyOpt;
		QString dummyText;
		if( parseBoxLine(line, dummyIndent, dummyOpt, dummyText) )
			return false;
	}
	if( (c0 == QChar('-') || c0 == QChar('*') || c0 == QChar('+'))
		&& (rest.size() >= 2 && (rest[1] == QChar(' ') || rest[1] == QChar('\t'))) )
		return false;
	if( (c0 == QChar('-') || c0 == QChar('*') || c0 == QChar('_') || c0 == QChar('=')) && rest.size() >= 3 ) {
		bool allSame = true;
		for( qsizetype k = 0; k < rest.size(); ++k ) {
			if( rest[k] != c0 && rest[k] != QChar(' ') && rest[k] != QChar('\t') ) {
				allSame = false;
				break;
			}
		}
		if( allSame )
			return false;
	}
	if( c0 >= QChar('0') && c0 <= QChar('9') ) {
		qsizetype d = 0;
		while( d < rest.size() && rest[d] >= QChar('0') && rest[d] <= QChar('9') )
			++d;
		if( d < rest.size() && (rest[d] == QChar('.') || rest[d] == QChar(')'))
			&& d + 1 < rest.size() && (rest[d + 1] == QChar(' ') || rest[d + 1] == QChar('\t')) )
			return false;
	}
	return true;
}

void MarkdownPreview::updateMarkdown(TextDocument *srcDoc, int hintSrcLine, bool *outHeadingsChanged)
{
	if( outHeadingsChanged )
		*outHeadingsChanged = true;
	if( !srcDoc ) {
		cancelAsyncBuild();
		clearDynamicResources();
		clear();
		m_srcLineToBlock.clear();
		m_blockToSrcLine.clear();
		m_syncSpans.clear();
		m_keisenBlocks.clear();
		clearKeisenCursor();
		m_boxBlocks.clear();
		clearBoxCursor();
		m_footnoteSrcLines.clear();
		m_prevSrcLineCount = 0;
		m_prevSrcCharCount = 0;
		m_prevHasMultiLineState = false;
		m_hasToc = false;
		m_hasHeadingNum = false;
		return;
	}

	QTextDocument *doc = document();
	ViewLineMgr &mgr = srcDoc->lineMgr();
	const int nLines = mgr.lineCount();
	const int newTotalSrcChars = static_cast<int>(srcDoc->characterCount());

	//	Fast Path (Checkbox): チェックボックスの ON/OFF 切替のみをインプレース更新（全文再構築や他ブロックへの影響を防ぐ）
	if( !m_async
		&& nLines == m_prevSrcLineCount
		&& newTotalSrcChars == m_prevSrcCharCount
		&& hintSrcLine >= 0 && hintSrcLine < nLines
		&& m_srcLineToBlock.size() == nLines
		&& mgr.lineType(hintSrcLine) == LineMgr::LT_CHECKBOX )
	{
		const int bn = m_srcLineToBlock[hintSrcLine];
		QTextBlock block = (bn >= 0 && bn < doc->blockCount()) ? doc->findBlockByNumber(bn) : QTextBlock();
		if( block.isValid() && block.userState() == kBlockCheckbox ) {
			QString line = srcDoc->findBlockByNumber(hintSrcLine).text();
			if( line.endsWith(QChar('\n')) ) line.chop(1);
			if( line.endsWith(QChar('\r')) ) line.chop(1);
			int indent = 0;
			bool checked = false;
			QString parsedText;
			if( parseCheckbox(line, indent, checked, parsedText) ) {
				QTextCursor cur(block);
				QTextList *curList = cur.currentList();
				const auto targetMarker = checked
					? QTextBlockFormat::MarkerType::Checked
					: QTextBlockFormat::MarkerType::Unchecked;
				if( curList && curList->format().indent() == indent + 1 && block.blockFormat().marker() != targetMarker ) {
					const QSignalBlocker blocker(verticalScrollBar());
					const QSignalBlocker selfBlocker(this);
					QTextBlockFormat bf = cur.blockFormat();
					bf.setMarker(targetMarker);
					cur.setBlockFormat(bf);
					doc->setModified(false);
					if( outHeadingsChanged )
						*outHeadingsChanged = false;
					viewport()->update();
					++m_diffLineCount;
					return;
				}
			}
		}
	}

	//	Fast Path A: 単一行インプレース編集（本文・見出しの1文字入力/削除等）
	auto isSimpleEditableBlock = [&](const QTextBlock &blk) -> bool {
		if( !blk.isValid() || blk.userState() != kBlockNormal || blk.blockFormat().indent() != 0 )
			return false;
		const QTextBlockFormat bf = blk.blockFormat();
		if( bf.hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth)
			|| bf.boolProperty(kPropHorizontalRule)
			|| bf.boolProperty(kPropTableCaption) )
			return false;
		QTextCursor cc(blk);
		if( cc.currentTable() || cc.currentList() )
			return false;
		for( QTextBlock::iterator it = blk.begin(); !it.atEnd(); ++it ) {
			if( it.fragment().charFormat().isImageFormat() )
				return false;
		}
		const int blkNum = blk.blockNumber();
		for( const BoxBlockInfo &bb : m_boxBlocks ) {
			if( bb.blockNumber == blkNum )
				return false;
		}
		for( const KeisenBlockInfo &kb : m_keisenBlocks ) {
			if( kb.blockNumber == blkNum )
				return false;
		}
		return true;
	};

	if( !m_async && !m_prevHasMultiLineState
		&& nLines == m_prevSrcLineCount
		&& hintSrcLine >= 0 && hintSrcLine < nLines
		&& m_srcLineToBlock.size() == nLines
		&& !m_footnoteSrcLines.contains(hintSrcLine)
		&& isSimpleLineType(mgr.lineType(hintSrcLine))
		&& (hintSrcLine == 0 || isSimpleLineType(mgr.lineType(hintSrcLine - 1)))
		&& (hintSrcLine + 1 >= nLines || isSimpleLineType(mgr.lineType(hintSrcLine + 1))) )
	{
		const int bn = m_srcLineToBlock[hintSrcLine];
		QTextBlock block = (bn >= 0 && bn < doc->blockCount()) ? doc->findBlockByNumber(bn) : QTextBlock();
		if( isSimpleEditableBlock(block) ) {
			{
				QString line = srcDoc->findBlockByNumber(hintSrcLine).text();
				if( line.endsWith(QChar('\n')) ) line.chop(1);
				if( line.endsWith(QChar('\r')) ) line.chop(1);
				QString dummyHeading;
				QString dummyNumRest;
				const int parsedHLv = parseHeading(line, dummyHeading);
				const bool isAutoNumH = (parsedHLv > 0 && stripAutoHeadingPrefix(dummyHeading, dummyNumRest));
				const bool safeHeadingForFootnotes = !isAutoNumH
					&& ((m_footnoteSrcLines.isEmpty() && !m_hasToc && !m_hasHeadingNum)
						|| (mgr.lineType(hintSrcLine) != LineMgr::LT_HEADING && parsedHLv == 0));
				if( safeHeadingForFootnotes && isSimpleSingleLine(line) ) {
					const QSignalBlocker blocker(verticalScrollBar());
					const QSignalBlocker selfBlocker(this);
					const int prevScroll = verticalScrollBar() ? verticalScrollBar()->value() : 0;

					const LineMgr::LineType oldType = mgr.lineType(hintSrcLine);
					const int oldBlockPos = block.position();
					const int oldBlockTextLen = qMax(0, block.length() - 1);

					QTextCursor cursor(doc);
					cursor.beginEditBlock();
					cursor.setPosition(oldBlockPos);
					cursor.setPosition(oldBlockPos + oldBlockTextLen, QTextCursor::KeepAnchor);
					cursor.removeSelectedText();

					ParseState st;
					st.basePt = doc->defaultFont().pointSizeF() > 0.0 ? doc->defaultFont().pointSizeF() : 10.0;
					const int maxWInt = effectiveMaxImageWidth();
					st.maxImgWidth = static_cast<qreal>(maxWInt);
					st.suppressInlineFootnotes = m_pageLayoutMode;
					st.tableHeaderColor = m_tableHeaderColor;
					st.tableZebraColor1 = m_tableZebraColor1;
					st.tableZebraColor2 = m_tableZebraColor2;
					st.headingStyle = m_headingStyle;
					st.isDarkTheme = m_headingDarkMode;
					st.hasEmittedBlock = false;

					QVector<SyncSpan> newSpans;
					const int lineStartPos = static_cast<int>(mgr.lineStartPos(hintSrcLine));
					const LineMgr::LineType newType = parseAndAppendLine(cursor, line, st, hintSrcLine, lineStartPos, &newSpans);
					cursor.endEditBlock();

					if( st.lastLineEmitted ) {
						const int newBlockTextLen = qMax(0, cursor.block().length() - 1);
						const int deltaPrv = newBlockTextLen - oldBlockTextLen;
						const int deltaSrc = newTotalSrcChars - m_prevSrcCharCount;

						auto itFirst = std::lower_bound(
							m_syncSpans.begin(), m_syncSpans.end(), oldBlockPos,
							[](const SyncSpan &s, int p) { return s.prvPos < p; });
						const int oldBlockEnd = oldBlockPos + oldBlockTextLen;
						auto itEnd = itFirst;
						while( itEnd != m_syncSpans.end() && itEnd->prvPos <= oldBlockEnd )
							++itEnd;

						const qsizetype firstIdx = itFirst - m_syncSpans.begin();
						const qsizetype oldCnt = itEnd - itFirst;
						const qsizetype newCnt = newSpans.size();
						if( oldCnt == newCnt ) {
							for( qsizetype k = 0; k < newCnt; ++k )
								m_syncSpans[firstIdx + k] = newSpans[k];
						} else {
							m_syncSpans.erase(itFirst, itEnd);
							for( qsizetype k = 0; k < newCnt; ++k )
								m_syncSpans.insert(firstIdx + k, newSpans[k]);
						}
						if( deltaSrc != 0 || deltaPrv != 0 ) {
							for( qsizetype k = firstIdx + newCnt; k < m_syncSpans.size(); ++k ) {
								m_syncSpans[k].srcPos += deltaSrc;
								m_syncSpans[k].prvPos += deltaPrv;
							}
							shiftKeisenBlocks(oldBlockEnd, deltaPrv, deltaSrc, 0);
							shiftBoxBlocks(oldBlockEnd, deltaPrv, deltaSrc, 0);
						}

						mgr.setLineType(hintSrcLine, newType);
						m_prevSrcCharCount = newTotalSrcChars;
						if( st.hasImages ) m_hasImages = true;
						doc->setModified(false);
						if( QScrollBar *sb = verticalScrollBar() )
							sb->setValue(qMin(prevScroll, sb->maximum()));
						if( outHeadingsChanged )
							*outHeadingsChanged = (oldType == LineMgr::LT_HEADING || newType == LineMgr::LT_HEADING);
						++m_diffLineCount;
						if( m_pageLayoutMode )
							scheduleSyncPageScrollBar();
						return;
					}
				}
			}
		}
	}

	//	Fast Path B: 任意位置（先頭・途中・末尾）での改行による1行→2行分割
	if( !m_async && !m_prevHasMultiLineState
		&& nLines == m_prevSrcLineCount + 1
		&& m_prevSrcLineCount > 0
		&& hintSrcLine >= 1 && hintSrcLine < nLines
		&& m_srcLineToBlock.size() == m_prevSrcLineCount )
	{
		const int ln0 = hintSrcLine - 1;
		const int ln1 = hintSrcLine;
		const LineMgr::LineType oldType0 = mgr.lineType(ln0);
		if( !m_footnoteSrcLines.contains(ln0)
			&& isSimpleLineType(oldType0)
			&& (ln0 == 0 || isSimpleLineType(mgr.lineType(ln0 - 1)))
			&& (ln1 + 1 >= nLines || isSimpleLineType(mgr.lineType(ln1 + 1))) )
		{
			const int bn = m_srcLineToBlock[ln0];
			QTextBlock block = (bn >= 0 && bn < doc->blockCount()) ? doc->findBlockByNumber(bn) : QTextBlock();
			if( isSimpleEditableBlock(block) ) {
				{
					QString line0 = srcDoc->findBlockByNumber(ln0).text();
					if( line0.endsWith(QChar('\n')) ) line0.chop(1);
					if( line0.endsWith(QChar('\r')) ) line0.chop(1);
					QString line1 = srcDoc->findBlockByNumber(ln1).text();
					if( line1.endsWith(QChar('\n')) ) line1.chop(1);
					if( line1.endsWith(QChar('\r')) ) line1.chop(1);
					QString dummyHeading;
					QString dummyNumRest;
					const int lv0 = parseHeading(line0, dummyHeading);
					const bool autoNum0 = (lv0 > 0 && stripAutoHeadingPrefix(dummyHeading, dummyNumRest));
					const int lv1 = parseHeading(line1, dummyHeading);
					const bool autoNum1 = (lv1 > 0 && stripAutoHeadingPrefix(dummyHeading, dummyNumRest));
					const bool safeHeadingForFootnotes = !autoNum0 && !autoNum1
						&& ((m_footnoteSrcLines.isEmpty() && !m_hasToc && !m_hasHeadingNum)
							|| (oldType0 != LineMgr::LT_HEADING && lv0 == 0 && lv1 == 0));
					if( safeHeadingForFootnotes && isSimpleSingleLine(line0) && isSimpleSingleLine(line1) ) {
						const QSignalBlocker blocker(verticalScrollBar());
						const QSignalBlocker selfBlocker(this);
						const int prevScroll = verticalScrollBar() ? verticalScrollBar()->value() : 0;

						const int oldBlockPos = block.position();
						const int oldBlockTextLen = qMax(0, block.length() - 1);

						QTextCursor cursor(doc);
						cursor.beginEditBlock();
						cursor.setPosition(oldBlockPos);
						cursor.setPosition(oldBlockPos + oldBlockTextLen, QTextCursor::KeepAnchor);
						cursor.removeSelectedText();

						ParseState st;
						st.basePt = doc->defaultFont().pointSizeF() > 0.0 ? doc->defaultFont().pointSizeF() : 10.0;
						const int maxWInt = effectiveMaxImageWidth();
						st.maxImgWidth = static_cast<qreal>(maxWInt);
						st.suppressInlineFootnotes = m_pageLayoutMode;
						st.tableHeaderColor = m_tableHeaderColor;
						st.tableZebraColor1 = m_tableZebraColor1;
						st.tableZebraColor2 = m_tableZebraColor2;
						st.headingStyle = m_headingStyle;
						st.isDarkTheme = m_headingDarkMode;
						st.hasEmittedBlock = false;

						QVector<SyncSpan> newSpans;
						const LineMgr::LineType newType0 = parseAndAppendLine(
							cursor, line0, st, ln0, static_cast<int>(mgr.lineStartPos(ln0)), &newSpans);
						const bool emitted0 = st.lastLineEmitted;
						const int bn0 = cursor.block().blockNumber();
						const int blk0Len = cursor.block().length();

						const LineMgr::LineType newType1 = parseAndAppendLine(
							cursor, line1, st, ln1, static_cast<int>(mgr.lineStartPos(ln1)), &newSpans);
						const bool emitted1 = st.lastLineEmitted;
						const int bn1 = cursor.block().blockNumber();
						const int blk1Len = cursor.block().length();
						cursor.endEditBlock();

						if( emitted0 && emitted1 && bn0 == bn && bn1 == bn + 1 ) {
							const int deltaPrv = (blk0Len + blk1Len - 1) - oldBlockTextLen;
							const int deltaSrc = newTotalSrcChars - m_prevSrcCharCount;

							auto itFirst = std::lower_bound(
								m_syncSpans.begin(), m_syncSpans.end(), oldBlockPos,
								[](const SyncSpan &s, int p) { return s.prvPos < p; });
							const int oldBlockEnd = oldBlockPos + oldBlockTextLen;
							auto itEnd = itFirst;
							while( itEnd != m_syncSpans.end() && itEnd->prvPos <= oldBlockEnd )
								++itEnd;

							const qsizetype firstIdx = itFirst - m_syncSpans.begin();
							const qsizetype oldCnt = itEnd - itFirst;
							const qsizetype newCnt = newSpans.size();
							if( oldCnt == newCnt ) {
								for( qsizetype k = 0; k < newCnt; ++k )
									m_syncSpans[firstIdx + k] = newSpans[k];
							} else {
								m_syncSpans.erase(itFirst, itEnd);
								for( qsizetype k = 0; k < newCnt; ++k )
									m_syncSpans.insert(firstIdx + k, newSpans[k]);
							}
							if( deltaSrc != 0 || deltaPrv != 0 ) {
								for( qsizetype k = firstIdx + newCnt; k < m_syncSpans.size(); ++k ) {
									m_syncSpans[k].srcPos += deltaSrc;
									m_syncSpans[k].prvPos += deltaPrv;
								}
							}
							shiftKeisenBlocks(oldBlockEnd, deltaPrv, deltaSrc, 1);
							shiftBoxBlocks(oldBlockEnd, deltaPrv, deltaSrc, 1);

							m_srcLineToBlock.insert(ln1, bn1);
							for( int k = ln1 + 1; k < m_srcLineToBlock.size(); ++k ) {
								if( m_srcLineToBlock[k] >= 0 )
									++m_srcLineToBlock[k];
							}
							if( bn1 <= m_blockToSrcLine.size() )
								m_blockToSrcLine.insert(bn1, ln1);
							else {
								m_blockToSrcLine.resize(bn1 + 1, ln1);
								m_blockToSrcLine[bn1] = ln1;
							}
							for( int k = bn1 + 1; k < m_blockToSrcLine.size(); ++k )
								++m_blockToSrcLine[k];
							if( !m_footnoteSrcLines.isEmpty() ) {
								QSet<int> shifted;
								shifted.reserve(m_footnoteSrcLines.size());
								for( int fnLn : m_footnoteSrcLines )
									shifted.insert(fnLn >= ln1 ? (fnLn + 1) : fnLn);
								m_footnoteSrcLines = std::move(shifted);
							}

							mgr.setLineType(ln0, newType0);
							mgr.setLineType(ln1, newType1);
							m_prevSrcLineCount = nLines;
							m_prevSrcCharCount = newTotalSrcChars;
							if( st.hasImages ) m_hasImages = true;
							doc->setModified(false);
							if( QScrollBar *sb = verticalScrollBar() )
								sb->setValue(qMin(prevScroll, sb->maximum()));
							if( outHeadingsChanged )
								*outHeadingsChanged = (oldType0 == LineMgr::LT_HEADING || newType0 == LineMgr::LT_HEADING || newType1 == LineMgr::LT_HEADING);
							++m_diffSplitCount;
							if( m_pageLayoutMode )
								scheduleSyncPageScrollBar();
							return;
						}
					}
				}
			}
		}
	}

	//	Fast Path C: 改行削除・1行削除による2行→1行統合（Backspace / Delete / dd 等）
	if( !m_async && !m_prevHasMultiLineState
		&& nLines == m_prevSrcLineCount - 1
		&& nLines > 0
		&& hintSrcLine >= 0 && hintSrcLine < nLines
		&& m_srcLineToBlock.size() == m_prevSrcLineCount )
	{
		const int ln0 = hintSrcLine;
		const LineMgr::LineType oldType0 = mgr.lineType(ln0);
		if( !m_footnoteSrcLines.contains(ln0) && !m_footnoteSrcLines.contains(ln0 + 1)
			&& isSimpleLineType(oldType0)
			&& (ln0 == 0 || isSimpleLineType(mgr.lineType(ln0 - 1)))
			&& (ln0 + 1 >= nLines || isSimpleLineType(mgr.lineType(ln0 + 1))) )
		{
			const int bn0 = m_srcLineToBlock[ln0];
			const int bn1 = m_srcLineToBlock[ln0 + 1];
			if( bn0 >= 0 && bn1 == bn0 + 1 && bn1 < doc->blockCount() ) {
				QTextBlock block0 = doc->findBlockByNumber(bn0);
				QTextBlock block1 = doc->findBlockByNumber(bn1);
				if( isSimpleEditableBlock(block0) && isSimpleEditableBlock(block1) ) {
					{
						QString line0 = srcDoc->findBlockByNumber(ln0).text();
						if( line0.endsWith(QChar('\n')) ) line0.chop(1);
						if( line0.endsWith(QChar('\r')) ) line0.chop(1);
						QString dummyHeading;
						QString dummyNumRest;
						const int lv0 = parseHeading(line0, dummyHeading);
						const bool autoNum0 = (lv0 > 0 && stripAutoHeadingPrefix(dummyHeading, dummyNumRest));
						const bool safeHeadingForFootnotes = !autoNum0
							&& ((m_footnoteSrcLines.isEmpty() && !m_hasToc && !m_hasHeadingNum)
								|| (oldType0 != LineMgr::LT_HEADING && lv0 == 0));
						if( safeHeadingForFootnotes && isSimpleSingleLine(line0) ) {
							const QSignalBlocker blocker(verticalScrollBar());
							const QSignalBlocker selfBlocker(this);
							const int prevScroll = verticalScrollBar() ? verticalScrollBar()->value() : 0;

							const int oldStart = block0.position();
							const int blk0Len = block0.length();
							const int blk1Len = block1.length();
							const int oldEnd = block1.position() + qMax(0, blk1Len - 1);

							QTextCursor cursor(doc);
							cursor.beginEditBlock();
							cursor.setPosition(oldStart);
							cursor.setPosition(oldEnd, QTextCursor::KeepAnchor);
							cursor.removeSelectedText();

							ParseState st;
							st.basePt = doc->defaultFont().pointSizeF() > 0.0 ? doc->defaultFont().pointSizeF() : 10.0;
							const int maxWInt = effectiveMaxImageWidth();
							st.maxImgWidth = static_cast<qreal>(maxWInt);
							st.suppressInlineFootnotes = m_pageLayoutMode;
							st.tableHeaderColor = m_tableHeaderColor;
							st.tableZebraColor1 = m_tableZebraColor1;
							st.tableZebraColor2 = m_tableZebraColor2;
							st.headingStyle = m_headingStyle;
							st.isDarkTheme = m_headingDarkMode;
							st.hasEmittedBlock = false;

							QVector<SyncSpan> newSpans;
							const LineMgr::LineType newType = parseAndAppendLine(
								cursor, line0, st, ln0, static_cast<int>(mgr.lineStartPos(ln0)), &newSpans);
							const int newBlkLen = cursor.block().length();
							cursor.endEditBlock();

							if( st.lastLineEmitted && cursor.block().blockNumber() == bn0 ) {
								const int deltaPrv = newBlkLen - (blk0Len + blk1Len);
								const int deltaSrc = newTotalSrcChars - m_prevSrcCharCount;

								auto itFirst = std::lower_bound(
									m_syncSpans.begin(), m_syncSpans.end(), oldStart,
									[](const SyncSpan &s, int p) { return s.prvPos < p; });
								auto itEnd = itFirst;
								while( itEnd != m_syncSpans.end() && itEnd->prvPos <= oldEnd )
									++itEnd;

								const qsizetype firstIdx = itFirst - m_syncSpans.begin();
								const qsizetype oldCnt = itEnd - itFirst;
								const qsizetype newCnt = newSpans.size();
								if( oldCnt == newCnt ) {
									for( qsizetype k = 0; k < newCnt; ++k )
										m_syncSpans[firstIdx + k] = newSpans[k];
								} else {
									m_syncSpans.erase(itFirst, itEnd);
									for( qsizetype k = 0; k < newCnt; ++k )
										m_syncSpans.insert(firstIdx + k, newSpans[k]);
								}
								if( deltaSrc != 0 || deltaPrv != 0 ) {
									for( qsizetype k = firstIdx + newCnt; k < m_syncSpans.size(); ++k ) {
										m_syncSpans[k].srcPos += deltaSrc;
										m_syncSpans[k].prvPos += deltaPrv;
									}
								}
								shiftKeisenBlocks(oldEnd, deltaPrv, deltaSrc, -1);
								shiftBoxBlocks(oldEnd, deltaPrv, deltaSrc, -1);

								m_srcLineToBlock.removeAt(ln0 + 1);
								for( int k = ln0 + 1; k < m_srcLineToBlock.size(); ++k ) {
									if( m_srcLineToBlock[k] >= 0 )
										--m_srcLineToBlock[k];
								}
								if( bn1 < m_blockToSrcLine.size() )
									m_blockToSrcLine.removeAt(bn1);
								for( int k = bn1; k < m_blockToSrcLine.size(); ++k )
									--m_blockToSrcLine[k];
								if( !m_footnoteSrcLines.isEmpty() ) {
									QSet<int> shifted;
									shifted.reserve(m_footnoteSrcLines.size());
									for( int fnLn : m_footnoteSrcLines )
										shifted.insert(fnLn > ln0 ? (fnLn - 1) : fnLn);
									m_footnoteSrcLines = std::move(shifted);
								}

								mgr.setLineType(ln0, newType);
								m_prevSrcLineCount = nLines;
								m_prevSrcCharCount = newTotalSrcChars;
								if( st.hasImages ) m_hasImages = true;
								doc->setModified(false);
								if( QScrollBar *sb = verticalScrollBar() )
									sb->setValue(qMin(prevScroll, sb->maximum()));
								if( outHeadingsChanged )
									*outHeadingsChanged = true;
								++m_diffMergeCount;
								if( m_pageLayoutMode )
									scheduleSyncPageScrollBar();
								return;
							}
						}
					}
				}
			}
		}
	}

	//	Fast Path S: 脚注等を含む単一行編集を、該当 # / ## セクション単位で部分再構築
	//	※脚注は文書通し連番のため、脚注が存在する文書または脚注編集時は全文再構築へフォールバック
	if( !m_async && !m_prevHasMultiLineState
		&& m_footnoteSrcLines.isEmpty() && !m_hasToc && !m_hasHeadingNum
		&& nLines == m_prevSrcLineCount
		&& hintSrcLine >= 0 && hintSrcLine < nLines
		&& !srcDoc->findBlockByNumber(hintSrcLine).text().contains(QStringLiteral("^["))
		&& m_srcLineToBlock.size() == nLines
		&& mgr.lineType(hintSrcLine) != LineMgr::LT_HEADING )
	{
		auto getTrimmedLine = [srcDoc](int ln) {
			QString s = srcDoc->findBlockByNumber(ln).text();
			if( s.endsWith(QChar('\n')) ) s.chop(1);
			if( s.endsWith(QChar('\r')) ) s.chop(1);
			return s;
		};
		auto isSectionHeading = [&getTrimmedLine, &mgr, hintSrcLine](int ln) {
			if( ln != hintSrcLine && mgr.lineType(ln) != LineMgr::LT_HEADING )
				return false;
			QString dummy;
			const int lv = parseHeading(getTrimmedLine(ln), dummy);
			return lv == 1 || lv == 2;
		};
		if( !isSectionHeading(hintSrcLine) ) {
			int secStartLn = 0;
			for( int ln = hintSrcLine - 1; ln >= 0; --ln ) {
				if( isSectionHeading(ln) ) {
					secStartLn = ln;
					break;
				}
			}
			int secEndLn = nLines;
			for( int ln = hintSrcLine + 1; ln < nLines; ++ln ) {
				if( isSectionHeading(ln) ) {
					secEndLn = ln;
					break;
				}
			}
			bool hasTableInSec = false;
			for( int ln = secStartLn; ln < secEndLn; ++ln ) {
				if( mgr.lineType(ln) == LineMgr::LT_TABLE || mgr.lineType(ln) == LineMgr::LT_CODE_FENCE ) {
					hasTableInSec = true;
					break;
				}
			}
			if( !hasTableInSec ) {
				const QString editedLine = getTrimmedLine(hintSrcLine);
				int dummyBoxIndent = 0;
				BoxOptions dummyBoxOpt;
				QString dummyBoxText;
				if( editedLine.contains(QChar('|'))
					|| editedLine.contains(QChar('$'))
					|| editedLine.contains(QStringLiteral("```"))
					|| editedLine.contains(QStringLiteral("<div"), Qt::CaseInsensitive)
					|| editedLine.contains(QStringLiteral("</div"), Qt::CaseInsensitive)
					|| editedLine.contains(QStringLiteral("<style"), Qt::CaseInsensitive)
					|| editedLine.contains(QStringLiteral("</style"), Qt::CaseInsensitive)
					|| editedLine.trimmed().startsWith(QStringLiteral("Table:"), Qt::CaseInsensitive)
					|| editedLine.trimmed().startsWith(QStringLiteral("::toc"), Qt::CaseInsensitive)
					|| parseBoxLine(editedLine, dummyBoxIndent, dummyBoxOpt, dummyBoxText) )
				{
					hasTableInSec = true;
				}
			}
			if( !hasTableInSec && !(secStartLn == 0 && secEndLn == nLines) ) {
				int firstBn = -1;
				for( int ln = secStartLn; ln < secEndLn; ++ln ) {
					if( m_srcLineToBlock[ln] >= 0 ) {
						firstBn = m_srcLineToBlock[ln];
						break;
					}
				}
				const int endBn = (secEndLn < nLines) ? m_srcLineToBlock[secEndLn] : doc->blockCount();
				bool hasSpecialInSec = false;
				for( const BoxBlockInfo &bb : m_boxBlocks ) {
					if( bb.blockNumber >= firstBn && bb.blockNumber < endBn ) { hasSpecialInSec = true; break; }
				}
				if( !hasSpecialInSec ) {
					for( const KeisenBlockInfo &kb : m_keisenBlocks ) {
						if( kb.blockNumber >= firstBn && kb.blockNumber < endBn ) { hasSpecialInSec = true; break; }
					}
				}
				if( !hasSpecialInSec && firstBn >= 0 && endBn > firstBn && endBn <= doc->blockCount() ) {
					QTextBlock firstBlk = doc->findBlockByNumber(firstBn);
					QTextBlock lastBlk = doc->findBlockByNumber(endBn - 1);
					if( firstBlk.isValid() && lastBlk.isValid() ) {
						QTextCursor cFirst(firstBlk), cLast(lastBlk);
						if( !cFirst.currentTable() && !cFirst.currentList() && !cLast.currentTable() && !cLast.currentList() ) {
							const QSignalBlocker blocker(verticalScrollBar());
							const QSignalBlocker selfBlocker(this);
							const int prevScroll = verticalScrollBar() ? verticalScrollBar()->value() : 0;

							const int oldStart = firstBlk.position();
							const int oldEnd = lastBlk.position() + qMax(0, lastBlk.length() - 1);
							const int oldTotalChars = (lastBlk.position() + lastBlk.length()) - oldStart;

							QStringList secLines(secEndLn);
							QVector<int> secLineStarts(secEndLn, 0);
							for( int ln = secStartLn; ln < secEndLn; ++ln ) {
								secLineStarts[ln] = static_cast<int>(mgr.lineStartPos(ln));
								secLines[ln] = getTrimmedLine(ln);
							}

							QTextCursor cursor(doc);
							cursor.beginEditBlock();
							cursor.setPosition(oldStart);
							cursor.setPosition(oldEnd, QTextCursor::KeepAnchor);
							cursor.removeSelectedText();

							const bool oldIsHeading = (mgr.lineType(hintSrcLine) == LineMgr::LT_HEADING);
							ParseState st;
							st.basePt = doc->defaultFont().pointSizeF() > 0.0 ? doc->defaultFont().pointSizeF() : 10.0;
							const int maxWInt = effectiveMaxImageWidth();
							st.maxImgWidth = static_cast<qreal>(maxWInt);
							st.suppressInlineFootnotes = m_pageLayoutMode;
							st.devicePixelRatio = qMax(1.0, devicePixelRatioF());
							st.textColor = palette().color(QPalette::Text);
							st.tableHeaderColor = m_tableHeaderColor;
							st.tableZebraColor1 = m_tableZebraColor1;
							st.tableZebraColor2 = m_tableZebraColor2;
							st.codeBlockBgColor = m_codeBlockBgColor;
							st.quoteBgColor = m_quoteBgColor;
							st.headingStyle = m_headingStyle;
							st.isDarkTheme = m_headingDarkMode;
							st.hasEmittedBlock = false;
							QSet<int> secFnLines;
							st.footnoteSrcLines = &secFnLines;
							st.dynamicResources = &m_dynamicResources;

							QVector<int> secSrcToBlock(secEndLn, -1);
							QVector<int> secBlockToSrc;
							QVector<SyncSpan> newSpans;
							appendMarkdownLinesRange(cursor, secLines, secLineStarts, secStartLn, secEndLn, st, &mgr, secSrcToBlock, secBlockToSrc, newSpans);
							if( st.inQuote )
								finishBlockMarginIfNeeded(cursor, kBlockQuote);
							if( st.inCodeBlock && st.codeHasLines )
								finishBlockMarginIfNeeded(cursor, kBlockCode);
							flushFootnotesIfNeeded(cursor, st);
							const QTextBlock newLastBlk = cursor.block();
							cursor.endEditBlock();

							if( !st.inCodeBlock && !st.inHtmlComment && !st.inQuote && !st.sawHtmlComment
								&& !st.inStyleBlock && !st.sawStyle && !st.sawDiv && !st.sawMath && !st.sawToc && st.divStack.isEmpty()
								&& st.hasEmittedBlock && newLastBlk.isValid() ) {
								const int newEndBn = newLastBlk.blockNumber() + 1;
								const int deltaBlocks = newEndBn - endBn;
								const int newTotalChars = (newLastBlk.position() + newLastBlk.length()) - oldStart;
								const int deltaPrv = newTotalChars - oldTotalChars;
								const int deltaSrc = newTotalSrcChars - m_prevSrcCharCount;

								auto itFirst = std::lower_bound(
									m_syncSpans.begin(), m_syncSpans.end(), oldStart,
									[](const SyncSpan &s, int p) { return s.prvPos < p; });
								auto itEnd = itFirst;
								while( itEnd != m_syncSpans.end() && itEnd->prvPos <= oldEnd )
									++itEnd;
								const qsizetype firstIdx = itFirst - m_syncSpans.begin();
								m_syncSpans.erase(itFirst, itEnd);
								for( qsizetype k = 0; k < newSpans.size(); ++k )
									m_syncSpans.insert(firstIdx + k, newSpans[k]);
								if( deltaSrc != 0 || deltaPrv != 0 ) {
									for( qsizetype k = firstIdx + newSpans.size(); k < m_syncSpans.size(); ++k ) {
										m_syncSpans[k].srcPos += deltaSrc;
										m_syncSpans[k].prvPos += deltaPrv;
									}
								}
								shiftKeisenBlocks(oldEnd, deltaPrv, deltaSrc, deltaBlocks);
								shiftBoxBlocks(oldEnd, deltaPrv, deltaSrc, deltaBlocks);

								for( int ln = secStartLn; ln < secEndLn; ++ln )
									m_srcLineToBlock[ln] = secSrcToBlock[ln];
								if( deltaBlocks != 0 ) {
									for( int ln = secEndLn; ln < nLines; ++ln ) {
										if( m_srcLineToBlock[ln] >= 0 )
											m_srcLineToBlock[ln] += deltaBlocks;
									}
								}

								const int newBlockCount = newEndBn - firstBn;
								QVector<int> newB2S;
								newB2S.reserve(m_blockToSrcLine.size() + deltaBlocks);
								for( int b = 0; b < firstBn && b < m_blockToSrcLine.size(); ++b )
									newB2S.append(m_blockToSrcLine[b]);
								for( int b = 0; b < newBlockCount; ++b ) {
									const int absBn = firstBn + b;
									const int absLn = (absBn < secBlockToSrc.size() && secBlockToSrc[absBn] >= 0) ? secBlockToSrc[absBn] : secStartLn;
									newB2S.append(absLn);
								}
								for( int b = endBn; b < m_blockToSrcLine.size(); ++b )
									newB2S.append(m_blockToSrcLine[b]);
								m_blockToSrcLine = std::move(newB2S);

								for( int ln = secStartLn; ln < secEndLn; ++ln )
									m_footnoteSrcLines.remove(ln);
								for( int fnLn : secFnLines )
									m_footnoteSrcLines.insert(fnLn);

								m_prevSrcCharCount = newTotalSrcChars;
								if( st.hasImages ) m_hasImages = true;
								doc->setModified(false);
								if( QScrollBar *sb = verticalScrollBar() )
									sb->setValue(qMin(prevScroll, sb->maximum()));
								if( outHeadingsChanged )
									*outHeadingsChanged = (oldIsHeading || mgr.lineType(hintSrcLine) == LineMgr::LT_HEADING);
								++m_diffLineCount;
								if( m_pageLayoutMode )
									scheduleSyncPageScrollBar();
								return;
							}
							//	セクション内で複数行状態が発生した場合は安全に全文再構築へ
							setMarkdown(srcDoc);
							return;
						}
					}
				}
			}
		}
	}

	//	フォールバック: 複数行要素・複数行削除・構造変化時は全文再構築
	setMarkdown(srcDoc);
}
