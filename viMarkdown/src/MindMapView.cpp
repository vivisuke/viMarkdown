#include "MindMapView.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFocusEvent>
#include <QFont>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QShowEvent>
#include <QStyleHints>
#include <QUrl>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include "lunasvg.h"

namespace {
constexpr qreal kMaxNodeTextWidth = 260.0;
constexpr qreal kMaxImageWidth = 320.0;
constexpr qreal kMaxImageHeight = 220.0;
constexpr qreal kImagePad = 6.0;
constexpr qreal kMaxTableColWidth = 180.0;
constexpr qreal kTableCellPadX = 8.0;
constexpr qreal kTableCellPadY = 4.0;
constexpr qreal kNodePadX = 12.0;
constexpr qreal kNodePadY = 6.0;
constexpr qreal kNodeGapX = 48.0;
constexpr qreal kNodeGapY = 12.0;
constexpr qreal kToggleRadius = 8.5;

struct NodeStyle {
	QColor bg;
	QColor border;
	QColor text;
	QColor edge;
	QColor toggle;
	qreal penW = 1.4;
};

NodeStyle styleForNode(int depth, int headingLevel, bool isList, bool isCheckbox, bool checked, bool isCode, bool isQuote, bool isImage, bool isImagePreview, bool isTable, bool dark)
{
	if( dark ) {
		if( depth == 0 ) {
			return { QColor(0x2B, 0x4C, 0x7E), QColor(0x60, 0xA5, 0xFA), QColor(0xF8, 0xFA, 0xFC),
					 QColor(0x94, 0xA3, 0xB8), QColor(0x64, 0x74, 0x8B), 2.0 };
		}
		if( isTable ) {
			return { QColor(0x22, 0x25, 0x2C), QColor(0x64, 0x74, 0x8B), QColor(0xE5, 0xE7, 0xEB),
					 QColor(0x64, 0x74, 0x8B), QColor(0x64, 0x74, 0x8B), 1.4 };
		}
		if( isImagePreview ) {
			return { QColor(0x22, 0x25, 0x2C), QColor(0x22, 0xD3, 0xEE), QColor(0x94, 0xA3, 0xB8),
					 QColor(0x22, 0xD3, 0xEE), QColor(0x22, 0xD3, 0xEE), 1.4 };
		}
		if( isImage ) {
			return { QColor(0x16, 0x35, 0x42), QColor(0x22, 0xD3, 0xEE), QColor(0xCF, 0xFA, 0xFE),
					 QColor(0x22, 0xD3, 0xEE), QColor(0x22, 0xD3, 0xEE), 1.5 };
		}
		if( headingLevel == 1 || headingLevel == 2 ) {
			return { QColor(0x1E, 0x33, 0x52), QColor(0x60, 0xA5, 0xFA), QColor(0xE2, 0xE8, 0xF0),
					 QColor(0x60, 0xA5, 0xFA), QColor(0x60, 0xA5, 0xFA), 1.8 };
		}
		if( headingLevel >= 3 ) {
			return { QColor(0x2E, 0x23, 0x49), QColor(0xA7, 0x8B, 0xFA), QColor(0xE2, 0xE8, 0xF0),
					 QColor(0xA7, 0x8B, 0xFA), QColor(0xA7, 0x8B, 0xFA), 1.6 };
		}
		if( isCheckbox ) {
			if( checked ) {
				return { QColor(0x18, 0x33, 0x24), QColor(0x4A, 0xDE, 0x80), QColor(0xBB, 0xF7, 0xD0),
						 QColor(0x4A, 0xDE, 0x80), QColor(0x22, 0xC5, 0x5E), 1.4 };
			}
			return { QColor(0x3B, 0x2E, 0x16), QColor(0xFB, 0xBF, 0x24), QColor(0xFE, 0xF3, 0xC7),
					 QColor(0xFB, 0xBF, 0x24), QColor(0xFB, 0xBF, 0x24), 1.4 };
		}
		if( isList ) {
			return { QColor(0x14, 0x33, 0x2B), QColor(0x34, 0xD3, 0x99), QColor(0xE5, 0xE7, 0xEB),
					 QColor(0x34, 0xD3, 0x99), QColor(0x34, 0xD3, 0x99), 1.4 };
		}
		if( isQuote ) {
			return { QColor(0x1C, 0x2C, 0x40), QColor(0x60, 0xA5, 0xFA), QColor(0xE5, 0xE7, 0xEB),
					 QColor(0x60, 0xA5, 0xFA), QColor(0x60, 0xA5, 0xFA), 1.4 };
		}
		if( isCode ) {
			return { QColor(0x2B, 0x2E, 0x36), QColor(0x6B, 0x72, 0x80), QColor(0xD1, 0xD5, 0xDB),
					 QColor(0x6B, 0x72, 0x80), QColor(0x9C, 0xA3, 0xAF), 1.4 };
		}
		return { QColor(0x26, 0x29, 0x32), QColor(0x4B, 0x55, 0x63), QColor(0xE5, 0xE7, 0xEB),
				 QColor(0x64, 0x74, 0x8B), QColor(0x94, 0xA3, 0xB8), 1.3 };
	}
	if( depth == 0 ) {
		return { QColor(0x1E, 0x3A, 0x5F), QColor(0x1E, 0x3A, 0x5F), Qt::white,
				 QColor(0x64, 0x74, 0x8B), QColor(0x47, 0x55, 0x69), 2.0 };
	}
	if( isTable ) {
		return { Qt::white, QColor(0x64, 0x74, 0x8B), QColor(0x1F, 0x29, 0x37),
				 QColor(0x64, 0x74, 0x8B), QColor(0x64, 0x74, 0x8B), 1.4 };
	}
	if( isImagePreview ) {
		return { Qt::white, QColor(0x06, 0xB6, 0xD4), QColor(0x64, 0x74, 0x8B),
				 QColor(0x06, 0xB6, 0xD4), QColor(0x06, 0xB6, 0xD4), 1.4 };
	}
	if( isImage ) {
		return { QColor(0xEC, 0xFE, 0xFF), QColor(0x06, 0xB6, 0xD4), QColor(0x16, 0x4E, 0x63),
				 QColor(0x06, 0xB6, 0xD4), QColor(0x06, 0xB6, 0xD4), 1.5 };
	}
	if( headingLevel == 1 || headingLevel == 2 ) {
		return { QColor(0xDB, 0xEA, 0xFE), QColor(0x3B, 0x82, 0xF6), QColor(0x1E, 0x29, 0x3B),
				 QColor(0x3B, 0x82, 0xF6), QColor(0x3B, 0x82, 0xF6), 1.8 };
	}
	if( headingLevel >= 3 ) {
		return { QColor(0xED, 0xE9, 0xFE), QColor(0x8B, 0x5C, 0xF6), QColor(0x1E, 0x29, 0x3B),
				 QColor(0x8B, 0x5C, 0xF6), QColor(0x8B, 0x5C, 0xF6), 1.6 };
	}
	if( isCheckbox ) {
		if( checked ) {
			return { QColor(0xF0, 0xFD, 0xF4), QColor(0x86, 0xEF, 0xAC), QColor(0x4B, 0x55, 0x63),
					 QColor(0x86, 0xEF, 0xAC), QColor(0x22, 0xC5, 0x5E), 1.4 };
		}
		return { QColor(0xFE, 0xF3, 0xC7), QColor(0xF5, 0x9E, 0x0B), QColor(0x1F, 0x29, 0x37),
				 QColor(0xF5, 0x9E, 0x0B), QColor(0xF5, 0x9E, 0x0B), 1.4 };
	}
	if( isList ) {
		return { QColor(0xEC, 0xFD, 0xF5), QColor(0x10, 0xB9, 0x81), QColor(0x1F, 0x29, 0x37),
				 QColor(0x10, 0xB9, 0x81), QColor(0x10, 0xB9, 0x81), 1.4 };
	}
	if( isQuote ) {
		return { QColor(0xF0, 0xF8, 0xFF), QColor(0x60, 0xA5, 0xFA), QColor(0x1F, 0x29, 0x37),
				 QColor(0x60, 0xA5, 0xFA), QColor(0x60, 0xA5, 0xFA), 1.4 };
	}
	if( isCode ) {
		return { QColor(0xF3, 0xF4, 0xF6), QColor(0x9C, 0xA3, 0xAF), QColor(0x1F, 0x29, 0x37),
				 QColor(0x9C, 0xA3, 0xAF), QColor(0x6B, 0x72, 0x80), 1.4 };
	}
	//	本文（段落）
	return { Qt::white, QColor(0xCB, 0xD5, 0xE1), QColor(0x1F, 0x29, 0x37),
			 QColor(0x94, 0xA3, 0xB8), QColor(0x64, 0x74, 0x8B), 1.3 };
}

bool parseFenceOpen(const QString &line, QChar &outChar, int &outLen, QString &outInfo)
{
	qsizetype i = 0;
	while( i < line.size() && (line[i] == QChar(' ') || line[i] == QChar('\t')) )
		++i;
	if( i + 3 > line.size() )
		return false;
	const QChar fc = line[i];
	if( fc != QChar('`') && fc != QChar('~') )
		return false;
	qsizetype j = i;
	while( j < line.size() && line[j] == fc )
		++j;
	const int len = static_cast<int>(j - i);
	if( len < 3 )
		return false;
	const QString rest = line.mid(j);
	//	CommonMark: バッククォートフェンスの info string に '`' が含まれる場合はインラインコード扱い
	if( fc == QChar('`') && rest.contains(QChar('`')) )
		return false;
	outChar = fc;
	outLen = len;
	outInfo = rest.trimmed();
	return true;
}

bool isFenceClose(const QString &line, QChar fenceChar, int minLen)
{
	qsizetype i = 0;
	while( i < line.size() && (line[i] == QChar(' ') || line[i] == QChar('\t')) )
		++i;
	qsizetype j = i;
	while( j < line.size() && line[j] == fenceChar )
		++j;
	if( static_cast<int>(j - i) < minLen )
		return false;
	while( j < line.size() ) {
		if( !line[j].isSpace() )
			return false;
		++j;
	}
	return true;
}

int parseHeadingLine(const QString &line, QString &outText, QString &outPrefix, bool *outIsAozora = nullptr)
{
	if( outIsAozora ) *outIsAozora = false;
	qsizetype lead = 0;
	while( lead < line.size() && lead < 3 && line[lead] == QChar(' ') )
		++lead;
	qsizetype i = lead;
	while( i < line.size() && (i - lead) < 6 && line[i] == QChar('#') )
		++i;
	const qsizetype level = i - lead;
	if( level > 0 && (i >= line.size() || line[i] == QChar(' ') || line[i] == QChar('\t')) ) {
		qsizetype textStart = i;
		while( textStart < line.size() && (line[textStart] == QChar(' ') || line[textStart] == QChar('\t')) )
			++textStart;
		outPrefix = line.left(textStart);
		if( textStart == i )
			outPrefix.append(QChar(' '));
		outText = line.mid(textStart).trimmed();
		return static_cast<int>(level);
	}
	//	青空文庫見出し注記（例：第四夜［＃「第四夜」は中見出し］ / ［＃５字下げ］第一夜［＃「第一夜」は中見出し］）
	static const QRegularExpression reAozoraHeading(QStringLiteral(R"(［＃「([^」]+)」は(大|中|小)見出し(?:］|$))"));
	const QRegularExpressionMatch am = reAozoraHeading.match(line);
	if( am.hasMatch() ) {
		const QString kind = am.captured(2);
		outPrefix.clear();
		outText = am.captured(1).trimmed();
		if( outIsAozora ) *outIsAozora = true;
		if( kind == QStringLiteral("大") ) return 2;
		if( kind == QStringLiteral("中") ) return 3;
		return 4;
	}
	return 0;
}

bool parseCheckboxLine(const QString &line, int &outIndent, bool &outChecked, QString &outText, QString &outPrefix)
{
	qsizetype i = 0;
	int spaces = 0;
	while( i < line.size() ) {
		if( line[i] == QChar(' ') ) { ++spaces; ++i; }
		else if( line[i] == QChar('\t') ) { spaces += 2; ++i; }
		else break;
	}
	if( i + 6 > line.size() ) return false;
	const QChar m = line[i];
	if( m != QChar('-') && m != QChar('*') && m != QChar('+') ) return false;
	if( line[i + 1] != QChar(' ') && line[i + 1] != QChar('\t') ) return false;
	if( line[i + 2] != QChar('[') || line[i + 4] != QChar(']') ) return false;
	const QChar chk = line[i + 3];
	if( chk != QChar(' ') && chk != QChar('x') && chk != QChar('X') ) return false;
	if( line[i + 5] != QChar(' ') && line[i + 5] != QChar('\t') ) return false;
	qsizetype textStart = i + 6;
	while( textStart < line.size() && (line[textStart] == QChar(' ') || line[textStart] == QChar('\t')) )
		++textStart;
	outIndent = spaces;
	outChecked = (chk == QChar('x') || chk == QChar('X'));
	outPrefix = line.left(textStart);
	outText = line.mid(textStart).trimmed();
	return true;
}

bool parseListLine(const QString &line, int &outIndent, QString &outText, QString &outPrefix)
{
	qsizetype i = 0;
	int spaces = 0;
	while( i < line.size() ) {
		if( line[i] == QChar(' ') ) { ++spaces; ++i; }
		else if( line[i] == QChar('\t') ) { spaces += 2; ++i; }
		else break;
	}
	if( i + 2 <= line.size() ) {
		const QChar m = line[i];
		if( (m == QChar('-') || m == QChar('*') || m == QChar('+'))
			&& (line[i + 1] == QChar(' ') || line[i + 1] == QChar('\t')) ) {
			qsizetype textStart = i + 2;
			while( textStart < line.size() && (line[textStart] == QChar(' ') || line[textStart] == QChar('\t')) )
				++textStart;
			outIndent = spaces;
			outPrefix = line.left(textStart);
			outText = line.mid(textStart).trimmed();
			return true;
		}
	}
	qsizetype d = i;
	while( d < line.size() && line[d] >= QChar('0') && line[d] <= QChar('9') )
		++d;
	if( d > i && d + 1 < line.size() && line[d] == QChar('.')
		&& (line[d + 1] == QChar(' ') || line[d + 1] == QChar('\t')) ) {
		qsizetype textStart = d + 2;
		while( textStart < line.size() && (line[textStart] == QChar(' ') || line[textStart] == QChar('\t')) )
			++textStart;
		outIndent = spaces;
		outPrefix = line.left(textStart);
		outText = line.mid(textStart).trimmed();
		return true;
	}
	return false;
}

bool parseQuoteLine(const QString &line, QString &outText, QString &outPrefix)
{
	qsizetype i = 0;
	while( i < line.size() && (line[i] == QChar(' ') || line[i] == QChar('\t')) )
		++i;
	if( i < line.size() && line[i] == QChar('>') ) {
		++i;
		qsizetype textStart = i;
		while( textStart < line.size() && (line[textStart] == QChar(' ') || line[textStart] == QChar('\t')) )
			++textStart;
		outPrefix = line.left(textStart);
		if( textStart == i )
			outPrefix.append(QChar(' '));
		outText = line.mid(textStart).trimmed();
		return true;
	}
	return false;
}

bool parseImageLine(const QString &line, QString &outAlt, QString &outSrc)
{
	QString t = line.trimmed();
	if( !t.startsWith(QStringLiteral("![")) )
		return false;
	//	末尾の {width=80% ...} 属性ブロックを許容して剥がす
	if( t.endsWith(QChar('}')) ) {
		const qsizetype openBrace = t.lastIndexOf(QChar('{'));
		if( openBrace > 0 ) {
			const QString before = t.left(openBrace).trimmed();
			if( before.endsWith(QChar(')')) )
				t = before;
		}
	}
	if( !t.endsWith(QChar(')')) )
		return false;
	qsizetype closeBracket = -1;
	for( qsizetype i = 2; i < t.size(); ++i ) {
		if( t[i] == QChar('\\') && i + 1 < t.size() ) {
			++i;
			continue;
		}
		if( t[i] == QChar(']') ) {
			closeBracket = i;
			break;
		}
	}
	if( closeBracket < 2 || closeBracket + 2 >= t.size() || t[closeBracket + 1] != QChar('(') )
		return false;

	qsizetype p = closeBracket + 2;
	while( p < t.size() && t[p].isSpace() )
		++p;
	if( p >= t.size() )
		return false;

	QString target;
	if( t[p] == QChar('<') ) {
		const qsizetype closeAngle = t.indexOf(QChar('>'), p + 1);
		if( closeAngle <= p + 1 )
			return false;
		target = t.mid(p + 1, closeAngle - p - 1).trimmed();
		p = closeAngle + 1;
	} else {
		const qsizetype urlStart = p;
		int parenDepth = 0;
		while( p < t.size() ) {
			const QChar c = t[p];
			if( c.isSpace() )
				break;
			if( c == QChar('\\') && p + 1 < t.size() ) {
				p += 2;
				continue;
			}
			if( c == QChar('(') ) {
				++parenDepth;
			} else if( c == QChar(')') ) {
				if( parenDepth == 0 )
					break;
				--parenDepth;
			}
			++p;
		}
		target = t.mid(urlStart, p - urlStart).trimmed();
	}
	if( target.isEmpty() )
		return false;

	while( p < t.size() && t[p].isSpace() )
		++p;
	//	任意のタイトル ("..." / '...') を許容し、直後の ')' が行末であること
	if( p < t.size() && (t[p] == QChar('"') || t[p] == QChar('\'')) ) {
		const QChar q = t[p++];
		while( p < t.size() && t[p] != q ) {
			if( t[p] == QChar('\\') && p + 1 < t.size() ) ++p;
			++p;
		}
		if( p >= t.size() )
			return false;
		++p;
		while( p < t.size() && t[p].isSpace() )
			++p;
	}
	if( p != t.size() - 1 || t[p] != QChar(')') )
		return false;

	outAlt = t.mid(2, closeBracket - 2).trimmed();
	outSrc = target;
	return true;
}

QString resolveImagePath(const QString &src, const QString &baseDir)
{
	if( src.isEmpty() )
		return QString();
	if( src.startsWith(QStringLiteral("file://"), Qt::CaseInsensitive) )
		return QUrl(src).toLocalFile();
	QFileInfo fi(src);
	if( fi.isAbsolute() )
		return fi.absoluteFilePath();
	if( !baseDir.isEmpty() )
		return QDir(baseDir).absoluteFilePath(src);
	return QDir::current().absoluteFilePath(src);
}

QStringList parseCsvLine(const QString &line)
{
	QStringList cols;
	QString cur;
	bool inQuote = false;
	for( qsizetype i = 0; i < line.size(); ++i ) {
		const QChar ch = line[i];
		if( inQuote ) {
			if( ch == QChar('"') ) {
				if( i + 1 < line.size() && line[i + 1] == QChar('"') ) {
					cur.append(QChar('"'));
					++i;
				} else {
					inQuote = false;
				}
			} else {
				cur.append(ch);
			}
		} else {
			if( ch == QChar('"') && cur.trimmed().isEmpty() ) {
				cur.clear();
				inQuote = true;
			} else if( ch == QChar(',') ) {
				cols.append(cur.trimmed());
				cur.clear();
			} else {
				cur.append(ch);
			}
		}
	}
	cols.append(cur.trimmed());
	return cols;
}

QStringList splitGfmTableRow(const QString &line)
{
	QString s = line.trimmed();
	if( s.startsWith(QChar('|')) )
		s.remove(0, 1);
	if( s.endsWith(QChar('|')) && !(s.size() >= 2 && s[s.size() - 2] == QChar('\\')) )
		s.chop(1);
	QStringList cols;
	QString cur;
	for( qsizetype i = 0; i < s.size(); ++i ) {
		if( s[i] == QChar('\\') && i + 1 < s.size() && s[i + 1] == QChar('|') ) {
			cur.append(QChar('|'));
			++i;
		} else if( s[i] == QChar('|') ) {
			cols.append(cur.trimmed());
			cur.clear();
		} else {
			cur.append(s[i]);
		}
	}
	cols.append(cur.trimmed());
	return cols;
}

bool parseGfmSeparatorRow(const QString &line, QVector<Qt::Alignment> &outAligns)
{
	const QString t = line.trimmed();
	if( !t.contains(QChar('|')) || !t.contains(QChar('-')) )
		return false;
	const QStringList cells = splitGfmTableRow(t);
	if( cells.isEmpty() )
		return false;
	outAligns.clear();
	for( const QString &raw : cells ) {
		const QString c = raw.trimmed();
		if( c.isEmpty() )
			return false;
		const bool leftColon = c.startsWith(QChar(':'));
		const bool rightColon = c.endsWith(QChar(':'));
		qsizetype start = leftColon ? 1 : 0;
		qsizetype end = rightColon ? (c.size() - 1) : c.size();
		if( end - start < 1 )
			return false;
		for( qsizetype i = start; i < end; ++i ) {
			if( c[i] != QChar('-') )
				return false;
		}
		if( leftColon && rightColon )
			outAligns.append(Qt::AlignHCenter | Qt::AlignVCenter);
		else if( rightColon )
			outAligns.append(Qt::AlignRight | Qt::AlignVCenter);
		else
			outAligns.append(Qt::AlignLeft | Qt::AlignVCenter);
	}
	return !outAligns.isEmpty();
}

bool isHorizontalRule(const QString &line)
{
	const QString t = line.trimmed();
	if( t.size() < 3 ) return false;
	const QChar c0 = t[0];
	if( c0 != QChar('-') && c0 != QChar('*') && c0 != QChar('_') ) return false;
	int cnt = 0;
	for( QChar ch : t ) {
		if( ch == c0 ) ++cnt;
		else if( ch != QChar(' ') && ch != QChar('\t') ) return false;
	}
	return cnt >= 3;
}

bool isBase64ImageLang(const QString &lang)
{
	const QString t = lang.trimmed();
	if( t.isEmpty() ) return false;
	qsizetype end = 0;
	while( end < t.size() && t[end].isLetter() ) ++end;
	if( end == 0 ) return false;
	const QString fmt = t.left(end).toLower();
	if( fmt != QStringLiteral("png") && fmt != QStringLiteral("jpg") && fmt != QStringLiteral("jpeg")
		&& fmt != QStringLiteral("gif") && fmt != QStringLiteral("webp") && fmt != QStringLiteral("bmp") ) {
		return false;
	}
	const QString rest = t.mid(end).trimmed();
	if( rest.isEmpty() ) return true;
	if( rest.startsWith(QChar('{')) ) return true;
	if( rest.startsWith(QStringLiteral("base64"), Qt::CaseInsensitive) ) return true;
	return false;
}

QPixmap renderSvgFileToPixmap(const QString &path)
{
	QFile f(path);
	if( !f.open(QIODevice::ReadOnly) )
		return QPixmap();
	const QByteArray bytes = f.readAll();
	if( bytes.isEmpty() )
		return QPixmap();
	auto doc = lunasvg::Document::loadFromData(bytes.constData(), static_cast<std::size_t>(bytes.size()));
	if( !doc || doc->width() <= 0.0 || doc->height() <= 0.0 )
		return QPixmap();
	QSizeF sz(doc->width(), doc->height());
	if( sz.width() > kMaxImageWidth || sz.height() > kMaxImageHeight )
		sz.scale(kMaxImageWidth, kMaxImageHeight, Qt::KeepAspectRatio);
	const int pxW = qMax(1, static_cast<int>(std::ceil(sz.width() * 2.0)));
	const int pxH = qMax(1, static_cast<int>(std::ceil(sz.height() * 2.0)));
	lunasvg::Bitmap bmp(pxW, pxH);
	bmp.clear(0x00000000);
	const double sx = static_cast<double>(pxW) / doc->width();
	const double sy = static_cast<double>(pxH) / doc->height();
	doc->render(bmp, lunasvg::Matrix::scaled(sx, sy));
	bmp.convertToRGBA();
	QImage img(bmp.data(), bmp.width(), bmp.height(), bmp.stride(), QImage::Format_RGBA8888);
	QPixmap pm = QPixmap::fromImage(img.copy());
	pm.setDevicePixelRatio(2.0);
	return pm;
}

QString maskInlineCodeSpans(const QString &s, QStringList &outSpans, bool keepDelims)
{
	outSpans.clear();
	QString masked;
	masked.reserve(s.size());
	qsizetype i = 0;
	while( i < s.size() ) {
		if( s[i] == QChar('`') ) {
			qsizetype tickEnd = i;
			while( tickEnd < s.size() && s[tickEnd] == QChar('`') )
				++tickEnd;
			const qsizetype tickLen = tickEnd - i;
			const QString delim(tickLen, QChar('`'));
			const qsizetype closePos = s.indexOf(delim, tickEnd);
			if( closePos > tickEnd ) {
				QString span;
				if( keepDelims ) {
					span = s.mid(i, (closePos + tickLen) - i);
				} else {
					span = s.mid(tickEnd, closePos - tickEnd);
					if( tickLen > 1 && span.size() >= 2 && span.front() == QChar(' ') && span.back() == QChar(' ') )
						span = span.mid(1, span.size() - 2);
				}
				const int idx = static_cast<int>(outSpans.size());
				outSpans.append(span);
				masked.append(QChar(0xE000));
				masked.append(QString::number(idx));
				masked.append(QChar(0xE001));
				i = closePos + tickLen;
				continue;
			}
		}
		masked.append(s[i]);
		++i;
	}
	return masked;
}

void restoreInlineCodeSpans(QString &s, const QStringList &spans)
{
	for( int idx = 0; idx < spans.size(); ++idx ) {
		const QString token = QString(QChar(0xE000)) + QString::number(idx) + QChar(0xE001);
		s.replace(token, spans[idx]);
	}
}

//	Markdown インライン記号を簡易除去してノード表示テキストへ整形
QString cleanInlineMarkdown(QString s)
{
	//	インラインコード（`...` / ``...``）の中身は装飾除去や <br/> 改行変換の対象外として退避
	QStringList codeSpans;
	s = maskInlineCodeSpans(s, codeSpans, false);

	static const QRegularExpression reComment(QStringLiteral(R"(<!--.*?-->)"));
	static const QRegularExpression reAozoraRubyBrace(QStringLiteral(R"(\{([^|{}]+)\|[^|{}]+\})"));
	static const QRegularExpression reAozoraRubyBar(QStringLiteral(R"([|｜]([^《》]+)《[^《》]+》)"));
	static const QRegularExpression reAozoraRubyKanji(QStringLiteral(R"(([一-龥々ヶ]+)《[^《》]+》)"));
	static const QRegularExpression reAozoraIndent(QStringLiteral(R"(［＃[０-９0-9]+字下げ］)"));
	static const QRegularExpression reImg(QStringLiteral(R"(!\[([^\]]*)\]\([^)]*\)(?:\{[^}]*\})?)"));
	static const QRegularExpression reLink(QStringLiteral(R"(\[([^\]]+)\]\([^)]*\))"));
	static const QRegularExpression reFootnote(QStringLiteral(R"(\^\[(?:[^\[\]]|\[[^\]]*\])*\])"));
	static const QRegularExpression reBoldItalic(QStringLiteral(R"(\*\*\*([^*]+)\*\*\*)"));
	static const QRegularExpression reBold(QStringLiteral(R"(\*\*([^*]+)\*\*)"));
	static const QRegularExpression reStrike(QStringLiteral(R"(~~([^~]+)~~)"));
	static const QRegularExpression reItalic(QStringLiteral(R"(\*([^*]+)\*)"));
	static const QRegularExpression reBr(QStringLiteral(R"((?<!\\)<br\s*/?\s*>)"), QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression reColonBr(QStringLiteral(R"((?<!\\):br:)"));
	s.remove(reComment);
	s.remove(reAozoraIndent);
	s.replace(reAozoraRubyBrace, QStringLiteral("\\1"));
	s.replace(reAozoraRubyBar, QStringLiteral("\\1"));
	s.replace(reAozoraRubyKanji, QStringLiteral("\\1"));
	s.remove(reFootnote);
	s.replace(reImg, QStringLiteral("[\\1]"));
	s.replace(reLink, QStringLiteral("\\1"));
	s.replace(reBoldItalic, QStringLiteral("\\1"));
	s.replace(reBold, QStringLiteral("\\1"));
	s.replace(reStrike, QStringLiteral("\\1"));
	s.replace(reItalic, QStringLiteral("\\1"));
	s.replace(reBr, QStringLiteral("\n"));
	s.replace(reColonBr, QStringLiteral("\n"));

	restoreInlineCodeSpans(s, codeSpans);
	return s.trimmed();
}
} // namespace

MindMapView::MindMapView(QWidget *parent)
	: QWidget(parent)
{
	setMouseTracking(true);
	setFocusPolicy(Qt::StrongFocus);
	m_inlineEdit = new QPlainTextEdit(this);
	m_inlineEdit->hide();
	m_inlineEdit->setLineWrapMode(QPlainTextEdit::WidgetWidth);
	m_inlineEdit->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
	m_inlineEdit->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_inlineEdit->setTabChangesFocus(false);
	m_inlineEdit->installEventFilter(this);
	if( const QStyleHints *hints = QGuiApplication::styleHints() )
		m_darkMode = (hints->colorScheme() == Qt::ColorScheme::Dark);
	applyInlineEditTheme();
}

void MindMapView::setDarkMode(bool dark)
{
	if( m_darkMode == dark )
		return;
	m_darkMode = dark;
	applyInlineEditTheme();
	update();
}

void MindMapView::applyInlineEditTheme()
{
	if( !m_inlineEdit )
		return;
	m_inlineEdit->setStyleSheet(m_darkMode
		? QStringLiteral(
			"QPlainTextEdit { background: #262932; color: #E5E7EB; border: 2px solid #60A5FA; "
			"border-radius: 6px; padding: 3px 6px; }")
		: QStringLiteral(
			"QPlainTextEdit { background: #FFFFFF; color: #1F2937; border: 2px solid #2563EB; "
			"border-radius: 6px; padding: 3px 6px; }"));
}

const QPixmap &MindMapView::loadImageCached(const QString &path, bool checkDisk) const
{
	static const QPixmap kNullPixmap;
	if( path.isEmpty() )
		return kNullPixmap;
	auto it = m_imageCache.find(path);
	if( !checkDisk )
		return (it != m_imageCache.end()) ? it->pixmap : kNullPixmap;
	const QFileInfo fi(path);
	const bool exists = fi.exists();
	const QDateTime mtime = exists ? fi.lastModified() : QDateTime();
	if( it != m_imageCache.end() && it->lastModified == mtime )
		return it->pixmap;
	QPixmap pm;
	if( exists ) {
		if( fi.suffix().compare(QStringLiteral("svg"), Qt::CaseInsensitive) == 0 )
			pm = renderSvgFileToPixmap(path);
		else
			pm.load(path);
	}
	return m_imageCache.insert(path, CachedImage{ std::move(pm), mtime })->pixmap;
}

void MindMapView::setMarkdown(const QString &markdown, const QString &docTitle, const QString &baseDir)
{
	m_pressedNode = nullptr;
	m_pressedToggle = nullptr;
	m_dragging = false;
	m_dragMoved = false;
	if( !m_finishingEdit && m_inlineEdit && m_inlineEdit->isVisible() )
		finishInlineEdit(false);

	m_baseDir = baseDir;
	auto virtualRoot = std::make_shared<Node>();
	virtualRoot->text = docTitle.isEmpty() ? QStringLiteral("Document") : docTitle;
	virtualRoot->srcLine = -1;
	virtualRoot->headingLevel = 0;

	struct HeadingEntry {
		int level;
		Node *node;
	};
	struct ListEntry {
		int indent;
		Node *node;
	};
	QVector<HeadingEntry> headingStack;
	QVector<ListEntry> listStack;

	auto currentHeadingParent = [&]() -> Node * {
		return headingStack.isEmpty() ? virtualRoot.get() : headingStack.back().node;
	};

	const QStringList rawLines = markdown.split(QChar('\n'));
	bool inCodeBlock = false;
	bool inStyleBlock = false;
	bool styleIsFence = false;
	bool inHtmlComment = false;
	Node *abstractParent = nullptr;
	int headingNumBase = 0;
	int headingNums[6] = {0, 0, 0, 0, 0, 0};
	QChar codeFenceChar;
	int codeFenceLen = 0;
	int codeStartLine = -1;
	QString codeLang;
	QString codeFirstLine;
	QStringList codeLines;

	auto flushCodeNode = [&](int endLine) {
		if( !inCodeBlock ) return;
		auto n = std::make_shared<Node>();
		n->srcLine = codeStartLine;
		n->srcEndLine = qMax(codeStartLine, endLine);
		int csvHeaderRows = 1;
		bool isCsvLang = (codeLang.compare(QStringLiteral("CSV"), Qt::CaseInsensitive) == 0);
		if( !isCsvLang && codeLang.startsWith(QStringLiteral("CSV"), Qt::CaseInsensitive) ) {
			const QString after = codeLang.mid(3).trimmed();
			if( after.size() >= 2 && after.front() == QChar('{') && after.back() == QChar('}') ) {
				isCsvLang = true;
				static const QRegularExpression reHdr(QStringLiteral(R"(\bheader\s*=\s*["']?(\d+)["']?)"), QRegularExpression::CaseInsensitiveOption);
				const QRegularExpressionMatch hm = reHdr.match(after.mid(1, after.size() - 2));
				if( hm.hasMatch() )
					csvHeaderRows = hm.captured(1).toInt();
			}
		}
		if( isCsvLang ) {
			QVector<QStringList> rows;
			int maxCols = 0;
			//	複数行クォート CSV を結合してからパース
			QString accLine;
			bool openQuote = false;
			auto flushCsvRow = [&](const QString &rowStr) {
				if( rowStr.trimmed().isEmpty() )
					return;
				QStringList cols = parseCsvLine(rowStr);
				for( QString &c : cols )
					c = cleanInlineMarkdown(c);
				maxCols = qMax(maxCols, static_cast<int>(cols.size()));
				rows.append(std::move(cols));
			};
			for( const QString &cl : codeLines ) {
				if( openQuote ) {
					accLine.append(QChar('\n'));
					accLine.append(cl);
				} else {
					if( cl.trimmed().isEmpty() )
						continue;
					accLine = cl;
				}
				int qCount = 0;
				for( QChar ch : accLine ) {
					if( ch == QChar('"') ) ++qCount;
				}
				openQuote = ((qCount % 2) != 0);
				if( !openQuote ) {
					flushCsvRow(accLine);
					accLine.clear();
				}
			}
			if( !accLine.isEmpty() )
				flushCsvRow(accLine);
			if( !rows.isEmpty() && maxCols > 0 ) {
				for( QStringList &r : rows ) {
					while( r.size() < maxCols )
						r.append(QString());
				}
				n->isTable = true;
				n->tableHeaderRows = csvHeaderRows;
				n->tableRows = std::move(rows);
				n->tableAligns.fill(Qt::AlignLeft | Qt::AlignVCenter, maxCols);
				n->text = QStringLiteral("[CSV:%1x%2]").arg(n->tableRows.size()).arg(maxCols);
			}
		} else if( isBase64ImageLang(codeLang) ) {
			QByteArray b64;
			for( const QString &cl : codeLines )
				b64.append(cl.trimmed().toLatin1());
			QPixmap pm;
			if( !b64.isEmpty() )
				pm.loadFromData(QByteArray::fromBase64(b64));
			if( !pm.isNull() ) {
				n->isImage = true;
				n->text = QStringLiteral("[image]");
				auto imgChild = std::make_shared<Node>();
				imgChild->isImagePreview = true;
				imgChild->srcLine = codeStartLine;
				imgChild->srcEndLine = n->srcEndLine;
				imgChild->inlinePixmap = std::move(pm);
				imgChild->text = codeLang;
				n->children.append(imgChild);
			}
		}
		if( !n->isTable && !n->isImage ) {
			n->isCode = true;
			if( !codeLang.isEmpty() )
				n->text = QStringLiteral("[code: %1]").arg(codeLang);
			else if( !codeFirstLine.isEmpty() )
				n->text = QStringLiteral("[code] %1").arg(codeFirstLine.left(32));
			else
				n->text = QStringLiteral("[code]");
		}
		Node *parent = abstractParent
			? abstractParent
			: (listStack.isEmpty() ? currentHeadingParent() : listStack.back().node);
		parent->children.append(n);
		inCodeBlock = false;
		codeStartLine = -1;
		codeLang.clear();
		codeFirstLine.clear();
		codeLines.clear();
	};

	for( int ln = 0; ln < rawLines.size(); ++ln ) {
		QString line = rawLines[ln];
		if( line.endsWith(QChar('\r')) ) line.chop(1);

		if( inCodeBlock ) {
			if( isFenceClose(line, codeFenceChar, codeFenceLen) ) {
				flushCodeNode(ln);
			} else {
				if( codeFirstLine.isEmpty() && !line.trimmed().isEmpty() )
					codeFirstLine = line.trimmed();
				codeLines.append(line);
			}
			continue;
		}
		{
			QChar fc;
			int fl = 0;
			QString fi;
			if( parseFenceOpen(line, fc, fl, fi) ) {
				inCodeBlock = true;
				codeFenceChar = fc;
				codeFenceLen = fl;
				codeStartLine = ln;
				codeLang = fi;
				codeFirstLine.clear();
				codeLines.clear();
				continue;
			}
		}

		if( inStyleBlock ) {
			const QString t = line.trimmed();
			if( styleIsFence ) {
				bool isClose = (t.size() >= 3);
				for( qsizetype k = 0; isClose && k < t.size(); ++k ) {
					if( t[k] != QChar(':') )
						isClose = false;
				}
				if( isClose ) {
					inStyleBlock = false;
					styleIsFence = false;
				}
			} else if( line.contains(QStringLiteral("</style>"), Qt::CaseInsensitive) ) {
				inStyleBlock = false;
			}
			continue;
		}
		if( inHtmlComment ) {
			if( line.contains(QStringLiteral("-->")) )
				inHtmlComment = false;
			continue;
		}
		if( abstractParent ) {
			const QString t = line.trimmed();
			bool isClose = (t.size() >= 3);
			for( qsizetype k = 0; isClose && k < t.size(); ++k ) {
				if( t[k] != QChar(':') )
					isClose = false;
			}
			if( isClose ) {
				abstractParent->srcEndLine = ln;
				abstractParent = nullptr;
				continue;
			}
			if( t.startsWith(QStringLiteral("<!--")) ) {
				if( !t.contains(QStringLiteral("-->")) )
					inHtmlComment = true;
				continue;
			}
			if( t.isEmpty() )
				continue;
			auto n = std::make_shared<Node>();
			n->text = cleanInlineMarkdown(t);
			if( n->text.isEmpty() )
				n->text = t;
			n->rawContent = line;
			n->srcLine = ln;
			abstractParent->children.append(n);
			continue;
		}
		{
			const QString t = line.trimmed();
			if( t.startsWith(QStringLiteral(":::")) ) {
				qsizetype c = 0;
				while( c < t.size() && t[c] == QChar(':') )
					++c;
				const QStringView after = QStringView(t).mid(c).trimmed();
				if( after.compare(u"style", Qt::CaseInsensitive) == 0 ) {
					inStyleBlock = true;
					styleIsFence = true;
					continue;
				}
				if( after.compare(u"abstract", Qt::CaseInsensitive) == 0
					|| after.compare(u"abstruct", Qt::CaseInsensitive) == 0 )
				{
					listStack.clear();
					auto n = std::make_shared<Node>();
					n->text = QStringLiteral("Abstract");
					n->srcLine = ln;
					n->isAbstract = true;
					currentHeadingParent()->children.append(n);
					abstractParent = n.get();
					continue;
				}
			} else if( t.startsWith(QStringLiteral("<style"), Qt::CaseInsensitive)
				&& t.size() >= 7
				&& (t[6] == QChar('>') || t[6].isSpace()) )
			{
				if( !t.contains(QStringLiteral("</style>"), Qt::CaseInsensitive) ) {
					inStyleBlock = true;
					styleIsFence = false;
				}
				continue;
			}
		}

		const QString trimmed = line.trimmed();
		if( trimmed.isEmpty() || isHorizontalRule(line) ) {
			if( trimmed.isEmpty() )
				listStack.clear();
			continue;
		}
		if( trimmed == QStringLiteral("［＃改ページ］") || trimmed == QStringLiteral("［＃改頁］")
			|| trimmed == QStringLiteral("［＃改丁］") || trimmed == QStringLiteral("［＃改見開き］")
			|| trimmed == QStringLiteral("［＃改段］")
			|| trimmed == QStringLiteral("［＃ここから中央揃え］") || trimmed == QStringLiteral("［＃ここから中央ぞろえ］")
			|| trimmed == QStringLiteral("［＃ここから左右中央］")
			|| trimmed == QStringLiteral("［＃ここで中央揃え終わり］") || trimmed == QStringLiteral("［＃ここで中央揃え終り］")
			|| trimmed == QStringLiteral("［＃ここで中央ぞろえ終わり］") || trimmed == QStringLiteral("［＃ここで中央ぞろえ終り］")
			|| trimmed == QStringLiteral("［＃ここで左右中央終わり］") || trimmed == QStringLiteral("［＃ここで左右中央終り］")
			|| trimmed == QStringLiteral("［＃ここから太字］") || trimmed == QStringLiteral("［＃ここで太字終わり］") || trimmed == QStringLiteral("［＃ここで太字終り］")
			|| trimmed == QStringLiteral("［＃ここから斜体］") || trimmed == QStringLiteral("［＃ここで斜体終わり］") || trimmed == QStringLiteral("［＃ここで斜体終り］") )
		{
			continue;
		}
		if( trimmed.startsWith(QStringLiteral("<!--")) ) {
			if( !trimmed.contains(QStringLiteral("-->")) )
				inHtmlComment = true;
			continue;
		}
		//	レイアウト制御ディレクティブ（::pagelayout / ::columns / ::justify / ::fontsize / ::linespacing / ::toc）はマインドマップ非表示
		if( trimmed.startsWith(QStringLiteral("::")) && !trimmed.startsWith(QStringLiteral(":::")) ) {
			const QString low = trimmed.toLower();
			if( low.startsWith(QStringLiteral("::pagelayout="))
				|| low.startsWith(QStringLiteral("::page-layout="))
				|| low.startsWith(QStringLiteral("::page_layout="))
				|| low.startsWith(QStringLiteral("::columns="))
				|| low.startsWith(QStringLiteral("::justify="))
				|| low.startsWith(QStringLiteral("::fontsize="))
				|| low.startsWith(QStringLiteral("::font-size="))
				|| low.startsWith(QStringLiteral("::font_size="))
				|| low.startsWith(QStringLiteral("::linespacing="))
				|| low.startsWith(QStringLiteral("::line-spacing="))
				|| low.startsWith(QStringLiteral("::line_spacing="))
				|| low == QStringLiteral("::toc")
				|| low.startsWith(QStringLiteral("::toc ")) )
			{
				continue;
			}
		}

		QString parsed;
		QString rawPref;
		bool isAozoraHead = false;
		if( const int hLevel = parseHeadingLine(line, parsed, rawPref, &isAozoraHead); hLevel > 0 ) {
			listStack.clear();
			while( !headingStack.isEmpty() && headingStack.back().level >= hLevel )
				headingStack.pop_back();
			auto n = std::make_shared<Node>();
			n->isAozoraHeading = isAozoraHead;
			QString displayParsed = parsed;
			if( parsed.size() >= 2 && parsed[0] == QChar('1') && parsed[1] == QChar('.')
				&& (parsed.size() == 2 || parsed[2] == QChar(' ') || parsed[2] == QChar('\t')) )
			{
				qsizetype rp = 2;
				while( rp < parsed.size() && (parsed[rp] == QChar(' ') || parsed[rp] == QChar('\t')) )
					++rp;
				if( headingNumBase == 0 )
					headingNumBase = hLevel;
				const int rel = qBound(0, hLevel - headingNumBase, 5);
				++headingNums[rel];
				for( int k = rel + 1; k < 6; ++k )
					headingNums[k] = 0;
				QString numStr;
				if( rel == 0 ) {
					numStr = QStringLiteral("%1. ").arg(headingNums[0]);
				} else {
					numStr = QString::number(headingNums[0]);
					for( int k = 1; k <= rel; ++k ) {
						numStr.append(QChar('.'));
						numStr.append(QString::number(headingNums[k]));
					}
					numStr.append(QChar(' '));
				}
				displayParsed = numStr + parsed.mid(rp);
			}
			n->text = cleanInlineMarkdown(displayParsed);
			if( n->text.isEmpty() ) n->text = QStringLiteral("(Heading)");
			n->rawPrefix = rawPref;
			n->rawContent = parsed;
			n->srcLine = ln;
			n->headingLevel = hLevel;
			currentHeadingParent()->children.append(n);
			headingStack.append({hLevel, n.get()});
			continue;
		}

		int indent = 0;
		bool checked = false;
		if( parseCheckboxLine(line, indent, checked, parsed, rawPref) ) {
			while( !listStack.isEmpty() && listStack.back().indent >= indent )
				listStack.pop_back();
			auto n = std::make_shared<Node>();
			n->isCheckbox = true;
			n->checked = checked;
			n->text = (checked ? QStringLiteral("☑ ") : QStringLiteral("☐ ")) + cleanInlineMarkdown(parsed);
			n->rawPrefix = rawPref;
			n->rawContent = parsed;
			n->srcLine = ln;
			Node *parent = listStack.isEmpty() ? currentHeadingParent() : listStack.back().node;
			parent->children.append(n);
			listStack.append({indent, n.get()});
			continue;
		}

		if( parseListLine(line, indent, parsed, rawPref) ) {
			while( !listStack.isEmpty() && listStack.back().indent >= indent )
				listStack.pop_back();
			auto n = std::make_shared<Node>();
			n->isList = true;
			n->text = cleanInlineMarkdown(parsed);
			if( n->text.isEmpty() ) n->text = QStringLiteral("...");
			n->rawPrefix = rawPref;
			n->rawContent = parsed;
			n->srcLine = ln;
			Node *parent = listStack.isEmpty() ? currentHeadingParent() : listStack.back().node;
			parent->children.append(n);
			listStack.append({indent, n.get()});
			continue;
		}

		if( parseQuoteLine(line, parsed, rawPref) ) {
			const QString cleaned = cleanInlineMarkdown(parsed);
			if( !cleaned.isEmpty() ) {
				auto n = std::make_shared<Node>();
				n->text = cleaned;
				n->rawPrefix = rawPref;
				n->rawContent = parsed;
				n->srcLine = ln;
				n->isQuote = true;
				Node *parent = listStack.isEmpty() ? currentHeadingParent() : listStack.back().node;
				parent->children.append(n);
			}
			continue;
		}

		//	GFM 表（ヘッダ行[複数行可] + 区切り行 + データ行...）
		auto isFenceStart = [](const QString &l) {
			QChar fc; int fl = 0; QString fi;
			return parseFenceOpen(l, fc, fl, fi);
		};
		if( trimmed.contains(QChar('|')) && ln + 1 < rawLines.size() ) {
			QVector<Qt::Alignment> aligns;
			int sepLn = -1;
			if( !parseGfmSeparatorRow(line, aligns) ) {
				const int maxScan = qMin(static_cast<int>(rawLines.size()) - 1, ln + 10);
				for( int s = ln + 1; s <= maxScan; ++s ) {
					QString cand = rawLines[s];
					if( cand.endsWith(QChar('\r')) ) cand.chop(1);
					const QString ctrim = cand.trimmed();
					if( ctrim.isEmpty() || !ctrim.contains(QChar('|')) || isFenceStart(cand) )
						break;
					if( parseGfmSeparatorRow(cand, aligns) ) {
						sepLn = s;
						break;
					}
				}
			}
			if( sepLn > ln ) {
				QVector<QStringList> rows;
				int maxCols = static_cast<int>(aligns.size());
				const int headerRows = sepLn - ln;
				for( int h = ln; h < sepLn; ++h ) {
					QString hline = rawLines[h];
					if( hline.endsWith(QChar('\r')) ) hline.chop(1);
					QStringList hcells = splitGfmTableRow(hline);
					for( QString &c : hcells ) c = cleanInlineMarkdown(c);
					maxCols = qMax(maxCols, static_cast<int>(hcells.size()));
					rows.append(std::move(hcells));
				}
				const int tableStartLine = ln;
				ln = sepLn + 1;
				while( ln < rawLines.size() ) {
					QString rline = rawLines[ln];
					if( rline.endsWith(QChar('\r')) ) rline.chop(1);
					const QString rtrim = rline.trimmed();
					if( rtrim.isEmpty() || !rtrim.contains(QChar('|')) || isFenceStart(rline) )
						break;
					QStringList cols = splitGfmTableRow(rline);
					for( QString &c : cols ) c = cleanInlineMarkdown(c);
					maxCols = qMax(maxCols, static_cast<int>(cols.size()));
					rows.append(std::move(cols));
					++ln;
				}
				--ln;	//	for ループの ++ln に合わせる
				for( QStringList &r : rows ) {
					while( r.size() < maxCols ) r.append(QString());
				}
				while( aligns.size() < maxCols )
					aligns.append(Qt::AlignLeft | Qt::AlignVCenter);
				auto n = std::make_shared<Node>();
				n->isTable = true;
				n->tableHeaderRows = headerRows;
				n->srcLine = tableStartLine;
				n->srcEndLine = ln;
				n->tableRows = std::move(rows);
				n->tableAligns = std::move(aligns);
				n->text = QStringLiteral("[table:%1x%2]").arg(n->tableRows.size()).arg(maxCols);
				Node *parent = listStack.isEmpty() ? currentHeadingParent() : listStack.back().node;
				parent->children.append(n);
				continue;
			}
		}

		QString imgAlt, imgSrc;
		if( parseImageLine(line, imgAlt, imgSrc) ) {
			auto n = std::make_shared<Node>();
			n->isImage = true;
			n->srcLine = ln;
			const QString label = !imgAlt.isEmpty() ? imgAlt : QFileInfo(imgSrc).fileName();
			n->text = QStringLiteral("[%1]").arg(label.isEmpty() ? QStringLiteral("image") : label);

			auto imgChild = std::make_shared<Node>();
			imgChild->isImagePreview = true;
			imgChild->srcLine = ln;
			imgChild->imagePath = resolveImagePath(imgSrc, m_baseDir);
			imgChild->text = imgSrc;
			n->children.append(imgChild);

			Node *parent = listStack.isEmpty() ? currentHeadingParent() : listStack.back().node;
			parent->children.append(n);
			continue;
		}

		const QString cleaned = cleanInlineMarkdown(trimmed);
		if( !cleaned.isEmpty() ) {
			qsizetype lead = 0;
			while( lead < line.size() && line[lead].isSpace() )
				++lead;
			auto n = std::make_shared<Node>();
			n->text = cleaned;
			n->rawPrefix = line.left(lead);
			n->rawContent = trimmed;
			n->srcLine = ln;
			Node *parent = listStack.isEmpty() ? currentHeadingParent() : listStack.back().node;
			parent->children.append(n);
		}
	}
	flushCodeNode(static_cast<int>(rawLines.size()) - 1);
	if( abstractParent && abstractParent->srcEndLine < 0 )
		abstractParent->srcEndLine = static_cast<int>(rawLines.size()) - 1;

	//	案 1: 先頭に # 見出しが 1 つだけある場合はそれをルートに、0 個 or 複数個ならタブ名を仮想ルートにする
	if( virtualRoot->children.size() == 1 && virtualRoot->children[0]->headingLevel == 1 ) {
		m_root = virtualRoot->children[0];
	} else {
		m_root = virtualRoot;
	}

	//	同一親の配下で本文ノードが 2 つ以上連続する場合は、-/+ のみを持つダミーノード配下へまとめる
	auto isPlainBody = [](const Node &n) {
		return n.headingLevel == 0 && !n.isList && !n.isCheckbox && !n.isCode
			&& !n.isQuote && !n.isImage && !n.isImagePreview && !n.isGroupDummy
			&& !n.isTable && n.children.isEmpty();
	};
	std::function<void(Node &)> groupConsecutiveBody = [&](Node &node) {
		for( auto &child : node.children )
			groupConsecutiveBody(*child);

		QVector<std::shared_ptr<Node>> grouped;
		grouped.reserve(node.children.size());
		int i = 0;
		while( i < node.children.size() ) {
			if( !isPlainBody(*node.children[i]) ) {
				grouped.append(node.children[i]);
				++i;
				continue;
			}
			int j = i + 1;
			while( j < node.children.size() && isPlainBody(*node.children[j]) )
				++j;
			if( j - i >= 2 ) {
				auto dummy = std::make_shared<Node>();
				dummy->isGroupDummy = true;
				dummy->srcLine = -1;
				dummy->text = QStringLiteral("(body)");
				for( int k = i; k < j; ++k )
					dummy->children.append(node.children[k]);
				grouped.append(dummy);
			} else {
				grouped.append(node.children[i]);
			}
			i = j;
		}
		node.children = std::move(grouped);
	};
	if( m_root )
		groupConsecutiveBody(*m_root);

	//	別文書へ切り替わった場合は旧文書の折り畳みキーを掃除
	const QString docIdentity = m_baseDir + QLatin1Char('|') + docTitle;
	if( !m_lastDocIdentity.isEmpty() && m_lastDocIdentity != docIdentity ) {
		m_collapsedKeys.clear();
		m_expandedImageKeys.clear();
	}
	m_lastDocIdentity = docIdentity;

	//	各ノードへ安定キーと親ポインタを割り当て、既存の折り畳み状態を復元
	QSet<QString> usedImages;
	std::function<void(Node &, Node *, const QString &, int)> assignKeys =
		[&](Node &node, Node *parentNode, const QString &parentKey, int dupIndex) {
			node.parent = parentNode;
			if( node.isImagePreview && !node.imagePath.isEmpty() )
				usedImages.insert(node.imagePath);
			QString key = parentKey + QLatin1Char('/') + QString::number(node.headingLevel) + QLatin1Char(':') + node.text;
			if( dupIndex > 0 )
				key += QLatin1Char('#') + QString::number(dupIndex);
			node.collapseKey = key;
			if( node.isImage )
				node.collapsed = !m_expandedImageKeys.contains(node.collapseKey);
			else
				node.collapsed = m_collapsedKeys.contains(node.collapseKey);
			QHash<QString, int> seen;
			for( const auto &child : node.children ) {
				const QString sig = QString::number(child->headingLevel) + QLatin1Char(':') + child->text;
				const int idx = seen.value(sig, 0);
				seen[sig] = idx + 1;
				assignKeys(*child, &node, node.collapseKey, idx);
			}
		};
	m_selectedKeys.clear();
	m_selectionAnchorKey.clear();
	if( m_root ) {
		assignKeys(*m_root, nullptr, QString(), 0);
		if( m_currentKey.isEmpty() || !findNodeByKey(*m_root, m_currentKey, false) ) {
			if( Node *byLine = (m_activeLine >= 0) ? findNodeByLine(*m_root, m_activeLine) : nullptr )
				m_currentKey = byLine->collapseKey;
			else
				m_currentKey = m_root->collapseKey;
		}
	}
	for( auto it = m_imageCache.begin(); it != m_imageCache.end(); ) {
		if( !usedImages.contains(it.key()) )
			it = m_imageCache.erase(it);
		else
			++it;
	}
	for( const QString &imgPath : usedImages )
		loadImageCached(imgPath, true);

	rebuildLayout();
	if( !m_panInitialized && isVisible() && width() > 0 && height() > 0 ) {
		resetView();
		m_panInitialized = true;
	}
	update();
}

void MindMapView::setActiveLine(int srcLine)
{
	if( m_activeLine == srcLine )
		return;
	m_activeLine = srcLine;
	if( !hasFocus() && m_root && srcLine >= 0 ) {
		if( Node *n = findNearestNodeByLine(*m_root, srcLine) )
			m_currentKey = n->collapseKey;
	}
	update();
}

void MindMapView::focusWithLine(int srcLine)
{
	if( srcLine >= 0 )
		m_activeLine = srcLine;
	if( m_root ) {
		Node *target = (m_activeLine >= 0) ? findNearestNodeByLine(*m_root, m_activeLine) : nullptr;
		if( !target )
			target = m_root.get();
		m_currentKey = target->collapseKey;
		ensureNodeVisible(*target);
	}
	setFocus(Qt::OtherFocusReason);
	update();
}

void MindMapView::resetView()
{
	m_zoom = 1.0;
	if( m_root ) {
		const qreal rootCenterY = m_root->rect.center().y();
		const qreal centeredY = height() * 0.5 - rootCenterY;
		const qreal panY = (m_root->subtreeHeight + 48.0 <= height())
			? qMax(24.0, centeredY)
			: centeredY;
		m_pan = QPointF(32.0, panY);
	} else {
		m_pan = QPointF(32.0, 32.0);
	}
	update();
}

int MindMapView::countDescendants(const Node &node) const
{
	int total = 0;
	for( const auto &child : node.children )
		total += (child->isGroupDummy ? 0 : 1) + countDescendants(*child);
	return total;
}

qreal MindMapView::measureNode(Node &node, int depth, int branchIdx)
{
	node.depth = depth;
	node.branchIndex = branchIdx;
	node.hiddenCount = node.collapsed ? countDescendants(node) : 0;

	qreal w = 48.0;
	qreal h = 26.0;
	if( node.isGroupDummy ) {
		h = kToggleRadius * 2.0;
		if( node.collapsed ) {
			const QString badge = QStringLiteral("+%1").arg(node.hiddenCount);
			QFont bf = font();
			bf.setPointSizeF(8.5);
			bf.setBold(true);
			w = qMax(kToggleRadius * 2.0, QFontMetricsF(bf).horizontalAdvance(badge) + 10.0);
		} else {
			w = kToggleRadius * 2.0;
		}
	} else if( node.isTable && !node.tableRows.isEmpty() ) {
		const int nRows = static_cast<int>(node.tableRows.size());
		const int nCols = static_cast<int>(node.tableRows[0].size());
		QFont bodyFont = font();
		QFont headerFont = bodyFont;
		headerFont.setBold(true);
		const QFontMetricsF fmBody(bodyFont);
		const QFontMetricsF fmHeader(headerFont);

		node.tableColWidths.assign(nCols, 36.0);
		for( int r = 0; r < nRows; ++r ) {
			const QFontMetricsF &fm = (r < node.tableHeaderRows) ? fmHeader : fmBody;
			for( int c = 0; c < nCols && c < node.tableRows[r].size(); ++c ) {
				qreal maxLineW = 0.0;
				for( const QString &part : node.tableRows[r][c].split(QChar('\n')) )
					maxLineW = qMax(maxLineW, fm.horizontalAdvance(part));
				const qreal tw = std::ceil(maxLineW) + kTableCellPadX * 2.0;
				node.tableColWidths[c] = qMax(node.tableColWidths[c], qMin(kMaxTableColWidth, tw));
			}
		}
		node.tableRowHeights.assign(nRows, 22.0);
		for( int r = 0; r < nRows; ++r ) {
			const QFontMetricsF &fm = (r < node.tableHeaderRows) ? fmHeader : fmBody;
			qreal maxH = std::ceil(fm.height()) + kTableCellPadY * 2.0;
			for( int c = 0; c < nCols && c < node.tableRows[r].size(); ++c ) {
				const qreal availW = qMax(16.0, node.tableColWidths[c] - kTableCellPadX * 2.0);
				const QRectF tb = fm.boundingRect(
					QRectF(0.0, 0.0, availW, 10000.0),
					Qt::AlignLeft | Qt::TextWordWrap,
					node.tableRows[r][c]);
				maxH = qMax(maxH, std::ceil(tb.height()) + kTableCellPadY * 2.0);
			}
			node.tableRowHeights[r] = maxH;
		}
		w = 0.0;
		for( qreal cw : node.tableColWidths ) w += cw;
		h = 0.0;
		for( qreal rh : node.tableRowHeights ) h += rh;
		w = qMax(48.0, w);
		h = qMax(26.0, h);
	} else if( node.isImagePreview ) {
		const QPixmap &pm = !node.inlinePixmap.isNull() ? node.inlinePixmap : loadImageCached(node.imagePath);
		if( !pm.isNull() && pm.width() > 0 && pm.height() > 0 ) {
			const qreal dpr = qMax<qreal>(1.0, pm.devicePixelRatio());
			QSizeF sz(pm.width() / dpr, pm.height() / dpr);
			if( sz.width() > kMaxImageWidth || sz.height() > kMaxImageHeight )
				sz.scale(kMaxImageWidth, kMaxImageHeight, Qt::KeepAspectRatio);
			node.imageDisplaySize = sz;
			w = std::ceil(sz.width()) + kImagePad * 2.0;
			h = std::ceil(sz.height()) + kImagePad * 2.0;
		} else {
			node.imageDisplaySize = QSizeF();
			const QFontMetricsF fm(font());
			const QString errText = QStringLiteral("(image not found: %1)").arg(node.text);
			const QRectF tb = fm.boundingRect(
				QRectF(0.0, 0.0, kMaxNodeTextWidth, 10000.0),
				Qt::AlignLeft | Qt::TextWordWrap,
				errText);
			w = qMax(80.0, std::ceil(tb.width()) + kNodePadX * 2.0);
			h = qMax(26.0, std::ceil(tb.height()) + kNodePadY * 2.0);
		}
	} else {
		QFont f = font();
		if( depth == 0 ) {
			f.setPointSizeF(qMax(12.0, f.pointSizeF() + 3.0));
			f.setBold(true);
		} else if( depth == 1 && node.headingLevel > 0 ) {
			f.setPointSizeF(qMax(10.5, f.pointSizeF() + 1.0));
			f.setBold(true);
		} else if( node.headingLevel > 0 ) {
			f.setBold(true);
		}
		const QFontMetricsF fm(f);
		const QRectF textBounds = fm.boundingRect(
			QRectF(0.0, 0.0, kMaxNodeTextWidth, 10000.0),
			Qt::AlignLeft | Qt::TextWordWrap,
			node.text);
		w = qMax(48.0, std::ceil(textBounds.width()) + kNodePadX * 2.0);
		h = qMax(26.0, std::ceil(textBounds.height()) + kNodePadY * 2.0);
	}
	node.rect = QRectF(0.0, 0.0, w, h);

	if( node.children.isEmpty() || node.collapsed ) {
		node.subtreeHeight = h;
		return h;
	}
	qreal sumH = 0.0;
	for( int i = 0; i < node.children.size(); ++i ) {
		const int childBranch = (depth == 0) ? i : branchIdx;
		if( i > 0 ) sumH += kNodeGapY;
		sumH += measureNode(*node.children[i], depth + 1, childBranch);
	}
	node.subtreeHeight = qMax(h, sumH);
	return node.subtreeHeight;
}

void MindMapView::positionNode(Node &node, qreal x, qreal yTop)
{
	node.subtreeTop = yTop;
	node.subtreeBottom = yTop + node.subtreeHeight;
	const qreal nodeY = yTop + (node.subtreeHeight - node.rect.height()) * 0.5;
	node.rect.moveTo(x, nodeY);

	if( node.isGroupDummy ) {
		node.toggleRect = node.rect;
	} else if( !node.children.isEmpty() ) {
		const qreal cy = node.rect.center().y();
		if( node.collapsed && !node.isImage ) {
			const QString badge = QStringLiteral("+%1").arg(node.hiddenCount);
			QFont bf = font();
			bf.setPointSizeF(8.5);
			bf.setBold(true);
			const qreal bw = qMax(kToggleRadius * 2.0, QFontMetricsF(bf).horizontalAdvance(badge) + 10.0);
			node.toggleRect = QRectF(node.rect.right() + 4.0, cy - kToggleRadius, bw, kToggleRadius * 2.0);
		} else {
			node.toggleRect = QRectF(node.rect.right() + 4.0, cy - kToggleRadius, kToggleRadius * 2.0, kToggleRadius * 2.0);
		}
	} else {
		node.toggleRect = QRectF();
	}

	if( node.children.isEmpty() || node.collapsed )
		return;

	qreal childrenTotalH = 0.0;
	for( int i = 0; i < node.children.size(); ++i ) {
		if( i > 0 ) childrenTotalH += kNodeGapY;
		childrenTotalH += node.children[i]->subtreeHeight;
	}
	qreal curY = yTop + (node.subtreeHeight - childrenTotalH) * 0.5;
	const qreal childX = node.isGroupDummy
		? (node.toggleRect.right() + kNodeGapX * 0.7)
		: (node.toggleRect.right() + kNodeGapX - (kToggleRadius * 2.0 + 4.0));
	for( auto &child : node.children ) {
		positionNode(*child, childX, curY);
		curY += child->subtreeHeight + kNodeGapY;
	}
}

void MindMapView::rebuildLayout()
{
	if( !m_root )
		return;
	measureNode(*m_root, 0, 0);
	positionNode(*m_root, 0.0, 0.0);
}

void MindMapView::drawSubtree(QPainter &p, const Node &node, const QRectF &visRect) const
{
	if( node.subtreeBottom < visRect.top() || node.subtreeTop > visRect.bottom() )
		return;
	const NodeStyle st = styleForNode(
		node.depth, node.headingLevel, node.isList, node.isCheckbox, node.checked, node.isCode, node.isQuote, node.isImage, node.isImagePreview, node.isTable, m_darkMode);

	//	子へのベジェ曲線接続を先に描く
	if( !node.collapsed && !node.children.isEmpty() ) {
		const QPointF p0(node.toggleRect.right(), node.rect.center().y());
		for( const auto &child : node.children ) {
			const qreal edgeTop = qMin(p0.y(), child->rect.center().y());
			const qreal edgeBot = qMax(p0.y(), child->rect.center().y());
			if( edgeBot < visRect.top() || edgeTop > visRect.bottom() )
				continue;
			const NodeStyle cst = styleForNode(
				child->depth, child->headingLevel, child->isList, child->isCheckbox, child->checked, child->isCode, child->isQuote, child->isImage, child->isImagePreview, child->isTable, m_darkMode);
			const QPointF p3(child->rect.left(), child->rect.center().y());
			const qreal dx = (p3.x() - p0.x()) * 0.5;
			QPainterPath path(p0);
			path.cubicTo(QPointF(p0.x() + dx, p0.y()), QPointF(p3.x() - dx, p3.y()), p3);
			p.setPen(QPen(cst.edge, node.depth == 0 ? 2.0 : 1.5, Qt::SolidLine, Qt::RoundCap));
			p.setBrush(Qt::NoBrush);
			p.drawPath(path);
		}
	}

	//	ノード本体（ダミーグループノードはボタンのみ描画）
	const bool isCurrent = (!m_currentKey.isEmpty() && node.collapseKey == m_currentKey);
	const bool isSelected = m_selectedKeys.contains(node.collapseKey);
	if( !node.isGroupDummy && node.rect.intersects(visRect) ) {
		const bool isActive = isCurrent
			|| (m_currentKey.isEmpty() && m_activeLine >= 0 && node.srcLine == m_activeLine && !node.isImagePreview);
		const QColor bg = st.bg;
		QColor border = st.border;
		qreal penW = st.penW;
		if( isActive ) {
			border = QColor(0x25, 0x63, 0xEB);
			penW = hasFocus() ? 2.8 : 2.2;
		} else if( isSelected ) {
			border = QColor(0x3B, 0x82, 0xF6);
			penW = 2.2;
		}

		const qreal radius = (node.depth == 0) ? 10.0 : 7.0;
		if( isActive && hasFocus() ) {
			p.setBrush(Qt::NoBrush);
			p.setPen(QPen(QColor(0x3B, 0x82, 0xF6, 0x55), 5.5));
			p.drawRoundedRect(node.rect.adjusted(-1.5, -1.5, 1.5, 1.5), radius + 1.5, radius + 1.5);
		} else if( isSelected ) {
			p.setBrush(Qt::NoBrush);
			p.setPen(QPen(QColor(0x3B, 0x82, 0xF6, 0x3A), 4.0));
			p.drawRoundedRect(node.rect.adjusted(-1.0, -1.0, 1.0, 1.0), radius + 1.0, radius + 1.0);
		}
		if( node.isTable && !node.tableRows.isEmpty() ) {
			p.save();
			QPainterPath clip;
			clip.addRoundedRect(node.rect, radius, radius);
			p.setClipPath(clip);

			const int nRows = static_cast<int>(node.tableRows.size());
			const int nCols = static_cast<int>(node.tableColWidths.size());
			QFont bodyFont = font();
			QFont headerFont = bodyFont;
			headerFont.setBold(true);

			qreal y = node.rect.top();
			for( int r = 0; r < nRows && r < node.tableRowHeights.size(); ++r ) {
				const qreal rh = node.tableRowHeights[r];
				const bool isHdr = (r < node.tableHeaderRows);
				const QColor rowBg = isHdr
					? (m_darkMode ? QColor(0x26, 0x34, 0x47) : QColor(0xE6, 0xF0, 0xFF))
					: (((r - node.tableHeaderRows) % 2 == 0)
						? (m_darkMode ? QColor(0x22, 0x25, 0x2C) : Qt::white)
						: (m_darkMode ? QColor(0x2A, 0x2E, 0x37) : QColor(0xF8, 0xFA, 0xFC)));
				p.fillRect(QRectF(node.rect.left(), y, node.rect.width(), rh), rowBg);

				p.setFont(isHdr ? headerFont : bodyFont);
				p.setPen(st.text);
				qreal x = node.rect.left();
				for( int c = 0; c < nCols; ++c ) {
					const qreal cw = node.tableColWidths[c];
					if( c < node.tableRows[r].size() ) {
						const QRectF cellRect(x + kTableCellPadX, y + kTableCellPadY,
							cw - kTableCellPadX * 2.0, rh - kTableCellPadY * 2.0);
						const Qt::Alignment al = (c < node.tableAligns.size())
							? node.tableAligns[c]
							: (Qt::AlignLeft | Qt::AlignVCenter);
						p.drawText(cellRect, al | Qt::TextWordWrap, node.tableRows[r][c]);
					}
					x += cw;
				}
				y += rh;
			}

			//	内部罫線
			p.setPen(QPen(m_darkMode ? QColor(0x3E, 0x44, 0x52) : QColor(0xCB, 0xD5, 0xE1), 1.0));
			qreal ly = node.rect.top();
			for( int r = 0; r < nRows - 1 && r < node.tableRowHeights.size(); ++r ) {
				ly += node.tableRowHeights[r];
				p.drawLine(QPointF(node.rect.left(), ly), QPointF(node.rect.right(), ly));
			}
			qreal lx = node.rect.left();
			for( int c = 0; c < nCols - 1; ++c ) {
				lx += node.tableColWidths[c];
				p.drawLine(QPointF(lx, node.rect.top()), QPointF(lx, node.rect.bottom()));
			}
			p.restore();

			p.setBrush(Qt::NoBrush);
			p.setPen(QPen(border, penW));
			p.drawRoundedRect(node.rect, radius, radius);
		} else {
			p.setBrush(bg);
			p.setPen(QPen(border, penW));
			p.drawRoundedRect(node.rect, radius, radius);

			if( node.isImagePreview ) {
				const QPixmap &pm = !node.inlinePixmap.isNull() ? node.inlinePixmap : loadImageCached(node.imagePath);
				if( !pm.isNull() && node.imageDisplaySize.isValid() ) {
					const QRectF imgRect(
						node.rect.left() + kImagePad,
						node.rect.top() + kImagePad,
						node.imageDisplaySize.width(),
						node.imageDisplaySize.height());
					p.save();
					QPainterPath clip;
					clip.addRoundedRect(imgRect, 4.0, 4.0);
					p.setClipPath(clip);
					p.setRenderHint(QPainter::SmoothPixmapTransform, true);
					p.drawPixmap(imgRect, pm, QRectF(pm.rect()));
					p.restore();
				} else {
					p.setFont(font());
					p.setPen(st.text);
					const QRectF textRect = node.rect.adjusted(kNodePadX, kNodePadY, -kNodePadX, -kNodePadY);
					p.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap,
						QStringLiteral("(image not found: %1)").arg(node.text));
				}
			} else {
				QFont f = font();
				if( node.depth == 0 ) {
					f.setPointSizeF(qMax(12.0, f.pointSizeF() + 3.0));
					f.setBold(true);
				} else if( node.depth == 1 && node.headingLevel > 0 ) {
					f.setPointSizeF(qMax(10.5, f.pointSizeF() + 1.0));
					f.setBold(true);
				} else if( node.headingLevel > 0 ) {
					f.setBold(true);
				}
				p.setFont(f);
				p.setPen(st.text);
				const QRectF textRect = node.rect.adjusted(kNodePadX, kNodePadY, -kNodePadX, -kNodePadY);
				p.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap, node.text);
			}
		}
		if( isSelected ) {
			p.setBrush(QColor(0x3B, 0x82, 0xF6, 0x22));
			p.setPen(Qt::NoPen);
			p.drawRoundedRect(node.rect, radius, radius);
		}
	}

	//	ノード右端の折り畳みボタン
	if( !node.children.isEmpty() && node.toggleRect.isValid() && node.toggleRect.intersects(visRect) ) {
		const bool dummyHilite = node.isGroupDummy && (isCurrent || isSelected);
		if( dummyHilite ) {
			p.setBrush(Qt::NoBrush);
			p.setPen(QPen(hasFocus() ? QColor(0x3B, 0x82, 0xF6, 0x66) : QColor(0x25, 0x63, 0xEB, 0x44), 4.5));
			p.drawRoundedRect(node.toggleRect.adjusted(-1.5, -1.5, 1.5, 1.5), kToggleRadius + 1.5, kToggleRadius + 1.5);
		}
		const QColor btnColor = dummyHilite ? QColor(0x25, 0x63, 0xEB) : st.toggle;
		p.setPen(QPen(btnColor, dummyHilite ? 2.2 : 1.4));
		p.setBrush(node.collapsed ? btnColor : (m_darkMode ? QColor(0x26, 0x29, 0x32) : Qt::white));
		p.drawRoundedRect(node.toggleRect, kToggleRadius, kToggleRadius);

		QFont bf = font();
		bf.setPointSizeF(8.5);
		bf.setBold(true);
		p.setFont(bf);
		p.setPen(node.collapsed ? Qt::white : btnColor);
		QString label;
		if( !node.collapsed )
			label = QStringLiteral("−");
		else if( node.isImage )
			label = QStringLiteral("+");
		else
			label = QStringLiteral("+%1").arg(node.hiddenCount);
		p.drawText(node.toggleRect, Qt::AlignCenter, label);
	}

	if( !node.collapsed ) {
		for( const auto &child : node.children )
			drawSubtree(p, *child, visRect);
	}
}

