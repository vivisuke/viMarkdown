#pragma once

#include "TextDocument.h"
#include "LineBlock.h"

#include <QChar>
#include <QString>
#include <QStringList>

//----------------------------------------------------------------------
//	TextCursor: QTextCursor に対応するカーソル
//
//	・文書への参照と位置・アンカー（選択の起点）を保持する
//	・文書が他のカーソルや直接編集で変更されると、TextDocument からの通知で
//	  位置・アンカーが自動調整される。調整規則：
//	    挿入：挿入位置より後ろは後退する。挿入位置ちょうどは動かない
//	          （後続の文字に付く）
//	    削除：範囲内は範囲先頭へクランプ、範囲の後ろは前進する
//	・selectedText() は '\n' をそのまま含む（QTextCursor の U+2029 置換はしない）
//	・Up / Down の目標カラムは表示幅（半角単位）で保持する
//	・単語単位の移動（NextWord / PreviousWord）は viMarkdown と同じ文字種境界に従う
//----------------------------------------------------------------------

class TextCursor
{
public:
	typedef TextDocument::pos_t pos_t;
	static constexpr const char *kBoxMimeType = "application/x-vimarkdown-box";

	enum MoveMode { MoveAnchor, KeepAnchor };
	enum MoveOperation {
		Left, Right, Up, Down,
		UpLine, DownLine,	//	論理行単位（目標カラムは文字単位で保持）
		NextWord, PreviousWord,	//	単語単位（viMarkdown 互換の文字種境界）
		StartOfLine, EndOfLine, Start, End,
	};

	TextCursor() : m_doc(nullptr), m_pos(0), m_anchor(0), m_goalColumn(-1), m_goalLineColumn(-1), m_boxSelection(false) {}
	explicit TextCursor(TextDocument *doc) : m_doc(doc), m_pos(0), m_anchor(0), m_goalColumn(-1), m_goalLineColumn(-1), m_boxSelection(false) {
		if( m_doc != nullptr ) m_doc->registerCursor(this);
	}
	TextCursor(TextDocument *doc, pos_t pos) : m_doc(doc), m_pos(0), m_anchor(0), m_goalColumn(-1), m_goalLineColumn(-1), m_boxSelection(false) {
		if( m_doc != nullptr ) {
			m_doc->registerCursor(this);
			m_pos = m_anchor = clampPos(pos);
		}
	}
	TextCursor(const TextCursor &o)
		: m_doc(o.m_doc), m_pos(o.m_pos), m_anchor(o.m_anchor), m_goalColumn(o.m_goalColumn), m_goalLineColumn(o.m_goalLineColumn), m_boxSelection(o.m_boxSelection)
		, m_hasVirtualBox(o.m_hasVirtualBox), m_vBoxTopVL(o.m_vBoxTopVL), m_vBoxBotVL(o.m_vBoxBotVL), m_vBoxLeftCol(o.m_vBoxLeftCol), m_vBoxRightCol(o.m_vBoxRightCol) {
		if( m_doc != nullptr ) m_doc->registerCursor(this);
	}
	TextCursor& operator=(const TextCursor &o) {
		if( this != &o ) {
			if( m_doc != nullptr ) m_doc->unregisterCursor(this);
			m_doc = o.m_doc; m_pos = o.m_pos; m_anchor = o.m_anchor; m_goalColumn = o.m_goalColumn; m_goalLineColumn = o.m_goalLineColumn; m_boxSelection = o.m_boxSelection;
			m_hasVirtualBox = o.m_hasVirtualBox; m_vBoxTopVL = o.m_vBoxTopVL; m_vBoxBotVL = o.m_vBoxBotVL; m_vBoxLeftCol = o.m_vBoxLeftCol; m_vBoxRightCol = o.m_vBoxRightCol;
			if( m_doc != nullptr ) m_doc->registerCursor(this);
		}
		return *this;
	}
	~TextCursor() {
		if( m_doc != nullptr ) m_doc->unregisterCursor(this);
	}

