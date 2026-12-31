#include "MathRenderer.h"

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifdef TRANSPARENT
#undef TRANSPARENT
#endif
#endif

#include "latex.h"
#include "core/formula.h"
#include "platform/qt/graphic_qt.h"
#include "utils/exceptions.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QPainter>
#include <cmath>
#include <exception>
#include <memory>

namespace {

bool g_initialized = false;
bool g_initAttempted = false;
QString g_initError;
QHash<QString, MathRenderResult> g_cache;

QString findMicroTexResDir()
{
	const QString exeDir = QCoreApplication::applicationDirPath();
	const QString cwd = QDir::currentPath();
	const QStringList candidates = {
		QDir::cleanPath(exeDir + QStringLiteral("/res")),
		QDir::cleanPath(exeDir + QStringLiteral("/../res")),
		QDir::cleanPath(exeDir + QStringLiteral("/../../3rdparty/MicroTeX/res")),
		QDir::cleanPath(exeDir + QStringLiteral("/../../../viMarkdown/3rdparty/MicroTeX/res")),
		QDir::cleanPath(exeDir + QStringLiteral("/../../viMarkdown/3rdparty/MicroTeX/res")),
		QDir::cleanPath(cwd + QStringLiteral("/res")),
		QDir::cleanPath(cwd + QStringLiteral("/3rdparty/MicroTeX/res")),
		QDir::cleanPath(cwd + QStringLiteral("/viMarkdown/3rdparty/MicroTeX/res")),
	};
	for( const QString &dir : candidates ) {
		if( QFileInfo::exists(dir + QStringLiteral("/.clatexmath-res_root")) )
			return dir;
	}
	return QString();
}

bool ensureInitialized()
{
	if( g_initialized )
		return true;
	if( g_initAttempted )
		return false;
	g_initAttempted = true;
	const QString resDir = findMicroTexResDir();
	if( resDir.isEmpty() ) {
		g_initError = QStringLiteral("MicroTeX res directory not found");
		return false;
	}
	try {
#ifdef Q_OS_WIN
		std::string initDir;
		const std::wstring wNative = QDir::toNativeSeparators(resDir).toStdWString();
		const DWORD shortLen = GetShortPathNameW(wNative.c_str(), nullptr, 0);
		if( shortLen > 0 ) {
			std::wstring wShort(shortLen, L'\0');
			const DWORD got = GetShortPathNameW(wNative.c_str(), wShort.data(), shortLen);
			if( got > 0 && got < shortLen ) {
				wShort.resize(got);
				initDir = QString::fromStdWString(wShort).toLocal8Bit().toStdString();
			}
		}
		if( initDir.empty() )
			initDir = QDir::toNativeSeparators(resDir).toLocal8Bit().toStdString();
		tex::LaTeX::init(initDir);
#else
		tex::LaTeX::init(resDir.toLocal8Bit().toStdString());
#endif
		g_initialized = true;
		return true;
	} catch( const std::exception &e ) {
		g_initError = QString::fromUtf8(e.what());
		return false;
	} catch( ... ) {
		g_initError = QStringLiteral("MicroTeX init failed");
		return false;
	}
}

} // namespace