void MindMapView::paintEvent(QPaintEvent *event)
{
	Q_UNUSED(event);
	QPainter p(this);
	p.fillRect(rect(), m_darkMode ? QColor(0x18, 0x1A, 0x20) : QColor(0xFA, 0xFB, 0xFC));
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setRenderHint(QPainter::TextAntialiasing, true);

	if( m_root ) {
		const QPointF sceneTL = widgetToScene(QPointF(0.0, 0.0));
		const QPointF sceneBR = widgetToScene(QPointF(width(), height()));
		const QRectF sceneVis = QRectF(sceneTL, sceneBR).normalized().adjusted(-40.0, -40.0, 40.0, 40.0);
		p.save();
		p.translate(m_pan);
		p.scale(m_zoom, m_zoom);
		drawSubtree(p, *m_root, sceneVis);
		p.restore();
	}

	//	フォーカス時は外周にさりげないフォーカス枠を表示
	if( hasFocus() ) {
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(QColor(0x3B, 0x82, 0xF6), 2.0));
		p.drawRect(QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0));
	}

	//	右下に小さくズーム率と操作ヒント（フルスクリーン時はフッターと重複するため非表示可）
	if( m_showCornerHint ) {
		QFont hf = font();
		hf.setPointSizeF(8.5);
		p.setFont(hf);
		p.setPen(m_darkMode ? QColor(0x9C, 0xA3, 0xAF) : QColor(0x88, 0x88, 0x88));
		const QString info = QStringLiteral("MindMap  %1%   (Arrows: Move, F2: Edit, Space: Fold, Drag: Pan, Ctrl+Wheel: Zoom)")
			.arg(qRound(m_zoom * 100.0));
		p.drawText(rect().adjusted(8, 0, -10, -6), Qt::AlignRight | Qt::AlignBottom, info);
	}
}

