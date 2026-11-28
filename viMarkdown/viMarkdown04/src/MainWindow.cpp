#include "MainWindow.h"
#include "MarkdownPreview.h"
#include "TextEdit.h"
#include <QApplication>
#include <QBuffer>
#include <QCalendarWidget>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QColorDialog>
#include <QComboBox>
#include <QDate>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPrintDialog>
#include <QPrintPreviewDialog>
#include <QPrinter>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QShortcut>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QStringDecoder>
#include <QStyle>
#include <QTabBar>
#include <QTabWidget>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocumentWriter>
#include <QTextEdit>
#include <QTextFragment>
#include <QTextStream>
#include <QTimer>
#include <QToolTip>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <memory>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <imm.h>
#pragma comment(lib, "imm32.lib")
#endif
#include "ver.h"
#include "../../src/dtl/dtl.hpp"
#include "GapBufferTest.h"
#include "LineMgrTest.h"
#include "ViewLineMgrTest.h"
#include "TextDocumentTest.h"
#include "ViTest.h"

namespace {
const int N_RECENT_FILES = 10 + 26;
const QStringView KEY_RECENT_FILES(u"recentFilePaths");
const QStringView KEY_FAVORITE_FILES(u"favoriteFilePaths");
const QStringView KEY_LINE_SPACING_PERCENT(u"editor/lineSpacingPercent");
const QStringView KEY_HEADING_COLOR(u"editor/headingColor");
const QStringView KEY_EMPHASIS_COLOR(u"editor/emphasisColor");
const QStringView KEY_SEARCH_MATCH_COLOR(u"editor/searchMatchColor");
const QStringView KEY_EDITOR_FONT_FAMILY(u"editor/fontFamily");
const QStringView KEY_EDITOR_FONT_SIZE(u"editor/fontSize");
const QStringView KEY_PREVIEW_FONT_FAMILY(u"preview/fontFamily");
const QStringView KEY_PREVIEW_FONT_SIZE(u"preview/fontSize");
const QStringView KEY_OUTPUT_FONT_SIZE(u"output/fontSize");
const QStringView KEY_TABLE_HEADER_COLOR(u"preview/tableHeaderColor");
const QStringView KEY_TABLE_ZEBRA_COLOR1(u"preview/tableZebraColor1");
const QStringView KEY_TABLE_ZEBRA_COLOR2(u"preview/tableZebraColor2");
const QStringView KEY_VI_KEYBIND(u"editor/viKeybind");
const QStringView KEY_SEARCH_HISTORY(u"search/history");
const QStringView KEY_REPLACE_HISTORY(u"search/replace");
const QStringView KEY_SEARCH_IGNORE_CASE(u"search/ignoreCase");
const QStringView KEY_SEARCH_REGEXP(u"search/regexp");
const QStringView KEY_GREP_DIR_HISTORY(u"search/grepDir");
const QStringView KEY_GREP_SUBDIR(u"search/grepSubdir");
const QStringView KEY_GREP_CLEAR_OUTPUT(u"search/grepClearOutput");
const QStringView KEY_GREP_FILTER(u"search/grepFilter");
const QStringView KEY_DIRBAR_FILTER(u"dirBar/filter");
const QStringView KEY_WINDOW_GEOMETRY(u"window/geometry");
const QStringView KEY_WINDOW_STATE(u"window/state");
const char PROP_FILE_PATH[] = "filePath";
const char PROP_BASE_TITLE[] = "baseTitle";
const char PROP_ENCODING[] = "encoding";
const char PROP_WITH_BOM[] = "withBOM";
const char PROP_USE_CRLF[] = "useCRLF";
const char PROP_DIFF_MODE[] = "diffMode";
const char PROP_DIFF_PEER_PATH[] = "diffPeerPath";
const char PROP_DIFF_PEER_LABEL[] = "diffPeerLabel";

//----------------------------------------------------------------------
//	Diff 計算エンジン（v0.3 diff.cpp 準拠・仮想表示行方式）
//----------------------------------------------------------------------
struct DiffWordToken {
    QString text;
    int start = 0;
    bool operator==(const DiffWordToken &other) const { return text == other.text; }
};

enum DiffCharClass {
    DCC_Other,
    DCC_Kanji,
    DCC_Hiragana,
    DCC_Katakana,
    DCC_HalfAlphaNum,
    DCC_FullSymbol,
};

DiffCharClass diffCharClass(QChar ch)
{
    const ushort u = ch.unicode();
    if ((u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF)) return DCC_Kanji;
    if (u >= 0x3040 && u <= 0x309F) return DCC_Hiragana;
    if ((u >= 0x30A0 && u <= 0x30FF) || u == 0x30FC || (u >= 0xFF65 && u <= 0xFF9F)) return DCC_Katakana;
    if (u < 0x80 && ch.isLetterOrNumber()) return DCC_HalfAlphaNum;
    if (u >= 0x3000) return DCC_FullSymbol;
    return DCC_Other;
}

std::vector<DiffWordToken> tokenizeDiffWords(const QString &text)
{
    std::vector<DiffWordToken> tokens;
    int i = 0;
    const int len = static_cast<int>(text.size());
    while (i < len) {
        if (text[i] == u'\n') {
            tokens.push_back({text.mid(i, 1), i});
            ++i;
        } else if (text[i].isSpace()) {
            const int start = i;
            while (i < len && text[i].isSpace() && text[i] != u'\n')
                ++i;
            tokens.push_back({text.mid(start, i - start), start});
        } else if (text[i].isLetterOrNumber()) {
            const DiffCharClass t = diffCharClass(text[i]);
            const int start = i;
            while (i < len && text[i].isLetterOrNumber()
                   && (diffCharClass(text[i]) == t
                       || (text[i] == QChar(0x30FC) && (t == DCC_Hiragana || t == DCC_Katakana)))) {
                ++i;
            }
            tokens.push_back({text.mid(start, i - start), start});
        } else {
            const int start = i;
            while (i < len && !text[i].isSpace() && !text[i].isLetterOrNumber())
                ++i;
            tokens.push_back({text.mid(start, i - start), start});
        }
    }
    return tokens;
}

void computeWordDiff(
    const std::vector<QString> &lines1, int s1, int n1,
    const std::vector<QString> &lines2, int s2, int n2,
    QVector<DiffLineInfo> &info1,
    QVector<DiffLineInfo> &info2)
{
    struct LineSpan {
        int lineIdx;
        int textStart;
        int textLen;
    };
    QString text1, text2;
    std::vector<LineSpan> spans1, spans2;
    int off1 = 0;
    for (int i = 0; i < n1 && s1 + i < static_cast<int>(lines1.size()); ++i) {
        const QString &ln = lines1[s1 + i];
        spans1.push_back({s1 + i, off1, static_cast<int>(ln.size())});
        text1 += ln;
        text1 += u'\n';
        off1 += static_cast<int>(ln.size()) + 1;
    }
    int off2 = 0;
    for (int i = 0; i < n2 && s2 + i < static_cast<int>(lines2.size()); ++i) {
        const QString &ln = lines2[s2 + i];
        spans2.push_back({s2 + i, off2, static_cast<int>(ln.size())});
        text2 += ln;
        text2 += u'\n';
        off2 += static_cast<int>(ln.size()) + 1;
    }

    const std::vector<DiffWordToken> tokens1 = tokenizeDiffWords(text1);
    const std::vector<DiffWordToken> tokens2 = tokenizeDiffWords(text2);
    dtl::Diff<DiffWordToken, std::vector<DiffWordToken>> d(tokens1, tokens2);
    d.compose();
    const auto ses = d.getSes().getSequence();

    auto appendRange = [](const std::vector<LineSpan> &spans, QVector<DiffLineInfo> &infos, int pos, int len) {
        if (len <= 0) return;
        for (const auto &sp : spans) {
            if (pos <= sp.textStart + sp.textLen) {
                const int col = pos - sp.textStart;
                const int clampedLen = qMin(len, sp.textLen - col);
                if (clampedLen > 0 && sp.lineIdx >= 0 && sp.lineIdx < infos.size())
                    infos[sp.lineIdx].ranges.append({col, clampedLen});
                return;
            }
        }
    };

    std::vector<int> gaps1, gaps2;
    int pos1 = 0, pos2 = 0;
    std::vector<DiffWordToken> delToks, addToks;
    int runDelNL = 0, runAddNL = 0;
    auto flushRun = [&]() {
        const int runDel = static_cast<int>(delToks.size());
        const int runAdd = static_cast<int>(addToks.size());
        if (runDel == 0 && runAdd == 0) return;
        for (const auto &tok : delToks)
            appendRange(spans1, info1, tok.start, static_cast<int>(tok.text.size()));
        for (const auto &tok : addToks)
            appendRange(spans2, info2, tok.start, static_cast<int>(tok.text.size()));
        if (runDel > runAdd && (runAdd == 0 || runDelNL != runAddNL))
            gaps2.push_back(pos2);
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
        const int maxPos = qMax(0, totalLen - 1);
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

void computeDiffLayout(
    const TextEdit *leftEdit,
    const TextEdit *rightEdit,
    QVector<DiffDisplayRow> &rows1,
    QVector<DiffLineInfo> &info1,
    QVector<DiffDisplayRow> &rows2,
    QVector<DiffLineInfo> &info2)
{
    rows1.clear();
    rows2.clear();
    const TextDocument *doc1 = leftEdit->document();
    const TextDocument *doc2 = rightEdit->document();
    const ViewLineMgr &mgr1 = doc1->lineMgr();
    const ViewLineMgr &mgr2 = doc2->lineMgr();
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
            for (int k = 0; k < nDelete && cur1 < n1; ++k, ++cur1) {
                const int vc = emitPhysicalLine(mgr1, cur1, DIFF_ADDED, rows1, info1);
                emitDummies(vc, DIFF_DELETED, rows2);
            }
        } else if (nDelete == 0) {
            for (int k = 0; k < nAdd && cur2 < n2; ++k, ++cur2) {
                const int vc = emitPhysicalLine(mgr2, cur2, DIFF_ADDED, rows2, info2);
                emitDummies(vc, DIFF_DELETED, rows1);
            }
        } else {
            computeWordDiff(lines1, cur1, nDelete, lines2, cur2, nAdd, info1, info2);
            int totalVc1 = 0, totalVc2 = 0;
            for (int k = 0; k < nDelete && cur1 < n1; ++k, ++cur1)
                totalVc1 += emitPhysicalLine(mgr1, cur1, DIFF_MODIFIED, rows1, info1);
            for (int k = 0; k < nAdd && cur2 < n2; ++k, ++cur2)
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
            const int vc1 = (cur1 < n1) ? emitPhysicalLine(mgr1, cur1++, DIFF_NONE, rows1, info1) : 0;
            const int vc2 = (cur2 < n2) ? emitPhysicalLine(mgr2, cur2++, DIFF_NONE, rows2, info2) : 0;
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
}

//----------------------------------------------------------------------
//	DiffMiniMap: diff モード時に中央に表示するミニマップ（v0.3 MiniMap 移植）
//----------------------------------------------------------------------
constexpr int kDiffMiniMapWidth = 40;

class DiffMiniMap : public QWidget
{
public:
    explicit DiffMiniMap(QWidget *parent = nullptr) : QWidget(parent)
    {
        setFixedWidth(kDiffMiniMapWidth);
        setCursor(Qt::PointingHandCursor);
    }

    void setScrollCallback(std::function<void(int)> cb) { m_onScrollRequested = std::move(cb); }

    void updateMap(const QVector<DiffDisplayRow> &rows1, const QVector<DiffDisplayRow> &rows2)
    {
        m_rows1 = rows1;
        m_rows2 = rows2;
        m_totalLines = qMax(1, qMax(static_cast<int>(m_rows1.size()), static_cast<int>(m_rows2.size())));
        rebuildPixmap();
        update();
    }

    void setViewportRange(int firstVisibleLine, int visibleLines)
    {
        m_firstVisibleLine = qMax(0, firstVisibleLine);
        m_visibleLines = qMax(1, visibleLines);
        update();
    }

protected:
    void paintEvent(QPaintEvent *event) override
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
            p.drawRect(0, y, w, h);
        } else {
            p.drawRect(0, m_firstVisibleLine, w, m_visibleLines);
        }
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton)
            return;
        m_mousePressed = true;
        jumpToY(event->position().y());
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton)
            m_mousePressed = false;
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (!m_mousePressed)
            return;
        jumpToY(event->position().y());
    }

    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        if (!m_rows1.isEmpty() || !m_rows2.isEmpty())
            rebuildPixmap();
    }

private:
    void jumpToY(qreal y)
    {
        const int h = height();
        const int targetLine = (m_totalLines > h && h > 0)
            ? static_cast<int>(static_cast<qint64>(y) * m_totalLines / h)
            : static_cast<int>(y);
        const int first = qMax(0, targetLine - m_visibleLines / 2);
        if (m_onScrollRequested)
            m_onScrollRequested(first);
    }

    void rebuildPixmap()
    {
        static const QColor kDeleted(QStringLiteral("#e8e8e8"));
        static const QColor kAdded(QStringLiteral("#ffa0a0"));
        static const QColor kModified(QStringLiteral("#e0e000"));
        const int ht = height();
        if (ht <= 0 || m_totalLines <= 0) {
            m_mapPixmap = QPixmap();
            return;
        }
        m_mapPixmap = QPixmap(kDiffMiniMapWidth, ht);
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

    QVector<DiffDisplayRow> m_rows1;
    QVector<DiffDisplayRow> m_rows2;
    QPixmap m_mapPixmap;
    int m_totalLines = 1;
    int m_firstVisibleLine = 0;
    int m_visibleLines = 10;
    bool m_mousePressed = false;
    std::function<void(int)> m_onScrollRequested;
};

bool readTextFileWithMeta(const QString &filePath, QString &content,
                          QStringConverter::Encoding &encoding, bool &withBOM,
                          bool &useCRLF, QString &errorMsg)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        errorMsg = file.errorString();
        return false;
    }
    const QByteArray raw = file.readAll();
    file.close();

    withBOM = false;
    const auto bomEnc = QStringConverter::encodingForData(raw);
    if (bomEnc.has_value()) {
        encoding = bomEnc.value();
        withBOM = true;
        QStringDecoder dec(encoding);
        content = dec(raw);
    } else {
        QStringDecoder utf8Dec(QStringConverter::Utf8);
        QString decoded = utf8Dec(raw);
        if (!utf8Dec.hasError()) {
            encoding = QStringConverter::Utf8;
            content = decoded;
        } else {
            encoding = QStringConverter::System;
            QStringDecoder sysDec(encoding);
            content = sysDec(raw);
        }
    }
    useCRLF = content.contains(QStringLiteral("\r\n"));
    content.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    content.replace(QChar('\r'), QChar('\n'));
    return true;
}

void setColorButtonStyle(QPushButton *button, const QColor &color)
{
    button->setStyleSheet(QStringLiteral(
        "background-color: %1; border: 1px solid gray; min-width: 60px; height: 22px;"
    ).arg(color.name()));
}

struct DiaryDayInfo {
    int totalTodo = 0;
    int openTodo = 0;
};

class DiaryCalendarWidget : public QCalendarWidget
{
public:
    explicit DiaryCalendarWidget(QWidget *parent = nullptr)
        : QCalendarWidget(parent) {}

    void clearDayInfo() {
        m_dayInfo.clear();
        updateCells();
    }
    void setDayInfo(const QDate &date, const DiaryDayInfo &di) {
        m_dayInfo[date] = di;
        updateCell(date);
    }

protected:
    void paintCell(QPainter *painter, const QRect &rect, QDate date) const override {
        auto it = m_dayInfo.constFind(date);
        if (it == m_dayInfo.constEnd()) {
            QCalendarWidget::paintCell(painter, rect, date);
            return;
        }
        const DiaryDayInfo &di = it.value();
        painter->save();
        if (di.totalTodo > 0) {
            if (di.openTodo == 0) {
                painter->fillRect(rect, QColor(0xC0, 0xF0, 0xC0));	//	全ToDo完了（淡緑）
            } else {
                painter->fillRect(rect, QColor(0xF0, 0xC0, 0xC0));	//	未完ToDo有り（淡赤）
                const int closedCount = di.totalTodo - di.openTodo;
                const int fillH = rect.height() * closedCount / di.totalTodo;
                if (fillH > 0) {
                    painter->fillRect(QRect(rect.left(), rect.top() + rect.height() - fillH, rect.width(), fillH),
                                      QColor(0xC0, 0xF0, 0xC0));
                }
            }
        } else {
            painter->fillRect(rect, QColor(0xC0, 0xC0, 0xF0));		//	Notesのみ（淡青）
        }
        painter->restore();
        QCalendarWidget::paintCell(painter, rect, date);
    }

private:
    QMap<QDate, DiaryDayInfo> m_dayInfo;
};

//	マウスオーバー中のタブだけ右端に [×] ボタンを重ね描きする TabBar（タブ幅は不変）
class HoverCloseTabBar : public QTabBar
{
public:
    explicit HoverCloseTabBar(QWidget *parent = nullptr)
        : QTabBar(parent)
    {
        setMouseTracking(true);
    }

protected:
    QRect closeButtonRect(int index) const
    {
        const QRect r = tabRect(index);
        if (!r.isValid())
            return QRect();
        const int sz = 16;
        const int x = r.right() - sz - 3;
        const int y = r.top() + (r.height() - sz) / 2;
        return QRect(x, y, sz, sz);
    }

    void paintEvent(QPaintEvent *event) override
    {
        QTabBar::paintEvent(event);
        if (m_hoveredTab < 0 || m_hoveredTab >= count())
            return;
        const QRect cr = closeButtonRect(m_hoveredTab);
        if (!cr.isValid())
            return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);
        p.setBrush(m_hoveredClose ? QColor(0xE8, 0x11, 0x23, 0xEE) : QColor(0xD8, 0xD8, 0xD8, 0xD8));
        p.drawRoundedRect(cr, 3, 3);
        const int m = 4;
        p.setPen(QPen(m_hoveredClose ? Qt::white : QColor(0x30, 0x30, 0x30), 1.6, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(cr.left() + m, cr.top() + m, cr.right() - m, cr.bottom() - m);
        p.drawLine(cr.right() - m, cr.top() + m, cr.left() + m, cr.bottom() - m);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        const QPoint pos = event->pos();
        const int tab = tabAt(pos);
        const bool onClose = (tab >= 0) && closeButtonRect(tab).contains(pos);
        if (tab != m_hoveredTab || onClose != m_hoveredClose) {
            m_hoveredTab = tab;
            m_hoveredClose = onClose;
            update();
        }
        QTabBar::mouseMoveEvent(event);
    }

    bool event(QEvent *e) override
    {
        if (e->type() == QEvent::ToolTip) {
            auto *he = static_cast<QHelpEvent *>(e);
            const int tab = tabAt(he->pos());
            if (tab >= 0) {
                const QString tip = tabToolTip(tab);
                if (!tip.isEmpty()) {
                    const QRect r = tabRect(tab);
                    QToolTip::showText(mapToGlobal(QPoint(r.left(), r.bottom() + 4)), tip, this, r);
                } else {
                    QToolTip::hideText();
                }
            } else {
                QToolTip::hideText();
            }
            return true;
        }
        return QTabBar::event(e);
    }

    void leaveEvent(QEvent *event) override
    {
        QToolTip::hideText();
        if (m_hoveredTab != -1 || m_hoveredClose) {
            m_hoveredTab = -1;
            m_hoveredClose = false;
            update();
        }
        QTabBar::leaveEvent(event);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton) {
            const int tab = tabAt(event->pos());
            if (tab >= 0 && closeButtonRect(tab).contains(event->pos())) {
                m_pressedCloseTab = tab;
                event->accept();
                return;
            }
        }
        m_pressedCloseTab = -1;
        QTabBar::mousePressEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && m_pressedCloseTab >= 0) {
            const int tab = m_pressedCloseTab;
            m_pressedCloseTab = -1;
            if (tab < count() && closeButtonRect(tab).contains(event->pos())) {
                emit tabCloseRequested(tab);
            }
            event->accept();
            return;
        }
        QTabBar::mouseReleaseEvent(event);
    }

private:
    int m_hoveredTab = -1;
    bool m_hoveredClose = false;
    int m_pressedCloseTab = -1;
};

