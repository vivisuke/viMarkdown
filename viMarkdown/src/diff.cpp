#include "diff.h"
#include "MainWindow.h"
#include "dtl/dtl.hpp"
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QStringConverter>
#include <QTabWidget>
#include <QTimer>
#include <algorithm>
#include <vector>

namespace {
//----------------------------------------------------------------------
//	Diff 計算エンジン（v0.3 diff.cpp 準拠・仮想表示行方式）
//----------------------------------------------------------------------
struct DiffWordToken {
    QString text;
    int start = 0;
    bool operator==(const DiffWordToken &other) const { return text == other.text; }
};

enum TabPaneIndex {
    kPaneEditor = 0,
    kPanePreview = 1,
    kPaneMiniMap = 2,
    kPaneDiffEdit = 3,
    kPaneMindMap = 4,
};

enum DiffCharClass {
    DCC_Other,
    DCC_Kanji,
    DCC_Hiragana,
    DCC_Katakana,
    DCC_HalfAlphaNum,
    DCC_FullAlphaNum,
    DCC_FullSymbol,
};

DiffCharClass diffCharClass(QChar ch)
{
    const ushort u = ch.unicode();
    if ((u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF)) return DCC_Kanji;
    if (u >= 0x3040 && u <= 0x309F) return DCC_Hiragana;
    if ((u >= 0x30A0 && u <= 0x30FF) || u == 0x30FC || (u >= 0xFF65 && u <= 0xFF9F)) return DCC_Katakana;
    if ((u < 0x80 && ch.isLetterOrNumber()) || u == '_') return DCC_HalfAlphaNum;
    if ((u >= 0xFF10 && u <= 0xFF19) || (u >= 0xFF21 && u <= 0xFF3A) || (u >= 0xFF41 && u <= 0xFF5A))
        return DCC_FullAlphaNum;
    if (u >= 0x3000) return DCC_FullSymbol;
    return DCC_Other;
}

std::vector<DiffWordToken> tokenizeDiffWords(const QString &text)
{
    auto isWordChar = [](QChar c) { return c.isLetterOrNumber() || c == u'_'; };
    auto isSurrogateAt = [&](int idx) {
        return idx + 1 < static_cast<int>(text.size())
            && text[idx].isHighSurrogate() && text[idx + 1].isLowSurrogate();
    };
    auto isSurrogateKanjiOrWord = [&](int idx, DiffCharClass &outCls) -> bool {
        if (!isSurrogateAt(idx)) return false;
        const uint cp = QChar::surrogateToUcs4(text[idx], text[idx + 1]);
        if (cp >= 0x20000 && cp <= 0x3FFFF) {
            outCls = DCC_Kanji;
            return true;
        }
        if (QChar::isLetterOrNumber(cp)) {
            outCls = DCC_Other;
            return true;
        }
        return false;
    };
    std::vector<DiffWordToken> tokens;
    int i = 0;
    const int len = static_cast<int>(text.size());
    while (i < len) {
        DiffCharClass surCls = DCC_Other;
        if (isSurrogateAt(i)) {
            if (isSurrogateKanjiOrWord(i, surCls)) {
                const int start = i;
                while (i < len) {
                    DiffCharClass c2 = DCC_Other;
                    if (isSurrogateKanjiOrWord(i, c2) && c2 == surCls) {
                        i += 2;
                    } else if (!isSurrogateAt(i) && isWordChar(text[i]) && diffCharClass(text[i]) == surCls) {
                        ++i;
                    } else {
                        break;
                    }
                }
                tokens.push_back({text.mid(start, i - start), start});
            } else {
                //	絵文字などの非単語サロゲートペアは1文字単位で独立トークン化
                tokens.push_back({text.mid(i, 2), i});
                i += 2;
            }
        } else if (text[i] == u'\n') {
            tokens.push_back({text.mid(i, 1), i});
            ++i;
        } else if (text[i].isSpace()) {
            const int start = i;
            while (i < len && text[i].isSpace() && text[i] != u'\n')
                ++i;
            tokens.push_back({text.mid(start, i - start), start});
        } else if (isWordChar(text[i])) {
            const DiffCharClass t = diffCharClass(text[i]);
            const int start = i;
            while (i < len) {
                DiffCharClass c2 = DCC_Other;
                if (isSurrogateKanjiOrWord(i, c2) && c2 == t) {
                    i += 2;
                } else if (!isSurrogateAt(i) && isWordChar(text[i])
                           && (diffCharClass(text[i]) == t
                               || (text[i] == QChar(0x30FC) && (t == DCC_Hiragana || t == DCC_Katakana)))) {
                    ++i;
                } else {
                    break;
                }
            }
            tokens.push_back({text.mid(start, i - start), start});
        } else {
            const int start = i;
            while (i < len && !isSurrogateAt(i) && !text[i].isSpace() && !isWordChar(text[i]))
                ++i;
            tokens.push_back({text.mid(start, i - start), start});
        }
    }
    return tokens;
}

void computeWordDiff(
    const std::vector<QString> &lines1, int s1, int n1,
    const std::vector<QString> &lines2, int s2, int n2,
    const QFontMetrics &fm, int tabPx,
    QVector<DiffLineInfo> &info1,
    QVector<DiffLineInfo> &info2)
{
    constexpr int kMaxWordDiffLines = 200;
    constexpr int kMaxWordDiffChars = 20000;
    if (n1 + n2 > kMaxWordDiffLines)
        return;

    struct LineSpan {
        int lineIdx;
        int textStart;
        int textLen;
    };
    QString text1, text2;
    std::vector<LineSpan> spans1, spans2;
    int off1 = 0;
    for (int i = 0; i < n1 && s1 + i < static_cast<int>(lines1.size()); ++i) {
        if (i > 0) {
            text1 += u'\n';
            ++off1;
        }
        const QString &ln = lines1[s1 + i];
        spans1.push_back({s1 + i, off1, static_cast<int>(ln.size())});
        text1 += ln;
        off1 += static_cast<int>(ln.size());
    }
    int off2 = 0;
    for (int i = 0; i < n2 && s2 + i < static_cast<int>(lines2.size()); ++i) {
        if (i > 0) {
            text2 += u'\n';
            ++off2;
        }
        const QString &ln = lines2[s2 + i];
        spans2.push_back({s2 + i, off2, static_cast<int>(ln.size())});
        text2 += ln;
        off2 += static_cast<int>(ln.size());
    }
    if (static_cast<int>(text1.size()) + static_cast<int>(text2.size()) > kMaxWordDiffChars)
        return;

    const std::vector<DiffWordToken> tokens1 = tokenizeDiffWords(text1);
    const std::vector<DiffWordToken> tokens2 = tokenizeDiffWords(text2);
    dtl::Diff<DiffWordToken, std::vector<DiffWordToken>> d(tokens1, tokens2);
    d.compose();
    const auto ses = d.getSes().getSequence();

    auto appendRange = [](const std::vector<LineSpan> &spans, QVector<DiffLineInfo> &infos, int pos, int len,
                          int peerLine = -1, int peerStart = -1, int peerLength = 0) {
        if (len <= 0 || spans.empty()) return;
        auto it = std::lower_bound(spans.begin(), spans.end(), pos,
            [](const LineSpan &sp, int p) { return sp.textStart + sp.textLen < p; });
        if (it != spans.end()) {
            const int col = pos - it->textStart;
            const int clampedLen = qMin(len, it->textLen - col);
            if (clampedLen > 0 && it->lineIdx >= 0 && it->lineIdx < infos.size())
                infos[it->lineIdx].ranges.append({col, clampedLen, peerLine, peerStart, peerLength});
        }
    };

    auto mapOffsetToLineCol = [](const std::vector<LineSpan> &spans, int pos, int &outLine, int &outCol) -> bool {
        if (spans.empty()) return false;
        auto it = std::lower_bound(spans.begin(), spans.end(), pos,
            [](const LineSpan &sp, int p) { return sp.textStart + sp.textLen < p; });
        if (it != spans.end()) {
            outLine = it->lineIdx;
            outCol = qBound(0, pos - it->textStart, it->textLen);
            return true;
        }
        const auto &last = spans.back();
        outLine = last.lineIdx;
        outCol = last.textLen;
        return true;
    };

    auto measureVisualX = [&fm, tabPx](const QString &line, int targetOff, const QVector<DiffInlinePad> &pads) -> int {
        const int lim = qBound(0, targetOff, static_cast<int>(line.size()));
        int padIdx = 0;
        int x = 0;
        for (int i = 0; i < lim; ++i) {
            while (padIdx < pads.size() && pads[padIdx].offset == i) {
                x += pads[padIdx].widthPx;
                ++padIdx;
            }
            const QChar ch = line[i];
            if (ch == QChar('\t')) {
                x += tabPx - (x % tabPx);
            } else if (ch.isHighSurrogate() && i + 1 < lim && line[i + 1].isLowSurrogate()) {
                const QChar pair[2] = { ch, line[i + 1] };
                x += fm.horizontalAdvance(QString(pair, 2));
                ++i;
            } else {
                x += fm.horizontalAdvance(ch);
            }
        }
        return x;
    };

    std::vector<int> gaps1, gaps2;
    int pos1 = 0, pos2 = 0;
    std::vector<DiffWordToken> delToks, addToks;
    int runDelNL = 0, runAddNL = 0;
    auto flushRun = [&]() {
        const int runDel = static_cast<int>(delToks.size());
        const int runAdd = static_cast<int>(addToks.size());
        if (runDel == 0 && runAdd == 0) return;

        int l1s = -1, c1s = 0, l1e = -1, c1e = 0;
        int l2s = -1, c2s = 0, l2e = -1, c2e = 0;
        const int delS = delToks.empty() ? pos1 : delToks.front().start;
        const int delE = delToks.empty() ? pos1 : (delToks.back().start + static_cast<int>(delToks.back().text.size()));
        const int addS = addToks.empty() ? pos2 : addToks.front().start;
        const int addE = addToks.empty() ? pos2 : (addToks.back().start + static_cast<int>(addToks.back().text.size()));
        const bool ok1 = mapOffsetToLineCol(spans1, delS, l1s, c1s) && mapOffsetToLineCol(spans1, delE, l1e, c1e);
        const bool ok2 = mapOffsetToLineCol(spans2, addS, l2s, c2s) && mapOffsetToLineCol(spans2, addE, l2e, c2e);

        if (ok1 && ok2 && runDelNL == 0 && runAddNL == 0 && l1s == l1e && l2s == l2e) {
            //	単一行内の変更スパン：相手側対応範囲を記録して右クリック単語反映に対応
            const int len1 = qMax(0, c1e - c1s);
            const int len2 = qMax(0, c2e - c2s);
            if (len1 > 0 && l1s >= 0 && l1s < info1.size())
                info1[l1s].ranges.append({c1s, len1, l2s, c2s, len2});
            if (len2 > 0 && l2s >= 0 && l2s < info2.size())
                info2[l2s].ranges.append({c2s, len2, l1s, c1s, len1});

            //	単一行同士の差分で、後続文字がある側のみ仮想ダミー幅を入れてカラムを揃える（折り返し行にも対応）
            if (l1s >= 0 && l1s < static_cast<int>(lines1.size()) && l1s < info1.size()
                && l2s >= 0 && l2s < static_cast<int>(lines2.size()) && l2s < info2.size())
            {
                const int x1 = measureVisualX(lines1[l1s], c1e, info1[l1s].inlinePads);
                const int x2 = measureVisualX(lines2[l2s], c2e, info2[l2s].inlinePads);
                if (x1 < x2 && c1e < static_cast<int>(lines1[l1s].size()))
                    info1[l1s].inlinePads.append({c1e, x2 - x1, -1, l2s, c2s, len2});
                else if (x2 < x1 && c2e < static_cast<int>(lines2[l2s].size()))
                    info2[l2s].inlinePads.append({c2e, x1 - x2, -1, l1s, c1s, len1});
            }
        } else {
            //	改行を含む複数行またぎの run では、相手側が単一行かつ単一トークン（または空）のときのみ単語反映を許可し、
            //	相手側が複数トークン／複数行にまたがる場合は巻き込み消失を防ぐためハイライトのみとする
            const bool canMapToRight = ok2 && runAddNL == 0 && l2s == l2e && runAdd <= 1;
            const bool canMapToLeft = ok1 && runDelNL == 0 && l1s == l1e && runDel <= 1;
            const int rPeerLine = canMapToRight ? l2s : -1;
            const int rPeerStart = canMapToRight ? c2s : -1;
            const int rPeerLen = canMapToRight ? qMax(0, c2e - c2s) : 0;
            const int lPeerLine = canMapToLeft ? l1s : -1;
            const int lPeerStart = canMapToLeft ? c1s : -1;
            const int lPeerLen = canMapToLeft ? qMax(0, c1e - c1s) : 0;
            for (const auto &tok : delToks)
                appendRange(spans1, info1, tok.start, static_cast<int>(tok.text.size()), rPeerLine, rPeerStart, rPeerLen);
            for (const auto &tok : addToks)
                appendRange(spans2, info2, tok.start, static_cast<int>(tok.text.size()), lPeerLine, lPeerStart, lPeerLen);
        }

        const int delNonNL = runDel - runDelNL;
        const int addNonNL = runAdd - runAddNL;
        if (delNonNL > 0 && addNonNL == 0)
            gaps2.push_back(addS);
        else if (runDel > runAdd && (runAdd == 0 || runDelNL != runAddNL))
            gaps2.push_back(pos2);
        else if (addNonNL > 0 && delNonNL == 0)
            gaps1.push_back(delS);
        else if (runAdd > runDel && (runDel == 0 || runDelNL != runAddNL))
            gaps1.push_back(pos1);
        delToks.clear();
        addToks.clear();
        runDelNL = runAddNL = 0;
    };

    for (const auto &item : ses) {
        const DiffWordToken &tok = item.first;
        const int sz = static_cast<int>(tok.text.size());
        switch (item.second.type) {
        case dtl::SES_COMMON:
            flushRun();
            pos1 += sz;
            pos2 += sz;
            break;
        case dtl::SES_DELETE:
            delToks.push_back(tok);
            runDelNL += static_cast<int>(tok.text.count(u'\n'));
            pos1 += sz;
            break;
        case dtl::SES_ADD:
            addToks.push_back(tok);
            runAddNL += static_cast<int>(tok.text.count(u'\n'));
            pos2 += sz;
            break;
        }
    }
    flushRun();

    auto distributeGaps = [](const std::vector<LineSpan> &spans, QVector<DiffLineInfo> &infos,
                             const std::vector<int> &gaps, int totalLen) {
        const int maxPos = qMax(0, totalLen);
        size_t gi = 0;
        for (const auto &sp : spans) {
            while (gi < gaps.size() && qMin(gaps[gi], maxPos) - sp.textStart <= sp.textLen) {
                const int col = qBound(0, qMin(gaps[gi], maxPos) - sp.textStart, sp.textLen);
                if (sp.lineIdx >= 0 && sp.lineIdx < infos.size())
                    infos[sp.lineIdx].gaps.append(col);
                ++gi;
            }
        }
    };
    distributeGaps(spans1, info1, gaps1, static_cast<int>(text1.size()));
    distributeGaps(spans2, info2, gaps2, static_cast<int>(text2.size()));
}
}