QPointF MindMapView::widgetToScene(const QPointF &pt) const
{
	return (pt - m_pan) / m_zoom;
}

MindMapView::Node *MindMapView::hitTestToggle(Node &node, const QPointF &scenePt)
{
	if( !node.children.isEmpty() && node.toggleRect.adjusted(-3.0, -3.0, 3.0, 3.0).contains(scenePt) )
		return &node;
	if( !node.collapsed ) {
		for( auto &child : node.children ) {
			if( Node *hit = hitTestToggle(*child, scenePt) )
				return hit;
		}
	}
	return nullptr;
}

MindMapView::Node *MindMapView::hitTestNode(Node &node, const QPointF &scenePt)
{
	if( !node.isGroupDummy && node.rect.contains(scenePt) )
		return &node;
	if( !node.collapsed ) {
		for( auto &child : node.children ) {
			if( Node *hit = hitTestNode(*child, scenePt) )
				return hit;
		}
	}
	return nullptr;
}

MindMapView::Node *MindMapView::findNodeByKey(Node &node, const QString &key, bool visibleOnly) const
{
	if( node.collapseKey == key )
		return &node;
	if( !visibleOnly || !node.collapsed ) {
		for( const auto &child : node.children ) {
			if( Node *hit = findNodeByKey(*child, key, visibleOnly) )
				return hit;
		}
	}
	return nullptr;
}

