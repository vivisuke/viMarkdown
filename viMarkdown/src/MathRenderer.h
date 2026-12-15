#pragma once

#include <QColor>
#include <QImage>
#include <QString>

struct MathRenderResult {
	QImage image;
	qreal logicalWidth = 0.0;
	qreal logicalHeight = 0.0;
	qreal depthPx = 0.0;
	bool ok = false;
	QString error;
};

class MathRenderer {
public:
	static MathRenderResult render(
		const QString &formula,
		bool displayMode,
		qreal textPt,
		const QColor &fgColor,
		qreal devicePixelRatio = 1.0,
		qreal maxWidthPx = 0.0);

	static void clearCache();
	static void release();
};