void computeDiffLayout(
    TextEdit *leftEdit,
    TextEdit *rightEdit,
    QVector<DiffDisplayRow> &rows1,
    QVector<DiffLineInfo> &info1,
    QVector<DiffDisplayRow> &rows2,
    QVector<DiffLineInfo> &info2)
{
    rows1.clear();
    rows2.clear();
    if (!leftEdit || !rightEdit || !leftEdit->document() || !rightEdit->document()) {
        info1.clear();
        info2.clear();
        return;
    }
    TextDocument *doc1 = leftEdit->document();
    TextDocument *doc2 = rightEdit->document();
    ViewLineMgr &mgr1 = doc1->lineMgr();
    ViewLineMgr &mgr2 = doc2->lineMgr();
    mgr1.clearInlineColPads();
    mgr2.clearInlineColPads();
    const int n1 = mgr1.lineCount();
    const int n2 = mgr2.lineCount();

    std::vector<QString> lines1;
    std::vector<QString> lines2;
    lines1.reserve(n1);
    lines2.reserve(n2);
    for (int i = 0; i < n1; ++i) {
        QString s = doc1->findBlockByNumber(i).text();
        if (s.endsWith(QChar('\n'))) s.chop(1);
        if (s.endsWith(QChar('\r'))) s.chop(1);
        lines1.push_back(std::move(s));
    }
    for (int i = 0; i < n2; ++i) {
        QString s = doc2->findBlockByNumber(i).text();
        if (s.endsWith(QChar('\n'))) s.chop(1);
        if (s.endsWith(QChar('\r'))) s.chop(1);
        lines2.push_back(std::move(s));
    }

    //	末尾改行の後ろに生じるセンチネル空行（または完全空文書）を diff 比較対象から分離し、
    //	末尾改行あり文書 vs なし文書の比較で余分な変更行が出ないようにする
    const bool hasTrail1 = (n1 > 1 && lines1.back().isEmpty()) || (n1 == 1 && doc1->characterCount() == 0);
    const bool hasTrail2 = (n2 > 1 && lines2.back().isEmpty()) || (n2 == 1 && doc2->characterCount() == 0);
    if (hasTrail1) lines1.pop_back();
    if (hasTrail2) lines2.pop_back();
    const int effN1 = static_cast<int>(lines1.size());
    const int effN2 = static_cast<int>(lines2.size());

    info1.assign(n1, DiffLineInfo{});
    info2.assign(n2, DiffLineInfo{});

    dtl::Diff<QString, std::vector<QString>> d(lines1, lines2);
    d.compose();
    const auto &seq = d.getSes().getSequence();

    auto emitPhysicalLine = [](const ViewLineMgr &mgr, int ln, uchar flag, QVector<DiffDisplayRow> &outRows, QVector<DiffLineInfo> &outInfo) -> int {
        if (ln >= 0 && ln < outInfo.size())
            outInfo[ln].flag = flag;
        const int vc = qMax(1, mgr.viewLineCountIn(ln));
        for (int seg = 0; seg < vc; ++seg)
            outRows.append({ln, seg, flag});
        return vc;
    };
    auto emitDummies = [](int count, uchar flag, QVector<DiffDisplayRow> &outRows) {
        for (int k = 0; k < count; ++k)
            outRows.append({-1, 0, flag});
    };

    int cur1 = 0, cur2 = 0;
    int nDelete = 0, nAdd = 0;
    auto flushHunk = [&]() {
        if (nDelete == 0 && nAdd == 0) return;
        if (nAdd == 0) {
            for (int k = 0; k < nDelete && cur1 < effN1; ++k, ++cur1) {
                const int vc = emitPhysicalLine(mgr1, cur1, DIFF_ADDED, rows1, info1);
                emitDummies(vc, DIFF_DELETED, rows2);
            }
        } else if (nDelete == 0) {
            for (int k = 0; k < nAdd && cur2 < effN2; ++k, ++cur2) {
                const int vc = emitPhysicalLine(mgr2, cur2, DIFF_ADDED, rows2, info2);
                emitDummies(vc, DIFF_DELETED, rows1);
            }
        } else {
            const QFontMetrics fm = leftEdit->fontMetrics();
            const int spW = qMax(1, fm.horizontalAdvance(QChar(' ')));
            const int tabPx = spW * qMax(1, mgr1.tabWidth());
            computeWordDiff(lines1, cur1, nDelete, lines2, cur2, nAdd, fm, tabPx, info1, info2);

            auto applyInlinePadsToWrap = [&](ViewLineMgr &mgr, int ln, const QString &lineStr, QVector<DiffInlinePad> &pads) {
                if (pads.isEmpty())
                    return;
                std::vector<ViewLineMgr::InlineColPad> colPads;
                colPads.reserve(pads.size());
                for (const DiffInlinePad &p : pads) {
                    if (p.widthPx > 0)
                        colPads.push_back({p.offset, qMax(1, (p.widthPx + spW / 2) / spW)});
                }
                if (colPads.empty())
                    return;
                mgr.setInlineColPads(ln, std::move(colPads));
                const int lineW = mgr.lineWidth();
                if (lineW <= 0 || mgr.viewLineCountIn(ln) <= 1)
                    return;
                QVector<DiffInlinePad> out;
                out.reserve(pads.size() + 2);
                int seg = 0;
                int width = 0;
                int pi = 0;
                const int len = static_cast<int>(lineStr.size());
                for (int i = 0; i < len; ) {
                    while (pi < pads.size() && pads[pi].offset < i) ++pi;
                    while (pi < pads.size() && pads[pi].offset == i) {
                        const int pPx = pads[pi].widthPx;
                        const int pCols = qMax(1, (pPx + spW / 2) / spW);
                        const int pLine = pads[pi].peerLine;
                        const int pStart = pads[pi].peerStart;
                        const int pLen = pads[pi].peerLength;
                        if (width > 0 && width + pCols > lineW) {
                            const int room = lineW - width;
                            const int remCols = pCols - room;
                            const int firstPx = qMin(pPx, room * spW);
                            const int secondPx = qMax(0, pPx - firstPx);
                            if (firstPx > 0)
                                out.append({i, firstPx, seg, pLine, pStart, pLen});
                            ++seg;
                            if (secondPx > 0) {
                                const int clampedCols = qMin(remCols, qMax(1, lineW - 1));
                                out.append({i, qMin(secondPx, clampedCols * spW), seg, pLine, pStart, pLen});
                                width = clampedCols;
                            } else {
                                width = 0;
                            }
                        } else {
                            const int clampedCols = (width == 0 && pCols >= lineW) ? qMax(1, lineW - 1) : pCols;
                            out.append({i, qMin(pPx, clampedCols * spW), seg, pLine, pStart, pLen});
                            width += clampedCols;
                            if (width >= lineW) {
                                ++seg;
                                width = 0;
                            }
                        }
                        ++pi;
                    }
                    const QChar ch = lineStr[i];
                    int cw = 1, adv = 1;
                    if (ch.isHighSurrogate() && i + 1 < len && lineStr[i + 1].isLowSurrogate()) {
                        cw = 2; adv = 2;
                    } else {
                        cw = mgr.charWidth(ch, width);
                    }
                    if (width > 0 && width + cw > lineW) {
                        ++seg;
                        width = 0;
                        if (ch == QChar('\t')) cw = mgr.charWidth(ch, 0);
                    }
                    width += cw;
                    i += adv;
                }
                pads = std::move(out);
            };
            for (int k = 0; k < nDelete && cur1 + k < effN1; ++k)
                applyInlinePadsToWrap(mgr1, cur1 + k, lines1[cur1 + k], info1[cur1 + k].inlinePads);
            for (int k = 0; k < nAdd && cur2 + k < effN2; ++k)
                applyInlinePadsToWrap(mgr2, cur2 + k, lines2[cur2 + k], info2[cur2 + k].inlinePads);

            int totalVc1 = 0, totalVc2 = 0;
            for (int k = 0; k < nDelete && cur1 < effN1; ++k, ++cur1)
                totalVc1 += emitPhysicalLine(mgr1, cur1, DIFF_MODIFIED, rows1, info1);
            for (int k = 0; k < nAdd && cur2 < effN2; ++k, ++cur2)
                totalVc2 += emitPhysicalLine(mgr2, cur2, DIFF_MODIFIED, rows2, info2);
            const int diffVc = totalVc1 - totalVc2;
            if (diffVc > 0)
                emitDummies(diffVc, DIFF_PADDING, rows2);
            else if (diffVc < 0)
                emitDummies(-diffVc, DIFF_PADDING, rows1);
        }
        nDelete = nAdd = 0;
    };

    for (const auto &item : seq) {
        switch (item.second.type) {
        case dtl::SES_COMMON: {
            flushHunk();
            const int vc1 = (cur1 < effN1) ? emitPhysicalLine(mgr1, cur1++, DIFF_NONE, rows1, info1) : 0;
            const int vc2 = (cur2 < effN2) ? emitPhysicalLine(mgr2, cur2++, DIFF_NONE, rows2, info2) : 0;
            if (vc1 > vc2)
                emitDummies(vc1 - vc2, DIFF_PADDING, rows2);
            else if (vc2 > vc1)
                emitDummies(vc2 - vc1, DIFF_PADDING, rows1);
            break;
        }
        case dtl::SES_DELETE:
            ++nDelete;
            break;
        case dtl::SES_ADD:
            ++nAdd;
            break;
        }
    }
    flushHunk();

    //	分離した末尾空行を DIFF_NONE として末尾に復元（左右の行数を揃える）
    if (hasTrail1 || hasTrail2) {
        const int vc1 = hasTrail1 ? emitPhysicalLine(mgr1, n1 - 1, DIFF_NONE, rows1, info1) : 0;
        const int vc2 = hasTrail2 ? emitPhysicalLine(mgr2, n2 - 1, DIFF_NONE, rows2, info2) : 0;
        if (vc1 > vc2)
            emitDummies(vc1 - vc2, DIFF_PADDING, rows2);
        else if (vc2 > vc1)
            emitDummies(vc2 - vc1, DIFF_PADDING, rows1);
    }
}