MindMapView::Node *MindMapView::findNodeByLine(Node &node, int srcLine) const
{
	if( !node.isGroupDummy && !node.isImagePreview && node.srcLine == srcLine )
		return &node;
	if( !node.collapsed ) {
		for( const auto &child : node.children ) {
			if( Node *hit = findNodeByLine(*child, srcLine) )
				return hit;
		}
	}
	return nullptr;
}

MindMapView::Node *MindMapView::findNearestNodeByLine(Node &node, int srcLine) const
{
	if( Node *exact = findNodeByLine(node, srcLine) )
		return exact;
	QVector<Node *> vis;
	collectVisibleNodes(node, vis);
	Node *bestBefore = nullptr;
	int bestBeforeLine = -1;
	Node *bestAfter = nullptr;
	int bestAfterLine = 1000000000;
	for( Node *cand : vis ) {
		if( cand->isGroupDummy || cand->isImagePreview || cand->srcLine < 0 )
			continue;
		const int endLn = (cand->srcEndLine >= cand->srcLine) ? cand->srcEndLine : cand->srcLine;
		if( srcLine >= cand->srcLine && srcLine <= endLn )
			return cand;
		if( cand->srcLine <= srcLine && cand->srcLine > bestBeforeLine ) {
			bestBeforeLine = cand->srcLine;
			bestBefore = cand;
		} else if( cand->srcLine > srcLine && cand->srcLine < bestAfterLine ) {
			bestAfterLine = cand->srcLine;
			bestAfter = cand;
		}
	}
	return bestBefore ? bestBefore : bestAfter;
}