	bool isNull() const { return m_doc == nullptr; }
	TextDocument* document() const { return m_doc; }

	//	位置・選択
	pos_t position() const { return m_pos; }
	pos_t anchor() const { return m_anchor; }
	bool hasSelection() const { return m_pos != m_anchor || (m_boxSelection && m_hasVirtualBox); }
	void setBoxSelection(bool enabled) { m_boxSelection = enabled; if( !enabled ) m_hasVirtualBox = false; }
	void setVirtualBoxBounds(int topVL, int botVL, int leftCol, int rightCol) {
		m_boxSelection = true;
		m_hasVirtualBox = true;
		m_vBoxTopVL = topVL < 0 ? 0 : topVL;
		m_vBoxBotVL = botVL < m_vBoxTopVL ? m_vBoxTopVL : botVL;
		m_vBoxLeftCol = leftCol < 0 ? 0 : leftCol;
		m_vBoxRightCol = rightCol < m_vBoxLeftCol ? m_vBoxLeftCol : rightCol;
	}
	bool hasVirtualBoxBounds() const { return m_boxSelection && m_hasVirtualBox; }
	bool boxSelectionMode() const { return m_boxSelection; }
	bool isBoxSelection() const { return m_boxSelection && hasSelection(); }
	bool boxSelectionViewBounds(int &outTopVL, int &outBotVL, int &outLeftCol, int &outRightCol) const {
		if( m_doc == nullptr || !isBoxSelection() ) return false;
		if( m_hasVirtualBox ) {
			outTopVL = m_vBoxTopVL;
			outBotVL = m_vBoxBotVL;
			outLeftCol = m_vBoxLeftCol;
			outRightCol = m_vBoxRightCol;
			return true;
		}
		const ViewLineMgr &mgr = m_doc->lineMgr();
		if( mgr.viewLineCount() <= 0 ) return false;
		const int vlA = mgr.viewLineAtPos(m_anchor);
		const int vlP = mgr.viewLineAtPos(m_pos);
		const int colA = displayColumn(m_anchor);
		const int colP = displayColumn(m_pos);
		outTopVL = vlA < vlP ? vlA : vlP;
		outBotVL = vlA < vlP ? vlP : vlA;
		outLeftCol = colA < colP ? colA : colP;
		outRightCol = colA < colP ? colP : colA;
		return true;
	}
	bool boxSelectionLineSpan(int vl, int leftCol, int rightCol, pos_t &outStart, pos_t &outEnd, int &outWidth) const {
		outStart = outEnd = 0;
		outWidth = 0;
		if( m_doc == nullptr || rightCol <= leftCol ) return false;
		const ViewLineMgr &mgr = m_doc->lineMgr();
		if( vl < 0 || vl >= mgr.viewLineCount() ) return false;
		const pos_t ls = mgr.viewLineStartPos(vl);
		const pos_t len = mgr.viewLineLength(vl);
		int col = 0;
		pos_t firstPos = -1;
		pos_t lastEnd = -1;
		int spanWidth = 0;
		for( pos_t i = 0; i < len; ++i ) {
			const QChar ch = m_doc->characterAt(ls + i);
			if( ch == QChar('\n') || ch == QChar('\r') )
				break;
			const int cw = mgr.charWidth(ch, col);
			const int cStart = col;
			const int cEnd = col + cw;
			if( cEnd > leftCol && cStart < rightCol ) {
				if( firstPos < 0 ) firstPos = ls + i;
				lastEnd = ls + i + 1;
				spanWidth += cw;
			}
			col = cEnd;
			if( col >= rightCol )
				break;
		}
		if( firstPos < 0 || lastEnd <= firstPos )
			return false;
		outStart = firstPos;
		outEnd = lastEnd;
		outWidth = spanWidth;
		return true;
	}
	pos_t selectionStart() const { return m_pos < m_anchor ? m_pos : m_anchor; }
	pos_t selectionEnd() const { return m_pos < m_anchor ? m_anchor : m_pos; }
	QString selectedText() const {
		if( m_doc == nullptr || !hasSelection() ) return QString();
		if( isBoxSelection() ) {
			int topVL = 0, botVL = 0, leftCol = 0, rightCol = 0;
			if( !boxSelectionViewBounds(topVL, botVL, leftCol, rightCol) )
				return QString();
			QString out;
			for( int vl = topVL; vl <= botVL; ++vl ) {
				if( vl > topVL ) out.append(QChar('\n'));
				pos_t s = 0, e = 0;
				int w = 0;
				if( boxSelectionLineSpan(vl, leftCol, rightCol, s, e, w) ) {
					for( pos_t p = s; p < e; ++p )
						out.append(m_doc->characterAt(p));
				}
			}
			return out;
		}
		pos_t s = selectionStart();
		int len = (int)(selectionEnd() - s);
		QString text;
		text.resize(len);
		for( int i = 0; i < len; ++i )
			text[i] = m_doc->characterAt(s + i);
		return text;
	}
	void clearSelection() { m_anchor = m_pos; m_boxSelection = false; m_hasVirtualBox = false; }
	void setPosition(pos_t pos, MoveMode mode = MoveAnchor) {
		if( m_doc == nullptr ) return;
		m_pos = clampPos(pos);
		if( mode == MoveAnchor ) {
			m_anchor = m_pos;
			m_boxSelection = false;
			m_hasVirtualBox = false;
		}
		m_goalColumn = -1;
		m_goalLineColumn = -1;
	}

