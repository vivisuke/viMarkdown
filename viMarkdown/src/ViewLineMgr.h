#pragma once

#include "LineMgr.h"

#include <QString>
#include <vector>

//----------------------------------------------------------------------
//	ViewLineMgr: LineMgr にソフト改行（折り返し）による表示行管理を加えたもの
//
//	・論理行を、行幅（半角単位、デフォルト70）で折り返した表示行に分割する
//	・文字幅：半角=1、全角=2、タブ=タブストップ（デフォルト4、次の tabWidth の倍数桁まで）
//	・全角文字が行幅を跨ぐ場合は、その文字の手前で切り、行末に空きが残る
//	・行頭・行末の禁則処理は行わない
//	・空行（長さ0の論理行）も表示行1行として数える
//	・編集時は、影響を受けた論理行だけを再ラップする
//	・表示行の開始番号（論理行ごと）は、LineMgr と同じ遅延オフセット方式で保持する
//	・利用側は ViewLineMgr のみを参照・操作する（LineMgr は基底としてのみ使う）
//----------------------------------------------------------------------

class ViewLineMgr : public LineMgr
{
public:
	ViewLineMgr() {
		m_vinfo.push_back(SegInfo());
		m_vStart.push_back(0);	//	空テキストでも論理行1行・表示行1行
	}

	//	編集（基底の論理行更新＋影響行の再ラップ）
	void insert(pos_t pos, const QChar *data, pos_t len) override {
		if( len <= 0 ) return;
		if( pos < 0 ) pos = 0;
		if( pos > size() ) pos = size();
		int line = lineAtPos(pos);
		const bool touchedFold = m_vinfo[line].folded || m_vinfo[line].hidden;
		int oldCount = segCount(line);
		int nNewLines = 0;
		for( pos_t i = 0; i < len; ++i )
			if( data[i] == QChar('\n') ) ++nNewLines;
		LineMgr::insert(pos, data, len);
		m_vinfo.insert(m_vinfo.begin() + line + 1, (size_t)nNewLines, SegInfo());
		int newTotal = 0;
		for( int ln = line; ln <= line + nNewLines; ++ln ) {
			rewrapLine(ln);
			newTotal += segCount(ln);
		}
		if( touchedFold ) {
			rebuildVisibility();
			return;
		}
		int delta = newTotal - oldCount;
		moveVGap(line + 1);
		pos_t acc = vStartAt(line);	//	この行の表示行開始番号は変わらない
		for( int i = 1; i <= nNewLines; ++i ) {
			acc += segCount(line + i - 1);
			m_vStart.insert(m_vStart.gapIndex(), acc);	//	新しい行の開始番号（真の値で保持）
		}
		m_vOffset += delta;			//	ギャップ以降の行は delta だけずれる（遅延更新）
		m_viewLineTotal += delta;
	}
	void insert(pos_t pos, QChar ch) override {
		insert(pos, &ch, 1);
	}
	void erase(pos_t pos, pos_t len) override {
		if( len <= 0 ) return;
		if( pos < 0 ) {
			len += pos;
			pos = 0;
		}
		if( pos >= size() ) return;
		if( pos + len > size() ) len = size() - pos;
		if( len <= 0 ) return;
		pos_t end = pos + len;
		int line1 = lineAtPos(pos);
		int line2 = lineAtPos(end);
		bool touchedFold = false;
		int oldCount = 0;
		for( int ln = line1; ln <= line2; ++ln ) {
			if( m_vinfo[ln].folded || m_vinfo[ln].hidden )
				touchedFold = true;
			oldCount += segCount(ln);
		}
		LineMgr::erase(pos, len);
		m_vinfo.erase(m_vinfo.begin() + line1 + 1, m_vinfo.begin() + line2 + 1);
		rewrapLine(line1);			//	結合した行を再ラップ
		if( touchedFold ) {
			rebuildVisibility();
			return;
		}
		int delta = segCount(line1) - oldCount;
		moveVGap(line1 + 1);
		for( int i = 0; i < line2 - line1; ++i )
			m_vStart.erase(m_vStart.gapIndex());	//	消えた行のエントリを除去
		m_vOffset += delta;
		m_viewLineTotal += delta;
	}
	void clear() override {
		LineMgr::clear();
		m_vinfo.clear();
		m_vinfo.push_back(SegInfo());
		m_vStart.clear();
		m_vStart.push_back(0);
		m_vOffset = 0;
		m_viewLineTotal = 1;
	}