class HoverCloseTabWidget : public QTabWidget
{
public:
    explicit HoverCloseTabWidget(QWidget *parent = nullptr)
        : QTabWidget(parent)
    {
        setTabBar(new HoverCloseTabBar(this));
    }
};
}

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindowClass())
{
    ui->setupUi(this);
    setFocusPolicy(Qt::StrongFocus);
    ui->plainTextEdit->setFocusPolicy(Qt::ClickFocus);
    ui->plainTextEdit->viewport()->installEventFilter(this);
    {
        QSettings settings;
        int pct = settings.value(KEY_LINE_SPACING_PERCENT, 0).toInt();
        pct = qBound(0, (pct / 10) * 10, 100);
        m_lineSpacingPercent = pct;
        QColor hc = settings.value(KEY_HEADING_COLOR, m_headingColor).value<QColor>();
        if (hc.isValid()) m_headingColor = hc;
        QColor ec = settings.value(KEY_EMPHASIS_COLOR, m_emphasisColor).value<QColor>();
        if (ec.isValid()) m_emphasisColor = ec;
        QColor smc = settings.value(KEY_SEARCH_MATCH_COLOR, m_searchMatchColor).value<QColor>();
        if (smc.isValid()) m_searchMatchColor = smc;
        m_editorFontFamily = settings.value(KEY_EDITOR_FONT_FAMILY).toString();
        m_editorFontSize = qBound(3, settings.value(KEY_EDITOR_FONT_SIZE, 10).toInt(), 64);
        m_previewFontFamily = settings.value(KEY_PREVIEW_FONT_FAMILY).toString();
        m_previewFontSize = qBound(3, settings.value(KEY_PREVIEW_FONT_SIZE, 10).toInt(), 64);
        m_outputFontSize = qBound(3, settings.value(KEY_OUTPUT_FONT_SIZE, 10).toInt(), 64);
        QColor thc = settings.value(KEY_TABLE_HEADER_COLOR, m_tableHeaderColor).value<QColor>();
        if (thc.isValid()) m_tableHeaderColor = thc;
        QColor tz1 = settings.value(KEY_TABLE_ZEBRA_COLOR1, m_tableZebraColor1).value<QColor>();
        if (tz1.isValid()) m_tableZebraColor1 = tz1;
        QColor tz2 = settings.value(KEY_TABLE_ZEBRA_COLOR2, m_tableZebraColor2).value<QColor>();
        if (tz2.isValid()) m_tableZebraColor2 = tz2;
        m_viKeybind = settings.value(KEY_VI_KEYBIND, false).toBool();
        m_searchIgnoreCase = settings.value(KEY_SEARCH_IGNORE_CASE, true).toBool();
        m_searchRegExp = settings.value(KEY_SEARCH_REGEXP, true).toBool();
        m_grepSubDir = settings.value(KEY_GREP_SUBDIR, false).toBool();
        m_grepClearOutput = settings.value(KEY_GREP_CLEAR_OUTPUT, true).toBool();
        m_grepFilter = settings.value(KEY_GREP_FILTER, QStringLiteral("*.md")).toString();
        if (m_grepFilter.trimmed().isEmpty())
            m_grepFilter = QStringLiteral("*.md");
        m_toolbarSearchHist = settings.value(KEY_SEARCH_HISTORY).toStringList();
        while (m_toolbarSearchHist.size() > 20)
            m_toolbarSearchHist.pop_back();
        m_replaceHist = settings.value(KEY_REPLACE_HISTORY).toStringList();
        while (m_replaceHist.size() > 20)
            m_replaceHist.pop_back();
        m_grepDirHist = settings.value(KEY_GREP_DIR_HISTORY).toStringList();
        while (m_grepDirHist.size() > 20)
            m_grepDirHist.pop_back();
    }
    ui->action_ViKeybind->setChecked(m_viKeybind);
    applyOutputFontSize(m_outputFontSize);
    m_tabWidget = new HoverCloseTabWidget(this);
    m_tabWidget->setTabsClosable(false);
    m_tabWidget->setMovable(true);
    m_tabWidget->setDocumentMode(true);
    setCentralWidget(m_tabWidget);
    connect(m_tabWidget, &QTabWidget::currentChanged, this, &MainWindow::onCurrentTabChanged);
    connect(m_tabWidget->tabBar(), &QTabBar::tabCloseRequested, this, &MainWindow::onTabCloseRequested);
    m_tabWidget->tabBar()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tabWidget->tabBar(), &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QTabBar *tb = m_tabWidget->tabBar();
        const int idx = tb->tabAt(pos);
        if (idx < 0) return;
        QWidget *tab = m_tabWidget->widget(idx);
        const QString fullPath = tab ? tab->property(PROP_FILE_PATH).toString() : QString();
        const QString fileName = !fullPath.isEmpty()
            ? QFileInfo(fullPath).fileName()
            : (tab ? tab->property(PROP_BASE_TITLE).toString() : tb->tabText(idx));
        QMenu menu(this);
        QAction *actClose = menu.addAction(tr("&Close"));
        menu.addSeparator();
        QAction *actCopyName = menu.addAction(tr("Copy &Filename"));
        QAction *actCopyPath = menu.addAction(tr("Copy Full &Path"));
        actCopyPath->setEnabled(!fullPath.isEmpty());
        QAction *chosen = menu.exec(tb->mapToGlobal(pos));
        if (chosen == actClose) {
            onTabCloseRequested(idx);
        } else if (chosen == actCopyName) {
            QApplication::clipboard()->setText(fileName);
            statusBar()->showMessage(tr("Copied: %1").arg(fileName), 3000);
        } else if (chosen == actCopyPath) {
            QApplication::clipboard()->setText(fullPath);
            statusBar()->showMessage(tr("Copied: %1").arg(fullPath), 3000);
        }
    });

    m_outlineDock = new QDockWidget(tr("OutlineBar"), this);
    m_outlineDock->setObjectName(QStringLiteral("outlineBar"));
    m_outlineTree = new QTreeWidget(m_outlineDock);
    m_outlineTree->setFocusPolicy(Qt::ClickFocus);
    m_outlineTree->setHeaderHidden(true);
    m_outlineTree->setIndentation(14);
    m_outlineDock->setWidget(m_outlineTree);
    addDockWidget(Qt::LeftDockWidgetArea, m_outlineDock);
    connect(m_outlineTree, &QTreeWidget::itemClicked, this, &MainWindow::onOutlineItemClicked);

    m_dirDock = new QDockWidget(tr("DirectoryBar"), this);
    m_dirDock->setObjectName(QStringLiteral("directoryBar"));
    auto *dirContainer = new QWidget(m_dirDock);
    auto *dirLayout = new QVBoxLayout(dirContainer);
    dirLayout->setContentsMargins(2, 2, 2, 2);
    dirLayout->setSpacing(2);

    auto *dirHeaderRow = new QHBoxLayout();
    dirHeaderRow->setContentsMargins(0, 0, 0, 0);
    dirHeaderRow->setSpacing(2);
    m_dirPathLabel = new QLabel(dirContainer);
    m_dirPathLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto *dirHomeBtn = new QPushButton(style()->standardIcon(QStyle::SP_DirHomeIcon), QString(), dirContainer);
    dirHomeBtn->setFixedWidth(28);
    dirHomeBtn->setToolTip(tr("Default Directory"));
    dirHomeBtn->setFocusPolicy(Qt::ClickFocus);
    connect(dirHomeBtn, &QPushButton::clicked, this, [this]() {
        const QString homeDir = defaultDiaryBaseDir();
        if (QDir(homeDir).exists())
            updateDirBar(homeDir);
        else
            updateDirBar(QDir::homePath());
    });
    auto *dirUpBtn = new QPushButton(style()->standardIcon(QStyle::SP_FileDialogToParent), QString(), dirContainer);
    dirUpBtn->setFixedWidth(28);
    dirUpBtn->setToolTip(tr("Parent Directory"));
    dirUpBtn->setFocusPolicy(Qt::ClickFocus);
    connect(dirUpBtn, &QPushButton::clicked, this, [this]() {
        if (m_currentDirBarPath.isEmpty()) return;
        QDir d(m_currentDirBarPath);
        if (d.cdUp())
            updateDirBar(d.absolutePath());
    });
    auto *dirBrowseBtn = new QPushButton(QStringLiteral("..."), dirContainer);
    dirBrowseBtn->setFixedWidth(28);
    dirBrowseBtn->setToolTip(tr("Select Folder"));
    dirBrowseBtn->setFocusPolicy(Qt::ClickFocus);
    connect(dirBrowseBtn, &QPushButton::clicked, this, [this]() {
        const QString chosen = QFileDialog::getExistingDirectory(this, tr("Select Folder"), m_currentDirBarPath);
        if (!chosen.isEmpty())
            updateDirBar(chosen);
    });
    dirHeaderRow->addWidget(m_dirPathLabel, 1);
    dirHeaderRow->addWidget(dirHomeBtn);
    dirHeaderRow->addWidget(dirUpBtn);
    dirHeaderRow->addWidget(dirBrowseBtn);
    dirLayout->addLayout(dirHeaderRow);

    m_dirFilterCB = new QComboBox(dirContainer);
    m_dirFilterCB->setEditable(true);
    m_dirFilterCB->setFocusPolicy(Qt::ClickFocus);
    m_dirFilterCB->addItems({
        QStringLiteral("*.md"),
        QStringLiteral("*.md; *.txt"),
        QStringLiteral("*.cpp; *.h"),
        QStringLiteral("*.*")
    });
    {
        QSettings settings;
        const QString savedFilter = settings.value(KEY_DIRBAR_FILTER, QStringLiteral("*.md")).toString().trimmed();
        m_dirFilterCB->setCurrentText(savedFilter.isEmpty() ? QStringLiteral("*.md") : savedFilter);
    }
    connect(m_dirFilterCB, &QComboBox::currentTextChanged, this, [this](const QString &f) {
        QSettings settings;
        settings.setValue(KEY_DIRBAR_FILTER, f.trimmed());
        updateDirBar();
    });
    dirLayout->addWidget(m_dirFilterCB);

    m_dirTree = new QTreeWidget(dirContainer);
    m_dirTree->setFocusPolicy(Qt::ClickFocus);
    m_dirTree->setHeaderHidden(true);
    m_dirTree->setRootIsDecorated(false);
    connect(m_dirTree, &QTreeWidget::itemDoubleClicked, this, &MainWindow::onDirItemDoubleClicked);
    dirLayout->addWidget(m_dirTree, 1);

    m_dirDock->setWidget(dirContainer);
    addDockWidget(Qt::LeftDockWidgetArea, m_dirDock);
    splitDockWidget(m_outlineDock, m_dirDock, Qt::Vertical);

    m_calendarDock = new QDockWidget(tr("CalendarBar"), this);
    m_calendarDock->setObjectName(QStringLiteral("calendarBar"));
    auto *cal = new DiaryCalendarWidget(m_calendarDock);
    cal->setFocusPolicy(Qt::ClickFocus);
    cal->setFirstDayOfWeek(Qt::Monday);
    cal->setStyleSheet(QStringLiteral(
        "QCalendarWidget QWidget#qt_calendar_navigationbar { background-color: #808080; }"
    ));
    m_calendarWidget = cal;
    m_calendarDock->setWidget(m_calendarWidget);
    addDockWidget(Qt::BottomDockWidgetArea, m_calendarDock);
    splitDockWidget(ui->outputBar, m_calendarDock, Qt::Horizontal);
    connect(m_calendarWidget, &QCalendarWidget::currentPageChanged, this, &MainWindow::onCalendarPageChanged);
    connect(m_calendarWidget, &QCalendarWidget::clicked, this, &MainWindow::openDiaryDate);

    QMenu *viewMenu = new QMenu(tr("&View"), this);
    QAction *outlineAct = m_outlineDock->toggleViewAction();
    outlineAct->setText(tr("&OutlineBar"));
    QAction *dirAct = m_dirDock->toggleViewAction();
    dirAct->setText(tr("&DirectoryBar"));
    QAction *outputAct = ui->outputBar->toggleViewAction();
    outputAct->setText(tr("Outpu&tBar"));
    QAction *calAct = m_calendarDock->toggleViewAction();
    calAct->setText(tr("&CalendarBar"));
    QAction *actClearOutput = new QAction(tr("&Clear Output"), this);
    actClearOutput->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_L));
    connect(actClearOutput, &QAction::triggered, this, [this]() {
        if (ui && ui->plainTextEdit)
            ui->plainTextEdit->clear();
    });
    viewMenu->addAction(outlineAct);
    viewMenu->addAction(dirAct);
    viewMenu->addAction(outputAct);
    viewMenu->addAction(actClearOutput);
    viewMenu->addAction(calAct);
    menuBar()->insertMenu(ui->menuOther->menuAction(), viewMenu);

    QMenu *naviMenu = new QMenu(tr("&Navi"), this);
    QAction *actSwitchPane = naviMenu->addAction(tr("&Switch Pane"));
    actSwitchPane->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Backslash));
    connect(actSwitchPane, &QAction::triggered, this, &MainWindow::onSwitchPane);
    QAction *actAltFile = naviMenu->addAction(tr("&Alt file"));
    actAltFile->setShortcuts({
        QKeySequence(Qt::CTRL | Qt::Key_AsciiCircum),
        QKeySequence(Qt::CTRL | Qt::Key_6),
    });
    connect(actAltFile, &QAction::triggered, this, &MainWindow::onSwitchToAltFile);
    menuBar()->insertMenu(ui->menuOther->menuAction(), naviMenu);

    QMenu *toolMenu = new QMenu(tr("&Tool"), this);
    m_actDiffMode = toolMenu->addAction(tr("&diff"));
    m_actDiffMode->setCheckable(true);
    connect(m_actDiffMode, &QAction::toggled, this, &MainWindow::onToggleDiffMode);
    QAction *actDiffWithFile = toolMenu->addAction(QIcon(QStringLiteral(":/MainWindow/images/diffWithFile.png")), tr("diff with &file..."));
    actDiffWithFile->setToolTip(tr("Diff with file..."));
    connect(actDiffWithFile, &QAction::triggered, this, &MainWindow::onDiffWithFile);
    QAction *actDiffWithClipboard = toolMenu->addAction(tr("diff with &Clipboard"));
    connect(actDiffWithClipboard, &QAction::triggered, this, &MainWindow::onDiffWithClipboard);
    m_diffTimer = new QTimer(this);
    m_diffTimer->setSingleShot(true);
    m_diffTimer->setInterval(100);
    connect(m_diffTimer, &QTimer::timeout, this, [this]() {
        if (m_pendingDiffTab)
            recomputeDiffForTab(m_pendingDiffTab);
    });
    toolMenu->addSeparator();
    QAction *actKeisenMode = toolMenu->addAction(
        QIcon(QStringLiteral(":/MainWindow/images/table_edit_48.png")), tr("&Keisen mode"));
    actKeisenMode->setToolTip(tr("Keisen Mode (Shift+F5)"));
    actKeisenMode->setCheckable(true);
    actKeisenMode->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F5));
    connect(actKeisenMode, &QAction::toggled, this, [this](bool checked) {
        m_keisenMode = checked;
        if (m_tabWidget) {
            for (int i = 0; i < m_tabWidget->count(); ++i) {
                if (TextEdit *edit = textEditAt(i))
                    edit->setKeisenMode(m_keisenMode);
                if (TextEdit *de = diffEditAt(i))
                    de->setKeisenMode(m_keisenMode);
            }
        }
        statusBar()->showMessage(
            m_keisenMode
                ? tr("Keisen mode: ON (Ctrl+Arrow: draw, Ctrl+Shift+Arrow: erase)")
                : tr("Keisen mode: OFF"),
            4000);
    });
    toolMenu->addSeparator();
    QAction *actThinKeisen = toolMenu->addAction(
        QIcon(QStringLiteral(":/MainWindow/images/thin_48.png")), tr("T&hin Keisen"));
    actThinKeisen->setToolTip(tr("Thin Keisen"));
    actThinKeisen->setCheckable(true);
    actThinKeisen->setChecked(true);
    QAction *actThickKeisen = toolMenu->addAction(
        QIcon(QStringLiteral(":/MainWindow/images/thick_48.png")), tr("Th&ick Keisen"));
    actThickKeisen->setToolTip(tr("Thick Keisen"));
    actThickKeisen->setCheckable(true);
    connect(actThinKeisen, &QAction::triggered, this, [this, actThinKeisen, actThickKeisen]() {
        m_thickKeisen = false;
        actThinKeisen->setChecked(true);
        actThickKeisen->setChecked(false);
        if (m_tabWidget) {
            for (int i = 0; i < m_tabWidget->count(); ++i) {
                if (TextEdit *edit = textEditAt(i))
                    edit->setThickKeisen(false);
                if (TextEdit *de = diffEditAt(i))
                    de->setThickKeisen(false);
            }
        }
    });
    connect(actThickKeisen, &QAction::triggered, this, [this, actThinKeisen, actThickKeisen]() {
        m_thickKeisen = true;
        actThinKeisen->setChecked(false);
        actThickKeisen->setChecked(true);
        if (m_tabWidget) {
            for (int i = 0; i < m_tabWidget->count(); ++i) {
                if (TextEdit *edit = textEditAt(i))
                    edit->setThickKeisen(true);
                if (TextEdit *de = diffEditAt(i))
                    de->setThickKeisen(true);
            }
        }
    });
    menuBar()->insertMenu(ui->menuOther->menuAction(), toolMenu);
    ui->mainToolBar->addSeparator();
    ui->mainToolBar->addAction(actKeisenMode);
    ui->mainToolBar->addAction(actThinKeisen);
    ui->mainToolBar->addAction(actThickKeisen);
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    //	メニューバーをメインツールバーに統合（viMarkdown と同じ方式）
    ui->mainToolBar->insertWidget(ui->action_Undo, ui->menuBar);