//----------------------------------------------------------------------
//	DiffMiniMap
//----------------------------------------------------------------------
DiffMiniMap::DiffMiniMap(QWidget *parent) : QWidget(parent)
{
    setFixedWidth(kDiffMiniMapWidth);
    setCursor(Qt::PointingHandCursor);
}

void DiffMiniMap::updateMap(const QVector<DiffDisplayRow> &rows1, const QVector<DiffDisplayRow> &rows2)
{
    m_rows1 = rows1;
    m_rows2 = rows2;
    m_totalLines = qMax(1, qMax(static_cast<int>(m_rows1.size()), static_cast<int>(m_rows2.size())));
    rebuildPixmap();
    update();
}

void DiffMiniMap::setViewportRange(int firstVisibleLine, int visibleLines)
{
    m_firstVisibleLine = qMax(0, firstVisibleLine);
    m_visibleLines = qMax(1, visibleLines);
    update();
}

void DiffMiniMap::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    if (m_mapPixmap.isNull())
        return;
    QPainter p(this);
    p.drawPixmap(0, 0, m_mapPixmap);
    const int mapH = height();
    if (mapH <= 0 || m_totalLines <= 0)
        return;
    const int w = width() - 1;
    p.setPen(QPen(Qt::blue, 1, Qt::SolidLine));
    if (m_totalLines > mapH) {
        int y = static_cast<int>(static_cast<qint64>(m_firstVisibleLine) * mapH / m_totalLines);
        int h = qMax(4, static_cast<int>(static_cast<qint64>(m_visibleLines) * mapH / m_totalLines));
        if (y + h > mapH)
            y = qMax(0, mapH - h);
        p.drawRect(0, y, w, qMax(1, h - 1));
    } else {
        const int y = qBound(0, m_firstVisibleLine, qMax(0, mapH - 1));
        const int h = qBound(1, m_visibleLines, mapH - y);
        p.drawRect(0, y, w, qMax(1, h - 1));
    }
}