	//	ブロック・カラム
	LineBlock block() const {
		return m_doc != nullptr ? m_doc->findBlock(m_pos) : LineBlock();
	}
	int blockNumber() const {
		return m_doc != nullptr ? m_doc->lineMgr().lineAtPos(m_pos) : -1;
	}
	int positionInBlock() const {	//	行頭からの文字数
		if( m_doc == nullptr ) return 0;
		return (int)(m_pos - m_doc->lineMgr().lineStartPos(blockNumber()));
	}
	int columnNumber() const { return positionInBlock(); }

	//	移動（移動できたら true）
	bool movePosition(MoveOperation op, MoveMode mode = MoveAnchor, int n = 1) {
		if( m_doc == nullptr ) return false;
		pos_t before = m_pos;
		for( int i = 0; i < n; ++i )
			if( !moveOnce(op, mode) ) break;
		if( mode == MoveAnchor ) {
			m_anchor = m_pos;	//	移動できなくても選択は解除される
			m_boxSelection = false;
			m_hasVirtualBox = false;
		}
		return m_pos != before;
	}

	//	編集（undo 対象）
	void insertText(const QString &text) {
		if( m_doc == nullptr || text.isEmpty() ) return;
		bool blocked = hasSelection();
		if( blocked ) m_doc->undoMgr().openBlock();
		if( hasSelection() ) removeSelectedText();
		pos_t p = m_pos;
		m_doc->insert(p, text);
		if( blocked ) m_doc->undoMgr().closeBlock();
		setPosition(p + (pos_t)text.size());
	}
	bool replaceBoxSelectionWithSpaces() {
		if( m_doc == nullptr || !isBoxSelection() ) return false;
		int topVL = 0, botVL = 0, leftCol = 0, rightCol = 0;
		if( !boxSelectionViewBounds(topVL, botVL, leftCol, rightCol) )
			return false;
		bool changed = false;
		if( rightCol > leftCol ) {
			m_doc->undoMgr().openBlock();
			for( int vl = botVL; vl >= topVL; --vl ) {
				pos_t s = 0, e = 0;
				int spanWidth = 0;
				if( boxSelectionLineSpan(vl, leftCol, rightCol, s, e, spanWidth) && e > s && spanWidth > 0 ) {
					m_doc->replace(s, e, QString(spanWidth, QChar(' ')));
					changed = true;
				}
			}
			m_doc->undoMgr().closeBlock();
			if( changed )
				m_doc->undoMgr().prohibitMergeUndo();
		}
		const int clampedVL = topVL < m_doc->lineMgr().viewLineCount() ? topVL : (m_doc->lineMgr().viewLineCount() - 1);
		if( clampedVL >= 0 )
			setPosition(posAtDisplayColumn(clampedVL, leftCol), MoveAnchor);
		else
			clearSelection();
		return changed;
	}
	void pasteBoxOverwriteAt(int startLn, int startCol, const QString &text, bool selectPasted = false) {
		if( m_doc == nullptr || text.isEmpty() ) return;
		if( startLn < 0 ) startLn = 0;
		if( startCol < 0 ) startCol = 0;
		QString norm = text;
		norm.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
		norm.replace(QChar('\r'), QChar('\n'));
		const QStringList rows = norm.split(QChar('\n'));
		if( rows.isEmpty() ) return;

		m_doc->undoMgr().openBlock();

		int maxPasteWidth = 0;
		for( int r = 0; r < rows.size(); ++r ) {
			const int targetLn = startLn + r;
			while( m_doc->lineMgr().lineCount() <= targetLn )
				m_doc->insert(m_doc->characterCount(), QStringLiteral("\n"));

			const QString &rowText = rows[r];
			int pasteWidth = 0;
			for( const QChar &ch : rowText )
				pasteWidth += m_doc->lineMgr().charWidth(ch, startCol + pasteWidth);
			if( pasteWidth > maxPasteWidth )
				maxPasteWidth = pasteWidth;
			if( pasteWidth <= 0 )
				continue;

			const ViewLineMgr &mgr = m_doc->lineMgr();
			const pos_t lineStart = mgr.lineStartPos(targetLn);
			const pos_t lineEnd = mgr.lineEndPos(targetLn);
			const int endCol = startCol + pasteWidth;

			int col = 0;
			pos_t firstPos = -1;
			pos_t lastEnd = -1;
			int leftPad = 0;
			int rightPad = 0;
			for( pos_t p = lineStart; p < lineEnd; ++p ) {
				const QChar ch = m_doc->characterAt(p);
				const int cw = mgr.charWidth(ch, col);
				const int cStart = col;
				const int cEnd = col + cw;
				if( cEnd > startCol && cStart < endCol ) {
					if( firstPos < 0 ) {
						firstPos = p;
						if( cStart < startCol )
							leftPad = startCol - cStart;
					}
					lastEnd = p + 1;
					rightPad = (cEnd > endCol) ? (cEnd - endCol) : 0;
				}
				col = cEnd;
				if( col >= endCol )
					break;
			}

			if( firstPos < 0 ) {
				QString ins;
				if( col < startCol )
					ins.append(QString(startCol - col, QChar(' ')));
				ins.append(rowText);
				m_doc->insert(lineEnd, ins);
			} else {
				QString repl;
				if( leftPad > 0 )
					repl.append(QString(leftPad, QChar(' ')));
				repl.append(rowText);
				if( rightPad > 0 )
					repl.append(QString(rightPad, QChar(' ')));
				m_doc->replace(firstPos, lastEnd, repl);
			}
		}

		m_doc->undoMgr().closeBlock();
		m_doc->undoMgr().prohibitMergeUndo();

		const ViewLineMgr &mgr = m_doc->lineMgr();
		auto posAtLineCol = [&](int ln, int targetCol) -> pos_t {
			const pos_t ls = mgr.lineStartPos(ln);
			const pos_t le = mgr.lineEndPos(ln);
			int col = 0;
			pos_t p = ls;
			while( p < le && col < targetCol ) {
				col += mgr.charWidth(m_doc->characterAt(p), col);
				++p;
			}
			return p;
		};
		if( startLn < mgr.lineCount() ) {
			const pos_t topLeftPos = posAtLineCol(startLn, startCol);
			if( selectPasted && maxPasteWidth > 0 ) {
				const int endLn = (startLn + (int)rows.size() - 1) < mgr.lineCount()
					? (startLn + (int)rows.size() - 1)
					: (mgr.lineCount() - 1);
				const pos_t botRightPos = posAtLineCol(endLn, startCol + maxPasteWidth);
				setPosition(topLeftPos, MoveAnchor);
				setPosition(botRightPos, KeepAnchor);
				setBoxSelection(true);
			} else {
				setPosition(topLeftPos, MoveAnchor);
			}
		} else {
			clearSelection();
		}
	}
	void pasteBoxOverwrite(const QString &text, bool selectPasted = false) {
		if( m_doc == nullptr || text.isEmpty() ) return;
		m_doc->undoMgr().openBlock();
		if( isBoxSelection() )
			replaceBoxSelectionWithSpaces();
		else if( hasSelection() )
			clearSelection();

		const int startLn = m_doc->lineMgr().lineAtPos(m_pos);
		int startCol = 0;
		{
			const ViewLineMgr &mgr = m_doc->lineMgr();
			const pos_t ls = mgr.lineStartPos(startLn);
			for( pos_t p = ls; p < m_pos; ++p )
				startCol += mgr.charWidth(m_doc->characterAt(p), startCol);
		}
		pasteBoxOverwriteAt(startLn, startCol, text, selectPasted);
		m_doc->undoMgr().closeBlock();
		m_doc->undoMgr().prohibitMergeUndo();
	}
	void removeSelectedText() {
		if( m_doc == nullptr || !hasSelection() ) return;
		if( isBoxSelection() ) {
			int topVL = 0, botVL = 0, leftCol = 0, rightCol = 0;
			if( boxSelectionViewBounds(topVL, botVL, leftCol, rightCol) ) {
				m_doc->undoMgr().openBlock();
				for( int vl = botVL; vl >= topVL; --vl ) {
					pos_t s = 0, e = 0;
					int w = 0;
					if( boxSelectionLineSpan(vl, leftCol, rightCol, s, e, w) && e > s )
						m_doc->erase(s, e);
				}
				m_doc->undoMgr().closeBlock();
				m_doc->undoMgr().prohibitMergeUndo();
				const int clampedVL = topVL < m_doc->lineMgr().viewLineCount() ? topVL : (m_doc->lineMgr().viewLineCount() - 1);
				if( clampedVL >= 0 )
					setPosition(posAtDisplayColumn(clampedVL, leftCol), MoveAnchor);
				else
					clearSelection();
				return;
			}
		}
		m_doc->erase(selectionStart(), selectionEnd());	//	調整で位置・アンカーとも開始位置へ
		m_boxSelection = false;
		m_hasVirtualBox = false;
		m_goalColumn = -1;
		m_goalLineColumn = -1;
	}
	void deleteChar() {	//	カーソル位置の文字を削除（前方削除）
		if( m_doc == nullptr ) return;
		if( hasSelection() ) { removeSelectedText(); return; }
		if( m_pos < m_doc->characterCount() ) m_doc->erase(m_pos);
		m_goalColumn = -1;
		m_goalLineColumn = -1;
	}
	void deletePreviousChar() {	//	カーソル直前の文字を削除（BS）
		if( m_doc == nullptr ) return;
		if( hasSelection() ) { removeSelectedText(); return; }
		if( m_pos > 0 ) m_doc->erase(m_pos - 1);	//	調整で位置も前へ
		m_goalColumn = -1;
		m_goalLineColumn = -1;
	}
	void beginEditBlock() { if( m_doc != nullptr ) m_doc->undoMgr().openBlock(); }
	void endEditBlock() { if( m_doc != nullptr ) m_doc->undoMgr().closeBlock(); }