#endif
    auto makeIgnoreCaseIcon = []() -> QIcon {
        QPixmap pm(48, 48);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::TextAntialiasing, true);
        QFont f = QApplication::font();
        f.setPixelSize(24);
        p.setFont(f);
        p.setPen(QColor(0x20, 0x20, 0x20));
        p.drawText(pm.rect(), Qt::AlignCenter, QStringLiteral("Aa"));
        p.setPen(QPen(QColor(0x20, 0x20, 0x20), 2.5));
        p.drawLine(8, 8, 40, 40);
        return QIcon(pm);
    };
    auto makeRegExpIcon = []() -> QIcon {
        QPixmap pm(48, 48);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::TextAntialiasing, true);
        QFont f = QApplication::font();
        f.setPixelSize(18);
        p.setFont(f);
        p.setPen(QColor(0x20, 0x20, 0x20));
        p.drawText(QRect(0, 3, 48, 22), Qt::AlignCenter, QStringLiteral("reg"));
        p.drawText(QRect(0, 22, 48, 22), Qt::AlignCenter, QStringLiteral("exp"));
        return QIcon(pm);
    };
    m_actDiffMode->setIcon(QIcon(QStringLiteral(":/MainWindow/images/difference.png")));
    m_actDiffMode->setToolTip(tr("Diff mode"));
    m_searchCB = new QComboBox(this);
    m_searchCB->setEditable(true);
    m_searchCB->setMaxCount(20);
    m_searchCB->setMinimumWidth(160);
    m_searchCB->setMaximumWidth(220);
    m_searchCB->setFocusPolicy(Qt::ClickFocus);
    m_searchCB->setInsertPolicy(QComboBox::NoInsert);
    if (QLineEdit *le = m_searchCB->lineEdit()) {
        le->setPlaceholderText(tr("search text"));
        le->setClearButtonEnabled(true);
        le->installEventFilter(this);
    }
    {
        QSignalBlocker sb(m_searchCB);
        m_searchCB->addItems(m_toolbarSearchHist);
        m_searchCB->setCurrentIndex(-1);
        m_searchCB->clearEditText();
    }
    m_actIgnoreCase = new QAction(makeIgnoreCaseIcon(), tr("Ignore Case"), this);
    m_actIgnoreCase->setCheckable(true);
    m_actIgnoreCase->setChecked(m_searchIgnoreCase);
    m_actIgnoreCase->setToolTip(tr("Ignore Case (Aa)"));
    m_actRegExp = new QAction(makeRegExpIcon(), tr("RegExp"), this);
    m_actRegExp->setCheckable(true);
    m_actRegExp->setChecked(m_searchRegExp);
    m_actRegExp->setToolTip(tr("Regular Expression"));

    //	Redo ボタンのすぐ右（AlignLeft の手前）に検索コンボ＋Aa＋regexp を配置
    ui->mainToolBar->setStyleSheet(
        "QToolButton:checked {"
        "   background-color: rgba(0, 120, 215, 60);"
        "   border: 1px solid #0078d7;"
        "   border-radius: 2px;"
        "   color: black;"
        "}"
        "QToolButton:hover {"
        "   background-color: rgba(0, 120, 215, 30);"
        "}");
    ui->mainToolBar->insertWidget(ui->action_AlignLeft, m_searchCB);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, m_actIgnoreCase);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, m_actRegExp);
    ui->mainToolBar->insertSeparator(ui->action_AlignLeft);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, m_actDiffMode);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, actDiffWithFile);
    ui->mainToolBar->insertSeparator(ui->action_AlignLeft);
    auto *searchEscShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), m_searchCB);
    searchEscShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(searchEscShortcut, &QShortcut::activated, this, [this]() {
        if (TextEdit *edit = currentTextEdit())
            edit->setFocus();
        else
            setFocus();
    });

    auto applySearchOptsToAllTabs = [this]() {
        if (!m_tabWidget) return;
        for (int i = 0; i < m_tabWidget->count(); ++i) {
            if (TextEdit *edit = textEditAt(i)) {
                edit->viEngine()->setSearchOptions(m_searchIgnoreCase, m_searchRegExp);
                const QString hl = edit->searchHighlightPattern();
                if (!hl.isEmpty())
                    edit->setSearchHighlight(hl, m_searchIgnoreCase, m_searchRegExp);
            }
        }
    };
    connect(m_actIgnoreCase, &QAction::toggled, this, [this, applySearchOptsToAllTabs](bool checked) {
        m_searchIgnoreCase = checked;
        QSettings settings;
        settings.setValue(KEY_SEARCH_IGNORE_CASE, m_searchIgnoreCase);
        applySearchOptsToAllTabs();
    });
    connect(m_actRegExp, &QAction::toggled, this, [this, applySearchOptsToAllTabs](bool checked) {
        m_searchRegExp = checked;
        QSettings settings;
        settings.setValue(KEY_SEARCH_REGEXP, m_searchRegExp);
        applySearchOptsToAllTabs();
    });
    auto runToolbarSearch = [this](const QString &pat, bool forward) {
        TextEdit *edit = currentTextEdit();
        if (!edit || pat.isEmpty()) return;
        m_toolbarSearchHist.removeAll(pat);
        m_toolbarSearchHist.push_front(pat);
        while (m_toolbarSearchHist.size() > 20)
            m_toolbarSearchHist.pop_back();
        {
            QSignalBlocker sb(m_searchCB);
            m_searchCB->clear();
            m_searchCB->addItems(m_toolbarSearchHist);
            m_searchCB->setCurrentText(pat);
        }
        QSettings settings;
        settings.setValue(KEY_SEARCH_HISTORY, m_toolbarSearchHist);
        edit->viEngine()->setSearchOptions(m_searchIgnoreCase, m_searchRegExp);
        edit->viEngine()->search(edit, pat, forward);
        edit->setFocus();
    };
    if (QLineEdit *le = m_searchCB->lineEdit()) {
        connect(le, &QLineEdit::returnPressed, this, [this, runToolbarSearch]() {
            const QString pat = m_searchCB->currentText();
            if (pat.isEmpty()) {
                if (TextEdit *edit = currentTextEdit())
                    edit->setFocus();
                return;
            }
            const bool forward = (QApplication::keyboardModifiers() & Qt::ShiftModifier) == 0;
            runToolbarSearch(pat, forward);
        });
    }
    connect(m_searchCB, &QComboBox::textActivated, this, [runToolbarSearch](const QString &text) {
        runToolbarSearch(text, true);
    });
    connect(m_searchCB, &QComboBox::editTextChanged, this, [this](const QString &text) {
        if (text.isEmpty()) {
            if (TextEdit *edit = currentTextEdit())
                edit->clearSearchHighlight();
        }
    });
    QMenu *searchMenu = new QMenu(tr("&Search"), this);
    QAction *actFind = searchMenu->addAction(tr("&Find"));
    actFind->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F));
    connect(actFind, &QAction::triggered, this, [this]() {
        if (!m_searchCB) return;
        if (TextEdit *edit = currentTextEdit()) {
            const QString sel = edit->textCursor().selectedText();
            if (!sel.isEmpty() && !sel.contains(QChar('\n')))
                m_searchCB->setCurrentText(sel);
        }
        m_searchCB->setFocus();
        if (QLineEdit *le = m_searchCB->lineEdit())
            le->selectAll();
    });
    QAction *actFindNext = searchMenu->addAction(tr("Find&Next"));
    actFindNext->setShortcut(QKeySequence(Qt::Key_F3));
    connect(actFindNext, &QAction::triggered, this, [this, runToolbarSearch]() {
        TextEdit *edit = currentTextEdit();
        if (!edit) return;
        const QString pat = m_searchCB ? m_searchCB->currentText() : QString();
        if (!pat.isEmpty())
            runToolbarSearch(pat, true);
        else
            edit->viEngine()->searchNext(edit, true);
    });
    QAction *actFindPrev = searchMenu->addAction(tr("Find&Prev"));
    actFindPrev->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F3));
    connect(actFindPrev, &QAction::triggered, this, [this, runToolbarSearch]() {
        TextEdit *edit = currentTextEdit();
        if (!edit) return;
        const QString pat = m_searchCB ? m_searchCB->currentText() : QString();
        if (!pat.isEmpty())
            runToolbarSearch(pat, false);
        else
            edit->viEngine()->searchNext(edit, false);
    });
    QAction *actFindWord = searchMenu->addAction(tr("Find&Word"));
    actFindWord->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F3));
    connect(actFindWord, &QAction::triggered, this, [this, runToolbarSearch]() {
        TextEdit *edit = currentTextEdit();
        if (!edit) return;
        QString word = edit->textCursor().hasSelection()
            ? edit->textCursor().selectedText()
            : edit->wordAtCursor();
        if (word.isEmpty() || word.contains(QChar('\n'))) return;
        const QString pat = m_searchRegExp ? QRegularExpression::escape(word) : word;
        runToolbarSearch(pat, true);
    });
    QAction *actClearHL = searchMenu->addAction(tr("&Clear Search Highlight"));
    actClearHL->setShortcut(QKeySequence(Qt::ALT | Qt::Key_F3));
    connect(actClearHL, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = currentTextEdit())
            edit->clearSearchHighlight();
        if (m_searchCB) {
            QSignalBlocker sb(m_searchCB);
            m_searchCB->clearEditText();
        }
    });
    searchMenu->addSeparator();
    QAction *actReplace = searchMenu->addAction(tr("&Replace..."));
    actReplace->setShortcut(QKeySequence(Qt::Key_F4));
    connect(actReplace, &QAction::triggered, this, &MainWindow::onReplace);
    QAction *actGrep = searchMenu->addAction(tr("&Grep..."));
    actGrep->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F4));
    connect(actGrep, &QAction::triggered, this, &MainWindow::onGrep);
    ui->menuBar->insertMenu(viewMenu->menuAction(), searchMenu);

    TextEdit *initialEdit = addEditorTab(QStringLiteral("Untitled-%1").arg(++m_tabNumber));
    initialEdit->setFocus();
    QTimer::singleShot(0, initialEdit, qOverload<>(&QWidget::setFocus));
    {
        QSettings settings;
        const QByteArray geom = settings.value(KEY_WINDOW_GEOMETRY).toByteArray();
        if (!geom.isEmpty())
            restoreGeometry(geom);
        const QByteArray state = settings.value(KEY_WINDOW_STATE).toByteArray();
        if (!state.isEmpty())
            restoreState(state);
    }
    QAction *actNewWindow = new QAction(
        QIcon(QStringLiteral(":/MainWindow/images/new_main_window_48.png")), tr("&New"), this);
    actNewWindow->setToolTip(tr("New Window"));
    actNewWindow->setShortcut(QKeySequence::New);
    ui->menuFile->insertAction(ui->action_NewTab, actNewWindow);
    ui->fileToolBar->insertAction(ui->action_NewTab, actNewWindow);
    connect(actNewWindow, &QAction::triggered, this, &MainWindow::onNewWindow);
    connect(ui->action_NewTab, &QAction::triggered, this, &MainWindow::onNewTab);
    ui->action_Open->setIcon(QIcon(QStringLiteral(":/MainWindow/images/file_open_48.png")));
    ui->fileToolBar->addAction(ui->action_Open);
    connect(ui->action_Open, &QAction::triggered, this, &MainWindow::onOpen);
    ui->action_Save->setIcon(QIcon(QStringLiteral(":/MainWindow/images/save_48.png")));
    ui->fileToolBar->addAction(ui->action_Save);
    connect(ui->action_Save, &QAction::triggered, this, &MainWindow::onSave);
    QAction *actSaveAs = new QAction(
        QIcon(QStringLiteral(":/MainWindow/images/save_as_48.png")), tr("Save&As..."), this);
    actSaveAs->setToolTip(tr("Save As..."));
    actSaveAs->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S));
    ui->menuFile->insertAction(ui->menu_Export->menuAction(), actSaveAs);
    ui->fileToolBar->addAction(actSaveAs);
    connect(actSaveAs, &QAction::triggered, this, &MainWindow::onSaveAs);
    connect(ui->action_ExportPDF, &QAction::triggered, this, &MainWindow::onExportPDF);
    connect(ui->action_ExportHTML, &QAction::triggered, this, &MainWindow::onExportHTML);
    connect(ui->action_ExportODT, &QAction::triggered, this, &MainWindow::onExportODT);
    ui->action_Print->setIcon(QIcon(QStringLiteral(":/MainWindow/images/print_48.png")));
    connect(ui->action_Print, &QAction::triggered, this, &MainWindow::onPrint);
    connect(ui->action_PrintPreview, &QAction::triggered, this, &MainWindow::onPrintPreview);
    ui->action_Close->setIcon(QIcon(QStringLiteral(":/MainWindow/images/close_48.png")));
    ui->fileToolBar->addAction(ui->action_Close);
    connect(ui->action_Close, &QAction::triggered, this, &MainWindow::onClose);
    connect(ui->action_Exit, &QAction::triggered, this, &QWidget::close);
    connect(ui->action_Undo, &QAction::triggered, this, &MainWindow::onUndo);
    connect(ui->action_Redo, &QAction::triggered, this, &MainWindow::onRedo);
    connect(ui->action_Cut, &QAction::triggered, this, [this]() {
        if (QWidget *fw = QApplication::focusWidget()) {
            if (auto *le = qobject_cast<QLineEdit *>(fw)) { le->cut(); return; }
            if (auto *prev = dynamic_cast<MarkdownPreview *>(fw)) { prev->cutToSource(); return; }
            if (auto *te = qobject_cast<QTextEdit *>(fw)) { te->cut(); return; }
            if (qobject_cast<QPlainTextEdit *>(fw)) return;
        }
        if (TextEdit *edit = activeTextEdit())
            edit->cut();
    });
    connect(ui->action_Copy, &QAction::triggered, this, [this]() {
        if (QWidget *fw = QApplication::focusWidget()) {
            if (auto *le = qobject_cast<QLineEdit *>(fw)) { le->copy(); return; }
            if (auto *te = qobject_cast<QTextEdit *>(fw)) { te->copy(); return; }
            if (auto *pte = qobject_cast<QPlainTextEdit *>(fw)) { pte->copy(); return; }
        }
        if (TextEdit *edit = activeTextEdit())
            edit->copy();
    });
    connect(ui->action_Paste, &QAction::triggered, this, [this]() {
        if (QWidget *fw = QApplication::focusWidget()) {
            if (auto *le = qobject_cast<QLineEdit *>(fw)) { le->paste(); return; }
            if (auto *prev = dynamic_cast<MarkdownPreview *>(fw)) { prev->pasteToSource(); return; }
            if (auto *te = qobject_cast<QTextEdit *>(fw)) { te->paste(); return; }
            if (qobject_cast<QPlainTextEdit *>(fw)) return;
        }
        if (TextEdit *edit = activeTextEdit())
            edit->paste();
    });
    connect(ui->action_SelectAll, &QAction::triggered, this, [this]() {
        if (QWidget *fw = QApplication::focusWidget()) {
            if (auto *le = qobject_cast<QLineEdit *>(fw)) { le->selectAll(); return; }
            if (auto *te = qobject_cast<QTextEdit *>(fw)) { te->selectAll(); return; }
            if (auto *pte = qobject_cast<QPlainTextEdit *>(fw)) { pte->selectAll(); return; }
        }
        if (TextEdit *edit = currentTextEdit())
            edit->selectAll();
    });
    connect(ui->action_CsvToGfmTable, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = currentTextEdit()) {
            if (edit->convertCsvToGfmTable())
                statusBar()->showMessage(tr("Converted CSV to GFM Table"), 3000);
            else
                statusBar()->showMessage(tr("No CSV block or selection to convert"), 3000);
        }
    });
    connect(ui->action_GfmToCsvTable, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = currentTextEdit()) {
            if (edit->convertGfmTableToCsv())
                statusBar()->showMessage(tr("Converted GFM Table to CSV"), 3000);
            else
                statusBar()->showMessage(tr("No GFM Table at cursor or selection"), 3000);
        }
    });
    QMenu *blockMenu = new QMenu(tr("&Block"), this);
    QAction *actHeading = blockMenu->addAction(
        QIcon(QStringLiteral(":/MainWindow/images/format_heading_48.png")), tr("&Heading"));
    actHeading->setToolTip(tr("Heading"));
    connect(actHeading, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->toggleHeading();
            edit->setFocus();
        }
    });
    QAction *actList = blockMenu->addAction(
        QIcon(QStringLiteral(":/MainWindow/images/format_list_bulleted_48.png")), tr("&List"));
    actList->setToolTip(tr("List"));
    connect(actList, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->toggleList();
            edit->setFocus();
        }
    });
    QAction *actSeqNum = blockMenu->addAction(
        QIcon(QStringLiteral(":/MainWindow/images/format_list_numbered_48.png")), tr("Seq&Num"));
    actSeqNum->setToolTip(tr("Numbered List"));
    connect(actSeqNum, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->toggleSeqNum();
            edit->setFocus();
        }
    });
    QAction *actCheckbox = blockMenu->addAction(
        QIcon(QStringLiteral(":/MainWindow/images/format_checkbox_48.png")), tr("&Checkbox"));
    actCheckbox->setToolTip(tr("Checkbox"));
    connect(actCheckbox, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->toggleCheckbox();
            edit->setFocus();
        }
    });
    QMenu *inlineMenu = new QMenu(tr("&Inline"), this);
    QAction *actBold = inlineMenu->addAction(
        QIcon(QStringLiteral(":/MainWindow/images/format_bold_48.png")), tr("&Bold"));
    actBold->setToolTip(tr("Bold"));
    connect(actBold, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->toggleInline(QStringLiteral("**"));
            edit->setFocus();
        }
    });
    QAction *actItalic = inlineMenu->addAction(
        QIcon(QStringLiteral(":/MainWindow/images/format_italic_48.png")), tr("&Italic"));
    actItalic->setToolTip(tr("Italic"));
    connect(actItalic, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->toggleInline(QStringLiteral("*"));
            edit->setFocus();
        }
    });
    QAction *actStrike = inlineMenu->addAction(
        QIcon(QStringLiteral(":/MainWindow/images/strikethrough_s_48.png")), tr("&Strikethrough"));
    actStrike->setToolTip(tr("Strikethrough"));
    connect(actStrike, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->toggleInline(QStringLiteral("~~"));
            edit->setFocus();
        }
    });
    QAction *actLink = inlineMenu->addAction(
        QIcon(QStringLiteral(":/MainWindow/images/link_48.png")), tr("&Link"));
    actLink->setToolTip(tr("Link"));
    connect(actLink, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = activeTextEdit()) {
            edit->makeLink();
            edit->setFocus();
        }
    });
    ui->menuEdit->insertMenu(ui->menu_Format->menuAction(), inlineMenu);

    ui->menuEdit->insertMenu(ui->menu_Format->menuAction(), blockMenu);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, actHeading);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, actList);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, actSeqNum);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, actCheckbox);
    ui->mainToolBar->insertSeparator(ui->action_AlignLeft);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, actBold);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, actItalic);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, actStrike);
    ui->mainToolBar->insertAction(ui->action_AlignLeft, actLink);
    ui->mainToolBar->insertSeparator(ui->action_AlignLeft);

    connect(ui->action_AlignLeft, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = currentTextEdit())
            edit->setLineAlignment(Qt::AlignLeft);
    });
    connect(ui->action_AlignCenter, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = currentTextEdit())
            edit->setLineAlignment(Qt::AlignCenter);
    });
    connect(ui->action_AlignRight, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = currentTextEdit())
            edit->setLineAlignment(Qt::AlignRight);
    });
    connect(ui->action_Indent, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = currentTextEdit())
            edit->indent();
    });
    connect(ui->action_Unindent, &QAction::triggered, this, [this]() {
        if (TextEdit *edit = currentTextEdit())
            edit->unindent();
    });
    QAction *actToggleCheckbox = ui->menuEdit->addAction(tr("To&ggle Checkbox"));
    actToggleCheckbox->setShortcuts({
        QKeySequence(Qt::CTRL | Qt::Key_Return),
        QKeySequence(Qt::CTRL | Qt::Key_Enter),
    });
    connect(actToggleCheckbox, &QAction::triggered, this, [this]() {
        TextEdit *edit = currentTextEdit();
        if (!edit) return;
        MarkdownPreview *preview = currentPreviewEdit();
        QWidget *fw = QApplication::focusWidget();
        if (preview && fw && (fw == preview || preview->isAncestorOf(fw))) {
            const int srcPos = preview->prvToSrcPos(preview->textCursor().position());
            const int ln = edit->document()->lineMgr().lineAtPos(srcPos);
            edit->toggleCheckboxAtLine(ln);
        } else {
            edit->toggleCheckboxAtCursor();
        }
    });
    updateUndoRedoEnabled();
    ui->action_Settings->setIcon(QIcon(QStringLiteral(":/MainWindow/images/settings_48.png")));
    ui->action_Settings->setShortcut(QKeySequence(Qt::Key_F8));
    ui->fileToolBar->addSeparator();
    ui->fileToolBar->addAction(ui->action_Settings);
    connect(ui->action_Settings, &QAction::triggered, this, [this]() { onSettings(0); });
    auto *fontColorSettingsSc = new QShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F8), this);
    connect(fontColorSettingsSc, &QShortcut::activated, this, [this]() { onSettings(1); });
    m_cmdLine = new QLineEdit(this);
    m_cmdLine->setFrame(false);
    m_cmdLine->hide();
    m_cmdLine->installEventFilter(this);
    statusBar()->addPermanentWidget(m_cmdLine, 1);
    connect(m_cmdLine, &QLineEdit::textChanged, this, &MainWindow::onViCmdLineTextChanged);
    connect(m_cmdLine, &QLineEdit::returnPressed, this, &MainWindow::onViCmdLineReturn);

    connect(ui->action_ViKeybind, &QAction::toggled, this, [this](bool checked) {
        m_viKeybind = checked;
        QSettings settings;
        settings.setValue(KEY_VI_KEYBIND, m_viKeybind);
        if (m_tabWidget) {
            for (int i = 0; i < m_tabWidget->count(); ++i) {
                if (TextEdit *edit = textEditAt(i))
                    edit->setViEnabled(m_viKeybind);
                if (TextEdit *de = diffEditAt(i))
                    de->setViEnabled(m_viKeybind);
            }
        }
        statusBar()->showMessage(m_viKeybind ? tr("vi keybind: ON (-- NORMAL --)") : tr("vi keybind: OFF"), 3000);
    });
    connect(ui->menu_RecentFiles, &QMenu::aboutToShow, this, &MainWindow::onAboutToShow_RecentFiles);
    connect(ui->menu_FavoriteFiles, &QMenu::aboutToShow, this, &MainWindow::onAboutToShow_FavoriteFiles);
    connect(ui->action_AddThisFavorite, &QAction::triggered, this, &MainWindow::onAction_AddThisFavorite);
    connect(ui->action_gap_buffer, &QAction::triggered, this, [this]() {
        do_test_gapBuffer(this);
    });
    connect(ui->action_PieceTable, &QAction::triggered, this, [this]() {
        do_test_pieceTable(this);
    });
    connect(ui->action_replace_All, &QAction::triggered, this, [this]() {
        do_perf_replaceAll(this);
    });
    connect(ui->action_LineMgr, &QAction::triggered, this, [this]() {
        do_test_lineMgr(this);
    });
    connect(ui->action_ViewLineMgr, &QAction::triggered, this, [this]() {
        do_test_viewLineMgr(this);
    });
    connect(ui->action_TextDocument, &QAction::triggered, this, [this]() {
        do_test_textDocument(this);
    });
    connect(ui->action_TestVi, &QAction::triggered, this, [this]() {
        do_test_vi(this);
    });
    connect(ui->action_BenchmarkPushBack, &QAction::triggered, this, &MainWindow::onBenchmarkPushBack);
    connect(ui->action_BenchmarkPushFront, &QAction::triggered, this, &MainWindow::onBenchmarkPushFront);
	connect(ui->action_AboutViMarkdown, &QAction::triggered, this, &MainWindow::onAction_About);
    {
        const QDate today = QDate::currentDate();
        onCalendarPageChanged(today.year(), today.month());
    }
    {
        const QString initDir = defaultDiaryBaseDir();
        if (QDir(initDir).exists()) {
            QDir::setCurrent(initDir);
            m_lastDir = initDir;
        }
    }
    updateDirBar(QDir::currentPath());
}

TextEdit *MainWindow::addEditorTab(const QString &title, const QString &filePath)
{
    auto *splitter = new QSplitter(Qt::Horizontal, m_tabWidget);
    auto *edit = new TextEdit(splitter);
    {
        QFont f = edit->font();
        if (!m_editorFontFamily.isEmpty())
            f.setFamily(m_editorFontFamily);
        else
            m_editorFontFamily = f.family();
        f.setPointSize(m_editorFontSize);
        edit->setEditorFont(f);
    }
    edit->setLineSpacing(qRound(edit->fontMetrics().height() * m_lineSpacingPercent / 100.0));
    edit->setHeadingColor(m_headingColor);
    edit->setEmphasisColor(m_emphasisColor);
    edit->setSearchMatchColor(m_searchMatchColor);
    edit->setViEnabled(m_viKeybind);
    edit->setKeisenMode(m_keisenMode);
    edit->setThickKeisen(m_thickKeisen);
    edit->viEngine()->setSearchOptions(m_searchIgnoreCase, m_searchRegExp);
    edit->viEngine()->setCallbacks({
        [this](const QString &msg) { statusBar()->showMessage(msg, 5000); },
        [this](QChar prefix) { openViCmdLine(prefix); },
        [this](bool force) {
            if (!m_tabWidget) return;
            const int ix = m_tabWidget->currentIndex();
            if (force) closeTabForce(ix);
            else onTabCloseRequested(ix);
        },
        [this]() { return m_tabWidget ? saveTab(m_tabWidget->currentIndex()) : false; }
    });
    auto *preview = new MarkdownPreview(splitter);
    preview->setPlaceholderText(tr("You can also make simple edits (insert/delete text) here."));
    {
        QFont pf = preview->font();
        if (!m_previewFontFamily.isEmpty())
            pf.setFamily(m_previewFontFamily);
        else
            m_previewFontFamily = pf.family();
        pf.setPointSize(m_previewFontSize);
        preview->setFont(pf);
        preview->document()->setDefaultFont(pf);
        preview->setTableColors(m_tableHeaderColor, m_tableZebraColor1, m_tableZebraColor2);
    }
    preview->setFontSizeChangeCallback([this](int delta) {
        const int newSize = qBound(3, m_previewFontSize + delta, 64);
        if (newSize != m_previewFontSize) {
            applyPreviewFont(m_previewFontFamily, newSize);
            QSettings settings;
            settings.setValue(KEY_PREVIEW_FONT_SIZE, m_previewFontSize);
        }
        statusBar()->showMessage(tr("Preview Font Size: %1 pt").arg(m_previewFontSize), 5000);
    });
    preview->setCheckboxToggledCallback([edit](int line, bool checked) {
        edit->toggleCheckboxAtLine(line, checked);
    });
    preview->setEditCallback([edit](int srcStart, int srcEnd, const QString &text) {
        edit->applyPreviewEdit(srcStart, srcEnd, text);
    });
    preview->setUndoRedoCallback([edit](bool isRedo) {
        if (isRedo)
            edit->redo();
        else
            edit->undo();
    });
    auto syncingCursor = std::make_shared<bool>(false);
    edit->setTextChangedCallback([this, splitter, edit, preview, syncingCursor]() {
        if (edit->isDiffMode()) {
            scheduleDiffUpdate(splitter);
        } else {
            bool headingsChanged = false;
            if (edit->markdownHighlight()) {
                const TextCursor tc = edit->textCursor();
                const int curLine = edit->document()->lineMgr().lineAtPos(tc.position());
                headingsChanged = true;
                preview->updateMarkdown(edit->document(), curLine, &headingsChanged);
                if (!*syncingCursor) {
                    *syncingCursor = true;
                    preview->setCursorFromSrcPos(
                        static_cast<int>(tc.position()),
                        tc.hasSelection() ? static_cast<int>(tc.anchor()) : -1);
                    *syncingCursor = false;
                }
            }
            if (headingsChanged)
                updateOutlineForTab(splitter);
        }
        updateUndoRedoEnabled();
        updateTabTitle(splitter);
    });
    edit->setLayoutChangedCallback([this, splitter, edit]() {
        if (edit->isDiffMode())
            scheduleDiffUpdate(splitter);
    });
    edit->setCursorChangedCallback([edit, preview, syncingCursor]() {
        if (*syncingCursor || !edit->markdownHighlight() || edit->isDiffMode())
            return;
        *syncingCursor = true;
        const TextCursor tc = edit->textCursor();
        preview->setCursorFromSrcPos(
            static_cast<int>(tc.position()),
            tc.hasSelection() ? static_cast<int>(tc.anchor()) : -1);
        *syncingCursor = false;
    });
    connect(preview, &QTextEdit::cursorPositionChanged, edit, [edit, preview, syncingCursor]() {
        if (*syncingCursor || !edit->markdownHighlight() || edit->isDiffMode())
            return;
        *syncingCursor = true;
        const QTextCursor pc = preview->textCursor();
        const int srcPos = preview->prvToSrcPos(pc.position());
        const int srcAnchor = pc.hasSelection() ? preview->prvToSrcPos(pc.anchor()) : -1;
        edit->setCursorPosition(srcPos, srcAnchor);
        *syncingCursor = false;
    });
    edit->setFontSizeChangeCallback([this](int delta) {
        const int newSize = qBound(3, m_editorFontSize + delta, 64);
        if (newSize != m_editorFontSize) {
            applyEditorFont(m_editorFontFamily, newSize);
            QSettings settings;
            settings.setValue(KEY_EDITOR_FONT_SIZE, m_editorFontSize);
        }
        statusBar()->showMessage(tr("Editor Font Size: %1 pt").arg(m_editorFontSize), 5000);
    });

    auto *miniMap = new DiffMiniMap(splitter);
    auto *diffEdit = new TextEdit(splitter);
    diffEdit->setMarkdownHighlight(false);
    diffEdit->setEditorFont(edit->font());
    diffEdit->setLineSpacing(qRound(diffEdit->fontMetrics().height() * m_lineSpacingPercent / 100.0));
    diffEdit->setHeadingColor(m_headingColor);
    diffEdit->setEmphasisColor(m_emphasisColor);
    diffEdit->setSearchMatchColor(m_searchMatchColor);
    diffEdit->setViEnabled(m_viKeybind);
    diffEdit->setKeisenMode(m_keisenMode);
    diffEdit->setThickKeisen(m_thickKeisen);
    diffEdit->viEngine()->setSearchOptions(m_searchIgnoreCase, m_searchRegExp);
    diffEdit->setTextChangedCallback([this, splitter, diffEdit]() {
        if (diffEdit->isDiffMode())
            scheduleDiffUpdate(splitter);
        updateUndoRedoEnabled();
        updateTabTitle(splitter);
    });
    diffEdit->setLayoutChangedCallback([this, splitter, diffEdit]() {
        if (diffEdit->isDiffMode())
            scheduleDiffUpdate(splitter);
    });
    diffEdit->setFontSizeChangeCallback([this](int delta) {
        const int newSize = qBound(3, m_editorFontSize + delta, 64);
        if (newSize != m_editorFontSize) {
            applyEditorFont(m_editorFontFamily, newSize);
            QSettings settings;
            settings.setValue(KEY_EDITOR_FONT_SIZE, m_editorFontSize);
        }
        statusBar()->showMessage(tr("Editor Font Size: %1 pt").arg(m_editorFontSize), 5000);
    });

    auto syncingScroll = std::make_shared<bool>(false);
    auto syncingDiffScroll = std::make_shared<bool>(false);
    miniMap->setScrollCallback([edit, diffEdit, miniMap, syncingDiffScroll](int targetFirstLine) {
        if (!edit->isDiffMode() || !diffEdit->isDiffMode())
            return;
        *syncingDiffScroll = true;
        int clamped = targetFirstLine;
        if (QScrollBar *sb1 = edit->verticalScrollBar()) {
            clamped = qBound(sb1->minimum(), targetFirstLine, sb1->maximum());
            sb1->setValue(clamped);
        }
        if (QScrollBar *sb2 = diffEdit->verticalScrollBar())
            sb2->setValue(qBound(sb2->minimum(), clamped, sb2->maximum()));
        miniMap->setViewportRange(clamped, edit->visibleLineCount());
        *syncingDiffScroll = false;
    });
    connect(edit->verticalScrollBar(), &QScrollBar::valueChanged, diffEdit, [edit, diffEdit, miniMap, syncingDiffScroll](int val) {
        if (*syncingDiffScroll || !edit->isDiffMode() || !diffEdit->isDiffMode())
            return;
        *syncingDiffScroll = true;
        if (QScrollBar *dst = diffEdit->verticalScrollBar())
            dst->setValue(qBound(dst->minimum(), val, dst->maximum()));
        miniMap->setViewportRange(val, edit->visibleLineCount());
        *syncingDiffScroll = false;
    });
    connect(diffEdit->verticalScrollBar(), &QScrollBar::valueChanged, edit, [edit, diffEdit, miniMap, syncingDiffScroll](int val) {
        if (*syncingDiffScroll || !edit->isDiffMode() || !diffEdit->isDiffMode())
            return;
        *syncingDiffScroll = true;
        if (QScrollBar *dst = edit->verticalScrollBar())
            dst->setValue(qBound(dst->minimum(), val, dst->maximum()));
        miniMap->setViewportRange(val, edit->visibleLineCount());
        *syncingDiffScroll = false;
    });
    connect(edit->verticalScrollBar(), &QScrollBar::valueChanged, preview, [edit, preview, syncingScroll](int val) {
        if (*syncingScroll || !edit->markdownHighlight() || edit->isDiffMode())
            return;
        QScrollBar *editSb = edit->verticalScrollBar();
        QScrollBar *prevSb = preview->verticalScrollBar();
        if (!editSb || !prevSb)
            return;
        *syncingScroll = true;
        if (editSb->maximum() <= 0 || val <= editSb->minimum()) {
            prevSb->setValue(prevSb->minimum());
        } else if (val >= editSb->maximum()) {
            prevSb->setValue(prevSb->maximum());
        } else {
            const ViewLineMgr &mgr = edit->document()->lineMgr();
            const int ln = mgr.viewLineToLine(val);
            const int firstVl = mgr.lineToViewLine(ln);
            const int nVl = mgr.viewLineCountIn(ln);
            const qreal frac = (nVl > 1) ? qreal(val - firstVl) / qreal(nVl) : 0.0;
            preview->scrollToSourceLine(ln, frac);
        }
        *syncingScroll = false;
    });
    connect(preview->verticalScrollBar(), &QScrollBar::valueChanged, edit, [edit, preview, syncingScroll](int val) {
        if (*syncingScroll || !edit->markdownHighlight() || edit->isDiffMode())
            return;
        QScrollBar *editSb = edit->verticalScrollBar();
        QScrollBar *prevSb = preview->verticalScrollBar();
        if (!editSb || !prevSb)
            return;
        *syncingScroll = true;
        if (prevSb->maximum() <= 0 || val <= prevSb->minimum()) {
            editSb->setValue(editSb->minimum());
        } else if (val >= prevSb->maximum()) {
            editSb->setValue(editSb->maximum());
        } else {
            int srcLine = 0;
            qreal frac = 0.0;
            if (preview->topSourceLine(srcLine, frac)) {
                const ViewLineMgr &mgr = edit->document()->lineMgr();
                const int clampedLine = qBound(0, srcLine, qMax(0, mgr.lineCount() - 1));
                const int firstVl = mgr.lineToViewLine(clampedLine);
                const int nVl = mgr.viewLineCountIn(clampedLine);
                const int targetVl = firstVl + qBound(0, static_cast<int>(frac * nVl), qMax(0, nVl - 1));
                editSb->setValue(qBound(editSb->minimum(), targetVl, editSb->maximum()));
            }
        }
        *syncingScroll = false;
    });
    splitter->addWidget(edit);
    splitter->addWidget(preview);
    splitter->addWidget(miniMap);
    splitter->addWidget(diffEdit);
    miniMap->hide();
    diffEdit->hide();
    splitter->setCollapsible(2, false);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);
    splitter->setStretchFactor(2, 0);
    splitter->setStretchFactor(3, 1);
    splitter->setSizes({1000, 1000, 0, 0});
    splitter->setProperty(PROP_FILE_PATH, filePath);
    splitter->setProperty(PROP_BASE_TITLE, title);
    splitter->setProperty(PROP_DIFF_MODE, false);

    int index = m_tabWidget->addTab(splitter, title);
    if (!filePath.isEmpty())
        m_tabWidget->setTabToolTip(index, filePath);
    m_tabWidget->setCurrentIndex(index);
    updateOutlineForTab(splitter);
    return edit;
}