	//	行幅（半角単位）。0以下は折り返しなし
	void setLineWidth(int width) {
		if( width == m_lineWidth ) return;
		m_lineWidth = width;
		rewrapAll();
	}
	int lineWidth() const { return m_lineWidth; }

	//	タブ幅（半角単位、デフォルト4、最小1）
	void setTabWidth(int width) {
		if( width < 1 ) width = 1;
		if( width == m_tabWidth ) return;
		m_tabWidth = width;
		rewrapAll();
	}
	int tabWidth() const { return m_tabWidth; }

	//	Diff カラム揃え用の仮想ダミー幅（半角単位）
	struct InlineColPad {
		pos_t offset = 0;
		int cols = 0;
	};
	void clearInlineColPads() {
		bool any = false;
		for( auto &info : m_vinfo ) {
			if( !info.inlinePads.empty() ) {
				info.inlinePads.clear();
				any = true;
			}
		}
		if( any )
			rewrapAll();
	}
	void setInlineColPads(int line, std::vector<InlineColPad> pads) {
		if( line < 0 || line >= lineCount() ) return;
		if( m_vinfo[line].inlinePads.empty() && pads.empty() ) return;
		m_vinfo[line].inlinePads = std::move(pads);
		const int oldCount = segCount(line);
		rewrapLine(line);
		const int delta = segCount(line) - oldCount;
		if( delta != 0 ) {
			moveVGap(line + 1);
			m_vOffset += delta;
			m_viewLineTotal += delta;
		}
	}

	//	表示行情報
	int viewLineCount() const { return m_viewLineTotal; }
	int viewLineCountIn(int line) const { return segCount(line); }	//	論理行内の表示行数
	int lineToViewLine(int line) const { return (int)vStartAt(line); }	//	論理行の先頭表示行
	int viewLineToLine(int viewLine) const {	//	表示行を含む論理行
		int lo = 0, hi = lineCount() - 1;	//	vStartAt(0) == 0 <= viewLine が常に成立
		while( lo < hi ) {
			int mid = lo + (hi - lo + 1) / 2;
			if( vStartAt(mid) <= viewLine )
				lo = mid;
			else
				hi = mid - 1;
		}
		return lo;
	}
	pos_t viewLineStartPos(int viewLine) const {	//	表示行の開始位置（文字位置）
		int line = viewLineToLine(viewLine);
		int seg = viewLine - lineToViewLine(line);
		return lineStartPos(line) + (seg == 0 ? 0 : m_vinfo[line].breaks[seg - 1]);
	}
	pos_t viewLineLength(int viewLine) const {	//	表示行の長さ（文字数、'\n' を含まない）
		int line = viewLineToLine(viewLine);
		int seg = viewLine - lineToViewLine(line);
		const std::vector<pos_t>& breaks = m_vinfo[line].breaks;
		pos_t start = (seg == 0) ? 0 : breaks[seg - 1];
		pos_t end = (seg + 1 < segCount(line)) ? breaks[seg] : lineLength(line);
		return end - start;
	}
	int viewLineAtPos(pos_t pos) const {	//	pos を含む表示行
		int line = lineAtPos(pos);
		while( line > 0 && m_vinfo[line].hidden ) --line;
		if( m_vinfo[line].hidden ) return 0;
		pos_t offset = pos - lineStartPos(line);
		if( offset < 0 ) offset = 0;
		if( offset > lineLength(line) ) offset = lineLength(line);
		const std::vector<pos_t>& breaks = m_vinfo[line].breaks;
		size_t seg = 0;	//	offset 以前に現れる切れ目の数が、そのまま段番号になる
		while( seg < breaks.size() && breaks[seg] <= offset ) ++seg;
		return lineToViewLine(line) + (int)seg;
	}
	int viewLineColumnAtPos(pos_t pos) const {	//	表示行内での pos の桁（半角単位）
		pos_t start = viewLineStartPos(viewLineAtPos(pos));
		int col = 0;
		for( pos_t i = start; i < pos; ) {
			QChar ch = (*this)[i];
			if( ch.isHighSurrogate() && i + 1 < size() && (*this)[i + 1].isLowSurrogate() ) {
				col += 2;
				i += 2;
			} else {
				col += charWidth(ch, col);
				++i;
			}
		}
		return col;
	}