void MindMapView::collectLineRange(const Node &node, int &minLine, int &maxLine) const
{
	if( node.srcLine >= 0 ) {
		const int endLn = (node.srcEndLine >= node.srcLine) ? node.srcEndLine : node.srcLine;
		if( minLine < 0 || node.srcLine < minLine )
			minLine = node.srcLine;
		if( endLn > maxLine )
			maxLine = endLn;
	}
	for( const auto &child : node.children )
		collectLineRange(*child, minLine, maxLine);
}

void MindMapView::collectVisibleNodes(Node &node, QVector<Node *> &out) const
{
	out.append(&node);
	if( !node.collapsed ) {
		for( const auto &child : node.children )
			collectVisibleNodes(*child, out);
	}
}

void MindMapView::ensureNodeVisible(const Node &node)
{
	const QRectF r = node.rect;
	if( !r.isValid() )
		return;
	const qreal margin = 28.0;
	const qreal left = r.left() * m_zoom + m_pan.x();
	const qreal right = r.right() * m_zoom + m_pan.x();
	const qreal top = r.top() * m_zoom + m_pan.y();
	const qreal bottom = r.bottom() * m_zoom + m_pan.y();
	if( left < margin )
		m_pan.rx() += (margin - left);
	else if( right > width() - margin )
		m_pan.rx() -= (right - (width() - margin));
	if( top < margin )
		m_pan.ry() += (margin - top);
	else if( bottom > height() - margin )
		m_pan.ry() -= (bottom - (height() - margin));
}