TextEdit *MainWindow::textEditAt(int index) const
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return nullptr;
    auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->widget(index));
    return splitter ? dynamic_cast<TextEdit *>(splitter->widget(0)) : nullptr;
}

TextEdit *MainWindow::diffEditAt(int index) const
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return nullptr;
    auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->widget(index));
    return (splitter && splitter->count() >= 4) ? dynamic_cast<TextEdit *>(splitter->widget(3)) : nullptr;
}

TextEdit *MainWindow::currentTextEdit() const
{
    return m_tabWidget ? textEditAt(m_tabWidget->currentIndex()) : nullptr;
}

TextEdit *MainWindow::currentDiffEdit() const
{
    return m_tabWidget ? diffEditAt(m_tabWidget->currentIndex()) : nullptr;
}

TextEdit *MainWindow::activeTextEdit() const
{
    TextEdit *de = currentDiffEdit();
    QWidget *fw = QApplication::focusWidget();
    if (de && de->isVisible() && fw && (fw == de || de->isAncestorOf(fw)))
        return de;
    return currentTextEdit();
}

MarkdownPreview *MainWindow::currentPreviewEdit() const
{
    if (!m_tabWidget)
        return nullptr;
    auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->currentWidget());
    return splitter ? dynamic_cast<MarkdownPreview *>(splitter->widget(1)) : nullptr;
}

void MainWindow::scheduleDiffUpdate(QWidget *tab)
{
    if (!tab || !m_diffTimer)
        return;
    m_pendingDiffTab = tab;
    m_diffTimer->start();
}

void MainWindow::recomputeDiffForTab(QWidget *tab)
{
    auto *splitter = qobject_cast<QSplitter *>(tab);
    if (!splitter || splitter->count() < 4)
        return;
    auto *edit = dynamic_cast<TextEdit *>(splitter->widget(0));
    auto *miniMap = dynamic_cast<DiffMiniMap *>(splitter->widget(2));
    auto *diffEdit = dynamic_cast<TextEdit *>(splitter->widget(3));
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
}

void MainWindow::onToggleDiffMode(bool checked)
{
    if (!m_tabWidget)
        return;
    auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->currentWidget());
    if (!splitter || splitter->count() < 4)
        return;
    auto *edit = dynamic_cast<TextEdit *>(splitter->widget(0));
    auto *preview = dynamic_cast<MarkdownPreview *>(splitter->widget(1));
    auto *miniMap = dynamic_cast<DiffMiniMap *>(splitter->widget(2));
    auto *diffEdit = dynamic_cast<TextEdit *>(splitter->widget(3));
    if (!edit || !preview || !miniMap || !diffEdit)
        return;

    const bool wasDiff = splitter->property(PROP_DIFF_MODE).toBool();
    if (wasDiff == checked)
        return;

    splitter->setProperty(PROP_DIFF_MODE, checked);
    if (checked) {
        preview->hide();
        miniMap->show();
        diffEdit->show();
        splitter->setSizes({1000, 0, kDiffMiniMapWidth, 1000});
        edit->setDiffMode(true, false);
        diffEdit->setDiffMode(true, true);
        recomputeDiffForTab(splitter);
        QPointer<QWidget> guard(splitter);
        QTimer::singleShot(0, this, [this, guard]() {
            if (guard)
                recomputeDiffForTab(guard);
        });
        statusBar()->showMessage(tr("Diff mode: ON"), 3000);
    } else {
        edit->setDiffMode(false);
        diffEdit->setDiffMode(false);
        miniMap->hide();
        diffEdit->hide();
        preview->show();
        splitter->setSizes({1000, 1000, 0, 0});
        splitter->setProperty(PROP_DIFF_PEER_PATH, QString());
        splitter->setProperty(PROP_DIFF_PEER_LABEL, QString());
        if (edit->markdownHighlight())
            preview->setMarkdown(edit->document());
        edit->setFocus();
        statusBar()->showMessage(tr("Diff mode: OFF"), 3000);
    }
    updateTabTitle(splitter);
    updateUndoRedoEnabled();
}

void MainWindow::onDiffWithFile()
{
    if (!m_tabWidget)
        return;
    auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->currentWidget());
    if (!splitter || splitter->count() < 4)
        return;
    auto *diffEdit = dynamic_cast<TextEdit *>(splitter->widget(3));
    if (!diffEdit)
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

    QString content;
    QStringConverter::Encoding encoding = QStringConverter::Utf8;
    bool withBOM = false;
    bool useCRLF = false;
    QString errMsg;
    if (!readTextFileWithMeta(filePath, content, encoding, withBOM, useCRLF, errMsg)) {
        QMessageBox::warning(this, tr("Open Error"),
            tr("Could not open file:\n%1\n\n%2").arg(filePath, errMsg));
        return;
    }

    const QFileInfo fi(filePath);
    m_lastDir = fi.absolutePath();
    splitter->setProperty(PROP_DIFF_PEER_PATH, QDir::cleanPath(fi.absoluteFilePath()));
    splitter->setProperty(PROP_DIFF_PEER_LABEL, fi.fileName());
    diffEdit->setPlainText(content);
    diffEdit->document()->setModified(false);
    if (m_actDiffMode && !m_actDiffMode->isChecked()) {
        m_actDiffMode->setChecked(true);
    } else {
        recomputeDiffForTab(splitter);
    }
    updateTabTitle(splitter);
    statusBar()->showMessage(tr("Diff with: %1").arg(filePath), 5000);
}

void MainWindow::onDiffWithClipboard()
{
    if (!m_tabWidget)
        return;
    auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->currentWidget());
    if (!splitter || splitter->count() < 4)
        return;
    auto *diffEdit = dynamic_cast<TextEdit *>(splitter->widget(3));
    if (!diffEdit)
        return;

    QString content = QApplication::clipboard()->text();
    content.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    content.replace(QChar('\r'), QChar('\n'));

    splitter->setProperty(PROP_DIFF_PEER_PATH, QString());
    splitter->setProperty(PROP_DIFF_PEER_LABEL, QStringLiteral("Clipboard"));
    diffEdit->setPlainText(content);
    diffEdit->document()->setModified(false);
    if (m_actDiffMode && !m_actDiffMode->isChecked()) {
        m_actDiffMode->setChecked(true);
    } else {
        recomputeDiffForTab(splitter);
    }
    updateTabTitle(splitter);
    statusBar()->showMessage(tr("Diff with Clipboard"), 5000);
}

int MainWindow::findTabByFilePath(const QString &cleanPath) const
{
    if (!m_tabWidget || cleanPath.isEmpty())
        return -1;
#ifdef Q_OS_WIN
    constexpr Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
    constexpr Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        QWidget *w = m_tabWidget->widget(i);
        if (w && w->property(PROP_FILE_PATH).toString().compare(cleanPath, cs) == 0)
            return i;
    }
    return -1;
}

void MainWindow::onCurrentTabChanged(int index)
{
    if (m_cmdLine && m_cmdLine->isVisible()) {
        m_cmdLine->hide();
        cancelViIncSearch();
    }
    //	閉じたタブの履歴エントリを掃除し、アクティブになったタブを履歴末尾（最新）へ積む
    for (int i = m_tabHistory.size() - 1; i >= 0; --i) {
        if (!m_tabHistory[i] || !m_tabWidget || m_tabWidget->indexOf(m_tabHistory[i]) < 0)
            m_tabHistory.removeAt(i);
    }
    if (index < 0) {
        setWindowTitle(QStringLiteral("viMarkdown ") + VER_STR);
        if (m_actDiffMode) {
            const QSignalBlocker sb(m_actDiffMode);
            m_actDiffMode->setChecked(false);
        }
        updateUndoRedoEnabled();
        setFocus();
        return;
    }
    if (QWidget *w = m_tabWidget ? m_tabWidget->widget(index) : nullptr) {
        for (int i = m_tabHistory.size() - 1; i >= 0; --i) {
            if (m_tabHistory[i] == w)
                m_tabHistory.removeAt(i);
        }
        m_tabHistory.append(w);
        if (m_actDiffMode) {
            const QSignalBlocker sb(m_actDiffMode);
            m_actDiffMode->setChecked(w->property(PROP_DIFF_MODE).toBool());
        }
    }
    setWindowTitle(m_tabWidget->tabText(index) + QStringLiteral(" - viMarkdown ") + VER_STR);
    updateUndoRedoEnabled();
    if (QWidget *w = m_tabWidget->widget(index)) {
        const QString fp = w->property(PROP_FILE_PATH).toString();
        if (!fp.isEmpty())
            updateDirBar(QFileInfo(fp).absolutePath());
    }
    if (TextEdit *edit = currentTextEdit())
        edit->setFocus();
}

void MainWindow::updateTabTitle(QWidget *tab)
{
    if (!m_tabWidget || !tab)
        return;
    const int index = m_tabWidget->indexOf(tab);
    if (index < 0)
        return;
    QString base = tab->property(PROP_BASE_TITLE).toString();
    if (base.isEmpty()) {
        base = m_tabWidget->tabText(index);
        if (base.endsWith(QStringLiteral(" *")))
            base.chop(2);
        tab->setProperty(PROP_BASE_TITLE, base);
    }
    TextEdit *edit = textEditAt(index);
    const bool modified = (edit && edit->document()->isModified());
    QString display = modified ? (base + QStringLiteral(" *")) : base;
    const QString leftPath = tab->property(PROP_FILE_PATH).toString();
    QString tip = leftPath;
    if (tab->property(PROP_DIFF_MODE).toBool()) {
        QString peerLabel = tab->property(PROP_DIFF_PEER_LABEL).toString();
        if (peerLabel.isEmpty())
            peerLabel = QStringLiteral("(Empty)");
        TextEdit *diffEdit = diffEditAt(index);
        const bool peerMod = (diffEdit && diffEdit->document()->isModified());
        const QString peerDisplay = peerMod ? (peerLabel + QStringLiteral(" *")) : peerLabel;
        display += QStringLiteral(" ↔ ") + peerDisplay;
        const QString peerPath = tab->property(PROP_DIFF_PEER_PATH).toString();
        if (!peerPath.isEmpty()) {
            tip = tip.isEmpty()
                ? (QStringLiteral("↔ ") + peerPath)
                : (tip + QStringLiteral("\n↔ ") + peerPath);
        }
    }
    if (m_tabWidget->tabText(index) != display)
        m_tabWidget->setTabText(index, display);
    if (m_tabWidget->tabToolTip(index) != tip)
        m_tabWidget->setTabToolTip(index, tip);
    if (index == m_tabWidget->currentIndex())
        setWindowTitle(display + QStringLiteral(" - viMarkdown ") + VER_STR);
}

void MainWindow::onSwitchToAltFile()
{
    if (!m_tabWidget || m_tabWidget->count() < 2)
        return;
    QWidget *cur = m_tabWidget->currentWidget();
    for (int i = m_tabHistory.size() - 1; i >= 0; --i) {
        QWidget *cand = m_tabHistory[i];
        if (!cand || cand == cur)
            continue;
        const int ix = m_tabWidget->indexOf(cand);
        if (ix >= 0) {
            m_tabWidget->setCurrentIndex(ix);
            return;
        }
    }
}

void MainWindow::onSwitchPane()
{
    TextEdit *edit = currentTextEdit();
    TextEdit *diffEdit = currentDiffEdit();
    MarkdownPreview *preview = currentPreviewEdit();
    QWidget *fw = QApplication::focusWidget();
    const bool focusInEdit = edit && fw && (fw == edit || edit->isAncestorOf(fw));
    if (diffEdit && diffEdit->isVisible()) {
        if (focusInEdit)
            diffEdit->setFocus();
        else if (edit)
            edit->setFocus();
        return;
    }
    if (!edit && !preview)
        return;
    if (focusInEdit && preview && preview->isVisible()) {
        preview->setFocus();
    } else if (edit) {
        edit->setFocus();
    } else if (preview) {
        preview->setFocus();
    }
}

bool MainWindow::maybeSaveTab(int index)
{
    TextEdit *edit = textEditAt(index);
    if (!edit || !edit->document()->isModified())
        return true;

    m_tabWidget->setCurrentIndex(index);
    const QString title = m_tabWidget->tabText(index);
    const QMessageBox::StandardButton ret = QMessageBox::warning(
        this,
        tr("Unsaved Changes"),
        tr("'%1' has been modified.\nDo you want to save your changes?").arg(title),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
        QMessageBox::Save);
    if (ret == QMessageBox::Save)
        return saveTab(index);
    if (ret == QMessageBox::Discard)
        return true;
    return false;
}

void MainWindow::closeTabForce(int index)
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return;
    QWidget *w = m_tabWidget->widget(index);
    removeOutlineForTab(w);
    m_tabWidget->removeTab(index);
    if (w)
        w->deleteLater();
}

void MainWindow::onTabCloseRequested(int index)
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return;
    if (!maybeSaveTab(index))
        return;
    closeTabForce(index);
}

void MainWindow::onClose()
{
    if (m_tabWidget)
        onTabCloseRequested(m_tabWidget->currentIndex());
}

void MainWindow::onUndo()
{
    if (TextEdit *edit = activeTextEdit())
        edit->undo();
    updateUndoRedoEnabled();
}

void MainWindow::onRedo()
{
    if (TextEdit *edit = activeTextEdit())
        edit->redo();
    updateUndoRedoEnabled();
}

void MainWindow::updateUndoRedoEnabled()
{
    TextEdit *edit = activeTextEdit();
    ui->action_Undo->setEnabled(edit && edit->document()->canUndo());
    ui->action_Redo->setEnabled(edit && edit->document()->canRedo());
}

void MainWindow::applyLineSpacing(int percent)
{
    m_lineSpacingPercent = qBound(0, (percent / 10) * 10, 100);
    if (!m_tabWidget)
        return;
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        if (TextEdit *edit = textEditAt(i))
            edit->setLineSpacing(qRound(edit->fontMetrics().height() * m_lineSpacingPercent / 100.0));
        if (TextEdit *de = diffEditAt(i))
            de->setLineSpacing(qRound(de->fontMetrics().height() * m_lineSpacingPercent / 100.0));
    }
}

void MainWindow::applyColors(const QColor &heading, const QColor &emphasis, const QColor &searchMatch)
{
    if (heading.isValid()) m_headingColor = heading;
    if (emphasis.isValid()) m_emphasisColor = emphasis;
    if (searchMatch.isValid()) m_searchMatchColor = searchMatch;
    if (!m_tabWidget)
        return;
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        if (TextEdit *edit = textEditAt(i)) {
            edit->setHeadingColor(m_headingColor);
            edit->setEmphasisColor(m_emphasisColor);
            edit->setSearchMatchColor(m_searchMatchColor);
        }
        if (TextEdit *de = diffEditAt(i)) {
            de->setHeadingColor(m_headingColor);
            de->setEmphasisColor(m_emphasisColor);
            de->setSearchMatchColor(m_searchMatchColor);
        }
    }
}

void MainWindow::applyTableColors(const QColor &header, const QColor &zebra1, const QColor &zebra2)
{
    if (header.isValid()) m_tableHeaderColor = header;
    if (zebra1.isValid()) m_tableZebraColor1 = zebra1;
    if (zebra2.isValid()) m_tableZebraColor2 = zebra2;
    if (!m_tabWidget)
        return;
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->widget(i));
        auto *edit = splitter ? dynamic_cast<TextEdit *>(splitter->widget(0)) : nullptr;
        auto *preview = splitter ? dynamic_cast<MarkdownPreview *>(splitter->widget(1)) : nullptr;
        if (preview) {
            preview->setTableColors(m_tableHeaderColor, m_tableZebraColor1, m_tableZebraColor2);
            if (edit && edit->markdownHighlight())
                preview->setMarkdown(edit->document());
        }
    }
}

void MainWindow::applyEditorFont(const QString &family, int pointSize)
{
    if (!family.isEmpty())
        m_editorFontFamily = family;
    m_editorFontSize = qBound(3, pointSize, 64);
    if (!m_tabWidget)
        return;
    auto applyTo = [this](TextEdit *edit) {
        if (!edit) return;
        QFont f = edit->font();
        if (!m_editorFontFamily.isEmpty())
            f.setFamily(m_editorFontFamily);
        f.setPointSize(m_editorFontSize);
        edit->setEditorFont(f);
        edit->setLineSpacing(qRound(edit->fontMetrics().height() * m_lineSpacingPercent / 100.0));
    };
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        applyTo(textEditAt(i));
        applyTo(diffEditAt(i));
        if (QWidget *w = m_tabWidget->widget(i); w && w->property(PROP_DIFF_MODE).toBool())
            scheduleDiffUpdate(w);
    }
}

void MainWindow::applyPreviewFont(const QString &family, int pointSize)
{
    if (!family.isEmpty())
        m_previewFontFamily = family;
    m_previewFontSize = qBound(3, pointSize, 64);
    if (!m_tabWidget)
        return;
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        auto *splitter = qobject_cast<QSplitter *>(m_tabWidget->widget(i));
        auto *edit = splitter ? dynamic_cast<TextEdit *>(splitter->widget(0)) : nullptr;
        auto *preview = splitter ? dynamic_cast<MarkdownPreview *>(splitter->widget(1)) : nullptr;
        if (preview) {
            QFont f = preview->font();
            if (!m_previewFontFamily.isEmpty())
                f.setFamily(m_previewFontFamily);
            f.setPointSize(m_previewFontSize);
            preview->setFont(f);
            preview->document()->setDefaultFont(f);
            if (edit && edit->markdownHighlight())
                preview->setMarkdown(edit->document());
        }
    }
}

void MainWindow::applyOutputFontSize(int pointSize)
{
    m_outputFontSize = qBound(3, pointSize, 64);
    if (ui && ui->plainTextEdit) {
        QFont f = ui->plainTextEdit->font();
        f.setPointSize(m_outputFontSize);
        ui->plainTextEdit->setFont(f);
    }
}