	//	文字幅（半角単位）：タブ=次のタブストップまで、全角=2、それ以外=1
	int charWidth(QChar ch, int col = 0) const {
		if( ch == QChar('\t') ) return m_tabWidth - (col % m_tabWidth);
		return isFullWidth(ch.unicode()) ? 2 : 1;
	}
	static bool isFullWidth(uint u) {	//	East Asian Width の W / F（BMP内）
		return (u >= 0x1100 && u <= 0x115F)		//	ハングル字母
			|| (u >= 0x2E80 && u <= 0x303E)		//	CJK部首・漢字構成記述
			|| (u >= 0x3041 && u <= 0x33FF)		//	ひらがな・カタカナ・CJK互換
			|| (u >= 0x3400 && u <= 0x4DBF)		//	CJK拡張A
			|| (u >= 0x4E00 && u <= 0x9FFF)		//	CJK統合漢字
			|| (u >= 0xA000 && u <= 0xA4CF)		//	彝文字
			|| (u >= 0xAC00 && u <= 0xD7A3)		//	ハングル音節
			|| (u >= 0xF900 && u <= 0xFAFF)		//	CJK互換漢字
			|| (u >= 0xFE10 && u <= 0xFE19)		//	縦書き形
			|| (u >= 0xFE30 && u <= 0xFE6B)		//	CJK互換形・小形
			|| (u >= 0xFF00 && u <= 0xFF60)		//	全角形
			|| (u >= 0xFFE0 && u <= 0xFFE6);	//	全角記号
	}

