#include "SlideShow.h"
#include "MarkdownPreview.h"

#include <QEvent>
#include <QFont>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QScrollBar>
#include <QVBoxLayout>

namespace {
bool isFenceLine(const QString &line)
{
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') )
		++i;
	return QStringView(line).mid(i).startsWith(u"```");
}

//	# または ## 見出し（先頭空白 0〜3 個許容、### 以下は false）
bool isSlideHeading(const QString &line)
{
	qsizetype lead = 0;
	while( lead < line.size() && lead < 3 && line[lead] == QChar(' ') )
		++lead;
	qsizetype i = lead;
	while( i < line.size() && (i - lead) < 6 && line[i] == QChar('#') )
		++i;
	const qsizetype level = i - lead;
	if( level != 1 && level != 2 )
		return false;
	return i == line.size() || line[i] == QChar(' ') || line[i] == QChar('\t');
}

//	水平線 ---（先頭空白 0〜3 個 + '-' が 3 個以上 + 空白のみ）
bool isHorizontalRule(const QString &line)
{
	qsizetype i = 0;
	while( i < line.size() && i < 3 && line[i] == QChar(' ') )
		++i;
	int dashes = 0;
	for( ; i < line.size(); ++i ) {
		if( line[i] == QChar('-') )
			++dashes;
		else if( line[i] != QChar(' ') && line[i] != QChar('\t') )
			return false;
	}
	return dashes >= 3;
}
} // namespace

SlideShow::SlideShow(QWidget *parent)
	: QWidget(parent)
{
	setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
	setAttribute(Qt::WA_DeleteOnClose, true);
	setFocusPolicy(Qt::StrongFocus);
	setStyleSheet(QStringLiteral("SlideShow { background-color: #FFFFFF; }"));

	auto *rootLayout = new QVBoxLayout(this);
	rootLayout->setContentsMargins(72, 48, 72, 24);
	rootLayout->setSpacing(12);

	m_preview = new MarkdownPreview(this);
	m_preview->setReadOnly(true);
	m_preview->setFrameStyle(QFrame::NoFrame);
	m_preview->setTextInteractionFlags(Qt::TextBrowserInteraction);
	m_preview->setStyleSheet(QStringLiteral("QTextEdit { background-color: #FFFFFF; border: none; }"));
	m_preview->setFocusPolicy(Qt::NoFocus);
	m_preview->setFontSizeChangeCallback([this](int delta) {
		adjustFontSize(delta * 2);
	});
	m_preview->installEventFilter(this);
	m_preview->viewport()->installEventFilter(this);
	rootLayout->addWidget(m_preview, 1);

	auto *footerLayout = new QHBoxLayout();
	footerLayout->setContentsMargins(4, 0, 4, 0);
	m_hintLabel = new QLabel(QStringLiteral("←/→ Space: Page   +/-: Font   Home/End: First/Last   Esc: Exit"), this);
	m_hintLabel->setStyleSheet(QStringLiteral("color: #888888; font-size: 12px;"));
	m_pageLabel = new QLabel(this);
	m_pageLabel->setStyleSheet(QStringLiteral("color: #555555; font-size: 14px; font-weight: bold;"));
	footerLayout->addWidget(m_hintLabel);
	footerLayout->addStretch(1);
	footerLayout->addWidget(m_pageLabel);
	rootLayout->addLayout(footerLayout);
}