void MainWindow::onSettings(int initialTab)
{
    const int origPercent = m_lineSpacingPercent;
    const QColor origHeading = m_headingColor;
    const QColor origEmphasis = m_emphasisColor;
    const QColor origSearchMatch = m_searchMatchColor;
    const QString origFontFamily = m_editorFontFamily;
    const int origFontSize = m_editorFontSize;
    const QString origPreviewFontFamily = m_previewFontFamily;
    const int origPreviewFontSize = m_previewFontSize;
    const int origOutputFontSize = m_outputFontSize;
    const QColor origTableHeader = m_tableHeaderColor;
    const QColor origTableZebra1 = m_tableZebraColor1;
    const QColor origTableZebra2 = m_tableZebraColor2;
    const QString origDefaultDir = defaultDiaryBaseDir();
    const bool origViKeybind = m_viKeybind;

    QDialog dlg(this);
    dlg.setWindowTitle(tr("Settings"));
    dlg.resize(640, 340);
    auto *layout = new QVBoxLayout(&dlg);
    auto *tabs = new QTabWidget(&dlg);

    //	Page 0: General
    auto *generalPage = new QWidget(tabs);
    auto *generalLayout = new QVBoxLayout(generalPage);
    auto *generalForm = new QFormLayout();
    auto *defaultDirRow = new QHBoxLayout();
    auto *defaultDirEdit = new QLineEdit(origDefaultDir, generalPage);
    auto *defaultDirBrowse = new QPushButton(tr("Browse..."), generalPage);
    connect(defaultDirBrowse, &QPushButton::clicked, &dlg, [&dlg, defaultDirEdit]() {
        const QString chosen = QFileDialog::getExistingDirectory(&dlg, tr("Select Default Directory"), defaultDirEdit->text());
        if (!chosen.isEmpty())
            defaultDirEdit->setText(QDir::cleanPath(chosen));
    });
    defaultDirRow->addWidget(defaultDirEdit, 1);
    defaultDirRow->addWidget(defaultDirBrowse);
    generalForm->addRow(tr("Default Directory:"), defaultDirRow);

    auto *viKeybindChk = new QCheckBox(tr("Enable vi keybindings"), generalPage);
    viKeybindChk->setChecked(m_viKeybind);
    generalForm->addRow(QString(), viKeybindChk);
    generalLayout->addLayout(generalForm);
    generalLayout->addStretch();
    tabs->addTab(generalPage, tr("General"));

    //	Page 1: Font / Color
    auto *fontColorPage = new QWidget(tabs);
    auto *fontColorLayout = new QVBoxLayout(fontColorPage);
    auto *groupsRow = new QHBoxLayout();

    auto *editorGroup = new QGroupBox(tr("Editor"), fontColorPage);
    auto *editorForm = new QFormLayout(editorGroup);
    auto *fontCombo = new QFontComboBox(editorGroup);
    fontCombo->setFontFilters(QFontComboBox::MonospacedFonts);
    if (!m_editorFontFamily.isEmpty())
        fontCombo->setCurrentFont(QFont(m_editorFontFamily));
    connect(fontCombo, &QFontComboBox::currentFontChanged, this, [this](const QFont &f) {
        applyEditorFont(f.family(), m_editorFontSize);
    });
    editorForm->addRow(tr("Font:"), fontCombo);

    auto *fontSizeSpin = new QSpinBox(editorGroup);
    fontSizeSpin->setRange(3, 64);
    fontSizeSpin->setSingleStep(1);
    fontSizeSpin->setSuffix(QStringLiteral(" pt"));
    fontSizeSpin->setValue(m_editorFontSize);
    connect(fontSizeSpin, &QSpinBox::valueChanged, this, [this](int val) {
        applyEditorFont(m_editorFontFamily, val);
    });
    editorForm->addRow(tr("Font Size:"), fontSizeSpin);

    auto *lineSpacingSpin = new QSpinBox(editorGroup);
    lineSpacingSpin->setRange(0, 100);
    lineSpacingSpin->setSingleStep(10);
    lineSpacingSpin->setSuffix(QStringLiteral("%"));
    lineSpacingSpin->setValue(m_lineSpacingPercent);
    if (QLineEdit *le = lineSpacingSpin->findChild<QLineEdit *>()) {
        le->setReadOnly(true);
        le->setFocusPolicy(Qt::NoFocus);
    }
    connect(lineSpacingSpin, &QSpinBox::valueChanged, this, [this](int val) {
        applyLineSpacing(val);
    });
    editorForm->addRow(tr("Line Spacing:"), lineSpacingSpin);

    auto *headingColorBtn = new QPushButton(editorGroup);
    setColorButtonStyle(headingColorBtn, m_headingColor);
    connect(headingColorBtn, &QPushButton::clicked, &dlg, [this, &dlg, headingColorBtn]() {
        QColor c = QColorDialog::getColor(m_headingColor, &dlg, tr("Select Heading Color"));
        if (c.isValid()) {
            setColorButtonStyle(headingColorBtn, c);
            applyColors(c, m_emphasisColor, m_searchMatchColor);
        }
    });
    editorForm->addRow(tr("Heading Color:"), headingColorBtn);

    auto *emphasisColorBtn = new QPushButton(editorGroup);
    setColorButtonStyle(emphasisColorBtn, m_emphasisColor);
    connect(emphasisColorBtn, &QPushButton::clicked, &dlg, [this, &dlg, emphasisColorBtn]() {
        QColor c = QColorDialog::getColor(m_emphasisColor, &dlg, tr("Select Emphasis Color"));
        if (c.isValid()) {
            setColorButtonStyle(emphasisColorBtn, c);
            applyColors(m_headingColor, c, m_searchMatchColor);
        }
    });
    editorForm->addRow(tr("Emphasis Color:"), emphasisColorBtn);

    auto *searchMatchColorBtn = new QPushButton(editorGroup);
    setColorButtonStyle(searchMatchColorBtn, m_searchMatchColor);
    connect(searchMatchColorBtn, &QPushButton::clicked, &dlg, [this, &dlg, searchMatchColorBtn]() {
        QColor c = QColorDialog::getColor(m_searchMatchColor, &dlg, tr("Select Search Match Color"));
        if (c.isValid()) {
            setColorButtonStyle(searchMatchColorBtn, c);
            applyColors(m_headingColor, m_emphasisColor, c);
        }
    });
    editorForm->addRow(tr("Search Match Color:"), searchMatchColorBtn);
    groupsRow->addWidget(editorGroup, 1);

    auto *previewGroup = new QGroupBox(tr("Preview"), &dlg);
    auto *previewForm = new QFormLayout(previewGroup);
    auto *previewFontCombo = new QFontComboBox(previewGroup);
    if (!m_previewFontFamily.isEmpty())
        previewFontCombo->setCurrentFont(QFont(m_previewFontFamily));
    connect(previewFontCombo, &QFontComboBox::currentFontChanged, this, [this](const QFont &f) {
        applyPreviewFont(f.family(), m_previewFontSize);
    });
    previewForm->addRow(tr("Font:"), previewFontCombo);

    auto *previewFontSizeSpin = new QSpinBox(previewGroup);
    previewFontSizeSpin->setRange(3, 64);
    previewFontSizeSpin->setSingleStep(1);
    previewFontSizeSpin->setSuffix(QStringLiteral(" pt"));
    previewFontSizeSpin->setValue(m_previewFontSize);
    connect(previewFontSizeSpin, &QSpinBox::valueChanged, this, [this](int val) {
        applyPreviewFont(m_previewFontFamily, val);
    });
    previewForm->addRow(tr("Font Size:"), previewFontSizeSpin);

    auto *tableHeaderColorBtn = new QPushButton(previewGroup);
    setColorButtonStyle(tableHeaderColorBtn, m_tableHeaderColor);
    connect(tableHeaderColorBtn, &QPushButton::clicked, &dlg, [this, &dlg, tableHeaderColorBtn]() {
        QColor c = QColorDialog::getColor(m_tableHeaderColor, &dlg, tr("Select Table Header Color"));
        if (c.isValid()) {
            setColorButtonStyle(tableHeaderColorBtn, c);
            applyTableColors(c, m_tableZebraColor1, m_tableZebraColor2);
        }
    });
    previewForm->addRow(tr("Table Header Color:"), tableHeaderColorBtn);

    auto *tableZebra1ColorBtn = new QPushButton(previewGroup);
    setColorButtonStyle(tableZebra1ColorBtn, m_tableZebraColor1);
    connect(tableZebra1ColorBtn, &QPushButton::clicked, &dlg, [this, &dlg, tableZebra1ColorBtn]() {
        QColor c = QColorDialog::getColor(m_tableZebraColor1, &dlg, tr("Select Table Zebra Color 1"));
        if (c.isValid()) {
            setColorButtonStyle(tableZebra1ColorBtn, c);
            applyTableColors(m_tableHeaderColor, c, m_tableZebraColor2);
        }
    });
    previewForm->addRow(tr("Table Zebra Color 1:"), tableZebra1ColorBtn);

    auto *tableZebra2ColorBtn = new QPushButton(previewGroup);
    setColorButtonStyle(tableZebra2ColorBtn, m_tableZebraColor2);
    connect(tableZebra2ColorBtn, &QPushButton::clicked, &dlg, [this, &dlg, tableZebra2ColorBtn]() {
        QColor c = QColorDialog::getColor(m_tableZebraColor2, &dlg, tr("Select Table Zebra Color 2"));
        if (c.isValid()) {
            setColorButtonStyle(tableZebra2ColorBtn, c);
            applyTableColors(m_tableHeaderColor, m_tableZebraColor1, c);
        }
    });
    previewForm->addRow(tr("Table Zebra Color 2:"), tableZebra2ColorBtn);
    groupsRow->addWidget(previewGroup, 1);

    fontColorLayout->addLayout(groupsRow);

    auto *outputGroup = new QGroupBox(tr("Output"), fontColorPage);
    auto *outputForm = new QFormLayout(outputGroup);
    auto *outputFontSizeSpin = new QSpinBox(outputGroup);
    outputFontSizeSpin->setRange(3, 64);
    outputFontSizeSpin->setSingleStep(1);
    outputFontSizeSpin->setSuffix(QStringLiteral(" pt"));
    outputFontSizeSpin->setValue(m_outputFontSize);
    connect(outputFontSizeSpin, &QSpinBox::valueChanged, this, [this](int val) {
        applyOutputFontSize(val);
    });
    outputForm->addRow(tr("Font Size:"), outputFontSizeSpin);
    fontColorLayout->addWidget(outputGroup);
    fontColorLayout->addStretch();
    tabs->addTab(fontColorPage, tr("Font / Color"));

    tabs->setCurrentIndex(qBound(0, initialTab, tabs->count() - 1));
    layout->addWidget(tabs, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    layout->addWidget(buttons);

    if (dlg.exec() == QDialog::Accepted) {
        const QString newDefaultDir = QDir::cleanPath(defaultDirEdit->text().trimmed());
        if (!newDefaultDir.isEmpty()) {
            QSettings settings;
            settings.setValue(QStringLiteral("defaultDir"), newDefaultDir);
            if (newDefaultDir != origDefaultDir && m_calendarWidget) {
                if (auto *cal = dynamic_cast<DiaryCalendarWidget *>(m_calendarWidget))
                    cal->clearDayInfo();
                onCalendarPageChanged(m_calendarWidget->yearShown(), m_calendarWidget->monthShown());
            }
        }
        if (viKeybindChk->isChecked() != origViKeybind)
            ui->action_ViKeybind->setChecked(viKeybindChk->isChecked());
        applyEditorFont(fontCombo->currentFont().family(), fontSizeSpin->value());
        applyPreviewFont(previewFontCombo->currentFont().family(), previewFontSizeSpin->value());
        applyLineSpacing(lineSpacingSpin->value());
        QSettings settings;
        settings.setValue(KEY_EDITOR_FONT_FAMILY, m_editorFontFamily);
        settings.setValue(KEY_EDITOR_FONT_SIZE, m_editorFontSize);
        settings.setValue(KEY_PREVIEW_FONT_FAMILY, m_previewFontFamily);
        settings.setValue(KEY_PREVIEW_FONT_SIZE, m_previewFontSize);
        settings.setValue(KEY_LINE_SPACING_PERCENT, m_lineSpacingPercent);
        settings.setValue(KEY_HEADING_COLOR, m_headingColor);
        settings.setValue(KEY_EMPHASIS_COLOR, m_emphasisColor);
        settings.setValue(KEY_SEARCH_MATCH_COLOR, m_searchMatchColor);
        settings.setValue(KEY_TABLE_HEADER_COLOR, m_tableHeaderColor);
        settings.setValue(KEY_TABLE_ZEBRA_COLOR1, m_tableZebraColor1);
        settings.setValue(KEY_TABLE_ZEBRA_COLOR2, m_tableZebraColor2);
        settings.setValue(KEY_OUTPUT_FONT_SIZE, m_outputFontSize);
    } else {
        applyEditorFont(origFontFamily, origFontSize);
        applyPreviewFont(origPreviewFontFamily, origPreviewFontSize);
        applyOutputFontSize(origOutputFontSize);
        applyLineSpacing(origPercent);
        applyColors(origHeading, origEmphasis, origSearchMatch);
        applyTableColors(origTableHeader, origTableZebra1, origTableZebra2);
    }
}

void MainWindow::onNewWindow()
{
    static int s_winOffset = 0;
    s_winOffset = (s_winOffset % 10) + 1;
    auto *win = new MainWindow();
    win->setAttribute(Qt::WA_DeleteOnClose, true);
    win->move(pos() + QPoint(24 * s_winOffset, 24 * s_winOffset));
    win->show();
    win->raise();
    win->activateWindow();
}

void MainWindow::activateTab(int index)
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return;
    m_tabWidget->setCurrentIndex(index);
    if (isMinimized())
        showNormal();
    raise();
    activateWindow();
    if (TextEdit *edit = currentTextEdit())
        edit->setFocus();
}

void MainWindow::onNewTab()
{
    TextEdit *edit = addEditorTab(QStringLiteral("Untitled-%1").arg(++m_tabNumber));
    edit->setFocus();
}

void MainWindow::onOpen()
{
    QString filePath = QFileDialog::getOpenFileName(
        this,
        tr("Open File"),
        m_lastDir,
        tr("Markdown Files (*.md);;Text Files (*.txt);;All Files (*)"));
    if (filePath.isEmpty())
        return;

    openFile(filePath);
}

bool MainWindow::saveTab(int index, const QString &explicitPath)
{
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count())
        return false;
    QWidget *tab = m_tabWidget->widget(index);
    TextEdit *edit = textEditAt(index);
    if (!tab || !edit)
        return false;

    QString filePath = explicitPath.isEmpty() ? tab->property(PROP_FILE_PATH).toString() : explicitPath;
    const bool isNewPath = !explicitPath.isEmpty() || filePath.isEmpty();
    if (filePath.isEmpty()) {
        filePath = QFileDialog::getSaveFileName(
            this,
            tr("Save File"),
            m_lastDir,
            tr("Markdown Files (*.md);;Text Files (*.txt);;All Files (*)"));
        if (filePath.isEmpty())
            return false;
    }
    if (isNewPath) {
        filePath = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
        const int other = findTabByFilePath(filePath);
        if (other >= 0 && other != index) {
            QMessageBox::warning(this, tr("Save Error"),
                tr("The file is already open in another tab:\n%1").arg(filePath));
            return false;
        }
    }

    const auto encoding = tab->property(PROP_ENCODING).isValid()
        ? static_cast<QStringConverter::Encoding>(tab->property(PROP_ENCODING).toInt())
        : QStringConverter::Utf8;
    const bool withBOM = tab->property(PROP_WITH_BOM).isValid()
        ? tab->property(PROP_WITH_BOM).toBool()
        : false;
#ifdef Q_OS_WIN
    const bool defaultCRLF = true;
#else
    const bool defaultCRLF = false;
#endif
    const bool useCRLF = tab->property(PROP_USE_CRLF).isValid()
        ? tab->property(PROP_USE_CRLF).toBool()
        : defaultCRLF;

    QString outText = edit->toPlainText();
    if (useCRLF)
        outText.replace(QChar('\n'), QStringLiteral("\r\n"));

    QSaveFile file(filePath);
    file.setDirectWriteFallback(true);
    if (!file.open(QIODevice::WriteOnly)) {
        QMessageBox::warning(this, tr("Save Error"),
            tr("Could not save file:\n%1\n\n%2").arg(filePath, file.errorString()));
        return false;
    }
    QTextStream out(&file);
    out.setEncoding(encoding);
    out.setGenerateByteOrderMark(withBOM);
    out << outText;
    out.flush();
    if (out.status() != QTextStream::Ok || !file.commit()) {
        QMessageBox::warning(this, tr("Save Error"),
            tr("Could not save file:\n%1\n\n%2").arg(filePath, file.errorString()));
        return false;
    }

    if (isNewPath) {
        QFileInfo fi(filePath);
        const bool isMarkdown = (fi.suffix().compare(QStringLiteral("md"), Qt::CaseInsensitive) == 0
            || fi.suffix().compare(QStringLiteral("markdown"), Qt::CaseInsensitive) == 0);
        tab->setProperty(PROP_FILE_PATH, filePath);
        tab->setProperty(PROP_BASE_TITLE, fi.fileName());
        m_tabWidget->setTabText(index, fi.fileName());
        m_tabWidget->setTabToolTip(index, filePath);
        if (index == m_tabWidget->currentIndex())
            setWindowTitle(fi.fileName() + QStringLiteral(" - viMarkdown ") + VER_STR);
        edit->setMarkdownHighlight(isMarkdown);
        if (auto *splitter = qobject_cast<QSplitter *>(tab)) {
            if (auto *preview = dynamic_cast<MarkdownPreview *>(splitter->widget(1))) {
                if (isMarkdown) {
                    preview->document()->setBaseUrl(QUrl::fromLocalFile(fi.absolutePath() + QLatin1Char('/')));
                    preview->setMarkdown(edit->document());
                    edit->updateSearchMarkers();
                } else {
                    preview->clear();
                }
            }
        }
        updateOutlineForTab(tab);
        m_lastDir = fi.absolutePath();
        addToRecentFiles(filePath);
    }

    edit->onSaved();
    updateTabTitle(tab);
    if (m_calendarWidget) {
        const QDate d = QDate::fromString(QFileInfo(filePath).baseName(), QStringLiteral("yyyyMMdd"));
        if (d.isValid() && d.year() == m_calendarWidget->yearShown() && d.month() == m_calendarWidget->monthShown())
            onCalendarPageChanged(d.year(), d.month());
    }
    statusBar()->showMessage(tr("Saved: %1").arg(filePath), 5000);
    return true;
}

void MainWindow::onSave()
{
    if (m_tabWidget)
        saveTab(m_tabWidget->currentIndex());
}

void MainWindow::onSaveAs()
{
    if (!m_tabWidget)
        return;
    const int index = m_tabWidget->currentIndex();
    if (index < 0)
        return;
    QWidget *tab = m_tabWidget->widget(index);
    QString initPath = tab ? tab->property(PROP_FILE_PATH).toString() : QString();
    if (initPath.isEmpty())
        initPath = m_lastDir;
    const QString filePath = QFileDialog::getSaveFileName(
        this,
        tr("Save As"),
        initPath,
        tr("Markdown Files (*.md);;Text Files (*.txt);;All Files (*)"));
    if (filePath.isEmpty())
        return;
    saveTab(index, filePath);
}

bool MainWindow::openFile(const QString &filePath)
{
    QFileInfo fi(filePath);
    QString cleanPath = QDir::cleanPath(fi.absoluteFilePath());

    int existing = findTabByFilePath(cleanPath);
    if (existing >= 0) {
        activateTab(existing);
        return true;
    }
    for (QWidget *topW : QApplication::topLevelWidgets()) {
        auto *otherWin = qobject_cast<MainWindow *>(topW);
        if (!otherWin || otherWin == this)
            continue;
        const int otherIdx = otherWin->findTabByFilePath(cleanPath);
        if (otherIdx >= 0) {
            otherWin->activateTab(otherIdx);
            return true;
        }
    }

    QString text;
    QStringConverter::Encoding encoding = QStringConverter::Utf8;
    bool withBOM = false;
    bool useCRLF = false;
    QString errMsg;
    if (!readTextFileWithMeta(filePath, text, encoding, withBOM, useCRLF, errMsg)) {
        QMessageBox::warning(this, tr("Open Error"),
            tr("Could not open file:\n%1\n\n%2").arg(filePath, errMsg));
        return false;
    }

    const bool isMarkdown = (fi.suffix().compare(QStringLiteral("md"), Qt::CaseInsensitive) == 0
        || fi.suffix().compare(QStringLiteral("markdown"), Qt::CaseInsensitive) == 0);
    if (isMarkdown) {
        text.replace(QChar('\t'), QStringLiteral("  "));
    }
    m_lastDir = fi.absolutePath();

    // カレントタブが未保存変更なしの空の無題タブなら再利用し、そうでなければ新規タブを追加
    QWidget *curTab = m_tabWidget->currentWidget();
    TextEdit *edit = currentTextEdit();
    bool reuseTab = (curTab != nullptr && edit != nullptr
        && curTab->property(PROP_FILE_PATH).toString().isEmpty()
        && !edit->document()->isModified()
        && edit->document()->characterCount() == 0);
    if (reuseTab) {
        int ix = m_tabWidget->currentIndex();
        curTab->setProperty(PROP_FILE_PATH, cleanPath);
        curTab->setProperty(PROP_BASE_TITLE, fi.fileName());
        m_tabWidget->setTabText(ix, fi.fileName());
        m_tabWidget->setTabToolTip(ix, cleanPath);
    } else {
        edit = addEditorTab(fi.fileName(), cleanPath);
    }
    if (QWidget *activeTab = m_tabWidget->currentWidget()) {
        activeTab->setProperty(PROP_ENCODING, static_cast<int>(encoding));
        activeTab->setProperty(PROP_WITH_BOM, withBOM);
        activeTab->setProperty(PROP_USE_CRLF, useCRLF);
    }

    edit->setMarkdownHighlight(isMarkdown);
    edit->setPlainText(text);
    edit->document()->setModified(false);
    updateTabTitle(m_tabWidget->currentWidget());
    if (MarkdownPreview *preview = currentPreviewEdit()) {
        if (isMarkdown) {
            preview->document()->setBaseUrl(QUrl::fromLocalFile(fi.absolutePath() + QLatin1Char('/')));
            preview->setMarkdown(edit->document());
            edit->updateSearchMarkers();
            edit->viewport()->update();
        } else {
            preview->clear();
        }
    }
    setWindowTitle(fi.fileName() + QStringLiteral(" - viMarkdown ") + VER_STR);
    updateOutlineForTab(m_tabWidget->currentWidget());
    updateUndoRedoEnabled();
    statusBar()->showMessage(
        tr("Opened: %1 (%2 chars, %3 lines)")
            .arg(cleanPath)
            .arg(edit->document()->characterCount())
            .arg(edit->document()->lineMgr().lineCount()),
        5000);
    addToRecentFiles(cleanPath);
    updateDirBar(fi.absolutePath());
    edit->setFocus();
    return true;
}

void MainWindow::addToRecentFiles(const QString &fullPath)
{
    QSettings settings;
    QStringList recentFilePaths = settings.value(KEY_RECENT_FILES).toStringList();
    int ix;
    while ((ix = recentFilePaths.indexOf(fullPath)) >= 0)
        recentFilePaths.removeAt(ix);
    recentFilePaths.push_front(fullPath);
    while (recentFilePaths.size() > N_RECENT_FILES)
        recentFilePaths.pop_back();
    settings.setValue(KEY_RECENT_FILES, recentFilePaths);
}

void MainWindow::onAboutToShow_RecentFiles()
{
    ui->menu_RecentFiles->clear();
    QSettings settings;
    QStringList recentFilePaths = settings.value(KEY_RECENT_FILES).toStringList();
    int k = 0;
    QString key;
    for (const QString &fullPathRaw : recentFilePaths) {
        if (++k <= 10)
            key = QString::number(k % 10);
        else
            key = QChar(u'A' + k - 11);
        QString fullPath = QDir::cleanPath(fullPathRaw);
        QAction *act = ui->menu_RecentFiles->addAction("&" + key + " " + fullPath);
        connect(act, &QAction::triggered, this, [this, fullPath, fullPathRaw]() {
            if (!openFile(fullPath)) {
                QSettings settings;
                QStringList recentFilePaths = settings.value(KEY_RECENT_FILES).toStringList();
                recentFilePaths.removeAll(fullPath);
                recentFilePaths.removeAll(fullPathRaw);
                settings.setValue(KEY_RECENT_FILES, recentFilePaths);
            }
        });
    }
}

void MainWindow::onAboutToShow_FavoriteFiles()
{
    QList<QAction *> actions = ui->menu_FavoriteFiles->actions();
    for (int i = 2; i < actions.size(); ++i) {
        QAction *act = actions.at(i);
        ui->menu_FavoriteFiles->removeAction(act);
        delete act;
    }
    QWidget *curTab = m_tabWidget ? m_tabWidget->currentWidget() : nullptr;
    const QString curPath = curTab ? curTab->property(PROP_FILE_PATH).toString() : QString();
    ui->action_AddThisFavorite->setEnabled(!curPath.isEmpty());

    QSettings settings;
    QStringList favoriteFilePaths = settings.value(KEY_FAVORITE_FILES).toStringList();
    int k = 0;
    QString key;
    for (const QString &fullPathRaw : favoriteFilePaths) {
        if (++k <= 10)
            key = QString::number(k % 10);
        else
            key = QChar(u'A' + k - 11);
        QString fullPath = QDir::cleanPath(fullPathRaw);
        QAction *act = ui->menu_FavoriteFiles->addAction("&" + key + " " + fullPath);
        connect(act, &QAction::triggered, this, [this, fullPath, fullPathRaw]() {
            QSettings settings;
            QStringList favs = settings.value(KEY_FAVORITE_FILES).toStringList();
            favs.removeAll(fullPath);
            favs.removeAll(fullPathRaw);
            if (openFile(fullPath))
                favs.push_front(fullPath);
            settings.setValue(KEY_FAVORITE_FILES, favs);
        });
    }
}

void MainWindow::onAction_AddThisFavorite()
{
    QWidget *curTab = m_tabWidget ? m_tabWidget->currentWidget() : nullptr;
    if (!curTab) return;
    const QString fullPath = QDir::cleanPath(curTab->property(PROP_FILE_PATH).toString());
    if (fullPath.isEmpty()) return;

    QSettings settings;
    QStringList favoriteFilePaths = settings.value(KEY_FAVORITE_FILES).toStringList();
    int ix;
    while ((ix = favoriteFilePaths.indexOf(fullPath)) >= 0)
        favoriteFilePaths.removeAt(ix);
    favoriteFilePaths.push_front(fullPath);
    while (favoriteFilePaths.size() > N_RECENT_FILES)
        favoriteFilePaths.pop_back();
    settings.setValue(KEY_FAVORITE_FILES, favoriteFilePaths);
    statusBar()->showMessage(tr("Added to favorites: %1").arg(fullPath), 3000);
}

void MainWindow::onExportPDF()
{
    MarkdownPreview *preview = currentPreviewEdit();
    if (!preview)
        return;

    QString defaultPath;
    if (QWidget *curTab = m_tabWidget ? m_tabWidget->currentWidget() : nullptr) {
        const QString filePath = curTab->property(PROP_FILE_PATH).toString();
        if (!filePath.isEmpty()) {
            const QFileInfo fi(filePath);
            defaultPath = fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName() + QStringLiteral(".pdf");
        } else if (m_tabWidget) {
            QString title = m_tabWidget->tabText(m_tabWidget->currentIndex());
            if (title.endsWith(QLatin1Char('*')))
                title.chop(1);
            defaultPath = QDir::currentPath() + QLatin1Char('/') + title + QStringLiteral(".pdf");
        }
    }

    QString fileName = QFileDialog::getSaveFileName(
        this,
        tr("Export as PDF"),
        defaultPath,
        tr("PDF Files (*.pdf)"));
    if (fileName.isEmpty())
        return;
    if (!fileName.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive))
        fileName += QStringLiteral(".pdf");

    QPrinter printer(QPrinter::HighResolution);
    printer.setOutputFormat(QPrinter::PdfFormat);
    printer.setOutputFileName(fileName);
    preview->print(&printer);
    statusBar()->showMessage(tr("PDF exported: %1").arg(fileName), 5000);
}

