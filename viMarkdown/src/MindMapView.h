#pragma once

#include <QDateTime>
#include <QHash>
#include <QPair>
#include <QPixmap>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QVector>
#include <QWidget>
#include <functional>
#include <memory>

class QPlainTextEdit;

class MindMapView : public QWidget
{
	Q_OBJECT

public:
	explicit MindMapView(QWidget *parent = nullptr);
	~MindMapView() override = default;

	void setMarkdown(const QString &markdown, const QString &docTitle, const QString &baseDir = QString());
	void setActiveLine(int srcLine);
	void focusWithLine(int srcLine);
	void resetView();
	void zoomStep(int dir);
	int zoomPercent() const { return qRound(m_zoom * 100.0); }
	static QString cheatSheet(bool isJapanese);
	void setViKeybind(bool enabled) { m_viKeybind = enabled; }
	void setDarkMode(bool dark);
	void setShowCornerHint(bool show) { m_showCornerHint = show; update(); }
	void setNodeClickedCallback(std::function<void(int, bool)> cb) { m_onNodeClicked = std::move(cb); }
	void setNodeEditedCallback(std::function<void(int, const QString &)> cb) { m_onNodeEdited = std::move(cb); }
	void setLineInsertedCallback(std::function<void(int, const QString &)> cb) { m_onLineInserted = std::move(cb); }
	void setLinesDeletedCallback(std::function<void(const QVector<QPair<int, int>> &)> cb) { m_onLinesDeleted = std::move(cb); }
	void setUndoRedoCallback(std::function<void(bool)> cb) { m_onUndoRedo = std::move(cb); }
	void setStatusMessageCallback(std::function<void(const QString &)> cb) { m_onStatusMessage = std::move(cb); }

protected:
	bool event(QEvent *event) override;
	void paintEvent(QPaintEvent *event) override;
	void mousePressEvent(QMouseEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void mouseDoubleClickEvent(QMouseEvent *event) override;
	void wheelEvent(QWheelEvent *event) override;
	void showEvent(QShowEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;
	void focusInEvent(QFocusEvent *event) override;
	void focusOutEvent(QFocusEvent *event) override;
	bool eventFilter(QObject *obj, QEvent *event) override;

private:
	struct Node {
		Node *parent = nullptr;
		QString text;
		QString rawPrefix;
		QString rawContent;
		QString collapseKey;
		int srcLine = -1;
		int srcEndLine = -1;
		int headingLevel = 0;	//	1..6 (0 = non-heading)
		int depth = 0;
		int branchIndex = 0;
		bool isList = false;
		bool isCheckbox = false;
		bool checked = false;
		bool isCode = false;
		bool isQuote = false;
		bool isImage = false;
		bool isImagePreview = false;
		bool isGroupDummy = false;
		bool isTable = false;
		bool isAbstract = false;
		bool isAozoraHeading = false;
		QString imagePath;
		QPixmap inlinePixmap;
		QSizeF imageDisplaySize;
		QVector<QStringList> tableRows;
		QVector<Qt::Alignment> tableAligns;
		QVector<qreal> tableColWidths;
		QVector<qreal> tableRowHeights;
		int tableHeaderRows = 1;
		bool collapsed = false;
		int hiddenCount = 0;
		QRectF rect;
		QRectF toggleRect;
		qreal subtreeHeight = 0.0;
		qreal subtreeTop = 0.0;
		qreal subtreeBottom = 0.0;
		QVector<std::shared_ptr<Node>> children;
	};

	void rebuildLayout();
	qreal measureNode(Node &node, int depth, int branchIdx);
	void positionNode(Node &node, qreal x, qreal yTop);
	int countDescendants(const Node &node) const;
	void drawSubtree(QPainter &p, const Node &node, const QRectF &visRect) const;
	void applyInlineEditTheme();
	Node *hitTestToggle(Node &node, const QPointF &scenePt);
	Node *hitTestNode(Node &node, const QPointF &scenePt);
	Node *findNodeByKey(Node &node, const QString &key, bool visibleOnly) const;
	Node *findNodeByLine(Node &node, int srcLine) const;
	Node *findNearestNodeByLine(Node &node, int srcLine) const;
	void collectLineRange(const Node &node, int &minLine, int &maxLine) const;
	void collectVisibleNodes(Node &node, QVector<Node *> &out) const;
	void selectNode(Node *node, bool notifyEditor, bool focusEditor = false, bool keepSelection = false);
	void updateRangeSelection(Node *anchor, Node *target);
	void setNodeCollapsedState(Node *node, bool collapsed);
	void toggleNode(Node *node);
	void foldByHeadingLevel(int minLevel);
	void ensureNodeVisible(const Node &node);
	enum class EditStartMode { SelectAll, Start, End };
	void startInlineEdit(Node *node, EditStartMode mode = EditStartMode::SelectAll);
	void updateInlineEditGeometry(const Node &node);
	void finishInlineEdit(bool commit);
	void insertSiblingNode(Node *cur, bool after);
	QPointF widgetToScene(const QPointF &pt) const;

	struct CachedImage {
		QPixmap pixmap;
		QDateTime lastModified;
	};

	std::shared_ptr<Node> m_root;
	QSet<QString> m_collapsedKeys;
	QSet<QString> m_expandedImageKeys;
	QString m_baseDir;
	QString m_lastDocIdentity;
	bool m_darkMode = false;
	bool m_showCornerHint = true;
	mutable QHash<QString, CachedImage> m_imageCache;
	const QPixmap &loadImageCached(const QString &path, bool checkDisk = false) const;
	int m_activeLine = -1;
	QString m_currentKey;
	QString m_selectionAnchorKey;
	QSet<QString> m_selectedKeys;
	bool m_viKeybind = false;
	bool m_pendingG = false;
	bool m_pendingZ = false;
	QPlainTextEdit *m_inlineEdit = nullptr;
	int m_editingSrcLine = -1;
	bool m_editingVirtualRoot = false;
	QString m_editingPrefix;
	QString m_editingOrigContent;
	QString m_editingCollapseKey;
	QString m_editingBreakToken;
	bool m_finishingEdit = false;
	qreal m_zoom = 1.0;
	QPointF m_pan = QPointF(32.0, 32.0);
	bool m_panInitialized = false;
	bool m_dragging = false;
	bool m_dragMoved = false;
	QPoint m_dragStartPos;
	QPointF m_dragStartPan;
	Node *m_pressedNode = nullptr;
	Node *m_pressedToggle = nullptr;
	std::function<void(int, bool)> m_onNodeClicked;
	std::function<void(int, const QString &)> m_onNodeEdited;
	std::function<void(int, const QString &)> m_onLineInserted;
	std::function<void(const QVector<QPair<int, int>> &)> m_onLinesDeleted;
	std::function<void(bool)> m_onUndoRedo;
	std::function<void(const QString &)> m_onStatusMessage;
};