MathRenderResult MathRenderer::render(
	const QString &formula,
	bool displayMode,
	qreal textPt,
	const QColor &fgColor,
	qreal devicePixelRatio,
	qreal maxWidthPx)
{
	MathRenderResult out;
	const QString trimmed = formula.trimmed();
	if( trimmed.isEmpty() )
		return out;

	//	MicroTeX の setTextSize() はピクセル単位（Font_qt::setPixelSize）のため pt → px (96/72) へ換算する
	const qreal bodyPx = textPt * (96.0 / 72.0);
	const qreal effPx = qBound(6.0, bodyPx * (displayMode ? 1.25 : 1.08), 128.0);
	const qreal dpr = qBound(2.0, devicePixelRatio, 4.0);
	const QColor fg = fgColor.isValid() ? fgColor : QColor(Qt::black);
	const int maxWKey = (displayMode && maxWidthPx > 0.0) ? qRound(maxWidthPx) : 0;

	const QString cacheKey = QStringLiteral("%1|%2|%3|%4|%5|%6")
		.arg(displayMode ? 1 : 0)
		.arg(qRound(effPx * 10.0))
		.arg(fg.rgba(), 0, 16)
		.arg(qRound(dpr * 100.0))
		.arg(maxWKey)
		.arg(trimmed);
	auto it = g_cache.constFind(cacheKey);
	if( it != g_cache.constEnd() )
		return it.value();

	if( !ensureInitialized() ) {
		out.error = g_initError;
		return out;
	}

	try {
		tex::Formula texFormula(trimmed.toStdWString());
		tex::TeXRenderBuilder builder;
		builder.setStyle(displayMode ? tex::TexStyle::display : tex::TexStyle::text)
			.setTextSize(static_cast<float>(effPx))
			.setForeground(tex::argb(fg.alpha(), fg.red(), fg.green(), fg.blue()));
		if( displayMode && maxWidthPx > 0.0 ) {
			builder.setWidth(tex::UnitType::pixel, static_cast<float>(maxWidthPx), tex::Alignment::center)
				.setLineSpace(tex::UnitType::pixel, static_cast<float>(effPx * 0.4));
		}
		std::unique_ptr<tex::TeXRender> r(builder.build(texFormula));
		if( !r ) {
			out.error = QStringLiteral("Failed to build formula");
			return out;
		}

		const int rw = qMax(1, r->getWidth());
		const int rh = qMax(1, r->getHeight());
		const int rd = qMax(0, r->getDepth());

		int padLeft = displayMode ? 4 : 2;
		int padRight = displayMode ? 4 : 2;
		int padTop = displayMode ? 4 : 1;
		int padBot = displayMode ? 4 : 1;

		if( !displayMode ) {
			//	QTextCharFormat::AlignMiddle 時に数式ベースラインと本文ベースラインを一致させる上下余白を算出
			const int ascent = qMax(0, rh - rd);
			const int midOffset = qRound(bodyPx * 0.28);
			const int diff = (rd + 2 * midOffset) - ascent;
			if( diff > 0 ) {
				padTop += diff;
			} else if( diff < 0 ) {
				padBot += -diff;
			}
		}

		const qreal logW = qBound(1.0, static_cast<qreal>(rw + padLeft + padRight), 4096.0);
		const qreal logH = qBound(1.0, static_cast<qreal>(rh + padTop + padBot), 4096.0);
		const qreal effDpr = (logW * dpr <= 4096.0 && logH * dpr <= 4096.0)
			? dpr
			: qMax(1.0, qMin(dpr, qMin(4096.0 / logW, 4096.0 / logH)));
		const int pxW = qMax(1, qRound(logW * effDpr));
		const int pxH = qMax(1, qRound(logH * effDpr));

		QImage img(pxW, pxH, QImage::Format_ARGB32_Premultiplied);
		if( img.isNull() ) {
			out.error = QStringLiteral("Image allocation failed");
			return out;
		}
		img.setDevicePixelRatio(effDpr);
		img.fill(Qt::transparent);

		QPainter painter(&img);
		painter.setRenderHint(QPainter::Antialiasing, true);
		painter.setRenderHint(QPainter::TextAntialiasing, true);
		painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
		tex::Graphics2D_qt g2(&painter);
		r->draw(g2, padLeft, padTop);
		painter.end();

		out.image = std::move(img);
		out.logicalWidth = logW;
		out.logicalHeight = logH;
		out.depthPx = static_cast<qreal>(rd);
		out.ok = true;
	} catch( const tex::ex_tex &e ) {
		out.error = QString::fromUtf8(e.what());
	} catch( const std::exception &e ) {
		out.error = QString::fromUtf8(e.what());
	} catch( ... ) {
		out.error = QStringLiteral("Unknown math error");
	}

	if( g_cache.size() >= 512 )
		g_cache.clear();
	g_cache.insert(cacheKey, out);
	return out;
}

void MathRenderer::clearCache()
{
	g_cache.clear();
}

void MathRenderer::release()
{
	g_cache.clear();
	if( g_initialized ) {
		try {
			tex::LaTeX::release();
		} catch( ... ) {
		}
		g_initialized = false;
	}
	g_initAttempted = false;
	g_initError.clear();
}