void DiffMiniMap::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    m_mousePressed = true;
    jumpToY(event->position().y());
}

void DiffMiniMap::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
        m_mousePressed = false;
}

void DiffMiniMap::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_mousePressed)
        return;
    jumpToY(event->position().y());
}

void DiffMiniMap::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (!m_rows1.isEmpty() || !m_rows2.isEmpty())
        rebuildPixmap();
}

void DiffMiniMap::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::DevicePixelRatioChange) {
        if (!m_rows1.isEmpty() || !m_rows2.isEmpty()) {
            rebuildPixmap();
            update();
        }
    }
}

void DiffMiniMap::jumpToY(qreal y)
{
    const int h = height();
    const qreal cy = qBound(0.0, y, static_cast<qreal>(qMax(0, h)));
    const int targetLine = (m_totalLines > h && h > 0)
        ? static_cast<int>(static_cast<qint64>(cy) * m_totalLines / h)
        : static_cast<int>(cy);
    const int first = qMax(0, targetLine - m_visibleLines / 2);
    if (m_onScrollRequested)
        m_onScrollRequested(first);
}

void DiffMiniMap::rebuildPixmap()
{
    static const QColor kDeleted(QStringLiteral("#e8e8e8"));
    static const QColor kAdded(QStringLiteral("#ffa0a0"));
    static const QColor kModified(QStringLiteral("#e0e000"));
    const int ht = height();
    if (ht <= 0 || m_totalLines <= 0) {
        m_mapPixmap = QPixmap();
        return;
    }
    const qreal dpr = qBound(1.0, devicePixelRatioF(), 4.0);
    m_mapPixmap = QPixmap(qMax(1, qRound(kDiffMiniMapWidth * dpr)), qMax(1, qRound(ht * dpr)));
    m_mapPixmap.setDevicePixelRatio(dpr);
    m_mapPixmap.fill(kDeleted);
    QPainter p(&m_mapPixmap);
    const int halfW = kDiffMiniMapWidth / 2;

    auto drawHalf = [&](int x, const QVector<DiffDisplayRow> &rows) {
        const int n = static_cast<int>(rows.size());
        if (m_totalLines > ht) {
            std::vector<QColor> rowColor(ht, Qt::white);
            std::vector<int> rowPrio(ht, -1);
            for (int r = 0; r < n; ++r) {
                QColor col = Qt::white;
                int prio = 0;
                const uchar f = rows[r].flag;
                if (f == DIFF_DELETED || f == DIFF_PADDING || rows[r].line < 0) {
                    col = kDeleted;
                    prio = 1;
                } else if (f == DIFF_ADDED) {
                    col = kAdded;
                    prio = 2;
                } else if (f == DIFF_MODIFIED) {
                    col = kModified;
                    prio = 3;
                }
                const int y1 = static_cast<int>(static_cast<qint64>(r) * ht / m_totalLines);
                int y2 = static_cast<int>(static_cast<qint64>(r + 1) * ht / m_totalLines);
                if (y2 <= y1) y2 = y1 + 1;
                if (y2 > ht) y2 = ht;
                for (int y = y1; y < y2; ++y) {
                    if (prio > rowPrio[y]) {
                        rowPrio[y] = prio;
                        rowColor[y] = col;
                    }
                }
            }
            for (int y = 0; y < ht; ++y)
                p.fillRect(x, y, halfW, 1, rowColor[y]);
        } else {
            for (int r = 0; r < n && r < ht; ++r) {
                QColor col = Qt::white;
                const uchar f = rows[r].flag;
                if (f == DIFF_DELETED || f == DIFF_PADDING || rows[r].line < 0)
                    col = kDeleted;
                else if (f == DIFF_ADDED)
                    col = kAdded;
                else if (f == DIFF_MODIFIED)
                    col = kModified;
                p.setPen(col);
                p.drawLine(x, r, x + halfW - 1, r);
            }
        }
    };

    drawHalf(0, m_rows1);
    drawHalf(halfW, m_rows2);
    if (m_totalLines <= ht)
        p.fillRect(0, m_totalLines, kDiffMiniMapWidth, ht - m_totalLines, kDeleted);
}