	//	折り畳み（見出し・コードブロック・リスト・チェックボックス・連番リスト）
	int headingLevel(int line) const {
		if( line < 0 || line >= lineCount() || lineType(line) != LT_HEADING )
			return 0;
		const pos_t s = lineStartPos(line);
		const pos_t len = lineLength(line);
		pos_t i = 0;
		while( i < len && (*this)[s + i] == QChar(' ') ) ++i;
		int h = 0;
		while( i < len && (*this)[s + i] == QChar('#') && h < 6 ) { ++i; ++h; }
		if( h > 0 )
			return h;
		//	青空文庫の見出し注記（［＃「...」は大/中/小見出し］・範囲見出し）
		QString text;
		text.reserve(static_cast<int>(len));
		for( pos_t k = 0; k < len; ++k )
			text.append((*this)[s + k]);
		qsizetype endPos = text.size();
		while( endPos > 0 && (text[endPos - 1] == QChar(' ') || text[endPos - 1] == QChar('\t')) )
			--endPos;
		if( endPos >= 8 && text[endPos - 1] == QChar(0xFF3D) ) {
			const qsizetype openPos = text.lastIndexOf(QStringLiteral("［＃"), endPos - 2);
			if( openPos > 0 ) {
				const QString inner = text.mid(openPos + 2, (endPos - 1) - (openPos + 2)).trimmed();
				if( inner.contains(QStringLiteral("」は")) ) {
					if( inner.endsWith(QStringLiteral("大見出し")) ) return 2;
					if( inner.endsWith(QStringLiteral("中見出し")) ) return 3;
					if( inner.endsWith(QStringLiteral("小見出し")) ) return 4;
				}
			}
		}
		//	範囲見出し（［＃大/中/小見出し］〜［＃...見出し終わり］）内の行
		for( int pl = line - 1; pl >= 0 && pl >= line - 16; --pl ) {
			const pos_t ps = lineStartPos(pl);
			const pos_t plen = lineLength(pl);
			QString pt;
			pt.reserve(static_cast<int>(plen));
			for( pos_t k = 0; k < plen; ++k ) pt.append((*this)[ps + k]);
			const QString t = pt.trimmed();
			if( t.startsWith(QStringLiteral("［＃")) && t.endsWith(QChar(0xFF3D)) ) {
				const QString inner = t.mid(2, t.size() - 3).trimmed();
				if( inner.endsWith(QStringLiteral("終わり")) || inner.endsWith(QStringLiteral("終り")) )
					break;
				if( inner.endsWith(QStringLiteral("大見出し")) ) return 2;
				if( inner.endsWith(QStringLiteral("中見出し")) ) return 3;
				if( inner.endsWith(QStringLiteral("小見出し")) ) return 4;
			}
		}
		return 0;
	}
	int leadingIndent(int line) const {
		if( line < 0 || line >= lineCount() ) return 0;
		const pos_t s = lineStartPos(line);
		const pos_t len = lineLength(line);
		int col = 0;
		for( pos_t i = 0; i < len; ++i ) {
			const QChar ch = (*this)[s + i];
			if( ch == QChar(' ') ) ++col;
			else if( ch == QChar('\t') ) col += m_tabWidth - (col % m_tabWidth);
			else break;
		}
		return col;
	}
	bool isBlankLine(int line) const {
		if( line < 0 || line >= lineCount() ) return true;
		const pos_t s = lineStartPos(line);
		const pos_t len = lineLength(line);
		for( pos_t i = 0; i < len; ++i ) {
			const QChar ch = (*this)[s + i];
			if( ch != QChar(' ') && ch != QChar('\t') ) return false;
		}
		return true;
	}
	int foldableEndLine(int line) const {
		const int n = lineCount();
		if( line < 0 || line + 1 >= n ) return -1;
		const LineType lt = lineType(line);
		if( lt == LT_HEADING ) {
			const int lvl = headingLevel(line);
			if( lvl == 0 ) return -1;
			if( line + 1 == n - 1 && lineLength(line + 1) == 0 ) return -1;
			int last = line;
			for( int ln = line + 1; ln < n; ++ln ) {
				const int l2 = headingLevel(ln);
				if( l2 != 0 && l2 <= lvl ) break;
				last = ln;
			}
			return (last > line) ? last : -1;
		}
		if( lt == LT_CODE_FENCE ) {
			if( lineType(line + 1) != LT_CODE_BLOCK ) return -1;
			int ln = line + 1;
			while( ln < n && lineType(ln) == LT_CODE_BLOCK ) ++ln;
			int last = (ln < n && lineType(ln) == LT_CODE_FENCE) ? ln : (ln - 1);
			return (last > line) ? last : -1;
		}
		if( lt == LT_LIST || lt == LT_NUM_LIST || lt == LT_CHECKBOX ) {
			const int baseIndent = leadingIndent(line);
			int last = line;
			for( int ln = line + 1; ln < n; ++ln ) {
				if( lineType(ln) == LT_HEADING ) break;
				if( isBlankLine(ln) ) continue;
				if( leadingIndent(ln) > baseIndent ) {
					last = ln;
				} else {
					break;
				}
			}
			return (last > line) ? last : -1;
		}
		return -1;
	}
	bool isFoldable(int line) const {
		return foldableEndLine(line) > line;
	}
	bool isFolded(int line) const {
		return line >= 0 && line < (int)m_vinfo.size() && m_vinfo[line].folded;
	}
	bool isLineHidden(int line) const {
		return line >= 0 && line < (int)m_vinfo.size() && m_vinfo[line].hidden;
	}
	int foldedHiddenCount(int line) const {
		if( !isFolded(line) ) return 0;
		int cnt = 0;
		for( int k = line + 1; k < (int)m_vinfo.size() && m_vinfo[k].hidden; ++k )
			++cnt;
		return cnt;
	}
	void setFolded(int line, bool folded) {
		if( line < 0 || line >= (int)m_vinfo.size() ) return;
		if( folded && !isFoldable(line) ) return;
		if( m_vinfo[line].folded == folded ) return;
		m_vinfo[line].folded = folded;
		rebuildVisibility();
	}
	void toggleFold(int line) {
		setFolded(line, !isFolded(line));
	}
	void foldAll() {
		bool changed = false;
		for( int ln = 0; ln < lineCount(); ++ln ) {
			if( isFoldable(ln) && !m_vinfo[ln].folded ) {
				m_vinfo[ln].folded = true;
				changed = true;
			}
		}
		if( changed ) rebuildVisibility();
	}
	void unfoldAll() {
		bool changed = false;
		for( SegInfo &si : m_vinfo ) {
			if( si.folded || si.hidden ) {
				si.folded = false;
				si.hidden = false;
				changed = true;
			}
		}
		if( changed ) rebuildViewStarts();
	}
	//	見出しレベル minLevel（1〜6）以上の見出しを折り畳み、それより上位の見出し・他ブロックは展開する
	void foldToHeadingLevel(int minLevel) {
		const int n = lineCount();
		bool changed = false;
		for( int ln = 0; ln < n; ++ln ) {
			const bool wantFold = (lineType(ln) == LT_HEADING && isFoldable(ln) && headingLevel(ln) >= minLevel);
			if( m_vinfo[ln].folded != wantFold ) {
				m_vinfo[ln].folded = wantFold;
				changed = true;
			}
		}
		if( changed ) rebuildVisibility();
	}
	int foldDepth(int line) const {
		if( !isFoldable(line) ) return 0;
		const LineType lt = lineType(line);
		if( lt == LT_HEADING )
			return headingLevel(line);
		if( lt == LT_CODE_FENCE )
			return 7;
		if( lt == LT_LIST || lt == LT_NUM_LIST || lt == LT_CHECKBOX )
			return 7 + leadingIndent(line) / 2;
		return 0;
	}
	bool foldMore() {
		int maxDepth = 0;
		const int n = lineCount();
		for( int ln = 0; ln < n; ++ln ) {
			if( !m_vinfo[ln].folded ) {
				const int d = foldDepth(ln);
				if( d > maxDepth ) maxDepth = d;
			}
		}
		if( maxDepth <= 0 ) return false;
		bool changed = false;
		for( int ln = 0; ln < n; ++ln ) {
			if( !m_vinfo[ln].folded && foldDepth(ln) == maxDepth ) {
				m_vinfo[ln].folded = true;
				changed = true;
			}
		}
		if( changed ) rebuildVisibility();
		return changed;
	}
	bool foldLess() {
		int minDepth = 0;
		const int n = lineCount();
		for( int ln = 0; ln < n; ++ln ) {
			if( m_vinfo[ln].folded ) {
				const int d = foldDepth(ln);
				if( d > 0 && (minDepth == 0 || d < minDepth) ) minDepth = d;
			}
		}
		if( minDepth <= 0 ) return false;
		bool changed = false;
		for( int ln = 0; ln < n; ++ln ) {
			if( m_vinfo[ln].folded && foldDepth(ln) == minDepth ) {
				m_vinfo[ln].folded = false;
				changed = true;
			}
		}
		if( changed ) rebuildVisibility();
		return changed;
	}
	bool unfoldContaining(int line) {
		if( line < 0 || line >= (int)m_vinfo.size() || !m_vinfo[line].hidden )
			return false;
		bool changed = false;
		while( m_vinfo[line].hidden ) {
			int k = line - 1;
			while( k >= 0 && !m_vinfo[k].folded ) --k;
			if( k < 0 ) break;
			m_vinfo[k].folded = false;
			rebuildVisibility();
			changed = true;
		}
		return changed;
	}

private:
	struct SegInfo {
		std::vector<pos_t> breaks;	//	表示行の切れ目（行先頭からの文字オフセット、昇順）
		std::vector<InlineColPad> inlinePads;	//	仮想ダミー幅（空なら通常ラップ）
		bool folded = false;		//	見出し行が折り畳まれているか
		bool hidden = false;		//	上位見出しの折り畳みで非表示か
	};