void MainWindow::onExportHTML()
{
    MarkdownPreview *preview = currentPreviewEdit();
    if (!preview || !preview->document())
        return;

    QString defaultPath;
    if (QWidget *curTab = m_tabWidget ? m_tabWidget->currentWidget() : nullptr) {
        const QString filePath = curTab->property(PROP_FILE_PATH).toString();
        if (!filePath.isEmpty()) {
            const QFileInfo fi(filePath);
            defaultPath = fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName() + QStringLiteral(".html");
        } else if (m_tabWidget) {
            QString title = m_tabWidget->tabText(m_tabWidget->currentIndex());
            if (title.endsWith(QLatin1Char('*')))
                title.chop(1);
            defaultPath = QDir::currentPath() + QLatin1Char('/') + title + QStringLiteral(".html");
        }
    }

    QString fileName = QFileDialog::getSaveFileName(
        this,
        tr("Export as HTML"),
        defaultPath,
        tr("HTML Files (*.html *.htm)"));
    if (fileName.isEmpty())
        return;
    if (!fileName.endsWith(QStringLiteral(".html"), Qt::CaseInsensitive)
        && !fileName.endsWith(QStringLiteral(".htm"), Qt::CaseInsensitive)) {
        fileName += QStringLiteral(".html");
    }

    QTextDocument *doc = preview->document();
    QString html = doc->toHtml();

    //	埋め込み画像・SVG ブロック（svg://... や file:///...）を Base64 Data URI に変換して単一 HTML 化
    QSet<QString> processed;
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment frag = it.fragment();
            if (!frag.isValid() || !frag.charFormat().isImageFormat())
                continue;
            const QString name = frag.charFormat().toImageFormat().name();
            if (name.isEmpty() || processed.contains(name))
                continue;
            processed.insert(name);
            const QImage img = doc->resource(QTextDocument::ImageResource, QUrl(name)).value<QImage>();
            if (img.isNull())
                continue;
            QByteArray pngBytes;
            QBuffer buf(&pngBytes);
            buf.open(QIODevice::WriteOnly);
            if (!img.save(&buf, "PNG"))
                continue;
            const QString dataUri = QStringLiteral("data:image/png;base64,") + QString::fromLatin1(pngBytes.toBase64());
            html.replace(QStringLiteral("src=\"%1\"").arg(name.toHtmlEscaped()), QStringLiteral("src=\"%1\"").arg(dataUri));
            html.replace(QStringLiteral("src=\"%1\"").arg(name), QStringLiteral("src=\"%1\"").arg(dataUri));
        }
    }

    const int headEnd = html.indexOf(QStringLiteral("</head>"), 0, Qt::CaseInsensitive);
    if (headEnd >= 0) {
        html.insert(headEnd, QStringLiteral("<style>body { max-width: 960px; margin: 24px auto; padding: 0 16px; } img { max-width: 100%; height: auto; }</style>\n"));
    }

    QSaveFile file(fileName);
    file.setDirectWriteFallback(true);
    if (!file.open(QIODevice::WriteOnly)) {
        QMessageBox::warning(this, tr("Export as HTML"), tr("Cannot write file:\n%1").arg(fileName));
        return;
    }
    const QByteArray utf8 = html.toUtf8();
    if (file.write(utf8) != utf8.size() || !file.commit()) {
        QMessageBox::warning(this, tr("Export as HTML"), tr("Cannot write file:\n%1").arg(fileName));
        return;
    }
    statusBar()->showMessage(tr("HTML exported: %1").arg(fileName), 5000);
}

void MainWindow::onExportODT()
{
    MarkdownPreview *preview = currentPreviewEdit();
    if (!preview || !preview->document())
        return;

    QString defaultPath;
    if (QWidget *curTab = m_tabWidget ? m_tabWidget->currentWidget() : nullptr) {
        const QString filePath = curTab->property(PROP_FILE_PATH).toString();
        if (!filePath.isEmpty()) {
            const QFileInfo fi(filePath);
            defaultPath = fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName() + QStringLiteral(".odt");
        } else if (m_tabWidget) {
            QString title = m_tabWidget->tabText(m_tabWidget->currentIndex());
            if (title.endsWith(QLatin1Char('*')))
                title.chop(1);
            defaultPath = QDir::currentPath() + QLatin1Char('/') + title + QStringLiteral(".odt");
        }
    }

    QString fileName = QFileDialog::getSaveFileName(
        this,
        tr("Export as ODT"),
        defaultPath,
        tr("OpenDocument Text (*.odt)"));
    if (fileName.isEmpty())
        return;
    if (!fileName.endsWith(QStringLiteral(".odt"), Qt::CaseInsensitive))
        fileName += QStringLiteral(".odt");

    QTextDocumentWriter writer(fileName, "ODF");
    if (!writer.write(preview->document())) {
        QMessageBox::warning(this, tr("Export as ODT"), tr("Cannot write file:\n%1").arg(fileName));
        return;
    }
    statusBar()->showMessage(tr("ODT exported: %1").arg(fileName), 5000);
}

void MainWindow::onPrint()
{
    MarkdownPreview *preview = currentPreviewEdit();
    if (!preview)
        return;

    QPrinter printer(QPrinter::HighResolution);
    if (QWidget *curTab = m_tabWidget ? m_tabWidget->currentWidget() : nullptr) {
        const QString filePath = curTab->property(PROP_FILE_PATH).toString();
        if (!filePath.isEmpty())
            printer.setDocName(QFileInfo(filePath).fileName());
        else if (m_tabWidget)
            printer.setDocName(m_tabWidget->tabText(m_tabWidget->currentIndex()));
    }
    QPrintDialog dialog(&printer, this);
    dialog.setWindowTitle(tr("Print Document"));
    if (dialog.exec() != QDialog::Accepted)
        return;

    preview->print(&printer);
    statusBar()->showMessage(tr("Print completed."), 5000);
}

void MainWindow::onPrintPreview()
{
    MarkdownPreview *preview = currentPreviewEdit();
    if (!preview)
        return;

    QPrinter printer(QPrinter::HighResolution);
    if (QWidget *curTab = m_tabWidget ? m_tabWidget->currentWidget() : nullptr) {
        const QString filePath = curTab->property(PROP_FILE_PATH).toString();
        if (!filePath.isEmpty())
            printer.setDocName(QFileInfo(filePath).fileName());
        else if (m_tabWidget)
            printer.setDocName(m_tabWidget->tabText(m_tabWidget->currentIndex()));
    }
    QPrintPreviewDialog dialog(&printer, this);
    dialog.setWindowTitle(tr("Print Preview"));
    dialog.resize(900, 700);
    connect(&dialog, &QPrintPreviewDialog::paintRequested, this, [preview](QPrinter *p) {
        preview->print(p);
    });
    dialog.exec();
}

void MainWindow::do_output(const QString& txt)
{
    ui->outputBar->setVisible(true);
    QTextCursor cursor = ui->plainTextEdit->textCursor();
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(txt);
    ui->plainTextEdit->setTextCursor(cursor);
    ui->plainTextEdit->ensureCursorVisible();
    if (txt.contains(QChar('\n')))
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
}

void MainWindow::openViCmdLine(QChar prefix)
{
    if (!m_cmdLine) return;
    m_cmdPrefix = prefix;
    m_exHistIdx = -1;
    m_incSearchActive = false;
    m_incSearchEdit.clear();
    if (prefix == QChar('/') || prefix == QChar('?')) {
        if (TextEdit *edit = currentTextEdit()) {
            m_incSearchActive = true;
            m_incSearchEdit = edit;
            m_incSearchOrigPos = static_cast<int>(edit->textCursor().position());
            m_incSearchOrigScroll = edit->verticalScrollBar()->value();
            m_incSearchOrigHighlight = edit->searchHighlightPattern();
        }
    }
    statusBar()->clearMessage();
    m_cmdLine->setText(QString(prefix));
    m_cmdLine->show();
    m_cmdLine->setFocus();
    m_cmdLine->setCursorPosition(1);
}

void MainWindow::onViCmdLineTextChanged(const QString &raw)
{
    if (!m_incSearchActive || !m_cmdLine || !m_cmdLine->isVisible())
        return;
    TextEdit *edit = static_cast<TextEdit *>(m_incSearchEdit.data());
    if (!edit || raw.isEmpty())
        return;
    const QChar pref = raw[0];
    if (pref != QChar('/') && pref != QChar('?'))
        return;
    const QString pat = raw.mid(1);
    if (pat.isEmpty()) {
        TextCursor c = edit->textCursor();
        c.setPosition(qBound(0, m_incSearchOrigPos, static_cast<int>(edit->document()->characterCount())));
        edit->setTextCursor(c);
        edit->verticalScrollBar()->setValue(m_incSearchOrigScroll);
        edit->setSearchHighlight(m_incSearchOrigHighlight);
        return;
    }
    if (!edit->viEngine()->previewSearch(edit, pat, pref == QChar('/'), m_incSearchOrigPos)) {
        TextCursor c = edit->textCursor();
        c.setPosition(qBound(0, m_incSearchOrigPos, static_cast<int>(edit->document()->characterCount())));
        edit->setTextCursor(c);
        edit->verticalScrollBar()->setValue(m_incSearchOrigScroll);
    }
}

void MainWindow::cancelViIncSearch()
{
    if (!m_incSearchActive)
        return;
    m_incSearchActive = false;
    if (TextEdit *edit = static_cast<TextEdit *>(m_incSearchEdit.data())) {
        TextCursor c = edit->textCursor();
        c.setPosition(qBound(0, m_incSearchOrigPos, static_cast<int>(edit->document()->characterCount())));
        edit->setTextCursor(c);
        edit->verticalScrollBar()->setValue(m_incSearchOrigScroll);
        edit->setSearchHighlight(m_incSearchOrigHighlight);
    }
    m_incSearchEdit.clear();
}

void MainWindow::onViCmdLineReturn()
{
    if (!m_cmdLine) return;
    QString raw = m_cmdLine->text();
    const bool wasIncSearch = m_incSearchActive;
    TextEdit *incEdit = static_cast<TextEdit *>(m_incSearchEdit.data());
    m_incSearchActive = false;
    m_incSearchEdit.clear();
    m_cmdLine->hide();
    TextEdit *edit = currentTextEdit();
    if (edit)
        edit->setFocus();
    else
        setFocus();

    if (raw.isEmpty()) return;
    const QChar pref = raw[0];
    const QString body = (pref == QChar(':') || pref == QChar('/') || pref == QChar('?')) ? raw.mid(1) : raw;
    if (!body.isEmpty()) {
        QStringList &hist = (pref == QChar('/') || pref == QChar('?')) ? m_searchHist : m_exHist;
        hist.removeAll(raw);
        hist.push_front(raw);
        while (hist.size() > 50) hist.pop_back();
    }

    if (pref == QChar('/') || pref == QChar('?')) {
        TextEdit *target = incEdit ? incEdit : edit;
        if (!target) return;
        if (!body.isEmpty()) {
            if (wasIncSearch) {
                TextCursor c = target->textCursor();
                c.setPosition(qBound(0, m_incSearchOrigPos, static_cast<int>(target->document()->characterCount())));
                target->setTextCursor(c);
            }
            target->viEngine()->search(target, body, pref == QChar('/'));
            if (m_searchCB) {
                m_toolbarSearchHist.removeAll(body);
                m_toolbarSearchHist.push_front(body);
                while (m_toolbarSearchHist.size() > 20)
                    m_toolbarSearchHist.pop_back();
                QSignalBlocker sb(m_searchCB);
                m_searchCB->clear();
                m_searchCB->addItems(m_toolbarSearchHist);
                m_searchCB->setCurrentText(body);
                QSettings settings;
                settings.setValue(KEY_SEARCH_HISTORY, m_toolbarSearchHist);
            }
        }
        return;
    }

    ViEngine::ExCallbacks cb;
    cb.showStatus = [this](const QString &msg) { statusBar()->showMessage(msg, 5000); };
    cb.showOutput = [this](const QString &txt) { do_output(txt); };
    cb.saveFile = [this](const QString &path) {
        return m_tabWidget ? saveTab(m_tabWidget->currentIndex(), path) : false;
    };
    cb.closeTab = [this](bool force) {
        if (!m_tabWidget || m_tabWidget->count() == 0) {
            close();
            return;
        }
        const int ix = m_tabWidget->currentIndex();
        if (force) closeTabForce(ix);
        else onTabCloseRequested(ix);
    };
    cb.openFile = [this](const QString &path) {
        if (path.isEmpty()) onOpen();
        else openFile(path);
    };
    cb.newTab = [this]() {
        onNewTab();
    };
    const QString prevDir = QDir::currentPath();
    if (edit) {
        edit->viEngine()->executeExCommand(edit, body, cb);
    } else {
        ViEngine tempEngine;
        tempEngine.executeExCommand(nullptr, body, cb);
    }
    if (QDir::currentPath() != prevDir)
        updateDirBar(QDir::currentPath());
}

void MainWindow::keyPressEvent(QKeyEvent *event)
{
    if (!currentTextEdit() && (!m_cmdLine || !m_cmdLine->isVisible())) {
        if (event->text() == QStringLiteral(":")
            && !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
            openViCmdLine(QChar(':'));
            event->accept();
            return;
        }
    }
    QMainWindow::keyPressEvent(event);
}

bool MainWindow::eventFilter(QObject *obj, QEvent *event)
{
    if (ui && ui->plainTextEdit && obj == ui->plainTextEdit->viewport()
        && event->type() == QEvent::MouseButtonDblClick) {
        auto *me = static_cast<QMouseEvent *>(event);
        if (me->button() == Qt::LeftButton) {
            const QTextCursor tc = ui->plainTextEdit->cursorForPosition(me->pos());
            if (jumpToOutputLine(tc.blockNumber()))
                return true;
        }
    }
    if (m_searchCB && obj == m_searchCB->lineEdit() && event->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(event);
        if (ke->key() == Qt::Key_Escape) {
            if (TextEdit *edit = currentTextEdit())
                edit->setFocus();
            else
                setFocus();
            return true;
        }
    }
    if (obj == m_cmdLine && event->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(event);
        if (ke->key() == Qt::Key_Escape) {
#ifdef Q_OS_WIN
            if (HWND hwnd = reinterpret_cast<HWND>(effectiveWinId())) {
                if (HIMC himc = ImmGetContext(hwnd)) {
                    ImmSetOpenStatus(himc, FALSE);
                    ImmReleaseContext(hwnd, himc);
                }
            }
#endif
            m_cmdLine->hide();
            cancelViIncSearch();
            if (TextEdit *edit = currentTextEdit())
                edit->setFocus();
            else
                setFocus();
            return true;
        }
        const bool willClearAll = m_cmdLine->hasSelectedText()
            && m_cmdLine->selectionStart() == 0
            && m_cmdLine->selectedText().size() >= m_cmdLine->text().size();
        if ((ke->key() == Qt::Key_Backspace && (m_cmdLine->text().size() <= 1 || willClearAll))
            || (ke->key() == Qt::Key_Delete && willClearAll)) {
#ifdef Q_OS_WIN
            if (HWND hwnd = reinterpret_cast<HWND>(effectiveWinId())) {
                if (HIMC himc = ImmGetContext(hwnd)) {
                    ImmSetOpenStatus(himc, FALSE);
                    ImmReleaseContext(hwnd, himc);
                }
            }
#endif
            m_cmdLine->hide();
            cancelViIncSearch();
            if (TextEdit *edit = currentTextEdit())
                edit->setFocus();
            else
                setFocus();
            return true;
        }
        const QStringList &hist = (m_cmdPrefix == QChar('/') || m_cmdPrefix == QChar('?')) ? m_searchHist : m_exHist;
        if (ke->key() == Qt::Key_Up && !hist.isEmpty()) {
            m_exHistIdx = qMin(m_exHistIdx + 1, static_cast<int>(hist.size()) - 1);
            m_cmdLine->setText(hist[m_exHistIdx]);
            return true;
        }
        if (ke->key() == Qt::Key_Down) {
            if (m_exHistIdx > 0) {
                --m_exHistIdx;
                m_cmdLine->setText(hist[m_exHistIdx]);
            } else {
                m_exHistIdx = -1;
                m_cmdLine->setText(QString(m_cmdPrefix));
            }
            return true;
        }
    }
    return QMainWindow::eventFilter(obj, event);
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (m_automationMode) {
        event->accept();
        return;
    }
    if (m_tabWidget) {
        for (int i = 0; i < m_tabWidget->count(); ++i) {
            if (!maybeSaveTab(i)) {
                event->ignore();
                return;
            }
        }
    }
    QSettings settings;
    settings.setValue(KEY_WINDOW_GEOMETRY, saveGeometry());
    settings.setValue(KEY_WINDOW_STATE, saveState());
    QMainWindow::closeEvent(event);
}

QTreeWidgetItem *MainWindow::findOutlineTopItem(QWidget *tabWidget) const
{
    if (!m_outlineTree || !tabWidget)
        return nullptr;
    const quintptr key = reinterpret_cast<quintptr>(tabWidget);
    for (int i = 0; i < m_outlineTree->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = m_outlineTree->topLevelItem(i);
        if (item && item->data(0, Qt::UserRole).value<quintptr>() == key)
            return item;
    }
    return nullptr;
}

void MainWindow::removeOutlineForTab(QWidget *tabWidget)
{
    QTreeWidgetItem *top = findOutlineTopItem(tabWidget);
    delete top;
}

void MainWindow::updateOutlineForTab(QWidget *tabWidget)
{
    if (!m_outlineTree || !m_tabWidget || !tabWidget)
        return;
    const int tabIdx = m_tabWidget->indexOf(tabWidget);
    if (tabIdx < 0)
        return;

    QTreeWidgetItem *top = findOutlineTopItem(tabWidget);
    if (!top) {
        top = new QTreeWidgetItem(m_outlineTree);
        top->setData(0, Qt::UserRole, QVariant::fromValue(reinterpret_cast<quintptr>(tabWidget)));
    }
    QString title = tabWidget->property(PROP_BASE_TITLE).toString();
    if (title.isEmpty()) {
        title = m_tabWidget->tabText(tabIdx);
        if (title.endsWith(QStringLiteral(" *")))
            title.chop(2);
    }
    top->setText(0, title);
    qDeleteAll(top->takeChildren());

    auto *splitter = qobject_cast<QSplitter *>(tabWidget);
    auto *edit = splitter ? dynamic_cast<TextEdit *>(splitter->widget(0)) : nullptr;
    if (!edit || !edit->markdownHighlight()) {
        top->setExpanded(true);
        return;
    }

    TextDocument *doc = edit->document();
    const ViewLineMgr &mgr = doc->lineMgr();
    const int nLines = mgr.lineCount();

    QVector<QPair<int, QTreeWidgetItem *>> stack;
    stack.push_back({0, top});
    for (int ln = 0; ln < nLines; ++ln) {
        if (mgr.lineType(ln) != LineMgr::LT_HEADING)
            continue;
        QString line = doc->findBlockByNumber(ln).text();
        if (line.endsWith(QChar('\n'))) line.chop(1);
        if (line.endsWith(QChar('\r'))) line.chop(1);

        int level = 0;
        while (level < line.size() && level < 6 && line[level] == QChar('#'))
            ++level;
        if (level == 0)
            continue;
        qsizetype pos = level;
        while (pos < line.size() && (line[pos] == QChar(' ') || line[pos] == QChar('\t')))
            ++pos;
        const QString headingText = line.mid(pos);

        while (stack.size() > 1 && stack.back().first >= level)
            stack.pop_back();
        auto *item = new QTreeWidgetItem(stack.back().second);
        item->setText(0, QStringLiteral("▪ ") + headingText);
        item->setData(0, Qt::UserRole, ln);
        item->setData(0, Qt::UserRole + 1, QVariant::fromValue(reinterpret_cast<quintptr>(tabWidget)));
        stack.back().second->setExpanded(true);
        stack.push_back({level, item});
    }
    top->setExpanded(true);
}