//----------------------------------------------------------------------
//	MainWindow diff 関連メソッド
//----------------------------------------------------------------------
void MainWindow::scheduleDiffUpdate(QWidget *tab)
{
    if (!tab || !m_diffTimer)
        return;
    bool found = false;
    for (const QPointer<QWidget> &p : m_pendingDiffTabs) {
        if (p == tab) {
            found = true;
            break;
        }
    }
    if (!found)
        m_pendingDiffTabs.append(tab);
    m_diffTimer->start();
}

void MainWindow::recomputeDiffForTab(QWidget *tab)
{
    m_pendingDiffTabs.removeIf([tab](const QPointer<QWidget> &p) { return !p || p == tab; });
    if (m_diffTimer && m_diffTimer->isActive() && m_pendingDiffTabs.isEmpty())
        m_diffTimer->stop();
    auto *splitter = qobject_cast<QSplitter *>(tab);
    if (!splitter || splitter->count() < 4)
        return;
    auto *edit = dynamic_cast<TextEdit *>(splitter->widget(kPaneEditor));
    auto *miniMap = dynamic_cast<DiffMiniMap *>(splitter->widget(kPaneMiniMap));
    auto *diffEdit = dynamic_cast<TextEdit *>(splitter->widget(kPaneDiffEdit));
    if (!edit || !diffEdit || !edit->isDiffMode() || !diffEdit->isDiffMode())
        return;
    QVector<DiffDisplayRow> rows1, rows2;
    QVector<DiffLineInfo> info1, info2;
    computeDiffLayout(edit, diffEdit, rows1, info1, rows2, info2);
    const int savedScroll = edit->verticalScrollBar() ? edit->verticalScrollBar()->value() : 0;
    if (miniMap)
        miniMap->updateMap(rows1, rows2);
    edit->setDiffData(std::move(rows1), std::move(info1));
    diffEdit->setDiffData(std::move(rows2), std::move(info2));
    int clampedScroll = savedScroll;
    if (QScrollBar *sb1 = edit->verticalScrollBar()) {
        const QSignalBlocker b1(sb1);
        clampedScroll = qBound(sb1->minimum(), savedScroll, sb1->maximum());
        sb1->setValue(clampedScroll);
    }
    if (QScrollBar *sb2 = diffEdit->verticalScrollBar()) {
        const QSignalBlocker b2(sb2);
        sb2->setValue(qBound(sb2->minimum(), clampedScroll, sb2->maximum()));
    }
    if (miniMap)
        miniMap->setViewportRange(clampedScroll, edit->visibleLineCount());
    QWidget *fw = QApplication::focusWidget();
    if (fw && (fw == diffEdit || diffEdit->isAncestorOf(fw)))
        syncDiffPeerCursor(diffEdit, edit);
    else if (fw && (fw == edit || edit->isAncestorOf(fw)))
        syncDiffPeerCursor(edit, diffEdit);
}