	int segCount(int line) const {
		if( m_vinfo[line].hidden ) return 0;
		return (int)m_vinfo[line].breaks.size() + 1;
	}
	void rebuildVisibility() {
		const int n = lineCount();
		int hideUntilLine = -1;
		for( int ln = 0; ln < n; ++ln ) {
			if( ln <= hideUntilLine ) {
				m_vinfo[ln].hidden = true;
				continue;
			}
			m_vinfo[ln].hidden = false;
			if( m_vinfo[ln].folded ) {
				const int endLn = foldableEndLine(ln);
				if( endLn > ln )
					hideUntilLine = endLn;
				else
					m_vinfo[ln].folded = false;
			}
		}
		rebuildViewStarts();
	}
	void rebuildViewStarts() {
		m_vStart.clear();
		m_vOffset = 0;
		pos_t acc = 0;
		for( int ln = 0; ln < lineCount(); ++ln ) {
			m_vStart.push_back(acc);
			acc += segCount(ln);
		}
		m_viewLineTotal = (int)acc;
		if( m_viewLineTotal < 1 ) m_viewLineTotal = 1;
	}
	//	全行を再ラップし、表示行開始番号を再構築する
	void rewrapAll() {
		m_vStart.clear();
		m_vOffset = 0;
		m_viewLineTotal = 0;
		pos_t acc = 0;
		for( int ln = 0; ln < lineCount(); ++ln ) {
			m_vStart.push_back(acc);
			rewrapLine(ln);
			acc += segCount(ln);
		}
		m_viewLineTotal = (int)acc;
		if( m_viewLineTotal < 1 ) m_viewLineTotal = 1;
	}
	//	論理行を現在の行幅で再ラップする
	void rewrapLine(int line) {
		std::vector<pos_t>& breaks = m_vinfo[line].breaks;
		breaks.clear();
		if( m_lineWidth <= 0 ) return;	//	折り返しなし
		pos_t start = lineStartPos(line);
		pos_t len = lineLength(line);
		const std::vector<InlineColPad> &pads = m_vinfo[line].inlinePads;
		size_t pi = 0;
		int width = 0;
		for( pos_t i = 0; i < len; ) {
			if( pi < pads.size() ) {
				int padCols = 0;
				while( pi < pads.size() && pads[pi].offset < i ) ++pi;
				while( pi < pads.size() && pads[pi].offset == i ) {
					padCols += pads[pi].cols;
					++pi;
				}
				if( padCols > 0 ) {
					if( width > 0 && width + padCols > m_lineWidth ) {
						const int room = m_lineWidth - width;
						const int rem = padCols - room;
						breaks.push_back(i);
						width = (rem < m_lineWidth) ? rem : (m_lineWidth - 1);
					} else {
						const int addCols = (width == 0 && padCols >= m_lineWidth) ? (m_lineWidth - 1) : padCols;
						width += addCols;
						if( width >= m_lineWidth ) {
							breaks.push_back(i);
							width = 0;
						}
					}
				}
			}
			QChar ch = (*this)[start + i];
			int cw;
			pos_t adv;
			if( ch.isHighSurrogate() && i + 1 < len && (*this)[start + i + 1].isLowSurrogate() ) {
				cw = 2;		//	BMP外は全角扱い
				adv = 2;
			} else {
				cw = charWidth(ch, width);
				adv = 1;
			}
			if( width > 0 && width + cw > m_lineWidth ) {
				if( breaks.empty() || breaks.back() != i ) {
					breaks.push_back(i);	//	この文字の手前で切る
					width = 0;
					if( ch == QChar('\t') ) cw = charWidth(ch, 0);
				}
			}
			width += cw;
			i += adv;
		}
	}
	pos_t vStartAt(int line) const {	//	保持値に、ギャップ以降ならオフセットを加える
		pos_t s = m_vStart[line];
		if( line >= m_vStart.gapIndex() ) s += m_vOffset;
		return s;
	}
	//	表示行開始番号のギャップ移動（LineMgr::moveGap と同方式）
	void moveVGap(int newGap) {
		pos_t gap = m_vStart.gapIndex();
		if( newGap > gap ) {
			for( pos_t i = gap; i < newGap; ++i )
				m_vStart.setAt(i, m_vStart[i] + m_vOffset);
		} else if( newGap < gap ) {
			for( pos_t i = newGap; i < gap; ++i )
				m_vStart.setAt(i, m_vStart[i] - m_vOffset);
		}
		m_vStart.setGapIndex(newGap);
	}

	std::vector<SegInfo>	m_vinfo;		//	論理行ごとの折り返し情報
	gap_buffer<pos_t>		m_vStart;		//	論理行ごとの表示行開始番号（ギャップ以降は保持値＋m_vOffset が真値）
	pos_t					m_vOffset = 0;
	int						m_viewLineTotal = 1;	//	表示行の総数
	int						m_lineWidth = 70;	//	行幅（半角単位）
	int						m_tabWidth = 4;		//	タブ幅（半角単位）
};
