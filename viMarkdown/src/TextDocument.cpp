#include "TextDocument.h"
#include "TextCursor.h"

//----------------------------------------------------------------------
//	TextDocument: 登録カーソルへの編集通知
//	（TextCursor のメソッドを呼ぶため、完全型の見えるここに置く）
//----------------------------------------------------------------------

void TextDocument::adjustCursorsForInsert(pos_t pos, pos_t len)
{
	for( TextCursor *c : m_cursors )
		c->adjustForInsert(pos, len);
	if( len > 0 ) {
		for( pos_t &m : m_marks ) {
			if( m >= pos ) m += len;
		}
		if( m_prevJumpPos >= pos )
			m_prevJumpPos += len;
		if( m_lastInsertPos >= pos )
			m_lastInsertPos += len;
	}
}

void TextDocument::adjustCursorsForErase(pos_t pos1, pos_t pos2)
{
	for( TextCursor *c : m_cursors )
		c->adjustForErase(pos1, pos2);
	if( pos2 > pos1 ) {
		const pos_t delLen = pos2 - pos1;
		auto adj = [pos1, pos2, delLen](pos_t &m) {
			if( m < 0 ) return;
			if( m >= pos2 ) m -= delLen;
			else if( m > pos1 ) m = pos1;
		};
		for( pos_t &m : m_marks )
			adj(m);
		adj(m_prevJumpPos);
		adj(m_lastInsertPos);
	}
}

void TextDocument::adjustCursorsReset()
{
	for( TextCursor *c : m_cursors )
		c->adjustReset();
	clearMarks();
}