	bool operator==(const TextCursor &o) const {
		return m_doc == o.m_doc && m_pos == o.m_pos && m_anchor == o.m_anchor;
	}
	bool operator!=(const TextCursor &o) const { return !(*this == o); }

private:
	friend class TextDocument;

	//	TextDocument からの編集通知
	void adjustForInsert(pos_t pos, pos_t len) {
		if( m_pos > pos ) m_pos += len;
		if( m_anchor > pos ) m_anchor += len;
		m_goalColumn = -1;
		m_goalLineColumn = -1;
	}
	void adjustForErase(pos_t pos1, pos_t pos2) {
		m_pos = adjustOne(m_pos, pos1, pos2);
		m_anchor = adjustOne(m_anchor, pos1, pos2);
		m_goalColumn = -1;
		m_goalLineColumn = -1;
	}
	void adjustReset() {
		m_pos = m_anchor = 0;
		m_boxSelection = false;
		m_hasVirtualBox = false;
		m_goalColumn = -1;
		m_goalLineColumn = -1;
	}
	static pos_t adjustOne(pos_t p, pos_t pos1, pos_t pos2) {
		if( p <= pos1 ) return p;
		if( p >= pos2 ) return p - (pos2 - pos1);
		return pos1;
	}

	pos_t clampPos(pos_t pos) const {
		if( m_doc == nullptr || pos < 0 ) return 0;
		pos_t sz = m_doc->characterCount();
		return pos < sz ? pos : sz;
	}
	void moveTo(pos_t pos, MoveMode mode) {
		m_pos = clampPos(pos);
		if( mode == MoveAnchor ) {
			m_anchor = m_pos;
			m_boxSelection = false;
			m_hasVirtualBox = false;
		}
	}
	int displayColumn(pos_t pos) const {	//	表示行内での表示カラム（半角単位）
		const ViewLineMgr &mgr = m_doc->lineMgr();
		int viewLine = mgr.viewLineAtPos(pos);
		pos_t s = mgr.viewLineStartPos(viewLine);
		int col = 0;
		for( pos_t i = s; i < pos; ++i )
			col += mgr.charWidth(m_doc->characterAt(i), col);
		return col;
	}
	pos_t posAtDisplayColumn(int viewLine, int goal) const {
		const ViewLineMgr &mgr = m_doc->lineMgr();
		pos_t s = mgr.viewLineStartPos(viewLine);
		pos_t len = mgr.viewLineLength(viewLine);
		int col = 0;
		pos_t i = 0;
		while( i < len && col < goal ) {
			col += mgr.charWidth(m_doc->characterAt(s + i), col);
			++i;
		}
		return s + i;
	}
	enum CharType {
		Type_Other,
		Type_Space,
		Type_NewLine,
		Type_Kanji,
		Type_Hiragana,
		Type_Katakana,
		Type_HalfAlphaNum,
		Type_FullSymbol,
	};
	static CharType charType(QChar ch) {
		if( ch == QChar('\n') ) return Type_NewLine;
		if( ch == QChar(' ') || ch == QChar('\t') || ch == QChar(0x3000) ) return Type_Space;
		ushort u = ch.unicode();
		if( (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9') || u == '_' )
			return Type_HalfAlphaNum;
		if( u >= 0x3041 && u <= 0x309F ) return Type_Hiragana;
		if( (u >= 0x30A0 && u <= 0x30FF) || (u >= 0xFF66 && u <= 0xFF9F) ) return Type_Katakana;
		if( (u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF) || (u >= 0xF900 && u <= 0xFAFF) || u == 0x3005 )
			return Type_Kanji;
		if( u >= 0x3000 ) return Type_FullSymbol;
		return Type_Other;
	}
	bool moveOnce(MoveOperation op, MoveMode mode) {
		const ViewLineMgr &mgr = m_doc->lineMgr();
		switch( op ) {
		case Left:
			if( m_pos <= 0 ) return false;
			moveTo(m_pos - 1, mode);
			break;
		case Right:
			if( m_pos >= m_doc->characterCount() ) return false;
			moveTo(m_pos + 1, mode);
			break;
		case NextWord: {
			pos_t sz = m_doc->characterCount();
			if( m_pos >= sz ) return false;
			pos_t pos = m_pos;
			CharType startType = charType(m_doc->characterAt(pos));
			if( startType == Type_NewLine ) {
				++pos;
			} else {
				while( pos < sz && charType(m_doc->characterAt(pos)) == startType )
					++pos;
			}
			if( startType != Type_Space ) {
				while( pos < sz && charType(m_doc->characterAt(pos)) == Type_Space )
					++pos;
			}
			moveTo(pos, mode);
			break;
		}
		case PreviousWord: {
			if( m_pos <= 0 ) return false;
			pos_t pos = m_pos;
			bool blankLine = false;
			CharType type;
			while( (type = charType(m_doc->characterAt(pos - 1))) == Type_Space || type == Type_NewLine ) {
				if( --pos == 0 ) break;
				if( type == Type_NewLine && mgr.lineLength(mgr.lineAtPos(pos)) == 0 ) {
					blankLine = true;
					break;
				}
			}
			if( pos > 0 && !blankLine ) {
				type = charType(m_doc->characterAt(--pos));
				while( pos > 0 && charType(m_doc->characterAt(pos - 1)) == type )
					--pos;
			}
			moveTo(pos, mode);
			break;
		}
		case StartOfLine:
			if( m_pos == mgr.lineStartPos(mgr.lineAtPos(m_pos)) ) return false;
			moveTo(mgr.lineStartPos(mgr.lineAtPos(m_pos)), mode);
			break;
		case EndOfLine: {
			pos_t e = mgr.lineStartPos(mgr.lineAtPos(m_pos)) + mgr.lineLength(mgr.lineAtPos(m_pos));
			if( m_pos == e ) return false;
			moveTo(e, mode);
			break;
		}
		case Start:
			if( m_pos == 0 ) return false;
			moveTo(0, mode);
			break;
		case End:
			if( m_pos == m_doc->characterCount() ) return false;
			moveTo(m_doc->characterCount(), mode);
			break;
		case UpLine:
		case DownLine: {
			int line = mgr.lineAtPos(m_pos);
			int target = line + (op == DownLine ? 1 : -1);
			if( target < 0 || target >= mgr.lineCount() ) return false;
			if( m_goalLineColumn < 0 ) m_goalLineColumn = (int)(m_pos - mgr.lineStartPos(line));
			pos_t tp = mgr.lineStartPos(target) + m_goalLineColumn;
			pos_t e = mgr.lineStartPos(target) + mgr.lineLength(target);
			if( tp > e ) tp = e;
			moveTo(tp, mode);
			break;
		}
		case Up:
		case Down: {
			int viewLine = mgr.viewLineAtPos(m_pos);
			int target = viewLine + (op == Down ? 1 : -1);
			if( target < 0 || target >= mgr.viewLineCount() ) return false;
			if( m_goalColumn < 0 ) m_goalColumn = displayColumn(m_pos);
			int goal = m_goalColumn;
			moveTo(posAtDisplayColumn(target, goal), mode);
			m_goalColumn = goal;	//	moveTo では消えないが、他経路に備えて保持を明示
			m_goalLineColumn = -1;	//	表示単位へ切り替えたら論理側の目標は破棄
			return true;
		}
		}
		if( op != Up && op != Down ) m_goalColumn = -1;
		if( op != UpLine && op != DownLine ) m_goalLineColumn = -1;
		return true;
	}

	TextDocument *m_doc;
	pos_t m_pos;
	pos_t m_anchor;
	int m_goalColumn;	//	Up/Down 継続時の目標カラム（表示幅単位、-1 = 未設定）
	int m_goalLineColumn;	//	UpLine/DownLine 継続時の目標カラム（文字単位、-1 = 未設定）
	bool m_boxSelection;	//	BOX（矩形）選択モード
	bool m_hasVirtualBox = false;	//	改行右・EOF下を含む仮想矩形選択
	int m_vBoxTopVL = 0;
	int m_vBoxBotVL = 0;
	int m_vBoxLeftCol = 0;
	int m_vBoxRightCol = 0;
};