void MainWindow::onOutlineItemClicked(QTreeWidgetItem *item, int column)
{
    Q_UNUSED(column);
    if (!item || !m_tabWidget)
        return;

    QWidget *tabWidget = nullptr;
    int targetLine = -1;
    if (item->parent() == nullptr) {
        tabWidget = reinterpret_cast<QWidget *>(item->data(0, Qt::UserRole).value<quintptr>());
    } else {
        targetLine = item->data(0, Qt::UserRole).toInt();
        tabWidget = reinterpret_cast<QWidget *>(item->data(0, Qt::UserRole + 1).value<quintptr>());
    }
    const int idx = m_tabWidget->indexOf(tabWidget);
    if (idx < 0)
        return;
    m_tabWidget->setCurrentIndex(idx);

    auto *splitter = qobject_cast<QSplitter *>(tabWidget);
    auto *edit = splitter ? dynamic_cast<TextEdit *>(splitter->widget(0)) : nullptr;
    if (!edit)
        return;
    if (targetLine >= 0) {
        const ViewLineMgr &mgr = edit->document()->lineMgr();
        if (targetLine < mgr.lineCount()) {
            TextCursor cur(edit->document());
            cur.setPosition(mgr.lineStartPos(targetLine));
            edit->setTextCursor(cur);
            edit->verticalScrollBar()->setValue(mgr.lineToViewLine(targetLine));
        }
    }
    edit->setFocus();
}
void MainWindow::onBenchmarkPushBack()
{
    TextEdit *edit = currentTextEdit();
    if (!edit) {
        onNewTab();
        edit = currentTextEdit();
        if (!edit) return;
    }

    //	1セクション = 見出し1行 + 本文24行 = 25行、4セクションで合計100行
    constexpr int kSections = 4;
    constexpr int kBodyLinesPerSection = 24;
    const QString bodyLine = QStringLiteral("body text ").repeated(10) + QChar('\n');
    QString payload;
    payload.reserve(kSections * (16 + kBodyLinesPerSection * bodyLine.size()));
    for (int s = 1; s <= kSections; ++s) {
        payload += QStringLiteral("## heading %1\n").arg(s);
        for (int b = 0; b < kBodyLinesPerSection; ++b)
            payload += bodyLine;
    }

    const bool wasVi = edit->viEngine()->isEnabled();
    if (wasVi)

        edit->setViEnabled(false);
    //	文書末尾へ移動してから1文字ずつ挿入
    TextCursor cur = edit->textCursor();
    cur.setPosition(edit->document()->characterCount());
    edit->setTextCursor(cur);

    const int totalLines = kSections * (1 + kBodyLinesPerSection);
    const qsizetype totalChars = payload.size();
    do_output(QStringLiteral("\n[Benchmark] Push_back: inserting %1 lines (%2 chars) 1 char at a time...\n")
                  .arg(totalLines).arg(totalChars));

    QElapsedTimer timer;
    timer.start();
    for (qsizetype i = 0; i < totalChars; ++i) {
        const QChar ch = payload[i];
        if (ch == QChar('\n')) {
            QKeyEvent ev(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\n"));
            edit->replayKeyEvent(&ev);
        } else {
            QKeyEvent ev(QEvent::KeyPress, 0, Qt::NoModifier, QString(ch));
            edit->replayKeyEvent(&ev);
        }
    }
    const qint64 elapsedMs = timer.elapsed();

    if (wasVi)
        edit->setViEnabled(true);

    const double avgMs = totalChars > 0 ? static_cast<double>(elapsedMs) / static_cast<double>(totalChars) : 0.0;
    do_output(QStringLiteral("[Benchmark] Push_back done: %1 ms (%2 lines, %3 chars, %4 ms/char)\n")
                  .arg(elapsedMs).arg(totalLines).arg(totalChars).arg(avgMs, 0, 'f', 4));
}

void MainWindow::onBenchmarkPushFront()
{
    TextEdit *edit = currentTextEdit();
    if (!edit) {
        onNewTab();
        edit = currentTextEdit();
        if (!edit) return;
    }

    //	1セクション = 見出し1行 + 本文24行 = 25行、4セクションで合計100行
    constexpr int kSections = 4;
    constexpr int kBodyLinesPerSection = 24;
    const QString bodyLine = QStringLiteral("body text ").repeated(10) + QChar('\n');
    QString payload;
    payload.reserve(kSections * (16 + kBodyLinesPerSection * bodyLine.size()));
    for (int s = 1; s <= kSections; ++s) {
        payload += QStringLiteral("## heading %1\n").arg(s);
        for (int b = 0; b < kBodyLinesPerSection; ++b)
            payload += bodyLine;
    }

    const bool wasVi = edit->viEngine()->isEnabled();
    if (wasVi)
        edit->setViEnabled(false);

    const int totalLines = kSections * (1 + kBodyLinesPerSection);
    const qsizetype totalChars = payload.size();
    do_output(QStringLiteral("\n[Benchmark] push_front: inserting %1 lines (%2 chars) 1 char at a time at pos 0...\n")
                  .arg(totalLines).arg(totalChars));

    QElapsedTimer timer;
    timer.start();
    for (qsizetype i = totalChars - 1; i >= 0; --i) {
        TextCursor cur = edit->textCursor();
        cur.setPosition(0);
        edit->setTextCursor(cur);
        const QChar ch = payload[i];
        if (ch == QChar('\n')) {
            QKeyEvent ev(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\n"));
            edit->replayKeyEvent(&ev);
        } else {
            QKeyEvent ev(QEvent::KeyPress, 0, Qt::NoModifier, QString(ch));
            edit->replayKeyEvent(&ev);
        }
    }
    const qint64 elapsedMs = timer.elapsed();

    if (wasVi)
        edit->setViEnabled(true);

    const double avgMs = totalChars > 0 ? static_cast<double>(elapsedMs) / static_cast<double>(totalChars) : 0.0;
    do_output(QStringLiteral("[Benchmark] push_front done: %1 ms (%2 lines, %3 chars, %4 ms/char)\n")
                  .arg(elapsedMs).arg(totalLines).arg(totalChars).arg(avgMs, 0, 'f', 4));
}

void MainWindow::onAction_About() {
	QMessageBox::about(this, 
		"About viMarkdown", // タイトルバー
		
		"<p><big><b>viMarkdown</b></big> " + VER_STR + "</p>"
		"<p>The efficient visual Markdown editor"
		"<br>Copyright (C) 2025, 2026 by N.Tsuda"
		"<br>Powered by C++, <a href=\"https://www.qt.io/\">Qt6</a>, "
		"<a href=\"https://github.com/cubicdaiya/dtl\">dtl</a>, "
		"and <a href=\"https://github.com/sammycage/lunasvg\">LunaSVG</a></p>"
	);
}

namespace {
QString expandReplaceText(const QString &dst, const QRegularExpressionMatch &match, bool useRegExp)
{
    if (!useRegExp)
        return dst;
    QString out;
    out.reserve(dst.size());
    for (qsizetype i = 0; i < dst.size(); ++i) {
        const QChar c = dst[i];
        if (c == QChar('\\') && i + 1 < dst.size()) {
            const QChar nxt = dst[i + 1];
            if (nxt == QChar('\\')) { out.append(QChar('\\')); ++i; }
            else if (nxt == QChar('n')) { out.append(QChar('\n')); ++i; }
            else if (nxt == QChar('t')) { out.append(QChar('\t')); ++i; }
            else if (nxt == QChar('&')) { out.append(QChar('&')); ++i; }
            else if (nxt >= QChar('0') && nxt <= QChar('9')) {
                const int idx = nxt.unicode() - '0';
                if (idx <= match.lastCapturedIndex())
                    out.append(match.captured(idx));
                ++i;
            } else {
                out.append(c);
            }
        } else if (c == QChar('&')) {
            out.append(match.captured(0));
        } else if (c == QChar('$') && i + 1 < dst.size()) {
            const QChar nxt = dst[i + 1];
            if (nxt == QChar('&')) { out.append(match.captured(0)); ++i; }
            else if (nxt >= QChar('0') && nxt <= QChar('9')) {
                const int idx = nxt.unicode() - '0';
                if (idx <= match.lastCapturedIndex())
                    out.append(match.captured(idx));
                ++i;
            } else {
                out.append(c);
            }
        } else {
            out.append(c);
        }
    }
    return out;
}
}

bool MainWindow::findAndSelectMatch(const QString &src, bool forward)
{
    TextEdit *edit = currentTextEdit();
    if (!edit || src.isEmpty())
        return false;

    const QString eff = m_searchRegExp ? src : QRegularExpression::escape(src);
    const auto opt = m_searchIgnoreCase ? QRegularExpression::CaseInsensitiveOption : QRegularExpression::NoPatternOption;
    QRegularExpression re(eff, opt);
    if (!re.isValid()) {
        statusBar()->showMessage(tr("Invalid regular expression: %1").arg(re.errorString()), 5000);
        return false;
    }

    m_toolbarSearchHist.removeAll(src);
    m_toolbarSearchHist.push_front(src);
    while (m_toolbarSearchHist.size() > 20)
        m_toolbarSearchHist.pop_back();
    if (m_searchCB) {
        QSignalBlocker sb(m_searchCB);
        m_searchCB->clear();
        m_searchCB->addItems(m_toolbarSearchHist);
        m_searchCB->setCurrentText(src);
    }
    {
        QSettings settings;
        settings.setValue(KEY_SEARCH_HISTORY, m_toolbarSearchHist);
    }
    edit->viEngine()->setSearchOptions(m_searchIgnoreCase, m_searchRegExp);
    edit->setSearchHighlight(src, m_searchIgnoreCase, m_searchRegExp);

    const QString fullText = edit->document()->toPlainText();
    if (fullText.isEmpty()) {
        statusBar()->showMessage(tr("Pattern not found: %1").arg(src), 5000);
        return false;
    }

    const TextCursor cur = edit->textCursor();
    qsizetype foundStart = -1;
    qsizetype foundLen = 0;
    if (forward) {
        const qsizetype start = cur.hasSelection()
            ? qMin(static_cast<qsizetype>(cur.selectionEnd()), fullText.size())
            : qMin(static_cast<qsizetype>(cur.position()), fullText.size());
        QRegularExpressionMatch m = re.match(fullText, start);
        if (!m.hasMatch())
            m = re.match(fullText, 0);
        if (m.hasMatch()) {
            foundStart = m.capturedStart();
            foundLen = m.capturedLength();
        }
    } else {
        const qsizetype limit = cur.hasSelection()
            ? static_cast<qsizetype>(cur.selectionStart())
            : static_cast<qsizetype>(cur.position());
        auto it = re.globalMatch(fullText);
        qsizetype lastBeforeStart = -1, lastBeforeLen = 0;
        qsizetype lastAnyStart = -1, lastAnyLen = 0;
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            if (m.capturedStart() < limit) {
                lastBeforeStart = m.capturedStart();
                lastBeforeLen = m.capturedLength();
            }
            lastAnyStart = m.capturedStart();
            lastAnyLen = m.capturedLength();
        }
        if (lastBeforeStart >= 0) {
            foundStart = lastBeforeStart;
            foundLen = lastBeforeLen;
        } else if (lastAnyStart >= 0) {
            foundStart = lastAnyStart;
            foundLen = lastAnyLen;
        }
    }

    if (foundStart < 0) {
        statusBar()->showMessage(tr("Pattern not found: %1").arg(src), 5000);
        return false;
    }

    TextDocument *doc = edit->document();
    if (doc->lineMgr().unfoldContaining(doc->lineMgr().lineAtPos(static_cast<TextDocument::pos_t>(foundStart))))
        edit->refreshAfterFold();
    TextCursor c(doc);
    c.setPosition(static_cast<TextDocument::pos_t>(foundStart));
    c.setPosition(static_cast<TextDocument::pos_t>(foundStart + foundLen), TextCursor::KeepAnchor);
    edit->setTextCursor(c);
    return true;
}

void MainWindow::doReplaceNext(const QString &src, const QString &dst)
{
    TextEdit *edit = currentTextEdit();
    if (!edit || src.isEmpty())
        return;

    const QString eff = m_searchRegExp ? src : QRegularExpression::escape(src);
    const auto opt = m_searchIgnoreCase ? QRegularExpression::CaseInsensitiveOption : QRegularExpression::NoPatternOption;
    QRegularExpression re(eff, opt);
    if (!re.isValid()) {
        statusBar()->showMessage(tr("Invalid regular expression: %1").arg(re.errorString()), 5000);
        return;
    }

    m_replaceHist.removeAll(dst);
    m_replaceHist.push_front(dst);
    while (m_replaceHist.size() > 20)
        m_replaceHist.pop_back();
    {
        QSettings settings;
        settings.setValue(KEY_REPLACE_HISTORY, m_replaceHist);
    }

    const TextCursor cur = edit->textCursor();
    if (cur.hasSelection()) {
        const QString sel = cur.selectedText();
        const QRegularExpressionMatch m = re.match(sel);
        if (m.hasMatch() && m.capturedStart() == 0 && m.capturedLength() == sel.size()) {
            const QString rep = expandReplaceText(dst, m, m_searchRegExp);
            edit->applyPreviewEdit(static_cast<int>(cur.selectionStart()), static_cast<int>(cur.selectionEnd()), rep);
            findAndSelectMatch(src, true);
            return;
        }
    }
    findAndSelectMatch(src, true);
}

void MainWindow::doReplaceAll(const QString &src, const QString &dst)
{
    TextEdit *edit = currentTextEdit();
    if (!edit || src.isEmpty())
        return;

    const QString eff = m_searchRegExp ? src : QRegularExpression::escape(src);
    const auto opt = m_searchIgnoreCase ? QRegularExpression::CaseInsensitiveOption : QRegularExpression::NoPatternOption;
    QRegularExpression re(eff, opt);
    if (!re.isValid()) {
        statusBar()->showMessage(tr("Invalid regular expression: %1").arg(re.errorString()), 5000);
        return;
    }

    m_toolbarSearchHist.removeAll(src);
    m_toolbarSearchHist.push_front(src);
    while (m_toolbarSearchHist.size() > 20)
        m_toolbarSearchHist.pop_back();
    m_replaceHist.removeAll(dst);
    m_replaceHist.push_front(dst);
    while (m_replaceHist.size() > 20)
        m_replaceHist.pop_back();
    if (m_searchCB) {
        QSignalBlocker sb(m_searchCB);
        m_searchCB->clear();
        m_searchCB->addItems(m_toolbarSearchHist);
        m_searchCB->setCurrentText(src);
    }
    {
        QSettings settings;
        settings.setValue(KEY_SEARCH_HISTORY, m_toolbarSearchHist);
        settings.setValue(KEY_REPLACE_HISTORY, m_replaceHist);
    }

    TextDocument *doc = edit->document();
    const QString fullText = doc->toPlainText();
    struct MatchItem {
        qsizetype start;
        qsizetype len;
        QString rep;
    };
    QVector<MatchItem> matches;
    auto it = re.globalMatch(fullText);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        if (m.capturedLength() == 0 && !matches.isEmpty() && matches.back().start == m.capturedStart())
            continue;
        matches.push_back({m.capturedStart(), m.capturedLength(), expandReplaceText(dst, m, m_searchRegExp)});
    }
    if (matches.isEmpty()) {
        statusBar()->showMessage(tr("Pattern not found: %1").arg(src), 5000);
        return;
    }

    doc->undoMgr().openBlock();
    for (qsizetype i = matches.size() - 1; i >= 0; --i) {
        const auto &mi = matches[i];
        if (mi.len > 0)
            doc->erase(static_cast<TextDocument::pos_t>(mi.start), static_cast<TextDocument::pos_t>(mi.start + mi.len));
        if (!mi.rep.isEmpty())
            doc->insert(static_cast<TextDocument::pos_t>(mi.start), mi.rep);
    }
    doc->undoMgr().closeBlock();

    TextCursor c(doc);
    const auto &first = matches.first();
    c.setPosition(static_cast<TextDocument::pos_t>(first.start + first.rep.size()));
    edit->setTextCursor(c);
    edit->notifyTextChanged();
    edit->setSearchHighlight(src, m_searchIgnoreCase, m_searchRegExp);
    statusBar()->showMessage(tr("%1 occurrence(s) replaced.").arg(matches.size()), 5000);
}

void MainWindow::onReplace()
{
    if (!currentTextEdit())
        return;

    QDialog dlg(this);
    dlg.setWindowTitle(tr("Replace"));
    dlg.setMinimumWidth(460);
    auto *layout = new QVBoxLayout(&dlg);
    auto *form = new QFormLayout();

    auto *srcCombo = new QComboBox(&dlg);
    srcCombo->setEditable(true);
    srcCombo->setInsertPolicy(QComboBox::NoInsert);
    srcCombo->addItems(m_toolbarSearchHist);
    QString initSrc;
    if (TextEdit *edit = currentTextEdit()) {
        const QString sel = edit->textCursor().selectedText();
        if (!sel.isEmpty() && !sel.contains(QChar('\n')))
            initSrc = sel;
    }
    if (initSrc.isEmpty() && m_searchCB)
        initSrc = m_searchCB->currentText();
    if (!initSrc.isEmpty())
        srcCombo->setCurrentText(initSrc);
    if (QLineEdit *le = srcCombo->lineEdit())
        le->selectAll();
    form->addRow(tr("&Find what:"), srcCombo);

    auto *dstCombo = new QComboBox(&dlg);
    dstCombo->setEditable(true);
    dstCombo->setInsertPolicy(QComboBox::NoInsert);
    dstCombo->addItems(m_replaceHist);
    if (!m_replaceHist.isEmpty())
        dstCombo->setCurrentText(m_replaceHist.first());
    form->addRow(tr("Re&place with:"), dstCombo);
    layout->addLayout(form);

    auto *optsRow = new QHBoxLayout();
    auto *chkIgnoreCase = new QCheckBox(tr("&Ignore Case"), &dlg);
    chkIgnoreCase->setChecked(m_searchIgnoreCase);
    auto *chkRegExp = new QCheckBox(tr("&Regular Expression"), &dlg);
    chkRegExp->setChecked(m_searchRegExp);
    optsRow->addWidget(chkIgnoreCase);
    optsRow->addWidget(chkRegExp);
    optsRow->addStretch();
    layout->addLayout(optsRow);

    connect(chkIgnoreCase, &QCheckBox::toggled, &dlg, [this](bool checked) {
        if (m_actIgnoreCase) m_actIgnoreCase->setChecked(checked);
        else m_searchIgnoreCase = checked;
    });
    connect(chkRegExp, &QCheckBox::toggled, &dlg, [this](bool checked) {
        if (m_actRegExp) m_actRegExp->setChecked(checked);
        else m_searchRegExp = checked;
    });

    auto *btnRow1 = new QHBoxLayout();
    auto *btnPrev = new QPushButton(tr("Find &Prev"), &dlg);
    auto *btnNext = new QPushButton(tr("Find &Next"), &dlg);
    auto *btnReplace = new QPushButton(tr("&Replace"), &dlg);
    auto *btnReplaceAll = new QPushButton(tr("Replace &All"), &dlg);
    btnNext->setDefault(true);
    btnRow1->addWidget(btnPrev);
    btnRow1->addWidget(btnNext);
    btnRow1->addWidget(btnReplace);
    btnRow1->addWidget(btnReplaceAll);
    layout->addLayout(btnRow1);

    auto *btnRow2 = new QHBoxLayout();
    auto *btnUndo = new QPushButton(tr("&Undo"), &dlg);
    auto *btnRedo = new QPushButton(tr("Re&do"), &dlg);
    auto *btnClose = new QPushButton(tr("&Close"), &dlg);
    btnRow2->addWidget(btnUndo);
    btnRow2->addWidget(btnRedo);
    btnRow2->addStretch();
    btnRow2->addWidget(btnClose);
    layout->addLayout(btnRow2);

    auto refreshCombos = [this, srcCombo, dstCombo](const QString &src, const QString &dst) {
        {
            QSignalBlocker sb(srcCombo);
            srcCombo->clear();
            srcCombo->addItems(m_toolbarSearchHist);
            srcCombo->setCurrentText(src);
        }
        {
            QSignalBlocker sb(dstCombo);
            dstCombo->clear();
            dstCombo->addItems(m_replaceHist);
            dstCombo->setCurrentText(dst);
        }
    };

    connect(btnPrev, &QPushButton::clicked, &dlg, [this, srcCombo, dstCombo, refreshCombos]() {
        const QString src = srcCombo->currentText();
        if (src.isEmpty()) return;
        findAndSelectMatch(src, false);
        refreshCombos(src, dstCombo->currentText());
    });
    connect(btnNext, &QPushButton::clicked, &dlg, [this, srcCombo, dstCombo, refreshCombos]() {
        const QString src = srcCombo->currentText();
        if (src.isEmpty()) return;
        findAndSelectMatch(src, true);
        refreshCombos(src, dstCombo->currentText());
    });
    connect(btnReplace, &QPushButton::clicked, &dlg, [this, srcCombo, dstCombo, refreshCombos]() {
        const QString src = srcCombo->currentText();
        const QString dst = dstCombo->currentText();
        if (src.isEmpty()) return;
        doReplaceNext(src, dst);
        refreshCombos(src, dst);
    });
    connect(btnReplaceAll, &QPushButton::clicked, &dlg, [this, srcCombo, dstCombo, refreshCombos]() {
        const QString src = srcCombo->currentText();
        const QString dst = dstCombo->currentText();
        if (src.isEmpty()) return;
        doReplaceAll(src, dst);
        refreshCombos(src, dst);
    });
    connect(btnUndo, &QPushButton::clicked, &dlg, [this]() { onUndo(); });
    connect(btnRedo, &QPushButton::clicked, &dlg, [this]() { onRedo(); });
    connect(btnClose, &QPushButton::clicked, &dlg, &QDialog::reject);

    auto *undoSc = new QShortcut(QKeySequence::Undo, &dlg);
    connect(undoSc, &QShortcut::activated, &dlg, [this]() { onUndo(); });
    auto *redoSc = new QShortcut(QKeySequence::Redo, &dlg);
    connect(redoSc, &QShortcut::activated, &dlg, [this]() { onRedo(); });

    srcCombo->setFocus();
    dlg.exec();
    if (TextEdit *edit = currentTextEdit())
        edit->setFocus();
}

void MainWindow::onGrep()
{
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Grep"));
    dlg.setMinimumWidth(520);
    auto *layout = new QVBoxLayout(&dlg);
    auto *form = new QFormLayout();

    auto *patCombo = new QComboBox(&dlg);
    patCombo->setEditable(true);
    patCombo->setInsertPolicy(QComboBox::NoInsert);
    patCombo->addItems(m_toolbarSearchHist);
    QString initPat;
    if (TextEdit *edit = currentTextEdit()) {
        const QString sel = edit->textCursor().selectedText();
        if (!sel.isEmpty() && !sel.contains(QChar('\n')))
            initPat = sel;
    }
    if (initPat.isEmpty() && m_searchCB)
        initPat = m_searchCB->currentText();
    if (!initPat.isEmpty())
        patCombo->setCurrentText(initPat);
    if (QLineEdit *le = patCombo->lineEdit())
        le->selectAll();
    form->addRow(tr("&Find what:"), patCombo);

    auto *dirRow = new QHBoxLayout();
    auto *dirCombo = new QComboBox(&dlg);
    dirCombo->setEditable(true);
    dirCombo->setInsertPolicy(QComboBox::NoInsert);
    dirCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    dirCombo->addItems(m_grepDirHist);
    QString initDir;
    if (QWidget *curTab = m_tabWidget ? m_tabWidget->currentWidget() : nullptr) {
        const QString fp = curTab->property(PROP_FILE_PATH).toString();
        if (!fp.isEmpty())
            initDir = QFileInfo(fp).absolutePath();
    }
    if (initDir.isEmpty())
        initDir = !m_lastDir.isEmpty() ? m_lastDir : (!m_grepDirHist.isEmpty() ? m_grepDirHist.first() : QDir::currentPath());
    dirCombo->setCurrentText(initDir);
    auto *browseBtn = new QPushButton(tr("Browse..."), &dlg);
    connect(browseBtn, &QPushButton::clicked, &dlg, [&dlg, dirCombo]() {
        const QString chosen = QFileDialog::getExistingDirectory(&dlg, tr("Select Folder"), dirCombo->currentText());
        if (!chosen.isEmpty())
            dirCombo->setCurrentText(QDir::cleanPath(chosen));
    });
    dirRow->addWidget(dirCombo, 1);
    dirRow->addWidget(browseBtn);
    form->addRow(tr("&Folder:"), dirRow);

    auto *filterEdit = new QLineEdit(m_grepFilter, &dlg);
    filterEdit->setPlaceholderText(QStringLiteral("*.md"));
    form->addRow(tr("File &Types:"), filterEdit);
    layout->addLayout(form);

    auto *optsRow1 = new QHBoxLayout();
    auto *chkIgnoreCase = new QCheckBox(tr("&Ignore Case"), &dlg);
    chkIgnoreCase->setChecked(m_searchIgnoreCase);
    auto *chkRegExp = new QCheckBox(tr("&Regular Expression"), &dlg);
    chkRegExp->setChecked(m_searchRegExp);
    optsRow1->addWidget(chkIgnoreCase);
    optsRow1->addWidget(chkRegExp);
    optsRow1->addStretch();
    layout->addLayout(optsRow1);

    auto *optsRow2 = new QHBoxLayout();
    auto *chkSubDir = new QCheckBox(tr("Include &Subdirectories"), &dlg);
    chkSubDir->setChecked(m_grepSubDir);
    auto *chkClearOut = new QCheckBox(tr("&Clear Output"), &dlg);
    chkClearOut->setChecked(m_grepClearOutput);
    optsRow2->addWidget(chkSubDir);
    optsRow2->addWidget(chkClearOut);
    optsRow2->addStretch();
    layout->addLayout(optsRow2);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    if (QPushButton *okBtn = buttons->button(QDialogButtonBox::Ok))
        okBtn->setText(tr("Grep"));
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    layout->addWidget(buttons);

    patCombo->setFocus();
    if (dlg.exec() != QDialog::Accepted)
        return;

    const QString searchText = patCombo->currentText();
    const QString dirPath = QDir::cleanPath(dirCombo->currentText().trimmed());
    QString filterText = filterEdit->text().trimmed();
    if (filterText.isEmpty())
        filterText = QStringLiteral("*.md");
    if (searchText.isEmpty() || dirPath.isEmpty())
        return;

    if (m_actIgnoreCase)
        m_actIgnoreCase->setChecked(chkIgnoreCase->isChecked());
    else
        m_searchIgnoreCase = chkIgnoreCase->isChecked();
    if (m_actRegExp)
        m_actRegExp->setChecked(chkRegExp->isChecked());
    else
        m_searchRegExp = chkRegExp->isChecked();
    m_grepSubDir = chkSubDir->isChecked();
    m_grepClearOutput = chkClearOut->isChecked();
    m_grepFilter = filterText;

    doGrep(searchText, dirPath, filterText, m_grepSubDir, m_grepClearOutput);
}