void SlideShow::setSlidesFromMarkdown(
	const QString &markdown,
	int cursorLine,
	bool startFromCursor,
	const QUrl &baseUrl,
	const QString &fontFamily,
	const QColor &tableHeader,
	const QColor &tableZebra1,
	const QColor &tableZebra2,
	const QColor &codeBg,
	const QColor &quoteBg)
{
	m_fontFamily = fontFamily;
	m_preview->document()->setBaseUrl(baseUrl);
	m_preview->setTableColors(tableHeader, tableZebra1, tableZebra2);
	m_preview->setBlockBgColors(codeBg, quoteBg);
	applySlideFont();

	const QStringList rawLines = markdown.split(QChar('\n'));
	m_slides.clear();
	QVector<int> slideStartLines;
	QVector<int> slideEndLines;

	QStringList curLines;
	int curStart = 0;
	bool inCodeBlock = false;
	auto flushSlide = [&](int endLine) {
		bool hasContent = false;
		for( const QString &l : curLines ) {
			if( !l.trimmed().isEmpty() ) {
				hasContent = true;
				break;
			}
		}
		if( hasContent ) {
			m_slides.append(curLines.join(QChar('\n')));
			slideStartLines.append(curStart);
			slideEndLines.append(endLine);
		}
		curLines.clear();
	};

	for( int ln = 0; ln < rawLines.size(); ++ln ) {
		QString line = rawLines[ln];
		if( line.endsWith(QChar('\r')) ) line.chop(1);

		if( isFenceLine(line) ) {
			inCodeBlock = !inCodeBlock;
			if( curLines.isEmpty() ) curStart = ln;
			curLines.append(line);
			continue;
		}
		if( !inCodeBlock ) {
			if( isHorizontalRule(line) ) {
				flushSlide(ln - 1);
				curStart = ln + 1;
				continue;
			}
			if( isSlideHeading(line) ) {
				flushSlide(ln - 1);
				curStart = ln;
				curLines.append(line);
				continue;
			}
		}
		if( curLines.isEmpty() ) curStart = ln;
		curLines.append(line);
	}
	flushSlide(static_cast<int>(rawLines.size()) - 1);

	if( m_slides.isEmpty() ) {
		m_slides.append(QString());
		slideStartLines.append(0);
		slideEndLines.append(0);
	}

	int startIndex = 0;
	if( startFromCursor ) {
		for( int i = 0; i < slideStartLines.size(); ++i ) {
			if( cursorLine >= slideStartLines[i] )
				startIndex = i;
			else
				break;
		}
	}
	m_currentIndex = qBound(0, startIndex, static_cast<int>(m_slides.size()) - 1);
}

void SlideShow::startPresentation()
{
	showFullScreen();
	raise();
	activateWindow();
	setFocus();
	showSlide(m_currentIndex);
}

void SlideShow::applySlideFont()
{
	QFont f = m_preview->font();
	if( !m_fontFamily.isEmpty() )
		f.setFamily(m_fontFamily);
	f.setPointSize(m_fontPointSize);
	m_preview->setFont(f);
	m_preview->document()->setDefaultFont(f);
}

void SlideShow::adjustFontSize(int deltaPt)
{
	const int nextPt = qBound(12, m_fontPointSize + deltaPt, 72);
	if( nextPt == m_fontPointSize )
		return;
	m_fontPointSize = nextPt;
	applySlideFont();
	showSlide(m_currentIndex);
}

void SlideShow::showSlide(int index)
{
	if( m_slides.isEmpty() )
		return;
	m_currentIndex = qBound(0, index, static_cast<int>(m_slides.size()) - 1);
	m_preview->setMarkdown(m_slides[m_currentIndex]);
	if( QScrollBar *sb = m_preview->verticalScrollBar() )
		sb->setValue(sb->minimum());
	m_pageLabel->setText(QStringLiteral("%1 / %2").arg(m_currentIndex + 1).arg(m_slides.size()));
}

void SlideShow::keyPressEvent(QKeyEvent *event)
{
	switch( event->key() ) {
	case Qt::Key_Escape:
	case Qt::Key_Q:
	case Qt::Key_F12:
		close();
		event->accept();
		return;
	case Qt::Key_Right:
	case Qt::Key_Space:
	case Qt::Key_PageDown:
	case Qt::Key_Return:
	case Qt::Key_Enter:
	case Qt::Key_L:
	case Qt::Key_J:
		if( m_currentIndex + 1 < m_slides.size() )
			showSlide(m_currentIndex + 1);
		event->accept();
		return;
	case Qt::Key_Left:
	case Qt::Key_Backspace:
	case Qt::Key_PageUp:
	case Qt::Key_H:
	case Qt::Key_K:
		if( m_currentIndex > 0 )
			showSlide(m_currentIndex - 1);
		event->accept();
		return;
	case Qt::Key_Home:
		showSlide(0);
		event->accept();
		return;
	case Qt::Key_End:
		showSlide(static_cast<int>(m_slides.size()) - 1);
		event->accept();
		return;
	case Qt::Key_Plus:
	case Qt::Key_Equal:
		adjustFontSize(2);
		event->accept();
		return;
	case Qt::Key_Minus:
		adjustFontSize(-2);
		event->accept();
		return;
	case Qt::Key_0:
		m_fontPointSize = 26;
		applySlideFont();
		showSlide(m_currentIndex);
		event->accept();
		return;
	default:
		break;
	}
	QWidget::keyPressEvent(event);
}

bool SlideShow::eventFilter(QObject *obj, QEvent *event)
{
	if( (obj == m_preview || obj == m_preview->viewport()) && event->type() == QEvent::KeyPress ) {
		keyPressEvent(static_cast<QKeyEvent *>(event));
		return true;
	}
	return QWidget::eventFilter(obj, event);
}