void MainWindow::applyDiffHunk(QWidget *tab, bool fromRight, int dispRow)
{
    auto *splitter = qobject_cast<QSplitter *>(tab);
    if (!splitter || splitter->count() < 4)
        return;
    if (m_diffTimer && m_diffTimer->isActive() && m_pendingDiffTabs.contains(splitter)) {
        recomputeDiffForTab(splitter);
        statusBar()->showMessage(tr("Diff refreshed. Please retry."), 3000);
        return;
    }
    auto *leftEdit = dynamic_cast<TextEdit *>(splitter->widget(kPaneEditor));
    auto *rightEdit = dynamic_cast<TextEdit *>(splitter->widget(kPaneDiffEdit));
    if (!leftEdit || !rightEdit || !leftEdit->isDiffMode() || !rightEdit->isDiffMode())
        return;

    TextEdit *srcEdit = fromRight ? rightEdit : leftEdit;
    TextEdit *dstEdit = fromRight ? leftEdit : rightEdit;
    const QVector<DiffDisplayRow> &srcRows = srcEdit->diffRows();
    const QVector<DiffDisplayRow> &dstRows = dstEdit->diffRows();
    const int nRows = qMin(static_cast<int>(srcRows.size()), static_cast<int>(dstRows.size()));
    if (dispRow < 0 || dispRow >= nRows)
        return;

    auto isHunkFlag = [](uchar f) {
        return f == DIFF_ADDED || f == DIFF_MODIFIED || f == DIFF_DELETED;
    };
    auto isHunkRow = [&](int r) {
        return isHunkFlag(srcRows[r].flag) || isHunkFlag(dstRows[r].flag);
    };
    if (!isHunkRow(dispRow))
        return;

    //	ハンクの表示行範囲 [hunkStart, hunkEnd) を特定
    int hunkStart = dispRow;
    while (hunkStart > 0 && isHunkRow(hunkStart - 1))
        --hunkStart;
    int hunkEnd = dispRow + 1;
    while (hunkEnd < nRows && isHunkRow(hunkEnd))
        ++hunkEnd;

    int srcFirstLine = -1, srcLastLine = -1;
    int dstFirstLine = -1, dstLastLine = -1;
    for (int r = hunkStart; r < hunkEnd; ++r) {
        if (srcRows[r].line >= 0) {
            if (srcFirstLine < 0) srcFirstLine = srcRows[r].line;
            srcLastLine = srcRows[r].line;
        }
        if (dstRows[r].line >= 0) {
            if (dstFirstLine < 0) dstFirstLine = dstRows[r].line;
            dstLastLine = dstRows[r].line;
        }
    }

    TextDocument *srcDoc = srcEdit->document();
    TextDocument *dstDoc = dstEdit->document();
    const ViewLineMgr &srcMgr = srcDoc->lineMgr();
    const ViewLineMgr &dstMgr = dstDoc->lineMgr();

    QStringList srcLines;
    if (srcFirstLine >= 0 && srcLastLine >= srcFirstLine && srcLastLine < srcMgr.lineCount()) {
        srcLines.reserve(srcLastLine - srcFirstLine + 1);
        for (int ln = srcFirstLine; ln <= srcLastLine; ++ln) {
            QString s = srcDoc->findBlockByNumber(ln).text();
            if (s.endsWith(QChar('\n'))) s.chop(1);
            if (s.endsWith(QChar('\r'))) s.chop(1);
            srcLines.append(std::move(s));
        }
    }

    TextDocument::pos_t dstStartPos = 0;
    TextDocument::pos_t dstEndPos = 0;
    QString insertText;

    if (dstFirstLine >= 0 && dstLastLine >= dstFirstLine && dstLastLine < dstMgr.lineCount()) {
        if (!srcLines.isEmpty()) {
            //	置換：対象行の先頭〜最終対象行の改行手前までを差し替え
            dstStartPos = dstMgr.lineStartPos(dstFirstLine);
            dstEndPos = dstMgr.lineEndPos(dstLastLine);
            insertText = srcLines.join(QChar('\n'));
        } else {
            //	削除：相手側のみに存在する行を丸ごと除去
            if (dstFirstLine == 0 && dstLastLine == dstMgr.lineCount() - 1) {
                dstStartPos = 0;
                dstEndPos = dstDoc->characterCount();
            } else if (dstLastLine + 1 < dstMgr.lineCount()) {
                dstStartPos = dstMgr.lineStartPos(dstFirstLine);
                dstEndPos = dstMgr.lineStartPos(dstLastLine + 1);
            } else {
                dstStartPos = dstMgr.lineEndPos(dstFirstLine - 1);
                dstEndPos = dstDoc->characterCount();
            }
        }
    } else if (!srcLines.isEmpty()) {
        //	新規挿入：ハンク直前の相手側実論理行の直後に挿入
        int insertLine = 0;
        for (int r = hunkStart - 1; r >= 0; --r) {
            if (dstRows[r].line >= 0) {
                insertLine = dstRows[r].line + 1;
                break;
            }
        }
        if (dstDoc->characterCount() == 0) {
            dstStartPos = dstEndPos = 0;
            insertText = srcLines.join(QChar('\n'));
            if (srcLines.last().isEmpty())
                insertText.append(QChar('\n'));
        } else if (insertLine < dstMgr.lineCount()) {
            dstStartPos = dstEndPos = dstMgr.lineStartPos(insertLine);
            insertText = srcLines.join(QChar('\n')) + QChar('\n');
        } else {
            dstStartPos = dstEndPos = dstDoc->characterCount();
            insertText = QChar('\n') + srcLines.join(QChar('\n'));
            if (srcLines.last().isEmpty())
                insertText.append(QChar('\n'));
        }
    } else {
        return;
    }

    dstDoc->undoMgr().openBlock();
    if (dstEndPos > dstStartPos)
        dstDoc->erase(dstStartPos, dstEndPos);
    if (!insertText.isEmpty())
        dstDoc->insert(dstStartPos, insertText);
    dstDoc->undoMgr().closeBlock();
    dstDoc->undoMgr().prohibitMergeUndo();

    TextCursor cur = dstEdit->textCursor();
    cur.setPosition(qBound(static_cast<TextDocument::pos_t>(0), dstStartPos, dstDoc->characterCount()));
    dstEdit->setTextCursor(cur);
    dstEdit->notifyTextChanged();
    recomputeDiffForTab(splitter);
}