void MainWindow::doGrep(const QString &searchText, const QString &dirPath, const QString &filterText, bool subDir, bool clearOutput)
{
    const Qt::CaseSensitivity ic = m_searchIgnoreCase ? Qt::CaseInsensitive : Qt::CaseSensitive;
    QRegularExpression re;
    if (m_searchRegExp) {
        const auto opt = m_searchIgnoreCase ? QRegularExpression::CaseInsensitiveOption : QRegularExpression::NoPatternOption;
        re = QRegularExpression(searchText, opt);
        if (!re.isValid()) {
            const QString msg = tr("Invalid regular expression: %1").arg(re.errorString());
            do_output(msg + QLatin1Char('\n'));
            statusBar()->showMessage(msg, 5000);
            return;
        }
    }

    //	履歴・設定の保存（正規表現検証を通過してから更新）
    m_toolbarSearchHist.removeAll(searchText);
    m_toolbarSearchHist.push_front(searchText);
    while (m_toolbarSearchHist.size() > 20)
        m_toolbarSearchHist.pop_back();
    if (m_searchCB) {
        QSignalBlocker sb(m_searchCB);
        m_searchCB->clear();
        m_searchCB->addItems(m_toolbarSearchHist);
        m_searchCB->setCurrentText(searchText);
    }
    m_grepDirHist.removeAll(dirPath);
    m_grepDirHist.push_front(dirPath);
    while (m_grepDirHist.size() > 20)
        m_grepDirHist.pop_back();
    {
        QSettings settings;
        settings.setValue(KEY_SEARCH_HISTORY, m_toolbarSearchHist);
        settings.setValue(KEY_GREP_DIR_HISTORY, m_grepDirHist);
        settings.setValue(KEY_GREP_SUBDIR, m_grepSubDir);
        settings.setValue(KEY_GREP_CLEAR_OUTPUT, m_grepClearOutput);
        settings.setValue(KEY_GREP_FILTER, m_grepFilter);
    }

    if (clearOutput)
        ui->plainTextEdit->clear();
    ui->outputBar->setVisible(true);

    QStringList filters = filterText.split(QRegularExpression(QStringLiteral("[;\\s,]+")), Qt::SkipEmptyParts);
    if (filters.isEmpty())
        filters << QStringLiteral("*.md");

    QString outBuf;
    outBuf.reserve(8192);
    outBuf += tr("Grepping '%1' in %2 under '%3' ...\n").arg(searchText, filters.join(QStringLiteral(", ")), dirPath);

    QDirIterator::IteratorFlags flags = QDirIterator::NoIteratorFlags;
    if (subDir)
        flags |= QDirIterator::Subdirectories;

    int matchedFiles = 0;
    int matchedLines = 0;
    QDirIterator it(dirPath, filters, QDir::Files | QDir::NoDotAndDotDot, flags);
    while (it.hasNext()) {
        it.next();
        const QString absPath = QDir::cleanPath(it.fileInfo().absoluteFilePath());
        QString content, errMsg;
        QStringConverter::Encoding enc = QStringConverter::Utf8;
        bool bom = false, crlf = false;
        if (!readTextFileWithMeta(absPath, content, enc, bom, crlf, errMsg))
            continue;
        const QStringList lines = content.split(QChar('\n'));
        bool headerPrinted = false;
        for (int i = 0; i < lines.size(); ++i) {
            const QString &line = lines[i];
            const bool hit = m_searchRegExp ? re.match(line).hasMatch() : line.contains(searchText, ic);
            if (hit) {
                if (!headerPrinted) {
                    headerPrinted = true;
                    ++matchedFiles;
                    outBuf += QStringLiteral("\n\"%1\"\n").arg(absPath);
                }
                outBuf += QStringLiteral("%1: %2\n").arg(i + 1, 4).arg(line);
                ++matchedLines;
            }
        }
    }
    outBuf += tr("\n%1 line(s) matched in %2 file(s).\n").arg(matchedLines).arg(matchedFiles);
    do_output(outBuf);
    statusBar()->showMessage(tr("Grep: %1 line(s) in %2 file(s)").arg(matchedLines).arg(matchedFiles), 5000);
}

bool MainWindow::jumpToOutputLine(int blockNumber)
{
    if (!ui || !ui->plainTextEdit || blockNumber < 0)
        return false;
    QTextDocument *doc = ui->plainTextEdit->document();
    const QTextBlock clicked = doc->findBlockByNumber(blockNumber);
    if (!clicked.isValid())
        return false;
    static const QRegularExpression reHit(QStringLiteral(R"(^\s*(\d+):)"));
    const QRegularExpressionMatch m = reHit.match(clicked.text());
    if (!m.hasMatch())
        return false;
    const int targetLine = m.captured(1).toInt() - 1;
    if (targetLine < 0)
        return false;

    QString filePath;
    for (QTextBlock b = clicked.previous(); b.isValid(); b = b.previous()) {
        const QString t = b.text().trimmed();
        if (t.size() >= 2 && t.startsWith(QChar('"')) && t.endsWith(QChar('"'))) {
            filePath = t.mid(1, t.size() - 2);
            break;
        }
    }
    if (filePath.isEmpty() || !QFileInfo::exists(filePath))
        return false;
    if (!openFile(filePath))
        return false;
    if (TextEdit *edit = currentTextEdit()) {
        const ViewLineMgr &mgr = edit->document()->lineMgr();
        const int clampedLn = qBound(0, targetLine, qMax(0, mgr.lineCount() - 1));
        TextCursor cur(edit->document());
        cur.setPosition(mgr.lineStartPos(clampedLn));
        edit->setTextCursor(cur);
        edit->verticalScrollBar()->setValue(mgr.lineToViewLine(clampedLn));
        if (m_searchCB && !m_searchCB->currentText().isEmpty()) {
            edit->viEngine()->setSearchOptions(m_searchIgnoreCase, m_searchRegExp);
            edit->setSearchHighlight(m_searchCB->currentText(), m_searchIgnoreCase, m_searchRegExp);
        }
        edit->setFocus();
    }
    return true;
}
QString MainWindow::defaultDiaryBaseDir() const
{
    QSettings settings;
    QString dir = settings.value(QStringLiteral("defaultDir")).toString();
    if (dir.isEmpty())
        dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (dir.isEmpty())
        dir = QDir::homePath();
    return QDir::cleanPath(dir);
}

void MainWindow::onCalendarPageChanged(int year, int month)
{
    auto *cal = dynamic_cast<DiaryCalendarWidget *>(m_calendarWidget);
    if (!cal) return;
    const QString dirPath = QStringLiteral("%1/diary/%2/%3")
        .arg(defaultDiaryBaseDir())
        .arg(year, 4, 10, QChar('0'))
        .arg(month, 2, 10, QChar('0'));
    QDir dir(dirPath);
    if (!dir.exists()) return;

    QTextCharFormat transparentFmt;
    transparentFmt.setBackground(Qt::transparent);

    const QFileInfoList files = dir.entryInfoList({QStringLiteral("*.md")}, QDir::Files);
    for (const QFileInfo &fi : files) {
        const QDate date = QDate::fromString(fi.baseName(), QStringLiteral("yyyyMMdd"));
        if (!date.isValid()) continue;
        QString content, errMsg;
        QStringConverter::Encoding enc = QStringConverter::Utf8;
        bool bom = false, crlf = false;
        if (!readTextFileWithMeta(fi.absoluteFilePath(), content, enc, bom, crlf, errMsg))
            continue;
        int nUndone = 0, nDone = 0;
        for (const QString &line : content.split(QChar('\n'))) {
            const QString t = line.trimmed();
            if (t.startsWith(QStringLiteral("- [ ] "))) ++nUndone;
            else if (t.startsWith(QStringLiteral("- [x] "), Qt::CaseInsensitive)) ++nDone;
        }
        DiaryDayInfo di;
        di.totalTodo = nUndone + nDone;
        di.openTodo = nUndone;
        cal->setDayInfo(date, di);
        cal->setDateTextFormat(date, transparentFmt);
    }
}

void MainWindow::openDiaryDate(const QDate &date)
{
    if (!date.isValid()) return;
    const QString baseDir = defaultDiaryBaseDir();
    const QString dirPath = QStringLiteral("%1/diary/%2/%3")
        .arg(baseDir, date.toString(QStringLiteral("yyyy")), date.toString(QStringLiteral("MM")));
    QDir diaryDir(dirPath);
    if (!diaryDir.exists() && !diaryDir.mkpath(QStringLiteral("."))) {
        statusBar()->showMessage(tr("Failed to create diary directory: %1").arg(dirPath), 5000);
        return;
    }
    const QString filePath = QDir::cleanPath(
        QStringLiteral("%1/%2.md").arg(dirPath, date.toString(QStringLiteral("yyyyMMdd"))));

    if (!QFileInfo::exists(filePath)) {
        const QString templatePath = baseDir + QStringLiteral("/diary/template.md");
        QString content;
        if (QFileInfo::exists(templatePath)) {
            QString errMsg;
            QStringConverter::Encoding enc = QStringConverter::Utf8;
            bool bom = false, crlf = false;
            readTextFileWithMeta(templatePath, content, enc, bom, crlf, errMsg);
        }
        if (content.isEmpty())
            content = QStringLiteral("# {{yyyy-MM-dd}}\n\n## Todo\n- [ ] \n\n## Notes\n- \n\n");
        static const QRegularExpression reDate(QStringLiteral(R"(\{\{(.+?)\}\})"));
        QRegularExpressionMatch m;
        while ((m = reDate.match(content)).hasMatch()) {
            content.replace(m.capturedStart(0), m.capturedLength(0), date.toString(m.captured(1)));
        }
        QSaveFile f(filePath);
        f.setDirectWriteFallback(true);
        if (f.open(QIODevice::WriteOnly)) {
            QTextStream out(&f);
            out.setEncoding(QStringConverter::Utf8);
            out.setGenerateByteOrderMark(false);
#ifdef Q_OS_WIN
            content.replace(QChar('\n'), QStringLiteral("\r\n"));
#endif
            out << content;
            out.flush();
            f.commit();
        }
        onCalendarPageChanged(date.year(), date.month());
    }
    openFile(filePath);
}

void MainWindow::updateDirBar(const QString &dirPath)
{
    if (!m_dirTree) return;
    if (!dirPath.isEmpty())
        m_currentDirBarPath = QDir::cleanPath(dirPath);
    if (m_currentDirBarPath.isEmpty())
        m_currentDirBarPath = QDir::cleanPath(QDir::currentPath());

    QDir dir(m_currentDirBarPath);
    if (m_dirPathLabel) {
        const QString displayName = dir.dirName().isEmpty() ? m_currentDirBarPath : dir.dirName();
        m_dirPathLabel->setText(displayName);
        m_dirPathLabel->setToolTip(m_currentDirBarPath);
    }

    m_dirTree->clear();
    if (!dir.exists()) return;
    QDir::setCurrent(m_currentDirBarPath);

    const QIcon dirIcon = style()->standardIcon(QStyle::SP_DirIcon);
    const QIcon fileIcon = style()->standardIcon(QStyle::SP_FileIcon);

    //	サブディレクトリを先に表示
    const QFileInfoList subDirs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);
    for (const QFileInfo &fi : subDirs) {
        auto *item = new QTreeWidgetItem(m_dirTree);
        item->setIcon(0, dirIcon);
        item->setText(0, fi.fileName());
        item->setData(0, Qt::UserRole, QDir::cleanPath(fi.absoluteFilePath()));
        item->setData(0, Qt::UserRole + 1, true);	//	isDir
        item->setToolTip(0, QDir::cleanPath(fi.absoluteFilePath()));
    }

    //	フィルタに一致するファイルを表示
    const QString filterText = m_dirFilterCB ? m_dirFilterCB->currentText().trimmed() : QStringLiteral("*.md");
    QStringList filters = filterText.split(QRegularExpression(QStringLiteral("[;\\s,]+")), Qt::SkipEmptyParts);
    if (filters.isEmpty())
        filters << QStringLiteral("*.md");
    const QFileInfoList files = dir.entryInfoList(filters, QDir::Files, QDir::Name | QDir::IgnoreCase);
    for (const QFileInfo &fi : files) {
        auto *item = new QTreeWidgetItem(m_dirTree);
        item->setIcon(0, fileIcon);
        item->setText(0, fi.fileName());
        item->setData(0, Qt::UserRole, QDir::cleanPath(fi.absoluteFilePath()));
        item->setData(0, Qt::UserRole + 1, false);	//	isDir
        item->setToolTip(0, QDir::cleanPath(fi.absoluteFilePath()));
    }
}

void MainWindow::onDirItemDoubleClicked(QTreeWidgetItem *item, int column)
{
    Q_UNUSED(column);
    if (!item) return;
    const QString path = item->data(0, Qt::UserRole).toString();
    const bool isDir = item->data(0, Qt::UserRole + 1).toBool();
    if (path.isEmpty()) return;
    if (isDir) {
        updateDirBar(path);
    } else {
        openFile(path);
    }
}

MainWindow::~MainWindow()
{
    if (m_tabWidget)
        m_tabWidget->disconnect(this);
    delete ui;
}

bool MainWindow::nativeEvent(const QByteArray &eventType, void *message, qintptr *result)
{
#ifdef Q_OS_WIN
    if (eventType == "windows_generic_MSG" || eventType == "windows_dispatcher_MSG") {
        const MSG *msg = static_cast<const MSG *>(message);
        if (msg && (msg->message == WM_IME_NOTIFY || msg->message == WM_IME_STARTCOMPOSITION)) {
            if (auto *edit = dynamic_cast<TextEdit *>(QApplication::focusWidget())) {
                if (msg->message == WM_IME_STARTCOMPOSITION) {
                    edit->enterInsertModeFromIme();
                } else if (msg->wParam == IMN_SETOPENSTATUS) {
                    edit->syncImeToViMode();
                }
            }
        }
    }
#endif
    return QMainWindow::nativeEvent(eventType, message, result);
}

bool MainWindow::runAutomationScript(const QString &scriptPath, const QString &outLogPath)
{
    m_automationMode = true;
    QStringList logLines;
    auto log = [&](const QString &msg) {
        logLines.append(msg);
    };
    auto flushLog = [&]() {
        const QString dstPath = outLogPath.isEmpty() ? (scriptPath + QStringLiteral(".out.txt")) : outLogPath;
        QFile outFile(dstPath);
        if (outFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            QTextStream ts(&outFile);
            ts.setEncoding(QStringConverter::Utf8);
            for (const QString &l : logLines)
                ts << l << '\n';
        }
    };
    auto waitMs = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(qMax(1, ms), &loop, &QEventLoop::quit);
        loop.exec();
    };
    auto resolveTargetWidget = [&](const QString &focusName) -> QWidget * {
        if (focusName == QStringLiteral("preview"))
            return currentPreviewEdit();
        if (focusName == QStringLiteral("diff"))
            return currentDiffEdit();
        return currentTextEdit();
    };

    QFile scriptFile(scriptPath);
    if (!scriptFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        log(QStringLiteral("[ERROR] Cannot open script: %1").arg(scriptPath));
        flushLog();
        return false;
    }

    QTextStream in(&scriptFile);
    in.setEncoding(QStringConverter::Utf8);
    QString currentFocus = QStringLiteral("editor");
    bool allOk = true;
    int lineNo = 0;

    log(QStringLiteral("[START] script=%1").arg(scriptPath));
    while (!in.atEnd()) {
        ++lineNo;
        const QString rawLine = in.readLine();
        const QString trimmed = rawLine.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith(QChar('#')))
            continue;

        const qsizetype sp = trimmed.indexOf(QChar(' '));
        const QString cmd = (sp < 0) ? trimmed : trimmed.left(sp);
        const QString arg = (sp < 0) ? QString() : trimmed.mid(sp + 1).trimmed();

        if (cmd == QStringLiteral("wait")) {
            waitMs(arg.toInt());
        } else if (cmd == QStringLiteral("resize")) {
            const QStringList wh = arg.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
            if (wh.size() >= 2) {
                resize(wh[0].toInt(), wh[1].toInt());
                waitMs(50);
            }
        } else if (cmd == QStringLiteral("open")) {
            const bool ok = openFile(arg);
            log(QStringLiteral("[L%1] open %2 -> %3").arg(lineNo).arg(arg, ok ? QStringLiteral("OK") : QStringLiteral("FAIL")));
            if (!ok) allOk = false;
            waitMs(50);
        } else if (cmd == QStringLiteral("new_tab")) {
            onNewTab();
            waitMs(30);
        } else if (cmd == QStringLiteral("focus")) {
            currentFocus = arg.toLower();
            if (QWidget *w = resolveTargetWidget(currentFocus)) {
                w->setFocus();
                log(QStringLiteral("[L%1] focus %2 -> OK").arg(lineNo).arg(currentFocus));
            } else {
                log(QStringLiteral("[L%1] focus %2 -> NULL").arg(lineNo).arg(currentFocus));
                allOk = false;
            }
            waitMs(20);
        } else if (cmd == QStringLiteral("type")) {
            QWidget *target = resolveTargetWidget(currentFocus);
            if (!target) {
                log(QStringLiteral("[L%1] type -> no target").arg(lineNo));
                allOk = false;
            } else {
                target->setFocus();
                for (qsizetype i = 0; i < arg.size(); ++i) {
                    QChar ch = arg[i];
                    if (ch == QChar('\\') && i + 1 < arg.size()) {
                        const QChar nxt = arg[i + 1];
                        if (nxt == QChar('n')) {
                            QKeyEvent ev(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\n"));
                            QApplication::sendEvent(target, &ev);
                            ++i;
                            continue;
                        } else if (nxt == QChar('t')) {
                            QKeyEvent ev(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier, QStringLiteral("\t"));
                            QApplication::sendEvent(target, &ev);
                            ++i;
                            continue;
                        } else if (nxt == QChar('\\')) {
                            ch = QChar('\\');
                            ++i;
                        }
                    }
                    QKeyEvent ev(QEvent::KeyPress, 0, Qt::NoModifier, QString(ch));
                    QApplication::sendEvent(target, &ev);
                }
                waitMs(30);
            }
        } else if (cmd == QStringLiteral("key")) {
            QWidget *target = resolveTargetWidget(currentFocus);
            if (!target) {
                log(QStringLiteral("[L%1] key %2 -> no target").arg(lineNo).arg(arg));
                allOk = false;
            } else {
                target->setFocus();
                Qt::KeyboardModifiers mods = Qt::NoModifier;
                QString keyName = arg;
                while (true) {
                    if (keyName.startsWith(QStringLiteral("Ctrl+"), Qt::CaseInsensitive)) {
                        mods |= Qt::ControlModifier;
                        keyName = keyName.mid(5);
                    } else if (keyName.startsWith(QStringLiteral("Shift+"), Qt::CaseInsensitive)) {
                        mods |= Qt::ShiftModifier;
                        keyName = keyName.mid(6);
                    } else if (keyName.startsWith(QStringLiteral("Alt+"), Qt::CaseInsensitive)) {
                        mods |= Qt::AltModifier;
                        keyName = keyName.mid(4);
                    } else {
                        break;
                    }
                }
                int qtKey = 0;
                QString keyText;
                if (keyName.compare(QStringLiteral("Return"), Qt::CaseInsensitive) == 0
                    || keyName.compare(QStringLiteral("Enter"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Return;
                    keyText = QStringLiteral("\n");
                } else if (keyName.compare(QStringLiteral("Backspace"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Backspace;
                } else if (keyName.compare(QStringLiteral("Delete"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Delete;
                } else if (keyName.compare(QStringLiteral("Tab"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Tab;
                    keyText = QStringLiteral("\t");
                } else if (keyName.compare(QStringLiteral("Backtab"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Backtab;
                } else if (keyName.compare(QStringLiteral("Left"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Left;
                } else if (keyName.compare(QStringLiteral("Right"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Right;
                } else if (keyName.compare(QStringLiteral("Up"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Up;
                } else if (keyName.compare(QStringLiteral("Down"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Down;
                } else if (keyName.compare(QStringLiteral("Home"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Home;
                } else if (keyName.compare(QStringLiteral("End"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_End;
                } else if (keyName.compare(QStringLiteral("Escape"), Qt::CaseInsensitive) == 0) {
                    qtKey = Qt::Key_Escape;
                } else if (keyName.size() == 1) {
                    const QChar c = keyName[0].toUpper();
                    qtKey = c.unicode();
                    if (mods == Qt::NoModifier)
                        keyText = keyName;
                }
                if (qtKey != 0) {
                    QKeyEvent ev(QEvent::KeyPress, qtKey, mods, keyText);
                    QApplication::sendEvent(target, &ev);
                    waitMs(30);
                } else {
                    log(QStringLiteral("[L%1] unknown key: %2").arg(lineNo).arg(arg));
                    allOk = false;
                }
            }
        } else if (cmd == QStringLiteral("action")) {
            const QString a = arg.toLower();
            TextEdit *edit = activeTextEdit();
            if (a == QStringLiteral("heading") && edit) edit->toggleHeading();
            else if (a == QStringLiteral("list") && edit) edit->toggleList();
            else if (a == QStringLiteral("seqnum") && edit) edit->toggleSeqNum();
            else if (a == QStringLiteral("checkbox") && edit) edit->toggleCheckbox();
            else if (a == QStringLiteral("indent") && edit) edit->indent();
            else if (a == QStringLiteral("unindent") && edit) edit->unindent();
            else if (a == QStringLiteral("undo")) onUndo();
            else if (a == QStringLiteral("redo")) onRedo();
            else if (a == QStringLiteral("diff_on") && m_actDiffMode) m_actDiffMode->setChecked(true);
            else if (a == QStringLiteral("diff_off") && m_actDiffMode) m_actDiffMode->setChecked(false);
            else if (a == QStringLiteral("vi_on")) ui->action_ViKeybind->setChecked(true);
            else if (a == QStringLiteral("vi_off")) ui->action_ViKeybind->setChecked(false);
            else if (a == QStringLiteral("new_window")) onNewWindow();
            else if (a == QStringLiteral("save")) onSave();
            else if (a == QStringLiteral("test_gap_buffer")) do_test_gapBuffer(this);
            else if (a == QStringLiteral("test_piece_table")) do_test_pieceTable(this);
            else if (a == QStringLiteral("test_replace_all")) do_perf_replaceAll(this);
            else if (a == QStringLiteral("test_line_mgr")) do_test_lineMgr(this);
            else if (a == QStringLiteral("test_view_line_mgr")) do_test_viewLineMgr(this);
            else if (a == QStringLiteral("test_text_document")) do_test_textDocument(this);
            else if (a == QStringLiteral("test_vi")) do_test_vi(this);
            else {
                log(QStringLiteral("[L%1] unknown action: %2").arg(lineNo).arg(arg));
                allOk = false;
            }
            waitMs(50);
        } else if (cmd == QStringLiteral("dump_state")) {
            log(QStringLiteral("--- STATE (L%1) ---").arg(lineNo));
            log(QStringLiteral("windowTitle=%1").arg(windowTitle()));
            if (m_tabWidget) {
                log(QStringLiteral("tabCount=%1 currentIndex=%2").arg(m_tabWidget->count()).arg(m_tabWidget->currentIndex()));
                for (int i = 0; i < m_tabWidget->count(); ++i)
                    log(QStringLiteral("  tab[%1]=%2").arg(i).arg(m_tabWidget->tabText(i)));
            }
            if (TextEdit *edit = currentTextEdit()) {
                const TextCursor tc = edit->textCursor();
                const int ln = edit->document()->lineMgr().lineAtPos(tc.position());
                const int col = static_cast<int>(tc.position() - edit->document()->lineMgr().lineStartPos(ln));
                log(QStringLiteral("editor: chars=%1 lines=%2 modified=%3 cursor=(pos=%4, ln=%5, col=%6)")
                    .arg(edit->document()->characterCount())
                    .arg(edit->document()->lineMgr().lineCount())
                    .arg(edit->document()->isModified() ? 1 : 0)
                    .arg(tc.position()).arg(ln).arg(col));
            }
            if (m_outlineTree) {
                QStringList tops;
                for (int i = 0; i < m_outlineTree->topLevelItemCount(); ++i)
                    tops.append(m_outlineTree->topLevelItem(i)->text(0));
                log(QStringLiteral("outlineTops=[%1]").arg(tops.join(QStringLiteral(", "))));
            }
        } else if (cmd == QStringLiteral("dump_text")) {
            log(QStringLiteral("--- EDITOR TEXT (L%1) ---").arg(lineNo));
            if (TextEdit *edit = currentTextEdit())
                log(edit->toPlainText());
            log(QStringLiteral("--- END EDITOR TEXT ---"));
        } else if (cmd == QStringLiteral("dump_preview")) {
            log(QStringLiteral("--- PREVIEW TEXT (L%1) ---").arg(lineNo));
            if (MarkdownPreview *prv = currentPreviewEdit())
                log(prv->toPlainText());
            log(QStringLiteral("--- END PREVIEW TEXT ---"));
        } else if (cmd == QStringLiteral("dump_output")) {
            log(QStringLiteral("--- OUTPUT TEXT (L%1) ---").arg(lineNo));
            if (ui && ui->plainTextEdit)
                log(ui->plainTextEdit->toPlainText());
            log(QStringLiteral("--- END OUTPUT TEXT ---"));
        } else if (cmd == QStringLiteral("screenshot")) {
            waitMs(80);
            const QPixmap pm = grab();
            const bool saved = pm.save(arg);
            log(QStringLiteral("[L%1] screenshot %2 (%3x%4) -> %5")
                .arg(lineNo).arg(arg).arg(pm.width()).arg(pm.height())
                .arg(saved ? QStringLiteral("OK") : QStringLiteral("FAIL")));
            if (!saved) allOk = false;
        } else {
            log(QStringLiteral("[L%1] unknown command: %2").arg(lineNo).arg(cmd));
            allOk = false;
        }
    }
    log(QStringLiteral("[END] status=%1").arg(allOk ? QStringLiteral("OK") : QStringLiteral("FAIL")));
    flushLog();
    return allOk;
}