void MindMapView::selectNode(Node *node, bool notifyEditor, bool focusEditor, bool keepSelection)
{
	if( !node )
		return;
	if( !keepSelection ) {
		m_selectedKeys.clear();
		m_selectionAnchorKey.clear();
	}
	m_currentKey = node->collapseKey;
	if( node->srcLine >= 0 )
		m_activeLine = node->srcLine;
	ensureNodeVisible(*node);
	update();
	if( notifyEditor && m_onNodeClicked && (node->srcLine >= 0 || focusEditor) )
		m_onNodeClicked(node->srcLine, focusEditor);
}

void MindMapView::updateRangeSelection(Node *anchor, Node *target)
{
	m_selectedKeys.clear();
	if( !anchor || !target )
		return;
	if( anchor->parent && anchor->parent == target->parent ) {
		const auto &sibs = anchor->parent->children;
		int iA = -1, iT = -1;
		for( int i = 0; i < sibs.size(); ++i ) {
			if( sibs[i].get() == anchor ) iA = i;
			if( sibs[i].get() == target ) iT = i;
		}
		if( iA >= 0 && iT >= 0 ) {
			const int lo = qMin(iA, iT);
			const int hi = qMax(iA, iT);
			for( int i = lo; i <= hi; ++i )
				m_selectedKeys.insert(sibs[i]->collapseKey);
			return;
		}
	}
	if( m_root ) {
		QVector<Node *> vis;
		collectVisibleNodes(*m_root, vis);
		const qreal y1 = anchor->rect.center().y();
		const qreal y2 = target->rect.center().y();
		const qreal loY = qMin(y1, y2) - 0.5;
		const qreal hiY = qMax(y1, y2) + 0.5;
		for( Node *cand : vis ) {
			if( cand->depth == target->depth ) {
				const qreal cy = cand->rect.center().y();
				if( cy >= loY && cy <= hiY )
					m_selectedKeys.insert(cand->collapseKey);
			}
		}
	}
	m_selectedKeys.insert(anchor->collapseKey);
	m_selectedKeys.insert(target->collapseKey);
}

void MindMapView::setNodeCollapsedState(Node *node, bool collapsed)
{
	if( !node || node->children.isEmpty() )
		return;
	node->collapsed = collapsed;
	if( node->isImage ) {
		if( node->collapsed )
			m_expandedImageKeys.remove(node->collapseKey);
		else
			m_expandedImageKeys.insert(node->collapseKey);
	} else {
		if( node->collapsed )
			m_collapsedKeys.insert(node->collapseKey);
		else
			m_collapsedKeys.remove(node->collapseKey);
	}
}

void MindMapView::toggleNode(Node *node)
{
	if( !node || node->children.isEmpty() )
		return;
	const bool hadAnchor = !node->toggleRect.isEmpty();
	const QPointF oldAnchor(node->toggleRect.left(), node->toggleRect.center().y());
	setNodeCollapsedState(node, !node->collapsed);
	rebuildLayout();
	if( hadAnchor && !node->toggleRect.isEmpty() ) {
		const QPointF newAnchor(node->toggleRect.left(), node->toggleRect.center().y());
		m_pan -= (newAnchor - oldAnchor) * m_zoom;
	}
	//	折り畳みでカレントノードが隠れた場合はトグルしたノードをカレントにする
	if( m_root && !m_currentKey.isEmpty() && !findNodeByKey(*m_root, m_currentKey, true) )
		m_currentKey = node->collapseKey;
	update();
}

void MindMapView::foldByHeadingLevel(int minLevel)
{
	if( !m_root )
		return;
	Node *prevCur = m_currentKey.isEmpty() ? nullptr : findNodeByKey(*m_root, m_currentKey, false);
	std::function<void(Node &)> walk = [&](Node &node) {
		if( !node.isImage && !node.children.isEmpty() ) {
			bool wantFold = false;
			if( minLevel < 0 ) {
				//	zM: 全折り畳み（仮想ドキュメントルートのみ展開を維持）
				wantFold = !(node.parent == nullptr && node.srcLine < 0);
			} else if( minLevel > 0 ) {
				wantFold = (node.headingLevel >= minLevel);
			}
			setNodeCollapsedState(&node, wantFold);
		}
		for( auto &child : node.children )
			walk(*child);
	};
	walk(*m_root);
	rebuildLayout();
	Node *visCur = m_currentKey.isEmpty() ? nullptr : findNodeByKey(*m_root, m_currentKey, true);
	if( !visCur ) {
		Node *p = prevCur ? prevCur->parent : nullptr;
		while( p && !findNodeByKey(*m_root, p->collapseKey, true) )
			p = p->parent;
		visCur = p ? p : m_root.get();
		m_currentKey = visCur->collapseKey;
		m_selectedKeys.clear();
		m_selectionAnchorKey.clear();
	}
	ensureNodeVisible(*visCur);
	update();
}

void MindMapView::updateInlineEditGeometry(const Node &node)
{
	if( !m_inlineEdit )
		return;
	const QPointF topLeft = node.rect.topLeft() * m_zoom + m_pan;
	const QSizeF sz = node.rect.size() * m_zoom;
	int editW = qMax(240, static_cast<int>(std::ceil(sz.width())) + 24);
	int editH = qMax(54, static_cast<int>(std::ceil(sz.height())) + 18);
	int editX = static_cast<int>(std::floor(topLeft.x()));
	int editY = static_cast<int>(std::floor(topLeft.y()));
	if( editX + editW > width() - 8 )
		editW = qMax(160, width() - 8 - editX);
	editX = qBound(4, editX, qMax(4, width() - editW - 4));
	editY = qBound(4, editY, qMax(4, height() - editH - 4));
	m_inlineEdit->setGeometry(editX, editY, editW, editH);
}