void MainWindow::reflectDiffWord(QWidget *tab, bool fromRight, int srcLine, int rangeIdx, bool reverse)
{
    auto *splitter = qobject_cast<QSplitter *>(tab);
    if (!splitter || splitter->count() < 4)
        return;
    if (m_diffTimer && m_diffTimer->isActive() && m_pendingDiffTabs.contains(splitter)) {
        recomputeDiffForTab(splitter);
        statusBar()->showMessage(tr("Diff refreshed. Please retry."), 3000);
        return;
    }
    auto *leftEdit = dynamic_cast<TextEdit *>(splitter->widget(kPaneEditor));
    auto *rightEdit = dynamic_cast<TextEdit *>(splitter->widget(kPaneDiffEdit));
    if (!leftEdit || !rightEdit || !leftEdit->isDiffMode() || !rightEdit->isDiffMode())
        return;

    TextEdit *srcEdit = fromRight ? rightEdit : leftEdit;
    TextEdit *dstEdit = fromRight ? leftEdit : rightEdit;
    const QVector<DiffLineInfo> &srcInfos = srcEdit->diffLineInfos();
    if (srcLine < 0 || srcLine >= srcInfos.size())
        return;
    DiffWordRange r;
    if (rangeIdx < 0) {
        //	ギャップ位置（相手側のみに単語が存在する位置）の対応範囲を相手側 ranges から逆引き
        const int gapCol = -(rangeIdx + 1);
        const QVector<DiffLineInfo> &dstInfos = dstEdit->diffLineInfos();
        bool found = false;
        for (int pln = 0; pln < dstInfos.size() && !found; ++pln) {
            if (dstInfos[pln].flag != DIFF_MODIFIED)
                continue;
            for (const DiffWordRange &pr : dstInfos[pln].ranges) {
                if (pr.peerLine == srcLine && pr.peerStart == gapCol && pr.peerLength == 0) {
                    r = {gapCol, 0, pln, pr.start, pr.length};
                    found = true;
                    break;
                }
            }
        }
        if (!found)
            return;
    } else {
        const auto &ranges = srcInfos[srcLine].ranges;
        if (rangeIdx >= ranges.size())
            return;
        r = ranges[rangeIdx];
    }
    if (r.peerLine < 0 || r.peerStart < 0)
        return;

    TextEdit *copyFromEdit = reverse ? dstEdit : srcEdit;
    TextEdit *copyToEdit = reverse ? srcEdit : dstEdit;
    const int fromLine = reverse ? r.peerLine : srcLine;
    const int fromStart = reverse ? r.peerStart : r.start;
    const int fromLen = reverse ? r.peerLength : r.length;
    const int toLine = reverse ? srcLine : r.peerLine;
    const int toStart = reverse ? r.start : r.peerStart;
    const int toLen = reverse ? r.length : r.peerLength;

    TextDocument *fromDoc = copyFromEdit->document();
    TextDocument *toDoc = copyToEdit->document();
    const ViewLineMgr &fromMgr = fromDoc->lineMgr();
    const ViewLineMgr &toMgr = toDoc->lineMgr();
    if (fromLine >= fromMgr.lineCount() || toLine >= toMgr.lineCount())
        return;

    QString fromLineText = fromDoc->findBlockByNumber(fromLine).text();
    if (fromLineText.endsWith(QChar('\n'))) fromLineText.chop(1);
    if (fromLineText.endsWith(QChar('\r'))) fromLineText.chop(1);
    if (fromStart < 0 || fromStart + fromLen > fromLineText.size())
        return;
    const QString wordText = fromLineText.mid(fromStart, fromLen);

    const TextDocument::pos_t dstLineStart = toMgr.lineStartPos(toLine);
    const TextDocument::pos_t dstLineEnd = toMgr.lineEndPos(toLine);
    const TextDocument::pos_t dstStartPos = qBound(dstLineStart, dstLineStart + toStart, dstLineEnd);
    const TextDocument::pos_t dstEndPos = qBound(dstStartPos, dstStartPos + toLen, dstLineEnd);

    toDoc->undoMgr().openBlock();
    if (dstEndPos > dstStartPos)
        toDoc->erase(dstStartPos, dstEndPos);
    if (!wordText.isEmpty())
        toDoc->insert(dstStartPos, wordText);
    toDoc->undoMgr().closeBlock();
    toDoc->undoMgr().prohibitMergeUndo();

    TextCursor cur = copyToEdit->textCursor();
    cur.setPosition(qBound(static_cast<TextDocument::pos_t>(0), dstStartPos + static_cast<TextDocument::pos_t>(wordText.size()), toDoc->characterCount()));
    copyToEdit->setTextCursor(cur);
    copyToEdit->notifyTextChanged();
    recomputeDiffForTab(splitter);
}

void MainWindow::syncDiffPeerCursor(TextEdit *srcEdit, TextEdit *dstEdit)
{
    if (!srcEdit || !dstEdit || !srcEdit->isDiffMode() || !dstEdit->isDiffMode())
        return;
    const QVector<DiffDisplayRow> &srcRows = srcEdit->diffRows();
    const QVector<DiffDisplayRow> &dstRows = dstEdit->diffRows();
    const int nRows = qMin(static_cast<int>(srcRows.size()), static_cast<int>(dstRows.size()));
    if (nRows == 0)
        return;

    const TextDocument *srcDoc = srcEdit->document();
    const TextDocument *dstDoc = dstEdit->document();
    const ViewLineMgr &srcMgr = srcDoc->lineMgr();
    const ViewLineMgr &dstMgr = dstDoc->lineMgr();
    const TextDocument::pos_t srcPos = srcEdit->textCursor().position();
    const int srcLn = srcMgr.lineAtPos(srcPos);
    const int srcCol = static_cast<int>(srcPos - srcMgr.lineStartPos(srcLn));

    const int rowIdx = srcEdit->diffDisplayRowForLine(srcLn);
    if (rowIdx < 0 || rowIdx >= nRows)
        return;

    int dstLn = dstRows[rowIdx].line;
    if (dstLn < 0) {
        for (int delta = 1; rowIdx - delta >= 0 || rowIdx + delta < nRows; ++delta) {
            if (rowIdx - delta >= 0 && dstRows[rowIdx - delta].line >= 0) {
                dstLn = dstRows[rowIdx - delta].line;
                break;
            }
            if (rowIdx + delta < nRows && dstRows[rowIdx + delta].line >= 0) {
                dstLn = dstRows[rowIdx + delta].line;
                break;
            }
        }
        if (dstLn < 0 || dstLn >= dstMgr.lineCount())
            return;
        const int targetPos = static_cast<int>(dstMgr.lineStartPos(dstLn));
        dstEdit->setCursorPosition(targetPos);
        return;
    }
    if (dstLn >= dstMgr.lineCount())
        return;

    const int dstLineLen = static_cast<int>(dstMgr.lineLength(dstLn));
    int dstCol = qBound(0, srcCol, dstLineLen);

    if (srcRows[rowIdx].flag == DIFF_MODIFIED) {
        const auto &srcInfos = srcEdit->diffLineInfos();
        if (srcLn >= 0 && srcLn < srcInfos.size()) {
            const auto &ranges = srcInfos[srcLn].ranges;
            int delta = 0;
            bool mapped = false;
            for (const auto &r : ranges) {
                if (r.peerLine != dstLn || r.peerStart < 0)
                    continue;
                if (srcCol < r.start) {
                    dstCol = qBound(0, srcCol + delta, dstLineLen);
                    mapped = true;
                    break;
                }
                if (srcCol <= r.start + r.length) {
                    if (srcCol == r.start + r.length)
                        dstCol = qBound(0, r.peerStart + r.peerLength, dstLineLen);
                    else
                        dstCol = qBound(0, r.peerStart + qMin(srcCol - r.start, r.peerLength), dstLineLen);
                    mapped = true;
                    break;
                }
                delta += (r.peerLength - r.length);
            }
            if (!mapped)
                dstCol = qBound(0, srcCol + delta, dstLineLen);
        }
    }

    const int targetPos = static_cast<int>(dstMgr.lineStartPos(dstLn)) + dstCol;
    dstEdit->setCursorPosition(targetPos);
}

