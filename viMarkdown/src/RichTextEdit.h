#pragma once

#include <QAbstractScrollArea>
#include <QUrl>

class QPaintEvent;
class QResizeEvent;

class RichTextEdit : public QAbstractScrollArea
{
	Q_OBJECT
public:
	explicit RichTextEdit(QWidget *parent = nullptr);
	~RichTextEdit() override;

	void setReadOnly(bool ro);
	bool isReadOnly() const { return m_readOnly; }

	virtual void clear();
	virtual void copy();
	virtual void selectAll();

	void setBaseUrl(const QUrl &url) { m_baseUrl = url; }
	QUrl baseUrl() const { return m_baseUrl; }

	virtual void setZoomPercent(int percent);
	int zoomPercent() const { return m_zoomPercent; }
	qreal zoomScale() const { return m_zoomPercent / 100.0; }

signals:
	void cursorPositionChanged();
	void selectionChanged();
	void copyAvailable(bool yes);

protected:
	void paintEvent(QPaintEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;

	bool m_readOnly = false;
	QUrl m_baseUrl;
	int m_zoomPercent = 100;
};
