#pragma once

#include "MarkdownPreviewQ.h"

#include <QColor>
#include <QStringList>
#include <QUrl>
#include <QVector>
#include <QWidget>

class QLabel;

class SlideShow : public QWidget
{
	Q_OBJECT

public:
	explicit SlideShow(QWidget *parent = nullptr);
	~SlideShow() override = default;

	void setHeadingStyle(const MarkdownPreview::HeadingStyle &style, bool darkMode = false);

	void setSlidesFromMarkdown(
		const QString &markdown,
		int cursorLine,
		bool startFromCursor,
		const QUrl &baseUrl,
		const QString &fontFamily,
		const QColor &tableHeader,
		const QColor &tableZebra1,
		const QColor &tableZebra2,
		const QColor &codeBg,
		const QColor &quoteBg);

	void startPresentation();

protected:
	void keyPressEvent(QKeyEvent *event) override;
	bool eventFilter(QObject *obj, QEvent *event) override;

private:
	void showSlide(int index);
	void adjustFontSize(int deltaPt);
	void applySlideFont();

	MarkdownPreviewQ *m_preview = nullptr;
	QLabel *m_hintLabel = nullptr;
	QLabel *m_pageLabel = nullptr;
	QStringList m_slides;
	int m_currentIndex = 0;
	QString m_fontFamily;
	int m_fontPointSize = 26;
};