void MainWindow::onToggleDiffMode(bool checked)
{
    if (!m_tabWidget)
        return;
    auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->currentWidget());
    if (!splitter || splitter->count() < 4)
        return;
    auto *edit = dynamic_cast<TextEdit *>(splitter->widget(kPaneEditor));
    auto *preview = dynamic_cast<MarkdownPreview *>(splitter->widget(kPanePreview));
    auto *miniMap = dynamic_cast<DiffMiniMap *>(splitter->widget(kPaneMiniMap));
    auto *diffEdit = dynamic_cast<TextEdit *>(splitter->widget(kPaneDiffEdit));
    if (!edit || !preview || !miniMap || !diffEdit)
        return;

    const bool wasDiff = splitter->property(PROP_DIFF_MODE).toBool();
    if (wasDiff == checked)
        return;

    if (checked) {
        if (splitter->property(PROP_MINDMAP_MODE).toBool()) {
            if (m_actMindMapMode)
                m_actMindMapMode->setChecked(false);
            else
                onToggleMindMapMode(false);
        }
        splitter->setProperty(PROP_DIFF_MODE, true);
        preview->hide();
        if (splitter->count() >= 5) {
            if (QWidget *mm = splitter->widget(kPaneMindMap))
                mm->hide();
        }
        miniMap->show();
        diffEdit->show();
        if (splitter->count() >= 5)
            splitter->setSizes({1000, 0, kDiffMiniMapWidth, 1000, 0});
        else
            splitter->setSizes({1000, 0, kDiffMiniMapWidth, 1000});
        edit->setDiffMode(true, false);
        diffEdit->setDiffMode(true, true);
        if (m_automationMode) {
            recomputeDiffForTab(splitter);
        } else {
            QPointer<QWidget> guard(splitter);
            QTimer::singleShot(0, this, [this, guard]() {
                if (guard)
                    recomputeDiffForTab(guard);
            });
        }
        statusBar()->showMessage(tr("Diff mode: ON"), 3000);
    } else {
        if (!maybeSaveDiffPeer(m_tabWidget->currentIndex())) {
            if (m_actDiffMode) {
                const QSignalBlocker sb(m_actDiffMode);
                m_actDiffMode->setChecked(true);
            }
            return;
        }
        m_pendingDiffTabs.removeIf([splitter](const QPointer<QWidget> &p) { return !p || p == splitter; });
        if (m_diffTimer && m_diffTimer->isActive() && m_pendingDiffTabs.isEmpty())
            m_diffTimer->stop();
        splitter->setProperty(PROP_DIFF_MODE, false);
        edit->setDiffMode(false);
        diffEdit->setDiffMode(false);
        diffEdit->setPlainText(QString());
        diffEdit->document()->setModified(false);
        miniMap->hide();
        diffEdit->hide();
        splitter->setProperty(PROP_DIFF_PEER_PATH, QString());
        splitter->setProperty(PROP_DIFF_PEER_LABEL, QString());
        splitter->setProperty(PROP_DIFF_PEER_ENCODING, QVariant());
        splitter->setProperty(PROP_DIFF_PEER_WITH_BOM, QVariant());
        splitter->setProperty(PROP_DIFF_PEER_USE_CRLF, QVariant());
        syncPreviewPaneVisibility(splitter);
        edit->setFocus();
        statusBar()->showMessage(tr("Diff mode: OFF"), 3000);
    }
    updateTabTitle(splitter);
    updateUndoRedoEnabled();
}

bool MainWindow::diffWithFilePath(const QString &filePath)
{
    if (!m_tabWidget || filePath.isEmpty())
        return false;
    auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->currentWidget());
    if (!splitter || splitter->count() < 4)
        return false;
    auto *diffEdit = dynamic_cast<TextEdit *>(splitter->widget(kPaneDiffEdit));
    if (!diffEdit)
        return false;
    if (!maybeSaveDiffPeer(m_tabWidget->currentIndex()))
        return false;

    QString content;
    int encoding = static_cast<int>(QStringConverter::Utf8);
    bool withBOM = false;
    bool useCRLF = false;
    bool decodeError = false;
    QString errMsg;
    if (!readTextFileWithMeta(filePath, content, encoding, withBOM, useCRLF, errMsg, &decodeError)) {
        QMessageBox::warning(this, tr("Open Error"),
            tr("Could not open file:\n%1\n\n%2").arg(filePath, errMsg));
        return false;
    }

    const QFileInfo fi(filePath);
    const QString ext = fi.suffix().toLower();
    if (ext == QStringLiteral("md") || ext == QStringLiteral("markdown"))
        content.replace(QChar('\t'), QStringLiteral("  "));
    const QString cleanPath = QDir::cleanPath(fi.absoluteFilePath());
    m_lastDir = fi.absolutePath();
    splitter->setProperty(PROP_DIFF_PEER_PATH, cleanPath);
    splitter->setProperty(PROP_DIFF_PEER_LABEL, fi.fileName());
    splitter->setProperty(PROP_DIFF_PEER_ENCODING, static_cast<int>(encoding));
    splitter->setProperty(PROP_DIFF_PEER_WITH_BOM, withBOM);
    splitter->setProperty(PROP_DIFF_PEER_USE_CRLF, useCRLF);
    diffEdit->setPlainText(content);
    diffEdit->document()->setModified(false);
    if (m_actDiffMode && !m_actDiffMode->isChecked()) {
        m_actDiffMode->setChecked(true);
    } else if (!m_actDiffMode && !splitter->property(PROP_DIFF_MODE).toBool()) {
        onToggleDiffMode(true);
    } else {
        recomputeDiffForTab(splitter);
    }
    updateTabTitle(splitter);
    addToRecentDiffFiles(cleanPath);
    if (decodeError) {
        statusBar()->showMessage(tr("Warning: encoding decode error in %1").arg(fi.fileName()), 5000);
        if (!m_automationMode) {
            QMessageBox::warning(this, tr("Encoding Warning"),
                tr("Some characters could not be decoded cleanly in:\n%1").arg(cleanPath));
        }
    } else {
        statusBar()->showMessage(tr("Diff with: %1").arg(cleanPath), 5000);
    }
    return true;
}

void MainWindow::onDiffWithFile()
{
    if (!m_tabWidget)
        return;
    auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->currentWidget());
    if (!splitter || splitter->count() < 4)
        return;

    QString initDir = m_lastDir;
    const QString curPath = splitter->property(PROP_FILE_PATH).toString();
    if (!curPath.isEmpty())
        initDir = QFileInfo(curPath).absolutePath();

    const QString filePath = QFileDialog::getOpenFileName(
        this,
        tr("Diff with File"),
        initDir,
        tr("Markdown Files (*.md);;Text Files (*.txt);;All Files (*)"));
    if (filePath.isEmpty())
        return;

    diffWithFilePath(filePath);
}

void MainWindow::onDiffWithClipboard()
{
    if (!m_tabWidget)
        return;
    auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->currentWidget());
    if (!splitter || splitter->count() < 4)
        return;
    auto *diffEdit = dynamic_cast<TextEdit *>(splitter->widget(kPaneDiffEdit));
    if (!diffEdit)
        return;
    if (!maybeSaveDiffPeer(m_tabWidget->currentIndex()))
        return;

    QString content = QApplication::clipboard()->text();
    content.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    content.replace(QChar('\r'), QChar('\n'));

    splitter->setProperty(PROP_DIFF_PEER_PATH, QString());
    splitter->setProperty(PROP_DIFF_PEER_LABEL, QStringLiteral("Clipboard"));
    splitter->setProperty(PROP_DIFF_PEER_ENCODING, QVariant());
    splitter->setProperty(PROP_DIFF_PEER_WITH_BOM, QVariant());
    splitter->setProperty(PROP_DIFF_PEER_USE_CRLF, QVariant());
    diffEdit->setPlainText(content);
    diffEdit->document()->setModified(false);
    if (m_actDiffMode && !m_actDiffMode->isChecked()) {
        m_actDiffMode->setChecked(true);
    } else if (!m_actDiffMode && !splitter->property(PROP_DIFF_MODE).toBool()) {
        onToggleDiffMode(true);
    } else {
        recomputeDiffForTab(splitter);
    }
    updateTabTitle(splitter);
    statusBar()->showMessage(tr("Diff with Clipboard"), 5000);
}