void MindMapView::startInlineEdit(Node *node, EditStartMode mode)
{
	if( !m_inlineEdit || !node )
		return;
	const bool isVirtualRoot = (node->depth == 0 && node->srcLine < 0);
	if( isVirtualRoot ) {
		//	すでに H1 が存在する（複数 H1 文書の）仮想ルートは編集不可にする
		for( const auto &ch : node->children ) {
			if( ch->headingLevel == 1 )
				return;
		}
	}
	if( (!isVirtualRoot && node->srcLine < 0) || node->isGroupDummy || node->isImagePreview || node->isImage || node->isTable || node->isCode || node->isAbstract || node->isAozoraHeading )
		return;

	ensureNodeVisible(*node);
	update();

	m_editingVirtualRoot = isVirtualRoot;
	m_editingSrcLine = node->srcLine;
	m_editingPrefix = isVirtualRoot ? QStringLiteral("# ") : node->rawPrefix;
	m_editingCollapseKey = node->collapseKey;
	QString editText = isVirtualRoot ? node->text : node->rawContent;
	QStringList codeSpans;
	editText = maskInlineCodeSpans(editText, codeSpans, true);
	static const QRegularExpression reEditBr(QStringLiteral(R"((?<!\\)<br\s*/?\s*>)"), QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression reEditColonBr(QStringLiteral(R"((?<!\\):br:)"));
	const QRegularExpressionMatch brMatch = reEditBr.match(editText);
	const bool hasColonBr = reEditColonBr.match(editText).hasMatch();
	m_editingBreakToken = (brMatch.hasMatch() && !hasColonBr)
		? brMatch.captured(0)
		: QStringLiteral(":br:");
	editText.replace(reEditBr, QStringLiteral("\n"));
	editText.replace(reEditColonBr, QStringLiteral("\n"));
	restoreInlineCodeSpans(editText, codeSpans);
	m_editingOrigContent = editText;

	QFont f = font();
	if( node->depth == 0 ) {
		f.setPointSizeF(qMax(11.0, (f.pointSizeF() + 2.0) * qBound(0.75, m_zoom, 1.5)));
		f.setBold(true);
	} else {
		f.setPointSizeF(qMax(9.0, f.pointSizeF() * qBound(0.75, m_zoom, 1.5)));
		if( node->headingLevel > 0 )
			f.setBold(true);
	}
	m_inlineEdit->setFont(f);
	updateInlineEditGeometry(*node);
	m_inlineEdit->setPlainText(m_editingOrigContent);
	if( mode == EditStartMode::SelectAll ) {
		m_inlineEdit->selectAll();
	} else {
		QTextCursor tc = m_inlineEdit->textCursor();
		tc.movePosition(mode == EditStartMode::Start ? QTextCursor::Start : QTextCursor::End);
		m_inlineEdit->setTextCursor(tc);
	}
	m_inlineEdit->show();
	m_inlineEdit->raise();
	m_inlineEdit->setFocus();

	if( m_onStatusMessage ) {
		m_onStatusMessage(m_viKeybind
			? QStringLiteral("Enter: Newline, Esc / Ctrl+Enter: Commit")
			: QStringLiteral("Enter: Commit, Shift+Enter: Newline, Esc: Cancel"));
	}
}

void MindMapView::finishInlineEdit(bool commit)
{
	if( m_finishingEdit || !m_inlineEdit || !m_inlineEdit->isVisible() )
		return;
	m_finishingEdit = true;
	const bool hadFocus = m_inlineEdit->hasFocus();
	const bool isVirtualRoot = m_editingVirtualRoot;
	const int srcLine = m_editingSrcLine;
	const QString prefix = m_editingPrefix;
	const QString origContent = m_editingOrigContent;
	const QString oldCollapseKey = m_editingCollapseKey;
	const QString breakToken = m_editingBreakToken.isEmpty() ? QStringLiteral(":br:") : m_editingBreakToken;
	const QString newContent = m_inlineEdit->toPlainText();
	m_editingVirtualRoot = false;
	m_editingSrcLine = -1;
	m_editingPrefix.clear();
	m_editingOrigContent.clear();
	m_editingCollapseKey.clear();
	m_editingBreakToken.clear();
	m_inlineEdit->hide();
	if( hadFocus )
		setFocus(Qt::OtherFocusReason);
	if( m_onStatusMessage )
		m_onStatusMessage(QString());

	if( commit && m_onNodeEdited ) {
		auto encodeNewlines = [&breakToken](QString s) -> QString {
			s.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
			s.replace(QChar('\r'), QChar('\n'));
			s.replace(QChar('\n'), breakToken);
			return s;
		};
		auto migrateKeys = [&](const QString &oldKey, const QString &newKey, Node *updatedNode) {
			if( oldKey.isEmpty() || newKey.isEmpty() || oldKey == newKey )
				return;
			const QString oldSub = oldKey + QLatin1Char('/');
			auto migrateSet = [&](QSet<QString> &set) -> bool {
				QVector<QPair<QString, QString>> changes;
				for( const QString &k : set ) {
					if( k == oldKey )
						changes.append({ k, newKey });
					else if( k.startsWith(oldSub) )
						changes.append({ k, newKey + k.mid(oldKey.size()) });
				}
				for( const auto &ch : changes ) {
					set.remove(ch.first);
					set.insert(ch.second);
				}
				return !changes.isEmpty();
			};
			const bool changedCol = migrateSet(m_collapsedKeys);
			const bool changedImg = migrateSet(m_expandedImageKeys);
			if( (changedCol || changedImg) && updatedNode ) {
				std::function<void(Node &)> syncSub = [&](Node &n) {
					if( n.isImage )
						n.collapsed = !m_expandedImageKeys.contains(n.collapseKey);
					else
						n.collapsed = m_collapsedKeys.contains(n.collapseKey);
					for( auto &ch : n.children )
						syncSub(*ch);
				};
				syncSub(*updatedNode);
				rebuildLayout();
			}
		};
		if( isVirtualRoot ) {
			if( !newContent.trimmed().isEmpty() ) {
				m_onNodeEdited(-1, prefix + encodeNewlines(newContent));
				if( m_root ) {
					Node *updated = findNodeByLine(*m_root, 0);
					if( !updated ) updated = m_root.get();
					migrateKeys(oldCollapseKey, updated->collapseKey, updated);
					m_currentKey = updated->collapseKey;
					if( updated->srcLine >= 0 ) m_activeLine = updated->srcLine;
					ensureNodeVisible(*updated);
				}
			}
		} else if( srcLine >= 0 && newContent != origContent ) {
			m_onNodeEdited(srcLine, prefix + encodeNewlines(newContent));
			if( m_root ) {
				std::function<Node *(Node &)> findAnyByLine = [&](Node &n) -> Node * {
					if( !n.isGroupDummy && !n.isImagePreview && n.srcLine == srcLine )
						return &n;
					for( auto &ch : n.children ) {
						if( Node *hit = findAnyByLine(*ch) )
							return hit;
					}
					return nullptr;
				};
				if( Node *updated = findAnyByLine(*m_root) ) {
					migrateKeys(oldCollapseKey, updated->collapseKey, updated);
					m_currentKey = updated->collapseKey;
					m_activeLine = srcLine;
					ensureNodeVisible(*updated);
				}
			}
		}
	}
	m_finishingEdit = false;
	update();
}

bool MindMapView::event(QEvent *event)
{
	if( event->type() == QEvent::ShortcutOverride ) {
		auto *ke = static_cast<QKeyEvent *>(event);
		if( (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)
			&& (ke->modifiers() & Qt::ControlModifier) != 0 ) {
			event->accept();
			return true;
		}
		if( (!m_inlineEdit || !m_inlineEdit->isVisible())
			&& (ke->modifiers() & Qt::ControlModifier) != 0
			&& (ke->modifiers() & Qt::AltModifier) == 0
			&& (ke->key() == Qt::Key_Z || ke->key() == Qt::Key_Y) ) {
			event->accept();
			return true;
		}
	}
	return QWidget::event(event);
}

void MindMapView::insertSiblingNode(Node *cur, bool after)
{
	if( !cur || !m_onLineInserted )
		return;
	if( cur->depth == 0 && cur->srcLine < 0 )
		return;
	if( cur->isImagePreview && cur->parent )
		cur = cur->parent;
	int minLine = -1;
	int maxLine = -1;
	collectLineRange(*cur, minLine, maxLine);
	if( minLine < 0 || maxLine < minLine )
		return;

	const int insertLine = after ? (maxLine + 1) : minLine;
	QString prefix;
	auto inheritParentBlockPrefix = [](const Node *parent) -> QString {
		if( !parent )
			return QString();
		if( parent->isList || parent->isCheckbox ) {
			qsizetype sp = 0;
			while( sp < parent->rawPrefix.size() && (parent->rawPrefix[sp] == QChar(' ') || parent->rawPrefix[sp] == QChar('\t')) )
				++sp;
			return parent->rawPrefix.left(sp) + QStringLiteral("  - ");
		}
		if( parent->isQuote )
			return parent->rawPrefix.isEmpty() ? QStringLiteral("> ") : parent->rawPrefix;
		return QString();
	};
	if( cur->headingLevel > 0 ) {
		prefix = QString(cur->headingLevel, QChar('#')) + QStringLiteral(" ");
	} else if( cur->isCheckbox ) {
		prefix = cur->rawPrefix;
		prefix.replace(QStringLiteral("[x]"), QStringLiteral("[ ]"));
		prefix.replace(QStringLiteral("[X]"), QStringLiteral("[ ]"));
		if( prefix.isEmpty() )
			prefix = QStringLiteral("- [ ] ");
	} else if( cur->isList || cur->isQuote ) {
		prefix = cur->rawPrefix;
	} else if( cur->isTable || cur->isCode || cur->isImage || cur->isGroupDummy ) {
		prefix = inheritParentBlockPrefix(cur->parent);
	} else {
		prefix = cur->rawPrefix;
	}

	m_onLineInserted(insertLine, prefix + QStringLiteral("New Node"));
	if( m_root ) {
		Node *newNode = findNodeByLine(*m_root, insertLine);
		if( !newNode ) {
			//	親ダミー等が折り畳まれていた場合は全ノードから探して祖先を展開
			std::function<Node *(Node &)> findAny = [&](Node &n) -> Node * {
				if( !n.isGroupDummy && !n.isImagePreview && n.srcLine == insertLine )
					return &n;
				for( auto &ch : n.children ) {
					if( Node *hit = findAny(*ch) )
						return hit;
				}
				return nullptr;
			};
			newNode = findAny(*m_root);
			if( newNode ) {
				bool expandedAny = false;
				for( Node *p = newNode->parent; p; p = p->parent ) {
					if( p->collapsed ) {
						setNodeCollapsedState(p, false);
						expandedAny = true;
					}
				}
				if( expandedAny )
					rebuildLayout();
			}
		}
		if( newNode ) {
			selectNode(newNode, true, false);
			startInlineEdit(newNode);
		}
	}
}

bool MindMapView::eventFilter(QObject *obj, QEvent *event)
{
	if( obj == m_inlineEdit ) {
		if( event->type() == QEvent::ShortcutOverride ) {
			auto *ke = static_cast<QKeyEvent *>(event);
			if( (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)
				&& (ke->modifiers() & Qt::ControlModifier) != 0 ) {
				event->accept();
				return true;
			}
		} else if( event->type() == QEvent::KeyPress ) {
			auto *ke = static_cast<QKeyEvent *>(event);
			if( ke->key() == Qt::Key_Escape ) {
				finishInlineEdit(m_viKeybind);
				return true;
			}
			if( ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter ) {
				const Qt::KeyboardModifiers mods = ke->modifiers();
				if( (mods & Qt::ControlModifier) != 0 ) {
					finishInlineEdit(true);
					return true;
				}
				if( m_viKeybind ) {
					//	vi モード時: Enter はそのまま改行
					return false;
				}
				if( (mods & Qt::ShiftModifier) != 0 ) {
					//	非 vi モード時: Shift+Enter は改行
					return false;
				}
				finishInlineEdit(true);
				return true;
			}
		} else if( event->type() == QEvent::FocusOut ) {
			finishInlineEdit(true);
		}
	}
	return QWidget::eventFilter(obj, event);
}

void MindMapView::mousePressEvent(QMouseEvent *event)
{
	m_pendingG = false;
	m_pendingZ = false;
	if( m_inlineEdit && m_inlineEdit->isVisible() )
		finishInlineEdit(true);
	setFocus(Qt::MouseFocusReason);
	if( event->button() == Qt::LeftButton ) {
		const QPointF scenePt = widgetToScene(event->position());
		m_pressedToggle = m_root ? hitTestToggle(*m_root, scenePt) : nullptr;
		m_pressedNode = (!m_pressedToggle && m_root) ? hitTestNode(*m_root, scenePt) : nullptr;
		m_dragging = true;
		m_dragMoved = false;
		m_dragStartPos = event->pos();
		m_dragStartPan = m_pan;
		if( !m_pressedToggle && !m_pressedNode )
			setCursor(Qt::ClosedHandCursor);
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
}

void MindMapView::mouseMoveEvent(QMouseEvent *event)
{
	if( m_dragging ) {
		const QPoint delta = event->pos() - m_dragStartPos;
		if( !m_dragMoved && delta.manhattanLength() > 4 ) {
			m_dragMoved = true;
			setCursor(Qt::ClosedHandCursor);
		}
		if( m_dragMoved ) {
			m_pan = m_dragStartPan + QPointF(delta.x(), delta.y());
			update();
		}
		event->accept();
		return;
	}
	if( m_root ) {
		const QPointF scenePt = widgetToScene(event->position());
		if( hitTestToggle(*m_root, scenePt) || hitTestNode(*m_root, scenePt) )
			setCursor(Qt::PointingHandCursor);
		else
			setCursor(Qt::OpenHandCursor);
	}
	QWidget::mouseMoveEvent(event);
}

void MindMapView::mouseReleaseEvent(QMouseEvent *event)
{
	if( event->button() == Qt::LeftButton && m_dragging ) {
		const bool wasMoved = m_dragMoved;
		Node *toggle = m_pressedToggle;
		Node *node = m_pressedNode;
		m_dragging = false;
		m_dragMoved = false;
		m_pressedToggle = nullptr;
		m_pressedNode = nullptr;
		setCursor(Qt::OpenHandCursor);

		if( !wasMoved ) {
			if( toggle ) {
				toggleNode(toggle);
				if( toggle->isGroupDummy )
					selectNode(toggle, false, false);
			} else if( node ) {
				selectNode(node, true, false);
			}
		}
		event->accept();
		return;
	}
	QWidget::mouseReleaseEvent(event);
}

void MindMapView::mouseDoubleClickEvent(QMouseEvent *event)
{
	if( event->button() == Qt::LeftButton ) {
		const QPointF scenePt = widgetToScene(event->position());
		if( m_root ) {
			if( Node *hit = hitTestNode(*m_root, scenePt) ) {
				selectNode(hit, true, true);
				event->accept();
				return;
			}
		}
		if( !m_root || !hitTestToggle(*m_root, scenePt) ) {
			resetView();
			if( m_onStatusMessage )
				m_onStatusMessage(QStringLiteral("MindMap Zoom: %1%").arg(qRound(m_zoom * 100.0)));
			event->accept();
			return;
		}
	}
	QWidget::mouseDoubleClickEvent(event);
}

void MindMapView::keyPressEvent(QKeyEvent *event)
{
	if( !m_root ) {
		QWidget::keyPressEvent(event);
		return;
	}
	Node *cur = m_currentKey.isEmpty() ? nullptr : findNodeByKey(*m_root, m_currentKey, true);
	if( !cur )
		cur = m_root.get();

	if( event->key() == Qt::Key_Shift || event->key() == Qt::Key_Control
		|| event->key() == Qt::Key_Alt || event->key() == Qt::Key_Meta ) {
		QWidget::keyPressEvent(event);
		return;
	}
	if( m_viKeybind && (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) == 0 ) {
		const QString txt = event->text();
		if( m_pendingZ ) {
			m_pendingZ = false;
			if( txt.size() == 1 && txt[0] >= QChar('0') && txt[0] <= QChar('6') ) {
				foldByHeadingLevel(txt[0].unicode() - '0');
				event->accept();
				return;
			}
			if( txt == QStringLiteral("M") ) {
				foldByHeadingLevel(-1);
				event->accept();
				return;
			}
			if( txt == QStringLiteral("R") ) {
				foldByHeadingLevel(0);
				event->accept();
				return;
			}
		}
		if( m_pendingG ) {
			m_pendingG = false;
			if( txt == QStringLiteral("g") ) {
				selectNode(m_root.get(), true, false);
				event->accept();
				return;
			}
		}
		if( txt == QStringLiteral("z") ) {
			m_pendingZ = true;
			event->accept();
			return;
		}
		if( txt == QStringLiteral("g") ) {
			m_pendingG = true;
			event->accept();
			return;
		}
		if( txt == QStringLiteral("h") ) {
			if( cur->parent )
				selectNode(cur->parent, true, false);
			event->accept();
			return;
		}
		if( txt == QStringLiteral("l") ) {
			if( !cur->children.isEmpty() ) {
				if( cur->collapsed )
					toggleNode(cur);
				selectNode(cur->children.first().get(), true, false);
			}
			event->accept();
			return;
		}
		if( txt == QStringLiteral("j") || txt == QStringLiteral("k") ) {
			if( cur->parent ) {
				const bool down = (txt == QStringLiteral("j"));
				const auto &sibs = cur->parent->children;
				for( int i = 0; i < sibs.size(); ++i ) {
					if( sibs[i].get() == cur ) {
						const int nextIdx = down ? (i + 1) : (i - 1);
						if( nextIdx >= 0 && nextIdx < sibs.size() )
							selectNode(sibs[nextIdx].get(), true, false);
						break;
					}
				}
			}
			event->accept();
			return;
		}
		if( txt == QStringLiteral("i") || txt == QStringLiteral("I") ) {
			startInlineEdit(cur, EditStartMode::Start);
			event->accept();
			return;
		}
		if( txt == QStringLiteral("a") || txt == QStringLiteral("A") ) {
			startInlineEdit(cur, EditStartMode::End);
			event->accept();
			return;
		}
		if( txt == QStringLiteral("o") ) {
			insertSiblingNode(cur, true);
			event->accept();
			return;
		}
		if( txt == QStringLiteral("O") ) {
			insertSiblingNode(cur, false);
			event->accept();
			return;
		}
		if( txt == QStringLiteral("u") ) {
			if( m_onUndoRedo )
				m_onUndoRedo(false);
			event->accept();
			return;
		}
		if( txt == QStringLiteral("U") ) {
			if( m_onUndoRedo )
				m_onUndoRedo(true);
			event->accept();
			return;
		}
		if( txt == QStringLiteral("0") || txt == QStringLiteral("^") ) {
			if( cur->parent && !cur->parent->children.isEmpty() )
				selectNode(cur->parent->children.first().get(), true, false);
			event->accept();
			return;
		}
		if( txt == QStringLiteral("$") ) {
			if( cur->parent && !cur->parent->children.isEmpty() )
				selectNode(cur->parent->children.last().get(), true, false);
			event->accept();
			return;
		}
		if( txt == QStringLiteral("G") ) {
			Node *target = cur;
			while( !target->collapsed && !target->children.isEmpty() )
				target = target->children.last().get();
			if( target == cur ) {
				target = m_root.get();
				while( !target->collapsed && !target->children.isEmpty() )
					target = target->children.last().get();
			}
			selectNode(target, true, false);
			event->accept();
			return;
		}
	} else {
		m_pendingG = false;
		m_pendingZ = false;
	}

	if( (event->modifiers() & Qt::ControlModifier) != 0 && (event->modifiers() & Qt::AltModifier) == 0 ) {
		if( event->key() == Qt::Key_Z ) {
			if( m_onUndoRedo )
				m_onUndoRedo((event->modifiers() & Qt::ShiftModifier) != 0);
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Y ) {
			if( m_onUndoRedo )
				m_onUndoRedo(true);
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Plus || event->key() == Qt::Key_Equal ) {
			zoomStep(+1);
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_Minus ) {
			zoomStep(-1);
			event->accept();
			return;
		}
		if( event->key() == Qt::Key_0 ) {
			zoomStep(0);
			event->accept();
			return;
		}
	}

	switch( event->key() ) {
	case Qt::Key_Right:
		if( !cur->children.isEmpty() ) {
			if( cur->collapsed )
				toggleNode(cur);
			selectNode(cur->children.first().get(), true, false);
		}
		event->accept();
		return;
	case Qt::Key_Left:
		if( cur->parent )
			selectNode(cur->parent, true, false);
		event->accept();
		return;
	case Qt::Key_Up:
	case Qt::Key_Down: {
		const bool down = (event->key() == Qt::Key_Down);
		Node *target = nullptr;
		//	まず同じ親内の前後兄弟へ移動
		if( cur->parent ) {
			const auto &sibs = cur->parent->children;
			for( int i = 0; i < sibs.size(); ++i ) {
				if( sibs[i].get() == cur ) {
					const int nextIdx = down ? (i + 1) : (i - 1);
					if( nextIdx >= 0 && nextIdx < sibs.size() )
						target = sibs[nextIdx].get();
					break;
				}
			}
		}
		//	兄弟端に到達した場合は、同じ深さの可視ノードから上下直近を探す
		if( !target ) {
			QVector<Node *> vis;
			collectVisibleNodes(*m_root, vis);
			const qreal curY = cur->rect.center().y();
			qreal bestDist = 1e18;
			for( Node *cand : vis ) {
				if( cand == cur || cand->depth != cur->depth )
					continue;
				const qreal cy = cand->rect.center().y();
				const qreal diff = down ? (cy - curY) : (curY - cy);
				if( diff > 0.5 && diff < bestDist ) {
					bestDist = diff;
					target = cand;
				}
			}
		}
		if( target ) {
			if( (event->modifiers() & Qt::ShiftModifier) != 0 ) {
				Node *anchor = m_selectionAnchorKey.isEmpty()
					? nullptr
					: findNodeByKey(*m_root, m_selectionAnchorKey, true);
				if( !anchor ) {
					anchor = cur;
					m_selectionAnchorKey = anchor->collapseKey;
				}
				updateRangeSelection(anchor, target);
				selectNode(target, true, false, true);
			} else {
				selectNode(target, true, false, false);
			}
		}
		event->accept();
		return;
	}
	case Qt::Key_Home:
		if( (event->modifiers() & Qt::ControlModifier) != 0 ) {
			selectNode(m_root.get(), true, false);
		} else if( cur->parent && !cur->parent->children.isEmpty() ) {
			Node *target = cur->parent->children.first().get();
			if( (event->modifiers() & Qt::ShiftModifier) != 0 ) {
				Node *anchor = m_selectionAnchorKey.isEmpty()
					? nullptr
					: findNodeByKey(*m_root, m_selectionAnchorKey, true);
				if( !anchor ) {
					anchor = cur;
					m_selectionAnchorKey = anchor->collapseKey;
				}
				updateRangeSelection(anchor, target);
				selectNode(target, true, false, true);
			} else {
				selectNode(target, true, false);
			}
		}
		event->accept();
		return;
	case Qt::Key_End:
		if( (event->modifiers() & Qt::ControlModifier) != 0 ) {
			Node *target = cur;
			while( !target->collapsed && !target->children.isEmpty() )
				target = target->children.last().get();
			if( target == cur ) {
				target = m_root.get();
				while( !target->collapsed && !target->children.isEmpty() )
					target = target->children.last().get();
			}
			selectNode(target, true, false);
		} else if( cur->parent && !cur->parent->children.isEmpty() ) {
			Node *target = cur->parent->children.last().get();
			if( (event->modifiers() & Qt::ShiftModifier) != 0 ) {
				Node *anchor = m_selectionAnchorKey.isEmpty()
					? nullptr
					: findNodeByKey(*m_root, m_selectionAnchorKey, true);
				if( !anchor ) {
					anchor = cur;
					m_selectionAnchorKey = anchor->collapseKey;
				}
				updateRangeSelection(anchor, target);
				selectNode(target, true, false, true);
			} else {
				selectNode(target, true, false);
			}
		}
		event->accept();
		return;
	case Qt::Key_Delete:
		if( m_onLinesDeleted ) {
			QVector<Node *> targets;
			QSet<QString> delKeys;
			if( m_selectedKeys.size() > 1 ) {
				QVector<Node *> vis;
				collectVisibleNodes(*m_root, vis);
				for( Node *cand : vis ) {
					if( m_selectedKeys.contains(cand->collapseKey) && !(cand == m_root.get() && cand->srcLine < 0) ) {
						targets.append(cand);
						delKeys.insert(cand->collapseKey);
					}
				}
			} else if( !(cur == m_root.get() && cur->srcLine < 0) ) {
				targets.append(cur);
				delKeys.insert(cur->collapseKey);
			}

			QVector<QPair<int, int>> ranges;
			for( Node *t : targets ) {
				int sMin = -1;
				int sMax = -1;
				collectLineRange(*t, sMin, sMax);
				if( sMin >= 0 && sMax >= sMin )
					ranges.append({ sMin, sMax });
			}
			if( !ranges.isEmpty() ) {
				std::sort(ranges.begin(), ranges.end(),
					[](const QPair<int, int> &a, const QPair<int, int> &b) {
						return (a.first != b.first) ? (a.first < b.first) : (a.second < b.second);
					});
				QVector<QPair<int, int>> merged;
				for( const auto &r : ranges ) {
					if( merged.isEmpty() || r.first > merged.back().second + 1 )
						merged.append(r);
					else
						merged.back().second = qMax(merged.back().second, r.second);
				}

				QString nextKey;
				if( cur->parent ) {
					const auto &sibs = cur->parent->children;
					int curIdx = -1;
					for( int i = 0; i < sibs.size(); ++i ) {
						if( sibs[i].get() == cur ) {
							curIdx = i;
							break;
						}
					}
					if( curIdx >= 0 ) {
						for( int i = curIdx + 1; i < sibs.size(); ++i ) {
							if( !delKeys.contains(sibs[i]->collapseKey) ) {
								nextKey = sibs[i]->collapseKey;
								break;
							}
						}
						if( nextKey.isEmpty() ) {
							for( int i = curIdx - 1; i >= 0; --i ) {
								if( !delKeys.contains(sibs[i]->collapseKey) ) {
									nextKey = sibs[i]->collapseKey;
									break;
								}
							}
						}
						if( nextKey.isEmpty() )
							nextKey = cur->parent->collapseKey;
					}
				}
				const int firstMinLine = merged.first().first;
				m_onLinesDeleted(merged);
				if( m_root ) {
					Node *nextNode = !nextKey.isEmpty() ? findNodeByKey(*m_root, nextKey, true) : nullptr;
					if( !nextNode )
						nextNode = findNearestNodeByLine(*m_root, firstMinLine);
					if( !nextNode )
						nextNode = m_root.get();
					selectNode(nextNode, false, false);
				}
			}
		}
		event->accept();
		return;
	case Qt::Key_F2:
		startInlineEdit(cur);
		event->accept();
		return;
	case Qt::Key_Space:
		if( m_selectedKeys.size() > 1 ) {
			QVector<Node *> vis;
			collectVisibleNodes(*m_root, vis);
			QVector<Node *> targets;
			bool anyExpanded = false;
			for( Node *cand : vis ) {
				if( m_selectedKeys.contains(cand->collapseKey) && !cand->children.isEmpty() ) {
					targets.append(cand);
					if( !cand->collapsed )
						anyExpanded = true;
				}
			}
			if( !targets.isEmpty() ) {
				const bool hadAnchor = !cur->rect.isEmpty();
				const QPointF oldAnchor(cur->rect.left(), cur->rect.center().y());
				const bool nextCollapsed = anyExpanded;
				for( Node *t : targets )
					setNodeCollapsedState(t, nextCollapsed);
				rebuildLayout();
				if( hadAnchor && !cur->rect.isEmpty() ) {
					const QPointF newAnchor(cur->rect.left(), cur->rect.center().y());
					m_pan -= (newAnchor - oldAnchor) * m_zoom;
				}
				ensureNodeVisible(*cur);
				update();
			}
		} else if( !cur->children.isEmpty() ) {
			toggleNode(cur);
			ensureNodeVisible(*cur);
			update();
		}
		event->accept();
		return;
	case Qt::Key_Return:
	case Qt::Key_Enter:
		if( (event->modifiers() & Qt::ShiftModifier) != 0 ) {
			insertSiblingNode(cur, false);
		} else if( (event->modifiers() & Qt::ControlModifier) != 0 ) {
			insertSiblingNode(cur, true);
		} else {
			selectNode(cur, true, true);
		}
		event->accept();
		return;
	default:
		break;
	}
	QWidget::keyPressEvent(event);
}

void MindMapView::focusInEvent(QFocusEvent *event)
{
	QWidget::focusInEvent(event);
	if( m_root && (m_currentKey.isEmpty() || !findNodeByKey(*m_root, m_currentKey, true)) ) {
		if( Node *byLine = (m_activeLine >= 0) ? findNearestNodeByLine(*m_root, m_activeLine) : nullptr )
			m_currentKey = byLine->collapseKey;
		else
			m_currentKey = m_root->collapseKey;
	}
	update();
}

void MindMapView::focusOutEvent(QFocusEvent *event)
{
	m_pendingG = false;
	m_pendingZ = false;
	QWidget::focusOutEvent(event);
	update();
}

void MindMapView::zoomStep(int dir)
{
	if( m_inlineEdit && m_inlineEdit->isVisible() )
		finishInlineEdit(true);
	const qreal newZoom = (dir == 0)
		? 1.0
		: qBound(0.10, m_zoom * ((dir > 0) ? 1.12 : (1.0 / 1.12)), 3.0);
	const QPointF center(width() * 0.5, height() * 0.5);
	const QPointF sceneBefore = (center - m_pan) / m_zoom;
	m_zoom = newZoom;
	m_pan = center - sceneBefore * m_zoom;
	update();
	if( m_onStatusMessage )
		m_onStatusMessage(QStringLiteral("MindMap Zoom: %1%").arg(zoomPercent()));
}

void MindMapView::wheelEvent(QWheelEvent *event)
{
	if( m_inlineEdit && m_inlineEdit->isVisible() )
		finishInlineEdit(true);
	const QPoint numDeg = event->angleDelta();
	if( (event->modifiers() & Qt::ControlModifier) != 0 ) {
		const int dy = numDeg.y();
		if( dy != 0 ) {
			const qreal factor = (dy > 0) ? 1.12 : (1.0 / 1.12);
			const qreal newZoom = qBound(0.10, m_zoom * factor, 3.0);
			const QPointF cursorPos = event->position();
			const QPointF sceneBefore = (cursorPos - m_pan) / m_zoom;
			m_zoom = newZoom;
			m_pan = cursorPos - sceneBefore * m_zoom;
			update();
			if( m_onStatusMessage )
				m_onStatusMessage(QStringLiteral("MindMap Zoom: %1%").arg(qRound(m_zoom * 100.0)));
		}
		event->accept();
		return;
	}
	if( (event->modifiers() & Qt::ShiftModifier) != 0 ) {
		m_pan.rx() += numDeg.y() * 0.5;
	} else {
		m_pan.rx() += numDeg.x() * 0.5;
		m_pan.ry() += numDeg.y() * 0.5;
	}
	update();
	event->accept();
}

void MindMapView::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	if( !m_panInitialized && m_root && width() > 0 && height() > 0 ) {
		resetView();
		m_panInitialized = true;
	}
}

void MindMapView::resizeEvent(QResizeEvent *event)
{
	QWidget::resizeEvent(event);
	if( !m_panInitialized && m_root && width() > 0 && height() > 0 ) {
		resetView();
		m_panInitialized = true;
	}
	if( m_inlineEdit && m_inlineEdit->isVisible() && m_root ) {
		Node *editNode = m_editingVirtualRoot
			? m_root.get()
			: ((m_editingSrcLine >= 0) ? findNodeByLine(*m_root, m_editingSrcLine) : nullptr);
		if( editNode )
			updateInlineEditGeometry(*editNode);
	}
}

QString MindMapView::cheatSheet(bool isJapanese)
{
	if( isJapanese ) {
		return QStringLiteral(R"(viMarkdown — MindMap チートシート

表示・ペイン切替
  Ctrl+F12            MindMap モード ON / OFF
  Ctrl+\              ペイン切替（エディタ ↔ MindMap）

通常コマンド
  ← / →               親ノードへ移動 / 最初の子ノードへ移動（折り畳み時は展開）
  ↑ / ↓               前後の兄弟ノードへ移動（端では同階層の直近ノードへ）
  Shift+↑ / Shift+↓   複数ノードの範囲選択
  Home / End          兄弟の先頭 / 末尾ノードへ移動
  Shift+Home / End    カレントから兄弟の先頭 / 末尾までを範囲選択
  Ctrl+Home / End     ルートノード / 最深末尾ノードへ移動
  Space               折り畳み・展開を切替（複数選択時は一括切替）
  F2                  選択ノードのインライン編集を開始
  Enter               対応するエディタ行へジャンプしてフォーカス
  Ctrl+Enter          選択ノードの直後に兄弟ノードを挿入して編集
  Shift+Enter         選択ノードの直前に兄弟ノードを挿入して編集
  Delete              選択ノード（複数選択時は全選択ノード）の配下を削除
  Ctrl+Z              Undo（元に戻す）
  Ctrl+Y / Ctrl+Shift+Z  Redo（やり直し）

vi コマンド風（vi keybind ON 時）
  h / l               親ノードへ移動 / 最初の子ノードへ移動（折り畳み時は展開）
  j / k               次 / 前の兄弟ノードへ移動
  0 / ^ / $           兄弟の先頭 / 先頭 / 末尾ノードへ移動
  gg / G              ルートノード / 最深末尾ノードへ移動
  i / I               選択ノードの先頭からテキスト挿入（インライン編集）
  a / A               選択ノードの末尾からテキスト挿入（インライン編集）
  o / O               選択ノードの直後 / 直前に兄弟ノードを挿入して編集
  z1〜z6 / z0         指定 # レベル以下の見出しを折り畳み / 全折り畳み解除
  zM / zR             全折り畳み / 全折り畳み解除
  u / U               Undo / Redo
  ※ Space / F2 / Enter / Delete / 矢印キー / Shift+↑↓ も併用可能

インライン編集中
  通常モード          Enter: 確定 / Shift+Enter: 改行 / Esc: キャンセル / Ctrl+Enter: 確定
  vi モード           Enter: 改行 / Esc または Ctrl+Enter: 確定

マウス操作
  クリック            ノード選択（エディタ行と連動）
  ダブルクリック      対応するエディタ行へジャンプしてフォーカス
  ＋ / − ボタン       折り畳み・展開（画像ノードはプレビュー表示切替）
  ドラッグ            キャンバスのパン移動
  Ctrl+ホイール       ズームイン / ズームアウト
  ホイール / Shift+ホイール  上下 / 左右スクロール
  余白ダブルクリック  表示位置・ズームをリセット
)");
	}
	return QStringLiteral(R"(viMarkdown — MindMap Cheat Sheet

VIEW / PANE
  Ctrl+F12            Toggle MindMap mode
  Ctrl+\              Switch pane (Editor <-> MindMap)

STANDARD COMMANDS
  Left / Right        Move to parent / first child (auto-expands if folded)
  Up / Down           Move to prev / next sibling (or nearest at same depth)
  Shift+Up / Down     Range-select multiple nodes
  Home / End          Move to first / last sibling
  Shift+Home / End    Range-select from current to first / last sibling
  Ctrl+Home / End     Move to root / deepest last node
  Space               Toggle fold/unfold (batch toggle when multi-selected)
  F2                  Start inline edit on current node
  Enter               Jump to corresponding editor line and focus editor
  Ctrl+Enter          Insert sibling node after current and edit
  Shift+Enter         Insert sibling node before current and edit
  Delete              Delete selected node(s) and their subtrees
  Ctrl+Z              Undo
  Ctrl+Y / Ctrl+Shift+Z  Redo

VI-STYLE COMMANDS (when vi keybind is ON)
  h / l               Move to parent / first child (auto-expands if folded)
  j / k               Move to next / prev sibling
  0 / ^ / $           Move to first / first / last sibling
  gg / G              Move to root / deepest last node
  i / I               Insert text at start of current node (inline edit)
  a / A               Append text at end of current node (inline edit)
  o / O               Insert sibling node after / before current and edit
  z1-z6 / z0          Fold #..###### headings and below / unfold all
  zM / zR             Fold all / unfold all
  u / U               Undo / Redo
  (Space, F2, Enter, Delete, Arrow keys, Shift+Up/Down also work)

INLINE EDITING
  Normal mode         Enter: Commit / Shift+Enter: Newline / Esc: Cancel / Ctrl+Enter: Commit
  vi mode             Enter: Newline / Esc or Ctrl+Enter: Commit

MOUSE
  Click               Select node (syncs editor line)
  Double-click node   Jump to corresponding editor line and focus editor
  + / - button        Toggle fold/unfold (image node toggles image preview)
  Drag                Pan canvas
  Ctrl+Wheel          Zoom in / out
  Wheel / Shift+Wheel Scroll vertically / horizontally
  Double-click blank  Reset pan & zoom
)");
}
