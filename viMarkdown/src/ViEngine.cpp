#include "ViEngine.h"
#include "TextEdit.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QKeyEvent>
#include <QMimeData>
#include <QPointer>
#include <QRegularExpression>
#include <QScrollBar>
#include <algorithm>
#include <climits>

namespace {
constexpr uchar kUndoFlagLinewise = UndoAction::FLAG_LINEWISE;

enum ViCharClass {
	VCC_NEWLINE = 0,
	VCC_SPACE,
	VCC_ALNUM,
	VCC_HIRAGANA,
	VCC_KATAKANA,
	VCC_KANJI,
	VCC_SYMBOL,
};

ViCharClass viCharClass(QChar ch)
{
	const ushort u = ch.unicode();
	if( u == '\n' || u == '\r' ) return VCC_NEWLINE;
	if( u == ' ' || u == '\t' || u == 0x3000 ) return VCC_SPACE;
	if( u < 0x80 ) {
		if( ch.isLetterOrNumber() || u == '_' ) return VCC_ALNUM;
		return VCC_SYMBOL;
	}
	if( u >= 0x3040 && u <= 0x309F ) return VCC_HIRAGANA;
	if( (u >= 0x30A0 && u <= 0x30FF) || (u >= 0xFF65 && u <= 0xFF9F) ) return VCC_KATAKANA;
	if( (u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF) ) return VCC_KANJI;
	if( ch.isLetterOrNumber() ) return VCC_ALNUM;
	return VCC_SYMBOL;
}

ViCharClass viCharClassAt(const TextDocument &doc, TextDocument::pos_t pos)
{
	const TextDocument::pos_t total = doc.characterCount();
	if( pos < 0 || pos >= total ) return VCC_NEWLINE;
	const QChar ch = doc.characterAt(pos);
	if( ch.unicode() == 0x30FC ) {
		for( TextDocument::pos_t p = pos - 1; p >= 0; --p ) {
			const QChar prev = doc.characterAt(p);
			if( prev.unicode() == 0x30FC ) continue;
			const ViCharClass pc = viCharClass(prev);
			if( pc == VCC_HIRAGANA || pc == VCC_KATAKANA )
				return pc;
			break;
		}
		for( TextDocument::pos_t p = pos + 1; p < total; ++p ) {
			const QChar nxt = doc.characterAt(p);
			if( nxt.unicode() == 0x30FC ) continue;
			const ViCharClass nc = viCharClass(nxt);
			if( nc == VCC_HIRAGANA || nc == VCC_KATAKANA )
				return nc;
			break;
		}
		return VCC_KATAKANA;
	}
	return viCharClass(ch);
}

bool isSpaceOrNl(QChar ch)
{
	const ushort u = ch.unicode();
	return u == ' ' || u == '\t' || u == '\n' || u == '\r' || u == 0x3000;
}

TextDocument::pos_t firstNonBlankPos(const TextDocument &doc, int line)
{
	const ViewLineMgr &mgr = doc.lineMgr();
	TextDocument::pos_t pos = mgr.lineStartPos(line);
	const TextDocument::pos_t end = mgr.lineEndPos(line);
	while( pos < end && (doc.characterAt(pos) == QChar(' ') || doc.characterAt(pos) == QChar('\t')) )
		++pos;
	return pos;
}

TextDocument::pos_t stepCharForward(const TextDocument &doc, TextDocument::pos_t pos, TextDocument::pos_t limit)
{
	if( pos >= limit ) return limit;
	if( pos + 1 < limit && doc.characterAt(pos).isHighSurrogate() && doc.characterAt(pos + 1).isLowSurrogate() )
		return pos + 2;
	return pos + 1;
}

TextDocument::pos_t stepCharBackward(const TextDocument &doc, TextDocument::pos_t pos, TextDocument::pos_t lineStart)
{
	if( pos <= lineStart ) return lineStart;
	--pos;
	if( pos > lineStart && doc.characterAt(pos).isLowSurrogate() && doc.characterAt(pos - 1).isHighSurrogate() )
		--pos;
	return pos;
}

TextDocument::pos_t nextWordStart(const TextDocument &doc, TextDocument::pos_t pos, bool bigWord)
{
	const TextDocument::pos_t total = doc.characterCount();
	if( pos >= total ) return total;
	if( doc.characterAt(pos) == QChar('\n') ) {
		++pos;
		if( pos < total && doc.characterAt(pos) == QChar('\n') )
			return pos;
	} else if( bigWord ) {
		while( pos < total && !isSpaceOrNl(doc.characterAt(pos)) ) ++pos;
	} else {
		const ViCharClass cls = viCharClassAt(doc, pos);
		if( cls != VCC_SPACE && cls != VCC_NEWLINE ) {
			while( pos < total && viCharClassAt(doc, pos) == cls ) ++pos;
		}
	}
	while( pos < total ) {
		const QChar ch = doc.characterAt(pos);
		if( ch == QChar('\n') ) {
			++pos;
			if( pos < total && doc.characterAt(pos) == QChar('\n') )
				return pos;
		} else if( ch == QChar(' ') || ch == QChar('\t') || ch == QChar(0x3000) ) {
			++pos;
		} else {
			break;
		}
	}
	return pos;
}

TextDocument::pos_t prevWordStart(const TextDocument &doc, TextDocument::pos_t pos, bool bigWord)
{
	if( pos <= 0 ) return 0;
	--pos;
	while( pos > 0 ) {
		const QChar ch = doc.characterAt(pos);
		if( ch == QChar('\n') ) {
			if( doc.characterAt(pos - 1) == QChar('\n') )
				return pos;
			--pos;
		} else if( ch == QChar(' ') || ch == QChar('\t') || ch == QChar(0x3000) ) {
			--pos;
		} else {
			break;
		}
	}
	if( pos == 0 && doc.characterAt(0) == QChar('\n') )
		return 0;
	if( bigWord ) {
		while( pos > 0 && !isSpaceOrNl(doc.characterAt(pos - 1)) ) --pos;
		return pos;
	}
	const ViCharClass cls = viCharClassAt(doc, pos);
	while( pos > 0 && viCharClassAt(doc, pos - 1) == cls )
		--pos;
	return pos;
}

TextDocument::pos_t nextWordEnd(const TextDocument &doc, TextDocument::pos_t pos, bool bigWord)
{
	const TextDocument::pos_t total = doc.characterCount();
	if( total <= 0 ) return 0;
	const TextDocument::pos_t maxPos = total - 1;
	if( pos >= maxPos ) return maxPos;
	++pos;
	if( bigWord ) {
		while( pos < maxPos && isSpaceOrNl(doc.characterAt(pos)) ) ++pos;
		while( pos < maxPos && !isSpaceOrNl(doc.characterAt(pos + 1)) ) ++pos;
		return pos;
	}
	while( pos < maxPos ) {
		const ViCharClass c = viCharClassAt(doc, pos);
		if( c != VCC_SPACE && c != VCC_NEWLINE ) break;
		++pos;
	}
	const ViCharClass cls = viCharClassAt(doc, pos);
	while( pos < maxPos && viCharClassAt(doc, pos + 1) == cls )
		++pos;
	return pos;
}

TextDocument::pos_t nextSubwordEnd(const TextDocument &doc, TextDocument::pos_t pos, TextDocument::pos_t lineEnd, bool includeTrailingUnderscore)
{
	if( pos >= lineEnd ) return lineEnd;
	auto isUpper = [](QChar c) { return c >= QChar('A') && c <= QChar('Z'); };
	auto isLower = [](QChar c) { return c >= QChar('a') && c <= QChar('z'); };
	auto isDigit = [](QChar c) { return c >= QChar('0') && c <= QChar('9'); };
	TextDocument::pos_t p = pos;
	const QChar ch = doc.characterAt(p);
	if( ch == QChar('_') ) {
		while( p < lineEnd && doc.characterAt(p) == QChar('_') ) ++p;
		return p;
	}
	if( isUpper(ch) ) {
		++p;
		if( p < lineEnd && isUpper(doc.characterAt(p)) ) {
			while( p < lineEnd && isUpper(doc.characterAt(p)) ) ++p;
			if( p < lineEnd && isLower(doc.characterAt(p)) )
				--p;	//	HTMLParser → HTML | Parser
		} else {
			while( p < lineEnd && (isLower(doc.characterAt(p)) || isDigit(doc.characterAt(p))) ) ++p;
		}
	} else if( isLower(ch) ) {
		while( p < lineEnd && (isLower(doc.characterAt(p)) || isDigit(doc.characterAt(p))) ) ++p;
	} else if( isDigit(ch) ) {
		while( p < lineEnd && isDigit(doc.characterAt(p)) ) ++p;
	} else {
		const ViCharClass cls = viCharClassAt(doc, p);
		while( p < lineEnd && viCharClassAt(doc, p) == cls ) ++p;
		return p;
	}
	if( includeTrailingUnderscore ) {
		while( p < lineEnd && doc.characterAt(p) == QChar('_') ) ++p;
	}
	return p;
}

TextDocument::pos_t findMatchingBracket(const TextDocument &doc, TextDocument::pos_t pos)
{
	const TextDocument::pos_t total = doc.characterCount();
	if( total <= 0 ) return pos;
	const ViewLineMgr &mgr = doc.lineMgr();
	const int ln = mgr.lineAtPos(pos);
	const TextDocument::pos_t lineEnd = mgr.lineEndPos(ln);

	auto matchOf = [](QChar c, QChar &other, int &dir) -> bool {
		switch( c.unicode() ) {
		case '(': other = QChar(')'); dir = 1; return true;
		case ')': other = QChar('('); dir = -1; return true;
		case '[': other = QChar(']'); dir = 1; return true;
		case ']': other = QChar('['); dir = -1; return true;
		case '{': other = QChar('}'); dir = 1; return true;
		case '}': other = QChar('{'); dir = -1; return true;
		case '<': other = QChar('>'); dir = 1; return true;
		case '>': other = QChar('<'); dir = -1; return true;
		//	全角括弧類
		case 0xFF08: other = QChar(0xFF09); dir = 1; return true;	//	（）
		case 0xFF09: other = QChar(0xFF08); dir = -1; return true;
		case 0x300C: other = QChar(0x300D); dir = 1; return true;	//	「」
		case 0x300D: other = QChar(0x300C); dir = -1; return true;
		case 0x300E: other = QChar(0x300F); dir = 1; return true;	//	『』
		case 0x300F: other = QChar(0x300E); dir = -1; return true;
		case 0x3010: other = QChar(0x3011); dir = 1; return true;	//	【】
		case 0x3011: other = QChar(0x3010); dir = -1; return true;
		case 0x3014: other = QChar(0x3015); dir = 1; return true;	//	〔〕
		case 0x3015: other = QChar(0x3014); dir = -1; return true;
		case 0xFF3B: other = QChar(0xFF3D); dir = 1; return true;	//	［］
		case 0xFF3D: other = QChar(0xFF3B); dir = -1; return true;
		case 0xFF5B: other = QChar(0xFF5D); dir = 1; return true;	//	｛｝
		case 0xFF5D: other = QChar(0xFF5B); dir = -1; return true;
		case 0xFF1C: other = QChar(0xFF1E); dir = 1; return true;	//	＜＞
		case 0xFF1E: other = QChar(0xFF1C); dir = -1; return true;
		case 0x3008: other = QChar(0x3009); dir = 1; return true;	//	〈〉
		case 0x3009: other = QChar(0x3008); dir = -1; return true;
		case 0x300A: other = QChar(0x300B); dir = 1; return true;	//	《》
		case 0x300B: other = QChar(0x300A); dir = -1; return true;
		case 0x3016: other = QChar(0x3017); dir = 1; return true;	//	〖〗
		case 0x3017: other = QChar(0x3016); dir = -1; return true;
		case 0x3018: other = QChar(0x3019); dir = 1; return true;	//	〘〙
		case 0x3019: other = QChar(0x3018); dir = -1; return true;
		case 0x301A: other = QChar(0x301B); dir = 1; return true;	//	〚〛
		case 0x301B: other = QChar(0x301A); dir = -1; return true;
		case 0x201C: other = QChar(0x201D); dir = 1; return true;	//	“”
		case 0x201D: other = QChar(0x201C); dir = -1; return true;
		case 0x2018: other = QChar(0x2019); dir = 1; return true;	//	‘’
		case 0x2019: other = QChar(0x2018); dir = -1; return true;
		default: return false;
		}
	};

	QChar openCh, closeCh;
	int dir = 0;
	TextDocument::pos_t p = pos;
	while( p < lineEnd ) {
		if( matchOf(doc.characterAt(p), closeCh, dir) ) {
			openCh = doc.characterAt(p);
			break;
		}
		++p;
	}
	if( dir == 0 ) return pos;

	int depth = 0;
	for( TextDocument::pos_t i = p; i >= 0 && i < total; i += dir ) {
		const QChar ch = doc.characterAt(i);
		if( ch == openCh ) ++depth;
		else if( ch == closeCh && --depth == 0 ) return i;
	}
	return pos;
}

bool findCharMatches(QChar docCh, QChar target)
{
	if( docCh == target )
		return true;
	const ushort t = target.unicode();
	const ushort d = docCh.unicode();
	if( t == ' ' )
		return d == 0x3000;	//	全角スペース
	if( t >= 0x21 && t <= 0x7E ) {
		if( d == static_cast<ushort>(t + 0xFEE0) )
			return true;	//	全角 ASCII（！〜～：英数字・括弧・記号全般）
		switch( t ) {
		case ',': return d == 0x3001;	//	、
		case '.': return d == 0x3002;	//	。
		case '[': return d == 0x300C || d == 0x300E || d == 0x3010 || d == 0x3014;	//	「『【〔
		case ']': return d == 0x300D || d == 0x300F || d == 0x3011 || d == 0x3015;	//	」』】〕
		case '<': return d == 0x3008 || d == 0x300A;	//	〈《
		case '>': return d == 0x3009 || d == 0x300B;	//	〉》
		case '"': return d == 0x201C || d == 0x201D;	//	“”
		case '\'': return d == 0x2018 || d == 0x2019;	//	‘’
		case '-': return d == 0x30FC || d == 0x2015 || d == 0x2010;	//	ー―‐
		case '~': return d == 0x301C;	//	〜
		case '\\': return d == 0xFFE5;	//	￥
		default: break;
		}
	}
	return false;
}

QString lineTextWithoutNl(const TextDocument &doc, int ln)
{
	QString s = doc.findBlockByNumber(ln).text();
	if( s.endsWith(QChar('\n')) ) s.chop(1);
	if( s.endsWith(QChar('\r')) ) s.chop(1);
	return s;
}

QString extractFilePathAtCursor(const TextDocument &doc, TextDocument::pos_t pos)
{
	const ViewLineMgr &mgr = doc.lineMgr();
	const int ln = mgr.lineAtPos(pos);
	const QString line = lineTextWithoutNl(doc, ln);
	if( line.isEmpty() ) return QString();
	const qsizetype col = qBound(static_cast<qsizetype>(0),
		static_cast<qsizetype>(pos - mgr.lineStartPos(ln)), line.size() - 1);

	//	1) Markdown リンク・画像 [text](path) / ![alt](path) 上なら (...) 内を抽出
	static const QRegularExpression reMdLink(QStringLiteral(R"(!?\[[^\]]*\]\(([^)]+)\))"));
	auto it = reMdLink.globalMatch(line);
	while( it.hasNext() ) {
		const QRegularExpressionMatch m = it.next();
		if( col >= m.capturedStart() && col < m.capturedEnd() ) {
			QString target = m.captured(1).trimmed();
			if( target.startsWith(QChar('<')) ) {
				const qsizetype gt = target.indexOf(QChar('>'));
				if( gt > 1 ) target = target.mid(1, gt - 1);
			} else {
				//	"title" 等の後続タイトルを除去（空白手前まで）
				const qsizetype sp = target.indexOf(QRegularExpression(QStringLiteral(R"(\s+["'])")));
				if( sp > 0 ) target = target.left(sp).trimmed();
			}
			const qsizetype hash = target.indexOf(QChar('#'));
			if( hash >= 0 ) target = target.left(hash);
			if( !target.isEmpty() ) return target;
		}
	}

	//	2) 通常のファイルパストークンを抽出
	auto isPathChar = [](QChar c) -> bool {
		if( c.isSpace() ) return false;
		switch( c.unicode() ) {
		case '"': case '\'': case '`':
		case '(': case ')': case '[': case ']': case '{': case '}':
		case '<': case '>': case ',': case ';': case '|':
			return false;
		default:
			return true;
		}
	};
	if( !isPathChar(line[col]) ) return QString();
	qsizetype s = col, e = col + 1;
	while( s > 0 && isPathChar(line[s - 1]) ) --s;
	while( e < line.size() && isPathChar(line[e]) ) ++e;
	QString tok = line.mid(s, e - s);
	//	末尾の句読点（. や :）が単なる文末記号なら削る
	while( tok.endsWith(QChar('.')) || tok.endsWith(QChar(':')) )
		tok.chop(1);
	return tok;
}

bool computeTextObject(
	const TextDocument &doc, TextDocument::pos_t pos, bool inner, QChar objCh, int count,
	TextDocument::pos_t &outStart, TextDocument::pos_t &outEnd, bool &outLinewise)
{
	const TextDocument::pos_t total = doc.characterCount();
	if( total <= 0 ) return false;
	const ViewLineMgr &mgr = doc.lineMgr();
	if( pos >= total ) pos = total - 1;
	outLinewise = false;

	//	1) 単語: iw / aw / iW / aW
	if( objCh == QChar('w') || objCh == QChar('W') ) {
		const bool big = (objCh == QChar('W'));
		const int curLn = mgr.lineAtPos(pos);
		const TextDocument::pos_t lineStart = mgr.lineStartPos(curLn);
		const TextDocument::pos_t lineEnd = mgr.lineEndPos(curLn);
		if( lineEnd <= lineStart ) return false;
		TextDocument::pos_t p = qMin(pos, lineEnd - 1);
		auto isHSp = [](QChar c) {
			return c == QChar(' ') || c == QChar('\t') || c == QChar(0x3000);
		};
		auto sameGroup = [&](TextDocument::pos_t pa, TextDocument::pos_t pb) -> bool {
			if( big ) return isHSp(doc.characterAt(pa)) == isHSp(doc.characterAt(pb));
			return viCharClassAt(doc, pa) == viCharClassAt(doc, pb);
		};
		TextDocument::pos_t s = p, e = p + 1;
		const QChar baseCh = doc.characterAt(p);
		while( s > lineStart && sameGroup(s - 1, p) ) --s;
		while( e < lineEnd && sameGroup(e, p) ) ++e;
		if( !inner ) {
			if( !isHSp(baseCh) ) {
				if( e < lineEnd && isHSp(doc.characterAt(e)) ) {
					while( e < lineEnd && isHSp(doc.characterAt(e)) ) ++e;
				} else if( s > lineStart && isHSp(doc.characterAt(s - 1)) ) {
					while( s > lineStart && isHSp(doc.characterAt(s - 1)) ) --s;
				}
			} else if( e < lineEnd ) {
				const TextDocument::pos_t nextPos = e;
				while( e < lineEnd && sameGroup(e, nextPos) ) ++e;
			}
		}
		for( int k = 1; k < count && e < lineEnd; ++k ) {
			const TextDocument::pos_t p0 = e;
			const QChar ch0 = doc.characterAt(p0);
			while( e < lineEnd && sameGroup(e, p0) ) ++e;
			if( !inner && !isHSp(ch0) ) {
				while( e < lineEnd && isHSp(doc.characterAt(e)) ) ++e;
			}
		}
		outStart = s;
		outEnd = e;
		return outEnd > outStart;
	}

	//	2) 段落: ip / ap
	if( objCh == QChar('p') ) {
		int effLines = mgr.lineCount();
		if( effLines > 1 && mgr.lineLength(effLines - 1) == 0 )
			--effLines;
		if( effLines <= 0 ) return false;
		const int curLn = qBound(0, mgr.lineAtPos(pos), effLines - 1);
		int l1 = curLn, l2 = curLn;
		if( !mgr.isBlankLine(curLn) ) {
			while( l1 > 0 && !mgr.isBlankLine(l1 - 1) ) --l1;
			while( l2 + 1 < effLines && !mgr.isBlankLine(l2 + 1) ) ++l2;
			if( !inner ) {
				if( l2 + 1 < effLines && mgr.isBlankLine(l2 + 1) ) {
					while( l2 + 1 < effLines && mgr.isBlankLine(l2 + 1) ) ++l2;
				} else if( l1 > 0 && mgr.isBlankLine(l1 - 1) ) {
					while( l1 > 0 && mgr.isBlankLine(l1 - 1) ) --l1;
				}
			}
			for( int k = 1; k < count && l2 + 1 < effLines; ++k ) {
				if( inner ) {
					const bool nextBlank = mgr.isBlankLine(l2 + 1);
					while( l2 + 1 < effLines && mgr.isBlankLine(l2 + 1) == nextBlank ) ++l2;
				} else {
					while( l2 + 1 < effLines && !mgr.isBlankLine(l2 + 1) ) ++l2;
					while( l2 + 1 < effLines && mgr.isBlankLine(l2 + 1) ) ++l2;
				}
			}
		} else {
			while( l1 > 0 && mgr.isBlankLine(l1 - 1) ) --l1;
			while( l2 + 1 < effLines && mgr.isBlankLine(l2 + 1) ) ++l2;
			if( !inner ) {
				while( l2 + 1 < effLines && !mgr.isBlankLine(l2 + 1) ) ++l2;
			}
			for( int k = 1; k < count && l2 + 1 < effLines; ++k ) {
				if( inner ) {
					const bool nextBlank = mgr.isBlankLine(l2 + 1);
					while( l2 + 1 < effLines && mgr.isBlankLine(l2 + 1) == nextBlank ) ++l2;
				} else {
					while( l2 + 1 < effLines && mgr.isBlankLine(l2 + 1) ) ++l2;
					while( l2 + 1 < effLines && !mgr.isBlankLine(l2 + 1) ) ++l2;
				}
			}
		}
		outStart = mgr.lineStartPos(l1);
		outEnd = mgr.lineStartPos(l2);
		outLinewise = true;
		return true;
	}

	//	3) 引用符: " / ' / `（同一行内、全角クォート “” / ‘’ もフォールバック対応）
	if( objCh == QChar('"') || objCh == QChar('\'') || objCh == QChar('`') ) {
		const int curLn = mgr.lineAtPos(pos);
		const TextDocument::pos_t ls = mgr.lineStartPos(curLn);
		const TextDocument::pos_t le = mgr.lineEndPos(curLn);
		QVector<TextDocument::pos_t> qs;
		for( TextDocument::pos_t i = ls; i < le; ++i ) {
			if( doc.characterAt(i) == objCh ) {
				if( objCh != QChar('`') ) {
					int bs = 0;
					for( TextDocument::pos_t j = i; j > ls && doc.characterAt(j - 1) == QChar('\\'); --j )
						++bs;
					if( (bs % 2) == 1 )
						continue;
				}
				qs.push_back(i);
			}
		}
		TextDocument::pos_t a = -1, b = -1;
		for( qsizetype k = 0; k + 1 < qs.size(); k += 2 ) {
			if( qs[k] <= pos && pos <= qs[k + 1] ) {
				a = qs[k]; b = qs[k + 1];
				break;
			}
		}
		if( a < 0 ) {
			for( qsizetype k = 0; k + 1 < qs.size(); k += 2 ) {
				if( qs[k] > pos ) {
					a = qs[k]; b = qs[k + 1];
					break;
				}
			}
		}
		if( a >= 0 && b > a ) {
			outStart = inner ? (a + 1) : a;
			outEnd = inner ? b : (b + 1);
			return true;
		}
		//	半角が見つからなければ全角クォート（“” / ‘’）にフォールバック
		if( objCh == QChar('"') || objCh == QChar('\'') ) {
			const QChar oq = (objCh == QChar('"')) ? QChar(0x201C) : QChar(0x2018);
			const QChar cq = (objCh == QChar('"')) ? QChar(0x201D) : QChar(0x2019);
			TextDocument::pos_t oa = -1, ob = -1;
			for( TextDocument::pos_t i = pos; i >= ls; --i ) {
				if( doc.characterAt(i) == oq ) { oa = i; break; }
			}
			if( oa >= 0 ) {
				for( TextDocument::pos_t i = oa + 1; i < le; ++i ) {
					if( doc.characterAt(i) == cq ) { ob = i; break; }
				}
			}
			if( oa >= 0 && ob >= pos ) {
				outStart = inner ? (oa + 1) : oa;
				outEnd = inner ? ob : (ob + 1);
				return true;
			}
		}
		return false;
	}

	//	4) 括弧類（半角 () [] {} <> b B ＋ 全角括弧自動対応）
	struct BracketPair { QChar open; QChar close; };
	QVector<BracketPair> pairs;
	switch( objCh.unicode() ) {
	case '(': case ')': case 'b':
		pairs = { {'(', ')'}, {QChar(0xFF08), QChar(0xFF09)} };
		break;
	case '[': case ']':
		pairs = {
			{'[', ']'}, {QChar(0xFF3B), QChar(0xFF3D)},
			{QChar(0x300C), QChar(0x300D)}, {QChar(0x300E), QChar(0x300F)},
			{QChar(0x3010), QChar(0x3011)}, {QChar(0x3014), QChar(0x3015)}
		};
		break;
	case '{': case '}': case 'B':
		pairs = { {'{', '}'}, {QChar(0xFF5B), QChar(0xFF5D)} };
		break;
	case '<': case '>':
		pairs = {
			{'<', '>'}, {QChar(0xFF1C), QChar(0xFF1E)},
			{QChar(0x3008), QChar(0x3009)}, {QChar(0x300A), QChar(0x300B)}
		};
		break;
	case 0xFF08: case 0xFF09: pairs = { {QChar(0xFF08), QChar(0xFF09)} }; break;
	case 0x300C: case 0x300D: pairs = { {QChar(0x300C), QChar(0x300D)} }; break;
	case 0x300E: case 0x300F: pairs = { {QChar(0x300E), QChar(0x300F)} }; break;
	case 0x3010: case 0x3011: pairs = { {QChar(0x3010), QChar(0x3011)} }; break;
	case 0x3014: case 0x3015: pairs = { {QChar(0x3014), QChar(0x3015)} }; break;
	case 0xFF3B: case 0xFF3D: pairs = { {QChar(0xFF3B), QChar(0xFF3D)} }; break;
	case 0xFF5B: case 0xFF5D: pairs = { {QChar(0xFF5B), QChar(0xFF5D)} }; break;
	case 0xFF1C: case 0xFF1E: pairs = { {QChar(0xFF1C), QChar(0xFF1E)} }; break;
	case 0x3008: case 0x3009: pairs = { {QChar(0x3008), QChar(0x3009)} }; break;
	case 0x300A: case 0x300B: pairs = { {QChar(0x300A), QChar(0x300B)} }; break;
	default:
		return false;
	}

	auto findEnclosing = [&](QChar openCh, QChar closeCh, TextDocument::pos_t &oPos, TextDocument::pos_t &cPos) -> bool {
		//	pos を囲む count 番目の開き括弧を後方探索
		int rem = qMax(1, count);
		int depth = 0;
		TextDocument::pos_t scan = pos;
		if( doc.characterAt(pos) == openCh ) {
			if( --rem == 0 ) {
				oPos = pos;
				goto find_close;
			}
			scan = pos - 1;
		} else if( doc.characterAt(pos) == closeCh ) {
			scan = pos - 1;
		}
		oPos = -1;
		for( TextDocument::pos_t i = scan; i >= 0; --i ) {
			const QChar ch = doc.characterAt(i);
			if( ch == closeCh ) {
				++depth;
			} else if( ch == openCh ) {
				if( depth > 0 ) {
					--depth;
				} else if( --rem == 0 ) {
					oPos = i;
					break;
				}
			}
		}
		if( oPos < 0 ) return false;
	find_close:
		int d = 1;
		for( TextDocument::pos_t i = oPos + 1; i < total; ++i ) {
			const QChar ch = doc.characterAt(i);
			if( ch == openCh ) ++d;
			else if( ch == closeCh && --d == 0 ) {
				cPos = i;
				return true;
			}
		}
		return false;
	};

	//	1) pos を囲む最も内側の括弧ペアを探す
	TextDocument::pos_t bestOpen = -1, bestClose = -1;
	for( const BracketPair &bp : pairs ) {
		TextDocument::pos_t o = -1, c = -1;
		if( findEnclosing(bp.open, bp.close, o, c) && o <= pos && pos <= c ) {
			if( bestOpen < 0 || o > bestOpen ) {
				bestOpen = o;
				bestClose = c;
			}
		}
	}
	//	2) 囲まれていなければ現在行の前方にある最初の開き括弧ペアを探す
	if( bestOpen < 0 ) {
		const int curLn = mgr.lineAtPos(pos);
		const TextDocument::pos_t le = mgr.lineEndPos(curLn);
		for( TextDocument::pos_t i = pos + 1; i < le; ++i ) {
			const QChar ch = doc.characterAt(i);
			for( const BracketPair &bp : pairs ) {
				if( ch == bp.open ) {
					int d = 1;
					for( TextDocument::pos_t j = i + 1; j < total; ++j ) {
						const QChar c2 = doc.characterAt(j);
						if( c2 == bp.open ) ++d;
						else if( c2 == bp.close && --d == 0 ) {
							bestOpen = i;
							bestClose = j;
							break;
						}
					}
					if( bestOpen >= 0 ) break;
				}
			}
			if( bestOpen >= 0 ) break;
		}
	}
	if( bestOpen < 0 || bestClose <= bestOpen )
		return false;
	outStart = inner ? (bestOpen + 1) : bestOpen;
	outEnd = inner ? bestClose : (bestClose + 1);
	return true;
}

//	ex 行指定（数字 / '.' / '$' / '/pat/' + [+-]N）を 1-based 行番号へパース
int parseExLineSpec(const QString &text, qsizetype &ix, int curLine, int totalLines, const TextDocument &doc, const QString &lastSearchPat)
{
	int base = -1;
	if( ix >= text.size() || totalLines <= 0 ) return -1;
	if( text[ix] == QChar('.') ) {
		base = curLine;
		++ix;
	} else if( text[ix] == QChar('+') || text[ix] == QChar('-') ) {
		base = curLine;	//	'.' 省略の相対指定（:+2 / :- / :1;+2）
	} else if( text[ix] == QChar('$') ) {
		base = totalLines;
		++ix;
	} else if( text[ix] == QChar('\'') && ix + 1 < text.size() ) {
		const TextDocument::pos_t mp = doc.markPos(text[ix + 1]);
		if( mp < 0 ) return -1;
		base = doc.lineMgr().lineAtPos(mp) + 1;
		ix += 2;
	} else if( text[ix].isDigit() ) {
		qsizetype s = ix;
		while( ix < text.size() && text[ix].isDigit() ) ++ix;
		base = text.mid(s, ix - s).toInt();
	} else if( text[ix] == QChar('/') || text[ix] == QChar('?') ) {
		const QChar delim = text[ix++];
		const bool forward = (delim == QChar('/'));
		qsizetype s = ix;
		while( ix < text.size() && text[ix] != delim ) {
			if( text[ix] == QChar('\\') && ix + 1 < text.size() ) ++ix;
			++ix;
		}
		QString pat = text.mid(s, ix - s);
		if( ix < text.size() && text[ix] == delim ) ++ix;
		if( pat.isEmpty() ) pat = lastSearchPat;
		if( pat.isEmpty() ) return -1;
		const QRegularExpression re(pat);
		if( !re.isValid() ) return -1;
		for( int step = 1; step <= totalLines; ++step ) {
			const int ln = forward
				? ((curLine - 1 + step) % totalLines)
				: (((curLine - 1 - step) % totalLines + totalLines) % totalLines);
			if( re.match(lineTextWithoutNl(doc, ln)).hasMatch() ) {
				base = ln + 1;
				break;
			}
		}
		if( base < 0 ) return -1;
	} else {
		return -1;
	}

	while( ix < text.size() && (text[ix] == QChar('+') || text[ix] == QChar('-')) ) {
		const int sign = (text[ix] == QChar('+')) ? 1 : -1;
		++ix;
		int offset = 1;
		if( ix < text.size() && text[ix].isDigit() ) {
			qsizetype s = ix;
			while( ix < text.size() && text[ix].isDigit() ) ++ix;
			offset = text.mid(s, ix - s).toInt();
		}
		base += sign * offset;
	}
	return qBound(1, base, qMax(1, totalLines));
}

QString expandExReplace(const QString &rep, const QRegularExpressionMatch &m)
{
	QString out;
	out.reserve(rep.size());
	for( qsizetype i = 0; i < rep.size(); ++i ) {
		const QChar c = rep[i];
		if( c == QChar('\\') && i + 1 < rep.size() ) {
			const QChar nxt = rep[i + 1];
			if( nxt == QChar('\\') ) { out.append(QChar('\\')); ++i; }
			else if( nxt == QChar('&') ) { out.append(QChar('&')); ++i; }
			else if( nxt == QChar('n') || nxt == QChar('r') ) { out.append(QChar('\n')); ++i; }
			else if( nxt == QChar('t') ) { out.append(QChar('\t')); ++i; }
			else if( nxt >= QChar('0') && nxt <= QChar('9') ) {
				const int idx = nxt.unicode() - '0';
				if( idx <= m.lastCapturedIndex() )
					out.append(m.captured(idx));
				++i;
			} else {
				out.append(c);
			}
		} else if( c == QChar('&') ) {
			out.append(m.captured(0));
		} else {
			out.append(c);
		}
	}
	return out;
}

bool exCmdMatch(const QString &cmd, const char *shortName, const char *fullName)
{
	if( cmd.isEmpty() ) return false;
	const QString full = QString::fromLatin1(fullName);
	const QString shrt = QString::fromLatin1(shortName);
	return cmd.size() >= shrt.size() && full.startsWith(cmd);
}

int blockCharWidthAt(const TextDocument &doc, const ViewLineMgr &mgr, int vl, int col, int *outStartCol = nullptr, int *outEndCol = nullptr)
{
	if( vl >= 0 && vl < mgr.viewLineCount() ) {
		const TextDocument::pos_t ls = mgr.viewLineStartPos(vl);
		const TextDocument::pos_t len = mgr.viewLineLength(vl);
		int c = 0;
		for( TextDocument::pos_t i = 0; i < len; ++i ) {
			const QChar ch = doc.characterAt(ls + i);
			if( ch == QChar('\n') || ch == QChar('\r') )
				break;
			const int cw = mgr.charWidth(ch, c);
			if( c <= col && col < c + cw ) {
				if( outStartCol ) *outStartCol = c;
				if( outEndCol ) *outEndCol = c + cw;
				return cw;
			}
			c += cw;
		}
	}
	if( outStartCol ) *outStartCol = col;
	if( outEndCol ) *outEndCol = col + 1;
	return 1;
}

int stepBlockColRight(const TextDocument &doc, const ViewLineMgr &mgr, int vl, int col)
{
	int sCol = col, eCol = col + 1;
	blockCharWidthAt(doc, mgr, vl, col, &sCol, &eCol);
	return qMin(10000, eCol);
}

int stepBlockColLeft(const TextDocument &doc, const ViewLineMgr &mgr, int vl, int col)
{
	if( col <= 0 ) return 0;
	if( vl >= 0 && vl < mgr.viewLineCount() ) {
		const TextDocument::pos_t ls = mgr.viewLineStartPos(vl);
		const TextDocument::pos_t len = mgr.viewLineLength(vl);
		int c = 0;
		for( TextDocument::pos_t i = 0; i < len; ++i ) {
			const QChar ch = doc.characterAt(ls + i);
			if( ch == QChar('\n') || ch == QChar('\r') )
				break;
			const int cw = mgr.charWidth(ch, c);
			if( c < col && col <= c + cw )
				return c;
			c += cw;
		}
	}
	return col - 1;
}

TextDocument::pos_t posAtVirtualVLCol(const TextDocument &doc, const ViewLineMgr &mgr, int vl, int targetCol)
{
	const int nVL = mgr.viewLineCount();
	if( nVL <= 0 ) return 0;
	const int clampedVL = qBound(0, vl, nVL - 1);
	const TextDocument::pos_t ls = mgr.viewLineStartPos(clampedVL);
	const TextDocument::pos_t len = mgr.viewLineLength(clampedVL);
	int col = 0;
	TextDocument::pos_t p = ls;
	for( TextDocument::pos_t i = 0; i < len; ++i ) {
		const QChar ch = doc.characterAt(ls + i);
		if( ch == QChar('\n') || ch == QChar('\r') )
			break;
		const int cw = mgr.charWidth(ch, col);
		if( col + cw > targetCol )
			break;
		col += cw;
		p = ls + i + 1;
	}
	return p;
}
}

void ViEngine::setEnabled(bool enabled, TextEdit *edit)
{
	if( !enabled && m_changeUndoOpen && edit )
		edit->document()->undoMgr().closeBlock();
	m_enabled = enabled;
	m_changeUndoOpen = false;
	m_blockInsertActive = false;
	m_blockInsertTargets.clear();
	m_autoListPrefixActive = false;
	m_recordingInsert = false;
	m_imeImplicitInsert = false;
	m_preferredCol = -1;
	m_lastVisualMode = ViMode::Normal;
	m_lastVisualAnchor = -1;
	m_lastVisualCursor = -1;
	m_curCmdKeys.clear();
	resetPending();
	m_mode = enabled ? ViMode::Normal : ViMode::Insert;
}

void ViEngine::setMode(ViMode m, TextEdit *edit)
{
	if( m != ViMode::Insert && m_changeUndoOpen && edit ) {
		edit->document()->undoMgr().closeBlock();
		m_changeUndoOpen = false;
	}
	if( m != ViMode::Insert ) {
		m_blockInsertActive = false;
		m_blockInsertTargets.clear();
		m_autoListPrefixActive = false;
		m_imeImplicitInsert = false;
	}
	const ViMode prevMode = m_mode;
	auto isVisual = [](ViMode vm) {
		return vm == ViMode::Visual || vm == ViMode::VisualLine || vm == ViMode::VisualBlock;
	};
	if( m == ViMode::Normal && isVisual(prevMode) ) {
		m_lastVisualMode = prevMode;
		m_lastVisualAnchor = m_visualAnchor;
		m_lastVisualCursor = m_visualCursor;
		if( prevMode == ViMode::VisualBlock ) {
			m_lastBlockAnchorVL = m_blockAnchorVL;
			m_lastBlockAnchorCol = m_blockAnchorCol;
			m_lastBlockCursorVL = m_blockCursorVL;
			m_lastBlockCursorCol = m_blockCursorCol;
		}
	}
	m_mode = m;
	if( m == ViMode::Insert ) {
		m_insertSessionKeys.clear();
		if( !m_changeUndoOpen && !m_replayingDot && edit ) {
			edit->document()->undoMgr().openBlock();
			m_changeUndoOpen = true;
		}
	} else {
		if( m != ViMode::Replace ) {
			m_recordingInsert = false;
			m_curCmdKeys.clear();
		}
		if( m == ViMode::Normal ) {
			m_insertRepeatCount = 1;
			m_insertSessionKeys.clear();
		}
	}
	if( !m_replayingDot && (m == ViMode::Insert || m == ViMode::Replace) && !m_curCmdKeys.isEmpty() )
		m_recordingInsert = true;
	resetPending();
	if( edit ) {
		if( m_mode == ViMode::Normal ) {
			edit->document()->undoMgr().prohibitMergeUndo();
			TextCursor c = edit->textCursor();
			if( isVisual(prevMode) )
				c.setPosition(m_visualCursor);
			else
				c.clearSelection();
			edit->setTextCursor(c);
			clampCursorInNormal(edit);
		} else if( isVisual(m_mode) ) {
			m_visualAnchor = edit->textCursor().position();
			m_visualCursor = m_visualAnchor;
			if( m_mode == ViMode::VisualBlock ) {
				const ViewLineMgr &mgr = edit->document()->lineMgr();
				m_blockAnchorVL = mgr.viewLineAtPos(m_visualAnchor);
				m_blockAnchorCol = mgr.viewLineColumnAtPos(m_visualAnchor);
				m_blockCursorVL = m_blockAnchorVL;
				m_blockCursorCol = m_blockAnchorCol;
			}
			updateVisualSelection(edit);
		}
		notifyMode(edit);
	}
}

void ViEngine::enterInsertFromIme(TextEdit *edit)
{
	if( !m_enabled || m_mode == ViMode::Insert )
		return;
	if( !m_replayingDot ) {
		m_curCmdKeys.clear();
		m_curCmdKeys.push_back({Qt::Key_I, Qt::NoModifier, QStringLiteral("i"), false});
		m_imeImplicitInsert = true;
	}
	setMode(ViMode::Insert, edit);
}

void ViEngine::setKeisenMode(bool enabled, bool thick, TextEdit *edit)
{
	if( !m_enabled )
		return;
	if( enabled ) {
		m_keisenThick = thick;
		setMode(ViMode::Keisen, edit);
	} else if( m_mode == ViMode::Keisen ) {
		setMode(ViMode::Normal, edit);
	}
}

QString ViEngine::modeLabel() const
{
	if( !m_enabled ) return QString();
	switch( m_mode ) {
	case ViMode::Normal:		return QStringLiteral("-- NORMAL --");
	case ViMode::Insert:		return QStringLiteral("-- INSERT --");
	case ViMode::Visual:		return QStringLiteral("-- VISUAL --");
	case ViMode::VisualLine:	return QStringLiteral("-- VISUAL LINE --");
	case ViMode::VisualBlock:	return QStringLiteral("-- VISUAL BLOCK --");
	case ViMode::Replace:		return QStringLiteral("-- REPLACE --");
	case ViMode::Keisen:		return m_keisenThick ? QStringLiteral("-- KEISEN (THICK) --") : QStringLiteral("-- KEISEN --");
	}
	return QString();
}

QString ViEngine::pendingCommandText() const
{
	if( !m_enabled || m_mode != ViMode::Normal )
		return QString();
	QString s;
	if( !m_register.isNull() ) {
		s.append(QChar('"'));
		s.append(m_register);
	}
	if( !m_operator.isNull() ) {
		if( m_opCount > 1 )
			s.append(QString::number(m_opCount));
		s.append(m_operator);
	}
	if( m_repeatCount > 0 )
		s.append(QString::number(m_repeatCount));
	if( !m_prefix.isNull() )
		s.append(m_prefix);
	return s;
}

QVector<ViEngine::PendingCmdCandidate> ViEngine::pendingCommandCandidates(bool isDiffMode) const
{
	QVector<PendingCmdCandidate> out;
	const QString pending = pendingCommandText();
	if( pending.isEmpty() )
		return out;

	auto add = [&](const QString &sendKeys, const QString &desc) {
		const QString fullCmd = pending + sendKeys;
		const QString padded = fullCmd.leftJustified(10, QChar(' '));
		out.push_back({padded + QStringLiteral(" : ") + desc, sendKeys});
	};

	//	1) レジスタ名待ち（"）
	if( m_prefix == QChar('"') ) {
		add(QStringLiteral("\""), QStringLiteral("Unnamed register (default)"));
		add(QStringLiteral("0"), QStringLiteral("Yank register"));
		add(QStringLiteral("+"), QStringLiteral("System clipboard"));
		add(QStringLiteral("_"), QStringLiteral("Black hole register"));
		for( char ch = 'a'; ch <= 'z'; ++ch )
			add(QString(QChar(ch)), QStringLiteral("Named register '%1'").arg(QChar(ch)));
		for( char ch = '1'; ch <= '9'; ++ch )
			add(QString(QChar(ch)), QStringLiteral("Delete history register %1").arg(QChar(ch)));
		return out;
	}

	//	2) マクロ実行待ち（@）
	if( m_prefix == QChar('@') ) {
		add(QStringLiteral("@"), QStringLiteral("Repeat last macro"));
		add(QStringLiteral("\""), QStringLiteral("Execute unnamed register"));
		add(QStringLiteral("+"), QStringLiteral("Execute clipboard as macro"));
		for( char ch = 'a'; ch <= 'z'; ++ch )
			add(QString(QChar(ch)), QStringLiteral("Execute macro in register '%1'").arg(QChar(ch)));
		return out;
	}

	//	3) テキストオブジェクト待ち（di / da / ci / ca / yi / ya / >i / <i 等）
	if( m_prefix == QChar('i') || m_prefix == QChar('a') ) {
		const QString scope = (m_prefix == QChar('i')) ? QStringLiteral("inner") : QStringLiteral("around");
		add(QStringLiteral("w"), QStringLiteral("%1 word").arg(scope));
		add(QStringLiteral("W"), QStringLiteral("%1 WORD").arg(scope));
		add(QStringLiteral("p"), QStringLiteral("%1 paragraph").arg(scope));
		add(QStringLiteral("("), QStringLiteral("%1 (...) parentheses").arg(scope));
		add(QStringLiteral("["), QStringLiteral("%1 [...] brackets").arg(scope));
		add(QStringLiteral("{"), QStringLiteral("%1 {...} braces").arg(scope));
		add(QStringLiteral("<"), QStringLiteral("%1 <...> angle brackets").arg(scope));
		add(QStringLiteral("\""), QStringLiteral("%1 \"...\" double quotes").arg(scope));
		add(QStringLiteral("'"), QStringLiteral("%1 '...' single quotes").arg(scope));
		add(QStringLiteral("`"), QStringLiteral("%1 `...` backticks").arg(scope));
		return out;
	}

	//	4) g プレフィックス待ち
	if( m_prefix == QChar('g') ) {
		add(QStringLiteral("g"), QStringLiteral("Go to first line (or line N)"));
		add(QStringLiteral("j"), QStringLiteral("Move down by display line"));
		add(QStringLiteral("k"), QStringLiteral("Move up by display line"));
		add(QStringLiteral("0"), QStringLiteral("Start of display line"));
		add(QStringLiteral("^"), QStringLiteral("First non-blank of display line"));
		add(QStringLiteral("$"), QStringLiteral("End of display line"));
		if( m_operator.isNull() ) {
			add(QStringLiteral("J"), QStringLiteral("Join lines without space"));
			add(QStringLiteral("i"), QStringLiteral("Resume Insert at last insert pos"));
			add(QStringLiteral("v"), QStringLiteral("Reselect last visual selection"));
			add(QStringLiteral("b"), QStringLiteral("Visual Block (BOX) selection"));
			add(QStringLiteral("l"), QStringLiteral("Keisen draw mode (thin)"));
			add(QStringLiteral("L"), QStringLiteral("Keisen draw mode (thick)"));
			add(QStringLiteral("t"), QStringLiteral("Next tab (or N-th tab)"));
			add(QStringLiteral("T"), QStringLiteral("Previous tab"));
			add(QStringLiteral("f"), QStringLiteral("Open file under cursor"));
		}
		return out;
	}

	//	5) [ / ] プレフィックス待ち
	if( m_prefix == QChar(']') || m_prefix == QChar('[') ) {
		const bool fwd = (m_prefix == QChar(']'));
		add(QString(m_prefix), fwd ? QStringLiteral("Next heading") : QStringLiteral("Previous heading"));
		if( isDiffMode ) {
			add(QStringLiteral("c"), fwd ? QStringLiteral("Next diff hunk") : QStringLiteral("Previous diff hunk"));
			add(QStringLiteral("w"), fwd ? QStringLiteral("Next diff word") : QStringLiteral("Previous diff word"));
		}
		return out;
	}

	//	6) z プレフィックス待ち
	if( m_prefix == QChar('z') ) {
		add(QStringLiteral("a"), QStringLiteral("Toggle fold at cursor"));
		add(QStringLiteral("c"), QStringLiteral("Close fold at cursor"));
		add(QStringLiteral("o"), QStringLiteral("Open fold at cursor"));
		add(QStringLiteral("M"), QStringLiteral("Close all folds"));
		add(QStringLiteral("R"), QStringLiteral("Open all folds"));
		add(QStringLiteral("m"), QStringLiteral("Fold more (one level)"));
		add(QStringLiteral("r"), QStringLiteral("Fold less (one level)"));
		add(QStringLiteral("0"), QStringLiteral("Unfold all headings"));
		add(QStringLiteral("1"), QStringLiteral("Fold to H1"));
		add(QStringLiteral("2"), QStringLiteral("Fold to H2"));
		add(QStringLiteral("3"), QStringLiteral("Fold to H3"));
		add(QStringLiteral("z"), QStringLiteral("Center current line on screen"));
		add(QStringLiteral("t"), QStringLiteral("Scroll current line to top"));
		add(QStringLiteral("b"), QStringLiteral("Scroll current line to bottom"));
		add(QStringLiteral("."), QStringLiteral("Center line & move to first non-blank"));
		add(QStringLiteral("-"), QStringLiteral("Scroll line to bottom & first non-blank"));
		return out;
	}

	//	7) Z プレフィックス待ち
	if( m_prefix == QChar('Z') ) {
		add(QStringLiteral("Z"), QStringLiteral("Save and close tab"));
		add(QStringLiteral("Q"), QStringLiteral("Close tab without saving"));
		return out;
	}

	//	8) マーク定義・ジャンプ待ち（m / ' / `）
	if( m_prefix == QChar('m') || m_prefix == QChar('\'') || m_prefix == QChar('`') ) {
		if( m_prefix != QChar('m') )
			add(QString(m_prefix), QStringLiteral("Jump back to previous position"));
		for( char ch = 'a'; ch <= 'z'; ++ch ) {
			add(QString(QChar(ch)),
				(m_prefix == QChar('m'))
					? QStringLiteral("Set mark '%1'").arg(QChar(ch))
					: QStringLiteral("Jump to mark '%1'").arg(QChar(ch)));
		}
		return out;
	}

	//	9) オペレータ待ち（d / c / y / > / <）
	if( !m_operator.isNull() ) {
		const QString opName = (m_operator == QChar('d')) ? QStringLiteral("Delete")
			: (m_operator == QChar('c')) ? QStringLiteral("Change")
			: (m_operator == QChar('y')) ? QStringLiteral("Yank")
			: (m_operator == QChar('>')) ? QStringLiteral("Indent")
			: QStringLiteral("Unindent");
		add(QString(m_operator), QStringLiteral("%1 line(s)").arg(opName));
		if( m_operator == QChar('d') && isDiffMode ) {
			add(QStringLiteral("p"), QStringLiteral("Diff put block to peer"));
			add(QStringLiteral("o"), QStringLiteral("Diff obtain block from peer"));
			add(QStringLiteral("P"), QStringLiteral("Diff put word to peer"));
			add(QStringLiteral("O"), QStringLiteral("Diff obtain word from peer"));
		}
		add(QStringLiteral("w"), QStringLiteral("%1 to next word").arg(opName));
		add(QStringLiteral("W"), QStringLiteral("%1 to next WORD").arg(opName));
		add(QStringLiteral("e"), QStringLiteral("%1 to end of word").arg(opName));
		add(QStringLiteral("b"), QStringLiteral("%1 to previous word").arg(opName));
		add(QStringLiteral("$"), QStringLiteral("%1 to end of line").arg(opName));
		add(QStringLiteral("0"), QStringLiteral("%1 to start of line").arg(opName));
		add(QStringLiteral("^"), QStringLiteral("%1 to first non-blank").arg(opName));
		add(QStringLiteral("j"), QStringLiteral("%1 current and next line").arg(opName));
		add(QStringLiteral("k"), QStringLiteral("%1 current and previous line").arg(opName));
		add(QStringLiteral("G"), QStringLiteral("%1 to end of file").arg(opName));
		add(QStringLiteral("gg"), QStringLiteral("%1 to start of file").arg(opName));
		add(QStringLiteral("%"), QStringLiteral("%1 to matching bracket").arg(opName));
		add(QStringLiteral("iw"), QStringLiteral("%1 inner word").arg(opName));
		add(QStringLiteral("aw"), QStringLiteral("%1 around word").arg(opName));
		add(QStringLiteral("ip"), QStringLiteral("%1 inner paragraph").arg(opName));
		add(QStringLiteral("ap"), QStringLiteral("%1 around paragraph").arg(opName));
		add(QStringLiteral("i("), QStringLiteral("%1 inner (...)").arg(opName));
		add(QStringLiteral("a("), QStringLiteral("%1 around (...)").arg(opName));
		add(QStringLiteral("i\""), QStringLiteral("%1 inner \"...\"").arg(opName));
		add(QStringLiteral("a\""), QStringLiteral("%1 around \"...\"").arg(opName));
		return out;
	}

	//	10) カウントまたはレジスタ指定直後
	add(QStringLiteral("dd"), QStringLiteral("Delete line(s)"));
	add(QStringLiteral("yy"), QStringLiteral("Yank line(s)"));
	add(QStringLiteral("cc"), QStringLiteral("Change line(s)"));
	add(QStringLiteral("p"), QStringLiteral("Paste after cursor"));
	add(QStringLiteral("P"), QStringLiteral("Paste before cursor"));
	add(QStringLiteral("x"), QStringLiteral("Delete character(s)"));
	add(QStringLiteral("dw"), QStringLiteral("Delete word(s)"));
	add(QStringLiteral("yw"), QStringLiteral("Yank word(s)"));
	add(QStringLiteral("cw"), QStringLiteral("Change word(s)"));
	add(QStringLiteral(">>"), QStringLiteral("Indent line(s)"));
	add(QStringLiteral("<<"), QStringLiteral("Unindent line(s)"));
	if( m_register.isNull() ) {
		add(QStringLiteral("G"), QStringLiteral("Go to line N"));
		add(QStringLiteral("gg"), QStringLiteral("Go to line N"));
		add(QStringLiteral("j"), QStringLiteral("Move down N lines"));
		add(QStringLiteral("k"), QStringLiteral("Move up N lines"));
		add(QStringLiteral("w"), QStringLiteral("Move forward N words"));
		add(QStringLiteral("b"), QStringLiteral("Move backward N words"));
		add(QStringLiteral("u"), QStringLiteral("Undo N times"));
	}
	return out;
}

void ViEngine::resetPending()
{
	m_repeatCount = 0;
	m_opCount = 1;
	m_operator = QChar();
	m_prefix = QChar();
	m_register = QChar();
}

void ViEngine::commitLastEdit()
{
	if( !m_replayingDot && !m_curCmdKeys.isEmpty() ) {
		m_lastEditKeys = m_curCmdKeys;
		m_curCmdKeys.clear();
	}
}

void ViEngine::discardCurrentCmd()
{
	if( !m_replayingDot && !m_recordingInsert )
		m_curCmdKeys.clear();
}

void ViEngine::recordImeCommit(const QString &text)
{
	if( !text.isEmpty() ) {
		m_autoListPrefixActive = false;
		if( m_mode == ViMode::Insert )
			m_insertSessionKeys.push_back({0, Qt::NoModifier, text, true});
		if( !m_replayingDot && m_recordingInsert )
			m_curCmdKeys.push_back({0, Qt::NoModifier, text, true});
	}
}

void ViEngine::replayDot(TextEdit *edit, int overrideCount)
{
	if( !edit || m_lastEditKeys.isEmpty() || m_replayingDot )
		return;
	QVector<RecordedKey> keys = m_lastEditKeys;
	if( overrideCount > 0 ) {
		//	先頭のレジスタ指定（"x）を保持しつつ、直前・直後のカウントを overrideCount に差し替える
		QVector<RecordedKey> regPrefix;
		qsizetype skip = 0;
		while( skip < keys.size() && !keys[skip].isImeCommit
			&& keys[skip].text.size() == 1 && keys[skip].text[0].isDigit() ) {
			++skip;
		}
		if( skip + 1 < keys.size() && !keys[skip].isImeCommit && keys[skip].text == QStringLiteral("\"") ) {
			regPrefix.push_back(keys[skip]);
			regPrefix.push_back(keys[skip + 1]);
			skip += 2;
			while( skip < keys.size() && !keys[skip].isImeCommit
				&& keys[skip].text.size() == 1 && keys[skip].text[0].isDigit() ) {
				++skip;
			}
		}
		QVector<RecordedKey> patched;
		const QString num = QString::number(overrideCount);
		patched.reserve(regPrefix.size() + num.size() + keys.size() - skip);
		for( const RecordedKey &rk : regPrefix )
			patched.push_back(rk);
		for( const QChar d : num )
			patched.push_back({d.unicode(), Qt::NoModifier, QString(d), false});
		for( qsizetype i = skip; i < keys.size(); ++i ) {
			patched.push_back(keys[i]);
			//	d2w 等のオペレータ直後カウント（先頭 1-9）も overrideCount に置換するためスキップ
			if( i == skip && !keys[i].isImeCommit && keys[i].text.size() == 1 ) {
				const QChar opCh = keys[i].text[0];
				if( opCh == QChar('d') || opCh == QChar('c') || opCh == QChar('y')
					|| opCh == QChar('>') || opCh == QChar('<') ) {
					if( i + 1 < keys.size() && !keys[i + 1].isImeCommit
						&& keys[i + 1].text.size() == 1
						&& keys[i + 1].text[0] >= QChar('1') && keys[i + 1].text[0] <= QChar('9') ) {
						++i;
						while( i + 1 < keys.size() && !keys[i + 1].isImeCommit
							&& keys[i + 1].text.size() == 1 && keys[i + 1].text[0].isDigit() ) {
							++i;
						}
					}
				}
			}
		}
		keys = std::move(patched);
	}
	m_replayingDot = true;
	QPointer<TextEdit> editGuard(edit);
	TextDocument *doc = edit->document();
	doc->undoMgr().openBlock();
	for( const RecordedKey &rk : keys ) {
		if( !editGuard )
			return;
		if( rk.isImeCommit ) {
			TextCursor c = editGuard->textCursor();
			c.insertText(rk.text);
			editGuard->setTextCursor(c);
			if( m_mode == ViMode::Insert )
				m_insertSessionKeys.push_back(rk);
		} else {
			QKeyEvent ev(QEvent::KeyPress, rk.key, rk.modifiers, rk.text);
			editGuard->replayKeyEvent(&ev);
		}
	}
	if( !editGuard )
		return;
	editGuard->document()->undoMgr().closeBlock();
	m_replayingDot = false;
	editGuard->notifyTextChanged();
}

int ViEngine::effectiveCount() const
{
	const qint64 c = static_cast<qint64>(m_repeatCount > 0 ? m_repeatCount : 1) * qMax(1, m_opCount);
	return static_cast<int>(qMin<qint64>(100000, c));
}

void ViEngine::notifyMode(TextEdit *edit)
{
	if( m_cb.showStatus )
		m_cb.showStatus(modeLabel());
	if( m_cb.onModeChanged )
		m_cb.onModeChanged(m_mode, m_keisenThick);
	if( edit )
		edit->viewport()->update();
}

void ViEngine::clampCursorInNormal(TextEdit *edit)
{
	if( !edit || m_mode != ViMode::Normal )
		return;
	TextDocument *doc = edit->document();
	const ViewLineMgr &mgr = doc->lineMgr();
	TextCursor c = edit->textCursor();
	const int ln = mgr.lineAtPos(c.position());
	const TextDocument::pos_t lineStart = mgr.lineStartPos(ln);
	const TextDocument::pos_t lineEnd = mgr.lineEndPos(ln);
	if( c.position() > lineStart && c.position() >= lineEnd ) {
		c.setPosition(stepCharBackward(*doc, lineEnd, lineStart));
		edit->setTextCursor(c);
	}
}

void ViEngine::updateVisualSelection(TextEdit *edit)
{
	TextDocument *doc = edit->document();
	const ViewLineMgr &mgr = doc->lineMgr();
	TextCursor c = edit->textCursor();
	const TextDocument::pos_t cur = m_visualCursor;
	if( m_mode == ViMode::VisualLine ) {
		const int l1 = mgr.lineAtPos(qMin(m_visualAnchor, cur));
		const int l2 = mgr.lineAtPos(qMax(m_visualAnchor, cur));
		const TextDocument::pos_t s = mgr.lineStartPos(l1);
		const TextDocument::pos_t e = (l2 + 1 < mgr.lineCount()) ? mgr.lineStartPos(l2 + 1) : mgr.lineEndPos(l2);
		c.setPosition(s);
		c.setPosition(e, TextCursor::KeepAnchor);
		edit->setTextCursor(c);
	} else if( m_mode == ViMode::Visual ) {
		const TextDocument::pos_t total = doc->characterCount();
		if( cur >= m_visualAnchor ) {
			c.setPosition(m_visualAnchor);
			c.setPosition(stepCharForward(*doc, cur, total), TextCursor::KeepAnchor);
		} else {
			c.setPosition(stepCharForward(*doc, m_visualAnchor, total));
			c.setPosition(cur, TextCursor::KeepAnchor);
		}
		edit->setTextCursor(c);
	} else if( m_mode == ViMode::VisualBlock ) {
		const int topVL = qMin(m_blockAnchorVL, m_blockCursorVL);
		const int botVL = qMax(m_blockAnchorVL, m_blockCursorVL);
		const int leftCol = qMin(m_blockAnchorCol, m_blockCursorCol);
		const int maxCol = qMax(m_blockAnchorCol, m_blockCursorCol);
		const int ownerVL = (m_blockCursorCol >= m_blockAnchorCol) ? m_blockCursorVL : m_blockAnchorVL;
		int sCol = maxCol, eCol = maxCol + 1;
		blockCharWidthAt(*doc, mgr, ownerVL, maxCol, &sCol, &eCol);
		const int rightCol = eCol;
		m_visualCursor = posAtVirtualVLCol(*doc, mgr, m_blockCursorVL, m_blockCursorCol);
		const TextDocument::pos_t anchorPos = posAtVirtualVLCol(*doc, mgr, m_blockAnchorVL, m_blockAnchorCol);
		c.setPosition(anchorPos, TextCursor::MoveAnchor);
		c.setPosition(m_visualCursor, TextCursor::KeepAnchor);
		c.setVirtualBoxBounds(topVL, botVL, leftCol, rightCol);
		edit->setTextCursor(c);
	}
}

void ViEngine::syncBlockCursorFromPos(const TextDocument *doc, TextDocument::pos_t pos)
{
	if( !doc || m_mode != ViMode::VisualBlock )
		return;
	const ViewLineMgr &mgr = doc->lineMgr();
	m_blockCursorVL = mgr.viewLineAtPos(pos);
	m_blockCursorCol = mgr.viewLineColumnAtPos(pos);
}

bool ViEngine::computeMotionTarget(
	TextEdit *edit, QChar key, bool ctrl, int count,
	bool forOperator, QChar opChar,
	TextDocument::pos_t &outPos, bool &outLinewise, bool &outInclusive)
{
	TextDocument *doc = edit->document();
	const ViewLineMgr &mgr = doc->lineMgr();
	const TextDocument::pos_t pos = (m_mode == ViMode::Visual || m_mode == ViMode::VisualLine || m_mode == ViMode::VisualBlock)
		? m_visualCursor
		: edit->textCursor().position();
	const int curLine = mgr.lineAtPos(pos);
	const int nLines = mgr.lineCount();
	outPos = pos;
	outLinewise = false;
	outInclusive = false;

	if( ctrl )
		return false;

	auto clampSurrogate = [&](TextDocument::pos_t p, TextDocument::pos_t lineStart) -> TextDocument::pos_t {
		if( p > lineStart && p < doc->characterCount()
			&& doc->characterAt(p).isLowSurrogate() && doc->characterAt(p - 1).isHighSurrogate() ) {
			--p;
		}
		return p;
	};

	if( !forOperator && key != QChar('j') && key != QChar('k') && key != QChar('$') )
		m_preferredCol = -1;

	switch( key.unicode() ) {
	case 'h': {
		const TextDocument::pos_t lineStart = mgr.lineStartPos(curLine);
		TextDocument::pos_t p = pos;
		for( int i = 0; i < count; ++i )
			p = stepCharBackward(*doc, p, lineStart);
		outPos = p;
		return true;
	}
	case 'l':
	case ' ': {
		const TextDocument::pos_t lineStart = mgr.lineStartPos(curLine);
		const TextDocument::pos_t lineEnd = mgr.lineEndPos(curLine);
		TextDocument::pos_t p = pos;
		for( int i = 0; i < count; ++i ) {
			const TextDocument::pos_t nxt = stepCharForward(*doc, p, lineEnd);
			if( !forOperator && nxt >= lineEnd )
				break;
			p = nxt;
		}
		if( !forOperator && p > lineStart && p >= lineEnd )
			p = stepCharBackward(*doc, lineEnd, lineStart);
		outPos = p;
		return true;
	}
	case 'j': {
		const int col = static_cast<int>(pos - mgr.lineStartPos(curLine));
		if( !forOperator && m_preferredCol < 0 )
			m_preferredCol = col;
		const int wantCol = forOperator ? col : m_preferredCol;
		int targetLn = curLine;
		for( int rem = count; rem > 0; ) {
			int nextLn = targetLn + 1;
			while( nextLn < nLines && mgr.isLineHidden(nextLn) ) ++nextLn;
			if( nextLn >= nLines ) break;
			targetLn = nextLn;
			--rem;
		}
		const TextDocument::pos_t s = mgr.lineStartPos(targetLn);
		const TextDocument::pos_t e = mgr.lineEndPos(targetLn);
		if( forOperator && targetLn == curLine )
			return false;
		const TextDocument::pos_t lastCharPos = stepCharBackward(*doc, e, s);
		outPos = (wantCol == INT_MAX) ? lastCharPos : clampSurrogate(qMin(s + wantCol, lastCharPos), s);
		outLinewise = true;
		return true;
	}
	case 'k': {
		const int col = static_cast<int>(pos - mgr.lineStartPos(curLine));
		if( !forOperator && m_preferredCol < 0 )
			m_preferredCol = col;
		const int wantCol = forOperator ? col : m_preferredCol;
		int targetLn = curLine;
		for( int rem = count; rem > 0; ) {
			int prevLn = targetLn - 1;
			while( prevLn >= 0 && mgr.isLineHidden(prevLn) ) --prevLn;
			if( prevLn < 0 ) break;
			targetLn = prevLn;
			--rem;
		}
		if( forOperator && targetLn == curLine )
			return false;
		const TextDocument::pos_t s = mgr.lineStartPos(targetLn);
		const TextDocument::pos_t e = mgr.lineEndPos(targetLn);
		const TextDocument::pos_t lastCharPos = stepCharBackward(*doc, e, s);
		outPos = (wantCol == INT_MAX) ? lastCharPos : clampSurrogate(qMin(s + wantCol, lastCharPos), s);
		outLinewise = true;
		return true;
	}
	case '0':
		outPos = mgr.lineStartPos(curLine);
		return true;
	case '^':
		outPos = firstNonBlankPos(*doc, curLine);
		return true;
	case '$': {
		int effLines = nLines;
		if( effLines > 1 && mgr.lineLength(effLines - 1) == 0 )
			--effLines;
		const int targetLn = qMin(effLines - 1, curLine + count - 1);
		const TextDocument::pos_t s = mgr.lineStartPos(targetLn);
		const TextDocument::pos_t e = mgr.lineEndPos(targetLn);
		outPos = forOperator ? e : stepCharBackward(*doc, e, s);
		outInclusive = !forOperator;
		if( !forOperator )
			m_preferredCol = INT_MAX;
		return true;
	}
	case '+': {
		int effLines = nLines;
		if( effLines > 1 && mgr.lineLength(effLines - 1) == 0 )
			--effLines;
		int targetLn = curLine;
		for( int rem = count; rem > 0; ) {
			int nextLn = targetLn + 1;
			while( nextLn < effLines && mgr.isLineHidden(nextLn) ) ++nextLn;
			if( nextLn >= effLines ) break;
			targetLn = nextLn;
			--rem;
		}
		if( targetLn == curLine )
			return false;
		outPos = firstNonBlankPos(*doc, targetLn);
		outLinewise = true;
		return true;
	}
	case '-': {
		int targetLn = curLine;
		for( int rem = count; rem > 0; ) {
			int prevLn = targetLn - 1;
			while( prevLn >= 0 && mgr.isLineHidden(prevLn) ) --prevLn;
			if( prevLn < 0 ) break;
			targetLn = prevLn;
			--rem;
		}
		if( targetLn == curLine )
			return false;
		outPos = firstNonBlankPos(*doc, targetLn);
		outLinewise = true;
		return true;
	}
	case 'w':
	case 'W': {
		const bool big = (key == QChar('W'));
		TextDocument::pos_t p = pos;
		if( forOperator && opChar == QChar('c') ) {
			//	cw / cW: 現在単語（または空白列）の末尾まで（後続空白を食べない）
			for( int i = 0; i < count; ++i ) {
				const TextDocument::pos_t total = doc->characterCount();
				if( p >= total ) break;
				if( big ) {
					if( doc->characterAt(p) != QChar('\n') ) {
						const bool onSp = isSpaceOrNl(doc->characterAt(p));
						while( p + 1 < total && doc->characterAt(p + 1) != QChar('\n')
							&& isSpaceOrNl(doc->characterAt(p + 1)) == onSp )
							++p;
					}
				} else {
					const ViCharClass cls = viCharClassAt(*doc, p);
					if( cls != VCC_NEWLINE ) {
						while( p + 1 < total && viCharClassAt(*doc, p + 1) == cls )
							++p;
					}
				}
				if( i + 1 < count ) p = nextWordStart(*doc, p, big);
			}
			outPos = p;
			outInclusive = true;
			return true;
		}
		for( int i = 0; i < count; ++i ) {
			const TextDocument::pos_t prevP = p;
			const int prevLn = mgr.lineAtPos(prevP);
			const TextDocument::pos_t prevLineEnd = mgr.lineEndPos(prevLn);
			p = nextWordStart(*doc, p, big);
			if( forOperator && opChar == QChar('d') && i == count - 1
				&& prevP < prevLineEnd && p > prevLineEnd ) {
				p = prevLineEnd;
			}
		}
		if( !forOperator && p >= doc->characterCount() && doc->characterCount() > 0
			&& doc->characterAt(doc->characterCount() - 1) != QChar('\n') ) {
			p = stepCharBackward(*doc, doc->characterCount(), 0);
		}
		outPos = p;
		return true;
	}
	case 'b':
	case 'B': {
		const bool big = (key == QChar('B'));
		TextDocument::pos_t p = pos;
		for( int i = 0; i < count; ++i )
			p = prevWordStart(*doc, p, big);
		outPos = p;
		return true;
	}
	case 'e':
	case 'E': {
		const bool big = (key == QChar('E'));
		TextDocument::pos_t p = pos;
		for( int i = 0; i < count; ++i )
			p = nextWordEnd(*doc, p, big);
		outPos = p;
		outInclusive = true;
		return true;
	}
	case 'u': {
		//	ViVi 独自サブワード編集（du / cu / yu）：snake_case・CapitalCase 区切り
		if( !forOperator )
			return false;
		const TextDocument::pos_t lineEnd = mgr.lineEndPos(curLine);
		TextDocument::pos_t p = pos;
		for( int i = 0; i < count && p < lineEnd; ++i ) {
			const bool inclUnder = (opChar != QChar('c') || i + 1 < count);
			p = nextSubwordEnd(*doc, p, lineEnd, inclUnder);
		}
		if( p <= pos )
			return false;
		outPos = p;
		outInclusive = false;
		return true;
	}
	case 'G': {
		int effLines = nLines;
		if( effLines > 1 && mgr.lineLength(effLines - 1) == 0 )
			--effLines;
		const bool hasCount = (m_repeatCount > 0 || m_opCount > 1);
		const int targetLn = hasCount ? qBound(0, count - 1, effLines - 1) : (effLines - 1);
		outPos = firstNonBlankPos(*doc, targetLn);
		if( !forOperator )
			doc->setMark(QChar('\''), pos);
		outLinewise = true;
		return true;
	}
	case 'H':
	case 'M':
	case 'L': {
		const int topRow = edit->verticalScrollBar() ? edit->verticalScrollBar()->value() : 0;
		const int maxRow = qMax(0, edit->totalDisplayRows() - 1);
		const int visLines = qMax(1, edit->visibleLineCount());
		const int botRow = qMin(maxRow, topRow + visLines - 1);
		int targetRow = topRow;
		if( key == QChar('H') )
			targetRow = qBound(topRow, topRow + count - 1, botRow);
		else if( key == QChar('L') )
			targetRow = qBound(topRow, botRow - (count - 1), botRow);
		else
			targetRow = (topRow + botRow) / 2;
		const int maxVLine = qMax(0, mgr.viewLineCount() - 1);
		const int targetVLine = qBound(0, edit->viewLineForDisplayRow(targetRow), maxVLine);
		const int topVLine = qBound(0, edit->viewLineForDisplayRow(topRow), maxVLine);
		const int botVLine = qBound(0, edit->viewLineForDisplayRow(botRow), maxVLine);
		const int targetLn = mgr.viewLineToLine(targetVLine);
		outPos = firstNonBlankPos(*doc, targetLn);
		const int outRow = edit->displayRowForViewLine(mgr.viewLineAtPos(outPos));
		if( outRow < topRow ) {
			if( targetLn + 1 < nLines ) {
				const TextDocument::pos_t nextPos = firstNonBlankPos(*doc, targetLn + 1);
				if( edit->displayRowForViewLine(mgr.viewLineAtPos(nextPos)) <= botRow )
					outPos = nextPos;
				else
					outPos = mgr.viewLineStartPos(topVLine);
			} else {
				outPos = mgr.viewLineStartPos(topVLine);
			}
		} else if( outRow > botRow ) {
			outPos = mgr.viewLineStartPos(botVLine);
		}
		outLinewise = true;
		return true;
	}
	case '%':
		outPos = findMatchingBracket(*doc, pos);
		if( !forOperator && outPos != pos )
			doc->setMark(QChar('\''), pos);
		outInclusive = true;
		return true;
	case 'f':
	case 'F':
	case 't':
	case 'T':
	case ';':
	case ',': {
		if( m_lastFindCmd.isNull() || m_lastFindChar.isNull() )
			return false;
		const bool isRepeat = (key == QChar(';') || key == QChar(','));
		QChar cmd = isRepeat ? m_lastFindCmd : key;
		if( key == QChar(',') ) {
			if( cmd == QChar('f') ) cmd = QChar('F');
			else if( cmd == QChar('F') ) cmd = QChar('f');
			else if( cmd == QChar('t') ) cmd = QChar('T');
			else if( cmd == QChar('T') ) cmd = QChar('t');
		}
		const bool fwd = (cmd == QChar('f') || cmd == QChar('t'));
		const bool till = (cmd == QChar('t') || cmd == QChar('T'));
		const TextDocument::pos_t lineStart = mgr.lineStartPos(curLine);
		const TextDocument::pos_t lineEnd = mgr.lineEndPos(curLine);
		TextDocument::pos_t p = pos;
		int found = 0;
		TextDocument::pos_t startIdx = pos + (fwd ? 1 : -1);
		if( isRepeat && till && startIdx >= lineStart && startIdx < lineEnd && findCharMatches(doc->characterAt(startIdx), m_lastFindChar) )
			startIdx += (fwd ? 1 : -1);
		for( TextDocument::pos_t i = startIdx; i >= lineStart && i < lineEnd; i += (fwd ? 1 : -1) ) {
			if( findCharMatches(doc->characterAt(i), m_lastFindChar) ) {
				p = i;
				if( ++found == count ) break;
			}
		}
		if( found < count ) return false;
		if( till ) p += (fwd ? -1 : 1);
		outPos = p;
		outInclusive = fwd;
		return true;
	}
	default:
		return false;
	}
}

void ViEngine::storeRegister(QChar reg, const QString &text, bool linewise, bool isDelete, bool boxwise)
{
	if( reg == QChar('_') )
		return;	//	ブラックホールレジスタ：どのレジスタも汚さない

	auto writeClipboard = [&](const QString &t, bool isBox) {
		if( isBox ) {
			auto *mime = new QMimeData();
			mime->setText(t);
			mime->setData(QString::fromLatin1(TextCursor::kBoxMimeType), QByteArrayLiteral("1"));
			QApplication::clipboard()->setMimeData(mime);
		} else {
			QApplication::clipboard()->setText(t);
		}
	};

	if( reg == QChar('+') || reg == QChar('*') ) {
		writeClipboard(text, boxwise);
		m_unnamedReg = {text, linewise, boxwise};
		return;
	}

	if( (reg >= QChar('a') && reg <= QChar('z')) || (reg >= QChar('A') && reg <= QChar('Z')) ) {
		const bool append = (reg >= QChar('A') && reg <= QChar('Z'));
		const int idx = reg.toLower().unicode() - 'a';
		RegisterEntry &slot = m_namedRegs[idx];
		if( !append || slot.text.isEmpty() ) {
			slot = {text, linewise, boxwise};
		} else if( linewise && !slot.linewise ) {
			if( !slot.text.endsWith(QChar('\n')) )
				slot.text.append(QChar('\n'));
			slot.text += text;
			slot.linewise = true;
			slot.boxwise = false;
		} else if( !linewise && slot.linewise ) {
			slot.text += text;
			if( !slot.text.endsWith(QChar('\n')) )
				slot.text.append(QChar('\n'));
			slot.boxwise = false;
		} else {
			slot.text += text;
			slot.boxwise = false;
		}
		m_unnamedReg = slot;
		return;
	}

	//	無名レジスタ（省略時または ""）
	m_unnamedReg = {text, linewise, boxwise};
	if( isDelete ) {
		for( int i = 8; i > 0; --i )
			m_deleteRegs[i] = m_deleteRegs[i - 1];
		m_deleteRegs[0] = {text, linewise, boxwise};
	} else {
		m_yankReg = {text, linewise, boxwise};
		writeClipboard(text, boxwise);
	}
}

bool ViEngine::resolveRegister(QChar reg, QString &outText, bool &outLinewise, bool *outBoxwise) const
{
	if( outBoxwise ) *outBoxwise = false;
	if( reg == QChar('_') )
		return false;
	if( reg == QChar('+') || reg == QChar('*') ) {
		const QMimeData *md = QApplication::clipboard()->mimeData();
		const QString clip = md ? md->text() : QApplication::clipboard()->text();
		if( clip.isEmpty() ) return false;
		outText = clip;
		const bool isBox = md && md->hasFormat(QString::fromLatin1(TextCursor::kBoxMimeType));
		outLinewise = !isBox && clip.endsWith(QChar('\n'));
		if( outBoxwise ) *outBoxwise = isBox;
		return true;
	}
	if( reg == QChar('0') ) {
		if( m_yankReg.text.isEmpty() ) return false;
		outText = m_yankReg.text;
		outLinewise = m_yankReg.linewise;
		if( outBoxwise ) *outBoxwise = m_yankReg.boxwise;
		return true;
	}
	if( reg >= QChar('1') && reg <= QChar('9') ) {
		const RegisterEntry &slot = m_deleteRegs[reg.unicode() - '1'];
		if( slot.text.isEmpty() ) return false;
		outText = slot.text;
		outLinewise = slot.linewise;
		if( outBoxwise ) *outBoxwise = slot.boxwise;
		return true;
	}
	if( (reg >= QChar('a') && reg <= QChar('z')) || (reg >= QChar('A') && reg <= QChar('Z')) ) {
		const RegisterEntry &slot = m_namedRegs[reg.toLower().unicode() - 'a'];
		if( slot.text.isEmpty() ) return false;
		outText = slot.text;
		outLinewise = slot.linewise;
		if( outBoxwise ) *outBoxwise = slot.boxwise;
		return true;
	}
	//	省略時または ""
	if( !m_unnamedReg.text.isEmpty() ) {
		outText = m_unnamedReg.text;
		outLinewise = m_unnamedReg.linewise;
		if( outBoxwise ) *outBoxwise = m_unnamedReg.boxwise;
		return true;
	}
	const QMimeData *md = QApplication::clipboard()->mimeData();
	const QString clip = md ? md->text() : QApplication::clipboard()->text();
	if( clip.isEmpty() ) return false;
	outText = clip;
	const bool isBox = md && md->hasFormat(QString::fromLatin1(TextCursor::kBoxMimeType));
	outLinewise = !isBox && clip.endsWith(QChar('\n'));
	if( outBoxwise ) *outBoxwise = isBox;
	return true;
}

bool ViEngine::applyOperatorRange(
	TextEdit *edit, QChar op, TextDocument::pos_t p1, TextDocument::pos_t p2,
	bool linewise, bool inclusive, QChar reg)
{
	m_preferredCol = -1;
	TextDocument *doc = edit->document();
	const ViewLineMgr &mgr = doc->lineMgr();
	if( p1 > p2 ) std::swap(p1, p2);
	if( op == QChar('>') || op == QChar('<') )
		linewise = true;

	if( linewise ) {
		if( op == QChar('d') && doc->characterCount() == 0 ) {
			discardCurrentCmd();
			return false;
		}
		const int l1 = mgr.lineAtPos(p1);
		const int l2 = mgr.lineAtPos(p2);
		const TextDocument::pos_t start = mgr.lineStartPos(l1);
		const TextDocument::pos_t endWithNl = (l2 + 1 < mgr.lineCount()) ? mgr.lineStartPos(l2 + 1) : mgr.lineEndPos(l2);

		if( op == QChar('>') || op == QChar('<') ) {
			TextCursor c = edit->textCursor();
			c.setPosition(start);
			c.setPosition(endWithNl, TextCursor::KeepAnchor);
			edit->setTextCursor(c);
			if( op == QChar('>') ) edit->indent();
			else edit->unindent();
			doc->undoMgr().setFlag(kUndoFlagLinewise);
			c = edit->textCursor();
			c.clearSelection();
			c.setPosition(firstNonBlankPos(*doc, l1));
			edit->setTextCursor(c);
			commitLastEdit();
			return true;
		}

		QString yanked;
		for( TextDocument::pos_t i = start; i < endWithNl; ++i )
			yanked.append(doc->characterAt(i));
		if( !yanked.endsWith(QChar('\n')) )
			yanked.append(QChar('\n'));
		storeRegister(reg, yanked, true, op != QChar('y'));

		if( op == QChar('y') ) {
			TextCursor c = edit->textCursor();
			const int origLn = mgr.lineAtPos(c.position());
			c.clearSelection();
			if( l1 < origLn )
				c.setPosition(start);
			edit->setTextCursor(c);
			if( m_cb.showStatus )
				m_cb.showStatus(QStringLiteral("%1 line(s) yanked").arg(l2 - l1 + 1));
			discardCurrentCmd();
			return true;
		}
		if( op == QChar('c') ) {
			//	cc / S: 先頭インデントを保持しつつ選択行の内容を消して Insert モードへ（1 Undo ブロックにまとめる）
			const TextDocument::pos_t keepStart = firstNonBlankPos(*doc, l1);
			const TextDocument::pos_t endNoNl = mgr.lineEndPos(l2);
			if( !m_changeUndoOpen && !m_replayingDot ) {
				doc->undoMgr().openBlock();
				m_changeUndoOpen = true;
			}
			if( endNoNl > keepStart )
				edit->applyPreviewEdit(static_cast<int>(keepStart), static_cast<int>(endNoNl), QString());
			else {
				TextCursor c = edit->textCursor();
				c.setPosition(keepStart);
				edit->setTextCursor(c);
			}
			setMode(ViMode::Insert, edit);
			return true;
		}
		if( op == QChar('d') ) {
			const TextDocument::pos_t delStart = start;
			const TextDocument::pos_t delEnd = endWithNl;
			edit->applyRawEdit(static_cast<int>(delStart), static_cast<int>(delEnd), QString());
			doc->undoMgr().setFlag(kUndoFlagLinewise);
			int effLines = doc->lineMgr().lineCount();
			if( effLines > 1 && doc->lineMgr().lineLength(effLines - 1) == 0 )
				--effLines;
			const int targetLn = qBound(0, l1, qMax(0, effLines - 1));
			TextCursor c = edit->textCursor();
			c.setPosition(firstNonBlankPos(*doc, targetLn));
			edit->setTextCursor(c);
			clampCursorInNormal(edit);
			commitLastEdit();
			return true;
		}
		discardCurrentCmd();
		return false;
	}

	if( inclusive && p2 < doc->characterCount() && doc->characterAt(p2) != QChar('\n') )
		p2 = stepCharForward(*doc, p2, doc->characterCount());
	if( p2 <= p1 ) {
		discardCurrentCmd();
		return false;
	}

	QString yanked;
	for( TextDocument::pos_t i = p1; i < p2; ++i )
		yanked.append(doc->characterAt(i));
	storeRegister(reg, yanked, false, op != QChar('y'));

	if( op == QChar('y') ) {
		TextCursor c = edit->textCursor();
		c.clearSelection();
		c.setPosition(p1);
		edit->setTextCursor(c);
		discardCurrentCmd();
		return true;
	}
	if( op == QChar('d') ) {
		edit->applyPreviewEdit(static_cast<int>(p1), static_cast<int>(p2), QString());
		clampCursorInNormal(edit);
		commitLastEdit();
		return true;
	}
	if( op == QChar('c') ) {
		if( !m_changeUndoOpen && !m_replayingDot ) {
			doc->undoMgr().openBlock();
			m_changeUndoOpen = true;
		}
		edit->applyPreviewEdit(static_cast<int>(p1), static_cast<int>(p2), QString());
		setMode(ViMode::Insert, edit);
		return true;
	}
	discardCurrentCmd();
	return false;
}

bool ViEngine::doPut(TextEdit *edit, bool before, int count, QChar reg)
{
	QString buf;
	bool linewise = false;
	bool boxwise = false;
	if( !resolveRegister(reg, buf, linewise, &boxwise) || buf.isEmpty() )
		return false;
	TextDocument *doc = edit->document();
	const ViewLineMgr &mgr = doc->lineMgr();
	const TextDocument::pos_t pos = edit->textCursor().position();
	const int ln = mgr.lineAtPos(pos);

	if( boxwise ) {
		TextCursor c = edit->textCursor();
		const TextDocument::pos_t lineEnd = mgr.lineEndPos(ln);
		const TextDocument::pos_t insPos = before ? pos : qMin(stepCharForward(*doc, pos, lineEnd), lineEnd);
		c.setPosition(insPos, TextCursor::MoveAnchor);
		c.pasteBoxOverwrite(buf);
		edit->setTextCursor(c);
		edit->notifyTextChanged();
		return true;
	}

	QString rep;
	rep.reserve(buf.size() * count);
	for( int i = 0; i < count; ++i )
		rep += buf;

	if( linewise ) {
		if( before ) {
			const TextDocument::pos_t insPos = mgr.lineStartPos(ln);
			edit->applyRawEdit(static_cast<int>(insPos), static_cast<int>(insPos), rep);
			doc->undoMgr().setFlag(kUndoFlagLinewise);
			TextCursor c = edit->textCursor();
			c.setPosition(firstNonBlankPos(*doc, ln));
			edit->setTextCursor(c);
		} else {
			const TextDocument::pos_t lineEnd = mgr.lineEndPos(ln);
			const bool atEofWithoutNl = (ln == mgr.lineCount() - 1);
			QString toIns = rep;
			if( !atEofWithoutNl && toIns.endsWith(QChar('\n')) ) toIns.chop(1);
			toIns.prepend(QChar('\n'));
			edit->applyRawEdit(static_cast<int>(lineEnd), static_cast<int>(lineEnd), toIns);
			doc->undoMgr().setFlag(kUndoFlagLinewise);
			const int nextLn = qMin(ln + 1, doc->lineMgr().lineCount() - 1);
			TextCursor c = edit->textCursor();
			c.setPosition(firstNonBlankPos(*doc, nextLn));
			edit->setTextCursor(c);
		}
		return true;
	}

	const TextDocument::pos_t lineEnd = mgr.lineEndPos(ln);
	const TextDocument::pos_t insPos = before ? pos : stepCharForward(*doc, pos, lineEnd);
	edit->applyRawEdit(static_cast<int>(insPos), static_cast<int>(insPos), rep);
	if( !rep.isEmpty() ) {
		TextCursor c = edit->textCursor();
		const TextDocument::pos_t afterEnd = c.position();
		const int afterLn = doc->lineMgr().lineAtPos(afterEnd);
		const TextDocument::pos_t afterLineStart = doc->lineMgr().lineStartPos(afterLn);
		c.setPosition(stepCharBackward(*doc, afterEnd, afterLineStart));
		edit->setTextCursor(c);
	}
	return true;
}

bool ViEngine::executeRegisterMacro(TextEdit *edit, QChar reg, int count)
{
	if( !edit || m_macroDepth >= 32 )
		return false;
	QString macro;
	bool lw = false;
	if( !resolveRegister(reg, macro, lw) || macro.isEmpty() )
		return false;

	const bool isTop = (m_macroDepth == 0);
	if( isTop )
		m_macroSteps = 0;
	++m_macroDepth;
	const bool prevReplaying = m_replayingDot;
	m_replayingDot = true;

	QPointer<TextEdit> editGuard(edit);
	TextDocument *doc = edit->document();
	const bool openedUndo = (isTop && !prevReplaying);
	if( openedUndo )
		doc->undoMgr().openBlock();

	constexpr int kMaxMacroSteps = 100000;
	const int reps = qMax(1, count);
	for( int r = 0; r < reps && m_macroSteps < kMaxMacroSteps; ++r ) {
		for( qsizetype i = 0; i < macro.size() && m_macroSteps < kMaxMacroSteps; ++i ) {
			if( !editGuard )
				return false;
			++m_macroSteps;
			const QChar ch = macro[i];
			const ushort u = ch.unicode();
			if( u == 0x1b ) {
				QKeyEvent ev(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
				editGuard->replayKeyEvent(&ev);
			} else if( u == '\r' || u == '\n' ) {
				if( u == '\r' && i + 1 < macro.size() && macro[i + 1] == QChar('\n') )
					++i;
				QKeyEvent ev(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\n"));
				editGuard->replayKeyEvent(&ev);
			} else if( u == '\t' ) {
				QKeyEvent ev(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier, QStringLiteral("\t"));
				editGuard->replayKeyEvent(&ev);
			} else if( u == '\b' ) {
				QKeyEvent ev(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
				editGuard->replayKeyEvent(&ev);
			} else if( u == 0x7f ) {
				QKeyEvent ev(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
				editGuard->replayKeyEvent(&ev);
			} else if( u >= 0x01 && u <= 0x1a ) {
				QKeyEvent ev(QEvent::KeyPress, Qt::Key_A + (u - 1), Qt::ControlModifier);
				editGuard->replayKeyEvent(&ev);
			} else {
				const int k = (u < 0x80) ? ch.toUpper().unicode() : 0;
				QKeyEvent ev(QEvent::KeyPress, k, Qt::NoModifier, QString(ch));
				editGuard->replayKeyEvent(&ev);
			}
		}
	}

	if( !editGuard )
		return false;
	if( openedUndo )
		editGuard->document()->undoMgr().closeBlock();
	m_replayingDot = prevReplaying;
	--m_macroDepth;
	if( isTop )
		editGuard->notifyTextChanged();
	return true;
}

bool ViEngine::search(TextEdit *edit, const QString &pattern, bool forward, int count)
{
	const QString pat = pattern.isEmpty() ? m_lastSearchPat : pattern;
	if( !edit || pat.isEmpty() )
		return false;
	m_lastSearchPat = pat;
	m_lastSearchForward = forward;
	edit->setSearchHighlight(pat, m_searchIgnoreCase, m_searchRegExp);

	const QString eff = m_searchRegExp ? pat : QRegularExpression::escape(pat);
	const QRegularExpression::PatternOptions opts = m_searchIgnoreCase
		? QRegularExpression::CaseInsensitiveOption : QRegularExpression::NoPatternOption;
	QRegularExpression re(eff, opts);
	if( !re.isValid() )
		re = QRegularExpression(QRegularExpression::escape(pat), opts);

	TextDocument *doc = edit->document();
	const QString fullText = doc->toPlainText();
	if( fullText.isEmpty() )
		return false;

	const TextDocument::pos_t origPos = edit->textCursor().position();
	TextDocument::pos_t cur = origPos;
	bool wrapped = false;
	QVector<qsizetype> bwdMatches;
	if( !forward ) {
		auto it = re.globalMatch(fullText);
		while( it.hasNext() )
			bwdMatches.push_back(it.next().capturedStart());
		if( bwdMatches.isEmpty() ) {
			if( m_cb.showStatus )
				m_cb.showStatus(QStringLiteral("Pattern not found: %1").arg(pat));
			return false;
		}
	}
	for( int k = 0; k < qMax(1, count); ++k ) {
		qsizetype foundPos = -1;
		if( forward ) {
			const qsizetype start = qMin(static_cast<qsizetype>(cur) + 1, fullText.size());
			QRegularExpressionMatch m = re.match(fullText, start);
			if( m.hasMatch() ) {
				foundPos = m.capturedStart();
			} else {
				m = re.match(fullText, 0);
				if( m.hasMatch() ) {
					foundPos = m.capturedStart();
					wrapped = true;
				}
			}
		} else {
			//	後方検索：事前収集済み配列から cur より前の最後のマッチを二分探索で取得
			auto it = std::lower_bound(bwdMatches.begin(), bwdMatches.end(), static_cast<qsizetype>(cur));
			if( it != bwdMatches.begin() ) {
				foundPos = *(it - 1);
			} else {
				foundPos = bwdMatches.last();
				wrapped = true;
			}
		}
		if( foundPos < 0 ) {
			if( m_cb.showStatus )
				m_cb.showStatus(QStringLiteral("Pattern not found: %1").arg(pat));
			return false;
		}
		cur = static_cast<TextDocument::pos_t>(foundPos);
	}

	doc->setMark(QChar('\''), origPos);
	if( doc->lineMgr().unfoldContaining(doc->lineMgr().lineAtPos(cur)) )
		edit->refreshAfterFold();
	if( m_mode == ViMode::Visual || m_mode == ViMode::VisualLine || m_mode == ViMode::VisualBlock ) {
		m_visualCursor = cur;
		syncBlockCursorFromPos(doc, cur);
		updateVisualSelection(edit);
	} else {
		TextCursor c = edit->textCursor();
		c.setPosition(cur);
		edit->setTextCursor(c);
	}
	if( m_cb.showStatus ) {
		m_cb.showStatus(wrapped
			? QStringLiteral("Search wrapped: %1").arg(pat)
			: QStringLiteral("%1%2").arg(forward ? QLatin1Char('/') : QLatin1Char('?')).arg(pat));
	}
	return true;
}

bool ViEngine::previewSearch(TextEdit *edit, const QString &pattern, bool forward, TextDocument::pos_t fromPos)
{
	if( !edit || pattern.isEmpty() )
		return false;
	edit->setSearchHighlight(pattern, m_searchIgnoreCase, m_searchRegExp);

	const QString eff = m_searchRegExp ? pattern : QRegularExpression::escape(pattern);
	const QRegularExpression::PatternOptions opts = m_searchIgnoreCase
		? QRegularExpression::CaseInsensitiveOption : QRegularExpression::NoPatternOption;
	QRegularExpression re(eff, opts);
	if( !re.isValid() )
		re = QRegularExpression(QRegularExpression::escape(pattern), opts);

	TextDocument *doc = edit->document();
	const QString fullText = doc->toPlainText();
	if( fullText.isEmpty() )
		return false;

	const TextDocument::pos_t cur = qBound(static_cast<TextDocument::pos_t>(0), fromPos, doc->characterCount());
	qsizetype foundPos = -1;
	if( forward ) {
		const qsizetype start = qMin(static_cast<qsizetype>(cur) + 1, fullText.size());
		QRegularExpressionMatch m = re.match(fullText, start);
		if( m.hasMatch() ) {
			foundPos = m.capturedStart();
		} else {
			m = re.match(fullText, 0);
			if( m.hasMatch() )
				foundPos = m.capturedStart();
		}
	} else {
		auto it = re.globalMatch(fullText);
		qsizetype lastBefore = -1;
		qsizetype lastAny = -1;
		while( it.hasNext() ) {
			const qsizetype p = it.next().capturedStart();
			if( p < cur ) lastBefore = p;
			lastAny = p;
		}
		foundPos = (lastBefore >= 0) ? lastBefore : lastAny;
	}
	if( foundPos < 0 )
		return false;

	const TextDocument::pos_t target = static_cast<TextDocument::pos_t>(foundPos);
	if( doc->lineMgr().unfoldContaining(doc->lineMgr().lineAtPos(target)) )
		edit->refreshAfterFold();
	if( m_mode == ViMode::Visual || m_mode == ViMode::VisualLine || m_mode == ViMode::VisualBlock ) {
		m_visualCursor = target;
		syncBlockCursorFromPos(doc, target);
		updateVisualSelection(edit);
	} else {
		TextCursor c = edit->textCursor();
		c.setPosition(target);
		edit->setTextCursor(c);
	}
	return true;
}

bool ViEngine::searchNext(TextEdit *edit, bool sameDir, int count)
{
	if( m_lastSearchPat.isEmpty() )
		return false;
	const bool origDir = m_lastSearchForward;
	const bool ok = search(edit, m_lastSearchPat, sameDir ? origDir : !origDir, count);
	m_lastSearchForward = origDir;
	return ok;
}

static QString smartListPrefix(const TextDocument &doc, int ln)
{
	const ViewLineMgr &mgr = doc.lineMgr();
	const LineMgr::LineType lt = mgr.lineType(ln);
	QString lineText = doc.findBlockByNumber(ln).text();
	if( lineText.endsWith(QChar('\n')) ) lineText.chop(1);
	if( lineText.endsWith(QChar('\r')) ) lineText.chop(1);
	qsizetype i = 0;
	while( i < lineText.size() && (lineText[i] == QChar(' ') || lineText[i] == QChar('\t')) )
		++i;
	const QStringView rest = QStringView(lineText).mid(i);
	if( rest.startsWith(u"[]") ) {
		qsizetype afterPos = 2;
		bool validBox = true;
		if( afterPos < rest.size() && rest[afterPos] == QChar('{') ) {
			const qsizetype closeBrace = rest.indexOf(QChar('}'), afterPos + 1);
			if( closeBrace < 0 ) {
				validBox = false;
			} else {
				const QStringView inner = rest.mid(afterPos + 1, closeBrace - (afterPos + 1));
				qsizetype p = 0;
				while( p < inner.size() ) {
					while( p < inner.size() && (inner[p] == QChar(' ') || inner[p] == QChar('\t')) ) ++p;
					if( p >= inner.size() ) break;
					const qsizetype s = p;
					while( p < inner.size() && inner[p] != QChar(' ') && inner[p] != QChar('\t') ) ++p;
					const QStringView tok = inner.mid(s, p - s);
					if( tok != u">" && tok != u"->" && tok != u"<->"
						&& tok.compare(u"round", Qt::CaseInsensitive) != 0
						&& tok.compare(u"left", Qt::CaseInsensitive) != 0
						&& tok.compare(u"center", Qt::CaseInsensitive) != 0
						&& tok.compare(u"right", Qt::CaseInsensitive) != 0
						&& !tok.startsWith(u"bg=", Qt::CaseInsensitive)
						&& !tok.startsWith(u"color=", Qt::CaseInsensitive) ) {
						validBox = false;
						break;
					}
				}
				afterPos = closeBrace + 1;
			}
		}
		if( validBox && (afterPos == rest.size() || rest[afterPos] == QChar(' ') || rest[afterPos] == QChar('\t')) )
			return lineText.left(i) + QStringLiteral("[] ");
	}
	if( lt != LineMgr::LT_LIST && lt != LineMgr::LT_CHECKBOX && lt != LineMgr::LT_NUM_LIST )
		return QString();
	if( lt == LineMgr::LT_NUM_LIST ) {
		qsizetype d = i;
		while( d < lineText.size() && lineText[d] >= QChar('0') && lineText[d] <= QChar('9') )
			++d;
		if( d > i && d + 2 <= lineText.size() && lineText[d] == QChar('.')
			&& (lineText[d + 1] == QChar(' ') || lineText[d + 1] == QChar('\t')) ) {
			return lineText.left(i) + QStringLiteral("1. ");
		}
		return QString();
	}
	const qsizetype markerLen = (lt == LineMgr::LT_CHECKBOX) ? 6 : 2;
	if( i + markerLen <= lineText.size() ) {
		return (lt == LineMgr::LT_CHECKBOX)
			? (lineText.left(i + 2) + QStringLiteral("[ ] "))
			: lineText.left(i + 2);
	}
	return QString();
}

bool ViEngine::handleKeyPress(TextEdit *edit, QKeyEvent *event)
{
	if( !m_enabled || !edit )
		return false;

	struct PendingCmdGuard {
		QPointer<TextEdit> editGuard;
		ViEngine *self;
		QString prev;
		~PendingCmdGuard() {
			if( !editGuard || !self || self->m_replayingDot || self->m_macroDepth > 0 )
				return;
			const QString cur = self->pendingCommandText();
			if( cur != prev && self->m_cb.showPendingCmd )
				self->m_cb.showPendingCmd(cur);
		}
	} pendingGuard{ edit, this, (m_replayingDot || m_macroDepth > 0) ? QString() : pendingCommandText() };

	const int key = event->key();
	const bool ctrl = (event->modifiers() & Qt::ControlModifier) != 0;
	const bool alt = (event->modifiers() & Qt::AltModifier) != 0;
	const QString txt = event->text();
	const QChar ch = !txt.isEmpty() ? txt[0] : QChar();

	//	Insert / Replace モード
	if( m_mode == ViMode::Insert || m_mode == ViMode::Replace ) {
		if( key == Qt::Key_Escape || (ctrl && key == Qt::Key_BracketLeft) ) {
			if( m_mode == ViMode::Insert && m_insertRepeatCount > 1 && !m_insertSessionKeys.isEmpty() ) {
				const int extra = m_insertRepeatCount - 1;
				const QVector<RecordedKey> sesKeys = m_insertSessionKeys;
				m_insertRepeatCount = 1;
				m_insertSessionKeys.clear();
				const bool prevRec = m_recordingInsert;
				m_recordingInsert = false;
				bool hadImeRepeat = false;
				for( int r = 0; r < extra; ++r ) {
					for( const RecordedKey &rk : sesKeys ) {
						if( rk.isImeCommit ) {
							TextCursor tc = edit->textCursor();
							tc.insertText(rk.text);
							edit->setTextCursor(tc);
							hadImeRepeat = true;
						} else {
							QKeyEvent rev(QEvent::KeyPress, rk.key, rk.modifiers, rk.text);
							edit->replayKeyEvent(&rev);
						}
					}
				}
				m_recordingInsert = prevRec;
				if( hadImeRepeat )
					edit->notifyTextChanged();
			}
			if( !m_replayingDot && m_recordingInsert ) {
				if( !m_imeImplicitInsert || m_curCmdKeys.size() > 1 ) {
					m_curCmdKeys.push_back({Qt::Key_Escape, Qt::NoModifier, QString(), false});
					m_lastEditKeys = m_curCmdKeys;
				}
				m_recordingInsert = false;
				m_imeImplicitInsert = false;
				m_curCmdKeys.clear();
			}
			const bool wasInsert = (m_mode == ViMode::Insert);
			TextCursor c = edit->textCursor();
			if( wasInsert && m_blockInsertActive ) {
				m_blockInsertActive = false;
				const QVector<BlockInsertTarget> targets = std::move(m_blockInsertTargets);
				m_blockInsertTargets.clear();
				TextDocument *doc = edit->document();
				const TextDocument::pos_t endPos = c.position();
				if( endPos > m_blockInsertStartPos
					&& doc->lineMgr().lineAtPos(endPos) == m_blockInsertTopLn ) {
					QString inserted;
					inserted.reserve(static_cast<qsizetype>(endPos - m_blockInsertStartPos));
					for( TextDocument::pos_t p = m_blockInsertStartPos; p < endPos; ++p )
						inserted.append(doc->characterAt(p));
					for( int ti = static_cast<int>(targets.size()) - 1; ti >= 0; --ti ) {
						const BlockInsertTarget &t = targets[ti];
						while( doc->lineMgr().lineCount() <= t.ln )
							doc->insert(doc->characterCount(), QStringLiteral("\n"));
						const ViewLineMgr &lmgr = doc->lineMgr();
						const TextDocument::pos_t ls = lmgr.lineStartPos(t.ln);
						const TextDocument::pos_t le = lmgr.lineEndPos(t.ln);
						TextDocument::pos_t insPos = ls + t.charOff;
						if( t.ln == m_blockInsertTopLn )
							insPos += static_cast<TextDocument::pos_t>(inserted.size());
						insPos = qBound(ls, insPos, le);
						QString toIns;
						if( t.padSpaces > 0 )
							toIns.append(QString(t.padSpaces, QChar(' ')));
						toIns.append(inserted);
						doc->insert(insPos, toIns);
					}
					edit->notifyTextChanged();
				}
				doc->setMark(QChar('^'), m_blockInsertStartPos);
				c.setPosition(m_blockInsertStartPos);
				edit->setTextCursor(c);
				setMode(ViMode::Normal, edit);
				return true;
			}
			if( wasInsert && m_autoListPrefixActive ) {
				m_autoListPrefixActive = false;
				TextDocument *doc = edit->document();
				if( c.position() == m_autoListPrefixEnd
					&& m_autoListPrefixEnd > m_autoListPrefixStart
					&& m_autoListPrefixEnd <= doc->characterCount() ) {
					edit->applyRawEdit(static_cast<int>(m_autoListPrefixStart), static_cast<int>(m_autoListPrefixEnd), QString());
					c = edit->textCursor();
				}
			}
			if( wasInsert )
				edit->document()->setMark(QChar('^'), c.position());
			const int ln = edit->document()->lineMgr().lineAtPos(c.position());
			const TextDocument::pos_t lineStart = edit->document()->lineMgr().lineStartPos(ln);
			if( wasInsert && c.position() > lineStart )
				c.setPosition(stepCharBackward(*edit->document(), c.position(), lineStart));
			edit->setTextCursor(c);
			setMode(ViMode::Normal, edit);
			return true;
		}
		if( key != Qt::Key_Shift && key != Qt::Key_Control && key != Qt::Key_Alt && key != Qt::Key_Meta ) {
			m_autoListPrefixActive = false;
			if( m_mode == ViMode::Insert )
				m_insertSessionKeys.push_back({key, event->modifiers(), txt, false});
			if( !m_replayingDot && m_recordingInsert )
				m_curCmdKeys.push_back({key, event->modifiers(), txt, false});
		}
		if( m_mode == ViMode::Replace && !ctrl && !alt && !txt.isEmpty() && ch >= QChar(0x20) && ch != QChar(0x7f) ) {
			TextDocument *doc = edit->document();
			const TextDocument::pos_t pos = edit->textCursor().position();
			const int ln = doc->lineMgr().lineAtPos(pos);
			const TextDocument::pos_t lineEnd = doc->lineMgr().lineEndPos(ln);
			const TextDocument::pos_t delEnd = (pos < lineEnd) ? stepCharForward(*doc, pos, lineEnd) : pos;
			doc->replace(pos, delEnd, txt);
			TextCursor c = edit->textCursor();
			c.setPosition(pos + static_cast<TextDocument::pos_t>(txt.size()));
			edit->setTextCursor(c);
			edit->notifyTextChanged();
			return true;
		}
		return false;	//	Insert の通常入力は TextEdit へ任せる
	}

	//	Normal / Visual / VisualLine モード
	if( key == Qt::Key_Escape || (ctrl && key == Qt::Key_BracketLeft) ) {
		resetPending();
		discardCurrentCmd();
		if( m_mode != ViMode::Normal )
			setMode(ViMode::Normal, edit);
		else {
			TextCursor c = edit->textCursor();
			if( c.hasSelection() ) {
				c.clearSelection();
				edit->setTextCursor(c);
			}
			notifyMode(edit);
		}
		return true;
	}

	//	単独修飾キーは無視
	if( key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt || key == Qt::Key_Meta )
		return true;

	//	罫線モード（gl/gL）：Ctrl+上下左右で罫線描画、Shift+上下左右（および Ctrl+Shift+上下左右）で罫線消去
	if( m_mode == ViMode::Keisen && !alt
		&& (key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up || key == Qt::Key_Down) ) {
		const bool shift = (event->modifiers() & Qt::ShiftModifier) != 0;
		if( ctrl || shift ) {
			const bool erase = shift;
			const int cnt = effectiveCount();
			resetPending();
			discardCurrentCmd();
			TextDocument *doc = edit->document();
			if( cnt > 1 )
				doc->undoMgr().openBlock();
			for( int i = 0; i < cnt; ++i ) {
				if( key == Qt::Key_Left )       edit->keisenLeft(erase, m_keisenThick);
				else if( key == Qt::Key_Right ) edit->keisenRight(erase, m_keisenThick);
				else if( key == Qt::Key_Up )    edit->keisenUp(erase, m_keisenThick);
				else if( key == Qt::Key_Down )  edit->keisenDown(erase, m_keisenThick);
			}
			if( cnt > 1 ) {
				doc->undoMgr().closeBlock();
				doc->undoMgr().prohibitMergeUndo();
			}
			return true;
		}
	}

	//	Ctrl+C / Ctrl+V / Ctrl+S / Ctrl+O / Ctrl+T / Ctrl+W / F8 等のメニューショートカットは邪魔しない
	if( ctrl && !alt ) {
		if( (key == Qt::Key_Delete || key == Qt::Key_Backspace)
			&& (m_mode == ViMode::VisualBlock
				|| ((m_mode == ViMode::Normal || m_mode == ViMode::Keisen) && edit->textCursor().isBoxSelection())) ) {
			TextCursor cur = edit->textCursor();
			const QChar reg = m_register;
			const QString yanked = cur.selectedText();
			const bool wasVisualBlock = (m_mode == ViMode::VisualBlock);
			if( wasVisualBlock ) {
				m_lastVisualMode = m_mode;
				m_lastVisualAnchor = m_visualAnchor;
				m_lastVisualCursor = m_visualCursor;
				m_lastBlockAnchorVL = m_blockAnchorVL;
				m_lastBlockAnchorCol = m_blockAnchorCol;
				m_lastBlockCursorVL = m_blockCursorVL;
				m_lastBlockCursorCol = m_blockCursorCol;
				m_mode = ViMode::Normal;
			}
			resetPending();
			storeRegister(reg, yanked, false, true, true);
			cur.removeSelectedText();
			edit->setTextCursor(cur);
			clampCursorInNormal(edit);
			edit->notifyTextChanged();
			if( wasVisualBlock )
				notifyMode(edit);
			discardCurrentCmd();
			return true;
		}
		if( key == Qt::Key_R ) {
			resetPending();
			discardCurrentCmd();
			edit->redo();
			clampCursorInNormal(edit);
			return true;
		}
		if( key == Qt::Key_F || key == Qt::Key_B || key == Qt::Key_D || key == Qt::Key_U ) {
			const int cnt = effectiveCount();
			const int page = qMax(1, edit->visibleLineCount());
			const int step = (key == Qt::Key_D || key == Qt::Key_U) ? qMax(1, page / 2) : page;
			const int dir = (key == Qt::Key_F || key == Qt::Key_D) ? 1 : -1;
			TextDocument *doc = edit->document();
			const ViewLineMgr &mgr = doc->lineMgr();
			if( QScrollBar *vbar = edit->verticalScrollBar() ) {
				const int newTop = qBound(0, vbar->value() + dir * step * cnt, vbar->maximum());
				vbar->setValue(newTop);
				const int maxDispRow = qMax(0, edit->totalDisplayRows() - 1);
				const int curDispRow = edit->displayRowForViewLine(mgr.viewLineAtPos(edit->textCursor().position()));
				const int targetDispRow = (key == Qt::Key_F || key == Qt::Key_B)
					? qBound(0, (dir > 0 ? newTop : newTop + page - 1), maxDispRow)
					: qBound(0, curDispRow + dir * step * cnt, maxDispRow);
				const int targetVLine = qBound(0, edit->viewLineForDisplayRow(targetDispRow), qMax(0, mgr.viewLineCount() - 1));
				const int targetLn = mgr.viewLineToLine(targetVLine);
				const TextDocument::pos_t target = firstNonBlankPos(*doc, targetLn);
				if( m_mode == ViMode::Visual || m_mode == ViMode::VisualLine || m_mode == ViMode::VisualBlock ) {
					m_visualCursor = target;
					syncBlockCursorFromPos(doc, target);
					updateVisualSelection(edit);
				} else {
					TextCursor c = edit->textCursor();
					c.setPosition(target);
					edit->setTextCursor(c);
				}
				vbar->setValue(newTop);
				resetPending();
				discardCurrentCmd();
				return true;
			}
		}
		return false;
	}

	//	Normal / Keisen モードの矢印キー・PageUp/PageDown（修飾なし / Shift 付き）は TextEdit 標準の通常移動へ委譲（行頭 ← での折り畳みも行わない）
	if( (m_mode == ViMode::Normal || m_mode == ViMode::Keisen) && !ctrl && !alt
		&& (key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up || key == Qt::Key_Down
			|| key == Qt::Key_PageUp || key == Qt::Key_PageDown) ) {
		resetPending();
		discardCurrentCmd();
		return false;
	}

	//	Visual / VisualLine / VisualBlock モードの PageUp / PageDown：1ページスクロール＋カーソル1ページ移動で選択範囲を拡張
	if( (m_mode == ViMode::Visual || m_mode == ViMode::VisualLine || m_mode == ViMode::VisualBlock) && !ctrl && !alt
		&& (event->modifiers() & Qt::ShiftModifier) == 0
		&& (key == Qt::Key_PageUp || key == Qt::Key_PageDown) ) {
		const int page = qMax(1, edit->visibleLineCount());
		const int step = (key == Qt::Key_PageDown) ? page : -page;
		TextDocument *doc = edit->document();
		const ViewLineMgr &mgr = doc->lineMgr();
		if( mgr.viewLineCount() > 0 ) {
			if( QScrollBar *vbar = edit->verticalScrollBar() )
				vbar->setValue(qBound(vbar->minimum(), vbar->value() + step, vbar->maximum()));
			const int cv = mgr.viewLineAtPos(m_visualCursor);
			const int targetVL = qBound(0, cv + step, mgr.viewLineCount() - 1);
			m_visualCursor = mgr.viewLineStartPos(targetVL);
			syncBlockCursorFromPos(doc, m_visualCursor);
			updateVisualSelection(edit);
		}
		resetPending();
		discardCurrentCmd();
		return true;
	}

	//	Shift + Home / End / PageUp / PageDown（および Visual モードの Shift + 矢印）は TextEdit 標準の範囲選択へ委譲
	if( (event->modifiers() & Qt::ShiftModifier) != 0 && !alt
		&& (key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up || key == Qt::Key_Down
			|| key == Qt::Key_Home || key == Qt::Key_End || key == Qt::Key_PageUp || key == Qt::Key_PageDown) ) {
		resetPending();
		discardCurrentCmd();
		return false;
	}

	//	Visual モードの矢印キー等を h/j/k/l にマップ
	QChar effCh = ch;
	if( key == Qt::Key_Left ) effCh = QChar('h');
	else if( key == Qt::Key_Right ) effCh = QChar('l');
	else if( key == Qt::Key_Up ) effCh = QChar('k');
	else if( key == Qt::Key_Down ) effCh = QChar('j');
	else if( key == Qt::Key_Home ) effCh = QChar('0');
	else if( key == Qt::Key_End ) effCh = QChar('$');
	else if( key == Qt::Key_Return || key == Qt::Key_Enter ) effCh = QChar('+');
	else if( key == Qt::Key_Backspace ) effCh = QChar('h');
	else if( key == Qt::Key_Delete ) effCh = QChar('x');

	//	Normal / Keisen モードでのキーシーケンス記録（'.' 自体は記録しない）
	if( !m_replayingDot && (m_mode == ViMode::Normal || m_mode == ViMode::Keisen)
		&& !(effCh == QChar('.') && m_prefix.isNull() && m_operator.isNull()) ) {
		m_curCmdKeys.push_back({key, event->modifiers(), txt, false});
	}

	//	プレフィックス待ち（" / r / f / F / t / T / g / [ / ] / z / Z）
	if( !m_prefix.isNull() ) {
		const QChar pref = m_prefix;
		if( pref == QChar('"') ) {
			m_prefix = QChar();
			const bool validReg = (ch == QChar('"') || ch == QChar('_') || ch == QChar('+') || ch == QChar('*')
				|| (ch >= QChar('a') && ch <= QChar('z'))
				|| (ch >= QChar('A') && ch <= QChar('Z'))
				|| (ch >= QChar('0') && ch <= QChar('9')));
			if( validReg ) {
				m_register = ch;
			} else {
				resetPending();
				discardCurrentCmd();
			}
			return true;
		}
		const bool hasCount = (m_repeatCount > 0 || m_opCount > 1);
		const int cnt = effectiveCount();
		const QChar op = m_operator;
		const QChar reg = m_register;
		resetPending();

		if( pref == QChar('@') ) {
			QChar targetReg = ch;
			if( targetReg == QChar('@') )
				targetReg = m_lastMacroReg;
			const bool validReg = (targetReg == QChar('"') || targetReg == QChar('+') || targetReg == QChar('*')
				|| (targetReg >= QChar('a') && targetReg <= QChar('z'))
				|| (targetReg >= QChar('A') && targetReg <= QChar('Z'))
				|| (targetReg >= QChar('0') && targetReg <= QChar('9')));
			if( validReg && !targetReg.isNull() ) {
				m_lastMacroReg = targetReg;
				if( executeRegisterMacro(edit, targetReg, cnt) )
					commitLastEdit();
				else
					discardCurrentCmd();
			} else {
				discardCurrentCmd();
			}
			return true;
		}

		if( pref == QChar('i') || pref == QChar('a') ) {
			const bool inner = (pref == QChar('i'));
			TextDocument *doc = edit->document();
			const TextDocument::pos_t curPos = (m_mode == ViMode::Visual || m_mode == ViMode::VisualLine)
				? m_visualCursor : edit->textCursor().position();
			TextDocument::pos_t objStart = 0, objEnd = 0;
			bool objLinewise = false;
			if( !ch.isNull() && computeTextObject(*doc, curPos, inner, ch, cnt, objStart, objEnd, objLinewise) ) {
				if( !op.isNull() ) {
					if( !objLinewise && op == QChar('c') && objStart == objEnd ) {
						//	空の括弧・クォート（() / ""）での ci( / ci" は内側へカーソルを置いて Insert 開始
						if( !m_changeUndoOpen && !m_replayingDot ) {
							doc->undoMgr().openBlock();
							m_changeUndoOpen = true;
						}
						TextCursor c = edit->textCursor();
						c.setPosition(objStart);
						edit->setTextCursor(c);
						setMode(ViMode::Insert, edit);
						return true;
					}
					applyOperatorRange(edit, op, objStart, objEnd, objLinewise, false, reg);
					return true;
				} else if( m_mode == ViMode::Visual || m_mode == ViMode::VisualLine ) {
					if( objLinewise ) {
						m_mode = ViMode::VisualLine;
						m_visualAnchor = objStart;
						m_visualCursor = objEnd;
						updateVisualSelection(edit);
						notifyMode(edit);
					} else if( objEnd > objStart ) {
						m_mode = ViMode::Visual;
						m_visualAnchor = objStart;
						m_visualCursor = objEnd - 1;
						updateVisualSelection(edit);
						notifyMode(edit);
					}
					discardCurrentCmd();
					return true;
				}
			}
			discardCurrentCmd();
			return true;
		}
		if( pref == QChar('m') ) {
			if( ch >= QChar('a') && ch <= QChar('z') )
				edit->document()->setMark(ch, edit->textCursor().position());
			discardCurrentCmd();
			return true;
		}
		if( pref == QChar('\'') || pref == QChar('`') ) {
			const bool linewise = (pref == QChar('\''));
			const QChar markKey = (ch == QChar('\'') || ch == QChar('`')) ? QChar('\'') : ch;
			TextDocument *doc = edit->document();
			const TextDocument::pos_t mp = doc->markPos(markKey);
			if( mp >= 0 ) {
				const ViewLineMgr &mgr = doc->lineMgr();
				const TextDocument::pos_t curPos = (m_mode == ViMode::Visual || m_mode == ViMode::VisualLine || m_mode == ViMode::VisualBlock)
					? m_visualCursor : edit->textCursor().position();
				const int targetLn = mgr.lineAtPos(mp);
				TextDocument::pos_t target = linewise ? firstNonBlankPos(*doc, targetLn) : mp;
				if( !linewise && op.isNull() ) {
					const TextDocument::pos_t ls = mgr.lineStartPos(targetLn);
					const TextDocument::pos_t le = mgr.lineEndPos(targetLn);
					if( target > ls && target >= le )
						target = le - 1;
				}
				if( !op.isNull() ) {
					applyOperatorRange(edit, op, curPos, target, linewise, false, reg);
				} else {
					doc->setMark(QChar('\''), curPos);
					if( doc->lineMgr().unfoldContaining(targetLn) )
						edit->refreshAfterFold();
					if( m_mode == ViMode::Visual || m_mode == ViMode::VisualLine || m_mode == ViMode::VisualBlock ) {
						m_visualCursor = target;
						syncBlockCursorFromPos(doc, target);
						updateVisualSelection(edit);
					} else {
						TextCursor c = edit->textCursor();
						c.setPosition(target);
						edit->setTextCursor(c);
					}
				}
			}
			discardCurrentCmd();
			return true;
		}
		if( pref == QChar('r') ) {
			const bool isEnter = (key == Qt::Key_Return || key == Qt::Key_Enter || ch == QChar('\n'));
			if( isEnter || (!ch.isNull() && ch >= QChar(0x20) && ch != QChar(0x7f)) ) {
				TextDocument *doc = edit->document();
				const TextDocument::pos_t pos = edit->textCursor().position();
				const int ln = doc->lineMgr().lineAtPos(pos);
				const TextDocument::pos_t lineEnd = doc->lineMgr().lineEndPos(ln);
				TextDocument::pos_t delEnd = pos;
				int stepped = 0;
				while( stepped < cnt && delEnd < lineEnd ) {
					delEnd = stepCharForward(*doc, delEnd, lineEnd);
					++stepped;
				}
				if( stepped == cnt ) {
					if( isEnter ) {
						edit->applyRawEdit(static_cast<int>(pos), static_cast<int>(delEnd), QStringLiteral("\n"));
						TextCursor c = edit->textCursor();
						c.setPosition(firstNonBlankPos(*doc, qMin(ln + 1, doc->lineMgr().lineCount() - 1)));
						edit->setTextCursor(c);
					} else {
						const QString replUnit = !txt.isEmpty() ? txt : QString(ch);
						QString repl;
						repl.reserve(replUnit.size() * cnt);
						for( int k = 0; k < cnt; ++k ) repl += replUnit;
						edit->applyRawEdit(static_cast<int>(pos), static_cast<int>(delEnd), repl);
						TextCursor c = edit->textCursor();
						const TextDocument::pos_t afterEnd = c.position();
						const int afterLn = doc->lineMgr().lineAtPos(afterEnd);
						c.setPosition(stepCharBackward(*doc, afterEnd, doc->lineMgr().lineStartPos(afterLn)));
						edit->setTextCursor(c);
					}
					commitLastEdit();
					return true;
				}
			}
			discardCurrentCmd();
			return true;
		}
		if( pref == QChar('f') || pref == QChar('F') || pref == QChar('t') || pref == QChar('T') ) {
			if( !ch.isNull() ) {
				m_lastFindCmd = pref;
				m_lastFindChar = ch;
				TextDocument::pos_t target = 0;
				bool lw = false, inc = false;
				if( computeMotionTarget(edit, pref, false, cnt, !op.isNull(), op, target, lw, inc) ) {
					if( !op.isNull() ) {
						applyOperatorRange(edit, op, edit->textCursor().position(), target, lw, inc, reg);
					} else if( m_mode == ViMode::Visual || m_mode == ViMode::VisualLine || m_mode == ViMode::VisualBlock ) {
						m_visualCursor = target;
						syncBlockCursorFromPos(edit->document(), target);
						updateVisualSelection(edit);
					} else {
						TextCursor c = edit->textCursor();
						c.setPosition(target);
						edit->setTextCursor(c);
					}
				}
			}
			discardCurrentCmd();
			return true;
		}
		if( pref == QChar('g') ) {
			if( effCh == QChar('g') ) {
				TextDocument *doc = edit->document();
				int effLines = doc->lineMgr().lineCount();
				if( effLines > 1 && doc->lineMgr().lineLength(effLines - 1) == 0 )
					--effLines;
				const int targetLn = qBound(0, cnt - 1, effLines - 1);
				const TextDocument::pos_t target = firstNonBlankPos(*doc, targetLn);
				m_preferredCol = -1;
				if( !op.isNull() ) {
					applyOperatorRange(edit, op, edit->textCursor().position(), target, true, false, reg);
				} else {
					if( doc->lineMgr().unfoldContaining(targetLn) )
						edit->refreshAfterFold();
					if( m_mode == ViMode::Visual || m_mode == ViMode::VisualLine || m_mode == ViMode::VisualBlock ) {
						doc->setMark(QChar('\''), m_visualCursor);
						m_visualCursor = target;
						syncBlockCursorFromPos(doc, target);
						updateVisualSelection(edit);
					} else {
						doc->setMark(QChar('\''), edit->textCursor().position());
						TextCursor c = edit->textCursor();
						c.setPosition(target);
						edit->setTextCursor(c);
					}
				}
			} else if( effCh == QChar('j') || effCh == QChar('k')
				|| effCh == QChar('0') || effCh == QChar('^') || effCh == QChar('$') ) {
				TextDocument *doc = edit->document();
				const ViewLineMgr &mgr = doc->lineMgr();
				const int totalVLines = mgr.viewLineCount();
				if( totalVLines > 0 ) {
					int effVLines = totalVLines;
					if( mgr.lineCount() > 1 && mgr.lineLength(mgr.lineCount() - 1) == 0 && effVLines > 1 )
						--effVLines;
					const TextDocument::pos_t curPos = (m_mode == ViMode::Visual || m_mode == ViMode::VisualLine || m_mode == ViMode::VisualBlock)
						? m_visualCursor : edit->textCursor().position();
					const int curVl = qBound(0, mgr.viewLineAtPos(curPos), effVLines - 1);
					TextDocument::pos_t target = curPos;
					bool ok = true;

					if( effCh == QChar('j') || effCh == QChar('k') ) {
						const int curCol = mgr.viewLineColumnAtPos(curPos);
						if( op.isNull() && m_preferredCol < 0 )
							m_preferredCol = curCol;
						const int wantCol = op.isNull() ? m_preferredCol : curCol;
						const int targetVl = (effCh == QChar('j'))
							? qMin(effVLines - 1, curVl + cnt)
							: qMax(0, curVl - cnt);
						if( !op.isNull() && targetVl == curVl ) {
							ok = false;
						} else {
							const TextDocument::pos_t vs = mgr.viewLineStartPos(targetVl);
							const TextDocument::pos_t ve = vs + mgr.viewLineLength(targetVl);
							if( ve <= vs ) {
								target = vs;
							} else if( wantCol == INT_MAX ) {
								target = stepCharBackward(*doc, ve, vs);
							} else {
								TextDocument::pos_t p = vs;
								int acc = 0;
								while( p < ve ) {
									const TextDocument::pos_t nxt = stepCharForward(*doc, p, ve);
									const int w = (nxt - p == 2) ? 2 : mgr.charWidth(doc->characterAt(p), acc);
									if( acc + w > wantCol )
										break;
									acc += w;
									p = nxt;
								}
								if( p >= ve )
									p = stepCharBackward(*doc, ve, vs);
								target = p;
							}
						}
					} else if( effCh == QChar('0') ) {
						m_preferredCol = -1;
						target = mgr.viewLineStartPos(curVl);
					} else if( effCh == QChar('^') ) {
						m_preferredCol = -1;
						const TextDocument::pos_t vs = mgr.viewLineStartPos(curVl);
						const TextDocument::pos_t ve = vs + mgr.viewLineLength(curVl);
						TextDocument::pos_t p = vs;
						while( p < ve && (doc->characterAt(p) == QChar(' ') || doc->characterAt(p) == QChar('\t')) )
							++p;
						if( op.isNull() && p >= ve && ve > vs )
							p = stepCharBackward(*doc, ve, vs);
						target = p;
					} else {	//	g$
						const int targetVl = qMin(effVLines - 1, curVl + cnt - 1);
						const TextDocument::pos_t vs = mgr.viewLineStartPos(targetVl);
						const TextDocument::pos_t ve = vs + mgr.viewLineLength(targetVl);
						if( !op.isNull() ) {
							target = ve;
						} else {
							target = (ve > vs) ? stepCharBackward(*doc, ve, vs) : vs;
							m_preferredCol = INT_MAX;
						}
					}

					if( ok ) {
						if( !op.isNull() ) {
							applyOperatorRange(edit, op, curPos, target, false, false, reg);
						} else if( m_mode == ViMode::Visual || m_mode == ViMode::VisualLine || m_mode == ViMode::VisualBlock ) {
							m_visualCursor = target;
							syncBlockCursorFromPos(doc, target);
							updateVisualSelection(edit);
						} else {
							TextCursor c = edit->textCursor();
							c.setPosition(target);
							edit->setTextCursor(c);
						}
					}
				}
			} else if( effCh == QChar('J') && op.isNull() ) {
				TextDocument *doc = edit->document();
				int effLines = doc->lineMgr().lineCount();
				if( effLines > 1 && doc->lineMgr().lineLength(effLines - 1) == 0 )
					--effLines;
				int joins = qMax(1, cnt - (cnt > 1 ? 1 : 0));
				if( m_mode == ViMode::Visual || m_mode == ViMode::VisualLine ) {
					m_lastVisualMode = m_mode;
					m_lastVisualAnchor = m_visualAnchor;
					m_lastVisualCursor = m_visualCursor;
					const TextCursor vc = edit->textCursor();
					const int l1 = doc->lineMgr().lineAtPos(vc.selectionStart());
					const TextDocument::pos_t selEnd = vc.selectionEnd();
					const int l2 = doc->lineMgr().lineAtPos(selEnd > vc.selectionStart() ? selEnd - 1 : selEnd);
					joins = qMax(1, l2 - l1);
					m_mode = ViMode::Normal;
					TextCursor c = edit->textCursor();
					c.clearSelection();
					c.setPosition(doc->lineMgr().lineStartPos(l1));
					edit->setTextCursor(c);
					notifyMode(edit);
				}
				TextDocument::pos_t firstJoinPos = -1;
				doc->undoMgr().openBlock();
				for( int j = 0; j < joins; ++j ) {
					const int ln = doc->lineMgr().lineAtPos(edit->textCursor().position());
					if( ln + 1 >= effLines ) break;
					const TextDocument::pos_t nlPos = doc->lineMgr().lineEndPos(ln);
					const TextDocument::pos_t nextStart = doc->lineMgr().lineStartPos(ln + 1);
					if( nextStart <= nlPos ) break;
					edit->applyPreviewEdit(static_cast<int>(nlPos), static_cast<int>(nextStart), QString());
					--effLines;
					if( firstJoinPos < 0 )
						firstJoinPos = nlPos;
					TextCursor c = edit->textCursor();
					c.setPosition(firstJoinPos);
					edit->setTextCursor(c);
				}
				doc->undoMgr().closeBlock();
				clampCursorInNormal(edit);
				if( firstJoinPos >= 0 )
					commitLastEdit();
				else
					discardCurrentCmd();
				return true;
			} else if( (effCh == QChar('t') || effCh == QChar('T')) && op.isNull() ) {
				if( m_cb.switchTab ) {
					if( effCh == QChar('t') ) {
						if( hasCount )
							m_cb.switchTab(0, cnt - 1);
						else
							m_cb.switchTab(1, -1);
					} else {
						m_cb.switchTab(-cnt, -1);
					}
				}
			} else if( effCh == QChar('v') && op.isNull() ) {
				if( (m_lastVisualMode == ViMode::Visual || m_lastVisualMode == ViMode::VisualLine || m_lastVisualMode == ViMode::VisualBlock)
					&& m_lastVisualAnchor >= 0 && m_lastVisualCursor >= 0 ) {
					TextDocument *doc = edit->document();
					const TextDocument::pos_t maxPos = qMax(static_cast<TextDocument::pos_t>(0), doc->characterCount() - 1);
					const ViMode nextMode = m_lastVisualMode;
					const TextDocument::pos_t nextAnchor = qBound(static_cast<TextDocument::pos_t>(0), m_lastVisualAnchor, maxPos);
					const TextDocument::pos_t nextCursor = qBound(static_cast<TextDocument::pos_t>(0), m_lastVisualCursor, maxPos);
					const int nextBlockAnchorVL = m_lastBlockAnchorVL;
					const int nextBlockAnchorCol = m_lastBlockAnchorCol;
					const int nextBlockCursorVL = m_lastBlockCursorVL;
					const int nextBlockCursorCol = m_lastBlockCursorCol;
					if( m_mode == ViMode::Visual || m_mode == ViMode::VisualLine || m_mode == ViMode::VisualBlock ) {
						m_lastVisualMode = m_mode;
						m_lastVisualAnchor = m_visualAnchor;
						m_lastVisualCursor = m_visualCursor;
						if( m_mode == ViMode::VisualBlock ) {
							m_lastBlockAnchorVL = m_blockAnchorVL;
							m_lastBlockAnchorCol = m_blockAnchorCol;
							m_lastBlockCursorVL = m_blockCursorVL;
							m_lastBlockCursorCol = m_blockCursorCol;
						}
					}
					m_mode = nextMode;
					m_visualAnchor = nextAnchor;
					m_visualCursor = nextCursor;
					if( nextMode == ViMode::VisualBlock ) {
						m_blockAnchorVL = nextBlockAnchorVL;
						m_blockAnchorCol = nextBlockAnchorCol;
						m_blockCursorVL = nextBlockCursorVL;
						m_blockCursorCol = nextBlockCursorCol;
					}
					updateVisualSelection(edit);
					notifyMode(edit);
				}
			} else if( effCh == QChar('i') && op.isNull()
				&& (m_mode == ViMode::Normal || m_mode == ViMode::Keisen) ) {
				TextDocument *doc = edit->document();
				const TextDocument::pos_t ip = doc->markPos(QChar('^'));
				if( ip >= 0 ) {
					const int targetLn = doc->lineMgr().lineAtPos(ip);
					if( doc->lineMgr().unfoldContaining(targetLn) )
						edit->refreshAfterFold();
					TextCursor c = edit->textCursor();
					c.setPosition(ip);
					edit->setTextCursor(c);
				}
				m_insertRepeatCount = cnt;
				setMode(ViMode::Insert, edit);
				return true;
			} else if( effCh == QChar('f') && op.isNull() ) {
				const TextDocument *doc = edit->document();
				const TextDocument::pos_t curPos = edit->textCursor().position();
				const QString path = extractFilePathAtCursor(*doc, curPos);
				if( !path.isEmpty() && m_cb.openFile )
					m_cb.openFile(path);
				else if( m_cb.showStatus )
					m_cb.showStatus(QStringLiteral("No file name under cursor"));
			} else if( effCh == QChar('b') && op.isNull() ) {
				if( m_mode == ViMode::VisualBlock ) {
					setMode(ViMode::Normal, edit);
				} else if( m_mode == ViMode::Visual || m_mode == ViMode::VisualLine ) {
					const ViewLineMgr &mgr = edit->document()->lineMgr();
					m_blockAnchorVL = mgr.viewLineAtPos(m_visualAnchor);
					m_blockAnchorCol = mgr.viewLineColumnAtPos(m_visualAnchor);
					m_blockCursorVL = mgr.viewLineAtPos(m_visualCursor);
					m_blockCursorCol = mgr.viewLineColumnAtPos(m_visualCursor);
					m_mode = ViMode::VisualBlock;
					updateVisualSelection(edit);
					notifyMode(edit);
				} else if( m_mode == ViMode::Normal || m_mode == ViMode::Keisen ) {
					setMode(ViMode::VisualBlock, edit);
				}
			} else if( (effCh == QChar('l') || effCh == QChar('L')) && op.isNull()
				&& (m_mode == ViMode::Normal || m_mode == ViMode::Keisen) ) {
				m_keisenThick = (effCh == QChar('L'));
				setMode(ViMode::Keisen, edit);
			}
			discardCurrentCmd();
			return true;
		}
		if( pref == QChar('[') || pref == QChar(']') ) {
			if( effCh == pref ) {
				TextDocument *doc = edit->document();
				const ViewLineMgr &mgr = doc->lineMgr();
				const int totalLines = mgr.lineCount();
				const int curLn = mgr.lineAtPos(edit->textCursor().position());
				int targetLn = curLn;
				const int step = (pref == QChar(']')) ? 1 : -1;
				int found = 0;
				for( int ln = curLn + step; ln >= 0 && ln < totalLines; ln += step ) {
					if( mgr.lineType(ln) == LineMgr::LT_HEADING ) {
						targetLn = ln;
						if( ++found >= cnt ) break;
					}
				}
				if( targetLn != curLn ) {
					const TextDocument::pos_t target = mgr.lineStartPos(targetLn);
					if( !op.isNull() ) {
						applyOperatorRange(edit, op, edit->textCursor().position(), target, true, false, reg);
					} else {
						if( doc->lineMgr().unfoldContaining(targetLn) )
							edit->refreshAfterFold();
						if( m_mode == ViMode::VisualBlock ) {
							m_visualCursor = target;
							syncBlockCursorFromPos(doc, target);
							updateVisualSelection(edit);
						} else if( m_mode == ViMode::Visual || m_mode == ViMode::VisualLine ) {
							m_visualCursor = target;
							updateVisualSelection(edit);
						} else {
							TextCursor c = edit->textCursor();
							c.setPosition(target);
							edit->setTextCursor(c);
						}
					}
				}
			} else if( effCh == QChar('c') && edit->isDiffMode() && !edit->diffRows().isEmpty() ) {
				TextDocument *doc = edit->document();
				const ViewLineMgr &mgr = doc->lineMgr();
				const int totalLines = mgr.lineCount();
				const QVector<DiffDisplayRow> &rows = edit->diffRows();
				const int nRows = static_cast<int>(rows.size());
				const int curLn = mgr.lineAtPos(edit->textCursor().position());
				const bool forward = (pref == QChar(']'));

				//	現在行に対応する先頭表示行を求める
				int curRow = -1;
				for( int r = 0; r < nRows; ++r ) {
					if( rows[r].line == curLn ) {
						curRow = r;
						break;
					}
				}
				if( curRow < 0 ) curRow = forward ? -1 : nRows;

				//	ハンク先頭表示行 r に対する着地論理行を求める（ダミー行のみハンクは進行方向側の最近実論理行）
				auto resolveHunkLine = [&](int hunkRow) -> int {
					if( rows[hunkRow].line >= 0 )
						return rows[hunkRow].line;
					if( forward ) {
						for( int k = hunkRow + 1; k < nRows; ++k )
							if( rows[k].line >= 0 ) return rows[k].line;
						for( int k = hunkRow - 1; k >= 0; --k )
							if( rows[k].line >= 0 ) return rows[k].line;
					} else {
						for( int k = hunkRow - 1; k >= 0; --k )
							if( rows[k].line >= 0 ) return rows[k].line;
						for( int k = hunkRow + 1; k < nRows; ++k )
							if( rows[k].line >= 0 ) return rows[k].line;
					}
					return curLn;
				};

				const int step = forward ? 1 : -1;
				int targetLn = curLn;
				int found = 0;
				for( int r = curRow + step; r >= 0 && r < nRows; r += step ) {
					if( edit->isDiffHunkStartRow(r) ) {
						const int candLn = resolveHunkLine(r);
						if( candLn != curLn || found > 0 ) {
							targetLn = candLn;
							if( ++found >= cnt ) break;
						}
					}
				}
				if( targetLn != curLn && targetLn >= 0 && targetLn < totalLines ) {
					const TextDocument::pos_t target = mgr.lineStartPos(targetLn);
					if( !op.isNull() ) {
						applyOperatorRange(edit, op, edit->textCursor().position(), target, true, false, reg);
					} else if( m_mode == ViMode::Visual || m_mode == ViMode::VisualLine || m_mode == ViMode::VisualBlock ) {
						m_visualCursor = target;
						syncBlockCursorFromPos(edit->document(), target);
						updateVisualSelection(edit);
					} else {
						TextCursor c = edit->textCursor();
						c.setPosition(target);
						edit->setTextCursor(c);
					}
				}
			} else if( effCh == QChar('w') && edit->isDiffMode() && !edit->diffLineInfos().isEmpty() ) {
				TextDocument *doc = edit->document();
				const ViewLineMgr &mgr = doc->lineMgr();
				const int totalLines = mgr.lineCount();
				const QVector<DiffLineInfo> &infos = edit->diffLineInfos();
				const int nInfo = qMin(totalLines, static_cast<int>(infos.size()));
				const bool forward = (pref == QChar(']'));
				const TextDocument::pos_t curPos = (m_mode == ViMode::Visual || m_mode == ViMode::VisualLine || m_mode == ViMode::VisualBlock)
					? m_visualCursor : edit->textCursor().position();

				QVector<TextDocument::pos_t> positions;
				for( int ln = 0; ln < nInfo; ++ln ) {
					if( infos[ln].flag != DIFF_MODIFIED )
						continue;
					const TextDocument::pos_t lineStart = mgr.lineStartPos(ln);
					const TextDocument::pos_t lineEnd = mgr.lineEndPos(ln);
					for( const DiffWordRange &r : infos[ln].ranges ) {
						if( r.length > 0 )
							positions.append(qBound(lineStart, lineStart + r.start, lineEnd));
					}
					for( int gapCol : infos[ln].gaps )
						positions.append(qBound(lineStart, lineStart + gapCol, lineEnd));
				}
				std::sort(positions.begin(), positions.end());
				positions.erase(std::unique(positions.begin(), positions.end()), positions.end());

				if( !positions.isEmpty() ) {
					int targetIdx = -1;
					if( forward ) {
						auto it = std::upper_bound(positions.begin(), positions.end(), curPos);
						if( it != positions.end() ) {
							const int base = static_cast<int>(it - positions.begin());
							targetIdx = qMin(static_cast<int>(positions.size()) - 1, base + cnt - 1);
						}
					} else {
						auto it = std::lower_bound(positions.begin(), positions.end(), curPos);
						if( it != positions.begin() ) {
							const int base = static_cast<int>(it - positions.begin()) - 1;
							targetIdx = qMax(0, base - (cnt - 1));
						}
					}
					if( targetIdx >= 0 ) {
						const TextDocument::pos_t target = positions[targetIdx];
						m_preferredCol = -1;
						if( !op.isNull() ) {
							applyOperatorRange(edit, op, curPos, target, false, false, reg);
						} else if( m_mode == ViMode::Visual || m_mode == ViMode::VisualLine || m_mode == ViMode::VisualBlock ) {
							m_visualCursor = target;
							syncBlockCursorFromPos(doc, target);
							updateVisualSelection(edit);
						} else {
							TextCursor c = edit->textCursor();
							c.setPosition(target);
							edit->setTextCursor(c);
						}
					}
				}
			}
			discardCurrentCmd();
			return true;
		}
		if( pref == QChar('z') ) {
			const bool isEnter = (key == Qt::Key_Return || key == Qt::Key_Enter);
			if( effCh == QChar('t') || isEnter || effCh == QChar('z') || effCh == QChar('.')
				|| effCh == QChar('b') || effCh == QChar('-') ) {
				TextDocument *doc = edit->document();
				const ViewLineMgr &mgr = doc->lineMgr();
				const int curLn = mgr.lineAtPos(edit->textCursor().position());
				if( isEnter || effCh == QChar('.') || effCh == QChar('-') ) {
					TextCursor c = edit->textCursor();
					c.setPosition(firstNonBlankPos(*doc, curLn));
					edit->setTextCursor(c);
				}
				const int curDispRow = edit->displayRowForViewLine(mgr.viewLineAtPos(edit->textCursor().position()));
				const int visLines = qMax(1, edit->visibleLineCount());
				if( QScrollBar *vbar = edit->verticalScrollBar() ) {
					int targetTop = curDispRow;
					if( effCh == QChar('z') || effCh == QChar('.') )
						targetTop = curDispRow - visLines / 2;
					else if( effCh == QChar('b') || effCh == QChar('-') )
						targetTop = curDispRow - visLines + 1;
					vbar->setValue(qBound(0, targetTop, vbar->maximum()));
				}
				discardCurrentCmd();
				return true;
			}
			if( edit->markdownHighlight() ) {
				TextDocument *doc = edit->document();
				ViewLineMgr &mgr = doc->lineMgr();
				const int curLn = mgr.lineAtPos(edit->textCursor().position());
				auto findTargetHeading = [&]() -> int {
					if( mgr.isFoldable(curLn) || mgr.isFolded(curLn) )
						return curLn;
					return -1;
				};
				if( effCh == QChar('a') ) {
					const int h = findTargetHeading();
					if( h >= 0 ) {
						mgr.toggleFold(h);
						if( mgr.isLineHidden(curLn) ) {
							TextCursor c = edit->textCursor();
							c.setPosition(mgr.lineStartPos(h));
							edit->setTextCursor(c);
						}
						edit->refreshAfterFold();
					}
				} else if( effCh == QChar('c') ) {
					const int h = findTargetHeading();
					if( h >= 0 && !mgr.isFolded(h) ) {
						mgr.setFolded(h, true);
						if( mgr.isLineHidden(curLn) ) {
							TextCursor c = edit->textCursor();
							c.setPosition(mgr.lineStartPos(h));
							edit->setTextCursor(c);
						}
						edit->refreshAfterFold();
					}
				} else if( effCh == QChar('o') ) {
					if( mgr.isFolded(curLn) ) {
						mgr.setFolded(curLn, false);
						edit->refreshAfterFold();
					}
				} else if( effCh == QChar('M') ) {
					mgr.foldAll();
					int visLn = curLn;
					while( visLn > 0 && mgr.isLineHidden(visLn) ) --visLn;
					if( visLn != curLn ) {
						TextCursor c = edit->textCursor();
						c.setPosition(mgr.lineStartPos(visLn));
						edit->setTextCursor(c);
					}
					edit->refreshAfterFold();
				} else if( effCh == QChar('R') || effCh == QChar('0') ) {
					mgr.unfoldAll();
					edit->refreshAfterFold();
				} else if( effCh >= QChar('1') && effCh <= QChar('6') ) {
					mgr.foldToHeadingLevel(effCh.unicode() - '0');
					int visLn = curLn;
					while( visLn > 0 && mgr.isLineHidden(visLn) ) --visLn;
					if( visLn != curLn ) {
						TextCursor c = edit->textCursor();
						c.setPosition(mgr.lineStartPos(visLn));
						edit->setTextCursor(c);
					}
					edit->refreshAfterFold();
				} else if( effCh == QChar('m') ) {
					bool changed = false;
					for( int i = 0; i < cnt; ++i ) {
						if( !mgr.foldMore() ) break;
						changed = true;
					}
					if( changed ) {
						int visLn = curLn;
						while( visLn > 0 && mgr.isLineHidden(visLn) ) --visLn;
						if( visLn != curLn ) {
							TextCursor c = edit->textCursor();
							c.setPosition(mgr.lineStartPos(visLn));
							edit->setTextCursor(c);
						}
						edit->refreshAfterFold();
					}
				} else if( effCh == QChar('r') ) {
					bool changed = false;
					for( int i = 0; i < cnt; ++i ) {
						if( !mgr.foldLess() ) break;
						changed = true;
					}
					if( changed )
						edit->refreshAfterFold();
				} else if( effCh == QChar('j') || effCh == QChar('k') ) {
					const int totalLines = mgr.lineCount();
					const int step = (effCh == QChar('j')) ? 1 : -1;
					int targetLn = curLn;
					int found = 0;
					for( int ln = curLn + step; ln >= 0 && ln < totalLines; ln += step ) {
						if( mgr.isLineHidden(ln) ) continue;
						if( mgr.isFoldable(ln) || mgr.isFolded(ln) ) {
							targetLn = ln;
							if( ++found >= cnt ) break;
						}
					}
					if( targetLn != curLn ) {
						TextCursor c = edit->textCursor();
						c.setPosition(mgr.lineStartPos(targetLn));
						edit->setTextCursor(c);
					}
				}
			}
			discardCurrentCmd();
			return true;
		}
		if( pref == QChar('Z') ) {
			if( effCh == QChar('Z') ) {
				if( m_cb.requestSave && m_cb.requestSave() && m_cb.requestQuit )
					m_cb.requestQuit(false);
			} else if( effCh == QChar('Q') ) {
				if( m_cb.requestQuit )
					m_cb.requestQuit(true);
			}
			discardCurrentCmd();
			return true;
		}
		discardCurrentCmd();
		return true;
	}

	//	数値繰り返しプレフィックス（'0' は既に入力中の場合のみ）
	if( effCh.isDigit() && (effCh != QChar('0') || m_repeatCount > 0) ) {
		m_repeatCount = qMin(100000, m_repeatCount * 10 + (effCh.unicode() - '0'));
		return true;
	}

	const int cnt = effectiveCount();
	TextDocument *doc = edit->document();
	const ViewLineMgr &mgr = doc->lineMgr();
	const TextDocument::pos_t pos = edit->textCursor().position();
	const int curLine = mgr.lineAtPos(pos);

	//	BOX（矩形）選択中の Normal / Keisen モード操作（Delete / BackSpace / x / X / d / y）
	if( (m_mode == ViMode::Normal || m_mode == ViMode::Keisen) && m_operator.isNull() && edit->textCursor().isBoxSelection() ) {
		if( key == Qt::Key_Delete || key == Qt::Key_Backspace
			|| effCh == QChar('x') || effCh == QChar('X') || effCh == QChar('d') ) {
			TextCursor cur = edit->textCursor();
			const QChar reg = m_register;
			const QString yanked = cur.selectedText();
			resetPending();
			storeRegister(reg, yanked, false, true, true);
			cur.replaceBoxSelectionWithSpaces();
			edit->setTextCursor(cur);
			edit->notifyTextChanged();
			discardCurrentCmd();
			return true;
		}
		if( effCh == QChar('y') ) {
			TextCursor cur = edit->textCursor();
			const QChar reg = m_register;
			const QString yanked = cur.selectedText();
			resetPending();
			storeRegister(reg, yanked, false, false, true);
			cur.clearSelection();
			edit->setTextCursor(cur);
			if( m_cb.showStatus )
				m_cb.showStatus(QStringLiteral("Box yanked"));
			discardCurrentCmd();
			return true;
		}
	}

	//	VisualBlock (BOX 選択) モードでの操作
	if( m_mode == ViMode::VisualBlock ) {
		if( effCh == QChar('"') ) { m_prefix = QChar('"'); return true; }
		if( effCh == QChar('h') || effCh == QChar('j') || effCh == QChar('k') || effCh == QChar('l') ) {
			if( effCh == QChar('h') ) {
				for( int i = 0; i < cnt; ++i )
					m_blockCursorCol = stepBlockColLeft(*doc, mgr, m_blockCursorVL, m_blockCursorCol);
			} else if( effCh == QChar('l') ) {
				for( int i = 0; i < cnt; ++i )
					m_blockCursorCol = stepBlockColRight(*doc, mgr, m_blockCursorVL, m_blockCursorCol);
			} else if( effCh == QChar('k') ) {
				m_blockCursorVL = qMax(0, m_blockCursorVL - cnt);
			} else {	//	'j'
				m_blockCursorVL = qMin(mgr.viewLineCount() + 10000, m_blockCursorVL + cnt);
			}
			resetPending();
			discardCurrentCmd();
			updateVisualSelection(edit);
			return true;
		}
		if( effCh == QChar('I') || effCh == QChar('A') ) {
			const bool isAppend = (effCh == QChar('A'));
			const int topVL = qMin(m_blockAnchorVL, m_blockCursorVL);
			const int botVL = qMax(m_blockAnchorVL, m_blockCursorVL);
			int targetCol = qMin(m_blockAnchorCol, m_blockCursorCol);
			if( isAppend ) {
				const int maxCol = qMax(m_blockAnchorCol, m_blockCursorCol);
				const int ownerVL = (m_blockCursorCol >= m_blockAnchorCol) ? m_blockCursorVL : m_blockAnchorVL;
				int sCol = maxCol, eCol = maxCol + 1;
				blockCharWidthAt(*doc, mgr, ownerVL, maxCol, &sCol, &eCol);
				targetCol = eCol;
			}
			const int nVL0 = mgr.viewLineCount();
			const int nLines0 = mgr.lineCount();
			m_lastVisualMode = m_mode;
			m_lastVisualAnchor = m_visualAnchor;
			m_lastVisualCursor = m_visualCursor;
			m_lastBlockAnchorVL = m_blockAnchorVL;
			m_lastBlockAnchorCol = m_blockAnchorCol;
			m_lastBlockCursorVL = m_blockCursorVL;
			m_lastBlockCursorCol = m_blockCursorCol;
			if( !m_changeUndoOpen && !m_replayingDot ) {
				doc->undoMgr().openBlock();
				m_changeUndoOpen = true;
			}
			//	折り返し行を含む各対象表示行の挿入位置（論理行・文字オフセット・パディング）を事前確定
			auto resolveVLInsert = [&](int vl, int &outLn, TextDocument::pos_t &outPos, int &outPad) {
				const ViewLineMgr &lmgr = doc->lineMgr();
				const int curNVL = lmgr.viewLineCount();
				const int curNLines = lmgr.lineCount();
				if( vl < curNVL ) {
					outLn = lmgr.viewLineToLine(vl);
					const TextDocument::pos_t vs = lmgr.viewLineStartPos(vl);
					const TextDocument::pos_t vlen = lmgr.viewLineLength(vl);
					TextDocument::pos_t ve = vs + vlen;
					while( ve > vs && (doc->characterAt(ve - 1) == QChar('\n') || doc->characterAt(ve - 1) == QChar('\r')) )
						--ve;
					const bool isLastSegOfLine = (ve >= lmgr.lineEndPos(outLn));
					int col = 0;
					TextDocument::pos_t insPos = vs;
					while( insPos < ve && col < targetCol ) {
						const int cw = lmgr.charWidth(doc->characterAt(insPos), col);
						if( col + cw > targetCol )
							break;
						col += cw;
						++insPos;
					}
					outPos = insPos;
					outPad = (isLastSegOfLine && col < targetCol) ? (targetCol - col) : 0;
				} else {
					outLn = (curNLines - 1) + (vl - (curNVL - 1));
					outPos = 0;
					outPad = targetCol;
				}
			};
			//	先頭行より下の対象表示行（topVL + 1 .. botVL）を開始前にスナップショット
			m_blockInsertTargets.clear();
			m_blockInsertTargets.reserve(qMax(0, botVL - topVL));
			for( int vl = topVL + 1; vl <= botVL; ++vl ) {
				int ln = 0;
				TextDocument::pos_t pos = 0;
				int pad = 0;
				resolveVLInsert(vl, ln, pos, pad);
				const int charOff = (vl < nVL0) ? static_cast<int>(pos - doc->lineMgr().lineStartPos(ln)) : 0;
				m_blockInsertTargets.push_back({ln, charOff, pad});
			}
			//	先頭表示行（topVL）へカーソルを移動（EOF 超えなら改行を追加）
			const int topLn = (topVL < nVL0) ? mgr.viewLineToLine(topVL) : ((nLines0 - 1) + (topVL - (nVL0 - 1)));
			while( doc->lineMgr().lineCount() <= topLn )
				doc->insert(doc->characterCount(), QStringLiteral("\n"));
			int resolvedTopLn = topLn;
			TextDocument::pos_t insPos = 0;
			int topPad = 0;
			if( topVL < doc->lineMgr().viewLineCount() ) {
				resolveVLInsert(topVL, resolvedTopLn, insPos, topPad);
			} else {
				insPos = doc->lineMgr().lineEndPos(topLn);
				topPad = targetCol;
			}
			if( topPad > 0 ) {
				const QString pad(topPad, QChar(' '));
				doc->insert(insPos, pad);
				insPos += static_cast<TextDocument::pos_t>(pad.size());
				//	同一論理行に後続セグメントがあればパディング分だけオフセット補正
				for( BlockInsertTarget &t : m_blockInsertTargets ) {
					if( t.ln == resolvedTopLn )
						t.charOff += topPad;
				}
				edit->notifyTextChanged();
			}
			m_blockInsertActive = true;
			m_blockInsertTopLn = resolvedTopLn;
			m_blockInsertStartPos = insPos;
			TextCursor cur = edit->textCursor();
			cur.setPosition(insPos, TextCursor::MoveAnchor);
			edit->setTextCursor(cur);
			m_insertRepeatCount = 1;
			setMode(ViMode::Insert, edit);
			return true;
		}
		if( effCh == QChar('v') ) {
			m_mode = ViMode::Visual;
			updateVisualSelection(edit);
			notifyMode(edit);
			resetPending();
			return true;
		}
		if( effCh == QChar('V') ) {
			m_mode = ViMode::VisualLine;
			updateVisualSelection(edit);
			notifyMode(edit);
			resetPending();
			return true;
		}
		if( key == Qt::Key_Delete || effCh == QChar('d') || effCh == QChar('x') || effCh == QChar('X') ) {
			TextCursor cur = edit->textCursor();
			const QChar reg = m_register;
			const QString yanked = cur.selectedText();
			m_lastVisualMode = m_mode;
			m_lastVisualAnchor = m_visualAnchor;
			m_lastVisualCursor = m_visualCursor;
			m_lastBlockAnchorVL = m_blockAnchorVL;
			m_lastBlockAnchorCol = m_blockAnchorCol;
			m_lastBlockCursorVL = m_blockCursorVL;
			m_lastBlockCursorCol = m_blockCursorCol;
			m_mode = ViMode::Normal;
			resetPending();
			storeRegister(reg, yanked, false, true, true);
			cur.replaceBoxSelectionWithSpaces();
			edit->setTextCursor(cur);
			clampCursorInNormal(edit);
			edit->notifyTextChanged();
			notifyMode(edit);
			discardCurrentCmd();
			return true;
		}
		if( effCh == QChar('y') ) {
			TextCursor cur = edit->textCursor();
			const QChar reg = m_register;
			const QString yanked = cur.selectedText();
			m_lastVisualMode = m_mode;
			m_lastVisualAnchor = m_visualAnchor;
			m_lastVisualCursor = m_visualCursor;
			m_lastBlockAnchorVL = m_blockAnchorVL;
			m_lastBlockAnchorCol = m_blockAnchorCol;
			m_lastBlockCursorVL = m_blockCursorVL;
			m_lastBlockCursorCol = m_blockCursorCol;
			m_mode = ViMode::Normal;
			resetPending();
			storeRegister(reg, yanked, false, false, true);
			cur.clearSelection();
			cur.setPosition(posAtVirtualVLCol(*doc, mgr, qMin(m_lastBlockAnchorVL, m_lastBlockCursorVL), qMin(m_lastBlockAnchorCol, m_lastBlockCursorCol)));
			edit->setTextCursor(cur);
			clampCursorInNormal(edit);
			notifyMode(edit);
			if( m_cb.showStatus )
				m_cb.showStatus(QStringLiteral("Box yanked"));
			discardCurrentCmd();
			return true;
		}
		if( effCh == QChar('p') || effCh == QChar('P') ) {
			TextCursor cur = edit->textCursor();
			const QChar reg = m_register;
			QString putText;
			bool putLinewise = false, putBoxwise = false;
			const bool hasPut = resolveRegister(reg, putText, putLinewise, &putBoxwise) && !putText.isEmpty();
			const QString deleted = cur.selectedText();
			const int topVL = qMin(m_blockAnchorVL, m_blockCursorVL);
			const int leftCol = qMin(m_blockAnchorCol, m_blockCursorCol);
			m_lastVisualMode = m_mode;
			m_lastVisualAnchor = m_visualAnchor;
			m_lastVisualCursor = m_visualCursor;
			m_lastBlockAnchorVL = m_blockAnchorVL;
			m_lastBlockAnchorCol = m_blockAnchorCol;
			m_lastBlockCursorVL = m_blockCursorVL;
			m_lastBlockCursorCol = m_blockCursorCol;
			m_mode = ViMode::Normal;
			resetPending();
			if( hasPut ) {
				if( reg != QChar('_') )
					storeRegister(QChar(), deleted, false, true, true);
				doc->undoMgr().openBlock();
				if( putBoxwise ) {
					cur.replaceBoxSelectionWithSpaces();
					cur.setPosition(posAtVirtualVLCol(*doc, mgr, topVL, leftCol), TextCursor::MoveAnchor);
					cur.pasteBoxOverwrite(putText);
				} else {
					cur.removeSelectedText();
					cur.insertText(putText);
				}
				doc->undoMgr().closeBlock();
				edit->setTextCursor(cur);
				clampCursorInNormal(edit);
				edit->notifyTextChanged();
			} else {
				cur.clearSelection();
				edit->setTextCursor(cur);
				clampCursorInNormal(edit);
			}
			notifyMode(edit);
			discardCurrentCmd();
			return true;
		}
	}

	//	Visual / VisualLine モードでの操作
	if( m_mode == ViMode::Visual || m_mode == ViMode::VisualLine ) {
		if( effCh == QChar('"') ) { m_prefix = QChar('"'); return true; }
		if( effCh == QChar('i') || effCh == QChar('a') ) { m_prefix = effCh; return true; }
		if( effCh == QChar('v') && m_mode == ViMode::Visual ) { setMode(ViMode::Normal, edit); return true; }
		if( effCh == QChar('V') && m_mode == ViMode::VisualLine ) { setMode(ViMode::Normal, edit); return true; }
		if( effCh == QChar('d') || effCh == QChar('x') || effCh == QChar('c') || effCh == QChar('y')
			|| effCh == QChar('>') || effCh == QChar('<') ) {
			const QChar op = (effCh == QChar('x')) ? QChar('d') : effCh;
			const QChar reg = m_register;
			const TextCursor c = edit->textCursor();
			const bool lw = (m_mode == ViMode::VisualLine) || op == QChar('>') || op == QChar('<');
			const TextDocument::pos_t s = c.selectionStart();
			const TextDocument::pos_t e = c.selectionEnd();
			m_lastVisualMode = m_mode;
			m_lastVisualAnchor = m_visualAnchor;
			m_lastVisualCursor = m_visualCursor;
			m_mode = ViMode::Normal;
			resetPending();
			applyOperatorRange(edit, op, s, lw ? qMax(s, e - 1) : e, lw, false, reg);
			if( m_mode == ViMode::Normal )
				notifyMode(edit);
			return true;
		}
		if( effCh == QChar('p') || effCh == QChar('P') ) {
			const QChar reg = m_register;
			QString putText;
			bool putLinewise = false, putBoxwise = false;
			const bool hasPut = resolveRegister(reg, putText, putLinewise, &putBoxwise) && !putText.isEmpty();
			const TextCursor c = edit->textCursor();
			const bool selLinewise = (m_mode == ViMode::VisualLine);
			const TextDocument::pos_t s = c.selectionStart();
			const TextDocument::pos_t e = c.selectionEnd();
			m_lastVisualMode = m_mode;
			m_lastVisualAnchor = m_visualAnchor;
			m_lastVisualCursor = m_visualCursor;
			m_mode = ViMode::Normal;
			resetPending();
			if( hasPut ) {
				QString deleted;
				deleted.reserve(static_cast<qsizetype>(e - s + 1));
				for( TextDocument::pos_t i = s; i < e; ++i )
					deleted.append(doc->characterAt(i));
				if( selLinewise && !deleted.endsWith(QChar('\n')) )
					deleted.append(QChar('\n'));
				if( reg != QChar('_') )
					storeRegister(QChar(), deleted, selLinewise, true);

				QString rep;
				rep.reserve(putText.size() * cnt);
				for( int i = 0; i < cnt; ++i )
					rep += putText;

				if( selLinewise ) {
					const int l1 = mgr.lineAtPos(s);
					const bool hadTrailingNl = (e > s && doc->characterAt(e - 1) == QChar('\n'));
					if( hadTrailingNl && !rep.endsWith(QChar('\n')) )
						rep.append(QChar('\n'));
					else if( !hadTrailingNl && rep.endsWith(QChar('\n')) )
						rep.chop(1);
					edit->applyRawEdit(static_cast<int>(s), static_cast<int>(e), rep);
					doc->undoMgr().setFlag(kUndoFlagLinewise);
					TextCursor nc = edit->textCursor();
					nc.setPosition(firstNonBlankPos(*doc, qMin(l1, doc->lineMgr().lineCount() - 1)));
					edit->setTextCursor(nc);
				} else if( putLinewise ) {
					const int l1 = mgr.lineAtPos(s);
					QString toIns = rep;
					const bool prependNl = (s > mgr.lineStartPos(l1));
					if( prependNl )
						toIns.prepend(QChar('\n'));
					if( !toIns.endsWith(QChar('\n')) )
						toIns.append(QChar('\n'));
					edit->applyRawEdit(static_cast<int>(s), static_cast<int>(e), toIns);
					const int targetLn = qMin(l1 + (prependNl ? 1 : 0), doc->lineMgr().lineCount() - 1);
					TextCursor nc = edit->textCursor();
					nc.setPosition(firstNonBlankPos(*doc, targetLn));
					edit->setTextCursor(nc);
				} else {
					edit->applyRawEdit(static_cast<int>(s), static_cast<int>(e), rep);
					if( !rep.isEmpty() ) {
						TextCursor nc = edit->textCursor();
						const TextDocument::pos_t afterEnd = nc.position();
						const int afterLn = doc->lineMgr().lineAtPos(afterEnd);
						nc.setPosition(stepCharBackward(*doc, afterEnd, doc->lineMgr().lineStartPos(afterLn)));
						edit->setTextCursor(nc);
					}
				}
				clampCursorInNormal(edit);
				notifyMode(edit);
			} else {
				TextCursor nc = edit->textCursor();
				nc.clearSelection();
				nc.setPosition(m_visualCursor);
				edit->setTextCursor(nc);
				clampCursorInNormal(edit);
				notifyMode(edit);
			}
			discardCurrentCmd();
			return true;
		}
		if( effCh == QChar('~') ) {
			const TextCursor c = edit->textCursor();
			const int s = static_cast<int>(c.selectionStart());
			const int e = static_cast<int>(c.selectionEnd());
			QString toggled;
			for( int i = s; i < e; ++i ) {
				const QChar ch0 = doc->characterAt(i);
				toggled.append(ch0.isUpper() ? ch0.toLower() : ch0.toUpper());
			}
			m_lastVisualMode = m_mode;
			m_lastVisualAnchor = m_visualAnchor;
			m_lastVisualCursor = m_visualCursor;
			m_mode = ViMode::Normal;
			resetPending();
			edit->applyPreviewEdit(s, e, toggled);
			notifyMode(edit);
			return true;
		}
	}

	//	オペレータ待ち中
	if( !m_operator.isNull() ) {
		const QChar op = m_operator;
		const QChar reg = m_register;
		if( effCh == op ) {
			//	dd / cc / yy / >> / <<
			const int targetLn = qMin(mgr.lineCount() - 1, curLine + cnt - 1);
			resetPending();
			applyOperatorRange(edit, op, pos, mgr.lineStartPos(targetLn), true, false, reg);
			return true;
		}
		if( op == QChar('d') && edit->isDiffMode()
			&& (effCh == QChar('p') || effCh == QChar('o') || effCh == QChar('P') || effCh == QChar('O')) )
		{
			resetPending();
			const bool toPeer = (effCh == QChar('p') || effCh == QChar('P'));
			const bool isWord = (effCh == QChar('P') || effCh == QChar('O'));
			const bool applied = isWord ? edit->applyDiffWordAtCursor(toPeer) : edit->applyDiffHunkAtCursor(toPeer);
			if( applied )
				commitLastEdit();
			else
				discardCurrentCmd();
			return true;
		}
		if( effCh == QChar('g') || effCh == QChar('f') || effCh == QChar('F') || effCh == QChar('t') || effCh == QChar('T')
			|| effCh == QChar('[') || effCh == QChar(']') || effCh == QChar('\'') || effCh == QChar('`')
			|| effCh == QChar('i') || effCh == QChar('a') ) {
			m_prefix = effCh;
			return true;
		}
		TextDocument::pos_t target = 0;
		bool lw = false, inc = false;
		if( op == QChar('c') && (effCh == QChar('w') || effCh == QChar('W'))
			&& (pos >= doc->characterCount() || doc->characterAt(pos) == QChar('\n')) ) {
			resetPending();
			setMode(ViMode::Insert, edit);
			return true;
		}
		if( computeMotionTarget(edit, effCh, false, cnt, true, op, target, lw, inc) ) {
			resetPending();
			applyOperatorRange(edit, op, pos, target, lw, inc, reg);
			return true;
		}
		resetPending();
		discardCurrentCmd();
		return true;
	}

	//	モーション単体（Normal / Keisen / Visual 共通）
	if( effCh == QChar('g') || effCh == QChar('f') || effCh == QChar('F') || effCh == QChar('t') || effCh == QChar('T')
		|| effCh == QChar('[') || effCh == QChar(']') || effCh == QChar('\'') || effCh == QChar('`')
		|| ((m_mode == ViMode::Normal || m_mode == ViMode::Keisen) && effCh == QChar('z')) ) {
		m_prefix = effCh;
		return true;
	}
	//	罫線モード（gl/gL）：hjkl で罫線描画、HJKL で罫線消去（カウント指定対応）、他は通常コマンド動作
	if( m_mode == ViMode::Keisen && key != Qt::Key_Backspace
		&& (effCh == QChar('h') || effCh == QChar('j') || effCh == QChar('k') || effCh == QChar('l')
			|| effCh == QChar('H') || effCh == QChar('J') || effCh == QChar('K') || effCh == QChar('L')) ) {
		const bool erase = effCh.isUpper();
		const QChar dirCh = effCh.toLower();
		resetPending();
		if( cnt > 1 )
			doc->undoMgr().openBlock();
		for( int i = 0; i < cnt; ++i ) {
			if( dirCh == QChar('h') ) edit->keisenLeft(erase, m_keisenThick);
			else if( dirCh == QChar('j') ) edit->keisenDown(erase, m_keisenThick);
			else if( dirCh == QChar('k') ) edit->keisenUp(erase, m_keisenThick);
			else if( dirCh == QChar('l') ) edit->keisenRight(erase, m_keisenThick);
		}
		if( cnt > 1 ) {
			doc->undoMgr().closeBlock();
			doc->undoMgr().prohibitMergeUndo();
		}
		commitLastEdit();
		return true;
	}
	//	viMarkdown / ViVi オリジナル：見出し行の行頭での h で折り畳み・展開をトグル（Backspace は除外）
	if( m_mode == ViMode::Normal && key != Qt::Key_Backspace && effCh == QChar('h') && edit->markdownHighlight()
		&& pos == mgr.lineStartPos(curLine) && (mgr.isFoldable(curLine) || mgr.isFolded(curLine)) ) {
		doc->lineMgr().toggleFold(curLine);
		edit->refreshAfterFold();
		resetPending();
		discardCurrentCmd();
		return true;
	}
	{
		TextDocument::pos_t target = 0;
		bool lw = false, inc = false;
		if( computeMotionTarget(edit, effCh, false, cnt, false, QChar(), target, lw, inc) ) {
			resetPending();
			discardCurrentCmd();
			if( (effCh == QChar('G') || effCh == QChar('%'))
				&& doc->lineMgr().unfoldContaining(doc->lineMgr().lineAtPos(target)) ) {
				edit->refreshAfterFold();
			}
			if( m_mode == ViMode::Visual || m_mode == ViMode::VisualLine || m_mode == ViMode::VisualBlock ) {
				m_visualCursor = target;
				syncBlockCursorFromPos(doc, target);
				updateVisualSelection(edit);
			} else {
				TextCursor c = edit->textCursor();
				c.setPosition(target);
				edit->setTextCursor(c);
			}
			return true;
		}
	}

	//	コマンドライン・検索起動
	if( effCh == QChar(':') || effCh == QChar('/') || effCh == QChar('?') ) {
		resetPending();
		discardCurrentCmd();
		if( m_cb.openCmdLine )
			m_cb.openCmdLine(effCh);
		return true;
	}
	if( effCh == QChar('n') || effCh == QChar('N') ) {
		resetPending();
		discardCurrentCmd();
		searchNext(edit, effCh == QChar('n'), cnt);
		return true;
	}
	if( effCh == QChar('*') || effCh == QChar('#') ) {
		resetPending();
		discardCurrentCmd();
		const TextCursor cur = edit->textCursor();
		QString word;
		if( cur.hasSelection() ) {
			word = cur.selectedText();
			const TextDocument::pos_t selStart = cur.selectionStart();
			if( m_mode == ViMode::Visual || m_mode == ViMode::VisualLine || m_mode == ViMode::VisualBlock )
				setMode(ViMode::Normal, edit);
			TextCursor c = edit->textCursor();
			c.clearSelection();
			c.setPosition(selStart);
			edit->setTextCursor(c);
		} else {
			const TextDocument::pos_t total = doc->characterCount();
			if( pos < total ) {
				const ViCharClass cls = viCharClassAt(*doc, pos);
				if( cls != VCC_SPACE && cls != VCC_NEWLINE ) {
					TextDocument::pos_t s = pos, e = pos + 1;
					while( s > 0 && viCharClassAt(*doc, s - 1) == cls ) --s;
					while( e < total && viCharClassAt(*doc, e) == cls ) ++e;
					for( TextDocument::pos_t i = s; i < e; ++i ) word.append(doc->characterAt(i));
				}
			}
		}
		if( !word.isEmpty() ) {
			const QString pat = m_searchRegExp ? QRegularExpression::escape(word) : word;
			search(edit, pat, effCh == QChar('*'), cnt);
		}
		return true;
	}

	//	Normal / Keisen モード専用コマンド
	if( m_mode != ViMode::Normal && m_mode != ViMode::Keisen ) {
		resetPending();
		return true;
	}

	switch( effCh.unicode() ) {
	case '.': {
		const int overrideCount = (m_repeatCount > 0) ? m_repeatCount : 0;
		resetPending();
		discardCurrentCmd();
		replayDot(edit, overrideCount);
		return true;
	}
	case 'i':
		m_insertRepeatCount = cnt;
		setMode(ViMode::Insert, edit);
		return true;
	case 'a': {
		const TextDocument::pos_t lineEnd = mgr.lineEndPos(curLine);
		TextCursor c = edit->textCursor();
		if( pos < lineEnd ) c.setPosition(stepCharForward(*doc, pos, lineEnd));
		edit->setTextCursor(c);
		m_insertRepeatCount = cnt;
		setMode(ViMode::Insert, edit);
		return true;
	}
	case 'I': {
		TextCursor c = edit->textCursor();
		c.setPosition(firstNonBlankPos(*doc, curLine));
		edit->setTextCursor(c);
		m_insertRepeatCount = cnt;
		setMode(ViMode::Insert, edit);
		return true;
	}
	case 'A': {
		TextCursor c = edit->textCursor();
		c.setPosition(mgr.lineEndPos(curLine));
		edit->setTextCursor(c);
		m_insertRepeatCount = cnt;
		setMode(ViMode::Insert, edit);
		return true;
	}
	case 'o': {
		const TextDocument::pos_t lineEnd = mgr.lineEndPos(curLine);
		const QString smartPrefix = edit->markdownHighlight() ? smartListPrefix(*doc, curLine) : QString();
		QString prefix = smartPrefix;
		if( prefix.isEmpty() ) {
			const TextDocument::pos_t ls = mgr.lineStartPos(curLine);
			TextDocument::pos_t p = ls;
			while( p < lineEnd && (doc->characterAt(p) == QChar(' ') || doc->characterAt(p) == QChar('\t')) )
				++p;
			for( TextDocument::pos_t i = ls; i < p; ++i )
				prefix.append(doc->characterAt(i));
		}
		m_insertRepeatCount = cnt;
		if( !m_changeUndoOpen && !m_replayingDot ) {
			doc->undoMgr().openBlock();
			m_changeUndoOpen = true;
		}
		edit->applyRawEdit(static_cast<int>(lineEnd), static_cast<int>(lineEnd), QStringLiteral("\n") + prefix);
		setMode(ViMode::Insert, edit);
		if( !smartPrefix.isEmpty() ) {
			m_autoListPrefixActive = true;
			m_autoListPrefixStart = lineEnd + 1;
			m_autoListPrefixEnd = lineEnd + 1 + static_cast<TextDocument::pos_t>(prefix.size());
		}
		return true;
	}
	case 'O': {
		const TextDocument::pos_t lineStart = mgr.lineStartPos(curLine);
		const TextDocument::pos_t lineEnd = mgr.lineEndPos(curLine);
		const QString smartPrefix = edit->markdownHighlight() ? smartListPrefix(*doc, curLine) : QString();
		QString prefix = smartPrefix;
		if( prefix.isEmpty() ) {
			TextDocument::pos_t p = lineStart;
			while( p < lineEnd && (doc->characterAt(p) == QChar(' ') || doc->characterAt(p) == QChar('\t')) )
				++p;
			for( TextDocument::pos_t i = lineStart; i < p; ++i )
				prefix.append(doc->characterAt(i));
		}
		m_insertRepeatCount = cnt;
		if( !m_changeUndoOpen && !m_replayingDot ) {
			doc->undoMgr().openBlock();
			m_changeUndoOpen = true;
		}
		edit->applyRawEdit(static_cast<int>(lineStart), static_cast<int>(lineStart), prefix + QStringLiteral("\n"));
		TextCursor c = edit->textCursor();
		c.setPosition(lineStart + static_cast<TextDocument::pos_t>(prefix.size()));
		edit->setTextCursor(c);
		setMode(ViMode::Insert, edit);
		if( !smartPrefix.isEmpty() ) {
			m_autoListPrefixActive = true;
			m_autoListPrefixStart = lineStart;
			m_autoListPrefixEnd = lineStart + static_cast<TextDocument::pos_t>(prefix.size());
		}
		return true;
	}
	case 'R':
		setMode(ViMode::Replace, edit);
		return true;
	case 'v':
		discardCurrentCmd();
		setMode(ViMode::Visual, edit);
		return true;
	case 'V':
		discardCurrentCmd();
		setMode(ViMode::VisualLine, edit);
		return true;
	case 'd':
	case 'c':
	case 'y':
	case '>':
	case '<':
		m_operator = effCh;
		if( m_repeatCount > 0 ) {
			m_opCount = static_cast<int>(qMin<qint64>(100000, static_cast<qint64>(m_opCount) * m_repeatCount));
			m_repeatCount = 0;
		}
		return true;
	case '"':
		if( m_repeatCount > 0 ) {
			m_opCount = static_cast<int>(qMin<qint64>(100000, static_cast<qint64>(m_opCount) * m_repeatCount));
			m_repeatCount = 0;
		}
		m_prefix = effCh;
		return true;
	case '@':
	case 'm':
	case 'r':
	case 'Z':
		m_prefix = effCh;
		return true;
	case 'x': {
		const TextCursor cur = edit->textCursor();
		const QChar reg = m_register;
		resetPending();
		if( cur.hasSelection() ) {
			applyOperatorRange(edit, QChar('d'), cur.selectionStart(), cur.selectionEnd(), false, false, reg);
			return true;
		}
		const TextDocument::pos_t lineEnd = mgr.lineEndPos(curLine);
		TextDocument::pos_t delEnd = pos;
		for( int i = 0; i < cnt; ++i )
			delEnd = stepCharForward(*doc, delEnd, lineEnd);
		if( key == Qt::Key_Delete && delEnd == pos && pos < doc->characterCount() )
			delEnd = pos + 1;	//	空行での Delete は改行を削除
		if( delEnd > pos )
			applyOperatorRange(edit, QChar('d'), pos, delEnd, false, false, reg);
		else
			discardCurrentCmd();
		return true;
	}
	case 'X': {
		const TextDocument::pos_t lineStart = mgr.lineStartPos(curLine);
		TextDocument::pos_t delStart = pos;
		for( int i = 0; i < cnt; ++i )
			delStart = stepCharBackward(*doc, delStart, lineStart);
		const QChar reg = m_register;
		resetPending();
		if( pos > delStart )
			applyOperatorRange(edit, QChar('d'), delStart, pos, false, false, reg);
		else
			discardCurrentCmd();
		return true;
	}
	case 'D': {
		int effLines = mgr.lineCount();
		if( effLines > 1 && mgr.lineLength(effLines - 1) == 0 )
			--effLines;
		const int targetLn = qMin(effLines - 1, curLine + cnt - 1);
		const TextDocument::pos_t lineEnd = mgr.lineEndPos(targetLn);
		const QChar reg = m_register;
		resetPending();
		applyOperatorRange(edit, QChar('d'), pos, lineEnd, false, false, reg);
		return true;
	}
	case 'C': {
		int effLines = mgr.lineCount();
		if( effLines > 1 && mgr.lineLength(effLines - 1) == 0 )
			--effLines;
		const int targetLn = qMin(effLines - 1, curLine + cnt - 1);
		const TextDocument::pos_t lineEnd = mgr.lineEndPos(targetLn);
		const QChar reg = m_register;
		resetPending();
		if( lineEnd > pos )
			applyOperatorRange(edit, QChar('c'), pos, lineEnd, false, false, reg);
		else
			setMode(ViMode::Insert, edit);
		return true;
	}
	case 'Y': {
		const int targetLn = qMin(mgr.lineCount() - 1, curLine + cnt - 1);
		const QChar reg = m_register;
		resetPending();
		applyOperatorRange(edit, QChar('y'), pos, mgr.lineStartPos(targetLn), true, false, reg);
		return true;
	}
	case 's': {
		const TextDocument::pos_t lineEnd = mgr.lineEndPos(curLine);
		TextDocument::pos_t delEnd = pos;
		for( int i = 0; i < cnt; ++i )
			delEnd = stepCharForward(*doc, delEnd, lineEnd);
		const QChar reg = m_register;
		resetPending();
		if( delEnd > pos )
			applyOperatorRange(edit, QChar('c'), pos, delEnd, false, false, reg);
		else
			setMode(ViMode::Insert, edit);
		return true;
	}
	case 'S': {
		const int targetLn = qMin(mgr.lineCount() - 1, curLine + cnt - 1);
		const QChar reg = m_register;
		resetPending();
		applyOperatorRange(edit, QChar('c'), pos, mgr.lineStartPos(targetLn), true, false, reg);
		return true;
	}
	case '~': {
		const TextDocument::pos_t lineEnd = mgr.lineEndPos(curLine);
		TextDocument::pos_t end = pos;
		for( int i = 0; i < cnt; ++i )
			end = stepCharForward(*doc, end, lineEnd);
		resetPending();
		if( end > pos ) {
			QString toggled;
			for( TextDocument::pos_t i = pos; i < end; ++i ) {
				const QChar ch0 = doc->characterAt(i);
				toggled.append(ch0.isUpper() ? ch0.toLower() : ch0.toUpper());
			}
			edit->applyPreviewEdit(static_cast<int>(pos), static_cast<int>(end), toggled);
			clampCursorInNormal(edit);
			commitLastEdit();
		} else {
			discardCurrentCmd();
		}
		return true;
	}
	case 'J': {
		resetPending();
		const int joins = qMax(1, cnt - (cnt > 1 ? 1 : 0));
		int effLines = doc->lineMgr().lineCount();
		if( effLines > 1 && doc->lineMgr().lineLength(effLines - 1) == 0 )
			--effLines;
		TextDocument::pos_t firstJoinPos = -1;
		int joinedCount = 0;
		doc->undoMgr().openBlock();
		for( int j = 0; j < joins; ++j ) {
			const int ln = doc->lineMgr().lineAtPos(edit->textCursor().position());
			if( ln + 1 >= effLines ) break;
			const TextDocument::pos_t lineStart = doc->lineMgr().lineStartPos(ln);
			const TextDocument::pos_t nlPos = doc->lineMgr().lineEndPos(ln);
			TextDocument::pos_t nextStart = doc->lineMgr().lineStartPos(ln + 1);
			const TextDocument::pos_t nextEnd = doc->lineMgr().lineEndPos(ln + 1);
			while( nextStart < nextEnd && (doc->characterAt(nextStart) == QChar(' ') || doc->characterAt(nextStart) == QChar('\t')) )
				++nextStart;
			const bool hasTrailingSpace = (nlPos > lineStart && doc->characterAt(nlPos - 1) == QChar(' '));
			const bool needSpace = (nlPos > lineStart && !hasTrailingSpace && nextStart < nextEnd);
			edit->applyPreviewEdit(static_cast<int>(nlPos), static_cast<int>(nextStart), needSpace ? QStringLiteral(" ") : QString());
			const TextDocument::pos_t joinPos = (hasTrailingSpace && nextStart < nextEnd) ? (nlPos - 1) : nlPos;
			if( firstJoinPos < 0 )
				firstJoinPos = joinPos;
			TextCursor c = edit->textCursor();
			c.setPosition(firstJoinPos);
			edit->setTextCursor(c);
			--effLines;
			++joinedCount;
		}
		doc->undoMgr().closeBlock();
		if( joinedCount > 0 )
			commitLastEdit();
		else
			discardCurrentCmd();
		return true;
	}
	case 'p':
	case 'P': {
		const QChar reg = m_register;
		resetPending();
		if( doPut(edit, effCh == QChar('P'), cnt, reg) )
			commitLastEdit();
		else
			discardCurrentCmd();
		return true;
	}
	case 'u':
		resetPending();
		discardCurrentCmd();
		for( int i = 0; i < cnt; ++i ) {
			if( !doc->canUndo() ) break;
			const bool wasLinewise = (doc->undoMgr().undoActionFlags() & kUndoFlagLinewise) != 0;
			edit->undo();
			if( wasLinewise ) {
				const int ln = doc->lineMgr().lineAtPos(edit->textCursor().position());
				TextCursor c = edit->textCursor();
				c.setPosition(firstNonBlankPos(*doc, ln));
				edit->setTextCursor(c);
			}
		}
		clampCursorInNormal(edit);
		return true;
	case 'U':
		resetPending();
		discardCurrentCmd();
		for( int i = 0; i < cnt; ++i ) {
			if( !doc->canRedo() ) break;
			const bool wasLinewise = (doc->undoMgr().redoActionFlags() & kUndoFlagLinewise) != 0;
			const int origLn = doc->lineMgr().lineAtPos(edit->textCursor().position());
			edit->redo();
			if( wasLinewise ) {
				int effLines = doc->lineMgr().lineCount();
				if( effLines > 1 && doc->lineMgr().lineLength(effLines - 1) == 0 )
					--effLines;
				TextCursor c = edit->textCursor();
				c.setPosition(firstNonBlankPos(*doc, qMin(origLn, effLines - 1)));
				edit->setTextCursor(c);
			}
		}
		clampCursorInNormal(edit);
		return true;
	default:
		resetPending();
		discardCurrentCmd();
		return true;
	}
}

void ViEngine::executeExCommand(TextEdit *edit, const QString &cmdLine, const ExCallbacks &cb)
{
	const QString text = cmdLine.trimmed();
	if( text.isEmpty() ) return;

	TextDocument *doc = edit ? edit->document() : nullptr;
	int totalLines = doc ? doc->lineMgr().lineCount() : 1;
	if( doc && totalLines > 1 && doc->lineMgr().lineLength(totalLines - 1) == 0 )
		--totalLines;
	const int curLine = (doc && edit) ? qBound(1, doc->lineMgr().lineAtPos(edit->textCursor().position()) + 1, totalLines) : 1;

	qsizetype ix = 0;
	int rangeStart = curLine;
	int rangeEnd = curLine;
	bool hasRange = false;

	if( text[ix] == QChar('%') ) {
		++ix;
		rangeStart = 1;
		rangeEnd = totalLines;
		hasRange = true;
	} else if( doc ) {
		qsizetype saved = ix;
		const int r1 = parseExLineSpec(text, ix, curLine, totalLines, *doc, m_lastSearchPat);
		if( r1 > 0 ) {
			hasRange = true;
			rangeStart = rangeEnd = r1;
			if( ix < text.size() && (text[ix] == QChar(',') || text[ix] == QChar(';')) ) {
				const int base2 = (text[ix] == QChar(';')) ? r1 : curLine;
				++ix;
				const int r2 = parseExLineSpec(text, ix, base2, totalLines, *doc, m_lastSearchPat);
				if( r2 < 0 ) {
					if( cb.showStatus ) cb.showStatus(QStringLiteral("Invalid range"));
					return;
				}
				rangeEnd = r2;
			}
		} else {
			ix = saved;
		}
	}

	while( ix < text.size() && text[ix].isSpace() ) ++ix;

	//	:{n} のみ → 指定行ジャンプ
	if( ix >= text.size() ) {
		if( hasRange && edit && doc ) {
			const int targetLn = qBound(0, rangeEnd - 1, totalLines - 1);
			if( doc->lineMgr().unfoldContaining(targetLn) )
				edit->refreshAfterFold();
			TextCursor c = edit->textCursor();
			c.setPosition(firstNonBlankPos(*doc, targetLn));
			edit->setTextCursor(c);
		}
		return;
	}

	if( rangeStart > rangeEnd ) std::swap(rangeStart, rangeEnd);

	//	コマンド名抽出
	qsizetype cmdStart = ix;
	while( ix < text.size() && text[ix].isLetter() ) ++ix;
	const QString cmd = text.mid(cmdStart, ix - cmdStart);
	bool bang = false;
	if( ix < text.size() && text[ix] == QChar('!') ) {
		bang = true;
		++ix;
	}
	const QString arg = text.mid(ix).trimmed();

	if( exCmdMatch(cmd, "noh", "nohlsearch") ) {
		if( edit ) edit->clearSearchHighlight();
		return;
	}
	if( exCmdMatch(cmd, "wqa", "wqall") || exCmdMatch(cmd, "xa", "xall") ) {
		if( cb.saveAll && cb.saveAll() && cb.closeAll )
			cb.closeAll(bang);
		return;
	}
	if( exCmdMatch(cmd, "qa", "qall") ) {
		if( cb.closeAll ) cb.closeAll(bang);
		return;
	}
	if( exCmdMatch(cmd, "q", "quit") ) {
		if( cb.closeTab ) cb.closeTab(bang);
		return;
	}
	if( exCmdMatch(cmd, "w", "write") ) {
		if( !edit || !doc ) {
			if( cb.showStatus ) cb.showStatus(QStringLiteral("No open document"));
			return;
		}
		if( cb.saveFile ) cb.saveFile(arg);
		return;
	}
	if( cmd == QStringLiteral("wq") || exCmdMatch(cmd, "x", "xit") ) {
		if( !edit || !doc ) {
			if( cb.showStatus ) cb.showStatus(QStringLiteral("No open document"));
			return;
		}
		if( cb.saveFile && cb.saveFile(arg) && cb.closeTab )
			cb.closeTab(false);
		return;
	}
	if( exCmdMatch(cmd, "e", "edit") ) {
		if( cb.openFile ) cb.openFile(arg);
		return;
	}
	if( cmd == QStringLiteral("new") || cmd == QStringLiteral("enew") ) {
		if( cb.newTab ) cb.newTab();
		return;
	}
	if( cmd == QStringLiteral("pwd") ) {
		const QString cur = QDir::currentPath();
		if( cb.showOutput ) cb.showOutput(QStringLiteral("\ncurrent directory: %1\n").arg(cur));
		if( cb.showStatus ) cb.showStatus(cur);
		return;
	}
	if( cmd == QStringLiteral("cd") ) {
		QString targetDir = arg;
		if( targetDir == QStringLiteral("~") )
			targetDir = QDir::homePath();
		else if( targetDir.startsWith(QStringLiteral("~/")) || targetDir.startsWith(QStringLiteral("~\\")) )
			targetDir = QDir::homePath() + targetDir.mid(1);
		if( !targetDir.isEmpty() ) {
			if( QDir::setCurrent(targetDir) ) {
				const QString cur = QDir::currentPath();
				if( cb.showOutput ) cb.showOutput(QStringLiteral("\ncurrent directory: %1\n").arg(cur));
				if( cb.showStatus ) cb.showStatus(cur);
			} else if( cb.showStatus ) {
				cb.showStatus(QStringLiteral("Cannot change directory: %1").arg(targetDir));
			}
		}
		return;
	}

	if( exCmdMatch(cmd, "reg", "registers") || exCmdMatch(cmd, "di", "display") ) {
		const QString filter = arg.trimmed();
		auto wantReg = [&](QChar r) -> bool {
			return filter.isEmpty() || filter.contains(r) || filter.contains(r.toUpper());
		};
		auto formatRegText = [](const QString &t) -> QString {
			QString s;
			const qsizetype limit = qMin<qsizetype>(t.size(), 200);
			s.reserve(limit + 16);
			for( qsizetype i = 0; i < limit; ++i ) {
				const QChar c = t[i];
				if( c == QChar('\n') ) s += QStringLiteral("^J");
				else if( c == QChar('\r') ) s += QStringLiteral("^M");
				else if( c == QChar('\t') ) s += QStringLiteral("^I");
				else if( c.unicode() < 0x20 ) s += QStringLiteral("^%1").arg(QChar('@' + c.unicode()));
				else s += c;
			}
			if( t.size() > limit ) s += QStringLiteral("...");
			return s;
		};
		auto appendRow = [&](QString &out, QChar name, const RegisterEntry &entry) {
			if( entry.text.isEmpty() || !wantReg(name) )
				return;
			const QChar typeCh = entry.boxwise ? QChar('b') : (entry.linewise ? QChar('l') : QChar('c'));
			out += QStringLiteral("  %1  \"%2   %3\n").arg(typeCh).arg(name).arg(formatRegText(entry.text));
		};
		QString out = QStringLiteral("\nType Name Content\n");
		appendRow(out, QChar('"'), m_unnamedReg);
		appendRow(out, QChar('0'), m_yankReg);
		for( int i = 0; i < 9; ++i )
			appendRow(out, QChar('1' + i), m_deleteRegs[i]);
		for( int i = 0; i < 26; ++i )
			appendRow(out, QChar('a' + i), m_namedRegs[i]);
		if( wantReg(QChar('+')) || wantReg(QChar('*')) ) {
			const QMimeData *md = QApplication::clipboard()->mimeData();
			const QString clip = md ? md->text() : QApplication::clipboard()->text();
			if( !clip.isEmpty() ) {
				const bool isBox = md && md->hasFormat(QString::fromLatin1(TextCursor::kBoxMimeType));
				const bool isLine = !isBox && clip.endsWith(QChar('\n'));
				RegisterEntry clipEntry{clip, isLine, isBox};
				appendRow(out, QChar('+'), clipEntry);
			}
		}
		if( cb.showOutput )
			cb.showOutput(out);
		return;
	}

	if( !edit || !doc ) {
		if( cb.showStatus ) cb.showStatus(QStringLiteral("No open document"));
		return;
	}

	//	:{range}d / :{range}y
	if( exCmdMatch(cmd, "d", "delete") || exCmdMatch(cmd, "y", "yank") ) {
		const int l1 = qBound(0, rangeStart - 1, totalLines - 1);
		const int l2 = qBound(l1, rangeEnd - 1, totalLines - 1);
		applyOperatorRange(edit, cmd[0], doc->lineMgr().lineStartPos(l1), doc->lineMgr().lineStartPos(l2), true, false);
		return;
	}

	//	:{range}p / :{range}P / :{range}nu[mber]
	if( cmd == QStringLiteral("p") || exCmdMatch(cmd, "pr", "print")
		|| cmd == QStringLiteral("P") || exCmdMatch(cmd, "nu", "number") ) {
		const bool withNum = (cmd == QStringLiteral("P") || exCmdMatch(cmd, "nu", "number"));
		const int l1 = qBound(0, rangeStart - 1, totalLines - 1);
		const int l2 = qBound(l1, rangeEnd - 1, totalLines - 1);
		QString out;
		for( int ln = l1; ln <= l2; ++ln ) {
			if( withNum )
				out += QStringLiteral("%1: %2\n").arg(ln + 1, 4).arg(lineTextWithoutNl(*doc, ln));
			else
				out += lineTextWithoutNl(*doc, ln) + QLatin1Char('\n');
		}
		if( cb.showOutput && !out.isEmpty() )
			cb.showOutput(out);
		return;
	}

	//	:{range}s/pat/rep/[g][i]
	if( exCmdMatch(cmd, "s", "substitute") ) {
		const QString rest = text.mid(ix);
		if( rest.isEmpty() ) return;
		const QChar delim = rest[0];
		auto splitNext = [&](qsizetype &p) -> QString {
			QString out;
			while( p < rest.size() && rest[p] != delim ) {
				if( rest[p] == QChar('\\') && p + 1 < rest.size() ) {
					if( rest[p + 1] == delim ) {
						out.append(delim);
					} else {
						out.append(rest[p]);
						out.append(rest[p + 1]);
					}
					p += 2;
				} else {
					out.append(rest[p++]);
				}
			}
			if( p < rest.size() && rest[p] == delim ) ++p;
			return out;
		};
		qsizetype p = 1;
		QString pat = splitNext(p);
		if( pat.isEmpty() ) pat = m_lastSearchPat;
		if( pat.isEmpty() ) return;
		const QString rep = splitNext(p);
		const QString flags = rest.mid(p);
		const bool global = flags.contains(QChar('g'));
		const bool icase = flags.contains(QChar('i'));
		const QRegularExpression re(pat, icase ? QRegularExpression::CaseInsensitiveOption : QRegularExpression::NoPatternOption);
		if( !re.isValid() ) {
			if( cb.showStatus ) cb.showStatus(QStringLiteral("Invalid regex: %1").arg(pat));
			return;
		}
		const int l1 = qBound(0, rangeStart - 1, totalLines - 1);
		const int l2 = qBound(l1, rangeEnd - 1, totalLines - 1);
		int count = 0;
		int lastChangedLn = -1;
		doc->undoMgr().openBlock();
		for( int ln = l2; ln >= l1; --ln ) {
			const QString orig = lineTextWithoutNl(*doc, ln);
			QString replaced;
			if( global ) {
				auto it = re.globalMatch(orig);
				qsizetype last = 0;
				bool lineMatched = false;
				while( it.hasNext() ) {
					const auto m = it.next();
					replaced += orig.mid(last, m.capturedStart() - last);
					replaced += expandExReplace(rep, m);
					last = m.capturedEnd();
					lineMatched = true;
					++count;
				}
				if( !lineMatched ) continue;
				replaced += orig.mid(last);
			} else {
				const auto m = re.match(orig);
				if( !m.hasMatch() ) continue;
				replaced = orig.left(m.capturedStart()) + expandExReplace(rep, m) + orig.mid(m.capturedEnd());
				++count;
			}
			const TextDocument::pos_t ls = doc->lineMgr().lineStartPos(ln);
			const TextDocument::pos_t le = doc->lineMgr().lineEndPos(ln);
			doc->erase(ls, le);
			doc->insert(ls, replaced);
			if( lastChangedLn < 0 )
				lastChangedLn = ln;
			else
				lastChangedLn += static_cast<int>(replaced.count(QChar('\n')));
		}
		doc->undoMgr().closeBlock();
		if( count > 0 )
			doc->undoMgr().setFlag(UndoAction::FLAG_SHIFT);
		if( count > 0 && lastChangedLn >= 0 ) {
			TextCursor c = edit->textCursor();
			c.setPosition(firstNonBlankPos(*doc, qMin(lastChangedLn, doc->lineMgr().lineCount() - 1)));
			edit->setTextCursor(c);
			edit->notifyTextChanged();
		}
		if( cb.showStatus )
			cb.showStatus(QStringLiteral("%1 substitution(s)").arg(count));
		return;
	}

	//	:{range}g/pat/d または :v/pat/d
	if( cmd == QStringLiteral("g") || cmd == QStringLiteral("global") || cmd == QStringLiteral("v") ) {
		if( m_inGlobalCmd ) {
			if( cb.showStatus ) cb.showStatus(QStringLiteral("Cannot nest global command"));
			return;
		}
		const bool invert = (cmd == QStringLiteral("v")) ^ bang;
		const QString rest = text.mid(ix);
		if( rest.isEmpty() ) return;
		const QChar delim = rest[0];
		qsizetype p = 1;
		QString pat;
		while( p < rest.size() && rest[p] != delim ) {
			if( rest[p] == QChar('\\') && p + 1 < rest.size() ) {
				if( rest[p + 1] == delim ) {
					pat.append(delim);
				} else {
					pat.append(rest[p]);
					pat.append(rest[p + 1]);
				}
				p += 2;
			} else {
				pat.append(rest[p++]);
			}
		}
		if( p < rest.size() && rest[p] == delim ) ++p;
		if( pat.isEmpty() ) pat = m_lastSearchPat;
		if( pat.isEmpty() ) return;
		QString subCmd = rest.mid(p).trimmed();
		if( subCmd.isEmpty() )
			subCmd = QStringLiteral("p");
		const QRegularExpression re(pat);
		if( !re.isValid() ) {
			if( cb.showStatus ) cb.showStatus(QStringLiteral("Invalid regex: %1").arg(pat));
			return;
		}
		m_lastSearchPat = pat;
		const int l1 = hasRange ? qBound(0, rangeStart - 1, totalLines - 1) : 0;
		const int l2 = hasRange ? qBound(l1, rangeEnd - 1, totalLines - 1) : (totalLines - 1);
		if( exCmdMatch(subCmd, "d", "delete") ) {
			int delCount = 0;
			int lastDelOrigLn = -1;
			QStringList deletedLinesRev;
			doc->undoMgr().openBlock();
			for( int ln = l2; ln >= l1; --ln ) {
				const bool matched = re.match(lineTextWithoutNl(*doc, ln)).hasMatch();
				if( matched != invert ) {
					if( lastDelOrigLn < 0 ) lastDelOrigLn = ln;
					deletedLinesRev.push_back(lineTextWithoutNl(*doc, ln));
					TextDocument::pos_t ds = doc->lineMgr().lineStartPos(ln);
					TextDocument::pos_t de = (ln + 1 < doc->lineMgr().lineCount())
						? doc->lineMgr().lineStartPos(ln + 1)
						: doc->lineMgr().lineEndPos(ln);
					if( ln + 1 >= doc->lineMgr().lineCount() && ds > 0 && doc->characterAt(ds - 1) == QChar('\n') )
						--ds;
					doc->erase(ds, de);
					++delCount;
				}
			}
			doc->undoMgr().closeBlock();
			if( delCount > 0 ) {
				QString deletedText;
				for( qsizetype i = deletedLinesRev.size() - 1; i >= 0; --i ) {
					deletedText += deletedLinesRev[i];
					deletedText += QChar('\n');
				}
				storeRegister(QChar(), deletedText, true, true);
				int effLines = doc->lineMgr().lineCount();
				if( effLines > 1 && doc->lineMgr().lineLength(effLines - 1) == 0 )
					--effLines;
				const int finalLn = qBound(0, lastDelOrigLn - (delCount - 1), qMax(0, effLines - 1));
				TextCursor c = edit->textCursor();
				c.setPosition(firstNonBlankPos(*doc, finalLn));
				edit->setTextCursor(c);
				edit->notifyTextChanged();
			}
			if( cb.showStatus )
				cb.showStatus(QStringLiteral("%1 line(s) deleted").arg(delCount));
			return;
		}
		if( subCmd == QStringLiteral("p") || subCmd == QStringLiteral("print")
			|| subCmd == QStringLiteral("P") || subCmd == QStringLiteral("nu") || subCmd == QStringLiteral("number") ) {
			const bool withNum = (subCmd == QStringLiteral("P") || subCmd == QStringLiteral("nu") || subCmd == QStringLiteral("number"));
			QString out;
			for( int ln = l1; ln <= l2; ++ln ) {
				const bool matched = re.match(lineTextWithoutNl(*doc, ln)).hasMatch();
				if( matched != invert ) {
					if( withNum )
						out += QStringLiteral("%1: %2\n").arg(ln + 1, 4).arg(lineTextWithoutNl(*doc, ln));
					else
						out += lineTextWithoutNl(*doc, ln) + QLatin1Char('\n');
				}
			}
			if( cb.showOutput && !out.isEmpty() )
				cb.showOutput(out);
			return;
		}
		//	タブ破棄・文書切替を伴うコマンドは :g 内での Use-After-Free を防ぐため禁止
		{
			qsizetype si = 0;
			while( si < subCmd.size() && subCmd[si].isLetter() ) ++si;
			const QString subName = subCmd.left(si);
			if( exCmdMatch(subName, "q", "quit") || exCmdMatch(subName, "qa", "qall")
				|| exCmdMatch(subName, "wqa", "wqall") || exCmdMatch(subName, "xa", "xall")
				|| subName == QStringLiteral("wq")
				|| exCmdMatch(subName, "x", "xit") || exCmdMatch(subName, "e", "edit")
				|| subName == QStringLiteral("new") || subName == QStringLiteral("enew") ) {
				if( cb.showStatus ) cb.showStatus(QStringLiteral("Command not allowed in :g: %1").arg(subName));
				return;
			}
		}
		//	任意 Ex コマンド（:g/pat/s/.../ 等）をマッチ行に対して逆順実行（行数増減による上位行ズレを防止）
		QVector<int> matchedLines;
		for( int ln = l1; ln <= l2; ++ln ) {
			const bool matched = re.match(lineTextWithoutNl(*doc, ln)).hasMatch();
			if( matched != invert )
				matchedLines.push_back(ln + 1);
		}
		if( !matchedLines.isEmpty() ) {
			QPointer<TextEdit> editGuard(edit);
			ExCallbacks subCb = cb;
			subCb.showStatus = nullptr;
			subCb.saveAll = nullptr;
			subCb.closeTab = nullptr;
			subCb.closeAll = nullptr;
			subCb.openFile = nullptr;
			subCb.newTab = nullptr;
			const int linesBefore = doc->lineMgr().lineCount();
			m_inGlobalCmd = true;
			doc->undoMgr().openBlock();
			for( int k = static_cast<int>(matchedLines.size()) - 1; k >= 0; --k ) {
				if( !editGuard )
					return;
				executeExCommand(editGuard, QStringLiteral("%1 %2").arg(matchedLines[k]).arg(subCmd), subCb);
			}
			if( !editGuard )
				return;
			m_inGlobalCmd = false;
			doc->undoMgr().closeBlock();
			doc->undoMgr().setFlag(UndoAction::FLAG_SHIFT);
			const int lineDelta = doc->lineMgr().lineCount() - linesBefore;
			const int lastLn = qBound(0, matchedLines.last() - 1 + lineDelta, qMax(0, doc->lineMgr().lineCount() - 1));
			TextCursor c = editGuard->textCursor();
			c.setPosition(firstNonBlankPos(*doc, lastLn));
			editGuard->setTextCursor(c);
			editGuard->notifyTextChanged();
		}
		if( cb.showStatus )
			cb.showStatus(QStringLiteral("%1 line(s) matched").arg(matchedLines.size()));
		return;
	}

	if( cb.showStatus )
		cb.showStatus(QStringLiteral("Unknown ex command: :%1").arg(text));
}

QString ViEngine::cheatSheet()
{
	return QStringLiteral(R"(viMarkdown — Vi Cheat Sheet
 
MODE
  i/a/o/O  insert before/after/below/above   I/A         line start/end
  s/S/cc   delete char/line and insert       Esc/Ctrl-[  normal mode
  v/V/gb   visual / line / BOX mode          gv          reselect last visual
  gi       resume insert at last pos         R           replace mode
  gb ops   hjkl/arrows free cursor, I/A insert/append all rows, y/p box yank/put
           d/x/Del fill spaces, Ctrl-Del/BS delete & shift left
  gl/gL    keisen mode thin/thick (hjkl draw, HJKL erase, Esc normal)
 
MOTION
  h/j/k/l  left/down/up/right                0/^/$       line start(col0)/nonblank/end
  w/W/b/B  next/prev word/WORD               gg/G/{n}G   top/bottom/line n
  e/E      end of word/WORD                  H/M/L       screen top/mid/bottom
  f/F{c}   find char fwd/bwd (+full-width)   ]]/[[       next/prev heading
  t/T{c}   till char fwd/bwd (+full-width)   ;/,         repeat f/F/t/T fwd/rev
  +/-      next/prev line (nonblank)         %           matching bracket (+full-width)
  gj/gk    down/up by display line           g0/g^/g$    display line start/nonblank/end
  ]c/[c    next/prev diff hunk (diff mode)   ]w/[w       next/prev diff word (diff mode)
  dp/do    diff put/obtain hunk (diff mode)  dP/dO       diff put/obtain word (diff mode)
  gt/gT/{n}gt next/prev/n-th tab             gf          open file path under cursor
 
EDIT
  x/X      del char at/before                r{c}/R      replace char / mode
  D/dd     del to EOL / del line             C/cc        change to EOL / change line
  d{m}     del to motion                     c{m}        change to motion
  yy/Y     yank line                         y{m}        yank to motion
  du/cu/yu del/chg/yank subword (snake/Camel)
  p/P      paste after/before                J / gJ      join lines (space / no space)
  >>/<<    indent/unindent                   ~           toggle case
  u        undo                              U / Ctrl-r  redo
  .        repeat last edit                  ZZ / ZQ     save&close / force close
 
REGISTERS  (prefix "{r} before y/d/c/x/p/P, works in Normal & Visual)
  "{a-z}   named register (overwrite)        "{A-Z}      append to named register a-z
  "" / "0  unnamed / last yank only          "1-"9       delete history (newest first)
  "_       black hole (discard)              "+ / "*     system clipboard
  @{a-z}   execute register as vi commands   @@          repeat last @ register
  :reg     display register contents         :reg {r}    display specified register(s)
 
MARKS  (auto-tracked on edit/undo)
  m{a-z}   set mark a-z at cursor            `{a-z}      jump to mark (exact pos)
  '{a-z}   jump to mark line (nonblank)      `` / ''     jump back to prev position
 
TEXT OBJECTS  (after d/c/y/>/< or in Visual: i = inner, a = around)
  iw / aw  word / a word (+space)            iW / aW     WORD / a WORD (+space)
  i( / a(  () / （） (also i)/a)/ib/ab)      i[ / a[     [] / ［］「」『』【】〔〕
  i{ / a{  {} / ｛｝ (also i}/a}/iB/aB)      i< / a<     <> / ＜＞〈〉《》
  i" / a"  "..." / “...”                     i' / a'     '...' / ‘...’
  i` / a`  `...` (inline code)               ip / ap     paragraph / +blank lines
 
SEARCH
  /{pat}   incremental search forward        ?{pat}      incremental search backward
  */#      search word under cursor fwd/bwd  n/N         next/prev match
 
SCROLL / FOLD
  Ctrl-f/b page down/up                      Ctrl-d/u    half-page down/up
  z. / zz  center                            zEnter / zt to top
  z- / zb  to bottom                         h (col0)    toggle heading fold
  za       toggle fold                       zc / zo     close / open fold
  zm / zr  fold more / less (by level)       zM / zR     close / open all folds
  z1-z6    fold #..###### and below          z0          open all folds
  zj / zk  next / prev foldable line
 
EX
  :w[rite] [file]     save / save as         :q[uit][!]      quit / force quit
  :qa[ll][!]          quit all / force all   :wq / :x[it]    save and quit
  :wqa[ll] / :xa[ll]  save all and quit      :e[dit] [file]  open file
  :new / :enew        new tab                :pwd / :cd dir  print / change dir
  :{n}                jump to line n         :{r}d[elete]    delete range
  :{r}y[ank]          yank range             :{r}p           print lines
  :{r}P / :{r}nu[mber] print with line nums  :noh[lsearch]   clear search highlight
  :{r}s/pat/rep/[g][i] substitute            :{r}g[!]/pat/cmd / :v/pat/cmd  global
  Up/Down             command history
 
  Range {r} modifiers:
    {num}   line num         .  current line     $  last line     %  all lines
    '{a-z}  mark line        /pat/ match fwd     ?pat? match bwd  +n/-n relative offset
    , / ;   range separator
 
COUNT  {n}{cmd} repeats n times.  {n}op{m}move multiplies (2d3w = 6 words).
)");
}
