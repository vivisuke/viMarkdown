#pragma once

#include <QAbstractScrollArea>
#include <QMarginsF>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QUrl>
#include <QVector>
#include <functional>
#include <memory>
#include <vector>

class QEvent;
class QPaintEvent;
class QResizeEvent;
class QTextLayout;
class QWheelEvent;

class RichTextEdit : public QAbstractScrollArea
{
	Q_OBJECT
public:
	explicit RichTextEdit(QWidget *parent = nullptr);
	~RichTextEdit() override;

	void setReadOnly(bool ro);
	bool isReadOnly() const { return m_readOnly; }

	void setPlainText(const QString &text);
	QString toPlainText() const { return m_plainText; }

	//	テキストを割り付ける矩形領域（論理座標・複数指定で多段組／複数フレームへ順に流し込む）
	//	各矩形の height() <= 0 の場合は高さ無制限として扱う。空の場合はビューポート幅の単一矩形を使用。
	void setLayoutRects(const QVector<QRectF> &rects);
	const QVector<QRectF> &layoutRects() const { return m_layoutRects; }
	void clearLayoutRects();

	//	ページ単位の多段組レイアウト（1ページあたり columns 段の割付矩形を自動生成し、溢れたら次ページを自動追加）
	void setPageColumnsLayout(const QSizeF &pageSize, const QMarginsF &margins, int columns, qreal columnGap = 24.0, qreal pageGap = 24.0);
	void clearPageColumnsLayout();
	bool isPageColumnsLayout() const { return m_pageColumnsEnabled; }

	void relayout();

	virtual void clear();
	virtual void copy();
	virtual void selectAll();

	void setBaseUrl(const QUrl &url) { m_baseUrl = url; }
	QUrl baseUrl() const { return m_baseUrl; }

	virtual void setZoomPercent(int percent);
	int zoomPercent() const { return m_zoomPercent; }
	qreal zoomScale() const { return m_zoomPercent / 100.0; }

	void setFontSizeChangeCallback(std::function<void(int)> cb) { m_onFontSizeChange = std::move(cb); }
	void setZoomChangeCallback(std::function<void(int)> cb) { m_onZoomChange = std::move(cb); }

signals:
	void cursorPositionChanged();
	void selectionChanged();
	void copyAvailable(bool yes);

protected:
	void paintEvent(QPaintEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	void wheelEvent(QWheelEvent *event) override;
	void changeEvent(QEvent *event) override;

	void updateScrollBars();

	struct ParagraphBlock {
		QString text;
		std::unique_ptr<QTextLayout> layout;
		qreal minY = 0.0;
		qreal maxY = 0.0;
	};

	bool m_readOnly = false;
	QUrl m_baseUrl;
	int m_zoomPercent = 100;
	QString m_plainText;
	QVector<QRectF> m_layoutRects;
	bool m_pageColumnsEnabled = false;
	QSizeF m_pageSize = QSizeF(794.0, 1123.0);
	QMarginsF m_pageMargins = QMarginsF(48.0, 48.0, 48.0, 48.0);
	int m_columnCount = 1;
	qreal m_columnGap = 24.0;
	qreal m_pageGap = 24.0;
	QVector<QRectF> m_pageRects;
	std::vector<ParagraphBlock> m_blocks;
	qreal m_contentWidth = 0.0;
	qreal m_contentHeight = 0.0;
	qreal m_margin = 16.0;
	qreal m_paragraphSpacing = 4.0;
	std::function<void(int)> m_onFontSizeChange;
	std::function<void(int)> m_onZoomChange;
};
